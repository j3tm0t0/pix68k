// USB のタッチパッド (platform/ptp.h、platform/ptp_mouse.h。#797)
#include <string.h>

#include "platform/ptp_mouse.h"
#include "test_check.h"

using namespace platform;

namespace {

constexpr uint8_t L = InputSink::MOUSE_LEFT, R = InputSink::MOUSE_RIGHT;

// Argon ONE UP の内蔵のタッチパッド (Raspberry Pi OS で読んだもの)。レポート 1 がマウス、9 がタッチパッド、12 が Input Mode
const uint8_t kArgon[] = {
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x05, 0x81, 0x02, 0x75, 0x03, 0x95, 0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xa1, 0x02, 0x09, 0x48, 0x15, 0x00, 0x25, 0x01, 0x35, 0x01,
    0x45, 0x04, 0x75, 0x02, 0x95, 0x01, 0xa4, 0xb1, 0x02, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x35, 0x00, 0x45, 0x00, 0x75,
    0x08, 0x81, 0x06, 0xc0, 0xa1, 0x02, 0x09, 0x48, 0xb4, 0xb1, 0x02, 0x35, 0x00, 0x45, 0x00, 0x75, 0x04, 0xb1, 0x03, 0x05,
    0x0c, 0x0a, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x81, 0x06, 0xc0, 0xc0, 0xc0, 0x05, 0x0d, 0x09, 0x05, 0xa1,
    0x01, 0x85, 0x09, 0x09, 0x22, 0xa1, 0x02, 0x15, 0x00, 0x25, 0x01, 0x09, 0x42, 0x09, 0x47, 0x95, 0x02, 0x75, 0x01, 0x81,
    0x02, 0x75, 0x01, 0x95, 0x02, 0x81, 0x03, 0x95, 0x01, 0x75, 0x04, 0x25, 0x0f, 0x09, 0x51, 0x81, 0x02, 0x09, 0x54, 0x25,
    0x05, 0x95, 0x01, 0x75, 0x03, 0x81, 0x02, 0x75, 0x01, 0x95, 0x02, 0x81, 0x03, 0x05, 0x09, 0x09, 0x01, 0x09, 0x02, 0x09,
    0x03, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x05, 0x01, 0x15, 0x00, 0x26, 0xac, 0x06, 0x75, 0x0c, 0x55, 0x0e,
    0x65, 0x11, 0x09, 0x30, 0x35, 0x00, 0x46, 0xd8, 0x04, 0x95, 0x01, 0x81, 0x02, 0x26, 0x40, 0x04, 0x46, 0x16, 0x03, 0x09,
    0x31, 0x81, 0x02, 0xc0, 0x55, 0x0c, 0x66, 0x01, 0x10, 0x47, 0xff, 0xff, 0x00, 0x00, 0x27, 0xff, 0xff, 0x00, 0x00, 0x75,
    0x10, 0x95, 0x01, 0x05, 0x0d, 0x09, 0x56, 0x81, 0x02, 0x05, 0x0d, 0x85, 0x0a, 0x09, 0x55, 0x09, 0x59, 0x75, 0x04, 0x95,
    0x02, 0x25, 0x0f, 0xb1, 0x02, 0x06, 0x00, 0xff, 0x85, 0x0b, 0x09, 0xc6, 0x25, 0x08, 0x75, 0x08, 0x95, 0x01, 0xb1, 0x02,
    0x09, 0xc7, 0x26, 0xff, 0x00, 0x95, 0x20, 0xb1, 0x02, 0xc0, 0x05, 0x0d, 0x09, 0x0e, 0xa1, 0x01, 0x85, 0x0c, 0x09, 0x22,
    0xa1, 0x02, 0x09, 0x52, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0xb1, 0x02, 0xc0, 0x09, 0x22, 0xa1, 0x00, 0x85,
    0x0d, 0x09, 0x57, 0x09, 0x58, 0x75, 0x01, 0x95, 0x02, 0x25, 0x01, 0xb1, 0x02, 0x95, 0x06, 0xb1, 0x03, 0xc0, 0xc0, 0x06,
    0x01, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x06, 0x15, 0x00, 0x25, 0xff, 0x1a, 0x01, 0x00, 0x2a, 0x0f, 0x04, 0x75, 0x08,
    0x96, 0x0f, 0x04, 0xb1, 0x02, 0x85, 0x07, 0x15, 0x00, 0x25, 0xff, 0x19, 0x01, 0x29, 0x07, 0x75, 0x08, 0x95, 0x07, 0xb1,
    0x02, 0xc0, 0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x05, 0x15, 0x00, 0x25, 0xff, 0x19, 0x01, 0x29, 0x05, 0x75,
    0x08, 0x95, 0x05, 0xb1, 0x02, 0xc0,
};

// 2 本の指が 1 つのレポートに入り、レポート ID がなく、大きさも書いていないもの (作り物)
const uint8_t kTwo[] = {
    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01,
#define FINGER                                                                                                          \
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02, 0x15, 0x00, 0x25, 0x01, 0x09, 0x42, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x03, \
        0x81, 0x03, 0x09, 0x51, 0x25, 0x0f, 0x75, 0x04, 0x95, 0x01, 0x81, 0x02, 0x05, 0x01, 0x26, 0xe8, 0x03, 0x75, 0x10,   \
        0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02, 0xc0
    FINGER, FINGER,
    0x05, 0x0d, 0x09, 0x54, 0x25, 0x05, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x09, 0x09, 0x01, 0x25, 0x01, 0x75, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03, 0xc0};

// ふつうのマウス
const uint8_t kMouse[] = {0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00,
                          0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30,
                          0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xc0, 0xc0};

void testParse() {
    const PtpLayout l = parsePtp(kArgon, sizeof kArgon);
    CHECK_EQ(l.valid, true);
    CHECK_EQ(l.reportId, 9);
    CHECK_EQ(l.bytes, 8);
    CHECK_EQ(l.maxBytes >= 8, true);
    CHECK_EQ(l.fingers, 1);
    CHECK_EQ(l.maxX, 1708);
    CHECK_EQ(l.maxY, 1088);
    CHECK_EQ(l.sizeX, 12400); // 124mm x 79mm
    CHECK_EQ(l.sizeY, 7900);
    CHECK_EQ(l.modeId, 12);
    CHECK_EQ(l.modeBytes, 2);
    // 実機で届いたレポート
    const uint8_t rep[8] = {0x09, 0x03, 0x01, 0x75, 0x32, 0x27, 0, 0};
    CHECK_EQ(l.finger[0].tip.get(rep, 8), 1u);
    CHECK_EQ(l.finger[0].confidence.get(rep, 8), 1u);
    CHECK_EQ(l.finger[0].id.get(rep, 8), 0u);
    CHECK_EQ(l.count.get(rep, 8), 1u);
    CHECK_EQ(l.button[0].get(rep, 8), 0u);
    CHECK_EQ(l.finger[0].x.get(rep, 8), 0x275u);
    CHECK_EQ(l.finger[0].y.get(rep, 8), 0x273u);
    uint8_t buf[8] = {0xff, 0xff};
    CHECK_EQ(ptpModeReport(l, 0, buf, sizeof buf), 2u);
    CHECK_EQ(buf[0], 12);
    CHECK_EQ(buf[1], 0);
    CHECK_EQ(ptpModeReport(l, 3, buf, sizeof buf), 2u);
    CHECK_EQ(buf[1], 3);
    CHECK_EQ(ptpModeReport(l, 3, buf, 1), 0u);

    const PtpLayout two = parsePtp(kTwo, sizeof kTwo);
    CHECK_EQ(two.valid, true);
    CHECK_EQ(two.reportId, 0);
    CHECK_EQ(two.fingers, 2);
    CHECK_EQ(two.bytes, 12);
    CHECK_EQ(two.sizeX, 0);
    CHECK_EQ(ptpModeReport(two, 0, buf, sizeof buf), 0u);

    CHECK_EQ(parsePtp(kMouse, sizeof kMouse).valid, false);
    // 途中で切れた記述子と、でたらめな記述子でも、はみ出して読まない (ASan で見る)
    for (unsigned n = 0; n < sizeof kArgon; n++) {
        uint8_t* p = new uint8_t[n];
        memcpy(p, kArgon, n);
        parsePtp(p, n);
        delete[] p;
    }
    unsigned seed = 1;
    for (int i = 0; i < 20000; i++) {
        uint8_t b[sizeof kArgon];
        memcpy(b, kArgon, sizeof b);
        for (int k = 0; k < 4; k++) {
            seed = seed * 1103515245u + 12345u;
            b[(seed >> 16) % sizeof b] = (uint8_t)(seed >> 8);
        }
        parsePtp(b, sizeof b);
    }
}

// 届いたレポートの振り分け、長さの上限、ほかのインターフェースの Input Mode
void testLayout() {
    PtpLayout l = parsePtp(kArgon, sizeof kArgon);
    const uint8_t pad[8] = {9}, mouse[8] = {1};
    CHECK_EQ(l.matches(pad, 8), true);
    CHECK_EQ(l.matches(mouse, 8), false);
    CHECK_EQ(l.matches(pad, 0), false);
    // レポート ID がなければ、先頭のバイトの値では決めない
    PtpLayout two = parsePtp(kTwo, sizeof kTwo);
    const uint8_t zero[12] = {0}, touch[12] = {1};
    CHECK_EQ(two.matches(zero, 12), true);
    CHECK_EQ(two.matches(touch, 12), true);
    CHECK_EQ(two.matches(zero, 4), false);
    CHECK_EQ(PtpLayout().matches(zero, 0), false);
    // 別のインターフェースの Input Mode。もうあれば替えない
    CHECK_EQ(two.takeMode(parsePtp(kMouse, sizeof kMouse)), false);
    CHECK_EQ(two.takeMode(l), true);
    uint8_t buf[8] = {};
    CHECK_EQ(ptpModeReport(two, 3, buf, sizeof buf), 2u);
    CHECK_EQ(buf[0], 12);
    CHECK_EQ(buf[1], 3);
    CHECK_EQ(l.takeMode(two), false);

    // 長さの上限: ほかのレポートが長ければ頭打ち、タッチパッドのレポートが長ければ使わない
    uint8_t d[sizeof kTwo + 32];
    const uint8_t other[] = {0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x07, 0x75, 0x08, 0x96, 0xe8, 0x03, 0x81, 0x02, 0xc0};
    uint8_t a[sizeof kArgon + sizeof other];
    memcpy(a, kArgon, sizeof kArgon);
    memcpy(a + sizeof kArgon, other, sizeof other);
    const PtpLayout big = parsePtp(a, sizeof a);
    CHECK_EQ(big.valid, true);
    CHECK_EQ(big.bytes, 8);
    CHECK_EQ(big.maxBytes, PtpLayout::MAX_BYTES);
    const uint8_t fill[] = {0x75, 0x08, 0x96, 0xe8, 0x03, 0x81, 0x03, 0xc0};
    memcpy(d, kTwo, sizeof kTwo - 1);
    memcpy(d + sizeof kTwo - 1, fill, sizeof fill);
    CHECK_EQ(parsePtp(d, sizeof kTwo - 1 + sizeof fill).valid, false);
}

void testInterfaces() {
    const uint8_t c[] = {9, 2, 0, 0, 3, 1, 0, 0xa0, 50,
                         9, 4, 0, 0, 1, 3, 1, 1, 0, 9, 0x21, 0x11, 1, 0, 1, 0x22, 65, 0, 7, 5, 0x81, 3, 8, 0, 10, // キーボード
                         9, 4, 1, 0, 1, 1, 1, 0, 0, 9, 0x21, 0, 0, 0, 0, 0, 0, 0,                                 // HID ではない
                         9, 4, 2, 0, 1, 3, 0, 0, 0, 9, 0x21, 0x11, 1, 0, 1, 0x22, 0x46, 1, 7, 5, 0x82, 3, 64, 0, 7,
                         9, 4, 2, 1, 1, 3, 0, 0, 0, 9, 0x21, 0x11, 1, 0, 1, 0x22, 9, 0}; // 代替設定
    HidInterfaces h(c, sizeof c);
    CHECK_EQ(h.next(), true);
    CHECK_EQ(h.number, 0);
    CHECK_EQ(h.reportLength, 65);
    CHECK_EQ(h.next(), true);
    CHECK_EQ(h.number, 2);
    CHECK_EQ(h.reportType, 0x22);
    CHECK_EQ(h.reportLength, 0x146);
    CHECK_EQ(h.next(), false);
    CHECK_EQ(h.next(), false);
    for (unsigned n = 0; n < sizeof c; n++) { // 途中で切れていても、はみ出して読まず、終わる
        uint8_t* p = new uint8_t[n];
        memcpy(p, c, n);
        HidInterfaces t(p, n);
        while (t.next()) {}
        delete[] p;
    }
    const uint8_t bad[] = {9, 4, 0, 0, 1, 3, 1, 1, 0, 0, 0x21, 1, 2};
    HidInterfaces b(bad, sizeof bad);
    CHECK_EQ(b.next(), false);
}

// Argon のレポートを作って送り、動いた量を足していく
struct Rig {
    PtpLayout l = parsePtp(kArgon, sizeof kArgon);
    PtpMouse m;
    TouchMousePacer pacer;
    unsigned ms = 1000;
    int x = 0, y = 0;
    uint8_t buttons = 0, tap = 0;
    // px、py は機器の座標。dt は前のレポートからの時間
    void send(bool down, int px, int py, int id = 0, int count = 1, int click = 0, bool blocked = false, unsigned dt = 8, bool sure = true) {
        ms += dt;
        const uint8_t r[8] = {9, (uint8_t)((down ? 1 : 0) | (sure ? 2 : 0) | id << 4), (uint8_t)(count | click << 5), (uint8_t)px,
                              (uint8_t)(px >> 8 | (py & 15) << 4), (uint8_t)(py >> 4), 0, 0};
        const PtpMouse::Result v = m.report(l, r, sizeof r, ms, blocked);
        x += v.move.dx;
        y += v.move.dy;
        buttons = v.move.buttons;
        tap = v.tap;
    }
};

void testMove() {
    Rig r;
    r.send(true, 400, 400);
    CHECK_EQ(r.x == 0 && r.y == 0, true); // 置いただけでは動かない
    for (int i = 1; i <= 138; i++) r.send(true, 400 + i, 400); // 約 10mm
    CHECK_EQ(r.x > 65 && r.x < 80, true);                      // 1mm で約 8
    CHECK_EQ(r.y, 0);
    const int x = r.x;
    r.send(false, 538, 400);
    CHECK_EQ(r.tap, 0); // 動かしたので、タップではない
    r.send(true, 1500, 1000); // 別の所に置き直しても、飛ばない
    CHECK_EQ(r.x, x);
    CHECK_EQ(r.y, 0);
    for (int i = 1; i <= 138; i++) r.send(true, 1500, 1000 - i);
    CHECK_EQ(r.y < -65 && r.y > -80, true); // 縦も同じ速さ

    Rig f;
    f.m.setSpeed(200);
    f.send(true, 400, 400);
    for (int i = 1; i <= 138; i++) f.send(true, 400 + i, 400);
    CHECK_EQ(f.x > 2 * x - 5 && f.x < 2 * x + 15, true);
}

void testTap() {
    Rig r;
    r.send(true, 400, 400);
    r.send(true, 402, 401);
    r.send(false, 402, 401, 0, 1, 0, false, 60);
    CHECK_EQ(r.tap, L);
    CHECK_EQ(r.buttons, 0);
    // 長く触れていた
    r.send(true, 400, 400);
    r.send(false, 400, 400, 0, 1, 0, false, 400);
    CHECK_EQ(r.tap, 0);
    // 2 本でタップ
    r.send(true, 400, 400, 0, 2);
    r.send(true, 800, 400, 1, 0);
    r.send(false, 400, 400, 0, 2);
    CHECK_EQ(r.tap, 0);
    r.send(false, 800, 400, 1, 0);
    CHECK_EQ(r.tap, R);
    // 手のひら
    r.send(true, 400, 400, 0, 1, 0, false, 8, false);
    r.send(false, 400, 400, 0, 1, 0, false, 8, false);
    CHECK_EQ(r.tap, 0);
    // 設定メニューを開いている間のタップと、置いている間に開いたとき
    r.send(true, 400, 400, 0, 1, 0, true);
    r.send(false, 400, 400);
    CHECK_EQ(r.tap, 0);
    r.send(true, 400, 400);
    r.m.release();
    r.send(false, 400, 400);
    CHECK_EQ(r.tap, 0);
}

void testClick() {
    Rig r;
    r.send(true, 400, 400);
    r.send(true, 400, 400, 0, 1, 1);
    CHECK_EQ(r.buttons, L);
    for (int i = 1; i <= 100; i++) r.send(true, 400 + i, 400, 0, 1, 1);
    CHECK_EQ(r.buttons, L); // ドラッグ
    CHECK_EQ(r.x > 30, true);
    r.send(true, 500, 400);
    CHECK_EQ(r.buttons, 0);
    r.send(false, 500, 400);
    CHECK_EQ(r.tap, 0);
    // 右下を押すと右、右上は左
    r.send(true, 1500, 1000);
    r.send(true, 1500, 1000, 0, 1, 1);
    CHECK_EQ(r.buttons, R);
    r.send(false, 1500, 1000);
    CHECK_EQ(r.buttons, 0);
    r.send(true, 1500, 200);
    r.send(true, 1500, 200, 0, 1, 1);
    CHECK_EQ(r.buttons, L);
    r.send(false, 1500, 200);
    // 機器が右のボタンとして送った
    r.send(true, 400, 400);
    r.send(true, 400, 400, 0, 1, 2);
    CHECK_EQ(r.buttons, R);
    r.send(false, 400, 400);
    // 2 本置いて押した
    r.send(true, 400, 400, 0, 2);
    r.send(true, 800, 400, 1, 0);
    r.send(true, 400, 400, 0, 2, 1);
    CHECK_EQ(r.buttons, R);
}

void testTwoInOneReport() {
    const PtpLayout l = parsePtp(kTwo, sizeof kTwo);
    PtpMouse m;
    uint8_t r[12] = {0x11, 100, 0, 100, 0, 0x21, 0x84, 3, 100, 0, 2, 0};
    m.report(l, r, sizeof r, 0, false);
    uint8_t up[12] = {0x10, 100, 0, 100, 0, 0x20, 0x84, 3, 100, 0, 2, 0};
    CHECK_EQ(m.report(l, up, sizeof up, 50, false).tap, R);
    r[10] = 1; // 1 本だけ。2 本目の場所に残った値は見ない
    m.report(l, r, sizeof r, 1000, false);
    r[10] = 0;
    r[0] = 0x10;
    r[5] = 0;
    r[10] = 1;
    CHECK_EQ(m.report(l, r, sizeof r, 1050, false).tap, L);
    CHECK_EQ(m.report(l, r, 5, 1060, false).tap, 0); // 短いレポートは捨てる
}

// タップの押して離すのが、別々のパケットになる。ゲームパッドのタッチパッドとは別に数える
void testPacer() {
    TouchMousePacer p;
    constexpr int pad = TouchMousePacer::USB_PAD;
    p.add(pad, 0, 0, L);
    p.add(pad, 0, 0, 0);
    int n = 0;
    uint8_t last = 0xff;
    auto emit = [&](int, int, uint8_t b) {
        n++;
        last = b;
    };
    p.pump(true, true, emit);
    CHECK_EQ(n, 1);
    CHECK_EQ(last, L);
    p.pump(false, true, emit);
    CHECK_EQ(n, 1);
    p.pump(true, true, emit);
    CHECK_EQ(n, 2);
    CHECK_EQ(last, 0);
    p.add(0, 0, 0, R);
    p.add(pad, 0, 0, L);
    p.pump(true, true, emit);
    p.pump(true, true, emit);
    CHECK_EQ(last, L | R);
    p.disconnect(pad);
    p.pump(true, true, emit);
    CHECK_EQ(last, R);
}

} // namespace

int main() {
    testParse();
    testLayout();
    testInterfaces();
    testMove();
    testTap();
    testClick();
    testTwoInOneReport();
    testPacer();
    return finish();
}
