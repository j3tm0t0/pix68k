#!/bin/sh
# SxSI で、SASI ポートにつないだ SCSI のハードディスク (HDS、512 バイト / ブロック) を初期化し、
# SRAM に置いた起動プログラムで、フロッピーディスクなしで起動できるかを確かめる (#589)。
#   sxsi.sh <x68k_boot> <SxSI の起動ディスク> <作業のディレクトリ>
# 起動ディスクは SASIIOCS.SYS と SCSIHD.SYS ID=0 を CONFIG.SYS で組み込み、\SXSI に SCSIFORMAT.X と BOOTSET.X があるもの
# (NFG Games の MasterDisk_V3.xdf で確かめた。英訳版なので、画面の文字は英語)。ディスクか ROM がなければ飛ばす (77)。
# どの回も SRAM の SASI のハードディスクの数 ($ED005A) を 0 にする (SxSI の説明書の「switch hd=0」と同じ。0 でなければ
# IPL ROM が SASI のコマンドで ID 0 を待ち、起動が 20 秒ほど遅れる。BOOTSET.X の起動プログラムも ID 0 を飛ばすので起動しない)。x68k_boot の --type の \w は 120 フレーム、
# \p は 300 フレーム待つ。\R は FD0 を取り出して電源を入れ直す (SRAM はそのまま)。
#   1 回目: SCSIFORMAT.X で ID 0 を初期化し (物理フォーマットはしない)、全体を 1 つの領域にして HUMAN.SYS を転送する
#   2 回目: SCSIHD.SYS が C: を組み込み、COMMAND.X を写し、BOOTSET.X で起動プログラムを SRAM の $ED0100 に置く。
#           FD0 を取り出して電源を入れ直し、HDS から Human68k が起動して、A: (HDS) に COMMAND.X が見えること。
#           起動ディスクの CONFIG.SYS で組み込む SASIIOCS.SYS の表示が出ていないこと (FD から起動していない)
BOOT=$1
DISK=$2
WORK=$3
[ -f "$DISK" ] || { echo "skip: $DISK がない"; exit 77; }
mkdir -p "$WORK"
HDS="$WORK/sxsi.hds"
rm -f "$HDS"
dd if=/dev/zero of="$HDS" bs=1048576 count=20 2>/dev/null || exit 1
"$BOOT" -0 "$DISK" -h "$HDS" --sram-set 5a=0 -f 600 -o "" --dump-text --save-hdf "$HDS" \
  --type 'cd sxsi\nscsiformat\n\w0\wy\wn\p2\wA\n\w64\n\wy\wA\w\p8\w' --after 120 \
  --expect 'Block   ( 1):Human68k' --expect 'Hard disk initialized' || exit $?
"$BOOT" -0 "$DISK" -h "$HDS" --sram-set 5a=0 -f 600 -o "" --dump-text \
  --type 'copy a:\\command.x c:\\\n\wcd sxsi\nbootset\n\wED0100\n\w1\n\w\R\p\pdir\n' --after 300 \
  --expect 'COMMAND            X' --expect 'A>' --reject 'SASI port IOCS service'
