// arcade_crt の行の計算の、x86_64 の AVX2 の版 (PIX68K_ARCADE_CRT_X86)。platform/crt_arcade.h の中で読み込む (単独では使わない)。
//
// 16 ビットの浮動小数の版と同じ表と作業場所 (半精度の値) を使い、F16C で 32 ビットの浮動小数にして 8 画素ずつ計算する。
// 途中の丸めが細かいぶん、16 ビットの版と絵は完全には同じでないが、差は 8 ビットで 1 段より小さい。
// ビルドは x86-64 の基本の命令のままで、ここの関数だけを AVX2、FMA、F16C にする。呼ぶのは、CPU が対応しているとき
// (cpuHasAvx2()) だけ。
//
// Windows の GCC は、32 バイトの値をスタックに退避するときの揃えを守らないことがあるので、このヘッダを使うターゲットには
// -Wa,-muse-unaligned-vector-move を付ける (CMakeLists.txt)。
#pragma once

#if defined(__clang__)
#pragma clang attribute push(__attribute__((target("avx2,fma,f16c"))), apply_to = function)
#else
#pragma GCC push_options
#pragma GCC target("avx2,fma,f16c")
#endif

namespace platform {
namespace arcade_crt_detail {
namespace x86 {

typedef __m256 F8;

inline int16_t f16bits(double x) { return (int16_t)_cvtss_sh((float)x, _MM_FROUND_TO_NEAREST_INT); }
inline float f16value(int16_t b) { return _cvtsh_ss((unsigned short)b); }
inline __m128i load128(const void* p) { return _mm_loadu_si128((const __m128i*)p); }
inline F8 loadF(const void* p) { return _mm256_cvtph_ps(load128(p)); }
inline void storeF(void* p, F8 v) { _mm_storeu_si128((__m128i*)p, _mm256_cvtps_ph(v, _MM_FROUND_TO_NEAREST_INT)); }
// 半精度の 8 個から、sh (バイトの位置) の並びで取り出す
inline F8 pick(const int16_t* p, __m128i sh) { return _mm256_cvtph_ps(_mm_shuffle_epi8(load128(p), sh)); }
inline F8 set1(float v) { return _mm256_set1_ps(v); }
inline F8 mul(F8 a, F8 b) { return _mm256_mul_ps(a, b); }
inline F8 add(F8 a, F8 b) { return _mm256_add_ps(a, b); }
inline F8 sub(F8 a, F8 b) { return _mm256_sub_ps(a, b); }
inline F8 madd(F8 a, F8 b, F8 c) { return _mm256_fmadd_ps(a, b, c); } // a * b + c
inline F8 vmin(F8 a, F8 b) { return _mm256_min_ps(a, b); }

// 浮動小数の版の表 (initTables() が呼ぶ)
inline void initTables(ArcadeCrtMap& m, const ArcadeCrtParams& p, double keep) {
    for (int c = 0; c < 3; c++) {
        const double cen = (c + 0.5) / 3;
        double w[3];
        for (int j = 0; j < 3; j++) {
            const double d = (j - 1 + 0.5 - cen) / p.mix;
            w[j] = expd(-d * d / 2);
        }
        for (int j = 0; j < 3; j++) m.fMix[c][j] = f16bits(w[j] / (w[0] + w[1] + w[2]));
    }
    const double y0 = powd(0.4, 0.5), b = (1 - y0) / 0.6;
    m.fFill[0] = f16bits(p.fill * (1 - b));
    m.fFill[1] = f16bits(p.fill * b);
    const double n0 = powd(0.1, 0.2), n1 = powd(0.5, 0.2), d0 = (n1 - n0) / 0.4, d1 = (1 - n1) / 0.5, c = (d1 - d0) / 0.9;
    m.fNearLin[0] = f16bits(n0 - 0.1 * d0 + 0.05 * c);
    m.fNearLin[1] = f16bits(d0 - 0.6 * c);
    m.fNearLin[2] = f16bits(c);
    // 8 ビットに戻すときの、2 の累乗ごとの倍率 (指数 e の下の 3 ビットと上の 2 ビットの表の積)。1.0 は 2^14 (指数は 29)
    for (int i = 0; i < 8; i++) m.encLo[i] = (float)powd(2, i / 2.2);
    for (int i = 0; i < 8; i++) m.encHi[i] = i < 4 ? (float)(kEncScale * 255 * powd(2, (8 * i - 29) / 2.2)) : 0;
    m.fOne = f16bits(keep * kFpOne);
    m.fNearC = f16bits(p.near * 1.6 * powd(p.nearGain, 2.2) * keep * kFpOne);
    m.fSpill = f16bits(0.1);
    for (int y = 0; y < kArcadeCrtNoise; y++)
        for (int x = 0; x < kArcadeCrtNoise + 16; x++) m.fNoise[y][x] = f16bits((m.noise[y][x] + 0.5) / 256 - 0.5);
}

// 元の 8 画素の、色 c (0 が R) を 0 から 255 の浮動小数にする
inline F8 channel(__m256i p, int c) {
    return _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srl_epi32(p, _mm_cvtsi32_si128(16 - 8 * c)), _mm256_set1_epi32(0xff)));
}
// in の x から 8 画素 (n より先は 0)
inline __m256i loadPixels(const uint32_t* in, int x, int n) {
    if (x + 8 <= n) return _mm256_loadu_si256((const __m256i*)(in + x));
    uint32_t rest[8] = {};
    for (int i = x; i < n; i++) rest[i - x] = in[i];
    return _mm256_loadu_si256((const __m256i*)rest);
}

// 元の 1 行を広げて A を作る (1.0 は 1)
inline void makeA(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW, W = m.aStride;
    int16_t *l[3], *v[3], *f[3];
    for (int c = 0; c < 3; c++) {
        l[c] = m.tmp + c * S + 8;
        v[c] = m.tmp + (3 + c * 2) * S + 8;
        f[c] = v[c] + S;
    }
    const F8 k0 = set1(kLin[0]), k1 = set1(kLin[1]), k2 = set1(kLin[2]), k3 = set1(kLin[3]), inv = set1(1.0f / 255);
    for (int x = 0; x < n; x += 8) {
        const __m256i p = loadPixels(in, x, n);
        for (int c = 0; c < 3; c++) {
            const F8 t = mul(channel(p, c), inv);
            storeF(l[c] + x, mul(mul(t, t), madd(t, madd(t, madd(t, k3, k2), k1), k0)));
        }
    }
    const F8 fa = set1(f16value(m.fFill[0])), fb = set1(f16value(m.fFill[1]));
    for (int c = 0; c < 3; c++) {
        l[c][-1] = l[c][0];
        l[c][n] = l[c][n - 1];
        const F8 w0 = set1(f16value(m.fMix[c][0])), w1 = set1(f16value(m.fMix[c][1])), w2 = set1(f16value(m.fMix[c][2]));
        const int16_t* const p = l[c];
        int16_t *const vo = v[c], *const fo = f[c];
        for (int x = 0; x < n; x += 8) {
            const F8 t = madd(loadF(p + x + 1), w2, madd(loadF(p + x), w1, mul(loadF(p + x - 1), w0)));
            storeF(vo + x, t);
            storeF(fo + x, mul(mul(t, t), madd(t, fb, fa)));
        }
        // 右の端の外は、重み 0 で読まれる
        for (int i = 0; i < 16; i++) vo[n + i] = fo[n + i] = 0;
    }
    int16_t* a = m.aBuf + (size_t)slot * 3 * W;
    const int16_t* w = m.wP0;
    const uint16_t* block = m.blockA;
    const uint8_t* shuf = m.shufA;
    for (int x = 0; x < m.dstW; x += 8, a += 24, w += 96, block++, shuf += 16) {
        const int b = *block;
        const __m128i sh = load128(shuf);
        for (int c = 0; c < 3; c++) {
            F8 r = mul(pick(v[c] + b, sh), loadF(w + c * 32));
            r = madd(pick(v[c] + b + 1, sh), loadF(w + c * 32 + 8), r);
            r = madd(pick(f[c] + b, sh), loadF(w + c * 32 + 16), r);
            r = madd(pick(f[c] + b + 1, sh), loadF(w + c * 32 + 24), r);
            storeF(a + c * 8, r);
        }
    }
}

// near の横のぼかし: 元の 1 行 (8 ビットの色) を 1-6-15-20-15-6-1 で混ぜる (255 が 1)
inline void makeNearH(ArcadeCrtMap& m, const uint32_t* in, int slot) {
    const int S = m.sStride, n = m.srcW;
    int16_t* p[3];
    for (int c = 0; c < 3; c++) p[c] = m.tmp + (5 + c) * S + 8;
    for (int x = 0; x < n; x += 8) {
        const __m256i px = loadPixels(in, x, n);
        for (int c = 0; c < 3; c++) storeF(p[c] + x, channel(px, c));
    }
    const float k = 1.0f / 16320;
    const F8 w0 = set1(20 * k), w1 = set1(15 * k), w2 = set1(6 * k), w3 = set1(k);
    for (int c = 0; c < 3; c++) {
        int16_t* const q = p[c];
        for (int i = 1; i <= 3; i++) q[-i] = q[0], q[n - 1 + i] = q[n - 1];
        int16_t* const o = m.nBuf + ((size_t)slot * 3 + c) * S;
        for (int x = 0; x < n; x += 8) {
            F8 v = mul(loadF(q + x), w0);
            v = madd(add(loadF(q + x - 1), loadF(q + x + 1)), w1, v);
            v = madd(add(loadF(q + x - 2), loadF(q + x + 2)), w2, v);
            storeF(o + x, madd(add(loadF(q + x - 3), loadF(q + x + 3)), w3, v));
        }
    }
}

// halo の 1 行 (縮めた絵の g 行目) を横に広げる (1.0 は kFpOne)
inline void makeU(ArcadeCrtMap& m, int g, int slot) {
    const int32_t* const row = m.gOut + (size_t)g * m.gw * 4;
    int16_t* t[3]; // [ます目]
    for (int c = 0; c < 3; c++) t[c] = m.tmp + c * m.sStride;
    const __m128 scale = _mm_set1_ps((float)(kFpOne / 262144));
    for (int i = 0; i < m.gw; i++) {
        const __m128i v = _mm_cvtps_ph(_mm_mul_ps(_mm_cvtepi32_ps(load128(row + i * 4)), scale), _MM_FROUND_TO_NEAREST_INT);
        int16_t q[8];
        _mm_storeu_si128((__m128i*)q, v);
        for (int c = 0; c < 3; c++) t[c][i] = q[c];
    }
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 16; i++) t[c][m.gw + i] = t[c][m.gw - 1];
    int16_t* o = (int16_t*)m.uBuf + (size_t)slot * 3 * m.aStride;
    for (int x = 0; x < m.dstW; x += 8, o += 24) {
        const int b = m.blockU[x >> 3];
        const __m128i sh = load128(m.shufU + x * 2);
        const F8 w = loadF(m.wU + x);
        for (int c = 0; c < 3; c++) {
            const F8 p = pick(t[c] + b, sh), q = pick(t[c] + b + 1, sh);
            storeF(o + c * 8, madd(sub(q, p), w, p));
        }
    }
}

// 元の r 行目の高さでの near + halo (1.0 は kFpOne)。引数は固定小数の版と同じ
inline void makeH(ArcadeCrtMap& m, int, const int* n, int u0, int u1, int w, int slot) {
    const int S = m.sStride, W = m.aStride, sw = m.srcW;
    const F8 wb = set1(w / 256.0f), wa = set1(1 - w / 256.0f);
    const F8 n0 = set1(f16value(m.fNearLin[0])), n1 = set1(f16value(m.fNearLin[1])), n2 = set1(f16value(m.fNearLin[2]));
    const F8 nearC = set1(f16value(m.fNearC));
    const F8 c0 = set1(1.0f / 64), c1 = set1(6.0f / 64), c2 = set1(15.0f / 64), c3 = set1(20.0f / 64);
    int16_t* t[3]; // near の光の量。t[c][0] が桁 -1
    for (int c = 0; c < 3; c++) {
        t[c] = m.tmp + (8 + c) * S + 8;
        const int16_t* q[7];
        for (int i = 0; i < 7; i++) q[i] = m.nBuf + ((size_t)n[i] * 3 + c) * S;
        for (int x = 0; x < sw; x += 8) {
            F8 v = mul(add(loadF(q[0] + x), loadF(q[6] + x)), c0);
            v = madd(add(loadF(q[1] + x), loadF(q[5] + x)), c1, v);
            v = madd(add(loadF(q[2] + x), loadF(q[4] + x)), c2, v);
            v = madd(loadF(q[3] + x), c3, v);
            const F8 k = madd(v, madd(v, n2, n1), n0);
            storeF(t[c] + 1 + x, mul(mul(mul(v, v), k), nearC));
        }
        t[c][0] = t[c][1];
        for (int i = 1; i <= 16; i++) t[c][sw + i] = t[c][sw];
    }
    const int16_t* a = (const int16_t*)m.uBuf + (size_t)u0 * 3 * W;
    const int16_t* b = (const int16_t*)m.uBuf + (size_t)u1 * 3 * W;
    int16_t* o = m.hBuf + (size_t)slot * 3 * W;
    for (int x = 0; x < m.dstW; x += 8, a += 24, b += 24, o += 24) {
        const int bk = m.blockN[x >> 3];
        const __m128i sh = load128(m.shufN + x * 2);
        const F8 p0 = loadF(m.wN0 + x), p1 = loadF(m.wN1 + x);
        for (int c = 0; c < 3; c++) {
            const F8 h = madd(loadF(b + c * 8), wb, mul(loadF(a + c * 8), wa));
            storeF(o + c * 8, madd(pick(t[c] + bk + 1, sh), p1, madd(pick(t[c] + bk, sh), p0, h)));
        }
    }
}

// 表示の y 行目を out に作る。引数は固定小数の版と同じ。64 画素ずつ emit() を呼ぶ
template <class Emit>
inline void makeRow(const ArcadeCrtMap& m, int y, const int* a, int h0, int h1, uint32_t* out, Emit&& emit) {
    const int W = m.aStride;
    const int16_t *A0 = m.aBuf + (size_t)a[0] * 3 * W, *A1 = m.aBuf + (size_t)a[1] * 3 * W, *A2 = m.aBuf + (size_t)a[2] * 3 * W,
                  *A3 = m.aBuf + (size_t)a[3] * 3 * W, *H0 = m.hBuf + (size_t)h0 * 3 * W, *H1 = m.hBuf + (size_t)h1 * 3 * W;
    const int16_t* nz[3];
    for (int c = 0; c < 3; c++) nz[c] = m.fNoise[(y + c * 21) & (kArcadeCrtNoise - 1)];
    F8 k[8];
    for (int i = 0; i < 8; i++) k[i] = set1(f16value(m.rowC[y * 8 + i]));
    const F8 t1 = set1(f16value(m.rowT[y])), spillK = set1(f16value(m.fSpill)), one = set1(f16value(m.fOne));
    const F8 zero = _mm256_setzero_ps(), top = set1(255), mid = set1((float)kEncMid), etop = set1((float)kEncTop);
    const F8 encLo = _mm256_loadu_ps(m.encLo), encHi = _mm256_loadu_ps(m.encHi);
    const __m256i mant = _mm256_set1_epi32(0x007fffff), unit = _mm256_set1_epi32(0x3f800000), bias = _mm256_set1_epi32(112);
    const __m256i alpha = _mm256_set1_epi32((int)0xff000000u);
    static_assert(kArcadeCrtNoise == 64, "noise");
    for (int x0 = 0; x0 < m.dstW; x0 += 64) {
        const int num = m.dstW - x0 < 64 ? m.dstW - x0 : 64;
        for (int x = 0; x < num; x += 8, A0 += 24, A1 += 24, A2 += 24, A3 += 24, H0 += 24, H1 += 24) {
            F8 b[3], q[3];
            for (int c = 0; c < 3; c++) {
                // A * (c0 + c1 * A) の 4 行分
                const F8 a0 = loadF(A0 + c * 8), a1 = loadF(A1 + c * 8), a2 = loadF(A2 + c * 8), a3 = loadF(A3 + c * 8);
                F8 r = mul(a0, k[0]), t = mul(a2, k[4]);
                r = madd(mul(a0, a0), k[1], r);
                t = madd(mul(a2, a2), k[5], t);
                r = madd(a1, k[2], r);
                t = madd(a3, k[6], t);
                r = madd(mul(a1, a1), k[3], r);
                t = madd(mul(a3, a3), k[7], t);
                b[c] = add(r, t);
                q[c] = vmin(b[c], one);
            }
            // 1.0 を超えたぶんの和
            const F8 spill = mul(sub(add(add(b[0], b[1]), b[2]), add(add(q[0], q[1]), q[2])), spillK);
            __m256i px = alpha;
            for (int c = 0; c < 3; c++) {
                const F8 ha = loadF(H0 + c * 8);
                const F8 h = madd(sub(loadF(H1 + c * 8), ha), t1, ha);
                const F8 v = _mm256_max_ps(add(vmin(add(q[c], spill), one), h), zero);
                // v = mm * 2^e (mm は 1 から 2) に分け、mm の 2 次式と e の表を掛ける。0 は倍率を 0 にする
                const __m256i bits = _mm256_castps_si256(v);
                const __m256i e = _mm256_max_epi32(_mm256_sub_epi32(_mm256_srli_epi32(bits, 23), bias), _mm256_setzero_si256());
                const F8 scale = mul(_mm256_permutevar8x32_ps(encLo, e), _mm256_permutevar8x32_ps(encHi, _mm256_srli_epi32(e, 3)));
                const F8 mm = sub(_mm256_castsi256_ps(_mm256_or_si256(_mm256_and_si256(bits, mant), unit)), mid);
                const F8 poly = _mm256_fnmadd_ps(mm, mm, etop);
                const F8 nonzero = _mm256_cmp_ps(v, zero, _CMP_GT_OQ);
                // 乱れを足して整数に丸める
                F8 o = madd(poly, _mm256_and_ps(scale, nonzero), loadF(nz[c] + x));
                o = _mm256_max_ps(vmin(o, top), zero);
                px = _mm256_or_si256(px, _mm256_sll_epi32(_mm256_cvtps_epi32(o), _mm_cvtsi32_si128(16 - 8 * c)));
            }
            _mm256_storeu_si256((__m256i*)(out + x0 + x), px);
        }
        emit(x0, num);
    }
}

} // namespace x86
} // namespace arcade_crt_detail
} // namespace platform

#if defined(__clang__)
#pragma clang attribute pop
#else
#pragma GCC pop_options
#endif
