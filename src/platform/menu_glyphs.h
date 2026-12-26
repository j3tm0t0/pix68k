// 設定メニュー (menu_paint.h) の、縁のなめらかな字とアイコンの絵を作って覚えておく。
//
// 英数字と「…」「○」「×」、アイコンは輪郭 (menu_outline.h) を塗り、ほかの字 (日本語のファイル名など) は CGROM の 16x16 (半角
// カタカナは 8x16) のドットを、面積の割合で大きさに合わせて伸ばす。字は、はじめて使うときに 1 回だけ作る。
// メモリは呼ぶ側が BYTES だけ渡す。いっぱいになったら、覚えた字をすべて捨てて作り直す (1 つの画面の字は、ふつう 1/3 に収まる)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio、libm は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/menu_outline.h"
#include "platform/menu_paint.h"
#include "platform/text_cells.h"

namespace platform {

class MenuGlyphCache final : public MenuGlyphs {
    struct Entry {
        uint32_t key; // 0 なら空き
        MenuGlyph g;
    };
    static constexpr int SLOTS = 1024;           // 2 の累乗
    static constexpr int MAX_W = 128, MAX_H = 64; // 1 字の画素の上限 (1080p の字は 40 画素の高さ、横は 2 倍まで)
    static constexpr size_t POOL = 256 * 1024;
    struct Memory {
        Entry slots[SLOTS];
        float acc[(MAX_W + 2) * MAX_H]; // 塗りつぶしの途中の値
        uint8_t shape[MAX_W * MAX_H];
        uint8_t pool[POOL];
    };

public:
    static constexpr size_t BYTES = sizeof(Memory);

    // memory は BYTES バイト (ポインタの大きさにそろえる)。nullptr なら使わない
    void init(void* memory) {
        m_ = (Memory*)memory;
        clear();
    }
    bool ready() const { return m_ != nullptr; }
    // CGROM (なければ nullptr)。変わったら、覚えた字を捨てる
    void setCgrom(const uint8_t* cgrom, size_t size) {
        if (cgrom == cgrom_ && size == cgromSize_) return;
        cgrom_ = cgrom, cgromSize_ = size;
        clear();
    }
    int count() const { return count_; }
    size_t used() const { return used_; }

    // 返した絵は、次に呼ぶまで使える
    const MenuGlyph* glyph(uint32_t cp, int px, int xs) override {
        if (m_ == nullptr || px < 1 || px > 63 || xs < 1 || xs > 2) return nullptr;
        bool made;
        Entry& e = find((cp & 0x1fffff) << 8 | (uint32_t)px << 2 | (uint32_t)xs, made);
        if (made) return &e.g;
        const MenuOutlineGlyph* o = outline(cp);
        if (o == nullptr) {
            fromCgrom(e.g, cp, px, xs);
            return &e.g;
        }
        const float s = (float)px / MENU_GLYPH_HEIGHT;
        e.g.adv = (int)(o->adv * s * xs * 64 + 0.5f);
        paint(e.g, kMenuGlyphPoints + o->at, s * xs, s, false, 0);
        return &e.g;
    }
    const MenuGlyph* icon(MenuIcon id, int px, int xs) override {
        if (m_ == nullptr || px < 1 || px > 63 || xs < 1 || xs > 2) return nullptr;
        bool made;
        Entry& e = find(0x80000000u | (uint32_t)id << 8 | (uint32_t)px << 2 | (uint32_t)xs, made);
        if (!made) paint(e.g, kMenuIconPoints + kMenuIconAt[(int)id], (float)(px * xs) / 1000, (float)px / 1000, true, px);
        return &e.g;
    }

private:
    void clear() {
        if (m_ != nullptr) memset(m_->slots, 0, sizeof m_->slots);
        count_ = 0;
        used_ = 0;
    }
    // key の場所。made は、もう作ってあったか
    Entry& find(uint32_t key, bool& made) {
        unsigned i = slot(key);
        if (m_->slots[i].key == key) {
            made = true;
            return m_->slots[i];
        }
        made = false;
        if (count_ >= SLOTS * 3 / 4 || used_ + MAX_W * MAX_H > POOL) {
            clear();
            i = slot(key);
        }
        count_++;
        m_->slots[i].key = key;
        m_->slots[i].g = MenuGlyph();
        return m_->slots[i];
    }
    unsigned slot(uint32_t key) const {
        unsigned i = (key * 2654435761u) >> 22;
        while (m_->slots[i].key != 0 && m_->slots[i].key != key) i = (i + 1) % SLOTS;
        return i;
    }
    static const MenuOutlineGlyph* outline(uint32_t cp) {
        for (const MenuOutlineGlyph& g : kMenuGlyphs)
            if (g.cp == cp) return &g;
        return nullptr;
    }
    static int floorInt(float v) {
        const int i = (int)v;
        return (float)i > v ? i - 1 : i;
    }

    // 輪郭 p を塗る。many なら、形ごとに塗って濃いほうを採る (アイコン。box は一辺の画素で、絵は左上から)。
    // そうでなければ 1 つの形 (字) で、絵は輪郭を囲む矩形
    void paint(MenuGlyph& g, const int16_t* p, float sx, float sy, bool many, int box) {
        int x0 = 0, y0 = 0, w, h;
        if (many) {
            w = (int)(1000 * sx + 0.5f), h = box;
        } else {
            int ax = 32767, ay = 32767, bx = -32768, by = -32768;
            for (const int16_t* q = p; *q != MENU_OUTLINE_SHAPE;) {
                if (*q == MENU_OUTLINE_END) {
                    q++;
                    continue;
                }
                if (q[0] < ax) ax = q[0];
                if (q[0] > bx) bx = q[0];
                if (q[1] < ay) ay = q[1];
                if (q[1] > by) by = q[1];
                q += 2;
            }
            if (bx < ax) return; // 空白
            x0 = floorInt(ax * sx), y0 = floorInt(ay * sy);
            w = floorInt(bx * sx) + 1 - x0, h = floorInt(by * sy) + 1 - y0;
        }
        if (w <= 0 || h <= 0 || w > MAX_W || h > MAX_H) return;
        uint8_t* const out = m_->pool + used_;
        used_ += (size_t)w * h;
        memset(out, 0, (size_t)w * h);
        while (*p != MENU_OUTLINE_SHAPE) {
            memset(m_->acc, 0, sizeof(float) * (size_t)(w + 2) * h);
            while (*p != MENU_OUTLINE_SHAPE) {
                const int16_t* const first = p;
                for (; *p != MENU_OUTLINE_END; p += 2) {
                    const int16_t* const next = p[2] == MENU_OUTLINE_END ? first : p + 2;
                    line(p[0] * sx - x0, p[1] * sy - y0, next[0] * sx - x0, next[1] * sy - y0, w, h);
                }
                p++;
            }
            p++; // 形の終わり
            for (int y = 0; y < h; y++) {
                const float* a = m_->acc + (size_t)y * (w + 2);
                uint8_t* d = out + (size_t)y * w;
                float sum = 0;
                for (int x = 0; x < w; x++) {
                    sum += a[x];
                    const float c = sum < 0 ? -sum : sum;
                    const int v = c >= 1 ? 255 : (int)(c * 255 + 0.5f);
                    if (v > d[x]) d[x] = (uint8_t)v;
                }
            }
            if (!many) break;
        }
        g.a = out, g.w = w, g.h = h, g.x0 = x0, g.y0 = y0;
    }
    // 線分の右側を覆う面積の差分を足す (行ごとに左から足していくと、覆う割合になる)
    void line(float x0, float y0, float x1, float y1, int w, int h) {
        if (y0 == y1) return;
        float dir = 1;
        if (y0 > y1) {
            float t = x0;
            x0 = x1, x1 = t;
            t = y0, y0 = y1, y1 = t;
            dir = -1;
        }
        const float dxdy = (x1 - x0) / (y1 - y0);
        float x = x0;
        if (y0 < 0) x -= y0 * dxdy, y0 = 0;
        for (int y = (int)y0; y < h && y < y1; y++) {
            float* a = m_->acc + (size_t)y * (w + 2);
            const float top = y0 > y ? y0 : (float)y, bottom = y1 < y + 1 ? y1 : (float)(y + 1), dy = bottom - top;
            const float xn = x + dxdy * dy, d = dy * dir;
            const float l = clampX(x < xn ? x : xn, w), r = clampX(x < xn ? xn : x, w);
            x = xn;
            const int li = (int)l, ri = (int)r;
            if (li == ri) {
                const float mid = (l + r) / 2 - li;
                a[li] += d * (1 - mid);
                a[li + 1] += d * mid;
                continue;
            }
            // 何画素かにまたがる: 画素ごとに、線が通る高さの割合で分ける
            const float k = d / (r - l);
            float before = 0;
            for (int i = li; i <= ri; i++) {
                const float from = i > li ? (float)i : l, to = i < ri ? (float)(i + 1) : r;
                const float part = k * (to - from), mid = (from + to) / 2 - i;
                a[i] += part * (1 - mid) + before;
                before = part * mid;
            }
            a[ri + 1] += before;
        }
    }
    static float clampX(float x, int w) { return x < 0 ? 0 : x > w ? (float)w : x; }

    // CGROM のドットを、面積の割合で px の大きさに伸ばす
    void fromCgrom(MenuGlyph& g, uint32_t cp, int px, int xs) {
        char s[5] = {};
        if (cp < 0x80) s[0] = (char)cp;
        else if (cp < 0x800) s[0] = (char)(0xc0 | cp >> 6), s[1] = (char)(0x80 | (cp & 63));
        else if (cp < 0x10000) s[0] = (char)(0xe0 | cp >> 12), s[1] = (char)(0x80 | (cp >> 6 & 63)), s[2] = (char)(0x80 | (cp & 63));
        else s[0] = (char)(0xf0 | cp >> 18), s[1] = (char)(0x80 | (cp >> 12 & 63)), s[2] = (char)(0x80 | (cp >> 6 & 63)), s[3] = (char)(0x80 | (cp & 63));
        uint16_t cells[4];
        const int n = layoutLine(s, cells, 4);
        if (n <= 0) return;
        const int cols = n > 1 ? 16 : 8;
        uint32_t bits[256] = {};
        drawCells(bits, 16, 16, 16, 0, 0, cells, n > 2 ? 2 : n, 1, 1, cgrom_, cgromSize_);
        const int size = px * 15 / 16, full = size * xs, w = full * cols / 16;
        if (size <= 0 || w <= 0 || w > MAX_W) return;
        uint8_t* const out = m_->pool + used_;
        used_ += (size_t)w * size;
        // 縦は 1/size ドットを、横は 1/full ドットを単位に数える。1 画素は 16 単位、1 ドットは size (full) 単位
        for (int y = 0; y < size; y++)
            for (int x = 0; x < w; x++) {
                int sum = 0;
                for (int j = y * 16 / size; j < 16 && j * size < (y + 1) * 16; j++)
                    for (int i = x * 16 / full; i < cols && i * full < (x + 1) * 16; i++)
                        if (bits[j * 16 + i] != 0) sum += overlap(y * 16, j * size, size) * overlap(x * 16, i * full, full);
                out[(size_t)y * w + x] = (uint8_t)(sum * 255 / 256);
            }
        g.a = out, g.w = w, g.h = size, g.x0 = 0, g.y0 = -size * 13 / 16, g.adv = w * 64;
    }
    // [a, a + 16) と [b, b + len) の重なり
    static int overlap(int a, int b, int len) {
        const int lo = a > b ? a : b, hi = a + 16 < b + len ? a + 16 : b + len;
        return hi > lo ? hi - lo : 0;
    }

    Memory* m_ = nullptr;
    int count_ = 0;
    size_t used_ = 0;
    const uint8_t* cgrom_ = nullptr;
    size_t cgromSize_ = 0;
};

} // namespace platform
