// src/platform/hdmi_rate.h のテスト: 画面モードの周期から timings を作る計算、切り替えるかの判定
#include "platform/hdmi_rate.h"
#include "platform/vsync_lock.h"
#include "test_check.h"

namespace {

using platform::HdmiRateDecider;
using platform::HdmiTimings;

// X68000 の画面モードの周期 (x68k/video.cpp の dotClock() のクロックで。Machine::framePeriodNs() が返す値):
// 768x512 (31kHz) は 69.552MHz / 2、1 ラスタ 1104 ドット、568 ラスタ。256x256 (15kHz) は 38.864MHz / 8、304 ドット、260 ラスタ
constexpr uint32_t k31k = 18031746;
constexpr uint32_t k15k = 16270070;
static_assert(platform::HdmiRateDecider::kKeepPpm < platform::VsyncPhaseLock::kEngagePpm,
              "differences that vsync_lock can follow must not trigger a switch");

void testFramePeriod() {
    printf("frame period\n");
    CHECK_EQ(platform::hdmiFramePeriodNs(69552000 / 2, 1104, 568), k31k);
    CHECK_EQ(platform::hdmiFramePeriodNs(69552000 / 3, 736, 568), k31k); // 512x512 (31kHz) も同じ周期
    CHECK_EQ(platform::hdmiFramePeriodNs(69552000 / 6, 368, 568), k31k); // 256x256 (31kHz)
    CHECK_EQ(platform::hdmiFramePeriodNs(38864000 / 8, 304, 260), k15k);
    CHECK_EQ(platform::hdmiFramePeriodNs(0, 1104, 568), 0u);
    CHECK_EQ(platform::hdmiFramePeriodNs(34776000, 0, 568), 0u);
    CHECK_EQ(platform::hdmiFramePeriodNs(34776000, 1104, 0), 0u);
    CHECK_EQ(platform::hdmiFramePeriodNs(1, 2056, 1024), 0xffffffffu); // 32 ビットに入らない
}

void testTimings() {
    printf("timings\n");
    HdmiTimings t;
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, k31k, t), true);
    CHECK_EQ(t.hTotal(), 2200u);
    CHECK_EQ(t.vTotal(), 1125u);
    CHECK_EQ(t.clockKHz, 137258u); // docs/baremetal.md の hdmi_timings と同じクロック
    CHECK_EQ(platform::hdmiPeriodWithin(t.periodNs(), k31k, 4), true);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, k15k, t), true);
    CHECK_EQ(t.clockKHz, 152120u);
    CHECK_EQ(platform::hdmiPeriodWithin(t.periodNs(), k15k, 4), true);
    // 60Hz は 148.5MHz
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 16666667, t), true);
    CHECK_EQ(t.clockKHz, 148500u);
    CHECK_EQ(t.periodNs(), 16666667u);
    // 720p
    CHECK_EQ(platform::hdmiTimingsForPeriod(1280, 720, 16666667, t), true);
    CHECK_EQ(t.hTotal(), 1650u);
    CHECK_EQ(t.vTotal(), 750u);
    CHECK_EQ(t.clockKHz, 74250u);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1280, 720, k31k, t), true);
    CHECK_EQ(platform::hdmiPeriodWithin(t.periodNs(), k31k, 8), true);
    // 範囲の外と、知らない大きさ
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 15999999, t), false);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 20500001, t), false);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 0, t), false);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 16000000, t), true);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 20500000, t), true);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1024, 768, k31k, t), false);
    CHECK_EQ(platform::hdmiTimingsForPeriod(960, 540, k31k, t), false);
    // どの周期でも差は 5ppm (1080p) / 9ppm (720p) まで
    for (uint32_t ns = platform::kHdmiRateMinFrameNs; ns <= platform::kHdmiRateMaxFrameNs; ns += 997) {
        HdmiTimings a, b;
        CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, ns, a), true);
        CHECK_EQ(platform::hdmiPeriodWithin(a.periodNs(), ns, 5), true);
        CHECK_EQ(platform::hdmiTimingsForPeriod(1280, 720, ns, b), true);
        CHECK_EQ(platform::hdmiPeriodWithin(b.periodNs(), ns, 9), true);
    }
    HdmiTimings z;
    CHECK_EQ(z.periodNs(), 0u);
}

// Pi 2〜4 のファームウェアに渡す 36 バイト (並びは docs の表。期待する値は手で計算した)
void testPack() {
    printf("timing request\n");
    static_assert(platform::kHdmiTimingRequestSize == 36, "the firmware expects 36 bytes");
    uint8_t out[38];
    auto same = [&](const uint8_t* want) {
        bool ok = out[0] == 0xa5 && out[37] == 0xa5; // 前と後ろを書かない
        for (unsigned i = 0; i < 36; i++) ok = ok && out[1 + i] == want[i];
        return ok;
    };
    auto pack = [&](const HdmiTimings& t, uint8_t display) {
        for (uint8_t& b : out) b = 0xa5;
        return platform::hdmiPackTimingRequest(t, display, out + 1);
    };
    HdmiTimings t;
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, k31k, t), true);
    // 137258kHz = 0x2182a。横 1920 / 2008 / 2052 / 2200、縦 1080 / 1084 / 1089 / 1125、55Hz
    static const uint8_t k1080[36] = {2,    0,    0,    0,    0x2a, 0x18, 0x02, 0x00, 0x80, 0x07, 0xd8, 0x07,
                                      0x04, 0x08, 0x98, 0x08, 0,    0,    0x38, 0x04, 0x3c, 0x04, 0x41, 0x04,
                                      0x65, 0x04, 0,    0,    55,   0,    0,    0,    0x23, 0,    0,    0};
    CHECK_EQ(pack(t, 2), true);
    CHECK_EQ(same(k1080), true);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1280, 720, k15k, t), true);
    // 76060kHz = 0x1291c。横 1280 / 1390 / 1430 / 1650、縦 720 / 725 / 730 / 750、61Hz (61.46)
    static const uint8_t k720[36] = {7,    0,    0,    0,    0x1c, 0x29, 0x01, 0x00, 0x00, 0x05, 0x6e, 0x05,
                                     0x96, 0x05, 0x72, 0x06, 0,    0,    0xd0, 0x02, 0xd5, 0x02, 0xda, 0x02,
                                     0xee, 0x02, 0,    0,    61,   0,    0,    0,    0x23, 0,    0,    0};
    CHECK_EQ(t.clockKHz, 76060u);
    CHECK_EQ(pack(t, 7), true);
    CHECK_EQ(same(k720), true);
    // 同期の向き。フレーム数の四捨五入 (59.94 は 60、55.5 は 56)
    t.hSyncPositive = false;
    CHECK_EQ(pack(t, 2), true);
    CHECK_EQ((int)out[33], 0x22);
    t.hSyncPositive = true, t.vSyncPositive = false;
    CHECK_EQ(pack(t, 2), true);
    CHECK_EQ((int)out[33], 0x21);
    t.clockKHz = 74176;
    CHECK_EQ(pack(t, 2), true);
    CHECK_EQ((int)out[29], 60);
    t.clockKHz = 68682; // 55.501Hz
    CHECK_EQ(pack(t, 2), true);
    CHECK_EQ((int)out[29], 56);
    // 作れないもの: 何も書かない
    HdmiTimings bad = t;
    bad.clockKHz = 0;
    CHECK_EQ(pack(bad, 2), false);
    CHECK_EQ((int)out[1], 0xa5);
    CHECK_EQ(pack(HdmiTimings(), 2), false);
    bad = t;
    bad.hActive = 1024, bad.vActive = 768; // 4:3
    CHECK_EQ(pack(bad, 2), false);
    bad = t;
    bad.hBackPorch = 65000; // 横の全体が 16 ビットに入らない
    CHECK_EQ(pack(bad, 2), false);
    CHECK_EQ((int)out[1], 0xa5);
}

void testWithin() {
    printf("within\n");
    CHECK_EQ(platform::hdmiPeriodWithin(1000300, 1000000, 300), true);
    CHECK_EQ(platform::hdmiPeriodWithin(1000301, 1000000, 300), false);
    CHECK_EQ(platform::hdmiPeriodWithin(999700, 1000000, 300), true);
    CHECK_EQ(platform::hdmiPeriodWithin(999699, 1000000, 300), false);
}

void testConfig() {
    printf("config\n");
    // Pi 4 の実機の「get_config int」の返事から (hdmi_timings で起動したとき)
    CHECK_EQ(platform::hdmiConfigHasCustomMode("arm_64bit=1\nhdmi_force_hotplug:0=1\nhdmi_group:0=2\nhdmi_mode:0=87\n"
                                               "hdmi_pixel_freq_limit:0=0x11e1a300\n"),
             true);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("arm_64bit=1\nhdmi_group:0=1\nhdmi_mode:0=16\nhdmi_pixel_freq_limit:0=0x11e1a300\n"),
             false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_group=2\nhdmi_mode=87\n"), true); // 口の番号なし (Pi 2 / Pi 3)
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode=87"), true);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode=8\n"), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode=870\n"), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode:1=82\nhdmi_mode:0=87\n"), true);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("xhdmi_mode=87\n"), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode_x=87\n"), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_group=2\r\nhdmi_mode=87\r\n"), true);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_group=1\nhdmi_mode=87\n"), true); // hdmi_group は見ない
    CHECK_EQ(platform::hdmiConfigHasCustomMode(""), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode"), false);
    CHECK_EQ(platform::hdmiConfigHasCustomMode("hdmi_mode:"), false);
}

void testDecider() {
    printf("decider\n");
    const uint32_t k60 = 16666667;
    {
        // 60Hz の HDMI で 31kHz の画面モード: 周期が落ち着いてから (kSettleUs) 切り替える
        HdmiRateDecider d;
        uint64_t t = 1000000;
        CHECK_EQ(d.update(t, k31k, k60), false); // 初めて見た
        CHECK_EQ(d.update(t + HdmiRateDecider::kSettleUs - 1, k31k, k60), false);
        CHECK_EQ(d.update(t + HdmiRateDecider::kSettleUs, k31k, k60), true);
        t += HdmiRateDecider::kSettleUs;
        d.switched(t, true);
        // 切り替えたあとは、HDMI の周期が合っているので頼まない
        HdmiTimings tm;
        platform::hdmiTimingsForPeriod(1920, 1080, k31k, tm);
        for (int i = 0; i < 100; i++) CHECK_EQ(d.update(t + (uint64_t)i * 100000, k31k, tm.periodNs()), false);
        // 15kHz に変わる: 落ち着いていても、前の切り替えから kMinIntervalUs は待つ
        CHECK_EQ(d.update(t + 1000000, k15k, tm.periodNs()), false);
        CHECK_EQ(d.update(t + 1000000 + HdmiRateDecider::kSettleUs, k15k, tm.periodNs()), false);
        CHECK_EQ(d.update(t + HdmiRateDecider::kMinIntervalUs - 1, k15k, tm.periodNs()), false);
        CHECK_EQ(d.update(t + HdmiRateDecider::kMinIntervalUs, k15k, tm.periodNs()), true);
    }
    {
        // 周期が変わり続ける間 (CRTC を書き換えている途中) は切り替えない
        HdmiRateDecider d;
        uint64_t t = 0;
        for (int i = 0; i < 100; i++, t += 100000) CHECK_EQ(d.update(t, i & 1 ? k15k : k31k, k60), false);
        // 短い間だけ別のモードになって戻る: 戻ってから数え直す
        CHECK_EQ(d.update(t, k31k, k60), false);
        CHECK_EQ(d.update(t + 600000, k31k, k60), false);
        CHECK_EQ(d.update(t + 650000, k15k, k60), false);
        CHECK_EQ(d.update(t + 700000, k31k, k60), false);
        CHECK_EQ(d.update(t + 1300000, k31k, k60), false);
        CHECK_EQ(d.update(t + 1400000, k31k, k60), true);
    }
    {
        // 今の HDMI と 300ppm 以内なら切り替えない (vsync_lock が合わせられる)。超えたら切り替える
        HdmiRateDecider d;
        const uint32_t hdmi = 18031734;
        const uint32_t near = hdmi + 5400; // 299ppm
        const uint32_t far = hdmi + 5500;  // 305ppm
        CHECK_EQ(d.update(0, near, hdmi), false);
        CHECK_EQ(d.update(10000000, near, hdmi), false);
        CHECK_EQ(d.update(10000001, far, hdmi), false);
        CHECK_EQ(d.update(20000000, far, hdmi), true);
    }
    {
        // 範囲の外と、周期が分からないとき
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, 0, k60), false);
        CHECK_EQ(d.update(10000000, 0, k60), false);
        CHECK_EQ(d.update(10000001, 15000000, k60), false); // 66.7Hz
        CHECK_EQ(d.update(20000000, 15000000, k60), false);
        CHECK_EQ(d.update(20000001, 25000000, k60), false); // 40Hz
        CHECK_EQ(d.update(30000000, 25000000, k60), false);
        // HDMI の周期をまだ測っていない (0): 範囲の中なら切り替える
        CHECK_EQ(d.update(30000001, k31k, 0), false);
        CHECK_EQ(d.update(40000000, k31k, 0), true);
    }
    {
        // 失敗した周期は、画面モードが変わるまで頼まない
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, k31k, k60), false);
        CHECK_EQ(d.update(1000000, k31k, k60), true);
        d.switched(1000000, false);
        for (int i = 0; i < 100; i++) CHECK_EQ(d.update(2000000 + (uint64_t)i * 1000000, k31k, k60), false);
        CHECK_EQ(d.update(200000000, k15k, k60), false);
        CHECK_EQ(d.update(201000000, k15k, k60), true);
        d.switched(201000000, false);
        // 元のモードに戻れば、もう 1 回試す
        CHECK_EQ(d.update(202000000, k31k, k60), false);
        CHECK_EQ(d.update(203000000, k31k, k60), false); // 前の切り替えから 3 秒たっていない
        CHECK_EQ(d.update(204000000, k31k, k60), true);
    }
}

// 測った周期のそろえ方と、音の CTS の計算
void testSnapAndCts() {
    printf("snap and CTS\n");
    // 測った周期を、ふつうのモードの周期にそろえる
    CHECK_EQ(platform::hdmiSnapPeriodNs(16666666), 16666667u);
    CHECK_EQ(platform::hdmiSnapPeriodNs(16666700), 16666667u);
    CHECK_EQ(platform::hdmiSnapPeriodNs(16683300), 16683333u);
    CHECK_EQ(platform::hdmiSnapPeriodNs(20000100), 20000000u);
    CHECK_EQ(platform::hdmiSnapPeriodNs(18031736), 18031736u);
    CHECK_EQ(platform::hdmiSnapPeriodNs(16668000), 16668000u); // 80ppm 離れている
    // 音の CTS: 1080p (2200 x 1125) の 60Hz は 148.5MHz で、N = 6144、48kHz なら 148500。55.4578Hz は 137258
    CHECK_EQ(platform::hdmiCtsFor(2200 * 1125, 16666667, 6144, 48000), 148500u);
    CHECK_EQ(platform::hdmiCtsFor(2200 * 1125, 18031736, 6144, 48000), 137258u);
    CHECK_EQ(platform::hdmiCtsFor(1650 * 750, 16666667, 6144, 48000), 74250u); // 720p60
    CHECK_EQ(platform::hdmiCtsFor(2200 * 1125, 16666667, 6272, 44100), 165000u); // 44.1kHz の N = 6272
    CHECK_EQ(platform::hdmiCtsFor(0, 16666667, 6144, 48000), 0u);
    CHECK_EQ(platform::hdmiCtsFor(2200 * 1125, 0, 6144, 48000), 0u);
    CHECK_EQ(platform::hdmiCtsFor(2200 * 1125, 16666667, 0, 48000), 0u);
}

// Pi 5 のクロックの倍率
void testClockFactor() {
    printf("clock factor\n");
    using platform::hdmiClockFactorFor;
    const uint32_t k1080p = 385u << 20; // 148.5MHz (分周は 7)
    CHECK_EQ(hdmiClockFactorFor(k1080p, 16666667, 16666667), k1080p);
    CHECK_EQ(hdmiClockFactorFor(k1080p, 16666667, 18031736), 373140046u); // 355.857 (137.258MHz)
    // 実際に頼む周期で、断らず、いちばん近い整数の倍率になること: 倍率 x 周期と、基準の倍率 x 基準の周期との差が、周期の半分まで。
    // 式は周期に反比例するだけで途中に折れ目がないので、間を刻んで回さず、範囲の両端とその 1ns 内側、ふつうの HDMI の周期、
    // RATECHK で出る X68000 の周期 (61.46、55.46、53.12、50.00Hz) を見る
    const uint32_t periods[] = {platform::kHdmiRateMinFrameNs, platform::kHdmiRateMinFrameNs + 1, 16270070, 16666667, 16683333,
                                18031746, 18826777, 20000000, platform::kHdmiRateMaxFrameNs - 1, platform::kHdmiRateMaxFrameNs};
    for (const uint32_t ns : periods) {
        const uint64_t f = hdmiClockFactorFor(k1080p, 16666667, ns);
        const uint64_t want = (uint64_t)k1080p * 16666667, got = f * ns;
        CHECK_EQ(f != 0 && (got > want ? got - want : want - got) <= ns / 2, true);
    }
    // 丸めの境目: 基準の周期 / 頼む周期を、倍率の端数がちょうど 0.25、0.5、0.75 になるように選ぶ (385 x 2^20 x (2^22 + n) / 2^22)
    CHECK_EQ(hdmiClockFactorFor(k1080p, (1u << 22) + 1, 1u << 22), 403701856u); // .25 は切り捨て
    CHECK_EQ(hdmiClockFactorFor(k1080p, (1u << 22) + 2, 1u << 22), 403701953u); // .5 は切り上げ
    CHECK_EQ(hdmiClockFactorFor(k1080p, (1u << 22) + 3, 1u << 22), 403702049u); // .75 は切り上げ
    // 720p60 (74.25MHz、分周 13) は基準の倍率が小さく、遅い端が 4000MHz を下回る。X68000 の 50Hz は頼めて、48.78Hz は断る
    const uint32_t k720p = 0x16580000;
    CHECK_EQ(hdmiClockFactorFor(k720p, 16666667, 20000000) != 0, true);
    CHECK_EQ(hdmiClockFactorFor(k720p, 16666667, platform::kHdmiRateMaxFrameNs), 0u);
    // 4000MHz と 5940MHz の端
    CHECK_EQ(hdmiClockFactorFor(440u << 20, 1000, 1000), 440u << 20); // 5940MHz ちょうど
    CHECK_EQ(hdmiClockFactorFor((440u << 20) + 1, 1000, 1000), 0u);
    CHECK_EQ(hdmiClockFactorFor(296u << 20, 1000, 1000), 0u); // 3996MHz
    CHECK_EQ(hdmiClockFactorFor(297u << 20, 1000, 1000), 297u << 20);
    CHECK_EQ(hdmiClockFactorFor(0, 16666667, 16666667), 0u);
    CHECK_EQ(hdmiClockFactorFor(k1080p, 0, 16666667), 0u);
    CHECK_EQ(hdmiClockFactorFor(k1080p, 16666667, 0), 0u);
    CHECK_EQ(hdmiClockFactorFor(1u << 29, 16666667, 16666667), 0u);
}

void testDeciderMore() {
    printf("decider: retry, pause, giving up, bounds\n");
    const uint32_t k60 = 16666667;
    {
        // 切り替えずにやめた (retryLater()): 失敗に数えず、kMinIntervalUs 後にまた頼む
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, k31k, k60), false);
        CHECK_EQ(d.update(1000000, k31k, k60), true);
        d.retryLater(1000000);
        CHECK_EQ(d.update(1000000 + HdmiRateDecider::kMinIntervalUs - 1, k31k, k60), false);
        CHECK_EQ(d.update(1000000 + HdmiRateDecider::kMinIntervalUs, k31k, k60), true);
        CHECK_EQ(d.gaveUp(), false);
    }
    {
        // X68000 を止めていたあと (restart()): 同じ周期でも、落ち着いた時間を数え直す
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, k31k, k60), false);
        d.restart(); // 0.1 秒後に止めて、10 秒後に動かし始めた
        CHECK_EQ(d.update(10000000, k31k, k60), false);
        CHECK_EQ(d.update(10000000 + HdmiRateDecider::kSettleUs - 1, k31k, k60), false);
        CHECK_EQ(d.update(10000000 + HdmiRateDecider::kSettleUs, k31k, k60), true);
        // 失敗した周期は、restart() では忘れない (画面モードは変わっていない)
        d.switched(11000000, false);
        d.restart();
        CHECK_EQ(d.update(20000000, k31k, k60), false);
        CHECK_EQ(d.update(30000000, k31k, k60), false);
    }
    {
        // 失敗のあと、別の周期を 1 回だけはさんで戻ると、もう 1 度試す。kMaxFailures 回続けて失敗したらやめる
        HdmiRateDecider d;
        uint64_t t = 0;
        for (unsigned i = 0; i < HdmiRateDecider::kMaxFailures; i++) {
            CHECK_EQ(d.gaveUp(), false);
            CHECK_EQ(d.update(t, k15k, k60), false); // 別の周期のフレームをはさむ
            CHECK_EQ(d.update(t + 1, k31k, k60), false);
            t += 10000000;
            CHECK_EQ(d.update(t, k31k, k60), true);
            d.switched(t, false);
        }
        CHECK_EQ(d.gaveUp(), true);
        CHECK_EQ(d.update(t + 1, k15k, k60), false);
        CHECK_EQ(d.update(t + 100000000, k15k, k60), false);
    }
    {
        // 成功すると、続けて失敗した数は 0 に戻る。1 度成功していても、そのあと kMaxFailures 回続けて失敗したらやめる。
        // 切り替えずにやめた (retryLater()) のは、失敗にも成功にも数えない
        HdmiRateDecider d;
        uint64_t t = 0;
        auto attempt = [&](uint32_t ns, bool ok) {
            CHECK_EQ(d.update(t, ns, k60), false);
            t += 10000000;
            CHECK_EQ(d.update(t, ns, k60), true);
            d.switched(t, ok);
        };
        attempt(k31k, false);
        attempt(k15k, false);
        attempt(k31k, true);
        CHECK_EQ(d.gaveUp(), false);
        attempt(k15k, false);
        attempt(k31k, false);
        CHECK_EQ(d.gaveUp(), false);
        CHECK_EQ(d.update(t, k15k, k60), false);
        t += 10000000;
        CHECK_EQ(d.update(t, k15k, k60), true);
        d.retryLater(t);
        CHECK_EQ(d.gaveUp(), false);
        attempt(k31k, false);
        CHECK_EQ(d.gaveUp(), true);
        CHECK_EQ(d.update(t + 1, k15k, k60), false);
        CHECK_EQ(d.update(t + 100000000, k15k, k60), false);
    }
    {
        // 失敗のあと、周期が分からない (0。X68000 をリセットした直後) のをはさんで同じ周期に戻っても、もう 1 度は試さない。
        // restart() をはさんでも同じ。別の周期を見たら忘れる
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, k31k, k60), false);
        CHECK_EQ(d.update(10000000, k31k, k60), true);
        d.switched(10000000, false);
        d.restart();
        CHECK_EQ(d.update(20000000, 0, k60), false);
        CHECK_EQ(d.update(20100000, k31k, k60), false);
        CHECK_EQ(d.update(30000000, k31k, k60), false);
        CHECK_EQ(d.update(40000000, 0, k60), false);
        CHECK_EQ(d.update(50000000, 0, k60), false);
        CHECK_EQ(d.update(50000001, k31k, k60), false);
        CHECK_EQ(d.update(60000000, k31k, k60), false);
        CHECK_EQ(d.update(60000001, k15k, k60), false);
        CHECK_EQ(d.update(60000002, k31k, k60), false);
        CHECK_EQ(d.update(70000000, k31k, k60), true);
    }
    {
        // 失敗のあと、HDMI の周期が測れていない (0) ときも、同じ周期は頼まない
        HdmiRateDecider d;
        CHECK_EQ(d.update(0, k31k, k60), false);
        CHECK_EQ(d.update(10000000, k31k, k60), true);
        d.switched(10000000, false);
        CHECK_EQ(d.update(20000000, k31k, 0), false);
    }
    {
        // 範囲の端 (ちょうどは切り替える)
        HdmiRateDecider a, b, c, e;
        CHECK_EQ(a.update(0, platform::kHdmiRateMinFrameNs, 18031746), false);
        CHECK_EQ(a.update(10000000, platform::kHdmiRateMinFrameNs, 18031746), true);
        CHECK_EQ(b.update(0, platform::kHdmiRateMaxFrameNs, 18031746), false);
        CHECK_EQ(b.update(10000000, platform::kHdmiRateMaxFrameNs, 18031746), true);
        CHECK_EQ(c.update(0, platform::kHdmiRateMinFrameNs - 1, 18031746), false);
        CHECK_EQ(c.update(10000000, platform::kHdmiRateMinFrameNs - 1, 18031746), false);
        CHECK_EQ(e.update(0, platform::kHdmiRateMaxFrameNs + 1, 18031746), false);
        CHECK_EQ(e.update(10000000, platform::kHdmiRateMaxFrameNs + 1, 18031746), false);
    }
    {
        // 切り替わったとみる差 (kHdmiSwitchedPpm) の周期では、もう 1 度切り替えようとしない
        HdmiRateDecider d;
        HdmiTimings tm;
        CHECK_EQ(platform::hdmiTimingsForPeriod(1280, 720, k31k, tm), true);
        const uint32_t measured = tm.periodNs() + tm.periodNs() / 1000000 * platform::kHdmiSwitchedPpm;
        CHECK_EQ(d.update(0, k31k, measured), false);
        CHECK_EQ(d.update(10000000, k31k, measured), false);
    }
}


void testStep() {
    printf("decider: periods the HDMI cannot make\n");
    using Step = HdmiRateDecider::Step;
    constexpr uint32_t k60 = 16666667;
    HdmiRateDecider d;
    uint64_t now = 0;
    uint32_t hdmi = k60;
    unsigned refused = 0, switches = 0, reached = 0;
    const uint32_t kOut = platform::kHdmiRateMinFrameNs - 1;
    // 1 つの画面モードに 10 秒いる。15kHz は作れないことにする
    const auto stay = [&](uint32_t frameNs) {
        for (unsigned i = 0; i < 1000; i++, now += 10000) {
            const Step s = d.step(now, frameNs, hdmi, [&](uint32_t ns) { reached++; return ns != k15k; });
            if (s == Step::REFUSED) refused++;
            if (s == Step::SWITCH) switches++, hdmi = frameNs, d.switched(now, true);
        }
    };
    for (unsigned i = 0; i < 10; i++) {
        stay(k15k);
        CHECK_EQ(refused, 1); // ログは 1 回だけ
        CHECK_EQ(d.gaveUp(), false);
        CHECK_EQ(reached, i + (i == 0 ? 1 : 2)); // 同じ画面モードの間は、1 回しか調べない
        stay(k31k); // ほかの画面モードでは切り替える
        CHECK_EQ(switches, 1);
        CHECK_EQ(hdmi, k31k);
    }
    // いつでも使えない周期 (kHdmiRateMinFrameNs の外) も、値ごとに 1 回
    for (unsigned i = 0; i < 3; i++) stay(kOut), stay(k31k);
    CHECK_EQ(refused, 2);
    // 作れない周期は、続けて失敗した数を増やさず、0 にも戻さない
    HdmiRateDecider f;
    now = 0;
    const auto until = [&](uint32_t frameNs) {
        for (unsigned i = 0; i < 1000; i++, now += 10000) {
            const Step s = f.step(now, frameNs, 20000000, [](uint32_t ns) { return ns != k15k; });
            if (s == Step::SWITCH) f.switched(now, false);
        }
    };
    until(k31k), until(k15k), until(18800000), until(k15k);
    CHECK_EQ(f.gaveUp(), false);
    until(k31k);
    CHECK_EQ(f.gaveUp(), true);
    until(kOut);
    CHECK_EQ(f.step(now, kOut, k60, [](uint32_t) { return true; }) == Step::WAIT, true); // やめたあとは何も言わない

    platform::HdmiSeenPeriods seen;
    for (uint32_t i = 0; i < 100; i++) CHECK_EQ(seen.first(1000 + i), i < platform::HdmiSeenPeriods::kMax);
    CHECK_EQ(seen.first(1000), false);
}

void testState() {
    printf("state: keep watching after giving up\n");
    platform::HdmiRateState s;
    CHECK_EQ(s.switching() || s.watching() || s.settingLost(), false);
    s.start();
    CHECK_EQ(s.switching() && s.watching(), true);
    s.giveUp();
    CHECK_EQ(s.switching(), false);
    CHECK_EQ(s.watching(), true);
    CHECK_EQ(s.settingLost(), false);
    s.lose();
    CHECK_EQ(s.switching() || s.watching(), false);
    CHECK_EQ(s.settingLost(), true);
}

} // namespace

int main() {
    testSnapAndCts();
    testClockFactor();
    testFramePeriod();
    testTimings();
    testPack();
    testWithin();
    testDecider();
    testDeciderMore();
    testStep();
    testState();
    testConfig();
    return finish();
}
