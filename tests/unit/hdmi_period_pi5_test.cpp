// baremetal/hdmi_period_pi5.h のテスト: Pi 5 の HDMI の周期を変える手順。途中で設定がほかから変えられたら上書きしないこと、
// 戻したと言うのは測って確かめたときだけなこと、行の番号が進まないときに失敗と伝えること、対象外の口や版ではレジスタを読まないこと
#include "../../baremetal/hdmi_period_pi5.h"
#include "test_check.h"

using namespace platform;
using namespace platform::hdmi_pi5;

namespace {
constexpr uint32_t kBoot1080 = 0x98100000, k60 = 16666667, k31k = 18031736;

// HDMI0 の代わり (1080p60)。時刻は、触るたびに 1us 進む。止めると、その後の帰線で行の数えが止まる
struct FakeHw {
    struct Reg { uint64_t at; uint32_t v; };
    Reg regs[24] = {
        {kClockFactor, kBoot1080}, {kClockDivider, 0x407}, {0x107c41000c, 0x004a0016}, {0x107c410010, 0x002c03c0},
        {kOutV, 0x00240005}, {kHeight, 0x00040438}, {kOutH1, 88u << 16 | 0xc000 | 1920}, {kOutH2, 148u << 16 | 44},
        {0x107c7014f4, 0x11}, {0x107c7014f8, 0x22}, {0x107c701500, 0x33}, {0x107c701504, 0x44}, {0x107c7015e4, 0},
        {kRun, 0x20000003}, {kFramePixels, 2200 * 1125}, {kAudioN, 0}, {kAudioCts[0], 0}, {kAudioCts[1], 0},
    };
    uint64_t now = 0, frameStart = 0;
    unsigned reads = 0, writes = 0;
    bool halted = false;
    // 失敗の起こし方
    bool ignoresClock = false;  // 書いても周期が変わらない (読み返しは書いた値)
    bool lineStuck = false;     // 1 度止めたら、動かしても行の番号が進まない
    bool lineNoRestart = false; // 1 度止めたら、動かしても番号が 1 に戻らない
    bool stoppedOnce = false;
    uint64_t changeAt = 0;      // この時刻に change を呼ぶ (止めてからの時刻なら changeAfterStop)
    uint64_t changeAfterStop = 0;
    void (*change)(FakeHw&) = nullptr;
    uint64_t changedAt = 0;
    unsigned writesAfterChange = 0, runWritesAfterChange = 0;

    uint32_t& reg(uint64_t at) {
        for (Reg& r : regs)
            if (r.at == at) return r.v;
        printf("unknown register %llx\n", (unsigned long long)at);
        failures++;
        return regs[23].v;
    }
    uint32_t actualFactor = 0; // 0 なら、書いてあるとおり
    uint32_t periodNs() {
        const uint32_t f = actualFactor != 0 ? actualFactor : reg(kClockFactor) & kClockFactorMask;
        const uint64_t hz = ((uint64_t)f * 2700000 / (reg(kClockDivider) & 31)) >> 20;
        return (uint32_t)((uint64_t)reg(kFramePixels) * 1000000000u / hz);
    }
    bool on() { return (reg(kRun) & kRunOn) == kRunOn; }
    uint64_t takeAfterStop = 0, takeAt = 0, takenAt = 0; // 止めてからこの時間で、ほかのものが動かす桁を takeBits にする
    uint32_t takeBits = 0;
    bool takeBack = false; // 2ms 後に、また 0 にする
    uint64_t resumedAt = 0, meterLagUs = 0; // 動かし直してからこの時間は、測った長さ (kFramePeriod) が正しくない
    void tick() {
        now++;
        if (takeAt != 0 && takenAt == 0 && now >= takeAt) reg(kRun) |= takeBits, takenAt = now;
        if (takenAt != 0 && takeBack && now == takenAt + 2000) reg(kRun) &= ~kRunOn;
        if (change != nullptr && changeAt != 0 && now >= changeAt) {
            change(*this);
            change = nullptr;
            changedAt = now;
        }
        const uint64_t us = now - frameStart;
        if (halted) {
            if (on()) halted = false, frameStart = resumedAt = now;
        } else if (us * 1000 >= (uint64_t)periodNs()) {
            frameStart = now;
        } else if (!on() && us * 1000 >= (uint64_t)periodNs() * 1080 / 1125) {
            halted = true;
        }
    }
    // 止めたあと、動かす桁の語を読む blipRead 回目 (1 から) の 1 回だけ、下の桁が 1 に見える
    unsigned runReads = 0, blipRead = 0, writesAtBlip = 0;
    uint32_t read(uint64_t at) {
        tick();
        reads++;
        if (at == kRun && stoppedOnce && !on() && ++runReads == blipRead) {
            writesAtBlip = writes;
            return reg(at) | 1;
        }
        if (at == kLine) {
            const uint32_t line = (uint32_t)((now - frameStart) * 1000 * 1125 / periodNs()) + 1;
            if (halted || (lineStuck && stoppedOnce)) return 1081;
            if (lineNoRestart && stoppedOnce) return kLineActive | 1080;
            return line <= 1080 ? kLineActive | line : line;
        }
        if (at == kFramePeriod && resumedAt != 0 && now - resumedAt < meterLagUs) return 0x026c3f19;
        if (at == kFramePeriod) return (uint32_t)((uint64_t)periodNs() * 81 / 125);
        return reg(at);
    }
    void write(uint64_t at, uint32_t v) {
        tick();
        writes++;
        if (changedAt != 0) (at == kRun ? runWritesAfterChange : writesAfterChange)++;
        if (at == kClockFactor && ignoresClock && actualFactor == 0) actualFactor = reg(at) & kClockFactorMask;
        reg(at) = v;
        if (at == kRun && (v & kRunOn) == 0) {
            stoppedOnce = true;
            if (takeAfterStop != 0 && takeAt == 0) takeAt = now + takeAfterStop;
            if (changeAfterStop != 0 && changeAt == 0) changeAt = now + changeAfterStop;
        }
    }
    uint64_t nowUs() { tick(); return now; }
};
using Period = HdmiPeriodPi5<FakeHw>;

// 行の番号の代わりに、偽物の本当の周期を答える。0.2 秒かかる
struct Measure {
    FakeHw& hw;
    unsigned calls = 0;
    bool blind = false; // 測れない
    uint32_t lie[4] = {}; // 0 でなければ、その回はこの周期だったとする
    uint32_t operator()(uint32_t) {
        for (unsigned i = 0; i < 200000; i++) hw.tick();
        const uint32_t v = calls < 4 ? lie[calls] : 0;
        calls++;
        return blind ? 0 : v != 0 ? v : hw.periodNs();
    }
};
void open(Period& p) {
    CHECK_EQ(p.open(2, true, 1920, 1080), Period::OPEN_OK);
    p.setBase(k60);
}
bool near(uint32_t a, uint32_t b) { return hdmiPeriodWithin(a, b, 5); }

// 変えた側の値のまま、こちらからは何も書いていないこと。止めた桁だけは戻してよい
void checkUntouched(FakeHw& hw, uint32_t clock, unsigned runWrites) {
    CHECK_EQ(hw.changedAt != 0, true);
    CHECK_EQ(hw.writesAfterChange, 0);
    CHECK_EQ(hw.runWritesAfterChange, runWrites);
    CHECK_EQ(hw.reg(kClockFactor), clock);
    CHECK_EQ(hw.reg(kRun), 0x20000003); // 動いていて、ほかの桁も前のまま
}
} // namespace

int main() {
    printf("switch and switch back\n");
    {
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        CHECK_EQ(p.kept(), true);
        CHECK_EQ(hw.writes, 0);
        CHECK_EQ(p.change(k31k, m), Period::SWITCHED);
        CHECK_EQ(near(hw.periodNs(), k31k), true);
        CHECK_EQ(p.periodNs(), k31k);
        CHECK_EQ(hw.reg(kRun), 0x20000003);
        CHECK_EQ(hw.writes, 3); // 止める、クロック、動かす
        CHECK_EQ(p.kept(), true);
        CHECK_EQ(p.change(k60, m), Period::SWITCHED);
        CHECK_EQ(hw.reg(kClockFactor), kBoot1080);
        CHECK_EQ(p.periodNs(), k60);
        CHECK_EQ(p.inRange(12077295), false);
        const unsigned reads = hw.reads;
        CHECK_EQ(p.inRange(k31k), true);
        CHECK_EQ(hw.reads, reads);
    }

    printf("the setting changes while the output is stopped\n");
    // 0: クロックだけ (止めたまま)、1: クロックを替えて動かす、2: 動かすだけ、3: タイミングの 1 つ (止めたまま)
    static void (*const kChange[])(FakeHw&) = {
        [](FakeHw& h) { h.reg(kClockFactor) = 0x9b5c71c7; },
        [](FakeHw& h) { h.reg(kClockFactor) = 0x9b5c71c7, h.reg(kRun) |= kRunOn; },
        [](FakeHw& h) { h.reg(kRun) |= kRunOn; },
        [](FakeHw& h) { h.reg(0x107c7014f4) = 0x99; },
    };
    // 止めて待つ 25ms の間 (初め、中ほど、終わり) と、クロックを書いたあとの 2ms の間
    static const uint64_t kWhen[] = {1, 12000, 24990, 26000};
    for (const uint64_t after : kWhen)
        for (unsigned k = 0; k < 4; k++) {
            FakeHw hw;
            Period p(hw);
            Measure m{hw};
            open(p);
            hw.change = kChange[k];
            hw.changeAfterStop = after;
            CHECK_EQ(p.change(k31k, m), Period::CHANGED);
            CHECK_EQ(m.calls, 0); // 測りもしない
            CHECK_EQ(hw.writesAfterChange + hw.runWritesAfterChange, 0);
            const uint32_t clock = hw.reg(kClockFactor);
            if (k < 2) CHECK_EQ(clock, 0x9b5c71c7);
            const Period::Current c = p.follow();
            checkUntouched(hw, clock, k == 0 || k == 3 ? 1 : 0);
            CHECK_EQ(near(c.periodNs, hw.periodNs()), true); // 記録は、いまの状態
            CHECK_EQ(c.totalPixels, 2200 * 1125);
            CHECK_EQ(p.kept(), k == 2); // 2 は、クロックもタイミングも前のまま。使う側は CHANGED でやめる
        }

    // 動かし直したあと、測った長さが正しくなるまでの時間: 0.3 秒までは待って、いまの周期を答える。それより長ければ分からないと答える
    static const uint64_t kLag[] = {60000, 70000, 250000, 290000, 294000, 300000, 301000, 303000, 306000, 600000};
    for (const uint64_t lag : kLag) {
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        hw.change = kChange[0];
        hw.changeAfterStop = 12000;
        hw.meterLagUs = lag;
        CHECK_EQ(p.change(k31k, m), Period::CHANGED);
        const uint64_t t0 = hw.now;
        const Period::Current c = p.follow();
        checkUntouched(hw, 0x9b5c71c7, 1);
        CHECK_EQ(c.periodNs != 0, lag < 300000);
        if (c.periodNs != 0) CHECK_EQ(near(c.periodNs, hw.periodNs()), true);
        CHECK_EQ(hw.now - t0 < 410000, true); // 落ち着くまでの 0.1 秒と、0.3 秒
    }

    printf("something else takes over the output\n");
    // 相手が動かしてからまた止めた (0)、動かす桁の片方だけを替えた (1: 下の桁、2: 上の桁)、片方だけ替えてから 0 に戻した (3)。
    // 手順の途中 (止めて待つ間) と、follow() が落ち着くのを待つ間。どれも、相手が止めたものを動かさない
    static const uint64_t kTake[] = {5000, 24000, 26000, 45000};
    for (const uint64_t after : kTake)
        for (unsigned k = 0; k < 4; k++) {
            FakeHw hw;
            Period p(hw);
            Measure m{hw};
            open(p);
            // 45000 は follow() の間: 先に 12ms でクロックを替えて、手順をやめさせておく
            const bool late = after == 45000;
            hw.takeAfterStop = after;
            hw.takeBits = k == 0 ? 3 : k == 2 ? 2 : 1;
            hw.takeBack = k == 0 || k == 3;
            if (late) hw.change = kChange[0], hw.changeAfterStop = 12000;
            CHECK_EQ(p.change(k31k, m), Period::CHANGED);
            const unsigned writes = hw.writes;
            const Period::Current c = p.follow();
            CHECK_EQ(hw.takenAt != 0, true);
            CHECK_EQ(hw.writes, writes); // 何も書かない
            CHECK_EQ(hw.reg(kRun), 0x20000000 | (hw.takeBack ? 0 : hw.takeBits));
            CHECK_EQ(c.periodNs, 0); // 止まっているので、周期は分からない
            CHECK_EQ(p.kept(), false);
        }

    // 1 回の読みにだけ見えた場合: どの読みで見えても、そのあとは何も書かない。late は、先にクロックを替えて follow() の間も見る
    for (unsigned l = 0; l < 2; l++) {
        const bool late = l == 1;
        const auto run = [late](FakeHw& hw) {
            Period p(hw);
            Measure m{hw};
            open(p);
            if (late) hw.change = kChange[0], hw.changeAfterStop = 12000;
            const Period::Result r = p.change(k31k, m);
            if (r == Period::CHANGED) p.follow();
            return r;
        };
        FakeHw plain;
        CHECK_EQ(run(plain), late ? Period::CHANGED : Period::SWITCHED);
        CHECK_EQ(plain.on(), true);
        const unsigned n = plain.runReads; // 止まっている間に読んだ回数
        CHECK_EQ(n > 1000, true);
        for (unsigned i = 1; i <= n; i += i < 20 || i + 60 > n ? 1 : 37) {
            FakeHw hw;
            hw.blipRead = i;
            CHECK_EQ(run(hw), Period::CHANGED);
            CHECK_EQ(hw.writesAtBlip != 0, true);
            CHECK_EQ(hw.writes, hw.writesAtBlip);
            CHECK_EQ(hw.reg(kRun), 0x20000000);
        }
    }

    printf("the setting changes at other times\n");
    {
        FakeHw hw; // 切り替える前から変わっていた: 止めもしない
        Period p(hw);
        Measure m{hw};
        open(p);
        kChange[1](hw);
        CHECK_EQ(p.kept(), false);
        CHECK_EQ(p.change(k31k, m), Period::CHANGED);
        CHECK_EQ(hw.writes, 0);
        CHECK_EQ(near(p.follow().periodNs, hw.periodNs()), true);
        CHECK_EQ(hw.writes, 0);
    }
    static const uint64_t kLater[] = {60000, 200000};
    for (const uint64_t after : kLater) { // 動かし直して待つ間と、測っている間
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        hw.change = kChange[1];
        hw.changeAfterStop = after;
        CHECK_EQ(p.change(k31k, m), Period::CHANGED);
        p.follow();
        checkUntouched(hw, 0x9b5c71c7, 0);
    }
    { // 起動時の設定に戻す途中 (止めている間)
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        m.lie[0] = 17000000;
        open(p);
        hw.change = kChange[0];
        struct Second { // 1 回目を測り終えてから 10ms 後に変わる
            Measure& m;
            uint32_t operator()(uint32_t ns) {
                const uint32_t v = m(ns);
                m.hw.changeAt = m.hw.now + 10000;
                return v;
            }
        } second{m};
        CHECK_EQ(p.change(k31k, second), Period::CHANGED);
        CHECK_EQ(m.calls, 1);
        p.follow();
        checkUntouched(hw, 0x9b5c71c7, 1);
    }
    { // 変わり続けて落ち着かない: 分からないと答え、何も書かない
        FakeHw hw;
        // 10ms ごとに変える
        struct Busy {
            FakeHw& hw;
            uint32_t read(uint64_t at) {
                if (hw.now % 10000 < 20) hw.reg(kClockDivider) ^= 0x100;
                return hw.read(at);
            }
            void write(uint64_t at, uint32_t v) { hw.write(at, v); }
            uint64_t nowUs() { return hw.nowUs(); }
        } busy{hw};
        HdmiPeriodPi5<Busy> q(busy);
        const uint64_t t0 = hw.now;
        CHECK_EQ(q.follow().periodNs, 0);
        CHECK_EQ(hw.now - t0 < 700000, true);
        CHECK_EQ(hw.writes, 0);
    }

    printf("the frame rate does not come back\n");
    {
        FakeHw hw; // 1 回目は違う周期、戻した分も違う周期: 戻したと言わず、測った周期を答える
        Period p(hw);
        Measure m{hw};
        m.lie[0] = 17000000, m.lie[1] = 17500000;
        open(p);
        CHECK_EQ(p.change(k31k, m), Period::NOT_RESTORED);
        CHECK_EQ(p.firstNs(), 17000000);
        CHECK_EQ(p.measuredNs(), 17500000);
        CHECK_EQ(p.periodNs(), 17500000);
        CHECK_EQ(hw.reg(kClockFactor), kBoot1080); // クロックは戻してある
    }
    {
        FakeHw hw; // 測れない: 周期の記録は、最後に書いたクロックのもの
        Period p(hw);
        Measure m{hw};
        m.blind = true;
        open(p);
        CHECK_EQ(p.change(k31k, m), Period::NOT_RESTORED);
        CHECK_EQ(p.measuredNs(), 0);
        CHECK_EQ(p.periodNs(), k60);
        CHECK_EQ(m.calls, 2);
    }
    {
        FakeHw hw; // 書いても周期が変わらない: 戻ったのは測って確かめられる
        hw.ignoresClock = true;
        Period p(hw);
        Measure m{hw};
        open(p);
        CHECK_EQ(p.change(k31k, m), Period::RESTORED);
        CHECK_EQ(near(p.firstNs(), k60), true);
        CHECK_EQ(p.periodNs(), k60);
    }

    printf("the lines do not go on after the restart\n");
    static const bool kStuck[] = {true, false};
    for (const bool stuck : kStuck) {
        FakeHw hw;
        (stuck ? hw.lineStuck : hw.lineNoRestart) = true;
        Period p(hw);
        Measure m{hw};
        open(p);
        const uint64_t t0 = hw.now;
        // 測った周期が合っていても、待ちが時間切れなら、切り替わったとも戻したとも言わない
        CHECK_EQ(p.change(k31k, m), Period::NOT_RESTORED);
        CHECK_EQ(near(p.firstNs(), k31k), true); // 手順の結果とは別に、測った周期も分かる
        CHECK_EQ(p.firstWrite(), stuck ? Period::WRITE_NO_PICTURE : Period::WRITE_NO_RESTART);
        // 行の番号が動かなければ、2 回目は止まったかの見分けも付かないことがある
        CHECK_EQ(p.lastWrite() != Period::WRITE_OK, true);
        CHECK_EQ(hw.reg(kRun), 0x20000003); // 動かす桁は立てたまま
        CHECK_EQ(hw.now - t0 < 1000000, true);
    }

    printf("booted at 1080p 50 Hz\n");
    {
        FakeHw hw; // 50Hz のモードは帰線が長い (2640 x 1125)。クロックは 60Hz と同じ 148.5MHz
        hw.reg(kOutH1) = 528u << 16 | 0xc000 | 1920;
        hw.reg(kFramePixels) = 2640 * 1125;
        Period p(hw);
        Measure m{hw};
        CHECK_EQ(p.open(2, true, 1920, 1080), Period::OPEN_OK);
        p.setBase(20000000);
        constexpr uint32_t k15k = 16270050;
        CHECK_EQ(p.inRange(k31k), true);
        CHECK_EQ(p.inRange(k15k), false); // 182.5MHz は、確かめた範囲の外
        // 31kHz と 15kHz のモードを 10 回行き来する: 31kHz には合わせ、15kHz ではそのまま。やめない
        HdmiRateDecider d;
        uint64_t now = 0;
        uint32_t hdmi = 20000000;
        unsigned refused = 0, switches = 0;
        for (unsigned i = 0; i < 20; i++) {
            const uint32_t frame = i % 2 != 0 ? k15k : k31k;
            for (unsigned n = 0; n < 500; n++, now += 10000) {
                const HdmiRateDecider::Step s = d.step(now, frame, hdmi, [&](uint32_t ns) { return p.inRange(ns); });
                if (s == HdmiRateDecider::Step::REFUSED) refused++;
                if (s != HdmiRateDecider::Step::SWITCH) continue;
                const bool ok = p.change(frame, m) == Period::SWITCHED;
                CHECK_EQ(ok, true);
                d.switched(now, ok);
                hdmi = p.periodNs();
                switches++;
            }
            CHECK_EQ(near(hw.periodNs(), k31k), true);
        }
        CHECK_EQ(refused, 1);
        CHECK_EQ(switches, 1);
        CHECK_EQ(d.gaveUp(), false);
        // 設定したクロックは、2640 x 1125 画素の分 (決まった形の 2200 x 1125 なら 137258kHz)
        CHECK_EQ(p.wroteClockKHz(), 164710);
    }

    printf("the pixel clock that was set\n");
    {
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        CHECK_EQ(p.wroteClockKHz(), 0);
        CHECK_EQ(p.change(k31k, m), Period::SWITCHED);
        CHECK_EQ(p.wroteClockKHz(), 137258);
        m.lie[m.calls] = 17000000; // 失敗して起動時の設定に戻しても、答えるのは頼んだ周期のために書いた値
        CHECK_EQ(p.change(16270050, m), Period::RESTORED);
        CHECK_EQ(p.wroteClockKHz(), 152120);
        CHECK_EQ(hw.reg(kClockFactor), kBoot1080);
    }
    for (const uint64_t after : kWhen) { // 途中でほかから変えられた: 書く前なら 0、書いたあとなら書いた値 (変えられた値ではない)
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        hw.change = kChange[1];
        hw.changeAfterStop = after;
        CHECK_EQ(p.change(k31k, m), Period::CHANGED);
        CHECK_EQ(p.wroteClockKHz(), after < 25000 ? 0u : 137258u);
    }

    printf("the setting changes after giving up\n");
    {
        FakeHw hw; // 3 回続けて失敗して、切り替えるのをやめた
        Period p(hw);
        Measure m{hw};
        open(p);
        HdmiRateState s;
        s.start();
        for (unsigned i = 0; i < HdmiRateDecider::kMaxFailures; i++) {
            m.calls = 0;
            m.lie[0] = 17000000;
            CHECK_EQ(p.change(k31k, m), Period::RESTORED);
        }
        s.giveUp();
        const unsigned writes = hw.writes;
        for (unsigned i = 0; i < 1000; i++) CHECK_EQ(watch(hw, s, p, 2200 * 1125), true); // 音が動いていなければ何も書かない
        CHECK_EQ(hw.writes, writes);
        kChange[1](hw);
        CHECK_EQ(watch(hw, s, p, 2200 * 1125), false); // 気づく
        s.lose();
        CHECK_EQ(near(p.follow().periodNs, hw.periodNs()), true);
        CHECK_EQ(hw.writes, writes);
    }

    printf("the audio clock after giving up\n");
    for (int i = 0; i < 2; i++) { // 起動時の周期に戻ったあとと、戻らず 17ms で動いているあと
        const bool restored = i == 0;
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        open(p);
        HdmiRateState s;
        s.start();
        for (unsigned i = 0; i < HdmiRateDecider::kMaxFailures; i++) {
            m.calls = 0;
            m.lie[0] = 17000000;
            m.lie[1] = restored ? 0 : 17000000;
            CHECK_EQ(p.change(k31k, m), restored ? Period::RESTORED : Period::NOT_RESTORED);
        }
        s.giveUp();
        const uint32_t pixels = 2200 * 1125, cts = restored ? 148500 : 145588;
        uint32_t video[kSettings + 1];
        for (unsigned i = 0; i <= kSettings; i++) video[i] = hw.reg(i < kSettings ? kSetting[i] : kRun);
        unsigned writes = hw.writes;
        const auto wrote = [&] { const unsigned n = hw.writes - writes; writes = hw.writes; return n; };
        hw.reg(kAudioN) = 0x01000000 | 6144; // やめたあとで音を動かし始めた。下 20 ビットだけが N
        CHECK_EQ(watch(hw, s, p, 0), true); // HDMI0 から音を出していなければ触らない
        CHECK_EQ(wrote(), 0);
        CHECK_EQ(watch(hw, s, p, pixels), true);
        CHECK_EQ(wrote(), 2);
        CHECK_EQ(hw.reg(kAudioCts[0]), cts);
        CHECK_EQ(hw.reg(kAudioCts[1]), cts);
        for (unsigned i = 0; i < 1000; i++) CHECK_EQ(watch(hw, s, p, pixels), true); // 合っていれば書かない
        CHECK_EQ(wrote(), 0);
        for (const uint64_t at : kAudioCts) { // 映像の設定はそのままで、音の時計だけがずれた: その語だけを書き直す
            hw.reg(at) = 137258;
            CHECK_EQ(watch(hw, s, p, pixels), true);
            CHECK_EQ(wrote(), 1);
            CHECK_EQ(hw.reg(at), cts);
        }
        for (unsigned i = 0; i <= kSettings; i++) CHECK_EQ(hw.reg(i < kSettings ? kSetting[i] : kRun), video[i]); // 映像の設定には書かない
        hw.reg(kAudioCts[0]) = 1; // 映像の設定も変えられた: 見張りは音の時計にも書かず、使う側に任せる
        kChange[1](hw);
        CHECK_EQ(watch(hw, s, p, pixels), false);
        s.lose();
        CHECK_EQ(watch(hw, s, p, pixels), true); // 後始末のあとは何もしない
        CHECK_EQ(wrote(), 0);
        CHECK_EQ(hw.reg(kAudioCts[0]), 1);
    }

    printf("ports and chips that are not supported\n");
    for (unsigned stepping = 0; stepping <= 0xff; stepping++) { // 確かめた C1 (0x21) と D0 (0x30) だけ。C0 (0x20) も不明 (0xff) も断る
        const bool ok = stepping == 0x21 || stepping == 0x30;
        CHECK_EQ(chipSupported(stepping), ok);
        FakeHw hw;
        Period p(hw);
        CHECK_EQ(p.open(2, chipSupported(stepping), 1920, 1080), ok ? Period::OPEN_OK : Period::OPEN_CHIP);
        CHECK_EQ(scanLine(hw, 0, chipSupported(stepping)) >= 0, ok);
        CHECK_EQ(hw.reads != 0, ok); // 断る版では、レジスタを 1 つも読まない
        CHECK_EQ(hw.writes, 0);
    }
    {
        FakeHw hw;
        Period p(hw);
        Measure m{hw};
        CHECK_EQ(p.open(0, true, 1920, 1080), Period::OPEN_NO_PORT);
        CHECK_EQ(p.open(7, true, 1920, 1080), Period::OPEN_NOT_HDMI0);
        CHECK_EQ(p.open(3, true, 1920, 1080), Period::OPEN_NOT_HDMI0);
        CHECK_EQ(p.open(2, false, 1920, 1080), Period::OPEN_CHIP);
        CHECK_EQ(p.kept(), false);
        CHECK_EQ(p.change(k31k, m) != Period::SWITCHED, true);
        CHECK_EQ(scanLine(hw, 1, true), -1);
        CHECK_EQ(scanLine(hw, 0, false), -1);
        CHECK_EQ(hw.reads, 0);
        CHECK_EQ(hw.writes, 0);
        CHECK_EQ(scanLine(hw, 0, true) >= 0, true);
        CHECK_EQ(p.open(2, true, 1280, 720), Period::OPEN_SETTING); // 大きさが違う
        hw.reg(kRun) = 0;
        CHECK_EQ(p.open(2, true, 1920, 1080), Period::OPEN_SETTING);
        CHECK_EQ(p.kept(), false);
        CHECK_EQ(hw.writes, 0);
    }
    return finish();
}
