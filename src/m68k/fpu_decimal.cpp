// パック 10 進の読み書き (#627)。881UM 3.3 (表 3-4、図 3-11)、4.3.3、4.5 の FMOVE (k ファクタ)、6.1.8。
//
// 書き出しと 68060 の読み込みは、多倍長整数 (スタックに置く 64 ビットの語の配列) で正確に計算し、FPCR の丸めの方向で
// 1 回だけ丸める。881UM 4.3.3 の誤差の上限 (0.97 / 1.47 単位) より厳しいが、資料は正確な変換を禁じていない。
// 68882 の読み込みは、実機の測定に合わせて、10 の累乗を掛けて作るたびに丸める (Pow10。docs/fpu.md)。
#include "m68k/fpu_xfloat.h"

namespace m68k {
namespace fp {

namespace {

// 多倍長の自然数。w[0] が最下位の語。値を全部スタックに置く (ヒープは使わない)。
struct Big {
    static const int CAP = 280; // 2^17920 まで (2^16447 × 10^17 などが入る)
    uint64_t w[CAP];
    int n; // 使っている語の数 (最上位の語は 0 でない。0 なら n == 0)

    void set(uint64_t v) {
        n = 0;
        if (v) {
            w[0] = v;
            n = 1;
        }
    }
    void trim() {
        while (n > 0 && w[n - 1] == 0) n--;
    }
    void mulSmall(uint64_t m) {
        uint64_t carry = 0;
        for (int i = 0; i < n; i++) {
            const u128 t = (u128)w[i] * m + carry;
            w[i] = (uint64_t)t;
            carry = (uint64_t)(t >> 64);
        }
        if (carry && n < CAP) w[n++] = carry;
    }
    // 10^19 は 64 ビットに入る最大の 10 の累乗。
    void mulPow10(int e) {
        for (; e >= 19; e -= 19) mulSmall(10000000000000000000ull);
        if (e > 0) mulSmall(pow10Small(e));
    }
    // d で割り、余りを返す (上の語から順に 128 ÷ 64 の割り算)。
    uint64_t divSmall(uint64_t d) {
        uint64_t r = 0;
        for (int i = n - 1; i >= 0; i--) {
            const u128 cur = (u128)r << 64 | w[i];
            w[i] = (uint64_t)(cur / d);
            r = (uint64_t)(cur % d);
        }
        trim();
        return r;
    }
    // floor(値 / 10^e)。捨てた余りが 0 でなければ true (floor を続けても全体の floor になる)。
    bool divPow10(int e) {
        bool rest = false;
        for (; e >= 19; e -= 19) rest |= divSmall(10000000000000000000ull) != 0;
        if (e > 0) rest |= divSmall(pow10Small(e)) != 0;
        return rest;
    }
    void shl(int s) {
        if (n == 0 || s == 0) return;
        const int ws = s / 64, bs = s % 64;
        int nn = n + ws + 1;
        if (nn > CAP) nn = CAP;
        for (int i = nn - 1; i >= 0; i--) {
            const int src = i - ws;
            uint64_t v = 0;
            if (src >= 0 && src < n) v = w[src] << bs;
            if (bs && src - 1 >= 0 && src - 1 < n) v |= w[src - 1] >> (64 - bs);
            w[i] = v;
        }
        n = nn;
        trim();
    }
    // floor(値 / 2^s)。落ちたビットが 0 でなければ true。
    bool shr(int s) {
        if (n == 0 || s == 0) return false;
        const int ws = s / 64, bs = s % 64;
        if (ws >= n) {
            n = 0;
            return true;
        }
        bool rest = false;
        for (int i = 0; i < ws; i++) rest |= w[i] != 0;
        if (bs && (w[ws] << (64 - bs))) rest = true;
        for (int i = 0; i + ws < n; i++) {
            uint64_t v = w[i + ws] >> bs;
            if (bs && i + ws + 1 < n) v |= w[i + ws + 1] << (64 - bs);
            w[i] = v;
        }
        n -= ws;
        trim();
        return rest;
    }
    int bits() const {
        if (n == 0) return 0;
        return 64 * (n - 1) + (64 - __builtin_clzll(w[n - 1]));
    }
    // 上の 128 ビット (最上位のビットが bit127)。それより下のビットが 0 でなければ sticky を true に。
    u128 top128(bool& sticky) const {
        sticky = false;
        const int b = bits();
        if (b == 0) return 0;
        if (b <= 128) {
            const u128 v = (u128)(n > 1 ? w[1] : 0) << 64 | w[0];
            return v << (128 - b);
        }
        const int lo = b - 128, wi = lo / 64, bi = lo % 64;
        for (int i = 0; i < wi; i++) sticky |= w[i] != 0;
        if (bi && (w[wi] << (64 - bi))) sticky = true;
        const u128 mid = (u128)w[wi + 1] << 64 | w[wi];
        u128 v = mid >> bi;
        if (bi) v |= (u128)(wi + 2 < n ? w[wi + 2] : 0) << (128 - bi);
        return v;
    }

    static uint64_t pow10Small(int e) {
        uint64_t p = 1;
        while (e-- > 0) p *= 10;
        return p;
    }
};

uint32_t digitAt(const uint32_t w[3], int i) { // MANT_i (0..16)
    if (i == 16) return w[0] & 0xf;
    if (i >= 8) return w[1] >> (4 * (i - 8)) & 0xf;
    return w[2] >> (4 * i) & 0xf;
}

} // namespace

// 68882 の読み込みで使う 10^n。値は m × 2^e。X68030 Compact の MC68882 の実測 (2026-12-25) から求めた規則: FMOVECR の ROM の
// 10^(2^i) を、FPCR の向きで 64 ビットに丸めながら、小さいほうから掛ける。10^27 までは正確で、それより大きいと誤差が入る。
struct Pow10 {
    uint64_t m = 1ull << 63;
    int e = -63;
    bool inexact;
};

Pow10 pow10For882(int n, uint8_t rnd) {
    Pow10 p;
    p.inexact = n > 27;
    for (int i = 0; n >> i; i++) {
        if (!(n >> i & 1)) continue;
        int e;
        const u128 t = (u128)p.m * romPower882(i, rnd, e);
        const int drop = t >> 127 ? 64 : 63;
        const u128 rest = t & (((u128)1 << drop) - 1), half = (u128)1 << (drop - 1);
        p.m = (uint64_t)(t >> drop);
        p.e += e + drop;
        if (rnd == RND_P ? rest != 0 : rnd == RND_N && (rest > half || (rest == half && (p.m & 1)))) {
            if (++p.m == 0) {
                p.m = 1ull << 63;
                p.e++;
            }
        }
    }
    return p;
}

X fromPacked(const uint32_t w[3], Ctx& c) {
    const bool sm = w[0] >> 31 & 1, se = w[0] >> 30 & 1;
    const uint32_t yy = w[0] >> 28 & 3;
    const uint32_t expField = w[0] >> 16 & 0xfff;
    const uint64_t frac = (uint64_t)w[1] << 32 | w[2];
    // 表 3-4: SE と YY が 1 で指数が $FFF なら無限大 (小数部が 0) か NaN。
    if (se && yy == 3 && expField == 0xfff) {
        if (frac == 0) return infX(sm);
        // 注 1: 小数部をそのまま拡張精度の仮数に移す。
        X x = makeX(sm, 0x7fff, frac);
        if (!(x.m >> 62 & 1)) {
            c.exc |= EXC_SNAN; // 静かな NaN に直すのは演算の側 (fromBinary と同じ)
            // 小数部が bit63 だけの SNaN は、そのまま移すと無限大の形になるので、ここで静かな NaN にする (資料にない)
            if (x.m << 1 == 0) x.m |= 1ull << 62;
        }
        return x;
    }
    // 仮数の 17 桁を整数 M に (A〜F の数字も同じ式で。注 2)。
    uint64_t M = 0;
    for (int i = 16; i >= 0; i--) M = M * 10 + digitAt(w, i);
    if (M == 0) return zeroX(sm); // 注 2: 指数の数字によらず 0
    int E = (int)((expField >> 8 & 0xf) * 100 + (expField >> 4 & 0xf) * 10 + (expField & 0xf));
    if (se) E = -E;
    const int e10 = E - 16; // 値 = M × 10^(e10)
    // 値を 128 ビットの仮数 (と sticky) にする。
    Num v;
    v.kind = Num::FIN;
    v.neg = sm;
    if (c.hw882) {
        // 17 桁の整数に 10 の累乗を掛け、最後にもう 1 回丸める。指数が負なら 10 の累乗で割る (大きな負の指数の値は
        // 測っていない)。
        const Pow10 p = pow10For882(e10 < 0 ? -e10 : e10, c.rnd);
        const int lz = __builtin_clzll(M);
        uint64_t m = M << lz;
        if (e10 >= 0) {
            v.mant = (u128)m * p.m;
            v.exp = p.e - lz + 127;
        } else {
            // m ÷ p.m を 2 進の小数で 128 桁求める。m >= p.m なら商は 1 以上 2 未満。
            const bool one = m >= p.m;
            u128 t = (u128)(one ? m - p.m : m) << 64;
            const uint64_t hi = (uint64_t)(t / p.m);
            t = (t % p.m) << 64;
            const uint64_t lo = (uint64_t)(t / p.m);
            v.mant = (u128)hi << 64 | lo;
            const bool sticky = t % p.m != 0 || (one && (lo & 1));
            if (one) v.mant = v.mant >> 1 | (u128)1 << 127;
            if (sticky) v.mant |= 1;
            v.exp = -lz - p.e - (one ? 0 : 1);
        }
        if (!(v.mant >> 127)) {
            v.mant <<= 1;
            v.exp--;
        }
        Ctx t = c;
        t.exc = 0;
        const X r = round(v, FMT_X, t);
        if (p.inexact || (t.exc & EXC_INEX2)) c.exc |= EXC_INEX1;
        return r;
    }
    Big num;
    num.set(M);
    bool rest = false;
    int sh = 0;
    if (e10 < 0) {
        // M × 2^sh ÷ 10^D の商が 2^127 以上になるよう sh を決めて割る。10^D のビット数は D × log2(10) + 1 以下で、
        // 3402 / 1024 > log2(10) なので、sh + (M のビット数) - 1 - (10^D のビット数) ≥ 128。
        const int D = -e10;
        sh = D * 3402 / 1024 + 130 - (64 - __builtin_clzll(M));
        num.shl(sh);
        rest = num.divPow10(D);
    } else {
        num.mulPow10(e10);
    }
    bool st;
    v.mant = num.top128(st);
    if (st || rest) v.mant |= 1;
    v.exp = num.bits() - 1 - sh; // 値 = num × 2^-sh
    // 拡張精度に今の丸めの方向で丸める (881UM 6.1.8)。正確でなければ INEX1。
    Ctx t = c;
    t.exc = 0;
    const X r = round(v, FMT_X, t);
    if (t.exc & EXC_INEX2) c.exc |= EXC_INEX1;
    return r;
}

// 書き出しは 68882 でも正確に計算する。実機では、10^27 より大きい累乗を使うと誤差が入ることがある (1E100 を RZ / RM で
// 書くと 9.99…E+99 でなく 1E+100 になる。docs/fpu.md)。
void toPacked(const X& x, int k, Ctx& c, uint32_t w[3]) {
    const bool neg = isNeg(x);
    w[0] = neg ? 0x80000000u : 0;
    w[1] = w[2] = 0;
    const Num v = unpack(x);
    if (v.kind == Num::ZERO) return;
    if (v.kind == Num::INF || v.kind == Num::NAN_) {
        // 表 3-4: SE、YY を 1、指数 $FFF。NaN は仮数をそのまま小数部に (SNaN は静かにする。881UM 4.5.4)。
        w[0] |= 0x7fff0000u;
        if (v.kind == Num::NAN_) {
            uint64_t m = x.m;
            if (!(m >> 62 & 1)) {
                c.exc |= EXC_SNAN;
                m |= 1ull << 62;
            }
            w[1] = (uint32_t)(m >> 32);
            w[2] = (uint32_t)m;
        }
        return;
    }
    // k ファクタ (881UM 4.5 FMOVE): +18〜+63 は OPERR で +17 として扱う。881UM の表 6-2 には値による例外は書かれていないが、
    // 実機 (X68030 Compact の MC68882 の実測、2026-12-25) では、値が 0、無限大、NaN なら OPERR は立たない。
    if (k > 17) {
        c.exc |= EXC_OPERR;
        k = 17;
    }
    // |x| = m × 2^E。
    const uint64_t m = (uint64_t)(v.mant >> 64);
    const int E = v.exp - 63;
    // floor(2 × |x| × 10^j) を正確に求める。返す値の bit0 が「半分」の桁、sticky はそれより下が 0 でないか。
    auto scaled = [&](int j, bool& sticky) -> u128 {
        Big a;
        a.set(m);
        const int s = E + 1;
        sticky = false;
        if (j >= 0) a.mulPow10(j);
        if (s >= 0) a.shl(s);
        if (j < 0) sticky |= a.divPow10(-j);
        if (s < 0) sticky |= a.shr(-s);
        return (u128)(a.n > 1 ? a.w[1] : 0) << 64 | (a.n > 0 ? a.w[0] : 0);
    };
    // 10 進の指数 e10 = floor(log10 |x|)。|x| は [2^exp, 2^(exp+1)) にあるので exp × log10(2) で見積もり
    // (1292913986 / 2^32 ≈ log10(2))、|x| × 10^(17 - e10) の整数部が 17 桁 + 1 桁 (10^17 以上 10^18 未満) になるよう直す。
    int e10 = (int)(((int64_t)v.exp * 1292913986ll) >> 32);
    const u128 P17 = (u128)100000000000000000ull, P18 = P17 * 10;
    for (;;) {
        bool st;
        const u128 q = scaled(17 - e10, st) >> 1;
        if (q >= P18) e10++;
        else if (q < P17) e10--;
        else break;
    }
    // 桁の数: k > 0 なら k、k ≤ 0 なら小数点の右に -k 桁 (Fortran の F 形式)。17 桁まで。
    int nd = k > 0 ? k : e10 + 1 - k;
    if (nd > 17) nd = 17;
    // 値が小さく桁が残らないときは、10^k の位で丸めた 0 か 1 を書き、指数は k にする (実機の実測、2026-12-25)。
    if (nd < 1) {
        nd = 1;
        e10 = k;
    }
    // D = |x| × 10^(nd - 1 - e10) を丸めの方向で整数に。
    uint64_t D;
    {
        bool sticky;
        const u128 q2 = scaled(nd - 1 - e10, sticky);
        D = (uint64_t)(q2 >> 1);
        const bool half = q2 & 1;
        bool up = false;
        if (half || sticky) {
            switch (c.rnd) {
            case RND_N: up = half && (sticky || (D & 1)); break;
            case RND_Z: break;
            case RND_M: up = neg; break;
            case RND_P: up = !neg; break;
            }
            c.exc |= EXC_INEX2;
        }
        if (up) D++;
        // 丸めで桁が増えたら (10^nd になったら) 指数を 1 上げて 1 桁分割る。
        if (D >= Big::pow10Small(nd)) {
            D /= 10;
            e10++;
        }
    }
    // 指数が 3 桁を超えたら OPERR。4 桁目は EXP3 に入れる (881UM 4.3.3、図 3-11)。
    int ae = e10 < 0 ? -e10 : e10;
    if (ae > 999) c.exc |= EXC_OPERR;
    if (e10 < 0) w[0] |= 0x40000000u;
    w[0] |= (uint32_t)(ae / 100 % 10) << 24 | (uint32_t)(ae / 10 % 10) << 20 | (uint32_t)(ae % 10) << 16 |
            (uint32_t)(ae / 1000 % 10) << 12;
    // 仮数: D の nd 桁を MANT16 から左詰めに。
    uint32_t digits[17] = {0};
    for (int i = nd - 1; i >= 0; i--) {
        digits[i] = (uint32_t)(D % 10);
        D /= 10;
    }
    w[0] |= digits[0];
    for (int i = 1; i <= 8; i++) w[1] |= digits[i] << (4 * (8 - i));
    for (int i = 9; i <= 16; i++) w[2] |= digits[i] << (4 * (16 - i));
}

} // namespace fp
} // namespace m68k
