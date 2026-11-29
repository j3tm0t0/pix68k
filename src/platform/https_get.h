// HTTPS (TLS 1.2、BearSSL) で GET する。Pi だけで更新する機能 (#438) が使う。
// TCP は呼ぶ側の関数 (HttpsTransport) で読み書きするので、ホスト (POSIX のソケット) でもベアメタル (Circle の CSocket) でも
// 同じコードが動く。証明書は platform/ota_trust_anchors.h のルート証明書だけで確かめ、時刻は呼ぶ側が渡す。
// HTTP/1.1 で、1 回の接続で 1 つの要求だけ (Connection: close)。転送は追わない (追うのは platform/ota_fetch.h)。
// 例外、RTTI、STL、malloc は使わない。
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "platform/ota_release.h"

namespace platform {

struct HttpsTransport {
    void* ctx;
    bool (*connect)(void* ctx, const char* host, unsigned port); // 名前を引いて TCP でつなぐ
    int (*send)(void* ctx, const uint8_t* data, size_t n);       // 送れたバイト数 (1 以上)。失敗は負
    int (*recv)(void* ctx, uint8_t* data, size_t n);             // 届いたバイト数 (1 以上)。切れた、時間切れは 0 以下
    void (*close)(void* ctx);
    uint64_t (*micros)(void* ctx); // 時間を測るだけ (なくてもよい)
};

// 中身を受け取る関数。false を返すとやめる
using HttpsSink = bool (*)(void* ctx, const uint8_t* data, size_t n);

struct HttpsTiming {
    uint32_t connectMs = 0;   // 名前を引いて TCP でつなぐまで
    uint32_t handshakeMs = 0; // TLS の鍵の交換と証明書の確認 (応答の最初の 1 バイトが届くまで)
    uint32_t bodyMs = 0;
    uint64_t bodyBytes = 0;
};

// TLS の状態と読み書きのバッファ (約 56KB)。スタックに置かず、1 つ確保して使い回す。
// 確保したら、初めて使う前に httpsStateInit() を呼ぶ。乱数の種を入れるのはこのときだけで、あとの接続は、ここに持つ
// 乱数の列の続きを使う (接続のたびに同じ種から始めると、同じ乱数で鍵の交換をくり返すことになる)
struct HttpsState;
size_t httpsStateSize();
void httpsStateInit(void* state, const uint8_t* entropy, size_t entropySize); // entropy は 32 バイト以上

struct HttpsRequest {
    const char* userAgent; // GitHub は User-Agent のない要求を断ることがある
    uint64_t unixTime;     // 証明書の期限を確かめる時刻 (1970 年からの秒)。0 (分からない) なら、つながない
    bool ignoreValidity;   // 試験用。true なら unixTime を見ず、期限を確かめない (署名と名前は確かめる)
    uint64_t maxBody;      // 中身がこれを超えたら断る
    bool needLength;       // true なら、長さ (Content-Length) のない応答を、中身を受け取る前に断る
};

// url を GET する。応答の先頭を r に入れ、状態が 200 のときだけ中身を sink に渡す。
// 成功 (応答を最後まで読めた) なら nullptr、失敗なら理由 (英語の短い文。state の中か定数を指す)
const char* httpsGet(void* state, const HttpsTransport& io, const HttpsRequest& req, const OtaUrl& url, OtaResponse& r,
                     HttpsSink sink, void* sinkCtx, HttpsTiming* timing);

} // namespace platform
