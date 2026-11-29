// 最高速モード: CPU (68000 / 68030 / 68060) の命令の速さ (Machine::setCpuSpeed) を、ホストが実時間に間に合う範囲で一番速くする。
// 周辺機器と画面の時間は実時間のまま (フレームは飛ばさない)。CPU のクロックだけを上げたのと同じになる。
//
// 使い方: 1 フレームごとに、X68000 の時間 (emuUs) と、それを作るのにかかったホストの時間 (busyUs、実時間に合わせて
// 待った時間は含めない) を update() に渡す。0.25 秒分たまるごとに、使った時間が X68000 の時間の TARGET_PERCENT % に
// なるよう速さを変える。上げるのは 1 回に 3/2 倍まで。下げる幅に下限はない (#430 の前は 1/2 倍までだった)。
// ホスト版とベアメタル版で同じものを使う。
//
// 実時間に間に合っていないとき (X68000 の時間が 0.25 秒分たまる前に、使った時間が 0.25 秒に届いたとき) は、
// 0.25 秒分たまるのを待たずに、その場で速さを下げる (#430)。
// CPU が STOP で待っている間は負荷が軽いので、速さは上限 (Machine::SPEED_MAX) まで上がる。そこへ重い処理が
// 始まると、1 フレームに何百ミリ秒もかかる (Pi 5 の 060turbo 50MHz で si.r を動かすと、速さ 6400 で 1 フレーム 1.48 秒)。
// X68000 の時間で 0.25 秒分 (14 フレーム) を待ち、1 回に 1/2 倍ずつ下げていると、落ち着くまでに実時間で 15 秒ほど
// かかり、その間 X68000 はほとんど止まって見える。使った時間はほぼ CPU の分なので、速さを「X68000 の時間 / 使った時間」
// 倍にすれば、1 回でおよそ釣り合う速さになる (周辺機器と画面の分は速さを下げても減らないので、1 回では少し上に残り、
// 次の回でさらに近づく。重い処理がすぐ終わったときは下がりすぎになるが、そのあと 0.25 秒ごとに 3/2 倍までの幅で戻る)。
// 使った時間には CPU 以外の分 (ベアメタル版のディスクの読み書きやほかのコアを待つ時間、ホスト版の画面の表示) も入るので、
// それが 1 回だけ 0.25 秒を超えたときも、速さは下限まで下がる (上限の 6400 に戻るまで 3 秒ほど)
#pragma once

#include <stdint.h>

#include "x68k/machine.h"

namespace x68k {

class MaxSpeed {
public:
    static constexpr int TARGET_PERCENT = 85;
    static constexpr uint64_t WINDOW_US = 250000;

    void update(Machine& m, uint64_t emuUs, uint64_t busyUs) {
        emuUs_ += emuUs;
        busyUs_ += busyUs;
        // X68000 の時間が 0.25 秒分たまるか、その前に使った時間が 0.25 秒に届いた (間に合っていない) ら決め直す
        if (emuUs_ < WINDOW_US && busyUs_ < WINDOW_US) return;
        const int cur = m.cpuSpeed();
        // 速さを cur から next に変えると、CPU の分の時間はおよそ cur / next 倍になる。周辺機器の分は変わらないが、
        // 何度か繰り返すうちに TARGET_PERCENT % に近づく
        uint64_t next = busyUs_ ? (uint64_t)cur * emuUs_ * TARGET_PERCENT / (busyUs_ * 100) : (uint64_t)cur * 3 / 2;
        if (next > (uint64_t)cur * 3 / 2) next = (uint64_t)cur * 3 / 2;
        m.setCpuSpeed((int)(next > 0x7fffffff ? 0x7fffffff : next));
        emuUs_ = busyUs_ = 0;
    }

private:
    uint64_t emuUs_ = 0, busyUs_ = 0;
};

} // namespace x68k
