// 同じ順に読む大きなバッファの番地を離す (#713)。
//
// 2 つのバッファを頭から同じ速さで読み比べるとき (前の画面と 1 行ずつ比べるときなど)、番地の差によって時間が変わる。
// 実機で測った、時間が増える差 (余りは番地の差を割ったもの):
//
//   Pi 2、Pi 3B+  64KB で割った余りが 0 と、その前後 4KB (768x512 を比べるだけの測定で、3B+ は 2.1ms が 3.9ms、
//                 2 は 9.0ms が 10.7ms。2 は、文字が流れる画面では差が出なかった)
//   Pi 4          32KB で割った余りが 0 の近く (同じ測定で 1.04ms が 1.36ms)
//   Pi 5          4KB で割った余りが 0 の近く (文字が流れる画面で、比べて写しを直す時間の平均が、余り 0x3800 と 0x5800 で
//                 0.77ms、0x4800 で 0.89ms、0x4000 で 1.53ms)
//
// ヒープの番地は、関係のない確保が増えただけでも変わる。そこで、後から取るバッファを 32KB 多く確保し、先にあるバッファの
// どれとも、上のどれにも当たらない位置から使う。写すだけ (memcpy) なら、番地の差ではほとんど変わらない。
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace platform {

static constexpr size_t BUFFER_SPREAD = 32 * 1024;    // 余りを見る周期。確保のときに足す大きさでもある (バイト)
static constexpr size_t BUFFER_SPREAD_FINE = 4 * 1024; // 細かいほうの周期 (Pi 5)
static constexpr size_t BUFFER_SPREAD_MIN = 8 * 1024;  // 32KB の倍数からは、できればこれ以上離す

// 番地の差 a - b を BUFFER_SPREAD で割った余り
inline size_t bufferOffset(uintptr_t a, uintptr_t b) { return (a - b) & (BUFFER_SPREAD - 1); }

// 余り off が period (2 のべき乗) の倍数からどれだけ離れているか (0 から period / 2。32KB なら、0x7F80 は 0x80)
inline size_t bufferGap(size_t off, size_t period = BUFFER_SPREAD) {
    off &= period - 1;
    return off < period - off ? off : period - off;
}

// 番地 block から (使う大きさ + BUFFER_SPREAD) バイトを確保したとき、先頭を何バイトずらして使えばよいか
// (0 から BUFFER_SPREAD - 64 までの 64 の倍数。block のそろえ方は変わらない)。others の n 個のどれに対しても、
//   1. 32KB の倍数から BUFFER_SPREAD_MIN 以上離れる中で、4KB の倍数から最も離れるもの
//   2. 同じなら (1 に合うものがないときも)、32KB の倍数から最も離れるもの
//   3. それも同じなら、others[0] からの余りが小さいもの (block の番地で結果が変わらないように)
// を選ぶ。others が 1 つなら、余りはいつも 0x3800 になる
inline size_t spreadShift(uintptr_t block, const uintptr_t* others, int n) {
    if (n <= 0) return 0;
    size_t best = 0, bestFine = 0, bestGap = 0, bestOff = BUFFER_SPREAD;
    for (size_t shift = 0; shift < BUFFER_SPREAD; shift += 64) {
        size_t gap = BUFFER_SPREAD, fine = BUFFER_SPREAD;
        for (int i = 0; i < n; i++) {
            const size_t off = bufferOffset(block + shift, others[i]);
            const size_t g = bufferGap(off), f = bufferGap(off, BUFFER_SPREAD_FINE);
            if (g < gap) gap = g;
            if (f < fine) fine = f;
        }
        if (gap < BUFFER_SPREAD_MIN) fine = 0;
        const size_t off = bufferOffset(block + shift, others[0]);
        if (fine != bestFine ? fine > bestFine : gap != bestGap ? gap > bestGap : off < bestOff) {
            best = shift;
            bestFine = fine;
            bestGap = gap;
            bestOff = off;
        }
    }
    return best;
}

} // namespace platform
