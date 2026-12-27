// X68000 のメモリマップと周辺機器 (M2) のテスト。本物の ROM は使わず、テスト用の IPL ROM を組み立てて動かす
#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include <vector>

#include "old_stop_state_data.h"
#include "x68k/machine.h"
#include "x68k/max_speed.h"
#include "x68k/state.h"

namespace {

int failures = 0;

#define CHECK_EQ(a, b)                                                                                 \
    do {                                                                                               \
        unsigned long long va_ = (unsigned long long)(a), vb_ = (unsigned long long)(b);              \
        if (va_ != vb_) {                                                                              \
            printf("  %s:%d: %s == %s: got %llx, want %llx\n", __FILE__, __LINE__, #a, #b, va_, vb_); \
            failures++;                                                                                \
        }                                                                                              \
    } while (0)

// テスト用の IPL ROM ($FE0000-$FFFFFF)
struct Rom {
    uint8_t b[x68k::Machine::IPL_SIZE];
    uint32_t pos = 0x100; // 次に命令を置く位置 ($FE0100 から)
    Rom() {
        memset(b, 0xff, sizeof b);
        put32(0x10000, 0x00002000); // $FF0000: SSP
        put32(0x10004, 0x00fe0100); // $FF0004: PC
        // バスエラーの処理: D7 = 1 にして止まる
        put16(0x0f00, 0x7e01); // moveq #1,d7
        put16(0x0f02, 0x60fe); // bra.s *
        // MFP の割り込み (ベクタ $45) の処理: D5 = 1 にして止まる
        put16(0x0e00, 0x7a01); // moveq #1,d5
        put16(0x0e02, 0x60fe);
        // 最初にバスエラーのベクタを設定する
        code({0x21fc, 0x00fe, 0x0f00, 0x0008}); // move.l #$fe0f00,$8.w
    }
    void put16(uint32_t o, uint16_t v) {
        b[o] = (uint8_t)(v >> 8);
        b[o + 1] = (uint8_t)v;
    }
    void put32(uint32_t o, uint32_t v) {
        put16(o, (uint16_t)(v >> 16));
        put16(o + 2, (uint16_t)v);
    }
    void code(std::initializer_list<uint16_t> words) {
        for (uint16_t w : words) {
            put16(pos, w);
            pos += 2;
        }
    }
    // 最後まで来たら D6 = 1 にして止まる
    void end() { code({0x7c01, 0x60fe}); }
};

struct Result {
    uint32_t d5, d6, d7;
};

Result runRom(x68k::Machine& m, Rom& rom, int64_t cycles = 20000) {
    rom.end();
    m.setIplRom(rom.b, sizeof rom.b);
    m.powerOn();
    m.run(cycles);
    m68k::Registers r;
    m.getRegisters(r);
    return {r.d[5], r.d[6], r.d[7]};
}

// 1 命令だけ実行して、バスエラーになったかを返す
bool causesBusError(std::initializer_list<uint16_t> insn) {
    x68k::Machine m;
    Rom rom;
    rom.code(insn);
    Result r = runRom(m, rom);
    if (r.d7 == 0 && r.d6 == 0) {
        printf("  program did not finish\n");
        failures++;
    }
    return r.d7 == 1;
}

void testResetVector() {
    x68k::Machine m;
    Rom rom;
    runRom(m, rom, 0);
    m68k::Registers r;
    m.cpu().getRegisters(r);
    CHECK_EQ(r.ssp, 0x2000);
    CHECK_EQ(r.pc, 0xfe0100);
}

void testMemoryMapPeek() {
    x68k::Config cfg;
    cfg.internalScsi = x68k::Config::INTERNAL_SCSI_OFF; // 内蔵 SCSI のない機種
    x68k::Machine m(cfg);
    Rom rom;
    rom.b[0] = 0x12;
    m.setIplRom(rom.b, sizeof rom.b);
    uint8_t cg[x68k::Machine::CG_SIZE];
    memset(cg, 0, sizeof cg);
    cg[0] = 0x34;
    cg[sizeof cg - 1] = 0x56;
    CHECK_EQ(m.setCgRom(cg, sizeof cg), true);
    CHECK_EQ(m.setCgRom(cg, 100), false); // 大きさが違う
    bool ok;
    CHECK_EQ(m.peek8(0xfe0000, ok), 0x12);
    CHECK_EQ(ok, true);
    CHECK_EQ(m.peek8(0xf00000, ok), 0x34);
    CHECK_EQ(m.peek8(0xfbffff, ok), 0x56);
    // $FC0000-$FDFFFF は使われておらず、IPL ROM と同じものが読める (Inside X68000 の PDF 470 ページ。ch30_omake.sys は
    // バスエラーの用意をせずに $FC0024 を読んで、内蔵 SCSI の ROM があるかを見る)
    CHECK_EQ(m.peek8(0xfc0000, ok), 0x12);
    CHECK_EQ(ok, true);
    bool ok2 = false;
    CHECK_EQ(m.peek8(0xfdffff, ok), m.peek8(0xffffff, ok2));
    CHECK_EQ(ok, true);
    CHECK_EQ(ok2, true);
    m.peek8(0x3fffff, ok); // RAM 4MB の最後
    CHECK_EQ(ok, true);
    m.peek8(0x400000, ok); // RAM の外
    CHECK_EQ(ok, false);
    m.peek8(0xe00000, ok); // テキスト VRAM
    CHECK_EQ(ok, true);
    m.peek8(0xffffff, ok);
    CHECK_EQ(ok, true);
}

// 68000 の機種のメモリ: メイン RAM は 12MB まで ($000000-$BFFFFF)。アドレスバスは 24 ビットなので、ハイメモリを
// 頼んでも置かず ($01000000 は $000000 と同じ場所)、そこはバスエラーにならない
void testMemory68000() {
    x68k::Config cfg;
    cfg.ramSize = 12 << 20;
    cfg.highMemSize = 16 << 20; // 68000 では使わない
    x68k::Machine m(cfg);
    CHECK_EQ(m.ok(), true);
    Rom rom;
    rom.code({0x23fc, 0x1234, 0x5678, 0x0100, 0x0010}); // move.l #$12345678,$01000010
    rom.code({0x2038, 0x0010});                         // move.l $10.w,d0
    rom.code({0x1239, 0x00bf, 0xffff});                 // move.b $bfffff,d1 (12MB の最後)
    rom.code({0x2439, 0xff00, 0x0010});                 // move.l $ff000010,d2 (上の 8 ビットは出ない)
    Result r = runRom(m, rom);
    CHECK_EQ(r.d7, 0);
    CHECK_EQ(r.d6, 1);
    m68k::Registers regs;
    m.getRegisters(regs);
    CHECK_EQ(regs.d[0], 0x12345678);
    CHECK_EQ(regs.d[2], 0x12345678);
    bool ok;
    m.peek8(0xbfffff, ok);
    CHECK_EQ(ok, true);
}

void testBusErrors() {
    // RAM の外 (4MB の機械で $400000)
    CHECK_EQ(causesBusError({0x1039, 0x0040, 0x0000}), true); // move.b $400000,d0
    CHECK_EQ(causesBusError({0x1039, 0x003f, 0xffff}), false); // move.b $3fffff,d0
    // ROM への書き込み
    CHECK_EQ(causesBusError({0x13c0, 0x00fe, 0x0000}), true); // move.b d0,$fe0000
    CHECK_EQ(causesBusError({0x13c0, 0x00f0, 0x0000}), true); // move.b d0,$f00000 (CGROM)
    // 内蔵 SCSI の ROM がないときの $FC0000-$FDFFFF (Machine::fcRom())。off なら IPL ROM と同じものが見え (Inside X68000 の
    // PDF 470 ページ)、on ならバスエラー。auto は、見分けられない 68000 の IPL ROM (ここの試験用のもの) では off と同じで、SRAM の
    // ROM 起動の番地 ($ED000C) がこの範囲のときだけバスエラー (番地の上位 8 ビットは見ない)。書き込みはどれもバスエラー。
    // 本物の IPL ROM の起動は tests/x68k/ipl_fc.sh で見る。
    // ウェイトを入れるとき (68000 の既定) と入れないとき (読み出しが表 (updateFastPages) を通る) の両方で見る
    const struct {
        uint32_t boot;
        bool inFc;
    } boots[] = {{0, false}, {0x00bffffc, false}, {0x00ea0020, false}, {0x00fbffff, false}, {0x00fc0000, true},
                 {0x00fdffff, true}, {0x00fe0000, false}, {0x12fc0000, true}, {0x12ea0020, false}};
    for (bool waits : {true, false})
        for (auto mode : {x68k::Config::INTERNAL_SCSI_AUTO, x68k::Config::INTERNAL_SCSI_ON, x68k::Config::INTERNAL_SCSI_OFF})
            for (const auto& b : boots)
                for (uint32_t addr : {0x00fc0000u, 0x00fc0024u, 0x00fdfffcu}) {
                    const uint16_t hi = (uint16_t)(addr >> 16), lo = (uint16_t)addr;
                    for (bool write : {false, true}) {
                        x68k::Config cfg;
                        cfg.busWait68000 = waits;
                        cfg.internalScsi = mode;
                        x68k::Machine m(cfg);
                        for (int i = 0; i < 4; i++) m.sram()[0x0c + i] = (uint8_t)(b.boot >> (24 - 8 * i));
                        Rom rom;
                        rom.put32((addr + 0x20000) & 0x1ffff, 0x13579bdf);
                        if (addr == 0x00fc0000u) rom.put32(0, 0x00002000); // 先頭はリセットのベクタなので、その値で見る
                        if (write) rom.code({0x23c0, hi, lo}); // move.l d0,addr
                        else rom.code({0x2039, hi, lo});       // move.l addr,d0
                        const Result r = runRom(m, rom);
                        const bool mirror = mode == x68k::Config::INTERNAL_SCSI_OFF || (mode == x68k::Config::INTERNAL_SCSI_AUTO && !b.inFc);
                        CHECK_EQ(r.d7 == 1, write || !mirror);
                        if (!write && mirror) {
                            m68k::Registers regs;
                            m.getRegisters(regs);
                            bool ok;
                            const uint32_t same = (uint32_t)m.peek8(addr + 0x20000, ok) << 24 | (uint32_t)m.peek8(addr + 0x20001, ok) << 16 |
                                                  (uint32_t)m.peek8(addr + 0x20002, ok) << 8 | m.peek8(addr + 0x20003, ok);
                            CHECK_EQ(regs.d[0], same);
                        }
                    }
                }
    // 動かしている途中で SRAM の番地が変われば、すぐに切り替わる
    {
        x68k::Machine m;
        Rom rom;
        m.setIplRom(rom.b, sizeof rom.b);
        bool ok = false;
        for (bool in : {false, true, false}) {
            m.sram()[0x0c] = 0;
            m.sram()[0x0d] = in ? 0xfc : 0xea;
            m.peek8(0xfc0024, ok);
            CHECK_EQ(ok, !in);
        }
    }
#ifndef PIX68K_NO_CPU020
    // 68000 でなければ、auto はバスエラー
    {
        x68k::Config cfg;
        cfg.setCpu(68030);
        x68k::Machine m(cfg);
        Rom rom;
        m.setIplRom(rom.b, sizeof rom.b);
        bool ok = true;
        m.peek8(0xfc0024, ok);
        CHECK_EQ(ok, false);
    }
#endif
    // 機種はファイル全体の SHA-256 だけで見分ける
    using M = x68k::Machine;
    CHECK_EQ((int)M::iplModelOf("8ead1d0f4ebb9c59a7fa118596f819e191c310442a00c56ab5ec5e9e7a189677"), (int)M::IPL_WITHOUT_SCSI);
    CHECK_EQ((int)M::iplModelOf("743436ba571b73ba7d9e12cde2767d05f2885e1ec275fbc3cd0904994675b79a"), (int)M::IPL_WITH_SCSI);
    CHECK_EQ((int)M::iplModelOf("02ee212ef089924e760056dd5a481dc634da614a5c377899f1e379cec87b2e22"), (int)M::IPL_WITH_SCSI);
    CHECK_EQ((int)M::iplModelOf("0000000000000000000000000000000000000000000000000000000000000000"), (int)M::IPL_UNKNOWN);
    // ボードがない I/O
    CHECK_EQ(causesBusError({0x1039, 0x00ea, 0x0000}), true); // 外付け SCSI
    CHECK_EQ(causesBusError({0x1039, 0x00e9, 0xe000}), true); // 数値演算プロセッサ
    CHECK_EQ(causesBusError({0x1039, 0x00ea, 0xfa01}), true); // MIDI
    CHECK_EQ(causesBusError({0x1039, 0x00ec, 0x0000}), true); // ユーザー I/O
    CHECK_EQ(causesBusError({0x1039, 0x00ed, 0x4000}), true); // SRAM の外
    // つながっている I/O
    CHECK_EQ(causesBusError({0x1039, 0x00e8, 0x8001}), false); // MFP
    CHECK_EQ(causesBusError({0x1039, 0x00e8, 0xa001}), false); // RTC
    CHECK_EQ(causesBusError({0x1039, 0x00e8, 0xe00b}), false); // システムポート
    CHECK_EQ(causesBusError({0x1039, 0x00e9, 0x4001}), false); // FDC
    CHECK_EQ(causesBusError({0x1039, 0x00ed, 0x3fff}), false); // SRAM
    CHECK_EQ(causesBusError({0x1039, 0x00eb, 0x0000}), false); // スプライト
    // ユーザーモードからの I/O
    CHECK_EQ(causesBusError({0x027c, 0xdfff, 0x1039, 0x00e8, 0x8001}), true); // andi #$dfff,sr; move.b $e88001,d0
}

// ユーザ I/O 領域 ($EC0000-$ECFFFF) は、つないだボードをユーザモードからも使える (Inside X68000 の PDF 26 ページ)。
// 隣のスプライト ($EBFFFF まで) と SRAM ($ED0000 から) は、ユーザモードではバスエラーのまま
void testUserIo() {
    auto run = [](int cpu, bool boards, std::initializer_list<uint16_t> insn, bool user) {
        x68k::Config cfg;
        cfg.setCpu(cpu);
        x68k::Machine m(cfg);
        CHECK_EQ(m.ok(), true);
        if (boards) {
            CHECK_EQ(m.setMercury(true), true);
            CHECK_EQ(m.setNeptune(true), true);
        }
        Rom rom;
        if (user) rom.code({0x027c, 0xdfff}); // andi #$dfff,sr
        rom.code(insn);
        const Result r = runRom(m, rom);
        CHECK_EQ(r.d6 == 1 || r.d7 == 1, true); // 最後まで行ったか、バスエラーになった
        return r.d7 == 1;
    };
    const int cpus[] = {
        68000,
#ifndef PIX68K_NO_CPU020
        68030, 68060,
#endif
    };
    for (int cpu : cpus) {
        for (bool user : {false, true}) {
            CHECK_EQ(run(cpu, true, {0x4239, 0x00ec, 0xc0c3}, user), false);         // clr.b $ecc0c3 (68000 は読んでから書く)
            CHECK_EQ(run(cpu, true, {0x1039, 0x00ec, 0xc0c1}, user), false);         // move.b $ecc0c1,d0
            CHECK_EQ(run(cpu, true, {0x13fc, 0x0020, 0x00ec, 0xc0c9}, user), false); // move.b #$20,$ecc0c9
            CHECK_EQ(run(cpu, true, {0x3039, 0x00ec, 0xc080}, user), false);         // move.w $ecc080,d0
            CHECK_EQ(run(cpu, true, {0x33fc, 0x0000, 0x00ec, 0xc080}, user), false); // move.w #0,$ecc080
            CHECK_EQ(run(cpu, true, {0x1039, 0x00ec, 0xe000}, user), false);         // move.b $ece000,d0 (Neptune-X)
            // ボードの番地でないところと、ボードのないときは、どちらのモードでもバスエラー
            CHECK_EQ(run(cpu, true, {0x1039, 0x00ec, 0xc000}, user), true);
            CHECK_EQ(run(cpu, true, {0x1039, 0x00ec, 0x0000}, user), true);
            CHECK_EQ(run(cpu, false, {0x1039, 0x00ec, 0xc0c1}, user), true);
            CHECK_EQ(run(cpu, false, {0x13fc, 0x0020, 0x00ec, 0xc0c1}, user), true);
            // 両隣
            CHECK_EQ(run(cpu, true, {0x1039, 0x00eb, 0xffff}, user), user);
            CHECK_EQ(run(cpu, true, {0x13c0, 0x00eb, 0xffff}, user), user);
            CHECK_EQ(run(cpu, true, {0x1039, 0x00ed, 0x0000}, user), user);
            CHECK_EQ(run(cpu, true, {0x13c0, 0x00ed, 0x0000}, user), user); // スーパーバイザでは書き込み禁止で無視される
        }
    }
}

// FC2 ピンをカットした本体 (cut_fc2_pin=on) では、本体が CPU のユーザモードとスーパーバイザモードを
// 区別できないので、CPU のアクセスにスーパーバイザ保護 (Machine::userBlocked()) が働かない (Machine::busFc())。
// DMAC の転送は DMAC が自分の FC を出すので、今までどおり保護される。NetBSD の X サーバの
// ように、ユーザプロセスが /dev/grf を mmap して CRTC ($E80028 は R20) へ直接アクセスする OS では
// これが要る。カットしていない本体 (既定) の保護は testUserIo と testBusErrors が見る
void testCutFc2Pin() {
    auto run = [](int cpu, bool cut, std::initializer_list<uint16_t> insn, bool user) {
        x68k::Config cfg;
        cfg.setCpu(cpu);
        cfg.setCutFc2Pin(cut);
        x68k::Machine m(cfg);
        CHECK_EQ(m.ok(), true);
        Rom rom;
        if (user) rom.code({0x027c, 0xdfff}); // andi #$dfff,sr
        rom.code(insn);
        const Result r = runRom(m, rom);
        CHECK_EQ(r.d6 == 1 || r.d7 == 1, true);
        return r.d7 == 1;
    };
    const int cpus[] = {68000,
#ifndef PIX68K_NO_CPU020
        68030, 68060,
#endif
    };
    for (int cpu : cpus) {
        // カットしていない本体: ユーザモードからの I/O とエリアセットの範囲はバスエラー
        CHECK_EQ(run(cpu, false, {0x3039, 0x00e8, 0x0028}, true), true);  // move.w $e80028,d0 (CRTC R20)
        CHECK_EQ(run(cpu, false, {0x1039, 0x00e8, 0x8001}, true), true);  // move.b $e88001,d0 (MFP)
        CHECK_EQ(run(cpu, false, {0x1039, 0x0000, 0x0000}, true), true);  // move.b $000000,d0 (エリアセットの範囲)
        // カットした本体: ユーザモードでも読める
        CHECK_EQ(run(cpu, true, {0x3039, 0x00e8, 0x0028}, true), false);
        CHECK_EQ(run(cpu, true, {0x1039, 0x00e8, 0x8001}, true), false);
        CHECK_EQ(run(cpu, true, {0x1039, 0x0000, 0x0000}, true), false);
        // スーパーバイザモードでは、どちらでも読める
        CHECK_EQ(run(cpu, false, {0x3039, 0x00e8, 0x0028}, false), false);
        CHECK_EQ(run(cpu, true, {0x3039, 0x00e8, 0x0028}, false), false);
        // つながっていない場所は、カットしてもバスエラーのまま。$E9E000 は保護される I/O 領域で、数値演算
        // プロセッサボードをつないでいなければバスエラー (保護を外した先のデコードで止まる)
        CHECK_EQ(run(cpu, true, {0x1039, 0x00ec, 0x0000}, true), true); // move.b $ec0000,d0 (ボードなし)
        CHECK_EQ(run(cpu, true, {0x1039, 0x00e9, 0xe000}, true), true); // move.b $e9e000,d0
        CHECK_EQ(run(cpu, true, {0x3039, 0x00e9, 0xe000}, true), true); // move.w $e9e000,d0
        CHECK_EQ(run(cpu, true, {0x33c0, 0x00e9, 0xe000}, true), true); // move.w d0,$e9e000
        CHECK_EQ(run(cpu, false, {0x1039, 0x00e9, 0xe000}, false), true);
        // 書き込み: カットしていなければバスエラー。カットしていれば書けて、読み戻せる
        CHECK_EQ(run(cpu, false, {0x33fc, 0x0015, 0x00e8, 0x0028}, true), true); // move.w #$15,$e80028 (CRTC R20)
        CHECK_EQ(run(cpu, false, {0x13fc, 0x005a, 0x0000, 0x1000}, true), true); // move.b #$5a,$1000
        CHECK_EQ(run(cpu, false, {0x33fc, 0x1234, 0x0000, 0x1002}, true), true); // move.w #$1234,$1002
        {
            x68k::Config cfg;
            cfg.setCpu(cpu);
            cfg.setCutFc2Pin(true);
            x68k::Machine m(cfg);
            CHECK_EQ(m.ok(), true);
            Rom rom;
            rom.code({0x027c, 0xdfff});                     // andi #$dfff,sr
            rom.code({0x33fc, 0x0015, 0x00e8, 0x0028});     // move.w #$15,$e80028 (CRTC R20)
            rom.code({0x3239, 0x00e8, 0x0028});             // move.w $e80028,d1
            rom.code({0x13fc, 0x005a, 0x0000, 0x1000});     // move.b #$5a,$1000 (エリアセットの範囲)
            rom.code({0x33fc, 0x1234, 0x0000, 0x1002});     // move.w #$1234,$1002
            rom.code({0x3439, 0x0000, 0x1002});             // move.w $1002,d2
            const Result r = runRom(m, rom);
            CHECK_EQ(r.d6, 1u);
            CHECK_EQ(r.d7, 0u);
            m68k::Registers regs;
            m.getRegisters(regs);
            CHECK_EQ(regs.d[1] & 0xffff, 0x0015u);
            CHECK_EQ(regs.d[2] & 0xffff, 0x1234u);
            CHECK_EQ(m.read8(0x1000, m68k::FC_SUPER_DATA), 0x5a);
        }
        // 保護される I/O へのバイト書き込み (Machine::write8 を通る。$E8E001 はコントラスト)
        CHECK_EQ(run(cpu, false, {0x13c0, 0x00e8, 0xe001}, true), true); // move.b d0,$e8e001
        CHECK_EQ(run(cpu, true, {0x13c0, 0x00e8, 0xe001}, true), false);
#ifndef PIX68K_NO_FPU_BOARD
        // 数値演算プロセッサボードをつないだとき、CIR のワードの読み書き (read16 / write16 のボードの経路)
        for (bool cut : {false, true}) {
            for (int k = 0; k < 2; k++) {
                x68k::Config cfg;
                cfg.setCpu(cpu);
                cfg.setCutFc2Pin(cut);
                x68k::Machine m(cfg);
                CHECK_EQ(m.ok(), true);
                CHECK_EQ(m.setFpuBoards(1), true);
                Rom rom;
                rom.code({0x027c, 0xdfff}); // andi #$dfff,sr
                if (k == 0) rom.code({0x3039, 0x00e9, 0xe000}); // move.w $e9e000,d0 (応答 CIR)
                else rom.code({0x33fc, 0x0000, 0x00e9, 0xe002}); // move.w #0,$e9e002 (制御 CIR)
                const Result r = runRom(m, rom);
                CHECK_EQ(r.d7, cut ? 0u : 1u);
                CHECK_EQ(r.d6, cut ? 1u : 0u);
            }
        }
        // カットした本体のユーザモードでも、CIR のワードの読み書きは 16 ビットで 1 回 (バイトの読み書き 2 回に
        // 分かれない)。コマンド $0422 (FADD FP1,FP0) をワードで書くと、応答は $0900 のあと $0802。バイトに分かれると
        // $0404 と $2222 の 2 つのコマンドになり、応答の上位バイトを読んだ時点で次の応答へ進む
        {
            x68k::Config cfg;
            cfg.setCpu(cpu);
            cfg.setCutFc2Pin(true);
            x68k::Machine m(cfg);
            CHECK_EQ(m.ok(), true);
            CHECK_EQ(m.setFpuBoards(1), true);
            Rom rom;
            rom.code({0x027c, 0xdfff});                 // andi #$dfff,sr
            rom.code({0x33fc, 0x0422, 0x00e9, 0xe00a}); // move.w #$0422,$e9e00a (コマンド CIR)
            rom.code({0x3239, 0x00e9, 0xe000});         // move.w $e9e000,d1 (応答 CIR)
            rom.code({0x3439, 0x00e9, 0xe000});         // move.w $e9e000,d2
            const Result r = runRom(m, rom);
            CHECK_EQ(r.d6, 1u);
            CHECK_EQ(r.d7, 0u);
            m68k::Registers regs;
            m.getRegisters(regs);
            CHECK_EQ(regs.d[1] & 0xffff, 0x0900u);
            CHECK_EQ(regs.d[2] & 0xffff, 0x0802u);
        }
#endif
        // バスエラーの例外のフレームには、本体が見た FC ではなく CPU の FC (ユーザデータの 1) を積む
        {
            x68k::Config cfg;
            cfg.setCpu(cpu);
            cfg.setCutFc2Pin(true);
            x68k::Machine m(cfg);
            CHECK_EQ(m.ok(), true);
            Rom rom;
            rom.put16(0x0f00, 0x280f); // move.l sp,d4 (バスエラーの処理の先頭で、フレームの位置を残す)
            rom.put16(0x0f02, 0x7e01); // moveq #1,d7
            rom.put16(0x0f04, 0x60fe); // bra.s *
            rom.code({0x027c, 0xdfff});             // andi #$dfff,sr
            rom.code({0x1039, 0x00e9, 0xe000});     // move.b $e9e000,d0 (ボードなし)
            const Result r = runRom(m, rom);
            CHECK_EQ(r.d7, 1u);
            m68k::Registers regs;
            m.getRegisters(regs);
            const uint32_t sp = regs.d[4];
            const int fc = m68k::FC_SUPER_DATA;
            int frameFc;
            if (cpu == 68000) frameFc = m.read16(sp, fc) & 7;              // 最初の語の FC
            else if (cpu == 68030) frameFc = m.read16(sp + 0x0a, fc) & 7;  // SSW の FC
            else frameFc = (m.read16(sp + 0x0c, fc) & 7);                  // FSLW の TM (ビット 18-16)
            CHECK_EQ(frameFc, m68k::FC_USER_DATA);
        }
        // DMAC の転送は、DMAC が MFC / DFC / BFC の値を自分の FC として出す。CPU の FC2 ピンをカットしても、
        // ユーザの FC でエリアセットの範囲を読み書きする転送はエラーになる。チャネル 2、オートリクエスト (最大の速さ)
        // kind 0: エリアセットの範囲 ($001000) へ書く (DFC)、1: エリアセットの範囲から読む (MFC)、
        // 2: アレイチェーンの記述子をエリアセットの範囲 ($001000) から読む (BFC)
        for (bool cut : {false, true}) {
            for (int kind = 0; kind < 3; kind++) {
                for (int tfc : {m68k::FC_USER_DATA, m68k::FC_SUPER_DATA}) {
                    x68k::Config cfg;
                    cfg.setCpu(cpu);
                    cfg.setCutFc2Pin(cut);
                    x68k::Machine m(cfg);
                    CHECK_EQ(m.ok(), true);
                    Rom rom;
                    rom.code({0x60fe}); // bra.s *
                    runRom(m, rom, 1000);
                    const int fc = m68k::FC_SUPER_DATA;
                    const uint32_t src = kind == 1 ? 0x001000 : 0x100000;
                    const uint32_t dst = kind == 0 ? 0x001000 : 0x200000;
                    for (int i = 0; i < 4; i++) m.write8(src + i, (uint8_t)(0xa0 + i), fc);
                    const uint32_t b = 0xe84080; // チャネル 2
                    m.write8(b + 0x04, 0x00, fc);                     // DCR
                    m.write8(b + 0x05, kind == 2 ? 0x09 : 0x01, fc);  // OCR: メモリから DAR へ、バイト (2 はアレイチェーン)
                    m.write8(b + 0x06, 0x05, fc);                     // SCR: MAR と DAR を増やす
                    if (kind == 2) {
                        // 記述子 ($001000): MAR = $100000、4 バイト
                        m.write16(0x1000, 0x0010, fc);
                        m.write16(0x1002, 0x0000, fc);
                        m.write16(0x1004, 4, fc);
                        m.write16(b + 0x1a, 1, fc);      // BTC
                        m.write16(b + 0x1c, 0x0000, fc); // BAR = $001000
                        m.write16(b + 0x1e, 0x1000, fc);
                    } else {
                        m.write16(b + 0x0a, 4, fc); // MTC
                        m.write16(b + 0x0c, (uint16_t)(src >> 16), fc);
                        m.write16(b + 0x0e, (uint16_t)src, fc);
                    }
                    m.write16(b + 0x14, (uint16_t)(dst >> 16), fc);
                    m.write16(b + 0x16, (uint16_t)dst, fc);
                    m.write8(b + 0x29, (uint8_t)(kind == 1 ? tfc : fc), fc); // MFC
                    m.write8(b + 0x31, (uint8_t)(kind == 0 ? tfc : fc), fc); // DFC
                    m.write8(b + 0x39, (uint8_t)(kind == 2 ? tfc : fc), fc); // BFC
                    m.write8(b + 0x07, 0x80, fc);                            // CCR: 開始
                    m.run(20000);
                    const bool user = tfc == m68k::FC_USER_DATA;
                    const int before = failures;
                    CHECK_EQ(m.read8(b, fc) & 0x10, user ? 0x10 : 0x00); // CSR の ERR
                    CHECK_EQ(m.read8(b + 1, fc) != 0, user);             // CER
                    CHECK_EQ(m.read8(dst, fc) == 0xa0, !user);
                    if (failures != before) printf("  cpu %d cut %d kind %d fc %d\n", cpu, (int)cut, kind, tfc);
                }
            }
        }
    }
}

void testSramWriteProtect() {
    x68k::Machine m;
    Rom rom;
    rom.code({0x13fc, 0x005a, 0x00ed, 0x0010}); // move.b #$5a,$ed0010 (書き込み禁止なので無視される)
    rom.code({0x13fc, 0x0031, 0x00e8, 0xe00d}); // move.b #$31,$e8e00d (書き込み許可)
    rom.code({0x13fc, 0x00a5, 0x00ed, 0x0011}); // move.b #$a5,$ed0011
    Result r = runRom(m, rom);
    CHECK_EQ(r.d6, 1);
    CHECK_EQ(r.d7, 0);
    CHECK_EQ(m.sram()[0x10], 0x00);
    CHECK_EQ(m.sram()[0x11], 0xa5);
    CHECK_EQ(m.sramDirty(), true);
}

// SRAM のメインメモリの容量 ($ED0008) は、電源投入でつないだ容量 (既定 4MB) に合わせる
// (XEiJ の説明書の modifymemorysize)。合わせないと IPL ROM の初期値 (版で違い、1.0 は 1MB) のままになり、大きなプログラムがメモリ不足で実行できない
void testSramMemorySize() {
    // 初期化済みの SRAM (1MB) は、電源投入で 4MB に直る
    {
        x68k::Machine m;
        static const uint8_t kHead[12] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W', 0x00, 0x10, 0x00, 0x00};
        memcpy(m.sram(), kHead, sizeof kHead);
        m.sram()[0x0c] = 0x00;
        m.sram()[0x0d] = 0xbf;
        Rom rom;
        runRom(m, rom, 0);
        CHECK_EQ(m.sram()[8], 0x00);
        CHECK_EQ(m.sram()[9], 0x40);
        CHECK_EQ(m.sram()[10], 0x00);
        CHECK_EQ(m.sram()[11], 0x00);
        CHECK_EQ(m.sram()[0x0d], 0xbf); // ほかは変えない
        CHECK_EQ(m.sramDirty(), true);
    }
    // sram_memsize=keep (Config::fixSramMemorySize が false) なら、初期化済みの SRAM の 1MB は電源投入のあとも 1MB で、
    // SRAM は書き換えない (書き戻しも起きない)
    {
        x68k::Config keepCfg;
        keepCfg.fixSramMemorySize = false;
        x68k::Machine m(keepCfg);
        static const uint8_t kInit1M[12] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W', 0x00, 0x10, 0x00, 0x00};
        memcpy(m.sram(), kInit1M, sizeof kInit1M);
        Rom rom; // 命令は置かない
        runRom(m, rom, 0); // 電源投入だけ
        for (int k = 0; k < 4; k++) CHECK_EQ(m.sram()[8 + k], kInit1M[8 + k]);
        CHECK_EQ(m.sramDirty(), 0);
    }
    // sram_boot=rom$EA0020: 初期化済みの SRAM は、電源投入で起動装置と ROM の番地が変わる
    x68k::Config romCfg;
    romCfg.sramBootDevice = 0xa000;
    romCfg.sramBootAddress = 0xea0020;
    static const uint8_t kRomAddress[4] = {0x00, 0xea, 0x00, 0x20};
    {
        x68k::Machine m(romCfg);
        static const uint8_t kInit[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
        memcpy(m.sram(), kInit, sizeof kInit);
        Rom rom;
        runRom(m, rom, 0);
        for (int k = 0; k < 4; k++) CHECK_EQ(m.sram()[0x0c + k], kRomAddress[k]);
        CHECK_EQ(m.sram()[0x18], 0xa0);
        CHECK_EQ(m.sram()[0x19], 0x00);
        CHECK_EQ(m.sramDirty(), true);
    }
    // sram_boot=ram$ED0100: SRAM 起動の番地 ($ED0010) を変え、ROM 起動の番地は変えない
    {
        x68k::Config ramCfg;
        ramCfg.sramBootDevice = 0xb000;
        ramCfg.sramBootAddress = 0xed0100;
        x68k::Machine m(ramCfg);
        static const uint8_t kInit[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
        memcpy(m.sram(), kInit, sizeof kInit);
        Rom rom;
        runRom(m, rom, 0);
        CHECK_EQ(m.sram()[0x0d], 0x00);
        CHECK_EQ(m.sram()[0x11], 0xed);
        CHECK_EQ(m.sram()[0x12], 0x01);
        CHECK_EQ(m.sram()[0x18], 0xb0);
    }
    // 起動の警告が見る内容は、powerOn() の前でも上書き後のもの。SRAM 自体は変えない
    {
        x68k::Machine m(romCfg); // 空の SRAM
        uint8_t head[x68k::Machine::SRAM_HEAD_SIZE];
        m.sramHeadWithBootOverride(head);
        CHECK_EQ(head[0], 0x82);
        for (int k = 0; k < 4; k++) CHECK_EQ(head[0x0c + k], kRomAddress[k]);
        CHECK_EQ(head[0x18], 0xa0);
        CHECK_EQ(m.sram()[0x18], 0x00);
        CHECK_EQ(m.sramDirty(), false);
    }
    // sram_boot=std と空の SRAM: IPL ROM の初期値のままになるので、初期化されていない内容を返す
    {
        x68k::Config stdCfg;
        stdCfg.sramBootDevice = 0;
        x68k::Machine m(stdCfg);
        uint8_t head[x68k::Machine::SRAM_HEAD_SIZE];
        m.sramHeadWithBootOverride(head);
        CHECK_EQ(memcmp(head, m.sram(), sizeof head), 0);
    }
    // sram_boot=scsi2: 番地はつながっている SCSI で決める。外付けボードがあれば $EA0028、内蔵 SCSI だけなら $FC0008、
    // どちらもなければ (scsi_ex=on でボードの ROM が読めなかったときも) SRAM を変えない
    {
        x68k::Config scsiCfg;
        scsiCfg.sramBootDevice = 0xa000;
        scsiCfg.sramBootAddress = 0xea0028; // 使わない
        scsiCfg.sramBootScsiId = 2;
        static const uint8_t kInit[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
        static uint8_t rom[x68k::Machine::SCSI_ROM_SIZE];
        memset(rom, 0x4e, sizeof rom);
        uint8_t head[x68k::Machine::SRAM_HEAD_SIZE];
        {
            x68k::Machine m(scsiCfg);
            memcpy(m.sram(), kInit, sizeof kInit);
            CHECK_EQ(m.sramBootScsiMissing(), true);
            m.sramHeadWithBootOverride(head);
            CHECK_EQ(memcmp(head, m.sram(), sizeof head), 0);
            m.powerOn();
            CHECK_EQ(m.sram()[0x18], 0x00);
            CHECK_EQ(m.sram()[0x0d], 0x00);
        }
        {
            x68k::Machine m(scsiCfg);
            memcpy(m.sram(), kInit, sizeof kInit);
            CHECK_EQ(m.setScsiRom(rom, sizeof rom), true);
            CHECK_EQ(m.sramBootScsiMissing(), false);
            m.powerOn();
            static const uint8_t kInternal[4] = {0x00, 0xfc, 0x00, 0x08};
            for (int k = 0; k < 4; k++) CHECK_EQ(m.sram()[0x0c + k], kInternal[k]);
            CHECK_EQ(m.sram()[0x18], 0xa0);
        }
        {
            x68k::Machine m(scsiCfg);
            memcpy(m.sram(), kInit, sizeof kInit);
            CHECK_EQ(m.setScsiRom(rom, sizeof rom), true);
            CHECK_EQ(m.setScsiExRom(rom, 8192), true);
            m.powerOn();
            static const uint8_t kExternal[4] = {0x00, 0xea, 0x00, 0x28};
            for (int k = 0; k < 4; k++) CHECK_EQ(m.sram()[0x0c + k], kExternal[k]);
        }
    }
}

// 空の SRAM の初期化。IPL ROM の代わりに、記録した書き込み (2026-12-27) をバスから書く。番地と順番は記録のとおり。
// $ED001A〜$ED005A の値は仮のもので、あとの区間の一部は省いた
struct SramWrites {
    x68k::Machine& m;
    int left; // あと何バイト書いたら止めるか (途中で電源を切る試験)。負なら止めない
    void gate(uint8_t v) {
        if (left != 0) m.write8(0xe8e00d, v, m68k::FC_SUPER_DATA);
    }
    void put(uint32_t offset, uint8_t v) {
        if (left == 0) return;
        if (left > 0) left--;
        m.write8(0xed0000 + offset, v, m68k::FC_SUPER_DATA);
    }
    void put32(uint32_t offset, uint32_t v) {
        for (int i = 0; i < 4; i++) put(offset + (uint32_t)i, (uint8_t)(v >> (24 - 8 * i)));
    }
};

enum class InitRom { V10, XVI, X68030, V16 }; // Compact の書き込みは XVI と同じ

uint32_t initRomMemory(InitRom rom, uint32_t ram) {
    return rom == InitRom::V10 ? 0x100000 : rom == InitRom::XVI ? 0x200000 : rom == InitRom::X68030 ? 0x400000 : ram;
}

// IPL ROM と同じく、識別子があれば初期化しない。stopAfter バイト書いたら止める (負なら止めない)。
// 戻り値は、最初の許可の区間で (止めなければ) 書くバイト数。1.6 があとで書き直す分は数えない
int initSram(x68k::Machine& m, InitRom rom, int stopAfter = -1) {
    static const uint8_t kMagic[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
    if (memcmp(m.sram(), kMagic, 8) == 0) return 0;
    SramWrites w{m, stopAfter};
    w.gate(0x31);
    int count = 0;
    const auto head = [&](uint32_t memory) {
        for (int i = 0; i < 8; i++) w.put((uint32_t)i, kMagic[i]);
        w.put32(0x08, memory);
        w.put32(0x0c, rom == InitRom::V10 ? 0x00bffffc : 0x00fc0000);
        w.put32(0x10, 0x00ed0100);
        w.put32(0x14, 0xffffffff);
        w.put(0x18, 0);
        w.put(0x19, 0);
        for (uint32_t i = 0x1a; i <= 0x5a; i++) w.put(i, 0x4e);
        count += 0x5b;
    };
    if (rom == InitRom::X68030 || rom == InitRom::V16) {
        for (uint32_t i = 0; i < 0x100; i++) w.put(i, 0);
        count += 0x100;
    }
    head(rom == InitRom::V16 ? 0xc00000 : initRomMemory(rom, m.config().ramSize));
    if (rom == InitRom::V16) {
        w.put32(0x08, m.config().ramSize);
        w.put32(0x0c, 0x00fc0000);
        w.put(0x5a, 0);
        count += 9;
    }
    w.put(0x100, 0);
    w.put(0x101, 0);
    count += 2;
    w.gate(0x00);
    if (rom == InitRom::V16) { // あとで、今の値をそのまま書き直す
        w.gate(0x31);
        for (uint32_t i = 0; i < 0x2710; i++) w.put(i, m.sram()[i]);
        w.gate(0x00);
    }
    return count;
}

uint32_t sram32(x68k::Machine& m, uint32_t o) {
    return (uint32_t)m.sram()[o] << 24 | (uint32_t)m.sram()[o + 1] << 16 | (uint32_t)m.sram()[o + 2] << 8 | m.sram()[o + 3];
}
uint32_t sram16(x68k::Machine& m, uint32_t o) { return (uint32_t)m.sram()[o] << 8 | m.sram()[o + 1]; }

struct SramCase {
    InitRom rom;
    int cpu;
    uint32_t ram;
    bool fix;
    int32_t device; // sram_boot= (-1 なら指定なし)
    uint8_t fill;   // 空の SRAM の中身
};

x68k::Config sramConfig(const SramCase& k) {
    x68k::Config c;
    CHECK_EQ(c.setCpu(k.cpu), true);
    c.ramSize = k.ram;
    c.fixSramMemorySize = k.fix;
    c.sramBootDevice = k.device;
    c.sramBootAddress = k.device == 0xb000 ? 0xed0200 : 0xea0020;
    return c;
}

// 初期化のあとの値
void checkSramSettings(x68k::Machine& m, const SramCase& k) {
    const uint32_t init = initRomMemory(k.rom, k.ram);
    CHECK_EQ(sram32(m, 0x08), k.fix ? k.ram : init);
    CHECK_EQ(sram16(m, 0x18), k.device < 0 ? 0 : k.device);
    CHECK_EQ(sram32(m, 0x0c), k.device == 0xa000 ? 0xea0020 : k.rom == InitRom::V10 ? 0xbffffc : 0xfc0000);
    CHECK_EQ(sram32(m, 0x10), k.device == 0xb000 ? 0xed0200 : 0xed0100);
    CHECK_EQ(m.sram()[0x90], k.cpu == 68060 ? 3 : k.rom == InitRom::X68030 || k.rom == InitRom::V16 ? 0 : k.fill);
    CHECK_EQ(m.sram()[0x1a], 0x4e); // ほかの初期値もそろっている
    CHECK_EQ(m.sram()[0x59], 0x4e);
    CHECK_EQ(m.sramDirty(), true);
}

// SWITCH.X のように、初期化のあとに書く
void userWritesSram(x68k::Machine& m) {
    SramWrites w{m, -1};
    w.gate(0x31);
    w.put32(0x08, 0x00300000);
    w.put32(0x0c, 0x00e90000);
    w.put32(0x10, 0x00ed0300);
    w.put(0x18, 0x90);
    w.put(0x19, 0x70);
    w.put(0x90, 1);
    w.gate(0x00);
}
void checkUserSram(x68k::Machine& m) {
    CHECK_EQ(sram32(m, 0x08), 0x300000);
    CHECK_EQ(sram32(m, 0x0c), 0xe90000);
    CHECK_EQ(sram32(m, 0x10), 0xed0300);
    CHECK_EQ(sram16(m, 0x18), 0x9070);
    CHECK_EQ(m.sram()[0x90], 1);
}

std::vector<SramCase> sramCases() {
    std::vector<SramCase> v;
    const struct { InitRom rom; int cpu; } kMachines[] = {{InitRom::V10, 68000}, {InitRom::XVI, 68000}, {InitRom::X68030, 68030},
                                                         {InitRom::X68030, 68060}, {InitRom::V16, 68060}};
    for (const auto& k : kMachines) {
        if (k.cpu != 68000 && !x68k::Config::has020()) continue;
        for (uint32_t mb : {2u, 4u, 12u})
            for (int fix = 0; fix < 2; fix++)
                for (int32_t device : {-1, 0, 0x9070, 0xa000, 0xb000})
                    v.push_back({k.rom, k.cpu, mb << 20, fix != 0, device, (uint8_t)(mb == 4 ? 0xff : 0x00)});
    }
    return v;
}

void testSramInit() {
    for (const SramCase& k : sramCases()) {
        const int before = failures;
        x68k::Machine m(sramConfig(k));
        memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
        m.powerOn();
        initSram(m, k.rom);
        checkSramSettings(m, k);
        userWritesSram(m);
        checkUserSram(m);
        // 電源を入れ直すと、中身のある SRAM として扱う ($ED0090 は変えない)
        m.powerOn();
        CHECK_EQ(initSram(m, k.rom), 0);
        CHECK_EQ(sram32(m, 0x08), k.fix ? k.ram : 0x300000);
        CHECK_EQ(sram16(m, 0x18), k.device < 0 ? 0x9070 : k.device);
        CHECK_EQ(m.sram()[0x90], 1);
        if (failures != before) printf("  rom %d cpu %d ram %x fix %d device %x\n", (int)k.rom, k.cpu, k.ram, k.fix, k.device);
    }
}

// 初期化の途中のどこで電源を入れ直しても、最後は同じ値になる
void testSramInitPowerCycle() {
    for (const SramCase& k : sramCases()) {
        if (k.ram != 0x400000 || (k.device != 0xa000 && k.device != -1)) continue;
        const int before = failures;
        x68k::Machine m(sramConfig(k));
        memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
        m.powerOn();
        const int total = initSram(m, k.rom);
        for (int stop = 1; stop <= total; stop++) {
            memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
            m.powerOn();
            initSram(m, k.rom, stop);
            m.powerOn();
            initSram(m, k.rom);
            checkSramSettings(m, k);
            if (failures != before) {
                printf("  rom %d cpu %d fix %d device %x stop %d\n", (int)k.rom, k.cpu, k.fix, k.device, stop);
                break;
            }
        }
    }
    // 起動装置の初期値が 0 でないとき: sram_boot= の指定がなければそのまま、std (0) を指定すれば 0 にする
    for (int32_t device : {-1, 0}) {
        x68k::Machine b(sramConfig({InitRom::V10, 68000, 0x400000, true, device, 0xff}));
        memset(b.sram(), 0xff, x68k::Machine::SRAM_SIZE);
        b.powerOn();
        initSram(b, InitRom::V10, 0x5b); // 許可を閉じる前まで
        SramWrites bw{b, -1};
        bw.put(0x18, 0x90);
        bw.put(0x19, 0x70);
        bw.gate(0x00);
        CHECK_EQ(sram16(b, 0x18), device < 0 ? 0x9070 : 0);
        CHECK_EQ(sram32(b, 0x08), 0x400000);
    }
    // sram_boot=scsi2: 番地はつながっている SCSI で決まる。どちらもなければ、IPL ROM が書いた値のまま
    static uint8_t scsiRom[x68k::Machine::SCSI_ROM_SIZE];
    memset(scsiRom, 0x4e, sizeof scsiRom);
    for (int scsi = 0; scsi < 3; scsi++) { // 0 = なし、1 = 内蔵、2 = 内蔵と外付け
        x68k::Config c;
        c.sramBootDevice = 0xa000;
        c.sramBootScsiId = 2;
        x68k::Machine b(c);
        if (scsi >= 1) CHECK_EQ(b.setScsiRom(scsiRom, sizeof scsiRom), true);
        if (scsi == 2) CHECK_EQ(b.setScsiExRom(scsiRom, 8192), true);
        b.powerOn();
        initSram(b, InitRom::V10);
        CHECK_EQ(sram16(b, 0x18), scsi == 0 ? 0 : 0xa000);
        CHECK_EQ(sram32(b, 0x0c), scsi == 0 ? 0xbffffc : scsi == 1 ? 0xfc0008 : 0xea0028);
        CHECK_EQ(sram32(b, 0x08), 0x400000);
    }
    // 許可を開けて閉じただけ、識別子のない書き込みだけでは、何も入れない
    x68k::Machine m;
    m.powerOn();
    SramWrites w{m, -1};
    w.gate(0x31);
    w.put(0x40, 0x12);
    w.gate(0x00);
    CHECK_EQ(sram32(m, 0x08), 0);
    initSram(m, InitRom::V10);
    CHECK_EQ(sram32(m, 0x08), 0x400000);
}

// 空の SRAM で電源を入れたあとに、環境が中身のある SRAM を写す (libretro 版の起動の順番)。中身のある SRAM として扱う
void testSramCopiedAfterPowerOn() {
    for (const SramCase& k : sramCases()) {
        if (k.ram != 0x400000) continue;
        const int before = failures;
        // 保存してあった SRAM: 初期化のあと、利用者が書いたもの
        x68k::Machine saved(sramConfig(k));
        saved.powerOn();
        initSram(saved, k.rom);
        userWritesSram(saved);
        saved.sram()[0x3000] = 0xa5; // IPL ROM が書かない所の、利用者のデータ
        // 電源を入れ直したあとの、あるべき中身
        x68k::Machine want(sramConfig(k));
        memcpy(want.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
        want.powerOn();
        x68k::Machine count(sramConfig(k));
        count.powerOn();
        const int total = initSram(count, k.rom);
        const bool clears = k.rom == InitRom::X68030 || k.rom == InitRom::V16; // 先に $100 バイトを 0 にする
        const int id = clears ? 0x100 : 0;
        // 写すまでに CPU が書いたバイト数: 何もしない、識別子の途中まで、識別子がそろった、許可が閉じる直前、初期化が終わった
        for (int ran : {0, id + 7, id + 8, total, -1}) {
            for (int cycle = 0; cycle < 2; cycle++) { // 写したあとに電源を入れ直すか
                x68k::Machine m(sramConfig(k));
                memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
                m.powerOn();
                if (ran) initSram(m, k.rom, ran);
                memcpy(m.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
                if (cycle) {
                    m.powerOn();
                    CHECK_EQ(initSram(m, k.rom), 0); // 識別子が残っている
                    CHECK_EQ(sram32(m, 0x08), k.fix ? k.ram : 0x300000);
                    CHECK_EQ(sram16(m, 0x18), k.device < 0 ? 0x9070 : k.device);
                    CHECK_EQ(m.sram()[0x90], 1);
                    CHECK_EQ(m.sram()[0x59], 0x4e);
                    CHECK_EQ(memcmp(m.sram(), want.sram(), x68k::Machine::SRAM_SIZE), 0);
                }
                // 入れ直さなくても、利用者があとで書いた値は変えない
                userWritesSram(m);
                checkUserSram(m);
                CHECK_EQ(memcmp(m.sram(), saved.sram(), 8), 0);
            }
        }
        // CPU が何バイト書いたところで写しても、電源を入れ直すと、写した中身が残る
        for (int stop = 1; stop <= total && failures == before; stop++) {
            x68k::Machine m(sramConfig(k));
            memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
            m.powerOn();
            initSram(m, k.rom, stop);
            memcpy(m.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
            m.powerOn();
            CHECK_EQ(memcmp(m.sram(), want.sram(), x68k::Machine::SRAM_SIZE), 0);
            if (failures != before) printf("  stop %d\n", stop);
        }
        // 識別子がそろってから許可が閉じるまで
        for (int stop : {id + 8, total}) {
            // 違うのが 1 バイトだけでも、写されたと分かる。CPU がそのバイトを書いたあとでも同じ
            for (bool overwritten : {false, true}) {
                x68k::Machine m(sramConfig(k));
                memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
                m.powerOn();
                initSram(m, k.rom, stop);
                m.sram()[x68k::Machine::SRAM_SIZE - 1] ^= 0xff;
                if (overwritten) SramWrites{m, -1}.put(x68k::Machine::SRAM_SIZE - 1, k.fill);
                m.powerOn();
                CHECK_EQ(initSram(m, k.rom), 0);
                CHECK_EQ(m.sram()[x68k::Machine::SRAM_SIZE - 1], overwritten ? k.fill : (uint8_t)~k.fill);
            }
            // 写したあとに許可が閉じても、設定の値は入れない (次に電源を入れたときに入る)
            {
                x68k::Machine m(sramConfig(k));
                m.powerOn();
                initSram(m, k.rom, stop);
                memcpy(m.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
                SramWrites{m, -1}.gate(0x00);
                CHECK_EQ(memcmp(m.sram(), saved.sram(), x68k::Machine::SRAM_SIZE), 0);
                m.powerOn();
                CHECK_EQ(memcmp(m.sram(), want.sram(), x68k::Machine::SRAM_SIZE), 0);
            }
            // 空の SRAM を写したら、次の初期化で設定の値が入る (電源を入れ直しても、入れ直さなくても)
            for (bool cycle : {false, true}) {
                x68k::Machine m(sramConfig(k));
                memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
                m.powerOn();
                initSram(m, k.rom, stop);
                memset(m.sram(), k.fill, x68k::Machine::SRAM_SIZE);
                if (cycle) m.powerOn();
                initSram(m, k.rom);
                checkSramSettings(m, k);
            }
        }
        if (failures != before) printf("  rom %d cpu %d fix %d device %x\n", (int)k.rom, k.cpu, k.fix, k.device);
    }
}

// ステートの中の、SRAM の次の場所。SRAM の最後のバイトだけを変えて保存し、違う所から探す
size_t sramStateSpace(x68k::Machine& m, uint32_t version) {
    std::vector<uint8_t> a(x68k::stateSize(m)), b(a.size());
    size_t n = 0;
    CHECK_EQ(x68k::saveState(m, a.data(), a.size(), n, version), true);
    uint8_t& last = m.sram()[x68k::Machine::SRAM_SIZE - 1];
    last ^= 0xff;
    CHECK_EQ(x68k::saveState(m, b.data(), b.size(), n, version), true);
    last ^= 0xff;
    size_t i = 64; // ヘッダ (CRC がある) の次から
    while (i < n && a[i] == b[i]) i++;
    CHECK_EQ(i < n, true);
    return i + 1;
}

// 中身を書き換えたステートの CRC-32 (+56) を直す
void fixStateCrc(uint8_t* data, size_t size) {
    uint32_t crc = 0xffffffff;
    for (size_t i = 64; i < size; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xedb88320 : 0);
    }
    crc = ~crc;
    for (int i = 0; i < 4; i++) data[56 + i] = (uint8_t)(crc >> (8 * i));
}

void testSramInitState() {
    const SramCase k = {InitRom::V10, 68000, 0x400000, true, 0xa000, 0xff};
    std::vector<uint8_t> file(32 << 20);
    uint8_t junk = 0;
    const auto save = [&](x68k::Machine& m, uint32_t version) {
        size_t n = 0;
        CHECK_EQ(x68k::saveState(m, file.data(), file.size(), n, version), true);
        // 前の版のこの場所に何が入っていても、結果は変わらない
        if (!x68k::stateHasSramInit(version)) {
            const size_t bytes = version < x68k::STATE_SRAM_BOOT ? 2 : 2 + x68k::STATE_SRAM_BOOT_BYTES;
            memset(&file[sramStateSpace(m, version)], junk, bytes);
            fixStateCrc(file.data(), n);
        }
        return n;
    };
    const auto load = [&](x68k::Machine& m, size_t n) {
        const char* why = nullptr;
        CHECK_EQ(x68k::loadState(m, file.data(), n, why), true);
        if (why) printf("  %s\n", why);
    };
    const uint32_t versions[] = {27, 28, 30, 31, 32, 33, x68k::STATE_VERSION};
    for (uint32_t version : versions) {
        for (int fill : {0x00, 0x01, 0xff}) {
            junk = (uint8_t)fill;
            // 初期化の前に保存した
            x68k::Machine a(sramConfig(k));
            memset(a.sram(), k.fill, x68k::Machine::SRAM_SIZE);
            a.powerOn();
            size_t n = save(a, version);
            {
                x68k::Machine b(sramConfig(k)); // 識別子があり、初期化の終わった Machine に読む
                b.powerOn();
                initSram(b, k.rom);
                load(b, n);
                initSram(b, k.rom);
                checkSramSettings(b, k);
            }
            // 初期化が終わって、利用者が書いたあとに保存した
            initSram(a, k.rom);
            userWritesSram(a);
            n = save(a, version);
            {
                x68k::Machine b(sramConfig(k)); // 初期化の前の Machine に読む
                memset(b.sram(), k.fill, x68k::Machine::SRAM_SIZE);
                b.powerOn();
                load(b, n);
                checkUserSram(b);
                userWritesSram(b);
                checkUserSram(b);
            }
        }
    }
    // 前の版で、識別子を書いたあと、許可を閉じる前に保存した。初期化は終わっているとみなし、書かれた値を変えない
    for (uint32_t version : {27u, 28u, 30u, 31u, 33u}) {
        x68k::Machine a(sramConfig(k));
        memset(a.sram(), k.fill, x68k::Machine::SRAM_SIZE);
        a.powerOn();
        initSram(a, k.rom, 0x5b);
        junk = 0xff;
        const size_t n = save(a, version);
        x68k::Machine b(sramConfig(k));
        b.powerOn();
        load(b, n);
        SramWrites{b, -1}.gate(0x00);
        CHECK_EQ(sram32(b, 0x08), 0x100000);
        CHECK_EQ(sram16(b, 0x18), 0);
        CHECK_EQ(sram32(b, 0x0c), 0xbffffc);
        userWritesSram(b);
        checkUserSram(b);
    }
    // 初期化の途中 (識別子を書いたあと) に保存した。続きを書いて、許可を閉じる
    for (uint32_t version : {32u, x68k::STATE_VERSION}) {
        for (int stop : {8, 10, 0x19, 0x5b}) {
            x68k::Machine a(sramConfig(k));
            memset(a.sram(), k.fill, x68k::Machine::SRAM_SIZE);
            a.powerOn();
            initSram(a, k.rom, stop);
            const size_t n = save(a, version);
            x68k::Machine b(sramConfig(k));
            b.powerOn();
            load(b, n);
            SramWrites w{b, -1};
            w.put32(0x08, 0x00100000);
            w.put(0x200, 0x5a); // 設定で決まらない番地。許可も復元されていれば残る
            w.gate(0x00);
            CHECK_EQ(b.sram()[0x200], 0x5a);
            CHECK_EQ(sram32(b, 0x08), k.ram);
            CHECK_EQ(sram16(b, 0x18), 0xa000);
            CHECK_EQ(sram32(b, 0x0c), 0xea0020);
            userWritesSram(b);
            checkUserSram(b);
            // 途中のステートを読んだあとに電源を入れ直す
            load(b, n);
            b.powerOn();
            initSram(b, k.rom);
            checkSramSettings(b, k);
            // 中身のある SRAM を、途中のステートを読んだあとに写すか (0)、写してから保存して読む (1)。どちらも、電源を
            // 入れ直しても、許可が閉じても、写した中身が残る
            x68k::Machine saved(sramConfig(k));
            saved.powerOn();
            initSram(saved, k.rom);
            userWritesSram(saved);
            saved.sram()[0x3000] = 0xa5;
            x68k::Machine want(sramConfig(k));
            memcpy(want.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
            want.powerOn();
            for (int when = 0; when < 2; when++) {
                for (bool closes : {false, true}) {
                    x68k::Machine c(sramConfig(k)), d(sramConfig(k));
                    c.powerOn();
                    d.powerOn();
                    initSram(c, k.rom, stop);
                    if (when == 1) memcpy(c.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
                    load(d, save(c, version));
                    if (when == 0) memcpy(d.sram(), saved.sram(), x68k::Machine::SRAM_SIZE);
                    if (closes) {
                        SramWrites{d, -1}.gate(0x00);
                        CHECK_EQ(memcmp(d.sram(), saved.sram(), x68k::Machine::SRAM_SIZE), 0);
                    }
                    d.powerOn();
                    CHECK_EQ(memcmp(d.sram(), want.sram(), x68k::Machine::SRAM_SIZE), 0);
                }
            }
        }
    }
    // 前の版で、識別子がそろってから許可が閉じるまでに保存した。容量と起動装置は、次に電源を入れたときに入る
    for (uint32_t version : {27u, 28u, 30u, 31u, 33u}) {
        x68k::Machine a(sramConfig(k)), b(sramConfig(k));
        a.powerOn();
        initSram(a, k.rom, 0x5b);
        load(b, save(a, version));
        SramWrites{b, -1}.gate(0x00);
        b.powerOn();
        CHECK_EQ(initSram(b, k.rom), 0); // SRAM は消えない
        CHECK_EQ(sram32(b, 0x08), k.ram);
        CHECK_EQ(sram16(b, 0x18), 0xa000);
        CHECK_EQ(sram32(b, 0x0c), 0xea0020);
    }
}

void testCpuInfo() {
    x68k::Machine m;
    Rom rom;
    rom.code({0x1039, 0x00e8, 0xe00b}); // move.b $e8e00b,d0
    runRom(m, rom);
    m68k::Registers r;
    m.cpu().getRegisters(r);
    CHECK_EQ(r.d[0] & 0xff, 0xfe); // XVI (16MHz)
}

// RAM の $10000 で STOP #$2004 を繰り返す ROM。レベル 7 の割り込みで起きると、処理ルーチンが D1 を 1 増やし、積まれた PC を
// D2 に入れて戻り、D0 を 1 増やしてまた止まる。old_stop_state_data.h を作ったときのものなので、変えないこと
void stopRom(Rom& rom) {
    rom.code({0x23fc, 0x4e72, 0x2004, 0x0001, 0x0000,  // move.l #$4e722004,$10000: stop #$2004
              0x23fc, 0x5280, 0x60f8, 0x0001, 0x0004,  // move.l #$528060f8,$10004: addq.l #1,d0 / bra.s $10000
              0x23fc, 0x5281, 0x242f, 0x0001, 0x0010,  // move.l #$5281242f,$10010: addq.l #1,d1 / move.l 2(sp),d2
              0x23fc, 0x0002, 0x4e73, 0x0001, 0x0014,  // move.l #$00024e73,$10014: rte
              0x21fc, 0x0001, 0x0010, 0x007c,          // move.l #$10010,$7c.w (レベル 7 のオートベクタ)
              0x4ef9, 0x0001, 0x0000});                // jmp $10000
}

void testMfpTimerInterrupt() {
    // タイマ C (4MHz / 200 / 200 = 100Hz) の割り込みがベクタ $45 で入る
    x68k::Machine m;
    Rom rom;
    rom.code({0x21fc, 0x00fe, 0x0e00, 0x0114}); // move.l #$fe0e00,$114.w (ベクタ $45)
    rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
    rom.code({0x13fc, 0x0020, 0x00e8, 0x8009}); // IERB = $20 (タイマ C)
    rom.code({0x13fc, 0x0020, 0x00e8, 0x8015}); // IMRB = $20
    rom.code({0x13fc, 0x00c8, 0x00e8, 0x8023}); // TCDR = 200
    rom.code({0x13fc, 0x0070, 0x00e8, 0x801d}); // TCDCR = $70 (プリスケーラ 200)
    rom.code({0x46fc, 0x2000});                 // move.w #$2000,sr (割り込みを許可)
    rom.code({0x60fe});                         // bra.s *
    Result r = runRom(m, rom, 16000000 / 200); // 5ms: まだ入らない
    CHECK_EQ(r.d5, 0);
    m.run(16000000 / 100); // さらに 10ms
    m68k::Registers regs;
    m.cpu().getRegisters(regs);
    CHECK_EQ(regs.d[5], 1);
}

// 本体につないだ 68000 の、STOP と割り込みのサイクル数 (#630、#631)。割り込みは、ベクタつきが 44、オートベクタが 48
void testStopAndInterruptCycles() {
    x68k::Machine m;
    Rom rom;
    stopRom(rom);
    runRom(m, rom, 2000);
    CHECK_EQ(m.cpu().stopped(), true);
    // メモリのリフレッシュの待ちが 45 サイクルごとに 1 入る (Machine::refreshWait())。何回か測って最も小さい値を見る
    uint64_t stop = ~0ull, autoVec = ~0ull;
    for (int i = 0; i < 20; i++) {
        m.cpu().setIPL(7);
        uint64_t c = m.cycles();
        m.run(1);
        autoVec = std::min(autoVec, m.cycles() - c);
        m.cpu().setIPL(0);
        for (int k = 0; k < 10 && !m.cpu().stopped(); k++) {
            c = m.cycles();
            m.run(1);
        }
        CHECK_EQ(m.cpu().stopped(), true);
        stop = std::min(stop, m.cycles() - c);
    }
    CHECK_EQ(autoVec, 48 + 1); // 45 サイクルより長いので、待ちが必ず入る
    CHECK_EQ(stop, 4);

    // MFP のタイマ C (ベクタ $45)。処理ルーチンは RAM の $10010 の rte
    x68k::Machine m2;
    Rom rom2;
    rom2.code({0x33fc, 0x4e73, 0x0001, 0x0010});         // move.w #$4e73,$10010
    rom2.code({0x33fc, 0x60fe, 0x0001, 0x0000});         // move.w #$60fe,$10000: bra.s *
    rom2.code({0x21fc, 0x0001, 0x0010, 0x0114});         // move.l #$10010,$114.w
    rom2.code({0x13fc, 0x0040, 0x00e8, 0x8017});         // VR = $40
    rom2.code({0x13fc, 0x0020, 0x00e8, 0x8009});         // IERB = $20 (タイマ C)
    rom2.code({0x13fc, 0x0020, 0x00e8, 0x8015});         // IMRB = $20
    rom2.code({0x13fc, 0x0001, 0x00e8, 0x8023});         // TCDR = 1
    rom2.code({0x13fc, 0x0070, 0x00e8, 0x801d});         // TCDCR = $70 (プリスケーラ 200。50us ごと)
    rom2.code({0x46fc, 0x2000, 0x4ef9, 0x0001, 0x0000}); // move.w #$2000,sr / jmp $10000
    runRom(m2, rom2, 2000);
    uint64_t vec = ~0ull;
    for (int i = 0; i < 4000; i++) {
        m68k::Registers r;
        const uint64_t c = m2.cycles();
        m2.run(1);
        m2.getRegisters(r);
        if (r.pc == 0x10010) vec = std::min(vec, m2.cycles() - c);
    }
    CHECK_EQ(vec == 44 || vec == 44 + 1, true); // 割り込みがリフレッシュの待ちと毎回重なることがあるので、45 も認める
}

// 動いているタイマのプリスケーラの分周比を変える。MC68901 のデータシート (Timers、Delay Mode): 最初のタイムアウトは
// 1 から 200 クロックの間の決まらない時刻、そのあとは正しい間隔。数えかけが新しい分周比を超えていても、
// カウンタが一度にいくつも進むことはない
void testMfpPrescalerChange() {
    x68k::Mfp mfp{};
    mfp.reset(); // レジスタを初期値にする (タイマは止まっている)
    const int TACR = 12, TCDCR = 14, TADR = 15, TCDR = 17, TDDR = 18;
    mfp.write(TADR, 100);
    mfp.write(TACR, 0x07); // 1/200 で動かす: 150 クロックではまだ 1 回も数えない
    mfp.advance(150);
    CHECK_EQ(mfp.read(TADR), 100);
    mfp.write(TACR, 1); // 1/4: 数えかけの 150 は 4 を超えているので、数え直す
    mfp.advance(3);
    CHECK_EQ(mfp.read(TADR), 100);
    mfp.advance(1); // 1/4 で数え直して 4 クロック目
    CHECK_EQ(mfp.read(TADR), 99);
    // 大きい分周比に変えるときは、数えかけを引き継ぐ
    mfp.advance(3);
    mfp.write(TACR, 2); // 1/10
    mfp.advance(6);
    CHECK_EQ(mfp.read(TADR), 99);
    mfp.advance(1); // 引き継いだ 3 と合わせて 10 クロック目
    CHECK_EQ(mfp.read(TADR), 98);
    // そのあとは正しい間隔
    mfp.advance(10);
    CHECK_EQ(mfp.read(TADR), 97);
    // 数えかけが新しい分周比とちょうど同じときも、数え直す
    mfp.write(TACR, 0);
    mfp.write(TADR, 100);
    mfp.write(TACR, 7); // 1/200
    mfp.advance(10);
    mfp.write(TACR, 2); // 1/10: 数えかけは 10
    mfp.advance(9);
    CHECK_EQ(mfp.read(TADR), 100);
    mfp.advance(1);
    CHECK_EQ(mfp.read(TADR), 99);
    // 1 つ手前 (9) なら引き継いで、次の 1 クロックで数える
    mfp.write(TACR, 7);
    mfp.advance(9);
    mfp.write(TACR, 2);
    mfp.advance(1);
    CHECK_EQ(mfp.read(TADR), 98);
    // タイマ C / D (TCDCR)
    mfp.write(TCDR, 50);
    mfp.write(TDDR, 60);
    mfp.write(TCDCR, 0x77); // どちらも 1/200
    mfp.advance(199);
    mfp.write(TCDCR, 0x15); // C は 1/4、D は 1/64
    mfp.advance(3);
    CHECK_EQ(mfp.read(TCDR), 50);
    CHECK_EQ(mfp.read(TDDR), 60);
    mfp.advance(1);
    CHECK_EQ(mfp.read(TCDR), 49);
    CHECK_EQ(mfp.read(TDDR), 60);
    mfp.advance(60);
    CHECK_EQ(mfp.read(TDDR), 59);
}

void testFrames() {
    // V-DISP が 1 フレームに 1 回立ち上がり、GPIP4 に見える
    x68k::Machine m;
    Rom rom;
    rom.code({0x60fe});
    runRom(m, rom, 0);
    uint64_t f0 = m.frameCount();
    m.runFrame();
    m.runFrame();
    CHECK_EQ(m.frameCount() - f0, 2);
    // 1 フレームの長さ (55.46Hz) がおおむね合っている
    uint64_t c0 = m.cpu().cycles();
    m.runFrame();
    uint64_t c = m.cpu().cycles() - c0;
    CHECK_EQ(c > 16000000 / 56 && c < 16000000 / 55, true);
}

// 68000 の速さ (Machine::setCpuSpeed): 1 フレームに実行する命令の数は速さに比例して増え、1 フレームの長さ
// (X68000 のクロックのサイクル数) と周辺機器の時間は変わらない。速さ 100 に戻せば前と同じに動く
void testCpuSpeed68000() {
    x68k::Machine m;
    Rom rom;
    // 数えるループ。I/O (MFP の GPIP) を読むので、区切りの途中でも周辺機器を進める
    rom.code({0x5280,                 // addq.l #1,d0
              0x4a39, 0x00e8, 0x8001, // tst.b $e88001
              0x60f6});               // bra.s 先頭
    runRom(m, rom, 0);
    CHECK_EQ(m.cpuSpeed(), 100);
    m.runFrame();
    auto frame = [&](uint64_t& cycles) {
        m68k::Registers r;
        m.getRegisters(r);
        const uint32_t d0 = r.d[0];
        const uint64_t c0 = m.cycles(), f0 = m.frameCount();
        m.runFrame();
        CHECK_EQ(m.frameCount() - f0, 1);
        cycles = m.cycles() - c0;
        m.getRegisters(r);
        return r.d[0] - d0;
    };
    uint64_t c100, c300, cBack;
    const uint32_t n100 = frame(c100);
    m.setCpuSpeed(300);
    CHECK_EQ(m.cpuSpeed(), 300);
    m.runFrame(); // フレームの途中で変えた分を除く
    const uint32_t n300 = frame(c300);
    // 1 フレームの長さはサイクル数で数えて変わらない (runFrame() はラスタ 1 本分ずつ進めるので、
    // フレームの終わりがラスタ 1 本分 (約 1000 サイクル) ほどずれてよい)
    const uint64_t tol = c100 / 100;
    CHECK_EQ(c300 + tol > c100 && c300 < c100 + tol, true);
    // 命令の数はおよそ 3 倍
    CHECK_EQ(n300 > n100 * 29 / 10 && n300 < n100 * 31 / 10, true);
    // 割り切れない速さと上限でも、命令の数は速さに比例し、フレームの長さは変わらない (どちらも 2% まで)
    for (int sp : {137, x68k::Machine::SPEED_MAX}) {
        m.setCpuSpeed(sp);
        CHECK_EQ(m.cpuSpeed(), sp);
        m.runFrame();
        uint64_t c;
        const uint64_t n = frame(c);
        const uint64_t want = (uint64_t)n100 * (uint64_t)sp / 100;
        CHECK_EQ(n * 50 > want * 49 && n * 50 < want * 51, true);
        CHECK_EQ(c + tol > c100 && c < c100 + tol, true);
    }
    // 範囲の外は丸める
    m.setCpuSpeed(50);
    CHECK_EQ(m.cpuSpeed(), 100);
    m.setCpuSpeed(100000);
    CHECK_EQ(m.cpuSpeed(), x68k::Machine::SPEED_MAX);
    m.setCpuSpeed(100);
    m.runFrame();
    const uint32_t nBack = frame(cBack);
    CHECK_EQ(cBack + tol > c100 && cBack < c100 + tol, true);
    CHECK_EQ(nBack + n100 / 100 > n100 && nBack < n100 + n100 / 100, true);
}

// 68000 の速さを変えて動かしたとき、STOP で待っている間は X68000 の時間のまま進めるが、割り込みで起きたあとの
// 割り込みの処理と命令には速さを掛ける
void testCpuSpeedStopWake() {
    x68k::Machine m;
    Rom rom;
    rom.code({0x4e72, 0x2700}); // stop #$2700 (割り込みはレベル 7 (NMI) だけ受け付ける)
    runRom(m, rom, 2000);
    CHECK_EQ(m.cpu().stopped(), true);
    m.setCpuSpeed(x68k::Machine::SPEED_MAX);
    // 割り込みがなければ、待っている間も X68000 の時間で進む
    uint64_t c0 = m.cycles();
    m.run(1000);
    CHECK_EQ(m.cycles() - c0 >= 1000 && m.cycles() - c0 < 1010, true);
    CHECK_EQ(m.cpu().stopped(), true);
    // NMI で起きる: 割り込みの処理 (48 サイクル) は 1/64 になる
    m.cpu().setIPL(7);
    c0 = m.cycles();
    m.run(1);
    CHECK_EQ(m.cpu().stopped(), false);
    CHECK_EQ(m.cycles() - c0 <= 2, true);
}

// 68000 の速さを変えて動かしたとき、区切りの途中で I/O を読んでも周辺機器の時間は戻らない。
// MFP のタイマ A (1/4、1MHz で減る) のカウンタを読み続け、値が増える (時間が戻る) ことがないかを見る
void testCpuSpeedMonotonic() {
    for (int sp : {137, 300, x68k::Machine::SPEED_MAX}) {
        x68k::Machine m;
        Rom rom;
        rom.code({0x13fc, 0x0000, 0x00e8, 0x801f, // move.b #0,$e8801f (TADR。0 は 256)
                  0x13fc, 0x0001, 0x00e8, 0x8019, // move.b #1,$e88019 (TACR: ディレイモード、1/4)
                  0x41f9, 0x0001, 0x0000,         // lea $10000,a0
                  0x323c, 0x0f9f,                 // move.w #3999,d1
                  0x10f9, 0x00e8, 0x801f,         // move.b $e8801f,(a0)+
                  0x51c9, 0xfff8});               // dbra d1,前の行
        runRom(m, rom, 0);
        m.setCpuSpeed(sp);
        for (int i = 0; i < 100; i++) {
            m68k::Registers r;
            m.getRegisters(r);
            if (r.d[6] == 1) break;
            m.run(100000);
        }
        m68k::Registers r;
        m.getRegisters(r);
        CHECK_EQ(r.d[6], 1);
        bool ok = true;
        unsigned prev = 0, total = 0, bad = 0;
        for (uint32_t i = 0; i < 4000; i++) {
            const unsigned v = m.peek8(0x10000 + i, ok);
            if (i > 0) {
                const unsigned down = (prev - v) & 0xff; // 減った数 (256 で 1 周する)
                if (down >= 64) bad++;                  // 増えた (時間が戻った) か、飛びすぎた
                total += down;
            }
            prev = v;
        }
        CHECK_EQ(ok, true);
        CHECK_EQ(bad, 0u);
        CHECK_EQ(total > 0, true);
    }
}

// 68000 の速さを変えて動かしたときの時間の端数はステートに入る: 同じ速さの別の Machine に読めば、同じ時刻で進む
void testCpuSpeedState() {
    auto setup = [](x68k::Machine& m) {
        Rom rom;
        rom.code({0x5280,                 // addq.l #1,d0
                  0x4a39, 0x00e8, 0x8001, // tst.b $e88001
                  0x60f6});               // bra.s 先頭
        runRom(m, rom, 0);
        m.setCpuSpeed(300);
    };
    x68k::Machine a, b;
    setup(a);
    setup(b);
    a.run(12345);
    for (int i = 0; i < 7; i++) a.run(1); // 端数を 0 でなくする
    const size_t cap = x68k::stateSize(a) + 4096; // 版 4 の並びは、SPC の状態が今より大きい
    uint8_t* buf = new uint8_t[cap];
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf, cap, n), true);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    bool same = true;
    for (int i = 0; i < 20; i++) {
        a.run(1);
        b.run(1);
        if (a.cycles() != b.cycles()) same = false;
    }
    CHECK_EQ(same, true);
    // 版 4 のステート (端数がない) も読める。端数は 0 になる
    CHECK_EQ(x68k::saveState(a, buf, cap, n, 4), true);
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    delete[] buf;
}

// STOP で止まっていて、先読みの 2 語が STOP の命令 (0x4E72 と imm) か
void checkStopped(x68k::Machine& m, uint32_t pc, uint16_t imm) {
    m68k::CpuState c;
    m.cpu().saveState(c);
    CHECK_EQ(c.stopped, true);
    CHECK_EQ(c.pc, pc);
    CHECK_EQ(c.ird, 0x4e72);
    CHECK_EQ(c.irc, imm);
}

// 割り込みで起きて、STOP の次の命令から続き、また止まる (stopRom() のプログラム)
void checkWake(x68k::Machine& m) {
    m68k::Registers r0, r;
    m.getRegisters(r0);
    m.run(100); // 割り込みがなければ止まったまま
    CHECK_EQ(m.cpu().stopped(), true);
    m.cpu().setIPL(7);
    m.run(1);
    CHECK_EQ(m.cpu().stopped(), false);
    m.cpu().setIPL(0);
    m.run(400);
    CHECK_EQ(m.cpu().stopped(), true);
    m.getRegisters(r);
    CHECK_EQ(r.d[0], r0.d[0] + 1);
    CHECK_EQ(r.d[1], r0.d[1] + 1);
    CHECK_EQ(r.d[2], 0x10004); // 積まれた PC は STOP の次
}

// yac68k 1.0.0 に上げる前の実装が、STOP で止まっているときに書いた版 28 のステート (old_stop_state_data.h) を読む
void testOldStopState() {
    std::vector<uint8_t> old;
    for (size_t i = 0; i + 1 < sizeof kOldStopStateV28; i += 2)
        old.insert(old.end(), kOldStopStateV28[i], kOldStopStateV28[i + 1]);
    x68k::Machine m;
    Rom rom;
    stopRom(rom);
    runRom(m, rom, 1000); // 止まる前の別の状態から読む
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(m, old.data(), old.size(), err), true);
    if (err) printf("  %s\n", err);
    checkStopped(m, 0x10004, 0x2004);
    m68k::Registers r;
    m.getRegisters(r);
    CHECK_EQ(r.pc, 0x10000); // 止まっている間は STOP 自身の番地
    // 版 28 の並びで書けば、元のファイルと同じになる。違ってよいのは、空の SRAM の初期化の状態の場所 (12 バイト。版 31 までの
    // 値は使わず、0 を書く) と、そのために変わる中身の CRC (+56 の 4 バイト) だけ
    std::vector<uint8_t> back(x68k::stateSize(m));
    size_t n = 0;
    CHECK_EQ(x68k::saveState(m, back.data(), back.size(), n, 28), true);
    back.resize(n);
    CHECK_EQ(back.size(), old.size());
    const size_t space = sramStateSpace(m, 28);
    for (size_t i = 0; i < 2 + x68k::STATE_SRAM_BOOT_BYTES && space + i < old.size(); i++) old[space + i] = 0;
    for (size_t i = 56; i < 60; i++) back[i] = old[i];
    CHECK_EQ(back == old, true);
    checkWake(m);
}

// STOP で止まっているときの版 28 と版 29 の往復。STOP の命令が書き換えられていても、読めない番地でも、読んで続けられる
void testStopStateRoundTrip() {
    auto save = [](x68k::Machine& m, uint32_t version) {
        std::vector<uint8_t> v(x68k::stateSize(m));
        size_t n = 0;
        CHECK_EQ(x68k::saveState(m, v.data(), v.size(), n, version), true);
        v.resize(n);
        return v;
    };
    // a を版 28 と版 29 で保存し、それぞれを b に読む。どちらで読んでも、版 29 で保存し直せば同じになる
    auto roundTrip = [&](x68k::Machine& a, x68k::Machine& b) {
        const std::vector<uint8_t> now = save(a, x68k::STATE_VERSION);
        const std::vector<uint8_t> v28 = save(a, 28);
        const char* err = nullptr;
        for (const auto* v : {&now, &v28}) {
            CHECK_EQ(x68k::loadState(b, v->data(), v->size(), err), true);
            CHECK_EQ(save(b, x68k::STATE_VERSION) == now, true);
            CHECK_EQ(save(b, 28) == v28, true);
        }
    };
    Rom rom, rom2;
    stopRom(rom);
    stopRom(rom2);
    x68k::Machine a, b;
    runRom(a, rom);
    runRom(b, rom2, 1000);
    checkStopped(a, 0x10004, 0x2004);
    roundTrip(a, b);
    checkWake(b);
    // 止まっていなければ、先読みの 2 語はどの版でもそのまま
    a.cpu().setIPL(7);
    a.run(1);
    a.cpu().setIPL(0);
    CHECK_EQ(a.cpu().stopped(), false);
    roundTrip(a, b);
    a.run(400);
    // 保存の前に STOP の命令が書き換えられていた (DMA などで)
    for (uint32_t i = 0; i < 4; i++) a.write8(0x10000 + i, 0xff, m68k::FC_SUPER_DATA);
    roundTrip(a, b);
    checkStopped(b, 0x10004, 0x2004);
    // STOP が I/O の領域にある (読むと状態の変わるレジスタがあるので、読まない)
    m68k::CpuState c;
    a.cpu().saveState(c);
    c.pc = 0xe88004;
    CHECK_EQ(a.cpu().loadState(c), true);
    roundTrip(a, b);
    checkStopped(b, 0xe88004, 0x2004);
}

// 最高速モード (x68k/max_speed.h) を 68000 で使う: 0.25 秒分たまるごとに、ホストの使った時間が X68000 の時間の
// 85% になるよう Machine::setCpuSpeed() で速さを変える。上げるのは 1 回に 3/2 倍まで (下げる幅に下限はない)、68000 の範囲は
// 100 から SPEED_MAX まで。そのあと runFrame() で 1 フレームに実行する命令が増える
void testMaxSpeed68000() {
    x68k::Machine m;
    Rom rom;
    rom.code({0x5280,                 // addq.l #1,d0
              0x4a39, 0x00e8, 0x8001, // tst.b $e88001
              0x60f6});               // bra.s 先頭
    runRom(m, rom, 0);
    m.runFrame();
    auto frame = [&]() {
        m68k::Registers r;
        m.getRegisters(r);
        const uint32_t d0 = r.d[0];
        m.runFrame();
        m.getRegisters(r);
        return r.d[0] - d0;
    };
    const uint32_t n100 = frame();
    x68k::MaxSpeed ms;
    CHECK_EQ(m.cpuSpeed(), 100);
    // 0.25 秒分たまるまでは変えない
    ms.update(m, 100000, 0);
    ms.update(m, 100000, 0);
    CHECK_EQ(m.cpuSpeed(), 100);
    // ホストが何もしていなければ (負荷 0) 3/2 倍
    ms.update(m, 50000, 0);
    CHECK_EQ(m.cpuSpeed(), 150);
    // 実時間いっぱい使っていれば 85/100 倍 (150 * 85 / 100 = 127.5 を切り捨て)
    ms.update(m, 250000, 250000);
    CHECK_EQ(m.cpuSpeed(), 127);
    // 負荷は 0.25 秒分をまとめて見る: 何回かに分けて、合わせて 250000us のうち 212500us (85%) 使っていれば変えない
    // (最後の 1 回の負荷 42500us だけを見ると、5 倍に上げることになる)
    m.setCpuSpeed(400);
    ms.update(m, 100000, 85000);
    ms.update(m, 100000, 85000);
    CHECK_EQ(m.cpuSpeed(), 400);
    ms.update(m, 50000, 42500);
    CHECK_EQ(m.cpuSpeed(), 400);
    // 下げる幅に下限はない (#430 の前は 1/2 倍の 200 で止めた): 2 倍の時間を使っていれば 400 * 85 / 200 = 170
    ms.update(m, 250000, 250000 * 2);
    CHECK_EQ(m.cpuSpeed(), 170);
    // 1 回に変える幅は 3/2 倍まで: 負荷 10% なら式の値は 400 * 850 / 100 = 3400 だが、600 で止まる
    m.setCpuSpeed(400);
    ms.update(m, 250000, 25000);
    CHECK_EQ(m.cpuSpeed(), 600);
    // 68000 の下限は 100: 150 から、式の値の 12 にはならない
    m.setCpuSpeed(150);
    ms.update(m, 250000, 250000 * 10);
    CHECK_EQ(m.cpuSpeed(), 100);
    // 空いていれば 1 回に 3/2 倍ずつ上がり、SPEED_MAX で止まる
    for (int i = 0; i < 20; i++) {
        const int prev = m.cpuSpeed();
        int want = prev * 3 / 2;
        if (want > x68k::Machine::SPEED_MAX) want = x68k::Machine::SPEED_MAX;
        ms.update(m, 250000, 1);
        CHECK_EQ(m.cpuSpeed(), want);
    }
    CHECK_EQ(m.cpuSpeed(), x68k::Machine::SPEED_MAX);
    // 速さに比例して 1 フレームの命令が増える (区切りの途中で変えた分を除いて 2% まで)
    m.runFrame();
    const uint64_t n = frame();
    const uint64_t want = (uint64_t)n100 * x68k::Machine::SPEED_MAX / 100;
    CHECK_EQ(n * 50 > want * 49 && n * 50 < want * 51, true);
}

// 最高速モードの調整が、上限 (SPEED_MAX) に当たらないところで落ち着くこと (#430 で上限を 3200 から 6400 に上げた)。
// ホストの使う時間を「周辺機器と画面の分 (速さによらない) + CPU の分 (速さに比例)」とする。釣り合う速さ s は
// fixed + perSpeed x s = 85% になる値。調整の式は next = cur x 85% / (fixed + perSpeed x cur) なので、釣り合う速さの
// 近くでの傾きは fixed / 85% (1 より小さい)。下からは行き過ぎずに近づき、振動しない
void testMaxSpeedSettles() {
    struct Load {
        int fixedPermille; // 周辺機器と画面の分 (X68000 の時間の 1/1000)
        int settle;        // 釣り合う速さ (%)
    };
    // 画面の分が軽い / 重い場合と、釣り合う速さが前の上限 (3200) の上 / 下の場合
    const Load loads[] = {{100, 4500}, {400, 4500}, {100, 1000}, {700, 5000}, {50, 6000}};
    for (const Load& l : loads) {
        x68k::Machine m;
        x68k::MaxSpeed ms;
        // 速さ 1% あたりの CPU の分 (X68000 の時間に対する割合の 10^-9)
        const uint64_t perSpeed = (uint64_t)(850 - l.fixedPermille) * 1000000 / (uint64_t)l.settle;
        auto window = [&]() {
            const uint64_t busy = 250000ull * ((uint64_t)l.fixedPermille * 1000000 + perSpeed * (uint64_t)m.cpuSpeed()) / 1000000000ull;
            ms.update(m, 250000, busy);
        };
        int steps = 0, prev = m.cpuSpeed();
        bool overshoot = false;
        // 100 から始めて、釣り合う速さの 1% 以内に入るまでの回数
        while (steps < 100 && (m.cpuSpeed() * 100 < l.settle * 99 || m.cpuSpeed() * 100 > l.settle * 101)) {
            window();
            if (m.cpuSpeed() < prev || m.cpuSpeed() * 100 > l.settle * 101) overshoot = true;
            prev = m.cpuSpeed();
            steps++;
        }
        printf("  fixed %d.%d%%, settles at %d%%: %d windows from 100%%, now %d%%\n", l.fixedPermille / 10,
               l.fixedPermille % 10, l.settle, steps, m.cpuSpeed());
        CHECK_EQ(steps < 100, true);
        CHECK_EQ(overshoot, false);
        // そのあと 100 回 (25 秒) 続けても 1% 以内から出ない
        int lo = m.cpuSpeed(), hi = lo;
        for (int i = 0; i < 100; i++) {
            window();
            if (m.cpuSpeed() < lo) lo = m.cpuSpeed();
            if (m.cpuSpeed() > hi) hi = m.cpuSpeed();
        }
        CHECK_EQ(lo * 100 >= l.settle * 99 && hi * 100 <= l.settle * 101, true);
        // 上限の速さから、同じ負荷に 0.25 秒分ずつ渡して戻るまでの回数 (この試験は 0.25 秒分を 1 回で渡すので、
        // 間に合っていないときにその場で下げる動きは通らない。そちらは testMaxSpeedBehind)。周辺機器と画面の分が
        // 大きいほど 1 回で近づく割合が小さく、70% のときは 6400 から 5000 へ 16 回 (4 秒) かかる
        m.setCpuSpeed(x68k::Machine::SPEED_MAX);
        steps = 0;
        while (steps < 100 && m.cpuSpeed() * 100 > l.settle * 101) {
            window();
            steps++;
        }
        printf("    back from %d%%: %d windows, now %d%%\n", x68k::Machine::SPEED_MAX, steps, m.cpuSpeed());
        CHECK_EQ(steps <= (l.fixedPermille >= 700 ? 20 : 6), true);
        CHECK_EQ(m.cpuSpeed() * 100 >= l.settle * 99, true); // 下へ行き過ぎない
    }
}

// 最高速モードで、実時間に間に合っていないとき (X68000 の時間が 0.25 秒分たまる前に、使った時間が 0.25 秒に届いた) は、
// その場で速さを「X68000 の時間 x 85% / 使った時間」倍に下げる (#430)。
// CPU が待っている間に上限まで上がった速さで重い処理が始まった場合の、落ち着くまでの実時間を見る
void testMaxSpeedBehind() {
    {
        x68k::Machine m;
        x68k::MaxSpeed ms;
        // 間に合っているうちは、今までどおり 0.25 秒分たまるまで変えない
        m.setCpuSpeed(1000);
        ms.update(m, 18000, 200000); // 使った時間はまだ 0.25 秒に届かない
        CHECK_EQ(m.cpuSpeed(), 1000);
        ms.update(m, 18000, 100000); // 合わせて 0.3 秒: X68000 の時間は 36ms しかたまっていない
        CHECK_EQ(m.cpuSpeed(), 1000 * 36 * 85 / (300 * 100)); // 102
        // そのあとは新しく数え直す
        ms.update(m, 18000, 1000);
        CHECK_EQ(m.cpuSpeed(), 102);
        // 68000 の下限は 100
        ms.update(m, 18000, 2000000);
        CHECK_EQ(m.cpuSpeed(), 100);
        // 重いフレームが、ちょうど 0.25 秒分の区切りになるフレームに来たときも同じ (1/2 倍で止めない):
        // 13 フレーム (234ms) を軽く動かしたあと、14 フレームめに 1.48 秒かかった
        m.setCpuSpeed(6400);
        for (int i = 0; i < 13; i++) ms.update(m, 18000, 3000);
        CHECK_EQ(m.cpuSpeed(), 6400);
        ms.update(m, 18000, 1480000);
        CHECK_EQ(m.cpuSpeed(), (int)(6400ull * 252000 * 85 / ((39000 + 1480000) * 100ull))); // 902
    }
#ifndef PIX68K_NO_CPU020
    // 060turbo: 下げる先は設定の速さ (speed060) まで。ディスクの読み書きなどで 1 フレームだけ 5 秒かかったあとは、
    // 軽い負荷 (1 フレーム 3ms) なら 0.25 秒ごとに 3/2 倍ずつ上がって、上限 (max_speed_limit、0 なら SPEED_MAX) に戻る
    struct Limit {
        int speed060, limit;
    };
    for (const Limit& l : {Limit{100, 0}, Limit{5, 0}, Limit{400, 0}, Limit{100, 500}}) {
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        CHECK_EQ(cfg.setClockMHz(100), true);
        cfg.speed060 = l.speed060;
        cfg.maxSpeedLimit060 = l.limit;
        x68k::Machine* m = new x68k::Machine(cfg);
        x68k::MaxSpeed ms;
        const int top = l.limit ? l.limit : x68k::Machine::SPEED_MAX;
        m->setCpuSpeed(top);
        CHECK_EQ(m->cpuSpeed(), top);
        ms.update(*m, 18000, 5000000);
        // top x 18ms x 85% / 5s (6400 なら 19)。下限より小さければ下限
        const int want = top * 18 * 85 / (5000 * 100);
        CHECK_EQ(m->cpuSpeed(), want > l.speed060 ? want : l.speed060);
        int frames = 0;
        while (frames < 2000 && m->cpuSpeed() < top) {
            ms.update(*m, 18000, 3000);
            frames++;
        }
        // 19 から 6400 まで: 3/2 倍を 15 回 (切り捨てがあるので少し多い)、1 回は 14 フレーム
        CHECK_EQ(m->cpuSpeed(), top);
        CHECK_EQ(frames < 14 * 40, true);
        delete m;
    }
#endif
    // 1 フレーム (18ms) ごとに呼ぶ。使う時間は、周辺機器と画面の分 3ms + CPU の分 (速さに比例)。
    // 釣り合う速さ (85%) が 100、400、2000 の負荷を、速さが上限の状態から始める
    for (int settle : {100, 400, 2000}) {
        x68k::Machine m;
        x68k::MaxSpeed ms;
        m.setCpuSpeed(x68k::Machine::SPEED_MAX);
        const uint64_t frameUs = 18000, fixedUs = 3000;
        const uint64_t cpuUsAtSettle = frameUs * 85 / 100 - fixedUs; // 釣り合う速さでの CPU の分
        uint64_t wallUs = 0, lateUs = 0; // かかった実時間と、そのうちフレームの時間を超えた分
        int frames = 0, low = m.cpuSpeed();
        while (frames < 2000 && m.cpuSpeed() * 100 > settle * 115) {
            const uint64_t busy = fixedUs + cpuUsAtSettle * (uint64_t)m.cpuSpeed() / (uint64_t)settle;
            wallUs += busy > frameUs ? busy : frameUs;
            if (busy > frameUs) lateUs += busy - frameUs;
            ms.update(m, frameUs, busy);
            if (m.cpuSpeed() < low) low = m.cpuSpeed();
            frames++;
        }
        printf("  load settling at %d%%: from %d%% down to %d%% in %d frames, %llu ms of real time, %llu ms behind\n", settle,
               x68k::Machine::SPEED_MAX, m.cpuSpeed(), frames, (unsigned long long)(wallUs / 1000),
               (unsigned long long)(lateUs / 1000));
        CHECK_EQ(frames < 2000, true);
        // 遅れは、上限の速さで動かした最初の 1 フレームの分と、その次の数フレームの分まで
        // (前は 0.25 秒分 = 14 フレームを上限の速さのまま動かし、そのあとも 1 回に 1/2 倍ずつだった)
        const uint64_t firstFrame = fixedUs + cpuUsAtSettle * (uint64_t)x68k::Machine::SPEED_MAX / (uint64_t)settle;
        CHECK_EQ(lateUs < firstFrame + 600000, true);
        // 釣り合う速さより下には行かない (負荷が続いている間)
        CHECK_EQ(low * 100 >= settle * 99, true);
    }
}

void testRtc() {
    x68k::Rtc rtc;
    rtc.reset();
    rtc.setTime(1700000000); // 2023-11-14 22:13:20 (火曜)
    CHECK_EQ(rtc.read(0) & 15, 0);
    CHECK_EQ(rtc.read(1) & 15, 2);
    CHECK_EQ(rtc.read(2) & 15, 3);
    CHECK_EQ(rtc.read(3) & 15, 1);
    CHECK_EQ(rtc.read(4) & 15, 2);
    CHECK_EQ(rtc.read(5) & 15, 2);
    CHECK_EQ(rtc.read(6) & 15, 2); // 火曜
    CHECK_EQ(rtc.read(7) & 15, 4);
    CHECK_EQ(rtc.read(8) & 15, 1);
    CHECK_EQ(rtc.read(9) & 15, 1);
    CHECK_EQ(rtc.read(10) & 15, 1);
    CHECK_EQ(rtc.read(11) & 15, 3); // 2023 - 1980 = 43
    CHECK_EQ(rtc.read(12) & 15, 4);
    // 分の 1 の位を書き換える
    rtc.write(2, 7);
    CHECK_EQ(rtc.read(2) & 15, 7);
    CHECK_EQ(rtc.read(3) & 15, 1);
    rtc.tickSecond();
    CHECK_EQ(rtc.read(0) & 15, 1);
}

// 年月日時分秒を設定する (1980 年より前は 1980 年に丸められる)
int64_t unixTime(int y, int mo, int d, int h, int mi, int s) {
    // 1970 年からの日数 (days_from_civil)
    int64_t yy = y - (mo <= 2 ? 1 : 0);
    int64_t era = (yy >= 0 ? yy : yy - 399) / 400;
    int64_t yoe = yy - era * 400;
    int64_t mp = mo > 2 ? mo - 3 : mo + 9;
    int64_t doy = (153 * mp + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

int rtcValue(x68k::Rtc& rtc, int lo) { return (rtc.read(lo + 1) & 15) * 10 + (rtc.read(lo) & 15); }

void testRtcDigitWrites() {
    using R = x68k::Rtc;
    x68k::Rtc rtc;
    rtc.reset();
    // 22 時に、時の 1 の位 = 9、10 の位 = 1 と書くと 19 時 (途中の 29 時で値が壊れない)
    rtc.setTime(unixTime(2023, 11, 14, 22, 0, 0));
    rtc.write(R::HOUR1, 9);
    rtc.write(R::HOUR10, 1);
    CHECK_EQ(rtcValue(rtc, R::HOUR1), 19);
    // 12/31 に、日の 1 の位 = 5、10 の位 = 1 と書くと 12/15
    rtc.setTime(unixTime(2023, 12, 31, 0, 0, 0));
    rtc.write(R::DAY1, 5);
    rtc.write(R::DAY10, 1);
    CHECK_EQ(rtcValue(rtc, R::MON1), 12);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 15);
    // 11/30 に、月 = 02 (10 の位 0、1 の位 2)、日 = 15 と書くと 02/15
    rtc.setTime(unixTime(2023, 11, 30, 0, 0, 0));
    rtc.write(R::MON10, 0);
    rtc.write(R::MON1, 2);
    rtc.write(R::DAY10, 1);
    rtc.write(R::DAY1, 5);
    CHECK_EQ(rtcValue(rtc, R::MON1), 2);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 15);
    // 02/15 に、日 = 31、月 = 03 と書くと 03/31
    rtc.setTime(unixTime(2023, 2, 15, 0, 0, 0));
    rtc.write(R::DAY10, 3);
    rtc.write(R::DAY1, 1);
    rtc.write(R::MON10, 0);
    rtc.write(R::MON1, 3);
    CHECK_EQ(rtcValue(rtc, R::MON1), 3);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 31);
}

void testRtcCarry() {
    using R = x68k::Rtc;
    x68k::Rtc rtc;
    rtc.reset();
    // うるう年の 2 月末 → 3 月 1 日、年末 → 翌年
    rtc.setTime(unixTime(2024, 2, 28, 23, 59, 59));
    rtc.tickSecond();
    CHECK_EQ(rtcValue(rtc, R::MON1), 2);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 29);
    rtc.setTime(unixTime(2023, 2, 28, 23, 59, 59));
    rtc.tickSecond();
    CHECK_EQ(rtcValue(rtc, R::MON1), 3);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 1);
    rtc.setTime(unixTime(2023, 12, 31, 23, 59, 59)); // 日曜
    rtc.tickSecond();
    CHECK_EQ(rtcValue(rtc, R::YEAR1), 44);
    CHECK_EQ(rtcValue(rtc, R::MON1), 1);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 1);
    CHECK_EQ(rtcValue(rtc, R::HOUR1), 0);
    CHECK_EQ(rtc.read(R::WDAY) & 15, 1); // 月曜
    // モードレジスタの bit3 (計時許可) が 0 の間は進まない
    rtc.write(13, 0x00);
    rtc.tickSecond();
    CHECK_EQ(rtcValue(rtc, R::SEC1), 0);
    rtc.write(13, 0x08);
    rtc.tickSecond();
    CHECK_EQ(rtcValue(rtc, R::SEC1), 1);
    // 1980 年より前は 1980-01-01 に丸める
    rtc.setTime(0);
    CHECK_EQ(rtcValue(rtc, R::YEAR1), 0);
    CHECK_EQ(rtcValue(rtc, R::MON1), 1);
    CHECK_EQ(rtcValue(rtc, R::DAY1), 1);
}

void testHsyncInterrupt() {
    // H-SYNC (GPIP7、要因 15) の割り込みが入る
    x68k::Machine m;
    Rom rom;
    rom.code({0x21fc, 0x00fe, 0x0e00, 0x013c}); // move.l #$fe0e00,$13c.w (ベクタ $4f)
    rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8003}); // AER = $80 (0→1 で反応)
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
    rom.code({0x46fc, 0x2000});
    rom.code({0x60fe});
    runRom(m, rom, 2000);
    m68k::Registers regs;
    m.cpu().getRegisters(regs);
    CHECK_EQ(regs.d[5], 1);
}

void testLineTiming() {
    // 768x512 (31kHz): 1 ラスタは 1104 ドット / 34.776MHz、1 フレームは 568 ラスタ
    x68k::Machine m;
    Rom rom;
    // R00 を 8 ビットで書ける最大 (255 → 2048 ドット) にする。R00 は bit7-0 のレジスタ (X68k:IOMAP) なので、
    // 幅の外の bit8 は見ない ($1FF と書いても $FF と同じ。#178)
    rom.code({0x33fc, 0x01ff, 0x00e8, 0x0000}); // move.w #$1ff,$e80000
    rom.code({0x60fe});
    runRom(m, rom, 0);
    uint64_t c0 = m.cpu().cycles();
    m.runFrame();
    m.runFrame(); // ここまでで R00 の書き込みが済んでいる
    c0 = m.cpu().cycles();
    m.runFrame();
    uint64_t c = m.cpu().cycles() - c0;
    // 16MHz x 2048 / 34.776MHz x 568 = 535,000 サイクル程度
    CHECK_EQ(c > 528000 && c < 542000, true);
}

void testCrtcMirrorAndRasterCopy() {
    x68k::Video* v = new x68k::Video;
    v->reset();
    // $E80068 は R20 ($E80028) と同じ
    v->crtcWrite(0x68, 0x01);
    v->crtcWrite(0x69, 0x23);
    CHECK_EQ(v->reg(20), 0x0123);
    CHECK_EQ(v->crtcRead(0x829), 0x23); // 0x800 バイトごとのミラー
    // ラスタコピー: bit3 を立てている間、水平帰線期間ごとに R22 の転送をする
    v->tvramWrite(0x000, 0x11); // ラスタ 0
    v->tvramWrite(0x200, 0x22); // ラスタ 1
    v->crtcWrite(0x2b, 0x01);  // R21: プレーン 0 をコピー
    v->crtcWrite(0x2c, 0x00);  // R22: 0 → 2
    v->crtcWrite(0x2d, 0x02);
    v->crtcWrite(0x481, 0x08);
    CHECK_EQ(v->tvramRead(0x400), 0x00); // まだコピーしていない
    v->horizontalBlank();
    CHECK_EQ(v->tvramRead(0x400), 0x11);
    CHECK_EQ(v->crtcRead(0x481) & 0x08, 0x08); // bit3 は残る
    v->crtcWrite(0x2c, 0x01); // R22: 1 → 3
    v->crtcWrite(0x2d, 0x03);
    v->horizontalBlank();
    CHECK_EQ(v->tvramRead(0x600), 0x22);
    v->crtcWrite(0x481, 0x00);
    v->crtcWrite(0x2d, 0x04);
    v->horizontalBlank();
    CHECK_EQ(v->tvramRead(0x800), 0x00); // bit3 を落とすと止まる
    delete v;
}

// H-SYNC (GPIP7) は、水平同期パルスの間だけ 1: ラスタの始まりから (R01 + 1) x 8 ドット。1 命令ずつ進めて、1 だった時間の割合と、
// 1 になった回数、R09 のラスタの始まりで 1 になることを見る
void checkHsync(uint16_t r20, uint16_t r00, uint16_t r01, uint16_t r02, uint16_t r03, int width) {
    x68k::Machine m;
    Rom rom;
    runRom(m, rom, 0);
    x68k::Video& v = m.video();
    auto crtc = [&](uint32_t n, uint16_t val) {
        v.crtcWrite(n * 2, (uint8_t)(val >> 8));
        v.crtcWrite(n * 2 + 1, (uint8_t)val);
    };
    crtc(0, r00);
    crtc(1, r01);
    crtc(2, r02);
    crtc(3, r03);
    crtc(9, 100);
    crtc(20, r20);
    m.run(20000); // 前の設定のラスタが終わるまで
    const uint64_t dots = v.horizontalTotalDots();
    uint64_t high = 0;
    int rises = 0, rasters = 0;
    bool h = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC), c = m.mfp().gpip(x68k::Mfp::GPIP_CIRQ);
    const uint64_t start = m.cpu().cycles();
    uint64_t now = start;
    while (now - start < 1000000) {
        m.run(1);
        const uint64_t next = m.cpu().cycles();
        const bool h2 = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC), c2 = m.mfp().gpip(x68k::Mfp::GPIP_CIRQ);
        if (h) high += next - now;
        if (h2 && !h) rises++;
        if (c && !c2) {
            rasters++;
            if (width <= r00) CHECK_EQ(h2 && !h, true); // ラスタの始まりで、両方が同時に変わる
        }
        h = h2;
        c = c2;
        now = next;
    }
    const double lines = (double)(now - start) * v.dotClock() / (16000000.0 * (double)dots);
    const double got = (double)high / (double)(now - start), want = width > r00 ? 1.0 : (double)width / (r00 + 1);
    if (got < want - 0.005 || got > want + 0.005) printf("  R00 %x R01 %x: high %f, want %f\n", r00, r01, got, want);
    CHECK_EQ(got >= want - 0.005 && got <= want + 0.005, true);
    const double wantRises = width > r00 ? 0 : lines;
    if (rises < wantRises - 2 || rises > wantRises + 2) printf("  R00 %x R01 %x: rises %d, lines %f\n", r00, r01, rises, lines);
    CHECK_EQ(rises >= wantRises - 2 && rises <= wantRises + 2, true);
    CHECK_EQ(rasters >= 2, true);
}

void testHsyncPulse() {
    checkHsync(0x16, 0x89, 0x0e, 0x1c, 0x7c, 15);     // 768x512
    checkHsync(0x10, 0x2d, 0x04, 0x06, 0x26, 5);      // 256x256 (31kHz)
    checkHsync(0x00, 0x25, 0x01, 0x00, 0x20, 2);      // 256x256 (15kHz)
    checkHsync(0x16, 0x89, 0xff0e, 0x1c, 0x7c, 15);   // R01 の bit15-8 は見ない
    checkHsync(0x16, 0x89, 0x40, 0x1c, 0x7c, 0x41);   // パルスの終わりが表示の始まりよりあと
    checkHsync(0x16, 0x89, 0x80, 0x1c, 0x7c, 0x81);   // パルスの終わりが表示の終わりよりあと
    checkHsync(0x16, 0x89, 0x0e, 0x7c, 0x1c, 15);     // 水平表示期間がない
    checkHsync(0x16, 0x89, 0x0e, 0x1c, 0xff, 15);     // 表示がラスタの終わりまで続く
    checkHsync(0x16, 0x89, 0x89, 0x1c, 0x7c, 0x8a);   // パルスがラスタの長さと同じ (1 のまま)
}

// CPU から CRTC に書いてラスタコピーをする。転送は、水平表示期間の終わりの bit3、R21、R22 で決まる
// (実機で測れたことと未確認のことは、machine.cpp の ioWrite() の注釈)。
// GPIP7 (H-SYNC) は水平同期パルスの間だけ 1 なので、R01 と R02 を、パルスの終わりと表示の始まりが同じ位置になるように変えて、
// ラスタの前半の帰線期間 (1) と表示期間 (0) を見分ける
void testRasterCopyFromCpu() {
    x68k::Machine m;
    Rom rom;
    auto waitBlank = [&] { rom.code({0x4a39, 0x00e8, 0x8001, 0x6af8}); };   // tst.b $e88001 / bpl.s (1 になるまで)
    auto waitDisplay = [&] { rom.code({0x4a39, 0x00e8, 0x8001, 0x6bf8}); }; // tst.b $e88001 / bmi.s (0 になるまで)
    auto r22 = [&](uint16_t v) { rom.code({0x33fc, v, 0x00e8, 0x002c}); };  // move.w #v,$e8002c
    auto port = [&](uint16_t v) { rom.code({0x33fc, v, 0x00e8, 0x0480}); }; // move.w #v,$e80480
    rom.code({0x33fc, 0x003f, 0x00e8, 0x0002}); // move.w #$3f,$e80002 (R01)
    rom.code({0x33fc, 0x0040, 0x00e8, 0x0004}); // move.w #$40,$e80004 (R02)
    // ラスタ $00-$7F (4 ラインずつの番号) の先頭の語に、番号 + 1 を書く
    rom.code({0x41f9, 0x00e0, 0x0000, // lea $e00000,a0
              0x7801,                 // moveq #1,d4
              0x3084,                 // loop: move.w d4,(a0)
              0x41e8, 0x0200,         // lea $200(a0),a0
              0x5244,                 // addq.w #1,d4
              0x0c44, 0x0081,         // cmpi.w #$81,d4
              0x66f2});               // bne.s loop
    rom.code({0x33fc, 0x0001, 0x00e8, 0x002a}); // move.w #1,$e8002a (R21: プレーン 0)
    // 表示期間に指示する: 書いた直後は転送しておらず、次の水平帰線期間に入ると転送してある
    r22(0x00f0);
    waitBlank();
    waitDisplay();
    port(8);
    rom.code({0x3039, 0x00e1, 0xe000}); // move.w $e1e000,d0 (ラスタ $F0)
    waitBlank();
    rom.code({0x3239, 0x00e1, 0xe000}); // move.w $e1e000,d1
    port(0);
    // 水平帰線期間の途中で指示する: 次の水平帰線期間に転送する
    r22(0x01f1);
    waitDisplay();
    waitBlank();
    port(8);
    rom.code({0x13f9, 0x00e8, 0x8001, 0x0000, 0x4006}); // move.b $e88001,$4006 (まだ水平帰線期間の中か)
    waitDisplay();
    rom.code({0x3439, 0x00e1, 0xe200}); // move.w $e1e200,d2 (ラスタ $F1)
    waitBlank();
    rom.code({0x3639, 0x00e1, 0xe200}); // move.w $e1e200,d3
    port(0);
    // 表示期間に bit3 を 1 にして、水平帰線期間より前に 0 に戻すと、転送しない
    r22(0x02f2);
    waitDisplay();
    port(8);
    port(0);
    waitBlank();
    waitDisplay();
    // bit3 を 1 にしたままにすると、CRTC に何も書かなくても、水平帰線期間ごとに繰り返す。転送元だけを変えて確かめる
    r22(0x03f3);
    port(8);
    waitBlank();
    waitDisplay();
    rom.code({0x33f9, 0x00e1, 0xe600, 0x0000, 0x4008}); // move.w $e1e600,$4008 (ラスタ $F3。1 回目の転送)
    rom.code({0x33fc, 0x1234, 0x00e0, 0x0600}); // move.w #$1234,$e00600 (ラスタ 3)
    waitBlank();
    waitDisplay();
    // bit3 を 1 にしたまま表示期間に R22 を書き換える: 書いた直後は転送しておらず、次の水平帰線期間に入ると転送してある
    r22(0x04f4);
    rom.code({0x33fc, 0x0004, 0x00e0, 0x0600}); // move.w #4,$e00600 (ラスタ 3 を元に戻す)
    rom.code({0x33f9, 0x00e1, 0xe800, 0x0000, 0x4000}); // move.w $e1e800,$4000 (ラスタ $F4)
    waitBlank();
    rom.code({0x33f9, 0x00e1, 0xe800, 0x0000, 0x4002}); // move.w $e1e800,$4002
    // bit3 を 1 にしたまま表示期間に R21 を書き換える: 次の水平帰線期間には、書き換えたあとのプレーンだけを転送する (実機では未確認)
    rom.code({0x33fc, 0x0077, 0x00e2, 0x0a00}); // move.w #$77,$e20a00 (プレーン 1 のラスタ 5)
    r22(0x05f5);
    waitDisplay();
    rom.code({0x33fc, 0x0002, 0x00e8, 0x002a}); // move.w #2,$e8002a (R21: プレーン 1)
    rom.code({0x33f9, 0x00e3, 0xea00, 0x0000, 0x4004}); // move.w $e3ea00,$4004 (プレーン 1 のラスタ $F5)
    waitBlank();
    port(0);
    rom.code({0x33fc, 0x0001, 0x00e8, 0x002a}); // move.w #1,$e8002a (R21: プレーン 0)
    waitDisplay();
    // bit3 を 1 にしてから最初の転送までに R21 と R22 を書き換える: 書き換えたあとの値だけを使う (R21 と転送元は、実機では未確認)
    rom.code({0x33fc, 0x0088, 0x00e2, 0x0e00}); // move.w #$88,$e20e00 (プレーン 1 のラスタ 7)
    r22(0x06f6);
    waitBlank();
    waitDisplay();
    port(8);
    r22(0x07f7);
    rom.code({0x33fc, 0x0002, 0x00e8, 0x002a}); // move.w #2,$e8002a (R21: プレーン 1)
    waitBlank();
    port(0);
    rom.code({0x33fc, 0x0001, 0x00e8, 0x002a}); // move.w #1,$e8002a (R21: プレーン 0)
    waitDisplay();
    // 同じ水平帰線期間に、R22 を変えて 2 回指示する: 2 回目だけを転送する
    waitBlank();
    r22(0x08f8);
    port(8);
    r22(0x09f9);
    port(8);
    rom.code({0x13f9, 0x00e8, 0x8001, 0x0000, 0x400a}); // move.b $e88001,$400a (まだ水平帰線期間の中か)
    waitDisplay();
    waitBlank();
    port(0);
    waitDisplay();
    // 水平帰線期間ごとに R22 を書き換えて、ラスタ $00-$63 を $80-$E3 に続けて写す
    rom.code({0x383c, 0x0080}); // move.w #$0080,d4
    waitBlank();                // loop:
    rom.code({0x33c4, 0x00e8, 0x002c}); // move.w d4,$e8002c
    port(8);
    waitDisplay();
    rom.code({0x0644, 0x0101,   // addi.w #$0101,d4
              0x0c44, 0x64e4,   // cmpi.w #$64e4,d4
              0x66d8});         // bne.s loop
    waitBlank(); // 最後の 1 つを転送させてから止める
    port(0);
    const Result res = runRom(m, rom, 200000);
    CHECK_EQ(res.d6, 1); // 最後まで進んだ
    CHECK_EQ(res.d7, 0);
    m68k::Registers r;
    m.getRegisters(r);
    CHECK_EQ(r.d[0] & 0xffff, 0);
    CHECK_EQ(r.d[1] & 0xffff, 1);
    CHECK_EQ(r.d[2] & 0xffff, 0);
    CHECK_EQ(r.d[3] & 0xffff, 2);
    auto row = [&](uint32_t n) { return m.video().tvramRead(n * 512) << 8 | m.video().tvramRead(n * 512 + 1); };
    CHECK_EQ(row(0xf2), 0);
    CHECK_EQ(row(0xf3), 0x1234);
    CHECK_EQ(row(0xf5), 0);
    CHECK_EQ(row(0x100 + 0xf5), 0x77); // プレーン 1
    CHECK_EQ(row(0xf6), 0);
    CHECK_EQ(row(0xf7), 0);
    CHECK_EQ(row(0x100 + 0xf6), 0);
    CHECK_EQ(row(0x100 + 0xf7), 0x88);
    CHECK_EQ(row(0xf8), 0);
    CHECK_EQ(row(0xf9), 10);
    bool ok = false;
    CHECK_EQ(m.peek8(0x400a, ok) & 0x80, 0x80);
    CHECK_EQ(m.peek8(0x4000, ok) << 8 | m.peek8(0x4001, ok), 0);
    CHECK_EQ(m.peek8(0x4002, ok) << 8 | m.peek8(0x4003, ok), 5);
    CHECK_EQ(m.peek8(0x4004, ok) << 8 | m.peek8(0x4005, ok), 0);
    CHECK_EQ(m.peek8(0x4006, ok) & 0x80, 0x80);
    CHECK_EQ(m.peek8(0x4008, ok) << 8 | m.peek8(0x4009, ok), 4);
    for (uint32_t i = 0; i < 100; i++) CHECK_EQ(row(0x80 + i), i + 1);
    CHECK_EQ(row(0xe4), 0);
}

// IPL ROM の IOCS のラスタコピー ($FF7862-$FF7889) と同じループ: 水平帰線期間 (GPIP7 = 1) を待ち、
// R22 を書いて $E80480 に 8 を書く。これを 8 回続け、ラスタ 1→0、2→1、... と 1 つずつ上へ写す
bool rasterCopyLoop(uint32_t hz) {
    x68k::Config cfg;
    cfg.cpuHz = hz;
    x68k::Machine m(cfg);
    Rom rom;
    rom.code({0x33fc, 0x000f, 0x00e8, 0x002a,  // move.w #$000f,$e8002a (R21: 全プレーンをコピー)
              0x323c, 0x0100,                  // move.w #$0100,d1 (R22: 1→0)
              0x343c, 0x0101,                  // move.w #$0101,d2
              0x7007,                          // moveq #7,d0
              0x007c, 0x0700,                  // loop: ori #$0700,sr
              0x0839, 0x0007, 0x00e8, 0x8001,  // btst #7,$e88001
              0x67f6,                          // beq loop の btst へ
              0x33c1, 0x00e8, 0x002c,          // move.w d1,$e8002c (R22)
              0x33fc, 0x0008, 0x00e8, 0x0480,  // move.w #8,$e80480
              0x027c, 0xf8ff,                  // andi #$f8ff,sr
              0xd242,                          // add.w d2,d1
              0x51c8, 0xffdc,                  // dbra d0,loop
              0x0839, 0x0007, 0x00e8, 0x8001,  // btst #7,$e88001
              0x67f6,
              0x4279, 0x00e8, 0x0480});        // clr.w $e80480
    runRom(m, rom, 0);
    for (int r = 0; r < 16; r++) m.video().tvramWrite((uint32_t)r * 512, (uint8_t)(r + 1));
    m.run(hz / 10);
    bool ok = true;
    for (int r = 0; r < 8; r++) {
        if (m.video().tvramRead((uint32_t)r * 512) != r + 2) ok = false;
    }
    if (!ok) {
        printf("  %uHz:", hz);
        for (int r = 0; r < 10; r++) printf(" %d", m.video().tvramRead((uint32_t)r * 512));
        printf(" (want 2 3 4 5 6 7 8 9 9 10)\n");
    }
    return ok;
}

void testRasterCopyLoop() {
    CHECK_EQ(rasterCopyLoop(10000000), true);
    CHECK_EQ(rasterCopyLoop(16000000), true);
    CHECK_EQ(rasterCopyLoop(25000000), true);
}

void testTvramSimultaneousWrite() {
    x68k::Video* v = new x68k::Video;
    v->reset();
    // R21: 同時アクセス (bit8) でプレーン 0 と 2 (bit4、bit6) に書く
    v->crtcWrite(0x2a, 0x01);
    v->crtcWrite(0x2b, 0x50);
    v->tvramWrite(0x10, 0xaa);
    CHECK_EQ(v->tvramRead(0x10), 0xaa);
    CHECK_EQ(v->tvramRead(0x20010), 0x00);
    CHECK_EQ(v->tvramRead(0x40010), 0xaa);
    // ビットマスク (bit9): R23 の 1 のビットは書き換えない
    v->crtcWrite(0x2a, 0x02);
    v->crtcWrite(0x2e, 0xf0);
    v->tvramWrite(0x10, 0x55);
    CHECK_EQ(v->tvramRead(0x10), 0xa5);
    // R20、R21 は読める
    CHECK_EQ(v->crtcRead(0x2a), 0x02);
    CHECK_EQ(v->crtcRead(0x00), 0x00);
    delete v;
}

// aer: $80 なら立ち上がり (パルスの始まり)、0 なら立ち下がり (パルスの終わり) で割り込む
void checkHsyncAcrossLongInstructions(uint16_t aer) {
    // 10MHz で DIVU (約 140 サイクル) を続けても、H-SYNC の割り込みがラスタごとに 1 回入る
    x68k::Config cfg;
    cfg.cpuHz = 10000000;
    x68k::Machine m(cfg);
    Rom rom;
    rom.put16(0x0d00, 0x5285); // 割り込みの処理: addq.l #1,d5
    rom.put16(0x0d02, 0x4e73); // rte
    rom.code({0x21fc, 0x00fe, 0x0d00, 0x013c}); // move.l #$fe0d00,$13c.w (ベクタ $4f)
    rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
    rom.code({0x13fc, aer, 0x00e8, 0x8003}); // AER
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
    rom.code({0x7a00,                           // moveq #0,d5
              0x7001,                           // moveq #1,d0
              0x263c, 0x0000, 0xffff,           // move.l #$ffff,d3
              0x46fc, 0x2000,                   // move.w #$2000,sr
              0x2203,                           // loop: move.l d3,d1
              0x82c0,                           // divu d0,d1
              0x60fa});                         // bra loop
    runRom(m, rom, 2000); // 割り込みを許可するところまで
    m68k::Registers r;
    m.cpu().getRegisters(r);
    uint32_t d5 = r.d[5];
    uint64_t c0 = m.cpu().cycles();
    m.run(1000000); // 0.1 秒、約 3150 ラスタ
    m.cpu().getRegisters(r);
    // 過ぎたラスタの数: 1 ラスタは 1104 ドット / 34.776MHz = 10MHz で 317.46 サイクル
    int64_t lines = (int64_t)((m.cpu().cycles() - c0) * 34776000ULL / (10000000ULL * 1104));
    int64_t irqs = (int64_t)(r.d[5] - d5);
    if (irqs < lines - 2 || irqs > lines + 2) printf("  lines %lld, interrupts %lld\n", (long long)lines, (long long)irqs);
    CHECK_EQ(irqs >= lines - 2 && irqs <= lines + 2, true);
    CHECK_EQ(lines > 3000, true);
}

void testHsyncAcrossLongInstructions() {
    checkHsyncAcrossLongInstructions(0x80);
    checkHsyncAcrossLongInstructions(0x00);
}

// H-SYNC の割り込みが届く時刻: 立ち上がりはラスタの始まり、立ち下がりは R01 のパルスの終わりのすぐあと
void testHsyncIrqTime() {
    for (int fall = 0; fall < 2; fall++) {
        x68k::Machine m;
        Rom rom;
        rom.put16(0x0d00, 0x5285); // addq.l #1,d5
        rom.put16(0x0d02, 0x4e73); // rte
        rom.code({0x21fc, 0x00fe, 0x0d00, 0x013c}); // move.l #$fe0d00,$13c.w (ベクタ $4f)
        rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
        rom.code({0x13fc, (uint16_t)(fall ? 0 : 0x80), 0x00e8, 0x8003}); // AER
        rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
        rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
        rom.code({0x46fc, 0x2000});                 // move.w #$2000,sr
        rom.code({0x4e71, 0x60fc});                 // nop / bra.s
        runRom(m, rom, 5000);
        // 1 ラスタは 507.9 サイクル。パルスは 15/138 で 55.2 サイクル
        m68k::Registers r;
        uint64_t rise = 0;
        int seen = 0;
        bool h = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC);
        m.getRegisters(r);
        uint32_t count = r.d[5];
        for (int i = 0; i < 20000 && seen < 50; i++) {
            m.run(1);
            const bool h2 = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC);
            if (h2 && !h) rise = m.cpu().cycles();
            h = h2;
            m.getRegisters(r);
            if (r.d[5] == count) continue;
            count = r.d[5];
            if (!rise) continue;
            // 割り込みの受け付け (44) と addq (8) と、命令の切れ目のずれ
            const int64_t t = (int64_t)(m.cpu().cycles() - rise), base = fall ? 55 : 0;
            if (t < base + 30 || t > base + 100) printf("  fall %d: %lld\n", fall, (long long)t);
            CHECK_EQ(t >= base + 30 && t <= base + 100, true);
            seen++;
        }
        CHECK_EQ(seen, 50);
    }
}

// パルスの途中で立ち下がりの割り込みを許可しても、パルスの終わりで届く。1 回の run() の中で、許可してから届くまでの
// 命令の数を数える。表示の始まり (R02) を遅くして、次のイベントまで遅れたときと区別する
void testHsyncFallIrqEnabledInPulse() {
    x68k::Machine m;
    Rom rom;
    rom.put16(0x0d00, 0x2604); // move.l d4,d3
    rom.put16(0x0d02, 0x5285); // addq.l #1,d5
    rom.put16(0x0d04, 0x4e73); // rte
    rom.code({0x21fc, 0x00fe, 0x0d00, 0x013c}); // move.l #$fe0d00,$13c.w (ベクタ $4f)
    rom.code({0x33fc, 0x001f, 0x00e8, 0x0002}); // move.w #$1f,$e80002 (R01。約 118 サイクル)
    rom.code({0x33fc, 0x0060, 0x00e8, 0x0004}); // move.w #$60,$e80004 (R02。約 353 サイクル)
    rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
    rom.code({0x13fc, 0x0000, 0x00e8, 0x8003}); // AER = 0
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
    rom.code({0x46fc, 0x2000,                   // move.w #$2000,sr
              0x7800, 0x7600,                   // moveq #0,d4 / moveq #0,d3
              0x4a39, 0x00e8, 0x8001, 0x6bf8,   // 0 になるまで待つ
              0x4a39, 0x00e8, 0x8001, 0x6af8,   // 1 になるまで待つ
              0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
    for (int i = 0; i < 45; i++) rom.code({0x5284}); // addq.l #1,d4 (8 サイクル。次のラスタのパルスの終わりより前に終わる)
    rom.code({0x13fc, 0x0000, 0x00e8, 0x8007}); // IERA = 0
    runRom(m, rom, 20000);
    m68k::Registers r;
    m.getRegisters(r);
    CHECK_EQ(r.d[6], 1);
    CHECK_EQ(r.d[5], 1); // 1 回だけ
    if (r.d[3] > 18) printf("  %u instructions\n", r.d[3]);
    CHECK_EQ(r.d[3] <= 18, true); // 表示の始まりまで遅れると 30 を超える
}

// 68030 / 68060 でも、パルスの途中で許可した立ち下がりの割り込みが、パルスの終わりで届く。パルスの始まりから届くまでの
// 繰り返しの数を、前から許可していたときと比べる。表示の始まり (R02 = $60) まで遅れると、約 3 倍になる
void testHsyncFallIrqEnabledInPulse020() {
    for (int cpu : {68030, 68060}) {
        uint32_t loops[2] = {0, 0};
        for (int late = 0; late < 2; late++) {
            x68k::Config cfg;
            if (!cfg.setCpu(cpu)) return;
            x68k::Machine m(cfg);
            CHECK_EQ(m.ok(), true);
            Rom rom;
            rom.put16(0x0d00, 0x7a01); // moveq #1,d5
            rom.put16(0x0d02, 0x4e73); // rte
            rom.code({0x21fc, 0x00fe, 0x0d00, 0x013c}); // move.l #$fe0d00,$13c.w (ベクタ $4f)
            rom.code({0x33fc, 0x001f, 0x00e8, 0x0002}); // move.w #$1f,$e80002 (R01)
            rom.code({0x33fc, 0x0060, 0x00e8, 0x0004}); // move.w #$60,$e80004 (R02)
            rom.code({0x13fc, 0x0040, 0x00e8, 0x8017}); // VR = $40
            rom.code({0x13fc, 0x0000, 0x00e8, 0x8003}); // AER = 0
            rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
            rom.code({0x46fc, 0x2000});                 // move.w #$2000,sr
            rom.code({0x13fc, (uint16_t)(late ? 0 : 0x80), 0x00e8, 0x8007}); // IERA
            rom.code({0x4a39, 0x00e8, 0x8001, 0x6bf8,   // 0 になるまで待つ
                      0x4a39, 0x00e8, 0x8001, 0x6af8,   // 1 になるまで待つ
                      0x7a00, 0x7800,                   // moveq #0,d5 / moveq #0,d4
                      0x13fc, 0x0080, 0x00e8, 0x8007,   // IERA = $80
                      0x5284, 0x4a85, 0x67fa,           // loop: addq.l #1,d4 / tst.l d5 / beq.s loop
                      0x13fc, 0x0000, 0x00e8, 0x8007}); // IERA = 0
            CHECK_EQ(runRom(m, rom, 100000).d6, 1);
            m68k::Registers r;
            m.getRegisters(r);
            loops[late] = r.d[4];
        }
        const bool ok = loops[0] >= 8 && loops[1] * 2 > loops[0] && loops[1] * 2 < loops[0] * 3;
        if (!ok) printf("  %d: %u, %u loops\n", cpu, loops[0], loops[1]);
        CHECK_EQ(ok, true);
    }
}

// ラスタコピーは、水平表示期間がない設定と、表示がラスタの終わりまで続く設定でも、ラスタごとに 1 回、R03 の位置
// (ラスタの長さ以上なら、ラスタの終わり) で起きる。画面を合成する相手にも、ラスタごとに 1 回知らせる
void testRasterCopyDisplayPeriods() {
    struct Count : x68k::LineListener {
        int rasters = 0, last = -1;
        bool inOrder = true;
        void onRaster(int raster) override {
            if (last >= 0 && raster != last + 1) inOrder = false;
            last = raster;
            rasters++;
        }
        void onFrameEnd() override { last = -1; }
    };
    struct { uint8_t r02, r03; } const kCases[] = {
        {0x1c, 0x7c}, // ふつうの 768 ドット
        {0x7c, 0x1c}, // R02 > R03
        {0x40, 0x40}, // R02 = R03
        {0x1c, 0x8a}, // 表示がラスタの終わり (R00 + 1 = $8A) まで続く
        {0x1c, 0xff}, // R03 がラスタの長さより大きい
        {0xf0, 0xff}, // R02 も R03 もラスタの長さより大きい
        {0xf0, 0x60}, // R02 がラスタの長さより大きく、R03 は中
    };
    for (const auto& c : kCases) {
        Count count;
        x68k::Machine m;
        Rom rom;
        rom.code({0x33fc, 0x000f, 0x00e8, 0x002a});                  // R21: 全プレーンをコピー
        rom.code({0x33fc, c.r02, 0x00e8, 0x0004});                   // R02
        rom.code({0x33fc, c.r03, 0x00e8, 0x0006});                   // R03
        rom.code({0x33fc, 0x0001, 0x00e8, 0x002c});                  // R22: ラスタブロック 0 → 1
        rom.code({0x13fc, 0x0008, 0x00e8, 0x0481});                  // 動作ポート: bit3 = 1
        rom.code({0x4e71, 0x60fc});                                  // nop / bra.s
        runRom(m, rom, 5000);
        m.setLineListener(&count);
        const int total = m.video().horizontalTotal() + 1;
        CHECK_EQ(total, 0x8a);
        const uint32_t dst = 4 * 128;
        m.video().tvramWrite(0, 0x5a);
        m.video().tvramWrite(dst, 0);
        bool h = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC), started = false;
        uint64_t rise = 0;
        int lines = 0, copies = 0, bad = 0;
        // 1 ラスタは 507.9 サイクル。R03 の位置を、ラスタの始まりからのサイクル数にする
        const int64_t at = c.r03 < total ? (int64_t)(16000000.0 * 1104 / 34776000 * c.r03 / total) : 0;
        while (lines <= 1200 && m.cpu().cycles() < 2000000) { // 2 フレームを超える
            m.run(1);
            const bool h2 = m.mfp().gpip(x68k::Mfp::GPIP_HSYNC);
            if (h2 && !h) {
                rise = m.cpu().cycles();
                lines++;
                if (!started) { // 数え始める。前のラスタの分は捨てる
                    started = true;
                    m.video().tvramWrite(dst, 0);
                    copies = 0;
                }
            }
            h = h2;
            if (m.video().tvramRead(dst) == 0) continue;
            m.video().tvramWrite(dst, 0);
            if (!started) continue;
            copies++;
            const int64_t t = (int64_t)(m.cpu().cycles() - rise);
            if (t < at - 24 || t > at + 24) bad++;
        }
        // 最後のラスタは始まったところで終わる。R03 がラスタの長さ以上なら、その始まりで前のラスタの分も数えている
        const bool ok = lines == 1201 && copies == 1200 && bad == 0;
        if (!ok) printf("  R02 $%02x R03 $%02x: lines %d, copies %d, bad %d\n", c.r02, c.r03, lines, copies, bad);
        CHECK_EQ(ok, true);
        CHECK_EQ(count.inOrder, true); // 抜けも重なりもない
        CHECK_EQ(count.rasters > 1000, true);
        m.setLineListener(nullptr);
    }
}

// ラスタの途中で R00-R03 を書いて次のイベントを早めると、1 回の長い run() の中でも、早めた時刻に起きる。
// 書いてから起きるまでの繰り返しの数を、初めから早い値にしていたとき (同じ値を書く) と比べる
void testCrtcWriteMovesEvents() {
    // R02 が早めるイベントの時刻は、画面を合成する相手への知らせで見る
    struct Raster : x68k::LineListener {
        x68k::Machine* m = nullptr;
        uint32_t loops = 0;
        bool seen = false;
        void onRaster(int) override {
            bool ok;
            if (seen || m->peek8(0x4000, ok) != 1) return;
            m68k::Registers r;
            m->getRegisters(r);
            loops = r.d[4];
            seen = true;
        }
        void onFrameEnd() override {}
    };
    for (int cpu : {68000, 68030, 68060}) {
        for (int reg = 0; reg <= 3; reg++) {
            uint32_t loops[2] = {0, 0};
            for (int late = 0; late < 2; late++) {
                x68k::Config cfg;
                if (cpu != 68000 && !cfg.setCpu(cpu)) continue;
                x68k::Machine m(cfg);
                CHECK_EQ(m.ok(), true);
                Raster raster;
                raster.m = &m;
                m.setLineListener(&raster);
                // 書く前と後の値。R01 のとき、表示の始まりはパルスより後にする
                static const uint16_t kFrom[4] = {0x89, 0x60, 0x60, 0x7c}, kTo[4] = {0xff, 0x20, 0x28, 0x48};
                // R00 を増やすと、このラスタの長さは変わらず、R03 の位置が 138 / 256 に早まる。ラスタの長さをそろえるため、
                // 比べる相手は R00 を変えずに、R03 を $7C の 138 / 256 にする
                const uint16_t to = reg == 0 && !late ? kFrom[0] : kTo[reg];
                const uint16_t addr = (uint16_t)(reg * 2);
                Rom rom;
                rom.put16(0x0d00, 0x7a01); // moveq #1,d5
                rom.put16(0x0d02, 0x4e73); // rte
                rom.code({0x21fc, 0x00fe, 0x0d00, 0x013c}); // move.l #$fe0d00,$13c.w (ベクタ $4f)
                if (reg == 1) rom.code({0x33fc, 0x0068, 0x00e8, 0x0004}); // R02
                if ((reg == 0 || reg == 3) && cpu != 68000) rom.code({0x33fc, 0x0008, 0x00e8, 0x0004}); // R02 (速い CPU でも、書くのが表示の始まりより後)
                rom.code({0x33fc, late ? kFrom[reg] : to, 0x00e8, addr});
                if (reg == 0) rom.code({0x33fc, (uint16_t)(late ? 0x7c : 0x43), 0x00e8, 0x0006}); // R03
                rom.code({0x33fc, 0x0001, 0x00e8, 0x002a});  // R21: プレーン 0 をコピー
                rom.code({0x33fc, 0x0001, 0x00e8, 0x002c});  // R22: ラスタブロック 0 → 1
                rom.code({0x13fc, 0x00ff, 0x00e0, 0x0000});  // move.b #$ff,$e00000 (転送元)
                rom.code({0x13fc, 0x0008, 0x00e8, 0x0481});  // 動作ポート: bit3 = 1
                rom.code({0x13fc, 0x0040, 0x00e8, 0x8017});  // VR = $40
                rom.code({0x13fc, 0x0000, 0x00e8, 0x8003});  // AER = 0
                rom.code({0x4238, 0x4000});                  // clr.b $4000
                if (reg == 1) {
                    rom.code({0x13fc, 0x0080, 0x00e8, 0x8013}); // IMRA = $80
                    rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
                    rom.code({0x46fc, 0x2000});                 // move.w #$2000,sr
                }
                if (reg == 2) { // 垂直表示期間の始まりを待つ (GPIP4)
                    rom.code({0x0839, 0x0004, 0x00e8, 0x8001, 0x66f6,   // btst #4,$e88001 / bne
                              0x0839, 0x0004, 0x00e8, 0x8001, 0x67f6}); // beq
                }
                if (reg == 1 || reg == 2) {
                    rom.code({0x4a39, 0x00e8, 0x8001, 0x6bf8,   // 0 になるまで待つ
                              0x4a39, 0x00e8, 0x8001, 0x6af8}); // 1 になるまで待つ
                } else {
                    rom.code({0x4a39, 0x00e8, 0x8001, 0x6af8,   // 1 になるまで待つ
                              0x4a39, 0x00e8, 0x8001, 0x6bf8}); // 0 になるまで待つ
                }
                rom.code({0x7a00, 0x7800});                             // moveq #0,d5 / moveq #0,d4
                if (reg == 0 || reg == 3) rom.code({0x4239, 0x00e0, 0x0200});       // clr.b $e00200 (転送先)
                rom.code({0x33fc, to, 0x00e8, addr});
                if (reg == 1) rom.code({0x5284, 0x4a85, 0x67fa});       // addq.l #1,d4 / tst.l d5 / beq.s
                if (reg == 2) rom.code({0x11fc, 0x0001, 0x4000,         // move.b #1,$4000
                                        0x5284, 0x0c84, 0x0000, 0x0400, 0x66f6}); // addq.l #1,d4 / cmpi.l #$400,d4 / bne.s
                if (reg == 0 || reg == 3) rom.code({0x5284, 0x4a39, 0x00e0, 0x0200, 0x67f6}); // addq.l #1,d4 / tst.b $e00200 / beq.s
                rom.code({0x13fc, 0x0000, 0x00e8, 0x8007}); // IERA = 0
                CHECK_EQ(runRom(m, rom, m.cpuHz() / 20).d6, 1); // 長い run() を 1 回だけ
                m68k::Registers r;
                m.getRegisters(r);
                loops[late] = r.d[4];
                if (reg == 2) {
                    CHECK_EQ(raster.seen, true);
                    loops[late] = raster.loops;
                }
                m.setLineListener(nullptr);
            }
            const int diff = (int)loops[1] - (int)loops[0];
            if (diff < -1 || diff > 1) printf("  %d R%02d: %u, %u loops\n", cpu, reg, loops[0], loops[1]);
            CHECK_EQ(diff >= -1 && diff <= 1, true);
        }
    }
}

// 前の作りのステートは、水平帰線期間の間ずっと H-SYNC が 1 になっている。それを版 version で保存して読み、割り込みの要求が
// 何回出るかを確かめる。aer: $80 なら立ち上がり、0 なら立ち下がり。wait: パルスの始まりから保存するまでのサイクル数。
// again: 読んだすぐあとに保存し、もう一度読む
void checkHsyncOldState(uint32_t version, uint16_t aer, int wait, bool again) {
    x68k::Machine a, b, c;
    Rom rom;
    rom.code({0x13fc, aer, 0x00e8, 0x8003});    // AER
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
    runRom(a, rom, 5000);
    bool h = true;
    for (int i = 0; i < 1000; i++) { // パルスの始まりを待つ
        a.run(1);
        const bool h2 = a.mfp().gpip(x68k::Mfp::GPIP_HSYNC);
        if (h2 && !h) break;
        h = h2;
    }
    a.run(wait);
    CHECK_EQ(a.mfp().gpip(x68k::Mfp::GPIP_HSYNC), false);
    a.mfp().setGpip(x68k::Mfp::GPIP_HSYNC, true);
    a.mfp().write(5, 0x7f); // IPRA の bit7 を消す (前の割り込みは受け付けた)
    std::vector<uint8_t> buf(x68k::stateSize(a) + 1024);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf.data(), buf.size(), n, version), true);
    const char* err = nullptr;
    for (x68k::Machine* m : {&b, &c}) {
        m->setIplRom(rom.b, sizeof rom.b);
        m->powerOn();
    }
    CHECK_EQ(x68k::loadState(b, buf.data(), n, err), true);
    x68k::Machine* m = &b;
    if (again) {
        CHECK_EQ(x68k::saveState(b, buf.data(), buf.size(), n), true);
        CHECK_EQ(x68k::loadState(c, buf.data(), n, err), true);
        m = &c;
    }
    // at までに (パルスの始まりからのサイクル数)、要求が want 回出る
    int pos = wait;
    auto expect = [&](int at, bool want) {
        m->run(at - pos);
        pos = at;
        const bool got = (m->mfp().read(5) & 0x80) != 0;
        if (got != want) printf("  version %u, AER $%02x, %d, again %d: at %d\n", version, aer, wait, again, at);
        CHECK_EQ(got, want);
        m->mfp().write(5, 0x7f);
    };
    // 1 ラスタは約 508 サイクル。パルスの終わりは約 55、表示は約 103 から約 456 まで
    const bool rise = aer != 0;
    if (wait < 103) expect(wait + 4, !rise); // 前の作りの立ち下がりがまだ済んでいない
    expect(490, false);
    // 次のパルスの始まり。表示のあとに保存していたら、前の作りの立ち上がりは済んでいる
    expect(508 + 30, rise && wait < 103);
    CHECK_EQ(m->mfp().gpip(x68k::Mfp::GPIP_HSYNC), true);
    expect(508 + 90, !rise); // パルスの終わり
    CHECK_EQ(m->mfp().gpip(x68k::Mfp::GPIP_HSYNC), false);
    expect(1016 + 30, rise); // その次からは、ふつうに要求する
    expect(1016 + 90, !rise);
}

// 水平同期パルスが表示の終わりより後まで続く設定 (R01 + 1 > R03) で、表示の終わりとパルスの終わりの間に保存したステート。
// 前の作りでもこの作りでも、この時刻の H-SYNC は 1 で、見分けるのは版だけ。版 32 までなら次のラスタのパルスの終わりまで 1 のまま、
// 今の版ならパルスの終わりで立ち下がり、次のラスタの始まりで立ち上がる。
// again: 版 32 までのステートを読み、パルスの終わりより後に今の版で保存して、もう一度読む
void checkHsyncLongPulseState(uint32_t version, uint16_t aer, bool again) {
    x68k::Machine a, b, c;
    Rom rom;
    rom.code({0x33fc, 0x0060, 0x00e8, 0x0002}); // R01 = $60: パルスの終わりは約 357 サイクル
    rom.code({0x33fc, 0x0008, 0x00e8, 0x0004}); // R02 = $08
    rom.code({0x33fc, 0x0030, 0x00e8, 0x0006}); // R03 = $30: 表示の終わりは約 177 サイクル
    rom.code({0x13fc, aer, 0x00e8, 0x8003});    // AER
    rom.code({0x13fc, 0x0080, 0x00e8, 0x8007}); // IERA = $80
    runRom(a, rom, 5000);
    bool h = true;
    for (int i = 0; i < 1000; i++) { // パルスの始まりを待つ
        a.run(1);
        const bool h2 = a.mfp().gpip(x68k::Mfp::GPIP_HSYNC);
        if (h2 && !h) break;
        h = h2;
    }
    const uint64_t rise0 = a.cycles();
    a.run(230);
    CHECK_EQ(a.mfp().gpip(x68k::Mfp::GPIP_HSYNC), true);
    a.mfp().write(5, 0x7f); // IPRA の bit7 を消す
    std::vector<uint8_t> buf(x68k::stateSize(a) + 1024);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf.data(), buf.size(), n, version), true);
    const char* err = nullptr;
    for (x68k::Machine* m : {&b, &c}) {
        m->setIplRom(rom.b, sizeof rom.b);
        m->powerOn();
    }
    CHECK_EQ(x68k::loadState(b, buf.data(), n, err), true);
    x68k::Machine* m = &b;
    int pos = (int)(a.cycles() - rise0); // run() は少し超えるので、実際に進んだサイクル数で数える
    auto expect = [&](int at, bool level, bool want) {
        const uint64_t c0 = m->cycles();
        m->run(at - pos);
        pos += (int)(m->cycles() - c0);
        const bool got = (m->mfp().read(5) & 0x80) != 0, now = m->mfp().gpip(x68k::Mfp::GPIP_HSYNC);
        if (got != want || now != level) printf("  version %u, AER $%02x, again %d: at %d (%d)\n", version, aer, again, at, pos);
        CHECK_EQ(got, want);
        CHECK_EQ(now, level);
        m->mfp().write(5, 0x7f);
    };
    const bool rise = aer != 0, old = version <= 32;
    expect(420, old, !old && !rise); // 今のラスタのパルスの終わり
    if (again) {
        CHECK_EQ(x68k::saveState(b, buf.data(), buf.size(), n), true);
        CHECK_EQ(x68k::loadState(c, buf.data(), n, err), true);
        m = &c;
    }
    expect(490, old, false);
    expect(508 + 40, true, !old && rise); // 次のラスタの始まり
    expect(508 + 400, false, !rise);      // そのパルスの終わり
    expect(1016 + 40, true, rise);
}

void testHsyncOldState() {
    for (uint16_t aer : {(uint16_t)0x80, (uint16_t)0}) {
        for (uint32_t version : {31u, 32u}) {
            checkHsyncLongPulseState(version, aer, false);
            checkHsyncLongPulseState(version, aer, true);
        }
        checkHsyncLongPulseState(x68k::STATE_VERSION, aer, false);
    }
    for (uint32_t version : {31u, 32u, (uint32_t)x68k::STATE_VERSION}) {
        for (uint16_t aer : {(uint16_t)0x80, (uint16_t)0}) {
            for (int wait : {70, 470}) {
                checkHsyncOldState(version, aer, wait, false);
                checkHsyncOldState(version, aer, wait, true);
            }
        }
    }
}

// RESET 命令で、MFP のレジスタが 0 に戻る
void testMfpResetInstruction() {
    // AER、IERA、IMRA、VR
    static const struct { uint32_t addr; uint8_t value; } kRegs[] = {{0xe88003, 0x46}, {0xe88007, 0x21}, {0xe88013, 0x21}, {0xe88017, 0x48}};
    for (bool reset : {false, true}) {
        Rom rom;
        for (const auto& r : kRegs) rom.code({0x13fc, r.value, (uint16_t)(r.addr >> 16), (uint16_t)r.addr}); // move.b #,addr
        if (reset) rom.code({0x4e70});
        x68k::Machine m{x68k::Config()};
        runRom(m, rom, 1000);
        for (const auto& r : kRegs) CHECK_EQ(m.read8(r.addr, m68k::FC_SUPER_DATA), reset ? 0 : r.value);
    }
}

void testHrlDotClock() {
    // R20 = $15 (31kHz、512 ドット)、R00 = $5B (736 ドット) で、HRL = 1 ならドットクロックは 69.552MHz / 4。
    // 16MHz で 1 フレーム (568 ラスタ) は 16MHz x 736 / 17.388MHz x 568 = 384,680 サイクル程度
    x68k::Machine m;
    Rom rom;
    rom.code({0x33fc, 0x0015, 0x00e8, 0x0028}); // move.w #$15,$e80028 (R20)
    rom.code({0x33fc, 0x005b, 0x00e8, 0x0000}); // move.w #$5b,$e80000 (R00)
    rom.code({0x13fc, 0x0002, 0x00e8, 0xe007}); // move.b #2,$e8e007 (HRL = 1)
    rom.code({0x60fe});
    runRom(m, rom, 0);
    m.runFrame();
    m.runFrame();
    uint64_t c0 = m.cpu().cycles();
    m.runFrame();
    uint64_t c = m.cpu().cycles() - c0;
    if (c < 383000 || c > 386500) printf("  cycles/frame %llu\n", (unsigned long long)c);
    CHECK_EQ(c >= 383000 && c <= 386500, true);
}

// 68000 のクロック (Config::setClockMHz の 10 / 16 / 24)。24MHz は XVI をクロックアップした実機で、システムポートは
// 16MHz モードと同じ $FE。画面のタイミングは実時間で決まるので、1 フレームのサイクル数はクロックに比例する
void testClock000() {
    {
        x68k::Config cfg;
        CHECK_EQ(cfg.setClockMHz(24), true);
        CHECK_EQ(cfg.cpuHz, 24000000);
        CHECK_EQ(cfg.cpuInfo, 0xfe);
        CHECK_EQ(cfg.setClockMHz(10), true);
        CHECK_EQ(cfg.cpuInfo, 0xff);
        CHECK_EQ(cfg.setClockMHz(20), false);
        CHECK_EQ(cfg.setClockMHz(32), false);
        CHECK_EQ(cfg.cpuHz, 10000000);
        CHECK_EQ(cfg.setClockMHz(24), true);
        CHECK_EQ(cfg.setCpu(68000), true); // 68000 のままなら選んだクロックを残す
        CHECK_EQ(cfg.cpuHz, 24000000);
        if (x68k::Config::has020()) {
            x68k::Config c060 = cfg;
            CHECK_EQ(c060.setCpu(68060), true);
            CHECK_EQ(c060.setClockMHz(24), false); // 68060 では選べない
            x68k::Config c030 = cfg;
            CHECK_EQ(c030.setCpu(68030), true);
            CHECK_EQ(c030.setClockMHz(24), false);
        }
    }
    uint64_t perFrame[2] = {};
    for (int k = 0; k < 2; k++) {
        x68k::Config cfg;
        cfg.setClockMHz(k ? 24 : 16);
        x68k::Machine m(cfg);
        Rom rom;
        rom.code({0x60fe});
        runRom(m, rom, 0);
        m.runFrame();
        m.runFrame();
        const uint64_t c0 = m.cpu().cycles();
        for (int i = 0; i < 10; i++) m.runFrame();
        perFrame[k] = m.cpu().cycles() - c0;
    }
    // 24MHz の 1 フレームは 16MHz の 1.5 倍のサイクル数 (ラスタごとの端数の扱いで 0.01% 以内のずれがある)
    const int64_t diff = (int64_t)perFrame[1] * 2 - (int64_t)perFrame[0] * 3;
    const int64_t tol = (int64_t)perFrame[0] * 3 / 10000;
    if (diff < -tol || diff > tol) printf("  cycles/10 frames %llu %llu\n", (unsigned long long)perFrame[0], (unsigned long long)perFrame[1]);
    CHECK_EQ(diff >= -tol && diff <= tol, true);
}

// ---------------------------------------------------------------- FDC から RAM への DMA (Machine::dmaReadBlock())

// XDF のイメージ: セクタごとに中身を変える (先頭のバイト = トラック、2 バイト目 = R、残りは位置)
uint8_t g_xdf[1261568];

// シリンダ 0 のヘッド 0 を R=1 から続けて読んだときの、先頭から k バイト目
uint8_t fdStream(uint32_t k) {
    const uint32_t r = 1 + k / 1024, i = k % 1024;
    return i == 0 ? 0 : i == 1 ? (uint8_t)r : (uint8_t)(i + r);
}

struct FdRead {
    uint8_t csr, cer;
    uint32_t mar, mtc;
    uint8_t result[7];
    int resultLen;
};

// DMAC のチャネル 0 と FDC を IOCS と同じ設定にして、シリンダ 0 のヘッド 0 の R=1 から count バイトを mar へ読む。
// mfc / dfc は DMAC の MFC / DFC に書くファンクションコード
FdRead fdRead(x68k::Machine& m, uint32_t mar, uint32_t count, int mfc, int dfc, int64_t cycles = 4000) {
    const int fc = m68k::FC_SUPER_DATA;
    const uint32_t b = 0xe84000;
    m.write8(b + 0x00, 0xff, fc);
    m.write8(b + 0x04, 0x80, fc); // DCR: 8 ビットのポート
    m.write8(b + 0x05, 0x82, fc); // OCR: デバイス → メモリ、バイト、外部要求
    m.write8(b + 0x06, 0x04, fc); // SCR: メモリ側は増やす、デバイス側は固定
    m.write8(b + 0x0a, (uint8_t)(count >> 8), fc);
    m.write8(b + 0x0b, (uint8_t)count, fc);
    for (int i = 0; i < 4; i++) m.write8(b + 0x0c + i, (uint8_t)(mar >> (24 - 8 * i)), fc);
    for (int i = 0; i < 4; i++) m.write8(b + 0x14 + i, (uint8_t)(0x00e94003 >> (24 - 8 * i)), fc);
    m.write8(b + 0x29, (uint8_t)mfc, fc);
    m.write8(b + 0x31, (uint8_t)dfc, fc);
    m.write8(b + 0x07, 0x80, fc);
    const uint8_t cmd[9] = {0x46, 0x00, 0x00, 0x00, 0x01, 0x03, 0x08, 0x1b, 0xff}; // READ DATA、N=3、EOT=8
    for (uint8_t v : cmd) m.write8(0xe94003, v, fc);
    m.run(cycles);
    FdRead r = {};
    r.csr = m.read8(b + 0x00, fc);
    r.cer = m.read8(b + 0x01, fc);
    r.mtc = (uint32_t)(m.read8(b + 0x0a, fc) << 8 | m.read8(b + 0x0b, fc));
    for (int i = 0; i < 4; i++) r.mar = r.mar << 8 | m.read8(b + 0x0c + i, fc);
    while (r.resultLen < 7 && (m.read8(0xe94001, fc) & 0xd0) == 0xd0) r.result[r.resultLen++] = m.read8(0xe94003, fc);
    return r;
}

// RAM の a からの n バイトのうち、fdStream() の skip バイト目からと違うバイトの数
int fdMismatch(x68k::Machine& m, uint32_t a, uint32_t skip, uint32_t n) {
    int bad = 0;
    bool ok;
    for (uint32_t j = 0; j < n; j++)
        if (m.peek8(a + j, ok) != fdStream(skip + j) || !ok) bad++;
    return bad;
}

// Machine::dmaReadBlock() は、1 バイトずつの転送 (dmaRead8 → Fdc::read、dmaWrite8 → RAM) と同じ結果になる分だけを
// まとめて転送する。Machine の中では 1 バイトずつの転送と比べられないので、1 バイトずつなら起きるはずの結果
// (RAM の中身、バスエラーで止まる番地、DMAC と FDC の結果) を確かめる
void testFdDmaBlock() {
    for (int t = 0; t < 154; t++)
        for (int r = 1; r <= 8; r++) {
            uint8_t* p = g_xdf + (t * 8 + r - 1) * 1024;
            for (int i = 0; i < 1024; i++) p[i] = (uint8_t)(i + t + r);
            p[0] = (uint8_t)t;
            p[1] = (uint8_t)r;
        }
    static x68k::FloppyImage img;
    CHECK_EQ(img.load(g_xdf, sizeof g_xdf, false, "a.xdf"), true);
    static x68k::Machine m; // RAM は 4MB
    Rom rom;
    runRom(m, rom);
    m.insertDisk(0, &img);
    const int sd = m68k::FC_SUPER_DATA, ud = m68k::FC_USER_DATA;
    const uint32_t ramSize = m.config().ramSize;
    bool ok;
    auto mark = [&](uint32_t a) { m.write8(a, 0xa5, sd); }; // 転送されないはずの番地に置く値

    // スーパーバイザの FC で 2 セクタ: TC はセクタの終わり
    mark(0x10000 + 2048);
    FdRead r = fdRead(m, 0x10000, 2048, sd, sd);
    CHECK_EQ(r.csr & 0xf8, 0x80);
    CHECK_EQ(r.mar, 0x10000 + 2048);
    CHECK_EQ(r.mtc, 0);
    CHECK_EQ(fdMismatch(m, 0x10000, 0, 2048), 0);
    CHECK_EQ(m.peek8(0x10000 + 2048, ok), 0xa5);
    CHECK_EQ(r.resultLen, 7);
    CHECK_EQ(r.result[0] & 0xc0, 0x00);
    CHECK_EQ(r.result[5], 3);

    // MAR の上位 8 ビットは本体のバスに出ない: $10020000 への転送は本体の $020000 に入る (MAR は 32 ビットで進む)。
    // 060turbo (68060) のときだけ、チャネル 0 はローカルメモリへ届ける (Machine::dmaMemAddr、testFdDmaLocal()。
    // tests/x68k/scsi_local_mem.cpp)。この Machine (68000) では折り返す
    r = fdRead(m, 0x10020000, 1024, sd, sd);
    CHECK_EQ(r.csr & 0xf8, 0x80);
    CHECK_EQ(r.mar, 0x10020000u + 1024);
    CHECK_EQ(fdMismatch(m, 0x20000, 0, 1024), 0);

    // RAM の終わりをまたぐ: 終わりまでの 100 バイトは入り、次のバイトでメモリのバスエラー
    r = fdRead(m, ramSize - 100, 1024, sd, sd);
    CHECK_EQ(r.csr & 0xf8, 0x90);
    CHECK_EQ(r.cer, 0x09);
    CHECK_EQ(r.mar, ramSize);
    CHECK_EQ(r.mtc, 1024 - 100);
    CHECK_EQ(fdMismatch(m, ramSize - 100, 0, 100), 0);
    CHECK_EQ(r.resultLen, 7);
    CHECK_EQ(r.result[0] & 0xc0, 0x40);
    CHECK_EQ(r.result[1], 0x10); // オーバーラン
    // RAM の最後の 1 バイトから: 1 バイトだけ入る
    m.write8(ramSize - 1, 0xa5, sd);
    r = fdRead(m, ramSize - 1, 16, sd, sd);
    CHECK_EQ(r.cer, 0x09);
    CHECK_EQ(r.mar, ramSize);
    CHECK_EQ(r.mtc, 15);
    CHECK_EQ(m.peek8(ramSize - 1, ok), fdStream(0));
    // RAM の外から: 1 バイトも入らない
    r = fdRead(m, ramSize, 16, sd, sd);
    CHECK_EQ(r.cer, 0x09);
    CHECK_EQ(r.mar, ramSize);
    CHECK_EQ(r.mtc, 16);

    // エリアセット ($E86001 = 3): ユーザの FC では $8000 より下がスーパーバイザ専用
    m.write8(0xe86001, 0x03, sd);
    // MFC がユーザで、境のすぐ下から: 最初のバイトでバスエラー (境から上にも書かない)
    mark(0x7fff);
    mark(0x8000);
    r = fdRead(m, 0x7fff, 1024, ud, sd);
    CHECK_EQ(r.csr & 0xf8, 0x90);
    CHECK_EQ(r.cer, 0x09);
    CHECK_EQ(r.mar, 0x7fff);
    CHECK_EQ(r.mtc, 1024);
    CHECK_EQ(m.peek8(0x7fff, ok), 0xa5);
    CHECK_EQ(m.peek8(0x8000, ok), 0xa5);
    CHECK_EQ(r.result[0] & 0xc0, 0x40);
    CHECK_EQ(r.result[1], 0x10);
    // MFC がユーザで、境から: 全部入る
    mark(0x8000 + 1024);
    r = fdRead(m, 0x8000, 1024, ud, sd);
    CHECK_EQ(r.csr & 0xf8, 0x80);
    CHECK_EQ(r.mtc, 0);
    CHECK_EQ(fdMismatch(m, 0x8000, 0, 1024), 0);
    CHECK_EQ(m.peek8(0x7fff, ok), 0xa5);
    CHECK_EQ(m.peek8(0x8000 + 1024, ok), 0xa5);
    CHECK_EQ(r.result[0] & 0xc0, 0x00);
    // MFC がスーパーバイザなら、境をまたいで入る
    r = fdRead(m, 0x7f00, 1024, sd, sd);
    CHECK_EQ(r.csr & 0xf8, 0x80);
    CHECK_EQ(fdMismatch(m, 0x7f00, 0, 1024), 0);
    // MFC がユーザで RAM の終わりをまたぐ
    r = fdRead(m, ramSize - 50, 1024, ud, sd);
    CHECK_EQ(r.cer, 0x09);
    CHECK_EQ(r.mar, ramSize);
    CHECK_EQ(r.mtc, 1024 - 50);
    CHECK_EQ(fdMismatch(m, ramSize - 50, 0, 50), 0);

    // DFC がユーザ: FDC のレジスタ (I/O) はスーパーバイザ専用なので、最初のバイトでデバイスのバスエラー
    mark(0x20000);
    r = fdRead(m, 0x20000, 1024, sd, ud);
    CHECK_EQ(r.csr & 0xf8, 0x90);
    CHECK_EQ(r.cer, 0x0a);
    CHECK_EQ(r.mar, 0x20000);
    CHECK_EQ(r.mtc, 1024);
    CHECK_EQ(m.peek8(0x20000, ok), 0xa5);
    CHECK_EQ(r.result[0] & 0xc0, 0x40);
    CHECK_EQ(r.result[1], 0x10);
    // そのあとも普通に読める (FDC は前の転送の途中のまま残っていない)
    r = fdRead(m, 0x20000, 3000, sd, sd);
    CHECK_EQ(r.csr & 0xf8, 0x80);
    CHECK_EQ(fdMismatch(m, 0x20000, 0, 3000), 0);
    CHECK_EQ(r.result[0] & 0xc0, 0x00);
    CHECK_EQ(r.result[5], 4); // R=3 の途中で TC
}

// CPU で src から n バイトを RAM の dst へ写す (68060 のローカルメモリは CPU からしか読めないので、確かめるために使う)。
// RAM の $60000 に小さなプログラムを置いて CPU を飛ばす
void cpuCopy(x68k::Machine& m, uint32_t src, uint32_t dst, uint32_t n) {
    const uint16_t prog[] = {
        0x41f9, (uint16_t)(src >> 16), (uint16_t)src, // lea src,a0
        0x43f9, (uint16_t)(dst >> 16), (uint16_t)dst, // lea dst,a1
        0x303c, (uint16_t)(n - 1),                    // move.w #n-1,d0
        0x12d8,                                       // loop: move.b (a0)+,(a1)+
        0x51c8, 0xfffc,                               // dbra d0,loop
        0x60fe,                                       // bra *
    };
    const uint32_t at = 0x60000;
    for (size_t i = 0; i < sizeof prog / 2; i++) {
        m.write8(at + (uint32_t)i * 2, (uint8_t)(prog[i] >> 8), m68k::FC_SUPER_DATA);
        m.write8(at + (uint32_t)i * 2 + 1, (uint8_t)prog[i], m68k::FC_SUPER_DATA);
    }
    m68k::Registers r;
    m.getRegisters(r);
    r.pc = at;
    r.sr = 0x2700;
    r.prefetch[0] = prog[0];
    r.prefetch[1] = prog[1];
    m.setRegisters(r);
    // 終わりの bra * まで進めば止まる位置なので、多めに動かす (キャッシュなしのローカルメモリは 1 バイトに 40 サイクルほど)
    m.run((int64_t)n * 200 + 10000);
    m.getRegisters(r);
    CHECK_EQ(r.pc, at + (uint32_t)sizeof prog - 2);
}

// フロッピーディスクの DMA (DMAC のチャネル 0) の MAR がローカルメモリの範囲 ($1xxxxxxx) を指すとき: 68060 では
// IPL ROM によらずローカルメモリへ届ける (Machine::dmaMemAddr。テスト用の IPL ROM は X68030 の IPL ROM 1.3 ではない)。
// 68000 / 68030 では、MAR の下位 24 ビット (本体のメモリ) に入る。チャネル 2 と 3 は 68060 でも下位 24 ビット
// (チャネル 1 は spc_test の testDmaLocal())
void testFdDmaLocal() {
    static x68k::FloppyImage img;
    CHECK_EQ(img.load(g_xdf, sizeof g_xdf, false, "a.xdf"), true); // testFdDmaBlock() が作った中身
    const int sd = m68k::FC_SUPER_DATA;
    const uint32_t kLocalSize = 16u << 20;
    for (int cpu : {68000, 68030, 68060}) {
        x68k::Config config;
        if (!config.setCpu(cpu)) continue;
        if (cpu == 68060) config.localMemSize = kLocalSize;
        x68k::Machine m(config);
        CHECK_EQ(m.ok(), true);
        Rom rom;
        runRom(m, rom);
        m.insertDisk(0, &img);
        bool ok;
        for (uint32_t j = 0; j < 1024; j++) m.write8(0x20000 + j, 0xa5, sd);
        FdRead r = fdRead(m, 0x10020000, 1024, sd, sd);
        CHECK_EQ(r.csr & 0xf8, 0x80);
        CHECK_EQ(r.mar, 0x10020000u + 1024);
        CHECK_EQ(r.mtc, 0);
        if (cpu != 68060) {
            CHECK_EQ(fdMismatch(m, 0x20000, 0, 1024), 0); // 本体の $020000 に入る
            continue;
        }
        // 68060: 本体の $020000 は変わらず、ローカルメモリの $10020000 に入る
        int kept = 0;
        for (uint32_t j = 0; j < 1024; j++) kept += m.peek8(0x20000 + j, ok) == 0xa5;
        CHECK_EQ(kept, 1024);
        cpuCopy(m, 0x10020000, 0x30000, 1024);
        CHECK_EQ(fdMismatch(m, 0x30000, 0, 1024), 0);
        // 積んである範囲の終わりをまたぐ: 終わりまでの 100 バイトは入り、その先は捨てる (エラーにならない)
        const uint32_t end = x68k::Config::LOCAL_MEM_BASE + kLocalSize;
        r = fdRead(m, end - 100, 1024, sd, sd);
        CHECK_EQ(r.csr & 0xf8, 0x80);
        CHECK_EQ(r.mar, end - 100 + 1024);
        CHECK_EQ(r.mtc, 0);
        cpuCopy(m, end - 100, 0x30000, 100);
        CHECK_EQ(fdMismatch(m, 0x30000, 0, 100), 0);
        // 積んでいないところから始まる転送: 正常に終わるが、どこにも入らない (本体の下位 24 ビットにも入らない)
        for (uint32_t j = 0; j < 1024; j++) m.write8((end & 0xffffff) + j, 0xa5, sd);
        r = fdRead(m, end, 1024, sd, sd);
        CHECK_EQ(r.csr & 0xf8, 0x80);
        CHECK_EQ(r.mar, end + 1024);
        kept = 0;
        for (uint32_t j = 0; j < 1024; j++) kept += m.peek8((end & 0xffffff) + j, ok) == 0xa5;
        CHECK_EQ(kept, 1024);
        // ローカルメモリの範囲の最後 ($1FFFFFFF) をまたぐ転送: $1FFFFFF0-$1FFFFFFF は積んでいないので捨て、
        // $20000000 からは範囲の外なので本体のバスの下位 24 ビット ($000000 から) に入る (今の作り。実機の DMAC は
        // ローカルメモリに届かないので比べられない)
        for (uint32_t j = 0; j < 0x40; j++) m.write8(j, 0xa5, sd);
        r = fdRead(m, 0x1ffffff0, 32, sd, sd);
        CHECK_EQ(r.mar, 0x20000010u);
        CHECK_EQ(r.mtc, 0);
        kept = 0;
        for (uint32_t j = 0; j < 0x10; j++) kept += m.peek8(j, ok) == 0xa5;
        CHECK_EQ(kept, 0);
        CHECK_EQ(fdMismatch(m, 0x0, 16, 16), 0);
        kept = 0;
        for (uint32_t j = 0x10; j < 0x40; j++) kept += m.peek8(j, ok) == 0xa5;
        CHECK_EQ(kept, 0x30);
        // チャネル 2 (オートリクエストのメモリ間の転送) は、68060 でも MAR の下位 24 ビット: $40000 の 256 バイトを
        // MAR = $10050000 へ写すと、本体の $050000 に入る
        for (uint32_t j = 0; j < 256; j++) {
            m.write8(0x40000 + j, (uint8_t)(j ^ 0x5a), sd);
            m.write8(0x50000 + j, 0xa5, sd);
        }
        const uint32_t b = 0xe84080;
        m.write8(b + 0x00, 0xff, sd);
        m.write8(b + 0x04, 0x08, sd); // DCR: 16 ビットのポート (デバイス側のアドレスは 1 ずつ進む)
        m.write8(b + 0x05, 0x81, sd); // OCR: デバイス → メモリ、バイト、オートリクエスト (最大の速さ)
        m.write8(b + 0x06, 0x05, sd); // SCR: メモリ側もデバイス側も増やす
        m.write8(b + 0x0a, 0x01, sd);
        m.write8(b + 0x0b, 0x00, sd);
        for (int i = 0; i < 4; i++) m.write8(b + 0x0c + i, (uint8_t)(0x10050000u >> (24 - 8 * i)), sd);
        for (int i = 0; i < 4; i++) m.write8(b + 0x14 + i, (uint8_t)(0x00040000u >> (24 - 8 * i)), sd);
        m.write8(b + 0x29, (uint8_t)sd, sd);
        m.write8(b + 0x31, (uint8_t)sd, sd);
        m.write8(b + 0x07, 0x80, sd);
        m.run(4000);
        CHECK_EQ(m.read8(b + 0x00, sd) & 0xf8, 0x80);
        int same = 0;
        for (uint32_t j = 0; j < 256; j++) same += m.peek8(0x50000 + j, ok) == (uint8_t)(j ^ 0x5a);
        CHECK_EQ(same, 256);
    }
    // 68060 でローカルメモリ 0: 範囲の全体が積んでいないところで、転送は正常に終わるが本体には入らない
    if (x68k::Config::has020()) {
        x68k::Config config;
        CHECK_EQ(config.setCpu(68060), true);
        config.localMemSize = 0;
        x68k::Machine m(config);
        CHECK_EQ(m.ok(), true);
        Rom rom;
        runRom(m, rom);
        m.insertDisk(0, &img);
        bool ok;
        for (uint32_t j = 0; j < 1024; j++) m.write8(0x20000 + j, 0xa5, sd);
        FdRead r = fdRead(m, 0x10020000, 1024, sd, sd);
        CHECK_EQ(r.csr & 0xf8, 0x80);
        CHECK_EQ(r.mar, 0x10020000u + 1024);
        CHECK_EQ(r.mtc, 0);
        int kept = 0;
        for (uint32_t j = 0; j < 1024; j++) kept += m.peek8(0x20000 + j, ok) == 0xa5;
        CHECK_EQ(kept, 1024);
    }
}

// チェーンで開始した DMAC のチャネルは、最初の表をすぐに読む (HD63450 は開始すると、転送の要求を待たずに表を読む)。
// CPU が開始の直後に MAR ($E840CC) を読んでも、表から読んだ番地が見える (ADPCM を IOCS の _ADPCMLOT で回し、
// MAR で再生位置を知るプログラムがある)
// RS-232C (SCC のチャネル A): 送ったバイトを返す相手につなぎ、9600bps で 1 バイト送ると、受信の割り込み
// (レベル 5、ベクタ $5C) が入り、データのポートから同じバイトが読める
struct EchoSerial : x68k::SerialLink {
    uint8_t q[16];
    int n = 0;
    int sent = 0;
    void send(uint8_t b) override {
        sent++;
        if (n < 16) q[n++] = b;
    }
    int receive() override {
        if (n == 0) return -1;
        int b = q[0];
        memmove(q, q + 1, (size_t)--n);
        return b;
    }
    bool carrier() override { return true; }
};

void testRs232cInterrupt() {
    x68k::Machine m;
    EchoSerial link;
    m.setSerialLink(&link);
    Rom rom;
    // 受信の割り込みの処理: D4 に受け取ったバイト、D5 = 1 にして止まる
    rom.put32(0x0d00, 0x183900e9); // move.b $e98007,d4
    rom.put16(0x0d04, 0x8007);
    rom.put16(0x0d06, 0x7a01); // moveq #1,d5
    rom.put16(0x0d08, 0x60fe);
    rom.code({0x21fc, 0x00fe, 0x0d00, 0x0170}); // move.l #$fe0d00,$170.w (ベクタ $5C)
    static const uint8_t kInit[][2] = {
        {9, 0xc0}, {2, 0x50}, {4, 0x44}, {12, 14}, {13, 0}, {14, 0x03}, {3, 0xc1}, {5, 0xea}, {1, 0x10}, {9, 0x09}};
    for (const auto& w : kInit) {
        rom.code({0x13fc, w[0], 0x00e9, 0x8005}); // move.b #reg,$e98005
        rom.code({0x13fc, w[1], 0x00e9, 0x8005}); // move.b #val,$e98005
    }
    rom.code({0x13fc, 0x0041, 0x00e9, 0x8007}); // move.b #'A',$e98007
    rom.code({0x46fc, 0x2000});                 // move.w #$2000,sr
    rom.code({0x60fe});
    Result r = runRom(m, rom, 16000); // 1 文字 (約 16400 サイクル) を送り終える前
    CHECK_EQ(link.sent, 0);
    CHECK_EQ(r.d5, 0);
    m.run(50000);
    m68k::Registers regs;
    m.cpu().getRegisters(regs);
    CHECK_EQ(link.sent, 1);
    CHECK_EQ(regs.d[5], 1);
    CHECK_EQ(regs.d[4] & 0xff, 0x41);
    m.setSerialLink(nullptr);
}

// チャネル A を読むときは周辺機器を今の時刻まで進める (machine.cpp の syncDevices())。送信バッファの空き (RR0 bit2) を
// 読み続け、空いたのが 1 文字の時間ちょうどに見えるか。進めないと、最大で 1 回の実行の区切り (256 サイクル) 遅れて見える
void testRs232cReadSync() {
    x68k::Machine m;
    EchoSerial link;
    m.setSerialLink(&link);
    Rom rom;
    static const uint8_t kInit[][2] = {
        {9, 0xc0}, {4, 0x44}, {12, 14}, {13, 0}, {14, 0x03}, {3, 0xc1}, {5, 0xea}, {1, 0x00}};
    for (const auto& w : kInit) {
        rom.code({0x13fc, w[0], 0x00e9, 0x8005}); // move.b #reg,$e98005
        rom.code({0x13fc, w[1], 0x00e9, 0x8005}); // move.b #val,$e98005
    }
    rom.code({0x13fc, 0x0041, 0x00e9, 0x8007}); // move.b #'A',$e98007 (すぐシフトレジスタに移る)
    rom.code({0x13fc, 0x0042, 0x00e9, 0x8007}); // move.b #'B',$e98007 (A を送り終えるまでバッファに残る)
    rom.code({0x7c00});                         // moveq #0,d6
    rom.code({0x1039, 0x00e9, 0x8005});         // L: move.b $e98005,d0 (RR0)
    rom.code({0x5286});                         // addq.l #1,d6
    rom.code({0x0800, 0x0002});                 // btst #2,d0
    rom.code({0x67f2});                         // beq.s L
    rom.code({0x7a01});                         // moveq #1,d5
    rom.code({0x60fe});
    Result r = runRom(m, rom, 40000);
    CHECK_EQ(r.d5, 1);
    CHECK_EQ(link.sent >= 1, 1);
    // 1 文字は 16384 サイクルで、1 回の繰り返しは I/O の待ちを含めて約 59 サイクルなので 278 回。
    // チャネル A を読むときに進めないと 282 回になった (区切りの 256 サイクルの分、遅れて見える)
    CHECK_EQ(r.d6 >= 277 && r.d6 <= 279, 1);
    m.setSerialLink(nullptr);
}

void testDmacChainLoadAtStart() {
    static x68k::Machine m;
    Rom rom;
    runRom(m, rom);
    const int fc = m68k::FC_SUPER_DATA;
    // $1000 の表: $2000 から $100 バイト、リンク先は自分 (輪)
    const uint8_t table[10] = {0x00, 0x00, 0x20, 0x00, 0x01, 0x00, 0x00, 0x00, 0x10, 0x00};
    for (int i = 0; i < 10; i++) m.write8(0x1000 + (uint32_t)i, table[i], fc);
    const uint32_t b = 0xe840c0; // チャネル 3 (ADPCM)
    m.write8(b + 0x00, 0xff, fc);
    m.write8(b + 0x04, 0x80, fc);
    m.write8(b + 0x05, 0x3e, fc); // OCR: メモリ → デバイス、バイト (パックなし)、リンクアレイチェーン、外部要求
    m.write8(b + 0x06, 0x04, fc);
    for (int i = 0; i < 4; i++) m.write8(b + 0x0c + i, 0xee, fc); // MAR と MTC に前の値を残しておく
    m.write8(b + 0x0a, 0xee, fc);
    m.write8(b + 0x0b, 0xee, fc);
    for (int i = 0; i < 4; i++) m.write8(b + 0x14 + i, (uint8_t)(0x00e92003 >> (24 - 8 * i)), fc);
    for (int i = 0; i < 4; i++) m.write8(b + 0x1c + i, (uint8_t)(0x00001000 >> (24 - 8 * i)), fc);
    m.write8(b + 0x07, 0x80, fc);
    // run() をはさまずに読む
    uint32_t mar = 0, bar = 0;
    for (int i = 0; i < 4; i++) mar = mar << 8 | m.read8(b + 0x0c + i, fc);
    for (int i = 0; i < 4; i++) bar = bar << 8 | m.read8(b + 0x1c + i, fc);
    const uint32_t mtc = (uint32_t)(m.read8(b + 0x0a, fc) << 8 | m.read8(b + 0x0b, fc));
    CHECK_EQ(m.read8(b + 0x00, fc) & 0xf8, 0x08); // ACT
    CHECK_EQ(mar, 0x2000);
    CHECK_EQ(mtc, 0x100);
    CHECK_EQ(bar, 0x1000);
    m.write8(b + 0x07, 0x10, fc); // 止める
}

struct Case {
    const char* name;
    void (*fn)();
};

} // namespace

#ifndef PIX68K_NO_CPU020
// X68030: 68030 のコアで動き、ハイメモリは繰り返さず、本体の 16MB は繰り返し見え、バスエラーは 68030 に届く
void testX68030() {
    x68k::Config cfg;
    CHECK_EQ(cfg.setCpu(68030), true);
    CHECK_EQ(cfg.setClockMHz(16), false); // X68030 のクロックは変えない
    {
        // 68000 に戻すと XVI (16MHz、$FE) に戻る。68000 のままなら選んだクロックを残す
        x68k::Config back = cfg;
        CHECK_EQ(back.setCpu(68000), true);
        CHECK_EQ(back.cpuHz, 16000000);
        CHECK_EQ(back.cpuInfo, 0xfe);
        x68k::Config ten;
        CHECK_EQ(ten.setClockMHz(10), true);
        CHECK_EQ(ten.setCpu(68000), true);
        CHECK_EQ(ten.cpuHz, 10000000);
        CHECK_EQ(ten.cpuInfo, 0xff);
    }
    cfg.highMemSize = 16 << 20;
    x68k::Machine* m = new x68k::Machine(cfg);
    CHECK_EQ(m->ok(), true);
    CHECK_EQ(m->cpu020() != nullptr, true);
    CHECK_EQ(m->cpuHz(), 25000000);
    Rom rom;
    rom.code({0x23fc, 0x1234, 0x5678, 0x0100, 0x0000}); // move.l #$12345678,$01000000 (ハイメモリ)
    rom.code({0x2039, 0x0100, 0x0000});                 // move.l $01000000,d0
    rom.code({0x2238, 0x0000});                         // move.l $0.w,d1
    rom.code({0x2439, 0x0200, 0x0000});                 // move.l $02000000,d2 ($000000 が見える)
    rom.code({0x1639, 0x00e8, 0xe00b});                 // move.b $e8e00b,d3 (CPU の種類)
    rom.code({0x1039, 0x1240, 0x0000});                 // move.b $12400000,d0 ($400000 の写し。4MB の先: バスエラー)
    rom.end();
    m->setIplRom(rom.b, sizeof rom.b);
    m->powerOn();
    m->run(20000);
    m68k::Registers r;
    m->getRegisters(r);
    CHECK_EQ(r.d[0], 0x12345678);
    CHECK_EQ(r.d[1], 0x00002000); // リセットの SSP ($FF0000 の写し)
    CHECK_EQ(r.d[2], 0x00002000);
    CHECK_EQ(r.d[3] & 0xff, 0xdc);
    CHECK_EQ(r.d[7], 1); // バスエラーの処理に入った
    CHECK_EQ(r.d[6], 0);
    // フォーマット $B のフレーム: フォールトアドレスは 32 ビットのまま、SSW は DF、RW (読み)、SIZE (バイト)、FC (5)
    bool ok;
    auto peek16 = [&](uint32_t a) { return (uint32_t)((m->peek8(a, ok) << 8) | m->peek8(a + 1, ok)); };
    uint32_t sp = 0x2000 - 92;
    CHECK_EQ(peek16(sp + 6), 0xb008);
    CHECK_EQ(peek16(sp + 10), 0x0155);
    CHECK_EQ((peek16(sp + 16) << 16) | peek16(sp + 18), 0x12400000);
    delete m;
}

// X68030 の内蔵 SCSI の ROM の先頭: ID 0-7 の起動の入り口、初期化の入り口、'SCSIIN'。入り口は IPL ROM の
// $FF0020 (起動) と $FF0024 (初期化) から取り、起動の入り口の $14 バイト前に 'SCSI' がなければ作らない
// 060turbo の速さ (Machine::setCpuSpeed): 単位は実機の 68060 の %。下限は Config::speed060、上限は
// Config::maxSpeedLimit060 (0 なら SPEED_MAX)
void testSpeed060() {
    {
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        x68k::Machine* m = new x68k::Machine(cfg);
        CHECK_EQ(m->cpuSpeed(), 100); // 既定は実機と同じ
        m->setCpuSpeed(50);
        CHECK_EQ(m->cpuSpeed(), 100);
        m->setCpuSpeed(400);
        CHECK_EQ(m->cpuSpeed(), 400);
        m->setCpuSpeed(100000);
        CHECK_EQ(m->cpuSpeed(), x68k::Machine::SPEED_MAX);
        delete m;
    }
    {
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        cfg.speed060 = 25;
        cfg.maxSpeedLimit060 = 100;
        x68k::Machine* m = new x68k::Machine(cfg);
        CHECK_EQ(m->cpuSpeed(), 25);
        m->setCpuSpeed(10);
        CHECK_EQ(m->cpuSpeed(), 25);
        m->setCpuSpeed(50);
        CHECK_EQ(m->cpuSpeed(), 50);
        m->setCpuSpeed(800);
        CHECK_EQ(m->cpuSpeed(), 100); // 実機の速さを超えない
        delete m;
    }
    {
        // 上限が下限より小さいときは、下限のまま
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        cfg.speed060 = 200;
        cfg.maxSpeedLimit060 = 100;
        x68k::Machine* m = new x68k::Machine(cfg);
        m->setCpuSpeed(3200);
        CHECK_EQ(m->cpuSpeed(), 200);
        delete m;
    }
}

// 060turbo のクロック (Config::setClockMHz の 50 / 75 / 100)。75MHz では X68000 の 1 秒が 7500 万サイクルになり、
// フレームの数 (時間) は 50MHz と同じで、同じ時間に実行する命令の数は 1.5 倍になる (100MHz では 1 億サイクルで 2 倍)
void testClock060() {
    {
        x68k::Config cfg;
        CHECK_EQ(cfg.setClockMHz(75), false); // 68000 では選べない
        CHECK_EQ(cfg.setCpu(68060), true);
        CHECK_EQ(cfg.cpuHz, 50000000);
        CHECK_EQ(cfg.busWait060, 6);
        CHECK_EQ(cfg.setClockMHz(16), false);
        CHECK_EQ(cfg.setClockMHz(24), false); // 68000 のクロックとは重ならない (下限は 25)
        CHECK_EQ(cfg.setClockMHz(75), true);
        CHECK_EQ(cfg.cpuHz, 75000000);
        CHECK_EQ(cfg.busWait060, 9); // 本体のバスの 1 回 (25MHz の 3 クロック = 120ns) は 75MHz の 9 サイクル
        CHECK_EQ(cfg.setCpu(68060), true); // 68060 のままなら選んだクロックを残す
        CHECK_EQ(cfg.cpuHz, 75000000);
        CHECK_EQ(cfg.setClockMHz(50), true);
        CHECK_EQ(cfg.busWait060, 6);
        CHECK_EQ(cfg.setClockMHz(100), true);
        CHECK_EQ(cfg.cpuHz, 100000000);
        CHECK_EQ(cfg.busWait060, 12); // 120ns は 100MHz の 12 サイクル
        CHECK_EQ(cfg.setClockMHz(197), false);
        CHECK_EQ(cfg.cpuHz, 100000000);
        // 好きな MHz: 60MHz。本体のバスの 1 回は 120ns のまま (60MHz の 7.2 サイクル。サイクル数は四捨五入した 7)
        CHECK_EQ(cfg.setClockMHz(60), true);
        CHECK_EQ(cfg.cpuHz, 60000000);
        CHECK_EQ(cfg.busWait060, 7);
        CHECK_EQ(cfg.busWait060Sub, x68k::Config::busNsToSub(60000000, 120));
        CHECK_EQ(cfg.setClockMHz(25), true);
        CHECK_EQ(cfg.busWait060, 3);
        CHECK_EQ(cfg.setClockMHz(196), true);
        CHECK_EQ(cfg.busWait060, 24); // 23.52 サイクル
        CHECK_EQ(cfg.setClockMHz(197), false); // $0CB8 (cpuHz / 6000) が 16 ビットの符号付きに入らない
        // 50 / 75 / 100MHz の 1/SUB サイクル単位の値は、整数のサイクル数と同じ (今までと変わらない)
        for (int mhz : {50, 75, 100}) {
            CHECK_EQ(cfg.setClockMHz(mhz), true);
            CHECK_EQ(cfg.busWait060Sub, (uint64_t)cfg.busWait060 * m68k::Cpu020::SUB);
        }
        // 試験で変えるとき (setBusWait060()) は両方を変える
        cfg.setBusWait060(4);
        CHECK_EQ(cfg.busWait060Sub, 4ull * m68k::Cpu020::SUB);
        CHECK_EQ(cfg.setClockMHz(75), true);
        x68k::Config back = cfg;
        CHECK_EQ(back.setCpu(68000), true);
        CHECK_EQ(back.cpuHz, 16000000);
        x68k::Config c030 = cfg;
        CHECK_EQ(c030.setCpu(68030), true);
        CHECK_EQ(c030.cpuHz, 25000000);
    }
    // オシレータを替えたのと同じ: どのクロックでも、Machine が CPU に渡す本体のバスの 1 回は 120ns。
    // 1.6 マイクロ秒の区切りの位置を時刻を戻しても保てるのは、周期のサイクル数が 480 の約数のクロック (60MHz は 96 サイクル)
    for (int mhz : {25, 50, 60, 61, 75, 100, 133, 196}) {
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        CHECK_EQ(cfg.setClockMHz(mhz), true);
        x68k::Machine* m = new x68k::Machine(cfg);
        CHECK_EQ(m->ok(), true);
        CHECK_EQ(m->cpuHz(), (uint32_t)mhz * 1000000u);
        const uint64_t sub = m->cpu020()->busWaitSub();
        CHECK_EQ(sub * 1000000000ull, 120ull * mhz * 1000000ull * m68k::Cpu020::SUB);
        CHECK_EQ(m->busSyncKeepsPhase(), 300 % mhz == 0);
        CHECK_EQ(m->cpuSpeed(), 100);
        delete m;
    }
    // k = 0 / 1 / 2: 50MHz / 75MHz / 100MHz、cache = 1 で命令キャッシュとデータキャッシュを有効にする
    for (int cache = 1; cache >= 0; cache--) {
        static const int kMHz[3] = {50, 75, 100};
        uint64_t frames[3] = {}, loops[3] = {};
        for (int k = 0; k < 3; k++) {
            x68k::Config cfg;
            cfg.setCpu(68060);
            cfg.setClockMHz(kMHz[k]);
            x68k::Machine* m = new x68k::Machine(cfg);
            CHECK_EQ(m->ok(), true);
            CHECK_EQ(m->cpuHz(), (uint32_t)kMHz[k] * 1000000u);
            Rom rom;
            if (cache) rom.code({0x203c, 0x8000, 0x8000, 0x4e7b, 0x0002}); // move.l #$80008000,d0 / movec d0,cacr
            rom.code({0x7000});         // moveq #0,d0
            rom.code({0x5280, 0x60fc}); // addq.l #1,d0 / bra.s *-2
            m->setIplRom(rom.b, sizeof rom.b);
            m->powerOn();
            m->runFrame(); // 始めの区切りをそろえる
            const uint64_t c0 = m->cycles(), f0 = m->frameCount();
            m68k::Registers r;
            m->getRegisters(r);
            const uint32_t d0 = r.d[0];
            while (m->cycles() - c0 < m->cpuHz()) m->run(10000); // X68000 の時間で 1 秒
            frames[k] = m->frameCount() - f0;
            m->getRegisters(r);
            loops[k] = r.d[0] - d0;
            delete m;
        }
        printf("  1 s, cache %s: 50MHz %llu frames %llu loops, 75MHz %llu frames %llu loops, 100MHz %llu frames %llu loops\n",
               cache ? "on" : "off", (unsigned long long)frames[0], (unsigned long long)loops[0],
               (unsigned long long)frames[1], (unsigned long long)loops[1], (unsigned long long)frames[2],
               (unsigned long long)loops[2]);
        CHECK_EQ(frames[0] > 50 && frames[0] < 70, true);
        CHECK_EQ(frames[1] + 1 >= frames[0] && frames[1] <= frames[0] + 1, true);
        CHECK_EQ(frames[2] + 1 >= frames[0] && frames[2] <= frames[0] + 1, true);
        if (cache) {
            // キャッシュに当たる間は、命令の数は 1.5 倍、100MHz では 2 倍 (1% まで)
            CHECK_EQ(loops[1] * 200 > loops[0] * 297 && loops[1] * 200 < loops[0] * 303, true);
            CHECK_EQ(loops[2] * 100 > loops[0] * 198 && loops[2] * 100 < loops[0] * 202, true);
        } else {
            // キャッシュを切ると、命令の取り出しは毎回本体のバス (ROM) に出る。その時間はクロックによらないので、
            // 命令の数は 1.5 倍より少ない (このループは 50MHz で 1 周 25 サイクル、うち取り出し 2 回が 21 サイクル)
            CHECK_EQ(loops[1] > loops[0] && loops[1] * 100 < loops[0] * 115, true);
            CHECK_EQ(loops[2] > loops[1] && loops[2] * 100 < loops[0] * 125, true);
        }
    }
}

// ---- 060turbo で X68030 の IPL ROM (1.3) を使うときの手当て (Machine::patchIplFor060) ----
// テスト用の IPL ROM に、X68030 の IPL ROM 1.3 の _ROMVER ($FF0030: move.l #$13921127,d0 / rts) を置く
void putRomver13(Rom& rom) {
    static const uint8_t kRomver30[] = {0x20, 0x3c, 0x13, 0x92, 0x11, 0x27, 0x4e, 0x75};
    memcpy(rom.b + 0x10030, kRomver30, sizeof kRomver30);
}

// IOCS のワークの $0CB8 の書き換え: IPL ROM 1.3 が測った値を $0CB8 / $0CBA に書くところ ($FF0198: swap d2 /
// move.l d2,(a0)) を、$FF0830 に置いた処理の呼び出しにする。$0CB8 は 8333 になり、$0CBA は測った値のまま。
// 元の命令が違うとき、$FF0830 からが空いていない ($FF でない) とき、_ROMVER が 1.3 でないときは書き換えない。
// k = 4 は 75MHz で、$0CB8 は cpuHz / 6000 = 12500。k = 5 は 100MHz で 16666
void testIplClockPatch060() {
    for (int k = 0; k < 6; k++) {
        Rom rom;
        if (k != 3) putRomver13(rom);
        rom.code({0x41f8, 0x0cb8});         // lea $0cb8.w,a0
        rom.code({0x243c, 0x2222, 0x1111}); // move.l #$22221111,d2
        rom.code({0x4ef9, 0x00ff, 0x0198}); // jmp $ff0198
        rom.put16(0x10198, k == 1 ? 0x4840 : 0x4842); // swap d2 (k = 1 は swap d0: 元の命令が違うので書き換えない)
        rom.put16(0x1019a, 0x2082);                  // move.l d2,(a0)
        rom.put16(0x1019c, 0x7c01);                  // moveq #1,d6
        rom.put16(0x1019e, 0x60fe);                  // bra.s *
        if (k == 2) rom.b[0x10835] = 0x00;           // 書き換えの処理を置くところが使われている
        x68k::Config cfg;
        CHECK_EQ(cfg.setCpu(68060), true);
        if (k == 4) CHECK_EQ(cfg.setClockMHz(75), true);
        if (k == 5) CHECK_EQ(cfg.setClockMHz(100), true);
        x68k::Machine* m = new x68k::Machine(cfg);
        // runRom() は最後に end() を足すが、プログラムは $FF0198 から先で止まる
        Result r = runRom(*m, rom, 200000);
        CHECK_EQ(r.d6, 1);
        bool ok;
        const uint32_t cb8 = (uint32_t)(m->peek8(0xcb8, ok) << 8 | m->peek8(0xcb9, ok));
        const uint32_t cba = (uint32_t)(m->peek8(0xcba, ok) << 8 | m->peek8(0xcbb, ok));
        const bool patched = m->peek8(0xff0198, ok) == 0x61;
        CHECK_EQ(patched, k == 0 || k >= 4);
        CHECK_EQ(m->peek8(0xff0830, ok), k == 0 || k >= 4 ? 0x48 : 0xff);
        // $0CBA は測った値のまま (k = 1 は d2 を入れ替えないので $2222 と $1111)
        CHECK_EQ(cb8, k == 0 ? 8333u : k == 4 ? 12500u : k == 5 ? 16666u : k == 1 ? 0x2222u : 0x1111u);
        CHECK_EQ(cba, k == 1 ? 0x1111u : 0x2222u);
        delete m;
    }
}

void testScsiRom30() {
    static uint8_t ipl[x68k::Machine::IPL_SIZE];
    static uint8_t out[x68k::Machine::SCSI_ROM_SIZE];
    memset(ipl, 0xff, sizeof ipl);
    auto put32 = [](uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)(v >> 24);
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)v;
    };
    auto get32 = [](const uint8_t* p) {
        return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    };
    put32(ipl + 0x10020, 0x00ff1234); // 起動の入り口
    put32(ipl + 0x10024, 0x00ff1200); // 初期化の入り口
    memcpy(ipl + 0x11234 - 0x14, "SCSI", 4);
    x68k::Machine::makeScsiRom30(ipl, out);
    for (int id = 0; id < 8; id++) CHECK_EQ(get32(out + id * 4), 0x00ff1234);
    CHECK_EQ(get32(out + 0x20), 0x00ff1200);
    CHECK_EQ(memcmp(out + 0x24, "SCSIIN", 6), 0);
    CHECK_EQ(out[0x2a], 0xff);
    CHECK_EQ(out[x68k::Machine::SCSI_ROM_SIZE - 1], 0xff);
    // 'SCSI' の印がなければ全部 $FF (内蔵 SCSI なし)
    memset(out, 0, sizeof out);
    memcpy(ipl + 0x11234 - 0x14, "XXXX", 4);
    x68k::Machine::makeScsiRom30(ipl, out);
    CHECK_EQ(get32(out), 0xffffffff);
    CHECK_EQ(out[0x24], 0xff);
}
#endif

// CPU が本体の 24 ビットのバスに出す番地 (boot_warn の SCSI の起動の番地の判定に使う。#560)
void testReachesBus24() {
    {
        x68k::Machine m;
        CHECK_EQ(m.reachesBus24(0x05ea0024), true);
        CHECK_EQ(m.reachesBus24(0x01ea0020), true);
    }
    {
        x68k::Config cfg;
        if (!cfg.setCpu(68030)) return;
        cfg.highMemSize = 4u << 20;
        x68k::Machine m(cfg);
        CHECK_EQ(m.reachesBus24(0x00ea0024), true);
        CHECK_EQ(m.reachesBus24(0xffea0024), true);
        CHECK_EQ(m.reachesBus24(0x01000000), false); // ハイメモリ
        CHECK_EQ(m.reachesBus24(0x013fffff), false);
        CHECK_EQ(m.reachesBus24(0x01400000), true); // ハイメモリの外
        CHECK_EQ(m.reachesBus24(0x10000000), true);
    }
    {
        x68k::Config cfg;
        if (!cfg.setCpu(68060)) return;
        x68k::Machine m(cfg);
        CHECK_EQ(m.reachesBus24(0x01000000), true); // 060turbo にハイメモリはない
        CHECK_EQ(m.reachesBus24(0x10000000), false); // ローカルメモリ
        CHECK_EQ(m.reachesBus24(0x1fffffff), false);
        CHECK_EQ(m.reachesBus24(0x20ea0020), true);
    }
}

// グラフィックの高速クリアの時刻 (issue #665)
// 測ったのは X68000 Compact XVI (68000 24MHz) だけ。512x512 で、V-DISP の立ち上がりから先頭の行が消えたと読めるまで 27〜36us
// (VRAM を順に読む間隔の約 20us と、1us 刻みのタイマの読み違いを含む)、bit1 が 1 の長さは最大 18049us (1 フレーム)。
// 水平表示期間の終わりに消すこと、bit1 が V-DISP と同時に変わること、68030 と 68060 でも同じことは、pix68k の決め方で、測った結果では
// ない。下の範囲は、その決め方から計算した時刻
void testGraphicClearTiming() {
    for (int cpu : {68000, 68030, 68060}) {
        x68k::Config cfg;
        if (!cfg.setCpu(cpu)) continue;
        x68k::Machine m(cfg);
        Rom rom;
        runRom(m, rom, 0);
        x68k::Video& v = m.video();
        auto crtc = [&](uint32_t n, uint16_t val) {
            v.crtcWrite(n * 2, (uint8_t)(val >> 8));
            v.crtcWrite(n * 2 + 1, (uint8_t)val);
        };
        crtc(0, 91); // 512x512 (31kHz)
        crtc(1, 9);
        crtc(2, 17);
        crtc(3, 81);
        crtc(4, 567);
        crtc(6, 40);
        crtc(7, 552);
        crtc(20, 0x0315);
        crtc(21, 0x000f);
        crtc(12, 0);
        crtc(13, 0);
        for (uint32_t o = 0; o < x68k::Video::GVRAM_SIZE; o++) v.gvramWrite(o, 0xff);
        auto vdisp = [&] { return m.mfp().gpip(x68k::Mfp::GPIP_VDISP); };
        auto bit1 = [&] { return (v.crtcRead(0x481) & 2) != 0; };
        while (!vdisp()) m.run(1);
        while (vdisp()) m.run(1);
        v.crtcWrite(0x481, 0x02);
        bool previous = false;
        int rises = 0;
        uint64_t started = 0, ended = 0, first = 0, last = 0;
        while (rises < 3) {
            m.run(1);
            const bool now = vdisp();
            if (now && !previous) {
                rises++;
                if (rises == 1) started = m.cycles();
                if (rises == 2) ended = m.cycles();
                if (rises == 1) CHECK_EQ(v.gvramWord(0), 0xffff);
            }
            previous = now;
            if (bit1() != (rises == 1)) {
                CHECK_EQ(bit1(), rises == 1);
                break;
            }
            if (!first && v.gvramWord(0) == 0) first = m.cycles();
            if (!last && v.gvramWord(511 * 512) == 0) last = m.cycles();
        }
        const double us = 1e6 / (double)cfg.cpuHz;
        const double toFirst = (double)(first - started) * us, toLast = (double)(last - started) * us;
        const double length = (double)(ended - started) * us;
        CHECK_EQ(toFirst > 26 && toFirst < 32, true);
        CHECK_EQ(toLast > 16240 && toLast < 16260, true); // 511 ラスタあと
        CHECK_EQ(length > 18000 && length < 18060, true); // 実機の len_us の最大は 18049
        if (failures) printf("  %d: first %.1fus, last %.1fus, length %.1fus\n", cpu, toFirst, toLast, length);
    }
}

// 高速クリアの途中で垂直表示期間 (R06、R07) を変える。実機では測っていない。安全な側として、V-DISP が 0 の間に CPU が書いたものは
// 消さず、V-DISP が 1 の間は、描いているのと同じラインだけを消す
void testGraphicClearWindowChange() {
    struct Rows : x68k::LineListener {
        void onRaster(int raster) override {
            if (on && raster >= 0) shown[raster & 511] = true;
        }
        void onFrameEnd() override {}
        bool on = false;
        bool shown[512] = {};
    };
    struct Change {
        const char* name;
        int start, end; // R06 と R07 (変える前は 40 と 552)
    };
    for (const Change& k : {Change{"same", 40, 552}, Change{"end before now", 40, 100}, Change{"shorter", 40, 400},
                            Change{"longer", 40, 566}, Change{"start later", 60, 552}, Change{"start earlier", 20, 552},
                            Change{"start after now", 400, 552}, Change{"empty", 300, 200}, Change{"wide and past", 0, 100}}) {
        x68k::Machine m;
        Rom rom;
        runRom(m, rom, 0);
        x68k::Video& v = m.video();
        auto crtc = [&](uint32_t n, uint16_t val) {
            v.crtcWrite(n * 2, (uint8_t)(val >> 8));
            v.crtcWrite(n * 2 + 1, (uint8_t)val);
        };
        const uint16_t regs[][2] = {{0, 91}, {1, 9}, {2, 17}, {3, 81}, {4, 567}, {6, 40}, {7, 552}, {20, 0x0315}, {21, 0x000f}, {12, 0}, {13, 0}};
        for (const auto& r : regs) crtc(r[0], r[1]);
        auto fill = [&] {
            for (uint32_t o = 0; o < x68k::Video::GVRAM_SIZE; o++) v.gvramWrite(o, 0xff);
        };
        auto vdisp = [&] { return m.mfp().gpip(x68k::Mfp::GPIP_VDISP); };
        auto bit1 = [&] { return (v.crtcRead(0x481) & 2) != 0; };
        auto wrong = [&](const bool* cleared) { // cleared の行だけが 0 か
            int n = 0;
            for (uint32_t y = 0; y < 512; y++) n += v.gvramWord(y * 512) != (cleared[y] ? 0 : 0xffff);
            return n;
        };
        static const bool none[512] = {};
        Rows rows;
        m.setLineListener(&rows);
        while (!vdisp()) m.run(1);
        while (vdisp()) m.run(1);
        fill();
        v.crtcWrite(0x481, 0x02);
        while (!bit1()) m.run(1);
        rows.on = true;
        while (v.gvramWord(200 * 512) != 0) m.run(1); // ライン 200 を消したところ
        crtc(6, (uint16_t)k.start);
        crtc(7, (uint16_t)k.end);
        while (vdisp()) m.run(1);
        CHECK_EQ(bit1(), true);
        CHECK_EQ(wrong(rows.shown), 0);
        // 帰線期間に書いたものは、クリアが終わるまで残る
        fill();
        for (int i = 0; i < 1000000 && !vdisp() && bit1(); i++) m.run(64);
        CHECK_EQ(wrong(none), 0);
        if (k.start < k.end) CHECK_EQ(bit1(), false); // 次の V-DISP の立ち上がりで終わる
        if (failures) {
            printf("  %s\n", k.name);
            m.setLineListener(nullptr);
            return;
        }
        m.setLineListener(nullptr);
    }
}

// 水平表示の途中 (ラスタを描いてから消すまで) に CRTC を変えても、描いたラインを消す (実機では測っていない)。その途中で保存して
// 別の Machine に読んでも同じ
void testGraphicClearRasterChange() {
    struct Lines : x68k::LineListener {
        void onRaster(int raster) override {
            last = raster;
            if (raster < 0) return;
            // Renderer::onRaster() と同じ分け方。インタレースは 2 ラインを描き、その片方を消す。
            // ここでは残りの垂直表示期間が 1 回なので、奇数のほう (Video::latchGraphicClear())
            const unsigned vd = v->reg(20) >> 2 & 3;
            int line = raster;
            if (vd == 0) {
                if (raster & 1) return;
                line = raster / 2;
            } else if (vd >= 2) {
                line = raster * 2 + 1;
            }
            cleared[(line + v->reg(13)) & 511] = true;
        }
        void onFrameEnd() override {}
        x68k::Video* v = nullptr;
        int last = -1;
        bool cleared[512] = {};
    };
    struct Change {
        int reg;
        uint16_t value;
    };
    for (const Change& k : {Change{6, 40}, Change{6, 20}, Change{6, 60}, Change{6, 400}, Change{7, 100}, Change{7, 566},
                            Change{13, 77}, Change{20, 0x0310}, Change{20, 0x0319}}) {
        x68k::Machine m, loaded;
        Rom rom, rom2;
        runRom(m, rom, 0);
        runRom(loaded, rom2, 0);
        x68k::Video& v = m.video();
        auto crtc = [&](uint32_t n, uint16_t val) {
            v.crtcWrite(n * 2, (uint8_t)(val >> 8));
            v.crtcWrite(n * 2 + 1, (uint8_t)val);
        };
        const uint16_t regs[][2] = {{0, 91}, {1, 9}, {2, 17}, {3, 81}, {4, 567}, {6, 40}, {7, 552}, {20, 0x0315}, {21, 0x000f}, {12, 0}, {13, 0}};
        for (const auto& r : regs) crtc(r[0], r[1]);
        auto vdisp = [](x68k::Machine& x) { return x.mfp().gpip(x68k::Mfp::GPIP_VDISP); };
        while (!vdisp(m)) m.run(1);
        while (vdisp(m)) m.run(1);
        for (uint32_t o = 0; o < x68k::Video::GVRAM_SIZE; o++) v.gvramWrite(o, 0xff);
        v.crtcWrite(0x481, 0x02);
        Lines lines;
        lines.v = &v;
        m.setLineListener(&lines);
        while (lines.last != 201 || !vdisp(m)) m.run(1);
        CHECK_EQ(v.gvramWord(200 * 512), 0);
        CHECK_EQ(v.gvramWord(201 * 512), 0xffff); // 描いたが、まだ消していない
        crtc((uint32_t)k.reg, k.value);
        std::vector<uint8_t> buf(x68k::stateSizeBound(m));
        size_t n = 0;
        const char* err = nullptr;
        CHECK_EQ(x68k::saveState(m, buf.data(), buf.size(), n), true);
        CHECK_EQ(x68k::loadState(loaded, buf.data(), n, err), true);
        Lines lines2 = lines;
        lines2.v = &loaded.video();
        loaded.setLineListener(&lines2);
        auto check = [&](x68k::Machine& x, Lines& l) {
            while (vdisp(x)) x.run(1);
            int wrong = 0;
            for (uint32_t y = 0; y < 512; y++) wrong += x.video().gvramWord(y * 512) != (l.cleared[y] ? 0 : 0xffff);
            CHECK_EQ(l.cleared[201], true);
            CHECK_EQ(wrong, 0);
            x.setLineListener(nullptr);
        };
        check(m, lines);
        check(loaded, lines2);
        if (failures) {
            printf("  R%02d = %u\n", k.reg, k.value);
            return;
        }
    }
}

int main() {
    const Case cases[] = {
        {"reset vector", testResetVector},
        {"memory map (peek)", testMemoryMapPeek},
        {"bus errors", testBusErrors},
        {"reaches the 24-bit bus", testReachesBus24},
        {"user I/O area", testUserIo},
        {"FC2 pin cut", testCutFc2Pin},
        {"68000 memory (12MB, no high memory)", testMemory68000},
        {"SRAM write protect", testSramWriteProtect},
        {"SRAM memory size", testSramMemorySize},
        {"SRAM initialization", testSramInit},
        {"SRAM initialization and power cycle", testSramInitPowerCycle},
        {"SRAM copied after power on", testSramCopiedAfterPowerOn},
        {"SRAM initialization and state", testSramInitState},
        {"CPU info", testCpuInfo},
        {"MFP timer interrupt", testMfpTimerInterrupt},
        {"STOP and interrupt cycles", testStopAndInterruptCycles},
        {"MFP prescaler change", testMfpPrescalerChange},
        {"frames", testFrames},
        {"68000 CPU speed", testCpuSpeed68000},
        {"68000 CPU speed: STOP and wake", testCpuSpeedStopWake},
        {"68000 CPU speed: time does not go back", testCpuSpeedMonotonic},
        {"68000 CPU speed: state", testCpuSpeedState},
        {"68000 STOP: state written before yac68k 1.0.0", testOldStopState},
        {"68000 STOP: state round trip", testStopStateRoundTrip},
        {"68000 max speed", testMaxSpeed68000},
        {"max speed settles below the cap", testMaxSpeedSettles},
        {"max speed: behind real time", testMaxSpeedBehind},
        {"RTC", testRtc},
        {"RTC digit writes", testRtcDigitWrites},
        {"RTC carry", testRtcCarry},
        {"H-SYNC interrupt", testHsyncInterrupt},
        {"line timing", testLineTiming},
        {"CRTC mirror and raster copy", testCrtcMirrorAndRasterCopy},
        {"H-SYNC pulse", testHsyncPulse},
        {"H-SYNC interrupt time", testHsyncIrqTime},
        {"H-SYNC falling interrupt enabled in the pulse", testHsyncFallIrqEnabledInPulse},
        {"H-SYNC falling interrupt enabled in the pulse (68030/68060)", testHsyncFallIrqEnabledInPulse020},
        {"CRTC writes that move the next event", testCrtcWriteMovesEvents},
        {"H-SYNC in an old state", testHsyncOldState},
        {"raster copy without a display period", testRasterCopyDisplayPeriods},
        {"raster copy from CPU", testRasterCopyFromCpu},
        {"graphic clear timing", testGraphicClearTiming},
        {"graphic clear: window changed on the way", testGraphicClearWindowChange},
        {"graphic clear: CRTC changed after a raster was drawn", testGraphicClearRasterChange},
        {"raster copy loop (IOCS)", testRasterCopyLoop},
        {"H-SYNC across long instructions", testHsyncAcrossLongInstructions},
        {"MFP registers after the RESET instruction", testMfpResetInstruction},
        {"HRL dot clock", testHrlDotClock},
        {"68000 clock", testClock000},
        {"TVRAM simultaneous write", testTvramSimultaneousWrite},
        {"FDC to RAM DMA in blocks", testFdDmaBlock},
        {"FDC DMA to 68060 local memory", testFdDmaLocal},
        {"DMAC chain: first descriptor is read at start", testDmacChainLoadAtStart},
        {"RS-232C interrupt", testRs232cInterrupt},
        {"RS-232C read sync", testRs232cReadSync},
#ifndef PIX68K_NO_CPU020
        {"X68030", testX68030},
        {"060turbo speed", testSpeed060},
        {"060turbo clock", testClock060},
        {"X68030 SCSI ROM header", testScsiRom30},
        {"060turbo with IPL ROM 1.3: $0CB8 patch", testIplClockPatch060},
#endif
    };
    for (const Case& c : cases) {
        int before = failures;
        c.fn();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", c.name);
    }
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
