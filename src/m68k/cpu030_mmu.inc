// MC68030 の MMU のアドレス変換 (cpu020.cpp から include する)
//
// 根拠は MC68030 User's Manual (MC68030UM) の 9 章と、M68000 Family Programmer's Reference Manual (M68000PRM) の
// PMOVE、PFLUSH、PLOAD、PTEST の項だけ。ほかのエミュレータの実装や出力は見ていない。マニュアルから決まらない点は
// docs/m68030-pmmu.md に書いた。
//
// - 変換の順番 (9.2.1、図 9-8): CPU 空間 (FC = 7) は変換しない → TT0 / TT1 に当たればそのまま → ATC → 表を引く
// - ATC (9.4) は 22 項目で、FC の 3 ビットと論理アドレスの上位 24 ビットで引く。変換できなかった結果 (B) も入る
// - 表の引き方は図 9-25 から図 9-29。ステータスのビットの並びは MMUSR (9.7.4) と同じにしてある
namespace m68k {
namespace {
constexpr uint16_t M030_B = 0x8000, M030_L = 0x4000, M030_S = 0x2000;
constexpr uint16_t M030_W = 0x0800, M030_I = 0x0400, M030_M = 0x0200;
uint32_t low030(int bits) { return bits >= 32 ? 0xffffffffu : ((1u << bits) - 1); }
}

void Cpu020::flush030(int fc, int mask, bool page, uint32_t addr) {
    const int ps = (tc030_ >> 20) & 15;
    const uint32_t pageMask = low030(ps >= 8 ? ps : 8);
    for (auto& e : atc030_)
        if (((e.fc ^ fc) & mask) == 0 && (!page || ((addr ^ e.logical) & ~pageMask) == 0)) e.valid = false;
    // 命令を直接読むためのページ (速く読むためにホストが持つもので、68030 の ATC ではない) も捨てる
    fetchPage_ = TLB_INVALID;
}

Cpu020::Atc030Entry* Cpu020::find030(uint32_t addr, int fc) {
    const int ps = (tc030_ >> 20) & 15;
    const uint32_t mask = low030(ps >= 8 ? ps : 8);
    for (auto& e : atc030_)
        if (e.valid && e.fc == fc && ((addr ^ e.logical) & ~mask) == 0) return &e;
    return nullptr;
}

bool Cpu020::transparent030(uint32_t addr, int fc, bool write, bool rmw) const {
    for (uint32_t t : tt030_) {
        if (!(t & 0x8000)) continue;
        if ((((addr >> 24) ^ (t >> 24)) & ~(t >> 16) & 255) != 0) continue;
        if (((fc ^ (t >> 4)) & ~t & 7) != 0) continue;
        if (!(t & 0x100)) {
            // RWM が 0 なら、読んで書くサイクル (TAS、CAS、CAS2) は読みも書きも当たらない (9.3、9.7.3)
            if (rmw) continue;
            if (write == ((t & 0x200) != 0)) continue;
        }
        return true;
    }
    return false;
}

Cpu020::Walk030Result Cpu020::walk030(uint32_t addr, int fc, bool write, int level, bool update) {
    // 表を読む途中のバスエラーは、busError() がここへ longjmp で戻す。例外にはせず、B と I を立てた結果を返す
    // (ATC に B の項目として入り、もとのアクセスをやり直したところでバスエラーになる。9.4 の B の説明)
    volatile uint32_t last = 0, lastComplete = 0;
    volatile uint16_t status = 0;
    if (YAC68K_SETJMP(walkAbort030_)) {
        inTableWalk_ = false;
        return {0, lastComplete, (uint16_t)(status | M030_B | M030_I)};
    }
    inTableWalk_ = true;
    const uint64_t rp = ((tc030_ & 0x02000000) && (fc & 4)) ? srp030_ : crp030_;
    uint32_t desc = (uint32_t)(rp >> 32), base = (uint32_t)rp;
    bool wide = true, root = true, indirect = false;
    int remaining = 32 - ((tc030_ >> 16) & 15), ti = 0;
    bool fcl = (tc030_ & 0x01000000) != 0;
    const int ps = (tc030_ >> 20) & 15;
    if (ps < 8) { inTableWalk_ = false; return {0, 0, M030_I}; }
    for (;;) {
        const int dt = desc & 3;
        // ルートポインタの DT が 1 (ページ) なら、FCL が 1 でも FC では引かず、リミットを調べる (9.7.1 の DT の $1)
        if (root && dt == 1) fcl = false;
        if (!dt) { status |= M030_I; break; }
        // WP、S、U を見るのは、表のデスクリプタとページデスクリプタ (図 9-29)。ルートポインタにはない。
        // 間接デスクリプタ (いちばん下の表にある DT = 2 / 3) は、bit2 以上がデスクリプタのアドレスなので見ない
        // (図 9-17、図 9-18)。U は、スーパーバイザ専用の違反のあとは立てない (9.5.1.1 の U)
        bool bottom = !fcl && (ti == 4 || ((tc030_ >> (12 - ti * 4)) & 15) == 0);
        if (!root && (dt == 1 || !bottom)) {
            if (desc & 4) status |= M030_W;
            if (wide && (desc & 0x100) && !(fc & 4)) status |= M030_S;
            if (update && !(status & M030_S) && !(desc & 8)) { physWrite32(last, desc | 8); desc |= 8; }
        }
        // PTEST で指定の段数まで読んだ (表のデスクリプタで終わる)。間接デスクリプタの先がページでなかったときも
        // ここで抜ける
        if (dt != 1 && (indirect || (level && (status & 7) >= level))) break;
        const int bits = fcl ? 3 : bottom ? 0 : (int)((tc030_ >> (12 - ti * 4)) & 15);
        if (bits > remaining) { status |= M030_I; break; }
        const int shift = remaining - bits; // 32 になるのは IS = 0 で引く段がないとき (bits = 0)
        const uint32_t index = fcl ? (uint32_t)fc : shift >= 32 ? 0 : (addr >> shift) & low030(bits);
        // リミット (図 9-28): 長い形式のデスクリプタだけにあり、次の段のインデックスと比べる。FC で引く段には
        // ない。途中の段にあるページデスクリプタ (早い終わり) でも、次のインデックスと比べる (9.5.1.1 の LIMIT)
        if (wide && !bottom && !(root && fcl)) {
            uint32_t limit = (desc >> 16) & 0x7fff;
            if ((desc & 0x80000000u) ? index < limit : index > limit) { status |= M030_L | M030_I; break; }
        }
        if (dt == 1) {
            if (desc & 0x10) status |= M030_M;
            if (update && write && !(status & (M030_W | M030_S)) && !root && !(desc & 0x10)) {
                physWrite32(last, desc | 0x10); status |= M030_M;
            }
            // ルートポインタの DT = 1 には M を書くデスクリプタがない。ATC の項目は書き込み済みにして、
            // 書くたびに表を引き直さないようにする
            if (update && write && root) status |= M030_M;
            // M は、書き込み保護とスーパーバイザ専用の違反のあとは立てない (9.5.1.1 の M)。
            // 早い終わりでは、表を引くのに使わなかった論理アドレスのビットを、ページのアドレスに足す (9.5.3.1、
            // 図 9-27)。ATC にはデスクリプタの A31-A8 をそのまま入れ、ページ内の位置は引くたびに付ける
            const uint32_t frame = (base & ~255u) + (addr & low030(remaining) & ~low030(ps));
            const uint32_t pa = (frame & ~low030(ps)) | (addr & low030(ps));
            inTableWalk_ = false;
            return {pa, last, status, frame};
        }
        const bool nextWide = dt == 3;
        uint32_t next;
        if (bottom) {
            // 間接は 1 回だけ。デスクリプタのアドレスは bit31-2 (9.5.3.2)
            next = base & ~3u;
            indirect = true;
        } else {
            next = (base & ~15u) + index * (nextWide ? 8u : 4u);
            if (fcl) fcl = false;
            else { remaining -= bits; ti++; }
        }
        last = next;
        status = (uint16_t)((status & ~7) | (((status & 7) + 1) & 7));
        desc = physRead32(next);
        base = nextWide ? physRead32(next + 4) : desc;
        lastComplete = next; // PTEST が An に返すのは、全部を読めた最後のデスクリプタ (M68000PRM の PTEST)
        wide = nextWide;
        root = false;
    }
    inTableWalk_ = false;
    if (indirect && (desc & 3) != 1) status |= M030_I;
    return {0, last, status};
}

void Cpu020::load030(uint32_t addr, int fc, bool write) {
    flush030(fc, 7, true, addr);
    const auto r = walk030(addr, fc, write, 0, true);
    int slot = -1;
    for (int i = 0; i < 22; i++) if (!atc030_[i].valid) { slot = i; break; }
    // 空きがなければ順番に入れ替える。実機は擬似 LRU (9.4) だが、入れ替える順はマニュアルから決まらない
    if (slot < 0) { slot = replace030_; replace030_ = (replace030_ + 1) % 22; }
    auto& e = atc030_[slot];
    e.ps = (tc030_ >> 20) & 15;
    if (e.ps < 8) e.ps = 8;
    // ATC は上位 24 ビットを持つ。比べるビット数と出すビット数は、引くときの TC の PS で決める (9.4)。
    // PMOVEFD で ATC を捨てずに TC を変えたあとも同じ
    e.logical = addr & ~255u;
    e.physical = r.frame & ~255u;
    e.fc = fc;
    e.status = r.status & (M030_B | M030_L | M030_S | M030_W | M030_I | M030_M);
    e.valid = true;
}

uint32_t Cpu020::translate030(uint32_t addr, int fc, bool write, bool fetch) {
    // CPU 空間は変換しない (9.2.1)
    if (fc == 7) return addr;
    // 読んで書くサイクル (TAS、CAS、CAS2 のオペランド)。命令の読み込み、メモリ間接のポインタの読み出し、例外の処理
    // (ベクタの読み込み、フレームの書き込み) は、これらの命令の中でも違う (cpu020.h の rmw030_)
    const bool rmw = !fetch && !inException_ && rmw030_;
    if (transparent030(addr, fc, write, rmw) || !(tc030_ & 0x80000000u)) return addr;
    // 書き込みと、読んで書くサイクルの読みは、書き込み保護を調べ、M が 0 なら表を引き直して M を立てる (図 9-8)
    const bool modifying = write || rmw;
    auto* e = find030(addr, fc);
    if (!e || (modifying && !(e->status & (M030_B | M030_L | M030_S | M030_I | M030_W | M030_M)))) {
        load030(addr, fc, modifying);
        e = find030(addr, fc);
    }
    if ((e->status & (M030_B | M030_L | M030_S | M030_I)) || (modifying && (e->status & M030_W))) {
        logical_ = addr;
        logicalWrite_ = write;
        busError(addr, write, fc);
    }
    const uint32_t mask = low030((tc030_ >> 20) & 15);
    return (e->physical & ~mask) | (addr & mask);
}
} // namespace m 68k
