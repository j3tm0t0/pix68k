#include "x68k/machine.h"
#include "x68k/state.h"
#include "platform/frame_handoff.h"
#include "platform/ts6bga_output.h"
#include <stdio.h>
#include <vector>
#include <thread>
#include <atomic>
#include <memory>

static int failures;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); ++failures; } } while (0)
static void reg(x68k::Ts6bga& b, unsigned port, unsigned i, unsigned v) {
    CHECK(b.write(port, i)); CHECK(b.write(port ^ 1, v));
}
static void mode(x68k::Ts6bga& b, bool wide = false, bool rgb = false) {
    reg(b, 0x3c5, 7, rgb ? 9 : 7);
    reg(b, 0x3d5, 1, wide ? 127 : 95);
    reg(b, 0x3d5, 7, wide ? 0xfd : 0xb2);
    reg(b, 0x3d5, 0x12, 0xff);
    reg(b, 0x3d5, 0x13, 0);
    reg(b, 0x3d5, 0x1b, 0x32);
    reg(b, 0x3cf, 11, 0x20);
    CHECK(b.write(0x211, 0x40));
}
static void pixels() {
    auto b = std::make_unique<x68k::Ts6bga>(); mode(*b);
    CHECK(b->width() == 768 && b->height() == 512);
    b->memoryWrite(0, 0x7c); b->memoryWrite(1, 0);
    b->memoryWrite(2048, 3); b->memoryWrite(2049, 0xe0);
    CHECK(b->pixel(0, 0) == 0xffff0000);
    CHECK(b->pixel(0, 1) == 0xff00ff00);
    // スクショは表示選択やHDMIの倍率に依存せず、VRAMのRGBを元解像度で返す。
    std::vector<uint8_t> rgb(768u * 512u * 3u, 0xa5);
    int shotW = 0, shotH = 0;
    CHECK(!b->snapshotRgb(rgb.data(), unsigned(rgb.size() - 1), shotW, shotH));
    CHECK(rgb[0] == 0xa5);
    CHECK(!b->snapshotRgb(nullptr, unsigned(rgb.size()), shotW, shotH));
    b->write(0x211, 0);
    CHECK(b->snapshotRgb(rgb.data(), unsigned(rgb.size()), shotW, shotH));
    CHECK(shotW == 768 && shotH == 512);
    CHECK(rgb[0] == 255 && rgb[1] == 0 && rgb[2] == 0);
    CHECK(rgb[768 * 3] == 0 && rgb[768 * 3 + 1] == 255 && rgb[768 * 3 + 2] == 0);
    b->write(0x211, 0x40);

    reg(*b, 0x3cf, 9, 1); b->memoryWrite(0, 0x12);
    reg(*b, 0x3cf, 9, 0); CHECK(b->memoryRead(0x4000) == 0x12);
    reg(*b, 0x3cf, 9, 127); b->memoryWrite(0x4000, 0x7c);
    reg(*b, 0x3cf, 9, 0); CHECK(b->memoryRead(0) == 0x7c);
    reg(*b, 0x3d5, 0x0d, 0); reg(*b, 0x3d5, 0x0c, 2); // start=2048
    CHECK(b->pixel(0, 0) == 0xff00ff00);
    reg(*b, 0x3d5, 0x0c, 0);
    uint32_t out[8] = {};
    b->render(out, 4, 2, 4);
    CHECK(out[0] == 0xffff0000 && out[3] == 0xff000000); // centered 3x2
    CHECK(b->write(0x211, 0)); b->render(out, 4, 2, 4);
    for (auto v : out) CHECK(v == 0xff000000);
    const uint32_t original[2] = {0xffff0000, 0xff0000ff};
    x68k::Ts6bga::Image pass{original, 2, 1, 2};
    b->renderRows(4, 2, [](void* ctx, const uint32_t* row, unsigned y, unsigned n) {
        auto* out = static_cast<uint32_t*>(ctx);
        for (unsigned x = 0; x < n; ++x) out[y * n + x] = row[x];
    }, out, &pass);
    CHECK(out[0] == 0xffff0000 && out[1] == 0xffff0000 && out[3] == 0xff0000ff);
    CHECK(out[4] == 0xffff0000 && out[7] == 0xff0000ff);
    // 表示選択 bit が 0 でも、ignoreSelect なら VRAM の絵を出す (画面を共有していて、利用者が切り替えたとき。#476)
    for (auto& v : out) v = 0;
    b->renderRows(4, 2, [](void* ctx, const uint32_t* row, unsigned y, unsigned n) {
        auto* out = static_cast<uint32_t*>(ctx);
        for (unsigned x = 0; x < n; ++x) out[y * n + x] = row[x];
    }, out, nullptr, true);
    CHECK(out[0] == 0xffff0000 && out[3] == 0xff000000);
    // 表示選択 bit を変えた回数: 変えたとき、リセットで増える。同じ値を書いても増えない
    {
        const uint32_t c0 = b->selectChanges();
        CHECK(b->write(0x211, 0)); CHECK(b->selectChanges() == c0);
        CHECK(b->write(0x211, 0x40)); CHECK(b->selectChanges() == c0 + 1);
        CHECK(b->write(0x211, 0)); CHECK(b->selectChanges() == c0 + 2);
        auto* copy = new x68k::Ts6bga; b->snapshot(*copy); CHECK(copy->selectChanges() == c0 + 2); delete copy;
        auto fresh = std::make_unique<x68k::Ts6bga>();
        const uint32_t r0 = fresh->selectChanges(); fresh->reset(); CHECK(fresh->selectChanges() == r0 + 1);
    }
    mode(*b, true); CHECK(b->width() == 1024 && b->height() == 768);
    mode(*b, false, true);
    b->memoryWrite(0, 0x23); b->memoryWrite(1, 0x45);
    b->memoryWrite(2, 0); b->memoryWrite(3, 0x67);
    CHECK(b->pixel(0, 0) == 0xff672345);
    b->memoryWrite(4096, 0x89); b->memoryWrite(4097, 0xab); b->memoryWrite(4099, 0xcd);
    CHECK(b->pixel(0, 1) == 0xffcd89ab);
    // Packed-24 crosses the swapped 16-bit CPU lanes at each odd pixel.
    reg(*b, 0x3c5, 7, 5);
    b->memoryWrite(0, 0x22); b->memoryWrite(1, 0x11); b->memoryWrite(3, 0x33);
    b->memoryWrite(2, 0x44); b->memoryWrite(5, 0x55); b->memoryWrite(4, 0x66);
    CHECK(b->pixel(0, 0) == 0xff332211 && b->pixel(1, 0) == 0xff665544);
    // indexed DAC, adjacent VGA ports reversed on TS-6BGA
    reg(*b, 0x3c5, 7, 1); b->memoryWrite(1, 1); b->memoryWrite(0, 2);
    b->write(0x3c9, 1); b->write(0x3c8, 63); b->write(0x3c8, 0); b->write(0x3c8, 0);
    CHECK(b->pixel(0, 0) == 0xffff0000);
    b->write(0x3c9, 2); b->write(0x3c8, 0); b->write(0x3c8, 0); b->write(0x3c8, 63);
    CHECK(b->pixel(1, 0) == 0xff0000ff); // native pixel 1 is CPU窓の偶数番地
    for (int i = 0; i < 4; ++i) b->read(0x3c7, false);
    b->write(0x3c7, 0xc5);
    for (int i = 0; i < 4; ++i) b->read(0x3c7, false);
    CHECK(b->read(0x3c7, false) == 0xc5);
    CHECK(b->read(0x3db, false) == 0 && b->read(0x3db, true) == 8);
}
static void mappingAndState(uint32_t base) {
    auto m = std::make_unique<x68k::Machine>();
    CHECK(m->setTs6bga(true, base));
    CHECK(m->setTs6bga(true, base));
    CHECK(!m->setTs6bga(true, base == 0xee0000 ? 0xef0000 : 0xee0000));
    CHECK(!m->setTs6bga(true, 0xed0000));
    auto& b = *m->ts6bga(); mode(b);
    // Same longword probe as TS6BGAG.X, supervisor CPU bus.
    m->write16(base, 0x0055, m68k::FC_SUPER_DATA);
    m->write16(base + 2, 0xaaff, m68k::FC_SUPER_DATA);
    CHECK(m->read16(base, m68k::FC_SUPER_DATA) == 0x0055);
    CHECK(m->read16(base + 2, m68k::FC_SUPER_DATA) == 0xaaff);
    m->write8(0xe9e3cf, 9, m68k::FC_SUPER_DATA);
    m->write8(0xe9e3ce, 1, m68k::FC_SUPER_DATA);
    m->write16(base, 0x7c00, m68k::FC_SUPER_DATA);
    m->write8(0xe9e3ce, 0, m68k::FC_SUPER_DATA);
    CHECK(b.pixel(0, 8) == 0xffff0000);
    // 窓の最後の語も 1 回の書き込みで入る (Machine::write16() の早道)
    m->write16(base + 0xfffe, 0x1234, m68k::FC_SUPER_DATA);
    CHECK(m->read16(base + 0xfffe, m68k::FC_SUPER_DATA) == 0x1234);
    std::vector<uint8_t> state(x68k::stateSize(*m)); size_t n = 0;
    CHECK(x68k::saveState(*m, state.data(), state.size(), n));
    size_t old = 0; CHECK(!x68k::saveState(*m, state.data(), state.size(), old, 16));
    b.memoryWrite(0x4000, 0);
    const char* error = nullptr;
    CHECK(x68k::loadState(*m, state.data(), n, error));
    CHECK(b.pixel(0, 8) == 0xffff0000);
    CHECK(m->setTs6bga(false));
    CHECK(!x68k::loadState(*m, state.data(), n, error));
}
static void handoff() {
    // Producer may replace pending frames; consumer owns its snapshot until take().
    auto live = std::make_unique<x68k::Ts6bga>(); mode(*live);
    auto slots = std::make_unique<x68k::Ts6bga[]>(3);
    platform::FrameHandoff h;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (unsigned i = 1; i <= 120; ++i) {
            live->memoryWrite(0, i); live->memoryWrite(4096, i);
            live->snapshot(slots[h.writer()]); h.publish([](unsigned) {});
        }
        done.store(true, std::memory_order_release);
    });
    unsigned seen = 0;
    do {
        int i = h.take();
        if (i >= 0) { CHECK(slots[i].memoryRead(0) == slots[i].memoryRead(4096)); ++seen; }
        std::this_thread::yield();
    } while (!done.load(std::memory_order_acquire));
    writer.join();
    int i = h.take(); if (i >= 0) { CHECK(slots[i].memoryRead(0) == 120); ++seen; }
    CHECK(seen != 0);
}
static void dirtyTracking() {
    auto b = std::make_unique<x68k::Ts6bga>();
    auto copy = std::make_unique<x68k::Ts6bga>();
    reg(*b, 0x3cf, 9, 255); // 4KB粒度の窓は1MiBで折り返す
    b->memoryWrite(0x1000, 0x66);
    reg(*b, 0x3cf, 9, 0); CHECK(b->memoryRead(0) == 0x66);
    reg(*b, 0x3cf, 11, 0x20); reg(*b, 0x3cf, 9, 64);
    CHECK(b->memoryRead(0) == 0); // 2MiBの上半分とは別
    b->snapshot(*copy); CHECK(!b->dirty());
    reg(*b, 0x3cf, 9, 3); reg(*b, 0x3cf, 11, 0x20); // CPUの窓だけを動かす
    b->write(0x3cf, 0x31); b->read(0x3ce, false); b->read(0x3db, true);
    b->write(0x3c5, 7); b->write(0x3d5, 1);
    b->write(0x3c9, 1); b->write(0x3c6, 1); // DACのインデックスだけ
    CHECK(!b->dirty());
    b->write(0x3c4, 7); CHECK(b->dirty()); b->snapshot(*copy);
    b->write(0x3c4, 7); CHECK(!b->dirty());
    b->write(0x3d4, 95); CHECK(b->dirty()); b->snapshot(*copy);
    b->write(0x211, 0x40); CHECK(b->dirty()); b->snapshot(*copy);
    b->write(0x211, 0xc0); CHECK(!b->dirty()); // PCMの制御だけでは画面は変わらない
    b->write(0x3c8, 63); CHECK(b->dirty()); b->snapshot(*copy);
    b->memoryWrite(0, 0x7c); CHECK(b->dirty());
}
static void wordWrites() {
    auto bytes = std::make_unique<x68k::Ts6bga>();
    auto words = std::make_unique<x68k::Ts6bga>();
    auto state = [](x68k::Ts6bga& b) {
        x68k::StateIO size(x68k::StateIO::SIZE, nullptr, 0); b.state(size);
        CHECK(size.ok());
        std::vector<uint8_t> data(size.pos());
        x68k::StateIO save(x68k::StateIO::SAVE, data.data(), data.size()); b.state(save);
        CHECK(save.ok()); return data;
    };
    auto same = [&] {
        CHECK(bytes->dirty() == words->dirty());
        CHECK(state(*bytes) == state(*words));
    };
    auto write = [&](unsigned off, unsigned value) {
        bytes->memoryWrite(off, uint8_t(value >> 8));
        bytes->memoryWrite(off + 1, uint8_t(value));
        words->memoryWrite16(off, uint16_t(value));
    };
    // Odd writes, 4/16KB bank carries, 1/2MiB VRAM wrap and the last legal word.
    for (unsigned bankMode : {0u, 0x20u}) for (unsigned bank : {0u, 63u, 127u, 255u}) {
        bytes->reset(); words->reset();
        for (auto* b : {bytes.get(), words.get()}) {
            reg(*b, 0x3cf, 11, bankMode); reg(*b, 0x3cf, 9, bank);
        }
        for (unsigned off : {0u, 1u, 0xfffu, 0x3fffu, 0x7fffu, 0xfffdu, 0xfffeu})
            write(off, 0x7c11u ^ off);
        same();
    }
    // FIFO padding and completion between the high and low byte must follow
    // the byte path, including ordinary VRAM writes after the BLT has ended.
    for (unsigned mode : {4u, 0x0cu, 0x14u, 0x84u})
        for (unsigned width : {1u, 3u, 5u}) for (unsigned prefix = 0; prefix < 4; ++prefix) {
            bytes->reset(); words->reset();
            for (auto* b : {bytes.get(), words.get()}) {
                auto pair = [&](unsigned i, unsigned v) {
                    reg(*b, 0x3cf, i, v); reg(*b, 0x3cf, i + 1, v >> 8);
                };
                pair(0x20, width - 1); pair(0x22, 1);
                pair(0x24, width); pair(0x26, width);
                pair(0x28, 0xfff0); reg(*b, 0x3cf, 0x2a, 0x1f);
                pair(0x2c, 0); reg(*b, 0x3cf, 0x2e, 0);
                reg(*b, 0x3cf, 0x30, mode); reg(*b, 0x3cf, 0x32, 0x0d);
                reg(*b, 0x3cf, 0x31, 2);
                for (unsigned i = 0; i < prefix; ++i) b->memoryWrite(i, uint8_t(0x80 + i));
            }
            for (unsigned i = 0; i < 16; ++i) write(i * 4095, 0xa500u + i);
            same();
        }
}

// 画面を共有するとき、隅の数字の置き場所は platform::tsFit() で決める (#476)。renderRows() が絵を置く枠と同じか
static void fitMatchesRender() {
    auto b = std::make_unique<x68k::Ts6bga>();
    b->write(0x211, 0); // 表示選択 0: 渡した画像をそのまま拡大縮小する
    struct Size { unsigned iw, ih, w, h; };
    for (const Size& z : {Size{640, 480, 1920, 1080}, Size{768, 512, 1280, 1024}, Size{512, 512, 720, 480},
                          Size{768, 512, 1824, 984}, Size{1024, 768, 1366, 768}, Size{640, 400, 1023, 767}}) {
        std::vector<uint32_t> src(size_t(z.iw) * z.ih, 0xffffffffu);
        x68k::Ts6bga::Image pass{src.data(), z.iw, z.ih, z.iw};
        struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; } box;
        b->renderRows(z.w, z.h, [](void* ctx, const uint32_t* row, unsigned y, unsigned n) {
            auto& bx = *static_cast<Box*>(ctx);
            for (unsigned x = 0; x < n; ++x) {
                if (row[x] != 0xffffffffu) continue;
                if ((int)x < bx.x0) bx.x0 = (int)x;
                if ((int)x > bx.x1) bx.x1 = (int)x;
                if ((int)y < bx.y0) bx.y0 = (int)y;
                if ((int)y > bx.y1) bx.y1 = (int)y;
            }
        }, &box, &pass);
        const platform::TsFit f = platform::tsFit(int(z.w), int(z.h), z.iw, z.ih);
        CHECK(box.x0 == f.x && box.y0 == f.y && box.x1 - box.x0 + 1 == f.w && box.y1 - box.y0 + 1 == f.h);
    }
}

// CR9 bit7: インターレースでないとき、各ラスタを 2 回出す (CR1A bit0 のインターレースでは出さない)
static void scanDoubling() {
    auto b = std::make_unique<x68k::Ts6bga>(); mode(*b);
    b->memoryWrite(0, 0x7c); b->memoryWrite(1, 0);       // 1 行目: 赤
    b->memoryWrite(2048, 3); b->memoryWrite(2049, 0xe0); // 2 行目: 緑
    CHECK(b->pixel(0, 1) == 0xff00ff00);
    reg(*b, 0x3d5, 9, 0x80);
    CHECK(b->pixel(0, 0) == 0xffff0000 && b->pixel(0, 1) == 0xffff0000);
    CHECK(b->pixel(0, 2) == 0xff00ff00 && b->pixel(0, 3) == 0xff00ff00);
    std::vector<uint8_t> rgb(768u * 512u * 3u);
    int w = 0, h = 0;
    CHECK(b->snapshotRgb(rgb.data(), unsigned(rgb.size()), w, h));
    CHECK(rgb[768 * 3] == 255 && rgb[768 * 3 + 1] == 0);     // 2 ラスタ目は 1 行目の繰り返し
    CHECK(rgb[2 * 768 * 3] == 0 && rgb[2 * 768 * 3 + 1] == 255);
    std::vector<uint32_t> out(768u * 512u);
    b->render(out.data(), 768, 512, 768); // 等倍: 0, 1 行目が赤、2, 3 行目が緑
    CHECK(out[0] == 0xffff0000 && out[768] == 0xffff0000);
    CHECK(out[2 * 768] == 0xff00ff00 && out[3 * 768] == 0xff00ff00);
    reg(*b, 0x3d5, 0x1a, 1);
    CHECK(b->pixel(0, 1) == 0xff00ff00);
}
// 表示範囲の外の VRAM に書いても、スナップショットは取り直さない。開始位置を動かせば取り直す
static void visiblePages() {
    auto b = std::make_unique<x68k::Ts6bga>(); mode(*b);
    auto copy = std::make_unique<x68k::Ts6bga>();
    b->snapshot(*copy); CHECK(!b->dirty());
    reg(*b, 0x3cf, 9, 96); // 16KB 単位で 1.5MiB: 768x512 の表示 (約 1MiB) の外
    b->memoryWrite(0, 0x55);
    CHECK(!b->dirty());
    b->memoryWrite16(0x100, 0x1234);
    CHECK(!b->dirty());
    reg(*b, 0x3cf, 9, 0); // 表示範囲の中
    b->memoryWrite(0, 0x7c);
    CHECK(b->dirty()); b->snapshot(*copy); CHECK(!b->dirty());
    // 開始位置を 1.5MiB に (CR1B bit2,3 が bit17,18。4 バイト単位なので 0x60000 x 4)
    reg(*b, 0x3d5, 0x1b, 0x32 | 0x0c);
    CHECK(b->dirty()); b->snapshot(*copy);
    reg(*b, 0x3cf, 9, 96);
    b->memoryWrite(2, 0x11);
    CHECK(b->dirty());
}

int main() { scanDoubling(); visiblePages(); fitMatchesRender(); wordWrites(); dirtyTracking(); pixels(); mappingAndState(0xee0000); mappingAndState(0xef0000); handoff(); return failures ? 1 : 0; }
