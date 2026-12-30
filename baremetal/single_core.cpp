// コアが 1 つの機種で、主ループと X68000 を交代に動かす (single_core.h)
#include "single_core.h"

#include <circle/synchronize.h>
#include <circle/sysconfig.h>

#ifndef ARM_ALLOW_MULTI_CORE

namespace single_core {

unsigned g_Current = 0;
u64 g_YieldAt = 0;

namespace {
// X68000 の文脈のスタック。Circle がほかの機種で 2 番目以降のコアに渡すスタック (KERNEL_STACK_SIZE = 256KB) と同じ大きさ
constexpr unsigned STACK_BYTES = KERNEL_STACK_SIZE;
static_assert(KERNEL_STACK_SIZE == 256 * 1024, "tools/build_baremetal.sh の KERNEL_STACK_KB が Circle に渡っていない");
alignas(8) u8 s_Stack[STACK_BYTES];
void* s_MainSp = nullptr;  // 主ループの文脈を止めたときのスタックポインタ
void* s_OtherSp = nullptr; // X68000 の文脈を止めたときのスタックポインタ (nullptr なら文脈がない)
bool s_Done = false;       // Run(1) から戻った (もう切り替えない)
CMultiCoreSupport* s_pRunner = nullptr;
u64 s_OtherTicks = 0;      // X68000 の文脈が動いていた時間の合計 (主ループの文脈だけが読み書きする)
unsigned s_Switches = 0;   // 主ループから切り替えた回数
} // namespace

extern "C" void pix68k_ctx_switch(void** saveSp, void* loadSp);

// 呼ばれた側で保存するレジスタ (r4-r11、lr、VFP の d8-d15、fpscr) を今のスタックに積み、スタックポインタを *saveSp に
// 置いて、loadSp のスタックから同じ並びで取り出して戻る。呼んだ側で保存するレジスタは、関数の呼び出しなので
// コンパイラが面倒を見る。割り込みは止めない (割り込みは IRQ モードのスタックで動き、ここのスタックを使わない)
asm(".pushsection .text\n"
    ".arm\n"
    ".align 2\n"
    ".globl pix68k_ctx_switch\n"
    ".type pix68k_ctx_switch, %function\n"
    "pix68k_ctx_switch:\n"
    "    push {r4-r11, lr}\n"
    "    vmrs r2, fpscr\n"
    "    push {r2}\n"
    "    vpush {d8-d15}\n"
    "    str sp, [r0]\n"
    "    mov sp, r1\n"
    "    vpop {d8-d15}\n"
    "    pop {r2}\n"
    "    vmsr fpscr, r2\n"
    "    pop {r4-r11, pc}\n"
    ".size pix68k_ctx_switch, . - pix68k_ctx_switch\n"
    ".popsection\n");

namespace {
// X68000 の文脈に最初に切り替えたときに、ここから動き出す
void otherEntry() {
    s_pRunner->Run(1);
    s_Done = true;
    for (;;) yieldToMain();
}
} // namespace

void runOther(u64 until) {
    if (g_Current != 0 || s_OtherSp == nullptr || s_Done) return;
    // 割り込みの中や、割り込みを止めている間は切り替えない (pix68k_ctx_switch は CPSR を切り替えないので、X68000 が
    // 割り込みのモードや、割り込みを止めたままで動いてしまう)
    if (CurrentExecutionLevel() != TASK_LEVEL) return;
    g_YieldAt = until;
    const u64 t0 = CTimer::GetClockTicks64();
    g_Current = 1;
    pix68k_ctx_switch(&s_MainSp, s_OtherSp);
    s_OtherTicks += CTimer::GetClockTicks64() - t0;
    s_Switches++;
}

void usage(u64& otherTicks, unsigned& switches) {
    otherTicks = s_OtherTicks;
    switches = s_Switches;
}

void yieldToMain() {
    if (g_Current != 1) return;
    g_Current = 0;
    pix68k_ctx_switch(&s_OtherSp, s_MainSp);
}

} // namespace single_core

boolean CMultiCoreSupport::Initialize() {
    using namespace single_core;
    if (s_OtherSp != nullptr) return TRUE;
    s_pRunner = this;
    // pix68k_ctx_switch() が取り出す並び: d8-d15 (16 語)、fpscr、r4-r11 (8 語)、戻り先。26 語 (104 バイト) で、
    // 取り出したあとのスタックポインタは 8 バイトにそろう
    u32* sp = (u32*)(s_Stack + STACK_BYTES) - 26;
    for (int i = 0; i < 26; i++) sp[i] = 0;
    u32 fpscr;
    asm volatile("vmrs %0, fpscr" : "=r"(fpscr));
    sp[16] = fpscr;
    sp[25] = (u32)(uintptr)&otherEntry;
    s_OtherSp = sp;
    return TRUE;
}

#endif
