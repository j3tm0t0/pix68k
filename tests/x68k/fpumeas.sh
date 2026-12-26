#!/bin/sh
# FPUMEAS.X (fpumeas.c) を作る。使い方: fpumeas.sh <出力先のフォルダ>。elf2x68k の m68k-xelf-gcc が要る。
# X68030 の Human68k で FPUMEAS と打つと、1 分ほどで終わり、実行した場所に FPUMEAS.TXT ができる。
# pix68k の結果や、ほかの版の結果とは fpumeas.py で並べる。
set -eu
out=$(cd "$1" && pwd)
cd "$(dirname "$0")"
m68k-xelf-gcc -m68030 -m68881 -Os -ffreestanding -fno-toplevel-reorder -fno-builtin -Wall -Wno-array-bounds \
  -nostdlib -nostartfiles fpumeas.c -lgcc -o "$out/FPUMEAS.X"
rm -f "$out/FPUMEAS.X.elf"
