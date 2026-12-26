#!/usr/bin/env python3
"""FPU の試験の期待値 (tests/m68k/fpu_vectors.inc) を作る (#627)。

emulator の計算 (src/m68k/fpu_*.cpp) とは別の方法で求める:
- 四則演算、平方根、剰余、FSCALE、FINT など: Python の Fraction で正確な値を求め、下の round_x() で丸める。
  round_x() は 881UM 4.5.5.2、6.1.4、6.1.5、図 6-3 を Fraction のまま書いたもの (C++ の実装の形とは別)。
- 超越関数: Python の decimal (libmpdec) を 80 桁で使う。exp、ln、sqrt は decimal のもの。sin、cos、atan は
  decimal でテイラー級数を足す (π は decimal で Machin の式)。80 桁は 2^-265 ほどなので、拡張精度に丸めた値は、
  真の値が丸めの境目の 2^-200 以内にない限り正しい。境目に近いものは試験から外す (TOL を 1 にする)。

使い方: python3 tools/gen_fpu_vectors.py > tests/m68k/fpu_vectors.inc
        python3 tools/gen_fpu_vectors.py fmovecr > tests/m68k/fpu_fmovecr.inc
"""

import random
import sys
from fractions import Fraction
import decimal
from decimal import Decimal

decimal.getcontext().prec = 90
D = Decimal

EXC_SNAN, EXC_OPERR, EXC_OVFL, EXC_UNFL, EXC_DZ, EXC_INEX2, EXC_INEX1 = (
    1 << 14, 1 << 13, 1 << 12, 1 << 11, 1 << 10, 1 << 9, 1 << 8)

FMTS = {0: (64, -16383, 16383), 1: (24, -126, 127), 2: (53, -1022, 1023)}


class Inf:
    pass


def x_value(se, m):
    """拡張精度 (se, m) の値。('zero', sign) / ('inf', sign) / ('nan',) / Fraction。"""
    s = -1 if se & 0x8000 else 1
    e = se & 0x7fff
    if e == 0x7fff:
        if (m << 1) & ((1 << 64) - 1):
            return ('nan',)
        return ('inf', s)
    if m == 0:
        return ('zero', s)
    return Fraction(s * m) * Fraction(2) ** (e - 16383 - 63)


def round_x(v, prec, rnd, sgl=False):
    """Fraction v (0 でない) を丸める。(se, m, exc) を返す。"""
    bits, emin, emax = FMTS[prec]
    ovbits = bits
    if sgl:
        bits, emin, emax, ovbits = 24, -16383, 16383, 64
    neg = v < 0
    a = -v if neg else v
    # 最上位の桁の指数
    e = a.numerator.bit_length() - a.denominator.bit_length()
    if Fraction(2) ** e > a:
        e -= 1
    while Fraction(2) ** (e + 1) <= a:
        e += 1
    exc = 0
    tiny = e < emin
    lsb = max(e - (bits - 1), emin - (bits - 1))
    scaled = a / Fraction(2) ** lsb
    q = scaled.numerator // scaled.denominator
    rem = scaled - q
    if tiny:
        exc |= EXC_UNFL
    if rem != 0:
        exc |= EXC_INEX2
        if rnd == 0:
            if rem > Fraction(1, 2) or (rem == Fraction(1, 2) and q & 1):
                q += 1
        elif rnd == 2:
            if neg:
                q += 1
        elif rnd == 3:
            if not neg:
                q += 1
    sign = 0x8000 if neg else 0
    if q == 0:
        return sign, 0, exc
    if sgl and e < lsb:
        # 881UM 4.5.5.2 の最後の文: FSGLMUL / FSGLDIV のアンダーフローで返す最小の非正規化数は拡張精度のもの
        return sign, 1, exc
    top = q.bit_length() - 1
    re = lsb + top
    if re > emax:
        exc |= EXC_OVFL
        inf = {0: True, 1: False, 2: neg, 3: not neg}[rnd]
        if inf:
            return sign | 0x7fff, 0, exc
        mx = ((1 << ovbits) - 1) << (64 - ovbits)
        return sign | (emax + 16383), mx, exc
    if re >= -16383:
        return sign | (re + 16383), (q << (63 - top)) & ((1 << 64) - 1) if top <= 63 else q >> (top - 63), exc
    return sign, q << (lsb + 16446), exc


def to_frac_dec(d):
    """Decimal を Fraction に (正確)。"""
    return Fraction(d)


def dec_of(v):
    return D(v.numerator) / D(v.denominator)


def dpi():
    def atan_inv(n):
        x = D(1) / n
        x2 = x * x
        s = D(0)
        t = x
        k = 0
        while True:
            term = t / (2 * k + 1)
            if term == 0 or abs(term) < D(10) ** -200:
                break
            s += term if k % 2 == 0 else -term
            t *= x2
            k += 1
        return s
    return 16 * atan_inv(5) - 4 * atan_inv(239)


with decimal.localcontext() as _c:
    _c.prec = 200
    PI = +dpi()


def dsin_cos(v):
    """v (Fraction) の sin と cos。π/2 の倍数で縮めてからテイラー級数。"""
    with decimal.localcontext() as c:
        c.prec = 6000  # 大きな引数を正確に縮めるため (x は 6000 桁で正確に表せる)
        x = D(v.numerator) / D(v.denominator)
        pi = PI_BIG
        half = pi / 2
        n = (x / half).to_integral_value(rounding=decimal.ROUND_HALF_EVEN)
        r = x - n * half
        c.prec = 120
        r = +r
        s = D(0)
        t = r
        k = 1
        while True:
            s += t
            t = -t * r * r / ((k + 1) * (k + 2))
            k += 2
            if t == 0 or abs(t) < D(10) ** -130:
                break
        co = D(0)
        t = D(1)
        k = 0
        while True:
            co += t
            t = -t * r * r / ((k + 1) * (k + 2))
            k += 2
            if t == 0 or abs(t) < D(10) ** -130:
                break
        q = int(n) % 4
        if q == 0:
            return s, co
        if q == 1:
            return co, -s
        if q == 2:
            return -s, -co
        return -co, s


def datan(x):
    with decimal.localcontext() as c:
        c.prec = 120
        inv = False
        sgn = 1
        if x < 0:
            x = -x
            sgn = -1
        if x > 1:
            x = 1 / x
            inv = True
        # 倍角で小さくする: atan(x) = 2 atan(x / (1 + √(1 + x^2)))
        halvings = 0
        while x > D("0.01"):
            x = x / (1 + (1 + x * x).sqrt())
            halvings += 1
        s = D(0)
        t = x
        k = 0
        while True:
            term = t / (2 * k + 1)
            s += term if k % 2 == 0 else -term
            t *= x * x
            k += 1
            if abs(term) < D(10) ** -130:
                break
        s *= 2 ** halvings
        if inv:
            s = PI / 2 - s
        return sgn * s


def ref_trans(op, v):
    """v は Fraction (0 でない有限)。Decimal の結果か、('operr',) / ('dz', sign) / None (試験しない)。"""
    x = dec_of(v)
    with decimal.localcontext() as c:
        c.prec = 100
        if op == 'sin':
            return dsin_cos(v)[0]
        if op == 'cos':
            return dsin_cos(v)[1]
        if op == 'tan':
            s, co = dsin_cos(v)
            return s / co
        if op == 'atan':
            return datan(x)
        if op == 'etox':
            if abs(x) > 20000:
                return None
            return x.exp()
        if op == 'etoxm1':
            if abs(x) > 20000:
                return None
            if abs(x) < D("1e-30"):
                return x + x * x / 2
            if x < -100:
                # e^x < 2^-144。100 桁の Decimal では -1 との差が消えるので、-1 + 2^-1000 を使う (丸めの結果は同じ)
                return Fraction(-1) + Fraction(1, 2 ** 1000)
            return x.exp() - 1
        if op == 'twotox':
            if abs(x) > 40000:
                return None
            return (x * D(2).ln()).exp()
        if op == 'tentox':
            if abs(x) > 10000:
                return None
            return (x * D(10).ln()).exp()
        if op in ('logn', 'log10', 'log2'):
            if x < 0:
                return ('operr',)
            l = x.ln()
            if op == 'log10':
                return l / D(10).ln()
            if op == 'log2':
                return l / D(2).ln()
            return l
        if op == 'lognp1':
            if x <= -1:
                return ('operr',) if x < -1 else ('dz',)
            if abs(x) < D("1e-30"):
                return x - x * x / 2
            return (1 + x).ln()
        if op == 'sinh':
            if abs(x) > 20000:
                return None
            if abs(x) < D("1e-30"):
                return x
            return (x.exp() - (-x).exp()) / 2
        if op == 'cosh':
            if abs(x) > 20000:
                return None
            return (x.exp() + (-x).exp()) / 2
        if op == 'tanh':
            if abs(x) > 200:
                # tanh = 1 - 2 e^(-2|x|) + ... で、1 との差は 2^-570 より小さい。拡張精度のどの丸めでも、1 との差が
                # 0 より大きく 2^-100 より小さい値と同じ結果になるので、1 - 2^-1000 を使う。
                t = 1 - Fraction(1, 2 ** 1000)
                return t if x > 0 else -t
            if abs(x) < D("1e-30"):
                return x
            e2 = (2 * x).exp()
            return (e2 - 1) / (e2 + 1)
        if op in ('asin', 'acos'):
            if abs(x) > 1:
                return ('operr',)
            if abs(x) == 1:
                a = PI / 2 if x > 0 else -PI / 2
            else:
                a = datan(x / (1 - x * x).sqrt())
            return a if op == 'asin' else PI / 2 - a
        if op == 'atanh':
            if abs(x) >= 1:
                return ('operr',) if abs(x) > 1 else ('dz',)
            if abs(x) < D("1e-30"):
                return x
            return ((1 + x) / (1 - x)).ln() / 2
    raise ValueError(op)


TRANS_OPS = {
    'sinh': 0x02, 'lognp1': 0x06, 'etoxm1': 0x08, 'tanh': 0x09, 'atan': 0x0a, 'asin': 0x0c, 'atanh': 0x0d,
    'sin': 0x0e, 'tan': 0x0f, 'etox': 0x10, 'twotox': 0x11, 'tentox': 0x12, 'logn': 0x14, 'log10': 0x15,
    'log2': 0x16, 'cosh': 0x19, 'acos': 0x1c, 'cos': 0x1d,
}


def frac_to_x(v):
    se, m, _ = round_x(v, 0, 0)
    return se, m


def rand_x(rng, emin=-40, emax=40):
    e = rng.randint(emin, emax) + 16383
    m = rng.getrandbits(64) | (1 << 63)
    s = 0x8000 if rng.random() < 0.5 else 0
    if e <= 0:
        # 拡張精度の非正規化数 (指数のフィールド 0、値は m × 2^(-16383-63))
        m >>= (-e)
        if m == 0:
            m = 1
        e = 0
    return s | e, m


def near_boundary(dv, se, m):
    """拡張精度に丸めた値が丸めの境目 (2 つの数の中点) に近すぎないか。近ければ True。"""
    v = Fraction(dv)
    if v == 0:
        return False
    a = abs(v)
    e = a.numerator.bit_length() - a.denominator.bit_length()
    ulp = Fraction(2) ** (e - 63)
    t = a / ulp
    frac = t - (t.numerator // t.denominator)
    return abs(frac - Fraction(1, 2)) < Fraction(1, 2 ** 40) or frac < Fraction(1, 2 ** 40) or \
        frac > 1 - Fraction(1, 2 ** 40)


def main():
    rng = random.Random(627)
    out = []
    w = out.append
    w("// tools/gen_fpu_vectors.py が作った期待値 (#627)。手で直さないこと。")
    w("// {opmode, FPCR のモードのバイト, ソース se, m, デスティネーション se, m, 結果 se, m, 例外のバイト, 許す ulp}")

    def emit(op, mode, src, dst, res, exc, tol):
        w("{0x%02x, 0x%02x, 0x%04x, 0x%016xull, 0x%04x, 0x%016xull, 0x%04x, 0x%016xull, 0x%04x, %d}," % (
            op, mode, src[0], src[1], dst[0], dst[1], res[0], res[1], exc, tol))

    # ---- 四則演算 (正確な値を丸める) ----
    for op in (0x20, 0x22, 0x23, 0x28, 0x24, 0x27):
        for i in range(400):
            mode = rng.choice([0, 1, 2]) << 6 | rng.randint(0, 3) << 4
            prec, rnd = mode >> 6, mode >> 4 & 3
            if i % 5 == 0:
                src, dst = rand_x(rng, -16400, -16300), rand_x(rng, -100, 100)
            elif i % 5 == 1:
                src, dst = rand_x(rng, 8000, 8200), rand_x(rng, 8000, 8200)
            else:
                src, dst = rand_x(rng), rand_x(rng)
            if op == 0x22 and i % 3 == 0:
                # 打ち消しが起きる足し算
                dst = (src[0] ^ 0x8000, src[1] ^ rng.getrandbits(8))
            a, b = x_value(*dst), x_value(*src)
            sgl = op in (0x24, 0x27)
            if sgl:
                def tr(fv, raw):
                    m = raw[1]
                    # 正規化した仮数の上位 24 ビット
                    lz = 64 - m.bit_length()
                    mm = ((m << lz) & ~((1 << 40) - 1)) >> lz
                    return x_value(raw[0], mm)
                a, b = tr(a, dst), tr(b, src)
            if isinstance(a, tuple) or isinstance(b, tuple):
                continue
            if op == 0x20 or op == 0x24:
                v = a / b
            elif op == 0x22:
                v = a + b
            elif op == 0x28:
                v = a - b
            else:
                v = a * b
            if v == 0:
                continue
            se, m, exc = round_x(v, prec, rnd, sgl)
            emit(op, mode, src, dst, (se, m), exc, 0)

    # ---- 平方根 ----
    for i in range(300):
        mode = rng.choice([0, 1, 2]) << 6 | rng.randint(0, 3) << 4
        src = rand_x(rng, -16440, 16380)
        src = (src[0] & 0x7fff, src[1])
        v = x_value(*src)
        # 平方根を Fraction で: 2 進で 200 ビットの整数の平方根を取り、余りで丸めを決める
        num, den = v.numerator, v.denominator
        sh = 400
        # √(num/den) = √(num × den) / den
        t = num * den << (2 * sh)
        r = int_sqrt(t)
        exact = r * r == t
        val = Fraction(r, den << sh)
        if not exact:
            val += Fraction(1, (den << sh) * 4)  # 真の値は r と r+1 のあいだ。中点にはならない
        se, m, exc = round_x(val, mode >> 6, mode >> 4 & 3)
        emit(0x04, mode, src, (0, 0), (se, m), exc, 0)

    # ---- FMOD / FREM ----
    for op in (0x21, 0x25):
        for i in range(300):
            mode = rng.choice([0, 1, 2]) << 6 | rng.randint(0, 3) << 4
            dst = rand_x(rng, -20, 200 if i % 4 else 16000)
            src = rand_x(rng, -20, 60)
            a, b = x_value(*dst), x_value(*src)
            qq = a / b
            if op == 0x21:
                n = qq.numerator // qq.denominator if qq >= 0 else -((-qq).numerator // (-qq).denominator)
            else:
                fl = qq.numerator // qq.denominator
                fr = qq - fl
                n = fl + (1 if fr > Fraction(1, 2) or (fr == Fraction(1, 2) and fl & 1) else 0)
            r = a - n * b
            if r == 0:
                continue
            se, m, exc = round_x(r, mode >> 6, mode >> 4 & 3)
            emit(op, mode, src, dst, (se, m), exc, 0)

    # ---- 超越関数 (RN、拡張精度) ----
    for name, op in TRANS_OPS.items():
        for i in range(120):
            if name in ('asin', 'acos', 'atanh'):
                src = rand_x(rng, -30, -1)
            elif name in ('logn', 'log10', 'log2'):
                src = rand_x(rng, -16000, 16000) if i % 3 == 0 else rand_x(rng)
                src = (src[0] & 0x7fff, src[1])
            elif name == 'lognp1':
                src = rand_x(rng, -40, -1) if i % 2 else rand_x(rng, -40, 100)
            elif name in ('sin', 'cos', 'tan'):
                src = rand_x(rng, -40, 60) if i % 4 else rand_x(rng, 60, 16000)
            elif name in ('etox', 'etoxm1', 'sinh', 'cosh', 'twotox', 'tentox'):
                src = rand_x(rng, -40, 12)
            else:
                src = rand_x(rng, -40, 12)
            v = x_value(*src)
            dv = ref_trans(name, v)
            if dv is None or isinstance(dv, tuple):
                continue
            fv = Fraction(dv)
            if fv == 0:
                continue
            se, m, exc = round_x(fv, 0, 0)
            exc |= EXC_INEX2
            tol = 1 if near_boundary(dv, se, m) else 0
            emit(op, 0, src, (0, 0), (se, m), exc, tol)

    # ---- FINT / FINTRZ (881UM 4.5: 整数部を拡張精度の数にする。FPCR の精度では丸めない。OVFL / UNFL は Cleared) ----
    for op in (0x01, 0x03):
        cases = [((0x7ffe, (1 << 64) - 1), 0x40), ((0x401d, 0xfffffffe00000000), 0x40)]
        for i in range(150):
            src = rand_x(rng, -3, 70) if i % 3 else rand_x(rng, 16000, 16383)
            cases.append((src, rng.choice([0, 1, 2]) << 6 | rng.randint(0, 3) << 4))
        for src, mode in cases:
            v = x_value(*src)
            rnd = 1 if op == 0x03 else mode >> 4 & 3
            fl = v.numerator // v.denominator
            fr = v - fl
            if fr == 0:
                n = fl
            elif rnd == 0:
                n = fl + (1 if fr > Fraction(1, 2) or (fr == Fraction(1, 2) and fl & 1) else 0)
            elif rnd == 1:
                n = fl if v > 0 else fl + 1
            elif rnd == 2:
                n = fl
            else:
                n = fl + 1
            if n == 0:
                res, exc = (src[0] & 0x8000, 0), 0
            else:
                se, m, _ = round_x(Fraction(n), 0, 0)
                res, exc = (se, m), 0
            if fr != 0:
                exc |= EXC_INEX2
            emit(op, mode, src, (0, 0), res, exc, 0)

    # ---- FGETMAN の非正規化数 (PRM: 結果は [1.0, 2.0)、符号は元のまま) ----
    for m in (1, 3, (1 << 63) - 1, 0x0123456789abcdef):
        for sgn in (0, 0x8000):
            src = (sgn, m)
            v = abs(x_value(*src))
            e = v.numerator.bit_length() - v.denominator.bit_length()
            while Fraction(2) ** e > v:
                e -= 1
            se, mm, exc = round_x(v / Fraction(2) ** e, 0, 0)
            emit(0x1f, 0x00, src, (0, 0), (se | sgn, mm), exc, 0)

    # ---- 超越関数: 丸めの方向と精度、小さな入力、ちょうど表せる結果 (881UM 6.1.7、4.5 の各命令) ----
    def near_p(fv, bits):
        a = abs(fv)
        e = a.numerator.bit_length() - a.denominator.bit_length()
        while Fraction(2) ** e > a:
            e -= 1
        t = a / Fraction(2) ** (e - bits + 1)
        frac = t - (t.numerator // t.denominator)
        lim = Fraction(1, 2 ** 40)
        return frac < lim or frac > 1 - lim or abs(frac - Fraction(1, 2)) < lim

    for name, op in TRANS_OPS.items():
        for i in range(60):
            if name in ('asin', 'acos', 'atanh'):
                src = rand_x(rng, -30, -1)
            elif name in ('logn', 'log10', 'log2'):
                src = rand_x(rng, -100, 100)
                src = (src[0] & 0x7fff, src[1])
            elif name == 'lognp1':
                src = rand_x(rng, -30, -1) if i % 2 else rand_x(rng, -30, 60)
            elif name in ('etox', 'etoxm1', 'sinh', 'cosh', 'twotox', 'tentox'):
                src = rand_x(rng, -30, 10)
            else:
                src = rand_x(rng, -30, 30)
            dv = ref_trans(name, x_value(*src))
            if dv is None or isinstance(dv, tuple):
                continue
            fv = Fraction(dv)
            if fv == 0:
                continue
            mode = rng.choice([0, 1, 2]) << 6 | rng.randint(0, 3) << 4
            se, m, exc = round_x(fv, mode >> 6, mode >> 4 & 3)
            exc |= EXC_INEX2
            tol = 1 if near_p(fv, FMTS[mode >> 6][0]) else 0
            emit(op, mode, src, (0, 0), (se, m), exc, tol)

    # 小さな入力: テイラー級数を Fraction で計算する (|x| < 2^-30 なので、x^8 の項より先は相対 2^-240 より小さく、
    # 丸めの結果を変えない。結果がちょうど丸めの境目になることはない)。ln 2 と ln 10 は 1000 桁の Decimal から。
    with decimal.localcontext() as c:
        c.prec = 1000
        LN2, LN10 = Fraction(D(2).ln()), Fraction(D(10).ln())

    def series(name, x):
        from math import factorial
        if name in ('etox', 'twotox', 'tentox'):
            y = x * {'etox': 1, 'twotox': LN2, 'tentox': LN10}[name]
            return sum(y ** k / factorial(k) for k in range(10))
        if name == 'etoxm1':
            return sum(x ** k / factorial(k) for k in range(1, 10))
        if name == 'lognp1':
            return sum((-1) ** (k + 1) * x ** k / k for k in range(1, 10))
        odd = {
            'sin': [1, Fraction(-1, 6), Fraction(1, 120), Fraction(-1, 5040)],
            'sinh': [1, Fraction(1, 6), Fraction(1, 120), Fraction(1, 5040)],
            'tan': [1, Fraction(1, 3), Fraction(2, 15), Fraction(17, 315)],
            'tanh': [1, Fraction(-1, 3), Fraction(2, 15), Fraction(-17, 315)],
            'asin': [1, Fraction(1, 6), Fraction(3, 40), Fraction(5, 112)],
            'atan': [1, Fraction(-1, 3), Fraction(1, 5), Fraction(-1, 7)],
            'atanh': [1, Fraction(1, 3), Fraction(1, 5), Fraction(1, 7)],
        }
        if name in odd:
            return sum(cf * x ** (2 * k + 1) for k, cf in enumerate(odd[name]))
        even = {
            'cos': [1, Fraction(-1, 2), Fraction(1, 24), Fraction(-1, 720)],
            'cosh': [1, Fraction(1, 2), Fraction(1, 24), Fraction(1, 720)],
        }
        if name in even:
            return sum(cf * x ** (2 * k) for k, cf in enumerate(even[name]))
        return None

    for name, op in TRANS_OPS.items():
        if name in ('logn', 'log10', 'log2', 'acos'):
            continue
        for i in range(40):
            if i < 6:
                src = (rng.choice([0, 0x8000]), rng.choice([1, 2, 3, (1 << 63) - 1]))  # 非正規化数
            elif i < 10:
                src = (rng.choice([0, 0x8000]) | 0x3ffe, 1)  # 正規化していない値 (2^-64)
            else:
                src = rand_x(rng, -16440, -31) if i % 2 else rand_x(rng, -120, -31)
            fv = series(name, x_value(*src))
            for mode in (0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xa0, 0xb0):
                se, m, exc = round_x(fv, mode >> 6, mode >> 4 & 3)
                emit(op, mode, src, (0, 0), (se, m), exc | EXC_INEX2, 0)

    # ちょうど表せる結果 (INEX2 は丸めで決まる): ln(1)、log2(2^k)、log10(10^k)、2^n、10^n。
    def fx(v):
        return frac_to_x(Fraction(v))

    for mode in (0x00, 0x10, 0x20, 0x30, 0x40, 0x80):
        prec, rnd = mode >> 6, mode >> 4 & 3
        emit(0x14, mode, fx(1), (0, 0), (0, 0), 0, 0)
        emit(0x16, mode, fx(1), (0, 0), (0, 0), 0, 0)
        emit(0x15, mode, fx(1), (0, 0), (0, 0), 0, 0)
        for k in (1, -1, 5, -300, 16000, -16000):
            se, m, exc = round_x(Fraction(k), prec, rnd)
            emit(0x16, mode, fx(Fraction(2) ** k), (0, 0), (se, m), exc, 0)
        for k in (1, 2, 10, 19, 27):
            se, m, exc = round_x(Fraction(k), prec, rnd)
            emit(0x15, mode, fx(10 ** k), (0, 0), (se, m), exc, 0)
        for n in (1, -1, 63, -16382, 100):
            se, m, exc = round_x(Fraction(2) ** n, prec, rnd)
            emit(0x11, mode, fx(n), (0, 0), (se, m), exc, 0)
        for n in (1, 10, 27, 28, 40, 55):
            se, m, exc = round_x(Fraction(10) ** n, prec, rnd)
            emit(0x12, mode, fx(n), (0, 0), (se, m), exc, 0)

    sys.stdout.write("\n".join(out) + "\n")


def int_sqrt(n):
    if n == 0:
        return 0
    x = 1 << ((n.bit_length() + 1) // 2)
    while True:
        y = (x + n // x) // 2
        if y >= x:
            return x
        x = y


with decimal.localcontext() as _c:
    _c.prec = 6000
    PI_BIG = None


def _init_pi_big():
    global PI_BIG
    with decimal.localcontext() as c:
        c.prec = 5200

        def atan_inv(n):
            x = D(1) / n
            x2 = x * x
            s = D(0)
            t = x
            k = 0
            eps = D(10) ** -5150
            while True:
                term = t / (2 * k + 1)
                if abs(term) < eps:
                    break
                s += term if k % 2 == 0 else -term
                t *= x2
                k += 1
            return s
        PI_BIG = 16 * atan_inv(5) - 4 * atan_inv(239)


def fmovecr_main():
    """FMOVECR の期待値 (tests/m68k/fpu_fmovecr.inc)。881UM 4.5 FMOVECR: ROM の定数を FPCR の精度と丸めの方向で
    丸める。指数は S / D の範囲に縮めない (OVFL と UNFL は Cleared)。INEX2 は丸めた値が本当の値と違うとき (6.1.7)。"""
    with decimal.localcontext() as c:
        c.prec = 300
        ln2, ln10 = D(2).ln(), D(10).ln()
        consts = [(0x00, Fraction(+dpi())), (0x0b, Fraction(ln2 / ln10)), (0x0c, Fraction(D(1).exp())),
                  (0x0d, Fraction(1 / ln2)), (0x0e, Fraction(1 / ln10)), (0x30, Fraction(ln2)),
                  (0x31, Fraction(ln10))]
    for i, n in enumerate([0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096]):
        consts.append((0x32 + i, Fraction(10) ** n))
    out = ["// tools/gen_fpu_vectors.py fmovecr が作った期待値 (#627)。手で直さないこと。",
           "// {オフセット, FPCR のモードのバイト, 結果 se, m, 例外のバイト}"]
    for off, v in consts:
        e = v.numerator.bit_length() - v.denominator.bit_length()
        while Fraction(2) ** e > v:
            e -= 1
        while Fraction(2) ** (e + 1) <= v:
            e += 1
        for prec in (0, 1, 2):
            bits = FMTS[prec][0]
            for rnd in range(4):
                t = v / Fraction(2) ** (e - bits + 1)
                q = t.numerator // t.denominator
                rem = t - q
                exc = 0
                if rem:
                    exc = EXC_INEX2
                    if (rnd == 0 and (rem > Fraction(1, 2) or (rem == Fraction(1, 2) and q & 1))) or rnd == 3:
                        q += 1
                ee = e
                if q >> bits:
                    q >>= 1
                    ee += 1
                m = q << (64 - bits)
                out.append("{0x%02x, 0x%02x, 0x%04x, 0x%016xull, 0x%04x}," % (off, prec << 6 | rnd << 4, ee + 16383,
                                                                              m, exc))
    sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
    _init_pi_big()
    if len(sys.argv) > 1 and sys.argv[1] == "fmovecr":
        fmovecr_main()
    else:
        main()
