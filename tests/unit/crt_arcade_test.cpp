// platform/crt_arcade.h (video_filter=arcade_crt) の試験。
//   - 変わった行だけを書いた絵が、すべての行を書いた絵といつも同じ (広い光が変わっていない行に及ぶぶんも含めて)
//   - 止まった絵では 1 行も書かない。黒い画面は真っ黒のまま
//   - 固定小数の版 (crt_arcade_scalar_test) は、どの機種とコンパイラでも同じ絵になる (絵のハッシュ)
//   - 浮動小数の版 (16 ビットの PIX68K_ARCADE_CRT_FP16 と、AVX2 の PIX68K_ARCADE_CRT_X86) は、丸めがコンパイラで変わりうるので、ハッシュの代わりに
//     固定小数の版の絵の明るさ (縦横 4 つずつに分けた平均) と比べる
//   - 引数に fixed か floating を付けると、CPU を調べて選んだ版がそれかどうかと、小さな絵だけを試す (QEMU で CPU を替えて動かす)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <thread>
#include <vector>

#include "../../tools/crt_gpu_reference.h"

using namespace platform;

static int failures = 0;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++; \
        } \
    } while (0)

static int stores = 0; // 書いた回数
struct CountStore {
    typedef frame_scale_detail::V4 V4;
    static void store4(uint32_t* p, uint32_t v) { *p = v, stores++; }
    static void store16(uint32_t* p, V4 v) { memcpy(p, &v, 16), stores++; }
    static void store64(uint32_t* p, V4 a, V4 b, V4 c, V4 d) { store16(p, a), store16(p + 4, b), store16(p + 8, c), store16(p + 12, d); }
};

static uint32_t rng = 1;
static uint32_t rnd() {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

struct Screen { // フレームバッファ 1 枚と、その控え
    std::vector<uint32_t> fb, prev;
    std::vector<uint64_t> mem;
    FrameRowCache cache;
    ArcadeCrtShown shown;
    Screen(int fbW, int fbH, int pitch, int h) : fb((size_t)fbW * fbH, 0x12345678u), prev((size_t)pitch * h),
          mem(arcadeCrtShownBytes(h) / 8 + 1, 0xa5a5a5a5a5a5a5a5ull) { // 控えは、初めに何が入っていてもよい
        cache.pixels = prev.data();
        cache.pitch = pitch;
        cache.rows = h;
        arcadeCrtShownInit(shown, mem.data(), h);
    }
};

static uint64_t hashOf(const std::vector<uint32_t>& v) {
    uint64_t h = 1469598103934665603ull;
    for (uint32_t p : v) h = (h ^ p) * 1099511628211ull;
    return h;
}

static double cells[48]; // 乱数の絵の、縦横 4 つずつに分けた色ごとの平均

static uint64_t testSize(int w, int h, int dw, int dh) {
    printf("arcade_crt %dx%d -> %dx%d\n", w, h, dw, dh);
    const int pitch = w + 16, fbW = dw + 21, fbH = dh + 9;
    std::vector<uint32_t> src((size_t)pitch * h, 0), line((size_t)dw + 8);
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1);
    ArcadeCrtMap m;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    CHECK(arcadeCrtBuild(m, w, h, dw, dh));
    if (!m.valid) return 0;
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh, s.dstX = 8, s.dstY = 5;
    // 2 枚のフレームバッファに交互に書く (hdmi_mode= のとき) のも一緒に試す
    Screen a(fbW, fbH, pitch, h), b(fbW, fbH, pitch, h), full(fbW, fbH, pitch, h);
    std::vector<uint32_t> img(64 * 32, 0xffabcdefu);
    FrameOverlay ov;
    ov.pixels = img.data();
    ov.x = 40, ov.y = 30, ov.w = 64, ov.h = 32;
    uint64_t hash = 0;
    int partial = 0;
    for (int f = 0; f < 24; f++) {
        if (f == 1) src[(size_t)(h / 2) * pitch + w / 2] = 0x080808; // 暗い 1 画素
        else if (f == 2) src[(size_t)(h / 3) * pitch + 3] = 0xffffff;
        else if (f == 3) src[(size_t)(h / 3) * pitch + 3] = 0; // 消す
        else if (f == 5) for (auto& p : src) p = 0xffffff;
        else if (f == 6) for (auto& p : src) p = 0;
        else if (f == 7) for (auto& p : src) p = rnd();
        else if (f > 8 && f % 3) {
            const int y0 = (int)(rnd() % h), x0 = (int)(rnd() % w), n = (int)(rnd() % 40);
            const uint32_t c = rnd();
            for (int y = y0; y < h && y < y0 + n; y++)
                for (int x = x0; x < w && x < x0 + n; x++) src[(size_t)y * pitch + x] = c;
        }
        const bool withOv = f >= 10 && f < 18;
        Screen& t = f >= 12 && (f & 1) ? b : a;
        if (f == 10 || f == 11 || f == 12 || f == 13 || f == 18 || f == 19) t.cache.force(ov.y, ov.y + ov.h);
        stores = 0;
        if (f % 4 == 1) arcadeCrtPrepare(src.data(), pitch, s, m, t.shown, &t.cache, f % 8 == 5); // 先に済ませても、すべての行を書くことにしても同じ
        presentArcadeCrt<CountStore>(src.data(), pitch, (uint8_t*)t.fb.data(), (size_t)fbW * 4, s, m, t.shown, line.data(), withOv ? &ov : nullptr, &t.cache);
        if (f == 4 || f == 8) CHECK(stores == 0); // 変わっていない
        if (stores > 0 && stores < dw * dh / 4 - dw) partial++;
        presentArcadeCrt<CountStore>(src.data(), pitch, (uint8_t*)full.fb.data(), (size_t)fbW * 4, s, m, full.shown, line.data(), withOv ? &ov : nullptr);
        CHECK(memcmp(t.fb.data(), full.fb.data(), t.fb.size() * 4) == 0);
        if (f == 0 || f == 6)
            for (int y = 0; y < dh; y++)
                for (int x = 0; x < dw; x++)
                    if (full.fb[(size_t)(y + s.dstY) * fbW + x + s.dstX] != 0xff000000u) {
                        CHECK(!"black is not black");
                        y = dh;
                        break;
                    }
        if (f == 7) {
            hash = hashOf(full.fb);
            for (int i = 0; i < 48; i++) {
                const int cx = i / 3 % 4, cy = i / 12, c = i % 3 * 8;
                long long sum = 0, num = 0;
                for (int y = dh * cy / 4; y < dh * (cy + 1) / 4; y++)
                    for (int x = dw * cx / 4; x < dw * (cx + 1) / 4; x++) sum += full.fb[(size_t)(y + s.dstY) * fbW + x + s.dstX] >> c & 0xff, num++;
                cells[i] = (double)sum / (double)num;
            }
        }
    }
    if (h >= 64) CHECK(partial > 0); // 一部の行だけを書いたフレームもあった
    // 枠の外は書かない
    CHECK(a.fb[0] == 0x12345678u && a.fb[(size_t)(s.dstY + 1) * fbW + s.dstX - 1] == 0x12345678u &&
          a.fb[(size_t)(s.dstY + 1) * fbW + s.dstX + dw] == 0x12345678u && a.fb.back() == 0x12345678u);
    return hash;
}

// もう 1 つのコアが行の計算を手伝っても、絵は同じ (重ねる絵と、変わった行だけを書くときも)。来なくても進む
static void testHelp() {
    const int w = 512, h = 512, dw = 1160, dh = 870;
    std::vector<uint32_t> src((size_t)w * h), line((size_t)dw + 8);
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1), pm(arcadeCrtPoolBytes(dw, w) / 8 + 1);
    ArcadeCrtMap m;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    CHECK(arcadeCrtBuild(m, w, h, dw, dh));
    ArcadeCrtPool pool;
    arcadeCrtPoolInit(pool, pm.data(), dw, w);
    CHECK(!arcadeCrtHelp(pool)); // まだ仕事がない
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh;
    Screen a(dw, dh, w, h), b(dw, dh, w, h);
    std::vector<uint32_t> img(64 * 32, 0xffabcdefu);
    FrameOverlay ov;
    ov.pixels = img.data();
    ov.x = 40, ov.y = 90, ov.w = 64, ov.h = 32;
    std::atomic<bool> stop{false};
    std::thread t;
    for (int f = 0; f < 60; f++) {
        if (f % 10 == 0) for (auto& p : src) p = rnd();
        for (int y = f * 7; y < f * 7 + 20; y++) src[(size_t)y * w + f] = rnd();
        if (f == 10) t = std::thread([&] { while (!stop.load()) arcadeCrtHelp(pool); });
        if (f == 30) { // 大きさを変えずに表を作り直す
            CHECK(arcadeCrtBuild(m, w, h, dw, dh));
        }
        if (f == 20) a.cache.force(90, 122), b.cache.force(90, 122);
        const FrameOverlay* const o = f >= 20 ? &ov : nullptr;
        presentArcadeCrt(src.data(), w, (uint8_t*)a.fb.data(), (size_t)dw * 4, s, m, a.shown, line.data(), o, &a.cache);
        presentArcadeCrt(src.data(), w, (uint8_t*)b.fb.data(), (size_t)dw * 4, s, m, b.shown, line.data(), o, &b.cache, nullptr, nullptr,
                        nullptr, nullptr, &pool);
        CHECK(memcmp(a.fb.data(), b.fb.data(), a.fb.size() * 4) == 0);
        if (f == 9) CHECK(pool.helped == 0);
    }
    stop = true;
    t.join();
    printf("helped %u / %u\n", pool.helped, 50 * kArcadeCrtChunks);
}

// モニタの枠: ガラスの外は枠の絵、中は枠なしと同じ絵 (重ねる絵があるときも)
static void testBezel() {
    const int w = 256, h = 240, dw = 1160, dh = 870;
    std::vector<uint32_t> src((size_t)w * h), line((size_t)dw + 8), glass((size_t)dw * dh, 0xff223344u);
    for (auto& p : src) p = rnd();
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1);
    ArcadeCrtMap m;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    CHECK(arcadeCrtBuild(m, w, h, dw, dh));
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh;
    std::vector<uint16_t> left((size_t)dh), right((size_t)dh);
    for (int y = 0; y < dh; y++) { // 角の丸いガラス。1 行もガラスのない行と、端まである行も入れる
        const int d = y < dh / 2 ? y : dh - 1 - y, cut = d < 60 ? 60 - d : 0;
        left[(size_t)y] = (uint16_t)(y == 0 ? dw : cut), right[(size_t)y] = (uint16_t)(y == 0 ? dw : dw - cut);
    }
    CrtBezel cb;
    cb.pixels = glass.data();
    cb.pitch = dw;
    cb.left = left.data(), cb.right = right.data();
    std::vector<uint32_t> img(64 * 32, 0xffabcdefu);
    FrameOverlay ov;
    ov.pixels = img.data();
    ov.x = 100, ov.y = 90, ov.w = 64, ov.h = 32;
    Screen a(dw, dh, w, h), b(dw, dh, w, h);
    for (int f = 0; f < 4; f++) {
        const FrameOverlay* const o = f >= 2 ? &ov : nullptr;
        if (f == 2) a.cache.force(90, 122), b.cache.force(90, 122);
        for (int i = 0; i < 50; i++) src[rnd() % src.size()] = rnd();
        presentArcadeCrt(src.data(), w, (uint8_t*)a.fb.data(), (size_t)dw * 4, s, m, a.shown, line.data(), o, &a.cache);
        presentArcadeCrt(src.data(), w, (uint8_t*)b.fb.data(), (size_t)dw * 4, s, m, b.shown, line.data(), o, &b.cache, nullptr, &cb);
        size_t bad = 0;
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++) {
                const size_t i = (size_t)y * dw + x;
                bad += b.fb[i] != (x >= left[(size_t)y] && x < right[(size_t)y] ? a.fb[i] : 0xff223344u);
            }
        CHECK(bad == 0);
    }
}

// 平らな色の画面の明るさが、元とほぼ同じ (全体の明るさを落とさない)。明るいほど明るい
static void testLevels() {
    const int w = 256, h = 256, dw = 1024, dh = 768;
    std::vector<uint32_t> src((size_t)w * h), line((size_t)dw + 8), fb((size_t)dw * dh);
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1), sm(arcadeCrtShownBytes(h) / 8 + 1, 0xa5a5a5a5a5a5a5a5ull);
    ArcadeCrtMap m;
    ArcadeCrtShown shown;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    arcadeCrtShownInit(shown, sm.data(), h);
    CHECK(arcadeCrtBuild(m, w, h, dw, dh));
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh;
    double last = -1;
    for (int v = 0; v < 256; v += 15) {
        for (auto& p : src) p = 0x010101u * (uint32_t)v;
        presentArcadeCrt<CountStore>(src.data(), w, (uint8_t*)fb.data(), (size_t)dw * 4, s, m, shown, line.data());
        double sum = 0;
        for (int y = dh / 4; y < dh * 3 / 4; y++)
            for (int x = dw / 4; x < dw * 3 / 4; x++) sum += fb[(size_t)y * dw + x] >> 8 & 0xff;
        const double mean = sum / (dw / 2) / (dh / 2);
        CHECK(mean > last);
        CHECK(mean > v * 0.8 - 1 && mean < v * 1.1 + 1);
        last = mean;
    }
#if !defined(PIX68K_ARCADE_CRT_FP16)
    // 8 ビットに戻す式は、光の量が増えれば減らない (丸めの 1/256 段ぶんを除く)
    int prev = 0;
    for (int v = 0; v < 65536; v++) {
        const int e = arcade_crt_detail::encode(m, v);
        CHECK(e >= prev - 8 && e <= 65280);
        if (e > prev) prev = e;
    }
    CHECK(prev >= 65280 - 16);
#endif
}

// 浮動小数の版を試すか (x86_64 では、CPU が AVX2 に対応していなければ固定小数の版になる)
static bool floating() {
#if defined(PIX68K_ARCADE_CRT_FP16)
    return true;
#elif defined(PIX68K_ARCADE_CRT_X86)
    return cpuHasAvx2();
#else
    return false;
#endif
}

#if defined(PIX68K_ARCADE_CRT_FP16) || defined(PIX68K_ARCADE_CRT_X86)
// 固定小数の版の cells (PRINT_CELLS=1 で出したもの)。並びは main の cases と同じ
static const double kCells[10][48] = {
    {150.16, 149.75, 150.52, 149.94, 151.80, 150.50, 150.83, 150.54, 151.37, 149.43, 149.84, 149.67, 151.33, 152.70, 154.28, 151.61,
     152.39, 153.98, 154.06, 152.84, 153.03, 152.05, 150.55, 152.13, 152.27, 152.36, 152.91, 152.87, 150.11, 154.88, 152.76, 152.45,
     153.41, 150.41, 150.56, 152.31, 152.16, 146.50, 150.27, 151.85, 149.97, 148.89, 151.57, 151.24, 150.64, 148.58, 149.79, 152.06},
    {151.17, 150.90, 150.22, 151.19, 151.23, 151.57, 151.25, 151.13, 151.66, 150.41, 150.48, 151.11, 152.54, 151.76, 152.63, 152.80,
     152.72, 153.22, 153.66, 153.07, 153.22, 151.09, 151.11, 151.89, 152.50, 152.47, 151.78, 152.66, 153.31, 153.27, 153.40, 153.80,
     153.44, 152.32, 151.26, 152.43, 149.74, 150.98, 151.02, 152.22, 151.25, 151.49, 151.94, 150.98, 152.02, 151.45, 150.00, 150.09},
    {150.97, 150.81, 151.03, 152.14, 150.89, 151.95, 151.53, 150.60, 151.74, 150.55, 151.10, 150.96, 151.65, 150.41, 152.92, 153.14,
     153.33, 154.11, 153.51, 153.56, 154.19, 152.96, 152.05, 152.19, 151.36, 151.76, 152.40, 153.49, 152.84, 153.86, 153.54, 153.37,
     153.34, 151.66, 151.02, 153.31, 151.04, 150.14, 150.40, 152.42, 151.36, 152.07, 152.33, 152.25, 151.84, 150.40, 150.41, 151.29},
    {150.47, 151.18, 151.51, 152.27, 150.65, 152.09, 151.51, 151.57, 153.42, 151.15, 150.65, 150.70, 153.10, 152.46, 152.60, 154.38,
     153.07, 153.73, 153.70, 153.12, 154.60, 152.62, 152.81, 152.84, 152.58, 151.98, 152.68, 153.54, 153.01, 153.97, 154.10, 153.98,
     154.17, 152.53, 152.84, 152.15, 150.26, 150.77, 152.43, 152.70, 151.36, 151.72, 152.13, 151.30, 152.34, 151.33, 150.76, 151.46},
    {149.94, 150.11, 149.82, 152.45, 151.05, 152.27, 153.91, 152.55, 151.59, 149.99, 150.13, 152.40, 151.43, 152.18, 151.02, 154.33,
     152.66, 152.74, 153.44, 152.15, 154.39, 151.57, 151.39, 151.42, 151.98, 151.95, 151.97, 153.06, 153.52, 153.83, 153.85, 153.97,
     153.84, 153.60, 149.60, 150.78, 149.69, 150.84, 149.62, 152.83, 151.99, 150.06, 152.18, 150.74, 151.86, 149.65, 149.27, 150.09},
    {149.14, 150.49, 152.22, 151.18, 153.28, 154.35, 153.61, 152.81, 151.98, 149.25, 150.76, 151.33, 152.13, 151.10, 153.13, 153.72,
     152.63, 154.08, 154.26, 152.34, 152.21, 152.20, 152.47, 152.53, 151.53, 151.44, 151.64, 154.38, 153.09, 152.67, 150.66, 153.56,
     153.04, 150.80, 152.34, 150.69, 150.34, 149.69, 150.77, 150.89, 150.77, 151.90, 151.26, 151.10, 152.35, 151.42, 152.59, 150.39},
    {151.65, 150.66, 151.13, 152.55, 151.71, 152.81, 152.37, 152.07, 152.69, 151.24, 150.94, 151.58, 152.90, 152.63, 152.41, 153.75,
     154.11, 153.71, 153.81, 153.47, 153.79, 152.93, 152.43, 152.73, 152.74, 152.26, 152.04, 153.98, 154.11, 154.19, 154.22, 153.51,
     154.29, 152.72, 151.76, 152.83, 151.48, 151.27, 151.73, 152.33, 152.12, 152.45, 152.65, 151.53, 152.92, 151.60, 150.98, 151.80},
    {151.97, 151.02, 151.58, 152.82, 151.78, 152.41, 152.56, 152.27, 152.23, 151.30, 151.45, 151.10, 153.18, 152.47, 152.67, 154.18,
     154.69, 154.25, 154.40, 154.06, 153.87, 152.99, 152.75, 153.50, 152.93, 152.77, 153.37, 153.94, 153.65, 153.84, 154.38, 154.10,
     153.95, 153.08, 152.88, 153.28, 151.74, 150.86, 151.36, 152.82, 152.42, 152.21, 152.09, 152.16, 152.13, 151.62, 151.53, 151.93},
    {150.08, 149.87, 148.11, 151.79, 150.09, 150.67, 151.43, 151.59, 152.36, 149.64, 148.86, 148.61, 153.05, 153.59, 152.77, 153.46,
     154.35, 152.23, 152.94, 151.47, 153.96, 152.57, 149.95, 152.13, 152.54, 148.86, 149.46, 151.27, 153.38, 155.49, 153.90, 151.75,
     153.18, 153.53, 151.03, 151.33, 148.14, 150.17, 150.59, 152.54, 152.32, 150.69, 151.89, 151.07, 148.37, 147.73, 148.38, 149.78},
    {120.40, 114.30, 184.66, 139.44, 126.02, 193.06, 173.49, 127.78, 146.89, 148.69, 204.04, 160.91, 163.48, 179.84, 163.38, 147.40,
     151.69, 151.59, 132.93, 136.11, 146.81, 144.84, 151.51, 148.19, 159.22, 185.20, 133.04, 187.52, 179.28, 135.37, 109.84, 164.27,
     167.71, 176.24, 145.43, 158.22, 151.88, 163.45, 194.94, 162.83, 150.35, 176.54, 163.11, 125.95, 132.16, 162.03, 173.77, 130.94},
};
#endif
// 端数のレーンを含め、QPU の読み出し範囲と、余白や重ね描きへの書き出しを確認する。
static void testGpu() {
    using namespace crt_gpu;
    constexpr int w = 257, h = 193, dw = 531, dh = 397, fbW = dw + 11;
    Screen screen(fbW, dh + 2, w, h);
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1);
    ArcadeCrtMap m;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    CHECK(arcadeCrtBuild(m, w, h, dw, dh));
    std::vector<Column> xs(stride(dw));
    std::vector<Row> ys(dh);
    columns(xs.data(), m);
    rows(ys.data(), m, 0, 0, w * 4);
    for (const Column& x : xs) {
        CHECK(x.offset <= 4 * (w - 2) && x.offset % 4 == 0 && x.right <= 256);
        CHECK(x.glow < 8u * m.gw);
    }
    for (const Row& y : ys) {
        CHECK(y.top <= 4 * (h - 1) * w && y.bottom <= 4 * (h - 1) * w);
        CHECK(y.glow <= 8u * m.gw * (2 * m.gh - 1));
    }
    FrameScale s;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh, s.dstX = 3, s.dstY = 1;
    std::vector<uint32_t> src(w * h), line(dw + 16), gpu(stride(dw) * dh, 0xdeadbeef), ref(dw * dh);
    const uint32_t mark[] = {0xff00ff00, 0xff112233};
    FrameOverlay ov{mark, 18, 12, 2, 1};
    for (int pass = 0; pass < 4; ++pass) {
        if (pass == 1) src[w * h / 2] = 0xff0000;
        if (pass == 3) screen.cache.force(12, 13);
        arcadeCrtPrepare(src.data(), w, s, m, screen.shown, &screen.cache, false);
        gpuReference(m, src.data(), ref.data());
        for (int y = 0; y < dh; ++y)
            memcpy(&gpu[y * stride(dw)], &ref[y * dw], dw * 4);
        stores = 0;
        presentArcadeCrt<CountStore>(src.data(), w, (uint8_t*)screen.fb.data(), fbW * 4, s, m, screen.shown, line.data(),
                                     pass == 3 ? nullptr : &ov, &screen.cache, nullptr, nullptr, nullptr, nullptr, nullptr, gpu.data());
        if (pass == 2) CHECK(stores == 0);
        for (int y = 0; y < dh + 2; ++y) {
            for (int x = 0; x < fbW; ++x) {
                uint32_t pixel = 0x12345678;
                if (x >= 3 && x < dw + 3 && y >= 1 && y <= dh) {
                    pixel = ref[(y - 1) * dw + x - 3];
                    CHECK((pixel & 0xff00ffff) == 0xff000000);
                    if (!pass) CHECK(pixel == 0xff000000);
                }
                if (pass != 3 && y == 12 && x >= 18 && x < 20) pixel = mark[x - 18];
                if (screen.fb[y * fbW + x] != pixel) {
                    CHECK(false);
                    return;
                }
            }
        }
    }
    CHECK(ref[dw * dh / 2] & 0xff0000);
}

// arcade_crt_glow= の normal は、黒地に出る広い光が strong の半分ほど。CPU 版と GPU 版の平均がほぼ同じ
static void testGlow() {
    using namespace crt_gpu;
    const int w = 256, h = 256, dw = 1024, dh = 768;
    std::vector<uint32_t> src((size_t)w * h), line((size_t)dw + 8), fb((size_t)dw * dh), gpu((size_t)dw * dh);
    for (int y = 100; y < 130; y++)
        for (int x = 80; x < 180; x++) src[(size_t)y * w + x] = 0xffffff;
    std::vector<uint64_t> mem(arcadeCrtBytes(dw, dh, w) / 8 + 1), sm(arcadeCrtShownBytes(h) / 8 + 1);
    ArcadeCrtMap m;
    ArcadeCrtShown shown;
    arcadeCrtInit(m, mem.data(), dw, dh, w);
    arcadeCrtShownInit(shown, sm.data(), h);
    FrameScale s;
    s.kx = s.ky = 0;
    s.srcW = w, s.srcH = h, s.dstW = dw, s.dstH = dh;
    double cpu[ARCADE_GLOW_COUNT], qpu[ARCADE_GLOW_COUNT];
    for (int g = 0; g < ARCADE_GLOW_COUNT; g++) {
        CHECK(arcadeCrtBuild(m, w, h, dw, dh, arcadeCrtParams(g)));
        presentArcadeCrt<CountStore>(src.data(), w, (uint8_t*)fb.data(), (size_t)dw * 4, s, m, shown, line.data());
        for (int fine = 2; fine <= 4; fine *= 2) {
            gpuReference(m, src.data(), gpu.data(), {}, fine);
            cpu[g] = qpu[g] = 0;
            int n = 0;
            for (int y = 0; y < 280; y++) // 白い四角から 5 ドット以上離れた、上の黒地
                for (int x = 0; x < dw; x++, n++) {
                    cpu[g] += fb[(size_t)y * dw + x] >> 8 & 0xff;
                    qpu[g] += gpu[(size_t)y * dw + x] >> 8 & 0xff;
                }
            cpu[g] /= n;
            qpu[g] /= n;
            CHECK(g != ARCADE_GLOW_NORMAL || (cpu[g] - qpu[g] < 1.5 && qpu[g] - cpu[g] < 1.5));
        }
    }
    CHECK(qpu[0] > qpu[1] * 0.4 && qpu[0] < qpu[1] * 0.6 && cpu[0] > cpu[1] * 0.4 && cpu[0] < cpu[1] * 0.65);
}

static void testTrim() {
    const struct {
        int kx, srcW, dstX, dstW, x, w;
    } cases[] = {{0, 768, 853, 2133, 856, 2128}, {0, 768, 240, 1440, 240, 1440}, {0, 768, 140, 1400, 144, 1392}, {0, 512, 0, 1000, 0, 1000}, {0, 768, 480, 2880, 480, 2880},
                 {3, 555, 0, 1665, 0, 1665}, {0, 1601, 0, 1610, 0, 1610}};
    for (const auto& c : cases) {
        FrameScale s;
        s.kx = c.kx, s.srcW = c.srcW, s.dstX = c.dstX, s.dstW = c.dstW;
        crt_gpu::trimBox(s);
        CHECK(s.dstX == c.x && s.dstW == c.w);
    }
}

int main(int argc, char** argv) {
    const char* const only = argc > 1 ? argv[1] : nullptr; // fixed か floating
    printf("%s version\n", floating() ? "floating point" : "fixed point");
    if (only != nullptr) {
        CHECK(!strcmp(only, floating() ? "floating" : "fixed"));
        CHECK(arcadeCrtOnHost() == floating());
        const uint64_t h = testSize(12, 16, 50, 64);
        printf("hash %016llx\n", (unsigned long long)h);
        if (!floating()) CHECK(h == 0x8b1543aaefbb6857ull);
        printf("%d failure(s)\n", failures);
        return failures != 0;
    }
    testGpu();
    testTrim();
    testGlow();
    // ハッシュは、x86 と aarch64、Clang と GCC で同じ (固定小数の版)
    const struct {
        int w, h, dw, dh;
        uint64_t hash;
    } cases[] = {
        {256, 256, 1440, 1080, 0x194d4bc2d66f33ebull}, {512, 512, 1440, 1080, 0x8c87c442db495c63ull},
        {768, 512, 1440, 1080, 0xe9e6c7ce9a0df66cull}, {768, 512, 1160, 870, 0x3e7ccd8757b77685ull},
        {512, 240, 1023, 767, 0x1cd7c6b2bcdeba1dull},  {256, 256, 256, 256, 0x4fc71f0c7f3a6c3full},
        {1024, 848, 1440, 1080, 0x1b688eec8e69d3abull}, {1024, 1024, 1440, 1080, 0x47889b1bf3ec2da4ull},
        {250, 200, 1001, 750, 0x9c299218082182a6ull}, {12, 16, 50, 64, 0xa0bccf92ab098666ull}, // 16 と 8 の倍数でない幅
    };
    for (const auto& c : cases) {
        const uint64_t h = testSize(c.w, c.h, c.dw, c.dh);
        bool same = h == c.hash;
#if defined(PIX68K_ARCADE_CRT_FP16) || defined(PIX68K_ARCADE_CRT_X86)
        if (floating()) {
            const double* const want = kCells[&c - cases];
            double worst = 0;
            for (int i = 0; i < 48; i++) {
                const double d = cells[i] - want[i];
                if (d > worst) worst = d;
                if (-d > worst) worst = -d;
            }
            printf("  mean diff %.3f\n", worst);
            CHECK(worst < 0.25);
            same = true;
        }
#endif
        if (!floating() && getenv("PRINT_CELLS")) {
            printf("CELLS {");
            for (int i = 0; i < 48; i++) printf("%.2f,%s", cells[i], (i == 47) ? "},\n" : " ");
        }
        if (!same) {
            printf("hash %016llx\n", (unsigned long long)h);
            failures++;
        }
    }
    testLevels();
    testHelp();
    testBezel();
    // 縮める大きさ、小さすぎる大きさには作れない
    ArcadeCrtMap m;
    std::vector<uint64_t> mem(arcadeCrtBytes(800, 600, 1024) / 8 + 1);
    arcadeCrtInit(m, mem.data(), 800, 600, 1024);
    CHECK(!arcadeCrtBuild(m, 1024, 512, 800, 600));
    CHECK(m.tried(1024, 512, 800, 600) && !m.valid);
    CHECK(!arcadeCrtBuild(m, 256, 256, 1440, 1080));
    CHECK(!arcadeCrtBuild(m, 0, 0, 0, 0));
    CHECK(!arcadeCrtBuild(m, 256, 0, 800, 600));
    CHECK(!arcadeCrtBuild(m, 0, 256, 800, 600));
    CHECK(!arcadeCrtBuild(m, 256, 256, 0, 0));
    // メモリを渡していない (取れなかった) ときも作れない。写そうとしても何も書かない
    {
        ArcadeCrtMap none;
        CHECK(!arcadeCrtBuild(none, 256, 256, 800, 600));
        Screen t(800, 600, 256, 256);
        FrameScale s;
        s.kx = s.ky = 0;
        s.srcW = s.srcH = 256, s.dstW = 800, s.dstH = 600;
        std::vector<uint32_t> src(256 * 256), line(808);
        presentArcadeCrt(src.data(), 256, (uint8_t*)t.fb.data(), 800 * 4, s, none, t.shown, line.data(), nullptr, &t.cache);
        CHECK(t.fb == std::vector<uint32_t>(t.fb.size(), 0x12345678u));
    }
    printf(failures ? "FAILED (%d)\n" : "ok\n", failures);
    return failures != 0;
}
