// X68030 の構成のメモリマップ、CPU の選び方、バスエラーの試験。根拠:
// - NetBSD/x68k の machdep.c (1.235) の machine_set_model() (システムポート $E8E00B の値と、CPU とクロックの対応)、
//   memlist と setmemrange() (TS-6BE16 は $01000000 から 16MB。ふつうの X680x0 のハードウェアは 32 ビットのアドレスを区別しない)
// - Inside X68000 の図 1 のメモリマップ (PDF 24 ページ)
// - MC68030UM 8.2.1 と 8.2.2 (SSW と、SP+$10 のデータサイクルのフォールトアドレス。アドレスは 32 ビット)、
//   MC68000UM 3.1 と 6.3.9.1 (68000 のアドレスは 24 ビット。バスエラーのフレームの SP+2 がアクセスアドレス)
#include <string.h>

#include <initializer_list>

#include "test_check.h"
#include "x68k/machine.h"

namespace {

using x68k::Config;
using x68k::Machine;

// $FE0100 から始まる試験の IPL ROM。バスエラーになったら D7 = 1 にして止まり、最後まで来たら D6 = 1 にして止まる
struct Rom {
    uint8_t b[Machine::IPL_SIZE];
    uint32_t pos = 0x100;
    Rom() {
        memset(b, 0xff, sizeof b);
        put16(0x10000, 0);
        put16(0x10002, 0x2000);
        put16(0x10004, 0x00fe);
        put16(0x10006, 0x0100);
        put16(0x0f00, 0x7e01);
        put16(0x0f02, 0x60fe);
        code({0x21fc, 0x00fe, 0x0f00, 0x0008, 0x7c00, 0x7e00}); // move.l #$fe0f00,$8.w; moveq #0,d6; moveq #0,d7
    }
    void put16(uint32_t at, uint16_t v) {
        b[at] = (uint8_t)(v >> 8);
        b[at + 1] = (uint8_t)v;
    }
    void code(std::initializer_list<uint16_t> words) {
        for (uint16_t v : words) {
            put16(pos, v);
            pos += 2;
        }
    }
};

// --yac68k: 68030 を yac68k のコアで動かす
bool gYac = false;
Config withCore(Config c) {
    if (gYac && c.cpuModel != m68k::CpuModel::M68000) c.setCpu32Core(Config::Cpu32Core::YAC);
    return c;
}

struct Run {
    Machine* m;
    m68k::Registers r;
    Run(const Config& config, std::initializer_list<uint16_t> program) : m(new Machine(withCore(config))) {
        CHECK_EQ(m->ok(), true);
        Rom* rom = new Rom;
        rom->code(program);
        rom->code({0x7c01, 0x60fe});
        m->setIplRom(rom->b, sizeof rom->b);
        delete rom;
        m->powerOn();
        m->run(20000);
        m->getRegisters(r);
        CHECK_EQ(r.d[6] + r.d[7], 1); // 最後まで行ったか、バスエラーになったかのどちらか
    }
    ~Run() { delete m; }
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;
    bool fault() const { return r.d[7] == 1; }
    uint32_t peek32(uint32_t a) {
        uint32_t v = 0;
        bool ok = false;
        for (int i = 0; i < 4; i++) v = v << 8 | m->peek8(a + i, ok);
        return v;
    }
};

Config x68030(uint32_t highMB = 0) {
    Config c;
    CHECK_EQ(c.setCpu(68030), true);
    c.highMemSize = highMB << 20;
    return c;
}

// システムポートの値とクロック (NetBSD/x68k の machine_set_model())
void testModels() {
    printf("cpu selection: clock and system port\n");
    struct Model {
        int cpu, mhz;
        uint8_t port;
        uint32_t hz;
    };
    const Model models[] = {{68030, 0, 0xdc, 25000000}, {68000, 16, 0xfe, 16000000}, {68000, 10, 0xff, 10000000}};
    for (const Model& t : models) {
        Config c;
        CHECK_EQ(c.setCpu(t.cpu), true);
        if (t.mhz) CHECK_EQ(c.setClockMHz(t.mhz), true);
        Run run(c, {0x7000, 0x1039, 0x00e8, 0xe00b}); // moveq #0,d0; move.b $e8e00b,d0
        CHECK_EQ(run.fault(), false);
        CHECK_EQ(run.r.d[0], t.port);
        CHECK_EQ(run.m->cpuHz(), t.hz);
        CHECK_EQ(run.m->cpu020() != nullptr || run.m->yacCpu32() != nullptr, t.cpu == 68030);
    }
    // ない機種は選べず、設定も変わらない
    Config c = x68030();
    CHECK_EQ(c.setCpu(68010), false);
    CHECK_EQ(c.cpuHz, 25000000);
    CHECK_EQ(c.cpuModel == m68k::CpuModel::M68030, true);
    // X68030 のクロックは選べない
    for (int mhz : {10, 16, 24, 25, 50}) CHECK_EQ(c.setClockMHz(mhz), false);
    CHECK_EQ(c.cpuHz, 25000000);
}

// 設定の関数だけの約束: 選べないときは何も変えない。選び直したときに残す値と戻す値
void testSelection() {
    printf("cpu selection: values kept and reset\n");
    Config c;
    CHECK_EQ(c.setClockMHz(24), true);
    CHECK_EQ(c.cpuInfo, 0xfe);
    CHECK_EQ(c.setCpu(68000), true); // もう 68000 なので、クロックは残る
    CHECK_EQ(c.cpuHz, 24000000);
    CHECK_EQ(c.setClockMHz(10), true);
    CHECK_EQ(c.setClockMHz(25), false);
    CHECK_EQ(c.cpuHz, 10000000);
    CHECK_EQ(c.cpuInfo, 0xff);
    CHECK_EQ(c.setCpu(68060), true);
    CHECK_EQ(c.cpuHz, 50000000);
    CHECK_EQ(c.cpuInfo, 0xdc);
    CHECK_EQ(c.busWait060, 6);
    CHECK_EQ(c.busArea[Config::BUS_AREA_RTC].read.period, Config::BUS_SYNC_NS);
    CHECK_EQ(c.busArea[Config::BUS_AREA_RTC].read.pre, 0);
    CHECK_EQ(c.setClockMHz(75), true);
    CHECK_EQ(c.busWait060, 9);
    CHECK_EQ(c.setClockMHz(Config::CLOCK060_MIN - 1), false);
    CHECK_EQ(c.setClockMHz(Config::CLOCK060_MAX + 1), false);
    CHECK_EQ(c.setCpu(68060), true); // もう 68060 なので、クロックは残る
    CHECK_EQ(c.cpuHz, 75000000);
    CHECK_EQ(c.cpuInfo, 0xdc);
    CHECK_EQ(c.setCpu(68030), true);
    CHECK_EQ(c.cpuHz, 25000000);
    CHECK_EQ(c.busArea[Config::BUS_AREA_RTC].read.pre, 120); // 68030 の最短のバスサイクル (setBusSync())
    CHECK_EQ(c.setCpu(68000), true);
    CHECK_EQ(c.cpuHz, 16000000);
    CHECK_EQ(c.cpuInfo, 0xfe);
}

// 拡張メモリの大きさの直し方: その機種にないものは 0、上限と 1MB 単位
void testMemorySizes() {
    printf("memory sizes per model\n");
    struct Size {
        int cpu;
        uint32_t high, local, wantHigh, wantLocal;
    };
    const Size sizes[] = {
        {68000, 16u << 20, 1u << 20, 0, 0},
        {68030, 0x02345678, 1u << 20, 16u << 20, 0},
        {68030, 0x00234567, 0, 0x00200000, 0},
        {68030, 0x000fffff, 0, 0, 0},
        {68060, 16u << 20, 0x00180000, 0, 1u << 20},
    };
    for (const Size& s : sizes) {
        Config c;
        CHECK_EQ(c.setCpu(s.cpu), true);
        c.highMemSize = s.high;
        c.localMemSize = s.local;
        Machine* m = new Machine(withCore(c));
        CHECK_EQ(m->ok(), true);
        CHECK_EQ(m->config().highMemSize, s.wantHigh);
        CHECK_EQ(m->config().localMemSize, s.wantLocal);
        delete m;
    }
}

// 0 サイクル以下では走らせない。1 サイクルでも命令は 1 つ進む
void testRunLength() {
    printf("run length\n");
    for (int cpu : {68000, 68030, 68060}) {
        Config c;
        CHECK_EQ(c.setCpu(cpu), true);
        Run run(c, {});
        const uint64_t t = run.m->cycles();
        run.m->run(0);
        run.m->run(-1);
        run.m->run(INT64_MIN);
        CHECK_EQ(run.m->cycles(), t);
        run.m->run(1);
        CHECK_EQ(run.m->cycles() > t, true);
    }
}

// 内訳の測定: 区切りごとに 1 回は周辺機器を進める。区切りの上限は 68000 で 256 サイクル、X68030 で 640 サイクル
uint64_t gTicks = 0;
uint64_t tick() { return ++gTicks; }
void testProfile() {
    printf("profile counts\n");
    for (int cpu : {68000, 68030}) {
        Config c;
        CHECK_EQ(c.setCpu(cpu), true);
        Run run(c, {});
        x68k::Profile p;
        p.clock = tick;
        run.m->setProfile(&p);
        const uint64_t t = run.m->cycles();
        run.m->run(1000000);
        const uint64_t ran = run.m->cycles() - t;
        run.m->setProfile(nullptr);
        CHECK_EQ(p.syncs, p.slices); // この間、プログラムは周辺機器を読み書きしない
        CHECK_EQ(p.slices >= ran / (cpu == 68000 ? 256 + 16 : 640 + 16), true);
        CHECK_EQ(p.devices >= p.syncs, true);
    }
}

// 区切りの長さの上限 (docs/x68030.md): 68000 は 256 サイクル、68030 / 68060 は X68000 の時間で 25.6us。
// 1 ラスタの表示期間を長くして、画面の出来事では区切られない所を作り、周辺機器を進めた時刻の間隔の最大を見る
Machine* gSliceMachine = nullptr;
uint64_t gSliceLast = 0, gSliceLongest = 0;
uint64_t sliceClock() {
    const uint64_t now = gSliceMachine->cycles();
    if (now - gSliceLast > gSliceLongest) gSliceLongest = now - gSliceLast;
    gSliceLast = now;
    return now;
}
void testSliceLimit() {
    printf("longest slice\n");
    struct Limit {
        int cpu, mhz;
        uint64_t cycles;
    };
    const Limit limits[] = {{68000, 10, 256}, {68000, 16, 256}, {68030, 0, 640}, {68060, 50, 1280}, {68060, 75, 1920}};
    for (const Limit& t : limits) {
        Config c;
        CHECK_EQ(c.setCpu(t.cpu), true);
        if (t.mhz) CHECK_EQ(c.setClockMHz(t.mhz), true);
        Run run(c, {});
        const int sd = m68k::FC_SUPER_DATA;
        // 15kHz、256 ドット: 1 ラスタ (256 x 8 ドット) が約 420us、そのうち表示期間が約 310us
        run.m->write16(0xe80000, 255, sd); // R00 水平の全体
        run.m->write16(0xe80004, 10, sd);  // R02 表示の始まり
        run.m->write16(0xe80006, 200, sd); // R03 表示の終わり
        run.m->write16(0xe80028, 0, sd);   // R20
        run.m->run(run.m->cpuHz() / 100);  // 新しい設定のラスタに入るまで
        gSliceMachine = run.m;
        gSliceLast = run.m->cycles();
        gSliceLongest = 0;
        x68k::Profile p;
        p.clock = sliceClock;
        run.m->setProfile(&p);
        run.m->run(run.m->cpuHz() / 100);
        run.m->setProfile(nullptr);
        CHECK_EQ(gSliceLongest >= t.cycles && gSliceLongest < t.cycles + 16, true); // 超えるのは命令 1 つ分まで
    }
}

// DMA が OPM に書くと、周辺機器を進める処理の中から、もう一度進める処理に入る。内訳の回数には、外側だけを数える (決めごと。#639)
void testProfileNested() {
    printf("profile counts only the outermost sync\n");
    for (int cpu : {68000, 68030}) {
        Config c;
        CHECK_EQ(c.setCpu(cpu), true);
        Run run(c, {});
        const int sd = m68k::FC_SUPER_DATA;
        const uint32_t dma = 0xe84080; // チャネル 2
        const int count = 200;
        for (int i = 0; i < count; i++) run.m->write8(0x5000 + (uint32_t)i, (uint8_t)(i + 1), sd);
        run.m->write8(dma + 0x04, 0x00, sd); // DCR
        run.m->write8(dma + 0x05, 0x00, sd); // OCR: メモリ → デバイス、バイト、オートリクエストの限定速度
        run.m->write8(dma + 0x06, 0x04, sd); // SCR: メモリの番地だけ進む
        run.m->write16(dma + 0x0a, count, sd);
        run.m->write16(dma + 0x0c, 0x0000, sd);
        run.m->write16(dma + 0x0e, 0x5000, sd);
        run.m->write16(dma + 0x14, 0x00e9, sd); // OPM のアドレスのレジスタ ($E90001)
        run.m->write16(dma + 0x16, 0x0001, sd);
        run.m->write8(dma + 0x29, (uint8_t)sd, sd); // MFC
        run.m->write8(dma + 0x31, (uint8_t)sd, sd); // DFC
        run.m->write8(dma + 0x07, 0x80, sd);        // CCR: 開始 (REQG = 00 なので、周辺機器を進めるときに転送する)
        CHECK_EQ(run.m->read16(dma + 0x0a, sd), count);
        x68k::Profile p;
        p.clock = tick;
        run.m->setProfile(&p);
        run.m->run(1000000);
        run.m->setProfile(nullptr);
        CHECK_EQ(run.m->read16(dma + 0x0a, sd), 0); // 測っている間に全部転送した
        CHECK_EQ(run.m->sound().opm().address(), count);
        CHECK_EQ(p.syncs, p.slices);
    }
}

// 語の書き込みは上位のバイトが先 (決めごと。#639)。DMAC の SCR と CCR を 1 語で書くと、番地の進め方 (SCR) を決めてから
// 開始 (CCR の STR) する。REQG = 01 は開始を書いた中で最後まで転送するので、逆の順なら前の SCR (番地が進まない) で終わる
void testWordWriteOrder() {
    printf("word write: upper byte first\n");
    for (int cpu : {68000, 68030}) {
        Config c;
        CHECK_EQ(c.setCpu(cpu), true);
        Run run(c, {
            0x23fc, 0x1122, 0x3344, 0x0000, 0x5000,     // move.l #$11223344,$5000
            0x42b9, 0x0000, 0x6000,                     // clr.l $6000
            0x42b9, 0x0000, 0x6004,                     // clr.l $6004
            0x33fc, 0x0001, 0x00e8, 0x4084,             // move.w #$0001,$e84084 (DCR = 0、OCR = 1)
            0x4239, 0x00e8, 0x4086,                     // clr.b $e84086 (SCR = 0)
            0x33fc, 0x0004, 0x00e8, 0x408a,             // move.w #4,$e8408a (MTC)
            0x23fc, 0x0000, 0x5000, 0x00e8, 0x408c,     // move.l #$5000,$e8408c (MAR)
            0x23fc, 0x0000, 0x6000, 0x00e8, 0x4094,     // move.l #$6000,$e84094 (DAR)
            0x13fc, 0x0005, 0x00e8, 0x40a9,             // move.b #5,$e840a9 (MFC)
            0x13fc, 0x0005, 0x00e8, 0x40b1,             // move.b #5,$e840b1 (DFC)
            0x33fc, 0x0580, 0x00e8, 0x4086,             // move.w #$0580,$e84086 (SCR = 両方の番地が進む、CCR = 開始)
        });
        CHECK_EQ(run.fault(), false);
        CHECK_EQ(run.peek32(0x6000), 0x11002200); // 8 ビットのデバイス (DCR = 0) の番地は 2 ずつ進む
        CHECK_EQ(run.peek32(0x6004), 0x33004400);
    }
}

// ハイメモリは $01000000 から。端まで読み書きでき、本体のメモリとは別
void testHighMemory() {
    printf("high memory\n");
    Run full(x68030(16), {
        0x23fc, 0x1122, 0x3344, 0x0100, 0x0000,         // move.l #$11223344,$01000000
        0x23fc, 0x5566, 0x7788, 0x01ff, 0xfffc,         // move.l #$55667788,$01fffffc
        0x23fc, 0xcafe, 0xbabe, 0x0000, 0x4000,         // move.l #$cafebabe,$00004000
        0x23fc, 0x0bad, 0xf00d, 0x0100, 0x4000,         // move.l #$0badf00d,$01004000
        0x2039, 0x0100, 0x0000,                         // move.l $01000000,d0
        0x2239, 0x01ff, 0xfffc,                         // move.l $01fffffc,d1
        0x2439, 0x0000, 0x4000,                         // move.l $00004000,d2
        0x2639, 0x0100, 0x4000,                         // move.l $01004000,d3
        0x1839, 0x01ff, 0xffff,                         // move.b $01ffffff,d4
    });
    CHECK_EQ(full.fault(), false);
    CHECK_EQ(full.r.d[0], 0x11223344);
    CHECK_EQ(full.r.d[1], 0x55667788);
    CHECK_EQ(full.r.d[2], 0xcafebabe);
    CHECK_EQ(full.r.d[3], 0x0badf00d);
    CHECK_EQ(full.r.d[4] & 0xff, 0x88);
    CHECK_EQ(full.peek32(0x4000), 0xcafebabe);
    // 命令もハイメモリから読める: $01000100 に moveq #$33,d5; jmp (a0) を置いて飛ぶ
    Run code(x68030(1), {
        0x23fc, 0x7a33, 0x4ed0, 0x0100, 0x0100,         // move.l #$7a334ed0,$01000100
        0x41fa, 0x0008,                                 // lea (8+2,pc),a0 (jmp の次)
        0x4ef9, 0x0100, 0x0100,                         // jmp $01000100
    });
    CHECK_EQ(code.fault(), false);
    CHECK_EQ(code.r.d[5], 0x33);
}

// ハイメモリのないところは、上位 8 ビットを区別しない (本体の 16MB が見える)
void testUndecodedAddress() {
    printf("upper address byte is not decoded by the main board\n");
    for (uint32_t high : {0u, 1u}) {
        Run run(x68030(high), {
            0x23fc, 0x8765, 0x4321, 0x0000, 0x4000,     // move.l #$87654321,$00004000
            0x2039, 0x0200, 0x4000,                     // move.l $02004000,d0
            0x2239, 0xff00, 0x4000,                     // move.l $ff004000,d1
            0x33fc, 0xa55a, 0x8000, 0x4004,             // move.w #$a55a,$80004004
            0x7400, 0x1439, 0x03e8, 0xe00b,             // moveq #0,d2; move.b $03e8e00b,d2
            0x2639, 0xfffe, 0x0100,                     // move.l $fffe0100,d3 (IPL ROM の先頭の命令)
        });
        CHECK_EQ(run.fault(), false);
        CHECK_EQ(run.r.d[0], 0x87654321);
        CHECK_EQ(run.r.d[1], 0x87654321);
        CHECK_EQ(run.peek32(0x4004) >> 16, 0xa55a);
        CHECK_EQ(run.r.d[2], 0xdc);
        CHECK_EQ(run.r.d[3], 0x21fc00fe);
    }
    // ハイメモリをつないでいなければ、$01000000 も本体のメモリ
    Run none(x68030(0), {0x23fc, 0x1357, 0x2468, 0x0100, 0x4000}); // move.l #$13572468,$01004000
    CHECK_EQ(none.fault(), false);
    CHECK_EQ(none.peek32(0x4000), 0x13572468);
}

// バスエラー: X68030 ではフレームに 32 ビットのアドレスが入り、68000 では 24 ビットになる
void testFaultAddress() {
    printf("fault address width\n");
    struct Access {
        std::initializer_list<uint16_t> program;
        uint32_t fault;
        bool write;
    };
    const Access list[] = {
        {{0x1039, 0x1240, 0x0001}, 0x12400001, false},         // move.b $12400001,d0 (4MB の先)
        {{0x3039, 0x5640, 0x0002}, 0x56400002, false},         // move.w $56400002,d0
        {{0x2039, 0x5640, 0x0004}, 0x56400004, false},         // move.l $56400004,d0
        {{0x13c0, 0x9afe, 0x0001}, 0x9afe0001, true},          // move.b d0,$9afe0001 (ROM への書き込み)
        {{0x33c0, 0x9afe, 0x0002}, 0x9afe0002, true},          // move.w d0,$9afe0002
    };
    for (const Access& a : list) {
        Run on030(x68030(), a.program);
        CHECK_EQ(on030.fault(), true);
        const uint32_t sp = on030.r.ssp;
        CHECK_EQ((on030.peek32(sp + 6) >> 16) & 0x0fff, 8);       // ベクタ 2
        CHECK_EQ(on030.peek32(sp + 0x10), a.fault);               // データサイクルのフォールトアドレス
        CHECK_EQ((on030.peek32(sp + 0x0a) >> 16 & 0x40) == 0, a.write); // SSW の RW
        CHECK_EQ(on030.peek32(sp + 0x0a) >> 16 & 7, 5);           // スーパーバイザのデータ
        Run on000(Config(), a.program);
        CHECK_EQ(on000.fault(), true);
        CHECK_EQ(on000.peek32(on000.r.ssp + 2) & 0xffffff, a.fault & 0xffffff);
    }
}

// SRAM の終わり ($ED3FFF) をまたぐ語。後のバイト ($ED4000) には何もないので、バスエラーになる (Inside X68000 の図 1)
void testWordAcrossEnd() {
    printf("word across the end of the sram\n");
    Run read(x68030(), {0x3039, 0x00ed, 0x3fff}); // move.w $ed3fff,d0
    CHECK_EQ(read.fault(), true);
    Run write(x68030(), {0x13fc, 0x0031, 0x00e8, 0xe00d, 0x33fc, 0x1234, 0x00ed, 0x3fff}); // move.w #$1234,$ed3fff
    CHECK_EQ(write.fault(), true);
}

// 語の読み書きは上位のバイトが先の番地。68030 は奇数番地の語も読み書きできる
void testWordOrder() {
    printf("word access\n");
    Run run(x68030(), {
        0x33fc, 0x1234, 0x00ed, 0x0100,                 // move.w #$1234,$ed0100 (SRAM は書き込み禁止のまま: 変わらない)
        0x13fc, 0x0031, 0x00e8, 0xe00d,                 // move.b #$31,$e8e00d (SRAM の書き込みを許可)
        0x33fc, 0x5678, 0x00ed, 0x0102,                 // move.w #$5678,$ed0102
        0x33fc, 0x9abc, 0x00ed, 0x0105,                 // move.w #$9abc,$ed0105
        0x7000, 0x7200, 0x7400,
        0x3039, 0x00ed, 0x0102,                         // move.w $ed0102,d0
        0x3239, 0x00ed, 0x0105,                         // move.w $ed0105,d1
        0x1439, 0x00ed, 0x0103,                         // move.b $ed0103,d2
    });
    CHECK_EQ(run.fault(), false);
    CHECK_EQ(run.r.d[0], 0x5678);
    CHECK_EQ(run.r.d[1], 0x9abc);
    CHECK_EQ(run.r.d[2], 0x78);
    bool ok = false;
    CHECK_EQ(run.m->peek8(0xed0102, ok), 0x56);
    CHECK_EQ(run.m->peek8(0xed0105, ok), 0x9a);
    CHECK_EQ(run.m->peek8(0xed0106, ok), 0xbc);
    CHECK_EQ(run.m->peek8(0xed0100, ok) == 0x12, false);
}

// 時間: 走らせたサイクル数だけ CPU の時刻が進み、画面も同じ実時間で進む (68000 でも X68030 でも 1 秒のフレーム数は同じ)
void testTimeBase() {
    printf("frames per second do not depend on the cpu\n");
    uint64_t frames[2];
    for (int i = 0; i < 2; i++) {
        Config c;
        if (i) CHECK_EQ(c.setCpu(68030), true);
        Run run(c, {});
        const uint64_t c0 = run.m->cycles(), f0 = run.m->frameCount();
        run.m->run(run.m->cpuHz());
        const uint64_t ran = run.m->cycles() - c0;
        CHECK_EQ(ran >= run.m->cpuHz() && ran < run.m->cpuHz() + 1000u, true);
        frames[i] = run.m->frameCount() - f0;
    }
    CHECK_EQ(frames[0] >= 50 && frames[0] <= 65, true);
    CHECK_EQ(frames[1] + 1 >= frames[0] && frames[1] <= frames[0] + 1, true);
}

#ifndef PIX68K_NO_CPU020
// yac68k の 68030 の待ち。同じ読み (か書き) を続ける命令の時間を、待ちを 0 にしたときと比べる
void startYac(Machine& m) {
    static Rom rom;
    CHECK_EQ(m.ok(), true);
    m.setIplRom(rom.b, sizeof rom.b);
    m.powerOn();
}
uint64_t accessTime(const Config& c, uint32_t addr, bool write, int speed) {
    const int COUNT = 64;
    Machine m(c); // withCore() は MFP の待ちを既定に戻すので使わない
    startYac(m);
    for (uint32_t i = 0; i < COUNT; i++) m.write16(0x4000 + 2 * i, write ? 0x1080 : 0x1010, m68k::FC_SUPER_DATA); // MOVE.B D0,(A0) / (A0),D0
    m68k::Registers r;
    m.getRegisters(r);
    r.a[0] = addr;
    r.d[0] = 0;
    r.pc = 0x4000;
    r.prefetch[0] = r.prefetch[1] = write ? 0x1080 : 0x1010;
    r.sr = 0x2700;
    m.setRegisters(r);
    m.yacCpu32()->setSpeed(speed);
    const uint64_t t = m.yacCpu32()->subCycles();
    // 命令 1 つずつ進める。待ちの端数が次の命令に持ち越されなければ、合計が合わない
    for (int i = 0; i < COUNT; i++) m.yacCpu32()->core().step();
    m.getRegisters(r);
    CHECK_EQ(r.pc, 0x4000u + 2 * COUNT);
    return m.yacCpu32()->subCycles() - t;
}
void testYacWaits() {
    printf("wait states of the yac68k core\n");
    const uint64_t SUB = x68k::YacCpu32::SUB, COUNT = 64;
    Config base;
    CHECK_EQ(base.setCpu(68030), true);
    base.setCpu32Core(Config::Cpu32Core::YAC);
    CHECK_EQ(base.wait030[2], 6);
    CHECK_EQ(base.wait030[3], 6);
    Config none = base;
    none.wait030[2] = none.wait030[3] = 0;
    for (uint32_t addr : {0xc00000u, 0xe00000u}) {
        for (int w = 0; w < 2; w++) {
            const uint64_t t0 = accessTime(none, addr, w, 100);
            CHECK_EQ(accessTime(base, addr, w, 100) - t0, 6 * COUNT * SUB);
            // 読みと書きは別の値
            Config one = none;
            one.wait030[2 + w] = 5;
            CHECK_EQ(accessTime(one, addr, w, 100) - t0, 5 * COUNT * SUB);
            CHECK_EQ(accessTime(one, addr, !w, 100), accessTime(none, addr, !w, 100));
        }
    }
    // MFP の待ちは ns で決まり、命令の速さによらない。速さが 300 のときは、1 回の待ちが CPU のサイクルの整数倍にならない
    none = base;
    x68k::Config::BusTiming zero;
    none.busArea[Config::BUS_AREA_MFP].read = none.busArea[Config::BUS_AREA_MFP].write = zero;
    const uint64_t wait = 25 * Config::MFP_WAIT030_NS * SUB / 1000; // 25MHz
    for (int speed : {100, 300, 700}) {
        CHECK_EQ(speed == 100 || wait % (SUB * 100 / speed) != 0, true);
        for (int w = 0; w < 2; w++) {
            const uint32_t reg = 0xe8802f; // MFP の UDR (USART のデータ)
            CHECK_EQ(accessTime(base, reg, w, speed) - accessTime(none, reg, w, speed), wait * COUNT);
            Config one = none;
            (w ? one.busArea[Config::BUS_AREA_MFP].write : one.busArea[Config::BUS_AREA_MFP].read).pre = 400;
            CHECK_EQ(accessTime(one, reg, w, speed) - accessTime(none, reg, w, speed), (uint64_t)10 * SUB * COUNT);
            CHECK_EQ(accessTime(one, reg, !w, speed), accessTime(none, reg, !w, speed));
        }
    }
    // Machine の時刻にも同じだけ入る
    uint64_t cycles[2];
    for (int i = 0; i < 2; i++) {
        Machine m(i ? base : none);
        startYac(m);
        const uint64_t t = m.cycles();
        uint8_t v = 0;
        for (int k = 0; k < 4; k++) v |= m.read8(0xe8802f, m68k::FC_SUPER_DATA);
        (void)v;
        cycles[i] = m.cycles() - t;
    }
    CHECK_EQ(cycles[1] - cycles[0], 4 * wait / SUB);
}
// STOP の間は 4 クロックずつ進むので、指定した長さを最大 3 クロック超える (ずれは次の区切りで取り戻し、たまらない)
void testYacStop() {
    printf("time in STOP on the yac68k core\n");
    Config c;
    CHECK_EQ(c.setCpu(68030), true);
    c.setCpu32Core(Config::Cpu32Core::YAC);
    Machine m(c);
    startYac(m);
    m.write16(0x4000, 0x4e72, m68k::FC_SUPER_DATA); // STOP #$2700
    m.write16(0x4002, 0x2700, m68k::FC_SUPER_DATA);
    m68k::Registers r;
    m.getRegisters(r);
    r.pc = 0x4000;
    r.prefetch[0] = 0x4e72;
    r.prefetch[1] = 0x2700;
    r.sr = 0x2700;
    m.setRegisters(r);
    m.run(100);
    CHECK_EQ(m.yacCpu32()->core().stopped(), true);
    for (int n = 1; n < 200; n++) {
        const uint64_t t = m.cycles();
        m.run(n);
        const uint64_t ran = m.cycles() - t;
        CHECK_EQ(ran >= (uint64_t)n && ran <= (uint64_t)n + 3, true);
    }
}
#endif

} // namespace

int main(int argc, char** argv) {
    gYac = argc > 1 && !strcmp(argv[1], "--yac68k");
#ifdef PIX68K_NO_CPU020
    CHECK_EQ(Config::has020(), false);
    Config c;
    CHECK_EQ(c.setCpu(68030), false);
    CHECK_EQ(c.setCpu(68000), true);
    return finish();
#else
    CHECK_EQ(Config::has020(), true);
    testModels();
    testSelection();
    testMemorySizes();
    testRunLength();
    testProfile();
    testSliceLimit();
    testProfileNested();
    testHighMemory();
    testUndecodedAddress();
    testFaultAddress();
    testWordOrder();
    testWordWriteOrder();
    testWordAcrossEnd();
    testTimeBase();
    if (gYac) testYacWaits();
    if (gYac) testYacStop();
    return finish();
#endif
}
