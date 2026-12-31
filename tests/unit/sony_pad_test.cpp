// USB の DualSense の並び (input_map.h の表。#737) と、ソニーのパッドのアドレスの読み取り (platform/sony_pad.h。#736)
#include <string.h>

#include <vector>

#include "platform/bt_dualsense.h"
#include "platform/pad_map.h"
#include "platform/sony_pad.h"
#include "test_check.h"

using namespace platform;

namespace {

// DualSense の USB のレポート記述子の抜粋 (controllers.fandom.com の Sony_DualSense にあるもの。273 バイトのうち、
// 入力レポート 0x01、出力 0x02、フィーチャー 0x05、0x08、0x09 と終わり)
const uint8_t kDs5Desc[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x09, 0x33, 0x09, 0x34,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x02, // 軸 6 本
    0x06, 0x00, 0xFF, 0x09, 0x20, 0x95, 0x01, 0x81, 0x02,             // 1 バイト
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, // ハット
    0x65, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0F, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0F, 0x81, 0x02, // ボタン 15 個
    0x06, 0x00, 0xFF, 0x09, 0x21, 0x95, 0x0D, 0x81, 0x02,
    0x06, 0x00, 0xFF, 0x09, 0x22, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x34, 0x81, 0x02,
    0x85, 0x02, 0x09, 0x23, 0x95, 0x2F, 0x91, 0x02, // 出力
    0x85, 0x05, 0x09, 0x33, 0x95, 0x28, 0xB1, 0x02, 0x85, 0x08, 0x09, 0x34, 0x95, 0x2F, 0xB1, 0x02,
    0x85, 0x09, 0x09, 0x24, 0x95, 0x13, 0xB1, 0x02, 0xC0};

unsigned bitsOf(const uint8_t* r, unsigned at, unsigned n) {
    unsigned v = 0;
    for (unsigned i = 0; i < n; i++) v |= (unsigned)(r[(at + i) / 8] >> ((at + i) % 8) & 1) << i;
    return v;
}

// Circle の CUSBGamePadStandardDevice::DecodeReport() と同じ順に、記述子から軸、ハット、ボタンを取り出す
PadRaw decodeUsb(const uint8_t* desc, size_t len, const uint8_t* report, unsigned& reportSize) {
    enum { OUTSIDE, PAD, BUTTON, AXIS, HAT } state = OUTSIDE;
    PadRaw raw;
    unsigned offset = 0, size = 0, count = 0;
    int lmin = 0, lmax = 0;
    bool haveId = false;
    for (size_t i = 0; i < len;) {
        const unsigned item = desc[i++], n = (item & 3) == 3 ? 4 : item & 3;
        unsigned arg = 0;
        for (unsigned k = 0; k < n; k++) arg |= (unsigned)desc[i + k] << (8 * k);
        i += n;
        const unsigned tag = item & 0xfc;
        if (tag == 0x84) {
            if (haveId) break;
            haveId = true;
            offset = 8;
        } else if (tag == 0x04) {
            if (arg == 9 && state == PAD) state = BUTTON;
        } else if (tag == 0x08) {
            if (arg == 4 || arg == 5) state = PAD;
            else if (state == PAD && arg >= 0x30 && arg <= 0x36) state = AXIS;
            else if (state == PAD && arg == 0x39) state = HAT;
        } else if (tag == 0x14) lmin = (int)arg;
        else if (tag == 0x24) lmax = (int)arg;
        else if (tag == 0x74) size = arg;
        else if (tag == 0x94) count = arg;
        else if (tag == 0x80) {
            for (unsigned k = 0; state == AXIS && k < count; k++)
                raw.axes[raw.naxes++] = {(int)bitsOf(report, offset + k * size, size), lmin, lmax};
            if (state == HAT) raw.hats[raw.nhats++] = (int)bitsOf(report, offset, size);
            if (state == BUTTON) raw.buttons = bitsOf(report, offset, size * count);
            if (state != OUTSIDE) state = PAD;
            offset += size * count;
        }
    }
    reportSize = (offset + 7) / 8;
    return raw;
}

// 同じ本体を、USB の 0x01 (64 バイト) と Bluetooth の 0x31 (78 バイト) で受け取ったとき
struct Both {
    PadRaw usb;
    unsigned usbSize = 0;
    Ds4State bt;
};
Both receive(int hat, uint32_t buttons, const uint8_t* axes = nullptr) {
    uint8_t body[63] = {0x80, 0x80, 0x80, 0x80, 0, 0, 0x5a};
    if (axes) memcpy(body, axes, 6);
    body[7] = (uint8_t)(hat | (buttons & 0xf) << 4);
    body[8] = (uint8_t)(buttons >> 4);
    body[9] = (uint8_t)(buttons >> 12);
    uint8_t usb[64] = {0x01}, bt[78] = {0x31};
    memcpy(usb + 1, body, 63);
    memcpy(bt + 2, body, 63);
    const uint32_t crc = ds4Crc(0xA1, bt, 74);
    for (int i = 0; i < 4; i++) bt[74 + i] = (uint8_t)(crc >> (8 * i));
    Both r;
    r.usb = decodeUsb(kDs5Desc, sizeof kDs5Desc, usb, r.usbSize);
    CHECK_EQ(btPadParse(bt, sizeof bt, r.bt), true);
    return r;
}

// ベアメタル版の HandlePadState() と同じく、USB の生の値から作る
GamePadInput usbInput(const PadRaw& raw, uint16_t pid = 0x0ce6) {
    const PadLayout* l = findPadLayout(0x054c, pid);
    HatDecoder hat;
    int lmin = -1, lmax = -1;
    CHECK_EQ(hidHatLogicalRange(kDs5Desc, sizeof kDs5Desc, lmin, lmax), true);
    hat.reset(lmin);
    const PadTraits t = padTraits(0x054c, false, l);
    GamePadInput in;
    in.known = l != nullptr;
    in.sony = t.sony;
    in.nhats = raw.nhats;
    in.hat = hat.decode(raw.hats[0]);
    in.naxes = raw.naxes;
    for (int a = 0; a < 2; a++) {
        in.value[a] = raw.axes[a].value;
        in.minimum[a] = raw.axes[a].minimum;
        in.maximum[a] = raw.axes[a].maximum;
    }
    in.buttons = padButtonsByPosition(standardPadButtons(l, raw.buttons, in.hat), t.nintendo);
    return in;
}

// USB と Bluetooth で、どのボタンと十字も同じになる
void testSameAsBluetooth() {
    for (int hat = 0; hat <= 8; hat++)
        for (int b = -1; b < 15; b++) {
            const Both r = receive(hat, b < 0 ? 0 : 1u << b);
            CHECK_EQ(r.usbSize, 64u); // Circle は、この長さのレポートだけを受け取る
            CHECK_EQ(usbInput(r.usb).buttons, ds4PadButtons(r.bt));
            CHECK_EQ(usbInput(r.usb, 0x0df2).buttons, ds4PadButtons(r.bt));
        }
    // 軸は左 X、左 Y、右 X、右 Y、L2、R2 の順
    const uint8_t axes[6] = {1, 2, 3, 4, 5, 6};
    const Both r = receive(8, 0, axes);
    CHECK_EQ(r.usb.naxes, 6);
    const int bt[6] = {r.bt.lx, r.bt.ly, r.bt.rx, r.bt.ry, r.bt.l2, r.bt.r2};
    for (int i = 0; i < 6; i++) {
        CHECK_EQ(r.usb.axes[i].value, bt[i]);
        CHECK_EQ(r.usb.axes[i].minimum, 0);
        CHECK_EQ(r.usb.axes[i].maximum, 255);
    }
}

// USB の DualSense の割り当て (#737)
void testAssignment() {
    typedef InputSink S;
    const auto in = [](uint32_t buttons, int hat = 8) { return usbInput(receive(hat, buttons).usb); };
    CHECK_EQ(joystickBits(in(DS4_CIRCLE)), S::JOY_A); // ○ が決定
    CHECK_EQ(joystickBits(in(DS4_CROSS)), S::JOY_B);
    CHECK_EQ(joystickTurboBits(in(DS4_CIRCLE)), 0);
    CHECK_EQ(joystickBits(in(DS4_TRIANGLE)), S::JOY_A); // △ と □ は連射
    CHECK_EQ(joystickTurboBits(in(DS4_TRIANGLE)), S::JOY_A);
    CHECK_EQ(joystickBits(in(DS4_SQUARE)), S::JOY_B);
    CHECK_EQ(joystickTurboBits(in(DS4_SQUARE)), S::JOY_B);
    CHECK_EQ(joystickBits(in(0, 1)), S::JOY_UP | S::JOY_RIGHT);
    CHECK_EQ(joystickBits(in(DS4_MUTE)), 0);
    // PS でメニューが開く
    PadMenuInput menu;
    uint8_t out = 0, ev[PadMenuInput::MAX_EVENTS];
    int n = 0;
    const GamePadInput ps = in(DS4_PS);
    CHECK_EQ(menu.update(ps.known, ps.buttons, joystickBits(ps), false, out, ev, n), PadMenuInput::OPEN);
    // CREATE (Select) + 上でもメニューが開く。上は十字キーでも左スティックでもよい。USB と Bluetooth で同じ
    const auto opens = [](const GamePadInput& pad) {
        PadMenuInput m;
        uint8_t o = 0, e[PadMenuInput::MAX_EVENTS];
        int k = 0;
        return m.update(pad.known, pad.buttons, joystickBits(pad), false, o, e, k) == PadMenuInput::OPEN;
    };
    const auto btInput = [](const Ds4State& s) {
        GamePadInput pad;
        pad.known = pad.sony = true;
        pad.buttons = ds4PadButtons(s);
        pad.nhats = 1;
        pad.hat = s.hat;
        pad.naxes = 2;
        pad.value[0] = s.lx;
        pad.value[1] = s.ly;
        return pad;
    };
    const uint8_t stickUp[6] = {0x80, 0, 0x80, 0x80, 0, 0};
    const struct {
        int hat;
        const uint8_t* axes;
        uint32_t buttons;
        bool open;
    } kMenu[] = {
        {8, nullptr, DS4_PS, true},     {0, nullptr, DS4_SHARE, true},  {8, stickUp, DS4_SHARE, true},
        {8, nullptr, DS4_SHARE, false}, {0, nullptr, 0, false},         {4, nullptr, DS4_SHARE, false},
        {0, nullptr, DS4_SHARE | DS4_OPTIONS, false}, // Start も押していれば、メニューは開かない (リセットだけ)
    };
    for (const auto& c : kMenu) {
        const Both r = receive(c.hat, c.buttons, c.axes);
        CHECK_EQ(opens(usbInput(r.usb)), c.open);
        CHECK_EQ(opens(btInput(r.bt)), c.open);
    }
    // OPTIONS を押しながら CREATE (Start → Select) でリセット
    PadResetCombo reset;
    CHECK_EQ(reset.update(true, 0, 0), PadResetCombo::NONE);
    const GamePadInput options = in(DS4_OPTIONS);
    CHECK_EQ(reset.update(options.known, options.buttons, 10), PadResetCombo::NONE);
    const GamePadInput both = in(DS4_OPTIONS | DS4_SHARE);
    CHECK_EQ(reset.update(both.known, both.buttons, 60), PadResetCombo::RESET);
    // CREATE を押しながら OPTIONS で、ステートの保存
    const GamePadInput first = in(DS4_SHARE);
    CHECK_EQ(reset.update(true, 0, 70), PadResetCombo::NONE);
    CHECK_EQ(reset.update(first.known, first.buttons, 80), PadResetCombo::NONE);
    CHECK_EQ(reset.update(both.known, both.buttons, 130), PadResetCombo::SAVE);
}

// 指 1 本分の 4 バイト
void putFinger(uint8_t* t, bool down, int x, int y) {
    t[0] = down ? 0x05 : 0x85;
    t[1] = (uint8_t)x;
    t[2] = (uint8_t)(x >> 8 | (y & 0xF) << 4);
    t[3] = (uint8_t)(y >> 4);
}

// 同じ本体を USB と Bluetooth のレポートに入れて読む。本体は USB で 63 バイト
void parseBoth(BtPadKind kind, const uint8_t body[63], Ds4State& usb, Ds4State& bt) {
    uint8_t u[64] = {0x01}, b[78] = {};
    memcpy(u + 1, body, 63);
    b[0] = kind == BT_PAD_DS4 ? 0x11 : 0x31;
    memcpy(b + (kind == BT_PAD_DS4 ? 3 : 2), body, 63);
    const uint32_t crc = ds4Crc(0xA1, b, 74);
    for (int i = 0; i < 4; i++) b[74 + i] = (uint8_t)(crc >> (8 * i));
    CHECK_EQ(sonyUsbParse(kind, u, sizeof u, usb), true);
    CHECK_EQ(btPadParse(b, sizeof b, bt), true);
}

// タッチパッドのスロットル: 指を動かした分だけ、USB でも Bluetooth でも同じに動く (#736)
void testTouch(BtPadKind kind) {
    const int bottom = kind == BT_PAD_DS4 ? DS4_TOUCH_HEIGHT - 1 : DS5_TOUCH_HEIGHT - 1;
    const struct {
        bool down;
        int y;
        bool blocked;
        int want; // スロットル
    } kSteps[] = {
        {false, 0, false, 0x80},     {true, bottom, false, 0x80}, // 触れた瞬間は動かない
        {true, 0, false, 0xff},                                   // 奥まで: いちばん速い
        {false, 0, false, 0xff},     {true, 0, false, 0xff},      // 離しても、置き直しても変わらない
        {true, bottom, true, 0xff},                               // メニューを開いている間は動かない
        {true, bottom, false, 0xff}, {true, 0, false, 0xff},      {true, bottom, false, 0x00},
    };
    Ds4State usb, bt;
    CyberTouchThrottle tu, tb;
    for (const auto& c : kSteps) {
        uint8_t body[63] = {1, 2, 3, 4};
        if (kind == BT_PAD_DS4) {
            body[4] = 8;
            body[32] = 2; // 記録は 2 つ。新しいのは後ろ
            putFinger(body + 34, true, 5, 700);
            putFinger(body + 38, false, 0, 0);
            putFinger(body + 43, c.down, 1919, c.y);
            putFinger(body + 47, true, 100, 300);
        } else {
            body[7] = 8;
            putFinger(body + 32, c.down, 1919, c.y);
            putFinger(body + 36, true, 100, 300);
        }
        parseBoth(kind, body, usb, bt);
        CHECK_EQ(usb == bt, true);
        CHECK_EQ(usb.kind, kind);
        CHECK_EQ(usb.full, true);
        CHECK_EQ(usb.touch[0].down, c.down);
        if (c.down) {
            CHECK_EQ(usb.touch[0].x, 1919);
            CHECK_EQ(usb.touch[0].y, c.y);
        }
        CHECK_EQ(usb.touch[1].x, 100); // 2 本目
        CHECK_EQ(usb.touch[1].y, 300);
        sonyTouchThrottle(tu, usb, c.blocked);
        sonyTouchThrottle(tb, bt, c.blocked);
        CHECK_EQ(tu.value(), c.want);
        CHECK_EQ(tb.value(), c.want);
    }
}

// USB が外れて Bluetooth に戻るとき、USB で使う前の Bluetooth の状態を使わない (#736)
void testBtAfterUsb() {
    BtPadState p;
    Ds4State pressed;
    pressed.buttons = DS4_CIRCLE;
    pressed.touch[0].down = true;
    CHECK_EQ(p.current(), false);
    CHECK_EQ(p.update(pressed), true);
    CHECK_EQ(p.update(pressed), false); // 同じものは渡さない
    CHECK_EQ(p.current(), true);
    p.waitForReport();
    CHECK_EQ(p.current(), false); // 押したままの古い状態を、もう一度渡さない
    CHECK_EQ(p.valid(), true);    // 切れたら、外れたことは知らせる
    CHECK_EQ(p.last().touch[0].down, false);
    CHECK_EQ(p.update(p.last()), true); // 次のレポートは、中身が同じでも渡す
    CHECK_EQ(p.current(), true);
    CHECK_EQ(p.update(p.last()), false);
    p.drop();
    CHECK_EQ(p.valid(), false);
    p.reset();
    CHECK_EQ(p.last() == Ds4State(), true);
}

// スロットの、押していたものの記録
struct SlotInput {
    PadMenuInput menu;
    PadResetCombo reset;
    CyberStickHold hold;
    CyberCenter center;
    CyberTouchThrottle touch;
    bool click = false;
    uint8_t out = 0;
    PadMenuInput::Result update(uint32_t ds4, bool menuOpen) {
        const GamePadInput in = usbInput(receive(8, ds4).usb);
        uint8_t ev[PadMenuInput::MAX_EVENTS];
        int n = 0;
        return menu.update(in.known, in.buttons, joystickBits(in), menuOpen, out, ev, n);
    }
    void change(bool samePad) { changePad(samePad, menu, reset, hold, center, touch, click); }
};

// 押したまま USB と Bluetooth が入れ替わっても、離すまでゲームに渡さず、メニューも開き直さない。別のパッドなら引き継がない
void testChangePad() {
    typedef InputSink S;
    for (const bool same : {true, false}) {
        SlotInput a; // ○ でメニューを閉じて、押し続ける
        a.update(DS4_CIRCLE, true);
        a.menu.closed();
        a.change(same);
        CHECK_EQ(a.update(DS4_CIRCLE, false), PadMenuInput::PASS);
        CHECK_EQ(a.out, same ? 0 : S::JOY_A);
        a.update(0, false);
        CHECK_EQ(a.update(DS4_CIRCLE, false), PadMenuInput::PASS); // 離して押し直せば届く
        CHECK_EQ(a.out, S::JOY_A);

        SlotInput b; // PS でメニューを閉じて、押し続ける
        b.update(0, true);
        b.update(DS4_PS, true);
        b.menu.closed();
        b.change(same);
        CHECK_EQ(b.update(DS4_PS, false), same ? PadMenuInput::PASS : PadMenuInput::OPEN);

        SlotInput c; // OPTIONS + CREATE を押し続ける: 判定は 1 回だけ
        const GamePadInput both = usbInput(receive(8, DS4_OPTIONS | DS4_SHARE).usb);
        CHECK_EQ(c.reset.update(true, 0, 0), PadResetCombo::NONE);
        CHECK_EQ(c.reset.update(both.known, both.buttons, 10), PadResetCombo::UNCLEAR);
        c.change(same);
        if (same) CHECK_EQ(c.reset.update(both.known, both.buttons, 20), PadResetCombo::NONE);

        SlotInput d; // サイバースティックの抑え、タッチパッドの押し込みと位置
        S::AnalogStick held;
        held.buttons = S::ANALOG_A;
        d.hold.update(true, held);
        d.touch.touch(1000, DS5_TOUCH_HEIGHT);
        d.touch.touch(0, DS5_TOUCH_HEIGHT);
        const int throttle = d.touch.value();
        CHECK_EQ(throttle > 0x80, true);
        d.click = true;
        d.change(same);
        CHECK_EQ(d.hold.held(), same);
        CHECK_EQ(d.hold.update(false, held).buttons, same ? 0 : S::ANALOG_A);
        CHECK_EQ(d.click, same);
        CHECK_EQ(d.touch.value(), same ? throttle : 0x80);
        d.touch.touch(1000, DS5_TOUCH_HEIGHT); // 触れ直した瞬間は動かない
        CHECK_EQ(d.touch.value(), same ? throttle : 0x80);

        SlotInput e; // メニューの中で押し続けている方向の繰り返しは、どちらでもやめる
        const GamePadInput down = usbInput(receive(4, 0).usb);
        uint8_t ev[PadMenuInput::MAX_EVENTS];
        int n = 0;
        e.menu.update(true, 0, 0, true, e.out, ev, n);
        e.menu.update(down.known, down.buttons, joystickBits(down), true, e.out, ev, n);
        CHECK_EQ(e.menu.holds(menu_key::DOWN), true);
        e.change(same);
        CHECK_EQ(e.menu.holds(menu_key::DOWN), false);
    }
}

// USB だけ pads.txt で割り当てを変えたパッド (#736): 押したまま入れ替わったら、割り当てが違っても、離すまで何も届かない
struct SwapRig {
    SlotInput slot;
    PadSwapFilter swap;
    PadMap map;
    SwapRig() {
        map.src[PadMap::UP] = {PadSource::HAT, 0, 0};
        map.src[PadMap::DOWN] = {PadSource::HAT, 0, 4};
        map.src[PadMap::LEFT] = {PadSource::AXIS, 0, 0};
        map.src[PadMap::RIGHT] = {PadSource::AXIS, 0, 1};
        map.src[PadMap::A] = {PadSource::BUTTON, 1};    // ×
        map.src[PadMap::B] = {PadSource::BUTTON, 2};    // ○ (Bluetooth では A)
        map.src[PadMap::START] = {PadSource::BUTTON, 3}; // △ (Bluetooth では A の連射)
        map.src[PadMap::HOME] = {PadSource::BUTTON, 9}; // OPTIONS (Bluetooth では Start)
        map.src[PadMap::SELECT] = {PadSource::BUTTON, 12}; // PS (Bluetooth では Home)
    }
    // ベアメタル版の HandlePadState() と同じ順
    bool reset = false;
    int nEvents = 0;
    PadMenuInput::Result report(bool usb, uint32_t ds4, bool menuOpen, int hat = 8, const uint8_t* axes = nullptr) {
        const Both r = receive(hat, ds4, axes);
        PadRaw raw = r.usb;
        int hat0 = raw.hats[0] <= 7 ? raw.hats[0] : 8;
        if (!usb) raw.buttons = ds4PadButtons(r.bt);
        swap.apply(raw, hat0);
        GamePadInput in;
        if (usb) {
            in = applyPadMap(map, raw, hat0);
        } else {
            in.known = in.sony = true;
            in.buttons = raw.buttons;
            in.nhats = 1;
            in.hat = hat0;
            in.naxes = 2;
            for (int a = 0; a < 2; a++) {
                in.value[a] = raw.axes[a].value;
                in.minimum[a] = raw.axes[a].minimum;
                in.maximum[a] = raw.axes[a].maximum;
            }
        }
        reset = slot.reset.update(in.known, in.buttons, 0) != PadResetCombo::NONE; // 両方を押したと見た
        uint8_t ev[PadMenuInput::MAX_EVENTS];
        return slot.menu.update(in.known, in.buttons, joystickBits(in), menuOpen, slot.out, ev, nEvents);
    }
    void change() {
        slot.change(true);
        swap.start();
    }
};
void testSwapWithMap() {
    typedef InputSink S;
    const uint8_t left[6] = {0, 0x80, 0x80, 0x80, 0, 0};
    const struct {
        uint32_t held;
        int hat;
        const uint8_t* axes;
    } kHeld[] = {{DS4_CIRCLE, 8, nullptr}, {DS4_CROSS, 8, nullptr}, {DS4_PS, 8, nullptr}, {DS4_OPTIONS, 8, nullptr},
                 {DS4_TRIANGLE, 8, nullptr}, {DS4_SQUARE, 8, nullptr}, {DS4_PS | DS4_TRIANGLE, 8, nullptr},
                 {DS4_OPTIONS | DS4_SHARE, 8, nullptr}, {0, 0, nullptr}, {0, 3, nullptr}, {0, 8, left}, {DS4_CIRCLE, 4, left}};
    for (const bool toUsb : {true, false})
        for (const auto& h : kHeld) {
            SwapRig a; // 押したままメニューを閉じ、入れ替わる
            a.report(!toUsb, 0, true);
            a.report(!toUsb, h.held, true, h.hat, h.axes);
            a.slot.menu.closed();
            a.change();
            for (int i = 0; i < 3; i++) {
                CHECK_EQ(a.report(toUsb, h.held, false, h.hat, h.axes), PadMenuInput::PASS);
                CHECK_EQ(a.slot.out, 0);
                CHECK_EQ(a.reset, false);
            }
            // 押し続けている間も、ほかのボタンは使える
            const uint32_t other = h.held & (DS4_CIRCLE | DS4_TRIANGLE) ? DS4_CROSS : DS4_CIRCLE;
            const uint8_t want = (other == DS4_CROSS) == toUsb ? S::JOY_A : S::JOY_B;
            a.report(toUsb, h.held | other, false, h.hat, h.axes);
            CHECK_EQ(a.slot.out, want);
            // 離せば、押し直したものは届く
            a.report(toUsb, 0, false);
            CHECK_EQ(a.slot.out, 0);
            a.report(toUsb, DS4_CIRCLE, false);
            CHECK_EQ(a.slot.out, toUsb ? S::JOY_B : S::JOY_A);
            a.report(toUsb, 0, false, 0);
            CHECK_EQ(a.slot.out, S::JOY_UP);
            a.report(toUsb, 0, false, 8, left);
            CHECK_EQ(a.slot.out, S::JOY_LEFT);
            a.report(toUsb, 0, false);
            CHECK_EQ(a.report(toUsb, toUsb ? DS4_OPTIONS : DS4_PS, false), PadMenuInput::OPEN);
            a.report(toUsb, 0, false);
            a.report(toUsb, toUsb ? DS4_PS | DS4_TRIANGLE : DS4_OPTIONS | DS4_SHARE, false);
            CHECK_EQ(a.reset, true);

            SwapRig b; // メニューを開いている間に入れ替わる: 新しく押したことにしない
            b.report(!toUsb, 0, true);
            b.report(!toUsb, h.held, true, h.hat, h.axes);
            b.change();
            CHECK_EQ(b.report(toUsb, h.held, true, h.hat, h.axes), PadMenuInput::MENU);
            CHECK_EQ(b.nEvents, 0);
        }
    // 上下左右は、入力元の向きごとに見る
    const uint8_t up[6] = {0x80, 0, 0x80, 0x80, 0, 0}, upRight[6] = {0xff, 0, 0x80, 0x80, 0, 0}, right[6] = {0xff, 0x80, 0x80, 0x80, 0, 0};
    for (const bool toUsb : {true, false}) {
        SwapRig d; // ハット: 上を押したまま入れ替わり、右上を通って右へ、上へ戻す
        if (toUsb) d.map.src[PadMap::RIGHT] = {PadSource::HAT, 0, 2};
        d.report(!toUsb, 0, false, 0);
        d.change();
        const struct {
            int hat;
            uint8_t want;
        } kSteps[] = {{0, 0}, {1, S::JOY_RIGHT}, {2, S::JOY_RIGHT}, {1, S::JOY_UP | S::JOY_RIGHT}, {0, S::JOY_UP}};
        for (const auto& s : kSteps) {
            d.report(toUsb, 0, false, s.hat);
            CHECK_EQ(d.slot.out, s.want);
        }

        SwapRig e; // スティックを左に倒したまま入れ替わり、十字キーの左を押してからスティックを戻す
        if (toUsb) { // USB では 1 つの項目に 1 つの入力なので、十字キーの左をトリガ A にして見る
            e.map.src[PadMap::A] = {PadSource::HAT, 0, 6};
        }
        const uint8_t want = toUsb ? S::JOY_A : S::JOY_LEFT;
        e.report(!toUsb, 0, false, 8, left);
        e.change();
        e.report(toUsb, 0, false, 8, left);
        CHECK_EQ(e.slot.out, 0);
        e.report(toUsb, 0, false, 6, left);
        CHECK_EQ(e.slot.out, want);
        e.report(toUsb, 0, false, 6);
        CHECK_EQ(e.slot.out, want);
        e.report(toUsb, 0, false, 8, left);
        CHECK_EQ(e.slot.out, S::JOY_LEFT);

        SwapRig f; // スティックを左から、中央のレポートなしで右へ
        f.report(!toUsb, 0, false, 8, left);
        f.change();
        f.report(toUsb, 0, false, 8, left);
        f.report(toUsb, 0, false, 8, right);
        CHECK_EQ(f.slot.out, S::JOY_RIGHT);
    }
    SwapRig g; // スティックの上から右上を通って右へ (縦と横は別の軸)
    g.report(true, 0, false, 8, up);
    g.change();
    g.report(false, 0, false, 8, up);
    CHECK_EQ(g.slot.out, 0);
    g.report(false, 0, false, 8, upRight);
    CHECK_EQ(g.slot.out, S::JOY_RIGHT);
    g.report(false, 0, false, 8, right);
    CHECK_EQ(g.slot.out, S::JOY_RIGHT);
    // 上が 1 のハット (hatmin=1) でも、残った向きの生の値が合う
    PadSwapFilter one;
    one.start();
    PadRaw r1;
    r1.nhats = 1;
    r1.hats[0] = 1;
    int h1 = 0;
    one.apply(r1, h1);
    CHECK_EQ(h1, 8);
    CHECK_EQ(r1.hats[0], 15);
    r1.hats[0] = 2, h1 = 1; // 右上 → 右
    one.apply(r1, h1);
    CHECK_EQ(h1, 2);
    CHECK_EQ(r1.hats[0], 3);
    SwapRig c; // 何も押していなければ、次の押下からすぐ届く
    c.change();
    c.report(true, 0, false);
    c.report(true, DS4_CIRCLE, false);
    CHECK_EQ(c.slot.out, S::JOY_B);
}

void testUsbReport() {
    CHECK_EQ(sonyUsbKind(0x054c, 0x0ce6), BT_PAD_DUALSENSE);
    CHECK_EQ(sonyUsbKind(0x054c, 0x0df2), BT_PAD_DUALSENSE);
    CHECK_EQ(sonyUsbKind(0x054c, 0x05c4), BT_PAD_DS4);
    CHECK_EQ(sonyUsbKind(0x054c, 0x09cc), BT_PAD_DS4);
    CHECK_EQ(sonyUsbKind(0x054c, 0x0268), BT_PAD_UNKNOWN);
    CHECK_EQ(sonyUsbKind(0x0f0d, 0x0ce6), BT_PAD_UNKNOWN);
    // 番号や長さが違うもの、知らない機種は読まない (out は変えない)
    uint8_t r[65] = {0x01, 9};
    Ds4State s;
    CHECK_EQ(sonyUsbParse(BT_PAD_DUALSENSE, r, 63, s), false);
    CHECK_EQ(sonyUsbParse(BT_PAD_DUALSENSE, r, 65, s), false);
    CHECK_EQ(sonyUsbParse(BT_PAD_DUALSENSE, nullptr, 64, s), false);
    CHECK_EQ(sonyUsbParse(BT_PAD_UNKNOWN, r, 64, s), false);
    r[0] = 0x02;
    CHECK_EQ(sonyUsbParse(BT_PAD_DS4, r, 64, s), false);
    CHECK_EQ(s == Ds4State(), true);
    // DualShock 4 の記録は 3 つまで: 数が大きくても、レポートの外を読まない。数が 0 なら前の位置のまま
    r[0] = 0x01;
    r[33] = 200;
    putFinger(r + 34 + 2 * 9 + 1, true, 11, 22);
    CHECK_EQ(sonyUsbParse(BT_PAD_DS4, r, 64, s), true);
    CHECK_EQ(s.touch[0].y, 22);
    r[33] = 0;
    CHECK_EQ(sonyUsbParse(BT_PAD_DS4, r, 64, s), true);
    CHECK_EQ(s.touch[0].down, true);
    CHECK_EQ(s.touch[0].y, 22);
}

void testTraits() {
    // DualSense は表でソニーの配置になり、サイバースティックにも使える
    const PadTraits ds5 = padTraits(0x054c, false, findPadLayout(0x054c, 0x0ce6));
    CHECK_EQ(ds5.sony, true);
    CHECK_EQ(ds5.nintendo, false);
    CHECK_EQ(ds5.sticks, true);
    // pads.txt の割り当てを使うときは、表を使わない
    PadMap saved;
    CHECK_EQ(choosePadMapping(&saved, false, findPadLayout(0x054c, 0x0ce6)) == PadMapping::SAVED, true);
    CHECK_EQ(padTraits(0x054c, false, nullptr).sony, false);
    // ほかは前と同じ
    CHECK_EQ(padTraits(0x054c, true, nullptr).sony, true); // DualShock 4
    CHECK_EQ(padTraits(0x054c, true, nullptr).sticks, true);
    CHECK_EQ(padTraits(0x057e, true, nullptr).nintendo, true);
    const PadTraits hori = padTraits(0x0f0d, false, findPadLayout(0x0f0d, 0x00c1));
    CHECK_EQ(hori.nintendo, true);
    CHECK_EQ(hori.sony, false);
    CHECK_EQ(hori.sticks, false);
    CHECK_EQ(standardPadButtons(findPadLayout(0x0f0d, 0x00c1), 1u << 2, 0), 1u << 9); // ハットは足さない
    CHECK_EQ(standardPadButtons(nullptr, 0x1234u, 0), 0x1234u);
}

void testAddress() {
    CHECK_EQ(sonyPadAddressReport(0x054c, 0x0ce6), 0x09);
    CHECK_EQ(sonyPadAddressReport(0x054c, 0x0df2), 0x09);
    CHECK_EQ(sonyPadAddressReport(0x054c, 0x05c4), 0x12);
    CHECK_EQ(sonyPadAddressReport(0x054c, 0x09cc), 0x12);
    CHECK_EQ(sonyPadAddressReport(0x054c, 0x0268), 0);
    CHECK_EQ(sonyPadAddressReport(0x0f0d, 0x0ce6), 0);
    // 長さは記述子から (番号の 1 バイトを含む)
    CHECK_EQ(hidFeatureReportSize(kDs5Desc, sizeof kDs5Desc, 0x09), 20u);
    CHECK_EQ(hidFeatureReportSize(kDs5Desc, sizeof kDs5Desc, 0x05), 41u);
    CHECK_EQ(hidFeatureReportSize(kDs5Desc, sizeof kDs5Desc, 0x02), 0u); // 出力レポート
    CHECK_EQ(hidFeatureReportSize(kDs5Desc, sizeof kDs5Desc, 0x12), 0u); // ない
    CHECK_EQ(hidFeatureReportSize(kDs5Desc, sizeof kDs5Desc - 4, 0x09), 0u); // 途中で切れている
    // DualShock 4 (同じサイトの Sony_DualShock_4 の USB の記述子から、0x12 の項目と、その前の Report Size)
    const uint8_t ds4[] = {0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x85, 0x12, 0x06, 0x02, 0xFF, 0x09, 0x21, 0x95, 0x0F, 0xB1, 0x02};
    CHECK_EQ(hidFeatureReportSize(ds4, sizeof ds4, 0x12), 16u);
    const uint8_t push[] = {0x75, 0x08, 0x85, 0x09, 0xa4, 0x95, 0x13, 0xb1, 0x02};
    CHECK_EQ(hidFeatureReportSize(push, sizeof push, 0x09), 0u);
    // 中身 (アドレスは作ったもの)
    uint8_t r[20] = {0x09, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x08, 0x25, 0x00, 1, 2, 3, 4, 5, 6};
    BtAddr a, want;
    CHECK_EQ(BtAddr::parse("11:22:33:44:55:66", want), true);
    CHECK_EQ(sonyPadAddress(r, sizeof r, 0x09, a), true);
    CHECK_EQ(a == want, true);
    BtAddr keep = want;
    CHECK_EQ(sonyPadAddress(r, sizeof r, 0x12, keep), false);
    CHECK_EQ(sonyPadAddress(r, 6, 0x09, keep), false);
    memset(r + 1, 0, 6);
    CHECK_EQ(sonyPadAddress(r, sizeof r, 0x09, keep), false);
    memset(r + 1, 0xff, 6);
    CHECK_EQ(sonyPadAddress(r, sizeof r, 0x09, keep), false);
    CHECK_EQ(keep == want, true);
}

} // namespace

int main() {
    testSameAsBluetooth();
    testAssignment();
    testTouch(BT_PAD_DUALSENSE);
    testTouch(BT_PAD_DS4);
    testBtAfterUsb();
    testChangePad();
    testSwapWithMap();
    testUsbReport();
    testTraits();
    testAddress();
    return finish();
}
