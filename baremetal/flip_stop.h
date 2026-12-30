// 2 枚のフレームバッファの切り替えをやめて、見せるほうを 1 枚に決める手順 (hdmi_signal.cpp の StopFlip() と SetupFlip())。
// ハードウェアには触らない (Hw を通す。ホストで試験する)。ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
//
// 頼んだものが効くのは、絵の最後の行を読み終えたところ (hdmi_signal.cpp の観測 A、B)。頼みを書くのと同時に前の頼みが効くことが
// あるので、頼んだすぐあとの値は信じず、フレームの切れ目を 1 つ越えてから見る
#pragma once

#include <stdint.h>

namespace platform {

// Hw に要るもの:
//   void request(int n)  n 番を見せるように頼む (書き終わってから戻る)
//   int shown()          いま見せている番号。0 でも 1 でもなければ -1
//   bool active()        絵の行を出している間は true
//   uint64_t nowUs()     増え続ける時刻
//   bool ours()          表示が、ほかのものに変えられていない
//
// 0 番に戻すように頼み、見せるものが決まったら、その番号 (0 か 1) を返す。そのあとは、頼みを出さなければ、その番号から変わらない。
// 決まらなければ -1。長くて 50ms ほど。
// 頼む前と待つ間は、ほかのものに変えられていないかを見続ける。変えられていたら、そのあとは何も頼まずに -1
template <typename Hw> int stopFlip(Hw& hw) {
    // 48Hz より遅い信号は出さないので、42ms あれば切れ目を必ず 1 つ越え、そのあと落ち着くまで見られる
    constexpr uint32_t kLimitUs = 45000;
    constexpr uint32_t kSettleUs = 200; // 切れ目を見てから、効くのを待つ長さ。自分で決めた
    const auto pause = [&hw](uint32_t us) { // 変えられたら、すぐ false
        const uint64_t t0 = hw.nowUs();
        while (hw.nowUs() - t0 < us)
            if (!hw.ours()) return false;
        return hw.ours();
    };
    if (!hw.ours()) return -1;
    const uint64_t start = hw.nowUs();
    hw.request(0);
    bool was = hw.active(), passed = false;
    while (hw.nowUs() - start < kLimitUs) {
        if (!hw.ours()) return -1;
        const bool a = hw.active();
        if (was && !a) { // 絵の終わり
            if (!pause(kSettleUs)) return -1;
            passed = true;
            if (hw.shown() == 0) return 0;
        }
        was = a;
    }
    if (!passed) return -1; // 信号が止まっている。動き出すと何が効くか分からない
    // 切れ目を越えても 0 番にならない: 切り替えが効いていない。1 番のままなら、あとから 0 番に変わらないように 1 番を頼み直す
    const int n = hw.shown();
    if (n != 1) return n; // 待つのをやめるのと同時に 0 番が効いたか、ほかのものを見せている (-1)
    if (!hw.ours()) return -1;
    hw.request(1);
    if (!pause(kSettleUs)) return -1;
    if (hw.shown() == 1) return 1;
    // 頼み直すのと同時に、前の頼みが効いた: 0 番に決める。次の切れ目までは、まだ 1 フレーム近くある
    if (hw.shown() != 0) return -1;
    if (!hw.ours()) return -1;
    hw.request(0);
    if (!pause(kSettleUs)) return -1;
    return hw.shown() == 0 ? 0 : -1;
}

} // namespace platform
