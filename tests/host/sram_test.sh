#!/bin/sh
# ホスト版の SRAM のファイルの扱いを確かめる。
#   1. SRAM でないファイルを指したら、読まずに無視し、終了時にも書き換えない
#   2. 書き戻しは一時ファイルから rename で置き換える (一時ファイルが残らず、16KB のファイルになる)
#   3. 2 回目の起動で、そのファイルを読む
#   4. ベアメタル版の形式 (16KB + 後書き) のファイルも読む
#   5. SRAM の $ED0008 からの 4 バイト (メインメモリの容量) は、既定では起動時に 4MB に直る。--sram-memsize keep では直さない
#   6. 設定ファイルの sram= か sram_dir= が使えないときと、パスが長すぎるときは、ほかの保存先に書かない
# 使い方: sram_test.sh <pix68k> 。ROM がなければ 77 (ctest の SKIP_RETURN_CODE)
set -eu
PIX68K=$1
ROM_DIR=${PIX68K_ROM_DIR:-$HOME/.cache/pix68k/rom}
[ -f "$ROM_DIR/IPLROM.DAT" ] || { echo "SKIP: no IPLROM.DAT"; exit 77; }
WORK=$(mktemp -d)
# Windows (Git Bash / MSYS2) の sh は、exe に渡す /tmp/... を C:/.../Temp/... に変える。pix68k が表示するパスと grep で
# 比べるので、同じ C:/... の形にそろえる (cygpath はそれらの sh にだけある。ほかの OS では何もしない)
if command -v cygpath > /dev/null; then WORK=$(cygpath -m "$WORK"); fi
trap 'rm -rf "$WORK"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy

head -c 100 /dev/zero > "$WORK/sram.dat"
"$PIX68K" -r "$ROM_DIR" --frames 120 --no-wait --sram "$WORK/sram.dat" > "$WORK/out1.txt" 2>&1
cat "$WORK/out1.txt"
grep -q "is not a valid SRAM file (100 bytes); ignored, and it will not be overwritten" "$WORK/out1.txt" || { echo "NG: short SRAM file was not rejected"; exit 1; }
[ "$(wc -c < "$WORK/sram.dat" | tr -d ' ')" = 100 ] || { echo "NG: a file that is not SRAM was overwritten"; exit 1; }
rm "$WORK/sram.dat"
"$PIX68K" -r "$ROM_DIR" --frames 120 --no-wait --sram "$WORK/sram.dat" > "$WORK/out1.txt" 2>&1
cat "$WORK/out1.txt"
# ファイルがなければ、IPL ROM が初期化した SRAM で新しく作る (16KB)
size=$(wc -c < "$WORK/sram.dat" | tr -d ' ')
[ "$size" = 16384 ] || { echo "NG: SRAM file is $size bytes"; exit 1; }
if ls "$WORK" | grep -q tmp; then echo "NG: temporary file left"; ls "$WORK"; exit 1; fi

"$PIX68K" -r "$ROM_DIR" --frames 30 --no-wait --sram "$WORK/sram.dat" > "$WORK/out2.txt" 2>&1
cat "$WORK/out2.txt"
grep -q "^SRAM: $WORK/sram.dat" "$WORK/out2.txt" || { echo "NG: SRAM file was not read"; exit 1; }
# ベアメタル版の形式 (16KB + 後書き) も読める
python3 -c '
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
head = data + b"PX68SRAM" + struct.pack("<I", 3)
open(sys.argv[2], "wb").write(head + struct.pack("<I", zlib.crc32(head)))
' "$WORK/sram.dat" "$WORK/sram_bm.dat"
"$PIX68K" -r "$ROM_DIR" --frames 30 --no-wait --sram "$WORK/sram_bm.dat" > "$WORK/out3.txt" 2>&1
grep -q "^SRAM: $WORK/sram_bm.dat" "$WORK/out3.txt" || { cat "$WORK/out3.txt"; echo "NG: bare-metal SRAM file was not read"; exit 1; }
# SRAM の 8 バイト目からの 4 バイト (メインメモリの容量) を 16 進で読む / 書く
sram_mem() { python3 -c 'import sys; print(open(sys.argv[1], "rb").read()[8:12].hex())' "$1"; }
# set_sram_mem FILE HEX: FILE の 8 バイト目からの 4 バイトを HEX にする
set_sram_mem() { python3 -c 'import sys; f = open(sys.argv[1], "r+b"); f.seek(8); f.write(bytes.fromhex(sys.argv[2]))' "$1" "$2"; }
# check_mem 期待値 ログ 説明: SRAM のファイルの容量が期待値でなければ、ログを出して止める
check_mem() {
    got=$(sram_mem "$WORK/sram.dat")
    [ "$got" = "$1" ] && return 0
    cat "$2"
    echo "NG: $3 (memory size in SRAM: $got, want $1)"
    exit 1
}
# 新しく作ったとき、IPL ROM が書いた SRAM は 4MB になっている
check_mem 00400000 "$WORK/out1.txt" "memory size was not set to 4MB"
# boot_sram LOG [オプション...]: sram.dat を使って 30 フレーム動かし、出力を LOG に書く
boot_sram() {
    log=$1
    shift
    "$PIX68K" -r "$ROM_DIR" "$@" --frames 30 --no-wait --sram "$WORK/sram.dat" > "$log" 2>&1
}
# 2MB にしておき、keep で起動しても 2MB のまま
set_sram_mem "$WORK/sram.dat" 00200000
boot_sram "$WORK/keep.txt" --sram-memsize keep
check_mem 00200000 "$WORK/keep.txt" "--sram-memsize keep rewrote the memory size"
# オプションなし (fix) で起動すると 4MB に戻る
boot_sram "$WORK/fix.txt"
check_mem 00400000 "$WORK/fix.txt" "memory size was not set back to 4MB"

# 保存先を決められないとき。既定の ~/.cache/pix68k に書いていないことも見るので、HOME を替える
C=$WORK/cfg
mkdir -p "$C/dir" "$WORK/h/.cache/pix68k"
long=$(head -c 200 /dev/zero | tr '\0' x)
cfg_run() {
    HOME=$WORK/h "$PIX68K" -r "$ROM_DIR" --config "$C/pix68k.cfg" --frames 120 --no-wait "$@" > "$WORK/cfg.txt" 2>&1 ||
        { cat "$WORK/cfg.txt"; echo "NG: cfg run"; exit 1; }
}
nothing_saved() {
    grep -q '^SRAM: .*SRAM is not loaded or saved$' "$WORK/cfg.txt" || { cat "$WORK/cfg.txt"; echo "NG: $1: no message"; exit 1; }
    if grep -q '^SRAM saved' "$WORK/cfg.txt" || [ -n "$(find "$C" "$WORK/h" -type f ! -name '*.cfg')" ]; then
        cat "$WORK/cfg.txt"; echo "NG: $1: SRAM was saved"; exit 1
    fi
}
# 組み合わせの sram= / sram_dir= が長すぎるとき、pix68k.cfg の sram= に落とさない
printf 'sram=common.dat\n' > "$C/pix68k.cfg"
printf 'sram=%s\n' "$long" > "$C/pix68k-a.cfg"
cfg_run --profile a
nothing_saved "long sram= in a profile"
printf 'sram_dir=%s\n' "$long" > "$C/pix68k-a.cfg"
cfg_run --profile a
nothing_saved "long sram_dir= in a profile"
# 組み合わせなしで長すぎるときと、= がないとき、既定の場所に落とさない
printf 'sram_dir=%s\n' "$long" > "$C/pix68k.cfg"
cfg_run
nothing_saved "long sram_dir="
printf 'sram one.dat\n' > "$C/pix68k.cfg"
cfg_run
nothing_saved "sram without ="
# 空の値も、指定なしとはみなさない
printf 'sram=\nsram_dir=dir\n' > "$C/pix68k.cfg"
cfg_run
nothing_saved "empty sram="
printf 'sram_dir=\n' > "$C/pix68k.cfg"
cfg_run
nothing_saved "empty sram_dir="
printf 'sram=common.dat\n' > "$C/pix68k.cfg"
printf 'sram=\n' > "$C/pix68k-a.cfg"
cfg_run --profile a
nothing_saved "empty sram= in a profile"
# コマンドラインで指定すれば、そちらを使う
cfg_run --profile a --sram-dir "$C/dir"
[ -f "$C/dir/sram.dat" ] || { cat "$WORK/cfg.txt"; echo "NG: --sram-dir with a bad sram="; exit 1; }
rm "$C/dir/sram.dat"
# ファイル名を足すと長すぎるディレクトリ。途中で切れた名前 (dir/s など) に書かない
printf '# x\n' > "$C/pix68k.cfg"
slashes=$(head -c $((1018 - ${#C} - 4)) /dev/zero | tr '\0' /)
cfg_run --sram-dir "$C/dir$slashes"
nothing_saved "--sram-dir too long with the file name"
# 設定ファイル自身を指しても、書き換えない
printf 'sram=pix68k.cfg\n' > "$C/pix68k.cfg"
cfg_run
[ "$(cat "$C/pix68k.cfg")" = 'sram=pix68k.cfg' ] || { cat "$WORK/cfg.txt"; echo "NG: the settings file was overwritten"; exit 1; }
# リンク先のないシンボリックリンクは置き換えず、FIFO は開かない (開くと止まる)。Windows (MSYS2) では作れないので飛ばす
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*) ;;
*)
    ln -s "$C/none.dat" "$C/link.dat"
    mkfifo "$C/fifo.dat"
    for f in link fifo; do
        printf 'sram=%s.dat\n' $f > "$C/pix68k.cfg"
        cfg_run
        grep -q "^SRAM: cannot read .*/$f.dat; it will not be overwritten" "$WORK/cfg.txt" || { cat "$WORK/cfg.txt"; echo "NG: $f: no message"; exit 1; }
    done
    [ -L "$C/link.dat" ] && [ ! -e "$C/none.dat" ] && [ -p "$C/fifo.dat" ] || { echo "NG: a link or a FIFO was replaced"; exit 1; }
    ;;
esac
# 動いている間に、同じ名前で SRAM でないファイルができたら、書き換えない。起動が遅くてファイルが先にできたときも、
# 書き換えないことは同じなので、どちらの知らせでもよい
printf 'sram=late.dat\n' > "$C/pix68k.cfg"
( sleep 1; echo other > "$C/late.dat" ) &
"$PIX68K" -r "$ROM_DIR" --config "$C/pix68k.cfg" --no-audio --frames 180 > "$WORK/cfg.txt" 2>&1 || { cat "$WORK/cfg.txt"; echo "NG: late run"; exit 1; }
wait
cat "$WORK/cfg.txt"
[ "$(cat "$C/late.dat")" = other ] || { echo "NG: a file made while running was overwritten"; exit 1; }
grep -qE 'no longer a valid SRAM file; not saved|not be overwritten' "$WORK/cfg.txt" || { echo "NG: no message for a file made while running"; exit 1; }
# --config が長すぎるとき、途中で切れた名前の設定ファイルを読まない
pad=$(head -c $((1023 - ${#C} - 11)) /dev/zero | tr '\0' /)
rc=0
"$PIX68K" -r "$ROM_DIR" --config "$C/$pad/pix68k.cfgx" --frames 1 --no-wait > "$WORK/bad.txt" 2>&1 || rc=$?
[ $rc = 2 ] && grep -q '^--config: the path is too long' "$WORK/bad.txt" || { cat "$WORK/bad.txt"; echo "NG: long --config returned $rc"; exit 1; }
# コマンドラインの値が空か長すぎるなら、終了コード 2
for v in "" "$(head -c 1024 /dev/zero | tr '\0' x)"; do
    for o in --sram --sram-dir; do
        rc=0
        "$PIX68K" -r "$ROM_DIR" --frames 1 --no-wait $o "$v" > "$WORK/bad.txt" 2>&1 || rc=$?
        [ $rc = 2 ] || { cat "$WORK/bad.txt"; echo "NG: $o with a bad value returned $rc"; exit 1; }
    done
done
echo ok
