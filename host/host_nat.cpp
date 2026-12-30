// ホスト版の Neptune-X の NAT。説明は host_nat.h。
// RFC 826 (ARP)、791 (IP)、792 (ICMP)、768 (UDP)、793 (TCP)、2131 / 2132 (DHCP) を見て書いた
#include "host_nat.h"

#ifdef _WIN32
// Windows: Winsock を使う。下の「ソケットの違いを吸収する」で POSIX との違いをまとめ、ほかは同じコードを通す
#define FD_SETSIZE 256 // TCP と UDP を合わせた数より大きくする
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
// windows.h の far と near (空のマクロ) が、pix68k のヘッダの名前とぶつかるので消す
#undef far
#undef near
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <stdio.h>
#include <string.h>

#include <chrono>
#include <deque>
#include <list>
#include <vector>

namespace {

using Ms = int64_t;

// ---- ソケットの違いを吸収する (Windows は Winsock、ほかは POSIX) ----
#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
using PollFd = WSAPOLLFD;
constexpr int kShutdownWrite = SD_SEND;
// Winsock は WSAStartup() してから使う (数を数えるので、いくつあってもよい)
struct NetInit {
    int error; // WSAStartup() の答え (0 なら使える)
    NetInit() {
        WSADATA d;
        error = WSAStartup(MAKEWORD(2, 2), &d);
    }
    ~NetInit() {
        if (!error) WSACleanup();
    }
};
void closeSocket(Socket s) { closesocket(s); }
bool setNonBlocking(Socket s) {
    u_long one = 1;
    return ioctlsocket(s, FIONBIO, &one) == 0;
}
// 直前の connect()、send()、recv() が、待たされるために終わらなかったか
bool connectPending() { return WSAGetLastError() == WSAEWOULDBLOCK; }
bool wouldBlock() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR;
}
int sendSocket(Socket s, const uint8_t* d, size_t n) { return ::send(s, (const char*)d, (int)n, 0); }
int recvSocket(Socket s, uint8_t* d, size_t n) { return ::recv(s, (char*)d, (int)n, 0); }
// 待たずに見る。Windows 10 2004 より前の WSAPoll() は接続の失敗を知らせないので、書けるのを待つだけのもの
// (つなぐ途中の接続を含む) は select() でも失敗を見る
int pollSockets(PollFd* p, int n) {
    if (WSAPoll(p, (ULONG)n, 0) < 0)
        for (int i = 0; i < n; i++) p[i].revents = 0;
    int ready = 0;
    for (int i = 0; i < n; i++) {
        if (!p[i].revents && p[i].events == POLLOUT) {
            fd_set failed;
            FD_ZERO(&failed);
            FD_SET(p[i].fd, &failed);
            timeval zero = {0, 0};
            if (select(0, nullptr, nullptr, &failed, &zero) > 0) p[i].revents = POLLERR;
        }
        if (p[i].revents) ready++;
    }
    return ready;
}
#else
using Socket = int;
const Socket kNoSocket = -1;
using PollFd = pollfd;
constexpr int kShutdownWrite = SHUT_WR;
struct NetInit {
    int error = 0;
};
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL; // Linux: 切れた相手に送っても SIGPIPE を出さない
#else
constexpr int kSendFlags = 0; // macOS: ソケットの SO_NOSIGPIPE で止める
#endif
void closeSocket(Socket s) { close(s); }
bool setNonBlocking(Socket s) {
    const int fl = fcntl(s, F_GETFL);
    return fl >= 0 && fcntl(s, F_SETFL, fl | O_NONBLOCK) >= 0;
}
bool connectPending() { return errno == EINPROGRESS; }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
ssize_t sendSocket(Socket s, const uint8_t* d, size_t n) { return ::send(s, d, n, kSendFlags); }
ssize_t recvSocket(Socket s, uint8_t* d, size_t n) { return recv(s, d, n, 0); }
int pollSockets(PollFd* p, int n) { return poll(p, (nfds_t)n, 0); }
#endif

constexpr int kMinFrame = 60;      // FCS を除いたイーサネットの最小の長さ (短いフレームは 0 で埋める)
constexpr int kMaxFrame = x68k::EtherLink::MAX_FRAME;
constexpr size_t kMaxQueue = 256;  // X68000 へ渡すのを待つフレームの数の上限 (超えたら捨てる)
constexpr size_t kTcpQueueRoom = 64; // TCP のデータは、待っているフレームがこの数より少ないときだけ作る
constexpr size_t kMaxTcp = 64;     // TCP の接続の数の上限 (超えたら、いちばん長く使っていないものを切る)
constexpr size_t kMaxUdp = 64;     // UDP の組の数の上限 (同じ)
constexpr int kMaxUdpData = 1472;  // 1 フレームに入る UDP のデータ (1500 - 20 - 8)。ホストからこれより長いものが来たら捨てる
constexpr int kOurMss = 1460;
constexpr int kDefaultMss = 536;   // SYN に MSS のオプションがないときの値 (RFC 1122)
constexpr int kBufSize = 32768;    // TCP の接続ごとのバッファ (X68000 へ送るもの、ホストへ送るもの)
constexpr Ms kMaxRtoMs = 4000;
constexpr int kMaxRetries = 10;    // 送り直してもこの回数 ACK が来なければ切る
constexpr Ms kProbeMs = 1000;      // X68000 のウィンドウが 0 のとき、1 バイトを送って確かめる間隔
constexpr Ms kTcpOpenIdleMs = 75 * 1000;       // つなぐ途中の接続を待つ時間
constexpr Ms kTcpClosingIdleMs = 120 * 1000;   // 片方が閉じたあと、やり取りがないまま置いておく時間
constexpr size_t kMaxClientId = 1000; // DHCP の 61 番の長さの上限 (答えが 1 つのフレームに入るように)
constexpr Ms kTimeWaitMs = 60 * 1000;           // 消した接続の FIN の送り直しに ACK を返す間 (RFC 793 の TIME-WAIT の代わり)

constexpr uint8_t kBroadcastMac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

enum : uint8_t { FIN = 0x01, SYN = 0x02, RST = 0x04, PSH = 0x08, ACK = 0x10 };

uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
void put16(uint8_t* p, unsigned v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

// インターネットのチェックサム (16 ビットの 1 の補数の和)。sum は続きから足すときの値
uint32_t sumBytes(const uint8_t* p, int n, uint32_t sum = 0) {
    for (int i = 0; i + 1 < n; i += 2) sum += get16(p + i);
    if (n & 1) sum += (uint32_t)p[n - 1] << 8;
    return sum;
}
uint16_t foldSum(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}
// TCP と UDP の擬似ヘッダ (送り元、宛先、プロトコル、長さ) の和
uint32_t pseudoSum(uint32_t src, uint32_t dst, unsigned proto, int len) {
    return (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + proto + (uint32_t)len;
}

Ms nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// 待たない設定にできなければ false (X68000 を動かすスレッドが止まるので、そのソケットは使わない)
bool setupSocket(Socket fd) {
    if (!setNonBlocking(fd)) return false;
#ifndef _WIN32
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    return true;
}

// ホストの最初の IPv4 の DNS サーバ (ホストのバイト順)。なければ 0。Windows はネットワークの設定から、ほかは
// /etc/resolv.conf の nameserver から探す
#ifdef _WIN32
uint32_t hostDns() {
    ULONG size = 0;
    if (GetNetworkParams(nullptr, &size) != ERROR_BUFFER_OVERFLOW) return 0;
    std::vector<uint8_t> buf(size);
    FIXED_INFO* info = reinterpret_cast<FIXED_INFO*>(buf.data());
    if (GetNetworkParams(info, &size) != NO_ERROR) return 0;
    for (const IP_ADDR_STRING* s = &info->DnsServerList; s; s = s->Next) {
        in_addr a;
        if (inet_pton(AF_INET, s->IpAddress.String, &a) == 1 && a.s_addr) return ntohl(a.s_addr);
    }
    return 0;
}
#else
uint32_t hostDns() {
    FILE* f = fopen("/etc/resolv.conf", "r");
    if (!f) return 0;
    char line[256];
    uint32_t found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        char addr[64];
        in_addr a;
        if (sscanf(line, " nameserver %63s", addr) == 1 && inet_pton(AF_INET, addr, &a) == 1) found = ntohl(a.s_addr);
    }
    fclose(f);
    return found;
}
#endif

struct Udp {
    uint8_t mac[6];        // X68000 の MAC アドレス
    uint32_t gip, dip;     // X68000 のアドレス、X68000 から見た宛先
    uint16_t gport, dport;
    Socket fd;
    Ms last;
};

struct Tcp {
    enum State { CONNECTING, SYN_RCVD, ESTABLISHED }; // ホストの connect() 待ち、SYN+ACK を送った、つながった
    uint8_t mac[6];
    uint32_t gip, dip;
    uint16_t gport, dport;
    Socket fd = kNoSocket;
    State state = CONNECTING;
    bool dead = false;     // 終わった (あとでまとめて消す)
    int mss = kDefaultMss; // X68000 へ送る 1 セグメントのデータの上限

    // X68000 へ送る向き。out は sndUna からのまだ ACK されていないバイト
    uint32_t iss = 0, sndUna = 0, sndNxt = 0, sndMax = 0;
    uint32_t guestWnd = 0;
    std::vector<uint8_t> out;
    bool hostEof = false;  // ホストの相手が閉じた (out を送り終えたら FIN を送る)
    bool finSent = false, finAcked = false;
    Ms rtoAt = 0;          // 送り直す時刻 (0 は止まっている)
    Ms rto = 0;
    int retries = 0;
    Ms probeAt = 0;        // ウィンドウが 0 のときに 1 バイトを送る時刻 (0 は止まっている)

    // X68000 から受け取る向き。in は受け取って ACK を返したが、まだホストのソケットに書けていないバイト
    uint32_t rcvNxt = 0;
    std::vector<uint8_t> in;
    bool guestFin = false; // X68000 が FIN を送った (in を書き終えたら shutdown(SHUT_WR))
    bool shutWr = false;
    Ms last = 0;
};

} // namespace

struct HostNat::Impl {
    NetInit net; // ソケットを閉じたあとに後始末するよう、最初に置く
    Config cfg;
    uint32_t dns = 0;
    std::deque<std::vector<uint8_t>> queue; // X68000 へ渡すフレーム
    std::list<Tcp> tcps;
    std::list<Udp> udps;
    unsigned udpOpened = 0; // UDP の組を作った数 (試験用)
    unsigned tcpConnects = 0; // ホストの側へ TCP でつなぎに行った数 (試験用)
    // 両方の向きが閉じ終わって消した接続 (RFC 793 の TIME-WAIT の代わり)。こちらの最後の ACK が X68000 に届かず、
    // X68000 が FIN を送り直してきたら、RST ではなく同じ ACK を返す
    struct Closed {
        uint8_t mac[6];
        uint32_t gip, dip;
        uint16_t gport, dport;
        uint32_t sndNxt, rcvNxt;
        Ms at;
    };
    std::deque<Closed> closed;
    bool holdHostWrites = false; // テスト用: in をホストのソケットに書かない
    uint16_t ipId = 1;
    uint32_t issSeed = 0x68000000;
    Ms lastPump = 0;
    Ms now = 0;

    ~Impl() {
        for (Tcp& c : tcps)
            if (c.fd != kNoSocket) closeSocket(c.fd);
        for (Udp& u : udps) closeSocket(u.fd);
    }

    // ---- X68000 へのフレーム ----

    void push(uint8_t* f, int len) { // f は kMaxFrame バイト以上
        if (len < kMinFrame) {
            memset(f + len, 0, (size_t)(kMinFrame - len));
            len = kMinFrame;
        }
        if (queue.size() >= kMaxQueue) return;
        queue.emplace_back(f, f + len);
    }

    // 期限の過ぎた組や接続から X68000 へ渡す前のフレームを捨てる (X68000 を止めていた間に期限が過ぎたとき、古いデータを
    // 渡さない)。こちらが作るフレームは IP のヘッダが 20 バイト
    void dropQueued(uint8_t proto, uint32_t gip, uint16_t gport, uint32_t dip, uint16_t dport) {
        for (auto it = queue.begin(); it != queue.end();) {
            const uint8_t* f = it->data();
            if (it->size() >= 38 && get16(f + 12) == 0x0800 && f[23] == proto && get32(f + 26) == dip &&
                get32(f + 30) == gip && get16(f + 34) == dport && get16(f + 36) == gport)
                it = queue.erase(it);
            else ++it;
        }
    }

    // イーサネットと IP のヘッダを書く。IP のデータは f + 34 から payloadLen バイト (先に書いておいてもよい)
    void ipHeader(uint8_t* f, const uint8_t* dstMac, uint32_t src, uint32_t dst, uint8_t proto, int payloadLen) {
        memcpy(f, dstMac, 6);
        memcpy(f + 6, GATEWAY_MAC, 6);
        put16(f + 12, 0x0800);
        uint8_t* ip = f + 14;
        ip[0] = 0x45;
        ip[1] = 0;
        put16(ip + 2, (unsigned)(20 + payloadLen));
        put16(ip + 4, ipId++);
        put16(ip + 6, 0x4000); // 分割しない (DF)
        ip[8] = 64;
        ip[9] = proto;
        put16(ip + 10, 0);
        put32(ip + 12, src);
        put32(ip + 16, dst);
        put16(ip + 10, foldSum(sumBytes(ip, 20)));
    }

    void udpOut(const uint8_t* dstMac, uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, const uint8_t* data,
                int n) {
        uint8_t f[kMaxFrame];
        uint8_t* u = f + 34;
        put16(u, sport);
        put16(u + 2, dport);
        put16(u + 4, (unsigned)(8 + n));
        put16(u + 6, 0);
        memcpy(u + 8, data, (size_t)n);
        uint16_t sum = foldSum(sumBytes(u, 8 + n, pseudoSum(src, dst, 17, 8 + n)));
        if (sum == 0) sum = 0xffff; // 0 は「チェックサムなし」の意味なので、0 になったら 0xffff を入れる
        put16(u + 6, sum);
        ipHeader(f, dstMac, src, dst, 17, 8 + n);
        push(f, 34 + 8 + n);
    }

    void tcpOut(const uint8_t* dstMac, uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, uint32_t seq,
                uint32_t ack, uint8_t flags, unsigned wnd, const uint8_t* data, int n, bool mssOpt) {
        uint8_t f[kMaxFrame];
        uint8_t* t = f + 34;
        const int hl = mssOpt ? 24 : 20;
        put16(t, sport);
        put16(t + 2, dport);
        put32(t + 4, seq);
        put32(t + 8, ack);
        t[12] = (uint8_t)(hl / 4 << 4);
        t[13] = flags;
        put16(t + 14, wnd > 0xffff ? 0xffff : wnd);
        put16(t + 16, 0);
        put16(t + 18, 0);
        if (mssOpt) {
            t[20] = 2;
            t[21] = 4;
            put16(t + 22, kOurMss);
        }
        if (n > 0) memcpy(t + hl, data, (size_t)n);
        put16(t + 16, foldSum(sumBytes(t, hl + n, pseudoSum(src, dst, 6, hl + n))));
        ipHeader(f, dstMac, src, dst, 6, hl + n);
        push(f, 34 + hl + n);
    }

    // ---- X68000 から見た宛先を、ホストのソケットの宛先にする ----

    bool mapDst(uint32_t ip, uint16_t port, sockaddr_in& sa) const {
        uint32_t host = ip;
        uint16_t hostPort = port;
        if (ip == GATEWAY_IP) host = INADDR_LOOPBACK;
        else if (ip == DNS_IP) {
            // 10.0.2.3 は DNS だけ。53 番のほかは、ホストの nameserver には送らない
            if (!dns || port != 53) return false;
            host = dns;
            hostPort = cfg.dnsPort;
        } else if ((ip & NETMASK) == (GATEWAY_IP & NETMASK)) return false; // この小さなネットワークのほかの機械はいない
        else if (ip >> 28 >= 0xe || ip >> 24 == 0 || ip >> 24 == 127) return false; // マルチキャスト、ブロードキャスト、0.x、127.x
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(host);
        sa.sin_port = htons(hostPort);
        return true;
    }

    // ---- ARP ----

    void arp(const uint8_t* f, int len) {
        if (len < 42) return;
        const uint8_t* a = f + 14;
        if (get16(a) != 1 || get16(a + 2) != 0x0800 || a[4] != 6 || a[5] != 4 || get16(a + 6) != 1) return;
        const uint32_t target = get32(a + 24);
        if (target != GATEWAY_IP && target != DNS_IP) return;
        uint8_t r[kMaxFrame];
        memcpy(r, a + 8, 6);
        memcpy(r + 6, GATEWAY_MAC, 6);
        put16(r + 12, 0x0806);
        uint8_t* b = r + 14;
        put16(b, 1);
        put16(b + 2, 0x0800);
        b[4] = 6;
        b[5] = 4;
        put16(b + 6, 2);
        memcpy(b + 8, GATEWAY_MAC, 6);
        put32(b + 14, target);
        memcpy(b + 18, a + 8, 10); // 問い合わせた機械の MAC アドレスと IP アドレス
        push(r, 42);
    }

    // ---- IPv4 ----

    void ipv4(const uint8_t* f, int len) {
        const uint8_t* ip = f + 14;
        if (len < 34 || (ip[0] >> 4) != 4) return;
        const int ihl = (ip[0] & 0x0f) * 4;
        const int total = get16(ip + 2);
        if (ihl < 20 || total < ihl || 14 + total > len) return;
        if (foldSum(sumBytes(ip, ihl)) != 0) return; // ヘッダのチェックサムが合わない
        if (get16(ip + 6) & 0x3fff) return; // 分割したパケットは扱わない
        const uint32_t src = get32(ip + 12), dst = get32(ip + 16);
        const uint8_t* p = ip + ihl;
        const int n = total - ihl; // フレームの長さではなく IP の長さから出す (短いフレームは後ろが埋めてある)
        switch (ip[9]) {
        case 1: icmp(f, src, dst, p, n); break;
        case 6: tcpIn(f + 6, src, dst, p, n); break;
        case 17: udpIn(f + 6, src, dst, p, n); break;
        default: break;
        }
    }

    void icmp(const uint8_t* f, uint32_t src, uint32_t dst, const uint8_t* p, int n) {
        if (n < 8 || p[0] != 8 || p[1] != 0) return; // echo request だけ
        if (foldSum(sumBytes(p, n)) != 0) return;
        if (dst != GATEWAY_IP && dst != DNS_IP) return;
        if (34 + n > kMaxFrame) return;
        uint8_t r[kMaxFrame];
        uint8_t* q = r + 34;
        memcpy(q, p, (size_t)n);
        q[0] = 0; // echo reply
        put16(q + 2, 0);
        put16(q + 2, foldSum(sumBytes(q, n)));
        ipHeader(r, f + 6, dst, src, 1, n);
        push(r, 34 + n);
    }

    // ---- UDP ----

    void udpIn(const uint8_t* mac, uint32_t src, uint32_t dst, const uint8_t* p, int n) {
        if (n < 8) return;
        const uint16_t sport = get16(p), dport = get16(p + 2);
        const int ulen = get16(p + 4);
        if (ulen < 8 || ulen > n) return;
        // チェックサムが 0 なら「付けていない」の意味 (RFC 768)。付いていれば確かめる
        if (get16(p + 6) != 0 && foldSum(sumBytes(p, ulen, pseudoSum(src, dst, 17, ulen))) != 0) return;
        const uint8_t* data = p + 8;
        const int dlen = ulen - 8;
        if (dport == 67 && (dst == 0xffffffff || dst == GATEWAY_IP)) { // ほかのアドレスの 67 番へは、ふつうの UDP として送る
            if (sport == 68) dhcp(mac, data, dlen);
            return;
        }
        expireUdp(); // 期限の過ぎた組は使い直さない (X68000 を止めていた間に過ぎたときも)
        Udp* u = nullptr;
        for (Udp& x : udps)
            if (x.gip == src && x.gport == sport && x.dip == dst && x.dport == dport) u = &x;
        if (!u) {
            sockaddr_in sa;
            if (!mapDst(dst, dport, sa)) return;
            const Socket fd = socket(AF_INET, SOCK_DGRAM, 0);
            if (fd == kNoSocket) return;
            if (!setupSocket(fd) || connect(fd, (sockaddr*)&sa, sizeof sa) < 0) {
                closeSocket(fd);
                return;
            }
            if (udps.size() >= kMaxUdp) { // いちばん長く使っていない組を閉じる
                auto oldest = udps.begin();
                for (auto it = udps.begin(); it != udps.end(); ++it)
                    if (it->last < oldest->last) oldest = it;
                dropQueued(17, oldest->gip, oldest->gport, oldest->dip, oldest->dport);
                closeSocket(oldest->fd);
                udps.erase(oldest);
            }
            udps.push_back(Udp());
            udpOpened++;
            u = &udps.back();
            memcpy(u->mac, mac, 6);
            u->gip = src;
            u->gport = sport;
            u->dip = dst;
            u->dport = dport;
            u->fd = fd;
        }
        u->last = now;
        if (sendSocket(u->fd, data, (size_t)dlen) < 0) {
            // 送れなければ捨てる (UDP は届かないことがある)
        }
    }

    void udpPump(Udp& u) {
        uint8_t buf[2048];
        for (int i = 0; i < 8; i++) { // 1 回に読むのは 8 個まで (X68000 へのフレームの列をあふれさせない)
            const auto n = recvSocket(u.fd, buf, sizeof buf);
            if (n < 0) return; // 届いていない。相手のポートが閉じている (ECONNREFUSED) ときも、何も返さない
            u.last = now;
            if (n <= kMaxUdpData) udpOut(u.mac, u.dip, u.dport, u.gip, u.gport, buf, (int)n);
        }
    }

    // ---- DHCP (BOOTP の形。RFC 2131 の 2 章) ----

    void dhcp(const uint8_t* mac, const uint8_t* d, int n) {
        if (n < 240 || d[0] != 1 || d[1] != 1 || d[2] != 6 || get32(d + 236) != 0x63825363) return;
        // 使うオプション。同じ番号がいくつかに分かれていたらつなぐ (RFC 3396)
        std::vector<uint8_t> opt53, opt50, opt54, opt52, opt57, clientId; // 61 番 (Client Identifier) は答えにそのまま入れる (RFC 6842)
        // [from, to) のオプションを読む。途中で切れたオプションは、その前までを使う (試験の testMalformed)
        auto parse = [&](int from, int to) {
            for (int i = from; i < to;) {
                const int code = d[i++];
                if (code == 255) break;
                if (code == 0) continue;
                if (i >= to) break;
                const int l = d[i++];
                if (i + l > to) break;
                std::vector<uint8_t>* v = code == 53 ? &opt53 : code == 50 ? &opt50 : code == 54 ? &opt54
                                        : code == 52 ? &opt52 : code == 57 ? &opt57 : code == 61 ? &clientId : nullptr;
                if (v) v->insert(v->end(), d + i, d + i + l);
                i += l;
            }
        };
        parse(240, n);
        // 52 番 (Option Overload): file (1) と sname (2) の欄にもオプションがある。RFC 3396 の順に options、file、sname
        const int overload = opt52.size() == 1 ? opt52[0] & 3 : 0;
        if (overload & 1) parse(108, 236);
        if (overload & 2) parse(44, 108);
        const int type = opt53.size() == 1 ? opt53[0] : 0;
        const uint32_t requested = opt50.size() == 4 ? get32(opt50.data()) : 0;
        const uint32_t server = opt54.size() == 4 ? get32(opt54.data()) : 0;
        const uint32_t ciaddr = get32(d + 12);
        int reply;
        if (type == 1) reply = 2; // DISCOVER -> OFFER
        else if (type == 3) {     // REQUEST -> ACK / NAK
            if (server && server != GATEWAY_IP) return; // ほかのサーバへの返事
            const uint32_t want = requested ? requested : ciaddr;
            reply = want == GUEST_IP ? 5 : 6;
        } else if (type == 8) reply = 5; // INFORM -> ACK (アドレスは配らない)
        else return;

        if (clientId.size() > kMaxClientId) return; // 答えが 1 つのフレームに入らない
        uint8_t r[300 + kMaxClientId + kMaxClientId / 255 * 2 + 2]; // BOOTP の 300 バイトに 61 番が入るだけ足す
        memset(r, 0, sizeof r);
        r[0] = 2; // BOOTREPLY
        r[1] = 1;
        r[2] = 6;
        memcpy(r + 4, d + 4, 4);   // xid
        memcpy(r + 10, d + 10, 2); // flags
        memcpy(r + 24, d + 24, 4); // giaddr
        memcpy(r + 28, d + 28, 16); // chaddr
        if (reply != 6) {
            if (reply == 5) put32(r + 12, ciaddr); // ACK は REQUEST / INFORM の ciaddr をそのまま返す (RFC 2131 の表 3。OFFER は 0)
            if (type != 8) put32(r + 16, GUEST_IP); // yiaddr
            put32(r + 20, GATEWAY_IP);    // siaddr
        }
        put32(r + 236, 0x63825363);
        uint8_t* o = r + 240;
        auto opt4 = [&o](int code, uint32_t v) {
            *o++ = (uint8_t)code;
            *o++ = 4;
            put32(o, v);
            o += 4;
        };
        *o++ = 53;
        *o++ = 1;
        *o++ = (uint8_t)reply;
        opt4(54, GATEWAY_IP); // サーバ
        if (reply != 6) {
            if (type != 8) opt4(51, 86400); // 貸す時間 (秒)
            opt4(1, NETMASK);
            opt4(3, GATEWAY_IP);
            opt4(6, DNS_IP);
        }
        for (size_t at = 0; at < clientId.size();) { // 255 バイトずつに分ける (RFC 3396)
            const size_t n = clientId.size() - at < 255 ? clientId.size() - at : 255;
            *o++ = 61;
            *o++ = (uint8_t)n;
            memcpy(o, clientId.data() + at, n);
            o += n;
            at += n;
        }
        *o++ = 255;
        const int rlen = (int)(o - r) > 300 ? (int)(o - r) : 300; // 短ければ BOOTP の最小の長さまで 0 で埋める
        // X68000 が受け取れる大きさ (IP と UDP のヘッダの 28 バイトを含む): 57 番 (Maximum DHCP Message Size、576 以上)
        // があればそれ、なければ 576 (RFC 2131 の 2 節と RFC 2132 の 9.10 節)。61 番が長くて入らなければ答えない
        // (61 番を外すと、クライアントは答えを捨てる)
        const int maxLen = opt57.size() == 2 && get16(opt57.data()) >= 576 ? get16(opt57.data()) : 576;
        if (28 + rlen > maxLen) return;
        // 宛先 (RFC 2131 の 4.1 節): アドレスを持っている相手 (ciaddr) にはそこへ。持っていない相手には、頼まれたとき
        // (flags の最上位ビット) と NAK のときはブロードキャストで、それ以外は MAC アドレスと配るアドレス (yiaddr) で送る
        const bool broadcast = (get16(d + 10) & 0x8000) || reply == 6;
        const uint32_t dst = (ciaddr && reply != 6) ? ciaddr : broadcast ? 0xffffffff : GUEST_IP;
        udpOut(broadcast && dst == 0xffffffff ? kBroadcastMac : mac, GATEWAY_IP, 67, dst, 68, r, rlen);
    }

    // ---- TCP ----

    static int32_t seqDiff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }

    unsigned rcvWnd(const Tcp& c) const { return (unsigned)(kBufSize - (int)c.in.size()); }

    void segOut(Tcp& c, uint32_t seq, uint8_t flags, const uint8_t* data, int n) {
        tcpOut(c.mac, c.dip, c.dport, c.gip, c.gport, seq, c.rcvNxt, flags, rcvWnd(c), data, n, (flags & SYN) != 0);
    }
    void ackOut(Tcp& c) { segOut(c, c.sndNxt, ACK, nullptr, 0); }

    // X68000 に RST を送って接続を終える
    void reset(Tcp& c) {
        if (c.dead) return;
        dropQueued(6, c.gip, c.gport, c.dip, c.dport); // 切った接続の、X68000 に渡す前のデータは渡さない
        if (c.state == Tcp::CONNECTING) tcpOut(c.mac, c.dip, c.dport, c.gip, c.gport, 0, c.rcvNxt, RST | ACK, 0, nullptr, 0, false);
        else {
            // X68000 が次に受け取るはずの番号は、ACK が来た所 (sndUna) と送ったことのある一番先 (sndMax) の間のどこか。
            // sndUna の RST は、その先まで受け取っていた X68000 には受信ウィンドウの外になる。sndMax の RST は、
            // 途中までしか受け取っていない X68000 でも、ウィンドウの右端より手前ならウィンドウの中なので、RFC 793 の
            // 判定では受け取られる (0 のウィンドウを確かめるための 1 バイトか FIN のぶんだけは、右端を超えることがある)。
            // 番号がちょうどのものだけを受け取る作り (RFC 5961) では、受け取ったのが全部か
            // 0 のときだけ切れる (途中までなら X68000 が ACK を返し、消えた接続への ACK として RST を返し直す)。
            // 違うときは両方送る
            tcpOut(c.mac, c.dip, c.dport, c.gip, c.gport, c.sndUna, c.rcvNxt, RST | ACK, 0, nullptr, 0, false);
            if (c.sndMax != c.sndUna)
                tcpOut(c.mac, c.dip, c.dport, c.gip, c.gport, c.sndMax, c.rcvNxt, RST | ACK, 0, nullptr, 0, false);
        }
        kill(c);
    }
    void kill(Tcp& c) {
        if (c.fd != kNoSocket) closeSocket(c.fd);
        c.fd = kNoSocket;
        c.dead = true;
    }
    void sweep() {
        for (auto it = tcps.begin(); it != tcps.end();) {
            if (it->dead) it = tcps.erase(it);
            else ++it;
        }
    }

    Tcp* findTcp(uint32_t gip, uint16_t gport, uint32_t dip, uint16_t dport) {
        for (Tcp& c : tcps)
            if (!c.dead && c.gip == gip && c.gport == gport && c.dip == dip && c.dport == dport) return &c;
        return nullptr;
    }

    void armRto(Tcp& c) {
        if (!c.rto) c.rto = cfg.rtoMs;
        c.rtoAt = now + c.rto;
    }

    // X68000 からのセグメント。つながった接続では RFC 793 の 3.9 節 (SEGMENT ARRIVES) の順に見る:
    // シーケンス番号がウィンドウに入っているか → RST → SYN → ACK → データ → FIN。
    // ウィンドウの外のセグメントでは、状態を何も変えない (今の位置の ACK を返すだけ)
    void tcpIn(const uint8_t* mac, uint32_t src, uint32_t dst, const uint8_t* p, int n) {
        if (n < 20) return;
        const int hl = (p[12] >> 4) * 4;
        if (hl < 20 || hl > n) return;
        if (foldSum(sumBytes(p, n, pseudoSum(src, dst, 6, n))) != 0) return; // チェックサムが合わない
        const uint16_t sport = get16(p), dport = get16(p + 2);
        const uint32_t seq = get32(p + 4), ack = get32(p + 8);
        const uint8_t flags = p[13];
        const unsigned wnd = get16(p + 14);
        const uint8_t* data = p + hl;
        const int dlen = n - hl;

        expireTcps();
        Tcp* c = findTcp(src, sport, dst, dport);
        if (!c) {
            if (flags & RST) return;
            if ((flags & FIN) && !(flags & SYN)) { // 消したばかりの接続の FIN の送り直しには、最後の ACK をもう一度返す
                for (const Closed& k : closed)
                    if (k.gip == src && k.gport == sport && k.dip == dst && k.dport == dport && now - k.at < kTimeWaitMs &&
                        seq + (uint32_t)dlen + 1 == k.rcvNxt) {
                        tcpOut(k.mac, dst, dport, src, sport, k.sndNxt, k.rcvNxt, ACK, 0, nullptr, 0, false);
                        return;
                    }
            }
            if ((flags & SYN) && !(flags & ACK)) {
                tcpOpen(mac, src, sport, dst, dport, seq, wnd, p, hl);
                return;
            }
            // 知らない接続のセグメントには RST を返す (RFC 793 の 3.4 節)
            if (flags & ACK) tcpOut(mac, dst, dport, src, sport, ack, 0, RST, 0, nullptr, 0, false);
            else {
                const uint32_t end = seq + (uint32_t)dlen + ((flags & SYN) ? 1 : 0) + ((flags & FIN) ? 1 : 0);
                tcpOut(mac, dst, dport, src, sport, 0, end, RST | ACK, 0, nullptr, 0, false);
            }
            return;
        }

        if (c->state == Tcp::CONNECTING) {
            // ホストの connect() を待っている間。まだ SYN+ACK を返していないので、X68000 から来るのは SYN の
            // 送り直し (待たせる) か、あきらめたときの RST (SYN の次のシーケンス番号のものだけ受け付ける)
            if ((flags & RST) && seq == c->rcvNxt) {
                dropQueued(6, c->gip, c->gport, c->dip, c->dport);
                kill(*c);
            }
            return;
        }

        // 1. シーケンス番号。セグメントの長さ (SYN と FIN も 1 つに数える) と、こちらのウィンドウから決める
        const int segLen = dlen + ((flags & SYN) ? 1 : 0) + ((flags & FIN) ? 1 : 0);
        const int32_t rwnd = (int32_t)rcvWnd(*c);
        const int32_t first = seqDiff(seq, c->rcvNxt); // rcvNxt から見たセグメントの始まり
        bool acceptable;
        if (segLen == 0) acceptable = first == 0 || (first > 0 && first < rwnd);
        else if (rwnd == 0) acceptable = first == 0; // ウィンドウが 0 でも ACK と RST は見る (データも FIN も受け取らない)
        else {
            const int64_t last = (int64_t)first + segLen - 1; // セグメントの終わり (int では first が大きいとあふれる)
            acceptable = (first >= 0 && first < rwnd) || (last >= 0 && last < rwnd);
        }
        if (!acceptable) {
            if (flags & RST) return;
            if ((flags & SYN) && !(flags & ACK) && c->state == Tcp::SYN_RCVD && seq + 1 == c->rcvNxt)
                segOut(*c, c->iss, SYN | ACK, nullptr, 0); // SYN+ACK が届かず、X68000 が SYN を送り直した
            else {
                // keepalive (次の番号の 1 つ前。データは 0 か 1 バイト) や、受け取り済みの FIN・1 バイトの送り直しは、
                // X68000 が接続を使っている知らせなので、やり取りのない期限を数え直す
                if (segLen <= 1 && seq == c->rcvNxt - 1) c->last = now;
                ackOut(*c); // 古い複製 (つながったあとに届いた SYN の複製も)、keepalive、ウィンドウの外
            }
            return;
        }
        // 2. RST。次に来るはずのシーケンス番号ちょうどのものだけで切る。ウィンドウの中でもずれていれば、
        //    今の位置の ACK を返す (本物なら、X68000 が正しい番号で RST を送り直す)
        if (flags & RST) {
            if (first == 0) {
                dropQueued(6, c->gip, c->gport, c->dip, c->dport); // X68000 が切った接続のデータは渡さない
                kill(*c);
            }
            else ackOut(*c);
            return;
        }
        // 3. ウィンドウの中の SYN。接続は置き換えず、今の位置の ACK を返す。X68000 が同じポートから新しくつなごうと
        //    しているのなら、この ACK に RST を返してくるので、そこで古い接続が消える
        if (flags & SYN) {
            ackOut(*c);
            return;
        }
        // 4. ACK
        if (!(flags & ACK)) return;
        if (c->state == Tcp::SYN_RCVD) {
            if (ack != c->iss + 1) {
                tcpOut(mac, dst, dport, src, sport, ack, 0, RST, 0, nullptr, 0, false);
                return;
            }
            c->state = Tcp::ESTABLISHED;
            c->sndUna = ack;
            c->rtoAt = 0;
            c->rto = 0;
            c->retries = 0;
            c->guestWnd = wnd;
        } else {
            const int32_t d = seqDiff(ack, c->sndUna);
            if (d > seqDiff(c->sndMax, c->sndUna) || d < -0x10000) {
                ackOut(*c); // まだ送っていないものへの ACK か、古すぎる ACK。セグメントごと捨てる
                return;
            }
            if (d > 0) { // X68000 が受け取ったところまで out を縮める
                int bytes = d;
                if (bytes > (int)c->out.size()) { // データの次の 1 つは FIN
                    bytes = (int)c->out.size();
                    c->finAcked = c->finSent = true;
                }
                c->out.erase(c->out.begin(), c->out.begin() + bytes);
                c->sndUna = ack;
                if (seqDiff(c->sndNxt, c->sndUna) < 0) c->sndNxt = c->sndUna; // 送り直しの途中で、前に送った分の ACK が来た
                c->rto = 0;
                c->retries = 0;
                c->rtoAt = 0;
                if (c->sndNxt != c->sndUna) armRto(*c);
            }
            if (d >= 0) c->guestWnd = wnd; // 古い ACK のウィンドウは使わない
        }
        c->last = now;
        if (c->guestWnd) c->probeAt = 0;

        // 5. データと FIN
        if (segLen > 0) {
            if (first > 0) {
                ackOut(*c); // 間が抜けた先のデータ。取っておかずに、今の位置を知らせる (X68000 が送り直す)
            } else {
                const int off = -first; // このセグメントのうち、もう受け取ってある長さ (0 以上、dlen 以下)
                int take = dlen - off;
                const int room = kBufSize - (int)c->in.size();
                // FIN もシーケンス番号を 1 つ使う。データを全部受け取って、まだウィンドウに 1 つ分の残りがあるときだけ
                // FIN を受け取る (データがウィンドウをちょうど埋めたときと、ウィンドウが 0 のときの FIN はウィンドウの外。
                // ACK せずに置いておけば、ウィンドウが開いたあとに X68000 が送り直す)
                const bool finFits = take < room;
                if (take > room) take = room;
                if (c->guestFin) take = 0;
                c->in.insert(c->in.end(), data + off, data + off + take);
                c->rcvNxt += (uint32_t)take;
                if ((flags & FIN) && finFits && !c->guestFin) {
                    c->rcvNxt++;
                    c->guestFin = true;
                }
                flushIn(*c);
                if (c->dead) return;
                ackOut(*c);
            }
        }
        flushOut(*c);
        finish(*c);
    }

    void tcpOpen(const uint8_t* mac, uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, uint32_t seq,
                 unsigned wnd, const uint8_t* p, int hl) {
        sockaddr_in sa;
        Socket fd = kNoSocket;
        if (mapDst(dst, dport, sa)) fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd == kNoSocket) {
            tcpOut(mac, dst, dport, src, sport, 0, seq + 1, RST | ACK, 0, nullptr, 0, false);
            return;
        }
        int one = 1;
        const bool ready = setupSocket(fd);
        if (ready) setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
        if (ready) tcpConnects++;
        const int r = ready ? connect(fd, (sockaddr*)&sa, sizeof sa) : -1;
        if (!ready || (r != 0 && !connectPending())) {
            closeSocket(fd);
            tcpOut(mac, dst, dport, src, sport, 0, seq + 1, RST | ACK, 0, nullptr, 0, false);
            return;
        }
        size_t live = 0;
        Tcp* oldest = nullptr;
        for (Tcp& x : tcps) {
            if (x.dead) continue;
            live++;
            if (!oldest || x.last < oldest->last) oldest = &x;
        }
        if (live >= kMaxTcp) reset(*oldest);

        tcps.push_back(Tcp());
        Tcp& c = tcps.back();
        memcpy(c.mac, mac, 6);
        c.gip = src;
        c.gport = sport;
        c.dip = dst;
        c.dport = dport;
        c.fd = fd;
        c.rcvNxt = seq + 1;
        c.guestWnd = wnd;
        c.last = now;
        for (int i = 20; i + 1 < hl;) { // MSS のオプション
            const int kind = p[i];
            if (kind == 0) break;
            if (kind == 1) {
                i++;
                continue;
            }
            const int l = p[i + 1];
            if (l < 2 || i + l > hl) break;
            if (kind == 2 && l == 4) c.mss = get16(p + i + 2);
            i += l;
        }
        if (c.mss > kOurMss) c.mss = kOurMss;
        if (c.mss == 0) c.mss = kDefaultMss; // 0 は正しくない値。小さい値は、相手が受け取れる大きさなので切り上げない
        // 最初の順序番号。接続ごとに変える (時刻と、接続を数えた値から)
        issSeed += 0x00010000 + (uint32_t)(now * 250);
        c.iss = issSeed;
        if (cfg.firstIss) {
            c.iss = cfg.firstIss;
            cfg.firstIss = 0;
        }
        c.sndUna = c.sndNxt = c.sndMax = c.iss;
        if (r == 0) connected(c);
    }

    // ホストの connect() が終わった。X68000 に SYN+ACK を返す
    void connected(Tcp& c) {
        c.state = Tcp::SYN_RCVD;
        segOut(c, c.iss, SYN | ACK, nullptr, 0);
        c.sndNxt = c.sndMax = c.iss + 1;
        armRto(c);
    }

    // in をホストのソケットに書く
    void flushIn(Tcp& c) {
        if (holdHostWrites) return;
        while (!c.in.empty()) {
            const auto n = sendSocket(c.fd, c.in.data(), c.in.size());
            if (n > 0) {
                c.in.erase(c.in.begin(), c.in.begin() + n);
                c.last = now; // ホストの相手が受け取っている間は、やり取りがあると数える
            } else if (n < 0 && wouldBlock()) break;
            else {
                reset(c);
                return;
            }
        }
        if (c.in.empty() && c.guestFin && !c.shutWr) {
            shutdown(c.fd, kShutdownWrite);
            c.shutWr = true;
        }
    }

    // out のまだ送っていない分を、X68000 のウィンドウに入るだけ送る。送り終えて、ホストの相手が閉じていれば FIN を送る
    void flushOut(Tcp& c) {
        if (c.dead || c.state != Tcp::ESTABLISHED) return;
        while (queue.size() < kTcpQueueRoom) {
            const int flight = seqDiff(c.sndNxt, c.sndUna);
            const int outLen = (int)c.out.size();
            const int sent = flight < outLen ? flight : outLen;
            const int avail = outLen - sent;
            const int wnd = (int)c.guestWnd - flight;
            const bool finDue = avail == 0 && c.hostEof && !c.finSent;
            if ((avail > 0 || finDue) && c.guestWnd == 0 && flight == 0) {
                // ウィンドウが 0: 開いたという知らせが届かなかったときのために、kProbeMs ごとに 1 バイト (残りが FIN だけなら
                // FIN) を送って確かめる (RFC 793 の 3.7 節)。ウィンドウの外なので、X68000 は捨てて ACK を返す。sndNxt は
                // 進めない (送り直しの対象にせず、次の確かめも ACK も、X68000 が待っている番号 sndUna から送る)。X68000 が
                // 受け取ったときは、その ACK を受け付けるよう sndMax だけ進める
                c.rtoAt = 0; // 送ったものは全部 ACK されている。確かめは probeAt で送る (開いたあとの送り直しで RTO を掛け直す)
                if (!c.probeAt) c.probeAt = now + kProbeMs;
                if (now < c.probeAt) break;
                c.probeAt = now + kProbeMs;
                if (avail > 0) segOut(c, c.sndNxt, ACK, c.out.data() + sent, 1);
                else segOut(c, c.sndNxt, FIN | ACK, nullptr, 0);
                if (seqDiff(c.sndNxt + 1, c.sndMax) > 0) c.sndMax = c.sndNxt + 1;
                break;
            }
            int n = avail < c.mss ? avail : c.mss;
            if (n > wnd) n = wnd;
            if (n > 0) {
                segOut(c, c.sndNxt, (uint8_t)(ACK | (n == avail ? PSH : 0)), c.out.data() + sent, n);
                c.sndNxt += (uint32_t)n;
            } else if (finDue && wnd > 0) { // FIN も順序番号を 1 つ使うので、X68000 のウィンドウに入るときだけ送る
                segOut(c, c.sndNxt, FIN | ACK, nullptr, 0);
                c.finSent = true;
                c.sndNxt++;
            } else break;
            if (seqDiff(c.sndNxt, c.sndMax) > 0) c.sndMax = c.sndNxt;
            if (!c.rtoAt) armRto(c);
        }
    }

    // 両方の向きが閉じ終わったら接続を消す
    void finish(Tcp& c) {
        if (c.dead || !c.finAcked || !c.guestFin || !c.in.empty()) return;
        while (!closed.empty() && (closed.size() >= kMaxTcp || now - closed.front().at >= kTimeWaitMs)) closed.pop_front();
        Closed k;
        memcpy(k.mac, c.mac, 6);
        k.gip = c.gip, k.dip = c.dip, k.gport = c.gport, k.dport = c.dport;
        k.sndNxt = c.sndNxt, k.rcvNxt = c.rcvNxt, k.at = now;
        closed.push_back(k);
        kill(c);
    }

    // ホストのソケットから out に読む
    void tcpRead(Tcp& c) {
        uint8_t buf[4096];
        while (!c.hostEof && (int)c.out.size() < kBufSize) {
            size_t want = (size_t)(kBufSize - (int)c.out.size());
            if (want > sizeof buf) want = sizeof buf;
            const auto n = recvSocket(c.fd, buf, want);
            if (n > 0) {
                c.out.insert(c.out.end(), buf, buf + n);
                c.last = now;
            } else if (n == 0) {
                c.hostEof = true;
                c.last = now; // 片方が閉じたあとの期限 (kTcpClosingIdleMs) は、ここから数える
            }
            else if (wouldBlock()) break;
            else {
                reset(c); // ホストの相手が RST で切った
                return;
            }
        }
        flushOut(c);
    }

    // やり取りのない期限が過ぎていれば、X68000 に RST を送って閉じる
    bool expireTcp(Tcp& c) {
        if (c.dead) return true;
        const Ms idle = c.state != Tcp::ESTABLISHED ? kTcpOpenIdleMs
                        : (c.hostEof || c.guestFin) ? kTcpClosingIdleMs
                                                    : (Ms)cfg.tcpIdleMs;
        if (now - c.last <= idle) return false;
        reset(c);
        return true;
    }

    // 期限の過ぎた接続を閉じる。ホストや X68000 から届いたものを扱う前に呼び、X68000 を止めていた間に過ぎた接続を
    // 使い直さない
    void expireTcps() {
        for (Tcp& c : tcps) expireTcp(c);
        sweep();
    }

    void tcpTimers(Tcp& c) {
        if (expireTcp(c)) return;
        if (c.rtoAt && now >= c.rtoAt && queue.size() >= kTcpQueueRoom) {
            c.rtoAt = now + 10; // X68000 へのフレームの列が詰まっていて送り直せない。回数は数えずに待つ
        } else if (c.rtoAt && now >= c.rtoAt) {
            // X68000 がウィンドウを 0 と知らせている間は、ACK を返しているので相手は生きている (回数では切らない)
            if (c.state == Tcp::ESTABLISHED && c.guestWnd == 0) c.retries = 0;
            if (++c.retries > kMaxRetries) {
                reset(c);
                return;
            }
            c.rto = c.rto * 2 > kMaxRtoMs ? kMaxRtoMs : c.rto * 2;
            c.rtoAt = now + c.rto;
            if (c.state == Tcp::SYN_RCVD) segOut(c, c.iss, SYN | ACK, nullptr, 0);
            else {
                // ACK されたところから送り直す (FIN も)
                c.sndNxt = c.sndUna;
                if (!c.finAcked) c.finSent = false;
                flushOut(c);
            }
        } else if (c.probeAt && now >= c.probeAt) flushOut(c);
    }

    // ホストのソケットを待たずに見て、届いたものを X68000 へのフレームにする。時間で動くものも進める
    // 使わないまま cfg.udpIdleMs たった UDP の組を閉じる
    void expireUdp() {
        for (auto it = udps.begin(); it != udps.end();) {
            if (now - it->last > (Ms)cfg.udpIdleMs) {
                dropQueued(17, it->gip, it->gport, it->dip, it->dport);
                closeSocket(it->fd);
                it = udps.erase(it);
            } else ++it;
        }
    }

    void pump() {
        now = nowMs();
        lastPump = now;
        expireUdp(); // 先に閉じる。期限の過ぎた組や接続に届いていたものは X68000 に渡さない
        expireTcps();
        std::vector<PollFd> fds;
        std::vector<Tcp*> owners; // fds と同じ並び。UDP は nullptr
        std::vector<Udp*> udpOwners;
        for (Tcp& c : tcps) {
            if (c.dead) continue;
            short ev = 0;
            if (c.state == Tcp::CONNECTING) ev = POLLOUT;
            else if (c.state == Tcp::ESTABLISHED) {
                if (!c.hostEof && (int)c.out.size() < kBufSize) ev |= POLLIN;
                if (!c.in.empty() && !holdHostWrites) ev |= POLLOUT;
            }
            if (!ev) continue;
            fds.push_back({c.fd, ev, 0});
            owners.push_back(&c);
            udpOwners.push_back(nullptr);
        }
        for (Udp& u : udps) {
            fds.push_back({u.fd, POLLIN, 0});
            owners.push_back(nullptr);
            udpOwners.push_back(&u);
        }
        if (!fds.empty() && pollSockets(fds.data(), (int)fds.size()) > 0) {
            for (size_t i = 0; i < fds.size(); i++) {
                if (!fds[i].revents) continue;
                if (udpOwners[i]) {
                    udpPump(*udpOwners[i]);
                    continue;
                }
                Tcp& c = *owners[i];
                if (c.dead) continue;
                if (c.state == Tcp::CONNECTING) {
                    int err = 0;
                    socklen_t l = sizeof err;
                    if (getsockopt(c.fd, SOL_SOCKET, SO_ERROR, (char*)&err, &l) < 0 || err) reset(c); // つながらなかった
                    else connected(c);
                    continue;
                }
                if (!c.in.empty()) {
                    const unsigned before = rcvWnd(c);
                    flushIn(c);
                    if (c.dead) continue;
                    // ウィンドウが 1 セグメントより狭かったのが広がったら、X68000 に知らせる
                    if (before < (unsigned)kOurMss && rcvWnd(c) >= (unsigned)kOurMss) ackOut(c);
                }
                if (fds[i].events & POLLIN) tcpRead(c);
                finish(c);
            }
        }
        for (Tcp& c : tcps) {
            // X68000 へのフレームの列が詰まって送れなかった分を続ける
            if (!c.dead && c.state == Tcp::ESTABLISHED && (!c.out.empty() || c.hostEof)) flushOut(c);
            tcpTimers(c);
        }
        sweep();
    }
};

HostNat::HostNat() : HostNat(Config()) {}

HostNat::HostNat(const Config& config) : impl_(new Impl) {
    impl_->cfg = config;
    impl_->dns = config.dnsAddr ? config.dnsAddr : hostDns();
    impl_->now = nowMs();
}

HostNat::~HostNat() { delete impl_; }

int HostNat::startError() const { return impl_->net.error; }

void HostNat::send(const uint8_t* f, int len) {
    if (len < MIN_FRAME || len > MAX_FRAME) return;
    // ゲートウェイ宛てとブロードキャストだけを見る (ほかの MAC アドレスの機械はいない)
    if (memcmp(f, GATEWAY_MAC, 6) != 0 && memcmp(f, kBroadcastMac, 6) != 0) return;
    impl_->now = nowMs();
    const unsigned type = get16(f + 12);
    if (type == 0x0806) impl_->arp(f, len);
    else if (type == 0x0800) impl_->ipv4(f, len);
    impl_->sweep();
}

int HostNat::receive(uint8_t* buf, int cap) {
    // X68000 の 1 ラスタごとに呼ばれるので、ホストのソケットを見るのは 1ms に 1 回までにする
    if (nowMs() != impl_->lastPump) impl_->pump();
    if (impl_->queue.empty()) return 0;
    std::vector<uint8_t>& f = impl_->queue.front();
    int len = (int)f.size();
    if (len > cap) len = 0;
    else memcpy(buf, f.data(), (size_t)len);
    impl_->queue.pop_front();
    return len;
}

void HostNat::reset() {
    for (Tcp& c : impl_->tcps)
        if (c.fd != kNoSocket) closeSocket(c.fd);
    for (Udp& u : impl_->udps) closeSocket(u.fd);
    impl_->tcps.clear();
    impl_->udps.clear();
    impl_->closed.clear();
    impl_->queue.clear();
}

void HostNat::holdHostWrites(bool hold) { impl_->holdHostWrites = hold; }

void HostNat::ageTcpForTest(unsigned ms) {
    for (Tcp& c : impl_->tcps) c.last -= (Ms)ms;
}

uint32_t HostNat::dnsAddr() const { return impl_->dns; }

int HostNat::tcpCount() const {
    int n = 0;
    for (const Tcp& c : impl_->tcps)
        if (!c.dead) n++;
    return n;
}

int HostNat::udpCount() const { return (int)impl_->udps.size(); }

unsigned HostNat::udpOpenedForTest() const { return impl_->udpOpened; }

unsigned HostNat::tcpConnectsForTest() const { return impl_->tcpConnects; }

int HostNat::queuedForTest() const { return (int)impl_->queue.size(); }

unsigned HostNat::hostPortForTest(unsigned guestPort) const {
    for (const Tcp& c : impl_->tcps) {
        if (c.dead || c.gport != guestPort || c.fd == kNoSocket) continue;
        sockaddr_in a = {};
        socklen_t l = sizeof a;
        if (getsockname(c.fd, (sockaddr*)&a, &l) == 0) return ntohs(a.sin_port);
    }
    return 0;
}
