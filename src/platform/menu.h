// 設定メニュー: X68000 の画面の上に重ねて出す。ベアメタル版とホスト版で同じものを使う。
//
// 開き方: メニューのキー (isMenuKey(): Scroll Lock、Application、Menu。ベアメタル版は左 GUI + M も Menu にする
// (platform/key_remap.h。Pi 400 はラズベリー + M、ZUIKI X68000 Z のキーボードは OPT.1 + OPT.2 + HELP)。ホスト版は F12 も)。
// ゲームパッドの Home か Select + 上でも開き、メニューの中のボタンはこれらのキーに置き換えて渡す (platform/input_map.h の PadMenuInput)。
// どれも X68000 のキーに対応していない usage なので、X68000 のキーを潰さない。
// 開いている間、キーは X68000 に送らない (MenuKeyFilter)。開くときに押しているキーはすべて離したことにし、
// 閉じるときに押したままのキー (閉じるのに押した Enter など) は、一度離すまで X68000 に送らない。
// エミュレーションは止める (止め方はそれぞれの環境)。
//
// 操作: ↑↓ で項目を選ぶ、←→ で値を変える、Enter で決める、Esc (か BS) で戻る / 閉じる。
// 値を変えただけでは保存しない。「Save settings」で pix68k.cfg に書く。電源を入れ直さないと反映されない項目
// (SettingKey::restart) は、動いている値と違えば「*」を付け、「Restart」で反映する。
// 拡張ボードと画面の出し方は別のページにある (主のページの「Boards」「Display」で Enter。Esc か「Back」で戻る)。主のページの行を増やすと
// 768x512 に入りきらず、下の状態の行が出なくなるため。FPU board、Mercury Unit、Neptune-X、MIDI board は on / off を
// 切り替える。Sprite RAM (スプライトのメモリの増設。sprite_ram=) も、本体の改造だがこのページに置く。入力のページ (主のページの「Input」) には、Joystick 1 / 2 (ジョイスティックのポートにつなぐもの。joy1= / joy2=。digital、Cyber Stick、Capcom 6B、Mega Drive の順に回る)、Cyber Stick: swap sticks と Cyber Stick: invert Y (サイバースティックにしたポートの、スティックの入れ替えと上下の反転。cyber_swap= / cyber_invert_y=。すぐに反映する)、Cursor keys as numpad (カーソルキーをテンキーの 8 / 2 / 4 / 6 として送る。cursor_numpad=。すぐに反映する)、Gamepad setup を置く。MIDI の行き先 (MIDI out) は、MIDI ボードをつないだときだけ出し、この環境で選べないもの (MenuHost::hasMidiOut()) は飛ばす。USB MIDI の機器 (MIDI device。midi_usb_device=) は、MIDI out が USB MIDI のときだけ出す。
// MenuHost::menuLayout() が MENU_LAYOUT_CLASSIC でない環境では、主のページによく使う項目だけを置き、残りを Disks / SCSI、
// State、Sound、System などのページに分ける (#651。分け方は Menu::pageItems() の表)。項目と動作は変わらない。
// 起動の組み合わせ (pix68k-<名前>.cfg。MenuHost::bootProfile()) は、System のページの「Boot profile」で一覧から選び、確かめてから
// 再起動する (#696。設定の保存とディスクの書き戻しは「Restart」と同じ)。
// 音源の ROM や SoundFont のファイル名はメニューでは変えない (pix68k.cfg に書く)。
// ディスクの入れ替えと取り出し、リセット、ステートの保存と読み込みは、選んだときに MenuHost に頼む。
// 画面の出し方は別のページにある (主のページの「Display」で Enter。値は「aspect + scanline,curve」のようにまとめて出す)。
// Scale (video_scale=。off、integer、aspect、full) と、ブラウン管のように見せる効果 (video_filter=。platform/crt_effect.h) の
// Scanlines、Curve、Mask (それぞれ on / off) を切り替える。ホスト版だけ、拡大と縮小の補間 (Scale up と Scale down。
// scale_up= / scale_down=。MenuHost::hasResample()) も Scale の下に出し、変えたら resampleChanged() を呼ぶ。この環境で選べない組み合わせ (MenuHost::videoAllowed()。
// Pi 3 の curve と、full と mask の組) は選ばない (Scale は飛ばし、効果は変えずに状態の行で知らせる)。
// モニタの枠 (Bezel。video_filter= の cz-600de / cz-600db。platform/bezel.h) は、off → cz-600de → cz-600db の順に替える
// (MenuHost::hasBezel() が true のときだけ出す。選べない枠 (絵のファイルがないなど) は飛ばす)。
// 変えたときは MenuHost::videoChanged() を呼び、すぐに反映する。
// 画面の隅の数字 (OSD) も、変えたときに MenuHost::osdChanged() を呼び、すぐに反映する。
//
// 文字は UTF-8 で、ASCII を platform/menu_font.h の 8x16、半角カタカナと全角 (日本語のファイル名) を CGROM の字で描く
// (platform/text_cells.h)。描く先は XRGB8888 の画素の並び (draw())。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/menu_font.h"
#include "platform/profile_list.h"
#include "platform/settings.h"
#include "platform/text_cells.h"

namespace platform {

// ---------------------------------------------------------------- キー (USB HID の usage)

namespace menu_key {
static constexpr uint8_t ENTER = 0x28, ESC = 0x29, BACKSPACE = 0x2a, RIGHT = 0x4f, LEFT = 0x50, DOWN = 0x51, UP = 0x52;
static constexpr uint8_t PAGE_UP = 0x4b, PAGE_DOWN = 0x4e, HOME = 0x4a, END = 0x4d, KP_ENTER = 0x58;
static constexpr uint8_t F12 = 0x45, SCROLL_LOCK = 0x47, APPLICATION = 0x65, MENU = 0x76;
} // namespace menu_key

// メニューを開く / 閉じるキーか。F12 (X68000 の XF2) は、f12 が true (ホスト版) のときだけ
inline bool isMenuKey(uint8_t usage, bool f12 = false) {
    return usage == menu_key::SCROLL_LOCK || usage == menu_key::APPLICATION || usage == menu_key::MENU ||
           (f12 && usage == menu_key::F12);
}

// USB キーボードのレポートを、X68000 に送る分とメニューに渡す分に分ける (ベアメタル版。USB の割り込みから呼ぶ)
class MenuKeyFilter {
public:
    enum Result {
        PASS, // X68000 に送る (out のレポート)
        OPEN_MIXER, // Shift + メニューのキーが押された (filterBits() だけ)。押しているキーをすべて離してから、ミキサー (platform/mixer.h) を開く
        SWITCH_SCREEN, // Ctrl + メニューのキーが押された (filterBits() だけ。Shift も押していればミキサー)。TS-6BGA と画面を
                       // 共有しているときは、出す画面を切り替え、out (メニューのキーを除いたレポート) を PASS と同じく
                       // X68000 に送る (#476)。共有していなければ、呼び手が OPEN と同じに扱う
        OPEN, // メニューのキーが押された。押しているキーをすべて離してからメニューを開く
        MENU, // メニュー (かミキサー) が開いている。events の usage (新しく押したキー) をメニューに渡す
    };
    // menuOpen: いまメニューが開いているか。events は 6 個分
    Result filter(uint8_t mods, const uint8_t keys[6], bool menuOpen, uint8_t& outMods, uint8_t outKeys[6],
                  uint8_t events[6], int& nEvents) {
        nEvents = 0;
        bool errorRollOver = false;
        for (int i = 0; i < 6; i++) errorRollOver = errorRollOver || (keys[i] >= 1 && keys[i] <= 3);
        uint8_t down[32] = {};
        if (!errorRollOver)
            for (int i = 0; i < 6; i++)
                if (keys[i]) down[keys[i] >> 3] |= (uint8_t)(1u << (keys[i] & 7));
        // 新しく押したキー
        bool menuPressed = false;
        if (!errorRollOver) {
            for (int i = 0; i < 6; i++) {
                const uint8_t u = keys[i];
                if (u == 0 || get(held_, u)) continue;
                if (isMenuKey(u)) menuPressed = true;
                if (nEvents < 6) events[nEvents++] = u;
            }
            memcpy(held_, down, sizeof held_);
            // 離したキーは隠すのをやめる
            for (int b = 0; b < 32; b++) masked_[b] &= down[b];
            maskedMods_ &= mods;
        }
        if (menuOpen) return MENU;
        if (menuPressed) {
            nEvents = 0;
            return OPEN;
        }
        nEvents = 0;
        // 閉じたときに押したままだったキーを除いて送る
        outMods = (uint8_t)(mods & ~maskedMods_);
        int n = 0;
        for (int i = 0; i < 6; i++) outKeys[i] = 0;
        for (int i = 0; i < 6; i++) {
            const uint8_t u = keys[i];
            if (u == 0) continue;
            if (!errorRollOver && (get(masked_, u) || isMenuKey(u))) continue;
            outKeys[n++] = u;
        }
        return PASS;
    }
    // filter() と同じことを、押しているキーを usage ごとの 1 ビット (32 バイト) で受け取って行う (何台かのキーボードを
    // 合わせたあと。platform/key_merge.h)。ErrorRollOver などは来ない (合わせる前に除いてある)。
    // out は X68000 に送る分 (PASS のとき)。events は 6 個分で、新しく押したキーが 7 個以上なら 6 個まで。
    // menuOpen は、設定メニューか、X68000 を止めないミキサー (platform/mixer.h) を開いているか
    Result filterBits(uint8_t mods, const uint8_t down[32], bool menuOpen, uint8_t& outMods, uint8_t outDown[32],
                      uint8_t events[6], int& nEvents) {
        nEvents = 0;
        bool menuPressed = false;
        for (int u = 4; u < 256; u++) {
            if (!get(down, u) || get(held_, u)) continue;
            if (isMenuKey((uint8_t)u)) menuPressed = true;
            if (nEvents < 6) events[nEvents++] = (uint8_t)u;
        }
        memcpy(held_, down, sizeof held_);
        for (int b = 0; b < 32; b++) masked_[b] &= down[b];
        maskedMods_ &= mods;
        if (menuOpen) return MENU;
        nEvents = 0;
        if (menuPressed && (mods & 0x22)) return OPEN_MIXER; // 0x22 は左右の Shift
        if (menuPressed && !(mods & 0x11)) return OPEN;      // 0x11 は左右の Ctrl
        outMods = (uint8_t)(mods & ~maskedMods_);
        for (int b = 0; b < 32; b++) outDown[b] = (uint8_t)(down[b] & ~masked_[b]);
        static constexpr uint8_t kMenuKeys[3] = {menu_key::SCROLL_LOCK, menu_key::APPLICATION, menu_key::MENU};
        for (uint8_t u : kMenuKeys) outDown[u >> 3] &= (uint8_t)~(1u << (u & 7));
        return menuPressed ? SWITCH_SCREEN : PASS;
    }
    // メニューを閉じた (コア 0 から。USB の割り込みを止めて呼ぶ)。いま押しているキーは、一度離すまで送らない
    void closed(uint8_t mods) {
        memcpy(masked_, held_, sizeof masked_);
        maskedMods_ = mods;
    }
    void reset() {
        memset(held_, 0, sizeof held_);
        memset(masked_, 0, sizeof masked_);
        maskedMods_ = 0;
    }
    // いま押しているか (キーの繰り返し用)
    bool isHeld(uint8_t u) const { return get(held_, u); }

private:
    static bool get(const uint8_t* bits, int u) { return (bits[u >> 3] >> (u & 7)) & 1; }
    uint8_t held_[32] = {};   // 押している物理キー (書き換えたあと)
    uint8_t masked_[32] = {}; // 閉じたときに押していて、まだ離していないキー
    uint8_t maskedMods_ = 0;
};

static constexpr int VOLUME_MIN_DB = -40, VOLUME_MAX_DB = 12;
// 音量 (vol_*=) を dir (1 か -1) の向きに 1dB 変えた値。-40 の下は無音 (off)、その下へは行かない。+12 より上へも行かない
inline int stepVolume(int v, int dir) {
    if (v == Settings::VOLUME_OFF) return dir > 0 ? VOLUME_MIN_DB : v;
    if (v + dir < VOLUME_MIN_DB) return Settings::VOLUME_OFF;
    return v + dir > VOLUME_MAX_DB ? VOLUME_MAX_DB : v + dir;
}

// メニューの ↑↓←→ を押し続けたときの繰り返し (最初は 400ms、そのあと 60ms ごと)
class MenuKeyRepeat {
public:
    // key: いま押し続けているキー (0 ならなし)。繰り返すときはそのキーを返す (0 なら何もしない)
    uint8_t update(uint8_t key, uint32_t nowMs) {
        if (key != key_) {
            key_ = key;
            next_ = nowMs + 400;
            return 0;
        }
        if (key == 0 || (int32_t)(nowMs - next_) < 0) return 0;
        next_ = nowMs + 60;
        return key;
    }
    static bool repeats(uint8_t u) {
        return u == menu_key::UP || u == menu_key::DOWN || u == menu_key::LEFT || u == menu_key::RIGHT ||
               u == menu_key::PAGE_UP || u == menu_key::PAGE_DOWN;
    }

private:
    uint8_t key_ = 0;
    uint32_t next_ = 0;
};

// ---------------------------------------------------------------- 文字列

// 固定長の文字列に足していく (stdio を使わない)
class MenuText {
public:
    MenuText(char* buf, size_t size) : buf_(buf), size_(size) { clear(); }
    void clear() {
        len_ = 0;
        if (size_) buf_[0] = 0;
    }
    MenuText& add(const char* s) {
        while (*s && len_ + 1 < size_) buf_[len_++] = *s++;
        if (size_) buf_[len_] = 0;
        return *this;
    }
    MenuText& add(long v) {
        char tmp[24];
        formatDecimal(v, tmp, sizeof tmp);
        return add(tmp);
    }
    const char* str() const { return buf_; }

private:
    char* buf_;
    size_t size_, len_ = 0;
};

} // namespace platform

#include "platform/menu_wifi.h"
#include "platform/profile_name.h"
#include "platform/menu_bt.h"

namespace platform {

// ---------------------------------------------------------------- ファイルの一覧

enum class MenuFileKind { FLOPPY, HARD_DISK, CDROM, SCSI_DISK };

// 1 つのフォルダの中の、フォルダとファイルの名前の一覧 (フォルダを先に、それぞれ名前で並べる)。
// フォルダの名前は最後に / を付けて持つ。メモリ (MAX x NAME、約 49KB) は使うときに new で確保し、使い回す。
// MAX を超えたら、並べて先頭から MAX 個を残す (読んだ順によらず、フォルダは残る)。full() が true になる。
// 名前が NAME バイトに入らないか、一覧の根からのパス (clear() の prefix + 名前) が Settings::PATH_SIZE に入らないものは、
// 切ると別のファイルを指すので出さない (数を skipped() で返す)。UTF-8 の日本語の名前は 1 字 3 バイトなので、31 字まで
class MenuFileList {
public:
    static constexpr int MAX = 512;
    static constexpr size_t NAME = 96;
    ~MenuFileList() { delete[] names_; }
    // 空にする。prefix は、一覧のフォルダの、根からのパスのバイト数 ("games/" なら 6)
    void clear(size_t prefix = 0) {
        count_ = 0;
        truncated_ = false;
        skipped_ = 0;
        prefix_ = prefix;
    }
    // 足す (dir ならフォルダ)。メモリが足りなければ false (読むのをやめる)。長すぎる名前や、MAX を超えて並びの後ろに
    // なるものは足さずに true を返す
    bool add(const char* name, bool dir = false) {
        const size_t len = strlen(name) + (dir ? 1 : 0);
        if (name[0] == 0 || len >= NAME || prefix_ + len >= Settings::PATH_SIZE) {
            if (name[0] != 0) skipped_++;
            return true;
        }
        if (names_ == nullptr) {
            names_ = new char[MAX][NAME];
            if (names_ == nullptr) return false;
        }
        char entry[NAME];
        copyString(entry, NAME, name);
        if (dir) {
            entry[len - 1] = '/';
            entry[len] = 0;
        }
        // 入れる位置 (同じ並びのものの後ろ)
        int lo = 0, hi = count_;
        while (lo < hi) {
            const int mid = (lo + hi) / 2;
            if (less(entry, names_[order_[mid]])) hi = mid;
            else lo = mid + 1;
        }
        int slot, moved;
        if (count_ < MAX) {
            slot = count_;
            moved = count_ - lo;
            count_++;
        } else {
            truncated_ = true;
            if (lo >= MAX) return true;
            slot = order_[MAX - 1]; // 並びの最後のものを捨てて、その場所を使う
            moved = MAX - 1 - lo;
        }
        memmove(&order_[lo + 1], &order_[lo], (size_t)moved * sizeof order_[0]);
        order_[lo] = (uint16_t)slot;
        memcpy(names_[slot], entry, NAME);
        return true;
    }
    int count() const { return count_; }
    // i 番目の名前 (フォルダは最後に /)
    const char* name(int i) const { return names_[order_[i]]; }
    bool isDir(int i) const {
        const char* n = name(i);
        return n[strlen(n) - 1] == '/';
    }
    // MAX を超えて、出していないものがある
    bool full() const { return truncated_; }
    // 長すぎて出していない名前の数
    int skipped() const { return skipped_; }

    // 名前がこの種類のイメージの拡張子か (大文字と小文字は区別しない)
    static bool matches(const char* name, MenuFileKind kind) {
        static const char* const kFloppy[] = {".xdf", ".dim", ".d88", ".hdm", ".2hd", nullptr};
        static const char* const kHard[] = {".hdf", ".hds", nullptr}; // .hds は SASI ポートにつなぐ SCSI のハードディスク (x68k/sasi.h)
        static const char* const kCd[] = {".iso", ".cue", nullptr};
        static const char* const kScsi[] = {".hds", nullptr};
        const char* const* exts = kind == MenuFileKind::FLOPPY      ? kFloppy
                                  : kind == MenuFileKind::CDROM     ? kCd
                                  : kind == MenuFileKind::SCSI_DISK ? kScsi
                                                                    : kHard;
        const size_t n = strlen(name);
        for (int i = 0; exts[i]; i++) {
            const size_t e = strlen(exts[i]);
            if (n > e && lowerEq(name + n - e, exts[i])) return true;
        }
        return false;
    }
    // 大文字と小文字を区別せずに同じ名前か (FAT の名前を比べる)
    static bool sameName(const char* a, const char* b) { return lowerEq(a, b); }

private:
    static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
    static bool lowerEq(const char* a, const char* b) {
        for (; *a && *b; a++, b++)
            if (lower(*a) != lower(*b)) return false;
        return *a == *b;
    }
    // フォルダを先に。そのあとは大文字と小文字を区別せずに、バイトは符号なしで比べる (UTF-8 の日本語の名前を、
    // 英数字の名前のあとに並べる)。大文字と小文字だけが違う名前 (ホスト版) は、バイトの順にする
    static bool less(const char* a, const char* b) {
        const size_t na = strlen(a), nb = strlen(b);
        const bool da = na > 0 && a[na - 1] == '/', db = nb > 0 && b[nb - 1] == '/';
        if (da != db) return da;
        const char* p = a;
        const char* q = b;
        for (; *p && *q; p++, q++)
            if (lower(*p) != lower(*q)) return (uint8_t)lower(*p) < (uint8_t)lower(*q);
        if (*p != *q) return *p == 0;
        for (; *a && *b; a++, b++)
            if (*a != *b) return (uint8_t)*a < (uint8_t)*b;
        return false;
    }
    char (*names_)[NAME] = nullptr;
    uint16_t order_[MAX];
    int count_ = 0;
    bool truncated_ = false;
    int skipped_ = 0;
    size_t prefix_ = 0;
};

// ベアメタル版の一覧の根 (起動したドライブの /) と設定の値の間の直し方。設定の値は、/pix68k/ の下なら /pix68k/ からの
// 相対パス (games/x.dim)、ほかは / から始まるパス (/games/x.dim)。一覧の根からのパスは pix68k/games/x.dim、games/x.dim
struct MenuDriveRoot {
    static constexpr const char* HOME = "pix68k/";
    static constexpr size_t HOME_LEN = 7;
    static bool toList(const char* value, char* out, size_t size) {
        MenuText t(out, size);
        if (value[0] == '/') t.add(value + 1);
        else t.add(HOME).add(value);
        return true;
    }
    static void fromList(const char* path, char* out, size_t size) {
        MenuText t(out, size);
        // /pix68k/ の下 (FAT なので大文字と小文字は区別しない)
        bool home = true;
        for (size_t i = 0; i < HOME_LEN && home; i++) {
            char c = path[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            home = c == HOME[i];
        }
        if (home) t.add(path + HOME_LEN);
        else t.add("/").add(path);
    }
};

// 一覧に出すものを決めて list に足す (ホスト版とベアメタル版で同じ決まり)。hidden は隠しかシステムの属性 (FAT)。
// 「.」で始まる名前 (macOS の ._ のファイル、.Spotlight-V100 や .Trashes のフォルダ、. と ..) と、Windows が作るフォルダは
// 出さない。フォルダは中を見ずに出す。ファイルは kind の拡張子のものだけ。読むのをやめるとき (メモリが足りない) は false
inline bool menuAddEntry(MenuFileList& list, MenuFileKind kind, const char* name, bool dir, bool hidden) {
    if (hidden || name[0] == '.' || name[0] == 0) return true;
    if (dir) {
        if (MenuFileList::sameName(name, "System Volume Information") || MenuFileList::sameName(name, "$RECYCLE.BIN")) return true;
        return list.add(name, true);
    }
    return !MenuFileList::matches(name, kind) || list.add(name);
}

// ---------------------------------------------------------------- 環境に頼むこと

// メニューの操作の種類 (MenuHost::beginAction())。書き戻せずに断った操作を、続けてもう一度選んだかを見るため
enum MenuAction { MENU_ACTION_OTHER = 0, MENU_ACTION_RESTART = 1, MENU_ACTION_EJECT = 2 /* + ドライブの番号 */, MENU_ACTION_ROLLBACK = 8 /* EJECT の後ろ */, MENU_ACTION_UPDATE = 9, MENU_ACTION_PROFILE = 10, MENU_ACTION_PROFILE_DISCARD = 11 };

// 起動の組み合わせのファイルがあるか (MenuHost::findProfile())。BLOCKED は、その名前を使えない (ホスト版だけ。--config のファイル自身や
// ディレクトリなど、組み合わせでないものがある)
enum class ProfileFound { NO, YES, UNKNOWN, BLOCKED };
static constexpr const char* PROFILE_BLOCKED_TEXT = "not saved; this name cannot be used";

// 書き戻せずに断った操作を、ほかの操作をはさまずに続けてもう一度選んだら、書き戻さずに進める (データを捨てて抜ける)。
// 環境 (MenuHost) が持ち、beginAction() で begin() を、断ったときに arm() を呼ぶ
class MenuDiscardConfirm {
public:
    // 操作を始める。断った操作と同じなら confirmed() が true。ほかの操作なら確かめたことを忘れる
    void begin(int action) {
        confirmed_ = action != MENU_ACTION_OTHER && action == armed_;
        if (!confirmed_) told_ = 0;
        armed_ = MENU_ACTION_OTHER;
    }
    // what: 今回書けなかったもの (ビットの組。種類を分けない操作は 1)。前に断ったときに知らせていないものが
    // 入っていれば false (知らせずに捨てないように、もう一度断る)
    bool confirmed(unsigned what = 1) const { return confirmed_ && (what & ~told_) == 0; }
    // 書き戻せずに断った (次に同じ操作を選んだら confirmed())。what は、断る文で知らせたもの
    void arm(int action, unsigned what = 1) {
        armed_ = action;
        confirmed_ = false;
        told_ |= what;
    }
    void clear() {
        armed_ = MENU_ACTION_OTHER;
        confirmed_ = false;
        told_ = 0;
    }

private:
    int armed_ = MENU_ACTION_OTHER;
    bool confirmed_ = false;
    unsigned told_ = 0; // 続けて同じ操作を選んでいる間に、書けないと知らせたもの
};

// CD-ROM の媒体を入れ替えたあとに、メニューの状態の行に出す文 (ホスト版とベアメタル版で同じ文にする)。
// 状態の行は Menu::COLS (48) 文字までなので、それに入る長さにする (menu_test で確かめる)。
// locked は、X68000 が取り出しを禁止していた (PREVENT ALLOW MEDIUM REMOVAL) のに入れ替えたとき
inline void menuCdChangedText(MenuText& msg, bool inserted, bool locked) {
    msg.add(inserted ? "CD-ROM: inserted" : "CD-ROM: ejected");
    if (locked) msg.add(" (was locked by the X68000)");
}
// 前の媒体を外したあとで失敗して、装置が空になったとき (MenuHost::changeCd() の -2)。名前が長くても
// 「装置は空」が切れないよう、先に書く
inline void menuCdEmptyText(MenuText& msg, const char* name) { msg.add("drive is empty: cannot load ").add(name); }

// ページの分け方 (#651)。CLASSIC は 1 ページに並べる今までの形、PAGES はよく使う項目だけを主のページに残す形
enum MenuLayout { MENU_LAYOUT_CLASSIC, MENU_LAYOUT_PAGES };
// 操作の案内に出すキーの名前 (最後に使った機器に合わせる)。PAD_SONY は、○ が決定で × が戻る。PAD_SONY_CROSS はその逆
// (joy_menu_ok=cross)
enum MenuGuide { MENU_GUIDE_KEYBOARD, MENU_GUIDE_PAD, MENU_GUIDE_PAD_SONY, MENU_GUIDE_PAD_SONY_CROSS };

struct MenuTime {
    int year, month, day, hour, minute;
};

class MenuHost {
public:
    virtual ~MenuHost() {}
    // ページの分け方 (開いている間は変えない)
    virtual MenuLayout menuLayout() const { return MENU_LAYOUT_CLASSIC; }
    virtual MenuGuide menuGuide() const { return MENU_GUIDE_KEYBOARD; }
    // 操作 (値の変更、ディスクの入れ替え、保存、Restart など) の前に呼ぶ。action は MenuAction。
    // カーソルの移動と、ファイルの一覧を開く / 閉じるのは操作に数えない
    virtual void beginAction(int action) { (void)action; }
    // 一覧の根 (ベアメタル版は起動したドライブの /、ホスト版は --image-dir) の下のフォルダ dir ("" なら根、でなければ
    // "pix68k/games/" のように / で終わる相対パス。.. は含まない) にある、kind のイメージのファイルとフォルダを list に足す
    // (menuAddEntry())。フォルダを開けなければ false
    virtual bool listFiles(MenuFileKind kind, const char* dir, MenuFileList& list) = 0;
    // 一覧の根の名前 (フォルダの行に、いまのフォルダの前に付けて出す。/ で終わる)
    virtual const char* imageRootName() { return "/"; }
    // 一覧を初めて開くフォルダ (根からの相対パス。ベアメタル版は "pix68k/")
    virtual const char* imageHomeDir() { return ""; }
    // 設定の値 (イメージのパス) を、一覧の根からの相対パスにして out に入れる (根の中でなければ false)。
    // 一覧を開いたときに、入っているイメージのフォルダから始めるため
    virtual bool toListPath(const char* value, char* out, size_t size) {
        if (value[0] == '/') return false;
        copyString(out, size, value);
        return true;
    }
    // 一覧の根からの相対パスを、設定の値にする (ベアメタル版は /pix68k/ の下なら /pix68k/ からの相対パス、
    // ほかは / から始まるパス)
    virtual void fromListPath(const char* path, char* out, size_t size) { copyString(out, size, path); }
    // フロッピーディスクを入れ替える (name が空なら取り出す)。失敗したら false と msg (英語の短い文)
    virtual bool insertDisk(int drive, const char* name, MenuText& msg) = 0;
    // いまドライブに入っているイメージの名前 (なければ空)
    virtual const char* diskName(int drive) = 0;
    // X68000 のソフトが排出したので、イメージはつないであるが、X68000 からは空に見えるか
    virtual bool diskEjected(int drive) {
        (void)drive;
        return false;
    }
    // CD-ROM 装置の媒体を、動かしたまま入れ替える (name が空なら取り出す)。1 なら入れ替えた、0 なら CD-ROM 装置を
    // つないでいない (次の起動から)、-1 なら失敗 (msg に英語の短い文。入っている媒体はそのまま)、
    // -2 なら、前の媒体を外したあとで失敗した (msg に英語の短い文。装置は空になった)。
    // X68000 が取り出しを禁止していても入れ替える。そのときは、禁止されていたことを msg に入れる
    virtual int changeCd(const char* name, MenuText& msg) {
        (void)name;
        (void)msg;
        return 0;
    }
    // X68000 をリセットする (電源を入れ直したのと同じ)
    virtual void resetMachine() = 0;
    virtual bool saveState(int slot, MenuText& msg) = 0;
    virtual bool loadState(int slot, MenuText& msg) = 0;
    // スロットの中身 (platform/state_files.h の stateFilesPresent())。0 なら分からない
    enum : unsigned { STATE_KNOWN = 1, STATE_USED = 2, STATE_BACKUP = 4 };
    virtual unsigned stateFiles(int slot) {
        (void)slot;
        return 0;
    }
    // スロットのステート (state<N>.p68) を保存した日時。分からなければ false (Raspberry Pi には時計がなく、ベアメタル版で書いたファイルに日時は付かない)
    virtual bool stateTime(int slot, MenuTime& t) {
        (void)slot, (void)t;
        return false;
    }
    // ステートを読み込む前の X68000 を覚えていて、undoLoad() で戻せるか (電源を切るまで)
    virtual bool hasLoadUndo() { return false; }
    // 読み込む前の X68000 に戻す (もう一度呼べば、戻す前に戻る)
    virtual bool undoLoad(MenuText& msg) {
        msg.add("no load to undo");
        return false;
    }
    // 減らない時刻 (ミリ秒)。State のページに入った直後の Load state を受けないために使う (Menu::settled())。0 なら、時刻を見ない
    virtual uint64_t clockMs() { return 0; }
    // スロットのステートと、上書きする前の控えを入れ替える (もう一度呼べば元に戻る)。動いている X68000 は変えない
    virtual bool swapState(int slot, MenuText& msg) {
        (void)slot;
        msg.add("no backup");
        return false;
    }
    // 設定を保存する
    virtual bool saveSettings(const Settings& s, MenuText& msg) = 0;
    // 電源を入れ直して設定を反映する。戻ったら (ホスト版はメニューを閉じたあとに作り直す) true
    virtual bool restart(const Settings& s, MenuText& msg) = 0;
    // restart() が、設定を保存してから電源を入れ直すか (ベアメタル版は pix68k.cfg に書く。ホスト版は書かずに作り直す)。
    // メニューの「Restart」を「Save and restart」と出すかを決める
    virtual bool restartSaves() const { return false; }
    // エミュレータを終われるか (メニューに「Quit」を出すか)。終われるのはホスト版だけ。環境は Menu::quitRequested() を見て終わる
    virtual bool hasQuit() const { return false; }
    // s を保存すると、保存してある設定から変わるか (実際に書くときと同じ比べ方。入れ替えた FD や、前に「Close without
    // saving」で閉じたときの、すぐ反映された変更も入る)。再起動の項目に「save」と出すかを決める
    virtual bool wouldSave(const Settings& s) const {
        (void)s;
        return false;
    }
    // 前の保存で書けたかを確かめられず、ファイルの値が分からない項目があるか。あれば、値を元に戻しても「変更なし」としない
    virtual bool saveUncertain() const { return false; }
    // 動いている起動の組み合わせ (pix68k-<名前>.cfg) の名前 (空なら pix68k.cfg だけ)。組み合わせを選べない環境と、
    // 組み合わせが 1 つもないときは nullptr (「Boot profile」の項目を出さない)。描くたびに聞くので、ファイルは見ないこと
    virtual const char* bootProfile() const { return nullptr; }
    // 組み合わせの一覧 (名前と題) を list に足す (「Boot profile」を選んだときだけ呼ぶ)。読めなければ false
    virtual bool listProfiles(ProfileList& list) {
        (void)list;
        return false;
    }
    // restart() と同じことをして、次の起動を組み合わせ name (空なら pix68k.cfg だけ) にする。次の起動の組み合わせを書けなければ
    // false と msg (設定は保存してあることがある。再起動しない)。save が false なら、設定は保存せずに再起動する
    virtual bool restartWithProfile(const Settings& s, const char* name, bool save, MenuText& msg) {
        (void)s;
        (void)save;
        (void)name;
        (void)msg;
        return false;
    }
    // 設定を新しい組み合わせに保存できるか (「Save settings」で保存先を選ばせる)。できなければ、すぐ saveSettings() を呼ぶ
    virtual bool canSaveProfile() const { return false; }
    // 組み合わせ name のファイルがあるか。確かめられなければ (SD カードを読めないなど) UNKNOWN で、そのときは保存しない
    virtual ProfileFound findProfile(const char* name) {
        (void)name;
        return ProfileFound::NO;
    }
    // 設定を組み合わせ name (題は title、UTF-8) に保存し、それを動いている組み合わせにする (bootProfile() も変わる)。
    // 元のファイルは変えない。同じ名前のファイルがあれば、replace (置き換えてよいと確かめた) のときだけ置き換える。確かめたのは、
    // 直前の findProfile() が YES を返したファイル
    // 保存できなければ false と msg
    virtual bool saveSettingsAs(const Settings& s, const char* name, const char* title, bool replace, MenuText& msg) {
        (void)replace;
        (void)s;
        (void)name;
        (void)title;
        (void)msg;
        return false;
    }
    // この環境の CPU (68030 / 68060 が使えるか)
    virtual bool has020() const { return x68k::Config::has020(); }
    // 画面の出し方 (video_scale=、video_filter=) をメニューで変えられるか
    virtual bool hasVideo() const { return false; }
    // モニタの枠 (video_filter= の cz-600de / cz-600db) をメニューで選べるか (ホスト版は使わない)
    virtual bool hasBezel() const { return false; }
    // 枠 filter (CRT_BEZEL_DE か CRT_BEZEL_DB を含む) の絵を使えるか (ベアメタル版は初めて聞かれたときに読む)。
    // 聞くのは Bezel で枠を替えるときと、Display の行に枠の名前を出すかを決めるときだけ。ほかの項目 (Scale や効果) は
    // 聞かない (設定に枠があって絵が読めなくても、枠なしで写しているので、変えられるようにする)
    virtual bool bezelAvailable(int filter) const {
        (void)filter;
        return true;
    }
    // video_filter= の CRT_ARCADE をメニューに出すか (計算が間に合う機種だけ。出さなければ、設定にあっても掛けない)
    virtual bool hasArcadeCrt() const { return true; }
    // video_scale= の scale と video_filter= の filter の組み合わせを、この環境で選べるか
    virtual bool videoAllowed(int scale, int filter) const {
        (void)scale;
        (void)filter;
        return true;
    }
    // メニューで画面の出し方を変えた (すぐに反映する。同じキーの列でメニューが閉じても、閉じる前に呼ぶ)
    virtual void videoChanged(int scale, int filter) {
        (void)scale;
        (void)filter;
    }
    // メニューで arcade_crt_glow= を変えた (すぐに反映する。呼ぶ時機は videoChanged() と同じ)
    virtual void arcadeGlowChanged(int glow) { (void)glow; }
    // 拡大と縮小の補間 (scale_up= と scale_down=) をメニューで変えられるか (ホスト版だけ。hasVideo() も true のとき)
    virtual bool hasResample() const { return false; }
    // メニューで scale_up= / scale_down= を変えた (すぐに反映する。呼ぶ時機は videoChanged() と同じ)
    virtual void resampleChanged(int up, int down) {
        (void)up;
        (void)down;
    }
    // 音のミキサー (Sound mixer。#300) をメニューに出すか
    virtual bool hasMixer() const { return false; }
    // メニューで音量 (vol_*=) を変えた (すぐに反映する。group は Settings::volume の添字、dB は -40 から 12 か
    // Settings::VOLUME_OFF)
    virtual void volumeChanged(int group, int dB) {
        (void)group;
        (void)dB;
    }
    // ミキサーの画面に出す、音の様子。メニューを開く前の 10 秒ほどの値 (メニューを開いている間、X68000 は止まっていて
    // 音は進まない)。分からなければ false
    struct SoundInfo {
        // 音源ごとの最大 (16 ビットいっぱいを 100 とした %。音量を掛けたあと。つないでいない音源は -1)。
        // 並びは Settings::volume と同じ。最後 (全体) は、全部を足して止める前の最大
        int peak[Settings::VOLUMES];
        unsigned clipped; // 全部を足して 16 ビットを超え、止めたフレームの数
        char sources[48]; // 使える音源 (「OPM ADPCM MERC(PCM+OPN3) MIDI:MT-32」のような 1 行)
    };
    virtual bool soundInfo(SoundInfo& info) {
        (void)info;
        return false;
    }
    // メニューで画面の隅の数字 (osd=) を変えた (すぐに反映する。呼ぶ時機は videoChanged() と同じ)
    virtual void osdChanged(int osd) { (void)osd; }
    // 画面の右下の使用率のバー (osd_bars=。platform/osd_bars.h) をメニューで切り替えられるか (ベアメタル版だけ)
    virtual bool hasOsdBars() const { return false; }
    // HDMI の解像度 (hdmi_mode=) を選べるか (ベアメタル版の Pi 5 だけ)。再起動してから反映する
    virtual bool hasHdmiMode() const { return false; }
    // メニューで osd_bars= を変えた (すぐに反映する。呼ぶ時機は videoChanged() と同じ)
    virtual void osdBarsChanged(int on) { (void)on; }
    // 音を USB DAC などに出せるか (usb_audio=。ベアメタル版の Pi 4 / Pi 400 / Pi 5 だけ)
    virtual bool hasUsbAudio() const { return false; }
    // メニューで usb_audio= を変えた (すぐに反映する)
    virtual void usbAudioChanged(int on) { (void)on; }
    // メニューで cyber_swap= / cyber_invert_y= (サイバースティックにしたポートの、スティックの入れ替えと上下の反転) を変えた
    // (すぐに反映する)
    virtual void cyberOptionsChanged(int swap, int invertY) {
        (void)swap;
        (void)invertY;
    }
    // メニューで cursor_numpad= (カーソルキーをテンキーの 8 / 2 / 4 / 6 として送る) を変えた (すぐに反映する)
    virtual void cursorNumpadChanged(int on) { (void)on; }
    // ソニーのゲームパッドのメニューの決定のボタン (joy_menu_ok=) の項目を出すか (ホスト版だけ)
    virtual bool hasJoyMenuOk() const { return false; }
    // メニューで joy_menu_ok= を変えた (すぐに反映する。0 circle、1 cross)
    virtual void joyMenuOkChanged(int cross) { (void)cross; }
    // ゲームパッドのボタンの並びを決める画面 (platform/pad_setup.h) をメニューに出すか (ベアメタル版だけ)
    virtual bool hasPadSetup() const { return false; }
    // メニューで選んだ。メニューは閉じるので、閉じたあとに画面を開く
    virtual void startPadSetup() {}
    // Wi-Fi のページ (#449。platform/menu_wifi.h)。Wi-Fi を入れたカーネルだけが返す (nullptr なら項目を出さない)
    virtual WifiHost* wifiHost() { return nullptr; }
    // Bluetooth のページ (#525。platform/menu_bt.h)。内蔵の Bluetooth を使える機種のカーネルだけが返す (nullptr なら項目を出さない)
    virtual BtMenuHost* btMenuHost() { return nullptr; }
    // ドライブに入っているのが、実物のフロッピーディスクドライブ (USB-FDD) から読んだディスクか (platform/real_floppy.h)。
    // そうなら、メニューに「Save FD<N> image」を出す
    virtual bool hasRealFloppy(int drive) const {
        (void)drive;
        return false;
    }
    // 実物のドライブから読んだディスクを、イメージのファイルに書き出す (同じ名前があれば上書きしない)。
    // 結果は msg (英語の短い文)。書き出したか、同じものがもうあれば true
    virtual bool saveFloppyImage(int drive, MenuText& msg) {
        (void)drive;
        (void)msg;
        return false;
    }
    // XDF のイメージを実物のディスク (USB-FDD) に書き戻せるか (pix68k.cfg の experimental_usb_fdd_write= で許したときだけ。
    // platform/floppy_restore.h)。許したドライブの番号。なければ -1
    virtual int floppyWriteUnit() const { return -1; }
    // 書く前の準備: 今のディスクを全部読み、控えをファイルに残す (1 分ほどかかる。進みは Menu::showProgress() で出す)。
    // true なら、info の行を見せて、書いてよいかを尋ねる
    struct FloppyWriteInfo {
        static constexpr int LINES = 8;
        static constexpr size_t TEXT = 136; // 枠の幅 (Menu::COLS 桁) の UTF-8 が入る大きさ
        char line[LINES][TEXT];
        int count = 0;
        // 読めないセクタがあり、控えが欠けている。bad の行を見せて、欠けたまま書いてよいかを先に尋ねる
        static constexpr int BAD_LINES = 10;
        bool partial = false;
        char bad[BAD_LINES][TEXT];
        int badCount = 0;
        void add(const char* s) {
            if (count < LINES) copyString(line[count++], TEXT, s);
        }
        void addBad(const char* s) {
            if (badCount < BAD_LINES) copyString(bad[badCount++], TEXT, s);
        }
    };
    virtual bool prepareFloppyWrite(const char* name, FloppyWriteInfo& info, MenuText& msg) {
        (void)name;
        (void)info;
        (void)msg;
        return false;
    }
    // 準備したものを書き、読み戻して比べる。準備はここで終わる。acceptPartial は、控えが欠けたまま書くことを認めたか
    virtual bool runFloppyWrite(bool acceptPartial, MenuText& msg) {
        (void)acceptPartial;
        (void)msg;
        return false;
    }
    // 書かずに、準備したものを捨てる
    virtual void cancelFloppyWrite() {}
    // 更新 (#369) で残した前の版の名前。戻せなければ nullptr (項目を出さない)。rollBack() が true なら再起動する
    virtual const char* rollbackVersion() const { return nullptr; }
    // Pi だけで更新する機能 (#438) の「Check for update」。調べられる (ネットワークが使える) なら hasUpdateCheck()。
    // updateInfo() は、最後に調べた結果を項目の横に出す短い文 ("v0.2.6 available" など。まだなら nullptr)。
    // 調べるのは数秒かかるので、選んだときは「調べている」と出すだけにし、環境が画面を描いたあとで
    // Menu::takeUpdateCheck() を見て調べ、Menu::updateChecked() で結果を渡す
    virtual bool hasUpdateCheck() const { return false; }
    virtual const char* updateInfo() const { return nullptr; }
    // 調べて新しい版があったら、その版の名前 (「Update」の項目を出す。なければ nullptr)。updateNote() は、確かめるページに出す
    // 注意書き (新しい版が起動しなかったときにどうなるか)。startUpdate() は更新を始める: 始められたら true で、
    // 進み具合と結果は環境が Menu::updateChecked() で出し、書き終えたら Menu::restartAfterUpdate() を呼ぶ
    virtual const char* updateVersion() const { return nullptr; }
    virtual const char* updateNote() const { return ""; }
    virtual bool startUpdate(MenuText& msg) {
        (void)msg;
        return false;
    }
    virtual bool rollBack(MenuText& msg) {
        (void)msg;
        return false;
    }
    // MIDI の行き先 (Settings::midiOut の値) をこの環境で選べるか (Pi 3 の sc55 と usb、ホスト版の uart と usb、ベアメタル版の host は選べない)
    virtual bool hasMidiOut(int out) const {
        (void)out;
        return true;
    }
    // つながっている USB MIDI の機器 (見つけた順の i 番目、0 から) の USB の ID と、機器が返した製品名 (なければ
    // 空。そのまま渡してよい。使う側が usbProductName() を通す)。なければ false。midi_out=usb を選べる環境だけが返す
    static constexpr int USB_MIDI_MAX = 8;
    struct UsbMidiId {
        uint16_t vendor, product;
        char name[64];
    };
    virtual bool usbMidiDevice(int i, UsbMidiId& id) const {
        (void)i;
        (void)id;
        return false;
    }
};

// ---------------------------------------------------------------- メニュー

class Menu {
public:
    static constexpr int COLS = 48; // メニューの枠の幅 (文字)
    static constexpr int MAX_ROWS = 44; // ページに分けない並びの主のページは、項目が全部出ると 68000 で 42 行
    // 1 行の文字列のバイト数の上限 (0 を含む)。ファイル名は UTF-8 なので、1 桁に 3 バイト (半角カタカナ) まで入るようにする
    static constexpr int LINE_BYTES = COLS * 3 + 1;
    // 開いたときの状態の行 (操作の説明)。拡張ボードのページでは、Esc が主のページに戻るので、HELP_BOARDS に替えて出す
    static constexpr const char* HELP = "Arrows: select/change  Enter: OK  Esc: close";
    static constexpr const char* HELP_BOARDS = "Arrows: select/change  Enter: OK  Esc: back";

    explicit Menu(MenuHost& host) : host_(host), status_(statusBuf_, sizeof statusBuf_) {}

    // 開く。running はいま動いている設定、saved は保存してある (次に起動したときの) 設定
    void open(const Settings& running, const Settings& saved) {
        running_ = running;
        pending_ = saved;
        // フロッピーディスクはいま入っているものを出す (メニューの外で替わることはない)
        for (int d = 0; d < 2; d++) copyString(pending_.fd[d], Settings::PATH_SIZE, host_.diskName(d));
        // 画面の拡大もすぐに反映する項目なので、いまの値を出す (画面の隅の数字と右下のバーも同じ)
        pending_.videoScale = running.videoScale;
        pending_.videoFilter = running.videoFilter;
        pending_.arcadeGlow = running.arcadeGlow;
        pending_.scaleUp = running.scaleUp;
        pending_.scaleDown = running.scaleDown;
        pending_.osd = running.osd;
        pending_.osdBars = running.osdBars;
        pending_.usbAudio = running.usbAudio;
        pending_.cyberSwap = running.cyberSwap;
        pending_.cyberInvertY = running.cyberInvertY;
        pending_.cursorNumpad = running.cursorNumpad;
        pending_.joyMenuOk = running.joyMenuOk;
        // 音量もすぐに反映する (保存しないで閉じたあとに開き直したら、いま鳴っている音量を出す)
        for (int i = 0; i < Settings::VOLUMES; i++) pending_.volume[i] = running.volume[i];
        copyString(midiDeviceOpened_, sizeof midiDeviceOpened_, saved.midiUsbDevice);
        open_ = true;
        prompt_ = false;
        // 保存してある値は saved から (すぐ反映される設定は、上で pending_ をいまの値に替えてあるので)
        for (int i = 0; i < kSettingKeyCount; i++) {
            openHash_[i] = keyHash(pending_, kSettingKeys[i]);
            savedHash_[i] = keyHash(saved, kSettingKeys[i]);
        }
        page_ = MAIN;
        depth_ = 0;
        cursor_ = 0;
        restoreCursor();
        status_.clear();
        status_.add(HELP);
        restartPending_ = false;
        quitPending_ = false;
        updateCheckPending_ = false;
        midiHint_ = nullptr;
        if (WifiHost* w = host_.wifiHost()) wifi_.refresh(*w);
        if (BtMenuHost* b = host_.btMenuHost()) bt_.refresh(*b);
    }
    void close() {
        cancelWrite();
        leaveWifi();
        open_ = false;
    }
    // 開いている間、環境が 0.5 秒ごとに呼ぶ。描き直すなら true (Wi-Fi のページは様子と走査の結果を読み直す)
    bool tick() {
        // 保存と再起動の確かめを出している間は読み直さない (状態の行に出した、再起動できない理由を書き換えないように)
        if (prompt_) return false;
        if (open_ && page_ == BLUETOOTH) {
            if (BtMenuHost* b = host_.btMenuHost()) {
                bt_.refresh(*b);
                bt_.settle(status_);
            }
            return true;
        }
        if (!open_ || page_ != WIFI) return false;
        if (WifiHost* w = host_.wifiHost()) {
            wifi_.refresh(*w);
            wifi_.settle(status_);
        }
        return true;
    }
    // 長くかかる操作 (実物のディスクへの書き込み) の進みを状態の行に出す。呼んだあとで描き直す
    void showProgress(const char* text) {
        status_.clear();
        status_.add(text);
    }
    bool isOpen() const { return open_; }
    // 画面を描き終えた (描くのに時間がかかる環境が、描くたびに呼ぶ)。State のページに入ってはじめてなら、settled() をここから数える
    void drawn() {
        if (quietUndrawn_) quietFrom_ = host_.clockMs();
        quietUndrawn_ = false;
    }
    // 「Restart」が選ばれた (ホスト版は閉じたあとに作り直す)
    bool restartRequested() const { return restartPending_; }
    // 「Quit」が選ばれた (閉じたあとに、ウィンドウを閉じたときと同じように終わる)
    bool quitRequested() const { return quitPending_; }
    // 「Check for update」を選んだあと、1 回だけ true (環境は、画面を描いてから調べる)
    bool takeUpdateCheck() {
        const bool wanted = updateCheckPending_;
        updateCheckPending_ = false;
        return wanted;
    }
    // 調べた結果や、更新の進み具合 (状態の行に出す文)
    void updateChecked(const char* text) {
        status_.clear();
        status_.add(text);
    }
    // 更新を書き終えた: メニューを閉じて再起動する (Restart と同じ。設定は保存しない)
    void restartAfterUpdate() {
        restartPending_ = true;
        open_ = false;
    }
    const Settings& pending() const { return pending_; }
    const char* status() const { return status_.str(); }

    // カーソルを動かすだけのキーか (描く側が、選んでいる行だけを描き直してよいかの目安。ページによっては値も変えるので、
    // 中身が変わっていないかは MenuPainter::movedRects() が確かめる)
    static bool movesOnly(uint8_t u) {
        return u == menu_key::UP || u == menu_key::DOWN || u == menu_key::PAGE_UP || u == menu_key::PAGE_DOWN || u == menu_key::HOME ||
               u == menu_key::END || (u >= 0x04 && u <= 0x27);
    }
    // キーを押した (USB HID の usage。mods は修飾キーのビット。Shift は Wi-Fi のパスワードの入力だけが見る)。閉じたら false
    bool key(uint8_t u, uint8_t mods = 0) {
        if (!open_) return false;
        rememberCursor(u);
        // 閉じる前の確かめを出している間は、どのページの上でも、キーはそちらが受ける (#536)
        if (prompt_) {
            promptKey(u);
            if (!open_) leaveWifi();
            return open_;
        }
        if (page_ == WIFI) {
            wifiKey(u, (mods & 0x22) != 0);
            if (!open_) leaveWifi();
            return open_;
        }
        if (page_ == BLUETOOTH) {
            btKey(u);
            return open_;
        }
        if (page_ == FILES) {
            fileKey(u);
            return open_;
        }
        if (page_ == PROFILES) {
            profileKey(u);
            return open_;
        }
        if (page_ == SAVE_NAME) {
            nameKey(u, (mods & 0x22) != 0);
            return open_;
        }
        if (page_ == WRITE) {
            writeKey(u);
            return open_;
        }
        if (paged() && jumpKey(u)) return open_;
        // 拡張ボードと画面の出し方のページでは、Esc (か BS) は主のページに戻る
        if (page_ != MAIN && (u == menu_key::ESC || u == menu_key::BACKSPACE)) {
            if (page_ == PROFILE_ASK) {
                host_.beginAction(MENU_ACTION_OTHER); // 書き戻せずに断った Yes の 2 度押しは、忘れてもらう
                status_.clear();
            }
            leavePage();
            restartHint(); // このページで「*」の項目を変えたら、主のページの案内も合わせる
            return open_;
        }
        const int n = itemCount();
        switch (u) {
        case menu_key::UP:
            cursor_ = (cursor_ + n - 1) % n;
            break;
        case menu_key::DOWN:
            cursor_ = (cursor_ + 1) % n;
            break;
        case menu_key::HOME:
        case menu_key::PAGE_UP:
            cursor_ = 0;
            break;
        case menu_key::END:
        case menu_key::PAGE_DOWN:
            cursor_ = n - 1;
            break;
        case menu_key::LEFT:
            change(item(cursor_), -1);
            restartHint();
            break;
        case menu_key::RIGHT:
            change(item(cursor_), 1);
            restartHint();
            break;
        case menu_key::ENTER:
        case menu_key::KP_ENTER: {
            const Item it = item(cursor_);
            if (it == I_CLOSE) {
                // Esc と同じ (activate() は状態の行を先に消す。出ていた知らせを、確かめの下にも出せるように)
                host_.beginAction(MENU_ACTION_OTHER);
                requestClose();
                break;
            }
            activate(it);
            if (open_ && !prompt_ && it != I_SAVE_SETTINGS) restartHint(); // Save settings の結果の文は残す
            break;
        }
        case menu_key::ESC:
        case menu_key::BACKSPACE:
            requestClose();
            break;
        default:
            if (isMenuKey(u, true)) requestClose();
            break;
        }
        return open_;
    }

    // ---- 描く ----
    // pixels (XRGB8888、1 行 pitch 画素) の width x height の真ん中に描く。下の画面は暗くする。
    // 入りきらなければ文字の数を減らす (幅) か、選んでいる行が見えるように一部だけ出す (高さ。最後の 2 行の「*」の説明
    // (か空行) と状態の行は残す)。文字の倍率は、どのページでも主のページの行の数で決める (ページを移っても変わらない)。
    // 書く画素には opaque を OR する (ベアメタルのフレームバッファはアルファを 0xff にする)。
    // 文字列は UTF-8。半角カタカナと全角 (ファイル名の日本語) は cgrom (CGROM の写し、cgromSize バイト) の字で描く
    // (platform/text_cells.h。cgrom がなければ半角カタカナは「?」、全角は豆腐)
    void draw(uint32_t* pixels, int pitch, int width, int height, uint32_t opaque = 0, const uint8_t* cgrom = nullptr,
              size_t cgromSize = 0) const {
        if (!open_ || width < 16 || height < 16) return;
        char lines[MAX_ROWS][LINE_BYTES];
        int hl = -1;
        int rows = buildLines(lines, hl);
        // 大きな画面では文字を 2 倍、3 倍にする
        const int scaleRows = mainRows();
        int scale = 1;
        while (scale < 3 && (COLS + 2) * 8 * (scale + 1) <= width && (scaleRows + 2) * 16 * (scale + 1) <= height)
            scale++;
        int cols = COLS;
        if ((cols + 2) * 8 * scale > width) cols = width / (8 * scale) - 2;
        if (cols < 4) cols = width / (8 * scale);
        int fit = height / (16 * scale) - 2;
        if (fit < 1) fit = height / (16 * scale);
        if (fit < 1) return;
        // 高さが足りなければ、最後の FOOTER 行は残し、その上の行は、選んでいる行が入るように出す範囲を動かす
        // (主のページは 68000 のベアメタル版で 32 行あり、960x540 では 31 行、768x512 では 30 行、640x480 や 720x480 では 28 行しか出せない)
        const int footer = rows > fit && fit > FOOTER ? FOOTER : 0;
        const int body = rows - footer, bodyFit = fit - footer;
        int first = 0, shownBody = body;
        if (body > bodyFit) {
            shownBody = bodyFit;
            if (hl >= 0 && hl >= bodyFit) first = hl - bodyFit + 1;
            if (first + shownBody > body) first = body - shownBody;
        }
        const int shown = shownBody + footer;
        const int boxW = (cols + 2) * 8 * scale, boxH = (shown + 1) * 16 * scale;
        const int x0 = (width - boxW) / 2 > 0 ? (width - boxW) / 2 : 0;
        const int y0 = (height - boxH) / 2 > 0 ? (height - boxH) / 2 : 0;
        const int x1 = x0 + boxW < width ? x0 + boxW : width, y1 = y0 + boxH < height ? y0 + boxH : height;
        // 下の画面を暗くし、枠を描く
        for (int y = y0; y < y1; y++) {
            uint32_t* row = pixels + (size_t)y * pitch;
            for (int x = x0; x < x1; x++) {
                const bool border = y == y0 || y == y1 - 1 || x == x0 || x == x1 - 1;
                row[x] = (border ? 0xc0c0c0u : ((row[x] >> 3) & 0x1f1f1fu) + 0x101028u) | opaque;
            }
        }
        for (int r = 0; r < shown; r++) {
            const int li = r < shownBody ? first + r : body + (r - shownBody);
            const int ty = y0 + (8 + r * 16) * scale;
            const bool sel = li == hl;
            if (sel) {
                for (int y = ty; y < ty + 16 * scale && y < y1 - 1; y++) {
                    uint32_t* row = pixels + (size_t)y * pitch;
                    for (int x = x0 + 4 * scale; x < x1 - 4 * scale; x++) row[x] = 0x2050b0u | opaque;
                }
            }
            const uint32_t color = li == 0 ? 0xffe080u : (lines[li][0] == '-' ? 0x909090u : 0xffffffu);
            drawText(pixels, pitch, x1, y1, x0 + 8 * scale, ty, lines[li], cols, scale, color | opaque, cgrom, cgromSize);
        }
    }

    // draw() と同じ。half が 0 でなければ (stereo=sbs で左右に並べた絵を出しているとき。osd.h の osdStereoHalf())、
    // 左端から幅 half と、half 画素右から幅 half を 1 つずつの画面とみなして、左右の目の両方に同じメニューを描く
    void drawHalves(uint32_t* pixels, int pitch, int width, int height, int half, uint32_t opaque = 0,
                    const uint8_t* cgrom = nullptr, size_t cgromSize = 0) const {
        if (half <= 0 || half * 2 > width) {
            draw(pixels, pitch, width, height, opaque, cgrom, cgromSize);
            return;
        }
        draw(pixels, pitch, half, height, opaque, cgrom, cgromSize);
        draw(pixels + half, pitch, half, height, opaque, cgrom, cgromSize);
    }

    // UTF-8 の文字列 s を maxChars 桁 (全角は 2 桁) まで描く。入りきらなければ最後を「…」にする (layoutLine())。
    // x の右端と y の下端 (xmax、ymax) を超える分は描かない
    static void drawText(uint32_t* pixels, int pitch, int xmax, int ymax, int x, int y, const char* s, int maxChars,
                         int scale, uint32_t color, const uint8_t* cgrom = nullptr, size_t cgromSize = 0) {
        uint16_t cells[COLS + 2];
        if (maxChars > COLS) maxChars = COLS;
        const int n = layoutLine(s, cells, maxChars);
        drawCells(pixels, pitch, xmax, ymax, x, y, cells, n, scale, color, cgrom, cgromSize);
    }

    // テスト用: 選んでいる項目の名前
    const char* currentLabel() const {
        if (prompt_) return promptLabel(promptCursor_);
        if (page_ == FILES) return "files";
        if (page_ == PROFILES) return profileRowName(profileCursor_);
        if (page_ == SAVE_NAME) return nameKeyLabel();
        if (page_ == WRITE) return writeYes_ ? "Yes" : "No";
        if (page_ == WIFI) return wifi_.currentLabel(labelBuf_, sizeof labelBuf_);
        if (page_ == BLUETOOTH) return bt_.currentLabel(labelBuf_, sizeof labelBuf_);
        return label(item(cursor_));
    }
    // テスト用: 選んでいる項目の値の文字 (メニューの行の、名前の右に出すもの)。buf に入れて返す
    const char* currentValue(char* buf, size_t size) const {
        MenuText t(buf, size);
        if (page_ != FILES && page_ != WRITE && page_ != PROFILES && page_ != SAVE_NAME) value(item(cursor_), t);
        return t.str();
    }
    bool inFileList() const { return page_ == FILES; }
    bool inProfileList() const { return page_ == PROFILES; }
    bool inNameEditor() const { return page_ == SAVE_NAME; }
    const char* newProfileName() const { return newName_; }   // 打っている名前
    const char* newProfileTitle() const { return newTitle_; } // 新しい組み合わせの題
    bool inWifi() const { return page_ == WIFI; }
    bool inBluetooth() const { return page_ == BLUETOOTH; }
    // 閉じる前の確かめ (保存していない変更、再起動しないと反映されない変更があるとき) を出しているか
    bool inLeavePrompt() const { return prompt_; }
    const MenuWifi& wifiForTest() const { return wifi_; }
    // いまのページの行 (試験用。MAX_ROWS 行まで)。hl はカーソルの行
    int linesForTest(char (*lines)[LINE_BYTES], int& hl) const { return buildLines(lines, hl); }
    int stateSlot() const { return slot_; }
    // 項目 it を出すページがあるか (試験用。ページに分ける並びに、足した項目を入れ忘れていないかを見る)
    static bool placedForTest(int it, MenuLayout layout) {
        for (int p = 0; p < PAGE_COUNT; p++) {
            const uint8_t* list = pageItems((Page)p, layout);
            if (list == nullptr && pageOf((Item)it) == p) return true;
            for (; list != nullptr && *list != I_COUNT; list++)
                if (*list == it) return true;
        }
        return false;
    }

    // ---- 絵で描くメニュー (platform/menu_paint.h。#651) のための、いまのページの中身 ----
    // 文字の行 (buildLines()) と同じ項目を同じ順に並べ、名前と値を分けて渡す。描き方は使う側が決める。
    // 大きい (約 13KB) ので、ベアメタル版はスタックに置かない
    struct ViewRow {
        // INPUT は打っている字 (value。item が 0 なら見せるだけ)。KEYS は字の一覧の 1 行 (label の 1 字ずつ)、BUTTONS は「|」で区切った label を並べた
        // 1 行で、どちらも selected なら item が選んでいる列
        enum Kind : uint8_t { ITEM, SPECIAL, UP, FOLDER, FILE, PROMPT, NOTE, INPUT, KEYS, BUTTONS };
        Kind kind = ITEM;
        int item = -1;        // ITEM なら Item
        bool changed = false; // 「*」(Restart で反映する変更)
        bool selected = false;
        bool dim = false;     // 選んでも何も起きない (空のスロットの Load state など)。字を暗くする
        bool adjustable = false; // ←→ で値が変わる
        char label[LINE_BYTES] = {};
        char value[LINE_BYTES] = {};
    };
    struct View {
        // TEXT は、名前と値に分けていないページ (Wi-Fi、Bluetooth、Write XDF)。rows の label に文字の行をそのまま入れる。
        // NAME は、字の一覧から選んで名前を打つページ
        enum Kind : uint8_t { ITEMS, FILES, PROMPT, TEXT, NAME };
        Kind kind = ITEMS;
        int page = 0;             // Page
        int fileKind = 0;         // FILES: MenuFileKind
        bool fileWrite = false;   // FILES: USB-FDD に書くイメージを選んでいる
        char title[LINE_BYTES] = {};
        char sub[LINE_BYTES] = {};    // 見出しの下 (ファイルの一覧はいまのフォルダ、ミキサーは使える音源)
        char note[LINE_BYTES] = {};   // 項目の下 (「* = applied after Restart」など)
        char status[LINE_BYTES] = {}; // 状態の行
        const char* help = "";        // 選んでいる項目の説明
        bool restartNeeded = false;   // 再起動しないと反映されない変更がある
        MenuGuide guide = MENU_GUIDE_KEYBOARD;
        int count = 0;
        int first = 0;   // FILES: rows[0] が一覧の何行目か
        int total = 0;   // 行の数 (FILES は一覧の全部)
        int pinned = 0;  // 最後のこの数の行 (質問と答え) は必ず見せる。入りきらなければ、ほかの行を減らして数を出す
        ViewRow rows[MAX_ROWS];
    };
    void buildView(View& v) const {
        v.count = v.first = v.total = v.pinned = 0;
        v.title[0] = v.sub[0] = v.note[0] = v.status[0] = 0;
        v.page = page_;
        v.fileKind = 0;
        v.fileWrite = false;
        auto row = [&](ViewRow::Kind kind) -> ViewRow* {
            if (v.count >= MAX_ROWS) return nullptr;
            ViewRow& r = v.rows[v.count++];
            r.kind = kind;
            r.item = -1;
            r.changed = r.selected = r.dim = r.adjustable = false;
            r.label[0] = r.value[0] = 0;
            return &r;
        };
        // 操作の案内 (矢印、Enter、Esc) は、描く側が出す
        const char* st = status_.str();
        // 「* changed: ...」は、見出しの右にずっと出す (restartNeeded) ので、状態の行には出さない
        if (strcmp(st, HELP) != 0 && strcmp(st, HELP_BOARDS) != 0 && strncmp(st, "* changed: ", 11) != 0) copyString(v.status, LINE_BYTES, st);
        v.help = "";
        v.restartNeeded = !prompt_ && anyChanged();
        v.guide = host_.menuGuide();
        if (prompt_) {
            v.kind = View::PROMPT;
            copyString(v.title, LINE_BYTES, promptKind_ == PROMPT_RESTART ? "Changes marked * need a restart" : "Changed settings are not saved");
            for (int i = 0; i < PROMPT_ROWS; i++) {
                ViewRow* r = row(ViewRow::PROMPT);
                copyString(r->label, LINE_BYTES, promptLabel(i));
                r->selected = i == promptCursor_;
            }
        } else if (page_ == FILES) {
            v.kind = View::FILES;
            v.fileKind = (int)fileKind_;
            v.fileWrite = fileWrite_;
            MenuText t(v.title, LINE_BYTES);
            if (fileWrite_) t.add("USB-FDD ").add((long)host_.floppyWriteUnit()).add(": choose an image to write");
            else if (fileKind_ == MenuFileKind::FLOPPY) t.add(fileDrive_ ? "FD1" : "FD0");
            else if (fileKind_ == MenuFileKind::CDROM) t.add("CD-ROM");
            else if (fileKind_ == MenuFileKind::SCSI_DISK) t.add("SC").add((long)fileDrive_);
            else t.add("HD0");
            if (!fileWrite_) t.add(": choose an image");
            copyString(v.sub, LINE_BYTES, folderLine_[0] == ' ' ? folderLine_ + 1 : folderLine_);
            const int total = fileRows();
            const int first = firstRow(fileCursor_, total, MAX_ROWS);
            v.first = first;
            v.total = total;
            const int last = first + MAX_ROWS < total ? first + MAX_ROWS : total;
            for (int i = first; i < last; i++) {
                ViewRow* r;
                if (i == 0) {
                    r = row(ViewRow::SPECIAL);
                    copyString(r->label, LINE_BYTES, fileWrite_ ? "Cancel" : fileKind_ == MenuFileKind::FLOPPY ? "Eject" : "None");
                } else if (isUpRow(i)) {
                    r = row(ViewRow::UP);
                    copyString(r->label, LINE_BYTES, "..");
                } else {
                    const int e = fileEntry(i);
                    r = row(files_.isDir(e) ? ViewRow::FOLDER : ViewRow::FILE);
                    copyString(r->label, LINE_BYTES, files_.name(e));
                }
                r->selected = i == fileCursor_;
            }
            if (files_.count() == 0) copyString(v.note, LINE_BYTES, "no image files found");
        } else if (page_ == PROFILES) {
            // 名前と題の一覧 (描き方と、動かして出す決まりはファイルの一覧と同じ)
            v.kind = View::FILES;
            copyString(v.title, LINE_BYTES, "Choose a boot profile");
            MenuText t(v.sub, LINE_BYTES);
            t.add("now: ").add(currentProfile());
            v.total = profileRows();
            v.first = firstRow(profileCursor_, v.total, MAX_ROWS);
            for (int i = v.first; i < v.total && i < v.first + MAX_ROWS; i++) {
                ViewRow* r = row(ViewRow::FILE);
                if (r == nullptr) break;
                copyString(r->label, LINE_BYTES, profileRowName(i));
                profileTitleText(i, r->value, LINE_BYTES);
                r->selected = i == profileCursor_;
            }
        } else if (page_ == SAVE_NAME) {
            v.kind = View::NAME;
            copyString(v.title, LINE_BYTES, "Name the new profile");
            ViewRow* r = row(ViewRow::INPUT);
            copyString(r->label, LINE_BYTES, "Name");
            copyString(r->value, LINE_BYTES, newName_);
            r = row(ViewRow::INPUT);
            r->item = 0; // 打てない (枠とカーソルを出さない)
            copyString(r->label, LINE_BYTES, "Title");
            copyString(r->value, LINE_BYTES, newTitle_);
            for (int i = 0; i < NAME_ROWS; i++) {
                r = row(i == NAME_BUTTONS ? ViewRow::BUTTONS : ViewRow::KEYS);
                copyString(r->label, LINE_BYTES, kNameKeys[i]);
                r->selected = i == nameRow_;
                r->item = r->selected ? nameCol_ : -1;
            }
        } else if (page_ == WRITE) {
            v.kind = View::TEXT;
            copyString(v.title, LINE_BYTES, "Write XDF (experimental)");
            const bool ask = askPartial() && !writeBusy_;
            for (int i = 0; i < (ask ? writeInfo_.badCount : writeInfo_.count); i++)
                copyString(row(ViewRow::NOTE)->label, LINE_BYTES, ask ? writeInfo_.bad[i] : writeInfo_.line[i]);
            if (!writeBusy_) {
                // 320 画素の幅にドットの字で入る長さにする
                copyString(row(ViewRow::NOTE)->label, LINE_BYTES, ask ? "Backup is INCOMPLETE. Go on?" : "Overwrite the whole disk?");
                ViewRow* no = row(ViewRow::PROMPT);
                copyString(no->label, LINE_BYTES, "No");
                no->selected = !writeYes_;
                ViewRow* yes = row(ViewRow::PROMPT);
                copyString(yes->label, LINE_BYTES, ask ? "Yes, without a full backup" : "Yes, overwrite the disk");
                yes->selected = writeYes_;
                v.pinned = 3;
            }
        } else if (page_ == WIFI || page_ == BLUETOOTH) {
            v.kind = View::TEXT;
            char lines[MAX_ROWS][LINE_BYTES];
            int hl = -1;
            const int n = buildLines(lines, hl);
            // 1 行目は見出し (選んだ SSID だけのページもある)、最後の 2 行は空行と状態の行。
            // 見出しの後ろの「(Esc: back)」は、下の操作の案内に出すので取る
            copyString(v.title, LINE_BYTES, lines[0]);
            char* esc = nullptr;
            for (char* p = v.title; (p = strstr(p, " (Esc: ")) != nullptr; p++) esc = p;
            if (esc != nullptr) {
                while (esc > v.title && esc[-1] == ' ') esc--;
                *esc = 0;
            }
            for (int i = 1; i < n - 2; i++) {
                if (lines[i][0] == 0) continue;
                ViewRow* r = row(ViewRow::NOTE);
                copyString(r->label, LINE_BYTES, lines[i]);
                r->selected = i == hl;
            }
        } else {
            v.kind = View::ITEMS;
            copyString(v.title, LINE_BYTES, page_ == BOARDS     ? "Expansion boards"
                                            : page_ == JOYSTICK ? "Input"
                                            : page_ == DISPLAY  ? "Display"
                                            : page_ == MIXER    ? "Sound mixer"
                                            : page_ == SYSTEM   ? "System"
                                            : page_ == DISKS    ? "Disks / SCSI"
                                            : page_ == STATE    ? "State"
                                            : page_ == SOUND    ? "Sound"
                                            : page_ == ROLLBACK ? "Roll back to the previous version?"
                                            : page_ == UPDATE   ? "Update to the new version?"
                                            : page_ == SAVE_TO  ? "Save settings"
                                                                : "pix68k");
            if (page_ == PROFILE_ASK) askProfileTitle(v.title, LINE_BYTES);
            if (page_ == SAVE_ASK) askReplaceTitle(v.title, LINE_BYTES);
            if (page_ == MAIN) {
                // 組み合わせを使っていれば、動いているものの名前も出す
                MenuText t(v.sub, LINE_BYTES);
                if (host_.bootProfile() != nullptr) t.add(currentProfile()).add(" / ");
                t.add("X68000 is paused");
            }
            if (page_ == MIXER && mixerKnown_) copyString(v.sub, LINE_BYTES, mixer_.sources);
            const int count = itemCount();
            for (int i = 0; i < count; i++) {
                const Item it = item(i);
                ViewRow* r = row(ViewRow::ITEM);
                if (r == nullptr) break;
                r->item = it;
                r->changed = changed(it);
                r->selected = i == cursor_;
                r->adjustable = adjustable(it);
                r->dim = (it == I_LOAD_STATE && !loadable()) || (it == I_UNDO_LOAD && !host_.hasLoadUndo()) ||
                         (it == I_SWAP_STATE && (stateFiles_ & MenuHost::STATE_KNOWN) && !(stateFiles_ & MenuHost::STATE_BACKUP));
                if (r->selected) v.help = it == I_MIDI_DEVICE ? midiDeviceHelp() : describe(it);
                copyString(r->label, LINE_BYTES, shownLabel(it));
                MenuText val(r->value, LINE_BYTES);
                value(it, val);
            }
            if (page_ == MIXER) {
                MenuText t(v.note, LINE_BYTES);
                if (mixerKnown_) t.add("%: peak in the last 10 s; clipped frames: ").add((long)mixer_.clipped);
            } else if (anyChanged()) {
                copyString(v.note, LINE_BYTES, "* = applied after Restart");
            }
        }
        if (v.kind != View::FILES) v.total = v.count;
    }

    enum Page { MAIN, FILES, BOARDS, DISPLAY, MIXER, WRITE, ROLLBACK, UPDATE, WIFI, BLUETOOTH, JOYSTICK, SYSTEM, DISKS, STATE, SOUND, PROFILES, PROFILE_ASK, SAVE_TO, SAVE_NAME, SAVE_ASK, PAGE_COUNT };
    enum Item {
        I_FD0, I_FD1, I_FD0_DUMP, I_FD1_DUMP, I_UFD_WRITE, I_HD0, I_CD, I_CPU, I_CLOCK, I_RAM, I_HIGH_MEM, I_LOCAL_MEM, I_MAX_SPEED,
        I_SCSI_EX, I_SC0, I_SC1, I_SC2, I_SC3, I_SC4, I_SC5, I_SC6, I_JOYSTICK, I_BOARDS, I_DISPLAY, I_MIXER, I_USB_AUDIO, I_OSD, I_OSD_BARS,
        I_WIFI, I_BLUETOOTH, I_SLOT, I_SAVE_STATE, I_LOAD_STATE, I_SWAP_STATE, I_UNDO_LOAD, I_RESET, I_SAVE_SETTINGS, I_UPDATE_CHECK, I_UPDATE_APPLY, I_ROLLBACK, I_PROFILE, I_RESTART, I_QUIT, I_CLOSE,
        // ページに分けるとき (menuLayout()) だけ使う項目
        I_DISKS, I_STATE, I_SOUND, I_SYSTEM, I_PAGE_BACK,
        // ここから拡張ボードのページの項目
        I_FPU_BOARD, I_MERCURY, I_NEPTUNE, I_MIDI, I_MIDI_OUT, I_MIDI_DEVICE, I_SPRITE_RAM, I_BACK,
        // ここから入力のページ (Input) の項目
        I_JOY1, I_JOY2, I_CYBER_SWAP, I_CYBER_INVERT_Y, I_CURSOR_NUMPAD, I_JOY_MENU_OK, I_PAD_SETUP, I_JOY_BACK,
        // ここから画面の出し方のページの項目
        I_SCALE, I_SCALE_UP, I_SCALE_DOWN, I_SCANLINE, I_CURVE, I_MASK, I_ARCADE_CRT, I_ARCADE_GLOW, I_BEZEL, I_HDMI_MODE, I_DISPLAY_BACK,
        // ここから音のミキサーのページの項目 (I_VOL_OPM からの並びは Settings::volume と同じ)
        I_VOL_OPM, I_VOL_ADPCM, I_VOL_MERCURY, I_VOL_YMF288, I_VOL_MIDI, I_VOL_CD, I_VOL_MASTER, I_MIXER_BACK,
        // 前の版に戻してよいかを尋ねるページ (はじめは No)
        I_ROLLBACK_NO, I_ROLLBACK_YES,
        // 更新してよいかを尋ねるページ (はじめは No)
        I_UPDATE_NO, I_UPDATE_YES,
        // 選んだ起動の組み合わせで再起動してよいかを尋ねるページ (はじめは No)
        I_PROFILE_NO, I_PROFILE_YES, I_PROFILE_DISCARD,
        // 設定の保存先を選ぶページ
        I_SAVE_OVER, I_SAVE_NEW, I_SAVE_BACK,
        // 同じ名前の組み合わせを置き換えてよいかを尋ねるページ (はじめは No)
        I_REPLACE_NO, I_REPLACE_YES, I_COUNT
    };

private:
    static constexpr int FOOTER = 2; // どのページも、最後の 2 行は「*」の説明 (か空行) と状態の行

    // 主のページの行の数 (見出し、空行、項目、「*」の説明、状態)。文字の倍率を決める (draw())
    int mainRows() const {
        int n = 4;
        for (int i = 0; i < I_COUNT; i++) n += usable((Item)i) && pageOf((Item)i) == MAIN ? 1 : 0;
        return n;
    }

    // CPU によって出さない項目がある (クロックは 68000 と 68060、外付け SCSI ボードは 68000、ハイメモリは 68030、
    // ローカルメモリは 68060 だけ)。
    // MIDI の行き先は、MIDI ボードをつなぐときだけ出す
    // 設定の値から決まる分 (どのページを開いているかは見ない)
    bool usable(Item it) const {
        switch (it) {
        // 実物のドライブ (USB-FDD) から読んだディスクが入っているときだけ出す
        case I_FD0_DUMP:
        case I_FD1_DUMP: return host_.hasRealFloppy(it - I_FD0_DUMP);
        case I_UFD_WRITE: return host_.floppyWriteUnit() >= 0;
        case I_CLOCK: return pending_.cpu == 68000 || pending_.cpu == 68060;
        case I_SCSI_EX: return pending_.cpu == 68000;
        case I_HIGH_MEM: return pending_.cpu == 68030;
        case I_LOCAL_MEM: return pending_.cpu == 68060;
        case I_MIDI_OUT: return pending_.midi != 0;
        case I_MIDI_DEVICE: return pending_.midi != 0 && pending_.midiOut == 6 && host_.hasMidiOut(6);
        case I_DISPLAY:
        case I_SCALE:
        case I_SCANLINE:
        case I_CURVE:
        case I_MASK: return host_.hasVideo();
        case I_ARCADE_CRT: return host_.hasVideo() && host_.hasArcadeCrt();
        case I_ARCADE_GLOW: return host_.hasVideo() && host_.hasArcadeCrt() && (pending_.videoFilter & CRT_ARCADE) != 0;
        case I_SCALE_UP:
        case I_SCALE_DOWN: return host_.hasVideo() && host_.hasResample();
        case I_BEZEL: return host_.hasVideo() && host_.hasBezel();
        case I_HDMI_MODE: return host_.hasVideo() && host_.hasHdmiMode();
        case I_OSD_BARS: return host_.hasOsdBars();
        case I_USB_AUDIO: return host_.hasUsbAudio();
        case I_MIXER: return host_.hasMixer();
        case I_ROLLBACK: return host_.rollbackVersion() != nullptr;
        case I_PROFILE: return host_.bootProfile() != nullptr;
        case I_PROFILE_DISCARD: return host_.restartSaves() && host_.wouldSave(pending_); // 捨てる変更 (保存すれば書く差分) があるときだけ
        case I_UPDATE_CHECK: return host_.hasUpdateCheck();
        case I_UPDATE_APPLY: return host_.hasUpdateCheck() && host_.updateVersion() != nullptr;
        case I_PAD_SETUP: return host_.hasPadSetup();
        case I_QUIT: return host_.hasQuit();
        case I_JOY_MENU_OK: return host_.hasJoyMenuOk();
        case I_WIFI: return host_.wifiHost() != nullptr;
        case I_BLUETOOTH: return host_.btMenuHost() != nullptr;
        case I_DISKS:
        case I_STATE:
        case I_SOUND:
        case I_SYSTEM:
        case I_SWAP_STATE:
        case I_UNDO_LOAD:
        case I_PAGE_BACK: return paged();
        default: return true;
        }
    }
    bool paged() const { return host_.menuLayout() != MENU_LAYOUT_CLASSIC; }
    // ページに分けるとき (#651) の、ページの項目の並び (I_COUNT で終わる)。nullptr なら、項目の番号の順 (pageOf()) に並べる
    static const uint8_t* pageItems(Page page, MenuLayout layout) {
        static const uint8_t kMain[] = {I_FD0, I_FD1, I_STATE, I_DISKS, I_JOYSTICK, I_DISPLAY, I_SOUND, I_SYSTEM, I_SAVE_SETTINGS, I_RESET, I_RESTART, I_QUIT, I_CLOSE, I_COUNT};
        static const uint8_t kDisks[] = {I_HD0, I_CD, I_SCSI_EX, I_SC0, I_SC1, I_SC2, I_SC3, I_SC4, I_SC5, I_SC6, I_FD0_DUMP, I_FD1_DUMP, I_UFD_WRITE, I_PAGE_BACK, I_COUNT};
        static const uint8_t kState[] = {I_LOAD_STATE, I_SAVE_STATE, I_SLOT, I_UNDO_LOAD, I_SWAP_STATE, I_PAGE_BACK, I_COUNT};
        static const uint8_t kSound[] = {I_MIXER, I_USB_AUDIO, I_MIDI, I_MIDI_OUT, I_MIDI_DEVICE, I_PAGE_BACK, I_COUNT};
        static const uint8_t kSystem[] = {I_PROFILE, I_CPU, I_CLOCK, I_RAM, I_HIGH_MEM, I_LOCAL_MEM, I_MAX_SPEED, I_BOARDS, I_WIFI, I_BLUETOOTH, I_UPDATE_CHECK, I_UPDATE_APPLY, I_ROLLBACK, I_RESTART, I_PAGE_BACK, I_COUNT};
        static const uint8_t kBoards[] = {I_FPU_BOARD, I_MERCURY, I_NEPTUNE, I_SPRITE_RAM, I_BACK, I_COUNT};
        static const uint8_t kDisplay[] = {I_SCALE, I_SCALE_UP, I_SCALE_DOWN, I_SCANLINE, I_CURVE, I_MASK, I_ARCADE_CRT, I_ARCADE_GLOW, I_BEZEL, I_OSD, I_OSD_BARS, I_HDMI_MODE, I_DISPLAY_BACK, I_COUNT};
        if (layout == MENU_LAYOUT_CLASSIC) return nullptr;
        switch (page) {
        case MAIN: return kMain;
        case DISKS: return kDisks;
        case STATE: return kState;
        case SOUND: return kSound;
        case SYSTEM: return kSystem;
        case BOARDS: return kBoards;
        case DISPLAY: return kDisplay;
        default: return nullptr;
        }
    }
    // 下のページを開く項目の、そのページ (ほかの項目は MAIN)
    static Page pageOpenedBy(Item it) {
        switch (it) {
        case I_DISKS: return DISKS;
        case I_STATE: return STATE;
        case I_SOUND: return SOUND;
        case I_SYSTEM: return SYSTEM;
        case I_BOARDS: return BOARDS;
        case I_DISPLAY: return DISPLAY;
        case I_JOYSTICK: return JOYSTICK;
        default: return MAIN;
        }
    }
    // 項目を出すページ
    static Page pageOf(Item it) {
        return it >= I_REPLACE_NO ? SAVE_ASK : it >= I_SAVE_OVER ? SAVE_TO : it >= I_PROFILE_NO ? PROFILE_ASK : it >= I_UPDATE_NO ? UPDATE : it >= I_ROLLBACK_NO ? ROLLBACK : it >= I_VOL_OPM ? MIXER : it >= I_SCALE ? DISPLAY : it >= I_JOY1 ? JOYSTICK : it >= I_FPU_BOARD ? BOARDS : MAIN;
    }
    // いま開いているページに出す項目か
    bool shown(Item it) const { return usable(it) && pageOf(it) == page_; }
    int itemCount() const {
        int n = 0;
        if (const uint8_t* p = pageItems(page_, host_.menuLayout())) {
            for (; *p != I_COUNT; p++) n += usable((Item)*p) ? 1 : 0;
            return n;
        }
        for (int i = 0; i < I_COUNT; i++) n += shown((Item)i) ? 1 : 0;
        return n;
    }
    Item item(int index) const {
        if (const uint8_t* p = pageItems(page_, host_.menuLayout())) {
            for (; *p != I_COUNT; p++)
                if (usable((Item)*p) && index-- == 0) return (Item)*p;
            return page_ == MAIN ? I_CLOSE : page_ == BOARDS ? I_BACK : page_ == DISPLAY ? I_DISPLAY_BACK : I_PAGE_BACK;
        }
        for (int i = 0; i < I_COUNT; i++) {
            if (!shown((Item)i)) continue;
            if (index-- == 0) return (Item)i;
        }
        return page_ == BOARDS ? I_BACK : page_ == JOYSTICK ? I_JOY_BACK : page_ == DISPLAY ? I_DISPLAY_BACK : page_ == MIXER ? I_MIXER_BACK : page_ == ROLLBACK ? I_ROLLBACK_NO : page_ == UPDATE ? I_UPDATE_NO : page_ == PROFILE_ASK ? I_PROFILE_NO : page_ == SAVE_TO ? I_SAVE_BACK : page_ == SAVE_ASK ? I_REPLACE_NO : I_CLOSE;
    }
    const char* label(Item it) const {
        static const char* const kLabels[I_COUNT] = {
            "FD0", "FD1", "Save FD0 image", "Save FD1 image", "Write XDF", "HD0 (SASI)", "CD-ROM", "CPU", "Clock", "RAM", "High memory", "Local memory", "Max speed",
            "SCSI board", "SC0", "SC1", "SC2", "SC3", "SC4", "SC5", "SC6", "Input", "Boards", "Display", "Sound mixer", "USB audio", "OSD", "OSD bars",
            "Wi-Fi", "Bluetooth", "State slot", "Save state", "Load state", "Undo last save", "Undo last load", "Reset", "Save settings", "Check for update", "Update", "Roll back", "Boot profile", "Restart", "Quit", "Close",
            "Disks / SCSI", "State", "Sound", "System", "Back",
            "FPU board", "Mercury Unit", "Neptune-X", "MIDI board", "MIDI out", "MIDI device", "Sprite RAM", "Back",
            "Joystick 1", "Joystick 2", "Cyber Stick: swap sticks", "Cyber Stick: invert Y", "Cursor keys as numpad", "Menu OK button", "Gamepad setup", "Back",
            "Scale", "Scale up", "Scale down", "Scanlines", "Curve", "Mask", PIX68K_ARCADE_CRT_LABEL, "CRT glow", "Bezel", "HDMI mode", "Back",
            "OPM", "ADPCM", "Mercury PCM", "YMF288", "MIDI", "CD", "Master", "Back",
            "No", "Yes, roll back and restart",
            "No", "Yes, update and restart",
            "No", "Yes, restart", "Yes, restart without saving",
            "Overwrite", "Save as new", "Back",
            "No, change the name", "Yes, replace it",
        };
        return kLabels[it];
    }
    // 再起動するときに設定も保存することを出すか。閉じるときに尋ねるか (unsaved()) と違い、実際に書く差分があれば出す
    bool savesOnRestart() const { return host_.restartSaves() && (anyChanged() || unsaved() || host_.wouldSave(pending_)); }
    // 画面に出す名前。Restart と、組み合わせを選んだときの「Yes」は、設定も保存するときはそう出す
    const char* shownLabel(Item it) const {
        if (it == I_RESTART && savesOnRestart()) return "Save and restart";
        if (it == I_PROFILE_YES && savesOnRestart()) return "Yes, save and restart";
        return label(it);
    }
    // その項目に対応する pix68k.cfg のキー (なければ nullptr)
    static const char* cfgKey(Item it) {
        switch (it) {
        case I_HD0: return "hd0";
        case I_CD: return "cd";
        case I_CPU: return "cpu";
        case I_CLOCK: return "clock";
        case I_RAM: return "ram";
        case I_HIGH_MEM: return "high_mem";
        case I_LOCAL_MEM: return "local_mem";
        case I_MAX_SPEED: return "max_speed";
        case I_SCSI_EX: return "scsi_ex";
        case I_SC0: return "sc0";
        case I_SC1: return "sc1";
        case I_SC2: return "sc2";
        case I_SC3: return "sc3";
        case I_SC4: return "sc4";
        case I_SC5: return "sc5";
        case I_SC6: return "sc6";
        case I_FPU_BOARD: return "fpu_board";
        case I_MERCURY: return "mercury";
        case I_NEPTUNE: return "neptune";
        case I_MIDI: return "midi";
        case I_MIDI_OUT: return "midi_out";
        case I_MIDI_DEVICE: return "midi_usb_device";
        case I_SPRITE_RAM: return "sprite_ram";
        case I_JOY1: return "joy1";
        case I_JOY2: return "joy2";
        case I_CYBER_SWAP: return "cyber_swap";
        case I_CYBER_INVERT_Y: return "cyber_invert_y";
        case I_CURSOR_NUMPAD: return "cursor_numpad";
        case I_JOY_MENU_OK: return "joy_menu_ok";
        case I_SCALE: return "video_scale";
        case I_ARCADE_GLOW: return "arcade_crt_glow";
        case I_SCALE_UP: return "scale_up";
        case I_SCALE_DOWN: return "scale_down";
        case I_SCANLINE:
        case I_CURVE:
        case I_MASK:
        case I_ARCADE_CRT:
        case I_BEZEL: return "video_filter";
        case I_HDMI_MODE: return "hdmi_mode";
        case I_OSD: return "osd";
        case I_VOL_OPM: return "vol_opm";
        case I_VOL_ADPCM: return "vol_adpcm";
        case I_VOL_MERCURY: return "vol_mercury";
        case I_VOL_YMF288: return "vol_ymf288";
        case I_VOL_MIDI: return "vol_midi";
        case I_VOL_CD: return "vol_cd";
        case I_VOL_MASTER: return "vol_master";
        case I_OSD_BARS: return "osd_bars";
        case I_USB_AUDIO: return "usb_audio";
        case I_WIFI: return "wifi";
        case I_BLUETOOTH: return "bluetooth";
        default: return nullptr;
        }
    }
    // 電源を入れ直さないと反映されない値を変えたか
    bool changed(Item it) const {
        // ページに分けるときは、下のページ (その下も) のどれかを変えたか
        if (const uint8_t* p = pageItems(pageOpenedBy(it), host_.menuLayout()); p != nullptr && pageOpenedBy(it) != MAIN) {
            for (; *p != I_COUNT; p++)
                if (usable((Item)*p) && changed((Item)*p)) return true;
            return false;
        }
        if (it == I_BOARDS) {
            // 拡張ボードのページのどれかを変えた
            for (int i = I_FPU_BOARD; i < I_BACK; i++)
                if (usable((Item)i) && changed((Item)i)) return true;
            return false;
        }
        if (it == I_JOYSTICK) {
            // 入力のページのどれかを変えた (Joystick 1 / 2 は電源を入れ直すまで反映されない)
            for (int i = I_JOY1; i < I_JOY_BACK; i++)
                if (usable((Item)i) && changed((Item)i)) return true;
            return false;
        }
        const char* k = cfgKey(it);
        if (k == nullptr) return false;
        const SettingKey* sk = findSettingKey(k);
        if (it == I_LOCAL_MEM) return localMem(pending_) != localMem(running_);
        if (it == I_CLOCK) return pending_.effectiveClockMHz() != running_.effectiveClockMHz();
        return sk && sk->restart && !sameSetting(pending_, running_, *sk);
    }
    bool anyChanged() const {
        for (int i = 0; i < I_COUNT; i++)
            if (changed((Item)i) && usable((Item)i)) return true;
        return pending_.cpu != running_.cpu;
    }
    static int localMem(const Settings& s) { return s.localMemMB >= 0 ? s.localMemMB : (s.cpu == 68060 ? 128 : 0); }
    // メニューで回す 68060 のクロック (MHz。小さい順。どれも Config::valid060MHz() の範囲)。cfg の clock= にはこの間の値も書ける
    static constexpr int kClocks060[] = {25, 33, 40, 50, 60, 66, 75, 80, 100, 120, 150, 196};
    // clocks (小さい順、count 個) で、cur から dir (1 か -1) の向きにある次の値。cur が一覧にあれば隣の値 (端からは
    // 反対の端に回る)、なければ cur より大きい (dir が -1 なら小さい) いちばん近い値 (なければ反対の端)
    static int nextClock(const int* clocks, int count, int cur, int dir) {
        if (dir > 0) {
            for (int i = 0; i < count; i++)
                if (clocks[i] > cur) return clocks[i];
            return clocks[0];
        }
        for (int i = count - 1; i >= 0; i--)
            if (clocks[i] < cur) return clocks[i];
        return clocks[count - 1];
    }

    void value(Item it, MenuText& t) const {
        switch (it) {
        case I_FD0:
        case I_FD1: {
            const char* n = pending_.fd[it - I_FD0];
            // 排出されたことは名前の前に書く (長い名前で切れないように)。同じイメージを選び直すと、また入る
            if (n[0] && host_.diskEjected(it - I_FD0)) t.add("(ejected) ");
            t.add(n[0] ? baseName(n) : "(empty)");
            break;
        }
        case I_HD0:
            t.add(pending_.hd0[0] ? baseName(pending_.hd0) : "(none)");
            break;
        case I_CD:
            t.add(pending_.cd[0] ? baseName(pending_.cd) : "(none)");
            if (pending_.cd[0]) t.add(" ID ").add((long)pending_.cdId);
            break;
        case I_CPU:
            t.add((long)pending_.cpu);
            t.add(pending_.cpu == 68030 ? " (X68030)" : pending_.cpu == 68060 ? " (060turbo)" : "");
            break;
        case I_CLOCK:
            t.add((long)pending_.effectiveClockMHz()).add(" MHz");
            if ((pending_.cpu == 68060 && pending_.effectiveClockMHz() > 50) ||
                (pending_.cpu == 68000 && pending_.effectiveClockMHz() > 16))
                t.add(" (overclock)");
            break;
        case I_RAM:
            t.add((long)pending_.ramMB).add(" MB");
            break;
        case I_HIGH_MEM:
            t.add((long)pending_.highMemMB).add(" MB");
            break;
        case I_LOCAL_MEM:
            t.add((long)localMem(pending_)).add(" MB");
            break;
        case I_MAX_SPEED:
            t.add(pending_.maxSpeed ? "on" : "off");
            break;
        case I_SCSI_EX:
            t.add(pending_.scsiEx ? "on" : "off");
            break;
        case I_SC0:
        case I_SC1:
        case I_SC2:
        case I_SC3:
        case I_SC4:
        case I_SC5:
        case I_SC6: {
            const char* n = pending_.sc[it - I_SC0];
            t.add(n[0] ? baseName(n) : "(none)");
            break;
        }
        case I_JOYSTICK: // ポート 1 / 2 につなぐもの
            t.add(joyDeviceName(pending_.joy[0])).add(" / ").add(joyDeviceName(pending_.joy[1]));
            break;
        case I_BOARDS: {
            // つなぐボードの名前を並べる
            const int before = (int)strlen(t.str());
            if (pending_.fpuBoard) t.add(pending_.fpuBoard >= 2 ? "FPUx2 " : "FPU ");
            if (pending_.mercury) t.add("Mercury ");
            if (pending_.neptune) t.add("Neptune ");
            if (pending_.midi && !paged()) t.add("MIDI "); // ページに分けるときは Sound のページにある
            // 全部つないでも枠の幅 (COLS) に入るよう、短い名前にする (「FPUx2 Mercury Neptune MIDI SPR 」で 31 字)
            if (pending_.spriteRam) t.add("SPR ");
            if ((int)strlen(t.str()) == before) t.add("(none)");
            break;
        }
        case I_FPU_BOARD: // off、on (1 枚)、2 (2 枚。$E9E080 にも)
            t.add(pending_.fpuBoard >= 2 ? "2" : pending_.fpuBoard ? "on" : "off");
            break;
        case I_MERCURY:
            t.add(pending_.mercury ? "on" : "off");
            break;
        case I_NEPTUNE:
            t.add(pending_.neptune ? "on" : "off");
            break;
        case I_MIDI:
            t.add(pending_.midi ? "on" : "off");
            break;
        case I_SPRITE_RAM: // スプライトのメモリの量。64KB は増設した本体 (PCG 512 個)
            t.add(pending_.spriteRam ? "64KB" : "32KB");
            break;
        case I_JOY1: // ジョイスティックのポートにつなぐもの (JoyDevice)
        case I_JOY2:
            t.add(joyDeviceName(pending_.joy[it - I_JOY1]));
            break;
        case I_CYBER_SWAP: // on なら左スティックがスティック、右スティックの上下がスロットル。すぐに反映する
            t.add(pending_.cyberSwap ? "on" : "off");
            break;
        case I_CYBER_INVERT_Y: // on ならスティックの上下を反転する。すぐに反映する
            t.add(pending_.cyberInvertY ? "on" : "off");
            break;
        case I_CURSOR_NUMPAD: // on ならカーソルキーをテンキーの 8 / 2 / 4 / 6 として送る。すぐに反映する
            t.add(pending_.cursorNumpad ? "on" : "off");
            break;
        case I_JOY_MENU_OK: // ソニーのパッドのメニューの決定のボタン。すぐに反映する
            t.add(pending_.joyMenuOk ? "cross" : "circle");
            break;
        case I_MIDI_OUT:
            t.add(midiOutName(pending_.midiOut));
            break;
        case I_MIDI_DEVICE:
            midiDeviceText(t);
            break;
        case I_DISPLAY:
            // 拡大と効果をまとめて出す (「integer」「aspect + scanline,curve」など)。枠があれば、拡大の代わりに枠の名前
            // (枠はガラスの矩形に写し、video_scale= を使わない。「cz-600de + scanline,curve,mask」)
            // 枠を使えないとき (ホスト版、絵が読めない) は、枠なしで写しているので、拡大と効果だけを出す
            if (const char* bezel = videoBezelName(pending_.videoFilter);
                bezel != nullptr && host_.hasBezel() && host_.bezelAvailable(pending_.videoFilter)) {
                t.add(bezel);
                if (const char* e = effectText(pending_.videoFilter)) t.add(" + ").add(e);
            } else {
                t.add(videoScaleName(pending_.videoScale));
                if (const char* e = effectText(pending_.videoFilter)) t.add(" + ").add(e);
            }
            break;
        case I_SCALE:
            t.add(videoScaleName(pending_.videoScale));
            break;
        case I_SCALE_UP:
            t.add(scaleUpName(pending_.scaleUp));
            break;
        case I_SCALE_DOWN:
            t.add(scaleDownName(pending_.scaleDown));
            break;
        case I_ARCADE_GLOW:
            t.add(arcadeGlowName(pending_.arcadeGlow));
            break;
        case I_SCANLINE:
        case I_CURVE:
        case I_MASK:
        case I_ARCADE_CRT:
            t.add((pending_.videoFilter & filterBit(it)) ? "on" : "off");
            break;
        case I_BEZEL: {
            const char* b = videoBezelName(pending_.videoFilter);
            t.add(b != nullptr ? b : "off");
            break;
        }
        case I_MIXER: {
            // 0dB でない音量の数を出す (「default」か「3 changed」)
            int n = 0;
            for (int v : pending_.volume) n += v != 0;
            if (n == 0) t.add("default");
            else t.add((long)n).add(" changed");
            break;
        }
        case I_VOL_OPM:
        case I_VOL_ADPCM:
        case I_VOL_MERCURY:
        case I_VOL_YMF288:
        case I_VOL_MIDI:
        case I_VOL_CD:
        case I_VOL_MASTER:
            volumeText(it - I_VOL_OPM, t);
            break;
        case I_OSD:
            // on: 余白に出す。ベアメタル版は余白が足りなければ X68000 の画面に重ねる (IP アドレスをいつも出すため)。
            // ホスト版は重ねない。fps: どちらも重ねる (platform/osd.h の chooseOsd())
            t.add(pending_.osd == 0 ? "off" : pending_.osd == 1 ? "fps" : "on");
            break;
        case I_OSD_BARS:
            t.add(pending_.osdBars ? "on" : "off");
            break;
        case I_HDMI_MODE:
            t.add(settings_detail::kHdmiModeChoices[pending_.hdmiMode]);
            break;
        case I_USB_AUDIO:
            t.add(pending_.usbAudio ? "on" : "off");
            break;
        case I_UFD_WRITE:
            t.add("to usb-fdd:").add((long)host_.floppyWriteUnit()).add(" EXPERIMENTAL");
            break;
        case I_ROLLBACK:
            if (host_.rollbackVersion() != nullptr) t.add("to ").add(host_.rollbackVersion());
            break;
        case I_PROFILE:
        case I_SAVE_OVER:
            t.add(currentProfile());
            break;
        case I_SAVE_NEW:
            t.add(newName_);
            break;
        case I_UPDATE_CHECK:
            if (host_.updateInfo() != nullptr) t.add(host_.updateInfo());
            break;
        case I_UPDATE_APPLY:
            if (host_.updateVersion() != nullptr) t.add("to ").add(host_.updateVersion());
            break;
        case I_SLOT:
            t.add((long)slot_);
            if (page_ == STATE && (stateFiles_ & MenuHost::STATE_KNOWN)) t.add((stateFiles_ & MenuHost::STATE_USED) ? " (saved)" : " (empty)");
            break;
        case I_LOAD_STATE:
            if (!paged()) break;
            t.add((long)slot_);
            if (!loadable()) t.add(" (empty)");
            else if (hasStateTime_) {
                const auto two = [&t](int v) { t.add(v < 10 ? "0" : "").add((long)v); };
                t.add(" (").add((long)stateTime_.year).add("-"), two(stateTime_.month), t.add("-"), two(stateTime_.day);
                t.add(" "), two(stateTime_.hour), t.add(":"), two(stateTime_.minute), t.add(")");
            } else if (stateFiles_ & MenuHost::STATE_USED) t.add(" (saved)");
            break;
        case I_UNDO_LOAD:
            t.add(host_.hasLoadUndo() ? "ready" : "(no load)");
            break;
        case I_SWAP_STATE: // 上書きする前の控えがあるか
            if (stateFiles_ & MenuHost::STATE_KNOWN) t.add((stateFiles_ & MenuHost::STATE_BACKUP) ? "backup" : "(no backup)");
            break;
        case I_STATE:
            t.add("slot ").add((long)slot_);
            break;
        case I_DISKS: {
            // つないでいるハードディスクと CD-ROM の数
            int n = pending_.hd0[0] ? 1 : 0;
            for (int i = 0; i < 7; i++) n += pending_.sc[i][0] ? 1 : 0;
            if (n == 0 && !pending_.cd[0]) t.add("(none)");
            if (n != 0) t.add((long)n).add(n == 1 ? " disk" : " disks");
            if (pending_.cd[0]) t.add(n != 0 ? " + CD" : "CD");
            break;
        }
        case I_SOUND:
            t.add("MIDI: ").add(pending_.midi ? midiOutName(pending_.midiOut) : "off");
            break;
        case I_SYSTEM:
            t.add((long)pending_.cpu);
            if (pending_.cpu == 68000 || pending_.cpu == 68060) t.add("  ").add((long)pending_.effectiveClockMHz()).add(" MHz");
            t.add("  ").add((long)pending_.ramMB).add(" MB");
            break;
        case I_WIFI:
            wifi_.summary(running_, t);
            break;
        case I_BLUETOOTH:
            bt_.summary(running_, t);
            break;
        default:
            break;
        }
    }

    int buildLines(char (*lines)[LINE_BYTES], int& hl) const {
        int n = 0;
        auto line = [&](const char* s) {
            if (n < MAX_ROWS) copyString(lines[n++], LINE_BYTES, s);
        };
        char buf[LINE_BYTES];
        MenuText t(buf, sizeof buf);
        if (prompt_) {
            line(promptKind_ == PROMPT_RESTART ? "Changes marked * need a restart  (Esc: back)" : "Changed settings are not saved  (Esc: back)");
            line("");
            for (int i = 0; i < PROMPT_ROWS; i++) {
                t.clear();
                t.add(" ").add(promptLabel(i));
                if (i == promptCursor_) hl = n;
                line(t.str());
            }
            line("");
            line(status_.str());
        } else if (page_ == WRITE) {
            line("EXPERIMENTAL: write an XDF to a USB-FDD disk");
            line("");
            const bool ask = askPartial() && !writeBusy_;
            for (int i = 0; i < (ask ? writeInfo_.badCount : writeInfo_.count); i++) {
                t.clear();
                t.add(" ").add(ask ? writeInfo_.bad[i] : writeInfo_.line[i]);
                line(t.str());
            }
            line("");
            if (!writeBusy_) {
                line(ask ? "The backup is INCOMPLETE. Go on without it?" : "The whole disk is overwritten. Write it?");
                if (!writeYes_) hl = n;
                line(" No");
                if (writeYes_) hl = n;
                line(ask ? " Yes, go on with an incomplete backup" : " Yes, overwrite the disk");
            }
            line("");
            line(status_.str());
        } else if (page_ == WIFI) {
            int rows = 0;
            wifi_.build(pending_, running_, [&](const char* s) { line(s); }, hl, rows, status_.str());
        } else if (page_ == BLUETOOTH) {
            int rows = 0;
            bt_.build(pending_, running_, [&](const char* s) { line(s); }, hl, rows, status_.str());

        } else if (page_ == PROFILES) {
            t.add("Choose a boot profile  (now: ").add(currentProfile()).add(")");
            line(t.str());
            line("");
            const int total = profileRows(), cap = MAX_ROWS - 4, first = firstRow(profileCursor_, total, cap);
            for (int i = first; i < total && i < first + cap; i++) {
                char title[LINE_BYTES];
                profileTitleText(i, title, sizeof title);
                t.clear();
                t.add(" ").add(profileRowName(i));
                if (title[0]) {
                    do t.add(" ");
                    while (strlen(t.str()) < 14);
                    // 入らない分は、描くときに字の切れ目で「…」にする (layoutLine())。行のバイト数に入る分だけ足す
                    title[utf8Truncate(title, strlen(title), LINE_BYTES - 1 - strlen(t.str()))] = 0;
                    t.add(title);
                }
                if (i == profileCursor_) hl = n;
                line(t.str());
            }
            line("");
            line(status_.str());
        } else if (page_ == SAVE_NAME) {
            line("Name the new profile  (Esc: back)");
            line("");
            t.clear();
            t.add(" Name   ").add(newName_).add("_");
            line(t.str());
            t.clear();
            t.add(" Title  ").add(newTitle_);
            line(t.str());
            line("");
            for (int i = 0; i < NAME_ROWS; i++) {
                // 選んでいる字 (か言葉) を [ ] で囲む
                t.clear();
                int col = 0;
                const bool buttons = i == NAME_BUTTONS;
                for (const char* p = kNameKeys[i]; *p; col++) {
                    const bool sel = i == nameRow_ && col == nameCol_;
                    t.add(sel ? "[" : " ");
                    do {
                        const char one[2] = {*p++, 0};
                        t.add(one);
                    } while (buttons && *p && *p != '|');
                    if (*p == '|') p++;
                    t.add(sel ? "]" : " ");
                }
                if (i == nameRow_) hl = n;
                line(t.str());
            }
            line("");
            line(status_.str());
        } else if (page_ != FILES) {
            char ask[LINE_BYTES];
            if (page_ == PROFILE_ASK) askProfileTitle(ask, sizeof ask);
            if (page_ == SAVE_ASK) askReplaceTitle(ask, sizeof ask);
            line(page_ == PROFILE_ASK || page_ == SAVE_ASK ? ask
                 : page_ == SAVE_TO ? "Save settings  (Esc: back)"
                 : page_ == BOARDS    ? "Expansion boards  (Esc: back)"
                 : page_ == SYSTEM  ? "System  (Esc: back)"
                 : page_ == DISKS   ? "Disks / SCSI  (Esc: back)"
                 : page_ == STATE   ? "State  (Esc: back)"
                 : page_ == SOUND   ? "Sound  (Esc: back)"
                 : page_ == JOYSTICK ? "Input  (Esc: back)"
                 : page_ == DISPLAY ? "Display  (Esc: back)"
                 : page_ == MIXER   ? "Sound mixer  (Left / Right: 1 dB, Esc: back)"
                 : page_ == ROLLBACK ? "Roll back to the previous version?  (Esc: back)"
                 : page_ == UPDATE ? "Update to the new version?  (Esc: back)"
                                    : "pix68k menu  (X68000 is paused)");
            // ミキサーのページは、見出しの下に使える音源を 1 行出す (なければ空行)
            line(page_ == MIXER && mixerKnown_ ? mixer_.sources : "");
            const int count = itemCount();
            for (int i = 0; i < count; i++) {
                const Item it = item(i);
                t.clear();
                // 「*」の付いた変更があるとき、Restart は保存もすることを項目の名前で見せる (保存してから再起動する環境だけ)
                t.add(changed(it) ? "*" : " ").add(shownLabel(it));
                char pad[LINE_BYTES];
                MenuText v(pad, sizeof pad);
                value(it, v);
                if (v.str()[0]) {
                    // 値は決まった桁から書く (入力のページは項目の名前が長いので、桁を右に寄せる)。
                    // 名前がその桁より長くても、値との間は 1 字空ける
                    const size_t column = page_ == JOYSTICK ? 26 : 16;
                    do t.add(" ");
                    while (strlen(t.str()) < column);
                    t.add(v.str());
                }
                if (i == cursor_) hl = n;
                line(t.str());
            }
            // 項目のすぐ下に「*」の説明 (なければ空行)、その下に状態。主のページは 68000 のベアメタル版で 28 項目あり
            // (768x512 に出せる 30 行 (draw() の fit) を 2 行、960x540 の 31 行を 1 行超え、ずれて出る)。行を増やさないよう、
            // ここに空行をもう 1 つは置かない
            if (page_ == MIXER) {
                // 音量はすぐに反映するので「*」は付かない。ここには、メニューを開く前に止めたフレームの数を出す
                t.clear();
                if (mixerKnown_) t.add("%: peak in the last 10 s; clipped frames: ").add((long)mixer_.clipped);
                line(t.str());
            } else {
                line(anyChanged() ? "* = applied after Restart" : "");
            }
            line(page_ != MAIN && strcmp(status_.str(), HELP) == 0 ? HELP_BOARDS : status_.str());
        } else {
            t.clear();
            if (fileWrite_) t.add("USB-FDD ").add((long)host_.floppyWriteUnit()).add(" (experimental): ");
            else if (fileKind_ == MenuFileKind::FLOPPY) t.add(fileDrive_ ? "FD1: " : "FD0: ");
            else if (fileKind_ == MenuFileKind::CDROM) t.add("CD-ROM: ");
            else if (fileKind_ == MenuFileKind::SCSI_DISK) t.add("SC").add((long)fileDrive_).add(": ");
            else t.add("HD0: ");
            t.add("choose an image");
            line(t.str());
            line(folderLine_); // いまのフォルダ (loadDir() で作る)
            // 行の数には上限 (MAX_ROWS) があるので、選んでいる名前が入る範囲だけを行にする
            // (見出しとフォルダの 2 行と、後ろの空行、状態、「no image files」の 3 行を除いた分)
            const int total = fileRows();
            const int cap = MAX_ROWS - 5;
            const int first = firstRow(fileCursor_, total, cap);
            const int last = first + cap < total ? first + cap : total;
            for (int i = first; i < last; i++) {
                t.clear();
                if (i == 0 && fileWrite_) t.add(" [Cancel]");
                else if (i == 0) t.add(fileKind_ == MenuFileKind::FLOPPY ? " [Eject]" : " [None]");
                else if (isUpRow(i)) t.add(" [..]");
                else t.add(" ").add(files_.name(fileEntry(i)));
                if (i == fileCursor_) hl = n;
                line(t.str());
            }
            if (files_.count() == 0) line("- no image files found");
            line("");
            line(status_.str());
        }
        return n;
    }

    void change(Item it, int dir) {
        host_.beginAction(MENU_ACTION_OTHER);
        switch (it) {
        case I_CPU: {
            static const int kCpus[] = {68000, 68030, 68060};
            const int count = host_.has020() ? 3 : 1;
            int i = 0;
            while (i < 3 && kCpus[i] != pending_.cpu) i++;
            i = ((i % 3) + dir + count) % count;
            pending_.cpu = kCpus[i];
            break;
        }
        case I_CLOCK:
            // 68000 は 10、16、24、68060 は kClocks060 を順に回る (clock= は CPU ごとに読み替える。
            // Settings::clockFor())。68060 で一覧にないクロック (cfg に clock=61 と書いたときなど) からは、
            // 左右の向きにある次の値に進む。古い書き方の speed060= はやめて、clock= だけで決める
            if (pending_.cpu == 68060 || pending_.cpu == 68000) {
                static const int kClocks000[] = {10, 16, 24};
                const int* clocks = pending_.cpu == 68060 ? kClocks060 : kClocks000;
                const int count = pending_.cpu == 68060 ? (int)(sizeof kClocks060 / sizeof kClocks060[0])
                                                        : (int)(sizeof kClocks000 / sizeof kClocks000[0]);
                const int next = nextClock(clocks, count, pending_.effectiveClockMHz(), dir);
                if (pending_.cpu == 68060) {
                    // speed060 を 100 に戻す前に、max_speed_limit も読み替えた値にする (上限の速さ (MHz) を変えない)。
                    // 68000 では speed060 を使わないので、残しておく (あとで 68060 に戻したときの速さを変えない)
                    pending_.maxSpeedLimit = pending_.effectiveMaxSpeedLimit();
                    pending_.speed060 = 100;
                }
                pending_.clockMHz = next;
            }
            break;
        case I_RAM:
            pending_.ramMB = clamp(pending_.ramMB + dir, 1, 12);
            break;
        case I_HIGH_MEM:
            pending_.highMemMB = clamp(pending_.highMemMB + dir, 0, 16);
            break;
        case I_LOCAL_MEM:
            pending_.localMemMB = clamp(localMem(pending_) + dir * 16, 0, 256);
            break;
        case I_MAX_SPEED:
            pending_.maxSpeed = !pending_.maxSpeed;
            break;
        case I_SCSI_EX:
            pending_.scsiEx = !pending_.scsiEx;
            break;
        case I_FPU_BOARD: // off、on、2 の順に回る
            pending_.fpuBoard = (pending_.fpuBoard + dir + 3) % 3;
            break;
        case I_MERCURY:
            pending_.mercury = !pending_.mercury;
            break;
        case I_NEPTUNE:
            pending_.neptune = !pending_.neptune;
            break;
        case I_SPRITE_RAM:
            pending_.spriteRam = !pending_.spriteRam;
            break;
        case I_JOY1:
        case I_JOY2:
            pending_.joy[it - I_JOY1] = (pending_.joy[it - I_JOY1] + dir + JOY_DEVICES) % JOY_DEVICES;
            break;
        case I_CYBER_SWAP:
        case I_CYBER_INVERT_Y:
            if (it == I_CYBER_SWAP) pending_.cyberSwap = !pending_.cyberSwap;
            else pending_.cyberInvertY = !pending_.cyberInvertY;
            host_.cyberOptionsChanged(pending_.cyberSwap, pending_.cyberInvertY);
            break;
        case I_CURSOR_NUMPAD:
            pending_.cursorNumpad = !pending_.cursorNumpad;
            host_.cursorNumpadChanged(pending_.cursorNumpad);
            break;
        case I_JOY_MENU_OK:
            pending_.joyMenuOk = !pending_.joyMenuOk;
            host_.joyMenuOkChanged(pending_.joyMenuOk);
            break;
        case I_MIDI:
            pending_.midi = !pending_.midi;
            midiHint();
            break;
        case I_MIDI_OUT: {
            // pix68k.cfg の選択肢の順に回し、この環境で選べないものは飛ばす。いまの値が選べないもの
            // (設定ファイルに書いてあった) でも、そこから次の選べるものへ動く
            const SettingKey* sk = findSettingKey("midi_out");
            int n = 0;
            while (sk->choices[n]) n++;
            int i = 0;
            while (i < n && sk->choiceValues[i] != pending_.midiOut) i++;
            if (i == n) i = 0;
            for (int k = 0; k < n; k++) {
                i = (i + dir + n) % n;
                if (!host_.hasMidiOut(sk->choiceValues[i])) continue;
                pending_.midiOut = sk->choiceValues[i];
                break;
            }
            midiHint();
            break;
        }
        case I_MIDI_DEVICE:
            stepMidiDevice(dir);
            break;
        case I_SCALE: {
            // off → integer → aspect → full の順 (戻るキーは逆)。この環境で選べない組み合わせは飛ばす
            int v = pending_.videoScale;
            for (int k = 0; k < VIDEO_SCALE_COUNT - 1; k++) {
                v = (v + dir + VIDEO_SCALE_COUNT) % VIDEO_SCALE_COUNT;
                if (host_.videoAllowed(v, pending_.videoFilter)) break;
            }
            if (v == pending_.videoScale || !host_.videoAllowed(v, pending_.videoFilter)) {
                notAvailable();
                break;
            }
            pending_.videoScale = v;
            host_.videoChanged(pending_.videoScale, pending_.videoFilter);
            break;
        }
        case I_ARCADE_GLOW:
            pending_.arcadeGlow = (pending_.arcadeGlow + dir + ARCADE_GLOW_COUNT) % ARCADE_GLOW_COUNT;
            host_.arcadeGlowChanged(pending_.arcadeGlow);
            break;
        case I_SCALE_UP:
        case I_SCALE_DOWN: {
            // nearest → linear → sharp (縮小は area) の順。戻るキーは逆
            int& v = it == I_SCALE_UP ? pending_.scaleUp : pending_.scaleDown;
            v = (v + dir + RESAMPLE_COUNT) % RESAMPLE_COUNT;
            host_.resampleChanged(pending_.scaleUp, pending_.scaleDown);
            break;
        }
        case I_SCANLINE:
        case I_CURVE:
        case I_MASK:
        case I_ARCADE_CRT: {
            int f = pending_.videoFilter ^ filterBit(it);
            // CRT_ARCADE とほかの 3 つは一緒に掛けられないので、on にしたほうを残す (CRT_ARCADE を選べない環境では、
            // 掛けていないので、設定を消さずに残す)
            if (it == I_ARCADE_CRT && (f & CRT_ARCADE) != 0) f &= ~CRT_EFFECT_BITS;
            if (it != I_ARCADE_CRT && (f & filterBit(it)) != 0 && host_.hasArcadeCrt()) f &= ~CRT_ARCADE;
            if (!host_.videoAllowed(pending_.videoScale, f)) {
                notAvailable();
                break;
            }
            pending_.videoFilter = f;
            host_.videoChanged(pending_.videoScale, pending_.videoFilter);
            break;
        }
        case I_BEZEL: {
            // off → cz-600de → cz-600db の順 (戻るキーは逆)。選べない枠 (組み合わせが選べない、絵が読めない) は飛ばす
            static const int kBezels[3] = {0, CRT_BEZEL_DE, CRT_BEZEL_DB};
            const int cur = videoBezel(pending_.videoFilter), effect = pending_.videoFilter & ~CRT_BEZEL_BITS;
            auto usable = [&](int f) {
                return host_.videoAllowed(pending_.videoScale, f) && ((f & CRT_BEZEL_BITS) == 0 || host_.bezelAvailable(f));
            };
            int i = cur, f = pending_.videoFilter;
            for (int k = 0; k < 2; k++) {
                i = (i + dir + 3) % 3;
                f = effect | kBezels[i];
                if (usable(f)) break;
            }
            if (i == cur || !usable(f)) {
                notAvailable();
                break;
            }
            pending_.videoFilter = f;
            host_.videoChanged(pending_.videoScale, pending_.videoFilter);
            break;
        }
        case I_OSD:
            // off (0) → on (2) → fps (1) の順。戻るキーは逆の順
            pending_.osd = dir < 0 ? (pending_.osd == 0 ? 1 : pending_.osd == 1 ? 2 : 0)
                                   : (pending_.osd == 0 ? 2 : pending_.osd == 2 ? 1 : 0);
            host_.osdChanged(pending_.osd);
            break;
        case I_OSD_BARS:
            pending_.osdBars = !pending_.osdBars;
            host_.osdBarsChanged(pending_.osdBars);
            break;
        case I_HDMI_MODE: {
            constexpr int kCount = sizeof settings_detail::kHdmiModeValues / sizeof(int);
            pending_.hdmiMode = (pending_.hdmiMode + dir + kCount) % kCount;
            break;
        }
        case I_USB_AUDIO:
            pending_.usbAudio = !pending_.usbAudio;
            host_.usbAudioChanged(pending_.usbAudio);
            break;
        case I_VOL_OPM:
        case I_VOL_ADPCM:
        case I_VOL_MERCURY:
        case I_VOL_YMF288:
        case I_VOL_MIDI:
        case I_VOL_CD:
        case I_VOL_MASTER: {
            int& v = pending_.volume[it - I_VOL_OPM];
            v = stepVolume(v, dir);
            host_.volumeChanged(it - I_VOL_OPM, v);
            break;
        }
        case I_SLOT:
            slot_ = (slot_ + dir + 10) % 10;
            lookAtSlot();
            break;
        default:
            break;
        }
    }
    // Display の行に出す効果の名前 (arcade_crt は、ほかの効果より優先して掛けるので、それだけを出す)
    // 効果がなければ nullptr
    const char* effectText(int filter) const {
        if ((filter & CRT_ARCADE) != 0 && host_.hasArcadeCrt()) return PIX68K_ARCADE_CRT_LABEL;
        return (filter & CRT_EFFECT_BITS) != 0 ? videoFilterName(filter & CRT_EFFECT_BITS) : nullptr;
    }
    // Scanlines、Curve、Mask、PIX68K_ARCADE_CRT_LABEL の項目が切り替える効果のビット
    static int filterBit(Item it) {
        return it == I_SCANLINE ? CRT_SCANLINE : it == I_CURVE ? CRT_CURVE : it == I_MASK ? CRT_MASK : CRT_ARCADE;
    }
    // 画面の出し方で、選べない組み合わせを選ぼうとした
    void notAvailable() {
        status_.clear();
        status_.add("not available on this machine");
    }
    // USB MIDI の機器 (midi_usb_device=) の値。機器が返した名前を出し (番号で選んでいれば「No. 1」を前に付ける)、名前がなければ
    // USB の ID を出す。つながっていなければ「(not found)」を付ける。320x240 の画面にも入るよう、MIDI_DEVICE_COLS 字まで。
    // つながっている機器の ID は、説明の行に出す (midiDeviceHelp())
    static constexpr int MIDI_DEVICE_COLS = 21;
    void midiDeviceText(MenuText& t) const {
        UsbDeviceSelect sel;
        MenuHost::UsbMidiId id;
        const bool found = findMidiDevice(sel, id);
        if (!sel.byId) t.add("No. ").add((long)sel.index + 1).add(found ? " " : " (not found)");
        if (!found) {
            if (sel.byId) addUsbId(t, sel.vendor, sel.product), t.add(" (not found)");
            return;
        }
        char name[MIDI_DEVICE_COLS + 1];
        id.name[sizeof id.name - 1] = 0;
        if (usbProductName(id.name, name, sizeof name - (sel.byId ? 0 : 6))) t.add(name); // 「No. 1 」は 6 字
        else addUsbId(t, id.vendor, id.product);
    }
    // 選んでいる機器の書き方を sel に入れ、つながっていれば id に入れて true
    bool findMidiDevice(UsbDeviceSelect& sel, MenuHost::UsbMidiId& id) const {
        parseUsbDeviceSelect(pending_.midiUsbDevice, sel);
        if (!sel.byId) return host_.usbMidiDevice((int)sel.index, id);
        for (int i = 0; i < MenuHost::USB_MIDI_MAX; i++)
            if (host_.usbMidiDevice(i, id) && id.vendor == sel.vendor && id.product == sel.product) return true;
        return false;
    }
    // MIDI device の説明の行。どの機器か分かるよう、ID を出す (番号で選んだ機器がつながっていなければ、ふつうの説明)
    const char* midiDeviceHelp() const {
        UsbDeviceSelect sel;
        MenuHost::UsbMidiId id;
        const bool found = findMidiDevice(sel, id);
        if (!found && !sel.byId) return describe(I_MIDI_DEVICE);
        MenuText t(midiHelp_, sizeof midiHelp_);
        t.add("USB ");
        addUsbId(t, found ? id.vendor : sel.vendor, found ? id.product : sel.product);
        t.add(". After restart");
        return midiHelp_;
    }
    static void addUsbId(MenuText& t, uint16_t vendor, uint16_t product) {
        char b[10];
        usbDeviceIdText(vendor, product, b);
        t.add(b);
    }
    // 1 番 (書いていないときと同じ)、つながっている機器の ID (同じ ID は 1 つにまとめる)、保存してあった値、の順に回す。
    // 保存してあった値は、つながっていない機器でも、番号でも、選び直せるように残す
    void stepMidiDevice(int dir) {
        char list[MenuHost::USB_MIDI_MAX + 2][10];
        int n = 0;
        const auto add = [&](const char* s) {
            if (strcmp(s, "1") == 0) s = "";
            if (strlen(s) >= sizeof list[0]) return;
            for (int i = 0; i < n; i++)
                if (sameUsbDevice(list[i], s)) return;
            copyString(list[n++], sizeof list[0], s);
        };
        add("");
        for (int i = 0; i < MenuHost::USB_MIDI_MAX; i++) {
            MenuHost::UsbMidiId id;
            if (!host_.usbMidiDevice(i, id)) continue;
            char b[10];
            usbDeviceIdText(id.vendor, id.product, b);
            add(b);
        }
        add(midiDeviceOpened_);
        int at = 0;
        for (int i = 0; i < n; i++)
            if (sameUsbDevice(list[i], pending_.midiUsbDevice)) at = i;
        at = (at + dir + n) % n;
        // 同じ機器なら、動いている設定か保存してあった設定と同じ書き方にする (書き方だけの違いを変更とみなさないように)
        const char* v = sameUsbDevice(list[at], running_.midiUsbDevice) ? running_.midiUsbDevice
                        : sameUsbDevice(list[at], midiDeviceOpened_)    ? midiDeviceOpened_
                                                                        : list[at];
        char b[10];
        copyString(b, sizeof b, v);
        copyString(pending_.midiUsbDevice, sizeof pending_.midiUsbDevice, b);
    }
    // MIDI の行き先の名前 (Settings::midiOut の値)
    static const char* midiOutName(int out) {
        return out == 0 ? "SoundFont" : out == 1 ? "UART" : out == 2 ? "none" : out == 3 ? "MT-32" : out == 4 ? "SC-55" : out == 5 ? "host" : out == 6 ? "USB MIDI" : "?";
    }
    // MIDI の行き先に要るファイル名 (メニューでは変えられない) を書いていなければ、そのキーを知らせる。
    // 知らせることがなければ状態の行は変えない (操作の説明や「settings saved」を残す)。前に出した案内だけは消す
    void midiHint() {
        const char* hint = nullptr;
        if (!pending_.midi) hint = nullptr;
        else if (pending_.midiOut == 0 && !pending_.midiSf2[0]) hint = "SoundFont needs midi_sf2= in pix68k.cfg";
        else if (pending_.midiOut == 3 && (!pending_.midiMt32Ctrl[0] || !pending_.midiMt32Pcm[0]))
            hint = "MT-32 needs midi_mt32_ctrl= and midi_mt32_pcm=";
        else if (pending_.midiOut == 4 && !pending_.midiSc55[0]) hint = "SC-55 needs midi_sc55= in pix68k.cfg";
        if (hint == nullptr && (midiHint_ == nullptr || strcmp(status_.str(), midiHint_) != 0)) return;
        status_.clear();
        if (hint) status_.add(hint);
        midiHint_ = hint;
    }
    void enterPage(Page page) {
        if (depth_ < MAX_DEPTH) from_[depth_++] = {page_, cursor_};
        page_ = page;
        cursor_ = 0;
        restoreCursor();
        if (page == STATE) {
            lookAtSlot();
            if (!loadable()) cursor_ = 1; // Save state
            quietFrom_ = host_.clockMs();
            quietUndrawn_ = true;
        }
    }
    // 選んでいるスロットの中身を見る (SD カードを読むので、State のページに入ったときと、スロットか中身が変わったときだけ)
    void lookAtSlot() {
        stateFiles_ = host_.stateFiles(slot_);
        hasStateTime_ = (stateFiles_ & MenuHost::STATE_USED) && host_.stateTime(slot_, stateTime_);
    }
    // 選んでいるスロットに、読めるステートがあるか (分からなければ true)
    bool loadable() const { return !(stateFiles_ & MenuHost::STATE_KNOWN) || (stateFiles_ & MenuHost::STATE_USED); }
    // State のページに入ってから QUIET_MS の間、決定が押されていないか。Load state から始まるので、続けて押した Enter や
    // ボタンの連打で読み込まないように。早すぎる決定が来るたびに数え直すので、連打が止まるまで受けない
    static constexpr uint64_t QUIET_MS = 300;
    bool settled() {
        const uint64_t now = host_.clockMs();
        if (now == 0 || now - quietFrom_ >= QUIET_MS) return true;
        quietFrom_ = now;
        return false;
    }
    // ---- ページに分けるときの、使いやすさのための動き (#651) ----
    // 前に選んだ行を、ページごとに覚える (電源を切るまで)。続けて同じことをするとき、開いて Enter だけで済む。
    // 選ぶとすぐに X68000 か Raspberry Pi をやり直す項目と、閉じる / 戻るだけの項目は覚えない
    // (開いてすぐの Enter でリセットしないように)。State のページは、読めるステートがあれば、いつも Load state から
    // 始める (#788。続けて押した Enter では読み込まない: settled()。それでも読み込んだら Undo last load で戻せる)
    void rememberCursor(uint8_t u) {
        if (!paged() || prompt_ || !remembersCursor(page_)) return;
        const bool leaves = u == menu_key::ENTER || u == menu_key::KP_ENTER || u == menu_key::ESC || u == menu_key::BACKSPACE || isMenuKey(u, true);
        if (!leaves) return;
        const Item it = item(cursor_);
        switch (it) {
        case I_RESET: case I_RESTART: case I_QUIT: case I_CLOSE: case I_SAVE_SETTINGS: case I_UPDATE_APPLY: case I_ROLLBACK: case I_PAD_SETUP:
        case I_BACK: case I_PAGE_BACK: case I_JOY_BACK: case I_DISPLAY_BACK: case I_MIXER_BACK: return;
        default: lastItem_[page_] = (uint8_t)(it + 1);
        }
    }
    void restoreCursor() {
        if (!paged() || !remembersCursor(page_) || lastItem_[page_] == 0) return;
        const int n = itemCount();
        for (int i = 0; i < n; i++)
            if (item(i) == (Item)(lastItem_[page_] - 1)) cursor_ = i;
    }
    static bool remembersCursor(Page p) {
        return p == MAIN || p == BOARDS || p == DISPLAY || p == MIXER || p == JOYSTICK || p == SYSTEM || p == DISKS || p == SOUND;
    }
    // 英数字のキー (HID の usage) の文字。ほかのキーなら 0
    static char keyChar(uint8_t u) {
        return u >= 0x04 && u <= 0x1d ? (char)('a' + (u - 0x04)) : u >= 0x1e && u <= 0x26 ? (char)('1' + (u - 0x1e)) : u == 0x27 ? '0' : 0;
    }
    static bool startsWith(const char* s, char c) { return (*s >= 'A' && *s <= 'Z' ? *s + 32 : *s) == c; }
    // 英数字のキー: その字で始まる次の項目へ (最後まで行ったら頭から)。State のページの数字は、スロットを選ぶ
    bool jumpKey(uint8_t u) {
        const char c = keyChar(u);
        if (c == 0) return false;
        if (page_ == ROLLBACK || page_ == UPDATE || page_ == PROFILE_ASK || page_ == SAVE_ASK) return true;
        if (page_ == STATE && c >= '0' && c <= '9') {
            slot_ = c - '0';
            lookAtSlot();
            return true;
        }
        const int n = itemCount();
        for (int k = 1; k <= n; k++) {
            const int i = (cursor_ + k) % n;
            if (!startsWith(shownLabel(item(i)), c)) continue;
            cursor_ = i;
            break;
        }
        return true;
    }
    // 項目の短い説明 (選んでいる間、下に出す。640 画素の幅に 16 画素の字で入る 38 字まで)
    static const char* describe(Item it) {
        switch (it) {
        case I_FD0: case I_FD1: return "Change the floppy disk now";
        case I_FD0_DUMP: case I_FD1_DUMP: return "Copy the real disk to an image file";
        case I_UFD_WRITE: return "Write an image to a real floppy disk";
        case I_HD0: return "SASI hard disk. After restart";
        case I_CD: return "CD image: ISO or CUE";
        case I_CPU: return "68000, 68030 or 68060. After restart";
        case I_CLOCK: return "CPU clock. After restart";
        case I_RAM: return "Main memory, 1-12 MB. After restart";
        case I_HIGH_MEM: case I_LOCAL_MEM: return "Memory above 16 MB. After restart";
        case I_MAX_SPEED: return "Run at full speed. After restart";
        case I_SCSI_EX: return "SCSI board for 68000. After restart";
        case I_SC0: case I_SC1: case I_SC2: case I_SC3: case I_SC4: case I_SC5: case I_SC6: return "SCSI hard disk. After restart";
        case I_JOYSTICK: return "Joysticks, gamepad, cursor keys";
        case I_BOARDS: return "Expansion boards";
        case I_DISPLAY: return "Picture size, CRT effects, OSD";
        case I_MIXER: return "Volume of each sound source";
        case I_USB_AUDIO: return "Play sound through a USB DAC";
        case I_OSD: return "Numbers at the top right";
        case I_OSD_BARS: return "CPU load bars at the bottom right";
        case I_WIFI: return "Connect to a Wi-Fi network";
        case I_BLUETOOTH: return "Pair Bluetooth gamepads";
        case I_SLOT: return "Keys 0-9 also select a slot";
        case I_SAVE_STATE: return "Save the X68000 to the slot below";
        case I_LOAD_STATE: return "Load the state in the slot below";
        case I_SWAP_STATE: return "Swap the slot with its backup";
        case I_UNDO_LOAD: return "Go back to before the last load";
        case I_RESET: return "Reset the X68000 now";
        case I_SAVE_SETTINGS: return "Keep these settings after power off";
        case I_UPDATE_CHECK: return "Look for a new pix68k version";
        case I_UPDATE_APPLY: return "Install the new version and restart";
        case I_ROLLBACK: return "Go back to the previous version";
        case I_PROFILE: return "Restart with another pix68k-*.cfg";
        case I_SAVE_OVER: return "Write to the file in use now";
        case I_SAVE_NEW: return "Make a new file; keep the old one";
        case I_RESTART: return "Restart to apply the * changes";
        case I_QUIT: return "Exit without saving settings";
        case I_CLOSE: return "Back to the X68000";
        case I_DISKS: return "Hard disks, CD-ROM and SCSI";
        case I_STATE: return "Save or load the whole X68000";
        case I_SOUND: return "Volume and MIDI";
        case I_SYSTEM: return "CPU, memory, boards, network, update";
        case I_FPU_BOARD: return "Math coprocessor. After restart";
        case I_MERCURY: return "PCM and FM sound. After restart";
        case I_NEPTUNE: return "Ethernet board. After restart";
        case I_MIDI: return "MIDI board. After restart";
        case I_MIDI_OUT: return "Where MIDI is played. After restart";
        case I_MIDI_DEVICE: return "USB MIDI device. After restart";
        case I_SPRITE_RAM: return "More sprite memory. After restart";
        case I_JOY1: case I_JOY2: return "Type of joystick. After restart";
        case I_CYBER_SWAP: return "Swap the left and right sticks";
        case I_CYBER_INVERT_Y: return "Swap up and down of the stick";
        case I_CURSOR_NUMPAD: return "Arrow keys send numpad 8/2/4/6";
        case I_JOY_MENU_OK: return "Confirm button of a PS pad";
        case I_PAD_SETUP: return "Choose the gamepad buttons";
        case I_SCALE: return "How the picture fills the screen";
        case I_SCALE_UP: case I_SCALE_DOWN: return "Smoothing of the picture";
        case I_SCANLINE: return "Dark lines like a CRT";
        case I_CURVE: return "Curved picture like a CRT";
        case I_MASK: return "Color dots like a CRT";
        case I_ARCADE_CRT: return "Dots and soft light like a CRT";
        case I_ARCADE_GLOW: return "Strength of the soft light";
        case I_BEZEL: return "Monitor frame around the picture";
        case I_HDMI_MODE: return "Resolution. After restart";
        case I_VOL_OPM: case I_VOL_ADPCM: case I_VOL_MERCURY: case I_VOL_YMF288: case I_VOL_MIDI: case I_VOL_CD: case I_VOL_MASTER:
            return "%: peak level in the last 10 s";
        default: return "";
        }
    }
public:
    // 値が音量の棒 (volumeText()) の項目か
    static bool isVolume(int it) { return it >= I_VOL_OPM && it <= I_VOL_MASTER; }

private:
    // ←→ で値が変わる項目か (選んでいる行の値を「<」「>」ではさんで見せる)
    static bool adjustable(Item it) {
        return (it >= I_CPU && it <= I_SCSI_EX) || it == I_USB_AUDIO || it == I_OSD || it == I_OSD_BARS || it == I_SLOT || (it >= I_FPU_BOARD && it < I_BACK) ||
               (it >= I_JOY1 && it < I_PAD_SETUP) || (it >= I_SCALE && it < I_DISPLAY_BACK) || (it >= I_VOL_OPM && it < I_MIXER_BACK);
    }
    // 開いたページに戻る
    void leavePage() {
        if (depth_ > 0) {
            depth_--;
            page_ = from_[depth_].page;
            cursor_ = from_[depth_].cursor;
        } else {
            page_ = MAIN;
            cursor_ = 0;
        }
    }
    static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
    // ミキサーの 1 行の値: 「[##########...]   0 dB  53%」。棒は -40 から +12 を 13 文字で (4dB で 1 文字。0dB は 10 文字)。
    // 最後は、ページを開く前の 10 秒ほどのその音源の最大 (16 ビットいっぱいを 100%)。100% を超えていれば「!」を付ける。
    // つないでいない音源は「-」。メニューの幅 (COLS) に入るよう、1 行は見出しと合わせて 44 文字まで
    void volumeText(int group, MenuText& t) const {
        const int v = pending_.volume[group];
        const int cells = v == Settings::VOLUME_OFF ? 0 : (v - VOLUME_MIN_DB) / 4;
        t.add("[");
        for (int i = 0; i < 13; i++) t.add(i < cells ? "#" : ".");
        t.add("] ");
        if (v == Settings::VOLUME_OFF) {
            t.add("   off");
        } else {
            char num[8];
            MenuText n(num, sizeof num);
            if (v > 0) n.add("+");
            n.add((long)v);
            for (size_t i = strlen(num); i < 3; i++) t.add(" ");
            t.add(num).add(" dB");
        }
        if (!mixerKnown_) return;
        const int peak = mixer_.peak[group];
        t.add(" ");
        if (peak < 0) {
            t.add("   -");
        } else {
            if (peak < 100) t.add(" ");
            if (peak < 10) t.add(" ");
            t.add((long)(peak > 999 ? 999 : peak)).add(peak > 100 ? "%!" : "%");
        }
    }

    void activate(Item it) {
        if (it == I_LOAD_STATE && paged()) {
            if (!loadable()) return; // 空のスロット: 何もしない
            if (!settled()) {
                status_.clear();
                status_.add("too soon; press again to load");
                return;
            }
        }
        // ページを移るだけなら状態の行は残す (拡張ボードのページで出した案内を、戻ったあとも読めるように)
        if (it != I_BOARDS && it != I_BACK && it != I_DISPLAY && it != I_DISPLAY_BACK && it != I_MIXER && it != I_MIXER_BACK &&
            it != I_JOYSTICK && it != I_JOY_BACK && !(it >= I_DISKS && it <= I_PAGE_BACK))
            status_.clear();
        // ファイルの一覧を開くのは操作に数えない (FD の取り出しは一覧の中で選ぶ)。値を変える項目は change() が呼ぶ
        if (it == I_SAVE_STATE || it == I_LOAD_STATE || it == I_SWAP_STATE || it == I_UNDO_LOAD || it == I_RESET || it == I_SAVE_SETTINGS || it == I_QUIT || it == I_CLOSE ||
            it == I_FD0_DUMP || it == I_FD1_DUMP || it == I_ROLLBACK_NO || it == I_UPDATE_CHECK || it == I_UPDATE_NO || it == I_PROFILE_NO ||
            it == I_SAVE_OVER || it == I_SAVE_NEW || it == I_SAVE_BACK || it == I_REPLACE_NO || it == I_REPLACE_YES)
            host_.beginAction(MENU_ACTION_OTHER);
        else if (it == I_RESTART)
            host_.beginAction(MENU_ACTION_RESTART);
        else if (it == I_ROLLBACK_YES)
            host_.beginAction(MENU_ACTION_ROLLBACK);
        else if (it == I_UPDATE_YES)
            host_.beginAction(MENU_ACTION_UPDATE);
        else if (it == I_PROFILE_YES)
            host_.beginAction(MENU_ACTION_PROFILE);
        else if (it == I_PROFILE_DISCARD)
            host_.beginAction(MENU_ACTION_PROFILE_DISCARD);
        switch (it) {
        case I_FD0:
        case I_FD1:
            openFiles(MenuFileKind::FLOPPY, it - I_FD0);
            break;
        case I_FD0_DUMP:
        case I_FD1_DUMP:
            if (host_.saveFloppyImage(it - I_FD0_DUMP, status_) && status_.str()[0] == 0) status_.add("image saved");
            break;
        case I_UFD_WRITE:
            openFiles(MenuFileKind::FLOPPY, 0);
            fileWrite_ = true;
            fileCursor_ = 0;
            break;
        case I_HD0:
            openFiles(MenuFileKind::HARD_DISK, 0);
            break;
        case I_CD:
            openFiles(MenuFileKind::CDROM, 0);
            break;
        case I_SC0:
        case I_SC1:
        case I_SC2:
        case I_SC3:
        case I_SC4:
        case I_SC5:
        case I_SC6:
            openFiles(MenuFileKind::SCSI_DISK, it - I_SC0);
            break;
        case I_BOARDS:
            enterPage(BOARDS);
            break;
        case I_JOYSTICK:
        case I_DISKS:
        case I_STATE:
        case I_SOUND:
        case I_SYSTEM:
            enterPage(pageOpenedBy(it));
            break;
        case I_DISPLAY:
            enterPage(DISPLAY);
            break;
        case I_MIXER:
            mixerKnown_ = host_.soundInfo(mixer_);
            enterPage(MIXER);
            break;
        case I_WIFI:
            if (WifiHost* w = host_.wifiHost()) {
                host_.beginAction(MENU_ACTION_OTHER); // 状態の行が替わるので、断られた Restart の 2 度押しは数え直す
                enterPage(WIFI);
                wifi_.enter(*w, status_);
            }
            break;
        case I_BLUETOOTH:
            if (BtMenuHost* b = host_.btMenuHost()) {
                host_.beginAction(MENU_ACTION_OTHER);
                enterPage(BLUETOOTH);
                bt_.enter(*b, status_);
            }
            break;
        case I_BACK:
        case I_PAGE_BACK:
        case I_JOY_BACK:
        case I_DISPLAY_BACK:
        case I_MIXER_BACK:
        case I_ROLLBACK_NO:
        case I_UPDATE_NO:
        case I_PROFILE_NO:
            leavePage();
            break;
        case I_PROFILE:
            openProfiles();
            break;
        case I_PROFILE_YES:
        case I_PROFILE_DISCARD:
            // 再起動できなければ、理由を出してこのページに残る (ディスクを書き戻せないときは、もう一度 Enter で進む)
            {
                const bool saving = host_.wouldSave(pending_);
                if (host_.restartWithProfile(pending_, profileValue(profileCursor_), it == I_PROFILE_YES, status_)) {
                    restartPending_ = true;
                    open_ = false;
                } else if (saving && !host_.wouldSave(pending_)) {
                    settingsSaved(); // 設定は保存できて、切り替えだけできなかった
                }
            }
            break;
        case I_UPDATE_APPLY:
            enterPage(UPDATE);
            status_.add(host_.updateNote());
            break;
        case I_UPDATE_YES:
            // 始められたら、このページのまま進み具合を出す (環境が updateChecked() で書き、キーは環境が受け付けない)。
            // 始められなければ、理由を出して主のページに戻る
            if (!host_.startUpdate(status_)) leavePage();
            break;
        case I_UPDATE_CHECK:
            updateCheckPending_ = true;
            status_.add("checking for a new version (a few seconds)...");
            break;
        case I_ROLLBACK:
            enterPage(ROLLBACK);
            status_.add("config.txt is changed and the Pi restarts");
            break;
        case I_ROLLBACK_YES:
            leavePage();
            if (host_.rollBack(status_)) {
                restartPending_ = true;
                open_ = false;
            } else if (host_.rollbackVersion() == nullptr) {
                cursor_ = 0; // 項目が消えたら、隣の Restart に重ならないように
            }
            break;
        case I_SAVE_STATE:
            if (host_.saveState(slot_, status_) && status_.str()[0] == 0) status_.add("state saved");
            lookAtSlot();
            break;
        case I_SWAP_STATE:
            if (host_.swapState(slot_, status_) && status_.str()[0] == 0) status_.add("swapped with the backup");
            lookAtSlot();
            break;
        case I_UNDO_LOAD:
            if (host_.undoLoad(status_)) {
                if (status_.str()[0] == 0) status_.add("load undone");
                open_ = false;
            }
            break;
        case I_LOAD_STATE:
            if (host_.loadState(slot_, status_)) {
                if (status_.str()[0] == 0) status_.add("state loaded");
                open_ = false;
            }
            break;
        case I_PAD_SETUP:
            host_.startPadSetup();
            open_ = false;
            break;
        case I_RESET:
            host_.resetMachine();
            open_ = false;
            break;
        case I_SAVE_SETTINGS:
            // 組み合わせを作れる環境では、保存先を選ぶ (はじめは上書き。続けて Enter を押せば、前と同じ保存になる)
            if (host_.canSaveProfile()) openSaveTo();
            else saveHere();
            break;
        case I_SAVE_OVER:
            leavePage();
            saveHere();
            break;
        case I_SAVE_NEW:
            nameRow_ = NAME_BUTTONS, nameCol_ = NAME_SAVE; // 案のままでよければ、もう一度 Enter (A ボタン) で保存する
            enterPage(SAVE_NAME);
            break;
        case I_SAVE_BACK:
        case I_REPLACE_NO:
            leavePage();
            break;
        case I_REPLACE_YES:
            leavePage();
            saveAsNew(true);
            break;
        case I_RESTART:
            doRestart();
            break;
        case I_QUIT:
            quitPending_ = true;
            open_ = false;
            break;
        case I_CLOSE:
            requestClose();
            break;
        default:
            change(it, 1);
            break;
        }
    }

    // ---- 保存と再起動の確かめ (#536) ----
    // 次のときに、いまのページの上に重ねて出す:
    // - Wi-Fi / Bluetooth のページで on / off を変えた (再起動しないと反映されない)
    // - メニューを閉じようとしたとき、このメニューを開いてから変えた「*」の変更が残っているか、すぐ反映されるが
    //   保存していない変更 (画面の出し方、OSD、音量) がある
    // はじめに選んであるのは「保存して再起動」(か「保存して閉じる」) で、Enter を 1 回押せば済む。
    // Esc は元のページに戻り、設定メニューのキーは何もせずに閉じる。
    // (Settings の写し (4KB) は持たない。Menu は CKernel のメンバで、main() のスタックに載る。変えたかどうかは、設定ごとの
    //  値のハッシュ (keyHash()) で見る)
    enum PromptKind { PROMPT_RESTART, PROMPT_SAVE };
    static constexpr int PROMPT_ROWS = 3;
    static constexpr const char* SAVED_NEEDS_RESTART = "settings saved; * applied after a restart";

    // 設定の 1 つの値のハッシュ (64 ビットの FNV-1a)。開いたときと保存したときの値を、これで覚えておく
    static uint64_t keyHash(const Settings& s, const SettingKey& sk) {
        uint64_t h = 14695981039346656037ull;
        auto byte = [&h](uint8_t b) { h = (h ^ b) * 1099511628211ull; };
        if (sk.kind == SettingKey::PATH) {
            for (const char* p = settingPath(s, sk); *p; p++) byte((uint8_t)*p);
        } else {
            // クロックとローカルメモリは、「*」(changed()) と同じく、書いていないときの既定値も含めた実際の値で比べる
            // (clock=16 のまま 68060 にしたときの 50MHz と、メニューで選んだ 50MHz を別の値にしない)
            uint32_t v = (uint32_t)*settingInt(s, sk);
            if (strcmp(sk.key, "clock") == 0) v = (uint32_t)s.effectiveClockMHz();
            else if (strcmp(sk.key, "local_mem") == 0) v = (uint32_t)localMem(s);
            for (int i = 0; i < 4; i++) byte((uint8_t)(v >> (i * 8)));
        }
        return h;
    }
    // このメニューを開いてから変えた (か、保存していない)「*」の変更が残っているか (開く前から保存してあって再起動を
    // 待っている分は数えない。開くたびに尋ねないように)。入れ替えてすぐ反映された CD は、running_ も同じ値になっているので数えない
    bool restartEdited() const {
        // 「*」の付く項目 (changed()) のうち、開いてから変えたか、保存してある値と違うものがあるか
        for (int i = 0; i < I_COUNT; i++) {
            const Item it = (Item)i;
            const char* k = cfgKey(it);
            if (k == nullptr || !usable(it) || !changed(it)) continue;
            const SettingKey* sk = findSettingKey(k);
            if (sk == nullptr) continue;
            const uint64_t h = keyHash(pending_, *sk);
            if (h != openHash_[sk - kSettingKeys] || h != savedHash_[sk - kSettingKeys]) return true;
        }
        return false;
    }
    // メニューで変えられる設定に、保存していない変更があるか。
    // - 再起動で反映する設定: 保存してある値と違う
    // - すぐ反映される設定 (画面の出し方、OSD、音量): このメニューを開いてから変えて、保存してある値と違う
    //   (前に保存せずに閉じた分は、開くたびに尋ねない)
    // ディスクのイメージの入れ替え (FD、すぐ反映された CD。cdSwapped()) は数えない (入れ替えるたびに尋ねない)
    bool unsaved() const {
        if (host_.saveUncertain()) return true;
        static const char* const kLive[] = {"osd", "osd_bars", "usb_audio", "video_scale", "scale_up", "scale_down", "video_filter", "arcade_crt_glow", "vol_opm", "vol_adpcm",
                                            "vol_mercury", "vol_ymf288", "vol_midi", "vol_cd", "vol_master",
                                            "cyber_swap", "cyber_invert_y", "cursor_numpad", "joy_menu_ok"};
        for (int i = 0; i < kSettingKeyCount; i++) {
            const SettingKey& sk = kSettingKeys[i];
            const uint64_t h = keyHash(pending_, sk);
            if (h == savedHash_[i]) continue;
            if (sk.restart) return true;
            if (h == openHash_[i]) continue;
            for (const char* k : kLive)
                if (strcmp(sk.key, k) == 0) return true;
        }
        return false;
    }
    // CD-ROM 装置の媒体をすぐ入れ替えた (running_ も同じ値にしてある): 保存するかは尋ねない
    void cdSwapped() {
        for (int i = 0; i < kSettingKeyCount; i++)
            if (strcmp(kSettingKeys[i].key, "cd") == 0) savedHash_[i] = keyHash(pending_, kSettingKeys[i]);
    }
    void settingsSaved() {
        for (int i = 0; i < kSettingKeyCount; i++) {
            savedHash_[i] = keyHash(pending_, kSettingKeys[i]);
            // すぐ反映される設定は、保存したあとで変えたら (開いたときの値に戻しても) 尋ねる
            if (!kSettingKeys[i].restart) openHash_[i] = savedHash_[i];
        }
    }
    // Wi-Fi を on にしたが、再起動しても動かない (net=off、net_token= がない。理由は wifi_.reason())
    bool wifiWontStart() const { return host_.wifiHost() != nullptr && pending_.wifi && !running_.wifi && !wifi_.restartHelps(); }
    // 「*」の変更のうち、再起動しても使えないものがあれば、その理由 (なければ nullptr)
    const char* blockedReason() const {
        if (wifiWontStart()) return wifi_.reason();
        // 68000 で外付け SCSI ボードがなければ、CD-ROM 装置はつながらない (選んだときの知らせと同じ条件)
        if (changed(I_CD) && pending_.cd[0] && pending_.cpu == 68000 && !pending_.scsiEx) return "CD-ROM needs scsi_ex=on or 68030";
        return nullptr;
    }
    // 状態の行が、Save settings が自分で出した「settings saved...」か (環境が返した「settings saved; disks not written」は別)
    bool savedText() const { return savedTextMine_ && strncmp(status_.str(), "settings saved", 14) == 0; }
    const char* promptLabel(int row) const {
        if (row == 2) return "Back";
        if (promptKind_ == PROMPT_RESTART) {
            if (row == 0) return host_.restartSaves() ? "Save and restart" : "Restart";
            // 「*」の変更をもう保存してあれば、閉じても次の再起動で反映される
            // (すぐ反映される設定に保存していない変更が混ざっていれば、そうは言わない)
            if (!host_.restartSaves() || unsaved()) return "Close without saving";
            return blockedReason() != nullptr ? "Close (saved)" : "Close (applied after the next restart)";
        }
        return row == 0 ? "Save settings and close" : "Close without saving";
    }
    void openPrompt(PromptKind kind) {
        // 前に断られた Restart の「もう一度選ぶと書き戻さずに進む」は、ここで忘れてもらう (その断りの文はもう出ていない。
        // 確かめの中で断られたときだけ、続けての Enter で進む)
        host_.beginAction(MENU_ACTION_OTHER);
        promptKind_ = kind;
        promptCursor_ = 0;
        promptActed_ = false;
        prompt_ = true;
    }
    // メニューを閉じる。尋ねることがあれば、確かめを出す
    void requestClose() {
        // ホスト版 (Restart が設定を保存しない) では、再起動は勧めない: ホスト版の Restart は書き戻していないディスクの
        // 中身を確かめずに捨てるので、Esc → Enter でそこへ行けないようにする。保存していない変更があることだけ尋ねる
        const bool restart = host_.restartSaves() && restartEdited();
        if (!restart && !unsaved()) {
            open_ = false;
            return;
        }
        // 状態の行の知らせ (「CD-ROM needs scsi_ex=on or X68030」など) は、確かめの下にもそのまま出す。操作の説明と、
        // 主のページの案内は消す
        // (保存できたことの文も消す)
        if (strcmp(status_.str(), HELP) == 0 || strcmp(status_.str(), restartHintText()) == 0 || savedText()) status_.clear();
        // Wi-Fi を on にしたが、再起動しても動かない (net=off など): その理由を出す
        const char* why = blockedReason();
        if (why != nullptr && (status_.str()[0] == 0 || savedText())) {
            status_.clear();
            status_.add(why);
        }
        openPrompt(restart ? PROMPT_RESTART : PROMPT_SAVE);
        // 再起動しても使えない変更があるときは、再起動を勧めない (はじめに Back を選んでおく。理由は下の行)
        if (restart && why != nullptr) promptCursor_ = 2;
    }
    void promptKey(uint8_t u) {
        switch (u) {
        case menu_key::UP:
            promptCursor_ = (promptCursor_ + PROMPT_ROWS - 1) % PROMPT_ROWS;
            break;
        case menu_key::DOWN:
            promptCursor_ = (promptCursor_ + 1) % PROMPT_ROWS;
            break;
        case menu_key::ESC:
        case menu_key::BACKSPACE:
            closePrompt();
            break;
        case menu_key::ENTER:
        case menu_key::KP_ENTER:
            if (promptCursor_ == 1) {
                status_.clear();
                open_ = false;
            } else if (promptCursor_ == 2) {
                closePrompt();
            } else if (promptKind_ == PROMPT_RESTART) {
                // 再起動できなければ、理由を状態の行に出して確かめに残る (ディスクを書き戻せないときは、もう一度 Enter で進む)
                status_.clear();
                promptActed_ = true;
                host_.beginAction(MENU_ACTION_RESTART);
                doRestart();
            } else {
                status_.clear();
                promptActed_ = true;
                host_.beginAction(MENU_ACTION_OTHER);
                if (host_.saveSettings(pending_, status_)) {
                    settingsSaved();
                    savedTextMine_ = false;
                    // 保存はできたが知らせがある (ディスクを書き戻せなかった) ときは、閉じずに読んでもらう。
                    // Wi-Fi / Bluetooth のページは 0.5 秒ごとに状態の行を書き換えるので、主のページに戻って出す。
                    // (ホスト版は、保存できたら「settings saved」とだけ返す)
                    if (status_.str()[0] == 0 || strcmp(status_.str(), "settings saved") == 0) {
                        open_ = false;
                    } else {
                        prompt_ = false;
                        if (page_ == WIFI) leaveWifi();
                        else if (page_ == BLUETOOTH) leavePage();
                    }
                }
            }
            break;
        default:
            if (isMenuKey(u, true)) open_ = false; // 設定メニューのキーをもう一度: 何もせずに閉じる
            break;
        }
    }
    // 確かめをやめて元のページに戻る
    void closePrompt() {
        host_.beginAction(MENU_ACTION_OTHER); // 確かめの中で断られた Restart の 2 度押しも、ここで忘れてもらう
        prompt_ = false;
        // 確かめの中で出した文 (再起動や保存ができない理由) は消す。何もせずに戻っただけなら、前から出ていた知らせ
        // (「CD-ROM needs scsi_ex=on or X68030」など) は残す
        if (promptActed_) status_.clear();
    }
    // 主のページで「*」の付く変更があれば、状態の行で次にすることを知らせる (ほかの知らせが出ていれば、そのまま)。
    // ほかのページの状態の行は、Esc で戻ることの案内や、その項目の案内に使っている
    // (ページに分けるときは、Restart は System のページにある)
    const char* restartHintText() const {
        if (paged() && page_ != SYSTEM) return host_.restartSaves() ? "* changed: System > Save and restart" : "* changed: System > Restart to apply";
        return host_.restartSaves() ? "* changed: choose Save and restart to apply" : "* changed: choose Restart to apply";
    }
    void restartHint() {
        if (page_ != MAIN && page_ != SYSTEM) return;
        const char* cur = status_.str();
        // 「settings saved...」も書き換える (保存のあとでまた変えたら、その変更は保存していない)
        // (「settings saved; disks not written」のような知らせと、保存してから何も変えていないときの文は残す)
        const bool mine = strncmp(cur, "* changed: ", 11) == 0 || (savedText() && unsaved());
        if (!anyChanged()) {
            if (mine) status_.clear(); // 元の値に戻した
            return;
        }
        if (cur[0] != 0 && strcmp(cur, HELP) != 0 && !mine) return;
        status_.clear();
        status_.add(restartHintText());
    }

    void doRestart() {
        if (host_.restart(pending_, status_)) {
            restartPending_ = true;
            open_ = false;
        }
    }
    // Bluetooth のページのキー
    void btKey(uint8_t u) {
        BtMenuHost* b = host_.btMenuHost();
        if (b == nullptr) {
            leavePage();
            return;
        }
        const int was = pending_.bluetooth;
        switch (bt_.key(*b, pending_, u, status_)) {
        case MenuBt::LEAVE:
            leavePage();
            break;
        case MenuBt::CLOSE:
            status_.clear(); // このページの文 (消す確かめの「press Enter again...」など。確かめは取り消してある) は持ち越さない
            requestClose();
            break;
        case MenuBt::RESTART:
            host_.beginAction(MENU_ACTION_RESTART);
            leavePage();
            doRestart();
            break;
        case MenuBt::STAY:
            // on / off を変えたら、その場で保存と再起動を尋ねる (#536)
            if (pending_.bluetooth != was && pending_.bluetooth != running_.bluetooth) openPrompt(PROMPT_RESTART);
            break;
        }
    }
    // Wi-Fi のページのキー
    void wifiKey(uint8_t u, bool shift) {
        WifiHost* w = host_.wifiHost();
        if (w == nullptr) {
            leavePage();
            return;
        }
        // beginAction() は Restart のときだけ呼ぶ (ほかのキーで呼ぶと、書き戻せずに断った Restart の 2 度押しが数えられない)
        const int was = pending_.wifi;
        switch (wifi_.key(*w, pending_, running_, u, shift, status_)) {
        case MenuWifi::LEAVE:
            leaveWifi();
            break;
        case MenuWifi::CLOSE:
            status_.clear(); // このページの文 (Delete の「press Enter again...」など。確かめは取り消してある) は持ち越さない
            requestClose();  // 閉じたら、key() が leaveWifi() を呼ぶ
            break;
        case MenuWifi::RESTART:
            host_.beginAction(MENU_ACTION_RESTART);
            leaveWifi();
            doRestart();
            break;
        case MenuWifi::STAY:
            // on / off を変えたら (ネットワークを保存して on になったときも)、その場で保存と再起動を尋ねる (#536)。
            // on にしても再起動で動かないとき (net=off など。理由はページの 2 行目に出ている) は、理由を隠さないように出さない
            if (pending_.wifi != was && pending_.wifi != running_.wifi && (!pending_.wifi || wifi_.restartHelps()))
                openPrompt(PROMPT_RESTART);
            break;
        }
    }
    // Wi-Fi のページを出る (閉じるときも): 打ったパスワードと読んだ設定を消す
    void leaveWifi() {
        if (page_ != WIFI) {
            wifi_.wipe();
            return;
        }
        wifi_.wipe();
        if (WifiHost* w = host_.wifiHost()) w->wifiPageOpen(false);
        leavePage();
    }

    // ---- 起動の組み合わせの一覧 (#696) ----
    // 行: 0 は pix68k.cfg だけ (組み合わせなし)、そのあとは起動時のメニュー (platform/boot_profile.h) と同じ、名前の順
    static constexpr const char* NO_PROFILE = "pix68k.cfg";
    int profileRows() const { return 1 + profiles_.count(); }
    const char* profileValue(int row) const { return row > 0 && row < profileRows() ? profiles_.at(row - 1).name : ""; }
    const char* profileRowName(int row) const { return row > 0 && row < profileRows() ? profiles_.at(row - 1).name : NO_PROFILE; }
    // 題を UTF-8 で out に入れる
    void profileTitleText(int row, char* out, size_t size) const {
        out[0] = 0;
        if (row <= 0 || row >= profileRows()) return;
        const ProfileList::Entry& e = profiles_.at(row - 1);
        if (e.sjis) sjisToUtf8(e.title, out, size);
        else copyString(out, size, e.title); // PROFILE_TITLE_MAX は LINE_BYTES より短い
    }
    const char* currentProfile() const {
        const char* p = host_.bootProfile();
        return p != nullptr && p[0] ? p : NO_PROFILE;
    }
    void askProfileTitle(char* out, size_t size) const {
        MenuText t(out, size);
        t.add("Restart with ").add(profileRowName(profileCursor_)).add("?");
    }
    void openProfiles() {
        host_.beginAction(MENU_ACTION_OTHER); // 状態の行が替わるので、断られた Restart の 2 度押しは数え直す
        const char* cur = host_.bootProfile();
        profiles_.clear();
        profiles_.keep(cur);
        const bool ok = host_.listProfiles(profiles_);
        const int at = cur != nullptr && cur[0] ? profiles_.find(cur) : -1;
        profileCursor_ = at + 1; // 動いているものから始める
        enterPage(PROFILES);
        if (!ok) status_.add("cannot read the profiles");
        else if (profiles_.dropped() != 0) status_.add("too many profiles; ").add((long)profiles_.dropped()).add(" not listed");
    }
    void profileKey(uint8_t u) {
        const int total = profileRows();
        switch (u) {
        case menu_key::UP: profileCursor_ = (profileCursor_ + total - 1) % total; break;
        case menu_key::DOWN: profileCursor_ = (profileCursor_ + 1) % total; break;
        case menu_key::PAGE_UP: profileCursor_ = profileCursor_ > 10 ? profileCursor_ - 10 : 0; break;
        case menu_key::PAGE_DOWN: profileCursor_ = profileCursor_ + 10 < total ? profileCursor_ + 10 : total - 1; break;
        case menu_key::HOME: profileCursor_ = 0; break;
        case menu_key::END: profileCursor_ = total - 1; break;
        case menu_key::ENTER:
        case menu_key::KP_ENTER:
            status_.clear();
            enterPage(PROFILE_ASK);
            if (savesOnRestart()) status_.add("save writes to ").add(currentProfile());
            break;
        case menu_key::ESC:
        case menu_key::BACKSPACE:
        case menu_key::LEFT:
            status_.clear();
            leavePage();
            restartHint();
            break;
        default:
            if (isMenuKey(u, true)) {
                status_.clear();
                requestClose();
            } else if (const char c = paged() ? keyChar(u) : (char)0) {
                // その字で始まる次の名前へ (最後まで行ったら頭から)
                for (int k = 1; k <= total; k++) {
                    const int i = (profileCursor_ + k) % total;
                    if (!startsWith(profileRowName(i), c)) continue;
                    profileCursor_ = i;
                    break;
                }
            }
            break;
        }
    }

    // ---- ファイルの一覧 ----
    // ---- 設定の保存先 (#696) ----
    void saveHere() {
        if (!host_.saveSettings(pending_, status_)) return;
        settingsSaved();
        savedTextMine_ = status_.str()[0] == 0;
        if (savedTextMine_) {
            // 再起動しても使えない変更 (blockedReason()) があるときは、「再起動で反映」と言わずに理由を添える
            if (const char* why = blockedReason()) status_.add("settings saved; ").add(why);
            else status_.add(anyChanged() && host_.restartSaves() ? SAVED_NEEDS_RESTART : "settings saved");
        }
    }
    // 名前と題の案を作って、保存先のページを開く。案は、入っている FD (なければ HD0、SC0-SC6) のファイル名から
    void openSaveTo() {
        const char* disk[2] = {"", ""};
        int n = 0;
        for (int d = 0; d < 2; d++)
            if (!host_.hasRealFloppy(d) && host_.diskName(d)[0]) disk[n++] = host_.diskName(d);
        if (n == 0) {
            disk[0] = pending_.hd0;
            for (int i = 0; i < 7 && !disk[0][0]; i++) disk[0] = pending_.sc[i];
        }
        const char* cur = host_.bootProfile();
        proposeProfile(disk[0], disk[1], cur != nullptr ? cur : "", newName_, newTitle_, [this](const char* s) {
            const ProfileFound f = host_.findProfile(s);
            return f == ProfileFound::YES || f == ProfileFound::BLOCKED;
        });
        enterPage(SAVE_TO);
    }
    void askReplaceTitle(char* out, size_t size) const {
        MenuText t(out, size);
        t.add("Replace ").add(newName_).add("?");
    }
    // 名前のページから保存する。できたら主のページに戻り、できなければ理由を出して名前のページに残る
    void saveAsNew(bool replace) {
        status_.clear();
        if (!host_.saveSettingsAs(pending_, newName_, newTitle_, replace, status_)) return;
        settingsSaved();
        savedTextMine_ = false;
        leavePage(); // 名前
        leavePage(); // 保存先
        if (status_.str()[0] == 0) status_.add("saved; now using ").add(newName_);
    }
    // 名前を打つページ: 字の一覧から、矢印と Enter (パッドの方向と A) で選ぶ。キーボードの字はそのまま入る。
    // 字は最後に足し、最後から消す
    static constexpr int NAME_ROWS = 4, NAME_BUTTONS = 3, NAME_COLS = 13;
    enum { NAME_DELETE, NAME_SAVE, NAME_CANCEL, NAME_BUTTON_COUNT };
    static constexpr const char* kNameKeys[NAME_ROWS] = {"abcdefghijklm", "nopqrstuvwxyz", "0123456789-_", "Delete|Save|Cancel"};
    static int nameCols(int row) { return row == NAME_BUTTONS ? (int)NAME_BUTTON_COUNT : (int)strlen(kNameKeys[row]); }
    const char* nameKeyLabel() const {
        static const char* const kButtons[] = {"Delete", "Save", "Cancel"};
        if (nameRow_ == NAME_BUTTONS) return kButtons[nameCol_];
        labelBuf_[0] = kNameKeys[nameRow_][nameCol_];
        labelBuf_[1] = 0;
        return labelBuf_;
    }
    void nameMoveRow(int d) {
        const bool from = nameRow_ == NAME_BUTTONS;
        nameRow_ = (nameRow_ + d + NAME_ROWS) % NAME_ROWS;
        const bool to = nameRow_ == NAME_BUTTONS;
        // 字の行と、3 つの言葉の行の間は、画面で近い列に移る
        if (!from && to) nameCol_ = nameCol_ * NAME_BUTTON_COUNT / NAME_COLS;
        if (from && !to) nameCol_ = (nameCol_ * 2 + 1) * NAME_COLS / (2 * NAME_BUTTON_COUNT);
        if (nameCol_ >= nameCols(nameRow_)) nameCol_ = nameCols(nameRow_) - 1;
    }
    void nameAdd(char c) {
        const size_t n = strlen(newName_);
        status_.clear();
        if (n >= (size_t)PROFILE_NAME_MAX) {
            status_.add("up to ").add((long)PROFILE_NAME_MAX).add(" characters");
            return;
        }
        newName_[n] = c;
        newName_[n + 1] = 0;
    }
    void nameDelete() {
        status_.clear();
        if (const size_t n = strlen(newName_)) newName_[n - 1] = 0;
    }
    void nameDone() {
        status_.clear();
        if (!validProfileName(newName_)) {
            status_.add("enter a name");
            return;
        }
        switch (host_.findProfile(newName_)) {
        case ProfileFound::YES: enterPage(SAVE_ASK); break;
        case ProfileFound::NO: saveAsNew(false); break;
        case ProfileFound::UNKNOWN: status_.add("not saved; cannot check the name (SD card?)"); break;
        case ProfileFound::BLOCKED: status_.add(PROFILE_BLOCKED_TEXT); break;
        }
    }
    void nameKey(uint8_t u, bool shift) {
        const int cols = nameCols(nameRow_);
        switch (u) {
        case menu_key::UP: nameMoveRow(-1); return;
        case menu_key::DOWN: nameMoveRow(1); return;
        case menu_key::LEFT: nameCol_ = (nameCol_ + cols - 1) % cols; return;
        case menu_key::RIGHT: nameCol_ = (nameCol_ + 1) % cols; return;
        case menu_key::BACKSPACE: nameDelete(); return;
        case menu_key::ESC:
            status_.clear();
            leavePage();
            return;
        case menu_key::ENTER:
        case menu_key::KP_ENTER:
            host_.beginAction(MENU_ACTION_OTHER);
            if (nameRow_ != NAME_BUTTONS) nameAdd(kNameKeys[nameRow_][nameCol_]);
            else if (nameCol_ == NAME_DELETE) nameDelete();
            else if (nameCol_ == NAME_SAVE) nameDone();
            else {
                status_.clear();
                leavePage();
            }
            return;
        default: break;
        }
        if (isMenuKey(u, true)) {
            status_.clear();
            requestClose();
            return;
        }
        // 名前に使う字は、JIS 配列でも US 配列と同じ所にある (JIS の _ は「ろ」のキー)。使えない字は入れない
        const char one[2] = {u == 0x87 ? '_' : hidToCharUs(u, shift), 0};
        if (!validProfileName(one)) return;
        nameAdd(one[0]);
        nameRow_ = NAME_BUTTONS, nameCol_ = NAME_SAVE; // 打ち終わったら、そのまま Enter で保存できるように
    }

    // total 行のうち cap 行だけを出すときの、最初の行 (cursor の行が真ん中に来るように)
    static int firstRow(int cursor, int total, int cap) { return total <= cap ? 0 : clamp(cursor - cap / 2, 0, total - cap); }
    // 一覧の根からのパスの大きさ。設定の値 (PATH_SIZE) に、/pix68k/ からの相対パスと根からのパスの違い (pix68k/) を足す
    static constexpr size_t LIST_PATH = Settings::PATH_SIZE + 16;
    // 行: 0 は [Eject] / [None] / [Cancel]、根でなければ 1 が [..] (上へ)、そのあとにフォルダ、ファイル
    int upRows() const { return dir_[0] ? 1 : 0; }
    int fileRows() const { return 1 + upRows() + files_.count(); }
    bool isUpRow(int row) const { return row == 1 && upRows() == 1; }
    // 行の、files_ の中の番号 (名前の行でなければ -1)
    int fileEntry(int row) const {
        const int i = row - 1 - upRows();
        return i >= 0 && i < files_.count() ? i : -1;
    }

    // path (設定の値) のフォルダ (最後の / まで) を out に入れる。根の外を指すもの (/ で始まる、.. を含む) は空
    static void folderOf(const char* path, char* out, size_t size) {
        out[0] = 0;
        if (path == nullptr || path[0] == '/' || path[0] == '\\') return;
        size_t end = 0;
        for (size_t i = 0; path[i]; i++) {
            if (path[i] == '\\') return;
            if (path[i] == '/') {
                const size_t start = end;
                // 空の名前 (//)、. と .. のフォルダは使わない
                if (i == start || (i - start == 1 && path[start] == '.') ||
                    (i - start == 2 && path[start] == '.' && path[start + 1] == '.'))
                    return;
                end = i + 1;
            }
        }
        if (end >= size) return;
        memcpy(out, path, end);
        out[end] = 0;
    }

    // フォルダ dir の一覧を作る。開けなければ false (一覧は空になる)
    bool loadDir(const char* dir) {
        // 名前の長さの上限は、設定の値にしたときのフォルダの長さで決める
        char value[LIST_PATH];
        host_.fromListPath(dir, value, sizeof value);
        files_.clear(strlen(value));
        if (!host_.listFiles(fileKind_, dir, files_)) {
            files_.clear(0);
            return false;
        }
        copyString(dir_, sizeof dir_, dir);
        copyString(lastDir_[(int)fileKind_], sizeof lastDir_[0], dir);
        lastDirSet_[(int)fileKind_] = true;
        makeFolderLine();
        status_.clear();
        if (files_.full()) status_.add("too many files; the first ").add((long)MenuFileList::MAX).add(" are listed");
        else if (files_.skipped()) status_.add("names that are too long are not listed");
        return true;
    }
    // フォルダの行 (一覧の根の名前 + いまのフォルダ)。COLS 桁に入らなければ、頭を「…」にして後ろを出す
    void makeFolderLine() {
        char full[1280]; // ホスト版の根 (--image-dir) は長いことがある。後ろの今のフォルダが切れないように
        MenuText f(full, sizeof full);
        f.add(host_.imageRootName()).add(dir_);
        uint16_t cells[sizeof full];
        const int cols = COLS - 1; // 行の頭の空白の分
        const char* s = full;
        bool cut = false;
        // 頭から 1 字ずつ落とし、「…」(2 桁) と合わせて入るところを探す (UTF-8 の字の切れ目で)
        while (*s && layoutLine(s, cells, (int)sizeof full - 1) > (cut ? cols - 2 : cols)) {
            s++;
            while (((uint8_t)*s & 0xc0) == 0x80) s++;
            cut = true;
        }
        MenuText t(folderLine_, sizeof folderLine_);
        t.add(" ");
        if (cut) t.add("\xe2\x80\xa6"); // …
        t.add(s);
    }

    void openFiles(MenuFileKind kind, int drive) {
        filePage_ = page_;
        fileKind_ = kind;
        fileDrive_ = drive;
        fileWrite_ = false;
        fileCursor_ = 0;
        // いま選んでいるイメージのフォルダから始める (なければ、この種類の一覧で前に開いていたフォルダ)
        const char* cur = kind == MenuFileKind::FLOPPY      ? pending_.fd[drive]
                          : kind == MenuFileKind::CDROM     ? pending_.cd
                          : kind == MenuFileKind::SCSI_DISK ? pending_.sc[drive]
                                                            : pending_.hd0;
        char relBuf[LIST_PATH];
        const bool hasRel = cur[0] && host_.toListPath(cur, relBuf, sizeof relBuf);
        const char* rel = hasRel ? relBuf : nullptr;
        char start[LIST_PATH];
        if (rel) folderOf(rel, start, sizeof start);
        else copyString(start, sizeof start, lastDirSet_[(int)kind] ? lastDir_[(int)kind] : host_.imageHomeDir());
        // 開けなければ、初めのフォルダ (/pix68k/)、根の順に試す
        if (!loadDir(start) && (strcmp(start, host_.imageHomeDir()) == 0 || !loadDir(host_.imageHomeDir())) &&
            (!start[0] || !loadDir(""))) {
            clearDir(); // 根も開けない: 空の一覧
        }
        page_ = FILES;
        // いま選んでいるイメージに合わせる
        if (rel && strcmp(start, dir_) == 0) fileCursor_ = findRow(baseName(rel), false);
    }

    // 根も開けない (ドライブを抜いたなど): 空の一覧を根として出す
    void clearDir() {
        dir_[0] = 0;
        makeFolderLine();
    }
    // カーソルの行のフォルダに入る
    void enterFolder() {
        const int e = fileEntry(fileCursor_);
        if (e < 0 || !files_.isDir(e)) return;
        char prev[LIST_PATH], next[LIST_PATH];
        copyString(prev, sizeof prev, dir_);
        MenuText t(next, sizeof next);
        t.add(dir_).add(files_.name(e)); // MenuFileList::add() で、入る長さのものだけにしてある
        char shown[MenuFileList::NAME];
        copyString(shown, sizeof shown, files_.name(e));
        if (!loadDir(next)) {
            // 読み直して、入れなかったフォルダを選ぶ (消えていれば、行の範囲に収める)
            const int at = fileCursor_;
            if (!loadDir(prev) && !loadDir("")) clearDir();
            fileCursor_ = findRow(shown, true);
            if (fileCursor_ == 0) fileCursor_ = at < fileRows() ? at : fileRows() - 1;
            status_.clear();
            status_.add("cannot open ").add(shown);
            return;
        }
        fileCursor_ = files_.count() > 0 ? 2 : 1; // 中の最初の名前 (なければ [..])
    }
    // 一つ上のフォルダに戻り、出てきたフォルダにカーソルを置く
    void leaveFolder() {
        if (!dir_[0]) return;
        char child[MenuFileList::NAME], parent[LIST_PATH];
        size_t n = strlen(dir_) - 1; // 最後の /
        size_t s = n;
        while (s > 0 && dir_[s - 1] != '/') s--;
        copyString(child, sizeof child, dir_ + s); // "name/"
        copyString(parent, sizeof parent, dir_);
        parent[s] = 0;
        if (!loadDir(parent) && !loadDir("")) clearDir();
        fileCursor_ = findRow(child, true);
    }
    // 名前 (フォルダなら / で終わる) の行 (なければ 0)。同じ名前を先に、なければ大文字と小文字を区別せずに探す
    // (FAT では設定の値と大文字小文字が違っても同じファイル。ホスト版では大文字小文字だけが違うファイルもある)
    int findRow(const char* name, bool dir) const {
        int loose = 0;
        for (int i = 0; i < files_.count(); i++) {
            if (files_.isDir(i) != dir) continue;
            if (strcmp(files_.name(i), name) == 0) return i + 1 + upRows();
            if (loose == 0 && MenuFileList::sameName(files_.name(i), name)) loose = i + 1 + upRows();
        }
        return loose;
    }

    void fileKey(uint8_t u) {
        const int total = fileRows();
        switch (u) {
        case menu_key::UP:
            fileCursor_ = (fileCursor_ + total - 1) % total;
            break;
        case menu_key::DOWN:
            fileCursor_ = (fileCursor_ + 1) % total;
            break;
        case menu_key::PAGE_UP:
            fileCursor_ = fileCursor_ > 10 ? fileCursor_ - 10 : 0;
            break;
        case menu_key::PAGE_DOWN:
            fileCursor_ = fileCursor_ + 10 < total ? fileCursor_ + 10 : total - 1;
            break;
        case menu_key::HOME:
            fileCursor_ = 0;
            break;
        case menu_key::END:
            fileCursor_ = total - 1;
            break;
        case menu_key::ENTER:
        case menu_key::KP_ENTER: {
            const int e = fileEntry(fileCursor_);
            if (isUpRow(fileCursor_)) leaveFolder();
            else if (e >= 0 && files_.isDir(e)) enterFolder();
            else chooseFile();
            break;
        }
        case menu_key::RIGHT:
            enterFolder();
            break;
        case menu_key::BACKSPACE:
        case menu_key::LEFT:
            // フォルダの中なら一つ上へ。根なら主のページに戻る
            if (dir_[0]) {
                leaveFolder();
                break;
            }
            [[fallthrough]];
        case menu_key::ESC:
            // 状態の行を消すので、断られた Restart や取り出しの「もう一度選ぶと進む」も忘れてもらう
            host_.beginAction(MENU_ACTION_OTHER);
            page_ = filePage_;
            status_.clear();
            break;
        default:
            if (isMenuKey(u, true)) requestClose();
            else if (const char c = paged() ? keyChar(u) : (char)0) {
                // その字で始まる次の名前へ (フォルダとファイルを通して。最後まで行ったら頭から)
                for (int k = 1; k <= total; k++) {
                    const int i = (fileCursor_ + k) % total, e = fileEntry(i);
                    if (e < 0 || !startsWith(files_.name(e), c)) continue;
                    fileCursor_ = i;
                    break;
                }
            }
            break;
        }
    }

    // 実物のディスクに書いてよいかを尋ねるページ。はじめは No
    void writeKey(uint8_t u) {
        switch (u) {
        case menu_key::UP:
        case menu_key::LEFT:
            writeYes_ = false;
            break;
        case menu_key::DOWN:
        case menu_key::RIGHT:
            writeYes_ = true;
            break;
        case menu_key::ENTER:
        case menu_key::KP_ENTER:
            if (!writeYes_) {
                cancelWrite();
                break;
            }
            status_.clear();
            if (askPartial()) { // 次に、書いてよいかを尋ねる。また No から
                partialOk_ = true;
                writeYes_ = false;
                break;
            }
            writeBusy_ = true;
            host_.runFloppyWrite(partialOk_, status_);
            writeBusy_ = false;
            page_ = filePage_;
            break;
        case menu_key::ESC:
        case menu_key::BACKSPACE:
            cancelWrite();
            break;
        default:
            // 書き込みをやめて主のページに戻り、設定の変更が残っていれば尋ねてから閉じる
            if (isMenuKey(u, true)) {
                cancelWrite();
                requestClose();
            }
            break;
        }
    }
    bool askPartial() const { return writeInfo_.partial && !partialOk_; }
    void cancelWrite() {
        if (page_ != WRITE) return;
        host_.cancelFloppyWrite();
        page_ = filePage_;
        status_.clear();
        status_.add("not written");
    }

    void chooseFile() {
        // 設定の値 (一覧の根からのパスを fromListPath() で直したもの。MenuFileList::add() で PATH_SIZE に入るものだけにしてある)
        char path[Settings::PATH_SIZE] = "";
        const int e = fileEntry(fileCursor_);
        if (e < 0 && fileCursor_ != 0) return; // [..] か、名前のない行 (取り出しにしない)
        if (e >= 0) {
            char listPath[LIST_PATH];
            MenuText p(listPath, sizeof listPath);
            p.add(dir_).add(files_.name(e));
            host_.fromListPath(listPath, path, sizeof path);
        }
        const char* name = path;
        status_.clear();
        if (fileWrite_) {
            host_.beginAction(MENU_ACTION_OTHER);
            page_ = filePage_;
            if (name[0] == 0) return;
            writeInfo_.count = writeInfo_.badCount = 0;
            writeInfo_.partial = partialOk_ = false;
            writeYes_ = false;
            writeBusy_ = true;
            page_ = WRITE;
            const bool ok = host_.prepareFloppyWrite(name, writeInfo_, status_);
            writeBusy_ = false;
            if (!ok) page_ = filePage_;
            return;
        }
        host_.beginAction(fileKind_ == MenuFileKind::FLOPPY && !name[0] ? MENU_ACTION_EJECT + fileDrive_
                                                                         : MENU_ACTION_OTHER);
        if (fileKind_ == MenuFileKind::FLOPPY) {
            if (host_.insertDisk(fileDrive_, name, status_)) {
                copyString(pending_.fd[fileDrive_], Settings::PATH_SIZE, host_.diskName(fileDrive_));
                copyString(running_.fd[fileDrive_], Settings::PATH_SIZE, host_.diskName(fileDrive_));
                if (status_.str()[0] == 0) {
                    status_.add(fileDrive_ ? "FD1: " : "FD0: ");
                    status_.add(name[0] ? "inserted" : "ejected");
                }
            }
        } else if (fileKind_ == MenuFileKind::CDROM) {
            // CD-ROM 装置をつないでいれば、媒体をすぐ入れ替える (X68000 には、媒体が替わったことが伝わる)。
            // つないでいなければ、次の起動から
            const int r = host_.changeCd(name, status_);
            if (r > 0) {
                copyString(pending_.cd, Settings::PATH_SIZE, name);
                copyString(running_.cd, Settings::PATH_SIZE, name);
                cdSwapped();
                if (status_.str()[0] == 0) status_.add(name[0] ? "CD-ROM: inserted" : "CD-ROM: ejected");
            } else if (r == -2) {
                // 装置は空になった: 設定も、媒体なしにする
                pending_.cd[0] = 0;
                running_.cd[0] = 0;
                cdSwapped();
            } else if (r == 0) {
                copyString(pending_.cd, Settings::PATH_SIZE, name);
                // CD-ROM は SCSI につなぐ (68000 の機種は外付け SCSI ボードが要る)
                if (name[0] && pending_.cpu == 68000 && !pending_.scsiEx) status_.add("CD-ROM needs scsi_ex=on or X68030");
                else status_.add("CD-ROM is changed after Restart");
            }
        } else if (fileKind_ == MenuFileKind::SCSI_DISK) {
            copyString(pending_.sc[fileDrive_], Settings::PATH_SIZE, name);
            // SCSI のハードディスクも、68000 の機種は外付け SCSI ボードが要る。CD-ROM と同じ ID なら CD-ROM を使う
            if (name[0] && pending_.cpu == 68000 && !pending_.scsiEx)
                status_.add("SC").add((long)fileDrive_).add(" needs scsi_ex=on or X68030");
            else if (name[0] && pending_.cd[0] && pending_.cdId == fileDrive_)
                status_.add("SC").add((long)fileDrive_).add(" is used by the CD-ROM");
            else status_.add("SC").add((long)fileDrive_).add(" is changed after Restart");
        } else {
            copyString(pending_.hd0, Settings::PATH_SIZE, name);
            status_.add("HD0 is changed after Restart");
        }
        page_ = filePage_;
    }

    MenuHost& host_;
    bool open_ = false;
    bool restartPending_ = false;
    bool quitPending_ = false;
    bool updateCheckPending_ = false; // 「Check for update」を選んだ (takeUpdateCheck())
    Page page_ = MAIN;
    MenuHost::SoundInfo mixer_ = {}; // ミキサーのページを開いたときの音の様子
    bool mixerKnown_ = false;
    int cursor_ = 0;
    // いまのページを開いたページとカーソル (主のページ → System → Boards のように 2 段まで)
    static constexpr int MAX_DEPTH = 4;
    struct {
        Page page;
        int cursor;
    } from_[MAX_DEPTH] = {};
    int depth_ = 0;
    uint8_t lastItem_[PAGE_COUNT] = {}; // ページごとに、前に選んだ項目 + 1 (0 なら、まだない)
    Page filePage_ = MAIN;             // ファイルの一覧を開いたページ
    const char* midiHint_ = nullptr;   // 状態の行に出した midiHint() の案内 (出していなければ nullptr)
    int slot_ = 0;
    MenuTime stateTime_ = {};
    bool hasStateTime_ = false;
    bool quietUndrawn_ = false; // State のページに入ってから、まだ描いていない (drawn())
    uint64_t quietFrom_ = 0; // settled() を数え始める時刻
    unsigned stateFiles_ = 0; // slot_ の中身 (lookAtSlot())
    mutable char midiHelp_[40] = {};  // midiDeviceHelp() の文
    char midiDeviceOpened_[10] = {};   // 開いたときに保存してあった midi_usb_device= (stepMidiDevice())
    Settings running_, pending_;
    // 保存と再起動の確かめ (#536)
    bool prompt_ = false;
    bool savedTextMine_ = false; // 状態の行の「settings saved...」は、Save settings の項目が自分で出した
    bool promptActed_ = false; // 確かめの 1 行目を選んだ (状態の行に、その結果を書いた)
    PromptKind promptKind_ = PROMPT_RESTART;
    int promptCursor_ = 0;
    uint64_t openHash_[kSettingKeyCount] = {};  // 開いたときの pending_ の、設定ごとの keyHash()
    uint64_t savedHash_[kSettingKeyCount] = {}; // 保存してある設定の、設定ごとの keyHash()
    ProfileList profiles_;  // 起動の組み合わせ (「Boot profile」を選んだときに読む)
    int profileCursor_ = 0;
    char newName_[PROFILE_NAME_MAX + 1] = {};   // 新しい組み合わせの名前 (打っているもの)
    char newTitle_[PROFILE_TITLE_MAX + 1] = {}; // その題
    int nameRow_ = 0, nameCol_ = 0;             // 字の一覧で選んでいる所
    MenuFileList files_;
    MenuFileKind fileKind_ = MenuFileKind::FLOPPY;
    char dir_[LIST_PATH] = {};        // 一覧のフォルダ (一覧の根からの相対パス。"" か / で終わる)
    char lastDir_[4][LIST_PATH] = {}; // 種類 (MenuFileKind) ごとに、前に開いていたフォルダ
    bool lastDirSet_[4] = {};
    char folderLine_[LINE_BYTES] = {};          // 一覧の 2 行目 (いまのフォルダ)
    int fileDrive_ = 0;
    bool fileWrite_ = false; // ファイルの一覧は、実物のディスクに書くイメージを選ぶもの
    MenuHost::FloppyWriteInfo writeInfo_;
    bool writeYes_ = false, writeBusy_ = false, partialOk_ = false;
    int fileCursor_ = 0;
    char statusBuf_[LINE_BYTES];
    MenuText status_;
    MenuWifi wifi_;
    MenuBt bt_;
    mutable char labelBuf_[LINE_BYTES] = {};
};

} // namespace platform
