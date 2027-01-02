// 画面の左下の音量の棒 (platform/osd_volume.h。#805) の試験
#include "platform/osd_volume.h"

#include <cstdio>
#include <vector>

#include "test_check.h"

using namespace platform;

namespace {

#define CHECK(c) CHECK_EQ((bool)(c), true)

const int OFF = Settings::VOLUME_OFF;

void testValue() {
    printf("value\n");
    for (const int v : {OFF, -50, -49, -1, 0}) {
        const uint64_t p = packOsdVolume(v, 0x123456789aull);
        CHECK_EQ(osdVolumeOf(p), v);
        CHECK(osdVolumeVisible(p, 0x1234567899ull));
        CHECK(!osdVolumeVisible(p, 0x123456789aull));
        CHECK(osdVolumeValue(p).valid());
        CHECK(osdVolumeValue(p) == osdVolumeValue(packOsdVolume(v, 5))); // 時刻だけでは描き直さない
        CHECK(osdVolumeValue(p) != osdVolumeValue(packOsdVolume(v == 0 ? 2 : 0, 5)));
    }
    CHECK(!osdVolumeVisible(0, 0));
    CHECK_EQ(osdVolumeY(0), OSD_VOLUME_TOP);
    CHECK_EQ(osdVolumeY(-50), OSD_VOLUME_BOTTOM - 4); // 下げきっても 1 段分は残る
    CHECK_EQ(osdVolumeY(OFF), OSD_VOLUME_BOTTOM);
    for (int v = -50; v < 0; v += 2) CHECK_EQ(osdVolumeY(v) - osdVolumeY(v + 2), 4);
}

// 右上の数字、右下のバーと一緒に置いて、重ならず、はみ出さない
void testPlace() {
    printf("place\n");
    auto apart = [](const OsdRect& a, const OsdRect& b) {
        return a.w <= 0 || b.w <= 0 || a.x >= b.x + b.w || b.x >= a.x + a.w || a.y >= b.y + b.h || b.y >= a.y + a.h;
    };
    // half は stereo=sbs の片目の幅 (0 なら左右に分けない)
    const struct { int w, h, half; } screens[] = {{1920, 1200, 0},  {1920, 1080, 0},  {1280, 1024, 0}, {1280, 720, 0},   {1024, 768, 0},
                                                  {960, 540, 0},    {800, 600, 0},    {720, 480, 0},   {640, 480, 0},    {1920, 1200, 960},
                                                  {1920, 1080, 960}, {1280, 720, 640}, {1024, 768, 512}};
    for (const auto& s : screens) {
        const int w = s.half ? s.half : s.w;
        for (const int picW : {w, w * 3 / 4, w / 2}) {
            const int picX = (w - picW) / 2;
            const OsdRect osd = chooseOsd(OSD_MODE_ON, w, s.h, picX, 0, picW, s.h);
            const OsdRect bars = placeOsdBars(OSD_MODE_ON, w, s.h, picX, 0, picW, s.h, osd);
            const OsdRect avoid[] = {osd, bars};
            const OsdRect r = osdMirror(placeOsdVolume(w, s.h, picX, 0, picW, s.h, avoid, 2), s.half);
            CHECK_EQ(r.w, OSD_VOLUME_W);
            CHECK_EQ(r.x % 4, 0);
            CHECK(r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= s.h);
            CHECK_EQ(r.mirror, s.half);
            CHECK(r.x + r.w + r.mirror <= s.w);
            CHECK(apart(r, osd) && apart(r, bars)); // 左上のメッセージとは重なってよい (呼ぶ側がメッセージを隠す)
            if (bars.w > 0) CHECK_EQ(r.y + r.h, bars.y + bars.h); // 下の端は右下のバーとそろう
            CHECK_EQ(r.overlay, s.half != 0 || picX < r.x + r.w);
        }
    }
    // ぶつかるか、入らなければ出さない
    OsdRect a;
    a.x = 50, a.y = 0, a.w = 10, a.h = 480;
    CHECK_EQ(placeOsdVolume(640, 480, 0, 0, 640, 480, &a, 1).w, 0);
    CHECK_EQ(placeOsdVolume(640, 480, 0, 0, 640, 480, &a, 0).w, OSD_VOLUME_W);
    CHECK_EQ(placeOsdVolume(50, 480, 0, 0, 50, 480).w, 0);
    CHECK_EQ(placeOsdVolume(640, 120, 0, 0, 640, 120).w, 0);
}

void testRender() {
    printf("render\n");
    const OsdRect r = placeOsdVolume(640, 480, 0, 0, 640, 480);
    // 前と後ろに 1 行より長い番兵を置く
    const int GUARD = 4 * OSD_VOLUME_W;
    const uint32_t MARK = 0x12345678u;
    std::vector<uint32_t> mem(OSD_VOLUME_PIXELS + 2 * GUARD, MARK);
    uint32_t* const img = mem.data() + GUARD;
    auto guarded = [&] {
        int n = 0;
        for (int i = 0; i < GUARD; i++) n += (mem[i] != MARK) + (img[OSD_VOLUME_PIXELS + i] != MARK);
        return n == 0;
    };
    auto count = [&](uint32_t c, int y0, int y1) {
        int n = 0;
        for (int y = y0; y < y1; y++)
            for (int x = 0; x < r.w; x++) n += img[(size_t)y * r.w + x] == c;
        return n;
    };
    const int barW = OSD_VOLUME_X1 - OSD_VOLUME_X0, barH = OSD_VOLUME_BOTTOM - OSD_VOLUME_TOP;
    for (int v = OUTPUT_MIN_DB; v <= 0; v++) {
        renderOsdVolume(img, r, v);
        CHECK(guarded());
        const int fill = (v - OSD_VOLUME_BOTTOM_DB) * OSD_VOLUME_DB_PIXELS;
        CHECK_EQ(count(OSD_BAR_GREEN, 0, r.h), barW * fill);
        CHECK_EQ(count(OSD_BAR_TRACK, 0, r.h), barW * (barH - fill));
        CHECK_EQ(img[(size_t)(OSD_VOLUME_BOTTOM - 1) * r.w + OSD_VOLUME_X0], OSD_BAR_GREEN); // 下から塗る
        CHECK(count(OSD_FG, OSD_VOLUME_LABEL_Y + 16, r.h) > 0);
    }
    renderOsdVolume(img, r, OFF);
    CHECK(guarded());
    CHECK_EQ(count(MARK, 0, r.h), 0); // すべて塗る
    CHECK_EQ(count(OSD_VOLUME_MUTE_TRACK, 0, r.h), barW * barH);
    CHECK_EQ(count(OSD_BAR_TRACK, 0, r.h) + count(OSD_BAR_GREEN, 0, r.h), 0);
    CHECK_EQ(count(OSD_FG, OSD_VOLUME_LABEL_Y + 16, r.h), 0); // MUTE は赤
    CHECK(count(OSD_BAR_RED, OSD_VOLUME_LABEL_Y + 16, r.h) > 0);
}

} // namespace

int main() {
    testValue();
    testPlace();
    testRender();
    return finish();
}
