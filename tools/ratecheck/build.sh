#!/bin/sh
# RATECHK.R (画面の周期と音の高さの確認、#508) を組み、それを入れた 2HD のイメージ (XDF) を作る。
#   tools/ratecheck/build.sh [出力のディレクトリ]   (既定は build/ratecheck)
# 組んだ RATECHK.R は tools/ratecheck/RATECHK.R と比べ、違えば知らせる (コミットしてあるものを直すときは
# --update を付ける: tools/ratecheck/build.sh --update)。
# 使うのは m68k の GNU binutils の as、objcopy、objdump: m68k-xelf- (elf2x68k)、m68k-linux-gnu- (Ubuntu の
# binutils-m68k-linux-gnu)、m68k-elf- のどれか。3 つがそろった組がなければ 77 で終わる (ctest の SKIP_RETURN_CODE)。
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
update=0
if [ "${1:-}" = "--update" ]; then
    update=1
    shift
fi
out=${1:-$here/../../build/ratecheck}
mkdir -p "$out"
for p in m68k-xelf m68k-linux-gnu m68k-elf; do
    if command -v "$p-as" >/dev/null 2>&1 && command -v "$p-objcopy" >/dev/null 2>&1 &&
        command -v "$p-objdump" >/dev/null 2>&1; then
        prefix=$p
        break
    fi
done
if [ -z "${prefix:-}" ]; then
    echo "no m68k assembler (m68k-xelf-as, m68k-linux-gnu-as, m68k-elf-as)" >&2
    exit 77
fi
"$prefix-as" -m68000 -o "$out/ratecheck.o" "$here/ratecheck.s"
# リンクしないので、絶対番地を書くと再配置が残り、その場所は 0 のまま出力される。.R は再配置できないので失敗にする
# (objdump が失敗したら set -e で止まるよう、パイプにせずファイルに出してから見る)
"$prefix-objdump" -r "$out/ratecheck.o" > "$out/ratecheck.reloc"
if grep -q '^[0-9a-f]\{8\} ' "$out/ratecheck.reloc"; then
    echo "ratecheck.o has relocations (RATECHK.R must use only PC- or a5-relative addresses):" >&2
    cat "$out/ratecheck.reloc" >&2
    exit 1
fi
# 比べるまで、コミットしてある RATECHK.R を書き換えないよう、別の名前に出す (出力先が tools/ratecheck でもよいように)
"$prefix-objcopy" -O binary "$out/ratecheck.o" "$out/ratecheck.bin"
if [ "$update" = 1 ]; then
    cp "$out/ratecheck.bin" "$here/RATECHK.R"
elif ! cmp -s "$out/ratecheck.bin" "$here/RATECHK.R"; then
    echo "the built RATECHK.R differs from tools/ratecheck/RATECHK.R (run with --update after changing ratecheck.s)" >&2
    exit 1
fi
[ "$out/RATECHK.R" -ef "$here/RATECHK.R" ] || cp "$out/ratecheck.bin" "$out/RATECHK.R"
python3 -I "$here/../keycheck/make_xdf.py" "$out/RATECHK.XDF" "$here/RATECHK.R"
echo "$out/RATECHK.R $out/RATECHK.XDF"
