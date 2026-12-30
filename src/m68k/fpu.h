// FPU の命令の層 (#627 で資料から書き直したもの)。
//
// F ラインの命令 (コプロセッサ ID 1) を Cpu020 の上で実行する。68030 につないだ 68882 と、68060 の内蔵 FPU の両方を
// 受け持つ。数の計算、条件、オペランドの形の変換は FpuCore (m68k/fpu_core.h) にある。
//
// 根拠の資料と略号:
//   881UM = MC68881/MC68882 User's Manual (4.7 命令の符号、5.2.2 と 6.4 FSAVE / FRESTORE、6.1 / 6.2 例外、8 章 時間)
//   030UM = MC68030 User's Manual (10 章 コプロセッサのつなぎ方、図 10-41 / 10-43 の例外のフレーム)
//   060UM = MC68060 User's Manual (6 章 FPU、8.2.4 未実装の命令、8.4 例外のフレーム、10.15 時間)
//   PRM   = M68000 Family Programmer's Reference Manual (5 章 各命令)
//
// 作りの要点 (詳しくは fpu.cpp の先頭):
// - 68882 の並行動作はしない。演算で許可された例外が立ったら「保留」にし、次の FPU の命令の始めに知らせる
//   (881UM 6.1 の各例外の Trap Enabled Results、6.4.2.2 の EXC PEND)
// - 68060 は 060UM 6.7 の NULL / IDLE / EXCP の 3 つの状態で持つ
// - メモリを全部読んでから状態を変える。バスエラーやページフォルトで命令をやり直しても同じ結果になる
#pragma once

#include <stdint.h>

#include "m68k/fpu_core.h"

namespace x68k {
class StateIO;
struct PrevFpuAccess;
}

namespace m68k {

class Cpu020;

class Fpu : public FpuCore {
public:
    explicit Fpu(Cpu020* cpu);

    // CPU のリセット (881UM 6.4.2.1 の NULL の状態、2.1〜2.4、060UM 6.7)。
    void reset();
    // 68030 で、FPU の命令の途中のバスエラー / ページフォルト。状態はメモリを全部読み書きしてから変えるので、
    // 戻すものはない。
    void undoFault() {}
    // ステート (定義は src/x68k/state.cpp)。
    void state(x68k::StateIO& s);

    // F ラインの命令 (コプロセッサ ID 1) を実行する。Cpu020::opFpu から呼ぶ。
    void execute(uint16_t op);
    // FPU をつないでいない 68030 (030UM 10.5.2.2、881UM 6.2.6)。
    void lineFTrap();

    // 68882: 例外を保留している (881UM 6.4.2.2 の BIU フラグの bit27 が 0)。次の FPU の命令の始めに知らせる。
    bool excPending_ = false;
    // 68060: EXCP の状態 (060UM 6.7)。0 ならなし。そうでなければ 0x80 | 図 6-11 の V2〜V0。
    uint8_t excp060_ = 0;

private:
    friend struct x68k::PrevFpuAccess; // 前のコアのステートを yac68k に移すとき (x68k/yac_cpu32_state.cpp)
    Cpu020* cpu_;
    // NULL の状態 (881UM 6.4.2.1、060UM 6.7)。リセットと NULL のフレームの FRESTORE のあと、まだ命令を実行していない。
    bool nullState_ = true;
    // 68882 の IDLE のフレームのうち、フォーマットの語より後ろの 14 ロング ($04〜$38。881UM 図 6-5)。
    uint32_t frame882_[14];
    // 例外のオペランド (881UM 6.4.2.2 の exceptional operand、060UM 図 6-10)。
    fp::X excOperand_{0, 0};

    // 命令の種類ごと (fpu.cpp)
    void general(uint16_t op);
    void arithmetic(uint16_t op, uint16_t cmd);
    void moveConstant(uint16_t op, uint16_t cmd);
    void moveOut(uint16_t op, uint16_t cmd);
    void moveControl(uint16_t op, uint16_t cmd);
    void moveMultiple(uint16_t op, uint16_t cmd);
    void conditional(uint16_t op);
    void branch(uint16_t op);
    void save(uint16_t op);
    void restore(uint16_t op);

    // 例外と知らせ
    bool takePending();
    void fline();
    void notifyUnimplemented(int vector);
    bool disabled060() const;
    void disabledTrap(uint32_t ea);
    void unimplementedTrap(uint32_t ea);
    void unsupportedPacked(uint32_t ea);
    bool bsun(int predicate);
    void raise(uint32_t report, const fp::X& eop);
    void addCycles(uint32_t c882, uint32_t c060);
    // c.xeaAddr() を呼び、060UM 表 10-25 の実効アドレスの列による追加のクロックを eaExtra060_ に残す。
    uint32_t eaAddr(int mode, int reg, int size);
    uint32_t eaExtra060_ = 0; // 命令の中だけで使う (ステートには入れない)
    // 68882 の時間から引く「呼び出し側が 0 ウェイトで足した分」の数 (境目の文書 6.1)。16 ビット以下と 32 ビットの
    // 読み書きの回数。命令の中だけで使う。
    uint32_t acc16_ = 0, acc32_ = 0;
    uint16_t fetch16();
    uint32_t fetch32();
    uint8_t read8(uint32_t a);
    uint16_t read16(uint32_t a);
    uint32_t read32(uint32_t a);
    void write8(uint32_t a, uint8_t v);
    void write16(uint32_t a, uint16_t v);
    void write32(uint32_t a, uint32_t v);
    bool eaFull060_ = false;
    void loadFpiar();
    void resetFrame882();
};

} // namespace m68k
