// 設定メニューの画面 (#651) を、本物のメニューのデータ (platform/menu.h) で PNG に書き出す。
//   使い方: tools/menu_mock/run.sh OUT_DIR [CGROM.DAT]
//   menu_shots CGROM.DAT OUT_DIR   画像を書く (CGROM.DAT は "-" なら使わない)
//   menu_shots pages               ページごとの項目の表 (Markdown) を出す
//   menu_shots keys                よくする操作のキーの数の表を出す
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <zlib.h>

#include <functional>
#include <string>
#include <vector>

#include "mock_host.h"
#include "platform/menu_glyphs.h"

using namespace mock;
namespace mk = platform::menu_key;

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> p;
    Image() {}
    Image(int w_, int h_, uint32_t c = 0) : w(w_), h(h_), p((size_t)w_ * h_, c) {}
    uint32_t& at(int x, int y) { return p[(size_t)y * w + x]; }
};

void writePng(const std::string& path, const Image& im) {
    std::vector<uint8_t> raw, out((size_t)im.w * im.h * 3 + im.h + 100000);
    raw.reserve(((size_t)im.w * 3 + 1) * im.h);
    for (int y = 0; y < im.h; y++) {
        raw.push_back(0);
        for (int x = 0; x < im.w; x++) {
            const uint32_t c = im.p[(size_t)y * im.w + x];
            raw.push_back((uint8_t)(c >> 16)), raw.push_back((uint8_t)(c >> 8)), raw.push_back((uint8_t)c);
        }
    }
    uLongf n = compressBound(raw.size());
    out.resize(n);
    compress2(out.data(), &n, raw.data(), raw.size(), 6);
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) {
        perror(path.c_str());
        exit(1);
    }
    auto be = [](uint8_t* b, uint32_t v) { b[0] = (uint8_t)(v >> 24), b[1] = (uint8_t)(v >> 16), b[2] = (uint8_t)(v >> 8), b[3] = (uint8_t)v; };
    auto chunk = [&](const char* tag, const uint8_t* d, size_t len) {
        uint8_t b[8];
        be(b, (uint32_t)len), memcpy(b + 4, tag, 4);
        fwrite(b, 1, 8, f);
        fwrite(d, 1, len, f);
        uLong c = crc32(0, b + 4, 4);
        if (len) c = crc32(c, d, (uInt)len);
        be(b, (uint32_t)c);
        fwrite(b, 1, 4, f);
    };
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t hd[13] = {};
    be(hd, (uint32_t)im.w), be(hd + 4, (uint32_t)im.h), hd[8] = 8, hd[9] = 2;
    chunk("IHDR", hd, 13), chunk("IDAT", out.data(), n), chunk("IEND", nullptr, 0);
    fclose(f);
    printf("%s (%dx%d)\n", path.c_str(), im.w, im.h);
}

// 作り物の画面を、4:3 の枠で表示の真ん中に置く (横に細長い画素なら、その分だけ横に伸ばす)
Image background(int w, int h) {
    static std::vector<uint32_t> src;
    if (src.empty()) src.resize(768 * 512), fakeScreen(src.data());
    Image im(w, h);
    const int xs = w * 2 >= h * 5 ? 2 : 1;
    int bw = h * 4 / 3 * xs, bh = h;
    if (bw > w) bw = w, bh = w * 3 / 4 / xs;
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) im.at((w - bw) / 2 + x, (h - bh) / 2 + y) = src[(size_t)(y * 512 / bh) * 768 + x * 768 / bw];
    return im;
}

enum Shot { FIRST, SYSTEM, FILES, CHANGED, PROMPT, DISKS, STATE, SOUND, DISPLAY, MIXER, WIFI, BOARDS, CLOCK, WRITE, WIFI_DELETE, PROFILES, PROFILE_ASK, SAVE_TO, SAVE_NAME, SAVE_NAME_PAD, SAVE_NAME_JA, SAVE_ASK, SAVED, SWITCH_CHANGED };
void go(Menu& m, Shot shot, bool classic) {
    m.open(settings(), settings());
    switch (shot) {
    case FIRST: break;
    case SYSTEM:
        if (classic) moveTo(m, "CPU");
        else enter(m, "System");
        break;
    case FILES:
        enter(m, "FD1");
        m.key(mk::DOWN), m.key(mk::DOWN); // 長い名前の行
        break;
    case CHANGED:
    case PROMPT:
        if (!classic) enter(m, "System");
        moveTo(m, "RAM"), m.key(mk::RIGHT);
        if (!classic) m.key(mk::ESC);
        if (shot == PROMPT) m.key(mk::ESC);
        break;
    case DISKS: enter(m, "Disks / SCSI"); break;
    case STATE: enter(m, "State"); break;
    case SOUND: enter(m, "Sound"); break;
    case DISPLAY: enter(m, "Display"); break;
    case MIXER: enter(m, "Sound"), enter(m, "Sound mixer"); break;
    case WIFI: enter(m, "System"), enter(m, "Wi-Fi"); break;
    case WIFI_DELETE: enter(m, "System"), enter(m, "Wi-Fi"), enter(m, "Saved networks"), m.key(mk::ENTER), enter(m, "Delete"); break;
    case PROFILES: enter(m, "System"), enter(m, "Boot profile"); break;
    case PROFILE_ASK: enter(m, "System"), enter(m, "Boot profile"), enter(m, "human"); break;
    case SAVE_TO: enter(m, "Save settings"); break;
    case SAVE_NAME_JA:
    case SAVE_NAME: enter(m, "Save settings"), enter(m, "Save as new"); break;
    case SAVE_NAME_PAD: // パッドで 1 字消して、字の一覧から選んでいるところ
        enter(m, "Save settings"), enter(m, "Save as new");
        m.key(mk::LEFT), m.key(mk::ENTER), m.key(mk::UP), m.key(mk::UP), m.key(mk::RIGHT);
        break;
    case SAVE_ASK:
        enter(m, "Save settings"), enter(m, "Save as new");
        while (m.newProfileName()[0]) m.key(mk::BACKSPACE);
        for (const uint8_t u : {0x0b, 0x18, 0x10, 0x04, 0x11}) m.key(u); // human
        m.key(mk::ENTER);
        break;
    case SWITCH_CHANGED: enter(m, "System"), moveTo(m, "RAM"), m.key(mk::RIGHT), enter(m, "Boot profile"), enter(m, "human"); break;
    case SAVED: enter(m, "Save settings"), enter(m, "Save as new"), m.key(mk::ENTER); break;
    case BOARDS: enter(m, "System"), enter(m, "Boards"); break;
    case CLOCK: enter(m, "System"), moveTo(m, "Clock"); break;
    case WRITE: enter(m, "Disks / SCSI"), enter(m, "Write XDF"), moveTo(m, "HUMAN302.XDF"), m.key(mk::DOWN), m.key(mk::DOWN), m.key(mk::DOWN), m.key(mk::DOWN), m.key(mk::DOWN), m.key(mk::ENTER); break;
    }
}

std::vector<uint8_t> g_cgrom;

std::vector<uint8_t> readFile(const char* path) {
    std::vector<uint8_t> d;
    if (FILE* f = fopen(path, "rb")) {
        uint8_t b[65536];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) d.insert(d.end(), b, b + n);
        fclose(f);
    }
    return d;
}

// paged が false なら前のメニュー
Image shoot(bool paged, Shot shot, int w, int h, MenuGlyphCache& glyphs, MenuGuide guide = MENU_GUIDE_KEYBOARD, bool dots = false) {
    static Menu::View view;
    Host host;
    host.all = shot == WRITE;
    host.layout = paged ? MENU_LAYOUT_PAGES : MENU_LAYOUT_CLASSIC;
    host.guide = shot == SAVE_NAME_PAD ? MENU_GUIDE_PAD : guide;
    if (shot >= SAVE_TO) {
        copyString(host.fd[0], sizeof host.fd[0], shot == SAVE_NAME_JA ? "games/冒険の旅 ディスク1.xdf" : "games/Action RPG 冒険の旅 (Disk 1).xdf");
        copyString(host.fd[1], sizeof host.fd[1], shot == SAVE_NAME_JA ? "games/冒険の旅 ディスク2.xdf" : "games/Action RPG 冒険の旅 (Disk 2).xdf");
    }
    Menu m(host);
    go(m, shot, !paged);
    Image im = background(w, h);
    if (!paged) {
        m.draw(im.p.data(), w, w, h, 0, g_cgrom.data(), g_cgrom.size());
        return im;
    }
    m.buildView(view);
    MenuPainter painter(menuLookFor(w, h, glyphs.ready() && !dots));
    painter.draw(im.p.data(), w, w, h, view, &glyphs, 0, g_cgrom.data(), g_cgrom.size());
    return im;
}

// 面積の平均で 1/n にする
Image shrink(const Image& s, int n) {
    Image d(s.w / n, s.h / n);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) {
            unsigned r = 0, g = 0, b = 0;
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    const uint32_t c = s.p[(size_t)(y * n + j) * s.w + x * n + i];
                    r += c >> 16 & 255, g += c >> 8 & 255, b += c & 255;
                }
            d.at(x, y) = (r / (n * n)) << 16 | (g / (n * n)) << 8 | b / (n * n);
        }
    return d;
}
Image stretch(const Image& s, int kx, int ky) {
    Image d(s.w * kx, s.h * ky);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) d.at(x, y) = s.p[(size_t)(y / ky) * s.w + x / kx];
    return d;
}
void paste(Image& d, const Image& s, int x, int y) {
    for (int j = 0; j < s.h && y + j < d.h; j++)
        for (int i = 0; i < s.w && x + i < d.w; i++) d.at(x + i, y + j) = s.p[(size_t)j * s.w + i];
}
void label(Image& d, MenuGlyphCache& g, const char* s, int x, int base, int px, uint32_t c = 0xffffff) {
    uint32_t cp;
    int pen = 0;
    for (size_t i = 0, n = strlen(s); utf8Next(s, n, i, cp);) {
        const MenuGlyph* e = g.glyph(cp, px, 1);
        if (!e) return;
        for (int j = 0; j < e->h; j++)
            for (int k = 0; k < e->w; k++) {
                const int X = x + pen / 64 + e->x0 + k, Y = base + e->y0 + j;
                if (X < 0 || Y < 0 || X >= d.w || Y >= d.h) continue;
                uint32_t& t = d.at(X, Y);
                const unsigned a = e->a[j * e->w + k];
                uint32_t o = 0;
                for (int sh = 0; sh < 24; sh += 8) o |= (((t >> sh & 255) * (255 - a) + (c >> sh & 255) * a) / 255) << sh;
                t = o;
            }
        pen += e->adv;
    }
}

int shots(const char* cgrom, const std::string& out) {
    if (strcmp(cgrom, "-") != 0) g_cgrom = readFile(cgrom);
    static MenuGlyphCache g;
    g.init(malloc(MenuGlyphCache::BYTES));
    g.setCgrom(g_cgrom.data(), g_cgrom.size());
    mkdir(out.c_str(), 0755);
    static const struct {
        Shot shot;
        const char *file, *title;
    } kShots[] = {{FIRST, "1-first", "最初のページ"},   {SYSTEM, "2-system", "System"},     {FILES, "3-files", "ファイル一覧"},
                  {CHANGED, "4-changed", "変更あり"},   {PROMPT, "5-prompt", "閉じる前の確かめ"}, {DISKS, "6-disks", "Disks / SCSI"},
                  {STATE, "7-state", "State"},           {SOUND, "8-sound", "Sound"},         {DISPLAY, "9-display", "Display"},
                  {MIXER, "10-mixer", "Sound mixer"},    {WIFI, "11-wifi", "Wi-Fi"},          {BOARDS, "12-boards", "Boards"},    {WRITE, "13-write", "Write XDF"},
                  {WIFI_DELETE, "14-wifi-delete", "Wi-Fi の設定を消す確かめ"},
                  {PROFILES, "15-profiles", "起動の組み合わせ"}, {PROFILE_ASK, "16-profile-ask", "組み合わせを替える確かめ"},
                  {SAVE_TO, "17-save-to", "設定の保存先"}, {SAVE_NAME, "18-save-name", "新しい組み合わせの名前"},
                  {SAVE_NAME_PAD, "19-save-name-pad", "名前をパッドで直す"}, {SAVE_NAME_JA, "20-save-name-ja", "ファイル名が日本語だけのとき"},
                  {SAVE_ASK, "21-save-ask", "同じ名前があるとき"}, {SAVED, "22-saved", "保存したあと"},
                  {SWITCH_CHANGED, "23-profile-ask-changed", "保存していない変更があるときに組み合わせを替える確かめ"}};
    static const struct {
        int w, h;
    } kSizes[] = {{1920, 1080}, {1280, 720}, {960, 540}, {1920, 540}, {768, 512}, {640, 480}, {640, 240}, {320, 240}};
    for (const auto& z : kSizes)
        for (const auto& s : kShots) {
            char name[96];
            snprintf(name, sizeof name, "/%dx%d-%s.png", z.w, z.h, s.file);
            writePng(out + name, shoot(true, s.shot, z.w, z.h, g));
        }

    // 前のメニューと並べる
    Image sheet(4 * 960 + 5 * 24, 2 * 588 + 24, 0x2a2d34);
    for (int s = 0; s < 4; s++)
        for (int c = 0; c < 2; c++) {
            const int x = 24 + s * 984, y = c * 588;
            label(sheet, g, (std::string(c ? "after: " : "before: ") + kShots[s].file).c_str(), x, y + 34, 26);
            paste(sheet, shrink(shoot(c, kShots[s].shot, 1920, 1080, g), 2), x, y + 48);
        }
    writePng(out + "/compare.png", sheet);

    // 小さい出力。240 本は、表示の形 (4:3) に伸ばして見せる
    static const struct {
        int w, h, kx, ky;
        const char* title;
    } kSmall[] = {{768, 512, 1, 1, "768x512"}, {640, 480, 1, 1, "640x480"}, {640, 240, 1, 2, "640x240 (x1, x2)"}, {320, 240, 2, 2, "320x240 (x2, x2)"}};
    Image t(4 * 788 + 20, 3 * 560 + 10, 0x2a2d34);
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 3; r++) {
            const auto& z = kSmall[c];
            const int x = 20 + c * 788, y = r * 560;
            label(t, g, z.title, x, y + 28, 22);
            paste(t, stretch(shoot(true, kShots[r == 2 ? 3 : r * 2].shot, z.w, z.h, g), z.kx, z.ky), x, y + 40);
        }
    writePng(out + "/small.png", t);

    // 縦が 400〜512 本の出力: なめらかな字 (左) と、ドットの字だけ (右)
    Image k(2 * 788 + 20, 6 * 560 + 10, 0x2a2d34);
    for (int r = 0; r < 6; r++)
        for (int c = 0; c < 2; c++) {
            const auto& z = kSmall[r / 3];
            const int x = 20 + c * 788, y = r * 560;
            label(k, g, (std::string(z.title) + (c ? "  dots" : "  smooth")).c_str(), x, y + 28, 22);
            paste(k, shoot(true, kShots[r % 3 == 2 ? 3 : r % 3 * 2].shot, z.w, z.h, g, MENU_GUIDE_KEYBOARD, c), x, y + 40);
        }
    writePng(out + "/look480.png", k);

    // 選んだ行の説明と「< >」、パッドのキーの案内
    static const struct {
        Shot shot;
        MenuGuide guide;
    } kUse[] = {{CLOCK, MENU_GUIDE_KEYBOARD}, {STATE, MENU_GUIDE_PAD}, {FILES, MENU_GUIDE_PAD_SONY}};
    Image u(3 * 792 + 24, 560, 0x2a2d34);
    for (int i = 0; i < 3; i++) paste(u, shoot(true, kUse[i].shot, 768, 512, g, kUse[i].guide), 24 + i * 792, 24);
    writePng(out + "/usability.png", u);
    return 0;
}

int pages() {
    static const char* const kPageNames[] = {"最初のページ", "", "Boards", "Display", "Sound mixer", "", "", "", "", "", "Input", "System", "Disks / SCSI", "State", "Sound"};
    static Menu::View v;
    for (MenuLayout layout : {MENU_LAYOUT_CLASSIC, MENU_LAYOUT_PAGES}) {
        printf("\n## layout %d\n", (int)layout);
        for (int cpu : {68000, 68030, 68060}) {
            printf("\ncpu %d\n", cpu);
            Host host;
            host.layout = layout;
            host.all = true;
            Menu m(host);
            // 主のページから、下のページを開く項目を 1 つずつ開く
            std::function<void(int)> walk = [&](int depth) {
                m.buildView(v);
                const int page = v.page, n = v.count;
                std::string items;
                std::vector<std::string> names;
                for (int i = 0; i < n; i++) names.push_back(v.rows[i].label), items += (i ? ", " : "") + names.back();
                std::vector<int> ids;
                for (int i = 0; i < n; i++) ids.push_back(v.rows[i].item);
                printf("%*s- %s (%d): %s\n", depth * 2, "", page < 15 && kPageNames[page][0] ? kPageNames[page] : v.title, n, items.c_str());
                for (int i = 0; i < n; i++) {
                    using M = Menu;
                    const int it = ids[i];
                    if (it != M::I_BOARDS && it != M::I_DISPLAY && it != M::I_JOYSTICK && it != M::I_MIXER && !(it >= M::I_DISKS && it <= M::I_SYSTEM)) continue;
                    m.key(mk::HOME);
                    for (int k = 0; k < i; k++) m.key(mk::DOWN);
                    m.key(mk::ENTER);
                    walk(depth + 1);
                    m.key(mk::ESC);
                }
            };
            m.open(settings(cpu), settings(cpu));
            walk(0);
        }
    }
    return 0;
}

// よくする操作のキーの数を、本物のメニューを動かして数える。メニューを開くキーと閉じるキーも数える
struct Drive {
    Host host;
    Menu m{host};
    bool keyboard; // false なら矢印、決定、戻る、メニューのキーだけ (ゲームパッド)
    int n = 0;
    std::string log;

    Drive(MenuLayout layout, bool kb) : keyboard(kb) {
        host.layout = layout;
        copyString(host.fd[0], sizeof host.fd[0], "ゲームディスク (1).xdf");
    }
    void press(uint8_t u, const char* name) {
        m.key(u);
        n++;
        log += (log.empty() ? "" : " ") + std::string(name);
    }
    void open() {
        n = 1;
        log = "Menu";
        m.open(settings(), settings());
    }
    void shut() {
        if (m.isOpen()) press(mk::SCROLL_LOCK, "Menu");
    }
    // 名前の行まで、一番少ないキーで動かす
    void to(const char* label) {
        static Menu::View v;
        m.buildView(v);
        int cur = 0, want = -1;
        for (int i = 0; i < v.count; i++) {
            if (v.rows[i].selected) cur = i;
            if (strcmp(v.rows[i].label, label) == 0) want = i;
        }
        if (want < 0) {
            printf("%s がない\n", label);
            exit(1);
        }
        const int c = v.count, down = (want - cur + c) % c, up = (cur - want + c) % c;
        int best = down < up ? down : up, how = down <= up ? 0 : 1, hits = 0;
        const char ch = label[0] >= 'A' && label[0] <= 'Z' ? (char)(label[0] + 32) : label[0];
        const bool letter = ch >= 'a' && ch <= 'z' && host.layout != MENU_LAYOUT_CLASSIC && v.kind != Menu::View::PROMPT;
        if (keyboard && letter) {
            for (int k = 1; k <= c; k++) {
                const char* s = v.rows[(cur + k) % c].label;
                hits += (*s >= 'A' && *s <= 'Z' ? *s + 32 : *s) == ch;
                if ((cur + k) % c == want) break;
            }
            if (hits < best) best = hits, how = 2;
        }
        if (keyboard && v.kind != Menu::View::PROMPT) {
            if (1 + want < best) best = 1 + want, how = 3;
            if (c - want < best) best = c - want, how = 4;
        }
        if (how >= 3 && best > 0) press(how == 3 ? mk::HOME : mk::END, how == 3 ? "Home" : "End"), best--;
        const char name[2] = {(char)(ch - 32), 0};
        for (int k = 0; k < best; k++) {
            if (how == 0 || how == 3) press(mk::DOWN, "↓");
            else if (how == 1 || how == 4) press(mk::UP, "↑");
            else press((uint8_t)(0x04 + ch - 'a'), name);
        }
        m.buildView(v);
        for (int i = 0; i < v.count; i++)
            if (v.rows[i].selected && strcmp(v.rows[i].label, label) != 0) printf("%s に着かない\n", label), exit(1);
    }
    void pick(const char* label) { to(label), press(mk::ENTER, "Enter"); }
};

int keys() {
    typedef void (*Task)(Drive&, bool paged, int turn);
    static const struct {
        const char* name;
        Task run;
    } kTasks[] = {
        {"FD0 を次のディスクに替える", [](Drive& d, bool, int turn) { d.pick("FD0"), d.pick(turn ? "ゲームディスク (1).xdf" : "ゲームディスク (2).xdf"), d.shut(); }},
        {"FD0 を同じフォルダの別の名前のイメージに替える", [](Drive& d, bool, int turn) { d.pick("FD0"), d.pick(turn ? "blank.xdf" : "SAMPLE_GAME_DISK_A.DIM"), d.shut(); }},
        {"ステートを保存 (今のスロット)", [](Drive& d, bool p, int) { if (p) d.pick("State"); d.pick("Save state"), d.shut(); }},
        {"ステートを読み込む (今のスロット)", [](Drive& d, bool p, int) { if (p) d.pick("State"); d.pick("Load state"), d.shut(); }},
        {"スロットを 3 つ先に変えて保存", [](Drive& d, bool p, int turn) {
             if (p) d.pick("State");
             if (p && d.keyboard) {
                 d.press((uint8_t)(turn ? 0x23 : 0x20), turn ? "6" : "3");
             } else {
                 d.to("State slot");
                 for (int i = 0; i < 3; i++) d.press(mk::RIGHT, "→");
             }
             d.pick("Save state"), d.shut(); }},
        {"X68000 をリセット", [](Drive& d, bool, int) { d.pick("Reset"), d.shut(); }},
        {"設定ファイルを替えて再起動", [](Drive& d, bool p, int) {
             if (p) d.pick("System"), d.pick("Boot profile"), d.press(mk::DOWN, "↓"), d.press(mk::ENTER, "Enter"), d.pick("Yes, restart");
             else d.pick("Restart"), d.n += 2, d.log += " (起動の選択画面で) ↓ Enter"; }},
        {"クロックを 1 段変えて保存、再起動", [](Drive& d, bool p, int) { if (p) d.pick("System"); d.to("Clock"), d.press(mk::RIGHT, "→"), d.shut(), d.press(mk::ENTER, "Enter"); }},
        {"スキャンラインの on / off (保存しない)", [](Drive& d, bool, int) { d.pick("Display"), d.to("Scanlines"), d.press(mk::RIGHT, "→"), d.shut(), d.press(mk::DOWN, "↓"), d.press(mk::ENTER, "Enter"); }},
    };
    printf("| 操作 | 変更前 (ゲームパッド) | 変更前 (キーボード) | 変更後 (ゲームパッド) | 変更後 (キーボード) | 変更後の 2 回目 (ゲームパッド) | 変更後の 2 回目 (キーボード) |\n|---|---|---|---|---|---|---|\n");
    std::string logs;
    for (const auto& t : kTasks) {
        int n[3][2];
        for (int kb = 0; kb < 2; kb++) {
            Drive now(MENU_LAYOUT_CLASSIC, kb), next(MENU_LAYOUT_PAGES, kb);
            now.open(), t.run(now, false, 0), n[0][kb] = now.n;
            logs += std::string("- ") + t.name + (kb ? " [キーボード]" : " [パッド]") + "\n  - 今: " + now.log;
            for (int turn = 0; turn < 2; turn++) {
                next.open(), t.run(next, true, turn), n[1 + turn][kb] = next.n;
                logs += (turn ? "\n  - 新 2 回目: " : "\n  - 新: ") + next.log;
            }
            logs += "\n";
        }
        // 再起動すると覚えた行を忘れるので、再起動で終わる操作に 2 回目はない
        if (strstr(t.name, "再起動")) printf("| %s | %d | %d | %d | %d | - | - |\n", t.name, n[0][0], n[0][1], n[1][0], n[1][1]);
        else printf("| %s | %d | %d | %d | %d | %d | %d |\n", t.name, n[0][0], n[0][1], n[1][0], n[1][1], n[2][0], n[2][1]);
    }
    printf("\n%s", logs.c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "pages")) return pages();
    if (argc == 2 && !strcmp(argv[1], "keys")) return keys();
    if (argc == 3) return shots(argv[1], argv[2]);
    fprintf(stderr, "usage: %s CGROM.DAT|- OUT_DIR | pages | keys\n", argv[0]);
    return 2;
}
