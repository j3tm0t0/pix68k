#!/bin/sh
# Circle のタイマの書き換え (tools/circle_timer_patch.sh、#571) を確かめる。
#   使い方: tests/tools/circle_timer_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版に当たり、AArch64 の GetClockTicks() と GetClockTicks64() が counterToTicks() を使うこと。
#      ほかの所 (AArch32、システムタイマ) は変えないこと (submodule の external/circle がなければ飛ばす)
#   2. 試験用の秒数を付けると、その 2 か所でだけカウンタに値を足すこと。1〜86400 の数でなければ失敗すること
#   3. 書き換える行がなくなったら、スクリプトが失敗すること
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
SRC=$ROOT/external/circle/lib/timer.cpp
[ -f "$SRC" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_timer_patch.sh

if sh "$PATCH" "$SRC" "$T/out.cpp" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
cnt() { grep -cF "$1" "$2"; }
[ "$(cnt '#include <circle/pix68k_counter_ticks.h>' "$T/out.cpp")" = 1 ] && ok 'ヘッダを読む' || ng 'ヘッダを読まない'
[ "$(cnt 'return (unsigned) platform::counterToTicks (nCNTPCT, nCNTFRQ, CLOCKHZ);' "$T/out.cpp")" = 1 ] && ok 'GetClockTicks() を置き換えた' || ng 'GetClockTicks()'
[ "$(cnt '	return platform::counterToTicks (nCNTPCT, nCNTFRQ, CLOCKHZ);' "$T/out.cpp")" = 1 ] && ok 'GetClockTicks64() を置き換えた' || ng 'GetClockTicks64()'
[ "$(cnt 'CLOCKHZ / nCNTFRQ' "$T/out.cpp")" = 0 ] && ok '元の掛け算が残っていない' || ng '元の掛け算が残っている'
[ "$(cnt 'tickWrapTestOffset' "$T/out.cpp")" = 0 ] && ok '試験用の値を足さない' || ng '既定のビルドで試験用の値を足す'
# 変えたのは 3 行だけ (足した #include、置き換えた 2 行)。AArch32 の return static_cast<u64> (nCNTPCTHigh) ... などはそのまま
if [ "$(diff "$SRC" "$T/out.cpp" | grep -c '^[<>]')" = 5 ]; then ok 'ほかの行は変えない'; else ng "ほかの行も変わった: $(diff "$SRC" "$T/out.cpp")"; fi

if sh "$PATCH" "$SRC" "$T/wrap.cpp" 180 2>"$T/err"; then ok '試験用の秒数を付けても当たる'; else ng "試験用で当たらない: $(cat "$T/err")"; fi
[ "$(cnt 'nCNTPCT += platform::tickWrapTestOffset (nCNTFRQ, 180);' "$T/wrap.cpp")" = 2 ] && ok '試験用の値を 2 か所で足す' || ng '試験用の値の数が違う'
for bad in 1x '' 0 000 86401 1000000; do
  if sh "$PATCH" "$SRC" "$T/bad.cpp" "$bad" 2>/dev/null; then ng "使えない秒数で成功した: '$bad'"; else ok "使えない秒数は失敗する: '$bad'"; fi
done
# 0 から始まる数は 10 進数として読む (C++ のリテラルにそのまま書くと 8 進数になる)
if sh "$PATCH" "$SRC" "$T/w010.cpp" 010 2>/dev/null && [ "$(cnt 'tickWrapTestOffset (nCNTFRQ, 10);' "$T/w010.cpp")" = 2 ]; then
  ok '010 は 10 秒'
else
  ng '010 を 10 秒にしない'
fi
sh "$PATCH" "$SRC" "$T/w86400.cpp" 86400 2>/dev/null && ok '86400 秒は使える' || ng '86400 秒で失敗した'

for line in '	return (unsigned) (nCNTPCT * CLOCKHZ / nCNTFRQ);' '	return nCNTPCT * CLOCKHZ / nCNTFRQ;' '#include <circle/timer.h>'; do
  L=$line awk '$0 != ENVIRON["L"]' "$SRC" > "$T/bad.cpp"
  if sh "$PATCH" "$T/bad.cpp" "$T/o2.cpp" 2>/dev/null; then ng "行がなくても成功した: $line"; else ok "行がないと失敗する: $line"; fi
done
exit $fail
