// Pi だけで更新する機能 (#438)。説明は ota_net.h
#include "ota_net.h"

#include <circle/bcmrandom.h>
#include <circle/net/dnsclient.h>
#include <circle/net/in.h>
#include <circle/net/ipaddress.h>
#include <circle/net/ntpclient.h>
#include <circle/net/socket.h>
#include <circle/new.h>
#include <circle/sched/scheduler.h>
#include <circle/timer.h>
#include <circle/util.h>
#include <fatfs/ff.h>

#include "build_info.h" // tools/build_baremetal.sh が作る
#include "platform/ota_fetch.h"
#include "platform/sha256.h"
#include "platform/zip_entry.h"

namespace {
// Circle の CSocket::Receive() は届いた 1 つの区切り (セグメント) を渡し、渡す場所が短いと残りを捨てる (host_net.cpp の
// CSerialTask の説明を参照)。BearSSL は 5 バイトだけ読むことがあるので、いったん FRAME_BUFFER_SIZE のバッファに受ける
struct Transport {
    CNetSubSystem* net;
    CSocket* socket = nullptr;
    u8 buf[FRAME_BUFFER_SIZE];
    unsigned fill = 0, pos = 0;
    u64 deadline = 0; // これを過ぎたら、つなぐのも受け取るのもやめる (CTimer::GetClockTicks64())
    const OtaEnv* env = nullptr;
    bool timedOut = false; // 締め切りで打ち切った (OtaCheck() が理由を timed out に替える)
    bool Late() {
        if (CTimer::GetClockTicks64() < deadline) return false;
        timedOut = true;
        return true;
    }
    void KeepAlive() const {
        if (env != nullptr && env->keepAlive != nullptr) env->keepAlive(env->ctx);
    }
    // 引いた名前を覚えておく (Circle の CDNSClient は答えを 1 秒待ってから読むので、同じホストに 2 回聞かない)
    struct {
        char host[platform::OTA_HOST_MAX];
        CIPAddress ip;
    } known[6];
    unsigned knownCount = 0;

    bool Resolve(const char* host, CIPAddress& ip) {
        for (unsigned i = 0; i < knownCount; i++)
            if (strcmp(known[i].host, host) == 0) {
                ip.Set(known[i].ip);
                return true;
            }
        KeepAlive();
        CDNSClient dns(net);
        if (!dns.Resolve(host, &ip)) return false;
        if (knownCount < sizeof known / sizeof known[0] && strlen(host) < sizeof known[0].host) {
            strcpy(known[knownCount].host, host);
            known[knownCount++].ip.Set(ip);
        }
        return true;
    }
    static bool Connect(void* ctx, const char* host, unsigned port) {
        Transport& t = *(Transport*)ctx;
        CIPAddress ip;
        if (t.Late() || !t.Resolve(host, ip) || t.Late()) return false;
        t.socket = new CSocket(t.net, IPPROTO_TCP);
        if (t.socket == nullptr) return false;
        t.fill = t.pos = 0;
        t.KeepAlive();
        if (t.socket->Connect(ip, (u16)port) < 0) {
            Close(ctx);
            return false;
        }
        t.socket->SetOptionReceiveTimeout(10 * 1000000);
        t.socket->SetOptionSendTimeout(10 * 1000000);
        return true;
    }
    static int Send(void* ctx, const uint8_t* data, size_t n) {
        Transport& t = *(Transport*)ctx;
        return t.socket->Send(data, (unsigned)n, 0);
    }
    static int Recv(void* ctx, uint8_t* data, size_t n) {
        Transport& t = *(Transport*)ctx;
        if (t.pos == t.fill) {
            if (t.Late()) return -1;
            t.KeepAlive();
            const int got = t.socket->Receive(t.buf, sizeof t.buf, 0);
            if (got <= 0) return -1;
            t.fill = (unsigned)got;
            t.pos = 0;
        }
        const unsigned k = t.fill - t.pos < n ? t.fill - t.pos : (unsigned)n;
        memcpy(data, t.buf + t.pos, k);
        t.pos += k;
        return (int)k;
    }
    static void Close(void* ctx) {
        Transport& t = *(Transport*)ctx;
        delete t.socket;
        t.socket = nullptr;
    }
    static uint64_t Micros(void*) { return CTimer::GetClockTicks64() / (CLOCKHZ / 1000000); }
};

// 大きい置き場 (zip とカーネル)。Circle は 512KB を超える確保を、解放しても使い回さないので、取るたびに確保すると
// そのたびに使えるメモリが減る。ここで持ち続け、次も同じ場所を使う (FD のイメージの写しと同じやり方)。大きさは切りのよい
// ところまで切り上げて確保し、版が替わって zip が少し大きくなっても同じ場所に入るようにする。
// 2 つとも使っている間に 3 つめを頼まれたとき (今の使い方では起きない) は、断る
constexpr size_t BIG = 256 * 1024;
struct Slot {
    u8* p;
    size_t capacity;
    bool used;
};
Slot s_Slots[2];
bool s_Busy;
const OtaEnv* s_Env; // 動いている OtaCheck() の env (Alloc() が確保してよいかを聞く)
unsigned s_NtpTime; // NTP で聞けた時刻 (1970 年からの秒。まだなら 0) と、聞いたときの時計の値
u64 s_NtpTicks;

size_t RoundUp(size_t n) {
    for (size_t c = 4u << 20; c <= (64u << 20); c <<= 1)
        if (n <= c) return c;
    return n;
}
void* Alloc(size_t n) {
    if (n < BIG) return new u8[n];
    Slot* target = nullptr; // 使っていない場所のうち、まだ確保していないもの (なければ、小さくて入らないもの)
    for (Slot& s : s_Slots) {
        if (s.used) continue;
        if (s.p != nullptr && s.capacity >= n) {
            s.used = true;
            return s.p;
        }
        if (target == nullptr || (s.p == nullptr && target->p != nullptr)) target = &s;
    }
    if (target == nullptr) return nullptr; // 2 つとも使っている (今の使い方では起きない)
    // 小さくて入らない場所は、大きく確保し直して持ち替える (前の場所は戻らないが、次からは新しい場所を使い回す)
    // 確保できてから、小さい場所を手放す (断られたときに、今の場所を失わないように)
    const size_t capacity = RoundUp(n);
    if (s_Env != nullptr && s_Env->canAllocate != nullptr && !s_Env->canAllocate(s_Env->ctx, capacity)) return nullptr;
    u8* const p = new u8[capacity];
    if (p == nullptr) return nullptr;
    if (target->p != nullptr) delete[] target->p;
    target->p = p;
    target->capacity = capacity;
    target->used = true;
    return p;
}
void Free(void* p) {
    for (Slot& s : s_Slots)
        if (s.p != nullptr && s.p == p) {
            s.used = false; // 場所は持ったまま
            return;
        }
    delete[] (u8*)p;
}

// 乱数の種。Circle の CBcmRandomNumberGenerator (Pi 3 までは BCM2835 の乱数の回路、Pi 4 と Pi 5 は RNG200。Circle が機種で
// 実装を切り替える) から 32 バイト取り、時計の値も混ぜる
void Seed(char seed[65]) {
    platform::Sha256 hash;
    CBcmRandomNumberGenerator rng;
    for (int i = 0; i < 8; i++) {
        const u32 v = rng.GetNumber();
        hash.update(&v, sizeof v);
    }
    for (int i = 0; i < 64; i++) {
        const u64 t = CTimer::GetClockTicks64();
        hash.update(&t, sizeof t);
        CScheduler::Get()->Yield();
    }
    hash.finishHex(seed); // 16 進の 64 文字をそのまま種にする (BearSSL が中でもう一度ハッシュにかける)
}

void Line(CString* out, const char* key, const char* value) {
    if (out == nullptr) return;
    CString line;
    line.Format("%s=%s\n", key, value);
    out->Append(line);
}
void Line(CString* out, const char* key, unsigned long long value) {
    if (out == nullptr) return;
    CString line;
    line.Format("%s=%llu\n", key, value);
    out->Append(line);
}
void Fail(OtaCheckResult& result, CString* report, const char* why) {
    strncpy(result.error, why, sizeof result.error - 1);
    result.error[sizeof result.error - 1] = 0;
    Line(report, "error", result.error);
}

// 動いている間だけ s_Busy と s_Env を持つ
struct Running {
    explicit Running(const OtaEnv* env) {
        s_Busy = true;
        s_Env = env;
    }
    ~Running() {
        s_Busy = false;
        s_Env = nullptr;
    }
};
void Progress(const OtaEnv* env, const char* stage, unsigned long long done, unsigned long long total) {
    if (env != nullptr && env->progress != nullptr) env->progress(env->ctx, stage, done, total);
}
// platform::OtaFetchConfig と OtaWriteEnv の progress (ctx は OtaEnv)
void FetchProgress(void* ctx, const char* stage, uint64_t done, uint64_t total) { Progress((const OtaEnv*)ctx, stage, done, total); }
void WriteProgress(void* ctx, const char* stage, unsigned long long done, unsigned long long total) {
    Progress((const OtaEnv*)ctx, stage, done, total);
}
} // namespace

bool OtaBusy() { return s_Busy; }

bool OtaRun(CNetSubSystem* net, OtaMode mode, const char* kernelName, unsigned unixTime, const OtaWriteEnv* write,
            OtaCheckResult& result, CString* report, const OtaEnv* env) {
    result = OtaCheckResult();
    const bool fetch = mode != OtaMode::CHECK;
    // 設定メニューと HTTP が重ならないように (置き場と SD カードを分け合っている)
    if (s_Busy) {
        Fail(result, report, "busy (another update check is running)");
        return false;
    }
    // 書くときは、時刻を渡させない (下限はコミットの時刻だけなので、古い時刻を渡せると、期限の切れた証明書が通る)
    if (mode == OtaMode::UPDATE && (unixTime != 0 || write == nullptr || kernelName == nullptr)) {
        Fail(result, report, "bad request");
        return false;
    }
    const Running running(env);
    Transport* t = new Transport;
    if (t == nullptr) {
        Fail(result, report, "out of memory");
        return false;
    }
    struct FreeTransport {
        Transport* t;
        ~FreeTransport() { delete t; }
    } freeTransport{t};
    t->net = net;
    t->env = env;
    const u64 start = CTimer::GetClockTicks64();
    // 全体の締め切り: 版の確認だけなら 30 秒、zip を取るなら 3 分、書くなら 5 分。外に出られないネットワークで、いつまでも待たないように
    // (1 回の待ちは、名前を引くのが 3 秒まで、NTP が 3 秒まで、TCP の受信が 10 秒まで。締め切りは待つ前に見るので、
    // 最後の待ちの分だけ過ぎることがある)
    t->deadline = start + (u64)(mode == OtaMode::UPDATE ? 300 : fetch ? 180 : 30) * CLOCKHZ;
    Progress(env, "time", 0, 0);
    // 時刻: 渡されなければ NTP に聞く (認証はない)。分からなければ、つながない (証明書の期限を確かめられない)。
    // 一度聞けたら、そのときの時刻と時計の値を覚えておき、次からは聞かない (Circle の CNTPClient は答えを 1 秒待つ)。
    // 答えないサーバがあるので、3 つまで順に聞く
    const char* timeFrom = "request";
    if (unixTime == 0) {
        timeFrom = "none";
        if (s_NtpTime != 0) {
            unixTime = s_NtpTime + (unsigned)((CTimer::GetClockTicks64() - s_NtpTicks) / CLOCKHZ);
            timeFrom = "ntp (kept)";
        }
        static const char* const kServers[] = {"pool.ntp.org", "time.cloudflare.com", "time.google.com"};
        for (unsigned i = 0; unixTime == 0 && i < sizeof kServers / sizeof kServers[0]; i++) {
            if (CTimer::GetClockTicks64() - start > 12 * (u64)CLOCKHZ) break; // 時刻には 12 秒まで
            CIPAddress ip;
            if (!t->Resolve(kServers[i], ip)) continue;
            t->KeepAlive();
            CNTPClient ntp(net);
            const u64 asked = CTimer::GetClockTicks64();
            const unsigned answer = ntp.GetTime(ip);
            // このカーネルを作った時刻 (コミットの時刻) より前の答えは使わず、次のサーバに聞く (覚えもしない)
            if (answer == 0 || answer < PIX68K_COMMIT_TIME) continue;
            unixTime = s_NtpTime = answer;
            s_NtpTicks = asked;
            timeFrom = kServers[i];
        }
    }
    Line(report, "time_from", timeFrom);
    Line(report, "time", unixTime);
    Line(report, "time_ms", (CTimer::GetClockTicks64() - start) / (CLOCKHZ / 1000));
    if (unixTime == 0) {
        Fail(result, report, "cannot get the time (no usable NTP answer); not checked");
        return false;
    }
    // このカーネルを作った時刻 (コミットの時刻) より前は、偽の時刻か壊れた時刻 (期限の切れた証明書が通ってしまう)。?time= で渡されたとき
    if (unixTime < PIX68K_COMMIT_TIME) {
        Fail(result, report, "the clock is older than this version; not checked");
        return false;
    }
    char seed[65];
    Seed(seed);
    const platform::HttpsTransport io = {t, Transport::Connect, Transport::Send, Transport::Recv, Transport::Close, Transport::Micros};
    const platform::OtaFetchConfig config = {&platform::otaGithubSource(), "pix68k/" PIX68K_VERSION, unixTime, false,
                                             (const uint8_t*)seed, 64, Alloc, Free, FetchProgress, (void*)env};
    platform::OtaFetcher fetcher(io, config);
    const u64 t0 = CTimer::GetClockTicks64();
    const char* e = fetcher.latest(result.latest);
    if (e == nullptr) {
        result.order = platform::otaCompareVersions(PIX68K_VERSION, result.latest);
        Line(report, "current", PIX68K_VERSION);
        Line(report, "latest", result.latest);
        static const char* const kOrder[] = {"unknown", "same", "newer", "older"};
        Line(report, "order", kOrder[(int)result.order]);
        Line(report, "latest_ms", (CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000));
        if (mode == OtaMode::UPDATE && result.order != platform::OtaOrder::Newer) {
            e = "the latest release is not newer than the running version; not updated";
        } else if (fetch) {
            platform::OtaKernel k;
            e = fetcher.kernel(result.latest, kernelName, k);
            if (e == nullptr) {
                Line(report, "kernel", kernelName);
                Line(report, "size", k.size);
                Line(report, "sha256", k.sha256);
                Line(report, "kernel_commit", k.commit);
                Line(report, "zip_sha256", k.zipSha256);
                if (mode == OtaMode::UPDATE) {
                    // 書く。ここからは締め切りを見ない (書いている途中でやめない)
                    OtaWriteEnv w = *write;
                    w.ctx = (void*)env;
                    w.progress = WriteProgress;
                    e = OtaWriteUpdate(w, k.data, (unsigned)k.size, result.latest, k.commit);
                    if (e == nullptr) {
                        result.written = true;
                        strcpy(result.version, result.latest);
                        Line(report, "written", w.tryboot ? "tryboot" : "switched");
                    }
                }
                Free(k.data);
            }
        }
    } else {
        result.latest[0] = 0;
    }
    const platform::OtaStats& s = fetcher.stats;
    Line(report, "connections", s.connections);
    Line(report, "connect_ms", s.connectMs);
    Line(report, "handshake_ms", s.handshakeMs);
    Line(report, "handshake_max_ms", s.maxHandshakeMs);
    Line(report, "body_ms", s.bodyMs);
    Line(report, "body_bytes", s.bodyBytes);
    Line(report, "unpack_ms", s.unpackMs);
    Line(report, "server_time", s.serverTime);
    Line(report, "total_ms", (CTimer::GetClockTicks64() - start) / (CLOCKHZ / 1000));
    if (e != nullptr) {
        // 締め切りで打ち切ったときは、どこで止まったかも残す
        CString why;
        if (t->timedOut && !result.written) why.Format("timed out (%s)", e);
        else why = e;
        Fail(result, report, why);
    }
    return e == nullptr;
}

bool OtaApplyFile(const char* path, const char* sha256, const char* kernelName, const OtaWriteEnv& write, OtaCheckResult& result,
                  CString* report, const OtaEnv* env) {
    result = OtaCheckResult();
    if (s_Busy) {
        Fail(result, report, "busy (another update check is running)");
        return false;
    }
    const Running running(env);
    if (write.drive == nullptr) {
        Fail(result, report, "no boot drive");
        return false;
    }
    // 名前が .zip で終われば配布の zip (#444)。中から kernelName を取り出す (GitHub から取ったときと同じ名前)
    const size_t pathLen = strlen(path);
    const bool isZip = pathLen > 4 && (strcmp(path + pathLen - 4, ".zip") == 0 || strcmp(path + pathLen - 4, ".ZIP") == 0);
    if (isZip && kernelName == nullptr) {
        Fail(result, report, "no kernel for this model in the release");
        return false;
    }
    const uint64_t maxSize = isZip ? platform::OTA_MAX_ZIP : platform::OTA_MAX_KERNEL;
    CString full;
    full.Format("%s%s", write.drive, path);
    FIL f;
    if (f_open(&f, full, FA_READ | FA_OPEN_EXISTING) != FR_OK) {
        Fail(result, report, "cannot open the file");
        return false;
    }
    FSIZE_t size = f_size(&f);
    u8* data = size > 0 && size <= maxSize ? (u8*)Alloc((size_t)size < BIG ? BIG : (size_t)size) : nullptr;
    const char* e = data == nullptr ? (size == 0 || size > maxSize ? (isZip ? "not a release zip (bad size)" : "not a kernel (bad size)") : "out of memory") : nullptr;
    for (FSIZE_t done = 0; e == nullptr && done < size;) {
        UINT got = 0;
        const UINT k = size - done < 32768 ? (UINT)(size - done) : 32768;
        if (f_read(&f, data + done, k, &got) != FR_OK || got != k) e = "cannot read the file";
        done += got;
        Progress(env, "check", done, size);
        CScheduler::Get()->Yield();
    }
    f_close(&f);
    if (e == nullptr) {
        char sum[65];
        platform::Sha256 hash;
        hash.update(data, (size_t)size);
        hash.finishHex(sum);
        if (sha256 == nullptr || strcmp(sum, sha256) != 0) e = "the SHA-256 of the file differs from sha256=";
    }
    if (e == nullptr && isZip) {
        // zip の SHA-256 が合ってから中を読む (OtaFetcher::kernel() と同じ)。取り出したら zip の置き場は返す
        Progress(env, "unpack", 0, 0);
        platform::ZipEntry entry;
        u8* k = nullptr;
        if (const char* z = platform::findZipEntry(data, (size_t)size, kernelName, entry)) e = z;
        else if (entry.size == 0 || entry.size > platform::OTA_MAX_KERNEL) e = "bad kernel size in the zip";
        else if ((k = (u8*)Alloc(entry.size < BIG ? BIG : entry.size)) == nullptr) e = "out of memory";
        else if (const char* z = platform::extractZipEntry(data, entry, k)) e = z;
        Free(data);
        data = k;
        if (e != nullptr) {
            if (data != nullptr) Free(data);
            data = nullptr;
            CString why;
            why.Format("%s: %s", kernelName, e);
            Fail(result, report, why);
            return false;
        }
        size = entry.size;
        Line(report, "kernel", kernelName);
    }
    char commit[41];
    if (e == nullptr && !platform::otaKernelVersion(data, (size_t)size, result.version, commit)) e = "not a pix68k kernel (no version inside)";
    if (e == nullptr) {
        OtaWriteEnv w = write;
        w.ctx = (void*)env;
        w.progress = WriteProgress;
        e = OtaWriteUpdate(w, data, (unsigned)size, result.version, commit);
        if (e == nullptr) {
            result.written = true;
            Line(report, "version", result.version);
            Line(report, "written", w.tryboot ? "tryboot" : "switched");
        }
    }
    if (data != nullptr) Free(data);
    if (e != nullptr) Fail(result, report, e);
    return e == nullptr;
}
