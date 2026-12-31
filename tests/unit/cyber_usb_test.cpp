// src/platform/cyber_usb.h のテスト: USB の CYBER STICK (XE1AJ-USB) のレポートから、サイバースティックの軸とボタン、
// ふつうのジョイスティックのビットを作る。レポートの値は、Raspberry Pi 3 の Linux につないだ実物から取ったもの (#591)
#include <initializer_list>

#include "platform/cyber_usb.h"
#include "test_check.h"

namespace {

using platform::CyberUsbReport;
using platform::InputSink;

// hidraw で読んだ 7 バイト (ボタン 2 バイト、ハット、X、Y、Z、Rz) を、Circle が渡す形にする
CyberUsbReport fromRaw(const uint8_t r[7]) {
    CyberUsbReport v;
    v.buttons = (unsigned)(r[0] | r[1] << 8) & 0x1fffu;
    v.hat = r[2] & 15;
    v.naxes = 4;
    for (int i = 0; i < 4; i++) v.axis[i] = r[3 + i];
    return v;
}

void testDetect() {
    printf("detect\n");
    CHECK_EQ(platform::isCyberUsb(0x17a7, 0x0005), true);
    CHECK_EQ(platform::isCyberUsb(0x17a7, 0x0006), false);
    CHECK_EQ(platform::isCyberUsb(0x054c, 0x0005), false);
}

void testAnalogIdle() {
    printf("analog idle\n");
    static const uint8_t idle[7] = {0x00, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
    const InputSink::AnalogStick st = platform::cyberUsbAnalog(fromRaw(idle));
    CHECK_EQ(st.ch[0], 0x7b); // 上下 (Y)
    CHECK_EQ(st.ch[1], 0x86); // 左右 (X)
    CHECK_EQ(st.ch[3], 0x80); // オプションはいつも $80
    CHECK_EQ(st.buttons, 0);
}

void testAnalogButtons() {
    printf("analog buttons\n");
    static const struct {
        unsigned usb;
        uint16_t want;
    } kCases[] = {
        {1u << 0, InputSink::ANALOG_A},      {1u << 1, InputSink::ANALOG_B},     {1u << 2, InputSink::ANALOG_C},
        {1u << 3, InputSink::ANALOG_D},      {1u << 4, InputSink::ANALOG_E1},    {1u << 5, InputSink::ANALOG_E2},
        {1u << 6, InputSink::ANALOG_SELECT}, {1u << 7, InputSink::ANALOG_START},
    };
    for (const auto& c : kCases) {
        CyberUsbReport r;
        r.naxes = 4;
        r.buttons = c.usb;
        CHECK_EQ(platform::cyberUsbAnalog(r).buttons, c.want);
    }
    // 使っていないボタン (9〜13) は渡さない
    CyberUsbReport r;
    r.naxes = 4;
    r.buttons = 0x1f00;
    CHECK_EQ(platform::cyberUsbAnalog(r).buttons, 0);
}

void testAnalogAxes() {
    printf("analog axes\n");
    CyberUsbReport r;
    r.naxes = 4;
    r.axis[0] = 0x00; // 左いっぱい
    r.axis[1] = 0xff; // 手前いっぱい
    r.axis[2] = 0x80;
    r.axis[3] = 0x00;
    InputSink::AnalogStick st = platform::cyberUsbAnalog(r);
    CHECK_EQ(st.ch[1], 0x00);
    CHECK_EQ(st.ch[0], 0xff);
    CHECK_EQ(st.ch[2], 0x00); // スロットルを手前いっぱい (Rz が 0): 遅い
    r.axis[3] = 0xff;
    st = platform::cyberUsbAnalog(r);
    CHECK_EQ(st.ch[2], 0xff); // 奥いっぱい (Rz が 255): 速い
    // 軸が足りないレポートは中央のまま
    CyberUsbReport none;
    st = platform::cyberUsbAnalog(none);
    CHECK_EQ(st.ch[0], 0x80);
    CHECK_EQ(st.ch[1], 0x80);
    CHECK_EQ(st.ch[2], 0x80);
}

// 実物がまれに送る、中身の違うレポートは捨てる (START と SELECT が立っているので、渡すとリセットか保存になる)
void testInvalidReport() {
    printf("invalid report\n");
    static const uint8_t odd[7] = {0xc0, 0x46, 0x0b, 0x17, 0x80, 0xff, 0xff};
    const CyberUsbReport r = fromRaw(odd);
    CHECK_EQ(platform::cyberUsbReportValid(r.buttons, r.hat), false);
    CHECK_EQ(platform::cyberUsbReportValid(r.buttons), false); // ハットが分からなくても (SDL)、ボタンで分かる
    CHECK_EQ(platform::cyberUsbReportValid(0, 11), false);
    static const uint8_t idle[7] = {0x00, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
    const CyberUsbReport i = fromRaw(idle);
    CHECK_EQ(platform::cyberUsbReportValid(i.buttons, i.hat), true);
    CHECK_EQ(platform::cyberUsbReportValid(0xff, 8), true); // A〜START を全部押している
}

// 中身の違うレポートが 1 回混ざっても、保存にもリセットにもならない (ベアメタル版の CKernel::HandlePadState() と同じ順番:
// 使ってよいレポートだけを判定に渡す)。START か SELECT だけを押しているときも、何も押していないときも
void testInvalidReportCombo() {
    printf("invalid report and Start / Select\n");
    typedef platform::PadResetCombo C;
    static const uint8_t odd[7] = {0xc0, 0x46, 0x0b, 0x17, 0x80, 0xff, 0xff};
    for (const uint8_t held : {0x00, 0x40, 0x80}) { // なし、SELECT、START
        C combo;
        const uint8_t raw[7] = {held, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
        static const uint8_t idle[7] = {0x00, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
        auto feed = [&](const uint8_t* bytes, uint64_t ms) {
            const CyberUsbReport r = fromRaw(bytes);
            if (!platform::cyberUsbReportValid(r.buttons, r.hat)) return C::NONE; // 捨てる
            const platform::GamePadInput in = platform::cyberUsbPadInput(r);
            return combo.update(in.known, in.buttons, ms);
        };
        CHECK_EQ(feed(idle, 0), C::NONE);
        CHECK_EQ(feed(raw, 10), C::NONE);
        CHECK_EQ(feed(odd, 500), C::NONE);
        CHECK_EQ(feed(raw, 510), C::NONE);
        // そのあとの操作には影響しない
        const uint8_t both[7] = {0xc0, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
        CHECK_EQ(feed(both, 520), held == 0x40 ? C::SAVE : held == 0x80 ? C::RESET : C::UNCLEAR);
    }
    // 捨てる目印のない形で両方が一度に立っても、何も押していなければ、どちらにもならない
    C combo;
    combo.update(true, 0, 0);
    CHECK_EQ(combo.update(true, C::START_BITS | C::SELECT_BITS, 1000), C::UNCLEAR);
    CHECK_EQ(combo.update(true, 0, 1010), C::NONE);
}

// スティックの遊び (cyber_usb_deadzone=)。既定 12% は中央から 15 段まで $80。外は端が端のままになるよう伸ばす
void testDeadzone() {
    printf("deadzone\n");
    using platform::cyberUsbDeadzoneAxis;
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 + 15, 12), 0x80);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 - 15, 12), 0x80);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 + 16, 12), 0x81); // 境目の 1 つ外は $80 の隣 (跳ばない)
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 - 16, 12), 0x7f);
    CHECK_EQ(cyberUsbDeadzoneAxis(0xff, 12), 0xff);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x00, 12), 0x00);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x37, 0), 0x37); // 0 なら遊びなし
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 + 64, 50), 0x80);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 + 65, 50), 0x81);
    CHECK_EQ(cyberUsbDeadzoneAxis(0x80 - 65, 50), 0x7f);
    // どの遊びでも、境目の 1 つ外は $81 / $7F、端は $FF / $00
    for (int p = 1; p <= 50; p++) {
        const int dz = p * 128 / 100;
        CHECK_EQ(cyberUsbDeadzoneAxis((uint8_t)(0x80 + dz + 1), p), 0x81);
        CHECK_EQ(cyberUsbDeadzoneAxis((uint8_t)(0x80 - dz - 1), p), 0x7f);
        CHECK_EQ(cyberUsbDeadzoneAxis(0xff, p), 0xff);
        CHECK_EQ(cyberUsbDeadzoneAxis(0x00, p), 0x00);
    }
    CHECK_EQ(cyberUsbDeadzoneAxis(0xff, 99), 0xff); // 50% より大きい値は 50% として扱う
    // 単調に増える (どの遊びでも、値が逆に動かない)
    for (int p = 0; p <= 50; p++) {
        int prev = -1;
        for (int v = 0; v < 256; v++) {
            const int o = cyberUsbDeadzoneAxis((uint8_t)v, p);
            if (o < prev) {
                printf("  not monotonic at %d%% v=%d\n", p, v);
                failures++;
                break;
            }
            prev = o;
        }
    }
    // スティックの上下と左右にだけ入れる。スロットルには入れない
    CyberUsbReport r;
    r.naxes = 4;
    r.axis[0] = 0x86;
    r.axis[1] = 0x78;
    r.axis[3] = 0x84;
    const InputSink::AnalogStick st = platform::cyberUsbAnalog(r, 12);
    CHECK_EQ(st.ch[0], 0x80);
    CHECK_EQ(st.ch[1], 0x80);
    CHECK_EQ(st.ch[2], 0x84);
}

void testSdlAxis() {
    printf("sdl axis\n");
    CHECK_EQ(platform::cyberUsbAxis8(-32768), 0x00);
    CHECK_EQ(platform::cyberUsbAxis8(32767), 0xff);
    CHECK_EQ(platform::cyberUsbAxis8(0), 0x80);
    CHECK_EQ(platform::cyberUsbAxis8(-40000), 0x00);
}

void testDigital() {
    printf("digital\n");
    typedef InputSink S;
    // 手を離している (実物の値)
    static const uint8_t idle[7] = {0x00, 0x00, 0x08, 0x86, 0x7b, 0x80, 0x7c};
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(fromRaw(idle))), 0);
    // 手を離しても前後が $54 までずれていた実物の値: 方向にしない
    static const uint8_t rest[7] = {0x00, 0x00, 0x08, 0x86, 0x54, 0x80, 0x7e};
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(fromRaw(rest))), 0);
    // 軸の 1/4 と 3/4 が境目
    CyberUsbReport e;
    e.naxes = 4;
    e.axis[1] = 0x40;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(e)), 0);
    e.axis[1] = 0x3f;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(e)), S::JOY_UP);
    e.axis[1] = 0xbf;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(e)), 0);
    e.axis[1] = 0xc0;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(e)), S::JOY_DOWN);
    // ハット
    e.axis[1] = 0x80;
    e.hat = 2;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(e)), S::JOY_RIGHT);
    // 奥と左いっぱい、A
    CyberUsbReport r;
    r.naxes = 4;
    r.axis[0] = 0x00;
    r.axis[1] = 0x00;
    r.buttons = 1u << 0;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_UP | S::JOY_LEFT | S::JOY_A);
    // 手前と右いっぱい、B
    r.axis[0] = 0xff;
    r.axis[1] = 0xff;
    r.buttons = 1u << 1;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_DOWN | S::JOY_RIGHT | S::JOY_B);
    // C / D は連射のボタンにしない
    r.axis[0] = r.axis[1] = 0x80;
    r.buttons = (1u << 2) | (1u << 3);
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), 0);
    CHECK_EQ(platform::joystickTurboBits(platform::cyberUsbPadInput(r)), 0);
    // START と SELECT は、リセットと保存の判定に入る
    r.buttons = (1u << 6) | (1u << 7);
    const platform::GamePadInput in = platform::cyberUsbPadInput(r);
    platform::PadResetCombo combo;
    CHECK_EQ(combo.update(in.known, 0, 0), platform::PadResetCombo::NONE);
    CHECK_EQ(combo.update(in.known, in.buttons, 10), platform::PadResetCombo::UNCLEAR);
    CHECK_EQ(combo.update(in.known, 0, 20), platform::PadResetCombo::NONE);
    r.buttons = 1u << 6; // SELECT が先
    CHECK_EQ(combo.update(true, platform::cyberUsbPadInput(r).buttons, 30), platform::PadResetCombo::NONE);
    CHECK_EQ(combo.update(in.known, in.buttons, 80), platform::PadResetCombo::SAVE);
    CHECK_EQ(combo.update(in.known, 0, 90), platform::PadResetCombo::NONE);
    r.buttons = 1u << 7; // START が先
    CHECK_EQ(combo.update(true, platform::cyberUsbPadInput(r).buttons, 100), platform::PadResetCombo::NONE);
    CHECK_EQ(combo.update(in.known, in.buttons, 150), platform::PadResetCombo::RESET);
}

// 本体の MODE スイッチを DIGITAL にしたとき: USB はつなぎ直されず、軸が 0 / 128 / 255 の 3 つの値になる (実物の記録)。
// joy1=digital ではそのまま方向に、joy1=cyber では端と中央の値になる
void testDeviceDigitalMode() {
    printf("device digital mode\n");
    typedef InputSink S;
    CyberUsbReport r;
    r.naxes = 4;
    r.axis[0] = 128;
    r.axis[1] = 128;
    r.axis[3] = 128;
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), 0);
    r.axis[0] = 0; // 左
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_LEFT);
    r.axis[0] = 255; // 右
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_RIGHT);
    r.axis[0] = 128;
    r.axis[1] = 0; // 奥
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_UP);
    r.axis[1] = 255; // 手前
    CHECK_EQ(platform::joystickBits(platform::cyberUsbPadInput(r)), S::JOY_DOWN);
    r.axis[3] = 255; // スロットルの奥: アナログでは $FF
    CHECK_EQ(platform::cyberUsbAnalog(r).ch[2], 0xff);
    r.axis[3] = 0;
    CHECK_EQ(platform::cyberUsbAnalog(r).ch[2], 0x00);
}

// メニューを閉じたあと、スロットルを奥に置いたまま、スティックが中央からずれたままでも、ボタンを離せば抑えが解ける
// (platform::cyberUsbHold()。スロットルは、抑えている間もレバーの位置を渡す)
void testHold() {
    printf("hold\n");
    platform::CyberStickHold hold;
    static const uint8_t rest[7] = {0x00, 0x00, 0x08, 0x86, 0x54, 0x80, 0xf0}; // 前後が $54、スロットルが奥
    CyberUsbReport r = fromRaw(rest);
    InputSink::AnalogStick st = platform::cyberUsbAnalog(r);
    InputSink::AnalogStick out = platform::cyberUsbHold(hold, true, st); // メニューを開いている
    CHECK_EQ(hold.held(), true);
    CHECK_EQ(out.ch[0], 0x80);
    CHECK_EQ(out.ch[2], 0xf0);
    r.buttons = 1u << 1; // B を握ったまま閉じた
    st = platform::cyberUsbAnalog(r);
    out = platform::cyberUsbHold(hold, false, st);
    CHECK_EQ(hold.held(), true);
    CHECK_EQ(out.buttons, 0);
    CHECK_EQ(out.ch[0], 0x80);
    CHECK_EQ(out.ch[1], 0x80);
    CHECK_EQ(out.ch[2], 0xf0);
    r.buttons = 0; // 離した: そのままの値を渡す
    st = platform::cyberUsbAnalog(r);
    out = platform::cyberUsbHold(hold, false, st);
    CHECK_EQ(hold.held(), false);
    CHECK_EQ(out.ch[0], 0x54);
    CHECK_EQ(out.ch[1], 0x86);
    CHECK_EQ(out.ch[2], 0xf0);
    // 抑えていないときは、ボタンもそのまま
    r.buttons = 1u << 0;
    out = platform::cyberUsbHold(hold, false, platform::cyberUsbAnalog(r));
    CHECK_EQ(out.buttons, InputSink::ANALOG_A);
}

} // namespace

int main() {
    testDetect();
    testAnalogIdle();
    testAnalogButtons();
    testAnalogAxes();
    testInvalidReport();
    testInvalidReportCombo();
    testDeadzone();
    testSdlAxis();
    testDigital();
    testDeviceDigitalMode();
    testHold();
    return finish();
}
