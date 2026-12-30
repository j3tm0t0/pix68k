// 内蔵の Bluetooth でゲームパッドをつなぐ (#525)。
//
// - UART と電源: 機種ごとの部分は別のファイル (Pi 3 / Pi 4 / Pi 400 / Zero 2 W は bt_uart_pl011.cpp、Pi 5 は
//   bt_uart_2712.cpp)。受信は割り込みでリングバッファにためる
// - ファームウェア: platform::BtBcmSetup の手順で <チップの名前>.hcd を読ませる。/pix68k/bt/ か /pix68k/ の直下に置く
// - そのあと platform::BtHost (HID ホスト) を動かす
// Service() を、コア 0 の主ループから呼ぶ (受信の処理、時間切れ、ファームウェアのファイルの読み込み)。起動を待たせない。
#pragma once

#include <circle/gpiopin.h>
#include <circle/interrupt.h>
#include <circle/logger.h>
#include <circle/string.h>
#include <circle/types.h>

#include "platform/bt_bcm.h"
#include "platform/bt_dualsense.h"
#include "platform/bt_h4.h"
#include "platform/bt_host.h"
#include "platform/sony_pad.h"

class CBtPads : private platform::BtBcmPort, private platform::BtListener {
public:
    enum class State : u8 {
        OFF,      // 使っていない
        POWER,    // チップの電源を入れ直している
        SETUP,    // ファームウェアを読ませている
        STARTING, // HID ホストの初期化の最中
        READY,
        FAILED, // why() に理由
    };

    CBtPads(CInterruptSystem* interrupt, CLogger* logger);

    // 始める。bootDrive は "SD:" など (ファームウェアのファイルを探す)。この機種で使えなければ false
    bool Start(const char* bootDrive);
    // allowIo が false なら、ファイルの読み書きをしない (USB の装置を探している最中など。ファームウェアの読み込みと
    // 鍵の保存は、次に true で呼ばれるまで待つ)。受信の処理は進めるので、リングバッファはあふれない
    void Service(bool allowIo = true);
    // Bluetooth のチップの UART が、シリアルのログの UART と同じものか (同じなら、始める前にログを UART に出すのをやめる)
    static bool HwSharesLogUart();

    // パッドの入力の知らせ。state が nullptr なら、そのパッドは切れた。Service() の中から呼ばれる。
    // link は 0 から platform::BtHost::MAX_LINKS - 1
    typedef void TPadHandler(void* context, int link, const platform::Ds4State* state);
    void SetPadHandler(TPadHandler* handler, void* context) {
        m_pPadHandler = handler;
        m_pPadContext = context;
    }
    // 周りを探して、見つけたゲームパッドを登録する。rounds は探す回数 (1 回が約 10 秒。既定は 6)。
    // READY でなければ、READY になってから始める
    void StartPairing(int rounds = 6);
    bool Pairing() const { return m_Pairing; }
    // 探すのをやめる (もう見つけてつなぎ始めていたら、そのまま登録まで進む)
    void StopPairing();

    // 登録済みのパッド。index 番目のアドレスを返し、つながっていれば link にリンクの番号 (なければ -1)。無ければ false
    bool GetPairedPad(int index, platform::BtAddr& addr, int& link) const;
    // 登録を消す (つながっていれば切る)。登録が無ければ false
    bool Forget(const platform::BtAddr& addr);
    // この機種で内蔵の Bluetooth を使えるか (設定メニューに Bluetooth の項目を出すか)
    static bool HwAvailable();
    // ファームウェアのファイル名に入れる機種の名前 (Linux と同じ "raspberrypi,model-zero-2-w" など)。無ければ nullptr
    static const char* HwFirmwareBoard();
    // つながっているパッドの今の状態を、もう一度パッドの知らせに流す (ジョイスティックのスロットが空いたときに、
    // スロットを取れずにいたパッドを入れるため)
    void ResendPads();
    // リンク link のパッドの今の状態は古いかもしれない: 次のレポートが届くまで ResendPads() で渡さない (platform::BtPadState)
    void WaitForReport(int link);
    // リンクの相手のアドレス (パッドの知らせの中で使う)
    const platform::BtAddr& LinkAddress(int link) const { return m_LinkAddr[link]; }
    // 試験用: READY になって seconds 秒たったら、受信を取りこぼしたときと同じやり直しを 1 回する
    void TestRestartAfter(unsigned seconds) { m_TestRestartSeconds = seconds > 3600 ? 3600 : seconds; }

    State GetState() const { return m_State; }
    const char* Why() const { return m_Why; }
    const platform::BtAddr& Address() const { return m_Host.localAddr(); }

private:
    // platform::BtBcmPort
    bool btSend(uint8_t type, const uint8_t* data, size_t size) override;
    void btSetBaud(uint32_t baud) override;
    // platform::BtListener
    void btReady(const platform::BtAddr& local) override;
    void btFault(const char* what, uint32_t value) override;
    void btLog(const char* text, uint32_t a, uint32_t b) override;
    void btInquiryResult(const platform::BtInquiryResult& r) override;
    void btInquiryDone() override;
    bool btAcceptConnection(const platform::BtAddr& addr, uint32_t cod) override;
    bool btLoadLinkKey(const platform::BtAddr& addr, uint8_t* key) override;
    void btStoreLinkKey(const platform::BtAddr& addr, const uint8_t* key, uint8_t keyType) override;
    void btForgetLinkKey(const platform::BtAddr& addr) override;
    void btLinkState(int link, const platform::BtAddr& addr, platform::BtLinkState state, uint16_t reason) override;
    void btHidInput(int link, const uint8_t* data, size_t size) override;
    void btHidControl(int link, const uint8_t* data, size_t size) override;
    void SendPadOutput(int link, platform::BtPadKind kind);
    void RequestFullReports(int link);
    // つないでからこの時間、短いレポートのままなら、DualShock 4 として出力を送る (全部入りに切り替えさせる)
    static constexpr u32 OUTPUT_FALLBACK_MS = 500;

    // ---- 機種ごとの部分。Pi 4 までは bt_uart_pl011.cpp、Pi 5 は bt_uart_2712.cpp ----
    // ピンと UART (SETUP_BAUD、8N1) と受信の割り込みを用意し、チップの電源を入れる。この機種で使えなければ false
    bool HwOpen();
    // UART の速さを変える。SETUP_BAUD のときは CTS を見ない (チップが ROM で動いている間)、ほかは RTS / CTS を使う
    // (Pi 5 の UART は RTS と CTS を分けられないので、SETUP_BAUD の間も CTS を見る)。
    // 送っている途中のバイトが終わってから変えること。UART を止めて入れ直さないこと (TXD にパルスが出て、チップが
    // 次のコマンドを取りこぼす)
    void HwSetBaud(unsigned baud);
    // 送る。送りきれなければ (相手が CTS で止めたままなど) false。いつまでも待たない
    bool HwWrite(const u8* data, size_t size);
    // 受信の割り込み: 受けたバイトを RingPut() に渡す (head は RingHeadLoad() で読み、終わったら RingHeadStore() で書く)。
    // リングバッファの空きが少なくなったら (RingNearlyFull())、UART の FIFO から読むのをやめ、受信の割り込みを止めて
    // m_RxPaused を true にする。FIFO がいっぱいになると RTS でチップが送るのを止めるので、主ループが長く回らなくても
    // バイトを落とさない (落とすと HCI のパケットの区切りがずれる)。それでも落としたら m_Overruns を増やす
    static void HwInterruptStub(void* param);
    void HwInterrupt();
    // HwInterrupt() が止めた受信の割り込みを、もう一度有効にする (Service() が、リングバッファを読んで空きを作ったあとに呼ぶ)
    void HwResumeRx();
    // ファームウェアを読ませたあとチップに書くアドレス。書くべきものがあれば out に入れて true (ファームウェアを
    // 読ませただけだと、どの個体も同じ既定のアドレスになる機種)。チップが固有のアドレスを持つ機種は false
    static bool HwAddress(platform::BtAddr* out);
    // 失敗したときにログに出す、UART のレジスタの値など
    void HwStatus(CString& out);

    // 割り込みの中から: 受けた 1 バイトをリングバッファに入れる
    // 割り込みの中から: リングバッファの空きが、UART の FIFO の 2 つ分より少ないか
    bool RingNearlyFull(unsigned head) const { return ((RingTailLoad() - head - 1) & (RX_RING - 1)) < 64; }
    unsigned RingHeadLoad() const { return __atomic_load_n(&m_RingHead, __ATOMIC_ACQUIRE); }
    void RingHeadStore(unsigned v) { __atomic_store_n(&m_RingHead, v, __ATOMIC_RELEASE); }
    unsigned RingTailLoad() const { return __atomic_load_n(&m_RingTail, __ATOMIC_ACQUIRE); }
    void RingTailStore(unsigned v) { __atomic_store_n(&m_RingTail, v, __ATOMIC_RELEASE); }
    void RingPut(unsigned& head, u8 byte) {
        if (m_Ring == nullptr) return;
        const unsigned next = (head + 1) & (RX_RING - 1);
        if (next == RingTailLoad()) { // Service() が追いついていない
            m_Overruns = m_Overruns + 1;
            return;
        }
        m_Ring[head] = byte;
        head = next;
    }
    void Fail(const char* why);
    void LoadFirmware();
    void OnPacket(u8 type, const u8* data, size_t size);
    void ServiceInner();
    void LoadKeys();
    bool SaveKeys();
    void Restart(const char* why);
    int FindKey(const platform::BtAddr& addr) const;

    // 受信のリングバッファ (2 の累乗)。主ループは、USB の装置を探している間など、秒の単位で回ってこないことがある。
    // DualShock 4 は 1 台で毎秒 22KB ほど送ってくる。2 台でも 1 秒あまりはためられる大きさにし、それでもいっぱいに
    // なったら RTS でチップを待たせる (HwInterrupt() の説明)
    static constexpr unsigned RX_RING = 65536;
    static constexpr unsigned SETUP_BAUD = 115200;

    CInterruptSystem* m_pInterrupt;
    CLogger* m_pLogger;
    State m_State = State::OFF;
    const char* m_Why = "";
    CString m_WhyText; // 作った理由の文 (m_Why が指す)
    const char* m_BootDrive = "";
    u32 m_Since = 0;
    bool m_PowerOn = false;
    bool m_IrqConnected = false;
    unsigned m_Baud = 3000000;
    CGPIOPin m_Pins[7]; // UART の 6 本と、Zero 2 W の BT_ON (GPIO 42)
    platform::BtBcmSetup m_Setup;
    platform::BtHost m_Host;
    platform::BtH4Parser m_Parser;
    u8* m_pFirmware = nullptr;
    // リングバッファはヒープに取る (Start() で)。CBtPads は CKernel の中にあり、CKernel は main() のスタック (256KB) に
    // 置かれるので、大きい配列をここに持たない
    u8* m_Ring = nullptr;
    // 割り込みが head を、Service() が tail を進める。読むほうが、相手の書いた位置までの中身を必ず見られるように、
    // RingHeadLoad() / RingHeadStore() などで受け渡す
    unsigned m_RingHead = 0;
    unsigned m_RingTail = 0;
    volatile bool m_RxPaused = false; // リングバッファがいっぱいに近く、受信の割り込みを止めている
    volatile unsigned m_Overruns = 0; // リングバッファか UART の FIFO があふれた回数
    unsigned m_OverrunsLogged = 0;
    unsigned m_RxBytes = 0; // 受信したバイトの数 (調べるとき用)

    // 登録済みのパッド (アドレスとリンクキー)。/pix68k/bt_keys.txt に 1 行ずつ「アドレス 鍵 (16 進 32 桁) 鍵の種類」
    static constexpr int MAX_KEYS = 8;
    struct Key {
        bool used = false;
        platform::BtAddr addr;
        u8 key[16];
        u8 type = 0;
    };
    Key m_Keys[MAX_KEYS];
    int m_NextKey = 0; // 空きが無いときに書きつぶす場所
    bool m_KeysDirty = false;      // 鍵を変えたが、まだファイルに書いていない (ファイルを書けないときに変わった)
    bool m_IoAllowed = true;       // いまの Service() でファイルを読み書きしてよいか
    bool m_InService = false;      // Service() の中 (ファイルを読んでいる間に、もう一度呼ばれても何もしない)
    bool m_KeysUnreadable = false; // 鍵のファイルを読めなかった (中身が分からないので、書き換えない)
    unsigned m_TestRestartSeconds = 0; // 試験用 (TestRestartAfter())
    u32 m_ReadyAt = 0;                 // READY になった時刻
    bool m_InFeed = false;         // Service() が、受けたものをパーサーに渡している最中
    u32 m_RestartAt = 0;           // やり直しを始めた時刻
    bool m_FlushWanted = false;    // UART の速さを変えた: 受けてあるものを捨てる
    bool m_RestartPending = false; // やり直しの途中: HCI Reset を送って、チップが静かになるのを待っている
    unsigned m_Restarts = 0;       // 受信を取りこぼして、やり直した回数

    TPadHandler* m_pPadHandler = nullptr;
    void* m_pPadContext = nullptr;
    platform::BtPadState m_Pad[platform::BtHost::MAX_LINKS];
    platform::BtPadKind m_OutputKind[platform::BtHost::MAX_LINKS] = {}; // ライトバーの色などを、どの種類のパッドとして送ったか
    u32 m_LinkReadyAt[platform::BtHost::MAX_LINKS] = {}; // フィーチャーレポートを頼んだ時刻
    bool m_FeatureSent[platform::BtHost::MAX_LINKS] = {}; // フィーチャーレポート (全部入りに切り替えさせる) を頼んだ
    bool m_Ds5SetupSent[platform::BtHost::MAX_LINKS] = {}; // DualSense に、最初の青い点滅を消す指示を送った
    u8 m_Ds5Seq[platform::BtHost::MAX_LINKS] = {};       // DualSense の出力レポートの通し番号
    bool m_LinkUp[platform::BtHost::MAX_LINKS] = {}; // HID が開いている
    platform::BtAddr m_LinkAddr[platform::BtHost::MAX_LINKS];
    bool m_Pairing = false;
    bool m_PairWanted = false;
    bool m_PairStopping = false; // 探すのをやめるよう頼んだ (そのあとに届いた結果は使わない)
    bool m_HaveTarget = false;
    int m_PairLink = -1;
    int m_PairRounds = 0;
    int m_PairMaxRounds = 6;
    platform::BtInquiryResult m_Target;
};

// CKernel (main() のスタックに置かれる) を大きくしすぎないように
static_assert(sizeof(CBtPads) < 16 * 1024, "CBtPads is too large for the kernel stack");
