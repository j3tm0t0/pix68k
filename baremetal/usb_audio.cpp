#include "usb_audio.h"

#if RASPPI >= 4

#include <circle/new.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/usb/usbdevice.h>
#include <circle/usb/usbhostcontroller.h>
#include <circle/usb/xhciendpoint.h>
#include <circle/util.h>

using namespace platform;

static const char From[] = "usbaudio";

// lib/usb/usbdevicefactory.cpp (tools/circle_iso_patch.sh で書き換えたもの) が、音のストリームのインタフェースを見つけたときに呼ぶ
extern CUSBFunction* (*g_pPix68kNewUsbAudio)(CUSBFunction* pParent);
static CUSBFunction* NewDevice(CUSBFunction* function) { return new CUsbAudioDevice(function); }

static_assert(CUSBRequest::MaxIsoPackets >= USB_AUDIO_MAX_PACKETS, "tools/circle_iso_patch.sh");

// USB Audio Class の要求
static constexpr u8 CLASS_SET_INTERFACE = 0x21, CLASS_GET_INTERFACE = 0xa1, CLASS_SET_ENDPOINT = 0x22;
static constexpr u8 UAC1_SET_CUR = 0x01, UAC1_GET_MIN = 0x82, UAC1_GET_MAX = 0x83, UAC1_GET_RES = 0x84;
static constexpr u8 UAC2_CUR = 0x01, UAC2_RANGE = 0x02;
// つないだときの時計の確かめと、1 回の Start() で、要求の答えを待つ時間の合計の上限。3 回やり直しても約 2 秒になる。
// xHCI のコントローラが命令 (転送の取り消しや、失敗のあとの復旧) に答えないときの待ち時間は、これに入らない
static constexpr unsigned SETUP_MS = 650;
static constexpr unsigned REQUIRED_MIN_MS = 50, VOLUME_MIN_MS = 200; // 残りがこれより短ければ頼まない
static constexpr unsigned RUN_VOLUME_MS = 100; // 音を出している間に音量を変えるとき
static constexpr unsigned VOLUME_RES_MS = 100; // 音量の刻みを聞くとき (なくてもよい)
static constexpr unsigned CONTROL_BYTES = 512;
static constexpr u16 RATE_CONTROL = 0x0100, SELECTOR_CONTROL = 0x0100, MUTE_CONTROL = 0x0100, VOLUME_CONTROL = 0x0200;

CUsbAudioDevice* CUsbAudioDevice::s_Device[MAX_DEVICES];
unsigned CUsbAudioDevice::s_LastSerial = 0;
u8* CUsbAudioDevice::s_Buffer = nullptr;

CUsbAudioDevice::CUsbAudioDevice(CUSBFunction* function) : CUSBFunction(function) {}

// 装置を外したときは、コントローラのスロットを無効にしたあとに呼ばれる (もう転送の終わりは届かず、置き場も使われない)。
// Initialize() か Configure() が失敗したときは、スロットが有効なまま呼ばれる
CUsbAudioDevice::~CUsbAudioDevice() {
    EnterCritical();
    m_Running = false;
    for (CUsbAudioDevice*& d : s_Device)
        if (d == this) d = nullptr;
    ForgetPending();
    LeaveCritical();
    delete m_pOut;
    delete m_pFeedback;
    // Configure() の途中で制御転送を取り消せなかったら、置き場は解放しない (コントローラが書くかもしれない)
    if (!m_Stuck || m_Serial != 0) delete[] m_pControlBlock;
}

CUSBRequest* CUsbAudioDevice::NewRequest(Transfer& t, CUSBEndpoint* endpoint, u32 bytes) {
    return t.urb = ::new ((void*)t.request) CUSBRequest(endpoint, t.buffer, bytes);
}

void CUsbAudioDevice::Forget(Transfer& t) {
    CUSBRequest* const urb = t.urb;
    t.urb = nullptr;
    if (urb != nullptr) urb->~CUSBRequest();
}

// 割り込みを止めて呼ぶ。コントローラがもう触らないと分かっているときだけ
void CUsbAudioDevice::ForgetPending() {
    Forget(m_Out[0]);
    Forget(m_Out[1]);
    Forget(m_In);
}

CUsbAudioDevice* CUsbAudioDevice::Current() {
    CUsbAudioDevice* first = nullptr;
    for (CUsbAudioDevice* d : s_Device)
        if (d != nullptr && (first == nullptr || d->m_Serial < first->m_Serial)) first = d;
    return first;
}

// Circle は、インタフェースの alternate setting を順に渡し、TRUE を返したものを使う。はじめ (0) に全部を見て、いちばん
// よいものを選ぶ
boolean CUsbAudioDevice::Initialize() {
    if (!CUSBFunction::Initialize()) return FALSE;
    const TUSBConfigurationDescriptor* config = GetDevice()->GetConfigurationDescriptor();
    const TUSBSpeed speed = GetDevice()->GetSpeed();
    if (config == nullptr) return FALSE;
    const bool first = GetInterfaceDescriptor()->bAlternateSetting == 0;
    if (speed != USBSpeedFull && speed != USBSpeedHigh) {
        if (first) CLogger::Get()->Write(From, LogWarning, "SuperSpeed audio is not supported; use a USB 2.0 port");
        return FALSE;
    }
    m_HighSpeed = speed == USBSpeedHigh;
    UsbAudioReject why;
    if (!bestUsbAudio((const u8*)config, config->wTotalLength, GetInterfaceNumber(), m_HighSpeed, m_Format, why)) {
        if (first && why != UsbAudioReject::NOT_OUTPUT) // マイクなどの入力は黙って飛ばす
            CLogger::Get()->Write(From, LogWarning, "interface %u: not used: %s", (unsigned)GetInterfaceNumber(),
                                  usbAudioRejectName(why));
        return FALSE;
    }
    return TRUE;
}

// 基底の Configure() は呼ばない (音を出し始めるときに SetInterface() で選ぶ)
boolean CUsbAudioDevice::Configure() {
    m_Deadline.start(CTimer::GetClockTicks64(), SETUP_MS);
    m_ControlMinMs = REQUIRED_MIN_MS;
    if (m_Format.uac2 && !SetUpClock()) return FALSE;
    const TUSBDeviceDescriptor* desc = GetDevice()->GetDeviceDescriptor();
    m_Description.Format("%04x:%04x UAC%u %s interface %u alt %u, %u ch, %u/%u bit, %s", (unsigned)desc->idVendor,
                         (unsigned)desc->idProduct, m_Format.uac2 ? 2u : 1u, m_HighSpeed ? "HS" : "FS",
                         (unsigned)m_Format.interfaceNumber, (unsigned)m_Format.alternate, (unsigned)m_Format.channels,
                         (unsigned)m_Format.bits, m_Format.bytes * 8u,
                         m_Format.feedback ? "with feedback" : "without feedback");
    m_VolumeKey.Format("usb-%04x:%04x", (unsigned)desc->idVendor, (unsigned)desc->idProduct);
    m_Serial = ++s_LastSerial;
    for (CUsbAudioDevice*& d : s_Device) {
        if (d != nullptr) continue;
        d = this;
        CLogger::Get()->Write(From, LogNotice, "found %s", (const char*)m_Description);
        return TRUE;
    }
    CLogger::Get()->Write(From, LogWarning, "too many audio devices");
    return FALSE;
}

// ---------------------------------------------------------------- 機器の設定 (主ループ。答えを待つ)

int CUsbAudioDevice::Control(u8 type, u8 request, u16 value, u16 index, void* data, u16 length, unsigned maxMs) {
    if (length > CONTROL_BYTES || m_Unresponsive || m_Stuck || m_ControlStuck) return -1;
    const u64 start = CTimer::GetClockTicks64();
    const unsigned limit = m_Deadline.timeoutMs(start, maxMs, m_ControlMinMs);
    if (limit == 0) {
        m_Late = true;
        return -1;
    }
    // 置き場はスタックに置かない。取り消せなかったときに、コントローラがあとから書くかもしれない
    if (m_pControl == nullptr) {
        m_pControlBlock = new (HEAP_DMA30) u8[2 * CONTROL_BYTES];
        if (m_pControlBlock == nullptr) return -1;
        m_pControl = (u8*)usbAudioAlign((uintptr)m_pControlBlock, CONTROL_BYTES);
    }
    u8* const buf = m_pControl;
    const bool in = (type & 0x80) != 0;
    if (in) memset(buf, 0, length);
    else if (length > 0) memcpy(buf, data, length);
    CXHCIEndpoint* ep0 = GetEndpoint0()->GetXHCIEndpoint();
    ep0->Pix68kSetTimeout(MSEC2HZ(limit));
    const int n = GetHost()->ControlMessage(GetEndpoint0(), type, request, value, index, length ? buf : nullptr, length);
    ep0->Pix68kSetTimeout(0); // 同じ機器のほかのドライバ (MIDI など) の待つ時間は変えない
    const u32 us = (u32)(CTimer::GetClockTicks64() - start);
    // 1 度時間切れになったら、次の Start() まで何も頼まない (主ループが長く止まらないように)。遅れて届いた答えが、次の要求の
    // 答えと取り違えられないよう、転送も取り消す。待つ時間は 10ms ごとに数えるので、最大 10ms 早く切れる
    const bool timeout = n < 0 && us + 15000 >= limit * 1000;
    if (timeout) {
        m_Unresponsive = true;
        if (!ep0->Pix68kCancel()) m_Stuck = true;
    }
    if (timeout || us >= 50000 || m_ControlLogs > 0) { // かかった時間。いつもの速さのものは、はじめの分だけ出す
        if (m_ControlLogs > 0) m_ControlLogs--;
        CLogger::Get()->Write(From, LogNotice, "control %02x %02x value %04x index %04x: %s, %u.%03u ms", (unsigned)type,
                              (unsigned)request, (unsigned)value, (unsigned)index, timeout ? "no answer" : n < 0 ? "refused" : "ok",
                              us / 1000, us % 1000);
    }
    if (in && n > 0) memcpy(data, buf, n);
    return n;
}

// 音を出している間の音量の要求を取り消せていなければ、もう一度取り消す
bool CUsbAudioDevice::RecoverControl() {
    if (m_ControlStuck && GetEndpoint0()->GetXHCIEndpoint()->Pix68kCancel()) m_ControlStuck = false;
    return !m_ControlStuck;
}

bool CUsbAudioDevice::SetInterface(u8 alternate) {
    return Control(REQUEST_OUT | REQUEST_TO_INTERFACE, SET_INTERFACE, alternate, m_Format.interfaceNumber, nullptr, 0) >= 0;
}

static u32 Le(const u8* p, unsigned bytes) {
    u32 v = 0;
    for (unsigned i = 0; i < bytes; i++) v |= (u32)p[i] << (8 * i);
    return v;
}

// UAC 2.0 の時計が 48kHz を出せるか
bool CUsbAudioDevice::ClockHasRate(u8 clock) {
    m_FixedRate = false;
    const u16 index = (u16)(clock << 8 | m_Format.controlInterface);
    u8 buf[2 + 12 * 32];
    if (Control(CLASS_GET_INTERFACE, UAC2_RANGE, RATE_CONTROL, index, buf, 2) == 2) {
        unsigned n = Le(buf, 2);
        if (n > 32) n = 32;
        const int bytes = (int)(2 + 12 * n);
        if (n > 0 && Control(CLASS_GET_INTERFACE, UAC2_RANGE, RATE_CONTROL, index, buf, (u16)bytes) == bytes) {
            m_FixedRate = n == 1 && Le(buf + 2, 4) == USB_AUDIO_RATE && Le(buf + 6, 4) == USB_AUDIO_RATE;
            CString rates;
            for (unsigned i = 0; i < n; i++) {
                const u32 lo = Le(buf + 2 + 12 * i, 4), hi = Le(buf + 6 + 12 * i, 4), step = Le(buf + 10 + 12 * i, 4);
                if (lo <= USB_AUDIO_RATE && USB_AUDIO_RATE <= hi && (step == 0 || (USB_AUDIO_RATE - lo) % step == 0)) return true;
                CString r;
                r.Format(lo == hi ? " %u" : " %u-%u", lo, hi);
                rates.Append(r);
            }
            CLogger::Get()->Write(From, LogWarning, "clock %u: no %u Hz, only%s", (unsigned)clock, USB_AUDIO_RATE,
                                  (const char*)rates);
            return false;
        }
    }
    // 範囲を答えない機器は、いまの周波数で決める
    return Control(CLASS_GET_INTERFACE, UAC2_CUR, RATE_CONTROL, index, buf, 4) == 4 && Le(buf, 4) == USB_AUDIO_RATE;
}

// 時計を決める。選べる機器では、いま選ばれているものが使えなければ、使えるものに替える
bool CUsbAudioDevice::SetUpClock() {
    const TUSBConfigurationDescriptor* config = GetDevice()->GetConfigurationDescriptor();
    const UsbAudioTopology topology((const u8*)config, config->wTotalLength, m_Format.controlInterface, true);
    const u8 id = topology.clockOf(m_Format.terminalLink);
    const unsigned pins = topology.clockSelectorPins(id);
    if (pins == 0) {
        m_Clock = id;
        if (id != 0 && ClockHasRate(id)) return true;
        CLogger::Get()->Write(From, LogWarning, "not used: clock %u cannot run at %u Hz", (unsigned)id, USB_AUDIO_RATE);
        return false;
    }
    const u16 index = (u16)(id << 8 | m_Format.controlInterface);
    u8 now = 0;
    if (Control(CLASS_GET_INTERFACE, UAC2_CUR, SELECTOR_CONTROL, index, &now, 1) != 1) now = 0;
    for (unsigned i = 0; i <= pins; i++) {
        const u8 pin = i == 0 ? now : (u8)i;
        if (pin == 0 || (i != 0 && pin == now)) continue;
        const u8 clock = topology.throughMultiplier(topology.clockSelectorInput(id, pin));
        if (clock == 0 || !ClockHasRate(clock)) continue;
        u8 v = pin;
        if (pin != now && Control(CLASS_SET_INTERFACE, UAC2_CUR, SELECTOR_CONTROL, index, &v, 1) < 0) continue;
        m_Clock = clock;
        return true;
    }
    CLogger::Get()->Write(From, LogWarning, "not used: no clock can run at %u Hz", USB_AUDIO_RATE);
    return false;
}

bool CUsbAudioDevice::SetRate() {
    u8 rate[4] = {(u8)USB_AUDIO_RATE, (u8)(USB_AUDIO_RATE >> 8), (u8)(USB_AUDIO_RATE >> 16), 0};
    if (!m_Format.uac2)
        return !m_Format.rateControl || Control(CLASS_SET_ENDPOINT, UAC1_SET_CUR, RATE_CONTROL, m_Format.endpoint, rate, 3) >= 0;
    const TUSBConfigurationDescriptor* config = GetDevice()->GetConfigurationDescriptor();
    const UsbAudioTopology topology((const u8*)config, config->wTotalLength, m_Format.controlInterface, true);
    const u16 index = (u16)(m_Clock << 8 | m_Format.controlInterface);
    if (topology.clockSettable(m_Clock)) return Control(CLASS_SET_INTERFACE, UAC2_CUR, RATE_CONTROL, index, rate, 4) >= 0;
    // 設定できない時計 (S/PDIF の入力など) は、いまの周波数を確かめる。答えなければ、48kHz しか出せない時計だけ使う
    u8 now[4];
    if (Control(CLASS_GET_INTERFACE, UAC2_CUR, RATE_CONTROL, index, now, 4) != 4) return m_FixedRate;
    return Le(now, 4) == USB_AUDIO_RATE;
}

// 消音を解き、音量を dB (platform/output_volume.h) にする。動かすのは、全体か左右の音量を持つはじめの Feature Unit で、全体の音量か、
// それがなければ左右の音量。ほかの音量は 0dB (なければ、それにいちばん近い値) にする。動かせなければ、それも 0dB にする。
// できなくても続ける。時間が足りなくなっても残りやすいよう、動かす音量は、範囲を読んだらすぐに送る
void CUsbAudioDevice::SetUpVolume(int dB) {
    m_Volume.reset();
    m_Volume.set(dB);
    const TUSBConfigurationDescriptor* config = GetDevice()->GetConfigurationDescriptor();
    const UsbAudioTopology topology((const u8*)config, config->wTotalLength, m_Format.controlInterface, m_Format.uac2);
    u8 units[4];
    const int n = topology.featureUnits(m_Format.terminalLink, units, 4);
    const unsigned sides = m_Format.channels < 2 ? m_Format.channels : 2; // 音を入れるチャンネル (convertUsbAudio())
    int moved = -1;
    for (int i = 0; i < n && moved < 0; i++)
        if (topology.hasVolume(units[i], 0) || (topology.hasVolume(units[i], 1) && topology.hasVolume(units[i], sides))) moved = i;
    int res = 0; // 刻み。読めなければ、前のチャンネルの値か 1 dB とみなす
    bool askRes = true;
    for (int i = 0; i < n; i++) {
        const u16 index = (u16)(units[i] << 8 | m_Format.controlInterface);
        const unsigned last = i != moved ? 0 : topology.hasVolume(units[i], 0) ? 0 : sides; // 動かす最後のチャンネル
        if (i == moved) m_VolumeIndex = index;
        for (unsigned ch = 0; ch <= m_Format.channels; ch++) {
            if (topology.hasMute(units[i], ch)) {
                u8 off = 0;
                Control(CLASS_SET_INTERFACE, UAC1_SET_CUR, (u16)(MUTE_CONTROL | ch), index, &off, 1); // 1.0 と 2.0 で同じ
            }
            if (!topology.hasVolume(units[i], ch)) continue;
            const bool move = i == moved && ch <= last;
            const u16 value = (u16)(VOLUME_CONTROL | ch);
            u8 b[8] = {};
            bool ok;
            if (m_Format.uac2) // 範囲の数 (2 バイト)、最小、最大、刻み。はじめの範囲だけ見る
                ok = Control(CLASS_GET_INTERFACE, UAC2_RANGE, value, index, b, 8) == 8 && Le(b, 2) >= 1;
            else
                ok = Control(CLASS_GET_INTERFACE, UAC1_GET_MIN, value, index, b + 2, 2) == 2 &&
                     Control(CLASS_GET_INTERFACE, UAC1_GET_MAX, value, index, b + 4, 2) == 2;
            DeviceVolumeRange r;
            r.lo = (s16)Le(b + 2, 2);
            r.hi = (s16)Le(b + 4, 2);
            if (!move) {
                if (ok) SendVolumeValue(value, index, r.top());
                continue;
            }
            if (ok) {
                if (!m_Format.uac2 && askRes) {
                    askRes = Control(CLASS_GET_INTERFACE, UAC1_GET_RES, value, index, b + 6, 2, VOLUME_RES_MS) == 2;
                    m_Unresponsive = false; // 刻みだけを答えない機器でも、音は出す (範囲は答えている)
                }
                if (m_Format.uac2 || askRes) res = (int)Le(b + 6, 2);
                r.res = res;
                m_Volume.add(value, r);
            } else {
                m_Volume.refuse();
            }
            if (ch == last) SendVolumes();
        }
    }
    CLogger::Get()->Write(From, LogNotice, "volume: %s: %d dB (device %d/256 dB, calculated %d/256 dB)", (const char*)m_VolumeKey, dB,
                          m_Volume.usable() ? m_Volume.value() : 0, m_Volume.soft(0));
}

// 始めるときに、動かす音量を送る。動かせないか、途中で断られたら、0 dB にする
void CUsbAudioDevice::SendVolumes() {
    const unsigned min = m_ControlMinMs;
    m_ControlMinMs = REQUIRED_MIN_MS;
    for (int i; (i = m_Volume.next()) >= 0 && SendVolume(i);) {}
    for (int i = 0; i < m_Volume.channels(); i++)
        if (m_Volume.needsZero(i) && SendVolumeValue(m_Volume.control(i), m_VolumeIndex, m_Volume.zero(i))) m_Volume.done(i, m_Volume.zero(i));
    m_ControlMinMs = min;
}

bool CUsbAudioDevice::SendVolumeValue(u16 value, u16 index, int v) {
    u8 set[2] = {(u8)v, (u8)((u16)(s16)v >> 8)};
    return Control(CLASS_SET_INTERFACE, UAC1_SET_CUR, value, index, set, 2) >= 0;
}

bool CUsbAudioDevice::SendVolume(int i) {
    const int v = m_Volume.value();
    if (SendVolumeValue(m_Volume.control(i), m_VolumeIndex, v)) {
        m_Volume.done(i, v);
        return true;
    }
    if (m_Unresponsive) m_Volume.timedOut(i, v);
    else m_Volume.refuse();
    CLogger::Get()->Write(From, LogWarning, "volume: %s the setting; only the calculated volume is used until the device is started again",
                          m_Unresponsive ? "the device did not answer" : m_Late ? "no time left for" : "the device refused");
    return false;
}

void CUsbAudioDevice::UpdateVolume(int dB) {
    m_Volume.set(dB);
    const int i = m_Volume.next();
    if (i < 0) return;
    m_Deadline.start(CTimer::GetClockTicks64(), RUN_VOLUME_MS); // Start() の分は、もう過ぎている
    m_ControlMinMs = REQUIRED_MIN_MS;
    m_Late = false;
    if (SendVolume(i)) return;
    // 音量を変えられないだけで、音は出ている。止めるとき (Park()) と、次の Start() の要求は、いつものように出す
    // (音を出している間は、CancelPending() が m_Stuck を立てることはない)
    m_Unresponsive = m_Late = false;
    if (m_Stuck) {
        m_Stuck = false;
        m_ControlStuck = true;
    }
}

// エンドポイントは、初めて音を出すときに作る (作ると、USB の帯域をその分だけ取っておくことになる)
bool CUsbAudioDevice::OpenEndpoints() {
    const u8* config = (const u8*)GetDevice()->GetConfigurationDescriptor();
    if (m_pOut == nullptr) {
        m_pOut = new CUSBEndpoint(GetDevice(), (const TUSBEndpointDescriptor*)(config + m_Format.endpointOffset));
        if (m_Format.feedback != 0)
            m_pFeedback = new CUSBEndpoint(GetDevice(), (const TUSBEndpointDescriptor*)(config + m_Format.feedbackOffset));
        if (m_pFeedback != nullptr && !m_pFeedback->GetXHCIEndpoint()->IsValid()) {
            CLogger::Get()->Write(From, LogWarning, "cannot open the feedback endpoint; using 48000 Hz as is");
            delete m_pFeedback;
            m_pFeedback = nullptr;
        }
    }
    return m_pOut->GetXHCIEndpoint()->IsValid();
}

// 出したままの転送を取り消す (止まったあとにやり直すとき)。コントローラが止まったと確かめられなければ、false を返し、
// 転送と置き場をそのままにする
bool CUsbAudioDevice::CancelPending() {
    if (OutPending() && !m_pOut->GetXHCIEndpoint()->Pix68kCancel()) m_Stuck = true;
    if (FeedbackPending() && !m_pFeedback->GetXHCIEndpoint()->Pix68kCancel()) m_Stuck = true;
    if (m_Stuck) return false;
    EnterCritical();
    ForgetPending();
    LeaveCritical();
    return true;
}

const char* CUsbAudioDevice::StartError() const {
    return m_Stuck          ? " (a transfer could not be canceled)"
           : m_Unresponsive ? " (no answer; key input and hard disk / CD-ROM reads waited meanwhile)"
           : m_Late         ? " (too slow; key input and hard disk / CD-ROM reads waited meanwhile)"
                            : "";
}

bool CUsbAudioDevice::Start(AudioSource* source, void (*queued)(void*, unsigned), void* context, int volumeDb) {
    m_Running = false;
    if (m_Stuck) return false;
    if (!RecoverControl()) {
        m_Stuck = true;
        return false;
    }
    m_Unresponsive = m_Late = false;
    m_Deadline.start(CTimer::GetClockTicks64(), SETUP_MS);
    m_ControlMinMs = REQUIRED_MIN_MS;
    m_ControlLogs = CONTROL_LOGS;
    if (s_Buffer == nullptr) {
        // TRB の置き場は 64KB の境界をまたげない。1 つのパケットは 1024 バイトまでなので、1024 バイトにそろえても、パケットの
        // 切れ目が境界に合うとは限らない。置き場ごとに 16KB にそろえて、中に境界が来ないようにする
        const unsigned size = 2 * USB_AUDIO_BUFFER_BYTES + USB_AUDIO_FEEDBACK_BYTES;
        u8* p = new (HEAP_DMA30) u8[size + USB_AUDIO_BUFFER_BYTES];
        if (p == nullptr) return false;
        s_Buffer = (u8*)usbAudioAlign((uintptr)p, USB_AUDIO_BUFFER_BYTES);
    }
    m_Out[0].buffer = s_Buffer;
    m_Out[1].buffer = s_Buffer + USB_AUDIO_BUFFER_BYTES;
    m_In.buffer = s_Buffer + 2 * USB_AUDIO_BUFFER_BYTES;
    if (!OpenEndpoints()) return false;
    if (!CancelPending()) return false;
    // UAC 2.0 は、口を開く前に周波数を決める。1.0 の周波数はエンドポイントに設定するので、開いてから
    if (!SetInterface(0)) return false;
    if (m_Format.uac2 && !SetRate()) return false;
    if (!SetInterface(m_Format.alternate)) return false;
    if (!m_Format.uac2 && !SetRate()) return false;
    m_ControlMinMs = VOLUME_MIN_MS;
    SetUpVolume(volumeDb);
    if (m_Unresponsive || m_Stuck) return false;
    if (m_Late) CLogger::Get()->Write(From, LogWarning, "slow device: the volume is not set completely");

    m_pSource = source;
    m_pQueued = queued;
    m_pQueuedContext = context;
    m_Pacer.start(m_Format, m_HighSpeed);
    EnterCritical();
    m_Running = true;
    m_GoodAtStart = m_Stats.good;
    m_OutBad = g_Pix68kIsoStats[0].nErrors + g_Pix68kIsoStats[0].nMissed;
    const bool ok = Submit(0, true) && Submit(1, true);
    if (ok) SubmitFeedback();
    else m_Running = false;
    LeaveCritical();
    return ok;
}

void CUsbAudioDevice::Stop() { m_Running = false; }

void CUsbAudioDevice::Park() {
    if (!CancelPending() || !RecoverControl()) return; // 止まった機器では、転送が残っていることがある
    m_Deadline.start(CTimer::GetClockTicks64(), CONTROL_TIMEOUT_MS);
    m_ControlMinMs = REQUIRED_MIN_MS;
    SetInterface(0);
}

CUsbAudioDevice::Stats CUsbAudioDevice::GetStats() const {
    EnterCritical();
    Stats s = m_Stats;
    s.hz = m_Pacer.hz();
    LeaveCritical();
    return s;
}

u32 CUsbAudioDevice::TakeBusyUs() {
    EnterCritical();
    const u32 us = m_Busy.take();
    LeaveCritical();
    return us;
}

// ---------------------------------------------------------------- 転送 (コア 0 の割り込みの中か、割り込みを止めて)

bool CUsbAudioDevice::Submit(unsigned i, bool silent) {
    Transfer& t = m_Out[i];
    const unsigned packets = m_Format.packetsPerSecond * USB_AUDIO_URB_MS / 1000;
    u16 count[USB_AUDIO_MAX_PACKETS];
    unsigned frames = 0;
    for (unsigned p = 0; p < packets; p++) frames += count[p] = (u16)m_Pacer.next();
    const unsigned frameBytes = m_Format.frameBytes();
    if (frames * frameBytes > USB_AUDIO_BUFFER_BYTES) return false;
    if (silent) {
        memset(t.buffer, 0, frames * frameBytes);
    } else {
        m_pSource->readAudio(m_Samples, (int)frames);
        convertUsbAudio(m_Samples, frames, t.buffer, m_Format.channels, m_Format.bytes);
    }
    CUSBRequest* urb = NewRequest(t, m_pOut, frames * frameBytes);
    for (unsigned p = 0; p < packets; p++) urb->AddIsoPacket((u16)(count[p] * frameBytes));
    urb->SetCompletionRoutine(OutDone, &t, this);
    t.frames = frames;
    if (GetHost()->SubmitAsyncRequest(urb)) return true;
    Forget(t);
    return false;
}

void CUsbAudioDevice::OutDone(CUSBRequest* urb, void* param, void* context) {
    CUsbAudioDevice* self = static_cast<CUsbAudioDevice*>(context);
    Transfer* t = static_cast<Transfer*>(param);
    const bool ok = urb->GetStatus() != 0;
    const u32 bad = g_Pix68kIsoStats[0].nErrors + g_Pix68kIsoStats[0].nMissed;
    if (usbAudioTransferGood(ok, bad - self->m_OutBad, urb->GetNumIsoPackets())) self->m_Stats.good++;
    self->m_OutBad = bad;
    Forget(*t);
    const u64 start = CTimer::GetClockTicks64();
    self->m_Stats.completions++;
    self->m_Stats.frames += t->frames;
    if (!ok) self->m_Stats.failures++;
    if (!self->m_Running) return;
    // 出せなければ、終わる転送がなくなり、主ループの UsbAudioRoute が止まったとみなす
    if (self->Submit((unsigned)(t - self->m_Out), false)) {
        const Transfer& other = self->m_Out[(t - self->m_Out) ^ 1];
        self->m_pQueued(self->m_pQueuedContext, t->frames + (other.urb != nullptr ? other.frames : 0));
    }
    self->SubmitFeedback();
    self->m_Busy.add(start, CTimer::GetClockTicks64());
}

// フィードバックは、送る転送が 1 つ終わったとき (7ms ごと) に、前の読み取りが済んでいれば、続けて
// 8ms 分ほどを読む。機器は、答える用意がないときは空のパケットを返すか、答えない
void CUsbAudioDevice::SubmitFeedback() {
    if (m_pFeedback == nullptr || m_In.urb != nullptr) return;
    const unsigned packet = m_pFeedback->GetMaxPacketSize(), bytes = m_Format.feedbackPackets * packet;
    if (bytes == 0 || bytes > USB_AUDIO_FEEDBACK_BYTES) return; // parseUsbAudio() が断っているはず
    memset(m_In.buffer, USB_AUDIO_FEEDBACK_EMPTY, bytes);
    CUSBRequest* urb = NewRequest(m_In, m_pFeedback, bytes);
    for (unsigned p = 0; p < m_Format.feedbackPackets; p++) urb->AddIsoPacket((u16)packet);
    urb->SetCompletionRoutine(FeedbackDone, nullptr, this);
    if (!GetHost()->SubmitAsyncRequest(urb)) Forget(m_In);
}

// 失敗したパケットの値は使わない
void CUsbAudioDevice::FeedbackDone(CUSBRequest*, void*, void* context) {
    CUsbAudioDevice* self = static_cast<CUsbAudioDevice*>(context);
    const u64 bad = self->m_pFeedback->GetXHCIEndpoint()->Pix68kBadPackets();
    Forget(self->m_In);
    if (!self->m_Running) return;
    const u32 raw = usbAudioFeedbackValue(self->m_In.buffer, self->m_pFeedback->GetMaxPacketSize(), self->m_Format.feedbackPackets,
                                          bad, self->m_HighSpeed);
    if (raw == 0) return; // その回は値が届いていない
    if (self->m_Pacer.feedback(raw, usbAudioFeedbackBytes(self->m_HighSpeed))) self->m_Stats.feedbacks++;
    else self->m_Stats.badFeedbacks++;
}

// ---------------------------------------------------------------- 出力先の切り替え (主ループ)

void CUsbAudio::Queued(void* context, unsigned frames) {
    CUsbAudio* self = static_cast<CUsbAudio*>(context);
    if (self->Playing()) self->m_Latency.add(self->m_pFill(self->m_pFillContext) + frames);
}

CUsbAudio::CUsbAudio() {
    g_pPix68kNewUsbAudio = NewDevice;
    m_Volume.setSource(&m_Router.usb);
}

// 音を出している (始めた) 機器の音量。start: 始めたばかりで、まだ音を取り出していない
void CUsbAudio::ApplyVolume(const OutputVolume& volume, bool start) {
    if (!start) m_pActive->UpdateVolume(volume.levelOf(m_VolumeKey, m_QuietDefault));
    u32 gain[2];
    for (int i = 0; i < 2; i++) gain[i] = volume.muted() ? 0 : volumeGain16(m_pActive->SoftVolume(i));
    if (!start) {
        m_Volume.setGain(gain[0], gain[1]);
        return;
    }
    EnterCritical();
    m_Volume.jump(gain[0], gain[1]);
    LeaveCritical();
}

void CUsbAudio::Service(CLogger& logger, bool wanted, const OutputVolume& volume) {
    CUsbAudioDevice* device = CUsbAudioDevice::Current();
    // 外れて消えた機器には触らない (つなぎ直すと番号が変わる)
    if (m_pActive != nullptr && (device == nullptr || device->Serial() != m_ActiveSerial)) m_pActive = nullptr;
    const u64 now = CTimer::GetClockTicks64();
    const void* id = device != nullptr ? (const void*)(uintptr)device->Serial() : nullptr;
    switch (m_Route.poll(now, wanted, id, device != nullptr ? device->GetStats().good : 0)) {
    case UsbAudioRoute::START:
        m_Park.cancel();
        m_VolumeKey = device->VolumeKey();
        m_QuietDefault = device->QuietDefault();
        if (device->Start(&m_Volume, Queued, this, volume.levelOf(m_VolumeKey, m_QuietDefault))) {
            m_pActive = device;
            ApplyVolume(volume, true);
            m_ActiveSerial = device->Serial();
            m_Route.started(CTimer::GetClockTicks64(), device->GoodAtStart());
        } else {
            m_Route.startFailed(CTimer::GetClockTicks64(), device->Stuck());
            m_Park.leaveOpen(device->Serial());
            CString next;
            if (device->Stuck()) next = "unplug it and plug it in again";
            else if (m_Route.gaveUp()) next = "giving up until it is reconnected or usb_audio is turned on again";
            else next.Format("trying again in %u s", m_Route.retrySeconds());
            logger.Write(From, LogWarning, "cannot start %s%s; %s", device->Description(), device->StartError(), (const char*)next);
        }
        break;
    case UsbAudioRoute::SWITCH:
        EnterCritical();
        m_Latency.reset();
        m_Router.setUsb(true);
        LeaveCritical();
        logger.Write(From, LogNotice, "sound: usb, %s", device->Description());
        break;
    case UsbAudioRoute::STOP: {
        const bool playing = m_Router.toUsb();
        EnterCritical();
        m_Router.setUsb(false);
        m_Latency.reset();
        const unsigned dropped = playing ? m_pTrim(m_pFillContext) : 0;
        LeaveCritical();
        const char* why = "turned off";
        if (m_pActive == nullptr) {
            why = "removed";
        } else {
            m_pActive->Stop();
            if (wanted) {
                why = "no sound was sent for 100 ms";
                m_Park.leaveOpen(m_ActiveSerial);
            } else {
                m_Park.request(m_ActiveSerial);
            }
        }
        logger.Write(From, wanted ? LogWarning : LogNotice, "%s: %s%s (%u ms of late sound dropped)", why,
                     playing ? "back to the other output" : "not started",
                     m_Route.gaveUp() ? "; giving up until it is reconnected or usb_audio is turned on again" : "",
                     dropped * 1000 / USB_AUDIO_RATE);
        m_pActive = nullptr;
        break;
    }
    default:
        break;
    }
    if (m_pActive != nullptr) ApplyVolume(volume, false);
    // 止めたあと、出してあった転送が終わったら、機器の口を閉じる
    if (device == nullptr) m_Park.cancel();
    else if (m_Park.poll(wanted, device->Serial(), device->OutPending(), device->FeedbackPending())) device->Park();
}

void CUsbAudio::Report(CLogger& logger) {
    // 前の Service() のあとに外れて消えているかもしれない
    const CUsbAudioDevice* device = CUsbAudioDevice::Current();
    if (m_pActive == nullptr || device != m_pActive || device->Serial() != m_ActiveSerial) return;
    const CUsbAudioDevice::Stats s = m_pActive->GetStats();
    // 数は、この機器をつないでからの合計。packet errors / missed / ring empty は起動からの合計 (送り + フィードバック)
    logger.Write(From, LogNotice,
                 "usb sound: %lu frames in %u transfers, %u failed; packets: %u+%u errors, %u+%u missed; ring empty %u; "
                 "%u Hz, feedback %u used, %u ignored; %u stall(s)",
                 (unsigned long)s.frames, s.completions, s.failures, g_Pix68kIsoStats[0].nErrors, g_Pix68kIsoStats[1].nErrors,
                 g_Pix68kIsoStats[0].nMissed, g_Pix68kIsoStats[1].nMissed, g_Pix68kIsoStats[0].nRingEmpty, s.hz,
                 s.feedbacks, s.badFeedbacks, m_Route.stalls());
    if (!Playing()) return;
    u32 lo, hi;
    EnterCritical();
    m_Latency.takeRange(lo, hi);
    LeaveCritical();
    logger.Write(From, LogNotice, "usb sound delay: %u.%u ms (%u.%u-%u.%u since the last report); interrupt: %u us at most",
                 LatencyUs() / 1000, LatencyUs() / 100 % 10, lo / 1000, lo / 100 % 10, hi / 1000, hi / 100 % 10,
                 m_pActive->TakeBusyUs());
}

#endif
