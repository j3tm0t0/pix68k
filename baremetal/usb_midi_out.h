// ベアメタル版の MIDI を、USB につないだ USB MIDI の機器に送る (pix68k.cfg の midi_out=usb、#649)。Pi 4 / Pi 5 (xHCI) だけ。
// バイト列をパケットに直すこと、溜め方、送る速さ、音の止め方は platform/usb_midi.h。ここは Circle の USB とのつなぎ。
//
// Circle の CUSBMIDIDevice::SendPlainMIDI() と SendEventPackets() は、転送が終わるまで (xHCI では最大 3 秒) 呼んだ所で待つので
// 使わない。待たずに送る関数を Circle のドライバに足してある (tools/circle_usbmidi_patch.sh)。
//   - パケットを作るのは、音をコア 3 で作るときはコア 3、そうでなければコア 0 の主ループ (midi_out=uart と同じ。
//     CKernel::ServiceMidiUart())。コア 3 は、パケットをキューに入れてコア 0 にコア間の割り込み (IPI) を送るだけで、待たない
//   - Circle の USB の関数を呼ぶのはコア 0 だけ: IPI のハンドラ、転送が終わった割り込み、割り込みを止めた主ループ。
//     1 つの転送が終わった割り込みの中から、次の転送を出す
// X68000 を動かすコア 1 は、どちらも待たない。
//
// Pi 3 (DWHCI) では使わない: 装置を外すときに先に知らせる口 (usb_removing.h) がなく、受信の転送を出したままの装置に
// 送信の転送を重ねることも確かめていない。
#pragma once

#include <circle/string.h>
#include <circle/types.h>

#include "platform/usb_device_select.h"
#include "platform/usb_midi.h"

class CUSBMIDIHostDevice;
class CUSBDevice;

class CUsbMidiOut final : public platform::UsbMidi {
public:
    static constexpr unsigned IPI = 11; // Circle の IPI_USER + 1 (10 は FUK。CCoreRunner::IPIHandler() が OnIpi() を呼ぶ)

    // device は使う機器、cable はケーブル (ポート) の番号 (1 から)。作ったら消さない
    CUsbMidiOut(Family family, const platform::UsbDeviceSelect& device, unsigned cable);

    enum Event {
        NONE,
        ATTACHED,  // つないだ (Describe() で機器の名前など)。設定の送り直しは UsbMidi が Machine に頼む
        NO_DEVICE, // 機器がない (初めて調べたとき)
        REMOVED,   // 外れた
        FAILED     // 転送が失敗したか、終わらない。挿し直すまで使わない
    };
    // コア 0 の主ループから: 機器を探してつなぎ、変わったことを 1 つ返す。送り残しがあれば送る (IPI を取りこぼしたときの備え)
    Event Service();
    // つながっている USB MIDI の機器の一覧が前と変わっていれば text に入れて true (コア 0 の主ループから)
    bool ListChanged(CString& text);
    // つながっている機器の、見つけた順の i 番目 (0 から) の USB の ID と、つないだときに Circle が読んだ製品名
    // (読めなければ空。機器が返したまま)。出力がないか、なければ false (コア 0 の主ループから)
    static bool DeviceId(unsigned i, u16& vendor, u16& product, const char*& name);
    // つないだ機器の説明 (ATTACHED のあと)
    const char* Describe() const { return m_Text; }
    // 頼まれたケーブルが機器になく、1 番を使っている
    bool CableMissing() const { return m_CableMissing; }
    // コア 0 の IPI のハンドラから
    static void OnIpi();

protected:
    bool submit(const uint8_t* data, unsigned n) override;
    void kick() override;
    uint64_t nowUs() override;

private:
    CUSBMIDIHostDevice* Find(unsigned& index) const; // 使う機器。なければ nullptr
    void Release(); // 機器から切り離す。コア 0、割り込みを止めて
    static void SentHandler(boolean ok, void* param);
    static void RemovedHandler(void* param);
    static void DeviceRemoving(CUSBDevice* device);

    static CUsbMidiOut* s_pThis;
    const platform::UsbDeviceSelect m_Select;
    const unsigned m_Cable;
    CUSBMIDIHostDevice* m_pDevice = nullptr; // 使っている (か、失敗して使うのをやめた) 機器。コア 0 だけ
    const void* m_Listed[8] = {};            // 前に一覧にした機器
    bool m_ListedOnce = false;
    bool m_Removed = false;                  // 外れたことを、まだ Service() が返していない
    bool m_Searched = false;                 // 機器がないことを、もう返した
    bool m_FailedTold = false;
    bool m_CableMissing = false;
    CString m_Text;
};
