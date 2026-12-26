#include "usb_removing.h"

#include <circle/sysconfig.h>

#if RASPPI >= 4
// Circle の xHCI のドライバ (tools/circle_fuk_patch.sh で書き換えたもの) が、USB の装置を破棄する最初に呼ぶ
extern void (*volatile g_pPix68kXHCIDeviceRemoving)(CUSBDevice* pDevice);
#endif

namespace usb_removing {

static Handler* s_handlers[MAX_HANDLERS];

#if RASPPI >= 4
static void Dispatch(CUSBDevice* device) {
    for (Handler* h : s_handlers)
        if (h != nullptr) h(device);
}
#endif

bool Add(Handler* handler) {
    int slot = -1;
    for (int i = 0; i < MAX_HANDLERS; i++) {
        if (s_handlers[i] == handler) return true;
        if (slot < 0 && s_handlers[i] == nullptr) slot = i;
    }
    if (slot < 0) return false;
    s_handlers[slot] = handler;
#if RASPPI >= 4
    g_pPix68kXHCIDeviceRemoving = Dispatch;
#endif
    return true;
}

void Remove(Handler* handler) {
    for (Handler*& h : s_handlers)
        if (h == handler) h = nullptr;
}

} // namespace usb_removing
