// 内蔵の Bluetooth のチップにつながる UART: Pi 3 / Pi 4 / Pi 400 / Zero 2 W (#525)。CBtPads の機種ごとの部分 (bt_pads.h)。
//
// PL011 (UART0) を GPIO 32 / 33 (TXD / RXD) と 30 / 31 (CTS / RTS) に出す。GPIO 14 / 15 にも同じ UART0 が出ている
// (シリアルのログ) ので、そちらは入力に戻す。呼び出し側が、先にログを UART に出すのをやめておくこと。
// チップの BT_ON は、ファームウェアの拡張 GPIO 0 (プロパティタグ)。Zero 2 W だけは SoC の GPIO 42。
//
// Pi 3 系 (#553): 3B+、3A+、Zero 2 W は Pi 4 と同じ配線 (CTS / RTS あり、3Mbps)。3B だけは CTS / RTS がつながっていない
// (Linux の device tree の uart0_pins が GPIO 32 / 33 の 2 本だけで、max-speed は 921600)。3B は 921600bps、フロー制御なしで使う。
// チップは BCM43430A1 (3B、Zero 2 W の一部)、BCM43430B0 (Zero 2 W の一部)、BCM4345C0 (3B+、3A+)。どれもファームウェアを
// 読ませると既定のアドレスになるので、アドレスを書く (HwAddress())。
#include "bt_pads.h"

#if RASPPI <= 4

#include <circle/bcm2835.h>
#include <circle/bcmpropertytags.h>
#include <circle/logger.h>
#include <circle/machineinfo.h>
#include <circle/memio.h>
#include <circle/string.h>
#include <circle/timer.h>

// PL011 のレジスタ (UART0)
#define BT_UART_BASE (ARM_IO_BASE + 0x201000)
#define BT_UART_DR (BT_UART_BASE + 0x00)
#define BT_UART_FR (BT_UART_BASE + 0x18)
#define BT_UART_IBRD (BT_UART_BASE + 0x24)
#define BT_UART_FBRD (BT_UART_BASE + 0x28)
#define BT_UART_LCRH (BT_UART_BASE + 0x2C)
#define BT_UART_CR (BT_UART_BASE + 0x30)
#define BT_UART_IFLS (BT_UART_BASE + 0x34)
#define BT_UART_IMSC (BT_UART_BASE + 0x38)
#define BT_UART_MIS (BT_UART_BASE + 0x40)
#define BT_UART_ICR (BT_UART_BASE + 0x44)

enum : u32 {
    FR_BUSY = 1u << 3,
    FR_RXFE = 1u << 4,
    FR_TXFF = 1u << 5,
    LCRH_FEN = 1u << 4,
    LCRH_WLEN8 = 3u << 5,
    CR_UARTEN = 1u << 0,
    CR_TXE = 1u << 8,
    CR_RXE = 1u << 9,
    CR_RTSEN = 1u << 14, // 受信の FIFO がたまったら、RTS で相手を止める
    CR_CTSEN = 1u << 15, // 相手が CTS で止めている間は送らない
    INT_RX = 1u << 4,
    INT_RT = 1u << 6, // 受信が途切れた (FIFO に残りがある)
    INT_OE = 1u << 10,
    DR_OE = 1u << 11,
};

bool CBtPads::HwSharesLogUart() { return true; }

// Pi 3 のカーネルで、内蔵の Bluetooth がある機種か
static bool IsPi3WithBt() {
#if RASPPI == 3
    switch (CMachineInfo::Get()->GetMachineModel()) {
    case MachineModel3B:
    case MachineModel3BPlus:
    case MachineModel3APlus:
    case MachineModelZero2W: return true;
    default: return false;
    }
#else
    return false;
#endif
}

// CTS / RTS がチップにつながっているか (Pi 3B だけつながっていない)
static bool HasFlowControl() {
#if RASPPI == 3
    return CMachineInfo::Get()->GetMachineModel() != MachineModel3B;
#else
    return true;
#endif
}

// HwOpen() で決める (割り込みの中で機種を調べない)
static bool s_Flow = true;

// Pi 4 のカーネルは、確かめた Pi 400 と同じ配線の機種に出す。Pi 3 のカーネルは 3B / 3B+ / 3A+ / Zero 2 W (#553)
bool CBtPads::HwAvailable() { return RASPPI == 4 || IsPi3WithBt(); }

// Zero 2 W の BCM43430A1 は、Linux が機種ごとのファイル (BCM43430A1.raspberrypi,model-zero-2-w.hcd) を読む。
// 中身が 3B の BCM43430A1.hcd と違う。BCM43430B0 の機種ごとのファイルは汎用のものと同じ
const char* CBtPads::HwFirmwareBoard() {
#if RASPPI == 3
    if (CMachineInfo::Get()->GetMachineModel() == MachineModelZero2W) return "raspberrypi,model-zero-2-w";
#endif
    return nullptr;
}

static void SetPower(bool on) {
    CBcmPropertyTags tags;
    TPropertyTagGPIOState state;
    state.nGPIO = EXP_GPIO_BASE + 0;
    state.nState = on ? 1 : 0;
    tags.GetTag(PROPTAG_SET_SET_GPIO_STATE, &state, sizeof state, 8);
}

void CBtPads::HwSetBaud(unsigned baud) {
    const unsigned clock = CMachineInfo::Get()->GetClockRate(CLOCK_ID_UART);
    // 分周 = クロック / (16 × 速さ)。小数部は 1/64 の単位
    const u64 div64 = ((u64)clock * 4 + baud / 2) / baud;
    // RTS は、受信の FIFO に空きがある間「送ってよい」にする (こうしないと、チップは何も送ってこない)。
    // CTS を見て送るのを止めるのは、速さを上げているときだけにする
    // CTS がつながっていない機種 (Pi 3B) では、いつも見ない
    const u32 cr = CR_UARTEN | CR_TXE | CR_RXE | CR_RTSEN | (baud != SETUP_BAUD && s_Flow ? CR_CTSEN : 0);
    // 送っている途中のバイトが終わるのを待つ
    for (unsigned i = 0; i < 100000 && (read32(BT_UART_FR) & FR_BUSY); i++) {
    }
    if (read32(BT_UART_CR) & CR_UARTEN) {
        // 動いている UART は止めずに、分周だけ替える (LCRH を書くと新しい分周が使われる)。止めて入れ直すと、TXD に
        // 短いパルスが出て、チップがそれをバイトの始まりと読み、次のコマンドを取りこぼすことがあった
        write32(BT_UART_IBRD, (u32)(div64 >> 6));
        write32(BT_UART_FBRD, (u32)(div64 & 63));
        write32(BT_UART_LCRH, LCRH_WLEN8 | LCRH_FEN);
        write32(BT_UART_CR, cr);
        return;
    }
    write32(BT_UART_LCRH, 0);
    write32(BT_UART_IBRD, (u32)(div64 >> 6));
    write32(BT_UART_FBRD, (u32)(div64 & 63));
    write32(BT_UART_LCRH, LCRH_WLEN8 | LCRH_FEN);
    write32(BT_UART_ICR, 0x7FF);
    write32(BT_UART_CR, cr);
}

bool CBtPads::HwWrite(const u8* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        // 相手が CTS で止めていると FIFO が空かない。いつまでも待たない (1 バイトに 20 ミリ秒まで)
        const u32 start = CTimer::Get()->GetClockTicks();
        while (read32(BT_UART_FR) & FR_TXFF)
            if (CTimer::Get()->GetClockTicks() - start > 20000) return false;
        write32(BT_UART_DR, data[i]);
    }
    return true;
}

void CBtPads::HwInterruptStub(void* param) { static_cast<CBtPads*>(param)->HwInterrupt(); }

void CBtPads::HwInterrupt() {
    const u32 mis = read32(BT_UART_MIS);
    if ((mis & (INT_RX | INT_RT | INT_OE)) == 0) return; // ほかの UART の割り込み (Pi 4 は UART2-5 と同じ番号)
    write32(BT_UART_ICR, mis);
    if (mis & INT_OE) m_Overruns = m_Overruns + 1;
    unsigned head = RingHeadLoad();
    while (!(read32(BT_UART_FR) & FR_RXFE)) {
        // フロー制御のない機種 (Pi 3B) は止めても FIFO があふれるだけなので、読み続ける (リングが満杯なら RingPut() が捨てて数える)
        if (s_Flow && RingNearlyFull(head)) {
            // 主ループが読んでくれるまで、FIFO に残す。FIFO がいっぱいになると、RTS でチップが送るのを止める
            write32(BT_UART_IMSC, 0);
            m_RxPaused = true;
            break;
        }
        const u32 dr = read32(BT_UART_DR);
        if (dr & DR_OE) m_Overruns = m_Overruns + 1;
        RingPut(head, (u8)dr);
    }
    RingHeadStore(head);
}

// 受信の割り込みは止まっている (IMSC が 0) ので、ここで FIFO に残っている分を読んでから戻す。PL011 の受信の割り込みは、
// FIFO の水位がしきい値を下から上へ超えたときに立つので、しきい値より上のまま割り込みを戻しただけでは、入らないことがある
void CBtPads::HwResumeRx() {
    unsigned head = RingHeadLoad();
    while (!(read32(BT_UART_FR) & FR_RXFE) && !RingNearlyFull(head)) {
        const u32 dr = read32(BT_UART_DR);
        if (dr & DR_OE) m_Overruns = m_Overruns + 1;
        RingPut(head, (u8)dr);
    }
    RingHeadStore(head);
    if (!(read32(BT_UART_FR) & FR_RXFE)) return; // まだいっぱいに近い。止めたままにして、次の Service() でもう一度
    m_RxPaused = false;
    write32(BT_UART_ICR, INT_RX | INT_RT);
    write32(BT_UART_IMSC, INT_RX | INT_RT | INT_OE);
}

bool CBtPads::HwOpen() {
    s_Flow = HasFlowControl();
    // チップとの速さ。CTS / RTS が無い Pi 3B は、Linux と同じ 921600bps
    m_Baud = s_Flow ? 3000000 : 921600;
    // GPIO 14 / 15 にも UART0 が出ている。受信が 2 つのピンから入らないよう、入力に戻す
    m_Pins[0].AssignPin(14);
    m_Pins[0].SetMode(GPIOModeInput);
    m_Pins[1].AssignPin(15);
    m_Pins[1].SetMode(GPIOModeInput);
    // チップへの配線: GPIO 30 CTS、31 RTS、32 TXD、33 RXD (どれも ALT3)。Pi 3B は 32 / 33 だけ
    static const struct {
        unsigned pin;
        TGPIOPullMode pull;
    } kPins[4] = {{30, GPIOPullModeUp}, {31, GPIOPullModeOff}, {32, GPIOPullModeOff}, {33, GPIOPullModeUp}};
    for (int i = s_Flow ? 0 : 2; i < 4; i++) {
        m_Pins[2 + i].AssignPin(kPins[i].pin);
        m_Pins[2 + i].SetMode(GPIOModeAlternateFunction3);
        m_Pins[2 + i].SetPullMode(kPins[i].pull);
    }
    write32(BT_UART_IMSC, 0);
    HwSetBaud(SETUP_BAUD);
    // 受信は FIFO の半分 (フロー制御のない Pi 3B は 1/4。割り込みが遅れてもあふれるまでの余裕を増やす)、
    // 送信は 1/8 で割り込み (送信の割り込みは使わない)
    write32(BT_UART_IFLS, (s_Flow ? 2u : 1u) << 3 | 0);
    write32(BT_UART_IMSC, INT_RX | INT_RT | INT_OE);
    if (!m_IrqConnected) {
        m_pInterrupt->ConnectIRQ(ARM_IRQ_UART, HwInterruptStub, this);
        m_IrqConnected = true;
    }
    // チップの電源 (BT_ON) は入れ直さない。Pi 400 で入れ直すと、HCI Reset には答えるが、ほかのコマンドに答えなくなった。
    // 入っていなかったときのために「入」にはしておく (Service() が、少し待ってから話しかける)
    SetPower(true);
#if RASPPI == 3
    // Zero 2 W の BT_ON は、拡張 GPIO でなく SoC の GPIO 42 (Linux の device tree の shutdown-gpios)。ほかと同じく入れ直さず「入」にする
    if (CMachineInfo::Get()->GetMachineModel() == MachineModelZero2W) {
        // 向きを変えずに出力の値を High にしてから (GPSET1 の bit 10)、出力にする。いったん入力にしたり、Low のまま出力に
        // したりすると、電源を切らずに再起動したときに動いているチップがリセットされ、読んであるファームウェアが消える
        write32(ARM_GPIO_GPSET0 + 4, 1u << (42 - 32));
        m_Pins[6].AssignPin(42);
        m_Pins[6].SetMode(GPIOModeOutput, FALSE);
    }
#endif
    m_pLogger->Write("bt", LogNotice, "Bluetooth: starting (UART clock %u Hz, %u bps, %s)", CMachineInfo::Get()->GetClockRate(CLOCK_ID_UART),
                     m_Baud, s_Flow ? "RTS/CTS" : "no flow control");
    return true;
}

// Pi 400 のチップは、ファームウェアを読ませたあと固有のアドレスを持っていた。Pi 4 のカーネルでは書かない。
// Pi 3 系は、ファームウェアを読ませると既定のアドレス (43:43:A1:12:1F:AC など) になるので書く (#553)。Linux は起動の
// ファームウェアが device tree に入れた local-bd-address を使うが、Pi 3 の Circle は device tree を読まない (GetDTB() は
// Pi 4 から)。起動のファームウェアと同じ式で、有線の MAC アドレスから作る (platform::btPi3AddressFromMac())
bool CBtPads::HwAddress(platform::BtAddr* out) {
    if (!IsPi3WithBt()) return false;
    CBcmPropertyTags tags;
    TPropertyTagMACAddress mac;
    if (!tags.GetTag(PROPTAG_GET_MAC_ADDRESS, &mac, sizeof mac)) {
        CLogger::Get()->Write("bt", LogWarning, "Bluetooth: no MAC address; the chip keeps its default address");
        return false;
    }
    *out = platform::btPi3AddressFromMac(mac.Address);
    CLogger::Get()->Write("bt", LogNotice, "Bluetooth: address from the MAC address");
    return true;
}

// 調べるときのための、UART のレジスタの値
void CBtPads::HwStatus(CString& out) { out.Format("FR %x, CR %x", (unsigned)read32(BT_UART_FR), (unsigned)read32(BT_UART_CR)); }

#endif
