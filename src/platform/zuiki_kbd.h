// ZUIKI X68000 Z のキーボード (VID:PID 33DD:0011) の LED (#565)。
//
// キーは interface 0 (HID の boot keyboard、EP 0x81、8 バイト) で、標準の usage で届く。置き換え方は platform/key_remap.h の
// KeyLayout::ZUIKI。LED は標準の LED の出力レポート (interface 0 への SET_REPORT Output) ではなく、interface 1 への
// HID の SET_REPORT (Feature、report ID 10、65 バイト) で点ける:
//   bmRequestType 0x21、bRequest 0x09 (SET_REPORT)、wValue 0x030A (Feature の report ID 10)、wIndex 1、wLength 65
//   [0] = 0x0A (report ID)、[1] = 0xF8、[7] かな、[8] ローマ字、[9] コード入力、[10] CAPS、[11] INS、[12] 使わない、
//   [13] ひらがな、[14] 全角。ほかは 0
// LED のバイトは明るさ (0 は消灯、0xFF が最も明るい)。毎回 7 つすべてを送る。X68000 の明るさのコマンド ($54〜$57。
// x68k::Keyboard::ledBrightness()) は、$54 から順に 0xFF、0x80、0x40、0x20 にする (XEiJ と kani7/USBKBD2X68K と同じ値)。
// バイトの位置は kani7/USBKBD2X68K の set_Leds() と yunkya2/x68kzkbd-pico の led_report_set() で確かめた (どちらも公開のコード)。
// 標準の LED の出力レポートを送ると、そのあと Z の LED が点かなくなることがあるという報告がある (kani7 さん。再現性は不明) ので、
// このキーボードには送らない (Circle の接続時の SetLEDs() も tools/circle_kbd_patch.sh で止める)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

namespace platform {

static constexpr uint16_t ZUIKI_KEYBOARD_VID = 0x33dd;
static constexpr uint16_t ZUIKI_KEYBOARD_PID = 0x0011;

inline bool isZuikiKeyboard(uint16_t vid, uint16_t pid) {
    return vid == ZUIKI_KEYBOARD_VID && pid == ZUIKI_KEYBOARD_PID;
}

// LED の Feature report の要求
static constexpr uint8_t ZUIKI_LED_REQUEST_TYPE = 0x21; // ホストから、クラス、インタフェース宛て
static constexpr uint8_t ZUIKI_LED_REQUEST = 0x09;      // SET_REPORT
static constexpr uint16_t ZUIKI_LED_VALUE = 0x030a;     // Feature (3) の report ID 10
static constexpr uint16_t ZUIKI_LED_INTERFACE = 1;
static constexpr unsigned ZUIKI_LED_REPORT_SIZE = 65;

// X68000 の明るさ (0 が $54 で最も明るい、3 が $57 で最も暗い) の LED のバイト
inline uint8_t zuikiLedLevel(uint8_t brightness) {
    static constexpr uint8_t kLevel[4] = {0xff, 0x80, 0x40, 0x20};
    return kLevel[brightness & 3];
}

// x68kLeds は x68k::Keyboard::leds() の値 (bit0 かな、1 ローマ字、2 コード入力、3 CAPS、4 INS、5 ひらがな、6 全角。0 で点灯)。
// out に 65 バイトのレポートを作る
inline void zuikiLedReport(uint8_t x68kLeds, uint8_t brightness, uint8_t out[ZUIKI_LED_REPORT_SIZE]) {
    memset(out, 0, ZUIKI_LED_REPORT_SIZE);
    out[0] = 0x0a;
    out[1] = 0xf8;
    // X68000 の LED のビットの順 (かな、ローマ字、コード入力、CAPS、INS、ひらがな、全角) のレポートの位置
    static constexpr uint8_t kPos[7] = {7, 8, 9, 10, 11, 13, 14};
    const uint8_t level = zuikiLedLevel(brightness);
    for (int i = 0; i < 7; i++)
        if (!(x68kLeds & (1u << i))) out[kPos[i]] = level;
}

// LedSender (platform/input_map.h) に渡す値。明るさだけが変わっても送り直すよう、LED と明るさを 1 つにまとめる
inline int zuikiLedState(uint8_t x68kLeds, uint8_t brightness) {
    return (int)(x68kLeds & 0x7f) | (int)((brightness & 3u) << 8);
}

} // namespace platform
