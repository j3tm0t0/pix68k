// Linux の midi_out=host の時刻の計算 (host/alsa_midi_clock.h) の試験。ALSA は使わない
#include "../../host/alsa_midi_clock.h"

#include "test_check.h"

using host::AlsaMidiClock;

namespace {

const int64_t MS = 1000000;
const int RATE = 48000;

int64_t q(int64_t mono) { return mono - 1000 * MS; } // キューの時刻は CLOCK_MONOTONIC から 1000ms 引いたもの

// 音を作るホストと音を出す読み手のまね。読み手はフレーム 0 を時刻 start に出し、そのあと 1 秒に rate * speed
// フレームずつ出す。ホストは period ms ごとに、リングのたまり具合が target フレームになるまでまとめて作る。
// フレーム f が鳴る時刻 (+ delay) に MIDI も予定されるのが正しい
struct Host {
    AlsaMidiClock& c;
    int64_t start = 1000 * MS;
    int64_t now = 1000 * MS;
    uint64_t frames = 0;   // 作ったフレーム数
    unsigned target = 960; // 20ms
    double speed = 1.0;
    uint64_t played() const { return now > start ? (uint64_t)((double)(now - start) * RATE * speed / 1e9) : 0; }
    unsigned fill() const { return frames > played() ? (unsigned)(frames - played()) : 0; }
    // 今のフレーム (最後に作ったもの) が鳴る時刻 (キューの時刻)
    int64_t playAtLast() const { return q(now) + c.frameNs(fill()); }
    void produce() {
        while (fill() < target) {
            frames++;
            if ((frames & 63) == 0) c.observe(now, frames, fill());
        }
    }
    void run(int ms, int periodMs = 10) {
        for (int t = 0; t < ms; t += periodMs) {
            produce();
            now += periodMs * MS;
        }
        produce();
    }
};

bool near(int64_t a, int64_t b, int64_t tol) { return a - b <= tol && b - a <= tol; }

} // namespace

int main() {
    // ふだん: 予定は、そのフレームが鳴る時刻 + delay
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.run(2000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
        CHECK_EQ(c.reanchors(), 0u);
        CHECK_EQ(c.late(), 0u);
    }
    // ホストが 200ms 止まり、そのあと Sound::tuneLatency() のようにリングに多く溜めたまま 60 秒進めても、予定は
    // そのフレームが鳴る時刻からずれない (前は基準が 1 秒に 1ms ずつ下がり、MIDI が OPM より早くなっていった)
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.run(2000);
        h.now += 200 * MS;         // 止まった
        h.start += 200 * MS;       // 読み手は足りなくなって、その分を無音で埋めた
        h.target = 960 + 200 * 48; // たまり具合の目標を 200ms 上げた
        h.run(60000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
        CHECK_EQ(c.reanchors(), 0u);
    }
    // 音のデバイスの時計が 0.005% 遅くても、60 秒後に 1ms 以内に追いつく
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.speed = 0.99995;
        h.run(60000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
    }
    // 音のデバイスの時計が 0.05% (500ppm) 速くても、基準を下げて追いつく: 60 秒後も 1ms 以内
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.speed = 1.0005;
        h.run(60000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
    }
    // 上に外れた観測 (5ms) は、10 秒で戻る
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.run(2000);
        c.observe(h.now, h.frames, h.fill() + 240); // たまり具合を 5ms 多く読んだ
        h.run(10000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
    }
    // 音のデバイスで鳴らしていないとき (--wav など) は、今 + delay に予定し、速さの配分はする
    {
        AlsaMidiClock c(RATE, 30 * MS);
        const int64_t a = c.scheduleNow(5000 * MS, 3);
        CHECK_EQ(a, 5000 * MS + 30 * MS);
        const int64_t b = c.scheduleNow(5000 * MS, 3);
        CHECK_EQ(b, a + 3 * AlsaMidiClock::BYTE_NS);
        AlsaMidiClock z(RATE, 0);
        CHECK_EQ(z.scheduleNow(5000 * MS, 3), 5000 * MS + AlsaMidiClock::MIN_AHEAD_NS);
        CHECK_EQ(z.reanchors(), 0u);
    }
    // 捨てたイベント (rewind()) の分は、あとのイベントを待たせない
    {
        AlsaMidiClock c(RATE, 30 * MS);
        const int64_t a = c.scheduleNow(5000 * MS, 3);
        const AlsaMidiClock::Mark m = c.mark();
        c.scheduleNow(5000 * MS, 266);
        c.scheduleNow(5000 * MS, 266);
        c.rewind(m);
        CHECK_EQ(c.scheduleNow(5000 * MS, 3), a + 3 * AlsaMidiClock::BYTE_NS);
        // 予定をすべて捨てたら (resetPacing())、前の予定に並べない
        c.resetPacing();
        CHECK_EQ(c.scheduleNow(5000 * MS, 3), a);
    }
    // 実時間より速くバイトが届き続けても (--no-wait など)、予定は今 + delay から 5 秒より先に積まない。そのときも
    // 予定は前の予定より前にならない (順番を変えない)
    {
        AlsaMidiClock c(RATE, 30 * MS);
        int64_t last = 0;
        bool ordered = true;
        for (int i = 0; i < 100000; i++) { // 時刻を進めずに 300KB
            const int64_t t = c.scheduleNow(5000 * MS, 3);
            if (t < last) ordered = false;
            last = t;
        }
        CHECK_EQ(ordered, true);
        CHECK_EQ(last - (5000 * MS + 30 * MS) <= AlsaMidiClock::PACE_MAX_NS, true);
        CHECK_EQ(c.overrun() > 0u, true);
        // 上限に届いたあと時刻が進んでも、前の予定より前にはしない
        const int64_t later = c.scheduleNow(5100 * MS, 3);
        CHECK_EQ(later >= last, true);
        // ステートを読んだあとの送り直し (6.4KB、約 2 秒) は詰めない
        AlsaMidiClock d(RATE, 30 * MS);
        for (int i = 0; i < 2133; i++) d.scheduleNow(5000 * MS, 3);
        CHECK_EQ(d.overrun(), 0u);
    }
    // 基準より前に戻る予定 (観測が下がって、前のフレームのイベントが前の予定より早くなる) も、前の予定に揃える
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.run(1000);
        const int64_t a = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        const int64_t b = c.schedule(h.now, q(h.now), h.frames - 480, h.fill(), 3); // 10ms 前のフレーム
        CHECK_EQ(b >= a, true);
    }
    // リングを 0 に戻したら (restart())、基準を次の観測で取り直す。作ったのに鳴らないフレームがあると、そのあとの
    // フレームは早く鳴る (観測が下がる)。取り直さなければ、1 秒に 1ms しか下がらない
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.target = 9600; // 200ms 溜める
        h.run(1000);
        h.start -= c.frameNs(h.fill()); // リングに溜まっていた 200ms 分を鳴らさずに捨てた (このあとのフレームは 200ms 早く鳴る)
        c.restart();
        h.run(1000);
        const int64_t t = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t, h.playAtLast() + 30 * MS, 1 * MS), true);
    }
    // 予定が 2 秒より先になれば、基準を今に決め直し、先に予定したイベントの後ろにも並べない
    {
        AlsaMidiClock c(RATE, 30 * MS);
        c.schedule(10000 * MS, q(10000 * MS), 0, 0, 3);
        const int64_t now = 5000 * MS; // 時計が戻った
        const int64_t t = c.schedule(now, q(now), 0, 0, 3);
        CHECK_EQ(t, q(now) + 30 * MS);
        CHECK_EQ(c.reanchors(), 1u);
        CHECK_EQ(c.paced(), 0u);
    }
    // 鳴る時刻 + delay が今から 1ms 以内なら (リングが空で delay が 0)、今 + 1ms にして late に数える。
    // リングにたまっていれば late にならない
    {
        AlsaMidiClock c(RATE, 0);
        Host h{c};
        h.run(2000);
        const int64_t t0 = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(near(t0, h.playAtLast(), 1 * MS), true);
        CHECK_EQ(c.late(), 0u);
        AlsaMidiClock e(RATE, 0);
        const int64_t t1 = e.schedule(h.now, q(h.now), h.frames, 0, 3);
        CHECK_EQ(t1, q(h.now) + AlsaMidiClock::MIN_AHEAD_NS);
        CHECK_EQ(e.late(), 1u);
        // 音を作り始める前 (フレーム 0) は数えない
        e.schedule(h.now, q(h.now), 0, 0, 3);
        CHECK_EQ(e.late(), 1u);
    }
    // 同じフレームに並んだイベント (ステートを読んだあとの送り直し) は、1 バイト 320us ずつずらす
    {
        AlsaMidiClock c(RATE, 30 * MS);
        Host h{c};
        h.run(500);
        const int64_t a = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        const int64_t b = c.schedule(h.now, q(h.now), h.frames, h.fill(), 266); // MT-32 のシステムエクスクルーシブ
        const int64_t d = c.schedule(h.now, q(h.now), h.frames, h.fill(), 3);
        CHECK_EQ(b - a, 3 * AlsaMidiClock::BYTE_NS);
        CHECK_EQ(d - b, 266 * AlsaMidiClock::BYTE_NS);
        CHECK_EQ(c.paced(), 2u);
    }
    // 4 日以上動かしても (フレームの数 x 10^9 が 64 ビットを超えても) 時刻が飛ばない。メニューを開いたまま
    // 3 時間経っても (経った時間の計算があふれない)
    {
        AlsaMidiClock c(RATE, 30 * MS);
        const uint64_t f = (uint64_t)RATE * 86400 * 5; // 5 日
        const int64_t mono = 2000 * MS + (int64_t)86400 * 5 * 1000000000;
        c.observe(mono, f, 960);
        const int64_t later = mono + (int64_t)3 * 3600 * 1000000000;
        const uint64_t f2 = f + (uint64_t)RATE * 3 * 3600;
        const int64_t t = c.schedule(later, q(later), f2, 960, 3);
        CHECK_EQ(near(t, q(later) + 20 * MS + 30 * MS, 1 * MS), true);
        CHECK_EQ(c.reanchors(), 0u);
    }
    return finish();
}
