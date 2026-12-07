// src/platform/stereo_sbs.h のテスト (stereo=sbs、#541): 左右の目の絵の並べ方 (余白、表示の幅いっぱいに写せること、
// 入らないときに縮めること)、どちらの目の絵かの判定、並べるかどうかの決め方、並べた絵の画素
#include "platform/stereo_sbs.h"

#include <vector>

#include "platform/crt_effect.h"
#include "platform/crt_preset.h"
#include "platform/frame_scale.h"
#include "platform/mixer.h"
#include "platform/osd.h"
#include "test_check.h"

namespace {

uint32_t mem[2][64 * 8]; // 左目と右目の絵のメモリ (StereoSbs::init() に渡す)

using platform::StereoLayout;
using platform::StereoSbs;
using platform::stereoSbsLayout;

constexpr int kPitch = 2048;   // ベアメタル版のフレームの 1 行 (Emulator::STEREO_PITCH)
constexpr int kMaxLine = 4092; // CKernel::ScaleLinePixels - 4

void testLayout() {
    printf("layout\n");
    // 1920x1080、幅 320 の画面: 片目の半分 960x1080 の中で 720x1080 (4:3) になる余白
    StereoLayout l = stereoSbsLayout(320, 224, 1920, 1080, false, kPitch, 1080);
    CHECK_EQ(l.ok(), true);
    CHECK_EQ(l.div, 1);
    CHECK_EQ(l.eyeW, 320);
    CHECK_EQ(l.slotW, 427);
    CHECK_EQ(l.margin, 53);
    CHECK_EQ(l.width(), 854);
    CHECK_EQ(l.height, 224);
    CHECK_EQ(l.eyeH, 224);
    CHECK_EQ(l.top, 0);
    // video_scale=full: 余白なし
    l = stereoSbsLayout(320, 224, 1920, 1080, true, kPitch, 1080);
    CHECK_EQ(l.slotW, 320);
    CHECK_EQ(l.margin, 0);
    CHECK_EQ(l.width(), 640);
    // 768 ドットの画面は、余白を入れると 2048。バッファにちょうど入るが、表示の幅 (1920) を超えるので横を半分にする
    l = stereoSbsLayout(768, 512, 1920, 1080, false, 1920, 1080);
    CHECK_EQ(l.div, 2);
    CHECK_EQ(l.eyeW, 384);
    CHECK_EQ(l.slotW, 512);
    CHECK_EQ(l.width(), 1024);
    // 512 ドットはそのまま入る
    l = stereoSbsLayout(512, 512, 1920, 1080, false, 1920, 1080);
    CHECK_EQ(l.div, 1);
    CHECK_EQ(l.slotW, 683);
    // 4:3 より縦に長い表示では、横の余白の代わりに上下に余白を付ける (伸ばしたあとの絵の高さが 幅 * 3 / 4 になる)
    l = stereoSbsLayout(512, 512, 1280, 1024, false, kPitch, 1024);
    CHECK_EQ(l.slotW, 512);
    CHECK_EQ(l.eyeH, 512);
    CHECK_EQ(l.height, 546); // 512 * 1024 * 4 / (1280 * 3)
    CHECK_EQ(l.top, 17);
    // 600x600 のウィンドウ (ホスト版): 224 ラインの画面は 299 ラインの中に置く
    l = stereoSbsLayout(320, 224, 600, 600, false, kPitch, 1024);
    CHECK_EQ(l.slotW, 320);
    CHECK_EQ(l.height, 299);
    CHECK_EQ(l.top, 37);
    // 余白まで含めて高さの上限に入らなければ、縦を縮める (縦に伸ばさない)
    l = stereoSbsLayout(512, 512, 1280, 1024, false, kPitch, 520);
    CHECK_EQ(l.vdiv, 2);
    CHECK_EQ(l.eyeH, 256);
    CHECK_EQ(l.height, 273); // 256 * 1024 * 4 / (1280 * 3)
    CHECK_EQ(l.top, 8);
    // 1280x1024 に 1024 ラインの画面: 余白を付けると 1092 ラインで入らないので、1/2 にして 546 ライン
    l = stereoSbsLayout(512, 1024, 1280, 1024, false, kPitch, 1024);
    CHECK_EQ(l.vdiv, 2);
    CHECK_EQ(l.eyeH, 512);
    CHECK_EQ(l.height, 546);
    CHECK_EQ(l.top, 17);
    // 1/4 にしても余白まで入らなければ、目の絵が入るいちばん小さい縮め方にして、余白は入るだけ付ける
    l = stereoSbsLayout(512, 512, 1280, 4000, false, kPitch, 520);
    CHECK_EQ(l.vdiv, 1);
    CHECK_EQ(l.height, 520);
    CHECK_EQ(l.top, 4);
    // fill なら余白を付けない
    l = stereoSbsLayout(512, 512, 1280, 1024, true, kPitch, 1024);
    CHECK_EQ(l.height, 512);
    CHECK_EQ(l.top, 0);
    // 置ける高さより高い画面は、縦を 1/2 か 1/4 に縮める (720p に 1024 ラインの画面)。伸ばしたあとの縦横比は余白で
    // 決まるので、横の並べ方は縮めないときと同じ
    l = stereoSbsLayout(768, 1024, 1280, 720, false, 1280, 720);
    CHECK_EQ(l.ok(), true);
    CHECK_EQ(l.vdiv, 2);
    CHECK_EQ(l.eyeH, 512);
    CHECK_EQ(l.height, 512);
    CHECK_EQ(l.top, 0);
    CHECK_EQ(l.slotW, stereoSbsLayout(768, 512, 1280, 720, false, 1280, 720).slotW);
    CHECK_EQ(l.width() <= 1280, true);
    l = stereoSbsLayout(512, 1024, 1920, 1080, false, kPitch, 1080);
    CHECK_EQ(l.vdiv, 1);
    CHECK_EQ(l.eyeH, 1024);
    l = stereoSbsLayout(512, 1024, 640, 300, true, kPitch, 300);
    CHECK_EQ(l.vdiv, 4);
    CHECK_EQ(l.eyeH, 256);
    // 1/4 にしても入らない高さは並べない
    CHECK_EQ(stereoSbsLayout(512, 1024, 640, 200, true, kPitch, 200).ok(), false);
    // 1/4 にしても入らない幅、大きさが 0
    CHECK_EQ(stereoSbsLayout(1024, 512, 1920, 1080, false, 300, 1080).ok(), false);
    CHECK_EQ(stereoSbsLayout(0, 512, 1920, 1080, false, kPitch, 1080).ok(), false);
    CHECK_EQ(stereoSbsLayout(512, 512, 0, 1080, false, kPitch, 1080).ok(), false);
}

// 並べた絵を、ベアメタル版の枠 (video_scale=full と同じ。CKernel::ShowFrame()) が表示の幅いっぱいに写すこと。
// 幅いっぱいでないと、HMD が左右の半分を伸ばしたときに左右の目の絵の位置がずれる
void testFullWidth() {
    printf("the combined picture fills the width of the display\n");
    const struct {
        int sw, sh, g;
        bool ok;
    } displays[] = {
        {1920, 1080, 1, true}, {1824, 984, 1, true}, {1280, 720, 1, true}, {960, 540, 2, true},
        {3840, 2160, 1, false}, // 枠の高さは 1200 ラインまでなので、幅いっぱいにならない
    };
    const int screens[][2] = {{256, 256}, {320, 224}, {512, 512}, {768, 512}, {512, 240}, {384, 256}, {768, 1024}, {512, 1024}};
    for (const auto& d : displays) {
        CHECK_EQ(platform::stereoSbsDisplayOk(d.sw, d.sh, kMaxLine, d.g, d.g, platform::kCrtFillMaxH), d.ok);
        for (const auto& s : screens) {
            for (int fill = 0; fill < 2; fill++) {
                const StereoLayout l =
                    stereoSbsLayout(s[0], s[1], d.sw, d.sh, fill != 0, kPitch < d.sw ? kPitch : d.sw, d.sh);
                CHECK_EQ(l.ok(), true);
                if (!l.ok()) continue;
                // 左右の半分は同じ幅で、目の絵は半分の中の同じ位置
                CHECK_EQ(l.width(), l.slotW * 2);
                CHECK_EQ(l.margin >= 0 && l.margin + l.eyeW <= l.slotW, true);
                const platform::FrameScale base =
                    platform::computeFrameScale(l.width(), l.height, d.sw, d.sh, true, kMaxLine, d.g, d.g);
                const platform::FrameScale t = platform::videoFrameScale(platform::VIDEO_SCALE_FULL, base, l.width(), l.height,
                                                                         d.sw, d.sh, kMaxLine, d.g, d.g);
                CHECK_EQ(l.height <= d.sh && l.top + l.eyeH <= l.height, true);
                CHECK_EQ(l.eyeH * l.vdiv, s[1]);
                const bool full = t.kx == 0 && t.dstX == 0 && t.dstW == d.sw && t.srcW == l.width();
                CHECK_EQ(full, d.ok);
                if (!d.ok || fill) continue;
                // 余白を付けたとき、伸ばしたあとの目の絵は 4:3 (表示の画素で、幅 = 高さ * 4 / 3。1% まで)
                const int64_t shown = (int64_t)l.eyeW * d.sw * d.g / l.slotW, want = (int64_t)d.sh * d.g * 4 / 3;
                CHECK_EQ(shown * 100 >= want * 99 && shown * 100 <= want * 101, true);
            }
        }
    }
    // GPU の倍率が縦と横で違う、表示の幅が 1 行のバッファを超える
    CHECK_EQ(platform::stereoSbsDisplayOk(960, 1080, kMaxLine, 2, 1, platform::kCrtFillMaxH), false);
    CHECK_EQ(platform::stereoSbsDisplayOk(5120, 1080, kMaxLine, 1, 1, platform::kCrtFillMaxH), false);
}

// w x h の絵を、1 行 pitch 画素で作る。画素は、絵を区別する値 (tag) と位置から決める
std::vector<uint32_t> picture(int w, int h, int pitch, uint32_t tag) {
    std::vector<uint32_t> p((size_t)pitch * h, 0xdeadbeef);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) p[(size_t)y * pitch + x] = 0xff000000u | tag << 16 | (uint32_t)(y & 0xff) << 8 | (uint32_t)(x & 0xff);
    return p;
}

void testEyes() {
    printf("which eye, and when to put the pictures side by side\n");
    // $E8E003 の bit1-0: 1 は左目、2 は右目 (Inside X68000 の PDF 360 ページの図)。0 と 3 はふつうの絵
    CHECK_EQ(StereoSbs::eyeOf(1), (int)StereoSbs::LEFT);
    CHECK_EQ(StereoSbs::eyeOf(2), (int)StereoSbs::RIGHT);
    CHECK_EQ(StereoSbs::eyeOf(0), -1);
    CHECK_EQ(StereoSbs::eyeOf(3), -1);
    CHECK_EQ(StereoSbs::eyeOf(0x09), (int)StereoSbs::LEFT); // 上のビットは見ない

    const int w = 16, h = 4, pitch = 32;
    const std::vector<uint32_t> a = picture(w, h, pitch, 1), b = picture(w, h, pitch, 2);
    StereoSbs s;
    // init() の前と、メモリがないときは並べない
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    CHECK_EQ(s.init(nullptr, mem[1], 64, 8), false);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    CHECK_EQ(s.init(mem[0], mem[1], 64, 8), true);
    // 片方の目だけでは並べない。両方そろったら並べる
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), true);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), true);
    // ふつうの絵が来たら、すぐやめる。そのあとは、また両方そろうまで並べない
    CHECK_EQ(s.update(0, a.data(), pitch, w, h), false);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), true);
    CHECK_EQ(s.update(3, a.data(), pitch, w, h), false);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), true);
    // 同じ目が続いても kHoldFrames 回までは並べる (止まったゲーム)。超えたら、もう片方の絵を捨てる
    for (int i = 1; i < StereoSbs::kHoldFrames; i++) CHECK_EQ(s.update(2, b.data(), pitch, w, h), true);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false);
    // 続いていた目の絵は古いので、反対の目が 1 回来ただけでは並べない (ビットを片方からもう片方に変えただけのとき)。
    // 交互に 2 フレーム来たら並べる
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    for (int i = 0; i < 20; i++) CHECK_EQ(s.update(1, a.data(), pitch, w, h), false);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), true);
    // reset() のあとは、また両方そろうまで並べない
    s.reset();
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false);
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), true);
    // reset(1) (ステートを読んだとき): 最初に終わるフレームは絵として使わない (読む前のラインが残っていることがある)
    s.reset(1);
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), false); // 使わない
    CHECK_EQ(s.update(1, a.data(), pitch, w, h), false); // 左目だけ
    CHECK_EQ(s.update(2, b.data(), pitch, w, h), true);
    // 画面の大きさが変わったら、前の大きさの絵は使わない
    const std::vector<uint32_t> c = picture(8, h, pitch, 3);
    CHECK_EQ(s.update(2, c.data(), pitch, 8, h), false);
    CHECK_EQ(s.update(1, c.data(), pitch, 8, h), true);
    CHECK_EQ(s.width(), 8);
    // 上限より大きい絵は並べない
    const std::vector<uint32_t> big = picture(65, h, 128, 4);
    CHECK_EQ(s.update(1, big.data(), 128, 65, h), false);
    CHECK_EQ(s.update(2, big.data(), 128, 65, h), false);
}

void testCompose() {
    printf("compose\n");
    const int w = 16, h = 4, pitch = 64;
    std::vector<uint32_t> left = picture(w, h, pitch, 1), right = picture(w, h, pitch, 2);
    for (int swap = 0; swap < 2; swap++) {
        StereoSbs s;
        s.setSwap(swap != 0);
        CHECK_EQ(s.init(mem[0], mem[1], 64, 8), true);
        CHECK_EQ(s.update(1, left.data(), pitch, w, h), false);
        // 右目の絵を描いたバッファに、そのまま並べた絵を書く (ベアメタル版。Emulator::publishFrame())
        std::vector<uint32_t> frame = right;
        CHECK_EQ(s.update(2, frame.data(), pitch, w, h), true);
        StereoLayout l;
        l.div = 1;
        l.eyeW = w;
        l.slotW = 21; // 余白は左 2、右 3
        l.margin = 2;
        l.eyeH = l.height = h;
        s.compose(frame.data(), pitch, l);
        const uint32_t tagL = swap ? 2 : 1, tagR = swap ? 1 : 2; // stereo_swap=on は左右を入れ替える
        int bad = 0;
        for (int y = 0; y < h; y++) {
            const uint32_t* row = frame.data() + (size_t)y * pitch;
            for (int x = 0; x < 42; x++) {
                const int in = x % 21 - 2;
                const uint32_t tag = x < 21 ? tagL : tagR;
                const uint32_t want = in < 0 || in >= w ? 0xff000000u : 0xff000000u | tag << 16 | (uint32_t)y << 8 | (uint32_t)in;
                if (row[x] != want) bad++;
            }
            if (row[42] != 0xdeadbeef) bad++; // 並べた幅の外には書かない
        }
        CHECK_EQ(bad, 0);
    }
    // 上下に余白のある並べ方: 余白は黒、目の絵は top 行目から
    {
        StereoSbs s;
        CHECK_EQ(s.init(mem[0], mem[1], 64, 8), true);
        s.update(1, left.data(), pitch, w, h);
        CHECK_EQ(s.update(2, right.data(), pitch, w, h), true);
        StereoLayout l;
        l.div = 1;
        l.eyeW = l.slotW = w;
        l.eyeH = h;
        l.top = 2;
        l.height = h + 5;
        std::vector<uint32_t> out((size_t)pitch * (h + 6), 0xdeadbeef);
        s.compose(out.data(), pitch, l);
        int bad = 0;
        for (int y = 0; y < h + 6; y++)
            for (int x = 0; x < 2 * w + 1; x++) {
                const int in = y - 2;
                uint32_t want = 0xff000000u;
                if (y >= h + 5 || x >= 2 * w) want = 0xdeadbeef; // 並べた絵の外には書かない
                else if (in >= 0 && in < h) want = 0xff000000u | (x < w ? 1u : 2u) << 16 | (uint32_t)in << 8 | (uint32_t)(x % w);
                if (out[(size_t)y * pitch + x] != want) bad++;
            }
        CHECK_EQ(bad, 0);
    }
    // 横を半分にするときは、隣の 2 画素を平均する
    {
        StereoSbs s;
        CHECK_EQ(s.init(mem[0], mem[1], 64, 8), true);
        std::vector<uint32_t> p(4), q(4), out(8, 0);
        p = {0x00102030, 0x00304050, 0x00ff00ff, 0x000100ff};
        q = {0, 0, 0x00020406, 0x00040608};
        s.update(1, p.data(), 4, 4, 1);
        CHECK_EQ(s.update(2, q.data(), 4, 4, 1), true);
        const StereoLayout l = stereoSbsLayout(4, 1, 400, 100, true, 4, 100);
        CHECK_EQ(l.div, 2);
        CHECK_EQ(l.width(), 4);
        s.compose(out.data(), 8, l);
        CHECK_EQ(out[0], 0xff203040);
        CHECK_EQ(out[1], 0xff8000ff);
        CHECK_EQ(out[2], 0xff000000);
        CHECK_EQ(out[3], 0xff030507);
        CHECK_EQ(out[4], 0);
        // 別の大きさで作った並べ方では書かない
        StereoLayout wrong = l;
        wrong.eyeH = wrong.height = 2;
        out.assign(8, 0);
        s.compose(out.data(), 8, wrong);
        CHECK_EQ(out[0], 0);
    }
    // 縦を半分にするときは、上下の 2 行 (横も半分なら 2x2 画素) を平均する
    {
        StereoSbs s;
        CHECK_EQ(s.init(mem[0], mem[1], 64, 8), true);
        // 2x4 の絵。左目は行ごとに 0x10、0x30、0x50、0x70 (青)、右目は 0x00ff00 と 0x000000 の交互 (緑)
        std::vector<uint32_t> p(8), q(8), out(16, 0);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 2; x++) {
                p[y * 2 + x] = (uint32_t)(0x10 + 0x20 * y) + (uint32_t)x * 0x020000;
                q[y * 2 + x] = y % 2 == 0 ? 0x0000ff00u : 0u;
            }
        s.update(1, p.data(), 2, 2, 4);
        CHECK_EQ(s.update(2, q.data(), 2, 2, 4), true);
        StereoLayout l = stereoSbsLayout(2, 4, 400, 100, true, 4, 2);
        CHECK_EQ(l.vdiv, 2);
        CHECK_EQ(l.div, 1);
        CHECK_EQ(l.eyeH, 2);
        CHECK_EQ(l.height, 2);
        s.compose(out.data(), 4, l);
        CHECK_EQ(out[0], 0xff000020u);
        CHECK_EQ(out[1], 0xff020020u);
        CHECK_EQ(out[2], 0xff007f00u);
        CHECK_EQ(out[3], 0xff007f00u);
        CHECK_EQ(out[4], 0xff000060u);
        CHECK_EQ(out[5], 0xff020060u);
        CHECK_EQ(out[8], 0u); // 並べた絵の高さの外には書かない
        // 横も半分 (2x2 画素の平均)
        l = stereoSbsLayout(2, 4, 400, 100, true, 2, 2);
        CHECK_EQ(l.div, 2);
        CHECK_EQ(l.vdiv, 2);
        out.assign(16, 0);
        s.compose(out.data(), 4, l);
        CHECK_EQ(out[0], 0xff010020u);
        CHECK_EQ(out[1], 0xff007f00u);
        CHECK_EQ(out[4], 0xff010060u);
        // vdiv の合わない並べ方では書かない
        StereoLayout wrong = l;
        wrong.vdiv = 1;
        out.assign(16, 0);
        s.compose(out.data(), 4, wrong);
        CHECK_EQ(out[0], 0u);
    }
}

// ホスト版の縦に長いウィンドウ: 並べた絵を写す高さと、--screenshot に書く絵 (画面に出ているとおり)
void testWindowPad() {
    printf("host window: height of the combined picture and the picture for --screenshot\n");
    CHECK_EQ(platform::stereoWindowHeight(600, 600, false), 450);
    CHECK_EQ(platform::stereoWindowHeight(600, 600, true), 600);
    CHECK_EQ(platform::stereoWindowHeight(1920, 1080, false), 1080);
    // 4x2 の並べた絵を 8x8 のウィンドウ (高さ 6 に写し、上下 1 行ずつ空ける) に書く
    const uint32_t src[2][4] = {{0xff000001u, 0xff000002u, 0xff000003u, 0xff000004u},
                                {0xff000011u, 0xff000012u, 0xff000013u, 0xff000014u}};
    std::vector<uint32_t> out(64, 0);
    platform::stereoToWindow(&src[0][0], 4, 4, 2, out.data(), 8, 8, false);
    int bad = 0;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            uint32_t want = 0xff000000u;
            if (y >= 1 && y < 7) want = src[(y - 1) * 2 / 6][x / 2];
            if (out[(size_t)y * 8 + x] != want) bad++;
        }
    CHECK_EQ(bad, 0);
    // fill なら余白なし。320x224 を並べた 640x224 の絵は、600x600 のウィンドウで 600x450 に出る (縦横比はウィンドウと同じ)
    std::vector<uint32_t> big((size_t)640 * 224, 0xff123456u), shot((size_t)600 * 600, 0);
    platform::stereoToWindow(big.data(), 640, 640, 224, shot.data(), 600, 600, false);
    CHECK_EQ(shot[0], 0xff000000u);
    CHECK_EQ(shot[(size_t)75 * 600], 0xff123456u);
    CHECK_EQ(shot[(size_t)524 * 600 + 599], 0xff123456u);
    CHECK_EQ(shot[(size_t)525 * 600], 0xff000000u);
    platform::stereoToWindow(big.data(), 640, 640, 224, shot.data(), 600, 600, true);
    CHECK_EQ(shot[0], 0xff123456u);
    // ホスト版の並べ方は、並べた絵に上下の余白を入れない (ウィンドウの置き方で空けるので、二重にしない)。
    // 768x512 の画面を 768x768 のウィンドウに出すと、絵の部分は 768x576 (4:3)
    const StereoLayout wl = platform::stereoWindowLayout(768, 512, 768, 768, false, kPitch);
    CHECK_EQ(wl.ok(), true);
    CHECK_EQ(wl.vdiv, 1);
    CHECK_EQ(wl.top, 0);
    CHECK_EQ(wl.height, 512);
    CHECK_EQ(wl.margin, 0); // 片目の半分 (384x576) を横に 2 倍にすると 768x576 で 4:3 なので、左右の余白もない
    std::vector<uint32_t> pic((size_t)wl.width() * wl.height, 0xff00ff00u), win((size_t)768 * 768, 0);
    platform::stereoToWindow(pic.data(), wl.width(), wl.width(), wl.height, win.data(), 768, 768, false);
    int rows = 0;
    for (int y = 0; y < 768; y++) rows += win[(size_t)y * 768 + 384] == 0xff00ff00u;
    CHECK_EQ(rows, 576);
    // 横長のウィンドウでは今までどおり左右に余白 (1920x1080 で 320 の画面は 427 の半分の中)
    const StereoLayout wide = platform::stereoWindowLayout(320, 224, 1920, 1080, false, kPitch);
    CHECK_EQ(wide.slotW, 427);
    CHECK_EQ(wide.height, 224);
}

// stereo=sbs の間の隅の表示: 左半分に置いたものを右半分の同じ位置にも重ねる
void testOverlayMirror() {
    printf("overlays are shown for both eyes\n");
    CHECK_EQ(platform::osdStereoHalf(1920), 960);
    CHECK_EQ(platform::osdStereoHalf(1280), 640);
    CHECK_EQ(platform::osdStereoHalf(1366), 680); // 4 画素にそろえる
    CHECK_EQ(platform::osdStereoHalf(0), 0);
    // 左半分の表示 (960x1080) に置いた右上の数字は、右半分の同じ位置にも出る
    for (const int fbW : {1920, 1280, 1366, 1824}) {
        const int half = platform::osdStereoHalf(fbW);
        CHECK_EQ(half % 4, 0);
        const platform::OsdRect r = platform::osdMirror(platform::chooseOsd(platform::OSD_MODE_ON, half, 720, 0, 0, half, 720), half);
        CHECK_EQ(r.w > 0, true);
        CHECK_EQ(r.mirror, half);
        CHECK_EQ(r.overlay, true);
        CHECK_EQ(r.x % 4, 0);
        CHECK_EQ(r.x + r.w <= half, true);
        CHECK_EQ(r.x + r.mirror + r.w <= fbW, true);
        const platform::OsdRect m = platform::osdMirror(platform::placeMixer(half, 720, 0, 0, half, 720), half);
        CHECK_EQ(m.mirror, half);
        CHECK_EQ(m.x + m.mirror + m.w <= fbW, true);
    }
    // ミキサーが片目の幅に入らなければ (432x768 のウィンドウで半分は 216)、左右にまたがって 1 つだけ出す
    {
        const int half = platform::osdStereoHalf(432);
        CHECK_EQ(platform::placeMixer(half, 768, 0, 0, half, 768).w, 0);
        const platform::OsdRect m = platform::placeStereoMixer(432, 768, 0, 0, 432, 768, half);
        CHECK_EQ(m.w > 0, true);
        CHECK_EQ(m.mirror, 0);
        CHECK_EQ(m.x + m.w <= 432, true);
        // 入れば両目に出す。half が 0 なら placeMixer() と同じ
        CHECK_EQ(platform::placeStereoMixer(1920, 1080, 0, 0, 1920, 1080, 960).mirror, 960);
        CHECK_EQ(platform::placeStereoMixer(1920, 1080, 0, 0, 1920, 1080, 0) == platform::placeMixer(1920, 1080, 0, 0, 1920, 1080), true);
    }
    // 出さないもの、半分に入らないもの、half が 0 はそのまま
    CHECK_EQ(platform::osdMirror(platform::OsdRect(), 960).mirror, 0);
    platform::OsdRect wide;
    wide.x = 900;
    wide.w = 100;
    CHECK_EQ(platform::osdMirror(wide, 960).mirror, 0);
    wide.x = 0;
    CHECK_EQ(platform::osdMirror(wide, 0).mirror, 0);
    // 位置が同じで mirror だけ違えば、別の場所 (OsdState が置き直す)
    platform::OsdRect a = wide, b = platform::osdMirror(wide, 960);
    a.overlay = true;
    CHECK_EQ(a != b, true);

    // presentScaled() と presentCrt(): mirror のある重ねる絵は、左右の半分の同じ位置に出る (左右の半分は同じ絵になる)
    const int srcW = 64, srcH = 16, fbW = 128, fbH = 32;
    std::vector<uint32_t> src((size_t)srcW * srcH);
    for (int y = 0; y < srcH; y++)
        for (int x = 0; x < srcW; x++) src[(size_t)y * srcW + x] = 0xff000000u | (uint32_t)(x % 32) << 8 | (uint32_t)y;
    std::vector<uint32_t> img(8 * 4);
    for (size_t i = 0; i < img.size(); i++) img[i] = 0xffff0000u | (uint32_t)i;
    platform::FrameOverlay ov, ov2;
    ov.pixels = img.data();
    ov.x = 12;
    ov.y = 6;
    ov.w = 8;
    ov.h = 4;
    ov.mirror = 64;
    ov2 = ov; // mirror のない絵 (左だけ)
    ov2.x = 40;
    ov2.mirror = 0;
    platform::FrameScale s; // 2 倍で表示いっぱい
    s.kx = s.ky = 2;
    s.srcW = srcW;
    s.srcH = srcH;
    s.dstW = fbW;
    s.dstH = fbH;
    std::vector<uint32_t> line((size_t)fbW + 8);
    for (int crt = 0; crt < 2; crt++) {
        std::vector<uint32_t> fb((size_t)fbW * fbH, 0);
        if (crt == 0) {
            platform::presentScaled(src.data(), srcW, (uint8_t*)fb.data(), (size_t)fbW * 4, s, line.data(),
                                                         &ov, nullptr, false, &ov2);
        } else {
            static uint32_t mapMem[1 << 16];
            platform::CrtMap map;
            CHECK_EQ(platform::crtMapBytes(fbW, fbH) <= sizeof mapMem, true);
            platform::crtMapInit(map, mapMem, fbW, fbH);
            platform::crtBuildMap(map, platform::CRT_SCANLINE, srcW, srcH, fbW, fbH);
            CHECK_EQ(map.valid, true);
            std::vector<uint32_t> lineB((size_t)fbW + 8);
            platform::presentCrt(src.data(), srcW, (uint8_t*)fb.data(), (size_t)fbW * 4, s, map,
                                                      line.data(), lineB.data(), &ov, nullptr, &ov2);
        }
        int diff = 0, onImg = 0, onImg2 = 0;
        for (int y = 0; y < fbH; y++)
            for (int x = 0; x < fbW / 2; x++) {
                const uint32_t l = fb[(size_t)y * fbW + x], r = fb[(size_t)y * fbW + x + fbW / 2];
                const bool in = y >= 6 && y < 10 && x >= 12 && x < 20;
                const bool in2 = y >= 6 && y < 10 && x >= 40 && x < 48;
                if (in) {
                    const uint32_t want = img[(size_t)(y - 6) * 8 + (x - 12)];
                    onImg += l == want && r == want;
                } else if (in2) {
                    onImg2 += l == img[(size_t)(y - 6) * 8 + (x - 40)] && r != l;
                } else if (l != r) {
                    diff++;
                }
            }
        CHECK_EQ(diff, 0);
        CHECK_EQ(onImg, 8 * 4);
        CHECK_EQ(onImg2, 8 * 4);
    }

    // 設定メニューを重ねた絵を左右の両方に並べる (ホスト版。StereoSbs::composePair() に同じ絵を 2 つ渡す)
    std::vector<uint32_t> menu(16 * 4), out((size_t)kPitch * 4, 0);
    for (size_t i = 0; i < menu.size(); i++) menu[i] = 0xff000000u | (uint32_t)i;
    const StereoLayout l = stereoSbsLayout(16, 4, 1920, 1080, false, kPitch, 4);
    CHECK_EQ(l.ok(), true);
    StereoSbs::composePair(menu.data(), menu.data(), 16, 16, 4, out.data(), kPitch, l);
    int same = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < l.slotW; x++) same += out[(size_t)y * kPitch + x] == out[(size_t)y * kPitch + x + l.slotW];
    CHECK_EQ(same, l.slotW * 4);
    CHECK_EQ(out[(size_t)0 * kPitch + l.margin], menu[0]);
}

} // namespace

int main() {
    testLayout();
    testFullWidth();
    testEyes();
    testCompose();
    testWindowPad();
    testOverlayMirror();
    return finish();
}
