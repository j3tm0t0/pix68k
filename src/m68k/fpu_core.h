// FPU の CPU に依存しない層 (#627 で資料から書き直したもの)。
//
// レジスタ (FP0〜FP7、FPCR、FPSR、FPIAR)、演算、条件、オペランドの形の変換を持つ。68030 の 68882 と 68060 の
// 内蔵 FPU (m68k/fpu.h の Fpu が継承する) と、68000 の機種の数値演算プロセッサボード (src/x68k/fpu_board.cpp)
// が使う。Cpu020 には触れない。
//
// 根拠: 881UM (MC68881/MC68882 User's Manual) 2 章 (レジスタ)、3 章 (データの形)、4 章 (命令と条件)、6.1 (例外)。
#pragma once

#include <stdint.h>

#include "m68k/fpu_xfloat.h"

namespace m68k {

class FpuCore {
public:
    // FPSR の条件コードのバイト (881UM 2.3.1)。
    enum : uint32_t {
        CC_N = 1u << 27,
        CC_Z = 1u << 26,
        CC_I = 1u << 25,
        CC_NAN = 1u << 24,
    };

    fp::X fp_[8];
    uint32_t fpcr_ = 0;
    uint32_t fpsr_ = 0;
    uint32_t fpiar_ = 0;

    FpuCore();

    // 今の FPCR の丸めの精度と方向 (881UM 2.2.2) を入れた Ctx。
    fp::Ctx ctx() const;

    // 演算 (opmode $00〜$3F。881UM 表 4-13 の opmode)。結果を fp_[n] (FSINCOS は fp_[opmode & 7] も) に入れ、
    // FMOD / FREM は FPSR の商のバイトも書く。立った例外は c.exc に足し、条件コードは ccOut に返す
    // (FPSR の条件コードは書かない)。定義されていない opmode なら false。
    bool arith(int opmode, const fp::X& src, int n, fp::Ctx& c, uint32_t& ccOut, bool& setCc);
    // 丸めの精度を決めて行う演算 (68060 の FSxxx / FDxxx、060UM 6.3.2)。op は $00〜$3F の基の opmode。
    bool arithPrec(int op, const fp::X& src, int n, fp::Ctx& c, uint32_t& ccOut);

    // FMOVECR (881UM 4.5 の FMOVECR)。fp_[n] に定数を入れ、FPSR の条件コードと例外ステータスのバイトを書く。
    void fmovecr(int off, int n, fp::Ctx& c);
    // 本物の 68882 の FMOVECR (off は $00〜$3F)。上は 68060 (060SP の代わり) で使う。
    void fmovecr882(int off, int n, fp::Ctx& c);

    // 例外ステータスのバイトから累積例外のバイトへ (881UM 2.3.4)。
    void accrue();
    // 許可されていて立っている例外 (881UM 6.1.7 の NOTE: OVFL が立っていて INEX2 が許可されていれば INEX2 も)。
    uint32_t enabledExceptions() const;
    // 最も優先順位の高い例外のベクタ番号 (881UM 6.1.9 の優先順位、表 6-1 のベクタ)。mask が 0 なら 0。
    static int excVector(uint32_t mask);

    // 条件 (881UM 4.4 の式。predicate の 6 ビット)。BSUN は立てない。
    bool cond881(int cc) const;

    static fp::X defaultNan();
    // その形のメモリ上のバイト数 (881UM 3 章)。format は命令の語の bit12-10。
    static int operandSize(int format);
    // メモリの形から拡張精度へ (881UM 3.5.1)。w は上位から 32 ビットずつ (B は w[0] の上位 8 ビット、W は上位 16)。
    // SNaN は SNAN を立て、SNaN のまま返す (静かな NaN に直すのは arith)。
    static fp::X loadOperand(int format, const uint32_t* w, fp::Ctx& c);
    // 拡張精度からメモリの形へ (881UM 3.5.2、4.5 の FMOVE の Register-to-Memory)。
    static void storeOperand(const fp::X& x, int format, int k, fp::Ctx& c, uint32_t* w);

    // 値の条件コード (881UM 4.5.5.1)。
    static uint32_t ccOf(const fp::X& x);
    // 881UM 表 4-13 の注 3 の「重複する」opmode を、同じ動きをする定義済みの opmode にする ($00〜$3F)。
    static int canonicalOpmode(int opmode);

protected:
    bool arithWith(int op, const fp::X& src, int n, fp::Ctx& c, uint32_t& ccOut, const fp::Fmt* forced);
};

} // namespace m68k
