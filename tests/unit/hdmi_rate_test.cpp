// src/platform/hdmi_rate.h のテスト: 画面モードの周期から timings を作る計算、Set timing の値の並び、切り替えるかの判定
#include "platform/hdmi_rate.h"
#include "platform/vsync_lock.h"
#include "test_check.h"

#include <string.h>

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

void testPack() {
    printf("pack\n");
    // Pi 4 の実機で 60Hz → 55.46Hz に切り替えられた値 (#504 の段階 1)
    static const uint8_t kTim137[platform::kHdmiSetTimingSize] = {
        0x02, 0x00, 0x00, 0x00, 0x2a, 0x18, 0x02, 0x00, 0x80, 0x07, 0xd8, 0x07, 0x04, 0x08, 0x98, 0x08, 0x00, 0x00,
        0x38, 0x04, 0x3c, 0x04, 0x41, 0x04, 0x65, 0x04, 0x00, 0x00, 0x37, 0x00, 0x00, 0x00, 0x23, 0x00, 0x00, 0x00};
    HdmiTimings t;
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, k31k, t), true);
    uint8_t out[platform::kHdmiSetTimingSize];
    memset(out, 0xee, sizeof out);
    platform::hdmiPackSetTiming(t, 2, out);
    CHECK_EQ(memcmp(out, kTim137, sizeof out), 0);
    // 60Hz: クロック 148500 (0x00024414)、vrefresh 60
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 16666667, t), true);
    platform::hdmiPackSetTiming(t, 7, out);
    CHECK_EQ(out[0], 7);
    CHECK_EQ(out[4], 0x14);
    CHECK_EQ(out[5], 0x44);
    CHECK_EQ(out[6], 0x02);
    CHECK_EQ(out[28], 60);
    // vrefresh は四捨五入: 61.46Hz は 61、55.46Hz は 55、49.6Hz は 50
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, k15k, t), true);
    platform::hdmiPackSetTiming(t, 2, out);
    CHECK_EQ(out[28], 61);
    CHECK_EQ(platform::hdmiTimingsForPeriod(1920, 1080, 20161290, t), true);
    platform::hdmiPackSetTiming(t, 2, out);
    CHECK_EQ(out[28], 50);
    // 極性
    t.hSyncPositive = false;
    platform::hdmiPackSetTiming(t, 2, out);
    CHECK_EQ(out[32], 0x22);
    t.vSyncPositive = false;
    platform::hdmiPackSetTiming(t, 2, out);
    CHECK_EQ(out[32], 0x20);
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

// Pi 5 の RM_OFFSET (#503): 実機で見た値 (148.5MHz の 1080p60 で 0x18100000) から作る
void testRmOffset() {
    uint32_t off = 0;
    // 同じ周期なら同じ値
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 16666667, off), true);
    CHECK_EQ(off, 0x18100000u);
    // 55.4578Hz (137.258MHz / 2200 / 1125 = 18031.736us): 実機で 55.4578Hz になった 0x163DAA49 との差は 3ppm 以内
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 18031736, off), true);
    CHECK_EQ(platform::hdmiPeriodWithin(off, 0x163DAA49, 3), true);
    // 61.46Hz (15kHz のモード)
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 16270000, off), true);
    CHECK_EQ(off > 0x18100000u, true);
    // 切り替える範囲 (48.8〜62.5Hz) は、1080p60 からなら全部 VCO の範囲に入る
    for (uint32_t ns = platform::kHdmiRateMinFrameNs; ns <= platform::kHdmiRateMaxFrameNs; ns += 9973)
        CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, ns, off), true);
    // VCO が 8GHz を下回る、12GHz を超える
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 22000000, off), false);
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 14000000, off), false);
    // 0 は受け付けない
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0, 16666667, 18031736, off), false);
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 0, 18031736, off), false);
    CHECK_EQ(platform::hdmiRmOffsetForPeriod(0x18100000, 16666667, 0, off), false);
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
    // ピクセルバルブのレジスタから総画素数: 実機 (Pi 5 の D0、1080p60) の値は横が 2 画素単位
    CHECK_EQ(platform::hdmiPvTotalPixels(0x004A0016, 0x002C03C0, 0x00240005, 0x00040438, 1920, 1080), 2200u * 1125u);
    // 同じタイミングが 1 画素単位で入っていても同じ答え
    CHECK_EQ(platform::hdmiPvTotalPixels(0x0094002C, 0x00580780, 0x00240005, 0x00040438, 1920, 1080), 2200u * 1125u);
    // 720p60 (1650 x 750)
    CHECK_EQ(platform::hdmiPvTotalPixels(0x00DC0028, 0x006E0500, 0x00140005, 0x000502D0, 1280, 720), 1650u * 750u);
    // 幅や高さが合わない、帰線が長すぎる: 0
    CHECK_EQ(platform::hdmiPvTotalPixels(0x004A0016, 0x002C03C0, 0x00240005, 0x00040438, 1280, 1080), 0u);
    CHECK_EQ(platform::hdmiPvTotalPixels(0x004A0016, 0x002C03C0, 0x00240005, 0x00040438, 1920, 720), 0u);
    CHECK_EQ(platform::hdmiPvTotalPixels(0x004A0016, 0x002C03C0, 0x00240005, 0x00040438, 0, 0), 0u);
    CHECK_EQ(platform::hdmiPvTotalPixels(0x08000016, 0x002C03C0, 0x00240005, 0x00040438, 1920, 1080), 0u);
    CHECK_EQ(platform::hdmiPvTotalPixels(0, 0, 0, 0, 1920, 1080), 0u);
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

} // namespace

int main() {
    testRmOffset();
    testFramePeriod();
    testTimings();
    testPack();
    testWithin();
    testDecider();
    testDeciderMore();
    testConfig();
    return finish();
}
