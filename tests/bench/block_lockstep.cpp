// yac68k の 68030 / 68060 が読み終えた命令を置くメモリ (Config::yac030BlockKB、yac060BlockKB) の有無で、結果も時刻も変わらないことを、
// 乱数で確かめる。メモリのない Machine とある Machine を並べ、同じ乱数の長さ (1〜3000 クロック) で run() して、毎回、時刻、
// CPU の状態 (先読みも含む)、68030 では命令とデータのキャッシュの中身、MMU の状態、68882 のレジスタを比べる。5 万回ごとに RAM の
// 先頭 4MB と VRAM も比べる。違えば、何が違うかと場面を出して 1 で終わる。68060 のキャッシュと FPU は比べない。
//   使い方: block_lockstep [--cpu 68030|68060] [--cache on|off] [--seed 乱数の種] [--seconds 秒] [--programs 本数] [--break]
//                          [-r CGROM.DAT のフォルダ (既定は ~/.cache/pix68k/rom)] --ipl IPLROM30.DAT -0 起動ディスク.xdf
//   --seconds は、起動 (15 秒) のあとの場面 (machine_bench の user、gfx、fd) を動かす秒数。0 なら飛ばす
//   --programs は、そのあとで動かす、乱数で作ったプログラムの数
//   --break は、途中で片方の命令キャッシュの 1 ビットを変える (違いを見つけられることを確かめる。68030 だけ)
// 乱数のプログラムには、DBcc のループ (回数 0〜20、二重も。次の命令へ飛ぶものも)、4 の倍数でない番地の読み書き、JSR、TRAP と RTE、
// MOVEC (CACR でのキャッシュの消去、凍結、切り替え)、命令キャッシュで重なる番地のサブルーチン、命令の書き換え、グラフィック VRAM、
// 68882 の命令、フレームがベクタの上に重なる TRAP を混ぜる。その合間に、キャッシュの一部を無効にする、CPU の時計を戻す、step() で 1 命令だけ
// 動かす、状態を保存してもう片方の Machine へ読む、も行う
// ROM か起動ディスクがなければ 77 で終わる (ctest で飛ばす)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "scene.h"
#include "x68k/fdd.h"
#include "x68k/machine.h"
#include "x68k/state.h"

namespace {

std::vector<uint8_t> load(const char* p) {
    FILE* f = fopen(p, "rb");
    if (!f) {
        perror(p);
        exit(77);
    }
    fseek(f, 0, SEEK_END);
    std::vector<uint8_t> v((size_t)ftell(f));
    rewind(f);
    if (fread(v.data(), 1, v.size(), f) != v.size()) exit(2);
    fclose(f);
    return v;
}

uint32_t g_seed;
uint32_t rnd() {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
uint32_t rnd(uint32_t n) { return (rnd() >> 7) % n; }

struct All {
    m68k::CpuState cpu;
    m68k::Cache030State cache;
    m68k::MmuState mmu;
    m68k::Mc68881State fpu;
};

const uint32_t kBuffer = 0x320000, kSub = scene::kCode + 0x8000, kTrap = scene::kCode + 0xa000;
x68k::Machine* m[2];
All s[2];
bool is060, breakIt;
uint64_t steps, loops, backs, states;

// 構造体のすき間 (パディング) には、最適化しないビルドでスタックのごみが写るので、メンバごとに比べる
bool same(const m68k::FpuExtended& a, const m68k::FpuExtended& b) { return a.signExp == b.signExp && a.mant == b.mant; }
bool same(const m68k::Mc68881State& a, const m68k::Mc68881State& b) {
    for (int i = 0; i < 8; i++)
        if (!same(a.fpu.fp[i], b.fpu.fp[i])) return false;
#define SAME(x) (memcmp(&a.x, &b.x, sizeof a.x) == 0)
    return SAME(fpu.version) && SAME(fpu.fpcr) && SAME(fpu.fpsr) && SAME(fpu.fpiar) && same(a.fpu.exceptional, b.fpu.exceptional) &&
           SAME(fpu.pending) && SAME(fpu.used) && SAME(version) && SAME(model) && SAME(phase) && SAME(longs) && SAME(registers) &&
           SAME(vector) && SAME(address) && SAME(word) && SAME(primitive) && SAME(restore) && SAME(dn) && SAME(data) && SAME(fpsr) &&
           SAME(frameLongs) && SAME(frame) && SAME(clocks) && SAME(waitClocks) && SAME(written) && SAME(moved);
#undef SAME
}

const char* compare() {
    if (m[0]->cycles() != m[1]->cycles()) return "machine time";
    for (int i = 0; i < 2; i++) {
        memset((void*)&s[i], 0, sizeof s[i]);
        m68k::Cpu& c = m[i]->yacCpu32()->core();
        c.saveState(s[i].cpu);
        if (!is060) {
            if (!c.saveCache030State(s[i].cache) || !c.saveMmuState(s[i].mmu)) return "cannot save";
            m[i]->yacCpu32()->fpu()->saveState(s[i].fpu);
        }
    }
    const m68k::CpuState &a = s[0].cpu, &b = s[1].cpu;
#define SAME(x)                                                                                                        \
    if (memcmp(&a.x, &b.x, sizeof a.x) != 0) return #x
    SAME(cycles); SAME(d); SAME(a); SAME(inactiveSp); SAME(otherSsp); SAME(pc); SAME(ird); SAME(irc);
    SAME(flagX); SAME(flagN); SAME(flagZ); SAME(flagV); SAME(flagC); SAME(sflag); SAME(tflag); SAME(t0flag); SAME(mflag);
    SAME(imask); SAME(ipl); SAME(lastIpl); SAME(nmiPending); SAME(halted); SAME(stopped); SAME(vbr); SAME(sfc); SAME(dfc);
    SAME(cacr); SAME(caar); SAME(holdValid); SAME(holdAddr); SAME(holdData); SAME(overlap); SAME(copState); SAME(failedFetch);
    SAME(failedFetchNext); SAME(failedFetchLow); SAME(curOp); SAME(faultPc);
#undef SAME
    if (is060) return nullptr;
    if (memcmp(&s[0].cache.inst, &s[1].cache.inst, sizeof s[0].cache.inst) != 0) return "instruction cache";
    if (memcmp(&s[0].cache.data, &s[1].cache.data, sizeof s[0].cache.data) != 0) return "data cache";
    if (memcmp((void*)&s[0].mmu, (void*)&s[1].mmu, sizeof s[0].mmu) != 0) return "MMU";
    if (!same(s[0].fpu, s[1].fpu)) return "68882";
    return nullptr;
}

const char* memory() {
    static uint8_t ram[2][0x400000];
    for (int i = 0; i < 2; i++) m[i]->peekRam(0, ram[i], sizeof ram[i]);
    if (memcmp(ram[0], ram[1], sizeof ram[0]) != 0) return "RAM";
    if (memcmp(m[0]->video().gvramWords(), m[1]->video().gvramWords(), x68k::Video::GVRAM_SIZE) != 0) return "GVRAM";
    if (memcmp(m[0]->video().tvram(), m[1]->video().tvram(), x68k::Video::TVRAM_SIZE) != 0) return "TVRAM";
    return nullptr;
}

void fail(const char* scene, const char* what, long long program) {
    const uint32_t pc = s[0].cpu.pc & 0xffffff;
    printf("DIFF %s: %s, step %llu, program %lld, cycles %llu %llu, %s\n", scene, what, (unsigned long long)steps, program,
           (unsigned long long)s[0].cpu.cycles, (unsigned long long)s[1].cpu.cycles, pc >= 0xf00000 ? "ROM" : "RAM");
    exit(1);
}

// CPU の時計だけを戻す。Machine の時刻は変えない (速さ 100% では、CPU の 1 クロックが Machine の 1 クロック)
void setClockBack(x68k::Machine& x, uint64_t n) {
    x68k::YacCpu32& c = *x.yacCpu32();
    if (n > c.core().cycles()) return;
    c.core().setCycles(c.core().cycles() - n);
    c.shiftTime(0 - n);
}

// 今か、前に保存した状態を、両方に読み込む。片方で保存したものを、もう片方に入れる
void restore(uint32_t r) {
    static std::vector<uint8_t> kept[2];
    static size_t size[2];
    if ((r & 3) || !size[0]) { // 4 回に 1 回は、前に保存した状態に戻る (時刻も戻る)
        for (int i = 0; i < 2; i++) {
            kept[i].resize(x68k::stateSizeBound(*m[i]));
            if (!x68k::saveState(*m[i], kept[i].data(), kept[i].size(), size[i])) exit(2);
        }
    }
    for (int i = 0; i < 2; i++) {
        const char* why = nullptr;
        if (!x68k::loadState(*m[i], kept[1 - i].data(), size[1 - i], why)) {
            printf("loadState: %s\n", why);
            exit(2);
        }
    }
    states++;
}

// 両方の命令キャッシュ (keep = 0 ならデータも) の、keep にないロングワードを無効にする
void dropCache(uint64_t keep) {
    for (x68k::Machine* x : m) {
        m68k::Cache030State c;
        memset((void*)&c, 0, sizeof c);
        if (!x->yacCpu32()->core().saveCache030State(c)) exit(2);
        c.inst.valid &= keep;
        if (!keep) c.data.valid = 0;
        if (!x->yacCpu32()->core().loadCache030State(c)) exit(2);
    }
}

void go(const char* name, uint64_t clocks, long long program) {
    for (uint64_t end = m[0]->cycles() + clocks; m[0]->cycles() < end;) {
        const uint32_t r = rnd();
        const int64_t n = 1 + (int64_t)((r >> 8) % ((r & 3) == 0 ? 12 : (r & 3) == 1 ? 80 : (r & 3) == 2 ? 500 : 3000));
        // ときどき、先読みにあるロングワードか、でたらめな 1 つを無効にする。先読みにあってキャッシュにない状態は、ふつうの命令の並びでは
        // DBcc が 4n + 2 の番地のとき作れない
        if (program >= 0 && !is060 && (r >> 20) % 6 == 0) {
            const uint32_t at = (r >> 24) % 4 ? (s[0].cpu.pc + 2) >> 2 : r >> 10;
            dropCache(~((uint64_t)1 << (at & 63)));
        }
        if (program >= 0) {
            const uint32_t q = rnd();
            if ((q >> 8) % 40 == 0) { // CPU の時計を戻す
                const uint64_t back = 1 + (q >> 14) % ((q & 3) == 0 ? 60000 : 300);
                for (x68k::Machine* x : m) setClockBack(*x, back);
                backs++;
            }
            if ((q >> 5) % 31 == 0) { // step() を 1〜3 回。半分は、そのあとで時計をちょうど元に戻す
                for (x68k::Machine* x : m) {
                    const uint64_t t = x->yacCpu32()->core().cycles();
                    for (uint32_t k = 0; k <= (q >> 12) % 3; k++) x->yacCpu32()->core().step();
                    if (q & 4) setClockBack(*x, x->yacCpu32()->core().cycles() - t);
                }
            }
            if ((q >> 3) % 3000 == 0) {
                restore(q >> 16);
                end = m[0]->cycles() + clocks / 2;
            }
        }
        for (x68k::Machine* x : m) x->run(n);
        steps++;
        if (breakIt && steps == 100000 && !is060) {
            m68k::Cache030State c;
            memset((void*)&c, 0, sizeof c);
            (void)m[1]->yacCpu32()->core().saveCache030State(c);
            c.inst.valid ^= (uint64_t)1 << 63;
            if (!m[1]->yacCpu32()->core().loadCache030State(c)) exit(2);
        }
        const char* what = compare();
        if (!what && steps % 50000 == 0) what = memory();
        if (what) fail(name, what, program);
    }
}

// ---- 乱数のプログラム
std::vector<uint16_t> code;
uint32_t vectors[9]; // TRAP #0 からの 9 つ
std::vector<size_t> patch; // 書き換えてよい MOVEQ の場所
void w(uint32_t v) { code.push_back((uint16_t)v); }
void l(uint32_t v) {
    w(v >> 16);
    w(v);
}

void body(int n) {
    while (n-- > 0) {
        const uint32_t r = rnd(5), q = rnd(5); // D0-D4
        switch (rnd(is060 ? 36 : 46)) {
        case 0: w(0x5280 | r); break;                     // ADDQ.L #1,Dr
        case 1: case 2: w(0x22c0 | r); break;             // MOVE.L Dr,(A1)+
        case 3: w(0x2019 | r << 9); break;                // MOVE.L (A1)+,Dr
        case 4: w(0x2000 | r << 9 | q); break;            // MOVE.L Dq,Dr
        case 5: w(0xe188 | r); break;                     // LSL.L #8,Dr
        case 6: w(0xd080 | r << 9 | q); break;            // ADD.L Dq,Dr
        case 7: w(0xc0c0 | r << 9 | q); break;            // MULU.W Dq,Dr
        case 8: w(0x4840 | r); break;                     // SWAP
        case 9: w(0x4e71); break;                         // NOP
        case 10: w(0x2010 | r << 9); break;               // MOVE.L (A0),Dr
        case 11: w(0x2028 | r << 9), w(rnd(64)); break;   // MOVE.L (d16,A0),Dr
        case 12: w(0x2140 | r), w(rnd(64)); break;        // MOVE.L Dr,(d16,A0)
        case 13: w(0x301a | r << 9); break;               // MOVE.W (A2)+,Dr
        case 14: w(0x14c0 | r); break;                    // MOVE.B Dr,(A2)+
        case 15: w(0xb090 | r << 9); break;               // CMP.L (A0),Dr
        case 16: case 17: patch.push_back(code.size()), w(0x7000 | r << 9 | rnd(256)); break; // MOVEQ
        case 18: w(0x24d9); break;                        // MOVE.L (A1)+,(A2)+
        case 19: w(0xd099 | r << 9); break;               // ADD.L (A1)+,Dr
        case 20: l(0x48e7f000), l(0x4cdf000f); break;     // MOVEM.L D0-D3,-(A7) と MOVEM.L (A7)+,D0-D3
        case 21: w(0x6002 | rnd(16) << 8 | 0x0200), w(0x5280 | r); break; // Bcc.B 1 語先 (BRA と BSR を除く)
        case 22: w(0x4e41 + rnd(2)); break;               // TRAP #1、#2
        case 23: case 24: w(0x4eb9), l(kSub + rnd(8) * 0x100); break; // JSR
        case 25: l(0x4e7a0002 | r << 12); break;          // MOVEC CACR,Dr
        case 26: l(0x4e7a0801 | r << 12); break;          // MOVEC VBR,Dr
        case 27: w(0x26c0 | r); break;                    // MOVE.L Dr,(A3)+ (グラフィック VRAM)
        case 28: w(0x2013 | r << 9); break;               // MOVE.L (A3),Dr
        case 29: w(0x22db); break;                        // MOVE.L (A3)+,(A1)+
        case 30: w(0x36d9); break;                        // MOVE.W (A1)+,(A3)+
        case 31: w(0x4a90); break;                        // TST.L (A0)
        case 32: w(0x5290); break;                        // ADDQ.L #1,(A0)
        case 33: // 命令の書き換え
            if (patch.empty()) break;
            {
                const size_t at = patch[rnd((uint32_t)patch.size())];
                w(0x33fc), w((code[at] & 0xff00) | rnd(256)), l(scene::kCode + (uint32_t)at * 2);
            }
            break;
        case 34: { // TRAP のフレームが、自分のベクタか隣のベクタの上に重なる。重なったときの飛び先は、TRAP の次の命令
            const uint32_t t = rnd(2), v = 0x84 + 4 * t;
            const bool over = rnd(4) != 0;
            w(0x46fc), w(0x2700);                              // 割り込みを止める
            w(0x2e7c), l(v + (over ? 6 : 14 + 2 * rnd(4)));    // MOVEA.L #n,A7
            for (uint32_t i = rnd(3); i > 0; i--) w(0x5280 | r);
            w(0x4e41 + t);
            for (uint32_t i = 0; i < 2; i++) w(0x23fc), l(kTrap + i * 6), l(0x84 + 4 * i);
            for (uint32_t i = 0; i < 9; i++)
                if (i != 1 && i != 2) w(0x23fc), l(vectors[i]), l(0x80 + 4 * i);
            w(0x2e7c), l(scene::kStack);
            w(0x46fc), w(0x2000);
            break;
        }
        case 35: // 飛び先が次の命令の DBcc
            if (rnd(2)) w(0x7000 | r << 9);
            w(0x50c8 | (rnd(2) ? 1 : rnd(16)) << 8 | r), w(2);
            break;
        case 44: case 45: { // CACR と CAAR
            static const uint16_t k[] = {0x2101, 0x2109, 0x2105, 0x2901, 0x0109, 0x2103, 0x0008, 0x2100, 0x3111, 0x2119, 0x2301, 0x2501};
            if (rnd(2)) w(0x203c), l(kBuffer - 0x20000 + rnd(256) * 4), l(0x4e7b0802);
            w(0x303c), w(k[rnd(12)]), w(0x48c0), l(0x4e7b0002);
            break;
        }
        case 36: l(0xf2000422); break; // FADD.X FP1,FP0
        case 37: l(0xf20000a3); break; // FMUL.X FP0,FP1
        case 38: case 39: l(0xf2004000 | r << 16 | rnd(3) << 7); break; // FMOVE.L Dr,FP0-2
        case 40: l(0xf2196800 | rnd(3) << 7); break; // FMOVE.X FPn,(A1)+
        case 41: l(0xf2000920); break; // FDIV.X FP2,FP2
        case 42: l(0xf2000104); break; // FSQRT.X FP0,FP2
        default: w(0x4a80 | r); break; // TST.L Dr
        }
    }
}

// DBcc の直前に、DBcc の前後のロングワード 1 つだけを命令キャッシュから消すか、凍結と解除をする。先読みにはあって、キャッシュには
// ない状態で DBcc を実行させる。D5 はここだけで使う
void beforeDbcc() {
    static const uint16_t k[] = {0x2105, 0x2105, 0x2105, 0x2107, 0x2103, 0x2101, 0x2109};
    if (is060 || rnd(3)) return;
    const uint32_t at = scene::kCode + ((uint32_t)code.size() + 11) * 2; // DBcc の番地
    w(0x2a3c), l((at & ~3u) - 8 + rnd(6) * 4), l(0x4e7b5802);              // CAAR
    w(0x3a3c), w(k[rnd(7)]), w(0x48c5), l(0x4e7b5002);                     // CACR
    for (uint32_t i = rnd(3) ? 0 : rnd(3); i > 0; i--) w(0x4e71);
}

void dbcc(int reg, size_t to) {
    beforeDbcc();
    static const uint8_t k[] = {1, 1, 1, 1, 1, 6, 7, 4, 11, 0, 2}; // DBRA が多め
    w(0x50c8 | (uint32_t)k[rnd(sizeof k)] << 8 | (uint32_t)reg);
    w((uint32_t)(2 * ((int64_t)to - (int64_t)code.size())));
    loops++;
}

void makeProgram() {
    code.clear();
    patch.clear();
    for (uint32_t i = rnd(4); i > 0; i--) w(0x4e71);
    if (!is060) w(0x303c), w(rnd(4) ? 0x2109 : 0x3919), w(0x48c0), l(0x4e7b0002); // キャッシュを消して使う
    for (uint32_t i = 2 + rnd(6); i > 0; i--) {
        w(0x41f9), l(kBuffer + rnd(64) * (rnd(3) ? 4 : 1));
        w(0x43f9), l(kBuffer + 0x1000 + rnd(64) * (rnd(3) ? 2 : 1));
        w(0x45f9), l(kBuffer + 0x2000 + rnd(64) * (rnd(3) ? 2 : 1));
        w(0x47f9), l(0xc00000 + rnd(1024) * 2);
        const bool twice = rnd(4) == 0;
        size_t outer = 0;
        if (twice) w(0x3e3c), w(rnd(4)), outer = code.size(); // MOVE.W #n,D7
        w(0x3c3c), w(rnd(3) ? rnd(6) : rnd(21));               // MOVE.W #n,D6
        for (uint32_t k = rnd(3); k > 0; k--) w(0x4e71);
        const size_t start = code.size();
        body((int)rnd(rnd(4) ? 5 : 14));
        dbcc(6, start);
        if (twice) dbcc(7, outer);
        body((int)rnd(3));
    }
    w(0x303c), w(99), w(0x51c8), w(0xfffe); // 割り込みを受け付けている時間を作る (jumpTo() が待つ)
    w(0x6000), w((uint32_t)(-2 * (int64_t)code.size()));
    for (x68k::Machine* x : m) {
        for (size_t i = 0; i < code.size(); i++) scene::poke16(*x, scene::kCode + (uint32_t)i * 2, code[i]);
    }
}

void setupPrograms() {
    for (uint32_t i = 0; i < 9; i++) {
        uint8_t b[4];
        m[0]->peekRam(0x80 + 4 * i, b, 4);
        vectors[i] = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
    }
    for (x68k::Machine* x : m) {
        for (uint32_t i = 0; i < 8; i++) { // ADDQ.L #1,D4、MOVE.L D4,D3、RTS。番地は命令キャッシュで重なる
            const uint32_t a = kSub + i * 0x100;
            scene::poke16(*x, a, 0x5284), scene::poke16(*x, a + 2, 0x2604), scene::poke16(*x, a + 4, 0x4e75);
        }
        const uint16_t handler[] = {0x5284, 0x4e73, 0x4e71, 0x2f04, 0x281f, 0x4e73}; // ADDQ.L #1,D4、RTE / 積んで戻して RTE
        for (uint32_t i = 0; i < 6; i++) scene::poke16(*x, kTrap + i * 2, handler[i]);
        for (uint32_t i = 0; i < 2; i++) {
            scene::poke16(*x, 0x84 + i * 4, kTrap >> 16);
            scene::poke16(*x, 0x86 + i * 4, (uint16_t)(kTrap + i * 6));
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    int cpu = 68030, cache = 3;
    unsigned seed = 1;
    double secs = 1;
    long long programs = 1000;
    const char* const home = getenv("HOME");
    std::string roms = std::string(home ? home : ".") + "/.cache/pix68k/rom";
    const char *iplPath = nullptr, *diskPath = nullptr;
    for (int i = 1; i < argc; i++) {
        const char* const a = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (!strcmp(a, "--break")) {
            breakIt = true;
            continue;
        }
        if (v && !strcmp(a, "--cpu")) cpu = atoi(v);
        else if (v && !strcmp(a, "--cache")) cache = !strcmp(v, "on") ? 3 : 0;
        else if (v && !strcmp(a, "--seed")) seed = (unsigned)atoi(v);
        else if (v && !strcmp(a, "--seconds")) secs = atof(v);
        else if (v && !strcmp(a, "--programs")) programs = atoll(v);
        else if (v && !strcmp(a, "-r")) roms = v;
        else if (v && !strcmp(a, "--ipl")) iplPath = v;
        else if (v && !strcmp(a, "-0")) diskPath = v;
        else {
            fprintf(stderr, "%s: bad argument %s\n", argv[0], a);
            return 2;
        }
        i++;
    }
    if ((cpu != 68030 && cpu != 68060) || !iplPath || !diskPath) {
        fprintf(stderr, "usage: %s [--cpu 68030|68060] [--cache on|off] [--seed n] [--seconds s] [--programs n] [--break] [-r roms] --ipl file -0 disk\n", argv[0]);
        return 2;
    }
    is060 = cpu == 68060;
    g_seed = 0x1234567u ^ seed * 7919u;
    std::vector<uint8_t> ipl = load(iplPath), cg = load((roms + "/CGROM.DAT").c_str()), fd = load(diskPath);
    if (ipl.size() != x68k::Machine::IPL_SIZE) { // makeScsiRom30() は大きさを見ずに読む
        fprintf(stderr, "%s: not an IPL ROM (%zu bytes)\n", iplPath, ipl.size());
        return 2;
    }
    static std::vector<uint8_t> disk[2] = {fd, fd};
    static x68k::FloppyImage image[2];
    static uint8_t scsi[x68k::Machine::SCSI_ROM_SIZE];
    x68k::Machine::makeScsiRom30(ipl.data(), scsi);
    for (int i = 0; i < 2; i++) {
        x68k::Config c;
        c.setCpu(cpu);
        c.setCpu32Core(x68k::Config::Cpu32Core::YAC);
        if (i == 0) c.yac030BlockKB = c.yac060BlockKB = 0;
        x68k::Machine* const x = m[i] = new x68k::Machine(c);
        if (!x->ok() || !x->setIplRom(ipl.data(), ipl.size()) || !image[i].load(disk[i].data(), disk[i].size(), false, "a.xdf")) return 2;
        x->setCgRom(cg.data(), cg.size());
        x->setScsiRom(scsi, sizeof scsi);
        x->insertDisk(0, &image[i]);
        x->setTime(1767225600);
        x->powerOn();
        x->run(x->cpuHz());
        x->sram()[0x90] = (uint8_t)cache;
        x->powerOn();
    }
    if (m[0]->yacCpu32()->blockBytes() != 0 || m[1]->yacCpu32()->blockBytes() == 0) return 2;
    const double hz = m[0]->cpuHz();
    auto scene = [&](const char* name, double sec, bool ready) {
        if (!ready) exit(3);
        const uint64_t from = steps;
        go(name, (uint64_t)(sec * hz), -1);
        printf("same %-5s %llu runs\n", name, (unsigned long long)(steps - from));
        fflush(stdout);
    };
    auto both = [&](const uint16_t* p, size_t n, bool user) { return scene::jumpTo(*m[0], p, n, user) && scene::jumpTo(*m[1], p, n, user); };
    scene("boot", 15, true);
    if (secs > 0) {
        scene("user", secs, both(scene::kCpuLoop, sizeof scene::kCpuLoop / 2, true));
        scene("gfx", secs, scene::startGfx(*m[0]) && scene::startGfx(*m[1]));
        scene("fd", secs, both(scene::kFdLoop, sizeof scene::kFdLoop / 2, false));
    }
    if (!both(scene::kCpuLoop, sizeof scene::kCpuLoop / 2, false)) return 3;
    setupPrograms();
    const uint64_t from = steps;
    for (long long i = 0; i < programs; i++) {
        for (int k = 0; k < 40000; k++) { // 割り込みを止めている途中なら、前のプログラムの上に書かない
            if (s[0].cpu.imask == 0) break;
            go("random", 1, i);
        }
        makeProgram();
        if (!both(code.data(), code.size(), false)) {
            printf("program %lld: the interrupt mask never became 0\n", i);
            return 3;
        }
        if (!is060) dropCache(0); // 前のプログラムの命令をキャッシュに残さない
        go("random", 20000 + rnd(40000), i);
    }
    if (const char* what = memory()) fail("random", what, programs);
    if (programs)
        printf("same random %llu runs, %lld programs, %llu loops, clock set back %llu times, states loaded %llu times\n",
               (unsigned long long)(steps - from), programs, (unsigned long long)loops, (unsigned long long)backs, (unsigned long long)states);
    return 0;
}
