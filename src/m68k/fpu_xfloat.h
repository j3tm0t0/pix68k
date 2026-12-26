// 68881 / 68882 / 68060 の浮動小数点の数の計算 (#627 で資料から書き直したもの)。
//
// 根拠の資料と略号:
//   881UM = MC68881/MC68882 Floating-Point Coprocessor User's Manual
//   060UM = MC68060 User's Manual、PRM = M68000 Family Programmer's Reference Manual
//
// 方針:
// - ホストの浮動小数点、long double、libm、ヒープ、例外は使わない。全部を整数で計算する。
// - レジスタの値は X (881UM 3.2 の拡張精度から使わない 16 ビットを除いたもの)。
// - 計算の中では Num (符号、32 ビットの指数、128 ビットの仮数) にほどき、最後に round() で 1 回だけ丸める。
//   881UM 図 6-2 の中間結果 (17 ビットの指数、67 ビットの仮数) より広いので、四則演算は「無限の精度で計算してから
//   丸めた」結果と同じになる (881UM 4.3.1)。
#pragma once

#include <stdint.h>

namespace m68k {
namespace fp {

// 拡張精度の値 (881UM 3.2、表 3-3)。se は符号 (bit15) と 15 ビットの指数 (バイアス 16383)。m は整数部 J を
// bit63 に持つ 64 ビットの仮数。値は指数のフィールド e が 0〜32766 のどれでも m × 2^(e - 16383 - 63)。
struct X {
    uint16_t se;
    uint64_t m;
};

// FPSR の例外ステータスのバイトと FPCR の許可のバイトのビット (881UM 2.2.1、2.3.3)。
enum : uint32_t {
    EXC_BSUN = 1u << 15,
    EXC_SNAN = 1u << 14,
    EXC_OPERR = 1u << 13,
    EXC_OVFL = 1u << 12,
    EXC_UNFL = 1u << 11,
    EXC_DZ = 1u << 10,
    EXC_INEX2 = 1u << 9,
    EXC_INEX1 = 1u << 8,
};

// FPCR のモードのバイト (881UM 2.2.2)。精度の 3 は「定義されていない」。拡張精度として扱う (資料にない)。
enum : uint8_t { PREC_X = 0, PREC_S = 1, PREC_D = 2 };
enum : uint8_t { RND_N = 0, RND_Z = 1, RND_M = 2, RND_P = 3 };

// 丸めの精度と方向、立った例外、例外のオペランド (881UM 6.1.4、6.1.5、6.4.2.2 の exceptional operand)。
struct Ctx {
    uint8_t prec = PREC_X;
    uint8_t rnd = RND_N;
    uint32_t exc = 0;
    X eop{0, 0};
    // 68882 の動作にする。パック 10 進の読み込みで使う 10 の累乗に、本物の 68882 と同じ誤差を入れる (fpu_decimal.cpp)。
    // false (68060) では、正確に計算して 1 回だけ丸める。
    bool hw882 = false;
};

inline bool isNan(const X& x) { return (x.se & 0x7fff) == 0x7fff && (x.m << 1) != 0; }
inline bool isSnan(const X& x) { return isNan(x) && !(x.m >> 62 & 1); }
inline bool isInf(const X& x) { return (x.se & 0x7fff) == 0x7fff && (x.m << 1) == 0; }
inline bool isZero(const X& x) { return (x.se & 0x7fff) != 0x7fff && x.m == 0; }
inline bool isNeg(const X& x) { return x.se >> 15; }

using u128 = unsigned __int128;

// ほどいた値。FIN のとき値は mant × 2^(exp - 127) で、mant の bit127 は 1。
struct Num {
    enum : uint8_t { ZERO, FIN, INF, NAN_ };
    uint8_t kind;
    bool neg;
    int32_t exp;
    u128 mant;
};

// 丸めの先の形。bits は仮数の桁数、emin / emax は正規化数の指数の範囲、lsbMin は非正規化数の最下位の桁の指数
// (emin - (bits - 1))、ovBits はオーバーフローで返す最大値の桁数、tinyLsb は全部の桁が右に出たのを丸め上げたとき
// に返す「最小の非正規化数」の指数 (881UM 6.1.5 の表)。
struct Fmt {
    int bits;
    int emin;
    int emax;
    int lsbMin;
    int ovBits;
    int tinyLsb;
};

extern const Fmt FMT_X;   // 拡張精度 (881UM 3.6)
extern const Fmt FMT_S;   // 単精度
extern const Fmt FMT_D;   // 倍精度
extern const Fmt FMT_SGL; // FSGLMUL / FSGLDIV: 仮数は単精度、指数の範囲は拡張精度 (881UM 4.5.5.2)

// Ctx の精度に当たる形。
const Fmt& precFmt(const Ctx& c);

Num unpack(const X& x);
X makeX(bool neg, uint16_t biased, uint64_t m);
inline X zeroX(bool neg) { return makeX(neg, 0, 0); }
inline X infX(bool neg) { return makeX(neg, 0x7fff, 0); }
X defaultNanX();                 // 演算が作る NaN (881UM 3.2.5: 仮数が全部 1)
X quietNan(const X& x);          // SNaN の bit62 を 1 にしたもの (881UM 4.5.4)

// 有限の値を形 f に丸める (881UM 4.5.5.2、6.1.4、6.1.5、図 6-3)。UNFL / OVFL / INEX2 を c.exc に足し、
// UNFL / OVFL のときは c.eop にレジスタが行き先のときの例外のオペランドを入れる。
X round(const Num& v, const Fmt& f, Ctx& c);
// OVFL (over) か UNFL の、レジスタが行き先のときの例外のオペランド (881UM 6.1.4 / 6.1.5 の 2)。v は中間結果。
X wrappedOperand(const Num& v, uint8_t rnd, bool over);
// v を整数部 J のある 64 ビットの仮数に丸める (指数の範囲なし)。例外のオペランドを作るのに使う。q は仮数、e は指数。
void roundMant(const Num& v, int bits, uint8_t rnd, uint64_t& q, int32_t& e);

// 正確な計算 (結果は Num、丸めはしない)。どれも有限の値だけを受け取る。
Num addFin(const Num& a, const Num& b, uint8_t rnd);   // 結果が 0 のときの符号は rnd で決める
Num mulFin(const Num& a, const Num& b);
Num divFin(const Num& a, const Num& b);                // 仮数が 64 ビット以下のときだけ
Num sqrtFin(const Num& a);                             // 正の数。仮数が 64 ビット以下のときだけ
Num roundToInt(const Num& a, uint8_t rnd, bool& inexact); // 整数に丸める (結果は ZERO か FIN)
// 正確な剰余。trunc なら FMOD、そうでなければ FREM (881UM 4.5 の FMOD、FREM)。q7 は商の下位 7 ビット。
Num remFin(const Num& a, const Num& b, bool trunc, uint32_t& q7);

// 数の大小。a < b なら負、等しければ 0。NaN は渡さない。
int compare(const Num& a, const Num& b);

// 整数と 2 進の形との変換 (881UM 3.5、PRM 1.6)。from* は正確 (SNaN は SNAN を立て、SNaN のまま返す)。
X fromInt(int32_t v);
X fromSingle(uint32_t w, Ctx& c);
X fromDouble(uint64_t w, Ctx& c);
X fromExtended(uint16_t se, uint64_t m, Ctx& c);
// to* は FMOVE FPn,<ea> の変換。例外は c.exc に足す。
uint32_t toSingle(const X& x, Ctx& c);
uint64_t toDouble(const X& x, Ctx& c);
X toExtended(const X& x, Ctx& c);
int32_t toInteger(const X& x, int bits, Ctx& c);  // bits は 8 / 16 / 32

// パック 10 進 (881UM 3.3、表 3-4)。w は上位から 3 ロング。fpu_decimal.cpp。
X fromPacked(const uint32_t w[3], Ctx& c);
void toPacked(const X& x, int k, Ctx& c, uint32_t w[3]);

// 超越関数 (881UM 4.3.2、4.5 の各命令)。src は NaN でない値。fpu_trans.cpp。
enum Trans : uint8_t {
    T_SINH, T_LOGNP1, T_ETOXM1, T_TANH, T_ATAN, T_ASIN, T_ATANH, T_SIN, T_TAN, T_ETOX, T_TWOTOX, T_TENTOX,
    T_LOGN, T_LOG10, T_LOG2, T_COSH, T_ACOS, T_COS,
};
X transcendental(Trans t, const X& src, Ctx& c);
void sinCos(const X& src, Ctx& c, X& s, X& co);

// FMOVECR の ROM の定数 (881UM 4.5 の FMOVECR、表)。fpu_trans.cpp。
X romConstant(int offset, Ctx& c);
// 本物の 68882 の FMOVECR。offset は $00〜$3F。special は、条件コードを I か NAN にする値なら true。
X romConstant882(int offset, Ctx& c, bool& special);
// 68882 の ROM の 10^(2^i) (i は 0〜12) を、丸めの向き rnd で 64 ビットにした仮数。値は 戻り値 × 2^e。
uint64_t romPower882(int i, uint8_t rnd, int& e);

} // namespace fp
} // namespace m68k
