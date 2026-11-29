// platform/inflate.h と platform/zip_entry.h (Pi だけで更新する機能 #438 が、配布の zip からカーネルを取り出す) のテスト
#include "platform/zip_entry.h"
#include "test_check.h"

#include <string>
#include <vector>

#include "zip_fixture.inc"

using namespace platform;

namespace {
// tests/unit/gen_zip_fixture.py の fill() と同じ
std::string fill(size_t n, size_t seed) {
    static const char kText[] = "the quick brown fox jumps over the lazy dog. ";
    std::string s(n, 0);
    for (size_t i = 0; i < n; i++) s[i] = kText[(i * 7 + i / 13 + seed) % (sizeof kText - 1)];
    return s;
}
// 取り出せたら中身、だめなら "!" と理由
std::string get(const std::vector<unsigned char>& zip, const char* name) {
    ZipEntry e;
    if (const char* why = findZipEntry(zip.data(), zip.size(), name, e)) return std::string("!") + why;
    if (e.size > (1u << 20)) return "!too large";
    std::vector<unsigned char> out(e.size + 1);
    if (const char* why = extractZipEntry(zip.data(), e, out.data())) return std::string("!") + why;
    return std::string((const char*)out.data(), e.size);
}
} // namespace

int main() {
    const std::vector<unsigned char> zip(kZip, kZip + sizeof kZip);
    CHECK_EQ(get(zip, "stored.txt") == fill(100, 1), true);
    CHECK_EQ(get(zip, "fixed.txt") == "aaaaaaaaaabbbbbbbbbbaaaaaaaaaa", true);
    CHECK_EQ(get(zip, "dir/dynamic.bin") == fill(5000, 2), true);
    CHECK_EQ(get(zip, "empty") == "", true);
    CHECK_EQ(get(zip, "none") == "!zip: file not found", true);
    CHECK_EQ(get(zip, "dynamic.bin") == "!zip: file not found", true); // 名前は全体が同じときだけ
    const std::vector<unsigned char> twice(kZipTwice, kZipTwice + sizeof kZipTwice);
    CHECK_EQ(get(twice, "a") == "!zip: the file is there twice", true);
    CHECK_EQ(crc32((const uint8_t*)"123456789", 9), 0xcbf43926u);

    // deflate の列だけ (圧縮しないブロックが 2 つ)
    {
        const std::string want = fill(300, 3) + fill(200, 4);
        std::vector<unsigned char> out(want.size());
        CHECK_EQ(inflateExact(kRawStored, sizeof kRawStored, out.data(), out.size()), true);
        CHECK_EQ(std::string(out.begin(), out.end()) == want, true);
        // 大きさが違えば断る (短い、長い)、入力が余っても断る
        CHECK_EQ(inflateExact(kRawStored, sizeof kRawStored, out.data(), out.size() - 1), false);
        std::vector<unsigned char> big(want.size() + 1);
        CHECK_EQ(inflateExact(kRawStored, sizeof kRawStored, big.data(), big.size()), false);
        std::vector<unsigned char> more(kRawStored, kRawStored + sizeof kRawStored);
        more.push_back(0);
        CHECK_EQ(inflateExact(more.data(), more.size(), out.data(), out.size()), false);
    }

    // 距離の符号が 1 つもない動的なブロック (文字だけ)。zlib は「A」に展開する
    {
        static const unsigned char kLiteralOnly[] = {0x05, 0xc0, 0x01, 0x05, 0x00, 0x00, 0x00, 0x00, 0xa0, 0x6d, 0xfd, 0x3f, 0x15, 0x01};
        unsigned char out[1] = {};
        CHECK_EQ(inflateExact(kLiteralOnly, sizeof kLiteralOnly, out, 1), true);
        CHECK_EQ(out[0], 'A');
    }

    // 途中で切れた zip は、どこで切っても取り出せない (終わりの記録がなくなる)
    for (size_t n = 0; n < zip.size(); n += 7) {
        const std::vector<unsigned char> cut(zip.begin(), zip.begin() + (long)n);
        CHECK_EQ(get(cut, "dir/dynamic.bin")[0], '!');
    }
    // 1 バイト壊した zip は、取り出せないか、取り出せたなら中身が正しい (CRC で分かる)。範囲の外を読み書きしない
    // (サニタイザ入りのビルドで確かめる)。ビットを 1 つ変えたものと、0xff にしたものを試す
    const char* const names[] = {"stored.txt", "fixed.txt", "dir/dynamic.bin"};
    const std::string wants[] = {fill(100, 1), "aaaaaaaaaabbbbbbbbbbaaaaaaaaaa", fill(5000, 2)};
    int refused = 0;
    for (size_t i = 0; i < zip.size(); i++) {
        for (int k = 0; k < 9; k++) {
            std::vector<unsigned char> bad = zip;
            bad[i] = k < 8 ? (unsigned char)(bad[i] ^ (1u << k)) : 0xff;
            for (int f = 0; f < 3; f++) {
                const std::string got = get(bad, names[f]);
                if (!got.empty() && got[0] == '!') refused++;
                else CHECK_EQ(got == wants[f], true);
            }
        }
    }
    CHECK_EQ(refused > 1000, true);
    // 展開した大きさを偽った zip (目録の大きさを小さくする) は、出力の場所を超えて書かない
    {
        ZipEntry e;
        CHECK_EQ(findZipEntry(zip.data(), zip.size(), "dir/dynamic.bin", e) == nullptr, true);
        e.size = 100;
        std::vector<unsigned char> out(100);
        CHECK_EQ(extractZipEntry(zip.data(), e, out.data()) != nullptr, true);
    }
    return finish();
}
