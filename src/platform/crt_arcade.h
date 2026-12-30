// 画面の効果 arcade_crt (pix68k.cfg の video_filter=arcade_crt): ブラウン管の光の点と、まわりに広がる光。
//   - 1 ドットを横に R、G、B の 3 つの光の点に分け (すき間は弱い光)、行の上下をなめらかに暗くする。明るいドットほど太い
//   - 隣のドットと少し溶け合う
//   - 明るいところの光が、まわり数十ドットに、離れるほど弱く広がる (黒地の文字のまわりがぼーっと光る)
// 掛けるのは表示に写すときだけで、X68000 の画面は変えない。scanline、curve、mask とは一緒に掛けない (arcade_crt が優先)。
//
// 計算 (明るさは光の量 (ガンマ 2.2 を外した値) で足し合わせる):
//   A(行, 表示の桁)  元の 1 行を横に広げたもの。左右のドットを混ぜ (mix)、光の点の形 (profile) を掛ける
//   base             A を縦に 4 行分足したもの。行からの距離 d の重み exp(-(d / s)^2 / 2) の s は明るいほど大きい。明るさごとの
//                    指数は画素ごとに計算できないので、A * 重み(A) を c0 * A + c1 * A^2 で近似する (c0 と c1 は表示の行ごとの表)
//   near             1.2 ドットほどの狭いにじみ。元の大きさの絵を 1-6-15-20-15-6-1 で混ぜる
//   halo             広い光。元の絵を 128x128 ほどに縮め、幅の違う 3 つのぼかし (箱型を 3 回ずつ) を足し、双線形で広げる
//   表示 = 詰めて 8 ビットに戻す(min(base, 1) + あふれた光 + near + halo)。8 ビットにするときに、画素の位置だけで決まる
//   乱れを足して、暗いところの縞を防ぐ (フレームごとには変えないので、止まった絵はちらつかない)
//
// 広い光は変わっていない行にも届く。前に写したときの halo (縮めた絵。整数) を持っておき、表示の行が使う元の行か halo の行の
// どちらかが 1 でも変わったら書き直す。どのフレームでも、すべての行を書いたときと同じ絵になる (tests/unit/crt_arcade_test.cpp)。
//
// 行の計算は 3 通りある。使うのは浮動小数の 2 つで、16 ビットの版 (PIX68K_ARCADE_CRT_FP16) は、その NEON の命令がある CPU
// (Cortex-A76 の Pi 5、Apple シリコン) 向けのビルドに入る。AVX2 の版 (PIX68K_ARCADE_CRT_X86。platform/crt_arcade_x86.h) は
// x86_64 向けのビルドに入り、CPU が AVX2、FMA、F16C に対応しているときに使う。もう 1 つの固定小数の版は SIMD を使わず、遅い。
// 効果を選べない機種でもビルドできるようにするのと、どのコンパイラでも同じ絵になるので、試験で比べる元にするために残してある。
// 固定小数の版と浮動小数の版の絵の差は、8 ビットで平均 0.2 段より小さい。
// 表は、どちらの版でも浮動小数で作る。例外、RTTI、STL、libm は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "platform/crt_effect.h"
#include "platform/frame_scale.h"

#if defined(PIX68K_CRT_NEON) && defined(__ARM_FEATURE_FP16_VECTOR_ARITHMETIC)
#define PIX68K_ARCADE_CRT_FP16 1
#endif
// PIX68K_ARCADE_CRT_NO_AVX2 を定義すると、x86_64 でも固定小数の版だけにする (試験で確かめるため)
#if defined(__x86_64__) && !defined(PIX68K_ARCADE_CRT_NO_AVX2)
#define PIX68K_ARCADE_CRT_X86 1
#include <cpuid.h>
#include <immintrin.h>
#endif

namespace platform {

#if defined(PIX68K_ARCADE_CRT_X86)
// この CPU と OS で AVX2 の版を使えるか
inline bool cpuHasAvx2() {
    static const bool has = [] {
        unsigned a = 0, b = 0, c = 0, d = 0;
        __builtin_cpu_init();
        return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __get_cpuid(1, &a, &b, &c, &d) &&
               (c & bit_F16C) != 0;
    }();
    return has;
}
#endif

// ホスト版で選べるか。固定小数の版は 1 フレームの時間に収まらないので、浮動小数の版を使えるときだけ
inline bool arcadeCrtOnHost() {
#if defined(PIX68K_ARCADE_CRT_FP16)
    return true;
#elif defined(PIX68K_ARCADE_CRT_X86)
    return cpuHasAvx2();
#else
    return false;
#endif
}

// 見た目の強さ (調整するときは、ここだけを変える)
struct ArcadeCrtParams {
    double halo = 0.19;       // 広い光の強さ (見本の「弱」は 0.12、「中」は 0.28)。0.5 まで
    // 広い光だけを弱める倍率 (arcadeCrtParams() が決める)。glow は見え方 (8 ビットの値) での比で、光の量は glow^2.2 倍。
    // share は CPU 版だけの調整 (GPU 版 (crt_gpu.h) の、黒地に出る光の平均に合わせる)
    double glow = 1, share = 1;
    double haloSigma[3] = {3, 10, 24};         // 広い光の 3 つの幅 (表示の幅の 1/256 を 1 とする)
    double haloWeight[3] = {.45, .33, .22};    // その重み
    double gapX = 0.60;       // 光の点のすき間の明るさ
    double dotWidth = 0.19;   // 光の点の幅 (ドット)
    double mix = 0.33;        // 左右のドットとの混ざり (ドット)
    double beam = 0.40;       // 1 行の縦の太さ (行)
    double beamGrow = 0.35;   // 明るい行が太くなる割合
    double fill = 0.35;       // 明るいドットのすき間が埋まる割合
    double near = 0.05;       // 狭いにじみ
    // 全体の明るさを元の絵に合わせる倍率 (明るさ L の画素に gain0 + gain1 * L)。見本は 1 枚ごとに平均を測って決めているが、
    // 動く絵で毎フレーム変えると画面全体が明滅し、すべての行を書き直すことになるので、決めた値にする
    double gain0 = 1.13, gain1 = -0.05;
    double nearGain = 0.70;   // 狭いにじみの元にする絵の明るさ (点に分けて暗くなったぶん。ガンマの掛かった値で)
    double haloGain0 = 0.91, haloGain1 = 0.28; // 広い光の元にする絵の明るさ (上と同じ形)
};

// arcade_crt_glow= の値ごとの倍率 (crt_preset.h の kArcadeGlowNames と同じ順)。strong は v0.2.15 までの絵
static constexpr struct { double glow, share; } kArcadeGlowLevels[ARCADE_GLOW_COUNT] = {{0.5, 1.26}, {1, 1}};
inline ArcadeCrtParams arcadeCrtParams(int glow) {
    ArcadeCrtParams p;
    const auto& v = kArcadeGlowLevels[glow >= 0 && glow < ARCADE_GLOW_COUNT ? glow : ARCADE_GLOW_NORMAL];
    p.glow = v.glow;
    p.share = v.share;
    return p;
}

static constexpr int kArcadeCrtGrid = 128;   // 広い光の縮めた絵の、縦と横の大きさの目安
static constexpr int kArcadeCrtMaxGrid = 200;
static constexpr int kArcadeCrtNoise = 64;   // 乱れの表の大きさ

namespace arcade_crt_detail {
inline double expd(double x) {
    if (x < -700) return 0;
    const double ln2 = 0.693147180559945309;
    int k = (int)(x / ln2);
    const double r = x - k * ln2;
    double t = 1, s = 1;
    for (int i = 1; i < 18; i++) s += (t *= r / i);
    for (; k > 0; k--) s *= 2;
    for (; k < 0; k++) s *= 0.5;
    return s;
}
inline double logd(double x) { // x > 0
    int k = 0;
    while (x > 1.5) x *= 0.5, k++;
    while (x < 0.75) x *= 2, k--;
    const double y = (x - 1) / (x + 1), y2 = y * y;
    double t = y, s = 0;
    for (int i = 1; i < 40; i += 2) s += t / i, t *= y2;
    return 2 * s + k * 0.693147180559945309;
}
inline double powd(double x, double p) { return x <= 0 ? 0 : expd(p * logd(x)); }
inline int roundd(double x) { return (int)(x < 0 ? x - 0.5 : x + 0.5); }
inline int16_t q15(double x) {
    const int v = roundd(x * 32768);
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}
// Q15 の掛け算 (四捨五入)
inline int mulh(int a, int b) {
    const int v = (a * b + 0x4000) >> 15;
    return v > 32767 ? 32767 : v;
}
#if defined(PIX68K_ARCADE_CRT_FP16)
// 16 ビットの浮動小数の版: 作業場所と重みの表は同じ大きさなので、int16_t の置き場に浮動小数を置く
typedef float16x8_t F8;
inline int16_t f16bits(double x) {
    const __fp16 f = (__fp16)x;
    int16_t b;
    __builtin_memcpy(&b, &f, 2);
    return b;
}
inline int16_t coef(double x) { return f16bits(x); }
static constexpr double kFpOne = 16384; // 表示する光の量の 1.0 (暗いところも桁落ちしないよう、大きい数にする)
// x^(1 / 2.2) (x は 1 から 2) = kEncScale * (kEncTop - (x - kEncMid)^2)。8 ビットの値で最大 0.17 の誤差
static constexpr double kEncScale = 0.0704540, kEncMid = 4.11724, kEncTop = 23.9200;
// x^2.2 (x は 0 から 1) = x^2 * (3 次式)。8 ビットの値に直して最大 0.39 の誤差
static constexpr float kLin[4] = {0.508728f, 1.269604f, -1.363020f, 0.588028f};
// 8 ビットの色を 0 から 255 の浮動小数にする (0x64xx は 1024 + xx)
inline F8 widen(uint8x16_t v, bool high) {
    const uint8x16_t k = vdupq_n_u8(0x64);
    return vsubq_f16(vreinterpretq_f16_u8(high ? vzip2q_u8(v, k) : vzip1q_u8(v, k)), vdupq_n_f16(1024));
}
#if defined(__GNUC__) && !defined(__clang__)
#define PIX68K_ARCADE_CRT_UNROLL _Pragma("GCC unroll 8")
#else
#define PIX68K_ARCADE_CRT_UNROLL _Pragma("clang loop unroll(full)")
#endif
inline F8 loadF(const void* p) { return vreinterpretq_f16_u16(vld1q_u16((const uint16_t*)p)); }
inline void storeF(void* p, F8 v) { vst1q_u16((uint16_t*)p, vreinterpretq_u16_f16(v)); }
#else
#endif
#if defined(PIX68K_ARCADE_CRT_X86)
static constexpr double kFpOne = 16384; // 表示する光の量の 1.0 (16 ビットの版と同じ)
static constexpr double kEncScale = 0.0704540, kEncMid = 4.11724, kEncTop = 23.9200;
static constexpr float kLin[4] = {0.508728f, 1.269604f, -1.363020f, 0.588028f};
#endif
inline int32_t mulh32(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b + (1ll << 30)) >> 31); }
inline int sat16(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

// 箱型のぼかし 1 回: 真ん中の 2r + 1 個に ci、その外の 1 個ずつに ce を掛けて足す (1.0 は 2^31)
struct Box {
    int r = 0;
    int32_t ci = 0, ce = 0;
};
} // namespace arcade_crt_detail

// 写す役のコアだけが触る。arcadeCrtBytes() のメモリを arcadeCrtInit() で渡し、arcadeCrtBuild() で大きさを決める
struct ArcadeCrtMap {
    int maxW = 0, maxSrcW = 0, maxH = 0;
    bool inited = false, valid = false;
    int srcW = 0, srcH = 0, dstW = 0, dstH = 0;
    // 大きさによらない表
    int16_t lin[256];       // 8 ビットの色の光の量 (Q15)
    uint16_t haloLin[256];  // 広い光の元にする光の量 (Q16)
    int16_t fillA, fillB;   // fill * v^2.5 を v^2 * (fillA + fillB * v) で近似 (Q15)
    int16_t linN[3];        // x^2.2 を x^2 * (linN[0] + linN[1] * x + linN[2] * x^2) で近似 (Q14)
    int16_t enc[4];         // 8 ビットに戻す式 (下の encode())
    int16_t encF[16];       // 2^(-n / 2.2) * 32640
    int16_t mixW[3][3];     // 色ごとの、左、真ん中、右の重み (Q15)
    int16_t one;            // base の 1.0 (Q14。広い光の分だけ小さい)
    int16_t nearC;          // near の倍率
    uint8_t noise[kArcadeCrtNoise][kArcadeCrtNoise + 16];
#if defined(PIX68K_ARCADE_CRT_FP16) || defined(PIX68K_ARCADE_CRT_X86)
    // 浮動小数の版の値 (ビットの並び)
    int16_t fMix[3][3], fFill[2], fNearLin[3], fOne, fNearC, fSpill;
    int16_t fNoise[kArcadeCrtNoise][kArcadeCrtNoise + 16]; // -0.5 から 0.5
#endif
#if defined(PIX68K_ARCADE_CRT_FP16)
    uint8_t fEncT[64]; // 2 の累乗ごとの倍率 (下の 8 ビットが 32 個、上の 8 ビットが 32 個)
#endif
#if defined(PIX68K_ARCADE_CRT_X86)
    float encLo[8], encHi[8]; // 2 の累乗ごとの倍率 (指数の下の 3 ビットと、その上)
    bool avx2 = false;        // AVX2 の版を使う (arcadeCrtInit() が決める)
#endif
    // 表と作業場所が、浮動小数の版の形か
    bool floating() const {
#if defined(PIX68K_ARCADE_CRT_FP16)
        return true;
#elif defined(PIX68K_ARCADE_CRT_X86)
        return avx2;
#else
        return false;
#endif
    }
    // 大きさごとの表
    uint16_t* blockA = nullptr;  // 8 画素ごとの、元の桁の始まり
    uint8_t* shufA = nullptr;    // 8 画素ごとの、始まりからの位置 (バイト。16 個)
    int16_t* wP0 = nullptr;      // [色][桁] 光の点の重み (元の桁とその右、v と fill の分)
    int16_t* wP1 = nullptr;
    int16_t* wU0 = nullptr;
    int16_t* wU1 = nullptr;
    uint16_t* blockN = nullptr;  // near と同じ形の双線形
    uint8_t* shufN = nullptr;
    int16_t* wN0 = nullptr;
    int16_t* wN1 = nullptr;
    int16_t* rowTap = nullptr;   // [行] 4 行のうちの最初 (-2 から)
    int16_t* rowC = nullptr;     // [行][8] c0 と c1 (4 行分。Q14)
    int16_t* rowT = nullptr;     // [行] near と halo の、次の行の重み (Q15)
    // 広い光
    double glow = 1, share = 1; // ArcadeCrtParams の値
    int gw = 0, gh = 0, kx = 1, ky = 1;
    int32_t cellRecip = 0;
    arcade_crt_detail::Box box[3][2][3]; // [幅][横、縦][回]
    uint16_t* blockU = nullptr;    // halo を横に広げる双線形 (浮動小数の版)
    uint8_t* shufU = nullptr;
    int16_t* wU = nullptr;
    int32_t weight[3];             // 重み * halo (Q31)
    int16_t* hx = nullptr;         // [桁] 横の双線形の重み (Q12)
    uint16_t* segX = nullptr;      // [ます目 + 1] そのます目と右のます目の間を使う桁の始まり
    int32_t* g0 = nullptr;         // 縮めた絵 [行][桁][4]
    int32_t* g1 = nullptr;
    int32_t* g2 = nullptr;
    int32_t* g3 = nullptr;         // 縦横さらに半分にした絵
    int32_t* gOut = nullptr;       // できた halo (Q18)
    uint8_t* gridDirty = nullptr;  // halo の行が変わったか
    uint16_t* srcDirty = nullptr;  // 元の行が変わったかの数の累計
    // 1 行ずつの作業場所 (番号は元の行。-100 なら空)。
    // 浮動小数の版の aBuf、hBuf、uBuf は [番号][8 画素ごと][色][8] に並べる (同時に読む場所の数を減らすと、Cortex-A76 が
    // 先読みできて速い)。aBuf は A だけで、A^2 は使うところで計算する
    int16_t* aBuf = nullptr;       // [4][色][2][桁] A と A^2
    int16_t* nBuf = nullptr;       // [8][色][元の桁] near の横だけ済んだもの
    int16_t* hBuf = nullptr;       // [4][色][桁] near + halo (Q16)
    uint16_t* uBuf = nullptr;      // [4][色][桁] halo を横に広げたもの (Q17)
    int16_t* tmp = nullptr;        // [12][元の桁]
    int aTag[4], nTag[8], hTag[4], uTag[4];
    int aStride = 0, sStride = 0;
    uint32_t serial = 0;           // 表を作り直すたびに増える
    // arcadeCrtPrepare() が済んで、presentArcadeCrt() がまだか。preparedAll は、すべての行を書くか
    bool prepared = false, preparedAll = false;

    bool matches(int sw, int sh, int dw, int dh) const { return valid && tried(sw, sh, dw, dh); }
    // 最後に作ろうとした大きさ (作れなかったものを、フレームごとに作り直さないため)
    bool tried(int sw, int sh, int dw, int dh) const {
        return srcW == sw && srcH == sh && dstW == dw && dstH == dh;
    }
};

// 前に写したときの広い光。フレームバッファ 1 枚に 1 つ (FrameRowCache と組)
struct ArcadeCrtShown {
    int32_t* halo = nullptr; // arcadeCrtShownBytes()
    uint32_t* sums = nullptr; // 元の 1 行ごとの、halo のます目ごとの和 [元の行][ます目][4]
    int rows = 0;             // sums の行数
    bool valid = false;
};

static constexpr size_t kArcadeCrtGridInts = (size_t)(kArcadeCrtMaxGrid + 1) * (kArcadeCrtMaxGrid + 1) * 4;
inline size_t arcadeCrtShownBytes(int maxSrcH) {
    return kArcadeCrtGridInts * 4 + (size_t)maxSrcH * (kArcadeCrtMaxGrid + 1) * 4 * 4 + 32;
}
inline void arcadeCrtShownInit(ArcadeCrtShown& s, void* mem, int maxSrcH) {
    uint8_t* p = (uint8_t*)(((uintptr_t)mem + 15) & ~(uintptr_t)15);
    s.halo = (int32_t*)p;
    s.sums = (uint32_t*)(p + kArcadeCrtGridInts * 4);
    s.rows = maxSrcH;
    s.valid = false;
}

namespace arcade_crt_detail {
inline int strideW(int w) { return ((w + 15) & ~7) + 8; }
struct Taker {
    uintptr_t& p;
    template <class T> void operator()(T*& q, size_t n) {
        q = (T*)p;
        p += (n * sizeof(T) + 15) & ~(size_t)15;
    }
};
// 1 行ずつの作業場所
inline void takeWork(ArcadeCrtMap& m, Taker& take, size_t w, size_t sw) {
    take(m.aBuf, w * 4 * 3 * 2);
    take(m.nBuf, sw * 8 * 3);
    take(m.hBuf, w * 4 * 3);
    take(m.uBuf, w * 4 * 3);
    take(m.tmp, sw * 12);
}
// メモリの切り出し (base が 0 なら大きさを数えるだけ)。使う大きさを返す
inline size_t layout(ArcadeCrtMap& m, uintptr_t base, int maxW, int maxH, int maxSrcW) {
    uintptr_t p = (base + 15) & ~(uintptr_t)15;
    const size_t w = (size_t)strideW(maxW), sw = (size_t)strideW(maxSrcW + 16), h = (size_t)maxH;
    Taker take{p};
    take(m.blockA, w / 8);
    take(m.shufA, w * 2);
    take(m.wP0, w * 12);
    if (m.floating()) // [8 画素ごと][色][wP0、wP1、wU0、wU1][8]
        m.wP1 = m.wP0 + 8, m.wU0 = m.wP0 + 16, m.wU1 = m.wP0 + 24;
    else
        m.wP1 = m.wP0 + w * 3, m.wU0 = m.wP0 + w * 6, m.wU1 = m.wP0 + w * 9;
    take(m.blockN, w / 8);
    take(m.shufN, w * 2);
    take(m.wN0, w);
    take(m.wN1, w);
    take(m.blockU, w / 8);
    take(m.shufU, w * 2);
    take(m.wU, w);
    take(m.rowTap, h);
    take(m.rowC, h * 8);
    take(m.rowT, h);
    take(m.hx, w);
    take(m.segX, (size_t)kArcadeCrtMaxGrid + 2);
    take(m.g0, kArcadeCrtGridInts);
    take(m.g1, kArcadeCrtGridInts);
    take(m.g2, kArcadeCrtGridInts);
    take(m.g3, kArcadeCrtGridInts);
    take(m.gOut, kArcadeCrtGridInts);
    take(m.gridDirty, (size_t)kArcadeCrtMaxGrid + 1);
    take(m.srcDirty, (size_t)kCrtMaxSrc + 1);
    takeWork(m, take, w, sw);
    m.aStride = (int)w;
    m.sStride = (int)sw;
    return p - base;
}
} // namespace arcade_crt_detail

// ArcadeCrtMap は 16KB ほどあるので、呼び手のスタックに重ねて置かせない (noinline)
__attribute__((noinline)) inline size_t arcadeCrtBytes(int maxW, int maxH, int maxSrcW) {
    ArcadeCrtMap m;
    return arcade_crt_detail::layout(m, 0, maxW, maxH, maxSrcW) + 32;
}

// ---- 行の計算を 2 つのコアで分ける ----
//
// 写す役のコアが、広い光を作ったあとで表示の行を kArcadeCrtChunks 個の組に分けて出し、自分でも 1 組ずつ計算する。もう 1 つの
// コアは、手が空いているときに arcadeCrtHelp() を呼ぶと、残っている組を 1 つ計算して戻る。来なければ写す役のコアが全部を
// 計算するので、手伝うコアが別の仕事で止まっていても遅くなるだけで、待たされない (取られた 1 組が終わるのは待つ)。
// 絵は、だれがどの組を計算しても同じ
// 組を小さくすると、手伝うコアがほかの仕事に戻るまでが短くなるが、組の初めの行に要る元の行を計算し直す時間が増える。
// 24 組なら 1 組は Pi 5 で 0.5ms ほどで、計算し直す分は全体の 5% より小さい
static constexpr uint32_t kArcadeCrtChunks = 24;

struct ArcadeCrtPool {
    ArcadeCrtMap map;               // 手伝うコアの作業場所 (表は写す役のコアのものを使う)
    uint32_t* line = nullptr;      // 1 行。nullptr なら手伝いは使わない
    void (*run)(void* job, ArcadeCrtMap& m, uint32_t* line, uint32_t chunk) = nullptr;
    void* job = nullptr;
    uint32_t state = kArcadeCrtChunks; // 上の 24 ビットが回の番号、下の 8 ビットが次の組
    uint32_t done = 0;             // 手伝うコアが終えた組の数
    uint32_t helped = 0;           // 手伝った組の数の累計 (ログ用)
};

__attribute__((noinline)) inline size_t arcadeCrtPoolBytes(int maxW, int maxSrcW) {
    ArcadeCrtMap m;
    uintptr_t p = 0;
    arcade_crt_detail::Taker take{p};
    const size_t w = (size_t)arcade_crt_detail::strideW(maxW);
    arcade_crt_detail::takeWork(m, take, w, (size_t)arcade_crt_detail::strideW(maxSrcW + 16));
    return p + w * 4 + 32;
}
inline void arcadeCrtPoolInit(ArcadeCrtPool& q, void* mem, int maxW, int maxSrcW) {
    uintptr_t p = ((uintptr_t)mem + 15) & ~(uintptr_t)15;
    arcade_crt_detail::Taker take{p};
    const size_t w = (size_t)arcade_crt_detail::strideW(maxW);
    arcade_crt_detail::takeWork(q.map, take, w, (size_t)arcade_crt_detail::strideW(maxSrcW + 16));
    take(q.line, w);
}

namespace arcade_crt_detail {
// 次の組を取る。残っていなければ kArcadeCrtChunks
inline uint32_t takeChunk(ArcadeCrtPool& q) {
    uint32_t s = __atomic_load_n(&q.state, __ATOMIC_ACQUIRE);
    while ((s & 0xff) < kArcadeCrtChunks)
        if (__atomic_compare_exchange_n(&q.state, &s, s + 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return s & 0xff;
    return kArcadeCrtChunks;
}
} // namespace arcade_crt_detail

// 手伝うコアが呼ぶ。計算したら true。写す役のコアは、取られた組が終わるまで次に進まないので、q.job と表は変わらない
inline bool arcadeCrtHelp(ArcadeCrtPool& q) {
    const uint32_t c = arcade_crt_detail::takeChunk(q);
    if (c >= kArcadeCrtChunks) return false;
    q.run(q.job, q.map, q.line, c);
    __atomic_fetch_add(&q.helped, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&q.done, 1u, __ATOMIC_RELEASE);
    return true;
}

// 大きさによらない表を作る。mem は arcadeCrtBytes() バイト
inline void arcadeCrtInit(ArcadeCrtMap& m, void* mem, int maxW, int maxH, int maxSrcW) {
    using namespace arcade_crt_detail;
#if defined(PIX68K_ARCADE_CRT_X86)
    m.avx2 = cpuHasAvx2();
#endif
    layout(m, (uintptr_t)mem, maxW, maxH, maxSrcW);
    m.maxW = maxW;
    m.maxH = maxH;
    m.maxSrcW = maxSrcW;
    m.valid = false;
    m.inited = false;
}

#if defined(PIX68K_ARCADE_CRT_X86)
} // namespace platform
#include "platform/crt_arcade_x86.h"
namespace platform {
#endif

namespace arcade_crt_detail {
// 重みの表の値 (浮動小数の版は半精度、固定小数の版は Q15)
inline int16_t tableCoef(const ArcadeCrtMap& m, double x) {
#if defined(PIX68K_ARCADE_CRT_FP16)
    (void)m;
    return coef(x);
#elif defined(PIX68K_ARCADE_CRT_X86)
    return (m.avx2) ? x86::f16bits(x) : q15(x);
#else
    (void)m;
    return q15(x);
#endif
}

inline void initTables(ArcadeCrtMap& m, const ArcadeCrtParams& p) {
    for (int i = 0; i < 256; i++) {
        const double l = powd(i / 255.0, 2.2);
        m.lin[i] = q15(l);
        const double hl = l * (p.haloGain0 + p.haloGain1 * l) * 65536;
        m.haloLin[i] = (uint16_t)(hl > 65535 ? 65535 : roundd(hl));
    }
    // fill * v^2.5 = v^2 * (a + b * v): v が 0.4 と 1 で合わせる
    {
        const double y0 = powd(0.4, 0.5), b = (1 - y0) / 0.6;
        m.fillA = q15(p.fill * (1 - b));
        m.fillB = q15(p.fill * b);
    }
    // x^0.2 = a + b * x + c * x^2: x が 0.1、0.5、1 で合わせる
    {
        const double y0 = powd(0.1, 0.2), y1 = powd(0.5, 0.2), d0 = (y1 - y0) / 0.4, d1 = (1 - y1) / 0.5;
        const double c = (d1 - d0) / 0.9;
        m.linN[0] = q15((y0 - 0.1 * d0 + 0.05 * c) / 2);
        m.linN[1] = q15((d0 - 0.6 * c) / 2);
        m.linN[2] = q15(c / 2);
    }
    // 8 ビットに戻す: 先頭の 0 の数 n と、残り m = (1 + t) / 2 に分け、m^(1 / 2.2) を t の 3 次式 (両端でちょうど合う) で、
    // 2^(-n / 2.2) を表で計算する
    {
        const double x[4] = {0, 0.25, 0.75, 1};
        double d[4];
        for (int i = 0; i < 4; i++) d[i] = powd((1 + x[i]) / 2, 1 / 2.2);
        for (int k = 1; k < 4; k++)
            for (int i = 3; i >= k; i--) d[i] = (d[i] - d[i - 1]) / (x[i] - x[i - k]);
        // ニュートンの形 d0 + (t - x0)(d1 + (t - x1)(d2 + (t - x2) d3)) を t の多項式に直す (x0 = 0)
        m.enc[0] = q15(d[0]);
        m.enc[1] = q15(d[1] - x[1] * (d[2] - x[2] * d[3]));
        m.enc[2] = q15(d[2] - x[2] * d[3] - x[1] * d[3]);
        m.enc[3] = q15(d[3]);
        for (int n = 0; n < 16; n++) m.encF[n] = (int16_t)roundd(32640 * powd(2, -n / 2.2));
    }
    for (int c = 0; c < 3; c++) {
        const double cen = (c + 0.5) / 3;
        double w[7], sum = 0;
        for (int j = -3; j <= 3; j++) {
            const double d = (j + 0.5 - cen) / p.mix;
            sum += w[j + 3] = expd(-d * d / 2);
        }
        for (int j = 0; j < 3; j++) m.mixW[c][j] = q15(w[j + 2] / sum);
    }
    const double keep = 1 - p.halo / 2; // 広い光を足すぶん、元の絵を暗くする
    m.one = (int16_t)roundd(keep * 16384);
    m.nearC = q15(p.near * 1.6 * powd(p.nearGain, 2.2) * keep * 2);
    // 乱れ: 画素の位置だけで決まる、0 から 255 までが同じ数ずつの並び
    uint32_t r = 0x2545f491u;
    for (int i = 0; i < kArcadeCrtNoise * kArcadeCrtNoise; i++) m.noise[i / kArcadeCrtNoise][i % kArcadeCrtNoise] = (uint8_t)i;
    for (int i = kArcadeCrtNoise * kArcadeCrtNoise - 1; i > 0; i--) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        const int j = (int)(r % (uint32_t)(i + 1));
        uint8_t& a = m.noise[i / kArcadeCrtNoise][i % kArcadeCrtNoise];
        uint8_t& b = m.noise[j / kArcadeCrtNoise][j % kArcadeCrtNoise];
        const uint8_t t = a;
        a = b;
        b = t;
    }
    for (int y = 0; y < kArcadeCrtNoise; y++)
        for (int x = 0; x < 16; x++) m.noise[y][kArcadeCrtNoise + x] = m.noise[y][x];
#if defined(PIX68K_ARCADE_CRT_FP16)
    for (int c = 0; c < 3; c++) {
        const double cen = (c + 0.5) / 3;
        double w[3];
        for (int j = 0; j < 3; j++) {
            const double d = (j - 1 + 0.5 - cen) / p.mix;
            w[j] = expd(-d * d / 2);
        }
        for (int j = 0; j < 3; j++) m.fMix[c][j] = f16bits(w[j] / (w[0] + w[1] + w[2]));
    }
    {
        const double y0 = powd(0.4, 0.5), b = (1 - y0) / 0.6;
        m.fFill[0] = f16bits(p.fill * (1 - b));
        m.fFill[1] = f16bits(p.fill * b);
        const double n0 = powd(0.1, 0.2), n1 = powd(0.5, 0.2), d0 = (n1 - n0) / 0.4, d1 = (1 - n1) / 0.5, c = (d1 - d0) / 0.9;
        m.fNearLin[0] = f16bits(n0 - 0.1 * d0 + 0.05 * c);
        m.fNearLin[1] = f16bits(d0 - 0.6 * c);
        m.fNearLin[2] = f16bits(c);
        for (int e = 0; e < 32; e++) {
            const uint16_t t = e == 0 ? 0 : (uint16_t)f16bits(kEncScale * 255 * powd(2, (e - 29) / 2.2)); // 1.0 は 2^14 (指数は 29)
            m.fEncT[e] = (uint8_t)t;
            m.fEncT[32 + e] = (uint8_t)(t >> 8);
        }
    }
    m.fOne = f16bits(keep * kFpOne);
    m.fNearC = f16bits(p.near * 1.6 * powd(p.nearGain, 2.2) * keep * kFpOne);
    m.fSpill = f16bits(0.1);
    for (int y = 0; y < kArcadeCrtNoise; y++)
        for (int x = 0; x < kArcadeCrtNoise + 16; x++) m.fNoise[y][x] = f16bits((m.noise[y][x] + 0.5) / 256 - 0.5);
#endif
#if defined(PIX68K_ARCADE_CRT_X86)
    if (m.avx2) x86::initTables(m, p, keep);
#endif
    m.inited = true;
}

// 3 回掛けて標準偏差が sigma (ます目) になる箱型のぼかし
inline void makeBox(Box& b, double sigma) {
    const double var = sigma * sigma / 3; // 1 回分の分散
    int r = 0;
    double s2 = 0; // 真ん中の 2r + 1 個の、位置の 2 乗の和
    while (r < kArcadeCrtMaxGrid && (s2 + 2.0 * (r + 1) * (r + 1)) / (2 * r + 3) <= var) {
        r++;
        s2 += 2.0 * r * r;
    }
    // (s2 + 2a (r + 1)^2) / (2r + 1 + 2a) = var
    const double e2 = (double)(r + 1) * (r + 1);
    double a = (var * (2 * r + 1) - s2) / (2 * (e2 - var));
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    const double n = 2 * r + 1 + 2 * a;
    b.r = r;
    b.ci = (int32_t)(2147483647.0 / n);
    b.ce = (int32_t)(2147483647.0 * a / n);
}
} // namespace arcade_crt_detail

// srcW x srcH を dstW x dstH に出す表を作る。縮めるとき、大きすぎるときは作れない (false)
inline bool arcadeCrtBuild(ArcadeCrtMap& m, int srcW, int srcH, int dstW, int dstH, const ArcadeCrtParams& p = ArcadeCrtParams()) {
    using namespace arcade_crt_detail;
    m.valid = m.prepared = false;
    m.glow = p.glow;
    m.share = p.share;
    m.srcW = srcW;
    m.srcH = srcH;
    m.dstW = dstW;
    m.dstH = dstH;
    if (m.blockA == nullptr || srcW < 8 || srcH < 8 || dstW < srcW || dstH < srcH) return false;
    if (dstW > m.maxW || dstH > m.maxH || srcW > m.maxSrcW || srcH > kCrtMaxSrc) return false;
    if (!m.inited) initTables(m, p);
    [[maybe_unused]] const int S = m.aStride;
    const int W8 = (dstW + 7) & ~7;
    // 横: 表示の 1 画素を 4 つに分けて、光の点の形を平均する
    float prof[258];
    for (int i = 0; i < 258; i++)
        prof[i] = (float)(p.gapX + (1 - p.gapX) * expd(-powd(i / 512.0 / p.dotWidth, 2.6)));
    for (int x = 0; x < W8; x++) {
        const bool in = x < dstW;
        const int i0 = in ? (int)((int64_t)(8 * x + 1) * srcW / (8 * dstW)) : 0;
        if ((x & 7) == 0) m.blockA[x / 8] = (uint16_t)(in ? i0 : 0);
        const int k = in ? i0 - m.blockA[x / 8] : 0;
        m.shufA[x * 2] = (uint8_t)(k * 2);
        m.shufA[x * 2 + 1] = (uint8_t)(k * 2 + 1);
        for (int c = 0; c < 3; c++) {
            const int wi = (m.floating()) ? (x & ~7) * 12 + c * 32 + (x & 7) : c * S + x;
            double w[2] = {0, 0}, u[2] = {0, 0};
            for (int s = 0; s < 4 && in; s++) {
                const int64_t num = (int64_t)(8 * x + 2 * s + 1) * srcW, den = 8 * (int64_t)dstW;
                const int i = (int)(num / den);
                const double f = (double)(num - i * den) / den;
                double d = f - (c + 0.5) / 3;
                if (d < 0) d = -d;
                if (d > 0.5) d = 1 - d;
                const int t = (int)(d * 512);
                const double ph = prof[t] + (prof[t + 1] - prof[t]) * (d * 512 - t);
                const int o = i > i0 ? 1 : 0;
                w[o] += ph / 4;
                u[o] += (1 - ph) / 4;
            }
            m.wP0[wi] = tableCoef(m, w[0]);
            m.wP1[wi] = tableCoef(m, w[1]);
            m.wU0[wi] = tableCoef(m, u[0]);
            m.wU1[wi] = tableCoef(m, u[1]);
        }
        // near の双線形 (左の端は、元の桁の 1 つ左 (端の画素と同じ) から)
        const int64_t pos = in ? (int64_t)(2 * x + 1) * srcW - dstW : 0, den = 2 * (int64_t)dstW; // 元の桁の真ん中から
        const int j = pos < 0 ? -1 : (int)(pos / den);
        if ((x & 7) == 0) m.blockN[x / 8] = (uint16_t)(in ? j + 1 : 0);
        const int kn = in ? j + 1 - m.blockN[x / 8] : 0;
        m.shufN[x * 2] = (uint8_t)(kn * 2);
        m.shufN[x * 2 + 1] = (uint8_t)(kn * 2 + 1);
        const double wn = (double)(pos - j * den) / den;
        m.wN0[x] = tableCoef(m, 1 - wn);
        m.wN1[x] = tableCoef(m, wn);
    }
    // 縦: 行からの距離 d の重み * 明るさの倍率を、c0 + c1 * L (L は A の値) で近似する。L が 0.25 と 1 で合わせる
    {
        static constexpr int N = 64 * 3;
        const double la = 0.25, sa = p.beam * (1 + p.beamGrow * 0.5), sb = p.beam * (1 + p.beamGrow);
        const double ga = p.gain0 + p.gain1 * la, gb = p.gain0 + p.gain1;
        const double k = (1 - p.near) * (1 - p.halo / 2);
        float qa[N + 2], qb[N + 2];
        for (int i = 0; i < N + 2; i++) {
            const double d = i / 64.0;
            qa[i] = (float)(k * ga * expd(-d * d / (2 * sa * sa)));
            qb[i] = (float)(k * gb * expd(-d * d / (2 * sb * sb)));
        }
        for (int y = 0; y < dstH; y++) {
            const double c = (y + 0.5) * srcH / dstH;
            const int r1 = (int)(c + 1.5) - 2; // c - 0.5 の切り捨て
            m.rowTap[y] = (int16_t)(r1 - 1);
            const double t = c - 0.5 - r1;
            m.rowT[y] = tableCoef(m, t);
            for (int j = 0; j < 4; j++) {
                double a = 0, b = 0;
                for (int s = 0; s < 4; s++) {
                    double d = (y + (s + 0.5) / 4) * srcH / dstH - (r1 - 1 + j + 0.5);
                    if (d < 0) d = -d;
                    d *= 64;
                    if (d >= N) continue;
                    const int i = (int)d;
                    a += (qa[i] + (qa[i + 1] - qa[i]) * (d - i)) / 4;
                    b += (qb[i] + (qb[i + 1] - qb[i]) * (d - i)) / 4;
                }
                const double c1 = (b - a) / (1 - la);
                // 浮動小数の版は 1.0 が kFpOne、固定小数の版は Q14
                double scale = 0.5;
#if defined(PIX68K_ARCADE_CRT_FP16) || defined(PIX68K_ARCADE_CRT_X86)
                if (m.floating()) scale = kFpOne;
#endif
                m.rowC[y * 8 + j * 2] = tableCoef(m, (a - c1 * la) * scale);
                m.rowC[y * 8 + j * 2 + 1] = tableCoef(m, c1 * scale);
            }
        }
    }
    // 広い光
    m.kx = (srcW + kArcadeCrtGrid / 2) / kArcadeCrtGrid;
    m.ky = (srcH + kArcadeCrtGrid / 2) / kArcadeCrtGrid;
    if (m.kx < 1) m.kx = 1;
    if (m.ky < 1) m.ky = 1;
    m.gw = (srcW + m.kx - 1) / m.kx;
    m.gh = (srcH + m.ky - 1) / m.ky;
    if (m.gw > kArcadeCrtMaxGrid || m.gh > kArcadeCrtMaxGrid) return false;
    m.cellRecip = (int32_t)(2147483647.0 / (4 * m.kx * m.ky)); // (和 << 6) に掛けると Q20
    const double cx = (double)srcW / m.kx / 256, cy = (double)dstW / 256 * srcH / dstH / m.ky; // 1 ドット = 何ます
    double sumW = 0;
    for (int i = 0; i < 3; i++) sumW += p.haloWeight[i];
    for (int i = 0; i < 3; i++) {
        // 縮めるとき (箱型、分散 1/12) と双線形で広げるとき (1/6) のぼけを引く
        const double sx = p.haloSigma[i] * cx, sy = p.haloSigma[i] * cy;
        double vx = sx * sx - 0.25, vy = sy * sy - 0.25;
        // 2 つ目と 3 つ目は、さらに縦横半分に縮めて計算する (縮めて戻すぶんのぼけ 0.25 + 2/3 も引く)
        if (i > 0) vx = (vx - 0.917) / 4, vy = (vy - 0.917) / 4;
        for (int k = 0; k < 3; k++) {
            makeBox(m.box[i][0][k], vx > 0 ? powd(vx, 0.5) : 0);
            makeBox(m.box[i][1][k], vy > 0 ? powd(vy, 0.5) : 0);
        }
        m.weight[i] = (int32_t)(p.haloWeight[i] / sumW * p.halo * p.share * powd(p.glow, 2.2) / 4 * 2147483647.0); // Q20 -> Q18
    }
    {
        int cur = 0;
        m.segX[0] = 0;
        for (int x = 0; x < W8; x++) {
            const int64_t den = 2 * (int64_t)dstW * m.kx, pos = (int64_t)(2 * x + 1) * srcW - (int64_t)dstW * m.kx;
            int i = pos < 0 ? 0 : (int)(pos / den);
            int w = pos < 0 ? 0 : (int)((pos - i * den) * 4096 / den);
            if (i >= m.gw - 1) i = m.gw - 1, w = 0;
            while (cur < i) m.segX[++cur] = (uint16_t)x;
            m.hx[x] = (int16_t)w;
            if ((x & 7) == 0) m.blockU[x / 8] = (uint16_t)i;
            m.shufU[x * 2] = (uint8_t)((i - m.blockU[x / 8]) * 2);
            m.shufU[x * 2 + 1] = (uint8_t)(m.shufU[x * 2] + 1);
            m.wU[x] = tableCoef(m, w / 4096.0);
        }
        while (cur < m.gw) m.segX[++cur] = (uint16_t)W8;
    }
    m.valid = true;
    m.serial++;
    return true;
}

namespace arcade_crt_detail {
inline int clampRow(int r, int n) { return r < 0 ? 0 : r >= n ? n - 1 : r; }

// ---- 1 行の計算 (n は 8 の倍数に切り上げてよい) ----

#if defined(PIX68K_ARCADE_CRT_FP16)

// 0 から 255 の色を光の量 (1.0 は 1) にする
struct Lin {
    F8 k0, k1, k2, k3, inv;
    Lin() {
        k0 = vdupq_n_f16((float16_t)kLin[0]);
        k1 = vdupq_n_f16((float16_t)kLin[1]);
        k2 = vdupq_n_f16((float16_t)kLin[2]);
        k3 = vdupq_n_f16((float16_t)kLin[3]);
        inv = vdupq_n_f16((float16_t)(1.0f / 255));
    }
    F8 operator()(F8 p) const {
        const F8 x = vmulq_f16(p, inv);
        return vmulq_f16(vmulq_f16(x, x), vfmaq_f16(k0, x, vfmaq_f16(k1, x, vfmaq_f16(k2, x, k3))));
    }
};

// 元の 1 行を広げて A を作る (1.0 は 1)
inline void makeA(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW, W = m.aStride;
    int16_t *l[3], *v[3], *f[3];
    for (int c = 0; c < 3; c++) {
        l[c] = m.tmp + c * S + 8;
        v[c] = m.tmp + (3 + c * 2) * S + 8;
        f[c] = v[c] + S;
    }
    {
        const Lin lin;
        int x = 0;
        for (; x + 16 <= n; x += 16) {
            const uint8x16x4_t q = vld4q_u8((const uint8_t*)(in + x));
            PIX68K_ARCADE_CRT_UNROLL
            for (int c = 0; c < 3; c++) {
                storeF(l[c] + x, lin(widen(q.val[2 - c], false)));
                storeF(l[c] + x + 8, lin(widen(q.val[2 - c], true)));
            }
        }
        if (x < n) {
            uint32_t rest[16] = {};
            for (int i = x; i < n; i++) rest[i - x] = in[i];
            const uint8x16x4_t q = vld4q_u8((const uint8_t*)rest);
            for (int c = 0; c < 3; c++) {
                storeF(l[c] + x, lin(widen(q.val[2 - c], false)));
                if (x + 8 < n) storeF(l[c] + x + 8, lin(widen(q.val[2 - c], true)));
            }
        }
    }
    const F8 fa = vreinterpretq_f16_s16(vdupq_n_s16(m.fFill[0])), fb = vreinterpretq_f16_s16(vdupq_n_s16(m.fFill[1]));
    for (int c = 0; c < 3; c++) {
        l[c][-1] = l[c][0];
        l[c][n] = l[c][n - 1];
        const F8 w0 = vreinterpretq_f16_s16(vdupq_n_s16(m.fMix[c][0])), w1 = vreinterpretq_f16_s16(vdupq_n_s16(m.fMix[c][1])),
                 w2 = vreinterpretq_f16_s16(vdupq_n_s16(m.fMix[c][2]));
        const int16_t* const p = l[c];
        int16_t *const vo = v[c], *const fo = f[c];
        for (int x = 0; x < n; x += 8) {
            const F8 t = vfmaq_f16(vfmaq_f16(vmulq_f16(loadF(p + x - 1), w0), loadF(p + x), w1), loadF(p + x + 1), w2);
            storeF(vo + x, t);
            storeF(fo + x, vmulq_f16(vmulq_f16(t, t), vfmaq_f16(fa, t, fb)));
        }
        // 右の端の外は、重み 0 で読まれる (無限大や非数が残っていると、0 を掛けても 0 にならない)
        for (int i = 0; i < 16; i++) vo[n + i] = fo[n + i] = 0;
    }
    int16_t* a = m.aBuf + (size_t)slot * 3 * W;
    const int16_t* w = m.wP0;
    const uint16_t* block = m.blockA;
    const uint8_t* shuf = m.shufA;
    for (int x = 0; x < m.dstW; x += 8, a += 24, w += 96, block++, shuf += 16) {
        const int b = *block;
        const uint8x16_t sh = vld1q_u8(shuf);
        auto pick = [&](const int16_t* q) { return vreinterpretq_f16_u8(vqtbl1q_u8(vld1q_u8((const uint8_t*)q), sh)); };
        PIX68K_ARCADE_CRT_UNROLL
        for (int c = 0; c < 3; c++) {
            F8 r = vmulq_f16(pick(v[c] + b), loadF(w + c * 32));
            r = vfmaq_f16(r, pick(v[c] + b + 1), loadF(w + c * 32 + 8));
            r = vfmaq_f16(r, pick(f[c] + b), loadF(w + c * 32 + 16));
            r = vfmaq_f16(r, pick(f[c] + b + 1), loadF(w + c * 32 + 24));
            storeF(a + c * 8, r);
        }
    }
}

// near の横のぼかし: 元の 1 行 (8 ビットの色) を 1-6-15-20-15-6-1 で混ぜる (255 が 1)
inline void makeNearH(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW;
    int16_t* p[3];
    for (int c = 0; c < 3; c++) p[c] = m.tmp + (5 + c) * S + 8;
    int x = 0;
    for (; x + 16 <= n; x += 16) {
        const uint8x16x4_t q = vld4q_u8((const uint8_t*)(in + x));
        PIX68K_ARCADE_CRT_UNROLL
        for (int c = 0; c < 3; c++) {
            storeF(p[c] + x, widen(q.val[2 - c], false));
            storeF(p[c] + x + 8, widen(q.val[2 - c], true));
        }
    }
    for (; x < n; x++)
        for (int c = 0; c < 3; c++) p[c][x] = f16bits(in[x] >> (16 - 8 * c) & 0xff);
    const float32_t k = 1.0f / 16320;
    const float16x4_t w = vcvt_f16_f32((float32x4_t){20 * k, 15 * k, 6 * k, k});
    for (int c = 0; c < 3; c++) {
        int16_t* const q = p[c];
        for (int i = 1; i <= 3; i++) q[-i] = q[0], q[n - 1 + i] = q[n - 1];
        int16_t* const o = m.nBuf + ((size_t)slot * 3 + c) * S;
        for (x = 0; x < n; x += 8) {
            F8 v = vmulq_lane_f16(loadF(q + x), w, 0);
            v = vfmaq_lane_f16(v, vaddq_f16(loadF(q + x - 1), loadF(q + x + 1)), w, 1);
            v = vfmaq_lane_f16(v, vaddq_f16(loadF(q + x - 2), loadF(q + x + 2)), w, 2);
            storeF(o + x, vfmaq_lane_f16(v, vaddq_f16(loadF(q + x - 3), loadF(q + x + 3)), w, 3));
        }
    }
}

// halo の 1 行 (縮めた絵の g 行目) を横に広げる (1.0 は kFpOne)
inline void makeU(ArcadeCrtMap& m, int g, int slot) {
    const int32_t* const row = m.gOut + (size_t)g * m.gw * 4;
    int16_t* t[3]; // [ます目]
    for (int c = 0; c < 3; c++) t[c] = m.tmp + c * m.sStride;
    for (int i = 0; i < m.gw; i++) {
        const float16x4_t v = vcvt_f16_f32(vmulq_n_f32(vcvtq_f32_s32(vld1q_s32(row + i * 4)), (float)(kFpOne / 262144)));
        int16_t q[4];
        vst1_s16(q, vreinterpret_s16_f16(v));
        for (int c = 0; c < 3; c++) t[c][i] = q[c];
    }
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 16; i++) t[c][m.gw + i] = t[c][m.gw - 1];
    int16_t* o = (int16_t*)m.uBuf + (size_t)slot * 3 * m.aStride;
    for (int x = 0; x < m.dstW; x += 8, o += 24) {
        const int b = m.blockU[x >> 3];
        const uint8x16_t sh = vld1q_u8(m.shufU + x * 2);
        const F8 w = loadF(m.wU + x);
        PIX68K_ARCADE_CRT_UNROLL
        for (int c = 0; c < 3; c++) {
            const F8 p = vreinterpretq_f16_u8(vqtbl1q_u8(vld1q_u8((const uint8_t*)(t[c] + b)), sh));
            const F8 q = vreinterpretq_f16_u8(vqtbl1q_u8(vld1q_u8((const uint8_t*)(t[c] + b + 1)), sh));
            storeF(o + c * 8, vfmaq_f16(p, vsubq_f16(q, p), w));
        }
    }
}

// 元の r 行目の高さでの near + halo (1.0 は kFpOne)。n は near の 7 行 (番号)、u0 と u1 は halo の上下の行、w は下の重み (256 で 1.0)
inline void makeH(ArcadeCrtMap& m, int, const int* n, int u0, int u1, int w, int slot) {
    const int S = m.sStride, W = m.aStride, sw = m.srcW;
    const float16_t wb = (float16_t)(w / 256.0f), wa = (float16_t)(1 - w / 256.0f);
    __fp16 nl[3], nearC;
    __builtin_memcpy(nl, m.fNearLin, sizeof nl);
    __builtin_memcpy(&nearC, &m.fNearC, 2);
    const F8 n0 = vdupq_n_f16(nl[0]), n1 = vdupq_n_f16(nl[1]);
    int16_t* t[3]; // near の光の量。t[c][0] が桁 -1
    for (int c = 0; c < 3; c++) {
        t[c] = m.tmp + (8 + c) * S + 8;
        const int16_t* q[7];
        for (int i = 0; i < 7; i++) q[i] = m.nBuf + ((size_t)n[i] * 3 + c) * S;
        for (int x = 0; x < sw; x += 8) {
            F8 v = vmulq_n_f16(vaddq_f16(loadF(q[0] + x), loadF(q[6] + x)), (float16_t)(1.0f / 64));
            v = vfmaq_n_f16(v, vaddq_f16(loadF(q[1] + x), loadF(q[5] + x)), (float16_t)(6.0f / 64));
            v = vfmaq_n_f16(v, vaddq_f16(loadF(q[2] + x), loadF(q[4] + x)), (float16_t)(15.0f / 64));
            v = vfmaq_n_f16(v, loadF(q[3] + x), (float16_t)(20.0f / 64));
            const F8 k = vfmaq_f16(n0, v, vfmaq_n_f16(n1, v, nl[2]));
            storeF(t[c] + 1 + x, vmulq_n_f16(vmulq_f16(vmulq_f16(v, v), k), nearC));
        }
        t[c][0] = t[c][1];
        for (int i = 1; i <= 16; i++) t[c][sw + i] = t[c][sw];
    }
    const int16_t* a = (const int16_t*)m.uBuf + (size_t)u0 * 3 * W;
    const int16_t* b = (const int16_t*)m.uBuf + (size_t)u1 * 3 * W;
    int16_t* o = m.hBuf + (size_t)slot * 3 * W;
    for (int x = 0; x < m.dstW; x += 8, a += 24, b += 24, o += 24) {
        const int bk = m.blockN[x >> 3];
        const uint8x16_t sh = vld1q_u8(m.shufN + x * 2);
        const F8 p0 = loadF(m.wN0 + x), p1 = loadF(m.wN1 + x);
        PIX68K_ARCADE_CRT_UNROLL
        for (int c = 0; c < 3; c++) {
            const F8 t0 = vreinterpretq_f16_u8(vqtbl1q_u8(vld1q_u8((const uint8_t*)(t[c] + bk)), sh));
            const F8 t1 = vreinterpretq_f16_u8(vqtbl1q_u8(vld1q_u8((const uint8_t*)(t[c] + bk + 1)), sh));
            const F8 h = vfmaq_n_f16(vmulq_n_f16(loadF(a + c * 8), wa), loadF(b + c * 8), wb);
            storeF(o + c * 8, vfmaq_f16(vfmaq_f16(h, t0, p0), t1, p1));
        }
    }
}

// できた範囲ごとに emit(桁, 画素数) を呼ぶ (浮動小数の版は 64 画素ずつ)。
// 表示の y 行目を out に作る (dstW を 8 の倍数に切り上げた画素数まで書く)。a は 4 行の A の番号、h0 と h1 は near + halo の番号
template <class Emit>
inline void makeRow(const ArcadeCrtMap& m, int y, const int* a, int h0, int h1, uint32_t* out, Emit&& emit) {
    const int W = m.aStride;
    const int16_t *A0 = m.aBuf + (size_t)a[0] * 3 * W, *A1 = m.aBuf + (size_t)a[1] * 3 * W, *A2 = m.aBuf + (size_t)a[2] * 3 * W,
                  *A3 = m.aBuf + (size_t)a[3] * 3 * W, *H0 = m.hBuf + (size_t)h0 * 3 * W, *H1 = m.hBuf + (size_t)h1 * 3 * W;
    const int16_t* nz[3];
    for (int c = 0; c < 3; c++) nz[c] = m.fNoise[(y + c * 21) & (kArcadeCrtNoise - 1)];
    const F8 k = loadF(m.rowC + y * 8);
    __fp16 t1, spillK;
    __builtin_memcpy(&t1, &m.rowT[y], 2);
    __builtin_memcpy(&spillK, &m.fSpill, 2);
    const F8 one = vreinterpretq_f16_s16(vdupq_n_s16(m.fOne)), magic = vdupq_n_f16(1536), top = vdupq_n_f16(255);
    const F8 mid = vdupq_n_f16((float16_t)-kEncMid), etop = vdupq_n_f16((float16_t)kEncTop);
    const uint8x16x2_t lo = {{vld1q_u8(m.fEncT), vld1q_u8(m.fEncT + 16)}}, hi = {{vld1q_u8(m.fEncT + 32), vld1q_u8(m.fEncT + 48)}};
    const uint16x8_t expo = vdupq_n_u16(0x000f), alpha = vdupq_n_u16(0xff00);
    // 64 画素ずつ、光の量を buf に作ってから 8 ビットに戻す (1 つの繰り返しにまとめるより、Cortex-A76 でわずかに速い)
    static_assert(kArcadeCrtNoise == 64, "noise");
    alignas(16) int16_t buf[64 * 3];
    for (int x0 = 0; x0 < m.dstW; x0 += 64) {
        const int num = m.dstW - x0 < 64 ? m.dstW - x0 : 64;
        for (int x = 0; x < num; x += 8, A0 += 24, A1 += 24, A2 += 24, A3 += 24, H0 += 24, H1 += 24) {
            F8 b[3], q[3];
            PIX68K_ARCADE_CRT_UNROLL
            for (int c = 0; c < 3; c++) {
                // A * (c0 + c1 * A) の 4 行分
                const F8 a0 = loadF(A0 + c * 8), a1 = loadF(A1 + c * 8), a2 = loadF(A2 + c * 8), a3 = loadF(A3 + c * 8);
                F8 r = vmulq_laneq_f16(a0, k, 0), t = vmulq_laneq_f16(a2, k, 4);
                r = vfmaq_laneq_f16(r, vmulq_f16(a0, a0), k, 1);
                t = vfmaq_laneq_f16(t, vmulq_f16(a2, a2), k, 5);
                r = vfmaq_laneq_f16(r, a1, k, 2);
                t = vfmaq_laneq_f16(t, a3, k, 6);
                r = vfmaq_laneq_f16(r, vmulq_f16(a1, a1), k, 3);
                t = vfmaq_laneq_f16(t, vmulq_f16(a3, a3), k, 7);
                b[c] = vaddq_f16(r, t);
                q[c] = vminq_f16(b[c], one);
            }
            // 1.0 を超えたぶんの和
            const F8 over = vsubq_f16(vaddq_f16(vaddq_f16(b[0], b[1]), b[2]), vaddq_f16(vaddq_f16(q[0], q[1]), q[2]));
            const F8 spill = vmulq_n_f16(over, spillK);
            PIX68K_ARCADE_CRT_UNROLL
            for (int c = 0; c < 3; c++) {
                const F8 ha = loadF(H0 + c * 8);
                const F8 h = vfmaq_n_f16(ha, vsubq_f16(loadF(H1 + c * 8), ha), t1);
                storeF(buf + x * 3 + c * 8, vaddq_f16(vminq_f16(vaddq_f16(q[c], spill), one), h));
            }
        }
        for (int x = 0; x < num; x += 8) {
            uint16x8_t o[3];
            PIX68K_ARCADE_CRT_UNROLL
            for (int c = 0; c < 3; c++) {
                // v = m * 2^e (m は 1 から 2) に分け、m の 2 次式と e の表を掛ける。負の数は表の外なので 0 になる
                const uint16x8_t bits = vld1q_u16((const uint16_t*)buf + x * 3 + c * 8);
                const uint8x16_t ei = vreinterpretq_u8_u16(vshrq_n_u16(bits, 10));
                const F8 mm = vaddq_f16(vreinterpretq_f16_u16(vsliq_n_u16(bits, expo, 10)), mid);
                const uint16x8_t sl = vreinterpretq_u16_u8(vqtbl2q_u8(lo, ei)), sh = vreinterpretq_u16_u8(vqtbl2q_u8(hi, ei));
                const F8 scale = vreinterpretq_f16_u16(vsliq_n_u16(sl, sh, 8));
                const F8 poly = vfmsq_f16(etop, mm, mm);
                // 乱れを足し、1536 を足して整数に丸める (仮数の下の 8 ビットが答えになる)
                o[c] = vreinterpretq_u16_f16(vaddq_f16(vminq_f16(vfmaq_f16(loadF(nz[c] + x), poly, scale), top), magic));
            }
            const uint16x8_t gb = vsliq_n_u16(o[2], o[1], 8), ar = vorrq_u16(o[0], alpha);
            vst1q_u32(out + x0 + x, vreinterpretq_u32_u16(vzip1q_u16(gb, ar)));
            vst1q_u32(out + x0 + x + 4, vreinterpretq_u32_u16(vzip2q_u16(gb, ar)));
        }
        emit(x0, num);
    }
}

#else // 固定小数

// 元の 1 行を広げて A と A^2 を作る
inline void makeA(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW;
    int16_t* lin[3];
    for (int c = 0; c < 3; c++) lin[c] = m.tmp + c * S + 8;
    for (int x = 0; x < n; x++) {
        const uint32_t p = in[x];
        lin[0][x] = m.lin[p >> 16 & 0xff];
        lin[1][x] = m.lin[p >> 8 & 0xff];
        lin[2][x] = m.lin[p & 0xff];
    }
    const int W = m.aStride;
    for (int c = 0; c < 3; c++) {
        int16_t* const l = lin[c];
        l[-1] = l[0];
        l[n] = l[n - 1];
        int16_t* const v = m.tmp + 3 * S + 8;
        int16_t* const f = m.tmp + 4 * S + 8;
        int16_t* const a = m.aBuf + ((size_t)slot * 6 + c * 2) * W;
        int16_t* const a2 = a + W;
        const int16_t *p0 = m.wP0 + c * W, *p1 = m.wP1 + c * W, *u0 = m.wU0 + c * W, *u1 = m.wU1 + c * W;
        const int w0 = m.mixW[c][0], w1 = m.mixW[c][1], w2 = m.mixW[c][2];
        for (int x = 0; x < n; x++) {
            const int t = sat16(sat16(mulh(l[x - 1], w0) + mulh(l[x], w1)) + mulh(l[x + 1], w2));
            v[x] = (int16_t)t;
            f[x] = (int16_t)mulh(mulh(t, t), m.fillA + mulh(m.fillB, t));
        }
        v[n] = f[n] = 0;
        for (int x = 0; x < m.dstW; x++) {
            const int i = m.blockA[x >> 3] + m.shufA[x * 2] / 2;
            const int s = sat16(mulh(v[i], p0[x]) + mulh(v[i + 1], p1[x]) + mulh(f[i], u0[x]) + mulh(f[i + 1], u1[x]));
            a[x] = (int16_t)s;
            a2[x] = (int16_t)mulh(s, s);
        }
    }
}

// near の横のぼかし: 元の 1 行 (8 ビットの色) を 1-6-15-20-15-6-1 で混ぜる (255 が 16320)
inline void makeNearH(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW;
    int16_t* p[3];
    for (int c = 0; c < 3; c++) p[c] = m.tmp + (5 + c) * S + 8;
    for (int x = 0; x < n; x++)
        for (int c = 0; c < 3; c++) p[c][x] = (int16_t)(in[x] >> (16 - 8 * c) & 0xff);
    for (int c = 0; c < 3; c++) {
        int16_t* const q = p[c];
        for (int i = 1; i <= 3; i++) q[-i] = q[0], q[n - 1 + i] = q[n - 1];
        int16_t* const o = m.nBuf + ((size_t)slot * 3 + c) * S;
        for (int x = 0; x < n; x++)
            o[x] = (int16_t)(q[x - 3] + q[x + 3] + 6 * (q[x - 2] + q[x + 2]) + 15 * (q[x - 1] + q[x + 1]) + 20 * q[x]);
    }
}

// halo の 1 行 (縮めた絵の g 行目) を横に広げる (Q18 -> Q17)
inline void makeU(ArcadeCrtMap& m, int g, int slot) {
    const int32_t* const row = m.gOut + (size_t)g * m.gw * 4;
    for (int c = 0; c < 3; c++) {
        uint16_t* const o = m.uBuf + ((size_t)slot * 3 + c) * m.aStride;
        for (int i = 0; i < m.gw; i++) {
            const int32_t a = row[i * 4 + c], d = (i + 1 < m.gw ? row[i * 4 + 4 + c] : a) - a;
            const int x1 = m.segX[i + 1];
            int x = m.segX[i];
            for (; x < x1; x++) {
                const int v = ((a << 12) + d * m.hx[x]) >> 13;
                o[x] = (uint16_t)(v > 65535 ? 65535 : v);
            }
        }
    }
}

// 元の r 行目の高さでの near + halo (Q16)。n は near の 7 行 (番号)、u0 と u1 は halo の上下の行、w は下の重み (256 で 1.0)
inline void makeH(ArcadeCrtMap& m, int r, const int* n, int u0, int u1, int w, int slot) {
    const int S = m.sStride, W = m.aStride;
    for (int c = 0; c < 3; c++) {
        const int16_t* q[7];
        for (int i = 0; i < 7; i++) q[i] = m.nBuf + ((size_t)n[i] * 3 + c) * S;
        int16_t* const t = m.tmp + 8 * S + 8; // near の光の量 (Q15)。t[0] が桁 -1
        const uint16_t* const a = m.uBuf + ((size_t)u0 * 3 + c) * W;
        const uint16_t* const b = m.uBuf + ((size_t)u1 * 3 + c) * W;
        int16_t* const o = m.hBuf + ((size_t)slot * 3 + c) * W;
        const uint8_t* const nz = m.noise[(r * 3 + c * 21) & (kArcadeCrtNoise - 1)];
        const int sw = m.srcW;
        for (int x = 0; x < sw; x++) {
            const int v = mulh(q[0][x] + q[6][x], 1024) + mulh(q[1][x] + q[5][x], 6144) + mulh(q[2][x] + q[4][x], 15360) +
                          mulh(q[3][x], 20480);
            const int v2 = mulh(v, v);
            const int k = m.linN[0] + mulh(v, m.linN[1]) + mulh(v2, m.linN[2]);
            t[1 + x] = (int16_t)sat16(mulh(v2, k) * 2);
        }
        t[0] = t[1];
        t[sw + 1] = t[sw];
        for (int x = 0; x < m.dstW; x++) {
            const int i = m.blockN[x >> 3] + m.shufN[x * 2] / 2;
            const int near = mulh(sat16(mulh(t[i], m.wN0[x]) + mulh(t[i + 1], m.wN1[x])), m.nearC);
            const int h = (int)(((uint32_t)a[x] * (uint32_t)(256 - w) + (uint32_t)b[x] * (uint32_t)w +
                                 (uint32_t)nz[x & (kArcadeCrtNoise - 1)] * 2) >> 9);
            o[x] = (int16_t)sat16(h + near);
        }
    }
}

// 光の量 v (Q16) を 8 ビットの色 (下に 8 ビットの端数) にする
inline int encode(const ArcadeCrtMap& m, int v) {
    int n = 0;
    while (n < 16 && !(v & (0x8000 >> n))) n++;
    if (n == 16) return 0;
    const int t = (v << n) & 0x7fff;
    const int y = sat16(m.enc[0] + mulh(t, m.enc[1] + mulh(t, m.enc[2] + mulh(t, m.enc[3]))));
    return mulh(y, m.encF[n]) * 2;
}

// できた範囲ごとに emit(桁, 画素数) を呼ぶ (浮動小数の版は 64 画素ずつ)。
// 表示の y 行目を out に作る (dstW を 8 の倍数に切り上げた画素数まで書く)。a は 4 行の A の番号、h0 と h1 は near + halo の番号
template <class Emit>
inline void makeRow(const ArcadeCrtMap& m, int y, const int* a, int h0, int h1, uint32_t* out, Emit&& emit) {
    const int W = m.aStride;
    const int16_t* const k = m.rowC + y * 8;
    const int t1 = m.rowT[y], t0 = 32767 - t1;
    const int16_t* A[3][4];
    const int16_t *H0[3], *H1[3];
    const uint8_t* nz[3];
    for (int c = 0; c < 3; c++) {
        for (int j = 0; j < 4; j++) A[c][j] = m.aBuf + ((size_t)a[j] * 6 + c * 2) * W;
        H0[c] = m.hBuf + ((size_t)h0 * 3 + c) * W;
        H1[c] = m.hBuf + ((size_t)h1 * 3 + c) * W;
        nz[c] = m.noise[(y + c * 21) & (kArcadeCrtNoise - 1)];
    }
    static constexpr int kSpill = 3277; // あふれた光の 3 色の和の 0.1 を、3 色すべてに足す (白に寄せる)
    for (int x = 0; x < m.dstW; x++) {
        int b[3], over = 0;
        for (int c = 0; c < 3; c++) {
            int s = 0;
            for (int j = 0; j < 4; j++) {
                s = sat16(s + mulh(A[c][j][x], k[j * 2]));
                s = sat16(s + mulh(A[c][j][W + x], k[j * 2 + 1]));
            }
            b[c] = s;
            if (s > m.one) over = sat16(over + s - m.one);
        }
        const int spill = mulh(over, kSpill);
        uint32_t o = 0xff000000u;
        for (int c = 0; c < 3; c++) {
            int p = (b[c] < m.one ? b[c] : m.one) + spill;
            if (p > m.one) p = m.one;
            if (p < 0) p = 0;
            int v = p * 4 + mulh(H0[c][x], t0) + mulh(H1[c][x], t1);
            if (v > 65535) v = 65535;
            o |= (uint32_t)((encode(m, v) + nz[c][x & (kArcadeCrtNoise - 1)]) >> 8) << (16 - 8 * c);
        }
        out[x] = o;
    }
    emit(0, m.dstW);
}

#endif // PIX68K_ARCADE_CRT_FP16

// ---- 広い光 ----

// 元の 1 行の、halo のます目ごとの和
inline void cellSums(const ArcadeCrtMap& m, const uint32_t* in, uint32_t* out) {
    for (int i = 0, x = 0; i < m.gw; i++) {
        uint32_t r = 0, g = 0, b = 0;
        const int x1 = x + m.kx < m.srcW ? x + m.kx : m.srcW;
        for (; x < x1; x++) {
            const uint32_t p = in[x];
            r += m.haloLin[p >> 16 & 0xff];
            g += m.haloLin[p >> 8 & 0xff];
            b += m.haloLin[p & 0xff];
        }
        out[i * 4] = r;
        out[i * 4 + 1] = g;
        out[i * 4 + 2] = b;
        out[i * 4 + 3] = 0;
    }
}

struct V32 { // 4 つの int32 (R、G、B、空き)
#if defined(PIX68K_CRT_NEON)
    int32x4_t v;
    static V32 load(const int32_t* p) { return {vld1q_s32(p)}; }
    static V32 zero() { return {vdupq_n_s32(0)}; }
    void store(int32_t* p) const { vst1q_s32(p, v); }
    V32 operator+(V32 o) const { return {vaddq_s32(v, o.v)}; }
    V32 operator-(V32 o) const { return {vsubq_s32(v, o.v)}; }
    V32 mul(int32_t k) const { return {vqrdmulhq_n_s32(v, k)}; }
#else
    int32_t v[4];
    static V32 load(const int32_t* p) { return {{p[0], p[1], p[2], p[3]}}; }
    static V32 zero() { return {{0, 0, 0, 0}}; }
    void store(int32_t* p) const {
        for (int i = 0; i < 4; i++) p[i] = v[i];
    }
    V32 operator+(V32 o) const { return {{v[0] + o.v[0], v[1] + o.v[1], v[2] + o.v[2], v[3] + o.v[3]}}; }
    V32 operator-(V32 o) const { return {{v[0] - o.v[0], v[1] - o.v[1], v[2] - o.v[2], v[3] - o.v[3]}}; }
    V32 mul(int32_t k) const { return {{mulh32(v[0], k), mulh32(v[1], k), mulh32(v[2], k), mulh32(v[3], k)}}; }
#endif
};

// 1 列 (n 個、間隔 step) に箱型のぼかしを 1 回。範囲の外は 0
inline void boxLine(const int32_t* in, int32_t* out, int n, int step, const Box& b) {
    const int r = b.r;
    const size_t s = (size_t)step * 4;
    V32 sum = V32::zero();
    for (int i = 0; i < r && i < n; i++) sum = sum + V32::load(in + i * s); // i = -1 のときの和
    for (int i = 0; i < n; i++) {
        const V32 add = i + r < n ? V32::load(in + (i + r) * s) : V32::zero();
        const V32 sub = i - r - 1 >= 0 ? V32::load(in + (i - r - 1) * s) : V32::zero();
        const V32 next = i + r + 1 < n ? V32::load(in + (i + r + 1) * s) : V32::zero();
        sum = sum + (add - sub);
        (sum.mul(b.ci) + (sub + next).mul(b.ce)).store(out + i * s);
    }
}

// in (gw x gh) を縦と横に 3 回ずつぼかす。a と b は作業場所で、返すのは a か b のどちらか
inline int32_t* blur(const int32_t* in, int32_t* a, int32_t* b, int gw, int gh, const Box (&box)[2][3]) {
    for (int k = 0; k < 6; k++) {
        const Box& bx = box[k / 3][k % 3];
        if (k < 3)
            for (int y = 0; y < gh; y++) boxLine(in + (size_t)y * gw * 4, a + (size_t)y * gw * 4, gw, 1, bx);
        else
            for (int x = 0; x < gw; x++) boxLine(in + x * 4, a + x * 4, gh, gw, bx);
        in = a;
        int32_t* const t = a;
        a = b;
        b = t;
    }
    return b;
}

// ます目の和から縮めた絵 g0 を作り、3 つの幅でぼかして足し、gOut (Q18) に入れる
inline void makeHalo(ArcadeCrtMap& m, const uint32_t* sums) {
    const int gw = m.gw, gh = m.gh, hw = (gw + 1) / 2, hh = (gh + 1) / 2;
    const size_t line = (size_t)gw * 4, half = (size_t)hw * 4;
    for (int y = 0; y < gh; y++) {
        int32_t* const o = m.g0 + y * line;
        const int r0 = y * m.ky, r1 = r0 + m.ky < m.srcH ? r0 + m.ky : m.srcH;
        for (size_t i = 0; i < line; i += 4) {
            V32 s = V32::zero();
            for (int r = r0; r < r1; r++) s = s + V32::load((const int32_t*)sums + r * line + i);
#if defined(PIX68K_CRT_NEON)
            s.v = vshlq_n_s32(s.v, 6);
#else
            for (int k = 0; k < 4; k++) s.v[k] <<= 6;
#endif
            s.mul(m.cellRecip).store(o + i);
        }
    }
    const int32_t* const n = blur(m.g0, m.g1, m.g2, gw, gh, m.box[0]);
    for (size_t i = 0; i < line * gh; i += 4) V32::load(n + i).mul(m.weight[0]).store(m.gOut + i);
    // 縦横半分 (外は 0) にする。重みは半分にしたときの 1/4 (Q31)
    static constexpr int32_t kQuarter = 0x20000000;
    for (int y = 0; y < hh; y++)
        for (int x = 0; x < hw; x++) {
            const int32_t* const p = m.g0 + y * 2 * line + x * 8;
            const bool r = x * 2 + 1 < gw, d = y * 2 + 1 < gh;
            V32 s = V32::load(p);
            if (r) s = s + V32::load(p + 4);
            if (d) s = s + V32::load(p + line);
            if (r && d) s = s + V32::load(p + line + 4);
            s.mul(kQuarter).store(m.g3 + y * half + x * 4);
        }
    for (int w = 1; w < 3; w++) {
        const int32_t* const q = blur(m.g3, m.g1, m.g2, hw, hh, m.box[w]);
        for (size_t i = 0; i < half * hh; i += 4) {
            const V32 v = V32::load(q + i).mul(m.weight[w]);
            (w == 1 ? v : v + V32::load(m.g0 + i)).store(m.g0 + i); // g0 はもう使わないので、和の置き場にする
        }
    }
    // 元の大きさに戻して足す (近いほうを 3、遠いほうを 1 の割合)
    static constexpr int32_t k9 = 0x48000000, k3 = 0x18000000, k1 = 0x08000000; // 9/16、3/16、1/16
    for (int y = 0; y < gh; y++) {
        const int ya = y / 2;
        int yb = ya + (y & 1 ? 1 : -1);
        if (yb < 0 || yb >= hh) yb = ya;
        const int32_t *const a = m.g0 + ya * half, *const b = m.g0 + yb * half;
        int32_t* const o = m.gOut + y * line;
        for (int x = 0; x < gw; x++) {
            const int xa = x / 2;
            int xb = xa + (x & 1 ? 1 : -1);
            if (xb < 0 || xb >= hw) xb = xa;
            (V32::load(o + x * 4) + V32::load(a + xa * 4).mul(k9) + (V32::load(a + xb * 4) + V32::load(b + xa * 4)).mul(k3) +
             V32::load(b + xb * 4).mul(k1))
                .store(o + x * 4);
        }
    }
}

// 元の r 行目の高さの halo は、縮めた絵の g 行目と g + 1 行目を (256 - w) : w で混ぜる
inline void haloRow(const ArcadeCrtMap& m, int r, int& g, int& w) {
    const int pos = 2 * r + 1 - m.ky, den = 2 * m.ky;
    g = pos < 0 ? 0 : pos / den;
    w = pos < 0 ? 0 : (pos - g * den) * 256 / den;
    if (g >= m.gh - 1) g = m.gh - 1, w = 0;
}

inline void clearTags(ArcadeCrtMap& m) {
    for (int i = 0; i < 4; i++) m.aTag[i] = m.hTag[i] = m.uTag[i] = -100;
    for (int i = 0; i < 8; i++) m.nTag[i] = -100;
}

// 表示の y 行目を作る。前の行で作ったものを使い回す
template <class Emit>
inline void renderRow(ArcadeCrtMap& m, const uint32_t* src, int srcPitch, int y, uint32_t* out, Emit&& emit) {
// x86_64 では、CPU が対応していれば AVX2 の版を呼ぶ
#if defined(PIX68K_ARCADE_CRT_X86)
#define PIX68K_ARCADE_CRT_CALL(f, ...) ((m.avx2) ? x86::f(__VA_ARGS__) : f(__VA_ARGS__))
#else
#define PIX68K_ARCADE_CRT_CALL(f, ...) f(__VA_ARGS__)
#endif
    const int first = m.rowTap[y];
    int a[4], h[2];
    for (int j = 0; j < 4; j++) {
        const int r = clampRow(first + j, m.srcH);
        a[j] = r & 3;
        if (m.aTag[a[j]] != r) {
            PIX68K_ARCADE_CRT_CALL(makeA, m, src + (size_t)r * srcPitch, a[j]);
            m.aTag[a[j]] = r;
        }
    }
    for (int j = 0; j < 2; j++) {
        const int r = clampRow(first + 1 + j, m.srcH);
        h[j] = r & 3;
        if (m.hTag[h[j]] == r) continue;
        int n[7], g, w;
        for (int i = 0; i < 7; i++) {
            const int q = clampRow(r - 3 + i, m.srcH);
            n[i] = q & 7;
            if (m.nTag[n[i]] != q) {
                PIX68K_ARCADE_CRT_CALL(makeNearH, m, src + (size_t)q * srcPitch, n[i]);
                m.nTag[n[i]] = q;
            }
        }
        haloRow(m, r, g, w);
        const int g1 = g + 1 < m.gh ? g + 1 : g;
        for (int q = g; q <= g1; q++)
            if (m.uTag[q & 3] != q) {
                PIX68K_ARCADE_CRT_CALL(makeU, m, q, q & 3);
                m.uTag[q & 3] = q;
            }
        PIX68K_ARCADE_CRT_CALL(makeH, m, r, n, g & 3, g1 & 3, w, h[j]);
        m.hTag[h[j]] = r;
    }
    PIX68K_ARCADE_CRT_CALL(makeRow, m, y, a, h[0], h[1], out, emit);
#undef PIX68K_ARCADE_CRT_CALL
}
} // namespace arcade_crt_detail

namespace arcade_crt_detail {
inline FrameRowCache* usableCache(FrameRowCache* cache, const FrameScale& s) {
    return cache == nullptr || cache->pixels == nullptr || s.srcX + s.srcW > cache->pitch || s.srcY + s.srcH > cache->rows ? nullptr : cache;
}
} // namespace arcade_crt_detail

// 1 行を、重ねる絵のところだけ絵にして dst に書く。書き終えた幅を返す (残りの line は呼んだ側が書く)
template <class Store>
inline int overlayRow(uint32_t* dst, const uint32_t* line, int fy, const FrameScale& s, const frame_scale_detail::OverlaySpan* spans, int nspans) {
    int x = 0;
    for (int i = 0; i < nspans; i++) {
        const frame_scale_detail::OverlaySpan& sp = spans[i];
        if (fy < sp.img->y || fy >= sp.img->y + sp.img->h) continue;
        const int x0 = sp.x0 > x ? sp.x0 : x;
        if (x0 >= sp.x1) continue;
        const uint32_t* o = sp.img->pixels + (size_t)(fy - sp.img->y) * sp.img->w + (s.dstX + x0 - sp.img->x - sp.shift);
        frame_scale_detail::storeRow<Store>(dst + x, line + x, x0 - x);
        frame_scale_detail::storeRow<Store>(dst + x0, o, sp.x1 - x0);
        x = sp.x1;
    }
    return x;
}

// 変わった元の行を調べ、広い光を作る (フレームバッファには書かない)。引数は presentArcadeCrt() と同じ。
// 時間がかかる (元の絵の大きさによる) ので、vsync を待ってから書くときは、待つ前に呼んでおく。呼んだら、同じフレームを
// 必ず presentArcadeCrt() で写す。呼ばなければ presentArcadeCrt() が呼ぶ。all が true なら、すべての行を書く
inline void arcadeCrtPrepare(const uint32_t* src, int srcPitch, const FrameScale& s, ArcadeCrtMap& m, ArcadeCrtShown& shown,
                             FrameRowCache* cache, bool all) {
    using namespace arcade_crt_detail;
    if (!m.matches(s.srcW, s.srcH, s.dstW, s.dstH) || s.srcH > shown.rows) return;
    cache = usableCache(cache, s);
    all = all || cache == nullptr || !cache->valid || !shown.valid;
    m.prepared = true;
    m.preparedAll = all;
    const uint32_t* const origin = src + (size_t)s.srcY * srcPitch + s.srcX;
    const size_t cells = (size_t)m.gw * 4;
    // 変わった元の行を調べ、ます目の和を作り直す
    m.srcDirty[0] = 0;
    for (int y = 0; y < s.srcH; y++) {
        const uint32_t* const in = origin + (size_t)y * srcPitch;
        bool same = false;
        if (cache != nullptr) {
            uint32_t* const prev = cache->pixels + (size_t)(s.srcY + y) * cache->pitch + s.srcX;
            if (all)
                frame_scale_detail::copyPixels(prev, in, s.srcW);
            else
                same = frame_scale_detail::syncRow(prev, in, s.srcW);
            if (same)
                cache->skipped++;
            else
                cache->copied++;
        }
        m.srcDirty[y + 1] = (uint16_t)(m.srcDirty[y] + (same ? 0 : 1));
        if (!same) cellSums(m, in, shown.sums + y * cells);
    }
    const bool anySrc = m.srcDirty[s.srcH] != 0;
    // 広い光。前に写したときと違う行を gridDirty に入れる
    if (anySrc) makeHalo(m, shown.sums);
    for (int y = 0; y < m.gh; y++) {
        int32_t* const o = shown.halo + y * cells;
        const int32_t* const n = m.gOut + y * cells;
        bool diff = all;
        for (size_t i = 0; anySrc && i < cells; i++) {
            if (!diff && o[i] != n[i]) diff = true; // 初めて写すときの o は、まだ何も入っていない
            o[i] = n[i];
        }
        m.gridDirty[y] = diff;
    }
    // 何も変わっていないフレームで、重ねる絵のために行を書き直すときも、前の広い光を使う (gOut はほかの枚のものかもしれない)
    if (!anySrc)
        for (size_t i = 0; i < cells * m.gh; i++) m.gOut[i] = shown.halo[i];
    shown.valid = true;
}

// src (1 行 srcPitch 画素) を arcade_crt を掛けて fb (1 行 fbPitch バイト) に写す。s は写す範囲で、m は同じ大きさで作った表。
// line は s.dstW を 8 の倍数に切り上げた画素数以上のふつうのメモリ。cache、重ねる絵、枠は presentCrt() と同じ。
// shown は前に写したときの広い光で、cache と同じフレームバッファのもの (cache がなければ作業場所)
template <class Store = DeviceStore>
inline void presentArcadeCrt(const uint32_t* src, int srcPitch, uint8_t* fb, size_t fbPitch, const FrameScale& s, ArcadeCrtMap& m,
                        ArcadeCrtShown& shown, uint32_t* line, const FrameOverlay* ov = nullptr, FrameRowCache* cache = nullptr,
                        const FrameOverlay* ov2 = nullptr, const CrtBezel* bezel = nullptr, const FrameOverlay* ov3 = nullptr,
                        const FrameOverlay* ov4 = nullptr, ArcadeCrtPool* pool = nullptr,
                        const uint32_t* gpuFrame = nullptr) {
    using namespace arcade_crt_detail;
    if (bezel != nullptr && bezel->pixels == nullptr) bezel = nullptr;
    using Span = frame_scale_detail::OverlaySpan;
    Span spans[frame_scale_detail::MAX_SPANS];
    const FrameOverlay* const ovs[frame_scale_detail::MAX_OVERLAYS] = {ov, ov2, ov3, ov4};
    const int nspans = frame_scale_detail::overlaySpans(ovs, frame_scale_detail::MAX_OVERLAYS, s, spans);
    cache = usableCache(cache, s);
    if (!m.prepared) arcadeCrtPrepare(src, srcPitch, s, m, shown, cache, false);
    if (!m.prepared) return; // 大きさが合わない
    m.prepared = false;
    const bool all = m.preparedAll || cache == nullptr;
    const uint32_t* const origin = src + (size_t)s.srcY * srcPitch + s.srcX;
    const auto rows = [&](ArcadeCrtMap& m, uint32_t* line, int y0, int y1) {
        clearTags(m);
        for (int y = y0; y < y1; y++) {
            const int fy = s.dstY + y;
            if (!all && !cache->forced(fy, fy + 1)) {
                // 使う元の行: base の 4 行と、near の (2 行 + 上下 3 行ずつ)
                const int first = m.rowTap[y];
                const int lo = clampRow(first - 2, s.srcH), hi = clampRow(first + 5, s.srcH);
                int ga, gb, w;
                haloRow(m, clampRow(first + 1, s.srcH), ga, w);
                haloRow(m, clampRow(first + 2, s.srcH), gb, w);
                if (gb + 1 < m.gh) gb++;
                bool dirty = m.srcDirty[hi + 1] != m.srcDirty[lo];
                for (int g = ga; g <= gb; g++) dirty = dirty || m.gridDirty[g];
                if (!dirty) continue;
            }
            uint32_t* dst = (uint32_t*)(fb + (size_t)fy * fbPitch) + s.dstX;
            // 重ねる絵も枠もない行は、できたところから書く。フレームバッファへの書き込みは遅く、1 行をまとめて書くと
            // 書き終わるのを待つが、少しずつなら次の計算をしている間に進む (Pi 5)
            bool plain = bezel == nullptr;
            for (int i = 0; i < nspans; i++) plain = plain && (fy < spans[i].img->y || fy >= spans[i].img->y + spans[i].img->h);
            // QPU の出力も従来と同じ行キャッシュ、重ね描き、枠を通す。
            if (gpuFrame) {
                const uint32_t* in = gpuFrame + (size_t)y * ((s.dstW + 15) & ~15);
                if (plain) {
                    frame_scale_detail::storeRow<Store>(dst, in, s.dstW);
                    continue;
                }
                frame_scale_detail::copyPixels(line, in, s.dstW);
            } else if (plain) {
                renderRow(m, origin, srcPitch, y, line, [&](int x, int n) {
                    frame_scale_detail::storeRow<Store>(dst + x, line + x, n);
                });
                continue;
            }
            if (!gpuFrame) renderRow(m, origin, srcPitch, y, line, [](int, int) {});
            int x = overlayRow<Store>(dst, line, fy, s, spans, nspans);
            if (bezel != nullptr) {
                const uint32_t* b = bezel->pixels + (size_t)y * bezel->pitch;
                int l = bezel->left[y], r = bezel->right[y];
                if (l > s.dstW) l = s.dstW;
                if (r < l) r = l;
                if (r > s.dstW) r = s.dstW;
                if (x < l) x = l;
                frame_scale_detail::storeRow<Store>(dst, b, l);
                if (x < r) frame_scale_detail::storeRow<Store>(dst + x, line + x, r - x);
                frame_scale_detail::storeRow<Store>(dst + r, b + r, s.dstW - r);
                continue;
            }
            frame_scale_detail::storeRow<Store>(dst + x, line + x, s.dstW - x);
        }
    };
    if (pool == nullptr || pool->line == nullptr) {
        rows(m, line, 0, s.dstH);
    } else {
        // 表は写し、作業場所だけを別にする
        if (pool->map.serial != m.serial) {
            ArcadeCrtMap& h = pool->map;
            int16_t *const a = h.aBuf, *const n = h.nBuf, *const b = h.hBuf, *const t = h.tmp;
            uint16_t* const u = h.uBuf;
            h = m;
            h.aBuf = a, h.nBuf = n, h.hBuf = b, h.tmp = t, h.uBuf = u;
        }
        struct Job {
            decltype(rows)* f;
            int h;
        } job = {&rows, s.dstH};
        pool->run = [](void* p, ArcadeCrtMap& hm, uint32_t* hl, uint32_t c) {
            const Job& j = *(const Job*)p;
            (*j.f)(hm, hl, (int)(j.h * c / kArcadeCrtChunks), (int)(j.h * (c + 1) / kArcadeCrtChunks));
        };
        pool->job = &job;
        pool->done = 0;
        const uint32_t gen = (pool->state & ~0xffu) + 0x100; // ここでは組が残っていないので、ほかのコアは書かない
        __atomic_store_n(&pool->state, gen, __ATOMIC_RELEASE);
        uint32_t mine = 0;
        for (uint32_t c; (c = takeChunk(*pool)) < kArcadeCrtChunks; mine++) pool->run(&job, m, line, c);
        while (__atomic_load_n(&pool->done, __ATOMIC_ACQUIRE) != kArcadeCrtChunks - mine) {
#if defined(__aarch64__)
            asm volatile("yield");
#endif
        }
    }
    if (cache != nullptr) {
        cache->valid = true;
        cache->clearForce();
    }
}

// QPU が別の場所に描いた y0〜y1 行 (写す範囲の上端から数える) を、絵を重ねて fb に写す。rows は y0 行目の先頭
template <class Store = DeviceStore>
inline void presentOverlayRows(const uint32_t* rows, int y0, int y1, uint8_t* fb, size_t fbPitch, const FrameScale& s, uint32_t* line,
                               const FrameOverlay* const* ovs, int n) {
    frame_scale_detail::OverlaySpan spans[frame_scale_detail::MAX_SPANS];
    const int nspans = frame_scale_detail::overlaySpans(ovs, n, s, spans);
    for (int y = y0; y < y1; y++, rows += (s.dstW + 15) & ~15) {
        const int fy = s.dstY + y;
        uint32_t* const dst = (uint32_t*)(fb + (size_t)fy * fbPitch) + s.dstX;
        frame_scale_detail::copyPixels(line, rows, s.dstW);
        const int x = overlayRow<Store>(dst, line, fy, s, spans, nspans);
        frame_scale_detail::storeRow<Store>(dst + x, line + x, s.dstW - x);
    }
}

} // namespace platform
