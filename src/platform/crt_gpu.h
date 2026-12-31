// Arcade CRT の QPU 入力。色は B, G, R の順に下位から 8 bit ずつ。
// VideoCore IV でも同じ整数演算で描けるよう、光の強さはガンマ変換後の値で近似する。
#pragma once
#include "platform/crt_arcade.h"

namespace platform {
namespace crt_gpu {
struct Column {
    uint32_t offset, right, aperture, glow;
};
struct Row {
    uint32_t top, bottom, beam, glow;
};
constexpr int stride(int w) { return (w + 15) & ~15; }
// QPU がフレームバッファに直接書けるように、枠の幅を 16 の倍数に縮める (1680x1050 の 1400 を 1392 に。横の縮みは 1.5% より小さい)。
// 倍率が整数の枠、幅 1024 より狭い枠、縮めると元の画面より狭くなる枠は変えない
inline void trimBox(FrameScale& s) {
    const int cut = s.dstW % 16;
    if (s.kx || !cut || s.dstW < 1024 || s.dstW - cut < s.srcW) return;
    s.dstW -= cut;
    s.dstX = (s.dstX + cut / 2 + 4) & ~7; // 書く番地も、キャッシュの行の半分にそろえる
}

// 右端にも 1 画素余分に置く。16 画素に満たない端数のレーンも有効なアドレスを読む。
// fine: にじみの表が、格子の何倍の細かさか (2、4、8。packGlow() と合わせる)
inline void columns(Column* out, const ArcadeCrtMap& m, const ArcadeCrtParams& p = {}, int fine = 2) {
    using namespace arcade_crt_detail;
    for (int x = 0; x < stride(m.dstW); ++x) {
        const double u = ((x < m.dstW ? x : m.dstW - 1) + .5) * m.srcW / m.dstW;
        const double s = u < .5 ? 0 : u - .5;
        int left = (int)s;
        const double f = s - left;
        double w = 1 / (1 + expd((.5 - f) / (1.4 * p.mix * p.mix)));
        // 右端の画素は、1 つ左の画素との組にして右の重みを 1 にする (QPU は左右の 2 画素をいつも読むので、画面の右の外を読まないように)
        if (left == m.srcW - 1 && left > 0) left--, w = 1;
        uint32_t mask = 0;
        for (int c = 0; c < 3; ++c) {
            double d = u - (int)u - (2.5 - c) / 3;
            if (d < -.5) d++;
            if (d > .5) d--;
            const double a = p.gapX + (1 - p.gapX) * expd(-.5 * d * d / (p.dotWidth * p.dotWidth));
            mask |= (uint32_t)roundd(128 * (.55 + .45 * a) * p.gain0 * .92) << (8 * c);
        }
        out[x] = {4u * left, (uint32_t)roundd(w * 256), mask, 4u * ((int)(fine * u) / m.kx)};
    }
}

// src は元の画面の左上の番地、pitch はその 1 行のバイト数
inline void rows(Row* out, const ArcadeCrtMap& m, uint32_t src, uint32_t halo, int pitch, const ArcadeCrtParams& p = {}, int fine = 2) {
    using namespace arcade_crt_detail;
    for (int y = 0; y < m.dstH; ++y) {
        const double v = (y + .5) * m.srcH / m.dstH;
        const double t = v - .5;
        const int top = t < 0 ? -1 : (int)t;
        const double f = t - top;
        const auto beam = [&](double d) {
            return (uint32_t)roundd(121 * expd(-.42 * d * d / (p.beam * p.beam)));
        };
        out[y] = {src + pitch * clampRow(top, m.srcH), src + pitch * clampRow(top + 1, m.srcH),
                  beam(f) | (beam(1 - f) << 8), halo + 4u * fine * m.gw * ((int)(fine * v) / m.ky)};
    }
}

// gOut は線形光量 Q18。低輝度の光を残すため折れ線で圧縮。
inline uint32_t light(int32_t v) {
    if (v <= 0) return 0;
    // 255 * (v / 262144)^(1/2.2)
    if (v < 64) return v >> 3;
    if (v < 256) return 8 + ((v - 64) >> 5);
    if (v < 1024) return 14 + ((v - 256) >> 6);
    if (v < 4096) return 26 + ((v - 1024) >> 7);
    if (v < 16384) return 50 + ((v - 4096) >> 8);
    return v < 65536 ? 98 + ((v - 16384) >> 9) : 194;
}
namespace detail {
// a と b を 3:1 で混ぜる
inline uint32_t avg(uint32_t a, uint32_t b) { return (a & b) + (((a ^ b) & 0xfefefeu) >> 1); }
inline uint32_t mix(uint32_t a, uint32_t b) { return avg(a, avg(a, b)); }
// w x h の絵を縦横 2 倍にする。line は 4 * w 個
inline void twice(uint32_t* __restrict out, const uint32_t* __restrict in, int w, int h, uint32_t* line) {
    uint32_t* last = line;
    uint32_t* now = line + 2 * w;
    for (int y = 0; y < h; ++y, in += w) {
        now[0] = in[0];
        for (int x = 1; x < w; ++x) {
            now[2 * x - 1] = mix(in[x - 1], in[x]);
            now[2 * x] = mix(in[x], in[x - 1]);
        }
        now[2 * w - 1] = in[w - 1];
        const uint32_t* const a = y ? last : now;
        uint32_t* __restrict const up = out + (size_t)2 * w * (y ? 2 * y - 1 : 0);
        uint32_t* __restrict const down = out + (size_t)2 * w * 2 * y;
        if (y)
            for (int x = 0; x < 2 * w; ++x) up[x] = mix(a[x], now[x]);
        for (int x = 0; x < 2 * w; ++x) down[x] = mix(now[x], a[x]);
        uint32_t* const t = last;
        last = now;
        now = t;
    }
    for (int x = 0; x < 2 * w; ++x) out[(size_t)2 * w * (2 * h - 1) + x] = last[x];
}
} // namespace detail
// 格子の境目が目立たないよう、2 倍にして上下左右を 3:1 で混ぜるのを繰り返し、格子の fine 倍 (2、4、8) の細かさの表を作る。
// work は packGlowWork(fine) 個の作業場所
constexpr size_t packGlowWork(int fine) {
    const size_t cells = (size_t)kArcadeCrtMaxGrid * kArcadeCrtMaxGrid;
    return 2 * fine * kArcadeCrtMaxGrid + cells + (fine > 2 ? 4 * cells : 0) + (fine > 4 ? 16 * cells : 0);
}
inline void packGlow(uint32_t* out, const ArcadeCrtMap& m, uint32_t* work, int fine = 2) {
    // gOut の光の量は share * glow^2.2 倍になっている。元の量に戻して light() の折れ線を通し、8 ビットの値で glow 倍にする
    const int64_t whole = arcade_crt_detail::roundd(256 / m.share / arcade_crt_detail::powd(m.glow, 2.2));
    const uint32_t scale = (uint32_t)arcade_crt_detail::roundd(256 * m.glow);
    int w = m.gw, h = m.gh;
    uint32_t* const line = work;
    uint32_t* const first = line + 2 * fine * kArcadeCrtMaxGrid;
    for (int i = 0; i < w * h; ++i) {
        const int32_t* p = m.gOut + i * 4;
        const auto c = [&](int32_t v) { return (light((int32_t)(v * whole >> 8)) * scale + 128) >> 8; };
        first[i] = c(p[0]) << 16 | c(p[1]) << 8 | c(p[2]);
    }
    const uint32_t* from = first;
    uint32_t* next = first + w * h;
    for (int k = 2; k <= fine; k *= 2) {
        uint32_t* const to = k == fine ? out : next;
        detail::twice(to, from, w, h, line);
        from = to;
        w *= 2, h *= 2;
        next += w * h;
    }
}
} // namespace crt_gpu
} // namespace platform
