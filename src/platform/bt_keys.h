// Bluetooth のゲームパッドの登録 (アドレスとリンクキー) を書いたファイルの 1 行 (#525)。
//
//   AA:BB:CC:DD:EE:FF 0123456789abcdef0123456789abcdef 4
//
// アドレス (上位のバイトから)、空白 1 つ、リンクキー (16 進 32 桁)、空白、鍵の種類 (10 進。HCI の Link Key Notification の値)。
// 形の合わない行は読み飛ばす。ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/bt_host.h"

namespace platform {

constexpr size_t BT_KEY_LINE_MAX = 17 + 1 + 32 + 1 + 3 + 1 + 1; // 改行と終端を含む

// 1 行を読む。形が合えば addr、key (16 バイト)、type に入れて true
inline bool btKeyParseLine(const char* line, BtAddr& addr, uint8_t* key, uint8_t& type) {
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) len--;
    if (len < 17 + 1 + 32 || line[17] != ' ') return false;
    char text[18];
    memcpy(text, line, 17);
    text[17] = '\0';
    BtAddr a;
    if (!BtAddr::parse(text, a)) return false;
    uint8_t k[16];
    for (int i = 0; i < 16; i++) {
        int v = 0;
        for (int n = 0; n < 2; n++) {
            const char c = line[18 + i * 2 + n];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v << 4 | d;
        }
        k[i] = (uint8_t)v;
    }
    // 鍵の種類は、無ければ 0。あるなら空白 1 つと 10 進の 0〜255
    unsigned t = 0;
    size_t at = 18 + 32;
    if (at < len) {
        if (line[at++] != ' ' || at == len) return false;
        for (; at < len; at++) {
            if (line[at] < '0' || line[at] > '9') return false;
            t = t * 10 + (unsigned)(line[at] - '0');
            if (t > 255) return false;
        }
    }
    addr = a;
    memcpy(key, k, 16);
    type = (uint8_t)t;
    return true;
}

// 1 行を作る (改行つき)。out は BT_KEY_LINE_MAX バイト以上。書いた長さ (終端を除く) を返す
inline size_t btKeyFormatLine(char* out, const BtAddr& addr, const uint8_t* key, uint8_t type) {
    static const char hex[] = "0123456789abcdef";
    addr.format(out);
    char* p = out + 17;
    *p++ = ' ';
    for (int i = 0; i < 16; i++) {
        *p++ = hex[key[i] >> 4];
        *p++ = hex[key[i] & 15];
    }
    *p++ = ' ';
    if (type >= 100) *p++ = (char)('0' + type / 100);
    if (type >= 10) *p++ = (char)('0' + type / 10 % 10);
    *p++ = (char)('0' + type % 10);
    *p++ = '\n';
    *p = '\0';
    return (size_t)(p - out);
}

// ログに出す名前: 印字できる ASCII のほかは '?' にする (近くの機器が付けた、どんなバイト列でも来る)
inline void btPrintableName(const char* name, char* out, size_t size) {
    size_t n = 0;
    for (; name != nullptr && name[n] != 0 && n + 1 < size; n++) out[n] = name[n] >= 0x20 && name[n] < 0x7F ? name[n] : '?';
    if (size) out[n] = '\0';
}

} // namespace platform
