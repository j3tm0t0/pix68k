// キーボードの音量のホットキーを押したときに、画面の左下に 2 秒出す音量の棒 (#805)。右下の使用率のバー (platform/osd_bars.h) と
// 同じ調子 (不透明の黒の背景、1 倍の文字、縦の棒、下の端は画面の下から OSD_PAD_Y 画素) にする。
//   棒     出力先の音量 (platform/output_volume.h)。1 dB が 2 画素。いちばん上が 0 dB。いちばん下は -52 dB で、-50 dB (OUTPUT_MIN_DB)
//          でも 1 段分が残る。右下のバーより高い (104 画素。ホットキーの 1 段 2 dB が 4 画素動く)
//   目盛り 棒の右に 10 dB ごと。0 dB だけ白くして「0」を添える
//   文字   棒の下に「VOL」と「-6dB」。off (消音) は棒を空にし、棒の下地を暗い赤、2 行目を赤い「MUTE」にする
// 左下はミキサー (platform/mixer.h) と同じ場所なので、同時には出さない (呼ぶ側)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

#include "platform/menu.h"
#include "platform/osd_bars.h"
#include "platform/output_volume.h"

namespace platform {

static constexpr unsigned OSD_VOLUME_SEC = 2; // 出す秒数
static constexpr int OSD_VOLUME_COLS = 7;     // 幅の文字数 (左の余白 1 + 「-50dB」 + 右の余白 1)
static constexpr int OSD_VOLUME_W = OSD_VOLUME_COLS * 8;
static constexpr int OSD_VOLUME_BOTTOM_DB = OUTPUT_MIN_DB - OUTPUT_STEP_DB, OSD_VOLUME_DB_PIXELS = 2;
static constexpr int OSD_VOLUME_TOP = 8; // 棒の上端。0 dB の目盛りの横の「0」(高さ 16) の真ん中が来るので、8 より小さくしない
static constexpr int OSD_VOLUME_BOTTOM = OSD_VOLUME_TOP - OSD_VOLUME_BOTTOM_DB * OSD_VOLUME_DB_PIXELS; // 下端の次
static constexpr int OSD_VOLUME_LABEL_Y = OSD_VOLUME_BOTTOM + 2;
static constexpr int OSD_VOLUME_H = OSD_VOLUME_LABEL_Y + 2 * 16;
static constexpr int OSD_VOLUME_PIXELS = OSD_VOLUME_W * OSD_VOLUME_H;
static constexpr int OSD_VOLUME_X0 = 8, OSD_VOLUME_X1 = 32; // 棒の左端と、右端の次 (「VOL」の真上)
static constexpr uint32_t OSD_VOLUME_MUTE_TRACK = 0xff481818u;
static constexpr uint32_t OSD_VOLUME_TICK = 0xff808080u;

// 音量 v (dB か Settings::VOLUME_OFF) の上端 (off なら OSD_VOLUME_BOTTOM で、塗らない)
inline int osdVolumeY(int v) {
    if (v == Settings::VOLUME_OFF) return OSD_VOLUME_BOTTOM;
    if (v < OUTPUT_MIN_DB) v = OUTPUT_MIN_DB;
    if (v > 0) v = 0;
    return OSD_VOLUME_TOP - v * OSD_VOLUME_DB_PIXELS;
}

// コア 0 から写す役のコアへ、64 ビット 1 つで渡す (版の番号が要らない)。下位 8 ビットが音量、残りが消す時刻 (until。呼ぶ側の
// 時計の値。0 にしない)。0 なら、まだ 1 度も出していない
inline uint64_t packOsdVolume(int v, uint64_t until) { return until << 8 | (uint8_t)(int8_t)v; }
inline int osdVolumeOf(uint64_t packed) { return (int8_t)(uint8_t)packed; }
inline bool osdVolumeVisible(uint64_t packed, uint64_t now) { return now < packed >> 8; }
// OsdState で比べる値 (音量だけ。同じ音量で時刻だけ延びたときは描き直さない)
inline OsdValue osdVolumeValue(uint64_t packed) {
    OsdValue v;
    v.a = 1ull << 63 | (uint8_t)packed;
    return v;
}

// 画面の左下に置く。画面に入らないか、avoid (n 個。右上の数字、右下のバー。w が 0 なら出していない) に重なるなら w = 0 (出さない)。
// 左上のメッセージに重なるときは、棒を出している間、メッセージのほうを出さない (呼ぶ側)。X68000 の画面に重なれば overlay
inline OsdRect placeOsdVolume(int fbW, int fbH, int picX, int picY, int picW, int picH, const OsdRect* avoid = nullptr, int n = 0) {
    OsdRect r;
    r.w = OSD_VOLUME_W;
    r.h = OSD_VOLUME_H;
    r.x = OSD_PAD_X; // 4 画素にそろっている
    r.y = fbH - OSD_PAD_Y - r.h;
    if (r.x + r.w > fbW || r.y < 0) return OsdRect();
    const auto hits = [&r](int x, int y, int w, int h) {
        return w > 0 && h > 0 && x < r.x + r.w && r.x < x + w && y < r.y + r.h && r.y < y + h;
    };
    for (int i = 0; i < n; i++)
        if (hits(avoid[i].x, avoid[i].y, avoid[i].w, avoid[i].h)) return OsdRect();
    r.overlay = hits(picX, picY, picW, picH);
    return r;
}

// 音量 v を r (placeOsdVolume() の場所) の絵にする。image は OSD_VOLUME_PIXELS 画素 (1 行 r.w 画素、ふつうのメモリ)
inline void renderOsdVolume(uint32_t* image, const OsdRect& r, int v) {
    if (r.w != OSD_VOLUME_W || r.h != OSD_VOLUME_H) return;
    const bool off = v == Settings::VOLUME_OFF;
    for (int i = 0; i < OSD_VOLUME_PIXELS; i++) image[i] = OSD_BG;
    // 「0」は 0 dB の目盛りの横 (字の高さの真ん中が目盛りに来る)
    static_assert(OSD_VOLUME_TOP >= 8, "image");
    for (int y = 0; y < 16; y++) renderOsdRow(image + (size_t)(osdVolumeY(0) - 8 + y) * r.w + OSD_VOLUME_X1 + 8, "0", y, 1, 1);
    for (int dB = OUTPUT_MIN_DB; dB <= 0; dB += 10) {
        uint32_t* px = image + (size_t)osdVolumeY(dB) * r.w;
        for (int x = OSD_VOLUME_X1 + 2; x < OSD_VOLUME_X1 + 5; x++) px[x] = dB == 0 ? OSD_FG : OSD_VOLUME_TICK;
    }
    drawOsdBar(image, r.w, OSD_VOLUME_X0, OSD_VOLUME_X1, OSD_VOLUME_TOP, OSD_VOLUME_BOTTOM, osdVolumeY(v), OSD_BAR_GREEN,
               off ? OSD_VOLUME_MUTE_TRACK : OSD_BAR_TRACK);
    char text[16];
    MenuText t(text, sizeof text);
    if (off) {
        t.add(" MUTE");
    } else {
        t.add(" ");
        t.add((long)v);
        t.add("dB");
    }
    while (strlen(text) < (size_t)OSD_VOLUME_COLS) t.add(" ");
    for (int y = 0; y < 16; y++) {
        renderOsdRow(image + (size_t)(OSD_VOLUME_LABEL_Y + y) * r.w, " VOL   ", y, 1, OSD_VOLUME_COLS);
        uint32_t* const line = image + (size_t)(OSD_VOLUME_LABEL_Y + 16 + y) * r.w;
        renderOsdRow(line, text, y, 1, OSD_VOLUME_COLS);
        for (int x = 0; off && x < r.w; x++)
            if (line[x] == OSD_FG) line[x] = OSD_BAR_RED;
    }
}

} // namespace platform
