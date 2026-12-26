#!/bin/sh
# XEiJ の instructiontest.x (実機の結果を持つ) / fputest.x (計算で求めた期待値を持つ。FMOVECR だけは実機の値) を
# run_x で動かし、失敗がないかを見る。
#   xeij_test.sh <run_x> <68000|68030|68060> <file.x> [テストの引数...]
# ファイルがなければ飛ばす (77)。XEiJ のファイルはリポジトリに入れない
#   xeij_test.sh <run_x> <cpu> <file.x> --allow N [テストの引数...]
#     失敗の合計が N 件までなら通す (既知の違い。fputest.x の期待値は計算で求めた値で、資料と食い違うものがあるため。
#     期待値そのものはリポジトリに書き写さず、件数だけを固定する。増えたら失敗)
RUNX=$1
CPU=$2
X=$3
shift 3
ALLOW=0
if [ "${1:-}" = "--allow" ]; then ALLOW=$2; shift 2; fi
[ -f "$X" ] || { echo "skip: $X がない"; exit 77; }
OUT=$("$RUNX" --cpu "$CPU" --limit 400000000000 "$X" "$@") || { echo "$OUT"; exit 1; }
echo "$OUT" | grep -E "^score|^tested:|ERROR"
echo "$OUT" | grep -q -E "failed[:=][0-9]" || exit 1
FAILED=$(echo "$OUT" | grep -E '^(score|tested:)' | sed -n -E 's/.*failed[:=]([0-9]+).*/\1/p' | awk '{s += $1} END {print s + 0}')
echo "失敗の合計: $FAILED (許す件数: $ALLOW)"
[ "$FAILED" -le "$ALLOW" ] || exit 1
exit 0
