// 浮動小数点の数の表し方、丸め、四則演算、2 進の形との変換。整数だけで計算する。fpu_xfloat.h の先頭の注釈を参照。
#include "m68k/fpu_xfloat.h"

namespace m68k {
namespace fp {

// 881UM 3.6 の表 (Data Format Details) の指数の範囲。拡張精度は指数のフィールド 0 も J = 1 なら正規化数なので、
// 正規化数の最小の指数は -16383 (881UM 6.1.5 の脚注: 拡張精度の最小の指数ではアンダーフローにしない)。
// 非正規化数の最下位の桁は、どの形も emin - (bits - 1)。
const Fmt FMT_X = {64, -16383, 16383, -16383 - 63, 64, -16383 - 63};
const Fmt FMT_S = {24, -126, 127, -126 - 23, 24, -126 - 23};
const Fmt FMT_D = {53, -1022, 1023, -1022 - 52, 53, -1022 - 52};
// 881UM 4.5.5.2: 仮数は単精度の境目で丸め、アンダーフローとオーバーフローは拡張精度のしきい値で調べる。
// アンダーフローのときは、指数が拡張精度の最小 (-16383) になるまで右にずらし、仮数の単精度の境目 (J から 24 ビット目)
// で丸める (6.1.5 の非正規化の手順) ので、最下位の桁は -16383 - 23。アンダーフローやオーバーフローで返す最大値と
// 最小の非正規化数は「拡張精度の仮数の値」(4.5.5.2 の最後の文)。
const Fmt FMT_SGL = {24, -16383, 16383, -16383 - 23, 64, -16383 - 63};

const Fmt& precFmt(const Ctx& c) {
    if (c.prec == PREC_S) return FMT_S;
    if (c.prec == PREC_D) return FMT_D;
    return FMT_X;
}

static inline int clz64(uint64_t v) { return __builtin_clzll(v); }
static inline int clz128(u128 v) {
    const uint64_t hi = (uint64_t)(v >> 64);
    return hi ? clz64(hi) : 64 + clz64((uint64_t)v);
}

X makeX(bool neg, uint16_t biased, uint64_t m) {
    X x;
    x.se = (uint16_t)((neg ? 0x8000 : 0) | (biased & 0x7fff));
    x.m = m;
    return x;
}

// 演算で作る NaN: 仮数は全部 1 (881UM 3.2.5)。符号は + (PRM 1.6.5 と 881UM 3.2.5 は符号を決めていない。資料にない。決めごと)。
X defaultNanX() { return makeX(false, 0x7fff, ~0ull); }

X quietNan(const X& x) {
    X r = x;
    r.m |= 1ull << 62;
    return r;
}

Num unpack(const X& x) {
    Num n;
    n.neg = isNeg(x);
    n.exp = 0;
    n.mant = 0;
    const int e = x.se & 0x7fff;
    if (e == 0x7fff) {
        n.kind = (x.m << 1) ? Num::NAN_ : Num::INF;
        return n;
    }
    if (x.m == 0) {
        // 881UM 3.5.1: 仮数が 0 の正規化していない値は 0 として扱う。
        n.kind = Num::ZERO;
        return n;
    }
    // 値は m × 2^(e - 16383 - 63)。正規化していない値と非正規化数も同じ式 (881UM 3.5.1 の NOTE: 使う前に正規化する)。
    const int lz = clz64(x.m);
    n.kind = Num::FIN;
    n.exp = e - 16383 - lz;
    n.mant = (u128)(x.m << lz) << 64;
    return n;
}

// 仮数 mant (bit127 が 1) と指数 exp を、最下位の桁の指数が lsb になるところで丸める。q は丸めた整数、戻り値は
// 捨てたビットが 0 でなかったか。
static bool roundAt(bool neg, int32_t exp, u128 mant, int32_t lsb, uint8_t rnd, u128& q) {
    const int64_t drop = (int64_t)lsb - (exp - 127); // 捨てる下位のビットの数 (正)
    bool half, rest;
    if (drop > 128) {
        q = 0;
        half = false;
        rest = true;
    } else if (drop == 128) {
        q = 0;
        half = true;
        rest = (mant << 1) != 0;
    } else if (drop <= 0) {
        q = mant; // 来ない (形の桁数は 128 より少ない)
        return false;
    } else {
        q = mant >> drop;
        half = (mant >> (drop - 1)) & 1;
        rest = drop >= 2 && (mant << (129 - drop)) != 0;
    }
    const bool inexact = half || rest;
    bool up = false;
    switch (rnd) {
    case RND_N: up = half && (rest || (q & 1)); break; // 881UM 図 6-3 (偶数への丸め)
    case RND_Z: break;
    case RND_M: up = neg && inexact; break;
    case RND_P: up = !neg && inexact; break;
    }
    if (up) q++;
    return inexact;
}

void roundMant(const Num& v, int bits, uint8_t rnd, uint64_t& q, int32_t& e) {
    u128 r;
    roundAt(v.neg, v.exp, v.mant, v.exp - (bits - 1), rnd, r);
    e = v.exp;
    if (r >> bits) { // 繰り上がり
        r >>= 1;
        e++;
    }
    q = (uint64_t)r << (64 - bits);
}

// 例外のオペランドの指数 (881UM 6.1.4 / 6.1.5 の 2: レジスタが行き先のとき)。intermediate result を拡張精度に
// 丸めた仮数と、バイアスを -$6000 (オーバーフロー) / +$6000 (アンダーフロー) した指数。15 ビットに入らない
// (破滅的なオーバーフロー / アンダーフロー) なら指数は 0。
X wrappedOperand(const Num& v, uint8_t rnd, bool over) {
    const int bias = over ? -0x6000 : 0x6000;
    uint64_t q;
    int32_t e;
    roundMant(v, 64, rnd, q, e);
    int64_t b = (int64_t)e + 0x3fff + bias;
    if (b <= 0 || b > 0x7fff) b = 0;
    return makeX(v.neg, (uint16_t)b, q);
}

X round(const Num& v, const Fmt& f, Ctx& c) {
    if (v.kind == Num::ZERO) return zeroX(v.neg);
    const bool tiny = v.exp < f.emin;
    int32_t lsb = v.exp - (f.bits - 1);
    if (lsb < f.lsbMin) lsb = f.lsbMin;
    u128 q;
    const bool inexact = roundAt(v.neg, v.exp, v.mant, lsb, c.rnd, q);
    if (tiny) {
        // 881UM 6.1.5: EXC の UNFL は小さすぎる結果ができたら立てる (正確でも)。AEXC は UNFL と INEX2 の両方で立つ。
        c.exc |= EXC_UNFL;
        c.eop = wrappedOperand(v, c.rnd, false);
    }
    if (inexact) c.exc |= EXC_INEX2;
    if (q == 0) return zeroX(v.neg);
    if (v.exp < lsb && f.tinyLsb != f.lsbMin) {
        // 全部の桁が右に出て、丸めで最小の非正規化数になった (881UM 6.1.5 の表)。FSGLMUL / FSGLDIV では拡張精度の
        // 最小の非正規化数を返す (4.5.5.2)。
        return makeX(v.neg, 0, 1ull << (f.tinyLsb - (-16383 - 63)));
    }
    const int top = 127 - clz128(q); // 結果の最上位の桁 (lsb からの位置)
    const int32_t e = lsb + top;
    if (e > f.emax) {
        // 881UM 6.1.4 の表。最大値は ovBits の桁が全部 1 で指数が emax のもの。
        c.exc |= EXC_OVFL;
        c.eop = wrappedOperand(v, c.rnd, true);
        bool inf;
        switch (c.rnd) {
        case RND_Z: inf = false; break;
        case RND_M: inf = v.neg; break;
        case RND_P: inf = !v.neg; break;
        default: inf = true; break;
        }
        if (inf) return infX(v.neg);
        const uint64_t mx = f.ovBits >= 64 ? ~0ull : ~0ull << (64 - f.ovBits);
        return makeX(v.neg, (uint16_t)(f.emax + 16383), mx);
    }
    if (e >= -16383) {
        // 正規化数として入れる (単精度・倍精度の非正規化数も、レジスタでは正規化した拡張精度。881UM 6.1.7 の NOTE)。
        const uint64_t m = top == 64 ? 1ull << 63 : (uint64_t)q << (63 - top);
        return makeX(v.neg, (uint16_t)(e + 16383), m);
    }
    // 拡張精度の非正規化数: 指数のフィールドは 0、値は m × 2^(-16383 - 63)。
    return makeX(v.neg, 0, (uint64_t)q << (lsb - (-16383 - 63)));
}

// ---- 正確な計算 ----

static Num fin(bool neg, int32_t exp, u128 mant) {
    Num n;
    n.kind = Num::FIN;
    n.neg = neg;
    n.exp = exp;
    n.mant = mant;
    return n;
}

static Num zeroNum(bool neg) {
    Num n;
    n.kind = Num::ZERO;
    n.neg = neg;
    n.exp = 0;
    n.mant = 0;
    return n;
}

// 右に s ビットずらし、捨てたビットを bit0 に OR する (sticky)。
static u128 shiftSticky(u128 m, int64_t s) {
    if (s <= 0) return m;
    if (s >= 128) return m ? 1 : 0;
    const u128 lost = m << (128 - s);
    return (m >> s) | (lost ? 1 : 0);
}

// 正規化する (bit127 を 1 に)。
static Num normalized(bool neg, int32_t exp, u128 m) {
    if (m == 0) return zeroNum(neg);
    const int lz = clz128(m);
    return fin(neg, exp - lz, m << lz);
}

Num addFin(const Num& a, const Num& b, uint8_t rnd) {
    // 大きいほうを x にする。
    const Num* x = &a;
    const Num* y = &b;
    if (y->exp > x->exp || (y->exp == x->exp && y->mant > x->mant)) {
        x = &b;
        y = &a;
    }
    // 1 ビット右に寄せて、桁上がりの場所を空ける。
    const u128 xm = x->mant >> 1 | (x->mant & 1);
    const u128 ym = shiftSticky(y->mant, (int64_t)x->exp - y->exp + 1);
    if (x->neg == y->neg) return normalized(x->neg, x->exp + 1, xm + ym);
    const u128 d = xm - ym;
    // ちょうど 0 になったときの符号: RM なら -0、ほかは +0 (IEEE 754 6.3、881UM 4.5 の FADD の表)。
    if (d == 0) return zeroNum(rnd == RND_M);
    return normalized(x->neg, x->exp + 1, d);
}

Num mulFin(const Num& a, const Num& b) {
    const bool neg = a.neg != b.neg;
    const uint64_t ah = (uint64_t)(a.mant >> 64), al = (uint64_t)a.mant;
    const uint64_t bh = (uint64_t)(b.mant >> 64), bl = (uint64_t)b.mant;
    u128 hi = (u128)ah * bh;
    if (al == 0 && bl == 0) {
        // 64 ビットどうし (レジスタの値どうし) は 128 ビットに正確に入る。積は [2^126, 2^128)。
        return normalized(neg, a.exp + b.exp + 1, hi);
    }
    // 256 ビットの積の上位 128 ビットと sticky。
    const u128 m1 = (u128)ah * bl, m2 = (u128)al * bh, lo = (u128)al * bl;
    const u128 mid = (m1 & ~0ull) + (m2 & ~0ull) + (lo >> 64);
    const bool sticky = ((uint64_t)mid) != 0 || ((uint64_t)lo) != 0;
    hi += (m1 >> 64) + (m2 >> 64) + (mid >> 64);
    return normalized(neg, a.exp + b.exp + 1, hi | (sticky ? 1 : 0));
}

Num divFin(const Num& a, const Num& b) {
    // 仮数は 64 ビット以下。A / B を 128 ビット求め、余りを sticky にする。
    const uint64_t am = (uint64_t)(a.mant >> 64), bm = (uint64_t)(b.mant >> 64);
    const u128 n1 = (u128)am << 64;
    const u128 q1 = n1 / bm;             // [2^63, 2^65)
    const uint64_t r1 = (uint64_t)(n1 - q1 * bm);
    const u128 n2 = (u128)r1 << 64;
    const uint64_t q2 = (uint64_t)(n2 / bm);
    const uint64_t r2 = (uint64_t)(n2 - (u128)q2 * bm);
    // 商は q1 × 2^64 + q2 (129 ビットになることがある)。
    int32_t exp = a.exp - b.exp;
    u128 m;
    if (q1 >> 64) {
        // q1 は 65 ビット。q1 の bit64 が bit127 に来るよう 1 ビット右に寄せる。m / 2^127 = am / bm。
        m = ((q1 << 63) | (q2 >> 1)) | ((q2 & 1) || r2 ? 1 : 0);
        return fin(a.neg != b.neg, exp, m);
    }
    m = (q1 << 64) | q2;
    // q1 は [2^63, 2^64): bit127 が 1。m / 2^127 = 2 am / bm なので指数は 1 小さい。
    return fin(a.neg != b.neg, exp - 1, m | (r2 ? 1 : 0));
}

// 128 ビットの整数 n の平方根の整数部 (切り捨て)。n は [2^126, 2^128)。結果は 64 ビット。
// 方法: 逆平方根 1/√a のニュートン法 y ← y (3 - a y²) / 2 (数値計算の教科書の方法) で 60 ビットほどの近似を作り、
// 最後に整数で r² ≤ n < (r + 1)² になるまで直す。直しは近似の誤差の分だけ回る (数回)。
static uint64_t isqrt128(u128 n) {
    // a = n / 2^126 は [1, 4)。初めの近似は a の上位 16 ビットから 64 ビットの平方根を 2 分法で (表を使わない)。
    // 2 分法: r0 = floor(sqrt(n >> 64)) を 32 回の比較で求める。n >> 64 は [2^62, 2^64) なので r0 は 32 ビット。
    const uint64_t t = (uint64_t)(n >> 64);
    uint64_t r0 = 0;
    for (int bit = 31; bit >= 0; bit--) {
        const uint64_t c = r0 | (1ull << bit);
        if (c * c <= t) r0 = c;
    }
    // r0 × 2^32 は √n の 32 ビットの近似 (誤差は 2^32 より小さい)。ニュートン法 1 回 (n / r を 128 ÷ 64) で 64 ビットに。
    uint64_t r = r0 << 32;
    if (r == 0) r = 1ull << 63;
    // r ≥ 2^63 なので n / r < 2^65。
    const u128 qn = n / r;
    u128 s = ((u128)r + qn) >> 1;
    if (s >> 64) s = ~0ull;
    r = (uint64_t)s;
    // 仕上げ: r² ≤ n < (r + 1)²。
    while ((u128)r * r > n) r--;
    while (r != ~0ull && (u128)(r + 1) * (r + 1) <= n) r++;
    return r;
}

Num sqrtFin(const Num& a) {
    // a = m × 2^(e - 63) (m は 64 ビット)。指数を偶数にそろえて N = m × 2^64 または m × 2^63 の平方根を取る。
    const uint64_t m = (uint64_t)(a.mant >> 64);
    int32_t e = a.exp;
    u128 n;
    int32_t re;
    if (e & 1) {
        // a = (m × 2^64) × 2^(e - 127)。e - 127 は偶数。√a = √(m 2^64) × 2^((e - 127) / 2)。
        n = (u128)m << 64;
        re = (e - 127) / 2;
    } else {
        n = (u128)m << 63;
        re = (e - 126) / 2;
    }
    // e - 127 / e - 126 は偶数で、負のときも / 2 は正確。
    const uint64_t r = isqrt128(n);
    const u128 rem = n - (u128)r * r;
    // 丸めの情報: rem > r なら √n > r + 1/2 (rem は整数なので rem ≥ r + 1 > r + 1/4)。rem ≤ r なら √n < r + 1/2。
    // ちょうど r + 1/2 にはならない。
    u128 mant = (u128)r << 64;
    if (rem > r) mant |= (u128)1 << 63 | 1;
    else if (rem) mant |= 1;
    // √a = r × 2^re = (mant / 2^64) × 2^re。r は [2^63, 2^64) なので最上位の桁の指数は 63 + re。
    return fin(false, 63 + re, mant);
}

Num roundToInt(const Num& a, uint8_t rnd, bool& inexact) {
    inexact = false;
    if (a.kind != Num::FIN) return a;
    if (a.exp >= 127) return a; // 小数部がない
    u128 q;
    inexact = roundAt(a.neg, a.exp, a.mant, 0, rnd, q);
    if (q == 0) return zeroNum(a.neg);
    return normalized(a.neg, 127, q);
}

Num remFin(const Num& a, const Num& b, bool trunc, uint32_t& q7) {
    // 仮数は 64 ビット以下 (レジスタの値)。a = am × 2^(ea), b = bm × 2^(eb) (am, bm は 64 ビットの整数、ea, eb は
    // 最下位の桁の指数)。商 n と余り r = a - n b を整数で正確に求める。
    const uint64_t am = (uint64_t)(a.mant >> 64), bm = (uint64_t)(b.mant >> 64);
    const int64_t d = (int64_t)a.exp - b.exp; // 最上位の桁の指数の差 = 最下位の桁の指数の差
    uint64_t r;
    uint32_t q = 0; // 商の下位 8 ビット (下位 7 ビットと、偶奇)
    if (d < 0) {
        // |a| < |b|: 切り捨ての商は 0、余りは a。
        r = 0;
    } else {
        // am × 2^d を bm で割る。64 ビットずつ進める。
        uint64_t rr = am >= bm ? am - bm : am;
        q = am >= bm ? 1 : 0;
        int64_t left = d;
        while (left > 0) {
            const int k = left > 63 ? 63 : (int)left;
            const u128 t = (u128)rr << k;
            const u128 qq = t / bm;
            rr = (uint64_t)(t - qq * bm);
            // 商の下位 8 ビットだけを残す。k は 63 まで (64 ビットのシフトは k < 64 で定義されている)。
            q = (uint32_t)((((uint64_t)q << k) | (uint64_t)qq) & 0xff);
            left -= k;
        }
        r = rr;
    }
    // 余りの値: d ≥ 0 なら r × 2^(eb 側の最下位)。d < 0 なら a そのもの。
    bool neg = a.neg;
    Num res;
    if (d < 0) {
        res = a;
        if (!trunc) {
            // FREM (最も近い整数の商): |a| > |b| / 2 なら商は 1 で、余りは a - sign × b。
            // d == -1 のときだけ起こりうる (d ≤ -2 なら |a| < |b| / 2)。
            if (d == -1) {
                // 2^(a.exp - 63) を単位にすると |a| = am、|b| = 2 bm。|a| > |b| / 2 は am > bm。ちょうど半分
                // (am == bm) なら商 0 と 1 の真ん中で、偶数の 0 を選ぶ。
                if (am > bm) {
                    const u128 diff = ((u128)bm << 1) - am; // |b| - |a| (符号は a の逆)
                    res = normalized(!a.neg, (int32_t)(a.exp - 63 + 127), diff);
                    q = 1;
                }
            }
        }
        q7 = q & 0x7f;
        return res;
    }
    if (!trunc) {
        // FREM: r > bm / 2、または r == bm / 2 で商が奇数なら、商を 1 増やし余りを r - bm にする。
        const u128 r2 = (u128)r << 1;
        if (r2 > bm || (r2 == bm && (q & 1))) {
            r = bm - r;
            neg = !neg;
            q++;
        }
    }
    q7 = q & 0x7f;
    // 値 = r × 2^(eb)、eb = b.exp - 63。
    if (r == 0) return zeroNum(a.neg); // 余りが 0 のときは被除数の符号 (IEEE 754 5.3.1)
    return normalized(neg, (int32_t)(b.exp - 63 + 127), (u128)r);
}

int compare(const Num& a, const Num& b) {
    auto sgn = [](const Num& n) { return n.kind == Num::ZERO ? 0 : (n.neg ? -1 : 1); };
    const int sa = sgn(a), sb = sgn(b);
    if (sa != sb) return sa < sb ? -1 : 1;
    if (sa == 0) return 0;
    int mag; // |a| と |b| の比較
    if (a.kind == Num::INF || b.kind == Num::INF) {
        mag = (a.kind == Num::INF) - (b.kind == Num::INF);
    } else if (a.exp != b.exp) {
        mag = a.exp < b.exp ? -1 : 1;
    } else {
        mag = a.mant < b.mant ? -1 : (a.mant > b.mant ? 1 : 0);
    }
    return sa < 0 ? -mag : mag;
}

// ---- 2 進の形との変換 (881UM 3.5、PRM 1.6 の単精度・倍精度の形) ----

X fromInt(int32_t v) {
    if (v == 0) return zeroX(false);
    const bool neg = v < 0;
    const uint64_t a = neg ? (uint64_t)(-(int64_t)v) : (uint64_t)v;
    const int lz = clz64(a);
    return makeX(neg, (uint16_t)(16383 + 63 - lz), a << lz);
}

// 単精度・倍精度を拡張精度にする。値は変わらない (精度が広いので正確)。NaN は仮数を上に詰めて移し、SNaN なら
// SNAN を立てる (881UM 4.5.4、3.5.1)。静かな NaN に直すのは演算の側 (FpuCore::arithWith)。例外のオペランドには、直す前の
// ソースが要る (881UM 6.1.2、060UM 6.6.2.2)。
static X fromBinary(bool neg, uint32_t e, uint64_t frac, int fracBits, int bias, int emaxField, Ctx& c) {
    if (e == (uint32_t)emaxField) {
        if (frac == 0) return infX(neg);
        const X r = makeX(neg, 0x7fff, (1ull << 63) | (frac << (63 - fracBits)));
        if (isSnan(r)) c.exc |= EXC_SNAN;
        return r;
    }
    if (e == 0 && frac == 0) return zeroX(neg);
    uint64_t m;
    int32_t ex; // 最上位の桁の指数
    if (e == 0) {
        // 非正規化数: 0.frac × 2^(1 - bias)
        const int lz = clz64(frac);
        m = frac << lz;
        ex = (1 - bias) - fracBits + (63 - lz);
    } else {
        m = (1ull << 63) | (frac << (63 - fracBits));
        ex = (int32_t)e - bias;
    }
    return makeX(neg, (uint16_t)(ex + 16383), m);
}

X fromSingle(uint32_t w, Ctx& c) {
    return fromBinary(w >> 31, w >> 23 & 0xff, w & 0x7fffff, 23, 127, 0xff, c);
}

X fromDouble(uint64_t w, Ctx& c) {
    return fromBinary(w >> 63, (uint32_t)(w >> 52 & 0x7ff), w & 0xfffffffffffffull, 52, 1023, 0x7ff, c);
}

X fromExtended(uint16_t se, uint64_t m, Ctx& c) {
    // メモリの拡張精度はそのままレジスタに入る形。SNaN は SNAN だけを立て、そのまま返す (fromBinary と同じ)。
    // 正規化していない値は、演算の前に正規化する (881UM 3.5.1)。ここでは値を変えずにそのまま返し、
    // 演算の側 (unpack) で正規化する。
    const X x{se, m};
    if (isSnan(x)) c.exc |= EXC_SNAN;
    return x;
}

// メモリに書く形の例外のオペランド (881UM 6.1.4 / 6.1.5 の 1: 仮数は行き先の精度に丸め、指数はふつうのバイアス)。
static X memEop(const Num& v, int bits, uint8_t rnd) {
    uint64_t q;
    int32_t e;
    roundMant(v, bits, rnd, q, e);
    int64_t b = (int64_t)e + 0x3fff;
    if (b <= 0 || b > 0x7fff) b = 0;
    return makeX(v.neg, (uint16_t)b, q);
}

// 拡張精度の値 x を、単精度・倍精度の形に丸めて詰める。
static uint64_t toBinary(const X& x, const Fmt& f, int fracBits, int bias, Ctx& c) {
    const uint64_t sign = (uint64_t)isNeg(x) << (fracBits + (bias == 127 ? 8 : 11));
    const uint64_t emaxField = bias == 127 ? 0xff : 0x7ff;
    const Num v = unpack(x);
    switch (v.kind) {
    case Num::ZERO: return sign;
    case Num::INF: return sign | emaxField << fracBits;
    case Num::NAN_: {
        // 881UM 4.5.4 / 060UM 6.6.2.1: SNaN なら bit62 を 1 にし、上位から切り詰めて移す。
        uint64_t m = x.m;
        if (!(m >> 62 & 1)) {
            c.exc |= EXC_SNAN;
            m |= 1ull << 62;
        }
        return sign | emaxField << fracBits | ((m << 1) >> (64 - fracBits));
    }
    default: break;
    }
    Ctx t = c;
    t.exc = 0;
    const X r = round(v, f, t);
    c.exc |= t.exc & (EXC_UNFL | EXC_OVFL | EXC_INEX2);
    if (t.exc & (EXC_UNFL | EXC_OVFL)) c.eop = memEop(v, f.bits, c.rnd);
    if (isInf(r)) return sign | emaxField << fracBits;
    if (isZero(r)) return sign;
    // r は正規化した拡張精度 (round() は単精度・倍精度の範囲の値を正規化して返す)。
    const int32_t e = (r.se & 0x7fff) - 16383;
    if (e >= f.emin) {
        return sign | (uint64_t)(e + bias) << fracBits | ((r.m << 1) >> (64 - fracBits));
    }
    // 非正規化数: 0.frac × 2^(emin)。
    const int sh = (63 - fracBits) + (f.emin - e);
    return sign | (r.m >> sh);
}

uint32_t toSingle(const X& x, Ctx& c) { return (uint32_t)toBinary(x, FMT_S, 23, 127, c); }
uint64_t toDouble(const X& x, Ctx& c) { return toBinary(x, FMT_D, 52, 1023, c); }

X toExtended(const X& x, Ctx& c) {
    // FMOVE.X FPn,<ea>: 拡張精度に丸める (精度の設定は使わない。881UM 4.5 FMOVE の Register-to-Memory)。
    const Num v = unpack(x);
    if (v.kind == Num::NAN_) {
        if (isSnan(x)) {
            c.exc |= EXC_SNAN;
            return quietNan(x);
        }
        return x;
    }
    if (v.kind != Num::FIN) return x.m == 0 && v.kind == Num::ZERO ? zeroX(v.neg) : x;
    Ctx t = c;
    t.exc = 0;
    const X r = round(v, FMT_X, t);
    c.exc |= t.exc & (EXC_UNFL | EXC_OVFL | EXC_INEX2);
    if (t.exc & (EXC_UNFL | EXC_OVFL)) c.eop = memEop(v, 64, c.rnd);
    return r;
}

int32_t toInteger(const X& x, int bits, Ctx& c) {
    // 881UM 4.5 FMOVE (Register-to-Memory、<fmt> が B / W / L): 丸めの方向で整数に丸め、入らなければ OPERR と
    // 060UM 6.6.3.1 の値 (いちばん大きい正 / 負の整数)。無限大も OPERR。NaN は仮数の上位のビット (060UM 6.6.2.1、
    // 6.6.3.1。881UM には値が書いていないので 060UM に合わせる)。静かな NaN は OPERR (881UM 表 6-2、060UM 表 6-12:
    // 「FMOVE to B, W, or L: Integer Overflow, Source is Non-Signaling NAN, or ±infinity」)。SNaN は SNAN。
    const int64_t maxv = (1ll << (bits - 1)) - 1, minv = -(1ll << (bits - 1));
    const Num v = unpack(x);
    switch (v.kind) {
    case Num::ZERO: return 0;
    case Num::NAN_: {
        uint64_t m = x.m;
        if (!(m >> 62 & 1)) {
            c.exc |= EXC_SNAN;
            m |= 1ull << 62;
        } else {
            c.exc |= EXC_OPERR;
        }
        return (int32_t)(m >> (64 - bits));
    }
    case Num::INF:
        c.exc |= EXC_OPERR;
        return (int32_t)(v.neg ? minv : maxv);
    default: break;
    }
    bool inexact;
    const Num r = roundToInt(v, c.rnd, inexact);
    // 881UM 6.1.5: B / W / L への変換は 0 にアンダーフローしてもアンダーフローにしない。
    if (r.kind == Num::ZERO) {
        if (inexact) c.exc |= EXC_INEX2;
        return 0;
    }
    // r は整数。|r| < 2^(r.exp + 1)。
    if (r.exp >= bits) {
        c.exc |= EXC_OPERR;
        return (int32_t)(v.neg ? minv : maxv);
    }
    const uint64_t mag = (uint64_t)(r.mant >> (127 - r.exp));
    const int64_t s = v.neg ? -(int64_t)mag : (int64_t)mag;
    if (s > maxv || s < minv) {
        c.exc |= EXC_OPERR;
        return (int32_t)(v.neg ? minv : maxv);
    }
    if (inexact) c.exc |= EXC_INEX2;
    return (int32_t)s;
}

} // namespace fp
} // namespace m68k
