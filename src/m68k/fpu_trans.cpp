// 超越関数と FMOVECR の定数 (#627)。整数だけで計算する。
//
// 計算は「広い数」(Num をそのまま使う: 128 ビットの仮数、32 ビットの指数) で行い、最後に round() で 1 回だけ
// 丸める。1 回の演算の誤差は仮数の最下位 (相対 2^-127) の数倍で、関数ごとの演算の数は数十なので、丸める前の相対
// 誤差は 2^-110 より小さい (関数ごとの見積もりは各関数の注釈)。881UM 4.3.2 は誤差の上限を倍精度の 1 ulp
// (拡張精度の 4096 ulp)、典型を拡張精度の 64 ulp としているので、それより十分小さい。
//
// 方法は数値計算の教科書のもの (引数の縮小 + テイラー級数 / atanh 級数)。定数は tools/gen_fpu_tables.py が整数で
// 求めたもの (fpu_tables.inc)。
//
// INEX2: 881UM 6.1.7 のとおり、丸めた結果が本当の値と違うときだけ立てる。結果が有理数でちょうど表せるのは、
// ln(1)、log2(2^k)、log10(10^k)、2^n、10^n (n は整数)、acos(1) で、これらは正確に計算して丸める (finishExact)。ほかの
// 0 でない入力の結果は無理数なので (Lindemann の定理など)、計算した値の最下位のビットを 1 にして、丸めで必ず
// INEX2 が立つようにする (finish)。
//
// 結果が入力 x (や 1) にとても近いとき: W の計算の誤差 (2^-110 ほど) より差が小さいと、丸めの方向 (RZ / RM / RP)
// で正しい側に動かない。そこで、差の相対的な大きさが 2^-66 より小さい範囲では、近い値 (x か 1) に「わずかに大きい」
// かを表すように、128 ビットの仮数の最下位を動かした値を使う (nudge)。2^-66 より小さければ、拡張精度の
// 1 ulp の半分 (2 の累乗のすぐ下では 2^-65) より小さいので、丸めの結果は差の大きさによらない。差の向きは
// テイラー級数の 2 項目の符号から決まる (sin x < x、tan x > x、sinh x > x、tanh x < x、asin x > x、atan x < x、
// atanh x > x (いずれも x > 0 で、奇関数なので絶対値で)、cos x < 1、cosh x > 1、e^x と 2^x と 10^x は x の符号で 1 の
// 上か下、e^x - 1 = x + x^2/2、ln(1 + x) = x - x^2/2)。
// 範囲: 奇関数と cos、cosh は 2 項目が x^2/3 以下なので |x| < 2^-34。e^x - 1、ln(1 + x) は x/2 なので |x| < 2^-67。
// e^x、2^x、10^x は 1 との差が |x| ln(10) 以下なので |x| < 2^-69。
#include "m68k/fpu_xfloat.h"

namespace m68k {
namespace fp {

namespace {

struct WK {
    uint64_t hi, lo;
    int32_t exp;
};

#include "m68k/fpu_tables.inc"

Num W(const WK& k, bool neg = false) {
    Num n;
    n.kind = Num::FIN;
    n.neg = neg;
    n.exp = k.exp;
    n.mant = (u128)k.hi << 64 | k.lo;
    return n;
}

Num wzero() {
    Num n;
    n.kind = Num::ZERO;
    n.neg = false;
    n.exp = 0;
    n.mant = 0;
    return n;
}

Num wone() {
    Num n;
    n.kind = Num::FIN;
    n.neg = false;
    n.exp = 0;
    n.mant = (u128)1 << 127;
    return n;
}

Num wint(int64_t v) {
    if (v == 0) return wzero();
    Num n;
    n.kind = Num::FIN;
    n.neg = v < 0;
    const uint64_t a = n.neg ? (uint64_t)(-v) : (uint64_t)v;
    const int lz = __builtin_clzll(a);
    n.exp = 63 - lz;
    n.mant = (u128)(a << lz) << 64;
    return n;
}

Num wneg(Num a) {
    a.neg = !a.neg;
    return a;
}

Num signedOne(bool neg) {
    Num n = wone();
    n.neg = neg;
    return n;
}

Num wabs(Num a) {
    a.neg = false;
    return a;
}

Num wscale(Num a, int32_t k) {
    if (a.kind == Num::FIN) a.exp += k;
    return a;
}

Num wadd(const Num& a, const Num& b) {
    if (a.kind == Num::ZERO) return b;
    if (b.kind == Num::ZERO) return a;
    Num r = addFin(a, b, RND_N);
    if (r.kind == Num::ZERO) r.neg = false;
    return r;
}

Num wsub(const Num& a, const Num& b) { return wadd(a, wneg(b)); }

Num wmul(const Num& a, const Num& b) {
    if (a.kind == Num::ZERO || b.kind == Num::ZERO) return wzero();
    return mulFin(a, b);
}

int clz128(u128 v) {
    const uint64_t hi = (uint64_t)(v >> 64);
    if (!v) return 128; // 呼ぶ側では起こらないが、__builtin_clzll(0) を避ける
    return hi ? __builtin_clzll(hi) : 64 + __builtin_clzll((uint64_t)v);
}

// 1/b。64 ビットの近似からニュートン法 y ← y + y (1 - b y) を 2 回。1 回目で約 2^-124、2 回目で最下位の数単位に
// なる (誤差は 1 回ごとにほぼ 2 乗になる)。
Num wrecip(const Num& b) {
    // b = B × 2^e、B = mant / 2^127 は [1, 2)。1/b = (1/B) × 2^-e。
    const uint64_t bh = (uint64_t)(b.mant >> 64); // B × 2^63 (切り捨て)
    // y0 = 2^126 / (bh + 1) は 1/B × 2^63 を少し下から近似する (相対 2^-62 ほど)。
    const uint64_t y0 = (uint64_t)(((u128)1 << 126) / ((u128)bh + 1));
    Num y;
    y.kind = Num::FIN;
    y.neg = false;
    const int lz = __builtin_clzll(y0);
    y.mant = (u128)(y0 << lz) << 64;
    y.exp = (63 - lz) - 63; // y0 / 2^63
    Num bb = b;
    bb.neg = false;
    bb.exp = 0; // B
    for (int i = 0; i < 2; i++) {
        const Num e = wsub(wone(), wmul(bb, y)); // 1 - B y (小さい)
        y = wadd(y, wmul(y, e));
    }
    y.neg = b.neg;
    y.exp -= b.exp;
    return y;
}

Num wdiv(const Num& a, const Num& b) {
    if (a.kind == Num::ZERO) return a;
    return wmul(a, wrecip(b));
}

// √a (a > 0)。sqrtFin で 64 ビットの近似を作り、ニュートン法 s ← (s + a / s) / 2 を 1 回 (誤差は約 2^-126)。
Num wsqrt(const Num& a) {
    if (a.kind == Num::ZERO) return a;
    Num top = a;
    top.mant &= ~(u128)0 << 64;
    Num s = sqrtFin(top);
    s.mant &= ~(u128)0 << 64;
    s = wscale(wadd(s, wdiv(a, s)), -1);
    return s;
}

// x を整数に丸める (最も近い整数、偶数)。|x| < 2^62 のときだけ。
int64_t wround(const Num& x) {
    if (x.kind == Num::ZERO || x.exp < -1) return 0;
    bool inexact;
    const Num r = roundToInt(x, RND_N, inexact);
    if (r.kind == Num::ZERO) return 0;
    const int64_t v = (int64_t)(r.mant >> (127 - r.exp));
    return r.neg ? -v : v;
}

// ---- 指数 ----

// expm1(r) = e^r - 1 (|r| ≤ ln2/128 ≈ 2^-7.5)。r^14/14! < 2^-105 × 2^-36 なので 13 次までで相対 2^-125 より小さい
// (r^k/k! の比で見て、14 次の項は 1 次の項の 2^-(13 × 7.5 + log2 14!) ≈ 2^-134 倍)。
Num expm1Small(const Num& r) {
    if (r.kind == Num::ZERO) return r;
    // e^r - 1 = r (1 + r/2! ... ) = r × Σ_{k=0}^{12} r^k / (k+1)!
    Num s = W(K_INV_FACT[13]);
    for (int k = 12; k >= 1; k--) s = wadd(wmul(s, r), W(K_INV_FACT[k]));
    return wmul(s, r);
}

// 指数の計算の途中の形: 値 = 2^k × T[j] × (1 + E)。
struct ExpParts {
    int64_t n; // 64 k + j
    Num E;
    bool huge; // |n| が大きすぎる (結果は確実にあふれる)
};

const int64_t EXP_LIMIT = (int64_t)1 << 27; // n の大きさの上限 (2^21 × 64)。これを超えたら 2^(±2^21) にする

// e^x: x × 64/ln2 に最も近い整数 n、r = x - n ln2/64 (Cody と Waite: ln2/64 を 96 ビットの HI と残りの LO に分け、
// n × HI は正確)。|r| ≤ ln2/128。誤差: n × LO の項と r の丸めで相対 2^-125 ほど。
ExpParts expParts(const Num& x) {
    ExpParts p;
    p.huge = false;
    const Num t = wscale(wmul(x, W(K_LOG2E)), 6);
    if (t.kind == Num::FIN && t.exp >= 27) {
        p.huge = true;
        p.n = x.neg ? -EXP_LIMIT : EXP_LIMIT;
        p.E = wzero();
        return p;
    }
    p.n = wround(t);
    const Num nn = wint(p.n);
    Num r = wsub(x, wscale(wmul(nn, W(K_LN2_HI)), -6));
    r = wsub(r, wscale(wmul(nn, W(K_LN2_LO)), -6));
    p.E = expm1Small(r);
    return p;
}

// 2^x: n は 64 x に最も近い整数、f = x - n/64 は正確、r = f ln2。
ExpParts exp2Parts(const Num& x) {
    ExpParts p;
    p.huge = false;
    if (x.kind == Num::FIN && x.exp >= 21) {
        p.huge = true;
        p.n = x.neg ? -EXP_LIMIT : EXP_LIMIT;
        p.E = wzero();
        return p;
    }
    p.n = wround(wscale(x, 6));
    const Num f = wsub(x, wscale(wint(p.n), -6));
    p.E = expm1Small(wmul(f, W(K_LN2)));
    return p;
}

// 10^x: n は 64 x log2(10) に最も近い整数、r = (x - n log10(2)/64) ln10 (log10(2)/64 を HI と LO に分ける)。
ExpParts exp10Parts(const Num& x) {
    ExpParts p;
    p.huge = false;
    const Num t = wscale(wmul(x, W(K_LOG2_10)), 6);
    if (t.kind == Num::FIN && t.exp >= 27) {
        p.huge = true;
        p.n = x.neg ? -EXP_LIMIT : EXP_LIMIT;
        p.E = wzero();
        return p;
    }
    p.n = wround(t);
    const Num nn = wint(p.n);
    Num f = wsub(x, wscale(wmul(nn, W(K_LOG10_2_HI)), -6));
    f = wsub(f, wscale(wmul(nn, W(K_LOG10_2_LO)), -6));
    p.E = expm1Small(wmul(f, W(K_LN10)));
    return p;
}

// 2^k × T[j] × (1 + E)。
Num expValue(const ExpParts& p) {
    const int64_t k = p.n >> 6; // 床関数 (算術シフト)
    const int j = (int)(p.n & 63);
    if (p.huge) {
        Num r = wone();
        r.exp = (int32_t)(p.n >> 6);
        return r;
    }
    const Num t = W(K_EXP2_64[j]);
    Num r = wadd(t, wmul(t, p.E));
    r.exp += (int32_t)k;
    return r;
}

// e^x - 1 などの「- 1」: n == 0 なら E そのもの (打ち消しがない)。
Num expm1Value(const ExpParts& p) {
    if (p.n == 0) return p.E;
    return wsub(expValue(p), wone());
}

// ---- 対数 ----

// 2 atanh(s) = 2 (s + s^3/3 + s^5/5 + ...) (|s| ≤ (√2 - 1)/(√2 + 1) ≈ 2^-2.54)。s^(2n)/(2n+1) が 2^-125 より小さく
// なるのは n = 25 くらいなので 26 項 (n = 0..25)。
Num atanhSeries2(const Num& s) {
    if (s.kind == Num::ZERO) return s;
    const Num s2 = wmul(s, s);
    Num acc = W(K_INV_ODD[25]);
    for (int k = 24; k >= 0; k--) acc = wadd(wmul(acc, s2), W(K_INV_ODD[k]));
    return wscale(wmul(acc, s), 1);
}

// ln x を k ln2 + ln m に分ける (x = 2^k m、m は [√2/2, √2))。
void logParts(const Num& x, int32_t& k, Num& lnm) {
    Num m = x;
    k = x.exp;
    m.exp = 0;
    m.neg = false;
    if (m.mant > ((u128)K_SQRT2.hi << 64 | K_SQRT2.lo)) {
        m.exp = -1;
        k++;
    }
    // s = (m - 1)/(m + 1): m - 1 は正確 (m の仮数の桁は 128 ビット以内で、1 とそろえても桁は足りる)。
    const Num s = wdiv(wsub(m, wone()), wadd(m, wone()));
    lnm = atanhSeries2(s);
}

Num wln(const Num& x) {
    int32_t k;
    Num lnm;
    logParts(x, k, lnm);
    if (k == 0) return lnm;
    const Num kk = wint(k);
    // k ln2 = k HI + k LO (k HI は正確)。
    return wadd(wadd(wmul(kk, W(K_LN2_HI)), wmul(kk, W(K_LN2_LO))), lnm);
}

// ln(1 + x) (x > -1)。|x| < 1/4 なら s = x / (2 + x) で 2 atanh(s) (1 + x を作らないので打ち消しがない)。
Num wln1p(const Num& x) {
    if (x.kind == Num::ZERO) return x;
    if (x.exp < -2) return atanhSeries2(wdiv(x, wadd(wint(2), x)));
    return wln(wadd(wone(), x));
}

// ---- 三角関数 ----

// atan(t) の級数 (|t| ≤ 1/32): t - t^3/3 + t^5/5 ...。t^(2n)/(2n+1) < 2^-125 は n ≥ 13 なので 14 項。
Num atanSeries(const Num& t) {
    if (t.kind == Num::ZERO) return t;
    const Num t2 = wneg(wmul(t, t));
    Num acc = W(K_INV_ODD[13]);
    for (int k = 12; k >= 0; k--) acc = wadd(wmul(acc, t2), W(K_INV_ODD[k]));
    return wmul(acc, t);
}

// atan(x) (x は有限)。|x| > 1 なら π/2 - atan(1/|x|)。|x| ≤ 1 なら c = k/16 (k は 16|x| に最も近い整数) と
// t = (|x| - c) / (1 + |x| c) で atan(c) + atan(t) (|t| ≤ 1/32)。
Num watan(const Num& x) {
    if (x.kind == Num::ZERO) return x;
    Num a = wabs(x);
    bool inv = false;
    if (a.exp >= 0 && !(a.exp == 0 && a.mant == (u128)1 << 127)) {
        a = wrecip(a);
        inv = true;
    }
    const int64_t k = wround(wscale(a, 4));
    Num r;
    if (k == 0) {
        r = atanSeries(a);
    } else {
        const Num c = wscale(wint(k), -4);
        const Num t = wdiv(wsub(a, c), wadd(wone(), wmul(a, c)));
        r = wadd(W(K_ATAN16[k]), atanSeries(t));
    }
    if (inv) r = wsub(W(K_PI_2), r);
    r.neg = x.neg;
    return r;
}

// sin と cos の級数 (|r| ≤ π/4)。sin: r^(2n+1)/(2n+1)! の比が 2^-125 より小さくなるのは 2n+1 = 33 くらいなので
// 33 次まで。cos も 34 次まで。
Num sinSeries(const Num& r) {
    if (r.kind == Num::ZERO) return r;
    const Num r2 = wneg(wmul(r, r));
    Num acc = W(K_INV_FACT[33]);
    for (int k = 31; k >= 1; k -= 2) acc = wadd(wmul(acc, r2), W(K_INV_FACT[k]));
    return wmul(acc, r);
}

Num cosSeries(const Num& r) {
    if (r.kind == Num::ZERO) return wone();
    const Num r2 = wneg(wmul(r, r));
    Num acc = W(K_INV_FACT[34]);
    for (int k = 32; k >= 0; k -= 2) acc = wadd(wmul(acc, r2), W(K_INV_FACT[k]));
    return acc;
}

// |x| を π/2 の倍数で縮める (Payne と Hanek の方法)。y = |x| × 2/π を、2/π のビットの必要な窓だけと掛けて
// 求め、q = y に最も近い整数 (の下位 2 ビット)、r = (y - q) × π/2 (|r| ≤ π/4)。
//
// |x| = m × 2^E (m は 64 ビットの整数)。2/π = Σ b_i 2^-i。i ≤ E - 2 の項は y に 4 の倍数しか足さないので捨てる。
// 窓は語 w0 から K 語。窓より下のビットの寄与は m × 2^(E - 64 (w0 + K)) より小さい。y - q が小さい (|x| が π/2 の
// 倍数に近い) と、そこから得られる有効な桁が減るので、有効な桁が 128 ビットより少なければ K を増やして
// やり直す (窓の大きさを固定せず、足りるまで広げる)。
void reduceQuadrant(const Num& ax, int& q, Num& r) {
    const uint64_t m = (uint64_t)(ax.mant >> 64);
    const int32_t E = ax.exp - 63; // |x| = m × 2^E
    const int w0 = E >= 2 ? (E - 2) / 64 : 0;
    for (int K = 4;; K += 2) {
        // 窓は 20 語 (1280 ビット) まで。足りるかは下の valid で調べ、足りなければ窓を広げてやり直す。
        const bool last = K >= 20 || w0 + K >= TWO_OVER_PI_WORDS;
        const int KK = w0 + K >= TWO_OVER_PI_WORDS ? TWO_OVER_PI_WORDS - w0 : K;
        // P = m × (語 w0 .. w0+KK-1)。P[0] が最下位の語。
        uint64_t P[24];
        uint64_t carry = 0;
        for (int i = 0; i < KK; i++) {
            const u128 t = (u128)m * TWO_OVER_PI[w0 + KK - 1 - i] + carry;
            P[i] = (uint64_t)t;
            carry = (uint64_t)(t >> 64);
        }
        P[KK] = carry;
        const int words = KK + 1;
        // y = P × 2^(E - 64 (w0 + KK))。y の 2^0 の桁は P のビット s。
        const int64_t s = (int64_t)64 * (w0 + KK) - E;
        auto bit = [&](int64_t pos) -> uint64_t {
            if (pos < 0 || pos >= 64 * words) return 0;
            return P[pos / 64] >> (pos % 64) & 1;
        };
        // 小数部の上位 192 ビットを取る (ビット s-1 から下へ)。
        auto window = [&](int64_t top, int nbits) -> u128 { // ビット top から下へ nbits (≤ 128) ビット
            u128 v = 0;
            for (int i = 0; i < nbits; i++) v = v << 1 | bit(top - i);
            return v;
        };
        q = (int)(bit(s) | bit(s + 1) << 1);
        const bool half = bit(s - 1);
        // 小数部 f = 0.b(s-1) b(s-2) ... を符号付きにする: half なら q + 1 と f - 1。
        // f の先頭の 0 (half なら 1) の続く数を数え、そこから 128 ビットを取る。
        int64_t lead = 0;
        const int64_t maxLead = s; // 小数部の全部のビット
        while (lead < maxLead && bit(s - 1 - lead) == (half ? 1u : 0u)) lead++;
        // 有効な桁: 小数部の残りのビット数 (lead のあと) から、窓の外の誤差の分 (下位 64 ビットほど) を引く。
        const int64_t valid = s - lead - 66;
        if (valid < 130 && !last) continue;
        if (lead >= maxLead) {
            // 小数部が全部同じ (x が π/2 の倍数に表せる範囲で重なる)。起こらないが、0 として扱う。
            r = wzero();
            if (half) q = (q + 1) & 3;
            return;
        }
        // f の大きさ: half でないとき f = 0.000..01xxx、half のとき 1 - f = 0.000..0 1 (補数)。
        u128 v = window(s - 1 - lead, 128);
        u128 lowbits = window(s - 1 - lead - 128, 64) << 64;
        Num f;
        f.kind = Num::FIN;
        if (half) {
            // 1 - 0.1111..1 0xxx = 補数。v (lead 個の 1 のあとの 128 ビット) と次の 64 ビットの 2 の補数を取る。
            // 1 - f の値は (~V + 1) × 2^-(lead + 192) で、V = v:lowbits の 192 ビット。
            u128 lo = ~lowbits >> 64; // 次の 64 ビットの反転
            u128 hi = ~v;
            // +1 を下位から足す。
            lo += 1;
            if (lo >> 64) {
                lo &= ~(uint64_t)0;
                hi += 1;
            }
            const int lz = clz128(hi);
            u128 mant = lz ? (hi << lz) | (lo << 64 >> (128 - lz)) : hi;
            f.mant = mant;
            f.exp = -(int32_t)lead - 1 - lz;
            f.neg = true;
            q = (q + 1) & 3;
        } else {
            f.mant = v; // 先頭は 1 (lead のあとのビット)
            f.exp = -(int32_t)lead - 1;
            f.neg = false;
        }
        r = wmul(f, W(K_PI_2));
        return;
    }
}

// sin と cos を両方 (x は有限)。
void wsincos(const Num& x, Num& s, Num& c) {
    const Num ax = wabs(x);
    int q = 0;
    Num r = ax;
    // |x| < π/4 なら縮めない (π/4 ≈ 0.785: 指数が -1 以下で仮数が π/4 より小さい)。
    const bool small = ax.exp < -1 || (ax.exp == -1 && ax.mant < (((u128)K_PI_2.hi << 64 | K_PI_2.lo)));
    if (!small) reduceQuadrant(ax, q, r);
    const Num S = sinSeries(r), C = cosSeries(r);
    switch (q) {
    case 0: s = S; c = C; break;
    case 1: s = C; c = wneg(S); break;
    case 2: s = wneg(S); c = wneg(C); break;
    default: s = wneg(C); c = S; break;
    }
    if (x.neg) s = wneg(s);
}

// 無理数の結果を丸める。最下位のビットを 1 にして、正確でないことを丸めに伝える。計算でちょうど 0 になるのは
// 本当の値が 0 のとき (acos(1) など) だけなので、+0 を返し INEX2 は立てない (符号は資料にない)。
X finish(const Num& v, Ctx& c) {
    if (v.kind == Num::ZERO) return zeroX(false);
    Num w = v;
    w.mant |= 1;
    return round(w, precFmt(c), c);
}

// ちょうど表せる値を丸める (INEX2 は丸めで決まる)。
X finishExact(const Num& v, Ctx& c) {
    if (v.kind == Num::ZERO) return zeroX(false);
    return round(v, precFmt(c), c);
}

// a (仮数の下 64 ビットが 0 の値) より、絶対値でわずかに大きい (up) か小さい値。上の注釈を参照。
Num nudge(const Num& a, bool up) {
    Num r = a;
    if (up) r.mant |= 1;
    else if (r.mant == (u128)1 << 127) {
        r.exp--;
        r.mant = ~(u128)0;
    } else {
        r.mant -= 1;
    }
    return r;
}

// x が整数ならその値 (|x| < 2^62 のとき)。
bool exactInt(const Num& x, int64_t& v) {
    if (x.kind != Num::FIN || x.exp < 0 || x.exp > 61) return false;
    const int sh = 127 - x.exp;
    if (x.mant & (((u128)1 << sh) - 1)) return false;
    const int64_t a = (int64_t)(x.mant >> sh);
    v = x.neg ? -a : a;
    return true;
}

X operr(Ctx& c) {
    c.exc |= EXC_OPERR;
    return defaultNanX();
}

X dz(Ctx& c, bool neg) {
    c.exc |= EXC_DZ;
    return infX(neg);
}

} // namespace

// 各命令の演算の表 (881UM 4.5 の各命令の Operation Table) と計算。
X transcendental(Trans t, const X& src, Ctx& c) {
    const Num x = unpack(src);
    const bool neg = x.neg;
    const bool zero = x.kind == Num::ZERO, inf = x.kind == Num::INF;
    switch (t) {
    case T_SINH: // 0 → ±0、∞ → ±∞
        if (zero) return zeroX(neg);
        if (inf) return infX(neg);
        if (x.exp < -34) return finish(nudge(x, true), c);
        {
            const Num a = wabs(x);
            Num r;
            if (a.exp < 0) {
                // sinh = (E + E/(E+1)) / 2、E = e^|x| - 1 (打ち消しがない)
                const Num E = expm1Value(expParts(a));
                r = wscale(wadd(E, wdiv(E, wadd(E, wone()))), -1);
            } else {
                const Num e = expValue(expParts(a));
                r = wscale(wsub(e, wrecip(e)), -1);
            }
            r.neg = neg;
            return finish(r, c);
        }
    case T_COSH: // 0 → +1、∞ → +∞
        if (zero) return round(wone(), precFmt(c), c);
        if (inf) return infX(false);
        if (x.exp < -34) return finish(nudge(wone(), true), c);
        {
            const Num e = expValue(expParts(wabs(x)));
            return finish(wscale(wadd(e, wrecip(e)), -1), c);
        }
    case T_TANH: // 0 → ±0、∞ → ±1
        if (zero) return zeroX(neg);
        if (inf) return round(signedOne(neg), precFmt(c), c);
        if (x.exp < -34) return finish(nudge(x, false), c);
        {
            const Num a2 = wscale(wabs(x), 1);
            Num r;
            if (a2.exp < 1) {
                const Num E = expm1Value(expParts(a2)); // tanh = E / (E + 2)
                r = wdiv(E, wadd(E, wint(2)));
            } else {
                const Num e = expValue(expParts(a2)); // 1 - 2 / (e + 1)
                r = wsub(wone(), wscale(wrecip(wadd(e, wone())), 1));
            }
            r.neg = neg;
            return finish(r, c);
        }
    case T_ETOX: // 0 → +1、+∞ → +∞、-∞ → +0
        if (zero) return round(wone(), precFmt(c), c);
        if (inf) return neg ? zeroX(false) : infX(false);
        if (x.exp < -69) return finish(nudge(wone(), !neg), c);
        return finish(expValue(expParts(x)), c);
    case T_ETOXM1: // 0 → ±0、+∞ → +∞、-∞ → -1
        if (zero) return zeroX(neg);
        if (inf) return neg ? round(signedOne(true), precFmt(c), c) : infX(false);
        if (x.exp < -67) return finish(nudge(x, !neg), c);
        // x < -100 では e^x < 2^-144 で、結果は -1 よりわずかに大きい (絶対値で小さい)。W の桁では -1 との差が消えるので
        // nudge で表す。
        if (neg && x.exp >= 7 && compare(x, wint(-100)) < 0) return finish(nudge(signedOne(true), false), c);
        return finish(expm1Value(expParts(x)), c);
    case T_TWOTOX:
        if (zero) return round(wone(), precFmt(c), c);
        if (inf) return neg ? zeroX(false) : infX(false);
        {
            int64_t n;
            // 2^n はちょうど表せる (あふれは丸めで扱う)。
            if (exactInt(x, n) && n >= -40000 && n <= 40000) return finishExact(wscale(wone(), (int32_t)n), c);
        }
        if (x.exp < -69) return finish(nudge(wone(), !neg), c);
        return finish(expValue(exp2Parts(x)), c);
    case T_TENTOX:
        if (zero) return round(wone(), precFmt(c), c);
        if (inf) return neg ? zeroX(false) : infX(false);
        {
            // 10^n (0 < n ≤ 55) は 128 ビットの仮数にちょうど入る (5^55 < 2^128) ので、掛け算で正確に作る。
            int64_t n;
            if (exactInt(x, n) && n > 0 && n <= 55) {
                Num p = wone();
                for (int64_t i = 0; i < n; i++) p = wmul(p, wint(10));
                return finishExact(p, c);
            }
        }
        if (x.exp < -69) return finish(nudge(wone(), !neg), c);
        return finish(expValue(exp10Parts(x)), c);
    case T_LOGN: // 0 → -∞ (DZ)、負 → NaN (OPERR)、+∞ → +∞
    case T_LOG10:
    case T_LOG2:
        if (zero) return dz(c, true);
        if (neg) return operr(c);
        if (inf) return infX(false);
        {
            int32_t k;
            Num lnm;
            logParts(x, k, lnm);
            Num r;
            const Num kk = wint(k);
            if (t == T_LOG2 && lnm.kind == Num::ZERO) return finishExact(kk, c); // log2(2^k) = k
            if (t == T_LOG10) {
                // log10(10^n) = n。x = o × 2^b (o は奇数) とすると、10^n = 5^n × 2^n なので o = 5^n かつ b = n。
                // 拡張精度の 64 ビットに入る 5^n は n ≤ 27。
                const uint64_t m = (uint64_t)(x.mant >> 64);
                if ((uint64_t)x.mant == 0 && m) {
                    const int tz = __builtin_ctzll(m);
                    const uint64_t o = m >> tz;
                    const int b = x.exp - (63 - tz);
                    uint64_t p5 = 1;
                    for (int n = 0; n <= 27; n++) {
                        if (p5 == o && b == n) return finishExact(wint(n), c);
                        p5 *= 5;
                    }
                }
            }
            if (t == T_LOGN) {
                r = wadd(wadd(wmul(kk, W(K_LN2_HI)), wmul(kk, W(K_LN2_LO))), lnm);
            } else if (t == T_LOG2) {
                r = wadd(kk, wmul(lnm, W(K_LOG2E))); // k は正確
            } else {
                r = wadd(wadd(wmul(kk, W(K_LOG10_2_HI)), wmul(kk, W(K_LOG10_2_LO))), wmul(lnm, W(K_LOG10E)));
            }
            return finish(r, c);
        }
    case T_LOGNP1: // 0 → ±0、-1 → -∞ (DZ)、< -1 → NaN、+∞ → +∞
        if (zero) return zeroX(neg);
        if (inf) return neg ? operr(c) : infX(false);
        {
            const int cmp = compare(x, wneg(wone()));
            if (cmp == 0) return dz(c, true);
            if (cmp < 0) return operr(c);
            if (x.exp < -67) return finish(nudge(x, neg), c);
            return finish(wln1p(x), c);
        }
    case T_ATAN: // 0 → ±0、∞ → ±π/2
        if (zero) return zeroX(neg);
        if (inf) return round(W(K_PI_2, neg), precFmt(c), c);
        if (x.exp < -34) return finish(nudge(x, false), c);
        return finish(watan(x), c);
    case T_ASIN: // 0 → ±0、|x| > 1 と ∞ → NaN
    case T_ACOS: // 0 → +π/2
    {
        if (inf) return operr(c);
        if (zero) return t == T_ASIN ? zeroX(neg) : round(W(K_PI_2), precFmt(c), c);
        const int cmp = compare(wabs(x), wone());
        if (cmp > 0) return operr(c);
        const Num a = wabs(x);
        const Num omx = wsub(wone(), a), opx = wadd(wone(), a); // 1 - |x|、1 + |x| (どちらも正確)
        if (t == T_ASIN && x.exp < -34) return finish(nudge(x, true), c);
        if (t == T_ASIN) {
            Num r;
            if (cmp == 0) r = W(K_PI_2);
            else r = watan(wdiv(a, wsqrt(wmul(omx, opx)))); // asin = atan(x / √(1 - x^2))
            r.neg = neg;
            return finish(r, c);
        }
        // acos = 2 atan(√((1 - x) / (1 + x)))
        const Num one = wone();
        const Num u = neg ? wdiv(opx, omx.kind == Num::ZERO ? one : omx) : wdiv(omx, opx);
        if (neg && cmp == 0) return finish(W(K_PI), c);
        return finish(wscale(watan(wsqrt(u)), 1), c);
    }
    case T_ATANH: // 0 → ±0、±1 → ±∞ (DZ)、|x| > 1 と ∞ → NaN
    {
        if (zero) return zeroX(neg);
        if (inf) return operr(c);
        const int cmp = compare(wabs(x), wone());
        if (cmp > 0) return operr(c);
        if (cmp == 0) return dz(c, neg);
        if (x.exp < -34) return finish(nudge(x, true), c);
        // atanh(x) = ln1p(2|x| / (1 - |x|)) / 2
        const Num a = wabs(x);
        Num r = wscale(wln1p(wdiv(wscale(a, 1), wsub(wone(), a))), -1);
        r.neg = neg;
        return finish(r, c);
    }
    case T_SIN:
    case T_COS:
    case T_TAN:
    {
        if (inf) return operr(c);
        if (zero) return t == T_COS ? round(wone(), precFmt(c), c) : zeroX(neg);
        Num s, co;
        if (x.exp < -34) {
            s = nudge(x, false);
            co = nudge(wone(), false);
            if (t == T_TAN) return finish(nudge(x, true), c);
        } else {
            wsincos(x, s, co);
        }
        if (t == T_SIN) return finish(s, c);
        if (t == T_COS) return finish(co, c);
        return finish(wdiv(s, co), c);
    }
    }
    return defaultNanX();
}

void sinCos(const X& src, Ctx& c, X& s, X& co) {
    const Num x = unpack(src);
    if (x.kind == Num::INF) {
        s = co = operr(c);
        return;
    }
    if (x.kind == Num::ZERO) {
        s = zeroX(x.neg);
        co = round(wone(), precFmt(c), c);
        return;
    }
    Num ws, wc;
    if (x.exp < -34) {
        ws = nudge(x, false);
        wc = nudge(wone(), false);
    } else {
        wsincos(x, ws, wc);
    }
    // サインの例外 (アンダーフローなど) とコサインの例外の両方を立てる。例外のオペランドはサインのもの。
    Ctx cc = c;
    co = finish(wc, cc);
    s = finish(ws, c);
    c.exc |= cc.exc;
}

X romConstant(int offset, Ctx& c) {
    // 881UM 4.5 FMOVECR: ROM の拡張精度の定数を、FPCR の精度に丸める。表にないオフセット ($01〜$0A、$10〜$2F、
    // $40〜$7F) は資料にない。いちばん単純な値として +0.0 とする ($0F と同じ)。
    // 丸めるのは仮数だけで、指数は S / D の範囲に縮めない (881UM 4.5 FMOVECR の例外のバイトで OVFL と UNFL は
    // Cleared)。だから仮数の桁数は FPCR の精度、指数の範囲は拡張精度の Fmt で丸める。INEX2 は丸めた値が本当の値と
    // 違うときだけ (6.1.7)。
    for (const RomEntry& e : ROM_CONSTANTS) {
        if (e.off != offset) continue;
        const int p = precFmt(c).bits;
        const Fmt f = {p, -16383, 16383, -16383 - (p - 1), 64, -16383 - 63};
        Num v;
        v.kind = Num::FIN;
        v.neg = false;
        v.exp = e.exp;
        v.mant = (u128)e.hi << 64 | e.lo;
        return round(v, f, c);
    }
    return zeroX(false);
}

// 68882 の ROM の中身。出どころは、X68030 Compact の MC68882 の実測 (2026-12-25。#663)。オフセット $00〜$3F を、丸めの精度と
// 向きの 12 通りで読んだ値がすべて、次の規則で出る (tests/m68k/fpu882_real.inc):
// - ROM の仮数は、64 ビットと、その下の 2 ビット (guard)。それより下は切り捨ててある。$0B と $0C は、本当の値を丸めた値
//   (881UM の値) より最下位が 1 小さくなる。$0E は guard が 0 なので正確な値として扱われ、INEX2 が立たない
// - 仮数を、正規化せずに FPCR の精度と向きで丸める。指数の範囲は見ない
// - ROM_SPECIAL の値は、指数によらず、J を除く仮数が 0 なら I、0 でなければ NAN の条件コードになる。N は立たない
// - ROM_S25 の値は、単精度のとき 24 ビットでなく 25 ビットに丸める
enum : uint8_t { ROM_SPECIAL = 1, ROM_S25 = 2 };
struct Rom882 {
    uint16_t se;
    uint64_t m;
    uint8_t guard;
    uint8_t flags;
};
static const Rom882 ROM882_LOW[16] = {
    {0x4000, 0xc90fdaa22168c234ull, 3, 0}, // $00
    {0x4001, 0xfe00068200000000ull, 0, ROM_S25}, // $01
    {0x4001, 0xffc0050380000000ull, 0, ROM_S25}, // $02
    {0x2000, 0x7fffffff00000000ull, 0, ROM_SPECIAL}, // $03
    {0x0000, 0xffffffffffffffffull, 0, 0}, // $04
    {0x3c00, 0xfffffffffffff800ull, 0, 0}, // $05
    {0x3f80, 0xffffff0000000000ull, 0, 0}, // $06
    {0x0001, 0xf65d8d9c00000000ull, 0, ROM_SPECIAL | ROM_S25}, // $07
    {0x7fff, 0x001e000000000000ull, 0, ROM_SPECIAL}, // $08
    {0x43ff, 0x000e000000000000ull, 0, 0}, // $09
    {0x407f, 0x0006000000000000ull, 0, 0}, // $0A
    {0x3ffd, 0x9a209a84fbcff798ull, 1, 0}, // $0B
    {0x4000, 0xadf85458a2bb4a9aull, 1, 0}, // $0C
    {0x3fff, 0xb8aa3b295c17f0bbull, 2, 0}, // $0D
    {0x3ffd, 0xde5bd8a937287195ull, 0, 0}, // $0E
    {0x0000, 0x0000000000000000ull, 0, 0}, // $0F
};
static const Rom882 ROM882_HIGH[16] = {
    {0x3ffe, 0xb17217f7d1cf79abull, 2, 0}, // $30
    {0x4000, 0x935d8dddaaa8ac16ull, 3, 0}, // $31
    {0x3fff, 0x8000000000000000ull, 0, 0}, // $32
    {0x4002, 0xa000000000000000ull, 0, 0}, // $33
    {0x4005, 0xc800000000000000ull, 0, 0}, // $34
    {0x400c, 0x9c40000000000000ull, 0, 0}, // $35
    {0x4019, 0xbebc200000000000ull, 0, 0}, // $36
    {0x4034, 0x8e1bc9bf04000000ull, 0, 0}, // $37
    {0x4069, 0x9dc5ada82b70b59dull, 2, 0}, // $38
    {0x40d3, 0xc2781f49ffcfa6d5ull, 1, 0}, // $39
    {0x41a8, 0x93ba47c980e98cdfull, 2, 0}, // $3A
    {0x4351, 0xaa7eebfb9df9de8dull, 2, 0}, // $3B
    {0x46a3, 0xe319a0aea60e91c6ull, 3, 0}, // $3C
    {0x4d48, 0xc976758681750c17ull, 1, 0}, // $3D
    {0x5a92, 0x9e8b3b5dc53d5de4ull, 3, 0}, // $3E
    {0x7525, 0xc46052028a20979aull, 3, 0}, // $3F
};

// 仮数 m と guard を bits ビットに丸める。切り上げで 2^64 になったら 0 を返し、carry を立てる。
static uint64_t roundRom(uint64_t m, uint8_t guard, int bits, uint8_t rnd, bool& inexact, bool& carry) {
    const int drop = 66 - bits;
    const u128 v = (u128)m << 2 | guard, unit = (u128)1 << drop, rest = v & (unit - 1);
    u128 q = v >> drop;
    inexact = rest != 0;
    if (rnd == RND_P ? inexact : rnd == RND_N && (rest > unit / 2 || (rest == unit / 2 && (q & 1)))) q++;
    q <<= 64 - bits;
    carry = q >> 64;
    return (uint64_t)q;
}

X romConstant882(int offset, Ctx& c, bool& special) {
    static const Rom882 rest = {0x4000, 0, 0, 0}; // $10〜$2F は、指数が $4000 で仮数が 0
    const Rom882& r = offset < 0x10 ? ROM882_LOW[offset] : offset < 0x30 ? rest : ROM882_HIGH[offset - 0x30];
    const int bits = c.prec == PREC_S ? (r.flags & ROM_S25 ? 25 : 24) : c.prec == PREC_D ? 53 : 64;
    bool inexact, carry;
    X x = {r.se, roundRom(r.m, r.guard, bits, c.rnd, inexact, carry)};
    if (carry) {
        x.se++;
        x.m = 1ull << 63;
    }
    if (inexact) c.exc |= EXC_INEX2;
    special = r.flags & ROM_SPECIAL;
    return x;
}

uint64_t romPower882(int i, uint8_t rnd, int& e) {
    const Rom882& r = ROM882_HIGH[3 + i];
    bool inexact, carry;
    e = r.se - 0x3fff - 63;
    return roundRom(r.m, r.guard, 64, rnd, inexact, carry); // $33〜$3F では桁上がりしない
}

} // namespace fp
} // namespace m68k
