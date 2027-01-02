#!/bin/sh
# FatFs の f_read() の書き換え (tools/fatfs_run_patch.sh、#801) を確かめる。読み込みの中身は fatfs_run_test が見る。
#   使い方: tests/tools/fatfs_run_patch_test.sh <リポジトリの場所>
#   1. Circle の今の版に当たり、f_read() だけが変わること (submodule の external/circle がなければ飛ばす)
#   2. f_read() の中の書き換える行が変わったら、f_write() に同じ行が残っていても失敗し、書き出す先に触らないこと
set -u
ROOT=$1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
SRC=$ROOT/external/circle/addon/fatfs/ff.c
[ -f "$SRC" ] || { echo "skip: external/circle がない"; exit 0; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/fatfs_run_patch.sh

if sh "$PATCH" "$SRC" "$T/out.c" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
# 関数 $2 の中身。$3 が in なら関数の中、out なら関数と足した関数を除いた残り
part() {
  awk -v top="FRESULT $2 (" -v want="$3" '
    /^#if FF_USE_FASTSEEK$/ { held = $0; next }
    held != "" { if (index($0, "/* pix68k (#801)") == 1) skip = 1; else if (!on && !skip && want == "out") print held; else if (on && want == "in") print held; held = "" }
    skip { if ($0 == "#endif") { skip = 0; blank = 1 } next }
    blank { blank = 0; if ($0 == "") next }
    $0 == top { on = 1 }
    on == (want == "in") { print }
    on && $0 == "}" { on = 0 }' "$1"
}
part "$SRC" f_read out > "$T/a"; part "$T/out.c" f_read out > "$T/b"
if [ -s "$T/a" ] && cmp -s "$T/a" "$T/b"; then ok 'f_read() のほかは変わらない'; else ng 'f_read() のほかも変わった'; fi
part "$T/out.c" f_read in > "$T/body"
[ "$(grep -c 'cc = pix68k_run(fp, fs->csize - csect, cc, rbuff);' "$T/body")" = 1 ] && ok '境目の先まで読む' || ng '境目の先まで読む'
[ "$(grep -c 'fp->clust += (csect + cc - 1) / fs->csize;' "$T/body")" = 1 ] && ok 'クラスタの番号を進める' || ng 'クラスタの番号を進める'

# $1: 説明、$2: f_read() の中だけに当てる awk の文
broken() {
  awk "\$0 == \"FRESULT f_read (\" { on = 1 } on { $2 } { print } on && \$0 == \"}\" { on = 0 }" "$SRC" > "$T/bad.c"
  if cmp -s "$SRC" "$T/bad.c"; then ng "壊せていない: $1"; return; fi
  echo old > "$T/o2.c"
  if sh "$PATCH" "$T/bad.c" "$T/o2.c" 2>/dev/null; then ng "成功した: $1"; else ok "失敗する: $1"; fi
  [ "$(cat "$T/o2.c")" = old ] && [ ! -e "$T/o2.c.new" ] && ok '書き出す先は元のまま' || ng "書き出す先を変えた: $1"
}
broken 'f_read() の cc の行に括弧が付いた' 'sub(/cc = fs->csize - csect;/, "cc = (fs->csize - csect);")'
broken 'f_read() の cc の行がない' 'if (index($0, "cc = fs->csize - csect;")) next'
broken 'f_read() の rcnt の行が変わった' 'sub(/rcnt = SS\(fs\) \* cc;/, "rcnt = cc * SS(fs);")'
broken 'f_read() の cc の行が 2 つある' 'if (index($0, "cc = fs->csize - csect;")) print'
broken 'f_read() の最初の行が変わった' 'sub(/^FRESULT f_read \($/, "FRESULT f_read(")'
exit $fail
