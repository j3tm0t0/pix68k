#!/bin/sh
# Circle の USB キーボードのドライバの書き換え (tools/circle_kbd_patch.sh、#565) を確かめる。
#   使い方: tests/tools/circle_kbd_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版に当たり、ConfigureKeyboard() が ZUIKI X68000 Z のキーボード (33DD:0011) にだけ SetLEDs() を送らないこと
#      (submodule の external/circle がなければ飛ばす)
#   2. 書き換える行がなくなったら、スクリプトが失敗すること
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
SRC=$ROOT/external/circle/lib/usb/usbkeyboard.cpp
[ -f "$SRC" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_kbd_patch.sh

if sh "$PATCH" "$SRC" "$T/out.cpp" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
awk 'index($0, "boolean CUSBKeyboardDevice::ConfigureKeyboard (") == 1 { on = 1 } on { print } on && $0 == "}" { exit }' "$T/out.cpp" > "$T/body"
has() { grep -qF "$1" "$T/body" && ok "$2" || ng "$2"; }
has 'pDesc->idVendor != 0x33DD' 'VID を見る'
has 'pDesc->idProduct != 0x0011' 'PID を見る'
# VID と PID の両方が Z のときだけ送らない (条件は「どれかが違えば送る」の || でつなぐ)
if awk '/if \(   pDesc == 0/ { a = NR } /\|\| pDesc->idVendor != 0x33DD/ && NR == a + 1 { b = NR } /\|\| pDesc->idProduct != 0x0011\)/ && NR == b + 1 { ok = 1 } END { exit !ok }' "$T/body"; then
  ok '条件は || でつながっている'
else
  ng '条件の並びが違う'
fi
if grep -q '^	SetLEDs (m_ucLastLEDStatus);' "$T/body"; then ng '条件のない SetLEDs() が残っている'; else ok '条件のない SetLEDs() が残っていない'; fi
# 書き換えたのは ConfigureKeyboard() の中だけ (UpdateLEDs() の SetLEDs() はそのまま)
if [ "$(grep -c 'SetLEDs (m_ucLastLEDStatus)' "$T/out.cpp")" = "$(grep -c 'SetLEDs (m_ucLastLEDStatus)' "$SRC")" ]; then
  ok 'SetLEDs() の呼び出しの数は変わらない'
else
  ng 'SetLEDs() の呼び出しの数が変わった'
fi

# レポートプロトコルにしたキーボード (#805) の LED: Report ID があれば付けて送り、なければ元のまま送る
awk 'index($0, "boolean CUSBKeyboardDevice::SetLEDs (") == 1 { on = 1 } on { print } on && $0 == "}" { exit }' "$T/out.cpp" > "$T/body"
has 'if (ucReportID != 0)' 'Report ID があるときだけ'
has 'SET_REPORT, REPORT_TYPE_OUTPUT << 8 | ucReportID,' 'Report ID を付ける'
has '	DMA_BUFFER (u8, Buffer, 1) = {ucStatus};' '元の送り方が残っている'

for line in '	DMA_BUFFER (u8, Buffer, 1) = {ucStatus};' '	SetLEDs (m_ucLastLEDStatus);' 'boolean CUSBKeyboardDevice::ConfigureKeyboard (unsigned nReportSize)'; do
  L=$line awk '$0 != ENVIRON["L"]' "$SRC" > "$T/bad.cpp"
  if sh "$PATCH" "$T/bad.cpp" "$T/o2.cpp" 2>/dev/null; then ng "行がなくても成功した: $line"; else ok "行がないと失敗する: $line"; fi
done
exit $fail
