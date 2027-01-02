// hdmi_signal.h の中身。
//
// 番地と値の出どころは、公開の規格と文書 (HDMI、CTA-861、EDID、raspberrypi/firmware の wiki の mailbox のページ) と、Raspberry Pi 5 で
// 自分で読んだ値、書いて試した結果だけ。どれが根拠かは、それぞれの所に書く。根拠が観測でも資料でもなく、自分で決めた値は「自分で決めた」と
// 書く。レジスタの名前は公開されていないので、役目で名前を付けた。
#include "hdmi_signal.h"
#include "firmware_query.h"
#include "flip_stop.h"
#include "lost_latch.h"
#include "kernel.h"
#include "scdc_watch.h"

#include <circle/bcmpropertytags.h>
#include <circle/machineinfo.h>
#include <circle/memio.h>
#include <circle/synchronize.h>
#include <circle/timer.h>

namespace hdmi_signal {

#if RASPPI >= 5
namespace {

// ---- レジスタの番地。「観測 A」は、Linux を動かした Pi 5 (チップの版が C1) で 28 モードを出させて読んだもの、「観測 B」は、試験に使った
// Pi 5 (D0。版の番号は 0x30) でファームウェアの 1080p の状態を読み、書いて試したもの。どちらも 2026-12-28。「観測 C」は、観測 A と同じ
// C1 (0x21) の Pi 5 で、ファームウェアの 1080p の状態を読み、書いて試したもの (2026-12-29)。版を書いていない番地と値は、C1 も D0 も同じ:
// 観測 C のファームウェアの 1080p の値は、下で書く番地では観測 B と同じで、違ったのは絵を読む側 (struct Chip) だけ。同じ手順で
// 4 つのモード (2560x1080、2880x1200、3840x1600 の 50Hz と 55.46Hz) が出て、元にも戻り、ハードウェアの測った周期と画素の数、
// モニターの SCDC の状態も合った。「観測 B」とだけ書いた細かい動きは、C1 では 1 つずつは試しておらず、
// この手順が全部通ったことだけを見た。
// 「観測 D」は、D0 の CM5 で HDMI1 だけに画面をつなぎ、ファームウェアの 640x480 の状態を読んだもの (2026-12-31。書かない)。「観測 E」は、同じ機械で
// 1920x1200 を書いて試したもの (2026-12-31): この手順で 59.99Hz が映り、ハードウェアの測った周期と画素の数も合い、元にも戻った ----

// 絵を読む側の、チップの版で違うところ。書いて試した版だけを並べる。ほかの版は CheckMode() が断る
struct Chip {
    TSoCStepping stepping;
    unsigned port; // 0 が HDMI0、1 が HDMI1
    // 大きさ (PICTURE)、次の表の位置 (LIST_NEXT)、いまの表の位置。役目は kReg の並びと kListRam の所
    uintptr picture, next, now;
    u32 format; // ファームウェアの 32 ビットのフレームバッファの表の初めの語
};
constexpr Chip kChips[] = {
    // C1。番地は観測 A (大きさはモードで変わり、2 枚を切り替えると next に次の位置が入り、絵の終わりで now に移る) と、観測 C
    // (ファームウェアの 1080p でも同じ番地にあり、next に書いた位置が、絵の最後の行を読み終えたところで now に移った)。format は観測 C
    {SoCSteppingC1, 0, 0x107c580030, 0x107c58003c, 0x107c580048, 0x6000c007},
    // D0。観測 B
    {SoCSteppingD0, 0, 0x107c580100, 0x107c580110, 0x107c58011c, 0x600cc007},
    // D0 の HDMI1。観測 D: HDMI0 と同じ並びが 0x40 先にもあり、now の位置の表に、画面に出ているフレームバッファの番地があった
    {SoCSteppingD0, 1, 0x107c580140, 0x107c580150, 0x107c58015c, 0x600cc007},
};
const Chip* s_Chip = nullptr; // このチップの、使う口の分。CheckMode() が決める (ほかのコアを動かす前)。知らない版なら nullptr のまま

// HDMI1 の番地は、下の HDMI0 の番地から決まった分だけ先にある。観測 D (D0 だけ): HDMI の側は、制御の値が並びごと同じで、行の番号は別に
// 進んでいた。タイミングの側も同じ値の並びだった。DDC は、最後に読んだ 4 バイトが、つないだ画面の EDID の終わりと一致した
unsigned s_Port = 0; // usePort() が決める (ほかのコアを動かす前)
uintptr reg(uintptr hdmi0) {
    if (s_Port == 0) return hdmi0;
    return hdmi0 + (hdmi0 >= 0x107d000000 ? 0x80 : hdmi0 >= 0x107c700000 ? 0x5000 : 0x1000);
}

// タイミングを動かす桁。観測 B: 0 を書くと、帰線の中で行の数えが止まる。3 を書くと 1 行目から動く
constexpr uintptr kRun = 0x107c410004;
constexpr u32 kRunOn = 3;

// 観測 A、B: 1 行ごとに 1 増える。bit 16 は絵の行を出している間だけ 1 で、そのとき下の 12 ビットは 1 から高さまで。
// 帰線の間は bit 16 が 0 で、高さ + 1 から先を数え、次の絵の始まりで 1 に戻る
constexpr uintptr kLine = 0x107c701564;
constexpr u32 kLineActive = 1u << 16, kLineMask = 0xfff;

// 観測 A、B: ハードウェアが測った 1 フレームの時間 (648MHz で数えた値) と、1 フレームの画素の数
constexpr uintptr kFrameTime = 0x107c701578, kFramePixels = 0x107c701580;
constexpr u32 kFrameTimeMHz = 648;

// 絵の番地などの表の位置 (語の数) は Chip の next と now。観測 B、C: next に書いた位置が、絵の最後の行を読み終えたところで now に移る。
// 表のある RAM は、読んでいる最中に CPU が読むと誤った値が返ることがある (観測 A) ので、動作の判断には now だけを使う
constexpr uintptr kListRam = 0x107c584000; // 観測 A、B、C
constexpr unsigned kListWords = 8;
// 表は 8 語 (観測 B、C: ファームウェアの 1080p の表)。3 = (高さ - 1) << 16 | (幅 - 1)、4 = ハードウェアが書き替える状態、6 = 絵の番地、
// 7 = 1 行のバイト数。残りは意味が分からないので、ファームウェアの表の値をそのまま使う
constexpr u32 kListEnd = 0x20000000;               // 観測 B、C: 使っていない所の値。自分の表の終わりにも書いて試した
constexpr u32 kOurLists[2] = {0x400, 0x410};       // 観測 B、C: ファームウェアの表 (どちらも 0x2a0) から離れた、使っていない所

// 音の時計。観測 A: 48kHz の音を鳴らすと N の下 20 ビットが 6144、CTS の 2 語が 4 つのモードでピクセルクロック / 1000。
// 44.1kHz でも、HDMI の規格の CTS = クロック x N / (128 x 音の周波数) に合う
constexpr uintptr kAudioN = 0x107c7014d0;
constexpr uintptr kAudioCts[2] = {0x107c7014d4, 0x107c7014d8};

// InfoFrame の枠ごとの送信 (bit n が n 番の枠) と、いま送っているか。枠は 0x24 バイトずつで、AVI は 2 番。
// 観測 A: 音を鳴らしている間だけ、どちらも 4 番 (音の InfoFrame) の桁が立つ。
// 観測 B: 送っている間は枠に書いても値が入らない。桁を消し、いまの状態も消えてから書くと入る
constexpr uintptr kPacketOn = 0x107c7014c4, kPacketNow = 0x107c7014cc;
constexpr u32 kPacketAvi = 1u << 2;
// InfoFrame などを送る設定か (桁は Circle の hdmisoundbasedevice.cpp)。観測 D: 640x480 では 0 で、InfoFrame の枠にも書かれていない (DVI)
constexpr u32 kPacketEnable = 1u << 16;
// OUT_H1 の同期の向き。0xc000 は縦も横も正。EDID の推奨が負の同期でも、このままにする。
// 観測 E (2026-12-31、D0 の CM5 の HDMI1、DVI、EDID は横が正で縦が負の 1920x1200): 桁が 0、0x8000、0xc000 のどれでも、正しく映ることがあり、
// 崩れたかどうかは向きでは決まらなかった。なので、どちらの桁が横かは、この結果からも分からない。0xc000 は、ほかのモードで実績のある値。
// 斜めに崩れたのは、kUnknown の下の 2 桁に 3 か 1 を書いた 3 通り (どれも 000cb00b と読めた)。0 か 2 を書いた 2 通りと、書かなかった 1 通りは
// 映った (どれも 000cb008 のまま)。HDMI0 のファームウェアの信号も、640x480 の DVI では 000cb008、1080p の HDMI では 000cb00b だった。役目は
// 分からないが、ファームウェアの値のまま触らなければよい。HDMI1 の 0x107c7064fc と 0x107c706508 は、書いても書かなくても映ったので、書かない
constexpr uintptr kUnknown = 0x107c7014e8; // 読むだけ (GetStatus())
constexpr u32 kSyncBits = platform::kHdmiSyncBits;
bool s_Packets = true;      // ファームウェアが InfoFrame を送っている。false なら、InfoFrame と SCDC には触らず、DVI のまま出す

// 替えるレジスタ。この順に書く。初めに全部控えておき、元に戻すときも同じ順に書く。
// 順番は自分で決めた: 時計を先に替え、測ったクロックが合ってから残りを書く (program())。観測 B: この順で 4 つのモードが出た
enum Reg {
    // 出力段。観測 A: ピクセルクロックの帯で値が変わる (値は Start())
    DRIVE0, DRIVE1, DRIVE2, DRIVE3,
    CLOCK_F,  // 観測 A、B: クロック = F x 13.5MHz / (5 x D)。F は下 29 ビットで、20 ビットが小数。bit 31 はいつも 1
    CLOCK_D,  // D は下 6 ビット以上 (観測 A: 60.8MHz の 16 まで。観測 D: 25.2MHz で 39)。上に続くかは分からない
    TMDS_DIV, // 観測 A: 340MHz を超えると 3 (TMDS のクロックの線が 1/40 になる。HDMI 2.0)
    SCRAMBLE, // 観測 A: 340MHz を超えると bit 0 が 1
    // タイミング (画素を送り出す側)。ファームウェアの設定では 1 クロックに 2 画素なので、横の数は半分 (観測 B、C)
    // 並びは、観測 A の 28 モードの横と縦の数と一致
    GEN_H1, GEN_H2, GEN_V1, GEN_V2, GEN_W,
    // タイミング (HDMI の側)。横の数は半分にしない。並びは、観測 A の 28 モードと観測 B の 1080p の数と一致
    OUT_H1, OUT_H2, OUT_V1, OUT_V2, OUT_V3, OUT_V4,
    AVI0, AVI1, // AVI InfoFrame の PB0〜3 と PB4〜 (CTA-861。観測 A、B: 並びとチェックサムが合う)
    PICTURE,    // 絵を読む側の大きさ (Chip の picture)。観測 A、B、C: bit 31 | (幅 - 1) << 16 | (高さ - 1)
    LIST_NEXT,  // Chip の next
    REGS
};
constexpr int kFirstTiming = GEN_H1;
constexpr uintptr kReg[PICTURE] = {
    0x107c701d08, 0x107c701d0c, 0x107c701d10, 0x107c701d14, 0x107c702018, 0x107c701d2c, 0x107c701d54, 0x107c7015e4,
    0x107c41000c, 0x107c410010, 0x107c410014, 0x107c410018, 0x107c41006c,
    0x107c7014ec, 0x107c7014f0, 0x107c7014f4, 0x107c7014f8, 0x107c701500, 0x107c701504,
    0x107c70384c, 0x107c703850,
};
// Reg の番地。usePort() が口と s_Chip を決めたあとに使う
uintptr regAt(int i) { return i < PICTURE ? reg(kReg[i]) : i == PICTURE ? s_Chip->picture : s_Chip->next; }
bool used(int i) { return s_Packets || (i != AVI0 && i != AVI1); }

constexpr u32 kScrambleKHz = 340000; // HDMI 2.0: これを超えるとスクランブルと 1/40 のクロックが要る

u32 s_Saved[REGS];          // ファームウェアの状態
u32 s_Set[REGS];            // Start() で書いた値
u32 s_SavedClockKHz = 0;
u32 s_MonitorId = 0;        // CheckMode() が読んだ EDID の製造元と型番
u32 s_SavedPixels = 0, s_SavedTime = 0; // ファームウェアの信号で、ハードウェアが数えた 1 フレームの画素の数と時間
int s_SavedLink = -1;                   // ファームウェアの信号での、モニターの状態 (SCDC の 0x40 の下 4 ビット)。読めなければ -1
bool s_Changed = false;     // 信号を書き替え始めて、まだファームウェアの信号に戻していない
const char* s_Step = "";    // Start() がどこまで進んだか (LastStep())
bool s_On = false;          // Start() で出した信号のまま
bool s_FlipStopped = false; // StopFlip() のあと
platform::LostLatch s_Ours; // StillOurs() が一度 false を返したら、次の Start() まで false
bool s_LinkStopped = false; // StopLink() のあと
bool s_Scdc = false;        // モニターに SCDC がある
u32 s_Height = 0;           // 出しているモードの高さ (0 は出していない)
u32 s_ClockKHz = 0;         // ピクセルクロック
u32 s_List[2] = {~0u, ~0u}; // 0 番と 1 番を見せる表の位置

void delayUs(unsigned us) {
    const u64 t0 = CTimer::GetClockTicks64();
    while (CTimer::GetClockTicks64() - t0 <= (u64)us * (CLOCKHZ / 1000000)) {}
}
template <typename F> bool waitFor(unsigned us, F done) {
    const u64 t0 = CTimer::GetClockTicks64();
    while (!done())
        if (CTimer::GetClockTicks64() - t0 > (u64)us * (CLOCKHZ / 1000000)) return done();
    return true;
}
bool nearly(u32 a, u32 b) { return (a > b ? a - b : b - a) <= b / 1000; } // 0.1%

// ---- モニターとの I2C (DDC) ----
// 番地の役目と制御の値は、観測 A: EDID を読ませている間の、この区画の値の動きから決めた (その間に SCDC の読み書きもあった。番地は
// EDID の A0h / A1h と SCDC の A8h / A9h、読んだバイトは EDID の中身と一致)。観測 B: 下の手順で SCDC と EDID が読めた
constexpr uintptr kDdcAddress = 0x107d508200; // 番地 << 1 | 読み取り
constexpr uintptr kDdcOut = 0x107d508204;     // 送るバイト (下から)
constexpr uintptr kDdcCount = 0x107d508224;
constexpr uintptr kDdcKind = 0x107d508228;    // 観測 A: 0xd0 書き、0xd1 読み、0x90 休み
constexpr uintptr kDdcGo = 0x107d50822c;      // 観測 A: 1 で始め、終わると bit 1 が立つ (3)。続けて読むときの書きは 0x51 (0x53)
constexpr uintptr kDdcIn = 0x107d508230;
constexpr u8 kScdc = 0x54;                    // HDMI 2.0: SCDC の番地 (A8h / A9h)
constexpr u8 kScdcConfig = 0x20;              // bit 0 スクランブル、bit 1 クロックが 1/40
constexpr u8 kScdcStatus = 0x40;              // bit 0 クロック、bit 1〜3 データの 3 本

void ddcBegin(u32 address, u32 count, u32 kind, u32 go) {
    write32(reg(kDdcAddress), address);
    write32(reg(kDdcCount), count);
    write32(reg(kDdcKind), kind);
    write32(reg(kDdcGo), go);
}
bool ddcDone() { return (read32(reg(kDdcGo)) & 2) != 0; }
bool ddcRun(u32 address, u32 count, u32 kind, u32 go) {
    ddcBegin(address, count, kind, go);
    return waitFor(10000, ddcDone); // 10ms は自分で決めた (観測 A では番地と 1 バイトで約 0.25ms)
}
void ddcStop() {
    write32(reg(kDdcGo), 0);
    write32(reg(kDdcKind), 0x90);
}
void ddcRest() {
    ddcStop();
    delayUs(500); // 自分で決めた
}
bool scdcWrite(u8 at, u8 value) {
    write32(reg(kDdcOut), (u32)value << 8 | at);
    const bool ok = ddcRun(kScdc << 1, 2, 0xd0, 1);
    ddcRest();
    return ok;
}
// device の at 番地から count バイト (32 まで)
bool ddcRead(u8 device, u8 at, u8* out, unsigned count) {
    write32(reg(kDdcOut), at);
    bool ok = ddcRun(device << 1, 1, 0xd0, 0x51);
    write32(reg(kDdcGo), 0x50); // 0x51 から開始の桁だけを落とす。観測 A にはなく、自分で決めた (観測 B: これで読めた)
    ok = ok && ddcRun(device << 1 | 1, count, 0xd1, 1);
    for (unsigned i = 0; ok && i < count; i++) out[i] = (u8)(read32(reg(kDdcIn) + (i & ~3u)) >> (i & 3) * 8);
    ddcRest();
    return ok;
}
int scdcRead(u8 at) {
    u8 v;
    return ddcRead(kScdc, at, &v, 1) ? v : -1;
}
// 主ループからの見張り (PollLink()) が使う、待たない送り受け。手順は ddcRead()、scdcWrite() と同じ
struct ScdcBus {
    void sendAddress(u8 at) {
        write32(reg(kDdcOut), at);
        ddcBegin(kScdc << 1, 1, 0xd0, 0x51);
    }
    void startRead() {
        write32(reg(kDdcGo), 0x50);
        ddcBegin(kScdc << 1 | 1, 1, 0xd1, 1);
    }
    void startWrite(u8 at, u8 value) {
        write32(reg(kDdcOut), (u32)value << 8 | at);
        ddcBegin(kScdc << 1, 2, 0xd0, 1);
    }
    bool done() { return ddcDone(); }
    u8 value() { return (u8)read32(reg(kDdcIn)); }
    void rest() { ddcStop(); }
} s_ScdcBus;
platform::ScdcWatch<ScdcBus> s_ScdcWatch;
// 書いたとおりになったかを読み直して確かめる
bool setScrambling(bool on) {
    const int want = on ? 3 : 0;
    for (int i = 0; i < 3; i++)
        if (scdcWrite(kScdcConfig, (u8)want) && scdcRead(kScdcConfig) == want) return true;
    return false;
}

// ---- EDID ----
struct Sink {
    platform::HdmiRange range;
    unsigned tmdsMHz = 0;                                          // HF-VSDB の Max_TMDS_Character_Rate
    bool scdc = false;
    platform::HdmiMode native; // 初めの詳細タイミング (推奨のタイミング)。読めない形なら width が 0
    u32 id = 0; // 番地 8〜11 (EDID 1.4: 製造元と型番)
};
bool readSink(Sink& s) {
    // ファームウェアへの問い合わせ (PROPTAG_GET_EDID_BLOCK) は、Pi 5 では失敗する (観測 B) ので、DDC で読む。
    // 読むのは初めの 2 つのブロック (EDID の番地 0x50 の 256 バイト) まで
    u8 b[128];
    unsigned more = 0;
    for (unsigned n = 0; n <= more && n < 2; n++) {
        for (unsigned at = 0; at < 128; at += 32) {
            int tries = 3;
            while (!ddcRead(0x50, (u8)(n * 128 + at), b + at, 32))
                if (--tries == 0) return false;
        }
        u8 sum = 0;
        for (unsigned i = 0; i < 128; i++) sum += b[i];
        if (sum != 0) return false;
        if (n == 0) {
            if (b[0] != 0 || b[1] != 0xff || b[7] != 0) return false;
            more = b[126];
            s.id = (u32)b[8] << 24 | (u32)b[9] << 16 | (u32)b[10] << 8 | b[11];
            platform::hdmiModeFromDetailed(b + 54, s.native);
            for (unsigned at = 54; at < 126; at += 18) {
                const u8* const d = b + at;
                if (d[0] != 0 || d[1] != 0 || d[2] != 0 || d[3] != 0xfd) continue;
                s.range.vMin = d[5] + (d[4] & 2 && d[4] & 1 ? 255 : 0), s.range.vMax = d[6] + (d[4] & 2 ? 255 : 0);
                s.range.hMin = d[7] + (d[4] & 8 && d[4] & 4 ? 255 : 0), s.range.hMax = d[8] + (d[4] & 8 ? 255 : 0);
                s.range.clockMHz = d[9] * 10;
            }
        } else if (b[0] == 2 && b[1] >= 3) { // CTA-861 の拡張
            for (unsigned i = 4; i < b[2] && i < 127;) {
                const unsigned tag = b[i] >> 5, length = b[i] & 31;
                const u8* const d = b + i + 1;
                if (i + 1 + length > 127) break;
                if (tag == 3 && length >= 7 && d[0] == 0xd8 && d[1] == 0x5d && d[2] == 0xc4) { // HDMI Forum VSDB
                    s.tmdsMHz = d[4] * 5;
                    s.scdc = (d[5] & 0x80) != 0;
                }
                i += 1 + length;
            }
        }
    }
    return true;
}

// ---- 時計 ---- (F と D の決め方は platform::hdmiClockFor())
// ファームウェアに、測ったピクセルクロックを聞く (番号 9 = PIXEL とバッファの並びは、raspberrypi/firmware の wiki の mailbox の説明。
// 口の番地と使い方は Circle の bcm2835.h と bcmmailbox.cpp。観測 B: 1080p で 148.500MHz)。
// 答えを待つ長さに上限を付けるので、Circle の CBcmPropertyTags は使わない
struct ClockQueryHw {
    // ファームウェアが遅れて書くことがあるので、ほかのものと同じキャッシュラインに置かない
    alignas(64) u32 buffer[16];
    u32 address() const { return (u32)BUS_ADDRESS((uintptr)buffer) | BCM_MAILBOX_PROP_OUT; }
    bool empty() { return (read32(MAILBOX0_STATUS) & MAILBOX_STATUS_EMPTY) != 0; }
    u32 read() { return read32(MAILBOX0_READ); }
    bool full() { return (read32(MAILBOX1_STATUS) & MAILBOX_STATUS_FULL) != 0; }
    void send() {
        const u32 request[8] = {32, 0, PROPTAG_GET_CLOCK_RATE_MEASURED, 8, 4, 9, 0, PROPTAG_END};
        for (unsigned i = 0; i < 8; i++) buffer[i] = request[i];
        CleanAndInvalidateDataCacheRange((uintptr)buffer, sizeof buffer);
        DataSyncBarrier();
        write32(MAILBOX1_WRITE, address());
    }
    bool ours(u32 v) { return v == address(); }
    uint64_t nowUs() { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000000); }
} s_ClockHw;
platform::FirmwareQuery<ClockQueryHw> s_ClockQuery;
constexpr u32 kQueryUs = 500000; // 自分で決めた
// ほかのコアを動かす前 (Start() の中) にだけ使う。答えが来ないか、失敗なら 0。長くて kQueryUs
u32 measuredKHz() {
    if (!s_ClockQuery.ask(s_ClockHw, kQueryUs)) return 0;
    InvalidateDataCacheRange((uintptr)s_ClockHw.buffer, sizeof s_ClockHw.buffer);
    const volatile u32* const b = s_ClockHw.buffer;
    // 初めの答えの語は bit 31 が成功、タグの長さの語は bit 31 が答え。クロックの番号の語 (b[5]) は、観測 C では 0 で返るので見ない
    return b[1] == 0x80000000u && b[4] == (0x80000000u | 8) ? b[6] / 1000 : 0;
}

void saveRegs(u32* v) {
    for (int i = 0; i < REGS; i++) v[i] = read32(regAt(i));
}

// v の信号に切り替える。タイミングを止め (データを送るのをやめ)、時計を替えて、測ったクロックが合ってから動かす。
// 順番は、切り替えの最中を観測して写したものではなく、次の理由で自分で決めた:
//   - AVI の送信を止めるのは初め (観測 B: 送っている間は枠に書けない)
//   - 時計と出力段は、画素を送っていない間に替え、間違ったクロックの信号を出さないように、測ったクロックを確かめてから先へ進む
//   - モニターのスクランブルの設定 (SCDC) は、スクランブルした信号を出し始める前に書く (HDMI 2.0)
//   - 絵を読む側の大きさと表は、動かす直前に書く
// 観測 B: この順番で、4 つのモードと 1080p のどれも、モニターが受けた (SCDC の状態が 0x0f、文字の誤りが 0)
// restore: 元に戻すとき。途中で合わないことがあっても、最後まで書いて動かす (止めたままにしない)。結果で動きが変わらないので、
// ファームウェアには聞かない (答えが来なくて失敗したときにも、ほかのコアが動いている再起動の前にも使う)
bool program(const u32* v, u32 clockKHz, bool restore = false) {
    if (!restore) s_Step = "stopping the output";
    if (s_Packets) write32(reg(kPacketOn), read32(reg(kPacketOn)) & ~kPacketAvi);
    if (s_Packets && !waitFor(50000, [] { return (read32(reg(kPacketNow)) & kPacketAvi) == 0; }) && !restore) return false;
    write32(reg(kRun), 0);
    // 帰線に入るまで動き続ける。48Hz より遅い信号は出さないので、1 フレームは 21ms より短い
    delayUs(25000);
    if ((read32(reg(kLine)) & kLineActive) != 0 && !restore) return false;
    if (!restore) s_Step = "changing the pixel clock";
    for (int i = 0; i < kFirstTiming; i++) write32(regAt(i), v[i]);
    delayUs(2000); // 時計が落ち着くのを待つ。長さは自分で決めた (合ったかは、次の測ったクロックで見る)
    // ファームウェアの測ったクロックは HDMI1 のものではない (観測 E: 切り替えて 166.8MHz を出しても 25.2MHz のまま) ので、動かしたあとに Start() がハードウェアの数えた値で確かめる
    if (!restore && s_Port == 0 && !nearly(measuredKHz(), clockKHz)) return false;
    if (s_Scdc && !setScrambling(clockKHz > kScrambleKHz) && !restore) return false;
    if (!restore) s_Step = "starting the output";
    for (int i = kFirstTiming; i < REGS; i++)
        if (used(i)) write32(regAt(i), v[i]);
    if (s_Packets) write32(reg(kPacketOn), read32(reg(kPacketOn)) | kPacketAvi);
    DataSyncBarrier();
    write32(reg(kRun), kRunOn);
    return waitFor(50000, [] { return (read32(reg(kLine)) & kLineActive) != 0; });
}

bool aviSent() { return !s_Packets || (read32(reg(kPacketNow)) & kPacketAvi) != 0; }

void writeList(u32 at, const u32* list) {
    for (unsigned i = 0; i < kListWords; i++) write32(kListRam + (at + i) * 4, list[i]);
    write32(kListRam + (at + kListWords) * 4, kListEnd);
    DataSyncBarrier();
}
u32 s_Template[kListWords]; // 0 番を見せる表

// ファームウェアの信号に戻し、戻ったことを確かめる: 書いた値、ハードウェアが数えた 1 フレームの画素の数と時間 (両方が初めと同じなら、
// ピクセルクロックも同じ。ファームウェアには聞かない)、見せている表、モニターの SCDC (スクランブルの設定が消え、状態が初めと同じ)。
// 確かめられなければ 1 回だけやり直す。長くて 2 秒ほど
bool restoreFirmware() {
    for (int attempt = 0; attempt < 2; attempt++) {
        bool ok = program(s_Saved, s_SavedClockKHz, true);
        for (int i = 0; ok && i < REGS; i++) ok = !used(i) || read32(regAt(i)) == s_Saved[i];
        // 数えた値は、止める前のものが残っていることがある。新しい信号で 2 フレーム数え終わるまで待つ (48Hz より遅い信号はない)
        delayUs(50000);
        ok = ok && read32(reg(kRun)) == kRunOn && waitFor(200000, [] {
                 return read32(reg(kFramePixels)) == s_SavedPixels && nearly(read32(reg(kFrameTime)), s_SavedTime) &&
                        read32(s_Chip->now) == s_Saved[LIST_NEXT] && aviSent();
             });
        if (ok && s_Scdc) ok = waitFor(500000, [] {
                 const int st = scdcRead(kScdcStatus);
                 return scdcRead(kScdcConfig) == 0 && (s_SavedLink < 0 || (st >= 0 && (st & 15) == s_SavedLink));
             });
        if (ok) {
            s_Changed = false;
            return true;
        }
    }
    return false;
}

// flip_stop.h の手順から、表の頼みと、いま見せている表を扱う
struct FlipHw {
    void request(int n) {
        DataSyncBarrier();
        write32(s_Chip->next, s_List[n]);
        read32(s_Chip->next); // 書き終わるまで待つ
    }
    int shown() { return Shown(); }
    bool active() { return (read32(reg(kLine)) & kLineActive) != 0; }
    uint64_t nowUs() { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000000); }
    bool ours() { return StillOurs(); }
};

// 使う口を決める。知らない口か版なら false (レジスタは読まない)
bool usePort(unsigned port) {
    const TSoCStepping stepping = CMachineInfo::Get()->GetSoCStepping();
    s_Chip = nullptr;
    for (const Chip& c : kChips)
        if (c.stepping == stepping && c.port == port) s_Chip = &c;
    s_Port = port;
    return s_Chip != nullptr;
}

} // namespace

bool PortSupported(unsigned port) { return usePort(port); }

const char* NativeMode(unsigned port, platform::HdmiMode& mode, platform::HdmiRange& range) {
    mode = platform::HdmiMode();
    if (s_On) return "already started";
    if (!usePort(port)) return "this HDMI port or this revision of the BCM2712 is not supported";
    Sink s;
    if (!readSink(s)) return "cannot read the EDID";
    if (s.native.width == 0) return "the EDID has no usable preferred timing";
    mode = s.native;
    range = s.range;
    return nullptr;
}

platform::HdmiSame FirmwareShows(const platform::HdmiMode& mode) {
    // 横は、2 で割っていない HDMI の側から読む (GEN_H1、GEN_H2 では 1 画素の違いが分からない)。縦の前の帰線は GEN_V2 だけにある
    platform::HdmiShown s;
    s.pixels = read32(reg(kFramePixels));
    s.periodNs = (u32)((u64)read32(reg(kFrameTime)) * 1000 / kFrameTimeMHz);
    s.h1 = read32(regAt(OUT_H1)), s.h2 = read32(regAt(OUT_H2));
    s.v1 = read32(regAt(GEN_V1)), s.v2 = read32(regAt(GEN_V2));
    return platform::hdmiSameTiming(mode, s);
}

const char* CheckMode(unsigned port, unsigned fwWidth, unsigned fwHeight, platform::HdmiNative kind, const platform::HdmiMode& m) {
    if (s_On) return "already started";
    s_MonitorId = 0;
    if (!usePort(port)) return "this HDMI port or this revision of the BCM2712 is not supported"; // レジスタは 1 つも読まない
    // ファームウェアの状態が、知っている形か
    if (read32(reg(kRun)) != kRunOn || read32(s_Chip->picture) != (0x80000000u | (fwWidth - 1) << 16 | (fwHeight - 1)) ||
        (read32(regAt(GEN_H2)) & 0xffff) != fwWidth / 2 || (read32(regAt(GEN_V2)) & 0xffff) != fwHeight ||
        read32(s_Chip->next) != read32(s_Chip->now) || read32(s_Chip->now) + kListWords > kOurLists[0])
        return "the firmware set up the display in an unknown way";
    if (((m.width | m.hFront | m.hSync | m.hBack) & 1) != 0 || m.width > 4096 || m.height > 2160 || m.vSync > 255 || m.vFront > 255)
        return "the timing is not supported";
    u32 f, d;
    // 222〜300MHz は、出力段の値 (観測 A) を書いて試していない
    if (!platform::hdmiClockFor(m.clockKHz, f, d) || (m.clockKHz > 222000 && m.clockKHz < 300000)) return "the pixel clock is not supported";
    Sink s;
    if (!readSink(s)) return "cannot read the EDID";
    s_Packets = (read32(reg(kPacketOn)) & kPacketEnable) != 0;
    // 向きの桁は kSyncBits のまま変えない。native と native-55 で、推奨が負の同期でもよい根拠は kSyncBits の所
    if (const char* const why = platform::hdmiEdidRefusal(kind, m, s.native, s.range)) return why;
    if (m.clockKHz > kScrambleKHz && (!s_Packets || !s.scdc || m.clockKHz > s.tmdsMHz * 1000)) return "the monitor does not support clocks over 340 MHz";
    s_Scdc = s.scdc && s_Packets;
    s_MonitorId = s.id;
    return nullptr;
}

u32 MonitorId() { return s_MonitorId; }

const char* LastStep() { return s_Step; }

Status GetStatus() {
    Status s;
    s.port = s_Port;
    s.packets = s_Packets;
    s.scdc = s_Scdc;
    s.pixels = read32(reg(kFramePixels));
    s.periodNs = (u32)((u64)read32(reg(kFrameTime)) * 1000 / kFrameTimeMHz);
    s.unknown = read32(reg(kUnknown));
    s.shown = Shown();
    return s;
}

StartResult Start(const platform::HdmiMode& m, u32 frameBuffer) {
    s_Ours.reset();
    s_Step = "reading the firmware's setting";
    // ここから program() までは、画面に出ているものを何も変えない (書くのは、使っていない所の表だけ)
    saveRegs(s_Saved);
    s_SavedPixels = read32(reg(kFramePixels));
    s_SavedTime = read32(reg(kFrameTime));
    s_SavedClockKHz = s_Port == 0 ? measuredKHz() : s_SavedTime == 0 ? 0 : (u32)((u64)s_SavedPixels * kFrameTimeMHz * 1000 / s_SavedTime);
    const int link = s_Scdc ? scdcRead(kScdcStatus) : -1;
    s_SavedLink = link < 0 ? -1 : link & 15;
    u32 f, d;
    if (s_SavedClockKHz == 0 || !platform::hdmiClockFor(m.clockKHz, f, d)) {
        s_ClockQuery.settle(s_ClockHw, kQueryUs); // 遅れて来た答えを、Circle の次の問い合わせに読ませない
        return START_KEPT;
    }
    // ファームウェアの表から、色の並びなどの語をもらう。誤って読むことがあるので、2 回続けて同じになるまで読む (4 番目は動いている)
    const uintptr from = kListRam + s_Saved[LIST_NEXT] * 4;
    if (!waitFor(50000, [&] {
            bool same = true;
            for (unsigned i = 0; i < kListWords; i++) {
                if (i == 4) continue;
                s_Template[i] = read32(from + i * 4);
                delayUs(5);
                same = same && s_Template[i] == read32(from + i * 4);
            }
            return same && s_Template[0] == s_Chip->format && s_Template[3] == (s_Saved[PICTURE] << 16 | (s_Saved[PICTURE] >> 16 & 0x7fff));
        }))
        return START_KEPT;
    s_Template[3] = (m.height - 1) << 16 | (m.width - 1);
    s_Template[4] = 0; // 状態の語 (観測 B: ファームウェアの表では動き続ける)。0 は自分で決めた (観測 B: これで絵が出た)
    s_Template[6] = frameBuffer;
    s_Template[7] = m.width * 4;
    writeList(kOurLists[0], s_Template);

    const bool fast = m.clockKHz >= 300000, scramble = m.clockKHz > kScrambleKHz;
    u32* const v = s_Set;
    // 出力段の値。観測 A: 125〜222MHz の 9 モードと、300〜594MHz の 13 モードで、それぞれ共通だった値。低いほうは観測 B のファームウェアの
    // 1080p とも同じ。観測 B: 198、209、327.6、364.2MHz で書いて試した。549MHz (4K の 55.46Hz) は
    // C1 で書いて、プロジェクターに映った (2026-12-31)。594MHz はまだ。間の 224〜297MHz は別の値で、試していないので CheckMode() が断る
    v[DRIVE0] = v[DRIVE1] = v[DRIVE2] = fast ? 0x848f8700 : 0x80828700;
    v[DRIVE3] = fast ? 0x849f8f00 : 0x80828700;
    // 変えない桁は、ファームウェアの値のまま残す (CLOCK_D の下 6 ビットと SCRAMBLE の bit 0 だけを替える)
    v[CLOCK_F] = 0x80000000u | f;
    v[CLOCK_D] = (s_Saved[CLOCK_D] & ~63u) | d;
    v[TMDS_DIV] = scramble ? 3 : 0;
    v[SCRAMBLE] = (s_Saved[SCRAMBLE] & ~1u) | (scramble ? 1 : 0);
    v[GEN_H1] = m.hBack / 2 << 16 | m.hSync / 2;
    v[GEN_H2] = m.hFront / 2 << 16 | m.width / 2;
    v[GEN_V1] = m.vBack << 16 | m.vSync;
    v[GEN_V2] = m.vFront << 16 | m.height;
    v[GEN_W] = m.width / 2;
    v[OUT_H1] = m.hFront << 16 | kSyncBits | m.width;
    v[OUT_H2] = m.hBack << 16 | m.hSync;
    v[OUT_V1] = v[OUT_V3] = m.vSync << 24 | m.height; // 観測 A の 28 モードと観測 B のどれも、bit 16〜23 は 0
    v[OUT_V2] = v[OUT_V4] = m.vBack; // OUT_V4 は、観測 A では上に横の合計の半分も入るが、観測 B では 0 なので、観測 B に合わせた
    // AVI InfoFrame (CTA-861): RGB、絵の形と縦横比は HdmiMode::aviAspect()。
    // PB3 はファームウェアと同じ (観測 B: 0x80。ITC = 1、Q は既定。色の範囲を選べると EDID に書いていないモニターには、既定でない Q を
    // 送れない)
    const u32 pb1 = 0x10, pb2 = m.aviAspect(), pb3 = 0x80;
    const u32 sum = (0u - (0x82 + 2 + 13 + pb1 + pb2 + pb3 + m.vic)) & 0xff;
    v[AVI0] = pb3 << 24 | pb2 << 16 | pb1 << 8 | sum;
    v[AVI1] = m.vic;
    v[PICTURE] = 0x80000000u | (m.width - 1) << 16 | (m.height - 1);
    v[LIST_NEXT] = kOurLists[0];

    const u32 pixels = m.hTotal() * m.vTotal(), time = (u32)((u64)m.periodNs() * kFrameTimeMHz / 1000);
    s_Changed = true;
    bool ok = program(v, m.clockKHz);
    if (ok) s_Step = "reading back the registers";
    for (int i = 0; ok && i < REGS; i++) ok = !used(i) || read32(regAt(i)) == v[i]; // 書いても入らないことがある (kPacketOn) ので、読み直す
    if (ok) s_Step = "checking the frame";
    ok = ok && waitFor(200000, [&] {
             return read32(reg(kFramePixels)) == pixels && nearly(read32(reg(kFrameTime)), time) && read32(s_Chip->now) == kOurLists[0] && aviSent();
         });
    if (ok) s_Step = "asking the monitor";
    if (ok && s_Scdc) ok = waitFor(500000, [] { const int st = scdcRead(kScdcStatus); return st >= 0 && (st & 15) == 15; });
    if (!ok) {
        const bool restored = restoreFirmware();
        s_ClockQuery.settle(s_ClockHw, kQueryUs);
        return restored ? START_RESTORED : START_BROKEN;
    }
    s_List[0] = kOurLists[0];
    s_Height = m.height;
    s_ClockKHz = m.clockKHz;
    s_On = true;
    return START_OK;
}

void SoundStarted(unsigned sampleRate) {
    if (!s_On || sampleRate == 0 || s_Port != 0 || !s_Packets) return; // Circle の音は HDMI0 だけ
    const u64 n = read32(reg(kAudioN)) & 0xfffff;
    if (n == 0) return;
    const u32 cts = (u32)((s_ClockKHz * 1000ull * n + 64ull * sampleRate) / (128ull * sampleRate)); // 四捨五入
    for (const uintptr cts0 : kAudioCts) write32(reg(cts0), cts);
}

// ファームウェアの信号に戻しておく。モニターのスクランブルの設定が残ると、再起動したあとの 1080p が映らないおそれがある
void PrepareRestart() {
    if (!s_Changed) return;
    s_Changed = s_On = false;
    s_Height = 0;
    StopLink();
    program(s_Saved, s_SavedClockKHz, true);
}

// レジスタは読むだけ。s_Set は Start()、s_List は Start() と SetupFlip() (どちらも、ほかのコアを動かす前) でしか変わらない
bool StillOurs() {
    return s_Ours.ok([] {
        if (!s_On) return true;
        const u32 list = read32(s_Chip->next);
        return read32(regAt(CLOCK_F)) == s_Set[CLOCK_F] && read32(regAt(GEN_H2)) == s_Set[GEN_H2] && read32(regAt(GEN_V2)) == s_Set[GEN_V2] &&
               read32(s_Chip->picture) == s_Set[PICTURE] && read32(reg(kRun)) == kRunOn && (list == s_List[0] || list == s_List[1]);
    });
}

LinkEvent PollLink() {
    if (!s_On || s_LinkStopped || !s_Scdc || s_ClockKHz <= kScrambleKHz) return LINK_SAME;
    using Watch = platform::ScdcWatch<ScdcBus>;
    // 書き直すときは信号を止めない。モニターが設定を失ったときは、もう映っていない。観測 B: 0x20 をわざと 0 にすると
    // 状態が 01 に落ち、信号を止めずに 3 を書くと 0f に戻った (絵が戻るかは、まだ目で見ていない)
    const Watch::Event e = s_ScdcWatch.poll(s_ScdcBus, CTimer::GetClockTicks64() / (CLOCKHZ / 1000000));
    return e == Watch::LOST ? LINK_LOST : e == Watch::RESTORED ? LINK_RESTORED : LINK_SAME;
}

void StopLink() {
    s_ScdcWatch.stop(s_ScdcBus); // 通信の途中のときだけ、DDC を休みに戻す
    s_LinkStopped = true;
}

void Show(unsigned n) {
    if (!s_On || s_FlipStopped || n > 1 || s_List[n] == ~0u) return;
    DataSyncBarrier();
    write32(s_Chip->next, s_List[n]);
}

int Shown() {
    if (s_Chip == nullptr) return -1;
    const u32 now = read32(s_Chip->now);
    return now == s_List[0] ? 0 : now == s_List[1] ? 1 : -1;
}

FlipResult SetupFlip(u32 second) {
    if (!s_On) return FLIP_BROKEN;
    FlipHw hw;
    u32 list[kListWords];
    for (unsigned i = 0; i < kListWords; i++) list[i] = s_Template[i];
    list[6] = second;
    writeList(kOurLists[1], list);
    s_List[1] = kOurLists[1];
    // 絵の途中で頼み、効いたときの行が絵の終わりかを、2 往復で確かめる (観測 A、B: 表は絵の最後の行を読み終えたところで替わる)
    // 効いたのを見てから行を読むまでに、割り込みで帰線より長く止まると、正しくても外れるので、外れたら 1 回だけやり直す
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; attempt++) {
        ok = true;
        for (unsigned i = 1; i <= 4 && ok; i++) {
            const unsigned n = i & 1;
            ok = waitFor(50000, [] { const int y = ScanLine(); return y >= 8 && y < 64; });
            Show(n);
            const int before = ScanLine();
            ok = ok && Shown() == (int)(1 - n) && waitFor(50000, [&] { return Shown() == (int)n; });
            const int after = ScanLine();
            ok = ok && before < (int)s_Height / 2 && after >= (int)s_Height - 1;
        }
        if (ok) return FLIP_READY;
        if (platform::stopFlip(hw) != 0) { // 0 番に戻せないなら、やり直さない
            s_FlipStopped = true;
            return FLIP_BROKEN;
        }
    }
    s_List[1] = ~0u;
    return StillOurs() ? FLIP_ONE : FLIP_BROKEN;
}

int StopFlip() {
    if (s_FlipStopped || !s_On || s_List[1] == ~0u || !StillOurs()) return -1;
    FlipHw hw;
    const int n = platform::stopFlip(hw);
    s_FlipStopped = true;
    return n;
}

int ScanLine() {
    if (s_Height == 0) return -1;
    const u32 v = read32(reg(kLine)), n = v & kLineMask;
    if ((v & kLineActive) == 0) return (int)(n > s_Height ? n - 1 : s_Height);
    return (int)(n == 0 ? 0 : n > s_Height ? s_Height - 1 : n - 1);
}

u32 PeriodNs() {
    if (s_Height == 0) return 0;
    // 絵の始まり (帰線から絵に変わるところ) の時刻を、約 0.8 秒おいて 2 つ取る。1 つの誤差は数 us なので、合わせて 10ppm くらい
    constexpr u32 kUs = CLOCKHZ / 1000000;
    const u64 begin = CTimer::GetClockTicks64();
    u64 first = 0;
    u32 frames = 0;
    bool active = true; // 途中から始めたフレームは数えない
    for (;;) {
        const bool a = (read32(reg(kLine)) & kLineActive) != 0;
        const u64 now = CTimer::GetClockTicks64();
        if (a && !active) {
            if (first == 0) first = now;
            else frames++;
            if (now - first >= 800000ull * kUs) return (u32)(((now - first) * 1000 / kUs + frames / 2) / frames);
        }
        active = a;
        if (now - begin > 950000ull * kUs) return 0; // 信号が止まっている
    }
}

#else

bool PortSupported(unsigned) { return true; } // 下の理由で断る
platform::HdmiSame FirmwareShows(const platform::HdmiMode&) { return platform::HDMI_SAME_UNKNOWN; }
const char* NativeMode(unsigned, platform::HdmiMode&, platform::HdmiRange&) { return "only on Raspberry Pi 5"; }
const char* CheckMode(unsigned, unsigned, unsigned, platform::HdmiNative, const platform::HdmiMode&) { return "only on Raspberry Pi 5"; }
u32 MonitorId() { return 0; }
const char* LastStep() { return ""; }
Status GetStatus() { return Status(); }
StartResult Start(const platform::HdmiMode&, u32) { return START_KEPT; }
void SoundStarted(unsigned) {}
void PrepareRestart() {}
bool StillOurs() { return true; }
LinkEvent PollLink() { return LINK_SAME; }
void StopLink() {}
FlipResult SetupFlip(u32) { return FLIP_ONE; }
int StopFlip() { return -1; }
void Show(unsigned) {}
int Shown() { return -1; }
int ScanLine() { return -1; }
u32 PeriodNs() { return 0; }

#endif

} // namespace hdmi_signal
