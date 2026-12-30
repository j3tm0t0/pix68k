// baremetal/flip_stop.h のテスト: 返した番号から変わらないこと、60ms 以内に戻ること、決まらないときに決まったと言わないこと
#include "../../baremetal/flip_stop.h"
#include "../../baremetal/lost_latch.h"
#include "test_check.h"

namespace {
// 画面を読み出す回路の代わり。絵の最後の行のところで、頼まれた番号に替わる。時刻は、触るたびに 1us 進む
struct FakeHw {
    uint64_t now = 0;
    uint32_t period = 18032, picture = 17300; // 1 フレームと、そのうち絵の行の時間 (us)
    int next = 0, current = 0;
    bool latches = true, runs = true, foreign = false;
    uint64_t changesAt = ~0ull; // この時刻に、ほかのものが表示を変える
    int requestsAfter = 0;      // そのあとに出した頼み
    uint64_t latchesFrom = 0; // この時刻まで、切り替えが効かない
    int requests = 0;
    void tick() {
        now++;
        if (now >= changesAt) foreign = true;
        if (runs && latches && now >= latchesFrom && now % period == picture) current = next;
    }
    void request(int n) { tick(), next = n, requests++, requestsAfter += foreign ? 1 : 0, tick(); }
    bool ours() { tick(); return !foreign; }
    int shown() { tick(); return foreign ? -1 : current; }
    bool active() { tick(); return runs ? now % period < picture : true; }
    uint64_t nowUs() { tick(); return now; }
    void run(uint64_t us) { for (uint64_t i = 0; i < us; i++) tick(); }
};
int stopAndCheck(FakeHw& hw) {
    const uint64_t t0 = hw.now;
    const int n = platform::stopFlip(hw);
    CHECK_EQ(hw.now - t0 < 60000, true);
    if (n >= 0) { // 返した番号から、もう変わらない
        CHECK_EQ(hw.current, n);
        hw.latches = true, hw.latchesFrom = 0; // あとから効くようになっても
        for (int i = 0; i < 3 * 21000; i++) {
            hw.tick();
            if (hw.current != n) { CHECK_EQ(hw.current, n); break; }
        }
    }
    return n;
}
} // namespace

// StillOurs() と同じ確かめを使う: 一時的に変えられて、すぐ元に戻る
struct LatchedHw : FakeHw {
    uint64_t from = ~0ull, until = 0;
    platform::LostLatch latch;
    bool lost = false; // 一度 false を答えた
    int requestsAfterLost = 0;
    void request(int n) { FakeHw::request(n), requestsAfterLost += lost ? 1 : 0; }
    bool ours() {
        tick();
        const bool ok = latch.ok([this] { return now < from || now >= until; });
        if (lost) CHECK_EQ(ok, false);
        lost = !ok;
        return ok;
    }
};

int main() {
    int atomicGap = 0;
    { // 一度だめなら、元に戻って見えてもだめ。reset() で始めからになる
        platform::LostLatch latch;
        bool good = true;
        int calls = 0;
        const auto look = [&] { calls++; return good; };
        CHECK_EQ(latch.ok(look), true);
        good = false;
        CHECK_EQ(latch.ok(look), false);
        good = true;
        CHECK_EQ(latch.ok(look), false);
        CHECK_EQ(calls, 2);
        latch.reset();
        CHECK_EQ(latch.ok(look), true);
        // 見ている間に、ほかのコアがだめと答えた
        CHECK_EQ(latch.ok([&] { latch.ok([] { return false; }); return true; }), false);
        CHECK_EQ(latch.ok(look), false);
    }
    // 待つ間に 20us だけ変えられて、元に戻る: 切り替えが効く、効かない、信号が止まっている、のどれでも、何も頼まずに -1
    for (int kind = 0; kind < 3; kind++)
        for (uint32_t at = 0; at < 47000; at += 23) {
            LatchedHw hw;
            hw.run(3000);
            hw.current = 1, hw.next = 1, hw.latches = kind == 0, hw.runs = kind != 2;
            hw.from = hw.now + at, hw.until = hw.from + 20;
            const int n = platform::stopFlip(hw);
            CHECK_EQ(hw.requestsAfterLost, 0);
            if (hw.now > hw.until) CHECK_EQ(hw.lost, true);
            if (hw.lost) CHECK_EQ(n, -1);
        }
    const uint32_t kPeriods[] = {16667, 18032, 20833}, kFrom[] = {5000, 30000, 44000, 45100};
    // ふつうに効く: いつ呼んでも 0 番になる。見せている番号と前の頼みの 4 通り、いちばん遅い 48Hz も。刻みは素数にして、
    // フレームの中のいろいろな所 (頼むのと同時に前の頼みが効く所の前後は 1us ずつ) から始める
    for (const uint32_t period : kPeriods)
        for (int state = 0; state < 4; state++)
            for (uint32_t at = 0; at < period; at += at + 40 > period - 700 && at < period - 660 ? 1 : 97) {
                FakeHw hw;
                hw.period = period, hw.picture = period - 700;
                hw.run(at);
                hw.current = state & 1, hw.next = state >> 1;
                CHECK_EQ(stopAndCheck(hw), 0);
            }
    { // 切り替えが効かず、1 番のまま: 1 と答え、あとから効くようになっても 1 番のまま
        FakeHw hw;
        hw.current = 1, hw.next = 0, hw.latches = false;
        CHECK_EQ(stopAndCheck(hw), 1);
    }
    { // 切り替えが効かず、0 番のまま
        FakeHw hw;
        hw.current = 0, hw.next = 1, hw.latches = false;
        CHECK_EQ(stopAndCheck(hw), 0);
    }
    { // 途中から効き始める。1 番を頼み直す (45ms) のと重なっても、答えた番号のまま
        bool zero = false, one = false;
        for (uint32_t phase = 0; phase < 18032; phase += 97)
            for (const uint32_t from : kFrom) {
                FakeHw hw;
                hw.run(phase);
                hw.current = 1, hw.next = 0, hw.latchesFrom = hw.now + from;
                const int n = stopAndCheck(hw);
                if (n == 0) zero = true;
                if (n == 1) one = true;
                CHECK_EQ(n >= 0, true);
            }
        CHECK_EQ(zero && one, true);
    }
    // 頼み直すのと同時に、前の頼みが効く: 効く時刻を、頼み直す時刻の前後で 1us ずつずらす
    for (uint32_t phase = 0; phase < 18032; phase++) {
        FakeHw hw;
        hw.now = phase;
        hw.current = 1, hw.next = 0, hw.latchesFrom = phase + 44500;
        if ((phase + 45000) % hw.period + 600 < hw.picture || (phase + 45000) % hw.period > hw.picture + 600) continue;
        CHECK_EQ(stopAndCheck(hw) >= 0, true);
    }
    { // 信号が止まっている: 決まったと言わない
        FakeHw hw;
        hw.runs = false;
        CHECK_EQ(stopAndCheck(hw), -1);
    }
    { // ほかのものの表を見せている: 1 番を頼み直さない
        FakeHw hw;
        hw.foreign = true;
        CHECK_EQ(stopAndCheck(hw), -1);
        CHECK_EQ(hw.requests, 0);
    }
    // 途中で、ほかのものが表示を変える: 切り替えが効く、効かない、信号が止まっている、のどれでも、そのあとは何も頼まずに -1
    for (int kind = 0; kind < 3; kind++)
        for (uint32_t at = 0; at < 47000; at += at > 44900 && at < 45700 ? 1 : 37) {
            FakeHw hw;
            hw.run(3000);
            hw.current = 1, hw.next = 1, hw.latches = kind == 0, hw.runs = kind != 2;
            hw.changesAt = hw.now + at;
            const int n = platform::stopFlip(hw);
            // 頼みを書くのと同じ瞬間 (1us) だけは避けられない
            CHECK_EQ(hw.requestsAfter <= 1, true);
            if (hw.requestsAfter == 1) atomicGap++;
            if (hw.foreign) CHECK_EQ(n, -1);
        }
    CHECK_EQ(atomicGap <= 6, true);
    return finish();
}
