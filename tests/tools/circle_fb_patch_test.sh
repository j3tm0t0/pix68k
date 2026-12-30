#!/bin/sh
# Circle のフレームバッファの書き換え (tools/circle_fb_patch.sh) を確かめる。
#   使い方: tests/tools/circle_fb_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版に当たり、足した行のほかは元のままであること (submodule の external/circle がなければ飛ばす)
#   2. 書き換える行がなくなったら、スクリプトが失敗すること
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
SRC=$ROOT/external/circle/lib/bcmframebuffer.cpp
[ -f "$SRC" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_fb_patch.sh

if sh "$PATCH" "$SRC" "$T/out.cpp" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
if diff "$SRC" "$T/out.cpp" | grep -q '^<'; then ng '元の行が消えた'; else ok '元の行はすべて残っている'; fi
# 番地が 0 でないことを、ファームウェアに頼む (GetTags) 前に見る
if awk '$0 == "boolean CBcmFrameBuffer::Initialize (void)" { on = 1 }
        on && /g_Pix68kFrameBuffer\[0\] != 0/ { a = NR }
        on && /GetTags \(&m_InitTags/ { exit !(a > 0 && a < NR) }' "$T/out.cpp"; then
  ok 'ファームウェアに頼む前に見る'
else
  ng '置く場所が違う'
fi
for line in '	SetDisplay ();' 'boolean CBcmFrameBuffer::Initialize (void)'; do
  L=$line awk '$0 != ENVIRON["L"]' "$SRC" > "$T/bad.cpp"
  if sh "$PATCH" "$T/bad.cpp" "$T/o2.cpp" 2>/dev/null; then ng "行がなくても成功した: $line"; else ok "行がないと失敗する: $line"; fi
done
exit $fail
