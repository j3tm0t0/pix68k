// USB のタッチパッドのうち、Microsoft の「Windows Precision Touchpad」の形 (触れている場所を絶対の座標で送る) のものを、X68000 の
// マウスにする (#797。Argon ONE UP の内蔵のタッチパッド)。
// 機種の番号では決めず、HID のレポート記述子だけを見る (HID 1.11 と HID Usage Tables の Digitizers のページ (0x0D)、Microsoft の
// Precision Touchpad の公開の文書による):
//   - parsePtp() が、Touch Pad (0D:05) のコレクションにある入力レポートの並びと、Input Mode (0D:52) のフィーチャーレポートを探す
//   - ptpModeReport() が、Input Mode を書くレポートを作る (0 = マウス、3 = タッチパッド)
//   - PtpMouse が、入力レポートから、マウスの動き (TouchMouse)、押し込み、タップを決める
// Circle の写しにも入れる (include/circle/usb/pix68k_ptp.h) ので、レポートの並びを読む所 (PtpLayout) は、ほかのヘッダを読まない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#ifndef PIX68K_PLATFORM_PTP_H
#define PIX68K_PLATFORM_PTP_H

#include <stdint.h>

namespace platform {

struct PtpField {
    uint16_t bit = 0; // レポートの先頭 (レポート ID を含む) からの位置
    uint8_t bits = 0; // 0 なら、ない
    unsigned get(const uint8_t* p, unsigned len) const {
        unsigned v = 0;
        for (unsigned i = 0; i < bits; i++) {
            const unsigned at = bit + i;
            if (at / 8 < len) v |= (unsigned)(p[at / 8] >> (at % 8) & 1) << i;
        }
        return v;
    }
};

struct PtpLayout {
    static constexpr int MAX_FINGERS = 5;
    static constexpr unsigned MAX_BYTES = 256; // 入力レポートの長さの上限。これより長いものは読まない
    struct Finger {
        PtpField tip, confidence, id, x, y;
    };
    bool valid = false;    // 触れている場所を読める
    uint8_t reportId = 0;  // 入力レポート
    uint16_t bytes = 0;    // その長さ (レポート ID を含む)
    uint16_t maxBytes = 0; // この記述子のいちばん長い入力レポート (MAX_BYTES まで)
    int fingers = 0;       // 1 つのレポートに入る指の数 (1 なら、指ごとに別のレポートで届く)
    Finger finger[MAX_FINGERS];
    PtpField count, button[3];
    int maxX = 0, maxY = 0;     // 座標の最大
    int sizeX = 0, sizeY = 0;   // 大きさ (0.01mm)。分からなければ 0
    // フィーチャーレポート。長さが 0 なら、ない
    uint8_t modeId = 0, switchId = 0;
    uint16_t modeBytes = 0, switchBytes = 0;
    PtpField mode, surface, buttonSwitch;

    // 届いたレポートが、触れている場所のものか。レポート ID のない機器では、先頭のバイトは ID ではなく中身なので、長さで決める
    bool matches(const uint8_t* p, unsigned len) const {
        return valid && len != 0 && (reportId != 0 ? p[0] == reportId : len == bytes);
    }
    // 同じ機器のほかのインターフェースの記述子に Input Mode があれば、それを使う
    bool takeMode(const PtpLayout& o) {
        if (modeBytes != 0 || o.modeBytes == 0) return false;
        mode = o.mode;
        modeId = o.modeId;
        modeBytes = o.modeBytes;
        return true;
    }
};

// 構成記述子から、HID のインターフェース (代替設定 0) を順に取り出す (HID 1.11 の 6.2.1)
struct HidInterfaces {
    HidInterfaces(const uint8_t* config, unsigned len) : d_(config), len_(len) {}
    uint8_t number = 0, reportType = 0;
    uint16_t reportLength = 0;
    bool next() {
        while (pos_ + 2 <= len_) {
            const uint8_t* p = d_ + pos_;
            const unsigned size = p[0];
            if (size < 2 || size > len_ - pos_) break;
            pos_ += size;
            if (p[1] == 4 && size >= 9) {
                hid_ = p[3] == 0 && p[5] == 3;
                number = p[2];
            } else if (p[1] == 0x21 && hid_ && size >= 9) {
                hid_ = false; // 1 つのインターフェースから 1 回だけ
                reportType = p[6];
                reportLength = (uint16_t)(p[7] | p[8] << 8);
                return true;
            }
        }
        pos_ = len_;
        return false;
    }

private:
    const uint8_t* d_;
    unsigned len_, pos_ = 0;
    bool hid_ = false;
};

namespace ptp_detail {
// 物理的な長さを 0.01mm に直す。unit は HID の Unit (0x11 cm、0x13 インチ)、exp は Unit Exponent (4 ビットの符号つき)
inline int hundredths(long long v, unsigned unit, int exp) {
    if (v <= 0 || (unit != 0x11 && unit != 0x13)) return 0;
    v *= unit == 0x11 ? 1000 : 2540;
    for (; exp > 0 && v < 100000000; exp--) v *= 10;
    for (; exp < 0; exp++) v /= 10;
    return v > 1000 && v < 100000 ? (int)v : 0; // 1cm から 1m まで
}
} // namespace ptp_detail

// レポート記述子を読む。タッチパッドでなければ valid が false
inline PtpLayout parsePtp(const uint8_t* d, unsigned len) {
    PtpLayout out;
    struct Global {
        unsigned page = 0, size = 0, count = 0, unit = 0;
        int logMin = 0, logMax = 0, physMax = 0, exp = 0;
        uint8_t id = 0;
    } g, stack[4];
    int sp = 0;
    constexpr int USAGES = 16;
    uint32_t usage[USAGES], usageMin = 0;
    int n = 0;
    uint16_t inBits[256] = {}, featBits[256] = {};
    int depth = 0, pad = 0, finger = 0; // pad と finger は、そのコレクションの深さ (0 なら外)
    int cur = -1;
    for (unsigned i = 0; i < len;) {
        const uint8_t head = d[i++];
        if (head == 0xfe) { // 長い項目は読み飛ばす
            if (i >= len) break;
            i += 2u + d[i];
            continue;
        }
        const unsigned size = (head & 3) == 3 ? 4 : head & 3;
        if (i + size > len) break;
        uint32_t u = 0;
        for (unsigned k = 0; k < size; k++) u |= (uint32_t)d[i + k] << (8 * k);
        i += size;
        const int s = size == 1 ? (int8_t)u : size == 2 ? (int16_t)u : (int32_t)u;
        const auto full = [&](uint32_t v) { return v >> 16 ? v : (uint32_t)g.page << 16 | v; };
        switch (head & 0xfc) {
        case 0x04: g.page = u & 0xffff; break;
        case 0x14: g.logMin = s; break;
        case 0x24: g.logMax = g.logMin >= 0 ? (int)u : s; break;
        case 0x44: g.physMax = s; break;
        case 0x54: g.exp = (u & 0xf) >= 8 ? (int)(u & 0xf) - 16 : (int)(u & 0xf); break;
        case 0x64: g.unit = u; break;
        case 0x74: g.size = u; break;
        case 0x84: g.id = (uint8_t)u; break;
        case 0x94: g.count = u; break;
        case 0xa4:
            if (sp < 4) stack[sp++] = g;
            break;
        case 0xb4:
            if (sp > 0) g = stack[--sp];
            break;
        case 0x08:
            if (n < USAGES) usage[n++] = size == 4 ? u : u & 0xffff;
            break;
        case 0x18: usageMin = size == 4 ? u : u & 0xffff; break;
        case 0xa0: { // Collection
            depth++;
            const uint32_t top = n > 0 ? full(usage[0]) : 0;
            if (pad == 0 && u == 1 && top == 0x0d0005) pad = depth;
            if (pad != 0 && finger == 0 && top == 0x0d0022) {
                finger = depth;
                cur = out.fingers < PtpLayout::MAX_FINGERS ? out.fingers++ : -1;
            }
            n = 0;
            usageMin = 0;
            break;
        }
        case 0xc0:
            if (depth == finger) finger = 0;
            if (depth == pad) pad = 0;
            if (depth > 0) depth--;
            n = 0;
            usageMin = 0;
            break;
        case 0x80: // Input
        case 0xb0: { // Feature
            const bool in = (head & 0xfc) == 0x80;
            uint16_t& pos = in ? inBits[g.id] : featBits[g.id];
            if (pos == 0 && g.id != 0) pos = 8;
            if (g.size > 32 || g.count > 4096 || pos + g.size * g.count > 0xfff0) return PtpLayout(); // おかしな記述子
            for (unsigned k = 0; k < g.count && !(u & 1); k++) {
                const uint32_t us = n > 0 ? full(usage[k < (unsigned)n ? (int)k : n - 1]) : full(usageMin + k);
                PtpField f;
                f.bit = (uint16_t)(pos + k * g.size);
                f.bits = (uint8_t)g.size;
                if (!in) {
                    if (us == 0x0d0052 && out.mode.bits == 0) out.mode = f, out.modeId = g.id;
                    if (us == 0x0d0057) out.surface = f, out.switchId = g.id;
                    if (us == 0x0d0058) out.buttonSwitch = f;
                    continue;
                }
                if (pad == 0) continue;
                if (finger != 0) {
                    if (cur < 0) continue;
                    PtpLayout::Finger& t = out.finger[cur];
                    if (us == 0x0d0042) t.tip = f, out.reportId = g.id;
                    if (us == 0x0d0047) t.confidence = f;
                    if (us == 0x0d0051) t.id = f;
                    if (us == 0x010030) {
                        t.x = f;
                        out.maxX = g.logMax;
                        out.sizeX = ptp_detail::hundredths(g.physMax, g.unit, g.exp);
                    }
                    if (us == 0x010031) {
                        t.y = f;
                        out.maxY = g.logMax;
                        out.sizeY = ptp_detail::hundredths(g.physMax, g.unit, g.exp);
                    }
                }
                if (us == 0x0d0054) out.count = f; // 指のコレクションの中にある機種もある
                if (us >= 0x090001 && us <= 0x090003) out.button[us - 0x090001] = f;
            }
            pos = (uint16_t)(pos + g.size * g.count);
            n = 0;
            usageMin = 0;
            break;
        }
        case 0x90: // Output
            n = 0;
            usageMin = 0;
            break;
        default: break;
        }
    }
    for (int k = 0; k < 256; k++) {
        const uint16_t b = (uint16_t)((inBits[k] + 7) / 8);
        if (b > out.maxBytes) out.maxBytes = b;
    }
    if (out.maxBytes > PtpLayout::MAX_BYTES) out.maxBytes = PtpLayout::MAX_BYTES;
    out.bytes = (uint16_t)((inBits[out.reportId] + 7) / 8);
    if (out.mode.bits != 0) out.modeBytes = (uint16_t)((featBits[out.modeId] + 7) / 8);
    if (out.surface.bits != 0) out.switchBytes = (uint16_t)((featBits[out.switchId] + 7) / 8);
    out.valid = out.fingers > 0 && out.maxX > 0 && out.maxY > 0 && out.bytes <= PtpLayout::MAX_BYTES;
    for (int k = 0; k < out.fingers; k++) {
        const PtpLayout::Finger& t = out.finger[k];
        if (t.tip.bits == 0 || t.x.bits == 0 || t.y.bits == 0) out.valid = false;
    }
    return out;
}

// Input Mode (0 = マウス、3 = タッチパッド) を書くレポートを buf に作り、長さを返す。書けなければ 0
inline unsigned ptpModeReport(const PtpLayout& l, unsigned mode, uint8_t* buf, unsigned size) {
    if (l.mode.bits == 0 || l.modeBytes == 0 || l.modeBytes > size) return 0;
    for (unsigned i = 0; i < l.modeBytes; i++) buf[i] = 0;
    if (l.modeId != 0) buf[0] = l.modeId;
    for (unsigned i = 0; i < l.mode.bits && i < 8; i++)
        if (mode >> i & 1) buf[(l.mode.bit + i) / 8] |= (uint8_t)(1u << ((l.mode.bit + i) % 8));
    return l.modeBytes;
}

} // namespace platform

#endif
