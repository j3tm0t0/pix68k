// Pi だけで更新する機能 (#438): 配っている場所 (OtaSource。今は GitHub の Releases) から、最新の版の名前と、その版のカーネルを取る。
// pix68kcli update (tools/pix68kcli/update.go) と同じ確かめ方をする: SHA256SUMS の値と zip の SHA-256 を比べ、zip の中の
// カーネルを取り出し、カーネルの中の版の文字列が版の名前と同じかを見る。書き込みと config.txt の切り替えはしない (呼ぶ側)。
// GitHub では api.github.com は使わない (回数の制限が 1 時間に 60 回で、応答が JSON)。かわりに github.com/<repo>/releases/latest の
// 転送先から版の名前を読む。
// 例外、RTTI、STL は使わない。大きいバッファ (zip とカーネル) は呼ぶ側の alloc / free で確保する。
#pragma once

#include "platform/https_get.h"

namespace platform {

constexpr uint64_t OTA_MAX_ZIP = 64u << 20;    // update.go の maxZip
constexpr uint64_t OTA_MAX_KERNEL = 16u << 20; // update.go の maxKernel
constexpr uint64_t OTA_MAX_SUMS = 64u << 10;

struct OtaFetchConfig {
    const OtaSource* source; // 取りに行く先 (otaGithubSource() など)
    const char* userAgent;  // "pix68k/v0.3.0" など
    uint64_t unixTime;      // 証明書の期限を確かめる時刻。0 (分からない) なら、つながずに失敗する
    bool ignoreValidity;    // 試験用。true なら期限を確かめない
    const uint8_t* entropy; // 乱数の種 (32 バイト以上)
    size_t entropySize;
    void* (*alloc)(size_t);
    void (*free)(void*);
    // 進み具合 (なくてもよい)。stage は "latest"、"sums"、"zip"、"unpack"。total は分からなければ 0
    void (*progress)(void* ctx, const char* stage, uint64_t done, uint64_t total);
    void* progressCtx;
};

struct OtaStats {
    unsigned connections = 0;
    uint32_t connectMs = 0, handshakeMs = 0, maxHandshakeMs = 0, bodyMs = 0, hashMs = 0, unpackMs = 0;
    uint64_t bodyBytes = 0;
    uint64_t serverTime = 0; // 最後の応答の Date (1970 年からの秒)。読めなければ 0
};

struct OtaKernel {
    uint8_t* data = nullptr; // alloc で確保したもの。呼んだ側が free する
    size_t size = 0;
    char sha256[65] = {};
    char zipSha256[65] = {};
    char commit[41] = {};
};

struct OtaFetcher {
    OtaFetcher(const HttpsTransport& io, const OtaFetchConfig& config) : io(io), config(config) {}
    ~OtaFetcher() {
        if (state != nullptr) config.free(state);
    }
    // 最新の正式な版の名前を tag に入れる。成功なら nullptr、失敗なら理由
    const char* latest(char tag[OTA_TAG_MAX]);
    // 版 tag の zip を取り、確かめて、name (kernel8.img など) を取り出す
    const char* kernel(const char* tag, const char* name, OtaKernel& out);

    const HttpsTransport& io;
    const OtaFetchConfig& config;
    OtaStats stats;
    char error[160] = {};

private:
    const char* get(const char* url, unsigned redirects, uint64_t maxBody, bool needLength, OtaResponse& r, HttpsSink sink,
                    void* sinkCtx);
    void count(const HttpsTiming& t, const OtaResponse& r);
    const char* fail(const char* a, const char* b = "", const char* c = "");
    bool prepare();
    void* state = nullptr;
};

} // namespace platform
