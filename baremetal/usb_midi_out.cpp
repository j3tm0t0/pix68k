#include "usb_midi_out.h"

#include <circle/multicore.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/usb/usbdevice.h>
#include <circle/usb/usbmidihost.h>

#include "single_core.h"
#include "usb_removing.h"

CUsbMidiOut* CUsbMidiOut::s_pThis = nullptr;

static_assert(CUSBMIDIHostDevice::Pix68kBufferSize == platform::UsbMidi::MAX_TRANSFER * CUSBMIDIDevice::EventPacketSize,
              "a transfer must fit in the driver's buffer");

CUsbMidiOut::CUsbMidiOut(Family family, const platform::UsbDeviceSelect& device, unsigned cable)
    : UsbMidi(family), m_Select(device), m_Cable(cable - 1) {
    s_pThis = this;
    usb_removing::Add(DeviceRemoving);
}

CUSBMIDIHostDevice* CUsbMidiOut::Find(unsigned& index) const {
    for (index = m_Select.byId ? 0 : m_Select.index; index < CUSBMIDIHostDevice::Pix68kMaxDevices; index++) {
        CUSBMIDIHostDevice* dev = CUSBMIDIHostDevice::Pix68kGet(index);
        if (dev != nullptr && dev->Pix68kHasOut()) {
            if (!m_Select.byId) return dev;
            const TUSBDeviceDescriptor* desc = dev->GetDevice()->GetDeviceDescriptor();
            if (desc != nullptr && desc->idVendor == m_Select.vendor && desc->idProduct == m_Select.product) return dev;
        }
        if (!m_Select.byId) break;
    }
    return nullptr;
}

CUsbMidiOut::Event CUsbMidiOut::Service() {
    EnterCritical();
    if (m_pDevice != nullptr) {
        checkStall(nowUs());
        send();
        const bool lost = failed() && !m_FailedTold;
        if (lost) {
            // 終わらない転送が、あとから終わっても受け取らない。挿し直すまで、この機器は使わない (コントローラは失敗した
            // エンドポイントを止めていて、立て直すには装置の側とそろえ直す必要がある)
            m_FailedTold = true;
            m_pDevice->Pix68kSetHandlers(nullptr, RemovedHandler, this);
        }
        LeaveCritical();
        return lost ? FAILED : NONE;
    }
    const bool removed = m_Removed;
    m_Removed = false;
    LeaveCritical();
    if (removed) return REMOVED;

    // 一覧が変わるのは、コア 0 の主ループの中 (UpdatePlugAndPlay()) だけなので、割り込みを止めずに見てよい
    unsigned index;
    CUSBMIDIHostDevice* dev = Find(index);
    if (dev == nullptr) {
        if (m_Searched) return NONE;
        m_Searched = true;
        return NO_DEVICE;
    }
    m_Searched = true;
    const TUSBDeviceDescriptor* desc = dev->GetDevice()->GetDeviceDescriptor();
    const unsigned cables = dev->Pix68kCables();
    m_CableMissing = cables != 0 && m_Cable >= cables;
    CString of; // Circle が個別に対応している機器では、ケーブルの数が分からない (0)
    if (cables != 0) of.Format("%u", cables);
    else of = "an unknown number";
    m_Text.Format("device %u (USB %04x:%04x), cable %u of %s, %u bytes per transfer", index + 1,
                  desc != nullptr ? (unsigned)desc->idVendor : 0, desc != nullptr ? (unsigned)desc->idProduct : 0,
                  m_CableMissing ? 1 : m_Cable + 1, (const char*)of, dev->Pix68kMaxTransfer());
    EnterCritical();
    m_pDevice = dev;
    m_FailedTold = false;
    dev->Pix68kSetHandlers(SentHandler, RemovedHandler, this);
    attach(dev->Pix68kMaxTransfer() / CUSBMIDIDevice::EventPacketSize, m_CableMissing ? 0 : m_Cable);
    LeaveCritical();
    return ATTACHED;
}

bool CUsbMidiOut::ListChanged(CString& text) {
    static_assert(sizeof m_Listed / sizeof m_Listed[0] == CUSBMIDIHostDevice::Pix68kMaxDevices, "one entry per device");
    bool changed = !m_ListedOnce;
    m_ListedOnce = true;
    for (unsigned i = 0; i < CUSBMIDIHostDevice::Pix68kMaxDevices; i++) {
        const void* dev = CUSBMIDIHostDevice::Pix68kGet(i);
        if (m_Listed[i] != dev) changed = true;
        m_Listed[i] = dev;
    }
    if (!changed) return false;
    text = "";
    for (unsigned i = 0; i < CUSBMIDIHostDevice::Pix68kMaxDevices; i++) {
        CUSBMIDIHostDevice* dev = CUSBMIDIHostDevice::Pix68kGet(i);
        if (dev == nullptr) continue;
        const TUSBDeviceDescriptor* desc = dev->GetDevice()->GetDeviceDescriptor();
        CString one;
        one.Format("%s%u = %04x:%04x%s", text.GetLength() != 0 ? ", " : "", i + 1,
                   desc != nullptr ? (unsigned)desc->idVendor : 0, desc != nullptr ? (unsigned)desc->idProduct : 0,
                   dev->Pix68kHasOut() ? "" : " (input only)");
        text.Append(one);
        char name[32];
        if (platform::usbProductName(dev->GetDevice()->Pix68kProduct(), name, sizeof name)) {
            text.Append(" ");
            text.Append(name);
        }
    }
    if (text.GetLength() == 0) text = "none";
    return true;
}

bool CUsbMidiOut::DeviceId(unsigned i, u16& vendor, u16& product, const char*& name) {
    if (i >= CUSBMIDIHostDevice::Pix68kMaxDevices) return false;
    CUSBMIDIHostDevice* dev = CUSBMIDIHostDevice::Pix68kGet(i);
    if (dev == nullptr || !dev->Pix68kHasOut()) return false;
    const TUSBDeviceDescriptor* desc = dev->GetDevice()->GetDeviceDescriptor();
    if (desc == nullptr) return false;
    vendor = desc->idVendor;
    product = desc->idProduct;
    name = dev->GetDevice()->Pix68kProduct();
    return true;
}

void CUsbMidiOut::OnIpi() {
    if (s_pThis != nullptr) s_pThis->send();
}

bool CUsbMidiOut::submit(const uint8_t* data, unsigned n) {
    return m_pDevice != nullptr && m_pDevice->Pix68kSend(data, n);
}

// パケットを作ったコアから
void CUsbMidiOut::kick() {
    if (single_core::ON || CMultiCoreSupport::ThisCore() == 0) {
        EnterCritical();
        send();
        LeaveCritical();
    } else {
        CMultiCoreSupport::SendIPI(0, IPI);
    }
}

uint64_t CUsbMidiOut::nowUs() { return CTimer::GetClockTicks64() * (1000000 / CLOCKHZ); }

// USB の割り込みの中 (コア 0)
void CUsbMidiOut::SentHandler(boolean ok, void* param) { static_cast<CUsbMidiOut*>(param)->sent(ok); }

void CUsbMidiOut::Release() {
    detach();
    m_pDevice->Pix68kStop();
    m_pDevice = nullptr;
    m_Removed = true;
}

// 装置の破棄が始まる (usb_removing.h)。このあと、ほかのコアからの IPI で転送を出さないようにする
void CUsbMidiOut::DeviceRemoving(CUSBDevice* device) {
    EnterCritical();
    if (s_pThis->m_pDevice != nullptr && s_pThis->m_pDevice->GetDevice() == device) s_pThis->Release();
    LeaveCritical();
}

// ドライバが消える。ふつうは DeviceRemoving() が先に切り離している (ドライバだけが消えるときの備え)
void CUsbMidiOut::RemovedHandler(void* param) {
    CUsbMidiOut* self = static_cast<CUsbMidiOut*>(param);
    EnterCritical();
    if (self->m_pDevice != nullptr) self->Release();
    LeaveCritical();
}
