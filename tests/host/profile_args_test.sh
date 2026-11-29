#!/bin/sh
# --profile の引数の読み方 (#231)。ROM もディスクも要らない (ROM の場所を空のディレクトリにして、テストパターンで終わる)
#   - ほかのオプションの値の "--profile" (--type "--profile") を --profile と取り違えない (--config がないと断られていた)
#   - --config の隣に pix68k-<名前>.cfg がなければ、終了コード 2 で終わる
#   - あれば受け付けて、テストパターンを出して終わる
#   - --sprite-ram の値に "--config" / "--profile" を書いたら、それを設定ファイルや組み合わせとして読まず、
#     --sprite-ram の値の誤りとして終了コード 2 で終わる (#456)
# 使い方: profile_args_test.sh <pix68k>
set -u
BIN=$1
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
ng=0
# 調べる引数を先に置く (後ろにほかの引数がある形。前の作りは --profile の次の引数を値として拾った)
run() { "$BIN" "$@" -r "$WORK/rom" --frames 1 --no-sram --no-audio > "$WORK/out.txt" 2>&1; }
mkdir -p "$WORK/rom"
run --type "--profile"
rc=$?
if [ $rc != 0 ] || ! grep -q "showing the test pattern" "$WORK/out.txt"; then
    cat "$WORK/out.txt"; echo "NG: --type \"--profile\" was read as --profile (exit $rc)"; ng=1
fi
printf 'osd = off\n' > "$WORK/pix68k.cfg"
run --config "$WORK/pix68k.cfg" --profile nothere
rc=$?
if [ $rc != 2 ]; then cat "$WORK/out.txt"; echo "NG: --profile with no file: exit $rc (want 2)"; ng=1; fi
printf '# test\nscale = off\n' > "$WORK/pix68k-t1.cfg"
run --config "$WORK/pix68k.cfg" --profile t1 --type "--profile"
rc=$?
if [ $rc != 0 ] || ! grep -q "showing the test pattern" "$WORK/out.txt"; then
    cat "$WORK/out.txt"; echo "NG: --profile t1: exit $rc"; ng=1
fi
# --sprite-ram の値 (#456)。--config の値はないファイルにする (前の作りは先にそれを設定ファイルとして読もうとした)
for v in --config --profile; do
    run --sprite-ram "$v" "$WORK/nothere.cfg"
    rc=$?
    if [ $rc != 2 ] || ! grep -q -- "--sprite-ram: must be 32k or 64k: $v" "$WORK/out.txt"; then
        cat "$WORK/out.txt"; echo "NG: --sprite-ram $v: exit $rc (want 2 and the --sprite-ram message)"; ng=1
    fi
done
run --sprite-ram 64k
rc=$?
if [ $rc != 0 ] || ! grep -q "showing the test pattern" "$WORK/out.txt"; then
    cat "$WORK/out.txt"; echo "NG: --sprite-ram 64k: exit $rc"; ng=1
fi
[ $ng = 0 ] && echo "OK: --profile arguments"
exit $ng
