#pragma once
#include "platform/crt_gpu.h"
#include "v3d_compute.h"

class GpuCrt {
    using Column = platform::crt_gpu::Column;
    using Row = platform::crt_gpu::Row;
    static constexpr int kFine = RASPPI == 5 ? 4 : 2; // にじみの表の細かさ。粗いと、大きい画面で格子が見える
    static constexpr unsigned kSets = 2; // フレームバッファが 2 枚なら、元の画面の控えも 2 つある
    V3dCompute gpu;
    Column* xs = nullptr;
    Row* tables = nullptr;                 // 行の表 (kSets 組)
    Row* ys = nullptr;                     // いま使う組
    const u32* tableFor[kSets] = {};       // それぞれの組が指す元の画面
    unsigned set = 0;
    u32* glow = nullptr;
    u32* work = nullptr;                   // packGlow() の作業場所
    u32* pixels = nullptr;                 // 控えを QPU から読めないときの、元の画面の写し
    u32 serial = 0;
    bool enabled = false, ready = false;
    const u32* full = nullptr;             // output() に全体を描いてあれば、その元の画面
    int restore = 0;                       // 失敗したあと、枠の外も描き直すフレームの数
    V3dCompute::Stop state = V3dCompute::STOPPED; // 失敗したときに、GPU を止められたか

    // 失敗は 1 回だけ。GPU を止め、再起動するまで使わない
    bool fail() {
        state = gpu.stop();
        restore = kSets;
        return enabled = false;
    }

    // 2 組 x 9 行で、VC4 の内外両方のループと CSD の XY 座標を検査する。
    bool probe(unsigned phase) {
        for (unsigned i = 0; i < 32; ++i) xs[i] = {4 * i, 64, 0x808080, 4 * i};
        for (unsigned y = 0; y < 10; ++y) {
            u32* p = pixels + 33 * y;
            for (unsigned x = 0; x < 33; ++x) p[x] = ((4 * x + phase) << 16) | (4 * y << 8) | 16;
            for (unsigned x = 0; x < 32; ++x) glow[32 * y + x] = 0x010203 + (x & 7);
            ys[y] = {gpu.address(p), gpu.address(p + 33), 0x6020, gpu.address(glow + 32 * y)};
        }
        gpu.flush(xs, (uintptr)(pixels + 33 * 10) - (uintptr)xs);
        for (unsigned i = 0; i < 288; ++i) gpu.output()[i] = 0xdeadbeef;
        gpu.flush(gpu.output(), 288 * 4);
        if (!gpu.run(xs, ys, 32, 9)) return false;
        for (unsigned i = 0; i < 288; ++i) {
            // 右 1/4、下 3/4。にじみは R +0, G +1, B +2〜9。
            const unsigned r = 4 * (i % 32) + phase + 1, g = 4 * (i / 32) + 4;
            if (gpu.output()[i] != (0xff000000u | r << 16 | g << 8 | (18 + (i & 7)))) return false;
        }
        return true;
    }

public:
    static constexpr int maxPixels = RASPPI == 5 ? 2880 * 2160 : 1920 * 1200; // Pi 5 は、4K (hdmi_mode=3840x2160) の 4:3 の枠まで
    // 重ねる絵がかかる行の帯。QPU はここだけを output() に描き、CPU が絵を重ねて写す。ほかの行は直接書く
    struct Overlap {
        static constexpr int kMax = platform::frame_scale_detail::MAX_OVERLAYS;
        struct Band { int y0, y1; } band[kMax]; // 写す範囲の上端から数える。上から順で、重ならない
        const platform::FrameOverlay* over[kMax] = {};
        int overlays = 0, bands = 0;
        // o が写す範囲にかかっていれば足す
        void add(const platform::FrameOverlay& o, const platform::FrameScale& s) {
            const int right = o.x + o.w + o.mirror, bottom = o.y + o.h;
            Band n = {o.y > s.dstY ? o.y - s.dstY : 0, bottom < s.dstY + s.dstH ? bottom - s.dstY : s.dstH};
            if (right <= s.dstX || o.x >= s.dstX + s.dstW || n.y0 >= n.y1) return;
            over[overlays++] = &o;
            int k = 0;
            for (int i = 0; i < bands; ++i) { // 重なる帯は 1 つにする
                if (band[i].y0 <= n.y1 && n.y0 <= band[i].y1) {
                    if (band[i].y0 < n.y0) n.y0 = band[i].y0;
                    if (band[i].y1 > n.y1) n.y1 = band[i].y1;
                } else
                    band[k++] = band[i];
            }
            int at = k;
            for (; at > 0 && band[at - 1].y0 > n.y0; --at) band[at] = band[at - 1];
            band[at] = n;
            bands = k + 1;
        }
    };

    const char* lastStage() const { return gpu.lastStage(); }
    bool active() const { return enabled; }
    bool start() {
        static const u64 shader[] = {
#if RASPPI == 3
#include "crt_vc4.inc"
#elif RASPPI == 4
#include "crt_vc6.inc"
#else
#include "crt_vc7.inc"
#endif
        };
        static_assert(sizeof shader > 0 && sizeof shader <= 4096 - 8 * 64, "QPU code size");
        constexpr unsigned grid = platform::kArcadeCrtMaxGrid;
        constexpr unsigned size = 4096 * (sizeof(Column) + kSets * sizeof(Row)) + (kFine * kFine * grid * grid + 1025 * 1024) * 4;
        xs = (Column*)gpu.init(size, (maxPixels + 15 * 4096) * 4, shader, sizeof shader);
        if (!xs) return false;
        work = new u32[platform::crt_gpu::packGlowWork(kFine)];
        if (!work) return false;
        ys = tables = (Row*)(xs + 4096);
        glow = (u32*)(tables + kSets * 4096);
        pixels = glow + kFine * kFine * grid * grid;
        return enabled = probe(0) && probe(100);
    }

    bool fits(const platform::FrameScale& s, const platform::ArcadeCrtMap& m) const {
        return enabled && m.prepared && s.srcW <= 1024 && s.srcH <= 1024 && s.dstW <= 4096 && s.dstH <= 4096 && s.dstW * s.dstH <= maxPixels;
    }
    bool uploaded() const { return ready; }
    void newFrame() { ready = false; }
    // output() に、最後に upload() した画面の全体が残っているか
    bool kept() const { return full != nullptr && full == tableFor[set]; }
    // 失敗したあと、フレームを写す前に呼ぶ。true なら、枠の外も含めて画面の全体を描き直す (フレームバッファが 2 枚なら 2 枚とも)。
    // GPU を止めることも画面から離すこともできなかったときは、いつまた書くか分からないので、再起動するまで毎回描き直す
    bool repaint() {
        if (restore > 0) --restore;
        else if (state != V3dCompute::LOOSE) return false;
        return true;
    }
    V3dCompute::Stop stopped() const { return state; }

    // 入力 (表、にじみ、元の画面) を QPU から読めるようにする。フレームバッファに書く前の待ちより前に済ませる。
    // cache は arcadeCrtPrepare() が元の画面を写したもの。QPU から読めるなら、もう一度写さずにそれを読ませる。失敗したら active() が false
    void upload(const u32* src, int pitch, const platform::FrameScale& s, const platform::ArcadeCrtMap& m, platform::FrameRowCache* cache) {
        using namespace platform::crt_gpu;
        cache = platform::arcade_crt_detail::usableCache(cache, s); // arcadeCrtPrepare() と同じ条件
        const u32* const kept = cache != nullptr ? (const u32*)cache->pixels + (size_t)s.srcY * cache->pitch + s.srcX : nullptr;
        const bool shared = kept != nullptr && gpu.mapPages((uintptr)cache->pixels, (unsigned)cache->pitch * cache->rows * 4, false);
        full = nullptr;
        if (gpu.broken()) {
            fail();
            return;
        }
        const u32* const from = shared ? kept : pixels;
        const int step = shared ? cache->pitch : s.srcW + 1;
        if (serial != m.serial) {
            columns(xs, m, {}, kFine);
            gpu.flush(xs, stride(s.dstW) * sizeof(Column));
            serial = m.serial;
            for (const u32*& t : tableFor) t = nullptr;
        }
        if (tableFor[set] != from) {
            set = (set + 1) % kSets;
            ys = tables + 4096 * set;
            if (tableFor[set] != from) {
                rows(ys, m, gpu.address(from), gpu.address(glow), step * 4, {}, kFine);
                gpu.flush(ys, s.dstH * sizeof(Row));
                tableFor[set] = from;
            }
        }
        packGlow(glow, m, work, kFine);
        gpu.flush(glow, m.gw * m.gh * kFine * kFine * 4);
        if (shared) { // 変わった行をメモリに書き出すだけでよい
            for (int y = 0; y < s.srcH; ++y)
                if (m.preparedAll || m.srcDirty[y + 1] != m.srcDirty[y]) gpu.clean(kept + (size_t)y * step, s.srcW * 4);
        } else {
            for (int y = 0; y < s.srcH; ++y)
                platform::frame_scale_detail::copyPixels(pixels + step * y, src + (s.srcY + y) * pitch + s.srcX, s.srcW);
            gpu.flush(pixels, step * s.srcH * 4);
        }
        ready = true;
    }

    // フレームバッファに直接書けるか。失敗したら active() が false
    bool canDirect(const platform::FrameScale& s, u8* fb, unsigned pitch, unsigned height) {
        if (RASPPI < 4 || s.dstW % 16) return false;
        const bool ok = gpu.mapPages((uintptr)fb, pitch * height, true);
        if (gpu.broken()) fail();
        return ok;
    }
    // すべてを output() に描く。vsync の窓を待つ前に呼ぶ
    bool drawAll(const platform::FrameScale& s) {
        if (!gpu.run(xs, ys, platform::crt_gpu::stride(s.dstW), s.dstH)) return fail();
        full = tableFor[set];
        return true;
    }
    // frame (写す範囲の左上) に直接書く。o の帯は output() に描き、copy(先頭の行, y0, y1) が絵を重ねて写す。失敗したら false で、もう使わない
    template <class Copy> bool draw(const platform::FrameScale& s, u8* frame, unsigned pitch, const Overlap& o, Copy copy) {
        const unsigned w = platform::crt_gpu::stride(s.dstW);
        // フレームバッファには 1/4 ずつに分けて書く。1 回で書くと、GPU のキャッシュに残った行がメモリに出る前に走査に読まれ、
        // 上のほうに前の絵の切れ端が見える (run() の終わりに書き出す)
        const auto part = [&](int y0, int y1, bool direct) {
            const int step = direct ? (s.dstH + 3) / 4 : s.dstH;
            for (; y0 < y1; y0 += step)
                if (!gpu.run(xs, ys + y0, w, (y1 - y0 < step ? y1 - y0 : step), direct ? (uintptr)frame + (uintptr)pitch * y0 : 0, pitch)) return false;
            return true;
        };
        full = nullptr;
        int y = 0; // 上から順に書く
        for (int i = 0; i < o.bands; ++i) {
            const auto& b = o.band[i];
            if (!part(y, b.y0, true) || !part(b.y0, b.y1, false)) return fail();
            copy(gpu.output(), b.y0, b.y1);
            y = b.y1;
        }
        return part(y, s.dstH, true) || fail();
    }
    const u32* output() const { return gpu.output(); }
};
