// ファームウェアへの問い合わせを、上限つきで待つ手順 (hdmi_signal.cpp がピクセルクロックを測ってもらうとき)。
// Circle の CBcmPropertyTags は、答えが来るまで上限なしで待つ。信号を止めている間に使うと、答えが来ないときに画面が消えたまま止まる。
// ハードウェアには触らない (Hw を通す。ホストで試験する)。ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
//
// 待つのをやめたあとで、答えが遅れて来ることがある。ファームウェアはそのとき問い合わせのバッファに書くので、
//   - バッファは自分だけのもので、解放しない (Circle のバッファとは別の番地)
//   - 前の答えが来るまで、バッファに触らず、次の問い合わせも出さない
//   - 遅れて来た答えは settle() で受け取っておく。受け取れないまま Circle が次の問い合わせをすると、番地が違うのでその 1 回は失敗になる
// Circle の排他 (CBcmMailBox の中) には入らないので、ほかのコアを動かす前にだけ使う
#pragma once

#include <stdint.h>

namespace platform {

// Hw に要るもの:
//   bool empty() / uint32_t read()        答えの口に何もないか / 1 つ取り出す
//   bool full() / void send()             送る口がいっぱいか / 問い合わせを書いて送る
//   bool ours(uint32_t v)                 取り出したものが、この問い合わせの答えか
//   uint64_t nowUs()                      増え続ける時刻
template <typename Hw> class FirmwareQuery {
public:
    // 送って、答えを待つ。答えが来たら true (中身はまだ見ていない)。limitUs を過ぎたか、前の答えがまだなら false
    bool ask(Hw& hw, uint32_t limitUs) {
        const uint64_t t0 = hw.nowUs();
        if (pending_ && !receive(hw, t0, 0)) return false;
        while (!hw.empty()) { // 前に残ったもの。ほかに待っている人はいない
            if (hw.nowUs() - t0 > limitUs) return false;
            hw.read();
        }
        while (hw.full())
            if (hw.nowUs() - t0 > limitUs) return false;
        pending_ = true;
        hw.send();
        return receive(hw, t0, limitUs);
    }
    // 待つのをやめた問い合わせの答えを、limitUs まで待って受け取る。残っていなければ true
    bool settle(Hw& hw, uint32_t limitUs) { return !pending_ || receive(hw, hw.nowUs(), limitUs); }
    bool pending() const { return pending_; }

private:
    bool receive(Hw& hw, uint64_t t0, uint32_t limitUs) {
        for (;;) {
            const bool late = hw.nowUs() - t0 > limitUs; // 過ぎていても、もう来ている分は 1 つ見る
            if (!hw.empty() && hw.ours(hw.read())) {
                pending_ = false;
                return true;
            }
            if (late) return false;
        }
    }
    bool pending_ = false;
};

} // namespace platform
