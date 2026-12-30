// baremetal/firmware_query.h のテスト: 答えが来なくても、口がふさがっていても、必ず上限で戻ること、遅れて来た答えを取り違えないこと
#include "../../baremetal/firmware_query.h"
#include "test_check.h"

namespace {
constexpr uint64_t kNever = ~0ull;
struct FakeHw { // 時刻は、触るたびに 1us 進む
    uint64_t now = 0, answerAfter = 300, answerAt = kNever;
    int others = 0; // 答えの口に先に入っている、ほかの値の数
    bool stuckFull = false, flood = false;
    int sent = 0, waiting = 0, overwritten = 0;
    bool arrived() { return waiting > 0 && now >= answerAt; }
    bool empty() { now++; return !flood && others == 0 && !arrived(); }
    uint32_t read() {
        now++;
        if (flood) return 1;
        if (others > 0) { others--; return 1; }
        waiting--, answerAt = kNever;
        return 8;
    }
    bool full() { now++; return stuckFull; }
    void send() {
        now++, sent++;
        if (waiting > 0) overwritten++; // ファームウェアが使っているバッファに書いた
        waiting++, answerAt = answerAfter == kNever ? kNever : now + answerAfter;
    }
    bool ours(uint32_t v) { return v == 8; }
    uint64_t nowUs() { return ++now; }
};
constexpr uint32_t kLimit = 1000;
template <typename F> bool inTime(FakeHw& hw, F f) { // 戻るまでの時間も見る
    const uint64_t t0 = hw.now;
    const bool r = f();
    CHECK_EQ(hw.now - t0 <= kLimit + 20, true);
    return r;
}
} // namespace

int main() {
    using Query = platform::FirmwareQuery<FakeHw>;
    { // ふつう。前に残ったものがあっても、答えだけを受け取る
        FakeHw hw;
        Query q;
        hw.others = 3;
        for (int i = 0; i < 3; i++) CHECK_EQ(inTime(hw, [&] { return q.ask(hw, kLimit); }), true);
        CHECK_EQ(q.pending(), false);
        CHECK_EQ(hw.sent, 3);
    }
    { // 答えが来ない: 上限で戻り、次の問い合わせは送らずにすぐ戻る
        FakeHw hw;
        Query q;
        hw.answerAfter = kNever;
        CHECK_EQ(inTime(hw, [&] { return q.ask(hw, kLimit); }), false);
        const uint64_t t0 = hw.now;
        CHECK_EQ(q.ask(hw, kLimit), false);
        CHECK_EQ(hw.now - t0 < 20, true);
        CHECK_EQ(inTime(hw, [&] { return q.settle(hw, kLimit); }), false);
        CHECK_EQ(hw.sent, 1);
        CHECK_EQ(q.pending(), true);
    }
    { // 遅れて来た: settle() が受け取り、次の問い合わせは自分の答えを受け取る
        FakeHw hw;
        Query q;
        hw.answerAfter = 1500;
        CHECK_EQ(q.ask(hw, kLimit), false);
        CHECK_EQ(q.settle(hw, kLimit), true);
        hw.answerAfter = 300;
        CHECK_EQ(q.ask(hw, kLimit), true);
        CHECK_EQ(hw.waiting, 0);
        CHECK_EQ(hw.overwritten, 0);
    }
    { // 遅れて来たあとに、settle() なしで次を出しても、前の答えと取り違えない
        FakeHw hw;
        Query q;
        hw.answerAfter = 1500;
        CHECK_EQ(q.ask(hw, kLimit), false);
        hw.now += 5000;
        hw.answerAfter = 300;
        CHECK_EQ(q.ask(hw, kLimit), true);
        CHECK_EQ(hw.sent, 2);
        CHECK_EQ(hw.overwritten, 0);
        CHECK_EQ(hw.waiting, 0);
    }
    { // 送る口がふさがったまま: 送らずに戻る。答えの口から、ほかの値が出続ける: 戻る
        FakeHw full, flood;
        Query a, b;
        full.stuckFull = true, flood.flood = true;
        CHECK_EQ(inTime(full, [&] { return a.ask(full, kLimit); }), false);
        CHECK_EQ(a.pending(), false);
        CHECK_EQ(inTime(flood, [&] { return b.ask(flood, kLimit); }), false);
        CHECK_EQ(full.sent + flood.sent, 0);
        flood.flood = false;
        CHECK_EQ(b.ask(flood, kLimit), true);
        flood.answerAfter = kNever;
        CHECK_EQ(b.ask(flood, kLimit), false);
        flood.flood = true;
        CHECK_EQ(inTime(flood, [&] { return b.settle(flood, kLimit); }), false);
    }
    return finish();
}
