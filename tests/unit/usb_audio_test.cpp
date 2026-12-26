// USB の音の出力の、機種によらない部分 (platform/usb_audio.h、#650) のテスト。
// ディスクリプタは、仕様 (USB Audio Class 1.0 / 2.0) の形に合わせてここで組み立てる
#include "platform/usb_audio.h"
#include "test_check.h"

#include <initializer_list>
#include <string.h>

using namespace platform;

namespace {

struct Desc {
    uint8_t b[1024];
    size_t n = 0;
    Desc() { add({9, 2, 0, 0, 2, 1, 0, 0x80, 50}); }
    size_t add(std::initializer_list<int> v) {
        const size_t at = n;
        for (int x : v) b[n++] = (uint8_t)x;
        return at;
    }
    void iface(int num, int alt, int eps, int cls, int sub, int proto) { add({9, 4, num, alt, eps, cls, sub, proto, 0}); }

    // UAC 1.0: USB の入力 (1) → 音量 (2) → スピーカー (3)
    void uac1Control() {
        iface(0, 0, 0, 1, 1, 0);
        add({9, 0x24, 1, 0, 1, 40, 0, 1, 1});
        add({12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0});
        add({10, 0x24, 6, 2, 1, 1, 0x01, 0x02, 0x02, 0}); // 全体に消音、左右に音量
        add({9, 0x24, 3, 3, 0x01, 0x03, 0, 2, 0});
    }
    void uac1Alt(int num, int alt, int ch, int bytes, int bits, std::initializer_list<int> rates, int maxPacket, int attr = 0x09,
                 int synch = 0, int interval = 1, int epAttr = 1) {
        iface(num, alt, synch ? 2 : 1, 1, 2, 0);
        add({7, 0x24, 1, 1, 1, 1, 0});
        add({8 + 3 * (int)rates.size(), 0x24, 2, 1, ch, bytes, bits, (int)rates.size()});
        for (int r : rates) add({r & 255, r >> 8 & 255, r >> 16});
        add({9, 5, 0x01, attr, maxPacket & 255, maxPacket >> 8, interval, 0, synch});
        add({7, 0x25, 1, epAttr, 0, 0, 0});
        if (synch) add({9, 5, synch, 0x01, 3, 0, 1, 5, 0});
    }
    // UAC 2.0: 時計の選択器 (10) に、時計 11 と 12。USB の入力 (1) → 音量 (2) → 出力 (3)
    void uac2Control() {
        iface(0, 0, 0, 1, 1, 0x20);
        add({9, 0x24, 1, 0, 2, 8, 90, 0, 0});
        add({8, 0x24, 0x0a, 11, 1, 1, 0, 0});    // 周波数は読めるだけ
        add({8, 0x24, 0x0a, 12, 3, 7, 0, 0});    // 設定できる
        add({9, 0x24, 0x0b, 10, 2, 11, 12, 3, 0});
        add({17, 0x24, 2, 1, 0x01, 0x01, 0, 10, 2, 3, 0, 0, 0, 0, 0, 0, 0});
        add({18, 0x24, 6, 2, 1, 0x03, 0, 0, 0, 0x0c, 0, 0, 0, 0x0c, 0, 0, 0, 0}); // 全体に消音、左右に音量
        add({12, 0x24, 3, 3, 0x01, 0x03, 0, 2, 10, 0, 0, 0});
    }
    void uac2Alt(int num, int alt, int ch, int bytes, int bits, int maxPacket, int interval, bool feedback, int formats = 1) {
        iface(num, alt, feedback ? 2 : 1, 1, 2, 0x20);
        add({16, 0x24, 1, 1, 0, 1, formats, 0, 0, 0, ch, 3, 0, 0, 0, 0});
        add({6, 0x24, 2, 1, bytes, bits});
        add({7, 5, 0x01, feedback ? 0x05 : 0x09, maxPacket & 255, maxPacket >> 8, interval});
        add({8, 0x25, 1, 0, 0, 0, 0, 0});
        if (feedback) add({7, 5, 0x81, 0x11, 4, 0, 4});
    }
};

UsbAudioReject best(const Desc& d, int num, bool hs, UsbAudioFormat& f) {
    UsbAudioReject why;
    const bool ok = bestUsbAudio(d.b, d.n, (uint8_t)num, hs, f, why);
    CHECK_EQ(ok, why == UsbAudioReject::NONE);
    return why;
}

void testUac1() {
    printf("uac1\n");
    Desc d;
    d.uac1Control();
    d.iface(1, 0, 0, 1, 2, 0);
    d.uac1Alt(1, 1, 2, 3, 24, {44100, 48000}, 294);
    d.uac1Alt(1, 2, 2, 2, 16, {44100, 48000}, 196);
    d.uac1Alt(1, 3, 1, 2, 16, {48000}, 100);
    UsbAudioFormat f;
    CHECK_EQ((int)best(d, 1, false, f), (int)UsbAudioReject::NONE);
    CHECK_EQ(f.alternate, 2); // 16 ビットのステレオ
    CHECK_EQ(f.controlInterface, 0);
    CHECK_EQ(f.uac2, false);
    CHECK_EQ(f.channels, 2);
    CHECK_EQ(f.bytes, 2);
    CHECK_EQ(f.rateControl, true);
    CHECK_EQ(f.endpoint, 1);
    CHECK_EQ(f.feedback, 0);
    CHECK_EQ(f.packetsPerSecond, 1000);
    CHECK_EQ(f.maxFrames(), 49);
    CHECK_EQ(d.b[f.endpointOffset + 1], 5);
    CHECK_EQ(d.b[f.endpointOffset + 2], 0x01);
    CHECK_EQ(f.terminalLink, 1);

    UsbAudioTopology t(d.b, d.n, 0, false);
    uint8_t units[4];
    CHECK_EQ(t.featureUnits(1, units, 4), 1);
    CHECK_EQ(units[0], 2);
    CHECK_EQ(t.hasMute(2, 0), true);
    CHECK_EQ(t.hasVolume(2, 0), false);
    CHECK_EQ(t.hasVolume(2, 1), true);
    CHECK_EQ(t.hasVolume(2, 2), true);
    CHECK_EQ(t.hasVolume(2, 3), false); // ディスクリプタの外
    CHECK_EQ(t.featureUnits(9, units, 4), 0);
    CHECK_EQ(t.clockOf(1), 0);
}

void testUac1Feedback() {
    printf("uac1 feedback\n");
    Desc d;
    d.uac1Control();
    d.uac1Alt(1, 1, 2, 3, 24, {48000}, 300, 0x05, 0x81);
    UsbAudioFormat f;
    CHECK_EQ((int)best(d, 1, false, f), (int)UsbAudioReject::NONE); // 24 ビットだけの DAC
    CHECK_EQ(f.bytes, 3);
    CHECK_EQ(f.feedback, 0x81);
    CHECK_EQ(d.b[f.feedbackOffset + 2], 0x81);
    // 同じ形でも、機器の時計で動く形式 (asynchronous) でなければフィードバックは読まない
    Desc a;
    a.uac1Alt(1, 1, 2, 3, 24, {48000}, 300, 0x09, 0x81);
    CHECK_EQ((int)best(a, 1, false, f), (int)UsbAudioReject::NONE);
    CHECK_EQ(f.feedback, 0);
}

void testRejects() {
    printf("rejects\n");
    UsbAudioFormat f;
    auto one = [&](int ch, int bytes, int bits, std::initializer_list<int> rates, int mps, int interval = 1, int epAttr = 1) {
        Desc d;
        d.uac1Alt(1, 1, ch, bytes, bits, rates, mps, 0x09, 0, interval, epAttr);
        return (int)best(d, 1, false, f);
    };
    CHECK_EQ(one(2, 2, 16, {48000}, 192), (int)UsbAudioReject::NONE);
    CHECK_EQ(one(2, 2, 16, {44100}, 180), (int)UsbAudioReject::RATE);
    CHECK_EQ(one(2, 1, 8, {48000}, 96), (int)UsbAudioReject::FORMAT);
    CHECK_EQ(one(9, 2, 16, {48000}, 1000), (int)UsbAudioReject::FORMAT);
    CHECK_EQ(one(2, 2, 24, {48000}, 192), (int)UsbAudioReject::FORMAT); // 2 バイトに 24 ビットは入らない
    CHECK_EQ(one(2, 2, 16, {48000}, 191), (int)UsbAudioReject::PACKET);
    CHECK_EQ(one(2, 2, 16, {48000}, 192, 2), (int)UsbAudioReject::PACKET);
    CHECK_EQ(one(2, 2, 16, {48000}, 192, 1, 0x80), (int)UsbAudioReject::PACKET);
    // 周波数を範囲で書く機器 (数が 0)
    for (int hi : {96000, 47999}) {
        Desc d;
        d.iface(1, 1, 1, 1, 2, 0);
        d.add({7, 0x24, 1, 1, 1, 1, 0});
        d.add({14, 0x24, 2, 1, 2, 2, 16, 0, 0x40, 0x1f, 0, hi & 255, hi >> 8 & 255, hi >> 16});
        d.add({9, 5, 0x01, 0x09, 0x80, 1, 1, 0, 0});
        CHECK_EQ((int)best(d, 1, false, f), (int)(hi == 96000 ? UsbAudioReject::NONE : UsbAudioReject::RATE));
    }
    // マイク (送る口がない)
    Desc m;
    m.iface(2, 0, 0, 1, 2, 0);
    m.iface(2, 1, 1, 1, 2, 0);
    m.add({7, 0x24, 1, 5, 1, 1, 0});
    m.add({11, 0x24, 2, 1, 1, 2, 16, 1, 0x80, 0xbb, 0});
    m.add({9, 5, 0x82, 0x05, 100, 0, 1, 0, 0});
    CHECK_EQ((int)best(m, 2, false, f), (int)UsbAudioReject::NOT_OUTPUT);
    CHECK_EQ((int)best(m, 7, false, f), (int)UsbAudioReject::NOT_OUTPUT);
    // 圧縮した形式、浮動小数点
    Desc c;
    c.uac2Alt(1, 1, 2, 4, 32, 512, 1, false, 4);
    CHECK_EQ((int)best(c, 1, true, f), (int)UsbAudioReject::NOT_PCM);
}

void testUac2() {
    printf("uac2\n");
    Desc d;
    d.uac2Control();
    d.iface(1, 0, 0, 1, 2, 0x20);
    d.uac2Alt(1, 1, 2, 4, 32, 392, 1, true);
    d.uac2Alt(1, 2, 2, 4, 24, 392, 1, true);
    d.uac2Alt(1, 3, 8, 4, 24, 1024, 1, true);
    UsbAudioFormat f;
    CHECK_EQ((int)best(d, 1, true, f), (int)UsbAudioReject::NONE);
    CHECK_EQ(f.alternate, 1);
    CHECK_EQ(f.uac2, true);
    CHECK_EQ(f.bytes, 4);
    CHECK_EQ(f.feedback, 0x81);
    CHECK_EQ(f.packetsPerSecond, 8000);
    CHECK_EQ(f.maxFrames(), 49);

    UsbAudioTopology t(d.b, d.n, 0, true);
    CHECK_EQ(t.clockOf(1), 10);
    CHECK_EQ(t.clockOf(3), 10);
    CHECK_EQ(t.clockSelectorPins(10), 2);
    CHECK_EQ(t.clockSelectorPins(11), 0);
    CHECK_EQ(t.clockSelectorInput(10, 1), 11);
    CHECK_EQ(t.clockSelectorInput(10, 2), 12);
    CHECK_EQ(t.clockSelectorInput(10, 3), 0);
    CHECK_EQ(t.clockSettable(11), false);
    CHECK_EQ(t.clockSettable(12), true);
    uint8_t units[4];
    CHECK_EQ(t.featureUnits(1, units, 4), 1);
    CHECK_EQ(t.hasMute(2, 0), true);
    CHECK_EQ(t.hasVolume(2, 0), false);
    CHECK_EQ(t.hasVolume(2, 1), true);
    CHECK_EQ(t.hasMute(2, 1), false);
    CHECK_EQ(t.hasVolume(2, 3), false);

    // 1ms ごとの High Speed (bInterval 4)
    Desc s;
    s.uac2Alt(1, 1, 2, 2, 16, 200, 4, false);
    CHECK_EQ((int)best(s, 1, true, f), (int)UsbAudioReject::NONE);
    CHECK_EQ(f.packetsPerSecond, 1000);
}

// 実際の機器 (Yamaha AG06MK2、High Speed) のディスクリプタ。音量の部品がなく、フィードバックは 16ms に 1 回
void testAg06mk2() {
    printf("AG06MK2\n");
    Desc d;
    d.n = 0;
    d.add({9, 2, 0x15, 0x01, 4, 1, 0, 0xc0, 250});
    d.add({8, 11, 0, 3, 1, 0, 0x20, 0});
    d.iface(0, 0, 0, 1, 1, 0x20);
    d.add({9, 0x24, 1, 0, 2, 8, 0x4b, 0, 0});
    d.add({8, 0x24, 0x0a, 41, 3, 7, 0, 0});
    d.add({17, 0x24, 2, 1, 0x01, 0x01, 0, 41, 2, 0, 0, 0, 0, 0, 0, 0, 0});
    d.add({12, 0x24, 3, 18, 0x01, 0x03, 0, 1, 41, 0, 0, 5});
    d.add({17, 0x24, 2, 3, 0x01, 0x02, 0, 41, 2, 0, 0, 0, 0, 0, 0, 0, 4});
    d.add({12, 0x24, 3, 20, 0x01, 0x01, 0, 3, 41, 0, 0, 0});
    d.iface(1, 0, 0, 1, 2, 0x20);
    d.iface(1, 1, 2, 1, 2, 0x20);
    d.add({16, 0x24, 1, 1, 0, 1, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0});
    d.add({6, 0x24, 2, 1, 4, 24});
    d.add({7, 5, 0x01, 0x05, 0xc8, 0, 1});
    d.add({8, 0x25, 1, 0, 0, 0, 0, 0});
    d.add({7, 5, 0x81, 0x11, 4, 0, 8});
    d.iface(2, 0, 0, 1, 2, 0x20);
    d.iface(2, 1, 1, 1, 2, 0x20);
    d.add({16, 0x24, 1, 20, 0, 1, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0});
    d.add({6, 0x24, 2, 1, 4, 24});
    d.add({7, 5, 0x82, 0x05, 0xc8, 0, 1});
    d.add({8, 0x25, 1, 0, 0, 0, 0, 0});
    d.iface(3, 0, 2, 1, 3, 0);
    d.add({7, 0x24, 1, 0, 1, 0x32, 0});
    d.add({6, 0x24, 2, 1, 1, 0});
    d.add({9, 0x24, 3, 1, 2, 1, 1, 1, 0});
    d.add({9, 5, 0x03, 2, 0, 2, 0, 0, 0});
    d.add({5, 0x25, 1, 1, 1});
    d.add({9, 5, 0x83, 2, 0, 2, 0, 0, 0});
    d.add({5, 0x25, 1, 1, 2});
    CHECK_EQ(d.n, 0x115); // wTotalLength
    UsbAudioFormat f;
    CHECK_EQ((int)best(d, 1, true, f), (int)UsbAudioReject::NONE);
    CHECK_EQ(f.alternate, 1);
    CHECK_EQ(f.controlInterface, 0);
    CHECK_EQ(f.channels, 2);
    CHECK_EQ(f.bytes, 4);
    CHECK_EQ(f.bits, 24);
    CHECK_EQ(f.packetsPerSecond, 8000);
    CHECK_EQ(f.maxFrames(), 25);
    CHECK_EQ(f.endpoint, 0x01);
    CHECK_EQ(f.feedback, 0x81);
    CHECK_EQ(f.feedbackPackets, 1);
    CHECK_EQ(d.b[f.feedbackOffset + 2], 0x81);
    CHECK_EQ((int)best(d, 2, true, f), (int)UsbAudioReject::NOT_OUTPUT); // 録音
    CHECK_EQ((int)best(d, 3, true, f), (int)UsbAudioReject::NOT_OUTPUT); // MIDI
    UsbAudioTopology t(d.b, d.n, 0, true);
    CHECK_EQ(t.clockOf(1), 41);
    CHECK_EQ(t.clockSelectorPins(41), 0);
    CHECK_EQ(t.clockSettable(41), true);
    uint8_t units[4];
    CHECK_EQ(t.featureUnits(1, units, 4), 0);

    // 読む数は、およそ 8ms 分
    CHECK_EQ(usbAudioFeedbackPackets(1, true), 8);
    CHECK_EQ(usbAudioFeedbackPackets(4, true), 8);
    CHECK_EQ(usbAudioFeedbackPackets(5, true), 4);
    CHECK_EQ(usbAudioFeedbackPackets(7, true), 1);
    CHECK_EQ(usbAudioFeedbackPackets(0, true), 8);
    CHECK_EQ(usbAudioFeedbackPackets(255, true), 1);
    CHECK_EQ(usbAudioFeedbackPackets(1, false), 8);
    CHECK_EQ(usbAudioFeedbackPackets(3, false), 2);
}

// エンドポイントの番地とパケットの大きさ。壊れた値を通すと、置き場や Circle の配列の外に書く
void testEndpoints() {
    printf("endpoints\n");
    UsbAudioFormat f;
    size_t out = 0, in = 0;
    auto make = [&](bool hs) {
        Desc d;
        if (hs) d.uac2Alt(1, 1, 2, 4, 32, 392, 1, true);
        else d.uac1Alt(1, 1, 2, 3, 24, {48000}, 300, 0x05, 0x81);
        CHECK_EQ((int)best(d, 1, hs, f), (int)UsbAudioReject::NONE);
        CHECK_EQ(f.feedback, 0x81);
        out = f.endpointOffset;
        in = f.feedbackOffset;
        return d;
    };
    for (bool hs : {false, true}) {
        const Desc good = make(hs);
        for (int a = 0; a < 256; a++) {
            const bool ok = (a & 0x70) == 0 && (a & 15) != 0;
            CHECK_EQ(usbAudioEndpointOk((uint8_t)a), ok);
            Desc d = good;
            d.b[out + 2] = (uint8_t)a;
            UsbAudioReject why = best(d, 1, hs, f);
            CHECK_EQ(why == UsbAudioReject::NONE, ok && a < 0x80);
            if (!ok) CHECK_EQ((int)why, (int)UsbAudioReject::BROKEN);
            d = good;
            d.b[in + 2] = (uint8_t)a;
            why = best(d, 1, hs, f);
            CHECK_EQ(why == UsbAudioReject::NONE, ok);
            if (ok && hs) CHECK_EQ(f.feedback, a >= 0x80 ? a : 0);
        }
        const int need = hs ? 4 : 3, limit = hs ? 1024 : 1023;
        for (int size : {0, need - 1, need, 64, limit, limit + 1, 1025, 2047}) {
            Desc d = good;
            d.b[in + 4] = (uint8_t)size;
            d.b[in + 5] = (uint8_t)(size >> 8);
            CHECK_EQ((int)best(d, 1, hs, f), (int)(size > limit ? UsbAudioReject::PACKET : UsbAudioReject::NONE));
            if (size <= limit) {
                CHECK_EQ(f.feedback, size < need ? 0 : 0x81);
                CHECK_EQ((unsigned)size * f.feedbackPackets <= USB_AUDIO_FEEDBACK_BYTES, true);
            }
            d = good;
            d.b[out + 4] = (uint8_t)size;
            d.b[out + 5] = (uint8_t)(size >> 8);
            CHECK_EQ(best(d, 1, hs, f) == UsbAudioReject::NONE, size <= limit && size >= (hs ? 64 : 288));
        }
    }
}

void testFeedbackValue() {
    printf("feedback value\n");
    uint8_t b[8 * 4];
    const auto clear = [&] { memset(b, USB_AUDIO_FEEDBACK_EMPTY, sizeof b); };
    const auto put = [&](int p, uint32_t v, int n) {
        for (int i = 0; i < n; i++) b[4 * p + i] = (uint8_t)(v >> (8 * i));
    };
    clear();
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, true), 0); // 何も届かない
    put(0, 0x60001, 4);
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, true), 0x60001); // はじめのパケットだけ届いた
    put(1, 0x60002, 4);
    put(2, 0x60003, 4);
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, true), 0x60003);
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 4, true), 0x60002); // 最後のパケットが失敗した
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 6, true), 0x60001);
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 7, true), 0);
    clear();
    put(0, 0x60001, 4);
    put(1, 0x60002, 3); // 途中のパケットが短い
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, true), 0x60001);
    // 8ms に 1 度だけ答える Full Speed の機器: どこで答えても、ほかの 7 つが失敗でも使う
    for (int p = 0; p < 8; p++) {
        clear();
        put(p, 0x0c0000 + p, 3);
        CHECK_EQ(usbAudioFeedbackValue(b, 4, 8, 0xff & ~(1u << p), false), 0x0c0000 + p);
        CHECK_EQ(usbAudioFeedbackValue(b, 4, 8, 0xff, false), 0);
    }
    clear();
    put(1, 0x0c0000, 2); // 短い
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, false), 0);
    CHECK_EQ(usbAudioFeedbackValue(b, 2, 3, 0, false), 0); // 値が入らない大きさ
    memset(b, 0, sizeof b); // 0 を返す機器
    CHECK_EQ(usbAudioFeedbackValue(b, 4, 3, 0, true), 0);
}

// 設定にかける時間。要求ごとに間に合っても、合計は上限を超えない
void testDeadline() {
    printf("deadline\n");
    UsbAudioDeadline d;
    CHECK_EQ(d.timeoutMs(5, 500, 50), 0);
    d.start(1000000, 650);
    CHECK_EQ(d.timeoutMs(1000000, 500, 50), 500);
    CHECK_EQ(d.timeoutMs(1200000, 500, 50), 450);
    CHECK_EQ(d.timeoutMs(1453000, 500, 200), 0); // 残り 197ms。なくてもよい設定は頼まない
    CHECK_EQ(d.timeoutMs(1453000, 500, 50), 190);
    CHECK_EQ(d.timeoutMs(1600000, 500, 50), 50);
    CHECK_EQ(d.timeoutMs(1600001, 500, 50), 0);
    CHECK_EQ(d.timeoutMs(9000000, 500, 50), 0);
    for (unsigned answer : {1u, 40u, 199u, 490u}) { // 要求のたびにこれだけかけて答える機器
        uint64_t t = 1000000;
        d.start(t, 650);
        for (int i = 0; i < 1000; i++) {
            const unsigned ms = d.timeoutMs(t, 500, 50);
            if (ms == 0) break;
            t += (uint64_t)(answer < ms ? answer : ms) * 1000;
        }
        CHECK_EQ(t <= 1650000, true);
    }
}

// 失敗ばかりの転送では、音が出ているとみなさない (本物と同じに、終わった転送を usbAudioTransferGood() で数えて渡す)
void testFailedTransfers() {
    printf("failed transfers\n");
    CHECK_EQ(usbAudioTransferGood(true, 0, 56), true);
    CHECK_EQ(usbAudioTransferGood(true, 27, 56), true);
    CHECK_EQ(usbAudioTransferGood(true, 28, 56), false);
    CHECK_EQ(usbAudioTransferGood(false, 0, 56), false);
    CHECK_EQ(usbAudioTransferGood(true, 1, 1), false);
    using R = UsbAudioRoute;
    const int dev = 0;
    // 失敗の仕方: 最後のパケットの失敗、途中のパケットばかりの失敗
    for (int kind = 0; kind < 2; kind++) {
        const auto done = [&](bool ok) { return ok ? usbAudioTransferGood(true, 0, 56) : usbAudioTransferGood(kind != 0, 55, 56); };
        R r;
        uint64_t t = 1000000;
        uint32_t good = 0;
        // 1 度も送れない: 切り替えず、3 回でやめる
        int starts = 0, switches = 0, stops = 0;
        for (int i = 0; i < 2000; i++) {
            const R::Action a = r.poll(t += 7000, true, &dev, good);
            if (a == R::START) starts++, r.started(t, good);
            switches += a == R::SWITCH;
            stops += a == R::STOP;
            good += done(false);
        }
        CHECK_EQ(starts, 3);
        CHECK_EQ(stops, 3);
        CHECK_EQ(switches, 0);
        CHECK_EQ(r.gaveUp(), true);
        // 鳴っている途中から失敗ばかりになる: 100ms ほどで、もとの出力に戻す
        R q;
        CHECK_EQ(q.poll(t += 7000, true, &dev, good), R::START);
        good += done(true);
        CHECK_EQ(q.poll(t += 7000, true, &dev, good), R::SWITCH);
        for (int i = 0; i < 200; i++) {
            good += done(i % 10 == 0); // ときどき送れれば続ける
            CHECK_EQ(q.poll(t += 7000, true, &dev, good), R::NOTHING);
        }
        int n = 0;
        do good += done(false), n++;
        while (q.poll(t += 7000, true, &dev, good) == R::NOTHING && n < 100);
        CHECK_EQ(q.state(), R::IDLE);
        CHECK_EQ(n <= 15, true);
    }
}

void testSlowStart() {
    printf("slow start\n");
    using R = UsbAudioRoute;
    const int dev = 0;
    R r;
    uint64_t t = 1000000;
    CHECK_EQ(r.poll(t, true, &dev, 0), R::START);
    r.started(t += 640000, 0); // 機器の設定に 640ms かかった
    CHECK_EQ(r.poll(t += 1000, true, &dev, 0), R::NOTHING);
    CHECK_EQ(r.poll(t += 98000, true, &dev, 0), R::NOTHING);
    CHECK_EQ(r.poll(t += 500, true, &dev, 1), R::SWITCH);
    CHECK_EQ(r.stalls(), 0);
    // 転送を取り消せなかった機器は、やり直さない。挿し直せば始める
    CHECK_EQ(r.poll(t += 100000, true, &dev, 1), R::STOP);
    CHECK_EQ(r.poll(t += 1000000, true, &dev, 1), R::START);
    r.startFailed(t, true);
    CHECK_EQ(r.gaveUp(), true);
    CHECK_EQ(r.poll(t += 60000000, true, &dev, 1), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, nullptr, 0), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, &dev, 0), R::START);
}

// 制御転送と音の置き場が、どこに確保されても、確保した中に収まり、64KB の境界をまたがない
void testAlign() {
    printf("align\n");
    for (unsigned size : {512u, USB_AUDIO_BUFFER_BYTES}) {
        for (uintptr_t block = 0x20000 - 2 * size - 64; block <= 0x20000 + 64; block++) {
            const uintptr_t a = usbAudioAlign(block, size);
            CHECK_EQ(a >= block && a + size <= block + 2 * size, true);
            CHECK_EQ(a >> 16, (a + size - 1) >> 16);
        }
    }
    CHECK_EQ(usbAudioAlign(0x1ff80, 512), 0x20000);
    CHECK_EQ(usbAudioAlign(0x1fe00, 512), 0x1fe00);
}

// START のあと、新しい転送を出す前に、前の転送が正常に終わっても、USB に切り替えない。やり直しの回数も戻さない
void testLateCompletion() {
    printf("late completion\n");
    using R = UsbAudioRoute;
    const int dev = 0;
    R r;
    uint64_t t = 1000000;
    uint32_t good = 5;
    int starts = 0;
    for (int i = 0; i < 2000; i++) {
        const R::Action a = r.poll(t += 7000, true, &dev, good);
        CHECK_EQ(a == R::SWITCH, false);
        if (a == R::START) {
            starts++;
            good++;             // 取り消す前に、前の転送が終わった
            r.started(t, good); // 新しい転送を出す直前の数
        }
    }
    CHECK_EQ(starts, 3);
    CHECK_EQ(r.gaveUp(), true);
    // 新しい転送を出したあと、started() を呼ぶ前に終わったものは数える
    R q;
    CHECK_EQ(q.poll(t, true, &dev, good), R::START);
    q.started(t, good);
    good++;
    CHECK_EQ(q.poll(t += 1000, true, &dev, good), R::SWITCH);
    // やり直しまでの時間
    R f;
    CHECK_EQ(f.poll(t, true, &dev, good), R::START);
    f.startFailed(t);
    CHECK_EQ(f.retrySeconds(), 1);
    CHECK_EQ(f.poll(t += 1000000, true, &dev, good), R::START);
    f.startFailed(t);
    CHECK_EQ(f.retrySeconds(), 2);
    CHECK_EQ(f.poll(t + 1999999, true, &dev, good), R::NOTHING);
    CHECK_EQ(f.poll(t + 2000000, true, &dev, good), R::START);
}

// off にしたとき、送りが終わってもフィードバックが残っていれば、口を閉じない。残ったまま on に戻したら、閉じない
void testPark() {
    printf("park\n");
    UsbAudioPark p;
    CHECK_EQ(p.poll(true, 1, false, false), false); // 頼んでいない
    p.request(1);
    CHECK_EQ(p.poll(true, 1, true, true), false);
    CHECK_EQ(p.poll(true, 1, false, true), false);
    CHECK_EQ(p.poll(true, 1, true, false), false);
    CHECK_EQ(p.poll(true, 1, false, false), true);
    CHECK_EQ(p.poll(true, 1, false, false), false); // 1 度だけ
    p.request(1);
    CHECK_EQ(p.poll(true, 1, false, true), false);
    p.cancel(); // on に戻した
    CHECK_EQ(p.poll(true, 1, false, false), false);
    p.request(1);
    CHECK_EQ(p.poll(true, 2, false, false), false); // 別の機器に替わった
    CHECK_EQ(p.poll(true, 1, false, false), false);
    // 止まった機器は、on の間は閉じない。off にしたら、転送が残っていても閉じる (呼ぶ側が取り消す)。1 度だけ
    p.leaveOpen(1);
    CHECK_EQ(p.poll(true, 1, true, true), false);
    CHECK_EQ(p.poll(false, 1, true, true), true);
    CHECK_EQ(p.poll(false, 1, false, false), false);
    p.leaveOpen(1);
    p.cancel(); // やり直した
    CHECK_EQ(p.poll(false, 1, false, false), false);
    p.leaveOpen(1);
    CHECK_EQ(p.poll(false, 2, false, false), false); // 別の機器に替わった
    CHECK_EQ(p.poll(false, 1, false, false), false);
}

void testBusy() {
    printf("interrupt time\n");
    UsbAudioBusy b;
    CHECK_EQ(b.take(), 0);
    b.add(1000, 1030);
    b.add(8000, 8050);
    CHECK_EQ(b.take(), 50);
    b.add(15000, 15040);
    b.add(15042, 15080); // 同じ割り込みで 2 つ
    b.add(22000, 22060);
    CHECK_EQ(b.take(), 80);
    CHECK_EQ(b.take(), 0);
}

// 鳴ってすぐ止まるのを繰り返す機器は、3 回でやめる。10 秒続けて鳴れば、それまでの回数を忘れる
void testRepeatedStalls() {
    printf("repeated stalls\n");
    using R = UsbAudioRoute;
    const int dev = 0;
    for (int seconds : {1, 9, 11}) {
        R r;
        uint64_t t = 1000000;
        uint32_t good = 0;
        int switches = 0;
        for (int i = 0; i < 50; i++) {
            int wait = 0;
            while (r.poll(t += 10000, true, &dev, good) != R::START && wait < 1000) wait++;
            if (r.gaveUp()) break;
            CHECK_EQ(wait < 210, true);
            r.started(t, good);
            CHECK_EQ(r.poll(t += 7000, true, &dev, ++good), R::SWITCH);
            switches++;
            for (int k = 0; k < seconds * 100; k++) CHECK_EQ(r.poll(t += 10000, true, &dev, ++good), R::NOTHING);
            CHECK_EQ(r.poll(t += 100000, true, &dev, good), R::STOP);
        }
        CHECK_EQ(switches, seconds < 10 ? 3 : 50);
        CHECK_EQ(r.gaveUp(), seconds < 10);
    }
    // 1 回分ずつ: 失敗 (fail)、または us だけ鳴ってから止まる。やめたかを返す
    struct Run {
        R r;
        uint64_t t = 1000000;
        uint32_t good = 0;
        const int dev = 0;
        void start() {
            CHECK_EQ(r.poll(t += 2000000, true, &dev, good), R::START);
        }
        bool fail() {
            start();
            r.startFailed(t);
            return r.gaveUp();
        }
        bool play(uint64_t us) {
            start();
            r.started(t, good);
            CHECK_EQ(r.poll(t += 7000, true, &dev, ++good), R::SWITCH);
            CHECK_EQ(r.poll(t += us, true, &dev, ++good), R::NOTHING); // 最後に送れたとき
            CHECK_EQ(r.poll(t += 100000, true, &dev, good), R::STOP);
            return r.gaveUp();
        }
    };
    constexpr uint64_t S10 = R::STABLE_US;
    { // ちょうど 10 秒で忘れる。1us 足りなければ忘れない
        Run a, b;
        CHECK_EQ(a.fail() || a.fail(), false);
        CHECK_EQ(a.play(S10 - 1), true);
        CHECK_EQ(b.fail() || b.fail(), false);
        CHECK_EQ(b.play(S10), false);
        CHECK_EQ(b.r.retrySeconds(), 1); // 1 回目の失敗から数え直す
        CHECK_EQ(b.fail(), false);
        CHECK_EQ(b.fail(), true);
    }
    { // 始められないのと、すぐ止まるのは、合わせて数える
        Run a, b;
        CHECK_EQ(a.fail(), false);
        CHECK_EQ(a.play(1000000), false);
        CHECK_EQ(a.fail(), true);
        CHECK_EQ(b.play(1000000), false);
        CHECK_EQ(b.fail(), false);
        CHECK_EQ(b.play(1000000), true);
    }
    { // 2 回失敗しても、10 秒より長く鳴れば、次に止まったのは 1 回目
        Run a;
        CHECK_EQ(a.play(1000000), false);
        CHECK_EQ(a.fail(), false);
        CHECK_EQ(a.play(S10 + 5000000), false);
        CHECK_EQ(a.play(1000000), false);
        CHECK_EQ(a.play(1000000), true);
    }
}

// 音量の部品を探す: 入力が輪になっていたり、同じ部品をいくつもの入力が指していても、すぐ終わる
void testTopologyLoops() {
    printf("topology loops\n");
    uint8_t units[4];
    for (int type : {4, 5}) { // 自分だけを 100 個の入力でつないだ MIXER_UNIT / SELECTOR_UNIT
        Desc d;
        d.iface(0, 0, 0, 1, 1, 0);
        d.add({10, 0x24, 6, 2, 3, 1, 1, 0, 0, 0});
        d.add({5 + 100, 0x24, type, 3, 100});
        for (int i = 0; i < 100; i++) d.add({3});
        CHECK_EQ(UsbAudioTopology(d.b, d.n, 0, false).featureUnits(1, units, 4), 0);
        d.b[d.n - 1] = 1; // 最後の入力だけがターミナル
        CHECK_EQ(UsbAudioTopology(d.b, d.n, 0, false).featureUnits(1, units, 4), 1);
    }
    // 60 段、それぞれが次の部品を 5 回ずつ指す。深くても着く
    Desc c;
    c.iface(0, 0, 0, 1, 1, 0);
    c.add({10, 0x24, 6, 2, 10, 1, 1, 0, 0, 0});
    for (int i = 10; i < 70; i++) {
        const int to = i == 69 ? 1 : i + 1;
        c.add({11, 0x24, 4, i, 5, to, to, to, to, to, 0});
    }
    CHECK_EQ(UsbAudioTopology(c.b, c.n, 0, false).featureUnits(1, units, 4), 1);
    CHECK_EQ(UsbAudioTopology(c.b, c.n, 0, false).featureUnits(9, units, 4), 0);
    // いちばん多い場合: 64 個の部品が、どれも 250 個の入力でほかのすべてを指す
    uint8_t* big = new uint8_t[9 + 64 * 255];
    const uint8_t iface[9] = {9, 4, 0, 0, 0, 1, 1, 0, 0};
    memcpy(big, iface, 9);
    for (int u = 0; u < 64; u++) {
        uint8_t* d = big + 9 + 255 * u;
        const bool fu = u >= 32;
        d[0] = 255, d[1] = 0x24, d[2] = fu ? 6 : 4, d[3] = (uint8_t)(u + 10), d[4] = fu ? 10 : 250;
        for (int i = 5; i < 255; i++) d[i] = fu ? 0 : (uint8_t)(10 + i % 32);
    }
    CHECK_EQ(UsbAudioTopology(big, 9 + 64 * 255, 0, false).featureUnits(1, units, 4), 0);
    delete[] big;
    // 同じ番号の、短い FEATURE_UNIT と正しいもの。長さの外 (d[5]) は読まない
    for (bool shortFirst : {true, false}) {
        Desc s;
        s.iface(0, 0, 0, 1, 1, 0);
        if (shortFirst) s.add({5, 0x24, 6, 2, 1});
        s.add({10, 0x24, 6, 2, 1, 1, 0x01, 0x02, 0x02, 0});
        if (!shortFirst) s.add({5, 0x24, 6, 2, 1});
        const UsbAudioTopology t(s.b, s.n, 0, false);
        CHECK_EQ(t.featureUnits(1, units, 4), 1);
        CHECK_EQ(t.hasMute(2, 0), !shortFirst);
        CHECK_EQ(t.hasVolume(2, 1), !shortFirst);
    }
    uint8_t* e = new uint8_t[14]; // 短いもので終わるとき (ASan で見る)
    const uint8_t tail[14] = {9, 4, 0, 0, 0, 1, 1, 0, 0, 5, 0x24, 6, 2, 1};
    memcpy(e, tail, 14);
    CHECK_EQ(UsbAudioTopology(e, 14, 0, false).hasMute(2, 0), false);
    CHECK_EQ(UsbAudioTopology(e, 14, 0, true).hasVolume(2, 0), false);
    delete[] e;
}

// どこで切れていても、長さがおかしくても、外を読まずに終わる (ASan で確かめられるよう、ちょうどの大きさに写す)
void testBroken() {
    printf("broken descriptors\n");
    Desc d;
    d.uac2Control();
    d.uac2Alt(1, 1, 2, 4, 32, 392, 1, true);
    d.uac1Alt(2, 1, 2, 2, 16, {48000}, 192);
    for (size_t n = 0; n <= d.n; n++) {
        uint8_t* p = new uint8_t[n + 1];
        memcpy(p + 1, d.b, n); // 終わりを確保した場所の終わりに合わせる
        for (int i = 1; i <= 2; i++) {
            UsbAudioFormat f;
            UsbAudioReject why;
            bestUsbAudio(p + 1, n, (uint8_t)i, i == 1, f, why);
        }
        UsbAudioTopology t(p + 1, n, 0, true);
        uint8_t units[4];
        t.featureUnits(1, units, 4);
        t.clockOf(1);
        delete[] p;
    }
    d.uac1Alt(2, 2, 2, 3, 24, {48000}, 300, 0x05, 0x82);
    uint32_t seed = 1;
    for (int k = 0; k < 60000; k++) {
        uint8_t* p = new uint8_t[d.n];
        memcpy(p, d.b, d.n);
        for (int j = 0; j <= k % 8; j++) {
            seed = seed * 1103515245 + 12345;
            p[(seed >> 8) % d.n] = (uint8_t)(seed >> 24);
        }
        for (int i = 1; i <= 2; i++) {
            UsbAudioFormat f;
            UsbAudioReject why;
            if (bestUsbAudio(p, d.n, (uint8_t)i, i == 1, f, why))
            {
                CHECK_EQ(f.maxFrames() >= 6 && f.frameBytes() * USB_AUDIO_MAX_FRAMES <= USB_AUDIO_BUFFER_BYTES, true);
                // baremetal/usb_audio.cpp が Circle に渡すもの
                CHECK_EQ(usbAudioEndpointOk(f.endpoint) && f.endpoint < 0x80 && f.maxPacket <= 1024, true);
                CHECK_EQ((size_t)f.endpointOffset + 7 <= d.n && p[f.endpointOffset + 1] == 5 && p[f.endpointOffset] >= 7, true);
                if (f.feedback != 0) {
                    const uint8_t* e = p + f.feedbackOffset;
                    CHECK_EQ((size_t)f.feedbackOffset + 7 <= d.n && e[1] == 5 && e[0] >= 7 && e[2] == f.feedback, true);
                    CHECK_EQ(usbAudioEndpointOk(f.feedback) && f.feedback > 0x80 && (e[3] & 3) == 1, true);
                    const unsigned size = (e[4] | e[5] << 8) & 0x7ff; // Circle の GetMaxPacketSize() と同じ
                    CHECK_EQ(size >= 3 && f.feedbackPackets >= 1 && size * f.feedbackPackets <= USB_AUDIO_FEEDBACK_BYTES, true);
                }
            }
        }
        for (bool uac2 : {false, true}) {
            UsbAudioTopology t(p, d.n, 0, uac2);
            uint8_t units[4];
            const int n = t.featureUnits(1, units, 4);
            for (int i = 0; i < n; i++)
                for (unsigned ch = 0; ch < 9; ch++) t.hasMute(units[i], ch), t.hasVolume(units[i], ch);
            const unsigned pins = t.clockSelectorPins(t.clockOf(1));
            for (unsigned i = 0; i <= pins; i++) t.throughMultiplier(t.clockSelectorInput(t.clockOf(1), i));
        }
        delete[] p;
    }
    // 入力が自分に戻る音量の部品でも止まる
    Desc loop;
    loop.iface(0, 0, 0, 1, 1, 0);
    loop.add({9, 0x24, 6, 2, 2, 1, 3, 3, 0});
    UsbAudioTopology t(loop.b, loop.n, 0, false);
    uint8_t units[4];
    CHECK_EQ(t.featureUnits(1, units, 4), 0);
}

void testConvert() {
    printf("convert\n");
    const int16_t in[4] = {0x1234, -2, -32768, 32767};
    uint8_t out[64];
    convertUsbAudio(in, 2, out, 2, 2);
    CHECK_EQ(memcmp(out, "\x34\x12\xfe\xff\x00\x80\xff\x7f", 8), 0);
    convertUsbAudio(in, 2, out, 2, 3);
    CHECK_EQ(memcmp(out, "\0\x34\x12\0\xfe\xff\0\x00\x80\0\xff\x7f", 12), 0);
    convertUsbAudio(in, 1, out, 2, 4);
    CHECK_EQ(memcmp(out, "\0\0\x34\x12\0\0\xfe\xff", 8), 0);
    convertUsbAudio(in, 1, out, 4, 2);
    CHECK_EQ(memcmp(out, "\x34\x12\xfe\xff\0\0\0\0", 8), 0);
    convertUsbAudio(in, 2, out, 1, 2); // (0x1234 - 2) / 2 = 0x919、(-32768 + 32767) / 2 = -1
    CHECK_EQ(memcmp(out, "\x19\x09\xff\xff", 4), 0);
    CHECK_EQ((unsigned)usbAudioVolume(-0x4000, 0x0600), 0);
    CHECK_EQ(usbAudioVolume(-0x4000, -0x100) == -0x100, true);
    CHECK_EQ(usbAudioVolume(0x100, 0x600) == 0x100, true);
}

UsbAudioFormat stereo16(int pps, int maxPacket) {
    UsbAudioFormat f;
    f.channels = f.bytes = 2;
    f.packetsPerSecond = (uint16_t)pps;
    f.maxPacket = (uint16_t)maxPacket;
    return f;
}

void testPacer() {
    printf("pacer\n");
    UsbAudioPacer p;
    p.start(stereo16(1000, 196), false);
    for (int i = 0; i < 100; i++) CHECK_EQ(p.next(), 48);
    CHECK_EQ(p.hz(), 48000);
    // Full Speed のフィードバック (10.14)。48.0048 / フレーム = 100ppm 速い機器
    CHECK_EQ(p.feedback((uint32_t)(48.0048 * 16384 + 0.5), 3), true);
    CHECK_EQ(p.hz() >= 48004 && p.hz() <= 48006, true);
    unsigned sum = 0;
    for (int i = 0; i < 100000; i++) {
        const unsigned n = p.next();
        CHECK_EQ(n == 48 || n == 49, true);
        sum += n;
    }
    CHECK_EQ(sum >= 4800470 && sum <= 4800490, true);
    // 使わない値: 0、短すぎる、離れすぎ (44.1kHz は -8%、入る。72 は +50%)
    const uint32_t before = p.hz();
    CHECK_EQ(p.feedback(0, 3), false);
    CHECK_EQ(p.feedback(48 << 14, 2), false);
    CHECK_EQ(p.feedback((uint32_t)(68.0 * 16384), 3), false);
    CHECK_EQ(p.hz(), before);

    // High Speed、125us ごと (16.16)
    p.start(stereo16(8000, 392), true);
    for (int i = 0; i < 100; i++) CHECK_EQ(p.next(), 6);
    CHECK_EQ(p.feedback(6 << 16, 4), true);
    CHECK_EQ(p.hz(), 48000);
    CHECK_EQ(p.feedback(6 << 14, 4), true); // 10.14 で返す機器
    CHECK_EQ(p.hz(), 48000);
    CHECK_EQ(p.feedback((uint32_t)(5.9994 * 65536), 4), true);
    sum = 0;
    for (int i = 0; i < 80000; i++) sum += p.next();
    CHECK_EQ(sum >= 479940 && sum <= 479960, true);
    // High Speed、1ms ごと。フィードバックはマイクロフレームの分
    p.start(stereo16(1000, 200), true);
    CHECK_EQ(p.next(), 48);
    CHECK_EQ(p.feedback(6 << 16, 4), true);
    CHECK_EQ(p.hz(), 48000);
    CHECK_EQ(p.next(), 48);
    // どんな値でも、1 つの転送は置き場に入り、空のパケットは作らない
    uint32_t v = 1;
    for (int pps : {1000, 2000, 4000, 8000}) {
        p.start(stereo16(pps, 1023), pps != 1000);
        for (int k = 0; k < 50000; k++) {
            v = v * 1103515245 + 12345;
            p.feedback(v >> (k % 20), 3 + (k & 1));
            unsigned frames = 0;
            for (unsigned i = 0; i < pps * USB_AUDIO_URB_MS / 1000; i++) {
                const unsigned n = p.next();
                if (n == 0) CHECK_EQ(n, 1);
                frames += n;
            }
            if (frames > USB_AUDIO_MAX_FRAMES) CHECK_EQ(frames, USB_AUDIO_MAX_FRAMES);
        }
    }
    // パケットに入る分より多くは送らない
    p.start(stereo16(1000, 192), false);
    CHECK_EQ(p.feedback((uint32_t)(48.5 * 16384), 3), true);
    for (int i = 0; i < 10; i++) CHECK_EQ(p.next(), 48);
}

void testRouter() {
    printf("router\n");
    struct Source : AudioSource {
        int frames = 0;
        void readAudio(int16_t* out, int n) override {
            frames += n;
            for (int i = 0; i < n; i++) out[2 * i] = 6400, out[2 * i + 1] = -6400;
        }
    } src;
    AudioRouter r(&src);
    int16_t b[2 * 64];
    r.base.readAudio(b, 64);
    CHECK_EQ(src.frames, 64);
    CHECK_EQ(b[0], 6400);
    r.usb.readAudio(b, 64);
    CHECK_EQ(src.frames, 64); // 読むのは片方だけ
    CHECK_EQ(b[0], 0);
    r.setUsb(true);
    r.usb.readAudio(b, 10);
    CHECK_EQ(src.frames, 74);
    r.base.readAudio(b, 64); // もとの出力は、最後の値から 0 に近づく
    CHECK_EQ(src.frames, 74);
    CHECK_EQ(b[0] < 6400 && b[0] > 6200, true);
    CHECK_EQ(b[1] == -b[0], true);
    for (int i = 0; i < 63; i++) CHECK_EQ(b[2 * i + 2] < b[2 * i], true);
    for (int k = 0; k < 10; k++) r.base.readAudio(b, 64);
    CHECK_EQ(b[126], 0);
    CHECK_EQ(b[127], 0);
    r.setUsb(false);
    r.base.readAudio(b, 1);
    CHECK_EQ(b[0], 6400);
    AudioRouter none;
    none.base.readAudio(b, 1);
    CHECK_EQ(b[0], 0);
}

void testRoute() {
    printf("route\n");
    using R = UsbAudioRoute;
    const int devA = 0, devB = 0;
    const void *a = &devA, *b = &devB;
    R r;
    uint64_t t = 1000000;
    CHECK_EQ(r.poll(t, true, nullptr, 0), R::NOTHING);
    CHECK_EQ(r.poll(t, false, a, 0), R::NOTHING); // 設定が off
    CHECK_EQ(r.poll(t, true, a, 5), R::START);
    CHECK_EQ(r.poll(t += 2000, true, a, 5), R::NOTHING);
    CHECK_EQ(r.poll(t += 2000, true, a, 6), R::SWITCH); // 1 つ終わったので切り替える
    CHECK_EQ(r.state(), R::PLAYING);
    for (uint32_t n = 7; n < 50; n++) CHECK_EQ(r.poll(t += 7000, true, a, n), R::NOTHING);
    // 主ループが長く止まっても、その間に転送が終わっていれば続ける
    CHECK_EQ(r.poll(t += 5000000, true, a, 700), R::NOTHING);
    // 抜いた: すぐ戻す。挿し直した: 待たずに始める
    CHECK_EQ(r.poll(t += 2000, true, nullptr, 0), R::STOP);
    CHECK_EQ(r.poll(t += 2000, true, nullptr, 0), R::NOTHING);
    CHECK_EQ(r.poll(t += 2000, true, b, 0), R::START);
    CHECK_EQ(r.poll(t += 2000, true, b, 1), R::SWITCH);
    // 別の機器に替わった
    CHECK_EQ(r.poll(t += 2000, true, a, 0), R::STOP);
    CHECK_EQ(r.poll(t += 2000, true, a, 0), R::START);
    CHECK_EQ(r.poll(t += 2000, true, a, 1), R::SWITCH);
    // 止まった: 100ms で戻し、1 秒後にやり直す
    CHECK_EQ(r.poll(t += 99000, true, a, 1), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, a, 1), R::STOP);
    CHECK_EQ(r.stalls(), 1);
    CHECK_EQ(r.poll(t += 999999, true, a, 1), R::NOTHING);
    CHECK_EQ(r.poll(t += 1, true, a, 1), R::START);
    // 始めたが 1 つも終わらない
    CHECK_EQ(r.poll(t += 100000, true, a, 1), R::STOP);
    CHECK_EQ(r.stalls(), 2);
    // 始められない。待つ間に別のものを挿せば待たない
    CHECK_EQ(r.poll(t += 2000000, true, a, 1), R::START);
    r.startFailed(t);
    CHECK_EQ(r.poll(t += 500000, true, a, 1), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, b, 0), R::START);
    // メニューで off / on
    CHECK_EQ(r.poll(t += 1000, true, b, 1), R::SWITCH);
    CHECK_EQ(r.poll(t += 1000, false, b, 2), R::STOP);
    CHECK_EQ(r.poll(t += 1000, false, b, 2), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, b, 2), R::START);
    // 続けて 3 回始められなければやめる (設定に失敗しても、転送が 1 つも終わらなくても数える)
    r.startFailed(t);
    CHECK_EQ(r.poll(t += 1000000, true, b, 2), R::START);
    CHECK_EQ(r.poll(t += 100000, true, b, 2), R::STOP);
    CHECK_EQ(r.gaveUp(), false);
    CHECK_EQ(r.poll(t += 1999999, true, b, 2), R::NOTHING); // 2 回目のあとは 2 秒待つ
    CHECK_EQ(r.poll(t += 1, true, b, 2), R::START);
    r.startFailed(t);
    CHECK_EQ(r.gaveUp(), true);
    CHECK_EQ(r.poll(t += 60000000, true, b, 2), R::NOTHING);
    // 設定を入れ直すか、挿し直すと、また始める
    CHECK_EQ(r.poll(t += 1000, false, b, 2), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, b, 2), R::START);
    for (int i = 0; i < 3; i++) {
        r.startFailed(t);
        r.poll(t += 1000000, true, b, 2);
    }
    CHECK_EQ(r.poll(t += 1000000, true, b, 2), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, a, 0), R::START);
    // 転送が 1 つも終わらないのが 3 回続いたときも、その場でやめたと分かる
    CHECK_EQ(r.poll(t += 100000, true, a, 0), R::STOP);
    CHECK_EQ(r.poll(t += 1000000, true, a, 0), R::START);
    CHECK_EQ(r.poll(t += 100000, true, a, 0), R::STOP);
    CHECK_EQ(r.poll(t += 2000000, true, a, 0), R::START);
    CHECK_EQ(r.poll(t += 100000, true, a, 0), R::STOP);
    CHECK_EQ(r.gaveUp(), true);
    // やめたあとは、つないだままなら何もしない。抜いて挿し直すと、待たずに始めて鳴る
    for (int i = 0; i < 1000; i++) CHECK_EQ(r.poll(t += 1000000, true, a, 0), R::NOTHING);
    CHECK_EQ(r.poll(t += 1000, true, nullptr, 0), R::NOTHING);
    CHECK_EQ(r.gaveUp(), false);
    CHECK_EQ(r.poll(t += 1000, true, b, 0), R::START);
    CHECK_EQ(r.poll(t += 1000, true, b, 1), R::SWITCH);
}

} // namespace

void testLatency() {
    printf("latency\n");
    UsbAudioLatency l;
    uint32_t lo, hi;
    CHECK_EQ(l.us(), 0);
    // 音が 18ms ごとにまとめて作られ、7ms ごとに取り出されるとき。平均は 960 + 672 フレーム (34ms) の近くで安定する
    int32_t fill = 960 + 432;
    int made = 0;
    for (int ms = 0; ms < 20000; ms += 7) {
        while (made <= ms) fill += 864, made += 18;
        fill -= 336;
        l.add((uint32_t)fill + 672);
        if (ms < 1000) l.takeRange(lo, hi); // 落ち着くまでは見ない
    }
    l.takeRange(lo, hi);
    CHECK_EQ(lo > 0 && hi - lo <= 3000, true);
    for (int i = 0; i < 200; i++) l.add(2400); // 50ms に増えた
    CHECK_EQ(l.us() >= 49900 && l.us() <= 50100, true);
    l.takeRange(lo, hi);
    CHECK_EQ(lo < 50000 && hi >= 49900, true);
    l.takeRange(lo, hi);
    CHECK_EQ(lo, l.us());
    CHECK_EQ(hi, l.us());
    l.reset();
    CHECK_EQ(l.us(), 0);
}

int main() {
    testUac1();
    testUac1Feedback();
    testRejects();
    testAg06mk2();
    testUac2();
    testEndpoints();
    testFeedbackValue();
    testDeadline();
    testFailedTransfers();
    testSlowStart();
    testAlign();
    testLateCompletion();
    testRepeatedStalls();
    testPark();
    testBusy();
    testTopologyLoops();
    testBroken();
    testConvert();
    testPacer();
    testRouter();
    testRoute();
    testLatency();
    return finish();
}
