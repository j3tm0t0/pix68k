// USB にだけ音を出しているとき (もとの出力を動かせない) に、USB DAC を抜き差ししても、音のリングバッファを読むものが
// いつも 1 つあることのテスト (#650)。CKernel::DrainNullAudio() と CUsbAudio::Service() と同じ順で、本物の
// AudioRing、AudioRouter、UsbAudioRoute、SampleClock を 1ms ずつ動かす。リングバッファが満杯なら push() は待たずに捨てるので、
// 読むものがなくても X68000 は止まらないが、音に合わせて送る MIDI が遅れる
#include "platform/sample_clock.h"
#include "platform/usb_audio.h"
#include "test_check.h"
#include "x68k/sound.h"

#include <initializer_list>
#include <memory>

using namespace platform;

namespace {

constexpr unsigned GOAL = 1920; // 20ms の 2 倍 (鳴らし始める量)
constexpr unsigned PERIOD_MS = 7, FRAMES = 336;

struct Rig {
    std::unique_ptr<x68k::AudioRing> ring = std::make_unique<x68k::AudioRing>();
    AudioRouter router{ring.get()};
    UsbAudioRoute route;
    SampleClock clock{1000000, 48000};
    uint64_t ms = 0;
    const bool trim, drain;
    const void* device = nullptr; // 主ループから見える機器
    bool sending = false;         // 機器が転送を受け取っている
    bool running = false;         // 転送を出してある
    uint32_t good = 0;
    unsigned dropped = 0, most = 0, stops = 0, switches = 0;

    Rig(bool trimOnStop, bool drainNull) : trim(trimOnStop), drain(drainNull) {
        ring->setPrebuffer(GOAL);
        clock.start(0);
    }
    // loop: 主ループが回っているか (false は、USB の処理などで止まっている間)
    void step(bool loop = true) {
        ms++;
        for (int i = 0; i < 48; i++) dropped += !ring->push(1000, 1000);
        int16_t out[2 * FRAMES];
        if (running && sending && ms % PERIOD_MS == 0) {
            router.usb.readAudio(out, FRAMES);
            good++;
        }
        if (loop) {
            for (uint64_t due = drain ? clock.due(ms * 1000, 48000) : 0; due > 0;) {
                const unsigned n = due > 256 ? 256 : (unsigned)due;
                router.base.readAudio(out, (int)n);
                due -= n;
            }
            switch (route.poll(ms * 1000, true, device, good)) {
            case UsbAudioRoute::START:
                running = true;
                route.started(ms * 1000, good);
                break;
            case UsbAudioRoute::SWITCH:
                router.setUsb(true);
                switches++;
                break;
            case UsbAudioRoute::STOP:
                router.setUsb(false);
                running = false;
                if (trim) ring->trim(GOAL);
                stops++;
                break;
            default:
                break;
            }
        }
        if (ring->fill() > most) most = ring->fill();
    }
    void run(unsigned n, bool loop = true) {
        while (n-- > 0) step(loop);
    }
};

// 抜く: 転送が先に止まり、機器が消えるのは seenMs あと
void unplug(Rig& r, unsigned seenMs) {
    r.sending = false;
    r.run(seenMs);
    r.device = nullptr;
}

void testUnplug(bool trim, unsigned seenMs) {
    printf("unplug (trim %d, removal seen after %u ms)\n", trim, seenMs);
    static const int devA = 0, devB = 0;
    Rig r(trim, true);
    r.run(1000); // まだつながっていない: 捨てる側が読む
    CHECK_EQ(r.ring->playing(), true);
    CHECK_EQ(r.ring->fill() <= GOAL + 48, true);
    r.device = &devA;
    r.sending = true;
    r.run(3000);
    CHECK_EQ(r.router.toUsb(), true);
    CHECK_EQ(r.switches, 1);
    const unsigned before = r.ring->fill();
    unplug(r, seenMs);
    r.run(10000);
    CHECK_EQ(r.router.toUsb(), false);
    CHECK_EQ(r.stops, 1);
    const unsigned after = r.ring->fill();
    r.run(60000); // 抜いたまま 1 分: たまり続けない
    CHECK_EQ(r.ring->fill() <= after + 48 && after <= r.ring->fill() + 48, true);
    if (trim) CHECK_EQ(after <= GOAL + 48, true); // 遅れが残らない
    else CHECK_EQ(after <= before + 48 * (100 + 2 * PERIOD_MS), true); // 捨てない版は、気づくまでの分が残る
    // 挿し直すと、また USB が読む
    r.device = &devB;
    r.sending = true;
    r.run(3000);
    CHECK_EQ(r.router.toUsb(), true);
    CHECK_EQ(r.switches, 2);
    CHECK_EQ(r.dropped, 0);
    CHECK_EQ(r.ring->underruns(), 0);
    CHECK_EQ(r.most < x68k::AudioRing::SIZE / 2, true);
}

// 主ループが 0.65 秒 (機器の設定の時間切れ) 止まると、リングバッファは 1 度満杯になるが、動き出せば元に戻る
void testBlocked() {
    printf("main loop blocked for 650 ms\n");
    Rig r(true, true);
    r.run(1000);
    r.run(650, false);
    CHECK_EQ(r.dropped > 0, true);
    r.run(1000);
    const unsigned dropped = r.dropped;
    r.run(10000);
    CHECK_EQ(r.dropped, dropped);
    CHECK_EQ(r.ring->playing(), true);
    CHECK_EQ(r.ring->fill() <= GOAL + 48, true);
}

// 読むものがなければ捨て続ける (上の試験が、読まれていないことを見つけられることの確認)
void testNobodyReads() {
    printf("nobody reads\n");
    Rig r(true, false);
    r.run(1000);
    CHECK_EQ(r.dropped > 0, true);
    CHECK_EQ(r.ring->fill(), x68k::AudioRing::SIZE);
}

} // namespace

int main() {
    for (int trim = 0; trim < 2; trim++)
        for (unsigned seen : {0u, 3u, 50u, 100u, 500u}) testUnplug(trim != 0, seen);
    testBlocked();
    testNobodyReads();
    return finish();
}
