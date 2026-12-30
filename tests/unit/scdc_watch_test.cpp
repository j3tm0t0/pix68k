// baremetal/scdc_watch.h のテスト: 消えたスクランブルの設定を書き直すこと、モニターがなくても止まらないこと
#include "../../baremetal/scdc_watch.h"
#include "test_check.h"

namespace {
// モニターの代わり。1 回の送り受けに kTransferUs かかる
struct FakeBus {
    static constexpr uint64_t kTransferUs = 250;
    uint64_t now = 0, doneAt = 0;
    uint8_t config = 3, pending = 0;
    bool connected = true, accepts = true, writing = false, busy = false;
    int reads = 0, writes = 0, overlaps = 0, rests = 0;
    void begin() {
        if (busy && !done()) overlaps++;
        busy = true;
        doneAt = now + kTransferUs;
    }
    void sendAddress(uint8_t at) { CHECK_EQ((unsigned)at, 0x20u); begin(); }
    void startRead() { begin(); reads++; }
    void startWrite(uint8_t at, uint8_t v) {
        CHECK_EQ((unsigned)at, 0x20u);
        begin();
        writing = true, pending = v, writes++;
    }
    bool done() {
        if (!connected || now < doneAt) return false;
        if (writing && accepts) config = pending;
        writing = false;
        return true;
    }
    uint8_t value() { return config; }
    void rest() { busy = writing = false, rests++; }
};
using Watch = platform::ScdcWatch<FakeBus>;
struct Run {
    FakeBus bus;
    Watch watch;
    int lost = 0, restored = 0;
    uint64_t restoredAt = 0;
    void go(uint64_t us, uint64_t step = 100) {
        for (const uint64_t end = bus.now + us; bus.now < end; bus.now += step) {
            const auto e = watch.poll(bus, bus.now);
            if (e == Watch::LOST) lost++;
            if (e == Watch::RESTORED) restored++, restoredAt = bus.now;
        }
    }
};
} // namespace

int main() {
    { // 消えていなければ、1 秒に 1 回読むだけ
        Run r;
        r.go(10000000);
        CHECK_EQ(r.bus.writes, 0);
        CHECK_EQ(r.bus.reads >= 9 && r.bus.reads <= 11 ? 1 : 0, 1);
        CHECK_EQ(r.lost + r.restored, 0);
    }
    { // 消えたら、1 秒あまりのうちに 1 回だけ書き直す。2 回目に消えても同じ
        Run r;
        r.go(500000);
        for (int i = 1; i <= 2; i++) {
            r.bus.config = 0;
            const uint64_t t0 = r.bus.now;
            r.go(3000000);
            CHECK_EQ((unsigned)r.bus.config, 3u);
            CHECK_EQ(r.lost, i);
            CHECK_EQ(r.restored, i);
            CHECK_EQ(r.bus.writes, i);
            CHECK_EQ(r.restoredAt - t0 < 1010000 ? 1 : 0, 1);
        }
    }
    { // 書いても入らないとき (モニターの準備ができていないなど): 知らせるのは 1 回、書くのは 1 秒に 1 回。受けるようになれば直る
        Run r;
        r.bus.config = 0, r.bus.accepts = false;
        r.go(10000000);
        CHECK_EQ(r.lost, 1);
        CHECK_EQ(r.restored, 0);
        CHECK_EQ(r.bus.writes >= 9 && r.bus.writes <= 11 ? 1 : 0, 1);
        r.bus.accepts = true;
        r.go(2000000);
        CHECK_EQ((unsigned)r.bus.config, 3u);
        CHECK_EQ(r.restored, 1);
    }
    { // モニターがない (送り受けが終わらない): 書かない。戻ってきて、消えていれば書き直す
        Run r;
        r.bus.connected = false;
        r.go(5000000);
        CHECK_EQ(r.bus.writes, 0);
        CHECK_EQ(r.lost, 0);
        r.bus.connected = true, r.bus.config = 0;
        r.go(3000000);
        CHECK_EQ((unsigned)r.bus.config, 3u);
        CHECK_EQ(r.restored, 1);
        CHECK_EQ(r.bus.overlaps, 0);
    }
    { // 主ループが遅くても (30ms に 1 回) 書き直せる
        Run r;
        r.bus.config = 0;
        r.go(3000000, 30000);
        CHECK_EQ((unsigned)r.bus.config, 3u);
        CHECK_EQ(r.restored, 1);
    }
    { // どの段で止めても、休みに戻り、初めからやり直せる
        for (uint64_t us = 0; us < 3000; us += 100) {
            Run r;
            r.bus.config = 0;
            r.go(us);
            r.watch.stop(r.bus);
            CHECK_EQ(r.bus.busy ? 1 : 0, 0);
            r.bus.config = 0;
            r.go(1100000);
            CHECK_EQ((unsigned)r.bus.config, 3u);
        }
    }
    { // どの段で片付けても、通信の途中のときだけ休みに戻し、2 回目は何もしない
        bool stoppedBusy = false, stoppedIdle = false;
        for (uint64_t at = 0; at < 1001500; at += 100) {
            if (at == 3000) at = 999000;
            Run r;
            r.bus.config = 0; // 書き直す段も通る
            r.go(at);
            const bool busy = r.bus.busy;
            const int rests = r.bus.rests, reads = r.bus.reads, writes = r.bus.writes;
            r.watch.stop(r.bus);
            CHECK_EQ(r.bus.rests - rests, busy ? 1 : 0);
            CHECK_EQ(r.bus.busy, false);
            r.watch.stop(r.bus);
            CHECK_EQ(r.bus.rests - rests, busy ? 1 : 0);
            CHECK_EQ(r.bus.reads + r.bus.writes, reads + writes);
            (busy ? stoppedBusy : stoppedIdle) = true;
        }
        CHECK_EQ(stoppedBusy && stoppedIdle, true);
    }
    return finish();
}
