// 数値演算プロセッサボード (CZ-6BP1 相当)。MC68881 を 1 個載せた拡張ボード 1 枚。
//
// 68000 にはコプロセッサのインタフェースがないので、ソフトウェアが MC68881 のレジスタを読み書きして命令を実行させる
// (MC68881/MC68882 User's Manual (以下 UM) の 7 章)。計算も手順も yac68k の m68k::Mc68881 がする。このクラスがするのは、
// バイトの読み書きを語の読み書きに直すことと、状態の保存と復元だけ。
// 命令はすぐに終わる (実行時間は数えない)。バスエラーと、スーパーバイザかどうかの判定は Machine がする。
#pragma once
#include <stdint.h>

#ifndef PIX68K_NO_FPU_BOARD
#include "yac68k/mc68881.h"
#endif

namespace x68k {

class StateIO;

class FpuBoard {
public:
    // レジスタの番地。標準の設定での 1 枚目と 2 枚目 (Inside X68000 112 ページの図 8)
    static constexpr uint32_t BASE = 0xe9e000;
    static constexpr uint32_t BASE2 = 0xe9e080;
    static constexpr uint32_t SIZE = 0x20; // 1 枚のレジスタの範囲 (バイト)
    static constexpr int MAX_BOARDS = 2;

#ifndef PIX68K_NO_FPU_BOARD
    // RESET 端子。電源を入れたときと、68000 の RESET 命令で呼ぶ。作った直後も同じ状態 (UM 6.4 の null の状態)
    void reset() { chip_.reset(); }

    // レジスタの読み書き。off はボードの先頭からの位置 (0〜$1F)。語の off は偶数
    uint16_t read16(uint32_t off) { return chip_.read16(off); }
    void write16(uint32_t off, uint16_t v) { chip_.write16(off, v); }
    // MC68881 は、16 ビットのバスで CPU がどちらのバイトを求めているかを見ない (UM 11.2.1)。バイトを読み書きしても、
    // 語を 1 回読み書きしたのと同じだけ手順が進む。68000 は、書くバイトをバスの上位と下位の両方に出す
    // (yac68k の docs/fpu.md の「As a peripheral of a 68000 or 68010」)
    uint8_t read8(uint32_t off) {
        const uint16_t w = chip_.read16(off);
        return (uint8_t)(off & 1 ? w : w >> 8);
    }
    void write8(uint32_t off, uint8_t v) { chip_.write16(off, (uint16_t)(v * 0x0101)); }

    // 状態の保存と復元 (x68k/state.h)。並びは fpu_board.cpp に書いてある
    void state(StateIO& s);

    // 試験用: MC68881 の状態を写す、入れる。入れられない値なら、何も変えずに false
    void chipState(m68k::Mc68881State& s) const { chip_.saveState(s); }
    bool setChipState(const m68k::Mc68881State& s) { return chip_.loadState(s); }

private:
    m68k::Mc68881 chip_;
#endif
};

} // namespace x68k
