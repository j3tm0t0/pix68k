// platform/bt_bcm.h (内蔵 Bluetooth のチップにファームウェアを読ませる手順) のテスト (#525)
#include "platform/bt_bcm.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

#include <vector>

using namespace platform;

namespace {

using Bytes = std::vector<uint8_t>;

struct Port : BtBcmPort {
    std::vector<Bytes> sent;
    std::vector<uint32_t> bauds;
    bool ok = true;
    bool btSend(uint8_t type, const uint8_t* data, size_t size) override {
        CHECK_EQ(type, BT_H4_COMMAND);
        sent.push_back(Bytes(data, data + size));
        return ok;
    }
    void btSetBaud(uint32_t baud) override { bauds.push_back(baud); }
};

struct Env {
    Port port;
    BtBcmSetup s{port};
    size_t seen = 0;
    uint32_t now = 0; // onPacket() と setFirmware() に渡す時刻

    void complete(uint16_t opcode, const Bytes& ret = {0}) {
        Bytes p = {0x0E, (uint8_t)(3 + ret.size()), 1, (uint8_t)opcode, (uint8_t)(opcode >> 8)};
        p.insert(p.end(), ret.begin(), ret.end());
        s.onPacket(now, BT_H4_EVENT, p.data(), p.size());
    }
    // 次に送られたコマンドの opcode を確かめ、パラメータを返す
    Bytes expect(uint16_t opcode, int line = __builtin_LINE()) {
        if (seen >= port.sent.size() || (port.sent[seen][0] | port.sent[seen][1] << 8) != opcode) {
            printf("  line %d: expected command %04x\n", line, opcode);
            failures++;
            return Bytes(16, 0);
        }
        const Bytes& d = port.sent[seen++];
        CHECK_EQ(d[2], d.size() - 3);
        return Bytes(d.begin() + 3, d.end());
    }
    void nothing(int line = __builtin_LINE()) {
        if (seen != port.sent.size()) {
            printf("  line %d: unexpected command\n", line);
            failures++;
            seen = port.sent.size();
        }
    }
    // HCI Reset に答え、そのあとの 100 ミリ秒を進める
    void resetDone() {
        complete(0x0C03);
        s.tick(now += BtBcmSetup::RESET_WAIT_MS);
    }
    // Read Local Version の答え (LMP の副版だけ意味がある)
    Bytes version(uint16_t subversion) { return {0, 9, 0, 0, 9, 0x31, 0x01, (uint8_t)subversion, (uint8_t)(subversion >> 8)}; }
};

// 3 つのコマンドが入ったファームウェア: 0xFC4C (5 バイト)、0xFC4C (0 バイト)、0xFC4E (4 バイト)
const Bytes kFirmware = {0x4C, 0xFC, 5, 1, 2, 3, 4, 5, 0x4C, 0xFC, 0, 0x4E, 0xFC, 4, 0xFF, 0xFF, 0xFF, 0xFF};

void testNormal() {
    Env e;
    const BtAddr addr = {{0x48, 0xB9, 0x10, 0x67, 0xCF, 0x2C}};
    e.now = 1000;
    e.s.start(1000, 3000000, &addr);
    e.expect(0x0C03);
    e.complete(0x0C03);
    e.s.tick(1000 + BtBcmSetup::RESET_WAIT_MS - 1); // 答えのあと 100 ミリ秒は、次のコマンドを送らない
    e.nothing();
    e.s.tick(e.now = 1000 + BtBcmSetup::RESET_WAIT_MS);
    e.expect(0x1001);
    e.complete(0x1001, e.version(0x6606));
    CHECK_EQ(e.s.state() == BtBcmSetup::State::WANT_FIRMWARE, true);
    CHECK_EQ(strcmp(e.s.chipName(), "BCM4345C5"), 0);
    CHECK_EQ(e.s.lmpSubversion(), 0x6606);
    e.nothing();
    e.s.tick(100000); // ファームウェアを待つ間は、時間切れにしない (SD カードから読むのに時間がかかる)
    CHECK_EQ(e.s.failed(), false);
    e.now = 100000;
    e.s.setFirmware(e.now, kFirmware.data(), kFirmware.size());
    // 先に速さを上げる (ファームウェアを速く送るため)
    Bytes pre = e.expect(0xFC18);
    CHECK_EQ(pre[2] | pre[3] << 8 | pre[4] << 16, 3000000);
    e.complete(0xFC18);
    CHECK_EQ(e.port.bauds.size(), 1);
    e.nothing();
    e.s.tick(e.now += BtBcmSetup::BAUD_WAIT_MS);
    e.expect(0xFC2E);
    e.now = 100300; // 待ち時間は、答えが来たときから数える (tick() が前に呼ばれた時刻からではない)
    e.complete(0xFC2E);
    e.s.tick(100300 + BtBcmSetup::MINIDRIVER_WAIT_MS - 1);
    e.nothing();
    e.s.tick(100300 + BtBcmSetup::MINIDRIVER_WAIT_MS);
    Bytes r = e.expect(0xFC4C);
    CHECK_EQ(r.size(), 5);
    CHECK_EQ(r[4], 5);
    e.complete(0x0C03); // ほかのコマンドの答えでは進まない
    e.nothing();
    e.now = 100400;
    e.complete(0xFC4C);
    CHECK_EQ(e.expect(0xFC4C).size(), 0);
    e.complete(0xFC4C);
    CHECK_EQ(e.expect(0xFC4E).size(), 4);
    e.now = 101000;
    e.complete(0xFC4E);
    CHECK_EQ(e.s.recordsSent(), 3);
    CHECK_EQ(e.port.bauds.size(), 2); // 動き出したチップは 115200bps に戻るので、こちらも戻す
    CHECK_EQ(e.port.bauds.back(), 115200);
    e.nothing();
    e.s.tick(101000 + BtBcmSetup::LAUNCH_WAIT_MS - 1);
    e.nothing();
    e.s.tick(101000 + BtBcmSetup::LAUNCH_WAIT_MS);
    e.expect(0x0C03);
    e.now = 102000;
    e.complete(0x0C03);
    e.nothing();
    e.s.tick(e.now = 102000 + BtBcmSetup::RESET_WAIT_MS);
    r = e.expect(0xFC18);
    CHECK_EQ(r.size(), 6);
    CHECK_EQ(r[2] | r[3] << 8 | r[4] << 16, 3000000);
    CHECK_EQ(e.port.bauds.size(), 2);
    e.now = 102200;
    e.complete(0xFC18);
    CHECK_EQ(e.port.bauds.size(), 3);
    CHECK_EQ(e.port.bauds.back(), 3000000);
    e.s.tick(102200 + BtBcmSetup::BAUD_WAIT_MS - 1);
    e.nothing();
    e.s.tick(102200 + BtBcmSetup::BAUD_WAIT_MS);
    r = e.expect(0xFC01);
    CHECK_EQ(memcmp(r.data(), addr.b, 6), 0);
    CHECK_EQ(e.s.done(), false);
    e.complete(0xFC01);
    CHECK_EQ(e.s.done(), true);
    e.s.tick(900000);
    CHECK_EQ(e.s.done(), true);
    e.nothing();

    // 速さを変えず、アドレスも書かないとき
    Env k;
    k.s.start(0, 115200, nullptr);
    k.resetDone();
    k.complete(0x1001, k.version(0x6119));
    CHECK_EQ(strcmp(k.s.chipName(), "BCM4345C0"), 0);
    k.s.setFirmware(k.now, kFirmware.data(), kFirmware.size());
    k.complete(0xFC2E);
    k.s.tick(BtBcmSetup::MINIDRIVER_WAIT_MS);
    k.complete(0xFC4C);
    k.complete(0xFC4C);
    k.complete(0xFC4E);
    k.s.tick(k.now += BtBcmSetup::LAUNCH_WAIT_MS);
    k.resetDone();
    CHECK_EQ(k.s.done(), true);
    CHECK_EQ(k.port.bauds.size(), 0);

    CHECK_EQ(strcmp(btBcmChipName(0x2209), "BCM43430A1"), 0);
    CHECK_EQ(strcmp(btBcmChipName(0x410C), "BCM43430B0"), 0);
    CHECK_EQ(btBcmChipName(0x1234) == nullptr, true);
}

void testFailures() {
    // チップが答えない (QEMU や、Bluetooth の無い機種): 0.5 秒待ち、上げた速さでも 0.5 秒待って、止まる
    {
        Env e;
        e.s.start(0, 3000000, nullptr);
        e.s.tick(BtBcmSetup::FIRST_RESET_TIMEOUT_MS - 1);
        CHECK_EQ(e.port.sent.size(), 1);
        e.s.tick(BtBcmSetup::FIRST_RESET_TIMEOUT_MS);
        CHECK_EQ(e.port.bauds.size(), 1);
        CHECK_EQ(e.port.bauds[0], 3000000);
        CHECK_EQ(e.port.sent.size(), 2); // 上げた速さでの HCI Reset
        CHECK_EQ(e.s.failed(), false);
        e.s.tick(2 * BtBcmSetup::FIRST_RESET_TIMEOUT_MS);
        CHECK_EQ(e.s.failed(), true);
        CHECK_EQ(strcmp(e.s.failure(), "the chip does not answer"), 0);
        CHECK_EQ(e.port.bauds.size(), 2); // 速さは元に戻しておく
        CHECK_EQ(e.port.bauds[1], 115200);
        e.complete(0x0C03); // 止まったあとは何もしない
        CHECK_EQ(e.port.sent.size(), 2);
        // やり直せる
        e.s.start(10000, 3000000, nullptr);
        CHECK_EQ(e.s.failed(), false);
        CHECK_EQ(e.port.sent.size(), 3);
        // 速さを上げない設定なら、上げた速さは試さない
        Env k;
        k.s.start(0, 115200, nullptr);
        k.s.tick(BtBcmSetup::FIRST_RESET_TIMEOUT_MS);
        CHECK_EQ(k.s.failed(), true);
        CHECK_EQ(k.port.bauds.size(), 0);
    }
    // 電源を切らずに再起動したあと: チップは前のファームウェアのまま、上げた速さで待っている。読ませ直さない
    {
        Env e;
        const BtAddr addr = {{1, 2, 3, 4, 5, 6}};
        e.s.start(0, 3000000, &addr);
        e.s.tick(e.now = BtBcmSetup::FIRST_RESET_TIMEOUT_MS);
        e.seen = 1;
        e.expect(0x0C03);
        e.complete(0x0C03);
        e.nothing();
        e.s.tick(e.now += BtBcmSetup::RESET_WAIT_MS);
        e.expect(0xFC01);
        e.complete(0xFC01);
        CHECK_EQ(e.s.done(), true);
        CHECK_EQ(e.s.alreadyLoaded(), true);
        CHECK_EQ(e.s.recordsSent(), 0);
        CHECK_EQ(e.port.bauds.size(), 1);
    }
    // 動き出したチップが 2 度目の HCI Reset に答えないときは、0.5 秒おきに送り直す。5 回送っても答えが無ければ止まる
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, e.version(0x6606));
        e.s.setFirmware(e.now, kFirmware.data(), kFirmware.size());
        e.complete(0xFC2E);
        e.s.tick(e.now += BtBcmSetup::MINIDRIVER_WAIT_MS);
        e.complete(0xFC4C);
        e.complete(0xFC4C);
        e.complete(0xFC4E);
        e.s.tick(e.now += BtBcmSetup::LAUNCH_WAIT_MS);
        const size_t before = e.port.sent.size();
        e.s.tick(e.now += BtBcmSetup::RESET2_RETRY_MS - 1);
        CHECK_EQ(e.port.sent.size(), before);
        e.s.tick(e.now += 1);
        CHECK_EQ(e.port.sent.size(), before + 1);
        CHECK_EQ(e.port.sent.back()[0], 0x03);
        e.s.tick(e.now += BtBcmSetup::RESET2_RETRY_MS);
        CHECK_EQ(e.s.reset2Tries(), 3);
        e.resetDone();
        CHECK_EQ(e.s.done(), true);
        Env k;
        k.s.start(0, 115200, nullptr);
        k.resetDone();
        k.complete(0x1001, k.version(0x6606));
        k.s.setFirmware(k.now, kFirmware.data(), kFirmware.size());
        k.complete(0xFC2E);
        k.s.tick(k.now += BtBcmSetup::MINIDRIVER_WAIT_MS);
        k.complete(0xFC4C);
        k.complete(0xFC4C);
        k.complete(0xFC4E);
        k.s.tick(k.now += BtBcmSetup::LAUNCH_WAIT_MS);
        for (unsigned n = 0; n < BtBcmSetup::RESET2_TRIES; n++) {
            CHECK_EQ(k.s.failed(), false);
            k.s.tick(k.now += BtBcmSetup::RESET2_RETRY_MS);
        }
        CHECK_EQ(k.s.failed(), true);
        CHECK_EQ(k.s.reset2Tries(), BtBcmSetup::RESET2_TRIES);
    }
    // 知らないチップ: 名前は無いが、呼び出し側がファームウェアを渡せば進む。渡さなければ止まる
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, e.version(0x1234));
        CHECK_EQ(e.s.chipName() == nullptr, true);
        e.s.noFirmware();
        CHECK_EQ(e.s.failed(), true);
        CHECK_EQ(strcmp(e.s.failure(), "no firmware file"), 0);
    }
    // 壊れたファームウェアは、1 つも送らずに止まる
    for (const Bytes& bad : {Bytes{}, Bytes{0x4C, 0xFC}, Bytes{0x4C, 0xFC, 5, 1, 2, 3, 4}, Bytes{0x4C, 0xFC, 0, 0x4E}}) {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, e.version(0x6606));
        e.s.setFirmware(e.now, bad.data(), bad.size());
        CHECK_EQ(e.s.failed(), true);
        CHECK_EQ(e.port.sent.size(), 2);
    }
    // 途中で断られた、答えが来なくなった、短い答え、送れない
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, e.version(0x6606));
        e.s.setFirmware(e.now, kFirmware.data(), kFirmware.size());
        e.complete(0xFC2E);
        e.s.tick(BtBcmSetup::MINIDRIVER_WAIT_MS);
        e.complete(0xFC4C, {0x12});
        CHECK_EQ(strcmp(e.s.failure(), "the chip refused a command"), 0);
    }
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, e.version(0x6606));
        e.s.setFirmware(e.now, kFirmware.data(), kFirmware.size());
        e.complete(0xFC2E);
        e.s.tick(BtBcmSetup::MINIDRIVER_WAIT_MS);
        e.s.tick(BtBcmSetup::MINIDRIVER_WAIT_MS + BtBcmSetup::COMMAND_TIMEOUT_MS);
        CHECK_EQ(strcmp(e.s.failure(), "the chip stopped answering"), 0);
    }
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        e.resetDone();
        e.complete(0x1001, {0, 9, 0});
        CHECK_EQ(strcmp(e.s.failure(), "short answer"), 0);
        Env w;
        w.port.ok = false;
        w.s.start(0, 115200, nullptr);
        CHECK_EQ(strcmp(w.s.failure(), "cannot write to the UART"), 0);
    }
    // 形の合わないパケットは読まない
    {
        Env e;
        e.s.start(0, 115200, nullptr);
        const uint8_t shortEvent[] = {0x0E, 4, 1, 0x03, 0x0C};
        e.s.onPacket(0, BT_H4_EVENT, shortEvent, sizeof shortEvent);
        const uint8_t other[] = {0x0F, 4, 0, 1, 0x03, 0x0C};
        e.s.onPacket(0, BT_H4_EVENT, other, sizeof other);
        const uint8_t acl[] = {0x0E, 4, 1, 0x03, 0x0C, 0};
        e.s.onPacket(0, BT_H4_ACL, acl, sizeof acl);
        CHECK_EQ(e.s.state() == BtBcmSetup::State::RESET, true);
        e.s.setFirmware(e.now, kFirmware.data(), kFirmware.size()); // 求めていないときは受け取らない
        e.s.noFirmware();
        CHECK_EQ(e.s.state() == BtBcmSetup::State::RESET, true);
    }
}

// Pi 3 系のアドレスと、ファームウェアのファイル名 (#553)
void testPi3Helpers() {
    // raspi3b (3B): 有線 b8:27:eb:d2:a8:9c、Linux の hci0 は B8:27:EB:78:02:36
    {
        const uint8_t mac[6] = {0xb8, 0x27, 0xeb, 0xd2, 0xa8, 0x9c};
        char text[18];
        btPi3AddressFromMac(mac).format(text);
        CHECK_EQ(strcmp(text, "B8:27:EB:78:02:36"), 0);
    }
    // raspi3 (3B+): 有線 b8:27:eb:b0:c2:3f、hci0 は B8:27:EB:1A:68:95
    {
        const uint8_t mac[6] = {0xb8, 0x27, 0xeb, 0xb0, 0xc2, 0x3f};
        const BtAddr a = btPi3AddressFromMac(mac);
        const uint8_t want[6] = {0x95, 0x68, 0x1a, 0xeb, 0x27, 0xb8};
        CHECK_EQ(memcmp(a.b, want, 6), 0);
    }
    char name[64];
    CHECK_EQ(btBcmFirmwareName(name, sizeof name, "BCM43430A1", nullptr), true);
    CHECK_EQ(strcmp(name, "BCM43430A1.hcd"), 0);
    CHECK_EQ(btBcmFirmwareName(name, sizeof name, "BCM43430A1", "raspberrypi,model-zero-2-w"), true);
    CHECK_EQ(strcmp(name, "BCM43430A1.raspberrypi,model-zero-2-w.hcd"), 0);
    CHECK_EQ(btBcmFirmwareName(name, 15, "BCM43430A1", nullptr), true); // ちょうど入る
    CHECK_EQ(btBcmFirmwareName(name, 14, "BCM43430A1", nullptr), false);
    CHECK_EQ(btBcmFirmwareName(name, sizeof name, nullptr, nullptr), false);
}

} // namespace

int main() {
    testNormal();
    testFailures();
    testPi3Helpers();
    return finish();
}
