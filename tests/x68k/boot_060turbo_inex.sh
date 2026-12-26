#!/bin/sh
# 060turbo (68060) で、060turbo.sys が組み込んだ本物の 060SP の上で、許可した INEX の例外を試す (#663)。
# 060SP の処理が、FSAVE のフレームとレジスタから正しい結果を作り、例外の回数が増えないことを見る。
#   boot_060turbo_inex.sh <x68k_boot> <X68030 の IPL ROM> <HUMAN302.XDF> <060turbo.sys> <make_inex060.py>
# ディスクの作り方と IPL ROM の選び方は boot_060turbo.sh と同じ。
# ROM、ディスク、060turbo.sys か mtools (mcopy) がなければ飛ばす (77)。どれもリポジトリに入れない
BOOT=$1
IPL30=$2
DISK=$3
SYS=$4
MAKE=$5
if [ -f "$HOME/.cache/pix68k/rom/IPLROM060.DAT" ] && [ -f "$HOME/.cache/pix68k/rom/ROM30_060.DAT" ]; then
  IPL="$HOME/.cache/pix68k/rom/IPLROM060.DAT"
  set -- --cpu 68060
else
  IPL="$IPL30"
  set -- --cpu 68060 --ipl "$IPL30"
fi
[ -f "$IPL" ] || { echo "skip: $IPL がない"; exit 77; }
echo "IPL ROM: $IPL"
[ -f "$DISK" ] || { echo "skip: $DISK がない"; exit 77; }
[ -f "$SYS" ] || { echo "skip: $SYS がない"; exit 77; }
command -v mcopy > /dev/null || { echo "skip: mtools (mcopy) がない"; exit 77; }
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
cp "$DISK" "$TMP/boot.xdf"
chmod u+w "$TMP/boot.xdf"
cp "$SYS" "$TMP/060turbo.sys" || exit 1
# mcopy には一時ディレクトリの中の相対パスで渡す (Windows の mcopy は C:/... の C: を mtools のドライブ名と取り違える)
(cd "$TMP" && mcopy -i boot.xdf ::CONFIG.SYS orig.sys) || exit 1
{
  printf 'DEVICE    = \\060TURBO.SYS\r\n'
  grep -v -i 'FLOAT2' "$TMP/orig.sys"
} > "$TMP/CONFIG.SYS"
(cd "$TMP" && mcopy -o -i boot.xdf CONFIG.SYS ::CONFIG.SYS && mcopy -o -i boot.xdf 060turbo.sys ::060TURBO.SYS) || exit 1
python3 "$MAKE" "$TMP/inex060.r" || exit 1
(cd "$TMP" && mcopy -o -i boot.xdf inex060.r ::INEX060.R) || exit 1
# 例外は、2 つの割り算で 1 回ずつ。どちらの商も 1 / 3 (3FFD AAAAAAAAAAAAAAAB)
"$BOOT" "$@" -0 "$TMP/boot.xdf" -f 1100 -o "" --type 'inex060\n' --expect "00000002 " \
  --expect "40400000 3FFD0000 AAAAAAAA AAAAAAAB 3FFD0000 AAAAAAAA AAAAAAAB"
