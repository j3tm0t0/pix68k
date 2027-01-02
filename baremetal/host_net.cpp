// ベアメタル版のネットワークの口 (説明は host_net.h)
#include "host_net.h"

#ifdef PIX68K_WIFI
#include <wlan/bcm4343.h>
#include <wlan/hostap/wpa_supplicant/wpasupplicant.h>
#endif
#include <circle/bcmrandom.h>
#include <circle/net/error.h>
#include <circle/net/in.h>
#include <circle/net/ipaddress.h>
#include <circle/net/socket.h>
#include <circle/sched/task.h>
#include <circle/string.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <circle/sysconfig.h>
#include <fatfs/ff.h>

// PutFile() は、使っているイメージとの重なりを最後に見てから入れ替え終わるまで、主ループに戻らない (Yield() しない)
// ことを前提にしている。NO_BUSY_WAIT を定義すると、SD カードと NVMe のドライバが待つ間に譲るようになり、その間に
// 設定メニューがイメージをつなぎ替えられてしまう
#ifdef NO_BUSY_WAIT
#error "host_net.cpp assumes the SD card and NVMe drivers do not yield (NO_BUSY_WAIT must not be defined)"
#endif
// Pi 3 / Zero 2 W の Wi-Fi (#425) は EMMC (Arasan) を使う。SD カードは SDHOST で読む (Circle の sysconfig.h の既定)。
// NO_SDHOST や REALTIME で SD カードも EMMC に移ると、2 つのドライバが同じコントローラを取り合う
#if defined(PIX68K_WIFI) && RASPPI <= 3 && !defined(USE_SDHOST)
#error "PIX68K_WIFI on the Pi 3 needs USE_SDHOST (the Wi-Fi uses the EMMC controller)"
#endif

#include "platform/buffer_spread.h"
#include "platform/wifi_cfg_edit.h"
#include "platform/wifi_psk.h"
#include "platform/wifi_config.h"
#ifdef PIX68K_WIFI
#include "platform/wifi_channel.h"
#include "platform/wifi_wpa.h"
#endif
#include "platform/key_type.h"
#include "platform/net_config.h"
#include "platform/boot_drive.h"
#include "config_switch.h"
#include "platform/config_kernel.h"
#include "platform/net_files.h"
#include "platform/osd_message.h"
#include "platform/floppy_image_save.h"
#include "platform/net_http.h"
#include "platform/serial_ring.h"
#include "platform/sha256.h"
#include "platform/mdns.h"
#include "platform/vnc.h"
#include "mdns_task.h"
#ifdef PIX68K_OTA
#include "ota_net.h"
#endif

static const char FromNet[] = "net";
static const char FromHttp[] = "httpd";
static const char FromRs232c[] = "rs232c";
static const char FromVnc[] = "vnc";

// ---- ログのリング ----

char CLogRing::s_Buf[CLogRing::SIZE];

int CLogRing::Write(const void* buffer, size_t count) {
    // ログはコア 0 のタスクと割り込みから書く (コア 1〜3 は書かない)。割り込みを止めて、書く位置を進める
    const char* p = (const char*)buffer;
    EnterCritical();
    for (size_t i = 0; i < count; i++) {
        if (p[i] == '\r') continue;
        m_Buf[m_nHead] = p[i];
        m_nTotal++;
        if (++m_nHead == SIZE) {
            m_nHead = 0;
            m_bWrapped = true;
        }
    }
    LeaveCritical();
    return (int)count;
}

unsigned CLogRing::Snapshot(char* out) {
    EnterCritical();
    unsigned n = 0;
    if (m_bWrapped) {
        memcpy(out, m_Buf + m_nHead, SIZE - m_nHead);
        n = SIZE - m_nHead;
    }
    memcpy(out + n, m_Buf, m_nHead);
    n += m_nHead;
    LeaveCritical();
    return n;
}

unsigned CLogRing::ReadFrom(u64& pos, char* out, unsigned max, u64& lost) {
    EnterCritical();
    if (pos > m_nTotal) pos = m_nTotal;
    if (m_nTotal - pos > SIZE) {
        lost += m_nTotal - SIZE - pos;
        pos = m_nTotal - SIZE;
    }
    u64 avail = m_nTotal - pos;
    const unsigned n = avail < max ? (unsigned)avail : max;
    // m_nHead は m_nTotal % SIZE と同じ
    unsigned at = (unsigned)(pos % SIZE);
    for (unsigned i = 0; i < n; i++) {
        out[i] = m_Buf[at];
        if (++at == SIZE) at = 0;
    }
    pos += n;
    LeaveCritical();
    return n;
}

// ---- syslog ----

// CLogRing に溜まったログ (UART と同じ行) を、1 行ずつ UDP の syslog (RFC 5424) で送る。初めは Circle の CSysLogDaemon
// (CLogger のイベントを送る) を使ったが、実機 (Pi 3B+) で何も届かなかった (原因は分かっていない)。送った数と失敗した数を
// GET / に出し、送れなければログに出す
class CSysLogTask : public CTask {
public:
    CSysLogTask(CNetSubSystem* net, CLogger& logger, CHostNetEnv& env, const u8 ip[4], u16 port, const char* host)
        : m_pNet(net), m_Logger(logger), m_Env(env), m_Port(port), m_Host(host) {
        memcpy(m_Ip, ip, 4);
        SetName("syslog");
    }
    void Run() override;
    unsigned sent() const { return m_nSent; }
    unsigned failed() const { return m_nFailed; }
    unsigned unreachable() const { return m_nUnreachable; }
    u64 lost() const { return m_nLost; }

private:
    void SendLine(CSocket& s, const char* line, unsigned len);
    CNetSubSystem* m_pNet;
    CLogger& m_Logger;
    CHostNetEnv& m_Env;
    u8 m_Ip[4];
    u16 m_Port;
    const char* m_Host;
    u64 m_Pos = 0;
    u64 m_nLost = 0;
    unsigned m_nSent = 0, m_nFailed = 0;
    unsigned m_nUnreachable = 0; // 送り先から ICMP の到達不能が返った回数 (送り直した)
    int m_LastError = 0;
    static constexpr unsigned MAX_LINE = 1024;
    char m_Line[MAX_LINE];
    unsigned m_nLine = 0;
    char m_Chunk[2048];
    char m_Msg[MAX_LINE + 128];
};

void CSysLogTask::SendLine(CSocket& s, const char* line, unsigned len) {
    // <13> = facility user (1) × 8 + severity notice (5)。時刻は持たないので "-"
    CString head;
    head.Format("<13>1 - %s pix68k - - - ", m_Host);
    const unsigned h = head.GetLength() < 128 ? head.GetLength() : 128;
    memcpy(m_Msg, (const char*)head, h);
    if (len > sizeof m_Msg - h) len = sizeof m_Msg - h;
    memcpy(m_Msg + h, line, len);
    int r = s.Send(m_Msg, h + len, MSG_DONTWAIT);
    // 送り先が ICMP の到達不能 (受け手の syslogd が動いていないなど) を返すと、Circle の UDP は次の Send() で 1 回だけ
    // そのエラーを返し、その行を送らない。エラーは返したときに消えるので、もう一度送る
    if (r == -NET_ERROR_DESTINATION_UNREACHABLE || r == -NET_ERROR_PROTOCOL_ERROR) {
        m_nUnreachable++;
        r = s.Send(m_Msg, h + len, MSG_DONTWAIT);
    }
    if (r == (int)(h + len)) {
        if (m_nSent++ == 0)
            m_Logger.Write("net", LogNotice, "syslog: sending to %u.%u.%u.%u:%u", m_Ip[0], m_Ip[1], m_Ip[2], m_Ip[3],
                           m_Port);
        return;
    }
    // 失敗は、エラーの値が変わったときだけログに出す (出した行も送るので、毎回は出さない)
    m_nFailed++;
    if (r != m_LastError) {
        m_LastError = r;
        m_Logger.Write("net", LogWarning, "syslog: cannot send (%d)", r);
    }
}

void CSysLogTask::Run() {
    CSocket s(m_pNet, IPPROTO_UDP);
    const int rc = s.Connect(CIPAddress(m_Ip), m_Port);
    if (rc < 0) {
        m_Logger.Write("net", LogError, "syslog: cannot open a UDP socket (%d)", rc);
        return;
    }
    for (;;) {
        // 1 回に送るのは 2KB 分まで (ほかのタスクを待たせない)
        const unsigned n = m_Env.netLogRead(m_Pos, m_Chunk, sizeof m_Chunk, m_nLost);
        for (unsigned i = 0; i < n; i++) {
            const char c = m_Chunk[i];
            if (c == '\n') {
                if (m_nLine != 0) SendLine(s, m_Line, m_nLine);
                m_nLine = 0;
            } else if (m_nLine < MAX_LINE) {
                m_Line[m_nLine++] = c;
            }
        }
        if (n < sizeof m_Chunk) CScheduler::Get()->MsSleep(100);
        else CScheduler::Get()->Yield();
    }
}

// ---- RS-232C (SCC のチャネル A) の TCP ----
// rs232c=tcp:PORT のポートで待ち受け、つないできた相手 1 つとバイトをそのままやり取りする。X68000 (コア 1) とは
// NetSerialLink で受け渡す。つないでいる間は DCD と CTS を出す。相手を切るまで次の接続は受けない
// (Circle の待ち受けのキューで待つ)。net_allow= があれば、その送り元からだけ受ける (トークンは見ない)

class CSerialTask : public CTask {
public:
    CSerialTask(CNetSubSystem* net, CLogger& logger, NetSerialLink* link, u16 port, const char* allow)
        : m_pNet(net), m_Logger(logger), m_pLink(link), m_Port(port), m_Allow(allow) {
        SetName(FromRs232c);
    }
    void Run() override;

private:
    void Serve(CSocket* c);
    CNetSubSystem* m_pNet;
    CLogger& m_Logger;
    NetSerialLink* m_pLink;
    u16 m_Port;
    const char* m_Allow;
    // Circle の CSocket::Receive() は届いた 1 つの区切り (セグメント) を渡し、渡す場所が短いと残りを捨てる。
    // セグメントは 1 フレームに収まるので、FRAME_BUFFER_SIZE 以上の場所で受け取る
    u8 m_Rx[FRAME_BUFFER_SIZE];
    u8 m_Tx[1024];
};

void CSerialTask::Run() {
    CSocket listener(m_pNet, IPPROTO_TCP);
    if (listener.Bind(m_Port) < 0 || listener.Listen(1) < 0) {
        m_Logger.Write(FromRs232c, LogError, "cannot listen on port %u", m_Port);
        return;
    }
    m_Logger.Write(FromRs232c, LogNotice, "listening on port %u (RS-232C)", m_Port);
    for (;;) {
        CIPAddress from;
        u16 port = 0;
        CSocket* c = listener.Accept(&from, &port);
        if (c == nullptr) {
            CScheduler::Get()->MsSleep(100);
            continue;
        }
        u8 ip[4];
        from.CopyTo(ip);
        if (m_Allow[0] != 0 && !platform::allowListHas(m_Allow, ip)) {
            m_Logger.Write(FromRs232c, LogWarning, "refused %u.%u.%u.%u (not in net_allow=)", ip[0], ip[1], ip[2], ip[3]);
            delete c;
            continue;
        }
        m_Logger.Write(FromRs232c, LogNotice, "connected from %u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
        Serve(c);
        delete c;
        m_Logger.Write(FromRs232c, LogNotice, "disconnected");
    }
}

void CSerialTask::Serve(CSocket* c) {
    // つながる前に X68000 が送ったバイトは捨てる (相手のいない線に送ったのと同じ)
    while (m_pLink->popTx() >= 0) {
    }
    // 前の相手から届いて、まだ X68000 が読んでいないバイトも捨てる (次の相手のバイトと混ぜない)。
    // 切れたときではなく今捨てるのは、送ってすぐ閉じる相手の最後まで X68000 に渡すため
    m_pLink->dropRx();
    m_pLink->setCarrier(true);
    unsigned dropped = 0;
    for (;;) {
        bool busy = false;
        // 受け取る: リングの空きに関係なく読む。Circle は TCP の受信の窓を狭めないので、読まずにいても相手は待たず、
        // Circle の受信のキューが伸び続ける。また、キューを空にしないと、相手が切れたこと (CLOSE_WAIT) が
        // Receive() の負の値で分からない (GetStatus() の bConnected は CLOSE_WAIT でも 1)。
        // リングに入らない分は捨てる。X68000 が受信を止めているときだけでなく、RTS が上がっていても、X68000 は
        // ボーレートの速さでしか読まないので、相手が一度に 64KB を超えて送れば超えた分を捨てる (docs/expansion.md の RS-232C の節。
        // 相手はボーレートより速く送らないか、一度に 64KB までにする)
        const int n = platform::pumpRx(*m_pLink, m_Rx, sizeof m_Rx,
                                       [c](u8* buf, unsigned size) { return c->Receive(buf, size, MSG_DONTWAIT); }, dropped);
        if (n < 0) break;
        busy = n > 0;
        // 送る: Circle の送信待ちが上限 (TCP_CONFIG_TX_THRESHOLD) より少ないときだけ。MSG_DONTWAIT の Send() は
        // 上限を見ずに積むので、相手が読まないと送信待ちが際限なく増える (上限の判定は積む前なので、上限を最大で
        // m_Tx の 1024 バイト弱超える)。送れない間は送信のリング (4KB) にためて、満ちたら X68000 の送ったバイトを捨てる
        const CSocket::TStatus st = c->GetStatus();
        if (!st.bConnected) break;
        const int w = platform::pumpTx(*m_pLink, m_Tx, sizeof m_Tx, st.bTxReady,
                                       [c](u8* buf, unsigned len) { return c->Send(buf, len, MSG_DONTWAIT); });
        if (w < 0) break;
        busy = busy || w > 0;
        // 9600bps で 1 バイトは約 1ms。届いたものがあれば続けて見る
        if (busy) CScheduler::Get()->Yield();
        else CScheduler::Get()->MsSleep(1);
    }
    if (dropped) m_Logger.Write(FromRs232c, LogWarning, "dropped %u received bytes (the X68000 was not reading)", dropped);
    m_pLink->setCarrier(false);
}

// ---- VNC (#499) ----
// vnc=on のとき 5900 番で待ち受け、1 台の VNC のクライアントに X68000 の画面を送り、キーとマウスを受ける
// (RFB 3.8。手順、認証と画面の差分は platform/vnc.h)。画面は合成するコアに写してもらい
// (Emulator::requestCapture())、前に送った画面と比べて変わった矩形だけを Raw で送る。送るのは相手が頼んだとき
// (FramebufferUpdateRequest) だけで、画面を写す間隔は kVncFrameMs 以上空ける (X68000 の描画は飛ばさない。送るのを間引くだけ)。
// 送るのは Circle の送信待ちが上限より少ないときだけ (MSG_DONTWAIT の Send() は上限を見ずに積むので)。送り終えるまで
// 次の画面は写さないので、遅い相手には間隔が延びる。送る間も受信は読み続ける (キーが遅れないように)。
// net_token= があれば VNC の認証 (パスワードはトークンの先頭 8 文字) を求め、通ればキーとマウスを受ける。
// net_token= がなければ認証なしで画面を見せ、キーとマウスは有線でつないでいて送り元が net_allow= の中にあるときだけ受ける
// (Wi-Fi ではアドレスだけで入力を許さない)。net_allow= があれば、ほかの送り元からはつながない。
// 相手を切るまで次の接続は受けない。認証に失敗したら、次の接続を受けるまで kAuthFailDelayMs 待つ

class CVncTask : public CTask {
public:
    CVncTask(CNetSubSystem* net, CLogger& logger, CHostNetEnv& env, const char* allow, const char* token,
             const char* name, const bool& wifi)
        : m_pNet(net), m_Logger(logger), m_Env(env), m_Allow(allow), m_Token(token), m_Name(name), m_rWifi(wifi) {
        SetName(FromVnc);
    }
    void Run() override;

    // platform::vnc::Server の Sink
    void onPixelFormat(const platform::vnc::PixelFormat& f) {
        m_NewFormat = f;
        m_bNewFormat = true;
        m_nFormats++;
    }
    void onEncodings(bool desktopSize) { m_bDesktopSize = desktopSize; }
    void onUpdateRequest(bool incremental, u16 x, u16 y, u16 w, u16 h) {
        m_bRequested = true;
        m_nRequests++;
        m_Region.add(x, y, w, h);
        if (!incremental) m_bFull = true;
    }
    void onKey(bool down, u32 keysym);
    void onPointer(u8 mask, u16 x, u16 y);

private:
    static constexpr unsigned kMaxPixels = 1024u * 1024u; // x68k::Renderer::MAX_WIDTH × MAX_HEIGHT
    static constexpr unsigned kMaxRects = 2048;
    static constexpr unsigned kVncFrameMs = 50;           // 送る間隔の下限 (20fps)
    static constexpr unsigned kHeartbeatMs = 5000;        // 頼まれたままこの間隔で何も送っていなければ送る (相手が消えたのを知る)
    static constexpr unsigned kAuthFailDelayMs = 3000;    // 認証に失敗したあと、次の接続を受けるまで待つ
    static constexpr unsigned kHandshakeMs = 10000;       // つないでから手順を終えるまでの上限
    static constexpr unsigned kIdleMs = 60000;            // 画面を頼まず何も送ってこない相手を切るまで
    bool Allocate();
    // 切れたら戻る。認証に失敗したら false
    bool Serve(CSocket* c, bool addressInput);
    void ReleaseInput();
    void PumpPointer(); // ためたポインタのイベントを、X68000 のマウスに 1 パケットずつ送る (#501)
    void SyncPointerSize(); // X68000 の画面の大きさをポインタに知らせる

    CNetSubSystem* m_pNet;
    CLogger& m_Logger;
    CHostNetEnv& m_Env;
    const char* m_Allow;
    const char* m_Token;
    const char* m_Name;
    const bool& m_rWifi; // Wi-Fi を使っている (CHostNet::m_bWifiActive)
    u8 m_Rx[FRAME_BUFFER_SIZE];
    u8 m_Tx[16384];
    uint32_t* m_pFrame = nullptr;  // 写した X68000 の画面 (kMaxPixels。初めてつながったときに確保し、使い回す)
    uint32_t* m_pShadow = nullptr; // 相手が持っている画面 (kMaxPixels)
    platform::vnc::Rect m_Rects[kMaxRects];
    platform::vnc::PixelConverter m_Conv;
    platform::vnc::UpdateWriter m_Writer;
    platform::vnc::KeyState m_Keys;
    platform::vnc::PointerPacer m_Pointer;
    int m_Width = 768, m_Height = 512; // 相手の画面の大きさ (ポインタの座標の範囲)
    int m_ScreenW = 0, m_ScreenH = 0;  // X68000 の画面の大きさ (分からなければ 0)
    platform::vnc::PixelFormat m_NewFormat;
    bool m_bNewFormat = false, m_bDesktopSize = false, m_bRequested = false, m_bFull = false;
    platform::vnc::Region m_Region; // まだ送っていない頼み (FramebufferUpdateRequest) の範囲を合わせたもの
    bool m_bInput = false;
    unsigned m_nRequests = 0, m_nFormats = 0; // 10 秒ごとのログ用 (受けた FramebufferUpdateRequest と SetPixelFormat)
};

bool CVncTask::Allocate() {
    if (m_pFrame != nullptr) return true;
    const unsigned bytes = kMaxPixels * 4;
    // Circle の new は足りないと全体を止めるので、空きを確かめてから取る (2 つ分)
    if (!m_Env.netCanAllocate(bytes * 2 + bytes / 2)) return false;
    m_pFrame = new uint32_t[kMaxPixels];
    // m_pFrame と比べるので、番地を離す (platform/buffer_spread.h、#713)。続けて確保すると、いつも遅い位置に入る
    uint32_t* const block = new uint32_t[kMaxPixels + platform::BUFFER_SPREAD / 4];
    const uintptr_t frame = (uintptr_t)m_pFrame;
    if (block != nullptr) m_pShadow = block + platform::spreadShift((uintptr_t)block, &frame, 1) / 4;
    return m_pFrame != nullptr && m_pShadow != nullptr;
}

void CVncTask::Run() {
    CSocket listener(m_pNet, IPPROTO_TCP);
    if (listener.Bind(platform::vnc::PORT) < 0 || listener.Listen(1) < 0) {
        m_Logger.Write(FromVnc, LogError, "cannot listen on port %u", platform::vnc::PORT);
        return;
    }
    m_Logger.Write(FromVnc, LogNotice, "listening on port %u (%s)", platform::vnc::PORT,
                   m_Token[0] != 0  ? "VNC password: the first 8 characters of net_token="
                   : m_Allow[0] != 0 ? "no password; keys and mouse only from net_allow= over the Ethernet"
                                     : "no password, view only: set net_token= for keys and mouse");
    for (;;) {
        CIPAddress from;
        u16 port = 0;
        CSocket* c = listener.Accept(&from, &port);
        if (c == nullptr) {
            CScheduler::Get()->MsSleep(100);
            continue;
        }
        u8 ip[4];
        from.CopyTo(ip);
        if (m_Allow[0] != 0 && !platform::allowListHas(m_Allow, ip)) {
            m_Logger.Write(FromVnc, LogWarning, "refused %u.%u.%u.%u (not in net_allow=)", ip[0], ip[1], ip[2], ip[3]);
            delete c;
            continue;
        }
        if (!Allocate()) {
            m_Logger.Write(FromVnc, LogWarning, "not enough memory for the screen buffers; refused %u.%u.%u.%u", ip[0],
                           ip[1], ip[2], ip[3]);
            delete c;
            continue;
        }
        m_Logger.Write(FromVnc, LogNotice, "connected from %u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
        const bool ok = Serve(c, m_Allow[0] != 0);
        delete c;
        ReleaseInput();
        if (!ok) {
            m_Logger.Write(FromVnc, LogWarning, "authentication failed from %u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
            CScheduler::Get()->MsSleep(kAuthFailDelayMs);
        }
    }
}

void CVncTask::onKey(bool down, u32 keysym) {
    if (!m_bInput || !m_Keys.event(down, keysym)) return;
    u8 mods = 0, keys[6];
    m_Keys.report(mods, keys);
    m_Env.netVncKeys(mods, keys);
}

void CVncTask::onPointer(u8 mask, u16 x, u16 y) {
    if (!m_bInput) return;
    SyncPointerSize();
    // X68000 が入力を受けない間は、最後のイベントだけを覚えておく (その間のクリックは捨てる)
    if (!m_Env.netVncMouseAccepts()) {
        m_Pointer.hold(mask, x, y, m_Width, m_Height);
        m_Pointer.releasedByHost(); // カーネルがボタンを離している (OpenMenu()、PauseForFukRead())
        return;
    }
    // 座標は相手の画面の大きさに収める (X68000 の画面の大きさは SyncPointerSize() で知らせてある)
    m_Pointer.event(mask, x, y, m_Width, m_Height);
    PumpPointer();
}

// X68000 の画面の大きさが変わったら、すぐにポインタに知らせる (相手に画面を送るのを待たない。送るまでの間に
// 送ったマウスの移動も、新しい画面で数えるように)
void CVncTask::SyncPointerSize() {
    int w = 0, h = 0;
    if (!m_Env.netScreenSize(w, h) || (w == m_ScreenW && h == m_ScreenH)) return;
    m_ScreenW = w;
    m_ScreenH = h;
    m_Pointer.resize(w, h);
}

void CVncTask::PumpPointer() {
    if (!m_bInput) return;
    SyncPointerSize();
    // X68000 が入力を受けない間は送らない。その間はカーネルがボタンを離している (OpenMenu()、PauseForFukRead())
    if (!m_Env.netVncMouseAccepts()) {
        m_Pointer.releasedByHost();
        return;
    }
    m_Pointer.resume();
    platform::vnc::MouseFeedback fb;
    if (!m_Env.netMouseFeedback(fb.queued, fb.dispatched, fb.sent, fb.pending, fb.iocsX, fb.iocsY)) return;
    int dx = 0, dy = 0;
    u8 buttons = 0;
    if (!m_Pointer.next(fb, dx, dy, buttons)) return;
    // 送れなかった (設定メニューを開いている) ものは、次にまた送る
    if (!m_Env.netVncMouse(dx, dy, buttons)) return;
    m_Env.netMouseFeedback(fb.queued, fb.dispatched, fb.sent, fb.pending, fb.iocsX, fb.iocsY);
    m_Pointer.sent(fb);
}

// 押したままのキーとボタンを離す
void CVncTask::ReleaseInput() {
    m_Keys.releaseAll();
    const u8 none[6] = {};
    m_Env.netVncKeys(0, none); // FUK の読み出しの間も、VNC の枠は空にする (machine_run.cpp)
    // VNC から押したボタンが残っているときだけ離す (USB マウスと同じ m_Mouse なので、USB マウスのボタンを離さないように)
    if (m_bInput && m_Pointer.buttons() != 0) m_Env.netVncMouse(0, 0, 0);
    m_Pointer.reset();
    m_ScreenW = m_ScreenH = 0; // 次の PointerPacer にも X68000 の画面の大きさを知らせる
    m_bInput = false;
}

bool CVncTask::Serve(CSocket* c, bool addressInput) {
    using namespace platform::vnc;
    m_bInput = false; // 手順を終えてから決める
    m_Keys.releaseAll();
    m_Pointer.reset();
    m_ScreenW = m_ScreenH = 0; // 新しい PointerPacer に X68000 の画面の大きさを知らせ直す
    m_Conv.setup(PixelFormat());
    m_bNewFormat = m_bDesktopSize = m_bRequested = false;
    m_bFull = true;
    m_Region = Region();
    // ServerInit で送る大きさを決めるため、まず 1 枚写す (X68000 が止まっていれば 0.5 秒であきらめて 768 × 512)。
    // 前の接続が頼んだまま写し終えた古いフレームがあれば捨てる
    int fw = 0, fh = 0;
    m_Env.netCaptureTake(fw, fh);
    fw = fh = 0;
    bool asked = m_Env.netCaptureRequest(m_pFrame, kMaxPixels);
    for (int i = 0; asked && i < 50; i++) {
        if (m_Env.netCaptureTake(fw, fh)) {
            asked = false;
            break;
        }
        CScheduler::Get()->MsSleep(10);
    }
    int cw = fw > 0 ? fw : 768, ch = fh > 0 ? fh : 512;
    m_Width = cw;
    m_Height = ch;
    Canvas canvas{m_pFrame, fw, fh, cw, ch};
    memset(m_pShadow, 0, (size_t)cw * ch * 4); // 前の接続の画面を残さない (相手はまだ真っ黒な画面を持つことにする)
    Canvas shadow{m_pShadow, cw, ch, cw, ch};    // 相手が持っている画面 (写しが来ないときに全体の頼みに答える)
    const Canvas* sending = &canvas;
    // net_token= があれば VNC の認証。チャレンジは乱数の回路から取る
    u8 challenge[16] = {};
    if (m_Token[0] != 0) {
        CBcmRandomNumberGenerator rng;
        for (int i = 0; i < 16; i += 4) {
            const u32 r = rng.GetNumber() ^ (u32)CTimer::GetClockTicks64();
            memcpy(challenge + i, &r, 4);
        }
    }
    Server proto;
    proto.start((u16)cw, (u16)ch, m_Name, m_Token[0] != 0 ? m_Token : nullptr, challenge);
    bool decided = false;
    const u64 ms = CLOCKHZ / 1000;
    const u64 frameTicks = (u64)kVncFrameMs * ms;
    const u64 start = CTimer::GetClockTicks64();
    u64 nextFrame = 0, askedAt = 0, lastSent = start, lastRx = start, lastTx = start, statAt = start;
    unsigned updates = 0, rects = 0;
    u64 bytes = 0;
    unsigned nRects = 0;
    bool resized = false;
    // 送る矩形を決めて送り始める (相手の頼みを使う)
    auto beginUpdate = [&](const Canvas* from, u64 now) {
        sending = from;
        lastTx = now; // 受け取らない相手の期限は、送り始めてから数える
        m_Writer.begin(m_Rects, nRects, from, &m_Conv, false);
        m_bRequested = false;
        m_bFull = false;
        m_Region = Region();
        updates++;
        rects += nRects;
        lastSent = now;
    };
    for (;;) {
        bool busy = false;
        const u64 now = CTimer::GetClockTicks64();
        // 手順は 10 秒で終える (つないだまま黙っている相手に、1 台きりの枠を取らせない)。届いたものを読む前に見る
        if (!proto.ready() && now - start >= (u64)kHandshakeMs * ms) {
            m_Logger.Write(FromVnc, LogWarning, "closing: the handshake did not finish in %u s", kHandshakeMs / 1000);
            break;
        }
        const int n = c->Receive(m_Rx, sizeof m_Rx, MSG_DONTWAIT);
        if (n < 0) break;
        if (n > 0) {
            busy = true;
            lastRx = now;
            if (!proto.feed(m_Rx, (unsigned)n, *this)) {
                m_Logger.Write(FromVnc, LogWarning, "closing: %s", proto.reason() ? proto.reason() : "?");
                if (proto.outLen() != 0) c->Send(proto.out(), proto.outLen(), MSG_DONTWAIT);
                break;
            }
        }
        if (proto.outLen() != 0) {
            const int w = c->Send(proto.out(), proto.outLen(), MSG_DONTWAIT);
            if (w < 0) break;
            proto.consumed((unsigned)w);
        }
        const CSocket::TStatus st = c->GetStatus();
        if (!st.bConnected) break;
        if (proto.ready() && !decided) {
            // キーとマウスを受けるか: 認証を通ったか、トークンがなく有線で net_allow= の中から
            decided = true;
            lastSent = now; // 手順にかかった時間で、最初の頼みにすぐ知らせを送らない
            m_bInput = proto.authenticated() || (m_Token[0] == 0 && addressInput && !m_rWifi);
            if (!m_bInput) m_Logger.Write(FromVnc, LogNotice, "view only (keys and mouse are ignored)");
        }
        // 画面を頼まず、何も送ってこない相手は切る (頼んでいれば、下の 5 秒ごとの送信で TCP が相手を確かめる)。
        // 遅い相手は、送り終えた画面を受け取ってから次を頼むので、最後に送ってからも数える (#501)
        if (!m_bRequested && !m_Writer.active() && now - lastRx >= (u64)kIdleMs * ms &&
            now - lastTx >= (u64)kIdleMs * ms) {
            m_Logger.Write(FromVnc, LogWarning, "closing: nothing from the client in %u s", kIdleMs / 1000);
            break;
        }
        // 送っている途中で相手が受け取らなくなった (TCP の窓が閉じたまま) なら切る
        if (m_Writer.active() && !st.bTxReady && now - lastTx >= (u64)kIdleMs * ms) {
            m_Logger.Write(FromVnc, LogWarning, "closing: the client has not taken the screen in %u s", kIdleMs / 1000);
            break;
        }
        if (decided) PumpPointer();
        if (now - statAt >= 10 * (u64)CLOCKHZ) {
            // 送らなかった 10 秒も出す (画面が届かなくなったときに、頼まれていないのか、送れないのかを見分けるため。#501)
            if (updates != 0 || m_nRequests != 0 || m_bRequested || m_Writer.active())
                m_Logger.Write(FromVnc, LogNotice,
                               "%u updates, %u rectangles, %u KB in 10 s (%u requests, %u pixel formats; %s%s%s)",
                               updates, rects, (unsigned)(bytes / 1024), m_nRequests, m_nFormats,
                               m_Writer.active() ? "sending" : m_bRequested ? "requested" : "not requested",
                               m_Writer.active() && !st.bTxReady ? ", tx full" : "", asked ? ", capturing" : "");
            updates = rects = 0;
            bytes = 0;
            m_nRequests = m_nFormats = 0;
            statAt = now;
        }
        if (proto.ready() && m_Writer.active()) {
            // 送っている途中: 送信待ちが上限より少ない間だけ積む
            if (st.bTxReady) {
                const unsigned k = m_Writer.fill(m_Tx, sizeof m_Tx);
                if (k != 0 && c->Send(m_Tx, k, MSG_DONTWAIT) < 0) break;
                bytes += k;
                // Send() は TCP のセグメントごとにほかのタスクに譲るので、時刻は送ったあとに読む
                lastTx = CTimer::GetClockTicks64();
                if (!m_Writer.active()) {
                    if (!resized && sending == &canvas) applyRects(m_pShadow, canvas, m_Rects, nRects);
                    // 知らせの間隔は送り終えてから数える (遅い相手に、大きな画面を送り終えたとたん知らせを送らない。#501)
                    lastSent = lastTx;
                }
                busy = true;
            }
        } else if (proto.ready()) {
            if (m_bNewFormat) { // 送っている途中には替えない
                m_Conv.setup(m_NewFormat);
                m_bNewFormat = false;
                // 相手は前の形の画面を持っているので、全体を送り直す。一部だけを頼まれても残りを忘れないよう、
                // 相手が持っている画面 (shadow) を、どの画素とも合わない値にしておく (#501)
                invalidateShadow(m_pShadow, (size_t)cw * ch);
            }
            if (m_bRequested && now >= nextFrame) {
                if (!asked) {
                    asked = m_Env.netCaptureRequest(m_pFrame, kMaxPixels);
                    askedAt = now;
                }
                int w = 0, h = 0;
                if (asked && m_Env.netCaptureTake(w, h)) {
                    asked = false;
                    // 間隔は頼んだ時刻から数える (写すまでのフレームの待ちを間隔に足さない)
                    nextFrame = askedAt + frameTicks;
                    resized = false;
                    if (w > 0 && (w != cw || h != ch) && m_bDesktopSize) {
                        // 大きさが変わった: 知らせるだけの更新を送り、次の頼み (全体) で画面を送る
                        cw = w;
                        ch = h;
                        m_Width = cw;
                        m_Height = ch;
                        canvas = Canvas{m_pFrame, w, h, cw, ch};
                        shadow = Canvas{m_pShadow, cw, ch, cw, ch};
                        memset(m_pShadow, 0, (size_t)cw * ch * 4);
                        sending = &canvas;
                        lastTx = now;
                        m_Writer.begin(m_Rects, 0, &canvas, &m_Conv, true);
                        m_bRequested = false;
                        m_bFull = true;
                        m_Region = Region();
                        resized = true;
                        updates++;
                        lastSent = now;
                    } else {
                        canvas = Canvas{m_pFrame, w, h, cw, ch};
                        nRects = dirtyRects(m_pShadow, canvas, m_Rects, kMaxRects, m_bFull);
                        // 相手が頼んだ範囲の中だけを送る (範囲の外の変化は、その範囲を頼まれたときに送る)
                        nRects = clipRects(m_Rects, nRects, m_Region);
                        if (nRects != 0) beginUpdate(&canvas, now);
                    }
                    busy = true;
                }
            }
            // 頼まれたまま kHeartbeatMs 何も送っていなければ (画面が変わらない、X68000 が止まっていて写しが来ない)、
            // 送る (相手が黙って消えていれば、TCP の再送が失敗して切れる)。相手が持っている画面 (shadow) から、
            // 全体を頼まれていれば頼まれた範囲を、そうでなければ頼まれた範囲の左上の 1 画素を送る (矩形が 0 個の
            // 更新のあとに次を頼まないクライアントでも、画面が止まらないように。#501)
            if (!m_Writer.active() && m_bRequested && now - lastSent >= (u64)kHeartbeatMs * ms) {
                nRects = heartbeatRects(m_Region, cw, ch, m_bFull, m_Rects);
                if (nRects == 0) { // 頼まれた範囲が画面の外: それでも矩形を 0 個にしない (頼まれた外を送っても仕様に反しない)
                    m_Rects[0] = Rect{0, 0, 1, 1};
                    nRects = 1;
                }
                beginUpdate(&shadow, now);
            }
        }
        if (busy) CScheduler::Get()->Yield();
        else CScheduler::Get()->MsSleep(2);
    }
    m_Logger.Write(FromVnc, LogNotice, "disconnected");
    m_Writer = UpdateWriter();
    return !proto.authFailed();
}

// ---- HTTP ----

class CHttpTask : public CTask {
public:
    CHttpTask(CNetSubSystem* net, CLogger& logger, CHostNetEnv& env, const char* allow, const char* token,
              const char* name, const CSysLogTask* syslog, const CMdnsTask* mdns)
        : m_pNet(net), m_Logger(logger), m_Env(env), m_Allow(allow), m_Token(token), m_Name(name), m_pSysLog(syslog),
          m_pMdns(mdns) {
        SetName(FromHttp);
    }
    void Run() override;

private:
    static constexpr unsigned BUF_SIZE = 32 * 1024; // ファイルの読み書きの単位 (SD カードに 1 回で書く量)。確保はこれに FRAME_BUFFER_SIZE を足す
    static constexpr unsigned MAX_SHA256 = 16u * 1024 * 1024; // /sha256 で読むファイルの上限
    static constexpr unsigned MAX_TYPE = 4096;      // /type の本体の上限
    void Handle(CSocket* c, const u8 ip[4]);
    bool SendAll(const void* data, unsigned n);
    bool SendHead(int status, const char* type, long long length);
    void SendText(int status, const char* text);
    bool Receive(unsigned& n);
    bool ReceiveBefore(u64 deadline, unsigned& n); // m_pBuf に受け取る。切れたら false
    void GetFile(const char* path, bool head);
    bool HashFile(const char* path, char hex[65], unsigned& bytes); // false なら応答を送った
    void GetSha256(const char* path);
    bool RefuseSecret(const char* path);
    void SwitchKernel();
    void UpdateApply();
    const char* KernelInUse(const char* path); // path が、config.txt の kernel= と組の、もう一方の名前でなければ、断る理由
    void ListDir(const char* drivePath, const char* path, bool head);
    void PutFile(const char* path);
    void DeleteFile(const char* path);
    platform::ImageCheck TouchesImage(const char* path, bool upload);
    bool RefuseImage(const char* path, bool upload);
    void GetLog(bool head);
    void GetScreen(bool head, unsigned source = 0);
    bool FukIdMatches();
    void GetFloppyImage(int drive, bool head);
    void Type();
    void Key();
    void Message();
    void Mixer(bool head);
    void MixerSet();
    void MixerSave();
    bool ReadBody(char* out, unsigned max, unsigned& n);
    bool KeyState(); // 押しているキー (m_KeyMods、m_Keys) を送る

    CNetSubSystem* m_pNet;
    CLogger& m_Logger;
    CHostNetEnv& m_Env;
    const char* m_Allow;
    const char* m_Token;
    const char* m_Name; // net_name= (Host: に来てよい名前)
    const CSysLogTask* m_pSysLog; // syslog= がなければ nullptr
    const CMdnsTask* m_pMdns;     // mdns=off なら nullptr
    CSocket* m_pConn = nullptr;
    platform::HttpHeadReader m_Head;
    platform::HttpRequest m_Req;
    u8* m_pBuf = nullptr;     // BUF_SIZE
    char* m_pLog = nullptr;   // CLogRing::SIZE (/log)
    u8* m_pScreen = nullptr;  // 画面の写し (/screen.ppm。初めて頼まれたときに確保する)
    unsigned m_ScreenCapacity = 0;
    u8* m_pFloppy = nullptr;  // フロッピーディスクのイメージの写し (/fd0.xdf。初めて頼まれたときに確保する)
    unsigned m_FloppyCapacity = 0;
    char* m_pType = nullptr;  // MAX_TYPE + 1 (/type)
    unsigned m_nLeft = 0;     // m_pBuf の先頭に残っている本体のバイト数 (頭と一緒に届いた分)
    int m_Status = 0;
    long long m_nBytes = 0;   // 応答か受け取った本体の長さ (ログ用)
    FIL m_File;
    DIR m_Dir;
    FILINFO m_Info;
    u8 m_KeyMods = 0, m_Keys[6] = {};
};

static const unsigned kScreenBytes = 1024u * 1024u * 3u; // x68k::Renderer::MAX_WIDTH × MAX_HEIGHT × RGB

void CHttpTask::Run() {
    m_pBuf = new u8[BUF_SIZE + FRAME_BUFFER_SIZE];
    m_pLog = new char[CLogRing::SIZE];
    m_pType = new char[MAX_TYPE + 1];
    CSocket listener(m_pNet, IPPROTO_TCP);
    if (m_pBuf == nullptr || m_pLog == nullptr || m_pType == nullptr || listener.Bind(80) < 0 ||
        listener.Listen(4) < 0) {
        m_Logger.Write(FromHttp, LogError, "cannot listen on port 80");
        return;
    }
    m_Logger.Write(FromHttp, LogNotice, "listening on port 80");
    for (;;) {
        CIPAddress from;
        u16 port = 0;
        CSocket* c = listener.Accept(&from, &port);
        if (c == nullptr) {
            CScheduler::Get()->MsSleep(100);
            continue;
        }
        u8 ip[4];
        from.CopyTo(ip);
        Handle(c, ip);
        delete c; // 送った分を送り終えてから閉じる (Circle の TCP)
        m_pConn = nullptr;
    }
}

bool CHttpTask::SendAll(const void* data, unsigned n) {
    const u8* p = (const u8*)data;
    while (n > 0) {
        const unsigned chunk = n > 8192 ? 8192 : n;
        const int r = m_pConn->Send(p, chunk, 0);
        if (r <= 0) return false;
        p += r;
        n -= (unsigned)r;
    }
    return true;
}

bool CHttpTask::SendHead(int status, const char* type, long long length) {
    m_Status = status;
    CString h;
    h.Format("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nConnection: close\r\n", status, platform::httpReason(status), type);
    if (length >= 0) {
        CString l;
        l.Format("Content-Length: %u\r\n", (unsigned)length);
        h.Append(l);
    }
    h.Append("\r\n");
    return SendAll((const char*)h, h.GetLength());
}

void CHttpTask::SendText(int status, const char* text) {
    const unsigned n = strlen(text);
    if (SendHead(status, "text/plain; charset=utf-8", n) && m_Req.method != platform::HttpRequest::HEAD && n > 0)
        SendAll(text, n);
}

bool CHttpTask::Receive(unsigned& n) {
    const int r = m_pConn->Receive(m_pBuf, FRAME_BUFFER_SIZE, 0);
    if (r <= 0) return false;
    n = (unsigned)r;
    return true;
}

// 時刻 deadline (CTimer::GetClockTicks64()) までに届いた分を受け取る。届かずに過ぎれば false。
// 少しずつ送り続けて 1 つの接続を長く占めないよう、要求の頭と /type などの小さな本体は、全体を 10 秒で区切る
bool CHttpTask::ReceiveBefore(u64 deadline, unsigned& n) {
    const u64 now = CTimer::GetClockTicks64();
    if (now >= deadline) return false;
    m_pConn->SetOptionReceiveTimeout((unsigned)((deadline - now) / (CLOCKHZ / 1000000)) + 1);
    return Receive(n);
}

void CHttpTask::Handle(CSocket* c, const u8 ip[4]) {
    m_pConn = c;
    m_Status = 0;
    m_nBytes = 0;
    m_nLeft = 0;
    m_Req = platform::HttpRequest();
    c->SetOptionReceiveTimeout(10 * 1000000); // 10 秒届かなければ切る (ほかの接続を待たせないため)
    const u64 t0 = CTimer::GetClockTicks64();
    m_Head.reset();
    const u64 headDeadline = t0 + 10 * (u64)CLOCKHZ; // 頭は全体で 10 秒まで
    for (;;) {
        unsigned n = 0;
        if (!ReceiveBefore(headDeadline, n)) return;
        size_t used = 0;
        const platform::HttpHeadReader::State st = m_Head.feed((const char*)m_pBuf, n, used);
        if (st == platform::HttpHeadReader::TOO_LARGE) {
            SendText(400, "request header too large\n");
            return;
        }
        if (st == platform::HttpHeadReader::BAD) {
            SendText(400, "control character in the request header\n");
            return;
        }
        if (st == platform::HttpHeadReader::DONE) {
            m_nLeft = n - (unsigned)used;
            memmove(m_pBuf, m_pBuf + used, m_nLeft);
            break;
        }
    }
    c->SetOptionReceiveTimeout(10 * 1000000);
    if (!platform::parseHttpRequest(m_Head.text(), m_Req)) {
        SendText(400, m_Req.error);
        return;
    }
    using M = platform::HttpRequest;
    const M::Method m = m_Req.method;
    const bool write = m == M::PUT || m == M::POST || m == M::DELETE;
    const char* p = m_Req.path;
    const bool files = strncmp(p, "/files", 6) == 0 && (p[6] == 0 || p[6] == '/');
    // /fd0.xdf、/fd1.xdf (USB-FDD から読んだディスクのイメージ) は、ファイルを読むのと同じ扱いにする (トークンが要る)
    const bool sha256 = strncmp(p, "/sha256/", 8) == 0; // ファイルの中身が分かるので、読むのと同じ扱い
    const bool mixer = strcmp(p, "/mixer") == 0 || strcmp(p, "/mixer/save") == 0;
    const int fdImage = platform::floppyImagePathDrive(p);
    const bool fukImage = strcmp(p, "/fuk.xdf") == 0; // FUK から読み出したイメージ (#381)
    const platform::NetOp op = write                  ? platform::NetOp::WRITE
                               : files || sha256 || fdImage >= 0 || fukImage ? platform::NetOp::READ_FILES
                                                       : platform::NetOp::READ;
    // Host: が自分のアドレスか net_name= でなければ、読むだけの要求も断る (DNS リバインディング対策。
    // platform::checkHost())。アドレスは DHCP で変わることがあるので、要求ごとに読む
    {
        u8 self[4];
        m_pNet->GetConfig()->GetIPAddress()->CopyTo(self);
        switch (platform::checkHost(m_Req, self, m_Name, m_pMdns != nullptr ? m_pMdns->Name() : nullptr)) {
        case platform::HostCheck::OK: break;
        case platform::HostCheck::MISSING: SendText(400, "Host: is required\n"); goto done;
        case platform::HostCheck::OTHER:
            SendText(403, "Host: must be this device's address or net_name=\n");
            goto done;
        }
    }
    // ブラウザが送る書き込み (Origin: が付く) は断る。net_allow= だけでトークンなしの設定だと、ほかのサイトの
    // ページから、プリフライトなしで送れる本体付きの POST で /files、/reboot、/type を叩けてしまうため
    // ミキサーの口だけは、同じ機械のページ (GET /mixer.html) からトークンを付けて送ったものを受ける
    if (write && m_Req.hasOrigin && !(mixer && platform::mixerOriginAllowed(m_Req, m_Token))) {
        SendText(403, mixer ? "writing from a web page needs net_token= in pix68k.cfg and the same host\n"
                            : "requests from web pages (with Origin:) cannot write; use curl\n");
        goto done;
    }
    switch (platform::checkNetAccess(m_Allow, m_Token, ip, m_Req.token, op)) {
    case platform::NetAccess::OK: break;
    case platform::NetAccess::DENIED_SOURCE: SendText(403, "not allowed from this address (net_allow=)\n"); goto done;
    case platform::NetAccess::DENIED_TOKEN: SendText(403, "bad token (X-Pix68k-Token, net_token=)\n"); goto done;
    case platform::NetAccess::NO_WRITE_RULE:
        SendText(403, "writing is disabled: set net_allow= or net_token= in pix68k.cfg\n");
        goto done;
    }
    // ミキサーの書き込みは、net_allow= だけでは受けない
    if (write && mixer && m_Token[0] == 0) {
        SendText(403, "changing the mixer needs net_token= in pix68k.cfg\n");
        goto done;
    }
    if ((files || sha256) && m != M::DELETE) { // 消すのは許す (パスワードを SD カードから除くため)
        char decoded[256], path[256]; // 読めないパスは、下で 400 にする
        if (platform::urlDecode(p + (files ? 6 : 7), decoded, sizeof decoded) &&
            platform::normalizeFilePath(decoded, path, sizeof path) && RefuseSecret(path))
            goto done;
    }
    if (files) {
        char decoded[256], path[256];
        if (!platform::urlDecode(p + 6, decoded, sizeof decoded) ||
            !platform::normalizeFilePath(decoded, path, sizeof path)) {
            SendText(400, "bad path\n");
        } else if (m == M::GET || m == M::HEAD) {
            GetFile(path, m == M::HEAD);
        } else if (m == M::DELETE) {
            DeleteFile(path);
        } else if (write) {
            PutFile(path);
        } else {
            SendText(405, "use GET, PUT, POST or DELETE\n");
        }
    } else if (sha256) {
        char decoded[256], path[256];
        if (!platform::urlDecode(p + 7, decoded, sizeof decoded) ||
            !platform::normalizeFilePath(decoded, path, sizeof path)) {
            SendText(400, "bad path\n");
        } else if (m == M::GET) {
            GetSha256(path);
        } else {
            SendText(405, "use GET\n");
        }
    } else if (fdImage >= 0 && (m == M::GET || m == M::HEAD)) {
        GetFloppyImage(fdImage, m == M::HEAD);
    } else if (fukImage && (m == M::GET || m == M::HEAD)) {
        unsigned bytes = 0;
        const u8* image = m_Env.netFukImage(bytes);
        if (!FukIdMatches()) {
            SendText(409, "another disk has been read since (id=)\n");
        } else if (image == nullptr) {
            SendText(404, "no image: read a disk with POST /fuk/read?drive=0 and wait for state=done in GET /fuk/status\n");
        } else {
            // 次の読み出しを頼めるのはこのタスクだけなので、送る間にイメージは変わらない
            m_nBytes = bytes;
            if (SendHead(200, "application/octet-stream", bytes) && m == M::GET) {
                for (unsigned off = 0; off < bytes; off += BUF_SIZE) {
                    if (!SendAll(image + off, bytes - off > BUF_SIZE ? BUF_SIZE : bytes - off)) break;
                    CScheduler::Get()->Yield();
                }
            }
        }
    } else if (strcmp(p, "/fuk/status") == 0 && (m == M::GET || m == M::HEAD)) {
        CString text;
        m_Env.netFukStatus(text);
        SendText(200, text);
    } else if (strcmp(p, "/fuk/read") == 0 && m == M::POST) {
        char drive[4];
        if (!platform::queryValue(m_Req.query, "drive", drive, sizeof drive) || drive[0] < '0' || drive[0] > '3' ||
            drive[1] != 0) {
            SendText(400, "drive= is 0 to 3\n");
        } else {
            using R = CHostNetEnv::FukReadReply;
            unsigned id = 0;
            CString started;
            switch (m_Env.netFukRead(drive[0] - '0', id)) {
            case R::STARTED:
                started.Format("id=%u\nreading (GET /fuk/status); the X68000 is paused\n", id);
                SendText(202, started);
                break;
            case R::NO_FUK: SendText(404, "FUK is not used (fuk=on in pix68k.cfg)\n"); break;
            case R::BUSY: SendText(409, "busy (already reading, the settings menu is open or restarting)\n"); break;
            case R::NO_MEMORY: SendText(503, "not enough memory for the image\n"); break;
            }
        }
    } else if (strcmp(p, "/fuk/cancel") == 0 && m == M::POST) {
        if (!FukIdMatches()) {
            SendText(409, "another disk is being read (id=)\n");
        } else {
            m_Env.netFukCancel();
            SendText(202, "cancelling (GET /fuk/status)\n");
        }
    } else if (strcmp(p, "/log") == 0 && (m == M::GET || m == M::HEAD)) {
        GetLog(m == M::HEAD);
    } else if (strcmp(p, "/thermal") == 0 && (m == M::GET || m == M::HEAD)) {
        CString text;
        m_Env.netThermal(text);
        SendText(200, text);
    } else if (strcmp(p, "/version") == 0 && (m == M::GET || m == M::HEAD)) {
        CString text;
        m_Env.netVersion(text);
        if (m_pMdns != nullptr && m_pMdns->Name()[0] != 0) {
            CString line;
            line.Format("mdns=%s.local\n", m_pMdns->Name());
            text.Append(line);
        }
        SendText(200, text);
    } else if (strcmp(p, "/screen.ppm") == 0 && (m == M::GET || m == M::HEAD)) {
        GetScreen(m == M::HEAD);
    } else if ((strcmp(p, "/ts6bga.ppm") == 0 || strcmp(p, "/screen2.ppm") == 0) &&
               (m == M::GET || m == M::HEAD)) {
        GetScreen(m == M::HEAD, strcmp(p, "/ts6bga.ppm") == 0 ? 1 : 2);
    } else if (strcmp(p, "/reboot") == 0 && m == M::POST) {
        // ?tryboot=1: 次の 1 回だけ、ファームウェアが config.txt の代わりに tryboot.txt で起動する (機種ごとに tryboot を
        // 確かめるためのもの。config.txt の代わりのファイルで起動させるので、POST /config/kernel と同じく net_token= が要る)。
        // トークンは profile.sel を書く前に見る (断った要求の組み合わせが次の起動に残らないように)
        const bool tryboot = platform::queryHas(m_Req.query, "tryboot");
        if (tryboot && m_Token[0] == 0) {
            SendText(403, "net_token= is required for tryboot\n");
            goto done;
        }
        // ?profile=名前 なら、次の起動をその組み合わせ (pix68k-<名前>.cfg) にする (platform/boot_profile.h)
        char profile[64];
        const bool hasProfile = platform::queryHas(m_Req.query, "profile");
        platform::ProfileRequest pr = platform::ProfileRequest::OK;
        // 頼まれた組み合わせは、ここで profile.sel に書く。書けなければ再起動しない
        m_Env.netBeginHeavy();
        if (hasProfile)
            pr = platform::queryValue(m_Req.query, "profile", profile, sizeof profile) ? m_Env.netBootProfile(profile)
                                                                                     : platform::ProfileRequest::BAD_NAME;
        else
            pr = m_Env.netBootProfile(nullptr); // 前に頼まれて、書き戻せずに断った組み合わせを忘れる
        m_Env.netEndHeavy();
        switch (pr) {
        case platform::ProfileRequest::OK:
            // ファームウェアに tryboot を頼むのは再起動の直前 (ディスクを書き戻せずに再起動を断ったあとに、頼んだことが残らないように)
            if (tryboot) m_Env.netUpdateWritten(true);
            SendText(202, "rebooting\n");
            m_Env.netRequestReboot();
            break;
        case platform::ProfileRequest::BAD_NAME:
            SendText(400, "profile= is a name of letters, digits, - and _ (pix68k-<name>.cfg), or empty for pix68k.cfg\n");
            break;
        case platform::ProfileRequest::NOT_FOUND: SendText(404, "no such profile (pix68k-<name>.cfg in /pix68k)\n"); break;
        case platform::ProfileRequest::NO_DRIVE: SendText(503, "no boot drive\n"); break;
        case platform::ProfileRequest::WRITE_FAILED:
            SendText(500, "cannot write /pix68k/profile.sel; not rebooting\n");
            break;
        case platform::ProfileRequest::UNKNOWN:
            SendText(500, "cannot check /pix68k/profile.sel (SD card?); not rebooting, but the request may be used at the next boot\n");
            break;
        }
    } else if (strcmp(p, "/config/kernel") == 0 && m == M::POST) {
        SwitchKernel();
#ifdef PIX68K_OTA
    } else if (strcmp(p, "/update/check") == 0 && m == M::POST) {
        // Pi が、配っている場所 (GitHub の Releases) に HTTPS でつなぎ、最新の版を調べる (#438。ota_net.h)。?fetch=1 なら
        // zip を取って確かめる (書かない)。?time=秒 は証明書の期限を確かめる時刻 (なければ NTP に聞く)。
        // 終わるまでほかの要求は待たされる。書くのは POST /update/apply (そちらは ?time= を受けない)
        char value[16];
        unsigned long long when = 0;
        bool badTime = false;
        if (platform::queryHas(m_Req.query, "time")) {
            badTime = !platform::queryValue(m_Req.query, "time", value, sizeof value) || value[0] == 0 || strlen(value) > 10;
            for (const char* c = value; !badTime && *c; c++) {
                if (*c < '0' || *c > '9') badTime = true;
                else when = when * 10 + (unsigned)(*c - '0');
            }
            if (when == 0 || when > 0xffffffffull) badTime = true;
        }
        const char* name = platform::releaseKernelName((unsigned)RASPPI); // 配布している zip の中の名前
        if (badTime) {
            SendText(400, "time= is seconds since 1970 (1 to 4294967295)\n");
        } else if (name == nullptr) {
            SendText(501, "not supported on this model\n");
        } else {
            // fetch=1 のときだけ zip を取る
            const bool fetch = platform::queryValue(m_Req.query, "fetch", value, sizeof value) && strcmp(value, "1") == 0;
            CString text;
            OtaCheckResult result;
            // 置き場 (zip とカーネル) を確保する前に、空きを確かめる (足りなければ out of memory で失敗する)
            const OtaEnv env = {&m_Env, nullptr, [](void* e, size_t bytes) { return ((CHostNetEnv*)e)->netCanAllocate((unsigned)bytes); }, nullptr};
            // netBeginHeavy() では囲まない: OtaRun() は待つたびに主タスクに譲るので、主ループが持つ囲み (ServiceHostNet()) と
            // 対がずれる。主ループの囲みの中で動くので、TLS の計算と zip の展開の間の画面は合成するコアが写す
            const bool ok = OtaRun(m_pNet, fetch ? OtaMode::FETCH : OtaMode::CHECK, name, (unsigned)when, nullptr, result, &text, &env);
            SendText(ok ? 200 : 502, text);
        }
    } else if (strcmp(p, "/update/apply") == 0 && m == M::POST) {
        UpdateApply();
#endif
    } else if (strcmp(p, "/type") == 0 && m == M::POST) {
        Type();
    } else if (strcmp(p, "/key") == 0 && m == M::POST) {
        Key();
    } else if (strcmp(p, "/message") == 0 && m == M::POST) {
        Message();
    } else if (strcmp(p, "/mixer") == 0 && (m == M::GET || m == M::HEAD)) {
        Mixer(m == M::HEAD);
    } else if (strcmp(p, "/mixer.html") == 0 && (m == M::GET || m == M::HEAD)) {
        const char* page = platform::mixerPage();
        const unsigned n = strlen(page);
        if (SendHead(200, "text/html; charset=utf-8", n) && m != M::HEAD) SendAll(page, n);
    } else if (strcmp(p, "/mixer") == 0 && m == M::POST) {
        MixerSet();
    } else if (strcmp(p, "/mixer/save") == 0 && m == M::POST) {
        MixerSave();
    } else if (strcmp(p, "/") == 0 && (m == M::GET || m == M::HEAD)) {
        CString help;
        help = "pix68k\n"
                      "GET  /files/<path>    read a file (a directory gives a list)\n"
                      "PUT  /files/<path>    replace a file (curl -T FILE URL); with ?unused=1, only the unused kernel name\n"
                      "DELETE /files/<path>  delete a file (curl -X DELETE URL)\n"
                      "GET  /sha256/<path>   SHA-256 and size of a file\n"
                      "GET  /version         version, commit and model\n"
                      "GET  /log             log since boot (last 64KB)\n"
                      "GET  /thermal         temperature, ARM clock, throttling and the fan (Pi 5)\n"
                      "GET  /screen.ppm      the X68000 screen\n"
                      "GET  /fd0.xdf         the disk read from a USB floppy drive, as an XDF image (/fd1.xdf)\n"
                      "POST /fuk/read?drive=N  read the disk in drive N of FUK (2HD) into memory; the X68000 is paused\n"
                      "GET  /fuk/status      progress of /fuk/read\n"
                      "POST /fuk/cancel      stop reading\n"
                      "GET  /fuk.xdf         the disk read by /fuk/read, as an XDF image\n"
                      "GET  /ts6bga.ppm      the TS-6BGA framebuffer (unscaled)\n"
                      "GET  /screen2.ppm     selected HDMI 2 source (unfiltered, unscaled)\n"
                      "POST /reboot          write back disks and SRAM, then reboot\n"
                      "POST /reboot?profile=NAME   reboot with /pix68k/pix68k-NAME.cfg (empty: pix68k.cfg only)\n"
                      "POST /config/kernel?from=A&to=B&sha256=S   switch kernel= in config.txt (needs net_token=)\n"
                      "POST /type            type the body as X68000 keys (\\n is Enter)\n"
                      "POST /key?down=XX&mod=YY, /key?up=XX, /key?up   hold / release USB keys\n"
                      "POST /message?sec=N   show the body (UTF-8) at the top left for N s (10; 0 = until cleared);\n"
                      "                      an empty body clears it\n"
                      "GET  /mixer.html      change the volumes while the sound plays\n"
                      "GET  /mixer           volumes and levels (JSON)\n"
                      "POST /mixer?ch=NAME&db=N   set a volume (-40 to 12, or off; net_token= is required)\n"
                      "POST /mixer?ch=output&db=N   set the output volume (-50 to 0; or mute=on / mute=off; saved automatically)\n"
                      "POST /mixer/save      write the volumes (vol_*) to pix68k.cfg (net_token= is required)\n"
                      "With net_token=, /files and /sha256 (even GET), /reboot, /type, /key, /message and POST /mixer need X-Pix68k-Token.\n";
        if (m_pSysLog != nullptr) {
            CString st;
            st.Format("syslog: %u lines sent, %u failed, %u bytes skipped, %u ICMP unreachable (no syslogd listening?)\n",
                      m_pSysLog->sent(), m_pSysLog->failed(), (unsigned)m_pSysLog->lost(), m_pSysLog->unreachable());
            help.Append(st);
        } else {
            help.Append("syslog: off\n");
        }
        if (m_pMdns == nullptr) {
            help.Append("mdns: off\n");
        } else {
            CString st;
            if (m_pMdns->failed()) st = "mdns: cannot listen on 224.0.0.251:5353 (see GET /log)\n";
            else if (m_pMdns->Name()[0] == 0) st = "mdns: probing\n";
            else st.Format("mdns: answering as %s.local, %u replies sent, %u name conflicts\n", m_pMdns->Name(),
                           m_pMdns->answered(), m_pMdns->conflicts());
            help.Append(st);
        }
        SendText(200, help);
    } else {
        SendText(404, "not found (GET / for the list)\n");
    }
done:
    // ページが 1 秒ごとに読むので、ログ (64KB と syslog) には出さない (X68000 が動いていないときの 503 も)
    if (mixer && !write && (m_Status == 200 || m_Status == 503)) return;
    const unsigned ms = (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000));
    static const char* const kMethods[] = {"GET", "HEAD", "PUT", "POST", "DELETE", "?"};
    m_Logger.Write(FromHttp, LogNotice, "%u.%u.%u.%u %s %s: %d (%u bytes, %u ms)", ip[0], ip[1], ip[2], ip[3],
                   kMethods[m], p, m_Status, (unsigned)m_nBytes, ms);
}

void CHttpTask::GetFile(const char* path, bool head) {
    const char* drive = m_Env.netDrive();
    if (drive == nullptr) {
        SendText(503, "no boot drive\n");
        return;
    }
    CString full;
    full.Format("%s%s", drive, path);
    FRESULT r = FR_OK;
    if (strcmp(path, "/") != 0) {
        m_Env.netBeginHeavy();
        r = f_stat(full, &m_Info);
        m_Env.netEndHeavy();
        if (r != FR_OK) {
            SendText(404, "no such file\n");
            return;
        }
        if (m_Info.fattrib & AM_DIR) {
            ListDir(full, path, head);
            return;
        }
    } else {
        ListDir(full, path, head);
        return;
    }
    m_Env.netBeginHeavy();
    r = f_open(&m_File, full, FA_READ | FA_OPEN_EXISTING);
    m_Env.netEndHeavy();
    if (r != FR_OK) {
        SendText(404, "cannot open\n");
        return;
    }
    const FSIZE_t size = f_size(&m_File);
    if (SendHead(200, "application/octet-stream", (long long)size) && !head) {
        FSIZE_t done = 0;
        while (done < size) {
            UINT got = 0;
            const UINT want = size - done > BUF_SIZE ? BUF_SIZE : (UINT)(size - done);
            m_Env.netBeginHeavy();
            r = f_read(&m_File, m_pBuf, want, &got);
            m_Env.netEndHeavy();
            if (r != FR_OK || got == 0) break;
            if (!SendAll(m_pBuf, got)) break;
            done += got;
            m_nBytes = (long long)done;
            CScheduler::Get()->Yield();
        }
    }
    m_Env.netBeginHeavy();
    f_close(&m_File);
    m_Env.netEndHeavy();
}

// ファイルの SHA-256 と大きさ。計算の間は何も送らないので、相手が切れても気づけず、ほかの要求も待たせる。そのため
// 大きさを、いちばん大きいカーネルより余裕のある 16MB までにする
bool CHttpTask::HashFile(const char* path, char hex[65], unsigned& bytes) {
    if (strcmp(path, "/") == 0) {
        SendText(400, "a directory\n");
        return false;
    }
    const char* drive = m_Env.netDrive();
    if (drive == nullptr) {
        SendText(503, "no boot drive\n");
        return false;
    }
    CString full;
    full.Format("%s%s", drive, path);
    m_Env.netBeginHeavy();
    FRESULT r = f_stat(full, &m_Info);
    const bool isDir = r == FR_OK && (m_Info.fattrib & AM_DIR) != 0;
    if (r == FR_OK && !isDir) r = f_open(&m_File, full, FA_READ | FA_OPEN_EXISTING);
    m_Env.netEndHeavy();
    if (r == FR_NO_FILE || r == FR_NO_PATH || r == FR_INVALID_NAME) {
        SendText(404, "no such file\n");
        return false;
    }
    if (r != FR_OK) {
        SendText(404, "cannot open\n"); // GetFile() と同じ
        return false;
    }
    if (isDir) {
        SendText(400, "a directory\n");
        return false;
    }
    const FSIZE_t size = f_size(&m_File);
    const bool tooLarge = size > MAX_SHA256;
    platform::Sha256 hash;
    FSIZE_t done = 0;
    while (!tooLarge && done < size) {
        UINT got = 0;
        const UINT want = size - done > BUF_SIZE ? BUF_SIZE : (UINT)(size - done);
        m_Env.netBeginHeavy();
        r = f_read(&m_File, m_pBuf, want, &got);
        if (r == FR_OK) hash.update(m_pBuf, got); // 画面を合成するコアに任せている間に計算する
        m_Env.netEndHeavy();
        if (r != FR_OK || got == 0) break;
        done += got;
        CScheduler::Get()->Yield();
    }
    m_Env.netBeginHeavy();
    f_close(&m_File);
    m_Env.netEndHeavy();
    if (tooLarge) {
        SendText(413, "too large (16MB max)\n");
        return false;
    }
    if (done != size) {
        SendText(500, "read error\n");
        return false;
    }
    hash.finishHex(hex);
    bytes = (unsigned)size;
    return true;
}

void CHttpTask::GetSha256(const char* path) {
    char hex[65];
    unsigned size = 0;
    if (!HashFile(path, hex, size)) return;
    CString text;
    text.Format("sha256=%s\nsize=%u\n", hex, size);
    SendText(200, text);
}

// POST /config/kernel?from=名前&to=名前&sha256=値: config.txt の、この機種の kernel= の値を from から to に替える。
// 替えられるのは決まった 2 つの名前の間だけで、to のファイルの SHA-256 が sha256= と同じときだけ
// (platform/config_kernel.h)。ほかの行、ほかのファイルは書かない
#ifdef PIX68K_OTA
// POST /update/apply: 最新の版が動いている版より新しければ、取って SD カードに書き、再起動する (#438。設定メニューの
// 「Update」と同じ)。?file=/パス&sha256=値 なら、GitHub からではなく、SD カードに置いたカーネルのファイルで更新する (試験用。
// 版の前後は見ない)。ファイルの SHA-256 が sha256= と同じで、tryboot で試す機種 (か pix68k_update_tryboot=1) のときだけ:
// 中身を確かめる手段が送った人の申告だけなので、壊れていたり別の機種のものだったりしても、電源を入れ直せば前の版に戻る
// 形でしか書かない。config.txt が変わるので、POST /config/kernel と同じく net_token= がなければ断る。証明書を確かめる時刻は NTP だけ
void CHttpTask::UpdateApply() {
    if (m_Token[0] == 0) {
        SendText(403, "net_token= is required for this\n");
        return;
    }
    if (m_Env.netBusy()) {
        SendText(503, "the settings menu is open; try again later\n");
        return;
    }
    OtaWriteEnv w;
    if (const char* why = m_Env.netUpdateEnv(w)) {
        CString msg;
        msg.Format("%s\n", why);
        SendText(409, msg);
        return;
    }
    char file[200] = "", sha256[80] = "";
    const bool fromFile = platform::queryHas(m_Req.query, "file");
    if (fromFile && (!platform::queryValue(m_Req.query, "file", file, sizeof file) || file[0] != '/' || strstr(file, "..") != nullptr)) {
        SendText(400, "file= is a path on the boot drive, starting with /\n");
        return;
    }
    if (fromFile && (!platform::queryValue(m_Req.query, "sha256", sha256, sizeof sha256) || !platform::ota_apply_detail::isHex64(sha256))) {
        SendText(400, "sha256= (64 lowercase hex digits) is required with file=\n");
        return;
    }
    if (fromFile && !w.tryboot) {
        SendText(409, "file= works only where the new version is tried once (tryboot); see pix68k_update_tryboot= in docs/baremetal.md\n");
        return;
    }
    const char* name = platform::releaseKernelName((unsigned)RASPPI);
    if (name == nullptr) {
        SendText(501, "not supported on this model\n");
        return;
    }
    CString text;
    OtaCheckResult result;
    const OtaEnv env = {&m_Env, nullptr, [](void* e, size_t bytes) { return ((CHostNetEnv*)e)->netCanAllocate((unsigned)bytes); }, nullptr};
    const bool ok = fromFile ? OtaApplyFile(file, sha256, name, w, result, &text, &env)
                             : OtaRun(m_pNet, OtaMode::UPDATE, name, 0, &w, result, &text, &env);
    if (!ok || !result.written) {
        SendText(502, text);
        return;
    }
    // 書き終えた。少しあとに再起動する (ディスクと SRAM を書き戻してから。書き戻せなければ再起動しない: そのときは
    // 次の再起動で、試すはずだった版は使われず、前の版が後始末をする)
    m_Env.netUpdateWritten(w.tryboot);
    text.Append("rebooting\n");
    SendText(202, text);
    m_Env.netRequestReboot();
}
#endif

void CHttpTask::SwitchKernel() {
    if (m_Token[0] == 0) {
        SendText(403, "net_token= is required for this\n");
        return;
    }
    char from[40], to[40], want[65];
    if (!platform::queryValue(m_Req.query, "from", from, sizeof from) ||
        !platform::queryValue(m_Req.query, "to", to, sizeof to) ||
        !platform::queryValue(m_Req.query, "sha256", want, sizeof want) || strlen(want) != 64) {
        SendText(400, "from=, to= and sha256= are required\n");
        return;
    }
    const char* other = platform::otherKernelName((unsigned)RASPPI, from);
    if (other == nullptr || strcmp(other, to) != 0) {
        SendText(400, "from= and to= must be the two kernel names of this model\n");
        return;
    }
    const char* const* sections = m_Env.netConfigSections();
    if (sections == nullptr) {
        SendText(400, "not supported on this model\n");
        return;
    }
    const char* drive = m_Env.netDrive();
    if (drive == nullptr) {
        SendText(503, "no boot drive\n");
        return;
    }
    // 書く前に SHA-256 を計算するので、先に断る (SwitchConfigKernel() も断る)
    if (strcmp(drive, "SD:") != 0) {
        SendText(403, "only for the SD card\n");
        return;
    }
    if (m_Env.netBusy()) {
        SendText(503, "the settings menu is open; try again later\n");
        return;
    }
    CString path;
    path.Format("/%s", to);
    char hex[65];
    unsigned size = 0;
    if (!HashFile(path, hex, size)) return; // 応答は HashFile() が送る
    if (size == 0 || strcmp(hex, want) != 0) {
        SendText(409, "the SHA-256 of the file differs from sha256=\n");
        return;
    }
    // HashFile() の間に主ループが動いたので、もう一度見る。ここから書き終わるまで Yield() しない
    if (m_Env.netBusy()) {
        SendText(503, "the settings menu is open; try again later\n");
        return;
    }
    static_assert(CONFIG_SWITCH_BUF <= BUF_SIZE, "m_pBuf");
    const char* error = nullptr;
    int status = 500;
    m_Env.netBeginHeavy();
    SwitchConfigKernel(drive, sections, from, to, m_pBuf, status, error);
    m_Env.netEndHeavy();
    CString msg;
    if (error != nullptr) {
        msg.Format("%s\n", error);
        m_Logger.Write(FromHttp, LogWarning, "config.txt kernel=%s -> %s: %s", from, to, error);
        SendText(status, msg);
        return;
    }
    m_Logger.Write(FromHttp, LogNotice, "config.txt: kernel=%s -> %s", from, to);
    msg.Format("kernel=%s\n", to);
    SendText(200, msg);
}

// ディレクトリの一覧 (1 行に 1 つ。「名前<TAB>大きさ」、ディレクトリは名前の後ろに /)。BUF_SIZE に入る分まで
void CHttpTask::ListDir(const char* full, const char* path, bool head) {
    CString dir(full);
    if (strcmp(path, "/") != 0) dir.Append("/");
    m_Env.netBeginHeavy();
    FRESULT r = f_findfirst(&m_Dir, &m_Info, dir, "*");
    unsigned n = 0;
    while (r == FR_OK && m_Info.fname[0]) {
        CString line;
        line.Format("%s%s\t%u\n", m_Info.fname, (m_Info.fattrib & AM_DIR) ? "/" : "", (unsigned)m_Info.fsize);
        if (n + line.GetLength() + 32 >= BUF_SIZE) {
            memcpy(m_pBuf + n, "...\n", 4);
            n += 4;
            break;
        }
        memcpy(m_pBuf + n, (const char*)line, line.GetLength());
        n += line.GetLength();
        r = f_findnext(&m_Dir, &m_Info);
    }
    f_closedir(&m_Dir);
    m_Env.netEndHeavy();
    m_nBytes = n;
    if (SendHead(200, "text/plain; charset=utf-8", n) && !head && n > 0) SendAll(m_pBuf, n);
}

// FatFs で置き換える (platform/net_files.h の commitUpload() の Fs)
namespace {
struct CUploadFs {
    platform::FsResult conv(FRESULT r) {
        if (r == FR_OK) return platform::FsResult::OK;
        if (r == FR_NO_FILE || r == FR_NO_PATH) return platform::FsResult::NO_FILE;
        return platform::FsResult::ERROR;
    }
    platform::FsResult exists(const char* p) {
        FILINFO fi;
        return conv(f_stat(p, &fi));
    }
    bool isDirectory(const char* p) {
        FILINFO fi;
        return f_stat(p, &fi) == FR_OK && (fi.fattrib & AM_DIR) != 0;
    }
    platform::FsResult remove(const char* p) { return conv(f_unlink(p)); }
    platform::FsResult rename(const char* a, const char* b) {
        // FatFs の f_rename の新しい名前にはドライブ名を付けない
        const char* colon = strchr(b, ':');
        return conv(f_rename(a, colon ? colon + 1 : b));
    }
};
} // namespace

// path (書き換えるなら upload。<パス>.part と <パス>.old も) が、X68000 が使っているイメージと同じファイルか
platform::ImageCheck CHttpTask::TouchesImage(const char* path, bool upload) {
    char part[300], old[300];
    if (!platform::withSuffix(path, ".part", part, sizeof part) || !platform::withSuffix(path, ".old", old, sizeof old))
        return platform::ImageCheck::UNKNOWN;
    const char* const paths[] = {path, part, old};
    m_Env.netBeginHeavy();
    const platform::ImageCheck c = m_Env.netImageInUse(paths, upload ? 3 : 1);
    m_Env.netEndHeavy();
    return c;
}

// 使っているイメージに当たるか、決められなければ断りの応答を送って true
bool CHttpTask::RefuseImage(const char* path, bool upload) {
    switch (TouchesImage(path, upload)) {
    case platform::ImageCheck::FREE: return false;
    case platform::ImageCheck::IN_USE:
        SendText(409, upload ? "the X68000 is using this disk image (or its .part / .old); change it in pix68k.cfg or "
                               "the menu and reboot first\n"
                             : "the X68000 is using this disk image\n");
        return true;
    default: SendText(503, "cannot check whether the X68000 is using this file (SD card read error?)\n"); return true;
    }
}

// Wi-Fi のパスワードのあるファイルなら (決められないときも)、断りの応答を送って true
bool CHttpTask::RefuseSecret(const char* path) {
    platform::ImageCheck c = platform::wifiSecretName(path);
    if (c == platform::ImageCheck::UNKNOWN) { // 別名かもしれない
        m_Env.netBeginHeavy();
        c = m_Env.netSecretFile(path);
        m_Env.netEndHeavy();
    }
    if (c == platform::ImageCheck::FREE) return false;
    if (c == platform::ImageCheck::IN_USE) SendText(403, "this file (Wi-Fi settings or Bluetooth keys) cannot be accessed over the network\n");
    else SendText(503, "cannot check this file (SD card read error?)\n");
    return true;
}

// ファイルを消す (DELETE)。ディレクトリと、X68000 が使っているディスクのイメージは断る
void CHttpTask::DeleteFile(const char* path) {
    const char* drive = m_Env.netDrive();
    if (drive == nullptr) {
        SendText(503, "no boot drive\n");
        return;
    }
    if (strcmp(path, "/") == 0) {
        SendText(400, "no file name\n");
        return;
    }
    const char* why = nullptr;
    if (!m_Env.netCanWrite(path, -1, why)) {
        SendText(403, why);
        return;
    }
    if (RefuseImage(path, false)) return;
    if (m_Env.netBusy()) {
        SendText(503, "the settings menu is open; try again later\n");
        return;
    }
    CString full;
    full.Format("%s%s", drive, path);
    m_Env.netBeginHeavy();
    FRESULT r = f_stat(full, &m_Info);
    const bool dir = r == FR_OK && (m_Info.fattrib & AM_DIR) != 0;
    if (r == FR_OK && !dir) r = f_unlink(full);
    m_Env.netEndHeavy();
    if (r == FR_NO_FILE || r == FR_NO_PATH) {
        SendText(404, "no such file\n");
    } else if (dir) {
        SendText(400, "this is a directory\n");
    } else if (r != FR_OK) {
        SendText(500, "cannot delete\n");
    } else {
        m_Logger.Write(FromHttp, LogNotice, "%s deleted", path);
        SendText(200, "deleted\n");
    }
}

// PUT の unused=1 で使う (更新。2 つの更新が重なったときに、起動に使うカーネルを書き換えないように)。
// この口の要求は 1 つずつ処理するが、受け取っている間にメニューの「Roll back」が kernel= を替えることがあるので、PUT の初めと、入れ替える直前に見る
const char* CHttpTask::KernelInUse(const char* path) {
    static const char* const kUnknown = "cannot tell which kernel is in use\n";
    const char* const* sections = m_Env.netConfigSections();
    const char* drive = m_Env.netDrive();
    if (sections == nullptr || drive == nullptr) return kUnknown;
    // m_pBuf の先頭には、頭と一緒に届いた本体 (FRAME_BUFFER_SIZE まで) があるので、後ろの半分に読む
    static_assert(BUF_SIZE / 2 >= FRAME_BUFFER_SIZE && BUF_SIZE / 2 >= platform::CONFIG_TXT_MAX, "m_pBuf");
    char* const text = (char*)m_pBuf + BUF_SIZE / 2;
    CString full;
    full.Format("%s/config.txt", drive);
    UINT got = 0;
    m_Env.netBeginHeavy();
    bool ok = f_open(&m_File, full, FA_READ | FA_OPEN_EXISTING) == FR_OK;
    if (ok) {
        const FSIZE_t n = f_size(&m_File);
        ok = n <= platform::CONFIG_TXT_MAX && f_read(&m_File, text, (UINT)n, &got) == FR_OK && got == n;
        f_close(&m_File);
    }
    m_Env.netEndHeavy();
    if (!ok) return kUnknown;
    const platform::ConfigKernel k = platform::findConfigKernel(text, got, sections);
    if (k.error != nullptr) return kUnknown;
    // 書いてよいのは、組のもう一方の名前だけ (同じファイルを指す別の書き方を、名前の比較で漏らさないように)
    char used[40];
    if (k.length >= sizeof used) return kUnknown;
    memcpy(used, text + k.offset, k.length);
    used[k.length] = 0;
    const char* other = platform::otherKernelName((unsigned)RASPPI, used);
    if (other == nullptr || strcmp(path + 1, other) != 0) return "unused=: not the other kernel name of config.txt\n";
    return nullptr;
}

void CHttpTask::PutFile(const char* path) {
    const char* drive = m_Env.netDrive();
    if (m_Req.contentLength < 0) {
        SendText(411, "Content-Length is required (use curl -T FILE URL)\n");
        return;
    }
    if (drive == nullptr) {
        SendText(503, "no boot drive\n");
        return;
    }
    if (strcmp(path, "/") == 0) {
        SendText(400, "no file name\n");
        return;
    }
    const char* refused = nullptr;
    if (!m_Env.netCanWrite(path, -1, refused)) { // 場所だけを先に見る (空きは、書き始める直前に見る)
        SendText(403, refused);
        return;
    }
    // 書く <パス>.part と、消す <パス>.old も、使っているイメージと重ならないか見る (書き始める前に)
    if (RefuseImage(path, true)) return;
    if (m_Env.netBusy()) {
        SendText(503, "the settings menu is open; try again later\n");
        return;
    }
    if (platform::queryHas(m_Req.query, "unused")) {
        const char* why = KernelInUse(path);
        if (why != nullptr) {
            SendText(409, why);
            return;
        }
    }
    char full[300], part[310], old[310];
    CString f;
    f.Format("%s%s", drive, path);
    if (f.GetLength() + 6 >= sizeof full) {
        SendText(400, "path too long\n");
        return;
    }
    strcpy(full, f);
    platform::withSuffix(full, ".part", part, sizeof part);
    platform::withSuffix(full, ".old", old, sizeof old);
    // 空きを見て、受け取る大きさを書く予定として覚える。この関数から出るときに、書いていない残りを返す
    if (!m_Env.netCanWrite(path, m_Req.contentLength, refused)) {
        SendText(403, refused);
        return;
    }
    struct Planned {
        CHostNetEnv& env;
        platform::UploadPlan plan;
        ~Planned() { env.netWriteDone(plan.finish()); }
    } planned{m_Env, platform::UploadPlan((unsigned long long)m_Req.contentLength, m_Env.netClusterBytes())};
    // ディレクトリには書かない (/files/pix68k に送ると、/pix68k を /pix68k.old に改名してしまう)
    m_Env.netBeginHeavy();
    const bool dir = CUploadFs().isDirectory(full);
    FRESULT r = dir ? FR_OK : f_open(&m_File, part, FA_WRITE | FA_CREATE_ALWAYS);
    // 置き先が /pix68k か /pix68k/wifi の直下で、そのディレクトリがまだなければ、作ってやり直す。LAN から起動する機械の
    // SD カードには bootcode.bin しかないことがあり (Pi 2、#302)、/pix68k がないと、SD カードを抜かずには ROM も pix68k.cfg も
    // 置けなかった。/pix68k/wifi は、有線で動いている機械に Wi-Fi のファームウェアを置くため (#451)。
    // ほかのディレクトリは作らない (URL の打ち間違いでディレクトリができないように。下の 404 になる)
    const char* dirs[2];
    const int ndirs = r == FR_NO_PATH ? platform::putDirsToMake(path, dirs) : 0;
    if (ndirs > 0) {
        bool made = true;
        for (int i = 0; i < ndirs && made; i++) {
            CString d;
            d.Format("%s%s", drive, dirs[i]);
            const FRESULT mr = f_mkdir(d);
            if (mr == FR_OK) m_Logger.Write(FromHttp, LogNotice, "created the directory %s", dirs[i]);
            else made = mr == FR_EXIST;
        }
        if (made) r = f_open(&m_File, part, FA_WRITE | FA_CREATE_ALWAYS);
    }
    m_Env.netEndHeavy();
    if (dir) {
        SendText(400, "this is a directory; add the file name to the URL\n");
        return;
    }
    if (r != FR_OK) {
        CString msg;
        msg.Format("cannot create %s (FRESULT %d; does the directory exist?)\n", part, (int)r);
        SendText(r == FR_NO_PATH ? 404 : 500, msg);
        return;
    }
    if (m_Req.expectContinue) SendAll("HTTP/1.1 100 Continue\r\n\r\n", 25);
    // 受け取りながら BUF_SIZE ずつ書く。m_pBuf の先頭には頭と一緒に届いた分 (m_nLeft) がある。
    // Receive() は渡した長さを超える分を捨てるので、いつも FRAME_BUFFER_SIZE の空きを渡す (m_pBuf はその分大きい)
    const unsigned long long total = (unsigned long long)m_Req.contentLength;
    unsigned fill = m_nLeft > total ? (unsigned)total : m_nLeft;
    unsigned long long received = fill, written = 0;
    bool ok = true;
    const char* why = "";
    // 進みを見る。10 秒ごとに区切り、その間に kMinBytes 届かなければ切る (少しずつ送り続けて接続を占めないように。
    // QEMU の usb-net でも数十 KB/秒は届く)。SD カードに書いている間は受け取れないので、その時間は区切りを先に延ばす
    // (SD カードが遅いときに、送る側ではなくこちらの書き込みのせいで切らないように)
    static const unsigned kMinBytes = 4096;
    u64 windowEnd = CTimer::GetClockTicks64() + 10 * (u64)CLOCKHZ;
    unsigned long long windowStart = received;
    for (;;) {
        if (fill >= BUF_SIZE || (received == total && fill > 0)) {
            UINT done = 0;
            const u64 w0 = CTimer::GetClockTicks64();
            m_Env.netBeginHeavy();
            r = f_write(&m_File, m_pBuf, fill, &done);
            m_Env.netEndHeavy();
            windowEnd += CTimer::GetClockTicks64() - w0;
            if (r != FR_OK || done != fill) {
                ok = false;
                why = r != FR_OK ? "write failed" : "the drive is full";
                break;
            }
            written += fill;
            m_Env.netWriteDone(planned.plan.wrote(fill));
            fill = 0;
            m_nBytes = (long long)written;
            CScheduler::Get()->Yield(); // Receive() はデータが溜まっていれば譲らないので、ここで主ループに戻す
        }
        if (received == total) break;
        u64 now = CTimer::GetClockTicks64();
        if (now >= windowEnd) {
            if (received - windowStart < kMinBytes) {
                ok = false;
                why = "too slow (less than 4 KB in 10 s)";
                break;
            }
            windowEnd = now + 10 * (u64)CLOCKHZ;
            windowStart = received;
        }
        m_pConn->SetOptionReceiveTimeout((unsigned)((windowEnd - now) / (CLOCKHZ / 1000000)) + 1);
        const int n = m_pConn->Receive(m_pBuf + fill, FRAME_BUFFER_SIZE, 0);
        if (n == -NET_ERROR_WOULD_BLOCK) continue; // 区切りの時刻まで届かなかった。上で進みを見る
        if (n <= 0) {
            ok = false;
            why = n == -NET_ERROR_CONNECTION_RESET ? "connection closed before the end" : "receive error";
            break;
        }
        unsigned got = (unsigned)n;
        if (got > total - received) got = (unsigned)(total - received); // 後ろの余分は捨てる
        fill += got;
        received += got;
    }
    m_Env.netBeginHeavy();
    if (ok) r = f_sync(&m_File);
    const FRESULT rc = f_close(&m_File);
    if (ok && (r != FR_OK || rc != FR_OK)) {
        ok = false;
        why = "sync failed";
    }
    // 受け取っている間も主ループは動くので、その間にメニューを開いたり、メニューでこのファイルをつないだりしたかもしれない。
    // 置き換える直前にもう一度見る。ここから置き換え終わるまで Yield() しないので (NO_BUSY_WAIT を定義していないので、
    // SD カードと NVMe のドライバは待つ間も譲らない)、そのあいだに主ループがイメージをつなぎ替えることはない
    int status = 500;
    if (ok && m_Env.netBusy()) {
        ok = false, status = 503;
        why = "the settings menu was opened during the upload; try again later";
    } else if (ok && CUploadFs().isDirectory(full)) {
        // 受け取っている間に、同じ名前のディレクトリが作られた (commitUpload() も断るが、400 で答える)
        ok = false, status = 400;
        why = "a directory with this name was created during the upload";
    } else if (ok && platform::queryHas(m_Req.query, "unused") && KernelInUse(path) != nullptr) {
        // 受け取っている間に、メニューの「Roll back」で、このファイルが起動に使うカーネルになった (か、config.txt を読めない)
        ok = false, status = 409;
        why = "this is no longer the unused kernel of config.txt, or config.txt cannot be read";
    } else if (ok) {
        const platform::ImageCheck c = TouchesImage(path, true);
        if (c == platform::ImageCheck::IN_USE) {
            ok = false, status = 409;
            why = "the X68000 started using this disk image during the upload";
        } else if (c != platform::ImageCheck::FREE) {
            ok = false, status = 503;
            why = "cannot check whether the X68000 is using this file (SD card read error?)";
        }
    }
    platform::FsResult cr = platform::FsResult::ERROR;
    if (ok) {
        CUploadFs fs;
        cr = platform::commitUpload(fs, full, part, old);
    } else {
        // 受け取りを捨てる。ただし <パス>.part を X68000 が使っている (か決められない) なら消さない。
        // 設定メニューは .part をつながないので起きないはずだが、使っているファイルを消さないよう念のため見る
        char rel[300];
        const char* const parts[] = {rel};
        if (platform::withSuffix(path, ".part", rel, sizeof rel) &&
            m_Env.netImageInUse(parts, 1) == platform::ImageCheck::FREE) {
            f_unlink(part);
        } else {
            m_Logger.Write(FromHttp, LogWarning, "%s.part is in use (or cannot be checked); not deleted", path);
        }
    }
    m_Env.netEndHeavy();
    CString msg;
    if (!ok) {
        msg.Format("%s (%u of %u bytes); %s is unchanged\n", why, (unsigned)received, (unsigned)total, path);
        SendText(status, msg);
        m_Logger.Write(FromHttp, LogWarning, "%s: %s", path, (const char*)msg);
        return;
    }
    if (cr != platform::FsResult::OK) {
        msg.Format("cannot replace %s (the old file may be %s.old)\n", path, path);
        SendText(500, msg);
        m_Logger.Write(FromHttp, LogWarning, "%s", (const char*)msg);
        return;
    }
    msg.Format("%u bytes written to %s\n", (unsigned)written, path);
    m_Logger.Write(FromHttp, LogNotice, "%s replaced (%u bytes)", path, (unsigned)written);
    SendText(201, msg);
    m_nBytes = (long long)written;
}

void CHttpTask::GetLog(bool head) {
    const unsigned n = m_Env.netLog(m_pLog);
    m_nBytes = n;
    if (SendHead(200, "text/plain; charset=utf-8", n) && !head && n > 0) SendAll(m_pLog, n);
}

void CHttpTask::GetScreen(bool head, unsigned source) {
    // トークンを確かめた要求は、設定メニューを重ねた Pi の画面 (1920×1080 など) を写すことがあるので、大きく取る (#449)
    const bool withMenu = source == 0 && m_Token[0] != 0 && platform::sameToken(m_Token, m_Req.token);
    const unsigned capacity = withMenu ? m_Env.netMenuScreenBytes() : source ? 2048u * 1024u * 3u : kScreenBytes;
    if (m_ScreenCapacity < capacity) {
        u8* replacement = new u8[capacity];
        if (replacement) {
            delete[] m_pScreen; m_pScreen = replacement; m_ScreenCapacity = capacity;
        }
    }
    int w = 0, h = 0;
    const bool ok = m_pScreen && (source
        ? m_Env.netSnapshotTs6bga(m_pScreen, m_ScreenCapacity, w, h, source == 2)
        : m_Env.netSnapshotScreen(m_pScreen, m_ScreenCapacity, w, h, withMenu));
    if (!ok) {
        SendText(503, "no screen yet\n");
        return;
    }
    char ppm[32];
    const int hn = platform::ppmHeader(ppm, sizeof ppm, w, h);
    const unsigned bytes = (unsigned)w * (unsigned)h * 3;
    m_nBytes = bytes;
    if (SendHead(200, "image/x-portable-pixmap", hn + bytes) && !head) {
        SendAll(ppm, (unsigned)hn);
        for (unsigned off = 0; off < bytes; off += BUF_SIZE) {
            if (!SendAll(m_pScreen + off, bytes - off > BUF_SIZE ? BUF_SIZE : bytes - off)) break;
            CScheduler::Get()->Yield();
        }
    }
}

// GET /fd<N>.xdf: USB-FDD から読んだディスクを XDF のイメージとして返す (#287)。ファイルから入れたディスクは返さない
// (そちらは /files で読める)。写しを取ってから送る (送る間にメニューで取り出されても、解放されたバッファを読まない)。
// 写しのバッファ (約 1.2MB) は一度確保したら使い回す (Circle は 512KB を超えるブロックを解放しても使い回さない)
// /fuk/cancel と /fuk.xdf の id= (付けなければ確かめない) が、最後に頼まれた読み出しの番号か
bool CHttpTask::FukIdMatches() {
    if (!platform::queryHas(m_Req.query, "id")) return true;
    char text[16], now[16];
    if (!platform::queryValue(m_Req.query, "id", text, sizeof text)) return false;
    CString s;
    s.Format("%u", m_Env.netFukId());
    strncpy(now, s, sizeof now - 1);
    now[sizeof now - 1] = 0;
    return strcmp(text, now) == 0;
}

void CHttpTask::GetFloppyImage(int drive, bool head) {
    // 入っているかと大きさだけを先に聞く (写さない)。どう答えるかは platform::floppyImageReply():
    // なければ 404、HEAD は長さだけ、写しのバッファはヒープの空きを確かめてから確保する (足りなければ 503)。
    // 404、HEAD、503 では何も確保しない (Circle の new は足りないと全体を止める)
    const unsigned bytes = m_Env.netFloppyImage(drive, nullptr, 0);
    typedef platform::FloppyImageReply Reply;
    const Reply reply = platform::floppyImageReply(bytes, head, m_pFloppy != nullptr && m_FloppyCapacity >= bytes,
                                                   bytes != 0 && !head && m_pFloppy == nullptr && m_Env.netCanAllocate(bytes));
    switch (reply) {
    case Reply::NOT_FOUND:
        SendText(404, "no disk read from a USB floppy drive in this drive (fd0= / fd1= usb-fdd: in pix68k.cfg)\n");
        return;
    case Reply::HEAD_ONLY:
        m_nBytes = bytes;
        SendHead(200, "application/octet-stream", bytes);
        return;
    case Reply::NO_MEMORY:
        SendText(503, "not enough memory for a copy of the image; try again later\n");
        return;
    case Reply::ALLOCATE:
        m_pFloppy = new u8[bytes];
        m_FloppyCapacity = m_pFloppy ? bytes : 0;
        break;
    case Reply::SEND: break;
    }
    // 写しを取る。聞いたあとで取り出されていれば 0 が返る (このタスクが止まらない間は変わらないが、確かめる)
    if (m_pFloppy == nullptr || m_Env.netFloppyImage(drive, m_pFloppy, m_FloppyCapacity) != bytes) {
        SendText(503, "the disk is not available; try again\n");
        return;
    }
    // ここからは写し (m_pFloppy) だけを送る。送っている間にメニューで取り出されても、解放されたバッファは読まない
    m_nBytes = bytes;
    if (SendHead(200, "application/octet-stream", bytes)) {
        for (unsigned off = 0; off < bytes; off += BUF_SIZE) {
            if (!SendAll(m_pFloppy + off, bytes - off > BUF_SIZE ? BUF_SIZE : bytes - off)) break;
            CScheduler::Get()->Yield();
        }
    }
}

// 本体を out に読む (max バイトまで)。長すぎれば false
bool CHttpTask::ReadBody(char* out, unsigned max, unsigned& n) {
    n = 0;
    if (m_Req.contentLength < 0) return true; // 本体なし
    if ((unsigned long long)m_Req.contentLength > max) return false;
    const unsigned total = (unsigned)m_Req.contentLength;
    n = m_nLeft > total ? total : m_nLeft;
    memcpy(out, m_pBuf, n);
    const u64 deadline = CTimer::GetClockTicks64() + 10 * (u64)CLOCKHZ; // 小さな本体は全体で 10 秒まで
    while (n < total) {
        unsigned got = 0;
        if (!ReceiveBefore(deadline, got)) return false;
        if (got > total - n) got = total - n;
        memcpy(out + n, m_pBuf, got);
        n += got;
    }
    return true;
}

bool CHttpTask::KeyState() { return m_Env.netKeyReport(m_KeyMods, m_Keys); }

// 本体の文字を 1 文字ずつ、押して 40ms、離して 40ms で打つ (X68000 のキーボードの受け取りに間に合う間隔)。
// 打つ間、/key で押したままのキーは離しておく
void CHttpTask::Type() {
    // 打った文字 (設定メニューで打つ Wi-Fi のパスワードのこともある) を、終わったらバッファから消す (#449)
    struct Wipe {
        char* p;
        ~Wipe() { platform::secureWipe(p, MAX_TYPE + 1); }
    } wipe{m_pType};
    unsigned n = 0;
    if (!ReadBody(m_pType, MAX_TYPE, n)) {
        SendText(413, "the body is too long (4096 bytes at most)\n");
        return;
    }
    // 戻した文字列は元より長くならないので、同じバッファに書く
    char* text = m_pType;
    const unsigned len = (unsigned)platform::unescapeTyped(m_pType, n, text, MAX_TYPE + 1);
    memset(m_Keys, 0, sizeof m_Keys);
    m_KeyMods = 0;
    if (!KeyState()) {
        SendText(503, "the X68000 is not running\n");
        return;
    }
    unsigned typed = 0, skipped = 0;
    for (unsigned i = 0; i < len; i++) {
        u8 usage = 0;
        bool shift = false;
        if (!platform::asciiToUsage(text[i], usage, shift)) {
            skipped++;
            continue;
        }
        u8 keys[6] = {usage, 0, 0, 0, 0, 0};
        const u8 none[6] = {};
        m_Env.netKeyReport(shift ? platform::HID_MOD_LSHIFT : 0, keys);
        CScheduler::Get()->MsSleep(40);
        m_Env.netKeyReport(0, none);
        CScheduler::Get()->MsSleep(40);
        typed++;
    }
    m_nBytes = typed;
    CString msg;
    msg.Format("typed %u keys (%u characters skipped)\n", typed, skipped);
    SendText(200, msg);
}

static bool ParseHexByte(const char* s, u8& v) {
    unsigned x = 0;
    if (*s == 0) return false;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    int digits = 0;
    for (; *s; s++) {
        const char c = *s;
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0 || ++digits > 2) return false;
        x = x * 16 + (unsigned)d;
    }
    v = (u8)x;
    return digits > 0;
}

void CHttpTask::Key() {
    char v[16];
    u8 usage = 0;
    bool changed = false;
    if (platform::queryValue(m_Req.query, "mod", v, sizeof v)) {
        if (!ParseHexByte(v, m_KeyMods)) {
            SendText(400, "mod= is a hex byte (01 LCtrl, 02 LShift, 04 LAlt, 08 LGUI, 10 RCtrl ...)\n");
            return;
        }
        changed = true;
    }
    if (platform::queryValue(m_Req.query, "down", v, sizeof v)) {
        if (!ParseHexByte(v, usage) || usage < 4) {
            SendText(400, "down= is a USB usage in hex (4c is Delete)\n");
            return;
        }
        bool held = false;
        for (u8 k : m_Keys) held = held || k == usage;
        for (u8& k : m_Keys)
            if (!held && k == 0) {
                k = usage;
                held = true;
            }
        if (!held) {
            SendText(409, "six keys are already held\n");
            return;
        }
        changed = true;
    }
    if (platform::queryValue(m_Req.query, "up", v, sizeof v)) {
        if (v[0] == 0) {
            memset(m_Keys, 0, sizeof m_Keys);
            m_KeyMods = 0;
        } else if (ParseHexByte(v, usage)) {
            for (u8& k : m_Keys)
                if (k == usage) k = 0;
        } else {
            SendText(400, "up= is a USB usage in hex, or empty to release all\n");
            return;
        }
        changed = true;
    }
    if (!changed) {
        SendText(400, "use /key?down=XX&mod=YY, /key?up=XX or /key?up\n");
        return;
    }
    if (!KeyState()) {
        SendText(503, "the X68000 is not running\n");
        return;
    }
    CString msg;
    msg.Format("mod=%02x keys=%02x %02x %02x %02x %02x %02x\n", m_KeyMods, m_Keys[0], m_Keys[1], m_Keys[2], m_Keys[3],
               m_Keys[4], m_Keys[5]);
    SendText(200, msg);
}

// 本体の文字列 (UTF-8。\n などのエスケープを使える) を画面の左上に重ねて出す (platform/osd_message.h)。
// ?sec=N で出す秒数 (既定 10、0 なら消すまで)。本体が空 (空白と改行だけ) なら消す。ログに 1 行残す
void CHttpTask::Message() {
    unsigned n = 0;
    if (!ReadBody(m_pType, platform::MSG_BODY_MAX, n)) {
        SendText(413, "the body is too long (1024 bytes at most)\n");
        return;
    }
    // 戻した文字列は元より長くならないので、同じバッファに書く
    const unsigned len = (unsigned)platform::unescapeTyped(m_pType, n, m_pType, MAX_TYPE + 1);
    platform::MessageRequest req;
    if (!platform::parseMessageRequest(m_Req.query, m_pType, len, req)) {
        SendText(400, req.error);
        return;
    }
    if (!m_Env.netMessage(m_pType, req.clear ? 0 : len, req.sec)) {
        SendText(503, "out of memory for the message\n");
        return;
    }
    char line[256];
    platform::formatMessageLog(line, sizeof line, m_pType, len, req.sec, req.clear);
    m_Logger.Write(FromHttp, LogNotice, "%s", line);
    m_nBytes = n;
    CString msg;
    if (req.clear) msg = "cleared\n";
    else if (req.sec == 0) msg = "shown until cleared\n";
    else msg.Format("shown for %u s\n", req.sec);
    SendText(200, msg);
}

void CHttpTask::Mixer(bool head) {
    char json[platform::MIXER_JSON_SIZE];
    if (!m_Env.netMixerJson(json, sizeof json)) {
        SendText(503, "the X68000 is not running\n");
        return;
    }
    const unsigned n = strlen(json);
    if (SendHead(200, "application/json", n) && !head) SendAll(json, n);
}

void CHttpTask::MixerSet() {
    platform::MixerWebRequest req;
    if (!platform::parseMixerRequest(m_Req.query, req)) {
        SendText(400, req.error);
    } else if (m_Env.netBusy()) {
        SendText(409, "the settings menu is open\n"); // メニューは自分の値の写しを持つ
    } else if (req.group == platform::MIXER_OUTPUT) {
        const char* error = m_Env.netOutputSet(req);
        if (error == nullptr) SendText(200, "ok\n");
        else SendText(503, error);
    } else if (!m_Env.netMixerSet(req.group, req.dB)) {
        SendText(503, "the X68000 is not running\n");
    } else {
        SendText(200, "ok\n");
    }
}

// 書くのは主ループ (CKernel::ServiceMixer())。終わるまで待つ
void CHttpTask::MixerSave() {
    platform::WebSave* save = m_Env.netMixerSave();
    if (m_Env.netBusy()) {
        SendText(409, "the settings menu is open\n");
        return;
    }
    if (save == nullptr) {
        SendText(503, "the X68000 is not running\n");
        return;
    }
    save->request();
    const u64 t0 = CTimer::GetClockTicks64();
    while (!save->done() && CTimer::GetClockTicks64() - t0 < 5 * (u64)CLOCKHZ) CScheduler::Get()->MsSleep(10);
    const bool done = save->done(), ok = save->ok(), busy = save->busy(), unknown = save->unknown();
    save->cancel();
    if (!done) SendText(503, "the save did not start\n");
    else if (busy) SendText(409, "the settings menu is open, or the X68000 is stopped for a restart\n");
    else if (unknown) SendText(500, "cannot check whether the volumes were saved (SD card?)\n");
    else if (!ok) SendText(500, "cannot write the volumes\n");
    else SendText(200, "saved\n");
}

// ---- CHostNet ----

CHostNet::~CHostNet() {}

bool CHostNet::Configure(const platform::Settings& s, CKernelOptions& options) {
    // cmdline.txt の pix68k_<キー> が pix68k.cfg の <キー> に勝つ
    auto get = [&](const char* opt, const char* cfg) { return options.GetAppOptionString(opt, cfg); };
    const char* net = get("pix68k_net", s.net ? "on" : "off");
    if (strcmp(net, "on") != 0) {
        if (strcmp(net, "off") != 0) m_Logger.Write(FromNet, LogWarning, "pix68k_net=%s: use on or off", net);
        return false;
    }
    const char* wifi = get("pix68k_wifi", s.wifi ? "on" : "off");
    m_bWifi = strcmp(wifi, "on") == 0;
    if (!m_bWifi && strcmp(wifi, "off") != 0) m_Logger.Write(FromNet, LogWarning, "pix68k_wifi=%s: use on or off", wifi);
    m_WifiDiag = options.GetAppOptionDecimal("pix68k_wifi_diag", 0);
    if (m_WifiDiag > 86400) m_WifiDiag = 0; // 読めなければ (unsigned)-1
    // 設定メニューに出す理由 (cmdline.txt の pix68k_wifi= が pix68k.cfg の wifi= に勝つ)
    m_WifiWhy = !m_bWifi && s.wifi ? WifiWhy::CMDLINE_OFF : WifiWhy::OFF;
    const char* ip = get("pix68k_net_ip", s.netIp);
    if (ip[0] != 0) {
        int prefix = -1;
        if (!platform::parseIpv4Cidr(ip, m_Ip, prefix)) {
            m_Logger.Write(FromNet, LogWarning, "net_ip=%s: not an address like 192.168.1.50/24; using DHCP", ip);
        } else {
            m_bDhcp = false;
            platform::prefixToMask(prefix < 0 ? 24 : prefix, m_Mask);
            const char* gw = get("pix68k_net_gw", s.netGw);
            const char* dns = get("pix68k_net_dns", s.netDns);
            m_bGw = gw[0] != 0 && platform::parseIpv4(gw, m_Gw);
            m_bDns = dns[0] != 0 && platform::parseIpv4(dns, m_Dns);
            if (gw[0] != 0 && !m_bGw) m_Logger.Write(FromNet, LogWarning, "net_gw=%s: not an address; ignored", gw);
            if (dns[0] != 0 && !m_bDns) m_Logger.Write(FromNet, LogWarning, "net_dns=%s: not an address; ignored", dns);
        }
    }
    const char* name = get("pix68k_net_name", s.netName);
    if (name[0] != 0) platform::copyString(m_Name, sizeof m_Name, name);
    platform::copyString(m_Allow, sizeof m_Allow, get("pix68k_net_allow", s.netAllow));
    platform::copyString(m_Token, sizeof m_Token, get("pix68k_net_token", s.netToken));
    if (m_Allow[0] != 0 && !platform::allowListValid(m_Allow)) {
        // 読めない並びは誰も通さない (allowListHas())。書いた人が気づくように警告する
        m_Logger.Write(FromNet, LogWarning, "net_allow=%s: cannot read; nobody is allowed", m_Allow);
    }
    // Wi-Fi は、家の外の網 (テザリングなど) でも使う。書き込みの口をアドレスだけで守らせない
    if (m_bWifi && m_Token[0] == 0) {
        m_Logger.Write(FromNet, LogWarning, "wifi=on: needs net_token=; using the Ethernet");
        m_bWifi = false;
        m_WifiWhy = WifiWhy::NO_TOKEN;
    }
    // RS-232C の TCP (rs232c=tcp:PORT)。リングは X68000 を動かす前に CKernel が作ってつないでいる
    m_pSerialLink = m_Env.netSerialLink();
    if (m_pSerialLink != nullptr) {
        unsigned port = 0;
        char addr[64];
        platform::parseRs232c(s.rs232c, port, addr, sizeof addr);
        if (addr[0] != 0) m_Logger.Write(FromNet, LogNotice, "rs232c=%s: the address is not used on the bare metal build", s.rs232c);
        m_SerialPort = (u16)port;
        if (m_SerialPort == 80) {
            m_Logger.Write(FromNet, LogWarning, "rs232c=%s: port 80 is used by HTTP; RS-232C is off", s.rs232c);
            m_pSerialLink = nullptr;
        }
    }
    const char* sl = get("pix68k_syslog", s.syslog);
    if (sl[0] != 0) {
        m_bSysLog = platform::parseIpv4Port(sl, m_SysLogIp, m_SysLogPort, 514);
        if (!m_bSysLog) m_Logger.Write(FromNet, LogWarning, "syslog=%s: not an address like 192.168.1.2:514", sl);
    }
    // mDNS (#421)。名前は 1 つのラベル (英数字と -、63 文字まで) でなければ使わない
    const char* md = get("pix68k_mdns", s.mdns ? "on" : "off");
    m_bMdns = strcmp(md, "on") == 0;
    if (!m_bMdns && strcmp(md, "off") != 0) m_Logger.Write(FromNet, LogWarning, "pix68k_mdns=%s: use on or off", md);
    const char* vnc = get("pix68k_vnc", s.vnc ? "on" : "off");
    m_bVnc = strcmp(vnc, "on") == 0;
    if (!m_bVnc && strcmp(vnc, "off") != 0) m_Logger.Write(FromNet, LogWarning, "pix68k_vnc=%s: use on or off", vnc);
    if (m_bMdns && !platform::mdns::validLabel(m_Name)) {
        m_Logger.Write(FromNet, LogWarning, "net_name=%s: cannot be used as a .local name (letters, digits and -); mDNS is off",
                       m_Name);
        m_bMdns = false;
    }
    return true;
}

// Wi-Fi のファームウェアを読み込む。使えなければ false (有線を使う)。SSID とパスワードはログに出さない
bool CHostNet::StartWifi() {
#ifdef PIX68K_WIFI
    const char* drive = m_Env.netDrive();
    if (drive == nullptr) {
        m_Logger.Write(FromNet, LogWarning, "wifi=on: no boot drive");
        m_WifiWhy = WifiWhy::NO_DRIVE;
        return false;
    }
    static CString conf, dir; // CWPASupplicant と CBcm4343Device が使い続ける
    conf.Format("%s%s", drive, platform::WIFI_CONFIG_FILE);
    dir.Format("%s%s", drive, platform::WIFI_FIRMWARE_DIR);
    FILINFO fi;
    const FRESULT confStat = f_stat(conf, &fi);
    if (confStat != FR_OK && confStat != FR_NO_FILE) {
        m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot look at %s (FRESULT %d)", (const char*)conf, (int)confStat);
        m_WifiWhy = WifiWhy::NO_DRIVE;
        return false;
    }
    if (confStat == FR_NO_FILE) {
        // 設定メニュー (#449) が置き換える途中で止まっていれば、書き終えた写しを戻す。なければ網のない設定を作り、
        // 設定メニューで網を探して足せるようにする。
        // 写しは書き終えたものだけを戻す (初めて書く途中で電源が切れたものは、network={ が閉じていないことがある)。
        // 書きかけなら wifi.cfg.bad に名前を替えて残す (PC で直せるように)。読めない、名前を替えられないなどの失敗では、
        // どのファイルにも触らずに Wi-Fi を始めない (正しい写しを、網のない設定で隠さないように)
        CString tmp;
        tmp.Format("%s%s", drive, platform::WIFI_CONFIG_TMP);
        const FRESULT tmpStat = f_stat(tmp, &fi);
        if (tmpStat != FR_OK && tmpStat != FR_NO_FILE) {
            m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot look at %s (FRESULT %d)", (const char*)tmp, (int)tmpStat);
            m_WifiWhy = WifiWhy::NO_DRIVE;
            return false;
        }
        FIL f;
        bool restored = false;
        if (tmpStat == FR_OK) {
            static char text[platform::WIFI_CFG_MAX];
            bool read = true, complete = false;
            if (fi.fsize <= sizeof text) { // それより大きいものはメニューが書いたものではない
                UINT got = 0;
                read = false;
                if (f_open(&f, tmp, FA_READ | FA_OPEN_EXISTING) == FR_OK) {
                    read = f_read(&f, text, (UINT)fi.fsize, &got) == FR_OK && got == fi.fsize;
                    f_close(&f);
                }
                complete = read && platform::wifiCfgComplete(text, got);
            }
            platform::secureWipe(text, sizeof text); // 途中まで読めたときも消す
            if (!read) {
                m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot read %s", (const char*)tmp);
                m_WifiWhy = WifiWhy::NO_DRIVE;
                return false;
            }
            if (complete) {
                if (f_rename(tmp, conf) != FR_OK) {
                    m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot restore %s from %s", (const char*)conf,
                                   (const char*)tmp);
                    m_WifiWhy = WifiWhy::NO_DRIVE;
                    return false;
                }
                m_Logger.Write(FromNet, LogNotice, "wifi=on: restored %s from %s", (const char*)conf, (const char*)tmp);
                restored = true;
            } else {
                CString bad;
                bad.Format("%s%s", drive, platform::WIFI_CONFIG_BAD);
                f_unlink(bad);
                const bool moved = f_rename(tmp, bad) == FR_OK;
                m_Logger.Write(FromNet, LogWarning, "wifi=on: %s was not complete; %s", (const char*)tmp,
                               moved ? "renamed it to wifi.cfg.bad" : "cannot rename it");
                if (!moved) {
                    m_WifiWhy = WifiWhy::NO_DRIVE;
                    return false;
                }
            }
        }
        if (!restored) {
            static const char kEmpty[] = "country=JP\n";
            UINT done = 0;
            if (f_open(&f, conf, FA_WRITE | FA_CREATE_NEW) != FR_OK) {
                m_Logger.Write(FromNet, LogWarning, "wifi=on: no %s", (const char*)conf);
                m_WifiWhy = WifiWhy::NO_DRIVE;
                return false;
            }
            const bool ok = f_write(&f, kEmpty, sizeof kEmpty - 1, &done) == FR_OK && done == sizeof kEmpty - 1;
            if (f_close(&f) != FR_OK || !ok) {
                m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot write %s", (const char*)conf);
                m_WifiWhy = WifiWhy::NO_DRIVE;
                return false;
            }
            m_Logger.Write(FromNet, LogNotice, "wifi=on: no %s; made one with no network (add one in the settings menu)",
                           (const char*)conf);
        }
    }
    m_pWlan = new CBcm4343Device(dir);
    const u64 t0 = CTimer::GetClockTicks64();
    if (m_pWlan == nullptr || !m_pWlan->Initialize()) {
        m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot start the Wi-Fi chip (firmware in %s or %s/pix68k/?)",
                       (const char*)dir, drive);
        m_WifiWhy = WifiWhy::CHIP;
        return false;
    }
    m_Logger.Write(FromNet, LogNotice, "Wi-Fi firmware started (%u ms)",
                   (unsigned)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000)));
    m_pWpa = new CWPASupplicant(conf);
    return m_pWpa != nullptr;
#else
    m_Logger.Write(FromNet, LogWarning, "wifi=on: not in this build; using the Ethernet");
    m_WifiWhy = WifiWhy::NOT_BUILT;
    return false;
#endif
}

bool CHostNet::Start() {
    m_pScheduler = new CScheduler;
    if (m_pScheduler != nullptr && m_bWifi) m_bWifiActive = StartWifi();
    const TNetDeviceType type = m_bWifiActive ? NetDeviceTypeWLAN : NetDeviceTypeEthernet;
    if (m_bDhcp) {
        m_pNet = new CNetSubSystem(0, 0, 0, 0, m_Name, type);
    } else {
        m_pNet = new CNetSubSystem(m_Ip, m_Mask, m_bGw ? m_Gw : nullptr, m_bDns ? m_Dns : nullptr, m_Name, type);
    }
    // 待たない: USB の Ethernet は、つながったら CNetSubSystem のタスクが見つける
    if (m_pScheduler == nullptr || m_pNet == nullptr || !m_pNet->Initialize(FALSE)) {
        m_Logger.Write(FromNet, LogError, "cannot start TCP/IP (no Ethernet controller?)");
        return false;
    }
#ifdef PIX68K_WIFI
    // TCP/IP のタスクのあとに動き始める (MAC アドレスを使う)
    if (m_bWifiActive && !m_pWpa->Initialize()) m_Logger.Write(FromNet, LogWarning, "wifi=on: cannot start wpa_supplicant");
#endif
    m_StartTicks = CTimer::GetClockTicks64();
    if (m_bDhcp)
        m_Logger.Write(FromNet, LogNotice, "TCP/IP started (DHCP, host name %s)", m_Name);
    else
        m_Logger.Write(FromNet, LogNotice, "TCP/IP started (%u.%u.%u.%u/%u.%u.%u.%u)", m_Ip[0], m_Ip[1], m_Ip[2],
                       m_Ip[3], m_Mask[0], m_Mask[1], m_Mask[2], m_Mask[3]);
    if (m_Allow[0] == 0 && m_Token[0] == 0)
        m_Logger.Write(FromNet, LogWarning, "neither net_allow= nor net_token= is set; files cannot be written");
    return true;
}

// アドレスが決まったら、HTTP と syslog を始める
void CHostNet::CheckRunning() {
    if (m_bRunning || m_pNet == nullptr) return;
    if (!m_pNet->IsRunning()) {
#ifdef PIX68K_WIFI
        // 60 秒たっても一度もアドレスが決まらず、有線のリンクがつながっていれば、有線に切り替える (戻らない)。
        // ケーブルがなければ Wi-Fi を待ち続ける (スマホのテザリングを後から始めてもつながるように)
        const u64 now = CTimer::GetClockTicks64();
        // 設定メニューの Wi-Fi のページを開いている間は切り替えない (網を選んでいる途中で Wi-Fi が使えなくなるので)
        if (m_bWifiActive && !m_bWifiHold && now - m_StartTicks > 60 * (u64)CLOCKHZ && now >= m_NextEthernetCheck) {
            m_NextEthernetCheck = now + 5 * (u64)CLOCKHZ;
            if (m_pNet->GetNetDeviceLayer()->UseEthernetIfUp()) {
                m_bWifiActive = false;
                m_WifiWhy = WifiWhy::FALLBACK;
                // mDNS はアドレスが決まってから作るので、今はまだない。作る順が変わったときのため (#422)
                if (m_pMdns != nullptr) m_pMdns->RequestRejoin();
                m_Logger.Write(FromNet, LogWarning, "no Wi-Fi address in 60 s; using the Ethernet");
            }
        }
#endif
        if (!m_bWaitLogged && CTimer::GetClockTicks64() - m_StartTicks > 10 * (u64)CLOCKHZ) {
            m_Logger.Write(FromNet, LogWarning, "no link or no DHCP answer yet (still trying)");
            m_bWaitLogged = true;
        }
        return;
    }
    m_bRunning = true;
    CString ip;
    m_pNet->GetConfig()->GetIPAddress()->Format(&ip);
    const unsigned ms = (unsigned)((CTimer::GetClockTicks64() - m_StartTicks) / (CLOCKHZ / 1000));
    m_Logger.Write(FromNet, LogNotice, "address %s (%u ms after start)", (const char*)ip, ms);
    if (m_bSysLog) {
        m_Logger.Write(FromNet, LogNotice, "syslog to %u.%u.%u.%u:%u", m_SysLogIp[0], m_SysLogIp[1], m_SysLogIp[2],
                       m_SysLogIp[3], m_SysLogPort);
        m_pSysLog = new CSysLogTask(m_pNet, m_Logger, m_Env, m_SysLogIp, m_SysLogPort, m_Name);
    } else {
        m_Logger.Write(FromNet, LogNotice, "syslog is off (syslog= in pix68k.cfg or pix68k_syslog= in cmdline.txt)");
    }
    // mDNS (#421)。HTTP の口が Host: の .local を確かめるので、先に作る
    if (m_bMdns) m_pMdns = new CMdnsTask(m_pNet, m_Logger, m_Name, true);
    else m_Logger.Write(FromNet, LogNotice, "mDNS is off (mdns= in pix68k.cfg or pix68k_mdns= in cmdline.txt)");
    m_pHttp = new CHttpTask(m_pNet, m_Logger, m_Env, m_Allow, m_Token, m_Name, m_pSysLog, m_pMdns);
    if (m_pSerialLink != nullptr) m_pSerial = new CSerialTask(m_pNet, m_Logger, m_pSerialLink, m_SerialPort, m_Allow);
    if (m_bVnc) m_pVnc = new CVncTask(m_pNet, m_Logger, m_Env, m_Allow, m_Token, m_Name, m_bWifiActive);
}

u32 CHostNet::IPv4() const {
    // m_bRunning は一度つながったら戻らないので、リンクが切れたときやアドレスが変わったときのために毎回見る
    // (IsRunning() はリンクと DHCP の状態を見るだけ。Pi 5 の MACB は PHY を読む)
    if (m_pNet == nullptr || !m_pNet->IsRunning()) return 0;
    const CIPAddress* ip = m_pNet->GetConfig()->GetIPAddress();
    if (ip == nullptr || ip->IsNull()) return 0;
    u8 a[4];
    ip->CopyTo(a);
    return (u32)a[0] << 24 | (u32)a[1] << 16 | (u32)a[2] << 8 | a[3];
}

void CHostNet::Service(unsigned waitUs) {
    const u64 end = CTimer::GetClockTicks64() + (u64)waitUs * (CLOCKHZ / 1000000);
    if (m_pScheduler == nullptr) {
        if (waitUs != 0) m_Env.netIdleUntil(end);
        return;
    }
    for (;;) {
        m_pScheduler->Yield();
#ifdef PIX68K_WIFI
        // 有線に切り替えたあと、Wi-Fi で届いたフレームを捨てる (誰も読まないと、溜まり続ける)
        if (m_pWlan != nullptr && !m_bWifiActive) {
            static u8 frame[FRAME_BUFFER_SIZE];
            unsigned n;
            while (m_pWlan->ReceiveFrame(frame, &n)) {}
        }
#endif
        CheckRunning();
#ifdef PIX68K_WIFI
        ServiceWifiReconnect();
        ServiceWifiDiag();
#endif
        const u64 now = CTimer::GetClockTicks64();
        if (now >= end) break;
        // 0.1ms ごとにタスクを見る。ネットワークのタスクを見る合間は wfe で眠らせず、空回りで待つ
        // (USB を探す間の UsbScanDelay() などほかの待ちは眠る)。
        // 前は、ここを CKernel::IdleUntil() (wfe) で待つと、QEMU の usb-net で DHCP のあとフレームを 1 つも受け取れ
        // なくなった (#117 の直しの前。2 回とも)。#117 の直し (QEMU の DWC2 が止めたチャネルでフレームを受け取ってしまう
        // のを避ける) のあとのビルドでは、ここを m_Env.netIdleUntil() にしても受け取れた (#136。Mac の QEMU 11.1 で 6 回。
        // ログに "waiting cores sleep (wfe)" が出て、6 回とも GET と 1MB の PUT / GET の要求には答えが返った。
        // 読み戻した中身は 5 回一致し、1 回は一致しなかった。その回は QEMU の時間切れで GET が途中で切れたと見ているが、
        // 確かめてはいない)。前に受け取れなかったのは #117 と同じことが起きていたためかもしれないが、確かめてはいない。
        // 実機でどう待つかは決めていないので、今は空回りのまま
        const u64 left = (end - now) / (CLOCKHZ / 1000000);
        m_Env.netSpinUs(left < 100 ? (unsigned)left + 1 : 100);
    }
}

// ---- 設定メニューの Wi-Fi のページ (#449) ----

void CHostNet::GetWifiState(platform::WifiState& s) const {
    s = platform::WifiState();
    s.ip = IPv4();
    if (!m_bWifiActive) {
        switch (m_WifiWhy) {
        case WifiWhy::OFF:
            // net_token= がなければ、wifi=on にして再起動しても Wi-Fi は使わない (Init() の NO_TOKEN)。設定メニューが
            // 「保存して再起動」を勧めないように、先に知らせる (#536)
            if (m_Token[0] == 0) {
                s.reason = "Wi-Fi is off; needs net_token=";
            } else {
                s.reason = "Wi-Fi is off";
                s.restartHelps = true;
            }
            break;
        case WifiWhy::CMDLINE_OFF: s.reason = "pix68k_wifi=off in cmdline.txt"; break;
        case WifiWhy::NO_TOKEN: s.reason = "Wi-Fi needs net_token= in pix68k.cfg"; break;
        case WifiWhy::NO_DRIVE: s.reason = "cannot use wifi.cfg (see /log)"; break;
        case WifiWhy::CHIP: s.reason = "Wi-Fi chip did not start (firmware?)"; break;
        case WifiWhy::FALLBACK: s.reason = "using the Ethernet; Restart to try Wi-Fi"; break;
        case WifiWhy::NOT_BUILT: s.reason = "no Wi-Fi in this kernel"; break;
        }
        return;
    }
#ifdef PIX68K_WIFI
    const pix68k_wpa_snapshot* w = pix68k_wpa_get();
    if (!w->running) {
        s.reason = "wpa_supplicant stopped (wifi.cfg error?)";
        return;
    }
    s.live = true;
    s.connected = w->state == PIX68K_WPA_COMPLETED;
    s.connectedSeq = w->connected_seq;
    s.reloadSeq = w->reload_seq;
    s.reloadFailed = w->reload_failed != 0;
    s.scanning = w->scanning != 0;
    if (w->ssid_len <= sizeof s.ssid) {
        memcpy(s.ssid, w->ssid, w->ssid_len);
        s.ssidLen = w->ssid_len;
    }
    s.level = w->level;
    if (!s.connected) s.ip = 0;
#endif
}

int CHostNet::WifiScanResults(platform::WifiScanEntry* out, int max) const {
#ifdef PIX68K_WIFI
    if (!m_bWifiActive) return 0;
    const pix68k_wpa_snapshot* w = pix68k_wpa_get();
    int n = 0;
    for (int i = 0; i < w->bss_count && i < PIX68K_WPA_MAX_BSS && n < max; i++) {
        const pix68k_wpa_bss& b = w->bss[i];
        if (b.ssid_len == 0 || b.ssid_len > sizeof out[n].ssid) continue;
        out[n] = platform::WifiScanEntry();
        memcpy(out[n].ssid, b.ssid, b.ssid_len);
        out[n].ssidLen = b.ssid_len;
        out[n].security = b.security;
        out[n].level = b.level;
        n++;
    }
    return n;
#else
    (void)out;
    (void)max;
    return 0;
#endif
}

bool CHostNet::WifiScan() {
#ifdef PIX68K_WIFI
    if (!m_bWifiActive || !pix68k_wpa_get()->running) return false;
    pix68k_wpa_request_scan();
    return true;
#else
    return false;
#endif
}

bool CHostNet::WifiReconnect() {
#ifdef PIX68K_WIFI
    if (!m_bWifiActive || !pix68k_wpa_get()->running) return false;
    m_WifiConnectedSeq = pix68k_wpa_get()->connected_seq;
    m_WifiReloadSeq = pix68k_wpa_get()->reload_seq;
    m_bWifiReconnecting = true;
    // まだ一度もアドレスが決まっていなければ、有線に切り替えるまでの 60 秒を数え直す
    m_StartTicks = CTimer::GetClockTicks64();
    pix68k_wpa_request_reload();
    m_Logger.Write(FromNet, LogNotice, "Wi-Fi: reloading wifi.cfg (settings menu)");
    return true;
#else
    return false;
#endif
}

void CHostNet::WifiHold(bool hold) {
    if (m_bWifiHold && !hold) m_StartTicks = CTimer::GetClockTicks64();
    m_bWifiHold = hold;
}

// つなぎ直しを頼んだあと、つながったら DHCP を取り直す (別の網なら、前のアドレスは使えない)
void CHostNet::ServiceWifiReconnect() {
#ifdef PIX68K_WIFI
    if (!m_bWifiReconnecting || !m_bWifiActive) return;
    const pix68k_wpa_snapshot* w = pix68k_wpa_get();
    if (w->reload_seq != m_WifiReloadSeq && w->reload_failed) {
        // 読めなかった (手で書いた行の誤りなど)。wpa_supplicant は前の設定のままで、つなぎ直さない
        m_bWifiReconnecting = false;
        m_Logger.Write(FromNet, LogWarning, "Wi-Fi: cannot read wifi.cfg; keeping the previous settings");
        return;
    }
    if (w->connected_seq == m_WifiConnectedSeq) return;
    m_bWifiReconnecting = false;
    m_Logger.Write(FromNet, LogNotice, "Wi-Fi: connected after reloading wifi.cfg%s", m_bDhcp ? "; restarting DHCP" : "");
    // 前の網の ARP の表 (ゲートウェイの MAC など) を捨てる。同じアドレスのゲートウェイでも機械は別のことがある
    pix68k_arp_flush = 1;
    if (m_bDhcp) pix68k_dhcp_restart = 1;
    if (m_pMdns != nullptr) m_pMdns->RequestRejoin();
#endif
}

// ---- Wi-Fi の電波と送信の待ち行列をログに出す (#796 の調査用)。SSID、BSSID、MAC は出さない ----

void CHostNet::LogWifiRadio() {
#ifdef PIX68K_WIFI
    const pix68k_wpa_snapshot* w = pix68k_wpa_get();
    const platform::WifiChannel c = platform::wifiChannel(w->ht, w->has_vht ? w->vht : nullptr);
    m_Logger.Write(FromNet, LogNotice, "Wi-Fi radio: channel %d (%d MHz), AP width %d MHz (%d-%d), scan says %d MHz, signal %d dBm, %d s old",
                   c.channel, c.freq, c.width, c.low, c.high, w->freq, w->level, w->age);
    CString line;
    for (int i = 0; i < w->radio_count && i < PIX68K_WPA_MAX_RADIO; i++) {
        const pix68k_wpa_radio& r = w->radio[i];
        CString one;
        one.Format(" %d:%dx%d", r.freq, (int)r.count, (int)r.level);
        line.Append(one);
        if (i % 8 != 7 && i + 1 != w->radio_count) continue;
        m_Logger.Write(FromNet, LogNotice, "Wi-Fi air (MHz:networks x best dBm):%s", (const char*)line);
        line = "";
    }
#endif
}

void CHostNet::ServiceWifiDiag() {
#ifdef PIX68K_WIFI
    if (!m_bWifiActive) return;
    const pix68k_wpa_snapshot* w = pix68k_wpa_get();
    if (!w->running) return;
    // つながるたびに 1 回。つなぐときの走査の結果なので、走査は増やさない
    if (w->state == PIX68K_WPA_COMPLETED && w->freq != 0 && w->connected_seq != m_WifiRadioSeq) {
        m_WifiRadioSeq = w->connected_seq;
        LogWifiRadio();
    }
    if (m_WifiDiag == 0) return;
    const u64 now = CTimer::GetClockTicks64();
    if (m_bWifiMeasuring && w->scan_seq != m_WifiMeasureSeq && !w->scanning) {
        m_bWifiMeasuring = false;
        m_Logger.Write(FromNet, LogNotice, "Wi-Fi scan for the log: done");
        LogWifiRadio();
    }
    if (now >= m_NextWifiTx) {
        pix68k_wlan_tx t;
        pix68k_wlan_tx_take(&t);
        if (m_NextWifiTx != 0)
            m_Logger.Write(FromNet, LogNotice, "Wi-Fi tx (10 s): sent %u, queue %u (max %u), credit %u%s, waited for credit %u, flow off %u, longest stop %u ms",
                           t.sent, t.queued, t.max_queued, t.credit, t.stopped ? " (stopped by the chip)" : "", t.no_credit, t.flow_off, t.max_stall);
        m_NextWifiTx = now + 10 * (u64)CLOCKHZ;
    }
    if (m_WifiDiag < 60) return;
    if (m_NextWifiScan == 0) m_NextWifiScan = now + m_WifiDiag * (u64)CLOCKHZ;
    if (now < m_NextWifiScan) return;
    m_NextWifiScan = now + m_WifiDiag * (u64)CLOCKHZ;
    if (w->state != PIX68K_WPA_COMPLETED || w->scanning) return;
    m_WifiMeasureSeq = w->scan_seq;
    m_bWifiMeasuring = true;
    pix68k_wpa_request_measure();
    m_Logger.Write(FromNet, LogNotice, "Wi-Fi scan for the log: started (the network is slower until it is done)");
#endif
}
