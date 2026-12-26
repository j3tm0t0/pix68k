#!/bin/sh
# Circle の USB MIDI のドライバの書き換え (tools/circle_usbmidi_patch.sh。#649) を確かめる。
#   使い方: tests/tools/circle_usbmidi_patch_test.sh <リポジトリの場所>
#   1. 今の Circle (submodule の external/circle。なければ飛ばす) を書き換えられ、足した関数と呼び出しが入ること
#   2. 書き換える行がなくなったときに、スクリプトが失敗すること (気づかずに、足りないままビルドしない)
set -u
ROOT=$1
PATCH=$ROOT/tools/circle_usbmidi_patch.sh
CPP=$ROOT/external/circle/lib/usb/usbmidihost.cpp
H=$ROOT/external/circle/include/circle/usb/usbmidihost.h
DEV=$ROOT/external/circle/lib/usb/usbdevice.cpp
DEVH=$ROOT/external/circle/include/circle/usb/usbdevice.h
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
if [ ! -f "$CPP" ] || [ ! -f "$H" ]; then
  echo "skip: external/circle がない"
  exit 0
fi
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

if sh "$PATCH" "$CPP" "$T/out.cpp" "$H" "$T/out.h" "$DEV" "$T/dev.cpp" "$DEVH" "$T/dev.h" 2>"$T/err"; then ok '今の Circle を書き換えられる'; else ng "書き換えに失敗: $(cat "$T/err")"; fi
has() { if grep -qF -- "$3" "$2"; then ok "$1"; else ng "$1: '$3' がない"; fi; }
once() { if [ "$(grep -cF -- "$3" "$2")" = 1 ]; then ok "$1 (1 か所)"; else ng "$1: '$3' が 1 か所でない"; fi; }
has 'ヘッダに送信の関数' "$T/out.h" 'boolean Pix68kSend (const void *pData, unsigned nLength);'
has '送信の実装' "$T/out.cpp" 'boolean CUSBMIDIHostDevice::Pix68kSend (const void *pData, unsigned nLength)'
has '待たない転送を使う' "$T/out.cpp" 'if (!GetHost ()->SubmitAsyncRequest (pURB))'
once '抜いたときに、終わらなかった転送の要求を消す' "$T/out.cpp" 'delete m_pPix68kURB;'
once '抜いたときに、転送のバッファを消す' "$T/out.cpp" 'delete [] m_pPix68kAlloc;'
# 上の 2 つは、コントローラが転送を参照しなくなってから消す: CXHCIUSBDevice は CUSBDevice を継ぎ、そのデストラクタ (CUSBDevice が
# ドライバを消すより先に動く) でスロットを止めて外し、外したスロットへの転送の知らせは捨てること
XC=$ROOT/external/circle/lib/usb/xhciusbdevice.cpp
if grep -q '^class CXHCIUSBDevice : public CUSBDevice' "$ROOT/external/circle/include/circle/usb/xhciusbdevice.h" &&
   awk '/^CXHCIUSBDevice::~CXHCIUSBDevice/ { i = 1 } i && /DisableSlot \(/ { d = 1 } i && d && /FreeSlot \(/ { f = 1 } i && /^}/ { exit } END { exit !f }' "$XC" &&
   awk '/^CUSBDevice::~CUSBDevice/ { i = 1 } i && /delete \(m_pFunction/ { f = 1 } i && /^}/ { exit } END { exit !f }' "$DEV" &&
   awk '/^void CXHCISlotManager::TransferEvent/ { i = 1 } i && /m_pUSBDevice\[uchSlotID-1\] == 0/ { getline; getline; if (/return;/) f = 1 } i && /^}/ { exit } END { exit !f }' "$ROOT/external/circle/lib/usb/xhcislotmanager.cpp"; then
  ok 'スロットを外してからドライバを消す (Circle の側)'
else
  ng 'Circle の装置の消し方が変わった。Pix68kUnregister () で転送の要求とバッファを消してよいか確かめること'
fi
has '止めたあとは転送を出さない' "$T/out.cpp" '|| m_bPix68kSending || m_bPix68kStopped'
once 'Configure() が一覧に足す' "$T/out.cpp" 'Pix68kRegister ();'
once 'デストラクタが一覧から外す' "$T/out.cpp" 'Pix68kUnregister ();'
once 'ケーブルの数を覚える' "$T/out.cpp" '->bNumEmbMIDIJack;'
if awk '$0 == "CUSBMIDIHostDevice::~CUSBMIDIHostDevice (void)" { getline a; getline b; if (a == "{" && index(b, "Pix68kUnregister ();")) f = 1 } END { exit !f }' "$T/out.cpp"; then
  ok 'デストラクタの頭で外す'
else
  ng 'デストラクタの頭に Pix68kUnregister () がない'
fi
once '製品名を写す' "$T/dev.cpp" 'strncpy (m_Pix68kProduct, Product.c_str (), sizeof m_Pix68kProduct - 1);'
has '製品名を返す' "$T/dev.h" 'const char *Pix68kProduct (void) const'
# 元の行は消していない (足すだけ)
for p in "$CPP $T/out.cpp" "$H $T/out.h" "$DEV $T/dev.cpp" "$DEVH $T/dev.h"; do
  set -- $p
  if [ "$(diff "$1" "$2" | grep -c '^<')" = 0 ]; then ok "元の行が残る: $(basename "$2")"; else ng "元の行が消えた: $(basename "$2")"; fi
done

must_fail() { # $1: 説明、$2: 壊した .cpp、$3: 壊した .h、$4: 壊した usbdevice.cpp、$5: 壊した usbdevice.h
  if sh "$PATCH" "$2" "$T/x.cpp" "$3" "$T/x.h" "${4:-$DEV}" "$T/y.cpp" "${5:-$DEVH}" "$T/y.h" 2>/dev/null; then ng "$1 のに成功した"; else ok "$1 と失敗する"; fi
}
grep -vF 'RegisterSendEventsHandler (SendEventsHandler, this);' "$CPP" > "$T/a.cpp"
must_fail 'Configure() の足す場所がない' "$T/a.cpp" "$H"
grep -vF 'assert (m_pEndpointOut != 0);' "$CPP" > "$T/b.cpp"
must_fail '送信のエンドポイントを作る所がない' "$T/b.cpp" "$H"
awk '$0 == "CUSBMIDIHostDevice::~CUSBMIDIHostDevice (void)" { print; getline; print "// moved"; next } { print }' "$CPP" > "$T/c.cpp"
must_fail 'デストラクタの次の行が { でない' "$T/c.cpp" "$H"
grep -vx 'private:' "$H" > "$T/d.h"
must_fail 'ヘッダに private: がない' "$CPP" "$T/d.h"
grep -vF 'CString SerialNumber;' "$DEV" > "$T/e.cpp"
must_fail '製品名を写す場所がない' "$CPP" "$H" "$T/e.cpp"
grep -vF 'Product = USBString.Get ();' "$DEV" > "$T/f.cpp"
must_fail '製品名を読む所がない' "$CPP" "$H" "$T/f.cpp"
grep -vF 'm_pFunction[USBDEV_MAX_FUNCTIONS];' "$DEVH" > "$T/g.h"
must_fail 'usbdevice.h に足す場所がない' "$CPP" "$H" "$DEV" "$T/g.h"
exit $fail
