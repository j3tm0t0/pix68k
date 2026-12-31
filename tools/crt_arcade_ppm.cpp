// arcade_crt (src/platform/crt_arcade.h) を 1 枚の絵に掛けて PPM に出す (見た目の調整と、見本との差、計算時間を測るため)。
//   c++ -std=c++17 -O2 -Isrc -o crt_arcade_ppm tools/crt_arcade_ppm.cpp
//   crt_arcade_ppm in.ppm out.ppm [幅 高さ [強さ [回数 [名前=値]...]]]
// help=1 なら、もう 1 つのスレッドが行の計算を手伝う (arcadeCrtHelp())
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

#include "crt_gpu_reference.h"

int main(int argc, char** argv) {
    using namespace platform;
    if (argc < 3) return 1;
    FILE* f = fopen(argv[1], "rb");
    int w, h, mx;
    if (!f || fscanf(f, "P6 %d %d %d", &w, &h, &mx) != 3 || mx != 255) return 1;
    fgetc(f);
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    if (fread(rgb.data(), 1, rgb.size(), f) != rgb.size()) return 1;
    fclose(f);
    std::vector<uint32_t> src((size_t)w * h);
    for (size_t i = 0; i < src.size(); i++) src[i] = (uint32_t)rgb[i * 3] << 16 | (uint32_t)rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
    const int dw = argc > 4 ? atoi(argv[3]) : 1440, dh = argc > 4 ? atoi(argv[4]) : 1080;
    ArcadeCrtParams p;
    if (argc > 5) p.halo = atof(argv[5]);
    const int n = argc > 6 ? atoi(argv[6]) : 1;
    // 残りは「名前=値」(ArcadeCrtParams の値を変えて試す)
    const struct {
        const char* name;
        double* v;
    } keys[] = {{"gapX", &p.gapX},     {"dotWidth", &p.dotWidth}, {"mix", &p.mix},           {"beam", &p.beam},
                {"beamGrow", &p.beamGrow}, {"fill", &p.fill},     {"near", &p.near},         {"nearGain", &p.nearGain},
                {"gain0", &p.gain0},   {"gain1", &p.gain1},       {"haloGain0", &p.haloGain0}, {"haloGain1", &p.haloGain1}, {"glow", &p.glow}, {"share", &p.share}};
    bool help = false;
    int fine = 2; // gpu=1 のときの、にじみの表の細かさ
    for (int i = 7; i < argc; i++)
        if (!strncmp(argv[i], "fine=", 5)) fine = atoi(argv[i] + 5);
    for (int i = 7; i < argc; i++) help = help || !strcmp(argv[i], "help=1");
    for (int i = 7; i < argc; i++)
        for (const auto& k : keys)
            if (const char* e = strchr(argv[i], '='); e != nullptr && strlen(k.name) == (size_t)(e - argv[i]) && !strncmp(argv[i], k.name, strlen(k.name)))
                *k.v = atof(e + 1);
    ArcadeCrtMap m;
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1), sm(arcadeCrtShownBytes(h) / 8 + 1);
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    ArcadeCrtShown shown;
    arcadeCrtShownInit(shown, sm.data(), h);
    if (!arcadeCrtBuild(m, w, h, dw, dh, p)) return 2;
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh;
    std::vector<uint32_t> fb((size_t)dw * dh), line((size_t)dw + 16);
    ArcadeCrtPool pool;
    std::vector<uint64_t> pm(arcadeCrtPoolBytes(dw, w) / 8 + 1);
    arcadeCrtPoolInit(pool, pm.data(), dw, w);
    std::atomic<bool> stop{false};
    std::thread helper;
    if (help) helper = std::thread([&] {
        while (!stop.load(std::memory_order_relaxed)) arcadeCrtHelp(pool);
    });
    using C = std::chrono::steady_clock;
    double best = 1e9, bestHalo = 1e9;
    for (int i = 0; i < n; i++) {
        const auto t0 = C::now();
        presentArcadeCrt(src.data(), w, (uint8_t*)fb.data(), (size_t)dw * 4, s, m, shown, line.data(), nullptr, nullptr, nullptr,
                         nullptr, nullptr, nullptr, help ? &pool : nullptr);
        const auto t1 = C::now();
        arcade_crt_detail::makeHalo(m, shown.sums);
        const auto t2 = C::now();
        const double a = std::chrono::duration<double, std::milli>(t1 - t0).count(), b = std::chrono::duration<double, std::milli>(t2 - t1).count();
        if (a < best) best = a;
        if (b < bestHalo) bestHalo = b;
    }
    stop = true;
    if (help) helper.join();
    printf("%s %dx%d -> %dx%d: %.2f ms (halo %.2f ms, helped %.1f / %u)\n", argv[1], w, h, dw, dh, best, bestHalo,
           (double)pool.helped / n, kArcadeCrtChunks);
    // gpu=1 は同じ入力と halo を使い QPU の計算結果を予測する。上の計測は CPU 版の時間。
    for (int i = 7; i < argc; ++i)
        if (!strcmp(argv[i], "gpu=1")) gpuReference(m, src.data(), fb.data(), p, fine);
    f = fopen(argv[2], "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%d %d\n255\n", dw, dh);
    for (uint32_t v : fb) fputc(v >> 16 & 0xff, f), fputc(v >> 8 & 0xff, f), fputc(v & 0xff, f);
    fclose(f);
    return 0;
}
