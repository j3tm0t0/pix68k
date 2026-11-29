// ベアメタル版の mDNS (multicast DNS、RFC 6762) と DNS-SD (RFC 6763) の、パケットの読み書き (#421)。
// <net_name>.local の A と、HTTP の口を _http._tcp として出す。送受信と時刻は baremetal/mdns_task.cpp が受け持ち、
// ここは状態を持たない (RateLimit だけ時刻を覚える)。RFC を読んで書いた (ほかの実装は写していない)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
//
// 出す記録 (TTL は RFC 6762 の 10 章の勧め: 名前に host 名を含むものは 120 秒、ほかは 75 分):
//   <host>.local                   A    自分のアドレス           unique  120 秒
//   <host>.local                   NSEC A だけがある (AAAA はない) unique  120 秒
//   _http._tcp.local               PTR  <host>._http._tcp.local  shared  4500 秒
//   <host>._http._tcp.local        SRV  0 0 80 <host>.local      unique  120 秒
//   <host>._http._tcp.local        TXT  "path=/"                 unique  4500 秒
//   <host>._http._tcp.local        NSEC TXT と SRV だけがある      unique  120 秒
//   _services._dns-sd._udp.local   PTR  _http._tcp.local         shared  4500 秒
// DNS-SD の名前 (インスタンス名) は host 名と同じにし、名前がぶつかったら両方を一緒に変える。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {
namespace mdns {

constexpr uint16_t PORT = 5353;
constexpr uint8_t GROUP[4] = {224, 0, 0, 251};
constexpr size_t MAX_LABEL = 63;
constexpr size_t MAX_NAME = 255;      // 名前 (wire 形式、最後の 0 まで)
constexpr size_t MAX_PACKET = 1460;   // 作るパケットの上限 (UDP の本体)

constexpr uint16_t TYPE_A = 1, TYPE_PTR = 12, TYPE_TXT = 16, TYPE_AAAA = 28, TYPE_SRV = 33, TYPE_NSEC = 47,
                   TYPE_ANY = 255;
constexpr uint16_t CLASS_IN = 1, CLASS_ANY = 255, CLASS_TOP = 0x8000; // QU (質問) / cache-flush (記録)

constexpr uint32_t TTL_HOST = 120, TTL_OTHER = 4500, TTL_LEGACY = 10;

// 記録 (ビットで組にする)
enum Rec : unsigned {
    R_A = 1u << 0,
    R_HOST_NSEC = 1u << 1,
    R_SVC_PTR = 1u << 2,
    R_SRV = 1u << 3,
    R_TXT = 1u << 4,
    R_INST_NSEC = 1u << 5,
    R_ENUM_PTR = 1u << 6,
};
constexpr unsigned REC_COUNT = 7;
constexpr unsigned R_SHARED = R_SVC_PTR | R_ENUM_PTR;

inline uint32_t recTtl(unsigned bit) {
    return (bit & (R_A | R_HOST_NSEC | R_SRV | R_INST_NSEC)) ? TTL_HOST : TTL_OTHER;
}

namespace detail {
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
inline uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
// wire 形式の名前の長さ (最後の 0 を含む)
inline size_t wireLen(const uint8_t* w) {
    size_t n = 0;
    while (w[n] != 0) n += 1 + w[n];
    return n + 1;
}
// wire 形式の名前を比べる (ASCII の大文字小文字を区別しない。RFC 6762 の 16 章)
inline bool sameName(const uint8_t* a, const uint8_t* b) {
    for (;;) {
        if (*a != *b) return false;
        const unsigned n = *a;
        if (n == 0) return true;
        for (unsigned i = 1; i <= n; i++)
            if (lower((char)a[i]) != lower((char)b[i])) return false;
        a += 1 + n;
        b += 1 + n;
    }
}
} // namespace detail

// msg の pos から名前を読み、圧縮を戻した wire 形式で out (MAX_NAME 以上) に書く。pos は名前の次に進む。
// 壊れた名前 (範囲の外、前を指さない圧縮、長すぎる名前) は false
inline bool readName(const uint8_t* msg, size_t n, size_t& pos, uint8_t* out) {
    size_t p = pos, o = 0;
    bool jumped = false;
    for (unsigned hops = 0;; hops++) {
        if (p >= n || hops > 128) return false;
        const uint8_t c = msg[p];
        if (c == 0) {
            out[o++] = 0;
            if (!jumped) pos = p + 1;
            return true;
        }
        if ((c & 0xC0) == 0xC0) {
            if (p + 1 >= n) return false;
            const size_t to = (size_t)(c & 0x3F) << 8 | msg[p + 1];
            if (to >= p) return false; // 前だけを指す (輪にならない)
            if (!jumped) pos = p + 2;
            jumped = true;
            p = to;
            continue;
        }
        if ((c & 0xC0) != 0) return false; // 拡張ラベルは読まない
        if (p + 1 + c > n || o + 1 + c + 1 > MAX_NAME) return false;
        memcpy(out + o, msg + p, 1 + (size_t)c);
        o += 1 + c;
        p += 1 + c;
    }
}

// net_name= が 1 つのラベルとして使えるか (英数字と '-'、1〜63 文字、'-' で始まらず終わらない)
inline bool validLabel(const char* s) {
    const size_t n = strlen(s);
    if (n == 0 || n > MAX_LABEL || s[0] == '-' || s[n - 1] == '-') return false;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-')) return false;
    }
    return true;
}

// 名前がぶつかったときの次の名前 (RFC 6762 の 9 章): base-2、base-3 … (63 文字に入るよう base を切る)。
// out は MAX_LABEL + 1 以上
inline void numberedName(const char* base, unsigned number, char* out) {
    char num[12];
    int k = 0;
    char d[12];
    unsigned v = number;
    do {
        d[k++] = (char)('0' + v % 10);
        v /= 10;
    } while (v != 0);
    num[0] = '-';
    for (int i = 0; i < k; i++) num[1 + i] = d[k - 1 - i];
    num[1 + k] = 0;
    const size_t sn = 1 + (size_t)k;
    size_t bn = strlen(base);
    if (bn + sn > MAX_LABEL) bn = MAX_LABEL - sn;
    while (bn > 0 && base[bn - 1] == '-') bn--; // 切ったところが '-' なら除く (「--2」にしない)
    memcpy(out, base, bn);
    memcpy(out + bn, num, sn + 1);
}

// 答える側の名前とアドレス。setHost() で名前を変えると、wire 形式の名前を作り直す
struct Responder {
    char host[MAX_LABEL + 1] = {};
    uint8_t ip[4] = {};
    bool service = true; // DNS-SD (_http._tcp) も出す
    uint16_t httpPort = 80;
    // wire 形式の名前 (setHost() が作る)
    uint8_t hostName[MAX_LABEL + 8] = {};      // <host>.local
    uint8_t instName[MAX_LABEL + 20] = {};     // <host>._http._tcp.local
    static constexpr uint8_t SVC_NAME[] = {5, '_', 'h', 't', 't', 'p', 4, '_', 't', 'c', 'p', 5, 'l', 'o', 'c', 'a', 'l', 0};
    static constexpr uint8_t ENUM_NAME[] = {9,   '_', 's', 'e', 'r', 'v', 'i', 'c', 'e', 's', 7, '_', 'd', 'n', 's', '-',
                                            's', 'd', 4,   '_', 'u', 'd', 'p', 5,   'l', 'o', 'c', 'a', 'l', 0};
    static constexpr uint8_t TXT_DATA[] = {6, 'p', 'a', 't', 'h', '=', '/'};

    // label は validLabel() を通ったもの
    void setHost(const char* label) {
        const size_t n = strlen(label);
        memcpy(host, label, n + 1);
        hostName[0] = (uint8_t)n;
        memcpy(hostName + 1, label, n);
        static const uint8_t local[] = {5, 'l', 'o', 'c', 'a', 'l', 0};
        memcpy(hostName + 1 + n, local, sizeof local);
        instName[0] = (uint8_t)n;
        memcpy(instName + 1, label, n);
        memcpy(instName + 1 + n, SVC_NAME, sizeof SVC_NAME);
    }
    // SRV の rdata (圧縮しない)。out は 6 + MAX_LABEL + 8 以上。長さを返す
    size_t srvData(uint8_t* out) const {
        out[0] = 0, out[1] = 0, out[2] = 0, out[3] = 0; // priority、weight
        out[4] = (uint8_t)(httpPort >> 8), out[5] = (uint8_t)httpPort;
        const size_t hn = detail::wireLen(hostName);
        memcpy(out + 6, hostName, hn);
        return 6 + hn;
    }
};

// パケットを組み立てる。名前は前に書いた名前の後ろの部分と同じなら圧縮する (RFC 6762 の 18.14)
class Writer {
public:
    Writer(uint8_t* buf, size_t size) : buf_(buf), size_(size > MAX_PACKET ? MAX_PACKET : size) {}
    bool ok() const { return ok_; }
    size_t length() const { return len_; }
    uint8_t* data() { return buf_; }
    void header(uint16_t id, uint16_t flags) {
        put16(id), put16(flags), put16(0), put16(0), put16(0), put16(0);
    }
    void setCount(int section, uint16_t v) { // 0: QD、1: AN、2: NS、3: AR
        if (size_ >= 12) buf_[4 + section * 2] = (uint8_t)(v >> 8), buf_[5 + section * 2] = (uint8_t)v;
    }
    void raw(const void* p, size_t n) {
        if (!room(n)) return;
        memcpy(buf_ + len_, p, n);
        len_ += n;
    }
    void put8(uint8_t v) { raw(&v, 1); }
    void put16(uint16_t v) {
        const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
        raw(b, 2);
    }
    void put32(uint32_t v) {
        const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
        raw(b, 4);
    }
    // wire 形式の名前を書く (compress が false なら圧縮しない。SRV の宛先)
    void name(const uint8_t* w, bool compress = true) {
        const uint8_t* p = w;
        while (*p != 0) {
            if (compress) {
                for (unsigned i = 0; i < nSeen_; i++) {
                    if (detail::sameName(seen_[i].suffix, p)) {
                        put16((uint16_t)(0xC000 | seen_[i].offset));
                        return;
                    }
                }
            }
            if (nSeen_ < MAX_SEEN && len_ < 0x3FFF) seen_[nSeen_++] = {p, (uint16_t)len_};
            raw(p, 1 + (size_t)*p);
            p += 1 + *p;
        }
        put8(0);
    }
    // 記録の頭から rdata の前まで。rdata を書いたら endRecord() で長さを入れる
    void beginRecord(const uint8_t* nm, uint16_t type, uint16_t cls, uint32_t ttl) {
        name(nm);
        put16(type), put16(cls), put32(ttl);
        rdlenAt_ = len_;
        put16(0);
    }
    void endRecord() {
        if (!ok_) return;
        const size_t n = len_ - rdlenAt_ - 2;
        buf_[rdlenAt_] = (uint8_t)(n >> 8), buf_[rdlenAt_ + 1] = (uint8_t)n;
    }

private:
    bool room(size_t n) {
        if (!ok_ || len_ + n > size_) return ok_ = false;
        return true;
    }
    struct Seen {
        const uint8_t* suffix;
        uint16_t offset;
    };
    static constexpr unsigned MAX_SEEN = 32;
    uint8_t* buf_;
    size_t size_;
    size_t len_ = 0;
    size_t rdlenAt_ = 0;
    bool ok_ = true;
    Seen seen_[MAX_SEEN];
    unsigned nSeen_ = 0;
};

// 1 つの記録を書く。legacy なら cache-flush を付けず TTL を 10 秒までにする
inline void writeRecord(Writer& w, const Responder& r, unsigned bit, bool legacy) {
    const bool unique = (bit & R_SHARED) == 0;
    const uint16_t cls = (uint16_t)(CLASS_IN | (unique && !legacy ? CLASS_TOP : 0));
    uint32_t ttl = recTtl(bit);
    if (legacy && ttl > TTL_LEGACY) ttl = TTL_LEGACY;
    switch (bit) {
    case R_A:
        w.beginRecord(r.hostName, TYPE_A, cls, ttl);
        w.raw(r.ip, 4);
        break;
    case R_HOST_NSEC: { // 次の名前は自分 (RFC 6762 の 6.1 の簡単な形)、ブロック 0、A だけ
        // 次の名前は圧縮しない (RFC 6762 は圧縮を許すが、ふつうの DNS (RFC 4034) では NSEC の中の名前を圧縮しないので、
        // legacy unicast の答えを受ける側が読めないことがある。dnspython は断った)
        w.beginRecord(r.hostName, TYPE_NSEC, cls, ttl);
        w.name(r.hostName, false);
        const uint8_t bm[] = {0, 1, 0x40};
        w.raw(bm, sizeof bm);
        break;
    }
    case R_SVC_PTR:
        w.beginRecord(Responder::SVC_NAME, TYPE_PTR, cls, ttl);
        w.name(r.instName);
        break;
    case R_SRV: {
        w.beginRecord(r.instName, TYPE_SRV, cls, ttl);
        w.put16(0), w.put16(0), w.put16(r.httpPort);
        w.name(r.hostName, false);
        break;
    }
    case R_TXT:
        w.beginRecord(r.instName, TYPE_TXT, cls, ttl);
        w.raw(Responder::TXT_DATA, sizeof Responder::TXT_DATA);
        break;
    case R_INST_NSEC: { // TXT (16) と SRV (33)
        w.beginRecord(r.instName, TYPE_NSEC, cls, ttl);
        w.name(r.instName, false);
        const uint8_t bm[] = {0, 5, 0, 0, 0x80, 0, 0x40};
        w.raw(bm, sizeof bm);
        break;
    }
    case R_ENUM_PTR:
        w.beginRecord(Responder::ENUM_NAME, TYPE_PTR, cls, ttl);
        w.name(Responder::SVC_NAME);
        break;
    default: return;
    }
    w.endRecord();
}

inline unsigned countBits(unsigned v) {
    unsigned n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

// 出す記録 (service が off なら A と NSEC だけ)
inline unsigned allRecords(const Responder& r) {
    return r.service ? (R_A | R_HOST_NSEC | R_SVC_PTR | R_SRV | R_TXT | R_INST_NSEC | R_ENUM_PTR) : (R_A | R_HOST_NSEC);
}

// answers と一緒に Additional に出すもの (RFC 6763 の 12 章、RFC 6762 の 6.2)
inline unsigned additionalFor(const Responder& r, unsigned answers) {
    unsigned add = 0;
    if (answers & R_SVC_PTR) add |= R_SRV | R_TXT | R_A | R_HOST_NSEC | R_INST_NSEC;
    if (answers & R_SRV) add |= R_A | R_HOST_NSEC | R_INST_NSEC;
    if (answers & R_TXT) add |= R_INST_NSEC;
    if (answers & R_A) add |= R_HOST_NSEC;
    // ないことの答え (NSEC) には、ある記録を付ける (RFC 6762 の 6.2)
    if (answers & R_HOST_NSEC) add |= R_A;
    if (answers & R_INST_NSEC) add |= R_SRV | R_TXT;
    return add & ~answers & allRecords(r);
}

// A などの正の答えと一緒に出す NSEC を Answer から除き、除いたもの (Additional に回すもの) を返す (RFC 6762 の 6.1、6.2)
inline unsigned moveNsec(unsigned& answers) {
    unsigned moved = 0;
    if ((answers & R_A) && (answers & R_HOST_NSEC)) moved |= R_HOST_NSEC;
    if ((answers & (R_SRV | R_TXT)) && (answers & R_INST_NSEC)) moved |= R_INST_NSEC;
    answers &= ~moved;
    return moved;
}

// 問い合わせへの答え方
struct Plan {
    enum Delay { NOW, SHORT, LONG }; // NOW: すぐ、SHORT: 20〜120ms、LONG: 400〜500ms (TC のある問い合わせ)
    unsigned answers = 0;
    unsigned additional = 0;
    bool legacy = false;    // 送り元の口が 5353 でない (送り元へ unicast で、ID と質問を付けて返す。RFC 6762 の 6.7)
    bool unicast = false;   // 答えた質問がどれも QU (unicast での答えを望む)
    bool probe = false;     // ほかの機械が、こちらの名前を探っている (Authority に記録がある)。すぐ守る
    Delay delay = NOW;
    bool truncated = false; // TC: 知っている答えの続きのパケットが来る (RFC 6762 の 7.2)
    unsigned known = 0;     // 尋ねた側が知っている (Answer の欄にあった) こちらの記録
    unsigned asked = 0;     // 尋ねられた記録 (知っているものを除き、NSEC を Additional に回す前。待たせる応答に使う)
    uint16_t id = 0;
    size_t questionsEnd = 12; // 質問の終わり (legacy の答えに質問を写すため)
    uint16_t questionCount = 0;
};

namespace detail {
// 自分の記録と同じか (知っている答え (known answer) を省くため)。name と type が合ったものだけ呼ぶ
inline bool sameRdata(const Responder& r, unsigned bit, const uint8_t* msg, size_t n, size_t rdPos, size_t rdLen) {
    uint8_t nm[MAX_NAME];
    switch (bit) {
    case R_A: return rdLen == 4 && memcmp(msg + rdPos, r.ip, 4) == 0;
    case R_TXT: return rdLen == sizeof Responder::TXT_DATA && memcmp(msg + rdPos, Responder::TXT_DATA, rdLen) == 0;
    case R_SVC_PTR:
    case R_ENUM_PTR: {
        size_t p = rdPos;
        if (!readName(msg, rdPos + rdLen, p, nm)) return false;
        return sameName(nm, bit == R_SVC_PTR ? r.instName : Responder::SVC_NAME);
    }
    case R_SRV: {
        if (rdLen < 7 || get16(msg + rdPos + 4) != r.httpPort || get16(msg + rdPos) != 0 || get16(msg + rdPos + 2) != 0)
            return false;
        size_t p = rdPos + 6;
        if (!readName(msg, rdPos + rdLen, p, nm)) return false;
        return sameName(nm, r.hostName);
    }
    default: return false;
    }
    (void)n;
}

// 名前と型から、自分の記録のビット (なければ 0)
inline unsigned recordFor(const Responder& r, const uint8_t* nm, uint16_t type) {
    if (sameName(nm, r.hostName)) return type == TYPE_A ? (unsigned)R_A : type == TYPE_NSEC ? (unsigned)R_HOST_NSEC : 0u;
    if (!r.service) return 0;
    if (sameName(nm, r.instName))
        return type == TYPE_SRV ? (unsigned)R_SRV : type == TYPE_TXT ? (unsigned)R_TXT : type == TYPE_NSEC ? (unsigned)R_INST_NSEC : 0u;
    if (type == TYPE_PTR && sameName(nm, Responder::SVC_NAME)) return R_SVC_PTR;
    if (type == TYPE_PTR && sameName(nm, Responder::ENUM_NAME)) return R_ENUM_PTR;
    return 0;
}

// 記録 1 つを読み飛ばす。name に名前、type などを返す
struct RR {
    uint8_t name[MAX_NAME];
    uint16_t type, cls;
    uint32_t ttl;
    size_t rdPos, rdLen;
};
inline bool readRR(const uint8_t* msg, size_t n, size_t& pos, RR& rr) {
    if (!readName(msg, n, pos, rr.name) || pos + 10 > n) return false;
    rr.type = get16(msg + pos);
    rr.cls = get16(msg + pos + 2);
    rr.ttl = get32(msg + pos + 4);
    rr.rdLen = get16(msg + pos + 8);
    rr.rdPos = pos + 10;
    if (rr.rdPos + rr.rdLen > n) return false;
    pos = rr.rdPos + rr.rdLen;
    return true;
}
} // namespace detail

// 問い合わせ (msg、n バイト、送り元の口 srcPort) に答えるかを決める。答えるものがなければ false。
// 応答 (QR=1) や OPCODE、RCODE が 0 でないものは読まない (RFC 6762 の 18 章)
inline bool planReply(const Responder& r, const uint8_t* msg, size_t n, uint16_t srcPort, Plan& plan) {
    using namespace detail;
    plan = Plan();
    if (n < 12) return false;
    const uint16_t flags = get16(msg + 2);
    if ((flags & 0x8000) != 0 || (flags & 0x7800) != 0 || (flags & 0x000F) != 0) return false;
    const uint16_t qd = get16(msg + 4), an = get16(msg + 6), ns = get16(msg + 8);
    plan.legacy = srcPort != PORT;
    plan.id = get16(msg);
    plan.questionCount = qd;
    size_t pos = 12;
    uint8_t nm[MAX_NAME];
    bool anyQm = false;
    unsigned answeredQuestions = 0;
    unsigned uniqueAsked = 0; // こちらの unique な名前を尋ねた質問
    for (unsigned i = 0; i < qd; i++) {
        if (!readName(msg, n, pos, nm) || pos + 4 > n) return false;
        const uint16_t type = get16(msg + pos), clsRaw = get16(msg + pos + 2);
        pos += 4;
        const uint16_t cls = clsRaw & 0x7FFF;
        if (cls != CLASS_IN && cls != CLASS_ANY) continue;
        const bool any = type == TYPE_ANY;
        unsigned got = 0;
        if (sameName(nm, r.hostName)) {
            uniqueAsked++;
            if (any) got = R_A | R_HOST_NSEC;
            else if (type == TYPE_A) got = R_A;
            else got = R_HOST_NSEC; // AAAA などはない (RFC 6762 の 6.1)
        } else if (r.service && sameName(nm, r.instName)) {
            uniqueAsked++;
            if (any) got = R_SRV | R_TXT | R_INST_NSEC;
            else if (type == TYPE_SRV) got = R_SRV;
            else if (type == TYPE_TXT) got = R_TXT;
            else got = R_INST_NSEC;
        } else if (r.service && (type == TYPE_PTR || any) && sameName(nm, Responder::SVC_NAME)) {
            got = R_SVC_PTR;
        } else if (r.service && (type == TYPE_PTR || any) && sameName(nm, Responder::ENUM_NAME)) {
            got = R_ENUM_PTR;
        }
        if (got == 0) continue;
        plan.answers |= got;
        answeredQuestions++;
        if ((clsRaw & CLASS_TOP) == 0) anyQm = true;
    }
    plan.questionsEnd = pos;
    if (plan.answers == 0) return false;
    // 知っている答え (Answer の欄) で、TTL が本当の半分以上あるものは答えない (RFC 6762 の 7.1)。legacy では見ない
    if (!plan.legacy) {
        for (unsigned i = 0; i < an; i++) {
            RR rr;
            if (!readRR(msg, n, pos, rr)) return false;
            if ((rr.cls & 0x7FFF) != CLASS_IN) continue;
            const unsigned bit = recordFor(r, rr.name, rr.type);
            if (bit != 0 && rr.ttl >= recTtl(bit) / 2 && sameRdata(r, bit, msg, n, rr.rdPos, rr.rdLen)) {
                plan.answers &= ~bit;
                plan.known |= bit;
            }
        }
        // Authority の欄にこちらの名前の記録があれば、ほかの機械が探っている (probe)。こちらの名前を守る
        for (unsigned i = 0; i < ns; i++) {
            RR rr;
            if (!readRR(msg, n, pos, rr)) break;
            if (sameName(rr.name, r.hostName) || (r.service && sameName(rr.name, r.instName))) plan.probe = true;
        }
    }
    if (plan.answers == 0) return false;
    // A などの正の答えと一緒に出す NSEC は Additional に回す。知っている答えを除いたあとで決める
    // (A と AAAA を尋ねて A を知っていれば、AAAA への NSEC を Answer に残す)。待たせるときは回す前のもの (asked) を覚え、
    // 送るときに回し直す (TC の続きで A を知っていると言われても、NSEC を Answer に残すため)
    plan.asked = plan.answers;
    moveNsec(plan.answers);
    plan.additional = additionalFor(r, plan.answers) & ~plan.known; // 知っているものは Additional にも入れない
    plan.unicast = !anyQm && answeredQuestions > 0;
    // 待つか: shared の記録 (PTR) か、こちらの unique な名前でない質問もある (ほかの機械も答えるかもしれない) なら 20〜120ms。
    // 全部の質問がこちらの unique な名前なら待たない (macOS の A と AAAA の組など。RFC 6762 の 6 章)。
    // TC (知っている答えが続く) なら 400〜500ms。こちらの名前を探られたら待たない (RFC 6762 の 6、6.3、7.2、8.1)
    plan.truncated = (get16(msg + 2) & 0x0200) != 0;
    if (plan.probe && uniqueAsked > 0) plan.delay = Plan::NOW;
    else if (get16(msg + 2) & 0x0200) plan.delay = Plan::LONG;
    else if ((plan.answers & R_SHARED) || uniqueAsked < qd) plan.delay = Plan::SHORT;
    return true;
}

// 問い合わせの Answer の欄 (知っている答え) にある、こちらの記録で TTL が本当の半分以上あるもの (ビット)。
// TC の付いた問い合わせのあとに続く、質問のないパケット (RFC 6762 の 7.2) を読むため。truncated にそのパケットの TC を返す。
// 問い合わせでないもの、壊れたものは 0
inline unsigned knownAnswers(const Responder& r, const uint8_t* msg, size_t n, bool& truncated) {
    using namespace detail;
    truncated = false;
    if (n < 12) return 0;
    const uint16_t flags = get16(msg + 2);
    if ((flags & 0x8000) != 0 || (flags & 0x7800) != 0 || (flags & 0x000F) != 0) return 0;
    truncated = (flags & 0x0200) != 0;
    const unsigned qd = get16(msg + 4), an = get16(msg + 6);
    size_t pos = 12;
    uint8_t nm[MAX_NAME];
    for (unsigned i = 0; i < qd; i++) {
        if (!readName(msg, n, pos, nm) || pos + 4 > n) return 0;
        pos += 4;
    }
    unsigned known = 0;
    for (unsigned i = 0; i < an; i++) {
        RR rr;
        if (!readRR(msg, n, pos, rr)) return known;
        if ((rr.cls & 0x7FFF) != CLASS_IN) continue;
        const unsigned bit = recordFor(r, rr.name, rr.type);
        if (bit != 0 && rr.ttl >= recTtl(bit) / 2 && sameRdata(r, bit, msg, n, rr.rdPos, rr.rdLen)) known |= bit;
    }
    return known;
}

// 応答を組み立てる。answers と additional は送る記録 (rate limit で減らしたもの)。legacy なら query の ID と質問を写す。
// 長さを返す (入らなければ 0)
inline size_t buildReply(const Responder& r, const Plan& plan, unsigned answers, unsigned additional,
                         const uint8_t* query, uint8_t* out, size_t size) {
    Writer w(out, size);
    // QR=1、AA=1 (RFC 6762 の 18.2、18.4)
    w.header(plan.legacy ? plan.id : 0, 0x8400);
    if (plan.legacy) {
        // 質問はそのまま写す (中の圧縮は質問の中の前の位置を指すので、同じ位置に写せば崩れない)
        w.raw(query + 12, plan.questionsEnd - 12);
        w.setCount(0, plan.questionCount);
    }
    uint16_t na = 0, nr = 0;
    for (unsigned b = 1; b < (1u << REC_COUNT); b <<= 1)
        if (answers & b) writeRecord(w, r, b, plan.legacy), na++;
    for (unsigned b = 1; b < (1u << REC_COUNT); b <<= 1)
        if (additional & b) writeRecord(w, r, b, plan.legacy), nr++;
    w.setCount(1, na);
    w.setCount(3, nr);
    return w.ok() && na > 0 ? w.length() : 0;
}

// 告知 (RFC 6762 の 8.3): 全部の記録を Answer に入れる (NSEC は Additional)
inline size_t buildAnnounce(const Responder& r, uint8_t* out, size_t size) {
    Plan p;
    const unsigned all = allRecords(r);
    const unsigned nsec = R_HOST_NSEC | R_INST_NSEC;
    return buildReply(r, p, all & ~nsec, all & nsec, nullptr, out, size);
}

// (buildProbe の中で使う) SRV と TXT を cache-flush なしで書く
inline void writeRecordProbe(Writer& w, const Responder& r) {
    w.beginRecord(r.instName, TYPE_SRV, CLASS_IN, TTL_HOST);
    w.put16(0), w.put16(0), w.put16(r.httpPort);
    w.name(r.hostName, false);
    w.endRecord();
    w.beginRecord(r.instName, TYPE_TXT, CLASS_IN, TTL_OTHER);
    w.raw(Responder::TXT_DATA, sizeof Responder::TXT_DATA);
    w.endRecord();
}

// 探り (RFC 6762 の 8.1、8.2): <host>.local (と <host>._http._tcp.local) の ANY を QU で尋ね、Authority に使いたい記録を書く
inline size_t buildProbe(const Responder& r, uint8_t* out, size_t size) {
    Writer w(out, size);
    w.header(0, 0);
    w.name(r.hostName);
    w.put16(TYPE_ANY), w.put16(CLASS_IN | CLASS_TOP);
    uint16_t qd = 1, ns = 1;
    if (r.service) {
        w.name(r.instName);
        w.put16(TYPE_ANY), w.put16(CLASS_IN | CLASS_TOP);
        qd++;
    }
    w.beginRecord(r.hostName, TYPE_A, CLASS_IN, TTL_HOST);
    w.raw(r.ip, 4);
    w.endRecord();
    if (r.service) {
        writeRecordProbe(w, r);
        ns += 2;
    }
    w.setCount(0, qd);
    w.setCount(2, ns);
    return w.ok() ? w.length() : 0;
}

// ほかの機械のパケットを見て、こちらの名前とぶつかるか
enum class Peer {
    NONE,     // 関係ない
    CONFLICT, // こちらの名前で違う中身の答えがあった (名前を変えて探り直す)
    LOST,     // 探り合いで負けた (1 秒待って同じ名前で探り直す。RFC 6762 の 8.2)
};

namespace detail {
// 記録 1 つの比べ方 (class、type、圧縮を戻した rdata。RFC 6762 の 8.2)
struct Tie {
    uint16_t cls, type;
    uint8_t data[6 + MAX_NAME];
    size_t len;
};
inline int compareTie(const Tie& a, const Tie& b) {
    if (a.cls != b.cls) return a.cls < b.cls ? -1 : 1;
    if (a.type != b.type) return a.type < b.type ? -1 : 1;
    const size_t m = a.len < b.len ? a.len : b.len;
    const int c = memcmp(a.data, b.data, m);
    if (c != 0) return c < 0 ? -1 : 1;
    return a.len == b.len ? 0 : a.len < b.len ? -1 : 1;
}
inline void sortTies(Tie* t, unsigned n) {
    for (unsigned i = 1; i < n; i++)
        for (unsigned j = i; j > 0 && compareTie(t[j - 1], t[j]) > 0; j--) {
            Tie x = t[j];
            t[j] = t[j - 1];
            t[j - 1] = x;
        }
}
// rdata を圧縮を戻して写す (PTR、SRV の名前)。入らなければ false
inline bool tieFromRR(const uint8_t* msg, size_t n, const RR& rr, Tie& t) {
    t.cls = rr.cls & 0x7FFF;
    t.type = rr.type;
    if (rr.type == TYPE_SRV && rr.rdLen >= 7) {
        memcpy(t.data, msg + rr.rdPos, 6);
        size_t p = rr.rdPos + 6;
        if (!readName(msg, rr.rdPos + rr.rdLen, p, t.data + 6)) return false;
        t.len = 6 + wireLen(t.data + 6);
        return true;
    }
    if (rr.rdLen > sizeof t.data) return false;
    memcpy(t.data, msg + rr.rdPos, rr.rdLen);
    t.len = rr.rdLen;
    (void)n;
    return true;
}
// 自分と相手の記録の並びを比べる。自分が負けなら true (RFC 6762 の 8.2.1)
inline bool loseTie(Tie* mine, unsigned nm, Tie* theirs, unsigned nt) {
    sortTies(mine, nm);
    sortTies(theirs, nt);
    for (unsigned i = 0; i < nm && i < nt; i++) {
        const int c = compareTie(mine[i], theirs[i]);
        if (c != 0) return c < 0;
    }
    return nm < nt; // 先に尽きたほうが負け (同じなら衝突ではない)
}
} // namespace detail

// ほかの機械のパケット (送り元の口 srcPort) を見る。probing なら探っている最中 (どの型でも、こちらの名前の答えはぶつかる)
inline Peer checkPeer(const Responder& r, const uint8_t* msg, size_t n, uint16_t srcPort, bool probing) {
    using namespace detail;
    if (n < 12) return Peer::NONE;
    const uint16_t flags = get16(msg + 2);
    if ((flags & 0x7800) != 0 || (flags & 0x000F) != 0) return Peer::NONE;
    const bool response = (flags & 0x8000) != 0;
    const unsigned qd = get16(msg + 4), an = get16(msg + 6), ns = get16(msg + 8), ar = get16(msg + 10);
    size_t pos = 12;
    uint8_t nm[MAX_NAME];
    bool askHost = false, askInst = false;
    for (unsigned i = 0; i < qd; i++) {
        if (!readName(msg, n, pos, nm) || pos + 4 > n) return Peer::NONE;
        pos += 4;
        if (sameName(nm, r.hostName)) askHost = true;
        if (r.service && sameName(nm, r.instName)) askInst = true;
    }
    if (response) {
        if (srcPort != PORT) return Peer::NONE; // RFC 6762 の 6 章
        uint8_t srv[6 + MAX_NAME];
        const size_t srvLen = r.srvData(srv);
        for (unsigned i = 0; i < an + ns + ar; i++) {
            RR rr;
            if (!readRR(msg, n, pos, rr)) return Peer::NONE;
            if ((rr.cls & 0x7FFF) != CLASS_IN) continue;
            const bool host = sameName(rr.name, r.hostName);
            const bool inst = r.service && sameName(rr.name, r.instName);
            if (!host && !inst) continue;
            if (rr.ttl == 0) continue; // 別れの告知 (goodbye) はぶつからない
            // 同じ中身なら、ぶつからない (RFC 6762 の 9 章)
            bool same = false;
            if (host && rr.type == TYPE_A) same = rr.rdLen == 4 && memcmp(msg + rr.rdPos, r.ip, 4) == 0;
            else if (host && rr.type == TYPE_NSEC) same = true; // NSEC は中身を比べない (A があるのはこちら)
            else if (inst && rr.type == TYPE_SRV) {
                // 数の部分はバイトで、宛先の名前は大文字小文字を区別せずに比べる (RFC 6762 の 16 章)
                Tie t;
                same = tieFromRR(msg, n, rr, t) && t.len == srvLen && memcmp(t.data, srv, 6) == 0 &&
                       sameName(t.data + 6, srv + 6);
            } else if (inst && rr.type == TYPE_TXT) {
                same = true; // TXT の中身の違いではぶつけない (SRV で決まる)
            } else if (inst && rr.type == TYPE_NSEC) {
                same = true;
            }
            if (same) continue;
            // 探っている最中はどの型でもぶつかる。そうでなければ、こちらの持つ型 (A、SRV) で中身が違うときだけ
            if (probing || (host && rr.type == TYPE_A) || (inst && rr.type == TYPE_SRV)) return Peer::CONFLICT;
        }
        return Peer::NONE;
    }
    // 問い合わせ: 探り合い (同じ名前を同時に探っている) だけを見る
    if (!probing || (!askHost && !askInst)) return Peer::NONE;
    for (unsigned i = 0; i < an; i++) {
        RR rr;
        if (!readRR(msg, n, pos, rr)) return Peer::NONE;
    }
    // 相手の記録は全部を並べて比べる (先頭のいくつかで決めると、並び順で勝ち負けが変わる)。
    // MAX_TIE を超えるほど並べてくるものは比べきれないので、負けとして 1 秒後に探り直す
    static constexpr unsigned MAX_TIE = 8; // 1 つ 270 バイトほど。タスクのスタック (32KB) に置く
    Tie hostT[MAX_TIE], instT[MAX_TIE];
    unsigned nh = 0, ni = 0;
    for (unsigned i = 0; i < ns; i++) {
        RR rr;
        if (!readRR(msg, n, pos, rr)) return Peer::NONE;
        if (askHost && sameName(rr.name, r.hostName)) {
            if (nh == MAX_TIE) return Peer::LOST;
            if (tieFromRR(msg, n, rr, hostT[nh])) nh++;
        } else if (askInst && sameName(rr.name, r.instName)) {
            if (ni == MAX_TIE) return Peer::LOST;
            if (tieFromRR(msg, n, rr, instT[ni])) ni++;
        }
    }
    if (nh > 0) {
        Tie mine[1];
        mine[0].cls = CLASS_IN, mine[0].type = TYPE_A, mine[0].len = 4;
        memcpy(mine[0].data, r.ip, 4);
        if (loseTie(mine, 1, hostT, nh)) return Peer::LOST;
    }
    if (ni > 0) {
        Tie mine[2];
        mine[0].cls = CLASS_IN, mine[0].type = TYPE_SRV;
        mine[0].len = r.srvData(mine[0].data);
        mine[1].cls = CLASS_IN, mine[1].type = TYPE_TXT, mine[1].len = sizeof Responder::TXT_DATA;
        memcpy(mine[1].data, Responder::TXT_DATA, sizeof Responder::TXT_DATA);
        if (loseTie(mine, 2, instT, ni)) return Peer::LOST;
    }
    return Peer::NONE;
}

// 同じ記録を 1 秒に 2 回以上 multicast しない (探りへの守りは 250ms。RFC 6762 の 6 章)。時刻は ms
class RateLimit {
public:
    // bits のうち、minMs より前に multicast したもの (と一度も出していないもの) だけを返す
    unsigned allowed(unsigned bits, uint64_t nowMs, unsigned minMs) const {
        unsigned ok = 0;
        for (unsigned i = 0; i < REC_COUNT; i++) {
            const unsigned b = 1u << i;
            if ((bits & b) && (!sent_[i] || nowMs - last_[i] >= minMs)) ok |= b;
        }
        return ok;
    }
    // bits のすべてを multicast してよくなる時刻 (もうよければ nowMs)
    uint64_t nextAllowed(unsigned bits, uint64_t nowMs, unsigned minMs) const {
        uint64_t t = nowMs;
        for (unsigned i = 0; i < REC_COUNT; i++)
            if ((bits & (1u << i)) && sent_[i] && last_[i] + minMs > t) t = last_[i] + minMs;
        return t;
    }
    void mark(unsigned bits, uint64_t nowMs) {
        for (unsigned i = 0; i < REC_COUNT; i++)
            if (bits & (1u << i)) last_[i] = nowMs, sent_[i] = true;
    }
    // bits のどれもが、TTL の 4 分の 1 より近くに multicast してあるか (QU に unicast で答えてよいか。RFC 6762 の 5.4)
    bool fresh(unsigned bits, uint64_t nowMs) const {
        for (unsigned i = 0; i < REC_COUNT; i++) {
            const unsigned b = 1u << i;
            if ((bits & b) && (!sent_[i] || nowMs - last_[i] >= (uint64_t)recTtl(b) * 1000 / 4)) return false;
        }
        return true;
    }
    void reset() {
        for (unsigned i = 0; i < REC_COUNT; i++) sent_[i] = false;
    }

private:
    uint64_t last_[REC_COUNT] = {};
    bool sent_[REC_COUNT] = {};
};

// 待たせている multicast の応答 (RFC 6762 の 6、6.4、7.2)。記録ごとに (Answer でも Additional でも)、尋ねた相手を覚える。
// TC の付いた問い合わせの続きで、ある記録を求めた相手が 1 つだけで、その相手が知っていると言えば、その記録を除く
// (ほかの相手も求めた記録は除かない)。時刻は ms
class Pending {
public:
    bool empty() const { return ans_ == 0; }
    uint64_t due() const { return due_; }
    unsigned answers() const { return ans_; }
    unsigned additional() const { return add_ & ~ans_; }
    // from が answers を尋ねた (additional はそれに付ける記録)。dueMs までに送る (truncated なら、続きを待つので早めない)
    void add(unsigned answers, unsigned additional, const uint8_t from[4], uint64_t dueMs, bool truncated) {
        if (ans_ == 0) {
            due_ = dueMs;
            tc_ = truncated;
        } else if (truncated) {
            tc_ = true;
            if (dueMs > due_) due_ = dueMs;
        } else if (!tc_ && dueMs < due_) {
            due_ = dueMs;
        }
        const unsigned want = answers | additional;
        for (unsigned i = 0; i < REC_COUNT; i++) {
            const unsigned b = 1u << i;
            if (!(want & b)) continue;
            if (!((ans_ | add_) & b)) {
                memcpy(from_[i], from, 4);
                multi_[i] = false;
            } else if (memcmp(from_[i], from, 4) != 0) {
                multi_[i] = true;
            }
        }
        ans_ |= answers;
        add_ |= additional;
    }
    // from が known を知っている (TC の続き)。truncated ならさらに続くので、dueMs まで延ばす
    void known(unsigned known, const uint8_t from[4], bool truncated, uint64_t dueMs) {
        for (unsigned i = 0; i < REC_COUNT; i++) {
            const unsigned b = 1u << i;
            if ((known & (ans_ | add_) & b) && !multi_[i] && memcmp(from_[i], from, 4) == 0) {
                ans_ &= ~b;
                add_ &= ~b;
            }
        }
        if (ans_ == 0) add_ = 0;
        else if (truncated && dueMs > due_) due_ = dueMs;
    }
    // 送る答えを取り出して空にする (Additional は先に additional() で読む)
    unsigned take() {
        const unsigned a = ans_;
        ans_ = add_ = 0;
        tc_ = false;
        return a;
    }

private:
    unsigned ans_ = 0, add_ = 0;
    uint64_t due_ = 0;
    bool tc_ = false;
    uint8_t from_[REC_COUNT][4] = {};
    bool multi_[REC_COUNT] = {};
};

// 2 つの IPv4 アドレスが同じ網か (mask はネットマスク)
inline bool sameSubnet(const uint8_t a[4], const uint8_t b[4], const uint8_t mask[4]) {
    for (int i = 0; i < 4; i++)
        if ((a[i] & mask[i]) != (b[i] & mask[i])) return false;
    return true;
}

} // namespace mdns
} // namespace platform
