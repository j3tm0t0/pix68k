// USB MIDI の出力 (platform/usb_midi.h): バイト列からイベントパケットへの変換、速さの配分、機器の抜き差し、
// 鳴っている音を止めるバイトが転送し終わるまで見えること。USB の転送は偽物 (Dev)。
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include "platform/usb_midi.h"
#include "test_check.h"

using platform::UsbMidi;
using platform::UsbMidiPacker;

namespace {

typedef std::vector<uint8_t> Bytes;

Bytes pack(UsbMidiPacker& p, const Bytes& in) {
    Bytes out;
    for (uint8_t b : in)
        p.feed(b, [&](const uint8_t* q, unsigned bytes) {
            out.insert(out.end(), q, q + 4);
            CHECK_EQ(bytes >= 1 && bytes <= 3, true);
        });
    return out;
}

bool same(const Bytes& got, const Bytes& want, int line) {
    if (got == want) return true;
    printf("  line %d: got", line);
    for (uint8_t b : got) printf(" %02x", b);
    printf("\n  want");
    for (uint8_t b : want) printf(" %02x", b);
    printf("\n");
    failures++;
    return false;
}
#define SAME(got, ...) same(got, Bytes __VA_ARGS__, __LINE__)
#define PACK(...) ([] { UsbMidiPacker p; return pack(p, Bytes __VA_ARGS__); }())

void testChannel() {
    SAME(PACK({0x90, 0x3c, 0x40}), {0x09, 0x90, 0x3c, 0x40});
    SAME(PACK({0x85, 1, 2, 0xa5, 1, 2, 0xb5, 1, 2, 0xe5, 1, 2}),
         {0x08, 0x85, 1, 2, 0x0a, 0xa5, 1, 2, 0x0b, 0xb5, 1, 2, 0x0e, 0xe5, 1, 2});
    SAME(PACK({0xc3, 5, 0xd3, 6}), {0x0c, 0xc3, 5, 0, 0x0d, 0xd3, 6, 0});
    // ランニングステータス: パケットごとにステータスを入れる
    SAME(PACK({0x91, 1, 2, 3, 4, 5, 6}), {0x09, 0x91, 1, 2, 0x09, 0x91, 3, 4, 0x09, 0x91, 5, 6});
    SAME(PACK({0xc3, 5, 6}), {0x0c, 0xc3, 5, 0, 0x0c, 0xc3, 6, 0});
    // 揃っていないメッセージは、次のステータスで捨てる
    SAME(PACK({0x90, 0x3c, 0x81, 1, 2}), {0x08, 0x81, 1, 2});
    // ケーブル番号は上の 4 ビット
    UsbMidiPacker p(3);
    SAME(pack(p, {0x90, 1, 2, 0xf8}), {0x39, 0x90, 1, 2, 0x3f, 0xf8, 0, 0});
    UsbMidiPacker q(15);
    SAME(pack(q, {0xf0, 1, 0xf7}), {0xf7, 0xf0, 1, 0xf7});
}

void testSysex() {
    SAME(PACK({0xf0, 0xf7}), {0x06, 0xf0, 0xf7, 0});
    SAME(PACK({0xf0, 1, 0xf7}), {0x07, 0xf0, 1, 0xf7});
    SAME(PACK({0xf0, 1, 2, 0xf7}), {0x04, 0xf0, 1, 2, 0x05, 0xf7, 0, 0});
    SAME(PACK({0xf0, 1, 2, 3, 0xf7}), {0x04, 0xf0, 1, 2, 0x06, 3, 0xf7, 0});
    SAME(PACK({0xf0, 1, 2, 3, 4, 0xf7}), {0x04, 0xf0, 1, 2, 0x07, 3, 4, 0xf7});
    // GS リセット (11 バイト)
    SAME(PACK({0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0xf7}),
         {0x04, 0xf0, 0x41, 0x10, 0x04, 0x42, 0x12, 0x40, 0x04, 0x00, 0x7f, 0x00, 0x06, 0x41, 0xf7, 0});
    // $F7 のないまま次のステータスが来たら、$F7 を足して閉じる (残りが 0、1、2 バイト)
    SAME(PACK({0xf0, 1, 2, 0x90, 3, 4}), {0x04, 0xf0, 1, 2, 0x05, 0xf7, 0, 0, 0x09, 0x90, 3, 4});
    SAME(PACK({0xf0, 0x90, 3, 4}), {0x06, 0xf0, 0xf7, 0, 0x09, 0x90, 3, 4});
    SAME(PACK({0xf0, 1, 0x90, 3, 4}), {0x07, 0xf0, 1, 0xf7, 0x09, 0x90, 3, 4});
    SAME(PACK({0xf0, 1, 0xf0, 2, 0xf7}), {0x07, 0xf0, 1, 0xf7, 0x07, 0xf0, 2, 0xf7});
    SAME(PACK({0xf0, 1, 0xf6}), {0x07, 0xf0, 1, 0xf7, 0x05, 0xf6, 0, 0}); // 1 バイトで 2 つ
    SAME(PACK({0xf0, 1, 0xf4, 2, 0xf7}), {0x07, 0xf0, 1, 0xf7});
    // システムエクスクルーシブのあとは、ランニングステータスが消える
    SAME(PACK({0x90, 1, 2, 0xf0, 1, 0xf7, 3, 4}), {0x09, 0x90, 1, 2, 0x07, 0xf0, 1, 0xf7});
}

void testRealtimeAndCommon() {
    // リアルタイムは、メッセージの途中でもすぐ出し、途中のメッセージを壊さない
    SAME(PACK({0x90, 1, 0xf8, 2}), {0x0f, 0xf8, 0, 0, 0x09, 0x90, 1, 2});
    SAME(PACK({0xf0, 1, 0xfe, 2, 0xfa, 3, 0xf7}),
         {0x0f, 0xfe, 0, 0, 0x04, 0xf0, 1, 2, 0x0f, 0xfa, 0, 0, 0x06, 3, 0xf7, 0});
    SAME(PACK({0xfb, 0xfc, 0xff}), {0x0f, 0xfb, 0, 0, 0x0f, 0xfc, 0, 0, 0x0f, 0xff, 0, 0});
    // システムコモン。ランニングステータスは消える
    SAME(PACK({0xf1, 5, 0xf3, 6, 0xf2, 7, 8, 0xf6}),
         {0x02, 0xf1, 5, 0, 0x02, 0xf3, 6, 0, 0x03, 0xf2, 7, 8, 0x05, 0xf6, 0, 0});
    SAME(PACK({0x90, 1, 2, 0xf3, 5, 3, 4}), {0x09, 0x90, 1, 2, 0x02, 0xf3, 5, 0});
    // 未定義のステータス、ステータスのないデータ、始まりのない $F7 は捨てて数える
    UsbMidiPacker p;
    SAME(pack(p, {1, 0xf7, 0xf9, 0xfd, 0xf4, 0xf5}), {});
    CHECK_EQ(p.ignored(), 6u);
    SAME(pack(p, {0x90, 1, 0xf9, 2, 0xf4, 3, 4}), {0x09, 0x90, 1, 2}); // $F9 は途中でも影響せず、$F4 はランニングステータスを消す
    SAME(pack(p, {0xf0, 1, 0xfd, 2, 0xf7}), {0x04, 0xf0, 1, 2, 0x05, 0xf7, 0, 0});
}

void testRestart() {
    UsbMidiPacker p;
    pack(p, {0xf0, 1, 2, 3});
    p.restart(); // 途中のシステムエクスクルーシブも、
    SAME(pack(p, {4, 0xf8, 5, 0xf7, 0x90, 1, 2}), {0x0f, 0xf8, 0, 0, 0x09, 0x90, 1, 2});
    pack(p, {0x91, 1});
    p.restart(); // ランニングステータスも忘れる
    SAME(pack(p, {2, 3, 4, 0xc0, 5}), {0x0c, 0xc0, 5, 0});
}

// ランダムなバイト列でも、パケットの CIN と長さが合い、MIDI として正しいこと
void testRandom() {
    uint32_t r = 12345;
    UsbMidiPacker p;
    bool open = false; // システムエクスクルーシブの途中
    for (int i = 0; i < 300000; i++) {
        r = r * 1664525u + 1013904223u;
        const uint32_t v = r >> 16;
        const uint8_t b = (v & 0x700) == 0 ? (uint8_t)(0xf0 | (v & 15)) : (v & 0x300) == 0 ? (uint8_t)(0x80 | (v & 0x7f)) : (uint8_t)(v & 0x7f);
        int n = 0;
        p.feed(b, [&](const uint8_t* q, unsigned bytes) {
            n++;
            static const uint8_t kLen[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
            const unsigned cin = q[0] & 15;
            bool ok = kLen[cin] == bytes;
            for (unsigned k = bytes; k < 3; k++) ok = ok && q[1 + k] == 0;
            if (cin == 15) {
                ok = ok && q[1] >= 0xf8 && q[1] != 0xf9 && q[1] != 0xfd;
            } else if (cin >= 8) {
                ok = ok && !open && q[1] >> 4 == cin && q[2] < 0x80 && q[3] < 0x80;
            } else if (cin == 4 || cin == 6 || cin == 7 || (cin == 5 && q[1] == 0xf7)) {
                ok = ok && (open ? q[1] < 0x80 || q[1] == 0xf7 : q[1] == 0xf0);
                ok = ok && (cin == 4) == (q[bytes] != 0xf7);
                open = cin == 4;
            } else {
                ok = ok && !open && (cin == 5 ? q[1] == 0xf6 : q[1] > 0xf0 && q[1] < 0xf4);
            }
            if (!ok) {
                printf("  random %d: %02x %02x %02x %02x\n", i, q[0], q[1], q[2], q[3]);
                failures++;
            }
        });
        CHECK_EQ(n <= UsbMidiPacker::MAX_PACKETS, true);
        if (failures > 5) return;
    }
}

// 偽物の機器: submit() で 1 つの転送を預かり、complete() で終わらせる
struct Dev : UsbMidi {
    explicit Dev(Family f = GENERAL) : UsbMidi(f) { setPumper(OTHER); }
    uint64_t now = 1000000;
    Bytes got;       // 送り終えたパケット
    Bytes flying;    // 出している転送
    int kicks = 0;
    unsigned limit = 4; // 1 回の転送のバイト数の上限 (CH345 など、4 バイトまでしか受けられない機器がある)
    bool refuse = false, autoSend = true;
    bool submit(const uint8_t* d, unsigned n) override {
        CHECK_EQ(flying.empty(), true); // 1 つずつ
        CHECK_EQ(n > 0 && n % 4 == 0, true);
        CHECK_EQ(n <= limit, true);
        if (refuse) return false;
        flying.assign(d, d + n);
        return true;
    }
    void kick() override {
        kicks++;
        if (autoSend) send();
    }
    uint64_t nowUs() override { return now; }
    void complete(bool ok = true) {
        if (flying.empty()) return;
        if (ok) got.insert(got.end(), flying.begin(), flying.end());
        flying.clear();
        sent(ok);
    }
    void finishAll() {
        while (!flying.empty()) complete();
    }
    void step(uint64_t us) {
        now += us;
        pump(now);
    }
    void run(uint64_t us) { // 転送は終わらせない
        for (uint64_t t = 0; t < us; t += 1000) step(1000);
    }
    void drain() {
        for (int i = 0; i < 200000 && !(idle() && txIdle()); i++) {
            step(1000);
            finishAll();
        }
        CHECK_EQ(idle() && txIdle(), true);
    }
    void feed(const Bytes& b) {
        for (uint8_t x : b) midiByte(x);
    }
    // Machine のかわりに: 設定の送り直しを頼まれていたら始める (設定は空)
    bool restore() {
        const uint32_t request = takeRestoreRequest();
        if (request == 0) return false;
        midiRestore(request);
        return true;
    }
    // つなぎ、止めるバイトを送り終えるまで
    void join(unsigned maxPackets = 1, unsigned cable = 0) {
        attach(maxPackets, cable);
        pump(now);
        CHECK_EQ(restore(), true);
        drain();
    }
};

Bytes silence(bool mt32) {
    Bytes v;
    for (int ch = 0; ch < 16; ch++)
        for (int k = 0; k < 2; k++) {
            v.push_back(0x0b);
            v.push_back((uint8_t)(0xb0 | ch));
            v.push_back(k ? 123 : mt32 ? 64 : 120);
            v.push_back(0);
        }
    return v;
}
Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// 音を止めるバイト、gs と mt32。止めたあとの続き (ランニングステータス) も正しいパケットになる
void testSilence() {
    for (bool mt32 : {false, true}) {
        Dev d(mt32 ? x68k::MidiOut::MT32 : x68k::MidiOut::GENERAL);
        d.join();
        CHECK_EQ(d.got == silence(mt32), true);
        d.got.clear();
        d.feed({0x91, 1, 2, 3});
        d.midiReset();
        d.feed({4});
        d.drain();
        CHECK_EQ(d.got == Bytes({0x09, 0x91, 1, 2}) + silence(mt32) + Bytes({0x09, 0x91, 3, 4}), true);
        d.got.clear();
        d.feed({0xf0, 1, 2, 3, 4});
        d.midiReset(); // システムエクスクルーシブは $F7 で閉じる。音は止めたあと鳴らしていないが、$91 のデータを送ったので止める
        d.feed({5, 0xf7, 0x92, 7, 8});
        d.drain();
        CHECK_EQ(d.got == Bytes({0x04, 0xf0, 1, 2, 0x07, 3, 4, 0xf7}) + silence(mt32) + Bytes({0x09, 0x92, 7, 8}), true);
    }
}

// 線に出るバイト数で 31.25kbps に抑える。ランニングステータスは 1 つのメッセージを 3 バイトと数える
void testPacing() {
    Dev d;
    d.join();
    d.now += 100000;
    d.got.clear();
    d.feed({0x90});
    for (int i = 0; i < 1000; i++) d.feed({(uint8_t)(i & 0x7f), 0x40});
    const uint64_t t0 = d.now;
    while (d.got.size() < 1000 * 4) {
        d.step(500);
        d.finishAll();
        const uint64_t bytes = d.got.size() / 4 * 3;
        // 先に出してよいのは、FIFO の分 (12 バイト) と、パケット 1 つの端数まで
        if (bytes > (d.now - t0) / 320 + UsbMidi::DEFAULT_FIFO + 3) {
            printf("  too fast: %u bytes in %u us\n", (unsigned)bytes, (unsigned)(d.now - t0));
            failures++;
            return;
        }
    }
    const uint64_t took = d.now - t0;
    CHECK_EQ(took >= (3000 - 15) * 320u && took <= 3000 * 320u + 5000, true);
    CHECK_EQ(d.dropped(), 0u);
}

// 転送が遅い機器: キューとリングに溜めて、待たず、落とさず、順番も変わらない
void testBackpressure() {
    Dev d;
    d.join();
    d.got.clear();
    Bytes want;
    for (int i = 0; i < 2000; i++) {
        d.feed({0x90, (uint8_t)(i & 0x7f), (uint8_t)(i >> 7)});
        want = want + Bytes({0x09, 0x90, (uint8_t)(i & 0x7f), (uint8_t)(i >> 7)});
    }
    for (int i = 0; i < 1500; i++) {
        d.step(3000); // 3 ms に 1 つしか受けない
        d.complete();
    }
    CHECK_EQ(d.got.size(), 1500u * 4);
    d.drain();
    CHECK_EQ(d.got == want, true);
    CHECK_EQ(d.dropped() + d.discarded(), 0u);
}

// 1 回の転送に入れるパケットの数
void testTransferSize() {
    Dev d;
    d.limit = 16;
    d.join(4);
    d.got.clear();
    d.feed({0x90, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    d.step(100000);
    CHECK_EQ(d.flying.size(), 4u); // 1 つ目はすぐ出す
    d.complete();
    CHECK_EQ(d.flying.size() <= 16 && d.flying.size() >= 12, true); // 残りは、FIFO の分 (12 バイト) まで作ってある
    d.drain();
    CHECK_EQ(d.got.size(), 6u * 4);
}

// 線のどの区間でも、31.25kbps で送れる分と、FIFO の分 (12 バイトとパケットの端数) を超えて機器に届いていないこと。
// at は 1 パケットごとの届いた時刻、got はそのパケット (どれも線では 3 バイト)
bool paced(const std::vector<uint64_t>& at) {
    // 線に残っているバイト (us) を数える
    uint64_t busy = 0;
    for (size_t i = 0; i < at.size(); i++) {
        busy = (busy > at[i] ? busy : at[i]) + 3 * 320;
        if (busy - at[i] > (UsbMidi::DEFAULT_FIFO + 2) * 320u) {
            printf("  packet %zu: %u bytes waiting for the wire\n", i, (unsigned)((busy - at[i]) / 320));
            return false;
        }
    }
    return true;
}

// 転送が詰まり、一気に終わる (astra の指摘 1): 解けた直後も速く送らず、止まっていた時間を取り戻さない
void testStallRelease() {
    for (unsigned stall : {5u, 60u, 700u}) {
        for (unsigned packets : {1u, 16u}) {
            Dev d;
            d.limit = packets * 4;
            d.join(packets);
            d.now += 100000;
            d.got.clear();
            std::vector<uint64_t> at;
            auto finish = [&] {
                while (!d.flying.empty()) {
                    for (size_t i = 0; i < d.flying.size(); i += 4) at.push_back(d.now);
                    d.complete();
                }
            };
            Bytes want;
            for (int i = 0; i < 1000; i++) {
                const uint8_t k = (uint8_t)(i & 127), v = (uint8_t)(1 + i / 128);
                d.feed({0x90, k, v});
                want = want + Bytes({0x09, 0x90, k, v});
            }
            for (int round = 0; round < 3; round++) {
                for (int i = 0; i < 50; i++) d.step(1000), finish();
                for (unsigned i = 0; i < stall; i++) d.step(1000);
                finish();
                for (int i = 0; i < 20; i++) d.step(100), finish(); // すぐあとは細かく見る
            }
            for (int i = 0; i < 20000 && !(d.idle() && d.txIdle()); i++) d.step(1000), finish();
            CHECK_EQ(paced(at), true);
            CHECK_EQ(d.got == want, true);
            CHECK_EQ(d.txIdle() && d.drainedAt() <= d.now + 14 * 320, true);
        }
    }
}

// 機器がない: 捨てて動き続ける。あとからつなぐ、抜く、挿し直す
void testHotplug() {
    Dev d;
    d.midiReset();
    for (int i = 0; i < 1000; i++) {
        d.feed({0x90, 1, 2});
        d.step(960);
    }
    CHECK_EQ(d.idle() && d.txIdle(), true);
    CHECK_EQ(d.kicks, 0);
    CHECK_EQ(d.muted(), 3000u);
    CHECK_EQ(d.takeRestoreRequest(), 0u);
    // 機器がない間の止める頼みは、すぐに済む
    uint32_t gen = d.requestSilence();
    d.step(0);
    CHECK_EQ(d.silenced(gen) && d.idle(), true);
    // つないだら、止めるバイトと設定が先。それまでのバイトは、リアルタイムも、普通のリセットのあとのものも送らない
    d.feed({0xf0, 1, 2, 3});
    d.attach(1);
    d.feed({4, 5, 0xf8, 6, 0xf7, 0x90, 3, 4});
    d.midiReset();
    d.feed({0x90, 5, 6});
    d.run(100000);
    CHECK_EQ(d.got.empty() && d.flying.empty() && d.idle(), true);
    const uint32_t request = d.takeRestoreRequest();
    CHECK_EQ(request != 0, true);
    CHECK_EQ(d.takeRestoreRequest(), 0u);
    // 頼みによらない送り直し (ステートを読んだとき) や、前の頼みに応えたものでは、送り始めない
    for (uint32_t old : {0u, request - 1, (request - 5) & x68k::MidiOut::RESTORE_REQUEST_MASK}) {
        d.midiRestore(old);
        d.feed({0x90, 5, 6});
    }
    d.run(100000);
    CHECK_EQ(d.got.empty() && d.flying.empty() && d.idle(), true);
    d.feed({7, 8});
    d.midiRestore(request);
    d.feed({0xc0, 9, 0x90, 3, 4});
    d.drain();
    CHECK_EQ(d.got == silence(false) + Bytes({0x0c, 0xc0, 9, 0, 0x09, 0x90, 3, 4}), true);
    d.got.clear();
    // 転送の途中で抜く。残ったものは、次の機器に送らない
    d.feed({0x90, 1, 2, 3, 4, 5, 6});
    d.run(200000);
    CHECK_EQ(d.flying.size(), 4u);
    CHECK_EQ(d.txIdle(), false);
    d.detach();
    d.flying.clear();
    CHECK_EQ(d.txIdle(), true);
    d.midiReset();
    d.run(1000000);
    CHECK_EQ(d.idle(), true);
    // 挿し直した機器で、ケーブル番号を変えられる
    d.join(1, 2);
    CHECK_EQ(d.got.size(), 32u * 4);
    for (size_t i = 0; i < d.got.size(); i += 4) CHECK_EQ(d.got[i], 0x2b);
    d.got.clear();
    d.feed({0x90, 1, 2});
    d.drain();
    SAME(d.got, {0x29, 0x90, 1, 2});
    d.midiReset();
    d.drain();
    d.got.clear();
    d.midiReset(); // 何も鳴らしていないので、送らない
    d.drain();
    CHECK_EQ(d.got.size(), 0u);
    // 止めるバイトの途中で替わったら、新しい機器に初めから送り、頼みはそこで済む
    d.feed({0x90, 1, 2});
    gen = d.requestSilence();
    d.run(10000);
    d.finishAll();
    CHECK_EQ(d.silenced(gen), false);
    d.detach();
    d.flying.clear();
    d.got.clear();
    d.attach(1);
    for (int i = 0; i < 100; i++) d.step(1000), d.finishAll();
    CHECK_EQ(d.silenced(gen) && d.got == silence(false), true);
}

// 頼みの番号は 18 ビットで一周する (0 は使わない)。一周のあたりでも、今の頼みに応えたものだけを受け取る
void testRequestWrap() {
    static Dev d;
    uint32_t last = 0;
    bool ok = true;
    const uint32_t mask = x68k::MidiOut::RESTORE_REQUEST_MASK;
    for (uint32_t i = 0; i < mask + 50; i++) {
        d.attach(1);
        d.pump(d.now);
        const uint32_t request = d.takeRestoreRequest();
        ok = ok && request != 0 && request == (last == mask ? 1 : last + 1);
        if (i < 20 || i > mask - 20) {
            d.now += 100000;
            d.got.clear();
            d.midiRestore(last);
            d.drain();
            ok = ok && d.got.empty();
            d.midiRestore(request);
            d.drain();
            ok = ok && d.got.size() == 32 * 4;
        }
        last = request;
    }
    CHECK_EQ(ok, true);
}

struct FakeClock : platform::PlayoutClock {
    uint32_t frames = 0;
    uint32_t written() const override { return frames; }
    void setSeq(uint32_t s) { setSeqForTest(s); }
};

// 送る時刻を待っているノートを残したまま挿し直す (astra の指摘 2): 新しい機器には、復元より前のノートを送らない
void testReplugWhileHeld() {
    for (int full = 0; full < 2; full++) {
        FakeClock c;
        Dev d;
        d.setClock(&c, 500000);
        d.join();
        d.got.clear();
        c.update(d.now, 0, 1920, true); // 40ms + 500ms 待つ
        d.feed({0x90, 1, 2});
        d.midiReset(); // X68000 のリセットの印では、送り始めない
        d.midiRestore(0); // 前の頼みによる送り直しも、つないだあとのものではない
        d.feed({0x90, 3, 4});
        if (full)
            while (d.dropped() == 0) d.midiByte(0x22); // リングが満杯のまま挿し直す
        d.detach();
        d.attach(1, 1);
        d.feed({0x90, 5, 6}); // 頼みが届く前
        d.step(1000);
        d.finishAll();
        if (!full) CHECK_EQ(d.got.empty(), true);
        CHECK_EQ(d.restore(), true);
        d.feed({0x91, 7, 8});
        for (int i = 0; i < 700; i++) {
            d.step(1000);
            d.finishAll();
            if (d.restore()) d.feed({0x91, 7, 8});
        }
        CHECK_EQ(d.idle() && d.txIdle(), true);
        // 満杯だったときは、あふれたことで止めるバイトを先に 1 度送っている
        Bytes want = silence(false) + Bytes({0x09, 0x91, 7, 8});
        for (size_t i = 0; i < want.size(); i += 4) want[i] |= 0x10;
        const bool tail = d.got.size() >= want.size() && Bytes(d.got.end() - (long)want.size(), d.got.end()) == want;
        CHECK_EQ(tail, true);
        for (size_t i = 0; i + 4 < d.got.size(); i += 4) CHECK_EQ(d.got[i], 0x1b);
    }
}

// パケットを作っている途中で機器が替わる (astra の指摘 3): 前の機器に向けたパケットは、新しい機器に入らない
struct SwapDev : Dev {
    bool swap = false;
    bool canPut() override { // beforePump() のあと、パケットを作る前
        const bool r = UsbMidi::canPut();
        if (swap) {
            swap = false;
            detach();
            flying.clear();
            attach(1, 2);
        }
        return r;
    }
};
void testSwapWhilePacking() {
    SwapDev d;
    d.join();
    d.got.clear();
    d.feed({0x90, 1, 2, 3, 4, 0xf0, 1, 2, 3});
    d.swap = true;
    d.step(1000);
    d.finishAll();
    CHECK_EQ(d.got.empty(), true);
    CHECK_EQ(d.discarded() > 0, true);
    d.run(50000);
    CHECK_EQ(d.got.empty() && d.flying.empty(), true);
    CHECK_EQ(d.restore(), true);
    d.feed({0x90, 5, 6});
    d.drain();
    Bytes want = silence(false) + Bytes({0x09, 0x90, 5, 6});
    for (size_t i = 0; i < want.size(); i += 4) want[i] |= 0x20;
    CHECK_EQ(d.got == want, true);
}

// ランニングステータスで送り続けてリングがあふれる (astra の指摘 4): すぐに止め、設定を送り直してから演奏に戻る
void testOverflow() {
    Dev d;
    d.join();
    d.got.clear();
    // 8 つ前に鳴らしたノートを止めながら、線の速さいっぱいで鳴らし続ける (線では 1.5 倍になる)
    double credit = 0;
    unsigned n = 0, restores = 0;
    uint8_t running = 0x90;
    size_t silencedAt = 0;
    uint32_t seen = 0;
    d.midiByte(running);
    for (int ms = 0; ms < 40000; ms++) {
        for (credit += 3.125; credit >= 2; credit -= 2, n++)
            d.feed({(uint8_t)((n / 2 + (n & 1 ? 120 : 0)) % 128), (uint8_t)(n & 1 ? 0 : 64)});
        if (d.overflows() != seen) {
            seen = d.overflows();
            silencedAt = d.got.size();
        }
        d.step(1000);
        d.finishAll();
        if (d.restore()) {
            restores++;
            d.feed({0xc0, 5, running}); // 設定と、読みかけの状態
        }
        if (silencedAt != 0 && d.got.size() >= silencedAt + 40 * 4) {
            // あふれたあとに届くのは、作ってあった数パケット、止めるバイト、設定
            const Bytes got(d.got.begin() + (long)silencedAt, d.got.end());
            const Bytes block = silence(false);
            bool found = false;
            for (size_t i = 0; i <= 5 * 4 && i + block.size() <= got.size(); i += 4)
                found |= Bytes(got.begin() + (long)i, got.begin() + (long)(i + block.size())) == block;
            CHECK_EQ(found, true);
            silencedAt = 0;
        }
    }
    CHECK_EQ(restores >= 2 && restores == d.overflows(), true);
    CHECK_EQ(d.dropped() > 0 && d.dropped() < 100 * restores, true); // 捨て続けない
    for (int i = 0; i < 8; i++) // 残りのノートオフ
        d.feed({(uint8_t)((n / 2 + 127 - 7 + i) % 128), 0});
    d.drain();
    bool on[128] = {};
    for (size_t i = 0; i < d.got.size(); i += 4) {
        if (d.got[i] == 0x09 && d.got[i + 1] == 0x90) on[d.got[i + 2]] = d.got[i + 3] != 0;
        else if (d.got[i + 1] == 0xb0 && d.got[i + 2] >= 120)
            for (bool& x : on) x = false;
    }
    unsigned left = 0;
    for (bool x : on) left += x;
    CHECK_EQ(left, 0u);
}

// 普通の止める頼みの番号と区切りを読み手が読んだ直後にあふれても、溜まったノートは止めたあとに届かない
void testOverflowDuringSilence() {
    struct Hook : Dev {
        bool arm = false;
        void betweenReads() override {
            if (!arm) return;
            arm = false;
            while (overflows() == 0) feed({0x90, 60, 100});
        }
    } d;
    d.join();
    d.feed({0x91, 1, 2}); // 鳴っている音 (なければ、止めるバイトは送らない)
    for (int i = 0; i < 100; i++) {
        d.step(1000);
        d.finishAll();
    }
    d.feed({0x91, 3, 4});
    (void)d.requestSilence();
    d.got.clear();
    d.arm = true;
    for (int i = 0; i < 200; i++) {
        d.step(1000);
        d.finishAll();
    }
    CHECK_EQ(d.idle() && d.txIdle(), true);
    CHECK_EQ(d.got == silence(false), true);
}

// 詰まって空きがない間は、送る側のコアは眠ってよい (astra の指摘 12)
void testSleepWhileStuck() {
    Dev d;
    d.setPumper(platform::UartMidi::SELF);
    d.attach(1);
    d.idleWork();
    CHECK_EQ(d.restore(), true);
    d.feed({0x90, 1, 2, 3, 4});
    int busy = 0;
    for (int i = 0; i < 1000; i++) {
        d.now += 100;
        busy += d.idleWork();
    }
    CHECK_EQ(busy, 0);
    CHECK_EQ(d.idle(), false);
    for (int i = 0; i < 10000 && !(d.idle() && d.txIdle()); i++) {
        d.finishAll();
        d.now += 100;
        d.idleWork();
    }
    CHECK_EQ(d.got == silence(false) + Bytes({0x09, 0x90, 1, 2, 0x09, 0x90, 3, 4}), true);
}

// 転送の失敗と、終わらない転送
void testFailures() {
    Dev d;
    d.join();
    d.feed({0x90, 1, 2, 3, 4});
    d.step(100000);
    CHECK_EQ(d.checkStall(d.now + UsbMidi::STALL_US - 1), false);
    d.complete(false);
    CHECK_EQ(d.failed(), true);
    CHECK_EQ(d.online(), false);
    d.drain(); // 捨てて空く
    d.join();
    CHECK_EQ(d.failed(), false);
    d.feed({0x90, 1, 2});
    d.step(100000);
    CHECK_EQ(d.checkStall(d.now + UsbMidi::STALL_US), true);
    CHECK_EQ(d.failed() && !d.online(), true);
    d.flying.clear();
    d.sent(true); // 止まったとみなしたあとに終わっても、何もしない
    CHECK_EQ(d.online(), false);
    d.join();
    d.refuse = true;
    d.feed({0x90, 1, 2});
    d.step(100000);
    CHECK_EQ(d.failed(), true);
    CHECK_EQ(d.checkStall(d.now + 10 * UsbMidi::STALL_US), false);
}

// 期限のある止める頼み: 溜まったバイトを捨てて、期限までに止めるバイトを線に出し終える。txIdle() は転送が終わるまで false
void testDeadline() {
    Dev d;
    d.join();
    d.got.clear();
    d.feed({0xc0});
    for (int i = 0; i < 500; i++) d.feed({(uint8_t)(i & 0x7f)}); // 1 バイトが 2 バイトになる: 1000 バイト、320ms
    d.step(1000);
    d.finishAll();
    const uint64_t deadline = d.now + 299000;
    const uint32_t gen = d.requestSilence(deadline);
    while (!d.silenced(gen) && d.now < deadline) {
        d.step(1000);
        if (!d.silenced(gen)) d.finishAll();
    }
    CHECK_EQ(d.silenced(gen), true);
    CHECK_EQ(d.drainedAt() <= deadline, true);
    CHECK_EQ(d.flushed() > 0, true);
    CHECK_EQ(d.txIdle(), false);
    d.finishAll();
    CHECK_EQ(d.txIdle(), true);
    const Bytes tail = silence(false);
    CHECK_EQ(d.got.size() > tail.size() && Bytes(d.got.end() - (long)tail.size(), d.got.end()) == tail, true);
}

// スレッドが進まなくなったかを見る。全体の時間では見ない: 混んだ機械では、正しく動いていても何分もかかる (#746)
class Stall {
public:
    // 初めて呼んでから、progress が 60 秒のあいだ変わらなければ true。一度 true になったら、変わらない
    bool stalled(uint64_t progress) {
        const auto now = std::chrono::steady_clock::now();
        if (stalled_) return true;
        if (!started_ || progress != last_) {
            started_ = true;
            last_ = progress;
            since_ = now;
        }
        return stalled_ = now - since_ > std::chrono::seconds(60);
    }

private:
    uint64_t last_ = 0;
    std::chrono::steady_clock::time_point since_;
    bool started_ = false, stalled_ = false;
};

// 書き手、パケットを作る側、転送の側が別のスレッド。順番どおりに、1 つも落とさずに届く
struct ThreadDev : UsbMidi {
    ThreadDev() : UsbMidi(GENERAL) {}
    std::atomic<bool> pending{false};
    Bytes got;
    bool submit(const uint8_t* d, unsigned n) override {
        got.insert(got.end(), d, d + n);
        pending = true;
        submits++;
        return true;
    }
    void kick() override { kicks++; }
    std::atomic<unsigned> submits{0};
    std::atomic<unsigned> kicks{0};
    std::atomic<uint64_t> clock{1000000};
    uint64_t nowUs() override { return clock; }
};
void testThreads() {
    static ThreadDev d;
    d.attach(3);
    d.setPumper(platform::UartMidi::SELF);
    d.idleWork();
    const uint32_t request = d.takeRestoreRequest();
    CHECK_EQ(request != 0, true);
    std::atomic<bool> stop{false};
    std::thread usb([&] {
        while (!stop) {
            if (d.pending.exchange(false)) d.sent(true);
            d.send();
            std::this_thread::yield();
        }
    });
    d.midiRestore(request);
    Stall stall; // 転送が進まなければ、失敗にする
    const int N = 20000;
    for (int i = 0; i < N; i++) {
        d.midiByte(0x90);
        d.midiByte((uint8_t)(i & 0x7f));
        d.midiByte((uint8_t)(i >> 7 & 0x7f));
        d.clock += 960;
        while (d.backlog() > 8000 && !stall.stalled(d.submits)) { // 本物の時間では、転送のスレッドが追いつくまで待つ
            d.clock += 1000;
            d.idleWork();
            std::this_thread::yield();
        }
    }
    while (!(d.idle() && d.txIdle()) && !stall.stalled(d.submits)) {
        d.clock += 1000;
        d.idleWork();
        std::this_thread::yield();
    }
    stop = true;
    usb.join();
    CHECK_EQ(d.idle() && d.txIdle(), true);
    CHECK_EQ(d.dropped() + d.discarded(), 0u);
    const size_t head = silence(false).size();
    CHECK_EQ(d.got.size(), head + (size_t)N * 4);
    CHECK_EQ(d.packets(), 32u + N);
    if (d.got.size() != head + (size_t)N * 4) return;
    for (int i = 0; i < N; i++)
        if (d.got[head + i * 4 + 2] != (i & 0x7f) || d.got[head + i * 4 + 3] != (i >> 7 & 0x7f)) {
            printf("  message %d is wrong\n", i);
            failures++;
            return;
        }
}

// パケットを作る側が動き続ける間に、転送の側が抜き差しする。機器ごとにケーブル番号を変え、前の機器に向けたパケットが届かないこと、
// どの機器にも止めるバイトから届くことを見る
struct ReplugDev : UsbMidi {
    ReplugDev() : UsbMidi(GENERAL) {}
    unsigned cable = 0, first = 0;
    std::atomic<unsigned> wrongCable{0}, wrongOrder{0}, restarts{0}, transfers{0};
    bool pending = false;
    bool submit(const uint8_t* d, unsigned n) override {
        for (unsigned i = 0; i < n; i += 4) {
            if (d[i] >> 4 != cable) wrongCable++;
            // 止めるバイトの途中でリングがあふれたら、初めから送り直す (転送のスレッドが長く止められると起きる)
            if (first > 0 && first < 32 && d[i + 1] == 0xb0 && d[i + 2] == 120) {
                first = 0;
                restarts++;
            }
            if (first < 32 && (d[i + 1] != (0xb0 | first / 2) || d[i + 2] != (first & 1 ? 123 : 120))) wrongOrder++;
            first++;
        }
        transfers++;
        pending = true;
        return true;
    }
    void kick() override {}
    std::atomic<uint64_t> clock{1000000};
    uint64_t nowUs() override { return clock; }
};
void testReplugThreads() {
    static ReplugDev d;
    d.setPumper(platform::UartMidi::SELF);
    std::atomic<bool> stop{false};
    std::atomic<unsigned> links{0};
    std::thread usb([&] {
        for (unsigned i = 0; !stop || i % 700 != 0; i++) {
            if (i % 700 == 0) {
                d.detach();
                d.pending = false;
                d.cable = ++links & 15;
                d.first = 0;
                if (links % 3 == 0) std::this_thread::yield();
                d.attach(1 + links % 4, d.cable);
            }
            if (d.pending) {
                d.pending = false;
                d.sent(true);
            }
            d.send();
            if (i % 16 == 0) std::this_thread::yield();
        }
    });
    unsigned restores = 0;
    // 機械が混んでいて転送のスレッドがなかなか動かなくても、抜き差しと転送が十分に起きるまで続ける
    Stall stall;
    auto enough = [&] { return links > 20 && restores > 10 && d.transfers > 1000; };
    // まだ足りないものだけを進みとして数える (足りたものが増え続けても、残りが止まっていれば失敗にする)
    auto progress = [&] { return std::min(links.load(), 21u) + std::min(restores, 11u) + std::min(d.transfers.load(), 1001u); };
    for (int i = 0; i < 300000 || !enough(); i++) {
        if (i >= 300000) {
            if (stall.stalled(progress())) break;
            std::this_thread::yield();
        }
        if (const uint32_t request = d.takeRestoreRequest()) {
            d.midiRestore(request);
            restores++;
        }
        d.midiByte(0x90);
        d.midiByte((uint8_t)(i & 0x7f));
        d.midiByte(1);
        d.clock += 960;
    }
    stop = true;
    usb.join();
    printf("  replug: %u links, %u restores, %u transfers, %u stale packets, %u bytes muted, %u overflows, %u restarts\n",
           links.load(), restores, d.transfers.load(), d.discarded(), d.muted(), d.overflows(), d.restarts.load());
    CHECK_EQ(d.wrongCable.load(), 0u);
    CHECK_EQ(d.wrongOrder.load(), 0u);
    CHECK_EQ(d.restarts.load() <= d.overflows(), true);
    CHECK_EQ(enough(), true);
}

// 音を取り出す側を真似て、書いたフレームが線に出る時刻を当てる
void testPlayoutClock() {
    uint64_t due = 0;
    {
        FakeClock c;
        CHECK_EQ(c.dueUs(0, due), false); // まだ分からない
        c.update(1000000, 100, 480, true);
        CHECK_EQ(c.dueUs(100, due), true);
        CHECK_EQ(due, 1010000u);
        CHECK_EQ(c.dueUs(100 + 960, due) && due == 1030000u, true);
        CHECK_EQ(c.dueUs(100 - 48, due) && due == 1009000u, true); // もう取り出したフレーム
    }
    // 768 フレームずつ取り出すデバイス (HDMI)。割り込みは 0〜200us 遅れる。フレームの番号は途中で 2^32 を超える
    for (uint32_t rate : {48000u, 48005u, 47990u}) {
        FakeClock c;
        const uint32_t start = 0xffffffffu - 48000u;
        uint32_t next = start;
        uint64_t reads = 0, readAt = 0;
        int64_t worst = 0;
        for (uint64_t t = 0; t < 4000000; t += 1000) {
            while (true) { // k 回目の取り出しは k * 768 フレーム分の時間のあと
                const uint64_t at = reads * 768 * 1000000 / rate + reads * 7919 % 200;
                if (at > t) break;
                readAt = at;
                next += 768;
                reads++;
            }
            const uint64_t gone = (t - readAt) * 48000 / 1000000;
            c.update(t, next, 2 * 768 - (uint32_t)(gone < 768 ? gone : 768), true);
            if (t < 500000) continue;
            // n 番目のフレームは、取り出した次のバッファの切り替えで出始める
            const uint32_t n = next + 500;
            const uint64_t real = (uint64_t)(uint32_t)(n - start + 768) * 1000000 / rate;
            CHECK_EQ(c.dueUs(n, due), true);
            const int64_t e = (int64_t)(due - real);
            if (e > worst) worst = e;
            if (-e > worst) worst = -e;
        }
        CHECK_EQ(worst < 400, true);
    }
    // 更新の番号が一周しても、「まだ分からない」に戻らない (astra の指摘 7)
    {
        FakeClock c;
        c.update(1000000, 0, 480, true);
        c.setSeq(0xfffffffcu);
        for (uint32_t i = 1; i < 6; i++) {
            c.update(1000000 + i * 1000, i * 48, 480, true);
            CHECK_EQ(c.dueUs(i * 48, due) && due == 1010000u + i * 1000, true);
        }
    }
    // 待っている間に何度も途切れても、それぞれの途切れの前のフレームの時刻は変わらない (astra の指摘 6)
    {
        FakeClock c;
        uint64_t now = 1000000, want[10];
        for (uint32_t k = 0; k < 10; k++) {
            const uint32_t next = k * 960; // 20ms ごとに途切れ、15ms ずつ遅れる
            c.update(now, next, 480, true);
            CHECK_EQ(c.dueUs(next + 100, want[k]), true);
            c.update(now + 20000, next + 960, 480, true);
            c.update(now + 21000, next + 960, 1920, false);
            now += 35000;
            for (uint32_t i = 0; i <= k; i++) CHECK_EQ(c.dueUs(i * 960 + 100, due) && due == want[i], true);
        }
    }
    // 出力が止まって、リングの余り (4800 フレーム) を捨てた: 捨てたフレームと、その前のフレームの時刻は、残ったフレームより
    // 遅くならず、順番も変わらない。止まっている間に途切れとみなした分があっても、なくても
    for (bool playing : {true, false}) {
        for (uint32_t queuedBefore : {480u, 9600u}) { // 9600: 止まる前の出力のほうが遅れが大きい
            FakeClock c;
            uint64_t now = 1000000;
            for (uint32_t i = 0; i < 100; i++) c.update(now += 1000, i * 48, queuedBefore, true);
            const uint32_t next = 99 * 48;
            for (int i = 0; i < 100; i++) c.update(now += 1000, next, queuedBefore, playing);
            c.update(now += 1000, next + 4800, 1536, true);
            CHECK_EQ(c.dueUs(next + 4800, due) && due == now + 32000, true);
            CHECK_EQ(c.dueUs(next + 4800 + 480, due) && due == now + 42000, true);
            CHECK_EQ(c.dueUs(next + 4799, due) && due <= now + 32000 && due + 30 > now + 32000, true);
            CHECK_EQ(c.dueUs(next + 2400, due) && due <= now, true); // もう過ぎているので、すぐに送る
            bool ok = true;
            for (uint32_t n = next - 480; n < next + 4800; n++) ok = ok && c.dueUs(n, due) && due <= now + 32000;
            CHECK_EQ(ok, true);
        }
    }
    // 送るほうは先に入れたものから出すので、隣り合うフレームの時刻は、どこでも前より小さくならない (astra の指摘)。待ち、停止、捨てる
    // 量、続けて 2 回の途切れを変えて見る
    {
        unsigned cases = 0, backward = 0, future = 0;
        for (uint32_t queued1 : {336u, 1536u, 9600u}) for (uint32_t queued2 : {336u, 1536u, 9600u}) for (uint32_t queued3 : {336u, 1536u, 9600u})
        for (int stop1 : {5, 100, 400}) for (int stop2 : {0, 5, 100}) for (uint32_t drop1 : {0u, 400u, 4800u, 14000u}) for (uint32_t drop2 : {0u, 400u, 4800u})
        for (int run : {0, 3, 50}) for (bool playing : {true, false}) {
            FakeClock c;
            uint64_t now = 1000000;
            const uint32_t start = 0xffffffffu - 6000; // 番号の一周もまたぐ
            uint32_t next = start;
            for (int i = 0; i < 60; i++) c.update(now += 1000, next += 48, queued1, true);
            for (int i = 0; i < stop1; i++) c.update(now += 1000, next, queued1, playing);
            c.update(now += 1000, next += drop1, queued2, true);
            for (int i = 0; i < run; i++) c.update(now += 1000, next += 48, queued2, true);
            for (int i = 0; i < stop2; i++) c.update(now += 1000, next, queued2, playing);
            c.update(now += 1000, next += drop2, queued3, true);
            for (int i = 0; i < run; i++) c.update(now += 1000, next += 48, queued3, true);
            cases++;
            uint64_t last = 0, at = 0;
            bool down = false;
            for (uint32_t n = start - 100; n != next + 2000; n++) {
                if (!c.dueUs(n, at) || at < last) down = true;
                last = at;
            }
            if (down) backward++;
            // もう取り出したか捨てたフレームは、次に出るフレームより遅くならない
            if (!c.dueUs(next, at) || !c.dueUs(start, last) || last > at) future++;
        }
        printf("  playout clock: %u cases, %u go backward, %u late\n", cases, backward, future);
        CHECK_EQ(backward, 0u);
        CHECK_EQ(future, 0u);
    }
    // 止まって動き直したら、すぐに合わせ直す
    FakeClock c;
    for (int i = 0; i < 100; i++) c.update(1000000 + (uint64_t)i * 1000, (uint32_t)i * 48, 480, true);
    c.update(9000000, 5000, 1920, false);
    CHECK_EQ(c.dueUs(5000, due) && due == 9040000u, true);
    // 途切れる前に取り出されていたフレームは、途切れる前の時刻のまま (4752 番が 1109000us に出ていた)
    CHECK_EQ(c.dueUs(4999, due) && due == 1114145u, true);
    c.update(9500000, 6000, 480, true);
    CHECK_EQ(c.dueUs(6000, due) && due == 9510000u, true);
}

// 同じ所の音が出る時刻まで待って送る
void testHold() {
    FakeClock c;
    Dev d;
    d.setClock(&c, 0);
    d.join(); // 時刻がまだ分からなければ、すぐに送る
    d.got.clear();
    // 40ms の遅れ。X68000 の 1 フレームの中の 2 つのノートを、まとめて受ける
    const uint64_t t0 = d.now;
    c.update(t0, 0, 480, true);
    c.frames = 1440; // 線に出るのは t0 + 10ms + 30ms
    d.feed({0x90, 1, 2});
    c.frames = 1920; // その 10ms あと
    d.feed({0x90, 3, 4});
    d.run(39000);
    CHECK_EQ(d.flying.empty() && d.got.empty(), true);
    CHECK_EQ(d.idle(), false);
    d.run(3000);
    d.finishAll();
    SAME(d.got, {0x09, 0x90, 1, 2});
    CHECK_EQ(d.holdUs(), 40000u);
    d.run(7000); // t0 + 49ms
    d.finishAll();
    CHECK_EQ(d.got.size(), 4u);
    d.run(4000);
    d.finishAll();
    SAME(d.got, {0x09, 0x90, 1, 2, 0x09, 0x90, 3, 4});
    // 止める頼みが来たら、待っているバイトもすぐに送り、そのあとに止める
    d.got.clear();
    c.update(d.now, 0, 48000 / 2, false);
    c.frames = 0;
    d.feed({0x90, 5, 6});
    d.run(5000);
    CHECK_EQ(d.got.empty() && d.flying.empty(), true);
    const uint32_t gen = d.requestSilence();
    for (int i = 0; i < 200; i++) {
        d.step(1000);
        d.finishAll();
    }
    CHECK_EQ(d.silenced(gen), true);
    CHECK_EQ(d.got.size(), 4u + 32u * 4u);
    // 自分で送るコア (SELF): 待っている間は、眠ってよいと答える
    Dev s;
    s.setClock(&c, 0);
    c.update(s.now, 0, 0, false);
    s.join();
    s.setPumper(platform::UartMidi::SELF);
    c.update(s.now, 0, 4800, false);
    s.feed({0x90, 1, 2});
    CHECK_EQ(s.idleWork(), false);
    CHECK_EQ(s.idle(), false);
    s.now += 100000;
    CHECK_EQ(s.idleWork(), true);
    // 微調整: 遅らせる、早める (受けた時刻より前にはならない)
    for (int trim : {20000, -30000, -90000}) {
        Dev e;
        e.setClock(&c, trim);
        c.update(e.now, 0, 0, false);
        e.join();
        e.now += 100000; // 止めるバイトが線に出終えるまで
        c.update(e.now, 0, 1920, false);
        e.feed({0xf8});
        e.pump(e.now);
        for (int i = 0; i < 100 && !e.idle(); i++) e.step(1000);
        CHECK_EQ(e.holdUs(), (uint32_t)(40000 + trim > 0 ? 40000 + trim : 0));
    }
    // 音を出していないときは、微調整だけ
    Dev n;
    n.setClock(nullptr, 15000);
    n.join();
    n.feed({0xf8});
    for (int i = 0; i < 100 && !n.idle(); i++) n.step(1000);
    CHECK_EQ(n.holdUs(), 15000u);
    // 待っている間に見積もりが変われば、それに合わせる (早まる、遅くなる)
    for (uint32_t queued : {960u, 3840u}) {
        Dev f;
        f.setClock(&c, 0);
        c.update(f.now, 0, 0, false);
        f.join();
        c.update(f.now, 0, 1920, false);
        f.feed({0xf8});
        f.step(1000);
        c.update(f.now, 0, queued, false);
        for (int i = 0; i < 200 && !f.idle(); i++) f.step(1000);
        CHECK_EQ(f.holdUs(), 1000 + queued * 1000 / 48);
    }
    // 音が出ないままなら、2 秒で送る
    Dev g;
    g.setClock(&c, 0);
    c.update(g.now, 0, 0, false);
    g.join();
    c.update(g.now, 0, 1920, false);
    g.feed({0xf8});
    for (int i = 0; i < 3000 && !g.idle(); i++) {
        g.step(1000);
        c.update(g.now, 0, 1920, false);
    }
    CHECK_EQ(g.holdUs(), 2000000u);
}

// 受けたときに時計を読めなかったバイト (時計を書いている途中) は、受けた時刻から微調整の分だけ待つ。音より早くなることはあっても、
// 後ろのバイトを待たせない
void testUnreadableClock() {
    for (int trim : {0, 20000, 500000, -30000}) {
        uint64_t at[2][3] = {}; // 読めたときと読めなかったときの、3 つのノートを出した時刻
        for (int broken = 0; broken < 2; broken++) {
            FakeClock c;
            Dev d;
            d.setClock(&c, trim);
            d.join();
            d.run(1000000); // 止めるバイトを出し終える
            d.finishAll();
            d.got.clear();
            const uint64_t t0 = d.now;
            c.update(t0, 0, 480, true);
            c.setSeq(100);
            for (uint8_t k = 0; k < 3; k++) {
                c.frames = 1440 + k * 480u;
                if (broken && k == 1) c.setSeq(101); // 書いている途中のまま
                d.feed({0x90, k, 2});
                c.setSeq(100);
            }
            for (int i = 0; i < 1000 && d.got.size() < 12; i++) {
                const size_t before = d.got.size();
                d.step(1000);
                d.finishAll();
                for (size_t k = before / 4; k < d.got.size() / 4; k++) at[broken][k] = d.now - t0;
            }
            SAME(d.got, {0x09, 0x90, 0, 2, 0x09, 0x90, 1, 2, 0x09, 0x90, 2, 2});
        }
        CHECK_EQ(at[1][0], at[0][0]);
        CHECK_EQ(at[1][1] <= at[0][1], true);
        CHECK_EQ(at[1][2], at[0][2]);
    }
}

} // namespace

int main() {
    testPlayoutClock();
    testHold();
    testUnreadableClock();
    testChannel();
    testSysex();
    testRealtimeAndCommon();
    testRestart();
    testRandom();
    testSilence();
    testPacing();
    testBackpressure();
    testTransferSize();
    testStallRelease();
    testHotplug();
    testReplugWhileHeld();
    testRequestWrap();
    testSwapWhilePacking();
    testOverflow();
    testOverflowDuringSilence();
    testSleepWhileStuck();
    testFailures();
    testDeadline();
    testThreads();
    testReplugThreads();
    return finish();
}
