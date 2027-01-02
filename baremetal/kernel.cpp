#include "kernel.h"

#include "fuk_usb.h"
#include "usb_hid.h"
#include "usb_midi_out.h"
#include "platform/display_select.h"
#include "platform/dma_refill.h"
#include "platform/net_files.h"

#if RASPPI == 5
#include <circle/usb/usbmouse.h> // g_pPix68kPtpHandler (#797)
#endif
#include <circle/bcmpropertytags.h>
#include <circle/devicetreeblob.h>
#include <circle/machineinfo.h>
#include <circle/memio.h>
#include <circle/memorymap.h>
#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/usb/usbgamepadps4.h>
#include <circle/usb/usbhid.h>
#include <circle/util.h>

#include "bench/bench_program.h"
#include "build_info.h" // tools/build_baremetal.sh が作る
#include "event_wait.h"

static const char FromKernel[] = "pix68k";

// CTimer::MsDelay() から呼ぶ関数。tools/build_baremetal.sh が、ビルド先に写した Circle の include/circle/timer.h の
// MsDelay() を、これが nullptr でなければこれを呼ぶように書き換える (submodule は変えない)。ScanUsb() の間だけ設定する
extern "C" {
void (*volatile pix68k_msdelay_hook)(unsigned nMilliSeconds) = nullptr;
// 音の出力の DMA (2 つのバッファを交互に送る)。Circle の DMA の割り込みの処理 (tools/circle_dma_patch.sh が書き換えたもの) が、
// 割り込みのたびに pix68k_dma_refill() を呼んで、どのバッファを埋めるかを聞く。決め方は platform/dma_refill.h。
//   pix68k_dma_resyncs  送り終えたバッファの番号を、DMA のレジスタに合わせ直した回数 (割り込みを取りこぼしたときに増える。
//                       取りこぼした回数そのものではない) と、埋めるのが間に合わなかった回数の合計。コア 0 がログに出す
//   pix68k_dma_refill() slot は DMA のチャネルの番号 (0-15) か 16 (PWM / I2S のバッファ)。cs と block は CS と CONBLK_AD の
//                       レジスタの場所。埋めるなら 1 (*done に番号)、埋めないなら 0、読み直しの間のエラーなら 2 を返す
//   pix68k_dma_late()   埋めている間に、DMA がそのバッファを送り始めていた
//   pix68k_dma_refill_reset()  音の出力を始める前に呼ぶ
volatile unsigned pix68k_dma_resyncs = 0;
static platform::DmaRefillState s_DmaRefill[17];

namespace {
struct CircleDmaRegs {
    uintptr cs, block;
    u32 readBlock() { return read32(block); }
    u32 readCs() { return read32(cs); }
    void writeCs(u32 v) { write32(cs, v); }
};
} // namespace

unsigned pix68k_dma_refill(unsigned slot, uintptr cs, uintptr block, u32 intBit, u32 errorBit, const u32* blocks,
                           unsigned n, unsigned counted, unsigned* done, u32* loaded) {
    CircleDmaRegs regs{cs, block};
    PeripheralEntry();
    const unsigned r = platform::dmaRefillOnInterrupt(s_DmaRefill[slot < 16 ? slot : 16], regs, intBit, errorBit, blocks,
                                                      n, counted, done, loaded);
    PeripheralExit();
    if (r & platform::DMA_REFILL_ERROR) return 2;
    if (r & platform::DMA_REFILL_RESYNC) pix68k_dma_resyncs = pix68k_dma_resyncs + 1;
    return (r & platform::DMA_REFILL_FILL) ? 1 : 0;
}

void pix68k_dma_late(void) { pix68k_dma_resyncs = pix68k_dma_resyncs + 1; }

// 音の出力を始める前に呼ぶ: 前に動かしていたときに覚えた値を消す (止めて始め直したときに、合わせ直しと数えないように)
void pix68k_dma_refill_reset(void) {
    EnterCritical();
    for (platform::DmaRefillState& st : s_DmaRefill) st = platform::DmaRefillState();
    LeaveCritical();
}
}

CKernel* CKernel::s_pThis = nullptr;


CKernel::CKernel()
    : m_Screen(m_Options.GetWidth(), m_Options.GetHeight(), DEFAULT_FONT, CCharGenerator::FontFlagsNone,
               ChooseDisplay(m_Options)),
      m_Tee(&m_Serial, &m_Screen, &m_LogRing),
      m_Timer(&m_Interrupt),
      m_Logger(m_Options.GetLogLevel(), &m_Timer),
      m_USBHCI(&m_Interrupt, &m_Timer, TRUE),
      m_EMMC(&m_Interrupt, &m_Timer, &m_ActLED)
#if RASPPI >= 5
      ,
      m_NVMe(&m_Interrupt)
#endif
{
    s_pThis = this;
    // 電源を入れてからの時刻 (Circle が読む ARM のカウンタは、タイマの初期化の前でも読める)。
    // 以前はここで ACT LED を 3 回点滅させていたが、その間 (2.1 秒) 何もせずに待つので、やめた
    m_BootTicks[BootKernel] = CTimer::GetClockTicks64();
}

CKernel::~CKernel() { s_pThis = nullptr; }

boolean CKernel::Initialize() {
    // tools/deploy_pi.sh から起動されたときは、止まってもウォッチドッグで再起動して Linux に戻れるようにする
    m_DeploySeconds = m_Options.GetAppOptionDecimal("pix68k_deploy", 0);
    if (m_DeploySeconds != 0) m_Watchdog.Start(CBcmWatchdog::MaxTimeoutSeconds);

    if (!InitScreen()) {
        // 画面を作れなかったことを UART に残す (ログはまだ初期化していないので、ここで直接書く)
        static const char msg[] =
            "pix68k: cannot create the 32-bit framebuffer"
#if RASPPI >= 5
            "; add framebuffer_depth=32 and framebuffer_ignore_alpha=1 to [pi5] in config.txt"
#endif
            "\n";
        if (m_Serial.Initialize(115200)) m_Serial.Write(msg, sizeof msg - 1);
        return FALSE;
    }
    SetPixelOrderBgr();
    if (!m_Serial.Initialize(115200)) return FALSE;
    // ログは UART に出し、画面にも出す
#if RASPPI <= 3
    m_Tee.WaitWithInterrupts(&m_Serial); // USB のキーやゲームパッドのレポートを取りこぼさないように (#830)
#elif RASPPI == 5
    const TMachineModel model = CMachineInfo::Get()->GetMachineModel();
    if (model == MachineModelCM5 || model == MachineModelCM5Lite) m_Tee.WaitWithInterrupts(&m_Serial);
#endif
    if (!m_Logger.Initialize(&m_Tee)) return FALSE;
    if (!m_Interrupt.Initialize()) return FALSE;
    if (!m_Timer.Initialize()) return FALSE;
    m_BootTicks[BootDevices] = CTimer::GetClockTicks64();
    // Circle は何もしなければ ARM を低いクロックで動かす (Pi 3B+ は 1.4GHz (3B は 1.2GHz) ではなく 600MHz)。
    // X68000 を実時間で動かすため最大 (Pi 4B は 1.5GHz、config.txt に arm_boost=1 があれば 1.8GHz。Pi 400 は 1.8GHz、Pi 5 は 2.4GHz) にする。
    // 温度での調整 (CCPUThrottle::Update()) はしない (既定の 60 度で最低のクロックに落ちてしまう)。
    // 熱くなったときは、Linux のときと同じくファームウェアがクロックを下げるはず (Pi 3B+ の Linux では
    // 60 度で 1.2GHz になった。ベアメタルではまだ確かめていない)。下げたことは ReportCpu() が警告する
    // (ReportSpeed() から 10 秒ごと)
    m_pThrottle = new CCPUThrottle(CPUSpeedMaximum);
    if (m_pThrottle != nullptr) {
        // 要求したクロックは、最初の cpu: の行 (10 秒後) より前から画面の隅の数字に出す (UpdateOsd())
        m_CpuStatus.setMHz = m_pThrottle->GetClockRate() / 1000000;
        m_Logger.Write(FromKernel, LogNotice, "ARM clock: %u MHz (max %u MHz), %u C", m_CpuStatus.setMHz,
                       m_pThrottle->GetMaxClockRate() / 1000000, m_pThrottle->GetTemperature());
    }
    // 1GB より下のヒープの大きさを出すため (ReadHeap())。Circle の CMemorySystem が読むのと同じ値
    {
        CBcmPropertyTags tags;
        TPropertyTagMemory mem;
        if (tags.GetTag(PROPTAG_GET_ARM_MEMORY, &mem, sizeof mem) && mem.nBaseAddress == 0) m_ArmMemBytes = mem.nSize;
    }
#if RASPPI >= 5
    // Pi 5 のファンのコネクタ (Active Cooler など)。Linux と違って誰も回さないので、ここで回す (pi5_fan.h)。
    // まず全開にし、主ループに入ってから ControlFan() が温度で速さを決める
    m_Fan.Initialize(m_Logger, m_Options.GetAppOptionString("pix68k_fan", "auto"), m_Options.GetGPIOFanPin());
#endif
    KeepAlive();
    // USB はここでは初期化しない。装置を探すのに時間がかかる (Pi 3B+ ではハブ 2 段と LAN7800 で 2 秒ほど) ので、
    // X68000 を動かし始めてから ScanUsb() で行う
    MountBootDrive();
    m_BootTicks[BootMounted] = CTimer::GetClockTicks64();
#ifdef PIX68K_OTA
    // tryboot で試している新しい版なら、ウォッチドッグを動かす (固まったら再起動し、config.txt の前の版で起動する。update_menu.cpp)
    StartTrialWatchdog();
#endif
    KeepAlive();
    return TRUE;
}

// USB のホストコントローラを初期化し、つながっている装置を探す。X68000 をコア 1 で動かし始めてから、コア 0 の主ループに
// 入る前に呼ぶ (探している間 (QEMU で約 2.8 秒) もコア 1 は IPL ROM を動かす)。serviceMachine なら、探している間は
// 合成するコアが画面を写し、探している途中の待ち時間 (CTimer::MsDelay()) に、コア 0 はハードディスクのイメージの
// チャンクを読み、書き戻す (WithComposerPresenting())。
// キーボード、マウス、ゲームパッドはこのあと UpdateUsbDevices() で見つかる。あとからつないだものも、Circle の
// プラグアンドプレイで同じように見つかる。2 回目からは何もしない。初期化に失敗しても、SD カードへのログの保存などはそのまま続ける
#if RASPPI >= 4
// Circle の xHCI のドライバ (tools/circle_ufd_patch.sh で書き換えたもの) が、USB-FDD への転送を待つループの中で呼ぶ
extern void (*volatile g_pPix68kXHCIWaitHook)(void);
#endif

void CKernel::ScanUsb(bool serviceMachine) {
    if (m_UsbStarted) return;
    m_UsbStarted = true;
#if RASPPI >= 4
    // USB-FDD への転送を待つ間 (長くて 30 秒) もウォッチドッグを延ばす (RealFloppyWaitHook())。USB の装置を探す前に
    // 登録して、外さない: USB-FDD の Configure() は、ここでの最初の探索、USB メモリを待つ FinishBootDrive()、
    // あとからつないだときの UpdatePlugAndPlay() のどこからでも呼ばれる (fd0= / fd1= に USB-FDD を書いていなくても)。
    // Pi 3 の DWHCI には、この待ちの時間切れも呼び出し口もない
    g_pPix68kXHCIWaitHook = &CKernel::RealFloppyWaitHook;
#endif
    KeepAlive();
    // DualShock 4 のタッチパッドを、Circle がマウスにしないようにする: DualSense や Bluetooth と同じに、pix68k で扱う
    // (UpdatePadTouch())。mouse1 を取られて、USB マウスが使えなくなることもなくなる
    CUSBGamePadPS4Device::DisableTouchpad();
#if RASPPI == 5
    // USB のタッチパッド (#797)。cmdline.txt の pix68k_touchpad=touchpad は、機器にマウスの形へ切り替えるように頼まず、指の位置から
    // pix68k がマウスの動きを作る。pix68k_touchpad_speed= は、そのときの速さ (%)
    m_PtpMouse.setSpeed((int)m_Options.GetAppOptionDecimal("pix68k_touchpad_speed", 100));
    g_nPix68kPtpMode = strcmp(m_Options.GetAppOptionString("pix68k_touchpad", "mouse"), "touchpad") == 0 ? 3 : 0;
    g_pPix68kPtpHandler = &CKernel::PtpReportHandler;
#endif
    // 音量のキー (Consumer Control。#805)。USB の割り込みから呼ばれる
    static_assert(MaxKeyboards + usb_hid::MAX_INTERFACES <= platform::VolumeKeyState::SOURCES, "VolumeKeyState::SOURCES");
    usb_hid::Install([](int index, u8 down) { s_pThis->m_VolumeKeys.set(MaxKeyboards + index, down); });
    auto scan = [this] {
        m_UsbOk = m_USBHCI.Initialize();
        if (!m_UsbOk) m_Logger.Write(FromKernel, LogError, "USB: initialize failed");
        KeepAlive();
        LogBootTime(BootUsb, "USB devices scanned");
    };
    if (serviceMachine && m_pEmulator != nullptr) {
        WithComposerPresenting([&] {
            scan();
            // 最初の UpdatePlugAndPlay() は、探している間にたまったハブのポートの変化を処理し、キーボードなどを
            // 登録する (QEMU で 0.1 秒ほど)。これも合成するコアが画面を写している間に済ませる
            UpdateUsbDevices();
        });
        m_Logger.Write(FromKernel, LogNotice, "screen: %u frames shown by the composing core during the USB scan",
                       m_pEmulator->framesSelfPresented());
    } else {
        scan();
    }
}

// ScanUsb() の間の CTimer::MsDelay()。待つ間、コア 0 の仕事 (ServiceDuringUsbScan()) を回す。
// コア 0 のタスクの段階で、割り込みを止めていないときだけ (SD カードや NVMe の読み込みを割り込みの中や、
// スピンロックを持ったままで行わないため)。入れ子にはしない。そうでなければふつうに待つ。
// 頼まれた時間は下限で、ServiceDisks() が SD カードを読み書きしている間はそれより長く待つことがある
// (Circle の DWHCI の WaitForBit() などは MsDelay(1) を回数で数えるので、そのタイムアウトも同じだけ延びる。
// 待つ時間が短くなることはないので、USB の装置の扱いには影響しない)
// boot ドライブが USB メモリのときは、ここからはイメージを読み書きしない (ServiceDuringUsbScan() を参照)
void CKernel::UsbScanDelay(unsigned ms) {
    CKernel* k = s_pThis;
    // IRQ を止めているか (AArch64 は DAIF の I、AArch32 は CPSR の I。どちらも bit 7)
#if AARCH == 64
    u64 daif;
    asm volatile("mrs %0, daif" : "=r"(daif));
#else
    u32 daif;
    asm volatile("mrs %0, cpsr" : "=r"(daif));
#endif
    if (k == nullptr || k->m_InScanDelay || CMultiCoreSupport::ThisCore() != 0 ||
        CurrentExecutionLevel() != TASK_LEVEL || (daif & (1u << 7)) != 0) {
        CTimer::SimpleMsDelay(ms);
        return;
    }
    k->m_InScanDelay = true;
    const u64 end = CTimer::GetClockTicks64() + (u64)ms * (CLOCKHZ / 1000);
    for (u64 now = CTimer::GetClockTicks64(); now < end; now = CTimer::GetClockTicks64()) {
        k->ServiceDuringUsbScan(true);
        // することがなくても回り続けないよう、少し待つ (最大 0.2ms)
        now = CTimer::GetClockTicks64();
        if (now < end) {
            const u64 left = (end - now) / (CLOCKHZ / 1000000);
            k->IdleUntil(now + (left < 200 ? left + 1 : 200));
        }
    }
    k->m_InScanDelay = false;
}

// 32 ビットの画素の並びを、Circle が前提にしている ARGB8888 (メモリ上は B, G, R, A の順) に揃える。
// Pi のファームウェアのメールボックスの「Set pixel order」(0x00048006) は 0 = BGR、1 = RGB で、
// 実機のファームウェアは何もしなければ BGR なので (Circle は設定せずに COLOR32 で赤を bit 16-23 に置いている)、
// 実機では何も変わらない。QEMU (raspi3b) は何もしなければ RGB として表示し、赤と青が入れ替わるので、明示的に設定する。
// 対応していないファームウェアでは失敗するが、そのときはそのまま進む
void CKernel::SetPixelOrderBgr() {
    TPropertyTagSimple tag;
    tag.nValue = 0; // BGR
    CBcmPropertyTags tags;
    if (!tags.GetTag(0x00048006, &tag, sizeof tag, 4)) m_PixelOrderResult = -1;
    else m_PixelOrderResult = (int)tag.nValue;
}

// フレームバッファを作る。カーネルのオプション pix68k_gpu_scale=N (縦横とも N 倍) か pix68k_gpu_scale=AxB (横 A 倍、
// 縦 B 倍。1 から 4) があれば、フレームバッファを表示の大きさ (width= / height=、なければファームウェアの表示の大きさ)
// の 1/A x 1/B にし、表示の大きさへの拡大はファームウェア (GPU) に任せる。X68000 の画面を写すときの拡大がその分
// 小さくなり、フレームバッファに書く量が減る (1920x1080 で pix68k_gpu_scale=2 なら、768x512 の画面は 1536x1024 では
// なく 768x512 を書く)。GPU の拡大はファームウェアの設定 (config.txt の scaling_kernel) で補間するので、ドットが
// にじむことがある。表示の大きさが割り切れないか、768x512 が入らなくなるときは使わない (ログに出す)。
// ログはまだ使えないので、結果は m_GpuScaleNote に置き、Run() がログに出す
//
// Raspberry Pi 2 では、オプションがなければ pix68k_gpu_scale=2 として扱う (#302)。1920x1080 に実寸で書くと、256x256 の
// 画面は 1536x1024 に拡大して書くことになり、書き込みだけで 1 フレームに最大 23ms (合成と合わせて 26ms) かかって間に合わないことがあった (グラディウス II の
// 68000 16MHz)。2 倍を GPU に任せると 10.7ms に収まった。表示の大きさが合わなくて使えないとき (1280x720 など) は、
// オプションを書いていなければ警告を出さずに、ふつうのフレームバッファにする。やめるには pix68k_gpu_scale=1 と書く
boolean CKernel::InitScreen() {
    const char* opt = m_Options.GetAppOptionString("pix68k_gpu_scale", nullptr);
#if RASPPI <= 2
    if (opt == nullptr) {
        opt = "2";
        m_GpuScaleByDefault = true;
    }
#endif
    if (opt == nullptr) return m_Screen.Initialize();
    unsigned gx = 0, gy = 0;
    const char* p = opt;
    while (*p >= '0' && *p <= '9') gx = gx * 10 + (unsigned)(*p++ - '0');
    if (*p == 'x') {
        p++;
        while (*p >= '0' && *p <= '9') gy = gy * 10 + (unsigned)(*p++ - '0');
    } else {
        gy = gx;
    }
    if (*p != 0 || gx < 1 || gx > 4 || gy < 1 || gy > 4) {
        m_GpuScaleNote = GpuScaleBadOption;
        return m_Screen.Initialize();
    }
    unsigned w = m_Options.GetWidth(), h = m_Options.GetHeight();
    if (w == 0 || h == 0) {
        TPropertyTagDisplayDimensions dim;
        CBcmPropertyTags tags;
        if (!tags.GetTag(PROPTAG_GET_DISPLAY_DIMENSIONS, &dim, sizeof dim)) {
            if (!m_GpuScaleByDefault) m_GpuScaleNote = GpuScaleNoDisplay;
            return m_Screen.Initialize();
        }
        w = dim.nWidth;
        h = dim.nHeight;
    }
    m_GpuDisplayW = w;
    m_GpuDisplayH = h;
    if (w % gx != 0 || h % gy != 0 || w / gx < (unsigned)platform::kScaleBoxW || h / gy < (unsigned)platform::kScaleBoxH) {
        if (!m_GpuScaleByDefault) m_GpuScaleNote = GpuScaleDoesNotFit;
        return m_Screen.Initialize();
    }
    // CScreenDevice::Resize() は、まだ作っていなければ作るだけ (Initialize() と同じ)。作るときの大きさを書き換えるので、
    // 失敗したら元の大きさ (width= / height=。なければ 0 で、Circle が表示の大きさにする) を渡して作り直す
    // (Initialize() では縮めた大きさのままになる)。それも失敗すれば、元の大きさでも作れないので FALSE を返す
    if (!m_Screen.Resize(w / gx, h / gy)) {
        m_GpuScaleNote = GpuScaleFailed;
        return m_Screen.Resize(m_Options.GetWidth(), m_Options.GetHeight());
    }
    m_GpuScaleX = (int)gx;
    m_GpuScaleY = (int)gy;
    m_GpuScaleNote = GpuScaleOn;
    return TRUE;
}

// 画面を出す口を選ぶ (#329。選び方は platform/display_select.h)。m_Screen を作る前 (CKernel のコンストラクタの
// 初期化の並び) に呼ぶので、ログはまだ使えない。結果は s_Display に置き、LogDisplay() がログに出す。
// Circle の画面の番号を返し、ファームウェアの「いまの画面」もその番号にしておく (InitScreen() などが、番号を
// 指定しないメールボックスの要求 (表示の大きさ、オーバースキャン、画素の並び) を送るため)
CKernel::DisplayChoice CKernel::s_Display;

#if RASPPI >= 4
// メールボックスのタグを 1 つ送り、ファームウェアが応答したか (長さの語の最上位ビット) まで見る。Circle の
// CBcmPropertyTags::GetTag() はこのビットを消して長さが 0 でないことだけを見るので、ファームウェアが知らない
// タグでも、送った値がそのまま返って成功になる (Get display ID なら「ID = 番号」に見える)
static bool GetAnsweredTag(CBcmPropertyTags& tags, u32 tagId, void* tag, unsigned tagSize, unsigned requestSize,
                           unsigned minResponse) {
    TPropertyTag* h = (TPropertyTag*)tag;
    h->nTagId = tagId;
    h->nValueBufSize = tagSize - sizeof(TPropertyTag);
    h->nValueLength = requestSize & ~VALUE_LENGTH_RESPONSE;
    if (!tags.GetTags(tag, tagSize)) return false;
    return (h->nValueLength & VALUE_LENGTH_RESPONSE) != 0 && (h->nValueLength & ~VALUE_LENGTH_RESPONSE) >= minResponse;
}
#endif

unsigned CKernel::ChooseDisplay(CKernelOptions& options) {
    DisplayChoice& c = s_Display;
    c.optText = options.GetAppOptionString("pix68k_display", nullptr);
    c.opt = platform::parseDisplayOption(c.optText);
#if RASPPI >= 4
    c.n = CBcmFrameBuffer::GetNumDisplays();
    const unsigned n = c.n < platform::MAX_DISPLAYS ? c.n : platform::MAX_DISPLAYS;
    CBcmPropertyTags tags;
    // 画面が 1 つでも、どの口かをログに出すために聞く (選ぶのは 2 つ以上のときだけ)
    for (unsigned i = 0; i < n; i++) {
        platform::DisplayInfo& d = c.info[i];
        // Get display ID (0x00040016): 番号を渡すと、口の ID (HDMI0 は 2、HDMI1 は 7) が返る
        TPropertyTagSimple id;
        id.nValue = i;
        d.idKnown = GetAnsweredTag(tags, 0x00040016, &id, sizeof id, 4, 4);
        d.id = id.nValue;
        if (!d.idKnown) continue;
        // Get EDID block display (0x00030023): 口の ID を渡して、その口のモニタの EDID の 0 番のブロックを読む。
        // 2 つめの語は、送るときは口の ID、返るときは状態 (0 が成功)。Pi 400J のモニタのない口では、タグは成功の
        // まま状態が 0xFFFFFFFE になり、EDID の頭の 8 バイト (00 FF FF FF FF FF FF 00) も入らなかった
        struct {
            TPropertyTag Tag;
            u32 nBlock;
            u32 nDisplayOrStatus;
            u8 Edid[128];
        } PACKED edid;
        edid.nBlock = 0;
        edid.nDisplayOrStatus = d.id;
        memset(edid.Edid, 0, sizeof edid.Edid);
        static const u8 head[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
        d.edid = GetAnsweredTag(tags, 0x00030023, &edid, sizeof edid, 8, 8) && edid.nDisplayOrStatus == 0 &&
                 memcmp(edid.Edid, head, sizeof head) == 0;
    }
    c.index = platform::pickDisplay(c.info, n, c.opt, c.why);
    if (n > 1) {
        TPropertyTagSimple select;
        select.nValue = c.index;
        tags.GetTag(PROPTAG_SET_DISPLAY_NUM, &select, sizeof select, 4);
    }
#endif
    return c.index;
}

// ChooseDisplay() の結果をログに出す
void CKernel::LogDisplay() {
    const DisplayChoice& c = s_Display;
    if (c.opt == platform::DisplayOption::INVALID)
        m_Logger.Write(FromKernel, LogWarning, "pix68k_display=%s: use auto, hdmi0 or hdmi1; using auto", c.optText);
#if RASPPI >= 4
    // hdmi0 / hdmi1 を書いたのに、その口が数えられていなかった (画面が 1 つ、または口の ID が分からない)
    if ((c.opt == platform::DisplayOption::HDMI0 || c.opt == platform::DisplayOption::HDMI1) &&
        c.why != platform::DisplayPick::OPTION)
        m_Logger.Write(FromKernel, LogWarning, "pix68k_display=%s: the firmware does not report that port; using auto",
                       c.optText);
    if (c.n <= 1) {
        m_Logger.Write(FromKernel, LogNotice, "screen: the firmware reports %u display; using display 0 (%s%s)", c.n,
                       platform::displayIdName(c.info[0].idKnown, c.info[0].id), c.info[0].edid ? ", monitor" : "");
        return;
    }
#else
    if (c.optText != nullptr && c.opt != platform::DisplayOption::AUTO && c.opt != platform::DisplayOption::INVALID)
        m_Logger.Write(FromKernel, LogWarning, "pix68k_display=%s: only on Raspberry Pi 4 / 400 / 5; ignored", c.optText);
    if (c.n <= 1) return;
#endif
    CString list;
    const unsigned n = c.n < platform::MAX_DISPLAYS ? c.n : platform::MAX_DISPLAYS;
    for (unsigned i = 0; i < n; i++) {
        CString one;
        one.Format("%s%u=%s%s", i ? ", " : "", i, platform::displayIdName(c.info[i].idKnown, c.info[i].id),
                   c.info[i].edid ? " (monitor)" : "");
        list.Append(one);
    }
    m_Logger.Write(FromKernel, LogNotice, "screen: display %u (%s) of %u: %s", c.index,
                   platform::displayIdName(c.info[c.index].idKnown, c.info[c.index].id), c.n,
                   platform::displayPickName(c.why));
    m_Logger.Write(FromKernel, LogNotice, "screen: displays %s", (const char*)list);
}

// InitScreen() の結果をログに出す
void CKernel::LogGpuScale() {
    switch (m_GpuScaleNote) {
    case GpuScaleOff:
        break;
    case GpuScaleOn:
        m_Logger.Write(FromKernel, LogNotice,
                       "screen: pix68k_gpu_scale: framebuffer %ux%u, scaled x%d y%d by the GPU to %ux%u "
                       "(scaling_kernel=8 in config.txt for nearest neighbour)%s",
                       m_Screen.GetWidth(), m_Screen.GetHeight(), m_GpuScaleX, m_GpuScaleY, m_GpuDisplayW, m_GpuDisplayH,
                       m_GpuScaleByDefault ? "; the default on Raspberry Pi 2 (pix68k_gpu_scale=1 turns it off)" : "");
        break;
    case GpuScaleBadOption:
        m_Logger.Write(FromKernel, LogWarning, "screen: pix68k_gpu_scale: use N or AxB (1 to 4); not scaled by the GPU");
        break;
    case GpuScaleNoDisplay:
        m_Logger.Write(FromKernel, LogWarning, "screen: pix68k_gpu_scale: display size unknown; not scaled by the GPU");
        break;
    case GpuScaleDoesNotFit:
        m_Logger.Write(FromKernel, LogWarning,
                       "screen: pix68k_gpu_scale: display %ux%u is not divisible or 768x512 does not fit; "
                       "not scaled by the GPU",
                       m_GpuDisplayW, m_GpuDisplayH);
        break;
    case GpuScaleFailed:
        m_Logger.Write(FromKernel, LogWarning, "screen: pix68k_gpu_scale: framebuffer not allocated; not scaled by the GPU");
        break;
    }
}

// ファームウェアのオーバースキャン (メールボックスの「Get overscan」0x0004000a。上、下、左、右の画素数) をログに出す。
// config.txt に disable_overscan=1 がないと、ファームウェアは 1920x1080 などの HDMI のモードで上下左右を空け
// (1824x984 など)、Circle が決めるフレームバッファもその分小さくなる。X68000 の画面が小さくなる (video_scale=integer では
// 768x512 の 2 倍の 1536x1024 が入らず、拡大しなくなる) ので、そのときは disable_overscan=1 を書くよう出す。読めなければ (QEMU など) 何もしない
void CKernel::LogOverscan() {
    struct {
        TPropertyTag Tag;
        u32 top, bottom, left, right;
    } tag;
    CBcmPropertyTags tags;
    if (!tags.GetTag(0x0004000a, &tag, sizeof tag)) {
        m_Logger.Write(FromKernel, LogNotice, "screen: overscan unknown");
        return;
    }
    if (tag.top == 0 && tag.bottom == 0 && tag.left == 0 && tag.right == 0) {
        m_Logger.Write(FromKernel, LogNotice, "screen: overscan off");
        return;
    }
    m_Logger.Write(FromKernel, LogWarning,
                   "screen: overscan on (top %u, bottom %u, left %u, right %u); add disable_overscan=1 to config.txt "
                   "to use the whole screen",
                   tag.top, tag.bottom, tag.left, tag.right);
}

// HDMI の実際の周期を測る。frames 枚分ほど (55.5Hz なら frames x 18ms) 起動が止まる。
// cmdline の pix68k_vsync_measure=<フレーム数> (1〜3000) で長く測ってログに詳しく出す (Run())。vsync_lock=on なら、
// X68000 を動かす前に短く (kVsyncLockFrames) 測る (SetupVsyncLock())。
// 画面の今の行の番号を読み続け、番号が減ったところをフレームの境目として数える。
// Pi 2〜4 は、画面を読み出す回路の 3 つのチャンネルを読む。行の番号が動いているチャンネル (境目の間隔が 8〜50ms) が
// 1 つだけなら、それを vsync_lock=on に使う (m_Vsync。Pi 4 の HDMI0 はチャンネル 1 だった)。行の番号の最大と、
// 最大のまま止まっている時間 (帰線) も測る (写し始めてよい区間を決める。platform::vsyncWindowFor())。
// verbose なら、同じレジスタのほかのビットの変わる間隔も出す。
// Pi 5 は、画面の口ごとに ScanLinePi5() (hdmi_rate.cpp) で読む (チャンネル 0 が HDMI0、1 が HDMI1)。
// Pi 5 のファームウェアは何もつないでいない HDMI も 640x480 で動かしているので、動いているチャンネルの数では決めず、
// 画面を出している口 (s_Display) のチャンネルを使う。
// Pi Zero / Pi 1 は、メールボックスの「Wait for vsync」(Circle の PROPTAG_WAIT_FOR_VSYNC、0x0004800e) で測るだけ
// (vsync_lock=on には使わない。Pi 5 のファームウェアはこのタグに待たずに応えるので使えない)。
// 周期は最初と最後の境目の間を数で割ったもの (時刻は CTimer の 1us の刻み。HDMI のクロックと同じ水晶から作られる)
namespace {
struct VsyncCounter {
    u64 first = 0, last = 0, minUs = ~(u64)0, maxUs = 0;
    unsigned events = 0;
    void hit(u64 now) {
        if (events != 0) {
            const u64 d = now - last;
            if (d < minUs) minUs = d;
            if (d > maxUs) maxUs = d;
        } else {
            first = now;
        }
        last = now;
        events++;
    }
    // 周期 (ns)。2 回以上なければ 0
    u32 periodNs() const {
        if (events < 2) return 0;
        const unsigned n = events - 1;
        return (u32)(((last - first) * 1000 + n / 2) / n);
    }
};
} // namespace

void CKernel::MeasureVsync(unsigned frames, bool verbose) {
    if (frames > 3000) frames = 3000;
    auto report = [this](const char* what, const VsyncCounter& c) {
        if (c.events < 2) return;
        const unsigned n = c.events - 1;
        const u64 total = c.last - c.first;
        const u64 hz1e4 = total == 0 ? 0 : ((u64)n * 10000000000ull + total / 2) / total;
        const u32 periodNs = c.periodNs();
        m_Logger.Write(FromKernel, LogNotice,
                       "vsync: %s: %u frames in %u us: %u.%04u Hz (period %u.%03u us; interval %u..%u us)", what, n,
                       (unsigned)total, (unsigned)(hz1e4 / 10000), (unsigned)(hz1e4 % 10000), periodNs / 1000,
                       periodNs % 1000, (unsigned)c.minUs, (unsigned)c.maxUs);
    };
#if RASPPI >= 2
#if RASPPI >= 5
    constexpr unsigned kChannels = 2, kFields = 1;
    // 画面を出している口 (ChooseDisplay() が選んだ画面の口の ID。2 が HDMI0 でチャンネル 0、7 が HDMI1 でチャンネル 1) を決める。
    // 動いているチャンネルの数では決めない (ファームウェアは何もつないでいない HDMI も動かしている)。画面が 2 つあるとき、口が
    // 分からないか HDMI でないとき、行の番号の読み方を確かめていない口か版のチップのときは、使わない。
    // 使わない口のレジスタは読まない (動いているか分からないため)
    const char* pi5Why = nullptr;
    int want = -1;
    {
        const DisplayChoice& dc = s_Display;
        const platform::DisplayInfo* di = dc.index < platform::MAX_DISPLAYS ? &dc.info[dc.index] : nullptr;
        if (dc.n > 1) pi5Why = "more than one display";
        else if (di == nullptr || !di->idKnown) pi5Why = "the display port is not known";
        else if (di->id != 2 && di->id != 7) pi5Why = "the display is not HDMI";
        else if (ScanLinePi5(di->id == 2 ? 0 : 1) < 0) pi5Why = "this HDMI port or this revision of the BCM2712 is not supported";
        else want = di->id == 2 ? 0 : 1;
    }
    auto readLine = [want](unsigned ch) { return (int)ch == want ? readScanLine(ch + 1) : 0u; };
    static const unsigned kShift[4] = {0, 0, 0, 0};
    static const u32 kMask[4] = {~0u, 0, 0, 0};
    static const char* const kField[4] = {"line wrap", "", "", ""};
#else
    constexpr unsigned kChannels = 3, kFields = 1;
    constexpr uintptr lineBase = ARM_IO_BASE + 0x400000;
    static const unsigned kStat[3] = {0x48, 0x58, 0x68};
    auto readLine = [](unsigned ch) { return read32(lineBase + kStat[ch]); };
    static const unsigned kShift[4] = {0, 0, 0, 0};
    static const u32 kMask[4] = {kScanLineMask, 0, 0, 0};
    static const char* const kField[4] = {"line wrap", "", "", ""};
#endif
    static const char kChannelName[] = "channel %u";
    VsyncCounter c[3][4];
    u32 prev[3][4];
    u32 maxLine[3] = {0, 0, 0};
    u64 idleUs[3] = {0, 0, 0}; // 最初の境目のあと、行の番号が最大のまま止まっていた時間
    for (unsigned ch = 0; ch < kChannels; ch++) {
        const u32 raw = readLine(ch);
        for (unsigned f = 0; f < kFields; f++) prev[ch][f] = (raw >> kShift[f]) & kMask[f];
    }
#if RASPPI <= 4
    if (verbose)
        m_Logger.Write(FromKernel, LogNotice, "vsync: display control %08X, line registers %08X %08X %08X", read32(lineBase),
                       readLine(0), readLine(1), readLine(2));
#endif
    // 速く変わるビットで早く終わらないよう、時間で区切る (55.5Hz なら約 frames 枚分の frames x 18ms)
    const u64 start = CTimer::GetClockTicks64();
    const u64 limit = start + (u64)frames * 18000;
    u64 lastKeep = start, prevNow = start;
    for (;;) {
        const u64 now = CTimer::GetClockTicks64();
        if (now >= limit) break;
        for (unsigned ch = 0; ch < kChannels; ch++) {
            const u32 raw = readLine(ch);
            const u32 line = raw & kMask[0];
            if (c[ch][0].events != 0 && line == maxLine[ch] && prev[ch][0] == line) idleUs[ch] += now - prevNow;
            if (line > maxLine[ch]) maxLine[ch] = line;
            for (unsigned f = 0; f < kFields; f++) {
                const u32 v = (raw >> kShift[f]) & kMask[f];
                const bool edge = f == 0 ? v < prev[ch][f] : v != prev[ch][f];
                prev[ch][f] = v;
                if (edge) c[ch][f].hit(now);
            }
        }
        prevNow = now;
        if (now - lastKeep > 500000) {
            KeepAlive();
            lastKeep = now;
        }
    }
    // 行の番号が戻る間隔が 8〜50ms で、そろっている (最大と最小の差が周期の 1/8 未満) チャンネルを探す
    int found = -1, active = 0;
    for (unsigned ch = 0; ch < kChannels; ch++) {
        const VsyncCounter& v = c[ch][0];
        const u32 p = v.periodNs();
        if (v.events < 3 || p < 8000000 || p > 50000000 || (v.maxUs - v.minUs) * 1000 * 8 >= p) continue;
        active++;
        found = (int)ch;
    }
#if RASPPI >= 5
    // Pi 5: 画面を出している口のチャンネルだけを見る (上で選んだ want)。周期がそろっていなければ使わない
    {
        if (pi5Why == nullptr) {
            const VsyncCounter& v = c[want][0];
            const u32 p = v.periodNs();
            if (v.events < 3 || p < 8000000 || p > 50000000 || (v.maxUs - v.minUs) * 1000 * 8 >= p)
                pi5Why = "the channel of the display has no steady frame rate";
        }
        active = pi5Why == nullptr ? 1 : 0;
        found = want;
    }
#endif
    if (active == 1) {
        const VsyncCounter& v = c[found][0];
#if RASPPI >= 5
        m_Vsync.reg = (uintptr)found + 1; // readScanLine() に渡す値
#else
        m_Vsync.reg = lineBase + kStat[found];
#endif
        m_Vsync.channel = (unsigned)found;
        m_Vsync.periodNs = v.periodNs();
        m_Vsync.maxLine = maxLine[found];
        m_Vsync.idleNs = (u32)(idleUs[found] * 1000 / (v.events - 1));
        m_Vsync.window = platform::vsyncWindowFor(m_Vsync.maxLine, m_Vsync.idleNs);
        const u32 activeNs = m_Vsync.periodNs > m_Vsync.idleNs ? m_Vsync.periodNs - m_Vsync.idleNs : m_Vsync.periodNs;
        m_Vsync.lineNs = activeNs / (m_Vsync.maxLine + 1);
        const u64 hz1e4 = ((u64)10000000000000ull + m_Vsync.periodNs / 2) / m_Vsync.periodNs;
        CString channelName;
        channelName.Format(kChannelName, (unsigned)found);
        m_Logger.Write(FromKernel, LogNotice,
                       "vsync: HDMI %u.%04u Hz (period %u.%03u us, %u frames; %s, lines 0..%u, at line %u for %u us "
                       "per frame; copying from line %u)",
                       (unsigned)(hz1e4 / 10000), (unsigned)(hz1e4 % 10000), m_Vsync.periodNs / 1000,
                       m_Vsync.periodNs % 1000, v.events - 1, (const char*)channelName, m_Vsync.maxLine, m_Vsync.maxLine,
                       m_Vsync.idleNs / 1000, m_Vsync.window.endLine);
    } else {
#if RASPPI >= 5
        m_Logger.Write(FromKernel, LogWarning, "vsync: %s", pi5Why);
#else
        m_Logger.Write(FromKernel, LogWarning, "vsync: %s", active == 0 ? "no display channel with a steady frame rate"
                                                                         : "more than one display channel active");
#endif
    }
    if (verbose) {
        for (unsigned ch = 0; ch < kChannels; ch++) {
            for (unsigned f = 0; f < kFields; f++) {
                if (c[ch][f].events < 2) continue;
                CString name, what;
                name.Format(kChannelName, ch);
                what.Format("%s %s", (const char*)name, kField[f]);
                report(what, c[ch][f]);
            }
#if RASPPI >= 5
            if (c[ch][0].events >= 2)
                m_Logger.Write(FromKernel, LogNotice, "vsync: channel %u: lines 0..%u, at the last line for %u us per frame", ch,
                               maxLine[ch], (unsigned)(idleUs[ch] / (c[ch][0].events - 1)));
#endif
        }
    }
#else
    CBcmPropertyTags tags;
    TPropertyTagSimple dummy;
    if (!tags.GetTag(PROPTAG_WAIT_FOR_VSYNC, &dummy, sizeof dummy)) {
        m_Logger.Write(FromKernel, LogNotice, "vsync: mailbox wait for vsync unsupported");
        return;
    }
    VsyncCounter c;
    c.hit(CTimer::GetClockTicks64());
    for (unsigned i = 0; i < frames; i++) {
        if (!tags.GetTag(PROPTAG_WAIT_FOR_VSYNC, &dummy, sizeof dummy)) break;
        c.hit(CTimer::GetClockTicks64());
        if ((i & 63) == 0) KeepAlive();
    }
    (void)verbose;
    report("mailbox", c);
#endif
}

// deploy のときと、tryboot で更新を試しているときは、初期化の途中でもウォッチドッグを延長する (初期化全体が 15 秒を超えても
// リセットされないように)
void CKernel::KeepAlive() {
    if (WatchdogOn()) m_Watchdog.Start(CBcmWatchdog::MaxTimeoutSeconds);
}

// NVMe (Pi 5 だけ) と SD カードの boot パーティション (FAT) をマウントし、読み書きするドライブ (boot ドライブ) を仮に決める。
// 選び方は platform/boot_drive.h。deploy のときは、deploy_pi.sh が cmdline の pix68k_id と同じ値を /pix68k/id.txt に
// 書いているので、値が一致するドライブを選ぶ (別の FAT のディスクがつながっていても、起動元にログを書くため)。
// USB メモリは USB の装置を探してからでないと使えないので、ここでは見ない。NVMe と SD カードで決まらなければ、
// Run() が FinishBootDrive() で USB メモリを探して決め直す。
// cmdline.txt の pix68k_drive=sd / nvme / usb で、使うドライブを 1 つに決められる (ほかのドライブは初期化しない)
// USB メモリは Circle の umsd1〜umsd3。Circle の FatFs (addon/fatfs/diskio.cpp) が USB: / USB2: / USB3: に割り当てている
static const char* const kBootDriveNames[platform::BOOT_DRIVES] = {"NVME:", "SD:", "USB:", "USB2:", "USB3:"};
static const char* const kUsbDeviceNames[platform::BOOT_USB_DRIVES] = {"umsd1", "umsd2", "umsd3"};

void CKernel::MountBootDrive() {
    m_WantId = m_Options.GetAppOptionDecimal("pix68k_id", 0);
    const char* opt = m_Options.GetAppOptionString("pix68k_drive", nullptr);
    m_DriveOption = platform::parseBootDriveOption(opt);
    if (m_DriveOption == platform::BootDriveOption::INVALID)
        m_Logger.Write(FromKernel, LogWarning, "pix68k_drive=%s: use auto, sd, nvme or usb; using auto", opt);
#if RASPPI >= 5
    if (platform::bootDriveAllowed(m_DriveOption, platform::BOOT_NVME) && m_NVMe.Initialize()) {
        FRESULT r = f_mount(&m_NvmeFs, "NVME:", 1);
        if (r == FR_OK) ProbeBootDrive(platform::BOOT_NVME);
        else {
            // f_mount(..., 1) は失敗しても FATFS の登録を残すので、外しておく
            f_unmount("NVME:");
            m_Logger.Write(FromKernel, LogWarning, "NVMe: mount failed (FRESULT %d)", (int)r);
        }
    }
#endif
    // deploy で NVMe の値が一致したら、SD カードは初期化しない
    const platform::BootDriveState& nvme = m_Drives[platform::BOOT_NVME];
    const bool nvmeMatched = m_WantId != 0 && nvme.mounted && nvme.id == m_WantId;
    if (platform::bootDriveAllowed(m_DriveOption, platform::BOOT_SD) && !nvmeMatched && m_EMMC.Initialize()) {
        FRESULT r = f_mount(&m_SdFs, "SD:", 1);
        if (r == FR_OK) ProbeBootDrive(platform::BOOT_SD);
        else {
            f_unmount("SD:"); // 失敗しても FATFS の登録が残るので外す
            m_Logger.Write(FromKernel, LogWarning, "SD card: mount failed (FRESULT %d)", (int)r);
        }
    }
    SelectBootDrive();
}

// マウントできたドライブに /pix68k のディレクトリがあるかと、/pix68k/id.txt の値を調べる
void CKernel::ProbeBootDrive(int drive) {
    platform::BootDriveState& d = m_Drives[drive];
    d.mounted = true;
    CString path;
    path.Format("%s/pix68k", kBootDriveNames[drive]);
    FILINFO fi;
    d.hasDir = f_stat(path, &fi) == FR_OK && (fi.fattrib & AM_DIR) != 0;
    d.id = d.hasDir ? ReadDeployId(kBootDriveNames[drive]) : 0;
}

void CKernel::SelectBootDrive() {
    const int pick = platform::pickBootDrive(m_Drives, m_WantId, m_DriveOption);
    m_BootDrive = pick < 0 ? nullptr : kBootDriveNames[pick];
    m_BootOnUsb = platform::isUsbBootDrive(pick);
    m_BootUsbFs = m_BootOnUsb ? &m_UsbFs[pick - platform::BOOT_USB] : nullptr;
}

// NVMe と SD カードで boot ドライブが決まらなければ (どちらもないか、/pix68k がない。pix68k_drive=usb のときも)、
// USB の装置を探し、USB メモリ (Circle の umsd1〜umsd3。FatFs の "USB:"、"USB2:"、"USB3:") のそれぞれの最初の FAT の
// パーティションをマウントして、boot ドライブを決め直す (USB メモリが 2 本以上あれば、/pix68k (deploy のときは
// /pix68k/id.txt の値) で選ぶ)。選ばなかった USB メモリはアンマウントする。決まったドライブをログに出す。
// USB の装置は、ふだんは X68000 を動かし始めてから探すが (ScanUsb())、このときは ROM を読む前に探す (起動はその分
// 遅くなる)。NVMe か SD カードに /pix68k があれば USB メモリは探さず、探す時期も変わらない。
// USB メモリは、つないでから使えるようになるまで時間がかかるものがあり、ハブの先のものは直結のものより遅れて出てくる
// ので、探し終えたあとも、規則で決まる USB メモリ (/pix68k があるか、deploy の値が一致する) が出てくるか、USB メモリが
// 出てきて装置の構成が 0.5 秒変わらなくなるまで待つ (長くても cmdline.txt の pix68k_usb_wait=ミリ秒。既定 2000)。
// 待つ間は Circle のプラグアンドプレイの処理だけを回し、
// キーボードなどの登録は、pix68k.cfg を読んだあとの UpdateUsbDevices() に任せる (m_UsbDevicesPending)
// USB メモリが削除されたときの通知 (CDevice::RegisterRemovedHandler())。FinishBootDrive() の見張りに知らせる
static void UsbDriveRemoved(CDevice*, void* context) { static_cast<platform::UsbSlotWatch*>(context)->gone = true; }

void CKernel::FinishBootDrive() {
    if (platform::needUsbDrive(m_Drives, m_WantId, m_DriveOption)) {
        const u64 t0 = CTimer::GetClockTicks64();
        ScanUsb(false);
        // 待つ時間は、探し終えてから数える (探すだけで Pi 3B+ は 2 秒ほどかかる)
        const u64 scanned = CTimer::GetClockTicks64();
        const u64 wait = (u64)m_Options.GetAppOptionDecimal("pix68k_usb_wait", 2000) * (CLOCKHZ / 1000);
        // umsdN の見張り (platform::UsbSlotWatch)。調べた装置には削除の通知を付け、抜かれたら (同じ番号とアドレスで
        // 別の USB メモリが出てきても) 前の結果を捨てて調べ直す。通知の登録は、待ち終えたときにまだある装置から外す
        CDevice::TRegistrationHandle removedHandle[platform::BOOT_USB_DRIVES] = {};
        for (int k = 0; k < platform::BOOT_USB_DRIVES; k++) m_UsbWatch[k] = platform::UsbSlotWatch{};
        bool any = false; // 今つながっている USB メモリがある
        u64 alive = scanned;
        u64 changed = scanned; // 最後に USB の装置の構成が変わった時刻
        while (m_UsbOk) {
            if (m_USBHCI.UpdatePlugAndPlay()) {
                m_UsbDevicesPending = true;
                changed = CTimer::GetClockTicks64();
            }
            // umsdN が出てきた、抜かれた、別の USB メモリに替わったときは、マウントし直して調べる
            any = false;
            bool chosen = false; // 規則で決まる USB メモリ (/pix68k があるか、deploy の値が一致する) がつながっている
            for (int k = 0; k < platform::BOOT_USB_DRIVES; k++) {
                const int drive = platform::BOOT_USB + k;
                CDevice* dev = m_DeviceNameService.GetDevice(kUsbDeviceNames[k], TRUE);
                const platform::UsbSlotAction act = m_UsbWatch[k].update(dev);
                if (act == platform::UsbSlotAction::DROP || act == platform::UsbSlotAction::DROP_AND_PROBE) {
                    // 削除された装置の通知の登録は、Circle が装置と一緒に消している
                    removedHandle[k] = 0;
                    if (m_Drives[drive].mounted) f_unmount(kBootDriveNames[drive]);
                    m_Drives[drive] = platform::BootDriveState{};
                    m_Logger.Write(FromKernel, LogNotice, "USB drive: %s (%s) removed", kBootDriveNames[drive],
                                   kUsbDeviceNames[k]);
                    changed = CTimer::GetClockTicks64();
                }
                if (act == platform::UsbSlotAction::PROBE || act == platform::UsbSlotAction::DROP_AND_PROBE) {
                    removedHandle[k] = dev->RegisterRemovedHandler(UsbDriveRemoved, &m_UsbWatch[k]);
                    changed = CTimer::GetClockTicks64();
                    MountUsbDrive(k, (unsigned)((changed - t0) / (CLOCKHZ / 1000)));
                }
                if (dev == nullptr) continue;
                any = true;
                const platform::BootDriveState& d = m_Drives[drive];
                if (d.mounted && (m_WantId != 0 ? d.id == m_WantId : d.hasDir)) chosen = true;
            }
            const u64 now = CTimer::GetClockTicks64();
            // 規則で決まる USB メモリが見つかるか、USB メモリが出てきて構成が kUsbSettle 変わらなければやめる。
            // ハブの先の USB メモリは、直結のものより遅れて出てくる (Pi 4 で Linux の USB メモリが USB 3.0 のポートに
            // 直結、データ用が USB 2.0 のハブ経由のとき) ので、最初の 1 本が出た時点ではやめない
            if (platform::usbWaitDone(chosen, any, now, changed, scanned, CLOCKHZ / 2, wait)) break;
            // deploy のときは、待つ間もウォッチドッグを延ばす (1 秒ごと)
            if (now - alive >= CLOCKHZ) {
                KeepAlive();
                alive = now;
            }
            IdleUntil(now + CLOCKHZ / 100);
        }
        KeepAlive();
        // 待ち終えたときにまだある装置から、削除の通知を外す (m_UsbWatch を書き換えないように)
        for (int k = 0; k < platform::BOOT_USB_DRIVES; k++) {
            if (removedHandle[k] != 0 && !m_UsbWatch[k].gone && m_UsbWatch[k].device != nullptr)
                ((CDevice*)m_UsbWatch[k].device)->UnregisterRemovedHandler(removedHandle[k]);
        }
        if (!any) {
            // 待つ間に出てきて抜かれたものは、上で外してある
            const unsigned ms = (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000));
            m_Logger.Write(FromKernel, LogNotice, "USB drive: no mass storage device after %u ms", ms);
        }
        SelectBootDrive();
        // 選ばなかった USB メモリはアンマウントする (読み書きしないことをはっきりさせるため)
        for (int k = 0; k < platform::BOOT_USB_DRIVES; k++) {
            const int drive = platform::BOOT_USB + k;
            if (m_Drives[drive].mounted && m_BootUsbFs != &m_UsbFs[k]) f_unmount(kBootDriveNames[drive]);
        }
    }
    if (m_BootDrive != nullptr) {
        m_Logger.Write(FromKernel, LogNotice, "boot drive: %s", m_BootDrive);
    } else if (m_WantId != 0) {
        // deploy なのに起動元が分からないときは、ログを書かない (ほかのディスクを書き換えないため)
        m_Logger.Write(FromKernel, LogWarning, "deploy: no drive has /pix68k/id.txt = %u", m_WantId);
    }
}

// USB メモリ k 本目 (umsd1 なら 0) の最初の FAT のパーティションをマウントし、/pix68k と /pix68k/id.txt を調べてログに出す。
// ms は USB の装置を探し始めてからの時間。マウントできなければ false
bool CKernel::MountUsbDrive(int k, unsigned ms) {
    const int drive = platform::BOOT_USB + k;
    FRESULT r = f_mount(&m_UsbFs[k], kBootDriveNames[drive], 1);
    if (r != FR_OK) {
        // f_mount(..., 1) は失敗しても FATFS の登録を残すので、外しておく (mounted は false のまま)
        f_unmount(kBootDriveNames[drive]);
        m_Drives[drive] = platform::BootDriveState{};
        m_Logger.Write(FromKernel, LogWarning, "USB drive: %s (%s) mount failed (FRESULT %d)", kBootDriveNames[drive],
                       kUsbDeviceNames[k], (int)r);
        return false;
    }
    ProbeBootDrive(drive);
    const platform::BootDriveState& d = m_Drives[drive];
    if (k == 0)
        m_Logger.Write(FromKernel, LogNotice, "USB drive: mounted %u ms after the USB scan started (/pix68k %s)", ms,
                       d.hasDir ? "found" : "not found");
    else
        m_Logger.Write(FromKernel, LogNotice, "USB drive: %s (%s) mounted %u ms after the USB scan started (/pix68k %s)",
                       kBootDriveNames[drive], kUsbDeviceNames[k], ms, d.hasDir ? "found" : "not found");
    if (d.id != 0) m_Logger.Write(FromKernel, LogNotice, "USB drive: %s/pix68k/id.txt = %u", kBootDriveNames[drive], d.id);
    return true;
}

// boot ドライブが USB メモリのとき、path (boot ドライブの名前で始まる "USB:/pix68k/HUMAN.HDS" の形) が /pix68k の下か。
// USB メモリの FAT のパーティションには Linux の起動ファイルが入っていることがあるので、/pix68k の外には書かない
// (pix68k.cfg に / で始まる名前で書いたイメージは書き込み禁止にし、ネットワークの口からの書き込みと削除は断る)。
// 判定は platform/boot_drive.h の usbPathWritable()。NVMe と SD カードのときは、前と同じくどこにでも書く
bool CKernel::UsbPathWritable(const char* path) {
    if (!m_BootOnUsb) return true;
    const size_t dn = strlen(m_BootDrive);
    return strncmp(path, m_BootDrive, dn) == 0 && platform::usbPathWritable(path + dn);
}

// boot ドライブが USB メモリのとき、pathInDrive (ドライブの中のパス) に kind の操作 (消す、bytes バイトの新しい
// ファイルを書く、ディレクトリを作る) をしてよいか。/pix68k の下で、書いても kUsbDriveReserve の空きが残るときだけ
// (Linux の起動ファイルの置き場所を使い切らないため)。使う大きさは、中身をクラスタに切り上げたものに、名前を足して
// ディレクトリが伸びる分の余裕 (64KiB) を足して数える (platform::usbWriteNeed())。消すだけなら空きは読まない。
// 空きは FatFs の f_getfree() で読む。FAT32 では FSInfo に書かれた空きの数をそのまま使うので、Linux が正しく
// アンマウントせずに終わったあとなどは、実際の空きとずれていることがある。
// NVMe と SD カードのときは調べない
static const unsigned long long kUsbDriveReserve = 32ull << 20;

platform::UsbWriteCheck CKernel::CheckUsbWrite(const char* pathInDrive, platform::UsbWriteKind kind,
                                               unsigned long long bytes) {
    if (!m_BootOnUsb) return platform::UsbWriteCheck::OK;
    unsigned long long freeBytes = 0;
    const bool known = kind == platform::UsbWriteKind::REMOVE || UsbFreeBytes(freeBytes);
    return platform::checkUsbWrite(true, pathInDrive, kind, bytes, known, freeBytes, kUsbDriveReserve,
                                   m_UsbBudget.pending, netClusterBytes());
}

// USB メモリの空き (f_getfree())。読めなければ false
bool CKernel::UsbFreeBytes(unsigned long long& freeBytes) {
    DWORD clusters = 0;
    FATFS* fs = nullptr;
    freeBytes = 0;
    if (m_BootDrive == nullptr || f_getfree(m_BootDrive, &clusters, &fs) != FR_OK || fs == nullptr) return false;
    freeBytes = (unsigned long long)clusters * netClusterBytes();
    return true;
}

// boot ドライブが USB メモリのときの、クラスタの大きさ (空きの判定はクラスタの単位で数える)。ほかのドライブでは 1
unsigned long long CKernel::netClusterBytes() {
    return m_BootUsbFs != nullptr ? (unsigned long long)m_BootUsbFs->csize * FF_MIN_SS : 1;
}

// <ドライブ>/pix68k のディレクトリを作る (すでにあれば何もしない)。USB メモリでは、新しいディレクトリの 1 クラスタと、
// ルートのディレクトリが伸びる分の余裕 (platform::usbDirMargin()) を使っても空きが残るときだけ作る
void CKernel::MakeBootDir() {
    if (CheckUsbWrite("/pix68k/x", platform::UsbWriteKind::NEW_DIR, 0) != platform::UsbWriteCheck::OK) return;
    CString path;
    path.Format("%s/pix68k", m_BootDrive);
    f_mkdir(path); // すでにあれば失敗するが構わない
}

// path (boot ドライブの名前で始まる) に名前を変えてよいか (途中で止まった置き換えを戻すとき。platform::replaceFile())。
// 名前を変えるとディレクトリが伸びることがあるので、USB メモリでは新しいファイルと同じく空きを確かめる
bool CKernel::CanRenameFile(const char* path) {
    CKernel* k = s_pThis;
    if (k == nullptr || !k->m_BootOnUsb) return true;
    const size_t dn = strlen(k->m_BootDrive);
    return strncmp(path, k->m_BootDrive, dn) == 0 &&
           k->CheckUsbWrite(path + dn, platform::UsbWriteKind::RENAME, 0) == platform::UsbWriteCheck::OK;
}

// path (boot ドライブの名前で始まる) に size バイトの新しいファイルを書いてよいか (ステート、pix68k.cfg、SRAM、
// フロッピーディスクのイメージの .new)。boot ドライブが USB メモリのときだけ調べる (CheckUsbWrite())
bool CKernel::CanWriteNewFile(const char* path, unsigned size) {
    CKernel* k = s_pThis;
    if (k == nullptr || !k->m_BootOnUsb) return true;
    const size_t dn = strlen(k->m_BootDrive);
    return strncmp(path, k->m_BootDrive, dn) == 0 &&
           k->CheckUsbWrite(path + dn, platform::UsbWriteKind::NEW_FILE, size) == platform::UsbWriteCheck::OK;
}

// path (boot ドライブの名前で始まる) のファイルを消せば、size バイトの新しいファイルを書けるだけの空きができるか
// (ステートの控えを先に消すか。platform/state_files.h)。空きを読めなければ false
bool CKernel::RoomWithoutFile(const char* path, unsigned size) {
    CKernel* k = s_pThis;
    if (k == nullptr || k->m_BootDrive == nullptr) return false;
    const size_t dn = strlen(k->m_BootDrive);
    FILINFO fi;
    if (strncmp(path, k->m_BootDrive, dn) != 0 || f_stat(path, &fi) != FR_OK || (fi.fattrib & AM_DIR)) return false;
    DWORD clusters = 0;
    FATFS* fs = nullptr;
    if (f_getfree(k->m_BootDrive, &clusters, &fs) != FR_OK || fs == nullptr) return false;
    const unsigned long long cluster = (unsigned long long)fs->csize * FF_MIN_SS;
    unsigned long long old = 0, need = 0;
    if (!platform::clusterRoundUp(fi.fsize, cluster, old) || !platform::clusterRoundUp(size, cluster, need)) return false;
    const unsigned long long room = clusters * cluster + old;
    if (!k->m_BootOnUsb) return room >= need;
    return platform::checkUsbWrite(true, path + dn, platform::UsbWriteKind::NEW_FILE, size, true, room, kUsbDriveReserve,
                                   k->m_UsbBudget.pending, cluster) == platform::UsbWriteCheck::OK;
}

// ネットワークの口: path を消してよいか (bytes が負)、path に bytes バイト (0 でもよい) のファイルを受け取り始めてよいか。
// 受け取り始めるときは、使う大きさ (中身をクラスタに切り上げたものと、ディレクトリが伸びる分) を m_UsbBudget に足す (受け取りの途中のほかの保存の
// 判定から引くため)。呼んだ側は、書いて減った分と、やめたときの残りを netWriteDone() で返す (platform::UploadPlan で数える)
bool CKernel::netCanWrite(const char* path, long long bytes, const char*& why) {
    unsigned long long freeBytes = 0;
    const bool known = !m_BootOnUsb || bytes < 0 || UsbFreeBytes(freeBytes);
    switch (platform::beginNetWrite(m_UsbBudget, m_BootOnUsb, path, bytes, known, freeBytes, kUsbDriveReserve,
                                    netClusterBytes())) {
    case platform::UsbWriteCheck::OK: return true;
    case platform::UsbWriteCheck::OUTSIDE:
        why = "the boot drive is a USB drive; only files under /pix68k/ can be written or deleted\n";
        return false;
    default:
        why = "not enough free space on the USB drive (32 MB is kept free)\n";
        return false;
    }
}

void CKernel::netWriteDone(unsigned long long bytes) { m_UsbBudget.end(bytes); }

// <drive>/pix68k/id.txt の数値を返す。読めなければ 0
unsigned CKernel::ReadDeployId(const char* drive) {
    CString path;
    path.Format("%s/pix68k/id.txt", drive);
    FIL f;
    if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return 0;
    char buf[16];
    UINT n = 0;
    FRESULT r = f_read(&f, buf, sizeof buf - 1, &n);
    f_close(&f);
    if (r != FR_OK) return 0;
    unsigned v = 0;
    for (UINT i = 0; i < n && buf[i] >= '0' && buf[i] <= '9'; i++) v = v * 10 + (unsigned)(buf[i] - '0');
    return v;
}

// 16MB あるので .bss ではなくヒープに置く (カーネルの大きさの上限を超えるため)
static bench::Memory* s_benchMemory;

void CCoreRunner::IPIHandler(unsigned core, unsigned ipi) {
    if (ipi == CFukUsb::IPI) {
        if (core == 0) CFukUsb::OnIpi();
        return;
    }
    if (ipi == CUsbMidiOut::IPI) {
        if (core == 0) CUsbMidiOut::OnIpi();
        return;
    }
    CMultiCoreSupport::IPIHandler(core, ipi);
}

void CCoreRunner::Run(unsigned core) {
    if (failFrom != 0 && core >= failFrom) return; // 起動しなかったことにする (startedMask にも残さない)
    __atomic_fetch_or(&startedMask, 1u << core, __ATOMIC_SEQ_CST);
#if RASPPI >= 5
    if (g_Pix68kFrameBuffer[0] != 0) SetFrameBufferAttr(); // hdmi_mode= のフレームバッファに書けるようにする (hdmi_mode.cpp)
#endif
    if (core == 2 && emulator != nullptr) emulator->runRender(); // 合成をコア 2 で行うなら戻らない
    if (core == 3 && emulator != nullptr) emulator->runSound(); // 音の合成をコア 3 で行うなら戻らない
    if (core != 1) return;
#ifdef ARM_ALLOW_MULTI_CORE
    // スタックの上端は Circle の lib/startup*.S が決める番地。今のスタックポインタの少し下から、いちばん下までを埋める。
    // 32 ビットの fp は枠の上のほうを指し、この関数の枠には m68k::Cpu が入るので、main() と同じくスタックポインタを読む
    uintptr sp;
    asm volatile("mov %0, sp" : "=r"(sp));
    const uintptr top = MEM_KERNEL_STACK + (uintptr)KERNEL_STACK_SIZE;
    stackWatch.fill(top - KERNEL_STACK_SIZE, (sp & ~(uintptr)7) - 1024, KERNEL_STACK_SIZE);
#endif
    if (emulator != nullptr) emulator->run(); // 戻らない
    if (s_benchMemory == nullptr) return;
    memset(s_benchMemory->m, 0, sizeof s_benchMemory->m);
    bench::load(*s_benchMemory);
    m68k::Cpu cpu(s_benchMemory);
    cpu.reset();
    const int64_t total = 200000000LL; // 2 億サイクル
    u64 t0 = CTimer::GetClockTicks64();
    int64_t done = cpu.run(total);
    u64 t1 = CTimer::GetClockTicks64();
    __atomic_store_n(&benchCycles, (unsigned)done, __ATOMIC_RELAXED);
    __atomic_store_n(&benchMicros, (unsigned)((t1 - t0) * 1000000ULL / CLOCKHZ), __ATOMIC_RELAXED);
    __atomic_store_n(&benchDone, true, __ATOMIC_RELEASE);
}

void CKernel::ReportBenchmark() {
    // benchDone を acquire で読んだあとに呼ぶので、relaxed で読んでよい
    unsigned cycles = __atomic_load_n(&m_Cores.benchCycles, __ATOMIC_RELAXED);
    unsigned us = __atomic_load_n(&m_Cores.benchMicros, __ATOMIC_RELAXED);
    if (us == 0) us = 1;
    unsigned mhz10 = (unsigned)((u64)cycles * 10 / us); // 0.1MHz 単位
    m_Logger.Write(FromKernel, LogNotice,
                   "68000 benchmark (core 1): %u cycles in %u us = %u.%u MHz (x%u.%u of 16MHz)",
                   cycles, us, mhz10 / 10, mhz10 % 10, mhz10 / 160, (mhz10 % 160) * 10 / 160);
}

// HDMI のフレームバッファに直接描けることを確かめるため、画面の右上にカラーバーを描く
// (右上の角の 1 文字分は Rotor が使うので、その下から描く)
#if DEPTH == 32
#define BAR_COLOR(r, g, b) ((TScreenColor)(0xff000000u | (r) * 0xff0000u | (g) * 0xff00u | (b) * 0xffu))
#else
#define BAR_COLOR(r, g, b) COLOR16((r) * 31, (g) * 31, (b) * 31)
#endif

void CKernel::DrawTestPattern() {
    static const TScreenColor bars[8] = {
        BAR_COLOR(1, 1, 1), BAR_COLOR(1, 1, 0), BAR_COLOR(0, 1, 1), BAR_COLOR(0, 1, 0),
        BAR_COLOR(1, 0, 1), BAR_COLOR(1, 0, 0), BAR_COLOR(0, 0, 1), BAR_COLOR(0, 0, 0),
    };
    const unsigned w = 256, h = 64;
    unsigned x0 = m_Screen.GetWidth() - w, y0 = 32;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) m_Screen.SetPixel(x0 + x, y0 + y, bars[x * 8 / w]);
}

// boot パーティションのルートの一覧と、/pix68k/hello.txt の中身をログに出す
void CKernel::ListBootDrive() {
    if (m_BootDrive == nullptr) {
        m_Logger.Write(FromKernel, LogWarning, "boot drive: not mounted");
        return;
    }
    CString path;
    path.Format("%s/", m_BootDrive);
    DIR dir;
    FILINFO info;
    FRESULT r = f_findfirst(&dir, &info, path, "*");
    if (r != FR_OK) {
        m_Logger.Write(FromKernel, LogWarning, "%s cannot read root directory (FRESULT %d)", m_BootDrive, (int)r);
        return;
    }
    m_Logger.Write(FromKernel, LogNotice, "%s root:", m_BootDrive);
    for (unsigned i = 0; r == FR_OK && info.fname[0] && i < 32; i++) {
        m_Logger.Write(FromKernel, LogNotice, "  %s%s (%u bytes)", info.fname, (info.fattrib & AM_DIR) ? "/" : "",
                       (unsigned)info.fsize);
        r = f_findnext(&dir, &info);
    }
    f_closedir(&dir);

    path.Format("%s/pix68k/hello.txt", m_BootDrive);
    FIL f;
    if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) {
        m_Logger.Write(FromKernel, LogNotice, "%s not found", (const char*)path);
        return;
    }
    char buf[81];
    UINT n = 0;
    r = f_read(&f, buf, sizeof buf - 1, &n);
    f_close(&f);
    if (r != FR_OK) {
        m_Logger.Write(FromKernel, LogWarning, "%s read failed (FRESULT %d)", (const char*)path, (int)r);
        return;
    }
    buf[n] = 0;
    for (UINT i = 0; i < n; i++)
        if (buf[i] == '\n' || buf[i] == '\r') buf[i] = ' ';
    m_Logger.Write(FromKernel, LogNotice, "pix68k/hello.txt: %s", buf);
}

#if RASPPI == 5
// CM5 の USB 2.0 の口 (DWC2) を始めてから 5、20、60 秒後に、その様子を /pix68k/dwc2.txt に書き足す (#797、試験用。cmdline.txt で
// pix68k_dwc2=log か pix68k_dwc2=秒 を指定したときだけ。ふだんは GetPix68kReport() が 0 を返す)。
// ネットワークからログを取れないときに、次の起動で取り出すため。割り込みの数とかかった時間、マウスのレポート、
// USB のログの行、ネットワークがつながっているかだけを書き、アドレスや SSID は書かない
void CKernel::SaveDwc2Report() {
    static unsigned saved = 0;
    static u64 pos = 0; // m_LogRing の、書き終えた位置
    if (m_BootDrive == nullptr || !m_UsbOk || saved >= 3) return;
    CString report;
    const unsigned count = m_USBHCI.GetPix68kReport(&report);
    if (count == saved) return;
    const bool first = saved == 0;
    saved = count;
    MakeBootDir();
    CString path;
    path.Format("%s/pix68k/dwc2.txt", m_BootDrive);
    static const unsigned kMax = 128 * 1024; // これより大きくなっていれば書き直す
    if (!CanWriteNewFile(path, kMax)) return;
    FIL f;
    if (f_open(&f, path, FA_WRITE | FA_OPEN_APPEND) != FR_OK) return;
    if (f_size(&f) > kMax / 2) {
        f_lseek(&f, 0);
        f_truncate(&f);
    }
    UINT written;
    CString text;
    if (first) text.Append("==== version " PIX68K_VERSION ", commit " PIX68K_COMMIT "\n");
    CString line;
    line.Format("---- %u s after the boot, network %s\n", m_Timer.GetUptime(),
                m_pHostNet == nullptr ? "off" : m_pHostNet->IPv4() != 0 ? "up" : "down");
    text.Append(line);
    text.Append(report);
    f_write(&f, (const char*)text, (UINT)text.GetLength(), &written);
    // ログのうち、USB の行と、X68000 の速さの行だけ
    static const char* const kKeep[] = {" dwhci: ", " usbhub: ", " usbdev", " umouse: ", " ukbd: ", " usb: ", " usbhid: ",
                                        " mouse", " speed: "};
    static char buf[1024], row[256];
    static unsigned len = 0; // リングの終わりで切れた行は、次に呼ばれたときに続ける
    u64 lost = 0;
    unsigned kept = 0;
    for (unsigned n; kept < 24 * 1024 && (n = m_LogRing.ReadFrom(pos, buf, sizeof buf, lost)) != 0;) {
        for (unsigned i = 0; i < n; i++) {
            if (buf[i] != '\n') {
                if (len < sizeof row - 2) row[len++] = buf[i];
                continue;
            }
            row[len] = 0;
            bool keep = false;
            for (const char* k : kKeep)
                if (strstr(row, k) != nullptr) keep = true;
            row[len++] = '\n';
            if (keep) {
                f_write(&f, row, len, &written);
                kept += len;
            }
            len = 0;
        }
    }
    f_close(&f);
}
#endif

// deploy_pi.sh から起動されたとき: ログを boot パーティションの /pix68k/log.txt に書く (このあと再起動する)。
// timeUp は決めた秒数がたったとき (false は Ctrl + Alt + Delete のとき)
void CKernel::FinishDeploy(bool timeUp) {
    EndHdmiGuard(); // アンマウントする前に
    if (timeUp)
        m_Logger.Write(FromKernel, LogNotice, "deploy: %u seconds passed, saving log and rebooting", m_DeploySeconds);
    else
        m_Logger.Write(FromKernel, LogNotice, "deploy: saving log and rebooting (Ctrl+Alt+Delete)");
    if (m_BootDrive == nullptr) return;
    MakeBootDir();
    CString path;
    path.Format("%s/pix68k/log.txt", m_BootDrive);
    // USB メモリでは、ログ (最大 LOGGER_BUFSIZE) を書いても空きが残るときだけ書く
    if (!CanWriteNewFile(path, LOGGER_BUFSIZE)) {
        m_Logger.Write(FromKernel, LogWarning, "deploy: %s not written (not enough free space on the USB drive)",
                       (const char*)path);
        return;
    }
    FIL f;
    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return;
    // CLogger はログの文字列を 16KB のリングバッファに持っている
    static char buf[LOGGER_BUFSIZE];
    int n = m_Logger.Read(buf, sizeof buf, FALSE);
    UINT written;
    if (n > 0) f_write(&f, buf, (UINT)n, &written);
    f_close(&f);
    f_unmount(m_BootDrive);
}

// コア 0 のタイマの割り込みから 100Hz で呼ばれ、すべてのコアに sev を送る (StartEventStream())
static void SevFromTimer() { CoreSevSync(); }

// コア 0 でイベントストリームを有効にし、届くかを確かめる (ほかのコアを起動する前に呼ぶ)。
// 2ms 眠って戻った回数を数え、周期から見込んだ回数の半分に届かなければ使わない (待つ間は前と同じく空回りする)。
// 周期が 2ms より長いと見込みが 0 回になり確かめられないので、そのときも使わない (platform::streamProbeOk())。
// コア 1 も、ここで届いたときだけイベントストリームを使う (Emulator::setEventStream())。
// カーネルのオプション pix68k_wfe=0 なら使わない (前と同じく空回りで待つ。温度や速さを比べるため)
void CKernel::StartEventStream() {
    if (m_Options.GetAppOptionDecimal("pix68k_wfe", 1) == 0) {
        m_Logger.Write(FromKernel, LogNotice, "event stream: off (pix68k_wfe=0); waiting cores spin");
        return;
    }
    if (single_core::ON) {
        m_Logger.Write(FromKernel, LogNotice, "event stream: none on this CPU; one core runs the main loop and the X68000 in turn");
        return;
    }
    const unsigned period = event_wait::enableStream();
    if (period == 0) {
        m_Logger.Write(FromKernel, LogWarning, "event stream: CNTFRQ is 0; waiting cores spin");
        return;
    }
    const unsigned window = 2000, expected = window / period;
    const unsigned wakes = expected != 0 ? event_wait::countWakes(window) : 0;
    if (!platform::streamProbeOk(wakes, window, period)) {
        event_wait::disableStream();
        m_Logger.Write(FromKernel, LogWarning,
                       "event stream: every %u us, %u wakes in %u us (expected about %u); waiting cores spin", period,
                       wakes, window, expected);
        return;
    }
    m_EventStreamUs = period;
    // Circle の 100Hz の定期割り込み (コア 0) で sev を送る。イベントストリームとは別に、どのコアの wfe も
    // 10ms 以内に必ず戻るようにする (コア 1 の起動時の確認 Emulator::run() が、届かなくても終わるように)。
    // コア 2 / 3 の空起きは 1 秒に 100 回増えるだけ
    m_Timer.RegisterPeriodicHandler(SevFromTimer);
    m_Logger.Write(FromKernel, LogNotice, "event stream: every %u us, %u wakes in %u us; waiting cores sleep (wfe)",
                   period, wakes, window);
}

// コア 0 が時刻 deadline まで待つ。イベントストリームが届けば wfe で眠る (割り込みとほかのコアの sev でも起きる)
// コア 0 が割り込みの処理に使った時間の合計 (CTimer::GetClockTicks64() の単位)。Circle の割り込みの入口
// (exceptionstub64.S が呼ぶ InterruptHandler()) を、リンクのときに --wrap=InterruptHandler (Makefile) で
// __wrap_InterruptHandler() に差し替えて数える。書くのは割り込みの中のコア 0 だけで、読むのもコア 0 だけ
// (IdleUntil()。読む間に割り込みが入っても、64 ビットの読み書きは 1 回で済む)
static volatile u64 s_Core0IrqTicks = 0;

extern "C" void __real_InterruptHandler(void);
extern "C" void __wrap_InterruptHandler(void) {
    if (CMultiCoreSupport::ThisCore() != 0) {
        __real_InterruptHandler();
        return;
    }
    const u64 t0 = CTimer::GetClockTicks64();
    __real_InterruptHandler();
    s_Core0IrqTicks = s_Core0IrqTicks + (CTimer::GetClockTicks64() - t0);
}

// 待った時間を m_Core0IdleTicks に足す (画面の右下のバーのコア 0 の使用率は、1 秒からこの時間を引いて求める)。
// 待つ間に入った割り込み (音の DMA、USB、タイマなど) の処理時間は、待った時間から除く (仕事をした時間に入れる)。
// イベントストリームが届かず空回りで待つときも、待った時間として数える (することがなく時刻を見ているだけのため)。
// 呼ぶのはどれもコア 0 (主ループ、ネットワークのタスク、SoundFont などを読む合間、起動の組み合わせのメニュー)
void CKernel::IdleUntil(u64 deadline) {
    const u64 t0 = CTimer::GetClockTicks64(), irq0 = s_Core0IrqTicks;
    if (single_core::ON) {
        // コアが 1 つの機種: 待つ間に X68000 を動かす (single_core.h)。X68000 の文脈がまだないか、X68000 も待って
        // いれば、すぐ戻ってくるので、時刻を見ながら回る
        do single_core::runOther(deadline);
        while (CTimer::GetClockTicks64() < deadline);
    } else if (m_EventStreamUs != 0)
        event_wait::sleepUntil(deadline);
    else
        while (CTimer::GetClockTicks64() < deadline) {
        }
    AddCore0Idle(t0, irq0);
}

// ネットワークのタスクを動かす合間 (CHostNet::Service()) の空回りの待ち。net=on のときのコア 0 の主な待ちなので、
// これも待った時間として数える
void CKernel::SpinUs(unsigned us) {
    const u64 t0 = CTimer::GetClockTicks64(), irq0 = s_Core0IrqTicks;
    if (single_core::ON) {
        // コアが 1 つの機種 (#432): 空回りせず、待つ間に X68000 を動かす (IdleUntil() と同じ)
        const u64 end = t0 + (u64)us * (CLOCKHZ / 1000000);
        do single_core::runOther(end);
        while (CTimer::GetClockTicks64() < end);
    } else {
        CTimer::SimpleusDelay(us);
    }
    AddCore0Idle(t0, irq0);
}

void CKernel::AddCore0Idle(u64 t0, u64 irq0) {
    const u64 waited = CTimer::GetClockTicks64() - t0, irq = s_Core0IrqTicks - irq0;
    m_Core0IdleTicks += waited > irq ? waited - irq : 0;
}

// SoC の温度 (1/1000 度)。読めなければ (QEMU など) 0
unsigned CKernel::ReadMilliC() {
    CBcmPropertyTags tags;
    TPropertyTagTemperature t;
    t.nTemperatureId = TEMPERATURE_ID;
    if (!tags.GetTag(PROPTAG_GET_TEMPERATURE, &t, sizeof t, 4)) return 0;
    return t.nValue;
}

void CKernel::ControlFan() {
#if RASPPI >= 5
    if (m_Fan.drive() == CPi5Fan::Drive::None) return;
    const u64 now = CTimer::GetClockTicks64();
    if (m_FanTicks != 0 && now - m_FanTicks < kFanSeconds * (u64)CLOCKHZ) return;
    m_FanTicks = now;
    // メールボックスを 1 回読む。ログは出さない (UART に 1 行出すと数 ms かかり、コア 0 が画面を写すのが遅れる)。
    // 段階は、10 秒ごとの cpu: の行 (ReportCpu()) に出る
    m_Fan.SetTemperature(ReadMilliC());
#endif
}

platform::StackWatch g_MainStackWatch;

// コア 0 (main()) とコア 1 (X68000) のスタックの使用量 (platform/stack_watch.h)。1 秒ごとに下の 16KB だけを見て、10 秒ごとに
// 全体を見る。ログに出すのは、使用量が前より増えたときと、残りが 16KB より少なくなったとき (コアごとに 1 回だけ)
void CKernel::WatchStack() {
    const u64 now = CTimer::GetClockTicks64();
    if (now - m_StackTicks < CLOCKHZ) return;
    m_StackTicks = now;
    const bool all = ++m_StackSeconds >= 10;
    if (all) m_StackSeconds = 0;
    for (unsigned core = 0; core < 2; core++) {
        const platform::StackWatch& w = core == 0 ? g_MainStackWatch : m_Cores.stackWatch;
        auto& seen = m_StackSeen[core];
        if (!seen.low && w.low()) {
            seen.low = true;
            m_Logger.Write(FromKernel, LogError, "stack: core %u has used %u of %u bytes; the rest is almost gone", core,
                           (unsigned)w.used(), (unsigned)w.size());
        }
        if (!all) continue;
        const unsigned used = (unsigned)w.used();
        if (used <= seen.used) continue;
        seen.used = used;
        m_Logger.Write(FromKernel, LogNotice, "stack: core %u has used %u of %u bytes", core, used, (unsigned)w.size());
    }
}

// メモリとヒープの大きさ。Circle のヒープ (CHeapAllocator) は、まだ切り出していない残りを先頭から切り出し、解放した
// ブロックは大きさごとの空きリストに戻して次の確保に使い回す。GetHeapFreeSpace() が返すのはまだ切り出していない残り
// だけで、解放したブロックは数えない。そこで「空き」ではなく「一度も使っていない部分」として出す
// (使った量は、起動してからいちばん多く使ったときの量に近い。解放して使い回せる分を含む)。
// 1GB より下のヒープは、Circle の CMemorySystem と同じく、ARM のメモリから MEM_HEAP_START と PAGE_RESERVE を引いた大きさ。
// 1GB より上のヒープは、メモリ全体から ARM のメモリを引いた大きさ (Circle の SetupHighMem())
CKernel::HeapStatus CKernel::ReadHeap() const {
    HeapStatus h;
    CMemorySystem* mem = CMemorySystem::Get();
    h.memBytes = mem->GetMemSize();
    if (m_ArmMemBytes > MEM_HEAP_START + PAGE_RESERVE) h.lowBytes = m_ArmMemBytes - MEM_HEAP_START - PAGE_RESERVE;
    h.lowUnused = mem->GetHeapFreeSpace(HEAP_LOW);
#if RASPPI >= 4
    if (m_ArmMemBytes != 0 && h.memBytes > m_ArmMemBytes) h.highBytes = h.memBytes - m_ArmMemBytes;
    h.highUnused = mem->GetHeapFreeSpace(HEAP_HIGH);
#endif
    return h;
}

static unsigned Mb(size_t bytes) { return (unsigned)((bytes + 512 * 1024) / (1024 * 1024)); }

// ヒープの使った量を「heap low 使った/大きさ MB」の形で out に足す (大きさが分からなければ一度も使っていない部分を出す)
void CKernel::FormatHeap(CString& out, const HeapStatus& h) {
    CString s;
    if (h.lowBytes != 0)
        s.Format("mem %u MB, heap low %u/%u MB used", Mb(h.memBytes), Mb(h.lowBytes - h.lowUnused), Mb(h.lowBytes));
    else
        s.Format("mem %u MB, heap low %u MB never used", Mb(h.memBytes), Mb(h.lowUnused));
    out.Append(s);
    if (h.highBytes != 0) {
        s.Format(", high %u/%u MB used", Mb(h.highBytes - h.highUnused), Mb(h.highBytes));
        out.Append(s);
    }
}

void CKernel::ReportHeap(const char* from, const char* when) {
    CString line;
    FormatHeap(line, ReadHeap());
    // フレームバッファはファームウェアが GPU のメモリに置くので、ヒープには入らない
    CBcmFrameBuffer* fb = m_Screen.GetFrameBuffer();
    CString fbs;
    if (fb != nullptr) fbs.Format("; framebuffer %u KB (not in the heap)", fb->GetSize() / 1024);
    m_Logger.Write(from, LogNotice, "mem: %s: %s%s", when, (const char*)line, (const char*)fbs);
    // フレームバッファの番地と、ARM のメモリ (キャッシュを通る) と 1GB より下のヒープの範囲。フレームバッファが
    // ARM のメモリの中やヒープと重なっていないかを見るため (Pi 5 の HDMI だけで絵が崩れる件の調べ)。
    // ヒープの範囲は Circle の CMemorySystem と同じ計算 (MEM_HEAP_START から、ARM のメモリの終わりの PAGE_RESERVE の手前まで)
    if (fb != nullptr) {
        const u64 fbStart = fb->GetBuffer(), fbEnd = fbStart + fb->GetSize();
        const u64 arm = m_ArmMemBytes;
        const u64 heapStart = MEM_HEAP_START, heapEnd = arm > MEM_HEAP_START + PAGE_RESERVE ? arm - PAGE_RESERVE : 0;
        const bool inArm = arm != 0 && fbStart < arm;
        const bool inHeap = heapEnd != 0 && fbStart < heapEnd && heapStart < fbEnd;
        m_Logger.Write(from, LogNotice,
                       "mem: framebuffer 0x%lX-0x%lX (%u KB, pitch %u), ARM memory 0x0-0x%lX (%u MB; total %u MB), "
                       "heap low 0x%lX-0x%lX; framebuffer %s the ARM memory%s",
                       (unsigned long)fbStart, (unsigned long)fbEnd, fb->GetSize() / 1024, fb->GetPitch(),
                       (unsigned long)arm, Mb(arm), Mb(CMemorySystem::Get()->GetMemSize()), (unsigned long)heapStart,
                       (unsigned long)heapEnd, arm == 0 ? "maybe in" : inArm ? "INSIDE" : "outside",
                       inHeap ? " and OVERLAPS the heap" : "");
    }
}

void CKernel::ReportCpu(const char* from) {
    if (m_pThrottle == nullptr) return;
    // GetClockRate() は要求した値を返すので、ファームウェアが温度などでクロックを下げても変わらない。
    // 実際のクロック (PROPTAG_GET_CLOCK_RATE_MEASURED) と、ファームウェアが下げているかどうか
    // (PROPTAG_GET_THROTTLED。bit0 電圧不足、bit1 クロックの上限を下げている、bit2 クロックを下げている、
    // bit3 温度の上限に達している。bit16-19 は同じことが起きたか) も出す。読めなければ (QEMU など) 「?」。
    // 0xFFFF を渡すと読んだあとに bit16-19 が消えるので、bit16-19 は「前の報告から起きたか」になる
    CBcmPropertyTags tags;
    TPropertyTagClockRate rate;
    rate.nClockId = CLOCK_ID_ARM;
    CString measured("?");
    m_CpuStatus.measuredMHz = 0;
    if (tags.GetTag(PROPTAG_GET_CLOCK_RATE_MEASURED, &rate, sizeof rate, 4) && rate.nRate != 0) {
        m_CpuStatus.measuredMHz = (rate.nRate + 500000) / 1000000;
        measured.Format("%u", m_CpuStatus.measuredMHz);
    }
    TPropertyTagSimple thr;
    thr.nValue = 0xFFFF; // CCPUThrottle::CheckThrottledState() と同じ値で読む (bit16-19 を消す)
    CString throttled("?");
    const bool thrOk = tags.GetTag(PROPTAG_GET_THROTTLED, &thr, sizeof thr, 4);
    if (thrOk) {
        throttled.Format("%X", thr.nValue);
        m_CpuStatus.throttled = thr.nValue;
        m_CpuStatus.throttledEver |= thr.nValue;
    }
    m_CpuStatus.throttledOk = thrOk;
    m_CpuStatus.setMHz = m_pThrottle->GetClockRate() / 1000000;
    m_CpuStatus.ticks = CTimer::GetClockTicks64();
    const unsigned temperature = m_pThrottle->GetTemperature();
    // Pi 5 はファンの段階 (0 から 4)、速さ (255 が全開)、RP1 が測った回転数も出す
    CString fan;
#if RASPPI >= 5
    if (m_Fan.drive() != CPi5Fan::Drive::None)
        fan.Format(", fan level %d (%u/255), %u rpm", m_Fan.level(), m_Fan.duty(), m_Fan.rpm());
#endif
    // メモリとヒープの使った量 (Pi 5 の 2GB のモデルで足りるかを見るため)
    CString heap(", ");
    FormatHeap(heap, ReadHeap());
    m_Logger.Write(from, LogNotice, "cpu: %u MHz set, %s MHz measured, throttled %s, %u C%s%s", m_CpuStatus.setMHz,
                   (const char*)measured, (const char*)throttled, temperature, (const char*)fan, (const char*)heap);
    // 電圧不足か、温度でクロックを下げた (下げている) ときは警告にする (ログを grep で探しやすいように)
    if (thrOk && (thr.nValue & 0xF000Fu) != 0)
        m_Logger.Write(from, LogWarning, "cpu: throttled %X (%s%s%s%s), %s MHz measured, %u C", thr.nValue,
                       (thr.nValue & 0x10001u) ? "under-voltage " : "", (thr.nValue & 0x20002u) ? "clock capped " : "",
                       (thr.nValue & 0x40004u) ? "clock lowered " : "", (thr.nValue & 0x80008u) ? "temperature limit" : "",
                       (const char*)measured, temperature);
}

// ネットワークの口の GET /version (版とビルド)
void CKernel::netVersion(CString& out) {
    // wifi= は Wi-Fi を入れてビルドしたカーネル (PIX68K_WIFI=1。配布の Pi 3 / 4 / 5 版は v0.2.6 から全部。#444) なら 1。
    // Wi-Fi でつながっているかではない
#ifdef PIX68K_WIFI
    const unsigned wifi = 1;
#else
    const unsigned wifi = 0;
#endif
    out.Format("version=%s\ncommit=%s\nraspi=%u\nmodel=%s\ndrive=%s\nwifi=%u\n", PIX68K_VERSION, PIX68K_COMMIT, (unsigned)RASPPI,
               CMachineInfo::Get()->GetMachineName(),
               m_BootDrive != nullptr ? m_BootDrive : "none", wifi);
}

const char* const* CKernel::netConfigSections() {
    static const char* const kPi0[] = {"pi0", nullptr};
    static const char* const kPi0W[] = {"pi0", "pi0w", nullptr};
    // Raspberry Pi の config.txt の文書: [pi02] (Zero 2 W) は [pi0w] と [pi0] も読む。[pi3] は読まない
    static const char* const kZero2W[] = {"pi0", "pi0w", "pi02", nullptr};
    static const char* const kPi1[] = {"pi1", nullptr};
    static const char* const kPi2[] = {"pi2", nullptr};
    static const char* const kPi3[] = {"pi3", nullptr};
    static const char* const kPi3Plus[] = {"pi3", "pi3+", nullptr};
    static const char* const kPi4[] = {"pi4", nullptr};
    static const char* const kPi400[] = {"pi4", "pi400", nullptr};
    static const char* const kPi5[] = {"pi5", nullptr};
    switch (CMachineInfo::Get()->GetMachineModel()) {
    case MachineModelZero: return kPi0;
    case MachineModelZeroW: return kPi0W;
    case MachineModelZero2W: return kZero2W;
    case MachineModelA:
    case MachineModelBRelease1MB256:
    case MachineModelBRelease2MB256:
    case MachineModelBRelease2MB512:
    case MachineModelAPlus:
    case MachineModelBPlus: return kPi1;
    case MachineModel2B: return kPi2;
    case MachineModel3B: return kPi3;
    case MachineModel3BPlus:
    case MachineModel3APlus: return kPi3Plus; // ファームウェアは 3A+ でも [pi3] と [pi3+] を読む
    case MachineModel4B: return kPi4;
    case MachineModel400: return kPi400;
    case MachineModel5: return kPi5;
    default: return nullptr;
    }
}

// ネットワークの口の GET /thermal。名前=値 を 1 行ずつ返す。温度はここで読む (メールボックスを 1 回)。
// クロックと throttled は ReportCpu() が最後に読んだ値 (throttled を読むと「起きたか」のビットが消えるので、ここでは読まない)
void CKernel::netThermal(CString& out) {
    CString line;
    const unsigned milliC = ReadMilliC();
    if (milliC != 0) {
        line.Format("temp_c=%u.%u\n", milliC / 1000, milliC % 1000 / 100);
        out.Append(line);
    } else {
        out.Append("temp_c=?\n");
    }
    if (m_CpuStatus.ticks != 0) {
        line.Format("clock_set_mhz=%u\n", m_CpuStatus.setMHz);
        out.Append(line);
        if (m_CpuStatus.measuredMHz != 0) {
            line.Format("clock_measured_mhz=%u\n", m_CpuStatus.measuredMHz);
            out.Append(line);
        }
        if (m_CpuStatus.throttledOk) {
            line.Format("throttled=%X\n", m_CpuStatus.throttled);
            out.Append(line);
        }
        line.Format("throttled_since_boot=%X\nreport_age_s=%u\n", m_CpuStatus.throttledEver,
                    (unsigned)((CTimer::GetClockTicks64() - m_CpuStatus.ticks) / CLOCKHZ));
        out.Append(line);
    }
    // メモリとヒープ (KB)。*_unused は一度も使っていない部分で、解放したブロックは数えない (ReadHeap())
    const HeapStatus h = ReadHeap();
    line.Format("mem_total_kb=%u\nheap_low_unused_kb=%u\n", (unsigned)(h.memBytes / 1024), (unsigned)(h.lowUnused / 1024));
    out.Append(line);
    if (h.lowBytes != 0) {
        line.Format("heap_low_kb=%u\n", (unsigned)(h.lowBytes / 1024));
        out.Append(line);
    }
    if (h.highBytes != 0) {
        line.Format("heap_high_kb=%u\nheap_high_unused_kb=%u\n", (unsigned)(h.highBytes / 1024),
                    (unsigned)(h.highUnused / 1024));
        out.Append(line);
    }
#if RASPPI >= 5
    const CPi5Fan::Drive drive = m_Fan.drive();
    line.Format("fan=%s\n", drive == CPi5Fan::Drive::Pwm ? "pwm" : drive == CPi5Fan::Drive::OnOff ? "onoff" : "none");
    out.Append(line);
    if (drive != CPi5Fan::Drive::None) {
        line.Format("fan_level=%d\nfan_duty=%u\nfan_rpm=%u\n", m_Fan.level(), m_Fan.duty(), m_Fan.rpm());
        out.Append(line);
    }
#endif
}

TShutdownMode CKernel::Run() {
    m_Logger.Write(FromKernel, LogNotice, "pix68k bare metal on %s, compiled " __DATE__ " " __TIME__,
                   CMachineInfo::Get()->GetMachineName());
    m_Logger.Write(FromKernel, LogNotice, "version " PIX68K_VERSION ", commit " PIX68K_COMMIT);
    m_Logger.Write(FromKernel, LogNotice, "screen %ux%u, pixel order %s", m_Screen.GetWidth(), m_Screen.GetHeight(),
                   m_PixelOrderResult < 0 ? "not set" : (m_PixelOrderResult == 0 ? "BGR" : "RGB"));
    LogDisplay();
    LogOverscan();
    LogGpuScale();
    {
        // pix68k_vsync_measure=<フレーム数> で HDMI の周期を測ってログに出す (試験用)
        const unsigned n = m_Options.GetAppOptionDecimal("pix68k_vsync_measure", 0);
        if (n != 0 && n != (unsigned)-1) MeasureVsync(n, true);
    }

#if RASPPI >= 5
    SetupHdmiTest(false);
#endif

    LogBootTime(BootKernel, "kernel started");
    LogBootTime(BootDevices, "screen, serial and timer ready");
    LogBootTime(BootMounted, "boot drive mounted");
    StartEventStream();
    FinishBootDrive();
#if RASPPI >= 5
    SetupHdmiTest(true);
#endif
    ListBootDrive();
    if (StartMachine()) {
        const TShutdownMode mode = RunMachine();
        // midi_out=uart か usb なら、実機の音源が鳴り続けないよう、鳴っている音を止めてから再起動する (300ms まで待つ)
        SilenceMidiUart(300);
        return mode;
    }
    return RunM0();
}

// ROM がないとき (M0 の動作): コア 1 で速度計測をし、USB の入力をログに出し、テストパターンを描く
TShutdownMode CKernel::RunM0() {
    // 2 番目以降のコアを起動する。コア 1 が速度計測を走らせている間も、コア 0 は USB を処理する
    s_benchMemory = new bench::Memory;
    if (s_benchMemory == nullptr) m_Logger.Write(FromKernel, LogError, "benchmark: out of memory");
    if (!m_Cores.Initialize()) m_Logger.Write(FromKernel, LogError, "cannot start secondary cores");
    m_Logger.Write(FromKernel, LogNotice, "USB keyboard / mouse / gamepad input is logged");
    ScanUsb(false);
    // ROM がなくても、ネットワークの口は使える (ROM やカーネルを送れるように)
    StartHostNet();

    bool reported = false;
    unsigned lastMask = 0;
    const unsigned deployTicks = m_DeploySeconds * 100; // 10ms 単位
    for (unsigned count = 0;; count++) {
        UpdateUsbDevices();
        // Circle のスピンロックは wfe で待ち、解放するときに sev を出さない。QEMU では待っているコアが
        // 起きないことがあるので (実機は排他モニタの解除で起きる)、ここで定期的に起こす
        CoreSev();
        unsigned mask = __atomic_load_n(&m_Cores.startedMask, __ATOMIC_RELAXED);
        if (mask != lastMask) {
            m_Logger.Write(FromKernel, LogNotice, "secondary cores started: mask=%X", mask);
            lastMask = mask;
        }
        if (!reported && __atomic_load_n(&m_Cores.benchDone, __ATOMIC_ACQUIRE)) {
            ReportBenchmark();
            reported = true;
        }
        // ログが流れるとカラーバーが消えるので、1 秒ごとに描き直す
        if (count % 100 == 0) DrawTestPattern();
        m_Screen.Rotor(0, count);
        // Ctrl + Alt + Delete で再起動する (X68000 を動かしていないので、書き戻すものはない)
        // POST /reboot?profile= の書き込みに失敗して once が残っているかもしれず、取り消せなければ再起動しない
        if (!RestartMustWait() && m_RebootRequest.take() && CancelProfileChoiceForRestart("Ctrl+Alt+Delete")) {
            m_Logger.Write(FromKernel, LogNotice, "restarting (Ctrl+Alt+Delete)");
            if (m_DeploySeconds != 0) FinishDeploy(false);
            PrepareRestart(); // 試している更新の本採用と、POST /update/apply か /reboot?tryboot=1 で頼まれた tryboot (update_menu.cpp)
            return ShutdownReboot;
        }
        if (WatchdogOn() && count % 100 == 0) KeepAlive();
        if (count >= 300 && m_HdmiGuard.on()) PollHdmiGuard(CTimer::GetClockTicks64()); // PollHdmiMode() と同じ
        if (m_DeploySeconds != 0) {
            if (count >= deployTicks) {
                CancelProfileChoice();
                FinishDeploy();
                return ShutdownReboot;
            }
        }
        if (m_HdmiRevert.due(CTimer::GetClockTicks64()) && !RestartMustWait()) { // hdmi_mode= が映っていない (RunMachine() と同じ)
            m_Logger.Write(FromKernel, LogWarning, "hdmi_mode: not confirmed in time; restarting");
            PrepareRestart();
            return ShutdownReboot;
        }
        if (!RestartMustWait() && NetRebootDue()) {
            m_Logger.Write(FromKernel, LogNotice, "restarting (requested over the network)");
            PrepareRestart();
            return ShutdownReboot;
        }
#ifdef PIX68K_OTA
        ServiceUpdateTrial(); // X68000 を動かせなくても、試している更新の仕上げか後始末はする
#endif
        ControlFan();
        // 10ms 待つ。ネットワークの口を動かしていれば、待つ間にそのタスクを動かす (なければ IdleUntil() で眠る)
        ServiceHostNet(10000);
    }
    return ShutdownHalt;
}

// USB の割り込みの中で覚えたキー、マウス、ゲームパッドの動きを、ログに書く。割り込みの中で書くと、UART の待ち (1 行 5ms ほど) で
// ほかの USB の処理が遅れる (#797)。文言は tools/qemu_smoke.sh が読む
void CKernel::WriteInputLog() {
    platform::InputLogEntry e;
    while (m_InputLog.pop(e)) {
        if (e.kind == platform::InputLogEntry::KEY) {
            CString msg;
            msg.Format("key: mod=%02X", (unsigned)e.mods);
            for (const uint8_t key : e.keys) {
                if (key == 0) continue;
                CString k;
                k.Format(" %02X", (unsigned)key);
                msg.Append(k);
            }
            m_Logger.Write(FromKernel, LogNotice, "%s (keyboard %u)", (const char*)msg, (unsigned)e.slot);
        } else if (e.kind == platform::InputLogEntry::PAD_DROPPED) {
            m_Logger.Write(FromKernel, LogNotice, "CYBER STICK %u: report dropped (buttons=%X hat=%d, %u so far)", (unsigned)e.slot,
                           e.buttons, e.hat, e.count);
        } else if (e.hat != platform::InputLogEntry::NO_HAT) {
            m_Logger.Write(FromKernel, LogNotice, "gamepad %u: buttons=%X hat=%d", (unsigned)e.slot, e.buttons, e.hat);
        } else {
            m_Logger.Write(FromKernel, LogNotice, "gamepad %u: buttons=%X", (unsigned)e.slot, e.buttons);
        }
    }
    for (int i = 0; i < 2; i++) {
        auto& log = m_PadComboLog[i];
        if (!__atomic_load_n(&log.pending, __ATOMIC_ACQUIRE)) continue;
        m_Logger.Write(FromKernel, LogNotice, "gamepad %d: %s%s", i + 1, log.text, log.refused ? " (menu open or saving)" : "");
        __atomic_store_n(&log.pending, false, __ATOMIC_RELEASE);
    }
    const unsigned dropped = m_InputLog.dropped();
    if (dropped != m_InputLogDropped) {
        m_Logger.Write(FromKernel, LogNotice, "input log: %u lines dropped", dropped - m_InputLogDropped);
        m_InputLogDropped = dropped;
    }
    if (m_MouseLog.pending()) {
        platform::MouseLog::Line line;
        EnterCritical();
        const bool taken = m_MouseLog.take(line, CTimer::GetClockTicks64(), CLOCKHZ);
        LeaveCritical();
        if (taken)
            m_Logger.Write(FromKernel, LogNotice, "mouse: buttons=%X dx=%d dy=%d wheel=%d", line.buttons, line.dx, line.dy, line.wheel);
    }
}

#if RASPPI == 5
// CM5 の USB 2.0 の口の先のキーボードで、レポートが抜けたか抜けたかもしれないとき (CDWHCIDevice が装置ごとに数える)、いまの状態を
// GET_REPORT で読む (#797。いつ読むかは platform/key_reread.h)。コア 0 の主ループから呼ぶ。1 回に 1 台まで
void CKernel::RereadKeyboards() {
    using platform::KeyReread;
    for (int s = 0; s < MaxKeyboards; s++) {
        CUSBKeyboardDevice* kb = m_pKeyboard[s];
        if (kb == nullptr || !kb->GetHost()->IsDWHCI()) continue;
        const TPix68kDeviceState& state = kb->GetDevice()->m_Pix68kState;
        EnterCritical();
        const unsigned lost = state.nLost, suspect = state.nMaybeLost;
        const bool held = m_KeyMerge.any(s);
        const u32 reports = m_KeyReports[s];
        LeaveCritical();
        KeyReread& reread = m_KeyReread[s];
        const KeyReread::Action action = reread.update(lost, suspect, reports, held, CTimer::GetClockTicks64(), CLOCKHZ);
        KeyReread::Result result = action == KeyReread::RELEASE ? KeyReread::LET_GO : KeyReread::IGNORE;
        alignas(128) u8 report[128] = {}; // DMA のバッファ
        bool ok = false, changed = false;
        if (action == KeyReread::READ) {
            constexpr u16 INPUT = 1; // HID 1.11 の 7.2.1
            constexpr int SIZE = 8;  // ブートプロトコルのキーボードのレポート (HID 1.11 の付録 B)
            // 答えなければ 0.5 秒で取り消しを始める (止まるまで最大 0.1 秒ほど。ふつうは数 ms で終わる)。その間、主ループが止まる
            u64& deadline = kb->GetDevice()->m_Pix68kState.nControlDeadline;
            deadline = CTimer::GetClockTicks64() + CLOCKHZ / 2;
            // レポートプロトコルにしたキーボード (#805) で Report ID があれば、先頭の 1 バイトが ID になる
            const u8 id = usb_hid::KeyboardReportId(kb);
            const int size = SIZE + (id != 0);
            ok = kb->GetHost()->ControlMessage(kb->GetEndpoint0(), REQUEST_IN | REQUEST_CLASS | REQUEST_TO_INTERFACE, GET_REPORT,
                                               INPUT << 8 | id, kb->GetInterfaceNumber(), report, size) == size &&
                 (id == 0 || report[0] == id);
            if (id != 0) memmove(report, report + 1, SIZE);
            deadline = 0;
        }
        if (action != KeyReread::NONE) {
            EnterCritical();
            // 読んでいる間にレポートが届いていれば、そちらのほうが新しいかもしれないので使わない
            const bool unchanged = m_KeyReports[s] == reports;
            if (action == KeyReread::READ)
                result = reread.done(ok, held && platform::sameHeldKeys(report, m_KeyLast[s][0], m_KeyLast[s] + 2), unchanged);
            if (result == KeyReread::LET_GO) memset(report, 0, sizeof report);
            if (result != KeyReread::IGNORE && unchanged) {
                changed = held && !(report[0] | report[2] | report[3] | report[4] | report[5] | report[6] | report[7]);
                memcpy(m_KeyLast[s], report, sizeof m_KeyLast[s]);
                KeyReport(s, report[0], report + 2);
            }
            LeaveCritical();
        }
        if (reread.trust() != m_KeyTrustLogged[s]) {
            m_KeyTrustLogged[s] = reread.trust();
            m_Logger.Write(FromKernel, LogNotice, "keyboard %d: GET_REPORT %s", s + 1,
                           reread.trust() == KeyReread::TRUSTED ? "returns the keys held, used if a report may be lost"
                                                                : "does not return the keys held, not used");
        }
        if (action == KeyReread::READ && reread.resting() != 0)
            m_Logger.Write(FromKernel, LogNotice, "keyboard %d: GET_REPORT fails, tried again after %u s", s + 1, reread.resting());
        if (action == KeyReread::NONE) continue;
        // 抜けたか、抜けたかもしれないときに、読み直した結果を使ったか。同じ行を毎秒は書かない
        if (result == KeyReread::IGNORE || (result == KeyReread::APPLY && !changed && m_KeyRereadLogged[s])) return;
        m_KeyRereadLogged[s] = true;
        m_Logger.Write(FromKernel, LogNotice, "keyboard %d: a report may be lost (%u, %u); %s%s", s + 1, lost, suspect,
                       result == KeyReread::APPLY ? "read again" : "cannot read it", changed ? ", keys released" : "");
        return;
    }
}
#endif

void CKernel::UpdateUsbDevices() {
    WriteInputLog();
    if (!m_UsbOk) return;
#if RASPPI == 5
    RereadKeyboards();
#endif
    // FinishBootDrive() が USB メモリを待つ間に処理した分 (m_UsbDevicesPending) も、ここで装置を登録する
    const bool changed = m_USBHCI.UpdatePlugAndPlay();
    if (!changed && !m_UsbDevicesPending) return;
    m_UsbDevicesPending = false;
    // キーボード: ukbd1 から ukbd8 のうち、まだ使っていないものを空いている枠に入れる (4 台まで)。
    // Circle は外したキーボードの番号を次につないだものに使い回すので、番号ではなく装置で見分ける
    for (unsigned n = 1; n <= 8; n++) {
        CString name;
        name.Format("ukbd%u", n);
        CUSBKeyboardDevice* kb = (CUSBKeyboardDevice*)m_DeviceNameService.GetDevice(name, FALSE);
        if (kb == nullptr) continue;
        int slot = -1;
        bool used = false;
        for (int s = 0; s < MaxKeyboards; s++) {
            if (m_pKeyboard[s] == kb) used = true;
            if (slot < 0 && m_pKeyboard[s] == nullptr) slot = s;
        }
        if (used) continue;
        if (slot < 0) {
            static bool warned = false;
            if (!warned)
                m_Logger.Write(FromKernel, LogWarning, "%s: more than %d keyboards; not used", (const char*)name,
                               MaxKeyboards);
            warned = true;
            break;
        }
        m_pKeyboard[slot] = kb;
        SetupKeyLayout(slot, name);
        // ハンドラの引数は枠の番号 + 1 (0 は nullptr と見分けられないので使わない)。外したときのハンドラは、コア 0 の
        // タスク (UpdatePlugAndPlay() の中の装置の削除) からしか呼ばれないので、割り込みと重ならない
        kb->RegisterRemovedHandler(KeyboardRemovedHandler, (void*)(uintptr)(slot + 1));
        // Circle はハンドラの関数と引数を別々に書くので、その間にレポートの割り込みが来ないよう、割り込みを止めて登録する
        EnterCritical();
        kb->RegisterKeyStatusHandlerRaw(KeyStatusHandlerRaw, FALSE, (void*)(uintptr)(slot + 1));
        LeaveCritical();
    }
    // マウス: mouse1 から mouse8 のうち、まだ使っていないものを空いている枠に入れる (4 台まで)。Argon ONE UP では、内蔵の
    // キーボードの機器 2 つがどちらもマウスの口を持つので、外付けの USB マウスは mouse3 になる (#797)
    for (unsigned n = 1; n <= 8; n++) {
        CString name;
        name.Format("mouse%u", n);
        CMouseDevice* mouse = (CMouseDevice*)m_DeviceNameService.GetDevice(name, FALSE);
        if (mouse == nullptr) continue;
        int slot = -1;
        bool used = false;
        for (int s = 0; s < MaxMice; s++) {
            if (m_pMouse[s] == mouse) used = true;
            if (slot < 0 && m_pMouse[s] == nullptr) slot = s;
        }
        if (used) continue;
        if (slot < 0) break;
        m_pMouse[slot] = mouse;
        mouse->RegisterRemovedHandler(MouseRemovedHandler, (void*)(uintptr)(slot + 1));
        // ハンドラの関数と引数は別々に書かれるので、割り込みを止めて登録する (キーボードと同じ)
        EnterCritical();
        mouse->RegisterStatusHandler(MouseStatusHandler, (void*)(uintptr)(slot + 1));
        LeaveCritical();
        m_Logger.Write(FromKernel, LogNotice, "mouse attached (%s)", (const char*)name);
    }
    // ゲームパッド: upad1 から upad4 のうち、まだ使っていないものを空いている枠 (ジョイスティック 1、2) に入れる
    for (unsigned n = 1; n <= 4; n++) {
        CString name;
        name.Format("upad%u", n);
        CUSBGamePadDevice* pad = (CUSBGamePadDevice*)m_DeviceNameService.GetDevice(name, FALSE);
        if (pad == nullptr || pad == m_pGamePad[0] || pad == m_pGamePad[1]) continue;
        unsigned vid = 0, pid = 0;
        CUSBDevice* dev = pad->GetDevice();
        const TUSBDeviceDescriptor* desc = dev ? dev->GetDeviceDescriptor() : nullptr;
        if (desc != nullptr) {
            vid = desc->idVendor;
            pid = desc->idProduct;
        }
        // ZUIKI X68000 Z のキーボードの interface 1 (HID、class 3/0/0。LED の Feature report を受ける) は、レポート記述子に
        // ボタンなどがあると Circle がゲームパッドにする。ジョイスティックにはしない (#565。記述子の中身はまだ調べていない)
        if (platform::isZuikiKeyboard((uint16_t)vid, (uint16_t)pid)) {
            m_Logger.Write(FromKernel, LogNotice, "%s: ZUIKI X68000 Z keyboard (interface %u); not used as a gamepad",
                           (const char*)name, (unsigned)pad->GetInterfaceNumber());
            continue;
        }
        // 同じパッドを Bluetooth で使っていたら、そのスロットを引き継ぐ (#736)
        platform::BtAddr addr;
        const bool hasAddr = ReadPadAddress(pad, n, addr);
        const platform::PadPorts::Result port = m_PadPorts.attachUsb(hasAddr ? &addr : nullptr);
        const int slot = port.port;
        if (slot < 0) continue; // 空きがない。あとの番号に、Bluetooth で使っているパッドがあるかもしれない
        if (port.link >= 0) {
            ReleasePadSlot(slot, true);
            m_BtOnUsbLogged[port.link] = true;
            m_Logger.Write(FromKernel, LogNotice, "joystick %d: the same gamepad is on USB and Bluetooth; using USB", slot + 1);
        }
        m_PadIndex[slot] = n - 1;
        m_PadKnown[slot] = (pad->GetProperties() & GamePadPropertyIsKnown) != 0;
        m_PadCyberUsb[slot] = platform::isCyberUsb((uint16_t)vid, (uint16_t)pid); // USB の CYBER STICK (#591)
        m_CyberUsbDropped[slot] = 0; // 捨てたレポートの数は、つないだ機器ごとに数える
        m_CyberUsbDropLogTicks[slot] = 0;
        // 状態の通知 (USB の割り込み) が読むので、登録する前に決める
        const platform::PadMap* saved = m_PadMaps.find((uint16_t)vid, (uint16_t)pid, pad->GetInterfaceNumber());
        const platform::PadLayout* builtin = platform::findPadLayout((uint16_t)vid, (uint16_t)pid);
        const platform::PadMapping mapping = platform::choosePadMapping(saved, m_PadKnown[slot], builtin);
        m_PadMap[slot] = mapping == platform::PadMapping::SAVED ? saved : nullptr;
        m_PadLayout[slot] = mapping == platform::PadMapping::BUILTIN ? builtin : nullptr;
        if (port.link >= 0 && m_PadMap[slot] != nullptr) StartPadSwap(slot);
        const platform::PadTraits traits = platform::padTraits((uint16_t)vid, m_PadKnown[slot], m_PadLayout[slot]);
        m_PadSony[slot] = traits.sony;
        m_PadNintendo[slot] = traits.nintendo;
        m_PadSticks[slot] = traits.sticks;
        m_UsbSony[slot] = platform::sonyUsbKind((uint16_t)vid, (uint16_t)pid);
        m_UsbSonyState[slot] = platform::Ds4State();
        m_LastPadButtons[slot] = 0;
        m_LastPadHat[slot] = -2;
        m_PadWant[slot] = 0;
        m_PadSent[slot] = -1;
        m_PadHat[slot].reset(HatBase(pad, m_PadKnown[slot]));
        m_pGamePad[slot] = pad;
        m_PadAttachTicks[slot] = CTimer::GetClockTicks64();
        m_PadDirection[slot] = false;
        m_PadRawValid[slot] = false; // 前のゲームパッドの生の値を使わない (ServicePadSetup())
        m_BootPadBits[slot] = 0; // 起動の組み合わせのメニュー (boot_menu.cpp の PadStartFilter)
        m_BootPadReports[slot] = 0;
        pad->RegisterRemovedHandler(GamePadRemovedHandler);
        pad->RegisterStatusHandler(GamePadStatusHandler);
        m_Logger.Write(FromKernel, LogNotice, "gamepad attached (%s, %04x:%04x, joystick %d%s%s)", (const char*)name, vid,
                       pid, slot + 1,
                       mapping == platform::PadMapping::SAVED     ? ", layout from pads.txt"
                       : m_PadCyberUsb[slot]                      ? ", CYBER STICK"
                       : mapping == platform::PadMapping::CIRCLE  ? ""
                       : mapping == platform::PadMapping::BUILTIN ? ", layout "
                                                                  : ", unknown layout",
                       m_PadLayout[slot] ? m_PadLayout[slot]->name : "");
        if (hasAddr) LogPadPair();
    }
}

// device tree の /chosen/rpi-country-code (Pi 400 の配列の番号。なければ 0) を読む。Circle の GetDTB() は Pi 4 以降だけにある。
// FindProperty() は見つからないと警告をログに出すので、読むのは起動して最初の 1 回だけにし、あとは覚えた値を返す
uint32_t CKernel::RpiCountryCode() {
    static bool read = false;
    static uint32_t value = 0;
    if (read) return value;
    read = true;
#if RASPPI >= 4
    if (const CDeviceTreeBlob* dtb = CMachineInfo::Get()->GetDTB()) {
        if (const TDeviceTreeNode* chosen = dtb->FindNode("/chosen")) {
            const TDeviceTreeProperty* prop = dtb->FindProperty(chosen, "rpi-country-code");
            if (prop != nullptr && dtb->GetPropertyValueLength(prop) >= 4) value = dtb->GetPropertyValueWord(prop, 0);
        }
    }
#endif
    return value;
}

// つないだキーボードの VID:PID と HID 記述子の bCountryCode (Pi 400 では device tree の rpi-country-code も) を読み、キーの書き換え方を決めてログに出す
// (pix68k.cfg の keyboard= が auto でなければ、その種類にする)。Pi 400 の本体のキーボードは 04d9:0007。
// キーボードごとに決めるので、Pi 400 に外付けの USB キーボードをつないでも、外付けのほうは普通のキーボードとして扱う
void CKernel::SetupKeyLayout(int slot, const char* name) {
    CUSBKeyboardDevice* kb = m_pKeyboard[slot];
    unsigned vid = 0, pid = 0;
    uint8_t country = 0;
    CUSBDevice* dev = kb->GetDevice();
    const TUSBDeviceDescriptor* desc = dev ? dev->GetDeviceDescriptor() : nullptr;
    if (desc != nullptr) {
        vid = desc->idVendor;
        pid = desc->idProduct;
    }
    const TUSBConfigurationDescriptor* config = dev ? dev->GetConfigurationDescriptor() : nullptr;
    if (config != nullptr)
        platform::hidCountryCode((const uint8_t*)config, config->wTotalLength, kb->GetInterfaceNumber(), country);
    // 自動のときは、Pi 400 の上でだけ Pi 400 のキーボードとみなす (04d9 はほかのキーボードにもある VID のため)
    const bool pi400 = CMachineInfo::Get()->GetMachineModel() == MachineModel400;
    // Pi 400 の配列の番号 (device tree の /chosen/rpi-country-code。ファームウェアが入れる。7 = 日本、4 = 米国。#359)
    const uint32_t rpiCountry = pi400 && m_KeyLayoutAuto ? RpiCountryCode() : 0;
    platform::KeyLayout layout = m_KeyLayoutAuto
                                     ? platform::detectKeyLayout((uint16_t)vid, (uint16_t)pid, country, rpiCountry, pi400)
                                     : m_KeyLayoutCfg;
    // 書き換え方は USB の割り込みからも読むので、割り込みを止めて変える
    EnterCritical();
    m_KeyRemap[slot].setLayout(layout);
    m_KeyMerge.clear(slot);
#if RASPPI == 5
    m_KeyRereadLogged[slot] = false;
    m_KeyTrustLogged[slot] = platform::KeyReread::UNKNOWN;
    memset(m_KeyLast[slot], 0, sizeof m_KeyLast[slot]);
    if (dev != nullptr) // 試験用の出力を出すときは、読み直せるキーボードかを、つないだときに 1 回確かめる
        m_KeyReread[slot].reset(dev->m_Pix68kState.nLost, dev->m_Pix68kState.nMaybeLost, g_bPix68kUSBLog);
#endif
    LeaveCritical();
    m_Leds[slot].reset();
    m_KbdZuiki[slot] = platform::isZuikiKeyboard((uint16_t)vid, (uint16_t)pid);
    m_Logger.Write(FromKernel, LogNotice, "keyboard attached (%04x:%04x, country %u, rpi-country %u, layout %s%s, %s, keyboard %d, interface %u)",
                   vid, pid, (unsigned)country, (unsigned)rpiCountry, platform::keyLayoutName(layout), m_KeyLayoutAuto ? ", auto" : "", name,
                   slot + 1, (unsigned)kb->GetInterfaceNumber());
    if (m_BootTicks[BootKeyboard] == 0) LogBootTime(BootKeyboard, "keyboard attached");
}

// ゲームパッドのハットの論理最小値 (0 か 1。分からなければ -1 で、値から決める)。pix68k.cfg の hat= で
// 決めていればそれ、Circle が配置を知っている機種 (専用のドライバ) は 0-7 で渡すので 0、そのほかは
// HID のレポート記述子を読み直して調べる。Circle の CUSBGamePadStandardDevice は読んだ記述子を private に
// 持っていて外から参照できないので、Circle が列挙のときに成功させたのと同じ要求 (HID 記述子に書かれた
// 正確な長さ) を送る。長さを多めに頼むと、Pi 3 のハブの下のスプリット転送で短いパケットで終われず、
// コア 0 が止まることがある (このバージョンの Circle の DWHCI は制御転送にタイムアウトがない)
int CKernel::HatBase(CUSBGamePadDevice* pad, bool known) {
    if (m_HatBase >= 0) return m_HatBase;
    if (known) return 0;
    CUSBDevice* dev = pad->GetDevice();
    const TUSBConfigurationDescriptor* config = dev ? dev->GetConfigurationDescriptor() : nullptr;
    uint8_t type = 0;
    unsigned length = 0;
    if (config == nullptr ||
        !platform::hidReportDescriptorInfo((const uint8_t*)config, config->wTotalLength, pad->GetInterfaceNumber(),
                                           type, length)) {
        m_Logger.Write(FromKernel, LogNotice, "gamepad hat: no HID descriptor; deciding from values");
        return -1;
    }
    u8* desc = new u8[length];
    if (desc == nullptr) return -1;
    const int got = pad->GetHost()->GetDescriptor(pad->GetEndpoint0(), type, DESCRIPTOR_INDEX_DEFAULT, desc, length,
                                                  REQUEST_IN | REQUEST_TO_INTERFACE, pad->GetInterfaceNumber());
    int lmin = 0, lmax = 0, base = -1;
    if (got == (int)length && platform::hidHatLogicalRange(desc, length, lmin, lmax) && (lmin == 0 || lmin == 1)) {
        base = lmin;
        m_Logger.Write(FromKernel, LogNotice, "gamepad hat: logical %d..%d", lmin, lmax);
    } else {
        m_Logger.Write(FromKernel, LogNotice, "gamepad hat: cannot read the logical range (%d of %u bytes); "
                       "deciding from values", got, length);
    }
    delete[] desc;
    return base;
}

// upad<n> がソニーのゲームパッドなら、フィーチャーレポートでパッドの Bluetooth のアドレスを読む (platform/sony_pad.h)。
// Bluetooth を使っていなければ読まない (要らないので)。長さはレポート記述子のとおりに頼む (HatBase() と同じ理由)。
// 記述子にそのレポートがなければ、頼まない。アドレスはログに出さない。
// 読むのもログに出すのも、つないでいる間に 1 回だけ (読めなかったときも。platform::PadAddressCache)
bool CKernel::ReadPadAddress(CUSBGamePadDevice* pad, unsigned n, platform::BtAddr& addr) {
    if (m_Bt.GetState() == CBtPads::State::OFF || m_Bt.GetState() == CBtPads::State::FAILED) return false;
    CUSBDevice* dev = pad->GetDevice();
    const TUSBDeviceDescriptor* id = dev ? dev->GetDeviceDescriptor() : nullptr;
    const uint8_t report = id != nullptr ? platform::sonyPadAddressReport(id->idVendor, id->idProduct) : 0;
    if (report == 0) return false;
    if (const platform::PadAddressCache::Entry* e = m_PadAddresses.find(pad)) {
        if (e->ok) addr = e->addr;
        return e->ok;
    }
    const TUSBConfigurationDescriptor* config = dev->GetConfigurationDescriptor();
    const u8 iface = pad->GetInterfaceNumber();
    uint8_t type = 0;
    unsigned length = 0, size = 0;
    bool ok = false;
    if (config != nullptr && platform::hidReportDescriptorInfo((const uint8_t*)config, config->wTotalLength, iface, type, length)) {
        u8* desc = new u8[length];
        if (desc != nullptr && pad->GetHost()->GetDescriptor(pad->GetEndpoint0(), type, DESCRIPTOR_INDEX_DEFAULT, desc, length,
                                                             REQUEST_IN | REQUEST_TO_INTERFACE, iface) == (int)length)
            size = platform::hidFeatureReportSize(desc, length, report);
        delete[] desc;
    }
    if (size >= 7 && size <= 64) {
        constexpr u16 FEATURE = 3; // HID 1.11 の 7.2.1
        u8* buf = new u8[size];
        ok = buf != nullptr &&
             pad->GetHost()->ControlMessage(pad->GetEndpoint0(), REQUEST_IN | REQUEST_CLASS | REQUEST_TO_INTERFACE, GET_REPORT,
                                            (u16)(FEATURE << 8 | report), iface, buf, (u16)size) == (int)size &&
             platform::sonyPadAddress(buf, size, report, addr);
        delete[] buf;
    }
    if (ok)
        m_Logger.Write(FromKernel, LogNotice, "upad%u: Bluetooth address read over USB", n);
    else
        m_Logger.Write(FromKernel, LogWarning, "upad%u: cannot read the Bluetooth address over USB (report %02x, %u bytes); "
                       "if it is also connected over Bluetooth, it counts as two gamepads", n, (unsigned)report, size);
    if (m_PadAddresses.store(pad, ok ? &addr : nullptr)) pad->RegisterRemovedHandler(PadAddressRemovedHandler);
    return ok;
}

// アドレスを読んだ USB のパッドが外れた (ポートに入れなかったものも)。GamePadRemovedHandler() とは別に登録する
void CKernel::PadAddressRemovedHandler(CDevice* device, void*) {
    s_pThis->m_PadAddresses.forget((CUSBGamePadDevice*)device);
}

// USB キーボードのレポート (USB の割り込み)。arg はキーボードの枠の番号 + 1 (nullptr か範囲外なら捨てる)
void CKernel::KeyStatusHandlerRaw(unsigned char modifiers, const unsigned char rawKeys[6], void* arg) {
    const int slot = (int)(uintptr)arg - 1;
    if (slot < 0 || slot >= MaxKeyboards) return;
#if RASPPI == 5
    s_pThis->m_KeyReports[slot] = s_pThis->m_KeyReports[slot] + 1;
    s_pThis->m_KeyLast[slot][0] = modifiers;
    memcpy(s_pThis->m_KeyLast[slot] + 2, rawKeys, 6);
#endif
    s_pThis->KeyReport(slot, modifiers, rawKeys);
    if (s_pThis->m_pEmulator != nullptr) return;
    // 前と同じ内容のレポートでは出さない
    if (!s_pThis->m_KeyLog[slot].changed(modifiers, rawKeys)) return;
    platform::InputLogEntry e;
    e.kind = platform::InputLogEntry::KEY;
    e.slot = (uint8_t)(slot + 1);
    e.mods = modifiers;
    memcpy(e.keys, rawKeys, sizeof e.keys);
    s_pThis->m_InputLog.push(e);
}

// キーボードを外した。そのキーボードで押していたキーだけを離したことにする (ほかのキーボードで押しているキーはそのまま)
void CKernel::KeyboardRemovedHandler(CDevice* device, void* context) {
    CKernel* k = s_pThis;
    const int slot = (int)(uintptr)context - 1; // 枠の番号 + 1
    if (slot < 0 || slot >= MaxKeyboards || k->m_pKeyboard[slot] != (CUSBKeyboardDevice*)device) return;
    k->m_Logger.Write(FromKernel, LogNotice, "keyboard removed (keyboard %d)", slot + 1);
    k->m_Leds[slot].reset(); // 次にこの枠に入れたキーボードに LED を送り直す
    k->m_KbdZuiki[slot] = false;
    // キューの書き手を 1 つにするため、USB の割り込みを止めて送る
    EnterCritical();
    k->m_pKeyboard[slot] = nullptr;
    k->m_KeyLog[slot].reset();
    k->m_KeyRemap[slot].reset(); // 押していたキーの置き換え先と Num Lock の状態を忘れる
    k->m_KeyMerge.clear(slot);
    k->m_VolumeKeys.set(slot, 0);
    k->DispatchKeys();
    LeaveCritical();
}

// USB マウス (USB の割り込み)。X68000 を動かしていれば、移動量とボタンをコア 1 に送る
// (Circle のボタンのビット: bit0 左、bit1 右、bit2 中。InputSink::MOUSE_* と同じ)。
// キューが満杯で送れなかった分は m_Mouse が溜めていて、コア 0 の主ループで送り直す
void CKernel::MouseStatusHandler(unsigned buttons, int dx, int dy, int wheel, void* arg) {
    const int slot = (int)(uintptr)arg - 1;
    if (slot < 0 || slot >= MaxMice || s_pThis->m_pMouse[slot] == nullptr) return; // 外している途中なら使わない
    // 何台かあれば、押しているボタンを合わせる
    s_pThis->m_MouseHeld[slot] = (u8)(buttons & 7);
    buttons = 0;
    for (u8 b : s_pThis->m_MouseHeld) buttons |= b;
    if (s_pThis->m_pEmulator != nullptr) {
        const bool toMenu = s_pThis->InputToMenu() || s_pThis->m_MouseClosing;
        const u8 send = s_pThis->m_MouseMask.report((u8)buttons, toMenu);
        if (toMenu) return; // 設定メニューかミキサーを開いている間と、入力を捨て始めるところでは送らない
        Emulator* emu = s_pThis->m_pEmulator;
        s_pThis->m_Mouse.report(dx, dy, s_pThis->m_MouseButtons.set(platform::MouseButtons::USB, send),
                                [emu](int x, int y, uint8_t b) { return emu->mouseEvent(x, y, b); });
        return;
    }
    s_pThis->m_MouseLog.push(buttons, dx, dy, wheel);
}

void CKernel::MouseRemovedHandler(CDevice* device, void* context) {
    const int slot = (int)(uintptr)context - 1;
    if (slot < 0 || slot >= MaxMice || s_pThis->m_pMouse[slot] != (CMouseDevice*)device) return;
    s_pThis->m_Logger.Write(FromKernel, LogNotice, "mouse removed");
    // 枠を空けてから送り終えるまで、USB の割り込みを止める (ほかのマウスの入力と入れ違わないように。キューの書き手も 1 つになる)
    EnterCritical();
    s_pThis->m_pMouse[slot] = nullptr; // このあと届いた入力は使わない
    s_pThis->m_MouseHeld[slot] = 0;
    if (s_pThis->m_pEmulator != nullptr) {
        // 外したマウスで押したままのボタンを離す。ほかのマウスで押しているボタンは、そのまま
        u8 buttons = 0;
        for (u8 b : s_pThis->m_MouseHeld) buttons |= b;
        const u8 send = s_pThis->m_MouseMask.report(buttons, s_pThis->InputToMenu() || s_pThis->m_MouseClosing);
        Emulator* emu = s_pThis->m_pEmulator;
        s_pThis->m_Mouse.report(0, 0, s_pThis->m_MouseButtons.set(platform::MouseButtons::USB, send),
                                [emu](int x, int y, uint8_t b) { return emu->mouseEvent(x, y, b); });
#if RASPPI == 5
        if (s_pThis->m_PtpDevice == (CMouseDevice*)device) { // ほかのマウスを外しても、使っているタッチパッドは止めない
            s_pThis->m_TouchPacer.disconnect(platform::TouchMousePacer::USB_PAD);
            s_pThis->PumpTouchMouse();
        }
#endif
    }
#if RASPPI == 5
    if (s_pThis->m_PtpDevice == (CMouseDevice*)device) {
        s_pThis->m_PtpMouse.reset();
        s_pThis->m_PtpDevice = nullptr;
    }
#endif
    LeaveCritical();
}

#if RASPPI == 5
// USB のタッチパッドが絶対の座標で送ってきたレポート (USB の割り込み。tools/circle_dwc2.patch の usbmouse.cpp から。#797)
void CKernel::PtpReportHandler(CMouseDevice* device, const platform::PtpLayout& layout, const u8* report, unsigned size) {
    CKernel* k = s_pThis;
    // 枠に入れていないもの (5 台目から) は使わない。外したときに、押したままのボタンを離せないため
    bool known = false;
    for (int s = 0; s < MaxMice; s++) known |= k->m_pMouse[s] == device;
    if (!known) return;
    if (k->m_PtpDevice != device) { // 別のタッチパッドに触れた。前のものの指の位置と比べず、押したままなら離す
        if (k->m_PtpDevice != nullptr) k->m_TouchPacer.disconnect(platform::TouchMousePacer::USB_PAD);
        k->m_PtpMouse.reset();
        k->m_PtpDevice = device;
    }
    const bool blocked = k->m_pEmulator == nullptr || k->InputToMenu() || k->m_MouseClosing || k->m_pEmulator->discardingInput();
    const unsigned ms = (unsigned)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    const platform::PtpMouse::Result r = k->m_PtpMouse.report(layout, report, size, ms, blocked);
    if (blocked) return;
    constexpr int pad = platform::TouchMousePacer::USB_PAD;
    k->m_TouchPacer.take(pad, r.move, blocked);
    if (r.tap != 0) {
        k->m_TouchPacer.add(pad, 0, 0, r.tap);
        k->m_TouchPacer.add(pad, 0, 0, 0);
    }
    k->PumpTouchMouse();
}
#endif

// USB ゲームパッド (USB の割り込み)。X68000 を動かしていればジョイスティックのビットに直してコア 1 に送り、
// 動かしていなければボタンが変わったときだけログに出す (アナログ軸は値が細かく揺れるので出さない)
void CKernel::GamePadStatusHandler(unsigned index, const TGamePadState* state) {
    CKernel* k = s_pThis;
    int slot = -1;
    for (int s = 0; s < 2; s++)
        if (k->m_pGamePad[s] != nullptr && k->m_PadIndex[s] == index) slot = s;
    if (slot < 0) return;
    // タッチパッドは TGamePadState に入らないので、レポートをそのまま読む (tools/circle_gamepad_patch.sh)
    if (k->m_UsbSony[slot] != platform::BT_PAD_UNKNOWN) {
        const CUSBGamePadDevice* pad = k->m_pGamePad[slot];
        if (platform::sonyUsbParse(k->m_UsbSony[slot], pad->GetRawReport(), pad->GetRawReportSize(), k->m_UsbSonyState[slot]))
            k->UpdatePadTouch(slot, k->m_UsbSonyState[slot]);
    }
    k->HandlePadState(slot, index, state);
}

// タッチパッド: サイバースティックにしたポートではスロットル、ほかでは X68000 のマウス (#757)。
// USB (割り込み) と Bluetooth (主ループ。割り込みを止めて呼ぶ) の両方が通る
void CKernel::UpdatePadTouch(int slot, const platform::Ds4State& state) {
    // X68000 を動かす前と、設定メニューやミキサーを開いている間と、FUK の読み出しなどで入力を捨てている間は動かさない
    const bool blocked = m_pEmulator == nullptr || InputToMenu() || m_MouseClosing || m_pEmulator->discardingInput();
    const bool cyber = m_Settings.joy[slot] == platform::JOY_CYBER;
    platform::sonyTouchThrottle(m_CyberTouch[slot], state, blocked || !cyber);
    const platform::PadMap* map = m_PadMap[slot];
    const bool click = (state.buttons & platform::DS4_TOUCHPAD) != 0 && !(map != nullptr && platform::padMapUsesTouchClick(*map, state.kind));
    const platform::TouchMouse::Move move = platform::sonyTouchMouse(m_TouchMouse[slot], state, click, blocked || cyber);
    // blocked の間は送らない (止めるときに ReleaseMouse() で離してある)
    if (blocked) return;
    m_TouchPacer.take(slot, move, blocked);
    PumpTouchMouse();
}

struct CKernel::TouchPort {
    CKernel* k;
    bool full() const { return k->m_Mouse.pending(); }
    uint16_t queued() const { return k->m_pEmulator->mouseQueued(); }
    bool taken(uint16_t seq) const { return k->m_pEmulator->mouseTaken(seq); }
    bool reading() const { return k->m_pEmulator->mouseReading(); }
    void report(int dx, int dy, uint8_t buttons) const {
        Emulator* emu = k->m_pEmulator;
        k->m_Mouse.report(dx, dy, k->m_MouseButtons.set(platform::MouseButtons::TOUCH, buttons),
                          [emu](int x, int y, uint8_t b) { return emu->mouseEvent(x, y, b); });
    }
};

// タッチパッドのためた動きとボタンのうち、いま送れる分を送る (USB の割り込みか、割り込みを止めたコア 0 から呼ぶ)
void CKernel::PumpTouchMouse() { m_TouchLink.pump(m_TouchPacer, TouchPort{this}); }
bool CKernel::TouchMouseReady() const { return m_TouchLink.ready(m_TouchPacer, TouchPort{const_cast<CKernel*>(this)}); }

// USB の CYBER STICK (#591) の生の値 (Circle の CUSBGamePadStandardDevice が、レポート記述子のとおりに並べたもの)
static platform::CyberUsbReport CyberUsbReportOf(const platform::PadRaw& raw, int hat) {
    platform::CyberUsbReport r;
    r.buttons = raw.buttons;
    r.hat = hat;
    r.naxes = raw.naxes < 4 ? raw.naxes : 4;
    for (int i = 0; i < r.naxes; i++) {
        const int v = raw.axes[i].value;
        r.axis[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    return r;
}

// ゲームパッドの状態を、スロットのジョイスティックに反映する。USB のゲームパッド (USB の割り込み) と、Bluetooth の
// ゲームパッド (主ループ。割り込みを止めて呼ぶ) の両方が通る
void CKernel::HandlePadState(int slot, unsigned index, const TGamePadState* state) {
    CKernel* k = this;
    // pad_log=on: ボタンとハットの生の値が変わったらログに出す (配置の分からないゲームパッドの並びを調べるため)
    const int rawHat = state->nhats > 0 ? state->hats[0] : -1;
    if (k->m_PadLog && (state->buttons != k->m_LastPadButtons[slot] || rawHat != k->m_LastPadHat[slot])) {
        k->m_LastPadButtons[slot] = state->buttons;
        k->m_LastPadHat[slot] = rawHat;
        platform::InputLogEntry e;
        e.kind = platform::InputLogEntry::PAD;
        e.slot = (uint8_t)(slot + 1);
        e.buttons = state->buttons;
        e.hat = rawHat;
        k->m_InputLog.push(e);
    }
    // USB の CYBER STICK (#591) がまれに送る、中身の違うレポートは捨てる (platform::cyberUsbReportValid())
    if (k->m_PadCyberUsb[slot] && !platform::cyberUsbReportValid(state->buttons, rawHat < 0 ? 8 : rawHat)) {
        // 捨てたことをログに出す (多くても 5 秒に 1 回。本体のスイッチなどで、ずっと捨て続けていないかを見るため)
        const u64 now = CTimer::GetClockTicks64();
        k->m_CyberUsbDropped[slot]++;
        if (now - k->m_CyberUsbDropLogTicks[slot] >= 5 * CLOCKHZ) {
            k->m_CyberUsbDropLogTicks[slot] = now;
            platform::InputLogEntry e;
            e.kind = platform::InputLogEntry::PAD_DROPPED;
            e.slot = (uint8_t)(slot + 1);
            e.buttons = state->buttons;
            e.hat = rawHat;
            e.count = k->m_CyberUsbDropped[slot];
            k->m_InputLog.push(e);
        }
        return;
    }
    // VID:PID で並びの分かるゲームパッド (platform::findPadLayout()) は、Circle が配置を知っているものと同じビットに並べ直す
    const platform::PadLayout* layout = k->m_PadLayout[slot];
    platform::GamePadInput in;
    const platform::PadMap* map = k->m_PadMap[slot];
    int hat0 = state->nhats > 0 ? k->m_PadHat[slot].decode(state->hats[0]) : 8;
    platform::PadRaw raw;
    {
        raw.buttons = state->buttons;
        raw.nhats = state->nhats < platform::PadRaw::HAT_COUNT ? state->nhats : platform::PadRaw::HAT_COUNT;
        for (int i = 0; i < raw.nhats; i++) raw.hats[i] = state->hats[i];
        raw.naxes = state->naxes < platform::PadRaw::AXIS_COUNT ? state->naxes : platform::PadRaw::AXIS_COUNT;
        for (int i = 0; i < raw.naxes; i++)
            raw.axes[i] = {state->axes[i].value, state->axes[i].minimum, state->axes[i].maximum};
    }
    // ゲームパッドの設定 (ServicePadSetup()) が見る。変わったときだけ送ってくる機種で、開く前から押していたものも分かるよう、いつも残す
    k->m_PadRaw[slot] = raw;
    k->m_PadRawValid[slot] = true;
    // サイバースティックに使えるゲームパッドか (joy1= / joy2= が cyber で、Circle が配置を知っていて、pads.txt の割り当てが
    // ない)。レポートのたびに決める: 設定メニューを開いている間につないだゲームパッドも、閉じたときに見直せるように
    // USB の CYBER STICK (#591) は、pads.txt の割り当てがあっても、軸とボタンをそのまま渡す。
    // USB の DualSense (#737) は Circle が配置を知らないが、軸の並びが分かっているので使える (m_PadSticks)
    k->m_CyberEligible[slot] =
        k->m_Settings.joy[slot] == platform::JOY_CYBER && ((k->m_PadSticks[slot] && map == nullptr) || k->m_PadCyberUsb[slot]);
    // タッチパッドを押し込むと、スロットルを中央に戻す (Circle の GamePadButtonTouchpad)。押し込んだ瞬間だけ
    // 見る: 設定メニューやミキサーを開いている間や、入力を捨てている間に押し込んだまま戻ってきても、中央に戻さない
    {
        const bool click = (platform::standardPadButtons(layout, raw.buttons, hat0) & GamePadButtonTouchpad) != 0;
        if (click && !k->m_CyberClick[slot] && k->m_pEmulator != nullptr && !k->InputToMenu() &&
            !k->m_pEmulator->discardingInput())
            k->m_CyberTouch[slot].center();
        k->m_CyberClick[slot] = click;
    }
    // USB と Bluetooth が入れ替わって割り当てが変わったとき、押し続けているものを取り除く (上の生の値とサイバースティックは別に見る)
    k->m_PadSwap[slot].apply(raw, hat0);
    if (map != nullptr) {
        // pads.txt にあるゲームパッド: ボタン、ハット、軸の生の値から、割り当てたものだけを拾う
        in = platform::applyPadMap(*map, raw, hat0);
    } else if (k->m_PadCyberUsb[slot]) {
        // USB の CYBER STICK (#591): ボタンを Circle が配置を知っているゲームパッドと同じビットに並べ、スティックを方向にする
        in = platform::cyberUsbPadInput(CyberUsbReportOf(raw, hat0));
    } else {
        in.known = k->m_PadKnown[slot] || layout != nullptr;
        in.eastA = k->m_PadNintendo[slot];
        in.sony = k->m_PadSony[slot]; // ○ が決定 (トリガ A)、× が戻る (トリガ B)
        in.buttons = platform::padButtonsByPosition(platform::standardPadButtons(layout, raw.buttons, hat0), k->m_PadNintendo[slot]);
        in.nhats = raw.nhats;
        in.hat = hat0;
        in.naxes = raw.naxes;
        for (int a = 0; a < 2 && a < raw.naxes; a++) {
            in.value[a] = raw.axes[a].value;
            in.minimum[a] = raw.axes[a].minimum;
            in.maximum[a] = raw.axes[a].maximum;
        }
    }
    // Start → Select (X68000 のリセット) と Select → Start (ステートの保存)。順番がはっきりしなければ、何もせず案内を出す。X68000 を動かす前と、設定メニューかミキサーを
    // 開いている間は扱わない。その間も状態は見ておき、押したまま X68000 が動き出したり、メニューを閉じたりしても、両方を
    // 離して押し直すまでは受けない
    const platform::PadResetCombo::Result combo =
        k->m_PadReset[slot].update(in.known, in.buttons, CTimer::GetClockTicks64() / (CLOCKHZ / 1000));
    const bool comboOk = k->m_pEmulator != nullptr && !k->InputToMenu();
    const bool reset = platform::padResetAccepted(combo, k->m_pEmulator != nullptr, k->InputToMenu(), k->m_PadSaveActive);
    if (combo != platform::PadResetCombo::NONE && k->m_pEmulator != nullptr) {
        auto& log = k->m_PadComboLog[slot];
        if (!__atomic_load_n(&log.pending, __ATOMIC_ACQUIRE)) {
            platform::MenuText t(log.text, sizeof log.text);
            k->m_PadReset[slot].describe(combo, t);
            log.refused = !comboOk && !reset;
            __atomic_store_n(&log.pending, true, __ATOMIC_RELEASE);
        }
    }
    if (comboOk && combo == platform::PadResetCombo::UNCLEAR) k->m_PadComboHint = true; // 案内は主ループが出す
    if (reset) __atomic_store_n(&k->m_PadResetRequested, true, __ATOMIC_RELEASE);
    const u8 bits = platform::joystickBits(in);
    k->m_PadDirection[slot] = (bits & (platform::InputSink::JOY_UP | platform::InputSink::JOY_DOWN |
                                      platform::InputSink::JOY_LEFT | platform::InputSink::JOY_RIGHT)) != 0;
    // 設定メニューを開く / 操作する (platform::PadMenuInput)。X68000 を動かす前も、押しているボタンは追っておく
    // (押したまま X68000 が動き出しても、離して押し直すまでは開かない)
    u8 out = 0, events[platform::PadMenuInput::MAX_EVENTS];
    int nEvents = 0;
    // 6 ボタンのコントローラーにしたポートでは、X68000 に送るビットだけを替える (メニューの操作は同じ)
    if (combo != platform::PadResetCombo::NONE) k->m_PadMenu[slot].comboPressed();
    const bool sixPort = platform::joySixButton(k->m_Settings.joy[slot]);
    const uint16_t six = platform::sixButtonBits(in);
    uint16_t sixOut = 0;
    const platform::PadMenuInput::Result r =
        k->m_PadMenu[slot].update(in.known, in.buttons, bits, k->m_pEmulator == nullptr || k->InputToMenu(), out, events,
                                  nEvents, sixPort ? &six : nullptr, &sixOut);
    if (k->m_pEmulator == nullptr) k->m_PadMenu[slot].forgetHeld(); // 設定メニューの繰り返しには使わない
    if (comboOk && combo == platform::PadResetCombo::SAVE) {
        // 主ループ (ServicePadSave()) がコア 1 を止めて保存する。メニューを開くときと同じく、押しているものを離したことにする
        // (押したままのキーや方向をステートに残さない。離したことが届くのは、主ループが待つ)
        k->ReleaseInput();
        __atomic_store_n(&k->m_TsToggleReq, 0u, __ATOMIC_RELAXED);
        k->m_PadSaveActive = true;
        return;
    }
    if (k->m_pEmulator != nullptr) {
        switch (r) {
        case platform::PadMenuInput::OPEN: {
            // 同じレポートでリセットも決まったら、リセットだけにする (ホスト版の platform::PadPairInput と同じ)
            if (reset) return;
            // キーボードのメニューのキーと同じく、押しているキーを離したことにしてから、主ループがコア 1 を止めて開く。
            // ジョイスティックは OpenMenu() が離したことにする
            Emulator* emu = k->m_pEmulator;
            k->m_PadWant[slot] = 0;
            k->m_CyberLive[slot] = false;
            for (int s = 0; s < 2; s++) k->ReleaseAnalogStick(s);
            k->m_Keys.releaseAll([emu](uint8_t u, bool d) { return emu->keyEvent(u, d); });
            __atomic_store_n(&k->m_TsToggleReq, 0u, __ATOMIC_RELAXED); // それまでの Ctrl + メニューのキーは捨てる (#476)
            k->m_MenuGuide = k->m_PadSony[slot] ? platform::MENU_GUIDE_PAD_SONY : platform::MENU_GUIDE_PAD;
            k->m_MenuActive = true;
            return;
        }
        case platform::PadMenuInput::MENU:
            // 設定メニューを開いている間は X68000 に送らない。閉じたときに押していたものは、離すまで送らない
            k->m_PadWant[slot] = 0;
            k->m_CyberLive[slot] = false;
            k->ReleaseAnalogStick(slot);
            if (k->m_PadSetupActive) return; // 生の値を見る画面なので、メニューのキーにはしない
            if (nEvents > 0) k->m_MenuGuide = k->m_PadSony[slot] ? platform::MENU_GUIDE_PAD_SONY : platform::MENU_GUIDE_PAD;
            for (int i = 0; i < nEvents; i++) k->PushMenuKey(events[i]);
            return;
        case platform::PadMenuInput::PASS:
            if (sixPort) {
                uint16_t turbo = 0; // 位置ごとに送るボタンと、そのうちの連射 (joy1_map= / joy2_map=)
                k->m_PadWant[slot] = k->m_SixMap[slot].apply(sixOut, turbo);
                k->m_PadTurbo[slot] = turbo;
            } else {
                k->m_PadWant[slot] = out;
                k->m_PadTurbo[slot] = platform::joystickTurboBits(in);
            }
            k->SendGamePad(slot);
            // サイバースティックにしたポート (joy1= / joy2=): Circle が配置を知っているゲームパッドの軸とボタンをそのまま渡す
            k->m_CyberLive[slot] = k->m_CyberEligible[slot];
            k->UpdateCyberStick(slot, false);
            return;
        }
        return;
    }
    if (k->m_BootMenuActive) { // 起動の組み合わせのメニュー (boot_menu.cpp)
        k->m_BootPadBits[slot] = bits;
        k->m_BootPadReports[slot] = k->m_BootPadReports[slot] + 1;
        return;
    }
    if (k->m_PadLog || state->buttons == k->m_LastPadButtons[slot]) return;
    k->m_LastPadButtons[slot] = state->buttons;
    platform::InputLogEntry e;
    e.kind = platform::InputLogEntry::PAD;
    e.slot = (uint8_t)index;
    e.buttons = state->buttons;
    e.hat = platform::InputLogEntry::NO_HAT;
    k->m_InputLog.push(e);
}

int CKernel::CyberUsbThrottle(int slot) const {
    return platform::cyberUsbAnalog(CyberUsbReportOf(m_PadRaw[slot], 8)).ch[2];
}

// サイバースティックにしたポート: 最後に受け取ったゲームパッドの値 (m_PadRaw) から、X68000 に渡す軸とボタンを作る。
// USB の割り込み (レポートを受け取ったとき) と、主ループ (ServiceCyberStick()。割り込みを止めて) から呼ぶ。
// learn が true (主ループから、5 ミリ秒ごと) なら、スティックが止まっているかを数えて中央を覚える (200 回 = 1 秒)。
// 変わったときしかレポートを送らないゲームパッドでも、止まっている時間で覚えられるよう、レポートの数では数えない。
// 設定メニューやミキサーを閉じたあと、スティックとボタンをすべて離すまでは渡さない (platform::CyberStickHold)。
// 入力を捨てている間 (FUK の読み出しで X68000 を止めている間など) は、何も渡さず、抑えも解かない
void CKernel::UpdateCyberStick(int slot, bool learn) {
    if (!m_CyberLive[slot] || !m_PadRawValid[slot] || m_pEmulator == nullptr || m_pEmulator->discardingInput()) return;
    const platform::PadRaw& raw = m_PadRaw[slot];
    if (m_PadCyberUsb[slot]) {
        // USB の CYBER STICK (#591): 軸とボタンをそのまま渡す。中央の補正、タッチパッド、連射は使わない (本体にある)。
        // メニューを閉じたあとの抑えは、ボタンだけで解く (platform::cyberUsbHold())
        platform::InputSink::AnalogStick st =
            platform::cyberUsbAnalog(CyberUsbReportOf(raw, 8), m_Settings.cyberUsbDeadzone); // ハットは使わない
        st = platform::cyberUsbHold(m_CyberHold[slot], false, st);
        m_pEmulator->setAnalogStick(slot, st, 0);
        return;
    }
    platform::CyberPadAxis axes[6]; // 左 X、左 Y、右 X、右 Y、LT、RT (Circle の TGamePadAxis の順)
    const int n = raw.naxes < 6 ? raw.naxes : 6;
    for (int a = 0; a < n; a++) axes[a] = {raw.axes[a].value, raw.axes[a].minimum, raw.axes[a].maximum};
    // スロットルに使うスティックは、覚えさせない (倒した位置を保つ使い方をする)
    const unsigned flags = __atomic_load_n(&m_CyberFlags, __ATOMIC_RELAXED);
    if (learn) m_CyberCenter[slot].apply(axes, n, platform::cyberAimSticks(flags));
    else m_CyberCenter[slot].assign(axes, n);
    uint16_t turbo = 0;
    bool busy = false;
    const int hat = m_PadLayout[slot] != nullptr && raw.nhats > 0 ? m_PadHat[slot].decode(raw.hats[0]) : 8;
    const unsigned buttons =
        platform::padButtonsByPosition(platform::standardPadButtons(m_PadLayout[slot], raw.buttons, hat), m_PadNintendo[slot]);
    platform::InputSink::AnalogStick st = platform::cyberStickFromPad(buttons, n, axes, m_CyberTouch[slot].value(), flags, &turbo, &busy);
    // 連射のボタンも、押している間は押したものとして抑えの判定に入れる
    const uint16_t plain = st.buttons;
    st.buttons |= turbo;
    st = m_CyberHold[slot].update(false, st, m_CyberTouch[slot].value(), busy);
    if (m_CyberHold[slot].held()) turbo = 0; // 抑えている間
    else st.buttons = plain;
    m_pEmulator->setAnalogStick(slot, st, turbo);
}

// 設定メニューを閉じたあとや、FUK の読み出しのあと (ReleaseAnalogStick() で「離すまで渡さない」にしたあと) に呼ぶ
// (割り込みを止めて呼ぶ)。最後に受け取った値をその場で見直すので、手を離していれば、すぐに「離した」になる。
// 変わったときしかレポートを送らないゲームパッド (Bluetooth の DualShock 4) は、次のレポートが「ボタンを押した」に
// なる。見直しを主ループに任せると、それより先に届いた押下が「まだ離していない」扱いで渡らない
void CKernel::ResumeCyberStick(int slot) {
    m_CyberLive[slot] = m_CyberEligible[slot];
    UpdateCyberStick(slot, false);
}

// 主ループから毎回呼ぶ: 5 ミリ秒ごとに、サイバースティックにしたポートの値を作り直す (スティックの中央を覚えるため)
void CKernel::ServiceCyberStick() {
    // 設定メニューやミキサーに入力を渡している間は、最後のレポートを X68000 に渡し直さない
    if (m_pEmulator == nullptr || (!m_CyberLive[0] && !m_CyberLive[1]) || InputToMenu()) return;
    const u64 now = CTimer::GetClockTicks64();
    if (now - m_CyberServiceTicks < 5000) return;
    m_CyberServiceTicks = now;
    EnterCritical();
    for (int s = 0; s < 2; s++) UpdateCyberStick(s, true);
    LeaveCritical();
}

void CKernel::GamePadRemovedHandler(CDevice* device, void*) {
    CKernel* k = s_pThis;
    k->m_Logger.Write(FromKernel, LogNotice, "gamepad removed");
    for (int s = 0; s < 2; s++) {
        if (k->m_pGamePad[s] != (CUSBGamePadDevice*)device) continue;
        k->m_pGamePad[s] = nullptr;
        // 同じパッドが Bluetooth でもつながっていれば、このスロットを引き継ぐ (#736)。次の Bluetooth のレポートから使う
        const platform::PadPorts::Result port = k->m_PadPorts.detachUsb(s);
        k->ReleasePadSlot(s, port.link >= 0);
        if (port.link >= 0) {
            if (k->m_PadMap[s] != nullptr) k->StartPadSwap(s);
            k->SetupBtSlot(s, port.link);
            k->m_Bt.WaitForReport(port.link); // USB で使う前の状態で、押したままにしない
        }
        k->m_BtResendWanted = true; // スロットを取れずにいた Bluetooth のパッドがあれば、入れる (主ループから)
    }
}

// ゲームパッドが外れたスロットを片付ける。samePad なら、同じパッドの USB と Bluetooth が入れ替わるだけ (押していた記録などを
// 残す。platform::changePad())。次のパッドを入れるときは、ここで片付けたままの状態から始める
void CKernel::ReleasePadSlot(int s, bool samePad) {
    m_UsbSony[s] = platform::BT_PAD_UNKNOWN;
    m_PadCyberUsb[s] = false;
    m_PadRawValid[s] = false;
    m_CyberUsbDropped[s] = 0;
    m_CyberUsbDropLogTicks[s] = 0;
    m_PadSwap[s].reset();
    // タッチパッドを押し込んだまま切れたら、マウスのボタンを離す。同じパッドに入れ替わるなら、押し直すまで押したことにしない
    EnterCritical();
    if (samePad) m_TouchMouse[s].release();
    else m_TouchMouse[s].reset();
    if (m_pEmulator != nullptr) {
        m_TouchPacer.disconnect(s);
        PumpTouchMouse();
    }
    LeaveCritical();
    // X68000 を動かす前 (起動の組み合わせのメニューの間) に外したときも片付ける
    EnterCritical();
    platform::changePad(samePad, m_PadMenu[s], m_PadReset[s], m_CyberHold[s], m_CyberCenter[s], m_CyberTouch[s], m_CyberClick[s]);
    m_CyberLive[s] = false;
    m_CyberEligible[s] = false;
    LeaveCritical();
    m_BootPadBits[s] = 0; // 起動の組み合わせのメニューで、離したことにする
    if (m_pEmulator != nullptr) {
        // ジョイスティックを離したことにする
        EnterCritical();
        m_PadWant[s] = 0;
        SendGamePad(s);
        platform::InputSink::AnalogStick released; // スティックは中央、ボタンは離す
        released.ch[2] = (uint8_t)m_CyberTouch[s].value(); // 残していなければ中央
        m_pEmulator->setAnalogStick(s, released, 0, true);
        LeaveCritical();
    }
}

// 同じパッドの USB と Bluetooth が入れ替わり、ボタンの割り当てが変わる (USB に pads.txt の割り当てがある)。押し続けているものを、
// 離すまで渡さない (platform::PadSwapFilter。サイバースティックは CyberStickHold)
void CKernel::StartPadSwap(int slot) {
    EnterCritical();
    m_PadSwap[slot].start();
    m_CyberHold[slot].hold();
    m_CyberClick[slot] = true; // 押し込んだままなら、スロットルを中央に戻さない
    LeaveCritical();
}

// platform::pad_bit は Circle の TGamePadButton の写し
static_assert(platform::pad_bit::HOME == GamePadButtonPS && platform::pad_bit::LT == GamePadButtonL2 &&
              platform::pad_bit::RT == GamePadButtonR2 && platform::pad_bit::LB == GamePadButtonL1 &&
              platform::pad_bit::RB == GamePadButtonR1 && platform::pad_bit::Y == GamePadButtonTriangle &&
              platform::pad_bit::B == GamePadButtonCircle && platform::pad_bit::A == GamePadButtonCross &&
              platform::pad_bit::X == GamePadButtonSquare && platform::pad_bit::SELECT == GamePadButtonShare &&
              platform::pad_bit::L3 == GamePadButtonL3 && platform::pad_bit::R3 == GamePadButtonR3 &&
              platform::pad_bit::START == GamePadButtonOptions && platform::pad_bit::UP == GamePadButtonUp &&
              platform::pad_bit::RIGHT == GamePadButtonRight && platform::pad_bit::DOWN == GamePadButtonDown &&
              platform::pad_bit::LEFT == GamePadButtonLeft && platform::pad_bit::PLUS == GamePadButtonPlus &&
              platform::pad_bit::MINUS == GamePadButtonMinus && platform::pad_bit::TOUCHPAD == GamePadButtonTouchpad);

// USB と Bluetooth のパッドを 1 台ずつ使い始めたとき、アドレスを比べた結果をログに出す (アドレスは出さない)
void CKernel::LogPadPair() {
    const platform::PadPorts::Pair pair = m_PadPorts.pair();
    if (pair == platform::PadPorts::Pair::NONE) return;
    m_Logger.Write(FromKernel, LogNotice, "the USB gamepad and the Bluetooth gamepad are not the same one%s",
                   pair == platform::PadPorts::Pair::REVERSED ? " (their addresses match in reverse byte order)" : "");
}

// Bluetooth のパッド (リンク link) をスロットに入れる
void CKernel::SetupBtSlot(int slot, int link) {
    m_PadIndex[slot] = 0;
    m_PadKnown[slot] = true;
    m_PadCyberUsb[slot] = false;
    m_PadSony[slot] = true; // DualShock 4 か DualSense
    m_PadNintendo[slot] = false;
    m_PadSticks[slot] = true;
    m_PadMap[slot] = nullptr;
    m_PadLayout[slot] = nullptr;
    m_LastPadButtons[slot] = 0;
    m_LastPadHat[slot] = -2;
    m_PadWant[slot] = 0;
    m_PadSent[slot] = -1;
    m_PadHat[slot].reset(0);
    m_PadAttachTicks[slot] = CTimer::GetClockTicks64();
    m_PadDirection[slot] = false;
    m_PadRawValid[slot] = false;
    m_BootPadBits[slot] = 0;
    m_BootPadReports[slot] = 0;
    m_BtOnUsbLogged[link] = false;
    m_Logger.Write(FromKernel, LogNotice, "Bluetooth gamepad attached (joystick %d)", slot + 1);
}

// Bluetooth のゲームパッド (DualShock 4 と DualSense) の入力 (#525、#548)。主ループの m_Bt.Service() から呼ばれる。state が nullptr なら切れた。
// 有線の DualShock 4 (Circle の CUSBGamePadPS4Device) と同じ並びの TGamePadState に直して、USB のゲームパッドと同じ処理に渡す。
// DualSense も同じ並び (ソニーの配置。CREATE は SHARE と同じ扱い、マイクのミュートは使わない)。
// 同じパッドを USB でも使っている間は、スロットを取らずに待つ (platform::PadPorts。#736)
void CKernel::BtPadHandler(void* context, int link, const platform::Ds4State* state) {
    CKernel* k = static_cast<CKernel*>(context);
    if (link < 0 || link >= platform::PadPorts::LINKS) return;
    if (state == nullptr) {
        k->m_BtOnUsbLogged[link] = false;
        const int slot = k->m_PadPorts.detachBt(link);
        if (slot < 0) return;
        k->ReleasePadSlot(slot);
        // スロットを取れずにいたゲームパッドがあれば入れる (USB は UpdateUsbDevices()、Bluetooth は主ループの ResendPads())
        k->m_UsbDevicesPending = true;
        k->m_BtResendWanted = true;
        k->m_Logger.Write(FromKernel, LogNotice, "Bluetooth gamepad removed (joystick %d)", slot + 1);
        return;
    }
    const platform::BtAddr& addr = k->m_Bt.LinkAddress(link);
    const bool attached = k->m_PadPorts.btPort(link) >= 0;
    const int slot = k->m_PadPorts.attachBt(link, addr);
    if (slot < 0) { // 同じパッドを USB で使っているか、ほかのゲームパッドで埋まっている
        const int usb = k->m_PadPorts.usbPort(addr);
        if (usb >= 0 && !k->m_BtOnUsbLogged[link]) {
            k->m_BtOnUsbLogged[link] = true;
            k->m_Logger.Write(FromKernel, LogNotice, "joystick %d: the same gamepad is on USB and Bluetooth; using USB", usb + 1);
        }
        return;
    }
    if (!attached) {
        k->SetupBtSlot(slot, link);
        k->LogPadPair();
    }
    TGamePadState st;
    memset(&st, 0, sizeof st);
    st.naxes = 6;
    const int axes[6] = {state->lx, state->ly, state->rx, state->ry, state->l2, state->r2};
    for (int i = 0; i < 6; i++) {
        st.axes[i].value = axes[i];
        st.axes[i].minimum = 0;
        st.axes[i].maximum = 255;
    }
    st.nhats = 1;
    st.hats[0] = state->hat;
    st.nbuttons = GAMEPAD_BUTTONS_WITH_TOUCHPAD;
    st.buttons = platform::ds4PadButtons(*state);
    // USB のゲームパッドの知らせは割り込みから来る。同じ処理を主ループから呼ぶので、その間は割り込みを止める
    EnterCritical();
    k->UpdatePadTouch(slot, *state);
    k->HandlePadState(slot, 0, &st);
    LeaveCritical();
}
