#!/bin/sh
# Circle の USB ゲームパッドのドライバの書き換え (tools/circle_gamepad_patch.sh、#736) を確かめる。
#   使い方: tests/tools/circle_gamepad_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版に当たり、知らせを呼ぶ間だけレポートを読めること (submodule の external/circle がなければ飛ばす)
#   2. 書き換える行がなくなったら、スクリプトが失敗すること
#   3. ソニーのゲームパッドをどのドライバで動かすかが、書き換えの前提と同じこと (Circle が DualSense 専用のドライバを持つと、
#      書き換えは当たったまま、タッチパッドだけが動かなくなるため)
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
C=$ROOT/external/circle
PAD=$C/lib/usb/usbgamepad.cpp
PADH=$C/include/circle/usb/usbgamepad.h
PS4=$C/lib/usb/usbgamepadps4.cpp
[ -f "$PAD" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_gamepad_patch.sh

if sh "$PATCH" "$PAD" "$T/pad.cpp" "$PADH" "$T/pad.h" "$PS4" "$T/ps4.cpp" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
for f in pad ps4; do
  # 知らせを呼ぶ直前に覚え、直後に消す
  if awk '{ sub(/^\t+/, "") } /^m_pRawReport = pReport;/ { a = NR } /^m_nRawReportSize = nReportSize;$/ && NR == a + 1 { b = NR }
      /^\(\*m_pStatusHandler\) \(/ && NR == b + 1 { c = NR } /^m_pRawReport = 0;$/ && NR == c + 1 { d = NR }
      /^m_nRawReportSize = 0;$/ && NR == d + 1 { ok = 1 } END { exit !ok }' "$T/$f.cpp"; then
    ok "$f: 知らせの間だけ読める"
  else
    ng "$f: 知らせの前後の行が違う"
  fi
done
grep -q 'GetRawReport (void) const' "$T/pad.h" && ok '読む関数がある' || ng '読む関数がない'
# 足した行のほかは変えていない
for p in "$PAD $T/pad.cpp" "$PADH $T/pad.h" "$PS4 $T/ps4.cpp"; do
  # shellcheck disable=SC2086
  if diff $p | grep -q '^<'; then ng "元の行が変わった: $p"; else ok '元の行はそのまま'; fi
done

bad() { # <行> <どのファイルか>
  for f in "$PAD" "$PADH" "$PS4"; do
    if [ "$f" = "$2" ]; then L=$1 awk '$0 != ENVIRON["L"]' "$f"; else cat "$f"; fi > "$T/bad.$(basename "$f")"
  done
  if sh "$PATCH" "$T/bad.usbgamepad.cpp" "$T/o1" "$T/bad.usbgamepad.h" "$T/o2" "$T/bad.usbgamepadps4.cpp" "$T/o3" 2>/dev/null; then
    ng "行がなくても成功した: $1"
  else
    ok "行がないと失敗する: $1"
  fi
}
bad '		(*m_pStatusHandler) (m_nDeviceNumber-1, &m_State);' "$PAD"
bad '			(*m_pStatusHandler) (m_nDeviceNumber-1, &m_State);' "$PS4"
bad '	TGamePadStatusHandler *m_pStatusHandler;' "$PADH"
bad '	virtual void RegisterStatusHandler (TGamePadStatusHandler *pStatusHandler);' "$PADH"

FAC=$C/lib/usb/usbdevicefactory.cpp
sony() { # <usbdevicefactory.cpp>: ソニーの VID を見て作るドライバの一覧と、ほかの HID の機器をゲームパッドにするドライバ
  tr 'A-Z' 'a-z' < "$1" | awk '
    /^[ \t]*\/\// { next }
    { l = $0; while (match(l, /"ven54c[^"]*"/)) { n = n substr(l, RSTART + 1, RLENGTH - 2) " "; l = substr(l, RSTART + RLENGTH) } }
    match($0, /new cusb[a-z0-9]+/) { d = substr($0, RSTART + 4, RLENGTH - 4); if (n != "") print n d; else if (d == "cusbgamepadstandarddevice") print "generic " d; n = "" }'
}
cat > "$T/want" <<'END'
ven54c-268 cusbgamepadps3device
ven54c-5c4 ven54c-9cc cusbgamepadps4device
generic cusbgamepadstandarddevice
END
if sony "$FAC" | diff "$T/want" - > "$T/diff"; then
  ok 'DualSense は汎用のドライバ、DualShock 4 は PS4 のドライバで動く'
else
  ng 'ソニーのゲームパッドのドライバの振り分けが変わった (tools/circle_gamepad_patch.sh の「Circle を上げるときの確認」を見る)'
  cat "$T/diff"
fi
# DualSense 専用のドライバが増えたら、見つけられるか
awk '{ print } /new CUSBGamePadPS4Device/ { print "\t}\n\telse if (pName->Compare (\"ven54c-ce6\") == 0)\n\t{\n\t\tpResult = new CUSBGamePadPS5Device (pParent);" }' "$FAC" > "$T/fac5.cpp"
if sony "$T/fac5.cpp" | cmp -s "$T/want" -; then ng 'DualSense 専用のドライバが増えても見つからない'; else ok 'DualSense 専用のドライバが増えたら見つける'; fi
exit $fail
