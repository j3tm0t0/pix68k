#!/bin/sh
# BUSYMEAS.X (busymeas.c) を作る。使い方: busymeas.sh <出力先のフォルダ>。elf2x68k の m68k-xelf-gcc が要る。
# Human68k (68000 以上) で BUSYMEAS と打つと、1 分ほどで 1 画面に結果を出し、そのまま止まる (写真に撮って電源を切る)。
# 音は鳴らず、ディスクにも書かない。OPM を使うドライバを組み込まずに起動した状態で動かす。
set -eu
out=$(cd "$1" && pwd)
cd "$(dirname "$0")"
m68k-xelf-gcc -m68000 -Os -ffreestanding -fno-toplevel-reorder -fno-builtin -Wall -Wno-array-bounds -Wno-misleading-indentation \
  -nostdlib -nostartfiles busymeas.c -lgcc -o "$out/BUSYMEAS.X"
rm -f "$out/BUSYMEAS.X.elf"
