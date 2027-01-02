// ベアメタル版の USB の入力 (マウス、ゲームパッド) を platform::InputSink の形に直す道具。
// Circle に依存しないので、ホストの単体テスト (tests/unit/input_map_test.cpp) で確かめられる。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/menu.h"
#include "platform/platform.h"

namespace platform {

// USB マウスのレポートを溜め、送れるときに送る。送り先 (コア間のキュー) が満杯でも、移動量は足し合わせて
// 次に送り、押したボタンは少なくとも 1 回は押したと送る (押してすぐ離したクリックを落とさない)。
// emit(dx, dy, buttons) は送れたら true を返す。1 回に送る移動量は ±limit まで (残りは次に送る)
class MouseTracker {
public:
    explicit MouseTracker(int limit = 2047) : limit_(limit) {}
    void reset() {
        dx_ = dy_ = 0;
        buttons_ = latched_ = 0;
        dirty_ = false;
    }
    // レポートを受け取り、送れるだけ送る
    template <typename Emit>
    bool report(int dx, int dy, uint8_t buttons, Emit&& emit) {
        dx_ = addClamped(dx_, dx);
        dy_ = addClamped(dy_, dy);
        latched_ |= (uint8_t)(buttons & ~buttons_); // 離していたのに押されていたボタン。離しても、送るまで残す
        buttons_ = buttons;
        dirty_ = true; // 変化がなくても、レポートごとに 1 回は送る
        return flush(emit);
    }
    // ボタンをすべて離したことにする (マウスが外れたとき)
    template <typename Emit>
    bool releaseAll(Emit&& emit) {
        return report(0, 0, 0, emit);
    }
    // まだ送れていないものを送る。すべて送れたら true
    template <typename Emit>
    bool flush(Emit&& emit) {
        for (int guard = 0; dirty_ && guard < 64; guard++) {
            int sx = clamp(dx_), sy = clamp(dy_);
            uint8_t b = (uint8_t)(buttons_ | latched_);
            if (!emit(sx, sy, b)) return false;
            dx_ -= sx;
            dy_ -= sy;
            bool sentLatched = latched_ != 0 && b != buttons_;
            latched_ = 0;
            // 押したことにして送ったボタンをもう離していれば、離したことも送る
            dirty_ = sentLatched || dx_ != 0 || dy_ != 0;
        }
        return !dirty_;
    }
    bool pending() const { return dirty_; }

private:
    // 溜める量は int の範囲で飽和させる (pix68k の決めごと。#639)
    static int addClamped(int sum, int d) {
        const int64_t v = (int64_t)sum + d;
        return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int)v;
    }
    int clamp(int v) const { return v > limit_ ? limit_ : v < -limit_ ? -limit_ : v; }
    int limit_;
    int dx_ = 0, dy_ = 0;
    uint8_t buttons_ = 0, latched_ = 0;
    bool dirty_ = false;
};

// 設定メニューかミキサー (X68000 に入力を送らない画面) を閉じたときに押していたマウスのボタンを、一度離すまで送らない。
// X68000 に送らない間も report() を呼び、押しているボタンを覚える (USB の割り込みか、割り込みを止めて触る)
class MouseButtonMask {
public:
    // いま押しているボタンを受け取り、X68000 に送るボタンを返す。menuOpen なら送らない (返す値を使わない)
    uint8_t report(uint8_t buttons, bool menuOpen) {
        raw_ = buttons;
        if (menuOpen) return 0;
        masked_ &= buttons;
        return (uint8_t)(buttons & ~masked_);
    }
    void closed() { masked_ = raw_; }
    void reset() { raw_ = masked_ = 0; } // 全部のボタンを離したことにするとき (ホスト版)

private:
    uint8_t raw_ = 0, masked_ = 0;
};

// USB ゲームパッドの状態 → ジョイスティックのビット (InputSink::JOY_*)
struct GamePadInput {
    // known: Circle が配置を知っているゲームパッド (GamePadPropertyIsKnown)。そのときの buttons のビットは
    // Circle の TGamePadButton (usbgamepad.h): Y bit7、B bit8、A bit9、X bit10、上 bit15、右 bit16、下 bit17、左 bit18
    bool known = false;
    // ソニーのゲームパッド (DualShock など): ○ (B のビット) をトリガ A、× (A のビット) をトリガ B にする。日本のソニーの
    // ゲーム機では ○ が決定、× が戻るなので、設定メニューの決定 / 戻る (トリガ A / B) もそれに合う。□ と △ (連射) は変えない
    bool sony = false;
    // A のビットが右のボタン、B のビットが下のボタン (任天堂の並び)。false なら A が下、B が右。sixButtonBits() だけが見る
    bool eastA = false;
    unsigned buttons = 0;
    int nhats = 0;
    int hat = 8;   // 最初のハット: 0 上、1 右上、2 右 ... 7 左上 (時計回り)。それ以外は離している
    int naxes = 0; // 最初の 2 本 (X、Y) だけ見る
    int value[2] = {0, 0}, minimum[2] = {0, 0}, maximum[2] = {255, 255};
};

// コンフィグレーション記述子 (config から total バイト。インタフェースなどの記述子が後ろに続く) の中の、インタフェース
// iface の HID 記述子の先頭。なければ nullptr。返した記述子は bLength (先頭のバイト) の終わりまで total に収まっている。
// 記述子はどれも先頭が長さ、次が種類 (USB 2.0 の 9.5)。インタフェース記述子の 3 バイト目が番号、4 バイト目が代替設定
// (同 9.6.5)、HID 記述子の種類は $21 (HID 1.11 の 7.1)。
// 決めごと (#639): 代替設定 0 の HID 記述子だけを見る。探す途中に、長さが 2 より小さいか total をはみ出す記述子があれば nullptr
inline const uint8_t* hidDescriptor(const uint8_t* config, unsigned total, int iface) {
    enum { DESC_INTERFACE = 0x04, DESC_HID = 0x21 };
    bool inside = false; // 探しているインタフェースの代替設定 0 の中
    for (unsigned at = 0; total - at >= 2;) {
        const uint8_t* d = config + at;
        const unsigned size = d[0];
        if (size < 2 || size > total - at) return nullptr;
        if (d[1] == DESC_INTERFACE) inside = size >= 4 && d[2] == iface && d[3] == 0;
        else if (d[1] == DESC_HID && inside) return d;
        at += size;
    }
    return nullptr;
}

// インタフェース iface のレポート記述子の種類 ($22) と長さ。読めなければ false (そのときの type と length は決めない)。
// HID 記述子 (HID 1.11 の 6.2.1) は、6 バイト目が続く記述子の数で、7 バイト目から種類 1 バイトと長さ 2 バイト (下位が先)
// の組が並ぶ。物理記述子 ($23) が先に来ることもあるので、$22 を探す
inline bool hidReportDescriptorInfo(const uint8_t* config, unsigned total, int iface, uint8_t& type, unsigned& length) {
    const uint8_t* d = hidDescriptor(config, total, iface);
    if (!d || d[0] < 6) return false;
    const uint8_t* const end = d + d[0]; // 数 (bNumDescriptors) が多すぎても、記述子の外は読まない
    const uint8_t* p = d + 6;
    for (int n = d[5]; n > 0 && end - p >= 3; n--, p += 3) {
        if (p[0] != 0x22) continue;
        type = p[0];
        length = p[1] | (unsigned)p[2] << 8;
        return length != 0;
    }
    return false;
}

// インタフェース iface の HID 記述子の bCountryCode (HID 1.11 の 6.2.1 の 5 バイト目。0 は国を示していない)。読めなければ false
inline bool hidCountryCode(const uint8_t* config, unsigned total, int iface, uint8_t& country) {
    const uint8_t* d = hidDescriptor(config, total, iface);
    if (!d || d[0] < 5) return false;
    country = d[4];
    return true;
}

// レポート記述子から、最初のハットの論理最小値と論理最大値を読む。8 方向 (最大値 - 最小値 = 7) のハットだけを使う
// (決めごと。#639)。読めなければ false。
// 項目の形は HID 1.11 の 6.2.2.2 (短い項目) と 6.2.2.4〜6.2.2.8、値は 5.8 (2 の補数、下位が先)。用途は HUT 1.5 の 4 章:
// Generic Desktop ($01) の Joystick ($04) か Game Pad ($05) の中の Hat Switch ($39)。
// どの項目を最初のハットとするかは、値を読む Circle (CUSBGamePadStandardDevice::DecodeReport()) に合わせる。Circle は:
// - 用途の値だけを見て、Usage Page は Button ($09) への切り替えしか見ない。ハットとみなすのは、ゲームパッドの用途のあと、
//   前の軸かボタンの Input が済んでから来た $39
// - Input (Data、Variable) で Report Count が 1 以上のときに値を入れる。ほかの Input では状態を変えない
// - 2 つ目の Report ID の項目で読むのをやめる (0 でない Report ID のとき)。そこから先のハットは、ないものとみなす (決めごと)
// Circle が最初のハットとした項目が Generic Desktop のハットでなければ、あとに本物のハットがあっても false (決めごと。
// Circle が渡す値と論理範囲が食い違わないように)。
// Push / Pop (6.2.2.7) は Circle は無視するが、範囲は HID のとおりに読む。積める深さを 4 とし、あふれたときと、
// Push のない Pop があったときは false にする (決めごと)
// 論理範囲が書かれていなければ物理範囲を使うのも Circle と同じ (決めごと。HID の規格にはない)。
// 長い項目 (6.2.2.3) がハットより前にあれば false (決めごと)
inline bool hidHatLogicalRange(const uint8_t* desc, unsigned len, int& lmin, int& lmax) {
    enum { PAGE_DESKTOP = 0x01, PAGE_BUTTON = 0x09 };
    enum { USAGE_JOYSTICK = 0x04, USAGE_GAMEPAD = 0x05, USAGE_X = 0x30, USAGE_SLIDER = 0x36, USAGE_HAT = 0x39 };
    struct Limit {
        bool set;
        int32_t value;
    };
    // グローバル項目のうち使うもの。Push / Pop (6.2.2.7) で出し入れする
    struct Globals {
        uint32_t page;
        Limit logicalMin, logicalMax, physicalMin, physicalMax;
    };
    static constexpr int STACK = 4;
    Globals g = {}, saved[STACK];
    int depth = 0;
    enum { OUTSIDE, PAD, BUTTON, AXIS, HAT } state = OUTSIDE; // Circle の状態
    bool pad = false;     // Generic Desktop の Joystick か Game Pad が出てきた
    bool desktop = false; // 状態を HAT にした $39 が、Generic Desktop のものか
    uint32_t count = 0, reportId = 0;
    for (unsigned at = 0; at < len;) {
        const unsigned prefix = desc[at++];
        if (prefix == 0xfe) return false; // 長い項目
        const unsigned size = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (size > len - at) return false; // 途中で切れている
        uint32_t u = 0;
        for (unsigned i = 0; i < size; i++) u |= (uint32_t)desc[at + i] << (8 * i);
        at += size;
        // 符号を付けた値 (5.8)
        const int32_t s = size == 1 ? (int8_t)u : size == 2 ? (int16_t)u : (int32_t)u;
        switch (prefix & 0xfc) {
        case 0x04: // Usage Page
            g.page = u;
            if (u == PAGE_BUTTON && state == PAD) state = BUTTON;
            break;
        case 0x14: g.logicalMin = {true, s}; break;
        case 0x24: g.logicalMax = {true, s}; break;
        case 0x34: g.physicalMin = {true, s}; break;
        case 0x44: g.physicalMax = {true, s}; break;
        case 0x84: // Report ID
            if (reportId != 0) return false;
            reportId = u;
            break;
        case 0x94: count = u; break; // Report Count
        case 0xa4:                   // Push
            if (depth == STACK) return false;
            saved[depth++] = g;
            break;
        case 0xb4: // Pop
            if (depth == 0) return false;
            g = saved[--depth];
            break;
        case 0x08: // Usage
            if (u == USAGE_JOYSTICK || u == USAGE_GAMEPAD) {
                state = PAD;
                if (g.page == PAGE_DESKTOP) pad = true;
            } else if (state == PAD && u == USAGE_HAT) {
                state = HAT;
                desktop = g.page == PAGE_DESKTOP;
            } else if (state == PAD && u >= USAGE_X && u <= USAGE_SLIDER) {
                state = AXIS;
            }
            break;
        case 0x80: { // Input
            if ((u & 3) != 2 || state == OUTSIDE) break;
            const bool hat = state == HAT && count != 0;
            state = PAD;
            if (!hat) break;
            const Limit& lo = g.logicalMin.set ? g.logicalMin : g.physicalMin;
            const Limit& hi = g.logicalMax.set ? g.logicalMax : g.physicalMax;
            if (!pad || !desktop || !lo.set || !hi.set) return false;
            if ((int64_t)hi.value - lo.value != 7) return false;
            lmin = lo.value;
            lmax = hi.value;
            return true;
        }
        default: break;
        }
    }
    return false;
}

// ハットの生の値を、0 (上) から時計回りに 7 (左上)、離しているときは 8 に直す。Circle は論理最小値を引かずに渡すので、
// 上が 0 の機種 (0-7) と 1 の機種 (1-8) がある。範囲の外の値は離している (HUT 1.5 の Hat Switch の Null state)。
// 論理最小値が分からないときに値から決める方法は pix68k の決めごと (docs/baremetal.md のハットの段落):
// 0 と 8 のうち先に来たほうを離した値とみなし、8 なら 0-7、0 なら 1-8 の機種とする。9 以上が来たら 0-7 に直す
class HatDecoder {
public:
    // base: 論理最小値 (0 か 1)。ほかの値なら、来た値から決める
    void reset(int base = -1) {
        known_ = base == 0 || base == 1;
        base_ = known_ ? base : -1;
    }
    int decode(int raw) {
        if (!known_) {
            if (raw > 8) base_ = 0;
            else if (base_ < 0 && (raw == 0 || raw == 8)) base_ = raw == 0 ? 1 : 0;
        }
        const int up = base_ == 1 ? 1 : 0; // 決まるまでは 0-7 として読む
        return raw >= up && raw <= up + 7 ? raw - up : 8;
    }
    // 上の値 (0 か 1)。まだ決まっていなければ -1
    int base() const { return base_; }

private:
    bool known_ = false; // reset() で決めた (値を見て変えない)
    int base_ = -1;
};

// ふつうのジョイスティックの連射のボタン (Circle の TGamePadButton のビット): 上のボタン (Y、△) がトリガ A、
// 左のボタン (X、□) がトリガ B
constexpr unsigned JOY_TURBO_A_BUTTON = 1u << 7, JOY_TURBO_B_BUTTON = 1u << 10;

// 任天堂の並びのゲームパッド (Switch の Pro コントローラや互換品) は、上のボタンが X、左のボタンが Y。Circle は刻印の
// とおり X を bit10、Y を bit7 で返すので、ほかのゲームパッド (上が bit7、左が bit10) と位置が合うよう入れ替える。
// 連射とサイバースティックの C / D は、ボタンの位置で決めているため
inline unsigned padButtonsByPosition(unsigned buttons, bool nintendo) {
    if (!nintendo) return buttons;
    const unsigned x = buttons & (1u << 10), y = buttons & (1u << 7);
    return (buttons & ~((1u << 10) | (1u << 7))) | (x ? 1u << 7 : 0) | (y ? 1u << 10 : 0);
}

inline uint8_t joystickBits(const GamePadInput& in) {
    typedef InputSink S;
    uint8_t v = 0;
    if (in.known) {
        if (in.buttons & (1u << 15)) v |= S::JOY_UP;
        if (in.buttons & (1u << 16)) v |= S::JOY_RIGHT;
        if (in.buttons & (1u << 17)) v |= S::JOY_DOWN;
        if (in.buttons & (1u << 18)) v |= S::JOY_LEFT;
        const unsigned a = in.sony ? 1u << 8 : 1u << 9, b = in.sony ? 1u << 9 : 1u << 8; // ソニーのパッドは ○ が A、× が B
        // 上のボタン (Y、△) はトリガ A の連射、左のボタン (X、□) はトリガ B の連射。ここでは押したままとして返し、
        // X68000 に渡すところで押す / 離すを繰り返す (joystickTurboBits()、TurboPhase)
        if (in.buttons & (a | JOY_TURBO_A_BUTTON)) v |= S::JOY_A;
        if (in.buttons & (b | JOY_TURBO_B_BUTTON)) v |= S::JOY_B;
    } else {
        // 配置が分からないときは、1 番目のボタンをトリガ A、2 番目を B にする
        if (in.buttons & 1u) v |= S::JOY_A;
        if (in.buttons & 2u) v |= S::JOY_B;
    }
    if (in.nhats > 0 && in.hat >= 0 && in.hat <= 7) {
        static const uint8_t kHat[8] = {
            S::JOY_UP, S::JOY_UP | S::JOY_RIGHT, S::JOY_RIGHT, S::JOY_RIGHT | S::JOY_DOWN,
            S::JOY_DOWN, S::JOY_DOWN | S::JOY_LEFT, S::JOY_LEFT, S::JOY_LEFT | S::JOY_UP,
        };
        v |= kHat[in.hat];
    }
    // アナログの軸: 真ん中から振れ幅の 40% までは遊び
    for (int a = 0; a < 2 && a < in.naxes; a++) {
        // 64 ビットで計算する (最小値と最大値が int の端に近い機種でもあふれないように)
        const int64_t lo = in.minimum[a], hi = in.maximum[a];
        if (hi <= lo) continue;
        const int64_t center = lo + (hi - lo) / 2;
        const int64_t dead = (hi - lo) * 2 / 10; // 半分の幅の 40%
        const int64_t d = (int64_t)in.value[a] - center;
        if (d < -dead) v |= a == 0 ? S::JOY_LEFT : S::JOY_UP;
        if (d > dead) v |= a == 0 ? S::JOY_RIGHT : S::JOY_DOWN;
    }
    return v;
}

// joystickBits() のトリガのうち、連射にするもの (連射のボタンだけで押しているトリガ。同じトリガのふつうのボタンも
// 押していれば、押したままにする)
inline uint8_t joystickTurboBits(const GamePadInput& in) {
    typedef InputSink S;
    if (!in.known) return 0;
    const unsigned a = in.sony ? 1u << 8 : 1u << 9, b = in.sony ? 1u << 9 : 1u << 8;
    uint8_t v = 0;
    if ((in.buttons & JOY_TURBO_A_BUTTON) && !(in.buttons & a)) v |= S::JOY_A;
    if ((in.buttons & JOY_TURBO_B_BUTTON) && !(in.buttons & b)) v |= S::JOY_B;
    return v;
}

// 6 ボタンのコントローラーにしたポート (joySixButton()) に送る、InputSink::JOY_* のビット。ボタンは位置で決める
// (右が A、下が B、上が X、左が Y)。連射にはしない (joy1_map= で連射にするのは、このあとの SixMap)。Start / Select も送る。
// pads.txt のゲームパッドは、a、b、turbo_a、turbo_b、l、r に決めたボタンが A、B、X、Y、L、R になる。
// 配置が分からないゲームパッドは、joystickBits() と同じく 1 番目と 2 番目のボタンだけ
inline uint16_t sixButtonBits(const GamePadInput& in) {
    typedef InputSink S;
    const uint8_t two = joystickBits(in);
    if (!in.known) return two;
    uint16_t v = two & (S::JOY_UP | S::JOY_DOWN | S::JOY_LEFT | S::JOY_RIGHT);
    const unsigned east = in.eastA ? 1u << 9 : 1u << 8, south = in.eastA ? 1u << 8 : 1u << 9;
    if (in.buttons & east) v |= S::JOY_A;
    if (in.buttons & south) v |= S::JOY_B;
    if (in.buttons & (1u << 7)) v |= S::JOY_X;
    if (in.buttons & (1u << 10)) v |= S::JOY_Y;
    if (in.buttons & (1u << 5)) v |= S::JOY_L;
    if (in.buttons & (1u << 6)) v |= S::JOY_R;
    if (in.buttons & ((1u << 14) | (1u << 19))) v |= S::JOY_START;  // Start か +
    if (in.buttons & ((1u << 11) | (1u << 20))) v |= S::JOY_SELECT; // Select か -
    return v;
}

// 連射の押す / 離す: 連射にしているボタン (ビットごと) を、押したフレームから数えて 2 フレーム押し、2 フレーム離すのを
// 繰り返す (60Hz で 1 秒に 15 回。押す / 離すが 2 フレームずつ続くので、フレームごとに読むゲームが取りこぼさない。
// 押したフレームから「押す」で始まるので、短く押しても 1 回は届く)。ボタンごとに数えるので、連射のボタンを足しても、
// 先に押していたボタンの押す / 離すはずれない。ふつうのジョイスティックとサイバースティックで同じものを使う
class TurboPhase {
public:
    // turbo: いま連射にしているボタン。frame: X68000 のフレームの番号。「押す」の側にあるボタンを返す。
    // again: 前に呼んだあとで押し直したボタン (呼ぶ間に離して押したもの。ずっと押していたように見えても、「押す」から
    // 始め直す)
    uint16_t on(uint16_t turbo, unsigned long frame, uint16_t again = 0) {
        uint16_t v = 0;
        for (int i = 0; i < 16; i++) {
            const uint16_t bit = (uint16_t)(1u << i);
            if (!(turbo & bit)) continue;
            if (!(seen_ & bit) || (again & bit)) at_[i] = frame;
            if (((frame - at_[i]) & 2) == 0) v |= bit;
        }
        seen_ = turbo;
        return v;
    }

private:
    unsigned long at_[16] = {};
    uint16_t seen_ = 0;
};

// ベアメタル版で、USB を受けるコアから X68000 のコアに渡すジョイスティックの 1 語: bit 0〜11 がボタンと方向、bit 12 がポート、
// bit 16〜21 が連射にするボタン (JOY_A から JOY_R までの 6 つ)。bit 28 から上は、イベントの種類に空けておく
struct JoyWord {
    static constexpr uint32_t pack(int port, uint16_t bits, uint16_t turbo) {
        return (uint32_t)((turbo >> 4) & 0x3f) << 16 | (uint32_t)(port & 1) << 12 | (bits & 0xfffu);
    }
    static constexpr int port(uint32_t v) { return (int)((v >> 12) & 1); }
    static constexpr uint16_t bits(uint32_t v) { return (uint16_t)(v & 0xfff); }
    static constexpr uint16_t turbo(uint32_t v) { return (uint16_t)(((v >> 16) & 0x3f) << 4 & bits(v)); }
};

// 配置の分かるゲームパッド → サイバースティック (InputSink::AnalogStick。ポートを joy1= / joy2= で cyber にしたとき)。
// buttons は Circle の TGamePadButton のビット、axes は左スティックの X、Y、右スティックの X、Y、LT (L2)、RT (R2) の順
// (それぞれ値、最小、最大。X は左、Y は上が小さい。LT / RT は離したときが最小)。
// 割り当ては cyberStickFromPad() の説明と docs/cyberstick.md。
// スロットル (ch[2]) は値が大きいほうが速い (アフターバーナーは、値が大きいほど速く飛ぶ)。タッチパッドで動かした位置
// (throttleBase。CyberTouchThrottle) に、スロットルのスティックの上下のずれを足して $00〜$FF に収める。足し算にしたのは、タッチパッドで
// 決めた位置を基準にして、スティックで一時的に速さを変え、離せば基準に戻るようにするため。
// 軸の中央は CyberCenter で補正し、そこから振れ幅の 4% までを中央 ($80) にそろえる (cyberAxis())
struct CyberPadAxis {
    static constexpr int NOMINAL = -0x7fffffff; // center を決めていない (最小と最大の真ん中を使う)
    int value = 0, minimum = 0, maximum = 255;
    int center = NOMINAL; // 手を離したときの値 (CyberCenter が覚える。スティックごとに少しずれている)
    int64_t nominalCenter() const { return (int64_t)minimum + ((int64_t)maximum - minimum + 1) / 2; }
};
// 軸の値を $00〜$FF にする。center (手を離したときの値) が $80 になり、そこから振れ幅の 4% までは $80 にそろえる
// (補正したあとに残る揺れを消す)。遊びの外は、端まで倒すと $00 / $FF に届くよう、中央から端までをそれぞれ伸ばす
inline uint8_t cyberAxis(const CyberPadAxis& a) {
    const int64_t lo = a.minimum, hi = a.maximum;
    if (hi <= lo) return 0x80;
    int64_t v = a.value;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    int64_t center = a.center == CyberPadAxis::NOMINAL ? a.nominalCenter() : a.center;
    if (center < lo) center = lo;
    if (center > hi) center = hi;
    const int64_t dead = (hi - lo) * 4 / 100;
    if (v >= center - dead && v <= center + dead) return 0x80;
    if (v < center) {
        const int64_t span = (center - dead) - lo; // 遊びの端から最小まで
        if (span <= 0) return 0x00;
        return (uint8_t)((v - lo) * 0x80 / span > 0x7f ? 0x7f : (v - lo) * 0x80 / span);
    }
    const int64_t span = hi - (center + dead);
    if (span <= 0) return 0xff;
    const int64_t r = 0x80 + (v - (center + dead)) * 0x7f / span;
    return (uint8_t)(r > 0xff ? 0xff : r);
}
// スティックの中央の補正: 手を離したスティックは、ばねで決まった位置に戻って動かなくなる。軸の値が need 回続けて
// ほとんど動かず (振れ幅の 1% 以内)、真ん中から振れ幅の 16% 以内なら、その値を中央として覚える。動かしている間や、
// 戻る途中の値は覚えない (続けて同じ値にならない)。大きく倒したまま止めている値も覚えない (16% より外)。
// 手で少しだけ (X も Y も 16% 以内に) 倒したまま 1 秒ほど止めていると、その位置を中央として覚えることがあるが、
// 手を離せば 1 秒ほどで覚え直す。
// apply() は決まった間隔で呼ぶ (ホスト版はフレームごと、ベアメタル版は主ループから 5 ミリ秒ごと)。need はおよそ 1 秒分の回数。
// 変わったときしかレポートを送らないゲームパッドがあるので、レポートの数では数えない。
// 左スティックの X、Y、右スティックの X、Y の 4 本
class CyberCenter {
public:
    static constexpr int AXES = 4;
    explicit CyberCenter(int need = 55) : need_(need) {}
    void setNeed(int need) { need_ = need; }
    void forget() { *this = CyberCenter(need_); } // ゲームパッドを外したとき
    // いまの値を見て、止まっていれば中央を覚え、axes に center を入れる。
    // スティック 1 本の X と Y の両方が止まっていて、どちらも真ん中の近くのときだけ、2 軸まとめて覚える (片方の軸を
    // 大きく倒している間に、もう片方の軸だけを覚えない)。sticks は覚えてよいスティック (bit0 左、bit1 右)。
    // スロットルに使うスティックは、倒した位置を保つ使い方をするので、覚えさせない (cyberAimSticks())
    void apply(CyberPadAxis* axes, int naxes, unsigned sticks = 3) {
        const int n = naxes < AXES ? naxes : AXES;
        bool ok[AXES] = {false, false, false, false};
        for (int i = 0; i < n; i++) {
            const int64_t range = (int64_t)axes[i].maximum - axes[i].minimum;
            if (range <= 0) continue;
            const int64_t v = axes[i].value;
            int64_t tol = range / 100;
            if (tol < 1) tol = 1;
            const int64_t d = v - still_[i];
            if (count_[i] > 0 && d >= -tol && d <= tol) {
                if (count_[i] < need_) count_[i]++;
            } else {
                still_[i] = axes[i].value;
                count_[i] = 1;
            }
            const int64_t off = (int64_t)still_[i] - axes[i].nominalCenter();
            ok[i] = count_[i] >= need_ && off * 100 >= -range * 16 && off * 100 <= range * 16;
        }
        for (int stick = 0; stick < AXES / 2; stick++) {
            const int x = stick * 2, y = x + 1;
            if (!(sticks & (1u << stick))) {
                // 覚えさせないスティック: 前に覚えた中央も捨てる (スティックを入れ替えたあとのスロットルに残さない)
                center_[x] = CyberPadAxis::NOMINAL;
                if (y < AXES) center_[y] = CyberPadAxis::NOMINAL;
                continue;
            }
            if (y >= n || !ok[x] || !ok[y]) continue;
            center_[x] = still_[x];
            center_[y] = still_[y];
        }
        for (int i = 0; i < n; i++) axes[i].center = center_[i];
    }
    // 覚えた中央を axes に入れるだけ (数えない。apply() の合間に届いた値に使う)
    void assign(CyberPadAxis* axes, int naxes) const {
        const int n = naxes < AXES ? naxes : AXES;
        for (int i = 0; i < n; i++) axes[i].center = center_[i];
    }
    int center(int i) const { return center_[i]; }
    bool learned() const {
        for (int c : center_)
            if (c != CyberPadAxis::NOMINAL) return true;
        return false;
    }

private:
    int need_;
    int still_[AXES] = {0, 0, 0, 0}; // 止まっているかを見ている値
    int count_[AXES] = {0, 0, 0, 0}; // その値の近くが続いた回数
    int center_[AXES] = {CyberPadAxis::NOMINAL, CyberPadAxis::NOMINAL, CyberPadAxis::NOMINAL, CyberPadAxis::NOMINAL};
};
// LT / RT の押し込み (離して 0、いっぱいで $80)
inline int cyberTrigger(const CyberPadAxis& a) {
    const int64_t lo = a.minimum, hi = a.maximum;
    if (hi <= lo) return 0;
    int64_t v = a.value;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return (int)((v - lo) * 0x80 / (hi - lo));
}
// タッチパッドのスロットル: 指を前後に動かした分だけ、スロットルの位置を動かす (本物のレバーのように、指を離すとその位置で
// 止まる)。触れた瞬間は変えない (触れた場所には飛ばない)。奥 (y が小さいほう) に動かすと速い ($FF の側)。
// タッチパッドの縦いっぱい (height) を動かすと、スロットルの端から端まで動く。触るまでは中央 ($80)。
// 指が触れている間は touch()、離れたら release() を呼ぶ (1 本目の指だけを渡す)。タッチパッドを押し込んだら center()
class CyberTouchThrottle {
public:
    void touch(int y, int height) {
        if (height < 2) return;
        if (y < 0) y = 0;
        if (y > height - 1) y = height - 1;
        if (height != height_) {
            // 高さが分かった (変わった): いまの値を、その刻みに直す
            pos_ = (int64_t)value() * (height - 1);
            height_ = height;
            touching_ = false;
        }
        if (!touching_) {
            // 触れた瞬間: 場所を覚えるだけ (位置は端数ごとそのまま。指を置き直しても、動かした分が消えない)
            touching_ = true;
            lastY_ = y;
            return;
        }
        pos_ += (int64_t)(lastY_ - y) * 0xff;
        const int64_t max = (int64_t)0xff * (height_ - 1);
        if (pos_ < 0) pos_ = 0;
        if (pos_ > max) pos_ = max;
        lastY_ = y;
    }
    void release() { touching_ = false; }
    // スロットルを中央に戻す (タッチパッドを押し込んだとき)。指を置いたままなら、そこからまた動かした分だけ動く
    void center() {
        if (height_ >= 2) pos_ = (int64_t)0x80 * (height_ - 1);
    }
    void reset() {
        touching_ = false;
        height_ = 0;
        pos_ = 0;
    }
    int value() const { return height_ < 2 ? 0x80 : (int)(pos_ / (height_ - 1)); }

private:
    bool touching_ = false;
    int height_ = 0, lastY_ = 0;
    int64_t pos_ = 0; // 値 x (height_ - 1)。端数を捨てずに持つ
};
// スロットルのスティックを離したとみる幅 (CyberStickHold::RELEASED_THROTTLE と同じ値。busy の判定に使う)
constexpr int CYBER_RELEASED = 0x33;
// 割り当ての設定 (cyberStickFromPad() の flags)
enum CyberFlag : unsigned {
    CYBER_SWAP = 1,     // cyber_swap=on: 左スティックがスティック、右スティックの上下がスロットル (既定はその逆)
    CYBER_INVERT_Y = 2, // cyber_invert_y=on: スティックの上下を反転する (上に倒すと $FF の側。ゲームでは機体が上がる)
};
// スティック (機体を動かすほう) に使うゲームパッドのスティック (CyberCenter::apply() の sticks。bit0 左、bit1 右)
inline unsigned cyberAimSticks(unsigned flags) { return (flags & CYBER_SWAP) ? 1u : 2u; }
// 連射 (RB / LB): 押している間、サイバースティックのボタンを 2 フレーム押して 2 フレーム離すのを繰り返す (TurboPhase)
// 割り当て (本物のサイバースティックは、スティックを右手、スロットルを左手で持つ。それに合わせる):
//   右スティック → スティック。左スティックの上下 → スロットル (タッチパッドで動かした位置 throttleBase に、ずれを足す。
//   上が速い)。CYBER_SWAP なら左右のスティックを入れ替える
//   RT (R2) → B (人さし指のトリガ)、RB (R1) → B の連射、LT (L2) → A、LB (L1) → A の連射、L3 → E1、R3 → E2、
//   十字キーの上 / 下 → E2 / E1、B (○) / A (×) → A' / B' (パネルの A / B。○ が決定の側)、X (□) → C、Y (△) → D、
//   Start / Select (+ / -) → START / SELECT。十字キーの左右は使わない
// turbo には、連射にするサイバースティックのボタン (いま連射のボタンを押しているもの) を返す。
// busy には、値には出ないが、まだ倒しているものがあるかを返す (スロットルが端に届いていると、スロットルのスティックを
// 倒していても値に出ない。CyberStickHold が使う)
inline InputSink::AnalogStick cyberStickFromPad(unsigned buttons, int naxes, const CyberPadAxis* axes, int throttleBase = 0x80,
                                                unsigned flags = 0, uint16_t* turbo = nullptr, bool* busy = nullptr) {
    typedef InputSink S;
    S::AnalogStick st;
    if (turbo) {
        *turbo = (buttons & (1u << 6)) ? (uint16_t)S::ANALOG_B : (uint16_t)0;
        if (buttons & (1u << 5)) *turbo |= S::ANALOG_A;
    }
    auto clamp8 = [](int t) { return (uint8_t)(t < 0 ? 0 : t > 0xff ? 0xff : t); };
    const int aim = (flags & CYBER_SWAP) ? 0 : 2;      // スティックに使う軸 (X。Y はその次)
    const int thr = (flags & CYBER_SWAP) ? 3 : 1;      // スロットルに使う軸 (もう一方のスティックの Y)
    if (naxes > aim) st.ch[1] = cyberAxis(axes[aim]);
    if (naxes > aim + 1) {
        const int v = cyberAxis(axes[aim + 1]);
        // 反転: $00 (上) 〜 $80 〜 $FF (下) を、$FF 〜 $80 〜 $00 に
        st.ch[0] = (flags & CYBER_INVERT_Y) ? (uint8_t)(v < 0x80 ? (0x100 - v > 0xff ? 0xff : 0x100 - v) : 0x80 - (v - 0x80) * 0x80 / 0x7f)
                                            : (uint8_t)v;
    }
    {
        const int ty = naxes > thr ? (int)cyberAxis(axes[thr]) : 0x80;
        st.ch[2] = clamp8(throttleBase + 0x80 - ty); // 上 ($00) で +$80、下 ($FF) で -$7F
        if (busy) *busy = ty < 0x80 - CYBER_RELEASED || ty > 0x80 + CYBER_RELEASED;
    }
    // LT / RT は、押し込みの量が分かれば 1/4 を超えたら押したことにする (分からなければボタンのビット)
    // (押し込みの量をいつも 0 で返すゲームパッドもあるので、量が分かるときも、ボタンのビットが立っていれば押したことにする)
    const bool lt = (naxes > 5 && cyberTrigger(axes[4]) > 0x20) || (buttons & (1u << 3)) != 0;
    const bool rt = (naxes > 5 && cyberTrigger(axes[5]) > 0x20) || (buttons & (1u << 4)) != 0;
    if (rt) st.buttons |= S::ANALOG_B;
    if (lt) st.buttons |= S::ANALOG_A;
    static const struct {
        unsigned pad;
        uint16_t stick;
    } kMap[] = {
        {1u << 12, S::ANALOG_E1}, {1u << 13, S::ANALOG_E2}, {1u << 8, S::ANALOG_A2},  {1u << 9, S::ANALOG_B2},
        {1u << 10, S::ANALOG_C},  {1u << 7, S::ANALOG_D},   {1u << 15, S::ANALOG_E2}, {1u << 17, S::ANALOG_E1},
        {1u << 14, S::ANALOG_START}, {1u << 11, S::ANALOG_SELECT},
        {1u << 19, S::ANALOG_START}, {1u << 20, S::ANALOG_SELECT}, // + / - (Switch の Pro コントローラなど)
    };
    for (const auto& m : kMap)
        if (buttons & m.pad) st.buttons |= m.stick;
    return st;
}
// 設定メニューやミキサーを開いている間と、閉じたあとにスティックとボタンをすべて離すまでは、サイバースティックを
// 中央で何も押していない状態にする (閉じたときに握っていたトリガや倒していたスティックを、X68000 に渡さない)。
// 中央の判定は、中央から $10 以内 (RELEASED)。スロットルは、タッチパッドで決めた
// 位置 (throttleBase。CyberTouchThrottle) を中央とみなし、抑えている間もその位置を出す (レバーは動かない)
class CyberStickHold {
public:
    // menuOpen: 入力をメニューに渡している。st: いまのゲームパッドから作った状態。返すのは X68000 に渡す状態
    // busy: st には出ないが、まだ倒しているものがある (スロットルが端に届いていると、スロットルのスティックを倒しても
    // 変わらない。cyberStickFromPad() の busy)
    InputSink::AnalogStick update(bool menuOpen, const InputSink::AnalogStick& st, int throttleBase = 0x80, bool busy = false) {
        if (menuOpen) held_ = true;
        else if (held_ && !busy && neutral(st, throttleBase)) held_ = false;
        if (!held_) return st;
        InputSink::AnalogStick rest;
        rest.ch[2] = (uint8_t)throttleBase;
        return rest;
    }
    void reset() { held_ = false; }
    void hold() { held_ = true; } // 次に離したところを見るまで渡さない
    bool held() const { return held_; }
    // 離したとみる幅 (中央から)。スティックは、遊び (cyberAxis()) の中なら $80 ちょうどになるので、中央を覚えていない軸の
    // ずれを許す分だけ取る。広く取ると、まだ倒している / 握っている入力が、抑えを解いたときに X68000 に届く
    static constexpr int RELEASED = 0x10;
    // スロットルは広く取る: スロットルに使うスティックは中央を覚えないので (CyberCenter)、手を離したときの値がずれている
    // ゲームパッドでは、狭い幅だといつまでも離したことにならず、スティックもボタンも渡らないままになる
    static constexpr int RELEASED_THROTTLE = 0x33;
    static bool neutral(const InputSink::AnalogStick& st, int throttleBase = 0x80) {
        if (st.buttons) return false;
        for (int i = 0; i < 3; i++) {
            const int d = (int)st.ch[i] - (i == 2 ? throttleBase : 0x80);
            const int limit = i == 2 ? RELEASED_THROTTLE : RELEASED;
            if (d < -limit || d > limit) return false;
        }
        return true;
    }

private:
    bool held_ = false;
};

// Circle が配置を知らないゲームパッド (CUSBGamePadStandardDevice が HID のレポートのボタンを順に並べて渡す) のうち、
// VID:PID でボタンの並びが分かるもの。レポートの i 番目のボタンを、Circle が配置を知っているゲームパッドと同じ
// TGamePadButton のビット (map[i]) に並べ直し、known と同じに扱う (十字キーはハットのまま)
struct PadLayout {
    // 上と左のボタンの決まり、トリガ A / B の割り当てが違う (padTraits())。SONY は、軸も Circle が配置を知っている
    // ゲームパッドと同じ並び (左 X、左 Y、右 X、右 Y、L2、R2) で、サイバースティックに使える
    enum Style : uint8_t { NINTENDO, SONY };
    uint16_t vid, pid;
    const char* name;
    Style style;
    int count;            // map の数 (レポートのボタンの数)
    uint32_t map[16];     // 0 なら使わない
};

namespace pad_bit { // TGamePadButton (Circle の usbgamepad.h) のビット
static constexpr uint32_t HOME = 1u << 0, LT = 1u << 3, RT = 1u << 4, LB = 1u << 5, RB = 1u << 6, Y = 1u << 7,
                          B = 1u << 8, A = 1u << 9, X = 1u << 10, SELECT = 1u << 11, L3 = 1u << 12, R3 = 1u << 13,
                          START = 1u << 14, UP = 1u << 15, RIGHT = 1u << 16, DOWN = 1u << 17, LEFT = 1u << 18,
                          PLUS = 1u << 19, MINUS = 1u << 20, TOUCHPAD = 1u << 21;
} // namespace pad_bit

// Switch 互換の HID のゲームパッドに多い並び: Y、B、A、X、L、R、ZL、ZR、-、+、左スティック、右スティック、Home、Capture。
// Capture は Circle の Switch Pro コントローラと同じく Select のビットにする。
// USB の DualSense (#737) は □、×、○、△、L1、R1、L2、R2、CREATE、OPTIONS、L3、R3、PS、タッチパッド、ミュート。
// レポート記述子 (0x01 の、軸 6 本、1 バイト、ハット、ボタン 15 個) と、Bluetooth の 0x31 の本体 (bt_dualsense.h) が同じ
// 並びになる。ミュートは Bluetooth と同じく使わない。DualSense Edge (0df2) の記述子は手に入れていない。
// controllers.fandom.com の Sony_DualSense の構造体では、Edge の背面と Fn のボタンはミュートより後ろにあり、ほかは同じ
//
// iBuffalo の 2 軸 8 ボタンのゲームパッド (0583:2060、スーパーファミコン型。#820) は、ハットがなく、十字キーは最初の 2 本の軸
// (joystickBits() が見る)。Home もないので、設定メニューは Select + 上で開く。
//   実物で確かめた値: A = 0、B = 1、Select = 6、Start = 7、上 = x1-、下 = x1+、左 = x0-、右 = x0+
//   X = 2、Y = 3、L = 4、R = 5 (2027-01-02 に Pi 5 で確かめた)
inline const PadLayout* findPadLayout(uint16_t vid, uint16_t pid) {
    using namespace pad_bit;
    static const PadLayout kLayouts[] = {
        {0x0f0d, 0x00c1, "HORIPAD S", PadLayout::NINTENDO, 14,
         {Y, B, A, X, LB, RB, LT, RT, MINUS, PLUS, L3, R3, HOME, SELECT}},
        // HORI の PCエンジン用のパッド (PCEngine PAD) も同じ並びで、I が A (ビット 2)、II が B (ビット 1)、
        // SELECT が - (ビット 8)、RUN が + (ビット 9) (pad_log で確かめた)。ほかのビットは使わない
        {0x0f0d, 0x0138, "PCEngine PAD", PadLayout::NINTENDO, 10, {0, B, A, 0, 0, 0, 0, 0, MINUS, PLUS}},
        {0x0583, 0x2060, "iBuffalo SFC pad", PadLayout::NINTENDO, 8, {A, B, X, Y, LB, RB, SELECT, START}},
        {0x054c, 0x0ce6, "DualSense", PadLayout::SONY, 15,
         {X, A, B, Y, LB, RB, LT, RT, SELECT, START, L3, R3, HOME, TOUCHPAD, 0}},
        {0x054c, 0x0df2, "DualSense Edge", PadLayout::SONY, 15,
         {X, A, B, Y, LB, RB, LT, RT, SELECT, START, L3, R3, HOME, TOUCHPAD, 0}},
    };
    for (const PadLayout& l : kLayouts)
        if (l.vid == vid && l.pid == pid) return &l;
    return nullptr;
}

// レポートのボタンのビット (raw) を、layout で TGamePadButton のビットに並べ直す
inline unsigned remapPadButtons(const PadLayout& layout, unsigned raw) {
    unsigned v = 0;
    for (int i = 0; i < layout.count && i < 32; i++)
        if (raw & (1u << i)) v |= layout.map[i];
    return v;
}

// ハット (0 上、時計回りに 7 まで。ほかは離している) を、TGamePadButton の十字キーのビットにする
inline uint32_t padHatButtons(int hat) {
    using namespace pad_bit;
    static const uint32_t kHat[8] = {UP, UP | RIGHT, RIGHT, RIGHT | DOWN, DOWN, DOWN | LEFT, LEFT, LEFT | UP};
    return hat >= 0 && hat <= 7 ? kHat[hat] : 0;
}

// レポートのボタン (raw) を、layout (なければ nullptr) で TGamePadButton のビットにする。SONY は、Circle が配置を知っている
// ゲームパッドと同じく、ハット (padHatButtons() の値) も十字キーのビットにする (サイバースティックは十字キーをビットで見る)
inline unsigned standardPadButtons(const PadLayout* layout, unsigned raw, int hat) {
    if (layout == nullptr) return raw;
    return remapPadButtons(*layout, raw) | (layout->style == PadLayout::SONY ? padHatButtons(hat) : 0u);
}

// USB のゲームパッドの、配置による扱いの違い。circleKnows は Circle が配置を知っているか、layout は並べ直しに使う表
// (使わなければ nullptr。pads.txt の割り当てを使うときも nullptr)
struct PadTraits {
    bool sony = false;     // ○ が決定 (トリガ A)、× が戻る (トリガ B)
    bool nintendo = false; // 上が X、左が Y (padButtonsByPosition())
    bool sticks = false;   // 軸の並びが分かっていて、サイバースティックに使える
};
inline PadTraits padTraits(uint16_t vid, bool circleKnows, const PadLayout* layout) {
    PadTraits t;
    t.sony = (vid == 0x054c && circleKnows) || (layout != nullptr && layout->style == PadLayout::SONY);
    t.nintendo = (vid == 0x057e && circleKnows) || (layout != nullptr && layout->style == PadLayout::NINTENDO);
    t.sticks = circleKnows || (layout != nullptr && layout->style == PadLayout::SONY);
    return t;
}

// ゲームパッドの Start と Select を両方押したことを、押した順番で見分ける。ゲームパッドごとに 1 つ持つ。
//   Start だけを押してから、CLEAR_MS 以上あとに Select: リセット (RESET)
//   Select だけを押してから、CLEAR_MS 以上あとに Start: 選んでいるスロットにステートを保存 (SAVE。#788)
//   同じレポートか、CLEAR_MS より短い: 順番がはっきりしないので、どちらもしない (UNCLEAR。呼ぶ側が押し方の案内を出す)。
//     取り違えると、保存のつもりが進行を失うか、リセットのつもりがステートを上書きするため
// CLEAR_MS (30 ms) は、1 フレームごとにボタンを見るホスト版 (55.46Hz で 18 ms) で、同時に押したものが 1 フレームずれて見えても
// はっきりしたことにならず、順に押したつもりの間隔 (実機で試すと 150 ms より短いことがあった) は通る長さ。
// 時刻は、USB ではレポートの割り込みのとき、Bluetooth では主ループが読んだとき。主ループが詰まると、Bluetooth の間隔は、2 つとも
// 詰まりのあとに読めば縮み (UNCLEAR になる)、詰まりをまたげば伸びる (ほぼ同時でも、届いた順に SAVE か RESET になりうる)。順番は変わらない。
// 変わったときだけレポートを送るゲームパッドもあるので、レポートの数ではなく時刻で測る
// 見るのは Circle が配置を知っているゲームパッド (known) だけ。Start は TGamePadButton の Start (bit14) か Plus (bit19)、
// Select は Select (bit11) か Minus (bit20)。Switch Pro コントローラは +、- を Plus、Minus で返す
// (Circle は Switch Pro の Capture も Select と同じ bit11 で返すので、Capture も Select と同じに働く)。
// 配置が分からないゲームパッドでは何もしない (どのボタンが Start か分からないため)。
// 両方を押したときに 1 回だけ返し (UNCLEAR も)、そのあとは両方を離すまで次を受けない (押しっぱなしで繰り返さない)。
// 最初も、両方を離した状態を一度見るまでは受けない (両方を押したままつないだときに、最初のレポートでリセットしない)
class PadResetCombo {
public:
    enum Result { NONE, RESET, SAVE, UNCLEAR };
    static constexpr unsigned START_BITS = (1u << 14) | (1u << 19);
    static constexpr unsigned SELECT_BITS = (1u << 11) | (1u << 20);
    static constexpr uint64_t CLEAR_MS = 30;

    // ゲームパッドの状態を受け取る。両方を新しく押したら NONE 以外。nowMs は減らない時刻 (ミリ秒)
    Result update(bool known, unsigned buttons, uint64_t nowMs) {
        const bool start = known && (buttons & START_BITS) != 0;
        const bool select = known && (buttons & SELECT_BITS) != 0;
        held_ = start || select;
        if (!held_) armed_ = true;
        if (start && select) {
            const Only first = only_;
            only_ = NEITHER;
            if (!armed_) return NONE;
            armed_ = false;
            first_ = first;
            gapMs_ = first == NEITHER ? 0 : nowMs - since_;
            if (first == NEITHER || gapMs_ < CLEAR_MS) return UNCLEAR;
            return first == SELECT ? SAVE : RESET;
        }
        const Only only = start ? START : select ? SELECT : NEITHER;
        if (only != only_) since_ = nowMs;
        only_ = only;
        return NONE;
    }
    // つないだとき、外したときに呼ぶ (両方を離すまで受けない)
    void reset() {
        armed_ = held_ = false;
        only_ = NEITHER;
    }
    // 設定メニューやミキサーを閉じた: その中で押し始めたものは数えない。どちらかを押したままなら、両方を離すまで受けない
    void closed() {
        if (held_) armed_ = false;
        only_ = NEITHER;
    }
    // ログの文: 最後に両方を押したときの、先に押したほうと間隔。r はそのときの update() の値
    void describe(Result r, MenuText& t) const {
        if (first_ == NEITHER) t.add("Start and Select in the same report");
        else t.add(first_ == SELECT ? "Select first, Start " : "Start first, Select ").add((long)gapMs_).add(" ms later");
        t.add(r == SAVE ? ": save" : r == RESET ? ": reset" : ": order unclear, ignored");
    }

private:
    enum Only : uint8_t { NEITHER, START, SELECT };
    bool armed_ = false;    // 両方を離したあと、まだ何も返していない
    bool held_ = false;     // 前のレポートで、どちらかを押していた
    Only only_ = NEITHER;   // 前のレポートで、片方だけ押していたボタン
    Only first_ = NEITHER;  // 最後に両方を押したとき、先に押していたボタン (NEITHER なら同じレポート)
    uint64_t since_ = 0;    // only_ だけを押し始めた時刻
    uint64_t gapMs_ = 0;    // 最後に両方を押したときの間隔
};

// 順番がはっきりしなかったとき (UNCLEAR) に、画面の左上に出す案内 (osd_message.h。1 行 10 桁、4 行)
inline constexpr const char* kPadComboHint = "SEL->START\n= save\nSTART->SEL\n= reset";

// ゲームパッドのリセットを受けるか。running は X68000 を動かしているか、toMenu は入力をメニューなどに渡しているか、saving は
// ゲームパッドでのステートの保存を受け付けてから終わるまでか。もう 1 台のパッドの保存の間のリセットは捨てない
// (書き始める前なら保存をやめてリセットだけにし、書き始めていれば、保存し終えてからリセットする)
inline bool padResetAccepted(PadResetCombo::Result combo, bool running, bool toMenu, bool saving) {
    return combo == PadResetCombo::RESET && running && (!toMenu || saving);
}

// 主ループが、頼まれたリセット (requested) を取り出す。いまリセットするなら true。blocked はリセットを捨てる間 (メニューなど)。
// 保存を受け付けている間 (saving) は取り出さず、次の回の保存の処理に見せる (保存をやめて、リセットだけにする)。
// requested と saving は USB の割り込みが立てるので、割り込みを止めて呼ぶ (見てから取り出すまでの間に保存が入ると、リセットを
// 捨てて保存だけをしてしまう)
inline bool takePadReset(bool& requested, bool saving, bool blocked) {
    if (!requested || saving) return false;
    requested = false;
    return !blocked;
}

// joy_menu_ok=cross: ソニーのゲームパッドのメニューで、× を決定、○ を戻るにする (PS5 の本体と同じ)。key はパッドから作った
// メニューのキー、circle と cross はそのとき ○ と × を押しているか。ジョイスティックのビットは変えないので、ゲームのトリガは
// そのまま。△ (決定) と □ (戻る) で出たキーは、○ と × を押していないので変わらない
inline uint8_t padMenuKeyCrossOk(uint8_t key, bool circle, bool cross) {
    if (key == menu_key::ENTER && circle) return menu_key::ESC;
    if (key == menu_key::ESC && cross) return menu_key::ENTER;
    return key;
}

// ゲームパッドで設定メニューを開き、操作する。ゲームパッドごとに 1 つ持つ。
// 開く / 閉じる: Home (TGamePadButton の Home、bit0。PS ボタン、Xbox のガイドボタン、Switch Pro の Home) を押すか、
// Select (bit11 か Minus の bit20。Circle は Switch Pro の Capture も bit11 で返す) を押しながら上を押す (Home のないパッド向け)。
// どちらも Circle が配置を知っているゲームパッド (known) だけ。Start と Select はリセットと保存 (PadResetCombo) なので使わない。
// Start を押している間は Select + 上で開かない (上と Start を押したまま Select を足したときは、リセットだけにする)。
// Start を先に離しても、Select と上を離して押し直すまでは開かない
// メニューの中は、キーボードのメニューのキーに置き換える: 上下左右 (十字キー、ハット、アナログ軸。joystickBits() の方向) は
// ↑↓←→、トリガ A (A、上のボタン) は Enter、トリガ B (B、左のボタン) は Esc、L1 / R1 (known だけ) は PageUp / PageDown。閉じるのは Scroll Lock (isMenuKey()) として渡す。
// 配置の分からないゲームパッドでは開けないが、開いているメニューの中ではボタン 1 / 2 とハット、軸で操作できる。
// メニューを閉じたときに押していたボタンと方向は、一度離すまで X68000 に送らない (closed())
class PadMenuInput {
public:
    enum Result {
        PASS, // X68000 に送る (outBits)
        OPEN, // メニューを開く
        MENU, // メニューが開いている。events をメニューに渡す
    };
    static constexpr unsigned HOME_BITS = 1u << 0;
    static constexpr unsigned SELECT_BITS = (1u << 11) | (1u << 20);
    static constexpr unsigned PAGE_UP_BITS = 1u << 5, PAGE_DOWN_BITS = 1u << 6; // L1、R1
    static constexpr int MAX_EVENTS = 8;

    // ゲームパッドの状態 (known、buttons) と、そこから作ったジョイスティックのビット (joystickBits()) を受け取る。
    // menuOpen: いまメニューを開いているか (開くと決めて、まだ開いていないときも true)
    // six: 6 ボタンのコントローラーにしたポートなら sixButtonBits() の値。X68000 には outBits ではなく sixOut (メニューを閉じた
    // ときに押していたものを、離すまで除いたもの) を送る。ほかのポートなら nullptr。
    // 6 ボタンのポートでは Select がゲームのボタンでもあるので、Select + 上で開くのは、前のレポートで Select をもう押していたとき
    // だけ (上を押したままのジャンプの途中や、同じレポートで両方を押したときは開かない)
    Result update(bool known, unsigned buttons, uint8_t bits, bool menuOpen, uint8_t& outBits, uint8_t events[MAX_EVENTS],
                  int& nEvents, const uint16_t* six = nullptr, uint16_t* sixOut = nullptr) {
        typedef InputSink S;
        nEvents = 0;
        outBits = 0;
        if (sixOut) *sixOut = 0;
        const bool notSelectFirst = six && !menuOpen && !select_;
        select_ = known && (buttons & SELECT_BITS) != 0;
        const bool home = known && (buttons & HOME_BITS) != 0;
        const bool combo = known && (buttons & SELECT_BITS) != 0 && (bits & S::JOY_UP) != 0;
        const bool start = known && (buttons & PadResetCombo::START_BITS) != 0;
        const bool toggle = (home && !home_) || (combo && !combo_ && !start && !notSelectFirst);
        const uint8_t pressed = (uint8_t)(bits & ~bits_);
        const unsigned pages = known ? buttons & (PAGE_UP_BITS | PAGE_DOWN_BITS) : 0, pagePressed = pages & ~pages_;
        pages_ = pages;
        pagesHeld_ &= pages;
        home_ = home;
        combo_ = combo;
        bits_ = bits;
        mask_ &= bits;     // 離した方向とボタンは隠すのをやめる
        menuHeld_ &= bits; // 離した方向は繰り返さない
        six_ = six ? *six : 0;
        sixMask_ &= six_;
        if (!menuOpen) menuHeld_ = 0, pagesHeld_ = 0;
        if (menuOpen) {
            if (toggle) {
                events[nEvents++] = menu_key::SCROLL_LOCK;
                return MENU;
            }
            menuHeld_ |= pressed;
            pagesHeld_ |= pagePressed;
            if (pressed & S::JOY_UP) events[nEvents++] = menu_key::UP;
            if (pressed & S::JOY_DOWN) events[nEvents++] = menu_key::DOWN;
            if (pressed & S::JOY_LEFT) events[nEvents++] = menu_key::LEFT;
            if (pressed & S::JOY_RIGHT) events[nEvents++] = menu_key::RIGHT;
            if (pressed & S::JOY_A) events[nEvents++] = menu_key::ENTER;
            if (pressed & S::JOY_B) events[nEvents++] = menu_key::ESC;
            if (pagePressed & PAGE_UP_BITS) events[nEvents++] = menu_key::PAGE_UP;
            if (pagePressed & PAGE_DOWN_BITS) events[nEvents++] = menu_key::PAGE_DOWN;
            return MENU;
        }
        if (toggle) return OPEN;
        outBits = (uint8_t)(bits & ~mask_);
        if (sixOut) *sixOut = (uint16_t)(six_ & ~sixMask_);
        return PASS;
    }
    // Start と Select を両方押した (PadResetCombo が NONE 以外を返した)。update() の前に呼ぶ。リセット、保存、案内のための操作なので、
    // 6 ボタンのポートでも、それぞれ離すまで X68000 に送らない (ほぼ同時に押して案内を出したときに、ゲームが一時停止しないように)
    void comboPressed() { sixMask_ |= InputSink::JOY_START | InputSink::JOY_SELECT; }
    // メニューを閉じた。いま押している方向とボタンは、一度離すまで送らない (次の update() の outBits から除く)。
    // 押し続けの繰り返しもやめる (次のレポートが来る前にメニューを開き直したときに、前の押したままを繰り返さないように)
    void closed() {
        mask_ = bits_;
        sixMask_ = six_;
        menuHeld_ = 0;
        pagesHeld_ = 0;
    }
    // メニューの中で押した方向を忘れる (X68000 を動かす前。メニューを開いていることにして update() を呼ぶので)
    void forgetHeld() { menuHeld_ = 0, pagesHeld_ = 0; }
    // メニューのキー u に当たる方向を、メニューの中で押してから押し続けているか (↑↓←→ の繰り返し。MenuKeyRepeat)。
    // メニューを開く前から押していた方向 (もう 1 台のパッドで押したままの方向など) は数えない
    bool holds(uint8_t u) const {
        typedef InputSink S;
        switch (u) {
        case menu_key::UP: return (menuHeld_ & S::JOY_UP) != 0;
        case menu_key::DOWN: return (menuHeld_ & S::JOY_DOWN) != 0;
        case menu_key::LEFT: return (menuHeld_ & S::JOY_LEFT) != 0;
        case menu_key::RIGHT: return (menuHeld_ & S::JOY_RIGHT) != 0;
        case menu_key::PAGE_UP: return (pagesHeld_ & PAGE_UP_BITS) != 0;
        case menu_key::PAGE_DOWN: return (pagesHeld_ & PAGE_DOWN_BITS) != 0;
        default: return false;
        }
    }
    // つないだとき、外したときに呼ぶ。変わったときだけレポートを送るゲームパッドでは最初のレポートが押したときなので、
    // 最初のレポートで Home を押していれば開く (押したままつないだときも開くが、メニューが出るだけ)
    void reset() {
        home_ = combo_ = select_ = false;
        bits_ = mask_ = menuHeld_ = 0;
        six_ = sixMask_ = 0;
        pages_ = pagesHeld_ = 0;
    }

private:
    bool home_ = false, combo_ = false; // 前のレポートで Home、Select + 上を押していた
    bool select_ = false;               // 前のレポートで Select を押していた
    uint8_t bits_ = 0;                // 前のレポートのジョイスティックのビット
    uint8_t mask_ = 0;                // メニューを閉じたときに押していて、まだ離していないビット
    uint16_t six_ = 0, sixMask_ = 0;  // bits_ と mask_ の、6 ボタンのポートに送るビット (sixButtonBits()) の分
    uint8_t menuHeld_ = 0;            // メニューの中で新しく押して、まだ離していない方向とボタン
    unsigned pages_ = 0, pagesHeld_ = 0; // L1 / R1 の、前のレポートで押していたものと、メニューの中で押してまだ離していないもの
};

// ジョイスティックのスロットのゲームパッドが外れた。次のパッドのために、押していたものの記録を片付ける。
// samePad: 同じパッドの USB と Bluetooth が入れ替わるだけ (#736)。押したままかもしれないので、押していた記録と、離すまで
// X68000 に渡さない抑え (PadMenuInput::closed()、CyberStickHold) を残す。消すと、メニューを閉じてから押し続けているボタンが
// ゲームに届き、PS ボタンならメニューがまた開く。スロットルの位置と、覚えた中央も残す。
// メニューの押し続けの繰り返しだけはやめる (次のレポートが来るまで、離したことが分からないため)。
// 記録は割り当てたあとのボタンで持つので、USB と Bluetooth で割り当てが違うときは PadSwapFilter (pad_map.h) も使う
inline void changePad(bool samePad, PadMenuInput& menu, PadResetCombo& reset, CyberStickHold& hold, CyberCenter& center,
                      CyberTouchThrottle& touch, bool& click) {
    if (samePad) {
        menu.forgetHeld();
        touch.release();
        return;
    }
    menu.reset();
    reset.reset();
    hold.reset();
    center.forget();
    touch.reset();
    click = false;
}

// ステートを読んだあと: 保存したときのジョイスティックのボタンが X68000 に戻っているので、最後に送ったもの (sent。ポートごと) を
// 入れ直す。ふだんは変わったときしか送らないので、入れ直さないと、次に変わるまで保存したときのボタンが押されたままになる
inline void resendJoysticks(InputSink& sink, const uint16_t sent[2]) {
    for (int port = 0; port < 2; port++) sink.onJoystick(port, sent[port]);
}

// 6 ボタンのポートに送る six の Start と Select を、組み合わせの判定 (PadResetCombo。buttons の、いま押しているか) にそろえる (ホスト版)。
// six には、もう離した短い押下も入っている。判定では両方を押したことになっていないのに、ゲームにだけ両方が同時に届かないように、
// 両方が入っていて、いま両方は押していなければ、いま押しているものだけを残す
inline uint16_t sixStartSelect(uint16_t six, unsigned buttons) {
    constexpr uint16_t BOTH = InputSink::JOY_START | InputSink::JOY_SELECT;
    if ((six & BOTH) != BOTH) return six;
    if (!(buttons & PadResetCombo::START_BITS)) six &= (uint16_t)~InputSink::JOY_START;
    if (!(buttons & PadResetCombo::SELECT_BITS)) six &= (uint16_t)~InputSink::JOY_SELECT;
    return six;
}

// 2 台のゲームパッドの、1 回の入力の更新でのリセット (PadResetCombo) と設定メニュー (PadMenuInput) の判定 (ホスト版。
// SDL のイベントを受けるたびに、2 台の今の状態をまとめて渡す)。リセットするかは、更新を始めたときにメニューを開いていたか
// (menuOpen) で決める。同じ更新の中で 1 台目がメニューを閉じても、2 台目の Start + Select ではリセットしない。
// 同じ更新で重なれば、リセット、保存、開くの順に、先のものだけにする。メニューが閉じたら (キーボードで閉じたときも)、押していたボタンと
// 方向は一度離すまで送らない (PadMenuInput::closed())
class PadPairInput {
public:
    struct Pad {
        bool present = false; // つないでいる (配置は分かっているものとする)
        unsigned buttons = 0; // TGamePadButton のビット (Home、Select、Start、L1、R1 だけ見る)
        uint8_t bits = 0;     // ジョイスティックのビット
        bool sixPort = false; // 6 ボタンのコントローラーにしたポート (joySixButton())
        uint16_t six = 0;     // そのときに X68000 に送るビット (sixButtonBits() と同じ並び。短い押下も入れてよい。sixStartSelect())
        bool crossOk = false; // メニューの決定を × にする (joy_menu_ok=cross で、ソニーのゲームパッド)
        bool circle = false, cross = false; // ○ と × を押しているか (crossOk のときだけ見る)
    };
    struct Result {
        bool reset = false, save = false, open = false;
        bool unclear = false; // Start と Select の順番がはっきりしなかった (案内を出す)
        PadResetCombo::Result combo[2] = {PadResetCombo::NONE, PadResetCombo::NONE}; // パッドごとの判定 (ログ用。メニューを開いていても入る)
        uint16_t joy[2] = {0, 0}; // X68000 に送るジョイスティックのビット (6 ボタンのポートなら six のうち送るもの)
        uint8_t events[2 * PadMenuInput::MAX_EVENTS]; // メニューに渡すキー (1 台目、2 台目の順)
        int nEvents = 0;
        int from = 0; // メニューを開いたか、最後のキーを出したパッド (操作の案内を合わせる)
    };
    // nowMs は減らない時刻 (ミリ秒)
    Result update(const Pad pads[2], bool menuOpen, uint64_t nowMs) {
        Result r;
        if (menuWasOpen_ && !menuOpen)
            for (int i = 0; i < 2; i++) menu_[i].closed(), reset_[i].closed();
        menuWasOpen_ = menuOpen;
        for (int i = 0; i < 2; i++) {
            const PadResetCombo::Result combo = reset_[i].update(pads[i].present, pads[i].buttons, nowMs);
            r.combo[i] = combo;
            if (combo != PadResetCombo::NONE) menu_[i].comboPressed();
            if (combo == PadResetCombo::UNCLEAR && !menuOpen) r.unclear = true;
            if (combo == PadResetCombo::RESET && !menuOpen) r.reset = true;
            if (combo == PadResetCombo::SAVE && !menuOpen) r.save = true;
            uint8_t out = 0;
            const uint16_t sixIn = sixStartSelect(pads[i].six, pads[i].buttons);
            uint16_t six = 0;
            int n = 0;
            switch (menu_[i].update(pads[i].present, pads[i].buttons, pads[i].bits, menuOpen, out, r.events + r.nEvents, n,
                                    pads[i].sixPort ? &sixIn : nullptr, &six)) {
            case PadMenuInput::OPEN:
                r.open = true;
                r.from = i;
                break;
            case PadMenuInput::MENU:
                // 2 台が同じ更新で操作しても、入れ替えるのは crossOk のパッドのキーだけ
                for (int e = r.nEvents; pads[i].crossOk && e < r.nEvents + n; e++)
                    r.events[e] = padMenuKeyCrossOk(r.events[e], pads[i].circle, pads[i].cross);
                r.nEvents += n;
                if (n > 0) r.from = i;
                break;
            case PadMenuInput::PASS: r.joy[i] = pads[i].sixPort ? six : out; break;
            }
        }
        if (r.reset) r.save = false;
        if (r.reset || r.save) r.open = r.unclear = false;
        return r;
    }
    // ゲームパッド i をつないだ / 外した
    void reset(int i) {
        reset_[i].reset();
        menu_[i].reset();
    }
    void describe(int i, PadResetCombo::Result r, MenuText& t) const { reset_[i].describe(r, t); }
    bool holds(uint8_t u) const { return menu_[0].holds(u) || menu_[1].holds(u); }

private:
    PadResetCombo reset_[2];
    PadMenuInput menu_[2];
    bool menuWasOpen_ = false;
};

// キーボードの LED を送る。送れなかったら、間を空けて決まった回数だけ送り直す (LED を受け取らないキーボードに送り続けない)。
// 送り直しの決まりは pix68k の決めごと (#639): 間隔は失敗するたびに 2 倍 (retryTicks の 1 倍から 16 倍まで)、
// 送り直しは 6 回まで。値が変わったら、待たずに送って初めから数え直す。時刻の単位は呼ぶ側が決める
class LedSender {
public:
    static constexpr int MAX_TRIES = 7; // 1 つの値を送ろうとする回数 (はじめの 1 回と、送り直しの 6 回)

    explicit LedSender(uint64_t retryTicks) : retryTicks_(retryTicks) {}
    // 何も送っていない状態に戻す (キーボードをつないだとき)
    void reset() {
        haveSent_ = haveWant_ = false;
        tries_ = 0;
    }
    enum Result { IDLE, SENT, FAILED };
    // 今の値 want を、送る必要があれば send(want) で 1 回だけ送る (send は送れたら true)。now は減らない時刻
    template <typename Send>
    Result update(int want, uint64_t now, Send&& send) {
        if (!haveWant_ || want != want_) {
            haveWant_ = true;
            want_ = want;
            tries_ = 0;
        }
        if (haveSent_ && want == sent_) return IDLE;
        if (tries_ >= MAX_TRIES) return IDLE;
        if (tries_ > 0) {
            const int doubled = tries_ - 1 < MAX_DOUBLED ? tries_ - 1 : MAX_DOUBLED;
            if (now - failedAt_ < retryTicks_ << doubled) return IDLE;
        }
        if (!send(want)) {
            tries_++;
            failedAt_ = now;
            return FAILED;
        }
        haveSent_ = true;
        sent_ = want;
        tries_ = 0;
        return SENT;
    }
    // 今の値を続けて失敗した回数 (送れたら 0)
    int tries() const { return tries_; }

private:
    static constexpr int MAX_DOUBLED = 4; // 間隔を 2 倍にする回数の上限 (16 倍)
    uint64_t retryTicks_;
    uint64_t failedAt_ = 0; // 最後に失敗した update() の時刻
    int want_ = 0, sent_ = 0; // 今の値と、最後に送れた値
    bool haveWant_ = false, haveSent_ = false;
    int tries_ = 0;
};

} // namespace platform
