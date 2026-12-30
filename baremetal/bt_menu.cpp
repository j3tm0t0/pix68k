// 設定メニューの Bluetooth のページ (#525。platform/menu_bt.h) のベアメタル版の部分。様子と頼みごとは CBtPads (bt_pads.cpp) に渡す
#include "kernel.h"

void CBtMenu::btMenuState(platform::BtMenuState& s) {
    s = platform::BtMenuState();
    CBtPads& bt = m_Kernel.m_Bt;
    const char* why = "";
    switch (bt.GetState()) {
    case CBtPads::State::OFF: why = m_Kernel.m_BtOffWhy; break;
    case CBtPads::State::POWER:
    case CBtPads::State::SETUP:
    case CBtPads::State::STARTING: s.starting = true; break;
    case CBtPads::State::READY:
        s.live = true;
        bt.Address().format(s.address);
        s.searching = bt.Pairing();
        break;
    case CBtPads::State::FAILED: why = bt.Why(); break;
    }
    // 長い理由は入るところまで
    size_t n = 0;
    for (; why[n] != 0 && n + 1 < sizeof s.reason; n++) s.reason[n] = why[n];
    s.reason[n] = 0;
}

int CBtMenu::btMenuPads(platform::BtMenuPad* out, int max) {
    int count = 0;
    platform::BtAddr addr;
    int link = -1;
    for (int i = 0; count < max && m_Kernel.m_Bt.GetPairedPad(i, addr, link); i++) {
        platform::BtMenuPad& p = out[count++];
        p = platform::BtMenuPad();
        addr.format(p.address);
        p.connected = link >= 0;
        if (link < 0 || link >= platform::PadPorts::LINKS) continue;
        const int usb = m_Kernel.m_PadPorts.usbPort(addr);
        p.usb = usb >= 0;
        p.joystick = (p.usb ? usb : m_Kernel.m_PadPorts.btPort(link)) + 1;
    }
    return count;
}

bool CBtMenu::btMenuSearch(bool start) {
    CBtPads& bt = m_Kernel.m_Bt;
    if (bt.GetState() != CBtPads::State::READY) return false;
    if (start) {
        bt.StartPairing(6); // 約 60 秒
        return bt.Pairing();
    }
    bt.StopPairing();
    return true;
}

bool CBtMenu::btMenuForget(const char* address) {
    platform::BtAddr addr;
    return platform::BtAddr::parse(address, addr) && m_Kernel.m_Bt.Forget(addr);
}
