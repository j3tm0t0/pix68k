// USB の音の出力 (USB DAC、USB のヘッドホン。Pi 4 / Pi 400 / Pi 5、#650)。
//
// Circle の USB のドライバが音の出力の機器を見つけると、CUsbAudioDevice を作る (tools/circle_iso_patch.sh が書き換えた
// lib/usb/usbdevicefactory.cpp)。CUsbAudio は、カーネルの主ループから Service() で呼ばれて、つながった機器に音を出し始め、
// 外れたり止まったりしたら、もとの出力 (HDMI など) に戻す。形式の選び方、変換、切り替えの決め方は platform/usb_audio.h。
//
// 転送: 7ms 分のパケットを 1 つの転送にまとめ、2 つ並べて出しておく。1 つ終わるたびに、割り込みの中で音のリングバッファから
// 次の 7ms を取り出して出す。だから、音のリングバッファを読む速さは機器の時計で決まり、X68000 の側の時計とのずれは、
// HDMI などと同じく x68k::Sound が合成の速さを少しずつ変えて合わせる。機器がフィードバックのエンドポイントを持てば、それを
// 読んで、1 つのパケットのフレームの数を機器の時計に合わせる。
//
// 主ループ (コア 0) と、コア 0 の割り込みだけから使う。Pi 3 までは中身がない (Circle の USB のドライバ (DWHCI) は、
// アイソクロナスの転送を 2 つ並べて出せない)
#pragma once

#if RASPPI >= 4

#include <circle/logger.h>
#include <circle/string.h>
#include <circle/types.h>
#include <circle/usb/usbendpoint.h>
#include <circle/usb/usbfunction.h>
#include <circle/usb/usbrequest.h>

#include "platform/output_volume.h"
#include "platform/usb_audio.h"

class CUsbAudioDevice : public CUSBFunction {
public:
    explicit CUsbAudioDevice(CUSBFunction* function);
    ~CUsbAudioDevice() override;
    boolean Initialize() override;
    boolean Configure() override;

    // いま使える機器 (つないだ順のはじめのもの)。なければ nullptr
    static CUsbAudioDevice* Current();
    unsigned Serial() const { return m_Serial; } // 起動してからの通し番号 (挿し直すと変わる)
    const char* Description() const { return m_Description; }

    // 主ループから呼ぶ。Start() は機器を設定し、はじめの 2 つの転送 (無音) を出す。Stop() は次の転送を出さないようにする
    // (出してある分は最後まで送られる)。Park() は、すべて終わったあとに機器の口を止める
    // volumeDb: 出力先の音量 (platform/output_volume.h)
    bool Start(platform::AudioSource* source, void (*queued)(void*, unsigned), void* context, int volumeDb);
    void Stop();
    bool OutPending() const { return m_Out[0].urb != nullptr || m_Out[1].urb != nullptr; }
    bool FeedbackPending() const { return m_In.urb != nullptr; }
    // 出力先の音量を変える。主ループから、音を出している間は毎回呼ぶ。機器に送るのは 1 回に 1 つまでで、機器の答えを待つ
    // (ふつうは約 1ms)。断られるか答えなければ、次の Start() まで送らず、計算だけで下げる
    void UpdateVolume(int dB);
    int SoftVolume(int side) const { return m_Volume.soft(side); } // 左 (0) 右 (1) を計算で下げる分 (1/256 dB)
    const char* VolumeKey() const { return m_VolumeKey; } // 音量を覚えるときの名前 (usb-VID:PID)
    // 0 dB で鳴らすと大きすぎる機器 (まだ音量を変えていなければ OUTPUT_QUIET_DB にする)。いまはない
    bool QuietDefault() const { return false; }
    u32 GoodAtStart() const { return m_GoodAtStart; } // Start() が新しい転送を出す直前の Stats::good
    void Park();

    struct Stats {
        u32 completions = 0; // 終わった転送
        u32 good = 0;        // そのうち、音を送れたもの (usbAudioTransferGood())
        u32 failures = 0;    // そのうち、最後のパケットを送れなかったか、終わりのイベントが届かなかったもの
        u64 frames = 0;      // 送ったフレーム (終わった転送の分)
        u32 feedbacks = 0;   // 使ったフィードバックの値の数
        u32 badFeedbacks = 0; // 48kHz から離れすぎていて使わなかった数
        u32 hz = 0;          // いま合わせている速さ
    };
    // Start() が失敗した理由 (ログ用)。Stuck() なら、挿し直すまで始められない
    const char* StartError() const;
    bool Stuck() const { return m_Stuck; }
    u32 TakeBusyUs(); // 転送が終わったときの処理に、続けてかかった最長の時間 (前に呼んでから)
    Stats GetStats() const; // どこから呼んでもよい (割り込みを止めて写す)

private:
    struct Transfer {
        CUSBRequest* volatile urb = nullptr; // 出してある間は request を指す
        alignas(CUSBRequest) u8 request[sizeof(CUSBRequest)]; // 割り込みの中でヒープを使わないように、同じ場所に作り直す
        u8* buffer = nullptr;
        unsigned frames = 0;
    };
    int Control(u8 type, u8 request, u16 value, u16 index, void* data, u16 length, unsigned maxMs = CONTROL_TIMEOUT_MS);
    bool RecoverControl();
    bool SetInterface(u8 alternate);
    bool SetUpClock();
    bool ClockHasRate(u8 clock);
    bool SetRate();
    void SetUpVolume(int dB);
    void SendVolumes();
    bool SendVolume(int i);
    bool SendVolumeValue(u16 value, u16 index, int v);
    bool OpenEndpoints();
    bool CancelPending();
    void ForgetPending();
    bool Submit(unsigned i, bool silent);
    void SubmitFeedback();
    CUSBRequest* NewRequest(Transfer& t, CUSBEndpoint* endpoint, u32 bytes);
    static void Forget(Transfer& t);
    static void OutDone(CUSBRequest* urb, void* param, void* context);
    static void FeedbackDone(CUSBRequest* urb, void* param, void* context);

    // 機器への 1 つの要求を待つ時間。Circle の 3 秒では、答えない機器をつないだときに主ループが長く止まる。
    // 周波数の切り替えに時間のかかる機器があるので、あまり短くしない
    static constexpr unsigned CONTROL_TIMEOUT_MS = 500;
    static constexpr int MAX_DEVICES = 4;
    static CUsbAudioDevice* s_Device[MAX_DEVICES];
    static unsigned s_LastSerial;
    // 転送の置き場。1 つの機器だけが使い、解放しない (コントローラがあとから触っても、ほかのデータを壊さないように)
    // 使うのは Current() の機器だけで、それが替わるのは、前の機器を外して ~CUsbAudioDevice() が済んだあと
    static u8* s_Buffer;

    platform::UsbAudioFormat m_Format;
    platform::DeviceVolume m_Volume;
    u16 m_VolumeIndex = 0; // m_Volume の制御転送の wIndex
    CString m_VolumeKey;
    bool m_HighSpeed = false;
    unsigned m_Serial = 0;
    CString m_Description;
    u8 m_Clock = 0; // UAC 2.0: 時計 (CLOCK_SOURCE) の番号
    CUSBEndpoint* m_pOut = nullptr;
    CUSBEndpoint* m_pFeedback = nullptr;
    Transfer m_Out[2], m_In;
    platform::UsbAudioPacer m_Pacer;
    platform::AudioSource* m_pSource = nullptr;
    void (*m_pQueued)(void*, unsigned) = nullptr;
    void* m_pQueuedContext = nullptr;
    volatile bool m_Running = false;
    static constexpr unsigned CONTROL_LOGS = 16;
    unsigned m_ControlLogs = CONTROL_LOGS; // かかった時間をログに出す、残りの制御転送の数
    bool m_Unresponsive = false; // 制御転送が時間切れになった (Start() で戻す)
    bool m_Late = false;         // 設定の時間の合計が上限を超えた (Start() で戻す)
    // 転送を取り消せなかった。コントローラがまだ置き場を読み書きするかもしれないので、外すまで、転送も置き場も使わない
    bool m_Stuck = false;
    // 音を出している間の音量の要求を取り消せなかった。次に止めるか始めるときに、もう一度取り消す。それまで制御転送は出さない
    bool m_ControlStuck = false;
    bool m_FixedRate = false;    // UAC 2.0: 時計が 48kHz しか出せない
    u8* m_pControlBlock = nullptr; // 制御転送の置き場 (確保した番地)
    u8* m_pControl = nullptr;      // その中の、CONTROL_BYTES にそろえた番地
    unsigned m_ControlMinMs = 0; // 残り時間がこれより短ければ、要求を出さない
    platform::UsbAudioDeadline m_Deadline;
    Stats m_Stats;
    u32 m_GoodAtStart = 0;
    platform::UsbAudioBusy m_Busy;
    u32 m_OutBad = 0; // 前の転送が終わったときの、失敗したパケットの数
    s16 m_Samples[2 * platform::USB_AUDIO_MAX_FRAMES];
};

class CUsbAudio {
public:
    CUsbAudio(); // USB の装置を探す前に作る
    // fill: リングバッファにたまっているフレーム (割り込みの中から呼ぶ。音の遅れを測るのに使う)
    // trim: リングバッファの余りを捨て、捨てたフレーム数を返す (主ループで、割り込みを止めて呼ぶ)。USB が止まっている間は
    // 誰も読まないので、たまった分を捨てないと、戻した出力の音が遅れたままになる
    void SetSource(platform::AudioSource* source, unsigned (*fill)(void*), unsigned (*trim)(void*), void* context) {
        m_Router.setSource(source);
        m_pFill = fill;
        m_pTrim = trim;
        m_pFillContext = context;
    }
    // もとの出力 (HDMI など) が音を取り出すところ。USB に出している間は無音になる
    platform::AudioSource* Base() { return &m_Router.base; }
    // 主ループから毎回呼ぶ。wanted: 設定で USB に出す (usb_audio=on)
    void Service(CLogger& logger, bool wanted, const platform::OutputVolume& volume);
    // USB に出しているとき (Playing()) の、音量を覚える名前
    const char* VolumeKey() const { return m_VolumeKey; }
    bool QuietDefault() const { return m_QuietDefault; }
    // 音の遅れ (us)。作った音が USB の線に出るまで。USB に出していなければ 0。どのコアから呼んでもよい
    u32 LatencyUs() const { return m_Latency.us(); }
    void Report(CLogger& logger); // 10 秒ごとのログ (USB に出していなければ何も出さない)
    bool Playing() const { return m_Router.toUsb(); }

private:
    void ApplyVolume(const platform::OutputVolume& volume, bool start);
    platform::AudioRouter m_Router;
    platform::VolumeSource m_Volume; // m_Router.usb の音量
    CString m_VolumeKey;
    bool m_QuietDefault = false;
    platform::UsbAudioRoute m_Route;
    static void Queued(void* context, unsigned frames); // 次の分を転送に入れるたびに (割り込みの中)
    unsigned (*m_pFill)(void*) = nullptr;
    unsigned (*m_pTrim)(void*) = nullptr;
    void* m_pFillContext = nullptr;
    platform::UsbAudioLatency m_Latency;
    CUsbAudioDevice* m_pActive = nullptr; // 転送を出している機器
    unsigned m_ActiveSerial = 0;
    platform::UsbAudioPark m_Park;
};

#endif
