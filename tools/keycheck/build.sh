#!/bin/sh
# KEYCHK.R (X68000 のキー入力の確認、#491) を組み、それを入れた 2HD のイメージ (XDF) を作る。
#   tools/keycheck/build.sh [出力のディレクトリ]   (既定は build/keycheck)
# 組んだ KEYCHK.R は tools/keycheck/KEYCHK.R と比べ、違えば知らせる (コミットしてあるものを直すときは
# --update を付ける: tools/keycheck/build.sh --update)。
# 使うのは m68k の GNU binutils の as、objcopy、objdump: m68k-xelf- (elf2x68k)、m68k-linux-gnu- (Ubuntu の
# binutils-m68k-linux-gnu)、m68k-elf- のどれか。3 つがそろった組がなければ 77 で終わる (ctest の SKIP_RETURN_CODE)。
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
update=0
if [ "${1:-}" = "--update" ]; then
    update=1
    shift
fi
out=${1:-$here/../../build/keycheck}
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
"$prefix-as" -m68000 -o "$out/keycheck.o" "$here/keycheck.s"
# リンクしないので、絶対番地を書くと再配置が残り、その場所は 0 のまま出力される。.R は再配置できないので失敗にする
# (objdump が失敗したら set -e で止まるよう、パイプにせずファイルに出してから見る)
"$prefix-objdump" -r "$out/keycheck.o" > "$out/keycheck.reloc"
if grep -q '^[0-9a-f]\{8\} ' "$out/keycheck.reloc"; then
    echo "keycheck.o has relocations (KEYCHK.R must use only PC- or a5-relative addresses):" >&2
    cat "$out/keycheck.reloc" >&2
    exit 1
fi
# 比べるまで、コミットしてある KEYCHK.R を書き換えないよう、別の名前に出す (出力先が tools/keycheck でもよいように)
"$prefix-objcopy" -O binary "$out/keycheck.o" "$out/keycheck.bin"
if [ "$update" = 1 ]; then
    cp "$out/keycheck.bin" "$here/KEYCHK.R"
elif ! cmp -s "$out/keycheck.bin" "$here/KEYCHK.R"; then
    echo "the built KEYCHK.R differs from tools/keycheck/KEYCHK.R (run with --update after changing keycheck.s)" >&2
    exit 1
fi
[ "$out/KEYCHK.R" -ef "$here/KEYCHK.R" ] || cp "$out/keycheck.bin" "$out/KEYCHK.R"
python3 -I "$here/make_xdf.py" "$out/KEYCHK.XDF" "$here/KEYCHK.R"
echo "$out/KEYCHK.R $out/KEYCHK.XDF"
