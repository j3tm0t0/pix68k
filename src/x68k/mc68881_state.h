// ステートの中の MC68881 / MC68882 の並び。数値演算プロセッサボード (fpu_board.cpp) と、X68030 の 68882 (yac_cpu32_state.cpp) で使う
#pragma once

#include "x68k/state.h"
#include "yac68k/mc68881.h"

namespace x68k {

static_assert(m68k::Mc68881State::VERSION == 1, "Mc68881State のメンバが変わった。transferChip() と state.h の版を直すこと");

inline void transferNumber(StateIO& s, m68k::FpuExtended& x) {
    s.loc(x.signExp);
    s.loc(x.mant);
}

// メンバを 1 つずつ、mc68881.h と fpu_state.h で宣言されている順に読み書きする (yac68k の docs/compatibility.md の
// 「Storing a state」)。203 バイトのうち、タグを除いた 199 バイト
inline void transferChip(StateIO& s, m68k::Mc68881State& c) {
    s.loc(c.version);
    s.loc(c.fpu.version);
    for (m68k::FpuExtended& x : c.fpu.fp) transferNumber(s, x);
    s.loc(c.fpu.fpcr);
    s.loc(c.fpu.fpsr);
    s.loc(c.fpu.fpiar);
    transferNumber(s, c.fpu.exceptional);
    s.loc(c.fpu.pending);
    s.loc(c.fpu.used);
    uint8_t model = (uint8_t)c.model;
    s.loc(model);
    c.model = (m68k::FpuModel)model;
    s.loc(c.phase);
    s.loc(c.longs);
    s.loc(c.registers);
    s.loc(c.vector);
    s.loc(c.address);
    s.loc(c.word);
    s.loc(c.primitive);
    s.loc(c.restore);
    s.loc(c.dn);
    for (uint32_t& v : c.data) s.loc(v);
    s.loc(c.fpsr);
    s.loc(c.frameLongs);
    for (uint32_t& v : c.frame) s.loc(v);
    s.loc(c.clocks);
    s.loc(c.waitClocks);
    s.loc(c.written);
    s.loc(c.moved);
}

} // namespace x68k
