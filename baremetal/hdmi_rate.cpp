// HDMI の周期を、動いている最中に X68000 の画面モードの周期に切り替える (pix68k.cfg の hdmi_rate=auto。Pi 2〜5)。
// 計算と、いつ切り替えるかの判定は platform/hdmi_rate.h。ここはハードウェアとファームウェアに頼む部分と、vsync_lock の合わせ直し。
//
// 切り替えの手順 (SwitchHdmiRate()。コア 0 の主ループ。画面を写す役は合成するコアに任せてある):
//   1. vsync_lock で合わせていれば、コア 1 に合わせるのをやめさせる。写すコアがフレームを写し終えるのを待ち、
//      切り替え終えるまでフレームバッファに書かせず、m_Vsync も読ませない (HoldScreen()。その間のフレームは出ない)
//   2. 解像度はそのままで、ピクセルクロックを変える (ApplyHdmiTimings())。
//      Pi 2〜4: ファームウェアに timings を渡して頼む (Pi 4 で 150〜210ms。その間コア 0 は止まる)。ファームウェアが
//      フレームバッファのレイヤーを外すので、続けて Allocate buffer (0x00040001) を送って戻す (番地も 1 行のバイト数も
//      変わらない。中身も残る)
//      Pi 5: ファームウェアが config.txt の hdmi_timings を読まないので、pix68k が自分で変える (hdmi_period_pi5.h)。
//      フレームバッファはそのまま。HDMI の音の時計も新しいピクセルクロックに合わせる。測り直して頼んだ周期に
//      なっていなければ、起動時の設定に戻し、戻ったかも測る
//   3. 周期を測り直す (0.2 秒)。頼んだ周期になっていなければ失敗
//   4. Pi 2 / Pi 3 で HDMI から音を出していれば、音の時計を実際のピクセルクロックに合わせる
//   5. vsync_lock=on なら、新しい周期をコア 1 に渡して合わせ直させる
#include <circle/bcm2835.h>
#include <circle/bcmframebuffer.h>
#include <circle/bcmpropertytags.h>
#include <circle/gpioclock.h>
#include <circle/machineinfo.h>
#include <circle/memio.h>
#include <circle/timer.h>
#include <circle/util.h>

#include "kernel.h"
#include "platform/hdmi_rate.h"
#if RASPPI >= 5
#include "hdmi_period_pi5.h"
#endif

static const char FromHdmiRate[] = "x68k";

#if RASPPI >= 2

namespace {

#if RASPPI <= 4
constexpr u32 kTagAllocateBuffer = 0x00040001;
constexpr u32 kTagGetPitch = 0x00040008;
constexpr u32 kTagHdmiTiming = 0x00048017; // timings を渡して頼む
constexpr u32 kTagGencmd = 0x00030080; // 値は、返りのコード (4 バイト) と、命令の文字列 (返事で置き換わる)
constexpr unsigned kAllocateTries = 3; // Allocate buffer を試す回数
#endif
constexpr u32 kTagGetDisplayId = 0x00040016;
constexpr u32 kResponse = 0x80000000u; // 値の長さの最上位ビット。ファームウェアが応えたタグに立つ

constexpr unsigned kMeasureFrames = 12;      // 切り替えたあとに測るフレーム数 (x 18ms = 0.2 秒)
constexpr unsigned kMeasureAgainFrames = 32; // 頼んだ周期と違ったか、測れなかったときに、もう 1 度測るフレーム数
constexpr unsigned kAckTimeoutMs = 500;      // コア 1 が頼みを受け取るのを待つ時間
constexpr u64 kStallUs = 300000;             // 主ループがこれより長く戻らなかったら、落ち着いた時間を数え直す

#if RASPPI <= 4
struct PACKED TagHdmiTiming {
    TPropertyTag Tag;
    u8 Timing[platform::kHdmiTimingRequestSize];
};
#endif
struct PACKED TagTwoWords {
    TPropertyTag Tag;
    u32 a, b;
};

void fillTag(TPropertyTag& tag, u32 id, unsigned valueSize, unsigned requestSize) {
    tag.nTagId = id;
    tag.nValueBufSize = valueSize;
    tag.nValueLength = requestSize;
}

#if RASPPI >= 5
using Pi5Period = platform::HdmiPeriodPi5<struct Pi5Registers>;
struct Pi5Registers {
    u32 read(u64 at) { return read32((uintptr)at); }
    void write(u64 at, u32 v) { write32((uintptr)at, v); }
    u64 nowUs() { return CTimer::GetClockTicks64(); }
} s_Pi5Registers;
Pi5Period s_Pi5{s_Pi5Registers}; // コア 0 だけが使う

// 使ってよいチップの版か。違えば、HDMI のレジスタを読みも書きもしない。
// 書いて確かめた C1 と D0 だけ (platform::hdmi_pi5::chipSupported())
// 初めに呼ぶのはコア 0 (MeasureVsync()) で、ほかのコアを動かす前
bool chipOk() {
    static int s_Ok = -1;
    static_assert(platform::hdmi_pi5::chipSupported(SoCSteppingC1) && platform::hdmi_pi5::chipSupported(SoCSteppingD0), "stepping");
    if (s_Ok < 0) s_Ok = platform::hdmi_pi5::chipSupported(CMachineInfo::Get()->GetSoCStepping());
    return s_Ok != 0;
}

const char* writeResult(Pi5Period::Write w) {
    switch (w) {
    case Pi5Period::WRITE_OK: return "done";
    case Pi5Period::WRITE_RANGE: return "out of range";
    case Pi5Period::WRITE_NOT_STOPPED: return "the output did not stop";
    case Pi5Period::WRITE_NO_PICTURE: return "no picture lines in 50 ms";
    case Pi5Period::WRITE_NO_RESTART: return "the line number did not restart in 100 ms";
    default: return "changed by something else";
    }
}
#endif

} // namespace

// X68000 を動かす前 (コア 1 を起動する前、SetupVsyncLock() の前) に呼ぶ。切り替えられるかを確かめ、HDMI の今の周期を測る
void CKernel::SetupHdmiRate() {
    if (m_Settings.hdmiRate == 0 || m_HdmiRate.setup) return;
    m_HdmiRate.setup = true;
    // HDMI に出している大きさ: GPU に拡大させていれば表示の大きさ、そうでなければフレームバッファの大きさ。
    // cmdline.txt の width= / height= でフレームバッファの大きさを決めているときは、HDMI のモードの大きさが分からない
    // (違う大きさの timings を頼むと、解像度まで変わる) ので切り替えない
    if (m_Options.GetWidth() != 0 || m_Options.GetHeight() != 0) {
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "hdmi_rate: width= / height= in cmdline.txt set the framebuffer size; not switching the HDMI frame rate");
        return;
    }
    m_HdmiRate.width = m_GpuScaleNote == GpuScaleOn ? m_GpuDisplayW : m_Screen.GetWidth();
    m_HdmiRate.height = m_GpuScaleNote == GpuScaleOn ? m_GpuDisplayH : m_Screen.GetHeight();
    platform::HdmiTimings base;
    if (!platform::hdmiBaseTimings(m_HdmiRate.width, m_HdmiRate.height, base)) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the display is %ux%u; only 1920x1080 and 1280x720 are supported",
                       m_HdmiRate.width, m_HdmiRate.height);
        return;
    }
    // 口の ID (HDMI0 は 2、HDMI1 は 7)。画面が 2 つあるときは切り替えない (vsync_lock も合わせない)
    if (CBcmFrameBuffer::GetNumDisplays() > 1) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: more than one display; not switching the HDMI frame rate");
        return;
    }
    CBcmPropertyTags tags;
    TagTwoWords id;
    fillTag(id.Tag, kTagGetDisplayId, 8, 4);
    id.a = 0; // 画面の番号
    id.b = 0;
    if (tags.GetTags(&id, sizeof id) && (id.Tag.nValueLength & kResponse) != 0) {
        if (id.a != 2 && id.a != 7) {
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the display (ID %u) is not HDMI; not switching", id.a);
            return;
        }
        m_HdmiRate.display = (u8)id.a;
    } else {
#if RASPPI >= 5
        // 口が分からないまま、HDMI のレジスタを読まない
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the display port is not known; not switching the HDMI frame rate");
        return;
#endif
        m_HdmiRate.display = 2; // 古いファームウェア: HDMI とみる (違っていれば、切り替えたあとに測って失敗になる)
    }
#if RASPPI <= 4
    // config.txt の hdmi_timings / hdmi_cvt (hdmi_mode=87) で起動していると、ファームウェアは timings を受け取っても
    // 何も変えない。ファームウェアの設定を gencmd (メールボックスの 0x00030080) で読んで、先に知らせる
    {
        static struct PACKED {
            TPropertyTag Tag;
            u32 nCode;
            char Text[1024];
        } cmd;
        memset(&cmd, 0, sizeof cmd);
        fillTag(cmd.Tag, kTagGencmd, sizeof cmd - sizeof cmd.Tag, 0);
        strcpy(cmd.Text, "get_config int");
        if (tags.GetTags(&cmd, sizeof cmd) && (cmd.Tag.nValueLength & kResponse) != 0 && cmd.nCode == 0) {
            cmd.Text[sizeof cmd.Text - 1] = 0;
            if (platform::hdmiConfigHasCustomMode(cmd.Text)) {
                m_Logger.Write(FromHdmiRate, LogWarning,
                               "hdmi_rate: config.txt has hdmi_mode=87 (hdmi_timings or hdmi_cvt); the firmware cannot switch from "
                               "that mode. Remove hdmi_group, hdmi_mode and hdmi_timings from config.txt to use hdmi_rate=auto");
                return;
            }
        }
    }
#endif
#if RASPPI >= 5
    // Pi 5: 起動時の設定と周期を組で覚えるので、ここで測り直し (pix68k_vsync_measure= で測った値は使わない)、
    // 測ったあとに、設定が測る前と同じことを確かめる (下)
    const unsigned port = m_HdmiRate.display == 7 ? 1 : 0;
    if (!OpenHdmiPi5()) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: cannot change the HDMI%u frame rate on this board; not switching", port);
        return;
    }
    m_Vsync.reg = 0;
#endif
    if (m_Vsync.reg == 0) MeasureVsync(32, false);
#if RASPPI >= 5
    // 測っている間に設定がほかから変えられた (測れなかったときも見る): 測った周期は使わない
    // (SetupVsyncLock() も合わせない)
    if (!s_Pi5.kept()) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the HDMI%u setting changed while measuring; not switching", port);
        m_HdmiRate.state.lose();
        m_Vsync.reg = 0;
        return;
    }
#endif
    if (m_Vsync.reg == 0) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: HDMI frame rate not measured; not switching");
        return;
    }
#if RASPPI >= 5
    // Pi 5: 画面を出している HDMI (口の ID 2 が HDMI0、7 が HDMI1。MeasureVsync() が測ったのも同じ口) の今の周期を覚える
    if (m_Vsync.channel != port) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: measured display channel %u, but the display is HDMI%u; not switching",
                       m_Vsync.channel, port);
        return;
    }
    s_Pi5.setBase(platform::hdmiSnapPeriodNs(m_Vsync.periodNs));
    if (!s_Pi5.inRange(s_Pi5.baseNs())) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: unexpected HDMI%u setting at boot; not switching", port);
        return;
    }
    // 1 フレームの画素の数 (音の時計を合わせるのに使う)。分からなければ 0 で、音の時計は変えない
    // Circle の HDMI の音は HDMI0 にだけ出るので、音の時計を合わせるのは画面が HDMI0 のときだけ
    m_HdmiRate.totalPixels = port == 0 ? s_Pi5.totalPixels() : 0;
    if (port == 0 && m_HdmiRate.totalPixels == 0)
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the size of the HDMI frame is not known; not adjusting the HDMI audio clock");
#endif
    m_HdmiRate.state.start();
    m_Logger.Write(FromHdmiRate, LogNotice,
                   "hdmi_rate: auto; switches the HDMI frame rate (%ux%u, display ID %u) to the X68000 screen mode (%u.%02u to %u.%02u Hz)",
                   m_HdmiRate.width, m_HdmiRate.height, m_HdmiRate.display,
                   1000000000u / platform::kHdmiRateMaxFrameNs,
                   (unsigned)(100000000000ull / platform::kHdmiRateMaxFrameNs % 100),
                   1000000000u / platform::kHdmiRateMinFrameNs,
                   (unsigned)(100000000000ull / platform::kHdmiRateMinFrameNs % 100));
}

#if RASPPI <= 3
// HDMI のピクセルクロック (Hz) を、PLLH のレジスタから読む (Pi 2 / Pi 3)。読めなければ 0。
// 水晶 x (NDIV + FRAC / 2^20) / PDIV を、PLLH_PIX の分周と、固定の 10 で割る。
//
// この関数は次の 2 つをもとに、pix68k 向けに書き換えたもの (2026 年):
//   Circle の lib/sound/hdmisoundbasedevice.cpp の CHDMISoundBaseDevice::GetPixelClockRate()
//     Copyright (C) 2021-2024  R. Stange <rsta2@o2online.de>
//     GPL version 3 or (at your option) any later version
//   Linux の drivers/clk/bcm/clk-bcm2835.c の bcm2835_pll_get_rate()、bcm2835_pll_rate_from_divisors()、
//   bcm2835_pll_divider_get_rate()
//     Copyright (C) 2010,2015 Broadcom
//     Copyright (C) 2012 Stephen Warren
//     SPDX-License-Identifier: GPL-2.0+
// Circle と違い、PLLH_PIX の分周も読む (Circle は 1 と決めている)
u32 CKernel::ReadPixelClockHz() {
    constexpr uintptr kCm = ARM_IO_BASE + 0x101000;
    const u64 osc = CMachineInfo::Get()->GetGPIOClockSourceRate(GPIOClockSourceOscillator);
    if (osc == 0) return 0;
    const u32 ctrl = read32(kCm + 0x1960);         // A2W_PLLH_CTRL
    u32 fdiv = read32(kCm + 0x1A60) & 0xfffff;     // A2W_PLLH_FRAC (20 ビット)
    u32 ndiv = ctrl & 0x3ff;
    const u32 pdiv = (ctrl & 0x7000) >> 12;
    if (read32(kCm + 0x1074) & (1u << 11)) {       // A2W_PLLH_ANA1 の FB_PREDIV
        ndiv *= 2;
        fdiv *= 2;
    }
    if (pdiv == 0) return 0;
    const u64 rate = (osc * (((u64)ndiv << 20) + fdiv) / pdiv) >> 20;
    u32 pix = read32(kCm + 0x1560) & 0xff;         // A2W_PLLH_PIX の分周 (8 ビット。0 は 256)
    if (pix == 0) pix = 256;
    return (u32)(rate / pix / 10);
}

// Pi 2 / Pi 3: HDMI から音を出しているとき、音の時計 (モニタが音のクロックを作り直すのに使う CTS) を、切り替えたあとの実際の
// ピクセルクロックに合わせる。t は頼んだ timings、rateOk は頼んだ周期になったのを測って確かめたか。
// 書いた CTS を返す (書かなければ 0。ログに使う)。
// Circle の CHDMISoundBaseDevice は、動かし始めたときのピクセルクロックから CTS = ピクセルクロック x N / (128 x 48000)、
// N = 128 x 48000 / 1000 (CTS はピクセルクロックの kHz の値になる) を 1 回だけ書く。切り替えを頼んだあとは、周期が測れたかや
// 頼んだ周期になったかによらず、レジスタから読んだ実際のピクセルクロックで書き直す (読めなければ触らない)。
// Pi 4 は実際のクロックと関係のない値 (BVB のクロック) で書いていて、切り替えても変わらないので触らない。
//
// CTS の式と書く番地は、Circle の lib/sound/hdmisoundbasedevice.cpp の CHDMISoundBaseDevice::RunHDMI() をもとにしている (2026 年):
//   Copyright (C) 2021-2024  R. Stange <rsta2@o2online.de>
//   GPL version 3 or (at your option) any later version
u32 CKernel::SyncHdmiAudio(const platform::HdmiTimings& t, bool rateOk) {
    u32 cts = 0;
    const u32 hz = ReadPixelClockHz();
    if (hz == 0 && rateOk) { // 読めなかったが、頼んだ周期になったのは測って確かめた: 頼んだクロックを使う
        cts = t.clockKHz;
        write32(ARM_HDMI_BASE + 0xAC, cts);
        write32(ARM_HDMI_BASE + 0xB0, cts);
    }
    if (hz != 0) {
        cts = hz / 1000; // Circle と同じく切り捨てる
        // 頼んだ周期になったのを測って確かめたのに、読んだクロックが頼んだクロックと 1% より違えば、読み方が
        // このファームウェアに合っていない: 頼んだクロックを使う
        if (rateOk && (cts > t.clockKHz + t.clockKHz / 100 || cts + t.clockKHz / 100 < t.clockKHz)) {
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the pixel clock read from the hardware is %u kHz, not %u kHz; using %u kHz for the audio CTS",
                           cts, t.clockKHz, t.clockKHz);
            cts = t.clockKHz;
        }
        write32(ARM_HDMI_BASE + 0xAC, cts); // HDMI_CTS_0
        write32(ARM_HDMI_BASE + 0xB0, cts); // HDMI_CTS_1
    }
    return cts;
}
#endif

// HDMI の周期を切り替える前に呼ぶ: 写すコアがフレームを写し終えるのを待ち、ReleaseScreen() までフレームバッファに
// 書かせず、m_Vsync も読ませない (ShowFrame() を参照。1 フレームを写すのは、窓を待つ時間を入れても 1 周期ほど)
void CKernel::HoldScreen() {
    __atomic_store_n(&m_ScreenHold, true, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&m_ScreenBusy, __ATOMIC_SEQ_CST)) {}
}

void CKernel::ReleaseScreen() { __atomic_store_n(&m_ScreenHold, false, __ATOMIC_SEQ_CST); }

// 主ループが呼ぶ (now は CTimer::GetClockTicks64()。paused は X68000 を止めている間)
void CKernel::PollHdmiRate(u64 now, bool paused) {
    if (m_pEmulator == nullptr) return;
#if RASPPI >= 5
    // 設定がほかから変えられた (HDMI を抜き差ししたときのファームウェアなど)。
    // hdmi_rate も vsync_lock も再起動までやめる (StopHdmiRatePi5())。
    // 変えられていなければ、音の時計だけを合わせる (ふつうに書くのは、音を動かし始めたあとの最初の 1 回)。
    // 失敗が続いて切り替えるのをやめたあとも、見張りと音の時計は続ける (platform::hdmi_pi5::watch())
    if (!platform::hdmi_pi5::watch(s_Pi5Registers, m_HdmiRate.state, s_Pi5, m_SoundIsHdmi ? m_HdmiRate.totalPixels : 0)) {
        StopHdmiRatePi5();
        return;
    }
#endif
    if (!m_HdmiRate.state.switching()) return;
    // 止めていた時間と、主ループが長く戻らなかった時間 (ゲームパッドからのリセットのように、主ループの 1 周の中で止めて
    // ディスクを書き戻して動かし始めることがある) は、画面モードが落ち着いた時間に数えない
    const bool stalled = m_HdmiRate.lastPoll != 0 && now - m_HdmiRate.lastPoll > kStallUs;
    m_HdmiRate.lastPoll = now;
    if (paused) {
        m_HdmiRate.wasPaused = true;
        return;
    }
    if (m_HdmiRate.wasPaused || stalled) {
        m_HdmiRate.wasPaused = false;
        m_HdmiRate.decider.restart();
    }
    if (!m_pEmulator->vsyncChangeDone()) return; // 前に頼んだ分をコア 1 がまだ受け取っていない
    if (m_HdmiRate.relock) { // 切り替えずにやめたとき: 合わせるのをやめさせた分を戻す
        m_HdmiRate.relock = false;
        if (m_Settings.vsyncLock != 0) RelockVsync();
        return;
    }
    const u32 frameNs = m_pEmulator->x68kFramePeriodNs();
    platform::HdmiTimings t;
    const auto step = m_HdmiRate.decider.step(now, frameNs, m_Vsync.reg != 0 ? m_Vsync.periodNs : 0, [this, &t](u32 ns) {
        if (!platform::hdmiTimingsForPeriod(m_HdmiRate.width, m_HdmiRate.height, ns, t)) return false;
#if RASPPI >= 5
        return s_Pi5.inRange(t.periodNs()); // 作れる周期の範囲は、起動したときのモードで変わる
#else
        return true;
#endif
    });
#if RASPPI >= 5
    // 合わせられない画面モードでは、今の周期のままにする。失敗には数えない。同じ周期では 1 回だけログに出す
    if (step == platform::HdmiRateDecider::Step::REFUSED)
        m_Logger.Write(FromHdmiRate, LogNotice,
                       "hdmi_rate: X68000 frame %u.%03u us is out of the range of the HDMI output; keeping the HDMI frame rate in this screen mode",
                       frameNs / 1000, frameNs % 1000);
#endif
    if (step != platform::HdmiRateDecider::Step::SWITCH) return;
    HdmiSwitch r = HdmiSwitch::FAILED;
    WhileComposerPresents([this, &t, frameNs, &r] { r = SwitchHdmiRate(t, frameNs); });
    const u64 after = CTimer::GetClockTicks64();
    m_HdmiRate.lastPoll = after; // 切り替えにかかった時間は、主ループが戻らなかった時間に数えない
    if (r == HdmiSwitch::RETRY) {
        m_HdmiRate.decider.retryLater(after);
        return;
    }
    m_HdmiRate.decider.switched(after, r == HdmiSwitch::OK);
    if (m_HdmiRate.state.switching() && m_HdmiRate.decider.gaveUp()) {
        m_HdmiRate.state.giveUp();
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: %u switches failed in a row; not switching any more",
                       platform::HdmiRateDecider::kMaxFailures);
    }
}

// HDMI の周期を変える (手順の 2)。頼めたら true (周期が変わったかは、呼んだ側が測り直して確かめる)。
// screenOk は、フレームバッファが前と同じ番地と 1 行のバイト数で、画面の分の大きさで使えるか
// (false なら、呼んだ側は画面を書き換えるのを再起動までやめる)
// Pi 5 は、この代わりに s_Pi5.change() を使う (SwitchHdmiRate())
#if RASPPI <= 4
bool CKernel::ApplyHdmiTimings(const platform::HdmiTimings& t, bool& screenOk) {
    CBcmPropertyTags tags;
    TagHdmiTiming req;
    fillTag(req.Tag, kTagHdmiTiming, sizeof req.Timing, sizeof req.Timing);
    if (!platform::hdmiPackTimingRequest(t, m_HdmiRate.display, req.Timing)) {
        screenOk = true; // 何も送っていないので、フレームバッファは前のまま
        return false;
    }
    // この頼みの返事には、応えたことを示すビットが立たない (Pi 4 で、切り替わったときも立たなかった) ので、
    // 通ったかはここでは分からない
    const bool setOk = tags.GetTags(&req, sizeof req);
    if (!setOk) m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the firmware refused the timing request");
    // 頼みが通っていなくても、レイヤーが外れていないとは言えないので、Allocate buffer は必ず送る
    CBcmFrameBuffer* fb = m_Screen.GetFrameBuffer();
    bool allocOk = false;
    u32 gotBuffer = 0, gotSize = 0;
    for (unsigned i = 0; i < kAllocateTries && !allocOk; i++) {
        TagTwoWords alloc;
        fillTag(alloc.Tag, kTagAllocateBuffer, 8, 4);
        alloc.a = 16; // 番地のそろえ方 (ファームウェアは前と同じ番地を返す)
        alloc.b = 0;
        allocOk = tags.GetTags(&alloc, sizeof alloc) && (alloc.Tag.nValueLength & kResponse) != 0 && alloc.a != 0;
        gotBuffer = alloc.a & 0x3fffffffu;
        gotSize = alloc.b;
    }
    TagTwoWords pitch;
    bool pitchOk = false;
    for (unsigned i = 0; i < kAllocateTries && !pitchOk; i++) {
        fillTag(pitch.Tag, kTagGetPitch, 4, 0);
        pitch.a = pitch.b = 0;
        pitchOk = tags.GetTags(&pitch, sizeof pitch - 4) && (pitch.Tag.nValueLength & kResponse) != 0;
    }
    // 番地と 1 行のバイト数が前と同じで、大きさが画面の分だけあればよい (大きさは、そろえ方で端数が変わりうるので、
    // Circle が画面を作ったときの値と同じとは限らない)
    screenOk = allocOk && pitchOk && gotBuffer == fb->GetBuffer() && pitch.a == fb->GetPitch() &&
               gotSize >= fb->GetPitch() * m_Screen.GetHeight();
    if (!allocOk)
        m_Logger.Write(FromHdmiRate, LogError, "hdmi_rate: the firmware did not give the framebuffer back");
    else if (!screenOk)
        m_Logger.Write(FromHdmiRate, LogError, "hdmi_rate: the framebuffer changed from %08X (%u bytes, pitch %u) to %08X (%u bytes, pitch %u)",
                       fb->GetBuffer(), fb->GetSize(), fb->GetPitch(), gotBuffer, gotSize, pitchOk ? pitch.a : 0);
    return setOk;
}
#endif

// 切り替えたあとに、周期を測り直す。測れなければ m_Vsync.reg は 0 のまま (vsync_lock は合わせない)。wantNs と違うか、測れなければ、
// 長めにもう 1 度測る (12 フレームでは、端の境目が割り込みで 40us 遅れると 200ppm ずれる)
void CKernel::MeasureAfterSwitch(u32 wantNs) {
    m_Vsync.reg = 0;
    MeasureVsync(kMeasureFrames, false);
    if (m_Vsync.reg == 0 || !platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm)) {
        m_Vsync.reg = 0;
        MeasureVsync(kMeasureAgainFrames, false);
    }
}

CKernel::HdmiSwitch CKernel::SwitchHdmiRate(const platform::HdmiTimings& t, u32 frameNs) {
    const u64 t0 = CTimer::GetClockTicks64();
    const u32 wantNs = t.periodNs();
    // 頼んだ周期と、そのために設定したピクセルクロック (書く前にやめたなら 0)
    const auto logAsked = [this, frameNs, wantNs](u32 clockKHz) {
        CString clock;
        if (clockKHz != 0) clock.Format("pixel clock %u kHz", clockKHz);
        else clock = "the pixel clock was not changed";
        m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: X68000 frame %u.%03u us; asked for an HDMI frame of %u.%03u us (%s)",
                       frameNs / 1000, frameNs % 1000, wantNs / 1000, wantNs % 1000, (const char*)clock);
    };
    // 1. 合わせるのをやめさせる
    const bool wasLocking = m_pEmulator->vsyncHdmiPeriodNs() != 0;
    if (wasLocking) {
        m_pEmulator->requestVsyncChange(0, 0, 0, 0);
        const u64 limit = CTimer::GetClockTicks64() + (u64)kAckTimeoutMs * 1000;
        while (!m_pEmulator->vsyncChangeDone() && CTimer::GetClockTicks64() < limit) {}
        if (!m_pEmulator->vsyncChangeDone()) {
            // コア 1 がフレームを終えていない。切り替えずに戻る。頼んだ分 (合わせない) をコア 1 が受け取ったら、
            // PollHdmiRate() が合わせ直させ、そのあとでもう 1 度試す
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: core 1 did not answer; trying again later");
            m_HdmiRate.relock = true;
            return HdmiSwitch::RETRY;
        }
        CancelVsyncLog();
    }
    // ここから切り替え終えるまで、写すコアにフレームバッファを書かせず、m_Vsync も読ませない
    HoldScreen();
    // 頼む直前に、画面モードが変わっていないか確かめる (変わっていたら、落ち着くのを待ち直す)
    if (m_pEmulator->x68kFramePeriodNs() != frameNs) {
        ReleaseScreen();
        if (wasLocking && m_Settings.vsyncLock != 0) RelockVsync();
        return HdmiSwitch::RETRY;
    }
    // 2. timings を頼み、フレームバッファのレイヤーを戻す
    u32 cts = 0; // 書き直した HDMI の CTS (Pi 2 / Pi 3 で HDMI の音のときだけ。ログ用)
    const u64 t1 = CTimer::GetClockTicks64();
#if RASPPI >= 5
    // Pi 5: 書いて、測って (手順の 3) 確かめる。頼んだ周期になっていなければ、起動時の設定に戻して、また測る
    u64 t2 = 0;
    const bool screenOk = true; // フレームバッファには触らない
    const Pi5Period::Result result = s_Pi5.change(wantNs, [this, &t2](u32 ns) {
        if (t2 == 0) t2 = CTimer::GetClockTicks64();
        SyncHdmiAudioPi5(); // 音の時計は、測る前に、書いたクロックに合わせる
        MeasureAfterSwitch(ns);
        return m_Vsync.reg != 0 ? m_Vsync.periodNs : 0;
    });
    // 設定がほかから変えられた: 測った周期は使わず、合わせ直さずに終わる
    if (result == Pi5Period::CHANGED) {
        logAsked(s_Pi5.wroteClockKHz());
        StopHdmiRatePi5();
        ReleaseScreen();
        return HdmiSwitch::FAILED;
    }
    const bool sent = result == Pi5Period::SWITCHED;
    if (!sent) {
        // 手順の失敗と、周期が合わなかったことは、分けて出す
        const auto report = [this](const char* what, Pi5Period::Write w, u32 gotNs, u32 ns) {
            if (w != Pi5Period::WRITE_OK)
                m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: %s the pixel clock did not finish: %s", what, writeResult(w));
            if (gotNs == 0)
                m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the HDMI frame rate was not measured after %s the pixel clock", what);
            else if (!platform::hdmiPeriodWithin(gotNs, ns, platform::kHdmiSwitchedPpm))
                m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the HDMI was at %u.%03u us after %s the pixel clock, not %u.%03u us",
                               gotNs / 1000, gotNs % 1000, what, ns / 1000, ns % 1000);
            else if (w != Pi5Period::WRITE_OK)
                m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the HDMI was at the right frame rate all the same (%u.%03u us)",
                               gotNs / 1000, gotNs % 1000);
        };
        report("changing", s_Pi5.firstWrite(), s_Pi5.firstNs(), wantNs);
        SyncHdmiAudioPi5(); // 戻せなかったときは、測った周期に合わせる
        const u32 now = s_Pi5.periodNs();
        if (result == Pi5Period::RESTORED)
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: restored the HDMI setting of the boot (measured %u.%03u us)",
                           s_Pi5.measuredNs() / 1000, s_Pi5.measuredNs() % 1000);
        else {
            report("restoring", s_Pi5.lastWrite(), s_Pi5.measuredNs(), s_Pi5.baseNs());
            m_Logger.Write(FromHdmiRate, LogWarning,
                           s_Pi5.measuredNs() != 0
                               ? "hdmi_rate: could not restore the HDMI setting of the boot; the HDMI audio clock follows the measured %u.%03u us"
                               : "hdmi_rate: could not restore the HDMI setting of the boot; the HDMI audio clock is left at the last pixel "
                                 "clock written (%u.%03u us)",
                           now / 1000, now % 1000);
        }
    }
#else
    bool screenOk = false;
    const bool sent = ApplyHdmiTimings(t, screenOk);
    const u64 t2 = CTimer::GetClockTicks64();
    MeasureAfterSwitch(wantNs); // 3. 測り直す
#endif
    const bool measured = m_Vsync.reg != 0;
    const bool rateOk = sent && measured && platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm);
#if RASPPI <= 3
    // 4. HDMI の音の時計。周期が測れたかや頼んだ周期になったかによらず合わせる
    if (m_SoundIsHdmi) cts = SyncHdmiAudio(t, rateOk);
#endif
#if RASPPI >= 5
    logAsked(s_Pi5.wroteClockKHz());
#else
    logAsked(t.clockKHz); // ファームウェアに頼んだ値
#endif
    if (!screenOk) {
        // フレームバッファが戻らなかった: 前の番地に書かせないよう、写すコアは止めたままにして、もう切り替えない
        // (画面は映らないか、止まったままになる。X68000 は動き続ける)
        m_HdmiRate.state.giveUp();
        m_HdmiRate.failures++;
        m_Logger.Write(FromHdmiRate, LogError, "hdmi_rate: the screen is not updated any more; reboot to get it back");
        return HdmiSwitch::FAILED;
    }
    ReleaseScreen();
    // 5. vsync_lock=on なら合わせ直す (起動時と同じ条件。SetupVsyncLock())
    if (m_Settings.vsyncLock != 0) RelockVsync();
    const u64 t3 = CTimer::GetClockTicks64();
    if (rateOk) {
        m_HdmiRate.switches++;
        if (cts != 0)
            m_Logger.Write(FromHdmiRate, LogNotice,
                           "hdmi_rate: switched in %u ms (HDMI setting %u ms; audio CTS %u); %u switch(es) since boot",
                           (unsigned)((t3 - t0) / 1000), (unsigned)((t2 - t1) / 1000), cts, m_HdmiRate.switches);
        else
            m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: switched in %u ms (HDMI setting %u ms); %u switch(es) since boot",
                           (unsigned)((t3 - t0) / 1000), (unsigned)((t2 - t1) / 1000), m_HdmiRate.switches);
    } else {
        m_HdmiRate.failures++;
#if RASPPI >= 5
        // 理由は上で出した。戻した周期が、頼んだ周期と同じこともある
        if (measured && platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm))
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the switch did not finish; not trying again until the screen mode changes");
        else
#endif
        if (measured)
            m_Logger.Write(FromHdmiRate, LogWarning,
                           "hdmi_rate: the HDMI is at %u.%03u us, not %u.%03u us; not trying again until the screen mode changes",
                           m_Vsync.periodNs / 1000, m_Vsync.periodNs % 1000, wantNs / 1000, wantNs % 1000);
        else
            m_Logger.Write(FromHdmiRate, LogWarning,
                           "hdmi_rate: HDMI frame rate not measured after switching; not trying again until the screen mode changes");
    }
    return rateOk ? HdmiSwitch::OK : HdmiSwitch::FAILED;
}

#if RASPPI >= 5
// ---- Pi 5 の HDMI0 (レジスタの番地と、書く順番は hdmi_period_pi5.h) ----
// 起動時の HDMI の設定を覚える (SetupHdmiRate() が、周期を測る前に 1 回呼ぶ)。画面を出している口は m_HdmiRate.display
// (2 が HDMI0、7 が HDMI1)。設定は変えない。この基板か、この設定では切り替えられないなら false
bool CKernel::OpenHdmiPi5() {
    switch (s_Pi5.open(m_HdmiRate.display, chipOk(), m_HdmiRate.width, m_HdmiRate.height)) {
    case Pi5Period::OPEN_OK: return true;
    case Pi5Period::OPEN_CHIP:
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: this revision of the BCM2712 (%02X) is not supported",
                       (unsigned)CMachineInfo::Get()->GetSoCStepping());
        return false;
    case Pi5Period::OPEN_SETTING:
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "hdmi_rate: the firmware set up the HDMI in an unknown way (%08X %08X %08X %08X %08X %08X, %u pixels)",
                       read32(platform::hdmi_pi5::kRun), s_Pi5.boot(0), s_Pi5.boot(1), s_Pi5.boot(5), s_Pi5.boot(6), s_Pi5.boot(12),
                       read32(platform::hdmi_pi5::kFramePixels));
        return false;
    default:
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: only HDMI0 is supported on Raspberry Pi 5");
        return false;
    }
}

// 口 port (0 が HDMI0、1 が HDMI1) に、画面のどの行を出しているか。0 から絵の高さまで (1080p なら 0〜1080)。
// 絵の行をすべて出し終えてから次のフレームが始まるまでは、絵の高さのまま止まり、次のフレームで 0 に戻る。
// 読めなければ -1 (読む側は 0 とみるので、周期が測れず、hdmi_rate も vsync_lock も使わない)。何も書かない。
// コア 0〜2 が続けて何度も呼ぶので、待たずにすぐ返すこと。
// 画面の周期は、CKernel::MeasureVsync() がこの行の番号の戻る間隔から測る
int ScanLinePi5(unsigned port) { return platform::hdmi_pi5::scanLine(s_Pi5Registers, port, chipOk()); }

// HDMI0 から音を出しているとき、音の時計 (モニタが音のクロックを作り直すのに使う値) を、今のピクセルクロックに合わせる。
// 今のピクセルクロックは、1 フレームの画素の数 m_HdmiRate.totalPixels と周期 s_Pi5.periodNs() から決まる
// (platform::hdmi_pi5::syncAudio())。音を出していない (m_SoundIsHdmi が false か、まだ動かし始めていない) とき、
// 画素の数が 0 のとき、もう合わせてあるときは、何もしない。周期を変えた直後に呼ばれる (主ループの毎回の分は
// platform::hdmi_pi5::watch())
void CKernel::SyncHdmiAudioPi5() { SyncHdmiAudioPi5(m_HdmiRate.totalPixels, s_Pi5.periodNs()); }
void CKernel::SyncHdmiAudioPi5(u32 totalPixels, u32 periodNs) {
    if (m_SoundIsHdmi) platform::hdmi_pi5::syncAudio(s_Pi5Registers, totalPixels, periodNs);
}

// Pi 5: HDMI の設定がほかから変えられたときの後始末。HDMI を抜き差ししたときのファームウェアなどで起きうるが、何がどの順に
// 変わるかは分かっていないので、変えた側の設定を残し、安全な側に倒す:
//   - HDMI の設定にはもう書かない。hdmi_rate は再起動までやめる (HdmiRateState::lose())。切り替えの途中で止めたタイミングが止まったままの
//     ときだけ、動かす桁を戻す (s_Pi5.follow())
//   - vsync_lock も再起動までやめさせる (Emulator::stopVsyncLock()。コア 1 の応えを待たずに、写すコアは窓を待たなくなり、
//     コア 1 は合わせなくなる)。測り直しも合わせ直しもしない
//   - 音の時計は、いまの設定の周期に合わせる。周期が分からなければ触らず、そのことをログに出す
void CKernel::StopHdmiRatePi5() {
    if (m_HdmiRate.state.settingLost()) return;
    m_HdmiRate.state.lose();
    m_HdmiRate.relock = false;
    if (m_pEmulator != nullptr) m_pEmulator->stopVsyncLock();
    CancelVsyncLog(); // 頼んである 10 秒ごとのログは出さない
    m_Logger.Write(FromHdmiRate, LogWarning,
                   "hdmi_rate: the HDMI setting was changed by something else; hdmi_rate and vsync_lock are off until the next boot");
    const Pi5Period::Current now = s_Pi5.follow();
    if (now.periodNs == 0) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the new HDMI frame rate is not known; not adjusting the HDMI audio clock");
        return;
    }
    SyncHdmiAudioPi5(now.totalPixels, now.periodNs);
    m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: the HDMI is now at %u.%03u us (%u pixels per frame)%s", now.periodNs / 1000,
                   now.periodNs % 1000, now.totalPixels, m_SoundIsHdmi ? "; the HDMI audio clock follows it" : "");
}
#endif

// m_Vsync をコア 1 に渡して、vsync_lock を合わせ直させる (合わせられなければ、合わせないまま)
void CKernel::RelockVsync() {
    if (m_Vsync.reg == 0) return;
    if (m_Vsync.window.endLine != m_Vsync.maxLine) {
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "vsync_lock: the display stays at the last line for only %u us per frame; not locking to the vsync",
                       m_Vsync.idleNs / 1000);
        return;
    }
    m_pEmulator->requestVsyncChange(m_Vsync.periodNs, m_Vsync.reg, m_Vsync.maxLine, m_Vsync.lineNs);
}

#else

void CKernel::SetupHdmiRate() {
    if (m_Settings.hdmiRate == 0 || m_HdmiRate.setup) return;
    m_HdmiRate.setup = true;
    m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: only on Raspberry Pi 2 and later; ignored");
}

void CKernel::PollHdmiRate(u64, bool) {}

#endif
