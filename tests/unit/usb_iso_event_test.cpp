// tools/circle_iso_patch.sh が xhciendpoint.cpp の終わりに足す関数 (アイソクロナス転送の終わりの決め方。#650) のテスト。
// tests/tools/circle_iso_patch_test.sh が、書き換えた結果から次のものを取り出し、これをビルドして動かす (CMake からはビルドしない):
//   pix68k_ring.h / pix68k_ring.inc: Circle の CXHCIRing そのもの
//   pix68k_async.inc: 書き換えた TransferAsync() と EnqueueTRB()
//   pix68k_iso.inc: 足した関数
// ほかは Circle の代わりの偽物を置く
#include "test_check.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uintptr_t uintptr;
typedef uint16_t u16;
typedef bool boolean;
#define TRUE 1
#define FALSE 0
#define XHCI_TRB_SUCCESS(c) ((c) == 1)
#define XHCI_CMD_SUCCESS(c) ((c) == 1)
#define XHCI_TRB_COMPLETION_CODE_SHORT_PACKET 13
#define XHCI_TRB_COMPLETION_CODE_RING_UNDERRUN 14
#define XHCI_TRB_COMPLETION_CODE_RING_OVERRUN 15
#define XHCI_TRB_COMPLETION_CODE_MISSED_SERVICE_ERROR 23
#define XHCI_FROM_DMA(a) ((void*)(uintptr)(a))
static int s_Cleans = 0;
static void CleanAndInvalidateDataCacheRange(uintptr, u64) { s_Cleans++; }

static void DataSyncBarrier() {}

// Circle の xhci.h と同じ値 (書き換えた関数とリングが使う分だけ)
struct TXHCITRB {
    union {
        struct {
            u32 Parameter1, Parameter2;
        };
        u64 Parameter;
    };
    u32 Status, Control;
};
#define XHCI_TRB_CONTROL_C 1
#define XHCI_LINK_TRB_CONTROL_TC 2
#define XHCI_TRB_CONTROL_TRB_TYPE__SHIFT 10
#define XHCI_TRB_TYPE_NORMAL 1
#define XHCI_TRB_TYPE_SETUP_STAGE 2
#define XHCI_TRB_TYPE_DATA_STAGE 3
#define XHCI_TRB_TYPE_STATUS_STAGE 4
#define XHCI_TRB_TYPE_ISOCH 5
#define XHCI_TRB_TYPE_LINK 6
#define XHCI_TRANSFER_TRB_CONTROL_IOC (1 << 5)
#define XHCI_TRANSFER_TRB_CONTROL_IDT (1 << 6)
#define XHCI_TRANSFER_TRB_CONTROL_SIA (1U << 31)
#define XHCI_TRANSFER_TRB_CONTROL_DIR_IN (1 << 16)
#define XHCI_TRANSFER_TRB_CONTROL_TRT__SHIFT 16
#define XHCI_TRANSFER_TRB_CONTROL_TRT_NODATA 0
#define XHCI_TRANSFER_TRB_CONTROL_TRT_OUT 2
#define XHCI_TRANSFER_TRB_CONTROL_TRT_IN 3
#define XHCI_TRANSFER_TRB_STATUS_TD_SIZE__SHIFT 17
#define XHCI_TRANSFER_TRB_STATUS_INTERRUPTER_TARGET__SHIFT 22
#define XHCI_INTERRUPTER_TARGET_DEFAULT 0
#define XHCI_REG_DB_TARGET_EP0 1
#define XHCI_IS_ENDPOINTID(n) (1 <= (n) && (n) <= 31)
#define XHCI_TO_DMA(p) ((u64)(uintptr)(p))
#define XHCI_TO_DMA_LO(p) ((u32)XHCI_TO_DMA(p))
#define XHCI_TO_DMA_HI(p) ((u32)(XHCI_TO_DMA(p) >> 32))
#define MEM_KERNEL_END 0
#define USB_TIMEOUT_NONE 0
#define REQUEST_IN 0x80
struct TSetupData {
    u8 bmRequestType, bRequest;
    u16 wValue, wIndex, wLength;
};
class CXHCIDevice;
#include "pix68k_ring.h"

struct CUSBRequest {
    int id = 0, status = 0, calls = 0;
    u32 result = 0;
    void (*done)(CUSBRequest*) = nullptr;
    unsigned packets = 0;
    u8 buffer[1000];
    void* GetBuffer() { return buffer; }
    TSetupData* GetSetupData() { return nullptr; }
    u32 GetNumIsoPackets() const { return packets; }
    u16 GetIsoPacketSize(u32 i) const { return (u16)(10 + i % 3); }
    u32 GetBufLen() const { return 1000; }
    void SetResultLen(u32 n) { result = n; }
    void SetStatus(int s) { status = s; }
    void CallCompletionRoutine() {
        calls++;
        if (done) done(this);
    }
};
struct CSpinLock {
    void Acquire() {}
    void Release() {}
};
struct CXHCICommandManager {
    int stops = 0, dequeues = 0, resets = 0;
    int stopResult = 1, dequeueResult = 1, afterReset = 1; // 返す完了コード (1 = 成功、19 = Context State Error)
    TXHCITRB* dequeue = nullptr;
    int Pix68kStopEndpoint(u8, u8) { return stops++, stopResult; }
    int SetTRDequeuePointer(u8, u8, TXHCITRB* p, boolean) { return dequeues++, dequeue = p, dequeueResult; }
    int ResetEndpoint(u8, u8) { return resets++, dequeueResult = afterReset, 1; }
};
class CXHCIDevice {
public:
    void* AllocateSharedMem(size_t bytes, size_t, size_t) { return calloc(1, bytes); }
    void FreeSharedMem(void* p) { free(p); }
    CXHCICommandManager m;
    CXHCICommandManager* GetCommandManager() { return &m; }
};
enum { LogError, LogDebug };
struct CLogger {
    static CLogger* Get() {
        static CLogger l;
        return &l;
    }
    void Write(const char*, int, const char*, ...) {}
};
static void debug_hexdump(const void*, unsigned, const char*) {}
struct CMMIO {
    int bells = 0;
    void db_write32(unsigned, unsigned target) { bells += target == 2; }
};
#include "pix68k_ring.inc"
struct CXHCIUSBDevice {
    u8 GetSlotID() const { return 1; }
};
struct TPix68kIsoStats {
    volatile unsigned nErrors, nMissed, nRingEmpty;
};
static TPix68kIsoStats g_Pix68kIsoStats[2];
static u64 g_nPix68kXHCIEventTRB;

class CXHCIEndpoint {
public:
    void Pix68kIsoEvent(u8 uchCompletionCode, u32 nTransferLength);
    boolean Pix68kIsoContains(unsigned nURB, unsigned nTRB) const;
    boolean Pix68kCancel();
    boolean TransferAsync(CUSBRequest* pURB, unsigned nTimeoutMs);
    boolean EnqueueTRB(u32 nControl, u32 nStatus = 0, u32 nParameter1 = 0, u32 nParameter2 = 0);
    CXHCIDevice device;
    CXHCIRing ring{XHCIRingTypeTransfer, 128, &device};
    CXHCIUSBDevice usb;
    CMMIO mmio;
    CXHCIRing* m_pTransferRing = &ring;
    CXHCIDevice* m_pXHCIDevice = &device;
    CXHCIUSBDevice* m_pDevice = &usb;
    CMMIO* m_pMMIO = &mmio;
    boolean m_bValid = TRUE;
    u8 m_uchEndpointAddress = 1, m_uchEndpointType = 1, m_uchEndpointID = 2;
    CUSBRequest* m_pURB[2] = {};
    unsigned m_nPix68kFirst[2] = {}, m_nPix68kLast[2] = {};
    u64 m_nPix68kBad[2] = {}, m_nPix68kBadDone = 0;
    CSpinLock m_SpinLock;
    boolean m_bPix68kStuck = FALSE;

    unsigned next() { return (unsigned)(ring.GetEnqueueTRB() - ring.GetFirstTRB()); }
    // 書き換えた TransferAsync() で出し、並んだ TRB と、覚えた最初と最後の位置を確かめる。最後の位置を返す
    unsigned submit(CUSBRequest* r, unsigned packets) {
        const int i = m_pURB[0] == nullptr ? 0 : 1;
        const unsigned first = next();
        const int bells = mmio.bells;
        r->packets = packets;
        CHECK_EQ(TransferAsync(r, USB_TIMEOUT_NONE), TRUE);
        CHECK_EQ(m_pURB[i] == r, true);
        CHECK_EQ(mmio.bells, bells + 1);
        CHECK_EQ(m_nPix68kFirst[i], first);
        CHECK_EQ(m_nPix68kLast[i] < 127, true);
        unsigned at = first;
        const u8* data = r->buffer;
        for (unsigned p = 0; p < packets; p++) {
            const TXHCITRB& t = ring.GetFirstTRB()[at];
            CHECK_EQ(t.Control >> 10 & 63, XHCI_TRB_TYPE_ISOCH);
            CHECK_EQ(t.Parameter == (u64)(uintptr)data, true);
            CHECK_EQ(t.Status, r->GetIsoPacketSize(p)); // TD Size は 0
            // 終わりのイベントを頼むのは、最後の位置だけ
            CHECK_EQ((t.Control & XHCI_TRANSFER_TRB_CONTROL_IOC) != 0, p == packets - 1);
            if (p == packets - 1) CHECK_EQ(m_nPix68kLast[i], at);
            data += r->GetIsoPacketSize(p);
            at = at == 126 ? 0 : at + 1; // 127 番目はリングの先頭に戻る TRB
        }
        CHECK_EQ(next(), at);
        return m_nPix68kLast[i];
    }
    void event(int code, unsigned trb, u32 left = 0) {
        g_nPix68kXHCIEventTRB = (uintptr)(ring.GetFirstTRB() + trb);
        Pix68kIsoEvent((u8)code, left);
    }
};

#include "pix68k_async.inc"
#include "pix68k_iso.inc"

static CXHCIEndpoint* s_ep;
static void resubmit(CUSBRequest* r) {
    r->id++;
    s_ep->submit(r, 56);
}

// 取り消せたとみなすのは、Set TR Dequeue Pointer が成功したときだけ。失敗したら転送を忘れず、新しい転送を断る状態にする
static void testCancel() {
    static const struct {
        int stop, dequeue, afterReset;
        bool ok;
        int dequeues, resets;
    } kCases[] = {
        {1, 1, 1, true, 1, 0},
        {19, 1, 1, true, 1, 0},   // もう止まっていた
        {19, 19, 1, true, 2, 1},  // エラーで止まっていた (Halted)
        {19, 19, 19, false, 2, 1}, // 動いているか、状態が分からない
        {1, 19, 19, false, 2, 1},
        {1, 5, 1, false, 1, 0},
        {5, 1, 1, false, 0, 0},   // 止めるコマンドが失敗した
        {-1, 1, 1, false, 0, 0},  // 止めるコマンドが時間切れ
        {1, -1, 1, false, 1, 0},
    };
    for (const auto& c : kCases) {
        CXHCIEndpoint e;
        CUSBRequest a, b;
        e.submit(&a, 56);
        const unsigned last = e.submit(&b, 56);
        e.device.m.stopResult = c.stop;
        e.device.m.dequeueResult = c.dequeue;
        e.device.m.afterReset = c.afterReset;
        CHECK_EQ(e.Pix68kCancel() != FALSE, c.ok);
        CHECK_EQ(e.m_bPix68kStuck != FALSE, !c.ok);
        CHECK_EQ(e.m_pURB[0] == (c.ok ? nullptr : &a) && e.m_pURB[1] == (c.ok ? nullptr : &b), true);
        CHECK_EQ(e.device.m.stops, 1);
        CHECK_EQ(e.device.m.dequeues, c.dequeues);
        CHECK_EQ(e.device.m.resets, c.resets);
        if (c.dequeues > 0) CHECK_EQ(e.device.m.dequeue == e.ring.GetEnqueueTRB(), true);
        // 取り消せなかった転送は、あとで終われば終わりになる。取り消したものは何も呼ばない
        e.event(1, last);
        CHECK_EQ(a.calls + b.calls, c.ok ? 0 : 2);
        // もう一度呼んで成功すれば、また使える
        e.device.m.stopResult = e.device.m.dequeueResult = 1;
        CHECK_EQ(e.Pix68kCancel(), TRUE);
        CHECK_EQ(e.m_bPix68kStuck, FALSE);
    }
}

// 長く続けて、転送がリングのどこから始まっても、位置と失敗したパケットの番号が合う
static void testWrap() {
    CXHCIEndpoint e;
    e.m_uchEndpointAddress = 0x81;
    bool seen[127] = {};
    unsigned wrapped = 0;
    for (int i = 0; i < 2000; i++) {
        CUSBRequest a, b;
        const unsigned packets = 1 + i % 56;
        const unsigned first = e.next(), last = e.submit(&a, packets), lastB = e.submit(&b, 8);
        seen[first] = true;
        wrapped += last < first;
        const unsigned p = i * 7 % packets; // a の p 番目と、b の 3 番目が失敗する
        e.event(4, (first + p) % 127);
        CHECK_EQ(a.calls, p == packets - 1);
        if (p != packets - 1) e.event(1, last);
        CHECK_EQ(a.calls, 1);
        CHECK_EQ(a.status, p != packets - 1);
        CHECK_EQ(e.m_nPix68kBadDone == (u64)1 << p, true);
        e.event(4, (e.m_nPix68kFirst[0] + 3) % 127);
        e.event(1, lastB);
        CHECK_EQ(b.calls, 1);
        CHECK_EQ(b.status, 1);
        CHECK_EQ(e.m_nPix68kBadDone, 8);
    }
    for (bool x : seen) CHECK_EQ(x, true);
    CHECK_EQ(wrapped > 100, true);
    // 取り消せなかったあとは、出さない
    CUSBRequest c;
    e.m_bPix68kStuck = TRUE;
    CHECK_EQ(e.TransferAsync(&c, USB_TIMEOUT_NONE), FALSE);
    CHECK_EQ(e.m_pURB[0] == nullptr, true);
    g_Pix68kIsoStats[1].nErrors = 0;
    s_Cleans = 0;
}

int main() {
    testCancel();
    testWrap();
    CXHCIEndpoint e;
    e.device.m.stopResult = 19;
    s_ep = &e;
    CUSBRequest a, b;
    a.done = b.done = resubmit;
    e.submit(&a, 56);
    e.submit(&b, 56);
    // 途中のパケットのエラーでは終わらない
    e.event(4, 10);
    CHECK_EQ(a.calls, 0);
    CHECK_EQ(g_Pix68kIsoStats[0].nErrors, 1);
    // 最後のパケットで終わる。次に出したものはリングの終わりをまたぐ (112..126, 0..40)
    e.event(1, 55);
    CHECK_EQ(a.calls, 1);
    CHECK_EQ(a.status, 1);
    CHECK_EQ(a.result, 1000);
    CHECK_EQ(b.calls, 0);
    CHECK_EQ(e.m_pURB[0] == &b && e.m_pURB[1] == &a, true);
    CHECK_EQ(e.m_nPix68kFirst[1], 112);
    CHECK_EQ(e.m_nPix68kLast[1], 40);
    // 同じ位置のイベントがもう 1 度来ても (終わった転送のもの)、何もしない
    e.event(1, 55);
    CHECK_EQ(a.calls + b.calls, 1);
    // 送るものがなくなった、位置が 0 の Missed Service: 数えるだけ
    e.event(14, 0);
    g_nPix68kXHCIEventTRB = 0;
    e.Pix68kIsoEvent(23, 0);
    CHECK_EQ(g_Pix68kIsoStats[0].nRingEmpty, 1);
    CHECK_EQ(g_Pix68kIsoStats[0].nMissed, 1);
    CHECK_EQ(a.calls + b.calls, 1);
    // b の終わりのイベントが来ないまま a の途中のイベントが来た: b は失敗で終わり、a はまだ
    e.event(4, 5);
    CHECK_EQ(b.calls, 1);
    CHECK_EQ(b.status, 0);
    CHECK_EQ(a.calls, 1);
    CHECK_EQ(e.m_pURB[0] == &a && e.m_pURB[1] == &b, true);
    // a の終わりが来ないまま b の終わりが来た: a は失敗、b は成功
    a.status = 0;
    e.event(1, e.m_nPix68kLast[1]);
    CHECK_EQ(a.calls, 2);
    CHECK_EQ(a.status, 0);
    CHECK_EQ(b.calls, 2);
    CHECK_EQ(b.status, 1);
    CHECK_EQ(e.m_pURB[0] == &a && e.m_pURB[1] == &b, true);
    // 長く続けても順番どおり
    for (int i = 0; i < 1000; i++) {
        CUSBRequest* r = i & 1 ? &b : &a;
        const int calls = r->calls;
        e.event(1, e.m_nPix68kLast[0]);
        CHECK_EQ(r->calls, calls + 1);
    }
    // 止めたときのイベント (Stopped) では終わらない。取り消したら、終わりの関数を呼ばず、次の位置から始める
    const int calls = a.calls + b.calls;
    e.event(26, e.m_nPix68kLast[0]);
    e.event(27, e.m_nPix68kLast[0]);
    const unsigned old = e.m_nPix68kLast[0];
    CHECK_EQ(e.Pix68kCancel(), TRUE);
    CHECK_EQ(e.device.m.stops, 1);
    CHECK_EQ(e.device.m.dequeue == e.ring.GetEnqueueTRB(), true);
    e.event(1, old);
    CHECK_EQ(a.calls + b.calls, calls);
    CHECK_EQ(e.m_pURB[0] == nullptr && e.m_pURB[1] == nullptr, true);
    s_Cleans = 0;
    // 受け (フィードバック): 短いパケットで終わっても成功。キャッシュを捨てる
    e.m_uchEndpointAddress = 0x81;
    CUSBRequest in;
    const unsigned last = e.submit(&in, 8);
    e.event(13, last, 60);
    CHECK_EQ(in.calls, 1);
    CHECK_EQ(in.status, 1);
    CHECK_EQ(in.result, 940);
    CHECK_EQ(s_Cleans, 2); // 出す前と、終わったあと
    CUSBRequest in2; // 答えなかった
    e.event(4, e.submit(&in2, 8), 64);
    CHECK_EQ(in2.calls, 1);
    CHECK_EQ(in2.status, 0);
    CHECK_EQ(g_Pix68kIsoStats[1].nErrors, 1);
    return finish();
}
