// 68030 の MMU のテスト。期待する値は MC68030UM の 9 章と M68000PRM から決めた (ほかのエミュレータの出力は使っていない)
#include "cpu020_env.h"
#include "m68k/fpu.h"
#include "test_check.h"
using namespace cpu020test;
namespace {
// 4KiB pages, 10-bit A, 10-bit B; no ignored bits. The root and A table
// hold short descriptors. Logical 00403000 => physical 00053000.
void setup(Env& e) {
    e.cpu.tc030_ = 0x80c0aa00;
    e.cpu.crp030_ = (uint64_t(0x7fff0002) << 32) | 0x30000;
    e.bus.w32(0x30004, 0x34002);
    e.bus.w32(0x3400c, 0x53001);
    e.cpu.updateMmu();
    e.cpu.flushTlb();
    // Host/exception supervisor accesses can use TT, leaving user FC1/2 translated.
    e.cpu.tt030_[0] = 0x00ff8153; // base FC5, ignore FC0/1 => all supervisor FCs
}
void translation(bool fast) {
    Env e(fast); setup(e);
    e.bus.w32(0x53000, 0x12345678);
    CHECK_EQ(e.cpu.slowRead32(0x403000, 1), 0x12345678u);
    CHECK_EQ(e.bus.r32(0x30004), 0x3400au); // table U
    CHECK_EQ(e.bus.r32(0x3400c), 0x53009u); // page U, no M
    e.cpu.slowWrite32(0x403000, 0x89abcdef, 1);
    CHECK_EQ(e.bus.r32(0x53000), 0x89abcdefu);
    CHECK_EQ(e.bus.r32(0x3400c), 0x53019u); // M on first write
    // ATC retains mapping until selective flush; independent program FC2.
    e.bus.w32(0x3400c, 0x54019);
    e.bus.w32(0x54000, 0x76543210);
    CHECK_EQ(e.cpu.slowRead32(0x403000, 1), 0x89abcdefu);
    CHECK_EQ(e.cpu.slowRead32(0x403000, 2), 0x76543210u);
    e.cpu.flush030(1, 7, true, 0x403000);
    CHECK_EQ(e.cpu.slowRead32(0x403000, 1), 0x76543210u);
}
void pages() {
    for (int ps = 8; ps <= 15; ps++) {
        Env e(true);
        e.cpu.tc030_ = 0x80000000 | (uint32_t(ps) << 20) | (uint32_t(32 - ps - 15) << 16) | 0xf000;
        e.cpu.crp030_ = (uint64_t(0x7fff0002) << 32) | 0x30000;
        const uint32_t a = (3u << ps) | 0x42;
        e.bus.w32(0x3000c, 0x80001);
        e.cpu.updateMmu(); e.cpu.flushTlb();
        e.bus.mem[0x80042] = 0xab;
        CHECK_EQ(e.cpu.slowRead8(a, 1), 0xabu);
        CHECK_EQ(e.cpu.find030(a, 1)->ps, ps);
    }
    // Two 256-byte pages in one host 4KiB page, including a crossing long.
    Env e(true);
    e.cpu.tc030_ = 0x8089f000; // PS8 IS9 TI15
    e.cpu.crp030_ = (uint64_t(0x7fff0002) << 32) | 0x30000;
    e.bus.w32(0x30000, 0x80001); e.bus.w32(0x30004, 0x90001);
    e.cpu.updateMmu(); e.cpu.flushTlb();
    e.bus.w16(0x800fe, 0x1234); e.bus.w16(0x90000, 0x5678);
    CHECK_EQ(e.cpu.slowRead32(0xfe, 1), 0x12345678u);
    e.cpu.slowWrite32(0xfe, 0xabcdef01, 1);
    CHECK_EQ(e.bus.r16(0x800fe), 0xabcdu); CHECK_EQ(e.bus.r16(0x90000), 0xef01u);
}
void descriptors() {
    Env e(false); setup(e);
    // Long A descriptor protects table from user access. S resides in bit 8.
    e.cpu.crp030_ = (uint64_t(0x7fff0003) << 32) | 0x30000;
    e.bus.w32(0x30008, 0x7fff0102); e.bus.w32(0x3000c, 0x34000);
    auto r = e.cpu.walk030(0x403000, 1, false, 7, false);
    CHECK_EQ(r.status & 0x2000, 0x2000u);
    CHECK_EQ(e.bus.r32(0x30008), 0x7fff0102u); // PTEST no U/M side effects
    r = e.cpu.walk030(0x403000, 5, false, 7, false);
    CHECK_EQ(r.status & 0x2000, 0u);
    // Root limit failure.
    e.cpu.crp030_ = (uint64_t(0x00000003) << 32) | 0x30000;
    r = e.cpu.walk030(0x403000, 1, false, 7, false);
    CHECK_EQ(r.status & 0x4400, 0x4400u);
    setup(e);
    // Early termination adds unused logical bits, rather than ORing them.
    e.bus.w32(0x30004, 0x100001);
    r = e.cpu.walk030(0x403042, 1, false, 7, false);
    CHECK_EQ(r.physical, 0x103042u);
    // Bottom-level pointer refers to a single short page descriptor.
    e.bus.w32(0x30004, 0x34002); e.bus.w32(0x3400c, 0x38002); e.bus.w32(0x38000, 0x53001);
    r = e.cpu.walk030(0x403042, 1, true, 7, true);
    CHECK_EQ(r.physical, 0x53042u); CHECK_EQ(e.bus.r32(0x38000), 0x53019u);
    CHECK_EQ(e.bus.r32(0x3400c), 0x38002u); // indirect unused history bits
    // Table bus error is reported as B+I, not a nested exception.
    e.bus.w32(0x30004, 0xc00002);
    r = e.cpu.walk030(0x403000, 1, false, 7, false);
    CHECK_EQ(r.status & 0x8400, 0x8400u);
}
void ttAndFc() {
    Env e(false); setup(e);
    e.cpu.tt030_[1] = 0x12008210; // high byte 12;read only; FC1 exact
    CHECK_EQ(e.cpu.transparent030(0x12345678, 1, false), true);
    CHECK_EQ(e.cpu.transparent030(0x12345678, 1, true), false);
    CHECK_EQ(e.cpu.transparent030(0x12345678, 2, false), false);
    CHECK_EQ(e.cpu.transparent030(0x13345678, 1, false), false);
    e.cpu.op_ = 0x4ad0; // TAS(An): RMW does not match unmasked TT
    CHECK_EQ(e.cpu.transparent030(0x12345678, 1, false, true), false);
    e.cpu.tt030_[1] |= 0x100;
    CHECK_EQ(e.cpu.transparent030(0x12345678, 1, true), true);
    // FCL indexes FC1 and FC2 before logical indexes, with full 3-bit tags.
    setup(e); e.cpu.tc030_ |= 0x01000000;
    e.cpu.crp030_ = (uint64_t(0x00000002) << 32) | 0x38000; // root limit ignored with FCL
    e.bus.w32(0x38004, 0x30002); e.bus.w32(0x38008, 0x3c002);
    e.bus.w32(0x3c004, 0x40002); e.bus.w32(0x4000c, 0x54001);
    CHECK_EQ(e.cpu.walk030(0x403000, 1, false, 7, false).physical, 0x53000u);
    CHECK_EQ(e.cpu.walk030(0x403000, 2, false, 7, false).physical, 0x54000u);
}
// UM 9.2.2/9.7: SRE selects SRP only for FC2=1; RESET clears
// enable bits, retaining translations in the architectural ATC.
void rootSelectionAndReset() {
    Env e(true); setup(e);
    e.cpu.tc030_ |= 0x02000000;
    e.cpu.srp030_ = (uint64_t(0x7fff0002) << 32) | 0x38000;
    e.bus.w32(0x38004, 0x3c002); e.bus.w32(0x3c00c, 0x54001);
    CHECK_EQ(e.cpu.walk030(0x403000, 1, false, 7, false).physical, 0x53000u);
    CHECK_EQ(e.cpu.walk030(0x403000, 5, false, 7, false).physical, 0x54000u);
    CHECK_EQ(e.cpu.translate030(0x403000, 7, false, false), 0x403000u); // CPU space bypass
    e.cpu.load030(0x403000, 1, false);
    const uint32_t oldTc = e.cpu.tc030_, oldTt = e.cpu.tt030_[0];
    e.cpu.reset();
    CHECK_EQ(e.cpu.tc030_, oldTc & 0x7fffffffu);
    CHECK_EQ(e.cpu.tt030_[0], oldTt & ~0x8000u);
    CHECK_EQ(e.cpu.find030(0x403000, 1) != nullptr, true);
    CHECK_EQ(e.cpu.translate030(0x403000, 1, false, false), 0x403000u);
}
// PRM6-64: failing to fetch any part of a descriptor must return the
// previous COMPLETE descriptor address, not the address whose fetch failed.
struct PartialDescriptorBus : TestBus {
    uint32_t failAt = 0xffffffffu;
    uint16_t read16(uint32_t a, int fc) override {
        if (a == failAt) cpu->busError(a, false, fc);
        return TestBus::read16(a, fc);
    }
};
void ptestFaultAddress() {
    PartialDescriptorBus b;
    Cpu020 c(&b, m68k::CpuModel::M68030); b.cpu = &c;
    b.w32(0, 0x9000); b.w32(4, 0x1000); c.reset();
    c.tc030_ = 0x80c0aa00; c.tt030_[0] = 0x00ff8153;
    c.updateMmu();
    auto run = [&] {
        b.put(0x1000, {0xf010, 0x9f31}); // PTESTR#1,(A0),#7,A1
        c.a_[0] = 0x403000; c.a_[1] = 0xdeadbeef; c.pc_ = 0x1000;
        c.step(); CHECK_EQ(c.mmusr030_ & 0x8400, 0x8400u);
    };
    // First descriptor's second longword faults: no complete memory descriptor.
    c.crp030_ = (uint64_t(0x7fff0003) << 32) | 0x30000;
    b.w32(0x30008, 0x7fff0002); b.w32(0x3000c, 0x34000);
    b.failAt = 0x3000c; run(); CHECK_EQ(c.a_[1], 0u);
    // A complete short A descriptor precedes a long B descriptor that fails late.
    c.crp030_ = (uint64_t(0x7fff0002) << 32) | 0x30000;
    b.w32(0x30004, 0x34003); b.w32(0x34018, 1); b.w32(0x3401c, 0x53000);
    b.failAt = 0x3401c; run(); CHECK_EQ(c.a_[1], 0x30004u);
    // A descriptor's first word can fail too, retaining the same previous A.
    b.failAt = 0x34018; run(); CHECK_EQ(c.a_[1], 0x30004u);
}
void rootPageLimitAndFdGeometry() {
    Env e(false); setup(e);
    e.cpu.tc030_ |= 0x01000000; // FCL cannot suppress a root-DT1 logical limit.
    e.cpu.crp030_ = (uint64_t(0x00010001) << 32) | 0x80000;
    CHECK_EQ(e.cpu.walk030(0x400000, 1, false, 7, false).status & 0x4400, 0u);
    CHECK_EQ(e.cpu.walk030(0x800000, 1, false, 7, false).status & 0x4400, 0x4400u);
    e.cpu.crp030_ = (uint64_t(0x80010001) << 32) | 0x80000;
    CHECK_EQ(e.cpu.walk030(0, 1, false, 7, false).status & 0x4400, 0x4400u);
    CHECK_EQ(e.cpu.walk030(0x400000, 1, false, 7, false).status & 0x4400, 0u);
    // PFA stores descriptor A31..A8 independently of access offset/TC.PS.
    for (uint32_t page : {0x53001u, 0x53601u}) {
        setup(e); e.cpu.flush030(); e.bus.w32(0x3400c, page);
        e.cpu.load030(0x403a42, 1, false);
        CHECK_EQ(e.cpu.find030(0x403a42, 1)->physical, page & ~255u);
        e.cpu.a_[0] = 0x50000; e.bus.w32(0x50000, 0x8084aa00); // PS8 IS4 A10 B10
        e.bus.put(0x1000, {0xf010, 0x4100}); e.cpu.pc_ = 0x1000; e.cpu.step(); // PMOVEFD
        CHECK_EQ(e.cpu.tc030_, 0x8084aa00u);
        CHECK_EQ(e.cpu.translate030(0x403a42, 1, false, false), (page & ~255u) | 0x42);
    }
}
void instructions() {
    Env e(true); setup(e);
    auto ins = [&](uint16_t ext) { e.bus.put(0x1000, {0xf010, ext}); e.cpu.pc_ = 0x1000; e.cpu.step(); };
    e.cpu.a_[0] = 0x403000;
    ins(0x2011); // PLOADW#1,(A0), even without a data write sets U/M.
    CHECK_EQ(e.bus.r32(0x3400c), 0x53019u);
    CHECK_EQ(e.cpu.mmusr030_, 0u); // PLOAD leaves MMUSR unchanged
    e.bus.w32(0x3400c, 0x54001);
    ins(0x8211); // PTESTR#1,(A0),#0: architectural ATC still says M.
    CHECK_EQ(e.cpu.mmusr030_, 0x200u);
    ins(0x9f31); // PTESTR#1,(A0),#7,A1: actual descriptor, no U/M update.
    CHECK_EQ(e.cpu.a_[1], 0x3400cu);
    CHECK_EQ(e.cpu.mmusr030_, 2u);
    CHECK_EQ(e.bus.r32(0x3400c), 0x54001u);
    ins(0x38f1); // PFLUSH#1,#7,(A0)
    CHECK_EQ(e.cpu.find030(0x403000, 1) == nullptr, true);
    ins(0x8211); CHECK_EQ(e.cpu.mmusr030_, 0x400u);
    ins(0x2211); // PLOADR: U only
    CHECK_EQ(e.bus.r32(0x3400c), 0x54009u);
    // PMOVEFD keeps ATC while normal PMOVE flushes it.
    e.cpu.a_[0] = 0x50000; e.bus.w32(0x50000, e.cpu.tc030_);
    ins(0x4100); CHECK_EQ(e.cpu.find030(0x403000, 1) != nullptr, true);
    ins(0x4000); CHECK_EQ(e.cpu.find030(0x403000, 1) == nullptr, true);
    // Invalid enabled TC clears E and takes post-instruction format 2/vector 56.
    e.bus.w32(0x50000, 0x80c0a900); ins(0x4000);
    CHECK_EQ(e.cpu.tc030_, 0x00c0a900u);
    CHECK_EQ(e.bus.r16(e.cpu.a_[7] + 6), 0x20e0u);
    CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 2), 0x1004u);
    CHECK_EQ(e.cpu.pc_, handler(56));
}
// UM 9.8: unsupported Cpid 0 primary words trap before any extension/EA access.
// User privilege violation takes precedence over supervisor F-line decoding.
void unsupportedPrimary() {
    for (bool user : {false, true}) for (int group = 1; group < 8; group++) {
        Env e(false); setup(e);
        e.cpu.load030(0x403000, 1, false);
        const auto before = *e.cpu.find030(0x403000, 1);
        const uint32_t tc = e.cpu.tc030_;
        e.bus.w32(0x50000, 0x8084aa00);
        e.bus.put(0x1000, {(uint16_t)(0xf010 | (group << 6)), 0x4000});
        e.cpu.a_[0] = 0x50000;
        if (user) {
            e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x1001);
            e.cpu.usp_ = 0xa000; e.cpu.setSR(0);
        }
        e.cpu.step();
        const int vector = user ? 8 : 11;
        CHECK_EQ(e.cpu.pc_, handler(vector));
        CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 2), 0x1000u);
        CHECK_EQ(e.cpu.tc030_, tc); CHECK_EQ(e.cpu.a_[0], 0x50000u);
        CHECK_EQ(e.bus.r32(0x50000), 0x8084aa00u);
        const auto* after = e.cpu.find030(0x403000, 1);
        CHECK_EQ(after != nullptr, true);
        if (after) { CHECK_EQ(after->physical, before.physical); CHECK_EQ(after->status, before.status); }
    }
}
void absentFpu() {
    Env e(false); e.cpu.fpuEnabled030_ = false;
    e.bus.put(0x1000, {0xf200, 0x0000}); e.cpu.step();
    CHECK_EQ(e.cpu.pc_, handler(11));
    CHECK_EQ(e.bus.r16(e.cpu.a_[7] + 6), 0x002cu);
    CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 2), 0x1000u);
    CHECK_EQ(e.cpu.tc030_, 0u); // FPU presence never selects EC030/no MMU.
}
// Actual guest instructions fault in user mode; supervisor handler installs a
// mapping, flushes ATC and RTE retries the MOVE. Derivation: UM 8.2, 9.4, 9.8.
void faultRetry(bool writeProtect, bool fast) {
    Env e(fast); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x403000;
    e.bus.w32(0x3400c, writeProtect ? 0x53005 : 0);
    e.bus.put(0x60000, {0x2080, 0x4e71}); // MOVE.L D0,(A0);NOP
    // User instruction page translated separately, supervisor handler/stack TT.
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001);
    e.bus.put(handler(2), {0x23fc, 0x0005, 0x3001, 0x0003, 0x400c, // MOVE.L #$53001,$3400c
                          0xf000, 0x2400, // PFLUSHA
                          0x4e73});
    e.cpu.d_[0] = 0x12345678; e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.bus.r16(sp + 6), 0xb008u);
    CHECK_EQ(e.bus.r16(sp + 10) & 0x0177, 0x0101u); // DF,write,long, FC1
    CHECK_EQ(e.bus.r32(sp + 16), 0x403000u);
    CHECK_EQ(e.cpu.pc_, handler(2));
    e.steps(3); // install;flush; RTE
    CHECK_EQ(e.cpu.pc_, 0x1000u);
    e.cpu.step();
    CHECK_EQ(e.bus.r32(0x53000), 0x12345678u);
    CHECK_EQ(e.cpu.pc_, 0x1002u);
    CHECK_EQ(e.cpu.sflag_, false);
}

// 小さな OS の形のゲスト。変換はすべて表で行い、TT は使わない。
//   - スーパーバイザは SRP (TC の SRE = 1)。ルートポインタの DT = 1 で、論理 = 物理 (MC68030UM 9.7.1)
//   - ユーザーは CRP。$400000 からの 4KB のページを、物理 $60000 からに割り当てる。はじめにあるのは $400000 の
//     ページだけ
//   - バスエラーの処理ルーチン ($3000) は、フレームから止まったアドレスを求め (命令の読み込みはステージ B の
//     アドレスと FB / FC、データはフォールトアドレス)、PTEST でデスクリプタの場所を調べ、ページを割り当てて
//     PFLUSH し、RTE でやり直す
// ユーザーの命令は $400FFA からで、拡張語が次のページ ($401000。まだない) にかかる。データの $404000 もまだないか、
// 書き込み保護になっている。そのあと、ページをまたぐロングの書き込みと、スタックへの MOVEM もする。命令の読み込みと
// 書き込みのフォールトが合わせて 5 回起き、どれもやり直して最後まで進むことを確かめる
void guestOs(bool writeProtect, bool fast) {
    Env e(fast);
    e.bus.put(0x1000, {0x41f8, 0x2000,         // LEA ($2000).W,A0
                       0xf010, 0x4800,         // PMOVE (A0),SRP
                       0x5088,                 // ADDQ.L #8, A0
                       0xf010, 0x4c00,         // PMOVE (A0),CRP
                       0x5088,                 // ADDQ.L #8, A0
                       0xf010, 0x4000,         // PMOVE (A0),TC
                       0x227c, 0x0040, 0x7002, // MOVEA.L #$407002,A1
                       0x4e61,                 // MOVE A1,USP
                       0x4267,                 // CLR.W -(SP)       フォーマット 0
                       0x4879, 0x0040, 0x0ffa, // PEA $400FFA
                       0x4267,                 // CLR.W -(SP)       SR = 0 (ユーザー)
                       0x4e73});               // RTE
    e.bus.w32(0x2000, 0x7fff0001); e.bus.w32(0x2004, 0);       // SRP: DT = 1、足す値は 0
    e.bus.w32(0x2008, 0x7fff0002); e.bus.w32(0x200c, 0x30000); // CRP: 短い形式の表
    e.bus.w32(0x2010, 0x82c0aa00);                             // TC: E、SRE、PS = 12、TIA = TIB = 10
    e.bus.w32(0x2100, 0x2104);                                 // 記録を書く場所
    e.bus.w32(0x30004, 0x34002);                               // $400000-$7FFFFF の表
    e.bus.w32(0x34000, 0x60001);                               // $400000 → $60000
    if (writeProtect) e.bus.w32(0x34010, 0x6f005);             // $404000 → $6F000、書き込み保護
    e.bus.w32(8, 0x3000);
    e.bus.put(0x3000, {0x48e7, 0x80c0,         // MOVEM.L D0/A0-A1,-(SP)
                       0x302f, 0x0016,         // MOVE.W $16(SP),D0      SSW
                       0x0800, 0x0008,         // BTST #8, D0             DF
                       0x6610,                 // BNE.S data
                       0x206f, 0x0030,         //        MOVEA.L $30(SP),A0     ステージ B のアドレス
                       0x0800, 0x000e,         // BTST #14, D0            FB
                       0x6602,                 // BNE.S fetch
                       0x5588,                 //        SUBQ.L #2,A0           FC ならその 2 つ前
                       0x7002,                 // fetch: MOVEQ #2,D0            ユーザーのプログラム空間
                       0x6004,                 // BRA.S got
                       0x206f, 0x001c,         // data:  MOVEA.L $1C(SP),A0     フォールトアドレス (FC は SSW の下位)
                       0x2278, 0x2100,         // got:   MOVEA.L ($2100).W,A1
                       0x22c8,                 //        MOVE.L A0,(A1)+        止まったアドレスと SSW を記録する
                       0x32ef, 0x0016,         // MOVE.W $16(SP),(A1)+
                       0x21c9, 0x2100,         // MOVE.L A1,($2100).W
                       0xf010, 0x9f28,         // PTESTR D0,(A0),#7,A1
                       0x2008,                 // MOVE.L A0, D0
                       0x0280, 0xffff, 0xf000, // ANDI.L #$FFFFF000, D0
                       0x0480, 0x003a, 0x0000, // SUBI.L #$3A0000, D0     $400000 → $60000
                       0x5280,                 // ADDQ.L #1, D0           DT = 1
                       0x2280,                 // MOVE.L D0,(A1)
                       0xf010, 0x3890,         //        PFLUSH #0,#4,(A0)      ユーザーの FC のこのページ
                       0x4cdf, 0x0301,         // MOVEM.L (SP)+,D0/A0-A1
                       0x4e73});               // RTE
    e.bus.put(0x60ffa, {0x23fc, 0x1234, 0x5678}); // $400FFA: MOVE.L #$12345678,$404000
    e.bus.put(0x61000, {0x0040, 0x4000,           //          (拡張語は $401000 から)
                        0x2239, 0x0040, 0x4000,   // $401004: MOVE.L $404000, D1
                        0x23c1, 0x0040, 0x4ffe,   // $40100A: MOVE.L D1,$404FFE (次のページにまたがる)
                        0x48e7, 0xc000,           // $401010: MOVEM.L D0-D1,-(SP) (SP = $407002。D1 がまたがる)
                        0x4e40});                 // $401014: TRAP #0
    e.cpu.d_[0] = 0xcafef00d;
    int n = 0;
    while (e.cpu.pc_ != handler(32) && n < 200) { e.cpu.step(); n++; }
    CHECK_EQ(e.cpu.pc_, handler(32));
    CHECK_EQ(e.bus.r32(0x2100), 0x2104u + 30); // フォールトは 5 回
    CHECK_EQ(e.bus.r32(0x2104), 0x401000u);    // 命令の読み込み
    CHECK_EQ(e.bus.r16(0x2108) & 0xf100, 0xa000u); // FC | RC、DF なし
    CHECK_EQ(e.bus.r32(0x210a), 0x404000u);    // 書き込み
    CHECK_EQ(e.bus.r16(0x210e) & 0x0177, 0x0101u); // DF、書き込み、ロング、FC = 1
    CHECK_EQ(e.bus.r32(0x64000), 0x12345678u);
    CHECK_EQ(e.bus.r32(0x6f000), 0u);          // 書き込み保護のページには書いていない
    // ページをまたぐ書き込み: フレームのアドレスは、ないページにかかる部分のもの
    CHECK_EQ(e.bus.r32(0x2110), 0x405000u);
    CHECK_EQ(e.bus.r32(0x64ffe), 0x12345678u);
    CHECK_EQ(e.bus.r32(0x2116), 0x406ffeu);
    CHECK_EQ(e.bus.r32(0x211c), 0x407000u);
    CHECK_EQ(e.bus.r32(0x66ffa), 0xcafef00du);
    CHECK_EQ(e.bus.r32(0x66ffe), 0x12345678u);
    CHECK_EQ(e.cpu.usp_, 0x406ffau);
    CHECK_EQ(e.cpu.d_[0], 0xcafef00du);
    CHECK_EQ(e.cpu.d_[1], 0x12345678u);
    CHECK_EQ(e.bus.r32(0x30004), 0x3400au);    // 表: U
    CHECK_EQ(e.bus.r32(0x34000), 0x60009u);    // 命令のページ: U
    CHECK_EQ(e.bus.r32(0x34004), 0x61009u);    // 割り当てた命令のページ: U
    CHECK_EQ(e.bus.r32(0x34010), 0x64019u);    // 割り当てたデータのページ: U と M
}

// 飛び先のページがない: 命令の最初の語で止まる。ステージ B のアドレスの 2 つ前 (FC) が、その語のアドレスになる
void fetchFaultAtTarget() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.put(0x60ffa, {0x4ef9, 0x0000, 0x2ffe});             // $1FFA: JMP $2FFE (ページの最後の語。$2000 のページはない)
    e.cpu.setSR(0); e.cpu.pc_ = 0x1ffa;
    e.steps(2);
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 6), 0xb008u);
    CHECK_EQ(e.bus.r16(sp + 10) & 0xf100, 0xa000u); // FC | RC
    CHECK_EQ(e.bus.r32(sp + 0x24) - 2, 0x2ffeu);
    CHECK_EQ(e.bus.r32(sp + 2), 0x2ffeu);
}

// 5 語の命令 (MOVE.L #imm,(abs).L) の k 語目 (0 から) が、ないページ ($2000) の先頭にある。どの語で止まっても、
// 処理ルーチンがフレームから求めるアドレス (FB ならステージ B のアドレス、FC ならその 2 つ前。MC68030UM 8.2) が
// $2000 になり、ページを割り当てて RTE すると命令が 1 回だけ実行される
void fetchFaultAtWord(int k) {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    const uint32_t pc = 0x2000 - 2 * k;
    e.bus.put(0x60000 + pc - 0x1000, {0x23fc, 0x1234, 0x5678, 0x0040, 0x3000, 0x4e71}); // MOVE.L #$12345678,$403000;NOP
    e.bus.put(handler(2), {0x4e73});
    e.cpu.setSR(0); e.cpu.pc_ = pc;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 6), 0xb008u);
    CHECK_EQ(e.bus.r32(sp + 2), pc);
    const uint16_t ssw = e.bus.r16(sp + 10);
    CHECK_EQ(ssw & 0x0100, 0u); // DF なし
    CHECK_EQ((ssw & 0xc000) == 0x4000 || (ssw & 0xc000) == 0x8000, true);
    CHECK_EQ(ssw & 0x3000, (ssw & 0xc000) >> 2); // FB なら RB、FC なら RC // FB か FC のどちらか 1 つ
    CHECK_EQ(e.bus.r32(sp + 0x24) - ((ssw & 0x4000) ? 0 : 2), 0x2000u);
    CHECK_EQ(e.bus.r32(0x53000), 0u); // まだ書いていない
    e.bus.w32(0x38008, 0x61001);      // $2000 → $61000
    e.cpu.flush030();
    e.steps(2); // RTE、MOVE.L
    CHECK_EQ(e.cpu.pc_, pc + 10);
    CHECK_EQ(e.bus.r32(0x53000), 0x12345678u);
    CHECK_EQ(e.cpu.sflag_, false);
}

// FDBF D0 の変位の語 (3 語目) がないページにある。D0 は減らす前に止まり、やり直しで 1 回だけ減って分岐する
void fdbccFetchFault() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.d_[0] = 1;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.put(0x60ffc, {0xf248, 0x0000, 0x0010});             // $1FFC: FDBF D0,$2010
    e.bus.put(handler(2), {0x4e73});
    e.cpu.setSR(0); e.cpu.pc_ = 0x1ffc;
    e.cpu.step();
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.cpu.d_[0], 1u);
    e.bus.w32(0x38008, 0x61001); // $2000 → $61000
    e.cpu.flush030();
    e.steps(2); // RTE、FDBF
    CHECK_EQ(e.cpu.d_[0], 0u);
    CHECK_EQ(e.cpu.pc_, 0x2010u);
}

// 68882 の演算のオペランドがないページにある。読む前に消した FPSR の条件コードと例外のバイトは、打ち切るときに
// 命令の前の値に戻る (やり直しが、命令の前の値として使う)
void fpuOperandFault() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x404000;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.put(0x60000, {0xf210, 0x4422});                     // FADD.S (A0),FP0
    e.bus.put(handler(2), {0x4e73});
    e.bus.w32(0x54000, 0x3f800000);                           // 1.0
    e.cpu.fpu()->fpsr_ = 0x0400ff08;
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.cpu.fpu()->fpsr_, 0x0400ff08u);
    e.bus.w32(0x34010, 0x54001);
    e.cpu.flush030();
    e.steps(2); // RTE、FADD
    CHECK_EQ(e.cpu.pc_, 0x1004u);
    CHECK_EQ(e.cpu.fpu()->fpsr_ & 0x0000ff00u, 0u); // 演算が済み、例外のバイトは作り直された
    // 済んだ演算のあと、次の命令の読み込みがページフォルトになっても、FPSR は演算のあとの値のまま
    const uint32_t after = e.cpu.fpu()->fpsr_;
    e.bus.put(0x60ffc, {0xf210, 0x4422}); // $1FFC: FADD.S (A0),FP0。次の命令は、ないページ ($2000)
    e.cpu.fpu()->fpsr_ = 0x0400ff08;
    e.cpu.pc_ = 0x1ffc;
    e.steps(2);
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 2), 0x2000u);
    CHECK_EQ(e.cpu.fpu()->fpsr_, after);
}

// ページをまたぐロングを読んで書く命令で、後ろのページだけが書き込み保護。前のページに書く前にバスエラーになり、
// 処理ルーチンが保護を外して RTE でやり直しても、演算は 1 回だけ (前のページに先に書くと、やり直しで 2 回足す)
void crossPageModify(uint32_t a0) {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = a0;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.w32(0x34010, 0x54005);                              // $404000 → $54000、書き込み保護
    e.bus.put(0x60000, {0xd190, 0x4e71});                     // ADD.L D0,(A0);NOP
    e.bus.put(handler(2), {0x4e73});
    const uint32_t pa = 0x53000 + (a0 & 0xfff);
    e.bus.w32(pa, 0x01020304);
    e.cpu.d_[0] = 0x10101010; e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 10) & 0x0147, 0x0101u); // DF、書き込み、FC = 1
    CHECK_EQ(e.bus.r32(sp + 16), 0x404000u);        // 後ろのページの先頭
    CHECK_EQ(e.bus.r32(sp + 2), 0x1000u);
    CHECK_EQ(e.bus.r32(pa), 0x01020304u);           // 前のページにも書いていない
    e.bus.w32(0x34010, 0x54001);
    e.cpu.flush030();
    e.steps(2); // RTE、ADD.L
    CHECK_EQ(e.cpu.pc_, 0x1002u);
    CHECK_EQ(e.bus.r32(pa), 0x11121314u);
    CHECK_EQ(e.bus.r32(0x34010) & 0x18, 0x18u); // U と M
}

// MOVES: SFC / DFC の FC で変換する。スーパーバイザは TT0 でそのまま、FC = 1 は表で $403000 → $53000
void movesFc() {
    Env e(true); setup(e);
    e.bus.w32(0x53000, 0x13572468);
    e.bus.w32(0x403000, 0xdeadbeef); // 変換しなければこちらを読む
    e.bus.put(0x1000, {0x7001,                  // MOVEQ #1, D0
                       0x4e7b, 0x0000,          // MOVEC D0, SFC
                       0x4e7b, 0x0001,          // MOVEC D0, DFC
                       0x0e90, 0x1000,          // MOVES.L (A0),D1
                       0x0ea8, 0x1800, 0x0004,  // MOVES.L D1,4(A0)
                       0x2410});                // MOVE.L (A0),D2 (スーパーバイザのデータ空間: TT0)
    e.cpu.a_[0] = 0x403000;
    e.steps(6);
    CHECK_EQ(e.cpu.d_[1], 0x13572468u);
    CHECK_EQ(e.bus.r32(0x53004), 0x13572468u);
    CHECK_EQ(e.cpu.d_[2], 0xdeadbeefu);
    CHECK_EQ(e.bus.r32(0x3400c), 0x53019u); // U と M
}

// スーパーバイザ専用 (長い形式の表のデスクリプタの S)。ユーザーの読み出しはバスエラーになり、U は立たない
// (9.5.1.1 の U: スーパーバイザ専用の違反のあとは立てない。S を持つデスクリプタ自身も立てない、と読んだ)。
// スーパーバイザの FC では読める
void supervisorOnly() {
    Env e(false); setup(e);
    e.cpu.tt030_[0] = 0x00ff8160; // スーパーバイザのプログラム空間だけ TT0。データ空間は表を引く
    e.cpu.usp_ = 0xa000;
    e.cpu.crp030_ = (uint64_t(0x7fff0003) << 32) | 0x30000;
    e.bus.w32(0x30000, 0x7fff0002); e.bus.w32(0x30004, 0x38000); // $000000-$3FFFFF: 誰でも
    e.bus.w32(0x30008, 0x7fff0102); e.bus.w32(0x3000c, 0x34000); // $400000-$7FFFFF: スーパーバイザ専用
    for (uint32_t pg = 0; pg < 0x40; pg++) e.bus.w32(0x38000 + pg * 4, (pg << 12) | 1); // $000000-$03FFFF は論理 = 物理
    e.bus.w32(0x38004, 0x60001);                                 // $1000 だけ $60000 (ユーザーの命令)
    e.bus.w32(0x53000, 0x24681357);
    e.bus.put(0x60000, {0x2210}); // MOVE.L (A0),D1
    e.cpu.a_[0] = 0x403000;
    CHECK_EQ(e.cpu.slowRead32(0x403000, 5), 0x24681357u);
    CHECK_EQ(e.bus.r32(0x30008), 0x7fff010au);
    e.bus.w32(0x30008, 0x7fff0102); e.bus.w32(0x3400c, 0x53001); e.cpu.flush030();
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 10) & 0x0177, 0x0141u); // DF、読み出し、ロング、FC = 1
    CHECK_EQ(e.bus.r32(sp + 16), 0x403000u);
    CHECK_EQ(e.bus.r32(0x30008), 0x7fff0102u);
    CHECK_EQ(e.bus.r32(0x3400c), 0x53001u);
    const auto r = e.cpu.walk030(0x403000, 1, false, 7, false);
    CHECK_EQ(r.status & 0xa400, 0x2000u); // S だけ (PTEST は I にしない)
}

// TAS などの命令の途中の例外: ベクタの読み込みやフレームの書き込みは、読んで書くサイクルとして扱わない。
// 扱うと、書き込み保護のページにあるベクタを読めず、TT の RWM = 0 にも当たらなくなる
void rmwOnlyForOperand() {
    Env e(false); setup(e);
    e.bus.w32(0x3400c, 0x53005); // 書き込み保護
    e.cpu.op_ = 0x4ad0;          // TAS (A0)
    e.cpu.rmw030_ = true;
    e.cpu.inException_ = true;
    CHECK_EQ(e.cpu.translate030(0x403000, 1, false, false), 0x53000u);
    e.cpu.tt030_[1] = 0x12008210; // $12xxxxxx、読み出しだけ、FC = 1
    CHECK_EQ(e.cpu.translate030(0x12345678, 1, false, false), 0x12345678u);
    e.cpu.inException_ = false;
    CHECK_EQ(e.cpu.translate030(0x403000, 1, false, true), 0x53000u); // 命令の読み込みも違う
}

// ページをまたぐビットフィールドの反転で、前のページだけが書き込み保護。後ろのバイトから書くが、書く前に止まり、
// 保護を外してやり直すと 1 回だけ反転する
void crossPageBitField() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x403fff;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.w32(0x3400c, 0x53005);                              // $403000 → $53000、書き込み保護
    e.bus.w32(0x34010, 0x54001);                              // $404000 → $54000
    e.bus.put(0x60000, {0xead0, 0x0010, 0x4e71});             // BFCHG (A0){0:16};NOP
    e.bus.put(handler(2), {0x4e73});
    e.bus.mem[0x53fff] = 0x12; e.bus.mem[0x54000] = 0x34;
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 10) & 0x0177, 0x0111u); // DF、書き込み、バイト、FC = 1
    CHECK_EQ(e.bus.r32(sp + 16), 0x403fffu);
    CHECK_EQ(e.bus.mem[0x54000], 0x34u);            // 後ろのページにも書いていない
    e.bus.w32(0x3400c, 0x53001);
    e.cpu.flush030();
    e.steps(2); // RTE、BFCHG
    CHECK_EQ(e.cpu.pc_, 0x1004u);
    CHECK_EQ(e.bus.mem[0x53fff], 0xedu);
    CHECK_EQ(e.bus.mem[0x54000], 0xcbu);
}

// UNPK -(A0),-(A1) で、読む所と書く所が重なり、2 バイト目の書き込みがページフォルトになる。1 バイト目の書き込みは
// 打ち切るときに元に戻り、保護を外してやり直すと、もとの値から作った結果になる (メモリを戻すのは、ホストの
// メモリで直接読める所だけなので、fast page のある Env で試す)
// kind = 1: ユーザー用の直接読み書きの表にはなく、Bus 経由でだけ書ける RAM (スーパーバイザ用の表にはある)
void unpkOverlap(int kind) {
    Env e(true);
    if (kind) e.cpu.setFastPage(false, 5, nullptr, nullptr);
    setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = e.cpu.a_[1] = 0x404001;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.w32(0x3400c, 0x53005);                              // $403000 → $53000、書き込み保護
    e.bus.w32(0x34010, 0x54001);                              // $404000 → $54000
    e.bus.put(0x60000, {0x8388, 0x0000});                     // UNPK -(A0),-(A1),#0
    e.bus.put(handler(2), {0x4e73});
    e.bus.mem[0x53fff] = 0xee; e.bus.mem[0x54000] = 0x42;
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 16), 0x403fffu);
    CHECK_EQ(e.bus.mem[0x54000], 0x42u); // 書いた 1 バイト目が戻っている
    CHECK_EQ(e.bus.mem[0x53fff], 0xeeu);
    CHECK_EQ(e.cpu.a_[0], 0x404001u);
    e.bus.w32(0x3400c, 0x53001);
    e.cpu.flush030();
    e.steps(2); // RTE、UNPK
    CHECK_EQ(e.cpu.pc_, 0x1004u);
    CHECK_EQ(e.bus.mem[0x53fff], 0x04u);
    CHECK_EQ(e.bus.mem[0x54000], 0x02u);
    CHECK_EQ(e.cpu.a_[1], 0x403fffu);
}

// 表で割り当てた先がハイメモリ ($01000000 から。Bus からは届かない)。データの読み書きと命令の読み込みが
// ハイメモリに届き、下位 24 ビットが同じ本体のメモリ ($002000) には触らない。TT でそのまま通るスーパーバイザの
// アクセスも同じ
void highMemory() {
    static uint8_t hi[0x10000];
    for (auto& b : hi) b = 0;
    Env e(false);
    e.cpu.setExtMemory(0x01000000, sizeof hi, hi);
    setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x404000; e.cpu.d_[0] = 0x12345678;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.w32(0x34010, 0x01002001);                           // $404000 → $01002000
    e.bus.put(0x60000, {0x2080,                 // MOVE.L D0,(A0)
                        0x2210,                 // MOVE.L (A0),D1
                        0x1140, 0x0005,         // MOVE.B D0,(5,A0)
                        0x3428, 0x0004,         // MOVE.W (4,A0),D2
                        0x4ef9, 0x0040, 0x4100}); // JMP $404100
    hi[0x2100] = 0x7e; hi[0x2101] = 0x55;       // MOVEQ #$55,D7
    const uint32_t low = e.bus.r32(0x2000), low4 = e.bus.r32(0x2004);
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.steps(6);
    CHECK_EQ(e.cpu.sflag_, false);
    CHECK_EQ(e.cpu.pc_, 0x404102u);
    CHECK_EQ(hi[0x2000], 0x12u); CHECK_EQ(hi[0x2003], 0x78u); CHECK_EQ(hi[0x2005], 0x78u);
    CHECK_EQ(e.cpu.d_[1], 0x12345678u);
    CHECK_EQ(e.cpu.d_[2] & 0xffff, 0x0078u);
    CHECK_EQ(e.cpu.d_[7], 0x55u);
    CHECK_EQ(e.bus.r32(0x2000), low); CHECK_EQ(e.bus.r32(0x2004), low4);
    CHECK_EQ(e.cpu.slowRead32(0x01002000, 5), 0x12345678u); // TT0
    e.cpu.slowWrite16(0x01002002, 0xabcd, 5);
    CHECK_EQ(hi[0x2002], 0xabu);
    CHECK_EQ(e.bus.r32(0x2000), low);
}

// PC 相対のオペランドと、PC 相対のメモリ間接のポインタは、プログラム空間 (FC = 2) で変換する。FCL で、同じ論理
// アドレス $403000 を FC = 1 は $53000、FC = 2 は $54000 に割り当てる。絶対アドレスの読み出しはデータ空間のまま
void pcRelativeFc() {
    Env e(false); setup(e);
    e.cpu.tc030_ |= 0x01000000;
    e.cpu.crp030_ = (uint64_t(0x00000002) << 32) | 0x38000;
    e.bus.w32(0x38004, 0x30002); e.bus.w32(0x38008, 0x3c002);
    e.bus.w32(0x3c004, 0x40002); e.bus.w32(0x4000c, 0x54001);
    e.cpu.updateMmu(); e.cpu.flush030();
    e.cpu.usp_ = 0xa000;
    e.bus.put(0x54000, {0x303a, 0x000e,           // $403000: MOVE.W ($403010,PC),D0
                        0x323b, 0x0161, 0x001a,   // $403004: MOVE.W ([$403020,PC]),D1
                        0x3439, 0x0040, 0x3010}); // $40300A: MOVE.W $403010,D2
    e.bus.w16(0x54010, 0xbeef); e.bus.w32(0x54020, 0x403010);
    e.bus.w16(0x53010, 0xdead);
    e.cpu.setSR(0); e.cpu.pc_ = 0x403000;
    e.steps(3);
    CHECK_EQ(e.cpu.sflag_, false);
    CHECK_EQ(e.cpu.pc_, 0x403010u);
    CHECK_EQ(e.cpu.d_[0] & 0xffff, 0xbeefu);
    CHECK_EQ(e.cpu.d_[1] & 0xffff, 0xbeefu);
    CHECK_EQ(e.cpu.d_[2] & 0xffff, 0xdeadu);
    // 68882 のイミディエイトも命令の中の値 (プログラム空間)
    e.bus.put(0x54030, {0xf23c, 0x4000, 0x0000, 0x0007, // $403030: FMOVE.L #7,FP0
                        0xf203, 0x6000});               // $403038: FMOVE.L FP0,D3
    e.bus.w32(0x53034, 0x63);
    e.cpu.pc_ = 0x403030;
    e.steps(2);
    CHECK_EQ(e.cpu.pc_, 0x40303cu);
    CHECK_EQ(e.cpu.d_[3], 7u);
}

// インデックスに使う D0 を自分で読み込む MOVEM が、途中でページフォルトになる。やり直しでも同じアドレスから読む
void movemIndexed() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x403ffc; e.cpu.d_[0] = 0; e.cpu.d_[1] = 0x99;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.put(0x60000, {0x4cf0, 0x0003, 0x0800});             // MOVEM.L (0,A0,D0.L),D0-D1
    e.bus.put(handler(2), {0x4e73});
    e.bus.w32(0x53ffc, 4); e.bus.w32(0x54000, 0x11223344); e.bus.w32(0x54004, 0x55667788);
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r32(e.cpu.a_[7] + 16), 0x404000u);
    CHECK_EQ(e.cpu.d_[0], 0u);
    CHECK_EQ(e.cpu.d_[1], 0x99u);
    e.bus.w32(0x34010, 0x54001);
    e.cpu.flush030();
    e.steps(2); // RTE、MOVEM
    CHECK_EQ(e.cpu.pc_, 0x1006u);
    CHECK_EQ(e.cpu.d_[0], 4u);
    CHECK_EQ(e.cpu.d_[1], 0x11223344u);
}

// TAS のメモリ間接のポインタの読み出しは、読んで書くサイクルではない: ポインタが書き込み保護のページにあっても
// 読める。オペランドが書き込み保護のページにあれば、読むところでバスエラーになる (SSW の RM と RW)
void rmwPointerRead() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x404000;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.w32(0x34010, 0x54005);                              // $404000 → $54000、書き込み保護
    e.bus.put(0x60000, {0x4af0, 0x0151,                       // TAS ([A0])
                        0x4ad0});                             // TAS (A0)
    e.bus.w32(0x54000, 0x403010);                             // ポインタ
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    CHECK_EQ(e.cpu.pc_, 0x1004u);
    CHECK_EQ(e.bus.mem[0x53010], 0x80u);
    CHECK_EQ(e.cpu.rmw030_, false);
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 10) & 0x01f7, 0x01d1u); // DF、RM、読み出し、バイト、FC = 1
    CHECK_EQ(e.bus.r32(sp + 16), 0x404000u);
    CHECK_EQ(e.bus.mem[0x54000], 0x00u);
    CHECK_EQ(e.cpu.rmw030_, false);
}

// TAS のメモリ間接のポインタがないページにある: 普通の読み出しのバスエラーで、SSW の RM は立たない
void rmwPointerFault() {
    Env e(false); setup(e);
    e.cpu.usp_ = 0xa000; e.cpu.a_[0] = 0x405000;
    e.bus.w32(0x30000, 0x38002); e.bus.w32(0x38004, 0x60001); // $1000 → $60000 (ユーザーの命令)
    e.bus.put(0x60000, {0x4af0, 0x0151});                     // TAS ([A0])
    e.cpu.setSR(0); e.cpu.pc_ = 0x1000;
    e.cpu.step();
    const uint32_t sp = e.cpu.a_[7];
    CHECK_EQ(e.cpu.pc_, handler(2));
    CHECK_EQ(e.bus.r16(sp + 10) & 0x01c7, 0x0141u); // DF、RM なし、読み出し、FC = 1
    CHECK_EQ(e.bus.r32(sp + 16), 0x405000u);
}

// 版 23 までのステートを読んだあと (legacyMmu030_): CRP を書いただけでは変換を始めず、TC を書くと始める
void legacyRelease() {
    Env e(false);
    e.cpu.tc030_ = 0x80c0aa00; e.cpu.legacyMmu030_ = true; e.cpu.updateMmu();
    e.cpu.tt030_[0] = 0;
    e.cpu.a_[0] = 0x2000;
    e.bus.w32(0x2000, 0x7fff0001); e.bus.w32(0x2004, 0); // DT = 1、足す値は 0 (論理 = 物理)
    e.bus.w32(0x2008, 0x80c0aa00);
    e.bus.put(0x1000, {0xf010, 0x4c00,           // PMOVE (A0),CRP
                       0xf028, 0x4000, 0x0008}); // PMOVE (8,A0),TC
    e.cpu.pc_ = 0x1000;
    e.cpu.step();
    CHECK_EQ(e.cpu.legacyMmu030_, true);
    CHECK_EQ(e.cpu.mmuOn_, false);
    e.cpu.step();
    CHECK_EQ(e.cpu.legacyMmu030_, false);
    CHECK_EQ(e.cpu.mmuOn_, true);
}

// TC と TT の使っていないビットは 0 と読める (MC68030UM 9.7.2、9.7.3)
void unusedRegisterBits() {
    Env e(false);
    e.cpu.a_[0] = 0x2000;
    e.bus.w32(0x2000, 0x7c000000); e.bus.w32(0x2004, 0x12347888);
    e.bus.put(0x1000, {0xf010, 0x4000,   // PMOVE (A0),TC
                       0xf028, 0x0800, 0x0004,   // PMOVE (4,A0),TT0
                       0xf028, 0x4200, 0x0008,   // PMOVE TC,(8,A0)
                       0xf028, 0x0a00, 0x000c}); // PMOVE TT0,(12,A0)
    e.cpu.pc_ = 0x1000;
    e.steps(4);
    CHECK_EQ(e.bus.r32(0x2008), 0u);
    CHECK_EQ(e.bus.r32(0x200c), 0x12340000u);
}

// PTEST を間接デスクリプタの段で止めたとき、間接デスクリプタの bit2 (アドレスの一部) を WP として数えない
void ptestIndirectLevel() {
    Env e(false); setup(e);
    e.bus.w32(0x3400c, 0x38006); // 間接: デスクリプタは $38004
    e.bus.w32(0x38004, 0x53001);
    auto r = e.cpu.walk030(0x403000, 1, false, 2, false);
    CHECK_EQ(r.status, 2u);
    CHECK_EQ(r.descriptor, 0x3400cu);
    r = e.cpu.walk030(0x403000, 1, false, 7, false);
    CHECK_EQ(r.status, 3u);
    CHECK_EQ(r.physical, 0x53000u);
    CHECK_EQ(r.descriptor, 0x38004u);
}
}
int main() {
    translation(false); translation(true); pages(); descriptors(); ttAndFc(); rootSelectionAndReset(); ptestFaultAddress(); rootPageLimitAndFdGeometry(); instructions(); unsupportedPrimary(); absentFpu();
    faultRetry(false, false); faultRetry(true, true);
    guestOs(false, false); guestOs(true, false); guestOs(false, true);
    fetchFaultAtTarget(); for (int k = 0; k < 5; k++) fetchFaultAtWord(k);
    fdbccFetchFault(); fpuOperandFault(); crossPageModify(0x403ffe); crossPageModify(0x403ffd); crossPageModify(0x403fff);
    movesFc(); supervisorOnly(); rmwOnlyForOperand(); crossPageBitField(); unpkOverlap(0); unpkOverlap(1); highMemory(); pcRelativeFc(); movemIndexed(); rmwPointerRead(); rmwPointerFault(); legacyRelease(); unusedRegisterBits(); ptestIndirectLevel();
    return finish();
}
