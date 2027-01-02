// ベアメタル版のネットワークの口 (X68000 の外側。pix68k.cfg / cmdline.txt の net=on のときだけ動かす)。
// SD カードを抜かずに、カーネルや設定を書き換え、ログと画面を見て、キーを打ち、再起動できるようにする。
//
//   TCP/IP   Circle の CNetSubSystem (DHCP か、net_ip= の固定の IP)。有線の Ethernet: Pi 3B+ は USB の LAN7800
//            (USB の装置を探し終えると Circle が見つける)、Pi 4 / Pi 400 は GENET、Pi 5 は RP1 の MACB
//            (CNetSubSystem が作る)。QEMU の raspi3b では -device usb-net
//   HTTP     ポート 80。1 つの接続で 1 つの要求 (応答は Connection: close)。接続は 1 つずつ順に受ける
//              GET  /files/<パス>        ファイルを読む (ディレクトリなら一覧)
//              PUT  /files/<パス>        ファイルを書き換える (POST も同じ。<パス>.part に書き終えてから置き換える。
//                                        platform/net_files.h)。X68000 が使っているディスクのイメージは断る (409)。
//                                        /pix68k の直下に置くときは、/pix68k がなければ作る (ほかのディレクトリは
//                                        作らず 404)
//              GET  /sha256/<パス>       ファイルの SHA-256 と大きさ (書いたファイルを確かめる。/files と同じトークン)
//              GET  /version             版、コミット、機種
//              POST /config/kernel       config.txt の kernel= の値だけを替える (platform/config_kernel.h)
//              GET  /log                 起動からのログ (最新 64KB。UART と同じ内容)
//              GET  /ts6bga.ppm         TS-6BGA の仮想VRAM (PPM)
//              GET  /screen2.ppm        第2 HDMI の選択中ソース (PPM)
//              GET  /screen.ppm          いま出している X68000 の画面 (PPM)
//              POST /reboot              ディスクと SRAM を書き戻してから再起動する
//              POST /reboot?profile=名前  起動の組み合わせ pix68k-<名前>.cfg で再起動する (空なら pix68k.cfg だけ)
//              POST /type                本体の文字列を X68000 のキーとして打つ (\n などのエスケープを使える)
//              POST /key?down=XX&mod=YY  USB のキー XX (16 進の usage) を押したままにする。mod は修飾キーのビット
//              POST /key?up=XX / /key?up キー XX を離す / すべて離す
//              POST /message?sec=N       本体の文字列を画面の左上に N 秒 (既定 10、0 なら消すまで) 重ねて出す。
//                                        本体が空なら消す (platform/osd_message.h)
//   syslog   syslog= の送り先に、UART と同じログを 1 行ずつ UDP で送る (CLogRing から読む。RFC 5424 の形)
//   VNC      vnc=on のとき 5900 番 (RFB 3.8、1 台まで)。画面を Raw で送り、キーとマウスを受ける (CVncTask、platform/vnc.h)。
//            net_token= があれば VNC の認証 (先頭 8 文字) を求め、通ればキーとマウスを受ける。なければ認証なしで、
//            キーとマウスは有線で net_allow= の送り元からだけ受ける (ほかは見るだけ)
//   RS-232C  rs232c=tcp:PORT のポートで待ち受け、X68000 の RS-232C (SCC のチャネル A) とバイトをやり取りする
//            (CSerialTask。つないでいる間は DCD と CTS を出す。net_allow= は見るが、トークンは見ない)
// 書く操作 (PUT、POST、DELETE) は、net_allow= の送り元か net_token= のトークン (X-Pix68k-Token か
// Authorization: Bearer) が要る (platform/net_config.h の checkNetAccess())。ファイルを読む (GET /files) のも、
// net_token= があればトークンが要る (トークンを書いた pix68k.cfg や cmdline.txt を読めないように)。
// どの操作も、net_allow= があればその送り元からだけ受ける。
//
// コア 0 だけで動かす。Circle の協調型のスケジューラ (CScheduler) を作り、主ループが Service() で Yield() したときだけ
// ネットワークのタスク (TCP/IP、DHCP、HTTP、syslog) が動く。SD カードの読み書きなど時間のかかる処理は、
// CHostNetEnv::netBeginHeavy() / netEndHeavy() で囲み、その間は合成するコアが画面を写す (フレームは飛ばさない)。
#pragma once

#include <circle/device.h>
#include <circle/koptions.h>
#include <circle/logger.h>
#include <circle/net/netsubsystem.h>
#include <circle/sched/scheduler.h>
#include <circle/string.h>
#include <circle/types.h>

#include "platform/mixer_web.h"
#include "platform/boot_profile.h"
#include "platform/net_files.h"
#include "platform/serial_ring.h"
#include "platform/settings.h"
#include "platform/wifi_state.h"

// RS-232C (rs232c=tcp:PORT) で X68000 と CSerialTask をつなぐリング。Circle は TCP の受信の窓を狭めない (読まなくても相手は
// 送り続ける) ので、X68000 が受信を止めている間のバイトを受信のリングにためる (64KB。あふれた分は捨てる)
using NetSerialLink = platform::RingSerialLinkT<65536, 4096>;

// ログを溜めるリング (最新 64KB)。CTeeDevice がすべてのログを書く (net=off でも溜める。軽い)
class CLogRing : public CDevice {
public:
    static constexpr unsigned SIZE = 64 * 1024;
    int Write(const void* buffer, size_t count) override;
    // 溜まっている分を古い順に out に写し、長さを返す (out は SIZE バイト)
    unsigned Snapshot(char* out);
    // pos (起動してから書いたバイト数で数えた位置) から max バイトまでを out に写し、長さを返す。pos は進める。
    // pos の分がもう上書きされていれば、残っているいちばん古いところから写し、lost に飛ばしたバイト数を足す
    unsigned ReadFrom(u64& pos, char* out, unsigned max, u64& lost);

private:
    char* const m_Buf = s_Buf; // CKernel は main() のスタックに置くので、バッファは .bss に置く
    static char s_Buf[SIZE];
    unsigned m_nHead = 0;   // 次に書く位置
    u64 m_nTotal = 0;       // 起動してから書いたバイト数
    bool m_bWrapped = false; // 一周した
};

// ネットワークの口から CKernel に頼むこと (コア 0 のタスクから呼ぶ)
class CHostNetEnv {
public:
    virtual ~CHostNetEnv() {}
    virtual const char* netDrive() = 0;                     // ファイルを読み書きするドライブ ("SD:" など)。なければ nullptr
    // paths (ドライブの中のパス) のどれかが、X68000 が使っているイメージ (か、その置き換えに使う名前) と同じファイルか。
    // SD カードを読めず決められなければ UNKNOWN
    virtual platform::ImageCheck netImageInUse(const char* const* paths, int count) = 0;
    // path (ドライブの中のパス) を消してよいか (bytes が負)、bytes バイト (0 でもよい) のファイルを書いてよいか。
    // boot ドライブが USB メモリのときは、/pix68k の下だけで、空きが残るときだけ。だめなら why に理由を入れる。
    // bytes が 0 以上で true を返したら、使う大きさ (クラスタに切り上げ、ディレクトリが伸びる分を足す) を書く予定として
    // 覚える (ほかの保存が空きを使い切らないように)。呼んだ側は platform::UploadPlan(bytes, netClusterBytes()) で残りを
    // 数え、書いて減った分と、やめたときの残りを netWriteDone() で返す
    virtual bool netCanWrite(const char* path, long long bytes, const char*& why) = 0;
    virtual void netWriteDone(unsigned long long bytes) = 0;
    virtual unsigned long long netClusterBytes() = 0;       // 上の計算に使うクラスタの大きさ (制限がなければ 1)
    // Wi-Fi の設定のファイル (パスワードがある) か。読む、書くのを断る (platform/wifi_config.h)
    virtual platform::ImageCheck netSecretFile(const char* path) = 0;
    virtual bool netBusy() = 0;                             // 書き換えを断る (設定メニューを開いている)
    virtual void netBeginHeavy() = 0;                       // SD カードの読み書きの前 (画面を合成するコアに任せる)
    virtual void netEndHeavy() = 0;                         // その後
    virtual void netIdleUntil(u64 deadline) = 0;            // 時刻 deadline (CTimer::GetClockTicks64()) まで眠る
    virtual void netSpinUs(unsigned us) = 0;                // us マイクロ秒、空回りで待つ (待った時間として数える。#239)
    // withMenu: 設定メニューを開いていれば、メニューを重ねた画面を写す (メニューには SSID が出るので、トークンを
    // 確かめた要求だけ。#449)
    // メニューを重ねた画面 (withMenu) を写すのに要るバイト数 (hdmi_mode= の画面は大きい)
    virtual unsigned netMenuScreenBytes() { return 2048u * 1024u * 3u; }
    virtual bool netSnapshotScreen(u8* rgb, unsigned capacity, int& width, int& height, bool withMenu = false) = 0;
    virtual bool netSnapshotTs6bga(u8* rgb, unsigned capacity, int& width, int& height, bool output) = 0;
    // ドライブ drive に、実物のフロッピーディスクドライブ (USB-FDD) から読んだディスクが入っていれば、そのイメージを
    // buf に写して大きさを返す (GET /fd0.xdf、/fd1.xdf。#287)。入っていない、capacity が足りないなら 0。
    // buf が nullptr なら、写さずに大きさだけを返す (HEAD)
    virtual unsigned netFloppyImage(int drive, u8* buf, unsigned capacity) = 0;
    // FUK のディスクの読み出し (#381)。頼むだけで、読むのは主ループ (X68000 を止めて)
    enum class FukReadReply { STARTED, NO_FUK, BUSY, NO_MEMORY };
    // id は読み出しの番号 (頼むたびに変わる)。ほかの人が頼んだ読み出しと取り違えないように使う
    virtual FukReadReply netFukRead(int drive, unsigned& id) = 0;
    virtual unsigned netFukId() = 0;                        // 最後に頼まれた読み出しの番号 (まだなければ 0)
    virtual void netFukCancel() = 0;
    virtual void netFukStatus(CString& out) = 0;            // 名前=値 を 1 行ずつ
    // 読み終えたイメージ。なければ nullptr。次に netFukRead() を頼むまで変わらない
    virtual const u8* netFukImage(unsigned& bytes) = 0;
    // bytes バイトのバッファを確保してよいか (ヒープの空きを見る)
    virtual bool netCanAllocate(unsigned bytes) = 0;
    virtual void netRequestReboot() = 0;                    // 少し後に再起動する (応答を送り終えるため)
    // Pi だけで更新する機能 (#438): SD カードに書くのに要るもの (ドライブ、機種、動いている版) を env に入れる。更新できなければ
    // 理由を返す (できるなら nullptr)。書き終えたら netUpdateWritten() を呼ぶ。tryboot が true なら、次の再起動を tryboot にする
    // (ファームウェアが、次の 1 回だけ config.txt の代わりに tryboot.txt で起動する。頼むのは再起動の直前)
    virtual const char* netUpdateEnv(struct OtaWriteEnv& env) = 0;
    virtual void netUpdateWritten(bool tryboot) = 0;
    // 次の再起動で使う起動の組み合わせ (POST /reboot?profile=。空なら pix68k.cfg だけ)。名前とファイルを確かめ、
    // profile.sel に書く。nullptr なら前に頼まれたものを取り消す
    virtual platform::ProfileRequest netBootProfile(const char* name) = 0;
    virtual bool netKeyReport(u8 modifiers, const u8 keys[6]) = 0; // USB キーボードのレポートと同じ経路で送る
    // VNC のサーバ (vnc=on。#499)。キーは /key と別の枠 (仮想キーボード) で送る。マウスは移動量と
    // ボタン (bit0 左、bit1 右、bit2 中)。X68000 が動いていない、設定メニューを開いているなら false
    virtual bool netVncKeys(u8 modifiers, const u8 keys[6]) = 0;
    virtual bool netVncMouse(int dx, int dy, u8 buttons) = 0;
    // X68000 のマウスの様子 (Emulator::mouseFeedback()。VNC のマウスを 1 パケットずつ送るため。#501)。
    // X68000 が動いていなければ false
    virtual bool netMouseFeedback(u16& queued, u16& dispatched, bool& sent, bool& pending, s16& iocsX, s16& iocsY) = 0;
    // VNC のマウスを今 X68000 に送れるか (設定メニューを開いている間と FUK の読み出しの間は送らない。#501)
    virtual bool netVncMouseAccepts() = 0;
    // X68000 の画面の大きさ (Emulator::screenSize())。VNC のマウスの端の判定に使う (#501)
    virtual bool netScreenSize(int& width, int& height) = 0;
    // 次に合成し終えた X68000 の画面を dst (capacity 画素、XRGB8888、1 行 width 画素) に写すよう頼む
    // (Emulator::requestCapture())。写し終えたら netCaptureTake() が大きさを返す (入らなければ 0 × 0)
    virtual bool netCaptureRequest(uint32_t* dst, unsigned capacity) = 0;
    virtual bool netCaptureTake(int& width, int& height) = 0;
    virtual unsigned netLog(char* out) = 0;                 // CLogRing::Snapshot()
    virtual unsigned netLogRead(u64& pos, char* out, unsigned max, u64& lost) = 0; // CLogRing::ReadFrom()
    virtual void netThermal(CString& out) = 0;              // 温度、クロック、ファン (名前=値 を 1 行ずつ)
    virtual void netVersion(CString& out) = 0;              // 版、コミット、機種など (名前=値 を 1 行ずつ)
    // config.txt で、この機種に当てはまる機種の見出し ("pi4"、"pi400" など。nullptr で終わる)。分からない機種なら nullptr
    virtual const char* const* netConfigSections() = 0;
    // RS-232C の相手のリング (rs232c=tcp:PORT のとき、X68000 を動かす前に作ってつないだもの)。なければ nullptr
    virtual NetSerialLink* netSerialLink() = 0;
    // 画面の左上に text (エスケープを戻した UTF-8、n バイト) を sec 秒 (0 なら消すまで) 出す。n が 0 なら消す
    // (platform/osd_message.h)。メモリを確保できなければ false
    virtual bool netMessage(const char* text, unsigned n, unsigned sec) = 0;
    // 音を鳴らしたまま変えるミキサー (platform/mixer_web.h。#364)。X68000 がまだ動いていなければ false
    virtual bool netMixerJson(char* out, unsigned size) = 0;
    virtual bool netMixerSet(int group, int dB) = 0;
    virtual const char* netOutputSet(const platform::MixerWebRequest& r) = 0; // 出力先の音量。できれば nullptr、できなければ理由 (503)
    virtual platform::WebSave* netMixerSave() = 0; // 主ループへの保存の頼み
};

#ifdef PIX68K_WIFI
class CBcm4343Device;
class CWPASupplicant;
#endif
class CHttpTask;
class CSysLogTask;
class CSerialTask;
class CMdnsTask;
class CVncTask;

class CHostNet {
public:
    CHostNet(CLogger& logger, CHostNetEnv& env) : m_Logger(logger), m_Env(env) {}
    ~CHostNet();

    // pix68k.cfg の設定と cmdline.txt (こちらが勝つ) から決める。net=on なら true
    bool Configure(const platform::Settings& s, CKernelOptions& options);
    // スケジューラと TCP/IP を作る (待たない。DHCP はあとで Service() の中で進む)。Pi 4 / Pi 5 では Ethernet の
    // コントローラを初期化する (時間がかかるので、呼ぶ側で合成するコアに画面を任せる)
    bool Start();
    // コア 0 の主ループから呼ぶ。ネットワークのタスクを動かす (waitUs の間、Yield() を繰り返す。0 なら 1 回)
    void Service(unsigned waitUs);
    // いまの IP アドレス (192.168.1.27 なら 0xc0a8011b)。リンクが切れているか、DHCP の答えを待っているときは 0
    // (画面の隅の数字に出す。コア 0 から呼ぶ。ネットワークのタスクと同じコアなので、読む間に書き換わらない)
    u32 IPv4() const;
    // TCP/IP を使えるとき (IPv4() が 0 でないとき) だけ、Circle の TCP/IP。Pi から外へつなぐ処理 (ota_net.h) に渡す
    CNetSubSystem* Net() const { return IPv4() != 0 ? m_pNet : nullptr; }

    // 設定メニューの Wi-Fi のページ (#449。platform/menu_wifi.h)。どれもコア 0 の主ループから呼ぶ。
    // Wi-Fi を入れていないカーネルでは、Wi-Fi は動いていないと答える
    void GetWifiState(platform::WifiState& s) const;
    int WifiScanResults(platform::WifiScanEntry* out, int max) const;
    bool WifiScan();
    // wifi.cfg を読み直してつなぎ直すよう頼む。つながったら DHCP を取り直す (固定の IP なら取り直さない)
    bool WifiReconnect();
    // Wi-Fi のページを開いている間は、有線に切り替えない (閉じたら、そこから 60 秒待つ)
    void WifiHold(bool hold);

private:
    void CheckRunning();
    bool StartWifi();

    CLogger& m_Logger;
    CHostNetEnv& m_Env;
    CScheduler* m_pScheduler = nullptr;
    CNetSubSystem* m_pNet = nullptr;
    CSysLogTask* m_pSysLog = nullptr;
    CHttpTask* m_pHttp = nullptr;
    CSerialTask* m_pSerial = nullptr;
    NetSerialLink* m_pSerialLink = nullptr; // RS-232C (rs232c=tcp:PORT のとき)
    u16 m_SerialPort = 0;
    bool m_bRunning = false;
    u64 m_StartTicks = 0;
    bool m_bWaitLogged = false;
#ifdef PIX68K_WIFI
    CBcm4343Device* m_pWlan = nullptr;
    CWPASupplicant* m_pWpa = nullptr;
    u64 m_NextEthernetCheck = 0;
#endif
    void ServiceWifiReconnect();
    void ServiceWifiDiag();
    void LogWifiRadio();
    unsigned m_WifiDiag = 0;           // 試験用の pix68k_wifi_diag= (秒。0 はなし、59 までは走査しない)
    u64 m_NextWifiTx = 0, m_NextWifiScan = 0;
    unsigned m_WifiRadioSeq = 0;       // 電波の様子を最後にログに出したときの connected_seq
    unsigned m_WifiMeasureSeq = 0;     // 測る走査を頼んだときの scan_seq
    bool m_bWifiMeasuring = false;
    bool m_bWifi = false;       // wifi=on
    bool m_bWifiActive = false; // Wi-Fi を使っている (有線に切り替えたら false)
    // Wi-Fi を使っていない理由 (設定メニューに出す)
    enum class WifiWhy : u8 { OFF, CMDLINE_OFF, NO_TOKEN, NO_DRIVE, CHIP, FALLBACK, NOT_BUILT };
    WifiWhy m_WifiWhy = WifiWhy::OFF;
    bool m_bWifiHold = false;          // 設定メニューの Wi-Fi のページを開いている
    bool m_bWifiReconnecting = false;  // つなぎ直しを頼んだ (つながったら DHCP を取り直す)
    unsigned m_WifiConnectedSeq = 0;   // 頼んだときの pix68k_wpa_snapshot::connected_seq
    unsigned m_WifiReloadSeq = 0;      // 頼んだときの pix68k_wpa_snapshot::reload_seq
    // 決めた設定
    bool m_bDhcp = true;
    u8 m_Ip[4] = {}, m_Mask[4] = {}, m_Gw[4] = {}, m_Dns[4] = {};
    bool m_bGw = false, m_bDns = false;
    char m_Name[64] = "pix68k";
    char m_Allow[platform::Settings::PATH_SIZE] = {};
    char m_Token[platform::Settings::PATH_SIZE] = {};
    bool m_bSysLog = false;
    u8 m_SysLogIp[4] = {};
    u16 m_SysLogPort = 514;
    bool m_bMdns = false;          // mdns=on (#421)
    CMdnsTask* m_pMdns = nullptr;
    bool m_bVnc = false;           // vnc=on (#499)
    CVncTask* m_pVnc = nullptr;
};
