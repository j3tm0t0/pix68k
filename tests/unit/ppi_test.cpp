// 8255 (src/x68k/ppi.cpp) のテスト: ジョイスティックのビット、ポート C の書き込みとビットセット / リセット、
// モードの設定、トリガを L にするポート C の bit6 / 7、ADPCM のビット、Machine の入力からの経路
#include <string.h>

#include <vector>

#include "platform/input_map.h"
#include "platform/settings.h"
#include "test_check.h"
#include "x68k/machine.h"
#include "x68k/ppi.h"
#include "x68k/state.h"

namespace {

using x68k::Ppi;

void testJoystickBits() {
    printf("joystick bits\n");
    Ppi p;
    p.reset();
    CHECK_EQ(p.read(1), 0xff);
    CHECK_EQ(p.read(3), 0xff);
    p.setJoystick(0, Ppi::JOY_UP);
    CHECK_EQ(p.read(1), 0xfe);
    p.setJoystick(0, Ppi::JOY_DOWN | Ppi::JOY_RIGHT);
    CHECK_EQ(p.read(1), 0xf5);
    p.setJoystick(0, Ppi::JOY_LEFT | Ppi::JOY_A);
    CHECK_EQ(p.read(1), 0xdb);
    p.setJoystick(1, Ppi::JOY_B);
    CHECK_EQ(p.read(3), 0xbf);
    CHECK_EQ(p.read(1), 0xdb); // ポート A は変わらない
    // 上と下を同時には押せない
    p.setJoystick(0, Ppi::JOY_UP | Ppi::JOY_DOWN | Ppi::JOY_A);
    CHECK_EQ(p.read(1), 0xdf);
    p.setJoystick(2, 0xff); // ないポートは無視
    CHECK_EQ(Ppi::portValue(0), 0xff);
    CHECK_EQ(Ppi::portValue(0x3f), 0x90);
}

void testPortC() {
    printf("port c\n");
    Ppi p;
    p.reset();
    p.write(5, 0x0b);
    CHECK_EQ(p.read(5), 0x0b);
    CHECK_EQ(p.adpcmPan(), 3);
    CHECK_EQ(p.adpcmRate(), 2);
    // ビットセット / リセット ($E9A007)
    p.write(7, 0x00); // bit0 を 0
    CHECK_EQ(p.portC(), 0x0a);
    p.write(7, 0x09); // bit4 を 1
    CHECK_EQ(p.portC(), 0x1a);
    p.write(7, 0x0f); // bit7 を 1
    CHECK_EQ(p.portC(), 0x9a);
    // bit6 / bit7: ジョイスティック 1 のトリガ A / B を L にする
    p.setJoystick(0, 0);
    CHECK_EQ(p.read(1), 0xbf); // bit7 → トリガ B
    p.write(7, 0x0d);          // bit6 を 1
    CHECK_EQ(p.read(1), 0x9f);
    CHECK_EQ(p.read(3), 0xff); // ジョイスティック 2 には効かない
    // ポート A / B への書き込みは何もしない
    p.write(1, 0x00);
    CHECK_EQ(p.read(1), 0x9f);
    // モードの設定で出力は 0 になる
    p.write(7, 0x92);
    CHECK_EQ(p.control(), 0x92);
    CHECK_EQ(p.portC(), 0x00);
    CHECK_EQ(p.read(1), 0xff);
}

void testMachineInput() {
    printf("machine input path\n");
    static x68k::Machine m;
    m.powerOn();
    m.input().onJoystick(0, platform::InputSink::JOY_RIGHT | platform::InputSink::JOY_B);
    CHECK_EQ(m.read8(0xe9a001, m68k::FC_SUPER_DATA), 0xb7);
    m.input().onJoystick(1, platform::InputSink::JOY_UP);
    CHECK_EQ(m.read8(0xe9a003, m68k::FC_SUPER_DATA), 0xfe);
    // 8255 への書き込み (ビットセット) がポート C に入る
    m.write8(0xe9a007, 0x03, m68k::FC_SUPER_DATA);
    CHECK_EQ(m.read8(0xe9a005, m68k::FC_SUPER_DATA) & 0x02, 0x02);
    // マウスの入力は Mouse に溜まる
    m.input().onMouse(3, -4, 0);
    CHECK_EQ(m.mouse().pendingDx(), 3);
    CHECK_EQ(m.mouse().pendingDy(), -4);
    // 定数が platform と x68k で同じ
    CHECK_EQ(platform::InputSink::JOY_A, Ppi::JOY_A);
    CHECK_EQ(platform::InputSink::JOY_RIGHT, Ppi::JOY_RIGHT);
    CHECK_EQ(platform::InputSink::JOY_X, Ppi::JOY_X);
    CHECK_EQ(platform::InputSink::JOY_L, Ppi::JOY_L);
    CHECK_EQ(platform::InputSink::JOY_SELECT, Ppi::JOY_SELECT);
    CHECK_EQ(platform::JOY_CAPCOM, Ppi::CAPCOM);
    CHECK_EQ(platform::JOY_MEGADRIVE, Ppi::MEGADRIVE);
    CHECK_EQ(platform::InputSink::MOUSE_RIGHT, x68k::Mouse::BTN_RIGHT);
}

// ---- サイバースティック (アナログモード) ----

constexpr uint32_t NS_HZ = 1000000000; // クロックを 1GHz にすると、時刻の単位が ns になる

Ppi::Analog sampleStick() {
    Ppi::Analog a;
    a.ch[0] = 0x12;
    a.ch[1] = 0xe7;
    a.ch[2] = 0x5a;
    a.ch[3] = 0x80;
    a.buttons = Ppi::BTN_A | Ppi::BTN_D | Ppi::BTN_E2 | Ppi::BTN_START | Ppi::BTN_B2;
    return a;
}

Ppi cyberPpi(int port = 0) {
    Ppi p;
    p.setClock(NS_HZ);
    p.setDevice(port, Ppi::CYBER);
    p.reset();
    p.write(7, 0x92, 0); // ポート A / B は入力、ポート C は出力 (出力は 0 になるので、ここで 1 回転送が始まる)
    return p;
}

// 1 回分の転送を、時刻を step ns ずつ進めながら読む。AJOY.X と同じく、L/H と ACK を見てデータを拾う。
// holdNs の間 REQ を 0 にしておく。拾った 4 ビットは out、ACK が 0 になった時刻 (立ち下がりからの ns) は at に入れる
struct Frame {
    int n = 0;
    uint8_t out[16] = {};
    uint64_t at[16] = {};
    uint64_t width[16] = {}; // ACK が 0 だった長さ
};
Frame readFrame(Ppi& p, uint64_t& now, uint64_t holdNs, int port = 0, uint64_t spanNs = 2000000, uint64_t step = 250) {
    const uint32_t reg = port == 0 ? 1 : 3;
    const uint8_t on = port == 0 ? 0x09 : 0x0b, off = port == 0 ? 0x08 : 0x0a; // PC4 / PC5 のビットセット、リセット
    Frame f;
    p.write(7, on, now);
    now += 1000;
    const uint64_t t0 = now;
    p.write(7, off, now);
    bool raised = false, wasAck = true;
    for (; now - t0 < spanNs; now += step) {
        if (!raised && now - t0 >= holdNs) {
            p.write(7, on, now);
            raised = true;
        }
        const uint8_t v = p.read(reg, now);
        const bool ack = (v & 0x40) != 0, lh = (v & 0x20) != 0;
        if (wasAck && !ack && f.n < 16) {
            CHECK_EQ(lh, (f.n & 1) != 0); // 奇数番目 (0 から数えて偶数) は L/H = 0
            f.out[f.n] = v & 0x0f;
            f.at[f.n] = now - t0;
            f.n++;
        }
        if (!ack && f.n > 0) {
            CHECK_EQ(v & 0x0f, f.out[f.n - 1]); // ACK が 0 の間はデータが変わらない
            f.width[f.n - 1] += step;
        }
        CHECK_EQ(v & 0x90, 0x90); // bit4 と bit7 は 1
        wasAck = ack;
    }
    if (!raised) p.write(7, on, now);
    return f;
}

void checkFrame(const Frame& f, const Ppi::Analog& a, int speed) {
    const Ppi::Timing& t = Ppi::kTiming[speed];
    CHECK_EQ(f.n, 12);
    for (int i = 0; i < 12 && i < f.n; i++) CHECK_EQ(f.out[i], Ppi::nibble(a, i));
    auto near = [](uint64_t got, uint64_t want) { return got + 500 >= want && got <= want + 500; };
    for (int i = 0; i < 12 && i < f.n; i++) {
        const uint64_t want = t.start + (uint64_t)(i / 2) * t.cycle + ((i & 1) ? t.a + t.b : 0);
        if (!near(f.at[i], want)) {
            printf("  speed %d nibble %d: ACK at %llu ns, want %llu\n", speed, i, (unsigned long long)f.at[i],
                   (unsigned long long)want);
            failures++;
        }
        CHECK_EQ(near(f.width[i], (i & 1) ? t.c : t.a), true);
    }
}

void testCyberNibbles() {
    printf("cyber stick: nibble contents\n");
    Ppi::Analog a = sampleStick();
    CHECK_EQ(Ppi::nibble(a, 0), 0x2);  // A、B' (B として出る)、D を押している (押すと 0): D3 = A、D2 = B、D1 = C、D0 = D
    CHECK_EQ(Ppi::nibble(a, 1), 0x9);  // E1、E2、START、SELECT: E2 と START
    CHECK_EQ(Ppi::nibble(a, 2), 0x1);  // CH0 の上位
    CHECK_EQ(Ppi::nibble(a, 3), 0xe);
    CHECK_EQ(Ppi::nibble(a, 4), 0x5);
    CHECK_EQ(Ppi::nibble(a, 5), 0x8);
    CHECK_EQ(Ppi::nibble(a, 6), 0x2);  // CH0 の下位
    CHECK_EQ(Ppi::nibble(a, 7), 0x7);
    CHECK_EQ(Ppi::nibble(a, 8), 0xa);
    CHECK_EQ(Ppi::nibble(a, 9), 0x0);
    CHECK_EQ(Ppi::nibble(a, 10), 0x6); // A、B、A'、B': A と B'
    CHECK_EQ(Ppi::nibble(a, 11), 0xf);
    // 1 個目の A / B は、A' / B' を押しても 0 になる
    Ppi::Analog b;
    b.buttons = Ppi::BTN_A2;
    CHECK_EQ(Ppi::nibble(b, 0), 0x7);
    CHECK_EQ(Ppi::nibble(b, 10), 0xd);
    b.buttons = Ppi::BTN_B2;
    CHECK_EQ(Ppi::nibble(b, 0), 0xb);
    CHECK_EQ(Ppi::nibble(b, 10), 0xe);
    // 何も押さず、中央
    Ppi::Analog c;
    for (int i = 0; i < 12; i++) CHECK_EQ(Ppi::nibble(c, i), i >= 2 && i <= 5 ? 0x8 : i >= 6 && i <= 9 ? 0x0 : 0xf);
    // 速さごとの時間の表: a + b + c + 22 マイクロ秒が周期
    for (const Ppi::Timing& t : Ppi::kTiming) CHECK_EQ(t.a + t.b + t.c + 22000, t.cycle);
}

void testCyberIdle() {
    printf("cyber stick: idle lines, digital port unchanged\n");
    Ppi p;
    p.setClock(NS_HZ);
    p.setDevice(0, Ppi::CYBER);
    p.reset();
    CHECK_EQ(p.device(0), Ppi::CYBER);
    CHECK_EQ(p.device(1), Ppi::DIGITAL);
    CHECK_EQ(p.read(1, 0), 0xdf); // ACK = 1、L/H = 0、データ = 1111
    // ふつうのジョイスティックのビットは、サイバースティックのポートには出ない
    p.setJoystick(0, Ppi::JOY_UP | Ppi::JOY_B);
    CHECK_EQ(p.read(1, 0), 0xdf);
    // ポート C が入力のままなら、ビットを書いても 8 番ピンは変わらないので、転送は始まらない
    p.write(7, 0x09, 1000);
    p.write(7, 0x08, 2000);
    for (uint64_t t = 2000; t < 2000000; t += 1000) CHECK_EQ(p.read(1, t), 0xdf);
    // もう一方のポートはいままでどおり
    p.setJoystick(1, Ppi::JOY_LEFT);
    CHECK_EQ(p.read(3, 0), 0xfb);
    // PC6 / PC7 でトリガの線を L にすると、ポート 1 の ACK (bit6) と L/H (bit5) も 0 に読める
    p.write(7, 0x92, 3000000);
    p.write(5, 0x90, 9000000); // PC7 = 1、PC4 = 1
    CHECK_EQ(p.read(1, 9000000), 0x9f);
}

void testCyberSpeeds() {
    printf("cyber stick: 12 nibbles at the four speeds\n");
    const Ppi::Analog a = sampleStick();
    // 電源を入れた直後は最も遅い。REQ を 0 にしておく長さで、次の転送からの速さが決まる
    for (int want = 3; want >= 0; want--) {
        Ppi p = cyberPpi();
        p.setAnalog(0, a);
        uint64_t now = 5000000; // モードの設定で始まった転送が終わってから
        CHECK_EQ(p.stickSpeed(0), 3);
        const Ppi::Timing& slow = Ppi::kTiming[3];
        // want 番目 (0 から) に見るところの直前で 1 に戻す。3 は最後まで 0 のまま
        const uint64_t sample = slow.start + (uint64_t)want * slow.cycle + slow.a + slow.b + Ppi::REQ_SAMPLE_NS;
        Frame f = readFrame(p, now, want == 3 ? 1900000 : sample - 2000);
        checkFrame(f, a, 3); // 最初の転送は最も遅い速さ
        f = readFrame(p, now, 1900000);
        checkFrame(f, a, want);
        CHECK_EQ(p.stickSpeed(0), want);
    }
    // AJOY.X の最高速の設定: 要求してすぐ 1 に戻す。2 回目から最高速で、全体は 71 + 6 x 50 - 22 = 349 マイクロ秒
    Ppi p = cyberPpi();
    p.setAnalog(0, a);
    uint64_t now = 5000000;
    Frame f = readFrame(p, now, 3000);
    checkFrame(f, a, 3);
    f = readFrame(p, now, 3000);
    checkFrame(f, a, 0);
    CHECK_EQ(f.at[11] + f.width[11] <= 349500, true);
    // 最高速にしたあとは、REQ を長く 0 にしても遅くならない
    f = readFrame(p, now, 1900000);
    f = readFrame(p, now, 1900000);
    checkFrame(f, a, 0);
    // 本体のリセットでは変わらない。電源を入れ直すか、つなぎ直すと、最も遅い速さに戻る
    p.reset();
    CHECK_EQ(p.stickSpeed(0), 0);
    p.powerOn();
    CHECK_EQ(p.stickSpeed(0), 3);
    CHECK_EQ(p.device(0), Ppi::CYBER); // つないだものは変わらない
    p.write(7, 0x92, now + 5000000);
    now += 10000000;
    readFrame(p, now, 3000);
    f = readFrame(p, now, 3000);
    checkFrame(f, a, 0);
    p.setDevice(0, Ppi::CYBER);
    CHECK_EQ(p.stickSpeed(0), 3);
}

void testCyberRequestAfterLastAck() {
    printf("cyber stick: a request is taken as soon as the lines are idle after the last ACK\n");
    Ppi p = cyberPpi();
    p.setAnalog(0, sampleStick());
    uint64_t now = 5000000;
    readFrame(p, now, 3000); // 最高速にする
    p.write(7, 0x09, now);
    now += 1000;
    const uint64_t t0 = now;
    p.write(7, 0x08, t0);
    p.write(7, 0x09, t0 + 2000);
    const uint32_t n = p.stickTransfers(0);
    // 12 個目の ACK は 71 + 5 * 50 + 12 + 4 マイクロ秒から 12 マイクロ秒。1 に戻って 4 マイクロ秒は L/H が 1 のまま
    const uint64_t tail = t0 + 71000 + 5 * 50000 + 12000 + 4000 + 12000;
    CHECK_EQ(p.read(1, tail - 1000) & 0x40, 0);
    CHECK_EQ(p.read(1, tail + 3000), 0xff);
    p.write(7, 0x08, tail + 3000); // まだ転送の途中: 新しい転送にしない
    p.write(7, 0x09, tail + 3500);
    CHECK_EQ(p.stickTransfers(0), n);
    CHECK_EQ(p.read(1, tail + 5000), 0xdf);
    // 線が何もしていないときと同じになったら、周期の残り (18 マイクロ秒) を待たずに次の要求を受ける
    const uint64_t t1 = tail + 6000;
    p.write(7, 0x08, t1);
    p.write(7, 0x09, t1 + 2000);
    CHECK_EQ(p.stickTransfers(0), n + 1);
    CHECK_EQ(p.read(1, t1 + 71000 + 1000) & 0x60, 0); // 1 個目の ACK
    CHECK_EQ(p.stickSpeed(0), 0);
}

void testCyberLatch() {
    printf("cyber stick: values are latched at the request, a request during a transfer is ignored\n");
    Ppi p = cyberPpi();
    Ppi::Analog a = sampleStick();
    p.setAnalog(0, a);
    uint64_t now = 5000000;
    readFrame(p, now, 3000); // 最高速にする
    // 転送の途中で値を変えても、その転送は取り込んだ値のまま
    p.write(7, 0x09, now);
    now += 1000;
    const uint64_t t0 = now;
    p.write(7, 0x08, now);
    p.write(7, 0x09, now + 2000);
    Ppi::Analog b;
    b.ch[0] = 0xff;
    b.buttons = Ppi::BTN_C;
    p.setAnalog(0, b);
    // 3 個目 (CH0 の上位) は 71 + 50 マイクロ秒から
    CHECK_EQ(p.read(1, t0 + 71000 + 50000 + 1000), 0x90 | 0x1); // ACK = 0、L/H = 0、データ = $1
    // 途中の要求は新しい転送にならない (3 個目のまま)
    p.write(7, 0x08, t0 + 71000 + 50000 + 2000);
    p.write(7, 0x09, t0 + 71000 + 50000 + 3000);
    CHECK_EQ(p.read(1, t0 + 71000 + 50000 + 4000), 0x90 | 0x1);
    // 4 個目 (CH1 の上位): L/H = 1
    CHECK_EQ(p.read(1, t0 + 71000 + 50000 + 16000 + 1000), 0xb0 | 0xe);
    // 終わったあとは何もしていないときの線
    CHECK_EQ(p.read(1, t0 + 71000 + 6 * 50000), 0xdf);
    now = t0 + 1000000;
    Frame f = readFrame(p, now, 3000);
    checkFrame(f, b, 0);
}

// 速さを選ぶときは、見る時刻の REQ の値そのものを使う (途中で何度変わっても)
void testCyberReqSampling() {
    printf("cyber stick: the speed follows the REQ level at each sample point\n");
    const Ppi::Timing& slow = Ppi::kTiming[3];
    auto sampleAt = [&](int i) { return (uint64_t)slow.start + (uint64_t)i * slow.cycle + slow.a + slow.b + Ppi::REQ_SAMPLE_NS; };
    // 1 に戻し、1 回目に見る前にまた 0 にし、2 回目の前に 1 に戻す → 2 回目で 1 なので 1/2 の速さ
    {
        Ppi p = cyberPpi();
        const uint64_t t0 = 5000000;
        p.write(7, 0x09, t0 - 1000);
        p.write(7, 0x08, t0);
        p.write(7, 0x09, t0 + 3000);
        p.write(7, 0x08, t0 + sampleAt(0) - 5000); // 転送の途中なので、新しい転送にはならない
        p.write(7, 0x09, t0 + sampleAt(1) - 5000);
        p.write(7, 0x08, t0 + 3000000);
        CHECK_EQ(p.stickSpeed(0), 1);
        CHECK_EQ(p.stickTransfers(0), 3); // モードの設定、t0、最後
    }
    // 見る時刻のあとで 1 に戻しても、その回は 0 と数える: 1 回目の直後に戻す → 2 回目で 1
    {
        Ppi p = cyberPpi();
        const uint64_t t0 = 5000000;
        p.write(7, 0x09, t0 - 1000);
        p.write(7, 0x08, t0);
        p.write(7, 0x09, t0 + sampleAt(0) + 1000);
        p.write(7, 0x08, t0 + 3000000);
        CHECK_EQ(p.stickSpeed(0), 1);
    }
    // 転送の途中で本体をリセットする: それまで 0 だった回は 0 と数え、リセットのあとは 1
    {
        Ppi p = cyberPpi();
        const uint64_t t0 = 5000000;
        p.write(7, 0x09, t0 - 1000);
        p.write(7, 0x08, t0);
        p.reset(t0 + sampleAt(1) + 1000); // 1 回目と 2 回目は 0 のまま過ぎた
        p.write(7, 0x92, t0 + 3000000);   // ポート C を出力に (0 になる)
        CHECK_EQ(p.stickSpeed(0), 2);
    }
}

void testCyberPort2() {
    printf("cyber stick: port 2 uses PC5 and port B\n");
    Ppi p = cyberPpi(1);
    const Ppi::Analog a = sampleStick();
    p.setAnalog(1, a);
    uint64_t now = 5000000;
    // PC4 を動かしてもポート 2 の転送は始まらない
    p.write(7, 0x09, now);
    p.write(7, 0x08, now + 1000);
    for (uint64_t t = 0; t < 2000000; t += 1000) CHECK_EQ(p.read(3, now + t), 0xdf);
    now += 3000000;
    Frame f = readFrame(p, now, 3000, 1);
    checkFrame(f, a, 3);
    f = readFrame(p, now, 3000, 1);
    checkFrame(f, a, 0);
    CHECK_EQ(p.read(1, now), 0xff); // ポート 1 はふつうのジョイスティック
    // PC7 はポート 2 の線には関係しない
    p.write(5, 0xa0, now);
    CHECK_EQ(p.read(3, now), 0xdf);
}

// 自分で書いた読み取りルーチン (AJOY.X と同じ手順: L/H = 0 を待つ → ACK = 0 を待つ → 読む → L/H = 1 を待つ →
// ACK = 0 を待つ → 読む、を 6 回) を IPL ROM に置いて動かす。2 回読み、1 回目を $4000、2 回目を $4010 に入れる。
// 終わると $5000 に 1 (待ちが切れたら $FF) を書く。最初にポート C を出力にしたときに始まる転送で、REQ をすぐ 1 に
// 戻すので、読む 2 回はどちらも最高速になる。limit は 2 個分ごとの待ちのループの上限 (アフターバーナーと AJOY.X は 800)
struct Asm {
    std::vector<uint8_t> b;
    uint32_t base = 0xff0010;
    uint32_t here() const { return base + (uint32_t)b.size(); }
    void w(uint16_t v) {
        b.push_back((uint8_t)(v >> 8));
        b.push_back((uint8_t)v);
    }
    void l(uint32_t v) {
        w((uint16_t)(v >> 16));
        w((uint16_t)v);
    }
    // 16 ビットの変位 (変位のワードの番地からの差)
    void disp(uint32_t target) { w((uint16_t)(target - here())); }
    void patch(size_t at, uint32_t target) {
        const uint16_t d = (uint16_t)(target - (base + (uint32_t)at));
        b[at] = (uint8_t)(d >> 8);
        b[at + 1] = (uint8_t)d;
    }
};

x68k::Machine* runStickReader(int cpu, int mhz, const Ppi::Analog& a, int port, uint16_t limit) {
    x68k::Config cfg;
    CHECK_EQ(cfg.setCpu(cpu), true);
    if (mhz) CHECK_EQ(cfg.setClockMHz(mhz), true);
    cfg.joyDevice[port] = 1;
    x68k::Machine* m = new x68k::Machine(cfg);
    static uint8_t ipl[x68k::Machine::IPL_SIZE];
    memset(ipl, 0xff, sizeof ipl);
    uint8_t* r = ipl + 0x10000;
    const uint8_t vec[] = {0x00, 0x00, 0x20, 0x00, 0x00, 0xff, 0x00, 0x10}; // SSP、PC
    memcpy(r, vec, 8);
    const uint16_t on = port == 0 ? 0x0009 : 0x000b, off = port == 0 ? 0x0008 : 0x000a;
    Asm s;
    std::vector<size_t> errs;
    s.w(0x41f9), s.l(port == 0 ? 0xe9a001 : 0xe9a003); // lea  $e9a001,a0 (ポート 2 は $e9a003)
    s.w(0x43f9), s.l(0xe9a007);                         // lea  $e9a007,a1
    s.w(0x45f8), s.w(0x4000);                           // lea  $4000,a2
    s.w(0x12bc), s.w(0x0092);                           // move.b #$92,(a1)   ポート C を出力に (ここで 1 回転送が始まる)
    s.w(0x12bc), s.w(on);                               // move.b #on,(a1)    REQ = 1
    s.w(0x7601);                                        // moveq #1,d3        2 回読む
    const uint32_t again = s.here();
    s.w(0x203c), s.l(0x00040000);                       // move.l #$40000,d0  前の転送が終わるのを待つ
    const uint32_t delay = s.here();
    s.w(0x5380);                                        // subq.l #1,d0
    s.w(0x6600), s.disp(delay);                         // bne  delay
    s.w(0x12bc), s.w(off);                              // move.b #off,(a1)   REQ = 0 (要求)
    s.w(0x12bc), s.w(on);                               // move.b #on,(a1)    すぐ 1 に戻す (最高速を選ぶ)
    s.w(0x7405);                                        // moveq #5,d2
    const uint32_t loop = s.here();
    s.w(0x303c), s.w(limit);                            // move.w #limit,d0   待ちの上限
    auto wait = [&](int bit, bool forZero) {
        const uint32_t top = s.here();
        s.w(0x0810), s.w((uint16_t)bit);                // btst #bit,(a0)
        s.w(forZero ? 0x57c8 : 0x56c8), s.disp(top);    // dbeq / dbne d0,top
        s.w(forZero ? 0x6600 : 0x6700);                 // bne / beq err
        errs.push_back(s.b.size());
        s.w(0);
    };
    wait(5, true);                                      // L/H = 0 を待つ
    wait(6, true);                                      // ACK = 0 を待つ
    s.w(0x14d0);                                        // move.b (a0),(a2)+
    wait(5, false);                                     // L/H = 1 を待つ
    wait(6, true);                                      // ACK = 0 を待つ
    s.w(0x14d0);                                        // move.b (a0),(a2)+
    s.w(0x51ca), s.disp(loop);                          // dbra d2,loop
    s.w(0x588a);                                        // addq.l #4,a2       次は $4010 から
    s.w(0x51cb), s.disp(again);                         // dbra d3,again
    s.w(0x13fc), s.w(0x0001), s.l(0x5000);              // move.b #1,$5000
    s.w(0x60fe);                                        // bra.s *
    const uint32_t err = s.here();
    s.w(0x13fc), s.w(0x00ff), s.l(0x5000);              // move.b #$ff,$5000
    s.w(0x60fe);                                        // bra.s *
    for (size_t at : errs) s.patch(at, err);
    memcpy(r + 0x10, s.b.data(), s.b.size());
    CHECK_EQ(m->setIplRom(ipl, sizeof ipl), true);
    m->powerOn();
    platform::InputSink::AnalogStick st;
    for (int i = 0; i < 4; i++) st.ch[i] = a.ch[i];
    st.buttons = a.buttons;
    m->input().onAnalogStick(port, st);
    m->write8(0x5000, 0, m68k::FC_SUPER_DATA);
    return m;
}

void testCyberMachine() {
    printf("cyber stick: a 68k polling routine reads both transfers on every CPU clock\n");
    const Ppi::Analog a = sampleStick();
    struct {
        int cpu, mhz, port;
    } cases[] = {{68000, 10, 0}, {68000, 16, 0}, {68000, 16, 1}, {68030, 0, 0}, {68060, 0, 0}, {68060, 75, 1}};
    for (const auto& c : cases) {
        if (c.cpu != 68000 && !x68k::Config::has020()) continue; // 68030 / 68060 のコアが入っていないビルド
        const int before = failures;
        // 68000 では、実際のソフトと同じ 800 回の待ちで読める。68030 と 68060 はループが速いので、待ちを長くして読む
        x68k::Machine* m = runStickReader(c.cpu, c.mhz, a, c.port, c.cpu == 68000 ? 800 : 60000);
        bool ok = true;
        for (int i = 0; i < 400 && m->peek8(0x5000, ok) == 0; i++) m->run(100000);
        CHECK_EQ(m->peek8(0x5000, ok), 1);
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < 12; i++) {
                const uint8_t v = m->peek8(0x4000 + 16 * k + i, ok);
                CHECK_EQ(v & 0x0f, Ppi::nibble(a, i));
                CHECK_EQ(v & 0x40, 0);                     // ACK = 0 のときに読んでいる
                CHECK_EQ((v & 0x20) != 0, (i & 1) != 0); // L/H
            }
        CHECK_EQ(m->ppi().stickSpeed(c.port), 0);
        if (failures != before) printf("  (cpu %d, %d MHz, port %d)\n", c.cpu, c.mhz, c.port + 1);
        delete m;
    }
    // ボタンのビットが platform と x68k で同じ
    CHECK_EQ(platform::InputSink::ANALOG_A, Ppi::BTN_A);
    CHECK_EQ(platform::InputSink::ANALOG_SELECT, Ppi::BTN_SELECT);
    CHECK_EQ(platform::InputSink::ANALOG_B2, Ppi::BTN_B2);
}

// 転送の途中で保存して別の Machine に戻しても、続きが同じに読める。古い版 (25) の並びで書いたものは、
// 転送していない状態で読める
void testCyberState() {
    printf("cyber stick: save and restore in the middle of a transfer, and an old state\n");
    const int fc = m68k::FC_SUPER_DATA;
    x68k::Config cfg;
    cfg.joyDevice[0] = 1;
    x68k::Machine* a = new x68k::Machine(cfg);
    x68k::Machine* b = new x68k::Machine(cfg);
    a->powerOn();
    b->powerOn();
    platform::InputSink::AnalogStick st;
    st.ch[0] = 0x34;
    st.ch[1] = 0xc5;
    st.buttons = platform::InputSink::ANALOG_B;
    a->input().onAnalogStick(0, st);
    a->write8(0xe9a007, 0x92, fc); // ここで転送が始まる (CPU は止まったままなので、時刻は進まない)
    std::vector<uint8_t> buf(x68k::stateSize(*a) + 4096);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(*a, buf.data(), buf.size(), n), true);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b, buf.data(), n, err), true);
    // 取り込んだ値は b に渡っている (b には onAnalogStick() を呼んでいない)。最初のデータは ACK の前には出ていない
    CHECK_EQ(a->read8(0xe9a001, fc), 0xdf);
    CHECK_EQ(b->read8(0xe9a001, fc), 0xdf);
    Ppi& pa = a->ppi();
    Ppi& pb = b->ppi();
    const uint64_t hz = cfg.cpuHz, t0 = a->cycles();
    auto at = [&](uint64_t ns) { return t0 + ns * hz / 1000000000ull; };
    int checked = 0;
    for (uint64_t ns = 0; ns < 1400000; ns += 1000) {
        const uint8_t va = pa.read(1, at(ns)), vb = pb.read(1, at(ns));
        CHECK_EQ(va, vb);
        if (!(va & 0x40)) checked++;
    }
    CHECK_EQ(checked > 100, true);
    // 3 個目 (CH0 の上位 = 3): 最も遅い速さで 86 + 192 マイクロ秒から
    CHECK_EQ(pb.read(1, at(86000 + 192000 + 5000)), 0x90 | 0x3);
    // 版 25 の並び: 転送の状態は入らない。読んだあとは転送していない
    CHECK_EQ(x68k::saveState(*a, buf.data(), buf.size(), n, x68k::STATE_CYBER_STICK - 1), true);
    CHECK_EQ(x68k::loadState(*b, buf.data(), n, err), true);
    for (uint64_t ns = 0; ns < 1400000; ns += 1000) CHECK_EQ(pb.read(1, at(ns)), 0xdf);
    CHECK_EQ(b->read8(0xe9a005, fc), 0x00); // ポート C と制御は戻っている
    CHECK_EQ(pb.control(), 0x92);
    delete a;
    delete b;
}

// ---- 6 ボタンのコントローラー (#822。docs/six-button-pad.md) ----

Ppi sixPpi(Ppi::Device d, int port = 0) {
    Ppi p;
    p.setClock(NS_HZ);
    p.setDevice(port, d);
    p.reset();
    p.write(7, 0x92, 0); // ポート C は出力で 0 (8 番ピン = 0)
    return p;
}
void pin8(Ppi& p, int port, bool on, uint64_t now) { p.write(7, (uint8_t)((4 + port) << 1 | (on ? 1 : 0)), now); }

void testCapcom() {
    printf("capcom pad: pin 8 selects the group\n");
    const struct {
        uint16_t bit;
        uint8_t low, high; // 8 番ピンが 0 と 1 のときに 0 になる線
    } kMap[] = {{Ppi::JOY_UP, 0x01, 0}, {Ppi::JOY_DOWN, 0x02, 0}, {Ppi::JOY_LEFT, 0x04, 0}, {Ppi::JOY_RIGHT, 0x08, 0},
                {Ppi::JOY_A, 0x20, 0}, {Ppi::JOY_B, 0x40, 0}, {Ppi::JOY_R, 0, 0x01}, {Ppi::JOY_Y, 0, 0x02},
                {Ppi::JOY_X, 0, 0x04}, {Ppi::JOY_SELECT, 0, 0x08}, {Ppi::JOY_L, 0, 0x20}, {Ppi::JOY_START, 0, 0x40}};
    for (int port = 0; port < 2; port++) {
        Ppi p = sixPpi(Ppi::CAPCOM, port);
        const uint32_t reg = port ? 3 : 1;
        uint64_t now = 1000;
        for (const auto& m : kMap) {
            p.setJoystick(port, m.bit);
            // 何回切り替えても同じ
            for (int i = 0; i < 5; i++) {
                pin8(p, port, false, now += 2000);
                CHECK_EQ(p.read(reg, now), (uint8_t)~m.low);
                pin8(p, port, true, now += 2000);
                CHECK_EQ(p.read(reg, now), (uint8_t)~m.high);
            }
        }
        CHECK_EQ(p.read(port ? 1 : 3, now), 0xff); // 反対のポートには出ない
    }
    // ポート C のビット 6 / 7 でトリガの線を 0 にする (ポート 1 だけ)
    Ppi p = sixPpi(Ppi::CAPCOM);
    p.write(7, 0x0d, 0);
    CHECK_EQ(p.read(1, 0), 0xdf);
}

// 1 フレーム分を読む: 0、1、0、1、0、1、0、1、0、1 (8 番ピン)。gap は 1 回ごとの間隔 (ns)
void readMd(Ppi& p, uint64_t& now, uint64_t gap, uint8_t v[10], int port = 0) {
    for (int i = 0; i < 10; i++) {
        pin8(p, port, (i & 1) != 0, now += gap);
        v[i] = p.read(port ? 3 : 1, now);
    }
}

void testMegaDrive() {
    printf("mega drive pad: TH counter and timeout\n");
    for (int port = 0; port < 2; port++) {
        Ppi p = sixPpi(Ppi::MEGADRIVE, port);
        uint64_t now = 1000000;
        uint8_t v[10];
        // 何も押していない: TH = 0 は bit2-3 が 0。2 回上がったあとは bit0-3 が 0、3 回上がったあとは 1
        for (int frame = 0; frame < 3; frame++) {
            readMd(p, now, 20000, v, port);
            const uint8_t idle[10] = {0xf3, 0xff, 0xf3, 0xff, 0xf0, 0xff, 0xff, 0xff, 0xf3, 0xff};
            for (int i = 0; i < 10; i++) CHECK_EQ(v[i], idle[i]);
            now += 16000000;
        }
        const struct {
            uint16_t bit;
            uint8_t high, low, ext; // ふつうの TH = 1 と 0、3 回目の TH = 1 で 0 になる線
        } kMap[] = {{Ppi::JOY_UP, 0x01, 0x01, 0}, {Ppi::JOY_DOWN, 0x02, 0x02, 0}, {Ppi::JOY_LEFT, 0x04, 0, 0},
                    {Ppi::JOY_RIGHT, 0x08, 0, 0}, {Ppi::JOY_A, 0x20, 0, 0x20}, {Ppi::JOY_R, 0x40, 0, 0x40},
                    {Ppi::JOY_B, 0, 0x20, 0}, {Ppi::JOY_START, 0, 0x40, 0}, {Ppi::JOY_Y, 0, 0, 0x04},
                    {Ppi::JOY_X, 0, 0, 0x02}, {Ppi::JOY_L, 0, 0, 0x01}, {Ppi::JOY_SELECT, 0, 0, 0x08}};
        for (const auto& m : kMap) {
            p.setJoystick(port, m.bit);
            readMd(p, now, 20000, v, port);
            CHECK_EQ(v[0], (uint8_t)(0xf3 & ~m.low));
            CHECK_EQ(v[1], (uint8_t)~m.high);
            CHECK_EQ(v[3], (uint8_t)~m.high);
            CHECK_EQ(v[4], (uint8_t)(0xf0 & ~m.low));
            CHECK_EQ(v[5], (uint8_t)~m.ext);
            CHECK_EQ(v[6], (uint8_t)(0xff & ~(m.low & 0x60)));
            CHECK_EQ(v[7], (uint8_t)~m.high);
            CHECK_EQ(v[9], (uint8_t)~m.high);
            now += 16000000;
        }
    }
    // 最初に上がってからの時間で戻る。間隔を空けずに切り替え続けても延びない
    for (uint64_t ns : {(uint64_t)1600000, (uint64_t)Ppi::MD_WINDOW_NS - 1, (uint64_t)Ppi::MD_WINDOW_NS, (uint64_t)1800000}) {
        Ppi p = sixPpi(Ppi::MEGADRIVE);
        p.setJoystick(0, Ppi::JOY_X);
        const uint64_t t0 = 5000000;
        pin8(p, 0, true, t0);
        pin8(p, 0, false, t0 + 10000);
        pin8(p, 0, true, t0 + 20000);
        pin8(p, 0, false, t0 + 30000);
        CHECK_EQ(p.read(1, t0 + 30000), 0xf0);
        const bool live = ns < Ppi::MD_WINDOW_NS;
        CHECK_EQ(p.read(1, t0 + ns), live ? 0xf0 : 0xf3);
        pin8(p, 0, true, t0 + ns);
        CHECK_EQ(p.read(1, t0 + ns), live ? 0xfd : 0xff);
    }
    // 数え始めより前の時刻になったら (古い回数が残っていたら)、数え始めに戻す
    {
        Ppi q = sixPpi(Ppi::MEGADRIVE);
        for (int i = 0; i < 2; i++) {
            pin8(q, 0, true, 5000000);
            pin8(q, 0, false, 5000000);
        }
        CHECK_EQ(q.read(1, 5000000), 0xf0);
        CHECK_EQ(q.read(1, 1000), 0xf3);
    }
    // 1 フレームに 1 回だけ切り替えるソフト: いつも 3 ボタンのパッド
    Ppi p = sixPpi(Ppi::MEGADRIVE);
    p.setJoystick(0, Ppi::JOY_X | Ppi::JOY_A);
    uint64_t now = 0;
    for (int i = 0; i < 20; i++) {
        pin8(p, 0, false, now += 16000000);
        CHECK_EQ(p.read(1, now), 0xf3);
        pin8(p, 0, true, now += 20000);
        CHECK_EQ(p.read(1, now), 0xdf);
    }
}

// Machine の時刻で測ること、途中のステートの続きと、古い版のステート
void testMegaDriveState() {
    printf("mega drive pad: save and restore in the middle, and an old state\n");
    const int fc = m68k::FC_SUPER_DATA;
    x68k::Config cfg;
    cfg.joyDevice[0] = Ppi::MEGADRIVE;
    x68k::Machine* a = new x68k::Machine(cfg);
    x68k::Machine* b = new x68k::Machine(cfg);
    a->powerOn();
    b->powerOn();
    for (x68k::Machine* m : {a, b}) m->input().onJoystick(0, platform::InputSink::JOY_Y | platform::InputSink::JOY_SELECT);
    a->write8(0xe9a007, 0x92, fc);
    for (int i = 0; i < 2; i++) {
        a->write8(0xe9a007, 0x09, fc);
        a->write8(0xe9a007, 0x08, fc);
    }
    CHECK_EQ(a->read8(0xe9a001, fc), 0xf0);
    std::vector<uint8_t> buf(x68k::stateSize(*a) + 4096);
    size_t n = 0, old = 0;
    const char* err = nullptr;
    CHECK_EQ(x68k::saveState(*a, buf.data(), buf.size(), n), true);
    CHECK_EQ(x68k::loadState(*b, buf.data(), n, err), true);
    CHECK_EQ(b->read8(0xe9a001, fc), 0xf0);
    b->write8(0xe9a007, 0x09, fc);
    CHECK_EQ(b->read8(0xe9a001, fc), 0xf3); // X と MODE
    // 前の版 (37) と、サイバースティックの状態もない版 (25) を、回数が進んでいる Machine に読む: 数え始めの状態になる
    for (uint32_t version : {x68k::STATE_SIX_BUTTON - 1, x68k::STATE_CYBER_STICK - 1}) {
        CHECK_EQ(x68k::loadState(*b, buf.data(), n, err), true);
        CHECK_EQ(b->read8(0xe9a001, fc), 0xf0); // 2 回上がっている
        std::vector<uint8_t> prev(buf.size());
        CHECK_EQ(x68k::saveState(*a, prev.data(), prev.size(), old, version), true);
        if (version == x68k::STATE_SIX_BUTTON - 1) CHECK_EQ(old + x68k::STATE_SIX_BUTTON_BYTES, n);
        CHECK_EQ(x68k::loadState(*b, prev.data(), old, err), true);
        CHECK_EQ(b->read8(0xe9a001, fc), 0xf3);
        b->write8(0xe9a007, 0x09, fc);
        CHECK_EQ(b->read8(0xe9a001, fc), 0xff); // 1 回目の TH = 1 には X と MODE は出ない
    }
    delete a;
    delete b;
}

// ボタンを押したまま保存したステートを読んだあと、最後に送ったものを入れ直す (#822。platform::resendJoysticks())
void testResendJoysticks() {
    printf("joystick after loading a state\n");
    typedef platform::InputSink S;
    const int fc = m68k::FC_SUPER_DATA;
    for (int device : {(int)Ppi::DIGITAL, (int)Ppi::CAPCOM}) {
        x68k::Config cfg;
        cfg.joyDevice[0] = cfg.joyDevice[1] = device;
        x68k::Machine* a = new x68k::Machine(cfg);
        x68k::Machine* b = new x68k::Machine(cfg);
        for (x68k::Machine* m : {a, b}) m->powerOn();
        a->write8(0xe9a007, 0x92, fc); // 8 番ピンは 0
        for (int port = 0; port < 2; port++) a->input().onJoystick(port, S::JOY_A | S::JOY_B);
        std::vector<uint8_t> buf(x68k::stateSize(*a) + 4096);
        size_t n = 0;
        const char* err = nullptr;
        CHECK_EQ(x68k::saveState(*a, buf.data(), buf.size(), n), true);
        CHECK_EQ(x68k::loadState(*b, buf.data(), n, err), true);
        for (uint32_t reg : {0xe9a001u, 0xe9a003u}) CHECK_EQ(b->read8(reg, fc), 0x9f); // 保存したときの A と B
        const uint16_t sent[2] = {0, S::JOY_A};
        platform::resendJoysticks(b->input(), sent);
        CHECK_EQ(b->read8(0xe9a001, fc), 0xff);
        CHECK_EQ(b->read8(0xe9a003, fc), Ppi::portValue(Ppi::JOY_A));
        delete a;
        delete b;
    }
}

} // namespace

int main() {
    testJoystickBits();
    testPortC();
    testMachineInput();
    testCyberNibbles();
    testCyberIdle();
    testCyberSpeeds();
    testCyberLatch();
    testCyberRequestAfterLastAck();
    testCyberReqSampling();
    testCyberPort2();
    testCyberMachine();
    testCyberState();
    testCapcom();
    testMegaDrive();
    testMegaDriveState();
    testResendJoysticks();
    return finish();
}
