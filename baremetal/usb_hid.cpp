#include "usb_hid.h"

#include <circle/logger.h>
#include <circle/synchronize.h>
#include <circle/usb/usbdevice.h>
#include <circle/usb/usbhid.h>
#include <circle/usb/usbhiddevice.h>

#include "platform/hid_input.h"
#include "platform/input_map.h"
#include "platform/volume_keys.h"
#include "platform/zuiki_kbd.h"

extern CUSBFunction* (*g_pPix68kNewHid)(CUSBFunction* pParent, const u8* pDesc, unsigned nDescSize); // usbdevicefactory.cpp

namespace usb_hid {
namespace {

const char From[] = "usbhid";
constexpr unsigned MAX_DESCRIPTOR = 4096; // これより長いレポート記述子は読まない

struct Interface {
    CUSBHIDDevice* volatile device = nullptr; // nullptr なら空き
    platform::HidVolumeMap map;
    u8 ledId = 0;      // そのキーボードの、LED のレポートの ID
    u8 keyboardId = 0; // レポートプロトコルにしたキーボードの、キーのレポートの ID (0 ならそのまま渡す)
};
Interface s_Interfaces[MAX_INTERFACES];
Handler* s_pHandler = nullptr;

int Find(CUSBHIDDevice* device) {
    for (int i = 0; i < MAX_INTERFACES; i++)
        if (s_Interfaces[i].device == device) return i;
    return -1;
}

// Consumer Control だけのインタフェースを読む
class CConsumerDevice : public CUSBHIDDevice {
public:
    explicit CConsumerDevice(CUSBFunction* function) : CUSBHIDDevice(function) {}
    boolean Configure(void) override { return ConfigureHID(8) && Find(this) >= 0 && StartRequest(); }

private:
    void ReportHandler(const u8*, unsigned) override {} // OnReport() で済んでいる
};

bool Skip(CUSBFunction* function) {
    CUSBDevice* usb = function->GetDevice();
    const TUSBDeviceDescriptor* d = usb != nullptr ? usb->GetDeviceDescriptor() : nullptr;
    return d == nullptr || platform::isZuikiKeyboard(d->idVendor, d->idProduct) || d->idVendor == 0x054c || d->idVendor == 0x057e;
}

// インタフェースを始めるとき (装置を探すタスクから。まだレポートは来ない)。受け取る置き場のバイト数 (0 なら元のまま) を返す
unsigned OnConfigure(CUSBHIDDevice* device, unsigned driverSize, boolean* reportProtocol) {
    if (device->GetInterfaceClass() != 3 || Skip(device)) return 0;
    const TUSBConfigurationDescriptor* config = device->GetDevice()->GetConfigurationDescriptor();
    const int iface = device->GetInterfaceNumber();
    uint8_t type = 0;
    unsigned length = 0;
    if (config == nullptr ||
        !platform::hidReportDescriptorInfo((const uint8_t*)config, config->wTotalLength, iface, type, length) || length > MAX_DESCRIPTOR)
        return 0;
    const int index = Find(nullptr);
    if (index < 0) return 0;
    u8* desc = new u8[length];
    if (desc == nullptr) return 0;
    // 長さは HID 記述子のとおりに頼む (CKernel::HatBase() と同じ理由)
    const bool ok = device->GetHost()->GetDescriptor(device->GetEndpoint0(), type, DESCRIPTOR_INDEX_DEFAULT, desc, length,
                                                     REQUEST_IN | REQUEST_TO_INTERFACE, iface) == (int)length;
    if (!ok) { // 中身が分からない
        delete[] desc;
        return 0;
    }
    Interface& f = s_Interfaces[index];
    uint8_t id = 0;
    const bool keyboard = device->GetInterfaceSubClass() == 1 && device->GetInterfaceProtocol() == 1;
    const bool volume = f.map.parse(desc, length);
    // 1 つのレポートが 2 パケット以上になるものは使わない (Circle の DWHCI の、ハブの先の装置の転送で短いパケットの終わりを
    // 正しく扱えるか確かめていない。受け取る置き場を広げて、いま動いているキーボードやマウスを使えなくしないため)。
    // キーボードは、ドライバが 8 バイトのレポートを待つものだけ (Report ID や別の並びを自分で扱うドライバに任せる)
    const char* why = f.map.longest() > platform::hidMaxPacket((const uint8_t*)config, config->wTotalLength, iface) ? "long report"
                      : keyboard && (driverSize != 8 || !platform::hidBootKeyboardId(desc, length, id))              ? "keyboard report"
                                                                                                                      : nullptr;
    const bool usable = volume && why == nullptr;
    const u8 led = usable && keyboard ? platform::hidLedReportId(desc, length) : 0;
    delete[] desc;
    const TUSBDeviceDescriptor* d = device->GetDevice()->GetDeviceDescriptor();
    if (f.map.broken())
        CLogger::Get()->Write(From, LogNotice, "cannot read the report descriptor (%04x:%04x, interface %d); its volume keys, if any, are not used",
                              (unsigned)d->idVendor, (unsigned)d->idProduct, iface);
    if (!volume) return 0;
    CLogger::Get()->Write(From, LogNotice, "volume keys %s (%04x:%04x, interface %d%s%s)", usable ? "found" : "not used",
                          (unsigned)d->idVendor, (unsigned)d->idProduct, iface, usable && !keyboard ? "" : ", ",
                          !usable ? why : keyboard ? "report protocol" : "");
    if (!usable) return 0;
    f.keyboardId = id;
    f.ledId = led;
    if (keyboard) *reportProtocol = TRUE;
    DataMemBarrier();
    f.device = device;
    return f.map.longest();
}

u8 OnLeds(CUSBHIDDevice* device) {
    const int index = Find(device);
    return index >= 0 ? s_Interfaces[index].ledId : 0;
}

void OnRemoved(CUSBHIDDevice* device) {
    EnterCritical();
    const int index = Find(device);
    if (index >= 0) {
        s_Interfaces[index].device = nullptr;
        (*s_pHandler)(index, 0);
    }
    LeaveCritical();
}

// レポートが届いた (USB の割り込み)。Circle のドライバに渡すレポートを返す (nullptr なら渡さない)。report が nullptr なら転送の失敗
const u8* OnReport(CUSBHIDDevice* device, const u8* report, unsigned* size) {
    const int index = Find(device);
    if (index < 0) return report;
    Interface& f = s_Interfaces[index];
    if (report == nullptr) {
        // 離したことを知らせるレポートが失われたかもしれない。押し続けたことにしない
        f.map.release();
        (*s_pHandler)(index, 0);
        return nullptr;
    }
    (*s_pHandler)(index, f.map.update(report, *size));
    if (f.keyboardId != 0) {
        if (*size < 9 || report[0] != f.keyboardId) return nullptr;
        *size = 8;
        return report + 1;
    }
    return f.map.onlyConsumer(report, *size) ? nullptr : report;
}

// Circle が知らないインタフェース (マウスでもタッチパネルでもない)。ゲームパッドでなく、音量のキーがあれば、受け取るだけのドライバを作る
CUSBFunction* NewHid(CUSBFunction* parent, const u8* desc, unsigned size) {
    if (desc == nullptr || Skip(parent) || platform::hidHasGamepad(desc, size)) return nullptr;
    platform::HidVolumeMap* map = new platform::HidVolumeMap;
    const bool volume = map != nullptr && map->parse(desc, size);
    delete map;
    return volume ? new CConsumerDevice(parent) : nullptr;
}

} // namespace

u8 KeyboardReportId(CUSBHIDDevice* device) {
    const int index = Find(device);
    return index >= 0 ? s_Interfaces[index].keyboardId : 0;
}

void Install(Handler* handler) {
    s_pHandler = handler;
    g_pPix68kHidConfigure = OnConfigure;
    g_pPix68kHidReport = OnReport;
    g_pPix68kHidRemoved = OnRemoved;
    g_pPix68kHidLEDReport = OnLeds;
    g_pPix68kNewHid = NewHid;
}

} // namespace usb_hid
