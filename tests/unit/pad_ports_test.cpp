// ゲームパッドのポートの割り当て (platform/pad_ports.h。#736)。アドレスは作ったもの
#include <initializer_list>

#include "platform/input_map.h"
#include "platform/pad_ports.h"
#include "test_check.h"

using namespace platform;

namespace {

BtAddr addr(int n) {
    BtAddr a;
    for (int i = 0; i < 6; i++) a.b[i] = (uint8_t)(0x10 * n + i);
    return a;
}
const BtAddr A = addr(1), B = addr(2), C = addr(3);
constexpr int NONE = PadPorts::NONE;

// Bluetooth で使っているパッドに USB をつなぎ、抜く
void testUsbTakesOver() {
    PadPorts p;
    CHECK_EQ(p.attachBt(0, A), 0);
    CHECK_EQ(p.attachBt(0, A), 0); // レポートのたびに呼んでも変わらない
    PadPorts::Result r = p.attachUsb(&A);
    CHECK_EQ(r.port, 0); // 同じポートを引き継ぐ。2 つ目のポートは使わない
    CHECK_EQ(r.link, 0);
    CHECK_EQ(p.free(1), true);
    CHECK_EQ(p.attachBt(0, A), NONE); // Bluetooth のレポートは使わない
    CHECK_EQ(p.btPort(0), NONE);
    CHECK_EQ(p.usbPort(A), 0);
    r = p.detachUsb(0);
    CHECK_EQ(r.link, 0); // Bluetooth が引き継ぐ
    CHECK_EQ(p.btPort(0), 0);
    CHECK_EQ(p.attachBt(0, A), 0);
    CHECK_EQ(p.detachBt(0), 0);
    CHECK_EQ(p.free(0), true);
}

// USB が先
void testUsbFirst() {
    PadPorts p;
    CHECK_EQ(p.attachUsb(&A).port, 0);
    CHECK_EQ(p.attachBt(1, A), NONE);
    CHECK_EQ(p.free(1), true);
    // Bluetooth が先に切れたら、USB を抜いたあとは空く
    CHECK_EQ(p.detachBt(1), NONE);
    CHECK_EQ(p.detachUsb(0).link, NONE);
    CHECK_EQ(p.free(0), true);
    CHECK_EQ(p.attachUsb(&A).port, 0); // つなぎ直せる
    CHECK_EQ(p.detachUsb(0).link, NONE);
    CHECK_EQ(p.attachBt(0, A), 0);
}

// 同じ機種の 2 台は、2 台とも使える
void testTwoPads() {
    PadPorts p;
    CHECK_EQ(p.attachBt(0, A), 0);
    CHECK_EQ(p.attachUsb(&B).port, 1);
    CHECK_EQ(p.attachBt(0, A), 0);
    PadPorts q;
    CHECK_EQ(q.attachBt(0, A), 0);
    CHECK_EQ(q.attachBt(1, B), 1);
    // 両方埋まっていても、2 台目に USB をつないだら、2 台目のポートを引き継ぐ
    PadPorts::Result r = q.attachUsb(&B);
    CHECK_EQ(r.port, 1);
    CHECK_EQ(r.link, 1);
    CHECK_EQ(q.attachBt(0, A), 0);
    CHECK_EQ(q.attachUsb(&C).port, NONE); // 3 台目は入らない
    CHECK_EQ(q.detachBt(0), 0);
    // 1 が空いていても、2 台目は 2 のまま引き継ぐ
    CHECK_EQ(q.detachUsb(1).link, 1);
    CHECK_EQ(q.btPort(1), 1);
    CHECK_EQ(q.attachBt(1, B), 1);
    // USB どうしは、アドレスが同じでも (互換品) 2 台として扱う
    PadPorts u;
    CHECK_EQ(u.attachUsb(&A).port, 0);
    CHECK_EQ(u.attachUsb(&A).port, 1);
    CHECK_EQ(u.attachBt(0, A), NONE);
    CHECK_EQ(u.detachUsb(0).link, NONE); // もう 1 つの USB で使っている
    CHECK_EQ(u.detachUsb(1).link, 0);
}

// 別のパッドとして両方使っているときに、ログに出す内容
void testPair() {
    PadPorts p;
    CHECK_EQ(p.attachBt(0, A), 0);
    CHECK_EQ(p.pair() == PadPorts::Pair::NONE, true);
    p.attachUsb(&B);
    CHECK_EQ(p.pair() == PadPorts::Pair::DIFFERENT, true);
    BtAddr reversed;
    for (int i = 0; i < 6; i++) reversed.b[i] = A.b[5 - i];
    p.identifyUsb(1, &reversed);
    CHECK_EQ(p.pair() == PadPorts::Pair::REVERSED, true);
    p.identifyUsb(1, nullptr);
    CHECK_EQ(p.pair() == PadPorts::Pair::NONE, true);
}

// USB のほうのアドレスを読めないときは、別のパッドとして扱う
void testUnknownAddress() {
    PadPorts p;
    CHECK_EQ(p.attachBt(0, A), 0);
    const PadPorts::Result r = p.attachUsb(nullptr);
    CHECK_EQ(r.port, 1);
    CHECK_EQ(r.link, NONE);
    CHECK_EQ(p.attachBt(0, A), 0);
    CHECK_EQ(p.detachUsb(1).link, NONE);
    // Bluetooth を始めたときに、もうつないである USB のアドレスを読む
    PadPorts q;
    CHECK_EQ(q.attachUsb(nullptr).port, 0);
    q.identifyUsb(0, &A);
    CHECK_EQ(q.attachBt(0, A), NONE);
    // 外したあとは、前のアドレスを使わない
    CHECK_EQ(q.detachUsb(0).link, 0);
    CHECK_EQ(q.detachBt(0), 0);
    CHECK_EQ(q.attachUsb(nullptr).port, 0);
    CHECK_EQ(q.usbPort(A), NONE);
}

// 1 回の操作が、メニューのキー 1 つになる (前は、USB と Bluetooth の両方のポートから 1 つずつ、2 つ届いた)
int menuKeysForOnePress(const BtAddr* usbAddr) {
    PadPorts p;
    PadMenuInput menu[PadPorts::PORTS];
    int keys = 0;
    auto report = [&](int port, uint8_t bits) {
        if (port < 0) return;
        uint8_t out, ev[PadMenuInput::MAX_EVENTS];
        int n = 0;
        menu[port].update(true, 0, bits, true, out, ev, n);
        keys += n;
    };
    p.attachBt(0, A);
    const int usb = p.attachUsb(usbAddr).port;
    for (uint8_t bits : {(uint8_t)InputSink::JOY_RIGHT, (uint8_t)0}) { // 右を押して離す。同じ操作が両方から届く
        report(p.attachBt(0, A), bits);
        report(usb, bits);
    }
    return keys;
}
void testOnePress() {
    CHECK_EQ(menuKeysForOnePress(&A), 1);
    CHECK_EQ(menuKeysForOnePress(nullptr), 2); // 見分けられなければ、2 台分のまま
}

// 読んだアドレスは、外すまで覚える
void testAddressCache() {
    PadAddressCache c;
    int dev[PadAddressCache::SIZE + 1];
    CHECK_EQ(c.find(&dev[0]) == nullptr, true);
    CHECK_EQ(c.find(nullptr) == nullptr, true);
    CHECK_EQ(c.store(&dev[0], &A), true);
    CHECK_EQ(c.store(&dev[1], nullptr), true); // 読めなかったことも覚える
    CHECK_EQ(c.find(&dev[0]) != nullptr && c.find(&dev[0])->ok && c.find(&dev[0])->addr == A, true);
    CHECK_EQ(c.find(&dev[1]) != nullptr && !c.find(&dev[1])->ok, true);
    // 外したあと、同じ番地に別のパッドが来たら、読み直す
    c.forget(&dev[0]);
    CHECK_EQ(c.find(&dev[0]) == nullptr, true);
    CHECK_EQ(c.find(&dev[1]) != nullptr, true);
    CHECK_EQ(c.store(&dev[0], &B), true);
    CHECK_EQ(c.find(&dev[0])->addr == B, true);
    CHECK_EQ(c.store(&dev[2], &C), true);
    CHECK_EQ(c.store(&dev[3], &C), true);
    CHECK_EQ(c.store(&dev[4], &C), false); // いっぱい
    CHECK_EQ(c.find(&dev[4]) == nullptr, true);
}

} // namespace

int main() {
    testAddressCache();
    testUsbTakesOver();
    testUsbFirst();
    testTwoPads();
    testPair();
    testUnknownAddress();
    testOnePress();
    return finish();
}
