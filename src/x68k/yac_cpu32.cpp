// yac_cpu32.h の説明を参照
#include "x68k/yac_cpu32.h"

#include "x68k/yac_cpu32_060.h"

// 確保できなければ nullptr を返す new。Circle の new はそう作ってあり (<new> はない)、ホスト版では例外の代わりに nullptr を返させる
#if __STDC_HOSTED__
#include <new>
#define TRY_NEW new (std::nothrow)
#else
#define TRY_NEW new
#endif

namespace x68k {

namespace {
// 本体の番地は 24 ビット。$C00000-$EFFFFF は VRAM、I/O、SRAM で、16 ビットのバスにつながり、キャッシュに入れない
bool deviceArea(uint32_t a) {
    a &= 0xffffff;
    return a >= 0xc00000 && a < 0xf00000;
}
} // namespace

// 読み終えた命令を置くメモリを cpu に渡す。least は、使える最小の大きさ
template <class CPU> size_t YacCpu32::giveBlocks(CPU& cpu, size_t n, size_t least) {
    while (n >= least && !blocks_) {
        blocks_ = TRY_NEW uint8_t[n];
        if (!blocks_) n /= 2;
    }
    return blocks_ && cpu.setBlockMemory(blocks_, n) ? n : 0;
}

YacCpu32::YacCpu32(m68k::Bus* machine, bool fpu, size_t blockBytes) : bus_(machine), cpu_(this), hasFpu_(fpu) {
    if (!cpu_.setModel(m68k::Model::M68030) || !cpu_.setExtension(ext_, sizeof ext_)) return;
    m68k::BusClass io;
    io.portWidth = 16;
    io.cacheInhibit = 2;
    ok_ = cpu_.setBusClass(CLASS_IO, io) && cpu_.setPageClass(0x00, 0x100, CLASS_RAM) &&
          cpu_.setPageClass(0xc0, 0x28, CLASS_VRAM) && cpu_.setPageClass(0xe8, 0x08, CLASS_IO);
    fpu_.setTiming(true);
    setWaits(Waits{0, 0, 0, 0, 0});
    blockBytes_ = giveBlocks(cpu_, blockBytes, m68k::Cpu::MIN_BLOCK_MEMORY);
}

// $FC0000 からの ROM は、Bus を通ることがある (Machine::updateFastPages())。本体の 16MB が繰り返して見える番地
// ($01000000-$0FFFFFFF、$20000000 から上) と、ローカルメモリを積んでいない所はどのクラスにも入れず、cacheInhibit() でキャッシュに入れない (同じメモリが 2 つの番地で
// キャッシュに入ると、中身が食い違うため。実機の 060turbo でどうなるかは確かめていない)
YacCpu32::YacCpu32(m68k::Bus* machine, const For060& opt) : bus_(machine), cpu_(this), hasFpu_(false) {
    p060_ = new Part060;
    if (!p060_) return;
    if (!cpu_.set68060(&p060_->unit, &p060_->fpu) || !cpu_.setModel(m68k::Model::M68060) ||
        !cpu_.setExtension(p060_->ext, sizeof p060_->ext))
        return;
    blockBytes_ = giveBlocks(p060_->unit, opt.blockBytes, m68k::M68060Unit::MIN_BLOCK_MEMORY);
    m68k::BusClass device;
    device.cacheInhibit = 2;
    ok_ = cpu_.setBusClass(CLASS_VRAM, device) && cpu_.setBusClass(CLASS_IO, device) && cpu_.setPageClass(0x00, 0xc0, CLASS_RAM) &&
          cpu_.setPageClass(0xc0, 0x20, CLASS_VRAM) && cpu_.setPageClass(0xe0, 0x08, CLASS_TVRAM) &&
          cpu_.setPageClass(0xe8, 0x08, CLASS_IO) && cpu_.setPageClass(0xf0, 0x10, CLASS_RAM);
    setWaits060(Waits060{0, 0, 0, 0, 0, 0, 0, 0});
}

YacCpu32::~YacCpu32() {
    delete p060_;
    delete[] blocks_;
}

void YacCpu32::setWaits060(const Waits060& w) {
    if (!p060_) return;
    p060_->busWait = w.bus;
    auto memory = [](uint8_t read, uint8_t write, uint8_t burst) {
        m68k::BusClass c;
        c.cacheInhibit = 1;
        c.waits.read8 = c.waits.read16 = c.waits.read32 = read;
        c.waits.write8 = c.waits.write16 = c.waits.write32 = write;
        c.burstRead = c.burstWrite = burst;
        return c;
    };
    // 32 ビットの読み出しは、16 ビットのバスでは 2 回 (最短のバスサイクルは 4 クロック)
    m68k::BusClass tvram;
    tvram.cacheInhibit = 2;
    tvram.waits.read8 = tvram.waits.read16 = w.tvramRead;
    tvram.waits.read32 = w.tvramRead ? (uint8_t)(w.tvramRead > 125 ? 254 : 2 * w.tvramRead + 4) : 0;
    ok_ = cpu_.setBusClass(CLASS_RAM, memory(w.mainRead, w.mainWrite, w.mainBurst)) &&
          cpu_.setBusClass(CLASS_LOCAL, memory(w.localRead, w.localWrite, w.localBurst)) && cpu_.setBusClass(CLASS_TVRAM, tvram) && ok_;
}

// Bus に出た読み書きの行き先。本体のバスなら、その時間を足す
YacCpu32::Where060 YacCpu32::before060(uint32_t a, uint32_t n, bool write) {
    if (a >> 28 == 1) return a - 0x10000000 < p060_->localSize ? LOCAL : NONE;
    if (a >> 24) { // 本体の 16MB の繰り返し
        if (write) snoopWrite(a & 0xffffff, n);
        else snoopRead(a & 0xffffff, n);
    }
    if (p060_->busWait) addSubCycles(p060_->busWait);
    return MAIN;
}

void YacCpu32::peekCache(uint32_t a, uint8_t* dst, uint32_t n) {
    if (!p060_ || !cpu_.hasDirtyCacheLines() || !cpu_.saveCache060State(p060_->peek)) return;
    const m68k::Cache060State::Lines& c = p060_->peek.data;
    for (uint32_t i = 0; i < 512; i++) {
        if (!(c.tag[i] & 1) || !(c.tag[i] & 0x1e)) continue; // 有効で、メモリに出していない行だけ
        uint32_t line = (c.tag[i] & 0xfffffc00u) | (i / 4 & 63) << 4;
        if (line >> 28 != 1) line &= 0xffffff; // 本体の 16MB の繰り返し (before060())
        for (uint32_t k = 0; k < 16; k++)
            if (line + k - a < n) dst[line + k - a] = (uint8_t)(c.data[i][k / 4] >> (24 - k % 4 * 8));
    }
}

// ローカルメモリは CPU が直接読み書きするページなので、ここに来るのは、つないでいない所だけのはず (Machine は、積んでいない所を
// 読むと $FF、書いても変わらないとしている)。LOCAL は念のため
uint8_t YacCpu32::read8(uint32_t a, int fc) {
    if (p060_) {
        const Where060 w = before060(a, 1, false);
        if (w != MAIN) return w == LOCAL ? p060_->local[a - 0x10000000] : 0xff;
    }
    return bus_->read8(a, fc);
}
uint16_t YacCpu32::read16(uint32_t a, int fc) {
    if (p060_) {
        const Where060 w = before060(a, 2, false);
        if (w == NONE) return 0xffff;
        if (w == LOCAL) return (uint16_t)(p060_->local[a - 0x10000000] << 8 | p060_->local[a - 0x10000000 + 1]);
    }
    return bus_->read16(a, fc);
}
void YacCpu32::write8(uint32_t a, uint8_t v, int fc) {
    if (p060_) {
        const Where060 w = before060(a, 1, true);
        if (w == LOCAL) p060_->local[a - 0x10000000] = v;
        if (w != MAIN) return;
    }
    bus_->write8(a, v, fc);
}
void YacCpu32::write16(uint32_t a, uint16_t v, int fc) {
    if (p060_) {
        const Where060 w = before060(a, 2, true);
        if (w == LOCAL) p060_->local[a - 0x10000000] = (uint8_t)(v >> 8), p060_->local[a - 0x10000000 + 1] = (uint8_t)v;
        if (w != MAIN) return;
    }
    bus_->write16(a, v, fc);
}

void YacCpu32::setWaits(const Waits& w) {
    m68k::BusClass ram;
    ram.portWidth = 32;
    ram.waits.read8 = ram.waits.read16 = ram.waits.read32 = w.ramRead;
    ram.waits.write8 = ram.waits.write16 = ram.waits.write32 = w.ramWrite;
    m68k::BusClass vram;
    vram.portWidth = 16;
    vram.cacheInhibit = 2;
    vram.waits.read8 = vram.waits.read16 = w.vramRead;
    vram.waits.write8 = vram.waits.write16 = w.vramWrite;
    fpuWait_ = w.fpu;
    ok_ = cpu_.setBusClass(CLASS_RAM, ram) && cpu_.setBusClass(CLASS_VRAM, vram) && ok_;
}

void YacCpu32::reset() {
    fpu_.reset();
    cpu_.reset(); // 68060 では、内蔵の FPU も
    fpuLast_ = cpu_.cycles();
}

void YacCpu32::run(int64_t n) {
    if (n <= 0) return;
    const uint64_t end = (cycles() + (uint64_t)n) * SUB;
    ended_ = false;
    for (;;) {
        const int64_t left = (int64_t)(end - subCycles());
        if (left <= 0 || ended_) return;
        cpu_.run((left + cost_ - 1) / cost_);
    }
}

void YacCpu32::setSpeed(int percent) {
    const int lowest = p060_ ? SPEED060_MIN : 100;
    if (percent < lowest) percent = lowest;
    if (percent > SPEED_MAX) percent = SPEED_MAX;
    const uint64_t now = subCycles();
    speed_ = percent;
    cost_ = (uint32_t)(SUB * 100 / percent);
    rest_ = 0;
    base_ = now - cpu_.cycles() * cost_;
}

void YacCpu32::setExtMemory(uint32_t start, uint32_t size, uint8_t* mem) {
    for (uint32_t a = 0; a < size; a += 0x10000)
        for (int s = 0; s < 2; s++) ok_ = cpu_.setFastPage32(s != 0, (start + a) >> 16, mem + a, mem + a) && ok_;
    if (p060_) {
        // 積んである範囲だけをキャッシュに入れる。残り ($1FFFFFFF まで) は cacheInhibit() で入れない: 前のコアと同じく、書いた値を
        // すぐに読んでも $FF が読める。060turbo の実機で、コピーバックのページの、SIMM のない番地がどう見えるかは確かめていない
        if (size != p060_->localSize) ok_ = cpu_.setPageClass(start >> 16, size >> 16, CLASS_LOCAL) && ok_;
        p060_->local = mem, p060_->localSize = size;
    } else ok_ = cpu_.setPageClass(start >> 16, size >> 16, CLASS_RAM) && ok_;
}

void YacCpu32::resetDevices() {
    fpu_.reset(); // X68030 では、RESET 命令の信号が 68882 にも届くとする (実機では確かめていない)
    bus_->resetDevices();
}

// 表 (setPageClass()) にないのは、本体の 16MB が繰り返して見える $01000000 から上だけ
int YacCpu32::portWidth(uint32_t a, int) { return deviceArea(a) ? 16 : 32; }
bool YacCpu32::cacheInhibit(uint32_t a, int) { return p060_ ? a >> 24 != 0 : deviceArea(a); }

void YacCpu32::passFpuTime() {
    const uint64_t now = cpu_.cycles();
    const uint64_t passed = now - fpuLast_;
    fpu_.addCycles(passed > 0xffffffffu ? 0xffffffffu : (uint32_t)passed);
    fpuLast_ = now;
}

bool YacCpu32::cpuSpaceRead(uint32_t a, int size, uint32_t& v) {
    if (!hasFpu_) return false;
    cpu_.addCycles(fpuWait_);
    passFpuTime();
    return fpu_.cpuSpaceRead(a, size, v);
}

bool YacCpu32::cpuSpaceWrite(uint32_t a, int size, uint32_t v) {
    if (!hasFpu_) return false;
    cpu_.addCycles(fpuWait_);
    passFpuTime();
    return fpu_.cpuSpaceWrite(a, size, v);
}

} // namespace x68k
