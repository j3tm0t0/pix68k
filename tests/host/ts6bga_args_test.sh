#!/bin/sh
# ホスト版の --ts6bga と --ts6bga-screenshot (#470):
#   - 値の誤りは終了コード 2。値に "--config" を書いても設定ファイルとして読まない
#   - --ts6bga がないとき、--test-pattern か --fuk-read と一緒のときの --ts6bga-screenshot は終了コード 2
#   - IPL ROM がなく試験の画面になったら、書かずに終了コード 1
#   - 2 つめの引数が rom のときは、ROM ($HOME/.cache/pix68k/rom/IPLROM.DAT) を使うものだけを見る (なければ 77 で飛ばす):
#     つないで起動し、ドライバなしの VRAM (CR が 0 なので 8x1) を
#     35 バイト (ヘッダ 11 バイト + 24 バイト) の PPM に書いて終了コード 0。書けない場所なら終了コード 1
# 使い方: ts6bga_args_test.sh <pix68k> [rom]
set -u
BIN=$1
MODE=${2:-}
WORK=$(mktemp -d) || exit 1
trap 'rm -rf "$WORK"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
ng=0
# expect <終了コード> <出力に含むはずの文字列> <引数...>
expect() {
    want=$1 text=$2
    shift 2
    "$BIN" "$@" --frames 3 --no-sram --no-audio > "$WORK/out.txt" 2>&1
    rc=$?
    if [ "$rc" -ne "$want" ] || ! grep -q -F -- "$text" "$WORK/out.txt"; then
        cat "$WORK/out.txt"
        echo "NG: $*: exit $rc (want $want and \"$text\")"
        ng=1
    fi
}
if [ "$MODE" != rom ]; then
    expect 2 "--ts6bga: must be 0, 1 or 2: 3" --ts6bga 3
    expect 2 "--ts6bga: must be 0, 1 or 2: --config" --ts6bga --config "$WORK/nothere.cfg"
    expect 2 "--ts6bga-screenshot: needs --ts6bga 1 or 2" --ts6bga-screenshot "$WORK/a.ppm"
    expect 2 "--ts6bga-screenshot: needs --ts6bga 1 or 2" --ts6bga-screenshot --config
    expect 2 "--ts6bga-screenshot: needs --ts6bga 1 or 2" --ts6bga 0 --ts6bga-screenshot "$WORK/a.ppm"
    expect 2 "--ts6bga-screenshot: cannot be used with --test-pattern" --ts6bga 1 --ts6bga-screenshot "$WORK/a.ppm" --test-pattern
    expect 2 "--ts6bga-screenshot: cannot be used with --fuk-read" --ts6bga 1 --ts6bga-screenshot "$WORK/a.ppm" --fuk-read 0 "$WORK/fd.xdf"
    mkdir -p "$WORK/norom"
    expect 1 "--ts6bga-screenshot: not written (no X68000 without the IPL ROM)" -r "$WORK/norom" --ts6bga 1 --ts6bga-screenshot "$WORK/a.ppm"
    [ -e "$WORK/a.ppm" ] && { echo "NG: a.ppm was written"; ng=1; }
else
    [ -f "$HOME/.cache/pix68k/rom/IPLROM.DAT" ] || exit 77
    # 出力のパスは見ない (Windows の sh は渡すパスを C:/... に書き直す)
    expect 0 "ts6bga screenshot 8x1: " --ts6bga 2 --ts6bga-screenshot "$WORK/b.ppm"
    grep -q -F 'TS-6BGA at $EF0000' "$WORK/out.txt" || { cat "$WORK/out.txt"; echo "NG: no 'TS-6BGA at \$EF0000'"; ng=1; }
    size=$(wc -c < "$WORK/b.ppm" | tr -d ' ')
    [ "$size" = 35 ] || { echo "NG: b.ppm is $size bytes (want 35)"; ng=1; }
    printf 'P6\n8 1\n255\n' > "$WORK/head.txt"
    head -c 11 "$WORK/b.ppm" | cmp -s - "$WORK/head.txt" || { echo "NG: b.ppm header"; ng=1; }
    expect 1 "--ts6bga-screenshot: cannot open " --ts6bga 1 --ts6bga-screenshot "$WORK/nothere/c.ppm"
    grep -q -F 'TS-6BGA at $EE0000' "$WORK/out.txt" || { cat "$WORK/out.txt"; echo "NG: no 'TS-6BGA at \$EE0000'"; ng=1; }
fi
[ $ng = 0 ] && echo "OK: --ts6bga arguments"
exit $ng
