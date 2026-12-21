// ARM の汎用タイマのカウンタ (CNTPCT) の値を、us (Circle の CTimer::GetClockTicks64() の単位) に直す (#571)。
// tools/build_baremetal.sh が Circle の写しに pix68k_counter_ticks.h の名前で写し、tools/circle_timer_patch.sh で書き換えた
// lib/timer.cpp の GetClockTicks() と GetClockTicks64() (AArch64) が使う。
//
// Circle は count * 1000000 / hz を 64 ビットのまま計算していた。掛け算は count が 2^64 / 10^6 (約 1.84e13) に達すると
// あふれ、返す時刻が約 0 に戻る。CNTFRQ が 54MHz の Pi 4 / Pi 400 / Pi 5 では起動から約 94.9 時間、19.2MHz の Pi 3 では
// 約 267 時間でそうなる。ここでは count を hz で割った商と余りに分け、余りにだけ掛ける。余りは hz より小さいので、
// hz * tickHz が 2^64 未満ならあふれない (54MHz と 1MHz で約 5.4e13)。結果は 128 ビットで計算した floor(count * tickHz / hz) と
// 同じで、あふれる前の値は Circle の元の式と 1 つも変わらない。
// このファイルは Circle の写しにも置くので、#pragma once では二重の取り込みを防げない
#ifndef PIX68K_COUNTER_TICKS_H
#define PIX68K_COUNTER_TICKS_H

#include <stdint.h>

namespace platform {

// hz は 0 でないこと
inline uint64_t counterToTicks(uint64_t count, uint64_t hz, uint64_t tickHz) {
    return count / hz * tickHz + count % hz * tickHz / hz;
}

// 試験用のビルドだけ (PIX68K_TICK_WRAP_TEST=<秒>): カウンタに足す値。Circle の元の式が、カウンタが動き始めてから
// wrapSeconds 秒であふれるようにする (実機で 95 時間待たずに、あふれる時刻をまたいで確かめるため)
inline uint64_t tickWrapTestOffset(uint64_t hz, uint64_t wrapSeconds) {
    const uint64_t wrapCount = UINT64_MAX / 1000000 + 1; // count * 10^6 が 2^64 以上になる最小の count
    return wrapCount - wrapSeconds * hz;
}

} // namespace platform

#endif
