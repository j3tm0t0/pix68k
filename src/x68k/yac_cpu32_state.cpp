// yac68k の 68030 と 68882、68060 のステート (yac_cpu32.h)。版 36 (STATE_CPU32_YAC) から
//
// yac68k の状態の構造体を、宣言の順にメンバごとに読み書きする。値が使えるかは yac68k の load の関数が決める。CHECK では、
// 別に作った CPU に読ませて確かめるので、断るときに Machine は変わらない。
#include "m68k/cpu020.h"
#include "m68k/fpu.h"
#include "x68k/machine.h"
#include "x68k/mc68881_state.h"
#include "x68k/state.h"
#include "x68k/yac_cpu32_060.h"

namespace x68k {

using m68k::CpuState;
using m68k::Mc68881State;
using m68k::MmuState;

struct YacCpu32::Saved {
    struct M060 {
        m68k::Mmu060State mmu;
        m68k::Cache060State cache;
        m68k::Fpu060State fpu;
    };
    M060* m060 = nullptr; // 68060 のとき。下の mmu、cache、fpu の代わり
    ~Saved() { delete m060; }
    CpuState cpu;
    MmuState mmu;
    m68k::Cache030State cache;
    Mc68881State fpu;
    uint64_t sub;    // 今の時刻 (1/SUB サイクル単位)
    uint32_t rest;   // rest_
    uint32_t fpuLag; // FPU にまだ伝えていない CPU のサイクル数
};

namespace {

static_assert(CpuState::VERSION == 6 && MmuState::VERSION == 1 && m68k::Cache030State::VERSION == 1 &&
                  m68k::Mmu060State::VERSION == 1 && m68k::Cache060State::VERSION == 2 && m68k::Fpu060State::VERSION == 1,
              "yac68k の状態のメンバが変わった。下の並びと state.h の版を直すこと");

// 読むときも CHECK で確かめるので、いつも一時変数に読む (StateIO::loc())
void flag(StateIO& s, bool& v) {
    uint8_t b = v;
    s.loc(b);
    if (b > 1) s.fail();
    v = b == 1;
}
template <class T, size_t N> void all(StateIO& s, T (&v)[N]) {
    for (T& x : v) s.loc(x);
}
void lines(StateIO& s, m68k::Cache030State::Lines& l) {
    all(s, l.tag);
    all(s, l.data);
    s.loc(l.valid);
}

void transferModel(StateIO& s, m68k::Model& m, m68k::Model want) {
    uint8_t v = (uint8_t)m;
    s.loc(v);
    if (v != (uint8_t)want) s.fail();
    m = want;
}
void transferCpu(StateIO& s, CpuState& c, m68k::Model want) {
    s.loc(c.version);
    transferModel(s, c.model, want);
    all(s, c.d);
    all(s, c.a);
    s.loc(c.inactiveSp);
    s.loc(c.pc);
    s.loc(c.ird);
    s.loc(c.irc);
    s.loc(c.flagX);
    s.loc(c.flagN);
    s.loc(c.flagZ);
    s.loc(c.flagV);
    s.loc(c.flagC);
    flag(s, c.sflag);
    flag(s, c.tflag);
    int32_t v = c.imask;
    s.loc(v);
    c.imask = v;
    v = c.ipl;
    s.loc(v);
    c.ipl = v;
    v = c.lastIpl;
    s.loc(v);
    c.lastIpl = v;
    flag(s, c.nmiPending);
    flag(s, c.halted);
    flag(s, c.stopped);
    flag(s, c.inGroup0);
    s.loc(c.faultPc);
    flag(s, c.faultNotInstr);
    flag(s, c.noTrace);
    flag(s, c.inIack);
    s.loc(c.curOp);
    s.loc(c.vbr);
    s.loc(c.sfc);
    s.loc(c.dfc);
    flag(s, c.t0flag);
    flag(s, c.mflag);
    s.loc(c.otherSsp);
    s.loc(c.cacr);
    s.loc(c.caar);
    s.loc(c.holdAddr);
    s.loc(c.holdData);
    flag(s, c.holdValid);
    flag(s, c.cacheDisabled);
    s.loc(c.overlap);
    s.loc(c.copState);
    flag(s, c.copInterrupts);
    s.loc(c.copOp);
    s.loc(c.copIrc);
    s.loc(c.copInternal);
    s.loc(c.copFormat);
    s.loc(c.copPc);
    s.loc(c.copEa);
    s.loc(c.failedFetch);
    s.loc(c.failedFetchNext);
    s.loc(c.failedFetchLow);
    if (want == m68k::Model::M68060) {
        flag(s, c.failedFetchAtc);
        flag(s, c.interruptHeld);
    }
}

void transferMmu(StateIO& s, MmuState& m) {
    s.loc(m.version);
    m.model = m68k::Model::M68030;
    s.loc(m.registers.tc);
    s.loc(m.registers.crp);
    s.loc(m.registers.srp);
    s.loc(m.registers.tt0);
    s.loc(m.registers.tt1);
    s.loc(m.registers.mmusr);
    all(s, m.atcTag);
    all(s, m.atcData);
    s.loc(m.atcUsed);
    s.loc(m.atcNext);
}

// ---- 68060
void atc(StateIO& s, m68k::Mmu060State::Atc& a) {
    all(s, a.tag);
    all(s, a.data);
    s.loc(a.counter);
}
void lines(StateIO& s, m68k::Cache060State::Lines& l) {
    all(s, l.tag);
    for (auto& line : l.data) all(s, line);
    s.loc(l.counter);
}
void transferMmu(StateIO& s, m68k::Mmu060State& m) {
    s.loc(m.version);
    m.model = m68k::Model::M68060;
    s.loc(m.registers.tc);
    s.loc(m.registers.urp);
    s.loc(m.registers.srp);
    s.loc(m.registers.itt0);
    s.loc(m.registers.itt1);
    s.loc(m.registers.dtt0);
    s.loc(m.registers.dtt1);
    s.loc(m.control.buscr);
    s.loc(m.control.pcr);
    atc(s, m.inst);
    atc(s, m.data);
    s.loc(m.fetchFault);
    s.loc(m.lock);
}
void transferCache(StateIO& s, m68k::Cache060State& c) {
    s.loc(c.version);
    c.model = m68k::Model::M68060;
    lines(s, c.inst);
    lines(s, c.data);
    m68k::Cache060State::Timing& t = c.timing;
    s.loc(t.busBusy);
    s.loc(t.lineBusy);
    s.loc(t.fpuBusy);
    s.loc(t.changed);
    s.loc(t.quick);
    s.loc(t.loaded);
    s.loc(t.pairable);
    s.loc(t.prevChanged);
    s.loc(t.prevQuick);
    s.loc(t.prevLoaded);
    s.loc(t.lastExec);
    s.loc(t.lastAddr);
    s.loc(t.lastStall);
    s.loc(t.lastMem);
    s.loc(t.lastMoveL);
    s.loc(t.lastOpL);
    all(s, c.branches.entry);
    s.loc(c.branches.counter);
}
void transferFpu(StateIO& s, m68k::Fpu060State& f) {
    s.loc(f.version);
    for (m68k::FpuExtended& x : f.fp) {
        s.loc(x.signExp);
        s.loc(x.mant);
    }
    s.loc(f.fpcr);
    s.loc(f.fpsr);
    s.loc(f.fpiar);
    s.loc(f.operand.signExp);
    s.loc(f.operand.mant);
    s.loc(f.used);
    s.loc(f.pending);
    s.loc(f.waits);
}

} // namespace

// 前のコアの FPU の、外から見えないメンバ
struct PrevFpuAccess {
    static bool nullState(const m68k::Fpu& f) { return f.nullState_; }
    // 例外のオペランド。68882 では IDLE のフレームの中に持っている (881UM 図 6-5 の $28 から)
    static m68k::FpuExtended operand(const m68k::Fpu& f) {
        const uint32_t* w = f.frame882_ + 9;
        return {(uint16_t)(w[0] >> 16), (uint64_t)w[1] << 32 | w[2]};
    }
};

// ---------------------------------------------------------------- yac68k どうし

void YacCpu32::save(Saved& v) const {
    cpu_.saveState(v.cpu);
    if (p060_) {
        v.sub = subCycles();
        v.rest = rest_;
        v.fpuLag = 0;
        if (!v.m060) return;
        (void)cpu_.saveMmu060State(v.m060->mmu);
        (void)cpu_.saveCache060State(v.m060->cache);
        p060_->fpu.saveState(v.m060->fpu);
        return;
    }
    (void)cpu_.saveMmuState(v.mmu);
    (void)cpu_.saveCache030State(v.cache);
    fpu_.saveState(v.fpu);
    v.sub = subCycles();
    v.rest = rest_;
    const uint64_t lag = cpu_.cycles() - fpuLast_;
    v.fpuLag = lag > 0xffffffffu ? 0xffffffffu : (uint32_t)lag;
}

bool YacCpu32::load(const Saved& v) {
    // cpu_ のサイクル数そのものは、時刻のずれ (base_) で吸収されるので、ステートに入れない
    CpuState c = v.cpu;
    c.cycles = cpu_.cycles();
    c.loopActive = false;
    c.loopOp = 0;
    c.loopStart = 0;
    if (p060_) {
        if (!v.m060 || !cpu_.loadState(c) || !cpu_.loadMmu060State(v.m060->mmu) || !cpu_.loadCache060State(v.m060->cache) ||
            !p060_->fpu.loadState(v.m060->fpu))
            return false;
        setSubCycles(v.sub, v.rest);
        return true;
    }
    c.failedFetchAtc = c.interruptHeld = false;
    if (!cpu_.loadState(c) || !cpu_.loadMmuState(v.mmu) || !cpu_.loadCache030State(v.cache) || !fpu_.loadState(v.fpu)) return false;
    fpuLast_ = cpu_.cycles() - v.fpuLag;
    setSubCycles(v.sub, v.rest);
    return true;
}

void YacCpu32::setSubCycles(uint64_t sub, uint32_t rest) {
    rest_ = rest % cost_;
    base_ = sub - cpu_.cycles() * cost_ - rest_;
}

void YacCpu32::state(StateIO& s) {
    if (s.mode() == StateIO::SHIFT) return; // 時刻は Machine::shiftTime() が戻す
    // 約 1.7KB。ベアメタル版のスタックに置かない
    Saved* v = new Saved();
    if (v && p060_) v->m060 = new Saved::M060(); // 約 21KB
    if (!v || (p060_ && !v->m060)) {
        delete v;
        return s.fail("no memory for the CPU state");
    }
    save(*v);
    if (p060_) {
        s.tag(0x30364359); // "YC60"
        transferCpu(s, v->cpu, m68k::Model::M68060);
        transferMmu(s, v->m060->mmu);
        transferCache(s, v->m060->cache);
        s.tag(0x30364659); // "YF60"
        transferFpu(s, v->m060->fpu);
    } else {
        s.tag(0x30334359); // "YC30"
        transferCpu(s, v->cpu, m68k::Model::M68030);
        transferMmu(s, v->mmu);
        s.loc(v->cache.version);
        v->cache.model = m68k::Model::M68030;
        lines(s, v->cache.inst);
        lines(s, v->cache.data);
        s.tag(0x32383836); // "6882"
        transferChip(s, v->fpu);
    }
    s.loc(v->sub);
    s.loc(v->rest);
    // rest_ は cost_ 未満で、cost_ は 68030 では SUB 以下、68060 では SUB * 100 / SPEED060_MIN 以下 (setSpeed())
    if (v->rest >= (p060_ ? (uint32_t)SUB * 100 / SPEED060_MIN : (uint32_t)SUB)) s.fail();
    if (!p060_) s.loc(v->fpuLag);
    if (!s.saving() && s.ok()) {
        // 時刻の上限は Cpu020::state() と同じ (state.h の STATE_CPU020_CYCLES_MAX)
        const uint64_t kept = stateKeptTime(v->sub, STATE_CPU020_CYCLES_MAX * SUB, STATE_CPU_TIME_PAST * SUB);
        if (s.applying()) s.setTimeShift((v->sub - kept) / SUB);
        v->sub = kept;
        if (s.applying()) {
            if (!load(*v)) s.fail("CPU state is not accepted by the yac68k core");
        } else {
            YacCpu32* t = p060_ ? new YacCpu32(bus_, For060{0}) : new YacCpu32(bus_, hasFpu_, 0);
            if (!t || !t->ok() || !t->load(*v)) s.fail("CPU state is not accepted by the yac68k core");
            delete t;
        }
    }
    delete v;
}

// ---------------------------------------------------------------- 前のコアから

void YacCpu32::importPrevTime(uint64_t sub) { setSubCycles(sub, 0); }

const char* YacCpu32::importPrev(m68k::Cpu020& p, Machine* m) {
    const uint64_t sub = subCycles();
    Saved* v = new Saved();
    if (!v) return "no memory to read the state";
    save(*v); // 版と機種
    v->cache = m68k::Cache030State();
    v->cache.version = m68k::Cache030State::VERSION;
    v->cache.model = m68k::Model::M68030;

    MmuState& mmu = v->mmu;
    mmu = MmuState();
    mmu.version = MmuState::VERSION;
    mmu.model = m68k::Model::M68030;
    // 資料が 0 としているビットを落とす (PMOVE で書いた値をそのまま持っていることがある)
    constexpr uint64_t ROOT_BITS = 0xffff0003fffffff0ull;
    mmu.registers.tc = p.tc030_ & 0x83ffffffu;
    mmu.registers.crp = p.crp030_ & ROOT_BITS;
    mmu.registers.srp = p.srp030_ & ROOT_BITS;
    mmu.registers.tt0 = p.tt030_[0] & 0xffff8777u;
    mmu.registers.tt1 = p.tt030_[1] & 0xffff8777u;
    mmu.registers.mmusr = p.mmusr030_ & 0xee47u;
    // 版 23 までの 68030 は、レジスタを持つだけで変換しなかった。同じ続きになるよう、変換を切っておく
    if (p.legacyMmu030_) mmu.registers.tc &= 0x7fffffffu;

    CpuState& c = v->cpu;
    const uint32_t version = c.version;
    c = CpuState();
    c.version = version;
    c.model = m68k::Model::M68030;
    c.cycles = cpu_.cycles();
    for (int i = 0; i < 8; i++) c.d[i] = p.d_[i], c.a[i] = p.a_[i];
    c.sflag = p.sflag_;
    c.mflag = p.mflag_;
    c.inactiveSp = p.sflag_ ? p.usp_ : p.mflag_ ? p.msp_ : p.isp_;
    c.otherSsp = p.mflag_ ? p.isp_ : p.msp_;
    c.tflag = (p.trace_ & 2) != 0;
    c.t0flag = (p.trace_ & 1) != 0;
    c.flagX = p.flagX_, c.flagN = p.flagN_, c.flagZ = p.flagZ_, c.flagV = p.flagV_, c.flagC = p.flagC_;
    c.imask = p.imask_;
    c.pc = p.pc_; // STOP の間は、どちらのコアも次の命令の番地 (getRegisters() の PC だけは、yac68k では STOP の番地)
    c.ipl = p.ipl_;
    c.lastIpl = p.lastIpl_;
    c.nmiPending = p.nmiPending_;
    c.halted = p.halted_;
    c.stopped = p.stopped_;
    c.faultPc = 0xffffffffu;
    // 前のコアの noTrace_ は移さない。どちらのコアも命令の始めに false に戻し、その命令の終わりにだけ見るので、
    // 命令の切れ目で保存した値は使われない
    c.curOp = p.op_;
    c.vbr = p.vbr_;
    c.sfc = p.sfc_;
    c.dfc = p.dfc_;
    c.cacr = p.cacr_ & 0x3313u;
    c.caar = p.caar_;

    Mc68881State& f = v->fpu;
    if (m68k::Fpu* o = p.fpu()) {
        fpu_.reset();
        fpu_.saveState(f);
        for (int i = 0; i < 8; i++) f.fpu.fp[i] = {o->fp_[i].se, o->fp_[i].m};
        f.fpu.fpcr = o->fpcr_;
        f.fpu.fpsr = f.fpsr = o->fpsr_;
        f.fpu.fpiar = o->fpiar_;
        f.fpu.exceptional = PrevFpuAccess::operand(*o);
        f.fpu.pending = o->excPending_;
        f.fpu.used = !PrevFpuAccess::nullState(*o);
    }
    v->sub = sub;
    v->rest = v->fpuLag = 0;

    // PC の 2 語。STOP で止まっているときは STOP の命令の 2 語。それ以外は、MMU を戻してからメモリを読む。
    // 変換できない番地なら、読めなかった命令の語として渡し、使うときにバスエラーにする
    const char* why = nullptr;
    if (!cpu_.loadState(c)) why = "68030 registers in this state are not valid on the yac68k core";
    else if (!cpu_.loadMmuState(mmu)) why = "68030 MMU registers in this state are not valid on the yac68k core";
    if (!why && c.stopped) {
        m68k::Registers r;
        cpu_.getRegisters(r);
        c.ird = 0x4e72;
        c.irc = r.sr;
    } else if (!why && m) {
        const int fc = c.sflag ? m68k::FC_SUPER_PROG : m68k::FC_USER_PROG;
        for (int i = 0; i < 2; i++) {
            const uint32_t a = c.pc + 2 * (uint32_t)i;
            m68k::Translation t;
            uint16_t w = 0;
            if (cpu_.translate(a, fc, false, t) && m->peekWord(t.physical, fc, w)) {
                (i ? c.irc : c.ird) = w;
                continue;
            }
            const uint32_t failed = (a & ~3u) | 1 | (c.sflag ? 2 : 0);
            if (!c.failedFetch) c.failedFetch = failed;
            else if (c.failedFetch != failed) c.failedFetchNext = failed;
        }
    }
    if (!why && !load(*v)) why = "68030 / 68882 state is not valid on the yac68k core";
    delete v;
    return why;
}

} // namespace x68k
