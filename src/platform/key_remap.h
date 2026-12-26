// USB キーボードのレポートを、キーボードの種類に合わせて書き換える (KeyTracker に渡す前)。
//
// Pi 400 の本体のキーボード (英語版、日本語版) は、X68000 にしかないキー (かな、ローマ字、コード入力、記号入力、
// 登録、HELP、XF3〜5、OPT.1 / OPT.2 など) を置ける余りのキーがない。そこでラズベリーのキー (左 GUI) を
// 切り替えのキーにし、押している間はほかのキーを X68000 のキーに置き換える (下の kPi400Layer)。
// 置き換えた先は、x68k::Keyboard::fromHid() が X68000 のキーに対応させている USB の usage ID
// (F13〜F24、Help、Undo、Copy、LANG1 など) なので、X68000 の側は普通の USB キーボードと区別しない。
// Fn はキーボードの中で処理され、USB には出てこないので使えない。
//
// 置き換え先は、物理キーを押した時点の状態 (ラズベリーのキー、OPT.1 / OPT.2 を押しているか) で決め、離すまで変えない。
// ラズベリーのキーや O / P を先に離しても、押したままのキーの出力は変わらない (かななどのロックキーを、離す順で
// 意図せず押したことにしないため)。
//
// 普通の USB キーボード (STANDARD) は、左 GUI (Windows / Command) + M だけを Menu (0x76) に置き換え、ほかはそのまま渡す (#511)。
// Scroll Lock も Menu もないキーボードでも、設定を書かずに設定メニューを開けるようにするため。左 GUI は X68000 の OPT.1
// なので、修飾キーのビットは消さない (左 GUI 単体や、M 以外のキーとの組み合わせは前と同じ)。代わりに X68000 の OPT.1 + M は
// 左 GUI では打てない。置き換えるかは M を押した時点で決め、離すまで変えない (左 GUI を先に離しても M にならない)。
//
// ZUIKI X68000 Z のキーボード (ZUIKI) は X68000 のキーを持ち、標準の usage で送ってくる (背面のスイッチは X68 側。#565)。
// usage を kZuikiMap で、x68k::Keyboard::fromHid() がそのキーにする usage に置き換える。左右の GUI (修飾キーのビット) は
// ひらがな / 全角のキーにし、F11 / F12 を OPT.1 / OPT.2 (左右の GUI のビット) にする。ScrollLock と Application も X68000 の
// キー (ローマ字、COPY) になるので、設定メニューは OPT.1 + OPT.2 + HELP の同時押しで開く。3 つがそろったら Menu (0x76) を出し、
// その 3 つは、それぞれ一度離すまで X68000 に送らない (OPT.1 と OPT.2 は、3 つめを押す前に X68000 に届いている。そろった時点で
// 離したことになる)。LED は platform/zuiki_kbd.h。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

#include "platform/zuiki_kbd.h"

namespace platform {

enum class KeyLayout : uint8_t {
    STANDARD, // 普通の USB キーボード (左 GUI + M を Menu にするだけ)
    PI400_US, // Pi 400 の英語版
    PI400_JP, // Pi 400 の日本語版
    ZUIKI,    // ZUIKI X68000 Z のキーボード (33DD:0011)
};

// Pi 400 の本体のキーボード (Holtek のコントローラ) の VID:PID。英語版と日本語版で同じ
static constexpr uint16_t PI400_KEYBOARD_VID = 0x04d9;
static constexpr uint16_t PI400_KEYBOARD_PID = 0x0007;
// HID 記述子の bCountryCode で日本語配列を表す値 (HID 1.11 の 6.2.1。15 = Japan (Katakana))
static constexpr uint8_t HID_COUNTRY_JAPAN = 15;
// Pi 400 の配列の番号。VideoCore のファームウェアが device tree の /chosen/rpi-country-code (32 ビット) に入れる。
// Raspberry Pi OS の初回設定 (piwiz) が、この値で国とキーボードの配列を決めている (1 = 英国、4 = 米国、7 = 日本など。0 は不明)
static constexpr uint32_t RPI_COUNTRY_JAPAN = 7;

inline const char* keyLayoutName(KeyLayout l) {
    switch (l) {
    case KeyLayout::PI400_US: return "pi400us";
    case KeyLayout::PI400_JP: return "pi400jp";
    case KeyLayout::ZUIKI: return "zuiki";
    default: return "usb";
    }
}

// pix68k.cfg の keyboard= の値を読む。auto なら detect を true にする。分からない値なら false
inline bool parseKeyLayout(const char* s, KeyLayout& layout, bool& detect) {
    detect = false;
    if (strcmp(s, "auto") == 0) {
        detect = true;
        layout = KeyLayout::STANDARD;
    } else if (strcmp(s, "usb") == 0) layout = KeyLayout::STANDARD;
    else if (strcmp(s, "pi400us") == 0 || strcmp(s, "pi400") == 0) layout = KeyLayout::PI400_US;
    else if (strcmp(s, "pi400jp") == 0) layout = KeyLayout::PI400_JP;
    else if (strcmp(s, "zuiki") == 0) layout = KeyLayout::ZUIKI;
    else return false;
    return true;
}

// つないだキーボードの VID:PID と、HID 記述子の bCountryCode (なければ 0)、device tree の rpi-country-code (なければ 0)
// から種類を決める。pi400 は動いている機種が Pi 400 か。04d9 は Holtek の VID でほかのキーボードにもあるので、Pi 400 の上でだけ
// Pi 400 のキーボードとみなす。Pi 400 の英語版と日本語版は VID:PID が同じで、日本語版 (c03130) の bCountryCode も 0 だった。
// そこで rpi-country-code が日本 (7) か、bCountryCode が日本 (15) のときに日本語版とする (#359)。
// ZUIKI X68000 Z のキーボード (33DD:0011) は、どの機種でも ZUIKI にする (#565)
inline KeyLayout detectKeyLayout(uint16_t vid, uint16_t pid, uint8_t country, uint32_t rpiCountry, bool pi400) {
    if (isZuikiKeyboard(vid, pid)) return KeyLayout::ZUIKI;
    if (!pi400 || vid != PI400_KEYBOARD_VID || pid != PI400_KEYBOARD_PID) return KeyLayout::STANDARD;
    return rpiCountry == RPI_COUNTRY_JAPAN || country == HID_COUNTRY_JAPAN ? KeyLayout::PI400_JP : KeyLayout::PI400_US;
}

// Pi 400 で、ラズベリーのキーを押している間に置き換えるキー (USB の usage ID)。
// 置き換えた先と X68000 のキーの対応は x68k::Keyboard::fromHid() のとおり
struct KeyLayerEntry {
    uint8_t from, to;
};
static constexpr KeyLayerEntry kPi400Layer[] = {
    {0x1e, 0x6f}, // 1 → F20 (XF1)
    {0x1f, 0x70}, // 2 → F21 (XF2)
    {0x20, 0x71}, // 3 → F22 (XF3)
    {0x21, 0x72}, // 4 → F23 (XF4)
    {0x22, 0x73}, // 5 → F24 (XF5)
    {0x0e, 0x6b}, // K → F16 (かな)
    {0x15, 0x6c}, // R → F17 (ローマ字)
    {0x06, 0x6d}, // C → F18 (コード入力)
    {0x1d, 0x6e}, // Z → F19 (全角)
    {0x0a, 0x90}, // G → LANG1 (ひらがな)
    {0x16, 0x68}, // S → F13 (記号入力)
    {0x17, 0x69}, // T → F14 (登録)
    {0x0b, 0x6a}, // H → F15 (HELP)
    {0x18, 0x7a}, // U → Undo (UNDO)
    {0x1c, 0x7c}, // Y → Copy (COPY)
    {0x05, 0x48}, // B → Pause (BREAK)
    {0x0f, 0x53}, // L → Num Lock (CLR)
    {0x12, 0xe3}, // O → 左 GUI (OPT.1)
    {0x13, 0xe7}, // P → 右 GUI (OPT.2)
    {0x52, 0x4b}, // ↑ → Page Up (ROLL DOWN)
    {0x51, 0x4e}, // ↓ → Page Down (ROLL UP)
    {0x50, 0x4a}, // ← → Home (HOME)
    {0x4f, 0x4d}, // → → End (UNDO)
    {0x4c, 0x49}, // Delete → Insert (INS)
    {0x38, 0x87}, // / → International1 (_。JIS の「ろ」のキーで、英語版にはない)
    {0x10, 0x76}, // M → Menu (X68000 のキーではない。pix68k の設定メニューを開く。platform/menu.h)
};
static constexpr uint8_t PI400_LAYER_MODIFIER = 0x08; // 左 GUI (ラズベリーのキー) の修飾キーのビット

// ZUIKI X68000 Z のキーボードで置き換えるキー (USB の usage ID)。置き換えた先と X68000 のキーの対応は
// x68k::Keyboard::fromHid() のとおり。ここにないキー (文字、F1〜F10、テンキー、Alt (XF1 / XF5)、無変換 (XF2)、変換 (XF3)、
// カタカナひらがな (XF4)、Insert (INS)、Home、Delete、End (UNDO)、Num Lock (CLR) など) は、普通の USB キーボードと同じ。
// X68000 のキーは kani7/USBKBD2X68K の keymap_zuikey.h (公開のコード) と同じ
static constexpr KeyLayerEntry kZuikiMap[] = {
    {0x35, 0x78}, // ` (BREAK と書いてあるキー) → Stop (BREAK)
    {0x44, 0xe3}, // F11 (OPT.1) → 左 GUI (OPT.1)
    {0x45, 0xe7}, // F12 (OPT.2) → 右 GUI (OPT.2)
    {0x46, 0x6b}, // PrintScreen (かな) → F16 (かな)
    {0x47, 0x6c}, // ScrollLock (ローマ字) → F17 (ローマ字)
    {0x48, 0x6d}, // Pause (コード入力) → F18 (コード入力)
    // ROLL UP / ROLL DOWN は、普通の USB キーボードの Page Down / Page Up と同じ usage にする。設定メニューにも置き換えたあとの
    // usage が届くので、ROLL UP (X68000 では次のページ) は普通のキーボードの Page Down と同じく下に動く (どのキーボードでも、
    // X68000 の ROLL UP になるキーはメニューでも同じ向き)
    {0x4b, 0x4e}, // PageUp (ROLL UP) → Page Down (ROLL UP)
    {0x4e, 0x4b}, // PageDown (ROLL DOWN) → Page Up (ROLL DOWN)
    {0x65, 0x7c}, // Application (COPY) → Copy (COPY)
    {0x7f, 0x68}, // Mute (記号入力) → F13 (記号入力)
    {0x81, 0x69}, // Volume Down (登録) → F14 (登録)
    {0x80, 0x75}, // Volume Up (HELP) → Help (HELP)
};
// 左右の GUI (修飾キーのビット) の置き換え先
static constexpr uint8_t ZUIKI_LEFT_GUI_TO = 0x90;  // LANG1 (ひらがな)
static constexpr uint8_t ZUIKI_RIGHT_GUI_TO = 0x6e; // F19 (全角)
// 設定メニューを開く同時押し: F11 (OPT.1)、F12 (OPT.2)、Volume Up (HELP)
static constexpr uint8_t kZuikiMenuChord[3] = {0x44, 0x45, 0x80};

class KeyRemap {
public:
    void setLayout(KeyLayout l) {
        layout_ = l;
        reset();
    }
    // 押しているキーと Num Lock の状態を忘れる (キーボードが外れたとき)
    void reset() {
        memset(pressed_, 0, sizeof pressed_);
        memset(out_, 0, sizeof out_);
        numLock_ = false;
        mHeld_ = mMenu_ = false;
        zMuted_ = 0;
    }
    KeyLayout layout() const { return layout_; }

    // 書き換えたあとのキーの数の上限 (ZUIKI は左右の GUI を usage にし、メニューの同時押しで Menu を足すので 6 つを超える)
    static constexpr int MAX_OUT = 9;

    // レポート (修飾キーのビットと usage ID 6 つ) を書き換え、outKeys に並べたキーの数 (6〜MAX_OUT。0 の欄を含む) を返す。
    // in と out は同じでもよい。返した数のまま KeyMerger::set() に渡す
    int applyAll(uint8_t inMods, const uint8_t inKeys[6], uint8_t& outMods, uint8_t outKeys[MAX_OUT]) {
        uint8_t keys[6];
        memcpy(keys, inKeys, 6);
        outMods = inMods;
        // ErrorRollOver などはそのまま渡す (KeyTracker が無視する。押しているキーの状態も変えない)
        for (int i = 0; i < 6; i++) {
            if (keys[i] >= 1 && keys[i] <= 3) {
                memcpy(outKeys, keys, 6);
                return 6;
            }
        }
        if (layout_ == KeyLayout::STANDARD) {
            applyStandard(inMods, keys, outKeys);
            return 6;
        }
        if (layout_ == KeyLayout::ZUIKI) return applyZuiki(inMods, keys, outMods, outKeys);
        applyPi400(inMods, keys, outMods, outKeys);
        return 6;
    }
    // applyAll() と同じ。7 つ以上になったら ErrorRollOver にする (試験用。6 つの欄しかない呼び手のため)
    void apply(uint8_t inMods, const uint8_t inKeys[6], uint8_t& outMods, uint8_t outKeys[6]) {
        uint8_t out[MAX_OUT];
        const int n = applyAll(inMods, inKeys, outMods, out);
        bool over = false;
        for (int i = 6; i < n; i++) over = over || out[i] != 0;
        for (int i = 0; i < 6; i++) outKeys[i] = over ? 0x01 : out[i];
    }

private:
    void applyPi400(uint8_t inMods, const uint8_t keys[6], uint8_t& outMods, uint8_t outKeys[6]) {
        // 離したキーを忘れる
        uint8_t down[256 / 8] = {};
        for (int i = 0; i < 6; i++)
            if (keys[i] != 0) down[keys[i] >> 3] |= (uint8_t)(1u << (keys[i] & 7));
        for (int u = 0; u < 256; u++)
            if (isPressed(u) && !((down[u >> 3] >> (u & 7)) & 1)) setPressed(u, false);
        // ラズベリーのキーは、修飾キーのビットのほか、キーの並びの usage 0xE3 でも受ける (KeyMerger と同じ。platform/key_merge.h)
        bool layer = (inMods & PI400_LAYER_MODIFIER) != 0;
        for (int i = 0; i < 6; i++) layer = layer || keys[i] == kLeftGuiUsage;
        // 新しく押したキーの置き換え先を決める。O / P を先に決める (同じレポートのラズベリー + O + C を OPT.1 + C にする)
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < 6; i++) {
                const uint8_t u = keys[i];
                if (u == 0 || isPressed(u)) continue;
                const bool optKey = u == 0x12 || u == 0x13;
                if ((pass == 0) != optKey) continue;
                setPressed(u, true);
                out_[u] = decide(u, layer);
            }
        }
        // 出力: 左 GUI (ラズベリーのキー) は送らない。ほかの修飾キーはそのまま
        uint8_t mods = (uint8_t)(inMods & ~PI400_LAYER_MODIFIER);
        int n = 0;
        for (int i = 0; i < 6; i++) outKeys[i] = 0;
        for (int i = 0; i < 6; i++) {
            const uint8_t u = keys[i];
            if (u == 0) continue;
            const uint8_t o = out_[u];
            if (o == 0) continue;
            if (o >= 0xe0 && o <= 0xe7) mods |= (uint8_t)(1u << (o - 0xe0));
            else outKeys[n++] = o;
        }
        outMods = mods;
    }

public:
    // X68000 の LED から作った USB の LED (x68k::Keyboard::hidLeds() の値) を、このキーボード向けに直す。
    // Pi 400 では Num Lock の LED を点けるとキーボードの一部がテンキーになるので、X68000 の INS では点けず、
    // Num Lock のキーで切り替えた状態を出す
    uint8_t hidLeds(uint8_t leds) const {
        if (layout_ != KeyLayout::PI400_US && layout_ != KeyLayout::PI400_JP) return leds;
        return (uint8_t)((leds & ~0x01u) | (numLock_ ? 0x01u : 0u));
    }
    bool numLock() const { return numLock_; }

private:
    // 普通の USB キーボード: 左 GUI を押しながら押した M を Menu にする。修飾キーのビットとほかのキーはそのまま
    // 左 GUI は、修飾キーのビットのほか、キーの並びの usage 0xE3 でも受ける (KeyMerger と同じ。platform/key_merge.h)
    static constexpr uint8_t kLeftGuiBit = 0x08, kLeftGuiUsage = 0xe3, kUsageM = 0x10, kUsageMenu = 0x76;
    void applyStandard(uint8_t inMods, const uint8_t keys[6], uint8_t outKeys[6]) {
        bool mDown = false, gui = (inMods & kLeftGuiBit) != 0;
        for (int i = 0; i < 6; i++) {
            mDown = mDown || keys[i] == kUsageM;
            gui = gui || keys[i] == kLeftGuiUsage;
        }
        if (!mDown) mHeld_ = mMenu_ = false;
        else if (!mHeld_) {
            mHeld_ = true;
            mMenu_ = gui;
        }
        for (int i = 0; i < 6; i++) outKeys[i] = keys[i] == kUsageM && mMenu_ ? kUsageMenu : keys[i];
    }
    // ZUIKI X68000 Z のキーボード: kZuikiMap で置き換え、左右の GUI をひらがな / 全角にする。
    // F11 + F12 + Volume Up がそろったら、その 3 つの代わりに Menu を出す
    int applyZuiki(uint8_t inMods, const uint8_t keys[6], uint8_t& outMods, uint8_t outKeys[MAX_OUT]) {
        // 左右の GUI は、修飾キーのビットのほか、キーの並びの usage 0xE3 / 0xE7 でも受ける (KeyMerger と同じ。platform/key_merge.h)
        bool lgui = (inMods & 0x08) != 0, rgui = (inMods & 0x80) != 0;
        uint8_t chord = 0; // kZuikiMenuChord のうち押しているもの (ビット)
        for (int i = 0; i < 6; i++) {
            lgui = lgui || keys[i] == 0xe3;
            rgui = rgui || keys[i] == 0xe7;
            for (int c = 0; c < 3; c++)
                if (keys[i] == kZuikiMenuChord[c]) chord |= (uint8_t)(1u << c);
        }
        // 離したキーは送らないのをやめる。3 つがそろったら、それぞれ離すまで送らない。送らない間は、Ctrl + Alt + Delete
        // (platform/reboot_keys.h) から見ても押していないことになる (OPT.1 を押したままでも Pi の再起動になる。X68000 にも
        // OPT.1 は届いていないので、X68000 のリセットにはならない)
        zMuted_ &= chord;
        const bool menu = chord == 7;
        if (menu) zMuted_ = 7;
        uint8_t mods = (uint8_t)(inMods & ~0x88u);
        uint8_t out[MAX_OUT];
        int n = 0;
        for (int i = 0; i < 6; i++) {
            const uint8_t u = keys[i];
            if (u == 0 || u == 0xe3 || u == 0xe7) continue;
            bool muted = false;
            for (int c = 0; c < 3; c++)
                if (u == kZuikiMenuChord[c] && (zMuted_ & (1u << c))) muted = true;
            if (muted) continue;
            uint8_t o = u;
            for (const KeyLayerEntry& e : kZuikiMap)
                if (e.from == u) o = e.to;
            if (o >= 0xe0 && o <= 0xe7) mods |= (uint8_t)(1u << (o - 0xe0));
            else out[n++] = o;
        }
        if (lgui) out[n++] = ZUIKI_LEFT_GUI_TO;
        if (rgui) out[n++] = ZUIKI_RIGHT_GUI_TO;
        if (menu) out[n++] = kUsageMenu;
        outMods = mods;
        // GUI を usage にしたので 6 つを超えることがある (6 つのキー + GUI + Menu で最大 9 つ)。ErrorRollOver にすると
        // KeyMerger がレポートごと捨て、そのあいだに離したキーが押したままになるので、そのまま全部渡す
        const int count = n > 6 ? n : 6;
        for (int i = 0; i < count; i++) outKeys[i] = i < n ? out[i] : 0;
        return count;
    }
    // 新しく押したキー u の置き換え先 (0 なら送らない)
    uint8_t decide(uint8_t u, bool layer) {
        if (u == 0x53) {
            // Num Lock は X68000 に送らず、USB キーボードの Num Lock (の LED) を切り替える。
            // Pi のキーボードは Num Lock が点いている間、文字のキーの一部がテンキーになる
            numLock_ = !numLock_;
            return 0;
        }
        // 日本語版の 半角/全角 → 全角 (F19)。¥ は専用のキー (International3) がある。ラズベリーを押していても同じ
        if (layout_ == KeyLayout::PI400_JP && u == 0x35) return 0x6e;
        if (u == kLeftGuiUsage) return 0; // キーの並びで来たラズベリーのキーも送らない
        if (!layer) return u;
        if (u == 0x12) return 0xe3; // O → OPT.1
        if (u == 0x13) return 0xe7; // P → OPT.2
        // OPT.1 / OPT.2 を押している間は、ほかのキーを置き換えない
        // (X68000 の OPT.1 / OPT.2 は修飾キーとして使うので、OPT.1 + C などを打てるように)
        if (optHeld()) return u;
        for (const KeyLayerEntry& e : kPi400Layer)
            if (e.from == u) return e.to;
        return u;
    }
    bool optHeld() const {
        return (isPressed(0x12) && out_[0x12] == 0xe3) || (isPressed(0x13) && out_[0x13] == 0xe7);
    }
    bool isPressed(int u) const { return (pressed_[u >> 3] >> (u & 7)) & 1; }
    void setPressed(int u, bool on) {
        if (on) pressed_[u >> 3] |= (uint8_t)(1u << (u & 7));
        else {
            pressed_[u >> 3] &= (uint8_t)~(1u << (u & 7));
            out_[u] = 0;
        }
    }

    KeyLayout layout_ = KeyLayout::STANDARD;
    uint8_t pressed_[32] = {}; // 押している物理キー (usage ごとに 1 ビット)
    uint8_t out_[256] = {};    // 押している物理キーの置き換え先 (押した時点で決める。0 は送らない)
    bool numLock_ = false;     // Pi 400: Num Lock のキーで切り替えた状態
    bool mHeld_ = false;       // STANDARD: M を押している
    bool mMenu_ = false;       // STANDARD: 押している M を Menu にした (押した時点で左 GUI を押していた)
    uint8_t zMuted_ = 0;       // ZUIKI: kZuikiMenuChord のうち、同時押しのあと離すまで送らないもの (ビット)
};

// ---- カーソルキーをテンキーの 8 / 2 / 4 / 6 として X68000 に送る (cursor_numpad=on。#676) ----
//
// 上の KeyRemap と違い、設定メニューに渡すキーを分けたあと (MenuKeyFilter のあと)、X68000 に送る直前に置き換える。
// メニュー、ミキサー、文字入力の画面には、カーソルキーのまま届く。KeyRemap がほかのキーにしたもの (Pi 400 のラズベリー + ↑ など) は、
// ここに来たときにはカーソルキーではないので、KeyRemap のほうが勝つ。
// 置き換え先は本物のテンキーと同じ usage なので、両方を押したときは、両方を離すまで押したまま。
static constexpr KeyLayerEntry kCursorNumpad[4] = {
    {0x52, 0x60}, // ↑ → テンキーの 8
    {0x51, 0x5a}, // ↓ → テンキーの 2
    {0x50, 0x5c}, // ← → テンキーの 4
    {0x4f, 0x5e}, // → → テンキーの 6
};

// ベアメタル版: down (X68000 に送るキー。usage ごとの 1 ビット) の中のカーソルキーを、テンキーに置き換える。
// keys (KeyMerger) の先頭の usbSlots 台 (USB キーボード) が押しているものだけを置き換え、残りの枠 (POST /key、VNC) が
// 押しているカーソルキーはそのまま残す。状態を持たず、送った分は KeyTracker が覚えているので、途中で設定が変わっても
// 押したままにはならない (前のキーを離してから新しいキーを押す)
template <typename Merger>
inline void cursorKeysToNumpad(uint8_t down[32], const Merger& keys, int usbSlots) {
    for (const KeyLayerEntry& e : kCursorNumpad) {
        const uint8_t bit = (uint8_t)(1u << (e.from & 7));
        if (!(down[e.from >> 3] & bit)) continue;
        bool usb = false, other = false;
        for (int s = 0; s < Merger::SLOTS; s++) {
            if (!keys.holds(s, e.from)) continue;
            if (s < usbSlots) usb = true;
            else other = true;
        }
        if (!usb) continue;
        if (!other) down[e.from >> 3] &= (uint8_t)~bit;
        down[e.to >> 3] |= (uint8_t)(1u << (e.to & 7));
    }
}

// ホスト版: キーが 1 つずつ「押した / 離した」で来るときの、同じ置き換え。置き換えるかは押した時点で決め、離すまで変えない
class CursorNumpadKeys {
public:
    // キー u を押した / 離したときに、X68000 に送るキー。on はそのときの cursor_numpad= の値 (設定を変えた直後のキーから
    // 反映するよう、ここには覚えない) (0 なら送らない: テンキーとカーソルキーの、もう片方を押したまま)
    uint8_t event(uint8_t u, bool down, bool on) {
        for (int i = 0; i < 4; i++) {
            const uint8_t bit = (uint8_t)(1u << i);
            if (u == kCursorNumpad[i].to) {
                numpad_ = (uint8_t)(down ? numpad_ | bit : numpad_ & ~bit);
                return (cursor_ & bit) ? 0 : u;
            }
            if (u == kCursorNumpad[i].from) {
                if (down ? !on : !(cursor_ & bit)) return u;
                cursor_ = (uint8_t)(down ? cursor_ | bit : cursor_ & ~bit);
                return (numpad_ & bit) ? 0 : kCursorNumpad[i].to;
            }
        }
        return u;
    }

private:
    uint8_t numpad_ = 0; // 押している本物のテンキー (kCursorNumpad の順のビット)
    uint8_t cursor_ = 0; // テンキーとして送った、押しているカーソルキー
};

} // namespace platform
