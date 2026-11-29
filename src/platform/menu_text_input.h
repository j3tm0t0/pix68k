// 設定メニューで文字を打つ (#449。Wi-Fi の SSID とパスワード): USB キーボードのキー (HID の usage) と Shift から、
// 打った文字 (印字できる ASCII) を決める。キーボードの配列は US と JIS (日本語) の 2 つ。
// JIS は、X68000 の JIS 配列での打ち方 (x68k::Keyboard::fromAscii()) と USB のキーの対応 (x68k::Keyboard::fromHid())
// を逆にたどって決める (ネットワークの口の /type (platform/key_type.h) と同じ。/type で打った文字はそのまま入る)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "x68k/keyboard.h"

namespace platform {

// US 配列。打てないキーなら 0
inline char hidToCharUs(uint8_t u, bool shift) {
    if (u >= 0x04 && u <= 0x1d) return (char)((shift ? 'A' : 'a') + (u - 0x04));
    if (u >= 0x1e && u <= 0x27) {
        static const char kDigits[] = "1234567890";
        static const char kShifted[] = "!@#$%^&*()";
        return shift ? kShifted[u - 0x1e] : kDigits[u - 0x1e];
    }
    // テンキー (/ * - + 1-9 0 .)。Num Lock は見ない
    if (u >= 0x54 && u <= 0x63 && u != 0x58) {
        static const char kPad[] = "/*-+\0" "1234567890.";
        return kPad[u - 0x54];
    }
    switch (u) {
    case 0x2c: return ' ';
    case 0x2d: return shift ? '_' : '-';
    case 0x2e: return shift ? '+' : '=';
    case 0x2f: return shift ? '{' : '[';
    case 0x30: return shift ? '}' : ']';
    case 0x31: return shift ? '|' : '\\';
    case 0x32: return shift ? '~' : '#'; // US 以外の # (ISO の配列)
    case 0x33: return shift ? ':' : ';';
    case 0x34: return shift ? '"' : '\'';
    case 0x35: return shift ? '~' : '`';
    case 0x36: return shift ? '<' : ',';
    case 0x37: return shift ? '>' : '.';
    case 0x38: return shift ? '?' : '/';
    default: return 0;
    }
}

// JIS 配列 (X68000 と同じ打ち方)。打てないキーなら 0
inline char hidToCharJis(uint8_t u, bool shift) {
    if (u >= 0x54 && u <= 0x63) return hidToCharUs(u, shift); // テンキーは同じ
    const uint8_t code = x68k::Keyboard::fromHid(u);
    if (code == 0) return 0;
    for (int c = 0x20; c < 0x7f; c++) {
        bool sh = false;
        if (x68k::Keyboard::fromAscii((char)c, sh) == code && sh == shift) return (char)c;
    }
    return 0;
}

inline char hidToChar(uint8_t usage, bool shift, bool jis) { return jis ? hidToCharJis(usage, shift) : hidToCharUs(usage, shift); }

} // namespace platform
