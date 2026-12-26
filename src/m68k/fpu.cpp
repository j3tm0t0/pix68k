// FPU の命令の層 (#627 で資料から書き直したもの)。m68k/fpu.h の注釈も参照。
//
// 命令の分け方は 881UM 4.7 (表 4-11 の opclass、4.7.2 の条件の命令、4.7.3 の分岐、4.7.4 / 4.7.5 の FSAVE / FRESTORE)
// と、操作の語の bit8-6 (030UM 10.2 のコプロセッサの命令の種類) による。
//
// 例外の知らせ方:
// - 68882 (881UM 6.1、6.4.2.2): 演算の結果を FPn に書く命令で許可された例外が立つと「保留」(EXC PEND) にし、
//   次の一般の命令 (FMOVEM と FMOVE の制御レジスタを除く) か条件の命令の始めに、命令の前の例外 (030UM 図 10-41、
//   format $0、PC は新しい命令) として知らせる。68882 は例外を受け付けても保留を消さない。消すのは FSAVE と、
//   bit27 を 1 にした IDLE のフレームの FRESTORE (881UM 5.2.2)。FMOVE FPn,<ea> は書いたあとすぐに命令の途中の例外
//   (030UM 図 10-43、format $9) にする。並行動作 (881UM 5.1、8.2) はしないので、保留を知らせるのはいつも次の命令
// - 68060 (060UM 6.6、6.7): FPn に書く命令の例外は EXCP の状態にし、次の FPU の命令 (FSAVE を除く) の前の例外
//   (format $0) にする。FMOVE FPn,<ea> は命令の後の例外 (format $3) をすぐに起こす。FSAVE が EXCP の状態を消す
//
// やり直し: メモリと命令の語を全部読んでから FPU の状態を変える。書き出す命令はメモリに書いてから FPSR を変える。
// バスエラーなどで命令をはじめからやり直しても、同じ結果になる (Fpu::undoFault() で戻すものがない)。
//
// 資料にない所の決め方は、docs/fpu.md の「資料にない所の決め方」にまとめてある。
#include "m68k/fpu.h"

#include "m68k/cpu020.h"

namespace m68k {

using namespace fp;

namespace {

// ---------------------------------------------------------------- 実効アドレスの分類 (PRM 2.2、表 2-4)

enum : unsigned {
    M_DN = 1u << 0,    // Dn
    M_AN = 1u << 1,    // An
    M_IND = 1u << 2,   // (An)
    M_POST = 1u << 3,  // (An)+
    M_PRE = 1u << 4,   // -(An)
    M_D16 = 1u << 5,   // (d16,An)
    M_IDX = 1u << 6,   // (d8,An,Xn) と完全拡張の形
    M_ABS = 1u << 7,   // (xxx).W、(xxx).L
    M_PCREL = 1u << 8, // (d16,PC)、(d8,PC,Xn) など
    M_IMM = 1u << 9,   // #<data>
};

const unsigned EA_MEM_ALT = M_IND | M_POST | M_PRE | M_D16 | M_IDX | M_ABS;
const unsigned EA_DATA_ALT = M_DN | EA_MEM_ALT;
const unsigned EA_ALTERABLE = EA_DATA_ALT | M_AN;
const unsigned EA_MEMORY = EA_MEM_ALT | M_PCREL | M_IMM;
const unsigned EA_DATA = M_DN | EA_MEMORY;
const unsigned EA_ANY = EA_DATA | M_AN;
const unsigned EA_CONTROL = M_IND | M_D16 | M_IDX | M_ABS | M_PCREL;
const unsigned EA_CONTROL_ALT = M_IND | M_D16 | M_IDX | M_ABS;

unsigned modeBit(int mode, int reg) {
    if (mode < 7) return 1u << mode;
    switch (reg) {
    case 0:
    case 1: return M_ABS;
    case 2:
    case 3: return M_PCREL;
    case 4: return M_IMM;
    default: return 0; // 111 101〜111 111 は使えない
    }
}

// ---------------------------------------------------------------- 時間 (881UM 8 章、060UM 10.15)

// 68882 の演算と FMOVE <ea>,FPn (881UM 表 8-3 の Total の列。並行動作はしないので H と T の和をそのまま使う)。
// 列は FPn、整数 (B / W / L)、単精度、倍精度、拡張精度、パック 10 進。opmode ($00〜$3A) の順。0 の行は表 4-13 の注 3 の
// 重複する符号で、canonicalOpmode() で定義済みの行に直してから引く。
struct Time882 {
    uint16_t col[6];
};
const Time882 kTime882[0x3b] = {
    {{21, 48, 34, 40, 46, 891}},         // $00 FMOVE
    {{58, 88, 71, 77, 83, 913}},         // $01 FINT
    {{690, 720, 703, 709, 715, 1545}},   // $02 FSINH
    {{58, 88, 71, 77, 83, 913}},         // $03 FINTRZ
    {{110, 140, 123, 129, 135, 965}},    // $04 FSQRT
    {{0, 0, 0, 0, 0, 0}},                // $05
    {{574, 604, 587, 593, 599, 1429}},   // $06 FLOGNP1
    {{0, 0, 0, 0, 0, 0}},                // $07
    {{548, 578, 561, 567, 573, 1403}},   // $08 FETOXM1
    {{664, 694, 677, 683, 689, 1519}},   // $09 FTANH
    {{406, 436, 419, 425, 431, 1261}},   // $0A FATAN
    {{0, 0, 0, 0, 0, 0}},                // $0B
    {{584, 614, 597, 603, 609, 1439}},   // $0C FASIN
    {{696, 726, 709, 715, 721, 1551}},   // $0D FATANH
    {{394, 424, 407, 413, 419, 1249}},   // $0E FSIN
    {{476, 506, 489, 495, 501, 1331}},   // $0F FTAN
    {{500, 530, 513, 519, 525, 1355}},   // $10 FETOX
    {{570, 600, 583, 589, 595, 1425}},   // $11 FTWOTOX
    {{570, 600, 583, 589, 595, 1425}},   // $12 FTENTOX
    {{0, 0, 0, 0, 0, 0}},                // $13
    {{528, 558, 541, 547, 553, 1383}},   // $14 FLOGN
    {{584, 614, 597, 603, 609, 1439}},   // $15 FLOG10
    {{584, 614, 597, 603, 609, 1439}},   // $16 FLOG2
    {{0, 0, 0, 0, 0, 0}},                // $17
    {{38, 68, 51, 57, 63, 893}},         // $18 FABS
    {{610, 640, 623, 629, 635, 1465}},   // $19 FCOSH
    {{38, 68, 51, 57, 63, 893}},         // $1A FNEG
    {{0, 0, 0, 0, 0, 0}},                // $1B
    {{628, 658, 641, 647, 653, 1483}},   // $1C FACOS
    {{394, 424, 407, 413, 419, 1249}},   // $1D FCOS
    {{48, 78, 61, 67, 73, 903}},         // $1E FGETEXP
    {{34, 64, 47, 53, 59, 889}},         // $1F FGETMAN
    {{108, 146, 121, 127, 133, 961}},    // $20 FDIV
    {{75, 113, 88, 94, 100, 928}},       // $21 FMOD
    {{56, 94, 69, 75, 81, 909}},         // $22 FADD
    {{76, 114, 89, 95, 101, 929}},       // $23 FMUL
    {{74, 112, 87, 93, 99, 927}},        // $24 FSGLDIV
    {{105, 143, 118, 124, 130, 958}},    // $25 FREM
    {{46, 84, 59, 65, 71, 899}},         // $26 FSCALE
    {{64, 102, 77, 83, 89, 917}},        // $27 FSGLMUL
    {{56, 94, 69, 75, 81, 909}},         // $28 FSUB
    {{0, 0, 0, 0, 0, 0}},                // $29
    {{0, 0, 0, 0, 0, 0}},                // $2A
    {{0, 0, 0, 0, 0, 0}},                // $2B
    {{0, 0, 0, 0, 0, 0}},                // $2C
    {{0, 0, 0, 0, 0, 0}},                // $2D
    {{0, 0, 0, 0, 0, 0}},                // $2E
    {{0, 0, 0, 0, 0, 0}},                // $2F
    {{454, 484, 467, 473, 479, 1309}},   // $30 FSINCOS
    {{454, 484, 467, 473, 479, 1309}},   // $31
    {{454, 484, 467, 473, 479, 1309}},   // $32
    {{454, 484, 467, 473, 479, 1309}},   // $33
    {{454, 484, 467, 473, 479, 1309}},   // $34
    {{454, 484, 467, 473, 479, 1309}},   // $35
    {{454, 484, 467, 473, 479, 1309}},   // $36
    {{454, 484, 467, 473, 479, 1309}},   // $37
    {{38, 76, 51, 57, 63, 891}},         // $38 FCMP
    {{0, 0, 0, 0, 0, 0}},                // $39
    {{36, 66, 49, 55, 61, 891}},         // $3A FTST
};

// 881UM 表 8-3 の列の番号 (FPn は 0)。
// 68882 の FMOVE.P の時間。881UM 表 8-3 の値 (書き出し 2006、読み込み 891) は最も遅い場合に近いので、本物の X68030 Compact
// (68882、25MHz) で測った値に合わせた式を使う (#663。docs/fpu.md の「時間」)。単位は 68882 のクロック。
// 10 進の指数の絶対値。w はパック 10 進の 1 つ目のロングワード。thousands は、書き出しで 1000 の位が入る EXP3 も見る。
int packedExponent(uint32_t w, bool thousands) {
    const int e = (int)(w >> 24 & 15) * 100 + (int)(w >> 20 & 15) * 10 + (int)(w >> 16 & 15);
    return thousands ? e + (int)(w >> 12 & 15) * 1000 : e;
}

// 10^27 までは拡張精度でちょうど表せる。指数がこれより大きいときに時間を足す (境目は測っていない)。
constexpr int EXACT_POWER10 = 27;

// 書き出し。x は元の値、k は k ファクタの 7 ビット、w は書いた文字列の 1 つ目のロングワード。
uint32_t packedOutTime882(const X& x, int k, uint32_t w) {
    if ((x.se & 0x7fff) == 0x7fff || !x.m) return 90; // 0、無限大、NaN
    if (k & 0x40) k -= 0x80;
    const int e = packedExponent(w, true);
    const int digits = k > 0 ? k : (w & 0x40000000u ? -e : e) + 1 - k; // 有効数字の桁の数
    uint32_t t = digits <= 1 ? 960 : digits <= 4 ? 1190 : 1360;
    if (k < 0 && digits > 4) t += 170;
    if (e > 999) t += 520;
    else if (e > EXACT_POWER10) t += 185;
    return t;
}

// 読み込み。w は読んだ 3 つのロングワード。
uint32_t packedInTime882(const uint32_t w[3]) {
    const bool special = (w[0] & 0x7fff0000u) == 0x7fff0000u;
    if (special || !((w[0] & 15) | w[1] | w[2])) return 84; // 無限大、NaN、0
    const int e = packedExponent(w[0], false);
    uint32_t t = w[1] | w[2] ? 495 : 402; // 整数の桁だけなら速い
    if (e > EXACT_POWER10) t += 150 + (uint32_t)e / 4;
    return t;
}

int col882(int format) {
    switch (format) {
    case 0:
    case 4:
    case 6: return 1;
    case 1: return 2;
    case 5: return 3;
    case 2: return 4;
    default: return 5;
    }
}

// 68060 の内蔵の演算 (060UM 表 10-25)。列は FPn、Dn、(An)、#<data>。(An) 以外のメモリの形の差 (実効アドレスの列) は
// Fpu::eaAddr() が eaExtra060_ に入れ、呼ぶ側が足す。
struct Time060 {
    uint8_t fpn, dn, mem, imm;
};

bool time060(int base, Time060& t) {
    switch (base) {
    case 0x00: t = {1, 3, 1, 1}; return true;    // FMOVE
    case 0x01:                                   // FINT
    case 0x03: t = {3, 4, 3, 3}; return true;    // FINTRZ
    case 0x04: t = {68, 70, 68, 69}; return true; // FSQRT
    case 0x18:                                   // FABS
    case 0x1a: t = {1, 3, 1, 2}; return true;    // FNEG
    case 0x20:                                   // FDIV
    case 0x24: t = {37, 39, 37, 38}; return true; // FSGLDIV
    case 0x22:                                   // FADD
    case 0x23:                                   // FMUL
    case 0x27: t = {3, 5, 3, 4}; return true;    // FSGLMUL
    case 0x28: t = {3, 5, 3, 3}; return true;    // FSUB
    case 0x38: t = {1, 3, 1, 2}; return true;    // FCMP
    case 0x3a: t = {1, 3, 1, 1}; return true;    // FTST
    default: return false;                       // 060UM 表 6-11 の未実装の命令
    }
}

// 68060 の FSxxx / FDxxx (060UM 6.3.2、PRM 5 章の各命令)。基の opmode を返す。定義されていなければ -1。
int base060(int opmode) {
    switch (opmode) {
    case 0x40:
    case 0x44: return 0x00; // FSMOVE、FDMOVE
    case 0x41:
    case 0x45: return 0x04; // FSSQRT、FDSQRT
    case 0x58:
    case 0x5c: return 0x18; // FSABS、FDABS
    case 0x5a:
    case 0x5e: return 0x1a; // FSNEG、FDNEG
    case 0x60:
    case 0x64: return 0x20; // FSDIV、FDDIV
    case 0x62:
    case 0x66: return 0x22; // FSADD、FDADD
    case 0x63:
    case 0x67: return 0x23; // FSMUL、FDMUL
    case 0x68:
    case 0x6c: return 0x28; // FSSUB、FDSUB
    default: return -1;
    }
}

// 2 つのオペランドを使う演算 (FPn も入力)。
bool dyadic(int base) { return (base >= 0x20 && base <= 0x28) || base == 0x38; }

// 68060 の扱わないデータ型 (060UM 6.5.2): 非正規化数と、正規化していない拡張精度。
bool unsupportedX(uint16_t se, uint64_t m) {
    const int e = se & 0x7fff;
    // 060UM 6.3 の表: 指数 0 で J = 1 は正規化数 (扱える)、J = 0 で仮数が 0 でなければ非正規化数。
    if (e == 0) return m != 0 && !(m >> 63);
    if (e == 0x7fff) return false;
    return !(m >> 63);
}

bool unsupportedRaw(int format, const uint32_t* w) {
    switch (format) {
    case 1: return !(w[0] >> 23 & 0xff) && (w[0] & 0x7fffff);
    case 5: return !(w[0] >> 20 & 0x7ff) && ((w[0] & 0xfffff) | w[1]);
    case 2: return unsupportedX((uint16_t)(w[0] >> 16), (uint64_t)w[1] << 32 | w[2]);
    default: return false;
    }
}

// 68060 で 060SP の代わりに実行する命令 (060UM 6.5 の未実装の命令、データ型、実効アドレス) の時間。資料にない。
// エミュレータの決めごと: 実機では 060SP のソフトウェアが実行するので表がない。ゲームの速さを変えないよう、060UM
// 表 10-25 でいちばん短い FPU 命令 (FMOVE FPm,FPn の 1 クロック) と同じ固定値にする。
const uint32_t ASSIST060_TIME = 1;

// FPCR と FPSR の定義されたビット (881UM 2.2、2.3)。書いたとき、定義されていないビットは 0 にする (資料にない)。
const uint32_t FPCR_MASK = 0x0000fff0u;
const uint32_t FPSR_MASK = 0x0ffffff8u;

// 68882 の IDLE のフレームの BIU フラグ (881UM 6.4.2.2、図 6-6、表 6-4)。bit30-28 = 111 (保留の命令なし)、
// bit26 = 1 (メモリへの転送の保留なし)、bit27 = 1 で例外の保留なし、定義されていない bit15-0 は 1。
const uint32_t BIU_IDLE = 0x7400ffffu;
const uint32_t BIU_NO_EXC = 1u << 27;

} // namespace

// ---------------------------------------------------------------- 作る、リセット

Fpu::Fpu(Cpu020* cpu) : cpu_(cpu) { reset(); }

void Fpu::reset() {
    // 881UM 6.4.2.1: NULL の状態は、FP0〜FP7 が NaN、FPCR と FPSR が 0。FPIAR も 0 (2.4)。060UM 6.7 も同じ。
    for (X& r : fp_) r = defaultNan();
    fpcr_ = 0;
    fpsr_ = 0;
    fpiar_ = 0;
    nullState_ = true;
    excPending_ = false;
    excp060_ = 0;
    excOperand_ = X{0, 0};
    resetFrame882();
}

void Fpu::resetFrame882() {
    // 881UM 6.4.2.2: コマンド / 条件のレジスタの像の下の予約の語は $FFFF。内部のレジスタと例外のオペランド、
    // オペランドのレジスタの像は持っていないので 0 (資料にない)。
    for (uint32_t& w : frame882_) w = 0;
    frame882_[0] = 0x0000ffffu;
    frame882_[13] = BIU_IDLE | BIU_NO_EXC;
}

void Cpu020::opFpu(uint16_t op) {
    // 68882 をつないでいない 68030 は、コプロセッサのインターフェースのバスエラーで F ラインの例外にする
    // (881UM 6.2.6、030UM 10.5.2.2)。
    if (!is060() && !fpuEnabled030_) {
        fpu_->lineFTrap();
        return;
    }
    fpu_->execute(op);
}

void Fpu::lineFTrap() { fline(); }

// ---------------------------------------------------------------- 例外の知らせ

void Fpu::notifyUnimplemented(int vector) {
    Cpu020& c = *cpu_;
    if (c.onUnimplemented) c.onUnimplemented(c.onUnimplementedCtx, c.pc0_, c.op_, vector);
}

void Fpu::fline() {
    // 881UM 6.2.2: CPU が見つける不当な命令の語と使えない実効アドレス、6.1.11: FPU が見つける不当なコマンドの語。
    // どれも F ラインの命令の前の例外。060UM 8.2.4 の unimplemented F-line も同じベクタ 11、format $0。
    notifyUnimplemented(11);
    cpu_->noTrace_ = true;
    cpu_->lineF();
}

bool Fpu::disabled060() const { return cpu_->is060() && (cpu_->pcr_ & 2); }

void Fpu::disabledTrap(uint32_t ea) {
    // 060UM 8.2.4 の floating-point disabled: ベクタ 11、format $4、PC は次の命令、+$08 は実効アドレス (レジスタなら 0)、
    // +$0C は FPU の命令の PC。An は変えない。
    Cpu020& c = *cpu_;
    c.undoAddressRegs();
    notifyUnimplemented(11);
    c.noTrace_ = true;
    c.exception(11, 4, c.pc_, ea, c.pc0_);
}

void Fpu::unsupportedPacked(uint32_t ea) {
    // 060UM 6.5.2: パック 10 進のソースは unsupported data type、format $2、PC は次の命令。オペランドは読まない。
    // EXCP の状態にし、例外のオペランドは 0 (拡張精度にできない。資料にない)。
    Cpu020& c = *cpu_;
    c.undoAddressRegs();
    excOperand_ = X{0, 0};
    excp060_ = 0x87;
    nullState_ = false; // 060UM 6.7: unsupported data type でも EXCP の状態に入る。NULL ではない
    fpiar_ = c.pc0_;
    notifyUnimplemented(55);
    c.noTrace_ = true;
    c.exception(55, 2, c.pc_, ea);
}

void Fpu::unimplementedTrap(uint32_t ea) {
    // 060UM 6.5.1: ベクタ 11、format $2、PC は次の命令、アドレスの欄は実効アドレス。FPIAR は命令 (060SP が使う)。
    // An は命令の始めの値に戻す (資料にない。060UM 8.2.4 の disabled の場合と同じにする)。
    Cpu020& c = *cpu_;
    c.undoAddressRegs();
    fpiar_ = c.pc0_;
    notifyUnimplemented(11);
    c.noTrace_ = true;
    c.exception(11, 2, c.pc_, ea);
}

bool Fpu::takePending() {
    Cpu020& c = *cpu_;
    int vector;
    if (c.is060()) {
        // 060UM 6.7: EXCP の状態では、FSAVE のほかの FPU の命令は前の例外になる。ベクタは図 6-11 の種類から。
        if (!excp060_) return false;
        vector = 48 + (excp060_ & 7);
    } else {
        // 881UM 6.4.2.2: 保留していれば、FPSR の EXC と FPCR の ENABLE から最も優先順位の高い例外のベクタ。
        // 保留している間に FPCR / FPSR を書き換えて知らせる例外がなくなったら、保留を消して命令を続ける (資料にない)。
        if (!excPending_) return false;
        vector = excVector(enabledExceptions());
        if (!vector) {
            excPending_ = false;
            return false;
        }
    }
    c.noTrace_ = true;
    c.exception(vector, 0, c.pc0_);
    return true;
}

void Fpu::raise(uint32_t report, const X& eop) {
    // FPn に書く命令の例外を、次の命令で知らせるよう残す。
    excOperand_ = eop;
    if (cpu_->is060()) {
        excp060_ = (uint8_t)(0x80 | (excVector(report) - 48)); // 060UM 図 6-11: ベクタ 48〜55 が種類 0〜7
    } else {
        excPending_ = true;
        frame882_[9] = (uint32_t)eop.se << 16;
        frame882_[10] = (uint32_t)(eop.m >> 32);
        frame882_[11] = (uint32_t)eop.m;
    }
}

bool Fpu::bsun(int predicate) {
    // 881UM 6.1.1、060UM 6.6.1: IEEE nonaware の条件 (bit4 が 1) で NAN が立っていれば BSUN。EXC の BSUN と AEXC の
    // IOP (2.3.4) を立てる。許可されていれば、条件を見ずに命令の前の例外にする。ほかの EXC のビットは変えない
    // (PRM 5 章の FBcc / FScc など: BSUN 以外は Not Affected)。
    if (!(predicate & 0x10) || !(fpsr_ & CC_NAN)) return false;
    fpsr_ |= EXC_BSUN | 0x80;
    if (!(fpcr_ & EXC_BSUN)) return false;
    raise(EXC_BSUN, excOperand_);
    cpu_->noTrace_ = true;
    cpu_->exception(48, 0, cpu_->pc0_);
    return true;
}

void Fpu::loadFpiar() {
    // 881UM 2.4 と表 4-13 の注 1: 68882 は、BSUN のほかの例外を 1 つでも許可しているときだけ、一般の命令の前に
    // FPIAR に命令のアドレスを入れる。060UM 6.1.4 は条件を付けていないので、68060 はいつも入れる。
    if (cpu_->is060() || (fpcr_ & 0x7f00)) fpiar_ = cpu_->pc0_;
}

uint32_t Fpu::eaAddr(int mode, int reg, int size) {
    // 060UM 表 10-25 の列: (An)、(An)+、-(An)、(d16,An)、(d16,PC) は (An) と同じ。(d8,An,Xi) と (xxx).W / .L は 1 多く、
    // (bd,An,Xi) は 2 多い (FINT / FINTRZ は別。呼ぶ側で直す)。拡張語が短い形か長い形かは、読んだ語の数で見分ける
    // (短い形は 1 語。長い形でも 1 語のもの (bd も od もない) は短い形として数える)。表の注のメモリ間接の +2 は、
    // FPU から拡張語の中身を見る手段がないので足さない (資料にない。決めごと。メモリ間接では表より 2 少ない)。
    Cpu020& c = *cpu_;
    const uint32_t pc0 = c.pc_;
    const uint32_t a = c.xeaAddr(mode, reg, size);
    eaExtra060_ = 0;
    eaFull060_ = false;
    if (mode == 6 || (mode == 7 && reg == 3)) {
        eaFull060_ = c.pc_ - pc0 > 2;
        eaExtra060_ = eaFull060_ ? 2 : 1;
    } else if (mode == 7 && (reg == 0 || reg == 1)) {
        eaExtra060_ = 1;
    }
    return a;
}

// FPU が自分で行う命令の語の読み込みとオペランドの読み書き。68882 の時間から引く分を数える (addCycles)。
uint16_t Fpu::fetch16() {
    acc16_++;
    return cpu_->xfetch16();
}
uint32_t Fpu::fetch32() {
    acc32_++;
    return cpu_->xfetch32();
}
uint8_t Fpu::read8(uint32_t a) {
    acc16_++;
    return cpu_->xread8(a);
}
uint16_t Fpu::read16(uint32_t a) {
    acc16_++;
    return cpu_->xread16(a);
}
uint32_t Fpu::read32(uint32_t a) {
    acc32_++;
    return cpu_->xread32(a);
}
void Fpu::write8(uint32_t a, uint8_t v) {
    acc16_++;
    cpu_->xwrite8(a, v);
}
void Fpu::write16(uint32_t a, uint16_t v) {
    acc16_++;
    cpu_->xwrite16(a, v);
}
void Fpu::write32(uint32_t a, uint32_t v) {
    acc32_++;
    cpu_->xwrite32(a, v);
}

void Fpu::addCycles(uint32_t c882, uint32_t c060) {
    // 境目の文書 6 章: 68882 は fpuCost_、68060 は unit060_ を掛けて足す (機種でないほうは 0)。
    // 68882 (境目の文書 6.1、main の判断): 881UM 8.5 の表の値は 0 ウェイトの 68020 での命令全体の時間で、命令の語の
    // 読み込みとオペランドの転送を含む。呼び出し側は FPU の読み書きごとに 0 ウェイトの時間 (16 ビット以下は
    // zeroWaitSub16()、32 ビットは zeroWaitSub32()。境目の文書 4.2) を足すので、その分を表の値から引く。xeaAddr() が
    // 足す分 (拡張語など) は引かない。表 8-1 の実効アドレスの時間はこちらでは足さず、xeaAddr() が足す分をそのまま
    // その代わりとする (決めごと)。このため (An)+ と -(An) のように表 8-1 では同じ形でも、合計が少し違うことがある。
    Cpu020& c = *cpu_;
    c.sub_ += (uint64_t)c060 * c.unit060_;
    if (!c.is060()) {
        const uint64_t add = (uint64_t)c882 * c.fpuCost_;
        const uint64_t bus = (uint64_t)acc16_ * (uint64_t)c.zeroWaitSub16() + (uint64_t)acc32_ * (uint64_t)c.zeroWaitSub32();
        c.sub_ += add > bus ? add - bus : 0;
    }
    acc16_ = acc32_ = 0;
}

// ---------------------------------------------------------------- 命令の振り分け

void Fpu::execute(uint16_t op) {
    acc16_ = 1; // 操作の語 (CPU が読んだもの。表の値に含まれる)
    acc32_ = 0;
    // 操作の語の bit8-6 (030UM 10.2、881UM 4.7): 000 一般、001 FScc / FDBcc / FTRAPcc、010 / 011 FBcc、100 FSAVE、
    // 101 FRESTORE。110 と 111 は CPU が F ラインの例外にする (030UM 10.5.2.2)。
    switch (op >> 6 & 7) {
    case 0: general(op); break;
    case 1: conditional(op); break;
    case 2:
    case 3: branch(op); break;
    case 4: save(op); break;
    case 5: restore(op); break;
    default: fline(); break;
    }
}

void Fpu::general(uint16_t op) {
    const uint16_t cmd = fetch16();
    switch (cmd >> 13) {
    case 0: // FPm を使う演算
    case 2: // <ea> を使う演算、FMOVECR
        if ((cmd >> 13) == 2 && (cmd >> 10 & 7) == 7) moveConstant(op, cmd);
        else arithmetic(op, cmd);
        break;
    case 3: moveOut(op, cmd); break;
    case 4:
    case 5: moveControl(op, cmd); break;
    case 6:
    case 7: moveMultiple(op, cmd); break;
    default:
        // opclass 001 は定義されていない (881UM 表 4-11)。68882 は保留の例外を先に知らせる (6.1.11)。
        if (!cpu_->is060() && takePending()) return;
        fline();
        break;
    }
}

// ---------------------------------------------------------------- 演算 (opclass 000 / 010)

void Fpu::arithmetic(uint16_t op, uint16_t cmd) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const bool fromMem = (cmd >> 13) == 2;
    const int opmode = cmd & 0x7f;
    const int rx = cmd >> 10 & 7; // FPm、またはオペランドの形 (881UM 表 4-14)
    const int n = cmd >> 7 & 7;
    const int mode = op >> 3 & 7, reg = op & 7;

    // 命令の語の確かめ。68882 は保留の例外を先に知らせる (881UM 6.1.11)。
    if (!is060 && takePending()) return;
    int base = -1;
    bool forced = false;
    if (opmode < 0x40) {
        base = canonicalOpmode(opmode);
        // 68060 では、881UM 表 4-13 の注 3 の重複した opmode は定義されていないものとして F ライン (資料にない。決めごと)。
        if (is060 && base != opmode) base = -1;
    }
    else if (is060) {
        base = base060(opmode);
        forced = true;
    }
    unsigned allowed = 0;
    if (fromMem) {
        // 881UM 表 4-14: B / W / L / S はデータ、X / P / D はメモリ。
        allowed = (rx == 2 || rx == 3 || rx == 5) ? EA_MEMORY : EA_DATA;
    }
    if (base < 0 || (fromMem && !(modeBit(mode, reg) & allowed))) {
        fline(); // 881UM 表 4-13 の注 2 ($40〜$7F)、6.2.2 (使えない実効アドレス)
        return;
    }
    Time060 t060{0, 0, 0, 0};
    const bool native060 = is060 && time060(base, t060);
    const int fmt = fromMem ? rx : -1;
    const bool imm = fromMem && mode == 7 && reg == 4;

    if (is060) {
        if (disabled060()) {
            uint32_t ea = 0;
            if (fromMem && mode >= 2 && !imm) {
                ea = eaAddr(mode, reg, operandSize(fmt));
                // 060UM 8.2.4: -(An) の拡張精度は An-4。パック 10 進も同じ 12 バイトなので同じに扱う (資料にない)。
                if (mode == 4 && operandSize(fmt) == 12) ea += 8;
            } else if (imm) {
                for (int i = 0; i < (fmt == 6 || fmt == 4 ? 1 : operandSize(fmt) / 2); i++) fetch16();
            }
            disabledTrap(ea);
            return;
        }
        if (takePending()) return;
        // 060UM 6.5.3: 拡張精度とパック 10 進のイミディエイトは unimplemented effective address。FPIAR は変えない。
        if (imm && (fmt == 2 || fmt == 3) && !c.assist060(60)) {
            notifyUnimplemented(60);
            c.noTrace_ = true;
            c.exception(60, 0, c.pc0_);
            return;
        }
    }
    // ソースを読む。メモリを読み終えるまで状態は変えない (NULL を抜けるのと FPIAR も、例外の検査のあと)。
    uint32_t w[3] = {0, 0, 0};
    uint32_t ea = 0;
    if (fromMem) {
        const int size = operandSize(fmt);
        if (mode == 0) {
            const uint32_t d = c.d_[reg];
            w[0] = fmt == 6 ? d << 24 : fmt == 4 ? d << 16 : d;
        } else if (imm) {
            // PRM 2.2.12: バイトは語の下位、語は 1 語、ロングと単精度は 2 語、倍精度は 4 語、X と P は 6 語。
            if (fmt == 6) w[0] = (uint32_t)fetch16() << 24;
            else if (fmt == 4) w[0] = (uint32_t)fetch16() << 16;
            else
                for (int i = 0; i < size / 4; i++) w[i] = fetch32();
        } else {
            ea = eaAddr(mode, reg, size);
            if (is060) {
                // 060SP なしの format $2 (M68060 Software Package の動作。main の判断で資料に数える): オペランドは
                // 読まない。An は変えず、積む実効アドレスは (An)+ なら An、-(An) なら X と P は An - 4 (本当の番地より
                // 8 大きい)、ほかの大きさは本当の番地。ソースがパック 10 進なら、実装していない命令でもベクタ 55
                // (060SP はどちらの入口でも扱える。資料にない。決めごと)。
                const uint32_t frameEa = (mode == 4 && size == 12) ? ea + 8 : ea;
                if (fmt == 3 && !c.assist060(55)) {
                    unsupportedPacked(frameEa);
                    return;
                }
                if (!native060 && fmt != 3 && !c.assist060(11)) {
                    unimplementedTrap(frameEa);
                    return;
                }
            }
            if (size == 1) w[0] = (uint32_t)read8(ea) << 24;
            else if (size == 2) w[0] = (uint32_t)read16(ea) << 16;
            else
                for (int i = 0; i < size / 4; i++) w[i] = read32(ea + 4 * i);
        }
    }

    // 68060 の未実装の命令 (060UM 6.5.1、表 6-11) と扱わないデータ型 (6.5.2)。
    bool assisted = false;
    if (is060 && !native060) {
        if (fmt != 3 && !c.assist060(11)) {
            unimplementedTrap(ea);
            return;
        }
        assisted = true;
    }
    if (is060 && native060) {
        const bool packed = fmt == 3;
        const bool srcBad = fromMem ? unsupportedRaw(fmt, w) : unsupportedX(fp_[rx].se, fp_[rx].m);
        const bool dstBad = dyadic(base) && unsupportedX(fp_[n].se, fp_[n].m);
        if ((srcBad || dstBad) && !c.assist060(55)) {
            // 060UM 6.5.2: 非正規化数などは format $0、PC は次の命令 (060UM 8.2.4)。EXCP の状態にし、例外の
            // オペランドはその値。An は命令の始めに戻す (資料にない)。パック 10 進は上で読む前に扱った。
            Ctx tmp = ctx();
            excOperand_ = srcBad ? (fromMem ? loadOperand(fmt, w, tmp) : fp_[rx]) : fp_[n];
            excp060_ = 0x87;
            nullState_ = false; // 060UM 6.7: EXCP の状態は NULL ではない
            fpiar_ = c.pc0_;
            c.undoAddressRegs();
            notifyUnimplemented(55);
            c.noTrace_ = true;
            c.exception(55, 0, c.pc_);
            return;
        }
        if (packed) assisted = true;
    }

    // 060UM 6.7: NULL を抜けるのは実装した命令を実行したとき。FPIAR は 881UM 2.4。
    nullState_ = false;
    loadFpiar();

    // 計算する。FPSR の条件コードと EXC のバイトは命令の始めに消す (881UM 2.3.3)。商と AEXC は残す。
    const uint32_t ccBefore = fpsr_ & 0x0f000000u;
    const X saveDst = fp_[n];
    const int cosReg = opmode & 7;
    const X saveCos = fp_[cosReg];
    fpsr_ &= 0x00ff00ffu;
    Ctx cx = ctx();
    cx.hw882 = !is060;
    const X src = fromMem ? loadOperand(fmt, w, cx) : fp_[rx];
    uint32_t cc = 0;
    if (forced) {
        cx.prec = (opmode & 4) ? PREC_D : PREC_S; // 060UM 6.3.2: bit2 が 1 なら倍精度、0 なら単精度
        arithPrec(base, src, n, cx, cc);
    } else {
        bool setCc;
        arith(opmode, src, n, cx, cc, setCc);
    }
    fpsr_ |= cc | (cx.exc & 0xff00);
    accrue();

    // 例外。
    uint32_t report = enabledExceptions();
    uint32_t nonmask = 0;
    if (is060) {
        // 060UM 6.6.4 / 6.6.5: OVFL と UNFL は許可していなくても例外で、FPn は変えない (060SP が直す)。060SP の代わりを
        // するなら 68882 と同じ。
        if ((fpsr_ & EXC_OVFL) && !c.assist060(53)) nonmask |= EXC_OVFL;
        if ((fpsr_ & EXC_UNFL) && !c.assist060(51)) nonmask |= EXC_UNFL;
        // 060UM 6.6.5: 乗算の結果が指数 $0000 の正規化された数なら、誤ってアンダーフローの例外にする。
        if (base == 0x23 && !(fp_[n].se & 0x7fff) && (fp_[n].m >> 63) && !c.assist060(51)) {
            fpsr_ |= EXC_UNFL;
            nonmask |= EXC_UNFL;
            if (!(cx.exc & EXC_UNFL)) cx.eop = fp_[n];
        }
        report |= nonmask;
    }
    // 060UM C.3.2.3.3: 許可した INEX だけを知らせるとき、68060 はフレームに拡張精度にしたソースを入れ、FPn に書かない。
    // FPn の既定の結果は 060SP が書く (6.6.7.2 は 060SP が書いたあとの説明)。C.3.2.3.3 が書かないとしているのは、メモリか
    // Dn から読む演算 (opclass 2) だけだが、本物の 060SP はレジスタ間の演算 (opclass 0) でも FPn の前の値から計算し直す。
    // 先に書くと演算が 2 回になる (tests/x68k/boot_060turbo_inex.sh で確かめた)。
    // OVFL か UNFL も立っているときは、先に起きるその例外の処理が結果を書いている (C.3.2.3.1)。
    // 060SP の代わりをするときと、命令そのものを代わりに実行したとき (C.3.2.4.2) は、結果を書く。
    bool inexact060 = false;
    if (is060 && !assisted && report && excVector(report) == 49 && !(fpsr_ & (EXC_OVFL | EXC_UNFL)) && !c.assist060(49)) {
        inexact060 = true;
        cx.eop = src;
    }
    if ((report & (EXC_SNAN | EXC_OPERR | EXC_DZ)) || nonmask || inexact060) {
        // 881UM 6.1.2 / 6.1.3 / 6.1.6、060UM 6.6.2〜6.6.6: FPn を変えない (FSINCOS はもう 1 つも)。条件コードも
        // 命令の前のまま。
        fp_[n] = saveDst;
        if ((base & 0x78) == 0x30) fp_[cosReg] = saveCos;
        fpsr_ = (fpsr_ & ~0x0f000000u) | ccBefore;
    }
    if (report) raise(report, cx.eop);

    // 時間。
    if (is060 && !assisted) {
        uint32_t t = !fromMem ? t060.fpn : mode == 0 ? t060.dn : imm ? t060.imm : t060.mem;
        if (fromMem && mode >= 2 && !imm) {
            // 実効アドレスの列。FINT / FINTRZ は (d8,An,Xi) と (xxx) が (An) と同じで、(bd,An,Xi) だけ 2 多い。
            if (base == 0x01 || base == 0x03) t += eaFull060_ ? 2 : 0;
            else t += eaExtra060_;
        }
        if (fmt == 0 || fmt == 4 || fmt == 6) t += 3; // 060UM 表 10-25 の注
        if (fmt == 2) t += 2;
        if (fmt == 5 && imm) t += 1;
        addCycles(0, t);
    } else {
        uint32_t t = kTime882[canonicalOpmode(base)].col[fromMem ? col882(fmt) : 0];
        // パック 10 進は、FMOVE.P の読み込みの時間に、表のほかの演算との差を足す
        if (fromMem && fmt == 3) t += packedInTime882(w) - kTime882[0].col[5];
        if (fromMem && mode == 0) t -= 5; // 881UM 表 8-3 の注 ****
        addCycles(t, ASSIST060_TIME);
    }
}

// ---------------------------------------------------------------- FMOVECR (opclass 010、形 111)

void Fpu::moveConstant(uint16_t op, uint16_t cmd) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    if (!is060 && takePending()) return;
    if (is060) {
        // 実効アドレスの欄が 0 でない FMOVECR は F ライン (format $0)。060FPSP の入口の動きから決めた (資料にない)。
        if (op & 0x3f) {
            fline();
            return;
        }
        if (disabled060()) {
            disabledTrap(0);
            return;
        }
        if (takePending()) return;
        // 060UM 表 6-11。オフセット $40 以上も同じく実装していない命令 (format $2) とする。060FPSP の入口の動きから
        // 決めた (060FPSP は実効アドレスの欄が 0 の FMOVECR をオフセットで分けずに、この入口で受ける。資料にない)。
        if (!c.assist060(11)) {
            unimplementedTrap(0);
            return;
        }
    } else if (cmd & 0x40) {
        fline(); // 68882 のオフセット $40〜$7F は F ライン例外 (X68030 Compact の MC68882 の実測、2026-12-25)
        return;
    }
    nullState_ = false;
    loadFpiar();
    const int n = cmd >> 7 & 7;
    Ctx cx = ctx();
    if (is060) fmovecr(cmd & 0x7f, n, cx); // 条件コードと EXC を書く
    else fmovecr882(cmd & 0x3f, n, cx);
    accrue();
    const uint32_t report = enabledExceptions();
    if (report) raise(report, cx.eop);
    addCycles(32, ASSIST060_TIME); // 881UM 表 8-3 の FMOVECR。68060 は 060SP の代わり
}

// ---------------------------------------------------------------- FMOVE FPn,<ea> (opclass 011)

void Fpu::moveOut(uint16_t op, uint16_t cmd) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const int fmt = cmd >> 10 & 7; // 881UM 表 4-15
    const int n = cmd >> 7 & 7;
    const int mode = op >> 3 & 7, reg = op & 7;
    const bool memOnly = fmt == 2 || fmt == 3 || fmt == 5 || fmt == 7;
    const unsigned allowed = memOnly ? EA_MEM_ALT : EA_DATA_ALT;

    if (!is060 && takePending()) return;
    if (!(modeBit(mode, reg) & allowed)) {
        fline();
        return;
    }
    const int size = operandSize(fmt);
    if (is060) {
        if (disabled060()) {
            uint32_t ea = 0;
            if (mode != 0) {
                ea = eaAddr(mode, reg, size);
                if (mode == 4 && size == 12) ea += 8; // 上の読み込みと同じ (パック 10 進も。資料にない)
            }
            disabledTrap(ea);
            return;
        }
        if (takePending()) return;
    }

    // k ファクタ (881UM 表 4-16): 011 は命令の中、111 は Dn の下位 7 ビット。
    int k = 0;
    if (fmt == 3) k = cmd & 0x7f;
    else if (fmt == 7) k = (int)(c.d_[cmd >> 4 & 7] & 0x7f);

    const uint32_t ea = mode == 0 ? 0 : eaAddr(mode, reg, size);
    const X src = fp_[n];
    // 68060 で 060SP なしのとき、FMOVE OUT の format $3 の例外 (M68060 Software Package の動作。main の判断で資料に
    // 数える): X と P で (An)+ / -(An) なら An は変えず、積む実効アドレスは (An)+ なら An、-(An) なら An - 4 (本当の
    // 書き先より 8 大きい。060UM 8.2.4 と同じ形)。ほかの大きさは An を普通に進め、積むのは本当の書き先。
    // 許可した SNAN / OPERR でも、ハードウェアは結果を書かない。060UM 6.6.2.2 / 6.6.3.2 は書いてから例外としているが、
    // 060UM C.3.2.3.2 に「68060 は既定の結果を書かずに例外にし、書くのは 060FPSP のハンドラ」とあるので、こちらに従う。
    auto trap060 = [&](int vector) {
        c.noTrace_ = true;
        if (size == 12 && (mode == 3 || mode == 4)) {
            c.undoAddressRegs();
            c.exception(vector, 3, c.pc_, mode == 4 ? ea + 8 : ea);
        } else {
            c.exception(vector, 3, c.pc_, ea);
        }
    };
    bool assisted = false;
    if (is060) {
        const bool packed = fmt == 3 || fmt == 7;
        const bool bad = unsupportedX(src.se, src.m);
        if ((packed || bad) && !c.assist060(55)) {
            // 060UM 6.5.2: 非正規化数などは FMOVE OUT では format $3。パック 10 進は向きによらず format $2 で、
            // An と実効アドレスは読み込みの側の format $2 と同じ規則 (An は変えず、-(An) は An - 4)。
            if (packed) {
                unsupportedPacked(mode == 4 ? ea + 8 : ea);
                return;
            }
            excOperand_ = src;
            excp060_ = 0x87;
            nullState_ = false; // 060UM 6.7: EXCP の状態は NULL ではない
            fpiar_ = c.pc0_;
            notifyUnimplemented(55);
            trap060(55);
            return;
        }
        assisted = packed;
    }

    Ctx cx = ctx();
    cx.hw882 = !is060;
    uint32_t w[3] = {0, 0, 0};
    storeOperand(src, fmt, k, cx, w);
    // 例外のオペランド: OVFL / UNFL は storeOperand が入れる。SNAN / OPERR はソースを拡張精度のまま (060UM 6.6.2.2、
    // 6.6.3.2: FMOVE OUT でも FSAVE のフレームは拡張精度にしたソースを持つ)。
    if ((cx.exc & (EXC_SNAN | EXC_OPERR)) && !(cx.exc & (EXC_OVFL | EXC_UNFL))) cx.eop = src;
    if (is060) {
        // 許可した例外 (と 060UM 6.6 の OVFL / UNFL) で 060SP がなければ、書かずに format $3 (上の注釈)。
        uint32_t report = (cx.exc & 0xff00) & (fpcr_ & 0xff00);
        if ((cx.exc & EXC_OVFL) && !c.assist060(53)) report |= EXC_OVFL;
        if ((cx.exc & EXC_UNFL) && !c.assist060(51)) report |= EXC_UNFL;
        const int vector = report ? excVector(report) : 0;
        if (vector && !c.assist060(vector)) {
            nullState_ = false; // EXCP の状態にする (060UM 6.7)
            loadFpiar();
            fpsr_ = (fpsr_ & ~0x0000ff00u) | (cx.exc & 0xff00);
            accrue();
            if (vector == 49) cx.eop = src; // 060UM C.3.2.3.3: フレームは拡張精度にしたソースを持つ
            raise(report, cx.eop);
            trap060(vector);
            return;
        }
    }
    if (mode == 0) {
        uint32_t& d = c.d_[reg];
        if (size == 1) d = (d & 0xffffff00u) | w[0] >> 24;
        else if (size == 2) d = (d & 0xffff0000u) | w[0] >> 16;
        else d = w[0];
    } else if (size == 1) {
        write8(ea, (uint8_t)(w[0] >> 24));
    } else if (size == 2) {
        write16(ea, (uint16_t)(w[0] >> 16));
    } else {
        for (int i = 0; i < size / 4; i++) write32(ea + 4 * i, w[i]);
    }
    // 書いてから NULL を抜けて FPIAR と FPSR を変える (先頭の「やり直し」)。
    nullState_ = false;
    loadFpiar();
    // PRM 5 章の FMOVE (Register-to-Memory): 条件コードと商は変えない。EXC は命令の始めに消して、立ったものを入れる。
    fpsr_ = (fpsr_ & ~0x0000ff00u) | (cx.exc & 0xff00);
    accrue();

    // 時間 (881UM 表 8-3 の FMOVE to memory、060UM 表 10-25 の FMOVE FPy,<ea>)。
    {
        uint32_t t882;
        switch (fmt) {
        case 1: t882 = 38; break;
        case 5: t882 = 44; break;
        case 2: t882 = 50; break;
        case 3:
        case 7: t882 = packedOutTime882(src, k, w[0]); break; // k が Dn にあっても、測った時間は変わらない
        default: t882 = 110; break;
        }
        if (mode == 0) t882 -= 2; // 表 8-3 の注 ****
        uint32_t t060 = mode == 0 ? 3 : 1 + eaExtra060_;
        if (fmt == 0 || fmt == 4 || fmt == 6) t060 += 3;
        if (fmt == 2) t060 += 2;
        addCycles(t882, assisted ? ASSIST060_TIME : t060);
    }

    uint32_t report = enabledExceptions();
    if (is060) {
        if ((fpsr_ & EXC_OVFL) && !c.assist060(53)) report |= EXC_OVFL;
        if ((fpsr_ & EXC_UNFL) && !c.assist060(51)) report |= EXC_UNFL;
    }
    if (!report) return;
    // 881UM 6.1: メモリと Dn に書く命令は、書いてから命令の途中の例外 (030UM 図 10-43、format $9)。
    // 060UM 6.6: 命令の後の例外 (format $3、PC は次の命令、+$08 は実効アドレス。Dn なら 0)。
    raise(report, cx.eop);
    c.noTrace_ = true;
    const int vector = excVector(report);
    if (is060) c.exception(vector, 3, c.pc_, ea); // 060SP の代わりに実行したあと: 書いて、本当の番地
    else c.exception(vector, 9, c.pc_, c.pc0_, ea);
}

// ---------------------------------------------------------------- FMOVE / FMOVEM の制御レジスタ (opclass 100 / 101)

void Fpu::moveControl(uint16_t op, uint16_t cmd) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const bool toMem = cmd & 0x2000;
    int list = cmd >> 10 & 7;
    if (list == 0) list = 1; // 881UM 表 4-17 の注 2: 000 は 001 (FPIAR だけ) と同じ
    const int count = (list & 1) + (list >> 1 & 1) + (list >> 2 & 1);
    const int mode = op >> 3 & 7, reg = op & 7;
    // 881UM 表 4-17: 1 つなら FPIAR は何でも (書き出しは可変)、FPCR / FPSR はデータ (書き出しはデータ可変)。
    // 2 つ以上はメモリ (書き出しはメモリ可変)。
    unsigned allowed;
    if (count == 1) allowed = list == 1 ? (toMem ? EA_ALTERABLE : EA_ANY) : (toMem ? EA_DATA_ALT : EA_DATA);
    else allowed = toMem ? EA_MEM_ALT : EA_MEMORY;
    if (!(modeBit(mode, reg) & allowed)) {
        fline();
        return;
    }
    const bool imm = mode == 7 && reg == 4;
    if (is060) {
        if (disabled060()) {
            uint32_t ea = 0;
            if (imm)
                for (int i = 0; i < count; i++) fetch32();
            else if (mode >= 2) ea = eaAddr(mode, reg, 4 * count);
            disabledTrap(ea);
            return;
        }
        if (takePending()) return;
        // 060UM 6.5.3: 2 つ以上の制御レジスタへのイミディエイト。
        if (imm && count > 1 && !c.assist060(60)) {
            notifyUnimplemented(60);
            c.noTrace_ = true;
            c.exception(60, 0, c.pc0_);
            return;
        }
    }
    // 881UM 2.3.3、2.4: この命令は FPSR の EXC と FPIAR を変えず、68882 の保留も知らせない (6.4.2.2)。NULL を抜けるのは
    // 読み書きのあと (先頭の「やり直し」)。

    // 並びは FPCR、FPSR、FPIAR (881UM 4.5 の FMOVEM、PRM 5 章)。メモリでは小さいアドレスから。
    uint32_t* regs[3];
    int k = 0;
    if (list & 4) regs[k++] = &fpcr_;
    if (list & 2) regs[k++] = &fpsr_;
    if (list & 1) regs[k++] = &fpiar_;
    uint32_t v[3] = {0, 0, 0};
    if (toMem) {
        for (int i = 0; i < count; i++) v[i] = *regs[i];
        if (mode == 0) c.d_[reg] = v[0];
        else if (mode == 1) c.a_[reg] = v[0];
        else {
            const uint32_t ea = eaAddr(mode, reg, 4 * count);
            for (int i = 0; i < count; i++) write32(ea + 4 * i, v[i]);
        }
    } else {
        if (mode == 0) v[0] = c.d_[reg];
        else if (mode == 1) v[0] = c.a_[reg];
        else if (imm)
            for (int i = 0; i < count; i++) v[i] = fetch32();
        else {
            const uint32_t ea = eaAddr(mode, reg, 4 * count);
            for (int i = 0; i < count; i++) v[i] = read32(ea + 4 * i);
        }
        for (int i = 0; i < count; i++) {
            if (regs[i] == &fpcr_) fpcr_ = v[i] & FPCR_MASK;
            else if (regs[i] == &fpsr_) fpsr_ = v[i] & FPSR_MASK;
            else fpiar_ = v[i];
        }
    }

    nullState_ = false;

    // 時間 (881UM 表 8-6 の Best Case と注の 68882 の 2 クロック、060UM 表 10-25)。
    uint32_t t882, t060;
    if (count == 1) {
        if (mode <= 1) t882 = toMem ? 29 : 26;
        else if (imm) t882 = 30;
        else t882 = 31;
        t060 = toMem ? (mode <= 1 ? 4 : 2) : (mode <= 1 ? 8 : imm ? 7 : 6);
        if (mode >= 2 && !imm) t060 += eaExtra060_; // 実効アドレスの列
    } else {
        t882 = (imm ? 24 : 25) + 6 * count;
        t060 = toMem ? 5 : 7;
    }
    addCycles(t882 + 2, t060);
}

// ---------------------------------------------------------------- FMOVEM.X (opclass 110 / 111)

void Fpu::moveMultiple(uint16_t op, uint16_t cmd) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const bool toMem = cmd & 0x2000;
    const int mmode = cmd >> 11 & 3; // 881UM 4.7.1.6 の mode: bit1 が並び、bit0 が Dn の動的なリスト
    const bool dynamic = mmode & 1;
    const int mode = op >> 3 & 7, reg = op & 7;
    // 881UM 表 4-18: メモリから読むのは (An)+ か制御、書くのは -(An) か制御可変。
    const unsigned allowed = toMem ? (M_PRE | EA_CONTROL_ALT) : (M_POST | EA_CONTROL);
    if (!(modeBit(mode, reg) & allowed)) {
        fline();
        return;
    }
    if (is060) {
        if (disabled060()) {
            const uint32_t list = dynamic ? (c.d_[cmd >> 4 & 7] & 0xff) : (cmd & 0xff);
            int cnt = 0;
            for (int i = 0; i < 8; i++) cnt += list >> i & 1;
            uint32_t ea = eaAddr(mode, reg, 12 * cnt);
            if (mode == 4 && cnt) ea = ea + 12 * cnt - 4; // 060UM 8.2.4: -(An) の拡張精度は An-4
            disabledTrap(ea);
            return;
        }
        if (takePending()) return;
        if (dynamic && !c.assist060(60)) { // 060UM 6.5.3
            notifyUnimplemented(60);
            c.noTrace_ = true;
            c.exception(60, 0, c.pc0_);
            return;
        }
    }
    // リストは上のビットから見る。mode の bit1 が 0 なら bit7 が FP7 (FP7 から FP0 の順)、1 なら bit7 が FP0。
    const uint32_t list = dynamic ? (c.d_[cmd >> 4 & 7] & 0xff) : (cmd & 0xff);
    int order[8];
    int cnt = 0;
    for (int b = 7; b >= 0; b--)
        if (list >> b & 1) order[cnt++] = (mmode & 2) ? 7 - b : b;
    // アドレス: -(An) なら最初に送るレジスタがいちばん上 (030UM 10.4 の transfer multiple coprocessor registers の
    // 予め減らす形)、それ以外は最初のレジスタがいちばん下。並びと実効アドレスの形が合わないとき (881UM 表 4-18 の
    // 注 1 と 4.7.1.6 の NOTE の「予期しない結果」) も、この同じ決まりで動かす (資料にない)。
    const uint32_t ea = eaAddr(mode, reg, 12 * cnt);
    const bool down = mode == 4;
    if (toMem) {
        for (int i = 0; i < cnt; i++) {
            const X& r = fp_[order[i]];
            const uint32_t a = down ? ea + 12 * (cnt - 1 - i) : ea + 12 * i;
            write32(a, (uint32_t)r.se << 16);
            write32(a + 4, (uint32_t)(r.m >> 32));
            write32(a + 8, (uint32_t)r.m);
        }
    } else {
        X tmp[8];
        for (int i = 0; i < cnt; i++) {
            const uint32_t a = down ? ea + 12 * (cnt - 1 - i) : ea + 12 * i;
            const uint32_t w0 = read32(a), w1 = read32(a + 4), w2 = read32(a + 8);
            tmp[i] = X{(uint16_t)(w0 >> 16), (uint64_t)w1 << 32 | w2};
        }
        for (int i = 0; i < cnt; i++) fp_[order[i]] = tmp[i]; // 881UM 4.7.1.6: ビットの並びのまま
    }

    nullState_ = false; // 読み書きのあと (先頭の「やり直し」)

    // 時間 (881UM 表 8-6 の Best Case と 68882 の 2 クロック、060UM 表 10-25)。
    uint32_t t882;
    if (toMem) t882 = (dynamic ? 49 : 35) + 25 * cnt;
    else t882 = (dynamic ? 47 : 33) + 31 * cnt;
    addCycles(t882 + 2, dynamic ? ASSIST060_TIME : 1 + eaExtra060_ + 3 * cnt); // 68060 の動的なリストは 060SP の代わり
}

// ---------------------------------------------------------------- FScc、FDBcc、FTRAPcc (881UM 4.7.2、表 4-19)

void Fpu::conditional(uint16_t op) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const int mode = op >> 3 & 7, reg = op & 7;
    enum { SCC, DBCC, TRAPCC } kind = SCC;
    int trapWords = 0;
    if (mode == 1) kind = DBCC;
    else if (mode == 7 && reg >= 2) {
        // 111 010 / 011 / 100 は FTRAPcc、111 101〜111 は定義されていない (表 4-19)。111 000 / 001 は FScc の
        // (xxx).W / (xxx).L (PRM 5 章の FScc。881UM 表 4-19 は「定義されていない」としているが、PRM の表に従う)。
        if (reg > 4) {
            fline();
            return;
        }
        kind = TRAPCC;
        trapWords = reg == 2 ? 1 : reg == 3 ? 2 : 0;
    }
    const uint16_t cmd = fetch16();
    if (!is060 && takePending()) return;
    if (is060) {
        if (disabled060()) {
            uint32_t ea = 0;
            if (kind == DBCC) fetch16();
            else if (kind == TRAPCC)
                for (int i = 0; i < trapWords; i++) fetch16();
            else if (mode != 0) ea = eaAddr(mode, reg, 1);
            disabledTrap(ea);
            return;
        }
        if (takePending()) return;
        if (!c.assist060(11)) { // 060UM 表 6-11: FScc、FDBcc、FTRAPcc は未実装
            uint32_t ea = 0;
            if (kind == DBCC) fetch16();
            else if (kind == TRAPCC)
                for (int i = 0; i < trapWords; i++) fetch16();
            else if (mode != 0) ea = eaAddr(mode, reg, 1);
            unimplementedTrap(ea);
            return;
        }
    }
    // 拡張語を先に読み、FScc はメモリに書いてから NULL を抜けて FPSR の BSUN を立てる (先頭の「やり直し」)。BSUN を
    // 許可していて命令の前の例外になるときは、拡張語のほかは何も読み書きしない。
    const uint32_t base = c.pc_; // FDBcc の分岐の基は変位の語のアドレス
    int16_t disp = 0;
    if (kind == DBCC) disp = (int16_t)fetch16();
    else if (kind == TRAPCC)
        for (int i = 0; i < trapWords; i++) fetch16();
    if ((cmd & 0x10) && (fpsr_ & CC_NAN) && (fpcr_ & EXC_BSUN)) {
        nullState_ = false;
        bsun(cmd);
        return;
    }
    const bool t = cond881(cmd);
    if (kind == SCC && mode != 0) write8(eaAddr(mode, reg, 1), t ? 0xff : 0x00);
    nullState_ = false;
    bsun(cmd); // BSUN は許可されていないので、FPSR を立てるだけ

    // 時間は 881UM 表 8-7 の Best Case (68060 で 060SP の代わりをするときも同じ値。資料にない)。
    uint32_t time;
    if (kind == DBCC) {
        // 881UM 4.7.2: 偽なら Dn.W を 1 減らし、-1 でなければ分岐。
        if (t) time = 18;
        else {
            const uint16_t cnt = (uint16_t)(c.d_[reg] - 1);
            c.d_[reg] = (c.d_[reg] & 0xffff0000u) | cnt;
            if (cnt == 0xffff) time = 22;
            else {
                time = 18;
                addCycles(time, ASSIST060_TIME);
                c.xjumpTo(base + (int32_t)disp);
                return;
            }
        }
    } else if (kind == TRAPCC) {
        const uint32_t takenTime[3] = {36, 38, 40}, notTime[3] = {16, 18, 20};
        time = t ? takenTime[trapWords] : notTime[trapWords];
        addCycles(time, ASSIST060_TIME);
        if (t) {
            c.noTrace_ = true;
            c.trapFormat2(7); // 881UM 6.2.1: ベクタ 7、format $2
        }
        return;
    } else if (mode == 0) {
        c.d_[reg] = (c.d_[reg] & 0xffffff00u) | (t ? 0xff : 0x00);
        time = 16; // 表 8-7
    } else {
        // 表 8-7: (An)+ / -(An) は 18 で、注 * のとおり条件が偽なら 1 少ない。ほかのメモリは 16。
        time = (mode == 3 || mode == 4) ? (t ? 18 : 17) : 16;
    }
    addCycles(time, ASSIST060_TIME); // 68060 の FScc、FDBcc は 060SP の代わり
}

// ---------------------------------------------------------------- FBcc (881UM 4.7.3)

void Fpu::branch(uint16_t op) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    // 変位は操作の語のすぐ後。分岐の基は変位の語のアドレス (PRM 5 章の FBcc)。bit6 が 1 なら 32 ビット。
    const uint32_t base = c.pc_;
    const int32_t disp = (op & 0x40) ? (int32_t)fetch32() : (int16_t)fetch16();
    if (!is060 && takePending()) return;
    if (is060) {
        if (disabled060()) {
            disabledTrap(0);
            return;
        }
        if (takePending()) return;
    }
    nullState_ = false;
    if (bsun(op)) return;
    const bool t = cond881(op);
    // 時間: 881UM 表 8-7 の Best Case、060UM 表 10-17 の FBcc (予測なし: 分岐 8、分岐しない 2)。
    addCycles(t ? 18 : 16, t ? 8 : 2);
    if (t) c.xjumpTo(base + disp);
}

// ---------------------------------------------------------------- FSAVE / FRESTORE (881UM 6.4、060UM 6.7)

void Fpu::save(uint16_t op) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const int mode = op >> 3 & 7, reg = op & 7;
    // 881UM 4.7.4、PRM 5 章: 制御可変か -(An)。特権の命令 (881UM 6.2.7)。
    if (!(modeBit(mode, reg) & (EA_CONTROL_ALT | M_PRE))) {
        fline();
        return;
    }
    if (!c.sflag_) {
        c.noTrace_ = true;
        c.privilege();
        return;
    }
    if (disabled060()) {
        uint32_t ea = eaAddr(mode, reg, 12);
        if (mode == 4) ea += 8; // 12 バイトのフレームを拡張精度と同じに扱う (060UM 8.2.4 は拡張精度だけ。資料にない)
        disabledTrap(ea);
        return;
    }
    if (is060) {
        // 060UM 6.7: いつも 3 ロング。NULL は全部 0。IDLE と EXCP は持っている例外のオペランドを入れる (IDLE の
        // オペランドの欄は資料にない。EXCP の FRESTORE で受け取った値を保つ、という 6.7 の説明と同じ扱いにする)。
        uint32_t w[3] = {0, 0, 0};
        if (!nullState_) {
            const uint32_t format = excp060_ ? (0xe000u | (excp060_ & 7)) : 0x6000u;
            w[0] = (uint32_t)excOperand_.se << 16 | format;
            w[1] = (uint32_t)(excOperand_.m >> 32);
            w[2] = (uint32_t)excOperand_.m;
        }
        const uint32_t ea = eaAddr(mode, reg, 12);
        for (int i = 0; i < 3; i++) write32(ea + 4 * i, w[i]);
        excp060_ = 0; // FSAVE は例外の状態を消す
        addCycles(0, 3);
        return;
    }
    // 68882: NULL は 4 バイト、IDLE は 4 + $38 バイト (881UM 図 6-5、表 6-6。版は $1F)。
    if (nullState_) {
        const uint32_t ea = eaAddr(mode, reg, 4);
        write32(ea, 0);
        addCycles(14, 0);
        return;
    }
    const uint32_t ea = eaAddr(mode, reg, 4 + 0x38);
    write32(ea, 0x1f380000u);
    for (int i = 0; i < 13; i++) write32(ea + 4 + 4 * i, frame882_[i]);
    write32(ea + 4 + 4 * 13, BIU_IDLE | (excPending_ ? 0 : BIU_NO_EXC));
    excPending_ = false; // 881UM 6.4.1: FSAVE のあとは保留の例外はない
    addCycles(98, 0);
}

void Fpu::restore(uint16_t op) {
    Cpu020& c = *cpu_;
    const bool is060 = c.is060();
    const int mode = op >> 3 & 7, reg = op & 7;
    // 881UM 4.7.5、PRM 5 章: 制御か (An)+。特権の命令。
    if (!(modeBit(mode, reg) & (EA_CONTROL | M_POST))) {
        fline();
        return;
    }
    if (!c.sflag_) {
        c.noTrace_ = true;
        c.privilege();
        return;
    }
    if (disabled060()) {
        uint32_t ea = mode == 3 ? c.a_[reg] : eaAddr(mode, reg, 12);
        disabledTrap(ea);
        return;
    }
    if (is060 && takePending()) return; // 060UM 6.7: FSAVE のほかは前の例外になる

    // (An)+ は大きさがフォーマットの語で決まるので、全部読んでから An を進める。
    const uint32_t ea = mode == 3 ? c.a_[reg] : eaAddr(mode, reg, 4);
    if (is060) {
        uint32_t w[3];
        for (int i = 0; i < 3; i++) w[i] = read32(ea + 4 * i);
        const uint32_t format = w[0] >> 8 & 0xff;
        if (format != 0x00 && format != 0x60 && format != 0xe0) {
            c.noTrace_ = true;
            c.exception(14, 0, c.pc0_); // 060UM 6.7: ほかの形はフォーマットエラー
            return;
        }
        if (mode == 3) c.a_[reg] += 12;
        if (format == 0x00) reset();
        else {
            nullState_ = false;
            excp060_ = format == 0xe0 ? (uint8_t)(0x80 | (w[0] & 7)) : 0;
            excOperand_ = X{(uint16_t)(w[0] >> 16), (uint64_t)w[1] << 32 | w[2]};
        }
        addCycles(0, 6);
        return;
    }
    // 68882 (881UM 6.4.2、表 6-6): 版 0 は NULL (大きさは見ない)、$1F38 は IDLE、$1FD4 は BUSY。ほかはフォーマットエラー
    // (6.2.8、030UM 10.5.1.5: 命令の前の例外、ベクタ 14)。
    const uint32_t w0 = read32(ea);
    const uint32_t fw = w0 >> 16;
    if ((fw >> 8) == 0) {
        if (mode == 3) c.a_[reg] += 4;
        reset();
        addCycles(19, 0);
        return;
    }
    if (fw == 0x1f38) {
        uint32_t body[14];
        for (int i = 0; i < 14; i++) body[i] = read32(ea + 4 + 4 * i);
        if (mode == 3) c.a_[reg] += 4 + 0x38;
        for (int i = 0; i < 14; i++) frame882_[i] = body[i];
        excPending_ = !(body[13] & BIU_NO_EXC); // 881UM 6.4.2.2 の bit27
        nullState_ = false;
        addCycles(103, 0);
        return;
    }
    if (fw == 0x1fd4) {
        // BUSY のフレームは作らない。読んで捨て、保留のない IDLE の状態にする (資料にない)。
        for (int i = 0; i < 0xd4 / 4; i++) read32(ea + 4 + 4 * i);
        if (mode == 3) c.a_[reg] += 4 + 0xd4;
        resetFrame882();
        excPending_ = false;
        nullState_ = false;
        addCycles(337, 0);
        return;
    }
    c.noTrace_ = true;
    c.exception(14, 0, c.pc0_);
}

} // namespace m68k
