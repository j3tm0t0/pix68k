// 内蔵の Bluetooth のチップにつながる UART: Pi 5 (#525)。CBtPads の機種ごとの部分 (bt_pads.h)。
//
// Pi 5 の Bluetooth (CYW43455。HCI からは BCM4345C0 に見える) は RP1 ではなく、SoC (BCM2712) の UART につながっている。
// Pi 4 までの PL011 とは別物。Linux の device tree (bcm2712-rpi-5-b.dts の uarta と bluetooth の節) と、ドライバ
// (8250_bcm7271.c、pinctrl-bcm2712.c、gpio-brcmstb.c) で確かめたこと:
// - UART: 0x10_7D50_C000 の 16550 系 (brcm,bcm7271-uart)。レジスタは 4 バイトおきで 32 ビットで読み書きする。
//   クロックは 96MHz (分周 = 96MHz / 16 / 速さ。115200bps は 52、3Mbps は 2)。FIFO は 32 バイト。割り込みは GIC の SPI 276
// - ピン: GPIO 24 RTS、25 CTS、26 TXD、27 RXD (SoC の GPIO。40 ピンのヘッダの GPIO (RP1) とは別なので、CGPIOPin は使えない)。
//   機能の番号とレジスタの位置は SoC の版で違う (C0 / C1: 24 は 3、25〜27 は 4。D0: どれも 4)
// - 電源 (BT_ON): SoC の GPIO 29 を出力にして 1
// - RTS / CTS: チップは RTS が「送ってよい」でないと何も送ってこない。速さを上げたら MCR の AFE (自動のフロー制御) を使う
// ログの UART (3 ピンのコネクタ) は別の UART なので、Bluetooth を使ってもログは止まらない。
#include "bt_pads.h"

#if RASPPI >= 5

#include <circle/bcm2711int.h>
#include <circle/bcm2712.h>
#include <circle/bcmpropertytags.h>
#include <circle/devicetreeblob.h>
#include <circle/synchronize.h>
#include <circle/util.h>
#include <circle/machineinfo.h>
#include <circle/memio.h>
#include <circle/timer.h>

// 16550 のレジスタ (4 バイトおき)
#define BT_UART_BASE (ARM_IO_BASE + 0x150C000)
#define BT_UART_RBR (BT_UART_BASE + 0x00) // 読む: 受信。書く: 送信 (THR)。DLAB のときは分周の下位
#define BT_UART_IER (BT_UART_BASE + 0x04) // DLAB のときは分周の上位
#define BT_UART_FCR (BT_UART_BASE + 0x08) // 読むと IIR
#define BT_UART_LCR (BT_UART_BASE + 0x0C)
#define BT_UART_MCR (BT_UART_BASE + 0x10)
#define BT_UART_LSR (BT_UART_BASE + 0x14)
#define BT_UART_MSR (BT_UART_BASE + 0x18)

namespace {

constexpr unsigned UART_CLOCK_HZ = 96000000;
constexpr unsigned UART_IRQ = GIC_SPI(276);

enum : u32 {
    IER_RDI = 1u << 0,  // 受信 (FIFO がしきい値までたまった、または途切れた)
    IER_RLSI = 1u << 2, // 受信のエラー (あふれなど)
    IIR_NONE = 1u << 0, // 割り込みは出ていない
    IIR_ID_MASK = 0x0E,
    IIR_TIMEOUT = 0x0C, // 受信が途切れた (FIFO に残りがある)
    FCR_ENABLE = 1u << 0,
    FCR_CLEAR_RX = 1u << 1,
    FCR_CLEAR_TX = 1u << 2,
    FCR_TRIGGER_HALF = 2u << 6, // 受信の割り込みは FIFO の 1/2
    LCR_WLEN8 = 3u << 0,
    LCR_DLAB = 1u << 7,
    MCR_RTS = 1u << 1,
    MCR_OUT2 = 1u << 3, // 16550 では割り込みの出力を通す
    MCR_LOOP = 1u << 4,
    MCR_AFE = 1u << 5, // RTS は受信の FIFO の空きで、送信は CTS で、UART が自分で止める
    LSR_DR = 1u << 0,
    LSR_OE = 1u << 1,
    LSR_THRE = 1u << 5,
    LSR_TEMT = 1u << 6,
};

constexpr unsigned PIN_RTS = 24, PIN_CTS = 25, PIN_TXD = 26, PIN_RXD = 27, PIN_BT_ON = 29;
constexpr u32 PULL_NONE = 0, PULL_UP = 2;

bool IsD0() { return CMachineInfo::Get()->GetSoCStepping() >= SoCSteppingD0; }

// ピンの機能を選ぶレジスタ (1 ピン 4 ビット) と、プルアップ / プルダウンのレジスタ (1 ピン 2 ビット) の位置。
// Linux の pinctrl-bcm2712.c の表から、GPIO 24〜29 の分
void MuxPlace(unsigned pin, uintptr* reg, unsigned* shift) {
    if (IsD0()) { // GPIO 24〜31 は 3 番めのレジスタ
        *reg = ARM_PINCTRL1_BASE + 2 * 4;
        *shift = (pin - 24) * 4;
    } else {
        *reg = ARM_PINCTRL1_BASE + (pin / 8) * 4;
        *shift = (pin % 8) * 4;
    }
}

void PadPlace(unsigned pin, uintptr* reg, unsigned* shift) {
    if (IsD0()) { // GPIO 24〜32 は 6 番めのレジスタ
        *reg = ARM_PINCTRL1_BASE + 5 * 4;
        *shift = (pin - 18) * 2;
    } else {
        const unsigned at = pin + 112;
        *reg = ARM_PINCTRL1_BASE + (at / 15) * 4;
        *shift = (at % 15) * 2;
    }
}

void SetMux(unsigned pin, u32 function) {
    uintptr reg;
    unsigned shift;
    MuxPlace(pin, &reg, &shift);
    write32(reg, (read32(reg) & ~(0xFu << shift)) | function << shift);
}

void SetPull(unsigned pin, u32 pull) {
    uintptr reg;
    unsigned shift;
    PadPlace(pin, &reg, &shift);
    write32(reg, (read32(reg) & ~(3u << shift)) | pull << shift);
}

// 調べるとき用: ピンのレジスタの今の値
void PinStatus(CString& out) {
    uintptr mux, pad;
    unsigned shift;
    MuxPlace(PIN_RTS, &mux, &shift);
    PadPlace(PIN_RTS, &pad, &shift);
    out.Format("stepping %x, mux %x, pad %x, iodir %x, data %x", (unsigned)CMachineInfo::Get()->GetSoCStepping(), (unsigned)read32(mux),
               (unsigned)read32(pad), (unsigned)read32(ARM_GPIO1_IODIR0), (unsigned)read32(ARM_GPIO1_DATA0));
}

} // namespace

bool CBtPads::HwSharesLogUart() { return false; }
bool CBtPads::HwAvailable() { return true; }

namespace {

constexpr u32 MCR_RUN = MCR_RTS | MCR_OUT2 | MCR_AFE;
// 今の速さで 2 文字を送るのにかかる時間 (マイクロ秒)。HwInterrupt() の、空の FIFO の扱いで使う
volatile unsigned s_TwoCharsUs = 200;

} // namespace

// LSR を読む。読むと「あふれ」の印が消えるので、どこで読んでも数える
static inline u32 ReadLsr(volatile unsigned& overruns) {
    const u32 lsr = read32(BT_UART_LSR);
    if (lsr & LSR_OE) __atomic_fetch_add(&overruns, 1, __ATOMIC_RELAXED); // 主ループと割り込みの両方から呼ぶ
    return lsr;
}

void CBtPads::HwSetBaud(unsigned baud) {
    // 送っている途中のバイトが終わるのを待つ。相手が CTS で止めたままなら 20 ミリ秒であきらめて替える
    // (呼び出し側は、コマンドの答えを受けてから呼ぶので、ふつうは送るものが残っていない)
    const u64 waitStart = CTimer::GetClockTicks64();
    while (!(ReadLsr(m_Overruns) & LSR_TEMT) && CTimer::GetClockTicks64() - waitStart < 20000) {
    }
    // UART は止めずに、分周だけ替える。DLAB を立てている間は、受信と割り込みの許可のレジスタが分周のレジスタに
    // 入れ替わるので、その間に受信の割り込み (HwInterrupt()) が走らないようにする
    const u32 divisor = (UART_CLOCK_HZ / 16 + baud / 2) / baud;
    EnterCritical(IRQ_LEVEL);
    write32(BT_UART_LCR, LCR_WLEN8 | LCR_DLAB);
    write32(BT_UART_RBR, divisor & 0xFF);
    write32(BT_UART_IER, divisor >> 8);
    write32(BT_UART_LCR, LCR_WLEN8);
    s_TwoCharsUs = 20000000 / baud + 2;
    // RTS も CTS も UART に任せる (AFE)。RTS は、受信の FIFO に空きがある間「送ってよい」になる (こうしないと、チップは何も
    // 送ってこない)。16550 の AFE は RTS と CTS を分けられないので、PL011 版と違い、SETUP_BAUD の間も CTS を見る
    // (Linux も同じ。X68060 では、ROM で動いているチップも CTS を正しく出していた)
    write32(BT_UART_MCR, MCR_RUN);
    LeaveCritical();
}

bool CBtPads::HwWrite(const u8* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        // 相手が CTS で止めていると送信が進まない。いつまでも待たない (1 バイトに 20 ミリ秒まで)
        const u64 start = CTimer::GetClockTicks64();
        while (!(ReadLsr(m_Overruns) & LSR_THRE))
            if (CTimer::GetClockTicks64() - start > 20000) return false;
        write32(BT_UART_RBR, data[i]);
    }
    return true;
}

void CBtPads::HwInterruptStub(void* param) { static_cast<CBtPads*>(param)->HwInterrupt(); }

void CBtPads::HwInterrupt() {
    const u32 iir = read32(BT_UART_FCR);
    if (iir & IIR_NONE) return;
    unsigned head = RingHeadLoad();
    bool any = false;
    for (;;) {
        if (!(ReadLsr(m_Overruns) & LSR_DR)) {
            if (any || (iir & IIR_ID_MASK) != IIR_TIMEOUT) break;
            // 「受信が途切れた」の割り込みなのに FIFO が空のことがある (この UART の癖。Linux の 8250_bcm7271.c の
            // brcmuart_handle_irq() に説明がある)。受信のレジスタを読むと消えるが、読む直前に届いたバイトを捨てないよう、
            // Linux と同じく、RTS でチップを止め、送りかけの文字が届くのを待ってから、もう一度確かめる
            write32(BT_UART_MCR, MCR_RUN & ~MCR_RTS);
            CTimer::SimpleusDelay(s_TwoCharsUs);
            const bool arrived = (ReadLsr(m_Overruns) & LSR_DR) != 0;
            if (!arrived) read32(BT_UART_RBR);
            write32(BT_UART_MCR, MCR_RUN);
            if (!arrived) break;
        }
        if (RingNearlyFull(head)) {
            // 主ループが読んでくれるまで、FIFO に残す。FIFO がたまると、UART が RTS でチップが送るのを止める (AFE)
            write32(BT_UART_IER, 0);
            m_RxPaused = true;
            break;
        }
        RingPut(head, (u8)read32(BT_UART_RBR));
        any = true;
    }
    RingHeadStore(head);
}

// 受信の割り込みは止まっている (IER が 0)。FIFO に残っている分を読んでから戻す
void CBtPads::HwResumeRx() {
    unsigned head = RingHeadLoad();
    bool empty = false;
    while (!RingNearlyFull(head)) {
        if (!(ReadLsr(m_Overruns) & LSR_DR)) {
            empty = true;
            break;
        }
        RingPut(head, (u8)read32(BT_UART_RBR));
    }
    RingHeadStore(head);
    if (!empty) return; // まだいっぱいに近い。止めたままにして、次の Service() でもう一度
    m_RxPaused = false;
    write32(BT_UART_IER, IER_RDI | IER_RLSI);
}

// ファームウェアを読ませただけのチップは、どの Pi 5 でも同じ既定のアドレス (43:45:C0:00:1F:AC) になる。
// Linux と同じく、起動のファームウェアが device tree の bluetooth の節の local-bd-address に入れた値を書く。
// 見つからなければ、有線 LAN の MAC アドレス + 2 (ふつうの Pi 5 では同じ値になる)
const char* CBtPads::HwFirmwareBoard() { return nullptr; }

bool CBtPads::HwAddress(platform::BtAddr* out) {
    const CDeviceTreeBlob* dtb = CMachineInfo::Get()->GetDTB();
    if (dtb != nullptr) {
        static const char* const kPaths[] = {"/soc@107c000000/serial@7d50c000/bluetooth", "/soc/serial@7d50c000/bluetooth"};
        for (const char* path : kPaths) {
            const TDeviceTreeNode* node = dtb->FindNode(path);
            const TDeviceTreeProperty* prop = node ? dtb->FindProperty(node, "local-bd-address") : nullptr;
            if (prop == nullptr || dtb->GetPropertyValueLength(prop) != 6) continue;
            const u8* v = dtb->GetPropertyValue(prop); // 下位のバイトが先 (BtAddr と同じ)
            u8 any = 0;
            for (int i = 0; i < 6; i++) any |= v[i];
            if (any == 0) continue; // ファームウェアが入れていない
            memcpy(out->b, v, 6);
            CLogger::Get()->Write("bt", LogNotice, "Bluetooth: address from the device tree (%s)", path);
            return true;
        }
    }
    CBcmPropertyTags tags;
    TPropertyTagMACAddress mac;
    if (!tags.GetTag(PROPTAG_GET_MAC_ADDRESS, &mac, sizeof mac)) return false;
    u64 value = 0;
    for (int i = 0; i < 6; i++) value = value << 8 | mac.Address[i];
    value += 2;
    for (int i = 0; i < 6; i++) out->b[i] = (u8)(value >> (8 * i)); // BtAddr は下位のバイトが先
    CLogger::Get()->Write("bt", LogNotice, "Bluetooth: no address in the device tree; using the wired MAC address + 2");
    return true;
}

bool CBtPads::HwOpen() {
    const unsigned stepping = CMachineInfo::Get()->GetSoCStepping();
    CString before;
    PinStatus(before);
    // ピンのレジスタの位置が分かっているのは C0 / C1 (0x20、0x21) と D0 (0x30)。知らない版では何も書かない
    if (stepping != 0x20 && stepping != SoCSteppingC1 && stepping != SoCSteppingD0) {
        m_pLogger->Write("bt", LogWarning, "Bluetooth: unknown SoC stepping (%s)", (const char*)before);
        return false;
    }
    // BT_ON はいったん 0 (切) にする。再起動の直後は 0 になっている
    write32(ARM_GPIO1_DATA0, read32(ARM_GPIO1_DATA0) & ~BIT(PIN_BT_ON));
    SetMux(PIN_BT_ON, 0);
    write32(ARM_GPIO1_IODIR0, read32(ARM_GPIO1_IODIR0) & ~BIT(PIN_BT_ON));
    // 電源を入れる間は、RTS を「待て」にしておく (下の説明を参照)
    write32(BT_UART_IER, 0);
    write32(BT_UART_MCR, MCR_OUT2);
    // UART のピン: C0 / C1 では RTS だけ機能の番号が違う
    SetMux(PIN_RTS, IsD0() ? 4 : 3);
    SetMux(PIN_CTS, 4);
    SetMux(PIN_TXD, 4);
    SetMux(PIN_RXD, 4);
    SetPull(PIN_RTS, PULL_NONE);
    SetPull(PIN_CTS, PULL_UP);
    SetPull(PIN_TXD, PULL_NONE);
    SetPull(PIN_RXD, PULL_UP);

    // チップの電源を入れる。このチップは、電源が入るときに RTS (チップから見た CTS) が「送ってよい」になっていると、
    // HCI Reset にしか答えない状態で立ち上がる (X68060 で確かめた。Linux の hci_bcm.c の drive_rts_on_open も同じ対処)。
    // RTS を「待て」にしたまま電源を入れ、立ち上がるのを 100 ミリ秒待ってから、RTS を「送ってよい」にする
    CTimer::SimpleMsDelay(20);
    write32(ARM_GPIO1_DATA0, read32(ARM_GPIO1_DATA0) | BIT(PIN_BT_ON));
    CTimer::SimpleMsDelay(100);
    write32(BT_UART_FCR, FCR_ENABLE | FCR_CLEAR_RX | FCR_CLEAR_TX | FCR_TRIGGER_HALF);
    read32(BT_UART_LSR); // たまっていたエラーを消す
    read32(BT_UART_MSR);
    HwSetBaud(SETUP_BAUD); // ここで RTS が「送ってよい」になる
    if (!m_IrqConnected) {
        m_pInterrupt->ConnectIRQ(UART_IRQ, HwInterruptStub, this);
        m_IrqConnected = true;
    }
    write32(BT_UART_IER, IER_RDI | IER_RLSI);
    CString after, uart;
    PinStatus(after);
    HwStatus(uart);
    m_pLogger->Write("bt", LogNotice, "Bluetooth: starting (before: %s)", (const char*)before);
    m_pLogger->Write("bt", LogNotice, "Bluetooth: starting (now: %s, %s)", (const char*)after, (const char*)uart);
    return true;
}

// 調べるときのための、UART のレジスタの値
void CBtPads::HwStatus(CString& out) {
    out.Format("IER %x, LCR %x, MCR %x, LSR %x, MSR %x", (unsigned)read32(BT_UART_IER), (unsigned)read32(BT_UART_LCR),
               (unsigned)read32(BT_UART_MCR), (unsigned)ReadLsr(m_Overruns), (unsigned)read32(BT_UART_MSR));
}

#endif
