// platform/bt_host.h (Bluetooth の HID ホスト)、bt_h4.h、bt_ds4.h、bt_dualsense.h のテスト (#525、#548)。
// コントローラとパッドの役を、台本どおりにイベントを返す偽物でする。
#include "platform/bt_ds4.h"
#include "platform/bt_dualsense.h"
#include "platform/bt_h4.h"
#include "platform/bt_host.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include <string>
#include <vector>

using namespace platform;

namespace {

using Bytes = std::vector<uint8_t>;

const BtAddr kLocal = {{0x48, 0xB9, 0x10, 0x67, 0xCF, 0x2C}};
const BtAddr kPad = {{0x11, 0x22, 0x33, 0x44, 0x55, 0x66}};
const BtAddr kOther = {{0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}};
const uint16_t kHandle = 0x000B;

struct Sent {
    uint8_t type;
    Bytes data;
    uint16_t opcode() const { return (uint16_t)(data[0] | data[1] << 8); }
};

// 送られたパケットをためる。コントローラの答えは、テストが自分で onPacket() に入れる
struct Fake : BtTransport, BtListener {
    std::vector<Sent> sent;
    bool sendOk = true;
    bool isReady = false;
    std::string fault;
    std::vector<BtInquiryResult> found;
    std::vector<std::string> foundNames;
    int inquiryDone = 0;
    std::string remoteName;
    bool accept = true;
    bool haveKey = false;
    uint8_t key[16] = {};
    uint8_t keyType = 0xFF;
    int stored = 0, forgotten = 0;
    std::vector<std::pair<BtLinkState, uint16_t>> states;
    std::vector<Bytes> inputs, controls;
    std::vector<std::string> logs;

    bool btSend(uint8_t type, const uint8_t* data, size_t size) override {
        sent.push_back({type, Bytes(data, data + size)});
        return sendOk;
    }
    void btReady(const BtAddr& local) override { isReady = local == kLocal; }
    void btFault(const char* what, uint32_t) override { fault = what; }
    void btInquiryResult(const BtInquiryResult& r) override {
        found.push_back(r);
        foundNames.push_back(r.name ? r.name : "");
    }
    void btInquiryDone() override { inquiryDone++; }
    void btRemoteName(const BtAddr&, const char* name) override { remoteName = name; }
    bool btAcceptConnection(const BtAddr& a, uint32_t) override { return accept && a == kPad; }
    bool btLoadLinkKey(const BtAddr& a, uint8_t* out) override {
        if (!haveKey || a != kPad) return false;
        memcpy(out, key, 16);
        return true;
    }
    void btStoreLinkKey(const BtAddr&, const uint8_t* k, uint8_t type) override {
        memcpy(key, k, 16);
        keyType = type;
        haveKey = true;
        stored++;
    }
    void btForgetLinkKey(const BtAddr&) override {
        haveKey = false;
        forgotten++;
    }
    void btLinkState(int, const BtAddr&, BtLinkState s, uint16_t reason) override { states.push_back({s, reason}); }
    void btHidInput(int, const uint8_t* d, size_t n) override { inputs.push_back(Bytes(d, d + n)); }
    void btHidControl(int, const uint8_t* d, size_t n) override { controls.push_back(Bytes(d, d + n)); }
    void btLog(const char* text, uint32_t, uint32_t) override { logs.push_back(text); }
};

struct Env {
    Fake f;
    BtHost h{f, f};
    size_t seen = 0; // sent のうち、もう確かめた数
    uint32_t now = 1000;

    void event(uint8_t code, const Bytes& param) {
        Bytes p = {code, (uint8_t)param.size()};
        p.insert(p.end(), param.begin(), param.end());
        h.onPacket(BT_H4_EVENT, p.data(), p.size());
    }
    void complete(uint16_t opcode, const Bytes& ret = {0}) {
        Bytes p = {1, (uint8_t)opcode, (uint8_t)(opcode >> 8)};
        p.insert(p.end(), ret.begin(), ret.end());
        event(0x0E, p);
    }
    void status(uint16_t opcode, uint8_t st = 0) { event(0x0F, {st, 1, (uint8_t)opcode, (uint8_t)(opcode >> 8)}); }
    // 次に送られたものが、その opcode のコマンドであること。中身を返す (opcode と長さの 3 バイトを除く)
    Bytes expectCommand(uint16_t opcode, int line = __builtin_LINE()) {
        if (seen >= f.sent.size() || f.sent[seen].type != BT_H4_COMMAND || f.sent[seen].opcode() != opcode) {
            printf("  line %d: expected command %04x, got %s\n", line, opcode,
                   seen >= f.sent.size() ? "nothing" : f.sent[seen].type == BT_H4_COMMAND ? "another command" : "acl");
            if (seen < f.sent.size() && f.sent[seen].type == BT_H4_COMMAND) printf("    (%04x)\n", f.sent[seen].opcode());
            failures++;
            return Bytes(32, 0);
        }
        const Bytes& d = f.sent[seen++].data;
        CHECK_EQ(d[2], d.size() - 3);
        return Bytes(d.begin() + 3, d.end());
    }
    // 次に送られたものが ACL で、その CID あての L2CAP のフレームであること。中身を返す
    Bytes expectL2cap(uint16_t cid, uint16_t handle = kHandle, int line = __builtin_LINE()) {
        if (seen >= f.sent.size() || f.sent[seen].type != BT_H4_ACL) {
            printf("  line %d: expected acl\n", line);
            failures++;
            return Bytes(32, 0);
        }
        const Bytes& d = f.sent[seen++].data;
        CHECK_EQ(d[0] | d[1] << 8, handle | 0x2000);
        CHECK_EQ(d[2] | d[3] << 8, d.size() - 4);
        CHECK_EQ(d[4] | d[5] << 8, d.size() - 8);
        CHECK_EQ(d[6] | d[7] << 8, cid);
        return Bytes(d.begin() + 8, d.end());
    }
    void expectNothing(int line = __builtin_LINE()) {
        if (f.sent.size() != seen) {
            printf("  line %d: unexpected packet\n", line);
            failures++;
            seen = f.sent.size();
        }
    }

    // パッドから来る L2CAP のフレーム (1 つの ACL のパケットで)
    void l2cap(uint16_t cid, const Bytes& payload, uint16_t handle = kHandle) {
        Bytes p = {(uint8_t)handle, (uint8_t)(handle >> 8 | 0x20), 0, 0, (uint8_t)payload.size(), (uint8_t)(payload.size() >> 8), (uint8_t)cid,
                   (uint8_t)(cid >> 8)};
        p.insert(p.end(), payload.begin(), payload.end());
        p[2] = (uint8_t)(p.size() - 4);
        p[3] = (uint8_t)((p.size() - 4) >> 8);
        h.onPacket(BT_H4_ACL, p.data(), p.size());
    }
    void signal(uint8_t code, uint8_t id, const Bytes& data) {
        Bytes p = {code, id, (uint8_t)data.size(), 0};
        p.insert(p.end(), data.begin(), data.end());
        l2cap(1, p);
    }

    // HCI Reset に答え、そのあとの待ち (RESET_SETTLE_MS) を進める
    void resetDone() {
        complete(0x0C03);
        h.tick(now);
        h.tick(now += BtHost::RESET_SETTLE_MS);
    }
    void init(uint16_t aclMtu = 1021, uint16_t aclPackets = 200) {
        h.start(now);
        expectCommand(0x0C03);
        complete(0x0C03);
        expectNothing(); // 答えのあと、決めた時間がたつまで次のコマンドを送らない
        h.tick(now);
        h.tick(now + BtHost::RESET_SETTLE_MS - 1);
        expectNothing();
        h.tick(now += BtHost::RESET_SETTLE_MS);
        expectCommand(0x1009);
        complete(0x1009, {0, 0x48, 0xB9, 0x10, 0x67, 0xCF, 0x2C});
        expectCommand(0x1005);
        complete(0x1005, {0, (uint8_t)aclMtu, (uint8_t)(aclMtu >> 8), 64, (uint8_t)aclPackets, (uint8_t)(aclPackets >> 8), 1, 0});
        CHECK_EQ(expectCommand(0x0C01).size(), 8);
        complete(0x0C01);
        CHECK_EQ(expectCommand(0x0C56)[0], 1);
        complete(0x0C56);
        CHECK_EQ(expectCommand(0x0C45)[0], 2);
        complete(0x0C45);
        expectCommand(0x0C24);
        complete(0x0C24);
        expectCommand(0x080F);
        complete(0x080F);
        CHECK_EQ(expectCommand(0x0C1A)[0], 2);
        CHECK_EQ(f.isReady, false);
        complete(0x0C1A);
        CHECK_EQ(f.isReady, true);
        CHECK_EQ(h.ready(), true);
        expectNothing();
    }

    Bytes addr(const BtAddr& a, std::initializer_list<uint8_t> more = {}) {
        Bytes p(a.b, a.b + 6);
        p.insert(p.end(), more);
        return p;
    }
    void connectionComplete(const BtAddr& a, uint8_t st = 0, uint16_t handle = kHandle) {
        Bytes p = {st, (uint8_t)handle, (uint8_t)(handle >> 8)};
        p.insert(p.end(), a.b, a.b + 6);
        p.push_back(1);
        p.push_back(0);
        event(0x03, p);
    }

    // こちらからつなぎ、Just Works でペアリングして、暗号化が済むところまで
    int connectAndPair() {
        const int link = h.connect(kPad, 1, 0x1234, true);
        CHECK_EQ(link, 0);
        const Bytes cc = expectCommand(0x0405);
        CHECK_EQ(memcmp(cc.data(), kPad.b, 6), 0);
        CHECK_EQ(cc[10] | cc[11] << 8, 0x9234);
        status(0x0405);
        connectionComplete(kPad);
        CHECK_EQ(expectCommand(0x0411)[0], kHandle);
        status(0x0411);
        // 鍵を聞かれる: 登録のやり直しなので「無い」と答える
        event(0x17, addr(kPad));
        expectCommand(0x040C);
        complete(0x040C, addr(kPad, {}));
        // IO Capability: 表示も入力も無い
        event(0x31, addr(kPad));
        const Bytes io = expectCommand(0x042B);
        CHECK_EQ(io[6], 3);
        CHECK_EQ(io[7], 0);
        complete(0x042B);
        event(0x32, addr(kPad, {3, 0, 4}));
        event(0x33, addr(kPad, {0x40, 0xE2, 0x01, 0x00}));
        expectCommand(0x042C);
        complete(0x042C);
        Bytes done = {0};
        done.insert(done.end(), kPad.b, kPad.b + 6);
        event(0x36, done);
        Bytes key = addr(kPad);
        for (int i = 0; i < 16; i++) key.push_back((uint8_t)(0xA0 + i));
        key.push_back(4);
        event(0x18, key);
        CHECK_EQ(f.stored, 1);
        CHECK_EQ(f.key[15], 0xAF);
        CHECK_EQ(f.keyType, 4);
        event(0x06, {0, (uint8_t)kHandle, 0});
        const Bytes enc = expectCommand(0x0413);
        CHECK_EQ(enc[2], 1);
        status(0x0413);
        event(0x08, {0, (uint8_t)kHandle, 0, 1});
        return link;
    }
    // こちらから開く HID のチャネル (psm、こちらの CID、相手の CID)
    void openOutgoing(uint16_t psm, uint16_t local, uint16_t remote) {
        const Bytes req = expectL2cap(1);
        CHECK_EQ(req[0], 0x02);
        CHECK_EQ(req[4] | req[5] << 8, psm);
        CHECK_EQ(req[6] | req[7] << 8, local);
        signal(0x03, req[1], {(uint8_t)remote, 0, (uint8_t)local, 0, 0, 0, 0, 0});
        const Bytes conf = expectL2cap(1);
        CHECK_EQ(conf[0], 0x04);
        CHECK_EQ(conf[4] | conf[5] << 8, remote);
        // 相手の設定の要求 (MTU 672)
        signal(0x04, 0x55, {(uint8_t)local, 0, 0, 0, 0x01, 0x02, 0xA0, 0x02});
        const Bytes rsp = expectL2cap(1);
        CHECK_EQ(rsp[0], 0x05);
        CHECK_EQ(rsp[1], 0x55);
        CHECK_EQ(rsp[4] | rsp[5] << 8, remote);
        CHECK_EQ(rsp[8] | rsp[9] << 8, 0);
        // こちらの設定の要求への答え
        signal(0x05, conf[1], {(uint8_t)local, 0, 0, 0, 0, 0});
    }
};

Bytes shortReport() { return {0x01, 0x10, 0xF0, 0x80, 0x7F, 0x26, 0x31, 0x01, 0x40, 0xFF}; }
Bytes fullReport() {
    Bytes r(78, 0);
    r[0] = 0x11;
    r[1] = 0xC0;
    r[3] = 0x10;
    r[4] = 0xF0;
    r[5] = 0x80;
    r[6] = 0x7F;
    r[7] = 0x26;
    r[8] = 0x31;
    r[9] = 0x01;
    r[10] = 0x40;
    r[11] = 0xFF;
    const uint32_t crc = ds4Crc(0xA1, r.data(), 74);
    for (int i = 0; i < 4; i++) r[74 + i] = (uint8_t)(crc >> (8 * i));
    return r;
}

void testInit() {
    Env e;
    e.init();
    CHECK_EQ(e.h.localAddr() == kLocal, true);
    char text[18];
    kLocal.format(text);
    CHECK_EQ(strcmp(text, "2C:CF:67:10:B9:48"), 0);
    BtAddr parsed;
    CHECK_EQ(BtAddr::parse("2c:cf:67:10:b9:48", parsed) && parsed == kLocal, true);
    CHECK_EQ(BtAddr::parse("2c:cf:67:10:b9", parsed), false);
    CHECK_EQ(BtAddr::parse("2c:cf:67:10:b9:4g", parsed), false);
    CHECK_EQ(BtAddr::parse("2c:cf:67:10:b9:48:", parsed), false);

    // Simple Pairing と拡張の探索を持たないコントローラでも、初期化は終わる
    Env old;
    old.h.start(0);
    old.expectCommand(0x0C03);
    old.resetDone();
    old.expectCommand(0x1009);
    old.complete(0x1009, {0, 0x48, 0xB9, 0x10, 0x67, 0xCF, 0x2C});
    old.expectCommand(0x1005);
    old.complete(0x1005, {0, 0x36, 0x01, 64, 4, 0, 1, 0});
    old.expectCommand(0x0C01);
    old.complete(0x0C01);
    old.expectCommand(0x0C56);
    old.complete(0x0C56, {0x01});
    old.expectCommand(0x0C45);
    old.complete(0x0C45, {0x01});
    old.expectCommand(0x0C24);
    CHECK_EQ(old.f.fault.empty(), true);

    // 無くてもよいコマンドを、コントローラが Command Status で断ってきても先へ進む
    Env st;
    st.h.start(0);
    st.resetDone();
    st.complete(0x1009, {0, 0x48, 0xB9, 0x10, 0x67, 0xCF, 0x2C});
    st.complete(0x1005, {0, 0x36, 0x01, 64, 4, 0, 1, 0});
    st.complete(0x0C01);
    st.status(0x0C56, 0x01);
    st.status(0x0C45, 0x01);
    st.seen = st.f.sent.size() - 1;
    st.expectCommand(0x0C24);
    CHECK_EQ(st.f.fault.empty(), true);
    st.status(0x0C24, 0x01); // 必要なコマンドなら止まる
    CHECK_EQ(st.f.fault == "init command failed", true);

    // Reset に答えが来なければ、時間切れで止まる
    Env dead;
    dead.h.start(0);
    dead.expectCommand(0x0C03);
    dead.h.tick(BtHost::COMMAND_TIMEOUT_MS - 1);
    CHECK_EQ(dead.h.faulted(), false);
    dead.h.tick(BtHost::COMMAND_TIMEOUT_MS);
    CHECK_EQ(dead.h.faulted(), true);
    CHECK_EQ(dead.f.fault == "command timeout", true);
    dead.complete(0x0C03); // 止まったあとは何もしない
    dead.expectNothing();
    CHECK_EQ(dead.h.startInquiry(), false);
    // start() でやり直せる
    dead.h.start(10000);
    dead.expectCommand(0x0C03);
    CHECK_EQ(dead.h.faulted(), false);

    // 初期化のコマンドが失敗したとき、バッファの大きさがおかしいとき、送れないとき
    Env bad;
    bad.h.start(0);
    bad.expectCommand(0x0C03);
    bad.complete(0x0C03, {0x03});
    CHECK_EQ(bad.f.fault == "init command failed", true);
    Env buf;
    buf.h.start(0);
    buf.resetDone();
    buf.complete(0x1009, {0, 1, 2, 3, 4, 5, 6});
    buf.complete(0x1005, {0, 99, 0x00, 64, 4, 0, 1, 0}); // 出力レポートが 1 パケットに入らない
    CHECK_EQ(buf.f.fault == "bad buffer size", true);
    Env tx;
    tx.f.sendOk = false;
    tx.h.start(0);
    CHECK_EQ(tx.f.fault == "send failed", true);

    // 関係ないコマンドの完了 (opcode 0 の知らせなど) では先へ進まない
    Env nop;
    nop.h.start(0);
    nop.expectCommand(0x0C03);
    nop.complete(0x0000, {});
    nop.complete(0x1009, {0, 1, 2, 3, 4, 5, 6});
    nop.expectNothing();
    nop.resetDone();
    nop.expectCommand(0x1009);

    // 短すぎるイベント、長さの合わないパケットは読まない
    Env junk;
    junk.init();
    const uint8_t shortEvent[] = {0x03, 11, 0};
    junk.h.onPacket(BT_H4_EVENT, shortEvent, sizeof shortEvent);
    const uint8_t one[] = {0x0E};
    junk.h.onPacket(BT_H4_EVENT, one, sizeof one);
    for (int code = 0; code < 0x40; code++)
        if (code != 0x10) junk.event((uint8_t)code, {});
    junk.expectNothing();
    CHECK_EQ(junk.h.ready(), true);
    junk.event(0x10, {0x42});
    CHECK_EQ(junk.f.fault == "hardware error", true);
}

void testInquiry() {
    Env e;
    CHECK_EQ(e.h.startInquiry(), false); // 初期化の前
    e.init();
    CHECK_EQ(e.h.startInquiry(8), true);
    const Bytes q = e.expectCommand(0x0401);
    CHECK_EQ(q[0], 0x33);
    CHECK_EQ(q[1], 0x8B);
    CHECK_EQ(q[2], 0x9E);
    CHECK_EQ(q[3], 8);
    CHECK_EQ(e.h.startInquiry(), false); // 探している間は重ねて始めない
    CHECK_EQ(e.h.connect(kPad), -1);     // つなぐこともできない
    e.status(0x0401);
    // 普通の応答 (2 台分)
    Bytes r = {2};
    r.insert(r.end(), kPad.b, kPad.b + 6);
    r.insert(r.end(), {1, 0, 0, 0x08, 0x25, 0x00, 0x34, 0x92}); // ページスキャンの方式、予約 2、Class of Device、時計のずれ
    r.insert(r.end(), kOther.b, kOther.b + 6);
    r.insert(r.end(), {2, 0, 0, 0x0C, 0x01, 0x5A, 0x78, 0x56});
    e.event(0x02, r);
    CHECK_EQ(e.f.found.size(), 2);
    CHECK_EQ(e.f.found[0].addr == kPad, true);
    CHECK_EQ(e.f.found[0].cod, 0x002508);
    CHECK_EQ(btCodIsGamepad(e.f.found[0].cod), true);
    CHECK_EQ(e.f.found[0].pageScanMode, 1);
    CHECK_EQ(e.f.found[0].clockOffset, 0x1234);
    CHECK_EQ(e.f.found[0].rssi, 127);
    CHECK_EQ(e.f.found[1].addr == kOther, true);
    CHECK_EQ(e.f.found[1].cod, 0x5A010C);
    CHECK_EQ(btCodIsGamepad(e.f.found[1].cod), false);
    CHECK_EQ(e.f.found[1].pageScanMode, 2);
    CHECK_EQ(e.f.found[1].clockOffset, 0x5678);
    // RSSI つきの応答
    Bytes s = {2};
    s.insert(s.end(), kOther.b, kOther.b + 6);
    s.insert(s.end(), {1, 0, 0x0C, 0x01, 0x5A, 0x00, 0x00, 0xB0});
    s.insert(s.end(), kPad.b, kPad.b + 6);
    s.insert(s.end(), {1, 0, 0x08, 0x25, 0x00, 0x34, 0x12, 0xC4});
    e.event(0x22, s);
    CHECK_EQ(e.f.found.size(), 4);
    CHECK_EQ(e.f.found[2].addr == kOther, true);
    CHECK_EQ(e.f.found[2].rssi, -80);
    e.f.found.erase(e.f.found.begin() + 2);
    e.f.foundNames.erase(e.f.foundNames.begin() + 2);
    CHECK_EQ(e.f.found[2].addr == kPad, true);
    CHECK_EQ(e.f.found[2].cod, 0x002508);
    CHECK_EQ(e.f.found[2].clockOffset, 0x1234);
    CHECK_EQ(e.f.found[2].rssi, -60);
    // 拡張の応答 (名前つき)
    Bytes x = {1};
    x.insert(x.end(), kPad.b, kPad.b + 6);
    x.insert(x.end(), {1, 0, 0x08, 0x25, 0x00, 0x34, 0x12, 0xD0});
    const char name[] = "Wireless Controller";
    x.insert(x.end(), {3, 0x03, 0x24, 0x11}); // サービスの一覧 (読まない)
    x.push_back((uint8_t)sizeof name);         // 長さ = 種類 1 + 名前 19
    x.push_back(0x09);
    x.insert(x.end(), name, name + sizeof name - 1);
    x.resize(1 + 14 + 240, 0);
    e.event(0x2F, x);
    CHECK_EQ(e.f.found.size(), 4);
    CHECK_EQ(e.f.foundNames[3] == "Wireless Controller", true);
    CHECK_EQ(e.f.found[3].rssi, -48);
    // 台数と長さの合わない応答は読まない
    e.event(0x02, {3, 1, 2, 3});
    CHECK_EQ(e.f.found.size(), 4);
    CHECK_EQ(e.f.inquiryDone, 0);
    e.event(0x01, {0});
    CHECK_EQ(e.f.inquiryDone, 1);
    CHECK_EQ(e.h.inquiring(), false);

    // 名前を聞く
    CHECK_EQ(e.h.requestName(kPad, 1, 0x1234), true);
    const Bytes n = e.expectCommand(0x0419);
    CHECK_EQ(n[8] | n[9] << 8, 0x9234);
    e.status(0x0419);
    Bytes nm = {0};
    nm.insert(nm.end(), kPad.b, kPad.b + 6);
    nm.insert(nm.end(), name, name + sizeof name);
    nm.resize(255, 0);
    e.event(0x07, nm);
    CHECK_EQ(e.f.remoteName == "Wireless Controller", true);
    nm[0] = 0x04; // 応答なし
    e.event(0x07, nm);
    CHECK_EQ(e.f.remoteName.empty(), true);

    // 途中でやめる
    CHECK_EQ(e.h.startInquiry(200), true);
    CHECK_EQ(e.expectCommand(0x0401)[3], 48);
    e.status(0x0401);
    e.h.cancelInquiry();
    e.expectCommand(0x0402);
    e.complete(0x0402);
    CHECK_EQ(e.f.inquiryDone, 2);
    // 始められなかったとき
    CHECK_EQ(e.h.startInquiry(), true);
    e.expectCommand(0x0401);
    e.status(0x0401, 0x0C);
    CHECK_EQ(e.f.inquiryDone, 3);
    CHECK_EQ(e.h.inquiring(), false);
}

// こちらからつないでペアリングし、HID を開いて、入力レポートを受ける
void testPairAndOpen() {
    Env e;
    e.init();
    const int link = e.connectAndPair();
    CHECK_EQ(e.f.states.size(), 1);
    CHECK_EQ(e.f.states[0].first, BT_LINK_CONNECTED);
    e.openOutgoing(0x11, 0x40, 0x70);
    CHECK_EQ(e.h.linkReady(link), false);
    e.openOutgoing(0x13, 0x41, 0x71);
    CHECK_EQ(e.h.linkReady(link), true);
    CHECK_EQ(e.f.states.size(), 2);
    CHECK_EQ(e.f.states[1].first, BT_LINK_READY);
    e.expectNothing();

    // 短い入力レポート
    Bytes in = {0xA1};
    const Bytes sr = shortReport();
    in.insert(in.end(), sr.begin(), sr.end());
    e.l2cap(0x41, in);
    CHECK_EQ(e.f.inputs.size(), 1);
    Ds4State st;
    CHECK_EQ(ds4Parse(e.f.inputs[0].data(), e.f.inputs[0].size(), st), true);
    CHECK_EQ(st.lx, 0x10);
    CHECK_EQ(st.buttons, DS4_CROSS | DS4_L1 | DS4_SHARE | DS4_OPTIONS | DS4_PS);
    // 0xA1 で始まらないもの、ほかの CID あてのものは渡さない
    e.l2cap(0x41, {0xA2, 1, 2});
    e.l2cap(0x55, in);
    CHECK_EQ(e.f.inputs.size(), 1);

    // 全部入りのレポートが、ACL の 3 つのパケットに分かれて来る
    Bytes frame = {79, 0, 0x41, 0, 0xA1};
    const Bytes fr = fullReport();
    frame.insert(frame.end(), fr.begin(), fr.end());
    const size_t cut[] = {0, 1, 30, frame.size()}; // 最初のパケットは 1 バイトだけ (長さもまだ読めない)
    for (int part = 0; part < 3; part++) {
        const size_t n = cut[part + 1] - cut[part];
        Bytes p = {(uint8_t)kHandle, (uint8_t)(part == 0 ? 0x20 : 0x10), (uint8_t)n, 0};
        p.insert(p.end(), frame.begin() + cut[part], frame.begin() + cut[part + 1]);
        e.h.onPacket(BT_H4_ACL, p.data(), p.size());
    }
    CHECK_EQ(e.f.inputs.size(), 2);
    CHECK_EQ(e.f.inputs[1].size(), 78);
    CHECK_EQ(ds4Parse(e.f.inputs[1].data(), e.f.inputs[1].size(), st), true);
    CHECK_EQ(st.full, true);
    // 先頭を見ていない続きは捨てる
    const uint8_t stray[] = {(uint8_t)kHandle, 0x10, 2, 0, 1, 2};
    e.h.onPacket(BT_H4_ACL, stray, sizeof stray);
    // 長すぎるフレームは、続きも含めて捨てる
    const uint8_t huge[] = {(uint8_t)kHandle, 0x20, 4, 0, 0xFF, 0x7F, 0x41, 0};
    e.h.onPacket(BT_H4_ACL, huge, sizeof huge);
    e.h.onPacket(BT_H4_ACL, stray, sizeof stray);
    CHECK_EQ(e.f.inputs.size(), 2);
    // 長さに 4 を足すと 16 ビットからあふれるフレーム (65534) も、長すぎるものとして捨てる
    const uint8_t wrap[] = {(uint8_t)kHandle, 0x20, 6, 0, 0xFE, 0xFF, 0x41, 0, 0xA1, 0x01};
    e.h.onPacket(BT_H4_ACL, wrap, sizeof wrap);
    e.h.onPacket(BT_H4_ACL, stray, sizeof stray);
    CHECK_EQ(e.f.inputs.size(), 2);
    CHECK_EQ(e.f.controls.size(), 0);
    e.l2cap(0x41, in); // そのあとの普通のフレームは読める
    CHECK_EQ(e.f.inputs.size(), 3);

    // GET_REPORT (フィーチャー 0x05) と、その答え
    CHECK_EQ(e.h.hidGetReport(link, 3, DS4_FEATURE_CALIBRATION_BT), true);
    const Bytes get = e.expectL2cap(0x70);
    CHECK_EQ(get.size(), 2);
    CHECK_EQ(get[0], 0x43);
    CHECK_EQ(get[1], 0x05);
    e.l2cap(0x40, {0xA3, 0x05, 1, 2, 3});
    CHECK_EQ(e.f.controls.size(), 1);
    CHECK_EQ(e.f.controls[0][0], 0xA3);
    // 出力レポート
    uint8_t out[DS4_REPORT_FULL_SIZE];
    ds4BuildOutput(out, 0, 0, 64);
    CHECK_EQ(e.h.hidSendOutput(link, out, sizeof out), true);
    const Bytes o = e.expectL2cap(0x71);
    CHECK_EQ(o.size(), 79);
    CHECK_EQ(o[0], 0xA2);
    CHECK_EQ(o[1], 0x11);
    uint8_t big[200] = {};
    CHECK_EQ(e.h.hidSendOutput(link, big, sizeof big), false);
    CHECK_EQ(e.h.hidSendOutput(link, big, (size_t)-1), false);
    CHECK_EQ(e.h.hidSendOutput(1, out, sizeof out), false);

    // 同じ相手に重ねてつながない
    CHECK_EQ(e.h.connect(kPad), -1);

    // パッドの電源が切れた
    e.event(0x05, {0, (uint8_t)kHandle, 0, 0x08});
    CHECK_EQ(e.f.states.size(), 3);
    CHECK_EQ(e.f.states[2].first, BT_LINK_CLOSED);
    CHECK_EQ(e.f.states[2].second, 0x08);
    CHECK_EQ(e.h.linkUsed(link), false);
    CHECK_EQ(e.h.hidSendOutput(link, out, sizeof out), false);
    e.l2cap(0x41, in);
    CHECK_EQ(e.f.inputs.size(), 3);
    e.expectNothing();
}

// 登録済みのパッドが、自分からつないでくる
void testReconnect() {
    Env e;
    e.init();
    e.f.haveKey = true;
    for (int i = 0; i < 16; i++) e.f.key[i] = (uint8_t)(0x30 + i);
    // 知らない相手は断る
    e.event(0x04, e.addr(kOther, {0x08, 0x25, 0x00, 0x01}));
    const Bytes rej = e.expectCommand(0x040A);
    CHECK_EQ(memcmp(rej.data(), kOther.b, 6), 0);
    e.status(0x040A);
    // SCO の接続も断る
    e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x00}));
    e.expectCommand(0x040A);
    e.status(0x040A);
    // 登録済みの相手
    e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
    const Bytes acc = e.expectCommand(0x0409);
    CHECK_EQ(memcmp(acc.data(), kPad.b, 6), 0);
    CHECK_EQ(acc[6], 0); // こちらがマスターになる
    e.status(0x0409);
    e.connectionComplete(kPad);
    e.expectNothing(); // 相手からの接続では、こちらから認証を始めない
    // DualShock 4 は、まず SDP のチャネルを開いて問い合わせてくる (暗号化の前)。「該当なし」と答える
    e.signal(0x02, 0x1E, {0x01, 0, 0x4B, 0});
    const Bytes sdpOk = e.expectL2cap(1);
    CHECK_EQ(sdpOk[0], 0x03);
    CHECK_EQ(sdpOk[4] | sdpOk[5] << 8, 0x42);
    CHECK_EQ(sdpOk[8] | sdpOk[9] << 8, 0);
    const Bytes sdpConf = e.expectL2cap(1);
    CHECK_EQ(sdpConf[0], 0x04);
    e.signal(0x05, sdpConf[1], {0x42, 0, 0, 0, 0, 0});
    e.signal(0x04, 0x1F, {0x42, 0, 0, 0});
    CHECK_EQ(e.expectL2cap(1)[0], 0x05);
    e.l2cap(0x42, {0x06, 0x00, 0x01, 0x00, 0x0F, 0x35, 0x03, 0x19, 0x11, 0x24, 0x03, 0xF0, 0x35, 0x05, 0x0A, 0, 0, 0xFF, 0xFF, 0x00});
    Bytes sdp = e.expectL2cap(0x4B);
    CHECK_EQ(sdp.size(), 10);
    CHECK_EQ(sdp[0], 0x07);
    CHECK_EQ(sdp[2], 0x01);
    CHECK_EQ(sdp[4], 5);
    CHECK_EQ(sdp[6], 2);
    CHECK_EQ(sdp[7], 0x35);
    CHECK_EQ(sdp[9], 0);
    e.l2cap(0x42, {0x02, 0x00, 0x02, 0x00, 0x08, 0x35, 0x03, 0x19, 0x11, 0x24, 0x00, 0x10, 0x00});
    sdp = e.expectL2cap(0x4B);
    CHECK_EQ(sdp[0], 0x03);
    CHECK_EQ(sdp.size(), 10);
    e.l2cap(0x42, {0x04, 0x00, 0x03, 0x00, 0x04, 0, 1, 0, 0}); // 属性の取得: 記録が無いので、エラー 2
    sdp = e.expectL2cap(0x4B);
    CHECK_EQ(sdp[0], 0x01);
    CHECK_EQ(sdp[6], 2);
    e.l2cap(0x42, {0x06, 0x00, 0x05, 0x00, 0x09, 1, 2}); // 長さが合わない: エラー 4
    sdp = e.expectL2cap(0x4B);
    CHECK_EQ(sdp[0], 0x01);
    CHECK_EQ(sdp[6], 4);
    e.l2cap(0x42, {0x7F, 0x00, 0x04, 0x00, 0x00});
    sdp = e.expectL2cap(0x4B);
    CHECK_EQ(sdp[0], 0x01);
    CHECK_EQ(sdp[6], 3);
    CHECK_EQ(sdp.size(), 7);
    e.l2cap(0x42, {0x06, 0x00}); // 短すぎる問い合わせには答えない
    e.expectNothing();
    // 問い合わせが済むと、パッドは SDP のチャネルだけ閉じる。リンクは切らない
    e.signal(0x06, 0x20, {0x42, 0, 0x4B, 0});
    CHECK_EQ(e.expectL2cap(1)[0], 0x07);
    e.expectNothing();
    CHECK_EQ(e.h.linkUsed(0), true);
    // パッドが認証を始め、コントローラが鍵を聞いてくる
    e.event(0x17, e.addr(kPad));
    const Bytes key = e.expectCommand(0x040B);
    CHECK_EQ(key.size(), 22);
    CHECK_EQ(key[6], 0x30);
    CHECK_EQ(key[21], 0x3F);
    e.complete(0x040B);
    // 暗号化が始まる前に、パッドが制御チャネルを開こうとする: 保留と答えて、認証を始める
    e.signal(0x02, 7, {0x11, 0, 0x70, 0});
    const Bytes pend = e.expectL2cap(1);
    CHECK_EQ(pend[0], 0x03);
    CHECK_EQ(pend[1], 7);
    CHECK_EQ(pend[4] | pend[5] << 8, 0x40);
    CHECK_EQ(pend[6] | pend[7] << 8, 0x70);
    CHECK_EQ(pend[8] | pend[9] << 8, 1);
    e.expectCommand(0x0411);
    e.status(0x0411);
    // 答えが届く前にパッドが同じ要求を送り直してきたら、同じ「保留」を返す (断らない、認証も重ねない)
    e.signal(0x02, 7, {0x11, 0, 0x70, 0});
    const Bytes pend2 = e.expectL2cap(1);
    CHECK_EQ(pend2[4] | pend2[5] << 8, 0x40);
    CHECK_EQ(pend2[8] | pend2[9] << 8, 1);
    e.expectNothing();
    e.event(0x17, e.addr(kPad));
    e.expectCommand(0x040B);
    e.complete(0x040B);
    e.event(0x06, {0, (uint8_t)kHandle, 0});
    e.expectCommand(0x0413);
    e.status(0x0413);
    e.event(0x08, {0, (uint8_t)kHandle, 0, 1});
    const Bytes ok = e.expectL2cap(1);
    CHECK_EQ(ok[0], 0x03);
    CHECK_EQ(ok[1], 7);
    CHECK_EQ(ok[8] | ok[9] << 8, 0);
    const Bytes conf = e.expectL2cap(1);
    CHECK_EQ(conf[0], 0x04);
    CHECK_EQ(conf[4] | conf[5] << 8, 0x70);
    // 受けたあとの送り直しには「成功」をもう一度返す (設定の要求は重ねない)
    e.signal(0x02, 7, {0x11, 0, 0x70, 0});
    const Bytes ok1 = e.expectL2cap(1);
    CHECK_EQ(ok1[0], 0x03);
    CHECK_EQ(ok1[8] | ok1[9] << 8, 0);
    e.expectNothing();
    e.signal(0x05, conf[1], {0x40, 0, 0, 0, 0, 0});
    e.signal(0x04, 8, {0x40, 0, 0, 0});
    CHECK_EQ(e.expectL2cap(1)[0], 0x05);
    // 割り込みチャネル (暗号化は済んでいるので、すぐ受ける)
    e.signal(0x02, 9, {0x13, 0, 0x71, 0});
    const Bytes ok2 = e.expectL2cap(1);
    CHECK_EQ(ok2[4] | ok2[5] << 8, 0x41);
    CHECK_EQ(ok2[8] | ok2[9] << 8, 0);
    const Bytes conf2 = e.expectL2cap(1);
    // 同じ PSM をもう一度開こうとしたら「空きが無い」
    e.signal(0x02, 10, {0x13, 0, 0x72, 0});
    const Bytes busy = e.expectL2cap(1);
    CHECK_EQ(busy[8] | busy[9] << 8, 4);
    // 設定の要求と応答が 1 つのフレームに入って来る
    e.l2cap(1, {0x04, 11, 4, 0, 0x41, 0, 0, 0, 0x05, conf2[1], 6, 0, 0x41, 0, 0, 0, 0, 0});
    CHECK_EQ(e.expectL2cap(1)[0], 0x05);
    CHECK_EQ(e.h.linkReady(0), true);
    CHECK_EQ(e.f.states.back().first, BT_LINK_READY);
    CHECK_EQ(e.f.stored, 0);
    e.expectNothing();
    // 登録済みのパッドが、今の鍵を使って鍵を替えた (暗号化の済んだリンクでの鍵の通知): 保存する
    Bytes changed = e.addr(kPad);
    changed.resize(6 + 16, 0x5C);
    changed.push_back(6);
    e.event(0x18, changed);
    CHECK_EQ(e.f.stored, 1);
    CHECK_EQ(e.f.key[0], 0x5C);
    CHECK_EQ(e.h.linkReady(0), true);
    e.expectNothing();

    // パッドが割り込みチャネルを閉じた: 答えて、リンクを切る
    e.signal(0x06, 12, {0x41, 0, 0x71, 0});
    const Bytes disc = e.expectL2cap(1);
    CHECK_EQ(disc[0], 0x07);
    const Bytes d = e.expectCommand(0x0406);
    CHECK_EQ(d[0], kHandle);
    CHECK_EQ(d[2], 0x13);
    e.status(0x0406);
    e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
    CHECK_EQ(e.f.states.back().first, BT_LINK_CLOSED);
    CHECK_EQ(e.f.states.back().second, 0x13);

    // 受けない設定のときは、登録済みでも断る
    e.f.accept = false;
    e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
    e.expectCommand(0x040A);
}

void testFailures() {
    // 呼び出しに応答が無い
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        const Bytes cc = e.expectCommand(0x0405);
        CHECK_EQ(cc[10] | cc[11] << 8, 0); // 時計のずれが分からないときは 0
        e.status(0x0405);
        e.connectionComplete(kPad, 0x04);
        CHECK_EQ(e.f.states.size(), 1);
        CHECK_EQ(e.f.states[0].first, BT_LINK_CLOSED);
        CHECK_EQ(e.f.states[0].second, 0x04);
        CHECK_EQ(e.h.connect(kPad), 0); // 空いたので、またつなげる
    }
    // 接続の要求そのものを断られた
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405, 0x0C);
        CHECK_EQ(e.f.states.size(), 1);
        CHECK_EQ(e.f.states[0].second, 0x0C);
    }
    // 保存してある鍵が合わない: 鍵を消させて、切る
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.connectionComplete(kPad);
        e.expectCommand(0x0411);
        e.status(0x0411);
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040B); // fresh でないので、保存してある鍵で答える
        e.complete(0x040B);
        e.event(0x06, {0x06, (uint8_t)kHandle, 0});
        CHECK_EQ(e.f.forgotten, 1);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().first, BT_LINK_CLOSED);
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_AUTH);
    }
    // ペアリングを断られた (鍵は消さない)、暗号化できなかった
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad, 1, 0, true), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.connectionComplete(kPad);
        e.expectCommand(0x0411);
        e.status(0x0411);
        e.event(0x06, {0x18, (uint8_t)kHandle, 0});
        CHECK_EQ(e.f.forgotten, 0);
        e.expectCommand(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_AUTH);
    }
    {
        Env e2;
        e2.init();
        CHECK_EQ(e2.h.connect(kPad), 0);
        e2.expectCommand(0x0405);
        e2.status(0x0405);
        e2.connectionComplete(kPad);
        e2.expectCommand(0x0411);
        e2.status(0x0411);
        e2.event(0x06, {0, (uint8_t)kHandle, 0});
        e2.expectCommand(0x0413);
        e2.status(0x0413);
        e2.event(0x08, {0, (uint8_t)kHandle, 0, 0});
        e2.expectCommand(0x0406);
    }
    // 数字の入力を求められたら断る (古い方式の PIN 0000 は、下の「ペアリングしてよい」の場合で確かめる)
    {
        Env e;
        e.init();
        e.event(0x16, e.addr(kPad)); // リンクの無い相手の PIN の問い合わせは断る
        e.expectCommand(0x040E);
        e.complete(0x040E);
        e.event(0x34, e.addr(kPad));
        e.expectCommand(0x042F);
        e.complete(0x042F);
        // リンクの無い相手の鍵を聞かれたら「無い」
        e.f.haveKey = true;
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040C);
    }
    // HID のチャネルを断られた
    {
        Env e;
        e.init();
        e.connectAndPair();
        const Bytes req = e.expectL2cap(1);
        e.signal(0x03, req[1], {0, 0, 0x40, 0, 1, 0, 0, 0}); // 保留: 待つ
        e.expectNothing();
        e.signal(0x03, (uint8_t)(req[1] + 1), {0, 0, 0, 0, 3, 0, 0, 0}); // 番号の違う拒否は読まない
        e.expectNothing();
        e.signal(0x03, req[1], {0x55, 0, 0x99, 0, 3, 0, 0, 0}); // セキュリティのため断る (CID は当てにならない値)
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_L2CAP);
    }
    // 割り込みチャネルを断る応答に、開いている制御チャネルの CID が入っていても、要求の番号で照合して読む
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        const Bytes req = e.expectL2cap(1);
        e.signal(0x03, req[1], {0x70, 0, 0x40, 0, 4, 0, 0, 0});
        e.expectCommand(0x0406);
    }
    // つながったあとに暗号化がいったん止まっても、すぐ始め直されればそのまま。止まったままなら切る。
    // 相手が登録を消した (VIRTUAL_CABLE_UNPLUG) ら、こちらも鍵を消して切る
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        e.openOutgoing(0x13, 0x41, 0x71);
        e.h.tick(e.now + 100);
        e.event(0x08, {0, (uint8_t)kHandle, 0, 0});
        e.h.tick(e.now + 1000);
        e.expectNothing();
        e.l2cap(0x41, {0xA1, 0x01, 1, 2, 3, 4, 8, 0, 0, 0, 0}); // 止まっている間の入力は読まない
        e.l2cap(0x40, {0x15});
        CHECK_EQ(e.f.inputs.size(), 0);
        CHECK_EQ(e.f.forgotten, 0);
        e.expectNothing();
        e.event(0x08, {0, (uint8_t)kHandle, 0, 1});
        e.l2cap(0x41, {0xA1, 0x01, 1, 2, 3, 4, 8, 0, 0, 0, 0});
        CHECK_EQ(e.f.inputs.size(), 1);
        e.h.tick(e.now + 5000);
        e.expectNothing();
        CHECK_EQ(e.h.linkReady(0), true);
        e.event(0x08, {0, (uint8_t)kHandle, 0, 0});
        e.h.tick(e.now + 5000 + BtHost::ENCRYPTION_PAUSE_MS - 1);
        e.expectNothing();
        e.h.tick(e.now + 5000 + BtHost::ENCRYPTION_PAUSE_MS);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_AUTH);
        Env u;
        u.init();
        u.connectAndPair();
        u.openOutgoing(0x11, 0x40, 0x70);
        u.openOutgoing(0x13, 0x41, 0x71);
        u.l2cap(0x40, {0x15});
        CHECK_EQ(u.f.forgotten, 1);
        CHECK_EQ(u.f.controls.size(), 0);
        u.expectCommand(0x0406);
    }
    // 割り込みチャネルが開く前 (BT_LINK_READY の前) でも、登録を消す知らせは読む。ほかの中身は渡さない
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        e.expectL2cap(1);
        e.l2cap(0x40, {0xA3, 0x05, 1, 2});
        CHECK_EQ(e.f.controls.size(), 0);
        e.l2cap(0x40, {0x15});
        CHECK_EQ(e.f.forgotten, 1);
        e.expectCommand(0x0406);
    }
    // 暗号化の前に来た鍵の通知は保存しない (相手が認証を始めただけでは、相手が鍵を持っているとまだ確かめていない)
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectCommand(0x0409);
        e.status(0x0409);
        e.connectionComplete(kPad);
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040B);
        e.complete(0x040B);
        Bytes changed = e.addr(kPad);
        changed.resize(6 + 16, 0x6D);
        changed.push_back(6);
        e.event(0x18, changed);
        CHECK_EQ(e.f.stored, 0);
        e.expectCommand(0x0406);
    }
    // 相手からの接続で認証に失敗しても、保存してある鍵は消さない (アドレスを名乗るだけで登録を消されないように)
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectCommand(0x0409);
        e.status(0x0409);
        e.connectionComplete(kPad);
        e.signal(0x02, 7, {0x11, 0, 0x70, 0});
        e.expectL2cap(1);
        e.expectCommand(0x0411);
        e.status(0x0411);
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040B);
        e.complete(0x040B);
        e.event(0x06, {0x05, (uint8_t)kHandle, 0});
        CHECK_EQ(e.f.forgotten, 0);
        CHECK_EQ(e.f.haveKey, true);
        e.expectCommand(0x0406);
    }
    // こちらからの登録のやり直しが失敗しても、保存してある鍵は消さない (その鍵は使っていない)
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        CHECK_EQ(e.h.connect(kPad, 1, 0, true), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.connectionComplete(kPad);
        e.expectCommand(0x0411);
        e.status(0x0411);
        e.event(0x06, {0x05, (uint8_t)kHandle, 0});
        CHECK_EQ(e.f.forgotten, 0);
    }
    // やめたあとで接続ができたとき、切断の完了を待つ時間は、切断を頼んだときから数える
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.h.disconnect(0);
        e.expectCommand(0x0408);
        e.complete(0x0408, e.addr(kPad));
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS - 1);
        e.connectionComplete(kPad);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS + 100);
        CHECK_EQ(e.h.faulted(), false);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_LOCAL);
    }
    // こちらからつないでいる途中に同じ相手から接続が来たら断る。その結果の失敗で、こちらからの接続も片付く
    // (見分けられないため)。そのあと接続ができても、知らない接続として切る
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        CHECK_EQ(e.expectCommand(0x040A)[6], 0x0F);
        e.status(0x040A);
        e.connectionComplete(kPad, 0x0F, 0);
        CHECK_EQ(e.h.linkUsed(0), false);
        CHECK_EQ(e.f.states.back().first, BT_LINK_CLOSED);
        e.connectionComplete(kPad);
        e.expectCommand(0x0406);
    }
    // 空きが無くて断るときの理由は「空きが無い」
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        CHECK_EQ(e.h.connect(kOther), 0);
        CHECK_EQ(e.h.connect(kLocal), 1);
        e.expectCommand(0x0405);
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.status(0x0405);
        e.expectCommand(0x0405);
        e.status(0x0405);
        CHECK_EQ(e.expectCommand(0x040A)[6], 0x0D);
    }
    // 設定を断られた、シグナリングを拒まれた
    {
        Env e;
        e.init();
        e.connectAndPair();
        const Bytes req = e.expectL2cap(1);
        e.signal(0x03, req[1], {0x70, 0, 0x40, 0, 0, 0, 0, 0});
        const Bytes conf = e.expectL2cap(1);
        e.signal(0x05, conf[1], {0x40, 0, 0, 0, 1, 0});
        e.expectCommand(0x0406);
    }
    {
        Env e;
        e.init();
        e.connectAndPair();
        const Bytes req = e.expectL2cap(1);
        e.signal(0x01, req[1], {0, 0});
        e.expectCommand(0x0406);
    }
    // 開ききらないまま時間が過ぎた
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.expectL2cap(1);
        e.h.tick(e.now + BtHost::SETUP_TIMEOUT_MS - 1);
        e.expectNothing();
        e.h.tick(e.now + BtHost::SETUP_TIMEOUT_MS);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().first, BT_LINK_CLOSED);
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_TIMEOUT);
        CHECK_EQ(e.h.linkUsed(0), false);
    }
    // 切断の完了が来ない: コントローラに渡したパケットの行方が分からないので、止まる
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.expectL2cap(1);
        e.h.disconnect(0);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS - 1);
        CHECK_EQ(e.h.faulted(), false);
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS);
        CHECK_EQ(e.f.fault == "disconnect timeout", true);
    }
    // 2 台目の接続の要求が断られても、1 台目はそのまま
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        CHECK_EQ(e.h.connect(kOther), 1);
        e.expectCommand(0x0405);
        e.status(0x0405, 0x0C);
        CHECK_EQ(e.f.states.size(), 1);
        CHECK_EQ(e.f.states[0].second, 0x0C);
        CHECK_EQ(e.h.linkUsed(0), true);
        CHECK_EQ(e.h.linkUsed(1), false);
        e.connectionComplete(kPad);
        CHECK_EQ(e.f.states.back().first, BT_LINK_CONNECTED);
        // 認証を始められなかったら切る
        e.expectCommand(0x0411);
        e.status(0x0411, 0x0C);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_AUTH);
    }
    // 切ったリンクの番号が別の接続に使われたあとで、前の接続のコマンドが断られても、新しい接続は切らない
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.connectionComplete(kPad);
        e.expectCommand(0x0411); // 認証の要求は送ったが、答えが来る前に切れた
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x08});
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01})); // 同じ番号のリンクに、相手からの接続が入る
        CHECK_EQ(e.h.linkUsed(0), true);
        e.status(0x0411, 0x02);
        e.expectCommand(0x0409);
        CHECK_EQ(e.h.linkUsed(0), true);
        e.expectNothing();
    }
    // 切り始めたら、待たせていた出力レポートは送らない
    {
        Env e;
        e.init(1021, 4);
        e.connectAndPair();
        auto done = [&](int n) { e.event(0x13, {1, (uint8_t)kHandle, 0, (uint8_t)n, 0}); };
        e.openOutgoing(0x11, 0x40, 0x70);
        done(4);
        e.openOutgoing(0x13, 0x41, 0x71);
        done(4);
        CHECK_EQ(e.h.linkReady(0), true);
        uint8_t out[DS4_REPORT_FULL_SIZE] = {};
        // 空きは 4 つ。そのあとは待ち行列に 8 つまで入る (残りの 24 はシグナリングと SDP のために空けてある)
        for (int n = 0; n < 12; n++) CHECK_EQ(e.h.hidSendOutput(0, out, sizeof out), true);
        CHECK_EQ(e.h.hidSendOutput(0, out, sizeof out), false);
        for (int n = 0; n < 4; n++) e.expectL2cap(0x71);
        e.expectNothing();
        e.f.logs.clear();
        for (int n = 0; n < 24; n++) e.signal(0x08, (uint8_t)(0x60 + n), {}); // シグナリングの応答は、まだ入る
        CHECK_EQ(e.f.logs.empty(), true);
        e.signal(0x08, 0x7F, {});
        CHECK_EQ(e.f.logs.empty(), false);
        e.h.disconnect(0);
        e.expectCommand(0x0406);
        e.status(0x0406);
        done(4);
        for (int n = 0; n < 4; n++) CHECK_EQ(e.expectL2cap(1)[0], 0x09); // 出力は捨て、シグナリングだけ送る
        e.expectNothing();
    }
    // HID の出力で待ち行列が埋まっていても、SDP の応答は入り、空きができたら送られる
    {
        Env e;
        e.init(1021, 4);
        e.connectAndPair();
        auto done = [&](int n) { e.event(0x13, {1, (uint8_t)kHandle, 0, (uint8_t)n, 0}); };
        e.openOutgoing(0x11, 0x40, 0x70);
        done(4);
        e.openOutgoing(0x13, 0x41, 0x71);
        done(4);
        e.signal(0x02, 0x30, {0x01, 0, 0x4B, 0}); // SDP を開いておく
        CHECK_EQ(e.expectL2cap(1)[0], 0x03);
        const Bytes sc = e.expectL2cap(1);
        e.signal(0x05, sc[1], {0x42, 0, 0, 0, 0, 0});
        e.signal(0x04, 0x31, {0x42, 0, 0, 0});
        CHECK_EQ(e.expectL2cap(1)[0], 0x05);
        done(3);
        uint8_t out[DS4_REPORT_FULL_SIZE] = {};
        for (int n = 0; n < 12; n++) CHECK_EQ(e.h.hidSendOutput(0, out, sizeof out), true);
        CHECK_EQ(e.h.hidSendOutput(0, out, sizeof out), false);
        for (int n = 0; n < 4; n++) e.expectL2cap(0x71);
        e.l2cap(0x42, {0x06, 0x00, 0x01, 0x00, 0x0F, 0x35, 0x03, 0x19, 0x01, 0x00, 0x08, 0x00, 0x35, 0x05, 0x0A, 0, 0, 0xFF, 0xFF, 0x00});
        e.expectNothing();
        done(4);
        for (int n = 0; n < 4; n++) e.expectL2cap(0x71);
        done(4);
        for (int n = 0; n < 4; n++) e.expectL2cap(0x71);
        done(4);
        CHECK_EQ(e.expectL2cap(0x4B)[0], 0x07);
    }
    // 切っている途中に来た鍵は保存しない
    {
        Env e;
        e.init(1021, 1);
        e.connectAndPair();
        e.expectL2cap(1); // 空きは 1 つで、これで使い切った
        e.signal(0x08, 3, {});
        e.expectNothing();
        e.f.stored = 0;
        e.h.disconnect(0);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x13, {1, (uint8_t)kHandle, 0, 1, 0});
        CHECK_EQ(e.expectL2cap(1)[0], 0x09); // シグナリングの応答は残してあり、送れるようになったら送る
        Bytes key = e.addr(kPad);
        key.resize(6 + 16, 0x77);
        key.push_back(4);
        e.event(0x18, key);
        CHECK_EQ(e.f.stored, 0);
        e.expectNothing();
    }
    // つながっている相手からの SCO を断ったあと、その結果のイベントが来ても、ACL のリンクはそのまま
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        e.openOutgoing(0x13, 0x41, 0x71);
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x00}));
        e.expectCommand(0x040A);
        e.status(0x040A);
        Bytes cc = {0x0F, 0, 0};
        cc.insert(cc.end(), kPad.b, kPad.b + 6);
        cc.push_back(0); // SCO
        cc.push_back(0);
        e.event(0x03, cc);
        CHECK_EQ(e.h.linkReady(0), true);
        e.expectNothing();
    }
    // 待たせている間にリンクが片付いたら、そのリンクのためのコマンドは送らない
    {
        Env e;
        e.init();
        e.h.startInquiry();
        e.expectCommand(0x0401); // 答えを待っているので、次のコマンドは待たされる
        e.f.haveKey = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectNothing();
        e.h.disconnect(0);
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS - 1); // コマンドの時間切れより前
        e.h.tick(e.now + BtHost::CLOSE_TIMEOUT_MS);
        CHECK_EQ(e.h.linkUsed(0), false);
        e.status(0x0401);
        e.expectNothing(); // 受け入れのコマンドは捨てられた
    }
    // SDP のチャネルの設定を断られても、HID はそのまま
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        e.openOutgoing(0x13, 0x41, 0x71);
        e.signal(0x02, 0x30, {0x01, 0, 0x4B, 0});
        CHECK_EQ(e.expectL2cap(1)[0], 0x03);
        const Bytes conf = e.expectL2cap(1);
        e.signal(0x05, conf[1], {0x42, 0, 0, 0, 1, 0});
        CHECK_EQ(e.h.linkReady(0), true);
        e.expectNothing();
        e.signal(0x02, 0x31, {0x01, 0, 0x4C, 0}); // もう一度開ける
        CHECK_EQ(e.expectL2cap(1)[8], 0);
        const Bytes conf2 = e.expectL2cap(1);
        e.signal(0x01, conf2[1], {0, 0});
        CHECK_EQ(e.h.linkReady(0), true);
        e.expectNothing();
    }
    // 空きが無いときに相手が HID を閉じても、切断の応答は捨てずに送る
    {
        Env e;
        e.init(1021, 1);
        e.connectAndPair();
        const Bytes req = e.expectL2cap(1);
        e.signal(0x03, req[1], {0x70, 0, 0x40, 0, 0, 0, 0, 0}); // 設定の要求は待たされる
        e.signal(0x06, 0x40, {0x40, 0, 0x70, 0});
        e.expectCommand(0x0406);
        e.event(0x13, {1, (uint8_t)kHandle, 0, 1, 0});
        CHECK_EQ(e.expectL2cap(1)[0], 0x04); // 先に待っていた設定の要求 (シグナリングは残す)
        e.event(0x13, {1, (uint8_t)kHandle, 0, 1, 0});
        CHECK_EQ(e.expectL2cap(1)[0], 0x07);
    }
    // 切断のコマンドを待たせている間に相手から切れたら、そのコマンドは送らない (同じハンドルが次の接続に使われうる)
    {
        Env e;
        e.init();
        e.connectAndPair();
        e.openOutgoing(0x11, 0x40, 0x70);
        e.openOutgoing(0x13, 0x41, 0x71);
        CHECK_EQ(e.h.requestName(kOther), true);
        e.expectCommand(0x0419); // 答えを待っているので、次のコマンドは待たされる
        e.h.disconnect(0);
        e.expectNothing();
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x13});
        CHECK_EQ(e.h.linkUsed(0), false);
        e.status(0x0419);
        e.expectNothing();
    }
    // 相手からの接続を受けるコマンドが断られたら、空ける
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectCommand(0x0409);
        CHECK_EQ(e.h.linkUsed(0), true);
        e.status(0x0409, 0x0C);
        CHECK_EQ(e.h.linkUsed(0), false);
        CHECK_EQ(e.f.states.back().second, 0x0C);
    }
    // 登録済みのパッドからの接続では、新しいペアリングを認めない (保存してある鍵を書き換えさせない)
    {
        Env e;
        e.init();
        e.f.haveKey = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectCommand(0x0409);
        e.status(0x0409);
        e.connectionComplete(kPad);
        e.event(0x31, e.addr(kPad));
        const Bytes no = e.expectCommand(0x0434);
        CHECK_EQ(no.size(), 7);
        CHECK_EQ(no[6], 0x18);
        e.complete(0x0434);
        e.event(0x33, e.addr(kPad, {1, 2, 3, 4}));
        e.expectCommand(0x042D);
        e.complete(0x042D);
        e.event(0x16, e.addr(kPad));
        e.expectCommand(0x040E);
        e.complete(0x040E);
        Bytes key = e.addr(kPad);
        key.resize(6 + 16, 0x77);
        key.push_back(4);
        e.event(0x18, key);
        CHECK_EQ(e.f.stored, 0);
        e.expectCommand(0x0406); // それでも鍵ができてしまったら、切る
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.back().second, BT_CLOSE_AUTH);
        // 相手からの接続で、保存してある鍵が読めなかったときも、ペアリングには進まない
        e.f.accept = true;
        e.event(0x04, e.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
        e.expectCommand(0x0409);
        e.status(0x0409);
        e.connectionComplete(kPad);
        e.f.haveKey = false;
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040C);
        e.complete(0x040C);
        e.event(0x31, e.addr(kPad));
        e.expectCommand(0x0434);
    }
    // こちらからつないで、保存してある鍵が無ければ、ペアリングしてよい
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.connectionComplete(kPad);
        e.expectCommand(0x0411);
        e.status(0x0411);
        e.event(0x31, e.addr(kPad)); // 鍵を聞かれる前は、まだ認めない
        e.expectCommand(0x0434);
        e.complete(0x0434);
        e.event(0x17, e.addr(kPad));
        e.expectCommand(0x040C);
        e.complete(0x040C);
        e.event(0x31, e.addr(kPad));
        e.expectCommand(0x042B);
        e.complete(0x042B);
        e.event(0x16, e.addr(kPad));
        const Bytes pin = e.expectCommand(0x040D);
        CHECK_EQ(pin.size(), 23);
        CHECK_EQ(pin[6], 4);
        CHECK_EQ(memcmp(pin.data() + 7, "0000", 4), 0);
    }
    // つながる前にやめる
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.h.disconnect(0);
        e.expectCommand(0x0408);
        e.complete(0x0408, e.addr(kPad));
        e.connectionComplete(kPad, 0x02);
        CHECK_EQ(e.f.states.size(), 1);
        CHECK_EQ(e.f.states[0].second, BT_CLOSE_LOCAL);
        // やめたのに、つながってしまったとき
        CHECK_EQ(e.h.connect(kPad), 0);
        e.expectCommand(0x0405);
        e.status(0x0405);
        e.h.disconnect(0);
        e.expectCommand(0x0408);
        e.complete(0x0408, e.addr(kPad));
        e.connectionComplete(kPad);
        e.expectCommand(0x0406);
        e.status(0x0406);
        e.event(0x05, {0, (uint8_t)kHandle, 0, 0x16});
        CHECK_EQ(e.f.states.size(), 2);
        CHECK_EQ(e.f.states[1].second, BT_CLOSE_LOCAL);
        // 知らない相手との接続ができたら切る
        e.connectionComplete(kOther, 0, 0x0C);
        CHECK_EQ(e.expectCommand(0x0406)[0], 0x0C);
    }
    // つなげる数は MAX_LINKS まで
    {
        Env e;
        e.init();
        CHECK_EQ(e.h.connect(kPad), 0);
        CHECK_EQ(e.h.connect(kOther), 1);
        CHECK_EQ(e.h.connect(kLocal), -1);
    }
}

// L2CAP のシグナリングの細かいところ
void testSignaling() {
    Env e;
    e.init();
    e.connectAndPair();
    const Bytes req = e.expectL2cap(1);
    // 情報の問い合わせ
    e.signal(0x0A, 1, {0x02, 0});
    Bytes r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x0B);
    CHECK_EQ(r.size(), 12);
    CHECK_EQ(r[6] | r[7] << 8, 0);
    e.signal(0x0A, 2, {0x03, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r.size(), 16);
    CHECK_EQ(r[8], 0x02);
    e.signal(0x0A, 3, {0x01, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r.size(), 8);
    CHECK_EQ(r[6] | r[7] << 8, 1);
    // エコー
    e.signal(0x08, 4, {1, 2, 3});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x09);
    CHECK_EQ(r[1], 4);
    // HID と SDP のほかの接続 (RFCOMM) は「その PSM は無い」
    e.signal(0x02, 5, {0x03, 0, 0x80, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x03);
    CHECK_EQ(r[6] | r[7] << 8, 0x80);
    CHECK_EQ(r[8] | r[9] << 8, 2);
    // 知らないコマンドは拒む
    e.signal(0x7E, 6, {});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x01);
    CHECK_EQ(r[1], 6);
    // 無いチャネルへの設定と切断
    e.signal(0x04, 7, {0x99, 0, 0, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x01);
    CHECK_EQ(r[4] | r[5] << 8, 2);
    e.signal(0x06, 8, {0x99, 0, 0x98, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x01);
    // 長さの合わないコマンドは読まない
    e.l2cap(1, {0x08, 9, 10, 0, 1});
    e.expectNothing();

    // 番号の違う応答と拒否は、こちらの要求への答えではないので読まない
    e.signal(0x03, (uint8_t)(req[1] + 1), {0x70, 0, 0x40, 0, 0, 0, 0, 0});
    e.signal(0x01, (uint8_t)(req[1] + 1), {0, 0});
    e.expectNothing();
    e.signal(0x03, req[1], {0x70, 0, 0x40, 0, 0, 0, 0, 0});
    const Bytes conf = e.expectL2cap(1);
    e.signal(0x05, (uint8_t)(conf[1] + 1), {0x40, 0, 0, 0, 0, 0});
    e.signal(0x05, conf[1], {0x40, 0, 0, 0, 4, 0}); // 保留: 次の応答を待つ
    e.expectNothing();
    // 再送モードを求められたら、基本モードを提案して断る
    e.signal(0x04, 10, {0x40, 0, 0, 0, 0x04, 9, 3, 1, 2, 0, 0, 0, 0, 0, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r[0], 0x05);
    CHECK_EQ(r[8] | r[9] << 8, 1);
    CHECK_EQ(r.size(), 4 + 6 + 11);
    CHECK_EQ(r[10], 0x04);
    CHECK_EQ(r[12], 0);
    // 知らないオプション: 無視してよい種類 (0x80 つき) は受け、そうでなければ断る
    e.signal(0x04, 11, {0x40, 0, 0, 0, 0x47, 1, 0});
    r = e.expectL2cap(1);
    CHECK_EQ(r[8] | r[9] << 8, 3);
    CHECK_EQ(r.size(), 4 + 6 + 3); // 分からなかったオプションを、そのまま付けて返す
    CHECK_EQ(r[10], 0x47);
    CHECK_EQ(r[11], 1);
    // 続きのある設定の要求: 続きのフラグを付けて答え、最後の要求で済みにする
    e.signal(0x04, 12, {0x40, 0, 1, 0, 0x01, 2, 0xA0, 0x02});
    r = e.expectL2cap(1);
    CHECK_EQ(r[6] | r[7] << 8, 1);
    CHECK_EQ(r[8] | r[9] << 8, 0);
    // 設定の応答に続きがあれば、空の要求を新しい番号で送って続きをもらう
    e.signal(0x05, conf[1], {0x40, 0, 1, 0, 0, 0});
    const Bytes more = e.expectL2cap(1);
    CHECK_EQ(more[0], 0x04);
    CHECK_EQ(more[1] != conf[1], true);
    e.signal(0x05, conf[1], {0x40, 0, 0, 0, 0, 0}); // 前の番号の応答は読まない
    e.signal(0x01, 0, {0, 0});                       // 番号 0 は読まない
    e.signal(0x05, more[1], {0x40, 0, 0, 0, 0, 0});
    e.expectNothing(); // まだ相手の設定が済んでいないので、次のチャネルは開かない
    // 知らないオプションが 2 つあれば両方返す。入りきらない長さのものは付けない
    e.signal(0x04, 14, {0x40, 0, 0, 0, 0x47, 1, 9, 0x01, 2, 0xA0, 0x02, 0x48, 2, 7, 8});
    r = e.expectL2cap(1);
    CHECK_EQ(r[8] | r[9] << 8, 3);
    CHECK_EQ(r.size(), 4 + 6 + 3 + 4);
    CHECK_EQ(r[13], 0x48);
    Bytes longOpt = {0x40, 0, 0, 0, 0x49, 40};
    longOpt.resize(6 + 40, 0);
    e.l2cap(1, [&] {
        Bytes sig = {0x04, 15, (uint8_t)longOpt.size(), 0};
        sig.insert(sig.end(), longOpt.begin(), longOpt.end());
        return sig;
    }());
    r = e.expectL2cap(1);
    CHECK_EQ(r[8] | r[9] << 8, 2); // 返しきれない長さなので、理由なしで断る
    CHECK_EQ(r.size(), 4 + 6);
    e.signal(0x04, 13, {0x40, 0, 0, 0, 0xC7, 1, 0, 0x02, 2, 0xFF, 0xFF});
    r = e.expectL2cap(1);
    CHECK_EQ(r[8] | r[9] << 8, 0);
    const Bytes req2 = e.expectL2cap(1); // 割り込みチャネルを開き始める
    CHECK_EQ(req2[0], 0x02);
    CHECK_EQ(req2[4], 0x13);
}

// 相手が受け取れる大きさより長いものは送らない
void testRemoteMtu() {
    Env e;
    e.init();
    const int link = e.connectAndPair();
    e.openOutgoing(0x11, 0x40, 0x70);
    const Bytes req = e.expectL2cap(1);
    e.signal(0x03, req[1], {0x71, 0, 0x41, 0, 0, 0, 0, 0});
    const Bytes conf = e.expectL2cap(1);
    e.signal(0x04, 0x55, {0x41, 0, 0, 0, 0x01, 0x02, 48, 0}); // MTU 48
    e.expectL2cap(1);
    e.signal(0x05, conf[1], {0x41, 0, 0, 0, 0, 0});
    CHECK_EQ(e.h.linkReady(link), true);
    uint8_t out[DS4_REPORT_FULL_SIZE] = {};
    CHECK_EQ(e.h.hidSendOutput(link, out, sizeof out), false);
    CHECK_EQ(e.h.hidSendOutput(link, out, 47), true);
    CHECK_EQ(e.expectL2cap(0x71).size(), 48);
    CHECK_EQ(e.h.hidSendOutput(link, out, 48), false);
    CHECK_EQ(e.h.hidGetReport(link, 3, 5), true); // 制御チャネルは既定の 672 のまま
}

// コントローラの空きに合わせて送る
void testFlowControl() {
    // コントローラの空きは 1 つ。送り終わったという知らせが来るまで、次を出さない
    Env f;
    f.init(1021, 1);
    f.connectAndPair();
    const Bytes req = f.expectL2cap(1);
    f.signal(0x03, req[1], {0x70, 0, 0x40, 0, 0, 0, 0, 0});
    f.expectNothing(); // 設定の要求は、空きができるまで出ない
    f.event(0x13, {1, (uint8_t)kHandle, 0, 1, 0});
    const Bytes conf = f.expectL2cap(1);
    CHECK_EQ(conf[0], 0x04);
    f.signal(0x04, 9, {0x40, 0, 0, 0});
    f.expectNothing();
    // 知らないハンドルの分は数えない。数えすぎも足さない
    f.event(0x13, {2, 0x77, 0, 5, 0, (uint8_t)kHandle, 0, 9, 0});
    CHECK_EQ(f.expectL2cap(1)[0], 0x05);
    f.signal(0x08, 10, {});
    f.expectNothing();
    f.event(0x13, {1, (uint8_t)kHandle, 0, 1, 0});
    CHECK_EQ(f.expectL2cap(1)[0], 0x09);
    // 待ち行列があふれたら断る (つながったままで、あふれた分は捨てる)
    for (int i = 0; i < 40; i++) f.signal(0x08, (uint8_t)(20 + i), {});
    CHECK_EQ(f.f.logs.empty(), false);
    CHECK_EQ(f.f.logs.back() == "acl queue full", true);
    // 切れたら、渡してあった分の空きが戻る (次の接続で送れる)
    f.event(0x05, {0, (uint8_t)kHandle, 0, 0x08});
    f.seen = f.f.sent.size();
    f.f.haveKey = true;
    f.event(0x04, f.addr(kPad, {0x08, 0x25, 0x00, 0x01}));
    f.expectCommand(0x0409);
    f.status(0x0409);
    f.connectionComplete(kPad);
    f.signal(0x08, 1, {});
    CHECK_EQ(f.expectL2cap(1)[0], 0x09);
    f.signal(0x08, 2, {});
    f.expectNothing();
}

// でたらめなパケットを入れても、範囲外を読み書きしない (ASan / UBSan つきのビルドで確かめる) し、止まらない
void testFuzz() {
    uint32_t seed = 0x525;
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    long steps = 0;
    for (int round = 0; round < 40; round++) {
        Env e;
        e.f.haveKey = (round & 1) != 0;
        e.init();
        if (round & 2) {
            e.connectAndPair();
            e.openOutgoing(0x11, 0x40, 0x70);
            if (round & 4) e.openOutgoing(0x13, 0x41, 0x71);
        }
        uint32_t now = e.now;
        // 長さちょうどの領域に写してから渡す (長さより先を読んだら、ASan が見つけられるように)
        auto send = [&](uint8_t type, const uint8_t* data, size_t size) {
            const Bytes exact(data, data + size);
            e.h.onPacket(type, exact.data(), exact.size());
        };
        for (int n = 0; n < 4000 && !e.h.faulted(); n++) {
            uint8_t p[300];
            size_t len = rnd() % 60;
            if (rnd() % 50 == 0) len = rnd() % sizeof p;
            for (size_t i = 0; i < len; i++) p[i] = (uint8_t)rnd();
            const unsigned kind = rnd() % 8;
            if (kind < 3 && len >= 2) { // イベント: 長さを合わせ、よく使うコードに寄せる
                static const uint8_t codes[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0E, 0x0F, 0x13,
                                                0x16, 0x17, 0x18, 0x22, 0x2F, 0x31, 0x33, 0x34, 0x36};
                if (rnd() % 4) p[0] = codes[rnd() % sizeof codes];
                if (p[0] == 0x10) p[0] = 0x11; // 止まるのが正しいイベントは入れない
                p[1] = (uint8_t)(len - 2);
                if (len >= 8 && rnd() % 2) memcpy(p + 2 + rnd() % 4, rnd() % 2 ? kPad.b : kOther.b, 6);
                send(BT_H4_EVENT, p, len);
            } else if (kind < 7 && len >= 8) { // ACL: つながっているハンドルに寄せ、L2CAP の長さと CID もときどき合わせる
                if (rnd() % 8) p[0] = (uint8_t)kHandle, p[1] = (uint8_t)(rnd() % 2 ? 0x20 : 0x10);
                p[2] = (uint8_t)(len - 4);
                p[3] = 0;
                if (rnd() % 2) p[4] = (uint8_t)(len - 8), p[5] = 0;
                if (rnd() % 2) p[6] = (uint8_t)(rnd() % 3 == 0 ? 0x01 : 0x40 + rnd() % 3), p[7] = 0;
                if (p[6] == 0x01 && len >= 12 && rnd() % 2) p[8] = (uint8_t)(1 + rnd() % 11), p[10] = (uint8_t)(len - 12), p[11] = 0;
                send(BT_H4_ACL, p, len);
            } else {
                send((uint8_t)(rnd() % 6), p, len);
            }
            if (rnd() % 16 == 0) e.h.tick(now += rnd() % 500);
            if (rnd() % 64 == 0) {
                const Bytes exact(p, p + len);
                e.h.hidSendOutput((int)(rnd() % 3), exact.data(), exact.size());
            }
            if (rnd() % 256 == 0) e.h.connect(rnd() % 2 ? kPad : kOther, 1, 0, rnd() % 2);
            if (rnd() % 256 == 0) e.h.disconnect((int)(rnd() % 3));
            if (rnd() % 512 == 0) e.h.startInquiry();
            // コマンドには答えを返す (返さないと、時間切れで止まって先を試せない)。たまに返さない
            for (size_t k = 0; k < e.f.sent.size(); k++) {
                if (e.f.sent[k].type != BT_H4_COMMAND || rnd() % 200 == 0) continue;
                const uint16_t op = e.f.sent[k].opcode();
                if (op == 0x0406 && rnd() % 4) e.event(0x05, {0, e.f.sent[k].data[3], e.f.sent[k].data[4], 0x16});
                e.complete(op, {0, 0, 0, 0, 0, 0, 0, 0});
            }
            steps++;
            e.f.sent.clear();
            e.f.inputs.clear();
            e.f.controls.clear();
            e.f.found.clear();
            e.f.foundNames.clear();
            e.f.states.clear();
            e.f.logs.clear();
        }
    }
    CHECK_EQ(steps > 40000, true); // 早々に止まって、試したことになっていない、ということがないように
    // H4 にも、でたらめなバイト列を入れる
    BtH4Parser h4;
    size_t packets = 0;
    for (int n = 0; n < 200000; n++) {
        uint8_t b[16];
        const size_t len = 1 + rnd() % sizeof b;
        for (size_t i = 0; i < len; i++) b[i] = (uint8_t)(rnd() % 3 ? rnd() % 8 : rnd());
        h4.feed(b, len, [&](uint8_t, const uint8_t*, size_t size) {
            packets++;
            CHECK_EQ(size <= BtH4Parser::MAX_PACKET, true);
        });
    }
    CHECK_EQ(packets > 0, true);
}

void testH4() {
    BtH4Parser p;
    std::vector<Sent> got;
    auto emit = [&](uint8_t type, const uint8_t* d, size_t n) { got.push_back({type, Bytes(d, d + n)}); };
    const Bytes stream = {0x00, 0xFF,                         // ごみ
                          0x04, 0x0E, 0x04, 1, 0x03, 0x0C, 0, // イベント
                          0x02, 0x0B, 0x20, 0x03, 0x00, 9, 8, 7, // ACL
                          0x04, 0x13, 0x00,                   // 中身の無いイベント
                          0x03, 0x01, 0x00, 0x02, 5, 6};      // SCO
    // 1 バイトずつ渡しても、まとめて渡しても同じ
    for (int pass = 0; pass < 2; pass++) {
        got.clear();
        p.reset();
        if (pass == 0)
            for (uint8_t b : stream) p.feed(&b, 1, emit);
        else
            p.feed(stream.data(), stream.size(), emit);
        CHECK_EQ(got.size(), 4);
        CHECK_EQ(got[0].type, BT_H4_EVENT);
        CHECK_EQ(got[0].data.size(), 6);
        CHECK_EQ(got[0].data[0], 0x0E);
        CHECK_EQ(got[1].type, BT_H4_ACL);
        CHECK_EQ(got[1].data.size(), 7);
        CHECK_EQ(got[1].data[6], 7);
        CHECK_EQ(got[2].data.size(), 2);
        CHECK_EQ(got[3].type, BT_H4_SCO);
        CHECK_EQ(got[3].data.size(), 5);
    }
    CHECK_EQ(p.badBytes(), 4);
    // 長すぎる ACL は読み飛ばし、次のパケットから読める
    got.clear();
    Bytes big = {0x02, 0x0B, 0x20, 0x00, 0x08};
    big.resize(5 + 0x800, 0x04);
    big.insert(big.end(), {0x04, 0x01, 0x01, 0x00});
    p.feed(big.data(), big.size(), emit);
    CHECK_EQ(got.size(), 1);
    CHECK_EQ(got[0].data[0], 0x01);
    CHECK_EQ(p.dropped(), 1);
    // ちょうど入る長さ
    got.clear();
    Bytes fit = {0x02, 0x0B, 0x20, 0x00, 0x04};
    fit.resize(5 + 0x400, 0x55);
    p.feed(fit.data(), fit.size(), emit);
    CHECK_EQ(got.size(), 1);
    CHECK_EQ(got[0].data.size(), 4 + 0x400);
}

void testDs4() {
    CHECK_EQ(btCrc32(0, (const uint8_t*)"123456789", 9), 0xCBF43926);
    CHECK_EQ(btCrc32(btCrc32(0, (const uint8_t*)"1234", 4), (const uint8_t*)"56789", 5), 0xCBF43926);

    Ds4State s;
    const Bytes sr = shortReport();
    CHECK_EQ(ds4Parse(sr.data(), sr.size(), s), true);
    CHECK_EQ(s.full, false);
    CHECK_EQ(s.lx, 0x10);
    CHECK_EQ(s.ly, 0xF0);
    CHECK_EQ(s.rx, 0x80);
    CHECK_EQ(s.ry, 0x7F);
    CHECK_EQ(s.hat, 6);
    CHECK_EQ(s.buttons, DS4_CROSS | DS4_L1 | DS4_SHARE | DS4_OPTIONS | DS4_PS);
    CHECK_EQ(s.l2, 0x40);
    CHECK_EQ(s.r2, 0xFF);
    // ボタンを 1 つずつ
    static const struct { int at; uint8_t bit; uint32_t want; } k[] = {
        {5, 0x10, DS4_SQUARE}, {5, 0x20, DS4_CROSS}, {5, 0x40, DS4_CIRCLE}, {5, 0x80, DS4_TRIANGLE}, {6, 0x01, DS4_L1},
        {6, 0x02, DS4_R1},     {6, 0x04, DS4_L2},    {6, 0x08, DS4_R2},     {6, 0x10, DS4_SHARE},    {6, 0x20, DS4_OPTIONS},
        {6, 0x40, DS4_L3},     {6, 0x80, DS4_R3},    {7, 0x01, DS4_PS},     {7, 0x02, DS4_TOUCHPAD}, {7, 0xFC, 0}, // 残りは通し番号
    };
    for (const auto& e : k) {
        Bytes r = {0x01, 128, 128, 128, 128, 8, 0, 0, 0, 0};
        r[e.at] |= e.bit;
        CHECK_EQ(ds4Parse(r.data(), r.size(), s), true);
        CHECK_EQ(s.buttons, e.want);
        CHECK_EQ(s.hat, 8);
    }
    for (int hat = 0; hat < 16; hat++) {
        Bytes r = {0x01, 128, 128, 128, 128, (uint8_t)hat, 0, 0, 0, 0};
        CHECK_EQ(ds4Parse(r.data(), r.size(), s), true);
        CHECK_EQ(s.hat, hat > 8 ? 8 : hat);
    }
    // 全部入りのレポート
    Bytes fr = fullReport();
    Ds4State f;
    CHECK_EQ(ds4Parse(fr.data(), fr.size(), f), true);
    CHECK_EQ(f.full, true);
    CHECK_EQ(f == s, false);
    Ds4State again;
    CHECK_EQ(ds4Parse(sr.data(), sr.size(), again), true);
    CHECK_EQ(f == again, false); // 中身は短いレポートと同じだが、どちらのレポートから読んだかが違う
    again.full = true;
    CHECK_EQ(f == again, false); // 種類も違う (短いレポートだけでは分からない)
    CHECK_EQ(again.kind, BT_PAD_UNKNOWN);
    CHECK_EQ(f.kind, BT_PAD_DS4);
    again.kind = BT_PAD_DS4;
    CHECK_EQ(f == again, true);
    // 種類が分かったあとの短いレポートでは、種類を残す
    CHECK_EQ(ds4Parse(sr.data(), sr.size(), again), true);
    CHECK_EQ(again.kind, BT_PAD_DS4);
    // タッチパッド: 記録が 2 つあれば新しいほう (後ろ) を読む
    {
        Bytes t = fullReport();
        t[35] = 2;
        const uint8_t older[9] = {1, 0x05, 0x10, 0x00, 0x00, 0x80, 0, 0, 0};
        const uint8_t newer[9] = {2, 0x05, 0x7F, 0xA7, 0x3A, 0x06, 0x34, 0x12, 0x00}; // 1 本目 x=0x77F y=0x3AA、2 本目 x=0x234 y=0x001
        memcpy(t.data() + 36, older, 9);
        memcpy(t.data() + 45, newer, 9);
        auto seal = [](Bytes& r) {
            const uint32_t crc = ds4Crc(0xA1, r.data(), 74);
            for (int i = 0; i < 4; i++) r[74 + i] = (uint8_t)(crc >> (8 * i));
        };
        seal(t);
        Ds4State ts;
        CHECK_EQ(ds4Parse(t.data(), t.size(), ts), true);
        CHECK_EQ(ts.touch[0].down, true);
        CHECK_EQ(ts.touch[0].x, 0x77F);
        CHECK_EQ(ts.touch[0].y, 0x3AA);
        CHECK_EQ(ts.touch[1].down, true);
        CHECK_EQ(ts.touch[1].x, 0x234);
        CHECK_EQ(ts.touch[1].y, 0x001);
        CHECK_EQ(ts == f, false);
        // 指を離すと down が消え、位置は最後のまま残る
        t[35] = 1;
        t[36 + 1] = 0x85;
        t[36 + 5] = 0x86;
        seal(t);
        CHECK_EQ(ds4Parse(t.data(), t.size(), ts), true);
        CHECK_EQ(ts.touch[0].down, false);
        CHECK_EQ(ts.touch[0].x, 0x77F);
        CHECK_EQ(ts.touch[1].down, false);
        CHECK_EQ(ts == f, true); // 触れていなければ、位置が違っても同じ状態
        // 記録の数がおかしくても、レポートの外は読まない (4 つまで)
        t[35] = 200;
        seal(t);
        CHECK_EQ(ds4Parse(t.data(), t.size(), ts), true);
        // 短いレポートにはタッチパッドが無い
        ts.touch[0].down = true;
        CHECK_EQ(ds4Parse(sr.data(), sr.size(), ts), true);
        CHECK_EQ(ts.touch[0].down, false);
    }
    // CRC が合わない、短い、知らない番号
    Ds4State keep = f;
    keep.lx = 1;
    fr[5] ^= 1;
    CHECK_EQ(ds4Parse(fr.data(), fr.size(), keep), false);
    CHECK_EQ(keep.lx, 1);
    fr[5] ^= 1;
    CHECK_EQ(ds4Parse(fr.data(), 77, keep), false);
    CHECK_EQ(ds4Parse(sr.data(), 9, keep), false);
    CHECK_EQ(ds4Parse(sr.data(), 0, keep), false);
    Bytes other = sr;
    other[0] = 0x02;
    CHECK_EQ(ds4Parse(other.data(), other.size(), keep), false);

    // 出力レポート
    uint8_t out[DS4_REPORT_FULL_SIZE];
    CHECK_EQ(ds4BuildOutput(out, 1, 2, 3, 4, 5, 10), 78);
    CHECK_EQ(out[0], 0x11);
    CHECK_EQ(out[1], 0xCA);
    CHECK_EQ(out[3], 0x03);
    CHECK_EQ(out[6], 4);
    CHECK_EQ(out[7], 5);
    CHECK_EQ(out[8], 1);
    CHECK_EQ(out[9], 2);
    CHECK_EQ(out[10], 3);
    const uint32_t crc = (uint32_t)out[74] | (uint32_t)out[75] << 8 | (uint32_t)out[76] << 16 | (uint32_t)out[77] << 24;
    CHECK_EQ(crc, ds4Crc(0xA2, out, 74));
    ds4BuildOutput(out, 0, 0, 0, 0, 0, 200);
    CHECK_EQ(out[1], 0xC0 | 62);
}

// Linux と実物の DualSense のやりとり (raspi3 の btmon、#548) から写したレポート (先頭の 0xA1 / 0xA2 を除いたもの)
const uint8_t kDs5Short[10] = {0x01, 0x7e, 0x83, 0x81, 0x81, 0x08, 0x00, 0x00, 0x00, 0x00};
const uint8_t kDs5Full[78] = {
    0x31, 0x91, 0x7e, 0x83, 0x81, 0x81, 0x00, 0x00, 0x01, 0x08, 0x00, 0x00, 0x00, 0x37, 0x3b, 0x25, 0xb9, 0x00, 0x00, 0xfd,
    0xff, 0xfd, 0xff, 0xbd, 0xff, 0x31, 0x1f, 0xc0, 0x06, 0x25, 0x2b, 0x57, 0x01, 0x04, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00,
    0x00, 0x00, 0x00, 0x09, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0xd1, 0x2e, 0x57, 0x01, 0x05, 0x00, 0x00, 0xb7, 0xeb, 0x04,
    0xfd, 0x46, 0x66, 0x10, 0xe5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7f, 0x69, 0x37, 0x39};

void sealDs5(Bytes& r) {
    const uint32_t crc = ds4Crc(0xA1, r.data(), 74);
    for (int i = 0; i < 4; i++) r[74 + i] = (uint8_t)(crc >> (8 * i));
}

void testDualSense() {
    // つないだ直後の短いレポートは DualShock 4 と同じ形。種類はまだ分からない
    Ds4State s;
    CHECK_EQ(btPadParse(kDs5Short, sizeof kDs5Short, s), true);
    CHECK_EQ(s.full, false);
    CHECK_EQ(s.kind, BT_PAD_UNKNOWN);
    CHECK_EQ(s.lx, 0x7e);
    CHECK_EQ(s.hat, 8);
    CHECK_EQ(s.buttons, 0);

    // 実物の 0x31 (何も押していない)
    Bytes fr(kDs5Full, kDs5Full + sizeof kDs5Full);
    CHECK_EQ(btPadParse(fr.data(), fr.size(), s), true);
    CHECK_EQ(s.full, true);
    CHECK_EQ(s.kind, BT_PAD_DUALSENSE);
    CHECK_EQ(s.touchHeight(), 1080);
    CHECK_EQ(s.lx, 0x7e);
    CHECK_EQ(s.ly, 0x83);
    CHECK_EQ(s.rx, 0x81);
    CHECK_EQ(s.ry, 0x81);
    CHECK_EQ(s.l2, 0);
    CHECK_EQ(s.r2, 0);
    CHECK_EQ(s.hat, 8);
    CHECK_EQ(s.buttons, 0);
    CHECK_EQ(s.touch[0].down, false);
    CHECK_EQ(s.touch[1].down, false);
    // センサーの時刻 (本体の +27)。実物では、電源を入れて 7.5 秒ほどたっていた
    CHECK_EQ(dualSenseSensorTime(fr.data(), fr.size()), 0x01572b25u);
    CHECK_EQ(dualSenseSensorTime(fr.data(), fr.size()) >= DS5_LED_READY_TIME, true);
    CHECK_EQ(dualSenseSensorTime(kDs5Short, sizeof kDs5Short), 0u);
    CHECK_EQ(dualSenseSensorTime(fr.data(), 77), 0u);
    // 種類が分かったあとの短いレポートでは、種類を残す
    CHECK_EQ(btPadParse(kDs5Short, sizeof kDs5Short, s), true);
    CHECK_EQ(s.kind, BT_PAD_DUALSENSE);
    CHECK_EQ(s.full, false);

    // ボタンを 1 つずつ (本体の +7〜+9 = レポートの 9〜11 バイト目)
    static const struct { int at; uint8_t bit; uint32_t want; } k[] = {
        {9, 0x10, DS4_SQUARE},  {9, 0x20, DS4_CROSS},  {9, 0x40, DS4_CIRCLE}, {9, 0x80, DS4_TRIANGLE}, {10, 0x01, DS4_L1},
        {10, 0x02, DS4_R1},     {10, 0x04, DS4_L2},    {10, 0x08, DS4_R2},    {10, 0x10, DS4_SHARE},   {10, 0x20, DS4_OPTIONS},
        {10, 0x40, DS4_L3},     {10, 0x80, DS4_R3},    {11, 0x01, DS4_PS},    {11, 0x02, DS4_TOUCHPAD}, {11, 0x04, DS4_MUTE},
        {11, 0xF8, 0},
    };
    for (const auto& e : k) {
        Bytes r = fr;
        r[e.at] |= e.bit;
        sealDs5(r);
        CHECK_EQ(btPadParse(r.data(), r.size(), s), true);
        CHECK_EQ(s.buttons, e.want);
        CHECK_EQ(s.hat, 8);
    }
    for (int hat = 0; hat < 16; hat++) {
        Bytes r = fr;
        r[9] = (uint8_t)hat;
        sealDs5(r);
        CHECK_EQ(btPadParse(r.data(), r.size(), s), true);
        CHECK_EQ(s.hat, hat > 8 ? 8 : hat);
    }
    // スティックと押し込み (L2 / R2 はスティックのすぐ後ろ。DualShock 4 とは場所が違う)
    {
        Bytes r = fr;
        r[2] = 0x10; r[3] = 0xF0; r[4] = 0x00; r[5] = 0xFF; r[6] = 0x40; r[7] = 0xC0;
        sealDs5(r);
        CHECK_EQ(btPadParse(r.data(), r.size(), s), true);
        CHECK_EQ(s.lx, 0x10);
        CHECK_EQ(s.ly, 0xF0);
        CHECK_EQ(s.rx, 0x00);
        CHECK_EQ(s.ry, 0xFF);
        CHECK_EQ(s.l2, 0x40);
        CHECK_EQ(s.r2, 0xC0);
    }
    // タッチパッド (本体の +32 = レポートの 34 バイト目から 4 バイトずつ)
    {
        Bytes r = fr;
        const uint8_t pts[8] = {0x05, 0x7F, 0xA7, 0x3A, 0x06, 0x34, 0x12, 0x00}; // 1 本目 x=0x77F y=0x3AA、2 本目 x=0x234 y=0x001
        memcpy(r.data() + 34, pts, 8);
        sealDs5(r);
        Ds4State ts;
        CHECK_EQ(btPadParse(r.data(), r.size(), ts), true);
        CHECK_EQ(ts.touch[0].down, true);
        CHECK_EQ(ts.touch[0].x, 0x77F);
        CHECK_EQ(ts.touch[0].y, 0x3AA);
        CHECK_EQ(ts.touch[1].down, true);
        CHECK_EQ(ts.touch[1].x, 0x234);
        CHECK_EQ(ts.touch[1].y, 0x001);
        // 離すと down が消え、位置は残る
        r[34] = 0x85;
        r[38] = 0x86;
        sealDs5(r);
        CHECK_EQ(btPadParse(r.data(), r.size(), ts), true);
        CHECK_EQ(ts.touch[0].down, false);
        CHECK_EQ(ts.touch[0].x, 0x77F);
        CHECK_EQ(ts.touch[1].down, false);
    }
    // CRC が合わない、短い、番号違い
    Ds4State keep;
    keep.lx = 1;
    fr[5] ^= 1;
    CHECK_EQ(btPadParse(fr.data(), fr.size(), keep), false);
    CHECK_EQ(keep.lx, 1);
    fr[5] ^= 1;
    CHECK_EQ(btPadParse(fr.data(), 77, keep), false);
    CHECK_EQ(dualSenseParse(kDs5Short, sizeof kDs5Short, keep), false);
    CHECK_EQ(keep.lx, 1);
    // DualShock 4 の 0x11 は btPadParse でも DualShock 4 として読む
    Bytes d4 = fullReport();
    CHECK_EQ(btPadParse(d4.data(), d4.size(), keep), true);
    CHECK_EQ(keep.kind, BT_PAD_DS4);
    CHECK_EQ(keep.touchHeight(), DS4_TOUCH_HEIGHT);

    // 出力レポート: Linux が送ったものとバイト単位で同じになる (CRC も)
    uint8_t kSetup[78] = {0x31, 0x00, 0x10};
    kSetup[41] = 0x02;
    kSetup[44] = 0x02;
    memcpy(kSetup + 74, "\x43\xe6\x31\x36", 4);
    uint8_t kColor[78] = {0x31, 0x10, 0x10, 0x00, 0x14};
    kColor[46] = 0x04;
    kColor[49] = 0x80;
    memcpy(kColor + 74, "\x41\x42\x09\xdc", 4);
    uint8_t out[DS5_REPORT_FULL_SIZE];
    CHECK_EQ(dualSenseBuildOutput(out, 0, true), 78);
    CHECK_EQ(memcmp(out, kSetup, 78), 0);
    CHECK_EQ(dualSenseBuildOutput(out, 1, false, 0, 0, 0x80, DS5_PLAYER_LED_1), 78);
    CHECK_EQ(memcmp(out, kColor, 78), 0);
    // 通し番号は下位 4 ビットだけ
    dualSenseBuildOutput(out, 0x13, false, 1, 2, 3, DS5_PLAYER_LED_2);
    CHECK_EQ(out[1], 0x30);
    CHECK_EQ(out[3 + 43], 0x0A);
    CHECK_EQ(out[3 + 44], 1);
    CHECK_EQ(out[3 + 45], 2);
    CHECK_EQ(out[3 + 46], 3);
    const uint32_t crc = (uint32_t)out[74] | (uint32_t)out[75] << 8 | (uint32_t)out[76] << 16 | (uint32_t)out[77] << 24;
    CHECK_EQ(crc, ds4Crc(0xA2, out, 74));
}

} // namespace

int main() {
    testInit();
    testDualSense();
    testInquiry();
    testPairAndOpen();
    testReconnect();
    testFailures();
    testSignaling();
    testRemoteMtu();
    testFlowControl();
    testFuzz();
    testH4();
    testDs4();
    return finish();
}
