// 拡張ボードのテスト: 数値演算プロセッサボード (CZ-6BP1 相当、x68k/fpu_board.h) と、まーきゅりーゆにっと (x68k/mercury.h)。
// まーきゅりーゆにっとの YMF288 の音そのものは opn3_test.cpp にある。
// 数値演算プロセッサボードは、68000 のソフトウェアが CIR を読み書きする手順 (MC68881UM 7.5) をそのまま
// FpuBoard に対して行う。最後に、テスト用の IPL ROM の 68000 の命令から $E9E000 を読み書きする。
// まーきゅりーゆにっとは、レジスタ、取り出す速さ、DMAC のチャネル 2 からの転送、音の合成を別のコアで行うとき
// (記録を当てる側) の音が 1 つのコアのときと同じになることを調べる。
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>
#include <vector>

#include "old_fpu_board_state_data.h"
#include "x68k/fpu_board.h"
#include "x68k/machine.h"
#include "x68k/mercury.h"
#include "x68k/sound.h"
#include "x68k/sound_replay.h"
#include "x68k/state.h"
#include "x68k/video_journal.h"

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

#ifndef PIX68K_NO_FPU_BOARD
// ---------------------------------------------------------------- 数値演算プロセッサボード

m68k::Mc68881State chipOf(const x68k::FpuBoard& b) {
    m68k::Mc68881State s;
    b.chipState(s);
    return s;
}

// 応答レジスタを次に読んだときの値 (写しで読むので、ボードの手順は進まない)
uint16_t nextResponse(const x68k::FpuBoard& b) {
    m68k::Mc68881 copy;
    CHECK_EQ(copy.loadState(chipOf(b)), true);
    return copy.read16(0x00);
}

void setFp(x68k::FpuBoard& b, int n, uint16_t signExp, uint64_t mant) {
    m68k::Mc68881State s = chipOf(b);
    s.fpu.fp[n].signExp = signExp;
    s.fpu.fp[n].mant = mant;
    CHECK_EQ(b.setChipState(s), true);
}

// 68000 のソフトウェアから見た CIR (16 ビットの読み書き)
struct Cir {
    x68k::FpuBoard b;
    uint16_t resp() { return b.read16(0x00); }
    void control() { b.write16(0x02, 0); }
    uint16_t save() { return b.read16(0x04); }
    void restore(uint16_t f) { b.write16(0x06, f); }
    uint16_t restoreRead() { return b.read16(0x06); }
    void cmd(uint16_t w) { b.write16(0x0a, w); }
    void cond(uint16_t c) { b.write16(0x0e, c); }
    // 68000 の move.l は上位の語から書く
    void put(uint32_t v) {
        b.write16(0x10, (uint16_t)(v >> 16));
        b.write16(0x12, (uint16_t)v);
    }
    uint32_t get() {
        uint32_t hi = b.read16(0x10);
        return hi << 16 | b.read16(0x12);
    }
    uint16_t regSelect() { return b.read16(0x14); }
    m68k::Mc68881State chip() const { return chipOf(b); }
    m68k::FpuExtended fp(int n) const { return chip().fpu.fp[n]; }
};

// コマンドの語 (cpGEN の 2 語目)
uint16_t gen(int opclass, int m, int n, int opmode) { return (uint16_t)(opclass << 13 | m << 10 | n << 7 | opmode); }
enum { L = 0, S = 1, X = 2, P = 3, W = 4, D = 5, B = 6 };

// <ea>,FPn の手順 (FMOVE.L #v,FPn など): 評価と転送のプリミティブ、$8900、オペランド、$0900、$0802
void loadLong(Cir& c, int n, uint32_t v, int opmode = 0x00, uint16_t first = 0x9504) {
    c.cmd(gen(2, L, n, opmode));
    CHECK_EQ(c.resp(), first);
    CHECK_EQ(c.resp(), 0x8900);
    c.put(v);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
}

// FMOVE.L FPn,<ea>: $8900、評価と転送のプリミティブ、$8900、オペランド、$0802
uint32_t storeLong(Cir& c, int n) {
    c.cmd(gen(3, L, n, 0));
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.resp(), 0xb104);
    CHECK_EQ(c.resp(), 0x8900);
    uint32_t v = c.get();
    CHECK_EQ(c.resp(), 0x0802);
    return v;
}

void testFpuBasic() {
    printf("fpu board: reset, write-only registers, general instructions\n");
    Cir c;
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(c.save(), 0x0000); // リセットの直後は NULL (下位バイトは決まっていない。MC68881UM 表 6-6)
    CHECK_EQ(c.b.read16(0x0a), 0xffff); // 書き込み専用
    CHECK_EQ(c.b.read16(0x1c), 0xffff);

    // FMOVE.L #3,FP0、FMOVE.L #4,FP1、FADD.X FP1,FP0、FMOVE.L FP0,<ea>
    loadLong(c, 0, 3);
    loadLong(c, 1, 4);
    c.cmd(gen(0, 1, 0, 0x22)); // FADD FP1,FP0 (レジスタどうし: $0900 のあと $0802)
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(storeLong(c, 0), 7);

    // FMOVE.D #1.5,FP2、FMUL.L #-2,FP2 → -3、FMOVE.D FP2,<ea>
    c.cmd(gen(2, D, 2, 0x00));
    CHECK_EQ(c.resp(), 0x9608);
    CHECK_EQ(c.resp(), 0x8900);
    c.put(0x3ff80000);
    c.put(0);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
    loadLong(c, 2, (uint32_t)-2, 0x23);
    c.cmd(gen(3, D, 2, 0));
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.resp(), 0xb208);
    CHECK_EQ(c.get(), 0xc0080000);
    CHECK_EQ(c.get(), 0);
    CHECK_EQ(c.resp(), 0x0802);

    // バイトのオペランドは 1 回 (上位バイト)。FMOVE.B #-2,FP3、FMOVE.B FP3,<ea>
    c.cmd(gen(2, B, 3, 0x00));
    CHECK_EQ(c.resp(), 0x9501);
    CHECK_EQ(c.resp(), 0x8900);
    c.b.write8(0x10, 0xfe);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(3, B, 3, 0));
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.resp(), 0xb101);
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.b.read16(0x10) >> 8, 0xfe); // 下位バイトは受け渡しに使わない (MC68881UM 図 7-4) ので、比べない
    CHECK_EQ(c.resp(), 0x0802);
    // ワード: FMOVE.W #300,FP3、FMOVE.W FP3,<ea>
    c.cmd(gen(2, W, 3, 0x00));
    CHECK_EQ(c.resp(), 0x9502);
    c.b.write16(0x10, 300);
    CHECK_EQ(c.resp(), 0x0900);
    c.cmd(gen(3, W, 3, 0));
    c.resp();
    CHECK_EQ(c.resp(), 0xb102);
    CHECK_EQ(c.b.read16(0x10), 300);
    CHECK_EQ(c.resp(), 0x0802);

    // FMOVECR #$32 (1.0),FP4 はレジスタどうしと同じ手順。FSQRT.X FP4 は 1、FMOVE.X FP4,<ea>
    c.cmd(gen(2, 7, 4, 0x32));
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(c.fp(4).signExp, 0x3fff);
    CHECK_EQ(c.fp(4).mant, 0x8000000000000000ull);
    c.cmd(gen(3, X, 4, 0));
    c.resp();
    CHECK_EQ(c.resp(), 0xb20c);
    CHECK_EQ(c.get(), 0x3fff0000);
    CHECK_EQ(c.get(), 0x80000000);
    CHECK_EQ(c.get(), 0);
    CHECK_EQ(c.resp(), 0x0802);

    // 定義されていない命令 (opclass 001) は F ラインの例外
    c.cmd(0x2000);
    CHECK_EQ(c.resp(), 0x5c0b); // 命令の前の例外なので PC = 1
    c.control();
    CHECK_EQ(c.resp(), 0x0802);
    // 待っていないオペランドの読み出しはプロトコル違反。制御に書くと待機に戻る
    c.b.read16(0x10);
    CHECK_EQ(c.resp(), 0x1d0d);
    c.control();
    CHECK_EQ(c.resp(), 0x0802);
}

void testFpuControlAndMovem() {
    printf("fpu board: control registers and FMOVEM\n");
    Cir c;
    // FMOVEM.L #imm,FPCR/FPSR/FPIAR (3 個): $960C。FPCR の下位 4 ビットなどは 0 になる
    c.cmd(gen(4, 7, 0, 0));
    CHECK_EQ(c.resp(), 0x960c);
    CHECK_EQ(c.resp(), 0x8900);
    c.put(0x0000003f);
    c.put(0x0f00ff07);
    c.put(0x00fe0100);
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(5, 7, 0, 0));
    CHECK_EQ(c.resp(), 0xb20c);
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.get(), 0x00000030);
    CHECK_EQ(c.get(), 0x0f00ff00);
    CHECK_EQ(c.get(), 0x00fe0100);
    CHECK_EQ(c.resp(), 0x0802);
    // 1 個: FPIAR は $9704 / $B304、FPCR は $9504 / $B104、2 個は $9608 / $B208
    c.cmd(gen(4, 1, 0, 0));
    CHECK_EQ(c.resp(), 0x9704);
    c.put(0x12345678);
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(5, 1, 0, 0));
    CHECK_EQ(c.resp(), 0xb304);
    CHECK_EQ(c.get(), 0x12345678);
    c.cmd(gen(4, 4, 0, 0));
    CHECK_EQ(c.resp(), 0x9504);
    c.put(0);
    c.cmd(gen(5, 4, 0, 0));
    CHECK_EQ(c.resp(), 0xb104);
    CHECK_EQ(c.get(), 0);
    c.cmd(gen(5, 6, 0, 0));
    CHECK_EQ(c.resp(), 0xb208);
    c.get();
    c.get();
    CHECK_EQ(c.resp(), 0x0802);
    // 命令アドレス CIR は FPIAR に入る
    c.b.write16(0x18, 0x00ff);
    c.b.write16(0x1a, 0x1234);
    CHECK_EQ(c.chip().fpu.fpiar, 0x00ff1234);

    loadLong(c, 0, 10);
    loadLong(c, 2, 20);
    loadLong(c, 7, 70);
    // FMOVEM.X FP0/FP2,<ea> (ポストインクリメント / 制御: bit7 が FP0): $A10C、レジスタ選択、FP0、FP2 の順
    c.cmd(0xe000 | 0x1000 | 0xa0);
    CHECK_EQ(c.resp(), 0xa10c);
    CHECK_EQ(c.resp(), 0x8900);
    CHECK_EQ(c.regSelect(), 0xa000);
    uint32_t r[6];
    for (uint32_t& v : r) v = c.get();
    CHECK_EQ(r[0], 0x40020000); // 10 = 1.25 x 2^3
    CHECK_EQ(r[1], 0xa0000000);
    CHECK_EQ(r[3], 0x40030000); // 20
    CHECK_EQ(c.resp(), 0x0802);
    // プレデクリメント (bit7 が FP7): リスト $81 は FP7、FP0 の順
    c.cmd(0xe000 | 0x81);
    CHECK_EQ(c.resp(), 0xa10c);
    CHECK_EQ(c.regSelect(), 0x8100);
    CHECK_EQ(c.get(), 0x40050000); // 70 = 1.09375 x 2^6
    c.get();
    c.get();
    CHECK_EQ(c.get(), 0x40020000);
    c.get();
    c.get();
    CHECK_EQ(c.resp(), 0x0802);
    // 動的なリスト: FMOVEM.X D3,<ea> から FP5 へ (メモリから)。$8C03 で D3 を受け取り、$810C
    c.cmd(0xc000 | 0x1000 | 0x0800 | 3 << 4);
    CHECK_EQ(c.resp(), 0x8c03);
    CHECK_EQ(c.resp(), 0x8900);
    c.put(0x04); // ポストインクリメントの bit2 = FP5
    CHECK_EQ(c.resp(), 0x810c);
    CHECK_EQ(c.regSelect(), 0x0400);
    c.put(0x7fff0000); // シグナリング NaN もそのまま入る
    c.put(0x00000000);
    c.put(0x00000001);
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(c.fp(5).signExp, 0x7fff);
    CHECK_EQ(c.fp(5).mant, 1);
    // リストが空なら、レジスタ選択を読んだら終わり
    c.cmd(0xc000 | 0x1000);
    CHECK_EQ(c.resp(), 0x810c);
    CHECK_EQ(c.regSelect(), 0x0000);
    CHECK_EQ(c.resp(), 0x0802);
}

void testFpuCondition() {
    printf("fpu board: conditions and BSUN\n");
    Cir c;
    loadLong(c, 0, 0);
    c.cmd(gen(0, 0, 0, 0x3a)); // FTST FP0 (0)
    c.resp();
    c.resp();
    c.cond(0x01); // EQ: 成立 (TF = 1)
    CHECK_EQ(c.resp(), 0x0801);
    CHECK_EQ(c.resp(), 0x0802);
    c.cond(0x0e); // NE: 不成立
    CHECK_EQ(c.resp(), 0x0800);
    // NaN にして、BSUN を起こす条件 (GT = $12) を調べる。許可していなければ BSUN を立てるだけ
    c.cmd(gen(2, S, 1, 0x00));
    c.resp();
    c.put(0x7fc00000);
    c.resp();
    c.cmd(gen(0, 1, 1, 0x3a)); // FTST FP1 (NaN)
    c.resp();
    c.cond(0x12);
    CHECK_EQ(c.resp(), 0x0800);
    CHECK_EQ(c.chip().fpu.fpsr & 0x8080, 0x8080); // BSUN と AEXC の IOP
    c.cond(0x08); // UN: 成立 (BSUN は起こさない)
    CHECK_EQ(c.resp(), 0x0801);
    // BSUN を許可すると、命令の前の例外 $5C30
    c.cmd(gen(4, 4, 0, 0));
    c.resp();
    c.put(0x8000);
    c.cond(0x12);
    CHECK_EQ(c.resp(), 0x5c30);
    c.control();
    // 条件の語の 32〜63 は、0〜31 と同じ (MC68881UM 4-130)
    c.cond(0x32);
    CHECK_EQ(c.resp(), 0x5c30);
    c.control();
    c.cond(0x20); // F: 不成立
    CHECK_EQ(c.resp(), 0x0800);
    c.cond(0x2f); // T: 成立
    CHECK_EQ(c.resp(), 0x0801);
}

void testFpuExceptions() {
    printf("fpu board: arithmetic exceptions, FSAVE / FRESTORE\n");
    Cir c;
    loadLong(c, 0, 5);
    loadLong(c, 6, 0);
    // DZ を許可して FDIV FP6,FP0。PC を求める ($4900)。FP0 は変えず、次のコマンドで $1C32
    c.cmd(gen(4, 4, 0, 0));
    c.resp();
    c.put(0x0400);
    c.cmd(gen(0, 6, 0, 0x20));
    CHECK_EQ(c.resp(), 0x4900);
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(c.fp(0).signExp, 0x4001); // 5 のまま
    // ここで FSAVE: IDLE のフレームの BIU フラグ (最初に送るロング) の bit27 が 0 (保留あり)
    CHECK_EQ(c.save(), 0x1f18);
    uint32_t frame[6];
    for (int i = 5; i >= 0; i--) frame[i] = c.get(); // 高いアドレスから
    CHECK_EQ(frame[5] & 0x08000000, 0);
    CHECK_EQ(frame[0] >> 16, gen(0, 6, 0, 0x20));
    // 保留はフレームに移ったので、次のコマンドは実行される (FPSR の例外ステータスも消える)
    const uint32_t savedFpsr = c.chip().fpu.fpsr; // 例外ハンドラが FMOVEM で保存した FPSR の代わり
    CHECK_EQ(savedFpsr & 0x0400, 0x0400);
    loadLong(c, 1, 1, 0x00, 0xd504);
    // FRESTORE で戻し、FPSR も戻すと、また保留になる (例外の種類は FPCR の ENABLE と FPSR の EXC で決まる)
    c.restore(0x1f18);
    CHECK_EQ(c.restoreRead(), 0x1f18);
    for (int i = 0; i < 6; i++) c.put(frame[i]); // 低いアドレスから
    c.cmd(gen(4, 2, 0, 0)); // FMOVE.L <ea>,FPSR (保留していても知らせずに実行する)
    CHECK_EQ(c.resp(), 0x9504);
    c.put(savedFpsr);
    CHECK_EQ(c.resp(), 0x0802);
    // FMOVE.L FPSR,<ea> と FMOVEM も知らせずに実行する (MC68881UM 6.4.2.2、7.5.4.1)
    c.cmd(gen(5, 2, 0, 0));
    CHECK_EQ(c.resp(), 0xb104);
    CHECK_EQ(c.get(), savedFpsr);
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(0xf000 | 0x80); // FMOVEM.X FP0,<ea> (ポストインクリメントの形、静的なリスト)
    CHECK_EQ(c.resp(), 0xa10c);
    CHECK_EQ(c.regSelect(), 0x8000);
    c.get();
    c.get();
    c.get();
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(2, L, 1, 0));
    CHECK_EQ(c.resp(), 0x1c32);
    c.control();
    // 同じフレームを、FPCR と FPSR を INEX2 に変えて戻すと、INEX の例外 ($1C31) になる
    c.restore(0x1f18);
    for (int i = 0; i < 6; i++) c.put(frame[i]);
    c.cmd(gen(4, 4, 0, 0)); // FPCR
    c.resp();
    c.put(0x0200);
    c.cmd(gen(4, 2, 0, 0)); // FPSR
    c.resp();
    c.put(0x0200);
    c.cmd(gen(2, L, 1, 0));
    CHECK_EQ(c.resp(), 0x1c31);
    c.control();
    c.cmd(gen(4, 4, 0, 0));
    c.resp();
    c.put(0x0400); // 下の試験のため DZ の許可に戻す
    c.control(); // 例外の受け付け
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(2, L, 1, 0));
    CHECK_EQ(c.resp(), 0xd504); // 例外を許可しているので PC を求める
    c.put(9);
    CHECK_EQ(c.resp(), 0x0900);

    // FMOVE.L FP2,<ea> で INEX2 を許可: $C900 (PC)、送り終えると命令の途中の例外 $1D31
    c.cmd(gen(4, 4, 0, 0));
    c.resp();
    c.put(0x0200);
    c.cmd(gen(2, D, 2, 0));
    c.resp();
    c.put(0x3ff80000); // 1.5
    c.put(0);
    c.resp();
    c.cmd(gen(3, L, 2, 0));
    CHECK_EQ(c.resp(), 0xc900);
    CHECK_EQ(c.resp(), 0xb104);
    CHECK_EQ(c.get(), 2);
    CHECK_EQ(c.resp(), 0x1d31);
    c.control();
    CHECK_EQ(c.resp(), 0x0802);

    // 正しくないフォーマット語は $0200 (下位バイトは決まっていない)。NULL はリセット (以後の FSAVE は NULL)
    c.restore(0x1238);
    CHECK_EQ(c.restoreRead(), 0x0200);
    c.restore(0x0000);
    CHECK_EQ(c.restoreRead(), 0x0000);
    CHECK_EQ(c.save(), 0x0000);
    CHECK_EQ(c.fp(0).signExp, 0x7fff);
    CHECK_EQ(c.chip().fpu.fpcr, 0);
}

// 例外を知らせたあとの FSAVE。MC68881 は、受け付け (制御への書き込み) で保留を消すので、受け付ける前のフレームだけに
// 保留が残る (MC68881UM 6-34)。ハンドラが bit27 を立てて FRESTORE すると、もう知らせない (同 5.2.2)
void testFpuHandlerFrame() {
    printf("fpu board: FSAVE in the exception handler\n");
    Cir c;
    loadLong(c, 0, 5);
    loadLong(c, 6, 0);
    c.cmd(gen(4, 4, 0, 0)); // DZ を許可
    c.resp();
    c.put(0x0400);
    c.cmd(gen(0, 6, 0, 0x20)); // FDIV FP6,FP0 (保留)
    c.resp();
    c.resp();
    c.cmd(gen(0, 6, 0, 0x22));
    CHECK_EQ(c.resp(), 0x1c32);
    // 受け付ける前の FSAVE: 保留あり
    CHECK_EQ(c.save(), 0x1f18);
    uint32_t frame[6];
    for (int i = 5; i >= 0; i--) frame[i] = c.get();
    CHECK_EQ(frame[5] & 0x08000000, 0);
    // 戻すと、次の演算でまた知らせる。受け付けたあとの FSAVE は保留なし
    c.restore(0x1f18);
    for (int i = 0; i < 6; i++) c.put(frame[i]);
    c.cmd(gen(0, 6, 0, 0x22));
    CHECK_EQ(c.resp(), 0x1c32);
    c.control(); // 例外の受け付け
    uint32_t after[6];
    CHECK_EQ(c.save(), 0x1f18);
    for (int i = 5; i >= 0; i--) after[i] = c.get();
    CHECK_EQ(after[5] & 0x08000000, 0x08000000);
    // bit27 を立てて戻すと、次の演算は実行される
    frame[5] |= 0x08000000;
    c.restore(0x1f18);
    for (int i = 0; i < 6; i++) c.put(frame[i]);
    c.cmd(gen(0, 0, 1, 0x00)); // FMOVE FP0,FP1
    CHECK_EQ(c.resp(), 0x4900);
    CHECK_EQ(c.resp(), 0x0802);
    // 新しい演算を始めたあとの FSAVE は、保留なしのフレーム
    CHECK_EQ(c.save(), 0x1f18);
    for (int i = 5; i >= 0; i--) frame[i] = c.get();
    CHECK_EQ(frame[5] & 0x08000000, 0x08000000);
}

// バイトの読み書き。MC68881 は 16 ビットのバスで、CPU がどちらのバイトを求めているかを見ないので、1 バイトの読み書きも
// 語の読み書き 1 回と同じに進む (yac68k の docs/fpu.md)
void testFpuBytes() {
    printf("fpu board: byte access\n");
    Cir c;
    CHECK_EQ(c.b.read8(0x01), 0x02); // $0802 の下位バイト
    c.b.write8(0x0a, 0x00);          // コマンド $0000 (FMOVE FP0,FP0)
    CHECK_EQ(c.b.read8(0x01), 0x00); // $0900 の下位バイト。次の応答へ進む
    CHECK_EQ(c.b.read8(0x01), 0x02);
    c.b.write8(0x0b, 0x00);          // 奇数番地に書いても、同じ値の語を書いたのと同じ
    CHECK_EQ(c.b.read8(0x00), 0x09); // 上位バイトを読んでも進む
    CHECK_EQ(c.resp(), 0x0802);
    // 定義されていない命令 (opclass 001) を上位バイトだけ書く: $2020。例外の応答は、受け付けるまで残る
    c.b.write8(0x0a, 0x20);
    CHECK_EQ(c.b.read8(0x00), 0x5c);
    CHECK_EQ(c.b.read8(0x01), 0x0b);
    c.b.write8(0x02, 0x00); // 制御: 待機に戻る
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(0x2000);
    CHECK_EQ(c.resp(), 0x5c0b);
    c.b.write8(0x03, 0x00); // 制御は奇数番地でもよい
    CHECK_EQ(c.resp(), 0x0802);
    // 奇数番地に書いても、同じバイトが語の上位と下位の両方に出る: $2020 (上位がなければ $0020 の FDIV)、$1212 と $3434
    c.b.write8(0x0b, 0x20);
    CHECK_EQ(c.resp(), 0x5c0b);
    c.control();
    c.cmd(gen(2, L, 1, 0));
    c.resp();
    c.b.write8(0x10, 0x12);
    c.b.write8(0x13, 0x34);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(c.resp(), 0x0802);
    CHECK_EQ(storeLong(c, 1), 0x12123434);
    c.cmd(gen(2, B, 1, 0));
    c.resp();
    c.b.write8(0x11, 0x85); // バイトのオペランドは語の上位
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(storeLong(c, 1), 0xffffff85);
    // 1 バイトのオペランドは、$10 を 1 回読み書きする
    c.cmd(gen(2, B, 0, 0));
    CHECK_EQ(c.resp(), 0x9501);
    c.b.write8(0x10, 0x85);
    CHECK_EQ(c.resp(), 0x0900);
    c.cmd(gen(3, B, 0, 0));
    c.resp();
    CHECK_EQ(c.resp(), 0xb101);
    CHECK_EQ(c.b.read8(0x10), 0x85);
    CHECK_EQ(c.resp(), 0x0802);
}

void testFpuBusyFrame() {
    printf("fpu board: FSAVE in the middle of an instruction (busy frame)\n");
    Cir c;
    loadLong(c, 0, 1);
    // FADD.D #2.0,FP0 の途中 (1 ロングだけ送った) で FSAVE / FRESTORE し、残りを送る
    c.cmd(gen(2, D, 0, 0x22));
    CHECK_EQ(c.resp(), 0x9608);
    c.put(0x40000000);
    CHECK_EQ(c.save(), 0x1fb4);
    uint32_t frame[45];
    for (int i = 44; i >= 0; i--) frame[i] = c.get();
    CHECK_EQ(c.resp(), 0x0802);
    loadLong(c, 3, 33); // ほかの命令
    c.restore(0x1fb4);
    CHECK_EQ(c.restoreRead(), 0x1fb4);
    for (uint32_t v : frame) c.put(v);
    c.put(0);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(storeLong(c, 0), 3);
    CHECK_EQ(storeLong(c, 3), 33);

    // 例外を保留したまま FMOVEM.L FPCR/FPSR,<ea> を始め、その途中で FSAVE / FRESTORE しても、保留は残る
    Cir d;
    loadLong(d, 0, 5);
    loadLong(d, 6, 0);
    d.cmd(gen(4, 4, 0, 0)); // DZ を許可
    d.resp();
    d.put(0x0400);
    d.cmd(gen(0, 6, 0, 0x20)); // FDIV FP6,FP0 (DZ を保留)
    d.resp();
    d.resp();
    d.cmd(gen(5, 6, 0, 0)); // FPCR と FPSR を出す (保留していても始める)
    CHECK_EQ(d.resp(), 0xb208);
    CHECK_EQ(d.get(), 0x0400u); // FPCR
    CHECK_EQ(d.save(), 0x1fb4);
    for (int i = 44; i >= 0; i--) frame[i] = d.get();
    CHECK_EQ(frame[44] & 0x08000000, 0); // BIU フラグ: 保留あり
    d.restore(0x1fb4);
    for (uint32_t v : frame) d.put(v);
    CHECK_EQ(d.get() & 0x0400, 0x0400u); // 残りの FPSR (DZ)
    CHECK_EQ(d.resp(), 0x0802);
    d.cmd(gen(0, 0, 1, 0x00));
    CHECK_EQ(d.resp(), 0x1c32);
}

void testFpuPacked() {
    printf("fpu board: packed decimal with a dynamic k factor\n");
    Cir c;
    loadLong(c, 0, 1234);
    // 静的な k (k = 2) と、D1 で渡す動的な k (2) は同じ結果
    c.cmd(gen(3, P, 0, 2));
    c.resp();
    CHECK_EQ(c.resp(), 0xb20c);
    uint32_t a[3] = {c.get(), c.get(), c.get()};
    CHECK_EQ(c.resp(), 0x0802);
    c.cmd(gen(3, 7, 0, 1 << 4));
    CHECK_EQ(c.resp(), 0x8c01);
    CHECK_EQ(c.resp(), 0x8900);
    c.put(2);
    CHECK_EQ(c.resp(), 0x8900); // 変換の間 (MC68881UM 7.5.1.3、図 7-20)
    CHECK_EQ(c.resp(), 0xb20c);
    CHECK_EQ(c.resp(), 0x8900);
    uint32_t b[3] = {c.get(), c.get(), c.get()};
    CHECK_EQ(c.resp(), 0x0802);
    for (int i = 0; i < 3; i++) CHECK_EQ(a[i], b[i]);
    CHECK_EQ(a[0], 0x00030001); // 1.2E+3 (k = 2 で 2 桁)
    CHECK_EQ(a[1], 0x20000000);
}

// ボード 1 枚分の状態を読み書きする (Machine のステートの中の、ボードの部分だけ)
bool boardState(x68k::FpuBoard& b, x68k::StateIO::Mode mode, uint8_t* buf, size_t cap, uint32_t version, size_t* used = nullptr) {
    x68k::StateIO s(mode, buf, cap, version);
    b.state(s);
    if (used) *used = s.pos();
    return s.ok();
}

// 版 29 のステートを読んで、手順の続きをする (old_fpu_board_state_data.h)
void testOldFpuBoardState() {
    printf("fpu board: states of version 29\n");
    for (const OldFpuState& o : kOldFpuStates) {
        const int before = failures;
        uint8_t buf[378] = {};
        memcpy(buf, o.data, o.size);
        Cir c;
        loadLong(c, 7, 1); // 読む前の別の状態
        c.cmd(gen(2, D, 0, 0x22));
        c.resp();
        const m68k::Mc68881State was = c.chip();
        CHECK_EQ(boardState(c.b, x68k::StateIO::CHECK, buf, sizeof buf, 29), true);
        CHECK_EQ(c.chip().fpu.fp[7].mant, was.fpu.fp[7].mant); // 確かめるだけで、変えない
        CHECK_EQ(c.chip().phase, was.phase);
        size_t used = 0;
        CHECK_EQ(boardState(c.b, x68k::StateIO::LOAD, buf, sizeof buf, 29, &used), true);
        CHECK_EQ(used, sizeof buf);
        // 今の版で書いて読み直したものも、同じに続く
        uint8_t now[400];
        size_t n = 0;
        CHECK_EQ(boardState(c.b, x68k::StateIO::SAVE, now, sizeof now, x68k::STATE_VERSION, &n), true);
        CHECK_EQ(n, 203);
        Cir d;
        CHECK_EQ(boardState(d.b, x68k::StateIO::LOAD, now, n, x68k::STATE_VERSION), true);
        for (Cir* e : {&c, &d}) {
            char kind;
            unsigned off, value;
            int len = 0;
            for (const char* p = o.next; sscanf(p, " %c%x=%x%n", &kind, &off, &value, &len) == 3; p += len) {
                if (kind == 'w') e->b.write16(off, (uint16_t)value);
                else if (kind == 'r') CHECK_EQ(e->b.read16(off), value);
                else
                    for (unsigned i = 0; i < off; i++) {
                        if (kind == 'S') e->get();
                        else e->put(0);
                    }
            }
        }
        if (failures != before) printf("  in: %s\n", o.name);
    }

    // 版 29 で書いて読むと、レジスタは残り、手順は待機になる
    Cir c;
    loadLong(c, 3, 77);
    c.cmd(gen(2, D, 3, 0x22));
    c.resp();
    c.put(0x40000000);
    uint8_t buf[378];
    size_t n = 0;
    CHECK_EQ(boardState(c.b, x68k::StateIO::SAVE, buf, sizeof buf, 29, &n), true);
    CHECK_EQ(n, sizeof buf);
    CHECK_EQ(buf[179], 0);
    Cir d;
    CHECK_EQ(boardState(d.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
    CHECK_EQ(d.resp(), 0x0802);
    CHECK_EQ(storeLong(d, 3), 77);
    // 例外の保留も残る
    c.control();
    loadLong(c, 0, 5);
    loadLong(c, 6, 0);
    c.cmd(gen(4, 4, 0, 0)); // DZ を許可
    c.resp();
    c.put(0x0400);
    c.cmd(gen(0, 6, 0, 0x20)); // FDIV FP6,FP0
    c.resp();
    c.resp();
    CHECK_EQ(c.chip().fpu.pending, 1);
    CHECK_EQ(boardState(c.b, x68k::StateIO::SAVE, buf, sizeof buf, 29), true);
    CHECK_EQ(boardState(d.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
    CHECK_EQ(d.save(), 0x1f18);
    CHECK_EQ(d.get() & 0x08000000, 0);
    for (int i = 0; i < 4; i++) d.get();
    CHECK_EQ(d.get() >> 16, gen(0, 6, 0, 0x20));
}

// 版 29 のステートから引き継げないもの (docs/expansion.md)。違いは書いたとおりで、手順は止まらず、次の命令から正しく動く
void testOldFpuBoardStateLimits() {
    printf("fpu board: what a state of version 29 loses\n");
    auto put16 = [](uint8_t* p, uint32_t v) {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    };
    auto put32 = [&put16](uint8_t* p, uint32_t v) {
        put16(p, v);
        put16(p + 2, v >> 16);
    };
    auto address = [](Cir& c, uint32_t v) {
        c.b.write16(0x18, (uint16_t)(v >> 16));
        c.b.write16(0x1a, (uint16_t)v);
    };
    // 続きの命令: 例外を許可したレジスタどうしの演算が番地を求め、FPIAR が正しく入る
    auto next = [&address](Cir& c) {
        CHECK_EQ(c.resp(), 0x0802);
        c.cmd(gen(4, 4, 0, 0)); // FMOVE.L <ea>,FPCR: DZ を許可
        c.resp();
        c.put(0x0400);
        CHECK_EQ(c.resp(), 0x0802);
        loadLong(c, 5, 30, 0, 0xd504);
        c.cmd(gen(0, 5, 5, 0x22)); // FADD FP5,FP5
        CHECK_EQ(c.resp(), 0x4900);
        address(c, 0x00fedcba);
        CHECK_EQ(c.resp(), 0x0802);
        CHECK_EQ(c.chip().fpu.fpiar, 0x00fedcba);
        CHECK_EQ(c.fp(5).signExp, 0x4004); // 60
        CHECK_EQ(c.fp(5).mant, 0xf000000000000000ull);
    };
    const uint32_t before = 0x00123456;

    // FADD FP1,FP2 の応答 $4900 を読む前。演算は済んでいて、応答は $0900、FPIAR は前のまま
    {
        uint8_t buf[378] = {};
        memcpy(buf, kFpuState4, sizeof kFpuState4);
        CHECK_EQ(buf[171] | buf[172] << 8, 0x0900);
        Cir plain, c;
        CHECK_EQ(boardState(plain.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
        put32(buf + 132, 0x0400); // FPCR
        put32(buf + 140, before); // FPIAR
        put32(buf + 194, before >> 16);
        put16(buf + 171, 0x4900);
        CHECK_EQ(boardState(c.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
        CHECK_EQ(c.resp(), 0x0900);
        CHECK_EQ(c.chip().fpu.fpiar, before);
        for (int i = 0; i < 8; i++) {
            CHECK_EQ(c.fp(i).signExp, plain.fp(i).signExp);
            CHECK_EQ(c.fp(i).mant, plain.fp(i).mant);
        }
        CHECK_EQ(c.chip().fpu.fpsr, plain.chip().fpu.fpsr);
        next(c);
    }
    // 番地 $00ABCDEF の上位の語だけを書いた所。下位の語を書くと、上位は前の値のまま
    {
        uint8_t buf[378] = {};
        memcpy(buf, kFpuState0, sizeof kFpuState0);
        put32(buf + 140, before);
        put32(buf + 194, 0x00ab);
        Cir c;
        CHECK_EQ(boardState(c.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
        CHECK_EQ(c.chip().fpu.fpiar, before);
        c.b.write16(0x1a, 0xcdef);
        CHECK_EQ(c.chip().fpu.fpiar, 0x0012cdef);
        next(c);
    }
    // FMOVE.L <ea>,FP0 の 4 バイトのうち 1 バイトか 3 バイトを受けた所
    for (int done : {1, 3}) {
        uint8_t buf[378] = {};
        memcpy(buf, kFpuState0, sizeof kFpuState0);
        put16(buf + 171, 0x8900);
        put16(buf + 173, 0);
        put16(buf + 175, 0);
        put16(buf + 177, gen(2, L, 0, 0));
        buf[179] = 1;
        put32(buf + 186, 4);
        put32(buf + 190, (uint32_t)done);
        const uint8_t operand[4] = {0x12, 0x34, 0x56, 0x78};
        memcpy(buf + 198, operand, (size_t)done);
        for (bool whole : {true, false}) {
            Cir c;
            CHECK_EQ(boardState(c.b, x68k::StateIO::LOAD, buf, sizeof buf, 29), true);
            CHECK_EQ(c.resp(), 0x8900);
            if (done == 1) {
                if (whole) c.b.write16(0x10, 0x1234);
                else c.b.write8(0x11, 0x34);
                c.b.write16(0x12, 0x5678);
            } else {
                if (whole) c.b.write16(0x12, 0x5678);
                else c.b.write8(0x13, 0x78);
            }
            CHECK_EQ(c.resp(), 0x0900);
            CHECK_EQ(c.resp(), 0x0802);
            CHECK_EQ(storeLong(c, 0), whole ? 0x12345678 : done == 1 ? 0x34345678 : 0x12347878);
            next(c);
        }
    }
}

// 版 29 の並びで、読めるファイルか (手順の値の範囲)。fpu_board.cpp とは別に書いたもの
bool readable29(const uint8_t* p) {
    int32_t length, done;
    memcpy(&length, p + 186, 4);
    memcpy(&done, p + 190, 4);
    if (p[144] > 1 || p[145] > 1 || p[146] > 1 || p[179] > 6 || p[180] > 2) return false;
    if (length < 0 || length > 180 || done < 0 || done > length) return false;
    if (p[179] >= 1 && p[179] <= 3 && length > 96) return false;
    return p[179] < 5 || length == 24 || length == 180;
}

// 乱数で壊したステート (版 29 と今の版)。CHECK と LOAD の判定が同じで、断ったものは何も変えず、読んだものは、どのレジスタを
// どう読み書きしても、今の版で書いて読み直せる
void testRandomFpuBoardState() {
    printf("fpu board: random states\n");
    uint64_t seed = 88172645463325252ull;
    auto rnd = [&seed] {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return (uint32_t)(seed >> 16);
    };
    auto access = [&rnd](x68k::FpuBoard& b) {
        const uint32_t r = rnd();
        const uint32_t off = r % 3 ? r >> 8 & 0x1f : 0x10 + (r >> 8 & 3); // オペランドレジスタを多めに
        if (r & 0x10000) {
            if (r & 0x20000) b.read16(off & 0x1e);
            else b.read8(off);
        } else {
            if (r & 0x20000) b.write16(off & 0x1e, (uint16_t)rnd());
            else b.write8(off, (uint8_t)rnd());
        }
    };
    constexpr size_t SIZE = 203;
    const uint32_t states = (uint32_t)(sizeof kOldFpuStates / sizeof kOldFpuStates[0]);
    const int before = failures;
    int accepted[2] = {}, rejected[2] = {};
    for (int round = 0; round < 40000 && failures == before; round++) {
        const bool old = round & 1;
        const uint32_t version = old ? 29 : x68k::STATE_VERSION;
        const size_t size = old ? 378 : SIZE;
        uint8_t buf[378] = {};
        if (old) {
            const OldFpuState& o = kOldFpuStates[rnd() % states];
            memcpy(buf, o.data, o.size);
            for (uint32_t i = rnd() % 5; i > 0; i--) buf[rnd() % 4 ? 144 + rnd() % 54 : 4 + rnd() % 374] = (uint8_t)(rnd() >> rnd() % 8);
            if (rnd() % 3 == 0) { // 段階、受けているもの、長さ、済んだ長さを、ありそうな値にする
                static const int32_t LENGTHS[] = {1, 2, 4, 8, 12, 24, 36, 96, 180};
                const int32_t length = LENGTHS[rnd() % 9], done = (int32_t)(rnd() % (uint32_t)(length + 1));
                buf[179] = (uint8_t)(rnd() % 7);
                buf[180] = (uint8_t)(rnd() % 3);
                memcpy(buf + 186, &length, 4);
                memcpy(buf + 190, &done, 4);
            }
        } else {
            x68k::FpuBoard b;
            for (uint32_t i = rnd() % 40; i > 0; i--) access(b);
            CHECK_EQ(boardState(b, x68k::StateIO::SAVE, buf, size, version), true);
            for (uint32_t i = 1 + rnd() % 3; i > 0; i--) buf[rnd() % 2 ? 112 + rnd() % 91 : 4 + rnd() % 199] = (uint8_t)(rnd() >> rnd() % 8);
        }
        Cir c;
        loadLong(c, 7, 1);
        uint8_t was[SIZE], now[SIZE];
        boardState(c.b, x68k::StateIO::SAVE, was, SIZE, x68k::STATE_VERSION);
        const bool ok = boardState(c.b, x68k::StateIO::CHECK, buf, size, version);
        if (old) CHECK_EQ(ok, readable29(buf));
        boardState(c.b, x68k::StateIO::SAVE, now, SIZE, x68k::STATE_VERSION);
        CHECK_EQ(memcmp(was, now, SIZE), 0);
        CHECK_EQ(boardState(c.b, x68k::StateIO::LOAD, buf, size, version), ok);
        (ok ? accepted : rejected)[old]++;
        if (ok) {
            for (int i = 0; i < 60; i++) access(c.b);
            x68k::FpuBoard d;
            CHECK_EQ(boardState(c.b, x68k::StateIO::SAVE, was, SIZE, x68k::STATE_VERSION), true);
            CHECK_EQ(boardState(d, x68k::StateIO::LOAD, was, SIZE, x68k::STATE_VERSION), true);
            CHECK_EQ(boardState(d, x68k::StateIO::SAVE, now, SIZE, x68k::STATE_VERSION), true);
            CHECK_EQ(memcmp(was, now, SIZE), 0);
        }
        if (failures != before) printf("  round %d\n", round);
    }
    if (failures != before) return;
    // どちらの並びも、読めるものと断るものが十分にある
    for (int i = 0; i < 2; i++) {
        CHECK_EQ(accepted[i] > 1000, true);
        CHECK_EQ(rejected[i] > 1000, true);
    }
}

// 今の版の並び。壊れた値は、何も変えずに断る
void testFpuBoardState() {
    printf("fpu board: state\n");
    Cir c;
    loadLong(c, 2, 1234);
    c.cmd(gen(2, X, 2, 0x22));
    c.resp();
    c.put(0x40000000);
    uint8_t buf[203];
    size_t n = 0;
    CHECK_EQ(boardState(c.b, x68k::StateIO::SIZE, nullptr, 0, x68k::STATE_VERSION, &n), true);
    CHECK_EQ(n, sizeof buf);
    CHECK_EQ(boardState(c.b, x68k::StateIO::SAVE, buf, sizeof buf, x68k::STATE_VERSION), true);
    CHECK_EQ(buf[4], 1);                  // Mc68881State::VERSION
    CHECK_EQ(buf[8], 1);                  // FpuState::VERSION
    CHECK_EQ(buf[12 + 2 * 10], 0x09);     // FP2 の符号と指数 ($4009)
    CHECK_EQ(buf[12 + 2 * 10 + 1], 0x40);
    CHECK_EQ(buf[117], 9);                // phase
    CHECK_EQ(buf[118], 1);                // longs
    CHECK_EQ(buf[122] | buf[123] << 8, gen(2, X, 2, 0x22));
    struct Bad {
        int at;
        uint8_t v;
    };
    for (const Bad& b : {Bad{4, 2}, Bad{8, 0}, Bad{92, 1}, Bad{96, 1}, Bad{99, 0x10}, Bad{114, 2}, Bad{115, 2}, Bad{116, 1}, Bad{117, 13},
                         Bad{117, 7}, Bad{118, 3}, Bad{119, 8}, Bad{120, 0x20}, Bad{121, 1}, Bad{201, 1}}) {
        uint8_t bad[sizeof buf];
        memcpy(bad, buf, sizeof buf);
        bad[b.at] = b.v;
        const m68k::Mc68881State was = c.chip();
        if (boardState(c.b, x68k::StateIO::CHECK, bad, sizeof bad, x68k::STATE_VERSION)) {
            printf("  byte %d = %d was accepted\n", b.at, b.v);
            failures++;
        }
        CHECK_EQ(c.chip().phase, was.phase);
        CHECK_EQ(c.chip().fpu.fp[2].mant, was.fpu.fp[2].mant);
    }
    // 途中までしかないファイル
    CHECK_EQ(boardState(c.b, x68k::StateIO::CHECK, buf, sizeof buf - 1, x68k::STATE_VERSION), false);
    // 時刻を戻すだけの呼び出しでは変わらない
    CHECK_EQ(boardState(c.b, x68k::StateIO::SHIFT, nullptr, 0, x68k::STATE_VERSION), true);
    c.put(0x80000000);
    c.put(0);
    CHECK_EQ(c.resp(), 0x0900);
    CHECK_EQ(storeLong(c, 2), 1236);
    // MC68881 が受け付けない状態を入れようとしても変わらない
    m68k::Mc68881State bad = c.chip();
    bad.phase = 99;
    CHECK_EQ(c.b.setChipState(bad), false);
    CHECK_EQ(storeLong(c, 2), 1236);
}

#endif

// ---------------------------------------------------------------- 68000 から $E9E000 を読み書きする

struct Rom {
    uint8_t b[x68k::Machine::IPL_SIZE];
    uint32_t pos = 0x100;
    Rom() {
        memset(b, 0xff, sizeof b);
        put32(0x10000, 0x00002000);
        put32(0x10004, 0x00fe0100);
        put16(0x0f00, 0x7e01); // バスエラー: moveq #1,d7
        put16(0x0f02, 0x60fe);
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
};

m68k::Registers runRom(x68k::Machine& m, Rom& rom, int64_t cycles = 20000) {
    rom.code({0x7c01, 0x60fe}); // moveq #1,d6; bra.s *
    m.setIplRom(rom.b, sizeof rom.b);
    m.powerOn();
    m.run(cycles);
    m68k::Registers r;
    m.getRegisters(r);
    return r;
}

#ifndef PIX68K_NO_FPU_BOARD
void testFpuFrom68000() {
    printf("fpu board: driven by 68000 code at $E9E000\n");
    // FMOVE.L #5,FP0; FMUL.L #6,FP0; FMOVE.L FP0,D4
    Rom rom;
    rom.code({
        0x33fc, 0x4000, 0x00e9, 0xe00a, // move.w #$4000,$e9e00a
        0x3039, 0x00e9, 0xe000,         // move.w $e9e000,d0     ($9504)
        0x3239, 0x00e9, 0xe000,         // move.w $e9e000,d1     ($8900)
        0x23fc, 0x0000, 0x0005, 0x00e9, 0xe010, // move.l #5,$e9e010
        0x3439, 0x00e9, 0xe000,         // move.w $e9e000,d2     ($0900)
        0x4a79, 0x00e9, 0xe000,         // tst.w $e9e000         ($0802)
        0x33fc, 0x40a3, 0x00e9, 0xe00a, // move.w #$40a3,$e9e00a (FMUL.L #imm,FP1 ... FP1 は NaN)
        0x4a79, 0x00e9, 0xe000,
        0x23fc, 0x0000, 0x0006, 0x00e9, 0xe010,
        0x4a79, 0x00e9, 0xe000,
        0x33fc, 0x0023, 0x00e9, 0xe00a, // move.w #$0023,$e9e00a (FMUL.X FP0,FP0)
        0x4a79, 0x00e9, 0xe000,
        0x4a79, 0x00e9, 0xe000,
        0x33fc, 0x6000, 0x00e9, 0xe00a, // move.w #$6000,$e9e00a (FMOVE.L FP0,<ea>)
        0x4a79, 0x00e9, 0xe000,         // $8900
        0x3639, 0x00e9, 0xe000,         // move.w $e9e000,d3     ($B104)
        0x2839, 0x00e9, 0xe010,         // move.l $e9e010,d4
        0x3a39, 0x00e9, 0xe000,         // move.w $e9e000,d5     ($0802)
    });
    x68k::Machine m;
    CHECK_EQ(m.setFpuBoard(true), true);
    m68k::Registers r = runRom(m, rom);
    CHECK_EQ(r.d[6], 1);
    CHECK_EQ(r.d[7], 0);
    CHECK_EQ(r.d[0] & 0xffff, 0x9504);
    CHECK_EQ(r.d[1] & 0xffff, 0x8900);
    CHECK_EQ(r.d[2] & 0xffff, 0x0900);
    CHECK_EQ(r.d[3] & 0xffff, 0xb104);
    CHECK_EQ(r.d[4], 25);
    CHECK_EQ(r.d[5] & 0xffff, 0x0802);

    // 奇数番地への語とロングワードの読み書きは、68000 のアドレスエラー。CIR には届かず、手順は進まない
    const std::initializer_list<uint16_t> odd[] = {
        {0x3039, 0x00e9, 0xe001},                 // move.w $e9e001,d0
        {0x33fc, 0x4000, 0x00e9, 0xe00b},         // move.w #$4000,$e9e00b
        {0x33fc, 0x0000, 0x00e9, 0xe003},         // move.w #0,$e9e003
        {0x2039, 0x00e9, 0xe011},                 // move.l $e9e011,d0
        {0x23fc, 0x0000, 0x0005, 0x00e9, 0xe011}, // move.l #5,$e9e011
    };
    for (const std::initializer_list<uint16_t>& access : odd) {
        Rom bad;
        bad.put16(0x0f04, 0x7e02); // アドレスエラー: moveq #2,d7
        bad.put16(0x0f06, 0x60fe);
        bad.code({0x21fc, 0x00fe, 0x0f04, 0x000c}); // move.l #$fe0f04,$c.w
        bad.code({0x33fc, 0x4000, 0x00e9, 0xe00a, 0x3239, 0x00e9, 0xe000}); // FMOVE.L <ea>,FP0。move.w $e9e000,d1
        bad.code(access);
        x68k::Machine machine;
        CHECK_EQ(machine.setFpuBoard(true), true);
        r = runRom(machine, bad);
        CHECK_EQ(r.d[7], 2);
        CHECK_EQ(r.d[1] & 0xffff, 0x9504);
        x68k::FpuBoard& b = *machine.fpuBoard();
        CHECK_EQ(b.read16(0x00), 0x8900); // オペランドを待ったまま
        b.write16(0x10, 0);
        b.write16(0x12, 7);
        CHECK_EQ(b.read16(0x00), 0x0900);
        CHECK_EQ(chipOf(b).fpu.fp[0].signExp, 0x4001);
        CHECK_EQ(chipOf(b).fpu.fp[0].mant, 0xe000000000000000ull);
    }

    // ボードがなければバスエラー
    Rom rom2;
    rom2.code({0x3039, 0x00e9, 0xe000});
    x68k::Machine m2;
    r = runRom(m2, rom2);
    CHECK_EQ(r.d[7], 1);
    // $E9E020 から先は、ボードがあってもバスエラー
    Rom rom3;
    rom3.code({0x1039, 0x00e9, 0xe020});
    x68k::Machine m3;
    m3.setFpuBoard(true);
    r = runRom(m3, rom3);
    CHECK_EQ(r.d[7], 1);
}

// 2 枚目のボード ($E9E080-$E9E09F)。1 枚目と別の MC68881 として動き、CIR の外はバスエラー
void testFpuSecondBoard() {
    printf("fpu board: second board at $E9E080\n");
    // 1 枚目と 2 枚目に別の値を入れ (FMOVE.L #imm,FP0)、続けて FMOVE.L FP0,<ea> で読み出す
    auto load = [](Rom& rom, uint16_t base, uint16_t v) {
        rom.code({
            0x33fc, 0x4000, 0x00e9, (uint16_t)(base + 0x0a), // move.w #$4000,cmd (FMOVE.L <ea>,FP0)
            0x4a79, 0x00e9, base,                            // tst.w resp ($9504)
            0x4a79, 0x00e9, base,                            // tst.w resp ($8900)
            0x23fc, 0x0000, v, 0x00e9, (uint16_t)(base + 0x10), // move.l #v,operand
            0x4a79, 0x00e9, base,                            // tst.w resp ($0900)
            0x4a79, 0x00e9, base,                            // tst.w resp ($0802)
        });
    };
    auto store = [](Rom& rom, uint16_t base, uint16_t dreg) {
        rom.code({
            0x33fc, 0x6000, 0x00e9, (uint16_t)(base + 0x0a), // move.w #$6000,cmd (FMOVE.L FP0,<ea>)
            0x4a79, 0x00e9, base,                            // tst.w resp ($8900)
            0x4a79, 0x00e9, base,                            // tst.w resp ($B104)
            (uint16_t)(0x2039 | dreg << 9), 0x00e9, (uint16_t)(base + 0x10), // move.l operand,Dn
            0x4a79, 0x00e9, base,                            // tst.w resp ($0802)
        });
    };
    int ran = 0;
    for (int model : {68000, 68030, 68060}) {
        x68k::Config config;
        if (!config.setCpu(model)) continue; // 68030 / 68060 のコアが入っていないビルド
        ran++;
        Rom rom;
        load(rom, 0xe000, 5);
        load(rom, 0xe080, 7);
        store(rom, 0xe080, 4); // d4 = 7 (2 枚目)
        store(rom, 0xe000, 3); // d3 = 5 (1 枚目)
        rom.code({0x1a39, 0x00e9, 0xe080}); // move.b $e9e080,d5 (応答の上位バイト。待機中なので、進んでも同じ値)
        rom.code({0x1239, 0x00e9, 0xe081}); // move.b $e9e081,d1 (応答の下位バイト)
        x68k::Machine m(config);
        CHECK_EQ(m.setFpuBoards(2), true);
        CHECK_EQ(m.fpuBoardCount(), 2);
        m68k::Registers r = runRom(m, rom, model == 68000 ? 20000 : 40000);
        CHECK_EQ(r.d[6], 1);
        CHECK_EQ(r.d[7], 0);
        CHECK_EQ(r.d[3], 5);
        CHECK_EQ(r.d[4], 7);
        CHECK_EQ(r.d[5] & 0xff, 0x08);
        CHECK_EQ(r.d[1] & 0xff, 0x02);
        // 2 つのボードの中身は別
        CHECK_EQ(m.fpuBoard(0) != m.fpuBoard(1), true);
        CHECK_EQ(chipOf(*m.fpuBoard(0)).fpu.fp[0].mant, 0xa000000000000000ull); // 5.0
        CHECK_EQ(chipOf(*m.fpuBoard(1)).fpu.fp[0].mant, 0xe000000000000000ull); // 7.0
        CHECK_EQ(nextResponse(*m.fpuBoard(0)), 0x0802);
        CHECK_EQ(nextResponse(*m.fpuBoard(1)), 0x0802);
        // 片方の制御レジスタに書いても (手順をやめる)、もう片方の手順は続く
        m.fpuBoard(1)->write16(0x0a, 0x4000);
        CHECK_EQ(nextResponse(*m.fpuBoard(1)), 0x9504);
        m.fpuBoard(0)->write16(0x02, 0);
        CHECK_EQ(nextResponse(*m.fpuBoard(1)), 0x9504);
    }
    CHECK_EQ(ran, x68k::Config::has020() ? 3 : 1);

    // バイトの書き込みも 2 枚目に届く: 両方に FMOVE.L <ea>,FP0 を書いてオペランドを待たせ、2 枚目の制御 ($E9E083) に
    // move.b で書くと、2 枚目だけが待機に戻る
    {
        Rom rom;
        rom.code({
            0x33fc, 0x4000, 0x00e9, 0xe00a, // move.w #$4000,$e9e00a
            0x33fc, 0x4000, 0x00e9, 0xe08a, // move.w #$4000,$e9e08a
            0x13fc, 0x0000, 0x00e9, 0xe083, // move.b #0,$e9e083 (2 枚目の制御)
        });
        x68k::Machine m;
        CHECK_EQ(m.setFpuBoards(2), true);
        m68k::Registers r = runRom(m, rom);
        CHECK_EQ(r.d[7], 0);
        CHECK_EQ(nextResponse(*m.fpuBoard(0)), 0x9504);
        CHECK_EQ(nextResponse(*m.fpuBoard(1)), 0x0802);
    }

    // CIR の外とつないでいないボードはバスエラー (d7 = 1)
    struct Case {
        int boards;
        uint16_t op, lo; // move.b / move.w のどちらか ($E9xxxx から読む)
        int busError;
    };
    const Case cases[] = {
        {2, 0x1039, 0xe020, 1}, // move.b $e9e020,d0: 1 枚目の CIR の次
        {2, 0x3039, 0xe07e, 1}, // move.w $e9e07e,d0: 2 枚目の CIR の手前
        {2, 0x1039, 0xe0a0, 1}, // move.b $e9e0a0,d0: 2 枚目の CIR の次
        {2, 0x3039, 0xe0a0, 1}, // move.w $e9e0a0,d0
        {2, 0x3039, 0xe100, 1}, // move.w $e9e100,d0: $80 ごとに繰り返して見えはしない
        {2, 0x3039, 0xe09e, 0}, // move.w $e9e09e,d0: 2 枚目の CIR の最後の語
        {1, 0x3039, 0xe080, 1}, // 1 枚なら $E9E080 はバスエラー (今までと同じ)
        {1, 0x1039, 0xe081, 1},
        {1, 0x3039, 0xe000, 0},
    };
    for (const Case& c : cases) {
        Rom rom;
        rom.code({c.op, 0x00e9, c.lo});
        x68k::Machine m;
        CHECK_EQ(m.setFpuBoards(c.boards), true);
        m68k::Registers r = runRom(m, rom);
        if ((int)r.d[7] != c.busError) printf("  at $E9%04X with %d board(s)\n", c.lo, c.boards);
        CHECK_EQ((int)r.d[7], c.busError);
    }

    // 枚数の切り替え
    x68k::Machine m;
    CHECK_EQ(m.fpuBoardCount(), 0);
    CHECK_EQ(m.setFpuBoards(3), false);
    CHECK_EQ(m.setFpuBoards(-1), false);
    CHECK_EQ(m.fpuBoardCount(), 0);
    CHECK_EQ(m.setFpuBoards(2), true);
    x68k::FpuBoard* first = m.fpuBoard();
    CHECK_EQ(m.setFpuBoards(1), true); // 2 枚目だけを外す。1 枚目はそのまま
    CHECK_EQ(m.fpuBoardCount(), 1);
    CHECK_EQ(m.fpuBoard() == first, true);
    CHECK_EQ(m.fpuBoard(1) == nullptr, true);
    CHECK_EQ(m.setFpuBoard(false), true);
    CHECK_EQ(m.fpuBoardCount(), 0);
    CHECK_EQ(m.fpuBoard(2) == nullptr, true);
}
#endif

// ---------------------------------------------------------------- まーきゅりーゆにっと

void testMercuryRegisters() {
    printf("mercury: registers and sample rate\n");
    x68k::Mercury u;
    CHECK_EQ(u.rate(), 22050); // コマンド 0: 44.1kHz の半分
    u.writeCommand(0x80 | 0x30 | 0x0e);
    CHECK_EQ(u.rate(), 48000);
    CHECK_EQ(u.read(0x91), 0xbe);
    CHECK_EQ(u.read(0xa1), 0xbf);
    u.writeCommand(0x90);
    CHECK_EQ(u.rate(), 32000);
    u.writeCommand(0x20);
    CHECK_EQ(u.rate(), 22050);
    CHECK_EQ(u.read(0x80), 0xff);
    // ステレオでバッファがいっぱいのときに書いた語は捨て、L / R の順も進めない
    {
        x68k::Mercury s;
        s.writeCommand(0x80 | 0x30 | 0x0e); // 48kHz、L と R、ステレオ
        for (int i = 0; i < x68k::Mercury::FIFO; i++) s.writeData((uint16_t)(i & 1 ? 0x2000 : 0x1000)); // L、R、...
        CHECK_EQ(s.drq(), false);
        s.writeData(0x7777); // 捨てる
        s.advance(4000000 / 48000 + 1);      // 1 サンプル取り出す
        CHECK_EQ(s.sampleLeft(), 0x1000);
        CHECK_EQ(s.sampleRight(), 0x2000);
        s.writeData(0x1100); // 空いた 2 語に L、R
        s.writeData(0x2200);
        for (int i = 0; i < x68k::Mercury::FIFO / 2; i++) s.advance(4000000 / 48000 + 1);
        CHECK_EQ(s.sampleLeft(), 0x1100);
        CHECK_EQ(s.sampleRight(), 0x2200);
    }
    // $ECC090: EXREQ (bit2) は空きがあれば 0。あふれるまで書くと 1
    u.writeCommand(0x80 | 0x30 | 0x0e); // 48kHz ステレオ
    u.writeMode(0x02);
    CHECK_EQ(u.read(0x90), 0xf8 | 0x02); // PCS = 1 (1 サンプルの前半)、要求あり
    CHECK_EQ(u.read(0x90, 4000000 / 48000 / 2 + 1) & 0x08, 0); // 後半は 0 (EXPCL と同じ)
    CHECK_EQ(u.read(0x90, 4000000 / 48000 / 2 + 1) & 0x08, u.expcl(4000000 / 48000 / 2 + 1) ? 0x08 : 0);
    u.writeData(0x1000);
    for (int i = 1; i < x68k::Mercury::FIFO; i++) u.writeData((uint16_t)(0x1000 + i));
    CHECK_EQ(u.drq(), false);
    CHECK_EQ(u.read(0x90) & 0x04, 0x04);
    // 1 サンプル (L と R) を取り出す間隔: 4MHz / 48kHz = 83.3 クロック
    u.advance(64);
    CHECK_EQ(u.drq(), false);
    CHECK_EQ(u.sampleLeft(), 0);
    u.advance(64);
    CHECK_EQ(u.drq(), true);
    CHECK_EQ(u.sampleLeft(), 0x1000);
    CHECK_EQ(u.sampleRight(), 0x1001);
    // L だけ出す
    u.writeCommand(0x80 | 0x30 | 0x06);
    CHECK_EQ(u.sampleLeft(), 0x1000);
    CHECK_EQ(u.sampleRight(), 0);
    // モノラル: 1 語を L と R に
    u.reset();
    u.writeCommand(0x80 | 0x30 | 0x0c);
    u.writeData(0x8000);
    u.advance(128);
    CHECK_EQ(u.sampleLeft(), -32768);
    CHECK_EQ(u.sampleRight(), -32768);
    // データがなくなったら前の値のまま
    u.advance(4000);
    CHECK_EQ(u.sampleLeft(), -32768);
}

// DMAC のチャネル 2 でメモリから $ECC080 に送る。転送の速さがサンプリング周波数の 2 倍 (ステレオ) になる
void testMercuryDma() {
    printf("mercury: DMAC channel 2\n");
    // ボードがなければ $ECC080 はバスエラー
    {
        x68k::Machine m0;
        Rom rom0;
        rom0.code({0x4a39, 0x00ec, 0xc091});
        m68k::Registers r0 = runRom(m0, rom0);
        CHECK_EQ(r0.d[7], 1);
    }
    x68k::Machine m;
    CHECK_EQ(m.setMercury(true), true);
    Rom rom;
    rom.code({
        0x13fc, 0x00be, 0x00ec, 0xc091, // move.b #$be,$ecc091 (48kHz、等倍、L と R、ステレオ)
        0x1039, 0x00ec, 0xc0a1,         // move.b $ecc0a1,d0
        0x1239, 0x00ec, 0xc0d1,         // move.b $ecc0d1,d1 (何もない: $FF)
    });
    m68k::Registers r = runRom(m, rom);
    CHECK_EQ(r.d[7], 0);
    CHECK_EQ(r.d[6], 1);
    CHECK_EQ(r.d[0] & 0xff, 0xbf);
    CHECK_EQ(r.d[1] & 0xff, 0xff);
    // チャネル 2: メモリ ($10000 から) → デバイス ($ECC080)、ワード、16 ビットポート、外部要求
    const int fc = m68k::FC_SUPER_DATA;
    const uint32_t ch = 0xe84080;
    const uint32_t words = 4000;
    for (uint32_t i = 0; i < words; i++) m.write16(0x10000 + 2 * i, (uint16_t)(i * 7), fc);
    m.write8(ch + 0x00, 0xff, fc); // CSR を消す
    m.write8(ch + 0x04, 0x08, fc); // DCR: 16 ビットポート
    m.write8(ch + 0x05, 0x12, fc); // OCR: メモリ → デバイス、ワード、外部要求
    m.write8(ch + 0x06, 0x04, fc); // SCR: MAR を増やす
    m.write8(ch + 0x29, 0x05, fc); // MFC
    m.write8(ch + 0x31, 0x05, fc); // DFC
    m.write16(ch + 0x0a, (uint16_t)words, fc);
    m.write16(ch + 0x0c, 0x0001, fc);
    m.write16(ch + 0x0e, 0x0000, fc);
    m.write16(ch + 0x14, 0x00ec, fc);
    m.write16(ch + 0x16, 0xc080, fc);
    m.write8(ch + 0x07, 0x80, fc); // CCR: 始める
    // 10ms 動かすと、48kHz のステレオで 960 語を取り出す (それにバッファの分を足した数を送る)
    m.run(160000);
    const uint32_t left = m.read16(ch + 0x0a, fc);
    const uint32_t sent = words - left;
    if (sent < 960 || sent > 960 + x68k::Mercury::FIFO + 4) {
        printf("  sent %u words in 10ms, want about 960\n", sent);
        failures++;
    }
}

// DMAC のチャネル 2 の CSR の PCS (bit0) に、まーきゅりーゆにっとの L / R のクロック (EXPCL) が見える。
// PCM8PP は PCS が 1 から 0 に変わるのを待ってからコマンドを書く (変わらないと止まる)
void testMercuryPcl() {
    printf("mercury: EXPCL on DMAC channel 2 PCS (rates, CPUs, state)\n");
    const int fc = m68k::FC_SUPER_DATA;
    // CSR を 40 サイクルごとに読み、変わった回数と 1 から 0 への変わり目の数を数える。読んだ値は bits に残す
    auto countEdges = [&](x68k::Machine& m, uint64_t cycles, int& falls, std::vector<uint8_t>* bits = nullptr) {
        int changes = 0;
        falls = 0;
        int last = m.read8(0xe84080, fc) & 1;
        const uint64_t t0 = m.cycles();
        while (m.cycles() - t0 < cycles) {
            m.run(40);
            const int v = m.read8(0xe84080, fc) & 1;
            if (bits) bits->push_back((uint8_t)v);
            if (v != last) changes++;
            if (last && !v) falls++;
            last = v;
        }
        return changes;
    };
    struct Cpu {
        int model;
        uint32_t hz;
    };
    const Cpu cpus[] = {{68000, 16000000}, {68030, 25000000}, {68060, 50000000}};
    for (const Cpu& cpu : cpus) {
        x68k::Config config;
        if (!config.setCpu(cpu.model)) continue; // 68030 のコアが入っていないビルド
        const uint64_t tenMs = cpu.hz / 100;
        {
            x68k::Machine m0(config);
            Rom rom0;
            runRom(m0, rom0);
            int falls = 0;
            CHECK_EQ(countEdges(m0, tenMs, falls), 0); // ボードがなければ変わらない
        }
        // コマンドの bit7 は等倍 (0 なら半分)、bit5-4 は周波数 (00 と 10 は 44.1kHz、01 は 32kHz、11 は 48kHz)
        const struct {
            uint16_t cmd;
            uint32_t hz;
        } rates[] = {{0xbe, 48000}, {0x8e, 44100}, {0x9e, 32000}, {0x3e, 24000}, {0x1e, 16000}};
        for (const auto& r : rates) {
            x68k::Machine m(config);
            CHECK_EQ(m.setMercury(true), true);
            Rom rom;
            rom.code({0x13fc, r.cmd, 0x00ec, 0xc091}); // move.b #cmd,$ecc091
            runRom(m, rom);
            int falls = 0;
            const uint64_t t0 = m.cycles();
            const int changes = countEdges(m, tenMs, falls);
            const double ms = (double)(m.cycles() - t0) * 1000.0 / cpu.hz;
            const int want = (int)(ms * r.hz / 1000.0 + 0.5);
            if (falls < want - 3 || falls > want + 3 || changes < 2 * falls - 2 || changes > 2 * falls + 2) {
                printf("  %d: cmd $%02x: %d changes, %d falling edges in %.2fms, want %d falling edges\n", cpu.model,
                       r.cmd, changes, falls, ms, want);
                failures++;
            }
        }
        // CPU のループで CSR の PCS ($E84080 の bit0) と $ECC090 の bit3 を読み、1 から 0 への変わり目を D1 に数える
        // (I/O を読むときに音の時刻をそろえないと、OPM の 1 サンプルごとにしか変わらず、数が合わない)
        for (const bool ecc : {false, true}) {
            x68k::Machine m(config);
            CHECK_EQ(m.setMercury(true), true);
            Rom rom;
            rom.code({0x13fc, 0x00be, 0x00ec, 0xc091, 0x7200, 0x7400}); // 48kHz、moveq #0,d1、moveq #0,d2
            const uint16_t sh = ecc ? 2 : 0;
            rom.code({0x1039, 0x00e8, 0x4080});                          // loop: move.b $e84080,d0
            if (ecc) {
                rom.b[rom.pos - 3] = 0xec;                               //   ($ecc090)
                rom.b[rom.pos - 2] = 0xc0;
                rom.b[rom.pos - 1] = 0x90;
                rom.code({0xe608});                                      //   lsr.b #3,d0
            }
            rom.code({0x0240, 0x0001,                                    // andi.w #1,d0
                      0xb440,                                            // cmp.w d0,d2
                      (uint16_t)(0x6700 | (uint8_t)(-(14 + sh))),        // beq.s loop
                      0x4a40,                                            // tst.w d0
                      0x6602,                                            // bne.s +2
                      0x5281,                                            // addq.l #1,d1
                      0x3400,                                            // move.w d0,d2
                      (uint16_t)(0x6000 | (uint8_t)(-(24 + sh)))});      // bra.s loop
            const m68k::Registers r0 = runRom(m, rom);
            const uint64_t t0 = m.cycles();
            m.run((int64_t)tenMs);
            m68k::Registers r1;
            m.getRegisters(r1);
            const int falls = (int)(r1.d[1] - r0.d[1]);
            const double ms = (double)(m.cycles() - t0) * 1000.0 / cpu.hz;
            const int want = (int)(ms * 48 + 0.5);
            if (falls < want - 3 || falls > want + 3) {
                printf("  %d: CPU loop on %s: %d falling edges in %.2fms, want %d\n", cpu.model,
                       ecc ? "$ECC090" : "$E84080", falls, ms, want);
                failures++;
            }
        }
        // 保存して読み込んだものは、保存せずに続けたものと同じ時刻に PCS が変わる (位相が続く)
        {
            x68k::Machine m(config);
            CHECK_EQ(m.setMercury(true), true);
            Rom rom;
            rom.code({0x13fc, 0x008e, 0x00ec, 0xc091}); // 44.1kHz (4MHz の倍数にならない周期)
            runRom(m, rom);
            m.run(12345);
            std::vector<uint8_t> buf(x68k::stateSize(m));
            size_t written = 0;
            CHECK_EQ(x68k::saveState(m, buf.data(), buf.size(), written), true);
            x68k::Machine m2(config);
            CHECK_EQ(m2.setMercury(true), true);
            m2.setIplRom(rom.b, sizeof rom.b);
            m2.powerOn();
            const char* err = nullptr;
            const bool loaded = x68k::loadState(m2, buf.data(), written, err);
            if (!loaded) printf("  %d: load failed: %s\n", cpu.model, err ? err : "?");
            CHECK_EQ(loaded, true);
            CHECK_EQ(m2.cycles(), m.cycles());
            std::vector<uint8_t> a, b;
            int fa = 0, fb = 0;
            countEdges(m, tenMs / 5, fa, &a);
            countEdges(m2, tenMs / 5, fb, &b);
            CHECK_EQ(fa > 0, true);
            if (a != b) {
                size_t i = 0;
                while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
                printf("  %d: PCS differs after load from read %zu (%zu / %zu reads)\n", cpu.model, i, a.size(), b.size());
                failures++;
            }
        }
    }
}

// 音の合成を別のコアで行うとき (SoundReplayer が記録を当てる側) の音が、1 つのコアのときと同じになる
void testMercuryJournal() {
    printf("mercury: journal replay gives the same samples\n");
    static uint32_t buf[1 << 18];
    x68k::VideoJournal journal;
    journal.init(buf, 18);
    x68k::Sound single, emu, synth;
    x68k::Mercury singleUnit, emuUnit;
    single.setOutputRate(48000);
    synth.setOutputRate(48000);
    x68k::SoundReplayer replayer(journal, synth);
    emu.setJournal(&journal);
    emu.mercuryAttached(true); // Machine::setMercury() と同じ
    // 同じ書き込みと進め方をする。データは空きがあるだけ書く (DMAC のチャネル 2 の代わり)
    uint16_t v = 0;
    for (int step = 0; step < 3000; step++) {
        if (step == 0 || step == 1500) {
            const uint8_t cmd = step == 0 ? 0xbe : 0x2c; // 48kHz ステレオ、22.05kHz モノラル
            single.mercuryWrite(singleUnit, 0x91, cmd);
            emu.mercuryWrite(emuUnit, 0x91, cmd);
        }
        while (emuUnit.drq()) {
            CHECK_EQ(singleUnit.drq(), true);
            v = (uint16_t)(v * 31 + 1234);
            single.mercuryWrite(singleUnit, 0x80, (uint8_t)(v >> 8));
            single.mercuryWrite(singleUnit, 0x81, (uint8_t)v);
            emu.mercuryWrite(emuUnit, 0x80, (uint8_t)(v >> 8));
            emu.mercuryWrite(emuUnit, 0x81, (uint8_t)v);
        }
        single.advance(37, &singleUnit);
        emu.advance(37, &emuUnit);
    }
    emu.flushJournal();
    journal.publish();
    while (replayer.step(1 << 20) != 0) {
    }
    CHECK_EQ(replayer.mercury() != nullptr, true);
    // まーきゅりーゆにっとに書き続けていても、1ms (4000 クロック) ごとに読み手に見せる
    {
        static uint32_t buf3[1 << 12];
        x68k::VideoJournal j3;
        j3.init(buf3, 12);
        x68k::Sound s;
        x68k::Mercury unit;
        s.setJournal(&j3);
        s.mercuryAttached(true);
        s.mercuryWrite(unit, 0x91, 0xbe);
        const uint32_t* p3;
        CHECK_EQ(j3.available(p3), 0u);
        for (int i = 0; i < 120; i++) { // 120 x 37 = 4440 クロック
            s.mercuryWrite(unit, 0x80, 0x12);
            s.mercuryWrite(unit, 0x81, 0x34);
            s.advance(37, &unit);
        }
        if (j3.available(p3) == 0) {
            printf("  journal was not published while writing to the Mercury Unit\n");
            failures++;
        }
    }
    // SoundLink でつなぐ前にボードをつないだ Machine でも、読み手にまーきゅりーゆにっとを置く
    {
        static uint32_t buf2[1 << 10];
        x68k::VideoJournal j2;
        j2.init(buf2, 10);
        x68k::Machine m;
        m.setMercury(true);
        x68k::SoundLink link;
        link.attach(m, j2);
        j2.publish();
        x68k::Sound synth2;
        x68k::SoundReplayer r2(j2, synth2);
        r2.step();
        CHECK_EQ(r2.mercury() != nullptr, true);
    }
    static int16_t a[2 * 4096], b[2 * 4096];
    int na = single.ring().drain(a, 4096), nb = synth.ring().drain(b, 4096);
    CHECK_EQ(na, nb);
    if (na < 1000) {
        printf("  only %d frames\n", na);
        failures++;
    }
    int nonzero = 0, diff = 0;
    for (int i = 0; i < 2 * na; i++) {
        if (a[i] != b[i]) diff++;
        if (a[i] != 0) nonzero++;
    }
    CHECK_EQ(diff, 0);
    if (nonzero < na) {
        printf("  the output is almost silent\n");
        failures++;
    }
}

// YMF288 (x68k/opn3.h) を 68000 の命令から読み書きする: マスターとスレーブ、動作モード、識別コード、ベクタ、BUSY
void testMercuryOpnBus() {
    printf("mercury: YMF288 registers from 68000 code\n");
    x68k::Machine m;
    CHECK_EQ(m.setMercury(true), true);
    Rom rom;
    rom.code({
        0x13fc, 0x0020, 0x00ec, 0xc0c1, // move.b #$20,$ecc0c1 (マスター: $20)
        0x13fc, 0x0002, 0x00ec, 0xc0c3, // move.b #$02,$ecc0c3 (NEW = 1: YMF288 モード)
        0x13fc, 0x00ff, 0x00ec, 0xc0c1, // move.b #$ff,$ecc0c1
        0x1039, 0x00ec, 0xc0c3,         // move.b $ecc0c3,d0   (識別コード $02)
        0x1239, 0x00ec, 0xc0b1,         // move.b $ecc0b1,d1   (ベクタ: リセットで $FF)
        0x13fc, 0x00f8, 0x00ec, 0xc0b1, // move.b #$f8,$ecc0b1
        0x1439, 0x00ec, 0xc0b1,         // move.b $ecc0b1,d2   ($F8)
        0x13fc, 0x00ff, 0x00ec, 0xc0c9, // move.b #$ff,$ecc0c9 (スレーブ)
        0x1639, 0x00ec, 0xc0cb,         // move.b $ecc0cb,d3   (互換モードのまま: $01)
        0x1839, 0x00ec, 0xc0cf,         // move.b $ecc0cf,d4   (A1 = A0 = 1 の読み出し: $FF)
        // スレーブの $30 に書いた直後のステータスは BUSY (互換モードではデータのあと 192 クロック = 24 マイクロ秒)
        0x13fc, 0x0030, 0x00ec, 0xc0c9, // move.b #$30,$ecc0c9
        0x13fc, 0x0071, 0x00ec, 0xc0cb, // move.b #$71,$ecc0cb
        0x1a39, 0x00ec, 0xc0c9,         // move.b $ecc0c9,d5   ($80)
        0x303c, 0x0064,                 // move.w #100,d0 ... 待つ
        0x51c8, 0xfffe,                 // dbra d0,*
        0x1039, 0x00ec, 0xc0c3,         // move.b $ecc0c3,d0   (マスターの識別コードをもう一度)
        0xe148,                         // lsl.w #8,d0
        0x1039, 0x00ec, 0xc0cd,         // move.b $ecc0cd,d0   (スレーブのステータス 1: BUSY は消えている)
        0x1e39, 0x00ec, 0xc0c0,         // move.b $ecc0c0,d7   (偶数番地: $FF)
        0x5207,                         // addq.b #1,d7        (0 になる)
    });
    m68k::Registers r = runRom(m, rom, 60000);
    CHECK_EQ(r.d[6], 1);
    CHECK_EQ(r.d[7] & 0xff, 0);
    CHECK_EQ(r.d[0] & 0xffff, 0x0200);
    CHECK_EQ(r.d[1] & 0xff, 0xff);
    CHECK_EQ(r.d[2] & 0xff, 0xf8);
    CHECK_EQ(r.d[3] & 0xff, 0x01);
    CHECK_EQ(r.d[4] & 0xff, 0xff);
    CHECK_EQ(r.d[5] & 0xff, 0x80);
    CHECK_EQ(m.mercury()->opn(0).newMode(), true);
    CHECK_EQ(m.mercury()->opn(1).newMode(), false);
    CHECK_EQ(m.mercury()->opn(1).reg(0, 0x30), 0x71);
    CHECK_EQ(m.mercury()->opn(0).reg(0, 0x30), 0x00);
    CHECK_EQ(m.mercury()->vector(), 0xf8);
    // X68000 のリセット (RESET 命令) で、ベクタは $FF に戻る
    m.resetDevices();
    CHECK_EQ(m.mercury()->vector(), 0xff);
    CHECK_EQ(m.mercury()->opn(0).newMode(), false);
}

// YMF288 のタイマーの割り込み: レベル 4、ベクタは $ECC0B1 の値。/IRQ が出た変わり目で 1 回だけ要求する
void testMercuryOpnIrq() {
    printf("mercury: YMF288 timer interrupt\n");
    // clear: 割り込みの処理でフラグを消すか。sr: 待っている間の SR
    const auto run = [](bool clear, uint16_t sr, bool slave, x68k::Machine& m) {
        CHECK_EQ(m.setMercury(true), true);
        static Rom roms[8];
        static int used = 0;
        Rom& rom = roms[used++ & 7];
        rom = Rom();
        const uint16_t base = slave ? 0xc0c9 : 0xc0c1;
        // 割り込みの処理 ($FE0800): 数えて、(clear なら) タイマー A のフラグを消す
        uint32_t h = 0x800;
        const auto put = [&rom, &h](std::initializer_list<uint16_t> words) {
            for (uint16_t w : words) {
                rom.put16(h, w);
                h += 2;
            }
        };
        put({0x5283}); // addq.l #1,d3
        if (clear) {
            put({0x13fc, 0x0027, 0x00ec, base});                   // move.b #$27,(アドレス)
            put({0x13fc, 0x0015, 0x00ec, (uint16_t)(base + 2)});   // move.b #$15,(データ): フラグを消して動かし続ける
        }
        put({0x4e73}); // rte
        rom.code({
            0x7600,                                              // moveq #0,d3
            0x21fc, 0x00fe, 0x0800, 0x03e0,                      // move.l #$fe0800,$3e0.w (ベクタ $F8)
            0x13fc, 0x00f8, 0x00ec, 0xc0b1,                      // move.b #$f8,$ecc0b1
            0x13fc, 0x0024, 0x00ec, base,                        // タイマー A: NA = 1000 (周期は 72 x 24 = 1728 クロック、432 マイクロ秒)
            0x13fc, 0x00fa, 0x00ec, (uint16_t)(base + 2),
            0x13fc, 0x0025, 0x00ec, base,
            0x13fc, 0x0000, 0x00ec, (uint16_t)(base + 2),
            0x13fc, 0x0027, 0x00ec, base,
            0x13fc, 0x0005, 0x00ec, (uint16_t)(base + 2),        // 動かす、フラグを立てる
            0x46fc, sr,                                          // move #sr,sr
        });
        // 16MHz で 320000 サイクル = 20ms
        return runRom(m, rom, 320000);
    };
    {
        x68k::Machine m;
        const m68k::Registers r = run(true, 0x2000, false, m);
        // 20ms / 432 マイクロ秒 = 46 回 (設定の命令の分だけ少ない)
        if (r.d[3] < 44 || r.d[3] > 47) {
            printf("  %u interrupts in 20ms, want about 46\n", (unsigned)r.d[3]);
            failures++;
        }
        CHECK_EQ(r.d[7], 0);
    }
    {
        // フラグを消さなければ /IRQ は出たままで、要求は最初の 1 回だけ (レベルではなく変わり目)
        x68k::Machine m;
        const m68k::Registers r = run(false, 0x2000, false, m);
        CHECK_EQ(r.d[3], 1);
        CHECK_EQ(m.mercury()->opn(0).irq(), true);
        CHECK_EQ(m.mercury()->irq(), false);
    }
    {
        // 割り込みのマスクが 3 なら受け付け、4 なら受け付けない (レベル 4)。受け付けない間、要求は覚えたまま
        x68k::Machine m3, m4;
        CHECK_EQ(run(false, 0x2300, false, m3).d[3], 1);
        CHECK_EQ(run(false, 0x2400, false, m4).d[3], 0);
        CHECK_EQ(m4.mercury()->irq(), true);
    }
    {
        // スレーブの /IRQ はつながっていない: フラグは立つが、割り込みは起きない
        x68k::Machine m;
        const m68k::Registers r = run(false, 0x2000, true, m);
        CHECK_EQ(r.d[3], 0);
        CHECK_EQ(m.mercury()->opn(1).status(), 1);
        CHECK_EQ(m.mercury()->irq(), false);
    }
}

// YMF288 の音も、記録を当てた側 (別のコア) で 1 つのコアのときと同じになる。記録する側は音を作らない
void testMercuryOpnJournal() {
    printf("mercury: YMF288 journal replay gives the same samples\n");
    static uint32_t buf[1 << 18];
    x68k::VideoJournal journal;
    journal.init(buf, 18);
    x68k::Sound single, emu, synth;
    x68k::Mercury singleUnit, emuUnit;
    single.setOutputRate(48000);
    synth.setOutputRate(48000);
    x68k::SoundReplayer replayer(journal, synth);
    emu.setJournal(&journal);
    emu.mercuryAttached(true);
    // 両方に同じ書き込みをする。chip 0 がマスター ($C1 / $C3 / $C5 / $C7)、1 がスレーブ
    const auto wr = [&](int chip, int bank, uint8_t reg, uint8_t v) {
        const uint32_t a = 0xc1 + (uint32_t)chip * 8 + (uint32_t)bank * 4;
        single.mercuryWrite(singleUnit, a, reg);
        single.mercuryWrite(singleUnit, a + 2, v);
        emu.mercuryWrite(emuUnit, a, reg);
        emu.mercuryWrite(emuUnit, a + 2, v);
    };
    for (int chip = 0; chip < 2; chip++) {
        wr(chip, 0, 0x29, 0x83);
        for (int bank = 0; bank < 2; bank++) {
            for (int s = 0; s < 4; s++) {
                wr(chip, bank, (uint8_t)(0x30 + s * 4), 0x01);
                wr(chip, bank, (uint8_t)(0x40 + s * 4), (uint8_t)(s == 3 ? 0 : 30));
                wr(chip, bank, (uint8_t)(0x50 + s * 4), 0x1f);
                wr(chip, bank, (uint8_t)(0x60 + s * 4), 0x08);
                wr(chip, bank, (uint8_t)(0x80 + s * 4), 0x2f);
            }
            wr(chip, bank, 0xb0, (uint8_t)(0x20 | (chip * 2 + bank)));
            wr(chip, bank, 0xb4, 0xc0);
            wr(chip, bank, 0xa4, (uint8_t)((3 + chip + bank) << 3 | 1038 >> 8));
            wr(chip, bank, 0xa0, (uint8_t)1038);
        }
    }
    for (int step = 0; step < 3000; step++) {
        if (step == 10) wr(0, 0, 0x28, 0xf0);
        if (step == 300) wr(0, 0, 0x28, 0xf4);
        if (step == 600) wr(1, 0, 0x28, 0xf0);
        if (step == 900) { // SSG
            wr(1, 0, 0x00, 200);
            wr(1, 0, 0x07, 0x3e);
            wr(1, 0, 0x08, 12);
        }
        if (step == 2000) wr(0, 0, 0x28, 0x00);
        single.advance(37, &singleUnit);
        emu.advance(37, &emuUnit);
    }
    emu.flushJournal();
    journal.publish();
    while (replayer.step(1 << 20) != 0) {
    }
    static int16_t a[2 * 4096], b[2 * 4096];
    int na = single.ring().drain(a, 4096), nb = synth.ring().drain(b, 4096);
    CHECK_EQ(na, nb);
    int nonzero = 0, diff = 0;
    for (int i = 0; i < 2 * na; i++) {
        if (a[i] != b[i]) diff++;
        if (a[i] != 0) nonzero++;
    }
    CHECK_EQ(diff, 0);
    if (na < 1000 || nonzero < na) {
        printf("  %d frames, %d samples are not zero\n", na, nonzero);
        failures++;
    }
    // 記録する側は音を作っていない (出力は 0 のまま) が、レジスタとタイマーは同じ
    CHECK_EQ(emuUnit.opnLeft(), 0);
    CHECK_EQ(emuUnit.opn(0).reg(0, 0xb0), 0x20);
    CHECK_EQ(emuUnit.opn(1).reg(0, 0x08), 12);
    // ステートを保存する前に、音を作っている側から音の状態を写す。CPU の側だけが持つ値は変わらない
    emuUnit.writeVector(0x55);
    emuUnit.opn(0).writeAddress(1, 0x77);
    emuUnit.copyOpnSynthFrom(*replayer.mercury());
    CHECK_EQ(emuUnit.opnLeft(), replayer.mercury()->opnLeft());
    CHECK_EQ(emuUnit.opn(1).envelope(0, 3), replayer.mercury()->opn(1).envelope(0, 3));
    CHECK_EQ(emuUnit.vector(), 0x55);
    CHECK_EQ(emuUnit.opn(0).address(), 0x77);
    CHECK_EQ(emuUnit.opn(0).bank(), 1);
}

// YMF288 の約 55.6kHz のサンプルを 62.5kHz に直すところ: 大きさが変わらず、折り返しの成分が小さい
void testMercuryOpnResample() {
    printf("mercury: YMF288 output resampled to 62.5kHz\n");
    x68k::Mercury m;
    // S4 だけの正弦波。F-Number 1900、Block 7 は 8MHz で約 6443Hz
    m.opnWriteReg(0, 0, 0x29, 0x83);
    for (int s = 0; s < 4; s++) {
        m.opnWriteReg(0, 0, (uint8_t)(0x30 + s * 4), 0x01);
        m.opnWriteReg(0, 0, (uint8_t)(0x40 + s * 4), (uint8_t)(s == 3 ? 0 : 127));
        m.opnWriteReg(0, 0, (uint8_t)(0x50 + s * 4), 0x1f);
        m.opnWriteReg(0, 0, (uint8_t)(0x80 + s * 4), 0x0f);
    }
    m.opnWriteReg(0, 0, 0xb0, 0x07);
    m.opnWriteReg(0, 0, 0xb4, 0xc0);
    m.opnWriteReg(0, 0, 0xa4, (uint8_t)(7 << 3 | 1900 >> 8));
    m.opnWriteReg(0, 0, 0xa0, (uint8_t)1900);
    m.opnWriteReg(0, 0, 0x28, 0xf0);
    const double tone = 1900.0 * 64 * 8000000 / 144 / 1048576; // (F-Number << Block) / 2 が 20 ビットで 1 周する位相の増分
    const int n = 62500;
    static double x[62500];
    int peak = 0;
    for (int i = 0; i < 2000; i++) m.advance(64);
    for (int i = 0; i < n; i++) {
        m.advance(64);
        CHECK_EQ(m.opnLeft(), m.opnRight());
        x[i] = m.opnLeft();
        if (abs(m.opnLeft()) > peak) peak = abs(m.opnLeft());
    }
    if (peak < 8100 || peak > 8250) {
        printf("  peak %d, want about 8168\n", peak);
        failures++;
    }
    // f Hz の成分の大きさ (1 秒分の和)
    const auto level = [n](double f) {
        double re = 0, im = 0;
        for (int i = 0; i < n; i++) {
            const double w = 2 * 3.14159265358979323846 * f * i / 62500;
            re += x[i] * cos(w);
            im += x[i] * sin(w);
        }
        return sqrt(re * re + im * im);
    };
    // 折り返し: チップのサンプリング周波数 (55556Hz) から音の周波数を引いたものが、62.5kHz で折り返して出る
    const double main = level(tone), alias = level(62500 - (8000000.0 / 144 - tone));
    const double db = 20 * log10(alias / main);
    if (db > -55) { // 線形補間では、48kHz の出力で測って約 -38dB だった
        printf("  alias at %.1f dB below the tone, want less than -55 dB\n", db);
        failures++;
    }
    // 書いていないチップしかなければ 0
    x68k::Mercury idle;
    for (int i = 0; i < 100; i++) idle.advance(64);
    CHECK_EQ(idle.opnLeft(), 0);
}

// YMF288 の状態がステートに入る。版 18 までのステートを読むと、YMF288 はリセットしたときの状態になる
void testMercuryOpnState() {
    printf("mercury: YMF288 in the state\n");
    Rom rom;
    rom.code({
        0x13fc, 0x0020, 0x00ec, 0xc0c1, 0x13fc, 0x0002, 0x00ec, 0xc0c3, // マスター: YMF288 モード
        0x13fc, 0x00a2, 0x00ec, 0xc0cd, 0x13fc, 0x0069, 0x00ec, 0xc0cf, // スレーブ: $1A2 = $69
        0x13fc, 0x00e4, 0x00ec, 0xc0b1,                                 // ベクタ $E4
        0x13fc, 0x0026, 0x00ec, 0xc0c1, 0x13fc, 0x0000, 0x00ec, 0xc0c3, // タイマー B (いちばん長い周期)
        0x13fc, 0x0027, 0x00ec, 0xc0c1, 0x13fc, 0x000a, 0x00ec, 0xc0c3,
    });
    static Rom rom2, rom3;
    rom2 = rom;
    rom3 = rom;
    x68k::Machine a;
    a.setMercury(true);
    runRom(a, rom);
    static uint8_t buf[1 << 24];
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, n), true);
    const uint32_t left = a.mercury()->opnClocksToIrq();
    CHECK_EQ(left > 0, true);

    x68k::Machine b;
    b.setMercury(true);
    runRom(b, rom2, 200);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    CHECK_EQ(b.mercury()->opn(0).newMode(), true);
    CHECK_EQ(b.mercury()->opn(1).reg(1, 0xa2), 0x69);
    CHECK_EQ(b.mercury()->vector(), 0xe4);
    CHECK_EQ(b.mercury()->opnClocksToIrq(), left);
    // 続きを動かすと、どちらも同じ時刻にタイマーのフラグが立つ
    a.run(3000000);
    b.run(3000000);
    CHECK_EQ(a.mercury()->opn(0).status(), 2);
    CHECK_EQ(b.mercury()->opn(0).status(), 2);
    CHECK_EQ(a.cycles(), b.cycles());

    // 版 18 の並び (YMF288 がない) で書いて読む: PCM の状態は戻り、YMF288 はリセットしたときの状態
    x68k::Machine c;
    c.setMercury(true);
    runRom(c, rom3);
    c.mercury()->writeCommand(0xbe);
    size_t n18 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n18, 18), true);
    CHECK_EQ(n18 < n, true);
    c.mercury()->writeCommand(0);
    CHECK_EQ(x68k::loadState(c, buf, n18, err), true);
    CHECK_EQ(c.mercury()->command(), 0xbe);
    CHECK_EQ(c.mercury()->opn(0).newMode(), false);
    CHECK_EQ(c.mercury()->opn(1).reg(1, 0xa2), 0x00);
    CHECK_EQ(c.mercury()->vector(), 0xff);
    CHECK_EQ(c.mercury()->opnClocksToIrq(), 0);
}

// ステートの保存と読み込みに、2 枚のボードの状態が入る。ボードの有無が違えば読まない
void testBoardState() {
    printf("boards: state save / load\n");
    Rom rom;
    rom.code({
#ifndef PIX68K_NO_FPU_BOARD
        0x33fc, 0x4000, 0x00e9, 0xe00a, // move.w #$4000,$e9e00a (FMOVE.L <ea>,FP0。オペランドを待つところで止める)
#endif
        0x13fc, 0x00be, 0x00ec, 0xc091, // move.b #$be,$ecc091
    });
    static Rom rom2, rom3;
    rom2 = rom; // IPL ROM が同じでないと読まない
    rom3 = rom;
    x68k::Machine a;
#ifndef PIX68K_NO_FPU_BOARD
    a.setFpuBoard(true);
#endif
    a.setMercury(true);
    runRom(a, rom);
#ifndef PIX68K_NO_FPU_BOARD
    setFp(*a.fpuBoard(), 3, 0x4000, 0xc000000000000000ull); // 3.0
#endif
    static uint8_t buf[1 << 24];
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, n), true);
#ifndef PIX68K_NO_FPU_BOARD
    const uint16_t resp = nextResponse(*a.fpuBoard());
#endif

    x68k::Machine b;
#ifndef PIX68K_NO_FPU_BOARD
    b.setFpuBoard(true);
#endif
    b.setMercury(true);
    runRom(b, rom2);
    b.mercury()->writeCommand(0); // 読む前の状態を変えておく
#ifndef PIX68K_NO_FPU_BOARD
    b.fpuBoard()->reset();
#endif
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    CHECK_EQ(b.mercury()->command(), 0xbe);
#ifndef PIX68K_NO_FPU_BOARD
    CHECK_EQ(nextResponse(*b.fpuBoard()), resp);
    CHECK_EQ(chipOf(*b.fpuBoard()).fpu.fp[3].mant, 0xc000000000000000ull);
#endif

    // ボードがない Machine には読まない
    x68k::Machine c;
    runRom(c, rom3);
    CHECK_EQ(x68k::loadState(c, buf, n, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);

    // 版 2 のステート (ボードなし) は、ボードのない Machine には読み、ボードのある Machine には読まない
    size_t n2 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n2, 2), true); // 版 2 の並び (版 3 と同じ)
    CHECK_EQ(buf[8], 2);                                        // 版 (リトルエンディアン)
    CHECK_EQ(x68k::loadState(c, buf, n2, err), true);
    buf[8] = 4; // 版 4 の並びではない (SPC の 1 バイトがない)
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 5; // 版 5 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 6; // 版 6 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 7; // 版 7 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 8; // 版 8 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 9; // 版 9 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 10; // 版 10 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 11; // 版 11 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 12; // 版 12 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 13; // 版 13 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 14; // 版 14 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 15; // 版 15 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = 16; // 版 16 の並びでもない
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    buf[8] = x68k::STATE_VERSION + 1; // 知らない版
    CHECK_EQ(x68k::loadState(c, buf, n2, err), false);
    CHECK_EQ(strcmp(err, "unsupported state version"), 0);
    buf[8] = 2;
    CHECK_EQ(x68k::loadState(b, buf, n2, err), false);
    // 版 3 のステートも読む
    size_t n3 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n3, 3), true);
    CHECK_EQ(n3, n2); // 版 2 と版 3 は同じ並び
    CHECK_EQ(x68k::loadState(c, buf, n3, err), true);
    size_t n4 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n4, 4), true);
    CHECK_EQ(n4 > n3, true); // 版 4 は SPC ごとに tempPending_ の 1 バイトが増えた
    CHECK_EQ(x68k::loadState(c, buf, n4, err), true);
    size_t n5 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n5, 5), true);
    CHECK_EQ(n5, n4 + 8); // 版 5 は Machine の speedFrac_ (8 バイト) が増えた
    CHECK_EQ(x68k::loadState(c, buf, n5, err), true);
    size_t n6 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n6, 6), true);
    CHECK_EQ(n6, n5 + 8); // 版 6 は 68000 のバスのウェイトと DRAM リフレッシュの端数 (4 バイトずつ) が増えた
    CHECK_EQ(x68k::loadState(c, buf, n6, err), true);
    size_t n7 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n7, 7), true);
    CHECK_EQ(buf[8], 7);
    CHECK_EQ(n7, n6); // 版 7 は並びが版 6 と同じ (DMAC のアレイチェーンの BTC の数え方だけが違う)
    CHECK_EQ(x68k::loadState(c, buf, n7, err), true);
    size_t n8 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n8, 8), true);
    CHECK_EQ(buf[8], 8);
    // 版 8 は SPC ごとに CD-ROM 装置の状態が増えた: バッファの位置 4 + セクタの並び 4 + 区切り 4 + 状態 22 + 応答 1024
    CHECK_EQ(n8, n7 + 2 * 1058);
    CHECK_EQ(x68k::loadState(c, buf, n8, err), true);
    size_t n9 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n9, 9), true);
    CHECK_EQ(buf[8], 9);
    CHECK_EQ(n9, n8); // 版 9 で増えたのは 68030 / 68060 の TLB と ATC の部分だけ (68000 では同じ並び)
    CHECK_EQ(x68k::loadState(c, buf, n9, err), true);
    size_t n10 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n10, 10), true);
    CHECK_EQ(buf[8], 10);
    CHECK_EQ(n10, n9); // 版 10 で増えたのは 68030 / 68060 のサイクル数の数え方の状態だけ (68000 では同じ並び)
    CHECK_EQ(x68k::loadState(c, buf, n10, err), true);
    size_t n11 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n11, 11), true);
    CHECK_EQ(buf[8], 11);
    CHECK_EQ(n11, n10); // 版 11 で増えたのは Neptune-X の送信の残りの時間だけ (Neptune-X がなければ同じ並び)
    CHECK_EQ(x68k::loadState(c, buf, n11, err), true);
    size_t n12 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n12, 12), true);
    CHECK_EQ(buf[8], 12);
    // 版 12 は SASI と SPC の状態の並びが変わった (書き直し)。CD-ROM 装置の状態は装置があるときだけになり、小さくなった
    CHECK_EQ(n12 < n11, true);
    CHECK_EQ(x68k::loadState(c, buf, n12, err), true);
    size_t n13 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n13, 13), true);
    CHECK_EQ(buf[8], 13);
    CHECK_EQ(n13, n12); // 版 13 は ADPCM の中身の並びが変わっただけで、大きさは同じ
    CHECK_EQ(x68k::loadState(c, buf, n13, err), true);
    size_t n14 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n14, 14), true);
    CHECK_EQ(buf[8], 14);
    // 版 14 は SCC の並びが変わった: チャネルごとの 16 バイト x 2 が、40 バイト x 2 + ポインタ 4 + 時刻 8 になった
    CHECK_EQ(n14, n13 + 2 * (40 - 16) + 4 + 8);
    CHECK_EQ(x68k::loadState(c, buf, n14, err), true);
    size_t n15 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n15, 15), true);
    CHECK_EQ(buf[8], 15);
    CHECK_EQ(n15, n14); // 版 15 は 68030 / 68060 の時刻の単位が変わっただけで、並びは同じ
    CHECK_EQ(x68k::loadState(c, buf, n15, err), true);
    size_t n16 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, n16), true);
    CHECK_EQ(buf[8], x68k::STATE_VERSION);
    // 版 16 で増えたのは 2 枚目の数値演算プロセッサボードだけ (なければ同じ並び)。版 20 で、音を出力の周波数に直す
    // フィルタの履歴 (256 バイト) が増えた。版 25 で、FDC のディスクの入れ替えの状態 (9 バイト) が増えた。
    // 版 26 で 8255 のサイバースティックの転送の状態、版 27 で SASI ポートの SCSI のハードディスクの状態、
    // 版 28 で空の SRAM で起動したときに使う状態 (10 バイト)、版 35 で高速クリアの分 (1 バイト) が増えた
    CHECK_EQ(n16, n15 + 2 * 4 * x68k::Sound::RESAMPLE_TAPS + x68k::STATE_DISK_SWAP_BYTES + x68k::STATE_CYBER_STICK_BYTES + x68k::STATE_SASI_SCSI_BYTES + x68k::STATE_SRAM_BOOT_BYTES + x68k::STATE_GRAPHIC_CLEAR_BYTES + x68k::STATE_SOFT_EJECT_BYTES + x68k::STATE_SIX_BUTTON_BYTES);
    CHECK_EQ(x68k::loadState(c, buf, n16, err), true);
}

#ifndef PIX68K_NO_FPU_BOARD
// 2 枚目の数値演算プロセッサボードのステート (版 16 から)
void testSecondBoardState() {
    printf("boards: second fpu board state\n");
    static Rom rom, rom1, rom2, rom3;
    rom.code({
        0x33fc, 0x4000, 0x00e9, 0xe08a, // move.w #$4000,$e9e08a (2 枚目に FMOVE.L <ea>,FP0。オペランドを待つところで止める)
    });
    rom1 = rom; // IPL ROM が同じでないと読まない
    rom2 = rom;
    rom3 = rom;
    static uint8_t buf[1 << 24];
    const char* err = nullptr;

    x68k::Machine a;
    CHECK_EQ(a.setFpuBoards(2), true);
    runRom(a, rom);
    setFp(*a.fpuBoard(0), 3, 0x4000, 0xc000000000000000ull); // 3.0
    setFp(*a.fpuBoard(1), 3, 0x4001, 0xa000000000000000ull); // 5.0
    const uint16_t resp0 = nextResponse(*a.fpuBoard(0)), resp1 = nextResponse(*a.fpuBoard(1));
    CHECK_EQ(resp1, 0x9504); // 2 枚目だけがオペランドを待っている
    CHECK_EQ(resp0 != resp1, true);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, n), true);
    CHECK_EQ(buf[8], x68k::STATE_VERSION);
    CHECK_EQ(buf[60], 1 | 16); // 1 枚目 (bit0) と 2 枚目 (bit4)
    // 版 15 までの並びには 2 枚目のボードがないので、その版では書かない
    size_t n15 = 0;
    CHECK_EQ(x68k::saveState(a, buf + n, sizeof buf - n, n15, 15), false);

    x68k::Machine b;
    CHECK_EQ(b.setFpuBoards(2), true);
    runRom(b, rom1);
    b.fpuBoard(0)->reset();
    b.fpuBoard(1)->reset();
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    CHECK_EQ(nextResponse(*b.fpuBoard(0)), resp0);
    CHECK_EQ(nextResponse(*b.fpuBoard(1)), resp1);
    CHECK_EQ(chipOf(*b.fpuBoard(0)).fpu.fp[3].signExp, 0x4000);
    CHECK_EQ(chipOf(*b.fpuBoard(0)).fpu.fp[3].mant, 0xc000000000000000ull);
    CHECK_EQ(chipOf(*b.fpuBoard(1)).fpu.fp[3].signExp, 0x4001);
    CHECK_EQ(chipOf(*b.fpuBoard(1)).fpu.fp[3].mant, 0xa000000000000000ull);

    // 1 枚だけの Machine には読まない
    x68k::Machine c;
    CHECK_EQ(c.setFpuBoards(1), true);
    runRom(c, rom2);
    CHECK_EQ(x68k::loadState(c, buf, n, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);

    // 1 枚の Machine の版 15 のステートは、1 枚の Machine には読み、2 枚の Machine には読まない
    size_t m15 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, m15, 15), true);
    CHECK_EQ(buf[8], 15);
    CHECK_EQ(buf[60], 1);
    CHECK_EQ(x68k::loadState(c, buf, m15, err), true);
    CHECK_EQ(x68k::loadState(b, buf, m15, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
    // 版 15 のファイルで bit4 を立てたもの (作ったもの) は、2 枚の Machine にも読まない
    buf[60] |= 16;
    CHECK_EQ(x68k::loadState(b, buf, m15, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
    // 1 枚の版 15 と版 16 は同じ並び
    size_t m16 = 0;
    CHECK_EQ(x68k::saveState(c, buf, sizeof buf, m16), true);
    CHECK_EQ(m16, m15 + 2 * 4 * x68k::Sound::RESAMPLE_TAPS + x68k::STATE_DISK_SWAP_BYTES + x68k::STATE_CYBER_STICK_BYTES + x68k::STATE_SASI_SCSI_BYTES + x68k::STATE_SRAM_BOOT_BYTES + x68k::STATE_GRAPHIC_CLEAR_BYTES + x68k::STATE_SOFT_EJECT_BYTES + x68k::STATE_SIX_BUTTON_BYTES - (378 - 203)); // 版 20 の音のフィルタの履歴と、版 25 の FDC、版 26 の 8255、版 27 の SASI、版 28 の SRAM の起動の設定、版 35 の高速クリアの分。版 30 で数値演算プロセッサボードの 378 バイトが 203 バイトになった

    // 2 枚のステートは、ボードのない Machine にも読まない
    x68k::Machine d;
    runRom(d, rom3);
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, n), true);
    CHECK_EQ(x68k::loadState(d, buf, n, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
}
#endif

// スプライトのメモリの増設 (sprite_ram=64k、#434) のステート: 版 23 で、ヘッダの +60 の bit7 と、拡張側の SRAM 32KB が入る
void testSpriteRamState() {
    printf("sprite ram state\n");
    Rom rom;
    rom.code({0x4e71});
    static Rom rom2, rom3, rom4;
    rom2 = rom3 = rom4 = rom;
    const uint8_t fc = m68k::FC_SUPER_DATA;
    static uint8_t buf[1 << 24], plain[1 << 24];
    size_t n = 0, plainSize = 0;
    const char* err = nullptr;

    // 増設していない Machine のステートは、版 22 と同じ並び (大きさが同じで、+60 の bit7 は 0)
    x68k::Machine off;
    runRom(off, rom);
    off.write8(0xeb8000, 0x11, fc);
    off.write8(0xeb8001, 0x22, fc);
    off.write8(0xeb0808, 0x06, fc); // 拡張側を選ぶと、読めるのは $FF で、書いても残らない
    CHECK_EQ(off.read8(0xeb8000, fc), 0xff);
    off.write8(0xeb8001, 0x99, fc);
    CHECK_EQ(x68k::saveState(off, plain, sizeof plain, plainSize), true);
    CHECK_EQ(plain[8], x68k::STATE_VERSION);
    CHECK_EQ(plain[60] & 128, 0);
    size_t old = 0;
    CHECK_EQ(x68k::saveState(off, buf, sizeof buf, old, 22), true);
    CHECK_EQ(old + x68k::STATE_DISK_SWAP_BYTES + x68k::STATE_CYBER_STICK_BYTES + x68k::STATE_SASI_SCSI_BYTES + x68k::STATE_SRAM_BOOT_BYTES + x68k::STATE_GRAPHIC_CLEAR_BYTES + x68k::STATE_SOFT_EJECT_BYTES + x68k::STATE_SIX_BUTTON_BYTES, plainSize); // 版 25 で FDC、版 26 で 8255、版 27 で SASI、版 28 で SRAM の起動の設定、版 35 で高速クリアの分が増えた
    {
        // 版 24 (FDC の分がない) の並びと比べる
        static uint8_t v24[1 << 24];
        size_t n24 = 0;
        CHECK_EQ(x68k::saveState(off, v24, sizeof v24, n24, 24), true);
        CHECK_EQ(old, n24);
        CHECK_EQ(memcmp(buf + x68k::STATE_HEADER_SIZE, v24 + x68k::STATE_HEADER_SIZE, old - x68k::STATE_HEADER_SIZE), 0);
    }
    // 版 22 のステートは、増設していない Machine に読める
    x68k::Machine off2;
    runRom(off2, rom2);
    CHECK_EQ(x68k::loadState(off2, buf, old, err), true);
    CHECK_EQ(off2.read8(0xeb8001, fc), 0xff); // 選ぶビットも戻る
    off2.write8(0xeb0808, 0x02, fc);
    CHECK_EQ(off2.read8(0xeb8001, fc), 0x22);

    // 増設した Machine: 標準側と拡張側、CPU から見える側のビットが戻る
    x68k::Machine a;
    a.setSpriteRam(true);
    runRom(a, rom3);
    a.write8(0xeb8000, 0x11, fc);
    a.write8(0xeb0808, 0x06, fc);
    CHECK_EQ(a.read8(0xeb8000, fc), 0);
    a.write8(0xeb8000, 0x33, fc);
    a.write8(0xebffff, 0x44, fc);
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, n), true);
    CHECK_EQ(buf[60], 128);
    CHECK_EQ(n > plainSize, true);
    CHECK_EQ(x68k::stateSize(a), n);
    // 上限 (0 のページを省かないときの大きさ) は、拡張側の 32KB と、その長さの欄の分だけ増える
    CHECK_EQ(x68k::stateSizeBound(a) - x68k::stateSizeBound(off) - x68k::Video::SPRITE_RAM_SIZE < 64, true);
    x68k::Machine b;
    b.setSpriteRam(true);
    runRom(b, rom4);
    b.write8(0xeb8000, 0x77, fc);
    CHECK_EQ(x68k::loadState(b, buf, n, err), true);
    CHECK_EQ(b.read8(0xeb8000, fc), 0x33); // 拡張側が見えたまま
    CHECK_EQ(b.read8(0xebffff, fc), 0x44);
    b.write8(0xeb0808, 0x02, fc);
    CHECK_EQ(b.read8(0xeb8000, fc), 0x11);
    // ワード単位の読み書きでも同じ
    b.write16(0xeb0808, 0x0600, fc);
    b.write16(0xeb8002, 0x5566, fc);
    CHECK_EQ(b.read16(0xeb8002, fc), 0x5566);
    b.write16(0xeb0808, 0x0200, fc);
    CHECK_EQ(b.read16(0xeb8002, fc), 0);
    CHECK_EQ(b.read16(0xeb0808, fc), 0x0200);
    CHECK_EQ(b.read8(0xebffff, fc), 0);

    // 増設の有無が違う Machine には読まない。増設した Machine は、版 22 の並びでは保存できない
    CHECK_EQ(x68k::loadState(off2, buf, n, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
    CHECK_EQ(x68k::loadState(b, plain, plainSize, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
    size_t m = 0;
    CHECK_EQ(x68k::saveState(a, buf, sizeof buf, m, 22), false);
    // 版 22 のファイルで bit7 を立てたもの (作ったもの) は読まない
    CHECK_EQ(x68k::saveState(off, buf, sizeof buf, old, 22), true);
    buf[60] |= 128;
    CHECK_EQ(x68k::loadState(b, buf, old, err), false);
    CHECK_EQ(strcmp(err, "expansion boards differ"), 0);
}

} // namespace

int main() {
#ifndef PIX68K_NO_FPU_BOARD
    testFpuBasic();
    testFpuControlAndMovem();
    testFpuCondition();
    testFpuExceptions();
    testFpuHandlerFrame();
    testFpuBytes();
    testFpuBusyFrame();
    testFpuPacked();
    testFpuBoardState();
    testOldFpuBoardState();
    testOldFpuBoardStateLimits();
    testRandomFpuBoardState();
    testFpuFrom68000();
    testFpuSecondBoard();
#endif
    testMercuryRegisters();
    testMercuryDma();
    testMercuryPcl();
    testMercuryJournal();
    testMercuryOpnBus();
    testMercuryOpnIrq();
    testMercuryOpnJournal();
    testMercuryOpnResample();
    testMercuryOpnState();
    testBoardState();
#ifndef PIX68K_NO_FPU_BOARD
    testSecondBoardState();
#endif
    testSpriteRamState();
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
