// USB の CYBER STICK (マイコンソフトの XE1AJ-USB。VID:PID 17a7:0005) を、ジョイスティックのポートにつなぐ
// サイバースティック (アナログモード) と、ふつうのジョイスティックとして見せる (#591)。
//
// HID のレポート (7 バイト。レポート ID なし) は、レポート記述子のとおり
//   ボタン 13 個 (1 ビットずつ) + 埋め 3 ビット、ハット 4 ビット (0〜7、離すと 8) + 埋め 4 ビット、
//   軸 4 本 (X、Y、Z、Rz。8 ビット、0〜255)
// Circle (CUSBGamePadStandardDevice) と SDL の SDL_Joystick は、この順にボタン、ハット、軸を並べて渡す。
// 割り当てはメーカーの製品ページ (PC で使う場合) のとおりで、Raspberry Pi 3 の Linux につないだ実物の値でも確かめた:
//   X 軸 = スティックの左右、Y 軸 = スティックの前後、Z 回転 (Rz) = スロットル。Z 軸は使わない (いつも $80)
//   ボタン 1〜8 (ビット 0〜7) = A、B、C、D、E1、E2、SELECT、START。A' / B' (台座の A / B) のボタンはない
#pragma once

#include <stdint.h>

#include "platform/input_map.h"
#include "platform/platform.h"

namespace platform {

inline bool isCyberUsb(uint16_t vid, uint16_t pid) { return vid == 0x17a7 && pid == 0x0005; }

// レポートから読んだ値。axis は 0〜255 (Circle の値そのまま。SDL の -32768〜32767 は cyberUsbAxis8() で直す)
struct CyberUsbReport {
    unsigned buttons = 0; // ボタン i がビット i (押すと 1)
    int hat = 8;          // 0 上 ... 7 左上 (時計回り)、8 は離している
    int naxes = 0;
    uint8_t axis[4] = {0x80, 0x80, 0x80, 0x80}; // X、Y、Z、Rz
};

namespace cyber_usb {
static constexpr unsigned A = 1u << 0, B = 1u << 1, C = 1u << 2, D = 1u << 3, E1 = 1u << 4, E2 = 1u << 5,
                          SELECT = 1u << 6, START = 1u << 7;
static constexpr int AXIS_X = 0, AXIS_Y = 1, AXIS_THROTTLE = 3;
} // namespace cyber_usb

// 使ってよいレポートか。実物は、まれに中身の違うレポートを 1 回だけ送る (Raspberry Pi 3 の Linux で 150 秒に 1 回。c0 46 0b 17 80 ff ff:
// ハットが 11、使っていないボタン 10 / 11 と SELECT、START が立つ)。そのまま渡すと START + SELECT (リセット) になるので捨てる。
// 製品ページにないボタン 9〜13 (ビット 8〜12) が立っているか、ハットが 0〜8 の外なら捨てる。rawHat は分からなければ 8
inline bool cyberUsbReportValid(unsigned buttons, int rawHat = 8) {
    return (buttons & 0x1f00u) == 0 && rawHat >= 0 && rawHat <= 8;
}

// SDL の軸の値 (-32768〜32767) を 0〜255 に戻す
inline uint8_t cyberUsbAxis8(int sdl) {
    const int v = (sdl + 32768) >> 8;
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

// SDL のゲームコントローラの割り当て (GUID と、続く ",名前," のあと)。ホスト版で GUID を前に付けて
// SDL_GameControllerAddMapping() に渡す。設定メニュー、リセット (START + SELECT)、ふつうのジョイスティック (digital) の
// ポートで使う: A → a (トリガ A。メニューの決定)、B → b (トリガ B)、C → x、D → y、SELECT → back、START → start、
// E1 / E2 → 左右のショルダー、ハット → 十字キー、スティック → 左スティック、スロットル → 右スティックの上下。
// ホスト版は、ジョイスティックのビットとメニューのボタンを cyberUsbPadInput() で作り直すので (C / D は連射にしない)、
// この割り当ては、押したり動かしたりしたときに SDL がイベントを出すためのもの
inline constexpr const char* kCyberUsbSdlMapping =
    ",CYBER STICK,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,dpup:h0.1,dpright:h0.2,"
    "dpdown:h0.4,dpleft:h0.8,leftx:a0,lefty:a1,righty:a3,";

// スティックの軸の遊び (cyber_usb_deadzone=)。中央 ($80) から振れ幅の percent % までは $80 にし、その外は、端 ($00 / $FF) が
// 端のままになるように伸ばす (遊びの境目で値が跳ばない: 境目の 1 つ外は $80 の隣になる)。
// 実物は手を離しても値が数段ずつ揺れ、そのままではゲームの機体が震える。既定は 12 (振れ幅の
// 12% までを遊びにする)
inline uint8_t cyberUsbDeadzoneAxis(uint8_t v, int percent) {
    if (percent <= 0) return v;
    if (percent > 50) percent = 50;
    const int d = (int)v - 0x80;          // -128 〜 127
    const int dz = percent * 128 / 100;   // 12% なら 15
    if (d >= -dz && d <= dz) return 0x80;
    // 境目の 1 つ外を $81 / $7F にし、残りを端まで等分に伸ばす
    if (d > 0) return (uint8_t)(0x81 + (d - dz - 1) * 0x7e / (0x7e - dz));
    return (uint8_t)(0x7f - (-d - dz - 1) * 0x7f / (0x7f - dz));
}

// サイバースティック (アナログモード) にしたポートに渡す値。
// ch[0] スティックの上下 (奥が $00)、ch[1] 左右 (左が $00)、ch[2] スロットル (奥が $FF。値が大きいほうが速い)、
// ch[3] オプション ($80)。向きは、実物を奥、手前、左、右に倒し、スロットルを奥、手前に動かした記録で確かめた
// (Y は奥で 0、X は左で 0、Rz は奥で 255)
// deadzone はスティック (上下、左右) の遊び (cyberUsbDeadzoneAxis())。スロットルはレバーで、止めた位置を使うので遊びを入れない
inline InputSink::AnalogStick cyberUsbAnalog(const CyberUsbReport& r, int deadzone = 0) {
    using namespace cyber_usb;
    typedef InputSink S;
    S::AnalogStick st;
    if (r.naxes > AXIS_X) st.ch[1] = cyberUsbDeadzoneAxis(r.axis[AXIS_X], deadzone);
    if (r.naxes > AXIS_Y) st.ch[0] = cyberUsbDeadzoneAxis(r.axis[AXIS_Y], deadzone);
    if (r.naxes > AXIS_THROTTLE) st.ch[2] = r.axis[AXIS_THROTTLE];
    static const struct {
        unsigned usb;
        uint16_t stick;
    } kMap[] = {
        {A, S::ANALOG_A},   {B, S::ANALOG_B},   {C, S::ANALOG_C},           {D, S::ANALOG_D},
        {E1, S::ANALOG_E1}, {E2, S::ANALOG_E2}, {SELECT, S::ANALOG_SELECT}, {START, S::ANALOG_START},
    };
    for (const auto& m : kMap)
        if (r.buttons & m.usb) st.buttons |= m.stick;
    return st;
}

// ふつうのジョイスティックのポートと、設定メニューの操作に使う値。ボタンを Circle が配置を知っている
// ゲームパッドと同じ TGamePadButton のビットに並べる (known)。A → A (トリガ A)、B → B (トリガ B)、
// SELECT → Select、START → Start、E1 / E2 → LB / RB。C / D は並べない (X / Y にすると連射のボタンになる)。
// スティックは、軸の 1/4 より奥 (左) か 3/4 より手前 (右) で倒したことにする (ゲームパッドの遊びより広い。
// 試した実物は、手を離しても前後の値が中央から大きくずれていた。0 付近までずれると上になる)。ハットはそのまま
inline GamePadInput cyberUsbPadInput(const CyberUsbReport& r) {
    using namespace cyber_usb;
    GamePadInput in;
    in.known = true;
    static const struct {
        unsigned usb, pad;
    } kMap[] = {
        {A, 1u << 9}, {B, 1u << 8}, {E1, 1u << 5}, {E2, 1u << 6}, {SELECT, 1u << 11}, {START, 1u << 14},
    };
    for (const auto& m : kMap)
        if (r.buttons & m.usb) in.buttons |= m.pad;
    in.nhats = 1;
    in.hat = r.hat;
    if (r.naxes > AXIS_X && r.axis[AXIS_X] < 0x40) in.buttons |= 1u << 18; // 左
    if (r.naxes > AXIS_X && r.axis[AXIS_X] >= 0xc0) in.buttons |= 1u << 16; // 右
    if (r.naxes > AXIS_Y && r.axis[AXIS_Y] < 0x40) in.buttons |= 1u << 15; // 上 (奥)
    if (r.naxes > AXIS_Y && r.axis[AXIS_Y] >= 0xc0) in.buttons |= 1u << 17; // 下 (手前)
    return in;
}

// 設定メニューやミキサーを閉じたあと、離すまで渡さない (CyberStickHold) の判定。ボタンだけを見る:
// 実物は手を離してもスティックが中央 ($80) から大きくずれていることがあり (前後が 0〜107)、ゲームパッドと同じく
// 中央から $10 以内を待つと、いつまでも渡らない。スロットルはレバーなので、いまの位置をそのまま渡す
inline InputSink::AnalogStick cyberUsbHold(CyberStickHold& hold, bool menuOpen, const InputSink::AnalogStick& st) {
    InputSink::AnalogStick probe = st;
    probe.ch[0] = probe.ch[1] = 0x80;
    const InputSink::AnalogStick rest = hold.update(menuOpen, probe, st.ch[2]);
    return hold.held() ? rest : st;
}

} // namespace platform
