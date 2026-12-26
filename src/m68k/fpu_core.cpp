// FPU の CPU に依存しない層。fpu_core.h の注釈を参照。
#include "m68k/fpu_core.h"

namespace m68k {

using namespace fp;

FpuCore::FpuCore() {
    for (X& r : fp_) r = defaultNan();
}

Ctx FpuCore::ctx() const {
    Ctx c;
    c.prec = (uint8_t)(fpcr_ >> 6 & 3);
    if (c.prec == 3) c.prec = PREC_X; // 881UM 2.2.2: 11 は定義されていない。拡張精度として扱う (資料にない)
    c.rnd = (uint8_t)(fpcr_ >> 4 & 3);
    c.exc = 0;
    return c;
}

X FpuCore::defaultNan() { return defaultNanX(); }

uint32_t FpuCore::ccOf(const X& x) {
    // 881UM 4.5.5.1: N は仮数の符号 (0 や NaN でも)、Z は 0、I は無限大、NAN は NaN。
    uint32_t cc = isNeg(x) ? CC_N : 0u;
    if (isNan(x)) cc |= CC_NAN;
    else if (isInf(x)) cc |= CC_I;
    else if (x.m == 0) cc |= CC_Z;
    return cc;
}

void FpuCore::accrue() {
    // 881UM 2.3.4 の式。
    const uint32_t e = fpsr_;
    uint32_t a = 0;
    if (e & (EXC_BSUN | EXC_SNAN | EXC_OPERR)) a |= 0x80; // IOP
    if (e & EXC_OVFL) a |= 0x40;                          // OVFL
    if ((e & EXC_UNFL) && (e & EXC_INEX2)) a |= 0x20;     // UNFL
    if (e & EXC_DZ) a |= 0x10;                            // DZ
    if (e & (EXC_INEX1 | EXC_INEX2 | EXC_OVFL)) a |= 0x08; // INEX
    fpsr_ |= a;
}

uint32_t FpuCore::enabledExceptions() const {
    uint32_t en = fpcr_ & fpsr_ & 0xff00;
    // 881UM 6.1.7 の NOTE: オーバーフローで、OVFL を許可せず INEX を許可していれば、INEX の例外にする。
    if ((fpsr_ & EXC_OVFL) && (fpcr_ & EXC_INEX2)) en |= EXC_INEX2;
    return en;
}

int FpuCore::excVector(uint32_t mask) {
    // 優先順位は BSUN、SNAN、OPERR、OVFL、UNFL、DZ、INEX2 / INEX1 (881UM 6.1.9)。これはビットの位置の順と同じ。
    if (mask & EXC_BSUN) return 48;
    if (mask & EXC_SNAN) return 54;
    if (mask & EXC_OPERR) return 52;
    if (mask & EXC_OVFL) return 53;
    if (mask & EXC_UNFL) return 51;
    if (mask & EXC_DZ) return 50;
    if (mask & (EXC_INEX2 | EXC_INEX1)) return 49;
    return 0;
}

bool FpuCore::cond881(int pred) const {
    // 881UM 4.4 の式 (IEEE aware / nonaware の表は下位 4 ビットが同じなら同じ式)。bit4 は BSUN を立てるかだけ、
    // bit5 は使わない (881UM 4.7.2 の表の注 3: 1XXXXX は 0XXXXX と同じ)。
    const bool N = fpsr_ & CC_N, Z = fpsr_ & CC_Z, NAN = fpsr_ & CC_NAN;
    switch (pred & 0xf) {
    case 0x0: return false;                 // F
    case 0x1: return Z;                     // EQ
    case 0x2: return !(NAN || Z || N);      // OGT
    case 0x3: return Z || !(NAN || N);      // OGE
    case 0x4: return N && !(NAN || Z);      // OLT
    case 0x5: return Z || (N && !NAN);      // OLE
    case 0x6: return !(NAN || Z);           // OGL
    case 0x7: return !NAN;                  // OR
    case 0x8: return NAN;                   // UN
    case 0x9: return NAN || Z;              // UEQ
    case 0xa: return NAN || !(N || Z);      // UGT
    case 0xb: return NAN || Z || !N;        // UGE
    case 0xc: return NAN || (N && !Z);      // ULT
    case 0xd: return NAN || Z || N;         // ULE
    case 0xe: return !Z;                    // NE
    default: return true;                   // T
    }
}

int FpuCore::operandSize(int format) {
    static const int size[8] = {4, 4, 12, 12, 2, 8, 1, 12};
    return size[format & 7];
}

X FpuCore::loadOperand(int format, const uint32_t* w, Ctx& c) {
    switch (format & 7) {
    case 0: return fromInt((int32_t)w[0]);
    case 1: return fromSingle(w[0], c);
    case 2: return fromExtended((uint16_t)(w[0] >> 16), (uint64_t)w[1] << 32 | w[2], c);
    case 4: return fromInt((int16_t)(w[0] >> 16));
    case 5: return fromDouble((uint64_t)w[0] << 32 | w[1], c);
    case 6: return fromInt((int8_t)(w[0] >> 24));
    default: return fromPacked(w, c); // 3 (7 は入力にはない形。同じ大きさのパック 10 進として読む。資料にない)
    }
}

void FpuCore::storeOperand(const X& x, int format, int k, Ctx& c, uint32_t* w) {
    switch (format & 7) {
    case 0: w[0] = (uint32_t)toInteger(x, 32, c); break;
    case 1: w[0] = toSingle(x, c); break;
    case 2: {
        const X r = toExtended(x, c);
        w[0] = (uint32_t)r.se << 16;
        w[1] = (uint32_t)(r.m >> 32);
        w[2] = (uint32_t)r.m;
        break;
    }
    case 4: w[0] = (uint32_t)toInteger(x, 16, c) << 16; break;
    case 5: {
        const uint64_t d = toDouble(x, c);
        w[0] = (uint32_t)(d >> 32);
        w[1] = (uint32_t)d;
        break;
    }
    case 6: w[0] = (uint32_t)toInteger(x, 8, c) << 24; break;
    default: {
        // k ファクタは 7 ビットの 2 の補数 (881UM 4.5 FMOVE の k-factor Field)。
        const int kk = (k & 0x40) ? (k & 0x7f) - 0x80 : (k & 0x7f);
        toPacked(x, kk, c, w);
        break;
    }
    }
}

// 881UM 表 4-13 の注 3: $05、$07、$0B、$13、$17、$1B、$29〜$2F、$39、$3B〜$3F は「有効な命令と重複する」符号で、
// F ライン例外にならない。どの命令と同じかは書いていないので、opmode の小さいほうでいちばん近い定義済みの
// 命令と同じにする (資料にない)。
int FpuCore::canonicalOpmode(int op) {
    switch (op) {
    case 0x05: return 0x04;
    case 0x07: return 0x06;
    case 0x0b: return 0x0a;
    case 0x13: return 0x12;
    case 0x17: return 0x16;
    case 0x1b: return 0x1a;
    case 0x39: return 0x38;
    default: break;
    }
    if (op >= 0x29 && op <= 0x2f) return 0x28;
    if (op >= 0x3b && op <= 0x3f) return 0x3a;
    return op;
}

bool FpuCore::arith(int opmode, const X& src, int n, Ctx& c, uint32_t& ccOut, bool& setCc) {
    setCc = true;
    if (opmode < 0 || opmode >= 0x40) return false;
    return arithWith(canonicalOpmode(opmode), src, n, c, ccOut, nullptr);
}

bool FpuCore::arithPrec(int op, const X& src, int n, Ctx& c, uint32_t& ccOut) {
    return arithWith(op, src, n, c, ccOut, c.prec == PREC_S ? &FMT_S : c.prec == PREC_D ? &FMT_D : &FMT_X);
}

static Num truncSgl(Num v) {
    // 881UM 4.5.5.2: FSGLMUL / FSGLDIV の入力は仮数を 23 ビット (J を入れて 24 ビット) に切り詰める。正規化した
    // 仮数の上位 24 ビットを残す (非正規化数や正規化していない値の扱いは資料にない。正規化してから切る)。
    if (v.kind == Num::FIN) v.mant &= ~(u128)0 << 104;
    return v;
}

static Num withSign(Num v, bool neg) {
    v.neg = neg;
    return v;
}

static Trans transOf(int op, bool& ok) {
    ok = true;
    switch (op) {
    case 0x02: return T_SINH;
    case 0x06: return T_LOGNP1;
    case 0x08: return T_ETOXM1;
    case 0x09: return T_TANH;
    case 0x0a: return T_ATAN;
    case 0x0c: return T_ASIN;
    case 0x0d: return T_ATANH;
    case 0x0e: return T_SIN;
    case 0x0f: return T_TAN;
    case 0x10: return T_ETOX;
    case 0x11: return T_TWOTOX;
    case 0x12: return T_TENTOX;
    case 0x14: return T_LOGN;
    case 0x15: return T_LOG10;
    case 0x16: return T_LOG2;
    case 0x19: return T_COSH;
    case 0x1c: return T_ACOS;
    case 0x1d: return T_COS;
    default: ok = false; return T_SIN;
    }
}

bool FpuCore::arithWith(int op, const X& src, int n, Ctx& c, uint32_t& ccOut, const Fmt* forced) {
    const Fmt& f = forced ? *forced : precFmt(c);
    const X dst = fp_[n];
    const Num s = unpack(src);
    const Num d = unpack(dst);
    const bool dyadic = op >= 0x20 && op <= 0x28; // FDIV〜FSUB (FCMP は下で別に)
    X r = dst;
    bool write = true;
    uint32_t cc = 0;
    bool ccFromResult = true;

    // FMOD / FREM の商のバイト (881UM 2.3.2)。特別な値のときは大きさ 0、符号は 2 つの符号の排他的論理和 (資料にない)。
    const bool hasQuot = op == 0x21 || op == 0x25;
    uint32_t quot = (s.neg != d.neg) ? 0x80 : 0;

    // ---- NaN (881UM 4.5.4) ----
    const bool usesDst = dyadic || op == 0x38;
    if (s.kind == Num::NAN_ || (usesDst && d.kind == Num::NAN_)) {
        if (isSnan(src) || (usesDst && isSnan(dst))) c.exc |= EXC_SNAN;
        r = quietNan(usesDst && d.kind == Num::NAN_ ? dst : src);
        if (op == 0x38 || op == 0x3a) {
            // FCMP / FTST は結果を書かず、条件コードは NAN (と符号)。
            ccOut = CC_NAN | (isNeg(r) ? CC_N : 0u);
            if (c.exc & EXC_SNAN) c.eop = src;
            return true;
        }
        if (op >= 0x30 && op <= 0x37) fp_[op & 7] = r;
        fp_[n] = r;
        if (hasQuot) fpsr_ = (fpsr_ & ~0x00ff0000u) | quot << 16;
        if (c.exc & EXC_SNAN) c.eop = src;
        ccOut = ccOf(r);
        return true;
    }

    auto operr = [&]() {
        c.exc |= EXC_OPERR;
        r = defaultNanX();
    };

    switch (op) {
    case 0x00: // FMOVE
        if (s.kind == Num::FIN) r = round(s, f, c);
        else r = s.kind == Num::ZERO ? zeroX(s.neg) : infX(s.neg);
        break;
    case 0x01: // FINT (881UM 4.5 FINT: 今の丸めの方向で整数にする)
    case 0x03: // FINTRZ (0 への丸め)
        if (s.kind == Num::FIN) {
            bool inexact;
            const Num i = roundToInt(s, op == 0x03 ? (uint8_t)RND_Z : c.rnd, inexact);
            if (inexact) c.exc |= EXC_INEX2;
            // 881UM 4.5 FINT / FINTRZ: 整数部を拡張精度の数にして入れる。FPCR の精度では丸めない (例外のバイトで
            // OVFL と UNFL は Cleared)。整数は拡張精度でちょうど表せる。
            r = i.kind == Num::FIN ? round(i, FMT_X, c) : zeroX(s.neg);
        } else {
            r = s.kind == Num::ZERO ? zeroX(s.neg) : infX(s.neg);
        }
        break;
    case 0x04: // FSQRT
        if (s.kind == Num::ZERO) r = zeroX(s.neg);
        else if (s.neg) operr();
        else if (s.kind == Num::INF) r = infX(false);
        else r = round(sqrtFin(s), f, c);
        break;
    case 0x18: // FABS
    case 0x1a: // FNEG
    {
        const bool neg = op == 0x18 ? false : !s.neg;
        if (s.kind == Num::FIN) r = round(withSign(s, neg), f, c);
        else r = s.kind == Num::ZERO ? zeroX(neg) : infX(neg);
        break;
    }
    case 0x1e: // FGETEXP
        if (s.kind == Num::ZERO) r = zeroX(s.neg);
        else if (s.kind == Num::INF) operr();
        else r = round(unpack(fromInt(s.exp)), f, c);
        break;
    case 0x1f: // FGETMAN
        if (s.kind == Num::ZERO) r = zeroX(s.neg);
        else if (s.kind == Num::INF) operr();
        else {
            // PRM の FGETMAN: 結果は [1.0, 2.0) で、符号は元の値のもの。FPCR の精度で丸めると 2.0 になり得るので、
            // 拡張精度のまま入れる (仮数はそのまま表せる。資料は精度で丸めるかを書いていない)。
            Num m = s;
            m.exp = 0;
            r = round(m, FMT_X, c);
        }
        break;
    case 0x20: // FDIV (FPn ÷ ソース)
    case 0x24: // FSGLDIV
    {
        const Fmt& ff = op == 0x24 ? FMT_SGL : f;
        const Num a = op == 0x24 ? truncSgl(d) : d, b = op == 0x24 ? truncSgl(s) : s;
        const bool neg = a.neg != b.neg;
        if (a.kind == Num::ZERO) {
            if (b.kind == Num::ZERO) operr();
            else r = zeroX(neg);
        } else if (a.kind == Num::INF) {
            if (b.kind == Num::INF) operr();
            else r = infX(neg);
        } else if (b.kind == Num::ZERO) {
            c.exc |= EXC_DZ; // 881UM 表 6-3
            r = infX(neg);
        } else if (b.kind == Num::INF) {
            r = zeroX(neg);
        } else {
            r = round(divFin(a, b), ff, c);
        }
        break;
    }
    case 0x23: // FMUL
    case 0x27: // FSGLMUL
    {
        const Fmt& ff = op == 0x27 ? FMT_SGL : f;
        const Num a = op == 0x27 ? truncSgl(d) : d, b = op == 0x27 ? truncSgl(s) : s;
        const bool neg = a.neg != b.neg;
        if ((a.kind == Num::ZERO && b.kind == Num::INF) || (a.kind == Num::INF && b.kind == Num::ZERO)) operr();
        else if (a.kind == Num::INF || b.kind == Num::INF) r = infX(neg);
        else if (a.kind == Num::ZERO || b.kind == Num::ZERO) r = zeroX(neg);
        else r = round(mulFin(a, b), ff, c);
        break;
    }
    case 0x22: // FADD
    case 0x28: // FSUB (FPn - ソース)
    {
        Num b = s;
        if (op == 0x28) b.neg = !b.neg;
        if (d.kind == Num::INF || b.kind == Num::INF) {
            if (d.kind == Num::INF && b.kind == Num::INF && d.neg != b.neg) operr();
            else r = infX(d.kind == Num::INF ? d.neg : b.neg);
        } else if (d.kind == Num::ZERO && b.kind == Num::ZERO) {
            // 881UM 4.5 FADD の表: 同じ符号の 0 はその符号、違えば RM で -0、ほかは +0。
            r = zeroX(d.neg == b.neg ? d.neg : c.rnd == RND_M);
        } else if (d.kind == Num::ZERO) {
            r = round(b, f, c);
        } else if (b.kind == Num::ZERO) {
            r = round(d, f, c);
        } else {
            const Num sum = addFin(d, b, c.rnd);
            r = sum.kind == Num::ZERO ? zeroX(sum.neg) : round(sum, f, c);
        }
        break;
    }
    case 0x21: // FMOD
    case 0x25: // FREM
        if (s.kind == Num::ZERO || d.kind == Num::INF) operr();
        else if (d.kind == Num::ZERO) r = zeroX(d.neg);
        else if (s.kind == Num::INF) r = round(d, f, c); // 881UM 表の注 2: FPn を丸め直す
        else {
            uint32_t q7;
            const Num rem = remFin(d, s, op == 0x21, q7);
            quot |= q7;
            r = rem.kind == Num::ZERO ? zeroX(rem.neg) : round(rem, f, c);
        }
        break;
    case 0x26: // FSCALE (881UM 4.5 FSCALE)
        if (s.kind == Num::INF) operr();
        else if (d.kind != Num::FIN) r = d.kind == Num::ZERO ? zeroX(d.neg) : infX(d.neg);
        else if (s.kind == Num::ZERO) r = round(d, f, c);
        else {
            // ソースは 0 への丸めで整数にする。大きさを 2^20 で止めても結果は変わらない (指数の範囲は ±(16383 + 64) 以内)。
            const int32_t far = 1 << 20;
            int32_t k = 0;
            if (s.exp >= 20) k = far;
            else if (s.exp >= 0) k = (int32_t)(s.mant >> (127 - s.exp));
            if (s.neg) k = -k;
            Num v = d;
            v.exp += k;
            if (s.exp >= 14) {
                // |ソース| が 2^14 以上なら、必ずオーバーフローかアンダーフローになる (同じ節)。実機 (X68030 Compact の
                // MC68882 の実測、2026-12-25) では、足した指数が範囲に入るときも、非正規化数で表せるときも、範囲から
                // 大きく外れた結果になる。例外のオペランドは、足した指数の中間結果から作る (資料にも測定にもない)。
                Num out = v;
                out.exp = s.neg ? -far : far;
                r = round(out, f, c);
                c.eop = wrappedOperand(v, c.rnd, !s.neg);
            } else {
                r = round(v, f, c);
            }
        }
        break;
    case 0x38: // FCMP (881UM 4.5 FCMP の表)
    {
        write = false;
        ccFromResult = false;
        const int cmp = compare(d, s);
        if (cmp == 0) cc = CC_Z | (d.neg ? CC_N : 0u); // 等しいときの N は FPn の符号 (表の 0 と無限大の行から)
        else if (cmp < 0) cc = CC_N;
        break;
    }
    case 0x3a: // FTST
        write = false;
        ccFromResult = false;
        cc = ccOf(src.m == 0 && s.kind == Num::ZERO ? zeroX(s.neg) : src);
        break;
    default:
        if (op >= 0x30 && op <= 0x37) {
            // FSINCOS。コサインを先に入れ、同じレジスタならサインで上書きする (881UM 4.5 FSINCOS)。
            X sn, cs;
            sinCos(src, c, sn, cs);
            fp_[op & 7] = cs;
            r = sn;
            break;
        }
        bool ok;
        const Trans t = transOf(op, ok);
        if (!ok) return false;
        r = transcendental(t, src, c);
        break;
    }

    if (c.exc & (EXC_SNAN | EXC_OPERR | EXC_DZ)) c.eop = src; // 881UM 6.1.2、6.1.3、6.1.6
    if (write) fp_[n] = r;
    if (hasQuot) fpsr_ = (fpsr_ & ~0x00ff0000u) | quot << 16;
    ccOut = ccFromResult ? ccOf(r) : cc;
    return true;
}

void FpuCore::fmovecr(int off, int n, Ctx& c) {
    const X r = romConstant(off & 0x7f, c);
    fp_[n] = r;
    fpsr_ = (fpsr_ & 0x00ff00ffu) | ccOf(r) | (c.exc & 0xff00);
}

void FpuCore::fmovecr882(int off, int n, Ctx& c) {
    bool special;
    const X x = romConstant882(off & 0x3f, c, special);
    // 条件コードは、指数の値によらずこの規則で決まる (N は立たない)
    const uint32_t cc = special ? (x.m << 1 ? CC_NAN : CC_I) : x.m ? 0u : (uint32_t)CC_Z;
    fp_[n] = x;
    fpsr_ = (fpsr_ & 0x00ff00ffu) | cc | (c.exc & 0xff00);
}

} // namespace m68k
