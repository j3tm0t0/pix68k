// 外の音源に送る MIDI (platform/uart_midi.h、usb_midi.h、playout_clock.h、#649) が、音の遅れの変わり方に付いていくか。
// 本物の Sound と AudioRing で音を作り、一定の間隔で取り出すデバイスを真似て、X68000 が止まったり、まとめて追いついたり、遅く
// なったりして音が足りなくなったときと、増えたバッファが 30 秒ごとに戻るときに、MIDI のパケットを出した時刻を、同じ所の
// 音のフレームが線に出た時刻と比べる。順番が変わらないこと、失われないこと、まとめて送られないことも見る。
#include <stdint.h>
#include <stdio.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "platform/usb_midi.h"
#include "x68k/sound.h"

namespace {

int failures = 0;
#define CHECK(x)                                                    \
    do {                                                            \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)

struct Clock final : platform::PlayoutClock {
    x68k::AudioRing* ring = nullptr;
    uint32_t written() const override { return ring->written(); }
};

struct Packet {
    uint8_t b[4];
    uint64_t at;
};

struct Dev final : platform::UsbMidi {
    Dev() : UsbMidi(GENERAL) { setPumper(OTHER); }
    uint64_t now = 0;
    bool flying = false;
    std::vector<Packet> out;
    bool submit(const uint8_t* d, unsigned n) override {
        CHECK(n == 4 && !flying);
        out.push_back({{d[0], d[1], d[2], d[3]}, now});
        flying = true;
        return true;
    }
    void kick() override { send(); }
    uint64_t nowUs() override { return now; }
};

// X68000 の速さ (%)。at (ms) から先の区間に使う
struct Speed {
    unsigned at, percent;
};

// 音の出力が at (ms) から length (ms) の間止まり、たまった音の余りを捨てて動き直す (USB DAC が抜けて、元の出力に戻ったとき)
struct Halt {
    unsigned at = 0, length = 0;
};

struct Result {
    unsigned underruns = 0, maxGoal = 0, lastGoal = 0, trimmed = 0;
};

Result run(const char* name, unsigned device, unsigned latency, unsigned ms, const std::vector<Speed>& speeds, Halt halt = {}) {
    constexpr uint64_t STEP = 250, T0 = 1000000;
    auto sound = std::make_unique<x68k::Sound>();
    sound->setOutputRate(48000);
    sound->setLatency(latency);
    x68k::AudioRing& ring = sound->ring();
    Clock clock;
    clock.ring = &ring;
    auto dev = std::make_unique<Dev>();
    dev->now = T0;
    dev->setClock(&clock, 0);
    // つないで、設定の送り直しの初めの止めるバイトを送り終えておく
    dev->attach(1);
    dev->pump(T0);
    const uint32_t request = dev->takeRestoreRequest();
    CHECK(request != 0);
    dev->midiRestore(request);
    for (int i = 0; i < 1000 && !(dev->idle() && dev->txIdle()); i++) {
        dev->now += 1000;
        dev->flying = false;
        dev->sent(true);
        dev->pump(dev->now);
    }
    CHECK(dev->out.size() == 32);
    dev->out.clear();
    dev->now = T0;
    std::vector<uint64_t> heard; // フレームの番号ごとの、線に出た時刻 (捨てたフレームは、残った最初のフレームの時刻)
    std::vector<bool> dropped;   // 捨てたフレーム
    uint64_t base = T0;          // 取り出し始めた時刻 (止まったら、その分ずらす)
    bool halted = false;
    std::vector<int16_t> buf(device * 2);
    struct Sent {
        uint8_t b[3];
        uint32_t frame;
    };
    std::vector<Sent> want;
    Result r;
    uint64_t reads = 0, readAt = T0, x68kUs = 0, nextNote = 100000, credit = 0;
    unsigned tail = 0, seg = 0, note = 0;
    for (uint64_t t = 0; t < (uint64_t)ms * 1000; t += STEP) {
        const uint64_t now = T0 + t;
        dev->now = now;
        if (dev->flying) {
            dev->flying = false;
            dev->sent(true);
        }
        if (halt.length != 0 && t == halt.at * 1000ull) halted = true;
        if (halted && t == (halt.at + halt.length) * 1000ull) {
            halted = false;
            base = now - reads * device * 1000000 / 48000;
            // USB DAC から元の出力に戻すときと同じ量を残す (Emulator::AudioProxy::trim())
            const unsigned keep = sound->latencyGoal() + ring.prebuffer() / 2;
            const unsigned extra = ring.trim(keep);
            CHECK(ring.fill() == keep);
            heard.insert(heard.end(), extra, base + (reads + 1) * device * 1000000 / 48000);
            dropped.insert(dropped.end(), extra, true);
            tail += extra;
            r.trimmed = extra;
        }
        if (!halted && base + reads * device * 1000000 / 48000 <= now) {
            readAt = now;
            // 今取り出した分は、前に取り出した分のあとに出る
            const uint64_t begin = base + (reads + 1) * device * 1000000 / 48000;
            const unsigned before = ring.fill();
            ring.readAudio(buf.data(), (int)device);
            const unsigned n = before - ring.fill();
            for (unsigned i = 0; i < n; i++) heard.push_back(begin + (uint64_t)i * 1000000 / 48000);
            dropped.insert(dropped.end(), n, false);
            tail += n;
            reads++;
        }
        while (seg + 1 < speeds.size() && speeds[seg + 1].at * 1000ull <= t) seg++;
        // X68000 を 250us 分ずつ動かす
        credit += STEP * speeds[seg].percent / 100;
        while (credit >= STEP) {
            credit -= STEP;
            sound->advance(1000);
            x68kUs += STEP;
            if (x68kUs < nextNote) continue;
            nextNote += 10000; // 10ms ごとに、ノートオンとノートオフ
            const uint8_t key = (uint8_t)(note / 2 % 100), vel = (uint8_t)(note % 2 ? 0 : 1 + note / 200 % 100);
            const Sent s = {{(uint8_t)(note % 2 ? 0x80 : 0x90), key, vel}, ring.written()};
            want.push_back(s);
            for (uint8_t b : s.b) dev->midiByte(b);
            note++;
        }
        if (t % 1000 == 0) { // CKernel::UpdateMidiClock() と同じ計算
            const bool playing = ring.playing();
            const unsigned wait = !playing && ring.prebuffer() > ring.fill() ? ring.prebuffer() - ring.fill() : 0;
            const uint64_t gone = (now - readAt) * 48000 / 1000000;
            clock.update(now, tail, 2 * device - (unsigned)std::min<uint64_t>(gone, device) + wait, playing);
        }
        dev->pump(now);
        r.maxGoal = std::max(r.maxGoal, sound->latencyGoal());
    }
    r.underruns = ring.underruns();
    r.lastGoal = sound->latencyGoal();
    // つないだあとの初めの止めるバイトは、試験では頼まないので入らない
    CHECK(dev->out.size() > want.size() * 9 / 10 && dev->out.size() <= want.size());
    // 捨てた音の所のメッセージは、動き直したときにまとめて送る。線の速さ (1 つ 960us) で送り切るのが、残った音が出始めるのに
    // 間に合わない分は、送り切るまでの間だけ遅れてよい
    const uint64_t resumed = T0 + (halt.at + halt.length) * 1000ull;
    uint64_t wire = 0;
    for (const Sent& s : want) wire += s.frame < dropped.size() && dropped[s.frame] ? 960 : 0;
    const uint64_t lead = device * 1000000ull / 48000; // 動き直したときに取り出した分は、1 バッファあとに出る
    const int64_t excess = wire > lead ? (int64_t)(wire - lead) : 0;
    int64_t early = 0, late = 0, bunch = 0;
    uint64_t lateAt = 0;
    size_t wrong = 0;
    for (size_t i = 0; i < dev->out.size() && i < want.size(); i++) {
        const Packet& p = dev->out[i];
        if (p.b[1] != want[i].b[0] || p.b[2] != want[i].b[1] || p.b[3] != want[i].b[2]) wrong++;
        if (want[i].frame >= heard.size()) continue;
        const int64_t slack = halt.length != 0 && p.at >= resumed && p.at < resumed + wire + 3000 ? excess : 0;
        const int64_t e = (int64_t)(p.at - heard[want[i].frame]) - slack;
        // バイトは前後 2 つのフレームの間に来る。音が途切れた境目では、前のフレームの直後に出しても合っている
        const uint32_t before = want[i].frame ? want[i].frame - 1 : 0;
        if (e > late) late = e, lateAt = p.at - T0;
        if (dropped[before] || dropped[want[i].frame]) continue; // 捨てた音の MIDI は、すぐに (残った音より前に) 送る
        early = std::max(early, (int64_t)(heard[before] - p.at));
        if (i > 0 && want[i - 1].frame < heard.size()) {
            const int64_t squeeze = (int64_t)(heard[before] - heard[want[i - 1].frame]) - (int64_t)(p.at - dev->out[i - 1].at);
            if (squeeze - slack > bunch) bunch = squeeze - slack;
        }
    }
    // 送り残しは、まだ音も出ていない分だけ
    size_t due = 0;
    const uint64_t end = T0 + (uint64_t)ms * 1000;
    for (const Sent& s : want) due += s.frame < heard.size() && heard[s.frame] + 5000 < end;
    CHECK(dev->out.size() >= due);
    CHECK(wrong == 0);
    CHECK(dev->dropped() == 0 && dev->discarded() == 0 && dev->flushed() == 0);
    printf("%-28s %5zu messages, early %5lld us, late %6lld us (at %llu ms), squeezed %6lld us, %u underruns, goal %u -> %u frames\n",
           name, dev->out.size(), (long long)early, (long long)late, (unsigned long long)lateAt / 1000, (long long)bunch,
           r.underruns, r.maxGoal, r.lastGoal);
    CHECK(early < 3000);
    CHECK(late < 3000);
    CHECK(bunch < 5000);
    return r;
}

} // namespace

int main() {
    for (unsigned device : {336u, 768u}) { // USB DAC の 1 転送 (7ms) と、HDMI の 1 バッファ
        printf("device %u frames\n", device);
        run("steady", device, 960, 5000, {{0, 100}});
        run("stop, no catching up", device, 960, 6000, {{0, 100}, {2000, 0}, {2150, 100}});
        run("stop, catching up", device, 960, 6000, {{0, 100}, {2000, 0}, {2150, 400}, {2200, 100}});
        run("slow for 1 second", device, 960, 6000, {{0, 100}, {2000, 60}, {3000, 100}});
        run("repeated stops", device, 960, 12000,
            {{0, 100}, {2000, 0}, {2080, 300}, {2120, 100}, {4000, 0}, {4120, 300}, {4180, 100}, {6000, 0}, {6170, 300}, {6255, 100}});
        // 音の出力が止まって余りを捨てても、残った音と合い、遅れない
        for (unsigned length : {110u, 200u}) {
            const Result h = run("output stops, late sound cut", device, 960, 5000, {{0, 100}}, {2000, length});
            CHECK(h.trimmed > 48 * 50);
        }
        const Result r = run("grow, then shrink every 30 s", device, 960, 160000, {{0, 100}, {2000, 0}, {2160, 200}, {2320, 100}});
        CHECK(r.underruns >= 1 && r.maxGoal > 960 && r.lastGoal < r.maxGoal); // 増えて、戻り始めた
    }
    if (failures) fprintf(stderr, "%d failures\n", failures);
    else printf("all passed\n");
    return failures != 0;
}
