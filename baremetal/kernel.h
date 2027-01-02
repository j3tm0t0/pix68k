// ベアメタル版のカーネル。boot パーティションに ROM があれば X68000 をコア 1 で動かし、
// なければ M0 の動作 (画面のテストパターン、USB 入力のログ、CPU コアの速度計測) をする
#pragma once

#include <SDCard/emmc.h>
#include <circle/actled.h>
#include <circle/bcmwatchdog.h>
#include <circle/cputhrottle.h>
#include <circle/devicenameservice.h>
#include <circle/exceptionhandler.h>
#include <circle/interrupt.h>
#include <circle/koptions.h>
#include <circle/logger.h>
#include <circle/memory.h>
#include "single_core.h"
#include <circle/screen.h>
#include <circle/string.h>
#include <circle/serial.h>
#include <circle/timer.h>
#include <circle/types.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbgamepad.h>
#include "bt_pads.h"
#include <circle/usb/usbkeyboard.h>
#include <circle/input/mouse.h>
#include <fatfs/ff.h>

#include "emulator.h"
#include "hdmi_flip.h"
#include "hdmi_mode.h"
#include "host_net.h"
#include "net_bridge.h"
#include "pi5_fan.h"
#include "sound_out.h"
#include "platform/boot_drive.h"
#include "platform/bezel.h"
#include "platform/crt_effect.h"
#include "platform/crt_arcade.h"
#if RASPPI >= 3 && !defined(PIX68K_QEMU)
#include "gpu_crt.h"
#define PIX68K_GPU_CRT 1
#endif
#include "platform/display_select.h"
#include "platform/ts6bga_output.h"
#include "platform/boot_profile.h"
#include "platform/frame_scale.h"
#include "platform/interval_handoff.h"
#include "platform/hdmi_rate.h"
#include "platform/vsync_lock.h"
#include "platform/snapshot_wait.h"
#include "platform/ptp_mouse.h"
#include "platform/sony_pad.h"
#include "platform/cyber_usb.h"
#include "platform/input_map.h"
#include "platform/buffer_spread.h"
#include "platform/pad_map.h"
#include "platform/pad_ports.h"
#include "platform/pad_setup.h"
#include "platform/input_log.h"
#include "platform/key_log.h"
#include "platform/key_merge.h"
#include "platform/key_remap.h"
#include "platform/key_reread.h"
#include "platform/key_tracker.h"
#include "platform/key_type.h"
#include "platform/menu.h"
#include "platform/menu_glyphs.h"
#include "platform/menu_paint.h"
#include "platform/mixer.h"
#include "platform/output_volume.h"
#include "platform/volume_keys.h"
#include "platform/osd.h"
#include "platform/osd_bars.h"
#include "usb_audio.h"
#include "platform/boot_warn.h"
#include "platform/file_replace.h"
#include "platform/osd_message.h"
#include "platform/reboot_keys.h"
#include "platform/settings_file.h"
#include "platform/ufi_gate.h"
#include "platform/ota_apply.h"
#include "platform/ota_release.h"
#include "platform/update_rollback.h"
#include "platform/sample_clock.h"
#include "platform/sound_info.h"
#include "platform/stack_watch.h"
#include "platform/state_files.h"
#include "platform/uart_midi.h"
#include "x68k/sram_file.h"

namespace platform {
class Mt32Synth; // platform/mt32_synth.h (machine_run.cpp が読む)
}
#if RASPPI >= 5
#include <nvme/nvme.h>
#endif

enum TShutdownMode { ShutdownNone, ShutdownHalt, ShutdownReboot };

// ディスクのイメージの書き戻し (machine_run.cpp。platform/disk_sync.h をコア 0 で動かす)
struct CDiskWriter;

// ログを UART と画面の両方に出すための出力先。X68000 の画面を出し始めたら、画面には出さない。
// ネットワークの口の /log のため、リング (ring) にも溜める
class CTeeDevice : public CDevice {
public:
    CTeeDevice(CDevice* a, CDevice* b, CDevice* ring) : m_a(a), m_b(b), m_ring(ring) {}
    int Write(const void* buffer, size_t count) override {
        if (__atomic_load_n(&m_bEnabled, __ATOMIC_RELAXED)) m_b->Write(buffer, count);
        m_ring->Write(buffer, count);
        if (!__atomic_load_n(&m_bFirst, __ATOMIC_ACQUIRE)) return (int)count;
        // UART には少しずつ書く。CSerialDevice::Write() は、渡した分を送り終えるまで割り込みを止める (115200bps の
        // 送信待ち。185 文字で 16ms)。1 行をまとめて渡すと、その間に HDMI の音の DMA の割り込み (16ms ごと) を
        // 取りこぼし、音が飛んだ (#296)。SERIAL_PIECE バイトずつなら、1 回に止めるのは 1.4ms ほどで、その間に
        // 割り込みが入る。呼んだ側がもともと割り込みを止めているとき (割り込みの処理の中からのログなど) は、分けても
        // 止まったままになる。分けた間に、ほかのコアや割り込みの処理が書いたログが、UART では行の途中に入ることがある
        // (色を付けるエスケープシーケンスの途中に入れば、端末の表示が乱れる)。画面と /log のリングは 1 行ずつのまま
        const char* p = static_cast<const char*>(buffer);
        for (size_t done = 0; done < count;) {
            const size_t n = count - done < SERIAL_PIECE ? count - done : SERIAL_PIECE;
            // Pi 3 までの USB (#830) と CM5 の USB 2.0 の口 (#797) は、割り込みが 0.1ms 遅れても困る (装置のレポートが抜ける。
            // tools/circle_dwhci_patch.sh)。前の分を送り終えるのを、割り込みを止めずに待ってから渡せば、ふつうは FIFO (16 バイト
            // 以上) に入りきり、Write() は待たない。待つ (割り込みが止まる) のは、上に書いた割り込みの処理の中からのログのほか、
            // 空いたと見たあとに、ほかのコアか割り込みの処理が先に書いたとき (長くて 1.4ms) と、\n に \r が足されて 16 バイトを
            // 超えたとき (1 バイトに約 87us)
            if (m_pSerial != nullptr)
                while (m_pSerial->IsTransmitting()) {}
            if (m_a->Write(p + done, n) < 0) return -1;
            done += n;
        }
        return (int)count;
    }
    static constexpr size_t SERIAL_PIECE = 16;
    void EnableSecond(bool on) { __atomic_store_n(&m_bEnabled, on, __ATOMIC_RELAXED); }
    // UART を待つ間、ふつうは割り込みを止めない (Pi 3 までと CM5。例外は Write() に書いた)
    void WaitWithInterrupts(const CSerialDevice* serial) { m_pSerial = serial; }
    // 1 番目 (UART) に出すのをやめる (UART を MIDI の出力に使うとき)
    void DisableFirst() { __atomic_store_n(&m_bFirst, false, __ATOMIC_RELEASE); }

private:
    CDevice* m_a;
    CDevice* m_b;
    CDevice* m_ring;
    const CSerialDevice* m_pSerial = nullptr;
    bool m_bEnabled = true;
    bool m_bFirst = true;
};

// MIDI ボードが送ったバイトを UART から 31.25kbps で出す (pix68k.cfg の midi_out=uart。使う UART は midi_uart=)。
// 溜め方と送る速さの配分は platform/uart_midi.h。ここは UART に 1 バイト書くことと時刻だけ。
// 送るのは、音をコア 3 で作るときはコア 3 (記録を処理するたびと、空いたとき。送るものが残っている間は眠らない。SELF)、
// そうでなければコア 0 の主ループ
// (OTHER。CKernel::ServiceMidiUart())。どちらも FIFO に空きがあるときだけ書くので、Write() は待たない
class CUartMidiOut : public platform::UartMidi {
public:
    CUartMidiOut(CSerialDevice* serial, Family family) : UartMidi(family), m_pSerial(serial) {}

protected:
    void put(u8 b) override { m_pSerial->Write(&b, 1); }
    uint64_t nowUs() override { return CTimer::GetClockTicks64(); } // CLOCKHZ は 1MHz

private:
    CSerialDevice* m_pSerial;
};

// 2 番目以降のコアの処理。コア 1 は X68000 を動かす (ROM がなければ CPU コアの速度計測を走らせる)。
// コア 2 は画面を合成し (render_core=off なら何もしない)、コア 3 は音を合成する (sound_core=off なら何もしない)
class CFukUsb;
class CUsbMidiOut;
namespace x68k {
class Fuk;
class FukReader;
}

class CCoreRunner : public CMultiCoreSupport {
public:
    CCoreRunner() : CMultiCoreSupport(CMemorySystem::Get()) {}
    void Run(unsigned core) override;
    // コア間の割り込み。FUK の送信 (fuk_usb.h) をコア 1 が、USB MIDI の送信 (usb_midi_out.h) をコア 3 が、コア 0 に頼むのに使う
    void IPIHandler(unsigned core, unsigned ipi) override;

    // コア間で受け渡すデータ。読み書きはすべて __atomic_* で行う
    unsigned startedMask = 0; // 起動したコアのビット
    bool benchDone = false;   // 計測結果 (下の 2 つ) を書き終えたら true にする
    unsigned benchCycles = 0;
    unsigned benchMicros = 0;
    Emulator* emulator = nullptr; // コア 1 を起動する前に設定する。nullptr なら速度計測
    // 試験用 (カーネルの pix68k_fail_core=N): N 番以降のコアは起動しなかったものとして扱う。
    // Pi 3 の Circle の Initialize() は起動に失敗したコアで止まり、それより後のコアを起動しないので、それに合わせる
    // (Pi 5 では先にすべてのコアを起動するので、後のコアが動いていることもある。コアごとの受け渡しはどちらでも働く)
    unsigned failFrom = 0;
    platform::StackWatch stackWatch; // コア 1 のスタックの使用量。コア 1 が埋めて、コア 0 の WatchStack() が見る
};

#if RASPPI >= 5
void SetFrameBufferAttr(); // hdmi_mode.cpp
extern u32 g_Pix68kFrameBuffer[3]; // Circle の lib/bcmframebuffer.cpp に足したもの。hdmi_mode= でなければ 0 のまま
#endif
class CKernel;

// 設定メニューの Wi-Fi のページ (#449。platform/menu_wifi.h) の環境の側 (wifi_menu.cpp)。Wi-Fi を入れたカーネルだけが使う
// 設定メニューの Bluetooth のページ (#525。platform/menu_bt.h) の環境の側 (bt_menu.cpp)
class CBtMenu : public platform::BtMenuHost {
public:
    explicit CBtMenu(CKernel& kernel) : m_Kernel(kernel) {}
    void btMenuState(platform::BtMenuState& s) override;
    int btMenuPads(platform::BtMenuPad* out, int max) override;
    bool btMenuSearch(bool start) override;
    bool btMenuForget(const char* address) override;

private:
    CKernel& m_Kernel;
};

class CWifiMenu : public platform::WifiHost {
public:
    explicit CWifiMenu(CKernel& kernel) : m_Kernel(kernel) {}
    void wifiState(platform::WifiState& s) override;
    int wifiScanResults(platform::WifiScanEntry* out, int max) override;
    bool wifiScan() override;
    bool wifiReconnect() override;
    bool wifiReadConfig(char* buf, size_t size, size_t& len) override;
    bool wifiWriteConfig(const char* text, size_t len, platform::MenuText& msg) override;
    bool wifiJisKeyboard() const override;
    void wifiPageOpen(bool open) override;

private:
    CKernel& m_Kernel;
};

// 設定メニュー (platform/menu.h) とネットワークの口 (host_net.h) から頼まれたことも、このクラスが行う
// (machine_menu.cpp、machine_run.cpp)
extern platform::StackWatch g_MainStackWatch; // コア 0 (main()) のスタックの使用量。main() が、CKernel を作る前に埋める

class CKernel : public platform::MenuHost, public platform::MixerControl, public CHostNetEnv {
    friend class CWifiMenu;
    friend class CBtMenu;
public:
    CKernel();
    ~CKernel();

    boolean Initialize();
    TShutdownMode Run();
    // path に size バイトの新しいファイルを書いてよいか (boot ドライブが USB メモリのときの制限。kernel.cpp)
    static bool CanWriteNewFile(const char* path, unsigned size);
    static bool CanRenameFile(const char* path);
    static bool RoomWithoutFile(const char* path, unsigned size);

private:
    void ReportBenchmark();
    void KeepAlive();
    bool ArmTryboot(); // 次の再起動を tryboot にする (update_menu.cpp)
    void SetPixelOrderBgr();
    void MountBootDrive();
    void ProbeBootDrive(int drive);
    void SelectBootDrive();
    void FinishBootDrive();
    bool MountUsbDrive(int k, unsigned ms);
    void MakeBootDir();
#if RASPPI == 5
    void RereadKeyboards(); // レポートが抜けた USB キーボードの状態を読み直す (#797)
    void SaveDwc2Report(); // CM5 の USB 2.0 の口の様子を /pix68k/dwc2.txt に書く (#797、試験用)
#endif
    bool UsbFreeBytes(unsigned long long& freeBytes);
    bool UsbPathWritable(const char* path);
    platform::UsbWriteCheck CheckUsbWrite(const char* pathInDrive, platform::UsbWriteKind kind, unsigned long long bytes);
    unsigned ReadDeployId(const char* drive);
    void ListBootDrive();
    void FinishDeploy(bool timeUp = true);
    void DrawTestPattern();
    TShutdownMode RunM0();
    bool StartMachine();
    TShutdownMode RunMachine();
    void ReadConfig();
    void ApplySettings();
    bool SaveConfig(const platform::Settings& s, bool volumesOnly = false);
    bool m_SaveUnknown = false; // SaveConfig() と WriteProfileChoice() の失敗が、書けたかを確かめられないもの (platform::FsResult::UNKNOWN)
    bool WriteConfigText(const char* name, const char* tmpName, const platform::ConfigText& text);
    // 起動の組み合わせ (platform/boot_profile.h。machine_run.cpp)
    void LoadPadMaps();
    FRESULT LoadConfigText(const char* name, const char* tmpName, platform::ConfigText& text, CString& path);
    bool LoadSavedConfigText(const char* name, const char* tmpName, platform::ConfigText& text);
    void ChooseProfile();
    bool ListProfiles(platform::ProfileList& list);
    bool AnyProfile();
    platform::ProfileRequest RequestBootProfile(const char* name, const char* who);
    platform::ProfileFound FindProfileFile(const char* name);
    bool ProfileFileExists(const char* name);
    int RunBootMenu(const platform::ProfileList& list, int initial);
    void DrawBootMenu(const platform::BootMenu& menu);
    void BootMenuKeys(u8 mods, const u8 down[32]);
    bool WriteProfileChoice(const char* name, bool once);
    bool RequestProfileChoice(const char* name);
    bool CancelProfileChoice();
    bool CancelProfileChoiceForRestart(const char* who);
    void ReapplyInputSettings(int keyboard, int hat);
    void StartAutoType();
    void ServiceAutoType();
    bool EjectDisk(int drive, bool discard = false);
    // ディスクの書き戻し (machine_run.cpp)
    int OpenHardDiskImage(int disk, const char* name, bool cdrom, x68k::HardDiskImage*& image, u32 cdBlockSize = 2048);
    bool ResolveCdImage(const char* name, CString& data, x68k::CdToc*& toc, const char*& why);
    bool DiskReadOnly(int disk, const char* path, const char*& why);
    bool FlushDisks(int only = -1); // X68000 を止めている間に呼ぶ
    bool PauseAndFlushDisks();      // 動いている X68000 を止めてから書き戻す (再起動の前)
    void CloseDiskFiles();
    void SetupFastSeek(FIL* f, const char* label);
    void ReportDisks();
    void ReportSoundLevels(); // 音の大きさと、MT-32 の音源が捨てたメッセージの数 (machine_run.cpp)
    void TakeSoundLevels();   // 音の大きさを取り、m_SoundWindow と m_SoundLog に足す (machine_run.cpp)
    // 起動の時間 (LogBootTime())。段階の番号は時刻を入れる m_BootTicks の添字
    enum BootStage {
        BootKernel,     // カーネルに入った (CKernel のコンストラクタ)
        BootDevices,    // 画面、UART、割り込み、タイマを用意した
        BootMounted,    // SD カード (Pi 5 は NVMe も) をマウントした
        BootConfig,     // pix68k.cfg を読み始める
        BootProfile,    // 起動の組み合わせのメニューを出した
        BootRoms,       // ROM を読み終えた
        BootSetUp,      // X68000 を用意した
        BootDisks,      // ディスクのイメージを読み終えた (大きなイメージは開いただけ)
        BootCore1,      // コア 1 を起動した (X68000 が IPL ROM を動かし始める)
        BootFrame,      // 最初の画面を出した
        BootUsb,        // USB の装置を探し終えた
        BootKeyboard,   // キーボードが見つかった
        BootStages
    };
    void LogBootTime(BootStage stage, const char* what);
    void ScanUsb(bool serviceMachine);
    static void UsbScanDelay(unsigned ms);
    void ServiceDuringUsbScan(bool insideUsbTransfer = false);
    void ShowNextFrame();
    void ShowTakenFrame(const Emulator::Frame* frame);
    void WaitSnapshotFrames();
    static bool WaitSnapshotFrame(void* ctx);
    static void ShowSnapshotFrame(void* ctx, const Emulator::Frame* frame);
    void LogShownScreen();
    void LogOverscan();
    void MeasureVsync(unsigned frames, bool verbose);
    void MeasureVsync(); // hdmi_mode= のとき: hdmi_signal から受け取る (hdmi_mode.cpp)
    // Pi 5: pix68k.cfg の hdmi_mode= か cmdline.txt の pix68k_hdmi_mode= (試験用) のモードで HDMI を出し直す (hdmi_mode.cpp)
    void ReadHdmiTestTotals();
    void SetupHdmiTest(bool driveReady);
    void SetupHdmiMode(const char* text, bool fromConfig);
    void ConfirmHdmiMode();
    platform::HdmiRecord ReadHdmiRecord(char (&text)[64]);
    bool WriteHdmiRecord(const char* line);
    struct HdmiGuardEnv;
    struct HdmiTestEnv;
    void ClearHdmiTestMark();
    void EndHdmiGuard(); // 起動の途中で頼まれた再起動か停止の前
    void PollHdmiGuard(u64 now);
    void HangForHdmiTest(unsigned at);
    void PauseHdmiGuard();
    void ResumeHdmiGuard();
    bool WriteHdmiTrial(const char* word); // 「word m_HdmiKey」と書く
    bool RemoveHdmiTrial();
    struct HdmiRecordEnv;
    void RestartFromHdmiMode(const char* why, bool marked) __attribute__((noreturn));
    bool m_HdmiStarted = false;         // hdmi_signal::Start() を呼んだ
    char m_HdmiKey[platform::kHdmiKeySize] = {}; // hdmi_mode.txt の「名前 モニター」 (platform::hdmiRecordKey())
    const char* m_HdmiName = nullptr;   // pix68k.cfg か組み合わせのファイルの hdmi_mode= で出している名前
    platform::HdmiNote m_HdmiNote;      // 起動したら画面に出す知らせ (PollHdmiMode())
    platform::HdmiBootGuard m_HdmiGuard; // 起動が終わるまで、ウォッチドッグで守る
    platform::HdmiTestMark m_HdmiTestMark; // cmdline.txt の pix68k_hdmi_mode= のとき
public:
    void RestoreHdmiMode(); // 再起動の直前に呼ぶ: ファームウェアの画面がまた映るようにする (hdmi_mode= でなければ何もしない)
private:
    void PollHdmiMode(u64 now);
    void StartHdmiRevert();
    platform::HdmiRevert m_HdmiRevert; // 確かめ (ConfirmHdmiMode()) がないまま時間が過ぎたら再起動する
    unsigned m_HdmiRevertSec = 0;
    bool m_HdmiUnconfirmed = false; // 新しいモードにして、まだ確かめていない
    unsigned m_HdmiOutW = 0, m_HdmiOutH = 0; // 出し直した大きさ (0 ならファームウェアのまま)
    unsigned m_HdmiTestLines = 0, m_HdmiTestPixels = 0; // 試験用の pix68k_hdmi_vtotal= と pix68k_hdmi_htotal= (0 はなし)
    bool m_HdmiTestWaits = false;            // pix68k_hdmi_mode= が USB メモリを待っている
    unsigned m_HdmiLines = 0;                // そのモードの 1 フレームの行の数 (帰線を含む)
    // hdmi_mode= のときは、フレームバッファを 2 枚持つ。裏に書き終えてから、次に見せるほうを替える (hdmi_signal::Show()) ので、書くのが
    // 遅れても、書いている途中の絵は出ない。使えなければ m_Flip.on が false で、前と同じく 1 枚に直接書く
    platform::HdmiFlip m_Flip;
    // 1 枚のとき: 走査の途中に書き始め、途中で追い越した数 (絵がずれて見える)。ログ用
    // 2 枚のとき: 書き始めか書き終わりに、書いているほうが画面に出ていた数 (0 のはず)。m_FlipMidScan は、書き始めが走査の途中
    // だった数 (1 枚なら裂けていた)、m_FlipLines は最後に書き始めたときと書き終えたときの走査の行 (上と下の 16 ビット)
    u32 m_FlipTorn = 0, m_FlipWrites = 0, m_FlipMidScan = 0, m_FlipLines = 0;
    void SetupHdmiFlip();
    u8* BeginFlip();
    void EndFlip(bool stopped);
    bool WritingShown() const; // 2 枚のとき、書いているほうが画面に出ているか
    // 2 枚をやめたあとも、描くのは m_Flip.front のほう (見せているのがそちらなので)
    u8* FrontBuffer() { return (u8*)(uintptr)(m_Flip.buffer[0] != 0 ? m_Flip.buffer[m_Flip.front] : m_Screen.GetFrameBuffer()->GetBuffer()); }
    // 画面を出す口 (#329、platform/display_select.h)。ChooseDisplay() は m_Screen を作る前に呼ぶので static
    struct DisplayChoice {
        const char* optText = nullptr;                              // cmdline.txt の pix68k_display
        platform::DisplayOption opt = platform::DisplayOption::AUTO;
        unsigned n = 0;                                             // ファームウェアが数えた画面の数
        platform::DisplayInfo info[platform::MAX_DISPLAYS];
        unsigned index = 0;                                         // Circle の画面の番号
        platform::DisplayPick why = platform::DisplayPick::SINGLE;
    };
    static DisplayChoice s_Display;
    static unsigned ChooseDisplay(CKernelOptions& options);
    void LogDisplay();
    boolean InitScreen();
    void LogGpuScale();
    static void PresentFromComposer(void* ctx, const Emulator::Frame& frame);
    static void WaitFlipFromComposer(void* ctx); // hdmi_mode.cpp
    static void WaitComposerPresent(void* ctx);
    // f() (USB の転送) を呼ぶ間、画面を写す役を合成するコアに任せる。コア 0 は、その前に取れるフレームを写してから
    // 任せ、f() から戻ったら役を戻す (platform/frame_handoff.h を参照)。f() の中の CTimer::MsDelay() の待ちでは、
    // ハードディスクのイメージのチャンクを読み、書き戻す (UsbScanDelay())。m_pEmulator が動いているときだけ使う
    template <class F> void WithComposerPresenting(F f) {
        ShowNextFrame();
        m_pEmulator->beginComposerPresent();
        m_ComposerPresenting = true;
        void (*const prevHook)(unsigned) = pix68k_msdelay_hook;
        pix68k_msdelay_hook = UsbScanDelay;
        f();
        pix68k_msdelay_hook = prevHook;
        m_ComposerPresenting = false;
        m_pEmulator->endComposerPresent(WaitComposerPresent, this);
        m_LastPollTicks = CTimer::GetClockTicks64(); // 任せていた間は、takeFrame() を見に行く間隔に数えない
        LogShownScreen();
    }
    // 主ループで、長くかかりうる処理 f() (UART にログを書く、SD カードを読み書きする) を呼ぶ間、画面を写す役を
    // 合成するコアに任せる。UART は 115200bps で、割り込みを使わずに書き終わるまで待つので、10 秒ごとのログ
    // (約 1KB) でコア 0 が 70〜90ms 止まり、その間に合成したフレームが置き換わっていた (Pi 3B+ の実機)。
    // メニューを開いている間 (開くところを含む) は、コア 0 がメニューの下に最後のフレームを描くので任せずに呼ぶ。
    // 任せている間 (入れ子) もそのまま呼ぶ。f() の中で画面を写さないこと
    template <class F> void WhileComposerPresents(F f) {
        if (m_pEmulator == nullptr || m_MenuActive || m_ComposerPresenting) {
            f();
            return;
        }
        ShowNextFrame();
        m_pEmulator->beginComposerPresent();
        m_ComposerPresenting = true;
        f();
        m_ComposerPresenting = false;
        m_pEmulator->endComposerPresent(WaitComposerPresent, this);
        m_LastPollTicks = CTimer::GetClockTicks64();
        LogShownScreen();
    }
    unsigned ServiceDisks(u64 now, bool io = true);
    u8* ReadWholeFile(const char* path, unsigned& size);
    void FindRollback();
    bool RollBack(platform::MenuText& msg, bool cancelChoice = false); // cancelChoice: 断った POST /reboot?profile= を先に取り消す
    bool m_UpdateCheckShown = false;    // 「Check for update」を出す (メニューを開いたときにネットワークが使えた)
    char m_UpdateInfo[40] = {};         // 「Check for update」の項目の横に出す、最後に調べた結果 (update_menu.cpp)
    char m_UpdateVersion[40] = {};      // 調べて見つかった、動いている版より新しい版 (「Update」の項目を出す)
    // 版の確認と更新は、別のタスクで動かす (ネットワークの待ちで設定メニューを止めないため)。どれもコア 0 で、タスクは
    // 譲ったときにしか切り替わらないので、ロックは要らない
    enum class OtaJob { NONE, CHECK, UPDATE };
    struct OtaJobState {
        OtaJob job = OtaJob::NONE;
        bool running = false, done = false; // 動いている / 終わって、結果を主ループが受け取っていない
        bool ok = false;
        bool written = false;               // SD カードに書き終えた
        platform::OtaOrder order = platform::OtaOrder::Unknown;
        char latest[40] = {}, error[200] = {};
        char stage[12] = {};                // 進み具合 (ota_net.h の OtaEnv::progress)
        unsigned long long doneBytes = 0, total = 0;
        bool changed = false;               // 進み具合が変わった (描き直す)
        u64 drawnAt = 0;
        unsigned stackUsed = 0;             // タスクのスタックを使った量 (ログ用)
    } m_Ota;
    u8* m_pOtaBuf = nullptr;            // OTA_UPDATE_BUF (初めて使うときに確保する)
    bool StartOtaJob(OtaJob job);       // タスクを作って始める。始められなければ false
    bool ServiceOtaJob();               // ServiceMenu() から。動いている間は true (キーを受け付けない)
    void OtaProgressText(CString& text) const;
    bool UpdateUsesTryboot() const;     // この機種では、試してから切り替える (tryboot)
    const char* UpdateRefused() const;  // 更新できない理由 (できるなら nullptr)
    bool m_TrybootWanted = false;       // 次の再起動を tryboot にする (書き終えた更新を試す)
    void ArmTrybootIfWanted();          // 再起動の直前に呼ぶ
    void PrepareRestart();              // 利用者が頼んだ再起動の直前に呼ぶ (試している更新の本採用と、tryboot を頼むこと)
    void FinishTrialBeforeRestart();
#ifdef PIX68K_OTA
    bool RestartMustWait() const;       // 利用者が頼んだ再起動を待つ (試している途中で、ほかの更新のタスクが動いている)
#else
    bool RestartMustWait() const { return false; }
#endif
    void FinishTrialNow();
    void DropTrybootWanted(const char* why); // 再起動を断ったときに呼ぶ
    // tryboot で試している新しい版のときだけ、ウォッチドッグを動かす (Initialize() で SD カードをマウントした直後に見る。
    // 本採用にするか試しをやめたら止める)。固まると約 15 秒で再起動し、config.txt の前の版で起動する
    bool m_TrialWatchdog = false;
    void StartTrialWatchdog();
    void StopTrialWatchdog();
    bool WatchdogOn() const { return m_DeploySeconds != 0 || m_TrialWatchdog || m_HdmiWatchdog; }
    bool m_HdmiWatchdog = false; // hdmi_mode= を試しているか、確かめてあるモードで起動している途中 (m_HdmiGuard)
    bool MessageShown() const;   // 画面の左上に、いまメッセージを出している
    // 起動したあと、試している途中の記録 (/pix68k/update-pending.txt) があれば片付ける (machine_run.cpp の主ループから)
    void ServiceUpdateTrial();
    int m_TrialStep = 0;                // 0: まだ見ていない、1: 仕上げを待っている、2: 済んだ
    u64 m_TrialAt = 0;
    u64 m_TrialHangAt = 0;              // 試験用 (pix68k_update_trial_hang=)。0 なら固まらない
    platform::OtaPending m_TrialPending;
    platform::OtaTrial m_TrialState = platform::OtaTrial::NONE;
public:
    void OtaJobRun();                   // タスクの中身 (update_menu.cpp の COtaTask が呼ぶ)
    void OtaJobProgress(const char* stage, unsigned long long done, unsigned long long total);
    bool FillOtaWriteEnv(struct OtaWriteEnv& env); // 書くのに要るもの (ドライブ、機種、動いている版) を入れる。SD カードでなければ false
private:
    bool m_HasRollback = false;         // 更新で残した前の版に戻せる (update_menu.cpp)
    platform::RollbackPlan m_Rollback;
    u8* m_pRollbackBuf = nullptr;
    void EnableUsbFloppyWrite(bool readOk, const char* path, const platform::ConfigText& base);
    void LoadOpnRhythm();
    static FRESULT ReadFileChecked(const char* path, u8*& data, unsigned& size);
    static FRESULT WriteFileReplacing(const char* path, const char* tmp, const void* data, unsigned size, bool* unknown = nullptr);
    static platform::ReadFrom<FRESULT> ReadWithFallback(const char* path, const char* tmp, u8*& data, unsigned& size);
    u8* ReadRom(const char* name, unsigned size);
    // user: 設定メニューで入れ替えた (実機のように FDD の割り込みを立て、少しあとに入れる。x68k::Machine::insertDisk())
    bool LoadDisk(int drive, const char* name, bool user = false);
    void StartFuk(Emulator* emu); // fuk=on: FUK を探し、見つかれば内蔵の FDC の代わりに使う (#295)
    void ServiceFuk();            // 主ループから: 抜き差しを見て、ログに出す
    void ServiceFukRead();        // 主ループから: FUK のディスクの読み出し (#381)。読む間は X68000 を止める
    bool PauseForFukRead();
    void FinishFukRead();
    void ReportFuk();             // FUK とのやり取りの数をログに出す
#if RASPPI >= 4
    // XDF を実物のディスクに書き戻す (ufd_restore.inc。#386)
    struct TUfdWrite;
    TUfdWrite* m_pUfdWrite = nullptr;
    u8* m_pUfdBuf = nullptr;
    bool WarnUfdWrite();
public:
    bool ufdProgress(int phase, unsigned done, unsigned total);
private:
#endif
    bool LoadRealFloppy(int drive, int unit, bool user = false); // fd<N>=usb-fdd:<unit> (unit は 0 から。USB-FDD の実物のディスクを読む。#286)
    bool m_RealFloppy[2] = {false, false};    // m_pDisks[drive] は USB-FDD から読んだディスク (書き出せる。#287)
    u8* m_pRealFloppyBuf[2] = {nullptr, nullptr}; // USB-FDD から読んだイメージの置き場 (ドライブごと。一度確保したら使い回す)
    static void RealFloppyWaitHook();             // USB-FDD への転送を待つ間に呼ばれる (ウォッチドッグを延ばす。ScanUsb() が登録)
    u64 m_RealFloppyWaitFrom = 0;             // USB-FDD が出てくるのを待ち始めた時刻 (0 = まだ待っていない)
    bool LoadHardDisk(const char* name);
    void LoadScsi();
    void LoadSram();
    bool SaveSram(const u8* data);
    bool m_SramBootWarn = false; // 読んだ SRAM の起動装置が SRAM だった (WarnSramBoot())
    int m_ScsiBootWarnId = -1;   // SCSI の起動の設定の警告 (platform/boot_warn.h の 3 と 4。scsiBootWarn()。WarnSramBoot())
    platform::BootWarnSeen m_BootWarnSeen;
    // dest を渡すと、フレームバッファの代わりにそこへ描く (1 行の大きさはフレームバッファと同じ。メニューの下書き)。
    // そのあとの m_RowCache、右上の数字などの状態、m_ShownScale、m_BezelShown は dest の中身を表すので、呼ぶ側は
    // dest をフレームバッファにすべて写し、m_RowCache.valid を false にする (DrawMenu())
    void ShowFrame(const Emulator::Frame& frame, bool stopped = false, u8* dest = nullptr);
    // ShowFrame() の中身。base に描く。途中で GPU が失敗したら false で、呼んだ側がもう一度呼ぶ (GPU を使わずに描き直す)
    bool PaintFrame(const Emulator::Frame& frame, bool stopped, u8* dest, u8* base, bool flip);
    void DumpText();
    void ReportSpeed();
    void ReportMaxSpeed(); // 最高速モードの CPU の速さをログに出す (2 秒ごと)
    // ARM のクロック、ファームウェアがクロックを下げているか、温度 (Pi 5 はファンも) をログに出す (kernel.cpp)。
    // ReportSpeed() が 10 秒ごとに呼ぶ。from はログの行の先頭に付く名前
    void ReportCpu(const char* from);
    // Pi 5: 2 秒ごとに温度を読んで、ファンの速さを決める。主ループから毎回呼ぶ。ほかの機種では何もしない
    void ControlFan();
    void WatchStack(); // コア 0 と 1 のスタックの使用量 (#723)
    static unsigned ReadMilliC(); // SoC の温度 (1/1000 度)。メールボックスを 1 回読む。読めなければ (QEMU など) 0
    // メモリとヒープの大きさ (kernel.cpp。ReadHeap() を参照)
    struct HeapStatus {
        size_t memBytes = 0;   // メモリ全体 (CMemorySystem::GetMemSize()。1GB より上を含む)
        size_t lowBytes = 0;   // 1GB より下のヒープ (HEAP_LOW。new と malloc が使う) の大きさ。0 なら分からない
        size_t lowUnused = 0;  // その中で一度も使っていない部分 (GetHeapFreeSpace(HEAP_LOW))
        size_t highBytes = 0;  // 1GB より上のヒープ (HEAP_HIGH。Pi 4 / Pi 5 でメモリが 1GB より多いときだけ)
        size_t highUnused = 0; // その中で一度も使っていない部分 (GetHeapFreeSpace(HEAP_HIGH))
    };
    HeapStatus ReadHeap() const;
    static void FormatHeap(CString& out, const HeapStatus& h); // 「mem 8192 MB, heap low 150/958 MB used, ...」を out に足す
    void ReportHeap(const char* from, const char* when); // 起動のときに 1 回、ヒープの使った量をログに出す
    void StartSound();
    void ServiceUsbAudio(); // 主ループから: USB DAC をつないだとき、外したときに、音の出力先を切り替える (usb_audio=on)
    platform::AudioSource* SoundSource(); // HDMI などの音のデバイスが、音を取り出すところ
    CSoundBaseDevice* NewI2sSound(); // pix68k_sound=i2s の音のデバイス (StartSound() から。作れなければ nullptr)
    void StartMidi(); // MIDI ボードをつなぎ、音源 (SoundFont、MT-32、SC-55 か UART) を用意する (midi=on のとき)
    void StartMidiMt32(); // midi_out=mt32: ROM の場所と大きさを確かめる
    void StartMidiUart();   // midi_out=uart: UART を 31.25kbps にして音源にする
    void StartMidiUsb();    // midi_out=usb: USB MIDI の機器を音源にする (機器はあとからつないでもよい)
    void ServiceMidiUsb();  // 主ループから: midi_out=usb の機器の抜き差しを見る
    void UpdateMidiClock(); // midi_out=uart か usb: 音の出力の遅れを見て、MIDI を送る時刻を音に合わせる
    void ServiceMidiUart(); // 主ループから: midi_out=uart か usb のバイトを送るコアを決め、コア 0 が送るなら送る
    void SilenceMidiUart(unsigned waitMs); // midi_out=uart か usb: 鳴っている音を止め、送り終えるまで waitMs まで待つ
    void LoadMidiSoundFont(); // StartMidi() が決めた SoundFont を、X68000 を動かし始めてから読む
    void LoadMidiMt32();      // StartMidiMt32() が決めた ROM を、X68000 を動かし始めてから読む
    void StartMidiSc55();     // midi_out=sc55: ROM の場所と大きさを確かめる
    void LoadMidiSc55();      // StartMidiSc55() が決めた ROM を、X68000 を動かし始めてから読み、SC-55mkII を起動する
    friend class CMidiFileSource; // SoundFont や ROM を読む合間に ServiceDuringUsbScan() と IdleUntil() を呼ぶ
    void DrainNullAudio();
    void KeyReport(int slot, unsigned char modifiers, const unsigned char rawKeys[6]);
    void DispatchKeys();
    void SendKeyReport(u8 mods, const u8 down[32]);
    bool RebootFromKeyboard() { return RebootWritingBack("Ctrl+Alt+Delete", &m_RebootRequest); }
    bool RebootWritingBack(const char* who, platform::RebootRequest* request);
    void ResendKeys();
    void ResendInput();
    bool InputPending() const;
    // 設定メニュー (machine_menu.cpp)
    void ServiceMenu();
    void ServiceMixer();     // 音を鳴らしたまま変えるミキサー (#364。machine_menu.cpp)
    bool PublishPanel(const platform::MixerView& v);
    void PublishMixer();
    void ClosedMixer();
    void ServicePadSetup();  // ゲームパッドのボタンの並びを決める画面 (#379。machine_menu.cpp)
    void ClosedPadSetup();
    void ShowVolume(int v);   // 画面の左下に音量を出す (machine_run.cpp)
    bool LoadOutputVolume();    // /pix68k/volume.txt (machine_menu.cpp)
    void SelectOutputVolume();
    void SaveOutputVolume();    // 変えた分があれば書く
    void ServiceOutputVolume(); // 出力先の音量を音に反映し、変えてから 3 秒たったら保存する
    void ServiceVolumeKeys(); // キーボードの音量のホットキー (machine_menu.cpp。#805)
    void ServicePadOffer(); // 並びの分からないゲームパッドの長押しだけで設定を始める
    void CollectPads(platform::PadSetup::Pad pads[platform::PadSetup::PADS]);
    void ReleaseInput();
    const char* SavePadMap(const platform::PadMap& map, int slot);
    void OpenMenu();
    bool PauseWithoutInput(const char* what);
    void CloseMenu();
    void DrawMenu();
    bool DrawMenuMoved(); // 選んでいる行だけが変わったとき。描けなければ false
    void PaintMenu(u8* base, unsigned pitch, int sw, int sh, const platform::MenuPainter::Rect* clip);
    bool PushMenuKey(u8 usage, u8 mods = 0);
    int PopMenuKey(); // usage。Shift を押していたら | MENU_KEY_SHIFT
    static constexpr int MENU_KEY_SHIFT = 0x100;
    bool listFiles(platform::MenuFileKind kind, const char* dir, platform::MenuFileList& list) override;
    const char* imageHomeDir() override { return platform::MenuDriveRoot::HOME; }
    bool toListPath(const char* value, char* out, size_t size) override { return platform::MenuDriveRoot::toList(value, out, size); }
    void fromListPath(const char* path, char* out, size_t size) override { platform::MenuDriveRoot::fromList(path, out, size); }
    bool insertDisk(int drive, const char* name, platform::MenuText& msg) override;
    const char* diskName(int drive) override { return m_Settings.fd[drive]; }
    bool diskEjected(int drive) override;
    int changeCd(const char* name, platform::MenuText& msg) override;
    void resetMachine() override;
    bool hasRealFloppy(int drive) const override { return m_RealFloppy[drive]; }
    bool saveFloppyImage(int drive, platform::MenuText& msg) override;
#if RASPPI >= 4
    int floppyWriteUnit() const override { return platform::UfiGate::enabledUnit(); }
    bool prepareFloppyWrite(const char* name, FloppyWriteInfo& info, platform::MenuText& msg) override;
    bool runFloppyWrite(bool acceptPartial, platform::MenuText& msg) override;
    void cancelFloppyWrite() override;
#endif
    const char* rollbackVersion() const override { return m_HasRollback ? m_Rollback.version : nullptr; }
    bool rollBack(platform::MenuText& msg) override;
#ifdef PIX68K_OTA
    // 設定メニューの「Check for update」と「Update」(#438。update_menu.cpp)。ネットワークが使えるときだけ項目を出す。
    // 出すかどうかは、メニューを開くときに決める (OpenMenu()。開いている間に DHCP が終わったりリンクが切れたりして項目が
    // 増減すると、描き直す前のカーソルが別の項目を指す)
    bool hasUpdateCheck() const override { return m_UpdateCheckShown; }
    const char* updateInfo() const override { return m_UpdateInfo[0] ? m_UpdateInfo : nullptr; }
    const char* updateVersion() const override { return m_UpdateVersion[0] ? m_UpdateVersion : nullptr; }
    const char* updateNote() const override;
    bool startUpdate(platform::MenuText& msg) override;
#endif
    bool saveState(int slot, platform::MenuText& msg) override;
    bool loadState(int slot, platform::MenuText& msg) override;
    unsigned stateFiles(int slot) override;
    bool stateTime(int slot, platform::MenuTime& t) override;
    bool hasLoadUndo() override { return m_StateUndo.size != 0; }
    bool undoLoad(platform::MenuText& msg) override;
    uint64_t clockMs() override { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000) + 1; }
    bool swapState(int slot, platform::MenuText& msg) override;
    platform::StateSave SaveStateSlot(int slot);
    // ステートの置き場 (machine_menu.cpp。使い回す)
    struct StateBuffer {
        u8* data = nullptr;
        unsigned cap = 0, size = 0; // 確保した大きさと、入っているステートの大きさ (0 なら、ない)
    };
    StateBuffer m_StateWork, m_StateUndo; // 保存と読み込みに使うものと、最後に読み込む前の X68000 (Undo last load)
    bool ReserveState(StateBuffer& b, unsigned size, unsigned keep);
    bool MakeState(StateBuffer& b, unsigned keep);
    FRESULT ReadStateFile(const char* path);
    bool ApplyState(const StateBuffer& b, const char* path, platform::MenuText& msg);
    void WriteStateFile(int slot, const void* data, unsigned size, platform::StateSave& out);
    void ServicePadSave();
    void ServicePadHint();
    void HoldPadSave();
    bool saveSettings(const platform::Settings& s, platform::MenuText& msg) override;
    bool restart(const platform::Settings& s, platform::MenuText& msg) override;
    bool FlushForRestart(int action, const char* again, platform::MenuText& msg);
    // 起動の組み合わせ (設定メニューの「Boot profile」)。1 つでもあるかは、メニューを開くときに見る
    bool wouldSave(const platform::Settings& s) const override { return m_FileUncertain.any() || platform::anySettingDiffers(s, m_FileSettings); }
    bool saveUncertain() const override { return m_FileUncertain.any(); }
    const char* bootProfile() const override { return m_HasProfiles ? m_Profile : nullptr; }
    bool listProfiles(platform::ProfileList& list) override;
    bool restartWithProfile(const platform::Settings& s, const char* name, bool save, platform::MenuText& msg) override;
    // 「Save settings」の「新しく保存」。組み合わせがまだ 1 つもなくても、起動ドライブがあれば作れる
    bool canSaveProfile() const override { return m_BootDrive != nullptr; }
    platform::ProfileFound findProfile(const char* name) override { return FindProfileFile(name); }
    bool saveSettingsAs(const platform::Settings& s, const char* name, const char* title, bool replace, platform::MenuText& msg) override;
    bool PrepareProfileFile(const platform::ConfigText& text);
    platform::CommitResult CommitProfileFile(const char* name, bool replace);
    void DiscardProfileFile();
    void beginAction(int action) override {
        m_Discard.begin(action);
    }
    // ネットワークの口 (machine_run.cpp)
    void StartHostNet();
    void ServiceHostNet(unsigned waitUs);
    bool NetRebootDue();
    const char* netDrive() override { return m_BootDrive; }
    platform::ImageCheck netSecretFile(const char* path) override;
    platform::ImageCheck netImageInUse(const char* const* paths, int count) override;
    bool netBusy() override { return m_MenuActive || m_PadSaveActive; }
    bool netCanWrite(const char* path, long long bytes, const char*& why) override;
    void netWriteDone(unsigned long long bytes) override;
    unsigned long long netClusterBytes() override;
    void netBeginHeavy() override;
    void netEndHeavy() override;
    void netIdleUntil(u64 deadline) override { IdleUntil(deadline); }
    void netSpinUs(unsigned us) override {
        if (!HelpArcadeCrt()) SpinUs(us);
    }
    unsigned netMenuScreenBytes() override {
        const unsigned n = m_HdmiOutW * m_HdmiOutH * 3; // hdmi_mode= でなければ 0
        return n > 2048u * 1024u * 3u ? n : 2048u * 1024u * 3u;
    }
    bool netSnapshotScreen(u8* rgb, unsigned capacity, int& width, int& height, bool withMenu = false) override;
    bool netSnapshotTs6bga(u8* rgb, unsigned capacity, int& width, int& height, bool output) override;
    unsigned netFloppyImage(int drive, u8* buf, unsigned capacity) override;
    bool netCanAllocate(unsigned bytes) override;
    FukReadReply netFukRead(int drive, unsigned& id) override;
    unsigned netFukId() override { return m_FukReadId; }
    void netFukCancel() override;
    void netFukStatus(CString& out) override;
    const u8* netFukImage(unsigned& bytes) override;
    void ShowTsFrame();
    void ShowTsShared(bool fromLoop);
    uint32_t MainFramesShown() const;
    uint32_t MainFramesPainted() const;
    void RestoreMainScreen();
    const Emulator::Frame* PausedMainFrame() const;
    void ShowLastMainFrame();
    void netRequestReboot() override;
    const char* netUpdateEnv(struct OtaWriteEnv& env) override;
    void netUpdateWritten(bool tryboot) override { m_TrybootWanted = tryboot; }
    platform::ProfileRequest netBootProfile(const char* name) override;
    bool netKeyReport(u8 modifiers, const u8 keys[6]) override;
    bool netVncKeys(u8 modifiers, const u8 keys[6]) override;
    bool netVncMouse(int dx, int dy, u8 buttons) override;
    bool netMouseFeedback(u16& queued, u16& dispatched, bool& sent, bool& pending, s16& iocsX, s16& iocsY) override;
    bool netScreenSize(int& width, int& height) override;
    bool netVncMouseAccepts() override;
    bool netCaptureRequest(uint32_t* dst, unsigned capacity) override;
    bool netCaptureTake(int& width, int& height) override;
    unsigned netLog(char* out) override { return m_LogRing.Snapshot(out); }
    void netThermal(CString& out) override;
    void netVersion(CString& out) override;
    const char* const* netConfigSections() override;
    unsigned netLogRead(u64& pos, char* out, unsigned max, u64& lost) override {
        return m_LogRing.ReadFrom(pos, out, max, lost);
    }
    NetSerialLink* netSerialLink() override { return m_pSerialLink; }
    bool netMessage(const char* text, unsigned n, unsigned sec) override;
    // Pi 3 では SC-55 の音源 (StartMidiSc55()) と USB MIDI (StartMidiUsb()) を使わない。host (ホスト OS の MIDI デバイス) はホスト版だけ
    bool hasMidiOut(int out) const override {
        if (out == 5) return false;
#if RASPPI <= 3
        return out != 4 && out != 6;
#else
        return true;
#endif
    }
    bool usbMidiDevice(int i, UsbMidiId& id) const override; // machine_menu.cpp
    // メニューを開いている間は合成するコアに写す役を任せないので、コア 0 が書き換えてよい。次に写すときから反映する
    // 画面の出し方 (video_scale=、video_filter=)。変わったら ShowFrame() がすべての行を写し直す。
    // この機種で選べない組み合わせは使わない (メニューは選ばないが、念のため)
    bool hasVideo() const override { return true; }
    bool hasBezel() const override { return true; }
    bool hasArcadeCrt() const override { return __atomic_load_n(&m_ArcadeCrtReady, __ATOMIC_ACQUIRE); }
    // CRT_ARCADE を選べない機種では、設定に残っていても写すときに外すので、ないものとして答える
    bool videoAllowed(int scale, int filter) const override {
        return VideoAllowed(scale, platform::videoFilterDrawn(filter, hasArcadeCrt()));
    }
    // 枠 (video_filter= の cz-600de / cz-600db) は、絵を読めたときだけ選べる (初めて聞かれたときに起動したドライブから読む。
    // LoadBezel())。メニューが聞くのは、Bezel で枠を替えるときだけ (platform::MenuHost::bezelAvailable())
    bool bezelAvailable(int filter) const override { return const_cast<CKernel*>(this)->LoadBezel(filter) != nullptr; }
    void videoChanged(int scale, int filter) override {
        const int drawn = platform::videoFilterDrawn(filter, hasArcadeCrt());
        if (!VideoAllowed(scale, drawn)) return;
        m_Settings.videoScale = scale;
        m_Settings.videoFilter = filter;
        __atomic_store_n(&m_Video, scale << 16 | drawn, __ATOMIC_RELAXED);
        UpdateStereoDisplay(scale);
    }
    void arcadeGlowChanged(int glow) override {
        m_Settings.arcadeGlow = glow;
        __atomic_store_n(&m_ArcadeGlow, glow, __ATOMIC_RELAXED);
    }
    // 画面の隅の数字も同じ。数字は数え直す (前に出していた数字は出さない)
    void osdChanged(int osd) override {
        m_Settings.osd = osd;
        PublishOsd(platform::OsdValue());
        m_OsdTicks = 0;
    }
    // 画面の右下の使用率のバー (osd_bars=)。ShowFrame() が次のフレームから読む
    // 音のミキサー (#300)。音量は、音を作っている Sound にすぐ渡す (メニューを閉じたら、その音量で鳴る)
    bool hasMixer() const override { return true; }
    void volumeChanged(int group, int dB) override {
        m_Settings.volume[group] = dB;
        if (m_pEmulator != nullptr) m_pEmulator->setVolume((x68k::Sound::Volume)group, dB);
    }
    bool soundInfo(SoundInfo& info) override; // machine_run.cpp
    // MixerControl (platform/mixer.h)。コア 0 の主ループから呼ぶ
    int mixerVolume(int group) const override { return m_Settings.volume[group]; }
    void setMixerVolume(int group, int dB) override { volumeChanged(group, dB); }
    x68k::Sound::Levels takeMixerLevels() override; // machine_run.cpp
    platform::SoundSources mixerSources() const override { return platform::soundSources(m_Settings, m_MidiFault); }
    bool saveMixerVolumes() override;
    const char* mixerOutputNote(int& dB) const override;
    bool netMixerJson(char* out, unsigned size) override; // machine_menu.cpp
    bool netMixerSet(int group, int dB) override;
    const char* netOutputSet(const platform::MixerWebRequest& r) override;
    platform::WebSave* netMixerSave() override { return m_pEmulator != nullptr ? &m_WebSave : nullptr; }
    void ServiceWebMixer();
    bool hasOsdBars() const override { return true; }
    bool hasHdmiMode() const override { return RASPPI >= 5; }
    bool hasPadSetup() const override { return true; }
    platform::MenuLayout menuLayout() const override { return platform::MENU_LAYOUT_PAGES; }
    platform::MenuGuide menuGuide() const override { return (platform::MenuGuide)m_MenuGuide; }
#ifdef PIX68K_WIFI
    platform::WifiHost* wifiHost() override { return &m_WifiMenu; }
#endif
    void startPadSetup() override { m_PadSetupWanted = true; }
    void osdBarsChanged(int on) override { __atomic_store_n(&m_Settings.osdBars, on, __ATOMIC_RELAXED); }
    bool hasUsbAudio() const override { return RASPPI >= 4; }
    void usbAudioChanged(int on) override; // machine_run.cpp
    void cursorNumpadChanged(int on) override { __atomic_store_n(&m_Settings.cursorNumpad, on, __ATOMIC_RELAXED); } // USB の割り込みが読む
    void cyberOptionsChanged(int swap, int invertY) override { // USB の割り込みが読む
        m_Settings.cyberSwap = swap;
        m_Settings.cyberInvertY = invertY;
        __atomic_store_n(&m_CyberFlags, CyberFlagsOf(m_Settings), __ATOMIC_RELAXED);
    }
    static unsigned CyberFlagsOf(const platform::Settings& s) {
        return (s.cyberSwap ? platform::CYBER_SWAP : 0u) | (s.cyberInvertY ? platform::CYBER_INVERT_Y : 0u);
    }
    unsigned m_CyberFlags = 0; // platform::CyberFlag (cyber_swap= / cyber_invert_y=。設定を読んだときとメニューで変えたときに書く)
    void UpdateOsd();
    static int OsdPiModel();
    void ExpireOsd();
    void ServiceMessage();
    void WarnSramBoot(bool shown); // 起動装置が SRAM か、SCSI の起動の設定がおかしければ知らせる (boot_warn=。platform/boot_warn.h)
    void WarnBootSector(int drive); // FD のブートセクタが書き換えられていれば知らせる
    void SendGamePad(int slot);
    int PadWanted(int slot) const;
    void ResumeCyberStick(int slot); // メニューや FUK の読み出しのあと、最後に受け取った値から見直す (割り込みを止めて呼ぶ)
    void ReleaseAnalogStick(int slot);
    void UpdateCyberStick(int slot, bool learn);
    int CyberUsbThrottle(int slot) const; // USB の CYBER STICK の、最後に読んだスロットル
    void ServiceCyberStick();
    void ResetFromGamePad();
    void ClosedPadMenu();
    void UpdateKeyboardLeds();
    void ReportMouse();
    void UpdateUsbDevices();
    void SetupKeyLayout(int slot, const char* name);
    uint32_t RpiCountryCode(); // device tree の /chosen/rpi-country-code (なければ 0。#359)
    int HatBase(CUSBGamePadDevice* pad, bool known);
    void ReportFrameTiming();
    void ReportCoreWork();
    static void KeyStatusHandlerRaw(unsigned char modifiers, const unsigned char rawKeys[6], void* arg);
    static void KeyboardRemovedHandler(CDevice* device, void* context);
    static void MouseStatusHandler(unsigned buttons, int dx, int dy, int wheel, void* arg);
#if RASPPI == 5
    static void PtpReportHandler(CMouseDevice* device, const platform::PtpLayout& layout, const u8* report, unsigned size);
#endif
    static void MouseRemovedHandler(CDevice* device, void* context);
    static void GamePadStatusHandler(unsigned index, const TGamePadState* state);
    static void GamePadRemovedHandler(CDevice* device, void* context);

    // 初期化の順番どおりに並べる (Circle の決まり)
    CLogRing m_LogRing; // m_Tee より前 (ログを溜める先)
    CActLED m_ActLED;
    CKernelOptions m_Options;
    CDeviceNameService m_DeviceNameService;
    CScreenDevice m_Screen;
    CBcmFrameBuffer* m_TsDisplay = nullptr;
    bool m_TsShared = false; // 画面が 1 つで、X68000 の画面と同じフレームバッファに出す (#476)
    platform::TsShareSwitch m_TsSwitch; // 画面を共有するとき、いまどちらを出しているか (コア 0)
    // TS-6BGA を出している間は true。コア 0 が書き、合成するコアも読む (PresentFromComposer())
    bool m_TsOwnsScreen = false;
    bool MainOwnsScreen() const { return !__atomic_load_n(&m_TsOwnsScreen, __ATOMIC_ACQUIRE); }
    // ログ用 (コア 0)
    uint32_t m_TsRenders = 0, m_TsSwitchCount = 0, m_TsLogged[2] = {};
    platform::TsMainWait m_TsMainWait; // X68000 の画面に戻したあと、次のフレームを待つ
    uint32_t m_TsToggleReq = 0; // Ctrl + メニューのキーを押した回数 (USB の割り込みが足し、主ループが 0 にする)
    uint32_t m_MainPainted = 0; // ShowFrame() がフレームバッファに描いた数 (MainFramesPainted())
    uint32_t m_TsSkipped = 0; // TS-6BGA を出していて写さなかった X68000 のフレーム (コア 0 と合成するコアが足す)
    bool m_TsOsdNoRoom = false;      // 数字の絵のメモリを確保できなかった
    u64 m_TsRenderTicks = 0, m_TsRenderTicksLogged = 0, m_TsRenderMax = 0;
    const x68k::Ts6bga* m_TsFrame = nullptr; // 次に takeTs6bga() するまで読み手が所有
    uint32_t m_TsMainShown = ~0u;
    bool m_TsChanged = false;
    CSerialDevice m_Serial;
    CTeeDevice m_Tee;
    CExceptionHandler m_ExceptionHandler;
    CInterruptSystem m_Interrupt;
    CTimer m_Timer;
    CLogger m_Logger;
    CUSBHCIDevice m_USBHCI;
    CEMMCDevice m_EMMC;
#if RASPPI >= 5
    CNVMeDevice m_NVMe;
#endif
    CBcmWatchdog m_Watchdog;
    FATFS m_SdFs;
#if RASPPI >= 5
    FATFS m_NvmeFs;
#endif
    FATFS m_UsbFs[platform::BOOT_USB_DRIVES]; // umsd1〜umsd3 ("USB:"、"USB2:"、"USB3:")
    // 読み書きするドライブ ("NVME:"、"SD:"、"USB:"、"USB2:"、"USB3:" のどれか。platform/boot_drive.h)。なければ nullptr
    const char* m_BootDrive = nullptr;
    bool m_BootOnUsb = false;         // m_BootDrive が USB メモリ
    FATFS* m_BootUsbFs = nullptr;     // m_BootDrive が USB メモリのとき、その FATFS (m_UsbFs のどれか)
    platform::UsbWriteBudget m_UsbBudget; // ネットワークの口から受け取っている途中のファイルの残り (USB メモリのとき)
    platform::BootDriveState m_Drives[platform::BOOT_DRIVES];
    platform::UsbSlotWatch m_UsbWatch[platform::BOOT_USB_DRIVES]; // FinishBootDrive() の umsdN の見張り (削除の通知が書く)
    platform::BootDriveOption m_DriveOption = platform::BootDriveOption::AUTO; // cmdline.txt の pix68k_drive
    unsigned m_WantId = 0;             // cmdline.txt の pix68k_id (deploy のとき。なければ 0)
    bool m_UsbDevicesPending = false;  // FinishBootDrive() が処理した USB の装置を、UpdateUsbDevices() がまだ登録していない
    // HDMI の vsync (MeasureVsync() が測る。reg が 0 なら使えない)
    // hdmi_mode= で出しているとき (m_HdmiOutW != 0) は、引数のない MeasureVsync() が on、periodNs、maxLine (絵の高さ)、lineNs だけを
    // 決める。行の番号は VsyncLine() で読み、reg、channel、idleNs、window は使わない
    struct VsyncInfo {
        bool on = false;     // hdmi_mode= のとき: 使える
        uintptr reg = 0;     // 画面の今の行の番号を読むもの (readScanLine() に渡す)
        unsigned channel = 0; // 画面のチャンネル (Pi 5 は 0 が HDMI0、1 が HDMI1)
        u32 periodNs = 0;    // HDMI の周期
        u32 maxLine = 0;     // 行の番号の最大
        u32 idleNs = 0;      // 1 フレームのうち、行の番号が最大のまま止まっている時間
        u32 lineNs = 0;      // 1 行の時間 (おおよそ。遅れを見積もるのに使う)
        platform::VsyncWindow window;
    } m_Vsync;
    // 写すコアが窓を待った統計 (ログ用。書くのは写すコア (コア 0 か合成するコア。同時には写さない)、読むのはコア 0)。
    // 10 秒ごとの区間は、写すコアが待ち時間を足したところで区切る (platform::IntervalHandoff)
    struct VsyncWaitStats {
        u32 n = 0;      // 待ち時間を返したフレームの数
        s64 total = 0;  // 待ち時間の合計 (ns)
        s32 mn = 0, mx = 0;
        u64 serial = 0; // 区間の番号 (VsyncEpoch())。変わったら取り直す
    };
    platform::IntervalHandoff<VsyncWaitStats> m_VsyncWaitStats;
    bool m_VsyncLogPending = false; // ReportVsync() が区切りを頼んで待っている (コア 0 だけが使う)
    bool m_VsyncRequested = false;  // 区切りを頼んで、まだ受け取っていない (コア 0 だけが使う)
    bool m_VsyncDropNext = false;   // 次に受け取る区間を捨てる (CancelVsyncLog()。コア 0 だけが使う)
    u64 m_VsyncDropTicks = 0;       // 最後に区間を捨てた時刻 (TakeVsyncStats()。コア 0 だけが使う)
    u32 m_VsyncScreenEpoch = 0;     // TS-6BGA から X68000 の画面に戻るたびに増やす (コア 0 が書く)
    // 待ち時間の統計の区間の番号: 合わせ直すか、TS-6BGA から X68000 の画面に戻ると変わる
    u64 VsyncEpoch() const {
        return (u64)m_pEmulator->vsyncLockSerial() << 32 | __atomic_load_n(&m_VsyncScreenEpoch, __ATOMIC_RELAXED);
    }
    VsyncWaitStats m_VsyncTaken;    // TakeVsyncStats() が受け取った区間 (コア 0 だけが使う)
    u32 m_VsyncLate = 0, m_VsyncTimeouts = 0; // 起動してからの数
    // HDMI の周期の切り替え (hdmi_rate=auto。hdmi_rate.cpp、platform/hdmi_rate.h)。コア 0 だけが使う
    struct HdmiRate {
        bool setup = false;             // SetupHdmiRate() を済ませた
        platform::HdmiRateState state;  // 切り替えるか、見張るか
        bool relock = false;            // コア 1 が頼みを受け取ったら、vsync_lock を合わせ直させる
        bool wasPaused = false;         // 前に PollHdmiRate() を呼んだとき、X68000 を止めていた
        u64 lastPoll = 0;               // 前に PollHdmiRate() を呼んだ時刻
        unsigned width = 0, height = 0; // HDMI に出している大きさ
        u8 display = 2;                 // 口の ID (HDMI0 は 2、HDMI1 は 7)
        u32 totalPixels = 0;            // Pi 5: 1 フレームの画素の数 (帰線を含む。0 なら分からない)
        unsigned switches = 0, failures = 0;
        platform::HdmiRateDecider decider;
    } m_HdmiRate;
    bool m_SoundIsHdmi = false; // 音を HDMI に出している (StartSound())
    // HDMI の周期を切り替える間、写すコアにフレームバッファを書かせず、m_Vsync も読ませない (ShowFrame())。
    // m_ScreenHold はコア 0、m_ScreenBusy は写すコア (コア 0 か合成するコア。同時には写さないので 1 つで足りる) が書く。
    // フレームバッファを戻せなかったら、m_ScreenHold は立てたままにする (前の番地に書かせない)
    bool m_ScreenHold = false;
    bool m_ScreenBusy = false;
    // フレームバッファを戻せず、画面に書くのをやめている (コア 0 がフレームバッファに直接書く前に見る: 設定メニュー、
    // 画面を共有する TS-6BGA。切り替えの間はコア 0 自身が切り替えているので、コア 0 から見て立っているのはこのときだけ)
    bool ScreenLost() const { return __atomic_load_n(&m_ScreenHold, __ATOMIC_SEQ_CST); }
    void HoldScreen();
    void ReleaseScreen();
    void SetupHdmiRate();
    void PollHdmiRate(u64 now, bool paused);
    enum class HdmiSwitch { OK, FAILED, RETRY }; // RETRY: 切り替えずにやめた (あとでもう 1 度試す)
    HdmiSwitch SwitchHdmiRate(const platform::HdmiTimings& t, u32 frameNs);
    bool ApplyHdmiTimings(const platform::HdmiTimings& t, bool& screenOk); // Pi 2〜4 だけ
    void MeasureAfterSwitch(u32 wantNs);
    void RelockVsync();
#if RASPPI >= 5
    // 役目は hdmi_rate.cpp
    bool OpenHdmiPi5();
    void SyncHdmiAudioPi5();
    void SyncHdmiAudioPi5(u32 totalPixels, u32 periodNs);
    void StopHdmiRatePi5();
#endif
    u32 ReadPixelClockHz(); // Pi 2 / Pi 3 だけ
    u32 SyncHdmiAudio(const platform::HdmiTimings& t, bool rateOk); // Pi 2 / Pi 3 だけ
    void SetupVsyncLock();
    void WaitVsyncWindow(bool early = false); // early: 窓の少し前から書いてよい (kVsyncEarly)
    void AddVsyncWait(s32 waitNs, u64 serial);
    u32 VsyncLine() const; // hdmi_mode= のとき: 画面のいまの行 (hdmi_signal::ScanLine())
    bool TakeVsyncStats();
    void CancelVsyncLog();
    void LogVsync();
    void ReportVsync();
    int m_PixelOrderResult = -1;       // 画素の並びの設定の結果 (0 BGR、1 RGB、-1 失敗)
    // pix68k_gpu_scale (InitScreen())。GPU がフレームバッファを表示に拡大する横と縦の倍率 (使わなければ 1)
    int m_GpuScaleX = 1, m_GpuScaleY = 1;
    unsigned m_GpuDisplayW = 0, m_GpuDisplayH = 0; // 表示の大きさ
    enum GpuScaleNote { GpuScaleOff, GpuScaleOn, GpuScaleBadOption, GpuScaleNoDisplay, GpuScaleDoesNotFit, GpuScaleFailed };
    GpuScaleNote m_GpuScaleNote = GpuScaleOff;
    bool m_GpuScaleByDefault = false; // オプションがなく、機種の既定で使った (Raspberry Pi 2。InitScreen())
    unsigned m_DeploySeconds = 0;      // tools/deploy_pi.sh から起動されたときの動作秒数 (0 なら普通の起動)
    CCoreRunner m_Cores;

    // キーボードは 4 台まで (ukbd1 から ukbd8 のうち、つないだ順に空いている枠に入れる)。すべての入力を合わせて X68000 に送る
    static constexpr int MaxKeyboards = 4;
    CUSBKeyboardDevice* volatile m_pKeyboard[MaxKeyboards] = {};
    static constexpr int MaxMice = 4;
    CMouseDevice* volatile m_pMouse[MaxMice] = {};
    u8 m_MouseHeld[MaxMice] = {}; // それぞれのマウスで押しているボタン
    // ゲームパッドは 2 台まで (つないだ順にジョイスティック 1、2)
    CUSBGamePadDevice* volatile m_pGamePad[2] = {nullptr, nullptr};
    CBtPads m_Bt{&m_Interrupt, &m_Logger}; // 内蔵の Bluetooth のゲームパッド (#525。bluetooth=on のとき)
    void StartBluetooth();
    CBtMenu m_BtMenu{*this};
    const char* m_BtOffWhy = "Bluetooth is off (bluetooth=off)"; // Bluetooth を始めなかった理由 (設定メニューに出す)
    platform::BtMenuHost* btMenuHost() override { return CBtPads::HwAvailable() ? &m_BtMenu : nullptr; }
    bool restartSaves() const override { return true; } // restart() は pix68k.cfg に書いてから再起動する
    // USB と Bluetooth のゲームパッドを、ジョイスティックのスロットに割り当てる。同じパッドが両方でつながったら、USB だけを使う
    platform::PadPorts m_PadPorts;
    volatile bool m_BtResendWanted = false; // USB のゲームパッドが外れてスロットが空いた: Bluetooth のパッドを入れ直す
    bool m_BtOnUsbLogged[platform::PadPorts::LINKS] = {}; // USB でも使っているので待たせていると、ログに出した
    void SetupBtSlot(int slot, int link);
    void LogPadPair();
    bool ReadPadAddress(CUSBGamePadDevice* pad, unsigned n, platform::BtAddr& addr);
    static void PadAddressRemovedHandler(CDevice* device, void* context);
    platform::PadAddressCache m_PadAddresses; // ReadPadAddress() で読んだ結果
    static void BtPadHandler(void* context, int link, const platform::Ds4State* state);
    void HandlePadState(int slot, unsigned index, const TGamePadState* state);
    void ReleasePadSlot(int slot, bool samePad = false);
    void StartPadSwap(int slot);
    platform::PadSwapFilter m_PadSwap[2]; // USB と Bluetooth が入れ替わり、割り当ても変わったとき、離すまで渡さないもの
    void UpdatePadTouch(int slot, const platform::Ds4State& state);
    unsigned m_PadIndex[2] = {0, 0};     // 状態の通知の nDeviceIndex (upadN の N - 1)
    bool m_PadKnown[2] = {false, false}; // Circle が配置を知っているゲームパッドか
    bool m_PadSticks[2] = {false, false}; // 軸の並びが分かっていて、サイバースティックに使える (platform::padTraits())
    bool m_PadNintendo[2] = {false, false}; // 任天堂の並び (上が X、左が Y)。platform::padButtonsByPosition()
    bool m_PadCyberUsb[2] = {false, false}; // USB の CYBER STICK (XE1AJ-USB。platform::isCyberUsb())
    unsigned m_CyberUsbDropped[2] = {0, 0};  // USB の CYBER STICK の、捨てたレポートの数
    u64 m_CyberUsbDropLogTicks[2] = {0, 0};  // 捨てたことを最後にログに出した時刻
    bool m_PadSony[2] = {false, false};  // ソニーのゲームパッド (platform::padTraits() か、Bluetooth の DualShock 4 / DualSense)。○ が決定、× が戻る
    const platform::PadLayout* m_PadLayout[2] = {nullptr, nullptr}; // VID:PID で並びの分かるゲームパッド (platform::findPadLayout())
    platform::PadMapTable m_PadMaps;     // pads.txt (LoadPadMaps()。USB のゲームパッドを探す前に読む。そのあと変えるのは SavePadMap() だけ)
    const platform::PadMap* m_PadMap[2] = {nullptr, nullptr}; // pads.txt にあるゲームパッド (ほかの並びより優先する)
    int m_LastPadHat[2] = {-2, -2};      // pad_log=on: 前にログに出したハットの生の値
    bool m_PadLog = false;               // pix68k.cfg の pad_log=
    unsigned m_LastPadButtons[2] = {0, 0};
    // サイバースティックにしたポート。m_CyberLive は、最後のレポートを X68000 に渡してよかった (メニューに渡していない)
    bool m_CyberLive[2] = {false, false};
    bool m_CyberClick[2] = {false, false}; // タッチパッドを押し込んでいる (最後のレポート)
    bool m_CyberEligible[2] = {false, false}; // このスロットのゲームパッドは、サイバースティックに使える (最後に X68000 に渡したレポートで決めた)
    u64 m_CyberServiceTicks = 0;
    // スティックの中央の補正 (主ループが 5 ミリ秒ごとに見て、200 回続けて動かなければ覚える)
    platform::CyberCenter m_CyberCenter[2] = {platform::CyberCenter(200), platform::CyberCenter(200)};
    platform::CyberStickHold m_CyberHold[2]; // サイバースティックにしたポート: メニューを閉じたあと、離すまで渡さない
    platform::CyberTouchThrottle m_CyberTouch[2]; // タッチパッドのスロットル (DualShock 4 と DualSense)
    platform::BtPadKind m_UsbSony[2] = {platform::BT_PAD_UNKNOWN, platform::BT_PAD_UNKNOWN}; // USB のパッドの種類 (platform::sonyUsbKind())
    platform::Ds4State m_UsbSonyState[2]; // USB のソニーのパッドの、最後のレポート (タッチパッドの前の位置を残すため)
    u16 m_PadTurbo[2] = {0, 0};          // そのうち連射にするもの (platform::joystickTurboBits()、SixMap)
    platform::SixMap m_SixMap[2];        // 6 ボタンのポートで、位置ごとに送るボタン (joy1_map= / joy2_map=)
    u16 m_PadWant[2] = {0, 0};           // ゲームパッドのジョイスティックのビット
    int m_PadSent[2] = {0, 0};           // コア 1 に送ったビット (-1 はまだ送っていない)
    platform::HatDecoder m_PadHat[2];    // ハットの値の直し方 (論理範囲が 0-7 か 1-8 か)
    platform::PadResetCombo m_PadReset[2]; // Start と Select (リセットか、ステートの保存) を見つける
    // そのログの行。割り込みの中で作り、主ループ (WriteInputLog()) が書く。書く前に次が来たら、次の分は出さない
    struct { char text[96]; bool refused, pending; } m_PadComboLog[2] = {};
    platform::PadMenuInput m_PadMenu[2]; // Home か Select + 上で設定メニューを開き、メニューのキーに置き換える
    bool m_PadResetRequested = false;    // Start → Select を押した (USB の割り込みが立て、コア 0 の主ループが受け取る)
    // Select → Start を押した (#788)。USB の割り込みが立て、主ループ (ServicePadSave()) が保存し終えてから下ろす。
    // 立っている間は、メニューを開いているときと同じく、入力を X68000 に送らない
    volatile bool m_PadSaveActive = false;
    uint64_t m_PadSaveBase = 0;          // リセットかステートの読み込みをしたときの Emulator::stats() のサイクル数 (platform::padSaveReady())
    volatile bool m_PadComboHint = false; // Start と Select の順番がはっきりしなかった (USB の割り込みが立て、主ループが案内を出す)
    bool m_PadSaveMsg = false;           // 左上に出ている (最後に出した) 文は、ゲームパッドでの保存の結果か、押し方の案内
    bool m_PausedInLoop = false;         // 主ループのこの回の中で X68000 を止めて動かした (止めていた時間を数えないため)
    bool m_FrameTimingPending = false;   // フレームの時間の区間を頼んで、まだ受け取っていない
    int m_HatBase = -1;                  // pix68k.cfg の hat=: 0 (0-7)、1 (1-8)、-1 (auto)

    // X68000 (ROM がなければ nullptr)
    Emulator* m_pEmulator = nullptr;
    CNetBridge* m_pNetBridge = nullptr;  // Neptune-X のフレームの送受信 (neptune=on のときだけ)
    NetSerialLink* m_pSerialLink = nullptr; // RS-232C の相手 (rs232c=tcp:PORT のときだけ。host_net.cpp の CSerialTask)
    // FUK (fuk=on で、起動のときに見つかったときだけ。x68k/fuk.h、fuk_usb.h)
    CFukUsb* m_pFukUsb = nullptr;
    x68k::Fuk* m_pFuk = nullptr;
    x68k::FukReader* m_pFukReader = nullptr;
    u8* m_pFukImage = nullptr;       // 読み出した XDF のイメージ (初めて頼まれたときに確保し、使い回す)
    int m_FukReadRequest = -1;       // POST /fuk/read で頼まれたドライブ (-1 なし)
    unsigned m_FukReadId = 0;        // 読み出しの番号
    bool m_FukReading = false;       // 読み出している (X68000 は止めたまま)
    char m_FukSha256[65] = "";       // 読み終えたイメージの SHA-256
    bool m_FukReadPauseFailed = false, m_FukReadCancelled = false;
    unsigned m_FukChanges = 0;   // ログに出した Fuk::linkChanges()
    unsigned m_FukReadsLogged = 0; // ログに出した Fuk::Stats::reads
    int m_MidiFault = platform::OSD_MIDI_OK; // MIDI の音源を用意できなかったか (画面の隅とミキサーに出す。#362)
    x68k::MidiOut* m_pMidiOut = nullptr; // MIDI ボードの音源 (midi=on のときだけ。SoundFont、MT-32、UART か USB MIDI)
    platform::UartMidi* m_pUartMidi = nullptr; // midi_out=uart か usb のときの m_pMidiOut (送る速さと音の止め方が同じ)
    // 音の出力に合わせて MIDI を送る時刻 (midi_out=uart か usb)
    class CMidiClock final : public platform::PlayoutClock {
    public:
        const Emulator* emulator = nullptr;
        uint32_t written() const override { return emulator->audioWritten(); }
    };
    CMidiClock m_MidiClock;
    u64 m_MidiClockAt = 0; // 前に m_MidiClock を直した時刻
    CUsbMidiOut* m_pUsbMidi = nullptr; // midi_out=usb のときの m_pMidiOut
    platform::Mt32Synth* m_pMt32 = nullptr; // midi_out=mt32 のときの m_pMidiOut (捨てたメッセージの数をログに出す)
    // 音の大きさ (TakeSoundLevels()、ReportSoundLevels()、soundInfo()。どれもコア 0)。取った値は、ミキサーの画面に出す
    // 直近 10 秒 (m_SoundWindow)、次の 10 秒ごとのログに出す分 (m_SoundLog)、音を鳴らしたまま変えるミキサーに出す分
    // (m_MixerLevels)、Web のミキサーに出す分 (m_WebLevels) のすべてに足す
    platform::SoundWindow m_SoundWindow;
    platform::WebLevels m_WebLevels;
    x68k::Sound::Levels m_SoundLog = {};
    x68k::Sound::Levels m_MixerLevels = {}; // 音を鳴らしたまま変えるミキサーがまだ見ていない分 (takeMixerLevels())
    platform::WebSave m_WebSave; // Web のミキサーから頼まれた保存
    uint32_t m_Mt32DroppedLogged[2] = {0, 0}; // ログに出したときの droppedMessages() と droppedSysex()
    CSerialDevice* m_pMidiSerial = nullptr; // midi_out=uart で、ログと別の UART を使うとき
    unsigned m_UartMidiDevice = 0;          // midi_out=uart で使う UART (CSerialDevice の番号)
    CString m_MidiSf2Path;               // X68000 を動かし始めてから読む SoundFont (空なら読まない)
    CString m_MidiMt32Path[2];           // X68000 を動かし始めてから読む MT-32 の CONTROL と PCM の ROM (空なら読まない)
    CString m_MidiSc55Path[5];           // X68000 を動かし始めてから読む SC-55mkII の 5 つの ROM (空なら読まない)
    CHostNet* m_pHostNet = nullptr;      // ネットワークの口 (net=on のときだけ)
    // netSnapshotScreen() で、写す役を戻してフレームを待つ時間の上限 (ms)。数えるのはフレームを待つ間だけで、
    // 合成するコアが写し終えるのを待つ間と、受け取ったフレームを写す時間と、待つ間のディスクの読み書きの時間は数えない
    // (platform/snapshot_wait.h)
    static const unsigned kSnapshotWaitMs = 200;
    // ディスクの読み書きが残っていれば、この間 (ms) 待ってもフレームが来ないときに区切って読み書きする。
    // X68000 の 1 フレーム (約 18ms) より長くして、フレームが来ているときは区切らずに受け取れるようにする
    static const unsigned kSnapshotSliceMs = 40;
    platform::SnapshotWait* m_pSnapshotWait = nullptr; // WaitSnapshotFrames() の間だけ、その中の変数を指す
    // フレームが来なかったときの警告は、この間 (秒) に 1 回だけ出し、出さなかった回数を次の警告に添える
    static const unsigned kSnapshotWarnSeconds = 10;
    u64 m_SnapshotWarnTicks = 0;
    unsigned m_SnapshotWarnSuppressed = 0;
    bool m_NetHeavy = false;             // netBeginHeavy() で画面を合成するコアに任せている
    unsigned m_NetHeavyDepth = 0;        // netBeginHeavy() の入れ子の深さ
    u64 m_NetRebootAt = 0;               // ネットワークから頼まれた再起動の時刻 (0 なら頼まれていない)
    platform::RebootRequest m_NetReboot{60 * (uint64_t)CLOCKHZ}; // POST /reboot で書けずに断ったあと 60 秒以内の 2 回目の扱い
    CString m_InUsePath[10];             // X68000 につないだディスクのイメージのファイル (書き換えを断る)
    x68k::Config m_Config;               // pix68k.cfg の clock= で変わる
    bool m_RenderCore = true;            // pix68k.cfg の render_core= (画面の合成をコア 2 で行う)
    bool m_SoundCore = true;             // pix68k.cfg の sound_core= (音の合成をコア 3 で行う)
    bool m_MaxSpeed = false;             // pix68k.cfg の max_speed= (x68k/max_speed.h)
    CCPUThrottle* m_pThrottle = nullptr; // ARM のクロック (最大にする)
    // ReportCpu() が最後に読んだ値 (ネットワークの口の /thermal が返す)。PROPTAG_GET_THROTTLED は読むと
    // 「起きたか」のビットが消えるので、読むのは ReportCpu() だけにして、ほかはここから読む
    struct CpuStatus {
        u64 ticks = 0;            // 読んだ時刻 (0 ならまだ読んでいない)
        unsigned setMHz = 0;      // 要求したクロック
        unsigned measuredMHz = 0; // 実測のクロック (0 なら読めなかった)
        bool throttledOk = false; // throttled を読めた
        u32 throttled = 0;        // PROPTAG_GET_THROTTLED の値
        u32 throttledEver = 0;    // 起動してから読んだ値をすべて OR したもの
    } m_CpuStatus;
    size_t m_ArmMemBytes = 0; // ファームウェアが ARM に渡した 1GB より下のメモリ (PROPTAG_GET_ARM_MEMORY。0 なら読めなかった)
    u64 m_StackTicks = 0;        // WatchStack() が最後に見た時刻
    unsigned m_StackSeconds = 0; // 全体を最後に見てからの秒数
    struct {
        unsigned used = 0; // ログに出した使用量
        bool low = false;  // 残りが少ないことをログに出した
    } m_StackSeen[2];      // コア 0 と 1
#if RASPPI >= 5
    static constexpr unsigned kFanSeconds = 2;       // ファンの速さを決め直す間隔
    CPi5Fan m_Fan;
    u64 m_FanTicks = 0; // ControlFan() が最後に温度を読んだ時刻 (0 ならまだ)
#endif
    CSoundBaseDevice* m_pSound = nullptr; // 音の出力 (pix68k_sound=off なら nullptr)
    CI2CMaster* m_pI2CMaster = nullptr;   // pix68k_sound=i2s で DAC を I2C で設定するとき (それ以外は作らない。GPIO 2 / 3 を触らない)
    bool m_NullAudio = false;             // 音を取り出して捨てる (pix68k_sound=null か、USB にだけ出すときのもとの出力)
#if RASPPI >= 4
    CUsbAudio m_UsbAudio;                 // USB の音の出力 (#650)
#endif
    platform::SampleClock m_NullAudioClock{CLOCKHZ, pix68k_sound::RATE}; // 取り出す数を実時間に合わせる
    x68k::FloppyImage* m_pDisks[2] = {nullptr, nullptr};
    u8* m_pDiskData[2] = {nullptr, nullptr};     // m_pDisks のイメージのバイト列 (取り出したら解放する)
    x68k::HardDiskImage* m_pHardDisk = nullptr; // SASI ID 0
    x68k::HardDiskImage* m_pCdImage = nullptr;  // CD-ROM の媒体 (メニューで入れ替えるときに使い回す)
    x68k::DiskCache* m_pCdCache = nullptr;      // その読み込みのキャッシュ (全体を読んだイメージなら nullptr)
    // 書き戻し。ディスクの番号は platform::DiskChannel のもの (0-1 FD、2 SASI ID 0、3-9 SCSI ID 0-6)
    CDiskWriter* m_pDiskWriter = nullptr;  // 書き戻し (write_back=on のとき) と、大きなイメージの読み込み
    u64 m_StreamMinBytes = 0;              // これより大きいハードディスクのイメージは、使うチャンクだけを読む
    bool m_DeployHeld = false;             // deploy の再起動を、書き戻せないので待たせている (X68000 は止めたまま)
    platform::MenuDiscardConfirm m_Discard; // 書き戻せずに断ったメニューの操作 (続けてもう一度選んだら書き戻さずに進める)
    FIL* m_pDiskFile[10] = {};             // 書き戻すか、使うチャンクだけを読むハードディスクの開いたままのファイル
    CString m_DiskPath[10];                // 書き戻すディスクのファイル (同じファイルを 2 つのドライブで書かないように見る)
    CString m_DiskTmp[2];                  // フロッピーディスクを置き換えるときの一時ファイル (<名前>.new)
    u8* m_pFdShadow[2] = {nullptr, nullptr}; // フロッピーディスクのファイルの写し (一度確保したら使い回す)
    // pix68k.cfg の設定 (platform/settings.h)。m_Settings はいま動いている設定 (fd0= / fd1= はメニューで入れ替えると
    // 書き換える)、m_FileSettings は pix68k.cfg に書いてある設定 (メニューの「Save settings」はこれと違う項目だけを書く)
    platform::Settings m_Settings, m_FileSettings;
    platform::SettingKeySet m_FileUncertain; // 保存の結果を確かめられず、ファイルの値が m_FileSettings か分からない項目 (次の保存で必ず書く)
    bool m_FdExplicit[2] = {false, false}; // pix68k.cfg に fd0= / fd1= の行がある (空なら、既定の名前を探さない)
    // 起動の組み合わせ (platform/boot_profile.h)。m_Profile は動いている組み合わせの名前 (空なら pix68k.cfg だけ)。
    // 組み合わせで動いているときは、m_FileSettings は pix68k.cfg と組み合わせのファイルを重ねた値
    char m_Profile[platform::PROFILE_NAME_MAX + 1] = {};
    bool m_HasProfiles = false;     // 組み合わせのファイルがある (OpenMenu() が見る)
    bool m_ProfileRestart = false;  // 設定メニューで選んだ組み合わせを profile.sel に書いた (このあと必ず再起動する)
    // profile.sel に書いてある前回の選択と、POST /reboot?profile= で once 付きで書いたか。再起動を断ったときと、
    // そのあと profile= なしの POST /reboot が来たときは、前回の選択に書き戻す
    platform::ProfileChoiceStore m_ProfileChoice;
    u8* m_pBootCgrom = nullptr;            // メニューの字に使うために先に読んだ CGROM (StartMachine() がそのまま使う)
    volatile bool m_BootMenuActive = false; // 起動の組み合わせのメニューを出している (キーとゲームパッドをメニューに渡す)
    u8 m_BootMenuHeld[32] = {};            // メニューの間に押していたキー (USB の割り込みだけが触る)
    volatile u8 m_BootPadBits[2] = {};     // メニューの間のゲームパッドのジョイスティックのビット
    volatile unsigned m_BootPadReports[2] = {}; // メニューの間に来たゲームパッドのレポートの数
    u64 m_PadAttachTicks[2] = {};          // ゲームパッドをつないだ時刻 (CTimer::GetClockTicks64())
    platform::AutoTyper m_AutoTyper;       // autotype= (起動したあとに打つ文字列)
    u64 m_BootTicks[BootStages] = {};  // 起動の各段階の時刻 (BootStage。0 はまだ)
    bool m_UsbStarted = false;         // USB のホストコントローラを初期化した (ScanUsb())
    bool m_UsbOk = false;              // 初期化に成功した (失敗したら UpdatePlugAndPlay() を呼ばない)
    bool m_InScanDelay = false;        // UsbScanDelay() の中 (入れ子にしない)
    unsigned m_EventStreamUs = 0;      // コア 0 のイベントストリームの周期 (us)。0 なら届かないので、待つ間は空回りする
    void IdleUntil(u64 deadline);      // 時刻 deadline まで待つ (event_wait.h。届かなければ空回り)
    void SpinUs(unsigned us);          // us マイクロ秒、空回りで待つ (待った時間を m_Core0IdleTicks に足す)
    void AddCore0Idle(u64 t0, u64 irq0); // t0 (時刻) から今までを、その間の割り込みの時間を除いて m_Core0IdleTicks に足す
    u64 m_ReportCore0At = 0, m_ReportCore0Idle = 0; // ReportSpeed() が前にコア 0 の使用率を出した時刻と、そのときの m_Core0IdleTicks
    u64 m_Core0IdleTicks = 0;          // コア 0 が IdleUntil() で待った時間の合計 (CTimer::GetClockTicks64() の単位。割り込みの
                                       // 処理時間は除く。画面の右下の使用率のバー。コア 0 だけが触る)
    void StartEventStream();
    u64 m_ScanLastAlive = 0;           // ServiceDuringUsbScan() がウォッチドッグを延ばした時刻
    bool m_FrameLogged = false;        // 最初の画面を出した時刻をログに出した
    bool m_ScreenModeChanged = false;  // ShowFrame() が画面の大きさの変化を見つけた (コア 0 がログに出す)
    uint32_t m_FramesShownByCore0 = 0; // コア 0 が写したフレームの数 (ログ用)

    // 設定メニュー。USB の割り込みがメニューのキーを見つけたら m_MenuActive を立て、主ループが X68000 を止めて開く。
    // 開いている間に押したキーは、割り込みが m_MenuKeyRing に入れ、主ループがメニューに渡す
    platform::Menu m_Menu{*this};
    // メニューの描画 (platform/menu_paint.h)。コア 0 だけが触る
    // s_MenuView は約 13KB。CKernel は main() のスタックにあるので、静的な領域に置く (上限は tools/build_baremetal.sh が確かめる)
    static platform::Menu::View s_MenuView;
    platform::MenuPainter m_MenuPainter;
    platform::MenuGlyphCache m_MenuGlyphs;
    volatile u8 m_MenuGuide = platform::MENU_GUIDE_KEYBOARD; // 最後に使った機器 (USB の割り込みが書く)
    platform::MenuKeyFilter m_MenuKeys;   // USB の割り込みだけが触る (閉じるときは割り込みを止めて触る)
    platform::MenuKeyRepeat m_MenuRepeat;
    volatile bool m_MenuActive = false;   // メニューを開いている (開くところ、閉じるところを含む)
    u16 m_MenuKeyRing[32] = {};           // usage | MENU_KEY_SHIFT (Wi-Fi のパスワードの入力が Shift を見る。#449)
    u64 m_MenuTickAt = 0;                 // 最後に Menu::tick() を呼んだ時刻
    CWifiMenu m_WifiMenu{*this};
    volatile unsigned m_MenuKeyHead = 0, m_MenuKeyTail = 0;
    // 音を鳴らしたまま変えるミキサー (#364)。X68000 は止めない。USB の割り込みが m_MixerActive を立て (m_MenuActive が
    // 下りているときだけ)、主ループ (ServiceMixer()) が開く。下ろすのは主ループだけ (割り込みを止めて)。
    // m_MenuActive と m_MixerActive は同時には立たない。キーの受け渡し (m_MenuKeyRing、m_MenuLastKey、m_MenuRepeat) は共用する
    volatile bool m_MixerActive = false;
    // ゲームパッドのボタンの並びを決める画面 (platform/pad_setup.h)。X68000 は止めない。設定メニューで選び、メニューを閉じる
    // ところで主ループが立てる (m_MenuActive と同時に下ろすので、入力が X68000 に行く隙間はない)。下ろすのも主ループ
    volatile bool m_PadSetupActive = false;
    bool m_PadSetupWanted = false;        // メニューで選んだ (まだメニューを閉じていない)
    platform::PadSetup m_PadSetup;
    platform::PadSetupOffer m_PadOffer;
    int m_PadSetupSlot = -1;              // 長押しで始めた枠 (-1 なら、設定メニューから)
    // キーボードの音量のホットキー (platform/volume_keys.h。#805)。m_VolumeKeys は USB の割り込みか、割り込みを止めて触る。
    // 元の番号は、0 から MaxKeyboards - 1 がキーボードの枠、そのあとが usb_hid のインタフェース
    platform::VolumeKeyState m_VolumeKeys;
    platform::VolumeKeyRepeat m_VolumeRepeat;
    // 出力先の音量 (platform/output_volume.h)。m_BaseVolume は USB のほかの出力 (m_BaseVolumeKey。なければ空) に掛ける
    platform::OutputVolume m_OutputVolume;
    platform::VolumeSource m_BaseVolume;
    const char* m_BaseVolumeKey = "";
    u64 m_MixerNoteTicks = 0;             // ミキサーの見出しに出力先の音量を出すのをやめる時刻
    u64 m_OutputVolumeRetryTicks = 0;     // volume.txt を読めなかったとき、次に読み直す時刻
    int m_OutputVolumeRetries = 0;
    bool m_OutputVolumeReported = false;  // 保存できないことをログに出した
    bool m_PadOfferMsg = false;           // いま左上に出しているのが、長押しの案内
    platform::PadRaw m_PadRaw[2];         // 最後のレポートの生の値 (USB の割り込みが書き、主ループが割り込みを止めて読む)
    bool m_PadRawValid[2] = {false, false};
    bool m_PadDirection[2] = {false, false}; // そのレポートで、X68000 に送る上下左右のどれかを押していた
    u64 m_PadSetupTicks = 0;              // 最後に画面の文字を作った時刻
    bool InputToMenu() const { return m_MenuActive || m_MixerActive || m_PadSetupActive || m_PadSaveActive; } // 入力を X68000 に送らない
    platform::MouseButtonMask m_MouseMask; // USB の割り込みか、割り込みを止めて触る
    platform::Mixer m_Mixer{*this};
    u64 m_MixerTicks = 0;                 // 最後に Mixer::tick() を呼んだ時刻
    platform::MixerView m_MixerPublished; // 写す役のコアに最後に渡した中身
    u8 m_MenuLastKey = 0;                 // 最後にメニューに渡したキー (押し続けたときの繰り返し用)
    volatile u8 m_LastMods = 0;           // 最後のレポートの修飾キー (すべてのキーボードを合わせたもの)
    const Emulator::Frame* m_pLastFrame = nullptr; // コア 0 が最後に受け取った X68000 の画面 (合成するコアが写した分だけ古い)
    bool m_RebootRequested = false;       // メニューの「Restart」
    unsigned m_TextDumpSeconds = 0; // pix68k_textdump (0 なら出さない)
    char (*m_pLastDump)[x68k::TEXT_COLS + 1] = nullptr;
    int m_ShownWidth = -1, m_ShownHeight = -1;
    // ShowFrame() が使う (コア 0 か、写す役を任された合成するコアのどちらか一方だけが触る。platform/frame_handoff.h)
    platform::FrameScale m_ShownScale;      // 最後に写したときの倍率と位置 (変われば枠の外を塗り直す)
    int m_ShownStereoHalf = 0;              // 最後に写したとき、隅の表示を左右の目の両方に出したか (出したら表示の半分の幅。stereo=sbs)
    // 最後に写したときの写し方 (表で写したら kCrtShownMap | video_filter、スキャンラインだけなら CRT_SCANLINE、
    // ほかは 0。ShowFrame() が書き、コア 0 がログに使う)
    int m_CrtShown = 0;
    static constexpr int kCrtShownMap = 0x10;
    alignas(16) uint32_t m_ScaleLine[4096];      // 拡大した 1 行 (platform/frame_scale.h の presentScaled())
    alignas(16) uint32_t m_ScaleLine2[4096];     // もう 1 行 (platform/crt_effect.h の presentCrt() がにじませるときに使う)
    // 画面の出し方 (video_scale=、video_filter=。platform/crt_effect.h)
    int m_ArcadeGlow = platform::ARCADE_GLOW_NORMAL; // arcade_crt_glow= (m_Video と同じ読み書き)
    int m_Video = platform::kDefaultVideoScale << 16; // video_scale << 16 | video_filter (コア 0 が書き、写す役のコアが読む)
    bool m_VideoAll = false;                // pix68k_crt_all=1 (Pi 3 でもどの組み合わせも選べる。VideoAllowed())
    // video_filter=arcade_crt (platform/crt_arcade.h)。メモリは StartCrt() で取る
#ifdef PIX68K_GPU_CRT
    GpuCrt m_GpuCrt;
    bool m_GpuCrtFailed = false;
    bool m_GpuCrtCopied = false; // GPU 版を、フレームバッファに直接書かずに使っている (写す役のコアが書く)
    bool m_GpuCrtSlow = false;   // それをログに出した (Pi 4 では間に合わない。コア 0 だけが触る)
    bool m_GpuLoose = false;     // 失敗した GPU を止められなかった (コア 0 が案内を出し続ける)
#endif
    platform::ArcadeCrtMap m_ArcadeCrtMap;
    platform::ArcadeCrtShown m_ArcadeCrtShown;        // 前に写したときの広い光 (m_RowCache と組。フレームバッファが 2 枚なら入れ替える)
    bool m_ArcadeCrtReady = false;                  // メモリが取れて選べるか (StartCrt() が決める)
    platform::ArcadeCrtPool* m_pArcadeCrtPool = nullptr; // 行の計算をコア 0 が手伝うための作業場所 (StartCrt() で取る。17KB ほど)
    u32 m_ArcadeCrtHelpedLogged = 0;                 // 前のログまでに手伝った組の数
    // コア 0 で、待つだけのときに呼ぶ。コア 2 が video_filter=arcade_crt の行を計算していれば、1 組 (0.5ms ほど) を手伝って true
    bool HelpArcadeCrt() { return m_pArcadeCrtPool != nullptr && platform::arcadeCrtHelp(*m_pArcadeCrtPool); }
    static constexpr int kArcadeCrtMaxPixels = 1920 * 1200; // これより大きい枠には掛けない (1 フレームに収まらないため)
    platform::CrtMap m_CrtMap;              // 表 (写す役のコアだけが触る。画面の大きさか組み合わせが変わると作り直す)
    int m_CrtLast = 0;                      // 前に写したときの写し方 (m_CrtShown と同じ形。変わったらすべての行を写す。写す役のコアだけが触る)
    uint32_t m_CrtSerialShown = 0;          // 最後に効果を掛けて写した表 (CrtMap::serial。変わったらすべての行を写す)
    // 表は、フレームを写すたびに kCrtBuildSliceUs だけ作り進める (ShowFrame()。1 回で作ると、Pi 3 では 39ms かかり、
    // その間に来たフレームが写されずに置き換わる)。Pi 3 の 1920x1080 で 20 フレームほどかかる
    static constexpr unsigned kCrtBuildSliceUs = 2000;
    // ログ用 (写す役のコアが書き、コア 0 が読む)
    uint32_t m_CrtBuildUs = 0;              // 1 フレームで表を作るのに使った時間の最大 (コア 0 が読んで 0 に戻す)
    uint32_t m_CrtBuildSlices = 0;          // 表を作り進めたフレームの数
    uint32_t m_CrtBuildTotalUs = 0;         // 表を作るのに使った時間の合計
    uint32_t m_CrtBuildsDone = 0;           // 作り終えた表の数
    uint32_t m_CrtBuildSlicesLogged = 0, m_CrtBuildTotalUsLogged = 0, m_CrtBuildsDoneLogged = 0; // コア 0 だけが触る
    void StartCrt();
    // stereo=sbs (#541): 左右の目の絵を並べて出すか (StartCrt() が、表示の大きさを見て決める)
    bool m_StereoSbs = false;
    void UpdateStereoDisplay(int scale);
    bool VideoAllowed(int scale, int filter) const;
    // モニタの枠 (video_filter= の cz-600de / cz-600db。platform/bezel.h)。絵は初めて使うときに起動したドライブの /pix68k/ から読み、
    // 読めたものは持っておく (2 つで 16MB)。読むのはコア 0 だけ (StartCrt() とメニュー。メニューを開いている間は、
    // 合成するコアに写す役を任せない)。読めなかった枠は読み直さない (ログは 1 回)
    platform::BezelImage m_Bezel[2];
    bool m_BezelTried[2] = {false, false};
    const platform::BezelImage* LoadBezel(int filter);
    // ShowFrame() が使う (写す役のコアだけが触る)。いまの枠の外は枠の絵か (どの枠か。0 なら枠なし)
    int m_BezelShown = 0;
    int m_BezelSkip = 0;               // 枠を出さない理由 (platform::bezelSkipCode())。ShowFrame() が毎フレーム書き、コア 0 が読む
    platform::BezelSkipLog m_BezelSkipLog; // コア 0 だけが触る
    platform::OsdState m_OsdState;          // 画面の隅の数字の、いま出ているもの (platform/osd.h)
    platform::OsdState m_BarsState;         // 画面の右下の使用率のバーの、いま出ているもの (platform/osd_bars.h。a に詰めた値)
    // 画面の左上のメッセージ (POST /message。platform/osd_message.h)。字形はコア 0 が作って s_MsgBox (machine_run.cpp)
    // に置き、写す役のコアが ShowFrame() で s_MsgShown に写す。ここの 3 つは写す役のコアだけが触る
    platform::MessageState m_MsgState;      // いま出ているもの
    platform::OsdState m_VolState;          // 画面の左下の音量の棒 (platform/osd_volume.h) の、いま出ているもの
    platform::MixerState m_MixerState;      // 画面の左下のミキサー (platform/mixer.h) の、いま出ているもの
    unsigned m_MixerSeqLoaded = 0;          // 写した MixerBox の版の番号
    unsigned m_MsgSeqLoaded = 0;            // s_MsgShown に写した版の番号
    u64 m_MsgDeadline = 0;                  // s_MsgShown を消す時刻 (CTimer::GetClockTicks64()。0 なら消すまで出す)
    // コア 0 だけが触る: 消す時刻 (X68000 が止まっている間に、時刻が来たら最後の画面を写し直すため。0 ならない) と、
    // 新しいメッセージを置いたので止まっている間でも写し直す
    u64 m_MsgExpireTicks = 0;
    u64 m_VolExpireTicks = 0; // 左下の音量の分
    bool m_MsgRedraw = false;
    u64 m_MsgUntil = 0; // 最後のメッセージを消す時刻 (0 なら消すまで出す)
    static constexpr int ScaleLinePixels = 4096;
    // 前に写した X68000 の画面の写し。変わっていない行はフレームバッファに書かない (platform/frame_scale.h)。
    // フレームバッファを ShowFrame() 以外で書いたとき (メニュー) は valid を false にする
    platform::FrameRowCache m_RowCache;
    // フレームバッファが 2 枚のとき (m_Flip)、上の「最後に写した」ものは、いま見せているほうの中身を表す。もう 1 枚の分はここに
    // 置き、写す前に入れ替える (SwapPaint())。写す役のコアだけが触る
    struct Paint {
        int width = -1, height = -1, stereoHalf = 0, crtLast = 0, bezel = 0;
        uint32_t crtSerial = 0;
        platform::FrameScale scale;
        platform::OsdState osd, bars, vol;
        platform::MessageState msg;
        platform::MixerState mixer;
        platform::FrameRowCache rows;
        platform::ArcadeCrtShown arcade;
    } m_PaintOther;
    void SwapPaint();
    // どちらのフレームバッファも、次に写すときにすべて描き直す
    void RepaintAll() { m_ShownWidth = m_PaintOther.width = -1; }
    // メニューの下書き (ふつうのメモリ。フレームバッファと同じ 1 行の大きさ x 高さ)。設定メニューと起動の組み合わせの
    // メニューは、ここに描き終えてからフレームバッファに写す (表示中のフレームバッファに順に描くと、描き終えるまでの間に
    // メニューのない画面が映ってちらつく。#282)。Circle のヒープは 512KB より大きいブロックを解放しても使い回さないので、
    // 一度取ったら解放しない。ディスクのイメージを読む前 (StartMachine()) か、起動の組み合わせのメニューを出すときに取る
    u8* m_pMenuCanvas = nullptr;
    size_t m_MenuCanvasBytes = 0;
    // hdmi_mode= で画面が大きくなった: 次に MenuCanvas() を呼んだときに取り直す (前のものは捨てる。1 回だけ)
    void DropMenuCanvas() { m_pMenuCanvas = nullptr, m_MenuCanvasBytes = 0, m_pMenuUnder = nullptr, m_MenuUnderPixels = 0; }
    bool m_MenuCanvasWarned = false;
    // 板の下になるところの X68000 の画面の控え (板の幅 x 高さ。stereo=sbs なら 2 つ)。カーソルを動かしたときに、選んだ行と
    // 前の行だけを描き直すのに使う。メニューのほかのメモリと一緒に MenuCanvas() が取る。取れなければ毎回すべて描く
    u32* m_pMenuUnder = nullptr;
    size_t m_MenuUnderPixels = 0;
    int m_MenuUnderHalf = -1; // 控えを取ったときの、左右の目の幅 (0 なら 1 枚の画面)。-1 なら控えはない
    u8* MenuCanvas(); // 下書き。取れなければ nullptr (フレームバッファに直接描く)
    void ForceRows(int y0, int y1);
    uint32_t m_RowsCopied = 0, m_RowsSkipped = 0; // m_RowCache の数の写し (ログ用。コア 0 が読む)
    uint32_t m_RowsLogged[2] = {};                // 前のログのときの数 (コア 0 だけが使う)
    // 1 フレームを写すのにかかった時間 (ログ用。画面の隅の数字を描く時間は含め、枠の外を塗る時間は含めない)。最大はログに出すたびに 0 に戻す
    uint32_t m_CopyCount = 0, m_CopyMaxUs = 0;
    uint64_t m_CopyTotalUs = 0;
    uint32_t m_CopyCountLogged = 0; // 前のログのときの m_CopyCount と m_CopyTotalUs (コア 0 だけが使う)
    uint64_t m_CopyUsLogged = 0;
    // コア 2 / コア 3 が合成に使った時間 (Emulator::takeCoreWork()) の区間を頼んで、まだ受け取っていない (0 が画面、1 が音)
    bool m_CoreWorkPending[2] = {};
    // 10 秒ごとのログで差を出すための、前のログのときの数 (合成した、置き換わった、コア 0 が写した、合成するコアが写した)
    uint32_t m_ScreenLogged[4] = {};
    uint32_t m_RenderWaitsLogged = 0, m_SoundWaitsLogged = 0;
    u64 m_LastPollTicks = 0, m_PollGapMax = 0; // 主ループが takeFrame() を見に行った時刻と、その間隔の最大
    // 画面を写す役を合成するコアに任せている (WithComposerPresenting() か WhileComposerPresents() の中)
    bool m_ComposerPresenting = false;
    u64 m_SingleLoggedAt = 0, m_SingleOtherLogged = 0; // 前の single core: のログのときの時刻と数 (コアが 1 つの機種)
    unsigned m_SingleSwitchesLogged = 0;
    uint64_t m_SpeedCyclesLogged = 0, m_SpeedUsLogged = 0; // 前の speed のログのときの数 (区間の速さを出す)
    // 画面の隅の数字 (osd=on / fps)。コア 0 が 1 秒ごとに数え (UpdateOsd())、platform::packOsd() で詰めて PublishOsd() で
    // m_OsdValue (64 ビット 3 つ) に置く。写す役のコアが ShowFrame() で LoadOsd() で読む。3 つの語の一部だけ新しい値で
    // 読まないよう、版の番号 m_OsdSeq で受け渡す (seqlock。書くのはコア 0 だけ。書いている間は奇数)。
    // ログの数 (m_ScreenLogged など) とは別に、前に数えたときの数を持つ
    void PublishOsd(const platform::OsdValue& v) {
        const unsigned seq = __atomic_load_n(&m_OsdSeq, __ATOMIC_RELAXED);
        __atomic_store_n(&m_OsdSeq, seq + 1, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        __atomic_store_n(&m_OsdValue.a, v.a, __ATOMIC_RELAXED);
        __atomic_store_n(&m_OsdValue.b, v.b, __ATOMIC_RELAXED);
        __atomic_store_n(&m_OsdValue.c, v.c, __ATOMIC_RELAXED);
        __atomic_store_n(&m_OsdSeq, seq + 2, __ATOMIC_RELEASE);
    }
    platform::OsdValue LoadOsd() const {
        platform::OsdValue v;
        for (;;) {
            const unsigned seq = __atomic_load_n(&m_OsdSeq, __ATOMIC_ACQUIRE);
            v.a = __atomic_load_n(&m_OsdValue.a, __ATOMIC_RELAXED);
            v.b = __atomic_load_n(&m_OsdValue.b, __ATOMIC_RELAXED);
            v.c = __atomic_load_n(&m_OsdValue.c, __ATOMIC_RELAXED);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (!(seq & 1) && __atomic_load_n(&m_OsdSeq, __ATOMIC_RELAXED) == seq) return v;
        }
    }
    platform::OsdValue m_OsdValue;
    unsigned m_OsdSeq = 0;
    // 画面の右下の使用率のバー (platform::packOsdBars() の値。64 ビット 1 つなので版の番号なしで受け渡す)。
    // コア 0 が UpdateOsd() で書き、写す役のコアが ShowFrame() で読む。右上の数字を出すときだけ出す
    uint64_t m_OsdBars = 0;
    uint64_t m_OsdVolume = 0; // 画面の左下の音量の棒 (platform::packOsdVolume() の値)。コア 0 が書き (ShowVolume())、写す役のコアが読む
    uint64_t m_OsdBusyUs[platform::OSD_BAR_CORES] = {}; // 前に数えたときの、コア 1 から 3 が仕事をした時間の合計 (0 番目はコア 0 が待った時間の合計。us)
    int m_OsdBarShown[platform::OSD_BAR_ROWS] = {-1, -1, -1, -1, -1}; // 出している使用率 (platform::osdBarShown())
    int m_OsdRpmShown = -1;            // OSD に出しているファンの回転数 (platform::osdRpmShown())
    unsigned m_OsdEffMHzShown = 0;     // OSD に出している最高速モードの実効のクロック (platform::osdEffMHzShown())
    u64 m_OsdTicks = 0;                // 前に数えた時刻 (0 なら次に数え始める)
    bool m_OsdPlaced = false;          // 最後に写したときに、数字を出す場所があったか (ShowFrame() が書き、UpdateOsd() が読む)
    uint32_t m_OsdFrames[3] = {};      // 前に数えたときの、合成した数、置き換わった数、写した数
    uint64_t m_OsdCycles = 0, m_OsdUs = 0; // 前に数えたときの X68000 のサイクルと時間 (速さを出す)
    uint64_t m_OsdEmuFrames = 0;           // 前に数えたときの X68000 のフレームの数 (Emulator::stats()。fps を出す)
    uint32_t m_OsdPublished = 0;       // ExpireOsd() が前に見た、合成したフレームの数
    u64 m_OsdPublishedTicks = 0;       // その数が変わった時刻
    void WriteInputLog();
    platform::InputLog m_InputLog; // 割り込みの中で覚えて、主ループで書く (#797)
    platform::MouseLog m_MouseLog;
    unsigned m_InputLogDropped = 0;
    platform::KeyLogFilter m_KeyLog[MaxKeyboards]; // キーボードごとの、ログに出した最後のキーの状態 (#360)
    platform::KeyRemap m_KeyRemap[MaxKeyboards]; // キーボードごとの、種類に合わせたレポートの書き換え (Pi 400 の切り替えのキーなど)
    // キーボードごとの押しているキー (書き換えたあと) を合わせる。最後の 2 つの枠はネットワークからのキー入力
    // (VirtualKeyboard は POST /type と /key、VncKeyboard は VNC のサーバ)
    static constexpr int VirtualKeyboard = MaxKeyboards;
    static constexpr int VncKeyboard = MaxKeyboards + 1;
    platform::KeyMerger<MaxKeyboards + 2> m_KeyMerge;
    platform::RebootKeyFilter m_RebootKeys; // Ctrl + Alt + Delete (Raspberry Pi の再起動) を見つけ、X68000 に送らない
    // Ctrl + Alt + Delete を押したこと (USB の割り込みから主ループへ) と、書けずに断ったあと 60 秒以内の 2 回目の扱い
    platform::RebootRequest m_RebootRequest{60 * (uint64_t)CLOCKHZ};
    bool m_KeyLayoutAuto = true;       // pix68k.cfg の keyboard=auto (VID:PID と、Pi 400 では rpi-country-code から決める)
    platform::KeyLayout m_KeyLayoutCfg = platform::KeyLayout::STANDARD; // keyboard= で決めた種類 (auto でないとき)
    platform::KeyTracker m_Keys;       // USB キーボードの押しているキーと、X68000 に送ったキー
    platform::MouseTracker m_Mouse;    // マウスの、まだ X68000 に送っていない移動量とボタン
    platform::MouseButtons m_MouseButtons; // USB マウス、VNC、タッチパッドが押しているボタン
    platform::TouchMouse m_TouchMouse[2];  // サイバースティックでないポートの、ソニーのパッドのタッチパッド (#757)
    platform::TouchMousePacer m_TouchPacer; // その動きを、1 パケットに入る分ずつ m_Mouse に渡す
    platform::TouchMouseLink m_TouchLink;
#if RASPPI == 5
    platform::PtpMouse m_PtpMouse; // USB のタッチパッド (#797)
    CMouseDevice* m_PtpDevice = nullptr; // 最後にレポートを送ってきたタッチパッド
    // レポートが抜けたキーボードを読み直す (#797。CM5 の USB 2.0 の口の先だけ)
    platform::KeyReread m_KeyReread[MaxKeyboards];
    bool m_KeyRereadLogged[MaxKeyboards] = {};
    platform::KeyReread::Trust m_KeyTrustLogged[MaxKeyboards] = {};
    u8 m_KeyLast[MaxKeyboards][8] = {}; // 最後に届いたか、読み直した状態 (ブートプロトコルの並び)
    volatile u32 m_KeyReports[MaxKeyboards] = {}; // 届いたレポートの数
#endif
    struct TouchPort;                      // m_TouchLink から見た m_Mouse と Emulator (kernel.cpp)
    bool m_MouseClosing = false;       // 入力を捨て始める前に、マウスを離しているところ (PauseForFukRead())。新しい入力は受けない
    void ReleaseMouse();
    void PumpTouchMouse();
    bool TouchMouseReady() const;
    // キーボードごとの LED (送れなければ 0.25 秒から間を空けて送り直す)
    platform::LedSender m_Leds[MaxKeyboards] = {platform::LedSender{CLOCKHZ / 4}, platform::LedSender{CLOCKHZ / 4},
                                                platform::LedSender{CLOCKHZ / 4}, platform::LedSender{CLOCKHZ / 4}};
    int m_LedNext = 0; // 次に LED を送るかを見るキーボードの枠 (1 回の主ループで送るのは 1 台まで)
    // キーボードごとの、ZUIKI X68000 Z のキーボード (33DD:0011) か。LED を SetLEDs() ではなく interface 1 への Feature report で送る
    // (platform/zuiki_kbd.h)。keyboard= の種類ではなく VID:PID で決める (keyboard=zuiki をほかのキーボードに送らず、
    // keyboard=usb にした Z のキーボードにも SetLEDs() を送らないため)
    bool m_KbdZuiki[MaxKeyboards] = {};
    int32_t m_MouseShownDx = 0, m_MouseShownDy = 0; // ログに出したマウスの移動量の合計
    u64 m_MouseShownAt = 0;            // マウスの移動量をログに出した時刻 (1 秒に 1 回まで)
    x68k::SramSlots m_SramSlots;       // SRAM.DAT (スロット 0) と SRAM.BAK (スロット 1)
    u8* m_pSramFile = nullptr;         // 書き込むファイルの中身 (SramSlots::FILE_SIZE)
    static CKernel* s_pThis;
};
