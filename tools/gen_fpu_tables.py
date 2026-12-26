#!/usr/bin/env python3
"""FPU の計算に使う定数の表 (src/m68k/fpu_tables.inc) を作る (#627)。

Python の整数だけで計算する (浮動小数点、math、decimal、外のライブラリは使わない)。定数の導き方:

- π: Machin の式 π = 16 atan(1/5) - 4 atan(1/239)。atan(1/n) は級数 Σ (-1)^k / ((2k+1) n^(2k+1))。
- ln 2 = 2 atanh(1/3)、ln 10 = 3 ln 2 + 2 atanh(1/9) (10 / 8 = (1 + 1/9) / (1 - 1/9))。
  atanh(1/n) は級数 Σ 1 / ((2k+1) n^(2k+1))。
- e = Σ 1/k!。
- atan(k/16): Euler の級数 atan(x) = Σ 2^(2n) (n!)^2 / (2n+1)! · x^(2n+1) / (1+x^2)^(n+1) を有理数 x = k/16 で
  (項の比は x^2/(1+x^2) ≤ 1/2 で、どの k でも速く収まる)。
- 2^(j/64): 整数の 64 乗根 floor((2^j · 2^(64P))^(1/64)) をニュートン法で。
- 2/π のビット: π を 17400 ビットで求め、2^N · 2 / π の整数部。

どれも固定小数点 (2^-P を単位) で計算し、P は使う桁より十分大きく取る (下の GUARD)。級数は項が 2^-P より
小さくなるまで足し、1 項ごとの切り捨ての誤差 (1 単位以下) を項の数だけ見込んでも GUARD ビットに収まる。

出力の形 (fpu_trans.cpp が読む):
- WK: {hi, lo, exp}。値は (hi · 2^64 + lo) / 2^127 · 2^exp。仮数の bit127 は 1。128 ビットに最も近い値に丸める。
- 分けた定数 (_HI / _LO): HI は仮数の上位 96 ビット (残りは 0)、LO は値 - HI を 128 ビットに丸めたもの。
  HI と小さい整数 (2^21 未満) の積が 128 ビットに正確に入るようにするため (Cody と Waite の方法)。
- ROM の定数 (FMOVECR): 128 ビットの仮数に切り捨て、正確でなければ最下位のビットを 1 にしたもの (FPCR で丸めるため)。

使い方: python3 tools/gen_fpu_tables.py > src/m68k/fpu_tables.inc
"""

import sys

GUARD = 64
P = 256  # 固定小数点の桁 (ふつうの定数)


def fixed_atan_inv(n, prec):
    """atan(1/n) × 2^prec (切り捨て)。"""
    one = 1 << prec
    total = 0
    term = one // n
    k = 0
    n2 = n * n
    while term:
        if k % 2 == 0:
            total += term // (2 * k + 1)
        else:
            total -= term // (2 * k + 1)
        term //= n2
        k += 1
    return total


def fixed_atanh_inv(n, prec):
    """atanh(1/n) × 2^prec。"""
    one = 1 << prec
    total = 0
    term = one // n
    k = 0
    n2 = n * n
    while term:
        total += term // (2 * k + 1)
        term //= n2
        k += 1
    return total


def fixed_pi(prec):
    p = prec + GUARD
    v = 16 * fixed_atan_inv(5, p) - 4 * fixed_atan_inv(239, p)
    return v >> GUARD


def fixed_ln2(prec):
    p = prec + GUARD
    return (2 * fixed_atanh_inv(3, p)) >> GUARD


def fixed_ln10(prec):
    p = prec + GUARD
    return (3 * 2 * fixed_atanh_inv(3, p) + 2 * fixed_atanh_inv(9, p)) >> GUARD


def fixed_e(prec):
    p = prec + GUARD
    one = 1 << p
    total = 0
    term = one
    k = 0
    while term:
        total += term
        k += 1
        term //= k
    return total >> GUARD


def fixed_atan_rational(a, b, prec):
    """atan(a/b) × 2^prec (Euler の級数)。"""
    p = prec + GUARD
    one = 1 << p
    # atan(x) = Σ_n c_n · x^(2n+1) / (1+x^2)^(n+1)、c_n = 2^(2n) (n!)^2 / (2n+1)!
    # x = a/b: x / (1+x^2) = a b / (a^2 + b^2)、x^2 / (1+x^2) = a^2 / (a^2 + b^2)
    d = a * a + b * b
    term = one * a * b // d  # n = 0: x/(1+x^2)
    total = 0
    n = 0
    while term:
        total += term
        n += 1
        # c_n / c_{n-1} = 2n / (2n+1)
        term = term * 2 * n * a * a // ((2 * n + 1) * d)
    return total >> GUARD


def iroot(v, k):
    """floor(v^(1/k))。"""
    if v == 0:
        return 0
    x = 1 << ((v.bit_length() + k - 1) // k)
    while True:
        y = ((k - 1) * x + v // x ** (k - 1)) // k
        if y >= x:
            break
        x = y
    while x ** k > v:
        x -= 1
    while (x + 1) ** k <= v:
        x += 1
    return x


def to_wk(num, den_log2):
    """値 num / 2^den_log2 (num > 0) を 128 ビットの仮数に最も近い値へ丸めて (mant, exp) にする。
    値 = mant / 2^127 · 2^exp。"""
    bl = num.bit_length()
    exp = bl - 1 - den_log2
    sh = bl - 128
    if sh > 0:
        mant = num >> sh
        rem = num - (mant << sh)
        half = 1 << (sh - 1)
        if rem > half or (rem == half and (mant & 1)):
            mant += 1
        if mant >> 128:
            mant >>= 1
            exp += 1
    else:
        mant = num << (-sh)
    return mant, exp


def split_hi(num, den_log2):
    """HI (上位 96 ビット、切り捨て) と LO (残り、128 ビットに丸め)。"""
    bl = num.bit_length()
    sh = bl - 96
    hi_num = (num >> sh) << sh
    lo_num = num - hi_num
    return to_wk(hi_num, den_log2), to_wk(lo_num, den_log2) if lo_num else (0, 0)


def wk_line(name, mant, exp, comment):
    hi = mant >> 64
    lo = mant & ((1 << 64) - 1)
    return "static const WK %s = {0x%016xull, 0x%016xull, %d}; // %s" % (name, hi, lo, exp, comment)


def main():
    out = []
    w = out.append
    w("// tools/gen_fpu_tables.py が作った表 (#627)。手で直さないこと。導き方はスクリプトの先頭の注釈。")
    w("// WK の値は (hi * 2^64 + lo) / 2^127 * 2^exp。")
    w("")

    pi = fixed_pi(P)
    ln2 = fixed_ln2(P)
    ln10 = fixed_ln10(P)
    e = fixed_e(P)
    one = 1 << P

    consts = [
        ("K_PI", pi, "π"),
        ("K_PI_2", pi >> 1, "π/2"),
        ("K_LN2", ln2, "ln 2"),
        ("K_LN10", ln10, "ln 10"),
        ("K_LOG2E", (one << P) // ln2, "log2(e) = 1 / ln 2"),
        ("K_LOG10E", (one << P) // ln10, "log10(e) = 1 / ln 10"),
        ("K_LOG2_10", (ln10 << P) // ln2, "log2(10) = ln 10 / ln 2"),
        ("K_LOG10_2", (ln2 << P) // ln10, "log10(2) = ln 2 / ln 10"),
        ("K_SQRT2", iroot(2 << (2 * P), 2), "√2"),
    ]
    for name, v, c in consts:
        m, x = to_wk(v, P)
        w(wk_line(name, m, x, c))

    # Cody と Waite の分け方 (HI は 96 ビット)。
    for name, v, c in [("K_LN2", ln2, "ln 2"), ("K_LOG10_2", (ln2 << P) // ln10, "log10(2)")]:
        (mh, xh), (ml, xl) = split_hi(v, P)
        w(wk_line(name + "_HI", mh, xh, c + " の上位 96 ビット"))
        w(wk_line(name + "_LO", ml, xl, c + " - HI"))
    w("")

    # 1/k! (k = 0..40)
    w("static const WK K_INV_FACT[41] = {")
    f = 1
    for k in range(41):
        if k:
            f *= k
        m, x = to_wk((one << GUARD) // f, P + GUARD)
        w("    {0x%016xull, 0x%016xull, %d}, // 1/%d!" % (m >> 64, m & ((1 << 64) - 1), x, k))
    w("};")
    # 1/(2n+1) (n = 0..40)
    w("static const WK K_INV_ODD[41] = {")
    for n in range(41):
        m, x = to_wk((one << GUARD) // (2 * n + 1), P + GUARD)
        w("    {0x%016xull, 0x%016xull, %d}, // 1/%d" % (m >> 64, m & ((1 << 64) - 1), x, 2 * n + 1))
    w("};")
    # 2^(j/64)
    w("static const WK K_EXP2_64[64] = {")
    for j in range(64):
        r = iroot(1 << (j + 64 * P), 64)
        m, x = to_wk(r, P)
        w("    {0x%016xull, 0x%016xull, %d}, // 2^(%d/64)" % (m >> 64, m & ((1 << 64) - 1), x, j))
    w("};")
    # atan(k/16)
    w("static const WK K_ATAN16[17] = {")
    for k in range(17):
        if k == 0:
            w("    {0, 0, 0}, // atan(0) (使わない)")
            continue
        v = fixed_atan_rational(k, 16, P)
        m, x = to_wk(v, P)
        w("    {0x%016xull, 0x%016xull, %d}, // atan(%d/16)" % (m >> 64, m & ((1 << 64) - 1), x, k))
    w("};")
    w("")

    # 2/π のビット。語 k は 2/π の小数点以下のビット 64k+1 〜 64k+64 (上位のビットが先)。
    nwords = 272
    nbits = 64 * nwords
    pib = fixed_pi(nbits + 128)
    two_over_pi = ((2 << (nbits + 128)) << nbits) // pib  # 2/π × 2^nbits
    w("static const int TWO_OVER_PI_WORDS = %d;" % nwords)
    w("static const uint64_t TWO_OVER_PI[%d] = {" % nwords)
    words = []
    for k in range(nwords):
        sh = nbits - 64 * (k + 1)
        words.append((two_over_pi >> sh) & ((1 << 64) - 1))
    for i in range(0, nwords, 4):
        w("    " + " ".join("0x%016xull," % v for v in words[i:i + 4]))
    w("};")
    w("")

    # FMOVECR の ROM (881UM 4.5 FMOVECR の表)。
    rom = [
        (0x00, pi, P, "π"),
        (0x0B, (ln2 << P) // ln10, P, "log10(2)"),
        (0x0C, e, P, "e"),
        (0x0D, (one << P) // ln2, P, "log2(e)"),
        (0x0E, (one << P) // ln10, P, "log10(e)"),
        (0x30, ln2, P, "ln 2"),
        (0x31, ln10, P, "ln 10"),
    ]
    pows = [0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096]
    for i, n in enumerate(pows):
        rom.append((0x32 + i, 10 ** n, 0, "10^%d" % n))
    # FMOVECR は FPCR の精度と丸めの方向で丸めるので (881UM 4.5 FMOVECR)、定数は 128 ビットの仮数で持つ。上の 128 ビット
    # を切り捨て、捨てた所が 0 でない (無理数か、128 ビットに収まらない 10 の累乗) なら最下位のビットを 1 にする
    # (スティッキ)。値 = mant / 2^127 · 2^exp。
    w("struct RomEntry { uint8_t off; int16_t exp; uint64_t hi, lo; };")
    w("static const RomEntry ROM_CONSTANTS[] = {")
    for off, num, den, c in rom:
        exact = den == 0
        bl = num.bit_length()
        exp = bl - 1 - den
        sh = bl - 128
        if sh > 0:
            mant = num >> sh
            if num & ((1 << sh) - 1):
                exact = False
        else:
            mant = num << (-sh)
        if not exact:
            mant |= 1
        w("    {0x%02x, %d, 0x%016xull, 0x%016xull}, // %s" % (off, exp, mant >> 64, mant & ((1 << 64) - 1), c))
    w("};")
    sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
