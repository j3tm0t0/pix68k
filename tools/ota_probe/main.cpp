// Pi だけで更新する機能 (#438) のコードを PC で動かす: ベアメタル版と同じコード (src/platform/ota_fetch.cpp、https_get.cpp、
// BearSSL) で、GitHub の Releases から最新の版のカーネルを取り、かかった時間を出す。TCP だけ POSIX のソケットを使う。
//   使い方: ota_probe [--repo j3tm0t0/pix68k] [--tag v0.2.5] [--kernel kernel8.img] [--out ファイル] [--time 秒 | --no-time]
//           [--latest-only]
//   --time は証明書の期限を確かめる時刻 (1970 年からの秒)。期限切れのときの動きを見るのに使う。--no-time は期限を確かめない
// 作り方は CMakeLists.txt の PIX68K_BEARSSL_DIR を参照
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "platform/ota_fetch.h"

using namespace platform;

namespace {
int g_fd = -1;

bool tcpConnect(void*, const char* host, unsigned port) {
    char service[8];
    snprintf(service, sizeof service, "%u", port);
    addrinfo hints = {}, *list = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_INET; // ベアメタル版 (Circle) は IPv4 だけ
    if (getaddrinfo(host, service, &hints, &list) != 0) return false;
    for (addrinfo* a = list; a != nullptr && g_fd < 0; a = a->ai_next) {
        const int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        timeval tv = {30, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        // 小さい送信をまとめて待たない (BearSSL は鍵の交換で小さい送信を続けて出す。待つと 1 回の接続が 40ms ほど延びる)
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) g_fd = fd;
        else close(fd);
    }
    freeaddrinfo(list);
    return g_fd >= 0;
}
int tcpSend(void*, const uint8_t* p, size_t n) { return (int)send(g_fd, p, n, 0); }
int tcpRecv(void*, uint8_t* p, size_t n) { return (int)recv(g_fd, p, n, 0); }
void tcpClose(void*) {
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
}
uint64_t micros(void*) {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}
void progress(void*, const char* stage, uint64_t done, uint64_t total) {
    static uint64_t last;
    if (strcmp(stage, "zip") != 0 || done == total || done - last >= (1u << 20) || done < last) {
        fprintf(stderr, "  %s %llu/%llu\n", stage, (unsigned long long)done, (unsigned long long)total);
        last = done;
    }
}
} // namespace

int main(int argc, char** argv) {
    const char *repo = nullptr, *tag = nullptr, *kernelName = "kernel8.img", *out = nullptr;
    uint64_t when = (uint64_t)time(nullptr);
    bool latestOnly = false, noTime = false;
    for (int i = 1; i < argc; i++) {
        const bool more = i + 1 < argc;
        if (strcmp(argv[i], "--repo") == 0 && more) repo = argv[++i];
        else if (strcmp(argv[i], "--tag") == 0 && more) tag = argv[++i];
        else if (strcmp(argv[i], "--kernel") == 0 && more) kernelName = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && more) out = argv[++i];
        else if (strcmp(argv[i], "--time") == 0 && more) when = strtoull(argv[++i], nullptr, 10);
        else if (strcmp(argv[i], "--no-time") == 0) noTime = true;
        else if (strcmp(argv[i], "--latest-only") == 0) latestOnly = true;
        else {
            fprintf(stderr, "usage: %s [--repo owner/name] [--tag v0.2.5] [--kernel kernel8.img] [--out file] [--time secs | --no-time] [--latest-only]\n", argv[0]);
            return 2;
        }
    }
    uint8_t seed[32];
    FILE* f = fopen("/dev/urandom", "rb");
    if (f == nullptr || fread(seed, 1, sizeof seed, f) != sizeof seed) {
        fprintf(stderr, "cannot read /dev/urandom\n");
        return 1;
    }
    fclose(f);
    const HttpsTransport io = {nullptr, tcpConnect, tcpSend, tcpRecv, tcpClose, micros};
    // --repo: GitHub の別のリポジトリの Releases を見る (試験用)
    OtaSource source = otaGithubSource();
    char latestUrl[200], tagPrefix[200], downloadPrefix[200];
    if (repo != nullptr) {
        snprintf(latestUrl, sizeof latestUrl, "https://github.com/%s/releases/latest", repo);
        snprintf(tagPrefix, sizeof tagPrefix, "https://github.com/%s/releases/tag/", repo);
        snprintf(downloadPrefix, sizeof downloadPrefix, "https://github.com/%s/releases/download/", repo);
        source.latestUrl = latestUrl;
        source.tagUrlPrefix = tagPrefix;
        source.downloadPrefix = downloadPrefix;
    }
    const OtaFetchConfig config = {&source, "pix68k-ota-probe", when, noTime, seed, sizeof seed, malloc, free, progress, nullptr};
    OtaFetcher fetcher(io, config);
    printf("TLS state: %zu bytes\n", httpsStateSize());
    char latest[OTA_TAG_MAX];
    const uint64_t t0 = micros(nullptr);
    if (tag == nullptr) {
        if (const char* e = fetcher.latest(latest)) {
            fprintf(stderr, "latest: %s\n", e);
            return 1;
        }
        tag = latest;
        printf("latest: %s (%u ms: connect %u, handshake %u)\n", tag, (unsigned)((micros(nullptr) - t0) / 1000),
               fetcher.stats.connectMs, fetcher.stats.handshakeMs);
    }
    if (latestOnly) return 0;
    OtaKernel k;
    if (const char* e = fetcher.kernel(tag, kernelName, k)) {
        fprintf(stderr, "kernel: %s\n", e);
        return 1;
    }
    const OtaStats& s = fetcher.stats;
    printf("%s %s: %zu bytes, sha256 %s, commit %s\n", tag, kernelName, k.size, k.sha256, k.commit);
    printf("zip sha256 %s\n", k.zipSha256);
    printf("total %u ms: %u connections, connect %u ms, handshake %u ms (max %u), body %u ms (%llu bytes), unpack+hash %u ms\n",
           (unsigned)((micros(nullptr) - t0) / 1000), s.connections, s.connectMs, s.handshakeMs, s.maxHandshakeMs, s.bodyMs,
           (unsigned long long)s.bodyBytes, s.unpackMs);
    printf("server time %llu, local %llu\n", (unsigned long long)s.serverTime, (unsigned long long)time(nullptr));
    if (out != nullptr) {
        FILE* o = fopen(out, "wb");
        if (o == nullptr || fwrite(k.data, 1, k.size, o) != k.size || fclose(o) != 0) {
            fprintf(stderr, "cannot write %s\n", out);
            return 1;
        }
    }
    free(k.data);
    return 0;
}
