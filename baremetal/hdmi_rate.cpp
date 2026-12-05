// HDMI の周期を、動いている最中に X68000 の画面モードの周期に切り替える (pix68k.cfg の hdmi_rate=auto。Pi 2〜5、#504、#503)。
// 計算と、いつ切り替えるかの判定は platform/hdmi_rate.h。ここはファームウェアに頼む部分と、vsync_lock の合わせ直し。
//
// 切り替えの手順 (SwitchHdmiRate()。コア 0 の主ループ。画面を写す役は合成するコアに任せてある):
//   1. vsync_lock で合わせていれば、コア 1 に合わせるのをやめさせる。写すコアがフレームを写し終えるのを待ち、
//      切り替え終えるまでフレームバッファに書かせず、m_Vsync も読ませない (HoldScreen()。その間のフレームは出ない)
//   2. メールボックスの Set timing (0x00048017) で、解像度はそのままピクセルクロックだけを変えた timings を頼む
//      (Pi 4 で 150〜210ms。その間コア 0 は止まる)。ファームウェアがフレームバッファのレイヤーを外すので、続けて
//      Allocate buffer (0x00040001) を送って戻す (番地も 1 行のバイト数も変わらない。中身も残る)
//      Pi 5 (#503) はファームウェアが config.txt の hdmi_timings を読まないので、Set timing は使わず、HDMI の PLL の
//      レジスタ (RM_OFFSET) を書き換える (1 回の書き込みで済み、フレームバッファはそのまま。Linux の vc6_hdmi_phy_init() が
//      ピクセルクロックで変えるのは、この値と VCO の分周 (148.5MHz と同じ 7 のまま使える範囲だけ切り替える) だけ)。
//      HDMI の音の CTS も新しいピクセルクロックの値に書き直す。測り直して頼んだ周期になっていなければ、RM_OFFSET と
//      CTS を起動時の値に戻す
//   3. HVS で周期を測り直す (0.2 秒)。頼んだ周期になっていなければ失敗 (ファームウェアがタグを知らないと、何も変わらない)
//   4. Pi 2 / Pi 3 で HDMI から音を出していれば、HDMI の CTS (音のクロックをモニタが作り直すための値) を、
//      PLLH のレジスタから読んだ実際のピクセルクロックに合わせて書き直す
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

static const char FromHdmiRate[] = "x68k";

#if RASPPI >= 2

namespace {

#if RASPPI >= 5
// Pi 5 (#503): HDMI0 / HDMI1 の PLL の RM_OFFSET (Linux の bcm2712.dtsi の hdmi0 / hdmi1 の "rm" + 0x18)。bit 31 は
// 「この値だけを使う」。音の CRP_CFG (bit 24 が「CTS をレジスタの値にする」)、CTS_0、CTS_1 は "hdmi" + 0xd0、0xd4、0xd8
// (Circle の lib/sound/hdmisoundbasedevice.cpp の Pi 5 の番地)
constexpr uintptr kRmOffsetReg[2] = {0x107c702018UL, 0x107c707018UL};
constexpr uintptr kHdmiBase[2] = {0x107c701400UL, 0x107c706400UL};
// ピクセルバルブ 0 / 1 (HDMI0 / HDMI1 のタイミングを作る。Linux の vc4_regs.h の PV_HORZA など)
constexpr uintptr kPvBase[2] = {0x107c410000UL, 0x107c411000UL};
constexpr unsigned kPvHorzA = 0x0c, kPvHorzB = 0x10, kPvVertA = 0x14, kPvVertB = 0x18;
constexpr u32 kHdmiSoundRate = 48000; // pix68k が HDMI に出す音 (StartSound())
constexpr u32 kRmOffsetOnly = 0x80000000u;
constexpr unsigned kCrpCfg = 0xd0, kCts0 = 0xd4, kCts1 = 0xd8;
constexpr u32 kCrpExternalCts = 1u << 24;
#else
constexpr u32 kTagAllocateBuffer = 0x00040001;
constexpr u32 kTagGetPitch = 0x00040008;
constexpr u32 kTagSetTiming = 0x00048017;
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
struct PACKED TagSetTiming {
    TPropertyTag Tag;
    u8 Timing[platform::kHdmiSetTimingSize];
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
        m_HdmiRate.display = 2; // 古いファームウェア: HDMI とみる (違っていれば、切り替えたあとに測って失敗になる)
    }
#if RASPPI <= 4
    // config.txt の hdmi_timings / hdmi_cvt (hdmi_mode=87) で起動していると、ファームウェアは Set timing を受け取っても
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
    // Pi 5: 起動時の周期と RM_OFFSET を組で覚えるので、ここで測り直し (pix68k_vsync_measure= で測った値は使わない)、
    // 測る前とあとで RM_OFFSET が同じことを確かめる (下)
    const unsigned port = m_HdmiRate.display == 7 ? 1 : 0;
    const u32 rmBefore = read32(kRmOffsetReg[port]);
    m_Vsync.reg = 0;
#endif
    if (m_Vsync.reg == 0) MeasureVsync(32, false);
#if RASPPI >= 5
    // 測っている間にファームウェアが PLL を設定し直した (測れなかったときも見る): 測った周期は使わない
    // (SetupVsyncLock() も合わせない)
    const u32 rm = read32(kRmOffsetReg[port]);
    if (rm != rmBefore) {
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "hdmi_rate: the HDMI%u PLL changed while measuring (RM_OFFSET %08X, was %08X); not switching", port, rm, rmBefore);
        m_HdmiRate.pllLost = true;
        m_Vsync.reg = 0;
        return;
    }
#endif
    if (m_Vsync.reg == 0) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: HDMI frame rate not measured; not switching");
        return;
    }
#if RASPPI >= 5
    // Pi 5: 画面を出している HDMI (口の ID 2 が HDMI0、7 が HDMI1。MeasureVsync() が測ったのも同じ口) の RM_OFFSET と、
    // 今の周期を覚える
    if (m_Vsync.channel != port) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: measured HVS channel %u, but the display is HDMI%u; not switching",
                       m_Vsync.channel, port);
        return;
    }
    m_HdmiRate.rmReg = kRmOffsetReg[port];
    m_HdmiRate.hdmiBase = kHdmiBase[port];
    m_HdmiRate.baseOffset = rm & ~kRmOffsetOnly;
    m_HdmiRate.basePeriodNs = platform::hdmiSnapPeriodNs(m_Vsync.periodNs);
    u32 same;
    if ((rm & kRmOffsetOnly) == 0 ||
        !platform::hdmiRmOffsetForPeriod(m_HdmiRate.baseOffset, m_HdmiRate.basePeriodNs, m_HdmiRate.basePeriodNs, same)) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: unexpected HDMI%u PLL setting (RM_OFFSET %08X); not switching", port, rm);
        return;
    }
    m_HdmiRate.rmWritten = rm;
    m_HdmiRate.periodNs = m_HdmiRate.basePeriodNs;
    // 1 フレームの画素の数 (音の CTS の計算に使う)。読み方が合わなければ 0 で、CTS は書かない
    // Circle の HDMI の音は HDMI0 のレジスタにだけ設定するので、CTS を書き直すのは画面が HDMI0 のときだけ
    m_HdmiRate.totalPixels = port == 0 ? ReadPvTotalPixelsPi5(port) : 0;
    if (port == 0 && m_HdmiRate.totalPixels == 0)
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: unexpected pixel valve timings; not updating the HDMI audio CTS");
#endif
    m_HdmiRate.on = true;
    m_Logger.Write(FromHdmiRate, LogNotice,
                   "hdmi_rate: auto; switches the HDMI frame rate (%ux%u, display ID %u) to the X68000 screen mode (%u.%02u to %u.%02u Hz)",
                   m_HdmiRate.width, m_HdmiRate.height, m_HdmiRate.display,
                   1000000000u / platform::kHdmiRateMaxFrameNs,
                   (unsigned)(100000000000ull / platform::kHdmiRateMaxFrameNs % 100),
                   1000000000u / platform::kHdmiRateMinFrameNs,
                   (unsigned)(100000000000ull / platform::kHdmiRateMinFrameNs % 100));
}

#if RASPPI <= 3
// HDMI のピクセルクロック (Hz) を、PLLH のレジスタから読む (Pi 2 / Pi 3。Linux の clk-bcm2835.c の bcm2835_pll_get_rate() と
// bcm2835_pll_divider_get_rate() と同じ式。Circle の CHDMISoundBaseDevice も起動時に同じ読み方をするが、PLLH_PIX の
// 分周は 1 と決めている): 水晶 x (NDIV + FRAC / 2^20) / PDIV を、PLLH_PIX の分周と、固定の 10 で割る。読めなければ 0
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
    if (!m_HdmiRate.on || m_pEmulator == nullptr) return;
#if RASPPI >= 5
    // ファームウェアが PLL を設定し直した (HDMI を抜き差ししたときなどに起きうる): RM_OFFSET が最後に書いた値と違う。
    // hdmi_rate も vsync_lock も再起動までやめる (StopHdmiRatePi5())
    if (HdmiPllChangedPi5()) return;
    SyncHdmiCtsPi5(); // 音を動かし始めたあとの最初の 1 回 (ふだんはレジスタを 1 つ読むだけ)
#endif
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
    if (!m_HdmiRate.decider.update(now, frameNs, m_Vsync.reg != 0 ? m_Vsync.periodNs : 0)) return;
    platform::HdmiTimings t;
    if (!platform::hdmiTimingsForPeriod(m_HdmiRate.width, m_HdmiRate.height, frameNs, t)) return;
#if RASPPI >= 5
    // PLL の範囲 (VCO が 8〜12GHz) を外れる周期は、合わせるのをやめさせる前に断る (50Hz で起動したときの 61.46Hz など)。
    // 失敗した切り替えと同じ扱いにする (画面モードが変わるまで頼まない)
    u32 offset;
    if (!platform::hdmiRmOffsetForPeriod(m_HdmiRate.baseOffset, m_HdmiRate.basePeriodNs, t.periodNs(), offset)) {
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "hdmi_rate: X68000 frame %u.%03u us is out of the range of the HDMI PLL; not switching until the screen mode changes",
                       frameNs / 1000, frameNs % 1000);
        m_HdmiRate.decider.switched(now, false);
        if (m_HdmiRate.decider.gaveUp()) {
            m_HdmiRate.on = false;
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: %u switches failed in a row; not switching any more",
                           platform::HdmiRateDecider::kMaxFailures);
        }
        return;
    }
#endif
    HdmiSwitch r = HdmiSwitch::FAILED;
    WhileComposerPresents([this, &t, frameNs, &r] { r = SwitchHdmiRate(t, frameNs); });
    const u64 after = CTimer::GetClockTicks64();
    m_HdmiRate.lastPoll = after; // 切り替えにかかった時間は、主ループが戻らなかった時間に数えない
    if (r == HdmiSwitch::RETRY) {
        m_HdmiRate.decider.retryLater(after);
        return;
    }
    m_HdmiRate.decider.switched(after, r == HdmiSwitch::OK);
    if (m_HdmiRate.on && m_HdmiRate.decider.gaveUp()) {
        m_HdmiRate.on = false;
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: %u switches failed in a row; not switching any more",
                       platform::HdmiRateDecider::kMaxFailures);
    }
}

// ファームウェアに timings を頼み、フレームバッファのレイヤーを戻す (手順の 2)。Set timing を送れたら true
// (周期が変わったかは、呼んだ側が測り直して確かめる)。screenOk は、フレームバッファが前と同じ番地と 1 行のバイト数で、
// 画面の分の大きさで戻ったか
#if RASPPI >= 5
// Pi 5: Set timing は使わず、HDMI の PLL の RM_OFFSET を書き換える (ApplyHdmiPeriodPi5())。フレームバッファには触らない
bool CKernel::ApplyHdmiTimings(const platform::HdmiTimings& t, bool& screenOk) {
    screenOk = true;
    return ApplyHdmiPeriodPi5(t.periodNs());
}
#else
bool CKernel::ApplyHdmiTimings(const platform::HdmiTimings& t, bool& screenOk) {
    CBcmPropertyTags tags;
    TagSetTiming set;
    fillTag(set.Tag, kTagSetTiming, sizeof set.Timing, sizeof set.Timing);
    platform::hdmiPackSetTiming(t, m_HdmiRate.display, set.Timing);
    // Set timing の返事には、応えたことを示すビットが立たない (Pi 4 で、切り替わったときも立たなかった) ので、
    // 通ったかはここでは分からない
    const bool setOk = tags.GetTags(&set, sizeof set);
    if (!setOk) m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the firmware refused the set timing request");
    // Set timing が通っていなくても、レイヤーが外れていないとは言えないので、Allocate buffer は必ず送る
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

CKernel::HdmiSwitch CKernel::SwitchHdmiRate(const platform::HdmiTimings& t, u32 frameNs) {
    const u64 t0 = CTimer::GetClockTicks64();
    const u32 wantNs = t.periodNs();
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
    bool screenOk = false;
    const bool sent = ApplyHdmiTimings(t, screenOk);
    const u64 t2 = CTimer::GetClockTicks64();
#if RASPPI >= 5
    // ファームウェアが PLL を設定し直していた: 測らず、合わせ直さずに終わる (StopHdmiRatePi5() が全部やめた)
    if (m_HdmiRate.pllLost) {
        ReleaseScreen();
        return HdmiSwitch::FAILED;
    }
#endif
    // 3. 測り直す。測れなければ m_Vsync.reg は 0 のまま (vsync_lock は合わせない)。頼んだ周期と違うか、測れなければ、
    //    長めにもう 1 度測る (12 フレームでは、端の境目が割り込みで 40us 遅れると 200ppm ずれる)
    m_Vsync.reg = 0;
    MeasureVsync(kMeasureFrames, false);
    if (m_Vsync.reg == 0 || !platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm)) {
        m_Vsync.reg = 0;
        MeasureVsync(kMeasureAgainFrames, false);
    }
#if RASPPI >= 5
    // 測っている間にファームウェアが PLL を設定し直していたら、測った周期は使わない (合わせ直さずに終わる)
    if (HdmiPllChangedPi5()) {
        ReleaseScreen();
        return HdmiSwitch::FAILED;
    }
    // 頼んだ周期になっていなければ、起動時の値に戻して測り直す (書き換えたままにしない)
    if (!(sent && m_Vsync.reg != 0 && platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm))) {
        if (m_Vsync.reg != 0)
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the HDMI was at %u.%03u us after the change, not %u.%03u us",
                           m_Vsync.periodNs / 1000, m_Vsync.periodNs % 1000, wantNs / 1000, wantNs % 1000);
        if (ApplyHdmiPeriodPi5(m_HdmiRate.basePeriodNs))
            m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: restored the HDMI PLL setting (RM_OFFSET %08X)",
                           kRmOffsetOnly | m_HdmiRate.baseOffset);
        // 戻す直前にファームウェアが設定し直していた: 書かず、合わせ直さずに終わる
        if (m_HdmiRate.pllLost) {
            ReleaseScreen();
            return HdmiSwitch::FAILED;
        }
        m_Vsync.reg = 0;
        MeasureVsync(kMeasureFrames, false);
        if (HdmiPllChangedPi5()) { // 測っている間に設定し直された
            ReleaseScreen();
            return HdmiSwitch::FAILED;
        }
    }
#endif
    const bool measured = m_Vsync.reg != 0;
    const bool rateOk = sent && measured && platform::hdmiPeriodWithin(m_Vsync.periodNs, wantNs, platform::kHdmiSwitchedPpm);
#if RASPPI <= 3
    // 4. HDMI の音の CTS。Circle の CHDMISoundBaseDevice は、動かし始めたときのピクセルクロックから
    //    CTS = ピクセルクロック x N / (128 x 48000)、N = 128 x 48000 / 1000 (CTS はピクセルクロックの kHz の値になる) を
    //    1 回だけ書く。切り替えを頼んだあとは、周期が測れたかや頼んだ周期になったかによらず、PLLH のレジスタから読んだ
    //    実際のピクセルクロックで書き直す (読めなければ触らない)。
    //    Pi 4 は実際のクロックと関係のない値 (BVB のクロック) で書いていて、切り替えても変わらないので触らない
    if (m_SoundIsHdmi) {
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
                m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: the pixel clock read from PLLH is %u kHz, not %u kHz; using %u kHz for the audio CTS",
                               cts, t.clockKHz, t.clockKHz);
                cts = t.clockKHz;
            }
            write32(ARM_HDMI_BASE + 0xAC, cts); // HDMI_CTS_0
            write32(ARM_HDMI_BASE + 0xB0, cts); // HDMI_CTS_1
        }
    }
#endif
    m_Logger.Write(FromHdmiRate, LogNotice,
                   "hdmi_rate: X68000 frame %u.%03u us; asked for an HDMI frame of %u.%03u us (pixel clock %u kHz)", frameNs / 1000,
                   frameNs % 1000, wantNs / 1000, wantNs % 1000, t.clockKHz);
    if (!screenOk) {
        // フレームバッファが戻らなかった: 前の番地に書かせないよう、写すコアは止めたままにして、もう切り替えない
        // (画面は映らないか、止まったままになる。X68000 は動き続ける)
        m_HdmiRate.on = false;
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
                           "hdmi_rate: switched in %u ms (set timing %u ms; audio CTS %u); %u switch(es) since boot",
                           (unsigned)((t3 - t0) / 1000), (unsigned)((t2 - t1) / 1000), cts, m_HdmiRate.switches);
        else
#if RASPPI >= 5
            m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: switched in %u ms (PLL write %u ms); %u switch(es) since boot",
#else
            m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: switched in %u ms (set timing %u ms); %u switch(es) since boot",
#endif
                           (unsigned)((t3 - t0) / 1000), (unsigned)((t2 - t1) / 1000), m_HdmiRate.switches);
    } else {
        m_HdmiRate.failures++;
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
// Pi 5: HDMI の PLL の RM_OFFSET を、周期が periodNs になる値にする。HDMI から音を出していれば CTS も合わせる。
// 範囲の外か、ファームウェアが PLL を設定し直していたら、書かずに false (後者は StopHdmiRatePi5() で全部やめる)。
// 書いた直後に違う値が読めたときも、全部やめて false
bool CKernel::ApplyHdmiPeriodPi5(u32 periodNs) {
    u32 offset = 0;
    if (!platform::hdmiRmOffsetForPeriod(m_HdmiRate.baseOffset, m_HdmiRate.basePeriodNs, periodNs, offset)) return false;
    // 書く直前にも、RM_OFFSET が最後に書いた値のままかを見る。違えばファームウェアが設定し直したので、書かない
    if (HdmiPllChangedPi5()) return false;
    write32(m_HdmiRate.rmReg, kRmOffsetOnly | offset);
    m_HdmiRate.rmWritten = kRmOffsetOnly | offset; // 実機 (D0) では、書いた値がそのまま読めた
    // 読める値が違う版の SoC だと、このあと「ファームウェアが変えた」とみて止まる。原因が分かるようにログに出す
    if (const u32 back = read32(m_HdmiRate.rmReg); back != m_HdmiRate.rmWritten) {
        m_Logger.Write(FromHdmiRate, LogWarning, "hdmi_rate: RM_OFFSET reads back %08X after writing %08X", back, m_HdmiRate.rmWritten);
        StopHdmiRatePi5(back); // 今のクロックが分からないので、CTS は切り替え先の値にせず、全部やめる (読み直さない)
        return false;
    }
    m_HdmiRate.periodNs = periodNs;
    SyncHdmiCtsPi5();
    return true;
}

// Pi 5: HDMI の音の CTS を、今のピクセルクロックの値にする (platform::hdmiCtsFor())。Circle (CHDMISoundBaseDevice) は
// 音を動かし始めたときに、CRP_CFG の bit 24 (CTS をレジスタの値にする) を立て、N (bit 19:0) と CTS を 1 回だけ書く。
// Pi 5 ではその CTS がピクセルクロックでなく別のクロック (BVB) から計算した値 (実機で 324000。148.5MHz なら 148500) なので、
// 切り替える前でも書き直す。音を動かし始めていなければ (bit 24 が 0) 何もしない。主ループからも呼ぶ (PollHdmiRate())。
// Circle が CTS を書くのは StartSound() の 1 回だけで、SetupHdmiRate() より前
void CKernel::SyncHdmiCtsPi5() {
    if (!m_SoundIsHdmi || m_HdmiRate.hdmiBase == 0 || m_HdmiRate.totalPixels == 0) return;
    const u32 crp = read32(m_HdmiRate.hdmiBase + kCrpCfg);
    if ((crp & kCrpExternalCts) == 0) return;
    const u32 want = platform::hdmiCtsFor(m_HdmiRate.totalPixels, m_HdmiRate.periodNs, crp & 0xfffff, kHdmiSoundRate);
    // 最後に書いた値と比べる (レジスタの読み戻しとは比べない。読める値が書いた値と違う機械で、書き続けないように)
    if (want == 0 || want == m_HdmiRate.ctsWritten) return;
    const u32 was = read32(m_HdmiRate.hdmiBase + kCts0);
    write32(m_HdmiRate.hdmiBase + kCts0, want);
    write32(m_HdmiRate.hdmiBase + kCts1, want);
    m_HdmiRate.ctsWritten = want;
    m_Logger.Write(FromHdmiRate, LogNotice, "hdmi_rate: HDMI audio CTS %u -> %u (N %u, %u Hz)", was, want, crp & 0xfffff,
                   kHdmiSoundRate);
}

// Pi 5: ファームウェアが HDMI の PLL を設定し直したか (RM_OFFSET が最後に書いた値と違う) を見る。設定し直していたら true。
// HDMI を抜き差ししたときなどに起きうるが、ファームウェアが何をどの順に変えるかは分かっていないので、安全な側に倒す:
//   - PLL にはもう書かない。hdmi_rate は再起動までやめる (on = false)
//   - vsync_lock も再起動までやめさせる (Emulator::stopVsyncLock()。コア 1 の応えを待たずに、写すコアは窓を待たなくなり、
//     コア 1 は合わせなくなる)。測り直しも合わせ直しもしない
//   - 音の CTS は、RM_OFFSET が起動時の値で、ピクセルバルブから読んだ総画素数も起動時と同じとき (起動時のモードに
//     戻ったとみる) だけ、起動時の周期の値に書き直す。それ以外は触らない
// 主ループの毎回 (PollHdmiRate())、PLL に書く直前 (ApplyHdmiPeriodPi5())、周期を測ったあと (SwitchHdmiRate()) に呼ぶ。
// 書いた直後に違う値が読めたときは、ApplyHdmiPeriodPi5() が StopHdmiRatePi5() を直接呼ぶ
bool CKernel::HdmiPllChangedPi5() {
    if (m_HdmiRate.pllLost) return true;
    const u32 rm = read32(m_HdmiRate.rmReg);
    if (rm == m_HdmiRate.rmWritten) return false;
    StopHdmiRatePi5(rm);
    return true;
}

// Pi 5: hdmi_rate と vsync_lock を再起動までやめる (上の説明のとおり)。rm は、最後に書いた値と違って読めた RM_OFFSET
void CKernel::StopHdmiRatePi5(u32 rm) {
    if (m_HdmiRate.pllLost) return;
    m_HdmiRate.pllLost = true;
    m_HdmiRate.on = false;
    m_HdmiRate.relock = false;
    if (m_pEmulator != nullptr) m_pEmulator->stopVsyncLock();
    CancelVsyncLog(); // 頼んである 10 秒ごとのログは出さない
    m_Logger.Write(FromHdmiRate, LogWarning,
                   "hdmi_rate: the firmware changed the HDMI PLL (RM_OFFSET %08X, was %08X); hdmi_rate and vsync_lock are off until "
                   "the next boot",
                   rm, m_HdmiRate.rmWritten);
    // CTS を書く直前に、総画素数と RM_OFFSET をまとめて確かめる
    if (m_HdmiRate.totalPixels != 0 && ReadPvTotalPixelsPi5(m_HdmiRate.display == 7 ? 1 : 0) == m_HdmiRate.totalPixels &&
        read32(m_HdmiRate.rmReg) == (kRmOffsetOnly | m_HdmiRate.baseOffset)) {
        m_HdmiRate.periodNs = m_HdmiRate.basePeriodNs;
        SyncHdmiCtsPi5();
    }
}

// Pi 5: ピクセルバルブの設定から、1 フレームの画素の数を読む (読み方が合わなければ 0。platform::hdmiPvTotalPixels())
u32 CKernel::ReadPvTotalPixelsPi5(unsigned port) const {
    const uintptr pv = kPvBase[port & 1];
    return platform::hdmiPvTotalPixels(read32(pv + kPvHorzA), read32(pv + kPvHorzB), read32(pv + kPvVertA), read32(pv + kPvVertB),
                                       m_HdmiRate.width, m_HdmiRate.height);
}
#endif

// m_Vsync をコア 1 に渡して、vsync_lock を合わせ直させる (合わせられなければ、合わせないまま)
void CKernel::RelockVsync() {
    if (m_Vsync.reg == 0) return;
    if (m_Vsync.window.endLine != m_Vsync.maxLine) {
        m_Logger.Write(FromHdmiRate, LogWarning,
                       "vsync_lock: the HVS stays at the last line for only %u us per frame; not locking to the vsync",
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
