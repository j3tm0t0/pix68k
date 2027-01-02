#!/bin/sh
# Argon ONE UP の USB 2.0 の口の書き換え (tools/circle_dwc2.patch、#797) の、メモリの扱いを調べる。書き換えた Circle のコードを取り出し、
# 偽物の装置につないで動かす。
# - 転送 (CDWHCITransferStageData): DMA には転送ごとに取ったバッファだけを使い、読めた分だけを頼んだ側に写す。取り消した転送に
#   あとから DMA が書いても、頼んだ側のバッファ (スタックのこともある) は壊れない
#   バッファは使い回し、転送を繰り返してもヒープは減らない。メモリがなければ、0 番地に書かずに止まる。
#   長さのレジスタに入らない転送は、確保の前に止まる
# - USB マウス: レポート記述子の項目がレポートより多くても、レポートの外を読まない。ふつうのマウスは今までどおり読める
#   使い方: tests/tools/circle_dwc2_transfer_test.sh <リポジトリの場所> [C++ のコンパイラ]
# submodule の external/circle か patch コマンドがなければ飛ばす (77)
set -u
ROOT=$1
CXX=${2:-c++}
C=$ROOT/external/circle
[ -f "$C/lib/usb/usbmouse.cpp" ] || { echo "skip: external/circle がない"; exit 77; }
command -v patch >/dev/null 2>&1 || { echo "skip: patch コマンドがない"; exit 77; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
for f in lib/usb/usbmouse.cpp lib/usb/dwhcixferstagedata.cpp include/circle/usb/dwhcixferstagedata.h; do
  mkdir -p "$T/$(dirname "$f")"
  cp "$C/$f" "$T/$f"
  awk -v f="$f" '/^--- a\// { on = $0 == "--- a/" f } on' "$ROOT/tools/circle_dwc2.patch" > "$T/one.patch"
  [ -s "$T/one.patch" ] || { echo "NG: $f の書き換えがない"; exit 1; }
  (cd "$T" && patch -p1 -s -F0 < one.patch) || { echo "NG: $f の書き換えが当たらない"; exit 1; }
done
grep '^#include' -v "$T/lib/usb/dwhcixferstagedata.cpp" > "$T/stage.inc"
grep '^#include' -v "$T/include/circle/usb/dwhcixferstagedata.h" > "$T/stage_h.inc"
{ grep '^#include' -v "$C/include/circle/heapallocator.h"; grep '^#include' -v "$C/lib/heapallocator.cpp"; } > "$T/heap.inc"
grep '^#include' -v "$C/include/circle/usb/dwhci.h" > "$T/dwhci.inc"
grep '^#include' -v "$C/include/circle/usb/usbmouse.h" | awk '/^enum TMouseReportType/ { on = 1 } /^class / { exit } on' > "$T/mouse_h.inc"
{ grep '^#define HID_' "$T/lib/usb/usbmouse.cpp"
  awk '/^(u32 CUSBMouseDevice::ExtractUnsigned|s32 CUSBMouseDevice::ExtractSigned|void CUSBMouseDevice::DecodeReport)/ { on = 1 } on { print } $0 == "}" { on = 0 }' "$T/lib/usb/usbmouse.cpp"
} > "$T/mouse.inc"

cat > "$T/main.cpp" <<'H'
#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <vector>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int32_t s32; typedef uintptr_t uintptr;
typedef bool boolean;
#define TRUE true
#define FALSE false
#define DECLARE_CLASS_ALLOCATOR
#define IMPLEMENT_CLASS_ALLOCATOR(c)
#define DMA_BUFFER(type, name, num) alignas(64) type name[64 / sizeof(type)]
#define ARM_USB_BASE 0
#define HEAP_DMA30 0
#define AARCH 64
#define PACKED __attribute__((packed))
#define ASSERT_STATIC(c) static_assert(c, #c)
#define DATA_CACHE_LINE_LENGTH_MAX 64
#define HEAP_BLOCK_BUCKET_SIZES 0x40, 0x400, 0x1000, 0x4000, 0x10000, 0x40000, 0x80000
#define MSEC2HZ(ms) (ms)
#define USB_TIMEOUT_NONE 0
struct CTimer {
    static CTimer* Get() { static CTimer t; return &t; }
    unsigned GetTicks() { return 0; }
};
enum { LogPanic, LogWarning };
struct Halted {}; // 本物の LogPanic は全部のコアを止め、戻らない
static const char FromUSBMouse[] = "umouse";
struct CLogger {
    static CLogger* Get() { static CLogger l; return &l; }
    void Write(const char*, int level, const char*, ...) { WriteNoAlloc(nullptr, level, nullptr); }
    void WriteNoAlloc(const char*, int level, const char*) {
        if (level == LogPanic) throw Halted();
    }
};
struct CSpinLock {
    void Acquire() {}
    void Release() {}
};
#include "heap.inc"
static CHeapAllocator g_heap; // Circle の本物
static u8* g_dma;             // 最後に取った、DMA に渡すバッファ
struct CMemorySystem {
    static void* HeapAllocate(size_t n, int) { return g_dma = (u8*)g_heap.Allocate(n); }
    static void HeapFree(void* p) { g_heap.Free(p); }
};
enum TUSBPID { USBPIDSetup, USBPIDData0, USBPIDData1, USBPIDData2, USBPIDMData };
enum TUSBSpeed { USBSpeedLow, USBSpeedFull, USBSpeedHigh };
enum TEndpointType { EndpointTypeControl, EndpointTypeBulk, EndpointTypeInterrupt, EndpointTypeIsochronous };
enum TUSBError { USBErrorStall, USBErrorTransaction, USBErrorBabble, USBErrorFrameOverrun, USBErrorDataToggle, USBErrorHostBus,
                 USBErrorSplit, USBErrorTimeout, USBErrorAborted, USBErrorUnknown };
struct TSetupData { u8 b[8]; };
struct CUSBDevice {
    bool split = false;
    TUSBSpeed GetSpeed() { return USBSpeedHigh; }
    bool IsSplit() { return split; }
    u8 GetAddress() { return 1; }
    u8 GetHubAddress() { return 1; }
    u8 GetHubPortNumber() { return 1; }
};
struct CUSBEndpoint {
    CUSBDevice dev;
    TUSBPID pid = USBPIDData1;
    u32 max = 8;
    CUSBDevice* GetDevice() { return &dev; }
    u32 GetMaxPacketSize() { return max; }
    TUSBPID GetNextPID(bool) { return pid; }
    TEndpointType GetType() { return EndpointTypeControl; }
    u8 GetNumber() { return 0; }
    void SkipPID(unsigned, bool) {}
};
struct CUSBRequest {
    CUSBEndpoint* ep;
    void* buf;
    u32 len;
    TSetupData setup{};
    CUSBEndpoint* GetEndpoint() { return ep; }
    TSetupData* GetSetupData() { return &setup; }
    void* GetBuffer() { return buf; }
    u32 GetBufLen() { return len; }
    unsigned GetNumIsoPackets() { return 0; }
    u16 GetIsoPacketSize(unsigned) { return 0; }
    bool IsCompleteOnNAK() { return false; }
};
struct CDWHCIFrameScheduler { virtual ~CDWHCIFrameScheduler() {} };
struct CDWHCIFrameSchedulerIsochronous : CDWHCIFrameScheduler { CDWHCIFrameSchedulerIsochronous(bool) {} };
struct CDWHCIFrameSchedulerPeriodic : CDWHCIFrameScheduler {};
struct CDWHCIFrameSchedulerNonPeriodic : CDWHCIFrameScheduler {};
struct CDWHCIFrameSchedulerNoSplit : CDWHCIFrameScheduler { CDWHCIFrameSchedulerNoSplit(bool) {} };
#include "dwhci.inc"
#include "stage_h.inc"
#include "stage.inc"

#include "mouse_h.inc"
struct CUSBMouseDevice {
    u8* m_pHIDReportDescriptor;
    u16 m_usReportDescriptorLength;
    TMouseReport m_MouseReport{};
    void DecodeReport(void);
    u32 ExtractUnsigned(const void*, u32, u32);
    s32 ExtractSigned(const void*, u32, u32);
};
#include "mouse.inc"

static int fails;
static void check(bool b, const char* what) {
    printf("%s: %s\n", b ? "ok" : "NG", what);
    if (!b) fails++;
}
static CUSBMouseDevice mouse(std::vector<u8>& d) {
    CUSBMouseDevice m;
    m.m_pHIDReportDescriptor = d.data();
    m.m_usReportDescriptorLength = (u16)d.size();
    m.DecodeReport();
    return m;
}
static bool inside(const CUSBMouseDevice& m) {
    for (const TMouseReportItem& i : m.m_MouseReport.items)
        if (i.bitSize != 0 && (u64)i.bitOffset + i.bitSize > m.m_MouseReport.byteSize * 8ull) return false;
    return true;
}
alignas(64) static u8 g_memory[0x200000];
static u8 big[0x80000];
static void setupHeap(size_t size, size_t reserve) { // 返したバッファの一覧も空にする
    g_heap.~CHeapAllocator();
    new (&g_heap) CHeapAllocator;
    g_heap.Setup((uintptr)g_memory, size, reserve);
}
static bool halts(CUSBRequest& r) {
    try {
        CDWHCITransferStageData s(0, &r, TRUE, FALSE, USB_TIMEOUT_NONE);
    } catch (Halted) {
        return true;
    }
    return false;
}
int main() {
    setupHeap(sizeof g_memory, 0x1000);
    CUSBEndpoint ep;
    alignas(64) u8 buf[64];
    { // 18 バイトを 8 バイトずつ読む (split は 1 回に 1 パケット)
        ep.dev.split = true;
        memset(buf, 0xee, sizeof buf);
        CUSBRequest r{&ep, buf, 18};
        CDWHCITransferStageData s(0, &r, TRUE, FALSE, USB_TIMEOUT_NONE);
        u8* dma = g_dma;
        check(dma != buf, "DMA には頼んだ側のバッファを渡さない");
        for (int i = 0; i < 18; i++) dma[i] = (u8)(i + 1);
        s.SetSplitComplete(FALSE);
        s.TransactionComplete(0, 1, 8); // start split: まだ何も読めていない
        check(buf[0] == 0xee, "読めていない間は写さない");
        s.SetSplitComplete(TRUE);
        s.TransactionComplete(0, 0, 0);
        check(buf[7] == 8 && buf[8] == 0xee, "読めた分だけを写す");
        s.TransactionComplete(0, 0, 0);
        s.TransactionComplete(0, 0, 0);
        bool ok = true;
        for (int i = 0; i < 18; i++) ok &= buf[i] == i + 1;
        check(ok && buf[18] == 0xee && s.IsStageComplete() && s.GetResultLen() == 18, "分けて読んでも全部そろう");
        ep.dev.split = false;
    }
    { // 短い答え
        memset(buf, 0xee, sizeof buf);
        CUSBRequest r{&ep, buf, 64};
        CDWHCITransferStageData s(0, &r, TRUE, FALSE, USB_TIMEOUT_NONE);
        memset(g_dma, 0x55, 64);
        s.TransactionComplete(0, 7, 61);
        check(buf[2] == 0x55 && buf[3] == 0xee && s.GetResultLen() == 3, "短い答えは、その長さだけを写す");
    }
    { // 書くときと、setup
        for (int i = 0; i < 16; i++) buf[i] = (u8)(0x40 + i);
        CUSBRequest r{&ep, buf, 16};
        CDWHCITransferStageData s(0, &r, FALSE, FALSE, USB_TIMEOUT_NONE);
        check(memcmp(g_dma, buf, 16) == 0, "送るものを写す");
        memset(g_dma, 0, 16);
        s.TransactionComplete(0, 0, 0);
        check(buf[0] == 0x40, "送ったあと、頼んだ側には書かない");
        ep.pid = USBPIDSetup;
        r.setup.b[0] = 0x80;
        r.setup.b[7] = 0x12;
        CDWHCITransferStageData t(0, &r, FALSE, FALSE, USB_TIMEOUT_NONE);
        check(g_dma[0] == 0x80 && g_dma[7] == 0x12, "setup を写す");
        ep.pid = USBPIDData1;
    }
    { // 取り消したあとに DMA が書く
        memset(buf, 0xee, sizeof buf);
        CUSBRequest r{&ep, buf, 8};
        auto* s = new CDWHCITransferStageData(0, &r, TRUE, FALSE, USB_TIMEOUT_NONE);
        u8* dma = s->DetachBuffer();
        delete s;
        memset(dma, 0x77, 8);
        check(dma == g_dma && buf[0] == 0xee, "取り消した転送に DMA が書いても、頼んだ側は壊れない");
        CMemorySystem::HeapFree(dma);
    }
    // 同時に 64 個 (この口の上限) の転送と、遅れて返す 16 個を、ヒープの枠ごとに繰り返す
    struct { u32 min, max, block; } const sizes[] = {{1, 64, 0x40}, {65, 65, 0x400}, {0x400, 0x400, 0x400}, {0x1000, 0x1000, 0x1000}};
    for (const auto& z : sizes) {
        setupHeap(sizeof g_memory, 0x1000);
        CDWHCITransferStageData* s[64] = {};
        u8* late[16] = {};
        size_t first = 0, last = 0;
        const size_t before = g_heap.GetFreeSpace();
        for (int round = 0; round < 1000; round++) {
            for (int i = 0; i < 64; i++) {
                CUSBRequest r{&ep, big, z.min + (round * 7 + i) % (z.max - z.min + 1)};
                s[i] = new CDWHCITransferStageData(0, &r, TRUE, FALSE, USB_TIMEOUT_NONE);
            }
            for (int i = 0; i < 16; i++) {
                CMemorySystem::HeapFree(late[i]); // 本物では StartChannel() が返す
                late[i] = s[(round + i) % 64]->DetachBuffer();
            }
            for (auto* p : s) delete p;
            last = g_heap.GetFreeSpace();
            if (round == 1) first = last;
        }
        printf("%u〜%u バイト\n", z.min, z.max);
        check(first == last, "転送を繰り返しても、ヒープは減らない");
        check(before - last <= 80 * (64 + z.block), "同時に使うのは 80 個分まで");
        for (u8* p : late) CMemorySystem::HeapFree(p);
    }
    { // 長さのレジスタに入る上限ちょうどと、上限 + 1
        setupHeap(sizeof g_memory, 0x1000);
        CUSBRequest r{&ep, big, 0x7ffff};
        check(!halts(r), "上限ちょうどの転送は止めない");
        const size_t left = g_heap.GetFreeSpace();
        check(!halts(r) && g_heap.GetFreeSpace() == left, "上限ちょうどのバッファも使い回す");
        g_dma = nullptr;
        r.len = 0x80000;
        check(halts(r) && g_dma == nullptr && g_heap.GetFreeSpace() == left, "上限を超える転送は、確保の前に止まる");
    }
    { // ふつうのマウス: 3 ボタン、X / Y / ホイール
        std::vector<u8> d = {0x05, 1, 9, 2, 0xa1, 1, 9, 1, 0xa1, 0, 5, 9, 0x19, 1, 0x29, 3, 0x15, 0, 0x25, 1, 0x95, 3, 0x75, 1, 0x81, 2,
                             0x95, 1, 0x75, 5, 0x81, 1, 5, 1, 9, 0x30, 9, 0x31, 9, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 8, 0x95, 3, 0x81, 6, 0xc0, 0xc0};
        CUSBMouseDevice m = mouse(d);
        const TMouseReportItem* i = m.m_MouseReport.items;
        std::vector<u8> r = {5, 0xfe, 3, 0xff};
        check(m.m_MouseReport.byteSize == 4 && i[MouseItemButtons].bitSize == 3 &&
                  m.ExtractUnsigned(r.data(), i[MouseItemButtons].bitOffset, i[MouseItemButtons].bitSize) == 5 &&
                  m.ExtractSigned(r.data(), i[MouseItemXAxis].bitOffset, i[MouseItemXAxis].bitSize) == -2 &&
                  m.ExtractSigned(r.data(), i[MouseItemYAxis].bitOffset, i[MouseItemYAxis].bitSize) == 3 &&
                  m.ExtractSigned(r.data(), i[MouseItemWheel].bitOffset, i[MouseItemWheel].bitSize) == -1,
              "ふつうのマウスを読める");
    }
    { // X と Y があるのに 1 つ分の長さしかない
        std::vector<u8> d = {5, 1, 9, 2, 0xa1, 1, 9, 1, 9, 0x30, 9, 0x31, 0x75, 8, 0x95, 1, 0x81, 6, 0xc0};
        CUSBMouseDevice m = mouse(d);
        check(m.m_MouseReport.byteSize == 1 && m.m_MouseReport.items[MouseItemXAxis].bitSize == 8 &&
                  m.m_MouseReport.items[MouseItemYAxis].bitSize == 0 && inside(m),
              "レポートより多い項目は読まない");
    }
    { // 長さの掛け算があふれる
        std::vector<u8> d = {5, 1, 9, 2, 0xa1, 1, 9, 1, 9, 0x30, 9, 0x31, 0x77, 0, 0, 0, 0x40, 0x95, 4, 0x81, 6, 0x75, 8, 0x95, 1, 0x81, 6, 0xc0};
        check(mouse(d).m_MouseReport.byteSize == 0, "長すぎるレポートの装置は使わない");
    }
    { // メモリがない。1 回目は Circle が止める。2 回目からは 0 が返るので、自分で止める
        setupHeap(0x1000, 0x1000);
        CUSBRequest r{&ep, big, 0x1000};
        check(halts(r), "メモリがなければ止まる");
        setupHeap(0x1000, 0);
        check(g_heap.Allocate(0x1000) == nullptr && halts(r), "0 が返っても、書かずに止まる");
    }
    return fails != 0;
}
H
"$CXX" -std=c++17 -w -g -I "$T" "$T/main.cpp" -o "$T/t" || { echo "NG: コンパイルできない"; exit 1; }
"$T/t" || { echo "NG: 止まったか、結果が違う"; exit 1; }
