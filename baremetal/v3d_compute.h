// Circle 上で 16 画素単位の QPU ジョブを同期実行する。初期化は明示指定時だけ。
// GPU から触るメモリはカーネルの寿命中保持する。タイムアウト後も再利用しない。
//
// EwokOS の v3d_g2d.c (リポジトリは Apache-2.0)、Linux の drivers/gpu/drm/v3d (GPL-2.0-or-later)、Mesa (MIT) を参考にした。
// 版と URL、著作権表示は NOTICE に書いた。このファイルは GPLv3 の版だけで使う。
#pragma once
#include <circle/bcmpropertytags.h>
#include <circle/new.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/memio.h>

class V3dCompute {
    static constexpr uintptr hub = RASPPI == 3 ? 0x3fc00000UL : RASPPI == 4 ? 0xfec00000UL : 0x1002000000UL;
    static constexpr uintptr core = hub + (RASPPI == 3 ? 0 : RASPPI == 4 ? 0x4000 : 0x8000);
    static constexpr unsigned page = 4096;
    static constexpr unsigned workers = 8;
    u8* memory = nullptr;
    unsigned bytes = 0;
    bool countMinusOne = true;

    // 33 ms まで待つ。1 回の計算にかかる時間の最大は、実測で 1 画素あたり Pi 4 が 5.2 ns、Pi 5 が 2.1 ns。1 回で描く画素数の上限
    // (gpu_crt.h の maxPixels) を掛けると 12 ms と 13 ms なので、その 2.5 倍ほど (Pi 3 は測っていない)。過ぎたら故障とみなし、再起動まで GPU を使わない
    // (この遅れは 1 回だけ。間に合わせるために描画を飛ばすものではない)
    // stop() の中では、まとめて 1 つの期限 (limit) を使う
    static inline u64 limit = 0;
    static u64 after(unsigned ms) { return CTimer::GetClockTicks64() + ms * (CLOCKHZ / 1000); }
    template<class Done> static bool wait(Done done) {
        const u64 end = limit ? limit : after(33);
        while (!done())
            if (CTimer::GetClockTicks64() >= end) return false;
        return true;
    }
    static bool clear(uintptr reg, u32 bits) {
        return wait([=] { return !(read32(reg) & bits); });
    }
    static void put(uintptr reg, u32 value) {
        write32(reg, value);
        DataSyncBarrier();
    }
    static bool power() {
#if RASPPI < 5
        CBcmPropertyTags tags;
        TPropertyTagDomainState state = {};
        state.nDomainId = 11; // GRAFX / V3D
        state.nOn = DOMAIN_STATE_ON;
        if (!tags.GetTag(PROPTAG_SET_DOMAIN_STATE, &state, sizeof state, 8) || !state.nOn) return false;
        TPropertyTagClockRate rate = {};
        rate.nClockId = 5;
        if (!tags.GetTag(PROPTAG_GET_MAX_CLOCK_RATE, &rate, sizeof rate, 4) || !rate.nRate) return false;
        TPropertyTagSetClockRate clock = {};
        clock.nClockId = 5;
        clock.nRate = rate.nRate;
        if (!tags.GetTag(PROPTAG_SET_CLOCK_RATE, &clock, sizeof clock, 12)) return false;
#if RASPPI == 4
        // BCM2711 の RPiVid ASB の master, slave の順に STOP を解除。
        for (int off = 12; off >= 8; off -= 4) {
            const uintptr reg = hub + 0x11000 + off;
            put(reg, 0x5a000000 | (read32(reg) & 0xfffffe));
            if (!clear(reg, 2)) return false;
        }
#endif
#else
        // BCM2712 SMS の電源とリセット。PM の操作は、起動時と、失敗して止めるとき (stop()) だけ。
        constexpr uintptr sms = hub + 0x30800, pm = 0x107d20010cUL;
        put(sms + 0x400, 1u << 29);
        if (!clear(sms + 0x400, 15)) return false;
        put(sms, 4);
        if (!wait([] { return (read32(sms) & 14) != 10; })) return false;
        put(hub, 15);
        put(pm, 0x5a000000 | (read32(pm) & 0xffffbf));
        CTimer::SimpleusDelay(20);
        put(pm, 0x5a000040 | (read32(pm) & 0xffffff));
        CTimer::SimpleusDelay(200);
#endif
        return true;
    }

#if RASPPI >= 4
    u32* table = nullptr;
    struct Mapped { uintptr at; unsigned size; bool writable; } mapped[2 * 2] = {}; // mapPages() で足した場所 (フレームバッファと元の画面の控えが 2 つずつまで)
    static constexpr u32 csdDone = 1u << (RASPPI == 4 ? 7 : 6); // CSD_DONE は世代でビットが違う
    static constexpr u32 violation = (1u << 27) | (1u << 20) | (1u << 12);

    bool map(u32* t) {
        table = t;
        // 4 GiB 分の PTE。専用領域だけを等価写像し、出力より前は読み取り専用。
        const unsigned first = address(memory) / page;
        for (unsigned i = 0; i < 1u << 20; ++i) table[i] = 0;
        for (unsigned i = 0; i < bytes / page; ++i)
            table[first + i] = (first + i) | (1u << 28) | (i * page >= outputOffset ? 1u << 29 : 0);
        flush(table, 4 << 20);
        return enableMmu();
    }
    bool enableMmu() {
        put(hub + 0x1204, (uintptr)table >> 12);
        put(hub + 0x1230, (1u << 31) | (((uintptr)table + (4 << 20)) >> 12));
        constexpr u32 ctl = (1u << 26) | (1u << 19) | (1u << 16) | (1u << 11) | 1;
        put(hub + 0x1200, ctl);
        return forgetPages() && (read32(hub + 0x1200) & 1);
    }
    // PTE を変えたあとに呼ぶ。TLB だけでなく、PTE を読んだときのキャッシュも消す。残っていると、前に使ったページの
    // 近くに足したページが無効のまま見えることがある (Pi 5 で、フレームバッファの一部が書かれなかった)
    static bool forgetPages() {
        put(hub + 0x1000, 3);
        if (!clear(hub + 0x1000, 4)) return false;
        put(hub + 0x1200, (read32(hub + 0x1200) & ~violation) | 4);
        return clear(hub + 0x1200, 128);
    }
    static bool textureCache(u32 action) {
        put(core + 0x30, action);
        return clear(core + 0x30, action & 0x101);
    }
    // 書ける場所 (フレームバッファ) を GPU のページ表から外す。GPU が前のページ表を忘れ、キャッシュに残った行も出し終えたのを
    // 確かめたら true。このあと GPU がフレームバッファに書こうとしても、MMU が止める
    bool fence() {
        for (Mapped& m : mapped) {
            if (!m.at || !m.writable) continue;
            const unsigned first = m.at / page, last = (m.at + m.size - 1) / page;
            for (unsigned i = first; i <= last; ++i) table[i] = 0;
            flush(table + first, (last - first + 1) * 4);
        }
        const bool on = (read32(hub + 0x1200) & 1) ? forgetPages() : enableMmu(); // リセットのあとは MMU が切れている
        return on && textureCache(256) && textureCache(5);
    }
#endif
    unsigned outputOffset = 0;
    bool dead = false;
    const char* stage = "allocation";

public:
    const char* lastStage() const { return stage; }
    static u32 address(const void* p) {
        return (u32)(uintptr)p | (RASPPI == 3 ? 0xc0000000u : 0);
    }
    static void flush(const void* p, unsigned size) {
        CleanAndInvalidateDataCacheRange((uintptr)p, size);
    }
    // CPU がこのあとも読む場所を書き出す
    static void clean(const void* p, unsigned size) { CleanDataCacheRange((uintptr)p, size); }
    u8* init(unsigned inputs, unsigned outputs, const u64* code, unsigned codeBytes) {
        if (codeBytes > page - workers * 64) return nullptr;
        outputOffset = page + ((inputs + page - 1) & ~(page - 1));
        bytes = outputOffset + ((outputs + page - 1) & ~(page - 1));
        const unsigned extra = RASPPI >= 4 ? (4 << 20) + page : 0;
        u8* raw = new (HEAP_DMA30) u8[bytes + extra + page];
        if (!raw) return nullptr;
        memory = (u8*)(((uintptr)raw + page - 1) & ~(uintptr)(page - 1));
        if ((uintptr)memory + bytes + extra > (1UL << 30)) return nullptr;
        stage = "power";
        if (!power()) return nullptr;
        stage = "ident";
#if RASPPI == 3
        if ((read32(core) & 0x0ffffff0) != 0x02443350) return nullptr;
        put(core + 0x504, 16); // VPMBASE
#else
        if (read32(hub + 8) != 0x42554856 || (read32(hub + 12) & 255) != (RASPPI == 4 ? 0x24 : 0x17))
            return nullptr;
        if (RASPPI == 5) countMinusOne = ((read32(hub + 0x14) >> 8) & 255) < 6;
        stage = "MMU";
        if (!map((u32*)(memory + bytes))) return nullptr;
        put(core + 0x34, 0);
        put(core + 0x38, ~0u);
#endif
        for (unsigned i = 0; i < codeBytes / 8; ++i) ((u64*)memory)[i] = code[i];
        flush(memory, bytes);
        return memory + page;
    }
    // ページ表の変更が GPU に伝わらなかった。もう使えない
    bool broken() const { return dead; }
    // 失敗したあとに呼ぶ (1 回だけ。もう使わない)。動いているかもしれないジョブが、あとからフレームバッファに書かないようにする。
    // 守りは 3 段。1 か 2 のどちらかを確かめられれば、フレームバッファにはもう書かれない
    //   1. フレームバッファを GPU のページ表から外す (fence())
    //   2. GPU を止める。Pi 4 はメモリへの道を閉じ、Pi 5 はリセットする。どちらも power() と同じレジスタとビットだけを使う
    //   3. どちらも確かめられなければ LOOSE を返す。呼んだ側が毎フレーム画面の全体を描き直し、再起動を促す。この場合だけは、
    //      CPU が描いたあとに GPU が書いて、次に描き直すまで絵が崩れることが残る。フレームバッファの番地はファームウェアが
    //      決めるので、GPU が書ける場所から確実に離して取り直す方法はない
    // 待つのは合わせて 33 ms まで (1 に 16 ms、2 に 17 ms)。その前の完了待ちの 33 ms と合わせて、66 ms ほど
    enum Stop { STOPPED, FENCED, LOOSE };
    Stop stop() {
        dead = true;
#if RASPPI >= 4
        limit = after(16);
        bool fenced = fence();
        limit = after(17);
#if RASPPI == 4
        // power() で開けた、メモリへの道 (ASB の master) を閉じる。実機でわざと打ち切ると、このあとは 1 行も書かれなかった
        const uintptr reg = hub + 0x11000 + 12;
        put(reg, 0x5a000000 | (read32(reg) & 0xffffff) | 1);
        const bool stopped = wait([=] { return (read32(reg) & 2) != 0; });
#else
        bool stopped = false;
        if (power()) {
            stopped = !(read32(core + 0x900) & 15); // ジョブが残っていないことを確かめる
            if (!stopped) fenced = fence();         // リセットで MMU が切れたので、もう一度
        }
#endif
        limit = 0;
        return stopped ? STOPPED : fenced ? FENCED : LOOSE;
#else
        return STOPPED; // Pi 3 は、いつも専用領域に描く
#endif
    }
    // 専用領域の外を QPU から読めるようにする (writable なら書けるようにも)。場所ごとに 1 回だけ変え、あとは何もしない。
    // false なら使えない。そのうち broken() のときは、GPU をやめる
    bool mapPages(uintptr p, unsigned size, bool writable) {
#if RASPPI >= 4
        if (dead) return false;
        for (Mapped& m : mapped) {
            if (m.at && m.at != p) continue;
            if (m.at && m.size >= size && (m.writable || !writable)) return true;
            if (!p || !size || (u64)p + size > (1ull << 32)) return false;
            const unsigned first = p / page, last = (p + size - 1) / page;
            for (unsigned i = first; i <= last; ++i) table[i] |= i | (1u << 28) | (writable ? 1u << 29 : 0);
            flush(table + first, (last - first + 1) * 4);
            if (m.at && m.size > size) size = m.size;
            m = {p, size, m.writable || writable};
            if (forgetPages()) return true;
            stage = "MMU";
            dead = true;
            return false;
        }
#endif
        return false;
    }
    u32* output() const { return (u32*)(memory + outputOffset); }

    // X/Y テーブルの 1 要素は 16 bytes。出力は 16 画素単位に切り上げ。
    // frame があれば、output() でなくそこに書く (mapPages() で書けるようにした場所。frameStep は 1 行のバイト数)
    bool run(const void* x, const void* y, unsigned pitch, unsigned height, uintptr frame = 0, unsigned frameStep = 0) {
        const unsigned groups = pitch / 16, step = frame ? frameStep : pitch * 4;
        stage = "dispatch";
        if (dead || !groups || pitch % 16 || !height || (!frame && height > (bytes - outputOffset) / step)) return false;
        u32* u = (u32*)(memory + page - workers * 64);
        const u32 dst = frame ? (u32)frame : address(output());
#if RASPPI == 3
        const unsigned n = height < workers ? height : workers;
        for (unsigned i = 0; i < n; ++i) {
            u32* t = u + i * 16;
            t[0] = address(x);
            t[1] = address(y) + 16 * i;
            t[2] = dst + step * i;
            t[3] = groups;
            t[4] = (height + n - i - 1) / n;
            t[5] = 16 * n;
            t[6] = step * n;
            t[7] = 0x1a00 | i;            // VPM horizontal 32-bit
            t[8] = 0x80904000 | (i << 7); // VDW 1 x 16
        }
        flush(u, n * 64);
        put(core + 0x20, 5);
        if (!clear(core + 0x20, 4)) return false;
        put(core + 0x24, 0x0f0f0f0f);
        put(core + 0x43c, 0x10180);
        if (!clear(core + 0x43c, 0xffff80)) return false;
        put(core + 0x438, 1024);
        for (unsigned i = 0; i < n; ++i) {
            put(core + 0x434, address(u + 16 * i));
            put(core + 0x430, address(memory));
        }
        if (!wait([=] { return ((read32(core + 0x43c) >> 16) & 255) == n; })) return false;
        put(core + 0x20, 5);
        if (!clear(core + 0x20, 4)) return false;
#else
        // 順番は tools/crt_schedule.py の program() と合わせる
        const u32 list[] = {address(y), step, address(x), 0xfffffffc, dst, 0xff00ff, 0xff00, 256, 255, 0xffff, 0xff000000, 0xffffffff};
        for (unsigned i = 0; i < sizeof list / sizeof list[0]; ++i) u[i] = list[i];
        flush(u, 64);
        if (!textureCache(1)) return false;
        put(core + 0x24, 0x0f0f0f0f);
        constexpr uintptr cfg = core + (RASPPI == 4 ? 0x904 : 0x930);
        // 前回の完了通知を消してから起動。
        if (read32(core + 0x900) & 15) return false;
        put(core + 0x58, csdDone);
        if (!clear(core + 0x50, csdDone)) return false;
        if (RASPPI == 5) put(cfg + 28, 0);
        put(cfg + 24, address(u));
        put(cfg + 20, address(memory) | 1); // 4 スレッドで動かす
        put(cfg + 16, groups * height - (countMinusOne ? 1 : 0));
        // 1 batch, 1 workgroup, 16 invocations。同時に動かしてよい束の番号の最大を 63 にする (0 だと 1 束ずつしか動かない)。
        // Pi 5 は 31 のほうが、大きい絵で速い (2880x2160 で 12.1 ms が 10.5 ms)
        put(cfg + 12, 0x110 | (RASPPI == 5 ? 31 : 63) << 20);
        put(cfg + 8, 1 << 16);
        put(cfg + 4, height << 16);
        put(cfg, groups << 16); // CFG0 starts the job
        if (!wait([] { return read32(core + 0x50) & csdDone; })) return false;
        put(core + 0x58, csdDone);
        if (!textureCache(256) || !textureCache(5)) return false;
        if (read32(hub + 0x1200) & violation) return false;
#endif
        stage = "pixel check";
        if (!frame) InvalidateDataCacheRange((uintptr)output(), step * height);
        return true;
    }
};
