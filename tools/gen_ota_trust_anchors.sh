#!/bin/sh
# src/platform/ota_trust_anchors.h (Pi だけで更新する機能 #438 が信じるルート証明書) を作り直す。
#   使い方: tools/gen_ota_trust_anchors.sh <brssl> <ルート証明書の PEM>... > src/platform/ota_trust_anchors.h
# brssl は BearSSL の道具 (https://www.bearssl.org/git/BearSSL を取ってきて make すると build/brssl にできる。external/bearssl には
# ビルドの仕組みを入れていない)。openssl も要る。
# PEM は OS の証明書の置き場などから取る。どれを入れたかは、できたファイルの先頭の一覧 (名前、期限、SHA-256) で分かる
set -eu
[ $# -ge 2 ] || { echo "usage: $0 <brssl> <pem>..." >&2; exit 2; }
BRSSL=$1; shift
echo "// tools/gen_ota_trust_anchors.sh が作ったファイル。手で直さない。"
echo "// Pi だけで更新する機能 (#438) が信じるルート証明書 (公開鍵と名前だけ。BearSSL の brssl ta の出力)。"
echo "// GitHub (github.com、*.githubusercontent.com) が今使っている認証局と、前に使っていた認証局のもの:"
for f in "$@"; do
  echo "//   $(openssl x509 -in "$f" -noout -subject -nameopt RFC2253 | sed 's/^subject=//')"
  echo "//     期限 $(openssl x509 -in "$f" -noout -enddate | sed 's/^notAfter=//')、$(openssl x509 -in "$f" -noout -fingerprint -sha256 | sed 's/^.*=/SHA-256 /')"
done
echo "#pragma once"
echo
echo "#include <bearssl.h>"
T=$(mktemp)
trap 'rm -f "$T"' EXIT
cat "$@" > "$T"
"$BRSSL" ta "$T" | sed -e 's/^static const br_x509_trust_anchor TAs\[/static const br_x509_trust_anchor kOtaTrustAnchors[/' \
  -e 's/^#define TAs_NUM /#define OTA_TRUST_ANCHORS_NUM /' -e 's/[[:space:]]*$//'
