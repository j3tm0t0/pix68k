// Machine が使う 68030 / 68060。前のコア (m68k::Cpu020) か yac68k (YacCpu32) のどちらかを持ち、呼び出しを渡すだけ。
// 前のコアを消したら、この層も消す (#723)
#pragma once

#include <stdint.h>

#include "m68k/cpu020.h"

#ifndef PIX68K_NO_CPU020
#include "x68k/yac_cpu32.h"

namespace x68k {

class Cpu32 {
public:
    Cpu32() = default;
    // コアを作る。Machine がこのクラスを (ポインタでなく) そのまま持つのは、読み書きのたびに時刻を見るときの間接参照を減らすため
    // blockBytes は、yac68k が読み終えた命令を置くメモリの大きさ (YacCpu32 の説明を参照)
    void create(m68k::Bus* bus, m68k::CpuModel model, bool yac, bool fpu030, size_t blockBytes) {
        if (yac && model == m68k::CpuModel::M68060) {
            yac_ = new YacCpu32(bus, YacCpu32::For060{blockBytes});
        } else if (yac) {
            yac_ = new YacCpu32(bus, fpu030, blockBytes);
        } else {
            prev_ = new m68k::Cpu020(bus, model);
            if (prev_) prev_->fpuEnabled030_ = fpu030;
        }
    }
    void destroy() {
        delete prev_;
        delete yac_;
        prev_ = nullptr;
        yac_ = nullptr;
    }
    ~Cpu32() { destroy(); }
    explicit operator bool() const { return prev_ || yac_; } // コアがあるか (68000 では false)
    Cpu32(const Cpu32&) = delete;
    Cpu32& operator=(const Cpu32&) = delete;
    bool ok() const { return yac_ ? yac_->ok() : prev_ && const_cast<m68k::Cpu020*>(prev_)->fpu(); }
    m68k::Cpu020* prev() { return prev_; }
    const m68k::Cpu020* prev() const { return prev_; }
    YacCpu32* yac() { return yac_; }

    bool is060() const { return yac_ ? yac_->is060() : prev_ && prev_->is060(); }
    void reset() { yac_ ? yac_->reset() : prev_->reset(); }
    void run(int64_t n) { yac_ ? yac_->run(n) : (void)prev_->run(n); }
    void endRun() { yac_ ? yac_->endRun() : prev_->endRun(); }
    void setIPL(int level) { yac_ ? yac_->setIPL(level) : prev_->setIPL(level); }
    bool halted() const { return yac_ ? yac_->halted() : prev_->halted(); }
    [[noreturn]] void busError(uint32_t addr, bool write, int fc) {
        if (yac_) yac_->busError(addr, write, fc);
        prev_->busError(addr, write, fc);
    }
    void getRegisters(m68k::Registers& r) const { yac_ ? yac_->getRegisters(r) : prev_->getRegisters(r); }
    void setRegisters(const m68k::Registers& r) { yac_ ? yac_->setRegisters(r) : prev_->setRegisters(r); }
    uint64_t cycles() const { return yac_ ? yac_->cycles() : prev_->cycles(); }
    uint64_t subCycles() const { return yac_ ? yac_->subCycles() : prev_->subCycles(); }
    void addSubCycles(uint64_t n) { yac_ ? yac_->addSubCycles(n) : prev_->addSubCycles(n); }
    void shiftTime(uint64_t n) { yac_ ? yac_->shiftTime(n) : prev_->shiftTime(n); }
    void setSpeed(int percent) { yac_ ? yac_->setSpeed(percent) : prev_->setSpeed(percent); }
    int speed() const { return yac_ ? yac_->speed() : prev_->speed(); }
    // 前のコアの変換の表は、まとめて変えたあとに flushTlb() で消す。yac68k では要らない
    void setFastPage(bool supervisor, int page, const uint8_t* read, uint8_t* write) {
        yac_ ? yac_->setFastPage(supervisor, page, read, write) : prev_->setFastPage(supervisor, page, read, write, false);
    }
    void clearFastPages() { yac_ ? yac_->clearFastPages() : prev_->clearFastPages(); }
    void flushTlb() {
        if (prev_) prev_->flushTlb();
    }
    void setExtMemory(uint32_t start, uint32_t size, uint8_t* mem) {
        yac_ ? yac_->setExtMemory(start, size, mem) : prev_->setExtMemory(start, size, mem);
    }

private:
    m68k::Cpu020* prev_ = nullptr;
    YacCpu32* yac_ = nullptr;
};
static_assert(YacCpu32::SUB == m68k::Cpu020::SUB && YacCpu32::SPEED060_MIN == m68k::Cpu020::SPEED060_MIN, "Machine の待ちの単位は 1 つ");

} // namespace x68k
#else
namespace x68k {
class Cpu32 { // 68030 / 68060 のないビルド
public:
    explicit operator bool() const { return false; }
};
} // namespace x68k
#endif
