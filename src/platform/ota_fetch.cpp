// Pi だけで更新する機能 (#438)。説明は ota_fetch.h
#include "platform/ota_fetch.h"

#include "platform/sha256.h"
#include "platform/zip_entry.h"

namespace platform {

namespace {
struct Buffer {
    Buffer(const OtaFetchConfig* config, const OtaResponse* response, uint64_t max, const char* stage)
        : config(config), response(response), max(max), stage(stage) {}
    const OtaFetchConfig* config;
    const OtaResponse* response; // 長さを見て確保する
    uint64_t max;
    const char* stage;
    uint8_t* data = nullptr;
    size_t size = 0, capacity = 0;
    bool noMemory = false; // 置き場を確保できなかった
    Sha256 hash;
    ~Buffer() {
        if (data != nullptr) config->free(data);
    }
    static bool sink(void* ctx, const uint8_t* p, size_t n) {
        Buffer& b = *(Buffer*)ctx;
        if (b.data == nullptr) {
            // 長さの分からない応答は、上限まで確保する (SHA256SUMS のような小さいものだけ)
            b.capacity = (size_t)(b.response->hasLength ? b.response->length : b.max);
            if (b.capacity > b.max) return false;
            b.data = (uint8_t*)b.config->alloc(b.capacity > 0 ? b.capacity : 1);
            if (b.data == nullptr) {
                b.noMemory = true;
                return false;
            }
        }
        if (n > b.capacity - b.size) return false;
        memcpy(b.data + b.size, p, n);
        b.hash.update(p, n);
        b.size += n;
        if (b.config->progress != nullptr) b.config->progress(b.config->progressCtx, b.stage, b.size, b.response->hasLength ? b.response->length : 0);
        return true;
    }
};
bool noBody(void*, const uint8_t*, size_t) { return true; }

void append(char* out, size_t size, const char* s) {
    const size_t have = strlen(out), n = strlen(s);
    const size_t k = n < size - 1 - have ? n : size - 1 - have;
    memcpy(out + have, s, k);
    out[have + k] = 0;
}
} // namespace

const char* OtaFetcher::fail(const char* a, const char* b, const char* c) {
    error[0] = 0;
    append(error, sizeof error, a);
    append(error, sizeof error, b);
    append(error, sizeof error, c);
    return error;
}

// TLS の状態を確保する (初めの 1 回だけ。乱数の種もここで入れる)
bool OtaFetcher::prepare() {
    if (state != nullptr) return true;
    state = config.alloc(httpsStateSize());
    if (state == nullptr) return false;
    httpsStateInit(state, config.entropy, config.entropySize);
    return true;
}

// url を GET する。転送は redirects 回まで追う (https で、決めたホストだけ)。200 でなければ失敗
void OtaFetcher::count(const HttpsTiming& t, const OtaResponse& r) {
    stats.connections++;
    stats.connectMs += t.connectMs;
    stats.handshakeMs += t.handshakeMs;
    if (t.handshakeMs > stats.maxHandshakeMs) stats.maxHandshakeMs = t.handshakeMs;
    stats.bodyMs += t.bodyMs;
    stats.bodyBytes += t.bodyBytes;
    if (const uint64_t date = otaParseHttpDate(r.date)) stats.serverTime = date;
}

const char* OtaFetcher::get(const char* url, unsigned redirects, uint64_t maxBody, bool needLength, OtaResponse& r, HttpsSink sink,
                            void* sinkCtx) {
    if (!prepare()) return fail("out of memory");
    const HttpsRequest req{config.userAgent, config.unixTime, config.ignoreValidity, maxBody, needLength};
    OtaUrl u;
    for (unsigned hop = 0;; hop++) {
        if (!otaParseUrl(url, u)) return fail("bad URL or not https");
        if (!otaHostAllowed(*config.source, u.host)) return fail("unexpected host: ", u.host);
        HttpsTiming t;
        const char* e = httpsGet(state, io, req, u, r, sink, sinkCtx, &t);
        count(t, r);
        if (e != nullptr) return fail(u.host, ": ", e);
        if (r.status == 200) return nullptr;
        const bool moved = r.status == 301 || r.status == 302 || r.status == 303 || r.status == 307 || r.status == 308;
        if (!moved || r.location[0] == 0 || hop >= redirects) {
            char code[4] = {(char)('0' + r.status / 100), (char)('0' + r.status / 10 % 10), (char)('0' + r.status % 10), 0};
            // 403 と 429 は GitHub の回数の制限のことが多い
            return fail(u.host, ": HTTP ", r.status == 403 || r.status == 429 ? "403/429 (rate limit?)" : code);
        }
        url = r.location; // r は次の httpsGet() が書き換えるが、その前に otaParseUrl() が u に写す
    }
}

const char* OtaFetcher::latest(char tag[OTA_TAG_MAX]) {
    if (config.progress != nullptr) config.progress(config.progressCtx, "latest", 0, 0);
    // 転送は追わない: 転送先の URL に版の名前がある
    if (!prepare()) return fail("out of memory");
    const HttpsRequest req{config.userAgent, config.unixTime, config.ignoreValidity, 0, false};
    OtaUrl u;
    if (!otaParseUrl(config.source->latestUrl, u) || !otaHostAllowed(*config.source, u.host)) return fail("bad URL");
    OtaResponse* r = (OtaResponse*)config.alloc(sizeof(OtaResponse));
    if (r == nullptr) return fail("out of memory");
    *r = OtaResponse(); // 確保しただけの場所は中身が決まっていない
    const char* e = nullptr;
    HttpsTiming t;
    if (const char* he = httpsGet(state, io, req, u, *r, noBody, nullptr, &t)) e = fail(u.host, ": ", he);
    else if (r->status != 302 && r->status != 301) e = fail(u.host, ": unexpected reply (no release yet?)");
    else if (!otaTagFromLocation(r->location, config.source->tagUrlPrefix, tag)) e = fail("cannot read the version from the redirect");
    count(t, *r);
    config.free(r);
    return e;
}

const char* OtaFetcher::kernel(const char* tag, const char* name, OtaKernel& out) {
    if (!otaValidTag(tag)) return fail("bad version name");
    if (config.source->unit != OtaSource::ZIP_ALL_MODELS) return fail("unknown file layout");
    char base[200] = "", url[280], zipName[OTA_TAG_MAX + 16] = "pix68k-";
    if (strlen(config.source->downloadPrefix) + strlen(tag) >= sizeof base) return fail("bad URL");
    append(base, sizeof base, config.source->downloadPrefix);
    append(base, sizeof base, tag);
    append(zipName, sizeof zipName, tag);
    append(zipName, sizeof zipName, ".zip");
    OtaResponse* r = (OtaResponse*)config.alloc(sizeof(OtaResponse));
    if (r == nullptr) return fail("out of memory");
    *r = OtaResponse(); // 確保しただけの場所は中身が決まっていない (URL が正しくなくて、つながずに終わるときも読む)
    struct Free {
        const OtaFetchConfig& c;
        void* p;
        ~Free() { c.free(p); }
    } freeR{config, r};

    // 1. SHA256SUMS
    char want[65];
    {
        Buffer sums(&config, r, OTA_MAX_SUMS, "sums");
        url[0] = 0;
        append(url, sizeof url, base);
        append(url, sizeof url, "/SHA256SUMS");
        if (const char* e = get(url, 5, OTA_MAX_SUMS, false, *r, Buffer::sink, &sums)) return sums.noMemory ? fail("out of memory") : e;
        if (!otaSumFor((const char*)sums.data, sums.size, zipName, want)) return fail("SHA256SUMS has no (or a bad) line for ", zipName);
    }
    // 2. zip。長さの分かる応答だけ (確保する大きさを決めるため。長さがなければ、受け取る前に断る)
    Buffer zip(&config, r, OTA_MAX_ZIP, "zip");
    url[0] = 0;
    append(url, sizeof url, base);
    append(url, sizeof url, "/");
    append(url, sizeof url, zipName);
    if (const char* e = get(url, 5, OTA_MAX_ZIP, true, *r, Buffer::sink, &zip)) return zip.noMemory ? fail("out of memory") : e;
    if (!r->hasLength || zip.size != r->length) return fail(zipName, ": incomplete download");
    zip.hash.finishHex(out.zipSha256);
    if (strcmp(out.zipSha256, want) != 0) return fail(zipName, ": SHA-256 differs from SHA256SUMS");
    // 3. カーネルを取り出す (SHA-256 が合ってから zip の中を読む)
    if (config.progress != nullptr) config.progress(config.progressCtx, "unpack", 0, 0);
    const uint64_t t0 = io.micros != nullptr ? io.micros(io.ctx) : 0;
    ZipEntry entry;
    if (const char* e = findZipEntry(zip.data, zip.size, name, entry)) return fail(name, ": ", e);
    if (entry.size == 0 || entry.size > OTA_MAX_KERNEL) return fail(name, ": bad size");
    uint8_t* k = (uint8_t*)config.alloc(entry.size);
    if (k == nullptr) return fail("out of memory");
    if (const char* e = extractZipEntry(zip.data, entry, k)) {
        config.free(k);
        return fail(name, ": ", e);
    }
    Sha256 hash;
    hash.update(k, entry.size);
    hash.finishHex(out.sha256);
    // 4. カーネルの中の版が、版の名前と同じか (update_apply.go と同じ)
    char version[65];
    if (!otaKernelVersion(k, entry.size, version, out.commit) || strcmp(version, tag) != 0) {
        config.free(k);
        return fail(name, ": the version inside is not ", tag);
    }
    if (io.micros != nullptr) stats.unpackMs += (uint32_t)((io.micros(io.ctx) - t0) / 1000);
    out.data = k;
    out.size = entry.size;
    return nullptr;
}

} // namespace platform
