// ホストで QPU の整数演算を確認するための参照実装。実機のドライバからは使わない。
#pragma once
#include "platform/crt_gpu.h"
#include <vector>

inline void gpuReference(const platform::ArcadeCrtMap& m, const uint32_t* src, uint32_t* dst,
                         const platform::ArcadeCrtParams& p = {}, int fine = 2) {
    using namespace platform::crt_gpu;
    std::vector<Column> xs(stride(m.dstW));
    std::vector<Row> ys(m.dstH);
    std::vector<uint32_t> glow((size_t)fine * fine * m.gw * m.gh);
    columns(xs.data(), m, p, fine);
    rows(ys.data(), m, 0, 0, m.srcW * 4, p, fine);
    packGlow(glow.data(), m, std::vector<uint32_t>(packGlowWork(fine)).data(), fine);
    for (const Row& y : ys) {
        for (int x = 0; x < m.dstW; ++x) {
            const Column& t = xs[x];
            const uint32_t halo = glow.at((y.glow + t.glow) / 4);
            uint32_t rgb = 0xff000000;
            for (int c = 0; c < 24; c += 8) {
                auto byte = [=](uint32_t v) { return v >> c & 255; };
                auto mix = [&](uint32_t row) {
                    int i = t.offset / 4;
                    const uint32_t* a = src + row / 4;
                    return (byte(a[i]) * (256 - t.right) + byte(a[i + (i + 1 < m.srcW)]) * t.right) >> 8;
                };
                uint32_t v = mix(y.top) * (y.beam & 255) + mix(y.bottom) * (y.beam >> 8);
                v = (v * byte(t.aperture)) >> 14;
                if (v > 255) v = 255;
                v += ((255 - v) * byte(halo)) >> 8;
                rgb |= v << c;
            }
            *dst++ = rgb;
        }
    }
}
