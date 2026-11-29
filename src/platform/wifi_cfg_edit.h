// Wi-Fi の設定のファイル (/pix68k/wifi.cfg、wpa_supplicant.conf の書き方) を、設定メニューから書き換える (#449)。
// 書き換えるのは network={...} の塊だけで、ほかの行 (country=、コメント、手で書いた設定) はそのまま残す。
// SSID は "..."、P"..." (エスケープ付き)、16 進の 3 通りを読む。書くときは、引用符で囲んで読み違えないものは "..."、
// そうでなければ 16 進にする。パスワードは平文で書かず、wifi_psk.h で作った psk= の 64 桁の 16 進を書く。
// 書いた塊には priority= を付け、ほかの塊より大きくする (wpa_supplicant は priority の大きいものから選ぶ。前の網は
// 消さないので、新しい網につながらなければ前の網に戻れる)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

static constexpr size_t WIFI_CFG_MAX = 8192; // 読み書きする wifi.cfg の大きさの上限
static constexpr size_t WIFI_SSID_MAX = 32;

// network={...} の塊 1 つ
struct WifiCfgNetwork {
    size_t begin = 0, end = 0;   // 塊の行の範囲 (network={ の行の頭から } の行の改行の後ろまで)
    uint8_t ssid[WIFI_SSID_MAX] = {};
    uint8_t ssidLen = 0;
    bool ssidKnown = false;      // ssid= を読めた
    bool open = false;           // key_mgmt=NONE (パスワードなし)
    bool scanSsid = false;       // scan_ssid=1 (SSID を出さない AP を、名前を指して探す)
    int priority = 0;
};

namespace wifi_cfg_detail {
inline bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r'; }
inline int hexVal(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
// 1 行 (改行を含まない、[p, e)) を wpa_supplicant と同じように整える: 頭の空白、# のコメント (引用符の中は除く)、
// 後ろの空白を除く。残りを [*b, *eOut) に返す。空なら false
inline bool trimLine(const char* p, const char* e, const char*& b, const char*& eOut) {
    while (p < e && isSpace(*p)) p++;
    if (p == e || *p == '#') return false;
    // wpa_config_get_line() と同じ: 最初の # の前に引用符の組があれば、その組の後ろの # を探す
    const char* hash = nullptr;
    for (const char* q = p; q < e; q++)
        if (*q == '#') {
            hash = q;
            break;
        }
    const char* s = p;
    while (hash != nullptr) {
        const char* open = nullptr;
        for (const char* q = s; q < e; q++)
            if (*q == '"') {
                open = q;
                break;
            }
        if (open == nullptr || open > hash) break;
        const char* close = nullptr;
        for (const char* q = open + 1; q < e; q++)
            if (*q == '"') {
                close = q;
                break;
            }
        if (close == nullptr) break;
        s = close + 1;
        if (s > hash) {
            hash = nullptr;
            for (const char* q = s; q < e; q++)
                if (*q == '#') {
                    hash = q;
                    break;
                }
        }
    }
    if (hash != nullptr) e = hash;
    while (e > p && (isSpace(e[-1]) || e[-1] == '\n')) e--;
    if (e == p) return false;
    b = p;
    eOut = e;
    return true;
}
inline bool startsWith(const char* b, const char* e, const char* s) {
    const size_t n = strlen(s);
    return (size_t)(e - b) >= n && memcmp(b, s, n) == 0;
}
inline bool equals(const char* b, const char* e, const char* s) { return (size_t)(e - b) == strlen(s) && memcmp(b, s, strlen(s)) == 0; }
// ssid= の値 ([b, e)) を読む
inline bool parseSsid(const char* b, const char* e, uint8_t* out, uint8_t& len) {
    len = 0;
    if (e - b >= 2 && *b == '"') {
        // 最後の " までが中身 (wpa_config_parse_string() と同じ)
        if (e[-1] != '"') return false;
        const size_t n = (size_t)(e - b - 2);
        if (n == 0 || n > WIFI_SSID_MAX) return false;
        memcpy(out, b + 1, n);
        len = (uint8_t)n;
        return true;
    }
    if (e - b >= 3 && b[0] == 'P' && b[1] == '"') {
        if (e[-1] != '"') return false;
        size_t n = 0;
        for (const char* p = b + 2; p < e - 1; p++) {
            uint8_t c = (uint8_t)*p;
            if (c == '\\' && p + 1 < e - 1) {
                const char x = *++p;
                if (x == 'n') c = '\n';
                else if (x == 'r') c = '\r';
                else if (x == 't') c = '\t';
                else if (x == 'e') c = 0x1b;
                else if (x == 'x' && p + 2 < e - 1 && hexVal(p[1]) >= 0 && hexVal(p[2]) >= 0) {
                    c = (uint8_t)(hexVal(p[1]) * 16 + hexVal(p[2]));
                    p += 2;
                } else if (x >= '0' && x <= '7') {
                    int v = x - '0';
                    for (int k = 0; k < 2 && p + 1 < e - 1 && p[1] >= '0' && p[1] <= '7'; k++) v = v * 8 + (*++p - '0');
                    c = (uint8_t)v;
                } else c = (uint8_t)x;
            }
            if (n >= WIFI_SSID_MAX) return false;
            out[n++] = c;
        }
        if (n == 0) return false;
        len = (uint8_t)n;
        return true;
    }
    const size_t n = (size_t)(e - b);
    if (n == 0 || n % 2 != 0 || n / 2 > WIFI_SSID_MAX) return false;
    for (size_t i = 0; i < n; i += 2) {
        const int h = hexVal(b[i]), l = hexVal(b[i + 1]);
        if (h < 0 || l < 0) return false;
        out[i / 2] = (uint8_t)(h * 16 + l);
    }
    len = (uint8_t)(n / 2);
    return true;
}
inline bool parseInt(const char* b, const char* e, int& v) {
    bool neg = false;
    if (b < e && *b == '-') {
        neg = true;
        b++;
    }
    if (b == e) return false;
    long x = 0;
    for (; b < e; b++) {
        if (*b < '0' || *b > '9') return false;
        x = x * 10 + (*b - '0');
        if (x > 1000000000L) return false;
    }
    v = (int)(neg ? -x : x);
    return true;
}
// 正しい UTF-8 の並びなら、その長さ (1 から 4)。でなければ 0
inline int utf8Len(const uint8_t* s, size_t n) {
    const uint8_t c = s[0];
    int len = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 0;
    if (len == 0 || (size_t)len > n) return 0;
    for (int i = 1; i < len; i++)
        if ((s[i] & 0xc0) != 0x80) return 0;
    if (len == 2 && c < 0xc2) return 0;
    return len;
}

// 書き出す先 (足りなければ ok を false にする)
struct Out {
    char* p;
    size_t size, n = 0;
    bool ok = true;
    void add(const char* s, size_t len) {
        if (!ok || n + len >= size) {
            ok = false;
            return;
        }
        memcpy(p + n, s, len);
        n += len;
        p[n] = 0;
    }
    void add(const char* s) { add(s, strlen(s)); }
    void addInt(int v) {
        char buf[16];
        int i = sizeof buf;
        bool neg = v < 0;
        unsigned u = neg ? 0u - (unsigned)v : (unsigned)v;
        do {
            buf[--i] = (char)('0' + u % 10);
            u /= 10;
        } while (u != 0);
        if (neg) buf[--i] = '-';
        add(buf + i, sizeof buf - i);
    }
};
} // namespace wifi_cfg_detail

// SSID を ssid= の値として書くとき、引用符で囲んでよいか (制御文字、"、正しくない UTF-8 を含まない)。だめなら 16 進で書く
inline bool wifiSsidQuotable(const uint8_t* ssid, size_t len) {
    for (size_t i = 0; i < len;) {
        const uint8_t c = ssid[i];
        if (c < 0x20 || c == 0x7f || c == '"') return false;
        const int n = wifi_cfg_detail::utf8Len(ssid + i, len - i);
        if (n == 0) return false;
        i += (size_t)n;
    }
    return len > 0;
}

// 画面に出す SSID (UTF-8)。制御文字と正しくない UTF-8 は ? にする。空なら "(hidden)"
inline void wifiSsidDisplay(const uint8_t* ssid, size_t len, char* out, size_t size) {
    size_t n = 0;
    if (size == 0) return;
    if (len == 0) {
        const char* h = "(hidden)";
        while (*h && n + 1 < size) out[n++] = *h++;
        out[n] = 0;
        return;
    }
    for (size_t i = 0; i < len;) {
        const int u = wifi_cfg_detail::utf8Len(ssid + i, len - i);
        if (u == 0 || ssid[i] < 0x20 || ssid[i] == 0x7f) {
            if (n + 1 >= size) break;
            out[n++] = '?';
            i++;
            continue;
        }
        if (n + (size_t)u >= size) break;
        memcpy(out + n, ssid + i, (size_t)u);
        n += (size_t)u;
        i += (size_t)u;
    }
    out[n] = 0;
}

// 書き終えた設定に見えるか。置き換えの途中で止まった wifi.cfg.new を wifi.cfg の代わりに使ってよいかを決める
// (書くのは wifiCfgApply() の出力で、改行で終わり、network={ はすべて } で閉じている。#449)
inline bool wifiCfgComplete(const char* text, size_t len) {
    using namespace wifi_cfg_detail;
    if (len == 0 || text[len - 1] != '\n') return false;
    for (size_t i = 0; i < len; i++)
        if (text[i] == 0) return false; // ベアメタル (Circle) には memchr() がない
    bool in = false;
    for (size_t pos = 0; pos < len;) {
        size_t end = pos;
        while (end < len && text[end] != '\n') end++;
        const char *b, *e;
        if (trimLine(text + pos, text + end, b, e)) {
            if (!in && equals(b, e, "network={")) in = true;
            else if (in && equals(b, e, "}")) in = false;
        }
        pos = end < len ? end + 1 : end;
    }
    return !in;
}

// text (len バイト) の network={...} の塊を out に max 個まで入れる。返すのは塊の数 (max を超えた分も数える)
inline int wifiCfgNetworks(const char* text, size_t len, WifiCfgNetwork* out, int max) {
    using namespace wifi_cfg_detail;
    int count = 0;
    bool in = false;
    WifiCfgNetwork cur;
    for (size_t pos = 0; pos < len;) {
        size_t end = pos;
        while (end < len && text[end] != '\n') end++;
        const size_t next = end < len ? end + 1 : end;
        const char *b, *e;
        if (trimLine(text + pos, text + end, b, e)) {
            if (!in) {
                if (equals(b, e, "network={")) {
                    in = true;
                    cur = WifiCfgNetwork();
                    cur.begin = pos;
                }
            } else if (equals(b, e, "}")) {
                in = false;
                cur.end = next;
                if (count < max) out[count] = cur;
                count++;
            } else if (startsWith(b, e, "ssid=")) {
                cur.ssidKnown = parseSsid(b + 5, e, cur.ssid, cur.ssidLen);
            } else if (startsWith(b, e, "priority=")) {
                int v;
                if (parseInt(b + 9, e, v)) cur.priority = v;
            } else if (equals(b, e, "key_mgmt=NONE")) {
                cur.open = true;
            } else if (equals(b, e, "scan_ssid=1")) {
                cur.scanSsid = true;
            }
        }
        pos = next;
    }
    return count;
}

// country= の行があるか (塊の外)
inline bool wifiCfgHasCountry(const char* text, size_t len) {
    using namespace wifi_cfg_detail;
    bool in = false;
    for (size_t pos = 0; pos < len;) {
        size_t end = pos;
        while (end < len && text[end] != '\n') end++;
        const char *b, *e;
        if (trimLine(text + pos, text + end, b, e)) {
            if (!in && equals(b, e, "network={")) in = true;
            else if (in && equals(b, e, "}")) in = false;
            else if (!in && startsWith(b, e, "country=")) return true;
        }
        pos = end < len ? end + 1 : end;
    }
    return false;
}

// 書き換えの中身
struct WifiCfgChange {
    enum Kind { ADD, REMOVE, PREFER };
    Kind kind = ADD;
    const uint8_t* ssid = nullptr;
    size_t ssidLen = 0;
    // ADD のとき: psk= の 64 桁の 16 進 (nullptr ならパスワードなしの網。key_mgmt=NONE)。hidden は scan_ssid=1
    // (SSID を出さない AP。手で SSID を入れたときに付ける)
    const char* pskHex = nullptr;
    bool hidden = false;
};

// text (len バイト) に change を当てたものを out (size バイト) に作る。
//   ADD: 同じ SSID の塊を除き、最後に新しい塊を足す
//   REMOVE: 同じ SSID の塊を除く
//   PREFER: 同じ SSID の塊の priority= を書き換える (元の塊のほかの行は残す)
// ADD と PREFER の priority は、ほかの塊の最大 + 1 (1 以上)。country= がなければ頭に country=JP を足す。
// 作れない (SSID が空か長すぎる、psk が 64 桁の 16 進でない、out が小さい、PREFER で塊がない) なら false
inline bool wifiCfgApply(const char* text, size_t len, const WifiCfgChange& change, char* out, size_t size, size_t& outLen) {
    using namespace wifi_cfg_detail;
    outLen = 0;
    if (size == 0 || change.ssid == nullptr || change.ssidLen == 0 || change.ssidLen > WIFI_SSID_MAX) return false;
    if (change.kind == WifiCfgChange::ADD && change.pskHex != nullptr) {
        if (strlen(change.pskHex) != 64) return false;
        for (int i = 0; i < 64; i++)
            if (hexVal(change.pskHex[i]) < 0) return false;
    }
    static constexpr int MAX_NETS = 64;
    WifiCfgNetwork nets[MAX_NETS];
    const int count = wifiCfgNetworks(text, len, nets, MAX_NETS);
    if (count > MAX_NETS) return false;
    auto same = [&](const WifiCfgNetwork& n) {
        return n.ssidKnown && n.ssidLen == change.ssidLen && memcmp(n.ssid, change.ssid, change.ssidLen) == 0;
    };
    int prio = 0, matched = 0;
    for (int i = 0; i < count; i++) {
        if (same(nets[i])) matched++;
        else if (nets[i].priority > prio) prio = nets[i].priority;
    }
    prio++;
    if (change.kind == WifiCfgChange::PREFER && matched == 0) return false;
    Out o{out, size};
    out[0] = 0;
    if (!wifiCfgHasCountry(text, len)) o.add("country=JP\n");
    size_t pos = 0;
    for (int i = 0; i < count; i++) {
        o.add(text + pos, nets[i].begin - pos);
        pos = nets[i].end;
        if (!same(nets[i])) {
            o.add(text + nets[i].begin, nets[i].end - nets[i].begin);
            continue;
        }
        if (change.kind != WifiCfgChange::PREFER) continue;
        // priority= の行を除き、} の前に新しい priority= を入れる
        bool prioAdded = false;
        for (size_t p = nets[i].begin; p < nets[i].end;) {
            size_t e = p;
            while (e < nets[i].end && text[e] != '\n') e++;
            const size_t next = e < nets[i].end ? e + 1 : e;
            const char *tb, *te;
            const bool has = trimLine(text + p, text + e, tb, te);
            if (has && startsWith(tb, te, "priority=")) {
                p = next;
                continue;
            }
            if (has && p != nets[i].begin && equals(tb, te, "}") && !prioAdded) {
                o.add("\tpriority=");
                o.addInt(prio);
                o.add("\n");
                prioAdded = true;
            }
            o.add(text + p, next - p);
            if (next == e && e == nets[i].end && e > p) o.add("\n");
            p = next;
        }
    }
    o.add(text + pos, len - pos);
    if (change.kind == WifiCfgChange::ADD) {
        if (o.n > 0 && out[o.n - 1] != '\n') o.add("\n");
        o.add("network={\n\tssid=");
        if (wifiSsidQuotable(change.ssid, change.ssidLen)) {
            o.add("\"");
            o.add((const char*)change.ssid, change.ssidLen);
            o.add("\"");
        } else {
            static const char kHex[] = "0123456789abcdef";
            for (size_t i = 0; i < change.ssidLen; i++) {
                const char h[2] = {kHex[change.ssid[i] >> 4], kHex[change.ssid[i] & 15]};
                o.add(h, 2);
            }
        }
        o.add("\n");
        if (change.hidden) o.add("\tscan_ssid=1\n");
        if (change.pskHex != nullptr) {
            o.add("\tpsk=");
            o.add(change.pskHex);
            o.add("\n");
        } else {
            o.add("\tkey_mgmt=NONE\n");
        }
        o.add("\tpriority=");
        o.addInt(prio);
        o.add("\n}\n");
    }
    // いつも改行で終える (元の最後の行に改行がなくても)。書き終えたかを wifiCfgComplete() で見るため
    if (o.ok && o.n > 0 && out[o.n - 1] != '\n') o.add("\n");
    if (!o.ok) {
        memset(out, 0, size); // psk を残さない
        return false;
    }
    outLen = o.n;
    return true;
}

} // namespace platform
