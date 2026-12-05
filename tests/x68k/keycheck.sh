#!/bin/sh
# KEYCHK.R (tools/keycheck、#491) を Human68k の上で動かし、キーを送って画面に出るものを確かめる。
#   keycheck.sh <x68k_boot> <HUMAN302.XDF> <ソースのディレクトリ> <作業のディレクトリ>
# コミットしてある tools/keycheck/KEYCHK.R を make_xdf.py で 2HD のイメージにし、B: に入れて起動する。
# アセンブラは要らない (組み直しの確認は keycheck_build の試験)。ROM か起動ディスクがなければ飛ばす (77)。
# x68k_boot の --type の \+HH / \-HH は USB の usage HH を押す / 離して 10 フレーム待つ、\z は 30 フレーム、
# \w は 120 フレーム待つ (1 フレームは約 1/55.5 秒)。
#   1 回目: JIS の ろ (USB 0x87 → X68000 の $34) を SHIFT なしとありで押し、F11 (XF1) を押す。$34 は SHIFT なしでは
#           文字にならず (CHAR 00)、SHIFT ありで _ ($5F) になること。SHIFT を離したときも入力バッファに入ること。
#           欄は 8 行なので、上書きされないよう 5 行に収める
#   2 回目: SHIFT と ろ を押したままにすると、DOWN: の行に 34 70 が出ること。そのまま ESC を約 1.8 秒
#           (10 + 30 x 3 = 100 フレーム) 押して離しても終わらないこと
#   3 回目: ESC を約 2.3 秒 (10 + 30 x 4 = 130 フレーム) 押すと終わって、コマンドラインに戻ること
BOOT=$1
DISK=$2
SRC=$3
WORK=$4
[ -f "$DISK" ] || { echo "skip: $DISK がない"; exit 77; }
mkdir -p "$WORK"
python3 -I "$SRC/tools/keycheck/make_xdf.py" "$WORK/KEYCHK.XDF" "$SRC/tools/keycheck/KEYCHK.R" || exit 1
run() {
  "$BOOT" -0 "$DISK" -1 "$WORK/KEYCHK.XDF" -f 900 -o "" --dump-text "$@" || exit $?
}
run --after 30 --type 'b:keychk\n\w\+87\-87\+e1\+87\-87\-e1\+44\-44' \
  --expect 'KEYCHK: X68000 key test' \
  --expect '#0000 SCAN 34 _ RO       CHAR 00 -  SFT 0000' \
  --expect '#0001 SCAN 70 SHIFT      CHAR 00 -  SFT 0001' \
  --expect '#0002 SCAN 34 _ RO       CHAR 5F _  SFT 0001' \
  --expect '#0003 SCAN F0 SHIFT   UP CHAR 00 -  SFT 0000' \
  --expect '#0004 SCAN 55 XF1        CHAR 00 -  SFT 0000  >'
run --after 30 --type 'b:keychk\n\w\+e1\+87\+29\z\z\z\-29' \
  --expect 'KEYCHK: X68000 key test' \
  --expect 'DOWN: 34 70' --reject 'DOWN: 34 70 ' \
  --expect 'SCAN 01 ESC        CHAR 1B'
run --after 60 --type 'b:keychk\n\w\+29\z\z\z\z\-29' \
  --expect 'A>' --reject 'KEYCHK:' --reject '^['
