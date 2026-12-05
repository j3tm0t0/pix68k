#!/bin/sh
# RATECHK.R (tools/ratecheck、#508) を Human68k の上で動かし、画面に出るものと ESC で終わることを確かめる。
#   ratecheck.sh <x68k_boot> <HUMAN302.XDF> <ソースのディレクトリ> <作業のディレクトリ>
# コミットしてある tools/ratecheck/RATECHK.R を make_xdf.py で 2HD のイメージにし、B: に入れて起動する。
# アセンブラは要らない (組み直しの確認は ratecheck_build の試験)。ROM か起動ディスクがなければ飛ばす (77)。
# x68k_boot の --type の \w は 120 フレーム待つ、\+HH / \-HH は USB の usage HH を押す / 離す。
#   1 回目: CRTMOD 16 (768x512) で始まり、計算した周波数とフレームを数えた FPS (55 台) が出ること
#   2 回目: 5 で CRTMOD 3 (256x240、15kHz) に替わり、FPS が 61 台になること。T で音が鳴ること
#   3〜5 回目: BS (USB 0x2a)、SPACE、+ で順にモードを替えられること (BS 3 回で CRTMOD 13、SPACE 7 回で C4 (50Hz)、
#           + 3 回で CRTMOD 19)。
#           CRTMOD 19 は pix68k では 82.8Hz なので、hdmi_rate=auto は切り替えない
#   6 回目: T で音を鳴らして (RATECHK が動いていたことを --expect-sound で見る) から ESC (USB 0x29) で終わり、
#           コマンドラインに戻って次のコマンドが動くこと (dir b: の一覧に出る RATECHK の行。打った文字には含まれない)、
#           ファンクションキーの行が戻ること (行は全角の文字なので ? で読める。真ん中の 4 桁の空白で見分ける)
BOOT=$1
DISK=$2
SRC=$3
WORK=$4
[ -f "$DISK" ] || { echo "skip: $DISK がない"; exit 77; }
mkdir -p "$WORK"
python3 -I "$SRC/tools/keycheck/make_xdf.py" "$WORK/RATECHK.XDF" "$SRC/tools/ratecheck/RATECHK.R" || exit 1
run() {
  "$BOOT" -0 "$DISK" -1 "$WORK/RATECHK.XDF" -f 1300 -o "" --dump-text "$@" || exit $?
}
run --after 30 --type 'b:ratechk\n\w\w\w\w' \
  --expect 'RATECHK SPC/BS 1-5 MODE T TONE' \
  --expect 'MODE 16/23 CRTMOD 16' \
  --expect 'SIZE 768x512 R20=$0416' \
  --expect 'H 31.500kHz V 55.458Hz' \
  --expect 'HDMI auto: 55.458Hz' \
  --expect 'FPS         55.' \
  --expect 'TONE OFF'
run --after 30 --type 'b:ratechk\n\w5\wt\w\w' --expect-sound 1000 \
  --expect 'MODE  3/23 CRTMOD 3' \
  --expect 'SIZE 256x240 R20=$0400' \
  --expect 'H 15.980kHz V 61.463Hz' \
  --expect 'FPS         61.' \
  --expect 'TONE 440Hz ON'
run --after 30 --type 'b:ratechk\n\w\+2a\-2a\w\+2a\-2a\w\+2a\-2a\w\w\w' \
  --expect 'MODE 13/23 CRTMOD 13' --expect 'SIZE 512x480i R20=$0405'
run --after 30 --type 'b:ratechk\n\w \w \w \w \w \w \w \w\w' \
  --expect 'MODE 23/23 C4 512x512 31k 50Hz' --expect 'H 31.500kHz V 50.000Hz' --expect 'HDMI auto: 50.000Hz' \
  --expect 'FPS         50.'
run --after 30 --type 'b:ratechk\n\w+\w+\w+\w\w' \
  --expect 'MODE 19/23 CRTMOD 19' --expect 'HDMI auto: stays (no switch)'
run --after 60 --type 'b:ratechk\n\wt\w\+29\-29\wdir b:\n' --expect-sound 1000 \
  --expect 'RATECHK            R' --expect '????????    ????????' --reject 'RATECHK SPC/BS' --reject 'TONE'
