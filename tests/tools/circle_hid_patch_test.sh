#!/bin/sh
# Circle の USB HID の共通の部分の書き換え (tools/circle_hid_patch.sh、#805) を確かめる。
#   使い方: tests/tools/circle_hid_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版 (usbdevicefactory.cpp は tools/circle_iso_patch.sh の結果) に当たること (submodule がなければ飛ばす)
#   2. 書き換える行がなくなったら、スクリプトが失敗すること
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
C=$ROOT/external/circle
H=$C/include/circle/usb/usbhiddevice.h
S=$C/lib/usb/usbhiddevice.cpp
[ -f "$S" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_hid_patch.sh
# usbdevicefactory.cpp の書き換えだけを見るので、残りの 6 組は捨てる
U=$C/lib/usb; I=$C/include/circle/usb
sh "$ROOT/tools/circle_iso_patch.sh" "$U/usbdevicefactory.cpp" "$T/fac.650" "$I/usbrequest.h" "$T/1" "$U/xhcieventmanager.cpp" "$T/2" \
  "$I/xhciendpoint.h" "$T/3" "$U/xhciendpoint.cpp" "$T/4" "$I/xhcicommandmanager.h" "$T/5" "$U/xhcicommandmanager.cpp" "$T/6" 2>/dev/null
[ -s "$T/fac.650" ] || { ng 'circle_iso_patch.sh の usbdevicefactory.cpp がない'; exit 1; }

if sh "$PATCH" "$H" "$T/h" "$S" "$T/c" "$T/fac.650" "$T/f" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
# 足すだけで、元の行は 2 行 (SET_PROTOCOL と ReportHandler の呼び出し) しか変えない
removed() { diff "$1" "$2" | grep -c '^<'; }
[ "$(removed "$S" "$T/c")" = 2 ] && ok 'usbhiddevice.cpp で変えた行は 2 行' || ng "usbhiddevice.cpp で変えた行の数: $(removed "$S" "$T/c")"
[ "$(removed "$H" "$T/h")" = 0 ] && [ "$(removed "$T/fac.650" "$T/f")" = 0 ] && ok 'ほかは足しただけ' || ng '足す以外の変更がある'
# ゲームパッドにする前、マウスとタッチパネルを調べたあとに呼ぶ
order=$(grep -oE 'new CUSBTouchScreenDevice|g_pPix68kNewHid\) \(pParent|new CUSBGamePadStandardDevice' "$T/f" | grep -oE 'Touch|NewHid|GamePad' | tr '\n' ' ')
[ "$order" = 'Touch NewHid GamePad ' ] && ok '呼ぶ順' || ng "呼ぶ順: $order"

bad() { # <組> <消す行>
  cp "$H" "$T/i1"; cp "$S" "$T/i2"; cp "$T/fac.650" "$T/i3"
  L=$2 awk '$0 != ENVIRON["L"]' "$T/i$1" > "$T/x"; mv "$T/x" "$T/i$1"
  if sh "$PATCH" "$T/i1" "$T/o1" "$T/i2" "$T/o2" "$T/i3" "$T/o3" 2>/dev/null; then ng "行がなくても成功した: $2"; else ok "行がないと失敗する: $2"; fi
}
bad 1 'class CUSBHIDDevice : public CUSBFunction'
bad 2 '	delete [] m_pReportBuffer;'
bad 2 '						SET_PROTOCOL,   GetInterfaceProtocol () == 2'
bad 2 '	assert (m_pReportBuffer != 0);'
bad 2 '		ReportHandler (m_pReportBuffer, pURB->GetResultLength ());'
bad 2 '		if (!GetHost ()->IsPlugAndPlay ())'
bad 3 '			return new CUSBMouseDevice (pParent);'
exit $fail
