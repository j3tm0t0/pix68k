#!/bin/sh
# 設定メニュー (#651) の画像を作る。使い方: tools/menu_mock/run.sh OUT_DIR [CGROM.DAT]
# CGROM.DAT がなければ、日本語は豆腐になる。zlib が要る
set -eu
[ $# -ge 1 ] || { sed -n '2,3p' "$0"; exit 2; }
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
c() { ${CXX:-c++} -O2 -std=c++17 -Wall -Wextra -I"$root/src" -I"$root/external/yac68k/include" -I"$root/tools/menu_mock" "$@"; }
c "$root/tools/menu_mock/shots.cpp" -lz -o "$work/menu_shots"
"$work/menu_shots" "${2:--}" "$1"
