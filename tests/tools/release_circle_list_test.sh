#!/bin/sh
# 配布物に書く、書き換える Circle のファイルの一覧 (tools/make_release.sh) が、tools/build_baremetal.sh と同じかを調べる。
# build_baremetal.sh からは 2 通りに読む: 書き換えるファイルの変数 (NAME=lib/... など) と、rsync で上書きしないファイル。
# Wi-Fi の書き換え (tools/circle_wlan_patch.sh) の一覧は、make_release.sh がそのスクリプトから読むので、ここでは調べない
# 使い方: release_circle_list_test.sh <リポジトリ>
set -eu
export LC_ALL=C
ROOT=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# QEMU 用のビルドだけが書き換えるもの (配布するビルドでは、元のまま写す)
cat > "$T/except" <<'EOF'
lib/net/udpconnection.cpp
lib/usb/dwhcidevice.cpp
EOF
check() { # <build_baremetal.sh> <make_release.sh>: 食い違いを $T/diff に書く
  awk '/^[A-Z0-9_]+=(lib|include|addon)\/[^ ]*$/ { sub(/^[^=]*=/, ""); print }' "$1" | sort -u > "$T/vars"
  awk '{ for (i = 1; i < NF; i++) if ($i == "--exclude" && $(i + 1) ~ /^\/(lib|include|addon)\//) print substr($(i + 1), 2) }' "$1" | sort -u > "$T/excludes"
  awk '/tools\/build_baremetal.sh は Circle を写した先の次のファイルを書き換える"$/ { on = 1; next }
    /Circle のリポジトリの中身は変えない/ { on = 0 }
    on { gsub(/"/, " "); for (i = 1; i <= NF; i++) if ($i ~ /^(lib|include|addon)\//) print $i }' "$2" | sort > "$T/list"
  sort "$T/list" "$T/except" > "$T/want"
  [ -s "$T/list" ] && [ -s "$T/vars" ] && [ -s "$T/excludes" ] || { echo "一覧を読めない" > "$T/diff"; return 1; }
  { diff "$T/want" "$T/vars" && diff "$T/want" "$T/excludes"; } > "$T/diff"
}
BUILD=$ROOT/tools/build_baremetal.sh
RELEASE=$ROOT/tools/make_release.sh
if check "$BUILD" "$RELEASE"; then echo "ok: 一覧が同じ ($(wc -l < "$T/list" | tr -d ' ') 個)"; else
  echo "NG: 一覧が違う (< tools/make_release.sh、> tools/build_baremetal.sh)"; cat "$T/diff"; exit 1; fi
# 食い違いを見つけられるか: 1 つ減らした一覧と、書き換えを 1 つ増やしたビルド
sed 's# lib/usb/xhcieventmanager.cpp##' "$RELEASE" > "$T/release.sh"
if check "$BUILD" "$T/release.sh"; then echo "NG: 一覧から抜けても見つからない"; exit 1; fi
{ cat "$BUILD"; echo 'NEWCPP=lib/new.cpp'; } > "$T/build.sh"
if check "$T/build.sh" "$RELEASE"; then echo "NG: 書き換えが増えても見つからない"; exit 1; fi
echo "ok: 食い違いを見つける"
