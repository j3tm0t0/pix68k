#!/bin/sh
# Circle のタイマ (lib/timer.cpp) を pix68k 用に書き換える (#571)。
#   使い方: tools/circle_timer_patch.sh <元の timer.cpp> <書き出す先> [<試験用: 元の式があふれるまでの秒数>]
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# AArch64 (Pi 3 / Pi 4 / Pi 400 / Pi 5) の CTimer::GetClockTicks() と GetClockTicks64() は、カウンタ (CNTPCT_EL0) を
# nCNTPCT * CLOCKHZ / nCNTFRQ で us に直している。掛け算が 64 ビットであふれ、CNTFRQ が 54MHz の Pi 4 / Pi 400 / Pi 5 では
# 起動から約 94.9 時間で、返す時刻が約 0 に戻る (Pi 3 の 19.2MHz では約 267 時間)。pix68k は「時刻が deadline に
# なるまで待つ」形の待ち (CHostNet::Service()、CKernel::IdleUntil() など) を多く使い、待っている間に時刻が戻ると、
# その待ちがさらに約 95 時間終わらない。コア 0 の主ループは、ほとんどの時間このどれかで待っているので、主ループが止まり、
# POST /reboot と Ctrl+Alt+Delete を受け付けても再起動せず、10 秒ごとの速さのログも出なくなった (#571)。
# 待ちの中でもネットワークのタスクは動くので、HTTP の要求には答えが返る。
# この 2 か所を、商と余りに分けて計算する src/platform/counter_ticks.h の counterToTicks() に置き換える。
# AArch32 (Pi 2) はファームウェアがカウンタを 1MHz で進めていて、Circle はそのまま返すので、掛け算はなく書き換えない。
#
# 3 つ目の引数を付けると (試験用のビルドだけ。tools/build_baremetal.sh の PIX68K_TICK_WRAP_TEST)、換算の前にカウンタに
# 値を足し、Circle の元の式なら起動からその秒数であふれる時刻にする (tickWrapTestOffset())。カウンタそのものは
# 変えないので、Circle のタイマの割り込み (CNTP_CVAL_EL0) はそのまま動く。
set -eu
[ $# -eq 2 ] || [ $# -eq 3 ] || { echo "usage: $0 <timer.cpp> <out.cpp> [<wrap test seconds>]" >&2; exit 2; }
# 試験用の秒数は 1〜86400 の 10 進数 (先頭の 0 は C++ では 8 進数になるので、ここで外す)。
# 上限の 1 日は、足す値 (tickWrapTestOffset()) が Pi と QEMU のカウンタ (19.2〜62.5MHz) で負にならない範囲 (62.5MHz で
# 約 295,000 秒まで) に収まる
WRAP=${3:-}
if [ $# -eq 3 ]; then
  case $WRAP in ''|*[!0-9]*) echo "$0: the wrap test seconds must be a number: $WRAP" >&2; exit 2 ;; esac
  WRAP=$(printf %s "$WRAP" | sed 's/^0*//')
  case $WRAP in ''|??????*) echo "$0: the wrap test seconds must be 1 to 86400: $3" >&2; exit 2 ;; esac
  [ "$WRAP" -le 86400 ] || { echo "$0: the wrap test seconds must be 1 to 86400: $3" >&2; exit 2; }
fi
awk -v wrap="$WRAP" '
  function offset() {
    if (wrap != "") print "\tnCNTPCT += platform::tickWrapTestOffset (nCNTFRQ, " wrap ");\t// pix68k (#571): test build only"
  }
  $0 == "#include <circle/timer.h>" {
    print; print "#include <circle/pix68k_counter_ticks.h>\t// pix68k (#571)"; i++; next
  }
  $0 == "\treturn (unsigned) (nCNTPCT * CLOCKHZ / nCNTFRQ);" {
    offset()
    print "\treturn (unsigned) platform::counterToTicks (nCNTPCT, nCNTFRQ, CLOCKHZ);\t// pix68k (#571): no overflow"
    a++; next
  }
  $0 == "\treturn nCNTPCT * CLOCKHZ / nCNTFRQ;" {
    offset()
    print "\treturn platform::counterToTicks (nCNTPCT, nCNTFRQ, CLOCKHZ);\t// pix68k (#571): no overflow"
    b++; next
  }
  { print }
  END { if (i != 1 || a != 1 || b != 1) exit 1 }' "$1" > "$2" ||
  { echo "$1: the lines to patch were not found once each (GetClockTicks / GetClockTicks64)" >&2; exit 1; }
