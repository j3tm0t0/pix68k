#!/bin/sh
# Circle の xHCI のドライバの、USB の音の出力のための書き換え (tools/circle_iso_patch.sh、#650) を確かめる。
#   使い方: tests/tools/circle_iso_patch_test.sh <リポジトリの場所> [<C++ コンパイラ>]
#   1. Circle の今の版 (と、先に重ねる書き換えのあと) に当たり、狙った所が変わること
#   2. 書き換える行がなくなったら失敗すること
#   3. 転送の終わりを決める関数を取り出し、tests/unit/usb_iso_event_test.cpp と合わせてビルドして動かす
# submodule の external/circle がなければ飛ばす (終了コード 77)
set -u
ROOT=$(cd "$1" && pwd) || exit 1
CXX=${2:-c++}
C=$ROOT/external/circle
[ -f "$C/lib/usb/xhciendpoint.cpp" ] || { echo "skip: external/circle がない"; exit 77; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
has() { if [ "$(grep -cF -- "$3" "$2")" = "$4" ]; then ok "$1"; else ng "$1: '$3' が $4 個でない"; fi; }

# build_baremetal.sh と同じく、ほかの書き換えのあとに重ねる
sh "$ROOT/tools/circle_ufd_patch.sh" "$C/lib/usb/usbfloppydevice.cpp" "$T/ufd.cpp" "$C/include/circle/usb/usbfloppydevice.h" "$T/ufd.h" \
  "$C/lib/usb/xhciendpoint.cpp" "$T/ep0.cpp" || ng 'circle_ufd_patch.sh'
sh "$ROOT/tools/circle_xhci_cmd_patch.sh" "$C/lib/usb/xhcicommandmanager.cpp" "$T/cmd0.cpp" \
  "$C/include/circle/usb/xhcicommandmanager.h" "$T/cmd0.h" "$C/lib/usb/xhciusbdevice.cpp" "$T/dev0.cpp" || ng 'circle_xhci_cmd_patch.sh'
run() { # $1: xhciendpoint.cpp、$2: usbdevicefactory.cpp
  sh "$ROOT/tools/circle_iso_patch.sh" "$2" "$T/fac.cpp" "$C/include/circle/usb/usbrequest.h" "$T/req.h" \
    "$C/lib/usb/xhcieventmanager.cpp" "$T/ev.cpp" "$C/include/circle/usb/xhciendpoint.h" "$T/ep.h" "$1" "$T/ep.cpp" \
    "$T/cmd0.h" "$T/cmd.h" "$T/cmd0.cpp" "$T/cmd.cpp" 2>/dev/null
}
FAC=$C/lib/usb/usbdevicefactory.cpp
sed 's/m_pTransferRing->GetFirstTRB/x/; s/(nPackets-i-1) <</(nPackets-1-i) <</' "$T/ep0.cpp" > "$T/bad.cpp"
if run "$T/bad.cpp" "$FAC"; then ng 'TD_SIZE の行が変わっても失敗しない'; else ok 'xhciendpoint.cpp の行がなければ失敗する'; fi
sed 's/new CUSBAudioControlDevice/new CUSBAudioControl2Device/' "$FAC" > "$T/bad.cpp"
if run "$T/ep0.cpp" "$T/bad.cpp"; then ng 'usbdevicefactory.cpp の行が変わっても失敗しない'; else ok 'usbdevicefactory.cpp の行がなければ失敗する'; fi
{ cat "$FAC"; echo '// changed'; } > "$T/bad.cpp"
if run "$T/ep0.cpp" "$T/bad.cpp"; then ng 'usbdevicefactory.cpp の版が違っても失敗しない'; else ok '書き換える行が同じでも、版が違えば失敗する'; fi
# 書き換える行はあるが、別の関数の中になった
for fn in 'TransferAsync' 'TransferEvent' 'GetInputContextConfigureEndpoint'; do
  sed "s/^\([A-Za-z].*CXHCIEndpoint::\)$fn (/\1Other (/" "$T/ep0.cpp" > "$T/bad.cpp"
  cmp -s "$T/ep0.cpp" "$T/bad.cpp" && ng "$fn がない"
  if run "$T/bad.cpp" "$FAC"; then ng "$fn の行が別の関数にあっても失敗しない"; else ok "$fn の行が別の関数にあれば失敗する"; fi
done
# コンストラクタの順が入れ替わっても、EP1-30 のものだけを変える
awk '/^CXHCIEndpoint::CXHCIEndpoint \(/ { on = ++n == 1 } n == 1 && on { first = first $0 "\n"; next }
  /^CXHCIEndpoint::~/ { printf "%s", first } { print }' "$T/ep0.cpp" > "$T/swap.cpp"
if run "$T/swap.cpp" "$FAC" && awk '/^CXHCIEndpoint::CXHCIEndpoint \(/ { ep = /pDesc,$/ } /\? 128/ { n++; if (!ep) bad = 1 } END { exit n != 1 || bad }' "$T/ep.cpp"; then
  ok 'コンストラクタの順が替わっても EP1-30 のリングを変える'
else ng 'コンストラクタの順が替わると違うリングを変える'; fi
if run "$T/ep0.cpp" "$FAC"; then ok '書き換えが当たる'; else ng '書き換えが当たらない'; exit 1; fi
has 'Circle の音のドライバを作らない' "$T/fac.cpp" 'new CUSBAudio' 0
has '音のドライバを関数で作る' "$T/fac.cpp" 'pResult = (*g_pPix68kNewUsbAudio) (pParent);' 1
has 'USB MIDI のドライバはそのまま' "$T/fac.cpp" 'new CUSBMIDIHostDevice (pParent);' 1
has '1 つの転送のパケットの数' "$T/req.h" 'MaxIsoPackets = 56;' 1
has 'TD Size に後ろのパケットの数を入れない' "$T/ep.cpp" 'nPackets-i-1' 0
has 'アイソクロナスのリングは 128' "$T/ep.cpp" '(pDesc->bmAttributes & 3) == 1 ? 128' 1
has 'ほかのリングの大きさはそのまま' "$T/ep.cpp" 'XHCI_CONFIG_TRANSFER_RING_SIZE, pXHCIDevice);' 2
has 'USB-FDD の書き換えが残っている' "$T/ep.cpp" 'g_pPix68kXHCIWaitHook;' 1
has '転送の時間切れはエンドポイントごとに変えられる' "$T/ep.cpp" 'm_nPix68kTimeout != 0 ? m_nPix68kTimeout : 3*HZ' 1
has '取り消せなかったエンドポイントには転送を出さない' "$T/ep.cpp" '|| m_bPix68kStuck)' 1
if grep -A3 -F 'if (!TransferAsync (pURB, nTimeoutMs))' "$T/ep.cpp" | grep -q 'm_bTransferCompleted = TRUE;'; then
  ok '転送を出せなかったら、待っている状態を戻す'; else ng '転送を出せなかったときに状態を戻さない'; fi
for v in First Last Bad; do has "m_nPix68k$v を 0 で始める" "$T/ep.h" "m_nPix68k$v[2] = {};" 1; done
has '時間切れの既定は変えない' "$T/ep.h" 'm_nPix68kTimeout = 0;' 1
has 'コマンドの時間切れの書き換えが残っている' "$T/cmd.cpp" 'void CXHCICommandManager::Pix68kHalt (void)' 1

# PIX68K_SAN=1 なら ASan / UBSan を付けて動かす
SAN=
[ -z "${PIX68K_SAN:-}" ] || SAN='-g -fsanitize=address,undefined -fno-sanitize-recover=all'
if command -v "$CXX" >/dev/null 2>&1; then
  awk '/^\/\/ ---- pix68k \(#650\)/ { on = 1 } on { print }' "$T/ep.cpp" > "$T/pix68k_iso.inc"
  awk '/^boolean CXHCIEndpoint::(TransferAsync|EnqueueTRB) \(/ { on = 1 } on { print } /^}/ { on = 0 }' "$T/ep.cpp" > "$T/pix68k_async.inc"
  awk '/^enum TXHCIRingType/ { on = 1 } on { print } /^};/ && seen { exit } /^class CXHCIRing\t/ { seen = 1 }' "$C/include/circle/usb/xhciring.h" > "$T/pix68k_ring.h"
  grep -v '^#include' "$C/lib/usb/xhciring.cpp" > "$T/pix68k_ring.inc"
  has 'TransferAsync() と EnqueueTRB() を取り出す' "$T/pix68k_async.inc" 'boolean CXHCIEndpoint::' 2
  if "$CXX" -std=c++17 -Wall -Wextra $SAN -I "$T" -I "$ROOT/tests/unit" "$ROOT/tests/unit/usb_iso_event_test.cpp" -o "$T/test" && "$T/test"; then
    ok '転送の終わりの決め方'
  else
    ng '転送の終わりの決め方'
  fi
else
  echo "skip: $CXX がないので、転送の終わりの決め方は確かめない"
fi
[ $fail -eq 0 ] && echo "all passed"
exit $fail
