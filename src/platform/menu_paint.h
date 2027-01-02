// 設定メニュー (platform/menu.h) の、板とアイコンで描く形 (#651)。Menu::buildView() の中身を XRGB8888 の画素に描く。
//
// 半透明の角丸の板を真ん中に置き、縁のなめらかな字とアイコン (MenuGlyphs が渡す。menu_glyphs.h) で描く (SMOOTH)。
// 縦が 400 本より少ない出力 (15kHz の 240 本など) では字がにじむので、アイコンを出さず、8x16 のドット文字 (platform/text_cells.h。
// 日本語は CGROM) だけで描く (DOTS。menuLookFor())。ブラウン管で端が切れないよう、上下と左右に余白を残す。
// 字の大きさは画面の高さから決める (どのページでも同じ)。行が入りきらないページは、選んでいる行が見えるように動かし、右に
// 位置のバーを出す。横に細長い画素 (640x240、pix68k_gpu_scale=1x2 の 1920x540) では、横だけ整数倍に描く。
// 計算は整数だけで、画素ごとの除算と平方根は角丸の角でしか使わない (Pi 1 / Zero のため)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/menu.h"
#include "platform/menu_icons.h"
#include "platform/text_cells.h"

namespace platform {

enum class MenuLook : uint8_t { SMOOTH, DOTS };
// 横の倍率 (表示を 16:9 とみて、画素の横の細さを四捨五入する)
inline int menuPixelStretch(int w, int h) {
    const int xs = h > 0 ? (w * 18 + h * 16) / (h * 32) : 1;
    return xs < 1 ? 1 : xs > 6 ? 6 : xs;
}
// 出力の大きさに合う見た目 (glyphs は、なめらかな字を用意できているか)
inline MenuLook menuLookFor(int w, int h, bool glyphs) {
    return glyphs && h >= 400 && menuPixelStretch(w, h) <= 2 ? MenuLook::SMOOTH : MenuLook::DOTS;
}

// 縁のなめらかな字かアイコンの絵 (0..255)。x0 / y0 はペンの位置と基準線からのずれ (アイコンは左上から)、adv は 1/64 画素
struct MenuGlyph {
    const uint8_t* a = nullptr;
    int w = 0, h = 0, x0 = 0, y0 = 0, adv = 0;
};
// 字とアイコンの絵を渡すもの。px は字の高さ (アイコンは一辺)、xs は横の倍率 (1 か 2)。なければ nullptr
class MenuGlyphs {
public:
    virtual const MenuGlyph* glyph(uint32_t cp, int px, int xs) = 0;
    virtual const MenuGlyph* icon(MenuIcon id, int px, int xs) = 0;

protected:
    ~MenuGlyphs() = default;
};

inline MenuIcon menuIconFor(int item) {
    using M = Menu;
    switch (item) {
    case M::I_FD0: case M::I_FD1: case M::I_FD0_DUMP: case M::I_FD1_DUMP: case M::I_UFD_WRITE: return MenuIcon::FLOPPY;
    case M::I_CD: return MenuIcon::DISC;
    case M::I_DISKS: case M::I_HD0: case M::I_SCSI_EX: case M::I_SC0: case M::I_SC1: case M::I_SC2: case M::I_SC3:
    case M::I_SC4: case M::I_SC5: case M::I_SC6: return MenuIcon::DRIVE;
    case M::I_SYSTEM: case M::I_CPU: return MenuIcon::CPU;
    case M::I_CLOCK: return MenuIcon::CLOCK;
    case M::I_RAM: case M::I_HIGH_MEM: case M::I_LOCAL_MEM: case M::I_SPRITE_RAM: return MenuIcon::MEMORY;
    case M::I_MAX_SPEED: return MenuIcon::SPEED;
    case M::I_JOYSTICK: case M::I_JOY1: case M::I_JOY2: case M::I_PAD_SETUP: return MenuIcon::JOYSTICK;
    case M::I_CYBER_SWAP: case M::I_CYBER_INVERT_Y: case M::I_CURSOR_NUMPAD: case M::I_JOY_MENU_OK: return MenuIcon::SWAP;
    case M::I_BOARDS: case M::I_FPU_BOARD: case M::I_MERCURY: case M::I_NEPTUNE: case M::I_MIDI: return MenuIcon::BOARD;
    case M::I_DISPLAY: case M::I_SCALE: case M::I_SCALE_UP: case M::I_SCALE_DOWN: case M::I_HDMI_MODE: return MenuIcon::MONITOR;
    case M::I_SCANLINE: return MenuIcon::SCANLINE;
    case M::I_CURVE: return MenuIcon::CURVE;
    case M::I_MASK: return MenuIcon::MASK;
    case M::I_ARCADE_CRT: case M::I_ARCADE_GLOW: return MenuIcon::ARCADE;
    case M::I_BEZEL: return MenuIcon::FRAME;
    case M::I_OSD: case M::I_OSD_BARS: return MenuIcon::OSD;
    case M::I_MIXER: return MenuIcon::MIXER;
    case M::I_SOUND: case M::I_USB_AUDIO: case M::I_MIDI_OUT: case M::I_MIDI_DEVICE: return MenuIcon::SOUND;
    case M::I_WIFI: return MenuIcon::WIFI;
    case M::I_BLUETOOTH: return MenuIcon::BLUETOOTH;
    case M::I_STATE: case M::I_SLOT: return MenuIcon::SLOT;
    case M::I_SAVE_STATE: case M::I_UPDATE_CHECK: case M::I_UPDATE_APPLY: return MenuIcon::SAVE;
    case M::I_LOAD_STATE: return MenuIcon::LOAD;
    case M::I_RESET: case M::I_ROLLBACK: case M::I_SWAP_STATE: case M::I_UNDO_LOAD: return MenuIcon::RESET;
    case M::I_SAVE_SETTINGS: return MenuIcon::CHECK;
    case M::I_PROFILE: case M::I_SAVE_NEW: return MenuIcon::FILE;
    case M::I_SAVE_OVER: return MenuIcon::CHECK;
    case M::I_RESTART: case M::I_QUIT: return MenuIcon::POWER;
    case M::I_CLOSE: return MenuIcon::CLOSE;
    case M::I_BACK: case M::I_SAVE_BACK: case M::I_PAGE_BACK: case M::I_JOY_BACK: case M::I_DISPLAY_BACK: case M::I_MIXER_BACK: return MenuIcon::BACK;
    default: return item >= M::I_VOL_OPM && item < M::I_MIXER_BACK ? MenuIcon::SOUND : MenuIcon::NONE;
    }
}
// 選ぶとページかファイルの一覧を開く項目 (右に「>」を出す)
inline bool menuOpensPage(int item) {
    using M = Menu;
    switch (item) {
    case M::I_FD0: case M::I_FD1: case M::I_HD0: case M::I_CD: case M::I_UFD_WRITE: case M::I_SC0: case M::I_SC1: case M::I_SC2:
    case M::I_SC3: case M::I_SC4: case M::I_SC5: case M::I_SC6: case M::I_JOYSTICK: case M::I_BOARDS: case M::I_DISPLAY:
    case M::I_MIXER: case M::I_WIFI: case M::I_BLUETOOTH: case M::I_DISKS: case M::I_STATE: case M::I_SOUND: case M::I_SYSTEM:
    case M::I_UPDATE_APPLY: case M::I_ROLLBACK: case M::I_PROFILE: case M::I_SAVE_NEW: return true;
    default: return false;
    }
}

class MenuPainter {
public:
    explicit MenuPainter(MenuLook look = MenuLook::SMOOTH) : look_(look) {}
    void setLook(MenuLook look) { look_ = look; }
    MenuLook look() const { return look_; }

    struct Rect {
        int x0, y0, x1, y1;
    };
    const Rect& panelRect() const { return m_.panel; } // 前に描いた板
    // 大きさから決まる寸法 (画素。横は xs を掛けたあと)
    struct Metrics {
        int xs = 1;            // 横の倍率
        int px = 0, small = 0; // 字の高さ (DOTS は 16 の倍数)
        int rowH = 0, header = 0, footer = 0, pad = 0, icon = 0, radius = 0, rows = 0; // icon と radius は SMOOTH だけ
        Rect panel = {0, 0, 0, 0};
        int listY = 0;
    };

    static Metrics metrics(MenuLook look, int w, int h) {
        Metrics m;
        m.xs = menuPixelStretch(w, h);
        const int lw = w / m.xs;
        if (look == MenuLook::DOTS) {
            // 240 本で 10 行 (最初のページは 12 行なので、2 行動く)
            int s = 4;
            while (s > 1 && ((56 + 16 * 10) * s > h * 90 / 100 || 38 * 8 * s > lw * 95 / 100)) s--;
            m.px = m.small = m.rowH = 16 * s;
            m.header = 18 * s;
            m.footer = 34 * s;
            m.pad = 2 * s;
        } else {
            static const int kPx[] = {40, 30, 24, 22, 20, 18, 16, 14, 12};
            int i = 0;
            const int minRows = 12; // 最初のページ (12 行) が動かさずに入る大きさにする
            while (i < 8 && (kPx[i] * (52 + 17 * minRows) / 10 > h * 96 / 100 || kPx[i] * 20 > lw)) i++;
            const int p = kPx[i];
            m.px = p;
            m.small = p * 3 / 4 < 11 ? 11 : p * 3 / 4;
            m.rowH = p * 27 / 16;
            m.header = p * 2;
            m.footer = m.small * 16 / 5;
            m.pad = p * 2 / 5;
            m.icon = p * 17 / 16;
            m.radius = p;
        }
        const int maxH = h * (look == MenuLook::DOTS ? 90 : 96) / 100;
        const int fixed = m.header + m.footer + 2 * m.pad;
        const int rows = (maxH - fixed) / m.rowH;
        m.rows = rows < 1 ? 1 : rows > 13 ? 13 : rows;
        int pw = look == MenuLook::DOTS ? 46 * m.px / 2 : m.px * 28;
        const int maxW = lw * (look == MenuLook::DOTS ? 95 : 98) / 100;
        if (pw > maxW) pw = maxW;
        pw *= m.xs;
        const int ph = fixed + m.rows * m.rowH;
        m.panel.x0 = (w - pw) / 2;
        m.panel.y0 = (h - ph) / 2;
        m.panel.x1 = m.panel.x0 + pw;
        m.panel.y1 = m.panel.y0 + ph;
        m.listY = m.panel.y0 + m.pad + m.header;
        return m;
    }

    // 描く。clip があれば、その中だけを描き直す (板の下の画面は、呼ぶ側がその範囲だけ戻しておく)
    void draw(uint32_t* pixels, int pitch, int w, int h, const Menu::View& v, MenuGlyphs* glyphs, uint32_t opaque = 0,
              const uint8_t* cgrom = nullptr, size_t cgromSize = 0, const Rect* clip = nullptr) {
        if (w < 160 || h < 120) return;
        px_ = pixels, pitch_ = pitch, opaque_ = opaque, glyphs_ = glyphs, cgrom_ = cgrom, cgromSize_ = cgromSize;
        clip_ = {0, 0, w, h};
        if (clip) clip_ = {maxi(0, clip->x0), maxi(0, clip->y0), mini(w, clip->x1), mini(h, clip->y1)};
        m_ = metrics(look_, w, h);
        last_ = Last{true, w, h, look_, selectedRow(v), hash(v)};
        const Rect& p = m_.panel;
        // 小さな画面で字が入りきらなくても、板の外には書かない
        clip_ = {maxi(clip_.x0, p.x0), maxi(clip_.y0, p.y0), mini(clip_.x1, p.x1), mini(clip_.y1, p.y1)};
        const int xs = m_.xs, side = m_.pad * 2 * xs;
        panel();
        const int left = p.x0 + side, right = p.x1 - side;

        // 見出し (右にいまのフォルダなど)
        const int headY = p.y0 + m_.pad;
        int tx = left;
        const MenuIcon ti = titleIcon(v);
        if (ti != MenuIcon::NONE && !dots()) {
            icon(ti, tx, headY + (m_.header - m_.icon) / 2, kWhite);
            tx += (m_.icon + m_.pad) * xs;
        }
        const int titleW = text(v.title, tx, headY, m_.header, m_.px, kWhite, right - tx);
        const char* sub = v.restartNeeded && v.kind != Menu::View::FILES ? "* restart to apply" : v.sub;
        if (sub[0]) {
            const int gap = m_.px * xs, room = right - (tx + titleW + gap);
            const int sw = mini(measure(sub, m_.small), room);
            if (room > m_.small * 3 * xs) text(sub, right - sw, headY, m_.header, m_.small, sub == v.sub ? kDim : kNote, room, CUT_HEAD);
        }
        rule(m_.listY - maxi(1, m_.px / 10));

        // 下: 知らせの 1 行と、操作の案内
        const int footY = p.y1 - m_.pad - m_.footer;
        rule(footY + maxi(1, m_.px / 16));
        const int half = m_.footer / 2;
        if (v.status[0]) text(v.status, left, footY + m_.footer - 2 * half, half, m_.small, kStatus, right - left);
        else if (v.help[0]) text(v.help, left, footY + m_.footer - 2 * half, half, m_.small, kText, right - left);
        else if (v.note[0] && v.kind != Menu::View::FILES) text(v.note, left, footY + m_.footer - 2 * half, half, m_.small, kNote, right - left);
        hints(v, left, footY + m_.footer - half, half, right);

        // 行
        const int total = v.total, rows = m_.rows;
        scroll_ = scrollFor(v, rows);
        const bool bar = total > rows && !folded(v);
        const int rowX = p.x0 + m_.pad * xs, rowW = p.x1 - m_.pad * xs - (bar ? m_.pad * xs : 0) - rowX;
        for (int k = 0; k < rows; k++) {
            const int i = rowAt(v, k, scroll_), y = m_.listY + k * m_.rowH;
            if (y >= clip_.y1 || y + m_.rowH <= clip_.y0) continue;
            if (i == MORE) {
                char buf[40];
                MenuText t(buf, sizeof buf);
                t.add("... and ").add((long)(total - v.pinned - k)).add(" more");
                text(t.str(), rowX + (m_.pad + m_.px / 2) * xs, y, m_.rowH, m_.px, kNote, rowW - 2 * m_.pad * xs);
            } else if (i >= 0 && i < v.count) {
                row(v.rows[i], rowX, y, rowW);
            }
        }
        if (v.kind == Menu::View::FILES && v.note[0] && total < rows)
            text(v.note, rowX + m_.pad * xs, m_.listY + total * m_.rowH, m_.rowH, m_.small, kNote, rowW);
        if (bar) {
            const int bw = maxi(2, m_.px / 6) * xs, bx = p.x1 - m_.pad * xs - bw / 2, th = rows * m_.rowH;
            const int bh = maxi(m_.rowH, th * rows / total), by = m_.listY + (th - bh) * scroll_ / (total - rows);
            box(bx, m_.listY, bw, th, dots() ? 0 : bw / xs / 2, kTrack);
            box(bx, by, bw, bh, dots() ? 0 : bw / xs / 2, kDim);
        }
    }
    // 前に描いてから変わったのが、選んでいる行 (と、その説明) だけのときに、描き直す範囲を out に書き、数を返す (2 行と説明の
    // 1 行。行の並びが動くときは板の全体)。ほかも変わっていれば 0 (すべて描き直す)。このあと、範囲ごとに板の下の画面を戻し、
    // clip に渡して draw() を呼ぶ
    static constexpr int MAX_RECTS = 3;
    int movedRects(int w, int h, const Menu::View& v, Rect out[MAX_RECTS]) const {
        if (!last_.valid || last_.w != w || last_.h != h || last_.look != look_ || last_.hash != hash(v)) return 0;
        const int scroll = scrollFor(v, m_.rows), sel = selectedRow(v);
        if (scroll != scroll_) {
            out[0] = m_.panel;
            return 1;
        }
        int n = 0;
        if (sel != last_.sel)
            for (int i = 0; i < 2; i++) {
                const int k = lineOf(v, i ? sel : last_.sel, scroll);
                if (k >= 0) out[n++] = {m_.panel.x0, m_.listY + k * m_.rowH, m_.panel.x1, m_.listY + (k + 1) * m_.rowH};
            }
        const int footY = m_.panel.y1 - m_.pad - m_.footer;
        out[n++] = {m_.panel.x0, footY, m_.panel.x1, footY + m_.footer - m_.footer / 2};
        return n;
    }

private:
    using R = Menu::ViewRow;
    bool dots() const { return look_ == MenuLook::DOTS; }
    static int selectedRow(const Menu::View& v) {
        for (int i = 0; i < v.count; i++)
            if (v.rows[i].selected) return v.first + i;
        return -1;
    }
    // 必ず見せる行 (View::pinned) があり、行が入りきらない: 動かさずに、間の行を「... and N more」の 1 行にまとめる
    bool folded(const Menu::View& v) const { return v.pinned > 0 && v.total > m_.rows; }
    static constexpr int MORE = -2;
    // 上から k 番目に出す行 (v.rows の番号)。まとめた行なら MORE
    int rowAt(const Menu::View& v, int k, int scroll) const {
        if (!folded(v)) return scroll + k - v.first;
        const int tail = m_.rows - v.pinned; // ここから下は、必ず見せる行
        return k >= tail ? v.total - m_.rows + k : k == tail - 1 ? MORE : k;
    }
    // 一覧の i 行目を出す場所 (上から何番目か)。見えていなければ -1
    int lineOf(const Menu::View& v, int i, int scroll) const {
        for (int k = 0; k < m_.rows; k++)
            if (const int at = rowAt(v, k, scroll); at >= 0 && at + v.first == i) return k;
        return -1;
    }
    // いちばん上に出す行 (選んでいる行が見えるように、前の位置から動かす)
    int scrollFor(const Menu::View& v, int rows) const {
        if (folded(v)) return 0;
        int at = scroll_;
        const int s = selectedRow(v);
        if (s >= 0) {
            if (s < at) at = s;
            if (s >= at + rows) at = s - rows + 1;
        }
        return maxi(0, mini(at, v.total - rows));
    }
    // 選んでいる行と、下の 1 行 (説明か知らせ) のほかの中身 (FNV-1a)。ファイルの一覧の行は、フォルダが同じなら変わらない
    static uint32_t hash(const Menu::View& v) {
        uint32_t h = 2166136261u;
        const auto num = [&h](int n) {
            h = (h ^ (uint32_t)n) * 16777619u;
        };
        const auto str = [&h](const char* s) {
            for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
            h = (h ^ 0x100u) * 16777619u;
        };
        num((int)v.kind), num((int)v.page), num(v.total), num((int)v.guide), num(v.restartNeeded), num(v.fileKind);
        str(v.title), str(v.sub);
        if (v.kind == Menu::View::FILES) {
            str(v.note);
            return h;
        }
        for (int i = 0; i < v.count; i++) {
            const R& r = v.rows[i];
            num((int)r.kind), num(r.item), num(r.changed), num(r.dim);
            str(r.label), str(r.value);
        }
        return h;
    }
    enum Cut { CUT_TAIL, CUT_HEAD, CUT_MIDDLE };
    struct Color {
        uint32_t rgb;
        unsigned a; // 0..256
    };
    static constexpr Color kSelected = {0xffffff, 44}, kWhite = {0xffffff, 256}, kText = {0xe0e3ea, 256}, kIcon = {0xccd1e0, 256},
                           kDim = {0xa8b0bf, 256}, kTrack = {0xffffff, 24}, kNote = {0xffb24d, 256}, kStatus = {0x8cccff, 256},
                           kOn = {0x3385ff, 256}, kOff = {0x5c616e, 256}, kRule = {0xffffff, 28}, kEdge = {0xffffff, 40},
                           kKey = {0xffffff, 40};
    static constexpr uint32_t kPanelTone = 0x171920; // 半透明の板: 下の画面 / 32 + これ (選んだ行に、下の画面の字が透けて読みにくくならない濃さ)

    static int maxi(int a, int b) { return a > b ? a : b; }
    static int mini(int a, int b) { return a < b ? a : b; }
    static uint32_t mix(uint32_t d, uint32_t c, unsigned a) {
        const uint32_t drb = d & 0xff00ff, dg = d & 0xff00;
        return ((drb + ((((c & 0xff00ff) - drb) * a) >> 8)) & 0xff00ff) | ((dg + ((((c & 0xff00) - dg) * a) >> 8)) & 0xff00);
    }
    void put(int x, int y, const Color& c, unsigned cov) { // cov 0..256
        if (x < clip_.x0 || x >= clip_.x1) return;
        uint32_t& d = px_[(size_t)y * pitch_ + x];
        d = mix(d, c.rgb, c.a * cov >> 8) | opaque_;
    }
    static unsigned isqrt(unsigned v) {
        unsigned r = 0, b = 1u << 30;
        while (b > v) b >>= 2;
        for (; b; b >>= 2) {
            if (v >= r + b) v -= r + b, r = (r >> 1) + b;
            else r >>= 1;
        }
        return r;
    }
    // 半径 r の角の、角から内側へ dx (横は xs で割る)、dy の画素を覆う割合 (0..64)
    static unsigned corner(int dx, int dy, int r, int xs) {
        const int ax = 2 * r - (2 * dx + 1) / xs, ay = 2 * r - (2 * dy + 1); // 中心からの距離の 2 倍
        if (ax <= 0 || ay <= 0) return 64;
        const int d = (int)isqrt((unsigned)(ax * ax + ay * ay) << 10); // 1/64 画素
        const int c = r * 64 + 32 - d;
        return c <= 0 ? 0 : c >= 64 ? 64 : (unsigned)c;
    }
    // 角丸の矩形 (r は縦の画素。横は r * xs)
    void box(int x, int y, int w, int h, int r, const Color& c) {
        const int rx = r * m_.xs;
        for (int j = maxi(0, clip_.y0 - y); j < h && y + j < clip_.y1; j++) {
            const int e = j < r ? j : h - 1 - j < r ? h - 1 - j : r;
            int in = 0;
            if (e < r)
                for (; in < rx; in++) {
                    const unsigned cov = corner(in, e, r, m_.xs);
                    if (cov == 64) break;
                    if (cov) put(x + in, y + j, c, cov * 4), put(x + w - 1 - in, y + j, c, cov * 4);
                }
            span(x + in, x + w - in, y + j, c);
        }
    }
    void span(int x0, int x1, int y, const Color& c) {
        x0 = maxi(x0, clip_.x0), x1 = mini(x1, clip_.x1);
        uint32_t* d = px_ + (size_t)y * pitch_;
        if (c.a >= 256) {
            const uint32_t v = c.rgb | opaque_;
            for (int x = x0; x < x1; x++) d[x] = v;
        } else {
            for (int x = x0; x < x1; x++) d[x] = mix(d[x], c.rgb, c.a) | opaque_;
        }
    }
    void panel() {
        const Rect& p = m_.panel;
        const int r = m_.radius, w = p.x1 - p.x0, xs = m_.xs;
        const int step = dots() ? maxi(1, m_.px / 16) : 1; // ドットの角は 1 ドットずつの階段にする
        for (int y = maxi(p.y0, clip_.y0); y < mini(p.y1, clip_.y1); y++) {
            const int j = y - p.y0, e = mini(j, p.y1 - 1 - y);
            uint32_t* d = px_ + (size_t)y * pitch_;
            int in = 0;
            if (dots()) {
                in = e < step ? 2 * step * xs : e < 2 * step ? step * xs : 0;
            } else if (e < r) {
                for (; in < r * xs; in++) {
                    const unsigned cov = corner(in, e, r, xs);
                    if (cov == 64) break;
                    const int xe[2] = {p.x0 + in, p.x1 - 1 - in};
                    for (int x : xe)
                        if (cov && x >= clip_.x0 && x < clip_.x1) d[x] = mix(d[x], tone(d[x]), cov * 4) | opaque_;
                }
            }
            const int x0 = maxi(p.x0 + in, clip_.x0), x1 = mini(p.x0 + w - in, clip_.x1);
            for (int x = x0; x < x1; x++) d[x] = tone(d[x]) | opaque_;
            // ふち
            {
                const int t = dots() ? step : 1;
                if (e < t) {
                    span(p.x0 + in, p.x1 - in, y, dots() ? kDim : kEdge);
                } else if (dots() || e >= r) {
                    const int bw = in > 0 ? in + t * xs : t * xs;
                    span(p.x0 + in, p.x0 + bw, y, dots() ? kDim : kEdge);
                    span(p.x1 - bw, p.x1 - in, y, dots() ? kDim : kEdge);
                }
            }
        }
    }
    static uint32_t tone(uint32_t d) { return ((d >> 5) & 0x070707) + kPanelTone; }
    void rule(int y) {
        const int t = dots() ? m_.px / 16 : 1;
        for (int j = 0; j < t; j++)
            if (y + j >= clip_.y0 && y + j < clip_.y1) span(m_.panel.x0 + m_.pad * 2 * m_.xs, m_.panel.x1 - m_.pad * 2 * m_.xs, y + j, kRule);
    }

    void blit(const MenuGlyph& g, int x, int y, const Color& c) {
        for (int j = maxi(0, clip_.y0 - y); j < g.h && y + j < clip_.y1; j++) {
            const uint8_t* a = g.a + (size_t)j * g.w;
            uint32_t* d = px_ + (size_t)(y + j) * pitch_ + x;
            for (int i = maxi(0, clip_.x0 - x); i < g.w && x + i < clip_.x1; i++) {
                const unsigned v = a[i];
                if (v == 0) continue;
                d[i] = (v == 255 ? c.rgb : mix(d[i], c.rgb, v + (v >> 7))) | opaque_;
            }
        }
    }
    void icon(MenuIcon id, int x, int y, const Color& c) {
        const MenuGlyph* g = glyphs_ ? glyphs_->icon(id, m_.icon, m_.xs) : nullptr;
        if (g) blit(*g, x, y, c);
    }

    // ---- 字 ----
    int measure(const char* s, int px) {
        if (dots()) {
            uint16_t cells[MAX_CELLS];
            return layoutLine(s, cells, MAX_CELLS) * 8 * (px / 16) * m_.xs;
        }
        int w = 0;
        uint32_t cp;
        const size_t n = strlen(s);
        for (size_t i = 0; utf8Next(s, n, i, cp);)
            if (const MenuGlyph* g = get(cp, px)) w += g->adv;
        return (w + 63) >> 6;
    }
    const MenuGlyph* get(uint32_t cp, int px) { return glyphs_ ? glyphs_->glyph(cp, px, m_.xs) : nullptr; }
    // 上端 y、高さ h の範囲の、縦の真ん中に描く。maxW に入らなければ、cut のところを「…」にする。描いた幅を返す
    int text(const char* s, int x, int y, int h, int px, const Color& c, int maxW, Cut cut = CUT_TAIL) {
        if (maxW <= 0 || y >= clip_.y1 || y + h <= clip_.y0) return mini(measure(s, px), maxi(0, maxW));
        const bool dots = this->dots();
        if (measure(s, px) <= maxW) return run(s, strlen(s), x, y, h, px, c);
        // 頭と尻に残すバイト数を、字の切れ目で決める
        const size_t n = strlen(s);
        const int room = maxW - (dots ? px * m_.xs : ellipsis(px));
        const int headW = cut == CUT_HEAD ? 0 : cut == CUT_TAIL ? room : room * 3 / 5;
        size_t head = 0, tail = n;
        int used = 0;
        for (size_t i = 0; i < n;) {
            size_t k = i;
            const int w = charW(s, n, k, px);
            if (used + w > headW * 64) break;
            used += w;
            head = i = k;
        }
        if (cut != CUT_TAIL) {
            int left = room * 64 - used;
            while (tail > head) {
                size_t k = tail - 1;
                while (k > head && ((uint8_t)s[k] & 0xc0) == 0x80) k--;
                size_t t = k;
                const int w = charW(s, n, t, px);
                if (w > left) break;
                left -= w;
                tail = k;
            }
        }
        int w = run(s, head, x, y, h, px, c);
        w += run("\xe2\x80\xa6", 3, x + w, y, h, px, c);
        return w + run(s + tail, n - tail, x + w, y, h, px, c);
    }
    int ellipsis(int px) {
        const MenuGlyph* g = get(0x2026, px);
        return g ? (g->adv + 63) >> 6 : 0;
    }
    // s[i] の 1 字の幅 (1/64 画素)。i を進める
    int charW(const char* s, size_t n, size_t& i, int px) {
        uint32_t cp;
        const size_t from = i;
        if (!utf8Next(s, n, i, cp)) return 0;
        if (dots()) {
            char one[5] = {};
            memcpy(one, s + from, mini((int)(i - from), 4));
            uint16_t cells[4];
            return layoutLine(one, cells, 4) * 8 * (px / 16) * m_.xs * 64;
        }
        const MenuGlyph* g = get(cp, px);
        return g ? g->adv : 0;
    }
    int run(const char* s, size_t n, int x, int y, int h, int px, const Color& c) {
        if (dots()) {
            char buf[Menu::LINE_BYTES];
            if (n >= sizeof buf) n = sizeof buf - 1;
            memcpy(buf, s, n);
            buf[n] = 0;
            uint16_t cells[MAX_CELLS];
            const int k = layoutLine(buf, cells, MAX_CELLS), sc = px / 16;
            dotCells(cells, k, x, y + (h - 16 * sc) / 2, sc, c);
            return k * 8 * sc * m_.xs;
        }
        const int base = y + h / 2 + px * 23 / 64;
        int pen = 0;
        uint32_t cp;
        for (size_t i = 0; i < n && utf8Next(s, n, i, cp);) {
            const MenuGlyph* g = get(cp, px);
            if (!g) continue;
            if (g->a) blit(*g, x + ((pen + 32) >> 6) + g->x0, base + g->y0, c);
            pen += g->adv;
        }
        return (pen + 63) >> 6;
    }
    // 升目の字を、横だけ xs 倍できる形で描く (xs が 1 なら text_cells.h の drawCells() と同じ絵)
    void dotCells(const uint16_t* cells, int n, int x, int y, int s, const Color& c) {
        for (int k = 0; k < n; k++) {
            if (cells[k] == MSG_CELL_RIGHT || cells[k] == ' ') continue;
            const bool wide = k + 1 < n && cells[k + 1] == MSG_CELL_RIGHT;
            uint32_t bits[16 * 16] = {};
            drawCells(bits, 16, 16, 16, 0, 0, cells + k, wide ? 2 : 1, 1, 1, cgrom_, cgromSize_);
            for (int j = 0; j < 16 * s; j++) {
                const int py = y + j;
                if (py < clip_.y0 || py >= clip_.y1) continue;
                const uint32_t* b = bits + (j / s) * 16;
                for (int i = 0; i < (wide ? 16 : 8);) {
                    if (!b[i]) {
                        i++;
                        continue;
                    }
                    int e = i;
                    while (e < 16 && b[e]) e++;
                    span(x + (k * 8 + i) * s * m_.xs, x + (k * 8 + e) * s * m_.xs, py, c);
                    i = e;
                }
            }
        }
    }

    // ---- 部品 ----
    static MenuIcon titleIcon(const Menu::View& v) {
        if (v.page == Menu::PROFILES && v.kind != Menu::View::PROMPT) return MenuIcon::POWER;
        if (v.kind == Menu::View::FILES)
            return v.fileKind == (int)MenuFileKind::FLOPPY ? MenuIcon::FLOPPY : v.fileKind == (int)MenuFileKind::CDROM ? MenuIcon::DISC : MenuIcon::DRIVE;
        if (v.kind == Menu::View::PROMPT) return MenuIcon::NONE;
        switch (v.page) {
        case Menu::DISPLAY: return MenuIcon::MONITOR;
        case Menu::JOYSTICK: return MenuIcon::JOYSTICK;
        case Menu::SYSTEM: return MenuIcon::CPU;
        case Menu::DISKS: return MenuIcon::DRIVE;
        case Menu::STATE: return MenuIcon::SLOT;
        case Menu::SOUND: return MenuIcon::SOUND;
        case Menu::BOARDS: return MenuIcon::BOARD;
        case Menu::MIXER: return MenuIcon::MIXER;
        case Menu::WIFI: return MenuIcon::WIFI;
        case Menu::BLUETOOTH: return MenuIcon::BLUETOOTH;
        case Menu::WRITE: return MenuIcon::FLOPPY;
        case Menu::PROFILE_ASK: return MenuIcon::POWER;
        case Menu::SAVE_TO: case Menu::SAVE_NAME: case Menu::SAVE_ASK: return MenuIcon::CHECK;
        default: return MenuIcon::NONE;
        }
    }
    // 1 行。行だけを描き直しても隣が欠けないよう、行の高さの外には描かない (ドットの字は行と同じ高さなので、すき間を空けない)
    void row(const R& r, int x, int y, int w) {
        const int xs = m_.xs, h = dots() ? m_.rowH : m_.rowH - maxi(1, m_.rowH / 14);
        if (r.kind == R::INPUT) return input(r, x, y, w, h);
        if (r.kind == R::KEYS || r.kind == R::BUTTONS) return keys(r, x, y, w, h);
        if (r.selected) box(x, y, w, h, dots() ? 0 : h / 4, dots() ? Color{0x2050b0, 256} : kSelected);
        const Color& fg = r.dim ? kDim : r.selected ? kWhite : kText;
        int lx = x + m_.pad * xs, right = x + w - m_.pad * xs;
        // Restart で反映する変更は、名前の左に橙の「*」
        const int star = m_.px * xs / 2;
        if (r.changed) text("*", lx - (dots() ? m_.pad * xs * 2 / 3 : m_.pad * xs / 2), y, h, m_.px, kNote, star * 2);
        lx += star;
        const MenuIcon id = r.kind == R::ITEM ? menuIconFor(r.item)
                            : r.kind == R::SPECIAL ? (strcmp(r.label, "Eject") == 0 ? MenuIcon::EJECT : MenuIcon::CLOSE)
                            : r.kind == R::UP ? MenuIcon::UP
                            : r.kind == R::FOLDER ? MenuIcon::FOLDER
                            : r.kind == R::FILE ? MenuIcon::FILE : MenuIcon::NONE;
        if (id != MenuIcon::NONE && !dots()) {
            icon(id, lx, y + (h - m_.icon) / 2, r.dim ? kDim : r.selected ? kWhite : kIcon);
            lx += (m_.icon + m_.px / 2) * xs;
        }
        char label[Menu::LINE_BYTES];
        copyString(label, sizeof label, r.label);
        const char* name = label;
        const char* val = r.value;
        if (r.kind == R::NOTE) {
            // 文字の行のままのページ: 頭の空白を取り、2 つ以上の空白で名前と値に分ける
            while (*name == ' ') name++;
            if (char* sp = strstr(label + (name - label), "  ")) {
                *sp++ = 0;
                while (*sp == ' ') sp++;
                val = sp;
            }
        }
        const size_t n = strlen(label);
        if (r.kind == R::FOLDER && n > 1 && !dots()) label[n - 1] = 0; // フォルダの最後の「/」は、絵で分かる
        if ((r.kind == R::ITEM && menuOpensPage(r.item)) || r.kind == R::FOLDER || r.kind == R::UP) {
            if (dots()) {
                right -= m_.px / 2 * xs;
                text(">", right, y, h, m_.px, kDim, m_.px / 2 * xs);
                right -= m_.px / 2 * xs;
            } else {
                icon(MenuIcon::CHEVRON, right - m_.icon * xs + m_.pad * xs / 2, y + (h - m_.icon) / 2, kDim);
                right -= m_.icon * xs;
            }
        }
        // 選んでいる行で ←→ が使えるなら、値を「<」「>」ではさむ
        char arrows[Menu::LINE_BYTES + 8];
        // 棒とスイッチは、値の字ではなく項目で決める (「[」で始まるファイル名や、「on」という SSID がある)
        const bool volume = r.kind == R::ITEM && Menu::isVolume(r.item);
        const bool onOff = !dots() && r.kind != R::FILE && (strcmp(val, "on") == 0 || strcmp(val, "off") == 0) &&
                           (r.kind != R::NOTE || strcmp(name, "Wi-Fi") == 0 || strcmp(name, "*Wi-Fi") == 0 || strcmp(name, "Bluetooth") == 0 ||
                            strcmp(name, "*Bluetooth") == 0);
        if (r.adjustable && val[0] && !volume && !onOff) {
            MenuText t(arrows, sizeof arrows);
            t.add(r.selected ? "< " : "  ").add(val).add(r.selected ? " >" : "  ");
            // 幅が足りなければ「<」「>」を省き、値を出す
            if (measure(name, m_.px) + m_.px * xs + measure(arrows, m_.px) <= right - lx) val = arrows;
        }
        if (onOff) {
            right -= toggle(right, y, h, val[1] == 'n') + m_.px * xs / 2;
        } else if (volume) {
            right -= slider(val, right, y, h, r.selected, right - lx - measure(name, m_.px)) + m_.px * xs / 2;
        } else if (val[0]) {
            const int room = right - lx, nameW = mini(measure(name, m_.px), room * 3 / 4);
            const int maxW = room - nameW - m_.px * xs;
            const int vw = mini(measure(val, m_.px), maxW);
            // ファイルの名前は、後ろの (2) や拡張子が分かるように、真ん中を省く
            text(val, right - vw, y, h, m_.px, r.selected && !r.dim ? kWhite : kDim, maxW, menuOpensPage(r.item) ? CUT_MIDDLE : CUT_TAIL);
            right -= vw + m_.px * xs / 2;
        }
        text(name, lx, y, h, m_.px, fg, right - lx, r.kind == R::FILE || r.kind == R::FOLDER ? CUT_MIDDLE : CUT_TAIL);
    }
    // 打っている字: 名前、枠、字、カーソルの縦の棒
    void input(const R& r, int x, int y, int w, int h) {
        const int xs = m_.xs, lx = x + m_.pad * xs + m_.px * xs / 2, fx = lx + m_.px * xs * 4, right = x + w - m_.pad * xs;
        text(r.label, lx, y, h, m_.px, kText, fx - lx);
        if (r.item == 0) {
            text(r.value, fx + m_.px * xs / 2, y, h, m_.px, kDim, right - fx - m_.px * xs / 2);
            return;
        }
        box(fx, y, right - fx, h, dots() ? 0 : h / 4, kKey);
        const int tx = fx + m_.px * xs / 2, cw = maxi(1, m_.px / 10) * xs, room = right - m_.px * xs / 2 - tx - 2 * cw;
        const int tw = text(r.value, tx, y, h, m_.px, kWhite, room, CUT_HEAD);
        box(tx + tw + cw, y + (h - m_.px) / 2, cw, m_.px, 0, kOn);
    }
    // 字の一覧の 1 行 (KEYS は 13 列にそろえ、BUTTONS は言葉の数で分ける)。選んでいる所に枠を敷く
    void keys(const R& r, int x, int y, int w, int h) {
        const bool words = r.kind == R::BUTTONS;
        int n = 13;
        if (words) {
            n = 1;
            for (const char* p = r.label; *p; p++) n += *p == '|';
        }
        const char* p = r.label;
        for (int i = 0; i < n && *p; i++) {
            char one[Menu::LINE_BYTES];
            size_t k = 0;
            do one[k++] = *p++;
            while (words && *p && *p != '|');
            if (*p == '|') p++;
            one[k] = 0;
            const int x0 = x + w * i / n, x1 = x + w * (i + 1) / n, gap = words ? m_.pad * m_.xs / 2 : 0;
            const bool sel = r.selected && r.item == i;
            if (sel) box(x0 + gap, y, x1 - x0 - 2 * gap, h, dots() ? 0 : h / 4, dots() ? Color{0x2050b0, 256} : Color{0x3385ff, 200});
            else if (words) box(x0 + gap, y, x1 - x0 - 2 * gap, h, dots() ? 0 : h / 4, kTrack);
            const int tw = mini(measure(one, m_.px), x1 - x0);
            text(one, x0 + (x1 - x0 - tw) / 2, y, h, m_.px, sel ? kWhite : kText, x1 - x0);
        }
    }
    // on / off のスイッチ (SMOOTH だけ)。右端が right。幅を返す
    int toggle(int right, int y, int h, bool on) {
        const int xs = m_.xs;
        const int hh = (m_.px * 17 / 16) & ~1, w = hh * 9 / 5 * xs, x = right - w, ty = y + (h - hh) / 2, k = maxi(1, hh / 8);
        box(x, ty, w, hh, hh / 2, on ? kOn : kOff);
        const int d = hh - 2 * k;
        box(on ? right - (k + d) * xs : x + k * xs, ty + k, d * xs, d, d / 2, kWhite);
        return w;
    }
    // ミキサーの「[####....]   0 dB  53%」を、棒と字にする。幅を返す。room (名前の右の空き) に入らなければ、棒、「%」の順に省く
    int slider(const char* val, int right, int y, int h, bool sel, int room) {
        int on = 0, n = 0;
        const char* p = val + 1;
        for (; *p && *p != ']'; p++) n++, on += *p == '#';
        if (*p) p++;
        while (*p == ' ') p++;
        const int tw = m_.px * 11 / 2 * m_.xs, bw = m_.px * (dots() ? 5 : 7) * m_.xs, bh = maxi(2, m_.px / 4), gap = m_.px * m_.xs / 2;
        if (tw + gap + bw + gap > room) {
            char db[Menu::LINE_BYTES];
            copyString(db, sizeof db, p);
            if (measure(db, m_.px) + gap > room)
                if (char* e = strstr(db, " dB")) e[3] = 0;
            const int w = measure(db, m_.px);
            return text(db, right - w, y, h, m_.px, sel ? kWhite : kDim, w);
        }
        text(p, right - tw, y, h, m_.px, sel ? kWhite : kDim, tw);
        const int bx = right - tw - gap - bw, by = y + (h - bh) / 2, r = dots() ? 0 : bh / 2;
        box(bx, by, bw, bh, r, kOff);
        if (on > 0 && n > 0) box(bx, by, bw * on / n, bh, r, kOn);
        return tw + bw + gap;
    }
    // 操作の案内。キーの絵 (角丸の枠に字か矢印) と説明
    void hints(const Menu::View& v, int x, int y, int h, int right) {
        const bool items = v.kind == Menu::View::ITEMS, name = v.kind == Menu::View::NAME;
        // キーの名前は、最後に使った機器に合わせる
        const bool cross = v.guide == MENU_GUIDE_PAD_SONY_CROSS;
        const char* ok = v.guide == MENU_GUIDE_PAD ? "A" : v.guide == MENU_GUIDE_PAD_SONY ? "\xe2\x97\x8b" : cross ? "\xc3\x97" : "Enter"; // ○、×
        const char* back = v.guide == MENU_GUIDE_PAD ? "B" : v.guide == MENU_GUIDE_PAD_SONY ? "\xc3\x97" : cross ? "\xe2\x97\x8b" : "Esc";  // ×、○
        const char* esc = items && v.page == Menu::MAIN ? "Close" : "Back";
        const bool letters = v.kind == Menu::View::FILES && v.guide == MENU_GUIDE_KEYBOARD;
        // 幅が足りなければ、「Select」から省く
        int w = capW(nullptr, MenuIcon::UPDOWN, "Select") + capW(ok, MenuIcon::NONE, "OK") + capW(back, MenuIcon::NONE, esc);
        if (items) w += capW(nullptr, MenuIcon::LEFTRIGHT, "Change");
        if (letters) w += capW("A-Z", MenuIcon::NONE, "Jump");
        if (name) w += capW(nullptr, MenuIcon::LEFTRIGHT, "Select") - capW(nullptr, MenuIcon::UPDOWN, "Select") + keyW(nullptr, MenuIcon::UPDOWN) + m_.small * m_.xs / 3;
        if (name) {
            // 上下左右で選ぶ
            if (x + w - capGap() <= right) x = keycap(nullptr, MenuIcon::UPDOWN, "", x, y, h) - capGap(), x = keycap(nullptr, MenuIcon::LEFTRIGHT, "Select", x, y, h);
        } else if (x + w - capGap() <= right) {
            x = keycap(nullptr, MenuIcon::UPDOWN, "Select", x, y, h);
        }
        if (items) x = keycap(nullptr, MenuIcon::LEFTRIGHT, "Change", x, y, h);
        if (letters) x = keycap("A-Z", MenuIcon::NONE, "Jump", x, y, h);
        x = keycap(ok, MenuIcon::NONE, "OK", x, y, h);
        keycap(back, MenuIcon::NONE, esc, x, y, h);
    }
    int capGap() const { return m_.small * m_.xs * (dots() ? 3 : 5) / 4; }
    int keyW(const char* key, MenuIcon arrows) {
        return key ? measure(key, m_.small) + 2 * (m_.small * m_.xs / 4) : m_.small * m_.xs * (arrows == MenuIcon::UPDOWN ? 9 : 11) / 6;
    }
    int capW(const char* key, MenuIcon arrows, const char* what) {
        return keyW(key, arrows) + m_.small * m_.xs / 3 + measure(what, m_.small) + capGap();
    }
    int keycap(const char* key, MenuIcon arrows, const char* what, int x, int y, int h) {
        const int xs = m_.xs, kw = keyW(key, arrows), ww = measure(what, m_.small), wx = x + kw + m_.small * xs / 3;
        const int kh = dots() ? m_.small : m_.small * 5 / 4, ky = y + (h - kh) / 2;
        box(x, ky, kw, kh, dots() ? 0 : m_.small / 4, kKey);
        if (key) text(key, x + m_.small * xs / 4, y, h, m_.small, kText, kw);
        else arrowPair(arrows == MenuIcon::UPDOWN, x + kw / 2, y + h / 2);
        text(what, wx, y, h, m_.small, kDim, ww);
        return wx + ww + capGap();
    }
    // 上下か左右の三角を 2 つ (中心 cx, cy)
    void arrowPair(bool vertical, int cx, int cy) {
        const int n = maxi(3, m_.small / 4), xs = m_.xs, g = n;
        for (int side = 0; side < 2; side++)
            for (int i = 0; i < n; i++) {
                const Color& c = kText;
                if (vertical) {
                    // 三角を横に 2 つ並べる: 上向きと下向き
                    const int x = cx + (side ? g + 1 : -g - 1) * xs, yy = cy - n / 2 + (side ? n - 1 - i : i);
                    if (yy >= clip_.y0 && yy < clip_.y1) span(x - i * xs, x + (i + 1) * xs, yy, c);
                } else {
                    for (int j = -i; j <= i; j++) {
                        const int x = side ? cx + (g + n - 1 - i) * xs : cx - (g + n - i) * xs, yy = cy + j;
                        if (yy >= clip_.y0 && yy < clip_.y1) span(x, x + xs, yy, c);
                    }
                }
            }
    }

    static constexpr int MAX_CELLS = Menu::LINE_BYTES;
    // 前に描いたもの (movedRects() が比べる)
    struct Last {
        bool valid;
        int w, h;
        MenuLook look;
        int sel;
        uint32_t hash;
    };
    Last last_ = {false, 0, 0, MenuLook::SMOOTH, -1, 0};
    MenuLook look_;
    int scroll_ = 0;
    Metrics m_;
    uint32_t* px_ = nullptr;
    int pitch_ = 0;
    uint32_t opaque_ = 0;
    MenuGlyphs* glyphs_ = nullptr;
    const uint8_t* cgrom_ = nullptr;
    size_t cgromSize_ = 0;
    Rect clip_ = {0, 0, 0, 0};
};

} // namespace platform
