// Bluetooth (BR/EDR) の HID ホスト: ゲームパッドをペアリングして、入力レポートを受け取る (#525)。
//
// 入っているもの
//   HCI    コントローラの初期化、探索 (inquiry)、名前の取得、接続 (こちらから / 相手から)、認証、暗号化
//   ペアリング  Secure Simple Pairing の Just Works と、古い方式の PIN "0000"。鍵の計算はコントローラの中で済むので、
//          ここでは問い合わせのイベントに答え、できたリンクキーを BtListener に渡すだけ
//   L2CAP  シグナリング (接続、設定、切断、情報、エコー) と基本モードのデータ。再送モードは使わない
//   HID    制御チャネル (PSM 0x11) と割り込みチャネル (PSM 0x13)。GET_REPORT、入力、出力
//   SDP    相手からの問い合わせに「該当するサービスは無い」と答えるだけ。DualShock 4 は、登録済みのホストにつなぎ直す
//          とき、HID のチャネルより先に SDP のチャネルを開く。ここで断ると、DualShock 4 は接続を切る
// 入っていないもの: BLE、SDP でこちらから調べること、SCO、RFCOMM。
//
// 使い方
//   - BtTransport は HCI のパケットを 1 つ送る (UART なら H4 の種別を付けて書く)。BtListener は結果を受け取る。
//   - start() で初期化を始める。コントローラから来たパケットは onPacket() に渡し、tick() を 100 ミリ秒おきくらいに呼ぶ。
//     どれも同じスレッド (同じ割り込みレベル) から呼ぶこと。
//   - 新しいパッドは startInquiry() で探し、connect(addr, ..., true) でペアリングする。HID の 2 つのチャネルが開くと
//     btLinkState(BT_LINK_READY) が来て、そのあと入力レポートが btHidInput() に届く。
//   - 登録済みのパッドは、パッドの側から接続してくる (DualShock 4 は PS ボタン)。btAcceptConnection() が true を返した
//     相手だけ受け、btLoadLinkKey() が返した鍵で認証する。
// ベアメタルでも使えるよう、例外、RTTI、STL、ヒープは使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/bt_h4.h"

namespace platform {

// Bluetooth のアドレス。HCI のパケットに入っている順 (下位のバイトが先) で持つ
struct BtAddr {
    uint8_t b[6] = {0, 0, 0, 0, 0, 0};

    bool operator==(const BtAddr& o) const { return memcmp(b, o.b, 6) == 0; }
    bool operator!=(const BtAddr& o) const { return !(*this == o); }
    // "AA:BB:CC:DD:EE:FF" (上位のバイトから) を out (18 バイト以上) に書く
    void format(char* out) const {
        static const char hex[] = "0123456789ABCDEF";
        for (int i = 0; i < 6; i++) {
            *out++ = hex[b[5 - i] >> 4];
            *out++ = hex[b[5 - i] & 15];
            *out++ = i == 5 ? '\0' : ':';
        }
    }
    // "AA:BB:CC:DD:EE:FF" を読む。形が違えば false
    static bool parse(const char* s, BtAddr& out) {
        BtAddr a;
        for (int i = 0; i < 6; i++) {
            int v = 0;
            for (int k = 0; k < 2; k++) {
                const char c = *s++;
                const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) return false;
                v = v << 4 | d;
            }
            a.b[5 - i] = (uint8_t)v;
            if (i < 5 && *s++ != ':') return false;
        }
        if (*s != '\0') return false;
        out = a;
        return true;
    }
};

// HCI のパケットを 1 つ送る。type は BT_H4_COMMAND か BT_H4_ACL。送れなければ false
struct BtTransport {
    virtual bool btSend(uint8_t type, const uint8_t* data, size_t size) = 0;

protected:
    ~BtTransport() = default;
};

enum BtLinkState : uint8_t {
    BT_LINK_CONNECTED, // ACL の接続ができた (まだ使えない)
    BT_LINK_READY,     // HID の 2 つのチャネルが開いた。入力レポートが来る
    BT_LINK_CLOSED,    // 切れた、またはつながらなかった (reason に理由)
};

// btLinkState(BT_LINK_CLOSED) の reason。0x100 未満は HCI のエラーコード (0x04 呼び出しに応答なし、0x08 接続が切れた、
// 0x13 相手が切った、0x16 こちらが切った など)
enum BtCloseReason : uint16_t {
    BT_CLOSE_AUTH = 0x100,    // 認証か暗号化に失敗した (鍵が合わない、ペアリングを断られた)
    BT_CLOSE_L2CAP = 0x101,   // HID のチャネルを開けなかった
    BT_CLOSE_TIMEOUT = 0x102, // 決めた時間内に使えるようにならなかった
    BT_CLOSE_LOCAL = 0x103,   // disconnect() を呼んだ
};

// Class of Device の Major が Peripheral (キーボード、マウス、ゲームパッドなど) か
inline bool btCodIsPeripheral(uint32_t cod) { return (cod & 0x1F00) == 0x0500; }
// Peripheral のうち、ゲームパッドかジョイスティック (DualShock 4 は 0x002508)
inline bool btCodIsGamepad(uint32_t cod) { return btCodIsPeripheral(cod) && ((cod & 0x3C) == 0x08 || (cod & 0x3C) == 0x04); }

struct BtInquiryResult {
    BtAddr addr;
    uint32_t cod = 0;         // Class of Device (24 ビット)
    uint8_t pageScanMode = 1; // connect() と requestName() にそのまま渡す
    uint16_t clockOffset = 0; // 同上
    int8_t rssi = 127;        // 127 は分からない
    const char* name = nullptr; // 探索の応答に名前が入っていたとき (呼び出しの間だけ有効)
};

struct BtListener {
    // 初期化が済んだ。local はコントローラのアドレス
    virtual void btReady(const BtAddr& local) { (void)local; }
    // コントローラが応答しない、初期化のコマンドが失敗したなど。このあとは何もしない (start() からやり直す)
    virtual void btFault(const char* what, uint32_t value) {
        (void)what;
        (void)value;
    }
    virtual void btInquiryResult(const BtInquiryResult& r) { (void)r; }
    virtual void btInquiryDone() {}
    // requestName() の答え。取れなければ name は空
    virtual void btRemoteName(const BtAddr& addr, const char* name) {
        (void)addr;
        (void)name;
    }
    // 相手からの接続を受けるか (登録済みの相手なら true)
    virtual bool btAcceptConnection(const BtAddr& addr, uint32_t cod) {
        (void)addr;
        (void)cod;
        return false;
    }
    // 保存してあるリンクキーを key (16 バイト) に入れる。無ければ false
    virtual bool btLoadLinkKey(const BtAddr& addr, uint8_t* key) {
        (void)addr;
        (void)key;
        return false;
    }
    // ペアリングでできたリンクキーを保存する
    virtual void btStoreLinkKey(const BtAddr& addr, const uint8_t* key, uint8_t keyType) {
        (void)addr;
        (void)key;
        (void)keyType;
    }
    // 保存してある鍵が相手のものと合わなかった (相手が登録を消したなど)。消すこと
    virtual void btForgetLinkKey(const BtAddr& addr) { (void)addr; }
    virtual void btLinkState(int link, const BtAddr& addr, BtLinkState state, uint16_t reason) {
        (void)link;
        (void)addr;
        (void)state;
        (void)reason;
    }
    // 割り込みチャネルの入力レポート (先頭の 0xA1 は除いてある。data[0] がレポートの番号)
    virtual void btHidInput(int link, const uint8_t* data, size_t size) {
        (void)link;
        (void)data;
        (void)size;
    }
    // 制御チャネルで来たもの (先頭の HID のヘッダ 1 バイトを含む。GET_REPORT の答えは 0xA3 で始まる)
    virtual void btHidControl(int link, const uint8_t* data, size_t size) {
        (void)link;
        (void)data;
        (void)size;
    }
    // 調べるときのための記録 (text は定数の文字列)
    virtual void btLog(const char* text, uint32_t a, uint32_t b) {
        (void)text;
        (void)a;
        (void)b;
    }

protected:
    ~BtListener() = default;
};

class BtHost {
public:
    static constexpr int MAX_LINKS = 2;                 // 同時につなぐパッドの数 (ジョイスティックのポートが 2 つ)
    static constexpr uint32_t COMMAND_TIMEOUT_MS = 4000; // コマンドの答えを待つ時間
    static constexpr uint32_t SETUP_TIMEOUT_MS = 30000;  // 接続を始めてから HID が開くまでに許す時間
    static constexpr uint32_t CLOSE_TIMEOUT_MS = 3000;   // 切断の完了を待つ時間
    // HCI Reset の答えのあと、次のコマンドを送るまで待つ時間。Broadcom のチップは、答えを返してからリセットを終えるまで
    // 次のコマンドに答えない (Pi 400 の BCM4345C5 で確かめた。Linux の btbcm.c も 100 ミリ秒待つ)
    static constexpr uint32_t RESET_SETTLE_MS = 100;
    static constexpr uint32_t ENCRYPTION_PAUSE_MS = 2000; // つながったあとに暗号化が止まっていてよい時間
    static constexpr uint16_t PSM_SDP = 0x0001, PSM_HID_CONTROL = 0x0011, PSM_HID_INTERRUPT = 0x0013;

    BtHost(BtTransport& transport, BtListener& listener) : m_tx(transport), m_l(listener) {}

    // コントローラの初期化を始める (HCI Reset から)。now は増えていく時刻 (ミリ秒)
    void start(uint32_t now) {
        m_now = now;
        m_state = State::INIT;
        m_initStep = 0;
        m_cmdCredits = 1;
        m_cmdHead = m_cmdCount = 0;
        m_cmdWaiting = false;
        m_aclHead = m_aclCount = 0;
        m_aclCredits = 0;
        m_aclMtu = 0;
        m_inquiring = false;
        m_settle = Settle::NONE;
        for (Link& k : m_links) resetLink(k);
        sendInitStep();
    }

    // Secure Simple Pairing を使うか (start() の前に決める)。false にすると、古い方式の PIN でペアリングする。
    // 本物の DualShock 4 は、Secure Simple Pairing では途中で進まなかった (原因は調べていない)。PIN なら通るので、
    // DualShock 4 をペアリングするときは false にする
    void setSimplePairing(bool on) { m_simplePairing = on; }

    bool ready() const { return m_state == State::READY; }
    bool faulted() const { return m_state == State::FAULT; }
    const BtAddr& localAddr() const { return m_local; }
    bool inquiring() const { return m_inquiring; }
    bool linkReady(int link) const { return validLink(link) && m_links[link].hidOpen; }
    bool linkUsed(int link) const { return validLink(link); }
    // その相手とのリンクの番号 (つなぎ始めていて、まだ使えないものも含む)。無ければ -1
    int linkOf(const BtAddr& addr) const { return findByAddr(addr); }

    // 周りの機器を探す。seconds128 は探す長さ (1.28 秒の単位、1-48)。結果は btInquiryResult()、終わると btInquiryDone()
    bool startInquiry(uint8_t seconds128 = 8) {
        if (!ready() || m_inquiring) return false;
        if (seconds128 < 1) seconds128 = 1;
        if (seconds128 > 48) seconds128 = 48;
        const uint8_t p[5] = {0x33, 0x8B, 0x9E, seconds128, 0}; // 一般の探索 (GIAC)、応答の数は制限なし
        if (!command(OP_INQUIRY, p, sizeof p)) return false;
        m_inquiring = true;
        return true;
    }
    void cancelInquiry() {
        if (m_inquiring) command(OP_INQUIRY_CANCEL, nullptr, 0);
    }

    // 相手の名前を聞く (答えは btRemoteName())。探索の間は使えない
    bool requestName(const BtAddr& addr, uint8_t pageScanMode = 1, uint16_t clockOffset = 0) {
        if (!ready() || m_inquiring) return false;
        uint8_t p[10];
        memcpy(p, addr.b, 6);
        p[6] = pageScanMode;
        p[7] = 0;
        put16(p + 8, clockOffset ? (uint16_t)(clockOffset | 0x8000) : 0);
        return command(OP_REMOTE_NAME_REQUEST, p, sizeof p);
    }

    // 相手につなぎ、認証と暗号化をして、HID のチャネルを開く。戻り値はリンクの番号 (0 から)、始められなければ -1。
    // fresh が true なら保存してある鍵を使わず、ペアリングをやり直す (相手をペアリングの状態にして登録するとき)
    int connect(const BtAddr& addr, uint8_t pageScanMode = 1, uint16_t clockOffset = 0, bool fresh = false) {
        if (!ready() || m_inquiring || findByAddr(addr) >= 0) return -1;
        const int i = allocLink(addr);
        if (i < 0) return -1;
        Link& k = m_links[i];
        k.outgoing = true;
        k.fresh = fresh;
        k.mayPair = fresh;
        uint8_t p[13];
        memcpy(p, addr.b, 6);
        put16(p + 6, 0xCC18); // DM1、DH1、DM3、DH3、DM5、DH5
        p[8] = pageScanMode;
        p[9] = 0;
        put16(p + 10, clockOffset ? (uint16_t)(clockOffset | 0x8000) : 0);
        p[12] = 1; // 役割の入れ替えを許す
        if (!command(OP_CREATE_CONNECTION, p, sizeof p, i)) {
            resetLink(k);
            return -1;
        }
        return i;
    }

    // リンクを切る。切れると btLinkState(BT_LINK_CLOSED, BT_CLOSE_LOCAL) が来る
    void disconnect(int link) {
        if (validLink(link)) closeLink(link, BT_CLOSE_LOCAL);
    }

    // 出力レポートを割り込みチャネルで送る (report[0] がレポートの番号。先頭に 0xA2 を付ける)
    bool hidSendOutput(int link, const uint8_t* report, size_t size) {
        if (!linkReady(link) || size >= L2CAP_TX_MAX || size + 1 > m_links[link].ch[CH_INTERRUPT].remoteMtu) return false;
        uint8_t buf[L2CAP_TX_MAX];
        buf[0] = 0xA2;
        if (size) memcpy(buf + 1, report, size);
        return l2capSend(link, m_links[link].ch[CH_INTERRUPT].remote, buf, size + 1);
    }
    // GET_REPORT を制御チャネルで送る。type は 1 入力、2 出力、3 フィーチャー。答えは btHidControl() に来る
    bool hidGetReport(int link, uint8_t type, uint8_t id) {
        if (!linkReady(link) || m_links[link].ch[CH_CONTROL].remoteMtu < 2) return false;
        const uint8_t buf[2] = {(uint8_t)(0x40 | (type & 3)), id};
        return l2capSend(link, m_links[link].ch[CH_CONTROL].remote, buf, sizeof buf);
    }

    // 今の時刻だけを知らせる (時間切れは見ない)。前の tick() から間が空いたあとで onPacket() を呼ぶ前に呼ぶと、
    // その中で送るコマンドの時間切れを、今の時刻から数える
    void touch(uint32_t now) { m_now = now; }

    // 時刻を進める。答えの来ないコマンドや、開ききらない接続を片付ける
    void tick(uint32_t now) {
        m_now = now;
        if (m_state == State::IDLE || m_state == State::FAULT) return;
        if (m_cmdWaiting && now - m_cmdSentAt >= COMMAND_TIMEOUT_MS) {
            fault("command timeout", m_cmdOpcode);
            return;
        }
        // HCI Reset の答えのあとの待ち。答えを受けたときの時刻は分からないので、そのあと最初の tick() から数える
        if (m_settle == Settle::ARMED) {
            m_settle = Settle::WAITING;
            m_settleAt = now;
        } else if (m_settle == Settle::WAITING && now - m_settleAt >= RESET_SETTLE_MS) {
            m_settle = Settle::NONE;
            sendInitStep();
        }
        for (int i = 0; i < MAX_LINKS; i++) {
            Link& k = m_links[i];
            if (!k.used) continue;
            if (k.closing) {
                if (now - k.closeAt < CLOSE_TIMEOUT_MS) continue;
                // 切断の完了が来ない。コントローラに渡したパケットがどうなったか分からないので、続けない
                if (k.handle != NO_HANDLE) return fault("disconnect timeout", k.handle);
                freeLink(i, 0);
            } else if (!k.hidOpen && now - k.startAt >= SETUP_TIMEOUT_MS) {
                closeLink(i, BT_CLOSE_TIMEOUT);
            } else if (k.hidOpen && !k.encrypted && now - k.encOffAt >= ENCRYPTION_PAUSE_MS) {
                closeLink(i, BT_CLOSE_AUTH); // 暗号化が止まったまま
            }
        }
    }

    // コントローラから来たパケット。type は BT_H4_EVENT か BT_H4_ACL (ほかは無視)。p はヘッダから
    void onPacket(uint8_t type, const uint8_t* p, size_t n) {
        if (m_state == State::IDLE || m_state == State::FAULT) return;
        if (type == BT_H4_EVENT) {
            if (n < 2 || (size_t)p[1] + 2 > n) return;
            onEvent(p[0], p + 2, p[1]);
        } else if (type == BT_H4_ACL) {
            if (n < 4) return;
            const size_t len = get16(p + 2);
            if (len + 4 > n) return;
            onAcl(get16(p), p + 4, len);
        }
        pumpCommands();
        pumpAcl();
    }

private:
    enum class State : uint8_t { IDLE, INIT, READY, FAULT };
    enum class Settle : uint8_t { NONE, ARMED, WAITING };
    enum : uint16_t {
        OP_INQUIRY = 0x0401,
        OP_INQUIRY_CANCEL = 0x0402,
        OP_CREATE_CONNECTION = 0x0405,
        OP_DISCONNECT = 0x0406,
        OP_CREATE_CONNECTION_CANCEL = 0x0408,
        OP_ACCEPT_CONNECTION = 0x0409,
        OP_REJECT_CONNECTION = 0x040A,
        OP_LINK_KEY_REPLY = 0x040B,
        OP_LINK_KEY_NEGATIVE = 0x040C,
        OP_PIN_CODE_REPLY = 0x040D,
        OP_PIN_CODE_NEGATIVE = 0x040E,
        OP_AUTHENTICATION_REQUESTED = 0x0411,
        OP_SET_CONNECTION_ENCRYPTION = 0x0413,
        OP_REMOTE_NAME_REQUEST = 0x0419,
        OP_IO_CAPABILITY_REPLY = 0x042B,
        OP_USER_CONFIRMATION_REPLY = 0x042C,
        OP_USER_CONFIRMATION_NEGATIVE = 0x042D,
        OP_USER_PASSKEY_NEGATIVE = 0x042F,
        OP_IO_CAPABILITY_NEGATIVE = 0x0434,
        OP_WRITE_DEFAULT_LINK_POLICY = 0x080F,
        OP_SET_EVENT_MASK = 0x0C01,
        OP_RESET = 0x0C03,
        OP_WRITE_SCAN_ENABLE = 0x0C1A,
        OP_WRITE_CLASS_OF_DEVICE = 0x0C24,
        OP_WRITE_INQUIRY_MODE = 0x0C45,
        OP_WRITE_SIMPLE_PAIRING_MODE = 0x0C56,
        OP_READ_BUFFER_SIZE = 0x1005,
        OP_READ_BD_ADDR = 0x1009,
    };
    enum : uint8_t {
        EV_INQUIRY_COMPLETE = 0x01,
        EV_INQUIRY_RESULT = 0x02,
        EV_CONNECTION_COMPLETE = 0x03,
        EV_CONNECTION_REQUEST = 0x04,
        EV_DISCONNECTION_COMPLETE = 0x05,
        EV_AUTHENTICATION_COMPLETE = 0x06,
        EV_REMOTE_NAME_COMPLETE = 0x07,
        EV_ENCRYPTION_CHANGE = 0x08,
        EV_COMMAND_COMPLETE = 0x0E,
        EV_COMMAND_STATUS = 0x0F,
        EV_HARDWARE_ERROR = 0x10,
        EV_NUM_COMPLETED_PACKETS = 0x13,
        EV_PIN_CODE_REQUEST = 0x16,
        EV_LINK_KEY_REQUEST = 0x17,
        EV_LINK_KEY_NOTIFICATION = 0x18,
        EV_INQUIRY_RESULT_RSSI = 0x22,
        EV_EXTENDED_INQUIRY_RESULT = 0x2F,
        EV_IO_CAPABILITY_REQUEST = 0x31,
        EV_USER_CONFIRMATION_REQUEST = 0x33,
        EV_USER_PASSKEY_REQUEST = 0x34,
        EV_SIMPLE_PAIRING_COMPLETE = 0x36,
    };
    // L2CAP のシグナリングのコード
    enum : uint8_t {
        SIG_REJECT = 0x01,
        SIG_CONN_REQ = 0x02,
        SIG_CONN_RSP = 0x03,
        SIG_CONF_REQ = 0x04,
        SIG_CONF_RSP = 0x05,
        SIG_DISC_REQ = 0x06,
        SIG_DISC_RSP = 0x07,
        SIG_ECHO_REQ = 0x08,
        SIG_ECHO_RSP = 0x09,
        SIG_INFO_REQ = 0x0A,
        SIG_INFO_RSP = 0x0B,
    };
    static constexpr int CH_CONTROL = 0, CH_INTERRUPT = 1, CH_SDP = 2, CH_COUNT = 3;
    static constexpr uint16_t NO_HANDLE = 0xFFFF;
    static constexpr size_t L2CAP_RX_MAX = 4 + 700; // 受ける L2CAP のフレーム (ヘッダ込み)。MTU は既定の 672
    static constexpr size_t L2CAP_TX_MAX = 96;      // 送る L2CAP の中身 (出力レポート 78 バイト + 0xA2 が入る)
    static constexpr size_t COMMAND_PARAM_MAX = 32;
    static constexpr int COMMAND_QUEUE = 12, ACL_QUEUE = 32;
    // 待ち行列のうち、HID のレポートが使ってよい数。残り (24) は、チャネルを開く・閉じるやりとりと SDP の応答のために
    // 空けておく (2 台が同時につなぎ直しても、1 台分のやりとりは 10 個に満たない)
    static constexpr int ACL_QUEUE_DATA = 8;

    struct Chan {
        uint16_t local = 0, remote = 0;
        uint16_t remoteMtu = 672; // 相手が受け取れる大きさ (設定の要求で言ってこなければ既定の 672)
        uint8_t reqId = 0;        // こちらが出して、答えを待っている要求の番号 (0 は無い)
        bool used = false;      // 接続の要求を出した、または受けた
        bool connected = false; // 接続の応答が済んだ
        bool cfgOut = false;    // こちらの設定の要求に相手が答えた
        bool cfgIn = false;     // 相手の設定の要求に答えた
        bool pending = false;   // 相手からの接続の要求を、暗号化が済むまで保留している
        uint8_t pendingId = 0;
        bool open() const { return connected && cfgOut && cfgIn; }
    };
    struct Link {
        bool used = false;
        uint8_t gen = 0; // この番号が使われるたびに増える
        BtAddr addr;
        uint16_t handle = NO_HANDLE;
        bool outgoing = false;  // こちらからつないだ
        bool fresh = false;     // 保存してある鍵を使わない
        bool mayPair = false;   // 新しくペアリングして、鍵を保存してよい (こちらからつないで、使える鍵が無いとき)
        bool authStarted = false;
        bool keyReplied = false; // この接続で、保存してある鍵を答えた
        uint32_t encOffAt = 0;   // 暗号化が止まった時刻 (つながったあとに一時的に止まったとき)
        bool encrypted = false;
        bool hidOpen = false;
        bool closing = false;
        uint16_t closeReason = 0;
        uint32_t startAt = 0, closeAt = 0;
        uint8_t sigId = 0;
        uint16_t aclPending = 0; // コントローラに渡して、まだ送り終わっていない ACL のパケットの数
        Chan ch[CH_COUNT];
        uint16_t rxLen = 0, rxWant = 0;
        bool rxSkip = false;
        uint8_t rx[L2CAP_RX_MAX];
    };
    struct QueuedCommand {
        uint16_t opcode;
        int8_t link; // このコマンドが断られたときに片付けるリンク (無ければ -1)
        uint8_t gen; // そのリンクの世代 (同じ番号が別の接続に使い回されていないか確かめる)
        uint8_t len;
        uint8_t param[COMMAND_PARAM_MAX];
    };
    struct QueuedAcl {
        uint8_t link;
        uint8_t len;
        uint8_t data[4 + 4 + L2CAP_TX_MAX];
    };

    static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
    static void put16(uint8_t* p, uint16_t v) {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    }
    bool validLink(int i) const { return i >= 0 && i < MAX_LINKS && m_links[i].used; }
    int findByAddr(const BtAddr& a) const {
        for (int i = 0; i < MAX_LINKS; i++)
            if (m_links[i].used && m_links[i].addr == a) return i;
        return -1;
    }
    // ペアリングの問い合わせ (先頭 6 バイトが相手のアドレス) に、承諾で答えてよいか
    bool mayPair(const uint8_t* addr) const {
        BtAddr a;
        memcpy(a.b, addr, 6);
        const int i = findByAddr(a);
        return i >= 0 && m_links[i].mayPair && !m_links[i].closing;
    }
    int findByHandle(uint16_t h) const {
        for (int i = 0; i < MAX_LINKS; i++)
            if (m_links[i].used && m_links[i].handle == h) return i;
        return -1;
    }
    int allocLink(const BtAddr& a) {
        for (int i = 0; i < MAX_LINKS; i++)
            if (!m_links[i].used) {
                Link& k = m_links[i];
                const uint8_t gen = (uint8_t)(k.gen + 1);
                k = Link();
                k.gen = gen;
                k.used = true;
                k.addr = a;
                k.startAt = m_now;
                return i;
            }
        return -1;
    }

    void fault(const char* what, uint32_t value) {
        m_state = State::FAULT;
        m_cmdWaiting = false;
        m_l.btFault(what, value);
    }

    // ---- HCI のコマンド ----

    // コマンドを待ち行列に入れる。コントローラが受け取れるなら、すぐ送る
    bool command(uint16_t opcode, const uint8_t* param, size_t len, int link = -1) {
        if (len > COMMAND_PARAM_MAX || m_cmdCount == COMMAND_QUEUE) {
            m_l.btLog("command queue full", opcode, 0);
            return false;
        }
        QueuedCommand& q = m_cmds[(m_cmdHead + m_cmdCount) % COMMAND_QUEUE];
        q.opcode = opcode;
        q.link = (int8_t)link;
        q.gen = link >= 0 ? m_links[link].gen : 0;
        q.len = (uint8_t)len;
        if (len) memcpy(q.param, param, len);
        m_cmdCount++;
        pumpCommands();
        return true;
    }
    void pumpCommands() {
        while (m_cmdCount && m_cmdCredits && !m_cmdWaiting && m_state != State::FAULT) {
            const QueuedCommand& q = m_cmds[m_cmdHead];
            if (q.link >= 0 && (!m_links[q.link].used || m_links[q.link].gen != q.gen)) {
                // 待っている間に、そのリンクは片付いた。古い接続のためのコマンドは送らない
                m_cmdHead = (m_cmdHead + 1) % COMMAND_QUEUE;
                m_cmdCount--;
                continue;
            }
            uint8_t buf[3 + COMMAND_PARAM_MAX];
            put16(buf, q.opcode);
            buf[2] = q.len;
            memcpy(buf + 3, q.param, q.len);
            const uint16_t opcode = q.opcode;
            const size_t size = 3 + (size_t)q.len;
            m_cmdLink = q.link;
            m_cmdGen = q.gen;
            m_cmdHead = (m_cmdHead + 1) % COMMAND_QUEUE;
            m_cmdCount--;
            m_cmdCredits--;
            m_cmdWaiting = true;
            m_cmdOpcode = opcode;
            m_cmdSentAt = m_now;
            if (!m_tx.btSend(BT_H4_COMMAND, buf, size)) {
                fault("send failed", opcode);
                return;
            }
        }
    }
    void commandAnswered(uint8_t credits, uint16_t opcode) {
        m_cmdCredits = credits;
        if (opcode == m_cmdOpcode) m_cmdWaiting = false;
    }
    bool commandAddr(uint16_t opcode, const BtAddr& a) { return command(opcode, a.b, 6); }
    bool commandHandle(uint16_t opcode, uint16_t handle, int extra = -1, int link = -1) {
        uint8_t p[3];
        put16(p, handle);
        p[2] = (uint8_t)extra;
        return command(opcode, p, extra < 0 ? 2 : 3, link);
    }

    // 初期化のコマンドを、答えを見ながら 1 つずつ送る
    void sendInitStep() {
        switch (m_initStep) {
        case 0: command(OP_RESET, nullptr, 0); break;
        case 1: command(OP_READ_BD_ADDR, nullptr, 0); break;
        case 2: command(OP_READ_BUFFER_SIZE, nullptr, 0); break;
        case 3: {
            // 既定のマスクには Secure Simple Pairing のイベントが入っていないので、足す (BlueZ が 2.1 以降の
            // コントローラに設定する値と同じ)
            static const uint8_t mask[8] = {0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D};
            command(OP_SET_EVENT_MASK, mask, sizeof mask);
            break;
        }
        case 4: {
            const uint8_t on = m_simplePairing ? 1 : 0;
            command(OP_WRITE_SIMPLE_PAIRING_MODE, &on, 1);
            break;
        }
        case 5: {
            const uint8_t mode = 2; // 探索の応答を、名前の入った拡張の形でもらう
            command(OP_WRITE_INQUIRY_MODE, &mode, 1);
            break;
        }
        case 6: {
            static const uint8_t cod[3] = {0x04, 0x01, 0x00}; // Computer / Desktop
            command(OP_WRITE_CLASS_OF_DEVICE, cod, sizeof cod);
            break;
        }
        case 7: {
            static const uint8_t policy[2] = {0x01, 0x00}; // 役割の入れ替えを許す
            command(OP_WRITE_DEFAULT_LINK_POLICY, policy, sizeof policy);
            break;
        }
        case 8: {
            const uint8_t scan = 0x02; // 呼び出しには応じる (登録済みのパッドからの接続)。探索には応じない
            command(OP_WRITE_SCAN_ENABLE, &scan, 1);
            break;
        }
        default:
            m_state = State::READY;
            m_l.btReady(m_local);
            break;
        }
    }
    void initAnswered(uint16_t opcode, uint8_t status, const uint8_t* ret, size_t n) {
        static const uint16_t order[] = {OP_RESET,
                                         OP_READ_BD_ADDR,
                                         OP_READ_BUFFER_SIZE,
                                         OP_SET_EVENT_MASK,
                                         OP_WRITE_SIMPLE_PAIRING_MODE,
                                         OP_WRITE_INQUIRY_MODE,
                                         OP_WRITE_CLASS_OF_DEVICE,
                                         OP_WRITE_DEFAULT_LINK_POLICY,
                                         OP_WRITE_SCAN_ENABLE};
        if (m_initStep >= sizeof order / sizeof order[0] || opcode != order[m_initStep]) return;
        // Simple Pairing と拡張の探索は、古いコントローラが持たなくても先へ進む (PIN でのペアリングと、普通の応答になる)
        const bool optional = opcode == OP_WRITE_SIMPLE_PAIRING_MODE || opcode == OP_WRITE_INQUIRY_MODE;
        if (status != 0 && !optional) {
            fault("init command failed", (uint32_t)opcode << 8 | status);
            return;
        }
        if (opcode == OP_READ_BD_ADDR) {
            if (n < 6) return fault("short answer", opcode);
            memcpy(m_local.b, ret, 6);
        } else if (opcode == OP_READ_BUFFER_SIZE) {
            if (n < 7) return fault("short answer", opcode);
            m_aclMtu = get16(ret);
            m_aclCredits = get16(ret + 3);
            // 送るフレームは分けないので、いちばん長いもの (出力レポート) が 1 パケットに入ること
            if (m_aclMtu < 4 + L2CAP_TX_MAX || m_aclCredits == 0) return fault("bad buffer size", (uint32_t)m_aclMtu << 16 | m_aclCredits);
        }
        m_initStep++;
        if (opcode == OP_RESET) {
            m_settle = Settle::ARMED; // 次のコマンドは tick() から送る
            return;
        }
        sendInitStep();
    }

    // ---- HCI のイベント ----

    void onEvent(uint8_t code, const uint8_t* p, size_t n) {
        switch (code) {
        case EV_COMMAND_COMPLETE: {
            if (n < 3) return;
            const uint16_t opcode = get16(p + 1);
            commandAnswered(p[0], opcode);
            const uint8_t status = n >= 4 ? p[3] : 0;
            if (m_state == State::INIT) {
                initAnswered(opcode, status, n >= 4 ? p + 4 : p, n >= 4 ? n - 4 : 0);
            } else if (opcode == OP_INQUIRY_CANCEL) {
                if (m_inquiring) {
                    m_inquiring = false;
                    m_l.btInquiryDone();
                }
            } else if (status != 0) {
                m_l.btLog("command failed", opcode, status);
            }
            break;
        }
        case EV_COMMAND_STATUS: {
            if (n < 4) return;
            const uint16_t opcode = get16(p + 2);
            // どのリンクのコマンドだったかはイベントに無いので、送ったときに覚えておいた番号を使う
            int link = opcode == m_cmdOpcode && m_cmdWaiting ? m_cmdLink : -1;
            if (validLink(link) && m_links[link].gen != m_cmdGen) link = -1; // そのリンクはもう別の接続
            commandAnswered(p[1], opcode);
            if (p[0] == 0) break;
            m_l.btLog("command refused", opcode, p[0]);
            if (m_state == State::INIT) {
                initAnswered(opcode, p[0], p, 0); // 無くてもよいコマンドなら先へ進み、ほかは止まる
            } else if (opcode == OP_INQUIRY) {
                m_inquiring = false;
                m_l.btInquiryDone();
            } else if (validLink(link)) {
                // 接続を始められなかったリンクは、完了のイベントが来ないので、ここで片付ける。
                // 認証や暗号化を始められなかったリンクは、先へ進まないので切る
                if (opcode == OP_CREATE_CONNECTION || opcode == OP_ACCEPT_CONNECTION) {
                    if (m_links[link].handle == NO_HANDLE) freeLink(link, m_links[link].closing ? 0 : p[0]);
                } else if (opcode == OP_AUTHENTICATION_REQUESTED || opcode == OP_SET_CONNECTION_ENCRYPTION) {
                    closeLink(link, BT_CLOSE_AUTH);
                }
            }
            break;
        }
        case EV_INQUIRY_COMPLETE:
            if (m_inquiring) {
                m_inquiring = false;
                m_l.btInquiryDone();
            }
            break;
        case EV_INQUIRY_RESULT:
        case EV_INQUIRY_RESULT_RSSI: onInquiryResult(p, n, code == EV_INQUIRY_RESULT_RSSI); break;
        case EV_EXTENDED_INQUIRY_RESULT: onExtendedInquiryResult(p, n); break;
        case EV_REMOTE_NAME_COMPLETE: {
            if (n < 7) return;
            BtAddr a;
            memcpy(a.b, p + 1, 6);
            char name[249];
            size_t len = 0;
            if (p[0] == 0)
                while (len < 248 && 7 + len < n && p[7 + len] != 0) {
                    name[len] = (char)p[7 + len];
                    len++;
                }
            name[len] = '\0';
            m_l.btRemoteName(a, name);
            break;
        }
        case EV_CONNECTION_REQUEST: {
            if (n < 10) return;
            BtAddr a;
            memcpy(a.b, p, 6);
            const uint32_t cod = (uint32_t)p[6] | (uint32_t)p[7] << 8 | (uint32_t)p[8] << 16;
            const bool acl = p[9] == 0x01;
            int i = -1;
            const int busy = findByAddr(a);
            bool full = false;
            if (m_state == State::READY && acl && busy < 0 && m_l.btAcceptConnection(a, cod)) {
                i = allocLink(a);
                full = i < 0;
            }
            // こちらからつないでいる途中の相手から接続が来たら断る。その結果の Connection Complete (失敗) は、こちらからの
            // 接続の失敗と見分けられないので、こちらからの接続も片付く (そのあと接続ができても、知らない接続として切る)。
            // つなぎにいくのはペアリングのときだけで、パッドのほうから同時につないでくることはまず無い。もう一度やり直せばよい
            uint8_t q[7];
            memcpy(q, a.b, 6);
            if (i >= 0) {
                q[6] = 0x00; // 役割を入れ替えて、こちらがマスターになる (ホストがスレーブのままだと、DualShock 4 は 1 秒ほどで切る)
                command(OP_ACCEPT_CONNECTION, q, 7, i);
            } else {
                q[6] = full ? 0x0D : 0x0F; // 理由: 空きが無い / 受け付けない相手
                command(OP_REJECT_CONNECTION, q, 7);
            }
            break;
        }
        case EV_CONNECTION_COMPLETE: {
            if (n < 11) return;
            BtAddr a;
            memcpy(a.b, p + 3, 6);
            const int i = findByAddr(a);
            // ACL でないもの (断った SCO の結果など) や、もうつながっているリンクの相手のものは、リンクの状態に使わない
            if (i < 0 || p[9] != 0x01 || m_links[i].handle != NO_HANDLE) {
                // 知らない接続ができてしまったら切る
                if (p[0] == 0) commandHandle(OP_DISCONNECT, get16(p + 1) & 0x0FFF, 0x13);
                return;
            }
            Link& k = m_links[i];
            if (p[0] != 0) return freeLink(i, k.closing ? k.closeReason : p[0]);
            k.handle = get16(p + 1) & 0x0FFF;
            if (k.closing) { // つながる前に disconnect() された
                k.closeAt = m_now; // 切断の完了を待つ時間は、ここから数える
                commandHandle(OP_DISCONNECT, k.handle, 0x13, i);
                return;
            }
            m_l.btLinkState(i, k.addr, BT_LINK_CONNECTED, 0);
            if (k.outgoing) startAuth(i);
            break;
        }
        case EV_DISCONNECTION_COMPLETE: {
            if (n < 4 || p[0] != 0) return;
            const int i = findByHandle(get16(p + 1) & 0x0FFF);
            if (i >= 0) freeLink(i, m_links[i].closing ? m_links[i].closeReason : p[3]);
            break;
        }
        case EV_LINK_KEY_REQUEST: {
            if (n < 6) return;
            BtAddr a;
            memcpy(a.b, p, 6);
            const int i = findByAddr(a);
            uint8_t q[22];
            memcpy(q, a.b, 6);
            if (i >= 0 && !m_links[i].fresh && m_l.btLoadLinkKey(a, q + 6)) {
                m_links[i].keyReplied = command(OP_LINK_KEY_REPLY, q, 22);
            } else {
                // 相手からの接続 (登録済みのはず) で鍵が無いときは、ペアリングに進ませない
                if (i >= 0 && m_links[i].outgoing) m_links[i].mayPair = true;
                command(OP_LINK_KEY_NEGATIVE, q, 6);
            }
            break;
        }
        case EV_PIN_CODE_REQUEST: {
            if (n < 6) return;
            if (!mayPair(p)) {
                command(OP_PIN_CODE_NEGATIVE, p, 6);
                return;
            }
            uint8_t q[23];
            memset(q, 0, sizeof q);
            memcpy(q, p, 6);
            q[6] = 4;
            memcpy(q + 7, "0000", 4);
            command(OP_PIN_CODE_REPLY, q, sizeof q);
            break;
        }
        case EV_IO_CAPABILITY_REQUEST: {
            if (n < 6) return;
            uint8_t q[9];
            memcpy(q, p, 6);
            if (!mayPair(p)) {
                q[6] = 0x18; // 理由: ペアリングは認めない
                command(OP_IO_CAPABILITY_NEGATIVE, q, 7);
                return;
            }
            q[6] = 0x03; // 表示も入力も無い (Just Works になる)
            q[7] = 0x00; // OOB のデータは無い
            q[8] = 0x04; // 鍵を保存する (general bonding)、MITM の保護は求めない
            command(OP_IO_CAPABILITY_REPLY, q, sizeof q);
            break;
        }
        case EV_USER_CONFIRMATION_REQUEST:
            if (n >= 6) command(mayPair(p) ? OP_USER_CONFIRMATION_REPLY : OP_USER_CONFIRMATION_NEGATIVE, p, 6);
            break;
        case EV_USER_PASSKEY_REQUEST:
            if (n >= 6) command(OP_USER_PASSKEY_NEGATIVE, p, 6);
            break;
        case EV_SIMPLE_PAIRING_COMPLETE:
            if (n >= 7 && p[0] != 0) m_l.btLog("pairing failed", p[0], 0);
            break;
        case EV_LINK_KEY_NOTIFICATION: {
            if (n < 23) return;
            BtAddr a;
            memcpy(a.b, p, 6);
            const int i = findByAddr(a);
            // 暗号化まで済んだリンクでの鍵の通知は、登録済みの相手が今の鍵を使って鍵を替えたもの (Change Connection
            // Link Key)。保存しないと、次から認証できなくなる。暗号化の前の通知は保存しない: 相手が認証を始めた
            // だけでは、こちらは相手が鍵を持っていることをまだ確かめていない
            if (i < 0 || !(m_links[i].mayPair || m_links[i].encrypted) || m_links[i].closing) {
                // 認めていないペアリングでできた鍵は保存しない (登録済みの鍵を書き換えさせない)
                m_l.btLog("unexpected link key", 0, 0);
                if (i >= 0 && !m_links[i].closing) closeLink(i, BT_CLOSE_AUTH);
                break;
            }
            m_l.btStoreLinkKey(a, p + 6, p[22]);
            m_links[i].fresh = false;
            break;
        }
        case EV_AUTHENTICATION_COMPLETE: {
            if (n < 3) return;
            const int i = findByHandle(get16(p + 1) & 0x0FFF);
            if (i < 0 || m_links[i].closing) return;
            if (p[0] != 0) {
                // 0x05 認証の失敗、0x06 相手が鍵を持っていない: 保存してある鍵はもう使えない。
                // 消すのは、こちらからつないで、保存してある鍵を答えたときだけ。相手からの接続で消すと、登録済みの
                // パッドのアドレスを名乗るだけで、誰でも登録を消せてしまう
                if ((p[0] == 0x05 || p[0] == 0x06) && m_links[i].outgoing && m_links[i].keyReplied) m_l.btForgetLinkKey(m_links[i].addr);
                m_l.btLog("authentication failed", p[0], 0);
                return closeLink(i, BT_CLOSE_AUTH);
            }
            // 相手が先に暗号化を始めていれば、もう済んでいる
            if (!m_links[i].encrypted) commandHandle(OP_SET_CONNECTION_ENCRYPTION, m_links[i].handle, 1, i);
            break;
        }
        case EV_ENCRYPTION_CHANGE: {
            if (n < 4) return;
            const int i = findByHandle(get16(p + 1) & 0x0FFF);
            if (i < 0 || m_links[i].closing) return;
            if (p[0] != 0 || (p[3] == 0 && !m_links[i].encrypted)) {
                m_l.btLog("encryption failed", p[0], p[3]);
                return closeLink(i, BT_CLOSE_AUTH);
            }
            if (p[3] == 0) {
                // 暗号化していたリンクで、いったん止まった (役割の入れ替えや鍵の更新のとき、止めてから始め直す機器が
                // ある)。少しだけ待ち、始め直されなければ tick() で切る
                m_links[i].encrypted = false;
                m_links[i].encOffAt = m_now;
                break;
            }
            onEncrypted(i);
            break;
        }
        case EV_NUM_COMPLETED_PACKETS: {
            if (n < 1) return;
            for (size_t e = 0; e < p[0] && 1 + e * 4 + 4 <= n; e++) {
                const int i = findByHandle(get16(p + 1 + e * 4) & 0x0FFF);
                uint16_t done = get16(p + 3 + e * 4);
                if (i < 0) continue; // 切れたリンクの分は freeLink() で戻してある
                if (done > m_links[i].aclPending) done = m_links[i].aclPending;
                m_links[i].aclPending = (uint16_t)(m_links[i].aclPending - done);
                m_aclCredits = (uint16_t)(m_aclCredits + done);
            }
            break;
        }
        case EV_HARDWARE_ERROR:
            fault("hardware error", n ? p[0] : 0);
            break;
        default: break;
        }
    }

    // 探索の応答。1 台分 (アドレス 6、ページスキャンの方式 1、予約、Class of Device 3、時計のずれ 2、RSSI つきなら RSSI 1) が
    // 台数だけ続く。予約は、普通の応答で 2 バイト、RSSI つきで 1 バイト
    void onInquiryResult(const uint8_t* p, size_t n, bool withRssi) {
        if (n < 1) return;
        const size_t count = p[0], reserved = withRssi ? 1 : 2, each = 6 + 1 + reserved + 3 + 2 + (withRssi ? 1 : 0);
        if (count == 0 || 1 + count * each > n) return;
        for (size_t i = 0; i < count; i++) {
            const uint8_t* e = p + 1 + i * each;
            const uint8_t* cod = e + 7 + reserved;
            BtInquiryResult r;
            memcpy(r.addr.b, e, 6);
            r.pageScanMode = e[6];
            r.cod = (uint32_t)cod[0] | (uint32_t)cod[1] << 8 | (uint32_t)cod[2] << 16;
            r.clockOffset = get16(cod + 3) & 0x7FFF;
            if (withRssi) r.rssi = (int8_t)cod[5];
            m_l.btInquiryResult(r);
        }
    }
    // 拡張の応答は 1 台ずつ来る。後ろの 240 バイトに「長さ、種類、中身」が並び、種類 0x09 (名前) と 0x08 (短い名前) を読む
    void onExtendedInquiryResult(const uint8_t* p, size_t n) {
        if (n < 15 || p[0] != 1) return;
        BtInquiryResult r;
        memcpy(r.addr.b, p + 1, 6);
        r.pageScanMode = p[7];
        r.cod = (uint32_t)p[9] | (uint32_t)p[10] << 8 | (uint32_t)p[11] << 16;
        r.clockOffset = get16(p + 12) & 0x7FFF;
        r.rssi = (int8_t)p[14];
        char name[241];
        name[0] = '\0';
        for (size_t at = 15; at + 1 < n;) {
            const size_t len = p[at];
            if (len == 0 || at + 1 + len > n) break;
            const uint8_t kind = p[at + 1];
            if (kind == 0x09 || (kind == 0x08 && name[0] == '\0')) {
                memcpy(name, p + at + 2, len - 1);
                name[len - 1] = '\0';
            }
            at += 1 + len;
        }
        if (name[0] != '\0') r.name = name;
        m_l.btInquiryResult(r);
    }

    // ---- リンク ----

    void startAuth(int i) {
        Link& k = m_links[i];
        if (k.authStarted) return;
        k.authStarted = true;
        commandHandle(OP_AUTHENTICATION_REQUESTED, k.handle, -1, i);
    }
    void onEncrypted(int i) {
        Link& k = m_links[i];
        const bool first = !k.encrypted;
        k.encrypted = true;
        // 暗号化を待たせていた、相手からのチャネルの接続を受ける
        for (int c = 0; c < 2; c++)
            if (k.ch[c].pending) {
                k.ch[c].pending = false;
                acceptChannel(i, c, k.ch[c].pendingId);
            }
        if (first && k.outgoing && !k.ch[CH_CONTROL].used) openChannel(i, CH_CONTROL);
    }
    // リンクを切り始める。切れた知らせは freeLink() から出す
    void closeLink(int i, uint16_t reason) {
        Link& k = m_links[i];
        if (k.closing) return;
        k.closing = true;
        k.closeReason = reason;
        k.closeAt = m_now;
        k.hidOpen = false;
        // 切り始めたら、まだ渡していない出力は送らない (相手が閉じたチャネルあてのものも含む)。
        // シグナリング (相手の切断の要求への応答) は、送れるなら送る
        dropQueuedAcl(i, 0xFFFF);
        // リンクの番号を付けておく: 送る前に相手から切れたら、このコマンドは送らない (同じハンドルが別の接続に
        // 使われていると、そちらを切ってしまう)
        if (k.handle != NO_HANDLE)
            commandHandle(OP_DISCONNECT, k.handle, 0x13, i);
        else if (k.outgoing)
            commandAddr(OP_CREATE_CONNECTION_CANCEL, k.addr);
    }
    void freeLink(int i, uint16_t reason) {
        Link& k = m_links[i];
        const BtAddr addr = k.addr;
        if (reason == 0 && k.closing) reason = k.closeReason;
        // 切れたリンクに渡してあったパケットは、コントローラが捨てて数え直さない
        m_aclCredits = (uint16_t)(m_aclCredits + k.aclPending);
        dropQueuedAcl(i);
        resetLink(k);
        m_l.btLinkState(i, addr, BT_LINK_CLOSED, reason);
    }
    static void resetLink(Link& k) {
        const uint8_t gen = k.gen;
        k = Link();
        k.gen = gen;
    }
    // そのリンクあての、まだコントローラに渡していないパケットを捨てる。
    // cid が 0 なら全部、0xFFFF ならシグナリング (切断の応答など) を残してデータだけ、ほかはその CID あてのものだけ
    void dropQueuedAcl(int i, uint16_t cid = 0) {
        int kept = 0;
        for (int q = 0; q < m_aclCount; q++) {
            const QueuedAcl& e = m_acl[(m_aclHead + q) % ACL_QUEUE];
            const uint16_t to_cid = get16(e.data + 6);
            const bool drop = e.link == i && (cid == 0 || (cid == 0xFFFF ? to_cid != 0x0001 : to_cid == cid));
            if (!drop) {
                QueuedAcl& to = m_acl[(m_aclHead + kept) % ACL_QUEUE];
                if (&to != &e) to = e;
                kept++;
            }
        }
        m_aclCount = kept;
    }

    // ---- ACL と L2CAP ----

    // L2CAP のフレームを送る。コントローラの 1 パケットに入る大きさしか送らない (送るものはどれも小さい)
    // setup は、チャネルを開く・閉じるやりとりと SDP の応答 (空けてある分まで使ってよい)
    bool l2capSend(int i, uint16_t cid, const uint8_t* data, size_t size, bool setup = false) {
        Link& k = m_links[i];
        if (k.handle == NO_HANDLE || k.closing || size > L2CAP_TX_MAX || size + 4 > m_aclMtu) return false;
        // HID のレポートで待ち行列を埋めない: チャネルを開く・閉じるやりとりと SDP の応答 (ほかのパッドの分も) を
        // 送れるように
        if (m_aclCount >= (setup ? ACL_QUEUE : ACL_QUEUE_DATA)) {
            m_l.btLog("acl queue full", cid, 0);
            return false;
        }
        QueuedAcl& q = m_acl[(m_aclHead + m_aclCount) % ACL_QUEUE];
        q.link = (uint8_t)i;
        put16(q.data, (uint16_t)(k.handle | 0x2000)); // フレームの先頭 (自動で捨ててよい)
        put16(q.data + 2, (uint16_t)(size + 4));
        put16(q.data + 4, (uint16_t)size);
        put16(q.data + 6, cid);
        memcpy(q.data + 8, data, size);
        q.len = (uint8_t)(8 + size);
        m_aclCount++;
        pumpAcl();
        return true;
    }
    void pumpAcl() {
        while (m_aclCount && m_aclCredits && m_state == State::READY) {
            const QueuedAcl& q = m_acl[m_aclHead];
            const int i = q.link;
            const bool ok = m_tx.btSend(BT_H4_ACL, q.data, q.len);
            m_aclHead = (m_aclHead + 1) % ACL_QUEUE;
            m_aclCount--;
            if (!ok) {
                fault("send failed", 0);
                return;
            }
            m_aclCredits--;
            if (m_links[i].used) m_links[i].aclPending++;
        }
    }

    // コントローラは L2CAP のフレームを分けて渡してくることがある。先頭 (フラグ 2 か 0) で長さを知り、続き (フラグ 1) を足す
    void onAcl(uint16_t handleFlags, const uint8_t* p, size_t n) {
        const int i = findByHandle(handleFlags & 0x0FFF);
        if (i < 0) return;
        Link& k = m_links[i];
        const unsigned pb = (handleFlags >> 12) & 3;
        if (pb != 1) {
            k.rxLen = 0;
            k.rxWant = 0;
            k.rxSkip = false;
        } else if (k.rxSkip || (k.rxLen == 0 && k.rxWant == 0)) {
            return; // 捨てているフレームの続きか、先頭を見ていない続き
        }
        for (size_t at = 0; at < n; at++) {
            if (k.rxLen < L2CAP_RX_MAX) k.rx[k.rxLen] = p[at];
            k.rxLen++;
            if (k.rxLen == 2) {
                const size_t want = (size_t)get16(k.rx) + 4; // 16 ビットに縮める前に比べる (65532 以上だと 4 を足してあふれる)
                if (want > L2CAP_RX_MAX) {
                    m_l.btLog("l2cap frame too long", (uint32_t)want, 0);
                    k.rxSkip = true;
                    k.rxLen = k.rxWant = 0;
                    return;
                }
                k.rxWant = (uint16_t)want;
            }
            if (k.rxWant && k.rxLen == k.rxWant) {
                const uint16_t want = k.rxWant;
                k.rxLen = k.rxWant = 0;
                k.rxSkip = at + 1 < n; // フレームより長く来た分は読まない
                onL2cap(i, get16(k.rx + 2), k.rx + 4, (size_t)want - 4);
                return;
            }
        }
    }

    void onL2cap(int i, uint16_t cid, const uint8_t* p, size_t n) {
        Link& k = m_links[i];
        if (k.closing) return;
        if (cid == 0x0001) {
            // 1 つのフレームにシグナリングのコマンドがいくつか入っていることがある
            while (n >= 4) {
                const size_t len = get16(p + 2);
                if (4 + len > n) break;
                onSignal(i, p[0], p[1], p + 4, len);
                if (!m_links[i].used || m_links[i].closing) return;
                p += 4 + len;
                n -= 4 + len;
            }
            return;
        }
        for (int c = 0; c < CH_COUNT; c++) {
            if (!k.ch[c].open() || k.ch[c].local != cid) continue;
            if (n == 0) return;
            // HID のチャネルは暗号化してから開く。あとから暗号化が止まっている間に来たものは読まない
            if (c != CH_SDP && !k.encrypted) return;
            // 入力と制御の中身を渡すのは、BT_LINK_READY を知らせたあとだけ
            if (c == CH_INTERRUPT) {
                if (k.hidOpen && p[0] == 0xA1 && n > 1) m_l.btHidInput(i, p + 1, n - 1);
            } else if (c == CH_CONTROL) {
                if (p[0] == 0x15) {
                    // VIRTUAL_CABLE_UNPLUG: 相手が登録を消した。こちらも鍵を消して、切る (割り込みチャネルが開く前でも)
                    m_l.btForgetLinkKey(k.addr);
                    return closeLink(i, 0x13);
                }
                if (k.hidOpen) m_l.btHidControl(i, p, n);
            } else {
                onSdp(i, p, n);
            }
            return;
        }
    }

    // SDP の問い合わせ (種類 1、番号 2、長さ 2 (ビッグエンディアン)、中身)。こちらはサービスの記録を 1 つも持たない。
    //   0x02 サービスの検索 → 0x03: 全部で 0 件、今回 0 件、続きなし
    //   0x06 検索と属性     → 0x07: 属性のリストは空 (0x35 0x00)、続きなし
    //   0x04 属性の取得     → 0x01 (エラー 2: その記録は無い)。記録が無いので、どの番号を言われても無い
    // 長さが合わなければエラー 4、ほかの種類にはエラー 3 (要求の形が違う) を返す
    void onSdp(int i, const uint8_t* p, size_t n) {
        if (n < 5) return;
        uint8_t q[5 + 5];
        size_t body = 2;
        uint16_t error = 0;
        if ((size_t)(p[3] << 8 | p[4]) + 5 != n)
            error = 0x0004;
        else if (p[0] == 0x04)
            error = 0x0002;
        else if (p[0] != 0x02 && p[0] != 0x06)
            error = 0x0003;
        q[1] = p[1];
        q[2] = p[2];
        if (error) {
            q[0] = 0x01;
            q[5] = (uint8_t)(error >> 8);
            q[6] = (uint8_t)error;
        } else if (p[0] == 0x02) {
            q[0] = 0x03;
            memset(q + 5, 0, 5);
            body = 5;
        } else {
            q[0] = 0x07;
            q[5] = 0x00;
            q[6] = 0x02;
            q[7] = 0x35;
            q[8] = 0x00;
            q[9] = 0x00;
            body = 5;
        }
        q[3] = 0;
        q[4] = (uint8_t)body;
        l2capSend(i, m_links[i].ch[CH_SDP].remote, q, 5 + body, true);
    }

    bool signal(int i, uint8_t code, uint8_t id, const uint8_t* data, size_t size) {
        uint8_t buf[4 + 40];
        if (size > 40) return false;
        buf[0] = code;
        buf[1] = id;
        put16(buf + 2, (uint16_t)size);
        if (size) memcpy(buf + 4, data, size);
        return l2capSend(i, 0x0001, buf, 4 + size, true);
    }
    uint8_t nextSigId(Link& k) {
        if (++k.sigId == 0) k.sigId = 1;
        return k.sigId;
    }
    static uint16_t localCid(int i, int c) { return (uint16_t)(0x0040 + i * CH_COUNT + c); }
    int chanByLocal(const Link& k, uint16_t cid) const {
        for (int c = 0; c < CH_COUNT; c++)
            if (k.ch[c].used && k.ch[c].local == cid) return c;
        return -1;
    }

    // こちらからチャネルを開く
    void openChannel(int i, int c) {
        Link& k = m_links[i];
        Chan& ch = k.ch[c];
        ch = Chan();
        ch.used = true;
        ch.local = localCid(i, c);
        uint8_t q[4];
        put16(q, c == CH_CONTROL ? PSM_HID_CONTROL : PSM_HID_INTERRUPT);
        put16(q + 2, ch.local);
        ch.reqId = nextSigId(k);
        if (!signal(i, SIG_CONN_REQ, ch.reqId, q, sizeof q)) closeLink(i, BT_CLOSE_L2CAP);
    }
    // 相手からの接続の要求に「成功」を返し、こちらの設定の要求を送る
    void acceptChannel(int i, int c, uint8_t id) {
        Link& k = m_links[i];
        Chan& ch = k.ch[c];
        uint8_t q[8];
        put16(q, ch.local);
        put16(q + 2, ch.remote);
        put16(q + 4, 0);
        put16(q + 6, 0);
        ch.connected = true;
        if (!signal(i, SIG_CONN_RSP, id, q, sizeof q) || !sendConfig(i, c)) channelFailed(i, c);
    }
    // 設定の要求。オプションは付けない (MTU は既定の 672、基本モード)
    bool sendConfig(int i, int c) {
        Link& k = m_links[i];
        uint8_t q[4];
        put16(q, k.ch[c].remote);
        put16(q + 2, 0);
        k.ch[c].reqId = nextSigId(k);
        return signal(i, SIG_CONF_REQ, k.ch[c].reqId, q, sizeof q);
    }
    // チャネルを開けなかった。HID のチャネルならリンクごと切る。SDP なら、そのチャネルだけあきらめる
    void channelFailed(int i, int c) {
        if (c != CH_SDP) return closeLink(i, BT_CLOSE_L2CAP);
        dropQueuedAcl(i, m_links[i].ch[c].remote);
        m_links[i].ch[c] = Chan();
    }
    void channelProgress(int i, int c) {
        Link& k = m_links[i];
        if (!k.ch[c].open() || c == CH_SDP) return;
        if (k.outgoing && c == CH_CONTROL && !k.ch[CH_INTERRUPT].used) return openChannel(i, CH_INTERRUPT);
        if (k.ch[CH_CONTROL].open() && k.ch[CH_INTERRUPT].open() && !k.hidOpen) {
            k.hidOpen = true;
            m_l.btLinkState(i, k.addr, BT_LINK_READY, 0);
        }
    }

    void onSignal(int i, uint8_t code, uint8_t id, const uint8_t* p, size_t n) {
        Link& k = m_links[i];
        if (id == 0) return; // 番号 0 は使わない決まり (こちらの「待っている要求は無い」の 0 と取り違えない)
        switch (code) {
        case SIG_CONN_REQ: {
            if (n < 4) return;
            const uint16_t psm = get16(p), scid = get16(p + 2);
            const int c = psm == PSM_HID_CONTROL ? CH_CONTROL : psm == PSM_HID_INTERRUPT ? CH_INTERRUPT : psm == PSM_SDP ? CH_SDP : -1;
            uint8_t q[8];
            put16(q, 0);
            put16(q + 2, scid);
            put16(q + 6, 0);
            if (c >= 0 && k.ch[c].used && k.ch[c].remote == scid &&
                (k.ch[c].pending ? k.ch[c].pendingId == id : k.ch[c].connected)) {
                // 答えが届く前に、相手が同じ要求を送り直してきた。前と同じ答えをもう一度返す (設定の要求は重ねない)
                put16(q, k.ch[c].local);
                put16(q + 4, k.ch[c].pending ? 0x0001 : 0x0000);
                put16(q + 6, k.ch[c].pending ? 0x0001 : 0x0000);
                signal(i, SIG_CONN_RSP, id, q, sizeof q);
                return;
            }
            if (c < 0 || k.ch[c].used) {
                put16(q + 4, c < 0 ? 0x0002 : 0x0004); // その PSM は無い / 空きが無い
                signal(i, SIG_CONN_RSP, id, q, sizeof q);
                return;
            }
            Chan& ch = k.ch[c];
            ch = Chan();
            ch.used = true;
            ch.local = localCid(i, c);
            ch.remote = scid;
            // SDP は暗号化の前に開かれる (誰にでも答えてよい中身しか無い)
            if (k.encrypted || c == CH_SDP) return acceptChannel(i, c, id);
            // 暗号化がまだなら「保留」と答え、認証を始める (相手が先に始めていれば、その完了を待つ)
            ch.pending = true;
            ch.pendingId = id;
            put16(q, ch.local);
            put16(q + 4, 0x0001); // 保留
            put16(q + 6, 0x0001); // 認証を待っている
            signal(i, SIG_CONN_RSP, id, q, sizeof q);
            startAuth(i);
            break;
        }
        case SIG_CONN_RSP: {
            if (n < 8) return;
            int c = chanByLocal(k, get16(p + 2));
            if (get16(p + 4) > 0x0001) {
                // 断る応答の CID は当てにならない (入っていないことも、別の値のこともある)。要求の番号で、どの
                // チャネルの答えかを決める
                c = -1;
                for (int t = 0; t < CH_COUNT; t++)
                    if (k.ch[t].used && !k.ch[t].connected && k.ch[t].reqId == id) c = t;
            }
            if (c < 0 || k.ch[c].connected || k.ch[c].reqId != id) return;
            const uint16_t result = get16(p + 4);
            if (result == 0x0001) return; // 保留。次の応答を待つ
            k.ch[c].reqId = 0;
            if (result != 0) {
                m_l.btLog("l2cap connection refused", c, result);
                return closeLink(i, BT_CLOSE_L2CAP);
            }
            k.ch[c].remote = get16(p);
            k.ch[c].connected = true;
            if (!sendConfig(i, c)) closeLink(i, BT_CLOSE_L2CAP);
            break;
        }
        case SIG_CONF_REQ: {
            if (n < 4) return;
            const int c = chanByLocal(k, get16(p));
            if (c < 0 || !k.ch[c].connected) {
                uint8_t q[6];
                put16(q, 0x0002); // そのチャネルは無い
                put16(q + 2, get16(p));
                put16(q + 4, 0);
                signal(i, SIG_REJECT, id, q, sizeof q);
                return;
            }
            const uint16_t flags = get16(p + 2);
            uint8_t q[6 + 34];
            bool tooLong = false;
            size_t size = 6;
            uint16_t result = 0, mtu = 0;
            // オプションは「種類、長さ、中身」の並び。MTU (1)、フラッシュの時間 (2)、QoS (3) はそのまま受ける。
            // 再送と流量制御 (4) は基本モード (0) だけ受け、ほかは基本モードを提案して断る
            for (size_t at = 4; at + 2 <= n;) {
                const uint8_t kind = p[at], len = p[at + 1];
                if (at + 2 + len > n) break;
                if ((kind & 0x7F) == 0x01 && len == 2) mtu = get16(p + at + 2);
                if ((kind & 0x7F) == 0x04 && len == 9 && p[at + 2] != 0) {
                    result = 0x0001;
                    q[6] = 0x04;
                    q[7] = 9;
                    memset(q + 8, 0, 9);
                    size = 6 + 11;
                    break;
                }
                if ((kind & 0x7F) > 0x04 && !(kind & 0x80)) { // 知らないオプションで、無視してよい種類でもない
                    result = 0x0003; // 分からなかったオプションを、そのまま付けて返す (入りきらないものは付けない)
                    if (size + 2 + (size_t)len <= sizeof q) {
                        memcpy(q + size, p + at, 2 + (size_t)len);
                        size += 2 + (size_t)len;
                    } else {
                        tooLong = true;
                    }
                }
                at += 2 + (size_t)len;
            }
            if (tooLong) { // どれが分からなかったかを伝えきれないので、理由なしで断る
                result = 0x0002;
                size = 6;
            }
            put16(q, k.ch[c].remote);
            put16(q + 2, (uint16_t)(flags & 1));
            put16(q + 4, result);
            if (!signal(i, SIG_CONF_RSP, id, q, size)) return channelFailed(i, c);
            if (result == 0 && mtu) k.ch[c].remoteMtu = mtu;
            if (result == 0 && !(flags & 1)) {
                k.ch[c].cfgIn = true;
                channelProgress(i, c);
            }
            break;
        }
        case SIG_CONF_RSP: {
            if (n < 6) return;
            const int c = chanByLocal(k, get16(p));
            if (c < 0 || !k.ch[c].connected || k.ch[c].cfgOut || k.ch[c].reqId != id) return;
            const uint16_t result = get16(p + 4);
            if (result == 0x0004) return; // 保留。次の応答を待つ
            if (result != 0) {
                m_l.btLog("l2cap configuration refused", c, result);
                return channelFailed(i, c);
            }
            if (get16(p + 2) & 1) {
                // 相手の答えに続きがある: 空の要求を新しい番号で送って、続きをもらう
                if (!sendConfig(i, c)) channelFailed(i, c);
                return;
            }
            k.ch[c].reqId = 0;
            k.ch[c].cfgOut = true;
            channelProgress(i, c);
            break;
        }
        case SIG_DISC_REQ: {
            if (n < 4) return;
            const int c = chanByLocal(k, get16(p));
            if (c < 0 || k.ch[c].remote != get16(p + 2)) {
                uint8_t q[6];
                put16(q, 0x0002);
                memcpy(q + 2, p, 4);
                signal(i, SIG_REJECT, id, q, sizeof q);
                return;
            }
            signal(i, SIG_DISC_RSP, id, p, 4);
            if (c == CH_SDP) { // SDP は、問い合わせが済むと相手が閉じる。リンクはそのまま
                dropQueuedAcl(i, k.ch[c].remote);
                k.ch[c] = Chan();
                return;
            }
            // HID のチャネルの片方が閉じたら、もう使えないのでリンクごと切る
            closeLink(i, 0x13);
            break;
        }
        case SIG_ECHO_REQ: signal(i, SIG_ECHO_RSP, id, nullptr, 0); break;
        case SIG_INFO_REQ: {
            if (n < 2) return;
            const uint16_t kind = get16(p);
            uint8_t q[12];
            memset(q, 0, sizeof q);
            put16(q, kind);
            size_t size = 4;
            if (kind == 0x0002) { // 拡張の機能: 何も持たない
                size = 8;
            } else if (kind == 0x0003) { // 固定のチャネル: シグナリングだけ
                q[4] = 0x02;
                size = 12;
            } else {
                put16(q + 2, 0x0001); // その種類の情報は無い
            }
            signal(i, SIG_INFO_RSP, id, q, size);
            break;
        }
        case SIG_REJECT:
            // こちらの要求を相手が分からなかった。答えを待っている要求なら、チャネルはもう開かない
            for (int c = 0; c < CH_COUNT; c++)
                if (k.ch[c].used && k.ch[c].reqId == id) {
                    m_l.btLog("l2cap command rejected", id, n >= 2 ? get16(p) : 0);
                    return channelFailed(i, c);
                }
            break;
        case SIG_DISC_RSP:
        case SIG_ECHO_RSP:
        case SIG_INFO_RSP: break;
        default: {
            uint8_t q[2];
            put16(q, 0x0000); // 知らないコマンド
            signal(i, SIG_REJECT, id, q, sizeof q);
            break;
        }
        }
    }

    BtTransport& m_tx;
    BtListener& m_l;
    State m_state = State::IDLE;
    uint32_t m_now = 0;
    unsigned m_initStep = 0;
    Settle m_settle = Settle::NONE;
    uint32_t m_settleAt = 0;
    BtAddr m_local;
    bool m_inquiring = false;
    bool m_simplePairing = true;

    QueuedCommand m_cmds[COMMAND_QUEUE];
    int m_cmdHead = 0, m_cmdCount = 0;
    uint8_t m_cmdCredits = 1;
    bool m_cmdWaiting = false;
    uint16_t m_cmdOpcode = 0;
    int m_cmdLink = -1;
    uint8_t m_cmdGen = 0;
    uint32_t m_cmdSentAt = 0;

    QueuedAcl m_acl[ACL_QUEUE];
    int m_aclHead = 0, m_aclCount = 0;
    uint16_t m_aclCredits = 0, m_aclMtu = 0;

    Link m_links[MAX_LINKS];
};

} // namespace platform
