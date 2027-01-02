// Pi 5: 横に広いモニターや 4K のモニターに、ファームウェアが選ばない大きさで画面を出す (pix68k.cfg の hdmi_mode= と、試験用の cmdline.txt の
// pix68k_hdmi_mode=)。信号を出すのは hdmi_signal.cpp で、ここはその前後:
//   - 初めてのモードの確かめと、映らなかったときの自動の戻し
//   - 出す大きさのフレームバッファの用意。Circle にもそれを使わせる (tools/circle_fb_patch.sh) ので、写す側から見れば、ふつうの
//     大きい画面と同じになる
//   - フレームバッファ 2 枚の使い分け
#include "kernel.h"
#include "hdmi_mode.h"
#include "hdmi_signal.h"

#include <circle/bcmframebuffer.h>
#include <circle/memio.h>
#include <circle/memory.h>
#include <circle/startup.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <fatfs/ff.h>

static const char FromHdmiMode[] = "pix68k";

#if RASPPI >= 5

// MAIR_EL1 の 3 番を Normal の Non-cacheable にする。MAIR_EL1 はコアごとにあり、Circle が起動のときに 0〜2 番だけを決めるので、
// フレームバッファに書くコアはどれも、書く前に 1 回呼ぶ (CCoreRunner::Run())
void SetFrameBufferAttr() {
    u64 mair;
    asm volatile("mrs %0, mair_el1" : "=r"(mair));
    mair = (mair & ~(0xffull << 24)) | 0x44ull << 24;
    asm volatile("msr mair_el1, %0\n\tisb" : : "r"(mair));
}

namespace {
// w x h のフレームバッファ (32 ビット) をヒープに用意し、番地を返す (できなければ 0)。
// ページの属性を Normal の Non-cacheable にする (キャッシュに残らず、続けて書いた分は CPU がまとめて出す)。ファームウェアの
// フレームバッファと同じ Device にすると、3840x1600 のすべてを書くのに 30ms かかり、55Hz の 1 フレーム (18ms) に入らなかった
// (Non-cacheable では 2.4ms。2026-12-27、Pi 5 で測った)。
// 表 (Circle の CTranslationTable。1 段目が 512MB、2 段目が 64KB の単位) を書き換えるので、ほかのコアを動かす前に呼ぶ。
// 解放はしない
constexpr u64 kAttrFrameBuffer = 3; // MAIR_EL1 の番号。0〜2 は Circle が使う
constexpr u64 kPage = 65536, kOutput = 0xffffffff0000ull;
u64* pageEntry(u64 address) {
    u64 ttbr;
    asm volatile("mrs %0, ttbr0_el1" : "=r"(ttbr));
    const u64 table = ((const volatile u64*)(uintptr)(ttbr & kOutput))[address >> 29];
    if ((table & 3) != 3) return nullptr;
    return (u64*)(uintptr)(table & kOutput) + (address >> 16 & 8191);
}
u32 allocateFrameBuffer(unsigned w, unsigned h) {
    const u64 bytes = ((u64)w * h * 4 + kPage - 1) & ~(kPage - 1);
    // Circle の文字の画面、2 枚目のフレームバッファ、設定メニューの下書き、画面の出し方の表も、画面の大きさに合わせて取る
    if (CMemorySystem::Get()->GetHeapFreeSpace(HEAP_LOW) < bytes * 4 + 128u * 1024 * 1024) return 0;
    u8* const mem = new u8[bytes + kPage];
    if (mem == nullptr) return 0;
    const u64 base = ((u64)(uintptr)mem + kPage - 1) & ~(kPage - 1);
    for (u64 a = base; a < base + bytes; a += kPage) { // 知っている形 (ふつうのメモリで、番地がそのまま) のページだけ
        const u64* const e = pageEntry(a);
        if (e == nullptr || (*e & 3) != 3 || (*e >> 2 & 7) != ATTRINDX_NORMAL || (*e & kOutput) != a) return 0;
    }
    for (u64 i = 0; i < bytes / 4; i++) ((u32*)(uintptr)base)[i] = 0xff000000u;
    CleanAndInvalidateDataCacheRange(base, bytes);
    const u64 any = *pageEntry(base) & ~(kOutput | 7ull << 2 | 3ull << 8);
    SetFrameBufferAttr();
    // いったん無効にして TLB から消してから、新しい属性で書く (Arm の決まり)
    for (u64 a = base; a < base + bytes; a += kPage) *(volatile u64*)pageEntry(a) = 0;
    asm volatile("dsb ish\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" : : : "memory");
    for (u64 a = base; a < base + bytes; a += kPage)
        *(volatile u64*)pageEntry(a) = any | a | kAttrFrameBuffer << 2 | 2ull << 8; // 2 は outer shareable
    asm volatile("dsb ish\n\tisb" : : : "memory");
    return (u32)base;
}

// フレームバッファ 2 枚の使い分け (hdmi_flip.h) がハードウェアに触るところ
struct FlipHw {
    int shown() { return hdmi_signal::Shown(); }
    void show(unsigned n) { hdmi_signal::Show(n); }
    int stop() { return hdmi_signal::StopFlip(); }
    bool stillOurs() { return hdmi_signal::StillOurs(); }
    void stopLink() { hdmi_signal::StopLink(); }
    u64 nowUs() { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000000); }
} s_FlipHw;
} // namespace

// 起動の守り (platform::HdmiBootGuard) に渡す
struct CKernel::HdmiGuardEnv {
    CKernel& k;
    platform::HdmiRecord read(char (&text)[64]) { return k.ReadHdmiRecord(text); }
    bool write(const char* line) { return k.WriteHdmiRecord(line); }
    bool forget() { return k.RemoveHdmiTrial(); }
    void watch(bool on) {
        k.m_HdmiWatchdog = on || k.m_HdmiUnconfirmed;
        if (on) k.KeepAlive();
        else if (!k.WatchdogOn()) k.m_Watchdog.Stop(); // deploy か更新の試しが使っていれば、止めない
    }
    bool answers() { return ReadMilliC() != 0; }
};
// pix68k_hdmi_mode= の目印 (platform::HdmiTestMark)
struct CKernel::HdmiTestEnv {
    CKernel& k;
    CString path(const char* ext) {
        CString p;
        p.Format("%s/pix68k/hdmi_test.%s", k.m_BootDrive, ext);
        return p;
    }
    bool exists() {
        if (k.m_BootDrive == nullptr) return false; // create() が断る
        const FRESULT r = f_stat(path("txt"), nullptr);
        return r != FR_NO_FILE && r != FR_NO_PATH;
    }
    bool create() { return k.m_BootDrive != nullptr && WriteFileReplacing(path("txt"), path("new"), "1\n", 2) == FR_OK; }
    void remove() {
        const FRESULT r = f_unlink(path("txt"));
        if (r != FR_OK && r != FR_NO_FILE)
            k.m_Logger.Write(FromHdmiMode, LogWarning, "%s: cannot delete (FRESULT %d)", (const char*)path("txt"), (int)r);
    }
};
void CKernel::EndHdmiGuard() {
    HdmiGuardEnv env{*this};
    m_HdmiGuard.end(env, false);
    // 確かめないまま時間が過ぎた再起動では、目印を残す
    if (!m_HdmiRevert.due(CTimer::GetClockTicks64())) ClearHdmiTestMark();
}
void CKernel::ClearHdmiTestMark() {
    HdmiTestEnv env{*this};
    m_HdmiTestMark.clear(env);
}
void CKernel::PauseHdmiGuard() {
    HdmiGuardEnv env{*this};
    m_HdmiGuard.pause(env);
}
void CKernel::ResumeHdmiGuard() {
    HdmiGuardEnv env{*this};
    if (m_HdmiGuard.resume(env)) return;
    m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: continuing without the watchdog");
    if (m_HdmiNote.text[0] == 0) m_HdmiNote.noGuard();
}
void CKernel::PollHdmiGuard(u64 now) {
    HdmiGuardEnv env{*this};
    if (!m_HdmiGuard.poll(env, now, CLOCKHZ))
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: the firmware does not answer correctly; keeping the watchdog on and asking again");
}
// 試験用の pix68k_hdmi_hang=N: 決めた所で止まり、ウォッチドッグの再起動を待つ。1 は CheckMode() の直前、2 は切り替えたあと
void CKernel::HangForHdmiTest(unsigned at) {
    if (m_Options.GetAppOptionDecimal("pix68k_hdmi_hang", 0) != at) return;
    m_Logger.Write(FromHdmiMode, LogWarning, "pix68k_hdmi_hang=%u: stopping here", at);
    for (;;) CTimer::SimpleMsDelay(1000);
}

// cmdline.txt の試験用の pix68k_hdmi_vtotal= と pix68k_hdmi_htotal= (どちらか 1 つ)。native-55 の形を変える。pix68k.cfg の native-55 にも効く
void CKernel::ReadHdmiTestTotals() {
    const char* const v = m_Options.GetAppOptionString("pix68k_hdmi_vtotal", nullptr);
    const char* const h = m_Options.GetAppOptionString("pix68k_hdmi_htotal", nullptr);
    if (v == nullptr && h == nullptr) return;
    const unsigned lines = v != nullptr ? m_Options.GetAppOptionDecimal("pix68k_hdmi_vtotal", 0) : 0;
    const unsigned pixels = h != nullptr ? m_Options.GetAppOptionDecimal("pix68k_hdmi_htotal", 0) : 0;
    if ((v != nullptr && h != nullptr) || (v != nullptr && !platform::hdmiTestLines(lines)) || (h != nullptr && !platform::hdmiTestPixels(pixels))) {
        m_Logger.Write(FromHdmiMode, LogWarning, "use one of pix68k_hdmi_vtotal=1250, 1280, 1337 or pix68k_hdmi_htotal=2250, 2272; not used");
        return;
    }
    m_HdmiTestLines = lines;
    m_HdmiTestPixels = pixels;
}

// cmdline.txt の試験用の pix68k_hdmi_mode=。目印を boot ドライブに書くので、USB メモリから起動するとき (まだ見つけていない) は、
// FinishBootDrive() のあとにもう一度呼ばれるまで待つ。ほかの OS の SD カードには書かない
void CKernel::SetupHdmiTest(bool driveReady) {
    if (!driveReady) ReadHdmiTestTotals();
    const char* const text = m_Options.GetAppOptionString("pix68k_hdmi_mode", nullptr);
    if (text == nullptr) return;
    const bool wait = platform::needUsbDrive(m_Drives, m_WantId, m_DriveOption);
    if (!driveReady && wait) {
        m_HdmiTestWaits = true;
        m_Logger.Write(FromHdmiMode, LogNotice, "pix68k_hdmi_mode=%s: waiting for the USB drive", text);
        return;
    }
    if (driveReady && !m_HdmiTestWaits) return;
    m_HdmiTestWaits = false;
    SetupHdmiMode(text, false);
}

// text のモードに切り替える (nullptr なら何もしない)。fromConfig は pix68k.cfg の hdmi_mode= のとき (名前だけ)
void CKernel::SetupHdmiMode(const char* text, bool fromConfig) {
    if (text == nullptr || m_HdmiOutW != 0 || m_HdmiStarted) return; // hdmi_signal::Start() を呼ぶのは 1 回だけ
    platform::HdmiMode mode;
    const platform::HdmiNative kind = platform::hdmiNativeKind(text);
    const bool native = kind != platform::HDMI_NATIVE_NO;
    m_HdmiNote.native = kind == platform::HDMI_NATIVE_55 ? "native-55" : "native";
    if (m_HdmiTestLines != 0 || m_HdmiTestPixels != 0) {
        if (kind != platform::HDMI_NATIVE_55)
            m_Logger.Write(FromHdmiMode, LogWarning, "pix68k_hdmi_vtotal= and pix68k_hdmi_htotal= are only for native-55; not used with %s", text);
    }
    if (!native && !platform::hdmiParseMode(text, mode)) {
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: %s is not supported", text);
        m_HdmiNote.badValue(); // 名前は読めない (試験用の cmdline.txt の書き間違いだけ)
        return;
    }
    const unsigned w = m_Screen.GetWidth(), h = m_Screen.GetHeight();
    const char *why = nullptr, *shortWhy = nullptr;
    if (CBcmFrameBuffer::GetNumDisplays() != 1 || !s_Display.info[0].idKnown || (s_Display.info[0].id != 2 && s_Display.info[0].id != 7))
        why = "only a single HDMI display is supported", shortWhy = CBcmFrameBuffer::GetNumDisplays() > 1 ? "2 displays" : "Not HDMI";
    else if (!native && (mode.width < w || mode.height < h))
        why = "the mode is smaller than the framebuffer", shortWhy = "Too small";
    const unsigned port = s_Display.info[0].id == 7 ? 1 : 0;
    if (why == nullptr && !hdmi_signal::PortSupported(port)) { // 記録を書き換える前に断る
        why = "this HDMI port or this revision of the BCM2712 is not supported";
        shortWhy = platform::hdmiShortReason(why);
    }
    HdmiGuardEnv guard{*this};
    platform::HdmiBegin begun = platform::HDMI_BEGIN_UNGUARDED; // cmdline.txt の指定では、記録を使わない
    if (why == nullptr) {
        if (!fromConfig) {
            HdmiTestEnv test{*this};
            const platform::HdmiTestMark::Begin mark = m_HdmiTestMark.begin(test);
            if (mark != platform::HdmiTestMark::USE) {
                m_Logger.Write(FromHdmiMode, LogWarning, "pix68k_hdmi_mode=%s: not used this time, because %s", text,
                               mark == platform::HdmiTestMark::SKIP ? "the last boot with it hung, was not confirmed in time or was turned off"
                                                                   : "pix68k/hdmi_test.txt cannot be written");
                m_HdmiNote.notUsed(mode.width, mode.height, mark == platform::HdmiTestMark::SKIP ? "Last stop" : "Can't save");
                return;
            }
        }
        if (fromConfig) begun = m_HdmiGuard.begin(guard, text); // ここから、ハードウェアに触る前にウォッチドッグで守る
        const char* log = nullptr;
        switch (begun) {
        case platform::HDMI_BEGIN_GUARDED:
            break;
        case platform::HDMI_BEGIN_UNGUARDED:
            if (fromConfig) m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: starting %s without the watchdog", text);
            break;
        case platform::HDMI_BEGIN_STOPPED:
            log = "the last boot with it did not finish (it hung or the power was turned off); not using it this time";
            m_HdmiNote.notUsed(mode.width, mode.height, "Last stop");
            break;
        case platform::HDMI_BEGIN_GIVE_UP:
            log = "the last boot with it did not finish (it hung or the power was turned off), for the third time in a row (delete hdmi_mode.txt to try it again)";
            m_HdmiNote.deleteFile("Last stop");
            break;
        case platform::HDMI_BEGIN_CHECK_HUNG:
            log = "an earlier boot stopped while checking the display (delete hdmi_mode.txt to try it again)";
            m_HdmiNote.deleteFile("Last stop");
            break;
        case platform::HDMI_BEGIN_UNREADABLE:
            log = "cannot be checked, because hdmi_mode.txt is unreadable (delete it to try again)";
            m_HdmiNote.deleteFile("Bad record");
            break;
        case platform::HDMI_BEGIN_NOT_RECORDED: // 書けなかったことは WriteHdmiRecord() がログに出した
            log = "hdmi_mode.txt cannot be written";
            m_HdmiNote.notUsed(mode.width, mode.height, "Can't save");
            break;
        }
        if (log != nullptr) {
            m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: %s: %s; keeping %ux%u", text, log, w, h);
            return;
        }
        HangForHdmiTest(1);
        platform::HdmiRange range;
        if (native) why = hdmi_signal::NativeMode(port, mode, range);
        if (why == nullptr && native) {
            m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: the monitor asks for %ux%u, %u kHz (%u/%u/%u, %u/%u/%u, sync %c%c)", mode.width, mode.height,
                           mode.clockKHz, mode.hFront, mode.hSync, mode.hBack, mode.vFront, mode.vSync, mode.vBack,
                           mode.hSyncPositive ? '+' : '-', mode.vSyncPositive ? '+' : '-');
            // ファームウェアが、もうそのタイミングで出していれば、切り替えない。大きさは同じだが、タイミングを比べられないときも、
            // 映っている画面を残す
            const bool sameSize = kind == platform::HDMI_NATIVE_EXACT && mode.width == w && mode.height == h;
            const platform::HdmiSame same = sameSize ? hdmi_signal::FirmwareShows(mode) : platform::HDMI_DIFFERENT;
            if (same != platform::HDMI_DIFFERENT) {
                if (same == platform::HDMI_SAME) m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: the display already uses this timing (%ux%u)", w, h);
                else m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: the display is already %ux%u, but its timing cannot be read; keeping it", w, h);
                if (!m_HdmiGuard.refuse(guard))
                    m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: hdmi_mode.txt could not be put back; hdmi_mode= will not be used until it is deleted");
                ClearHdmiTestMark();
                return;
            }
            if (mode.width < w || mode.height < h) why = "the mode is smaller than the framebuffer";
            else if (kind == platform::HDMI_NATIVE_55 && !platform::hdmiNative55(mode, range, m_HdmiTestLines, m_HdmiTestPixels)) why = "the preferred timing is not faster than 55.46 Hz";
        }
        if (why == nullptr) why = hdmi_signal::CheckMode(port, w, h, kind, mode);
        if (why != nullptr) shortWhy = platform::hdmiShortReason(why);
    }
    // 切り替えずに進む
    const auto putBack = [this](bool restored) {
        if (!restored) m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: hdmi_mode.txt could not be put back; hdmi_mode= will not be used until it is deleted");
        ClearHdmiTestMark();
    };
    if (why != nullptr) {
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: %s; keeping %ux%u", why, w, h);
        m_HdmiNote.notUsed(mode.width, mode.height, shortWhy);
        putBack(m_HdmiGuard.refuse(guard));
        return;
    }
    char (&key)[platform::kHdmiKeySize] = m_HdmiKey;
    platform::hdmiRecordKey(key, text, hdmi_signal::MonitorId(), port, native ? &mode : nullptr);
    const platform::HdmiTrial trial = fromConfig ? m_HdmiGuard.trial(key) : platform::HDMI_TRIAL_NEW;
    if (trial == platform::HDMI_TRIAL_FAILED) {
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: %s was not confirmed or failed last time; keeping %ux%u (delete hdmi_mode.txt to try it again)", text, w, h);
        m_HdmiNote.deleteFile("Last fail");
        putBack(m_HdmiGuard.refuse(guard));
        return;
    }
    const u32 frameBuffer = allocateFrameBuffer(mode.width, mode.height);
    if (frameBuffer == 0) {
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: not enough memory for %ux%u; keeping %ux%u", mode.width, mode.height, w, h);
        m_HdmiNote.notUsed(mode.width, mode.height, "No memory");
        putBack(m_HdmiGuard.refuse(guard));
        return;
    }
    // 止まったら、または決めた時間 (pix68k_hdmi_revert= 秒。既定は 180、0 なら戻さない) のうちに確かめ (ConfirmHdmiMode()) が
    // なければ、再起動する。pix68k.cfg のモードなら、次の起動では hdmi_mode.txt を見て切り替えない。tryboot で試していれば、
    // 元の config.txt のカーネルに戻る
    const bool confirmed = trial == platform::HDMI_TRIAL_OK;
    struct Env {
        CKernel& k;
        const platform::HdmiMode& mode;
        u32 frameBuffer;
        bool confirmed;
        bool record(const char* word) { return k.WriteHdmiTrial(word); }
        bool forget() { return k.RemoveHdmiTrial(); }
        platform::HdmiStart start() {
            k.m_HdmiStarted = true;
            k.m_HdmiUnconfirmed = !confirmed;
            k.m_HdmiWatchdog = !confirmed || k.m_HdmiGuard.on();
            k.KeepAlive();
            switch (hdmi_signal::Start(mode, frameBuffer)) {
            case hdmi_signal::START_OK: return platform::HDMI_START_OK;
            case hdmi_signal::START_KEPT: return platform::HDMI_START_KEPT;
            case hdmi_signal::START_RESTORED: return platform::HDMI_START_RESTORED;
            default: return platform::HDMI_START_BROKEN;
            }
        }
        bool resize() {
            g_Pix68kFrameBuffer[0] = frameBuffer;
            g_Pix68kFrameBuffer[1] = mode.width;
            g_Pix68kFrameBuffer[2] = mode.height;
            k.m_Logger.SetNewTarget(&k.m_Serial); // 作り直す間は、画面にログを書かせない
            if (!k.m_Screen.Resize(mode.width, mode.height)) return false;
            k.m_Logger.SetNewTarget(&k.m_Tee);
            return true;
        }
    } env{*this, mode, frameBuffer, confirmed};
    const platform::HdmiSwitch result = platform::hdmiSwitch(env, fromConfig, trial);
    if (result == platform::HDMI_KEPT || result == platform::HDMI_RESTORED) m_HdmiUnconfirmed = false;
    const bool restored = m_HdmiGuard.switched(guard, result, fromConfig, confirmed, key);
    if (result == platform::HDMI_NOT_RECORDED || result == platform::HDMI_KEPT || result == platform::HDMI_RESTORED) putBack(restored);
    switch (result) {
    case platform::HDMI_NOT_RECORDED: // 書けなかったことは WriteHdmiRecord() がログに出した
        m_HdmiNote.notUsed(mode.width, mode.height, "Can't save");
        return;
    case platform::HDMI_KEPT:
    case platform::HDMI_RESTORED:
        if (result == platform::HDMI_KEPT) {
            m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: cannot start %s (%s); keeping %ux%u", text, hdmi_signal::LastStep(), w, h);
            m_HdmiNote.notUsed(mode.width, mode.height, "Not ready");
            return;
        }
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: %s failed (%s); back to %ux%u%s", text, hdmi_signal::LastStep(), w, h,
                       fromConfig && !confirmed ? " (delete hdmi_mode.txt to try it again)" : "");
        m_HdmiNote.notUsed(mode.width, mode.height, "Failed");
        return;
    case platform::HDMI_RESTART:
    case platform::HDMI_STOP:
        RestartFromHdmiMode("no picture", result == platform::HDMI_RESTART);
    case platform::HDMI_SWITCHED:
        break;
    }
    m_HdmiOutW = mode.width;
    m_HdmiOutH = mode.height;
    m_HdmiLines = mode.vTotal();
    m_HdmiName = fromConfig ? text : nullptr;
    m_HdmiRevertSec = confirmed ? 0 : m_Options.GetAppOptionDecimal("pix68k_hdmi_revert", 180);
    StartHdmiRevert();
    if (m_HdmiRevert.waiting()) m_HdmiNote.askMenu(m_HdmiRevertSec); // 秒は、出すときに書き直す (PollHdmiMode())
    else if (fromConfig && confirmed && begun == platform::HDMI_BEGIN_UNGUARDED) m_HdmiNote.noGuard();
    DropMenuCanvas();
    m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: %ux%u, total %ux%u, pixel clock %u kHz, period %u ns; framebuffer at %08X", m_HdmiOutW, m_HdmiOutH,
                   mode.hTotal(), mode.vTotal(), mode.clockKHz, mode.periodNs(), frameBuffer);
    const hdmi_signal::Status st = hdmi_signal::GetStatus();
    m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: HDMI%u, %s, SCDC %s; counted %u pixels and %u ns per frame; list %d, setting %08x", st.port,
                   st.packets ? "HDMI" : "DVI (no InfoFrame)", st.scdc ? "used" : "not used", st.pixels, st.periodNs, st.shown, st.unknown);
    HangForHdmiTest(2);
}

// 画面が出ないので、すぐ再起動する。X68000 を動かす前だけに呼ぶ (書き戻すものがない)。hdmi_mode.txt は、呼ぶ前に書き直しておく。
// 更新を試しているところでも本採用にしない (PrepareRestart() を呼ばない) ので、そのときは前の版に戻る。
// marked が false なら、記録を変えられず、次の起動でも同じ失敗をするので、再起動せずに止まる (更新か deploy を試していれば、
// 次は前の版で起動するので再起動する)
void CKernel::RestartFromHdmiMode(const char* why, bool marked) {
    m_HdmiGuard.drop(); // 記録は、呼ぶ前に決めてある。変えられなくても、「start」が残っていれば次の起動では切り替えない
    if (!marked && !WatchdogOn()) {
        m_Logger.Write(FromHdmiMode, LogError, "hdmi_mode: %s, and hdmi_mode.txt cannot be changed; stopped, because restarting would fail the same way. "
                       "Turn the power off and on to try again, or remove hdmi_mode= from pix68k.cfg", why);
        hdmi_signal::PrepareRestart();
        for (;;) CTimer::SimpleMsDelay(1000);
    }
    m_Logger.Write(FromHdmiMode, LogError, "hdmi_mode: %s; restarting", why);
    if (m_DeploySeconds != 0) FinishDeploy(false);
    hdmi_signal::PrepareRestart();
    reboot();
}

// 再起動したあと、ファームウェアの画面が映るようにする
void CKernel::RestoreHdmiMode() {
    EndHdmiGuard();
    if (m_HdmiOutW != 0) hdmi_signal::PrepareRestart();
}

// hdmi_mode.txt (hdmi_mode.h の hdmiTrialState() と HdmiBootGuard) を読む。書く
platform::HdmiRecord CKernel::ReadHdmiRecord(char (&text)[64]) {
    CString path, tmp;
    path.Format("%s/pix68k/hdmi_mode.txt", m_BootDrive);
    tmp.Format("%s/pix68k/hdmi_mode.new", m_BootDrive);
    u8* data = nullptr;
    unsigned size = 0;
    const FRESULT r = ReadWithFallback(path, tmp, data, size).result;
    text[0] = 0;
    if (r == FR_OK && size != 0) {
        const unsigned n = size < sizeof text ? size : sizeof text - 1;
        memcpy(text, data, n);
        text[n] = 0;
    }
    delete[] data;
    if (r != FR_OK && r != FR_NO_FILE && r != FR_NO_PATH)
        m_Logger.Write(FromHdmiMode, LogWarning, "%s: cannot read (FRESULT %d)", (const char*)path, (int)r);
    return r == FR_OK ? platform::HDMI_RECORD_READ
           : r == FR_NO_FILE || r == FR_NO_PATH ? platform::HDMI_RECORD_NONE
                                                : platform::HDMI_RECORD_ERROR;
}
bool CKernel::WriteHdmiTrial(const char* word) {
    CString line;
    line.Format("%s %s", word, m_HdmiKey);
    return WriteHdmiRecord(line);
}
bool CKernel::WriteHdmiRecord(const char* line) {
    CString path, tmp, text;
    path.Format("%s/pix68k/hdmi_mode.txt", m_BootDrive);
    tmp.Format("%s/pix68k/hdmi_mode.new", m_BootDrive);
    text.Format("%s\n", line);
    const FRESULT r = WriteFileReplacing(path, tmp, (const char*)text, text.GetLength());
    if (r != FR_OK) m_Logger.Write(FromHdmiMode, LogWarning, "%s: write failed (FRESULT %d)", (const char*)path, (int)r);
    return r == FR_OK;
}

bool CKernel::RemoveHdmiTrial() {
    struct Files {
        CKernel& k;
        bool remove(bool fresh) {
            CString path;
            path.Format("%s/pix68k/hdmi_mode.%s", k.m_BootDrive, fresh ? "new" : "txt");
            const FRESULT r = f_unlink(path);
            if (r == FR_OK || r == FR_NO_FILE || r == FR_NO_PATH) return true;
            k.m_Logger.Write(FromHdmiMode, LogWarning, "%s: cannot delete (FRESULT %d)", (const char*)path, (int)r);
            return false;
        }
    } files{*this};
    return platform::hdmiForget(files);
}
// 出しているモードの記録を書き換える (platform::hdmiMarkFailed() と hdmiRestartRunning() に渡す)
struct CKernel::HdmiRecordEnv {
    CKernel& k;
    bool record(const char* word) { return k.WriteHdmiTrial(word); }
    bool forget() { return k.RemoveHdmiTrial(); }
};

// 画面が見えている (設定メニューを開いた、「HDMI ok」で始まる POST /message が来た): 元に戻すのをやめ、次からは聞かない
void CKernel::ConfirmHdmiMode() {
    if (!m_HdmiUnconfirmed) return; // pix68k_hdmi_revert=0 (自動で戻さない) でも、確かめたことは覚える
    if (__atomic_load_n(&m_Flip.stuck, __ATOMIC_ACQUIRE)) return; // 見えているはずがない。再起動を待っている (PollHdmiMode())
    m_HdmiUnconfirmed = false;
    m_HdmiRevert.cancel();
    m_HdmiWatchdog = false;
    if (!WatchdogOn()) m_Watchdog.Stop(); // deploy か更新の試しが使っていれば、止めない
    if (m_HdmiName != nullptr) WriteHdmiTrial("ok");
    ClearHdmiTestMark();
    m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: confirmed; keeping %ux%u", m_HdmiOutW, m_HdmiOutH);
}

// 確かめを待ち始める (起動の組み合わせのメニューを出したら、閉じてから数え直す)
void CKernel::StartHdmiRevert() {
    if (m_HdmiRevertSec != 0 && m_HdmiUnconfirmed) m_HdmiRevert.start(CTimer::GetClockTicks64() + (u64)m_HdmiRevertSec * CLOCKHZ);
}

// 2 枚目のフレームバッファを用意する (X68000 を動かす前、ほかのコアを動かす前に呼ぶ)。使えなければ 1 枚のまま
void CKernel::SetupHdmiFlip() {
    if (m_HdmiOutW == 0 || m_RowCache.pixels == nullptr || m_Options.GetAppOptionDecimal("pix68k_hdmi_flip", 1) == 0) return;
    if (m_TsDisplay != nullptr) {
        m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: one framebuffer (the TS-6BGA is on)");
        return;
    }
    // 1 枚目の写しと同じく、比べる相手のフレームのどれからも番地を離す (platform/buffer_spread.h、#713)
    uint32_t* const block = new uint32_t[(size_t)m_RowCache.pitch * m_RowCache.rows + platform::BUFFER_SPREAD / sizeof(uint32_t)];
    const u32 second = block != nullptr ? allocateFrameBuffer(m_HdmiOutW, m_HdmiOutH) : 0;
    if (second == 0) {
        delete[] block;
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: not enough memory for the second framebuffer; using one");
        return;
    }
    const hdmi_signal::FlipResult flip = hdmi_signal::SetupFlip(second);
    if (flip == hdmi_signal::FLIP_BROKEN) { // 1 枚目を見せているか分からない: 描いても映らないかもしれない
        HdmiRecordEnv record{*this};
        RestartFromHdmiMode("the first framebuffer is not on the screen",
                            m_HdmiName == nullptr || platform::hdmiMarkFailed(record, !m_HdmiUnconfirmed));
    }
    if (flip != hdmi_signal::FLIP_READY) {
        delete[] block;
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: cannot switch framebuffers; using one");
        return;
    }
    uintptr frames[Emulator::FRAME_COUNT];
    for (int i = 0; i < Emulator::FRAME_COUNT; i++) frames[i] = (uintptr)m_pEmulator->framePixels(i);
    m_PaintOther.rows.pixels = block + platform::spreadShift((uintptr)block, frames, Emulator::FRAME_COUNT) / sizeof(uint32_t);
    m_PaintOther.rows.pitch = m_RowCache.pitch;
    m_PaintOther.rows.rows = m_RowCache.rows;
    m_Flip.buffer[0] = g_Pix68kFrameBuffer[0];
    m_Flip.buffer[1] = second;
    m_Flip.on = true;
    m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: 2 framebuffers (second at %08X, its row cache 0x%x past frame buffer 0 modulo 32 KB)",
                   second, (unsigned)platform::bufferOffset((uintptr)m_PaintOther.rows.pixels, frames[0]));
}

// vsync_lock=on で使う HDMI の周期などを、信号を出している側から受け取る。受け取れなければ m_Vsync.on は false のまま
void CKernel::MeasureVsync() {
    if (m_HdmiOutW == 0) return;
    const u32 periodNs = hdmi_signal::PeriodNs();
    if (periodNs == 0 || hdmi_signal::ScanLine() < 0) return;
    m_Vsync.periodNs = periodNs;
    m_Vsync.maxLine = m_HdmiOutH;
    m_Vsync.lineNs = periodNs / m_HdmiLines;
    m_Vsync.on = true;
    m_Logger.Write(FromHdmiMode, LogNotice, "vsync: HDMI period %u.%03u us", periodNs / 1000, periodNs % 1000);
}

u32 CKernel::VsyncLine() const {
    const int line = hdmi_signal::ScanLine();
    return line < 0 ? m_Vsync.maxLine : (u32)line; // 分からなければ、待たない
}

// 写す前に、写す役を持っているコアが呼ぶ (m_Flip.on のときだけ): 描くフレームバッファを返す (platform::HdmiFlip::begin())。
// 2 枚をやめたら、m_Flip.on は false になっている
u8* CKernel::BeginFlip() {
    const unsigned front = m_Flip.front;
    const platform::HdmiFlip::Draw draw =
        m_Flip.begin(s_FlipHw, m_pEmulator != nullptr && (m_pEmulator->vsyncLocked() || m_pEmulator->paused()));
    if (m_Flip.front != front) SwapPaint(); // m_OsdState などを、描くほうの中身を表すものにする
    if (draw == platform::HdmiFlip::DRAW_ONE) {
        RepaintAll();
        m_pEmulator->stopVsyncLock(); // lead の決め方が 2 枚のときのもの (VsyncPhaseLock::setTwoBuffers()) なので、合わせるのもやめる
    }
    return FrontBuffer();
}

// コア 2 が、自分で写すフレームごとに、写し始める前に呼ぶ (Emulator::setPresenter()): vsync_lock で合っているなら、前の切り替えが効くのを、ここで待っておく。
// 写し始めてから BeginFlip() で待つと (長くて 1 周期)、役を戻してもらうコア 0 も同じだけ止まり、ネットワークが遅くなる
void CKernel::WaitFlipFromComposer(void* ctx) {
    CKernel* const k = (CKernel*)ctx;
    if (k->m_pEmulator->vsyncLocked() && !k->m_pEmulator->paused()) k->m_Flip.waitSwitch(s_FlipHw);
}

bool CKernel::WritingShown() const { return hdmi_signal::Shown() == (int)m_Flip.front; }

// 書き終えたら呼ぶ: 次のフレームから見せる。vsync_lock なら、待ち時間をコア 1 に返す (vsyncFlipWaitNs())
void CKernel::EndFlip(bool stopped) {
    DataSyncBarrier(); // 絵がメモリに届いてから
    const bool asked = m_Flip.end(s_FlipHw); // 表示をほかのものに変えられていたら頼まない。次の BeginFlip() で 2 枚をやめる
    if (!asked || stopped || !m_Vsync.on || m_pEmulator == nullptr) {
        m_Flip.lastVblank = 0;
        return;
    }
    // 切り替えが効くのは、絵の最後の行を読み終えたとき (hdmi_signal::Show())。帰線の間に頼んだ分は、次のフレームの終わりまで効かない
    const u32 line = VsyncLine();
    const s32 until = (s32)((line < m_Vsync.maxLine ? m_Vsync.maxLine - line : m_HdmiLines - line + m_Vsync.maxLine) * m_Vsync.lineNs);
    const u64 vblank = CTimer::GetClockTicks64() + until / 1000;
    const bool repeated = m_Flip.lastVblank != 0 && vblank - m_Flip.lastVblank > m_Vsync.periodNs / 1000 * 3 / 2;
    if (repeated)
        __atomic_store_n(&m_Flip.repeats, m_Flip.repeats + 1, __ATOMIC_RELAXED);
    m_Flip.lastVblank = vblank;
    if (m_pEmulator->vsyncLockSerial() == 0 || m_pEmulator->vsyncStopped() || CMultiCoreSupport::ThisCore() == 1) return;
    if (repeated) __atomic_store_n(&m_VsyncLate, m_VsyncLate + 1, __ATOMIC_RELAXED);
    AddVsyncWait(platform::vsyncFlipWaitNs(until, (s64)m_Flip.blockedUs * 1000, m_Vsync.periodNs, repeated), VsyncEpoch());
}

void CKernel::PollHdmiMode(u64 now) {
    static u64 firstPoll = 0;
    if (firstPoll == 0) firstPoll = now;
    if (m_HdmiNote.openMenu && !m_HdmiRevert.waiting()) m_HdmiNote = platform::HdmiNote(); // 待っている間に確かめた
    // 最初の 1 回だけ、画面にも出す。起動の警告 (WarnSramBoot() など) が出ていれば、消えてから
    if (m_HdmiNote.text[0] != 0 && platform::hdmiNoteDue(MessageShown(), m_HdmiNote.openMenu, now - firstPoll, CLOCKHZ)) {
        unsigned sec = 20;
        if (m_HdmiNote.openMenu) {
            const unsigned left = m_HdmiRevert.left(now, CLOCKHZ);
            m_HdmiNote.askMenu(left);
            sec = left < 1 ? 1 : left < 20 ? left : 20;
        }
        netMessage(m_HdmiNote.text, strlen(m_HdmiNote.text), sec);
        m_HdmiNote = platform::HdmiNote();
    } else if (now - firstPoll >= 60 * CLOCKHZ) { // 消すまで出しておくメッセージのあとに、いまさら出さない (ログにはある)
        m_HdmiNote = platform::HdmiNote();
    }
    // 起動の守りは、主ループが 3 秒回って、ファームウェアが答えたら終える (RunM0() も同じ)
    if (m_HdmiGuard.on() && now - firstPoll >= 3 * CLOCKHZ && !__atomic_load_n(&m_Flip.stuck, __ATOMIC_ACQUIRE))
        WhileComposerPresents([this, now] { PollHdmiGuard(now); });
    if (m_HdmiOutW == 0) return;
    static u64 next = 0; // 10 秒ごとのログ
    if (now >= next) {
        if (next != 0) WhileComposerPresents([this] { // UART に書く間 (1 行で 26ms) は、写す役を任せる
            const Emulator::HandBack back = m_pEmulator->handBack();
            if (m_Flip.on)
                m_Logger.Write(FromHdmiMode, LogNotice,
                               "hdmi_mode: %u pictures shown; waited for the switch %u times (%u us on average, %u us at most; %u before taking the screen), "
                               "core 0 waited %u times to get the screen back (%u us on average, %u us at most), %u replaced, "
                               "%u timeouts, %u times a picture stayed for more than one refresh; %u writes, %u started while the picture was being scanned out, "
                               "%u into the framebuffer on the screen (in total); last write from line %u to %u",
                               m_Flip.shown, m_Flip.waited, m_Flip.waited != 0 ? m_Flip.waitTotalUs / m_Flip.waited : 0, m_Flip.waitMaxUs,
                               m_Flip.waitedBefore, back.count, back.count != 0 ? (unsigned)(back.totalUs / back.count) : 0, back.maxUs,
                               m_Flip.replaced, m_Flip.timeouts, m_Flip.repeats, m_FlipWrites, m_FlipMidScan, m_FlipTorn, m_FlipLines >> 16,
                               m_FlipLines & 0xffff);
            else
                m_Logger.Write(FromHdmiMode, LogNotice, "hdmi_mode: %u pictures written, %u torn (started while the picture was being scanned out; in total)",
                               m_FlipWrites, m_FlipTorn);
        });
        next = now + 10 * CLOCKHZ;
    }
    static bool oneLogged = false;
    const platform::HdmiFlip::Watch watch = m_Flip.watch(s_FlipHw);
    if (watch == platform::HdmiFlip::WATCH_OK) {
        // モニターの電源の入れ直しなどで、スクランブルの設定が消えたとき
        const hdmi_signal::LinkEvent link = hdmi_signal::PollLink();
        if (link != hdmi_signal::LINK_SAME)
            m_Logger.Write(FromHdmiMode, link == hdmi_signal::LINK_LOST ? LogWarning : LogNotice, "hdmi_mode: %s",
                           link == hdmi_signal::LINK_LOST ? "the monitor lost the scrambling setting (power, input or cable); setting it again"
                                                          : "the monitor has the scrambling setting again");
    } else if (watch == platform::HdmiFlip::WATCH_LOST) { // HDMI の抜き差しなど。フレームバッファが 1 枚でも 2 枚でも、1 回だけ
        m_pEmulator->stopVsyncLock(); // 走査の行と周期が、もう合わせた相手のものではない
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: something else changed the display; restart to get the picture back");
    }
    if (!oneLogged && m_Flip.timeouts != 0) {
        oneLogged = true;
        m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: framebuffers are no longer switched; using one (%u timeouts)", m_Flip.timeouts);
    }
    // 1 枚に決められなかった: 起動のときの失敗と同じように記録を変えてから、自動の戻しと同じ手順で再起動する (書き戻せなければ、
    // 5 秒おきに試す)。記録を変えられなければ、再起動しても繰り返すので、そのまま動かし続ける
    static bool stuckSeen = false;
    if (!stuckSeen && __atomic_load_n(&m_Flip.stuck, __ATOMIC_ACQUIRE)) {
        stuckSeen = true;
        WhileComposerPresents([this, now] {
            m_HdmiGuard.drop(); // 記録はここで決める。ウォッチドッグは動かしたまま、下で再起動する
            HdmiRecordEnv record{*this};
            const bool restart = platform::hdmiRestartRunning(m_HdmiRevert, record, m_HdmiName != nullptr, !m_HdmiUnconfirmed, now);
            m_Logger.Write(FromHdmiMode, LogError, "hdmi_mode: no framebuffer is on the screen; %s",
                           restart ? "restarting" : "hdmi_mode.txt cannot be changed, so not restarting (Ctrl+Alt+Delete restarts)");
            if (!restart) {
                m_HdmiWatchdog = m_HdmiUnconfirmed;
                if (!WatchdogOn()) m_Watchdog.Stop();
            }
        });
    }
}

#else

void CKernel::SetupHdmiMode(const char* text, bool) {
    if (text != nullptr) m_Logger.Write(FromHdmiMode, LogWarning, "hdmi_mode: only on Raspberry Pi 5; ignored");
}
void CKernel::RestoreHdmiMode() {}
void CKernel::EndHdmiGuard() {}
void CKernel::PollHdmiGuard(u64) {}
void CKernel::PauseHdmiGuard() {}
void CKernel::ResumeHdmiGuard() {}
void CKernel::ConfirmHdmiMode() {}
void CKernel::StartHdmiRevert() {}
u8* CKernel::BeginFlip() { return nullptr; } // m_Flip.on は false のままなので、呼ばれない
void CKernel::EndFlip(bool) {}
void CKernel::WaitFlipFromComposer(void*) {}
bool CKernel::WritingShown() const { return false; }
void CKernel::MeasureVsync() {}
u32 CKernel::VsyncLine() const { return 0; }

#endif
