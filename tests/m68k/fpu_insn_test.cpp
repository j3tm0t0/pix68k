// FPU の命令の層 (m68k::Fpu) の試験 (#627)。68030 + 68882 と 68060 の内蔵 FPU で、命令を RAM に置いて 1 つずつ実行し、
// レジスタ、メモリ、例外のフレームを見る。
//
// 期待値は資料から決めたもの (各 CHECK の注釈に節を書く)。数の計算の細かい値は xfloat_test が受け持つので、ここでは
// 正確に表せる値 (小さな整数など) だけを使う。
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "m68k/cpu020.h"
#include "m68k/fpu.h"
#include "x68k/state.h"

namespace {

int g_fail = 0;
int g_count = 0;

#define CHECK(cond, ...)                                                                                           \
    do {                                                                                                           \
        g_count++;                                                                                                 \
        if (!(cond)) {                                                                                             \
            g_fail++;                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                           \
            printf(__VA_ARGS__);                                                                                   \
            printf("\n");                                                                                          \
        }                                                                                                          \
    } while (0)

struct RamBus : m68k::Bus {
    std::vector<uint8_t> mem;
    RamBus() : mem(1 << 20) {}
    uint8_t read8(uint32_t a, int) override { return mem[a & 0xfffff]; }
    uint16_t read16(uint32_t a, int) override { return (uint16_t)((mem[a & 0xfffff] << 8) | mem[(a + 1) & 0xfffff]); }
    void write8(uint32_t a, uint8_t v, int) override { mem[a & 0xfffff] = v; }
    void write16(uint32_t a, uint16_t v, int) override {
        mem[a & 0xfffff] = (uint8_t)(v >> 8);
        mem[(a + 1) & 0xfffff] = (uint8_t)v;
    }
};

const uint32_t ORG = 0x1000, HANDLERS = 0x4000, DATA = 0x6000, SSP = 0x8000;

// 例外のベクタ v の処理ルーチンのアドレス。
uint32_t handler(int v) { return HANDLERS + 16 * (uint32_t)v; }

struct Machine {
    RamBus bus;
    m68k::Cpu020 cpu;
    uint32_t pc = ORG;

    explicit Machine(m68k::CpuModel model) : cpu(&bus, model) {
        put32(0, SSP);
        put32(4, ORG);
        for (int v = 2; v < 256; v++) put32(4 * (uint32_t)v, handler(v));
        for (int pg = 0; pg < 16; pg++) {
            cpu.setFastPage(true, pg, &bus.mem[(size_t)pg << 16], &bus.mem[(size_t)pg << 16], false);
            cpu.setFastPage(false, pg, &bus.mem[(size_t)pg << 16], &bus.mem[(size_t)pg << 16], false);
        }
        cpu.flushTlb();
        cpu.reset();
        cpu.fpuEnabled030_ = true;
        cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_OFF);
    }
    m68k::Fpu& fpu() { return *cpu.fpu(); }
    void put16(uint32_t a, uint16_t v) {
        bus.mem[a] = (uint8_t)(v >> 8);
        bus.mem[a + 1] = (uint8_t)v;
    }
    void put32(uint32_t a, uint32_t v) {
        put16(a, (uint16_t)(v >> 16));
        put16(a + 2, (uint16_t)v);
    }
    uint16_t get16(uint32_t a) const { return (uint16_t)(bus.mem[a] << 8 | bus.mem[a + 1]); }
    uint32_t get32(uint32_t a) const { return (uint32_t)get16(a) << 16 | get16(a + 2); }
    // 命令の語を置く。置いた場所を返す。
    uint32_t w(uint16_t v) {
        const uint32_t at = pc;
        put16(pc, v);
        pc += 2;
        return at;
    }
    void l(uint32_t v) {
        w((uint16_t)(v >> 16));
        w((uint16_t)v);
    }
    m68k::Registers regs() const {
        m68k::Registers r;
        cpu.getRegisters(r);
        return r;
    }
    uint32_t curPc() const { return regs().pc; }
    uint32_t sp() const { // A7 (Registers の a[] は A0〜A6)
        const m68k::Registers r = regs();
        return (r.sr & 0x2000) ? r.ssp : r.usp;
    }
    void step(int n = 1) {
        for (int i = 0; i < n; i++) cpu.step();
    }
    // 命令を置いて実行する (置いた命令の数だけ step する)。
    void exec(int n) { step(n); }
};

// よく使う命令
void fmoveLImm(Machine& m, int n, uint32_t v) { // FMOVE.L #v,FPn
    m.w(0xf23c), m.w((uint16_t)(0x4000 | n << 7)), m.l(v);
}
void fmoveSImm(Machine& m, int n, uint32_t bits) { // FMOVE.S #v,FPn
    m.w(0xf23c), m.w((uint16_t)(0x4400 | n << 7)), m.l(bits);
}
void fmoveToD(Machine& m, int n, int d) { // FMOVE.L FPn,Dd
    m.w((uint16_t)(0xf200 | d)), m.w((uint16_t)(0x6000 | n << 7));
}
void fpcrImm(Machine& m, uint32_t v) { // FMOVE.L #v,FPCR
    m.w(0xf23c), m.w(0x9000), m.l(v);
}
uint32_t fnop(Machine& m) { // FNOP (881UM 4.5: FBF.W 0)
    const uint32_t at = m.w(0xf280);
    m.w(0x0000);
    return at;
}
void fregOp(Machine& m, int src, int dst, int opmode) { // F<op>.X FPsrc,FPdst
    m.w(0xf200), m.w((uint16_t)(src << 10 | dst << 7 | opmode));
}

const uint32_t ONE_S = 0x3f800000u; // 1.0 の単精度

bool isInt(const m68k::fp::X& x, int v) {
    // 小さな正の整数 v の拡張精度 (881UM 3.2)。
    if (v == 0) return x.se == 0 && x.m == 0;
    int e = 63 - __builtin_clzll((uint64_t)v);
    return x.se == 0x3fff + e && x.m == (uint64_t)v << (63 - e);
}

// ---------------------------------------------------------------- 68882

void testBasic882() {
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 3);
    m.w(0xf23c), m.w(0x4022), m.l(4); // FADD.L #4,FP0
    fmoveToD(m, 0, 0);
    m.exec(3);
    CHECK(m.regs().d[0] == 7, "FADD: d0 %u", m.regs().d[0]);
    CHECK(isInt(m.fpu().fp_[0], 7), "FADD: fp0");
    // 881UM 2.3.1: 正の数は条件コード 0。
    CHECK((m.fpu().fpsr_ & 0x0f000000u) == 0, "cc %08x", m.fpu().fpsr_);
}

void testMovemLayout() {
    // 881UM 4.7.1.6: -(An) は FP7 から FP0 の順に送り、FP0 がいちばん下のアドレス。(An)+ は FP0 から。
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 1);
    fmoveLImm(m, 1, 2);
    m.w(0xf227), m.w(0xe003); // FMOVEM.X FP0/FP1,-(A7)
    m.exec(3);
    const uint32_t sp = m.sp();
    CHECK(sp == SSP - 24, "movem sp %08x", sp);
    CHECK(m.get32(sp) == 0x3fff0000u && m.get32(sp + 4) == 0x80000000u, "FP0 at bottom %08x %08x", m.get32(sp),
          m.get32(sp + 4));
    CHECK(m.get32(sp + 12) == 0x40000000u, "FP1 above %08x", m.get32(sp + 12));
    fmoveLImm(m, 0, 5);
    fmoveLImm(m, 1, 6);
    m.w(0xf21f), m.w(0xd0c0); // FMOVEM.X (A7)+,FP0/FP1
    m.exec(3);
    CHECK(isInt(m.fpu().fp_[0], 1) && isInt(m.fpu().fp_[1], 2), "movem back");
    CHECK(m.sp() == SSP, "movem sp back %08x", m.sp());
}

void testControlRegs() {
    // 881UM 4.5 の FMOVEM (制御レジスタ): FPCR、FPSR、FPIAR の順に、小さいアドレスから。
    Machine m(m68k::CpuModel::M68030);
    fpcrImm(m, 0x00000010);                       // RZ
    m.w(0xf23c), m.w(0x8800), m.l(0x08000000u); // FMOVE.L #,FPSR (Z)
    m.w(0xf23c), m.w(0x8400), m.l(0x12345678u); // FMOVE.L #,FPIAR
    m.w(0xf227), m.w(0xbc00);                   // FMOVEM.L FPCR/FPSR/FPIAR,-(A7)
    m.exec(4);
    const uint32_t sp = m.sp();
    CHECK(sp == SSP - 12, "sp %08x", sp);
    CHECK(m.get32(sp) == 0x10 && m.get32(sp + 4) == 0x08000000u && m.get32(sp + 8) == 0x12345678u,
          "order %08x %08x %08x", m.get32(sp), m.get32(sp + 4), m.get32(sp + 8));
    // 881UM 2.4: FMOVE の制御レジスタと FMOVEM は FPIAR を変えない。
    CHECK(m.fpu().fpiar_ == 0x12345678u, "fpiar %08x", m.fpu().fpiar_);
}

void testFpiar() {
    // 881UM 2.4 と表 4-13 の注 1: 68882 は、BSUN のほかの例外が許可されているときだけ FPIAR を入れる。
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 1);
    m.exec(1);
    CHECK(m.fpu().fpiar_ == 0, "fpiar without enables %08x", m.fpu().fpiar_);
    fpcrImm(m, m68k::fp::EXC_INEX2);
    const uint32_t at = m.pc;
    fmoveLImm(m, 0, 1);
    m.exec(2);
    CHECK(m.fpu().fpiar_ == at, "fpiar %08x want %08x", m.fpu().fpiar_, at);
}

void testBranches() {
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 0);
    m.w(0xf200), m.w(0x003a); // FTST FP0 -> Z
    // FBEQ.W は変位の語からの距離 (PRM 5 章の FBcc)。
    const uint32_t br = m.w(0xf281);
    m.w(0x0010);
    m.exec(3);
    CHECK(m.curPc() == br + 2 + 0x10, "fbeq taken pc %08x", m.curPc());
    m.pc = br + 2 + 0x10;
    const uint32_t br2 = m.w(0xf28e); // FBNE.W
    m.w(0x0040);
    m.exec(1);
    CHECK(m.curPc() == br2 + 4, "fbne not taken pc %08x", m.curPc());
    // FScc.B D0 (881UM 表 4-19)
    m.w(0xf240), m.w(0x0001); // FSEQ D0
    m.w(0xf241), m.w(0x000e); // FSNE D1
    m.exec(2);
    CHECK((m.regs().d[0] & 0xff) == 0xff && (m.regs().d[1] & 0xff) == 0, "fscc %08x %08x", m.regs().d[0],
          m.regs().d[1]);
    // FDBF D2 (881UM 表 4-19 の注 2): 偽なので D2.W を減らし、-1 でなければ分岐。
    m.w(0x7402);              // MOVEQ #2,D2
    const uint32_t loop = m.pc;
    m.w(0xf24a), m.w(0x0000); // FDBF D2,loop
    m.w((uint16_t)(loop - (m.pc)));
    m.exec(1);
    m.exec(1);
    CHECK(m.curPc() == loop && (m.regs().d[2] & 0xffff) == 1, "fdbf 1: pc %08x d2 %08x", m.curPc(), m.regs().d[2]);
    m.exec(2);
    CHECK(m.curPc() == loop + 6 && (m.regs().d[2] & 0xffff) == 0xffff, "fdbf end: pc %08x d2 %08x", m.curPc(),
          m.regs().d[2]);
}

void testTrapcc() {
    // 881UM 6.2.1、PRM 5 章の FTRAPcc: ベクタ 7、format $2、PC は次の命令、+$08 は FTRAPcc のアドレス。
    Machine m(m68k::CpuModel::M68030);
    const uint32_t at = m.w(0xf27a);
    m.w(0x000f), m.w(0x1234); // FTRAPT.W #$1234
    m.exec(1);
    CHECK(m.curPc() == handler(7), "ftrap pc %08x", m.curPc());
    const uint32_t sp = m.sp();
    CHECK(m.get32(sp + 2) == at + 6 && (m.get16(sp + 6) >> 12) == 2 && m.get32(sp + 8) == at, "ftrap frame");
}

void testBsun() {
    // 881UM 6.1.1: NAN が立っていて IEEE nonaware の条件なら BSUN。許可されていれば命令の前の例外 (format $0、PC は
    // 条件の命令)。EXC の BSUN と AEXC の IOP が立つ。
    Machine m(m68k::CpuModel::M68030);
    fmoveSImm(m, 0, 0x7fc00000u); // NaN
    fpcrImm(m, m68k::fp::EXC_BSUN);
    m.exec(2);
    const uint32_t at = m.w(0xf292); // FBGT.W
    m.w(0x0010);
    m.exec(1);
    CHECK(m.curPc() == handler(48), "bsun pc %08x", m.curPc());
    const uint32_t sp = m.sp();
    CHECK(m.get32(sp + 2) == at && m.get16(sp + 6) == 48 * 4, "bsun frame %08x %04x", m.get32(sp + 2), m.get16(sp + 6));
    CHECK((m.fpu().fpsr_ & 0x8080) == 0x8080, "bsun fpsr %08x", m.fpu().fpsr_);
    // IEEE aware の条件 (OGT) は BSUN にならず、偽。
    Machine m2(m68k::CpuModel::M68030);
    fmoveSImm(m2, 0, 0x7fc00000u);
    fpcrImm(m2, m68k::fp::EXC_BSUN);
    const uint32_t br = m2.w(0xf282); // FBOGT.W
    m2.w(0x0010);
    m2.exec(3);
    CHECK(m2.curPc() == br + 4, "fbogt pc %08x want %08x", m2.curPc(), br + 4);
}

void testPending882() {
    // 881UM 6.1.6 (DZ を許可): FPn は変えず、次の FPU の命令の前の例外。68882 は保留を消さない (6.4.2.2)。
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 1);
    fmoveLImm(m, 1, 0);
    fpcrImm(m, m68k::fp::EXC_DZ);
    const uint32_t div = m.pc;
    fregOp(m, 1, 0, 0x20); // FDIV.X FP1,FP0
    m.exec(4);
    CHECK(isInt(m.fpu().fp_[0], 1), "dz: fp0 unchanged");
    CHECK(m.fpu().excPending_, "dz: pending");
    CHECK((m.fpu().fpsr_ & 0xff00) == m68k::fp::EXC_DZ && (m.fpu().fpsr_ & 0x10), "dz fpsr %08x", m.fpu().fpsr_);
    CHECK(m.fpu().fpiar_ == div, "dz fpiar %08x", m.fpu().fpiar_);
    // FMOVEM と FMOVE の制御レジスタは保留を知らせない (881UM 6.4.2.2)。
    m.w(0xf200), m.w(0xa800); // FMOVE.L FPSR,D0
    m.exec(1);
    CHECK(m.curPc() == m.pc, "fmove fpsr does not trap");
    const uint32_t nop = fnop(m);
    m.exec(1);
    CHECK(m.curPc() == handler(50), "dz reported at fnop: pc %08x", m.curPc());
    uint32_t sp = m.sp();
    CHECK(m.get32(sp + 2) == nop && m.get16(sp + 6) == 50 * 4, "pre-instruction frame %08x %04x", m.get32(sp + 2),
          m.get16(sp + 6));
    // 処理ルーチン: FSAVE -(A7)。IDLE のフレーム ($1F38)、BIU の bit27 が 0 (保留)。例外のオペランドはソース (0)。
    m.pc = handler(50);
    m.w(0xf327); // FSAVE -(A7)
    m.exec(1);
    sp = m.sp();
    CHECK(m.get32(sp) == 0x1f380000u, "idle frame %08x", m.get32(sp));
    CHECK(!(m.get32(sp + 0x38) & (1u << 27)), "biu pending %08x", m.get32(sp + 0x38));
    CHECK(m.get32(sp + 0x28) == 0 && m.get32(sp + 0x2c) == 0, "eop");
    CHECK(!m.fpu().excPending_, "fsave clears pending");
    // 881UM 図 5-6: BIU の bit27 を立てて FRESTORE すれば、保留はない。
    m.put32(sp + 0x38, m.get32(sp + 0x38) | (1u << 27));
    m.w(0xf35f); // FRESTORE (A7)+
    m.exec(1);
    CHECK(!m.fpu().excPending_ && m.sp() == sp + 0x3c, "frestore idle");
    fnop(m);
    m.exec(1);
    CHECK(m.curPc() == m.pc, "no exception after frestore");
}

void testMoveOutTrap882() {
    // 881UM 6.1.3: B への変換のあふれは OPERR。メモリに書いてから命令の途中の例外 (030UM 図 10-43、format $9)。
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 1000);
    fpcrImm(m, m68k::fp::EXC_OPERR);
    m.w(0x41f9), m.l(DATA); // LEA DATA,A0
    m.exec(3);
    const uint32_t at = m.w(0xf210);
    m.w(0x7800); // FMOVE.B FP0,(A0)
    m.exec(1);
    CHECK(m.bus.mem[DATA] == 0x7f, "clamped byte %02x", m.bus.mem[DATA]);
    CHECK(m.curPc() == handler(52), "operr pc %08x", m.curPc());
    const uint32_t sp = m.sp();
    CHECK((m.get16(sp + 6) >> 12) == 9 && m.get32(sp + 2) == at + 4 && m.get32(sp + 8) == at,
          "mid frame %04x %08x %08x", m.get16(sp + 6), m.get32(sp + 2), m.get32(sp + 8));
}

void testNullFrame() {
    // 881UM 6.4.2.1: リセットのあと FPU の命令を実行していなければ NULL のフレーム (4 バイト)。
    Machine m(m68k::CpuModel::M68030);
    m.w(0xf327); // FSAVE -(A7)
    m.exec(1);
    CHECK(m.sp() == SSP - 4 && m.get32(SSP - 4) == 0, "null frame");
    fnop(m);
    m.w(0xf327);
    m.exec(2);
    CHECK(m.sp() == SSP - 4 - 60, "idle frame size %08x", m.sp());
    // FRESTORE の NULL はリセット (FPCR、FPSR、FPIAR が 0、レジスタは NaN)。
    fpcrImm(m, 0x30);
    m.w(0x2f3c), m.l(0); // MOVE.L #0,-(A7)
    m.w(0xf35f);         // FRESTORE (A7)+
    m.exec(3);
    CHECK(m.fpu().fpcr_ == 0 && m68k::fp::isNan(m.fpu().fp_[0]), "null restore resets");
    // 形の合わないフレームはフォーマットエラー (881UM 6.2.8、ベクタ 14、PC は FRESTORE)。
    m.w(0x2f3c), m.l(0x12340000u);
    const uint32_t at = m.pc;
    m.w(0xf35f);
    m.exec(2);
    CHECK(m.curPc() == handler(14), "format error pc %08x", m.curPc());
    CHECK(m.get32(m.sp() + 2) == at, "format error frame pc");
}

void testIllegal882() {
    // 881UM 4.7 表 4-11: opclass 001 は定義されていない -> F ライン (ベクタ 11)。
    Machine m(m68k::CpuModel::M68030);
    m.w(0xf200), m.w(0x2000);
    m.exec(1);
    CHECK(m.curPc() == handler(11), "opclass 001 pc %08x", m.curPc());
    // 表 4-15: FMOVE.L FP0,A0 は使えない実効アドレス -> F ライン (881UM 6.2.2)。
    Machine m2(m68k::CpuModel::M68030);
    m2.w(0xf208), m2.w(0x6000);
    m2.exec(1);
    CHECK(m2.curPc() == handler(11), "fmove to An pc %08x", m2.curPc());
    // opmode $40 以上は F ライン (表 4-13 の注 2)。
    Machine m3(m68k::CpuModel::M68030);
    fregOp(m3, 0, 0, 0x40);
    m3.exec(1);
    CHECK(m3.curPc() == handler(11), "opmode 40 pc %08x", m3.curPc());
    // FSAVE はユーザーモードで特権違反 (881UM 6.2.7)。
    Machine m4(m68k::CpuModel::M68030);
    m4.w(0x46fc), m4.w(0x0000); // MOVE #0,SR
    m4.w(0xf327);
    m4.exec(2);
    CHECK(m4.curPc() == handler(8), "fsave user pc %08x", m4.curPc());
    // 68882 をつないでいなければ F ライン (030UM 10.5.2.2)。
    Machine m5(m68k::CpuModel::M68030);
    m5.cpu.fpuEnabled030_ = false;
    fnop(m5);
    m5.exec(1);
    CHECK(m5.curPc() == handler(11), "no fpu pc %08x", m5.curPc());
}

// ---------------------------------------------------------------- 68060

void testUnimplemented060() {
    // 060UM 6.5.1: FSIN は未実装。ベクタ 11、format $2、PC は次の命令。FPIAR は FSIN。
    Machine m(m68k::CpuModel::M68060);
    fmoveLImm(m, 0, 1);
    m.exec(1);
    const uint32_t at = m.pc;
    fregOp(m, 0, 1, 0x0e); // FSIN.X FP0,FP1
    m.exec(1);
    CHECK(m.curPc() == handler(11), "fsin pc %08x", m.curPc());
    const uint32_t sp = m.sp();
    CHECK((m.get16(sp + 6) >> 12) == 2 && m.get32(sp + 2) == at + 4, "fsin frame %04x %08x", m.get16(sp + 6),
          m.get32(sp + 2));
    CHECK(m.fpu().fpiar_ == at, "fsin fpiar %08x", m.fpu().fpiar_);
    // 060SP の代わりをする設定なら実行する。sin(0) = 0。
    Machine m2(m68k::CpuModel::M68060);
    m2.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
    fmoveLImm(m2, 0, 0);
    fregOp(m2, 0, 1, 0x0e);
    m2.exec(2);
    CHECK(m2.curPc() == m2.pc && isInt(m2.fpu().fp_[1], 0), "fsin assisted");
}

void testUnimplementedEa060() {
    // 060UM 6.5.3: FMOVE.X #imm はベクタ 60、format $0、PC は命令。
    Machine m(m68k::CpuModel::M68060);
    const uint32_t at = m.w(0xf23c);
    m.w(0x4800), m.l(0x3fff0000u), m.l(0x80000000u), m.l(0);
    m.exec(1);
    CHECK(m.curPc() == handler(60), "imm X pc %08x", m.curPc());
    CHECK(m.get32(m.sp() + 2) == at, "imm X frame pc");
}

void testUnsupported060() {
    // 060UM 6.5.2: 非正規化数のソースはベクタ 55、format $0、PC は次の命令 (8.2.4)。
    Machine m(m68k::CpuModel::M68060);
    const uint32_t at = m.pc;
    fmoveSImm(m, 0, 0x00000001u); // 単精度の最小の非正規化数
    m.exec(1);
    CHECK(m.curPc() == handler(55), "denorm pc %08x", m.curPc());
    CHECK(m.get32(m.sp() + 2) == at + 8, "denorm frame pc %08x", m.get32(m.sp() + 2));
    CHECK(m.fpu().excp060_ == 0x87, "excp unsupported %02x", m.fpu().excp060_);
}

void testOverflow060() {
    // 060UM 6.6.4: OVFL は許可していなくても例外。FPn は変えず、次の FPU の命令の前の例外 (format $0)。
    Machine m(m68k::CpuModel::M68060);
    fmoveSImm(m, 0, 0x7149f2cau); // 1e30 ぐらい
    fpcrImm(m, 0x40);              // 単精度に丸める
    fregOp(m, 0, 0, 0x23);         // FMUL FP0,FP0 (単精度ではあふれる)
    m.exec(3);
    const uint16_t se = m.fpu().fp_[0].se;
    CHECK(se != 0x7fff, "ovfl: fp0 unchanged %04x", se);
    CHECK(m.fpu().excp060_ == 0x85, "ovfl excp %02x", m.fpu().excp060_);
    const uint32_t nop = fnop(m);
    m.exec(1);
    CHECK(m.curPc() == handler(53) && m.get32(m.sp() + 2) == nop, "ovfl reported pc %08x", m.curPc());
    // FSAVE (060UM 6.7): EXCP のフレーム。$E0 | 種類 5。FSAVE のあとは例外にならない。
    m.pc = handler(53);
    m.w(0xf327);
    fnop(m);
    m.exec(2);
    const uint32_t sp = m.sp() + 0; // FNOP のあと
    CHECK((m.get32(sp) & 0xffff) == 0xe005, "excp frame %08x", m.get32(sp));
    CHECK(m.fpu().excp060_ == 0 && m.curPc() == m.pc, "after fsave");
    // 060SP の代わりをする設定なら、許可していない OVFL は 68882 と同じ (無限大を書き、例外なし)。
    Machine m2(m68k::CpuModel::M68060);
    m2.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
    fmoveSImm(m2, 0, 0x7149f2cau);
    fpcrImm(m2, 0x40);
    fregOp(m2, 0, 0, 0x23);
    m2.exec(3);
    CHECK(m2.fpu().fp_[0].se == 0x7fff && m2.fpu().excp060_ == 0, "assisted ovfl %04x", m2.fpu().fp_[0].se);
}

void testFrames060() {
    // 060UM 6.7: NULL は 3 ロングの 0。IDLE は $60。FRESTORE の $E0 は EXCP の状態にする。
    Machine m(m68k::CpuModel::M68060);
    m.w(0xf327);
    m.exec(1);
    CHECK(m.sp() == SSP - 12 && m.get32(SSP - 12) == 0, "060 null frame");
    fnop(m);
    m.w(0xf327);
    m.exec(2);
    CHECK((m.get32(SSP - 24) & 0xff00) == 0x6000, "060 idle frame %08x", m.get32(SSP - 24));
    // EXCP (OPERR = 4) のフレームを置いて FRESTORE。
    const uint32_t f = DATA;
    m.put32(f, 0x3fff0000u | 0xe004), m.put32(f + 4, 0x80000000u), m.put32(f + 8, 0);
    m.w(0xf378), m.w((uint16_t)f); // FRESTORE (xxx).W
    m.exec(1);
    CHECK(m.fpu().excp060_ == 0x84, "frestore excp %02x", m.fpu().excp060_);
    fnop(m);
    m.exec(1);
    CHECK(m.curPc() == handler(52), "restored operr reported %08x", m.curPc());
}

void testDisabled060() {
    // 060UM 8.2.4: PCR の DFP が 1 ならベクタ 11、format $4。+$08 は実効アドレス、+$0C は FPU の命令。An は変えない。
    Machine m(m68k::CpuModel::M68060);
    m.w(0x7002);              // MOVEQ #2,D0
    m.w(0x4e7b), m.w(0x0808); // MOVEC D0,PCR
    m.w(0x41f9), m.l(DATA);   // LEA DATA,A0
    m.exec(3);
    const uint32_t at = m.w(0xf218);
    m.w(0x4000); // FMOVE.L (A0)+,FP0
    m.exec(1);
    CHECK(m.curPc() == handler(11), "dfp pc %08x", m.curPc());
    const uint32_t sp = m.sp();
    CHECK((m.get16(sp + 6) >> 12) == 4 && m.get32(sp + 2) == at + 4, "dfp frame %04x %08x", m.get16(sp + 6),
          m.get32(sp + 2));
    CHECK(m.get32(sp + 8) == DATA && m.get32(sp + 12) == at, "dfp ea %08x pc %08x", m.get32(sp + 8), m.get32(sp + 12));
    CHECK(m.regs().a[0] == DATA, "dfp An unchanged %08x", m.regs().a[0]);
}


// ---------------------------------------------------------------- ステート

// FPU の状態を保存し、新しい機械に読み込み、もう一度保存して同じバイト列になるかを見る。そのあと両方で同じ命令を
// 実行して、結果が同じかを見る。
size_t saveFpu(Machine& m, uint8_t* buf, size_t cap) {
    x68k::StateIO s(x68k::StateIO::SAVE, buf, cap);
    m.fpu().state(s);
    return s.ok() ? s.pos() : 0;
}

bool loadFpu(Machine& m, uint8_t* buf, size_t n) {
    x68k::StateIO c(x68k::StateIO::CHECK, buf, n);
    m.fpu().state(c);
    if (!c.ok()) return false;
    x68k::StateIO s(x68k::StateIO::LOAD, buf, n);
    m.fpu().state(s);
    return s.ok();
}

void roundTrip(const char* name, Machine& a, m68k::CpuModel model) {
    static uint8_t b1[4096], b2[4096];
    const size_t n1 = saveFpu(a, b1, sizeof b1);
    Machine b(model);
    const bool ok = n1 && loadFpu(b, b1, n1);
    const size_t n2 = saveFpu(b, b2, sizeof b2);
    CHECK(ok && n1 == n2 && memcmp(b1, b2, n1) == 0, "%s: state round trip (%zu, %zu)", name, n1, n2);
    // 次の FPU の命令 (FNOP) で、同じ例外になるか (行き先と、積んだ PC が FNOP を指すか)。
    a.pc = a.curPc();
    const uint32_t na = fnop(a);
    b.pc = b.curPc();
    const uint32_t nb = fnop(b);
    a.exec(1);
    b.exec(1);
    const bool ta = a.curPc() != a.pc, tb = b.curPc() != b.pc;
    CHECK(ta == tb && (!ta || (a.curPc() == b.curPc() && a.get32(a.sp() + 2) == na && b.get32(b.sp() + 2) == nb)),
          "%s: next FP instruction %08x vs %08x", name, a.curPc(), b.curPc());
}

void testState() {
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 1);
    fmoveLImm(m, 1, 0);
    fpcrImm(m, m68k::fp::EXC_DZ);
    fregOp(m, 1, 0, 0x20); // FDIV: DZ の保留
    m.exec(4);
    CHECK(m.fpu().excPending_, "state: 68882 pending");
    roundTrip("68882 pending", m, m68k::CpuModel::M68030);
    Machine n(m68k::CpuModel::M68030);
    roundTrip("68882 null", n, m68k::CpuModel::M68030);
    Machine q(m68k::CpuModel::M68060);
    fmoveSImm(q, 0, 0x7149f2cau);
    fpcrImm(q, 0x40);
    fregOp(q, 0, 0, 0x23); // FMUL: OVFL (EXCP)
    q.exec(3);
    CHECK(q.fpu().excp060_ == 0x85, "state: 68060 excp");
    roundTrip("68060 excp", q, m68k::CpuModel::M68060);
}

// ---------------------------------------------------------------- 時間

// FPn どうしの演算 opmode を 200 回実行したサイクル数の合計。FP0 = 3、FP1 = 2 (正規化数どうし)。CPU の側の時間
// (命令の読み込みなど) はどの演算でも同じなので、演算どうしの差は FPU の表の差になる。
long cyclesOf(m68k::CpuModel model, int opmode) {
    Machine m(model);
    fmoveLImm(m, 0, 3);
    fmoveLImm(m, 1, 2);
    m.exec(2);
    long sum = 0;
    for (int i = 0; i < 200; i++) {
        m.pc = m.curPc();
        fregOp(m, 1, 2, 0x00); // FMOVE FP1,FP2 (毎回同じ入力にする)
        fregOp(m, 0, 2, opmode);
        m.cpu.step();
        sum += m.cpu.step();
    }
    return sum;
}

void testCycles() {
    // 881UM 表 8-3 の FPn の列 (Total): FADD 56、FMUL 76、FDIV 108、FSQRT 110。比 (FDIV-FADD) / (FMUL-FADD) = 52 / 20。
    {
        const long add = cyclesOf(m68k::CpuModel::M68030, 0x22), mul = cyclesOf(m68k::CpuModel::M68030, 0x23),
                   div = cyclesOf(m68k::CpuModel::M68030, 0x20), sq = cyclesOf(m68k::CpuModel::M68030, 0x04);
        CHECK(mul > add && (div - add) * 20 >= (mul - add) * 51 && (div - add) * 20 <= (mul - add) * 53,
              "68882 fadd %ld fmul %ld fdiv %ld", add, mul, div);
        CHECK((sq - add) * 52 >= (div - add) * 53 && (sq - add) * 52 <= (div - add) * 55, "68882 fsqrt %ld", sq);
    }
    // 060UM 表 10-25 の FPn の列: FADD 3、FMUL 3、FDIV 37、FSQRT 68。
    {
        const long add = cyclesOf(m68k::CpuModel::M68060, 0x22), mul = cyclesOf(m68k::CpuModel::M68060, 0x23),
                   div = cyclesOf(m68k::CpuModel::M68060, 0x20), sq = cyclesOf(m68k::CpuModel::M68060, 0x04);
        CHECK(add == mul, "68060 fadd %ld fmul %ld", add, mul);
        CHECK(div > add && (sq - add) * 34 >= (div - add) * 64 && (sq - add) * 34 <= (div - add) * 66,
              "68060 fdiv %ld fsqrt %ld", div, sq);
    }
}

void testPackedInsn() {
    // 881UM 4.5 の FMOVE: FMOVE.P FP0,(A0){#3} は有効数字 3 桁。12345 -> +1.23E+4 (INEX2)。
    Machine m(m68k::CpuModel::M68030);
    fmoveLImm(m, 0, 12345);
    m.w(0x41f9), m.l(DATA); // LEA DATA,A0
    m.w(0xf210), m.w(0x6c03); // FMOVE.P FP0,(A0){#3}
    m.exec(3);
    CHECK(m.get32(DATA) == 0x00040001u && m.get32(DATA + 4) == 0x23000000u && m.get32(DATA + 8) == 0,
          "fmove.p out %08x %08x %08x", m.get32(DATA), m.get32(DATA + 4), m.get32(DATA + 8));
    CHECK(m.fpu().fpsr_ & m68k::fp::EXC_INEX2, "fmove.p inex2 %08x", m.fpu().fpsr_);
    // 読み込み: +1.23E+4 = 12300 (正確)。
    m.w(0xf210), m.w(0x4c80); // FMOVE.P (A0),FP1
    fmoveToD(m, 1, 1);
    m.exec(2);
    CHECK(m.regs().d[1] == 12300 && !(m.fpu().fpsr_ & m68k::fp::EXC_INEX1), "fmove.p in %u", m.regs().d[1]);
    // 動的な k (D2 = -1): 小数点の右に 1 桁 -> 12345.0 は +1.23450E+4。
    m.w(0x7400 | 0xff);       // MOVEQ #-1,D2
    m.w(0xf210), m.w(0x7c20); // FMOVE.P FP0,(A0){D2}
    m.exec(2);
    CHECK(m.get32(DATA) == 0x00040001u && m.get32(DATA + 4) == 0x23450000u, "fmove.p dynamic k %08x %08x",
          m.get32(DATA), m.get32(DATA + 4));
    // 68060 (060UM 6.5.2): パック 10 進はベクタ 55、format $2。
    Machine q(m68k::CpuModel::M68060);
    q.w(0x41f9), q.l(DATA);
    q.exec(1);
    const uint32_t at = q.w(0xf210);
    q.w(0x4c00); // FMOVE.P (A0),FP0
    q.exec(1);
    CHECK(q.curPc() == handler(55) && (q.get16(q.sp() + 6) >> 12) == 2 && q.get32(q.sp() + 2) == at + 4,
          "060 packed pc %08x", q.curPc());
}

// 68060 で 060SP がないときの format $2 / $3 の実効アドレスと An (M68060 Software Package の動作。main の判断で
// 資料に数える。spec627 の 12/23 の知らせ)。
uint32_t frameEa(Machine& m) { return m.get32(m.sp() + 8); }
int frameFormat(Machine& m) { return m.get16(m.sp() + 6) >> 12; }

void test060Frames() {
    const uint32_t A = DATA + 0x100;
    {
        // FMOVE.X FP0,-(A0) で FP0 が非正規化数: 55、format $3、A0 は変えない、実効アドレスは A0 - 4。書かない。
        Machine m(m68k::CpuModel::M68060);
        m.put32(DATA, 0), m.put32(DATA + 4, 1), m.put32(DATA + 8, 0); // 非正規化数
        m.w(0x41f9), m.l(DATA);   // LEA DATA,A0
        m.w(0xf210), m.w(0xd080); // FMOVEM.X (A0),FP0 (FMOVE では unsupported になるので)
        m.w(0x41f9), m.l(A);      // LEA A,A0
        m.exec(3);
        m.put32(A - 12, 0x11111111u);
        m.w(0xf220), m.w(0x6800); // FMOVE.X FP0,-(A0)
        m.exec(1);
        CHECK(m.curPc() == handler(55) && frameFormat(m) == 3, "fmove.x out denorm: pc %08x", m.curPc());
        CHECK(m.regs().a[0] == A && frameEa(m) == A - 4, "fmove.x out -(An): a0 %08x ea %08x", m.regs().a[0],
              frameEa(m));
        CHECK(m.get32(A - 12) == 0x11111111u, "fmove.x out not written");
    }
    {
        // FMOVE.P FP0,(A0)+ : パック 10 進は向きによらず format $2 (060UM 6.5.2)。A0 は変えない、実効アドレスは A0。
        Machine m(m68k::CpuModel::M68060);
        fmoveLImm(m, 0, 5);
        m.w(0x41f9), m.l(A);
        m.w(0xf218), m.w(0x6c03); // FMOVE.P FP0,(A0)+{#3}
        m.exec(3);
        CHECK(m.curPc() == handler(55) && frameFormat(m) == 2, "fmove.p out: pc %08x fmt %d", m.curPc(),
              frameFormat(m));
        CHECK(m.regs().a[0] == A && frameEa(m) == A, "fmove.p out (An)+: a0 %08x ea %08x", m.regs().a[0], frameEa(m));
    }
    {
        // FMOVE.B FP0,(A0)+ で OPERR を許可: 書かずに format $3、A0 は進める、実効アドレスは本当の書き先。
        Machine m(m68k::CpuModel::M68060);
        fmoveLImm(m, 0, 1000);
        fpcrImm(m, m68k::fp::EXC_OPERR);
        m.w(0x41f9), m.l(A);
        m.exec(3);
        m.bus.mem[A] = 0x55;
        m.w(0xf218), m.w(0x7800); // FMOVE.B FP0,(A0)+
        m.exec(1);
        CHECK(m.curPc() == handler(52) && frameFormat(m) == 3, "fmove.b operr: pc %08x", m.curPc());
        CHECK(m.regs().a[0] == A + 1 && frameEa(m) == A && m.bus.mem[A] == 0x55, "fmove.b operr: a0 %08x ea %08x mem %02x",
              m.regs().a[0], frameEa(m), m.bus.mem[A]);
    }
    {
        // FSIN.X -(A0),FP0: 実装していない命令、format $2、A0 は変えない、実効アドレスは A0 - 4。
        Machine m(m68k::CpuModel::M68060);
        m.w(0x41f9), m.l(A);
        m.exec(1);
        m.w(0xf220), m.w(0x480e); // FSIN.X -(A0),FP0
        m.exec(1);
        CHECK(m.curPc() == handler(11) && frameFormat(m) == 2, "fsin.x -(An): pc %08x", m.curPc());
        CHECK(m.regs().a[0] == A && frameEa(m) == A - 4, "fsin.x -(An): a0 %08x ea %08x", m.regs().a[0], frameEa(m));
    }
    {
        // FSIN.W -(A0),FP0: ほかの大きさは本当の番地 (A - 2。X の規則の A - 4 と区別できる大きさにする)。
        Machine m(m68k::CpuModel::M68060);
        m.w(0x41f9), m.l(A);
        m.exec(1);
        m.w(0xf220), m.w(0x500e);
        m.exec(1);
        CHECK(m.regs().a[0] == A && frameEa(m) == A - 2, "fsin.w -(An): a0 %08x ea %08x", m.regs().a[0], frameEa(m));
    }
    {
        // FSINH.P (A0),FP0: ソースがパック 10 進なら、実装していない命令でもベクタ 55、format $2 (決めごと)。
        Machine m(m68k::CpuModel::M68060);
        m.w(0x41f9), m.l(A);
        m.exec(1);
        m.w(0xf210), m.w(0x4c02);
        m.exec(1);
        CHECK(m.curPc() == handler(55) && frameFormat(m) == 2 && frameEa(m) == A, "fsinh.p: pc %08x", m.curPc());
    }
    {
        // 68060 の重複した opmode ($05) は F ライン (format $0、PC は命令)。68030 は FSQRT と同じ。
        Machine m(m68k::CpuModel::M68060);
        const uint32_t at = m.pc;
        fregOp(m, 0, 0, 0x05);
        m.exec(1);
        CHECK(m.curPc() == handler(11) && frameFormat(m) == 0 && m.get32(m.sp() + 2) == at, "060 opmode 05: pc %08x",
              m.curPc());
        // 060SP の代わりに実行する設定でも F ライン (060FPSP は F ラインの未定義の命令を OS に渡す)。
        Machine r(m68k::CpuModel::M68060);
        r.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
        const uint32_t at2 = r.pc;
        fregOp(r, 0, 0, 0x3d);
        r.exec(1);
        CHECK(r.curPc() == handler(11) && frameFormat(r) == 0 && r.get32(r.sp() + 2) == at2, "060a opmode 3d: pc %08x",
              r.curPc());
        // FMOVECR で実効アドレスの欄が 0 でないものも F ライン。
        Machine f(m68k::CpuModel::M68060);
        const uint32_t at3 = f.w(0xf201);
        f.w(0x5c00);
        f.exec(1);
        CHECK(f.curPc() == handler(11) && frameFormat(f) == 0 && f.get32(f.sp() + 2) == at3, "060 fmovecr ea!=0: pc %08x",
              f.curPc());
        Machine q(m68k::CpuModel::M68030);
        fmoveLImm(q, 0, 4);
        fregOp(q, 0, 1, 0x05);
        q.exec(2);
        CHECK(isInt(q.fpu().fp_[1], 2), "030 opmode 05 = fsqrt");
    }
}

void testReviewFixes() {
    // 060UM 6.3: 指数 0 で J = 1 は正規化数なので、68060 でも unsupported にならない。
    {
        Machine m(m68k::CpuModel::M68060);
        m.put32(DATA, 0), m.put32(DATA + 4, 0x80000000u), m.put32(DATA + 8, 0);
        m.w(0x41f9), m.l(DATA);
        m.w(0xf210), m.w(0x4800); // FMOVE.X (A0),FP0
        m.exec(2);
        CHECK(m.curPc() == m.pc && m.fpu().fp_[0].se == 0 && m.fpu().fp_[0].m == 0x8000000000000000ull,
              "060 exp0 j1: pc %08x", m.curPc());
    }
    // FMOVE.B の OPERR (68882): FSAVE のフレームの例外のオペランドは拡張精度のソース (060UM 6.6.3.2 と同じ形)。
    {
        Machine m(m68k::CpuModel::M68030);
        fmoveLImm(m, 0, 1000);
        fpcrImm(m, m68k::fp::EXC_OPERR);
        m.w(0x41f9), m.l(DATA);
        m.w(0xf210), m.w(0x7800); // FMOVE.B FP0,(A0)
        m.exec(4);
        CHECK(m.curPc() == handler(52), "operr pc %08x", m.curPc());
        m.pc = handler(52);
        m.w(0xf327); // FSAVE -(A7)
        m.exec(1);
        const uint32_t sp = m.sp();
        CHECK(m.get32(sp + 0x28) == 0x40080000u && m.get32(sp + 0x2c) == 0xfa000000u, "eop %08x %08x",
              m.get32(sp + 0x28), m.get32(sp + 0x2c));
    }
    // 060UM 6.7: 060SP なしで最初の FPU 命令が実装していない命令 (FSIN) なら、FSAVE は NULL のまま。
    {
        Machine m(m68k::CpuModel::M68060);
        fregOp(m, 0, 1, 0x0e);
        m.exec(1);
        m.pc = handler(11);
        m.w(0xf327);
        m.exec(1);
        CHECK(m.get32(m.sp()) == 0, "060 still null %08x", m.get32(m.sp()));
    }
    // 060UM 6.7: 最初の FPU 命令が unsupported data type (単精度の非正規化数) なら EXCP の状態に入るので、FSAVE は
    // NULL ではなく $E0 のフレーム。V2-V0 はベクタ 55 の 7 (060UM 図 6-11)。
    {
        Machine m(m68k::CpuModel::M68060);
        fmoveSImm(m, 0, 0x00000001u);
        m.exec(1);
        CHECK(m.curPc() == handler(55), "060 denorm first: pc %08x", m.curPc());
        m.pc = handler(55);
        m.w(0xf327);
        m.exec(1);
        CHECK((m.get32(m.sp()) & 0xffff) == 0xe007, "060 denorm first: frame %08x", m.get32(m.sp()));
    }
    // 881UM 6.1.1: BSUN を許可していれば FScc は命令の前の例外で、(An)+ を進めず、メモリに書かない。
    {
        Machine m(m68k::CpuModel::M68030);
        fmoveSImm(m, 0, 0x7fc00000u); // NaN
        fpcrImm(m, m68k::fp::EXC_BSUN);
        m.w(0x41f9), m.l(DATA);
        m.exec(3);
        m.bus.mem[DATA] = 0x55;
        m.w(0xf258), m.w(0x0012); // FSGT (A0)+
        m.exec(1);
        CHECK(m.curPc() == handler(48) && m.regs().a[0] == DATA && m.bus.mem[DATA] == 0x55,
              "fscc bsun: pc %08x a0 %08x mem %02x", m.curPc(), m.regs().a[0], m.bus.mem[DATA]);
    }
}

} // namespace

// ベクタ vector の処理ルーチンの最初の FSAVE で得る、例外のオペランド (68060。060UM 図 6-11)
m68k::fp::X savedOperand(Machine& m, int vector) {
    m.pc = handler(vector);
    m.w(0xf327); // FSAVE -(A7)
    m.exec(1);
    const uint32_t sp = m.sp();
    return {(uint16_t)(m.get32(sp) >> 16), (uint64_t)m.get32(sp + 4) << 32 | m.get32(sp + 8)};
}

// SNAN の例外のオペランドは、静かな NaN に直す前のソースを拡張精度にしたもの (881UM 6.1.2、060UM 6.6.2.2、6.7、
// C.3.2.3.2)。メモリや即値から読んでも、レジスタから読んだときと同じになる。2 つのオペランドの命令で FPn だけが SNaN でも、
// 入るのはソース。例外を許可しなければ、結果は静かな NaN で、フレームに関係しない。
void testSnanOperand() {
    using namespace m68k::fp;
    struct In {
        const char* name;
        int fmt; // -1 は FP1 から
        uint32_t w[3];
        X raw;
    };
    const In ins[] = {
        {"reg", -1, {0, 0, 0}, {0x7fff, 0x8000000000000001ull}},
        {"x", 2, {0x7fff0000u, 0x80000000u, 1}, {0x7fff, 0x8000000000000001ull}},
        {"-x j0", 2, {0xffff0000u, 0x12345678u, 0x9abcdef0u}, {0xffff, 0x123456789abcdef0ull}},
        {"s", 1, {0x7f800001u, 0, 0}, {0x7fff, 0x8000010000000000ull}},
        {"-s", 1, {0xffa00000u, 0, 0}, {0xffff, 0xa000000000000000ull}},
        {"d", 5, {0x7ff00000u, 1, 0}, {0x7fff, 0x8000000000000800ull}},
        {"p", 3, {0x7fff0000u, 0x80000000u, 0x1234u}, {0x7fff, 0x8000000000001234ull}},
        {"p j", 3, {0x7fff0000u, 0x80000000u, 0}, {0x7fff, 0xc000000000000000ull}}, // 決めごと (docs/fpu.md)
        {"one, fpn snan", 1, {ONE_S, 0, 0}, {0x3fff, 1ull << 63}},
    };
    const int ops[] = {0x00, 0x01, 0x04, 0x18, 0x1a, 0x20, 0x22, 0x23, 0x28, 0x38, 0x3a, 0x40, 0x66, 0x0e, 0x30, 0x25};
    const X dstNum = {0x4000, 0xc000000000000000ull}, dstSnan = {0x7fff, 0x9000000000000000ull};
    for (int is060 = 0; is060 < 2; is060++)
        for (const In& in : ins)
            for (int op : ops)
                for (int enable = 0; enable < 2; enable++) {
                    const bool sgl = op >= 0x40, unimpl = op == 0x0e || op == 0x30 || op == 0x25;
                    if (is060 ? unimpl || in.fmt == 3 : sgl) continue; // 68882 にない命令と、68060 が実装していないもの
                    const bool dstOnly = in.raw.se == 0x3fff;
                    const bool dyadic = op == 0x20 || op == 0x22 || op == 0x23 || op == 0x28 || op == 0x38 || op == 0x66 || op == 0x25;
                    if (dstOnly && !dyadic) continue;
                    Machine m(is060 ? m68k::CpuModel::M68060 : m68k::CpuModel::M68030);
                    fpcrImm(m, enable ? (uint32_t)EXC_SNAN : 0u);
                    m.w(0x41f9), m.l(DATA);
                    m.exec(2);
                    const X before = dstOnly ? dstSnan : dstNum;
                    m.fpu().fp_[2] = before;
                    m.fpu().fp_[1] = in.raw;
                    for (int i = 0; i < 3; i++) m.put32(DATA + 4 * (uint32_t)i, in.w[i]);
                    if (in.fmt < 0) fregOp(m, 1, 2, op);
                    else m.w(0xf210), m.w((uint16_t)(0x4000 | in.fmt << 10 | 2 << 7 | op)); // F<op> (A0),FP2
                    m.exec(1);
                    const X r = m.fpu().fp_[2];
                    const uint32_t fpsr = m.fpu().fpsr_;
                    CHECK((fpsr & 0xffff) == (EXC_SNAN | 0x80), "snan %s 060 %d op %02x fpsr %08x", in.name, is060, op, fpsr);
                    X want = dstOnly ? dstSnan : in.raw;
                    want.m |= 1ull << 62;
                    if (enable || op == 0x38 || op == 0x3a) want = before; // FCMP と FTST は書かない
                    CHECK(r.se == want.se && r.m == want.m, "snan %s 060 %d op %02x enable %d -> %04x:%016llx", in.name, is060,
                          op, enable, r.se, (unsigned long long)r.m);
                    if (!enable)
                        CHECK((fpsr >> 24) == (uint32_t)(1 | (!dstOnly && in.raw.se >> 15 ? 8 : 0)), "snan %s op %02x cc %08x",
                              in.name, op, fpsr);
                    fnop(m);
                    m.exec(1);
                    CHECK((m.curPc() == handler(54)) == (enable != 0), "snan %s op %02x pc %08x", in.name, op, m.curPc());
                    if (!enable) continue;
                    X x;
                    if (is060) {
                        x = savedOperand(m, 54);
                    } else {
                        m.pc = handler(54);
                        m.w(0xf327); // FSAVE -(A7)
                        m.exec(1);
                        const uint32_t sp = m.sp();
                        x = {(uint16_t)(m.get32(sp + 0x28) >> 16), (uint64_t)m.get32(sp + 0x2c) << 32 | m.get32(sp + 0x30)};
                    }
                    CHECK(x.se == in.raw.se && x.m == in.raw.m, "snan %s 060 %d op %02x operand %04x:%016llx", in.name, is060,
                          op, x.se, (unsigned long long)x.m);
                }
}

// 060UM 6.6.7.2、C.3.2.3.1、C.3.2.3.3: 許可した INEX。68060 は FPn に書かずに例外にし、060SP が既定の結果を計算して書く
// (レジスタ間の演算も同じ。根拠は boot_060turbo_inex.sh)。フレームには拡張精度にしたソースが入る。
void testInexact060() {
    using namespace m68k::fp;
    enum Source { REG, MEM, DN, IMM };
    const uint32_t THREE_S = 0x40400000u;
    const X three = {0x4000, 0xc000000000000000ull}, one = {0x3fff, 1ull << 63};
    for (int assist = 0; assist < 2; assist++)
        for (int source = REG; source <= IMM; source++)
            for (uint32_t enable : {0u, (uint32_t)EXC_INEX2, (uint32_t)EXC_INEX1}) {
                Machine m(m68k::CpuModel::M68060);
                if (assist) m.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
                fmoveSImm(m, 0, ONE_S);
                fmoveSImm(m, 1, THREE_S);
                m.w(0x41f9), m.l(DATA);    // LEA DATA,A0
                m.w(0x243c), m.l(THREE_S); // MOVE.L #3.0,D2
                fpcrImm(m, enable);
                m.put32(DATA, THREE_S);
                const uint32_t at = m.pc;
                if (source == REG) fregOp(m, 1, 0, 0x20);                       // FDIV.X FP1,FP0
                else if (source == MEM) m.w(0xf210), m.w(0x4420);               // FDIV.S (A0),FP0
                else if (source == DN) m.w(0xf202), m.w(0x4420);                // FDIV.S D2,FP0
                else m.w(0xf23c), m.w(0x4420), m.l(THREE_S);                    // FDIV.S #3.0,FP0
                m.exec(6);
                const bool trap = enable == EXC_INEX2;
                const bool kept = trap && !assist;
                const X r = m.fpu().fp_[0];
                CHECK(kept ? r.se == one.se && r.m == one.m : r.se == 0x3ffd && r.m == 0xaaaaaaaaaaaaaaabull,
                      "060 inex assist %d source %d enable %04x -> %04x:%016llx", assist, source, enable, r.se,
                      (unsigned long long)r.m);
                CHECK((m.fpu().fpsr_ & 0xff00) == EXC_INEX2 && (m.fpu().fpsr_ & 8), "060 inex fpsr %08x", m.fpu().fpsr_);
                CHECK(m.fpu().fpiar_ == at, "060 inex fpiar %08x", m.fpu().fpiar_);
                CHECK((m.fpu().excp060_ != 0) == trap, "060 inex excp %02x", m.fpu().excp060_);
                fnop(m);
                m.exec(1);
                CHECK((m.curPc() == handler(49)) == trap, "060 inex vector pc %08x", m.curPc());
                if (trap && !assist) {
                    const X x = savedOperand(m, 49);
                    CHECK(x.se == three.se && x.m == three.m, "060 inex operand source %d %04x:%016llx", source, x.se,
                          (unsigned long long)x.m);
                }
            }
    // OVFL と UNFL は、060SP がなければ許可によらず先に知らせ、FPn は変えない。060SP の代わりをするなら結果を書き、
    // INEX だけを許可していれば INEX にする (6.6.4、6.6.5、C.3.2.3.1)。
    for (int assist = 0; assist < 2; assist++)
        for (int source = REG; source <= MEM; source++)
            for (int under = 0; under < 2; under++) {
                Machine m(m68k::CpuModel::M68060);
                if (assist) m.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
                m.w(0x41f9), m.l(DATA);
                fpcrImm(m, EXC_INEX2 | PREC_S << 6);
                m.exec(2);
                const X a = {(uint16_t)(under ? 0x3fff - 100 : 0x3fff + 100), 0xffffff0000000000ull};
                m.fpu().fp_[0] = m.fpu().fp_[1] = a;
                m.put32(DATA, (uint32_t)(under ? 27 : 227) << 23 | 0x7fffff);
                if (source == REG) fregOp(m, 1, 0, 0x23); // FMUL.X FP1,FP0
                else m.w(0xf210), m.w(0x4423);            // FMUL.S (A0),FP0
                m.exec(1);
                const X r = m.fpu().fp_[0];
                CHECK((r.se == a.se && r.m == a.m) == !assist, "060 inex+%s assist %d source %d -> %04x:%016llx",
                      under ? "unfl" : "ovfl", assist, source, r.se, (unsigned long long)r.m);
                fnop(m);
                m.exec(1);
                CHECK(m.curPc() == handler(assist ? 49 : under ? 51 : 53), "060 inex+%s assist %d vector pc %08x",
                      under ? "unfl" : "ovfl", assist, m.curPc());
            }
    // ベクタを見て代わりをするか決める設定 (ASSIST_ROM) で、49 と 53 の一方だけが 060SP を指すとき。INEX だけなら 49 を、
    // OVFL があれば 53 を見る (先に起きる OVFL の処理が結果を書く)。
    for (int vector : {49, 53})
        for (int over = 0; over < 2; over++) {
            Machine m(m68k::CpuModel::M68060);
            m.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ROM);
            m.put32((uint32_t)vector * 4, (uint32_t)vector << 24 | 0xfe0000u);
            m.w(0x41f9), m.l(DATA);
            fpcrImm(m, EXC_INEX2 | PREC_S << 6);
            m.exec(2);
            const X a = over ? X{0x3fff + 100, 0xffffff0000000000ull} : one;
            m.fpu().fp_[0] = a;
            m.put32(DATA, over ? 227u << 23 | 0x7fffff : THREE_S);
            m.w(0xf210), m.w(over ? 0x4423 : 0x4420); // FMUL.S / FDIV.S (A0),FP0
            m.exec(1);
            const X r = m.fpu().fp_[0];
            CHECK((r.se != a.se || r.m != a.m) == (vector == (over ? 53 : 49)),
                  "060 inex rom vector %d over %d -> %04x:%016llx", vector, over, r.se, (unsigned long long)r.m);
        }
    // FMOVE OUT (opclass 3) も書かずに例外にし、フレームにソースを入れる
    {
        Machine m(m68k::CpuModel::M68060);
        m.w(0x41f9), m.l(DATA);
        fpcrImm(m, EXC_INEX2);
        m.exec(2);
        const X v = {0x3ffd, 0xaaaaaaaaaaaaaaabull};
        m.fpu().fp_[0] = v;
        m.w(0xf210), m.w(0x6400); // FMOVE.S FP0,(A0)
        m.exec(1);
        CHECK(m.curPc() == handler(49) && m.get32(DATA) == 0, "060 inex out pc %08x mem %08x", m.curPc(), m.get32(DATA));
        const X x = savedOperand(m, 49);
        CHECK(x.se == v.se && x.m == v.m, "060 inex out operand %04x:%016llx", x.se, (unsigned long long)x.m);
    }
}

// パック 10 進の書き出しで k が 17 を超えたら OPERR。ただし、値が 0 なら立たない (X68030 Compact の MC68882 の実測、
// 2026-12-25)。
void testPackedK() {
    for (int k : {17, 18, -18}) { // 負は、値 0 で k = 18
        const bool zero = k < 0;
        k = zero ? -k : k;
        const bool operr = k > 17 && !zero;
        Machine m(m68k::CpuModel::M68030);
        fmoveLImm(m, 0, zero ? 0 : 5);
        m.w(0x41f9), m.l(DATA);
        fpcrImm(m, m68k::fp::EXC_OPERR);
        m.w(0xf210), m.w((uint16_t)(0x6c00 | k)); // FMOVE.P FP0,(A0){#k}
        const uint32_t next = m.pc;
        m.exec(4);
        CHECK((m.fpu().fpsr_ & 0xff80) == (operr ? m68k::fp::EXC_OPERR | 0x80 : 0u), "fmove.p %d {#%d} fpsr %08x", zero ? 0 : 5, k,
              m.fpu().fpsr_);
        CHECK(m.curPc() == (operr ? handler(52) : next), "fmove.p %d {#%d} pc %08x", zero ? 0 : 5, k, m.curPc());
    }
}

// 68882 の FMOVECR の、資料にないオフセット (X68030 Compact の MC68882 の実測、2026-12-25)。値は xfloat_test で全部見る。
// $40 以上は F ライン例外で、FPn を変えない。68060 (060SP の代わり) は変わらず、本当の値を丸めたものと 0。
void testMovecr882() {
    for (int off : {0x03, 0x3f, 0x40, 0x7f}) {
        Machine m(m68k::CpuModel::M68030);
        fmoveSImm(m, 0, ONE_S);
        const uint32_t at = m.w(0xf200);
        m.w((uint16_t)(0x5c00 | off));
        m.exec(2);
        if (off >= 0x40) {
            CHECK(m.curPc() == handler(11) && frameFormat(m) == 0 && m.get32(m.sp() + 2) == at, "fmovecr %02x pc %08x", off,
                  m.curPc());
            CHECK(m.fpu().fp_[0].se == 0x3fff, "fmovecr %02x fp0 %04x", off, m.fpu().fp_[0].se);
        } else {
            CHECK(m.curPc() == m.pc && m.fpu().fp_[0].se == (off == 3 ? 0x2000 : 0x7525), "fmovecr %02x -> %04x", off,
                  m.fpu().fp_[0].se);
        }
    }
    Machine q(m68k::CpuModel::M68060);
    q.cpu.setUnimplementedAssist(m68k::Cpu020::ASSIST_ALWAYS);
    q.w(0xf200), q.w(0x5c0b); // FMOVECR #$0B,FP0 (log10(2))
    q.w(0xf200), q.w(0x5c83); // FMOVECR #$03,FP1
    q.exec(2);
    CHECK(q.fpu().fp_[0].m == 0x9a209a84fbcff799ull && q.fpu().fp_[1].m == 0, "060 fmovecr %016llx",
          (unsigned long long)q.fpu().fp_[0].m);
}

int main() {
    testBasic882();
    testMovemLayout();
    testControlRegs();
    testFpiar();
    testBranches();
    testTrapcc();
    testBsun();
    testPending882();
    testMoveOutTrap882();
    testNullFrame();
    testIllegal882();
    testUnimplemented060();
    testUnimplementedEa060();
    testUnsupported060();
    testOverflow060();
    testFrames060();
    testDisabled060();
    testState();
    testCycles();
    testPackedInsn();
    test060Frames();
    testReviewFixes();
    testSnanOperand();
    testInexact060();
    testPackedK();
    testMovecr882();
    printf("%d checks, %d failed\n", g_count, g_fail);
    return g_fail ? 1 : 0;
}
