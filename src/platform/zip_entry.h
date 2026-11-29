// メモリの上にある zip から、名前の合う 1 つのファイルを取り出す。Pi だけで更新する機能 (#438) が、配布の zip の中の
// カーネルを取り出すのに使う (pix68kcli の update.go の releaseSource.kernel() と同じ条件: 同じ名前が 2 つあれば断る)。
// zip64、暗号、分割は扱わない。入力は信用しない。ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include "platform/inflate.h"

namespace platform {

struct ZipEntry {
    size_t dataOffset = 0;  // 圧縮された中身の位置
    size_t packedSize = 0;
    size_t size = 0;        // 展開した大きさ
    uint32_t crc = 0;
    unsigned method = 0;    // 0 = そのまま、8 = deflate
};

namespace zip_detail {
inline uint32_t le16(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8; }
inline uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }
} // namespace zip_detail

// 見つかれば nullptr を返して e に入れる。なければ理由
inline const char* findZipEntry(const uint8_t* zip, size_t n, const char* name, ZipEntry& e) {
    using namespace zip_detail;
    constexpr size_t EOCD = 22, CEN = 46, LOC = 30;
    if (n < EOCD) return "zip: too short";
    // 終わりの記録 (注釈は 65535 バイトまで) を後ろから探す
    size_t eocd = n - EOCD;
    for (size_t back = 0;; back++, eocd--) {
        if (le32(zip + eocd) == 0x06054b50 && le16(zip + eocd + 20) == back) break;
        if (eocd == 0 || back == 0xffff) return "zip: no end record";
    }
    const uint32_t total = le16(zip + eocd + 10), cdSize = le32(zip + eocd + 12), cdOffset = le32(zip + eocd + 16);
    if (le16(zip + eocd + 4) != 0 || le16(zip + eocd + 6) != 0 || le16(zip + eocd + 8) != total) return "zip: multi-disk";
    if (total == 0xffff || cdSize == 0xffffffffu || cdOffset == 0xffffffffu) return "zip: zip64 not supported";
    if (cdOffset > eocd || cdSize > eocd - cdOffset) return "zip: bad directory";
    const size_t nameLen = strlen(name);
    bool found = false;
    size_t pos = cdOffset;
    const size_t end = (size_t)cdOffset + cdSize;
    for (uint32_t i = 0; i < total; i++) {
        if (end - pos < CEN || le32(zip + pos) != 0x02014b50) return "zip: bad directory";
        const uint8_t* c = zip + pos;
        const size_t fn = le16(c + 28), extra = le16(c + 30), comment = le16(c + 32);
        if (end - pos - CEN < fn + extra + comment) return "zip: bad directory";
        if (fn == nameLen && memcmp(c + CEN, name, fn) == 0) {
            if (found) return "zip: the file is there twice";
            found = true;
            if (le16(c + 8) & 0x0041) return "zip: encrypted"; // ビット 0 (暗号)、ビット 6 (強い暗号)
            e.method = le16(c + 10);
            e.crc = le32(c + 16);
            e.packedSize = le32(c + 20);
            e.size = le32(c + 24);
            const uint32_t loc = le32(c + 42);
            if (e.packedSize == 0xffffffffu || e.size == 0xffffffffu || loc == 0xffffffffu) return "zip: zip64 not supported";
            if (e.method != 0 && e.method != 8) return "zip: unknown compression";
            if (loc > cdOffset || cdOffset - loc < LOC || le32(zip + loc) != 0x04034b50) return "zip: bad file header";
            // 中身の位置は、ファイルの前のヘッダの名前と追加の欄の長さで決まる (目録のものとは違うことがある)
            const size_t skip = LOC + le16(zip + loc + 26) + le16(zip + loc + 28);
            if (skip > cdOffset - loc || e.packedSize > cdOffset - loc - skip) return "zip: bad file header";
            e.dataOffset = loc + skip;
            if (e.method == 0 && e.packedSize != e.size) return "zip: bad size";
        }
        pos += CEN + fn + extra + comment;
    }
    return found ? nullptr : "zip: file not found";
}

// e の中身を out (e.size バイト) に取り出し、CRC を確かめる
inline const char* extractZipEntry(const uint8_t* zip, const ZipEntry& e, uint8_t* out) {
    if (e.method == 0) memcpy(out, zip + e.dataOffset, e.size);
    else if (!inflateExact(zip + e.dataOffset, e.packedSize, out, e.size)) return "zip: cannot inflate";
    return crc32(out, e.size) == e.crc ? nullptr : "zip: CRC mismatch";
}

} // namespace platform
