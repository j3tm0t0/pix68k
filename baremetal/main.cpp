// ベアメタル版のエントリポイント (Circle の標準的な形)
#include "kernel.h"

#include <circle/memorymap.h>
#include <circle/startup.h>
#include <circle/sysconfig.h>

int main(void) {
    // コンパイラは main() の枠 (CKernel を含む) を先に取っているので、__builtin_frame_address() ではなくスタックポインタを読む
    uintptr sp;
    asm volatile("mov %0, sp" : "=r"(sp));
    g_MainStackWatch.fill(MEM_KERNEL_END, (sp & ~(uintptr)7) - 1024, KERNEL_STACK_SIZE);

    CKernel kernel;
    if (!kernel.Initialize()) {
        halt();
        return EXIT_HALT;
    }
    TShutdownMode mode = kernel.Run();
    switch (mode) {
    case ShutdownReboot:
        kernel.RestoreHdmiMode();
        reboot();
        return EXIT_REBOOT;
    case ShutdownHalt:
    default:
        halt();
        return EXIT_HALT;
    }
}
