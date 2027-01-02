// USB キーボードのレポートが抜けたときの回復 (#797)。ふつうのキーボードは変わったときだけレポートを送るので、キーを離した
// レポートが抜けると、次に何かを押すまで押したままになる。抜けたか、抜けたかもしれないときだけ、いまの状態を GET_REPORT で読む。
// - 抜けた (lost): DATA0 / DATA1 の順番が食い違った (次に届いたレポートも捨てられている) か、しばらく答えなかった。次のレポートが
//   受け取れていなければ、必ず読む。読めなければ、全部のキーを離したことにする
// - 抜けたかもしれない (suspect): ハブに取りに行った結果が、時間内に得られなかった。次のレポートが届けば、それが今の状態なので
//   読まない (lost も同じ)。読めなくても、キーは離さない
// キーを押していても GET_REPORT にいつも 0 を返すキーボードがあるかもしれない。suspect で読んだ答えを使うのは、そのキーボードの
// 答えが本当だと分かってから (TRUSTED) にして、押し続けている最中に誤って離さないようにする。キーを押していて、抜けた疑いが
// ないときに 1 回読み、最後に届いたレポートと同じなら TRUSTED、違えば 1 秒待ち、その間にレポートも疑いもなければ UNUSABLE
// (以後は読まない)。違ってもすぐに決めないのは、ちょうど離したところで、そのレポートがこれから届くのかもしれないため。
// 読むのは 1 秒に 1 回まで。何も押していない間の suspect では 10 秒に 1 回まで (抜けた疑いが続く機器で、読み続けないように)。
// 読めないキーボードは、答えを待つ間コア 0 の主ループが止まるので、しばらく休む。TRUSTED なら 3 回続けて、そうでなければ 1 回で
// 休む。休むのは 60 秒で、そのあとも読めなければ倍にしていく (最大 960 秒)。内蔵のキーボードはつなぎ直せないので、やめてはしまわない
#pragma once

#include <stdint.h>

namespace platform {

class KeyReread {
public:
    enum Action { NONE, READ, RELEASE };   // RELEASE: 全部のキーを離したことにする
    enum Result { IGNORE, APPLY, LET_GO }; // APPLY: 読んだ状態を使う。LET_GO: 全部のキーを離したことにする
    enum Trust { UNKNOWN, TRUSTED, UNUSABLE };
    static constexpr unsigned IDLE = 10;                         // 秒
    static constexpr unsigned REST_MIN = 60, REST_MAX = 960; // 秒

    // つないだとき。数はその装置の、これまでの合計。probe なら、次の update() で 1 回読む (試験用)
    void reset(unsigned lost = 0, unsigned suspect = 0, bool probe = false) {
        *this = KeyReread();
        lostSeen_ = lost;
        suspectSeen_ = suspect;
        probe_ = probe;
    }
    // reports は届いたレポートの数。held は、そのキーボードで押しているキーがあるか。ticks と second は同じ単位
    Action update(unsigned lost, unsigned suspect, unsigned reports, bool held, uint64_t ticks, uint64_t second) {
        const bool doubt = lost != lostSeen_ || suspect != suspectSeen_;
        if (reports != reportsSeen_) {
            mismatch_ = false;
            // 前から待たせていた疑いは、このレポートより古い。今回増えた疑いは、どちらが先か分からないので、下で改めて付ける
            dirty_ = suspectPending_ = lostPending_ = false;
        }
        if (lost != lostSeen_) lostPending_ = true;
        if (suspect != suspectSeen_) suspectPending_ = true;
        if (doubt) {
            dirty_ = true;
            mismatch_ = false;
        }
        lostSeen_ = lost;
        suspectSeen_ = suspect;
        reportsSeen_ = reports;
        if (resting_ && ticks - last_ >= (uint64_t)rest_ * second) {
            resting_ = false;
            failures_ = 0;
            if (rest_ < REST_MAX) rest_ *= 2; // 読めたら REST_MIN に戻す
        }
        if (trust_ == UNUSABLE || resting_) {
            const bool release = lostPending_;
            lostPending_ = suspectPending_ = probe_ = false;
            return release ? RELEASE : NONE;
        }
        // 押したレポートが抜けたかもしれないとき (held でない) も、答えが本当だと分かっていれば読む
        if (!held && trust_ != TRUSTED) suspectPending_ = false;
        const bool check = held && !dirty_ && trust_ == UNKNOWN;
        if (!held) mismatch_ = false;
        if (!lostPending_ && !suspectPending_ && !probe_ && !check) return NONE;
        const bool idle = !held && !lostPending_ && !probe_;
        if (read_ && ticks - last_ < (idle ? IDLE : 1) * second) return NONE; // 覚えておいて、あとで読む
        if (check && mismatch_) { // 押したままなのに、1 秒前の答えが違っていた
            trust_ = UNUSABLE;
            probe_ = false;
            return NONE;
        }
        read_ = true;
        last_ = ticks;
        reading_ = lostPending_ ? LOST : suspectPending_ ? SUSPECT : check ? CHECK : PROBE;
        lostPending_ = suspectPending_ = probe_ = false;
        return READ;
    }
    // READ の結果。ok は読めたか。same は、キーを押していて、読んだ状態が最後に届いたレポートと同じか。
    // unchanged は、読んでいる間にレポートが届かなかったか
    Result done(bool ok, bool same, bool unchanged) {
        if (!ok) {
            if (++failures_ >= (trust_ == TRUSTED ? 3 : 1)) resting_ = true;
            return reading_ == LOST ? LET_GO : IGNORE;
        }
        failures_ = 0;
        rest_ = REST_MIN;
        if (!unchanged) return IGNORE; // 届いたレポートのほうが新しいかもしれない
        if (same && trust_ == UNKNOWN) trust_ = TRUSTED;
        if (reading_ == CHECK) mismatch_ = !same;
        if (reading_ == LOST || (reading_ == SUSPECT && trust_ == TRUSTED)) return APPLY;
        return IGNORE;
    }
    Trust trust() const { return trust_; }
    unsigned resting() const { return resting_ ? rest_ : 0; } // 休む秒数 (休んでいなければ 0)

private:
    enum Reason : uint8_t { PROBE, CHECK, SUSPECT, LOST };
    unsigned lostSeen_ = 0, suspectSeen_ = 0, reportsSeen_ = 0, failures_ = 0, rest_ = REST_MIN;
    bool lostPending_ = false, suspectPending_ = false, probe_ = false;
    bool dirty_ = false;    // 最後のレポートのあとに、抜けた疑いがある
    bool mismatch_ = false; // CHECK で読んだ答えが、最後のレポートと違った
    bool read_ = false, resting_ = false;
    Trust trust_ = UNKNOWN;
    Reason reading_ = PROBE;
    uint64_t last_ = 0;
};

// 読んだ状態 (ブートプロトコルの 8 バイト) が、最後に届いたレポートと同じか。キーの並びは見ない。何も押していなければ false
inline bool sameHeldKeys(const uint8_t got[8], uint8_t mods, const uint8_t keys[6]) {
    if (got[0] != mods) return false;
    bool any = mods != 0;
    for (int i = 0; i < 6; i++) {
        bool a = keys[i] == 0, b = got[2 + i] == 0;
        any |= keys[i] != 0;
        for (int j = 0; j < 6; j++) {
            a |= got[2 + j] == keys[i];
            b |= keys[j] == got[2 + i];
        }
        if (!a || !b) return false;
    }
    return any;
}

} // namespace platform
