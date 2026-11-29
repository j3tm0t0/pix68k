// Pi だけで更新する機能 (#438) の、TLS を使わない部品: 取りに行く先 (OtaSource)、 URL、HTTP/1.1 の応答の先頭、SHA256SUMS、版の名前。
// pix68kcli (tools/pix68kcli/update.go、update_apply.go) と同じ決まりにしてある。届いたものは信用しない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

constexpr size_t OTA_HOST_MAX = 80;
constexpr size_t OTA_PATH_MAX = 1400; // GitHub の転送先 (署名付きの URL) は 900 バイトほど
constexpr size_t OTA_TAG_MAX = 40;

namespace ota_detail {
inline bool isAlnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline bool endsWith(const char* s, const char* tail) {
    const size_t n = strlen(s), t = strlen(tail);
    return n >= t && memcmp(s + n - t, tail, t) == 0;
}
} // namespace ota_detail

// 版の名前 (update.go の reTag: ^v[0-9][0-9A-Za-z.+-]*$)。長さは OTA_TAG_MAX 未満
inline bool otaValidTag(const char* tag) {
    const size_t n = strlen(tag);
    if (n < 2 || n >= OTA_TAG_MAX || tag[0] != 'v' || !ota_detail::isDigit(tag[1])) return false;
    for (size_t i = 2; i < n; i++)
        if (!ota_detail::isAlnum(tag[i]) && tag[i] != '.' && tag[i] != '+' && tag[i] != '-') return false;
    return true;
}

struct OtaUrl {
    char host[OTA_HOST_MAX] = {};
    char path[OTA_PATH_MAX] = {};
};

// 「https://ホスト/パス」だけを受け付ける (ポート、利用者名、http は断る)。ホストは小文字にする
inline bool otaParseUrl(const char* url, OtaUrl& u) {
    static const char kScheme[] = "https://";
    if (strncmp(url, kScheme, 8) != 0) return false;
    const char* h = url + 8;
    size_t hn = 0;
    while (h[hn] != 0 && h[hn] != '/') {
        const char c = h[hn];
        if (!ota_detail::isAlnum(c) && c != '.' && c != '-') return false; // ':' や '@' もここで断る
        hn++;
    }
    if (hn == 0 || hn >= sizeof u.host || h[hn] != '/') return false;
    const size_t pn = strlen(h + hn);
    if (pn >= sizeof u.path) return false;
    for (size_t i = 0; i < pn; i++)
        if ((unsigned char)h[hn + i] <= 0x20 || (unsigned char)h[hn + i] >= 0x7f) return false; // 改行などを要求に入れない
    for (size_t i = 0; i < hn; i++) u.host[i] = ota_detail::lower(h[i]);
    u.host[hn] = 0;
    memcpy(u.path, h + hn, pn + 1);
    return true;
}

// 取りに行く先。URL の決まりとファイルの単位をここにまとめてあり、配る場所を替えるとき (たとえば CDN に機種ごとの
// ファイルを置く) は、この表を足して OtaFetcher に渡す。今あるのは GitHub の Releases (otaGithubSource()) だけ
struct OtaSource {
    // GET すると、最新の版のページに転送 (301 / 302) される URL。転送先は tagUrlPrefix + 版の名前
    const char* latestUrl;
    const char* tagUrlPrefix;
    // downloadPrefix + 版の名前 + "/" + ファイルの名前 で、その版のファイルが取れる
    const char* downloadPrefix;
    // ファイルの単位
    enum Unit {
        ZIP_ALL_MODELS, // SHA256SUMS と、全機種のカーネルが入った pix68k-<版>.zip (今の Release)
    } unit;
    // 取りに行ってよいホスト (転送先も含む)。"." で始まるものは、その終わり方をするホストすべて。nullptr で終わる
    const char* const* hosts;
};

// GitHub の公開リポジトリ (j3tm0t0/pix68k) の Releases。ファイルは *.githubusercontent.com に転送される
inline const OtaSource& otaGithubSource() {
    static const char* const kHosts[] = {"github.com", ".githubusercontent.com", nullptr};
    static const OtaSource kSource = {"https://github.com/j3tm0t0/pix68k/releases/latest",
                                      "https://github.com/j3tm0t0/pix68k/releases/tag/",
                                      "https://github.com/j3tm0t0/pix68k/releases/download/", OtaSource::ZIP_ALL_MODELS, kHosts};
    return kSource;
}

// 取りに行ってよいホストか
inline bool otaHostAllowed(const OtaSource& source, const char* host) {
    for (const char* const* h = source.hosts; *h != nullptr; h++)
        if ((*h)[0] == '.' ? ota_detail::endsWith(host, *h) : strcmp(host, *h) == 0) return true;
    return false;
}

// HTTP/1.1 の応答の先頭 (空行まで) を読んだもの
struct OtaResponse {
    int status = 0;
    bool hasLength = false;
    uint64_t length = 0;
    bool chunked = false;
    char location[8 + OTA_HOST_MAX + OTA_PATH_MAX] = {};
    char date[40] = {};
};

// head の n バイトは、状態の行から空行の手前まで (行の区切りは CRLF)。読めなければ false
inline bool otaParseResponse(const char* head, size_t n, OtaResponse& r) {
    using namespace ota_detail;
    r = OtaResponse();
    if (n < 12 || memcmp(head, "HTTP/1.", 7) != 0 || head[8] != ' ') return false;
    if (!isDigit(head[9]) || !isDigit(head[10]) || !isDigit(head[11])) return false;
    r.status = (head[9] - '0') * 100 + (head[10] - '0') * 10 + (head[11] - '0');
    size_t pos = 0;
    while (pos < n && head[pos] != '\n') pos++;
    for (pos++; pos < n;) {
        size_t eol = pos;
        while (eol < n && head[eol] != '\n') eol++;
        size_t end = eol;
        if (end > pos && head[end - 1] == '\r') end--;
        size_t colon = pos;
        while (colon < end && head[colon] != ':') colon++;
        if (colon == end) return false;
        size_t v = colon + 1;
        while (v < end && (head[v] == ' ' || head[v] == '\t')) v++;
        while (end > v && (head[end - 1] == ' ' || head[end - 1] == '\t')) end--;
        const size_t kn = colon - pos, vn = end - v;
        auto is = [&](const char* key) {
            if (strlen(key) != kn) return false;
            for (size_t i = 0; i < kn; i++)
                if (lower(head[pos + i]) != key[i]) return false;
            return true;
        };
        if (is("content-length")) {
            if (r.hasLength || vn == 0 || vn > 12) return false;
            for (size_t i = 0; i < vn; i++) {
                if (!isDigit(head[v + i])) return false;
                r.length = r.length * 10 + (uint64_t)(head[v + i] - '0');
            }
            r.hasLength = true;
        } else if (is("transfer-encoding")) {
            r.chunked = true; // identity のほかは扱わない (呼ぶ側が断る)
        } else if (is("location")) {
            if (r.location[0] != 0 || vn == 0 || vn >= sizeof r.location) return false;
            memcpy(r.location, head + v, vn);
            r.location[vn] = 0;
        } else if (is("date")) {
            if (vn < sizeof r.date) {
                memcpy(r.date, head + v, vn);
                r.date[vn] = 0;
            }
        }
        pos = eol + 1;
    }
    return true;
}

// 「Fri, 27 Nov 2026 04:51:59 GMT」を 1970 年からの秒にする。読めなければ 0
inline uint64_t otaParseHttpDate(const char* s) {
    using ota_detail::isDigit;
    static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (strlen(s) != 29 || s[3] != ',' || s[4] != ' ' || s[7] != ' ' || s[11] != ' ' || s[16] != ' ' || s[19] != ':' ||
        s[22] != ':' || strcmp(s + 25, " GMT") != 0)
        return 0;
    static const int kDigits[] = {5, 6, 12, 13, 14, 15, 17, 18, 20, 21, 23, 24};
    for (int i : kDigits)
        if (!isDigit(s[i])) return 0;
    auto two = [&](int i) { return (unsigned)((s[i] - '0') * 10 + (s[i + 1] - '0')); };
    const unsigned day = two(5), year = two(12) * 100 + two(14), hour = two(17), minute = two(20), second = two(23);
    int month = -1;
    for (int m = 0; m < 12; m++)
        if (memcmp(s + 8, kMonths + 3 * m, 3) == 0) month = m;
    if (month < 0 || day < 1 || day > 31 || year < 1970 || hour > 23 || minute > 59 || second > 60) return 0;
    // 3 月を年の始めにした日数の数え方
    const unsigned y = month < 2 ? year - 1 : year, m = (unsigned)(month < 2 ? month + 10 : month - 2);
    const uint64_t days = 365ull * y + y / 4 - y / 100 + y / 400 + (153 * m + 2) / 5 + day - 1 - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second;
}

// 最新の版への転送先 (prefix + 版の名前。prefix は OtaSource::tagUrlPrefix) から版の名前を取り出す
inline bool otaTagFromLocation(const char* location, const char* prefix, char tag[OTA_TAG_MAX]) {
    const size_t pn = strlen(prefix);
    if (strncmp(location, prefix, pn) != 0) return false;
    const char* p = location + pn;
    if (strlen(p) >= OTA_TAG_MAX) return false;
    strcpy(tag, p);
    return otaValidTag(tag);
}

// SHA256SUMS から name の値を取り出す (update.go の sumFor() と同じ: 2 つあるか、16 進 64 文字でなければ断る)
inline bool otaSumFor(const char* sums, size_t n, const char* name, char out[65]) {
    const size_t nameLen = strlen(name);
    bool found = false;
    for (size_t pos = 0; pos < n;) {
        size_t eol = pos;
        while (eol < n && sums[eol] != '\n') eol++;
        size_t end = eol;
        if (end > pos && sums[end - 1] == '\r') end--;
        // 「値、空白、(* が付くことがある) 名前」
        size_t sp = pos;
        while (sp < end && sums[sp] != ' ' && sums[sp] != '\t') sp++;
        size_t f = sp;
        while (f < end && (sums[f] == ' ' || sums[f] == '\t')) f++;
        if (f < end && sums[f] == '*') f++;
        if (f > sp && end - f == nameLen && memcmp(sums + f, name, nameLen) == 0) {
            if (found || sp - pos != 64) return false;
            for (size_t i = 0; i < 64; i++) {
                const char c = sums[pos + i];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
                out[i] = c;
            }
            out[64] = 0;
            found = true;
        }
        pos = eol + 1;
    }
    return found;
}

enum class OtaOrder { Unknown, Same, Newer, Older };

namespace ota_detail {
// vX.Y.Z か vX.Y.Z-beta.N (update_apply.go の reVersion)。beta のない版は 4 つめを 1<<30 にする
inline bool versionParts(const char* v, unsigned out[4]) {
    if (*v++ != 'v') return false;
    for (int i = 0; i < 4; i++) {
        unsigned x = 0, digits = 0;
        while (isDigit(*v) && digits < 7) x = x * 10 + (unsigned)(*v++ - '0'), digits++;
        if (digits < 1 || digits > 6) return false;
        out[i] = x;
        if (i < 2) {
            if (*v++ != '.') return false;
        } else if (i == 2) {
            if (*v == 0) {
                out[3] = 1u << 30;
                return true;
            }
            if (strncmp(v, "-beta.", 6) != 0) return false;
            v += 6;
        }
    }
    return *v == 0;
}
} // namespace ota_detail

// to が from より新しいか (update_apply.go の compareVersions() と同じ)
inline OtaOrder otaCompareVersions(const char* from, const char* to) {
    unsigned a[4], b[4];
    if (!ota_detail::versionParts(from, a) || !ota_detail::versionParts(to, b)) return OtaOrder::Unknown;
    for (int i = 0; i < 4; i++) {
        if (b[i] > a[i]) return OtaOrder::Newer;
        if (b[i] < a[i]) return OtaOrder::Older;
    }
    return OtaOrder::Same;
}

// カーネルの中の「version <版>, commit <コミット>」(baremetal/kernel.cpp の起動時のログの文字列) を探す。
// update_apply.go の reKernelVersion と同じ。最初に見つかったものを返す。maxStart を渡すと、そこより前から始まるものだけを見る
// (少しずつ読むとき、読んだ範囲の終わりで切れた文字列を、短いコミットとして受け取らないように)
inline bool otaKernelVersion(const uint8_t* kernel, size_t n, char version[65], char commit[41], size_t maxStart = (size_t)-1) {
    static const char kHead[] = "version ", kMid[] = ", commit ";
    auto isVer = [](char c) { return ota_detail::isAlnum(c) || c == '_' || c == '.' || c == '+' || c == '-'; };
    auto isCommit = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); };
    for (size_t i = 0; i + 8 < n && i < maxStart; i++) {
        if (kernel[i] != 'v' || memcmp(kernel + i, kHead, 8) != 0) continue;
        size_t p = i + 8, vn = 0;
        while (p + vn < n && vn < 64 && isVer((char)kernel[p + vn])) vn++;
        if (vn == 0 || n - (p + vn) < 9 || memcmp(kernel + p + vn, kMid, 9) != 0) continue;
        size_t q = p + vn + 9, cn = 0;
        while (q + cn < n && cn < 40 && isCommit((char)kernel[q + cn])) cn++;
        if (cn < 3) continue;
        memcpy(version, kernel + p, vn);
        version[vn] = 0;
        memcpy(commit, kernel + q, cn);
        commit[cn] = 0;
        return true;
    }
    return false;
}

} // namespace platform
