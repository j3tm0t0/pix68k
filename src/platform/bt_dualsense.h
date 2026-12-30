// DualSense (PS5 のコントローラ) を Bluetooth でつないだときのレポート (#548)。
//
// ペアリングとつなぎ方は DualShock 4 と同じ (PIN でも通る)。つないだ直後の入力は、DualShock 4 と同じ形の短い 0x01
// (bt_ds4.h の ds4Parse() で読める)。フィーチャーレポートを 1 つ読むと (bt_pads は 0x05 の校正を読む)、全部入りの 0x31 に
// 切り替わる。
//
// 入力レポート 0x31 (先頭の 0xA1 を除いて 78 バイト): [0] 0x31、[1] 通し番号など、[2] から本体、末尾 4 バイトが CRC32
// (0xA1 とレポートの先頭 74 バイトで計算)。本体は
//   +0 左スティック X、+1 左 Y、+2 右 X、+3 右 Y、+4 L2 の押し込み、+5 R2 の押し込み、+6 通し番号
//   +27 センサーの時刻 (4 バイト、dualSenseSensorTime())
//   +7  下位 4 ビットが十字 (DualShock 4 と同じ)、0x10 □、0x20 ×、0x40 ○、0x80 △
//   +8  0x01 L1、0x02 R1、0x04 L2、0x08 R2、0x10 CREATE、0x20 OPTIONS、0x40 L3、0x80 R3
//   +9  0x01 PS、0x02 タッチパッドのクリック、0x04 マイクのミュート
//   +32 タッチパッドの指 1 本目 4 バイト、+36 2 本目 (形は DualShock 4 と同じ。X は 0-1919、Y は 0-1079)
// 出力レポート 0x31 (78 バイト): [0] 0x31、[1] 上位 4 ビットが通し番号、[2] 0x10、[3] から共通部 47 バイト、末尾 4 バイトが
// CRC32 (0xA2 とレポートの先頭 74 バイト)。共通部は
//   +1 有効にする項目 1 (0x04 ライトバーの色、0x10 プレイヤーの LED)、+38 有効にする項目 2 (0x02 ライトバーの点灯の設定)、
//   +41 ライトバーの点灯の設定 (0x02 で、つないだ直後の青い点滅を消す)、+43 プレイヤーの LED、+44 赤、+45 緑、+46 青
// 並びは Linux の drivers/hid/hid-playstation.c (GPL-2.0-or-later) の構造体で確かめ、Linux と実物のやりとり
// (raspi3 の btmon) とも照らした。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include "platform/bt_ds4.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

constexpr uint8_t DS5_REPORT_FULL = 0x31;
constexpr size_t DS5_REPORT_FULL_SIZE = 78;
constexpr int DS5_TOUCH_HEIGHT = 1080;

// プレイヤーの LED (5 つの並び)。1 台目は真ん中、2 台目はその両隣 (PS5 と Linux と同じ)
constexpr uint8_t DS5_PLAYER_LED_1 = 0x04, DS5_PLAYER_LED_2 = 0x0A;

// レポートの本体 (左スティック X から) を読む。USB の 0x01 と Bluetooth の 0x31 で同じ形
inline void dualSenseReadBody(const uint8_t* p, Ds4State& out) {
    Ds4State s;
    s.lx = p[0];
    s.ly = p[1];
    s.rx = p[2];
    s.ry = p[3];
    s.l2 = p[4];
    s.r2 = p[5];
    s.hat = (p[7] & 0x0F) > 8 ? 8 : (p[7] & 0x0F);
    s.buttons = (uint32_t)(p[7] >> 4) | (uint32_t)p[8] << 4 | (uint32_t)(p[9] & 0x03) << 12 | ((p[9] & 0x04) ? (uint32_t)DS4_MUTE : 0u);
    s.full = true;
    s.kind = BT_PAD_DUALSENSE;
    const uint8_t* t = p + 32;
    for (int i = 0; i < 2; i++, t += 4) {
        s.touch[i] = out.touch[i]; // 離したあとは、最後の位置を残す
        s.touch[i].down = !(t[0] & 0x80);
        if (!s.touch[i].down) continue;
        s.touch[i].id = t[0] & 0x7F;
        s.touch[i].x = (uint16_t)(t[1] | (t[2] & 0x0F) << 8);
        s.touch[i].y = (uint16_t)(t[2] >> 4 | t[3] << 4);
    }
    out = s;
}

// 入力レポート 0x31 (0xA1 を除いたもの) を読む。読めたら true。番号違い、長さ不足、CRC の合わないものは false (out は変えない)
inline bool dualSenseParse(const uint8_t* data, size_t size, Ds4State& out) {
    if (size < DS5_REPORT_FULL_SIZE || data[0] != DS5_REPORT_FULL) return false;
    const size_t n = DS5_REPORT_FULL_SIZE - 4;
    const uint32_t want = (uint32_t)data[n] | (uint32_t)data[n + 1] << 8 | (uint32_t)data[n + 2] << 16 | (uint32_t)data[n + 3] << 24;
    if (ds4Crc(0xA1, data, n) != want) return false;
    dualSenseReadBody(data + 2, out);
    return true;
}

// 入力レポート 0x31 の、センサーの時刻 (本体の +27、4 バイト。単位は約 0.33 マイクロ秒で、電源を入れてから数える)。
// つないだ直後は、DualSense がライトバーの点灯を自分で動かしていて、色の指示を捨てることがある。SDL は、この時刻が
// DS5_LED_READY_TIME (約 3.3 秒) を過ぎるまで、ライトバーの指示を送らない。0x31 でなければ 0
constexpr uint32_t DS5_LED_READY_TIME = 10000000;
inline uint32_t dualSenseSensorTime(const uint8_t* data, size_t size) {
    if (size < DS5_REPORT_FULL_SIZE || data[0] != DS5_REPORT_FULL) return 0;
    const uint8_t* t = data + 2 + 27;
    return (uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24;
}

// DualShock 4 と DualSense のどちらの入力レポートでも読む (0x01、0x11、0x31)
inline bool btPadParse(const uint8_t* data, size_t size, Ds4State& out) {
    if (size >= 1 && data[0] == DS5_REPORT_FULL) return dualSenseParse(data, size, out);
    return ds4Parse(data, size, out);
}

// 出力レポート 0x31 を out (78 バイト) に作る。seq は通し番号 (下位 4 ビットを使う。送るたびに 1 つ進める)。
// setupOff が true なら、つないだ直後の青い点滅を消す指示だけを送る (色と LED は変えない)。
// false なら、ライトバーの色とプレイヤーの LED を決める
inline size_t dualSenseBuildOutput(uint8_t* out, uint8_t seq, bool setupOff, uint8_t red = 0, uint8_t green = 0, uint8_t blue = 0,
                                   uint8_t playerLeds = 0) {
    memset(out, 0, DS5_REPORT_FULL_SIZE);
    out[0] = DS5_REPORT_FULL;
    out[1] = (uint8_t)(seq << 4);
    out[2] = 0x10;
    uint8_t* c = out + 3;
    if (setupOff) {
        c[38] = 0x02; // ライトバーの点灯の設定を使わせる
        c[41] = 0x02; // 消す
    } else {
        c[1] = 0x04 | 0x10; // ライトバーの色とプレイヤーの LED を使わせる
        c[43] = playerLeds;
        c[44] = red;
        c[45] = green;
        c[46] = blue;
    }
    const size_t n = DS5_REPORT_FULL_SIZE - 4;
    const uint32_t crc = ds4Crc(0xA2, out, n);
    out[n] = (uint8_t)crc;
    out[n + 1] = (uint8_t)(crc >> 8);
    out[n + 2] = (uint8_t)(crc >> 16);
    out[n + 3] = (uint8_t)(crc >> 24);
    return DS5_REPORT_FULL_SIZE;
}

} // namespace platform
