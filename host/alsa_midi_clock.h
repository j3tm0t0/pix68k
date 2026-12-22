// Linux の midi_out=host で、MIDI のイベントを鳴らす時刻を決める計算 (host/alsa_midi.cpp)。ALSA を使わないので単体で試験できる
// (tests/unit/alsa_midi_clock_test.cpp)。時刻はすべて ns。
//
// 基準: MIDI ボードのバイトは、音を作るときに出力のフレームの位置 f で届く。そのフレームは、作った時刻 mono に、
// 音のリングにたまっている fill フレームを読み手が出し終えたあとで鳴る。そこで R = mono + fill / rate - f / rate を
// 観測する。R はフレーム 0 が鳴る時刻 (音のデバイスのバッファの分を除く) で、まとめて作っても、ホストが止まったあとに
// Sound::tuneLatency() がリングに多く溜めても変わらない。R がずれるのは、読み手が 512 フレームずつ取り出すときの刻みと、
// 音のデバイスとの時計のずれだけなので、R の最大 base を基準にし、f のイベントは base + f / rate + delay に予定する。
// base は 1 秒に 1ms ずつ下げ、新しい観測が上回れば上げる。下げるのは、音のデバイスの時計が CLOCK_MONOTONIC より
// 速いときに追いつくため (1000ppm まで) と、上に外れた観測 (読み手が遅れて取り出したときなど) から戻るため。観測は
// 約 10ms ごとに最大に届くが、その間も下げるので、MIDI は平均 0.1〜0.3ms、最大 0.5ms ほど早くなる。
// 前は fill を見ずに mono - f / rate の最大を基準にしていて、止まったあとにリングが多く溜まると、
// 基準が下がり続けて MIDI が OPM より早く鳴った。
//
// 予定が今より FAR_NS より先になったときは、base を今の観測にして決め直す (正しい状態では起きない。時計が飛んだときなどの
// 保険)。予定が今から 1ms 以内か過去になれば、今 + 1ms にする (late に数える。音を作り始める前は数えない)。
//
// 速さの配分: 予定は前のイベントを送り終える時刻 (前の予定 + そのバイト数 x 320us) より前にしない。ふだんは MIDI ボードが
// 31.25kbps で送るので変わらないが、ステートを読んだあとの送り直し (最大 6.4KB ほど、送るのに約 2 秒) は同じフレームの
// 位置でまとめて届く。同じ時刻に予定すると、USB-MIDI の先の実機の音源では、カーネルの rawmidi のバッファ (4KB) から
// あふれて欠ける。ただし今 + delay から PACE_MAX_NS より先には積まない (実時間より速く回したとき)。そのときも、予定は
// 前の予定より前にしない (ノートオフがノートオンを追い越さないように)。
#pragma once

#include <stdint.h>

namespace host {

class AlsaMidiClock {
public:
    static constexpr int64_t BYTE_NS = 320000;          // 31.25kbps で 1 バイト
    static constexpr int64_t MIN_AHEAD_NS = 1000000;    // 今からこれより先に予定する
    static constexpr int64_t FAR_NS = 2000000000;       // 予定がこれより先なら基準を決め直す
    static constexpr int64_t PACE_MAX_NS = 5000000000;  // 速さの配分で後ろにずらすのは、今 + delay からここまで
    static constexpr int64_t DECAY_DIV = 1000;          // base を経った時間の 1/1000 (1 秒に 1ms) ずつ下げる

    AlsaMidiClock(int rate, int64_t delayNs) : rate_(rate > 0 ? rate : 48000), delayNs_(delayNs > 0 ? delayNs : 0) {}

    // 出力のフレーム f を時刻 mono (CLOCK_MONOTONIC) に作った。そのとき音のリングに fill フレームたまっていた
    void observe(int64_t mono, uint64_t f, unsigned fill) {
        const int64_t r = mono + frameNs(fill) - frameNs(f);
        if (!haveBase_) {
            base_ = r;
            haveBase_ = true;
        } else {
            const int64_t elapsed = mono - lastObs_;
            if (elapsed > 0) base_ -= elapsed / DECAY_DIV;
            if (r > base_) base_ = r;
        }
        lastObs_ = mono;
    }

    // フレーム f の、bytes バイトのイベントを鳴らす時刻 (キューの時刻)。mono と qnow は同じ瞬間の CLOCK_MONOTONIC と
    // キューの時刻、fill はそのときの音のリングのたまり具合
    int64_t schedule(int64_t mono, int64_t qnow, uint64_t f, unsigned fill, unsigned bytes) {
        observe(mono, f, fill);
        int64_t t = base_ + frameNs(f) + delayNs_ + (qnow - mono);
        if (t > qnow + delayNs_ + FAR_NS) {
            base_ = mono + frameNs(fill) - frameNs(f);
            t = base_ + frameNs(f) + delayNs_ + (qnow - mono);
            // 先に予定したイベント (2 秒以上先) の後ろに並べない。時計が飛んだときだけなので、順番より今に出すのを取る
            nextFree_ = 0;
            lastT_ = 0;
            reanchors_++;
        }
        if (t < qnow + MIN_AHEAD_NS) {
            t = qnow + MIN_AHEAD_NS;
            if (f > 0) late_++; // 音を作り始める前 (起動したときに送る止めるバイト) は数えない
        }
        return pace(qnow, t, bytes);
    }

    // 音のデバイスで鳴らしていないとき (フレームが実時間と関係なく進む): 今 + delay に予定する (速さの配分はする)
    int64_t scheduleNow(int64_t qnow, unsigned bytes) {
        return pace(qnow, qnow + (delayNs_ > MIN_AHEAD_NS ? delayNs_ : MIN_AHEAD_NS), bytes);
    }

    // 速さの配分の状態。mark() で取っておき、そのあとに予定したイベントを捨てたら rewind() で戻す (捨てた分の送る時間で、
    // あとのイベントを待たせない)
    struct Mark {
        int64_t nextFree, lastT;
    };
    Mark mark() const { return {nextFree_, lastT_}; }
    void rewind(const Mark& m) {
        nextFree_ = m.nextFree;
        lastT_ = m.lastT;
    }
    // 音のリングを 0 に戻した (AudioRing::clearStopped()。そこまでに作ったフレームは鳴らない): 基準を次の観測で取り直す
    void restart() { haveBase_ = false; }
    // まだ鳴らしていない予定をすべて捨てた: 速さの配分を取り直す (前の予定に並べない)
    void resetPacing() {
        nextFree_ = 0;
        lastT_ = 0;
    }

    unsigned reanchors() const { return reanchors_; }
    unsigned late() const { return late_; }
    unsigned paced() const { return paced_; } // 速さの配分で後ろにずらした数
    unsigned overrun() const { return overrun_; } // 速さの配分が PACE_MAX_NS を超えて、詰めて出した数

    // フレームの数を ns に直す。一周しないよう、秒と端数に分けて計算する (f * 10^9 は 48kHz で 4 日ほどで 64 ビットを超える)
    int64_t frameNs(uint64_t f) const {
        const uint64_t r = (uint64_t)rate_;
        return (int64_t)(f / r) * 1000000000 + (int64_t)((f % r) * 1000000000ull / r);
    }

private:
    // 前のイベントを送り終える時刻より前にしない。ただし、今 + delay から PACE_MAX_NS より先には積まない (実時間より速く
    // 回したときや、送るより速くバイトが届き続けたときに、予定が際限なく先に延びないように。超えた分は詰めて出す)
    // イベントの順番は変えない (予定は前の予定より前にしない。同じ時刻ならキューに入れた順に出る)
    int64_t pace(int64_t qnow, int64_t t, unsigned bytes) {
        if (t < nextFree_) {
            const int64_t cap = qnow + delayNs_ + PACE_MAX_NS;
            if (nextFree_ > cap) {
                if (t < cap) t = cap;
                overrun_++;
            } else {
                t = nextFree_;
                paced_++;
            }
        }
        if (t < lastT_) t = lastT_;
        lastT_ = t;
        nextFree_ = t + (int64_t)bytes * BYTE_NS;
        return t;
    }

    const int rate_;
    const int64_t delayNs_;
    int64_t base_ = 0;
    bool haveBase_ = false;
    int64_t lastObs_ = 0;
    int64_t nextFree_ = 0;     // 前のイベントを送り終える時刻 (キューの時刻)
    int64_t lastT_ = 0;        // 前の予定
    unsigned reanchors_ = 0, late_ = 0, paced_ = 0, overrun_ = 0;
};

} // namespace host
