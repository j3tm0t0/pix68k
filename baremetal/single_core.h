// コアが 1 つの機種 (Raspberry Pi Zero / Zero W / Pi 1。BCM2835、ARM1176) で、コア 0 の仕事 (主ループ) とコア 1 の仕事
// (X68000) を 1 つのコアで交代に動かす (#432)。
//
// Circle は RASPPI=1 では CMultiCoreSupport を持たないので、同じ形のクラスをここに置く。Initialize() は、別のスタックを
// 持つ「コア 1 の文脈」を作るだけで、Run(1) はそこへ最初に切り替えたときに動き出す。切り替えは割り込みからは行わず、
// 決まった場所でだけ行う (協調的):
//   主ループ → X68000: 待つところ (CKernel::IdleUntil()) と、X68000 が進むのを待つところ (CoreSev()。ほかの機種では
//                      コアを起こす sev を送っている場所)
//   X68000 → 主ループ: 表示期間のラスタごとと、フレームの終わりに時刻を見て、頼まれた時刻を過ぎていたら戻る (pollYield())。次のフレームの
//                      時刻を待つ間と、止められている間も戻る (yieldToMain())
// コア 0 とコア 1 の間の受け渡しは、もともと別々のコアで同時に動く前提で作ってあるので、どこで切り替わっても壊れない。
// 相手が進むのを待つ場所が切り替えを呼ばないと、そこで止まる。
//
// ほかの機種 (ARM_ALLOW_MULTI_CORE) では、ここの関数は何もしない (CoreSev() は sev を送る)。
#pragma once

#include <circle/sysconfig.h>
#include <circle/types.h>

#ifdef ARM_ALLOW_MULTI_CORE

#include <circle/multicore.h>

// 待っているコアを起こす (wfe で眠っているコア、QEMU で Circle のスピンロックを待っているコア)
inline void CoreSev() { asm volatile("sev"); }
// ほかのコアに書いたものを見せてから起こす
inline void CoreSevSync() { asm volatile("dsb ish; sev" ::: "memory"); }

namespace single_core {
constexpr bool ON = false;
inline void runOther(u64) {}
inline void usage(u64& otherTicks, unsigned& switches) { otherTicks = 0; switches = 0; }
inline void yieldToMain() {}
inline void pollYield() {}
} // namespace single_core

#else

#include <circle/memory.h>
#include <circle/timer.h>

#define CORES 1

namespace single_core {
constexpr bool ON = true;
extern unsigned g_Current; // 今動いている文脈 (0 = 主ループ、1 = X68000)
extern u64 g_YieldAt;      // X68000 の文脈が主ループに戻る時刻 (CTimer::GetClockTicks64())
// 主ループから呼ぶ: X68000 の文脈を、時刻 until まで (か、X68000 が自分で戻るまで) 動かす。
// 文脈がまだない、終わった、X68000 の文脈から呼んだ、割り込みの中か割り込みを止めている間に呼んだ、のどれかなら何もしない
void runOther(u64 until);
// X68000 の文脈が動いていた時間の合計 (CTimer::GetClockTicks64() の単位) と、主ループから切り替えた回数 (ログ用)
void usage(u64& otherTicks, unsigned& switches);
// X68000 の文脈から呼ぶ: 主ループに戻る (主ループの文脈から呼んだら何もしない)
void yieldToMain();
// X68000 の文脈から、ラスタごとと、フレームの終わりに呼ぶ: 頼まれた時刻を過ぎていたら主ループに戻る
inline void pollYield() {
    if (g_Current == 1 && CTimer::GetClockTicks64() >= g_YieldAt) yieldToMain();
}
} // namespace single_core

// X68000 が進むのを待つ場所で呼ぶ: X68000 の文脈を 1ms 動かす
inline void CoreSev() { single_core::runOther(CTimer::GetClockTicks64() + CLOCKHZ / 1000); }
inline void CoreSevSync() {} // 起こす相手のコアがない (X68000 の文脈からも呼ぶので、切り替えない)

class CMultiCoreSupport {
public:
    explicit CMultiCoreSupport(CMemorySystem*) {}
    virtual ~CMultiCoreSupport() {}
    boolean Initialize();
    virtual void Run(unsigned core) = 0;
    virtual void IPIHandler(unsigned, unsigned) {}
    static void SendIPI(unsigned, unsigned) {}
    static unsigned ThisCore() { return single_core::g_Current; }
};

#endif
