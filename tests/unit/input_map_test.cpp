// src/platform/input_map.h のテスト: USB マウスのレポートの溜め方 (送り先が満杯のとき、短いクリック)、
// USB ゲームパッドの状態からジョイスティックのビットへの対応 (配置が分かるもの、ハット、アナログ軸の遊び)、
// ゲームパッドの Start + Select (リセット) の見つけ方、ゲームパッドでの設定メニューの操作
#include <initializer_list>
#include <string.h>
#include <limits.h>

#include "platform/input_map.h"
#include "test_check.h"

namespace {

using platform::InputSink;

struct Sent {
    int dx, dy;
    uint8_t b;
};

struct Sink {
    Sent log[32];
    int n = 0;
    bool full = false;
    bool operator()(int dx, int dy, uint8_t b) {
        if (full || n >= 32) return false;
        log[n++] = {dx, dy, b};
        return true;
    }
};

void testMouseTracker() {
    printf("mouse tracker\n");
    platform::MouseTracker t(100);
    Sink s;
    auto emit = [&s](int dx, int dy, uint8_t b) { return s(dx, dy, b); };
    CHECK_EQ(t.report(3, -2, 0, emit), 1);
    CHECK_EQ(s.n, 1);
    CHECK_EQ(s.log[0].dx, 3);
    CHECK_EQ(s.log[0].dy, (uint64_t)(int64_t)-2);
    // 満杯の間は溜める
    s.full = true;
    t.report(5, 0, 0, emit);
    t.report(5, 1, 0, emit);
    CHECK_EQ(t.pending(), 1);
    s.full = false;
    CHECK_EQ(t.flush(emit), 1);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.log[1].dx, 10);
    CHECK_EQ(s.log[1].dy, 1);
    // 1 回に送るのは ±limit まで
    t.report(250, 0, 0, emit);
    CHECK_EQ(s.n, 5);
    CHECK_EQ(s.log[2].dx, 100);
    CHECK_EQ(s.log[3].dx, 100);
    CHECK_EQ(s.log[4].dx, 50);
    // 満杯の間に押して離したクリックは、押した → 離したの 2 回で送る
    s.n = 0;
    s.full = true;
    t.report(0, 0, InputSink::MOUSE_LEFT, emit);
    t.report(0, 0, 0, emit);
    s.full = false;
    t.flush(emit);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.log[0].b, InputSink::MOUSE_LEFT);
    CHECK_EQ(s.log[1].b, 0);
    CHECK_EQ(t.pending(), 0);
    // 押したままなら 1 回
    s.n = 0;
    t.report(0, 0, InputSink::MOUSE_RIGHT, emit);
    CHECK_EQ(s.n, 1);
    CHECK_EQ(s.log[0].b, InputSink::MOUSE_RIGHT);
    t.releaseAll(emit);
    CHECK_EQ(s.n, 2);
    CHECK_EQ(s.log[1].b, 0);
    // 溜めた移動量に int の範囲を超える値を足しても、あふれずに同じ向きのまま
    s.n = 0;
    s.full = true;
    t.report(1000, -1000, 0, emit);
    t.report(INT_MAX, INT_MIN, 0, emit);
    s.full = false;
    CHECK_EQ(t.flush(emit), 0); // 1 回に 64 個までしか送らないので残る
    CHECK_EQ(s.n, 32);
    CHECK_EQ(s.log[0].dx, 100);
    CHECK_EQ(s.log[0].dy, (uint64_t)(int64_t)-100);
}

// コンフィグレーション記述子から HID 記述子のレポート記述子の長さを読む
void testHidReportDescriptorInfo() {
    printf("hid report descriptor info\n");
    const uint8_t config[] = {
        9, 0x02, 59, 0, 2, 1, 0, 0x80, 50,                // コンフィグレーション
        9, 0x04, 0, 0, 1, 0x03, 0, 0, 0,                  // インタフェース 0 (HID)
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x3f, 0x00,      // HID: レポート記述子 63 バイト
        7, 0x05, 0x81, 0x03, 8, 0, 10,                    // エンドポイント
        9, 0x04, 1, 0, 1, 0x03, 0, 0, 0,                  // インタフェース 1
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x89, 0x01,      // HID: 393 バイト
        7, 0x05, 0x82, 0x03, 8, 0, 10,
    };
    uint8_t type = 0;
    unsigned len = 0;
    CHECK_EQ(platform::hidReportDescriptorInfo(config, sizeof config, 0, type, len), 1);
    CHECK_EQ(type, 0x22);
    CHECK_EQ(len, 63u);
    CHECK_EQ(platform::hidReportDescriptorInfo(config, sizeof config, 1, type, len), 1);
    CHECK_EQ(len, 393u);
    CHECK_EQ(platform::hidReportDescriptorInfo(config, sizeof config, 2, type, len), 0);
    // 長さが壊れている
    uint8_t bad[sizeof config];
    for (unsigned i = 0; i < sizeof config; i++) bad[i] = config[i];
    bad[9] = 0;
    CHECK_EQ(platform::hidReportDescriptorInfo(bad, sizeof bad, 0, type, len), 0);
    // HID 記述子に 2 つの記述子が並び、レポート記述子 (0x22) が 2 つ目にある (1 つ目は物理記述子 0x23)
    const uint8_t two[] = {
        9, 0x02, 30, 0, 1, 1, 0, 0x80, 50,
        9, 0x04, 0, 0, 1, 0x03, 0, 0, 0,
        12, 0x21, 0x11, 0x01, 0, 2, 0x23, 0x10, 0x00, 0x22, 0x5a, 0x00, // HID: 物理 16 バイト、レポート 90 バイト
    };
    type = 0;
    len = 0;
    CHECK_EQ(platform::hidReportDescriptorInfo(two, sizeof two, 0, type, len), 1);
    CHECK_EQ(type, 0x22);
    CHECK_EQ(len, 90u);
    // bNumDescriptors が 0、レポート記述子がない、bLength に収まらない
    uint8_t none[sizeof two];
    for (unsigned i = 0; i < sizeof two; i++) none[i] = two[i];
    none[18 + 5] = 0;
    CHECK_EQ(platform::hidReportDescriptorInfo(none, sizeof none, 0, type, len), 0);
    none[18 + 5] = 1; // 物理記述子だけ
    CHECK_EQ(platform::hidReportDescriptorInfo(none, sizeof none, 0, type, len), 0);
    none[18] = 9; // bLength 9 では 2 つ目は読まない (total が 27 なので残りも読まず、0x22 がないので false)
    none[18 + 5] = 2;
    CHECK_EQ(platform::hidReportDescriptorInfo(none, 27, 0, type, len), 0);

    // bCountryCode (HID 記述子の 5 バイト目)
    uint8_t jp[sizeof config];
    for (unsigned i = 0; i < sizeof config; i++) jp[i] = config[i];
    jp[18 + 4] = 15;
    uint8_t country = 0xff;
    CHECK_EQ(platform::hidCountryCode(config, sizeof config, 0, country), 1);
    CHECK_EQ(country, 0);
    CHECK_EQ(platform::hidCountryCode(jp, sizeof jp, 0, country), 1);
    CHECK_EQ(country, 15);
    CHECK_EQ(platform::hidCountryCode(jp, sizeof jp, 1, country), 1);
    CHECK_EQ(country, 0);
    CHECK_EQ(platform::hidCountryCode(jp, sizeof jp, 2, country), 0);
    CHECK_EQ(platform::hidCountryCode(bad, sizeof bad, 0, country), 0);
}

// レポート記述子からハットの論理範囲を読む
void testHidHatRange() {
    printf("hid hat range\n");
    // よくあるゲームパッド: X / Y 軸、ボタン 12 個、ハット (論理 1-8、Null 状態あり)
    const uint8_t desc18[] = {
        0x05, 0x01, 0x09, 0x05, 0xa1, 0x01,                               // Game Pad, Collection
        0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x02, // 軸
        0x05, 0x09, 0x19, 0x01, 0x29, 0x0c, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0c, 0x81, 0x02, // ボタン
        0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x42, // ハット
        0xc0,
    };
    int lo = -1, hi = -1;
    CHECK_EQ(platform::hidHatLogicalRange(desc18, sizeof desc18, lo, hi), 1);
    CHECK_EQ(lo, 1);
    CHECK_EQ(hi, 8);
    // 論理 0-7 のハット (ジョイスティックの用途)
    const uint8_t desc07[] = {
        0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0xc0,
    };
    CHECK_EQ(platform::hidHatLogicalRange(desc07, sizeof desc07, lo, hi), 1);
    CHECK_EQ(lo, 0);
    CHECK_EQ(hi, 7);
    // ボタンの Usage Page の Usage 0x39 (57 番目のボタン) はハットではない
    const uint8_t button39[] = {
        0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x05, 0x09, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x02, 0xc0,
    };
    CHECK_EQ(platform::hidHatLogicalRange(button39, sizeof button39, lo, hi), 0);
    // 8 方向でない論理範囲 (0-3、角度 0-315 など) は使わない
    const uint8_t hat4[] = {
        0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x03,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0xc0,
    };
    CHECK_EQ(platform::hidHatLogicalRange(hat4, sizeof hat4, lo, hi), 0);
    // 4 バイトの論理範囲で、差を int で計算するとあふれて 7 になるもの (0x7ffffffc..0x80000003) は使わない
    const uint8_t wrap[] = {
        0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x09, 0x39, 0x17, 0xfc, 0xff, 0xff, 0x7f, 0x27, 0x03, 0x00, 0x00, 0x80,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0xc0,
    };
    CHECK_EQ(platform::hidHatLogicalRange(wrap, sizeof wrap, lo, hi), 0);
    // ハットがない、途中で切れている
    CHECK_EQ(platform::hidHatLogicalRange(desc18, 21, lo, hi), 0);
    CHECK_EQ(platform::hidHatLogicalRange(desc07, 11, lo, hi), 0);
}

// ハットの値の直し方
void testHatDecoder() {
    printf("hat decoder\n");
    // 論理最小値が分かっているとき
    platform::HatDecoder h;
    h.reset(1);
    CHECK_EQ(h.decode(0), 8);
    CHECK_EQ(h.decode(1), 0); // 上
    CHECK_EQ(h.decode(8), 7); // 左上
    h.reset(0);
    CHECK_EQ(h.decode(0), 0);
    CHECK_EQ(h.decode(8), 8);
    CHECK_EQ(h.decode(15), 8);
    // 分からないとき: 離してつないだ 0-7 の機種 (最初が 8)
    h.reset(-1);
    CHECK_EQ(h.decode(8), 8);
    CHECK_EQ(h.base(), 0);
    CHECK_EQ(h.decode(0), 0); // 上
    CHECK_EQ(h.decode(3), 3);
    // 離してつないだ 1-8 の機種 (最初が 0)
    h.reset(-1);
    CHECK_EQ(h.decode(0), 8);
    CHECK_EQ(h.base(), 1);
    CHECK_EQ(h.decode(1), 0); // 上
    CHECK_EQ(h.decode(8), 7); // 左上
    CHECK_EQ(h.decode(0), 8);
    // 離すと 15 の 0-7 の機種
    h.reset(-1);
    CHECK_EQ(h.decode(15), 8);
    CHECK_EQ(h.decode(0), 0);
    // 0-7 の機種で上を押したままつないだ (最初が 0): 1-8 と見誤るが、離したときの 15 で 0-7 に直る
    h.reset(-1);
    CHECK_EQ(h.decode(0), 8);
    CHECK_EQ(h.decode(15), 8);
    CHECK_EQ(h.base(), 0);
    CHECK_EQ(h.decode(0), 0);
    // 操作したときに初めてレポートを送る機種 (最初が 1-7): 0 と 8 のどちらかが来るまでは 0-7 として読む
    h.reset(-1);
    CHECK_EQ(h.decode(2), 2);
    CHECK_EQ(h.base(), -1);
    CHECK_EQ(h.decode(8), 8);
    CHECK_EQ(h.base(), 0);
    // joystickBits() に通しても、1-8 の機種で離したときに上にならない
    h.reset(-1);
    platform::GamePadInput in;
    in.nhats = 1;
    in.hat = h.decode(0);
    CHECK_EQ(platform::joystickBits(in), 0);
    in.hat = h.decode(5); // 下
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_DOWN);
    // int の端の値は離している。負の値からは機種を決めない
    for (int base = -1; base <= 1; base++) {
        h.reset(base);
        CHECK_EQ(h.decode(INT_MIN), 8);
        CHECK_EQ(h.decode(-1), 8);
        CHECK_EQ(h.base(), (uint64_t)(int64_t)base);
        CHECK_EQ(h.decode(INT_MAX), 8);
        CHECK_EQ(h.base(), base == 1 ? 1 : 0); // 固定した値は、9 以上が来ても変えない
    }
    // 機種を決め直す境目: 1-8 の機種として読んでいるとき、8 では変わらず、9 ちょうどで 0-7 に直る
    h.reset(-1);
    CHECK_EQ(h.decode(0), 8);
    CHECK_EQ(h.decode(8), 7);
    CHECK_EQ(h.base(), 1);
    CHECK_EQ(h.decode(9), 8);
    CHECK_EQ(h.base(), 0);
    h.reset(-1); // まだ決まっていないときに 9 が来ても 0-7
    CHECK_EQ(h.decode(9), 8);
    CHECK_EQ(h.base(), 0);
    h.reset(7); // 0 と 1 のほかは、決まっていないのと同じ
    CHECK_EQ(h.base(), (uint64_t)(int64_t)-1);
}

// キーボードの LED: 送れなかったら間を空けて送り直し、決まった回数でやめる。値が変わればすぐ送る
// LED の送り直し (pix68k の決めごと): 失敗したら 1 倍、2 倍、4 倍、8 倍、16 倍、16 倍 (間隔の単位は呼ぶ側が渡す) だけ
// 待って送り直し、送り直しは 6 回 (はじめの 1 回と合わせて 7 回) でやめる
void testLedSender() {
    printf("led sender\n");
    using platform::LedSender;
    CHECK_EQ(LedSender::MAX_TRIES, 7);
    LedSender l(10);
    int calls = 0, last = -1;
    bool ok = true;
    auto send = [&](int v) {
        calls++;
        last = v;
        return ok;
    };
    // 送れた値は、もう送らない
    CHECK_EQ(l.update(1, 0, send), LedSender::SENT);
    CHECK_EQ(l.update(1, 1000, send), LedSender::IDLE);
    CHECK_EQ(calls, 1);
    CHECK_EQ(last, 1);
    // 失敗したら、決まった時間のちょうどそのときから送り直す
    ok = false;
    uint64_t t = 2000;
    CHECK_EQ(l.update(2, t, send), LedSender::FAILED);
    CHECK_EQ(l.tries(), 1);
    const int wait[] = {10, 20, 40, 80, 160, 160};
    for (int i = 0; i < 6; i++) {
        t += (uint64_t)wait[i];
        CHECK_EQ(l.update(2, t - 1, send), LedSender::IDLE);
        CHECK_EQ(calls, 2 + i);
        CHECK_EQ(l.update(2, t, send), LedSender::FAILED);
        CHECK_EQ(calls, 3 + i);
        CHECK_EQ(l.tries(), 2 + i);
    }
    // やめたあとは、いくら待っても送らない
    for (int i = 0; i < 20; i++) CHECK_EQ(l.update(2, t += 1000000, send), LedSender::IDLE);
    CHECK_EQ(calls, 8);
    CHECK_EQ(l.tries(), LedSender::MAX_TRIES);
    // 値が変わったら、すぐに送り、回数と間隔も最初に戻る
    CHECK_EQ(l.update(3, t, send), LedSender::FAILED);
    CHECK_EQ(l.tries(), 1);
    CHECK_EQ(l.update(3, t + 9, send), LedSender::IDLE);
    CHECK_EQ(l.update(3, t + 10, send), LedSender::FAILED);
    CHECK_EQ(l.update(5, t + 11, send), LedSender::FAILED); // 待っている間に変わったときも同じ
    CHECK_EQ(l.update(5, t + 20, send), LedSender::IDLE);
    CHECK_EQ(l.update(5, t + 21, send), LedSender::FAILED);
    ok = true;
    CHECK_EQ(l.update(0, t + 21, send), LedSender::SENT);
    CHECK_EQ(l.tries(), 0);
    // 0 を送れた → 1 をあきらめた → 0 に戻した (送ってある値なので送らない) → 1 に変えた: 1 をまた送る
    ok = false;
    for (int i = 0; i < 100; i++) l.update(1, t += 1000000, send);
    CHECK_EQ(l.update(0, t, send), LedSender::IDLE);
    ok = true;
    CHECK_EQ(l.update(1, t, send), LedSender::SENT);
    // reset() のあとは、同じ値でもまた送る
    l.reset();
    CHECK_EQ(l.update(1, t, send), LedSender::SENT);
    // 時刻が uint64_t の上限に近くても、送り直しの時刻の計算であふれない
    ok = false;
    LedSender late(10);
    CHECK_EQ(late.update(1, UINT64_MAX - 5, send), LedSender::FAILED);
    CHECK_EQ(late.update(1, UINT64_MAX, send), LedSender::IDLE);
}

// 溜めた移動量は int の範囲で飽和する (pix68k の決めごと)
void testMouseTrackerHuge() {
    printf("mouse tracker: huge moves\n");
    platform::MouseTracker t(INT_MAX);
    long long x = 0, y = 0;
    bool full = true;
    auto emit = [&](int dx, int dy, uint8_t) {
        if (full) return false;
        x += dx;
        y += dy;
        return true;
    };
    for (int i = 0; i < 3; i++) t.report(INT_MAX, INT_MIN, 0, emit);
    t.report(-5, 7, 0, emit); // 飽和したあとも、逆向きの動きはそのまま足す
    full = false;
    CHECK_EQ(t.flush(emit), true);
    CHECK_EQ(x == (long long)INT_MAX - 5, true);
    CHECK_EQ(y == (long long)INT_MIN + 7, true);
}

void testGamePad() {
    printf("gamepad mapping\n");
    platform::GamePadInput in;
    CHECK_EQ(platform::joystickBits(in), 0);
    // 配置の分かるゲームパッド: 十字キーと A / B
    in.known = true;
    in.buttons = (1u << 15) | (1u << 9);
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_UP | InputSink::JOY_A);
    in.buttons = (1u << 16) | (1u << 17) | (1u << 8);
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_RIGHT | InputSink::JOY_DOWN | InputSink::JOY_B);
    in.buttons = (1u << 18) | (1u << 10) | (1u << 7); // 左、X (B の連射)、Y (A の連射)
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_LEFT | InputSink::JOY_A | InputSink::JOY_B);
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_A | InputSink::JOY_B);
    // 上のボタン (Y、△) はトリガ A の連射、左のボタン (X、□) はトリガ B の連射
    in.buttons = 1u << 7;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_A);
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_A);
    in.buttons = 1u << 10;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_B);
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_B);
    // 同じトリガのふつうのボタンも押していれば、連射にしない (ソニーは ○ が A、× が B)
    in.buttons = (1u << 7) | (1u << 9) | (1u << 10);
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_B);
    in.sony = true;
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_A);
    in.buttons = (1u << 7) | (1u << 8);
    CHECK_EQ(platform::joystickTurboBits(in), 0);
    in.sony = false;
    in.buttons = 1u << 9;
    CHECK_EQ(platform::joystickTurboBits(in), 0);
    // 連射 (TurboPhase): 押したフレームから 2 フレーム押して 2 フレーム離す。ボタンごとに数える
    {
        platform::TurboPhase ph;
        CHECK_EQ(ph.on(0, 5), 0);
        const int want[8] = {1, 1, 0, 0, 1, 1, 0, 0};
        for (unsigned long f = 0; f < 8; f++) CHECK_EQ(ph.on(1, 7 + f), want[f]); // フレームの番号によらず「押す」から
        CHECK_EQ(ph.on(0, 15), 0);
        CHECK_EQ(ph.on(1, 18), 1); // 押し直すと、また「押す」から
        CHECK_EQ(ph.on(1, 19), 1);
        CHECK_EQ(ph.on(1, 20), 0);
        // 連射のボタンを足しても、先に押していたボタンはずれない (足したほうは「押す」から)
        CHECK_EQ(ph.on(1 | 0x8000, 21), 0x8000);
        CHECK_EQ(ph.on(1 | 0x8000, 22), 1 | 0x8000);
        CHECK_EQ(ph.on(1 | 0x8000, 23), 1);
        CHECK_EQ(ph.on(1 | 0x8000, 24), 0);
        CHECK_EQ(ph.on(0x8000, 25), 0x8000);
        // 呼ぶ間に離して押し直したボタン (again) は、「押す」から始め直す
        platform::TurboPhase q;
        CHECK_EQ(q.on(1, 0), 1);
        CHECK_EQ(q.on(1, 1), 1);
        CHECK_EQ(q.on(1, 2), 0);
        CHECK_EQ(q.on(1, 3, 1), 1);
        CHECK_EQ(q.on(1, 4), 1);
        CHECK_EQ(q.on(1, 5), 0);
    }
    // 任天堂の並び (上が X = bit10、左が Y = bit7) は、位置に合わせて入れ替える
    CHECK_EQ(platform::padButtonsByPosition((1u << 10) | (1u << 9), true), (1u << 7) | (1u << 9));
    CHECK_EQ(platform::padButtonsByPosition(1u << 7, true), 1u << 10);
    CHECK_EQ(platform::padButtonsByPosition((1u << 7) | (1u << 10), true), (1u << 7) | (1u << 10));
    CHECK_EQ(platform::padButtonsByPosition((1u << 10) | (1u << 9), false), (1u << 10) | (1u << 9));
    in.buttons = platform::padButtonsByPosition(1u << 10, true); // Switch の X (上) はトリガ A の連射
    CHECK_EQ(platform::joystickTurboBits(in), InputSink::JOY_A);
    // 配置が分からないゲームパッドに連射はない
    in.known = false;
    in.buttons = 0xffff;
    CHECK_EQ(platform::joystickTurboBits(in), 0);
    in.known = true;
    // 配置が分からない: ボタン 1、2
    in.known = false;
    in.buttons = 3;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_A | InputSink::JOY_B);
    in.buttons = 0;
    // ハット
    in.nhats = 1;
    in.hat = 3;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_RIGHT | InputSink::JOY_DOWN);
    in.hat = 6;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_LEFT);
    in.hat = 8; // 離している
    CHECK_EQ(platform::joystickBits(in), 0);
    in.hat = 15;
    CHECK_EQ(platform::joystickBits(in), 0);
    // アナログ軸 (0..255): 真ん中の近くは遊び
    in.naxes = 2;
    in.value[0] = 128;
    in.value[1] = 128;
    CHECK_EQ(platform::joystickBits(in), 0);
    in.value[0] = 100; // 遊びの中
    CHECK_EQ(platform::joystickBits(in), 0);
    in.value[0] = 20;
    in.value[1] = 250;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_LEFT | InputSink::JOY_DOWN);
    // 符号付きの軸 (-32768..32767)
    in.minimum[0] = in.minimum[1] = -32768;
    in.maximum[0] = in.maximum[1] = 32767;
    in.value[0] = 30000;
    in.value[1] = -30000;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_RIGHT | InputSink::JOY_UP);
    in.value[0] = 5000;
    in.value[1] = -5000;
    CHECK_EQ(platform::joystickBits(in), 0);
    // int の端までの軸 (差を int で計算するとあふれる)
    in.minimum[0] = in.minimum[1] = INT_MIN;
    in.maximum[0] = in.maximum[1] = INT_MAX;
    in.value[0] = INT_MAX;
    in.value[1] = INT_MIN;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_RIGHT | InputSink::JOY_UP);
    in.value[0] = INT_MIN;
    in.value[1] = INT_MAX;
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_LEFT | InputSink::JOY_DOWN);
    in.value[0] = 0;
    in.value[1] = -1;
    CHECK_EQ(platform::joystickBits(in), 0);
}

// 呼ぶたびに dt ミリ秒 (既定は、ステートの保存になる長さより長い) 進む時計で動かす
struct Combo {
    platform::PadResetCombo c;
    uint64_t now = 1000;
    platform::PadResetCombo::Result update(bool known, unsigned buttons, unsigned dt = 200) {
        now += dt;
        return c.update(known, buttons, now);
    }
    void reset() { c.reset(); }
};
struct Pair {
    platform::PadPairInput p;
    uint64_t now = 1000;
    platform::PadPairInput::Result update(const platform::PadPairInput::Pad pads[2], bool menuOpen) {
        now += 200;
        return p.update(pads, menuOpen, now);
    }
    void reset(int i) { p.reset(i); }
    bool holds(uint8_t u) const { return p.holds(u); }
};

// 先に押したほうと、30 ms 以上離れているかで決める。はっきりしなければ、どちらもしない (#788)
void testPadComboOrder() {
    printf("gamepad Start and Select order\n");
    typedef platform::PadResetCombo C;
    const unsigned START = 1u << 14, SELECT = 1u << 11, A = 1u << 9;
    CHECK_EQ(C::CLEAR_MS, 30u);
    char text[96];
    auto log = [&](const Combo& c, C::Result r) {
        platform::MenuText t(text, sizeof text);
        c.c.describe(r, t);
        return text;
    };
    for (int selectFirst = 0; selectFirst < 2; selectFirst++) {
        const unsigned first = selectFirst ? SELECT : START;
        const C::Result want = selectFirst ? C::SAVE : C::RESET;
        for (unsigned ms : {0u, 1u, 16u, 29u, 30u, 31u, 60u, 149u, 5000u}) {
            Combo c;
            c.update(true, 0);
            CHECK_EQ(c.update(true, first), C::NONE);
            CHECK_EQ(c.update(true, SELECT | START, ms), ms < 30 ? C::UNCLEAR : want);
            // どの判定でも、両方を離すまで次は受けない (片方を離して押し直しても)
            CHECK_EQ(c.update(true, SELECT | START, 1000), C::NONE);
            CHECK_EQ(c.update(true, SELECT, 1000), C::NONE);
            CHECK_EQ(c.update(true, SELECT | START, 1000), C::NONE);
            CHECK_EQ(c.update(true, START, 1000), C::NONE);
            CHECK_EQ(c.update(true, SELECT | START, 1000), C::NONE);
            c.update(true, 0);
            c.update(true, SELECT);
            CHECK_EQ(c.update(true, SELECT | START), C::SAVE);
        }
        // 毎回レポートを送るゲームパッドでも、押し始めから数える (ほかのボタンが変わっても)
        for (int n : {7, 8}) {
            Combo c;
            c.update(true, 0);
            c.update(true, first);
            for (int i = 1; i < n; i++) CHECK_EQ(c.update(true, first | (i & 1 ? A : 0), 4), C::NONE);
            CHECK_EQ(c.update(true, SELECT | START, 4), n < 8 ? C::UNCLEAR : want);
        }
        // 離して押し直せば、数え直す
        Combo c;
        c.update(true, 0);
        c.update(true, first);
        c.update(true, 0, 1000);
        c.update(true, first, 10);
        CHECK_EQ(c.update(true, SELECT | START, 20), C::UNCLEAR);
    }
    // 同じレポート
    Combo c;
    c.update(true, 0);
    CHECK_EQ(c.update(true, SELECT | START), C::UNCLEAR);
    CHECK_EQ(strcmp(log(c, C::UNCLEAR), "Start and Select in the same report: order unclear, ignored"), 0);
    // 片方からもう片方に、離さずに移った: あとのほうから数える
    c.update(true, 0);
    c.update(true, SELECT, 100);
    c.update(true, START, 100);
    CHECK_EQ(c.update(true, SELECT | START, 45), C::RESET);
    CHECK_EQ(strcmp(log(c, C::RESET), "Start first, Select 45 ms later: reset"), 0);
    c.update(true, 0);
    c.update(true, SELECT);
    CHECK_EQ(c.update(true, SELECT | START, 72), C::SAVE);
    CHECK_EQ(strcmp(log(c, C::SAVE), "Select first, Start 72 ms later: save"), 0);
    c.update(true, 0);
    c.update(true, SELECT);
    CHECK_EQ(c.update(true, SELECT | START, 12), C::UNCLEAR);
    CHECK_EQ(strcmp(log(c, C::UNCLEAR), "Select first, Start 12 ms later: order unclear, ignored"), 0);
}

// 1 台が保存、もう 1 台がリセット: どちらが先でも、リセットは捨てない (ベアメタル版の割り込みの判定)
void testPadSaveAndReset() {
    printf("gamepad save and reset from two pads\n");
    typedef platform::PadResetCombo C;
    const unsigned START = 1u << 14, SELECT = 1u << 11;
    for (int resetFirst = 0; resetFirst < 2; resetFirst++) {
        Combo a, b;
        a.update(true, 0), b.update(true, 0);
        a.update(true, SELECT), b.update(true, START);
        bool saving = false, reset = false;
        for (int step = 0; step < 2; step++) {
            if (step == resetFirst) {
                if (a.update(true, SELECT | START) == C::SAVE) saving = true; // 受け付けてから終わるまで、入力はメニュー側 (InputToMenu())
            } else {
                reset |= platform::padResetAccepted(b.update(true, START | SELECT), true, saving, saving);
            }
        }
        CHECK_EQ(saving && reset, true);
    }
    CHECK_EQ(platform::padResetAccepted(C::RESET, true, true, false), false); // メニューを開いている
    CHECK_EQ(platform::padResetAccepted(C::RESET, false, false, false), false);
    CHECK_EQ(platform::padResetAccepted(C::SAVE, true, false, false), false);
    CHECK_EQ(platform::padResetAccepted(C::NONE, true, false, true), false);
}

// 主ループの 1 回 (保存の処理 → リセットの取り出し) のどこに割り込みが入っても、リセットは捨てず、保存だけにもしない
// (ベアメタル版の ServicePadSave() と takePadReset() の順番)
void testPadRequestRaces() {
    printf("gamepad save and reset requests, interrupts between steps\n");
    typedef platform::PadResetCombo C;
    for (int saveAt = 0; saveAt < 6; saveAt++)
        for (int resetAt = 0; resetAt < 6; resetAt++)
            for (int resetFirst = 0; resetFirst < 2; resetFirst++) {
                bool saving = false, requested = false;
                int saves = 0, resets = 0, point = 0, savesAfterReset = 0;
                auto irq = [&]() { // ここで割り込みが入る
                    for (int i = 0; i < 2; i++) {
                        if (i == resetFirst && point == saveAt) saving = true;
                        if (i != resetFirst && point == resetAt) requested |= platform::padResetAccepted(C::RESET, true, saving, saving);
                    }
                    point++;
                };
                for (int loop = 0; loop < 4; loop++) {
                    irq();
                    if (saving) { // ServicePadSave()
                        const bool reset = requested;
                        irq();
                        // リセットの直後は、3 秒の保護 (padSaveReady()) で保存しない
                        if (!reset && !requested && resets == 0) saves++;
                        else if (!reset && !requested) savesAfterReset++;
                        saving = false;
                    }
                    irq();
                    if (platform::takePadReset(requested, saving, saving)) resets++;
                }
                CHECK_EQ(resets, 1);
                CHECK_EQ(requested || saving, false);
                // 同じ所で両方が入ったら、リセットだけ
                if (saveAt == resetAt) CHECK_EQ(saves, 0);
                CHECK_EQ(saves + savesAfterReset <= 1, true);
            }
    // メニューを開いている間などのリセットは捨てる
    bool requested = true;
    CHECK_EQ(platform::takePadReset(requested, false, true), false);
    CHECK_EQ(requested, false);
    // 保存の受付中は残す
    requested = true;
    CHECK_EQ(platform::takePadReset(requested, true, true), false);
    CHECK_EQ(requested, true);
}

void testPadResetCombo() {
    printf("gamepad Start and Select\n");
    typedef platform::PadResetCombo C;
    const unsigned START = 1u << 14, SELECT = 1u << 11, PLUS = 1u << 19, MINUS = 1u << 20, A = 1u << 9;
    Combo c;
    CHECK_EQ(c.update(true, 0), C::NONE);
    // 片方だけでは何もしない
    CHECK_EQ(c.update(true, START), C::NONE);
    CHECK_EQ(c.update(true, 0), C::NONE);
    CHECK_EQ(c.update(true, SELECT | A), C::NONE);
    // Select を押しながら Start: 保存。そろったときに 1 回
    CHECK_EQ(c.update(true, SELECT | START), C::SAVE);
    // 押しっぱなしでは 2 回目はない (ほかのボタンを押しても)
    CHECK_EQ(c.update(true, SELECT | START), C::NONE);
    CHECK_EQ(c.update(true, SELECT | START | A), C::NONE);
    // 片方を離して押し直しても、両方を離すまでは受けない (保存のあとにリセットもしない)
    CHECK_EQ(c.update(true, SELECT), C::NONE);
    CHECK_EQ(c.update(true, SELECT | START), C::NONE);
    CHECK_EQ(c.update(true, START), C::NONE);
    CHECK_EQ(c.update(true, SELECT | START), C::NONE);
    // 両方を離せば、次を受ける。同じレポートで両方が立ったら、どちらもしない
    CHECK_EQ(c.update(true, A), C::NONE);
    CHECK_EQ(c.update(true, SELECT | START), C::UNCLEAR);
    CHECK_EQ(c.update(true, SELECT | START), C::NONE);
    CHECK_EQ(c.update(true, 0), C::NONE);
    // Start を押しながら Select: リセット。そのあと保存はしない
    CHECK_EQ(c.update(true, START), C::NONE);
    CHECK_EQ(c.update(true, START), C::NONE);
    CHECK_EQ(c.update(true, START | SELECT), C::RESET);
    CHECK_EQ(c.update(true, SELECT), C::NONE);
    CHECK_EQ(c.update(true, START | SELECT), C::NONE);
    CHECK_EQ(c.update(true, 0), C::NONE);
    // Select を離してから Start、そのあと Select: リセット
    CHECK_EQ(c.update(true, SELECT), C::NONE);
    CHECK_EQ(c.update(true, START), C::NONE);
    CHECK_EQ(c.update(true, START | SELECT), C::RESET);
    CHECK_EQ(c.update(true, 0), C::NONE);
    CHECK_EQ(c.update(true, SELECT), C::NONE);
    CHECK_EQ(c.update(true, 0), C::NONE);
    CHECK_EQ(c.update(true, START | SELECT), C::UNCLEAR);
    CHECK_EQ(c.update(true, 0), C::NONE);
    // Switch Pro コントローラの + と -
    CHECK_EQ(c.update(true, PLUS | MINUS), C::UNCLEAR);
    CHECK_EQ(c.update(true, 0), C::NONE);
    CHECK_EQ(c.update(true, MINUS), C::NONE);
    CHECK_EQ(c.update(true, PLUS | MINUS), C::SAVE);
    CHECK_EQ(c.update(true, 0), C::NONE);
    CHECK_EQ(c.update(true, PLUS), C::NONE);
    CHECK_EQ(c.update(true, PLUS | MINUS), C::RESET);
    CHECK_EQ(c.update(true, 0), C::NONE);
    // 配置の分からないゲームパッドでは何もしない
    CHECK_EQ(c.update(false, SELECT), C::NONE);
    CHECK_EQ(c.update(false, SELECT | START), C::NONE);
    CHECK_EQ(c.update(false, 0xffffffffu), C::NONE);
    // ゲームパッドごとに別に見る: 1 台目の Start と 2 台目の Select では何もしない
    Combo pads[2];
    CHECK_EQ(pads[0].update(true, START), C::NONE);
    CHECK_EQ(pads[1].update(true, SELECT), C::NONE);
    // 両方か片方を押したままつないだ: 両方を離して押し直したら受ける
    Combo d;
    CHECK_EQ(d.update(true, SELECT | START), C::NONE);
    CHECK_EQ(d.update(true, SELECT), C::NONE);
    CHECK_EQ(d.update(true, SELECT | START), C::NONE);
    CHECK_EQ(d.update(true, 0), C::NONE);
    CHECK_EQ(d.update(true, SELECT | START), C::UNCLEAR);
    // reset() (つなぎ直した) のあとも同じ
    CHECK_EQ(d.update(true, 0), C::NONE);
    CHECK_EQ(d.update(true, SELECT), C::NONE);
    d.reset();
    CHECK_EQ(d.update(true, SELECT | START), C::NONE);
    CHECK_EQ(d.update(true, 0), C::NONE);
    CHECK_EQ(d.update(true, SELECT | START), C::UNCLEAR);
}

void testPadMenuInput() {
    printf("gamepad settings menu\n");
    namespace mk = platform::menu_key;
    // joy_menu_ok=cross: ○ の決定は戻るに、× の戻るは決定になる。△ と □ の分 (○ と × を押していない) は変わらない
    CHECK_EQ(platform::padMenuKeyCrossOk(mk::ENTER, true, false), mk::ESC);
    CHECK_EQ(platform::padMenuKeyCrossOk(mk::ESC, false, true), mk::ENTER);
    CHECK_EQ(platform::padMenuKeyCrossOk(mk::ENTER, false, false), mk::ENTER);
    CHECK_EQ(platform::padMenuKeyCrossOk(mk::ESC, false, false), mk::ESC);
    CHECK_EQ(platform::padMenuKeyCrossOk(mk::UP, true, true), mk::UP);
    typedef platform::PadMenuInput P;
    const unsigned HOME = 1u << 0, SELECT = 1u << 11, MINUS = 1u << 20;
    const uint8_t U = InputSink::JOY_UP, D = InputSink::JOY_DOWN, R = InputSink::JOY_RIGHT, A = InputSink::JOY_A,
                  B = InputSink::JOY_B;
    uint8_t out = 0, ev[P::MAX_EVENTS];
    int n = 0;
    P p;
    p.reset();
    // つないだあと最初のレポートで Home を押していれば開く (変わったときだけ送るゲームパッド)
    CHECK_EQ(p.update(true, HOME, 0, false, out, ev, n), P::OPEN);
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(p.update(true, HOME, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(ev[0], mk::SCROLL_LOCK);
    p.closed();
    CHECK_EQ(p.update(true, 0, U | A, false, out, ev, n), P::PASS);
    CHECK_EQ(out, U | A); // ふだんは X68000 に送る
    CHECK_EQ(p.update(true, HOME, U | A, false, out, ev, n), P::OPEN);
    // 開いている間: 新しく押した方向とボタンをメニューのキーにする (押していた上と A は出さない)
    CHECK_EQ(p.update(true, HOME, U | A, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    CHECK_EQ(out, 0);
    CHECK_EQ(p.update(true, 0, D, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::DOWN);
    CHECK_EQ(p.holds(mk::DOWN), 1); // 押し続けたら繰り返す
    CHECK_EQ(p.holds(mk::UP), 0);
    CHECK_EQ(p.update(true, 0, D | R | A | B, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 3);
    CHECK_EQ(ev[0], mk::RIGHT);
    CHECK_EQ(ev[1], mk::ENTER);
    CHECK_EQ(ev[2], mk::ESC);
    // Select を押しながら上: 閉じる (Scroll Lock)。上は ↑ として渡さない
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(p.update(true, SELECT, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    CHECK_EQ(p.update(true, SELECT, U | A, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::SCROLL_LOCK);
    // 閉じたときに押していた上と A は、離すまで X68000 に送らない
    p.closed();
    CHECK_EQ(p.update(true, SELECT, U | A | B, false, out, ev, n), P::PASS);
    CHECK_EQ(out, B);
    CHECK_EQ(p.update(true, 0, A | B, false, out, ev, n), P::PASS);
    CHECK_EQ(out, B);
    CHECK_EQ(p.update(true, 0, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(p.update(true, 0, U | A, false, out, ev, n), P::PASS);
    CHECK_EQ(out, U | A);
    // 上を押してから Select (Switch Pro の -) を押しても開く
    CHECK_EQ(p.update(true, MINUS, U, false, out, ev, n), P::OPEN);
    CHECK_EQ(p.update(true, MINUS, U, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    // Home で閉じる
    CHECK_EQ(p.update(true, HOME, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::SCROLL_LOCK);
    p.closed();
    // 押したままの Home では開き直さない
    CHECK_EQ(p.update(true, HOME, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(p.update(true, 0, 0, false, out, ev, n), P::PASS);
    // 配置の分からないゲームパッドでは開かないが、開いているメニューの中では操作できる
    P q;
    q.reset();
    CHECK_EQ(q.update(false, 0, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(q.update(false, HOME | SELECT, U, false, out, ev, n), P::PASS);
    CHECK_EQ(out, U);
    CHECK_EQ(q.update(false, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(q.update(false, 1, A, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::ENTER);
    // L1 / R1 はページ送り (#651)。押し続けたら繰り返す。配置の分からないゲームパッドと、メニューの外では使わない
    const unsigned L1 = 1u << 5, R1 = 1u << 6;
    P l;
    l.reset();
    CHECK_EQ(l.update(true, L1, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(l.update(true, L1, 0, true, out, ev, n), P::MENU); // 開く前から押していた
    CHECK_EQ(n, 0);
    CHECK_EQ(l.holds(mk::PAGE_UP), 0);
    CHECK_EQ(l.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(l.update(true, L1, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::PAGE_UP);
    CHECK_EQ(l.holds(mk::PAGE_UP), 1);
    CHECK_EQ(l.update(true, R1, U | D | R | A | B | InputSink::JOY_LEFT, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 7);
    CHECK_EQ(ev[6], mk::PAGE_DOWN);
    CHECK_EQ(l.holds(mk::PAGE_UP), 0);
    CHECK_EQ(l.holds(mk::PAGE_DOWN), 1);
    l.closed();
    CHECK_EQ(l.holds(mk::PAGE_DOWN), 0);
    CHECK_EQ(q.update(false, L1, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
}

void testPadMenuStart() {
    printf("gamepad Select + up with Start\n");
    typedef platform::PadMenuInput P;
    const unsigned SELECT = 1u << 11, START = 1u << 14;
    const uint8_t U = InputSink::JOY_UP;
    uint8_t out = 0, ev[P::MAX_EVENTS];
    int n = 0;
    P p;
    p.reset();
    Combo c;
    c.reset();
    CHECK_EQ(c.update(true, 0), 0);
    // 上と Start を押したまま Select を足す: リセットだけで、メニューは開かない
    CHECK_EQ(p.update(true, START, U, false, out, ev, n), P::PASS);
    CHECK_EQ(c.update(true, START), 0);
    CHECK_EQ(p.update(true, START | SELECT, U, false, out, ev, n), P::PASS);
    CHECK_EQ(c.update(true, START | SELECT), 1);
    // Start を先に離しても、Select と上を離して押し直すまでは開かない
    CHECK_EQ(p.update(true, SELECT, U, false, out, ev, n), P::PASS);
    CHECK_EQ(p.update(true, SELECT, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(p.update(true, SELECT, U, false, out, ev, n), P::OPEN);
    // メニューの中でも、Start を押しながらの Select + 上では閉じない
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(p.update(true, START | SELECT, U, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], platform::menu_key::UP);
}

// joy_menu_ok=cross (Pad::crossOk): 入れ替えるのはメニューのキーだけで、そのパッドの分だけ
void testPadPairCrossOk() {
    printf("joy_menu_ok=cross\n");
    namespace mk = platform::menu_key;
    typedef platform::PadPairInput PP;
    const uint8_t A = InputSink::JOY_A, B = InputSink::JOY_B; // ソニーのパッドは ○ が A、× が B
    for (int sony = 0; sony < 2; sony++) { // ソニーのパッドが 1 台目でも 2 台目でも
        const int other = 1 - sony;
        Pair pp;
        PP::Pad in[2];
        in[0].present = in[1].present = true;
        in[sony].crossOk = true;
        PP::Result r = pp.update(in, true);
        // × で決定
        in[sony].bits = B, in[sony].cross = true;
        r = pp.update(in, true);
        CHECK_EQ(r.nEvents, 1);
        CHECK_EQ(r.events[0], mk::ENTER);
        in[sony].bits = 0, in[sony].cross = false;
        r = pp.update(in, true);
        // △ は決定、□ は戻るのまま
        in[sony].bits = A;
        r = pp.update(in, true);
        CHECK_EQ(r.nEvents, 1);
        CHECK_EQ(r.events[0], mk::ENTER);
        in[sony].bits = B;
        r = pp.update(in, true);
        CHECK_EQ(r.nEvents, 1);
        CHECK_EQ(r.events[0], mk::ESC);
        in[sony].bits = 0;
        r = pp.update(in, true);
        // 2 台が同じ更新で操作: もう 1 台の決定と戻るは入れ替えない
        for (const uint8_t b : {A, B}) {
            in[sony].bits = A, in[sony].circle = true;
            in[other].bits = b, in[other].circle = b == A, in[other].cross = b == B;
            r = pp.update(in, true);
            CHECK_EQ(r.nEvents, 2);
            CHECK_EQ(r.events[sony], mk::ESC);
            CHECK_EQ(r.events[other], b == A ? mk::ENTER : mk::ESC);
            in[0].bits = in[1].bits = 0;
            in[0].circle = in[1].circle = in[0].cross = in[1].cross = false;
            r = pp.update(in, true);
        }
        // ○ (戻る) でメニューを閉じて押し続けても、離すまで X68000 に届かない。× (決定) で閉じたときも同じ
        for (const uint8_t b : {A, B}) {
            in[sony].bits = b, in[sony].circle = b == A, in[sony].cross = b == B;
            r = pp.update(in, true);
            CHECK_EQ(r.nEvents, 1);
            CHECK_EQ(r.events[0], b == A ? mk::ESC : mk::ENTER);
            CHECK_EQ(r.joy[sony], 0);
            for (int i = 0; i < 3; i++) {
                r = pp.update(in, false);
                CHECK_EQ(r.joy[0] | r.joy[1], 0);
            }
            in[sony].bits = 0, in[sony].circle = in[sony].cross = false;
            r = pp.update(in, false);
            CHECK_EQ(r.joy[sony], 0);
            // 押し直せば届く。ゲームのトリガは入れ替えない
            in[sony].bits = b, in[sony].circle = b == A, in[sony].cross = b == B;
            r = pp.update(in, false);
            CHECK_EQ(r.joy[sony], b);
            in[sony].bits = 0, in[sony].circle = in[sony].cross = false;
            r = pp.update(in, false);
            r = pp.update(in, true);
        }
    }
}

// 6 ボタンのコントローラーにしたポート (#822): ボタンは位置で決め、メニューを閉じたときに押していたものは離すまで送らない
void testSixButton() {
    printf("six button pad\n");
    namespace pb = platform::pad_bit;
    typedef InputSink S;
    auto six = [](unsigned buttons, bool eastA, bool sony = false) {
        platform::GamePadInput in;
        in.known = true;
        in.eastA = eastA;
        in.sony = sony;
        in.buttons = buttons;
        return platform::sixButtonBits(in);
    };
    // Xbox とソニーの並び: 下が A (×)、右が B (○)、左が X (□)、上が Y (△)
    for (bool sony : {false, true}) {
        CHECK_EQ(six(pb::B, false, sony), S::JOY_A);
        CHECK_EQ(six(pb::A, false, sony), S::JOY_B);
        CHECK_EQ(six(pb::Y, false, sony), S::JOY_X);
        CHECK_EQ(six(pb::X, false, sony), S::JOY_Y);
    }
    // 任天堂の並び (刻印のとおりになる)。X と Y は padButtonsByPosition() が位置に直したあと
    const unsigned raw[] = {pb::A, pb::B, pb::X, pb::Y, pb::LB, pb::RB, pb::PLUS, pb::MINUS};
    const uint16_t want[] = {S::JOY_A, S::JOY_B, S::JOY_X, S::JOY_Y, S::JOY_L, S::JOY_R, S::JOY_START, S::JOY_SELECT};
    for (int i = 0; i < 8; i++) CHECK_EQ(six(platform::padButtonsByPosition(raw[i], true), true), want[i]);
    CHECK_EQ(six(pb::START | pb::SELECT | pb::UP | pb::LEFT, false), S::JOY_START | S::JOY_SELECT | S::JOY_UP | S::JOY_LEFT);
    CHECK_EQ(six(pb::LT | pb::RT | pb::L3 | pb::R3, false), 0);
    // iBuffalo の表の並び
    const platform::PadLayout* l = platform::findPadLayout(0x0583, 0x2060);
    const uint16_t ib[] = {S::JOY_A, S::JOY_B, S::JOY_X, S::JOY_Y, S::JOY_L, S::JOY_R, S::JOY_SELECT, S::JOY_START};
    for (int i = 0; i < 8; i++)
        CHECK_EQ(six(platform::padButtonsByPosition(platform::standardPadButtons(l, 1u << i, 8), true), true), ib[i]);
    // 配置の分からないゲームパッドは、今までの 2 ボタン
    platform::GamePadInput un;
    un.buttons = 0xff;
    CHECK_EQ(platform::sixButtonBits(un), platform::joystickBits(un));

    typedef platform::PadMenuInput P;
    uint8_t out = 0, ev[P::MAX_EVENTS];
    int n = 0;
    uint16_t sixOut = 0;
    auto send = [&](P& p, unsigned buttons, uint8_t bits, uint16_t v, bool open) {
        return (int)p.update(true, buttons, bits, open, out, ev, n, &v, &sixOut);
    };
    P p;
    p.reset();
    CHECK_EQ(send(p, 0, 0, S::JOY_X | S::JOY_R, false), P::PASS);
    CHECK_EQ(sixOut, S::JOY_X | S::JOY_R);
    // Select を先に押して上: 開く。開いたレポートは送らない
    CHECK_EQ(send(p, pb::SELECT, 0, S::JOY_SELECT, false), P::PASS);
    CHECK_EQ(sixOut, S::JOY_SELECT);
    CHECK_EQ(send(p, pb::SELECT, S::JOY_UP, S::JOY_SELECT | S::JOY_UP, false), P::OPEN);
    CHECK_EQ(sixOut, 0);
    // 閉じたときに押していたものは、離すまで送らない
    CHECK_EQ(send(p, pb::SELECT, 0, S::JOY_SELECT | S::JOY_L, true), P::MENU);
    CHECK_EQ(sixOut, 0);
    p.closed();
    CHECK_EQ(send(p, pb::SELECT, 0, S::JOY_SELECT | S::JOY_L | S::JOY_Y, false), P::PASS);
    CHECK_EQ(sixOut, S::JOY_Y);
    send(p, 0, 0, 0, false);
    send(p, pb::SELECT, 0, S::JOY_SELECT | S::JOY_L, false);
    CHECK_EQ(sixOut, S::JOY_SELECT | S::JOY_L);
    // 上を押したまま (ジャンプの途中) Select を押しても開かない。ふつうのポートでは開く
    send(p, 0, S::JOY_UP, S::JOY_UP, false);
    CHECK_EQ(send(p, pb::SELECT, S::JOY_UP, S::JOY_UP | S::JOY_SELECT, false), P::PASS);
    CHECK_EQ(sixOut, S::JOY_UP | S::JOY_SELECT);
    // 同じレポートで Select と上を押しても開かない。押し続けても開かず、Select を押したまま上を押し直せば開く。ふつうのポートでは開く
    for (bool sixPort : {true, false}) {
        P q;
        q.reset();
        const uint16_t both = S::JOY_UP | S::JOY_SELECT;
        auto step = [&](unsigned b, uint8_t bits, uint16_t v) {
            return (int)q.update(true, b, bits, false, out, ev, n, sixPort ? &v : nullptr, &sixOut);
        };
        step(0, 0, 0);
        CHECK_EQ(step(pb::SELECT, S::JOY_UP, both), sixPort ? P::PASS : P::OPEN);
        if (!sixPort) continue;
        CHECK_EQ(sixOut, both);
        CHECK_EQ(step(pb::SELECT, S::JOY_UP, both), P::PASS);
        CHECK_EQ(step(pb::SELECT, 0, S::JOY_SELECT), P::PASS);
        CHECK_EQ(step(pb::SELECT, S::JOY_UP, both), P::OPEN);
    }
    P d;
    d.reset();
    d.update(true, 0, S::JOY_UP, false, out, ev, n);
    CHECK_EQ((int)d.update(true, pb::SELECT, S::JOY_UP, false, out, ev, n), P::OPEN);

    // 2 台を 1 回の更新で (ホスト版): 6 ボタンのポートだけ six を送る
    Pair pp;
    platform::PadPairInput::Pad in[2];
    in[0].present = in[1].present = true;
    pp.reset(0);
    pp.reset(1);
    for (auto& i : in) {
        i.bits = S::JOY_A;
        i.six = S::JOY_B | S::JOY_START;
    }
    in[0].sixPort = true;
    const platform::PadPairInput::Result r = pp.update(in, false);
    CHECK_EQ(r.joy[0], S::JOY_B | S::JOY_START);
    CHECK_EQ(r.joy[1], S::JOY_A);

    // Start と Select を両方押したら (リセット、保存、順番がはっきりしないとき)、それぞれ離すまで送らない。ほかのボタンは送る
    const uint16_t ST = S::JOY_START, SE = S::JOY_SELECT;
    const struct {
        unsigned first;
        uint16_t firstSix;
        int wait; // 200 ms ずつ
    } kCases[] = {{pb::START, ST, 1}, {pb::SELECT, SE, 1}, {0, 0, 0}};
    for (const auto& c : kCases) {
        Pair q;
        platform::PadPairInput::Pad pad[2];
        pad[0].present = pad[0].sixPort = true;
        auto go = [&](unsigned b, uint16_t v) {
            pad[0].buttons = b;
            pad[0].six = v;
            return q.update(pad, false).joy[0];
        };
        CHECK_EQ(go(0, 0), 0);
        if (c.wait) CHECK_EQ(go(c.first, c.firstSix), c.firstSix);
        CHECK_EQ(go(pb::START | pb::SELECT, ST | SE | S::JOY_X), S::JOY_X);
        CHECK_EQ(go(pb::START | pb::SELECT, ST | SE), 0);
        CHECK_EQ(go(pb::START, ST), 0);
        CHECK_EQ(go(0, 0), 0);
        CHECK_EQ(go(pb::START, ST), ST);
    }

    // 片方を押したまま、もう片方だけを離して押し直す: 押し直したほうは届き、押したままのほうは隠れたまま。2 回目のリセットや保存はない
    const struct {
        unsigned held, again;
        uint16_t heldSix, againSix;
    } kAgain[] = {{pb::START, pb::SELECT, ST, SE}, {pb::SELECT, pb::START, SE, ST}};
    for (const auto& c : kAgain) {
        Pair q;
        platform::PadPairInput::Pad pad[2];
        pad[0].present = pad[0].sixPort = true;
        auto go = [&](unsigned b, uint16_t v) {
            pad[0].buttons = b;
            pad[0].six = v;
            return q.update(pad, false);
        };
        go(0, 0);
        go(c.held, c.heldSix);
        platform::PadPairInput::Result x = go(c.held | c.again, ST | SE);
        CHECK_EQ(x.reset, c.held == pb::START);
        CHECK_EQ(x.save, c.held == pb::SELECT);
        CHECK_EQ(x.joy[0], 0);
        CHECK_EQ(go(c.held, c.heldSix).joy[0], 0);
        x = go(c.held | c.again, ST | SE);
        CHECK_EQ(x.reset || x.save || x.unclear, 0);
        CHECK_EQ(x.joy[0], c.againSix);
        go(0, 0);
        CHECK_EQ(go(c.held, c.heldSix).joy[0], c.heldSix);
    }

    // 短い押下 (buttons にはなく、six にだけある) が残っていても、判定にない Start + Select の同時押しは届かない。1 つだけなら届く
    const struct {
        unsigned buttons;
        uint16_t six, want;
    } kTaps[] = {{0, ST, ST}, {0, SE, SE}, {0, ST | SE, 0}, {pb::START, ST | SE, ST}, {pb::SELECT, ST | SE | S::JOY_X, SE | S::JOY_X}};
    for (const auto& c : kTaps) {
        Pair q;
        platform::PadPairInput::Pad pad[2];
        pad[0].present = pad[0].sixPort = true;
        q.update(pad, false);
        pad[0].buttons = c.buttons;
        pad[0].six = c.six;
        const platform::PadPairInput::Result x = q.update(pad, false);
        CHECK_EQ(x.combo[0], platform::PadResetCombo::NONE);
        CHECK_EQ(x.joy[0], c.want);
    }
}

// 6 ボタンのポートで、位置ごとに送るボタンを変える (joy1_map= / joy2_map=。#828)
void testSixMap() {
    printf("six button map\n");
    typedef InputSink S;
    platform::SixMap m;
    uint16_t turbo = 1;
    // 既定: 全部のビットがそのまま
    for (int v = 0; v < 0x1000; v++) {
        CHECK_EQ(m.apply((uint16_t)v, turbo), v);
        CHECK_EQ(turbo, 0);
    }
    // メガドライブ: 位置 (右 A、下 B、左 Y、上 X) → ポートのビット (MD の A は JOY_B、B は JOY_A、C は JOY_R、X は JOY_Y、Y は JOY_X、Z は JOY_L)
    CHECK_EQ(m.set(" right:b\tdown:c left:a  up:b* l:a r:c ", true), true);
    const uint16_t pos[] = {S::JOY_A, S::JOY_B, S::JOY_Y, S::JOY_X, S::JOY_L, S::JOY_R};
    const uint16_t want[] = {S::JOY_A, S::JOY_R, S::JOY_B, S::JOY_A, S::JOY_B, S::JOY_R};
    for (int i = 0; i < 6; i++) {
        CHECK_EQ(m.apply(pos[i], turbo), want[i]);
        CHECK_EQ(turbo, i == 3 ? S::JOY_A : 0);
    }
    // 方向と Start / Select はそのまま。同じボタンの 2 つの位置は OR で、ふつうの位置も押していれば連射にしない
    const uint16_t rest = S::JOY_UP | S::JOY_LEFT | S::JOY_START | S::JOY_SELECT;
    CHECK_EQ(m.apply(rest | S::JOY_X | S::JOY_B | S::JOY_R, turbo), rest | S::JOY_A | S::JOY_R);
    CHECK_EQ(turbo, S::JOY_A);
    CHECK_EQ(m.apply(S::JOY_X | S::JOY_A, turbo), S::JOY_A);
    CHECK_EQ(turbo, 0);
    // 書かない位置は元の並び。元の並びを書いても同じ
    CHECK_EQ(m.set("down:c", true), true);
    CHECK_EQ(m.apply(S::JOY_A | S::JOY_Y, turbo), S::JOY_A | S::JOY_Y);
    CHECK_EQ(m.apply(S::JOY_B, turbo), S::JOY_R);
    CHECK_EQ(m.set("right:b down:a left:x up:y l:z r:c", true), true);
    for (const uint16_t b : pos) CHECK_EQ(m.apply(b, turbo), b);
    CHECK_EQ(m.set("right:a down:b left:y up:x l:l r:r", false), true);
    for (const uint16_t b : pos) CHECK_EQ(m.apply(b, turbo), b);
    CHECK_EQ(m.set("l:r* r:l", false), true);
    CHECK_EQ(m.apply(S::JOY_L | S::JOY_R, turbo), S::JOY_R | S::JOY_L);
    CHECK_EQ(turbo, S::JOY_R);
    // コントローラーにないボタン、書き間違い: 行の全部を使わない
    CHECK_EQ(platform::SixMap::valid("right:a down:c"), true);
    CHECK_EQ(m.set("right:x down:c", false), false);
    for (const uint16_t b : pos) CHECK_EQ(m.apply(b, turbo), b);
    CHECK_EQ(m.set("right:a down:l", true), false);
    CHECK_EQ(m.set("right:a down", true), false);
    for (const uint16_t b : pos) CHECK_EQ(m.apply(b, turbo), b);
    CHECK_EQ(m.set("", true), true);
}

// 連射のボタンを、1 回の poll() の中で離して押し直した (ホスト版。いまの状態では、ずっと押していたように見える)
void testSixMapAgain() {
    printf("six button map: pressed again\n");
    typedef InputSink S;
    platform::SixMap m;
    CHECK_EQ(m.set("up:b* l:b* left:b r:c* down:a", true), true);
    const uint16_t up = S::JOY_X, l = S::JOY_L, left = S::JOY_Y, r = S::JOY_R, down = S::JOY_B;
    CHECK_EQ(m.again(up, 0), S::JOY_A);
    CHECK_EQ(m.again(0, up), 0);
    CHECK_EQ(m.again(r, up | S::JOY_UP), S::JOY_R); // 押し直したボタンだけ
    CHECK_EQ(m.again(l, up), 0);                    // 同じ B を、上で押している
    CHECK_EQ(m.again(up, left), 0);                 // ふつうの位置で押している
    CHECK_EQ(m.again(down, 0), 0);                  // ふつうのボタン

    // イベントの並びを与え、ホスト版の updateJoysticks() と同じ順で、イベントごとに TurboPhase まで通す。
    // 並びは 1 文字ずつ: 大文字が押した、小文字が離した (U 上、L、P 左、R)。フレーム 0 の前に first、フレーム 3 (「離す」の側)
    // の前に second が、それぞれ 1 回の poll() で届く。SDL の状態は、その poll() の最初のイベントからもう最後の状態
    const auto run = [&](const char* first, const char* second, uint16_t bit, const char* want) {
        platform::PadPressOrder order;
        platform::TurboPhase ph;
        uint16_t state = 0;
        const auto position = [&](char c) { return (uint16_t)(c == 'U' ? up : c == 'L' ? l : c == 'P' ? left : r); };
        const auto update = [&](unsigned long frame) {
            uint32_t pressed = 0, before = 0;
            order.take(pressed, before);
            uint16_t turbo = 0;
            const uint16_t v = m.apply(state, turbo);
            const uint16_t on = ph.on(turbo, frame, m.again((uint16_t)pressed, (uint16_t)before));
            return (uint16_t)((v & ~turbo) | on);
        };
        char got[9] = "";
        for (unsigned long f = 0; f < 8; f++) {
            const char* const events = f == 0 ? first : f == 3 ? second : "";
            for (const char* e = events; *e; e++) {
                if (*e >= 'a') state &= (uint16_t)~position((char)(*e - 'a' + 'A'));
                else state |= position(*e);
            }
            for (const char* e = events; *e; e++) {
                if (*e >= 'a') order.up(position((char)(*e - 'a' + 'A')));
                else order.down(position(*e));
                update(f);
            }
            got[f] = update(f) & bit ? '1' : '0';
        }
        if (strcmp(got, want) != 0) printf("  %s / %s: %s, want %s\n", first, second, got, want);
        CHECK_EQ(strcmp(got, want), 0);
    };
    const char* const kHeld = "11001100"; // 押し直していない
    const char* const kAgain = "11011001"; // フレーム 3 から始め直し、そのあとの poll() には残らない
    run("U", "", S::JOY_A, kHeld);
    run("U", "uU", S::JOY_A, kAgain);
    run("U", "uUL", S::JOY_A, kAgain); // 上を離して、上と L を押す (どちらが先でも)
    run("U", "uLU", S::JOY_A, kAgain);
    run("UL", "ulUL", S::JOY_A, kAgain);
    run("UL", "ulLU", S::JOY_A, kAgain);
    run("U", "uLlU", S::JOY_A, kAgain);
    run("UL", "uU", S::JOY_A, kHeld); // L をずっと押している
    run("U", "L", S::JOY_A, kHeld);
    run("U", "LuUl", S::JOY_A, kHeld); // 上か L のどちらかを、いつも押している
    run("UR", "rR", S::JOY_A, kHeld);  // ほかのボタンの押し直し
    run("UR", "rR", S::JOY_R, kAgain);
    run("UP", "uU", S::JOY_A, "11111111"); // ふつうの位置も押している

    // つないだときに押していたボタンは、押し始めにしない。離して押せば押し始め
    platform::PadPressOrder order;
    uint32_t pressed = 1, before = 1;
    order.reset(up);
    CHECK_EQ(order.take(pressed, before), false);
    order.down(l);
    CHECK_EQ(order.take(pressed, before), true);
    CHECK_EQ(pressed, l);
    CHECK_EQ(before, up);
    CHECK_EQ(order.take(pressed, before), false); // 1 回だけ
    CHECK_EQ(pressed | before, 0);
}

// ベアメタル版で、連射のボタンも含めてコア 1 に渡す 1 語
void testJoyWord() {
    printf("joystick word\n");
    typedef InputSink S;
    typedef platform::JoyWord W;
    const uint16_t buttons[] = {S::JOY_A, S::JOY_B, S::JOY_X, S::JOY_Y, S::JOY_L, S::JOY_R};
    const uint16_t rest = S::JOY_UP | S::JOY_RIGHT | S::JOY_START | S::JOY_SELECT;
    for (int port = 0; port < 2; port++)
        for (int set = 0; set < 64; set++) {
            uint16_t turbo = 0;
            for (int i = 0; i < 6; i++)
                if (set >> i & 1) turbo |= buttons[i];
            const uint32_t v = W::pack(port, (uint16_t)(rest | turbo), turbo);
            CHECK_EQ(v >> 28, 0); // イベントの種類と重ならない
            CHECK_EQ(W::port(v), port);
            CHECK_EQ(W::bits(v), rest | turbo);
            CHECK_EQ(W::turbo(v), turbo);
        }
    // 押していないボタンは連射にしない
    CHECK_EQ(W::turbo(W::pack(1, S::JOY_L, S::JOY_L | S::JOY_R)), S::JOY_L);
    // L / R を連射にした割り当てを通す
    platform::SixMap m;
    CHECK_EQ(m.set("l:l* r:r*", false), true);
    uint16_t turbo = 0;
    const uint16_t bits = m.apply(S::JOY_L | S::JOY_R | S::JOY_A, turbo);
    const uint32_t v = W::pack(0, bits, turbo);
    CHECK_EQ(W::bits(v), S::JOY_L | S::JOY_R | S::JOY_A);
    CHECK_EQ(W::turbo(v), S::JOY_L | S::JOY_R);
}

void testPadPairInput() {
    printf("two gamepads in one update\n");
    namespace mk = platform::menu_key;
    typedef platform::PadPairInput PP;
    const unsigned HOME = 1u << 0, SELECT = 1u << 11, START = 1u << 14;
    const uint8_t U = InputSink::JOY_UP, A = InputSink::JOY_A, B = InputSink::JOY_B;
    Pair pp;
    PP::Pad in[2];
    in[0].present = in[1].present = true;
    pp.reset(0);
    pp.reset(1);
    PP::Result r = pp.update(in, false);
    CHECK_EQ(r.reset || r.open, 0);
    // 1 台目の Home で開く
    in[0].buttons = HOME;
    r = pp.update(in, false);
    CHECK_EQ(r.open, 1);
    CHECK_EQ(r.reset, 0);
    CHECK_EQ(r.from, 0);
    in[0].buttons = 0;
    r = pp.update(in, true);
    // 2 台目の L1 を押したままでも、1 台目の A の案内は 1 台目に合わせる。2 台目を操作したら 2 台目
    in[1].buttons = 1u << 5; // L1
    r = pp.update(in, true);
    CHECK_EQ(r.nEvents, 1);
    CHECK_EQ(r.from, 1);
    in[0].bits = A;
    r = pp.update(in, true);
    CHECK_EQ(r.nEvents, 1);
    CHECK_EQ(r.from, 0);
    in[0].bits = 0;
    in[1].bits = B;
    r = pp.update(in, true);
    CHECK_EQ(r.nEvents, 1);
    CHECK_EQ(r.from, 1);
    in[1].bits = 0;
    in[1].buttons = 0;
    r = pp.update(in, true);
    // 同じ更新で、1 台目が閉じ (Home)、2 台目が Start + Select: リセットしない
    in[0].buttons = HOME;
    in[1].buttons = START | SELECT;
    r = pp.update(in, true);
    CHECK_EQ(r.reset, 0);
    CHECK_EQ(r.open, 0);
    CHECK_EQ(r.nEvents, 1);
    CHECK_EQ(r.events[0], mk::SCROLL_LOCK);
    // 閉じたあとも、押したままの Start + Select ではリセットしない (離して押し直せばする)
    r = pp.update(in, false);
    CHECK_EQ(r.reset, 0);
    CHECK_EQ(r.unclear, 0); // メニューを開いている間に押したものでは、案内も出さない
    in[0].buttons = in[1].buttons = 0;
    r = pp.update(in, false);
    // 同じ更新で両方が立てば、順番が分からないので何もしない (案内を出す)
    in[1].buttons = START | SELECT;
    r = pp.update(in, false);
    CHECK_EQ(r.reset || r.save || r.open, 0);
    CHECK_EQ(r.unclear, 1);
    CHECK_EQ(r.combo[0], platform::PadResetCombo::NONE);
    CHECK_EQ(r.combo[1], platform::PadResetCombo::UNCLEAR);
    r = pp.update(in, false);
    CHECK_EQ(r.unclear, 0);
    in[1].buttons = 0;
    r = pp.update(in, false);
    in[1].buttons = START;
    r = pp.update(in, false);
    in[1].buttons = START | SELECT;
    r = pp.update(in, false);
    CHECK_EQ(r.reset, 1);
    CHECK_EQ(r.unclear, 0);
    in[1].buttons = 0;
    r = pp.update(in, false);
    // メニューの中で押していた A は、閉じたあと離すまで送らない (キーボードで閉じたときも)
    r = pp.update(in, false);
    in[0].buttons = HOME;
    r = pp.update(in, false);
    CHECK_EQ(r.open, 1);
    in[0].buttons = 0;
    in[0].bits = A;
    in[1].bits = B;
    r = pp.update(in, true);
    CHECK_EQ(r.nEvents, 2);
    CHECK_EQ(r.events[0], mk::ENTER);
    CHECK_EQ(r.events[1], mk::ESC);
    CHECK_EQ(r.joy[0] | r.joy[1], 0);
    r = pp.update(in, false); // メニューが閉じた
    CHECK_EQ(r.joy[0] | r.joy[1], 0);
    in[0].bits = 0;
    in[1].bits = 0;
    r = pp.update(in, false);
    in[0].bits = A;
    r = pp.update(in, false);
    CHECK_EQ(r.joy[0], A);
    in[0].bits = 0;
    r = pp.update(in, false);
    // 同じ更新で、1 台目が Start + Select、2 台目が Home: リセットだけ
    in[0].buttons = START;
    r = pp.update(in, false);
    in[0].buttons = START | SELECT;
    in[1].buttons = HOME;
    r = pp.update(in, false);
    CHECK_EQ(r.reset, 1);
    CHECK_EQ(r.open, 0);
    in[0].buttons = in[1].buttons = 0;
    r = pp.update(in, false);
    // 上と Start を押したまま Select を足す: リセットだけ
    in[0].buttons = START;
    in[0].bits = U;
    r = pp.update(in, false);
    in[0].buttons = START | SELECT;
    r = pp.update(in, false);
    CHECK_EQ(r.reset, 1);
    CHECK_EQ(r.open, 0);
    CHECK_EQ(r.joy[0], U);
    in[0] = in[1] = PP::Pad();
    in[0].present = in[1].present = true;
    r = pp.update(in, false);
    // Select を押しながら Start: 保存だけ。2 台目が同時に Home を押しても、メニューは開かない
    in[0].buttons = SELECT;
    r = pp.update(in, false);
    CHECK_EQ(r.reset || r.save || r.open, 0);
    in[0].buttons = SELECT | START;
    in[0].bits = A;
    in[1].buttons = HOME;
    r = pp.update(in, false);
    CHECK_EQ(r.save, 1);
    CHECK_EQ(r.reset || r.open, 0);
    // 保存の間は、メニューを開いているのと同じに呼ぶ。終わったあと、押したままの A は一度離すまで送らず、保存も繰り返さない
    r = pp.update(in, true);
    CHECK_EQ(r.nEvents, 0);
    r = pp.update(in, false);
    CHECK_EQ(r.save || r.open, 0);
    CHECK_EQ(r.joy[0], 0);
    in[0].bits = 0;
    r = pp.update(in, false);
    in[0].bits = A;
    r = pp.update(in, false);
    CHECK_EQ(r.joy[0], A);
    in[0] = in[1] = PP::Pad();
    in[0].present = in[1].present = true;
    r = pp.update(in, false);
    // メニューを開いている間の Select → Start では保存せず、閉じたあとも押し直すまでしない
    in[0].buttons = SELECT;
    r = pp.update(in, true);
    in[0].buttons = SELECT | START;
    r = pp.update(in, true);
    CHECK_EQ(r.save || r.reset, 0);
    r = pp.update(in, false);
    CHECK_EQ(r.save || r.reset, 0);
    in[0].buttons = 0;
    r = pp.update(in, false);
    // メニューの中で押し始めた Start を持ったまま閉じ、Select を足しても、リセットしない (案内も出さない)。逆の順でも、保存しない
    for (const unsigned held : {START, SELECT}) {
        in[0].buttons = held;
        r = pp.update(in, true);
        r = pp.update(in, false);
        in[0].buttons = START | SELECT;
        r = pp.update(in, false);
        CHECK_EQ(r.reset || r.save || r.unclear, 0);
        in[0].buttons = held;
        r = pp.update(in, false);
        in[0].buttons = START | SELECT;
        r = pp.update(in, false);
        CHECK_EQ(r.reset || r.save || r.unclear, 0);
        in[0].buttons = 0; // 両方を離せば、また受ける
        r = pp.update(in, false);
        in[0].buttons = held;
        r = pp.update(in, false);
        in[0].buttons = START | SELECT;
        r = pp.update(in, false);
        CHECK_EQ(held == START ? r.reset : r.save, 1);
        in[0].buttons = 0;
        r = pp.update(in, false);
    }
    // 何も押さずに閉じたら、すぐ受ける (変わったときだけレポートを送るゲームパッドでは、離したレポートは来ない)
    {
        Combo c;
        c.update(true, 0);
        c.c.closed();
        c.update(true, SELECT);
        CHECK_EQ(c.update(true, SELECT | START), platform::PadResetCombo::SAVE);
    }
    // 1 台目が保存、2 台目がリセット: リセットだけ
    in[0].buttons = SELECT;
    in[1].buttons = START;
    r = pp.update(in, false);
    in[0].buttons = in[1].buttons = SELECT | START;
    r = pp.update(in, false);
    CHECK_EQ(r.reset, 1);
    CHECK_EQ(r.save, 0);
}

void testPadMenuHold() {
    printf("gamepad menu repeat and Select + up again\n");
    namespace mk = platform::menu_key;
    typedef platform::PadMenuInput P;
    const unsigned SELECT = 1u << 11;
    const uint8_t U = InputSink::JOY_UP, L = InputSink::JOY_LEFT, R = InputSink::JOY_RIGHT;
    uint8_t out = 0, ev[P::MAX_EVENTS];
    int n = 0;
    // メニューを開く前から押していた左は、繰り返さない (もう 1 台のパッドで押したままのとき)
    P p;
    p.reset();
    CHECK_EQ(p.update(true, 0, L, false, out, ev, n), P::PASS);
    CHECK_EQ(p.update(true, 0, L, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    CHECK_EQ(p.holds(mk::LEFT), 0);
    // メニューの中で押した右と上は繰り返す。離したらやめる
    CHECK_EQ(p.update(true, 0, L | R, true, out, ev, n), P::MENU);
    CHECK_EQ(p.holds(mk::RIGHT), 1);
    CHECK_EQ(p.holds(mk::LEFT), 0);
    CHECK_EQ(p.update(true, 0, U, true, out, ev, n), P::MENU);
    CHECK_EQ(p.holds(mk::UP), 1);
    CHECK_EQ(p.holds(mk::RIGHT), 0);
    // 左を離して押し直せば、繰り返す
    CHECK_EQ(p.update(true, 0, U | L, true, out, ev, n), P::MENU);
    CHECK_EQ(p.holds(mk::LEFT), 1);
    CHECK_EQ(p.holds(mk::UP), 1);
    // メニューの外では繰り返さない
    CHECK_EQ(p.update(true, 0, U | L, false, out, ev, n), P::PASS);
    CHECK_EQ(p.holds(mk::UP) || p.holds(mk::LEFT), 0);
    // メニューの中で押した右を押したまま、キーボードでメニューを閉じて開き直した (パッドの次のレポートより前): 右は繰り返さない
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(p.update(true, 0, R, true, out, ev, n), P::MENU);
    CHECK_EQ(p.holds(mk::RIGHT), 1);
    p.closed();
    CHECK_EQ(p.holds(mk::RIGHT), 0);
    // X68000 を動かす前 (メニューを開いていることにして呼ぶ) に押した方向も、forgetHeld() で繰り返さない
    CHECK_EQ(p.update(true, 0, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(p.update(true, 0, U, true, out, ev, n), P::MENU);
    p.forgetHeld();
    CHECK_EQ(p.holds(mk::UP), 0);
    // Select を押したまま上を押し直すと、閉じて開き直せる
    P q;
    q.reset();
    CHECK_EQ(q.update(true, SELECT, U, false, out, ev, n), P::OPEN);
    CHECK_EQ(q.update(true, SELECT, 0, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 0);
    CHECK_EQ(q.update(true, SELECT, U, true, out, ev, n), P::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::SCROLL_LOCK);
    q.closed();
    CHECK_EQ(q.update(true, SELECT, 0, false, out, ev, n), P::PASS);
    CHECK_EQ(q.update(true, SELECT, U, false, out, ev, n), P::OPEN);
}

void testPadLayout() {
    printf("gamepad layout by VID:PID\n");
    CHECK_EQ(platform::findPadLayout(0x0f0d, 0x0000) == nullptr, 1);
    CHECK_EQ(platform::findPadLayout(0x1234, 0x00c1) == nullptr, 1);
    const platform::PadLayout* h = platform::findPadLayout(0x0f0d, 0x00c1); // HORIPAD S
    CHECK_EQ(h != nullptr, 1);
    if (h == nullptr) return;
    // Y、B、A、X、L、R、ZL、ZR、-、+、左スティック、右スティック、Home、Capture
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 0), 1u << 7);  // Y
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 1), 1u << 8);  // B
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 2), 1u << 9);  // A
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 3), 1u << 10); // X
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 8), 1u << 20); // -
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 9), 1u << 19); // +
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 12), 1u << 0); // Home
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 13), 1u << 11); // Capture (Select)
    CHECK_EQ(platform::remapPadButtons(*h, 1u << 14), 0u);      // 表にないボタン
    // 並べ直したあとは、配置の分かるゲームパッドと同じ: A / X はトリガ A、B / Y はトリガ B
    platform::GamePadInput in;
    in.known = true;
    in.buttons = platform::remapPadButtons(*h, (1u << 2) | (1u << 1));
    CHECK_EQ(platform::joystickBits(in), InputSink::JOY_A | InputSink::JOY_B);
    // + と - でリセット、Home でメニュー
    Combo c;
    CHECK_EQ(c.update(true, 0), 0);
    CHECK_EQ(c.update(true, platform::remapPadButtons(*h, 1u << 9)), 0);
    CHECK_EQ(c.update(true, platform::remapPadButtons(*h, (1u << 8) | (1u << 9))), 1);
    platform::PadMenuInput m;
    uint8_t out = 0, ev[platform::PadMenuInput::MAX_EVENTS];
    int n = 0;
    CHECK_EQ(m.update(true, platform::remapPadButtons(*h, 1u << 12), 0, false, out, ev, n), platform::PadMenuInput::OPEN);

    // HORI の PCEngine PAD (0f0d:0138): II、I、SELECT、RUN がビット 1、2、8、9
    const platform::PadLayout* p = platform::findPadLayout(0x0f0d, 0x0138);
    CHECK_EQ(p != nullptr, 1);
    if (p == nullptr) return;
    CHECK_EQ(platform::remapPadButtons(*p, 1u << 1), 1u << 8);  // II (B)
    CHECK_EQ(platform::remapPadButtons(*p, 1u << 2), 1u << 9);  // I (A)
    CHECK_EQ(platform::remapPadButtons(*p, 1u << 8), 1u << 20); // SELECT (-)
    CHECK_EQ(platform::remapPadButtons(*p, 1u << 9), 1u << 19); // RUN (+)
    CHECK_EQ(platform::remapPadButtons(*p, (1u << 0) | (1u << 3) | (1u << 12)), 0u); // 使わないビット
    // USB の DualSense (#737): PS (13 番目のボタン) でメニューが開く。くわしくは sony_pad_test.cpp
    const platform::PadLayout* d = platform::findPadLayout(0x054c, 0x0ce6);
    CHECK_EQ(d != nullptr, 1);
    if (d != nullptr) {
        platform::PadMenuInput dm;
        CHECK_EQ(dm.update(true, platform::remapPadButtons(*d, 1u << 12), 0, false, out, ev, n), platform::PadMenuInput::OPEN);
    }
    // 十字キーはハット (ログの値: 上 0、右 2、下 4、左 6。離すと 15 で、HatDecoder が 8 に直す)
    platform::GamePadInput pi;
    pi.known = true;
    pi.nhats = 1;
    pi.hat = 0;
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_UP);
    pi.hat = 2;
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_RIGHT);
    pi.hat = 4;
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_DOWN);
    pi.hat = 6;
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_LEFT);
    // I はトリガ A、II はトリガ B (十字キーは離している)
    pi.hat = 8;
    pi.buttons = platform::remapPadButtons(*p, 1u << 2);
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_A);
    pi.buttons = platform::remapPadButtons(*p, 1u << 1);
    CHECK_EQ(platform::joystickBits(pi), InputSink::JOY_B);
    // RUN + SELECT でリセット、SELECT + 上でメニュー
    Combo c2;
    CHECK_EQ(c2.update(true, 0), 0);
    CHECK_EQ(c2.update(true, platform::remapPadButtons(*p, 1u << 9)), 0);
    CHECK_EQ(c2.update(true, platform::remapPadButtons(*p, (1u << 8) | (1u << 9))), 1);
    platform::PadMenuInput m2;
    CHECK_EQ(m2.update(true, platform::remapPadButtons(*p, 1u << 8), 0, false, out, ev, n), platform::PadMenuInput::PASS);
    CHECK_EQ(m2.update(true, platform::remapPadButtons(*p, 1u << 8), InputSink::JOY_UP, false, out, ev, n),
             platform::PadMenuInput::OPEN);
}

} // namespace

void testMouseButtonMask() {
    printf("MouseButtonMask\n");
    platform::MouseButtonMask m;
    CHECK_EQ((int)m.report(1, false), 1);
    // 左を押したまま開き、開いている間に右も押し、左を離し、右を押したまま閉じる
    m.report(1, true);
    m.report(3, true);
    m.report(2, true);
    m.closed();
    CHECK_EQ((int)m.report(2, false), 0); // 動かしただけのレポート。右は離すまで送らない
    CHECK_EQ((int)m.report(3, false), 1); // 新しく押した左は送る
    CHECK_EQ((int)m.report(1, false), 1);
    CHECK_EQ((int)m.report(3, false), 3); // 離して押し直した右は送る
    // 開いている間に離していれば、閉じたあとはすぐに送る
    m.report(0, true);
    m.closed();
    CHECK_EQ((int)m.report(2, false), 2);
    // 開いている間にレポートが来なくても、押したままなら隠す
    m.closed();
    CHECK_EQ((int)m.report(2, false), 0);
    m.reset();
    CHECK_EQ((int)m.report(2, false), 2);
    // 2 台で押したまま閉じ、右を押していたほうを外す: 残った左は離すまで送らない。右は次に押せば送る
    m.report(3, true);
    m.closed();
    CHECK_EQ((int)m.report(1, false), 0);
    CHECK_EQ((int)m.report(3, false), 2);
    CHECK_EQ((int)m.report(0, false), 0);
    CHECK_EQ((int)m.report(1, false), 1);
}

// ゲームパッドの方向とボタンを押したまま、キーボードで開いて閉じる (ミキサーはゲームパッドからは開かない)
void testPadHeldAcrossMixer() {
    printf("gamepad held while the mixer opens and closes\n");
    typedef InputSink S;
    platform::PadMenuInput pad;
    uint8_t out, ev[platform::PadMenuInput::MAX_EVENTS];
    int n;
    CHECK_EQ((int)pad.update(true, 0, S::JOY_LEFT | S::JOY_A, false, out, ev, n), (int)platform::PadMenuInput::PASS);
    CHECK_EQ((int)out, (int)(S::JOY_LEFT | S::JOY_A));
    // 開いている間: 前から押していたものは渡さず、新しく押した上だけを渡す
    CHECK_EQ((int)pad.update(true, 0, S::JOY_LEFT | S::JOY_A | S::JOY_UP, true, out, ev, n), (int)platform::PadMenuInput::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], platform::menu_key::UP);
    CHECK_EQ((int)out, 0);
    CHECK_EQ(pad.holds(platform::menu_key::LEFT), false);
    pad.closed();
    // 閉じたあと: 押したままのものは送らず、離して押し直せば送る
    pad.update(true, 0, S::JOY_LEFT | S::JOY_A | S::JOY_UP, false, out, ev, n);
    CHECK_EQ((int)out, 0);
    pad.update(true, 0, S::JOY_LEFT, false, out, ev, n);
    CHECK_EQ((int)out, 0);
    pad.update(true, 0, S::JOY_LEFT | S::JOY_A, false, out, ev, n);
    CHECK_EQ((int)out, (int)S::JOY_A);
    pad.update(true, 0, 0, false, out, ev, n);
    pad.update(true, 0, S::JOY_LEFT, false, out, ev, n);
    CHECK_EQ((int)out, (int)S::JOY_LEFT);
}

// 配置の分かるゲームパッド → サイバースティック (cyberStickFromPad()。#526)
static void testCyberStickFromPad() {
    printf("cyber stick from a known gamepad\n");
    using platform::CyberPadAxis;
    typedef platform::InputSink S;
    // DS4: 軸は 0 から 255、中央は 128 付近。左 X、左 Y、右 X、右 Y。右スティックがスティック、左スティックの上下がスロットル
    CyberPadAxis ax[4] = {{40, 0, 255}, {131, 0, 255}, {128, 0, 255}, {125, 0, 255}};
    S::AnalogStick st = platform::cyberStickFromPad(0, 4, ax);
    CHECK_EQ(st.ch[0], 0x80); // 中央の近くは $80 にそろえる
    CHECK_EQ(st.ch[1], 0x80);
    CHECK_EQ(st.ch[2], 0x80); // 左スティックの左右は使わない
    CHECK_EQ(st.ch[3], 0x80);
    CHECK_EQ(st.buttons, 0);
    ax[2].value = 0;   // 右スティックを左いっぱい
    ax[3].value = 255; // 下いっぱい
    ax[1].value = 0;   // 左スティックを上いっぱい: スロットルは速いほう ($FF)
    st = platform::cyberStickFromPad(0, 4, ax);
    CHECK_EQ(st.ch[1], 0x00);
    CHECK_EQ(st.ch[0], 0xff);
    CHECK_EQ(st.ch[2], 0xff);
    ax[1].value = 255; // 下いっぱい: 遅いほう
    CHECK_EQ(platform::cyberStickFromPad(0, 4, ax).ch[2], 0x01);
    ax[2].value = 64;
    ax[3].value = 192;
    ax[1].value = 128;
    st = platform::cyberStickFromPad(0, 4, ax);
    CHECK_EQ(st.ch[1], 0x45); // 遊び (振れ幅の 4%) の外を $00〜$7F に伸ばすので、半分より少し中央寄り
    CHECK_EQ(st.ch[0], 0xba);
    // SDL の軸 (-32768 から 32767)
    const CyberPadAxis sdl[4] = {{0, -32768, 32767}, {500, -32768, 32767}, {-32768, -32768, 32767}, {32767, -32768, 32767}};
    st = platform::cyberStickFromPad(0, 4, sdl);
    CHECK_EQ(st.ch[1], 0x00);
    CHECK_EQ(st.ch[0], 0xff);
    CHECK_EQ(st.ch[2], 0x80);
    // 範囲の外の値と、最小と最大が同じ軸
    const CyberPadAxis odd[4] = {{0, 0, 0}, {7, 7, 7}, {-5, 0, 255}, {300, 0, 255}};
    st = platform::cyberStickFromPad(0, 4, odd);
    CHECK_EQ(st.ch[1], 0x00);
    CHECK_EQ(st.ch[0], 0xff);
    CHECK_EQ(st.ch[2], 0x80);
    // 軸が 2 本だけならスティックは中央 (スロットルだけ動く)
    st = platform::cyberStickFromPad(0, 2, odd);
    CHECK_EQ(st.ch[0], 0x80);
    CHECK_EQ(st.ch[1], 0x80);
    // 中央の補正 (CyberCenter): 手を離したときの値がずれているスティック (右スティックの X が 95、Y が 130 など)。
    // 値が need 回続けて動かなければ、その値を中央として覚える
    {
        platform::CyberCenter cal(10);
        CyberPadAxis d[4] = {{128, 0, 255}, {126, 0, 255}, {95, 0, 255}, {130, 0, 255}};
        for (int k = 0; k < 9; k++) cal.apply(d, 4);
        CHECK_EQ(cal.learned(), 0); // まだ 9 回
        CHECK_EQ(cal.center(2), CyberPadAxis::NOMINAL);
        CHECK_EQ(platform::cyberStickFromPad(0, 4, d).ch[1] < 0x80, 1); // 覚えるまでは、ずれたまま
        cal.apply(d, 4);
        CHECK_EQ(cal.learned(), 1);
        CHECK_EQ(cal.center(2), 95);
        CHECK_EQ(cal.center(3), 130);
        S::AnalogStick c = platform::cyberStickFromPad(0, 4, d);
        CHECK_EQ(c.ch[0], 0x80);
        CHECK_EQ(c.ch[1], 0x80);
        CHECK_EQ(c.ch[2], 0x80);
        auto at = [&](int v) {
            d[2].value = v;
            cal.apply(d, 4);
            return (int)platform::cyberStickFromPad(0, 4, d).ch[1];
        };
        // 覚えた中央のまわりの遊び (255 の 4% = 10)
        CHECK_EQ(at(95 - 10), 0x80);
        CHECK_EQ(at(95 + 10), 0x80);
        CHECK_EQ(at(95 - 11) < 0x80, 1);
        // 端まで倒すと $00 / $FF に届く。途中は、中央から端までをそれぞれ伸ばす
        CHECK_EQ(at(0), 0x00);
        CHECK_EQ(at(255), 0xff);
        CHECK_EQ(at(180), 0x80 + 75 * 127 / 150); // 右側は 105 から 255 を $80〜$FF に
        CHECK_EQ(at(42), 42 * 128 / 85);          // 左側は 0 から 85 を $00〜$80 に
        CHECK_EQ(cal.center(2), 95);              // 動かしている間は、覚えた中央は変わらない
        // 大きく倒したまま止めても覚えない (真ん中から振れ幅の 16% = 40 より外)
        for (int k = 0; k < 30; k++) at(20);
        CHECK_EQ(cal.center(2), 95);
        for (int k = 0; k < 30; k++) at(128 + 41);
        CHECK_EQ(cal.center(2), 95);
        // 戻る途中の値 (毎回違う) は覚えない。メニューを閉じたあとに手を離したときも同じ
        for (int v = 200; v > 100; v -= 4) at(v);
        CHECK_EQ(cal.center(2), 95);
        // 少し揺れていても (振れ幅の 1% = 2 以内)、止まっているとみる。別の位置で止まれば、そこを覚え直す
        for (int k = 0; k < 12; k++) at(100 + (k & 1) * 2);
        CHECK_EQ(cal.center(2) >= 100 && cal.center(2) <= 102, 1);
        // 1 回でも大きく動けば、数え直す
        for (int k = 0; k < 9; k++) at(120);
        at(140);
        for (int k = 0; k < 9; k++) at(120);
        CHECK_EQ(cal.center(2) >= 100 && cal.center(2) <= 102, 1);
        at(120);
        CHECK_EQ(cal.center(2), 120);
        // X を大きく倒している間は、Y が止まっていても Y だけを覚えない (スティック 1 本の 2 軸をまとめて覚える)
        d[3].value = 140;
        for (int k = 0; k < 30; k++) at(250);
        CHECK_EQ(cal.center(3), 130);
        CHECK_EQ(cal.center(2), 120);
        for (int k = 0; k < 12; k++) at(121); // X も真ん中の近くで止まれば、2 軸とも覚える
        CHECK_EQ(cal.center(3), 140);
        CHECK_EQ(cal.center(2) >= 120 && cal.center(2) <= 122, 1);
        // 覚えてよいスティックを選ぶ (スロットルに使うスティックは覚えさせない)
        {
            platform::CyberCenter right(5);
            CyberPadAxis h[4] = {{140, 0, 255}, {150, 0, 255}, {110, 0, 255}, {120, 0, 255}};
            for (int k = 0; k < 8; k++) right.apply(h, 4, 2u);
            CHECK_EQ(right.center(0), CyberPadAxis::NOMINAL);
            CHECK_EQ(right.center(1), CyberPadAxis::NOMINAL);
            CHECK_EQ(right.center(2), 110);
            CHECK_EQ(right.center(3), 120);
            CHECK_EQ(h[1].center, CyberPadAxis::NOMINAL);
            for (int k = 0; k < 8; k++) right.apply(h, 4, 3u);
            CHECK_EQ(right.center(0), 140);
            CHECK_EQ(right.center(1), 150);
            // 覚えさせないスティックに戻すと、前に覚えた中央も捨てる (スティックを入れ替えたとき)
            right.apply(h, 4, 2u);
            CHECK_EQ(right.center(0), CyberPadAxis::NOMINAL);
            CHECK_EQ(right.center(1), CyberPadAxis::NOMINAL);
            CHECK_EQ(h[1].center, CyberPadAxis::NOMINAL);
            CHECK_EQ(right.center(2), 110);
        }
        // 外したら忘れる
        cal.forget();
        CHECK_EQ(cal.learned(), 0);
        CHECK_EQ(cal.center(2), CyberPadAxis::NOMINAL);
        // SDL の軸 (-32768 から 32767)。つないでから最初のレポートが届くまでは全部 0 で、0 は真ん中なので害がない
        platform::CyberCenter sc(10);
        CyberPadAxis e[4] = {{0, -32768, 32767}, {0, -32768, 32767}, {0, -32768, 32767}, {0, -32768, 32767}};
        for (int k = 0; k < 10; k++) sc.apply(e, 4);
        CHECK_EQ(sc.center(2), 0);
        CHECK_EQ(platform::cyberStickFromPad(0, 4, e).ch[1], 0x80);
        e[2].value = -8000;
        for (int k = 0; k < 10; k++) sc.apply(e, 4);
        CHECK_EQ(sc.center(2), -8000);
        CHECK_EQ(platform::cyberStickFromPad(0, 4, e).ch[1], 0x80);
        e[2].value = -32768;
        sc.apply(e, 4);
        CHECK_EQ(platform::cyberStickFromPad(0, 4, e).ch[1], 0x00);
        e[2].value = 32767;
        sc.apply(e, 4);
        CHECK_EQ(platform::cyberStickFromPad(0, 4, e).ch[1], 0xff);
        // 最初に倒した値を中央として覚えない (1 回だけの値。全部 0 のまま止まっていたコントローラを初めて倒したとき)
        e[2].value = 10000;
        sc.apply(e, 4);
        CHECK_EQ(sc.center(2), -8000);
        // assign() は覚えた中央を入れるだけで、数えない
        CyberPadAxis g[4] = {{0, -32768, 32767}, {0, -32768, 32767}, {12345, -32768, 32767}, {0, -32768, 32767}};
        for (int k = 0; k < 30; k++) sc.assign(g, 4);
        CHECK_EQ(g[2].center, -8000);
        CHECK_EQ(sc.center(2), -8000);
        // 軸が 2 本しかないゲームパッド
        platform::CyberCenter two(3);
        for (int k = 0; k < 5; k++) two.apply(e, 2);
        CHECK_EQ(two.center(3), CyberPadAxis::NOMINAL);
    }
    // スロットルが端に届いていると、左スティックを倒していても値に出ない。倒していることは busy で分かる
    {
        CyberPadAxis b[6] = {{128, 0, 255}, {0, 0, 255}, {128, 0, 255}, {128, 0, 255}, {0, 0, 255}, {0, 0, 255}};
        bool busy = false;
        S::AnalogStick bs = platform::cyberStickFromPad(0, 6, b, 0xff, 0, nullptr, &busy);
        CHECK_EQ(bs.ch[2], 0xff);
        CHECK_EQ(busy, 1);
        platform::CyberStickHold hold;
        hold.update(true, bs, 0xff, busy);
        hold.update(false, bs, 0xff, busy);
        CHECK_EQ(hold.held(), 1); // 倒したままなので、解かない
        b[1].value = 128;
        bs = platform::cyberStickFromPad(0, 6, b, 0xff, 0, nullptr, &busy);
        CHECK_EQ(busy, 0);
        hold.update(false, bs, 0xff, busy);
        CHECK_EQ(hold.held(), 0);
    }
    // 十字キーではスティックは動かない (上 / 下は E2 / E1)
    ax[2].value = ax[3].value = 128;
    st = platform::cyberStickFromPad((1u << 15) | (1u << 16), 4, ax);
    CHECK_EQ(st.ch[0], 0x80);
    CHECK_EQ(st.ch[1], 0x80);
    CHECK_EQ(st.buttons, S::ANALOG_E2);
    // ボタン (RT (R2) → B、LT (L2) → A は下): L3 → E1、R3 → E2、B (○) → A'、A (×) → B' (○ が決定の側)、X (□) → C、Y (△) → D、十字キーの上 / 下 → E2 / E1、
    // Start / Select と + / - → START / SELECT。LB (L1)、L3、十字キーの左右、Guide は使わない
    static const struct {
        int bit;
        unsigned want;
    } kButtons[] = {{6, 0},                {13, S::ANALOG_E2},     {8, S::ANALOG_A2},    {9, S::ANALOG_B2},
                    {10, S::ANALOG_C},     {7, S::ANALOG_D},       {15, S::ANALOG_E2},   {17, S::ANALOG_E1},
                    {14, S::ANALOG_START}, {11, S::ANALOG_SELECT}, {19, S::ANALOG_START}, {20, S::ANALOG_SELECT},
                    {0, 0},                {5, 0},                 {12, S::ANALOG_E1},   {16, 0},
                    {18, 0}};
    for (const auto& b : kButtons) CHECK_EQ(platform::cyberStickFromPad(1u << b.bit, 4, ax).buttons, b.want);
    CHECK_EQ(platform::cyberStickFromPad((1u << 8) | (1u << 13), 4, ax).buttons, S::ANALOG_A2 | S::ANALOG_E2);
    // 連射 (RB (R1) が B、LB (L1) が A): ボタンには入れず、turbo に返す。2 フレーム押して 2 フレーム離す
    {
        uint16_t turbo = 0xffff;
        CHECK_EQ(platform::cyberStickFromPad(1u << 6, 4, ax, 0x80, 0, &turbo).buttons, 0);
        CHECK_EQ(turbo, S::ANALOG_B);
        CHECK_EQ(platform::cyberStickFromPad(1u << 8, 4, ax, 0x80, 0, &turbo).buttons, S::ANALOG_A2);
        CHECK_EQ(turbo, 0);
        CHECK_EQ(platform::cyberStickFromPad(1u << 5, 4, ax, 0x80, 0, &turbo).buttons, 0);
        CHECK_EQ(turbo, S::ANALOG_A);
        platform::cyberStickFromPad((1u << 5) | (1u << 6), 4, ax, 0x80, platform::CYBER_SWAP, &turbo);
        CHECK_EQ(turbo, S::ANALOG_A | S::ANALOG_B);
    }
    // スティックの入れ替え (CYBER_SWAP): 左スティックがスティック、右スティックの上下がスロットル。ボタンは変わらない
    {
        CyberPadAxis m[6] = {{0, 0, 255}, {255, 0, 255}, {128, 0, 255}, {0, 0, 255}, {0, 0, 255}, {0, 0, 255}};
        S::AnalogStick ms = platform::cyberStickFromPad(0, 6, m, 0x80, platform::CYBER_SWAP);
        CHECK_EQ(ms.ch[1], 0x00); // 左スティックを左いっぱい
        CHECK_EQ(ms.ch[0], 0xff); // 下いっぱい
        CHECK_EQ(ms.ch[2], 0xff); // 右スティックを上いっぱい: 速い
        // 入れ替えなしなら、同じ値は「右スティックは左右が中央で上いっぱい、左スティックは下いっぱい」
        ms = platform::cyberStickFromPad(0, 6, m, 0x80, 0);
        CHECK_EQ(ms.ch[1], 0x80);
        CHECK_EQ(ms.ch[0], 0x00);
        CHECK_EQ(ms.ch[2], 0x01);
        CHECK_EQ(platform::cyberAimSticks(0), 2u);
        CHECK_EQ(platform::cyberAimSticks(platform::CYBER_SWAP), 1u);
        CHECK_EQ(platform::cyberAimSticks(platform::CYBER_SWAP | platform::CYBER_INVERT_Y), 1u);
        // 入れ替えても、十字キーは E2 / E1、LT / RT は A / B
        m[4].value = 255;
        ms = platform::cyberStickFromPad(1u << 15, 6, m, 0x80, platform::CYBER_SWAP);
        CHECK_EQ(ms.buttons, S::ANALOG_E2 | S::ANALOG_A);
        // スロットルのスティックの、手を離したときの値がずれていても (95 → $67。中央から $19)、離したとみる
        // (スロットルのスティックは中央を覚えないので、幅を $33 と広く取ってある)
        {
            CyberPadAxis z[6] = {{128, 0, 255}, {95, 0, 255}, {128, 0, 255}, {128, 0, 255}, {0, 0, 255}, {0, 0, 255}};
            bool zb = true;
            const S::AnalogStick zs = platform::cyberStickFromPad(0, 6, z, 0x80, 0, nullptr, &zb);
            CHECK_EQ(zb, 0);
            platform::CyberStickHold zh;
            zh.update(true, zs, 0x80, zb);
            CHECK_EQ(zh.update(false, zs, 0x80, zb) == zs, 1);
            CHECK_EQ(zh.held(), 0);
            // スティック (機体) のほうは、$10 より外なら離したとみない
            z[2].value = 128 + 40;
            const S::AnalogStick ys = platform::cyberStickFromPad(0, 6, z, 0x80, 0, nullptr, &zb);
            zh.update(true, ys, 0x80, zb);
            zh.update(false, ys, 0x80, zb);
            CHECK_EQ(zh.held(), 1);
        }
        // スロットルが端に届いているときの busy は、スロットルのスティック (入れ替えたら右) を見る
        bool busy = false;
        platform::cyberStickFromPad(0, 6, m, 0xff, platform::CYBER_SWAP, nullptr, &busy);
        CHECK_EQ(busy, 1);
        m[3].value = 128;
        platform::cyberStickFromPad(0, 6, m, 0xff, platform::CYBER_SWAP, nullptr, &busy);
        CHECK_EQ(busy, 0);
    }
    // 上下の反転 (CYBER_INVERT_Y): 上に倒すと $FF の側。左右とスロットルは変わらない
    {
        CyberPadAxis v[6] = {{128, 0, 255}, {128, 0, 255}, {64, 0, 255}, {0, 0, 255}, {0, 0, 255}, {0, 0, 255}};
        S::AnalogStick vs = platform::cyberStickFromPad(0, 6, v, 0x80, platform::CYBER_INVERT_Y);
        CHECK_EQ(vs.ch[0], 0xff); // 右スティックを上いっぱい
        CHECK_EQ(vs.ch[1], 0x45);
        CHECK_EQ(vs.ch[2], 0x80);
        v[3].value = 255;
        CHECK_EQ(platform::cyberStickFromPad(0, 6, v, 0x80, platform::CYBER_INVERT_Y).ch[0], 0x00); // 下いっぱい
        v[3].value = 64; // 半分上 ($45) → $BB
        CHECK_EQ(platform::cyberStickFromPad(0, 6, v, 0x80, platform::CYBER_INVERT_Y).ch[0], 0x100 - 0x45);
        v[3].value = 128;
        CHECK_EQ(platform::cyberStickFromPad(0, 6, v, 0x80, platform::CYBER_INVERT_Y).ch[0], 0x80);
        // 入れ替えと反転の両方: 左スティックの上で $FF
        v[1].value = 0;
        vs = platform::cyberStickFromPad(0, 6, v, 0x80, platform::CYBER_SWAP | platform::CYBER_INVERT_Y);
        CHECK_EQ(vs.ch[0], 0xff);
        CHECK_EQ(vs.ch[2], 0x80); // 右スティックの上下は中央
    }
    // メニューを開いている間と、閉じたあとにすべて離すまでは、中央で何も押していない (CyberStickHold)
    {
        platform::CyberStickHold hold;
        S::AnalogStick pressed;
        pressed.ch[2] = 0x00; // スロットルを下いっぱい (左スティックを倒したまま)
        pressed.buttons = S::ANALOG_C;
        CHECK_EQ(hold.update(false, pressed) == pressed, 1); // 開く前はそのまま
        CHECK_EQ(hold.update(true, pressed) == S::AnalogStick(), 1);
        CHECK_EQ(hold.update(false, pressed) == S::AnalogStick(), 1); // 閉じても、倒したままなら渡さない
        S::AnalogStick half = pressed;
        half.buttons = 0; // ボタンだけ離した
        CHECK_EQ(hold.update(false, half) == S::AnalogStick(), 1);
        S::AnalogStick near;
        near.ch[0] = 0x80 + 0x20; // まだ少し倒している ($10 より外): 渡さない (倒したままの入力を届けない)
        CHECK_EQ(hold.update(false, near) == S::AnalogStick(), 1);
        CHECK_EQ(hold.held(), 1);
        S::AnalogStick rest;
        rest.ch[0] = 0x80 + 0x08; // 中央の近く ($10 以内)
        CHECK_EQ(hold.update(false, rest) == rest, 1); // すべて離したので、ここから渡す
        CHECK_EQ(hold.update(false, pressed) == pressed, 1);
        CHECK_EQ(hold.held(), 0);
        hold.update(true, rest);
        CHECK_EQ(hold.held(), 1);
        hold.reset();
        CHECK_EQ(hold.update(false, pressed) == pressed, 1);
    }
    // RT (R2) → B、LT (L2) → A。押し込みの量が分かるとき (軸が 6 本) は 1/4 を超えたら押したことにする。ボタンのビットでもよい。
    // スロットルは動かさない
    CyberPadAxis t[6] = {{128, 0, 255}, {128, 0, 255}, {128, 0, 255}, {128, 0, 255}, {0, 0, 255}, {0, 0, 255}};
    CHECK_EQ(platform::cyberStickFromPad(0, 6, t).buttons, 0);
    t[5].value = 64; // ちょうど 1/4 はまだ
    CHECK_EQ(platform::cyberStickFromPad(0, 6, t).buttons, 0);
    t[5].value = 80;
    CHECK_EQ(platform::cyberStickFromPad(0, 6, t).buttons, S::ANALOG_B);
    CHECK_EQ(platform::cyberStickFromPad(0, 6, t).ch[2], 0x80);
    t[4].value = 255;
    CHECK_EQ(platform::cyberStickFromPad(0, 6, t).buttons, S::ANALOG_B | S::ANALOG_A);
    t[5].value = 0;
    CHECK_EQ(platform::cyberStickFromPad(1u << 4, 6, t).buttons, S::ANALOG_A | S::ANALOG_B); // 量が 0 でも、ボタンのビットが立っていれば押した扱い
    t[4].value = 0;
    CHECK_EQ(platform::cyberStickFromPad(1u << 4, 4, t).buttons, S::ANALOG_B); // 軸が 4 本ならボタンのビット
    CHECK_EQ(platform::cyberStickFromPad(1u << 3, 4, t).buttons, S::ANALOG_A);
    // SDL の LT / RT (0 から 32767)
    const CyberPadAxis sdlT[6] = {{0, -32768, 32767}, {0, -32768, 32767}, {0, -32768, 32767}, {0, -32768, 32767},
                                  {32767, 0, 32767},  {0, 0, 32767}};
    CHECK_EQ(platform::cyberStickFromPad(0, 6, sdlT).buttons, S::ANALOG_A);
    // タッチパッドのスロットル (CyberTouchThrottle): 指を動かした分だけ動く。触れた瞬間は変えない。離すとその位置で止まる
    {
        platform::CyberTouchThrottle touch;
        CHECK_EQ(touch.value(), 0x80);
        touch.touch(100, 942); // 触れた瞬間は、どこに触れても変わらない
        CHECK_EQ(touch.value(), 0x80);
        touch.touch(100, 942);
        CHECK_EQ(touch.value(), 0x80);
        touch.touch(100 + 235, 942); // 手前に 1/4 動かす: -$40 くらい
        CHECK_EQ(touch.value() >= 0x3f && touch.value() <= 0x41, 1);
        touch.touch(100, 942); // 元の場所に戻すと、元の値に戻る (端数を捨てない)
        CHECK_EQ(touch.value(), 0x80);
        touch.release(); // 離しても残る
        CHECK_EQ(touch.value(), 0x80);
        touch.touch(900, 942); // 別の場所に触れ直しても飛ばない
        CHECK_EQ(touch.value(), 0x80);
        touch.touch(900 - 470, 942); // 奥に半分動かす: +$7F くらいで $FF 近く
        CHECK_EQ(touch.value() >= 0xfe, 1);
        touch.touch(0, 942); // さらに奥へ: $FF で止まる
        CHECK_EQ(touch.value(), 0xff);
        touch.touch(941, 942); // 縦いっぱい手前に動かすと、端から端まで動く
        CHECK_EQ(touch.value(), 0x00);
        touch.touch(2000, 942); // 範囲の外は端の座標として扱う (動かない)
        CHECK_EQ(touch.value(), 0x00);
        touch.release();
        touch.touch(941, 942);
        touch.touch(941 - 706, 942); // 奥に 3/4
        CHECK_EQ(touch.value() >= 0xbe && touch.value() <= 0xc0, 1);
        // 少しだけ動かして離すのを繰り返しても、動かした分は端数ごと残る (向きで反応が変わらない)
        {
            platform::CyberTouchThrottle up, down;
            for (int k = 0; k < 941; k++) {
                up.touch(500, 942);
                up.touch(499, 942); // 奥に 1
                up.release();
                down.touch(500, 942);
                down.touch(501, 942); // 手前に 1
                down.release();
            }
            CHECK_EQ(up.value(), 0xff);   // 合わせて縦いっぱい動かしたので、端まで
            CHECK_EQ(down.value(), 0x00);
            platform::CyberTouchThrottle half;
            for (int k = 0; k < 235; k++) {
                half.touch(300, 942);
                half.touch(299, 942);
                half.release();
            }
            CHECK_EQ(half.value() >= 0xbf && half.value() <= 0xc0, 1);
        }
        // 押し込むと中央に戻る。指を置いたままなら、そこから動かした分だけ動く
        {
            platform::CyberTouchThrottle c;
            c.center(); // 触る前でも害はない
            CHECK_EQ(c.value(), 0x80);
            c.touch(900, 942);
            c.touch(100, 942);
            CHECK_EQ(c.value() > 0xf0, 1);
            c.center();
            CHECK_EQ(c.value(), 0x80);
            c.touch(100 + 235, 942); // 手前に 1/4
            CHECK_EQ(c.value() >= 0x3f && c.value() <= 0x41, 1);
            c.release();
            c.center();
            CHECK_EQ(c.value(), 0x80);
        }
        touch.touch(5, 1); // 高さが分からないときは変えない
        CHECK_EQ(touch.value() >= 0xbe && touch.value() <= 0xc0, 1);
        touch.release();
        touch.reset();
        CHECK_EQ(touch.value(), 0x80);
        // 少しずつ動かしても、まとめて動かしたのと同じだけ動く
        touch.touch(500, 942);
        for (int y = 499; y >= 265; y--) touch.touch(y, 942); // 奥に 235
        CHECK_EQ(touch.value() >= 0xbf && touch.value() <= 0xc0, 1);
        touch.release();
        touch.reset();
        touch.touch(500, 942);
        touch.touch(263, 942); // 奥に 237: +$40 を少し超える
        CHECK_EQ(touch.value(), 0xc0);
        // 決めた位置を基準に、左スティックの上下のずれを足す
        CHECK_EQ(platform::cyberStickFromPad(0, 6, t, touch.value()).ch[2], 0xc0);
        t[1].value = 192; // 左スティックを半分下: -$40 くらい
        {
            const int v = platform::cyberStickFromPad(0, 6, t, touch.value()).ch[2];
            CHECK_EQ(v >= 0x84 && v <= 0x88, 1);
        }
        t[1].value = 0; // 左スティックを上いっぱい: +$80 → $FF に収める
        CHECK_EQ(platform::cyberStickFromPad(0, 6, t, touch.value()).ch[2], 0xff);
        // メニューのあとの抑え: スロットルは決めた位置を中央とみなし、抑えている間もその位置を出す
        platform::CyberStickHold hold;
        t[1].value = 128;
        S::AnalogStick now = platform::cyberStickFromPad(1u << 9, 6, t, touch.value());
        CHECK_EQ(hold.update(true, now, touch.value()).ch[2], 0xc0);
        CHECK_EQ(hold.update(true, now, touch.value()).buttons, 0);
        CHECK_EQ(hold.update(false, now, touch.value()).buttons, 0); // A を押したまま
        now = platform::cyberStickFromPad(0, 6, t, touch.value());
        CHECK_EQ(hold.update(false, now, touch.value()) == now, 1); // 離した。スロットルが $C0 でも、決めた位置なので中央の扱い
        CHECK_EQ(hold.held(), 0);
        touch.reset();
        CHECK_EQ(touch.value(), 0x80);
    }
}

// ソニーのゲームパッド: ○ (B のビット) がトリガ A (メニューの決定)、× (A のビット) がトリガ B (戻る)。□ と △ は変えない
static void testSonyPadButtons() {
    printf("sony pads: circle is trigger A, cross is trigger B\n");
    typedef platform::InputSink S;
    platform::GamePadInput in;
    in.known = true;
    in.buttons = 1u << 9; // × (A)
    CHECK_EQ(platform::joystickBits(in), S::JOY_A);
    in.sony = true;
    CHECK_EQ(platform::joystickBits(in), S::JOY_B);
    in.buttons = 1u << 8; // ○ (B)
    CHECK_EQ(platform::joystickBits(in), S::JOY_A);
    in.sony = false;
    CHECK_EQ(platform::joystickBits(in), S::JOY_B);
    for (int k = 0; k < 2; k++) {
        in.sony = k != 0;
        in.buttons = 1u << 10; // □ (X) はどちらでもトリガ B (連射)
        CHECK_EQ(platform::joystickBits(in), S::JOY_B);
        in.buttons = 1u << 7; // △ (Y) はどちらでもトリガ A (連射)
        CHECK_EQ(platform::joystickBits(in), S::JOY_A);
        in.buttons = (1u << 8) | (1u << 9);
        CHECK_EQ(platform::joystickBits(in), S::JOY_A | S::JOY_B);
    }
    // 配置の分からないゲームパッドには関係しない (1 番目のボタンがトリガ A)
    in.known = false;
    in.sony = true;
    in.buttons = 1u;
    CHECK_EQ(platform::joystickBits(in), S::JOY_A);
}

int main() {
    testSonyPadButtons();
    testCyberStickFromPad();
    testMouseButtonMask();
    testPadHeldAcrossMixer();
    testMouseTracker();
    testMouseTrackerHuge();
    testHidReportDescriptorInfo();
    testHidHatRange();
    testHatDecoder();
    testLedSender();
    testGamePad();
    testPadResetCombo();
    testPadComboOrder();
    testPadSaveAndReset();
    testPadRequestRaces();
    testPadMenuInput();
    testPadMenuStart();
    testPadPairInput();
    testSixButton();
    testSixMap();
    testSixMapAgain();
    testJoyWord();
    testPadPairCrossOk();
    testPadMenuHold();
    testPadLayout();
    return finish();
}
