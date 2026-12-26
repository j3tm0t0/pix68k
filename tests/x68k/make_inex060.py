#!/usr/bin/env python3
"""060SP を組み込んだ 68060 で、許可した INEX の例外を試す Human68k のプログラム (INEX060.R) を作る (#663)。

    make_inex060.py <出力のファイル>

ベクタ 49 の前に回数を数える処理を挟み、INEX2 を許可して 1 / 3 を 2 通り (メモリから読む FDIV.S と、レジスタ間の FDIV.X) で
計算する。回数と、2 つの商 (拡張精度の 3 ロングワード) を 16 進で表示する。
"""
import struct
import sys

code = bytearray()
labels = {}
fixups = []


def w(*words):
    for v in words:
        code.extend(struct.pack(">H", v & 0xFFFF))


def l(v):
    code.extend(struct.pack(">I", v))


def rel(name):
    """名前の場所への、この語からの 16 ビットの距離。"""
    fixups.append((len(code), name))
    w(0)


def label(name):
    labels[name] = len(code)


w(0x42A7, 0xFF20, 0x588F)  # CLR.L -(A7); DOS _SUPER; ADDQ.L #4,A7
w(0x2E00)  # MOVE.L D0,D7
w(0x4BFA), rel("data")  # LEA data(PC),A5
w(0x4E7A, 0xC801)  # MOVEC VBR,A4
w(0x2B6C, 49 * 4, 4)  # MOVE.L (49*4,A4),(4,A5)
w(0x41FA), rel("handler")  # LEA handler(PC),A0
w(0x2948, 49 * 4)  # MOVE.L A0,(49*4,A4)
w(0xF23C, 0x9000), l(0x200)  # FMOVE.L #INEX2,FPCR
w(0xF23C, 0x4400), l(0x3F800000)  # FMOVE.S #1,FP0
w(0xF22D, 0x4420, 8)  # FDIV.S (8,A5),FP0
w(0xF280, 0x0000)  # FNOP
w(0xF23C, 0x4480), l(0x3F800000)  # FMOVE.S #1,FP1
w(0xF23C, 0x4500), l(0x40400000)  # FMOVE.S #3,FP2
w(0xF200, 0x08A0)  # FDIV.X FP2,FP1
w(0xF280, 0x0000)  # FNOP
w(0xF23C, 0x9000), l(0)  # FMOVE.L #0,FPCR
w(0xF22D, 0xF0C0, 12)  # FMOVEM.X FP0/FP1,(12,A5)
w(0x296D, 4, 49 * 4)  # MOVE.L (4,A5),(49*4,A4)
w(0x2F07, 0xFF20, 0x588F)  # MOVE.L D7,-(A7); DOS _SUPER; ADDQ.L #4,A7
# data からの 9 つのロングワード (回数、前のベクタ、3.0、商 2 つ) を 16 進で表示する
w(0x7C08)  # MOVEQ #8,D6
w(0x47D5)  # LEA (A5),A3
label("next")
w(0x281B)  # MOVE.L (A3)+,D4
w(0x7A07)  # MOVEQ #7,D5
label("digit")
w(0xE99C)  # ROL.L #4,D4
w(0x7000 | 0x0F, 0xC044)  # MOVEQ #15,D0; AND.W D4,D0
w(0x103B, 0), fixups.append((len(code) - 2, "hex:index"))  # MOVE.B hex(PC,D0.W),D0
w(0x3F00, 0xFF02, 0x548F)  # MOVE.W D0,-(A7); DOS _PUTCHAR; ADDQ.L #2,A7
w(0x51CD), rel("digit")  # DBRA D5,digit
w(0x3F3C, 0x20, 0xFF02, 0x548F)  # 空白
w(0x51CE), rel("next")  # DBRA D6,next
w(0x487A), rel("crlf")  # PEA crlf(PC)
w(0xFF09, 0x588F, 0xFF00)  # DOS _PRINT; ADDQ.L #4,A7; DOS _EXIT
label("handler")
w(0x2F08)  # MOVE.L A0,-(A7)
w(0x41FA), rel("data")  # LEA data(PC),A0
w(0x5290)  # ADDQ.L #1,(A0)
w(0x205F)  # MOVEA.L (A7)+,A0
w(0x2F3A), rel("old")  # MOVE.L old(PC),-(A7)
w(0x4E75)  # RTS
label("hex")
code.extend(b"0123456789ABCDEF")
label("crlf")
code.extend(b"\r\n\0\0")
label("data")
l(0)  # 例外の回数
label("old")
l(0)  # 前のベクタ
l(0x40400000)  # 3.0
code.extend(bytes(24))

for at, name in fixups:
    if name.endswith(":index"):
        struct.pack_into(">H", code, at, (labels[name[:-6]] - at) & 0xFF)
    else:
        struct.pack_into(">h", code, at, labels[name] - at)
open(sys.argv[1], "wb").write(code)
