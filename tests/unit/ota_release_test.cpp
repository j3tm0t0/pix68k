// platform/ota_release.h (Pi だけで更新する機能 #438 の、URL、HTTP の応答の先頭、SHA256SUMS、版の名前) のテスト
#include "platform/ota_release.h"
#include "test_check.h"

#include <string>

using namespace platform;

namespace {
bool parse(const std::string& head, OtaResponse& r) { return otaParseResponse(head.data(), head.size(), r); }
OtaOrder order(const char* from, const char* to) { return otaCompareVersions(from, to); }
} // namespace

int main() {
    // 版の名前
    CHECK_EQ(otaValidTag("v0.2.5"), true);
    CHECK_EQ(otaValidTag("v0.3.0-beta.1"), true);
    CHECK_EQ(otaValidTag("0.2.5"), false);
    CHECK_EQ(otaValidTag("v"), false);
    CHECK_EQ(otaValidTag("vx"), false);
    CHECK_EQ(otaValidTag("v0.2.5/../x"), false);
    CHECK_EQ(otaValidTag("v0.2.5 "), false);
    CHECK_EQ(otaValidTag("v0123456789012345678901234567890123456789"), false);

    // URL
    OtaUrl u;
    CHECK_EQ(otaParseUrl("https://GitHub.com/j3tm0t0/pix68k/releases/latest", u), true);
    CHECK_EQ(strcmp(u.host, "github.com"), 0);
    CHECK_EQ(strcmp(u.path, "/j3tm0t0/pix68k/releases/latest"), 0);
    CHECK_EQ(otaParseUrl("http://github.com/x", u), false);       // https だけ
    CHECK_EQ(otaParseUrl("https://github.com", u), false);        // パスがない
    CHECK_EQ(otaParseUrl("https://github.com:8443/x", u), false); // ポート
    CHECK_EQ(otaParseUrl("https://user" "@github.com/x", u), false);
    CHECK_EQ(otaParseUrl("https://github.com/x y", u), false);
    CHECK_EQ(otaParseUrl("https://github.com/x\r\nHost: evil", u), false);
    CHECK_EQ(otaParseUrl(("https://github.com/" + std::string(OTA_PATH_MAX, 'a')).c_str(), u), false);
    const OtaSource& gh = otaGithubSource();
    CHECK_EQ(otaHostAllowed(gh, "github.com"), true);
    CHECK_EQ(otaHostAllowed(gh, "release-assets.githubusercontent.com"), true);
    CHECK_EQ(otaHostAllowed(gh, "objects.githubusercontent.com"), true);
    CHECK_EQ(otaHostAllowed(gh, "githubusercontent.com"), false);
    CHECK_EQ(otaHostAllowed(gh, "evilgithubusercontent.com"), false);
    CHECK_EQ(otaHostAllowed(gh, "github.com.example.org"), false);
    CHECK_EQ(otaHostAllowed(gh, "api.github.com"), false); // 使わない
    // 配る場所を替えたとき (表を足すだけ)
    static const char* const kCdnHosts[] = {"dl.example.org", nullptr};
    const OtaSource cdn = {"https://dl.example.org/pix68k/latest", "https://dl.example.org/pix68k/", "https://dl.example.org/pix68k/",
                           OtaSource::ZIP_ALL_MODELS, kCdnHosts};
    CHECK_EQ(otaHostAllowed(cdn, "dl.example.org"), true);
    CHECK_EQ(otaHostAllowed(cdn, "github.com"), false);
    CHECK_EQ(otaParseUrl(gh.latestUrl, u), true);

    // 応答の先頭
    OtaResponse r;
    CHECK_EQ(parse("HTTP/1.1 302 Found\r\nDate: Fri, 27 Nov 2026 04:51:59 GMT\r\nContent-Length: 0\r\n"
                   "location: https://github.com/j3tm0t0/pix68k/releases/tag/v0.2.5\r\nX-Other: a: b",
                   r),
             true);
    CHECK_EQ(r.status, 302);
    CHECK_EQ(r.hasLength, true);
    CHECK_EQ(r.length, 0);
    CHECK_EQ(r.chunked, false);
    CHECK_EQ(strcmp(r.location, "https://github.com/j3tm0t0/pix68k/releases/tag/v0.2.5"), 0);
    CHECK_EQ(otaParseHttpDate(r.date), 1795755119u);
    CHECK_EQ(parse("HTTP/1.1 200 OK\r\nContent-Length: 11169522\r\nTransfer-Encoding: chunked", r), true);
    CHECK_EQ(r.length, 11169522u);
    CHECK_EQ(r.chunked, true);
    CHECK_EQ(parse("HTTP/1.1 200 OK", r), true);
    CHECK_EQ(r.hasLength, false);
    CHECK_EQ(parse("HTTP/2 200", r), false);
    CHECK_EQ(parse("HTTP/1.1 2x0 OK", r), false);
    CHECK_EQ(parse("HTTP/1.1 200 OK\r\nContent-Length: 12a", r), false);
    CHECK_EQ(parse("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 2", r), false);
    CHECK_EQ(parse("HTTP/1.1 200 OK\r\nContent-Length: 9999999999999", r), false);
    CHECK_EQ(parse("HTTP/1.1 200 OK\r\nno colon here", r), false);
    CHECK_EQ(parse("HTTP/1.1 302 Found\r\nLocation: https://a/b\r\nLocation: https://c/d", r), false);
    CHECK_EQ(parse("HTTP/1.1 302 Found\r\nLocation: " + std::string(sizeof r.location, 'a'), r), false);
    // 日付
    CHECK_EQ(otaParseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT"), 0u);
    CHECK_EQ(otaParseHttpDate("Thu, 01 Jan 1970 00:00:01 GMT"), 1u);
    CHECK_EQ(otaParseHttpDate("Tue, 29 Feb 2000 12:00:00 GMT"), 951825600u);
    CHECK_EQ(otaParseHttpDate("Tue, 19 Jan 2038 03:14:08 GMT"), 2147483648u);
    CHECK_EQ(otaParseHttpDate("Fri, 27 Nov 2026 04:51:59 JST"), 0u);
    CHECK_EQ(otaParseHttpDate("Fri, 27 Xxx 2026 04:51:59 GMT"), 0u);
    CHECK_EQ(otaParseHttpDate(""), 0u);

    // 最新の版への転送先
    char tag[OTA_TAG_MAX];
    CHECK_EQ(otaTagFromLocation("https://github.com/j3tm0t0/pix68k/releases/tag/v0.2.5", gh.tagUrlPrefix, tag), true);
    CHECK_EQ(strcmp(tag, "v0.2.5"), 0);
    CHECK_EQ(otaTagFromLocation("https://github.com/j3tm0t0/pix68k/releases", gh.tagUrlPrefix, tag), false); // まだ版がない
    CHECK_EQ(otaTagFromLocation("https://github.com/j3tm0t0/pix68k-fork/releases/tag/v0.2.5", gh.tagUrlPrefix, tag), false);
    CHECK_EQ(otaTagFromLocation("https://example.org/j3tm0t0/pix68k/releases/tag/v0.2.5", gh.tagUrlPrefix, tag), false);
    CHECK_EQ(otaTagFromLocation("https://github.com/j3tm0t0/pix68k/releases/tag/v0.2.5?x=1", gh.tagUrlPrefix, tag), false);
    CHECK_EQ(otaTagFromLocation("https://github.com/j3tm0t0/pix68k/releases/tag/nightly-abc", gh.tagUrlPrefix, tag), false);
    CHECK_EQ(otaTagFromLocation("https://dl.example.org/pix68k/v0.3.0", cdn.tagUrlPrefix, tag), true);
    CHECK_EQ(strcmp(tag, "v0.3.0"), 0);

    // SHA256SUMS
    const std::string a(64, 'a'), b(64, 'b');
    const std::string sums = a + "  pix68k-v0.2.5.zip\n" + b + " *pix68kcli-linux-arm64\r\n";
    char sum[65];
    CHECK_EQ(otaSumFor(sums.data(), sums.size(), "pix68k-v0.2.5.zip", sum), true);
    CHECK_EQ(a == sum, true);
    CHECK_EQ(otaSumFor(sums.data(), sums.size(), "pix68kcli-linux-arm64", sum), true);
    CHECK_EQ(b == sum, true);
    CHECK_EQ(otaSumFor(sums.data(), sums.size(), "pix68k-v0.2.5", sum), false);
    CHECK_EQ(otaSumFor(sums.data(), sums.size(), "v0.2.5.zip", sum), false);
    const std::string twice = sums + b + "  pix68k-v0.2.5.zip\n";
    CHECK_EQ(otaSumFor(twice.data(), twice.size(), "pix68k-v0.2.5.zip", sum), false);
    const std::string shortSum = a.substr(1) + "  x\n", upper = std::string(64, 'A') + "  x\n";
    CHECK_EQ(otaSumFor(shortSum.data(), shortSum.size(), "x", sum), false);
    CHECK_EQ(otaSumFor(upper.data(), upper.size(), "x", sum), false);

    // 版の前後 (update_apply_test.go と同じ組)
    CHECK_EQ(order("v0.2.4", "v0.2.5") == OtaOrder::Newer, true);
    CHECK_EQ(order("v0.2.5", "v0.2.4") == OtaOrder::Older, true);
    CHECK_EQ(order("v0.2.5", "v0.2.5") == OtaOrder::Same, true);
    CHECK_EQ(order("v0.2.9", "v0.2.10") == OtaOrder::Newer, true);
    CHECK_EQ(order("v0.3.0-beta.2", "v0.3.0") == OtaOrder::Newer, true);
    CHECK_EQ(order("v0.3.0", "v0.3.0-beta.2") == OtaOrder::Older, true);
    CHECK_EQ(order("v0.3.0-beta.1", "v0.3.0-beta.2") == OtaOrder::Newer, true);
    CHECK_EQ(order("v0.2.5", "v0.3.0-beta.1") == OtaOrder::Newer, true);
    CHECK_EQ(order("v0.2.5-3-gabc1234", "v0.2.6") == OtaOrder::Unknown, true);
    CHECK_EQ(order("nightly-abc1234", "v0.2.6") == OtaOrder::Unknown, true);
    CHECK_EQ(order("v0.2", "v0.2.6") == OtaOrder::Unknown, true);
    CHECK_EQ(order("v0.2.5", "v0.2.6-rc.1") == OtaOrder::Unknown, true);
    CHECK_EQ(order("v0.2.5", "v0.2.1234567") == OtaOrder::Unknown, true);

    // カーネルの中の版
    const std::string k = std::string("\0\0xx version \0 version v0.2.5, commit 9b01f35f, built", 53) + std::string(100, '\0');
    char version[65], commit[41];
    CHECK_EQ(otaKernelVersion((const uint8_t*)k.data(), k.size(), version, commit), true);
    CHECK_EQ(strcmp(version, "v0.2.5"), 0);
    CHECK_EQ(strcmp(commit, "9b01f35f"), 0);
    const std::string none = "version v0.2.5, commit 9b"; // コミットが短い
    CHECK_EQ(otaKernelVersion((const uint8_t*)none.data(), none.size(), version, commit), false);
    const std::string atEnd = "xx version v0.2.5, commit 9b0";
    CHECK_EQ(otaKernelVersion((const uint8_t*)atEnd.data(), atEnd.size(), version, commit), true);
    // maxStart: それより前から始まるものだけを見る
    CHECK_EQ(otaKernelVersion((const uint8_t*)atEnd.data(), atEnd.size(), version, commit, 4), true);
    CHECK_EQ(otaKernelVersion((const uint8_t*)atEnd.data(), atEnd.size(), version, commit, 3), false);
    return finish();
}
