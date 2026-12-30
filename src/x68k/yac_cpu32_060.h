// yac68k の 68060 (060turbo) のときだけ使う部分。YacCpu32 が、68060 を選んだときにヒープに確保する
#pragma once

#include "x68k/yac_cpu32.h"
#include "yac68k/m68060.h"
#include "yac68k/m68060_fpu.h"

namespace x68k {

struct YacCpu32::Part060 {
    // クラスを 64KB ごとに分ける 16MB の数: 本体のアドレス空間と、ローカルメモリの範囲 ($10000000-$1FFFFFFF)
    static constexpr int DETAIL = 1 + 16;
    m68k::M68060Unit unit;
    m68k::M68060Fpu fpu;
    alignas(void*) unsigned char ext[m68k::Cpu::extensionSize(DETAIL)];
    uint8_t* blocks = nullptr; // 読み終えた命令を置くメモリ (M68060Unit::setBlockMemory())
    uint8_t* local = nullptr;  // ローカルメモリ
    uint32_t localSize = 0;
    m68k::Cache060State peek; // peekCache() が使う写し (21KB あるので、スタックには置かない)
    uint64_t busWait = 0;      // 本体のバスの読み書き 1 回に足す時間 (1/SUB サイクル単位)
    ~Part060() { delete[] blocks; }
};

} // namespace x68k
