// グラフィック VRAM のワードの書き込み (Video::gvramWrite16() と Machine::write16()) が、上位、下位の順に 1 バイトずつ
// 書いたとき (Video::gvramWrite() を 2 回) と同じになることを、乱数で比べる。比べるのは、グラフィック VRAM の中身、
// 別のコアで合成するための記録 (VideoJournal) の数と中身と順番、記録を写しに当てた結果。
#include <stdio.h>
#include <string.h>

#include "x68k/machine.h"
#include "x68k/video.h"
#include "x68k/video_journal.h"
#include "x68k/video_replay.h"

namespace {

int failures = 0;

#define CHECK(c)                                                   \
    do {                                                           \
        if (!(c)) {                                                \
            printf("  %s:%d: %s\n", __FILE__, __LINE__, #c);       \
            failures++;                                            \
        }                                                          \
    } while (0)

uint32_t g_seed = 0x2f6e2b1;
uint32_t rnd() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}

constexpr unsigned LOG2 = 12;

// Video と、その記録のリング
struct Side {
    uint32_t ring[1u << LOG2];
    x68k::VideoJournal journal;
    Side() { journal.init(ring, LOG2); }
};

class NoOutput : public x68k::LineListener {
public:
    void onRaster(int) override {}
    void onFrameEnd() override {}
};

void crtc(x68k::Video& v, int n, uint16_t val) {
    v.crtcWrite((uint32_t)n * 2, (uint8_t)(val >> 8));
    v.crtcWrite((uint32_t)n * 2 + 1, (uint8_t)val);
}

bool sameGvram(const x68k::Video& a, const x68k::Video& b) {
    return memcmp(a.gvramWords(), b.gvramWords(), x68k::Video::GVRAM_SIZE) == 0;
}

// たまった記録が同じか見る。a の記録は replay で写しに当てる (replay が読み終えたことにする)。b の記録はここで読み終える。
// 違ったら false を返す。そのときは記録が読まれずに残り、続けて書くとリングが満杯になって止まるので、呼んだ側は比較をやめる
bool compareJournals(Side& a, Side& b, x68k::VideoReplayer& replay) {
    a.journal.publish();
    b.journal.publish();
    const bool sameCount = a.journal.pushed() == b.journal.pushed();
    CHECK(sameCount);
    if (!sameCount) return false;
    const uint32_t *pa, *pb;
    unsigned n;
    while ((n = b.journal.available(pb)) != 0) {
        const unsigned na = a.journal.available(pa);
        const bool same = na == n && memcmp(pa, pb, n * sizeof *pa) == 0;
        CHECK(same);
        if (!same) return false;
        for (unsigned done = 0; done < n;) done += replay.step();
        b.journal.consume(n);
    }
    return true;
}

// 境目の近くと、全体から選ぶ。偶数
uint32_t pickOffset() {
    static const uint32_t edges[] = {0, 0x400, 0x800, 0x80000, 0x100000, 0x180000, 0x200000};
    const uint32_t r = rnd();
    if ((r & 7) == 0) return (edges[(r >> 8) % 7] + (((r >> 16) & 31) << 1) - 32) & 0x1ffffe;
    return (r >> 8) & 0x1ffffe;
}

// word(offset, v): 調べる側のワードの書き込み。video はその書き込み先。
// journal: 記録を付けて比べる (別のコアで合成するとき)。false なら記録なしで、VRAM の中身だけを比べる
template <typename Word>
void compare(const char* name, x68k::Video& video, bool journal, Word word) {
    const int before = failures;
    x68k::Video* bytes = new x68k::Video;
    x68k::Video* shadow = new x68k::Video;
    Side* a = new Side;
    Side* b = new Side;
    NoOutput none;
    x68k::VideoReplayer replay(a->journal, *shadow, none);
    video.reset();
    bytes->reset();
    shadow->reset();
    if (journal) {
        video.setJournal(&a->journal);
        bytes->setJournal(&b->journal);
    }
    // R20 の bit11-8 (バッファ用、実画面の大きさ、色数) の 16 とおりを 4 回ずつ。中身は消さずに続ける
    for (int round = 0; round < 64; round++) {
        const uint16_t r20 = (uint16_t)((round & 15) << 8 | (rnd() & 0x1f));
        crtc(video, 20, r20);
        crtc(*bytes, 20, r20);
        // テキスト VRAM のマスクと同時アクセス (R21、R23) は、グラフィック VRAM の書き込みには関係しない
        const uint16_t r21 = (uint16_t)(rnd() & 0x3ff), r23 = (uint16_t)rnd();
        crtc(video, 21, r21);
        crtc(*bytes, 21, r21);
        crtc(video, 23, r23);
        crtc(*bytes, 23, r23);
        bool same = true;
        for (int i = 0; i < 20000 && same; i++) {
            const uint32_t o = pickOffset();
            const uint32_t r = rnd();
            const uint16_t v = (uint16_t)(r >> 8);
            if ((r & 7) == 0) { // バイトの書き込みを混ぜる
                const uint32_t at = o + (r >> 31);
                video.gvramWrite(at, (uint8_t)v);
                bytes->gvramWrite(at, (uint8_t)v);
            } else {
                word(o, v);
                bytes->gvramWrite(o, (uint8_t)(v >> 8));
                bytes->gvramWrite(o + 1, (uint8_t)v);
            }
            if (journal && i % 1000 == 999) same = compareJournals(*a, *b, replay);
        }
        if (journal && same) same = compareJournals(*a, *b, replay);
        CHECK(sameGvram(video, *bytes));
        if (journal && same) CHECK(sameGvram(video, *shadow));
        if (failures != before) {
            printf("  %s, %s: R20=$%04x\n", name, journal ? "journal" : "no journal", r20);
            break;
        }
    }
    // 何も書けていないのに同じになった、ということがないように
    bool any = false;
    for (uint32_t i = 0; i < x68k::Video::GVRAM_SIZE / 2 && !any; i++) any = video.gvramWord(i) != 0;
    CHECK(any);
    video.setJournal(nullptr);
    delete a;
    delete b;
    delete bytes;
    delete shadow;
}

uint8_t g_ipl[x68k::Machine::IPL_SIZE];

void testMachine() {
    x68k::Machine* m = new x68k::Machine;
    m->setIplRom(g_ipl, sizeof g_ipl);
    m->powerOn();
    for (int user = 0; user < 2; user++) {
        const int fc = user ? m68k::FC_USER_DATA : m68k::FC_SUPER_DATA;
        // 上位 8 ビットは 24 ビットのバスに出ない
        for (int journal = 0; journal < 2; journal++)
            compare(user ? "Machine (user)" : "Machine", m->video(), journal != 0,
                    [&](uint32_t o, uint16_t v) { m->write16(0x12c00000 + o, v, fc); });
    }
    // 奇数番地のワードは、上位、下位の順に 1 バイトずつ。グラフィック VRAM の終わりをまたぐ下位バイトはテキスト VRAM に入る
    x68k::Video& v = m->video();
    v.reset();
    crtc(v, 20, 0x0300);
    m->write16(0xc00001, 0x1234, m68k::FC_SUPER_DATA);
    CHECK(v.gvramWord(0) == 0x0012);
    CHECK(v.gvramWord(1) == 0x3400);
    crtc(v, 20, 0x0400);
    m->write16(0xdfffff, 0x5678, m68k::FC_SUPER_DATA);
    CHECK(v.gvramWord(0x3ffff) == 0x6000); // 1024x1024 の右下のドットは bit15-12
    CHECK(v.tvramRead(0) == 0x78);
    // 終わりの偶数番地は、テキスト VRAM に触らない
    m->write16(0xdffffe, 0xabcd, m68k::FC_SUPER_DATA);
    CHECK(v.gvramWord(0x3ffff) == 0xd000);
    CHECK(v.tvramRead(0) == 0x78);
    m->write16(0xe00000, 0x9abc, m68k::FC_SUPER_DATA);
    CHECK(v.gvramWord(0x3ffff) == 0xd000);
    CHECK(v.tvramRead(0) == 0x9a);
    delete m;
}

} // namespace

int main() {
    x68k::Video* v = new x68k::Video;
    for (int journal = 0; journal < 2; journal++) compare("Video", *v, journal != 0, [&](uint32_t o, uint16_t x) { v->gvramWrite16(o, x); });
    delete v;
    testMachine();
    printf("%s\n", failures ? "FAILED" : "ok");
    return failures ? 1 : 0;
}
