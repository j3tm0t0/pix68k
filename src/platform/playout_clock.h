// 音のリングバッファに書いたフレームが、いつ音の出力の線に出るか (#649)。外の音源に送る MIDI を、X68000 の音 (FM、ADPCM) に
// 合わせるのに使う (platform/uart_midi.h)。
//
// 音は、作ってから出力に出るまでに、リングバッファとデバイスのバッファにたまっている分だけ遅れる (HDMI で 40〜50ms、USB DAC で
// 35ms ほど)。Pi の中の音源 (SoundFont、MT-32、SC-55) の音は同じリングに入るので一緒に遅れるが、外の音源に送る MIDI のバイトは、
// すぐに送ると音より先に鳴る。また、X68000 の 1 フレームの間のバイトはまとまって処理されるので、決まった時間だけ遅らせても
// 1 フレームほどずれる。そこで、バイトを受けたときの「書いたフレームの番号」から、同じ所の音が出る時刻を求める。
//
// update() は 1 つのコア (ベアメタル版はコア 0 の主ループ) から、dueUs() はどのコアから呼んでもよい (待たない)。
#pragma once

#include <stdint.h>

namespace platform {

class PlayoutClock {
public:
    static constexpr uint32_t RATE = 48000;
    static constexpr int64_t SNAP_US = 10000; // これより大きくずれたら、ならさずに合わせ直す

    // 次に取り出されるフレームの番号 next (書いた数 - たまっている数) が、now (us) から queued フレームあとに線に出る。
    // next は、取り出さずに捨てた分も進む (出力が止まったあとに、たまった音の余りを捨てたとき)。
    // steady: 音が流れている (false なら、出し始める前や足りなくなったあとで、ならさずに合わせる)
    void update(uint64_t now, uint32_t next, uint32_t queued, bool steady) {
        const int64_t measured = (int64_t)(now * 256 + (uint64_t)queued * 256000000 / RATE);
        int64_t at = measured;
        bool cut = steady_; // 音がここで途切れた (next より前は、もう取り出されていて、途切れる前の時刻に出る)
        if (steady && steady_) {
            const int64_t predicted = at_ + frames(next, index_);
            const int64_t err = measured - predicted;
            if (err < SNAP_US * 256 && err > -SNAP_US * 256) {
                at = predicted + err / 32;
                cut = false;
            }
        }
        steady_ = steady;
        // 書いている間は番号を奇数にする
        const uint32_t s = seq_;
        __atomic_store_n(&seq_, s + 1, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        if (cut) {
            Cut& c = cuts_[cutHead_ % CUTS];
            __atomic_store_n(&c.index, next, __ATOMIC_RELAXED);
            __atomic_store_n(&c.at, at_ + frames(next, index_), __ATOMIC_RELAXED);
            __atomic_store_n(&cutHead_, cutHead_ + 1, __ATOMIC_RELAXED);
            if (cutCount_ < CUTS) __atomic_store_n(&cutCount_, cutCount_ + 1, __ATOMIC_RELAXED);
        } else if (cutCount_ != 0 && next - cuts_[(cutHead_ - cutCount_) % CUTS].index > KEEP) {
            __atomic_store_n(&cutCount_, cutCount_ - 1, __ATOMIC_RELAXED); // これより前のフレームを聞かれることは、もうない
        }
        __atomic_store_n(&index_, next, __ATOMIC_RELAXED);
        __atomic_store_n(&at_, at, __ATOMIC_RELAXED);
        // フレームは番号の順に出るので、途切れの前の時刻は、そのすぐあとの時刻より遅くならない。たまった音を捨てて時刻が早まると
        // 逆になるので、新しい途切れから順に、すぐあとの区間の時刻まで早める (送るほうは先に入れたものから出すので、逆のままだと、
        // 先頭が待つ間、過ぎた時刻のものまで待たされる)。1 つ合っていれば、それより古い所は前に合わせてある
        uint32_t base = next;
        for (uint32_t k = 1; k <= cutCount_; k++) {
            Cut& c = cuts_[(cutHead_ - k) % CUTS];
            const int64_t after = at + frames(c.index, base);
            if (c.at <= after) break;
            __atomic_store_n(&c.at, after, __ATOMIC_RELAXED);
            base = c.index;
            at = after;
        }
        // 0 は「まだ書いていない」なので、一周したときは飛ばす (1ms ごとに書いて 25 日ほど)
        __atomic_store_n(&seq_, s + 2 != 0 ? s + 2 : 2, __ATOMIC_RELEASE);
    }

    // フレーム index が線に出る時刻 (us) を due に入れる。まだ分からなければ false
    bool dueUs(uint32_t index, uint64_t& due) const {
        for (int i = 0; i < 100; i++) {
            const uint32_t s = __atomic_load_n(&seq_, __ATOMIC_ACQUIRE);
            if (s == 0) return false;
            uint32_t base = __atomic_load_n(&index_, __ATOMIC_RELAXED);
            int64_t at = __atomic_load_n(&at_, __ATOMIC_RELAXED);
            // このフレームのあとで音が途切れていれば、そのうち初めの途切れの前の時刻を使う
            const uint32_t head = __atomic_load_n(&cutHead_, __ATOMIC_RELAXED);
            for (uint32_t k = __atomic_load_n(&cutCount_, __ATOMIC_RELAXED); k != 0; k--) { // 古い順
                const Cut& c = cuts_[(head - k) % CUTS];
                const uint32_t cutIndex = __atomic_load_n(&c.index, __ATOMIC_RELAXED);
                if ((int32_t)(index - cutIndex) >= 0) continue;
                base = cutIndex;
                at = __atomic_load_n(&c.at, __ATOMIC_RELAXED);
                break;
            }
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if ((s & 1) != 0 || s != __atomic_load_n(&seq_, __ATOMIC_RELAXED)) continue;
            const int64_t t = at + frames(index, base);
            due = t > 0 ? (uint64_t)t / 256 : 0;
            return true;
        }
        return false;
    }

    // 書いたフレームの数 (音を作るコアから呼ぶ。32 ビットで一周する)
    virtual uint32_t written() const = 0;

protected:
    ~PlayoutClock() = default;
    void setSeqForTest(uint32_t s) { seq_ = s; } // 試験用: 長く動かしたあとを真似る (偶数)

private:
    // a から b を引いたフレームの数の時間 (1/256 us)
    static int64_t frames(uint32_t a, uint32_t b) { return (int64_t)(int32_t)(a - b) * 256000000 / (int64_t)RATE; }

    uint32_t seq_ = 0; // 0 は、まだ 1 度も書いていない
    uint32_t index_ = 0;
    int64_t at_ = 0; // index_ が線に出る時刻 (1/256 us)
    // 音が途切れた所のフレームの番号と、途切れなければそれが出ていた時刻 (すぐあとの時刻のほうが
    // 早ければ、その時刻。新しいほうから cutCount_ 個)。送る時刻を待っている
    // 間に何度も途切れても、それぞれのフレームに、出たときの時刻を使う。CUTS 回より多く途切れたら、いちばん古いものから忘れ、
    // それより前のフレームは、残っている中で最も古い途切れの時刻から数える (ずれるだけで、順番は変わらない)
    static constexpr uint32_t CUTS = 32;            // 2 のべき乗
    static constexpr uint32_t KEEP = 2 * RATE;      // 送るのを待つ時間の上限 (UartMidi::MAX_HOLD_US) と同じ
    struct Cut {
        uint32_t index;
        int64_t at;
    } cuts_[CUTS] = {};
    uint32_t cutHead_ = 0, cutCount_ = 0; // cutHead_ は途切れた回数 (次に書く位置)
    bool steady_ = false; // update() だけが使う
};

} // namespace platform
