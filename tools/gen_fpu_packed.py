#!/usr/bin/env python3
"""パック 10 進の変換の試験の期待値 (tests/m68k/fpu_packed.inc) を作る (#627)。

emulator の変換 (src/m68k/fpu_decimal.cpp) とは別の方法で求める: Python の Fraction で値を正確に持ち、
10 進の桁は文字列ではなく整数の割り算で出す。根拠:
- 形: 881UM 3.3 (表 3-4、図 3-11)。w0 の bit31 SM、bit30 SE、bit27-16 EXP2〜EXP0、bit15-12 EXP3、bit3-0 MANT16、
  w1 は MANT15〜MANT8、w2 は MANT7〜MANT0
- 書き出し: 881UM 4.5 の FMOVE (k ファクタ: k > 0 なら有効数字 k 桁、k ≤ 0 なら小数点の右に -k 桁。k > 17 は
  OPERR で 17)、4.3.3 と 6.1.4 の脚注 (指数が 999 を超えたら OPERR、4 桁目を EXP3 に)。丸めは FPCR の方向
- 読み込み: 881UM 4.3.3 と 6.1.8 (拡張精度に今の方向で丸め、正確でなければ INEX1)
- 881UM 4.5 の FMOVE の k ファクタの例 (12345.678765) も入れる

資料にない所は、X68030 Compact の MC68882 の実測 (2026-12-25、docs/fpu.md) に合わせる:
- k ≤ 0 で値が小さく桁が残らないときは、10^k の位で丸めた 0 か 1 を書き、指数は k
- 値が 0、無限大、NaN なら、k > 17 でも OPERR は立たない
実測の行そのものは tests/m68k/fpu882_real.inc にある。68882 の変換の誤差は、ここでは入れない。

使い方: python3 tools/gen_fpu_packed.py > tests/m68k/fpu_packed.inc
"""

import random
import sys
from fractions import Fraction

sys.set_int_max_str_digits(0)

EXC_OPERR, EXC_INEX2, EXC_INEX1 = 1 << 13, 1 << 9, 1 << 8
X_MIN_DENORM = Fraction(1, 2 ** 16446)


def x_value(se, m):
    s = -1 if se & 0x8000 else 1
    e = se & 0x7fff
    return Fraction(s * m) * Fraction(2) ** (e - 16383 - 63)


def round_ext(v, rnd):
    """0 でない Fraction を拡張精度に丸める (881UM 図 6-3)。(se, m, inexact)。範囲の外にはならない (4.3.3)。"""
    neg = v < 0
    a = -v if neg else v
    e = a.numerator.bit_length() - a.denominator.bit_length()
    while Fraction(2) ** e > a:
        e -= 1
    while Fraction(2) ** (e + 1) <= a:
        e += 1
    lsb = max(e - 63, -16383 - 63)
    t = a / Fraction(2) ** lsb
    q = t.numerator // t.denominator
    rem = t - q
    if rem:
        if rnd == 0:
            if rem > Fraction(1, 2) or (rem == Fraction(1, 2) and q & 1):
                q += 1
        elif rnd == 2 and neg:
            q += 1
        elif rnd == 3 and not neg:
            q += 1
    top = q.bit_length() - 1
    re = lsb + top
    sign = 0x8000 if neg else 0
    if re >= -16383:
        m = q << (63 - top) if top <= 63 else q >> (top - 63)
        return sign | (re + 16383), m, rem != 0
    return sign, q, rem != 0


def ilog10(a):
    """Fraction a > 0 の floor(log10 a)。"""
    e = len(str(a.numerator)) - len(str(a.denominator))
    while Fraction(10) ** e > a:
        e -= 1
    while Fraction(10) ** (e + 1) <= a:
        e += 1
    return e


def to_packed(se, m, k, rnd):
    """拡張精度 (正規化数か非正規化数) をパック 10 進に。(w0, w1, w2, exc)。"""
    v = x_value(se, m)
    neg = v < 0
    w0 = 0x80000000 if neg else 0
    if v == 0:
        return w0, 0, 0, 0
    exc = 0
    if k > 17:
        exc |= EXC_OPERR
        k = 17
    a = -v if neg else v
    e10 = ilog10(a)
    nd = k if k > 0 else e10 + 1 - k
    nd = min(17, nd)
    if nd < 1:
        nd, e10 = 1, k
    t = a * Fraction(10) ** (nd - 1 - e10)
    q = t.numerator // t.denominator
    rem = t - q
    if rem:
        exc |= EXC_INEX2
        if rnd == 0:
            if rem > Fraction(1, 2) or (rem == Fraction(1, 2) and q & 1):
                q += 1
        elif rnd == 2 and neg:
            q += 1
        elif rnd == 3 and not neg:
            q += 1
    if q >= 10 ** nd:
        q //= 10
        e10 += 1
    ae = abs(e10)
    if ae > 999:
        exc |= EXC_OPERR
    if e10 < 0:
        w0 |= 0x40000000
    w0 |= (ae // 100 % 10) << 24 | (ae // 10 % 10) << 20 | (ae % 10) << 16 | (ae // 1000 % 10) << 12
    digits = [int(c) for c in str(q)]
    digits += [0] * (17 - len(digits))
    w0 |= digits[0]
    w1 = w2 = 0
    for i in range(1, 9):
        w1 |= digits[i] << (4 * (8 - i))
    for i in range(9, 17):
        w2 |= digits[i] << (4 * (16 - i))
    return w0, w1, w2, exc


def from_packed(w0, w1, w2, rnd):
    """パック 10 進 (数字は 0〜9) を拡張精度に。(se, m, exc)。"""
    neg = bool(w0 >> 31 & 1)
    digits = [w0 & 0xf] + [w1 >> (4 * (7 - i)) & 0xf for i in range(8)] + [w2 >> (4 * (7 - i)) & 0xf for i in range(8)]
    mant = 0
    for d in digits:
        mant = mant * 10 + d
    if mant == 0:
        return (0x8000 if neg else 0), 0, 0
    e = (w0 >> 24 & 0xf) * 100 + (w0 >> 20 & 0xf) * 10 + (w0 >> 16 & 0xf)
    if w0 >> 30 & 1:
        e = -e
    v = Fraction(mant) * Fraction(10) ** (e - 16)
    if neg:
        v = -v
    se, m, inexact = round_ext(v, rnd)
    return se, m, EXC_INEX1 if inexact else 0


def rand_x(rng, emin, emax):
    e = rng.randint(emin, emax) + 16383
    m = rng.getrandbits(64) | (1 << 63)
    s = 0x8000 if rng.random() < 0.5 else 0
    if e <= 0:
        m >>= (1 - e)
        e = 0
        if m == 0:
            m = 1
    return s | e, m


def main():
    rng = random.Random(6270)
    out = []
    w = out.append
    w("// tools/gen_fpu_packed.py が作った期待値 (#627)。手で直さないこと。")
    w("// {向き (0 書き出し / 1 読み込み), 丸めの方向, k, 拡張精度 se, m, パック 10 進 w0, w1, w2, 例外のバイト}")

    def emit(d, rnd, k, se, m, p, exc):
        w("{%d, %d, %d, 0x%04x, 0x%016xull, 0x%08x, 0x%08x, 0x%08x, 0x%04x}," % (d, rnd, k, se, m, p[0], p[1], p[2], exc))

    # 881UM 4.5 の FMOVE の表の例: 12345.678765 (拡張精度に RN で丸めた値) を k = -5〜+5 で
    se, m, _ = round_ext(Fraction(12345678765, 1000000), 0)
    for k in (-5, -3, -1, 0, 1, 3, 5):
        p = to_packed(se, m, k, 0)
        emit(0, 0, k, se, m, p[:3], p[3])

    # 書き出し: いろいろな大きさ、k、丸めの方向
    for i in range(1500):
        if i % 10 == 0:
            se, m = rand_x(rng, -16445, -16300)  # 非正規化数と小さい数 (指数は -4950 ほど)
        elif i % 10 == 1:
            se, m = rand_x(rng, 16000, 16383)  # 大きい数 (指数は 4800 ほど。OPERR)
        elif i % 10 == 2:
            se, m = rand_x(rng, -3400, 3400)
        else:
            se, m = rand_x(rng, -70, 70)
        k = rng.choice([rng.randint(-20, 20), rng.randint(1, 17), rng.randint(18, 63), rng.randint(-64, -1)])
        rnd = rng.randint(0, 3)
        p = to_packed(se, m, k, rnd)
        emit(0, rnd, k, se, m, p[:3], p[3])
    # 整数と、ちょうど半分 (丸めの境目)
    for v in (1, 10, 100, 12345, 99999999999999999, 2 ** 63, 5, 25, 125):
        for k in (1, 2, 3, 17, 0, -2):
            for rnd in range(4):
                se, m, _ = round_ext(Fraction(v), 0)
                p = to_packed(se, m, k, rnd)
                emit(0, rnd, k, se, m, p[:3], p[3])

    # 読み込み: 17 桁の数字と 3 桁の指数
    for i in range(1500):
        nd = rng.choice([1, 5, 17, 17, 17])
        digits = [rng.randint(1, 9)] + [rng.randint(0, 9) for _ in range(16)]
        for j in range(nd, 17):
            digits[j] = 0
        e = rng.choice([rng.randint(0, 999), rng.randint(0, 30)])
        neg = rng.random() < 0.5
        es = rng.random() < 0.5
        w0 = (0x80000000 if neg else 0) | (0x40000000 if es else 0)
        w0 |= (e // 100) << 24 | (e // 10 % 10) << 20 | (e % 10) << 16 | digits[0]
        w1 = w2 = 0
        for j in range(1, 9):
            w1 |= digits[j] << (4 * (8 - j))
        for j in range(9, 17):
            w2 |= digits[j] << (4 * (16 - j))
        rnd = rng.randint(0, 3)
        se, m, exc = from_packed(w0, w1, w2, rnd)
        emit(1, rnd, 0, se, m, (w0, w1, w2), exc)

    # 特別な値 (881UM 3.6 の表 3-4): 無限大、NaN (SNaN は静かにして SNAN を立てる。4.5.4)、指数のある 0、A〜F の数字
    EXC_SNAN = 1 << 14
    for sgn in (0, 0x8000):
        emit(0, 0, 5, sgn | 0x7fff, 0, (sgn << 16 | 0x7fff0000, 0, 0), 0)
        emit(1, 0, 0, sgn | 0x7fff, 0, (sgn << 16 | 0x7fff0000, 0, 0), 0)
        for m, exc in ((0xc000000000001234, 0), (0x8000000000005678, EXC_SNAN)):
            mq = m | 1 << 62
            emit(0, 0, 5, sgn | 0x7fff, m, (sgn << 16 | 0x7fff0000, mq >> 32, mq & 0xffffffff), exc)
            emit(1, 0, 0, sgn | 0x7fff, mq, (sgn << 16 | 0x7fff0000, m >> 32, m & 0xffffffff), exc)
        emit(0, 0, 5, sgn, 0, (sgn << 16, 0, 0), 0)
        emit(1, 0, 0, sgn, 0, (sgn << 16 | 0x01230000, 0, 0), 0)  # 0 は指数によらず 0
    # 値が 0、無限大、NaN なら、k > 17 でも OPERR は立たない (実測)
    for sgn in (0, 0x8000):
        for k in (17, 18, 63, 0, -64):
            exc = 0
            emit(0, 0, k, sgn, 0, (sgn << 16, 0, 0), exc)
            emit(0, 0, k, sgn | 0x7fff, 0, (sgn << 16 | 0x7fff0000, 0, 0), exc)
            emit(0, 0, k, sgn | 0x7fff, 0xc000000000001234, (sgn << 16 | 0x7fff0000, 0xc0000000, 0x1234), exc)
            emit(0, 0, k, sgn | 0x7fff, 0x8000000000005678, (sgn << 16 | 0x7fff0000, 0xc0000000, 0x5678), EXC_SNAN)
    # 桁の数が 0 以下になる境目: 0.125、0.5、0.05、0.95 を k = 0 と -1 で
    for v in (Fraction(1, 8), Fraction(1, 2), Fraction(1, 20), Fraction(19, 20)):
        for k in (0, -1):
            for rnd in range(4):
                se, m, _ = round_ext(v, 0)
                p = to_packed(se, m, k, rnd)
                emit(0, rnd, k, se, m, p[:3], p[3])
    # 数字に A〜F があるとき (表 3-4 の注): 10 進の式 (Σ 数字 × 10^i) をそのまま使う
    for w0, w1, w2 in ((0x0000000a, 0, 0), (0x00000001, 0xf0000000, 0), (0x00a00001, 0, 0)):
        for rnd in range(4):
            se, m, exc = from_packed(w0, w1, w2, rnd)
            emit(1, rnd, 0, se, m, (w0, w1, w2), exc)

    sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
