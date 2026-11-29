#!/usr/bin/env python3
"""tests/unit/zip_fixture.inc (zip_entry_test.cpp が読む zip) を作り直す。
使い方: python3 tests/unit/gen_zip_fixture.py > tests/unit/zip_fixture.inc
中身は zip_entry_test.cpp の fill() と同じ式で作る。"""
import io, struct, sys, zipfile, zlib

TEXT = b"the quick brown fox jumps over the lazy dog. "

def fill(n, seed):
    return bytes(TEXT[(i * 7 + i // 13 + seed) % len(TEXT)] for i in range(n))

def emit(name, data):
    print(f"static const unsigned char {name}[] = {{")
    for i in range(0, len(data), 20):
        print("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 20]) + ",")
    print("};")

def build(entries, comment=b""):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.comment = comment
        for name, data, method in entries:
            info = zipfile.ZipInfo(name, date_time=(2026, 11, 27, 0, 0, 0))
            info.compress_type = method
            z.writestr(info, data, compresslevel=9 if method == zipfile.ZIP_DEFLATED else None)
    return buf.getvalue()

print("// tests/unit/gen_zip_fixture.py が作ったファイル。手で直さない。")
main = build([
    ("stored.txt", fill(100, 1), zipfile.ZIP_STORED),
    ("fixed.txt", b"aaaaaaaaaabbbbbbbbbbaaaaaaaaaa", zipfile.ZIP_DEFLATED),   # 固定のハフマン符号
    ("dir/dynamic.bin", fill(5000, 2), zipfile.ZIP_DEFLATED),                # 動的なハフマン符号
    ("empty", b"", zipfile.ZIP_STORED),
], comment=b"a comment")
emit("kZip", main)
emit("kZipTwice", build([("a", b"one", zipfile.ZIP_STORED), ("a", b"two", zipfile.ZIP_STORED)]))
# deflate の列だけ: 圧縮しないブロック (level 0) を 2 つ
c = zlib.compressobj(0, zlib.DEFLATED, -15)
raw = c.compress(fill(300, 3)) + c.flush(zlib.Z_FULL_FLUSH) + c.compress(fill(200, 4)) + c.flush()
emit("kRawStored", raw)
