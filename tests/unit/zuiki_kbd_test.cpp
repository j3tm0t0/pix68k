// ZUIKI X68000 Z のキーボード (#565) のテスト: 見分け方、usage の置き換え (X68000 のキーまで)、設定メニューの同時押し、
// Ctrl + Alt + Delete との関係、LED の Feature report のバイト列、X68000 の LED の明るさのコマンド ($54〜$57)
#include "platform/key_merge.h"
#include "platform/key_remap.h"
#include "platform/menu.h"
#include "platform/reboot_keys.h"
#include "platform/zuiki_kbd.h"
#include "test_check.h"

#include <string.h>
#include "x68k/keyboard.h"

namespace {

using platform::KeyLayout;
using platform::KeyRemap;

void testDetect() {
    printf("detect\n");
    CHECK_EQ((int)platform::detectKeyLayout(0x33dd, 0x0011, 0, 0, false), (int)KeyLayout::ZUIKI);
    CHECK_EQ((int)platform::detectKeyLayout(0x33dd, 0x0011, 0, 7, true), (int)KeyLayout::ZUIKI); // Pi 400 でも
    CHECK_EQ((int)platform::detectKeyLayout(0x33dd, 0x0012, 0, 0, false), (int)KeyLayout::STANDARD); // Z のマウス
    CHECK_EQ((int)platform::detectKeyLayout(0x33dd, 0x0013, 0, 0, false), (int)KeyLayout::STANDARD); // Z のジョイカード
    KeyLayout l = KeyLayout::STANDARD;
    bool detect = true;
    CHECK_EQ(platform::parseKeyLayout("zuiki", l, detect), 1);
    CHECK_EQ(detect, 0);
    CHECK_EQ((int)l, (int)KeyLayout::ZUIKI);
    CHECK_EQ(strcmp(platform::keyLayoutName(KeyLayout::ZUIKI), "zuiki"), 0);
}

// 1 つのレポートを書き換えて、X68000 のキーコードを並べる (修飾キーのビットも fromHid() で変える)
int x68kCodes(KeyRemap& r, uint8_t mods, const uint8_t keys[6], uint8_t codes[16]) {
    uint8_t om = 0, ok[6];
    r.apply(mods, keys, om, ok);
    int n = 0;
    for (int b = 0; b < 8; b++)
        if (om & (1u << b)) codes[n++] = x68k::Keyboard::fromHid((uint8_t)(0xe0 + b));
    for (int i = 0; i < 6; i++)
        if (ok[i]) codes[n++] = x68k::Keyboard::fromHid(ok[i]);
    return n;
}

// kani7/USBKBD2X68K の keymap_zuikey.h (公開のコード) の X68000 のキーコード。0 は表にないキー (比べない)
const uint8_t kZuikey[0x8c] = {
    0x00, 0x00, 0x00, 0x00, 0x1e, 0x2e, 0x2c, 0x20, 0x13, 0x21, 0x22, 0x23, 0x18, 0x24, 0x25, 0x26, // 00
    0x30, 0x2f, 0x19, 0x1a, 0x11, 0x14, 0x1f, 0x15, 0x17, 0x2d, 0x12, 0x2b, 0x16, 0x2a, 0x02, 0x03, // 10
    0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x1d, 0x01, 0x0f, 0x10, 0x35, 0x0c, 0x0d, 0x1b, // 20
    0x1c, 0x00, 0x29, 0x27, 0x28, 0x61, 0x31, 0x32, 0x33, 0x5d, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, // 30
    0x69, 0x6a, 0x6b, 0x6c, 0x72, 0x73, 0x5a, 0x5b, 0x5c, 0x5e, 0x36, 0x38, 0x37, 0x3a, 0x39, 0x3d, // 40
    0x3b, 0x3e, 0x3c, 0x3f, 0x40, 0x41, 0x42, 0x46, 0x4e, 0x4b, 0x4c, 0x4d, 0x47, 0x48, 0x49, 0x43, // 50
    0x44, 0x45, 0x4f, 0x51, 0x00, 0x62, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 60
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x52, // 70
    0x54, 0x53, 0x00, 0x00, 0x00, 0x50, 0x00, 0x34, 0x58, 0x0e, 0x57, 0x56,                         // 80
};
// 修飾キー 0xE0〜0xE7 (LCtrl LShift LAlt LGUI RCtrl RShift RAlt RGUI)
const uint8_t kZuikeyMods[8] = {0x71, 0x70, 0x55, 0x5f, 0x71, 0x70, 0x59, 0x60};

void testTable() {
    printf("table\n");
    KeyRemap r;
    r.setLayout(KeyLayout::ZUIKI);
    const uint8_t none[6] = {};
    uint8_t codes[16];
    for (int u = 4; u < 0x8c; u++) {
        if (kZuikey[u] == 0) continue;
        const uint8_t keys[6] = {(uint8_t)u, 0, 0, 0, 0, 0};
        const int n = x68kCodes(r, 0, keys, codes);
        if (n != 1 || codes[0] != kZuikey[u]) printf("  usage %02x\n", u);
        CHECK_EQ(n, 1);
        CHECK_EQ(codes[0], kZuikey[u]);
        CHECK_EQ(x68kCodes(r, 0, none, codes), 0);
    }
    for (int b = 0; b < 8; b++) {
        const int n = x68kCodes(r, (uint8_t)(1u << b), none, codes);
        CHECK_EQ(n, 1);
        CHECK_EQ(codes[0], kZuikeyMods[b]);
        // キーの並びの usage 0xE0〜0xE7 で来ても同じ
        const uint8_t keys[6] = {(uint8_t)(0xe0 + b), 0, 0, 0, 0, 0};
        if (b == 3 || b == 7) {
            CHECK_EQ(x68kCodes(r, 0, keys, codes), 1);
            CHECK_EQ(codes[0], kZuikeyMods[b]);
        }
        x68kCodes(r, 0, none, codes);
    }
    // 修飾キーのビットとほかのキーを一緒に: 左 GUI (ひらがな) + SHIFT + A
    const uint8_t a[6] = {0x04, 0, 0, 0, 0, 0};
    uint8_t om = 0, ok[6];
    r.apply(0x0a, a, om, ok);
    CHECK_EQ(om, 0x02);
    CHECK_EQ(ok[0], 0x04);
    CHECK_EQ(ok[1], platform::ZUIKI_LEFT_GUI_TO);
    // 6 つのキー + GUI は 6 つを超える。apply() (6 つの欄) では ErrorRollOver、applyAll() では全部並べる
    const uint8_t six[6] = {0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    r.apply(0x80, six, om, ok);
    for (int i = 0; i < 6; i++) CHECK_EQ(ok[i], 0x01);
    {
        uint8_t all[KeyRemap::MAX_OUT];
        CHECK_EQ(r.applyAll(0x88, six, om, all), 8);
        CHECK_EQ(om, 0);
        CHECK_EQ(all[6], platform::ZUIKI_LEFT_GUI_TO);
        CHECK_EQ(all[7], platform::ZUIKI_RIGHT_GUI_TO);
        // 6 つのキーと左右の GUI を押したまま 1 つ離すと、そのキーは KeyMerger でも離したことになる
        platform::KeyMerger<1> merge;
        uint8_t mm, down[32];
        CHECK_EQ(merge.set(0, om, all, 8), 1);
        const uint8_t five[6] = {0x04, 0x05, 0x06, 0x07, 0x08, 0};
        const int n = r.applyAll(0x88, five, om, all);
        CHECK_EQ(n, 7);
        CHECK_EQ(merge.set(0, om, all, n), 1);
        merge.merged(mm, down);
        CHECK_EQ((down[0x09 >> 3] >> (0x09 & 7)) & 1, 0);
        CHECK_EQ((down[0x90 >> 3] >> (0x90 & 7)) & 1, 1);
        CHECK_EQ((down[0x6e >> 3] >> (0x6e & 7)) & 1, 1);
        // 6 つのキー + 左右の GUI + メニューの同時押しはできない (キーボードが 6 つまでしか送らない) が、6 つ以下なら Menu も並ぶ
        const uint8_t chord3[6] = {0x44, 0x45, 0x80, 0x04, 0x05, 0x06};
        CHECK_EQ(r.applyAll(0x88, chord3, om, all), 6);
        CHECK_EQ(all[5], platform::menu_key::MENU);
        r.applyAll(0, none, om, all);
    }
    // ErrorRollOver が来たらそのまま渡す
    const uint8_t ero[6] = {0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    r.apply(0, ero, om, ok);
    CHECK_EQ(ok[0], 0x01);
    // Num Lock は CLR として送る (Pi 400 のように Num Lock の状態を切り替えない)
    const uint8_t num[6] = {0x53, 0, 0, 0, 0, 0};
    r.apply(0, num, om, ok);
    CHECK_EQ(ok[0], 0x53);
    CHECK_EQ(r.numLock(), 0);
    CHECK_EQ(r.hidLeds(0x07), 0x07);
}

// 書き換えたあとのレポートに Menu (0x76) があるか
bool hasMenu(const uint8_t k[6]) {
    for (int i = 0; i < 6; i++)
        if (k[i] == platform::menu_key::MENU) return true;
    return false;
}

void testMenuChord() {
    printf("menu chord\n");
    KeyRemap r;
    r.setLayout(KeyLayout::ZUIKI);
    uint8_t om = 0, ok[6];
    // OPT.1、OPT.2 の順に押すと、そこまでは X68000 に送る
    const uint8_t f11[6] = {0x44, 0, 0, 0, 0, 0};
    r.apply(0, f11, om, ok);
    CHECK_EQ(om, 0x08);
    const uint8_t f11f12[6] = {0x44, 0x45, 0, 0, 0, 0};
    r.apply(0, f11f12, om, ok);
    CHECK_EQ(om, 0x88);
    CHECK_EQ(ok[0], 0);
    // HELP で 3 つがそろうと、3 つの代わりに Menu
    const uint8_t all[6] = {0x44, 0x45, 0x80, 0, 0, 0};
    r.apply(0, all, om, ok);
    CHECK_EQ(om, 0);
    CHECK_EQ(ok[0], platform::menu_key::MENU);
    CHECK_EQ(ok[1], 0);
    // HELP だけ離す: Menu は消え、OPT.1 / OPT.2 は離すまで送らない
    r.apply(0, f11f12, om, ok);
    CHECK_EQ(om, 0);
    CHECK_EQ(ok[0], 0);
    // もう一度 HELP: また Menu (開いているメニューを閉じる)
    r.apply(0, all, om, ok);
    CHECK_EQ(ok[0], platform::menu_key::MENU);
    // OPT.1 だけ離して押し直すと、OPT.2 と HELP は送らないまま、OPT.1 + OPT.2 + HELP で Menu
    const uint8_t f12help[6] = {0x45, 0x80, 0, 0, 0, 0};
    r.apply(0, f12help, om, ok);
    CHECK_EQ(om, 0);
    CHECK_EQ(ok[0], 0);
    r.apply(0, all, om, ok);
    CHECK_EQ(ok[0], platform::menu_key::MENU);
    // 全部離すと元どおり
    const uint8_t none[6] = {};
    r.apply(0, none, om, ok);
    const uint8_t help[6] = {0x80, 0, 0, 0, 0, 0};
    r.apply(0, help, om, ok);
    CHECK_EQ(om, 0);
    CHECK_EQ(ok[0], 0x75); // HELP
    r.apply(0, none, om, ok);
    // 3 つを 1 つのレポートで押しても Menu
    r.apply(0, all, om, ok);
    CHECK_EQ(om, 0);
    CHECK_EQ(hasMenu(ok), 1);
    // ほかのキー (SHIFT と A) は一緒に送る
    r.apply(0, none, om, ok);
    const uint8_t allA[6] = {0x44, 0x45, 0x80, 0x04, 0, 0};
    r.apply(0x02, allA, om, ok);
    CHECK_EQ(om, 0x02);
    CHECK_EQ(ok[0], 0x04);
    CHECK_EQ(ok[1], platform::menu_key::MENU);
    r.apply(0, none, om, ok);

    // 同時押しの途中で ErrorRollOver が来ても、送らない状態は変わらない (HELP だけ離しても OPT.1 / OPT.2 は送らない)
    {
        platform::KeyMerger<1> m;
        uint8_t all9[KeyRemap::MAX_OUT], mm, down[32];
        int n = r.applyAll(0, all, om, all9);
        CHECK_EQ(m.set(0, om, all9, n), 1);
        const uint8_t ero[6] = {0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
        n = r.applyAll(0, ero, om, all9);
        CHECK_EQ(m.set(0, om, all9, n), 0); // KeyMerger は捨てる
        n = r.applyAll(0, f11f12, om, all9);
        CHECK_EQ(m.set(0, om, all9, n), 1);
        m.merged(mm, down);
        CHECK_EQ(mm, 0);
        for (int b = 0; b < 32; b++) CHECK_EQ(down[b], 0);
        r.applyAll(0, none, om, all9);
    }

    // ScrollLock と Application は X68000 のキー (ローマ字、COPY) になり、メニューのキーではなくなる
    const uint8_t sl[6] = {0x47, 0x65, 0, 0, 0, 0};
    r.apply(0, sl, om, ok);
    CHECK_EQ(platform::isMenuKey(ok[0]), 0);
    CHECK_EQ(platform::isMenuKey(ok[1]), 0);
    CHECK_EQ(x68k::Keyboard::fromHid(ok[0]), 0x5b);
    CHECK_EQ(x68k::Keyboard::fromHid(ok[1]), 0x62);
    r.apply(0, none, om, ok);

    // 同時押しから設定メニューを開く (KeyMerger、MenuKeyFilter を通す)
    platform::KeyMerger<1> merge;
    platform::MenuKeyFilter filter;
    uint8_t mm, down[32], fm, fdown[32], ev[6];
    int nev = 0;
    r.apply(0, f11f12, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(filter.filterBits(mm, down, false, fm, fdown, ev, nev), platform::MenuKeyFilter::PASS);
    CHECK_EQ(fm, 0x88);
    r.apply(0, all, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(filter.filterBits(mm, down, false, fm, fdown, ev, nev), platform::MenuKeyFilter::OPEN);
    r.apply(0, none, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    filter.filterBits(mm, down, false, fm, fdown, ev, nev);
    // 開いている間に同時押しをもう一度: メニューに Menu が 1 回だけ届く (閉じる)
    r.apply(0, all, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(filter.filterBits(mm, down, true, fm, fdown, ev, nev), platform::MenuKeyFilter::MENU);
    CHECK_EQ(nev, 1);
    CHECK_EQ(ev[0], platform::menu_key::MENU);
    // HELP だけ離して押し直すと、もう 1 回
    r.apply(0, f11f12, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    filter.filterBits(mm, down, true, fm, fdown, ev, nev);
    CHECK_EQ(nev, 0);
    r.apply(0, all, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    filter.filterBits(mm, down, true, fm, fdown, ev, nev);
    CHECK_EQ(nev, 1);
    CHECK_EQ(ev[0], platform::menu_key::MENU);
    r.apply(0, none, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    filter.filterBits(mm, down, false, fm, fdown, ev, nev);
    // SHIFT を押しながらならミキサー
    r.apply(0x02, all, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(filter.filterBits(mm, down, false, fm, fdown, ev, nev), platform::MenuKeyFilter::OPEN_MIXER);
}

void testReboot() {
    printf("reboot keys\n");
    KeyRemap r;
    r.setLayout(KeyLayout::ZUIKI);
    platform::KeyMerger<1> merge;
    uint8_t om = 0, ok[6], mm, down[32];
    // Ctrl + Alt (XF1) + Delete: Pi の再起動 (今のまま)
    const uint8_t del[6] = {0x4c, 0, 0, 0, 0, 0};
    r.apply(0x05, del, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(platform::RebootKeyFilter::isCombo(mm, down), 1);
    // CTRL + OPT.1 (F11) + DEL: X68000 に送る (X68000 のリセット)
    const uint8_t f11del[6] = {0x44, 0x4c, 0, 0, 0, 0};
    r.apply(0x01, f11del, om, ok);
    merge.set(0, om, ok);
    merge.merged(mm, down);
    CHECK_EQ(platform::RebootKeyFilter::isCombo(mm, down), 0);
    CHECK_EQ(mm, 0x09);
}

void testLedReport() {
    printf("led report\n");
    uint8_t rep[platform::ZUIKI_LED_REPORT_SIZE];
    // すべて消灯 (X68000 の LED は 1 で消灯)
    platform::zuikiLedReport(0xff, 0, rep);
    CHECK_EQ(rep[0], 0x0a);
    CHECK_EQ(rep[1], 0xf8);
    for (unsigned i = 2; i < sizeof rep; i++) CHECK_EQ(rep[i], 0);
    // すべて点灯
    platform::zuikiLedReport(0x80, 0, rep);
    for (unsigned i = 2; i < sizeof rep; i++) {
        const bool led = (i >= 7 && i <= 11) || i == 13 || i == 14;
        CHECK_EQ(rep[i], led ? 0xff : 0);
    }
    // 1 つずつ (かな、ローマ字、コード入力、CAPS、INS、ひらがな、全角)
    const unsigned pos[7] = {7, 8, 9, 10, 11, 13, 14};
    for (int b = 0; b < 7; b++) {
        platform::zuikiLedReport((uint8_t)~(1u << b), 0, rep);
        for (unsigned i = 2; i < sizeof rep; i++) CHECK_EQ(rep[i], i == pos[b] ? 0xff : 0);
    }
    // 明るさ ($54〜$57)
    const uint8_t level[4] = {0xff, 0x80, 0x40, 0x20};
    for (int br = 0; br < 4; br++) {
        platform::zuikiLedReport((uint8_t)~0x08u, (uint8_t)br, rep); // CAPS
        CHECK_EQ(rep[10], level[br]);
        CHECK_EQ(rep[7], 0);
    }
    // LedSender に渡す値: 明るさだけが変わっても違う値
    CHECK_EQ(platform::zuikiLedState(0xf7, 0) != platform::zuikiLedState(0xf7, 1), 1);
    CHECK_EQ(platform::zuikiLedState(0xf7, 2) & 0xff, 0x77);
    CHECK_EQ(platform::zuikiLedState(0xf7, 2) >> 8, 2);
    // ControlMessage の引数
    CHECK_EQ(platform::ZUIKI_LED_REQUEST_TYPE, 0x21);
    CHECK_EQ(platform::ZUIKI_LED_REQUEST, 0x09);
    CHECK_EQ(platform::ZUIKI_LED_VALUE, 0x030a);
    CHECK_EQ(platform::ZUIKI_LED_INTERFACE, 1);
    CHECK_EQ(platform::ZUIKI_LED_REPORT_SIZE, 65);
    CHECK_EQ(platform::isZuikiKeyboard(0x33dd, 0x0011), 1);
    CHECK_EQ(platform::isZuikiKeyboard(0x33dd, 0x0012), 0);
}

void testBrightnessCommand() {
    printf("brightness command\n");
    x68k::Keyboard kb;
    CHECK_EQ(kb.ledBrightness(), 0);
    kb.command(0x56);
    CHECK_EQ(kb.ledBrightness(), 2);
    kb.command(0x57);
    CHECK_EQ(kb.ledBrightness(), 3);
    kb.command(0x50); // $54〜$57 でなければ変えない
    kb.command(0x58);
    kb.command(0x53);
    CHECK_EQ(kb.ledBrightness(), 3);
    kb.command(0x54);
    CHECK_EQ(kb.ledBrightness(), 0);
    kb.command(0x55);
    CHECK_EQ(kb.leds(), 0xff); // LED の状態は変えない
    kb.reset();
    CHECK_EQ(kb.ledBrightness(), 0);
}

} // namespace

int main() {
    testDetect();
    testTable();
    testMenuChord();
    testReboot();
    testLedReport();
    testBrightnessCommand();
    return finish();
}
