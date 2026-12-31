// 実行状態の保存と復元 (x68k/state.h) のテスト。
//
//   state_test                  テスト用の IPL ROM で動かす (ROM なしで動く)
//   state_test --corrupted      そのうち、書き換えたステートを読ませる試験だけ。環境変数 STATE_TEST_ROUNDS で回数 (既定 150)、
//                               STATE_TEST_SEED で乱数の種を変え、STATE_TEST_VERBOSE=1 で書き換えた場所を出す。
//                               ASan / UBSan のビルドで回数を増やして回す
//   state_test [-r DIR] -0 DISK [--cpu 68030 --ipl IPLROM30.DAT]
//                               本物の IPL ROM で Human68k をフロッピーディスクから起動し、起動の途中 (FDC と DMAC が
//                               動いている間) で保存する。起動したあと、machine_bench の場面 (user、gfx、fd) の途中でも保存し、
//                               4 秒ほど動かして比べる。ROM かディスクがなければ 77 を返す (ctest で飛ばす)。
//                               060turbo.sys を組み込んだディスクでは tests/x68k/state_060turbo.sh から動かす
//
// 確かめること: 動かしている Machine A を保存し、A をそのまま M フレーム進めたものと、別の場面を動かしていた
// 新しい Machine B に読んで M フレーム進めたものが同じになる (CPU のサイクル数とレジスタ、RAM、VRAM、合成した画面。
// machine_bench の checksum と同じ作り方)。さらに、そのあとの 2 つの保存が 1 バイトも違わないこと。
// 版、機種、CRC、長さが合わないものを読まず、そのとき Machine を変えないこと。
#ifndef _WIN32
#include <signal.h> // alarm() の SIGALRM (Windows にはない。watchAlarm() を参照)
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <new>
#include <string>
#include <vector>

#include "../bench/scene.h"
#include "old_fpu_state_data.h"
#include "platform/settings.h"
#include "test_check.h"
#include "x68k/machine.h"
#include "x68k/midi_out.h"
#include "x68k/render.h"
#include "x68k/sasi.h"
#include "x68k/spc.h"
#include "x68k/state.h"
#include "x68k/video_journal.h"

// SCSI のドライバが最初にすること (MB89352 のデータシート): SCTL の RST で SPC をリセットの状態にし、その間に BDID に
// 自分の ID を書く。リセットを解くのは呼んだ側 (SCTL に $11)
static void spcTakeId7(x68k::Spc& spc) {
    spc.write(x68k::Spc::SCTL, x68k::Spc::SCTL_RESET);
    spc.write(x68k::Spc::BDID, 7);
}

// 確保したメモリを、確保のたびに違う値で埋める。ステートに、値の決まっていないバイト (メンバの間の詰め物、
// 初めの値を入れていないメンバ) が入っていると、同じことをした 2 つの Machine のステートが違うものになり、
// 下の比較で見つかる。埋めなければ、確保したメモリがたまたま 0 の環境 (macOS) では見つからない
// noinline: GCC は、operator delete だけをインライン展開すると、new で確保したものを free() していると警告する
// (-Wmismatched-new-delete)
static uint8_t gFill = 0x35;
__attribute__((noinline)) void* operator new(size_t n) {
    void* p = malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    memset(p, gFill, n);
    gFill = (uint8_t)(gFill * 5 + 0x4b);
    return p;
}
// 失敗を nullptr で返す確保 (YacCpu32 のブロック用のメモリ)。0 でなければ、これより大きいものを失敗させる
static size_t gNothrowLimit = 0;
__attribute__((noinline)) void* operator new[](size_t n, const std::nothrow_t&) noexcept {
    return gNothrowLimit && n > gNothrowLimit ? nullptr : malloc(n ? n : 1);
}
__attribute__((noinline)) void operator delete(void* p) noexcept { free(p); }
__attribute__((noinline)) void operator delete(void* p, size_t) noexcept { free(p); }

namespace {

// テスト用の IPL ROM: 割り込みのマスクを 0 にして止まる (場面は scene::jumpTo() で始める)
struct Rom {
    uint8_t b[x68k::Machine::IPL_SIZE];
    Rom() {
        memset(b, 0xff, sizeof b);
        put32(0x10000, 0x00002000); // SSP
        put32(0x10004, 0x00fe0100); // PC
        put16(0x0100, 0x46fc);      // move.w #$2000,sr
        put16(0x0102, 0x2000);
        put16(0x0104, 0x60fe);      // bra.s *
    }
    void put16(uint32_t o, uint16_t v) {
        b[o] = (uint8_t)(v >> 8);
        b[o + 1] = (uint8_t)v;
    }
    void put32(uint32_t o, uint32_t v) {
        put16(o, (uint16_t)(v >> 16));
        put16(o + 2, (uint16_t)v);
    }
};

uint32_t peek32(x68k::Machine& m, uint32_t a) {
    bool ok;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v = v << 8 | m.peek8(a + i, ok);
    return v;
}

uint32_t fnv(uint32_t h, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

// Machine と、それに付けた Renderer の画面
// true なら、68030 / 68060 の Machine を yac68k のコアで作る (#723)
bool gYac = false;
x68k::Config withCore(x68k::Config c) {
    if (gYac && c.cpuModel != m68k::CpuModel::M68000) c.setCpu32Core(x68k::Config::Cpu32Core::YAC);
    return c;
}
[[maybe_unused]] bool isStopped(x68k::Machine& m) {
#ifndef PIX68K_NO_CPU020
    if (m.yacCpu32()) return m.yacCpu32()->core().stopped();
    if (m.cpu020()) return m.cpu020()->stopped();
#endif
    return m.cpu().stopped();
}

struct Box {
    x68k::Machine* m;
    x68k::Renderer* r;
    uint32_t* pixels;
    explicit Box(const x68k::Config& c) {
        m = new x68k::Machine(withCore(c));
        pixels = new uint32_t[(size_t)x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT]();
        r = new x68k::Renderer(m->video());
        r->setTarget(pixels, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_HEIGHT);
        m->setLineListener(r);
        m->sound().setOutputRate(48000);
    }
    ~Box() {
        m->setLineListener(nullptr);
        delete r;
        delete[] pixels;
        delete m;
    }
    void clearPixels() { memset(pixels, 0, (size_t)x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT * 4); }
    void frames(int n) {
        static int16_t audio[2 * 4096];
        for (int i = 0; i < n; i++) {
            m->runFrame();
            while (m->sound().ring().drain(audio, 4096) > 0) {
            }
        }
    }
    // machine_bench の checksum() と同じもの
    uint32_t checksum() {
        uint32_t h = 2166136261u;
        uint64_t c = m->cycles();
        h = fnv(h, (const uint8_t*)&c, sizeof c);
        m68k::Registers reg;
        m->getRegisters(reg);
        h = fnv(h, (const uint8_t*)reg.d, sizeof reg.d);
        h = fnv(h, (const uint8_t*)reg.a, sizeof reg.a);
        uint32_t misc[4] = {reg.usp, reg.ssp, reg.sr, reg.pc};
        h = fnv(h, (const uint8_t*)misc, sizeof misc);
        bool ok;
        for (uint32_t a = 0; a < 0x400000; a++) {
            uint8_t v = m->peek8(a, ok);
            h = fnv(h, &v, 1);
        }
        h = fnv(h, m->video().tvram(), x68k::Video::TVRAM_SIZE);
        h = fnv(h, (const uint8_t*)m->video().gvramWords(), x68k::Video::GVRAM_SIZE);
        h = fnv(h, (const uint8_t*)pixels, (size_t)x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT * 4);
        return h;
    }
};

struct Blob {
    uint8_t* data = nullptr;
    size_t size = 0;
    ~Blob() { delete[] data; }
};

bool save(x68k::Machine& m, Blob& out) {
    delete[] out.data;
    size_t cap = x68k::stateSize(m);
    out.data = new uint8_t[cap];
    if (!x68k::saveState(m, out.data, cap, out.size) || out.size != cap) {
        printf("  saveState failed (size %zu, want %zu)\n", out.size, cap);
        failures++;
        return false;
    }
    // 自分で保存したものは、読むときの値の範囲の確かめ (StateIO::CHECK) を必ず通る (確かめが厳しすぎないこと)
    x68k::StateIO check(x68k::StateIO::CHECK, out.data + x68k::STATE_HEADER_SIZE, out.size - x68k::STATE_HEADER_SIZE);
    m.state(check);
    if (!check.ok() || check.pos() != out.size - x68k::STATE_HEADER_SIZE) {
        printf("  a state saved by this machine does not pass the check (stopped at payload offset %zu)\n", check.pos());
        failures++;
        return false;
    }
    return true;
}

// 1 フレームずつ動かし、フレームごとに保存して、読むときの確かめを通るかを見る
void framesChecked(x68k::Machine& m, int n, const std::function<void()>& frame) {
    static Blob scratch;
    for (int i = 0; i < n && failures == 0; i++) {
        frame();
        save(m, scratch);
    }
}

bool same(const Blob& a, const Blob& b) { return a.size == b.size && memcmp(a.data, b.data, a.size) == 0; }

// 保存の中で最初に違うところ (デバッグ用)
void reportDiff(const Blob& a, const Blob& b) {
    if (a.size != b.size) {
        printf("  sizes differ: %zu vs %zu\n", a.size, b.size);
        return;
    }
    // ヘッダの CRC は中身が違えば必ず違うので、中身の最初の違いを出す
    size_t count = 0, first = 0;
    for (size_t i = x68k::STATE_HEADER_SIZE; i < a.size; i++)
        if (a.data[i] != b.data[i] && count++ == 0) first = i;
    if (count) {
        // 違いの手前にある区切りの値 (StateIO::tag() の 4 文字) を探して、どの部分かを出す
        char part[5] = "?";
        for (size_t i = first; i >= x68k::STATE_HEADER_SIZE + 4; i--) {
            const uint8_t* t = a.data + i - 4;
            // CPU と FPU の区切り ("6000"、"6030"、"6882") は、ファイルの中でこの順に並ぶ値で書いてあるので、逆の順で探す
            static const char* const kTags[] = {"MACH", "0006", "0306", "2886", "MEM ", "VID\0", "KEYB", "FDC ", "SND ",
                                                "SCC ", "MOUS", "SASI", "SPC ", "FPUB", "MERC", "NEPT", "MIDI", "TIME"};
            bool found = false;
            for (const char* k : kTags)
                if (t[0] == (uint8_t)k[3] && t[1] == (uint8_t)k[2] && t[2] == (uint8_t)k[1] && t[3] == (uint8_t)k[0]) {
                    memcpy(part, k, 4);
                    found = true;
                }
            if (found) {
                printf("  %zu byte(s) differ, first %zu byte(s) after \"%s\": %02x vs %02x\n", count, first - i, part,
                       a.data[first], b.data[first]);
                if (getenv("STATE_TEST_DIFF")) { // デバッグ用: 違うバイトをすべて出す
                    for (size_t j = first; j < a.size; j++)
                        if (a.data[j] != b.data[j]) printf("    +%zu: %02x vs %02x\n", j - i, a.data[j], b.data[j]);
                }
                return;
            }
        }
        printf("  %zu byte(s) differ, first at payload offset %zu: %02x vs %02x\n", count,
               first - x68k::STATE_HEADER_SIZE, a.data[first], b.data[first]);
        return;
    }
    for (size_t i = 0; i < x68k::STATE_HEADER_SIZE; i++)
        if (a.data[i] != b.data[i]) {
            printf("  header differs at offset %zu\n", i);
            return;
        }
}

// 場面を始めて、キーボードとマウスにも入力を入れる (保存の時点で送っている途中のものができるように)
void startScene(Box& b, bool gfx) {
    if (gfx) CHECK_EQ(scene::startGfx(*b.m), true);
    else CHECK_EQ(scene::jumpTo(*b.m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2), true);
    b.m->input().onKey(0x04, true); // A
    b.m->input().onMouse(30, -12, 1);
}

// A を保存して M フレーム進めたものと、別のことをしていた B に読んで M フレーム進めたものが同じか
void roundTrip(const char* name, const x68k::Config& config) {
    printf("%s\n", name);
    static Rom rom;
    Box a(config);
    if (!a.m->ok()) {
        printf("  out of memory\n");
        failures++;
        return;
    }
    a.m->setIplRom(rom.b, sizeof rom.b);
    a.m->powerOn();
    a.frames(2);
    startScene(a, true);
    a.frames(20);
    Blob saved;
    if (!save(*a.m, saved)) return;
    a.frames(30);
    a.m->input().onKey(0x04, false);
    a.frames(10);
    const uint32_t wantSum = a.checksum();

    Box b(config);
    b.m->setIplRom(rom.b, sizeof rom.b);
    b.m->powerOn();
    b.frames(2);
    startScene(b, false); // A とは違う場面
    b.frames(7);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    if (err) printf("  %s\n", err);
    Blob again; // 読んですぐ保存したものは、読んだものと同じ
    save(*b.m, again);
    if (!same(saved, again)) {
        printf("  save after load differs\n");
        reportDiff(saved, again);
        failures++;
    }
    b.frames(30);
    b.m->input().onKey(0x04, false);
    b.frames(10);
    CHECK_EQ(b.checksum(), wantSum);

    // 続けたあとの保存も同じ
    Blob sa, sb;
    save(*a.m, sa);
    save(*b.m, sb);
    if (!same(sa, sb)) {
        printf("  states after %s differ\n", name);
        reportDiff(sa, sb);
        failures++;
    }
}

#ifndef PIX68K_NO_CPU020
// FPU が保留している例外を、保存と読み込みで引き継ぐこと。FDIV のゼロ除算を保留にしたまま、FPU の命令のないループで
// 待っている間に保存する。$310000 に書いてループを抜けると FNOP で保留の例外 (ベクタ 50) が起き、処理ルーチンが
// FSAVE したフレームを $310100 に写して $310008 を 1 増やす。読んだ側でも同じことが起き、同じ結果になるかを見る。
// check は保存した側と読んだ側の両方で、例外のあとに FSAVE したフレームを確かめる
template <class Check>
void fpuPendingRun(const char* name, int cpu, const uint16_t* prog, size_t words, Check check) {
    printf("%s\n", name);
    static Rom rom;
    x68k::Config config;
    config.setCpu(cpu);
    auto release = [](x68k::Machine& m) { scene::poke8(m, 0x310003, 1); };

    Box a(config);
    a.m->setIplRom(rom.b, sizeof rom.b);
    a.m->powerOn();
    a.frames(2);
    CHECK_EQ(scene::jumpTo(*a.m, prog, words), true);
    a.frames(3);
    CHECK_EQ(peek32(*a.m, 0x310008), 0u); // まだ例外は起きていない
    Blob saved;
    if (!save(*a.m, saved)) return;
    release(*a.m);
    a.frames(3);
    CHECK_EQ(peek32(*a.m, 0x310004), 1u);
    CHECK_EQ(peek32(*a.m, 0x310008), 1u);
    check(*a.m);
    const uint32_t wantSum = a.checksum();

    Box b(config);
    b.m->setIplRom(rom.b, sizeof rom.b);
    b.m->powerOn();
    b.frames(2);
    startScene(b, false); // 保留のない別の場面
    b.frames(3);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    if (err) printf("  %s\n", err);
    release(*b.m);
    b.frames(3);
    CHECK_EQ(peek32(*b.m, 0x310004), 1u);
    CHECK_EQ(peek32(*b.m, 0x310008), 1u);
    check(*b.m);
    CHECK_EQ(b.checksum(), wantSum);
}

// 68882 (保留した例外)。処理ルーチンは FSAVE した IDLE のフレーム (BIU フラグの bit27 が 0 で
// 保留を表す) を写し、bit27 を立てて FRESTORE する
void fpuPending() {
    static const uint16_t prog[] = {
        0x41fa, 0x0036,                         //         LEA handler(PC),A0
        0x21c8, 0x00c8,                         //         MOVE.L A0,$C8.W (ベクタ 50: ゼロ除算)
        0xf23c, 0x9000, 0x0000, 0x0400,         //         FMOVE.L #$400,FPCR (ゼロ除算の例外を許す)
        0xf23c, 0x4000, 0x0000, 0x0001,         //         FMOVE.L #1,FP0
        0xf23c, 0x4020, 0x0000, 0x0000,         //         FDIV.L #0,FP0 (例外を保留する)
        0x4ab9, 0x0031, 0x0000,                 // loop:   TST.L $310000
        0x67f8,                                 //         BEQ.S loop
        0xf280, 0x0000,                         //         FNOP (保留の例外が起きる)
        0x23fc, 0x0000, 0x0001, 0x0031, 0x0004, //         MOVE.L #1,$310004
        0x60fe,                                 // done:   BRA.S done
        0xf327,                                 // handler: FSAVE -(A7)
        0x43f9, 0x0031, 0x0100,                 //         LEA $310100,A1
        0x244f,                                 //         MOVEA.L A7,A2
        0x700e,                                 //         MOVEQ #14,D0
        0x22da,                                 // copy:   MOVE.L (A2)+,(A1)+
        0x51c8, 0xfffc,                         //         DBRA D0,copy
        0x08ef, 0x0003, 0x0038,                 //         BSET #3,$38(A7) (BIU フラグの bit27)
        0xf35f,                                 //         FRESTORE (A7)+
        0x52b9, 0x0031, 0x0008,                 //         ADDQ.L #1,$310008
        0x4e73,                                 //         RTE
    };
    fpuPendingRun("68882 pending exception", 68030, prog, sizeof prog / 2, [](x68k::Machine& m) {
        CHECK_EQ(peek32(m, 0x310100 + 0x38) & 0x08000000u, 0u); // FSAVE したフレームは保留を表す
    });
}

// 68060 (例外の状態)。FPU は例外の状態 (EXCP) になり、次の FPU の命令の前の例外 (フォーマット $0、
// PC はその命令) として起こす。処理ルーチンは FSAVE した EXCP のフレーム (3 ロング。FSAVE で EXCP は解ける) を写し、
// フレームを捨てて RTE する。戻った先の FNOP は例外を起こさずに進む
void fpuPending060() {
    static const uint16_t prog[] = {
        0x41fa, 0x0036,                         //         LEA handler(PC),A0
        0x21c8, 0x00c8,                         //         MOVE.L A0,$C8.W (ベクタ 50: ゼロ除算)
        0xf23c, 0x9000, 0x0000, 0x0400,         //         FMOVE.L #$400,FPCR (ゼロ除算の例外を許す)
        0xf23c, 0x4000, 0x0000, 0x0001,         //         FMOVE.L #1,FP0
        0xf23c, 0x4020, 0x0000, 0x0000,         //         FDIV.L #0,FP0 (EXCP になる)
        0x4ab9, 0x0031, 0x0000,                 // loop:   TST.L $310000
        0x67f8,                                 //         BEQ.S loop
        0xf280, 0x0000,                         //         FNOP (保留の例外が起きる。戻ってきたらそのまま進む)
        0x23fc, 0x0000, 0x0001, 0x0031, 0x0004, //         MOVE.L #1,$310004
        0x60fe,                                 // done:   BRA.S done
        0xf327,                                 // handler: FSAVE -(A7)
        0x23df, 0x0031, 0x0100,                 //         MOVE.L (A7)+,$310100
        0x23df, 0x0031, 0x0104,                 //         MOVE.L (A7)+,$310104
        0x23df, 0x0031, 0x0108,                 //         MOVE.L (A7)+,$310108
        0x23ef, 0x0002, 0x0031, 0x010c,         //         MOVE.L 2(A7),$31010C (例外のフレームの PC)
        0x52b9, 0x0031, 0x0008,                 //         ADDQ.L #1,$310008
        0x4e73,                                 //         RTE
    };
    fpuPendingRun("68060 pending exception", 68060, prog, sizeof prog / 2, [](x68k::Machine& m) {
        CHECK_EQ(peek32(m, 0x310100) & 0xffffu, 0xe002u); // EXCP、DZ (ベクタ 50)
        CHECK_EQ(peek32(m, 0x31010c), scene::kCode + 0x28); // FNOP の番地
    });
}

// FPU を差し替える前のビルドが書いた固定データ (old_fpu_state_data.h) を読む。往復の試験 (上の 2 つ) は、保存と読み込みが
// 同時に変わると通ってしまう。読んだあとゲストのプログラムを進め、FP レジスタ、FPCR、FPSR、FPIAR と、保留の例外の
// ベクタ、FSAVE のフレーム (例外オペランドが入る) を、書いたビルドで動かしたときの値と比べる
void fpuOldState() {
    printf("FPU state written before #663\n");
    struct Old {
        const char* name;
        int cpu;
        const uint8_t* data;
        size_t size;
        uint32_t vector;
        uint32_t frame[15];
        uint32_t fp3[3];
        uint32_t fpcr, fpsr;
    };
    static const Old olds[] = {
        {"68882 SNAN", 68030, kOldFpuState68030Snan, sizeof kOldFpuState68030Snan, 0xd8,
         {0x1f380000, 0x14220000, 0, 0, 0, 0, 0, 0, 0, 0, 0x7fff0000, 0x80000000, 0x00001234, 0, 0x7400ffff},
         {0x70000000, 0xc1234567, 0x89abcdef}, 0x4000, 0x0a554088},
        {"68882 OVFL", 68030, kOldFpuState68030Ovfl, sizeof kOldFpuState68030Ovfl, 0xd4,
         {0x1f380000, 0x0da30000, 0, 0, 0, 0, 0, 0, 0, 0, 0x70000000, 0xc1234567, 0x89abcdef, 0, 0x7400ffff},
         {0x7fff0000, 0, 0}, 0x1000, 0x02551248},
        {"68060 SNAN", 68060, kOldFpuState68060Snan, sizeof kOldFpuState68060Snan, 0xd8,
         {0x7fffe006, 0x80000000, 0x00001234},
         {0x70000000, 0xc1234567, 0x89abcdef}, 0x4000, 0x0a554088},
        {"68060 OVFL", 68060, kOldFpuState68060Ovfl, sizeof kOldFpuState68060Ovfl, 0xd4,
         {0x7000e005, 0xc1234567, 0x89abcdef},
         {0x70000000, 0xc1234567, 0x89abcdef}, 0x1000, 0x0a551208},
    };
    static const uint32_t fpRegs[8][3] = {
        {0x3fff0000, 0x80000000, 0},          // 1.0
        {0xc0000000, 0xa0000000, 0},          // -2.5
        {0, 0, 0},                            // 0
        {0, 0, 0},                            // FP3 は olds[] の値
        {0x01000000, 0x81234567, 0x89abcdef}, // 小さい数
        {0x7fff0000, 0x80000000, 0x00001234}, // SNaN
        {0x40000000, 0xc0000000, 0},          // 3.0
        {0x40000000, 0xc90fdaa2, 0x2168c235}, // 円周率
    };
    static Rom rom;
    for (const Old& o : olds) {
        if (gYac && o.cpu != 68030) continue;
        std::vector<uint8_t> state;
        for (size_t i = 0; i + 1 < o.size; i += 2) state.insert(state.end(), o.data[i], o.data[i + 1]);
        for (uint8_t version : {30, 29}) {
            printf("  %s, version %d\n", o.name, version);
            CHECK_EQ(state[8], 30); // 版の番号
            std::vector<uint8_t> v = state;
            v[8] = version;
            x68k::Config config;
            config.setCpu(o.cpu);
            Box b(config);
            b.m->setIplRom(rom.b, sizeof rom.b);
            b.m->powerOn();
            b.frames(2);
            startScene(b, false); // 保留のない別の場面
            b.frames(3);
            const char* err = nullptr;
            CHECK_EQ(x68k::loadState(*b.m, v.data(), v.size(), err), true);
            if (err) printf("  %s\n", err);
            CHECK_EQ(peek32(*b.m, 0x310008), 0u); // まだ例外は起きていない
            scene::poke8(*b.m, 0x310003, 1);
            b.frames(3);
            CHECK_EQ(peek32(*b.m, 0x310004), 1u);
            CHECK_EQ(peek32(*b.m, 0x310008), 1u); // 例外は 1 回だけ
            CHECK_EQ(peek32(*b.m, 0x310140) >> 16, o.vector);
            for (uint32_t i = 0; i < 15; i++) {
                if (gYac && i == 1) continue; // コマンドの語: yac68k は、例外を知らせた FNOP の語が入る
                CHECK_EQ(peek32(*b.m, 0x310100 + 4 * i), o.frame[i]);
            }
            for (uint32_t r = 0; r < 8; r++)
                for (uint32_t i = 0; i < 3; i++)
                    CHECK_EQ(peek32(*b.m, 0x310200 + 12 * r + 4 * i), r == 3 ? o.fp3[i] : fpRegs[r][i]);
            CHECK_EQ(peek32(*b.m, 0x310300), o.fpcr);
            CHECK_EQ(peek32(*b.m, 0x310304), o.fpsr);
            CHECK_EQ(peek32(*b.m, 0x310308), 0x0030002cu); // 保留にした命令の番地。FNOP では変わらない
        }
    }
}
#endif

// 保存しない Machine、保存する Machine、保存したものを読む Machine の 3 つで同じプログラムを動かし、終わりの
// チェックサム (CPU のサイクル数、レジスタ、RAM、VRAM、画面) と保存が同じになるかを見る。
//   setup    電源を入れて 2 フレーム動かしたあとに呼ぶ (表を RAM に置く、プログラムへ飛ばすなど)
//   release  保存の時点で呼ぶ (プログラムの待ちを解く)。保存しない Machine でも同じ時点で呼ぶ
//   verify   終わりに 3 つの Machine それぞれで呼ぶ
template <class Setup, class Release, class Verify>
void threeWay(const char* name, const x68k::Config& config, int before, int after, Setup setup, Release release,
              Verify verify) {
    printf("%s\n", name);
    static Rom rom;
    auto start = [&](Box& x) {
        x.m->setIplRom(rom.b, sizeof rom.b);
        x.m->powerOn();
        x.frames(2);
    };
    Box n(config); // 保存しない
    start(n);
    setup(*n.m);
    n.frames(before);
    release(*n.m);
    n.frames(after);
    verify(*n.m);
    const uint32_t wantSum = n.checksum();

    Box a(config); // 保存する
    start(a);
    setup(*a.m);
    a.frames(before);
    Blob saved;
    if (!save(*a.m, saved)) return;
    release(*a.m);
    a.frames(after);
    verify(*a.m);
    CHECK_EQ(a.checksum(), wantSum); // 保存しても変わらない

    Box b(config); // 別の場面を動かしていたものに読む
    start(b);
    startScene(b, false);
    b.frames(5);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    if (err) printf("  %s\n", err);
    Blob again;
    save(*b.m, again);
    if (!same(saved, again)) {
        printf("  save after load differs\n");
        reportDiff(saved, again);
        failures++;
    }
    release(*b.m);
    b.frames(after);
    verify(*b.m);
    CHECK_EQ(b.checksum(), wantSum);
    Blob sn, sb;
    save(*n.m, sn);
    save(*b.m, sb);
    if (!same(sn, sb)) {
        printf("  states at the end differ\n");
        reportDiff(sn, sb);
        failures++;
    }
}

void poke32(x68k::Machine& m, uint32_t a, uint32_t v) {
    scene::poke16(m, a, (uint16_t)(v >> 16));
    scene::poke16(m, a + 2, (uint16_t)v);
}

// グラフィックの高速クリア (Video::advanceGraphicClear()) の要求だけの時と、途中のラスタで保存する
const uint32_t kClearFill = 0x5a5aa5a5;
int clearRows(x68k::Machine& m) { // 列 0 の、0 になった行の数
    int n = 0;
    for (uint32_t y = 0; y < 512; y++) n += m.video().gvramWord(y * 512) == 0;
    return n;
}
bool clearBit(x68k::Machine& m) { return (m.video().crtcRead(0x481) & 2) != 0; }
void startGraphicClear(x68k::Machine& m) {
    x68k::Video& v = m.video();
    auto crtc = [&](uint32_t n, uint16_t val) {
        v.crtcWrite(n * 2, (uint8_t)(val >> 8));
        v.crtcWrite(n * 2 + 1, (uint8_t)val);
    };
    crtc(20, 0x0316); // 31kHz、768x512、65536 色
    crtc(21, 0x000f);
    crtc(12, 0);
    crtc(13, 0);
    for (uint32_t o = 0; o < x68k::Video::GVRAM_SIZE; o++) v.gvramWrite(o, (uint8_t)(kClearFill >> 8 * (o & 3)));
    v.crtcWrite(0x481, 0x02);
}
// 垂直表示期間の始まりから数えて rasters ラスタが済むまで進める
void runClearTo(x68k::Machine& m, int rasters) {
    for (int i = 0; i < 1000000 && !clearBit(m); i++) m.run(16);
    for (int i = 0; i < 1000000 && clearRows(m) < rasters; i++) m.run(64);
    CHECK_EQ(clearBit(m), true);
    CHECK_EQ(clearRows(m), rasters);
}

void graphicClear() {
    for (int cpu : {68000, 68030, 68060}) {
        x68k::Config c;
        if (!c.setCpu(cpu)) continue;
        auto finished = [](x68k::Machine& m) {
            CHECK_EQ(clearRows(m), 512);
            CHECK_EQ(clearBit(m), false);
        };
        threeWay("graphic clear requested", c, 0, 3, startGraphicClear, [](x68k::Machine&) {}, finished);
        threeWay("graphic clear on the way", c, 0, 3,
                 [](x68k::Machine& m) {
                     startGraphicClear(m);
                     runClearTo(m, 200);
                 },
                 [](x68k::Machine&) {}, finished);
    }
    // 版 34 までのステート。要求だけなら、次の垂直表示期間から消す。実行中なら、前の版は始まりで全部を消していたので、もう何も
    // 消さず (消えたあとに書いた値が残る)、次の垂直表示期間の始まりで終わる
    printf("graphic clear in an old state\n");
    static Rom rom;
    for (uint32_t version : {31u, 32u, 33u, 34u})
        for (bool running : {false, true}) {
            x68k::Machine a, b;
            for (x68k::Machine* m : {&a, &b}) {
                m->setIplRom(rom.b, sizeof rom.b);
                m->powerOn();
                m->run(100000);
            }
            startGraphicClear(a);
            if (running) runClearTo(a, 100);
            std::vector<uint8_t> buf(x68k::stateSizeBound(a));
            size_t n = 0;
            const char* err = nullptr;
            CHECK_EQ(x68k::saveState(a, buf.data(), buf.size(), n, version), true);
            startGraphicClear(b); // 読む側が違う途中でも、読んだものになる
            runClearTo(b, 300);
            CHECK_EQ(x68k::loadState(b, buf.data(), n, err), true);
            CHECK_EQ(clearBit(b), running);
            CHECK_EQ(clearRows(b), running ? 100 : 0);
            const uint64_t frames = b.frameCount();
            while (b.frameCount() == frames) {
                CHECK_EQ(clearBit(b), running);
                b.run(200);
            }
            CHECK_EQ(clearBit(b), !running);
            CHECK_EQ(clearRows(b), running ? 100 : 0);
            b.runFrame();
            b.runFrame();
            CHECK_EQ(clearBit(b), false);
            CHECK_EQ(clearRows(b), running ? 100 : 512);
        }
    // インタレースの 1 回目の途中なら、2 回目の垂直表示期間でも消さない
    {
        x68k::Machine m;
        m.setIplRom(rom.b, sizeof rom.b);
        m.powerOn();
        m.run(100000);
        startGraphicClear(m);
        m.video().crtcWrite(41, 0x1a); // R20: 1024 ライン
        while (!clearBit(m)) m.run(16);
        const int rows = clearRows(m);
        std::vector<uint8_t> buf(x68k::stateSizeBound(m));
        size_t n = 0;
        const char* err = nullptr;
        CHECK_EQ(x68k::saveState(m, buf.data(), buf.size(), n, 33), true);
        CHECK_EQ(x68k::loadState(m, buf.data(), n, err), true);
        m.runFrame();
        CHECK_EQ(clearBit(m), true); // 2 回目
        m.runFrame();
        CHECK_EQ(clearBit(m), false);
        CHECK_EQ(clearRows(m), rows);
    }
}

#ifndef PIX68K_NO_CPU020

//030 MMU register round trip. Translation is disabled in this fixture;
// TT0 covers the supervisor program/data while the registers are exercised.
void mmu030() {
    static const uint16_t prog[] = {
        0x41f9, 0x0031, 0x0100, //         LEA $310100,A0
        0xf010, 0x4000,         //         PMOVE (A0),TC
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x0800,         //         PMOVE (A0),TT0
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x0c00,         //         PMOVE (A0),TT1
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x4c00,         //         PMOVE (A0),CRP
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x4800,         //         PMOVE (A0),SRP
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x6000,         //         PMOVE (A0),MMUSR
        0x4ab9, 0x0031, 0x0000, // wait:   TST.L $310000
        0x67f8,                 //         BEQ.S wait
        0x41f9, 0x0031, 0x0200, //         LEA $310200,A0
        0xf010, 0x4200,         //         PMOVE TC,(A0)
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x0a00,         //         PMOVE TT0,(A0)
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x0e00,         //         PMOVE TT1,(A0)
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x4e00,         //         PMOVE CRP,(A0)
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x4a00,         //         PMOVE SRP,(A0)
        0x5088,                 //         ADDQ.L #8,A0
        0xf010, 0x6200,         //         PMOVE MMUSR,(A0)
        0x23fc, 0x0000, 0x0001, 0x0031, 0x0004, // MOVE.L #1,$310004
        0x60fe,                 // done:   BRA.S done
    };
    static const uint32_t values[] = {
        0x00f08630, 0,          // TC (E = 0; register-only fixture)
        0x00ff8507, 0,          // TT0 (E = 1)
        0xc03f8143, 0,          // TT1 (E = 1)
        0x7fff0002, 0x00123450, // CRP
        0x80000003, 0x00234560, // SRP
        0xe2470000, 0,          // MMUSR
    };
    x68k::Config config;
    config.setCpu(68030);
    threeWay(
        "68030 MMU registers (TC, TT0, TT1, CRP, SRP, MMUSR)", config, 3, 3,
        [](x68k::Machine& m) {
            for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) poke32(m, 0x310100 + (uint32_t)i * 4, values[i]);
            CHECK_EQ(scene::jumpTo(m, prog, sizeof prog / 2), true);
        },
        [](x68k::Machine& m) { scene::poke8(m, 0x310003, 1); },
        [](x68k::Machine& m) {
            CHECK_EQ(peek32(m, 0x310004), 1u);
            for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
                // MMUSR は 16 ビット
                const uint32_t want = i == 10 ? values[i] : values[i];
                CHECK_EQ(peek32(m, 0x310200 + (uint32_t)i * 4), want);
            }
        });
}

// A stale030 ATC mapping must survive save/load; rebuilding it from changed
// descriptors would alter the MOVES result. Guest instruction encodings:PRM MOVES.
void mmu030Atc(bool cachedFault = false) {
    static const uint16_t prog[] = {
        0x4ab9, 0x0031, 0x0000, 0x67f8, // wait:TST.L$310000;BEQwait
        0x207c, 0x0040, 0x3000, // MOVEA.L#$403000,A0
        0x7001, 0x4e7b, 0x0000, // MOVEQ#1,D0;MOVEC D0,SFC
        0x0e90, 0x1000, // MOVES.L(A0),D1 (userFC1)
        0x23c1, 0x0031, 0x0008, // MOVE.L D1,$310008
        0x60fe
    };
    static const uint16_t faultProg[] = {
        0x4ab9, 0x0031, 0x0000, 0x67f8, // wait for release
        0x207c, 0x0040, 0x3000, // MOVEA.L#$403000,A0
        0xf010, 0x8211, // PTESTR#1,(A0),#0:cached fault remainsB+I
        0x43f9, 0x0031, 0x0008, // LEA$310008,A1
        0xf011, 0x6200, // PMOVE MMUSR,(A1)
        0x60fe
    };
    x68k::Config config; config.setCpu(68030); config.fpu030 = false;
    threeWay(cachedFault ? "030 cached fault survives save/load" : "030 stale mapping and noFPU save/load", config, 3, 3,
        [cachedFault](x68k::Machine& m) {
            CHECK_EQ(scene::jumpTo(m, cachedFault ? faultProg : prog,
                                  cachedFault ? sizeof faultProg / 2 : sizeof prog / 2), true);
            poke32(m, 0x320004, 0x321002);
            poke32(m, 0x32100c, cachedFault ? 0 : 0x330001);
            poke32(m, 0x330000, 0x12345678);
            poke32(m, 0x340000, 0x87654321);
            auto* c = m.cpu020();
            c->tc030_ = 0x80c0aa00;
            c->crp030_ = (uint64_t(0x7fff0002) << 32) | 0x320000;
            c->tt030_[0] = 0x00ff8153;
            c->updateMmu(); c->load030(0x403000, 1, false);
            poke32(m, 0x32100c, 0x340019); // no flush:ATC retains330000
        },
        [](x68k::Machine& m) { scene::poke8(m, 0x310003, 1); },
        [cachedFault](x68k::Machine& m) {
            CHECK_EQ(peek32(m, 0x310008), cachedFault ? 0x84000000u : 0x12345678u);
            CHECK_EQ(m.cpu020()->fpuEnabled030_, false);
        });
}

// 版 23 までの並びには 68030 の ATC がない。変換が無効でも ATC に項目があれば (PLOAD のあとなど)、古い版では書かない
void mmu030OldVersion() {
    x68k::Config config; config.setCpu(68030);
    Box a(config);
    std::vector<uint8_t> buf(x68k::stateSize(*a.m) + 4096);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(*a.m, buf.data(), buf.size(), n, x68k::STATE_MMU030 - 1), true);
    a.m->cpu020()->load030(0x403000, 1, false);
    CHECK_EQ(x68k::saveState(*a.m, buf.data(), buf.size(), n, x68k::STATE_MMU030 - 1), false);
    CHECK_EQ(x68k::saveState(*a.m, buf.data(), buf.size(), n), true);
}

// 68060 の MMU を有効にし、表を引いた結果が ATC と TLB に入っている状態で保存する。
//   - 論理アドレス $40000000 からの 64 ページを、表 (ルート $320000、ポインタ $320200、ページ $320400) で
//     物理アドレス $330000 からに割り当てる。命令は ITT0、$00000000-$3FFFFFFF のデータは DTT0 で変換しない
//   - 保存の前に 16 ページを読み書きする (表を引く。1 回ごとに時間がかかり、U と M のビットを書く)。
//     そのあと、ページ 3 のデスクリプタを PFLUSH せずに書き換える (ATC に残っている前の割り当てが使われ続ける)
//   - 保存のあとに 32 ページを読み書きする。前の 16 ページは表を引かず、ページ 3 は前の割り当てのままになる
// 読んだ側が ATC と TLB を空にして始めると、表を引き直す分だけサイクル数がずれ、ページ 3 は新しい割り当てに書く。
// キャッシュの制御レジスタ (CACR)、PCR、BUSCR も初期値でない値にし、終わりにメモリへ書き出す
const uint16_t kMmu060Prog[] = {
        0x203c, 0x0032, 0x0000, //         MOVE.L #$320000,D0
        0x4e7b, 0x0807,         //         MOVEC D0,SRP
        0x4e7b, 0x0806,         //         MOVEC D0,URP
        0x203c, 0x003f, 0xc000, //         MOVE.L #$003FC000,D0
        0x4e7b, 0x0006,         //         MOVEC D0,DTT0
        0x203c, 0x00ff, 0xc000, //         MOVE.L #$00FFC000,D0
        0x4e7b, 0x0004,         //         MOVEC D0,ITT0
        0x203c, 0xa080, 0x8000, //         MOVE.L #$A0808000,D0
        0x4e7b, 0x0002,         //         MOVEC D0,CACR
        0x203c, 0x0000, 0x0001, //         MOVE.L #1,D0
        0x4e7b, 0x0808,         //         MOVEC D0,PCR
        0x203c, 0xa000, 0x0000, //         MOVE.L #$A0000000,D0
        0x4e7b, 0x0008,         //         MOVEC D0,BUSCR
        0x203c, 0x0000, 0x8000, //         MOVE.L #$8000,D0
        0x4e7b, 0x0003,         //         MOVEC D0,TC
        0x207c, 0x4000, 0x0000, //         MOVEA.L #$40000000,A0
        0x700f,                 //         MOVEQ #15,D0
        0x5290,                 // l1:     ADDQ.L #1,(A0)
        0xd1fc, 0x0000, 0x1000, //         ADDA.L #$1000,A0
        0x51c8, 0xfff6,         //         DBRA D0,l1
        0x23fc, 0x0035, 0x0001, 0x0032, 0x040c, // MOVE.L #$00350001,$32040C (ページ 3 を $350000 に)
        0x4ab9, 0x0031, 0x0000, // wait:   TST.L $310000
        0x67f8,                 //         BEQ.S wait
        0x207c, 0x4000, 0x0000, //         MOVEA.L #$40000000,A0
        0x701f,                 //         MOVEQ #31,D0
        0x5290,                 // l2:     ADDQ.L #1,(A0)
        0xd1fc, 0x0000, 0x1000, //         ADDA.L #$1000,A0
        0x51c8, 0xfff6,         //         DBRA D0,l2
        0x41f9, 0x0031, 0x0200, //         LEA $310200,A0
        0x4e7a, 0x0002, 0x20c0, //         MOVEC CACR,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0808, 0x20c0, //         MOVEC PCR,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0008, 0x20c0, //         MOVEC BUSCR,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0003, 0x20c0, //         MOVEC TC,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0006, 0x20c0, //         MOVEC DTT0,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0004, 0x20c0, //         MOVEC ITT0,D0 / MOVE.L D0,(A0)+
        0x4e7a, 0x0807, 0x20c0, //         MOVEC SRP,D0 / MOVE.L D0,(A0)+
        0x23fc, 0x0000, 0x0001, 0x0031, 0x0004, // MOVE.L #1,$310004
        0x60fe,                 // done:   BRA.S done
};

// 表を RAM に置いて、上のプログラムへ飛ばす
void startMmu060(x68k::Machine& m) {
    poke32(m, 0x320000 + 0x20 * 4, 0x320200 | 3); // ルート: $40000000-$41FFFFFF
    poke32(m, 0x320200, 0x320400 | 3);            // ポインタ: $40000000-$4003FFFF
    for (uint32_t i = 0; i < 64; i++) poke32(m, 0x320400 + i * 4, (0x330000 + i * 0x1000) | 1);
    CHECK_EQ(scene::jumpTo(m, kMmu060Prog, sizeof kMmu060Prog / 2), true);
}

void mmu060() {
    x68k::Config config;
    config.setCpu(68060);
    threeWay(
        "68060 MMU (TC enabled, ATC and TLB filled, stale entry)", config, 3, 3, startMmu060,
        [](x68k::Machine& m) { scene::poke8(m, 0x310003, 1); },
        [](x68k::Machine& m) {
            CHECK_EQ(peek32(m, 0x310004), 1u);
            CHECK_EQ(peek32(m, 0x330000), 2u); // ページ 0: 保存の前と後に 1 回ずつ
            CHECK_EQ(peek32(m, 0x333000), 2u); // ページ 3: 前の割り当てのまま 2 回
            CHECK_EQ(peek32(m, 0x340000), 1u); // ページ 16: 後に 1 回
            // ページ 32 は使っていないので、$350000 は 0 のまま (ページ 3 を新しい割り当てで書くと 1 になる)
            CHECK_EQ(peek32(m, 0x350000), 0u);
            CHECK_EQ(peek32(m, 0x310200), 0xa0808000u); // CACR
            CHECK_EQ(peek32(m, 0x310204) & 0xff, 0x01u); // PCR の ESS
            CHECK_EQ(peek32(m, 0x310208), 0xa0000000u); // BUSCR
            CHECK_EQ(peek32(m, 0x31020c), 0x8000u);     // TC
            CHECK_EQ(peek32(m, 0x310210), 0x003fc000u); // DTT0
            CHECK_EQ(peek32(m, 0x310214), 0x00ffc000u); // ITT0
            CHECK_EQ(peek32(m, 0x310218), 0x320000u);   // SRP
        });
    // ページ 5 を、ローカルメモリの SIMM のない番地 ($10200000。読むと $FF、書いても変わらない) に割り当てる。
    // 読んだあとも同じ「何もつながっていない」ページを指すこと (SIMM のある番地に戻すと、ローカルメモリに書いてしまう。
    // ローカルメモリの中身は終わりのステートで比べる)
    x68k::Config hole;
    hole.setCpu(68060);
    hole.localMemSize = 1u << 20;
    threeWay(
        "68060 MMU (a page mapped to local memory without SIMM)", hole, 3, 3,
        [](x68k::Machine& m) {
            startMmu060(m);
            poke32(m, 0x320400 + 5 * 4, 0x10200000 | 1);
        },
        [](x68k::Machine& m) { scene::poke8(m, 0x310003, 1); },
        [](x68k::Machine& m) {
            CHECK_EQ(peek32(m, 0x310004), 1u);
            CHECK_EQ(peek32(m, 0x335000), 0u); // ページ 5 は RAM に書いていない
            CHECK_EQ(peek32(m, 0x334000), 2u);
        });
    if (gYac) return; // yac68k のステートは版 36 から
    // 版 6、7、8 の並び (TLB と ATC がない。版 8 は CD-ROM 装置の状態がある) で書いたものも読める。TLB と ATC は
    // 空から始まるので、表を引き直す (サイクル数は保存しなかったときと変わる)。プログラムは最後まで進み、ページ 3 は
    // 書き換えたあとの割り当てで書く
    static Rom rom;
    Box a(config);
    a.m->setIplRom(rom.b, sizeof rom.b);
    a.m->powerOn();
    a.frames(2);
    startMmu060(*a.m);
    a.frames(3);
    size_t prevSize = 0;
    for (uint32_t version : {6u, 7u, 8u}) {
        Box b(config);
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
        std::vector<uint8_t> old(x68k::stateSize(*a.m) + 4096); // 版 11 までの並びは、SPC の状態が今より大きい
        size_t n = 0;
        CHECK_EQ(x68k::saveState(*a.m, old.data(), old.size(), n, version), true);
        if (version == 7) CHECK_EQ(n, prevSize); // 版 6 と版 7 は同じ並び
        if (version == 8) CHECK_EQ(n > prevSize, true);
        prevSize = n;
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.m, old.data(), n, err), true);
        scene::poke8(*b.m, 0x310003, 1);
        b.frames(3);
        CHECK_EQ(peek32(*b.m, 0x310004), 1u);
        CHECK_EQ(peek32(*b.m, 0x330000), 2u);
        CHECK_EQ(peek32(*b.m, 0x333000), 1u);
        CHECK_EQ(peek32(*b.m, 0x350000), 1u);
    }
}
#endif

// 合わないものを読まないこと。読まなかったときに Machine を変えないこと
#ifndef PIX68K_NO_CPU020
// ステートの保存、大きさを数えるだけ (stateSize())、読めないステートの読み込み (並びの確認で止まる) では、68060 の
// サイクル数の数え方の状態 (分岐キャッシュ、命令の取り出しの位置) を変えない。途中で何度呼んでも、あとのサイクル数が同じ
void sizeKeepsTiming060() {
    printf("68060: saving, stateSize() and a rejected load keep the cycle counting state\n");
    static Rom rom;
    x68k::Config config;
    config.setCpu(68060);
    uint32_t sums[2];
    for (int k = 0; k < 2; k++) {
        Box a(config);
        a.m->setIplRom(rom.b, sizeof rom.b);
        a.m->powerOn();
        a.frames(2);
        startScene(a, true);
        // CPU の状態だけを書いたもの (下の CHECK で読ませる)
        static uint8_t cpuState[1 << 16];
        x68k::StateIO sv(x68k::StateIO::SAVE, cpuState, sizeof cpuState);
        a.m->cpu020()->state(sv);
        CHECK_EQ(sv.ok(), true);
        for (int f = 0; f < 20; f++) {
            a.m->run(12345); // フレームの途中で呼ぶ
            if (k == 1) {
                Blob whole; // ステートの全体を保存する
                save(*a.m, whole);
                x68k::stateSize(*a.m);
                // ゼロで埋めたものは、ヘッダの検査で断られる
                static uint8_t junk[64];
                const char* err = nullptr;
                CHECK_EQ(x68k::loadState(*a.m, junk, sizeof junk, err), false);
                // StateIO::SIZE と StateIO::CHECK を、CPU の state() に直接渡す
                x68k::StateIO sz(x68k::StateIO::SIZE, nullptr, 0);
                a.m->cpu020()->state(sz);
                x68k::StateIO ck(x68k::StateIO::CHECK, cpuState, sv.pos());
                a.m->cpu020()->state(ck);
                CHECK_EQ(ck.ok(), true);
                CHECK_EQ(ck.pos(), sv.pos());
            }
            a.frames(1);
        }
        sums[k] = a.checksum();
    }
    CHECK_EQ(sums[1], sums[0]);
}
#endif

#ifndef PIX68K_NO_CPU020
// 68030 / 68060 のコアは、動いている間、命令の前の検査 (止まっているか、割り込み、トレース) を省く (m68k/cpu020.h の
// attn_)。ステートを読んだあとは、読んだ状態で検査をやり直す: STOP で止まっている機械のステートを、ループを回っている
// (検査を省いている) 機械に読むと、止まったままになり、STOP の先の命令へ進まない
void loadStoppedCpu(int cpu) {
    printf("%d: a state saved in STOP keeps the CPU stopped on a machine that was running\n", cpu);
    static Rom rom;
    x68k::Config config;
    config.setCpu(cpu);
    // STOP #$2700 の先に、$310000 のロングを増やし続けるループを置く
    static const uint16_t prog[] = {0x4e72, 0x2700, 0x52b9, 0x0031, 0x0000, 0x60f8};
    Box a(config);
    a.m->setIplRom(rom.b, sizeof rom.b);
    a.m->powerOn();
    a.frames(2);
    for (uint32_t i = 0; i < 4; i++) scene::poke8(*a.m, 0x310000 + i, 0);
    CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
    a.frames(1);
    CHECK_EQ(isStopped(*a.m), true);
    Blob saved;
    if (!save(*a.m, saved)) return;

    Box b(config);
    b.m->setIplRom(rom.b, sizeof rom.b);
    b.m->powerOn();
    b.frames(2);
    CHECK_EQ(scene::jumpTo(*b.m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2), true);
    b.frames(1);
    b.m->run(1000);
    if (b.m->cpu020()) CHECK_EQ(b.m->cpu020()->attn_ & m68k::Cpu020::ATTN_CHECK, 0); // 検査を省いている
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    b.frames(2);
    CHECK_EQ(isStopped(*b.m), true);
    CHECK_EQ(peek32(*b.m, 0x310000), 0u);
}
#endif

#ifndef PIX68K_NO_CPU020
// 68030 / 68060 のコアは、STOP で止まっている間、区間の終わりまで 1 回で進める (Cpu020::stopUntil())。
// MFP のタイマ D (ディレイモード) の割り込みで STOP から起きるプログラムを、STOP の途中を含む所で保存し、読み込んだ
// 機械が、保存した機械と 1/SUB サイクルまで同じ時刻に起き、同じ所まで進むことを確かめる
// cross なら、前のコアで保存したものを yac68k で読む。時間の数え方が違うので、同じ時刻になることは見ない
void stopTimerWake(int cpu, bool cross = false) {
    printf("%d: STOP woken by MFP timer D, saved and loaded while stopped%s\n", cpu, cross ? " (previous core to yac68k)" : "");
    static Rom rom;
    x68k::Config config;
    config.setCpu(cpu);
    // STOP #$2000; ADDQ.L #1,$310000; BRA.S STOP。処理ルーチン ($311000) は ADDQ.L #1,$310004; RTE
    static const uint16_t prog[] = {0x4e72, 0x2000, 0x52b9, 0x0031, 0x0000, 0x60f4};
    static const uint16_t handler[] = {0x52b9, 0x0031, 0x0004, 0x4e73};
    auto start = [&](Box& b) {
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
        for (uint32_t i = 0; i < 8; i++) scene::poke8(*b.m, 0x310000 + i, 0);
        for (size_t i = 0; i < sizeof handler / 2; i++) scene::poke16(*b.m, 0x311000 + (uint32_t)i * 2, handler[i]);
        // MFP: ベクタ $40 (自動 EOI)、タイマ D だけ許可、1/4 分周で 250 カウント (約 250us ごと)
        poke32(*b.m, 0x44 * 4, 0x311000);
        scene::poke8(*b.m, 0xe88017, 0x40); // VR
        scene::poke8(*b.m, 0xe88007, 0x00); // IERA
        scene::poke8(*b.m, 0xe88013, 0x00); // IMRA
        scene::poke8(*b.m, 0xe88009, 0x10); // IERB
        scene::poke8(*b.m, 0xe88015, 0x10); // IMRB
        scene::poke8(*b.m, 0xe88025, 250);  // TDDR
        scene::poke8(*b.m, 0xe8801d, 0x01); // TCDCR (タイマ D を 1/4 分周)
    };
    Box a(config);
    start(a);
    CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
    a.frames(2);
    // 止まっている途中で保存する (区間の途中で終わる長さで進め、止まっているところで止める)
    a.m->run(37);
    for (int i = 0; i < 1000 && !isStopped(*a.m); i++) a.m->run(37);
    CHECK_EQ(isStopped(*a.m), true);
    Blob saved;
    if (!save(*a.m, saved)) return;
    a.m->run(12345);
    a.frames(3);

    if (cross) gYac = true;
    Box b(config);
    start(b);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    b.m->run(12345);
    b.frames(3);
    if (cross) { // STOP の次の命令から続き、割り込み 1 回にループを 1 回まわる
        gYac = false;
        for (int i = 0; i < 1000 && !isStopped(*b.m); i++) b.m->run(37);
        const uint32_t loops = peek32(*b.m, 0x310000), irqs = peek32(*b.m, 0x310004);
        CHECK_EQ(loops, irqs); // PC がずれていれば、読んだあとの最初の 1 回が合わない
        const uint32_t want = peek32(*a.m, 0x310004);
        CHECK_EQ(irqs + 2 >= want && irqs <= want + 2, true);
        return;
    }
    CHECK_EQ(b.m->cycles(), a.m->cycles());
    if (b.m->cpu020()) CHECK_EQ(b.m->cpu020()->sub_, a.m->cpu020()->sub_);
    CHECK_EQ(b.checksum(), a.checksum());
    CHECK_EQ(peek32(*b.m, 0x310000), peek32(*a.m, 0x310000));
    CHECK_EQ(peek32(*b.m, 0x310004), peek32(*a.m, 0x310004));
    // 起きた回数の期待値 (タイマ D の周期から決まる数) とは比べない。この試験は、保存した機械と読み込んだ機械が同じに
    // 進むことだけを見る。下は、起きてはまた止まることを繰り返していること (タイマ D の割り込みの数だけループを回る)
    CHECK_EQ(peek32(*a.m, 0x310004) > 100, true);
    CHECK_EQ(peek32(*a.m, 0x310000) + 1 >= peek32(*a.m, 0x310004), true);
    CHECK_EQ(peek32(*a.m, 0x310000) <= peek32(*a.m, 0x310004), true);
}
#endif

#ifndef PIX68K_NO_CPU020
// 68060 のサイクル数の数え方の状態 (分岐キャッシュなど) は、版 10 のステートに入っている。版 9 のステートには入って
// いないので、読み込むと空から始まる (読み込む前に覚えていたものも消える)
void timingState060() {
    printf("68060: the cycle counting state is in version 10; a version 9 state starts with it empty\n");
    static Rom rom;
    x68k::Config config;
    config.setCpu(68060);
    using m68k::Cpu020;
    // cacr と ess (PCR の ESS) を決めて場面を動かし、n サイクル進めたあと、同時実行の相手が決まっている所
    // (pairLead_ と pairDest_ が 0 でない) まで 1 サイクルずつ進める (ess のとき)
    auto start = [&](Box& x, uint32_t cacr, bool ess, int n) {
        x.m->setIplRom(rom.b, sizeof rom.b);
        x.m->powerOn();
        x.frames(2);
        startScene(x, true);
        Cpu020& c = *x.m->cpu020();
        c.cacr_ = cacr;
        c.updateCacheCosts();
        if (ess) c.pcr_ |= 1;
        x.frames(5);
        x.m->run(n); // フレームの途中
        for (int i = 0; ess && i < 200000 && !(c.pairLead_ && c.pairDest_); i++) x.m->run(1);
    };
    auto entries = [](const Cpu020& c) {
        int n = 0;
        for (uint8_t st : c.bcacheState060_) n += st != 0;
        return n;
    };
    const uint32_t EBC = 0x00800000u, EDC = 0x80000000u, EIC = 0x00008000u;
    // 保存する機械: 分岐キャッシュとスーパースカラが有効で、命令キャッシュは無効 (命令の取り出しの位置を持っている)
    Box a(config);
    start(a, EBC | EDC, true, 4321);
    const Cpu020& ca = *a.m->cpu020();
    CHECK_EQ(entries(ca) > 0, true);
    CHECK_EQ(ca.pairLead_ != 0, true);
    CHECK_EQ(ca.pairDest_ != 0, true);
    CHECK_EQ(ca.fetchValid_, true);
    const size_t cap = x68k::stateSize(*a.m) + 4096; // 版 9 の並びは、SPC の状態が今より大きい
    std::vector<uint8_t> v9(cap), v10(cap);
    size_t n9 = 0, n10 = 0;
    CHECK_EQ(x68k::saveState(*a.m, v9.data(), cap, n9, 9), true);
    CHECK_EQ(x68k::saveState(*a.m, v10.data(), cap, n10, 10), true);
    // 版 10 で増えたのは: 区切り 4 + pairLead_ 4 + pairDest_ 4 + foldOk060_ 1 + fetchValid_ 1 + fetchLong_ 4 +
    // 分岐キャッシュのアドレス 4 x 256 + 状態 256 (今の版は、SASI と SPC の状態の並びも違うので、版 10 の並びで比べる)
    {
        std::vector<uint8_t> old10(cap);
        size_t n10old = 0;
        CHECK_EQ(x68k::saveState(*a.m, old10.data(), cap, n10old, 10), true);
        CHECK_EQ(n10old, n9 + 4 + 4 + 4 + 1 + 1 + 4 + 4 * 256 + 256);
    }
    const char* err = nullptr;
    {
        // 版 9: 数え方の状態を持っている機械 (分岐を覚え、同時実行の相手と取り出しの位置が決まっている) に読むと、
        // どれも空になる
        Box b(config);
        start(b, EBC | EDC, true, 9876);
        const Cpu020& cb = *b.m->cpu020();
        CHECK_EQ(entries(cb) > 0, true);
        CHECK_EQ(cb.pairLead_ != 0, true);
        CHECK_EQ(cb.pairDest_ != 0, true);
        CHECK_EQ(cb.fetchValid_, true);
        CHECK_EQ(x68k::loadState(*b.m, v9.data(), n9, err), true);
        CHECK_EQ(entries(cb), 0);
        CHECK_EQ(cb.pairLead_, 0u);
        CHECK_EQ(cb.pairDest_, 0u);
        CHECK_EQ(cb.foldOk060_, false);
        CHECK_EQ(cb.fetchValid_, false);
        CHECK_EQ(cb.cacr_, ca.cacr_);
        CHECK_EQ(cb.pcr_, ca.pcr_);
        // 続けて動く
        b.frames(3);
        CHECK_EQ(b.m->halted(), false);
    }
    {
        // 版 10: 読み込む前は保存した機械と違う状態 (スーパースカラなし、命令キャッシュ有効、数え方の状態は空) にしておく。
        // 読むと保存した機械と同じ状態になり、続きのサイクル数も同じ
        Box c(config);
        start(c, EBC | EDC | EIC, false, 777);
        c.frames(3);
        c.m->cpu020()->clearTiming060();
        const Cpu020& cc = *c.m->cpu020();
        CHECK_EQ(cc.pairLead_, 0u);
        CHECK_EQ(cc.pairDest_, 0u);
        CHECK_EQ(cc.fetchValid_, false);
        CHECK_EQ(entries(cc), 0);
        CHECK_EQ(cc.pcr_ & 1, 0u);
        CHECK_EQ(x68k::loadState(*c.m, v10.data(), n10, err), true);
        CHECK_EQ(memcmp(cc.bcachePc060_, ca.bcachePc060_, sizeof ca.bcachePc060_), 0);
        CHECK_EQ(memcmp(cc.bcacheState060_, ca.bcacheState060_, sizeof ca.bcacheState060_), 0);
        CHECK_EQ(cc.pairLead_, ca.pairLead_);
        CHECK_EQ(cc.pairDest_, ca.pairDest_);
        CHECK_EQ(cc.foldOk060_, ca.foldOk060_);
        CHECK_EQ(cc.fetchValid_, ca.fetchValid_);
        CHECK_EQ(cc.fetchLong_, ca.fetchLong_);
        a.frames(10);
        c.frames(10);
        CHECK_EQ(c.m->cycles(), a.m->cycles());
        CHECK_EQ(c.checksum(), a.checksum());
    }
}
#endif

void rejects() {
    printf("rejects\n");
    static Rom rom;
    x68k::Config config;
    Box a(config);
    a.m->setIplRom(rom.b, sizeof rom.b);
    a.m->powerOn();
    a.frames(2);
    startScene(a, true);
    a.frames(5);
    Blob good;
    save(*a.m, good);
    Blob before;
    save(*a.m, before);

    auto expectReject = [&](const char* what, const uint8_t* data, size_t size, const char* want) {
        const char* err = nullptr;
        bool ok = x68k::loadState(*a.m, data, size, err);
        if (ok || !err || strcmp(err, want) != 0) {
            printf("  %s: loaded=%d error=%s (want %s)\n", what, ok, err ? err : "(none)", want);
            failures++;
        }
    };
    uint8_t* bad = new uint8_t[good.size];
    memcpy(bad, good.data, good.size);
    bad[8] = (uint8_t)(x68k::STATE_VERSION + 1); // 知らない版
    expectReject("version", bad, good.size, "unsupported state version");
    memcpy(bad, good.data, good.size);
    bad[0] = 'X';
    expectReject("magic", bad, good.size, "not a pix68k state file");
    memcpy(bad, good.data, good.size);
    bad[good.size / 2] ^= 0x40; // 中身
    expectReject("crc", bad, good.size, "state file is broken (CRC mismatch)");
    expectReject("truncated", good.data, good.size - 1, "state file is truncated");
    expectReject("short", good.data, 10, "not a pix68k state file");
    delete[] bad;

    Blob after;
    save(*a.m, after);
    if (!same(before, after)) {
        printf("  machine changed by a rejected load\n");
        reportDiff(before, after);
        failures++;
    }

    // 機種の違い: メイン RAM、クロック、IPL ROM
    x68k::Config ram2 = config;
    ram2.ramSize = 2u << 20;
    Box c(ram2);
    c.m->setIplRom(rom.b, sizeof rom.b);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*c.m, good.data, good.size, err), false);
    CHECK_EQ(err && !strcmp(err, "RAM size differs"), true);
    x68k::Config clk = config;
    clk.setClockMHz(10);
    Box d(clk);
    d.m->setIplRom(rom.b, sizeof rom.b);
    CHECK_EQ(x68k::loadState(*d.m, good.data, good.size, err), false);
    CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
    // 16MHz と 24MHz はシステムポートの値 ($FE) が同じでも、クロックの違いで読まない
    x68k::Config clk24 = config;
    CHECK_EQ(clk24.setClockMHz(24), true);
    Box d24(clk24);
    d24.m->setIplRom(rom.b, sizeof rom.b);
    CHECK_EQ(config.cpuHz, 16000000u);
    CHECK_EQ(x68k::loadState(*d24.m, good.data, good.size, err), false);
    CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
    Box e(config);
    Rom other;
    other.put16(0x0106, 0x4e71);
    e.m->setIplRom(other.b, sizeof other.b);
    CHECK_EQ(x68k::loadState(*e.m, good.data, good.size, err), false);
    CHECK_EQ(err && !strcmp(err, "IPL ROM differs"), true);
#ifndef PIX68K_NO_CPU020
    x68k::Config c030;
    c030.setCpu(68030);
    Box f(c030);
    f.m->setIplRom(rom.b, sizeof rom.b);
    CHECK_EQ(x68k::loadState(*f.m, good.data, good.size, err), false);
    CHECK_EQ(err && !strcmp(err, "CPU model differs"), true);
    {
        // 060turbo の 50MHz、75MHz、100MHz のステートは互いに読まない (ヘッダの CPU のクロック)
        x68k::Config c50;
        c50.setCpu(68060);
        Box g50(c50);
        g50.m->setIplRom(rom.b, sizeof rom.b);
        g50.m->powerOn();
        g50.m->runFrame();
        Blob s060;
        save(*g50.m, s060);
        x68k::Config c75 = c50;
        CHECK_EQ(c75.setClockMHz(75), true);
        Box g75(c75);
        g75.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*g75.m, s060.data, s060.size, err), false);
        CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
        Box g50b(c50);
        g50b.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*g50b.m, s060.data, s060.size, err), true);
        x68k::Config c100 = c50;
        CHECK_EQ(c100.setClockMHz(100), true);
        Box g100(c100);
        g100.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*g100.m, s060.data, s060.size, err), false);
        CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
        g100.m->powerOn();
        g100.m->runFrame();
        Blob s100;
        save(*g100.m, s100);
        CHECK_EQ(x68k::loadState(*g75.m, s100.data, s100.size, err), false);
        CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
        Box g100b(c100);
        g100b.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*g100b.m, s100.data, s100.size, err), true);
        // 好きなクロック: 60MHz のステートは 60MHz で読め、61MHz では読まない。古い書き方の clock=50 と speed060=120 は
        // clock=60 と同じ Config になるので、そのステートも読める
        x68k::Config c60 = c50;
        CHECK_EQ(c60.setClockMHz(60), true);
        Box g60(c60);
        g60.m->setIplRom(rom.b, sizeof rom.b);
        g60.m->powerOn();
        g60.m->runFrame();
        Blob s60;
        save(*g60.m, s60);
        x68k::Config c61 = c50;
        CHECK_EQ(c61.setClockMHz(61), true);
        Box g61(c61);
        g61.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*g61.m, s60.data, s60.size, err), false);
        CHECK_EQ(err && !strcmp(err, "CPU clock differs"), true);
        platform::Settings legacy;
        legacy.cpu = 68060;
        legacy.clockMHz = 50;
        legacy.speed060 = 120;
        x68k::Config cOld;
        legacy.toConfig(cOld);
        CHECK_EQ(cOld.cpuHz, 60000000u);
        cOld.localMemSize = c60.localMemSize; // Settings の既定 (128MB) ではなく、上の Config に合わせる
        cOld.ramSize = c60.ramSize;
        Box gOld(cOld);
        gOld.m->setIplRom(rom.b, sizeof rom.b);
        CHECK_EQ(x68k::loadState(*gOld.m, s60.data, s60.size, err), true);
        if (err) printf("  legacy speed060 config: %s\n", err);
    }
#endif
}

// Sound の写し: 音の状態は写り、出力の周波数は写らない
void soundCopy() {
    printf("copySoundState\n");
    x68k::Sound a, b;
    a.setOutputRate(48000);
    b.setOutputRate(0);
    a.opmWrite(1, 0x14);
    a.opmWrite(3, 0x2a); // タイマを動かす
    a.advance(100000);
    x68k::copySoundState(a, b);
    CHECK_EQ(b.outputRate(), 0);
    CHECK_EQ(b.opm().reg(0x14), 0x2a);
    CHECK_EQ(b.opm().read(3), a.opm().read(3));
}

// OPM の BUSY (まだ立っていない間、立っている間) と、そのずれの続きも写る
void opmBusyCopy() {
    printf("OPM BUSY in the state\n");
    for (uint32_t gap : {0u, 2u, 3u, 4u, 5u, 6u, 30u, 63u, 66u, 67u, 68u, 69u, 70u, 200u}) {
        x68k::Sound a, b;
        a.setOutputRate(0);
        b.setOutputRate(0);
        a.opmWrite(1, 0x02);
        for (int i = 0; i < 7; i++) { // ずれの状態を進めておく
            a.opmWrite(3, 0);
            a.advance(100);
        }
        a.opmWrite(3, 0);
        a.advance(gap);
        x68k::copySoundState(a, b);
        for (int i = 0; i < 2000; i++) {
            CHECK_EQ(b.opm().read(3), a.opm().read(3));
            if (i % 90 == 89) {
                a.opmWrite(3, 0);
                b.opmWrite(3, 0);
            }
            a.advance(1);
            b.advance(1);
        }
    }
}

// 2 つの Sound の BUSY が、count 回書く間、1 クロックごとに同じか (ずれの擬似乱数の続きも比べることになる)
void checkSameBusy(x68k::Sound& a, x68k::Sound& b, int count) {
    int bad = 0;
    for (int i = 0; i < count; i++) {
        for (int c = 0; c < 90; c++) {
            bad += a.opm().read(3) != b.opm().read(3);
            a.advance(1);
            b.advance(1);
        }
        a.opmWrite(3, 0);
        b.opmWrite(3, 0);
    }
    CHECK_EQ(bad, 0);
}

// 立つ前と立ったあとの BUSY を Sound のステートに書いて読むと、続きが同じになる。書いた瞬間に BUSY を立てていた前の版の
// ステート (ずれの擬似乱数の場所は詰め物で 0、BUSY の残りは 0 から 64) も読め、残りの分だけ立ち、ずれは始めからになる
void opmBusyState() {
    printf("OPM BUSY: save and load, and states of the older version\n");
    x68k::Sound a;
    a.setOutputRate(0);
    a.opmWrite(1, 0x02);
    x68k::StateIO size(x68k::StateIO::SIZE, nullptr, 0);
    a.state(size);
    std::vector<uint8_t> buf(size.pos());
    auto store = [&] {
        x68k::StateIO io(x68k::StateIO::SAVE, buf.data(), buf.size());
        a.state(io);
        CHECK_EQ(io.ok(), true);
    };
    auto load = [&](x68k::Sound& s) {
        s.setOutputRate(0);
        x68k::StateIO io(x68k::StateIO::LOAD, buf.data(), buf.size());
        s.state(io);
        CHECK_EQ(io.ok(), true);
    };
    for (uint32_t gap : {0u, 1u, 2u, 3u, 5u, 30u, 65u}) {
        a.advance(100);
        a.opmWrite(3, 0);
        a.advance(gap);
        store();
        x68k::Sound b;
        load(b);
        checkSameBusy(a, b, 20);
    }
    // OPM の始めの位置: レジスタ 256 バイトの中の、書いた印から探す
    a.advance(100);
    for (int i = 0; i < 8; i++) {
        a.opmWrite(1, (uint8_t)(0x60 + i));
        a.opmWrite(3, (uint8_t)(0x71 - 3 * i));
    }
    store();
    size_t opm = 0;
    int found = 0;
    for (size_t at = 0; at + sizeof(x68k::Opm) <= buf.size(); at++) {
        bool same = true;
        for (int i = 0; i < 8; i++) same = same && buf[at + 0x60 + (size_t)i] == (uint8_t)(0x71 - 3 * i);
        if (same) {
            opm = at;
            found++;
        }
    }
    CHECK_EQ(found, 1);
    if (found != 1) return;
    CHECK_EQ(buf[opm + 258] != 0 || buf[opm + 259] != 0, true); // 今の版では擬似乱数が入っている
    for (uint32_t left = 0; left <= 64; left++) {
        buf[opm + 258] = buf[opm + 259] = 0;
        buf[opm + 260] = (uint8_t)left;
        buf[opm + 261] = buf[opm + 262] = buf[opm + 263] = 0;
        x68k::Sound b, fresh;
        load(b);
        fresh.setOutputRate(0);
        uint32_t seen = 0;
        while (seen < 100 && (b.opm().read(3) & 0x80)) {
            b.advance(1);
            seen++;
        }
        CHECK_EQ(seen, left);
        b.opmWrite(1, 0x02);
        fresh.opmWrite(1, 0x02);
        checkSameBusy(b, fresh, 5);
    }
}

// 合成する側 (別のコア) は、音を作りながら記録を当てる。BUSY もずれの擬似乱数も、記録した側と同じになる
void opmBusyReplay() {
    printf("OPM BUSY after replaying the journal\n");
    static uint32_t ring[1u << 12];
    static int16_t audio[2 * 4096];
    x68k::VideoJournal j;
    j.init(ring, 12);
    x68k::Sound m, r;
    m.setOutputRate(0);
    r.setOutputRate(48000);
    m.setJournal(&j);
    x68k::Mercury* unit = nullptr;
    m.opmWrite(1, 0x02);
    for (uint32_t i = 0; i < 600; i++) {
        m.opmWrite(3, 0);
        // 立つ前、立つころ、立っている間、消えたあとのどこでも比べる
        m.advance(i % 3 == 0 ? i % 8 : i % 3 == 1 ? 40 + i % 32 : 80 + i % 7);
        m.flushJournal();
        const uint32_t* e;
        while (unsigned n = j.available(e)) {
            for (unsigned k = 0; k < n; k++) r.replay(e[k], unit);
            j.consume(n);
        }
        CHECK_EQ(r.opm().read(3), m.opm().read(3));
        while (r.ring().drain(audio, 4096) > 0) {
        }
    }
    m.setJournal(nullptr);
    r.setOutputRate(0);
    checkSameBusy(m, r, 200);
}

// ステートを読んだあと、ADPCM のクロック・左右・分周を読む前の値に戻すと、合成する側 (記録を当てる Sound) にも届く
void soundLinesAfterLoad() {
    printf("sound lines after load\n");
    static uint32_t ring[1u << 12];
    x68k::VideoJournal j;
    j.init(ring, 12);
    x68k::Sound m, r; // m は記録する側 (Machine の Sound)、r は記録を当てる側 (コア 3)
    m.setJournal(&j);
    x68k::Mercury* unit = nullptr; // まーきゅりーゆにっとはつながない
    auto drain = [&]() {
        m.flushJournal();
        const uint32_t* e;
        while (unsigned n = j.available(e)) {
            for (unsigned i = 0; i < n; i++) r.replay(e[i], unit);
            j.consume(n);
        }
    };
    m.setAdpcmLines(true, 3, 2); // S
    drain();
    x68k::StateIO size(x68k::StateIO::SIZE, nullptr, 0);
    m.state(size);
    uint8_t* buf = new uint8_t[size.pos()];
    x68k::StateIO save(x68k::StateIO::SAVE, buf, size.pos());
    m.state(save);
    CHECK_EQ(save.ok(), true);
    m.setAdpcmLines(false, 1, 0); // L
    drain();
    CHECK_EQ(r.adpcm().lines(), m.adpcm().lines());
    x68k::StateIO load(x68k::StateIO::LOAD, buf, size.pos());
    m.state(load); // S に戻る
    CHECK_EQ(load.ok(), true);
    x68k::copySoundState(m, r);
    CHECK_EQ(r.adpcm().lines(), m.adpcm().lines());
    m.setAdpcmLines(false, 1, 0); // 読む前の値 L に戻す
    drain();
    CHECK_EQ(m.adpcm().lines(), 0x01u);
    CHECK_EQ(r.adpcm().lines(), m.adpcm().lines());
    m.setJournal(nullptr);
    delete[] buf;
}

// 外付け SCSI ボード (CZ-6BS1 相当) の SPC で、CD-ROM (ID 6) から 1 ブロックを読んでいる途中に保存する。
// ボードの ROM はテスト用の値で埋めたもの (ドライバは動かさず、SPC のレジスタを直接触る)
struct ScsiRig {
    static constexpr uint32_t HD_BLOCKS = 64, CD_BLOCKS = 16;
    uint8_t hd[HD_BLOCKS * 512];
    uint8_t cd[CD_BLOCKS * 2048];
    x68k::HardDiskImage hdImg, cdImg;
    ScsiRig() {
        for (uint32_t i = 0; i < sizeof hd; i++) hd[i] = (uint8_t)(i * 7 + 1);
        for (uint32_t i = 0; i < sizeof cd; i++) cd[i] = (uint8_t)(i * 13 + (i >> 11));
        hdImg.load(hd, sizeof hd, 512, false);
        cdImg.load(cd, sizeof cd, 2048, true);
    }
};

uint8_t g_boardRom[x68k::Machine::SCSI_EX_ROM_SIZE];

void setupBoard(Box& b, ScsiRig& rig) {
    static Rom rom;
    for (uint32_t i = 0; i < sizeof g_boardRom; i++) g_boardRom[i] = (uint8_t)(i ^ 0x5a);
    b.m->setIplRom(rom.b, sizeof rom.b);
    CHECK_EQ(b.m->setScsiExRom(g_boardRom, sizeof g_boardRom), true);
    b.m->attachScsiEx(0, &rig.hdImg);
    b.m->attachScsiEx(6, &rig.cdImg, true);
    b.m->powerOn();
}

void spcTc(x68k::Spc& s, uint32_t n) {
    s.write(x68k::Spc::TCH, (uint8_t)(n >> 16));
    s.write(x68k::Spc::TCM, (uint8_t)(n >> 8));
    s.write(x68k::Spc::TCL, (uint8_t)n);
}

// 転送中のデータを n バイトまで受け取る。受け取った数を返す
uint32_t spcRead(x68k::Spc& s, uint8_t* out, uint32_t n) {
    uint32_t i = 0;
    while (i < n && (s.read(x68k::Spc::SSTS) & x68k::Spc::SSTS_TRIP) && !(s.read(x68k::Spc::SSTS) & x68k::Spc::SSTS_EMPTY))
        out[i++] = s.read(x68k::Spc::DREG);
    return i;
}

void scsiBoard() {
    printf("SCSI board (CD-ROM read in progress)\n");
    using x68k::Spc;
    x68k::Config config;
    ScsiRig rigA, rigB;
    Box a(config);
    setupBoard(a, rigA);
    a.frames(2);
    Spc& s = a.m->spcEx();
    spcTakeId7(s); // リセットの状態にして、自分の ID を 7 にする (続けて SCTL でリセットを解く)
    s.write(Spc::SCTL, 0x11);
    s.write(Spc::INTS, 0xff);
    // ID 6 を選ぶ
    s.write(Spc::PCTL, 0);
    s.write(Spc::TEMP, (uint8_t)(0x80 | 1 << 6));
    spcTc(s, 0x2000);
    s.write(Spc::SCMD, Spc::CMD_SELECT);
    CHECK_EQ(s.read(Spc::INTS), Spc::INTS_COMPLETE);
    s.write(Spc::INTS, 0xff);
    // READ(6): LBA 3 から 1 ブロック
    const uint8_t cdb[6] = {0x08, 0, 0, 3, 1, 0};
    s.write(Spc::PCTL, Spc::PH_COMMAND);
    spcTc(s, 6);
    s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
    for (int i = 0; i < 6; i++) s.write(Spc::DREG, cdb[i]);
    CHECK_EQ(s.read(Spc::INTS), Spc::INTS_COMPLETE);
    s.write(Spc::INTS, 0xff);
    CHECK_EQ(s.read(Spc::PSNS) & 7, Spc::PH_DATA_IN);
    s.write(Spc::PCTL, Spc::PH_DATA_IN);
    spcTc(s, 2048);
    s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
    static uint8_t got[2048];
    uint32_t n = spcRead(s, got, 700);
    CHECK_EQ(n, 700);
    a.frames(1);
    Blob saved;
    if (!save(*a.m, saved)) return;
    static uint8_t restA[2048], restB[2048];
    uint32_t na = spcRead(s, restA, sizeof restA);
    CHECK_EQ(na, 2048 - 700);
    CHECK_EQ(memcmp(got, rigA.cd + 3 * 2048, 700), 0);
    CHECK_EQ(memcmp(restA, rigA.cd + 3 * 2048 + 700, na), 0);
    a.frames(3);

    Box b(config);
    setupBoard(b, rigB);
    b.frames(5);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
    if (err) printf("  %s\n", err);
    uint32_t nb = spcRead(b.m->spcEx(), restB, sizeof restB);
    CHECK_EQ(nb, na);
    CHECK_EQ(memcmp(restA, restB, na), 0);
    b.frames(3);
    CHECK_EQ(b.checksum(), a.checksum());
    Blob sa, sb;
    save(*a.m, sa);
    save(*b.m, sb);
    if (!same(sa, sb)) {
        printf("  states after the SCSI read differ\n");
        reportDiff(sa, sb);
        failures++;
    }

    // ボードのない Machine と、ROM の違うボードには読まない
    Box c(config);
    static Rom rom;
    c.m->setIplRom(rom.b, sizeof rom.b);
    CHECK_EQ(x68k::loadState(*c.m, saved.data, saved.size, err), false);
    CHECK_EQ(err && !strcmp(err, "SCSI board ROM differs"), true);
    static uint8_t other[x68k::Machine::SCSI_EX_ROM_SIZE];
    memset(other, 0x33, sizeof other);
    c.m->setScsiExRom(other, sizeof other);
    CHECK_EQ(x68k::loadState(*c.m, saved.data, saved.size, err), false);
    CHECK_EQ(err && !strcmp(err, "SCSI board ROM differs"), true);

    // 違う種類の装置 (ID 6 にハードディスク) につないで読むと、転送の途中の状態は捨てる (読めるが、続きは来ない)
    ScsiRig rigC;
    Box d(config);
    static Rom rom2;
    d.m->setIplRom(rom2.b, sizeof rom2.b);
    d.m->setScsiExRom(g_boardRom, sizeof g_boardRom);
    d.m->attachScsiEx(6, &rigC.hdImg);
    d.m->powerOn();
    CHECK_EQ(x68k::loadState(*d.m, saved.data, saved.size, err), true);
    static uint8_t restD[2048];
    CHECK_EQ(spcRead(d.m->spcEx(), restD, sizeof restD), 0);
}

// ---------------------------------------------------------------- 周辺機器の動作の途中で保存する
//
// 周辺機器のレジスタを外から読み書きする手順を、短い区切り (ステップ) の並びにして書く。
//   N: 保存せずに、はじめから終わりまで動かす
//   A: ステップの境目ごとに保存しながら、はじめから終わりまで動かす (保存しても結果が変わらないこと)
//   B: 境目 k の保存を読み、k 番目から終わりまで動かす。これをすべての k について行う (1 つの Machine に次々に読むので、
//      読む前の状態は毎回違う)
// 終わりのチェックサム、保存、ディスクのイメージが N と同じになるかを見る。ディスクのイメージはステートに入らないので、
// B には A の境目 k の時点のイメージの写しを渡す。読んだ値は、ステップごとに決めた RAM の番地に書き残す (チェックサムに入る)
struct Env {
    static constexpr size_t FD_SIZE = 77 * 2 * 8 * 1024; // 2HD の XDF
    static constexpr size_t HD_SIZE = 512 * 256;         // SASI のイメージ (512 レコード)
    Box box;
    uint8_t* fd;
    uint8_t* hd;
    x68k::FloppyImage fdImg;
    x68k::HardDiskImage hdImg;
    ScsiRig scsi;
    Env(const x68k::Config& config, bool midi, bool board, bool fpu = false, bool mercury = false, bool cd = false)
        : box(config) {
        static Rom rom;
        fd = new uint8_t[FD_SIZE];
        hd = new uint8_t[HD_SIZE];
        for (size_t i = 0; i < FD_SIZE; i++) fd[i] = (uint8_t)(i * 5 + (i >> 10) + 3);
        for (size_t i = 0; i < HD_SIZE; i++) hd[i] = (uint8_t)(i * 11 + (i >> 8) + 1);
        CHECK_EQ(fdImg.load(fd, FD_SIZE, false, "test.xdf"), true);
        CHECK_EQ(hdImg.load(hd, HD_SIZE, 256, false), true);
        x68k::Machine& m = *box.m;
        m.setIplRom(rom.b, sizeof rom.b);
        if (midi) CHECK_EQ(m.setMidiBoard(true), true);
        if (fpu) CHECK_EQ(m.setFpuBoard(true), true);
        if (mercury) CHECK_EQ(m.setMercury(true), true);
        if (board) {
            for (uint32_t i = 0; i < sizeof g_boardRom; i++) g_boardRom[i] = (uint8_t)(i ^ 0x5a);
            CHECK_EQ(m.setScsiExRom(g_boardRom, sizeof g_boardRom), true);
            m.attachScsiEx(0, &scsi.hdImg);
            if (cd) m.attachScsiEx(6, &scsi.cdImg, true); // CD-ROM 装置
        }
        m.attachSasi(0, &hdImg);
        m.insertDisk(0, &fdImg);
        m.powerOn();
        box.frames(2);
    }
    ~Env() {
        box.m->ejectDisk(0);
        box.m->attachSasi(0, nullptr);
        fdImg.unload();
        delete[] fd;
        delete[] hd;
    }
    void out(uint32_t a, uint8_t v) { box.m->write8(a, v, m68k::FC_SUPER_DATA); }
    uint8_t in(uint32_t a) { return box.m->read8(a, m68k::FC_SUPER_DATA); }
    void out32(uint32_t a, uint32_t v) {
        for (int i = 0; i < 4; i++) out(a + (uint32_t)i, (uint8_t)(v >> (24 - 8 * i)));
    }
    // 時間を進める (音のリングはためない)
    void run(int64_t cycles) {
        static int16_t audio[2 * 4096];
        box.m->run(cycles);
        while (box.m->sound().ring().drain(audio, 4096) > 0) {
        }
    }
    // DMAC のチャネル ch を始める (割り込みは使わない)。チェーンなら mar は表の番地、count はブロックの数
    void dma(int ch, uint8_t ocr, uint32_t mar, uint32_t dar, uint16_t count) {
        const uint32_t b = 0xe84000 + (uint32_t)ch * 0x40;
        out(b + 0x00, 0xff); // CSR の終わりのビットを消す
        out(b + 0x04, 0x80); // DCR
        out(b + 0x05, ocr);
        out(b + 0x06, 0x04); // SCR: メモリの番地を増やす
        const bool chain = (ocr & 0x08) != 0;
        out(b + (chain ? 0x1a : 0x0a), (uint8_t)(count >> 8)); // BTC / MTC
        out(b + (chain ? 0x1b : 0x0b), (uint8_t)count);
        out32(b + (chain ? 0x1c : 0x0c), mar); // BAR / MAR
        out32(b + 0x14, dar);
        out(b + 0x29, 5); // MFC
        out(b + 0x31, 5); // DFC
        out(b + 0x39, 5); // BFC
        out(b + 0x07, 0x80); // CCR: STR
    }
};

struct Disks {
    std::vector<uint8_t> fd, hd, scsi;
    void take(const Env& e) {
        fd.assign(e.fd, e.fd + Env::FD_SIZE);
        hd.assign(e.hd, e.hd + Env::HD_SIZE);
        scsi.assign(e.scsi.hd, e.scsi.hd + sizeof e.scsi.hd);
    }
    void give(Env& e) const {
        memcpy(e.fd, fd.data(), fd.size());
        memcpy(e.hd, hd.data(), hd.size());
        memcpy(e.scsi.hd, scsi.data(), scsi.size());
    }
    bool same(const Disks& o) const { return fd == o.fd && hd == o.hd && scsi == o.scsi; }
};

// MIDI の音源の代わりに、届いたバイトを覚える
struct MidiLog : x68k::MidiOut {
    std::vector<uint8_t> bytes;
    void midiByte(uint8_t b) override { bytes.push_back(b); }
    void midiReset() override {}
};

// ステップ。log は、読んだ値を書き残してよい RAM の番地 (ステップごとに 256 バイト)
using Step = std::function<void(Env&, uint32_t log)>;
const uint32_t kLog = 0x3c0000;

void runScript(const char* name, const x68k::Config& config, bool midi, bool board, const std::vector<Step>& steps,
               const std::function<void(Env&)>& verify) {
    printf("%s (%zu save points)\n", name, steps.size() + 1);
    const size_t count = steps.size();
    auto prepare = [&](Env& e) {
        CHECK_EQ(scene::jumpTo(*e.box.m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2), true);
        e.box.frames(1);
    };
    // N
    Env n(config, midi, board);
    MidiLog midiN;
    n.box.m->setMidiOut(&midiN);
    prepare(n);
    for (size_t i = 0; i < count; i++) steps[i](n, kLog + (uint32_t)i * 256);
    const uint32_t wantSum = n.box.checksum();
    Blob wantState;
    save(*n.box.m, wantState);
    Disks wantDisks;
    wantDisks.take(n);
    verify(n); // レジスタを読むと時間が進むので、比べる値を取ったあとに呼ぶ

    // A
    std::vector<Blob> saved(count + 1);
    std::vector<Disks> disks(count + 1);
    std::vector<size_t> midiAt(count + 1);
    {
        Env a(config, midi, board);
        MidiLog midiA;
        a.box.m->setMidiOut(&midiA);
        prepare(a);
        for (size_t i = 0; i <= count; i++) {
            if (!save(*a.box.m, saved[i])) return;
            disks[i].take(a);
            midiAt[i] = midiA.bytes.size();
            if (i < count) steps[i](a, kLog + (uint32_t)i * 256);
        }
        CHECK_EQ(a.box.checksum(), wantSum);
        Disks d;
        d.take(a);
        CHECK_EQ(d.same(wantDisks), true);
        CHECK_EQ(midiA.bytes == midiN.bytes, true);
        if (!same(saved[count], wantState)) {
            printf("  saving changed the result\n");
            reportDiff(wantState, saved[count]);
            failures++;
        }
    }

    // B
    Env b(config, midi, board);
    MidiLog midiB;
    b.box.m->setMidiOut(&midiB);
    startScene(b.box, true); // A とは違う場面
    b.box.frames(3);
    int bad = 0;
    for (size_t k = 0; k <= count && bad < 3; k++) {
        const int before = failures;
        disks[k].give(b);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.box.m, saved[k].data, saved[k].size, err), true);
        if (err) printf("  %s\n", err);
        Blob again;
        save(*b.box.m, again);
        if (!same(saved[k], again)) {
            printf("  save after load differs\n");
            reportDiff(saved[k], again);
            failures++;
        }
        // 読んだときに音源へ送り直す分 (覚えている設定) は比べない。そのあとに届くバイトが、保存しなかったときの続きと同じ
        midiB.bytes.clear();
        for (size_t i = k; i < count; i++) steps[i](b, kLog + (uint32_t)i * 256);
        CHECK_EQ(b.box.checksum(), wantSum);
        Blob end;
        save(*b.box.m, end);
        if (!same(end, wantState)) {
            printf("  states at the end differ\n");
            reportDiff(wantState, end);
            failures++;
        }
        Disks d;
        d.take(b);
        CHECK_EQ(d.same(wantDisks), true);
        const std::vector<uint8_t> rest(midiN.bytes.begin() + (long)midiAt[k], midiN.bytes.end());
        CHECK_EQ(midiB.bytes == rest, true);
        if (failures != before) {
            printf("  ^ loaded at save point %zu of %zu\n", k, count);
            bad++;
        }
    }
}

// SASI: WRITE (CPU からの書き込みと DMAC のチャネル 1 を混ぜる)、FORMAT BLOCK、REQUEST SENSE、ASSIGN DRIVE、READ の
// それぞれの途中 (セレクション、コマンドの途中、データの途中、ステータス、メッセージ)
void sasiScript() {
    const uint32_t DATA = 0xe96001, STATUS = 0xe96003, SELECT = 0xe96007;
    std::vector<Step> st;
    auto command = [&](std::initializer_list<uint8_t> cmd, size_t split) {
        st.push_back([=](Env& e, uint32_t log) {
            e.out(SELECT, 1);
            scene::poke8(*e.box.m, log, e.in(STATUS));
        });
        st.push_back([=](Env& e, uint32_t) { e.out(STATUS, 0); });
        const std::vector<uint8_t> bytes(cmd);
        st.push_back([=](Env& e, uint32_t) {
            for (size_t i = 0; i < split; i++) e.out(DATA, bytes[i]);
        });
        st.push_back([=](Env& e, uint32_t log) {
            for (size_t i = split; i < bytes.size(); i++) e.out(DATA, bytes[i]);
            scene::poke8(*e.box.m, log, e.in(STATUS));
        });
    };
    auto finish = [&]() {
        st.push_back([=](Env& e, uint32_t log) {
            scene::poke8(*e.box.m, log, e.in(STATUS));
            scene::poke8(*e.box.m, log + 1, e.in(DATA)); // ステータス
        });
        st.push_back([=](Env& e, uint32_t log) {
            scene::poke8(*e.box.m, log, e.in(STATUS));
            scene::poke8(*e.box.m, log + 1, e.in(DATA)); // メッセージ
            scene::poke8(*e.box.m, log + 2, e.in(STATUS));
        });
    };
    auto frame = [&]() { st.push_back([](Env& e, uint32_t) { e.box.frames(1); }); };
    // WRITE: レコード 5 から 2 レコード。100 バイトを CPU から、200 バイトを DMAC で、残りを CPU から
    st.push_back([](Env& e, uint32_t) {
        for (uint32_t i = 0; i < 512; i++) scene::poke8(*e.box.m, 0x360000 + i, (uint8_t)(i * 7 + 9));
    });
    command({0x0a, 0, 0, 5, 2, 0}, 3);
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 0; i < 100; i++) e.out(DATA, (uint8_t)(i * 7 + 9));
    });
    frame();
    st.push_back([=](Env& e, uint32_t) { e.dma(1, 0x32, 0x360000 + 100, DATA, 200); });
    st.push_back([](Env& e, uint32_t) { e.run(3000); });
    st.push_back([=](Env& e, uint32_t log) {
        scene::poke8(*e.box.m, log, e.in(0xe84040)); // DMAC の CSR
        for (uint32_t i = 300; i < 512; i++) e.out(DATA, (uint8_t)(i * 7 + 9));
    });
    finish();
    // FORMAT BLOCK: レコード 66 から 33 レコード
    command({0x06, 0, 0, 66, 1, 0}, 5);
    finish();
    // 範囲の外の READ (エラー) のあとの REQUEST SENSE: 4 バイトのうち 2 バイトで区切る
    command({0x08, 0, 0xff, 0, 1, 0}, 2);
    finish();
    command({0x03, 0, 0, 0, 0, 0}, 1);
    const size_t senseStep = st.size();
    st.push_back([=](Env& e, uint32_t log) {
        for (uint32_t i = 0; i < 2; i++) scene::poke8(*e.box.m, log + i, e.in(DATA));
    });
    st.push_back([=](Env& e, uint32_t log) {
        for (uint32_t i = 0; i < 2; i++) scene::poke8(*e.box.m, log + i, e.in(DATA));
    });
    finish();
    // ASSIGN DRIVE: パラメータ 10 バイトのうち 4 バイトで区切る
    command({0xc2, 0, 0, 0, 0, 0}, 4);
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 0; i < 4; i++) e.out(DATA, (uint8_t)(0x10 + i));
    });
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 4; i < 10; i++) e.out(DATA, (uint8_t)(0x10 + i));
    });
    finish();
    // READ: レコード 5 から 2 レコード。150 バイトを CPU から、残りを DMAC で $370000 へ
    command({0x08, 0, 0, 5, 2, 0}, 5);
    st.push_back([=](Env& e, uint32_t log) {
        for (uint32_t i = 0; i < 150; i++) scene::poke8(*e.box.m, log + i, e.in(DATA));
    });
    frame();
    st.push_back([=](Env& e, uint32_t) { e.dma(1, 0xb2, 0x370000, DATA, 362); });
    st.push_back([](Env& e, uint32_t) { e.run(3000); });
    finish();
    st.push_back([](Env& e, uint32_t) { e.box.frames(3); });
    x68k::Config config;
    runScript("SASI: WRITE / FORMAT BLOCK / REQUEST SENSE / ASSIGN DRIVE / READ", config, false, false, st, [=](Env& e) {
        bool wrote = true, zero = true, read = true, kept = true;
        for (uint32_t i = 0; i < 512; i++) wrote = wrote && e.hd[5 * 256 + i] == (uint8_t)(i * 7 + 9);
        for (uint32_t i = 0; i < 33 * 256; i++) zero = zero && e.hd[66 * 256 + i] == 0;
        for (uint32_t i = 150; i < 512; i++) read = read && peek32(*e.box.m, 0x370000 + i - 150) >> 24 == (uint8_t)(i * 7 + 9);
        for (size_t i = 99 * 256; i < Env::HD_SIZE; i++) kept = kept && e.hd[i] == (uint8_t)(i * 11 + (i >> 8) + 1);
        CHECK_EQ(wrote, true);
        CHECK_EQ(zero, true);
        CHECK_EQ(read, true);
        CHECK_EQ(kept, true);
        // REQUEST SENSE の 1 バイト目: 番地が範囲の外
        // (bit7 は「番地が有効」)
        CHECK_EQ(peek32(*e.box.m, kLog + 256 * (uint32_t)senseStep) >> 24,
                 (uint32_t)(x68k::Sasi::SENSE_ADDRESS_VALID | x68k::Sasi::SENSE_INVALID_ADDRESS));
    });
}

// FDC: コマンドの途中、DMAC の転送の前と後、結果の途中、DMA を使わない読み書きのセクタの途中、フォーマット (WRITE ID) の途中
void fdcScript() {
    const uint32_t FSTAT = 0xe94001, FDATA = 0xe94003;
    std::vector<Step> st;
    auto command = [&](std::initializer_list<uint8_t> cmd, size_t split) {
        const std::vector<uint8_t> bytes(cmd);
        if (split)
            st.push_back([=](Env& e, uint32_t) {
                for (size_t i = 0; i < split; i++) e.out(FDATA, bytes[i]);
            });
        st.push_back([=](Env& e, uint32_t log) {
            for (size_t i = split; i < bytes.size(); i++) e.out(FDATA, bytes[i]);
            scene::poke8(*e.box.m, log, e.in(FSTAT));
        });
    };
    // 結果を読む。先に状態を読む (DMA を使わない転送は、状態を読んだときに結果のフェーズに移る)
    auto result = [&](uint32_t n, uint32_t split) {
        st.push_back([=](Env& e, uint32_t log) {
            scene::poke8(*e.box.m, log + 17, e.in(FSTAT));
            for (uint32_t i = 0; i < split; i++) scene::poke8(*e.box.m, log + i, e.in(FDATA));
        });
        st.push_back([=](Env& e, uint32_t log) {
            for (uint32_t i = split; i < n; i++) scene::poke8(*e.box.m, log + i, e.in(FDATA));
            scene::poke8(*e.box.m, log + 16, e.in(FSTAT));
        });
    };
    auto seek = [&](uint8_t cyl) {
        command({0x0f, 0x00, cyl}, 2);
        st.push_back([](Env& e, uint32_t) { e.run(2000); });
        command({0x08}, 0);
        result(2, 1);
    };
    // フォーマットで書く ID (C、H、R、N) の i バイト目
    auto id = [](uint32_t i) { return (uint8_t)(i % 4 == 0 ? 4 : i % 4 == 1 ? 0 : i % 4 == 2 ? i / 4 + 1 : 3); };
    st.push_back([](Env& e, uint32_t) {
        e.out(0xe94007, 0x80); // ドライブ 0 のモーター
        for (uint32_t i = 0; i < 4096; i++) scene::poke8(*e.box.m, 0x360000 + i, (uint8_t)(i * 13 + 5));
    });
    command({0x03, 0xdf, 0x02}, 1); // SPECIFY (DMA)
    command({0x07, 0x00}, 1);       // RECALIBRATE
    command({0x08}, 0);
    result(2, 1);
    // READ DATA (DMA): シリンダ 2 のセクタ 1 から。DMAC は 1500 バイトで終わる (2 つ目のセクタの途中)
    seek(2);
    command({0x46, 0x00, 2, 0, 1, 3, 8, 0x1b, 0xff}, 4);
    st.push_back([=](Env& e, uint32_t) { e.dma(0, 0xb2, 0x370000, FDATA, 1500); });
    st.push_back([](Env& e, uint32_t) { e.run(3000); });
    result(7, 3);
    // READ DATA (DMA を使わない): 2 セクタを、700 バイト、900 バイト、残りに分けて読む
    command({0x03, 0xdf, 0x03}, 0); // SPECIFY (ND)
    command({0x46, 0x00, 2, 0, 5, 3, 6, 0x1b, 0xff}, 8);
    for (uint32_t from : {0u, 700u, 1600u}) {
        const uint32_t to = from == 0 ? 700 : from == 700 ? 1600 : 2048;
        st.push_back([=](Env& e, uint32_t) {
            for (uint32_t i = from; i < to; i++) scene::poke8(*e.box.m, 0x380000 + i, e.in(FDATA));
        });
    }
    result(7, 0);
    // WRITE DATA (DMA): シリンダ 3 のセクタ 3 から 1324 バイト (2 つ目のセクタの途中で終わる)
    command({0x03, 0xdf, 0x02}, 0);
    seek(3);
    command({0x45, 0x00, 3, 0, 3, 3, 8, 0x1b, 0xff}, 6);
    st.push_back([](Env& e, uint32_t) { e.box.frames(1); });
    st.push_back([=](Env& e, uint32_t) { e.dma(0, 0x32, 0x360000, FDATA, 1324); });
    st.push_back([](Env& e, uint32_t) { e.run(3000); });
    result(7, 4);
    // WRITE DATA (DMA を使わない): シリンダ 3 の裏のセクタ 1 から 2 セクタを、500 バイトと残りに分けて書く
    command({0x03, 0xdf, 0x03}, 0);
    command({0x45, 0x04, 3, 1, 1, 3, 2, 0x1b, 0xff}, 1);
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 0; i < 500; i++) e.out(FDATA, (uint8_t)(i * 3 + 1));
    });
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 500; i < 2048; i++) e.out(FDATA, (uint8_t)(i * 3 + 1));
    });
    result(7, 0);
    // WRITE ID (フォーマット): シリンダ 4 の 8 セクタの ID (4 バイトずつ) を、10 バイトと残りに分けて書く
    seek(4);
    command({0x4d, 0x00, 3, 8, 0x1b, 0xe5}, 3);
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 0; i < 10; i++) e.out(FDATA, id(i));
    });
    st.push_back([=](Env& e, uint32_t) {
        for (uint32_t i = 10; i < 32; i++) e.out(FDATA, id(i));
    });
    result(7, 2);
    st.push_back([](Env& e, uint32_t) { e.box.frames(3); });
    x68k::Config config;
    runScript("FDC: READ DATA / WRITE DATA / WRITE ID, with and without DMA", config, false, false, st, [](Env& e) {
        auto at = [](int cyl, int head, int r) { return (size_t)((cyl * 2 + head) * 8 + r - 1) * 1024; };
        auto orig = [](size_t i) { return (uint8_t)(i * 5 + (i >> 10) + 3); };
        bool dmaRead = true, pioRead = true, dmaWrite = true, pioWrite = true, format = true;
        for (uint32_t i = 0; i < 1500; i++) dmaRead = dmaRead && peek32(*e.box.m, 0x370000 + i) >> 24 == orig(at(2, 0, 1) + i);
        for (uint32_t i = 0; i < 2048; i++) pioRead = pioRead && peek32(*e.box.m, 0x380000 + i) >> 24 == orig(at(2, 0, 5) + i);
        for (uint32_t i = 0; i < 1024; i++) dmaWrite = dmaWrite && e.fd[at(3, 0, 3) + i] == (uint8_t)(i * 13 + 5);
        for (uint32_t i = 0; i < 2048; i++) pioWrite = pioWrite && e.fd[at(3, 1, 1) + i] == (uint8_t)(i * 3 + 1);
        for (uint32_t i = 0; i < 8192; i++) format = format && e.fd[at(4, 0, 1) + i] == 0xe5;
        CHECK_EQ(dmaRead, true);
        CHECK_EQ(pioRead, true);
        CHECK_EQ(dmaWrite, true);
        CHECK_EQ(pioWrite, true);
        CHECK_EQ(format, true);
    });
}

// ADPCM を DMAC のチャネル 3 (アレイチェーン 2 ブロック) で再生している途中と、OPM の音とタイマが動いている途中
void adpcmScript() {
    std::vector<Step> st;
    st.push_back([](Env& e, uint32_t) {
        x68k::Machine& m = *e.box.m;
        // アレイチェーンの表: $360000 から 300 バイト、$361000 から 400 バイト
        poke32(m, 0x320000, 0x00330000);
        scene::poke16(m, 0x320004, 300);
        poke32(m, 0x320006, 0x00331000);
        scene::poke16(m, 0x32000a, 400);
        for (uint32_t i = 0; i < 0x2000; i++) scene::poke8(m, 0x360000 + i, (uint8_t)(i * 37 + (i >> 3)));
        auto opm = [&](uint8_t r, uint8_t v) {
            e.out(0xe90001, r);
            e.out(0xe90003, v);
            e.run(200); // BUSY が消えるのを待つ
        };
        opm(0x20, 0xc7); // チャネル 0: 左右、CON 7
        opm(0x28, 0x4a);
        opm(0x18, 0xc0); // LFO
        opm(0x19, 0x7f);
        opm(0x38, 0x33); // PMS / AMS
        for (uint8_t op = 0; op < 4; op++) {
            opm((uint8_t)(0x40 + op * 8), 0x01);
            opm((uint8_t)(0x60 + op * 8), 0x10);
            opm((uint8_t)(0x80 + op * 8), 0x14);
            opm((uint8_t)(0xa0 + op * 8), 0x85);
            opm((uint8_t)(0xe0 + op * 8), 0x24);
        }
        opm(0x08, 0x78); // キーオン
        opm(0x10, 0xf0); // タイマ A
        opm(0x11, 0x02);
        opm(0x12, 0xfa); // タイマ B
        opm(0x14, 0x3f); // タイマを動かす
        e.out(0xe9a007, 0x92); // 8255: ポート C を出力に
        e.out(0xe9a005, 0x08); // ADPCM: 分周 512、左右とも出す
    });
    st.push_back([](Env& e, uint32_t) { e.dma(3, 0x3a, 0x320000, 0xe92003, 2); });
    st.push_back([](Env& e, uint32_t) { e.out(0xe92001, 0x02); }); // 再生開始
    for (int i = 0; i < 3; i++) st.push_back([](Env& e, uint32_t) { e.box.frames(1); });
    const size_t midStep = st.size();
    st.push_back([](Env& e, uint32_t log) {
        e.run(12345);
        scene::poke8(*e.box.m, log, e.in(0xe840c0));     // DMAC の CSR
        scene::poke8(*e.box.m, log + 1, e.in(0xe840cb)); // MTC の下位
        scene::poke8(*e.box.m, log + 2, e.in(0xe90003)); // OPM の状態
        scene::poke8(*e.box.m, log + 3, e.in(0xe92001)); // ADPCM の状態
    });
    for (int i = 0; i < 4; i++)
        st.push_back([](Env& e, uint32_t log) {
            e.box.frames(1);
            scene::poke8(*e.box.m, log, e.in(0xe840c0));
            scene::poke8(*e.box.m, log + 1, e.in(0xe840cb));
            scene::poke8(*e.box.m, log + 2, e.in(0xe90003));
        });
    st.push_back([](Env& e, uint32_t) { e.out(0xe92001, 0x01); }); // 停止 (残った値を 0 に近づけていく)
    st.push_back([](Env& e, uint32_t) { e.run(40000); });
    st.push_back([](Env& e, uint32_t log) {
        e.out(0xe90001, 0x08);
        e.out(0xe90003, 0x00); // キーオフ
        e.box.frames(3);
        scene::poke8(*e.box.m, log, e.in(0xe840c0));
    });
    x68k::Config config;
    runScript("ADPCM through DMAC channel 3 (array chain) with OPM voice and timers", config, false, false, st, [=](Env& e) {
        // 途中の境目では DMAC が動いていて、ADPCM は再生中 (ステータスは $40)
        CHECK_EQ(peek32(*e.box.m, kLog + 256 * (uint32_t)midStep) >> 24 & 0x08, 0x08u);
        CHECK_EQ(peek32(*e.box.m, kLog + 256 * (uint32_t)midStep + 3) >> 24, 0x40u);
        CHECK_EQ(e.in(0xe840c0) & 0x88, 0x80u); // 終わりには転送が終わっている
    });
}

// MIDI ボードで送信している途中 (FIFO にたまっているバイト、シフトレジスタのバイト、汎用タイマ)
void midiScript() {
    const uint32_t R1 = 0xeafa03, R4 = 0xeafa09, R5 = 0xeafa0b, R6 = 0xeafa0d;
    static const uint8_t song[] = {0xc0, 0x05, 0xb0, 0x07, 0x40, 0x90, 0x45, 0x7f,
                                   0x48, 0x7f, 0x80, 0x45, 0x40, 0xe0, 0x00, 0x50};
    std::vector<Step> st;
    st.push_back([=](Env& e, uint32_t) {
        e.out(R1, 0x80); // リセット
        e.out(R1, 4);
        e.out(R4, 0x08); // TRR: 31.25kbps
        e.out(R1, 8);
        e.out(R4, 0x40); // GTR
        e.out(R5, 0x01);
        e.out(R1, 5);
        e.out(R5, 0x01); // TCR: 送信する
        for (int i = 0; i < 10; i++) e.out(R6, song[i]);
    });
    for (int i = 0; i < 8; i++)
        st.push_back([=](Env& e, uint32_t log) {
            e.run(2100); // 1 バイト (320us、16MHz で 5120 サイクル) より短い
            e.out(R1, 5);
            scene::poke8(*e.box.m, log, e.in(R4)); // TSR
        });
    st.push_back([=](Env& e, uint32_t) {
        e.out(R1, 5);
        for (int i = 10; i < 16; i++) e.out(R6, song[i]);
    });
    for (int i = 0; i < 6; i++)
        st.push_back([=](Env& e, uint32_t log) {
            e.run(7000);
            e.out(R1, 5);
            scene::poke8(*e.box.m, log, e.in(R4));
        });
    st.push_back([](Env& e, uint32_t) { e.box.frames(3); });
    x68k::Config config;
    runScript("MIDI board: bytes in the FIFO and in the shift register", config, true, false, st, [](Env& e) {
        CHECK_EQ(peek32(*e.box.m, kLog + 256 * 1) >> 24 & 0x01, 0x01u); // 1 つ目の境目では送信中
        e.out(0xeafa03, 5);
        CHECK_EQ(e.in(0xeafa09) & 0x81, 0x80u); // 終わりには送り終えている
    });
}

// 外付け SCSI ボードの SPC で、WRITE(6) と READ(6) のコマンドの途中、データの途中、ステータスとメッセージの間
void scsiScript() {
    using x68k::Spc;
    std::vector<Step> st;
    auto note = [](Env& e, uint32_t a, uint8_t v) { scene::poke8(*e.box.m, a, v); };
    auto select = [&]() {
        st.push_back([=](Env& e, uint32_t log) {
            Spc& s = e.box.m->spcEx();
            s.write(Spc::INTS, 0xff);
            s.write(Spc::PCTL, 0);
            s.write(Spc::TEMP, 0x81);
            spcTc(s, 0x2000);
            s.write(Spc::SCMD, Spc::CMD_SELECT);
            note(e, log, s.read(Spc::INTS));
            s.write(Spc::INTS, 0xff);
        });
    };
    auto command = [&](std::initializer_list<uint8_t> cdb) {
        const std::vector<uint8_t> bytes(cdb);
        st.push_back([=](Env& e, uint32_t) {
            Spc& s = e.box.m->spcEx();
            s.write(Spc::PCTL, Spc::PH_COMMAND);
            spcTc(s, 6);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            for (int i = 0; i < 3; i++) s.write(Spc::DREG, bytes[(size_t)i]);
        });
        st.push_back([=](Env& e, uint32_t log) {
            Spc& s = e.box.m->spcEx();
            for (int i = 3; i < 6; i++) s.write(Spc::DREG, bytes[(size_t)i]);
            note(e, log, s.read(Spc::INTS));
            s.write(Spc::INTS, 0xff);
            note(e, log + 1, s.read(Spc::PSNS));
        });
    };
    auto finish = [&]() {
        for (int k = 0; k < 2; k++)
            st.push_back([=](Env& e, uint32_t log) {
                Spc& s = e.box.m->spcEx();
                note(e, log, s.read(Spc::PSNS));
                note(e, log + 1, s.read(Spc::TEMP));
                s.write(Spc::SCMD, Spc::CMD_SET_ACK);
                s.write(Spc::SCMD, Spc::CMD_RESET_ACK);
                note(e, log + 2, s.read(Spc::PSNS));
            });
    };
    st.push_back([](Env& e, uint32_t) {
        Spc& s = e.box.m->spcEx();
        spcTakeId7(s); // リセットの状態にして、自分の ID を 7 にする (続けて SCTL でリセットを解く)
        s.write(Spc::SCTL, 0x11);
        s.write(Spc::INTS, 0xff);
    });
    // WRITE(6): ブロック 4 から 2 ブロックを、300 バイトと残りに分けて書く
    select();
    command({0x0a, 0, 0, 4, 2, 0});
    st.push_back([=](Env& e, uint32_t) {
        Spc& s = e.box.m->spcEx();
        s.write(Spc::PCTL, Spc::PH_DATA_OUT);
        spcTc(s, 1024);
        s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
        for (uint32_t i = 0; i < 300; i++) s.write(Spc::DREG, (uint8_t)(i * 9 + 2));
    });
    st.push_back([](Env& e, uint32_t) { e.box.frames(1); });
    st.push_back([=](Env& e, uint32_t log) {
        Spc& s = e.box.m->spcEx();
        for (uint32_t i = 300; i < 1024; i++) s.write(Spc::DREG, (uint8_t)(i * 9 + 2));
        note(e, log, s.read(Spc::INTS));
        s.write(Spc::INTS, 0xff);
    });
    finish();
    // READ(6): 同じ 2 ブロックを、500 バイトと残りに分けて読む
    select();
    command({0x08, 0, 0, 4, 2, 0});
    st.push_back([=](Env& e, uint32_t) {
        Spc& s = e.box.m->spcEx();
        s.write(Spc::PCTL, Spc::PH_DATA_IN);
        spcTc(s, 1024);
        s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
        static uint8_t buf[500];
        const uint32_t n = spcRead(s, buf, 500);
        for (uint32_t i = 0; i < n; i++) scene::poke8(*e.box.m, 0x370000 + i, buf[i]);
    });
    st.push_back([](Env& e, uint32_t) { e.run(5000); });
    st.push_back([=](Env& e, uint32_t log) {
        Spc& s = e.box.m->spcEx();
        static uint8_t buf[524];
        const uint32_t n = spcRead(s, buf, 524);
        for (uint32_t i = 0; i < n; i++) scene::poke8(*e.box.m, 0x370000 + 500 + i, buf[i]);
        note(e, log, s.read(Spc::INTS));
        s.write(Spc::INTS, 0xff);
    });
    finish();
    st.push_back([](Env& e, uint32_t) { e.box.frames(3); });
    x68k::Config config;
    runScript("SCSI board: WRITE(6) / READ(6)", config, false, true, st, [](Env& e) {
        bool wrote = true, read = true;
        for (uint32_t i = 0; i < 1024; i++) {
            wrote = wrote && e.scsi.hd[4 * 512 + i] == (uint8_t)(i * 9 + 2);
            read = read && peek32(*e.box.m, 0x370000 + i) >> 24 == (uint8_t)(i * 9 + 2);
        }
        CHECK_EQ(wrote, true);
        CHECK_EQ(read, true);
    });
}

// ---------------------------------------------------------------- 壊れたステート
//
// ファイルが途中で切れた、ビットが変わった、という壊れ方は、長さと CRC で読む前に断る (rejects())。
// ここでは、中身を書き換えたうえで CRC を合わせ直したもの (別の版のプログラムが書いたファイルや、わざと作ったファイル)
// を読ませる。並びが合わなくなるもの、範囲の外の値になるものは断り (そのとき Machine は変わらない)、読んだものは
// そのあと動かしても範囲の外を読み書きしないこと。ASan / UBSan のビルドで動かして確かめる
uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = (crc & 1) ? 0xedb88320u ^ (crc >> 1) : crc >> 1;
    }
    return ~crc;
}

void put32le(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

// ヘッダの中身の大きさと CRC を、今の中身に合わせる
void fixHeader(uint8_t* data, size_t size) {
    put32le(data + 48, (uint32_t)(size - x68k::STATE_HEADER_SIZE));
    put32le(data + 52, 0);
    put32le(data + 56, crc32(data + x68k::STATE_HEADER_SIZE, size - x68k::STATE_HEADER_SIZE));
}

// 区切りの値 (StateIO::tag() の 4 文字) の位置。なければ 0
size_t findTag(const Blob& b, const char* tag, size_t from = x68k::STATE_HEADER_SIZE) {
    for (size_t i = from; i + 4 <= b.size; i++)
        if (b.data[i] == (uint8_t)tag[3] && b.data[i + 1] == (uint8_t)tag[2] && b.data[i + 2] == (uint8_t)tag[1] &&
            b.data[i + 3] == (uint8_t)tag[0])
            return i;
    return 0;
}

// いくつもの周辺機器を動作の途中にする (SASI の書き込み、FDC の読み込み、ADPCM の再生、OPM、MIDI の送信、SCSI ボードの読み込み)。
// frame が false なら、最後の 1 フレームを runFrame() でなく run() で進める (runFrame() は上限を超えた時刻を戻すので、
// 上限を超えたまま動かす試験で使う。Machine::rebaseTime())
void makeBusy(Env& e, bool midi, bool board, bool cd = false, bool frame = true) {
    x68k::Machine& m = *e.box.m;
    // SASI: WRITE の 100 バイト目まで
    e.out(0xe96007, 1);
    e.out(0xe96003, 0);
    for (uint8_t b : {0x0a, 0, 0, 5, 2, 0}) e.out(0xe96001, b);
    for (uint32_t i = 0; i < 100; i++) e.out(0xe96001, (uint8_t)i);
    // FDC: DMA を使わない READ DATA の 300 バイト目まで
    e.out(0xe94007, 0x80);
    for (uint8_t b : {0x03, 0xdf, 0x03}) e.out(0xe94003, b);
    for (uint8_t b : {0x46, 0x00, 0, 0, 1, 3, 8, 0x1b, 0xff}) e.out(0xe94003, b);
    for (uint32_t i = 0; i < 300; i++) e.in(0xe94003);
    // ADPCM を DMAC のチャネル 3 (アレイチェーン) で再生する。OPM の音とタイマ
    poke32(m, 0x320000, 0x00360000);
    scene::poke16(m, 0x320004, 3000);
    poke32(m, 0x320006, 0x00361000);
    scene::poke16(m, 0x32000a, 3000);
    for (uint32_t i = 0; i < 0x2000; i++) scene::poke8(m, 0x360000 + i, (uint8_t)(i * 37 + (i >> 3)));
    static const uint8_t kOpm[][2] = {{0x20, 0xc7}, {0x28, 0x4a}, {0x18, 0xc0}, {0x19, 0x7f}, {0x38, 0x33}, {0x80, 0x14},
                                      {0xe0, 0x24}, {0x08, 0x78}, {0x10, 0xf0}, {0x12, 0xfa}, {0x14, 0x3f}};
    for (const auto& rv : kOpm) {
        e.out(0xe90001, rv[0]);
        e.out(0xe90003, rv[1]);
        e.run(200); // BUSY が消えるのを待つ
    }
    e.out(0xe9a007, 0x92);
    e.out(0xe9a005, 0x08);
    e.dma(3, 0x3a, 0x320000, 0xe92003, 2);
    e.out(0xe92001, 0x02);
    if (midi) {
        e.out(0xeafa03, 0x80);
        e.out(0xeafa03, 4);
        e.out(0xeafa09, 0x08);
        e.out(0xeafa03, 8);
        e.out(0xeafa09, 0x40);
        e.out(0xeafa0b, 0x01);
        e.out(0xeafa03, 5);
        e.out(0xeafa0b, 0x01);
        for (uint8_t b : {0xc0, 0x05, 0xb0, 0x07, 0x40, 0x90, 0x45, 0x7f, 0x48, 0x7f}) e.out(0xeafa0d, b);
    }
    if (board) {
        using x68k::Spc;
        Spc& s = m.spcEx();
        spcTakeId7(s); // リセットの状態にして、自分の ID を 7 にする (続けて SCTL でリセットを解く)
        s.write(Spc::SCTL, 0x11);
        s.write(Spc::INTS, 0xff);
        s.write(Spc::PCTL, 0);
        s.write(Spc::TEMP, cd ? 0xc0 : 0x81); // CD-ROM 装置は ID 6
        spcTc(s, 0x2000);
        s.write(Spc::SCMD, Spc::CMD_SELECT);
        s.write(Spc::INTS, 0xff);
        s.write(Spc::PCTL, Spc::PH_COMMAND);
        static uint8_t buf[200];
        if (cd) {
            // READ TOC の応答 (CD-ROM 装置の中のバッファ) を 3 バイト読んだところ
            spcTc(s, 10);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            for (uint8_t b : {0x43, 0, 0, 0, 0, 0, 0, 0, 20, 0}) s.write(Spc::DREG, b);
            s.write(Spc::INTS, 0xff);
            s.write(Spc::PCTL, Spc::PH_DATA_IN);
            spcTc(s, 20);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            spcRead(s, buf, 3);
        } else {
            spcTc(s, 6);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            for (uint8_t b : {0x08, 0, 0, 4, 2, 0}) s.write(Spc::DREG, b);
            s.write(Spc::INTS, 0xff);
            s.write(Spc::PCTL, Spc::PH_DATA_IN);
            spcTc(s, 1024);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            spcRead(s, buf, sizeof buf);
        }
    }
    m.input().onKey(0x04, true);
    m.input().onKey(0x05, true);
    m.input().onMouse(30, -12, 1);
    if (frame) e.box.frames(1);
    else e.run((int64_t)m.cpuHz() / 55);
    m.input().onKey(0x04, false);
    e.run(30000);
}

// 読んだあとに、周辺機器のレジスタを読み書きしてから動かす
void exercise(Env& e, bool midi, bool board) {
    x68k::Machine& m = *e.box.m;
    e.in(0xe94001);
    for (int i = 0; i < 3; i++) e.in(0xe94003);
    e.out(0xe94003, 0x08);
    e.in(0xe96003);
    for (int i = 0; i < 3; i++) e.out(0xe96001, (uint8_t)(0x55 + i));
    e.in(0xe96001);
    for (uint32_t ch = 0; ch < 4; ch++) e.in(0xe84000 + ch * 0x40);
    e.in(0xe90003);
    e.in(0xe92001);
    e.in(0xe8a001); // RTC
    e.in(0xe98005); // SCC
    e.in(0xe9a001); // 8255
    for (uint32_t r = 1; r < 0x30; r += 2) e.in(0xe88000 + r); // MFP
    if (midi) {
        for (uint8_t g = 0; g < 10; g++) {
            e.out(0xeafa03, g);
            for (uint32_t r = 4; r < 8; r++) e.in(0xeafa01 + r * 2);
        }
        e.out(0xeafa03, 5);
        e.out(0xeafa0d, 0x90);
    }
    if (board) {
        using x68k::Spc;
        Spc& s = m.spcEx();
        for (int r = 0; r < 16; r++) s.read(r);
        s.write(Spc::DREG, 0x12);
        s.write(Spc::SCMD, Spc::CMD_SET_ACK);
        s.write(Spc::SCMD, Spc::CMD_RESET_ACK);
        s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
        for (int i = 0; i < 4; i++) s.read(Spc::DREG);
    }
    m.input().onKey(0x06, true);
    m.input().onMouse(-5, 9, 2);
    e.box.frames(2);
    m.input().onKey(0x06, false);
    e.box.frames(1);
}

volatile int g_round = 0;
#ifndef _WIN32
void onAlarm(int) {
    char msg[64];
    const int n = snprintf(msg, sizeof msg, "  round %d does not finish\n", g_round);
    if (n > 0 && write(1, msg, (size_t)n) < 0) {
    }
    _exit(1);
}
#endif
// 終わらなくなっていないかの見張り。seconds 秒たっても watchAlarm(0) で止めなければ、何回目かを出して終わる。
// Windows には alarm() と SIGALRM がないので見張らない (終わらなくなったときは、ctest の TIMEOUT で止まる)
void watchAlarm(unsigned seconds) {
#ifdef _WIN32
    (void)seconds;
#else
    signal(SIGALRM, onAlarm);
    alarm(seconds);
#endif
}

// start は、Env を作ったあとに呼ぶ (場面を始める)。rounds 回、書き換えたステートを読ませる
void corrupted(const char* name, const x68k::Config& config, bool midi, bool board,
               const std::function<void(Env&)>& start, uint32_t seed, bool fpu = false, bool mercury = false,
               bool cd = false) {
    int rounds = 150;
    if (const char* r = getenv("STATE_TEST_ROUNDS")) rounds = atoi(r);
    const bool verbose = getenv("STATE_TEST_VERBOSE") != nullptr;
    Env src(config, midi, board, fpu, mercury, cd);
    start(src);
    makeBusy(src, midi, board, cd);
    if (cd) {
        // CD-ROM 装置の中のバッファの転送の途中になっていること (なっていなければ、その部分を試していない)
        using x68k::Spc;
        CHECK_EQ(src.box.m->spcEx().read(Spc::PSNS) & (Spc::PSNS_BSY | 7), Spc::PSNS_BSY | Spc::PH_DATA_IN);
    }
    Blob good;
    if (!save(*src.box.m, good)) return;
    Disks disks;
    disks.take(src);
    // findTag() は 4 文字を逆の順で探す。CPU と FPU の区切り ("6000"、"6030"、"6882") は、ファイルの中でこの順に並ぶ値で
    // 書いてあるので、逆に書く ("0006"、"0306"、"2886")
    static const char* const kTags[] = {"MACH", "0006", "0306", "2886", "VID\0", "KEYB", "FDC ", "SND ", "SCC ", "MOUS",
                                        "SASI", "SPC ", "MIDI", "TIME", "TLB ", "6881", "MERC", "CD  ", "03CY", "06CY", "06FY"};
    std::vector<size_t> tagAt;
    for (const char* t : kTags) {
        for (size_t at = findTag(good, t); at; at = findTag(good, t, at + 4)) tagAt.push_back(at);
    }
    // ねらう区切りが見つかっていること (見つからなければ、その部分を重点的に書き換えていない)
    {
        const bool cpu020 = config.cpuModel != m68k::CpuModel::M68000;
        std::vector<const char*> need = {"MACH", "0006", "VID\0", "KEYB", "FDC ", "SND ", "SCC ", "MOUS", "SASI", "SPC ", "TIME"};
        if (cpu020 && gYac && config.cpuModel == m68k::CpuModel::M68060) need.insert(need.end(), {"06CY", "06FY"});
        else if (cpu020 && gYac) need.insert(need.end(), {"03CY", "2886"});
        else if (cpu020) need.insert(need.end(), {"0306", "2886", "TLB "});
        if (midi) need.push_back("MIDI");
        if (fpu) need.push_back("6881");
        if (mercury) need.push_back("MERC");
        if (cd) need.push_back("CD  "); // CD-ROM 装置の状態は、装置があるときだけ入る
        for (const char* t : need) {
            if (!findTag(good, t)) {
                printf("  tag %.4s not found in the state\n", t);
                failures++;
            }
        }
    }
    if (verbose) { // 書き換えた場所がどの部分かを調べるための、区切りの位置
        for (const char* t : kTags)
            for (size_t at = findTag(good, t); at; at = findTag(good, t, at + 4)) printf("  tag %.4s at %zu\n", t, at);
    }
    // VID のあとは VRAM が続くので、次の区切り (KEYB) の手前 (パレット、MFP) も狙う
    const size_t keyb = findTag(good, "KEYB");

    Env dst(config, midi, board, fpu, mercury, cd);
    start(dst);
    scene::Rng rng;
    rng.s = seed;
    if (const char* x = getenv("STATE_TEST_SEED")) rng.s ^= (uint32_t)strtoul(x, nullptr, 0) * 2654435761u;
    if (rng.s == 0) rng.s = 1;
    std::vector<uint8_t> bad(good.size);
    int loaded = 0, rejected = 0;
    for (int round = 0; round < rounds; round++) {
        memcpy(bad.data(), good.data, good.size);
        const int n = 1 + (int)(rng() % 4);
        for (int k = 0; k < n; k++) {
            if (rng() % 5 < 2) {
                // 複数バイトの値をまとめて書く (1 / 2 / 4 / 8 バイト。大きな数、符号の境目、桁の境目、乱数)。
                // 場所は、区切りのあと 6000 バイトまでか、KEYB の手前 12000 バイト (パレット、MFP など)
                static const uint64_t kValues[] = {0xffffffffffffffffull, 0x7fffffffull, 0x80000000ull, 0x10000ull, 0x100ull};
                const size_t width = (size_t)1 << (rng() % 4);
                const uint32_t pick = rng() % 6;
                const uint64_t value = pick < 5 ? kValues[pick] : (uint64_t)rng() << 32 | rng();
                size_t pos;
                if (rng() % 3 && !tagAt.empty()) pos = tagAt[rng() % tagAt.size()] + 4 + rng() % 6000;
                else if (keyb > 12000 + x68k::STATE_HEADER_SIZE) pos = keyb - 1 - rng() % 12000;
                else pos = x68k::STATE_HEADER_SIZE + rng() % (good.size - x68k::STATE_HEADER_SIZE);
                if (pos + width > good.size) pos = good.size - width;
                if (verbose) printf("  round %d: [%zu] %zu bytes <- %llx\n", round, pos, width, (unsigned long long)value);
                for (size_t i = 0; i < width; i++) bad[pos + i] = (uint8_t)(value >> (8 * i));
                continue;
            }
            size_t pos;
            const uint32_t where = rng() % 10;
            if (where < 6 && !tagAt.empty()) {
                pos = tagAt[rng() % tagAt.size()] + 4 + rng() % 400;
            } else if (where < 8 && keyb > 6000) {
                pos = keyb - 1 - rng() % 6000;
            } else {
                pos = x68k::STATE_HEADER_SIZE + rng() % (good.size - x68k::STATE_HEADER_SIZE);
            }
            if (pos >= good.size) pos = good.size - 1;
            uint8_t v;
            switch (rng() % 5) {
            case 0: v = (uint8_t)rng(); break;
            case 1: v = 0xff; break;
            case 2: v = (uint8_t)(bad[pos] ^ (1u << (rng() % 8))); break;
            case 3: v = 0x80; break;
            default: v = (uint8_t)(bad[pos] + 1); break;
            }
            if (verbose) printf("  round %d: [%zu] %02x -> %02x\n", round, pos, bad[pos], v);
            bad[pos] = v;
        }
        if (verbose) fflush(stdout);
        g_round = round;
        watchAlarm(60); // 読んだあとに動かしたとき、終わらなくなっていないか
        fixHeader(bad.data(), bad.size());
        disks.give(dst);
        Blob before;
        save(*dst.box.m, before);
        const char* err = nullptr;
        if (x68k::loadState(*dst.box.m, bad.data(), bad.size(), err)) {
            loaded++;
            // 読めたステートを動かすのにかかる時間に上限を置く (範囲の外の値で、周辺機器を進める繰り返しが
            // 長くなっていないか)。ふつうは 3 フレームで数ミリ秒 (ASan のビルドで 1 秒以下)
            const clock_t t0 = clock();
            exercise(dst, midi, board);
            const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
            if (secs > 5.0) {
                printf("  round %d: running the loaded state took %.1f s\n", round, secs);
                failures++;
            }
#ifndef PIX68K_NO_FPU_BOARD
            if (fpu) {
                x68k::FpuBoard& f = *dst.box.m->fpuBoard();
                for (int i = 0; i < 8; i++) f.write16(0x10 + (i & 1) * 2, (uint16_t)(0x4000 + i));
                for (int i = 0; i < 8; i++) f.read16(0x10 + (i & 1) * 2);
                f.read16(0x14);
                f.read16(0x04);
                for (int i = 0; i < 8; i++) f.read16(0x10 + (i & 1) * 2);
                f.write16(0x0a, 0x4000);
            }
#endif
            if (mercury) {
                for (uint32_t r : {0x90u, 0x91u, 0xa1u}) dst.in(0xecc000 + r);
                dst.out(0xecc080, 0x12);
                dst.out(0xecc081, 0x34);
                dst.box.frames(1);
            }
        } else {
            rejected++;
            Blob after;
            save(*dst.box.m, after);
            if (!same(before, after)) {
                printf("  round %d: machine changed by a rejected load (%s)\n", round, err ? err : "?");
                reportDiff(before, after);
                failures++;
            }
        }
    }
    watchAlarm(0);
    // 最後に、書き換えていないものを読めば、もとの続きと同じに動く
    disks.give(dst);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*dst.box.m, good.data, good.size, err), true);
    src.box.frames(3);
    dst.box.frames(3);
    CHECK_EQ(dst.box.checksum(), src.box.checksum());
    Blob sa, sb;
    save(*src.box.m, sa);
    save(*dst.box.m, sb);
    if (!same(sa, sb)) {
        printf("  states differ after loading the unmodified state\n");
        reportDiff(sa, sb);
        failures++;
    }
    printf("%s: %d rounds, %d loaded, %d rejected\n", name, rounds, loaded, rejected);
}

void corruptedAll() {
    auto cpuLoop = [](Env& e) {
        CHECK_EQ(scene::jumpTo(*e.box.m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2), true);
        e.box.frames(1);
    };
    x68k::Config c68000;
    corrupted("corrupted state (68000, MIDI board, SCSI board)", c68000, true, true, cpuLoop, 20261113);
    // 外付け SCSI ボードに CD-ROM 装置 (READ TOC の応答を読んでいる途中)
    corrupted("corrupted state (68000, SCSI board with CD-ROM)", c68000, false, true, cpuLoop, 4390, false, false, true);
    // 数値演算プロセッサボード (オペランドを待っている途中) とまーきゅりーゆにっと (FIFO にデータがある)
    // ボードを外したビルドでは、まーきゅりーゆにっとだけで行う
#ifdef PIX68K_NO_FPU_BOARD
    const bool fpu = false;
#else
    const bool fpu = true;
#endif
    corrupted("corrupted state (68000, FPU board, Mercury unit)", c68000, false, false,
              [&](Env& e) {
                  cpuLoop(e);
#ifndef PIX68K_NO_FPU_BOARD
                  e.box.m->fpuBoard()->write16(0x0a, 0x4000);
                  e.box.m->fpuBoard()->read16(0x00);
                  e.box.m->fpuBoard()->write16(0x10, 0x0001);
#endif
                  e.out(0xecc091, 0xbe); // 等倍、48kHz、L と R、ステレオ
                  for (uint32_t i = 0; i < 6; i++) { // PCM のデータを 3 語
                      e.out(0xecc080, (uint8_t)(0x10 + i));
                      e.out(0xecc081, (uint8_t)(0x80 + i));
                  }
              },
              6881, fpu, true);
#ifndef PIX68K_NO_CPU020
    x68k::Config c030;
    c030.setCpu(68030);
    c030.highMemSize = 1u << 20;
    corrupted("corrupted state (68030)", c030, false, false, cpuLoop, 68030);
    x68k::Config c060;
    c060.setCpu(68060);
    c060.localMemSize = 1u << 20;
    corrupted("corrupted state (68060, MMU enabled)", c060, false, false,
              [](Env& e) {
                  startMmu060(*e.box.m);
                  e.box.frames(2);
              },
              68060);
#endif
}

// 読めないステートを断ること (rejects() の続き): 途中で切れたファイル、ヘッダの大きさの違い、中身の大きさの違い、
// 拡張ボードやメモリの大きさの違い、CRC は合っているが並びや値が合わないもの。断ったあとの Machine は、
// 読もうとしなかった Machine と同じ保存になり、同じように動き続ける
void rejectsMore() {
    printf("rejects (truncated files, sizes, layout, values out of range)\n");
    static Rom rom;
    x68k::Config config;
    auto start = [&](Box& x) {
        x.m->setIplRom(rom.b, sizeof rom.b);
        x.m->powerOn();
        x.frames(2);
        startScene(x, true);
        x.frames(5);
    };
    Box a(config), twin(config);
    start(a);
    start(twin);
    Blob good;
    save(*a.m, good);
    Blob before;
    save(*a.m, before);
    std::vector<uint8_t> bad(good.size + 8);
    auto fresh = [&]() { memcpy(bad.data(), good.data, good.size); };
    auto expectReject = [&](const char* what, size_t size, const char* want) {
        const char* err = nullptr;
        // ちょうどの大きさのバッファに写して渡す (範囲の外を読めば ASan が見つける)
        std::vector<uint8_t> exact(bad.begin(), bad.begin() + (long)size);
        const bool ok = x68k::loadState(*a.m, exact.data(), size, err);
        if (ok || !err || strcmp(err, want) != 0) {
            printf("  %s: loaded=%d error=%s (want %s)\n", what, ok, err ? err : "(none)", want);
            failures++;
        }
        Blob after;
        save(*a.m, after);
        if (!same(before, after)) {
            printf("  %s: machine changed by a rejected load\n", what);
            reportDiff(before, after);
            failures++;
        }
    };
    // 途中で切れたファイル
    fresh();
    for (size_t n : {(size_t)0, (size_t)1, (size_t)8, (size_t)63}) expectReject("cut in the header", n, "not a pix68k state file");
    for (size_t n : {(size_t)64, (size_t)65, (size_t)4096, good.size / 2, good.size - 4, good.size - 1})
        expectReject("cut in the payload", n, "state file is truncated");
    expectReject("longer than the header says", good.size + 1, "state file is truncated");
    // ヘッダ
    fresh();
    bad[8] = 1;
    expectReject("version 1", good.size, "unsupported state version");
    fresh();
    bad[11] = 0x80;
    expectReject("huge version", good.size, "unsupported state version");
    fresh();
    bad[12] = 68;
    expectReject("header size", good.size, "unsupported state version");
    fresh();
    bad[48] ^= 1;
    expectReject("payload size", good.size, "state file is truncated");
    fresh();
    bad[52] = 1; // 中身の大きさの上位 32 ビット
    expectReject("payload size (high word)", good.size, "state file is truncated");
    fresh();
    bad[55] = 0xff;
    expectReject("payload size (top byte)", good.size, "state file is truncated");
    fresh();
    bad[56] ^= 0x10;
    expectReject("crc field", good.size, "state file is broken (CRC mismatch)");
    fresh();
    bad[60] = 1; // 数値演算プロセッサボードがあることにする
    expectReject("boards", good.size, "expansion boards differ");
    fresh();
    bad[24] = 0x10; // ハイメモリがあることにする
    expectReject("high memory", good.size, "high memory size differs");
    fresh();
    bad[30] = 0x10; // ローカルメモリ
    expectReject("local memory", good.size, "local memory size differs");
    fresh();
    bad[40] = 1; // 内蔵 SCSI の ROM
    expectReject("SCSI ROM", good.size, "built-in SCSI ROM differs");
    // CRC は合っているが、並びが合わない
    const char* const kLayout = "state file layout does not match";
    fresh();
    bad[x68k::STATE_HEADER_SIZE] ^= 1; // 最初の区切りの値
    fixHeader(bad.data(), good.size);
    expectReject("first tag", good.size, kLayout);
    const size_t mem = findTag(good, "MEM ");
    CHECK_EQ(mem != 0, true);
    fresh();
    bad[mem + 4] = 2; // RAM の最初のページの有無 (0 か 1)
    fixHeader(bad.data(), good.size);
    expectReject("page flag", good.size, kLayout);
    fresh();
    bad[mem + 4] ^= 1; // ページの有無を逆にすると、そのあとの並びがずれる
    fixHeader(bad.data(), good.size);
    expectReject("page flag flipped", good.size, kLayout);
    fresh();
    fixHeader(bad.data(), good.size - 4); // 最後の区切りがない
    expectReject("no end tag", good.size - 4, kLayout);
    fresh();
    fixHeader(bad.data(), good.size + 4); // 終わりのあとに余り
    expectReject("bytes after the end", good.size + 4, kLayout);
    fresh();
    fixHeader(bad.data(), x68k::STATE_HEADER_SIZE); // 中身が空
    expectReject("empty payload", x68k::STATE_HEADER_SIZE, kLayout);
    // CRC も並びも合っているが、値が範囲の外
    const size_t keyb = findTag(good, "KEYB"), fdc = findTag(good, "FDC "), sasi = findTag(good, "SASI"),
                 time = findTag(good, "TIME");
    CHECK_EQ(keyb && fdc && sasi && time, true);
    fresh();
    bad[keyb + 4 + 64] = 64; // キーボードのキューの書き込み位置 (0-63)
    fixHeader(bad.data(), good.size);
    expectReject("keyboard queue index", good.size, kLayout);
    fresh();
    bad[fdc + 4 + 2 + 4] = 5; // FDC のフェーズ (0-4)
    fixHeader(bad.data(), good.size);
    expectReject("FDC phase", good.size, kLayout);
    fresh();
    bad[sasi + 4] = 8; // SASI のフェーズ (0-7)
    fixHeader(bad.data(), good.size);
    expectReject("SASI phase", good.size, kLayout);
    fresh();
    // SASI のコマンドのバイト数 (SASI のコントローラなら 0-6)。区切り 4、段階 / SCSI か / 割り込み / データの相手 / ID の 5、
    // コマンド 12 の次
    bad[sasi + 4 + 5 + 12] = 7;
    fixHeader(bad.data(), good.size);
    expectReject("SASI command length", good.size, kLayout);
    fresh();
    bad[time + 4 + 8 + 7] = 0x40; // MFP のクロックへの換算の端数 (64 ビットの最上位バイト)
    fixHeader(bad.data(), good.size);
    expectReject("clock fraction", good.size, kLayout);
    // 古い版の並びで書いたものは読める (版 6、7 と、CD-ROM 装置の状態が入った版 8)
    bad.resize(good.size + 4096); // 版 11 までの並びは、SPC の状態が今より大きい
    for (uint32_t version : {6u, 7u, 8u}) {
        size_t n = 0;
        CHECK_EQ(x68k::saveState(*a.m, bad.data(), bad.size(), n, version), true);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*a.m, bad.data(), n, err), true);
        Blob after;
        save(*a.m, after);
        // 版 19 までの並びには、音を出力の周波数に直すフィルタの履歴 (版 20。"SCC " の手前の DMAC と 1 バイトの前の
        // 256 バイト) がないので、読むと履歴は前のサンプルで埋まる。そこ (と、中身から決まるヘッダ) を除いて比べる
        const size_t hist = findTag(before, "SCC ") - 1 - sizeof(x68k::Dmac) - 2 * 4 * x68k::Sound::RESAMPLE_TAPS;
        CHECK_EQ(after.size, before.size);
        CHECK_EQ(findTag(after, "SCC "), findTag(before, "SCC "));
        const size_t histEnd = hist + 2 * 4 * x68k::Sound::RESAMPLE_TAPS, head = x68k::STATE_HEADER_SIZE;
        CHECK_EQ(memcmp(before.data + head, after.data + head, hist - head), 0);
        CHECK_EQ(memcmp(before.data + histEnd, after.data + histEnd, before.size - histEnd), 0);
    }
    // 断られたあとも、読もうとしなかった Machine と同じに動く
    a.frames(20);
    twin.frames(20);
    CHECK_EQ(a.checksum(), twin.checksum());
    Blob sa, st;
    save(*a.m, sa);
    save(*twin.m, st);
    if (!same(sa, st)) {
        printf("  the machine runs differently after rejected loads\n");
        reportDiff(st, sa);
        failures++;
    }
#ifndef PIX68K_NO_CPU020
    // メモリの大きさが違う Machine には読まない (ハイメモリ、ローカルメモリ)
    auto sizes = [&](int cpu, uint32_t high, uint32_t local, uint32_t high2, uint32_t local2, const char* want) {
        x68k::Config c1, c2;
        c1.setCpu(cpu);
        c1.highMemSize = high;
        c1.localMemSize = local;
        c2.setCpu(cpu);
        c2.highMemSize = high2;
        c2.localMemSize = local2;
        Box x(c1), y(c2);
        x.m->setIplRom(rom.b, sizeof rom.b);
        x.m->powerOn();
        x.frames(2);
        y.m->setIplRom(rom.b, sizeof rom.b);
        y.m->powerOn();
        y.frames(2);
        Blob s, y0, y1;
        save(*x.m, s);
        save(*y.m, y0);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*y.m, s.data, s.size, err), false);
        CHECK_EQ(err && !strcmp(err, want), true);
        save(*y.m, y1);
        CHECK_EQ(same(y0, y1), true);
    };
    sizes(68030, 2u << 20, 0, 1u << 20, 0, "high memory size differs");
    sizes(68030, 0, 0, 1u << 20, 0, "high memory size differs");
    sizes(68060, 0, 2u << 20, 0, 1u << 20, "local memory size differs");
    sizes(68060, 0, 2u << 20, 0, 0, "local memory size differs");
#endif
}

uint8_t* readFile(const char* path, size_t& size) {
    FILE* f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = n > 0 ? new uint8_t[(size_t)n] : nullptr;
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        delete[] buf;
        buf = nullptr;
    }
    fclose(f);
    size = buf ? (size_t)n : 0;
    return buf;
}

// 本物の IPL ROM で Human68k を起動し、フロッピーディスクを読んでいる途中で保存する
// 保存に、68060 の MMU が有効な間の TLB と ATC が入っているか
bool hasTlb(const Blob& b) {
    const size_t at = findTag(b, "TLB ");
    return at && at + 4 < b.size && b.data[at + 4] == 1;
}

uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
// 書き換えたものを読ませる。want が nullptr なら読めること、そうでなければその理由で断ること
bool tryLoad(const char* what, Env& e, const std::vector<uint8_t>& data, const char* want) {
    std::vector<uint8_t> bad(data);
    fixHeader(bad.data(), bad.size());
    const char* err = nullptr;
    const bool ok = x68k::loadState(*e.box.m, bad.data(), bad.size(), err);
    if (ok != (want == nullptr) || (want && (!err || strcmp(err, want) != 0))) {
        printf("  %s: loaded=%d error=%s\n", what, ok, err ? err : "(none)");
        failures++;
    }
    return ok;
}

// 乱数の試験では当たらなかった、決め打ちの壊れたステート (レビューで見つかったもの)。
// どれも、直す前は ASan / UBSan のビルドで止まる
void craftedStates() {
    printf("crafted states (SPC not connected, mouse, FPU board, uninitialized ATC)\n");
    x68k::Config config;
    const char* const kLayout = "state file layout does not match";
    // SPC の部分の並び (x68k/state.cpp の Spc::state()): 区切り 4、BDID から TEMP の 7、FIFO の数 1、あとで出す割り込み 1、
    // FIFO 8、転送カウンタ 4、結合中 / ハード転送 / FIFO の向き / パディング / ACK / ACK が有効 / ATN / SEL (1 ずつ)、
    // ターゲット 1、フェーズ 1、論理ユニット 1、コマンド 12、コマンドのバイト数 1、… (8 バイト)、データの長さ 4、位置 4
    const size_t kConnected = 25, kAck = 29, kAckValid = 30, kPhase = 34, kCdbLen = 48, kLen = 58, kPos = 62;
    // 外付け SCSI ボードの SPC: 結合していないのに、コマンドのフェーズで ACK を返して最後のバイトを受け渡し終えた、
    // という状態。読んだあと Reset ACK を書いても、つながっていない装置のコマンドを実行しない
    {
        using x68k::Spc;
        Env e(config, false, true);
        {
            Spc& s = e.box.m->spcEx();
            s.write(Spc::SCTL, 0x80);
            s.write(Spc::BDID, 7);
            s.write(Spc::SCTL, 0x11); // リセットを解く (解かないと SCMD を受け付けない)
            s.write(Spc::INTS, 0xff);
        }
        Blob good;
        save(*e.box.m, good);
        size_t spc = findTag(good, "SPC ");
        spc = findTag(good, "SPC ", spc + 4); // 2 つ目が外付けのボード
        CHECK_EQ(spc != 0, true);
        CHECK_EQ(good.data[spc + kConnected], 0);
        std::vector<uint8_t> bad(good.data, good.data + good.size);
        bad[spc + kPhase] = Spc::PH_COMMAND;
        bad[spc + kAck] = 1;
        bad[spc + kAckValid] = 1;
        CHECK_EQ(tryLoad("SPC not connected with ACK", e, bad, nullptr), true);
        Spc& s = e.box.m->spcEx();
        s.write(Spc::SCMD, Spc::CMD_RESET_ACK);
        s.write(Spc::SCMD, Spc::CMD_SET_ACK);
        s.write(Spc::SCMD, Spc::CMD_RESET_ACK);
        CHECK_EQ(s.read(Spc::PSNS) & (Spc::PSNS_REQ | Spc::PSNS_BSY | Spc::PSNS_ACK), 0);
        e.box.frames(1);
    }
    // SPC: コマンドを受け取っている途中で、受け取ったバイト数がコマンドの配列 (12 バイト) の終わり。
    // 読むが、続きのバイトを配列の外に書かない。配列より大きい数は読まない
    {
        using x68k::Spc;
        Env e(config, false, true);
        Spc& s = e.box.m->spcEx();
        spcTakeId7(s); // リセットの状態にして、自分の ID を 7 にする (続けて SCTL でリセットを解く)
        s.write(Spc::SCTL, 0x11);
        s.write(Spc::INTS, 0xff);
        s.write(Spc::PCTL, 0);
        s.write(Spc::TEMP, 0x81);
        spcTc(s, 0x2000);
        s.write(Spc::SCMD, Spc::CMD_SELECT);
        s.write(Spc::INTS, 0xff);
        CHECK_EQ(s.read(Spc::PSNS) & 7, Spc::PH_COMMAND);
        Blob good;
        save(*e.box.m, good);
        size_t spc = findTag(good, "SPC ");
        spc = findTag(good, "SPC ", spc + 4);
        CHECK_EQ(spc != 0, true);
        CHECK_EQ(good.data[spc + kConnected], 1);
        CHECK_EQ(good.data[spc + kPhase], Spc::PH_COMMAND);
        CHECK_EQ(good.data[spc + kCdbLen], 0);
        for (uint8_t len : {(uint8_t)12, (uint8_t)11, (uint8_t)5}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            bad[spc + kCdbLen] = len;
            CHECK_EQ(tryLoad("SPC command length", e, bad, nullptr), true);
            Spc& t = e.box.m->spcEx();
            t.write(Spc::PCTL, Spc::PH_COMMAND);
            spcTc(t, 12);
            t.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            for (int i = 0; i < 12; i++) t.write(Spc::DREG, 0xa8);
        }
        std::vector<uint8_t> over(good.data, good.data + good.size);
        over[spc + kCdbLen] = 13;
        tryLoad("SPC command length over the array", e, over, kLayout);
        std::vector<uint8_t> same(good.data, good.data + good.size); // 書き換えなければ、コマンドの続きを受け取る
        CHECK_EQ(tryLoad("SPC command length (unchanged)", e, same, nullptr), true);
        CHECK_EQ(e.box.m->spcEx().read(Spc::PSNS) & 7, Spc::PH_COMMAND);
    }
    // CD-ROM 装置の中のバッファ (READ TOC の応答) の転送の途中で、データの長さが応答のバッファ (1024 バイト) に
    // 収まらなければ読まない。位置が長さ以上なら、読むが、コマンドを捨ててバスフリーにする
    {
        using x68k::Spc;
        Env e(config, false, true, false, false, true);
        makeBusy(e, false, true, true);
        CHECK_EQ(e.box.m->spcEx().read(Spc::PSNS) & (Spc::PSNS_BSY | 7), Spc::PSNS_BSY | Spc::PH_DATA_IN);
        Blob good;
        save(*e.box.m, good);
        size_t spc = findTag(good, "SPC ");
        spc = findTag(good, "SPC ", spc + 4);
        const size_t cdTag = findTag(good, "CD  ");
        CHECK_EQ(spc != 0 && cdTag > spc, true);
        const uint32_t len = get32(good.data + spc + kLen);
        CHECK_EQ(len > 0 && len <= 1024, true);
        for (uint32_t v : {1025u, 0x7fffffffu, 0xfffffff0u}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            put32le(bad.data() + spc + kLen, v);
            tryLoad("CD-ROM response length", e, bad, kLayout);
        }
        for (uint32_t v : {len, len + 1, 1024u, 0x7fffffffu, 0xfffffff0u}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            put32le(bad.data() + spc + kPos, v);
            CHECK_EQ(tryLoad("CD-ROM response position", e, bad, nullptr), true);
            Spc& t = e.box.m->spcEx();
            CHECK_EQ(t.read(Spc::PSNS) & Spc::PSNS_BSY, 0);
            static uint8_t buf[64];
            spcRead(t, buf, sizeof buf);
        }
        std::vector<uint8_t> same(good.data, good.data + good.size); // 書き換えなければ続きを読める
        CHECK_EQ(tryLoad("CD-ROM response buffer (unchanged)", e, same, nullptr), true);
        CHECK_EQ(e.box.m->spcEx().read(Spc::PSNS) & (Spc::PSNS_BSY | 7), Spc::PSNS_BSY | Spc::PH_DATA_IN);
        // 再生のクロックの端数 (40000 で割った余り): CD-ROM 装置の部分 (CdDrive::state()) は、区切り 4、
        // トレイ / 禁止 / 知らせ / 再生の状態 / エラー 2 つ (6)、位置 4、終わり 4、フレーム 4、端数 4、応答 1024
        const size_t acc = cdTag + 4 + 6 + 4 + 4 + 4;
        std::vector<uint8_t> bad(good.data, good.data + good.size);
        put32le(bad.data() + acc, 40000);
        tryLoad("CD-ROM clock fraction", e, bad, kLayout);
        put32le(bad.data() + acc, 39999);
        CHECK_EQ(tryLoad("CD-ROM clock fraction at the limit", e, bad, nullptr), true);
        // 応答の次 (版 31): SOTC 1、チャネルの選択 4、音量 4、PLAY AUDIO で指定された終わり 4 (止まる位置以上)
        const size_t sotc = acc + 4 + 1024;
        const size_t playEnd = sotc + 1 + 4 + 4;
        struct Bad {
            const char* what;
            size_t at;
            uint8_t v;
            const char* want;
        } const bads[] = {{"CD-ROM SOTC", sotc, 2, kLayout},
                          {"CD-ROM channel selection 0", sotc + 1, 0x10, kLayout},
                          {"CD-ROM channel selection 3", sotc + 4, 0xff, kLayout},
                          {"CD-ROM channel selection at the limit", sotc + 4, 0x0f, nullptr},
                          {"CD-ROM volume", sotc + 5, 0, nullptr}};
        for (const Bad& b : bads) {
            bad.assign(good.data, good.data + good.size);
            bad[b.at] = b.v;
            tryLoad(b.what, e, bad, b.want);
        }
        bad.assign(good.data, good.data + good.size);
        const size_t end = cdTag + 4 + 6 + 4;
        put32le(bad.data() + end, 5);
        put32le(bad.data() + playEnd, 4);
        tryLoad("CD-ROM requested end before the stop position", e, bad, kLayout);
        put32le(bad.data() + playEnd, 0xffffffffu);
        CHECK_EQ(tryLoad("CD-ROM requested end at the limit", e, bad, nullptr), true);
        bad[cdTag + 4 + 3] = x68k::CdDrive::AUDIO_PLAY; // 指定された終わりが媒体の外なら、再生を止める
        CHECK_EQ(tryLoad("CD-ROM requested end outside the medium", e, bad, nullptr), true);
        CHECK_EQ(e.box.m->cdDrive()->playing(), false);
        // その次: リセットの通知、MODE SELECT のパラメータの次の種類、ページコード、残り (16 ビット)、0Eh があるか、0Eh の写し 16
        const size_t mode = playEnd + 4;
        struct Mode {
            const char* what;
            uint8_t reset, part, code;
            uint16_t left;
            uint8_t found, page0, page1;
            const char* want;
        } const modes[] = {{"CD-ROM reset attention", 2, 0, 0, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select part", 0, 9, 0, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select page found", 0, 5, 0, 0, 2, 0x0e, 14, kLayout},
                           {"CD-ROM mode select header, 0 left", 0, 1, 0, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(6) header, 4 left", 0, 1, 0, 4, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(6) header at the limit", 0, 1, 0, 3, 0, 0, 0, nullptr},
                           {"CD-ROM mode select(10) header, 7 left", 0, 1, 1, 7, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(10) header at the limit", 0, 1, 1, 6, 0, 0, 0, nullptr},
                           {"CD-ROM mode select header of neither", 0, 1, 2, 1, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(6) with the upper length", 0, 2, 0, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select length before the upper byte", 0, 2, 1, 0x100, 0, 0, 0, kLayout},
                           {"CD-ROM mode select upper length", 0, 3, 1, 0xff00, 0, 0, 0, nullptr},
                           {"CD-ROM mode select upper length with lower bits", 0, 3, 1, 0x0101, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(6) upper length", 0, 3, 0, 0x0100, 0, 0, 0, kLayout},
                           {"CD-ROM mode select blocks, 0 left", 0, 4, 1, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select(10) blocks at the limit", 0, 4, 1, 0xffff, 0, 0, 0, nullptr},
                           {"CD-ROM mode select(6) blocks at the limit", 0, 4, 0, 255, 0, 0, 0, nullptr},
                           {"CD-ROM mode select(6) blocks, 256 left", 0, 4, 0, 256, 0, 0, 0, kLayout},
                           {"CD-ROM mode select left at the boundary", 0, 5, 0, 1, 0, 0, 0, kLayout},
                           {"CD-ROM mode select page, 0 left", 0, 7, 0x2a, 0, 0, 0, 0, kLayout},
                           {"CD-ROM mode select page, 256 left", 0, 7, 0x2a, 256, 0, 0, 0, kLayout},
                           {"CD-ROM mode select page at the limit", 0, 7, 0x2a, 255, 0, 0, 0, nullptr},
                           {"CD-ROM mode select page 0Eh, 15 left", 0, 7, 0x8e, 15, 0, 0x8e, 14, kLayout},
                           {"CD-ROM mode select page 0Eh at the limit", 1, 7, 0x8e, 14, 0, 0x8e, 14, nullptr},
                           {"CD-ROM mode select page 0Eh without its header", 0, 7, 0x0e, 14, 0, 0, 0, kLayout},
                           {"CD-ROM mode select page 0Eh already found", 0, 7, 0x0e, 3, 1, 0x0e, 14, kLayout},
                           // 0Eh を受け取り終えているのは、ページの境目から後ろだけ。写しは 0Eh で、長さは 14
                           {"CD-ROM mode select found at the boundary", 0, 5, 0x0e, 0, 1, 0x0e, 14, nullptr},
                           {"CD-ROM mode select found before another page", 0, 7, 0x2a, 9, 1, 0x4e, 14, nullptr},
                           {"CD-ROM mode select found, not 0Eh", 0, 5, 0x0e, 0, 1, 0x0d, 14, kLayout},
                           {"CD-ROM mode select found, wrong length", 0, 6, 0x0e, 0, 1, 0x0e, 13, kLayout},
                           {"CD-ROM mode select found in the header", 0, 1, 0, 1, 1, 0x0e, 14, kLayout},
                           {"CD-ROM mode select found in the blocks", 0, 4, 1, 1, 1, 0x0e, 14, kLayout},
                           {"CD-ROM mode select found after an error", 0, 8, 0x0e, 0, 1, 0x0e, 14, kLayout},
                           {"CD-ROM mode select found without a command", 0, 0, 0, 0, 1, 0x0e, 14, kLayout},
                           {"CD-ROM mode select left without a command", 0, 0, 0, 1, 0, 0, 0, kLayout}};
        for (const Mode& x : modes) {
            bad.assign(good.data, good.data + good.size);
            const uint8_t v[8] = {x.reset, x.part, x.code, (uint8_t)x.left, (uint8_t)(x.left >> 8), x.found, x.page0, x.page1};
            memcpy(bad.data() + mode, v, 8);
            // 今の Machine は、解析の途中でなく、ファイルと違う音量にしておく。断るときは、Machine を何も変えない
            x68k::CdDrive& cd = *e.box.m->cdDrive();
            cd.modeSelectForget();
            const uint8_t live[16] = {0x0e, 14, 0x04, 0, 0, 0, 0, 0, 1, 200, 2, 201, 0, 0, 0, 0};
            cd.setAudioPage(live);
            Blob before, after;
            save(*e.box.m, before);
            const bool ok = tryLoad(x.what, e, bad, x.want);
            CHECK_EQ(ok, x.want == nullptr);
            CHECK_EQ(cd.audioVolume(0), ok ? 255 : 200);
            CHECK_EQ(cd.audioVolume(1), ok ? 255 : 201);
            if (!ok) {
                save(*e.box.m, after);
                if (before.size != after.size || memcmp(before.data, after.data, before.size) != 0) {
                    printf("  %s: refused, but the machine has changed\n", x.what);
                    failures++;
                }
            }
        }
        // 公開リポジトリの PR #23 のビルドが版 29 として書いたステート (応答の次に 9 バイトある) は断る
        std::vector<uint8_t> v29(x68k::stateSize(*e.box.m) + 4096);
        size_t n29 = 0;
        const char* err29 = nullptr;
        x68k::loadState(*e.box.m, good.data, good.size, err29);
        CHECK_EQ(x68k::saveState(*e.box.m, v29.data(), v29.size(), n29, 29), true);
        v29.resize(n29);
        const uint8_t pr23[9] = {0x04, 1, 2, 0, 0, 255, 255, 0, 0};
        const uint8_t cdTagBytes[4] = {0x20, 0x20, 0x44, 0x43};
        const size_t cd29 = (size_t)(std::search(v29.begin(), v29.end(), cdTagBytes, cdTagBytes + 4) - v29.begin());
        CHECK_EQ(cd29 < n29, true);
        tryLoad("version 29", e, v29, nullptr);
        v29.insert(v29.begin() + (std::ptrdiff_t)(cd29 + 4 + 6 + 4 * 4 + 1024), pr23, pr23 + 9);
        tryLoad("version 29 written by the build of the public PR #23", e, v29, kLayout);
    }
    // MFP のプリスケーラの残りが大きい (タイマを進める繰り返しが、その数だけ回る)。音のフィルタの補間の前の値が
    // 32 ビットの下限 (次のサンプルとの引き算があふれる)
    {
        Env e(config, false, false);
        Blob good;
        save(*e.box.m, good);
        const size_t keyb = findTag(good, "KEYB"), scc = findTag(good, "SCC ");
        CHECK_EQ(keyb && scc, true);
        // MFP は KEYB の直前の 56 バイト。+32 からプリスケーラの残り 4 つ、最後の 4 バイトは送信データ (なければ -1)
        CHECK_EQ(sizeof(x68k::Mfp), 56);
        CHECK_EQ(get32(good.data + keyb - 4), 0xffffffffu);
        for (uint32_t v : {0x7ffffff0u, 0xffffffffu, 256u}) {
            for (int t = 0; t < 4; t++) {
                std::vector<uint8_t> bad(good.data, good.data + good.size);
                put32le(bad.data() + keyb - 24 + (size_t)t * 4, v);
                tryLoad("MFP prescaler", e, bad, kLayout);
            }
        }
        std::vector<uint8_t> edge(good.data, good.data + good.size);
        put32le(edge.data() + keyb - 24, 199);
        CHECK_EQ(tryLoad("MFP prescaler at the limit", e, edge, nullptr), true);
        e.box.frames(1);
        // 音の部分の終わり (SCC の手前は DMAC と、DMA の途中か (1)) の 8 バイトが、補間の前のサンプル (左、右)
        // (版 20 から、補間の前のサンプルのあとに、出力の周波数に直すフィルタの履歴 256 バイトがある)
        const size_t prev = scc - 1 - sizeof(x68k::Dmac) - 2 * 4 * x68k::Sound::RESAMPLE_TAPS - 8;
        for (int c = 0; c < 2; c++) {
            for (uint32_t v : {0x80000000u, 0x7fffffffu, 32768u, 0u - 32769u}) {
                std::vector<uint8_t> bad(good.data, good.data + good.size);
                put32le(bad.data() + prev + (size_t)c * 4, v);
                tryLoad("sound interpolation sample", e, bad, kLayout);
            }
        }
        std::vector<uint8_t> ok(good.data, good.data + good.size);
        put32le(ok.data() + prev, 0u - 32768u);
        put32le(ok.data() + prev + 4, 32767);
        CHECK_EQ(tryLoad("sound interpolation sample at the limit", e, ok, nullptr), true);
        e.box.frames(1);
    }
#ifndef PIX68K_NO_CPU020
    // 68030 の SFC / DFC (0 から 7)
    {
        x68k::Config c030;
        c030.setCpu(68030);
        Env e(c030, false, false);
        Blob good;
        save(*e.box.m, good);
        const size_t cpu = findTag(good, "0306");
        CHECK_EQ(cpu != 0, true);
        // +112 トレース、+116 割り込みのマスク、+120 VBR、+124 SFC、+128 DFC
        CHECK_EQ(get32(good.data + cpu + 116), 0u); // テスト用の ROM がマスクを 0 にしている
        for (size_t at : {(size_t)124, (size_t)128}) {
            for (uint32_t v : {8u, 0x80000000u, 0xffffffffu}) {
                std::vector<uint8_t> bad(good.data, good.data + good.size);
                put32le(bad.data() + cpu + at, v);
                tryLoad("SFC / DFC", e, bad, kLayout);
            }
            std::vector<uint8_t> ok(good.data, good.data + good.size);
            put32le(ok.data() + cpu + at, 7);
            CHECK_EQ(tryLoad("SFC / DFC at the limit", e, ok, nullptr), true);
        }
        e.box.frames(1);
    }
#endif
    // 値の範囲の端: 範囲の外は断り、端の値は読める (OPM のタイマと BUSY の残り、ADPCM の波形の値と量子化幅の段、音のフィルタ、
    // 高速クリアの残りの垂直表示期間の数とラスタ、まーきゅりーゆにっとの出力)
    {
        Env e(config, false, false, false, true);
        // OPM のタイマ A を動かす (残りは 1024 - 962 = 62 から減っていく)
        e.out(0xe90001, 0x10);
        e.out(0xe90003, 0xf0);
        e.run(200);
        e.out(0xe90001, 0x11);
        e.out(0xe90003, 0x02);
        e.run(200);
        e.out(0xe90001, 0x14);
        e.out(0xe90003, 0x01);
        Blob good;
        save(*e.box.m, good);
        const size_t snd = findTag(good, "SND "), scc = findTag(good, "SCC "), vid = findTag(good, "VID\0"),
                     merc = findTag(good, "MERC");
        CHECK_EQ(snd && scc && vid && merc, true);
        struct Case {
            const char* what;
            size_t at;      // ファイルの中の位置
            int width;      // 1、4、8 バイト
            uint64_t value;
            bool loads;
        };
        // OPM: 区切りのあとにレジスタ 256、番地、状態、+258 BUSY のずれの擬似乱数 (2 バイト。前の版では詰め物で、いつも 0)、
        // +260 BUSY の残り、+264 タイマ A、+268 タイマ B、+272 タイマ A が動いている、+273 タイマ B が動いている
        const size_t opm = snd + 4;
        CHECK_EQ(good.data[opm + 272], 1);
        CHECK_EQ(get32(good.data + opm + 264) >= 1 && get32(good.data + opm + 264) <= 62, true);
        CHECK_EQ(good.data[opm + 273], 0);
        // 音の部分の終わり (SCC の手前は DMAC と、DMA の途中か (1)) から逆に: 補間の前のサンプル 8、直流を切るフィルタの
        // 前の入力 8、その出力 16、低域通過フィルタ 2 段 8 + 8、サンプルの中のクロック 4、その前が ADPCM
        // (32 バイト: bool 5、左右、周波数、バイト 2 つ、+9 波形の値、+13 量子化幅の段、+17 時間の端数、+21 から 0 が 11)
        // (版 20 から、補間の前のサンプルのあとに、出力の周波数に直すフィルタの履歴 256 バイトがある)
        const size_t prev = scc - 1 - sizeof(x68k::Dmac) - 2 * 4 * x68k::Sound::RESAMPLE_TAPS - 8;
        const size_t hpIn = prev - 8, hpOut = hpIn - 16, lp2 = hpOut - 8, lp1 = lp2 - 8, adpcm = lp1 - 4 - 32;
        CHECK_EQ(adpcm, opm + sizeof(x68k::Opm));
        // 画面: 区切りのあとに CRTC 48、動作ポート 1、高速クリアの要求 1、+50 残りの垂直表示期間の数、
        // +54 全部を消してあるか、+55 今のラスタで消す範囲 (X、Y、語の数、ビットの 2 バイトずつ。どれも版 35 から)
        const size_t clear = vid + 4 + 50;
        // まーきゅりーゆにっと: 区切りのあとの +32 と +36 が左右の出力
        // その後ろ (+40) に YMF288 が 2 個 (1768 バイトずつ): レジスタ 512、+514 フラグ、+517 SCH (bool)、+520 タイマー A、
        // +524 タイマー B、+528 LFO の段までのサンプル数。そのあと +3584 が次のサンプルまでのクロック (8 の倍数)、+3588 が
        // サンプルの輪の位置、+3722 が割り込みの要求 (bool)
        // 版 21 から、そのあと (+3728) に PCM を 62.5kHz に直すフィルタの履歴 256 バイトと、位置、0 が続いた数
        CHECK_EQ(sizeof(x68k::Mercury), 3728 + 256 + 8);
        CHECK_EQ(sizeof(x68k::Opn3), 1768);
        const size_t outL = merc + 4 + 32, outR = merc + 4 + 36;
        const size_t opn0 = merc + 4 + 40, opn1 = opn0 + 1768;
        const uint64_t m1 = 0xffffffffull; // 32 ビットの -1
        for (const Case& c : {
                 Case{"OPM timer A", opm + 264, 4, 1025, false}, Case{"OPM timer A", opm + 264, 4, 1024, true},
                 Case{"OPM timer A running at 0", opm + 264, 4, 0, false},
                 Case{"OPM timer B", opm + 268, 4, 4097, false}, Case{"OPM timer B", opm + 268, 4, 4096, true},
                 Case{"OPM busy", opm + 260, 4, 71, false}, Case{"OPM busy", opm + 260, 4, 70, true},
                 Case{"ADPCM signal", adpcm + 9, 4, 2048, false}, Case{"ADPCM signal", adpcm + 9, 4, m1 - 2048, false},
                 Case{"ADPCM signal", adpcm + 9, 4, 2047, true}, Case{"ADPCM signal", adpcm + 9, 4, m1 - 2047, true},
                 Case{"ADPCM step", adpcm + 13, 4, 49, false}, Case{"ADPCM step", adpcm + 13, 4, m1, false},
                 Case{"ADPCM step", adpcm + 13, 4, 48, true},
                 Case{"ADPCM time", adpcm + 17, 4, 2048, false}, Case{"ADPCM time", adpcm + 17, 4, 2047, true},
                 // 左右 (+5) と分周の選択 (+6) は 0..3 (分周は表の添字になる)
                 Case{"ADPCM pan", adpcm + 5, 1, 4, false}, Case{"ADPCM pan", adpcm + 5, 1, 0xff, false},
                 Case{"ADPCM pan", adpcm + 5, 1, 3, true},
                 Case{"ADPCM rate", adpcm + 6, 1, 4, false}, Case{"ADPCM rate", adpcm + 6, 1, 0xff, false},
                 Case{"ADPCM rate", adpcm + 6, 1, 3, true},
                 Case{"low-pass 1", lp1, 4, (1u << 22) + 1, false}, Case{"low-pass 1", lp1 + 4, 4, m1 - (1u << 22), false},
                 Case{"low-pass 1", lp1, 4, 1u << 22, true},
                 Case{"low-pass 2", lp2 + 4, 4, (1u << 22) + 1, false}, Case{"low-pass 2", lp2, 4, m1 - (1u << 22) + 1, true},
                 Case{"high-pass output", hpOut, 8, (1ull << 41) + 1, false},
                 Case{"high-pass output", hpOut + 8, 8, 0ull - (1ull << 41) - 1, false},
                 Case{"high-pass output", hpOut, 8, 1ull << 41, true}, Case{"high-pass output", hpOut + 8, 8, 0ull - (1ull << 41), true},
                 Case{"high-pass input", hpIn, 4, (1u << 20) + 1, false}, Case{"high-pass input", hpIn + 4, 4, 1u << 20, true},
                 Case{"clear frames", clear, 4, 3, false}, Case{"clear frames", clear, 4, m1, false},
                 Case{"clear frames", clear, 4, 2, true},
                 Case{"clear erased", clear + 4, 1, 2, false}, Case{"clear erased", clear + 4, 1, 1, true},
                 Case{"clear X", clear + 5, 2, 511, false}, Case{"clear X", clear + 5, 2, 510, true},
                 Case{"clear Y", clear + 7, 2, 512, false}, Case{"clear Y", clear + 7, 2, 511, true},
                 Case{"clear dots", clear + 9, 2, 513, false}, Case{"clear dots", clear + 9, 2, 512, true},
                 Case{"Mercury output", outL, 4, 32768, false}, Case{"Mercury output", outR, 4, m1 - 32768, false},
                 Case{"Mercury output", outL, 4, 32767, true}, Case{"Mercury output", outR, 4, m1 - 32767, true},
                 Case{"OPN timer A", opn0 + 520, 4, 72 * 1024 + 1, false}, Case{"OPN timer A", opn0 + 520, 4, 72 * 1024, true},
                 Case{"OPN timer B", opn1 + 524, 4, 1152 * 256 + 1, false}, Case{"OPN timer B", opn1 + 524, 4, 1152 * 256, true},
                 Case{"OPN flags", opn0 + 514, 1, 4, false}, Case{"OPN flags", opn1 + 514, 1, 3, true},
                 Case{"OPN 6 channel mode", opn0 + 517, 1, 2, false}, Case{"OPN 6 channel mode", opn0 + 517, 1, 1, true},
                 Case{"OPN LFO count", opn0 + 528, 4, 0, false}, Case{"OPN LFO count", opn1 + 528, 4, 110, false},
                 Case{"OPN LFO count", opn0 + 528, 4, 109, true},
                 Case{"OPN sample clock", merc + 4 + 3584, 4, 72, false}, Case{"OPN sample clock", merc + 4 + 3584, 4, 71, false},
                 Case{"OPN sample clock", merc + 4 + 3584, 4, 64, true},
                 Case{"OPN sample ring", merc + 4 + 3588, 4, 16, false}, Case{"OPN sample ring", merc + 4 + 3588, 4, 15, true},
                 Case{"OPN interrupt request", merc + 4 + 3722, 1, 2, false},
                 Case{"OPN interrupt request", merc + 4 + 3722, 1, 1, true}}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            for (int i = 0; i < c.width; i++) bad[c.at + (size_t)i] = (uint8_t)(c.value >> (8 * i));
            if (tryLoad(c.what, e, bad, c.loads ? nullptr : kLayout)) e.box.frames(1);
        }
        // 高速クリアの実行中でないのに「消してある」や消す範囲が入っていても、次の高速クリアは全部を消し、ほかの行も消さない
        CHECK_EQ(get32(good.data + clear), 0);
        std::vector<uint8_t> idle(good.data, good.data + good.size);
        for (int i = 0; i < 9; i++) idle[clear + 4 + (size_t)i] = "\1\0\0\5\0\0\1\xff\xff"[i]; // Y = 5、256 語、全部のビット
        CHECK_EQ(tryLoad("clear erased, not running", e, idle, nullptr), true);
        x68k::Machine& m = *e.box.m;
        startGraphicClear(m);
        const uint64_t frames = m.frameCount();
        while (m.frameCount() == frames) m.run(16);
        CHECK_EQ(clearBit(m), true);
        CHECK_EQ(clearRows(m), 0);
        runClearTo(m, 1);
        CHECK_EQ(m.video().gvramWord(0), 0);
        runClearTo(m, 512);
        // 実行中の、この作りが書かない組み合わせ。「消してある」のに消す範囲がある、実行中なのに次の要求がある、描いていない
        // ところ (水平表示期間の終わりのあとか、帰線期間) に消す範囲がある
        struct Drawn : x68k::LineListener {
            void onRaster(int raster) override { last = raster; }
            void onFrameEnd() override {}
            int last = -1;
        } drawn;
        for (int k = 0; k < 4; k++) {
            while (clearBit(m)) m.run(16); // 前のものが終わるまで
            startGraphicClear(m);
            runClearTo(m, 100);
            // k == 0 と 1 は、ラスタ 150 を描いて、まだ消していないところ。k == 2 は最後のラスタを消したところ (次のラスタは描かない)
            const int stop = k == 2 ? 511 : 150;
            m.setLineListener(&drawn);
            while (drawn.last != stop) m.run(1);
            m.setLineListener(nullptr);
            drawn.last = -1;
            const uint32_t row = (uint32_t)stop * 512;
            CHECK_EQ(m.video().gvramWord(row) != 0, true);
            if (k == 2) while (m.video().gvramWord(row) != 0) m.run(1);
            if (k == 3) { // 帰線期間のラスタの、水平表示期間の中 (10MHz の 200 サイクルは 20us)
                while (m.mfp().gpip(x68k::Mfp::GPIP_VDISP)) m.run(1);
                m.run(200);
            }
            CHECK_EQ(clearBit(m), true);
            for (uint32_t x = 0; x < 1024; x++) m.video().gvramWrite(5 * 1024 + x, 0xa5); // 消えたあとの行に書く
            Blob on;
            save(m, on);
            std::vector<uint8_t> odd(on.data, on.data + on.size);
            if (k == 0) odd[clear + 4] = 1;
            if (k == 1) odd[clear - 1] = 1; // 次の要求
            if (k != 1)
                for (int i = 1; i < 9; i++) odd[clear + 4 + (size_t)i] = "\1\0\0\5\0\0\1\xff\xff"[i];
            CHECK_EQ(tryLoad("clear: odd combination", e, odd, nullptr), true);
            const uint64_t at = m.frameCount();
            while (m.frameCount() == at) m.run(16);
            CHECK_EQ(clearBit(m), false);
            CHECK_EQ(m.video().gvramWord(5 * 512) != 0, true);
            m.runFrame();
            m.runFrame();
            CHECK_EQ(m.video().gvramWord(5 * 512) != 0, true); // もう一度は始まらない
        }
    }
#ifndef PIX68K_NO_CPU020
    // 68030 / 68060 の PC が奇数 (命令の語を偶数の前提で 2 バイトずつ読むので、ページの終わりで 1 バイト外を読む)
    for (int cpu : {68030, 68060}) {
        x68k::Config c;
        c.setCpu(cpu);
        Env e(c, false, false);
        Blob good;
        save(*e.box.m, good);
        const size_t at = findTag(good, "0306");
        CHECK_EQ(at != 0, true);
        const size_t pc = at + 4 + 32 + 32 + 12; // D0-D7、A0-A7、USP / ISP / MSP のあと
        CHECK_EQ(get32(good.data + pc) & 0xfffffff1u, 0x00fe0100u & 0xfffffff1u); // テスト用の ROM のループの中
        for (uint32_t v : {0xffffffffu, 0x00ffffffu, get32(good.data + pc) | 1, 1u}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            put32le(bad.data() + pc, v);
            tryLoad("odd PC", e, bad, kLayout);
        }
        std::vector<uint8_t> ok(good.data, good.data + good.size); // 偶数なら、ROM の最後の語でも読める
        put32le(ok.data() + pc, 0x00fffffeu);
        CHECK_EQ(tryLoad("PC at the last word of the ROM", e, ok, nullptr), true);
        e.box.frames(1);
    }
#endif
    // 68000 は、命令の語を読むたびに番地が偶数かを確かめるので、PC が奇数のステートを読んでもアドレスエラーの例外になる
    {
        Env e(config, false, false);
        Blob good;
        save(*e.box.m, good);
        const size_t at = findTag(good, "0006");
        CHECK_EQ(at != 0, true);
        const size_t pc = at + 4 + 32 + 32 + 4; // D0-D7、A0-A7、使っていないほうの SP のあと
        CHECK_EQ(get32(good.data + pc) & 0xffffff00u, 0x00fe0100u);
        for (uint32_t v : {0x00ffffffu, 0xffffffffu, 0x00003fffu}) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            put32le(bad.data() + pc, v);
            CHECK_EQ(tryLoad("odd PC on 68000", e, bad, nullptr), true);
            e.box.frames(2);
        }
    }
    // マウスの移動量は int のどの値でも読める。続けて動かしてもあふれない
    {
        Env e(config, false, false);
        e.box.m->input().onMouse(5, -7, 0);
        Blob good;
        save(*e.box.m, good);
        const size_t mouse = findTag(good, "MOUS");
        CHECK_EQ(mouse != 0, true);
        CHECK_EQ(get32(good.data + mouse + 4), 5u); // dx
        for (int which = 0; which < 2; which++) {
            for (uint32_t v : {0x7fffffffu, 0x80000000u}) {
                std::vector<uint8_t> edge(good.data, good.data + good.size);
                put32le(edge.data() + mouse + 4 + (size_t)which * 4, v);
                CHECK_EQ(tryLoad("mouse movement at the limit", e, edge, nullptr), true);
                e.box.m->input().onMouse(1, 1, 0);
                e.box.m->input().onMouse(-2, -2, 0);
                e.box.frames(1);
            }
        }
    }
#ifndef PIX68K_NO_CPU020
    // 68060 の ATC の使っていない項目は、物理ページと書き込み可の値が決まっていない。保存と、読むときの確かめで
    // それを読まないこと。Cpu020 を確保する前に、同じ大きさの領域を $A5 で埋めて解放しておく (同じ場所が使われやすい)。
    // ASan のビルドでは解放した場所をすぐには使い回さないので、ASAN_OPTIONS=max_malloc_fill_size=100000000 を付けて
    // 動かす (確保した領域が $BE で埋まる)
    {
        for (int i = 0; i < 4; i++) {
            void* p = malloc(sizeof(m68k::Cpu020));
            if (p) memset(p, 0xa5, sizeof(m68k::Cpu020));
            free(p);
        }
        x68k::Config c060;
        c060.setCpu(68060);
        Env a(c060, false, false), b(c060, false, false);
        startMmu060(*a.box.m);
        startMmu060(*b.box.m);
        a.box.frames(3);
        b.box.frames(1);
        Blob saved;
        save(*a.box.m, saved);
        CHECK_EQ(hasTlb(saved), true);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.box.m, saved.data, saved.size, err), true);
        Blob again;
        save(*b.box.m, again);
        CHECK_EQ(same(saved, again), true);
    }
#endif
#ifndef PIX68K_NO_FPU_BOARD
    // 数値演算プロセッサボードの、版 29 までの並び。オペランドを受け取る途中で、長さや位置が受け渡すデータの範囲を超えている
    {
        Env e(config, false, false, true, true);
        x68k::FpuBoard& f = *e.box.m->fpuBoard();
        std::vector<uint8_t> good(x68k::stateSize(*e.box.m) + 4096);
        size_t size = 0;
        CHECK_EQ(x68k::saveState(*e.box.m, good.data(), good.size(), size, x68k::STATE_FPU_CHIP - 1), true);
        good.resize(size);
        const uint8_t tag[4] = {0x31, 0x38, 0x38, 0x36}; // "6881"
        const size_t at = (size_t)(std::search(good.begin(), good.end(), tag, tag + 4) - good.begin());
        CHECK_EQ(at + 378 <= good.size(), true);
        if (at + 378 > good.size()) return; // 下で書き換える所がない
        // +171 次の応答、+173 その次、+177 コマンド語、+179 段階、+180 受けているもの、+186 長さ、+190 位置
        CHECK_EQ(good[at + 171] | good[at + 172] << 8, 0x0802);
        CHECK_EQ(good[at + 179], 0); // 古い版には、いつも待機の形で書く
        CHECK_EQ(get32(good.data() + at + 186), 0u);
        good[at + 171] = 0x04; // $9504: FMOVE.L <ea>,FP0 が 4 バイトのオペランドを求めている
        good[at + 172] = 0x95;
        good[at + 173] = 0x00;
        good[at + 174] = 0x89;
        good[at + 177] = 0x00;
        good[at + 178] = 0x40;
        struct Bad {
            const char* what;
            uint8_t phase, kind;
            uint32_t len, pos;
            bool loads;
        };
        for (const Bad& b : {Bad{"operand longer than 96 bytes", 1, 0, 180, 179, false}, Bad{"operand of 97 bytes", 1, 2, 97, 0, false},
                             Bad{"output longer than 96 bytes", 2, 0, 100, 0, false}, Bad{"register longer than 96 bytes", 3, 0, 180, 0, false},
                             Bad{"frame of a wrong size", 5, 0, 100, 0, false}, Bad{"frame of a wrong size", 6, 0, 96, 3, false},
                             Bad{"unknown phase", 7, 0, 4, 0, false}, Bad{"unknown use", 1, 3, 4, 0, false},
                             Bad{"length past the buffer", 0, 0, 181, 0, false}, Bad{"position past the length", 1, 0, 4, 5, false},
                             Bad{"FMOVEM of 8 registers", 1, 2, 96, 95, true}, Bad{"BUSY frame", 6, 0, 180, 179, true},
                             Bad{"IDLE frame", 5, 0, 24, 23, true}, Bad{"position at the end", 1, 0, 4, 4, true},
                             Bad{"negative length", 1, 0, 0xfffffffcu, 0, false}, Bad{"negative position", 1, 0, 4, 0xfffffffcu, false}}) {
            std::vector<uint8_t> bad(good);
            bad[at + 179] = b.phase;
            bad[at + 180] = b.kind;
            put32le(bad.data() + at + 186, b.len);
            put32le(bad.data() + at + 190, b.pos);
            if (!tryLoad(b.what, e, bad, b.loads ? nullptr : kLayout)) continue;
            // 読めたものは、オペランドを読み書きしても範囲の外に出ない
            for (int i = 0; i < 100; i++) f.write16(0x10 + (i & 1) * 2, (uint16_t)(0x1234 + i));
            for (int i = 0; i < 100; i++) f.read16(0x10 + (i & 1) * 2);
        }
        // X68000 のソフトが FRESTORE する BUSY のフレーム (ステートとは別の経路) でも同じ。フレームを FSAVE で取り出し、
        // 最初のロングワード (yac68k が決めた並びで、段階、済んだロングワードの数、済んだレジスタの数、例外) を書き換えて
        // 戻す。ありえない組み合わせなら、待機に戻る
        struct Frame {
            uint32_t first;
            bool kept;
        };
        for (const Frame& fr : {Frame{0x09020000, false}, Frame{0x09ff0000, false}, Frame{0x09000100, false}, Frame{0x0900ff00, false},
                                Frame{0x0a000000, false}, Frame{0x0b000000, false}, Frame{0x0c000000, false}, Frame{0xff000000, false},
                                Frame{0x07000000, false}, Frame{0x09000020, false}, Frame{0x00000000, false}, Frame{0x40000000, false},
                                Frame{0x09010000, true}, Frame{0x09000000, true}}) {
            f.write16(0x02, 0);      // 手順を止める
            f.write16(0x0a, 0x5400); // FMOVE.D <ea>,FP0
            CHECK_EQ(f.read16(0x00), 0x9608u); // オペランドを待つ状態になる
            const uint16_t format = f.read16(0x04); // FSAVE: BUSY のフレーム
            uint32_t w[45];
            for (int i = 44; i >= 0; i--) { // 高いアドレスから来る
                const uint32_t hi = f.read16(0x10);
                w[i] = hi << 16 | f.read16(0x12);
            }
            CHECK_EQ(w[0], 0x09000000u);
            w[0] = fr.first;
            f.write16(0x06, format); // FRESTORE
            for (int i = 0; i < 45; i++) {
                f.write16(0x10, (uint16_t)(w[i] >> 16));
                f.write16(0x12, (uint16_t)w[i]);
            }
            // 待機に戻っていれば、FSAVE は IDLE のフレームを返す (BUSY のままなら BUSY)
            const uint16_t after = f.read16(0x04);
            if ((after == format) != fr.kept) {
                printf("  FRESTORE of %08x: format %04x (BUSY is %04x)\n", (unsigned)fr.first, after, format);
                failures++;
            }
            for (int i = 0; i < 100; i++) f.read16(0x10 + (i & 1) * 2);
            for (int i = 0; i < 100; i++) f.write16(0x10 + (i & 1) * 2, (uint16_t)i);
        }
    }
#endif
    // CD-ROM 装置から媒体を取り出してある (装置はあるが、イメージがない)。装置はセレクションに答え、INQUIRY や
    // REQUEST SENSE を実行するので、コマンドの受け取りや応答の転送の途中のステートは、読んだあとも続きができる
    {
        using x68k::Spc;
        // セレクションする (コマンドのフェーズになる)
        auto select = [](Spc& s, uint8_t temp) {
            spcTakeId7(s); // リセットの状態にして、自分の ID を 7 にする (続けて SCTL でリセットを解く)
            s.write(Spc::SCTL, 0x11);
            s.write(Spc::INTS, 0xff);
            s.write(Spc::PCTL, 0);
            s.write(Spc::TEMP, temp);
            spcTc(s, 0x2000);
            s.write(Spc::SCMD, Spc::CMD_SELECT);
            s.write(Spc::INTS, 0xff);
        };
        // コマンドのフェーズから、コマンドを送る
        auto command = [](Spc& s, std::initializer_list<uint8_t> cdb) {
            s.write(Spc::PCTL, Spc::PH_COMMAND);
            spcTc(s, (uint32_t)cdb.size());
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            for (uint8_t b : cdb)
                if (s.read(Spc::SSTS) & Spc::SSTS_TRIP) s.write(Spc::DREG, b);
            s.write(Spc::INTS, 0xff);
        };
        // データインのフェーズから、n バイトまで受け取る
        auto dataIn = [](Spc& s, uint8_t* data, uint32_t n) {
            s.write(Spc::PCTL, Spc::PH_DATA_IN);
            spcTc(s, n);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            const uint32_t got = spcRead(s, data, n);
            s.write(Spc::INTS, 0xff);
            return got;
        };
        // ステータスとメッセージを受け取る。ステータスを返す (ステータスのフェーズでなければ -1)
        auto status = [](Spc& s) {
            if (s.read(Spc::PSNS) != (Spc::PSNS_REQ | Spc::PSNS_BSY | Spc::PH_STATUS)) return -1;
            const int st = s.read(Spc::TEMP);
            for (int i = 0; i < 2; i++) {
                s.write(Spc::SCMD, Spc::CMD_SET_ACK);
                s.write(Spc::SCMD, Spc::CMD_RESET_ACK);
            }
            return st;
        };
        const uint8_t kSelected = Spc::PSNS_REQ | Spc::PSNS_BSY | Spc::PH_COMMAND; // 0x8a
        static uint8_t buf[64];
        // セレクションの直後 (コマンドの受け取りを待っている)
        {
            Env e(config, false, true, false, false, true);
            CHECK_EQ(e.box.m->changeCd(nullptr), true);
            Spc& s = e.box.m->spcEx();
            CHECK_EQ(s.isCdrom(6) && !s.image(6), true);
            select(s, 0xc0);
            CHECK_EQ(s.read(Spc::PSNS), kSelected);
            Blob good;
            save(*e.box.m, good);
            std::vector<uint8_t> same(good.data, good.data + good.size);
            CHECK_EQ(tryLoad("CD-ROM drive without a medium, selected", e, same, nullptr), true);
            CHECK_EQ(s.read(Spc::PSNS), kSelected);
            // 続きのコマンドは INQUIRY (媒体がなくても答える)
            command(s, {0x12, 0, 0, 0, 36, 0});
            CHECK_EQ(s.read(Spc::PSNS) & 7, Spc::PH_DATA_IN);
            CHECK_EQ(dataIn(s, buf, 36), 36u);
            CHECK_EQ(buf[0], 0x05); // CD-ROM 装置
            CHECK_EQ(status(s), 0);
            CHECK_EQ(s.read(Spc::PSNS), 0);
            // TEST UNIT READY は CHECK CONDITION。セレクションのあとに保存して読み、それから送っても同じ
            select(s, 0xc0);
            save(*e.box.m, good);
            same.assign(good.data, good.data + good.size);
            CHECK_EQ(tryLoad("CD-ROM drive without a medium, selected again", e, same, nullptr), true);
            command(s, {0x00, 0, 0, 0, 0, 0});
            CHECK_EQ(status(s), 2);
            // REQUEST SENSE の応答 (NOT READY、MEDIUM NOT PRESENT) を 4 バイト受け取ったところで保存し、読んで残りを受け取る
            select(s, 0xc0);
            command(s, {0x03, 0, 0, 0, 18, 0});
            CHECK_EQ(s.read(Spc::PSNS) & 7, Spc::PH_DATA_IN);
            s.write(Spc::PCTL, Spc::PH_DATA_IN);
            spcTc(s, 18);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            CHECK_EQ(spcRead(s, buf, 4), 4u);
            save(*e.box.m, good);
            same.assign(good.data, good.data + good.size);
            CHECK_EQ(tryLoad("CD-ROM drive without a medium, REQUEST SENSE", e, same, nullptr), true);
            CHECK_EQ(s.read(Spc::PSNS) & (Spc::PSNS_BSY | 7), Spc::PSNS_BSY | Spc::PH_DATA_IN);
            CHECK_EQ(spcRead(s, buf + 4, 14), 14u);
            s.write(Spc::INTS, 0xff);
            CHECK_EQ((uint32_t)(buf[2] & 15) << 16 | (uint32_t)buf[12] << 8 | buf[13], 0x023a00u);
            CHECK_EQ(status(s), 0);
            CHECK_EQ(s.read(Spc::PSNS), 0);
            e.box.frames(1);
        }
        // 装置がなくなった ID (ハードディスクを外した) につながっているステートは、バスフリーに戻す
        {
            Env e(config, false, true);
            Spc& s = e.box.m->spcEx();
            select(s, 0x81);
            CHECK_EQ(s.read(Spc::PSNS), kSelected);
            Blob good;
            save(*e.box.m, good);
            e.box.m->attachScsiEx(0, nullptr);
            std::vector<uint8_t> same(good.data, good.data + good.size);
            CHECK_EQ(tryLoad("SPC connected to a removed disk", e, same, nullptr), true);
            CHECK_EQ(s.read(Spc::PSNS) & Spc::PSNS_BSY, 0);
            command(s, {0x08, 0, 0, 0, 1, 0});
            CHECK_EQ(status(s), -1);
            e.box.frames(1);
        }
        // 媒体のない CD-ROM 装置につながっているステートの、SPC の部分を書き換えて読ませる (つながっているのにイメージが
        // ない状態は、乱数の試験ではここだけ)。読めたら SPC を動かす (イメージを使う転送の途中にはなっていないこと)
        {
            Env e(config, false, true, false, false, true);
            CHECK_EQ(e.box.m->changeCd(nullptr), true);
            Spc& s = e.box.m->spcEx();
            select(s, 0xc0);
            command(s, {0x12, 0, 0, 0, 36, 0});
            s.write(Spc::PCTL, Spc::PH_DATA_IN);
            spcTc(s, 36);
            s.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
            CHECK_EQ(spcRead(s, buf, 3), 3u);
            Blob good;
            save(*e.box.m, good);
            const size_t time = findTag(good, "TIME");
            size_t spc = 0; // 外付け SCSI ボードの SPC (TIME の手前の最後の "SPC ")
            for (size_t at = findTag(good, "SPC "); at && at < time; at = findTag(good, "SPC ", at + 4)) spc = at;
            CHECK_EQ(spc != 0 && time > spc + 400, true);
            // 書き換える場所: レジスタからデータの位置まで (区切りのあと 60 バイト) と、センスデータと応答のバッファのあとの、
            // イメージの中の位置 8、セクタの並び 4 + 4、イメージの大きさ 8、装置の種類 1、CD-ROM 装置があるか 1 (26 バイト)
            const size_t tail = spc + 354;
            scene::Rng rng;
            rng.s = 6258;
            if (const char* x = getenv("STATE_TEST_SEED")) rng.s ^= (uint32_t)strtoul(x, nullptr, 0) * 2654435761u;
            if (rng.s == 0) rng.s = 1;
            int rounds = 400, loaded = 0;
            if (const char* r = getenv("STATE_TEST_ROUNDS")) rounds = atoi(r);
            for (int round = 0; round < rounds; round++) {
                std::vector<uint8_t> bad(good.data, good.data + good.size);
                const int n = 1 + (int)(rng() % 4);
                for (int k = 0; k < n; k++) {
                    const size_t pos = rng() % 2 ? spc + 4 + rng() % 60 : tail + rng() % 26;
                    static const uint8_t kValues[] = {0, 1, 2, 3, 6, 7, 0x80, 0xff};
                    bad[pos] = rng() % 4 ? kValues[rng() % sizeof kValues] : (uint8_t)rng();
                }
                fixHeader(bad.data(), bad.size());
                const char* err = nullptr;
                g_round = round;
                watchAlarm(60); // 読んだあとに動かしたとき、終わらなくなっていないか
                if (!x68k::loadState(*e.box.m, bad.data(), bad.size(), err)) continue;
                loaded++;
                // 読めたステートを動かすのにかかる時間に上限を置く (corrupted() と同じ)
                const clock_t t0 = clock();
                Spc& t = e.box.m->spcEx();
                t.read(Spc::TEMP);
                spcRead(t, buf, 8);
                for (int i = 0; i < 8; i++) t.write(Spc::DREG, (uint8_t)(0x12 + i));
                for (int i = 0; i < 14; i++) {
                    t.read(Spc::TEMP);
                    t.write(Spc::SCMD, Spc::CMD_SET_ACK);
                    t.write(Spc::SCMD, Spc::CMD_RESET_ACK);
                }
                for (uint8_t ph : {Spc::PH_DATA_OUT, Spc::PH_DATA_IN, Spc::PH_COMMAND}) {
                    t.write(Spc::PCTL, ph);
                    spcTc(t, 12);
                    t.write(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
                    for (int i = 0; i < 12; i++) t.write(Spc::DREG, 0x2a);
                    spcRead(t, buf, 12);
                    t.write(Spc::INTS, 0xff);
                }
                e.box.frames(1);
                const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
                if (secs > 5.0) {
                    printf("  round %d: running the loaded state took %.1f s\n", round, secs);
                    failures++;
                }
            }
            watchAlarm(0);
            printf("  CD-ROM drive without a medium: %d rounds, %d loaded\n", rounds, loaded);
            CHECK_EQ(rounds < 40 || loaded > rounds / 4, true);
        }
    }
}

#ifndef PIX68K_NO_CPU020
uint64_t subCyclesOf(x68k::Machine& m) { return m.yacCpu32() ? m.yacCpu32()->subCycles() : m.cpu020()->subCycles(); }
#endif

void cpuTimeLimit() {
    // CPU の時刻 (サイクル数) が 64 ビットの上限に近い。68030 / 68060 は、進める先の時刻の足し算があふれて CPU が
    // 進まなくなり、Machine::run() が戻らない。68000 は Machine の側の足し算があふれて、進まずに戻る。
    // 上限 (STATE_CPU_CYCLES_MAX、STATE_CPU020_CYCLES_MAX) を超える時刻は、読むときに小さい値に直す
    // (断らない)。上限ちょうどはそのまま読めて、そこから進み、進んだあとの保存も読める。時刻を直しても、時刻で持っている
    // 値どうしの差は変わらず、読まずに続けたものと同じに動く
    for (int cpu : {68000, 68030, 68060}) {
#ifdef PIX68K_NO_CPU020
        if (cpu != 68000) continue;
#endif
        if (gYac && cpu == 68000) continue;
        x68k::Config c;
        c.setCpu(cpu);
        Env e(c, true, false); // MIDI ボードつき
        Blob good;
        save(*e.box.m, good);
        auto get64 = [&](const uint8_t* p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; };
        // 時刻の位置は、CPU の部分の中で、今のサイクル数になる 8 バイトを探す (68030 / 68060 は 1/Cpu020::SUB サイクルの単位)
#ifndef PIX68K_NO_CPU020
        const uint64_t unit = cpu == 68000 ? 1 : (uint64_t)m68k::Cpu020::SUB;
#else
        const uint64_t unit = 1;
#endif
        auto timeAt = [&](const Blob& b, uint64_t cycles) -> size_t {
            const size_t tag = findTag(b, cpu == 68000 ? "0006" : !gYac ? "0306" : cpu == 68060 ? "06CY" : "03CY");
            size_t at = 0;
            int found = 0;
            for (size_t i = tag + 4; tag && i < tag + (!gYac ? 400 : cpu == 68060 ? 24000 : 2000) && i + 8 <= b.size; i++) {
                if (get64(b.data + i) / unit == cycles) {
                    if (!found) at = i;
                    found++;
                }
            }
            CHECK_EQ(found, 1);
            return found == 1 ? at : 0;
        };
        const size_t at = timeAt(good, e.box.m->cycles());
        if (!at) continue;
        auto with = [&](uint64_t v) {
            std::vector<uint8_t> bad(good.data, good.data + good.size);
            put32le(bad.data() + at, (uint32_t)v);
            put32le(bad.data() + at + 4, (uint32_t)(v >> 32));
            return bad;
        };
        const uint64_t max = cpu == 68000 ? x68k::STATE_CPU_CYCLES_MAX : x68k::STATE_CPU020_CYCLES_MAX;
        const uint64_t limit = max * unit;
#ifndef PIX68K_NO_CPU020
        if (cpu != 68000 && !gYac) {
            // 版 14 までは 1/800 サイクルの単位 (STATE_CPU020_SUB_OLD) で書く。読むと今の単位 (Cpu020::SUB) に直り、
            // 既定の速さの時刻 (端数が 16 の倍数) はそのまま戻る。古い上限 (2^53 サイクル) も今の上限 (2^49 サイクル) も
            // 超える時刻は、今の上限で直り、端数は 16 倍になる
            const uint64_t old = x68k::STATE_CPU020_SUB_OLD, k = m68k::Cpu020::SUB / old;
            const uint64_t sub = e.box.m->cpu020()->sub_;
            CHECK_EQ(sub % k, 0u);
            Blob b14;
            b14.size = good.size + 4096;
            b14.data = new uint8_t[b14.size];
            size_t n14 = 0;
            CHECK_EQ(x68k::saveState(*e.box.m, b14.data, b14.size, n14, x68k::STATE_CPU020_SUB - 1), true);
            b14.size = n14;
            std::vector<uint8_t> v14(b14.data, b14.data + n14);
            const size_t tag = findTag(b14, "0306");
            size_t at14 = 0;
            int found = 0;
            for (size_t i = tag + 4; tag && i < tag + 400 && i + 8 <= v14.size(); i++) {
                if (get64(v14.data() + i) == sub / k) {
                    if (!found) at14 = i;
                    found++;
                }
            }
            CHECK_EQ(found, 1);
            if (found == 1) {
                CHECK_EQ(tryLoad("version 14 CPU time", e, v14, nullptr), true);
                CHECK_EQ(e.box.m->cpu020()->sub_, sub);
                const uint64_t c = ((uint64_t)1 << 53) + 12345;
                const uint64_t v = c * old + 7;
                put32le(v14.data() + at14, (uint32_t)v);
                put32le(v14.data() + at14 + 4, (uint32_t)(v >> 32));
                CHECK_EQ(tryLoad("version 14 CPU time past the limit", e, v14, nullptr), true);
                CHECK_EQ(e.box.m->cycles(), x68k::STATE_CPU_TIME_PAST + c % (max / 2));
                CHECK_EQ(e.box.m->cpu020()->sub_ % m68k::Cpu020::SUB, 7 * k);
            }
        }
#endif
        g_round = cpu;
        // 上限を超える時刻: 読めて、時刻は小さい値 (余裕 + 上限の半分で割った余り) になり、そこから進む
        // (戻らなければ 60 秒で止める)。進んだあとの保存は、読むときの確かめを通る (save() が確かめる)
        const uint64_t past = x68k::STATE_CPU_TIME_PAST;
        const uint64_t kPast[] = {UINT64_MAX - 100, UINT64_MAX, limit + 1, limit + unit, limit + limit / 2, (uint64_t)1 << 63};
        for (uint64_t v : kPast) {
            if (!tryLoad("CPU time past the limit", e, with(v), nullptr)) continue;
            const uint64_t t0 = e.box.m->cycles();
            CHECK_EQ(t0, past + v % (limit / 2) / unit);
            watchAlarm(60);
            e.run(1000);
            e.box.frames(3);
            watchAlarm(0);
            CHECK_EQ(e.box.m->cycles() >= t0 + 1000 && e.box.m->cycles() < t0 + 1000 + e.box.m->cpuHz(), true);
            Blob after;
            save(*e.box.m, after);
        }
        // Machine の時刻 (TIME の区切りのあと): 進め終えた時刻 8、端数 8 x 2、ラスタの始まり 8、次のラスタの始まり 8
        auto lineTimes = [&](x68k::Machine& m, uint64_t& sinceStart, uint64_t& untilNext) {
            Blob b;
            save(m, b);
            const size_t time = findTag(b, "TIME");
            CHECK_EQ(time != 0, true);
            sinceStart = m.cycles() - get64(b.data + time + 4 + 24);
            untilNext = get64(b.data + time + 4 + 32) - m.cycles();
        };
        Env e2(c, true, false);
        Disks disks;
        // 上限ちょうどと、上限の 100 サイクル手前: そのまま読める。そこから上限を 1 サイクル超えるまで進めて保存したもの
        // (時刻は上限を超え、ラスタの始まりは上限ちょうどか、上限より前) を読んでも、ラスタの始まりからの時間と、
        // 次のラスタまでの残りは変わらない。続けて少しずつ進めても同じ
        for (uint64_t before : {(uint64_t)0, (uint64_t)100}) {
            CHECK_EQ(tryLoad("CPU time at the limit", e, with(limit - before * unit), nullptr), true);
            CHECK_EQ(e.box.m->cycles(), max - before);
            bool first = true;
            for (int64_t step : {(int64_t)before + 1, (int64_t)1, (int64_t)100, (int64_t)3}) {
                e.run(step);
                const uint64_t t1 = e.box.m->cycles();
                CHECK_EQ(t1 > max, true);
                Blob over;
                save(*e.box.m, over);
                uint64_t since1 = 0, until1 = 0, since2 = 1, until2 = 1;
                lineTimes(*e.box.m, since1, until1);
                if (first) CHECK_EQ(t1 - since1, max - before); // ラスタの始まりは、読んだときの時刻のまま
                first = false;
                disks.take(e);
                disks.give(e2);
                const std::vector<uint8_t> copy(over.data, over.data + over.size);
                CHECK_EQ(tryLoad("CPU time just past the limit", e2, copy, nullptr), true);
                CHECK_EQ(e2.box.m->cycles(), past + t1 - max);
                lineTimes(*e2.box.m, since2, until2);
                CHECK_EQ(since2, since1);
                CHECK_EQ(until2, until1);
                CHECK_EQ(until1 > 0 && until1 < e.box.m->cpuHz() / 1000, true); // 1 ラスタは 1ms より短い
            }
        }
        // 長く動かしても戻る。周辺機器を動作の途中にして (SASI、FDC、ADPCM と DMAC、OPM、MIDI の送信、キー、マウスの
        // パケットの送信の途中) 保存し、別の Machine に読んで、同じ入力で続ける。読まずに続けたものと、マウスから
        // 受け取るバイト、進むサイクル数、レジスタが同じ。終わりのステートも、読まずに続けたものの保存を読んで
        // 時刻を直したものと、すべて同じ (時刻で持っている値に、戻し忘れがあれば合わない)
        // (runFrame() は上限を超えた時刻を戻すので、ここでは run() で進める。Machine::rebaseTime())
        watchAlarm(120);
        e.run(1000);
        e.run((int64_t)e.box.m->cpuHz() * 2);
        e.run(5000000);
        makeBusy(e, true, false, false, false);
        // マウス: SCC のチャネル B で受信を許可し、RTS を出してパケットの送信を始める
        auto sccB = [](Env& x, uint8_t reg, uint8_t v) {
            x.out(0xe98001, reg);
            x.out(0xe98001, v);
        };
        sccB(e, 3, 0xc1);
        sccB(e, 5, 0x60);
        e.box.m->input().onMouse(10, -3, 1);
        sccB(e, 5, 0x62);
        e.run(3000); // 1 バイト目を送っている途中 (4800bps の 1 バイトは 2ms)
        watchAlarm(0);
        const uint64_t t1 = e.box.m->cycles();
        CHECK_EQ(t1 >= max + 1000 + 5000000, true);
        Blob over;
        save(*e.box.m, over);
        const size_t overAt = timeAt(over, t1);
        CHECK_EQ(overAt && get64(over.data + overAt) > limit, true);
        {
            disks.take(e);
            disks.give(e2);
            const std::vector<uint8_t> copy(over.data, over.data + over.size);
            CHECK_EQ(tryLoad("CPU time past the limit after running", e2, copy, nullptr), true);
            const uint64_t t2 = e2.box.m->cycles();
            CHECK_EQ(t2, past + t1 - max);
            watchAlarm(120);
            int bytes = 0;
            for (int i = 0; i < 40; i++) {
                for (Env* x : {&e, &e2}) {
                    if (i == 3) x->box.m->input().onKey(0x04, false);
                    if (i == 5) x->box.m->input().onMouse(-7, 20, 2);
                    if (i == 32) sccB(*x, 5, 0x60);
                    if (i == 33) sccB(*x, 5, 0x62);
                    if (i == 9) x->out(0xeafa0d, 0x91); // MIDI の送信の続き
                    if (i == 10) x->out(0xeafa0d, 0x3c);
                    if (i == 20) x->box.m->input().onKey(0x05, false);
                    x->run(i < 30 ? 9000 : 300000);
                }
                // SCC のチャネル B: RR0 (受信したバイトがあるか) と、受け取ったバイト
                const uint8_t ra = e.in(0xe98001), rb = e2.in(0xe98001);
                CHECK_EQ(rb, ra);
                if (ra & 1) {
                    CHECK_EQ(e2.in(0xe98003), e.in(0xe98003));
                    bytes++;
                }
                CHECK_EQ(e2.box.m->cycles() - t2, e.box.m->cycles() - t1);
            }
            watchAlarm(0);
            CHECK_EQ(bytes >= 6, true); // マウスのパケット 2 つ
            m68k::Registers ra, rb;
            e.box.m->getRegisters(ra);
            e2.box.m->getRegisters(rb);
            CHECK_EQ(rb.pc, ra.pc);
            CHECK_EQ(rb.sr, ra.sr);
            // 終わりのステート: e2 の保存と、e の保存 (時刻は上限を超えている) を読んで保存し直したものが同じ
            Blob sa, sb, sa2;
            save(*e.box.m, sa);
            save(*e2.box.m, sb);
            const uint64_t t3 = e2.box.m->cycles();
            disks.take(e);
            disks.give(e2);
            const std::vector<uint8_t> fromA(sa.data, sa.data + sa.size);
            CHECK_EQ(tryLoad("CPU time past the limit at the end", e2, fromA, nullptr), true);
            CHECK_EQ(e2.box.m->cycles(), t3);
            save(*e2.box.m, sa2);
            if (!same(sa2, sb)) {
                printf("  %d: states differ after continuing from the state with the time brought back\n", cpu);
                reportDiff(sa2, sb);
                failures++;
            }
            // もう一度読んでも、同じ時刻のまま (上限以下なので直さない)
            const std::vector<uint8_t> again(sb.data, sb.data + sb.size);
            CHECK_EQ(tryLoad("CPU time after it was brought back", e2, again, nullptr), true);
            CHECK_EQ(e2.box.m->cycles(), t3);
        }
        // 続けて動かして上限を超えたら、フレームの切れ目で時刻を戻す (Machine::rebaseTime()。#165)。上限の少し手前
        // (1/4 秒前) の時刻で、周辺機器を動作の途中にして (SASI、FDC、ADPCM と DMAC、OPM、MIDI の送信、キー、
        // マウスのパケットの送信の途中) 保存し、e と e2 に読む。e2 だけ、先に shiftTime() で (上限 - 2^40) サイクル
        // 戻す。e は runFrame() で上限を越え、次のフレームの初めに同じだけ戻る。どちらも止まらずに進み、同じ入力で
        // 続けると、戻ったあとはステートがすべて同じ (戻し忘れた時刻があれば合わない)。フロントエンドが実時間と
        // 合わせるのに使う totalCycles() は、戻しても途切れない
        {
            disks.take(e2);
            disks.give(e);
            CHECK_EQ(tryLoad("CPU time before the limit", e, with(limit - (uint64_t)(e.box.m->cpuHz() / 4) * unit), nullptr),
                     true);
            makeBusy(e, true, false);
            sccB(e, 3, 0xc1);
            sccB(e, 5, 0x60);
            e.box.m->input().onKey(0x06, true);
            e.box.m->input().onMouse(10, -3, 1);
            sccB(e, 5, 0x62);
            e.run(3000);
            CHECK_EQ(e.box.m->cycles() < max, true);
            CHECK_EQ(e.box.m->timeShifted(), 0u);
            Blob s0;
            save(*e.box.m, s0);
            disks.take(e);
            disks.give(e2);
            CHECK_EQ(tryLoad("CPU time before the limit (copy)", e2, std::vector<uint8_t>(s0.data, s0.data + s0.size), nullptr),
                     true);
            const uint64_t shift = max - past;
            const uint64_t shifted0 = e2.box.m->timeShifted();
            e2.box.m->shiftTime(shift);
            CHECK_EQ(e2.box.m->timeShifted() - shifted0, shift);
            CHECK_EQ(e2.box.m->cycles(), e.box.m->cycles() - shift);
            const uint64_t total0 = e.box.m->totalCycles(), total2 = e2.box.m->totalCycles();
            watchAlarm(120);
            bool crossed = false;
            int bytes = 0;
#ifndef PIX68K_NO_CPU020
            // 68030 / 68060 では、戻す量は 480 サイクルの倍数で、戻す前後で時刻を 480 サイクルで割った余り (端数も含む) が
            // 変わらない。X68030 と 060turbo の本体の I/O の読み書きをそろえる 1.6 マイクロ秒の区切り (X68030 の 25MHz の
            // 40 サイクル、060turbo の 50MHz の 80 サイクル、75MHz の 120 サイクル、100MHz の 160 サイクル。Config::busArea の period) の位置が、時刻を戻しても動かない (#163)
            const uint64_t phaseUnit = x68k::STATE_TIME_SHIFT_UNIT * (uint64_t)m68k::Cpu020::SUB;
            bool phaseChecked = false;
            if (cpu != 68000) CHECK_EQ(shift % x68k::STATE_TIME_SHIFT_UNIT, 0u);
#endif
            for (int i = 0; i < 40; i++) {
#ifndef PIX68K_NO_CPU020
                if (cpu != 68000) {
                    // runFrame() の初めと同じ rebaseTime() を先に呼び、戻ったフレームで余りを比べる
                    const uint64_t before = subCyclesOf(*e.box.m), shifted = e.box.m->timeShifted();
                    e.box.m->rebaseTime();
                    if (e.box.m->timeShifted() != shifted) {
                        const uint64_t after = subCyclesOf(*e.box.m);
                        CHECK_EQ(after < before, true);
                        CHECK_EQ(after % phaseUnit, before % phaseUnit);
                        // 周期は 68030 の 25MHz で 40 サイクル、68060 の 50MHz で 80 サイクル、75MHz で 120 サイクル (100MHz の 160 サイクルも含めて、どれも 480 の約数)
                        for (uint64_t period : {(uint64_t)40, (uint64_t)80, (uint64_t)120, (uint64_t)160})
                            CHECK_EQ(after % (period * m68k::Cpu020::SUB), before % (period * m68k::Cpu020::SUB));
                        phaseChecked = true;
                    }
                }
#endif
                for (Env* x : {&e, &e2}) {
                    if (i == 2) x->box.m->input().onKey(0x06, false);
                    if (i == 5) x->box.m->input().onMouse(-7, 20, 2);
                    if (i == 9) x->out(0xeafa0d, 0x91); // MIDI の送信の続き
                    if (i == 10) x->out(0xeafa0d, 0x3c);
                    if (i == 20) sccB(*x, 5, 0x60);
                    if (i == 21) sccB(*x, 5, 0x62);
                    if (i == 22) x->box.m->input().onMouse(3, 4, 0);
                    x->box.frames(1);
                }
                const uint8_t ra = e.in(0xe98001), rb = e2.in(0xe98001);
                CHECK_EQ(rb, ra);
                if (ra & 1) {
                    CHECK_EQ(e2.in(0xe98003), e.in(0xe98003));
                    bytes++;
                }
                CHECK_EQ(e.box.m->totalCycles() - total0, e2.box.m->totalCycles() - total2);
                if (e.box.m->timeShifted()) {
                    crossed = true;
                    CHECK_EQ(e.box.m->timeShifted(), shift);
                    CHECK_EQ(e.box.m->cycles(), e2.box.m->cycles());
                } else {
                    CHECK_EQ(e.box.m->cycles(), e2.box.m->cycles() + shift);
                }
            }
            watchAlarm(0);
            CHECK_EQ(crossed, true);
#ifndef PIX68K_NO_CPU020
            if (cpu != 68000) CHECK_EQ(phaseChecked, true);
#endif
            CHECK_EQ(bytes >= 6, true); // マウスのパケット 2 つ
            CHECK_EQ(e.box.m->cycles() < max, true);
            Blob sa, sb;
            save(*e.box.m, sa);
            save(*e2.box.m, sb);
            if (!same(sa, sb)) {
                printf("  %d: states differ after the time was brought back at a frame boundary\n", cpu);
                reportDiff(sa, sb);
                failures++;
            }
            Disks da, db;
            da.take(e);
            db.take(e2);
            CHECK_EQ(da.same(db), true);
        }
        disks.take(e2);
        disks.give(e);
        CHECK_EQ(tryLoad("CPU time (unchanged)", e, with(get64(good.data + at)), nullptr), true);
        e.box.frames(1);
    }
}

int human68k(const char* romDir, const char* diskPath, const char* iplPath, int cpu) {
    char path[1200];
    size_t iplSize = 0, cgSize = 0, diskSize = 0;
    snprintf(path, sizeof path, "%s/IPLROM.DAT", romDir);
    uint8_t* ipl = readFile(iplPath ? iplPath : path, iplSize);
    snprintf(path, sizeof path, "%s/CGROM.DAT", romDir);
    uint8_t* cg = readFile(path, cgSize);
    uint8_t* disk = readFile(diskPath, diskSize);
    if (!ipl || iplSize != x68k::Machine::IPL_SIZE || !cg || cgSize != x68k::Machine::CG_SIZE || !disk) {
        printf("no ROM or disk; skipped\n");
        delete[] ipl;
        delete[] cg;
        delete[] disk;
        return 77;
    }
    // 68060 で動く IPL ROM (IPLROM060.DAT、X68030 の IPL ROM 1.3 でないもの) は、同じディレクトリの ROM30_060.DAT を
    // $FC0000 からの ROM として組で使う (x68k_boot、ホスト版と同じ)。IPL ROM 1.6 は $FC0000 に SCSIINROM 16 がないと
    // 「SCSIINROM 16 is required」で止まり Human68k が起動しないので、ROM30_060.DAT がなければ飛ばす (#125)
    uint8_t* rom30 = nullptr;
    size_t rom30Size = 0;
    static const uint8_t kRomver13[] = {0x20, 0x3c, 0x13, 0x92, 0x11, 0x27, 0x4e, 0x75};
    if (cpu == 68060 && iplPath && memcmp(ipl + 0x10030, kRomver13, sizeof kRomver13) != 0) {
        const char* slash = strrchr(iplPath, '/');
        snprintf(path, sizeof path, "%.*sROM30_060.DAT", slash ? (int)(slash - iplPath + 1) : 0, iplPath);
        rom30 = readFile(path, rom30Size);
        if (!rom30) {
            printf("no %s; skipped\n", path);
            delete[] ipl;
            delete[] cg;
            delete[] disk;
            return 77;
        }
        if (rom30Size == 0 || rom30Size > x68k::Machine::SCSI_ROM_SIZE) { // setScsiRom() が断る大きさ
            printf("%s: %zu bytes (want 1 to %u)\n", path, rom30Size, (unsigned)x68k::Machine::SCSI_ROM_SIZE);
            delete[] rom30;
            delete[] ipl;
            delete[] cg;
            delete[] disk;
            return 1;
        }
        printf("$FC0000 ROM: %s\n", path);
    }
    auto setRoms = [&](x68k::Machine& m) {
        CHECK_EQ(m.setIplRom(ipl, iplSize), true);
        if (rom30) CHECK_EQ(m.setScsiRom(rom30, rom30Size), true);
    };
    printf("human68k on %d (saved while booting from %s)\n", cpu, diskPath);
    x68k::Config config;
    if (!config.setCpu(cpu)) {
        printf("no %d in this build; skipped\n", cpu);
        delete[] ipl;
        delete[] rom30;
        delete[] cg;
        delete[] disk;
        return 77;
    }
    uint8_t* diskA = new uint8_t[diskSize];
    memcpy(diskA, disk, diskSize);
    {
        x68k::FloppyImage imgA;
        imgA.load(diskA, diskSize, false, diskPath);
        Box a(config);
        setRoms(*a.m);
        a.m->setCgRom(cg, cgSize);
        a.m->setTime(1767225600);
        a.m->insertDisk(0, &imgA);
        a.m->powerOn();
        // 保存する時点を少しずつずらし、FDC の読み込みの途中に当たるようにする
        const int kPoints = 6;
        int saveAt[kPoints] = {100, 150, 200, 260, 333, 450};
        int done = 0;
        Blob saved[kPoints];
        int withTlb = 0;
        for (int k = 0; k < kPoints; k++) {
            framesChecked(*a.m, saveAt[k] - done, [&]() { a.frames(1); });
            done = saveAt[k];
            save(*a.m, saved[k]);
            withTlb += hasTlb(saved[k]);
        }
        framesChecked(*a.m, 900 - done, [&]() { a.frames(1); });
        const uint32_t wantSum = a.checksum();
        Blob sa;
        save(*a.m, sa);
        for (int k = 0; k < kPoints; k++) {
            Box c(config);
            setRoms(*c.m);
            c.m->setCgRom(cg, cgSize);
            x68k::FloppyImage img;
            uint8_t* d = new uint8_t[diskSize];
            memcpy(d, disk, diskSize);
            img.load(d, diskSize, false, diskPath);
            c.m->setTime(1767225600);
            c.m->powerOn();
            // ディスクを入れずに別の時点まで動かし (FDC と DMAC は A と違う状態になる)、入れてから読む
            c.frames(50 + k * 17);
            c.m->insertDisk(0, &img);
            const char* err = nullptr;
            CHECK_EQ(x68k::loadState(*c.m, saved[k].data, saved[k].size, err), true);
            if (err) printf("  %s\n", err);
            Blob again;
            save(*c.m, again);
            if (!same(saved[k], again)) {
                printf("  save after load differs (frame %d)\n", saveAt[k]);
                reportDiff(saved[k], again);
                failures++;
            }
            c.frames(900 - saveAt[k]);
            CHECK_EQ(c.checksum(), wantSum);
            Blob sc;
            save(*c.m, sc);
            if (!same(sa, sc)) {
                printf("  states after loading at frame %d differ\n", saveAt[k]);
                reportDiff(sa, sc);
                failures++;
            }
            c.m->ejectDisk(0);
            img.unload();
            delete[] d;
        }
        // 起動したあとの場面 (machine_bench の場面と同じもの) の途中で保存し、数秒動かす: ユーザモードの計算のループ、
        // グラフィックと OPM、フロッピーディスクを読み続けるループ (FDC から RAM への DMA が動き続ける)
        struct Scene {
            const char* name;
            bool (*start)(x68k::Machine&);
        };
        static const Scene kScenes[] = {
            {"user", [](x68k::Machine& m) { return scene::jumpTo(m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2, true); }},
            {"gfx", [](x68k::Machine& m) { return scene::startGfx(m); }},
            {"fd", [](x68k::Machine& m) { return scene::jumpTo(m, scene::kFdLoop, sizeof scene::kFdLoop / 2); }},
        };
        const int kBefore = 47, kAfter = 220; // 保存の前と後のフレーム数 (後は 4 秒ほど)
        for (const Scene& sc : kScenes) {
            CHECK_EQ(sc.start(*a.m), true);
            a.frames(kBefore);
            Blob saved;
            save(*a.m, saved);
            withTlb += hasTlb(saved);
            std::vector<uint8_t> diskAt(diskA, diskA + diskSize); // 保存の時点のディスク (起動のあとは書かないが、念のため)
            // 画面の外 (今の画面の大きさより右と下) には前の場面の絵が残っている。ステートには入らないものなので、
            // 保存した側と読んだ側の両方で消してから比べる
            a.clearPixels();
            framesChecked(*a.m, kAfter, [&]() { a.frames(1); });
            const uint32_t want = a.checksum();
            Blob sa2;
            save(*a.m, sa2);
            Box c(config);
            setRoms(*c.m);
            c.m->setCgRom(cg, cgSize);
            x68k::FloppyImage img;
            std::vector<uint8_t> d(diskAt);
            img.load(d.data(), diskSize, false, diskPath);
            c.m->setTime(1767225600);
            c.m->powerOn();
            c.frames(120); // ディスクなしで IPL ROM が待っている状態
            c.m->insertDisk(0, &img);
            const char* err = nullptr;
            CHECK_EQ(x68k::loadState(*c.m, saved.data, saved.size, err), true);
            if (err) printf("  %s\n", err);
            c.clearPixels();
            c.frames(kAfter);
            CHECK_EQ(c.checksum(), want);
            Blob sc2;
            save(*c.m, sc2);
            if (!same(sa2, sc2)) {
                printf("  states after the %s scene differ\n", sc.name);
                reportDiff(sa2, sc2);
                failures++;
            }
            c.m->ejectDisk(0);
            img.unload();
        }
        // 68060 の MMU が有効な間に保存したものの数 (TLB と ATC が入る)。IPL ROM 1.3 での Human68k と 060turbo.sys の起動では
        // 0、IPLROM060.DAT と ROM30_060.DAT では 9 のうち 7 だった
        printf("  %d of %d saved states hold the 68060 TLB and ATC\n", withTlb,
               kPoints + (int)(sizeof kScenes / sizeof kScenes[0]));
        a.m->ejectDisk(0);
        imgA.unload();
    }
    delete[] diskA;
    delete[] ipl;
    delete[] rom30;
    delete[] cg;
    delete[] disk;
    return finish();
}

} // namespace

// SASI のステータスフェーズ (HDD の割り込みが立っている) で保存し、相手の種類 (SASI のコントローラか SCSI のハードディスクか)
// を替えてから読む。SASI はコマンドを捨てて割り込みを下げるので、IOC の HDD の要求 ($E9C001 の bit4) も下がっていること
void sasiIrqAfterLoad() {
    printf("SASI: the interrupt line after a load that drops the command\n");
    x68k::Config config;
    Env e(config, false, false);
    x68k::Machine& m = *e.box.m;
    e.out(0xe9c001, 0x08); // IOC: HDD の割り込みを許す
    // TEST UNIT READY を ID 0 に出し、ステータスフェーズにする
    e.out(0xe96007, 0x01); // SELECT
    e.out(0xe96003, 0x00); // SEL を戻す
    for (int i = 0; i < 6; i++) e.out(0xe96001, 0x00);
    CHECK_EQ(m.sasi().irq(), true);
    CHECK_EQ(e.in(0xe9c001) & 0x10, 0x10); // IOC に HDD の要求が出ている
    Blob saved;
    save(m, saved);
    // ID 0 を SCSI のハードディスク (512 バイト / ブロック) につなぎ替える。つなぎ替えで今のコマンドは捨てる
    static uint8_t hds[512 * 64];
    x68k::HardDiskImage scsiImg;
    CHECK_EQ(scsiImg.load(hds, sizeof hds, x68k::Sasi::SCSI_BLOCK_SIZE, false), true);
    m.attachSasi(0, &scsiImg);
    CHECK_EQ(m.sasi().irq(), false);
    // 保存したステートでは IOC の要求が立っている。読むと SASI は相手の種類が違うのでコマンドを捨て、要求は下がる
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(m, saved.data, saved.size, err), true);
    CHECK_EQ(m.sasi().irq(), false);
    CHECK_EQ(e.in(0xe9c001) & 0x10, 0);
    // 元のディスクに戻して読むと、ステータスフェーズのまま続き、要求も立っている
    m.attachSasi(0, &e.hdImg);
    CHECK_EQ(x68k::loadState(m, saved.data, saved.size, err), true);
    CHECK_EQ(m.sasi().irq(), true);
    CHECK_EQ(e.in(0xe9c001) & 0x10, 0x10);
}

// $FC0000-$FDFFFF の見え方が違う設定 (internal_scsi=) のステートは読まない。同じ見え方なら、設定の書き方が違っても読む。
// 版 31 までのステート (v0.2.13 までに保存したもの) は、auto と同じ見え方のときだけ読む
static void testInternalScsiSetting() {
    using C = x68k::Config;
    static uint8_t ipl[x68k::Machine::IPL_SIZE] = {0x00, 0x00, 0x20, 0x00, 0x00, 0xfe, 0x01, 0x00}; // 見分けられない IPL ROM
    const C::InternalScsi modes[] = {C::INTERNAL_SCSI_AUTO, C::INTERNAL_SCSI_ON, C::INTERNAL_SCSI_OFF};
    for (int cpu : {68000, 68030}) {
        for (auto from : modes)
            for (auto to : modes) {
                for (uint32_t version : {31u, 32u, 33u, x68k::STATE_VERSION}) {
                    C ca, cb;
                    if (!ca.setCpu(cpu) || !cb.setCpu(cpu)) continue; // 68030 のないビルド
                    ca.internalScsi = from;
                    cb.internalScsi = to;
                    x68k::Machine a(ca), b(cb);
                    CHECK_EQ(a.setIplRom(ipl, sizeof ipl) && b.setIplRom(ipl, sizeof ipl), true);
                    a.powerOn();
                    b.powerOn();
                    std::vector<uint8_t> buf(x68k::stateSizeBound(a));
                    size_t n = 0;
                    CHECK_EQ(x68k::saveState(a, buf.data(), buf.size(), n, version), true);
                    const char* err = nullptr;
                    // 見分けられない IPL ROM では、68000 は 3 つとも違う見え方で、68030 は auto と on が同じ
                    const auto view = [cpu](C::InternalScsi v) { return cpu != 68000 && v == C::INTERNAL_SCSI_ON ? C::INTERNAL_SCSI_AUTO : v; };
                    const bool same = view(from) == view(to);
                    // 版 31 までには見え方を入れる所がない (off で保存しても 0)
                    const bool old = view(to) == C::INTERNAL_SCSI_AUTO;
                    if (version <= 31) CHECK_EQ(buf[61] & 6, 0);
                    CHECK_EQ(x68k::loadState(b, buf.data(), n, err), version <= 31 ? old : same);
                    if (version <= 31) { // あるはずのないビットが立っていれば、どの設定でも読まない
                        for (int bit : {2, 4}) {
                            buf[61] ^= (uint8_t)bit;
                            CHECK_EQ(x68k::loadState(b, buf.data(), n, err), false);
                            buf[61] ^= (uint8_t)bit;
                        }
                    }
                    // ほかのボードの違いは、古いステートでも見逃さない
                    buf[60] ^= 2; // まーきゅりーゆにっと
                    CHECK_EQ(x68k::loadState(b, buf.data(), n, err), false);
                }
            }
    }
    // 見え方が保存したときと同じか分からない組み合わせは 1 つだけ
    using M = x68k::Machine;
    using Cpu = m68k::CpuModel;
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68000, false, M::IPL_UNKNOWN, false), true);
    CHECK_EQ(M::stateScsiViewUnknown(2, Cpu::M68000, false, M::IPL_UNKNOWN, false), true);
    CHECK_EQ(M::stateScsiViewUnknown(32, Cpu::M68000, false, M::IPL_UNKNOWN, false), true);
    CHECK_EQ(M::stateScsiViewUnknown(33, Cpu::M68000, false, M::IPL_UNKNOWN, false), false);
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68030, false, M::IPL_UNKNOWN, false), false);
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68060, false, M::IPL_UNKNOWN, false), false);
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68000, true, M::IPL_UNKNOWN, false), false);
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68000, false, M::IPL_WITHOUT_SCSI, false), false); // EXPERT
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68000, false, M::IPL_WITH_SCSI, false), false);    // XVI、Compact
    CHECK_EQ(M::stateScsiViewUnknown(31, Cpu::M68000, false, M::IPL_UNKNOWN, true), false);
    // 読んだ Machine で調べるほう。SRAM の番地は、読む前ではなく、ステートに入っていたもので決まる
    for (uint32_t version : {31u, 32u, 33u, x68k::STATE_VERSION})
        for (bool inFc : {false, true}) {
            M a, b;
            CHECK_EQ(a.setIplRom(ipl, sizeof ipl) && b.setIplRom(ipl, sizeof ipl), true);
            a.sram()[0x0d] = inFc ? 0xfc : 0xbf;
            b.sram()[0x0d] = inFc ? 0xbf : 0xfc;
            a.sram()[0x0c] = b.sram()[0x0c] = 0;
            std::vector<uint8_t> st(x68k::stateSizeBound(a));
            size_t len = 0;
            const char* why = nullptr;
            CHECK_EQ(x68k::saveState(a, st.data(), st.size(), len, version), true);
            CHECK_EQ(x68k::loadState(b, st.data(), len, why), true);
            CHECK_EQ(x68k::stateScsiViewUnknown(b, st.data()), version <= 32 && !inFc);
        }
    // 版 32 には internal_scsi= を入れる所があるので、on か off で保存したものは、見え方が分かる
    for (auto mode : {C::INTERNAL_SCSI_ON, C::INTERNAL_SCSI_OFF}) {
        C c;
        c.internalScsi = mode;
        M a(c), b(c);
        CHECK_EQ(a.setIplRom(ipl, sizeof ipl) && b.setIplRom(ipl, sizeof ipl), true);
        std::vector<uint8_t> st(x68k::stateSizeBound(a));
        size_t len = 0;
        const char* why = nullptr;
        CHECK_EQ(x68k::saveState(a, st.data(), st.size(), len, 32), true);
        CHECK_EQ(x68k::loadState(b, st.data(), len, why), true);
        CHECK_EQ(x68k::stateScsiViewUnknown(b, st.data()), false);
    }
}

// 版 32 を書いた別のビルドの、実物のステート (tests/data/state-v32-sram-init-N.state)。N は空の SRAM の初期化の進み具合:
// 0 済んだ、1 識別子を待っている、2 識別子はそろい、書き込みの許可が閉じるのを待っている。
// ROM もディスクも入れていない Machine (68000、4MB、sram_boot= は $9070) で、SRAM、RAM、テキスト VRAM にはバスから書いた
static void testVersion32Files() {
    const auto fnv = [](const uint8_t* p, size_t n) { // FNV-1a (64 ビット)
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
        return h;
    };
    static const uint8_t kMagic[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
    static const uint64_t kSram[3] = {0x7949abad99dfb1edull, 0xb2548284a86e6325ull, 0xca199f8d1357995dull};
    static const uint64_t kCycles[3] = {5502183, 5502239, 5502143};
    for (int n = 0; n < 3; n++) {
        const std::string path = std::string(PIX68K_SOURCE_DIR "/tests/data/state-v32-sram-init-") + (char)('0' + n) + ".state";
        std::vector<uint8_t> file;
        FILE* f = fopen(path.c_str(), "rb");
        CHECK_EQ(f != nullptr, true);
        if (!f) continue;
        for (int c; (c = fgetc(f)) != EOF;) file.push_back((uint8_t)c);
        fclose(f);
        x68k::Config c;
        c.ramSize = 4 << 20;
        c.sramBootDevice = 0x9070;
        x68k::Machine m(c);
        CHECK_EQ(m.ok(), true);
        m.powerOn();
        const char* err = nullptr;
        const bool loaded = x68k::loadState(m, file.data(), file.size(), err);
        CHECK_EQ(loaded, true);
        if (!loaded) {
            printf("  %s: %s\n", path.c_str(), err ? err : "?");
            continue;
        }
        CHECK_EQ(x68k::stateScsiViewUnknown(m, file.data()), true); // internal_scsi=auto で、見分けられない IPL ROM
        CHECK_EQ(fnv(m.sram(), x68k::Machine::SRAM_SIZE), kSram[n]);
        CHECK_EQ(fnv(m.mainRam(), c.ramSize), 0x4158b939e25c5c9dull);
        CHECK_EQ(fnv(m.video().tvram(), 0x80000), 0xfda8b1066fad3f25ull);
        CHECK_EQ(m.cycles(), kCycles[n]);
        CHECK_EQ(m.frameCount(), 20u);
        // 版 32 で保存し直すと、同じファイルになる
        std::vector<uint8_t> again(x68k::stateSizeBound(m));
        size_t len = 0;
        CHECK_EQ(x68k::saveState(m, again.data(), again.size(), len, 32), true);
        again.resize(len);
        CHECK_EQ(again == file, true);
        // 初期化の進み具合は、続きを書いたときの動作で分かる
        const auto wr = [&](uint32_t addr, uint8_t v) { m.write8(addr, v, m68k::FC_SUPER_DATA); };
        const auto initial = [&] { // 識別子、容量 1MB、起動装置 0
            for (uint32_t i = 0; i < 8; i++) wr(0xed0000 + i, kMagic[i]);
            for (uint32_t i = 0; i < 4; i++) wr(0xed0008 + i, i == 1 ? 0x10 : 0);
            wr(0xed0018, 0);
            wr(0xed0019, 0);
        };
        const auto head = [&](uint32_t size, uint32_t device) {
            const uint8_t* s = m.sram();
            return memcmp(s, kMagic, sizeof kMagic) == 0 && (uint32_t)(s[8] << 24 | s[9] << 16 | s[10] << 8 | s[11]) == size &&
                   (uint32_t)(s[0x18] << 8 | s[0x19]) == device;
        };
        if (n != 2) {
            CHECK_EQ(head(4 << 20, 0x9070), n == 0);
            wr(0xe8e00d, 0x31);
            initial();
        }
        CHECK_EQ(head(1 << 20, 0), true);
        wr(0xe8e00d, 0);
        CHECK_EQ(n == 0 ? head(1 << 20, 0) : head(4 << 20, 0x9070), true); // 0 なら、書いた値のまま
    }
}

#ifndef PIX68K_NO_CPU020
// 前のコアのステートを yac68k の 68030 で読む。逆は、理由を出して断る
void crossCore() {
    printf("68030: a state of the previous core on the yac68k core, and back\n");
    static Rom rom;
    static const uint16_t prog[] = {
        0x203c, 0x1234, 0x5678,                 //         MOVE.L #$12345678,D0
        0xf23c, 0x4000, 0x0000, 0x0003,         //         FMOVE.L #3,FP0
        0x7a00,                                 //         MOVEQ #0,D5
        0x5285,                                 // loop:   ADDQ.L #1,D5
        0x4ab9, 0x0031, 0x0000,                 //         TST.L $310000
        0x67f6,                                 //         BEQ.S loop
        0x23c0, 0x0031, 0x0100,                 //         MOVE.L D0,$310100
        0x23c5, 0x0031, 0x0104,                 //         MOVE.L D5,$310104
        0xf239, 0x6000, 0x0031, 0x0108,         //         FMOVE.L FP0,$310108
        0x40f9, 0x0031, 0x010c,                 //         MOVE.W SR,$31010C
        0x60fe,                                 // done:   BRA.S done
    };
    x68k::Config config;
    config.setCpu(68030);
    auto start = [&](Box& b) {
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
    };
    // 変換なし、変換の表がメインメモリにあるとき、直接読み書きするページの外 (SRAM) にあるとき
    for (uint32_t table : {0u, 0x320000u, 0xed2000u}) {
        gYac = false;
        Box a(config);
        start(a);
        CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
        if (table) { // 先頭の 32MB を、そのままの番地に写す早期終了の記述子。TC は PS = 4KB、TIA = 7、TIB = 13
            scene::poke8(*a.m, 0xe8e00d, 0x31); // SRAM への書き込みを許す
            poke32(*a.m, table, 0x00000001);
            CHECK_EQ(peek32(*a.m, table), 1u);
            auto* c = a.m->cpu020();
            c->crp030_ = (uint64_t(0x7fff0002) << 32) | table;
            c->tc030_ = 0x80c07d00;
            c->updateMmu();
        }
        a.frames(3);
        Blob saved;
        if (!save(*a.m, saved)) return;
        const uint64_t cycles = a.m->cycles();
        m68k::Registers ra;
        a.m->getRegisters(ra);

        gYac = true;
        Box b(config);
        start(b);
        startScene(b, false);
        b.frames(3);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
        if (err) printf("  %s\n", err);
        CHECK_EQ(b.m->cycles(), cycles);
        m68k::Registers rb;
        b.m->getRegisters(rb);
        CHECK_EQ(memcmp(ra.d, rb.d, sizeof ra.d) == 0 && memcmp(ra.a, rb.a, sizeof ra.a) == 0, true);
        CHECK_EQ(rb.pc, ra.pc);
        CHECK_EQ(rb.sr, ra.sr);
        b.frames(1);
        scene::poke8(*b.m, 0x310003, 1);
        b.frames(3);
        CHECK_EQ(peek32(*b.m, 0x310100), 0x12345678u);
        CHECK_EQ(peek32(*b.m, 0x310104) > ra.d[5], true);
        CHECK_EQ(peek32(*b.m, 0x310108), 3u);

        Blob back;
        if (!save(*b.m, back)) return;
        const uint32_t before = a.checksum();
        CHECK_EQ(x68k::loadState(*a.m, back.data, back.size, err), false);
        CHECK_EQ(err && strstr(err, "yac68k") != nullptr, true);
        CHECK_EQ(a.checksum(), before); // 断ったときは何も変わらない
        std::vector<uint8_t> buf(back.size + 4096);
        size_t n = 0;
        CHECK_EQ(x68k::saveState(*b.m, buf.data(), buf.size(), n, x68k::STATE_CPU32_YAC - 1), false);
    }
    // STOP で止まっているもの、移せない MMU のレジスタ (TC の合計が 32 にならない)
    for (bool bad : {false, true}) {
        static const uint16_t stopProg[] = {0x4e72, 0x2700, 0x52b9, 0x0031, 0x0000, 0x60f8};
        gYac = false;
        Box a(config);
        start(a);
        for (uint32_t i = 0; i < 4; i++) scene::poke8(*a.m, 0x310000 + i, 0);
        CHECK_EQ(scene::jumpTo(*a.m, stopProg, sizeof stopProg / 2), true);
        a.frames(1);
        CHECK_EQ(isStopped(*a.m), true);
        if (bad) a.m->cpu020()->tc030_ = 0x80c07c00;
        Blob saved;
        if (!save(*a.m, saved)) return;
        gYac = true;
        Box b(config);
        start(b);
        startScene(b, false);
        b.frames(2);
        const uint32_t before = b.checksum();
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), !bad);
        if (bad) {
            CHECK_EQ(err && strstr(err, "MMU") != nullptr, true);
            CHECK_EQ(b.checksum(), before);
            continue;
        }
        b.frames(2);
        CHECK_EQ(isStopped(*b.m), true);
        CHECK_EQ(peek32(*b.m, 0x310000), 0u);
    }
    gYac = false;
}

// 前のコアのステートを読むときの、PC の 2 語の先読み。CPU が読むのと同じ所から読み、読めない番地なら使うときにバスエラーになる
void crossCoreFetch() {
    printf("68030: the prefetched words when a state of the previous core is loaded on the yac68k core\n");
    static Rom rom;
    auto start = [&](Box& b) {
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
    };
    auto cross = [&](Box& a, const x68k::Config& config, const std::function<void(Box&)>& check) {
        Blob saved;
        if (!save(*a.m, saved)) return;
        gYac = true;
        Box b(config);
        start(b);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.m, saved.data, saved.size, err), true);
        if (err) printf("  %s\n", err);
        check(b);
        gYac = false;
    };
    // ハイメモリの命令。下の 24 ビットが同じ番地の本体の RAM には、別の命令を置く。mapped なら、アドレス変換で論理番地
    // $02000000 からの 32MB を物理番地 $00000000 からに写し、$03004000 で同じ命令を実行している途中にする
    for (bool mapped : {false, true}) {
        static const uint16_t prog[] = {
            0x23fc, 0x5243, 0x60fc, 0x0100, 0x4000, // MOVE.L #$524360FC,$01004000 (loop: ADDQ.W #1,D3 / BRA.S loop)
            0x23fc, 0x5244, 0x5244, 0x0000, 0x4000, // MOVE.L #$52445244,$00004000 (ADDQ.W #1,D4 を 2 つ)
            0x7600, 0x7800,                         // MOVEQ #0,D3 / MOVEQ #0,D4
            0x4ef9, 0x0100, 0x4000,                 // JMP $01004000
        };
        x68k::Config config;
        config.setCpu(68030);
        config.highMemSize = 1u << 20;
        gYac = false;
        Box a(config);
        start(a);
        CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
        a.frames(1);
        m68k::Registers ra;
        if (mapped) { // 早期終了の記述子 2 つ (32MB ずつ)。どちらも物理番地 0 から
            poke32(*a.m, 0x320000, 1);
            poke32(*a.m, 0x320004, 1);
            auto* c = a.m->cpu020();
            c->crp030_ = (uint64_t(0x7fff0002) << 32) | 0x320000;
            c->tc030_ = 0x80c07d00;
            c->updateMmu();
            a.m->getRegisters(ra);
            ra.pc += 0x02000000;
            a.m->setRegisters(ra);
            a.m->run(100);
        }
        a.m->getRegisters(ra);
        CHECK_EQ(ra.pc & ~3u, mapped ? 0x03004000u : 0x01004000u);
        cross(a, config, [&](Box& b) {
            m68k::Registers r;
            b.m->getRegisters(r);
            CHECK_EQ(r.pc, ra.pc);
            CHECK_EQ(r.prefetch[0], (ra.pc & 2) ? 0x60fcu : 0x5243u);
            b.m->run(100);
            b.m->getRegisters(r);
            CHECK_EQ(r.d[4] & 0xffff, 0);
            CHECK_EQ((r.d[3] & 0xffff) != (ra.d[3] & 0xffff), true);
        });
    }
    // ユーザモードで、エリアセットで保護された RAM ($0-$1FFF) を指す PC、その最後の語、2 語目だけが保護された番地 (テキスト VRAM の
    // 終わりと I/O の先頭)。FC2 ピンをカットした本体では読める
    struct Place {
        uint32_t pc;
        bool cut;
        uint32_t ran, faults;
    };
    for (const Place& p : {Place{0x1800, false, 0, 1}, Place{0x1ffc, false, 0, 1}, Place{0x1ffe, false, 0, 1}, Place{0xe7fffe, false, 1, 1},
                           Place{0x1800, true, 1, 0}}) {
        static const uint16_t handler[] = {0x5286, 0x60fe}; // ADDQ.L #1,D6 / BRA.S *
        x68k::Config config;
        config.setCpu(68030);
        config.setCutFc2Pin(p.cut);
        gYac = false;
        Box a(config);
        start(a);
        CHECK_EQ(scene::jumpTo(*a.m, handler, 2), true);
        poke32(*a.m, 8, scene::kCode); // バスエラー
        scene::poke16(*a.m, p.pc, 0x5283); // ADDQ.L #1,D3 / BRA.S *
        if (p.pc < 0x2000) scene::poke16(*a.m, p.pc + 2, 0x60fe);
        m68k::Registers r;
        a.m->getRegisters(r);
        r.pc = p.pc;
        r.sr = 0;
        r.usp = scene::kStack - 0x1000;
        r.d[3] = r.d[6] = 0;
        r.prefetch[0] = 0x5283;
        r.prefetch[1] = 0x60fe;
        a.m->setRegisters(r);
        cross(a, config, [&](Box& b) {
            b.m->run(2000);
            b.m->getRegisters(r);
            CHECK_EQ(r.d[3], p.ran);
            CHECK_EQ(r.d[6], p.faults);
        });
    }
}

// 時刻の端数は 1 サイクル (SUB) 未満。それ以上の値のステートは、保存では作られないので断る
// 68060 は、速さを SPEED060_MIN % まで下げられるので、そのときの 1 命令クロック (SUB * 100 / SPEED060_MIN) 未満
void timeFraction(int cpu) {
    printf("%d on the yac68k core: the fraction of a cycle in the state\n", cpu);
    x68k::Config c;
    c.setCpu(cpu);
    Env e(c, false, false);
    Blob good;
    if (!save(*e.box.m, good)) return;
    // 端数は、FPU の部分のあとの時刻 (8 バイト) の次
    const uint64_t sub = e.box.m->yacCpu32()->subCycles();
    size_t at = 0;
    int found = 0;
    for (size_t i = findTag(good, cpu == 68060 ? "06FY" : "2886"), end = i + 2000; i && i < end && i + 12 <= good.size; i++) {
        if (((uint64_t)get32(good.data + i) | (uint64_t)get32(good.data + i + 4) << 32) == sub) at = i + 8, found++;
    }
    CHECK_EQ(found, 1);
    if (found != 1) return;
    const uint32_t SUB = x68k::YacCpu32::SUB * (cpu == 68060 ? 100u / x68k::YacCpu32::SPEED060_MIN : 1u);
    for (uint32_t v : {SUB - 1, SUB, 0xffffffffu}) {
        std::vector<uint8_t> bad(good.data, good.data + good.size);
        put32le(bad.data() + at, v);
        fixHeader(bad.data(), bad.size());
        const uint32_t before = e.box.checksum();
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*e.box.m, bad.data(), bad.size(), err), v < SUB);
        if (v >= SUB) CHECK_EQ(e.box.checksum(), before);
    }
}

// DMAC が書いた RAM は、CPU がデータキャッシュを消すまで古い値に見える。間にステートの保存と読み込みを挟んでも同じ
void dmaAndDataCache() {
    printf("68030 on the yac68k core: DMA and the data cache\n");
    static Rom rom;
    static const uint16_t prog[] = {
        0x4e7b, 0x7002,                 //         MOVEC D7,CACR
        0x2239, 0x0031, 0x0000,         // loop:   MOVE.L $310000,D1
        0x5285,                         //         ADDQ.L #1,D5
        0x4a79, 0x00eb, 0x8000,         //         TST.W $EB8000 (PCG。キャッシュに入らない)
        0x67f0,                         //         BEQ.S loop
        0x08c7, 0x000b,                 //         BSET #11,D7 (CD: データキャッシュを消す)
        0x4e7b, 0x7002,                 //         MOVEC D7,CACR
        0x2439, 0x0031, 0x0000,         //         MOVE.L $310000,D2
        0x60fe,                         //         BRA.S *
    };
    x68k::Config config;
    config.setCpu(68030);
    auto start = [&](Box& b) {
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
    };
    const uint32_t before = 0x11223344, after = 0x55667788;
    for (bool cache : {false, true}) {
        for (int stateAt = 0; stateAt < 3; stateAt++) { // 1 なら DMA の前、2 なら DMA のあとにステートを挟む
            Box a(config);
            Box other(config);
            start(a);
            start(other);
            Box* b = &a;
            auto swap = [&] {
                Blob saved;
                if (!save(*a.m, saved)) return;
                const char* err = nullptr;
                CHECK_EQ(x68k::loadState(*other.m, saved.data, saved.size, err), true);
                b = &other;
            };
            poke32(*a.m, 0x310000, before);
            poke32(*a.m, 0x320000, after);
            scene::poke16(*a.m, 0xeb8000, 0);
            m68k::Registers r;
            a.m->getRegisters(r);
            r.d[7] = cache ? 0x0100 : 0; // ED
            a.m->setRegisters(r);
            CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
            a.m->run(2000);
            if (stateAt == 1) swap();
            // チャネル 2 で $320000 から $310000 へ 4 バイト写す (メモリからメモリ、開始を書いた中で終わる)
            const int sd = m68k::FC_SUPER_DATA;
            const uint32_t dma = 0xe84080;
            b->m->write16(dma + 0x04, 0x0811, sd); // DCR: 16 ビットのポート、OCR: メモリ → デバイス、ワード、最大速度
            b->m->write16(dma + 0x0a, 2, sd);
            poke32(*b->m, dma + 0x0c, 0x320000);
            poke32(*b->m, dma + 0x14, 0x310000);
            b->m->write8(dma + 0x29, (uint8_t)sd, sd);
            b->m->write8(dma + 0x31, (uint8_t)sd, sd);
            b->m->write16(dma + 0x06, 0x0580, sd);
            CHECK_EQ(peek32(*b->m, 0x310000), after);
            if (stateAt == 2) swap();
            b->m->getRegisters(r);
            const uint32_t loops = r.d[5];
            b->m->run(2000);
            b->m->getRegisters(r);
            CHECK_EQ(r.d[5] > loops + 2, true);
            CHECK_EQ(r.d[1], cache ? before : after);
            scene::poke16(*b->m, 0xeb8000, 1);
            b->m->run(2000);
            b->m->getRegisters(r);
            CHECK_EQ(r.d[1], cache ? before : after);
            CHECK_EQ(r.d[2], after);
        }
    }
}

// 68060 のデータキャッシュはコピーバック: CPU が書いた値はキャッシュだけにあり、メモリは古いまま。DMAC が読む前には
// メモリに出し、DMAC が書いた所はキャッシュから消す (Machine::cpuSnoopRead() / cpuSnoopWrite())。間にステートを挟んでも同じ
void copyback060() {
    printf("68060 on the yac68k core: DMA and the copyback data cache\n");
    static Rom rom;
    static const uint16_t prog[] = {
        0x4e7b, 0x0003,                                 //       MOVEC D0,TC (変換なし。データはコピーバック)
        0x4e7b, 0x7002,                                 //       MOVEC D7,CACR (EDC)
        0x23fc, 0x5566, 0x7788, 0x0031, 0x0000,         //       MOVE.L #$55667788,$310000
        0x5285,                                         // loop: ADDQ.L #1,D5
        0x2239, 0x0032, 0x0000,                         //       MOVE.L $320000,D1
        0x60f6,                                         //       BRA.S loop
    };
    x68k::Config config;
    config.setCpu(68060);
    const uint32_t before = 0x11223344, after = 0x55667788;
    auto raw = [](Box& b, uint32_t a) { return get32(b.m->mainRam() + a); }; // キャッシュを見ない
    const uint32_t rawBefore = 0x44332211, rawAfter = 0x88776655;            // get32() はリトルエンディアン
    for (int stateAt = 0; stateAt < 3; stateAt++) { // 1 なら DMA の前、2 なら DMA のあとにステートを挟む
        Box a(config), other(config);
        for (Box* b : {&a, &other}) {
            b->m->setIplRom(rom.b, sizeof rom.b);
            b->m->powerOn();
            b->frames(2);
        }
        Box* b = &a;
        auto swap = [&] {
            Blob saved;
            if (!save(*a.m, saved)) return;
            const char* err = nullptr;
            CHECK_EQ(x68k::loadState(*other.m, saved.data, saved.size, err), true);
            b = &other;
        };
        poke32(*a.m, 0x310000, before);
        poke32(*a.m, 0x320000, before);
        m68k::Registers r;
        a.m->getRegisters(r);
        r.d[0] = 0x0100;
        r.d[7] = 0x80000000;
        a.m->setRegisters(r);
        CHECK_EQ(scene::jumpTo(*a.m, prog, sizeof prog / 2), true);
        a.m->run(4000);
        if (stateAt == 1) swap();
        CHECK_EQ(b->m->yacCpu32()->core().hasDirtyCacheLines(), true);
        CHECK_EQ(raw(*b, 0x310000), rawBefore);
        { // ホストが見ると新しい値が見え、キャッシュとメモリは変わらない (見る前と後のステートが同じ)
            Blob seen, unseen;
            if (!save(*b->m, unseen)) return;
            CHECK_EQ(peek32(*b->m, 0x310000), after);
            uint8_t part[8] = {};
            b->m->peekRam(0x30fffe, part, sizeof part); // 行の境目をまたぐ
            CHECK_EQ(part[2] == 0x55 && part[3] == 0x66 && part[4] == 0x77 && part[5] == 0x88, true);
            CHECK_EQ(part[0] == b->m->mainRam()[0x30fffe] && part[7] == b->m->mainRam()[0x310005], true);
            CHECK_EQ(b->m->yacCpu32()->core().hasDirtyCacheLines(), true);
            CHECK_EQ(raw(*b, 0x310000), rawBefore);
            if (!save(*b->m, seen)) return;
            CHECK_EQ(seen.size == unseen.size && !memcmp(seen.data, unseen.data, seen.size), true);
        }
        b->m->getRegisters(r);
        CHECK_EQ(r.d[1], before);
        const int sd = m68k::FC_SUPER_DATA;
        const uint32_t dma = 0xe84080; // チャネル 2 で $310000 から $320000 へ 4 バイト写す
        b->m->write16(dma + 0x04, 0x0811, sd);
        b->m->write16(dma + 0x0a, 2, sd);
        poke32(*b->m, dma + 0x0c, 0x310000);
        poke32(*b->m, dma + 0x14, 0x320000);
        b->m->write8(dma + 0x29, (uint8_t)sd, sd);
        b->m->write8(dma + 0x31, (uint8_t)sd, sd);
        b->m->write16(dma + 0x06, 0x0580, sd);
        CHECK_EQ(raw(*b, 0x310000), rawAfter);
        CHECK_EQ(raw(*b, 0x320000), rawAfter);
        if (stateAt == 2) swap();
        b->m->getRegisters(r);
        const uint32_t loops = r.d[5];
        b->m->run(4000);
        b->m->getRegisters(r);
        CHECK_EQ(r.d[5] > loops + 2, true);
        CHECK_EQ(r.d[1], after);
        CHECK_EQ(peek32(*b->m, 0x310000), after);
    }
}

// 頼んだバイト数より短く終わる DMA (SCSI の INQUIRY は 36 バイト、FDC はトラックの終わりのエラー): 装置が渡さなかった所の、
// キャッシュだけにあった CPU の書き込み (0 で埋めた値) が残る。まとめて転送する経路でも、1 バイトずつでも、前のコアでも同じ
void copybackShortDma060() {
    printf("68060: a DMA that ends early keeps what the CPU wrote behind it\n");
    static Rom rom;
    static const uint16_t prog[] = {
        0x4e7b, 0x0003,         //       MOVEC D0,TC (変換なし。データはコピーバック)
        0x4e7b, 0x7002,         //       MOVEC D7,CACR (EDC)
        0x41f9, 0x0031, 0x0000, //       LEA $310000,A0
        0x363c, 0x03ff,         //       MOVE.W #1023,D3
        0x4298,                 // loop: CLR.L (A0)+
        0x51cb, 0xfffc,         //       DBRA D3,loop
        0x2239, 0x0031, 0x0008, // read: MOVE.L $310008,D1 (装置が書く所。キャッシュに残った前の値を読まないこと)
        0x60f8,                 //       BRA.S read
    };
    static uint8_t scsiRom[0x100], hd[1 << 20], fd[1261568];
    memset(scsiRom, 0xff, sizeof scsiRom);
    for (size_t i = 0; i < sizeof fd; i++) fd[i] = (uint8_t)(i * 7 + (i >> 8) + 1) | 1; // 0 はない
    x68k::Config config;
    config.setCpu(68060);
    const int sd = m68k::FC_SUPER_DATA;
    const bool outer = gYac;
    for (bool yac : {true, false}) {
        for (bool block : {true, false}) {
            for (bool scsi : {true, false}) {
                x68k::HardDiskImage hdImg;
                x68k::FloppyImage fdImg;
                CHECK_EQ(hdImg.load(hd, sizeof hd, 512), true);
                CHECK_EQ(fdImg.load(fd, sizeof fd, false), true);
                gYac = yac;
                Box box(config);
                gYac = outer;
                x68k::Machine& m = *box.m;
                CHECK_EQ(m.yacCpu32() != nullptr, yac);
                m.setIplRom(rom.b, sizeof rom.b);
                CHECK_EQ(m.setScsiRom(scsiRom, sizeof scsiRom), true);
                m.setDmaBlock(block);
                x68k::Profile prof;
                prof.clock = []() -> uint64_t { return 0; };
                m.setProfile(&prof);
                m.powerOn();
                m.attachScsi(0, &hdImg);
                m.insertDisk(0, &fdImg);
                box.frames(2);
                const uint32_t buf = 0x310000, at = buf + 6; // 行の途中から
                for (uint32_t i = 0; i < 0x1000; i++) scene::poke8(m, buf + i, 0xee);
                m68k::Registers r;
                m.getRegisters(r);
                r.d[0] = 0x0100;
                r.d[7] = 0x80000000;
                m.setRegisters(r);
                CHECK_EQ(scene::jumpTo(m, prog, sizeof prog / 2), true);
                m.run(100000);
                bool ok;
                for (uint32_t i = 0; i < 0x1000; i += 0x7f) CHECK_EQ(m.peek8(buf + i, ok), 0);
                if (yac) CHECK_EQ(m.mainRam()[at + 0x100], 0xee); // キャッシュだけにある
                const int ch = scsi ? 1 : 0;
                const uint32_t count = scsi ? 255 : 2048, got = scsi ? 36 : 1024;
                auto dma = [&](uint32_t dar) {
                    const uint32_t b = 0xe84000 + 0x40 * (uint32_t)ch;
                    m.write8(b + 0x00, 0xff, sd);
                    m.write8(b + 0x04, 0x80, sd);
                    m.write8(b + 0x05, 0xb2, sd); // デバイス → メモリ、8 ビット、外部要求
                    m.write8(b + 0x06, 0x04, sd);
                    m.write16(b + 0x0a, (uint16_t)count, sd);
                    poke32(m, b + 0x0c, at);
                    poke32(m, b + 0x14, dar);
                    m.write8(b + 0x29, (uint8_t)sd, sd);
                    m.write8(b + 0x31, (uint8_t)sd, sd);
                    m.write8(b + 0x07, 0x80, sd);
                };
                if (scsi) {
                    using x68k::Spc;
                    auto wr = [&](int reg, uint8_t v) { m.write8(0xe96021 + 2 * (uint32_t)reg, v, sd); };
                    wr(Spc::SCTL, Spc::SCTL_RESET);
                    wr(Spc::BDID, 7);
                    wr(Spc::SCTL, Spc::SCTL_ARBITRATION);
                    wr(Spc::PCTL, 0);
                    wr(Spc::TEMP, 0x81);
                    wr(Spc::TCH, 0x0f);
                    wr(Spc::SCMD, Spc::CMD_SELECT);
                    wr(Spc::INTS, 0xff);
                    wr(Spc::PCTL, Spc::PH_COMMAND);
                    wr(Spc::TCH, 0);
                    wr(Spc::TCM, 0);
                    wr(Spc::TCL, 6);
                    wr(Spc::SCMD, Spc::CMD_TRANSFER | Spc::SCMD_PT);
                    for (uint8_t c : {0x12, 0, 0, 0, 255, 0}) wr(Spc::DREG, c); // INQUIRY
                    wr(Spc::INTS, 0xff);
                    wr(Spc::PCTL, Spc::PH_DATA_IN);
                    wr(Spc::TCL, 255);
                    wr(Spc::SCMD, Spc::CMD_TRANSFER);
                    dma(0xe96021 + 2 * Spc::DREG);
                } else {
                    m.write8(0xe94007, 0x80, sd); // ドライブ 0 のモータ
                    box.frames(120);
                    dma(0xe94003);
                    // READ DATA: シリンダ 0、ヘッド 0、最後のセクタ (8) から。1 セクタでトラックの終わりのエラーになる
                    for (uint8_t c : {0x46, 0, 0, 0, 8, 3, 8, 0x35, 0xff}) {
                        for (int i = 0; i < 1000 && !(m.read8(0xe94001, sd) & 0x80); i++) m.run(100);
                        m.write8(0xe94003, c, sd);
                    }
                }
                box.frames(60);
                CHECK_EQ(prof.dmaBlockBytes > 0, block);
                m.setProfile(nullptr);
                uint32_t data = 0, zero = 0, before = 0;
                for (uint32_t i = 0; i < 6; i++) before += m.peek8(buf + i, ok) == 0;
                for (uint32_t i = 0; i < got; i++) {
                    static const uint8_t inquiry[5] = {0x00, 0x00, 0x02, 0x02, 0x1f};
                    data += scsi ? i >= 5 || m.peek8(at + i, ok) == inquiry[i] : m.peek8(at + i, ok) == fd[7 * 1024 + i];
                }
                for (uint32_t i = got; i < count + 32; i++) zero += m.peek8(at + i, ok) == 0;
                CHECK_EQ(before, 6);
                CHECK_EQ(data, got);
                m.getRegisters(r);
                CHECK_EQ(r.d[1], peek32(m, buf + 8));
                CHECK_EQ(r.d[1] != 0, true);
                CHECK_EQ(zero, count + 32 - got);
                CHECK_EQ(m.read16(0xe8400a + 0x40 * (uint32_t)ch, sd), count - got); // MTC: 残りは転送されていない
                m.attachScsi(0, nullptr);
            }
        }
    }
}

// ローカルメモリを積んでいない所は、コピーバックのデータキャッシュが有効でも、書いた値が残らない。積んである所は残る
void openLocal060() {
    printf("68060: writes to unmounted local memory are lost, also with the data cache on\n");
    static Rom rom;
    static const uint16_t prog[] = {
        0x4e7b, 0x0003,                         // MOVEC D0,TC (変換なし。データはコピーバック)
        0x4e7b, 0x7002,                         // MOVEC D7,CACR (EDC)
        0x23fc, 0x5566, 0x7788, 0x10ff, 0xfff0, // MOVE.L #$55667788,$10FFFFF0 (16MB の終わり)
        0x23fc, 0x5566, 0x7788, 0x1100, 0x0000, // MOVE.L #$55667788,$11000000 (積んでいない)
        0x2239, 0x10ff, 0xfff0,                 // MOVE.L $10FFFFF0,D1
        0x2439, 0x1100, 0x0000,                 // MOVE.L $11000000,D2
        0x60fe,                                 // BRA.S *
    };
    const bool outer = gYac;
    for (bool yac : {true, false}) {
        x68k::Config config;
        config.setCpu(68060);
        config.localMemSize = 16u << 20;
        gYac = yac;
        Box b(config);
        gYac = outer;
        CHECK_EQ(b.m->yacCpu32() != nullptr, yac);
        b.m->setIplRom(rom.b, sizeof rom.b);
        b.m->powerOn();
        b.frames(2);
        m68k::Registers r;
        b.m->getRegisters(r);
        r.d[0] = 0x0100;
        r.d[7] = 0x80000000;
        b.m->setRegisters(r);
        CHECK_EQ(scene::jumpTo(*b.m, prog, sizeof prog / 2), true);
        b.m->run(4000);
        b.m->getRegisters(r);
        CHECK_EQ(r.d[1], 0x55667788);
        CHECK_EQ(r.d[2], 0xffffffff);
    }
}

// IPL ROM 1.3 の書き換え (Machine::patchIplFor060()) を、書き換える所の元の命令だけを置いた ROM で見る
struct PatchRom : Rom {
    PatchRom() {
        auto at = [this](uint32_t a, std::initializer_list<uint16_t> w) {
            for (uint16_t v : w) put16(a - 0xfe0000, v), a += 2;
        };
        at(0xff0030, {0x203c, 0x1392, 0x1127, 0x4e75});                   // _ROMVER
        at(0xff014a, {0x303c, 0x2101, 0x4e7b, 0x0002});                   // 起動時の CACR
        at(0xff0770, {0x6100, 0x0002, 0x2e1f, 0x60fe});                   // 使っていないベクタ
        at(0xff828e, {0x4e7a, 0x0002, 0x807c, 0x0808, 0x4e7b, 0x0002});   // キャッシュを消す所
        at(0xffc7a8, {0x4e7a, 0x0002, 0x807c, 0x0808, 0x4e7b, 0x0002});
        at(0xffac6e, {0x84fc, 0x0342});                                   // 待ちのループ
        at(0xffac80, {0x7001, 0x4e7b, 0x0002});
        at(0xffacda, {0x84fc, 0x0342});
        at(0xffc78c, {0x4e7a, 0x1002});                                   // CACR の取得と設定
        at(0xffc7cc, {0x4e7b, 0x1002, 0x4e75});
    }
};

// yac68k の書き換えは、全部できるときだけする。MOVEP は、ユーザモードのプログラムのものならユーザモードとして読み書きする
void romPatch060() {
    printf("68060: patches of the IPL ROM 1.3, and MOVEP in user and supervisor mode\n");
    x68k::Config config;
    config.setCpu(68060);
    const bool outer = gYac;
    // 書き換える所を 1 つずつ使えなくする: 0 は全部できるとき、ほかは 1 バイトを変える番地
    static const uint32_t kUsed[] = {0, 0xffefa0, 0xffefb3, 0xffefc0, 0xfff091, 0xffee40, 0xff083c, 0xff0775, 0xff8293, 0xffc7ad, 0xffacdd};
    for (uint32_t used : kUsed) {
        static PatchRom rom, plain;
        rom = plain;
        if (used) rom.b[used - 0xfe0000] ^= 0x01;
        gYac = true;
        Box b(config);
        gYac = outer;
        CHECK_EQ(b.m->setIplRom(rom.b, sizeof rom.b), true);
        for (uint32_t a : {0xff014eu, 0xff0770u, 0xff8292u, 0xffac6eu, 0xffac82u, 0xffacdau, 0xffc78cu, 0xffc7acu, 0xffc7ccu, 0xffefa0u, 0xffefc0u}) {
            bool ok, changed = false;
            for (uint32_t i = 0; i < 4; i++) changed |= b.m->peek8(a + i, ok) != rom.b[a + i - 0xfe0000];
            CHECK_EQ(changed, used == 0);
        }
    }
    static PatchRom rom;
    static const uint16_t prog[] = {
        0x203c, 0x1122, 0x3344, // MOVE.L #$11223344,D0
        0x41f9, 0x0033, 0x0000, // LEA $330000,A0
        0x01c8, 0x0001,         // MOVEP.L D0,1(A0)
        0x0348, 0x0001,         // MOVEP.L 1(A0),D1
        0x0708, 0x0003,         // MOVEP.W 3(A0),D3
        0x018f, 0x0010,         // MOVEP.W D0,16(A7)
        0x018f, 0xfff0,         // MOVEP.W D0,-16(A7) (yac68k の処理がレジスタを退避する所に近い)
        0x018f, 0xff78,         // MOVEP.W D0,-136(A7) (守る範囲の終わり)
        0x48f9, 0xffff, 0x0031, 0x0040, // MOVEM.L D0-A7,$310040 (バスエラーのあとは、yac68k では処理の途中の値になる)
        0x41f9, 0x001f, 0x0000, // LEA $1F0000,A0 (エリアセットで守った RAM)
        0x01c8, 0x0000,         // MOVEP.L D0,0(A0)
        0x0b48, 0x0000,         // MOVEP.L 0(A0),D5
        0x5287,                 // ADDQ.L #1,D7
        0x60fe,                 // BRA.S *
    };
    for (bool yac : {true, false}) {
        for (bool user : {true, false}) {
            gYac = yac;
            Box b(config);
            gYac = outer;
            x68k::Machine& m = *b.m;
            m.setIplRom(rom.b, sizeof rom.b);
            m.powerOn();
            b.frames(2);
            poke32(m, 61 * 4, 0x3dff0770);
            poke32(m, 2 * 4, 0x311000); // バスエラー: ADDQ.L #1,$310000 / BRA.S *
            poke32(m, 0x310000, 0);
            const uint16_t handler[] = {0x52b9, 0x0031, 0x0000, 0x60fe};
            for (uint32_t i = 0; i < 4; i++) scene::poke16(m, 0x311000 + 2 * i, handler[i]);
            for (uint32_t i = 0; i < 8; i++) scene::poke8(m, 0x330000 + i, 0xee), scene::poke8(m, 0x1f0000 + i, 0xee);
            scene::poke8(m, 0xe86001, 0xff); // $000000-$1FFFFF を守る
            m68k::Registers r;
            m.getRegisters(r);
            for (int i = 0; i < 8; i++) r.d[i] = 0xd0d0d0d0 + 0x01010101 * (uint32_t)i;
            for (int i = 0; i < 7; i++) r.a[i] = 0xa0a0a0a0 + 0x01010101 * (uint32_t)i;
            r.d[5] = r.d[7] = 0;
            m.setRegisters(r);
            CHECK_EQ(scene::jumpTo(m, prog, sizeof prog / 2, user), true);
            m68k::ControlRegisters c;
            if (yac) { // SFC と DFC も元のまま
                m.yacCpu32()->core().getControlRegisters(c);
                c.sfc = 3, c.dfc = 4;
                CHECK_EQ(m.yacCpu32()->core().setControlRegisters(c), true);
            }
            m.run(20000);
            if (yac && !user) {
                m.yacCpu32()->core().getControlRegisters(c);
                CHECK_EQ(c.sfc == 3 && c.dfc == 4, true);
            }
            m.getRegisters(r);
            CHECK_EQ(peek32(m, 0x330000), 0xee11ee22);
            CHECK_EQ(peek32(m, 0x330004), 0xee33ee44);
            const uint32_t stack = user ? scene::kStack - 0x1000 : scene::kStack;
            bool ok;
            for (uint32_t at : {stack + 16, stack - 16, stack - 136}) {
                CHECK_EQ(m.peek8(at, ok), 0x33);
                CHECK_EQ(m.peek8(at + 2, ok), 0x44);
            }
            // 読んだ先 (D1、D3) と、MOVE.L と LEA で決めた D0、A0 のほかは、どのレジスタも元のまま
            for (uint32_t i = 0; i < 16; i++) {
                const uint32_t want = i == 0   ? 0x11223344
                                      : i == 1 ? 0x11223344
                                      : i == 3 ? 0xd3d32233
                                      : i == 5 || i == 7 ? 0
                                      : i == 8           ? 0x330000
                                      : i == 15          ? stack
                                      : i < 8            ? 0xd0d0d0d0 + 0x01010101 * i
                                                         : 0xa0a0a0a0 + 0x01010101 * (i - 8);
                CHECK_EQ(peek32(m, 0x310040 + 4 * i), want);
            }
            CHECK_EQ(peek32(m, 0x1f0000), user ? 0xeeeeeeee : 0x11ee22ee);
            CHECK_EQ(peek32(m, 0x310000), user ? 1 : 0);
            CHECK_EQ(r.d[5], user ? 0 : 0x11223344);
            CHECK_EQ(r.d[7], user ? 0 : 1);
        }
    }
}

// 読み終えた命令を置くメモリ (yac030BlockKB、yac060BlockKB) の有無で、結果も時刻も変わらない。古い命令を実行しやすい所を順に通し、
// 段ごとにステートの全バイト (レジスタ、キャッシュ、メモリ、時刻) を比べる
void blocks(int cpu) {
    const bool is060 = cpu == 68060;
    printf("%d on the yac68k core: the same with and without the memory for decoded instructions\n", cpu);
    static Rom rom, rom2;
    // $FE2000: ADDQ.L #1,D2 / RTS。差し替えたあとは ADDQ.L #2,D2 / RTS
    rom.put16(0x2000, 0x5282), rom.put16(0x2002, 0x4e75);
    rom2.put16(0x2000, 0x5482), rom2.put16(0x2002, 0x4e75);
    static const uint16_t prog060[] = {
        0x4e7b, 0x0003,         //       MOVEC D0,TC (変換なし)
        0x4e7b, 0x7002,         //       MOVEC D7,CACR (EDC、ESB、EBC、EIC)
        0x4e7a, 0x4808,         //       MOVEC PCR,D4
        0x08c4, 0x0000,         //       BSET #0,D4 (ESS)
        0x4e7b, 0x4808,         //       MOVEC D4,PCR
        0x7a3f,                 // loop: MOVEQ #63,D5
        0x4eb9, 0x0032, 0x0000, // in:   JSR $320000 (DMA で書き換える)
        0x4eb9, 0x00fe, 0x2000, //       JSR $FE2000 (ROM。差し替える)
        0x23c1, 0x0033, 0x0000, //       MOVE.L D1,$330000
        0xd6b9, 0x0033, 0x0000, //       ADD.L $330000,D3
        0x51cd, 0xffe6,         //       DBRA D5,in
        0x4e72, 0x2000,         //       STOP #$2000 (タイマ D で起きる)
        0x60dc,                 //       BRA.S loop
    };
    static const uint16_t prog030[] = {
        0x7a3f,                 // loop: MOVEQ #63,D5
        0x4e7b, 0x7002,         // in:   MOVEC D7,CACR (両方のキャッシュを消して使う。68030 は、DMA が書いた所を自分では消さない)
        0x4eb9, 0x0032, 0x0000, //       JSR $320000 (DMA で書き換える)
        0x4eb9, 0x00fe, 0x2000, //       JSR $FE2000 (ROM。差し替える)
        0x23c1, 0x0033, 0x0000, //       MOVE.L D1,$330000
        0xd6b9, 0x0033, 0x0000, //       ADD.L $330000,D3
        0x51cd, 0xffe2,         //       DBRA D5,in
        0x4e72, 0x2000,         //       STOP #$2000 (タイマ D で起きる)
        0x60d8,                 //       BRA.S loop
    };
    const uint16_t* const prog = is060 ? prog060 : prog030;
    const size_t words = is060 ? sizeof prog060 / 2 : sizeof prog030 / 2;
    static const uint16_t sub[] = {0x5281, 0x4e75}, sub2[] = {0x5881, 0x4e75}; // ADDQ.L #1,D1 / ADDQ.L #4,D1
    static const uint16_t handler[] = {0x52b9, 0x0031, 0x0004, 0x4e73};       // ADDQ.L #1,$310004 / RTE
    x68k::Config config;
    config.setCpu(cpu);
    if (is060) config.localMemSize = 16u << 20;
    config.setCpu32Core(x68k::Config::Cpu32Core::YAC);
    x68k::Config none = config;
    (is060 ? none.yac060BlockKB : none.yac030BlockKB) = 0;
    const size_t full = is060 ? 16u << 20 : 2u << 20;
    // 確保できなければ半分ずつ減らし、それでもだめなら使わない
    for (auto [limit, want] : {std::pair<size_t, size_t>{0, full}, {full / 4 + 4096, full / 4}, {300u << 10, 256u << 10}, {1000, 0}}) {
        gNothrowLimit = limit;
        x68k::Machine* m = new x68k::Machine(config);
        gNothrowLimit = 0;
        CHECK_EQ(m->ok() && m->yacCpu32(), true);
        CHECK_EQ(m->yacCpu32()->blockBytes(), want);
        delete m;
    }
    Box a(config), b(none), c(config), d(none);
    const int sd = m68k::FC_SUPER_DATA;
    for (Box* x : {&a, &b, &c, &d}) {
        x68k::Machine& m = *x->m;
        CHECK_EQ(m.yacCpu32()->blockBytes() != 0, x == &a || x == &c);
        m.setIplRom(rom.b, sizeof rom.b);
        m.powerOn();
        x->frames(2);
        for (uint32_t i = 0; i < 2; i++) {
            scene::poke16(m, 0x320000 + 2 * i, sub[i]);
            scene::poke16(m, 0x321000 + 2 * i, sub2[i]);
        }
        for (uint32_t i = 0; i < 4; i++) scene::poke16(m, 0x311000 + 2 * i, handler[i]);
        poke32(m, 0x310004, 0);
        poke32(m, 0x44 * 4, 0x311000);
        for (auto [at, v] : {std::pair<uint32_t, uint8_t>{0xe88017, 0x40}, {0xe88007, 0}, {0xe88013, 0}, {0xe88009, 0x10},
                             {0xe88015, 0x10}, {0xe88025, 250}, {0xe8801d, 0x01}})
            scene::poke8(m, at, v); // MFP のタイマ D だけ (約 250us ごと)
        m68k::Registers r;
        m.getRegisters(r);
        r.d[0] = 0x0100;
        r.d[1] = r.d[2] = r.d[3] = 0;
        r.d[7] = is060 ? 0xa0808000 : 0x2909; // 68030: WA、CD、ED、CI、EI
        m.setRegisters(r);
    }
    for (Box* x : {&a, &b}) CHECK_EQ(scene::jumpTo(*x->m, prog, words), true);
    m68k::Registers was, r;
    auto compare = [&](Box& x, Box& y) {
        Blob p, q;
        if (!save(*x.m, p) || !save(*y.m, q)) return;
        CHECK_EQ(same(p, q), true);
        if (!same(p, q)) reportDiff(p, q);
        CHECK_EQ(x.m->cycles(), y.m->cycles());
    };
    // 端数のある長さで進めて、ブロックの途中でも止める
    auto go = [&](Box& x, Box& y) {
        for (int64_t n : {1, 7, 101, 3333, 50000, 12345}) {
            x.m->run(n);
            y.m->run(n);
            compare(x, y);
        }
    };
    // 前の段から、D1 (JSR $320000) と D2 (JSR $FE2000) が 1 回あたりいくつ増えたか
    auto steps = [&](Box& x, uint32_t d1, uint32_t d2) {
        x.m->getRegisters(was);
        x.m->run(50000);
        x.m->getRegisters(r);
        const uint32_t n = (r.d[2] - was.d[2]) / d2;
        CHECK_EQ(n > 100, true);
        const uint32_t m = (r.d[1] - was.d[1]) / d1;
        CHECK_EQ(m + 1 >= n && m <= n + 1, true);
    };
    auto both = [&](Box& x, Box& y, uint32_t d1, uint32_t d2) {
        go(x, y);
        steps(x, d1, d2);
        steps(y, d1, d2);
        compare(x, y);
    };
    both(a, b, 1, 1);
    for (Box* x : {&a, &b}) { // 実行しているコードを、チャネル 2 の DMA で書き換える
        x68k::Machine& m = *x->m;
        const uint32_t dma = 0xe84080;
        m.write16(dma + 0x04, 0x0811, sd);
        m.write16(dma + 0x0a, 2, sd);
        poke32(m, dma + 0x0c, 0x321000);
        poke32(m, dma + 0x14, 0x320000);
        m.write8(dma + 0x29, (uint8_t)sd, sd);
        m.write8(dma + 0x31, (uint8_t)sd, sd);
        m.write16(dma + 0x06, 0x0580, sd);
    }
    both(a, b, 4, 1);
    for (Box* x : {&a, &b}) CHECK_EQ(x->m->setIplRom(rom2.b, sizeof rom2.b), true); // 実行している ROM を差し替える
    both(a, b, 4, 2);
    // STOP で止まっている途中で保存し、ブロックのある機械とない機械の、それぞれへ読む。先の 2 つは別のコードを実行していた
    for (int i = 0; i < 2000 && !isStopped(*a.m); i++) a.m->run(37), b.m->run(37);
    CHECK_EQ(isStopped(*a.m), true);
    compare(a, b);
    static const uint16_t other[] = {0x5283, 0x5284, 0x4eb9, 0x0032, 0x0000, 0x60f4};
    Blob saved;
    if (!save(*a.m, saved)) return;
    for (Box* x : {&c, &d}) {
        CHECK_EQ(scene::jumpTo(*x->m, other, sizeof other / 2), true);
        x->m->run(50000);
        CHECK_EQ(x->m->setIplRom(rom2.b, sizeof rom2.b), true);
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*x->m, saved.data, saved.size, err), true);
    }
    both(c, d, 4, 2);
    both(a, b, 4, 2);
    compare(a, c);
    CHECK_EQ(peek32(*a.m, 0x310004) > 10, true); // タイマ D で起きている
}

// 68030 のブロックを、DMA が実行中のコードを書き換える場面で確かめる。命令キャッシュが入なら、消すまでは実機と同じく古い命令を実行し続け、
// 切なら、すぐ新しい命令になる。読み終えた命令を置くメモリの有無で、段ごとにステートの全バイトも比べる
void blocksDma030() {
    printf("68030 on the yac68k core: DMA over code, with the instruction cache on and off\n");
    static const uint16_t prog[] = {
        0x46fc, 0x2700,         //       MOVE #$2700,SR (割り込みの処理に、キャッシュの中の命令を追い出させない)
        0x4e7b, 0x6002,         // loop: MOVEC D6,CACR
        0x7a3f,                 //       MOVEQ #63,D5
        0x4eb9, 0x0032, 0x0040, // in:   JSR $320040 (命令キャッシュで、このプログラムと重ならない番地)
        0x5282,                 //       ADDQ.L #1,D2
        0x51cd, 0xfff6,         //       DBRA D5,in
        0x60ec,                 //       BRA.S loop
    };
    enum : uint32_t { OFF = 0, ON = 0x0001, CLEAR = 0x0009 }; // CACR: EI、CI
    static const uint16_t sub[2][2] = {{0x5281, 0x4e75}, {0x5881, 0x4e75}}; // ADDQ.L #1,D1 / ADDQ.L #4,D1 と RTS
    const uint32_t src[2] = {0x321000, 0x322000}, dst = 0x320040;
    static Rom rom;
    x68k::Config config;
    config.setCpu(68030);
    config.setCpu32Core(x68k::Config::Cpu32Core::YAC);
    x68k::Config none = config;
    none.yac030BlockKB = 0;
    Box a(config), b(none);
    CHECK_EQ(a.m->yacCpu32()->blockBytes() != 0 && b.m->yacCpu32()->blockBytes() == 0, true);
    for (Box* x : {&a, &b}) {
        x68k::Machine& m = *x->m;
        m.setIplRom(rom.b, sizeof rom.b);
        m.powerOn();
        x->frames(2);
        for (uint32_t i = 0; i < 2; i++) {
            scene::poke16(m, dst + 2 * i, sub[0][i]);
            for (int k = 0; k < 2; k++) scene::poke16(m, src[k] + 2 * i, sub[k][i]);
        }
        CHECK_EQ(scene::jumpTo(m, prog, sizeof prog / 2), true);
    }
    auto setCacr = [&](uint32_t v) {
        for (Box* x : {&a, &b}) {
            m68k::Registers r;
            x->m->getRegisters(r);
            r.d[6] = v;
            x->m->setRegisters(r);
        }
    };
    auto dma = [&](int k) {
        const int sd = m68k::FC_SUPER_DATA;
        const uint32_t ch = 0xe84080; // チャネル 2
        for (Box* x : {&a, &b}) {
            x68k::Machine& m = *x->m;
            m.write8(ch, 0xff, sd); // 前の転送の終わりを消す
            m.write16(ch + 0x04, 0x0811, sd);
            m.write16(ch + 0x0a, 2, sd);
            poke32(m, ch + 0x0c, src[k]);
            poke32(m, ch + 0x14, dst);
            m.write8(ch + 0x29, (uint8_t)sd, sd);
            m.write8(ch + 0x31, (uint8_t)sd, sd);
            m.write16(ch + 0x06, 0x0580, sd);
        }
    };
    // 端数のある長さで進めて比べたあと、サブルーチン 1 回で D1 が add だけ増えていること。メモリには memory の命令がある
    auto check = [&](uint32_t add, int memory) {
        for (int64_t n : {1, 7, 101, 3333, 50000, 12345}) {
            for (Box* x : {&a, &b}) x->m->run(n);
            Blob p, q;
            if (!save(*a.m, p) || !save(*b.m, q)) return;
            CHECK_EQ(same(p, q), true);
            if (!same(p, q)) reportDiff(p, q);
            CHECK_EQ(a.m->cycles(), b.m->cycles());
        }
        for (Box* x : {&a, &b}) {
            m68k::Registers was, r;
            x->m->getRegisters(was);
            x->m->run(50000);
            x->m->getRegisters(r);
            const uint32_t n = r.d[2] - was.d[2], got = r.d[1] - was.d[1];
            CHECK_EQ(n > 100, true);
            CHECK_EQ(got + add >= n * add && got <= (n + 1) * add, true); // 止めた所で、サブルーチンの前と後の 1 回分ずれる
            CHECK_EQ(peek32(*x->m, dst), (uint32_t)sub[memory][0] << 16 | sub[memory][1]);
            m68k::CpuState c;
            x->m->yacCpu32()->core().saveState(c);
            CHECK_EQ(c.cacr & 1, r.d[6] & 1); // D6 の値が CACR に入っている
        }
    };
    setCacr(CLEAR);
    check(1, 0);
    setCacr(ON);
    check(1, 0);
    dma(1);
    check(1, 1); // メモリは新しいが、キャッシュの古い命令のまま
    setCacr(CLEAR);
    check(4, 1);
    setCacr(ON);
    check(4, 1);
    dma(0);
    check(4, 0);
    setCacr(OFF);
    check(1, 0);
    dma(1);
    check(4, 1); // キャッシュを消さなくても新しい命令になる
    dma(0);
    check(1, 0);
}

// 68060 のステートは、同じコアどうしでだけ読める。もう一方のコアでは、理由を出して断り、Machine は変わらない
void crossCore060() {
    printf("68060: a state of the other core is rejected\n");
    x68k::Config config;
    config.setCpu(68060);
    for (bool yac : {false, true}) {
        gYac = yac;
        Env a(config, false, false);
        gYac = !yac;
        Env b(config, false, false);
        gYac = false;
        CHECK_EQ(a.box.m->yacCpu32() != nullptr, yac);
        CHECK_EQ(b.box.m->yacCpu32() != nullptr, !yac);
        Blob saved;
        if (!save(*a.box.m, saved)) return;
        const uint32_t before = b.box.checksum();
        Blob was, now; // ステートに入るもの (MMU、FPU、キャッシュ、ローカルメモリ、割り込みの保留など) が全部同じか
        if (!save(*b.box.m, was)) return;
        const char* err = nullptr;
        CHECK_EQ(x68k::loadState(*b.box.m, saved.data, saved.size, err), false);
        if (!save(*b.box.m, now)) return;
        CHECK_EQ(same(was, now), true);
        CHECK_EQ(err && strstr(err, yac ? "set cpu32_core=yac68k" : "set cpu32_core=prev") != nullptr, true);
        CHECK_EQ(b.box.checksum(), before);
    }
}

void yacCore() {
    printf("---- 68030 on the yac68k core\n");
    gYac = true;
    x68k::Config c030;
    c030.setCpu(68030);
    c030.highMemSize = 2u << 20;
    roundTrip("68030 (gfx scene, 2MB high memory)", c030);
    fpuPending();
    fpuOldState();
    loadStoppedCpu(68030);
    stopTimerWake(68030);
    mmu030();
    c030.highMemSize = 1u << 20;
    corrupted("corrupted state (68030)", c030, false, false,
              [](Env& e) { CHECK_EQ(scene::jumpTo(*e.box.m, scene::kCpuLoop, sizeof scene::kCpuLoop / 2), true); }, 68030);
    cpuTimeLimit();
    timeFraction(68030);
    dmaAndDataCache();
    blocks(68030);
    blocksDma030();
    printf("---- 68060 on the yac68k core\n");
    x68k::Config c060;
    c060.setCpu(68060);
    c060.localMemSize = 16u << 20;
    roundTrip("68060 (gfx scene, 16MB local memory)", c060);
    fpuPending060();
    loadStoppedCpu(68060);
    stopTimerWake(68060);
    mmu060();
    c060.localMemSize = 1u << 20;
    corrupted("corrupted state (68060, MMU enabled)", c060, false, false,
              [](Env& e) {
                  startMmu060(*e.box.m);
                  e.box.frames(2);
              },
              68060);
    timeFraction(68060);
    copyback060();
    copybackShortDma060();
    openLocal060();
    romPatch060();
    blocks(68060);
    gYac = false;
    crossCore060();
    crossCore();
    crossCoreFetch();
    stopTimerWake(68030, true);
}
#endif

int main(int argc, char** argv) {
    const char* romDir = nullptr;
    const char* disk = nullptr;
    const char* ipl = nullptr;
    int cpu = 68000;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-r")) romDir = argv[i + 1];
        else if (!strcmp(argv[i], "-0")) disk = argv[i + 1];
        else if (!strcmp(argv[i], "--ipl")) ipl = argv[i + 1];
        else if (!strcmp(argv[i], "--cpu")) cpu = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--core")) gYac = !strcmp(argv[i + 1], "yac68k");
    }
    if (disk) {
        char def[1100];
        if (!romDir) {
            const char* home = getenv("HOME");
#ifdef _WIN32
            if (!home) home = getenv("USERPROFILE"); // ホスト版と同じ
#endif
            snprintf(def, sizeof def, "%s/.cache/pix68k/rom", home ? home : ".");
            romDir = def;
        }
        return human68k(romDir, disk, ipl, cpu);
    }
    if (argc == 2 && !strcmp(argv[1], "--corrupted")) { // 壊れたステートの試験だけ (STATE_TEST_ROUNDS で回数を増やして回す)
        craftedStates();
        cpuTimeLimit();
        corruptedAll();
        return finish();
    }
#ifndef PIX68K_NO_CPU020
    if (argc == 2 && !strcmp(argv[1], "--yac68k")) { // yac68k の 68030 の試験だけ
        yacCore();
        return finish();
    }
#endif
    x68k::Config c68000;
    roundTrip("68000 (gfx scene)", c68000);
    x68k::Config c10;
    c10.setClockMHz(10);
    roundTrip("68000 10MHz", c10);
#ifndef PIX68K_NO_CPU020
    x68k::Config c030;
    c030.setCpu(68030);
    c030.highMemSize = 2u << 20;
    roundTrip("68030 (gfx scene, 2MB high memory)", c030);
    x68k::Config c060;
    c060.setCpu(68060);
    c060.localMemSize = 16u << 20;
    roundTrip("68060 (gfx scene, 16MB local memory)", c060);
    fpuPending();
    fpuPending060();
    fpuOldState();
    sizeKeepsTiming060();
    timingState060();
    loadStoppedCpu(68030);
    loadStoppedCpu(68060);
    stopTimerWake(68030);
    stopTimerWake(68060);
    mmu030();
    mmu030Atc();
    mmu030Atc(true);
    mmu030OldVersion();
    mmu060();
    yacCore();
#endif
    graphicClear();
    rejects();
    rejectsMore();
    testInternalScsiSetting();
    testVersion32Files();
    scsiBoard();
    sasiScript();
    sasiIrqAfterLoad();
    fdcScript();
    adpcmScript();
    midiScript();
    scsiScript();
    corruptedAll();
    craftedStates();
    cpuTimeLimit();
    soundCopy();
    opmBusyCopy();
    opmBusyState();
    opmBusyReplay();
    soundLinesAfterLoad();
    return finish();
}
