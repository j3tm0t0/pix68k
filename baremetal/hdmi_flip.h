// hdmi_mode= (Pi 5) の、フレームバッファ 2 枚の使い分け。どちらに描くか、いつやめるかを決めるだけで、ハードウェアには Hw を通して
// 触る (ホストで試験する。tests/unit/hdmi_flip_test.cpp)。使う側は hdmi_mode.cpp。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
//
// Hw が持つもの (ベアメタル版は hdmi_signal を呼ぶ):
//   int shown()          いま見せている番号。0 か 1。どちらでもなければ -1
//   void show(unsigned)  次のフレームの切れ目から見せるように頼む
//   int stop()           切り替えをやめ、見せるものを 1 枚に決めて、その番号を返す。決まらなければ -1。そのあとの show() は何もしない
//   bool stillOurs()     表示をほかのもの (ファームウェアなど) に変えられていなければ true。どのコアから呼んでもよい。一度 false を
//                        返したら、戻ったように見えても、どのコアにもずっと false。stop() も待つ間に同じものを見て、false なら
//                        もう何も頼まずに -1 を返す
//   void stopLink()      モニターとの途中の通信を片付け、見張りを終える
//   uint64_t nowUs()
#pragma once

#include <stdint.h>

namespace platform {

struct HdmiFlip {
    static constexpr uint32_t kTimeoutUs = 50000; // 切り替えを待つ限度 (いちばん遅い 50Hz で 2.5 フレーム)
    static constexpr unsigned kMaxReplaced = 3;   // 続けて置き換えてよい数

    bool on = false;             // 2 枚を使っている
    bool stuck = false;          // やめたときに、見せるものが決まらなかった。描いても映らないので、使う側は再起動する
    uint32_t buffer[2] = {0, 0}; // 番地 (2 枚の用意ができていなければ 0)
    unsigned front = 0;          // 最後に見せる (見せている) ほう。on が false になったあとは、描き続ける 1 枚
    // ログ用 (写す役のコアが書き、コア 0 が読む): 見せた数、前の切り替えを待った数、待った時間の合計と最大 (us)、切り替わる前に
    // 次の絵で置き換えた数 (HDMI の周期のほうが長いとき)、待っても切り替わらなかった数、同じ絵を 2 回以上出した回数
    uint32_t shown = 0, waited = 0, waitTotalUs = 0, waitMaxUs = 0, replaced = 0, timeouts = 0, repeats = 0;
    uint32_t blockedUs = 0;      // 今のフレームで、前の切り替えを待った時間
    uint64_t lastVblank = 0;     // 最後に見せた絵が出る時刻 (見積もり。us)

    // コア 0 が主ループから毎回呼ぶ (1 枚のときも)
    enum Watch {
        WATCH_OK,   // こちらのもの。モニターとの通信の見張りを進めてよい
        WATCH_LOST, // 変えられたのを見つけた (1 回だけ)。見張りは終えた
        WATCH_GONE, // 変えられたまま。見張りを進めてはいけない
    };
    template <class Hw> Watch watch(Hw& hw) {
        if (hw.stillOurs()) return WATCH_OK;
        if (told_) return WATCH_GONE;
        told_ = true;
        hw.stopLink();
        return WATCH_LOST;
    }

    enum Draw {
        DRAW_OTHER, // もう一方の 1 枚に替わった
        DRAW_SAME,  // 前の頼みを取り消した。前のフレームと同じ 1 枚に描く
        DRAW_ONE,   // 2 枚をやめた。front の 1 枚に、これからずっと直接描く
    };
    // 描く前に、写す役のコアが呼ぶ (on のときだけ)。描くのは buffer[front]。
    // 前の切り替えがまだ終わっていなければ、描く予定のほうがまだ画面に出ているので、
    //   wait (vsync_lock で周期が合っている) なら終わるのを待つ (長くて 1 周期。どの絵も出す)
    //   そうでなければ、前の頼みを取り消して、まだ出ていない絵の上に描く (HDMI の周期のほうが長いと、全部の絵は出せない。待つと
    //   X68000 が遅くなる)。取り消しが続くと、画面が止まったままになるか、切り替えが壊れていても気づかないので、
    //   kMaxReplaced 回続いたら 1 回待つ
    // 待っても終わらないか、表示を変えられていたら、そのフレームから 2 枚をやめる
    template <class Hw> Draw begin(Hw& hw, bool wait) {
        blockedUs = 0;
        if (!hw.stillOurs()) return leave(hw);
        const unsigned back = 1 - front;
        const int now = hw.shown();
        if (now != (int)front) {
            if (!hw.stillOurs()) return leave(hw); // 上で見たあとに変えられた
            if (!wait && now == (int)back && replacedRun_ < kMaxReplaced) { // どちらでもないものが出ていたら、頼まずに待つ
                hw.show(back);
                if (hw.shown() != (int)front) { // 取り消せた
                    replacedRun_++;
                    add(replaced, 1);
                    return DRAW_SAME;
                }
                if (!hw.stillOurs()) return leave(hw); // 切り替わったのでなく、表示を変えられたのかもしれない
                hw.show(front); // 取り消す直前に切り替わっていた
            } else {
                const uint64_t t0 = hw.nowUs();
                uint32_t us = 0;
                bool done;
                while (!(done = hw.shown() == (int)front) && (us = (uint32_t)(hw.nowUs() - t0)) < kTimeoutUs) {}
                blockedUs = us;
                add(waited, 1);
                add(waitTotalUs, us);
                if (us > waitMaxUs) __atomic_store_n(&waitMaxUs, us, __ATOMIC_RELAXED);
                if (!done) {
                    add(timeouts, 1);
                    return leave(hw);
                }
            }
        }
        replacedRun_ = 0;
        front = back;
        return DRAW_OTHER;
    }

    // 描き終えたら呼ぶ: 次のフレームから見せるように頼む。描いている間に表示を変えられていたら、何も頼まずに false
    template <class Hw> bool end(Hw& hw) {
        if (!hw.stillOurs()) return false;
        hw.show(front);
        add(shown, 1);
        return true;
    }

private:
    // 2 枚をやめる (再起動まで戻さない)。見せているほうを、描き続ける 1 枚にする
    template <class Hw> Draw leave(Hw& hw) {
        if (hw.stillOurs()) { // 変えられていたら、何も頼まない
            const int n = hw.stop();
            front = n == 1 ? 1 : 0;
            // 待っている間に変えられたのなら立てない (ほかのときに変えられたのと同じ。再起動しない)
            if (n < 0 && hw.stillOurs()) __atomic_store_n(&stuck, true, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&on, false, __ATOMIC_RELEASE);
        return DRAW_ONE;
    }
    static void add(uint32_t& v, uint32_t n) { __atomic_store_n(&v, v + n, __ATOMIC_RELAXED); }

    bool told_ = false;         // watch() が WATCH_LOST を返した
    unsigned replacedRun_ = 0;  // 続けて置き換えた数
};

} // namespace platform
