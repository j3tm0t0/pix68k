#include <stdlib.h>
// src/platform/vsync_lock.h のテスト: HDMI の vsync に合わせるかの判定 (平均と行き来の幅)、ずらす量 (目標、半周期での
// 折り返し、上限)、lead の変え方、窓の決め方と窓までの時間、待つかの判定、ns の端数の持ち越し。最後に、コア 1 と写すコアを
// 真似て (処理時間のばらつき、待ち時間が届くまでの遅れを入れて)、位相が目標に寄ることを確かめる
#include "platform/vsync_lock.h"
#include "test_check.h"

namespace {

using platform::VsyncPhaseLock;

constexpr uint32_t kHdmi = 18031734; // docs/baremetal.md の hdmi_timings (137.258MHz) の Pi 4 で測った周期 (ns)

void testGate() {
    printf("gate\n");
    VsyncPhaseLock l;
    CHECK_EQ(l.updateGate(kHdmi), false); // 周期がまだない
    l.setHdmiPeriod(kHdmi);
    for (unsigned i = 0; i < VsyncPhaseLock::kWarmupFrames; i++) CHECK_EQ(l.updateGate(18031900), false); // 平均を取る間
    CHECK_EQ(l.updateGate(18031900), true); // 9ppm
    CHECK_EQ(l.engaged(), true);
    // HDMI が 60Hz で X68000 のフレームが 55.46Hz: 合わせない (最初のフレームが HDMI の周期と同じでも)
    VsyncPhaseLock m;
    m.setHdmiPeriod(16666667);
    m.updateGate(16666667);
    for (int i = 0; i < 100; i++) CHECK_EQ(m.updateGate(18031734), false);
    // 1 フレームずつのばらつき (±200ppm) は平均で吸収する
    VsyncPhaseLock n;
    n.setHdmiPeriod(kHdmi);
    for (int i = 0; i < 200; i++) n.updateGate(i & 1 ? kHdmi + 3600 : kHdmi - 3600);
    CHECK_EQ(n.engaged(), true);
    // 行き来の幅: 450ppm は合わせ始めないが、合わせている間は続ける。550ppm でやめる
    VsyncPhaseLock p;
    p.setHdmiPeriod(kHdmi);
    const uint32_t off450 = kHdmi + kHdmi / 1000000 * 450;
    for (int i = 0; i < 100; i++) CHECK_EQ(p.updateGate(off450), false);
    VsyncPhaseLock q;
    q.setHdmiPeriod(kHdmi);
    for (int i = 0; i < 100; i++) q.updateGate(kHdmi);
    CHECK_EQ(q.engaged(), true);
    for (int i = 0; i < 200; i++) q.updateGate(off450);
    CHECK_EQ(q.engaged(), true);
    const uint32_t off550 = kHdmi + kHdmi / 1000000 * 550;
    for (int i = 0; i < 200; i++) q.updateGate(off550);
    CHECK_EQ(q.engaged(), false);
    // 周期を設定し直すとやめる
    q.setHdmiPeriod(kHdmi);
    CHECK_EQ(q.updateGate(kHdmi), false);
    q.setHdmiPeriod(0);
    CHECK_EQ(q.updateGate(kHdmi), false);
}

void testCorrection() {
    printf("correction\n");
    VsyncPhaseLock l;
    CHECK_EQ(l.correction(5000000), 0); // 周期がない
    l.setHdmiPeriod(kHdmi);
    CHECK_EQ(l.lead(), VsyncPhaseLock::kInitialLeadNs);
    const int32_t lead = l.lead();
    const int32_t most = (int32_t)((int64_t)kHdmi * VsyncPhaseLock::kMaxStepPpm / 1000000);
    CHECK_EQ(l.correction(lead), 0);
    CHECK_EQ(l.correction(lead + 80000), 10000); // 早く終えた: 遅らせる (1/8)
    CHECK_EQ(l.correction(lead - 80000), -10000);
    CHECK_EQ(l.correction(lead + 3000000), most); // 上限まで
    CHECK_EQ(l.correction(0), -most);             // 窓の中で終えた: 早める
    // 窓まで 1 周期近く = 窓を過ぎたばかり: 早める
    CHECK_EQ(l.correction((int32_t)kHdmi - 100000), -most);
    CHECK_EQ(l.correction(lead + (int32_t)kHdmi), 0); // 1 周期先は同じ位相
}

void testLead() {
    printf("lead\n");
    VsyncPhaseLock l;
    l.setHdmiPeriod(kHdmi);
    const int32_t lead0 = l.lead();
    const int32_t step = VsyncPhaseLock::kLeadStepNs;
    l.adaptLead(VsyncPhaseLock::kTargetWaitNs);
    CHECK_EQ(l.lead(), lead0);
    l.adaptLead(VsyncPhaseLock::kTargetWaitNs + 16000); // 待ちすぎ: 短く (1/16)
    CHECK_EQ(l.lead(), lead0 - 1000);
    l.adaptLead(VsyncPhaseLock::kTargetWaitNs - 16000); // 待ち足りない: 長く
    CHECK_EQ(l.lead(), lead0);
    l.adaptLead(VsyncPhaseLock::kTargetWaitNs + 3000000); // 1 回に変える量の上限
    CHECK_EQ(l.lead(), lead0 - step);
    l.adaptLead(-2000000); // 遅れた: 長く (速く)
    CHECK_EQ(l.lead(), lead0 - step + VsyncPhaseLock::kLeadLateStepNs);
    l.adaptLead(0); // 待たずに写した (窓の中で着いた): 長く (ゆっくり)
    CHECK_EQ(l.lead(), lead0 + VsyncPhaseLock::kLeadLateStepNs);
    // 半周期近く遅れた (折り返すと早いと読み違える境目): 長く
    {
        VsyncPhaseLock b;
        b.setHdmiPeriod(kHdmi);
        const int32_t lead1 = b.lead();
        b.adaptLead(-8500000);
        CHECK_EQ(b.lead(), lead1 + VsyncPhaseLock::kLeadLateStepNs);
        b.adaptLead((int32_t)kHdmi / 2); // 半周期待った: 短く
        CHECK_EQ(b.lead(), lead1 + VsyncPhaseLock::kLeadLateStepNs - step);
    }
    // 位相を寄せている途中 (上限までずらすフレームが kPullFrames 続いた) は変えない。1 フレームだけなら変える
    const int32_t before = l.lead();
    l.correction(l.lead() + 5000000);
    CHECK_EQ(l.pulling(), false);
    for (unsigned i = 1; i < VsyncPhaseLock::kPullFrames; i++) l.correction(l.lead() + 5000000);
    CHECK_EQ(l.pulling(), true);
    {
        // 向きが入れ替わる上限 (処理時間の揺れ) と、途中で 1 回途切れた続きは数えない
        VsyncPhaseLock m;
        m.setHdmiPeriod(kHdmi);
        for (unsigned i = 0; i < 4 * VsyncPhaseLock::kPullFrames; i++)
            m.correction(m.lead() + (i & 1 ? 5000000 : -5000000));
        CHECK_EQ(m.pulling(), false);
        for (unsigned i = 0; i + 1 < VsyncPhaseLock::kPullFrames; i++) m.correction(m.lead() + 5000000);
        m.correction(m.lead());
        for (unsigned i = 0; i + 1 < VsyncPhaseLock::kPullFrames; i++) m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), false);
        m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), true);
    }
    {
        // 合わせている間に寄せている途中になり、合わせるのをやめたら数え直す (周期がずれたときと、周期を渡さないとき)
        VsyncPhaseLock m;
        m.setHdmiPeriod(kHdmi);
        for (unsigned i = 0; i <= VsyncPhaseLock::kWarmupFrames; i++) m.updateGate(kHdmi);
        CHECK_EQ(m.engaged(), true);
        for (unsigned i = 0; i < VsyncPhaseLock::kPullFrames; i++) m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), true);
        m.updateGate(kHdmi * 2);
        CHECK_EQ(m.engaged(), false);
        CHECK_EQ(m.pulling(), false);
        // 合わせ直したら、同じ向きの上限が kPullFrames 続くまで寄せている途中にしない (続いた数も数え直している)
        for (int i = 0; i < 200 && !m.engaged(); i++) m.updateGate(kHdmi);
        CHECK_EQ(m.engaged(), true);
        for (unsigned i = 0; i + 1 < VsyncPhaseLock::kPullFrames; i++) m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), false);
        m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), true);
        // 合わせている間に周期を渡さないフレーム (updateGate(0)) が来ても数え直す。合わせ直したあと、同じ向きの上限が
        // kPullFrames 続くまで寄せている途中にしない
        m.updateGate(0);
        CHECK_EQ(m.engaged(), false);
        CHECK_EQ(m.pulling(), false);
        for (int i = 0; i < 200 && !m.engaged(); i++) m.updateGate(kHdmi);
        CHECK_EQ(m.engaged(), true);
        for (unsigned i = 0; i + 1 < VsyncPhaseLock::kPullFrames; i++) m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), false);
        m.correction(m.lead() + 5000000);
        CHECK_EQ(m.pulling(), true);
    }
    l.adaptLead(-2000000);
    CHECK_EQ(l.lead(), before);
    l.correction(l.lead());
    CHECK_EQ(l.pulling(), false);
    // 下限と上限
    for (int i = 0; i < 10000; i++) l.adaptLead(8000000);
    CHECK_EQ(l.lead(), VsyncPhaseLock::kMinLeadNs);
    for (int i = 0; i < 10000; i++) l.adaptLead(-8000000);
    CHECK_EQ(l.lead(), (int32_t)kHdmi / 2);
}

void testUntilAndWait() {
    printf("until and wait\n");
    CHECK_EQ(platform::vsyncUntilWindowNs(1080, 1080, 16000), 0);
    CHECK_EQ(platform::vsyncUntilWindowNs(1100, 1080, 16000), 0);
    CHECK_EQ(platform::vsyncUntilWindowNs(1079, 1080, 16000), 16000);
    CHECK_EQ(platform::vsyncUntilWindowNs(0, 1080, 16000), 1080 * 16000);
    CHECK_EQ(platform::vsyncShouldWait(0, kHdmi), true);
    CHECK_EQ(platform::vsyncShouldWait((int32_t)kHdmi / 2, kHdmi), true);
    CHECK_EQ(platform::vsyncShouldWait((int32_t)kHdmi / 2 + 1, kHdmi), false); // 窓を過ぎたばかり: 待たない
}

void testWindow() {
    printf("window\n");
    platform::VsyncWindow w = platform::vsyncWindowFor(1079, 126000);
    CHECK_EQ(w.endLine, 1079u);
    CHECK_EQ(w.open(1079), true);
    CHECK_EQ(w.open(1078), false);
    CHECK_EQ(w.open(0), false);
    platform::VsyncWindow v = platform::vsyncWindowFor(1079, 40000);
    CHECK_EQ(v.endLine, 1079u - 67u);
    CHECK_EQ(v.open(1012), true);
    CHECK_EQ(v.open(1011), false);
    v.topLines = 4;
    CHECK_EQ(v.open(3), true);
    CHECK_EQ(v.open(4), false);
}

void testAccumulator() {
    printf("accumulator\n");
    platform::NsAccumulator a;
    CHECK_EQ(a.addNs(400), 0);
    CHECK_EQ(a.addNs(700), 1); // 1100 -> 1us、100 残る
    CHECK_EQ(a.addNs(-1200), -1); // -1100 -> -1us、-100 残る
    CHECK_EQ(a.addNs(100), 0);
    CHECK_EQ(a.addNs(25000), 25);
}

// コア 1 と写すコアを真似る。HDMI の窓は時刻 k * kHdmi。コア 1 はフレームを start に始め、busy で終え、終えたときの
// 窓までの時間で位相をずらす。写すコアは、終えてから tail (合成の残り) で絵ができ、前のフレームを写し終えていなければ
// それを待ってから窓を待つ (窓を待つ間は次のフレームを合成できない)。窓まで半周期より長ければ待たずに写す。
// busy と tail は jitter の幅でばらつかせ、待ち時間がコア 1 に届くのは delay フレームあと (0 なら同じフレームの終わり)。
// X68000 の周期は HDMI より 3ppm 長い。最後の 1000 フレームで、待ち時間の平均が目標の近くに落ち着き、遅れて写した
// フレームがなく、ずらす量が周期の差ほどに収まること。初めの位相を変えても同じ
struct SimResult {
    int64_t waitAvg = 0;
    int late = 0;
    int64_t shift = 0;
};

SimResult simulate(int64_t start0, int64_t tail0, int64_t jitter, int delay) {
    VsyncPhaseLock l;
    l.setHdmiPeriod(kHdmi);
    const int64_t xPeriod = kHdmi + 54; // 3ppm
    const int64_t busy0 = 1700000;
    const int64_t copy = 4000000;
    int64_t start = start0;
    int64_t presenterFree = 0; // 写すコアが前のフレームを写し終える時刻
    uint32_t rng = 12345;
    auto rand = [&](int64_t range) -> int64_t { // -range..range
        rng = rng * 1103515245u + 12345u;
        return range == 0 ? 0 : (int64_t)(rng >> 8) % (2 * range + 1) - range;
    };
    int32_t pending[4] = {0, 0, 0, 0};
    SimResult r;
    constexpr int kFrames = 12000;
    for (unsigned i = 0; i < VsyncPhaseLock::kWarmupFrames; i++) l.updateGate((uint32_t)xPeriod);
    for (int f = 0; f < kFrames; f++) {
        CHECK_EQ(l.updateGate((uint32_t)xPeriod), true);
        const int64_t end = start + busy0 + rand(jitter);
        const int32_t until = (int32_t)((kHdmi - end % kHdmi) % kHdmi);
        int64_t ready = end + tail0 + rand(jitter);
        if (ready < presenterFree) ready = presenterFree;
        const int64_t pos = ready % kHdmi;
        const int64_t untilAtReady = pos == 0 ? 0 : kHdmi - pos;
        int32_t wait;
        if (platform::vsyncShouldWait((int32_t)untilAtReady, kHdmi)) {
            wait = (int32_t)untilAtReady;
            presenterFree = ready + untilAtReady + copy;
        } else {
            wait = -(int32_t)(kHdmi - untilAtReady); // 窓を過ぎていた: 待たずに写す
            presenterFree = ready + copy;
        }
        // 待ち時間は delay フレームあとに届く
        for (int i = 3; i > 0; i--) pending[i] = pending[i - 1];
        pending[0] = wait;
        l.adaptLead(pending[delay]);
        const int32_t c = l.correction(until);
        if (f >= kFrames - 1000) {
            r.waitAvg += wait;
            if (wait < 0) r.late++;
            r.shift += c;
        }
        start += xPeriod + c;
    }
    r.waitAvg /= 1000;
    return r;
}

void testConverges() {
    printf("converges\n");
    static const int64_t kStarts[] = {0, 3000000, 9000000, 15000000, 17500000};
    static const int64_t kTails[] = {500000, 3000000, 8000000};
    static const int64_t kJitters[] = {0, 400000};
    static const int kDelays[] = {0, 1, 3};
    for (int64_t start0 : kStarts)
        for (int64_t tail : kTails)
            for (int64_t jitter : kJitters)
                for (int delay : kDelays) {
                    const SimResult r = simulate(start0, tail, jitter, delay);
                    const bool ok = r.waitAvg > VsyncPhaseLock::kTargetWaitNs - 150000 &&
                                    r.waitAvg < VsyncPhaseLock::kTargetWaitNs + 150000 && r.late == 0 &&
                                    (jitter != 0 || (r.shift > -54000 - 20000 && r.shift < -54000 + 20000));
                    if (!ok)
                        printf("  start %lld tail %lld jitter %lld delay %d: wait %lld late %d shift %lld\n",
                               (long long)start0, (long long)tail, (long long)jitter, delay, (long long)r.waitAvg, r.late,
                               (long long)r.shift);
                    CHECK_EQ(ok, true);
                }
}

// フレームバッファが 2 枚のとき: 遅れは前の絵を 2 回以上出したときだけ。lead は半周期のまま
void testFlipWait() {
    using platform::vsyncFlipWaitNs;
    printf("flip wait\n");
    const uint32_t p = 18031710;
    CHECK_EQ(vsyncFlipWaitNs(3000000, 0, p, false), 3000000);
    CHECK_EQ(vsyncFlipWaitNs(15000000, 0, p, false), 15000000); // 半周期より長くても遅れではない
    CHECK_EQ(vsyncFlipWaitNs(15000000, 9000000, p, false), 24000000);
    CHECK_EQ(vsyncFlipWaitNs(15000000, 50000000, p, false), (int32_t)(p * 2));
    CHECK_EQ(vsyncFlipWaitNs(15000000, 0, p, true), 15000000 - (int32_t)p);
    CHECK_EQ(vsyncFlipWaitNs((int32_t)p, 0, p, true), -1);
    // 合成に重いフレームが混ざっても、前の絵を 2 度出すのは初めの何回かだけで、あとは続けて出る。
    // コア 1 はフレームを終えたとき、前のフレームの合成が終わっていなければ待つ。写すコアは、前の切り替えが効くのを待ってから書く
    static const int64_t kStarts[] = {100000, 4000000, 9000000, 14000000, 17900000};
    for (int64_t start : kStarts) {
        VsyncPhaseLock l;
        l.setTwoBuffers(true);
        l.setHdmiPeriod(p);
        int64_t base = start, done = 0, latch = 0; // コア 1 の予定、前の合成の終わり、前の切り替えが効いた帰線
        int lateRepeats = 0;
        for (int i = 0; i < 20000; i++) {
            const int64_t end = base > done ? base : done;
            const int64_t compose = i % 97 == 0 ? 13000000 : i % 31 == 0 ? 7000000 : 1500000;
            done = (end > latch ? end : latch) + compose;
            const int64_t next = (done / p + 1) * p;
            if (i > 3000 && next - latch > p) lateRepeats++;
            CHECK_EQ(i == 0 || next > latch, true); // どの絵も出る
            latch = next;
            const int32_t until = (int32_t)(p - end % p);
            l.adaptLead(vsyncFlipWaitNs(until, 0, p, false));
            base += p + l.correction(until);
        }
        if (lateRepeats > 1) printf("  start %lld: %d repeats\n", (long long)start, lateRepeats);
        CHECK_EQ(lateRepeats <= 1, true);
        CHECK_EQ(l.lead(), (int32_t)(p / 2));
    }
}

// フレームバッファが 2 枚で、合成と写しに半周期より長くかかるとき (3840x1600 の重い video_filter)。コア 1 は、コア 2 が前のフレームを
// 終えるまで次のフレームを渡せない。基準の時刻がずれ続けず、コア 1 が予定に遅れ続けず、どの絵も 1 回ずつ出ること
void testHeavyCompose() {
    const int64_t p = 18031711;
    static const int64_t kDrift[] = {-1500, 0, 1500}, kCopy[] = {1500000, 6000000, 9700000, 12000000};
    for (const int64_t drift : kDrift) { // X68000 と HDMI の周期の差 (約 80ppm)
        for (const int64_t copy : kCopy) {
            for (int64_t start = 0; start < p; start += p / 7) {
                VsyncPhaseLock l;
                l.setTwoBuffers(true);
                l.setHdmiPeriod(p);
                int64_t base = start, last = 0, free = 0, latch = 0, shifted = 0; // 予定、前のフレームの終わり、コア 2 が空く時刻、前の切り替えが効いた帰線
                int repeats = 0, replaced = 0, late = 0;
                const int kFrames = 30000, kSettled = 3000;
                for (int i = 0; i < kFrames; i++) {
                    const int64_t begin = base > last ? base : last;
                    const int64_t ready = begin + 2500000 + (i * 7919 % 13) * 60000; // 処理の時間は揺れる
                    const int64_t end = ready > free ? ready : free;
                    last = end;
                    const int64_t composed = end + 1800000;
                    free = (composed > latch ? composed : latch) + copy + ((int64_t)i * 104729 % 11) * 50000;
                    const int64_t next = (free / p + 1) * p;
                    const int32_t until = (int32_t)(p - end % p);
                    const int64_t nominal = base + p + drift, ahead = nominal - end;
                    const int32_t s = l.correction(l.scheduleUntil(until, ahead));
                    base = nominal + s;
                    if (i > kSettled) {
                        shifted += s + drift;
                        if (next - latch > p) repeats++;
                        if (next <= latch) replaced++;
                        if (ahead < 0) late++;
                    }
                    latch = next;
                }
                const bool good = repeats <= 1 && replaced == 0 && late == 0 && shifted < p / 20 && shifted > -p / 20;
                if (!good)
                    printf("  drift %lld copy %lld start %lld: %d repeats, %d replaced, %d late, shifted %lld\n", (long long)drift, (long long)copy,
                           (long long)start, repeats, replaced, late, (long long)shifted);
                CHECK_EQ(good, true);
            }
        }
    }
}

// 大きさか写し方が変わるたびに番号が変わる。待ち時間と組にしても値が変わらない
void testHeavyKey() {
    printf("heavy key\n");
    using platform::HeavyShape;
    platform::HeavyKey k;
    CHECK_EQ(k.key(), 0);
    const HeavyShape shapes[] = {{768, 512, 1440, 1080, true}, {768, 512, 1920, 1080, true}, {768, 512, 1920, 1080, false},
                                 {512, 512, 1920, 1080, false}, {512, 256, 1920, 1080, false}, {512, 256, 1920, 1050, false}};
    int last = 0;
    for (const HeavyShape& s : shapes) {
        k.set(s);
        const int now = k.key();
        CHECK_EQ(now != 0 && now != last, true);
        k.set(s); // 同じなら変わらない
        CHECK_EQ(k.key(), now);
        last = now;
    }
    k.set({});
    CHECK_EQ(k.key(), 0);
    k.set(shapes[0]);
    CHECK_EQ(k.key() != 0 && k.key() != last, true);
    for (int i = 0; i < 70000; i++) { // 番号がひと回りしても 0 にならない
        k.set(shapes[i & 1]);
        if (k.key() == 0) CHECK_EQ(i, -1);
    }
    const int32_t waits[] = {0, 1, -1, 8500000, -8500000, INT32_MIN, INT32_MAX};
    for (int32_t ns : waits) {
        const platform::VsyncReport r = platform::VsyncReport::unpack(platform::VsyncReport{ns, 65535, 40000}.pack());
        CHECK_EQ(r.waitNs, ns);
        CHECK_EQ(r.seq == 65535 && r.heavyKey == 40000, true);
    }
}

// 重いフレームとの差: 1 回だけの外れ値は使わず、重いフレームが来なくなれば忘れる
void testHeavyFrames() {
    printf("heavy frames\n");
    using platform::HeavyFrames;
    HeavyFrames h;
    CHECK_EQ(h.slackNs(600000), 0);
    CHECK_EQ(h.slackNs(9000000), 0); // 外れ値 1 回
    CHECK_EQ(h.slackNs(600000), 0);
    CHECK_EQ(h.slackNs(4600000), 0); // 2 回目の重いフレーム
    CHECK_EQ(h.slackNs(600000), 4000000);
    CHECK_EQ(h.slackNs(8000000), 0);
    CHECK_EQ(h.slackNs(600000), HeavyFrames::kMaxSlackNs);
    unsigned n = 0; // 軽いフレームだけになったら、2 区切りのうちに 0 に戻る。1 区切りの間は残る
    while (h.slackNs(600000) != 0 && n < 3 * HeavyFrames::kFrames) n++;
    CHECK_EQ(n >= HeavyFrames::kFrames && n <= 2 * HeavyFrames::kFrames, true);
}

// 軽い場面 (1500 フレーム) と重い場面 (500 フレーム) を繰り返す。最初の 1 回のあと、窓に遅れたフレームの数を返す
int lateInScenes(uint32_t key, int64_t light, int64_t heavy, int delay, int64_t& waitLight) {
    VsyncPhaseLock l;
    l.setHdmiPeriod(kHdmi);
    for (unsigned i = 0; i < VsyncPhaseLock::kWarmupFrames; i++) l.updateGate(kHdmi);
    int64_t start = 9000000, free = 0;
    int32_t pending[4] = {0, 0, 0, 0};
    int late = 0, n = 0;
    waitLight = 0;
    for (int f = 0; f < 20000; f++) {
        l.updateGate(kHdmi);
        const bool isHeavy = f % 2000 >= 1500;
        const int64_t end = start + 1700000 + f * 7919 % 13 * 20000;
        int64_t ready = end + (isHeavy ? heavy : light);
        if (ready < free) ready = free;
        const int64_t until = (kHdmi - ready % kHdmi) % kHdmi;
        const bool waits = platform::vsyncShouldWait((int32_t)until, kHdmi);
        const int32_t wait = waits ? (int32_t)until : -(int32_t)(kHdmi - until);
        free = ready + (waits ? until : 0) + (isHeavy ? 11000000 : 3000000);
        for (int i = 3; i > 0; i--) pending[i] = pending[i - 1];
        pending[0] = wait;
        if (f >= 2000 && wait < 0) late++;
        if (f >= 2000 && f % 2000 >= 1000 && !isHeavy) waitLight += wait, n++;
        l.adaptLead(pending[delay], key);
        start += kHdmi + l.correction((int32_t)((kHdmi - end % kHdmi) % kHdmi));
    }
    waitLight /= n;
    return late;
}

void testScenes() {
    printf("scenes\n");
    static const int kDelays[] = {0, 1, 3};
    for (int delay : kDelays) {
        int64_t w;
        CHECK_EQ(lateInScenes(0, 600000, 4600000, delay, w) > 0, true); // 重いフレームの分を残さないと遅れる
        CHECK_EQ(lateInScenes(1, 600000, 4600000, delay, w), 0);
        CHECK_EQ(w > 4000000 && w < 6000000, true); // 軽い場面は、重い場面との差 (4ms) + 目標 (1ms) ほど待つ
        CHECK_EQ(lateInScenes(1, 2000000, 2000000, delay, w), 0);
        CHECK_EQ(w > 700000 && w < 1500000, true); // 差がなければ、目標のまま
    }
}

} // namespace

int main() {
    testHeavyCompose();
    testHeavyKey();
    testHeavyFrames();
    testScenes();
    testFlipWait();
    testGate();
    testCorrection();
    testLead();
    testUntilAndWait();
    testWindow();
    testAccumulator();
    testConverges();
    return finish();
}
