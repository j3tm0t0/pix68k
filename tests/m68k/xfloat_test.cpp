// FPU の CPU に依存しない層 (m68k::FpuCore と m68k::fp) の試験 (#627)。
//
// 期待値の出どころ:
// - fpu_vectors.inc: tools/gen_fpu_vectors.py が、実装とは別の方法 (Python の Fraction による正確な値と、decimal に
//   よる 80 桁以上の計算) で求めたもの。
// - fpu_fmovecr.inc: 同じスクリプト (fmovecr) が Decimal の 300 桁から求めた FMOVECR の値 (全部の精度と丸めの方向)。
// - fpu_packed.inc: tools/gen_fpu_packed.py が Fraction で求めたパック 10 進の変換。881UM 4.5 の FMOVE の k ファクタの
//   表の例 (12345.678765) を含む。
// - そのほかの個々の値: 資料の例 (881UM の節を注釈に書く) か、手で確かめられる正確な値。
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "m68k/fpu_core.h"

using m68k::FpuCore;
using namespace m68k::fp;

namespace {

int g_fail = 0;
int g_count = 0;

#define CHECK(cond, ...)                                                                                           \
    do {                                                                                                           \
        g_count++;                                                                                                 \
        if (!(cond)) {                                                                                             \
            g_fail++;                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                           \
            printf(__VA_ARGS__);                                                                                   \
            printf("\n");                                                                                          \
        }                                                                                                          \
    } while (0)

struct Vec {
    uint8_t op, mode;
    uint16_t sse;
    uint64_t sm;
    uint16_t dse;
    uint64_t dm;
    uint16_t rse;
    uint64_t rm;
    uint16_t exc;
    int tol;
};

const Vec VECS[] = {
#include "fpu_vectors.inc"
};

// 2 つの拡張精度の値の差 (最下位の単位で)。符号と指数が同じときだけ数える。違えば大きな値。
uint64_t ulpDiff(uint16_t ase, uint64_t am, uint16_t bse, uint64_t bm) {
    if (ase == bse) return am > bm ? am - bm : bm - am;
    // 指数が 1 違うとき (2 の累乗の境目) も 1 単位として数える。
    if ((ase ^ bse) == 0 || (ase & 0x8000) != (bse & 0x8000)) return ~0ull;
    const int ea = ase & 0x7fff, eb = bse & 0x7fff;
    if (ea == eb + 1 && am == 1ull << 63 && bm == ~0ull) return 1;
    if (eb == ea + 1 && bm == 1ull << 63 && am == ~0ull) return 1;
    return ~0ull;
}

void runVectors() {
    FpuCore core;
    int exact = 0, total = 0;
    for (const Vec& v : VECS) {
        core.fpcr_ = v.mode;
        core.fpsr_ = 0;
        core.fp_[1] = X{v.dse, v.dm};
        Ctx c = core.ctx();
        uint32_t cc;
        bool setCc;
        const bool ok = core.arith(v.op, X{v.sse, v.sm}, 1, c, cc, setCc);
        const X r = core.fp_[1];
        total++;
        const uint64_t d = ulpDiff(r.se, r.m, v.rse, v.rm);
        if (d == 0) exact++;
        const bool good = ok && d <= (uint64_t)v.tol && (c.exc & 0xff00) == v.exc;
        CHECK(good, "op %02x mode %02x src %04x:%016llx dst %04x:%016llx -> %04x:%016llx exc %04x, want %04x:%016llx exc %04x",
              v.op, v.mode, v.sse, (unsigned long long)v.sm, v.dse, (unsigned long long)v.dm, r.se,
              (unsigned long long)r.m, c.exc, v.rse, (unsigned long long)v.rm, v.exc);
    }
    printf("vectors: %d / %d exact\n", exact, total);
}

struct CrVec {
    uint8_t off, mode;
    uint16_t se;
    uint64_t m;
    uint16_t exc;
};

const CrVec CRVECS[] = {
#include "fpu_fmovecr.inc"
};

void runFmovecr() {
    FpuCore core;
    for (const CrVec& v : CRVECS) {
        core.fpcr_ = v.mode;
        core.fpsr_ = 0;
        Ctx c = core.ctx();
        core.fmovecr(v.off, 2, c);
        const X r = core.fp_[2];
        CHECK(r.se == v.se && r.m == v.m && (core.fpsr_ & 0xff00) == v.exc,
              "fmovecr %02x mode %02x -> %04x:%016llx exc %04x, want %04x:%016llx exc %04x", v.off, v.mode, r.se,
              (unsigned long long)r.m, core.fpsr_ & 0xff00, v.se, (unsigned long long)v.m, v.exc);
    }
}

struct PackedVec {
    int dir, rnd, k;
    uint16_t se;
    uint64_t m;
    uint32_t w0, w1, w2;
    uint16_t exc;
};

const PackedVec PACKED[] = {
#include "fpu_packed.inc"
};

void runPacked() {
    FpuCore core;
    int n = 0;
    for (const PackedVec& v : PACKED) {
        Ctx c;
        c.rnd = (uint8_t)v.rnd;
        n++;
        if (v.dir == 0) {
            uint32_t w[3] = {0, 0, 0};
            FpuCore::storeOperand(X{v.se, v.m}, 3, v.k & 0x7f, c, w);
            CHECK(w[0] == v.w0 && w[1] == v.w1 && w[2] == v.w2 && (c.exc & 0xff00) == v.exc,
                  "to packed %04x:%016llx k %d rnd %d -> %08x %08x %08x exc %04x, want %08x %08x %08x exc %04x", v.se,
                  (unsigned long long)v.m, v.k, v.rnd, w[0], w[1], w[2], c.exc, v.w0, v.w1, v.w2, v.exc);
        } else {
            const uint32_t w[3] = {v.w0, v.w1, v.w2};
            // FMOVE.P <ea>,FP0。SNaN を静かな NaN に直すのは arith
            uint32_t cc;
            bool setCc;
            core.arith(0x00, FpuCore::loadOperand(3, w, c), 0, c, cc, setCc);
            const X r = core.fp_[0];
            CHECK(r.se == v.se && r.m == v.m && (c.exc & 0xff00) == v.exc,
                  "from packed %08x %08x %08x rnd %d -> %04x:%016llx exc %04x, want %04x:%016llx exc %04x", v.w0, v.w1,
                  v.w2, v.rnd, r.se, (unsigned long long)r.m, c.exc, v.se, (unsigned long long)v.m, v.exc);
        }
    }
    printf("packed: %d\n", n);
}

struct RealFscale {
    X dst, src;
    int rnd;
    X want;
    uint32_t fpsr;
};
struct RealPackedOut {
    X x;
    int k, rnd;
    uint32_t w[3], fpsr;
};
struct RealPackedIn {
    uint32_t w[3];
    int rnd;
    X want;
    uint32_t fpsr;
};
struct RealMovecr {
    int off;
    uint32_t fpcr;
    X want;
    uint32_t fpsr;
};
#include "fpu882_real.inc"

// 本物の 68882 の結果と、値も FPSR (条件コード、EXC、AEXC) も同じこと (書き出しの 1E100 の 28 行は、値だけが違う)
void runReal882() {
    // 881UM 2.3.4: EXC から AEXC を作る (FPSR は 0 から始めている)
    auto withAexc = [](uint32_t exc) {
        exc &= 0xff00;
        uint32_t a = 0;
        if (exc & (EXC_BSUN | EXC_SNAN | EXC_OPERR)) a |= 0x80;
        if (exc & EXC_OVFL) a |= 0x40;
        if ((exc & EXC_UNFL) && (exc & EXC_INEX2)) a |= 0x20;
        if (exc & EXC_DZ) a |= 0x10;
        if (exc & (EXC_OVFL | EXC_INEX2 | EXC_INEX1)) a |= 0x08;
        return exc | a;
    };
    // 表の行が欠けていないこと (FPUMEAS が書き出す行の数。FMOVECR は $00〜$3F の 64 × 12 通り)
    const int rows[4] = {(int)(sizeof(REAL_FSCALE) / sizeof(REAL_FSCALE[0])),
                         (int)(sizeof(REAL_PACKED_OUT) / sizeof(REAL_PACKED_OUT[0])),
                         (int)(sizeof(REAL_PACKED_IN) / sizeof(REAL_PACKED_IN[0])),
                         (int)(sizeof(REAL_MOVECR) / sizeof(REAL_MOVECR[0]))};
    CHECK(rows[0] == 756, "real fscale: %d rows", rows[0]);
    CHECK(rows[1] == 728, "real fmove.p out: %d rows", rows[1]);
    CHECK(rows[2] == 100, "real fmove.p in: %d rows", rows[2]);
    CHECK(rows[3] == 768, "real fmovecr: %d rows", rows[3]);
    FpuCore core;
    auto start = [&](uint32_t fpcr) {
        core.fpcr_ = fpcr;
        core.fpsr_ = 0;
        Ctx c = core.ctx();
        c.hw882 = true;
        return c;
    };
    uint32_t cc;
    bool setCc;
    for (const RealFscale& t : REAL_FSCALE) {
        Ctx c = start((uint32_t)t.rnd << 4);
        core.fp_[0] = t.dst;
        core.arith(0x26, t.src, 0, c, cc, setCc);
        const X r = core.fp_[0];
        const uint32_t fpsr = cc | withAexc(c.exc);
        CHECK(r.se == t.want.se && r.m == t.want.m && fpsr == t.fpsr,
              "real fscale %04x:%016llx by %04x:%016llx rnd %d -> %04x:%016llx %08x, want %04x:%016llx %08x", t.dst.se,
              (unsigned long long)t.dst.m, t.src.se, (unsigned long long)t.src.m, t.rnd, r.se, (unsigned long long)r.m, fpsr,
              t.want.se, (unsigned long long)t.want.m, t.fpsr);
    }
    int known = 0;
    for (const RealPackedOut& t : REAL_PACKED_OUT) {
        // 1E100 の RZ と RM は、実機の変換の誤差なので合わせていない (docs/fpu.md)。実機は 1E+100 を書く。こちらは、
        // 書く桁が全部 9 の 9.99…E+99 になる。FPSR は実機と同じ
        uint32_t want[3] = {t.w[0], t.w[1], t.w[2]};
        if (t.x.se == 0x414b && t.x.m == 0x924d692ca61be758ull && (t.rnd == RND_Z || t.rnd == RND_M)) {
            known++;
            CHECK(t.w[0] == 0x01000001u && t.w[1] == 0 && t.w[2] == 0, "real 1E100 k %d rnd %d", t.k, t.rnd);
            const int digits = t.k >= 1 && t.k <= 17 ? t.k : 17;
            const uint64_t frac = digits == 1 ? 0 : 0x9999999999999999ull << (4 * (17 - digits));
            want[0] = 0x00990009u;
            want[1] = (uint32_t)(frac >> 32);
            want[2] = (uint32_t)frac;
        }
        Ctx c = start((uint32_t)t.rnd << 4);
        uint32_t w[3] = {0, 0, 0};
        FpuCore::storeOperand(t.x, 3, t.k & 0x7f, c, w);
        CHECK(w[0] == want[0] && w[1] == want[1] && w[2] == want[2] && withAexc(c.exc) == t.fpsr,
              "real fmove.p out %04x:%016llx k %d rnd %d -> %08x %08x %08x %04x, want %08x %08x %08x %04x", t.x.se,
              (unsigned long long)t.x.m, t.k, t.rnd, w[0], w[1], w[2], withAexc(c.exc), want[0], want[1], want[2], t.fpsr);
    }
    CHECK(known == 28, "real fmove.p out: %d rows of 1E100", known);
    for (const RealPackedIn& t : REAL_PACKED_IN) {
        Ctx c = start((uint32_t)t.rnd << 4);
        core.arith(0x00, FpuCore::loadOperand(3, t.w, c), 0, c, cc, setCc);
        const X r = core.fp_[0];
        const uint32_t fpsr = cc | withAexc(c.exc);
        CHECK(r.se == t.want.se && r.m == t.want.m && fpsr == t.fpsr,
              "real fmove.p in %08x %08x %08x rnd %d -> %04x:%016llx %08x, want %04x:%016llx %08x", t.w[0], t.w[1], t.w[2],
              t.rnd, r.se, (unsigned long long)r.m, fpsr, t.want.se, (unsigned long long)t.want.m, t.fpsr);
    }
    for (const RealMovecr& t : REAL_MOVECR) {
        Ctx c = start(t.fpcr);
        core.fmovecr882(t.off, 0, c);
        const X r = core.fp_[0];
        const uint32_t fpsr = (core.fpsr_ & 0x0f000000u) | withAexc(c.exc);
        CHECK(r.se == t.want.se && r.m == t.want.m && fpsr == t.fpsr,
              "real fmovecr %02x fpcr %02x -> %04x:%016llx %08x, want %04x:%016llx %08x", t.off, t.fpcr, r.se,
              (unsigned long long)r.m, fpsr, t.want.se, (unsigned long long)t.want.m, t.fpsr);
    }
    // 大きな負の指数 (測っていない)。本当の値との差は、累乗を作るときの誤差の範囲 (16 ulp) に収まる
    for (int e = 17; e <= 999; e += 7) {
        const uint32_t w[3] = {0x40000001u | (uint32_t)(e / 100) << 24 | (uint32_t)(e / 10 % 10) << 20 | (uint32_t)(e % 10) << 16,
                               0x23456789u, 0x01234567u};
        for (int rnd = 0; rnd < 4; rnd++) {
            Ctx c = start((uint32_t)rnd << 4), d = c;
            d.hw882 = false;
            const X a = FpuCore::loadOperand(3, w, c), b = FpuCore::loadOperand(3, w, d);
            const int64_t diff = (int64_t)(a.m - b.m);
            CHECK(a.se == b.se && diff >= -16 && diff <= 16, "fmove.p in E-%d rnd %d diff %lld", e, rnd, (long long)diff);
        }
    }
}

// 個々の値 (資料の節と、手で確かめられる正確な値)。
void runSpecific() {
    FpuCore core;
    // 881UM 2.3.2: FMOD の商のバイトは商の下位 7 ビットと符号。a = 3 (2^33 + 5)、b = 3 なら商は 2^33 + 5 で、下位 7 ビットは 5。
    // 指数の差が 32 以上なので、商を 64 ビットずつ求める所を通る。
    {
        const uint64_t n = (1ull << 33) + 5, a = 3 * n;
        const int lz = __builtin_clzll(a);
        core.fpcr_ = 0;
        core.fpsr_ = 0;
        core.fp_[1] = X{(uint16_t)(0x3fff + 63 - lz), a << lz};
        Ctx c = core.ctx();
        uint32_t cc;
        bool setCc;
        core.arith(0x21, X{0x4000, 0xc000000000000000ull}, 1, c, cc, setCc); // FMOD #3
        CHECK((core.fpsr_ >> 16 & 0xff) == 5 && core.fp_[1].m == 0, "fmod quotient %02x", core.fpsr_ >> 16 & 0xff);
    }
    // 881UM 表 6-2、060UM 表 6-12: 静かな NaN を B / W / L に書くと OPERR。SNaN は SNAN だけ。
    {
        Ctx c;
        uint32_t w[3] = {0, 0, 0};
        FpuCore::storeOperand(X{0x7fff, 0xc000000000000000ull}, 0, 0, c, w);
        CHECK((c.exc & 0xff00) == EXC_OPERR, "qnan to L exc %04x", c.exc);
        Ctx d;
        FpuCore::storeOperand(X{0x7fff, 0x8000000000000001ull}, 6, 0, d, w);
        CHECK((d.exc & 0xff00) == EXC_SNAN, "snan to B exc %04x", d.exc);
    }
    // 881UM 4.5 FSCALE: ソースの絶対値が 2^14 以上なら、必ずオーバーフローかアンダーフロー。足した指数が範囲に入っても
    // 同じ。結果は 6.1.4 / 6.1.5 の、丸めの向きの表のとおり (拡張精度は runReal882 の実測でも見る。S と D は測っていない)。
    {
        const X big = {0x400d, 0x8000000000000000ull}, below = {0x400c, 0xfffc000000000000ull}; // 2^14、2^14 - 1
        const uint64_t top[3] = {~0ull, 0xffffff0000000000ull, 0xfffffffffffff800ull};         // X、S、D の最大値の仮数
        const uint16_t topExp[3] = {0x7ffe, 0x3fff + 127, 0x3fff + 1023};
        const uint64_t least[3] = {1, 1ull << 63, 1ull << 63}; // 最小の非正規化数
        const uint16_t leastExp[3] = {0, 0x3fff - 149, 0x3fff - 1074};
        for (int prec = 0; prec < 3; prec++)
            for (int rnd = 0; rnd < 4; rnd++)
                for (int neg = 0; neg < 2; neg++)
                    for (int down = 0; down < 2; down++) {
                        // 2^-100 × 2^16384 と 2^100 × 2^-16384 (拡張精度ならどちらも表せる値)
                        const uint16_t sign = neg ? 0x8000 : 0;
                        core.fpcr_ = (uint32_t)(prec << 6 | rnd << 4);
                        core.fpsr_ = 0;
                        core.fp_[1] = X{(uint16_t)(sign | (0x3fff + (down ? 100 : -100))), 1ull << 63};
                        Ctx c = core.ctx();
                        uint32_t cc;
                        bool setCc;
                        core.arith(0x26, X{(uint16_t)(big.se | (down ? 0x8000 : 0)), big.m}, 1, c, cc, setCc);
                        const bool away = rnd == (neg ? RND_M : RND_P);
                        X want;
                        if (down) want = away ? X{(uint16_t)(sign | leastExp[prec]), least[prec]} : X{sign, 0};
                        else if (away || rnd == RND_N) want = X{(uint16_t)(sign | 0x7fff), 0};
                        else want = X{(uint16_t)(sign | topExp[prec]), top[prec]};
                        const X r = core.fp_[1];
                        CHECK(r.se == want.se && r.m == want.m, "fscale prec %d rnd %d neg %d down %d -> %04x:%016llx", prec,
                              rnd, neg, down, r.se, (unsigned long long)r.m);
                        CHECK((c.exc & (EXC_OVFL | EXC_UNFL)) == (down ? EXC_UNFL : EXC_OVFL),
                              "fscale prec %d rnd %d neg %d down %d exc %04x", prec, rnd, neg, down, c.exc);
                        // 例外のオペランドは中間結果で、指数のバイアスを $6000 だけずらしたもの (6.1.4、6.1.5)
                        if (prec == 0)
                            CHECK(c.eop.se == (sign | (down ? 0x3fff - 16284 + 0x6000 : 0x3fff + 16284 - 0x6000)) &&
                                      c.eop.m == 1ull << 63,
                                  "fscale eop %04x:%016llx", c.eop.se, (unsigned long long)c.eop.m);
                    }
        // 2^14 - 1 なら、範囲に入る結果はそのまま
        core.fpcr_ = 0;
        core.fp_[1] = X{0x3fff - 100, 1ull << 63};
        Ctx c = core.ctx();
        uint32_t cc;
        bool setCc;
        core.arith(0x26, below, 1, c, cc, setCc);
        CHECK(core.fp_[1].se == 0x3fff + 16283 && core.fp_[1].m == 1ull << 63 && !(c.exc & 0xff00),
              "fscale 2^14-1 -> %04x exc %04x", core.fp_[1].se, c.exc);
    }
}

} // namespace

int main() {
    runVectors();
    runPacked();
    runReal882();
    runFmovecr();
    runSpecific();
    printf("%d checks, %d failed\n", g_count, g_fail);
    return g_fail ? 1 : 0;
}
