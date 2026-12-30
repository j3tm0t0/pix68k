// ソニーのゲームパッド (DualShock 4、DualSense) の、USB と Bluetooth で共通の部分 (#736、#737)。
//
// ボタン: Bluetooth で読んだ状態 (Ds4State) を、Circle の TGamePadButton のビット (input_map.h の pad_bit) に直す。
// USB の DualSense は、findPadLayout() の表で同じビットに直す。
//
// タッチパッド: USB の入力レポート 0x01 (64 バイト) をそのまま読む (sonyUsbParse())。Circle の TGamePadState には、触れた位置が
// 入らないため。番号のあとの本体は、DualSense では Bluetooth の 0x31 の本体と同じ形、DualShock 4 では 0x11 の本体と同じ形
// (タッチパッドの記録の数だけ違い、3 つまで)。根拠は下のページの USBGetStateData と BTGetStateData
//
// アドレス: 同じパッドが USB と Bluetooth の両方でつながったことを見分けるため、USB のフィーチャーレポートで、パッドの
// Bluetooth のアドレスを読む。レポートの番号と長さは、USB のレポート記述子にある:
//   DualSense    0x09 (19 バイト)
//   DualShock 4  0x12 (15 バイト)
// 中身はどちらも、番号のあとの 6 バイトがパッドのアドレス (下位のバイトから)、3 バイトおいて相手のアドレス
// (controllers.fandom.com の Sony_DualSense と Sony_DualShock_4 の、記述子と ReportFeatureInMacAll)。
// 並びが違っていても、Bluetooth のアドレスと一致しないだけで、別のパッドを取り違えることはない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/bt_ds4.h"
#include "platform/bt_dualsense.h"
#include "platform/bt_host.h"
#include "platform/input_map.h"
#include "platform/pad_map.h"
#include "platform/touch_mouse.h"

namespace platform {

// Ds4State の十字とボタンを、TGamePadButton のビットにする。マイクのミュートは使わない
inline uint32_t ds4PadButtons(const Ds4State& s) {
    using namespace pad_bit;
    static const struct {
        uint32_t from, to;
    } kButtons[] = {
        {DS4_SQUARE, X},     {DS4_CROSS, A},       {DS4_CIRCLE, B}, {DS4_TRIANGLE, Y}, {DS4_L1, LB},
        {DS4_R1, RB},        {DS4_L2, LT},         {DS4_R2, RT},    {DS4_SHARE, SELECT}, {DS4_OPTIONS, START},
        {DS4_L3, L3},        {DS4_R3, R3},         {DS4_PS, HOME},  {DS4_TOUCHPAD, TOUCHPAD},
    };
    uint32_t v = padHatButtons(s.hat);
    for (const auto& b : kButtons)
        if (s.buttons & b.from) v |= b.to;
    return v;
}

// USB でつないだパッドの種類。タッチパッドを読めない機種は BT_PAD_UNKNOWN
inline BtPadKind sonyUsbKind(uint16_t vid, uint16_t pid) {
    if (vid != 0x054c) return BT_PAD_UNKNOWN;
    switch (pid) {
    case 0x05c4: case 0x09cc: return BT_PAD_DS4;
    case 0x0ce6: case 0x0df2: return BT_PAD_DUALSENSE; // Edge は実物で確かめていない
    default: return BT_PAD_UNKNOWN;
    }
}

// USB の入力レポート 0x01 (64 バイト) を読む。Bluetooth の短い 0x01 (10 バイト) とは、番号が同じでも形が違う。
// 読めなければ false (out は変えない)
inline bool sonyUsbParse(BtPadKind kind, const uint8_t* data, size_t size, Ds4State& out) {
    if (data == nullptr || size != 64 || data[0] != 0x01) return false;
    if (kind == BT_PAD_DS4) ds4ReadBody(data + 1, 3, out);
    else if (kind == BT_PAD_DUALSENSE) dualSenseReadBody(data + 1, out);
    else return false;
    return true;
}

// Bluetooth のリンク 1 つの、最後に受け取った状態
class BtPadState {
public:
    // つながった
    void reset() { *this = BtPadState(); }
    const Ds4State& last() const { return state_; }
    // レポートが届いた。使う (渡す) なら true。前と同じなら false
    bool update(const Ds4State& s) {
        if (valid_ && !waiting_ && s == state_) return false;
        state_ = s;
        valid_ = true;
        waiting_ = false;
        return true;
    }
    // レポートを渡したことがある (切れたら、外れたことを知らせる)
    bool valid() const { return valid_; }
    void drop() { valid_ = false; }
    // 同じパッドを USB でも使っていて、USB が外れた (#736)。残っている状態は、USB で使う前の古いものかもしれない (USB の間、
    // パッドが Bluetooth でレポートを送るとは限らない)。次のレポートが届くまで使わず、届いたら前と同じ中身でも渡す
    void waitForReport() {
        waiting_ = true;
        state_.touch[0].down = state_.touch[1].down = false;
    }
    // もう一度渡してよい状態があるか
    bool current() const { return valid_ && !waiting_; }

private:
    Ds4State state_;
    bool valid_ = false, waiting_ = false;
};

// タッチパッドのスロットル (#526): 1 本目の指を前後に動かした分だけ動かす。値が入るのは全部入りのレポートのときだけ。
// blocked (設定メニューやミキサーを開いている間、入力を捨てている間) は動かさない (触れていても、離したものとして扱う)
inline void sonyTouchThrottle(CyberTouchThrottle& throttle, const Ds4State& s, bool blocked) {
    if (!s.full) return;
    if (s.touch[0].down && !blocked) throttle.touch(s.touch[0].y, s.touchHeight());
    else throttle.release();
}

// タッチパッドのマウス (#757)。全部入りでないレポートには触れた位置がないので、何も触れていないものとして扱う
inline TouchMouse::Move sonyTouchMouse(TouchMouse& mouse, const Ds4State& s, bool click, bool blocked) {
    TouchMouse::Finger f[2];
    if (s.full)
        for (int i = 0; i < 2; i++) f[i] = {s.touch[i].down, s.touch[i].id, s.touch[i].x, s.touch[i].y};
    return mouse.update(f, s.full && click, blocked);
}

// タッチパッドの押し込みを、pads.txt でほかのボタンに割り当てているか (そのときはマウスのボタンにしない)。
// 番号は USB の raw.buttons のビット: DualSense はレポートの順、DualShock 4 は Circle の並び
inline bool padMapUsesTouchClick(const PadMap& m, BtPadKind kind) {
    const PadSource click = {PadSource::BUTTON, (uint8_t)(kind == BT_PAD_DUALSENSE ? 13 : 21)};
    for (const PadSource& s : m.src)
        if (s == click) return true;
    return false;
}

// USB でつないだとき、パッドの Bluetooth のアドレスを読むフィーチャーレポートの番号。Bluetooth でつなげない機種は 0
inline uint8_t sonyPadAddressReport(uint16_t vid, uint16_t pid) {
    if (vid != 0x054c) return 0;
    switch (pid) {
    case 0x05c4: case 0x09cc: return 0x12; // DualShock 4
    case 0x0ce6: case 0x0df2: return 0x09; // DualSense、DualSense Edge (Edge は実物で確かめていない)
    default: return 0;
    }
}

// レポート記述子にある、番号 id のフィーチャーレポートの長さ (先頭の番号の 1 バイトを含む)。なければ 0。
// 項目の形は HID 1.11 の 6.2.2.2、Report ID / Size / Count は 6.2.2.7、Feature は 6.2.2.5。
// Push / Pop と長い項目がある記述子は読まない (決めごと。ソニーのパッドの記述子にはない)
inline unsigned hidFeatureReportSize(const uint8_t* desc, unsigned len, uint8_t id) {
    uint32_t reportId = 0, size = 0, count = 0, bits = 0;
    for (unsigned at = 0; at < len;) {
        const unsigned prefix = desc[at++];
        const unsigned n = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (prefix == 0xfe || n > len - at) return 0;
        uint32_t u = 0;
        for (unsigned i = 0; i < n; i++) u |= (uint32_t)desc[at + i] << (8 * i);
        at += n;
        switch (prefix & 0xfc) {
        case 0x84: reportId = u; break;
        case 0x74: size = u; break;
        case 0x94: count = u; break;
        case 0xa4: case 0xb4: return 0;
        case 0xb0:
            if (reportId != id) break;
            if (size > 32 || count > 4096) return 0;
            bits += size * count;
            break;
        default: break;
        }
    }
    return bits ? (bits + 7) / 8 + 1 : 0;
}

// 読んだフィーチャーレポート (先頭は番号 id) から、パッドのアドレスを取り出す。短いもの、番号の違うもの、
// アドレスがすべて 0 かすべて FF のもの (互換品など) は false (out は変えない)
inline bool sonyPadAddress(const uint8_t* report, unsigned size, uint8_t id, BtAddr& out) {
    if (id == 0 || size < 7 || report[0] != id) return false;
    BtAddr a;
    bool zero = true, ones = true;
    for (int i = 0; i < 6; i++) {
        a.b[i] = report[1 + i];
        zero = zero && a.b[i] == 0;
        ones = ones && a.b[i] == 0xff;
    }
    if (zero || ones) return false;
    out = a;
    return true;
}

} // namespace platform
