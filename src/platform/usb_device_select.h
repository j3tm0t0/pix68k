// USB の機器の選び方 (設定の midi_usb_device=、#649)。見つけた順の番号か、USB のベンダー ID とプロダクト ID (1a86:752d)。
// ミキサーなど、音と MIDI の両方を持つ USB の機器があると、番号はつなぎ方で変わるので、ID でも選べるようにする
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace platform {

struct UsbDeviceSelect {
    unsigned index = 0; // 見つけた順の番号 (0 から)。byId なら使わない
    bool byId = false;
    uint16_t vendor = 0, product = 0;
};

// "1"〜"8" か "vvvv:pppp" (16 進 4 桁ずつ)。空なら最初の機器。読めなければ false (out は変えない)
inline bool parseUsbDeviceSelect(const char* s, UsbDeviceSelect& out) {
    UsbDeviceSelect r;
    if (s[0] == 0) {
        out = r;
        return true;
    }
    if (s[1] == 0) {
        if (s[0] < '1' || s[0] > '8') return false;
        r.index = (unsigned)(s[0] - '1');
        out = r;
        return true;
    }
    uint16_t id[2] = {0, 0};
    for (int i = 0; i < 9; i++) {
        const char c = s[i];
        if (i == 4) {
            if (c != ':') return false;
            continue;
        }
        unsigned v;
        if (c >= '0' && c <= '9') v = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (unsigned)(c - 'A' + 10);
        else return false; // 途中で終わったとき (0) も
        id[i > 4] = (uint16_t)(id[i > 4] << 4 | v);
    }
    if (s[9] != 0) return false;
    r.byId = true;
    r.vendor = id[0];
    r.product = id[1];
    out = r;
    return true;
}

// 「1a86:752d」の形にする
inline void usbDeviceIdText(uint16_t vendor, uint16_t product, char (&out)[10]) {
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 4; i++) {
        out[i] = kHex[vendor >> (12 - 4 * i) & 15];
        out[5 + i] = kHex[product >> (12 - 4 * i) & 15];
    }
    out[4] = ':';
    out[9] = 0;
}

// 機器が返した製品名 (信用しない) を、画面とログに出せる形にして out に入れる。ASCII の見える字と空白だけを残し、続く空白は
// 1 つにし、前後の空白は除く。size に入らなければ、最後を「...」にして切る。見える字がないか、字が全部「_」(Circle が
// ASCII でない字をこれに替える) なら、名前がないものとして false (out は空)
inline bool usbProductName(const char* in, char* out, size_t size) {
    if (size == 0) return false;
    out[0] = 0;
    if (in == nullptr || size < 5) return false;
    size_t n = 0;
    bool space = false, word = false, cut = false;
    for (int i = 0; i < 255 && in[i] != 0; i++) { // USB の文字列は 126 字まで
        const char c = in[i];
        if (c == ' ') {
            space = n > 0;
            continue;
        }
        if (c < 0x21 || c > 0x7e) continue;
        if (n + (space ? 1 : 0) + 1 >= size) {
            cut = true;
            break;
        }
        if (space) out[n++] = ' ';
        space = false;
        out[n++] = c;
    }
    if (cut) {
        if (n > size - 4) n = size - 4;
        while (n > 0 && out[n - 1] == ' ') n--;
    }
    // 表示する部分に「_」しかなければ、名前がないとみなす
    for (size_t i = 0; i < n; i++) word = word || (out[i] != '_' && out[i] != ' ');
    if (!word) {
        out[0] = 0;
        return false;
    }
    if (cut) {
        for (int i = 0; i < 3; i++) out[n++] = '.';
    }
    out[n] = 0;
    return true;
}

// 2 つの書き方が同じ機器を選ぶか (空と 1、ID の大文字と小文字は同じ)
inline bool sameUsbDevice(const char* a, const char* b) {
    UsbDeviceSelect x, y;
    if (!parseUsbDeviceSelect(a, x) || !parseUsbDeviceSelect(b, y) || x.byId != y.byId) return false;
    return x.byId ? x.vendor == y.vendor && x.product == y.product : x.index == y.index;
}

} // namespace platform
