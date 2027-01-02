// USB HID のレポート記述子を読み、Input のフィールドがレポートのどこにあるかを求める (#805)。
//
// 項目の形と意味は HID 1.11 の 6.2.2 (Report Descriptor)、値の読み方は 5.8、配列と変数の違いは 6.2.2.5 のとおり:
// - Global (Usage Page、Logical Minimum、Report Size / Count / ID) は次に書かれるまで続き、Push / Pop で出し入れする
// - Local (Usage、Usage Minimum / Maximum) は Main の項目ごとに消える
// - 1〜2 バイトの Usage は、Main の項目のときの Usage Page の中の番号。4 バイトなら上位 16 ビットがページ
// - Report ID を使う装置は、レポートの先頭の 1 バイトが Report ID。フィールドの位置は Report ID ごとに、レポートの先頭から数える
// - Variable は、フィールドの 1 つずつが用途を 1 つ持つ。Array は、フィールドの値が用途の並びの番号 (Logical Minimum から数える)
//
// 決めごと: Push の深さは 4、用途の範囲は Main の項目 1 つに 64 まで (あふれた分は用途なしにする)、Report ID は 16 種類まで
// (あふれたら読めない記述子とみなす)。長い項目 (6.2.2.3) は飛ばす。項目の途中で切れた記述子などは、それまでに読めた分も使わない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

namespace platform {

static constexpr uint32_t hidUsage(uint16_t page, uint16_t id) { return (uint32_t)page << 16 | id; }
static constexpr uint16_t HID_PAGE_DESKTOP = 0x01, HID_PAGE_KEYBOARD = 0x07, HID_PAGE_CONSUMER = 0x0c;

struct HidInputField {
    static constexpr int MAX_RANGES = 64;
    uint8_t reportId = 0;     // 0 なら、レポートに Report ID がない
    bool variable = false;    // false なら Array
    bool constant = false;    // 詰め物
    uint32_t bitOffset = 0;   // レポートの先頭 (Report ID を含む) から
    uint32_t bitSize = 0, count = 0;
    int32_t logicalMin = 0;
    struct Range {
        uint32_t min, max;
    } ranges[MAX_RANGES];
    int nRanges = 0;
    bool more = false; // 覚えていない用途がある (あふれたか、最小と最大が逆)
    // 覚えていない用途のページ。2 つ以上なら mixedLost
    bool mixedLost = false;
    uint16_t lostPage = 0;

    // 用途の並びの index 番目 (なければ 0)
    uint32_t usageAt(uint32_t index) const {
        for (int i = 0; i < nRanges; i++) {
            const uint32_t n = ranges[i].max - ranges[i].min + 1;
            if (index < n) return ranges[i].min + index;
            index -= n;
        }
        return 0;
    }
    // Variable の index 番目のフィールドの用途。用途がフィールドの数より少なければ、最後のものが続く (6.2.2.8)
    uint32_t variableUsage(uint32_t index) const {
        const uint32_t u = usageAt(index);
        return u != 0 || nRanges == 0 || more ? u : ranges[nRanges - 1].max;
    }
    // 用途がどれも page のもの (4 バイトの Usage で、1 つの項目にほかのページを混ぜられる)。用途がなければ false。
    // 覚えていない用途も、ページだけは見る
    bool onlyPage(uint16_t page) const {
        for (int i = 0; i < nRanges; i++)
            if (ranges[i].min >> 16 != page || ranges[i].max >> 16 != page) return false;
        return nRanges > 0 && (!more || (!mixedLost && lostPage == page));
    }
};

// レポート (n バイト) の bitOffset から bitSize ビット (1〜32) を読む。レポートの外にかかるか、大きさが合わなければ false
inline bool hidReadBits(const uint8_t* report, unsigned n, uint32_t bitOffset, uint32_t bitSize, uint32_t& value) {
    const uint64_t total = (uint64_t)n * 8;
    if (bitSize == 0 || bitSize > 32 || bitOffset > total || bitSize > total - bitOffset) return false;
    value = 0;
    for (uint32_t i = 0; i < bitSize; i++) {
        const uint32_t b = bitOffset + i;
        value |= (uint32_t)(report[b >> 3] >> (b & 7) & 1) << i;
    }
    return true;
}

// Input の項目ごとに f(const HidInputField&) を呼ぶ (詰め物は除く)。いちばん長い Input のレポートのバイト数
// (Report ID を含む) を返す。Input がなければ 0。記述子がおかしければ (項目の途中で切れている、Push のない Pop、上の上限を超えるもの) -1。
// -1 なら、それまでに f に渡したものも使わないこと
template <class F> int forEachHidInput(const uint8_t* desc, unsigned len, F f) {
    static constexpr int STACK = 4, IDS = 16;
    static constexpr uint32_t MAX_BITS = 0x10000; // これより長いレポートは読まない (掛け算と足し算があふれないように)
    struct Global {
        uint16_t page = 0;
        int32_t logicalMin = 0;
        uint32_t size = 0, count = 0;
        uint8_t id = 0;
    } g, stack[STACK];
    int depth = 0;
    struct Id {
        uint8_t id;
        uint32_t bits;
    } ids[IDS];
    int nIds = 0;
    // Usage は、ページを足す前の値と、4 バイトで書かれたか
    struct Local {
        uint32_t min, max;
        bool full;
    } local[HidInputField::MAX_RANGES];
    int nLocal = 0;
    bool moreLocal = false, lostShort = false, lostFull = false, mixedLost = false; // 覚えていない用途 (lostShort は、ページを足す前のもの)
    uint16_t lostPage = 0;
    bool haveMin = false, haveMax = false, minFull = false, maxFull = false;
    uint32_t uMin = 0, uMax = 0;
    unsigned longest = 0;
    const auto addLocal = [&](uint32_t lo, uint32_t hi, bool full) {
        if (lo <= hi && nLocal < HidInputField::MAX_RANGES) {
            local[nLocal++] = {lo, hi, full};
            return;
        }
        moreLocal = true;
        if (!full) {
            lostShort = true;
            return;
        }
        const uint16_t page = (uint16_t)(lo >> 16);
        if (hi >> 16 != page || (lostFull && page != lostPage)) mixedLost = true;
        lostFull = true;
        lostPage = page;
    };

    for (unsigned at = 0; at < len;) {
        const uint8_t prefix = desc[at++];
        if (prefix == 0xfe) { // 長い項目: 長さ、タグ、中身
            if (len - at < 2 || (unsigned)desc[at] + 2 > len - at) return -1;
            at += (unsigned)desc[at] + 2;
            continue;
        }
        const unsigned size = (prefix & 3) == 3 ? 4 : (prefix & 3);
        if (size > len - at) return -1;
        uint32_t u = 0;
        for (unsigned i = 0; i < size; i++) u |= (uint32_t)desc[at + i] << (8 * i);
        const int32_t s = size == 1 ? (int32_t)(int8_t)u : size == 2 ? (int32_t)(int16_t)u : (int32_t)u;
        at += size;
        bool main = false;
        switch (prefix & 0xfc) {
        case 0x04: g.page = (uint16_t)u; break;
        case 0x14: g.logicalMin = s; break;
        case 0x74: g.size = u; break;
        case 0x94: g.count = u; break;
        case 0x84: g.id = (uint8_t)u; break;
        case 0xa4:
            if (depth == STACK) return -1;
            stack[depth++] = g;
            break;
        case 0xb4:
            if (depth == 0) return -1; // Push のない Pop
            g = stack[--depth];
            break;
        case 0x08: addLocal(u, u, size == 4); break;
        case 0x18:
        case 0x28:
            if ((prefix & 0xfc) == 0x18) uMin = u, haveMin = true, minFull = size == 4;
            else uMax = u, haveMax = true, maxFull = size == 4;
            if (haveMin && haveMax) {
                // 片方だけが 4 バイトなら、もう片方も同じページとみなす
                if (minFull && !maxFull) uMax |= uMin & 0xffff0000u;
                if (maxFull && !minFull) uMin |= uMax & 0xffff0000u;
                addLocal(uMin, uMax, minFull || maxFull);
                haveMin = haveMax = false;
            }
            break;
        case 0x80: { // Input
            main = true;
            int k = 0;
            while (k < nIds && ids[k].id != g.id) k++;
            if (k == nIds) {
                if (nIds == IDS) return -1;
                ids[nIds++] = {g.id, g.id != 0 ? 8u : 0u};
            }
            if (g.size > MAX_BITS || g.count > MAX_BITS || (uint64_t)g.size * g.count + ids[k].bits > MAX_BITS) return -1;
            HidInputField field;
            field.reportId = g.id;
            field.constant = (u & 1) != 0;
            field.variable = (u & 2) != 0;
            field.bitOffset = ids[k].bits;
            field.bitSize = g.size;
            field.count = g.count;
            field.logicalMin = g.logicalMin;
            field.more = moreLocal;
            field.mixedLost = mixedLost || (lostFull && lostShort && lostPage != g.page);
            field.lostPage = lostFull ? lostPage : g.page;
            for (int i = 0; i < nLocal; i++) {
                const uint32_t page = local[i].full ? 0 : (uint32_t)g.page << 16;
                field.ranges[field.nRanges++] = {local[i].min | page, local[i].max | page};
            }
            ids[k].bits += g.size * g.count;
            const unsigned bytes = (ids[k].bits + 7) / 8;
            if (bytes > longest) longest = bytes;
            if (!field.constant) f((const HidInputField&)field);
            break;
        }
        case 0x90:              // Output
        case 0xb0:              // Feature
        case 0xa0:              // Collection
        case 0xc0: main = true; // End Collection
        }
        if (main) {
            nLocal = 0;
            moreLocal = lostShort = lostFull = mixedLost = false;
            haveMin = haveMax = false;
        }
    }
    return (int)longest;
}

// レポート (n バイト) の field で、いま有効な用途 (Variable は 0 でないもの、Array は選んでいるもの) ごとに f(usage) を呼ぶ
template <class F> void forEachHidActive(const HidInputField& field, const uint8_t* report, unsigned n, F f) {
    if (field.reportId != 0 && (n == 0 || report[0] != field.reportId)) return;
    for (uint32_t i = 0; i < field.count; i++) {
        uint32_t v;
        if (!hidReadBits(report, n, field.bitOffset + i * field.bitSize, field.bitSize, v)) return;
        if (field.variable) {
            if (v == 0) continue;
            if (const uint32_t u = field.variableUsage(i)) f(u);
        } else {
            const int64_t index = (int64_t)v - field.logicalMin;
            if (index < 0) continue;
            const uint32_t u = field.usageAt((uint32_t)index);
            if ((u & 0xffff) != 0) f(u); // 番号 0 は「何も選んでいない」
        }
    }
}

// 構成の記述子 (total バイト) から、インタフェース iface の割り込み転送の IN のエンドポイントの wMaxPacketSize を読む (USB 2.0 の
// 9.6.6)。なければ 0
inline unsigned hidMaxPacket(const uint8_t* config, unsigned total, unsigned iface) {
    bool in = false;
    for (unsigned at = 0; total - at >= 2 && config[at] >= 2 && config[at] <= total - at; at += config[at]) {
        const uint8_t* d = config + at;
        if (d[1] == 4 && d[0] >= 9) in = d[2] == iface;
        if (in && d[1] == 5 && d[0] >= 7 && (d[2] & 0x80) != 0 && (d[3] & 3) == 3) return (d[4] | (unsigned)d[5] << 8) & 0x7ff;
    }
    return 0;
}

// Generic Desktop の Joystick (0x04) か Game Pad (0x05) の用途があるか (コレクションの用途を含む)
inline bool hidHasGamepad(const uint8_t* desc, unsigned len) {
    uint32_t page = 0;
    for (unsigned at = 0; at < len;) {
        const uint8_t prefix = desc[at++];
        if (prefix == 0xfe) {
            if (len - at < 2) return false;
            at += (unsigned)desc[at] + 2;
            continue;
        }
        const unsigned size = (prefix & 3) == 3 ? 4 : (prefix & 3);
        if (size > len - at) return false;
        uint32_t u = 0;
        for (unsigned i = 0; i < size; i++) u |= (uint32_t)desc[at + i] << (8 * i);
        at += size;
        if ((prefix & 0xfc) == 0x04) page = u;
        if ((prefix & 0xfc) == 0x08) {
            const uint32_t usage = size == 4 ? u : page << 16 | u;
            if (usage == hidUsage(HID_PAGE_DESKTOP, 0x04) || usage == hidUsage(HID_PAGE_DESKTOP, 0x05)) return true;
        }
    }
    return false;
}

// キーボードの LED (usage page 0x08) を受ける Output のレポートの Report ID。なければ (Report ID を使わない装置も) 0
inline uint8_t hidLedReportId(const uint8_t* desc, unsigned len) {
    uint32_t page = 0;
    uint8_t id = 0;
    for (unsigned at = 0; at < len;) {
        const uint8_t prefix = desc[at++];
        const unsigned size = (prefix & 3) == 3 ? 4 : (prefix & 3);
        if (prefix == 0xfe || size > len - at) return 0;
        const uint32_t u = size > 0 ? desc[at] | (size > 1 ? (uint32_t)desc[at + 1] << 8 : 0) : 0;
        at += size;
        if ((prefix & 0xfc) == 0x04) page = u;
        if ((prefix & 0xfc) == 0x84) id = (uint8_t)u;
        if ((prefix & 0xfc) == 0x90 && page == 0x08 && (u & 1) == 0) return id;
    }
    return 0;
}

// キーボードのレポートを、ブートプロトコルの 8 バイト (修飾キー、予約、キー 6 つ) として読める Report ID を探す。
// レポートの中の位置が、Report ID の 1 バイトのあとにブートプロトコルと同じ並び (修飾キーの 8 ビット、予約の 8 ビット、
// 8 ビットのキーが 6 つ。HID 1.11 の付録 B.1) のときだけ true
inline bool hidBootKeyboardId(const uint8_t* desc, unsigned len, uint8_t& id) {
    uint8_t modsId = 0, keysId = 0;
    const int longest = forEachHidInput(desc, len, [&](const HidInputField& f) {
        if (f.reportId == 0 || f.nRanges != 1) return;
        const HidInputField::Range& r = f.ranges[0];
        if (f.variable && f.bitOffset == 8 && f.bitSize == 1 && f.count == 8 && r.min == hidUsage(HID_PAGE_KEYBOARD, 0xe0) &&
            r.max == hidUsage(HID_PAGE_KEYBOARD, 0xe7))
            modsId = f.reportId;
        if (!f.variable && f.bitOffset == 24 && f.bitSize == 8 && f.count == 6 && f.logicalMin == 0 &&
            r.min == hidUsage(HID_PAGE_KEYBOARD, 0))
            keysId = f.reportId;
    });
    if (longest < 0 || modsId == 0 || modsId != keysId) return false;
    id = modsId;
    return true;
}

} // namespace platform
