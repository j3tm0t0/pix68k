#!/bin/sh
# 日本語 (非 ASCII) を含むパスの設定ファイルを、ホスト版が --config で読めること。ROM は要らない。
# Windows では、pix68k.exe に埋め込んだマニフェスト (host/windows/utf8.manifest) で argv と fopen が UTF-8 になる。
# マニフェストがないと、argv の「表」などが ? に化けて「--config: cannot read」で終わる
#   使い方: utf8_config_test.sh <pix68k>
set -eu
PIX68K=$1
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
DIR="$WORK/日本語表 ソフト"
mkdir -p "$DIR"
# 知らないキーは、設定ファイルのパスを付けて知らせる。読めたことと、パスが化けずに出ることを、その行で確かめる。
# 先頭に UTF-8 の BOM を付けておく (読み飛ばせなければ、キーの頭に BOM が付いたまま出て、下の grep に合わない)
printf '\357\273\277utf8_test_key=1\n' > "$DIR/pix68k.cfg"
"$PIX68K" --config "$DIR/pix68k.cfg" --test-pattern --frames 3 --no-sram --no-audio > "$WORK/out.txt" 2>&1 || {
  cat "$WORK/out.txt"
  echo "NG: pix68k failed"
  exit 1
}
cat "$WORK/out.txt"
grep -q '日本語表 ソフト/pix68k.cfg: unknown key: utf8_test_key' "$WORK/out.txt" || { echo "NG: the config file was not read"; exit 1; }
echo ok
