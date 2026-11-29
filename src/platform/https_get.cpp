// HTTPS (TLS 1.2、BearSSL) で GET する。説明は https_get.h
#include "platform/https_get.h"

#include <string.h>

#include "platform/ota_trust_anchors.h"

namespace platform {

struct HttpsState {
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    br_sslio_context ioc;
    const HttpsTransport* io;
    br_hmac_drbg_context drbg; // 接続をまたいで続く乱数の列 (httpsStateInit() が種を入れる)
    char head[16384]; // 応答の先頭 (GitHub の転送の応答は、転送先の URL と CSP で 5.7KB ほどある)
    unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
};

size_t httpsStateSize() { return sizeof(HttpsState); }

void httpsStateInit(void* state, const uint8_t* entropy, size_t entropySize) {
    HttpsState& s = *(HttpsState*)state;
    br_hmac_drbg_init(&s.drbg, &br_sha256_vtable, entropy, entropySize);
}

namespace {
int lowRead(void* ctx, unsigned char* buf, size_t len) {
    const HttpsTransport* io = (const HttpsTransport*)ctx;
    const int n = io->recv(io->ctx, buf, len > 0x4000 ? 0x4000 : len);
    return n > 0 ? n : -1;
}
int lowWrite(void* ctx, const unsigned char* buf, size_t len) {
    const HttpsTransport* io = (const HttpsTransport*)ctx;
    const int n = io->send(io->ctx, buf, len > 0x4000 ? 0x4000 : len);
    return n > 0 ? n : -1;
}
// 試験用 (HttpsRequest::ignoreValidity): 期限は確かめない (署名と名前は確かめる)
int anyTime(void*, uint32_t, uint32_t, uint32_t, uint32_t) { return 0; }

// 使う組み合わせだけを入れる (br_ssl_client_init_full() は、RSA の鍵交換、CBC、3DES、TLS 1.0 なども入れるので大きい)。
// GitHub の 2 つのホストは、どちらも TLS 1.2 の ECDHE と ChaCha20-Poly1305 / AES-128-GCM を受け付ける (2026-11-27 に確かめた)。
// BearSSL には ARM の AES の命令を使う実装がないので、ChaCha20-Poly1305 を先にする
void setup(HttpsState& s, const HttpsRequest& req) {
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256};
    br_ssl_client_zero(&s.cc);
    br_ssl_engine_set_versions(&s.cc.eng, BR_TLS12, BR_TLS12);
    br_x509_minimal_init(&s.xc, &br_sha256_vtable, kOtaTrustAnchors, OTA_TRUST_ANCHORS_NUM);
    br_ssl_engine_set_suites(&s.cc.eng, suites, sizeof suites / sizeof suites[0]);
    br_ssl_engine_set_default_rsavrfy(&s.cc.eng);
    br_ssl_engine_set_default_ecdsa(&s.cc.eng);
    br_x509_minimal_set_rsa(&s.xc, br_ssl_engine_get_rsavrfy(&s.cc.eng));
    br_x509_minimal_set_ecdsa(&s.xc, br_ssl_engine_get_ec(&s.cc.eng), br_ssl_engine_get_ecdsa(&s.cc.eng));
    // 証明書の署名は SHA-256 / 384 / 512 (ルートの中には SHA-384 で署名するものがある)。MD5 と SHA-1 は入れない
    static const struct {
        int id;
        const br_hash_class* hc;
    } hashes[] = {{br_sha256_ID, &br_sha256_vtable}, {br_sha384_ID, &br_sha384_vtable}, {br_sha512_ID, &br_sha512_vtable}};
    for (const auto& h : hashes) {
        br_ssl_engine_set_hash(&s.cc.eng, h.id, h.hc);
        br_x509_minimal_set_hash(&s.xc, h.id, h.hc);
    }
    br_ssl_engine_set_x509(&s.cc.eng, &s.xc.vtable);
    br_ssl_engine_set_prf_sha256(&s.cc.eng, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(&s.cc.eng, &br_tls12_sha384_prf);
    br_ssl_engine_set_default_aes_gcm(&s.cc.eng);
    br_ssl_engine_set_default_chapol(&s.cc.eng);
    br_ssl_engine_set_buffer(&s.cc.eng, s.iobuf, sizeof s.iobuf, 1);
    // この接続の乱数の種は、続きの乱数の列から取る (接続ごとに違う)
    unsigned char seed[32];
    br_hmac_drbg_generate(&s.drbg, seed, sizeof seed);
    br_ssl_engine_inject_entropy(&s.cc.eng, seed, sizeof seed);
    if (req.ignoreValidity) br_x509_minimal_set_time_callback(&s.xc, nullptr, anyTime);
    else br_x509_minimal_set_time(&s.xc, (uint32_t)(req.unixTime / 86400) + 719528, (uint32_t)(req.unixTime % 86400));
}

const char* tlsError(HttpsState& s, const char* fallback) {
    const int e = br_ssl_engine_last_error(&s.cc.eng);
    switch (e) {
    case BR_ERR_OK:
    case BR_ERR_IO: return fallback;
    case BR_ERR_X509_EXPIRED: return "TLS: certificate expired or not yet valid (check the clock)";
    case BR_ERR_X509_TIME_UNKNOWN: return "TLS: time unknown";
    case BR_ERR_X509_NOT_TRUSTED: return "TLS: certificate not signed by a known root";
    case BR_ERR_X509_BAD_SERVER_NAME: return "TLS: certificate is for another name";
    case BR_ERR_BAD_SIGNATURE:
    case BR_ERR_X509_BAD_SIGNATURE: return "TLS: bad signature";
    case BR_ERR_UNSUPPORTED_VERSION:
    case BR_ERR_BAD_VERSION: return "TLS: server does not accept TLS 1.2";
    case BR_ERR_NO_RANDOM: return "TLS: no random seed";
    }
    // そのほかは番号を付けて返す (番号の意味は bearssl_ssl.h、bearssl_x509.h)
    static const char kHead[] = "TLS: error ";
    memcpy(s.head, kHead, sizeof kHead);
    char* p = s.head + sizeof kHead - 1;
    unsigned v = (unsigned)e, div = 10000;
    bool put = false;
    for (; div > 0; div /= 10) {
        const unsigned d = v / div % 10;
        if (d != 0 || put || div == 1) *p++ = (char)('0' + d), put = true;
    }
    *p = 0;
    return s.head;
}

uint64_t now(const HttpsTransport& io) { return io.micros != nullptr ? io.micros(io.ctx) : 0; }

const char* run(HttpsState& s, const HttpsTransport& io, const HttpsRequest& req, const OtaUrl& url, OtaResponse& r,
                HttpsSink sink, void* sinkCtx, HttpsTiming* timing, uint64_t t1) {
    setup(s, req);
    if (!br_ssl_client_reset(&s.cc, url.host, 0)) return tlsError(s, "TLS: cannot start");
    br_sslio_init(&s.ioc, &s.cc.eng, lowRead, (void*)&io, lowWrite, (void*)&io);
    static const char* const parts[] = {"GET ", nullptr, " HTTP/1.1\r\nHost: ", nullptr, "\r\nUser-Agent: ", nullptr,
                                        "\r\nAccept: */*\r\nConnection: close\r\n\r\n"};
    const char* const values[] = {nullptr, url.path, nullptr, url.host, nullptr, req.userAgent, nullptr};
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        const char* p = parts[i] != nullptr ? parts[i] : values[i];
        if (br_sslio_write_all(&s.ioc, p, strlen(p)) < 0) return tlsError(s, "connection lost during TLS handshake");
    }
    if (br_sslio_flush(&s.ioc) < 0) return tlsError(s, "connection lost during TLS handshake");
    // 応答の先頭を空行まで読む。読みすぎた分は中身の始め
    size_t fill = 0, headEnd = 0;
    uint64_t t2 = 0;
    while (headEnd == 0) {
        if (fill == sizeof s.head) return "response header too long";
        const int n = br_sslio_read(&s.ioc, s.head + fill, sizeof s.head - fill);
        if (n <= 0) return tlsError(s, fill == 0 ? "connection lost during TLS handshake" : "connection lost in response header");
        if (fill == 0) t2 = now(io);
        const size_t from = fill < 3 ? 0 : fill - 3;
        fill += (size_t)n;
        for (size_t i = from; i + 4 <= fill; i++)
            if (memcmp(s.head + i, "\r\n\r\n", 4) == 0) {
                headEnd = i + 4;
                break;
            }
    }
    if (timing != nullptr) timing->handshakeMs = (uint32_t)((t2 - t1) / 1000);
    if (!otaParseResponse(s.head, headEnd - 4, r)) return "cannot read response header";
    if (r.status != 200) return nullptr; // 中身は読まない (転送の応答の中身は要らない)
    if (r.chunked) return "chunked response not supported";
    if (r.hasLength && r.length > req.maxBody) return "response too large";
    if (!r.hasLength && req.needLength) return "response has no length";
    uint64_t done = 0;
    size_t n = fill - headEnd;
    const unsigned char* p = (const unsigned char*)s.head + headEnd;
    for (;;) {
        if (n > 0) {
            done += n;
            if (done > req.maxBody || (r.hasLength && done > r.length)) return "response too large";
            if (!sink(sinkCtx, p, n)) return "cannot store response";
        }
        if (r.hasLength && done == r.length) break;
        const int got = br_sslio_read(&s.ioc, s.head, sizeof s.head);
        if (got <= 0) {
            // 長さの分からない応答は、TLS の終わりの合図 (close_notify) で切れたときだけ、最後まで届いたとみなす
            if (!r.hasLength && br_ssl_engine_current_state(&s.cc.eng) == BR_SSL_CLOSED &&
                br_ssl_engine_last_error(&s.cc.eng) == BR_ERR_OK)
                break;
            return tlsError(s, "connection lost in response body");
        }
        p = (const unsigned char*)s.head;
        n = (size_t)got;
    }
    if (timing != nullptr) {
        timing->bodyMs = (uint32_t)((now(io) - t2) / 1000);
        timing->bodyBytes = done;
    }
    return nullptr;
}
} // namespace

const char* httpsGet(void* state, const HttpsTransport& io, const HttpsRequest& req, const OtaUrl& url, OtaResponse& r,
                     HttpsSink sink, void* sinkCtx, HttpsTiming* timing) {
    HttpsState& s = *(HttpsState*)state;
    r = OtaResponse();
    if (timing != nullptr) *timing = HttpsTiming();
    // 時刻が分からないまま期限を確かめずにつなぐことはしない (期限の切れた証明書を通さないため)
    if (req.unixTime == 0 && !req.ignoreValidity) return "cannot get the time (needed to check certificates)";
    const uint64_t t0 = now(io);
    if (!io.connect(io.ctx, url.host, 443)) return "cannot connect";
    const uint64_t t1 = now(io);
    if (timing != nullptr) timing->connectMs = (uint32_t)((t1 - t0) / 1000);
    const char* error = run(s, io, req, url, r, sink, sinkCtx, timing, t1);
    io.close(io.ctx);
    return error;
}

} // namespace platform
