// DualShock 4 を Bluetooth でつないだときのレポート (#525)。
//
// HID の割り込みチャネルで来る入力レポート (先頭の 0xA1 を除いたもの) は 2 種類ある。
//   0x01 (10 バイト): つないだ直後の短い形。スティック、十字、ボタン、L2 / R2 の押し込みだけ
//   0x11 (78 バイト): 全部入りの形。先頭に 2 バイト足されたあと 0x01 と同じ並びが続き、末尾 4 バイトが CRC32。
//                     CRC32 は、0xA1 とレポートの先頭 74 バイトを続けて計算したもの
// 並びは Linux の drivers/hid/hid-playstation.c (GPL-2.0-or-later) の構造体で確かめた。
//   +0 左スティック X、+1 左 Y、+2 右 X、+3 右 Y (0-255、真ん中 128、上と左が小さい)
//   +4 下位 4 ビットが十字 (0 上、時計回りに 7 まで、8 以上は離している)、0x10 □、0x20 ×、0x40 ○、0x80 △
//   +5 0x01 L1、0x02 R1、0x04 L2、0x08 R2、0x10 SHARE、0x20 OPTIONS、0x40 L3、0x80 R3
//   +6 0x01 PS、0x02 タッチパッドのクリック
//   +7 L2 の押し込み、+8 R2 の押し込み (0-255)
// 0x11 には、タッチパッドの記録も入っている (0x01 には無い)。レポートの 35 バイト目が記録の数 (0-4)、36 バイト目から
// 9 バイトずつ: 時刻 1、指 1 本目 4、指 2 本目 4。新しい記録が後ろ。指 1 本分は
//   +0 0x80 が立っていれば触れていない、下位 7 ビットは触れるたびに変わる番号
//   +1 X の下位 8 ビット、+2 の下位 4 ビットが X の上位、+2 の上位 4 ビットが Y の下位、+3 が Y の上位 8 ビット
// X は 0 (左) から 1919、Y は 0 (奥) から 941。
// 出力レポート 0x11 (78 バイト) は、ライトバーの色、振動、レポートを送る間隔を決める。割り込みチャネルに 0xA2 を
// 付けて送り、CRC32 は 0xA2 とレポートの先頭 74 バイトで計算する。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

constexpr uint8_t DS4_REPORT_SHORT = 0x01, DS4_REPORT_FULL = 0x11;
constexpr size_t DS4_REPORT_SHORT_SIZE = 10, DS4_REPORT_FULL_SIZE = 78;
// 全部入りの 0x11 に切り替えさせるために読むフィーチャーレポート (校正の値。Linux は Bluetooth でこれを読む)
constexpr uint8_t DS4_FEATURE_CALIBRATION_BT = 0x05;

enum Ds4Button : uint32_t {
    DS4_SQUARE = 1u << 0,
    DS4_CROSS = 1u << 1,
    DS4_CIRCLE = 1u << 2,
    DS4_TRIANGLE = 1u << 3,
    DS4_L1 = 1u << 4,
    DS4_R1 = 1u << 5,
    DS4_L2 = 1u << 6,
    DS4_R2 = 1u << 7,
    DS4_SHARE = 1u << 8,
    DS4_OPTIONS = 1u << 9,
    DS4_L3 = 1u << 10,
    DS4_R3 = 1u << 11,
    DS4_PS = 1u << 12,
    DS4_TOUCHPAD = 1u << 13,
    DS4_MUTE = 1u << 14, // DualSense のマイクのミュート (DualShock 4 には無い)
};

// パッドの種類。つないだ直後の短い 0x01 は DualShock 4 と DualSense で同じ形なので、全部入りのレポート
// (DualShock 4 は 0x11、DualSense は 0x31) が来るまで分からない
enum BtPadKind : uint8_t { BT_PAD_UNKNOWN, BT_PAD_DS4, BT_PAD_DUALSENSE };

constexpr int DS4_TOUCH_WIDTH = 1920, DS4_TOUCH_HEIGHT = 942;

struct Ds4Touch {
    bool down = false;    // 触れている
    uint16_t x = 0, y = 0; // 触れているときの位置 (離したあとは、最後の位置のまま)
    uint8_t id = 0;       // 指の番号 (7 ビット。触れるたびに変わる)
};

struct Ds4State {
    uint8_t lx = 128, ly = 128, rx = 128, ry = 128; // スティック
    uint8_t l2 = 0, r2 = 0;                         // 押し込み
    uint8_t hat = 8;                                // 十字: 0 上、2 右、4 下、6 左、8 離している
    uint32_t buttons = 0;                           // Ds4Button の組み合わせ
    bool full = false;                              // 全部入りのレポート (0x11 か 0x31) から読んだ
    BtPadKind kind = BT_PAD_UNKNOWN;                // 全部入りのレポートの番号で決まる。短いレポートでは前のまま
    Ds4Touch touch[2];                              // タッチパッドの指 1 本目と 2 本目 (0x11 だけ)

    bool operator==(const Ds4State& o) const {
        for (int i = 0; i < 2; i++)
            if (touch[i].down != o.touch[i].down || (touch[i].down && (touch[i].x != o.touch[i].x || touch[i].y != o.touch[i].y || touch[i].id != o.touch[i].id)))
                return false;
        return lx == o.lx && ly == o.ly && rx == o.rx && ry == o.ry && l2 == o.l2 && r2 == o.r2 && hat == o.hat && buttons == o.buttons &&
               full == o.full && kind == o.kind;
    }
    // タッチパッドの Y の幅 (DualShock 4 は 942、DualSense は 1080)
    int touchHeight() const { return kind == BT_PAD_DUALSENSE ? 1080 : DS4_TOUCH_HEIGHT; }
    bool operator!=(const Ds4State& o) const { return !(*this == o); }
};

// CRC-32 (IEEE 802.3。初期値と最後の反転あり)。crc は 0 から始め、続きを計算するときは前の戻り値を渡す
inline uint32_t btCrc32(uint32_t crc, const uint8_t* data, size_t size) {
    crc = ~crc;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

// 先頭に seed の 1 バイト (入力 0xA1、出力 0xA2) を付けて計算した CRC32
inline uint32_t ds4Crc(uint8_t seed, const uint8_t* report, size_t size) { return btCrc32(btCrc32(0, &seed, 1), report, size); }

// レポートの本体 (左スティック X から) を読む。records はタッチパッドの記録がいくつ入る形か (USB は 3、Bluetooth の 0x11 は 4)。
// 0 なら短い 0x01 で、記録は無い
inline void ds4ReadBody(const uint8_t* p, unsigned records, Ds4State& out) {
    Ds4State s;
    s.lx = p[0];
    s.ly = p[1];
    s.rx = p[2];
    s.ry = p[3];
    s.hat = (p[4] & 0x0F) > 8 ? 8 : (p[4] & 0x0F);
    s.buttons = (uint32_t)(p[4] >> 4) | (uint32_t)p[5] << 4 | (uint32_t)(p[6] & 0x03) << 12;
    s.l2 = p[7];
    s.r2 = p[8];
    s.full = records != 0;
    s.kind = s.full ? BT_PAD_DS4 : out.kind;
    s.touch[0] = out.touch[0]; // 記録が無いレポートでは、前の位置を残す
    s.touch[1] = out.touch[1];
    if (s.full) {
        const unsigned count = p[32] > records ? records : p[32];
        if (count) {
            const uint8_t* t = p + 33 + (count - 1) * 9 + 1; // いちばん新しい記録
            for (int i = 0; i < 2; i++, t += 4) {
                s.touch[i].down = !(t[0] & 0x80);
                if (!s.touch[i].down) continue;
                s.touch[i].id = t[0] & 0x7F;
                s.touch[i].x = (uint16_t)(t[1] | (t[2] & 0x0F) << 8);
                s.touch[i].y = (uint16_t)(t[2] >> 4 | t[3] << 4);
            }
        }
    } else {
        s.touch[0].down = s.touch[1].down = false;
    }
    out = s;
}

// 入力レポート (0xA1 を除いたもの。data[0] がレポートの番号) を読む。読めたら true。
// 知らない番号、長さの足りないもの、CRC の合わない 0x11 は false (out は変えない)
inline bool ds4Parse(const uint8_t* data, size_t size, Ds4State& out) {
    if (size >= DS4_REPORT_FULL_SIZE && data[0] == DS4_REPORT_FULL) {
        const size_t n = DS4_REPORT_FULL_SIZE - 4;
        const uint32_t want = (uint32_t)data[n] | (uint32_t)data[n + 1] << 8 | (uint32_t)data[n + 2] << 16 | (uint32_t)data[n + 3] << 24;
        if (ds4Crc(0xA1, data, n) != want) return false;
        ds4ReadBody(data + 3, 4, out);
        return true;
    }
    if (size >= DS4_REPORT_SHORT_SIZE && data[0] == DS4_REPORT_SHORT) {
        ds4ReadBody(data + 1, 0, out);
        return true;
    }
    return false;
}

// 出力レポート 0x11 を out (78 バイト) に作る。ライトバーの色、振動 (0 で止める)、レポートを送る間隔 (ミリ秒、1-62)
inline size_t ds4BuildOutput(uint8_t* out, uint8_t red, uint8_t green, uint8_t blue, uint8_t motorRight = 0, uint8_t motorLeft = 0,
                             uint8_t pollMs = 4) {
    memset(out, 0, DS4_REPORT_FULL_SIZE);
    out[0] = DS4_REPORT_FULL;
    out[1] = (uint8_t)(0xC0 | (pollMs > 62 ? 62 : pollMs < 1 ? 1 : pollMs)); // 0x80 HID、0x40 CRC32 つき、下位 6 ビットが間隔
    out[3] = 0x03;                                          // 振動とライトバーの値を使わせる
    out[6] = motorRight;
    out[7] = motorLeft;
    out[8] = red;
    out[9] = green;
    out[10] = blue;
    const size_t n = DS4_REPORT_FULL_SIZE - 4;
    const uint32_t crc = ds4Crc(0xA2, out, n);
    out[n] = (uint8_t)crc;
    out[n + 1] = (uint8_t)(crc >> 8);
    out[n + 2] = (uint8_t)(crc >> 16);
    out[n + 3] = (uint8_t)(crc >> 24);
    return DS4_REPORT_FULL_SIZE;
}

} // namespace platform
