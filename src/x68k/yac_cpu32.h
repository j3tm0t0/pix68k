// yac68k (external/yac68k) の MC68030 と MC68882、MC68060 を、x68k::Machine が使う形にまとめたもの (#723)
//
// 命令、MMU、キャッシュ、バスサイクルとその時間は yac68k のもの。ここで持つのは次だけ:
// - Machine の時刻。yac68k は整数のクロックで数えるが、本体のバスの待ちには端数があり、最高速モードでは命令の時間だけを
//   縮めるので、1/SUB サイクル単位に直して持つ
// - 番地ごとのバスの幅、キャッシュに入れるか、待ち (m68k::BusClass)
// - 68882 とのコプロセッサのやりとりと、FPU の時間
// - 68060 では、ローカルメモリの範囲と、データキャッシュ (コピーバック) とメモリの中身をそろえる呼び出し
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "yac68k/m68k.h"
#include "yac68k/mc68881.h"

namespace m68k {
class Cpu020;
}

namespace x68k {

class Machine;
class StateIO;

class YacCpu32 final : private m68k::Bus {
public:
    // 1 サイクルをいくつに分けて数えるか。Machine の待ちの値 (Config::busNsToSub()) の単位
    static constexpr int SUB = 12800;
    static constexpr int SPEED_MAX = 6400, SPEED060_MIN = 5;

    // blockBytes は、読み終えた命令を置くメモリ。確保できなければ半分ずつ減らし、それでもだめなら使わない (遅くなるだけ)
    // 68030。fpu なら 68882 も
    YacCpu32(m68k::Bus* machine, bool fpu, size_t blockBytes);
    // 68060
    struct For060 {
        size_t blockBytes;
    };
    YacCpu32(m68k::Bus* machine, const For060& opt);
    ~YacCpu32();
    YacCpu32(const YacCpu32&) = delete;
    YacCpu32& operator=(const YacCpu32&) = delete;
    // false なら使えない (その CPU を入れていないビルドか、メモリを確保できなかった)
    bool ok() const { return ok_; }

    bool is060() const { return p060_ != nullptr; }
    size_t blockBytes() const { return blockBytes_; }

    void reset();
    // 少なくとも n サイクル (Machine のクロック) 進める。endRun() を呼ぶと、その命令で止まる
    void run(int64_t n);
    void endRun() {
        ended_ = true;
        cpu_.endRun();
    }
    void setIPL(int level) { cpu_.setIPL(level); }
    bool halted() const { return cpu_.halted(); }
    [[noreturn]] void busError(uint32_t addr, bool write, int fc) { cpu_.busError(addr, write, fc); }

    void getRegisters(m68k::Registers& r) const { cpu_.getRegisters(r); }
    void setRegisters(const m68k::Registers& r) { cpu_.setRegisters(r); }
    m68k::Cpu& core() { return cpu_; }
    m68k::Mc68881* fpu() { return hasFpu_ ? &fpu_ : nullptr; } // 68882 (68060 では nullptr)

    // 時刻。CPU のサイクル数 x cost_ に、ずれ (base_) と、まだ 1 サイクルにならない待ちの端数 (rest_) を足したもの
    uint64_t subCycles() const { return base_ + cpu_.cycles() * cost_ + rest_; }
    uint64_t cycles() const { return subCycles() / SUB; }
    // 命令の速さによらない待ちを足す。Bus の呼び出しの中からは、run() がその分だけ早く終わるように CPU にも足す
    void addSubCycles(uint64_t n) {
        n += rest_;
        cpu_.addCycles((int)(n / cost_));
        rest_ = (uint32_t)(n % cost_);
    }
    void shiftTime(uint64_t n) { base_ -= n * SUB; }
    // 命令の時間を 100/percent 倍にする (68030 は 100、68060 は SPEED060_MIN から、SPEED_MAX まで)。
    // メモリの待ち (setWaits()、setWaits060()) は命令の時間に入る
    void setSpeed(int percent);
    int speed() const { return speed_; }

    void setFastPage(bool supervisor, int page, const uint8_t* read, uint8_t* write) {
        cpu_.setFastPage(supervisor, page, read, write);
    }
    void clearFastPages() { cpu_.clearFastPages(); }
    // 本体の 16MB の外のメモリ (X68030 のハイメモリ、060turbo のローカルメモリ)。start と size は 1MB の倍数
    void setExtMemory(uint32_t start, uint32_t size, uint8_t* mem);

    // ステートの読み書き (yac_cpu32_state.cpp)。CPU、MMU、キャッシュ、68882 と時刻
    void state(StateIO& s);
    // 前のコアで保存したステートを移す。時刻は CPU の状態を読んだところで、残りはメモリを読み終えて、直接読み書きする
    // ページを決め直したあとに移す。キャッシュと ATC は空で始める。移せなければ理由を返す。m が nullptr なら、
    // メモリは読まずに、移せるかだけを確かめる
    void importPrevTime(uint64_t sub);
    const char* importPrev(m68k::Cpu020& prev, Machine* m);

    // 待ち (68030 のクロック数。非同期のバスサイクルの最短 3 クロックに足す分)
    struct Waits {
        uint8_t ramRead, ramWrite;   // 32 ビットのメモリ
        uint8_t vramRead, vramWrite; // グラフィック VRAM とテキスト VRAM (16 ビットのバス 1 回)
        uint8_t fpu;                 // 68882 のレジスタの読み書き 1 回
    };
    void setWaits(const Waits& w);
    // 68060 の待ち。どれも最短のバスサイクルに足すクロック数で、burst はラインの 2 本目から 4 本目の 1 本ごと。
    // bus は、本体のバスに出る読み書き 1 回に足す時間 (1/SUB サイクル単位)
    struct Waits060 {
        uint8_t mainRead, mainWrite, mainBurst;    // 本体のメモリと ROM
        uint8_t localRead, localWrite, localBurst; // ローカルメモリ
        uint8_t tvramRead;                         // テキスト VRAM の読み出し (16 ビット 1 回。Bus を通らないので、ここで足す)
        uint64_t bus;
    };
    void setWaits060(const Waits060& w);

    // 68060 のデータキャッシュは、書いた値をメモリに出さずに持っていることがある。DMAC が物理番地 a から n バイトを読む前に
    // snoopRead() (メモリに出す)、CPU のほかが書く前に snoopWrite() (キャッシュから消す) を呼ぶ。68030 では何もしない。
    // 戻り値 (メモリに出すときにバスエラーになったか) は見ない。RAM とローカルメモリは、スーパーバイザとして必ず書けるので、
    // エラーにならない (読めない番地は、キャッシュに入らない)。エラーになるのは ROM への書き込みがキャッシュに残っている
    // ときだけで、その値は、実機でもメモリに入らない
    void snoopRead(uint32_t a, uint32_t n) {
        if (p060_) (void)cpu_.cacheSnoopRead(a, n);
    }
    void snoopWrite(uint32_t a, uint32_t n) {
        if (p060_) (void)cpu_.cacheSnoopWrite(a, n);
    }
    // ホストが本体のメモリを見るとき。dst に読んである n バイト (番地 a から) のうち、キャッシュだけに新しい値がある所を、
    // その値にする。キャッシュの状態は変えないので、見てもその後の CPU の動きは変わらない
    void peekCache(uint32_t a, uint8_t* dst, uint32_t n);

private:
    struct Part060; // yac_cpu32_060.h
    struct Saved; // ステートに入れるもの全部
    void save(Saved& v) const;
    bool load(const Saved& v);
    void setSubCycles(uint64_t sub, uint32_t rest);
    enum : int { CLASS_RAM = 1, CLASS_VRAM = 2, CLASS_IO = 3, CLASS_LOCAL = 4, CLASS_TVRAM = 5 };
    template <class CPU> size_t giveBlocks(CPU& cpu, size_t n, size_t least);
    enum Where060 { MAIN, LOCAL, NONE };
    Where060 before060(uint32_t a, uint32_t n, bool write);

    uint8_t read8(uint32_t a, int fc) override;
    uint16_t read16(uint32_t a, int fc) override;
    void write8(uint32_t a, uint8_t v, int fc) override;
    void write16(uint32_t a, uint16_t v, int fc) override;
    bool peek32(uint32_t a, int fc, uint32_t& v) override { return bus_->peek32(a, fc, v); }
    int interruptAck(int level) override { return bus_->interruptAck(level); }
    void resetDevices() override;
    bool cpuSpaceRead(uint32_t a, int size, uint32_t& v) override;
    bool cpuSpaceWrite(uint32_t a, int size, uint32_t v) override;
    int portWidth(uint32_t a, int fc) override;
    bool cacheInhibit(uint32_t a, int fc) override;
    void passFpuTime();

    m68k::Bus* bus_;
    m68k::Cpu cpu_;
    m68k::Mc68881 fpu_{m68k::FpuModel::MC68882};
    uint64_t base_ = 0;    // 負のずれもある (2 の 64 乗で回る)
    uint32_t cost_ = SUB;  // CPU の 1 サイクルの時間 (1/SUB サイクル単位)
    uint32_t rest_ = 0;
    uint64_t fpuLast_ = 0; // FPU の時間を進めたときの cpu_.cycles()
    int speed_ = 100;
    uint8_t fpuWait_ = 0;
    bool hasFpu_, ok_ = false, ended_ = false;
    alignas(void*) unsigned char ext_[m68k::Cpu::extensionSize(1)]; // 細かく分ける 16MB は、ハイメモリの 1 つだけ (68030)
    Part060* p060_ = nullptr;
    size_t blockBytes_ = 0;
    uint8_t* blocks_ = nullptr; // 読み終えた命令を置くメモリ
};

} // namespace x68k
