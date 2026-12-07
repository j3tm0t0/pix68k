// Raspberry Pi の内蔵 Bluetooth (Broadcom / Cypress / Synaptics の BCM43xx) を使えるようにする手順 (#525)。
//
// 電源を入れた直後のチップは ROM のファームウェアで動いていて、そのままでは使いものにならない。UART (H4、115200bps) で
// 次の順に進める (Linux の drivers/bluetooth/btbcm.c、hci_bcm.c と同じ手順)。
//   1. HCI Reset。答えが来てから 100 ミリ秒待つ (チップがリセットを終えるまで、次のコマンドに答えない)
//   2. Read Local Version。LMP の副版の番号でチップの種類が分かる (0x6119 BCM4345C0、0x6606 BCM4345C5 など)
//   3. 呼び出し側が、その名前のファームウェア (<名前>.hcd) を渡す
//   4. Update UART Baud Rate (0xFC18) で速さを上げる (115200bps のままだと、ファームウェアを送るのに 5 秒かかる)。
//      答えが来たら自分の UART も同じ速さにする。そのあと Download Minidriver (0xFC2E)。50 ミリ秒待つ
//   5. .hcd の中身を順に送る。中身は HCI のコマンド (opcode 2 バイト、長さ 1 バイト、パラメータ) が並んだもの。
//      1 つ送るたびに Command Complete を待つ。最後は Launch RAM (0xFC4E)
//   6. チップは新しいファームウェアで動き出し、速さは 115200bps に戻る。自分の UART も戻して 250 ミリ秒待ち、
//      もう一度 HCI Reset (これも 100 ミリ秒待つ)。動き出すのに 250 ミリ秒より長くかかって、この HCI Reset に
//      答えないことがあった (Pi 400)。0.5 秒答えが無ければ送り直す (5 回まで)
//   7. もう一度 Update UART Baud Rate で速さを上げる
//   8. Write BD_ADDR (0xFC01)。ファームウェアを読んだだけのチップは、どの個体も同じ既定のアドレスになる
// どこかで答えが来なくなったら、失敗として止まる (チップが無い、ファームウェアが壊れている、など)。
//
// 電源を切らずに再起動したあとは、チップが前に読んだファームウェアのまま、上げた速さで待っていることがある。
// 115200bps の HCI Reset に 0.5 秒答えが無ければ、上げた速さでもう一度 HCI Reset を送る。そこで答えが来たら、
// ファームウェアは読ませ直さず、アドレスの書き込みだけして終わる。
//
// BtBcmPort は BtTransport に「UART の速さを変える」を足したもの。BtBcmSetup::onPacket() にコントローラからのパケットと
// 時刻を、tick() に時刻を渡す。state() が WANT_FIRMWARE になったら chipName() のファームウェアを読んで setFirmware() で渡す
// (無ければ noFirmware())。DONE になったら BtHost::start() を呼べる。
// ベアメタルでも使えるよう、例外、RTTI、STL、ヒープは使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/bt_host.h"

namespace platform {

struct BtBcmPort : BtTransport {
    // 自分の UART の速さを変える (コントローラは、もうこの速さで待っている)
    virtual void btSetBaud(uint32_t baud) = 0;

protected:
    ~BtBcmPort() = default;
};

// LMP の副版の番号から、ファームウェアのファイル名のもとになるチップの名前を引く。知らなければ nullptr。
// (Linux の btbcm.c の bcm_uart_subver_table のうち、Raspberry Pi に載っているもの)
inline const char* btBcmChipName(uint16_t lmpSubversion) {
    switch (lmpSubversion) {
    case 0x2209: return "BCM43430A1"; // Pi 3B、Zero W、Zero 2 W の一部
    case 0x410C: return "BCM43430B0"; // Zero 2 W の一部
    case 0x2310: return "BCM4343A2"; // Compute Module 0
    case 0x6119: return "BCM4345C0"; // Pi 3B+、3A+、4、5
    case 0x6606: return "BCM4345C5"; // Pi 400、Compute Module 4
    default: return nullptr;
    }
}

// Pi 3 系 (3B、3B+、3A+、Zero 2 W) で、起動のファームウェアが Bluetooth に割り当てるアドレス (#553)。
// 有線の MAC アドレス (B8:27:EB:xx:yy:zz) の下 3 バイトを 0xAAAAAA と XOR したもの (無線は 0x555555)。Linux の device tree の
// local-bd-address と比べて、3B と 3B+ の 1 台ずつで一致を確かめた。mac は上位のバイトが先 (PROPTAG_GET_MAC_ADDRESS の順)、
// BtAddr は下位のバイトが先
inline BtAddr btPi3AddressFromMac(const uint8_t mac[6]) {
    BtAddr a;
    for (int i = 0; i < 6; i++) a.b[i] = (uint8_t)(mac[5 - i] ^ (i < 3 ? 0xAA : 0));
    return a;
}

// ファームウェアのファイル名を out に書く。board が nullptr でなければ、Linux と同じ機種ごとの名前
// (<チップ>.<board>.hcd、例: BCM43430A1.raspberrypi,model-zero-2-w.hcd)、nullptr なら <チップ>.hcd。入りきらなければ false
inline bool btBcmFirmwareName(char* out, size_t size, const char* chip, const char* board) {
    if (size == 0 || chip == nullptr) return false;
    const size_t c = strlen(chip), b = board ? strlen(board) + 1 : 0;
    if (c + b + 5 > size) return false;
    memcpy(out, chip, c);
    size_t at = c;
    if (board) {
        out[at++] = '.';
        memcpy(out + at, board, b - 1);
        at += b - 1;
    }
    memcpy(out + at, ".hcd", 5);
    return true;
}

class BtBcmSetup {
public:
    enum class State : uint8_t {
        IDLE,
        RESET,          // 最初の HCI Reset の答えを待っている
        RESET_WAIT,     // そのあとの 100 ミリ秒
        RESET_FAST,     // 上げた速さでの HCI Reset の答えを待っている (前のファームウェアのまま動いているチップ)
        RESET_FAST_WAIT, // そのあとの 100 ミリ秒
        VERSION,        // Read Local Version の答えを待っている
        WANT_FIRMWARE,  // setFirmware() か noFirmware() を待っている
        PRE_BAUD,       // ファームウェアを送る前の Update UART Baud Rate の答えを待っている
        PRE_BAUD_WAIT,  // UART の速さを変えたあと、落ち着くのを待っている
        MINIDRIVER,     // Download Minidriver の答えを待っている
        MINIDRIVER_WAIT, // そのあとの 50 ミリ秒
        RECORDS,        // .hcd のコマンドを送っている
        LAUNCH_WAIT,    // Launch RAM のあとの 250 ミリ秒
        RESET2,         // 2 度目の HCI Reset の答えを待っている
        RESET2_WAIT,    // そのあとの 100 ミリ秒
        BAUD,           // Update UART Baud Rate の答えを待っている
        BAUD_WAIT,      // UART の速さを変えたあと、落ち着くのを待っている
        ADDRESS,        // Write BD_ADDR の答えを待っている
        DONE,
        FAILED,
    };
    static constexpr uint32_t COMMAND_TIMEOUT_MS = 2000;
    static constexpr uint32_t FIRST_RESET_TIMEOUT_MS = 500; // 最初の HCI Reset の答えを待つ時間
    static constexpr uint32_t RESET2_RETRY_MS = 500;        // 2 度目の HCI Reset を送り直すまでの時間
    static constexpr unsigned RESET2_TRIES = 5;
    static constexpr uint32_t RESET_WAIT_MS = 100, MINIDRIVER_WAIT_MS = 50, LAUNCH_WAIT_MS = 250, BAUD_WAIT_MS = 20;

    explicit BtBcmSetup(BtBcmPort& port) : m_port(port) {}

    // 始める。baud はファームウェアを読んだあとの速さ (115200 ならそのまま)。address は書き込むアドレス
    // (nullptr なら書かない)
    void start(uint32_t now, uint32_t baud, const BtAddr* address) {
        m_now = now;
        m_baud = baud;
        m_haveAddress = address != nullptr;
        if (address) m_address = *address;
        m_fw = nullptr;
        m_fwSize = m_fwAt = 0;
        m_records = 0;
        m_chip = nullptr;
        m_subversion = 0;
        m_why = "";
        m_alreadyLoaded = false;
        send(State::RESET, 0x0C03, nullptr, 0);
    }

    State state() const { return m_state; }
    State failedAt() const { return m_failedAt; } // FAILED のとき、どの段階で止まったか
    bool done() const { return m_state == State::DONE; }
    bool failed() const { return m_state == State::FAILED; }
    const char* failure() const { return m_why; }                // 失敗の理由 (英語の短い文)
    const char* chipName() const { return m_chip; }              // WANT_FIRMWARE 以降。知らないチップなら nullptr
    uint16_t lmpSubversion() const { return m_subversion; }
    unsigned recordsSent() const { return m_records; }
    unsigned reset2Tries() const { return m_reset2Tries; } // 2 度目の HCI Reset を送った回数
    // チップが前に読んだファームウェアのまま動いていて、読ませ直さなかった
    bool alreadyLoaded() const { return m_alreadyLoaded; }

    // WANT_FIRMWARE のときに呼ぶ。data は DONE か FAILED になるまで残しておくこと
    void setFirmware(uint32_t now, const uint8_t* data, size_t size) {
        if (m_state != State::WANT_FIRMWARE) return;
        m_now = now;
        // 送る前に、最後まで形が合っているかを確かめる (途中まで送ってから気づくと、チップが中途半端な状態で残る)
        size_t at = 0;
        unsigned count = 0;
        while (at < size) {
            if (size - at < 3 || size - at - 3 < data[at + 2]) return fail("the firmware file is damaged");
            at += 3 + (size_t)data[at + 2];
            count++;
        }
        if (count == 0) return fail("the firmware file is empty");
        m_fw = data;
        m_fwSize = size;
        m_fwAt = 0;
        if (m_baud != 115200)
            sendBaud(State::PRE_BAUD);
        else
            send(State::MINIDRIVER, 0xFC2E, nullptr, 0);
    }
    void noFirmware() {
        if (m_state == State::WANT_FIRMWARE) fail("no firmware file");
    }

    void tick(uint32_t now) {
        m_now = now;
        switch (m_state) {
        case State::RESET_WAIT:
            if (now - m_since >= RESET_WAIT_MS) send(State::VERSION, 0x1001, nullptr, 0);
            break;
        case State::RESET2_WAIT:
            if (now - m_since >= RESET_WAIT_MS) afterReset2();
            break;
        case State::RESET_FAST_WAIT:
            if (now - m_since >= RESET_WAIT_MS) afterBaud();
            break;
        case State::RESET:
            if (now - m_since < FIRST_RESET_TIMEOUT_MS) break;
            if (m_baud == 115200) return fail("the chip does not answer");
            m_port.btSetBaud(m_baud);
            send(State::RESET_FAST, 0x0C03, nullptr, 0);
            break;
        case State::RESET_FAST:
            if (now - m_since < FIRST_RESET_TIMEOUT_MS) break;
            m_port.btSetBaud(115200);
            fail("the chip does not answer");
            break;
        case State::PRE_BAUD_WAIT:
            if (now - m_since >= BAUD_WAIT_MS) send(State::MINIDRIVER, 0xFC2E, nullptr, 0);
            break;
        case State::MINIDRIVER_WAIT:
            if (now - m_since >= MINIDRIVER_WAIT_MS) sendRecord();
            break;
        case State::LAUNCH_WAIT:
            if (now - m_since >= LAUNCH_WAIT_MS) {
                m_reset2Tries = 1;
                send(State::RESET2, 0x0C03, nullptr, 0);
            }
            break;
        case State::RESET2:
            if (now - m_since < RESET2_RETRY_MS) break;
            if (m_reset2Tries >= RESET2_TRIES) return fail("the chip stopped answering");
            m_reset2Tries++;
            send(State::RESET2, 0x0C03, nullptr, 0);
            break;
        case State::BAUD_WAIT:
            if (now - m_since >= BAUD_WAIT_MS) afterBaud();
            break;
        case State::VERSION:
        case State::PRE_BAUD:
        case State::MINIDRIVER:
        case State::RECORDS:
        case State::BAUD:
        case State::ADDRESS:
            if (now - m_since >= COMMAND_TIMEOUT_MS) fail("the chip stopped answering");
            break;
        default: break;
        }
    }

    // コントローラから来たパケット (type は BT_H4_EVENT など、p はヘッダから)。Command Complete だけを見る。
    // now は今の時刻 (このあとの待ち時間を、答えが来たときから数えるため)
    void onPacket(uint32_t now, uint8_t type, const uint8_t* p, size_t n) {
        m_now = now;
        if (type != BT_H4_EVENT || n < 6 || p[0] != 0x0E || (size_t)p[1] + 2 > n || p[1] < 4) return;
        const uint16_t opcode = (uint16_t)(p[3] | p[4] << 8);
        if (opcode != m_opcode || !waiting()) return;
        const uint8_t status = p[5];
        const uint8_t* ret = p + 6;
        const size_t len = (size_t)p[1] - 4;
        if (status != 0) return fail("the chip refused a command");
        switch (m_state) {
        case State::RESET:
            m_state = State::RESET_WAIT;
            m_since = m_now;
            break;
        case State::RESET_FAST:
            m_alreadyLoaded = true;
            m_state = State::RESET_FAST_WAIT;
            m_since = m_now;
            break;
        case State::VERSION:
            if (len < 8) return fail("short answer");
            m_subversion = (uint16_t)(ret[6] | ret[7] << 8);
            m_chip = btBcmChipName(m_subversion);
            m_state = State::WANT_FIRMWARE;
            break;
        case State::MINIDRIVER:
            m_state = State::MINIDRIVER_WAIT;
            m_since = m_now;
            break;
        case State::RECORDS:
            if (m_fwAt < m_fwSize) {
                sendRecord();
            } else {
                // Launch RAM に答えたチップは、新しいファームウェアで 115200bps から動き出す
                if (m_baud != 115200) m_port.btSetBaud(115200);
                m_state = State::LAUNCH_WAIT;
                m_since = m_now;
            }
            break;
        case State::PRE_BAUD:
            m_port.btSetBaud(m_baud);
            m_state = State::PRE_BAUD_WAIT;
            m_since = m_now;
            break;
        case State::RESET2:
            m_state = State::RESET2_WAIT;
            m_since = m_now;
            break;
        case State::BAUD:
            m_port.btSetBaud(m_baud);
            m_state = State::BAUD_WAIT;
            m_since = m_now;
            break;
        case State::ADDRESS: m_state = State::DONE; break;
        default: break;
        }
    }

private:
    bool waiting() const {
        return m_state == State::RESET || m_state == State::RESET_FAST || m_state == State::VERSION || m_state == State::PRE_BAUD || m_state == State::MINIDRIVER || m_state == State::RECORDS ||
               m_state == State::RESET2 || m_state == State::BAUD || m_state == State::ADDRESS;
    }
    void fail(const char* why) {
        m_failedAt = m_state;
        m_state = State::FAILED;
        m_why = why;
    }
    void send(State next, uint16_t opcode, const uint8_t* param, size_t len) {
        uint8_t buf[3 + 255];
        buf[0] = (uint8_t)opcode;
        buf[1] = (uint8_t)(opcode >> 8);
        buf[2] = (uint8_t)len;
        if (len) memcpy(buf + 3, param, len);
        m_opcode = opcode;
        m_state = next;
        m_since = m_now;
        if (!m_port.btSend(BT_H4_COMMAND, buf, 3 + len)) fail("cannot write to the UART");
    }
    // .hcd の次のコマンドを送る (形は setFirmware() で確かめてある)
    void sendRecord() {
        const uint8_t* r = m_fw + m_fwAt;
        const size_t len = r[2];
        m_fwAt += 3 + len;
        m_records++;
        send(State::RECORDS, (uint16_t)(r[0] | r[1] << 8), r + 3, len);
    }
    void afterReset2() {
        if (m_baud != 115200)
            sendBaud(State::BAUD);
        else
            afterBaud();
    }
    void sendBaud(State next) {
        uint8_t q[6] = {0, 0, (uint8_t)m_baud, (uint8_t)(m_baud >> 8), (uint8_t)(m_baud >> 16), (uint8_t)(m_baud >> 24)};
        send(next, 0xFC18, q, sizeof q);
    }
    void afterBaud() {
        if (m_haveAddress)
            send(State::ADDRESS, 0xFC01, m_address.b, 6);
        else
            m_state = State::DONE;
    }

    BtBcmPort& m_port;
    State m_state = State::IDLE;
    State m_failedAt = State::IDLE;
    uint32_t m_now = 0, m_since = 0, m_baud = 115200;
    uint16_t m_opcode = 0, m_subversion = 0;
    const char* m_chip = nullptr;
    const char* m_why = "";
    bool m_haveAddress = false;
    bool m_alreadyLoaded = false;
    BtAddr m_address;
    const uint8_t* m_fw = nullptr;
    size_t m_fwSize = 0, m_fwAt = 0;
    unsigned m_records = 0;
    unsigned m_reset2Tries = 0;
};

} // namespace platform
