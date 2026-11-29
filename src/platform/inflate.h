// deflate (RFC 1951) の展開。Pi だけで更新する機能 (#438) が、配布の zip の中のカーネルを取り出すのに使う。
// 入力も出力もメモリの上に全部あるものだけを扱う (途中から続ける形ではない)。入力は信用しない: どの読み書きも範囲を確かめ、
// 正しくない入力では false を返す。ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

namespace inflate_detail {
constexpr int MAX_BITS = 15;
constexpr int MAX_LIT = 288;
constexpr int MAX_DIST = 30;

struct In {
    const uint8_t* p;
    size_t n, pos = 0;
    uint32_t bits = 0;
    int count = 0;
    bool bad = false;
    // need (0〜16) ビットを下の桁から読む。足りなければ bad
    uint32_t get(int need) {
        while (count < need) {
            if (pos >= n) {
                bad = true;
                return 0;
            }
            bits |= (uint32_t)p[pos++] << count;
            count += 8;
        }
        const uint32_t v = bits & ((1u << need) - 1);
        bits >>= need;
        count -= need;
        return v;
    }
};

struct Huffman {
    uint16_t count[MAX_BITS + 1];
    uint16_t symbol[MAX_LIT];
};

// 符号の長さの表から復号の表を作る。使われる符号が 1 つもないか、長さの組み合わせが多すぎれば (over-subscribed) false。
// 足りない組み合わせ (incomplete) は left に残りを入れて true (距離の符号が 1 つだけのときは許される)
inline bool build(Huffman& h, const uint8_t* length, int n, int& left) {
    memset(h.count, 0, sizeof h.count);
    for (int i = 0; i < n; i++) h.count[length[i]]++;
    left = 1;
    for (int len = 1; len <= MAX_BITS; len++) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return false;
    }
    uint16_t offs[MAX_BITS + 1];
    offs[1] = 0;
    for (int len = 1; len < MAX_BITS; len++) offs[len + 1] = (uint16_t)(offs[len] + h.count[len]);
    for (int i = 0; i < n; i++)
        if (length[i] != 0) h.symbol[offs[length[i]]++] = (uint16_t)i;
    return true;
}

// 1 つの符号を読む。正しくなければ -1
inline int decode(In& in, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAX_BITS; len++) {
        code |= (int)in.get(1);
        if (in.bad) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

inline bool codes(In& in, uint8_t* out, size_t max, size_t& done, const Huffman& lit, const Huffman& dist) {
    static const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                          31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                           193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int sym = decode(in, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (done >= max) return false;
            out[done++] = (uint8_t)sym;
            continue;
        }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) return false;
        const size_t len = kLenBase[sym] + in.get(kLenExtra[sym]);
        const int ds = decode(in, dist);
        if (ds < 0 || ds >= 30) return false;
        const size_t d = kDistBase[ds] + in.get(kDistExtra[ds]);
        if (in.bad || d > done || len > max - done) return false;
        for (size_t i = 0; i < len; i++, done++) out[done] = out[done - d]; // 重なってよい (1 バイトずつ)
    }
}
} // namespace inflate_detail

// in の n バイト (deflate の列) を out に展開する。展開した大きさが size とちょうど同じで、入力を最後まで使ったときだけ true
inline bool inflateExact(const uint8_t* data, size_t n, uint8_t* out, size_t size) {
    using namespace inflate_detail;
    In in{data, n};
    size_t done = 0;
    // 表は static にしない (スタックに 1.3KB ほど)
    Huffman lit, dist;
    for (bool last = false; !last;) {
        last = in.get(1) != 0;
        const uint32_t type = in.get(2);
        if (in.bad) return false;
        if (type == 0) {
            in.bits = 0;
            in.count = 0;
            if (in.n - in.pos < 4) return false;
            const size_t len = in.p[in.pos] | (size_t)in.p[in.pos + 1] << 8;
            const size_t nlen = in.p[in.pos + 2] | (size_t)in.p[in.pos + 3] << 8;
            in.pos += 4;
            if ((len ^ nlen) != 0xffff || len > in.n - in.pos || len > size - done) return false;
            memcpy(out + done, in.p + in.pos, len);
            in.pos += len;
            done += len;
        } else if (type == 1) {
            uint8_t length[MAX_LIT];
            int i = 0, left;
            for (; i < 144; i++) length[i] = 8;
            for (; i < 256; i++) length[i] = 9;
            for (; i < 280; i++) length[i] = 7;
            for (; i < 288; i++) length[i] = 8;
            build(lit, length, 288, left);
            for (i = 0; i < 30; i++) length[i] = 5;
            build(dist, length, 30, left);
            if (!codes(in, out, size, done, lit, dist)) return false;
        } else if (type == 2) {
            static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            const int nlen = (int)in.get(5) + 257, ndist = (int)in.get(5) + 1, ncode = (int)in.get(4) + 4;
            if (in.bad || nlen > 286 || ndist > MAX_DIST) return false;
            uint8_t length[MAX_LIT + MAX_DIST];
            memset(length, 0, 19);
            for (int i = 0; i < ncode; i++) length[kOrder[i]] = (uint8_t)in.get(3);
            int left;
            if (in.bad || !build(lit, length, 19, left) || left != 0) return false;
            for (int i = 0; i < nlen + ndist;) {
                const int sym = decode(in, lit);
                if (sym < 0) return false;
                if (sym < 16) {
                    length[i++] = (uint8_t)sym;
                    continue;
                }
                uint8_t prev = 0;
                int rep;
                if (sym == 16) {
                    if (i == 0) return false;
                    prev = length[i - 1];
                    rep = 3 + (int)in.get(2);
                } else if (sym == 17) {
                    rep = 3 + (int)in.get(3);
                } else {
                    rep = 11 + (int)in.get(7);
                }
                if (in.bad || i + rep > nlen + ndist) return false;
                while (rep-- > 0) length[i++] = prev;
            }
            if (length[256] == 0) return false; // ブロックの終わりの符号がない
            // 足りない組み合わせは、符号が 1 つだけのときに限って許す (zlib と同じ)
            if (!build(lit, length, nlen, left) || (left != 0 && nlen - lit.count[0] != 1)) return false;
            // 距離の符号は 1 つもなくてもよい (文字だけのブロック。そのブロックで距離を読もうとすれば decode() が断る)
            if (!build(dist, length + nlen, ndist, left) || (left != 0 && ndist - dist.count[0] > 1)) return false;
            if (!codes(in, out, size, done, lit, dist)) return false;
        } else {
            return false;
        }
    }
    return !in.bad && done == size && in.pos == in.n;
}

// zip と同じ CRC-32
inline uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t table[16];
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t c = i;
        for (int k = 0; k < 4; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
        table[i] = c;
    }
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return ~crc;
}

} // namespace platform
