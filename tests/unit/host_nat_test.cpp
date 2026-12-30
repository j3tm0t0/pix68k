// ホスト版の Neptune-X の NAT (host/host_nat.cpp) のテスト。X68000 が出すはずのイーサネットのフレームを作って渡し、
// 返ってくるフレームと、127.0.0.1 に立てた相手 (UDP の DNS の代わり、TCP の待ち受け) に届くものを確かめる。
// 外のネットワークは使わない。ポートは空いているものを OS にもらう。
// チェックサムは、NAT のコードを使わずにここで計算して確かめる
#include "host_nat.h"
#include "test_check.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#endif
#include <string.h>
#include <unistd.h>
#include <algorithm>

#include <chrono>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include "host_nat_test_win.h"
#else
using Sock = int;
constexpr Sock kNoSock = -1;
#endif

namespace {

using Clock = std::chrono::steady_clock;
using Bytes = std::vector<uint8_t>;

const uint8_t kGuestMac[6] = {0x02, 0x68, 0x6b, 0x00, 0x00, 0x01};
const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
constexpr uint32_t kGuest = HostNat::GUEST_IP, kGw = HostNat::GATEWAY_IP, kDns = HostNat::DNS_IP;
enum : uint8_t { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

unsigned rd16(const uint8_t* p) { return (unsigned)p[0] << 8 | p[1]; }
uint32_t rd32(const uint8_t* p) { return (uint32_t)rd16(p) << 16 | rd16(p + 2); }
void add16(Bytes& b, unsigned v) {
    b.push_back((uint8_t)(v >> 8));
    b.push_back((uint8_t)v);
}
void add32(Bytes& b, uint32_t v) {
    add16(b, v >> 16);
    add16(b, v & 0xffff);
}
void addBytes(Bytes& b, const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }

// 1 の補数の和を、バイトの列をつないだものについて求める (正しければ 0 になる)
uint16_t onesSum(const Bytes& b) {
    uint32_t s = 0;
    for (size_t i = 0; i < b.size(); i++) s += i & 1 ? b[i] : (uint32_t)b[i] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return (uint16_t)(~s & 0xffff);
}

// X68000 が出す IP のフレーム。proto のデータ payload を包む。短ければ 60 バイトまで 0 で埋める (実機の送信と同じ)
Bytes ipFrame(const uint8_t* dstMac, uint32_t src, uint32_t dst, int proto, const Bytes& payload) {
    Bytes ip;
    add16(ip, 0x4500);
    add16(ip, (unsigned)(20 + payload.size()));
    add16(ip, 0x1234);
    add16(ip, 0);
    ip.push_back(64);
    ip.push_back((uint8_t)proto);
    add16(ip, 0);
    add32(ip, src);
    add32(ip, dst);
    const uint16_t sum = onesSum(ip);
    ip[10] = (uint8_t)(sum >> 8);
    ip[11] = (uint8_t)sum;
    Bytes f;
    addBytes(f, dstMac, 6);
    addBytes(f, kGuestMac, 6);
    add16(f, 0x0800);
    addBytes(f, ip.data(), ip.size());
    addBytes(f, payload.data(), payload.size());
    while (f.size() < 60) f.push_back(0);
    return f;
}

Bytes pseudo(uint32_t src, uint32_t dst, int proto, size_t len) {
    Bytes p;
    add32(p, src);
    add32(p, dst);
    add16(p, (unsigned)proto);
    add16(p, (unsigned)len);
    return p;
}

Bytes udpFrame(const uint8_t* dstMac, uint32_t src, unsigned sport, uint32_t dst, unsigned dport, const Bytes& data) {
    Bytes u;
    add16(u, sport);
    add16(u, dport);
    add16(u, (unsigned)(8 + data.size()));
    add16(u, 0);
    addBytes(u, data.data(), data.size());
    Bytes all = pseudo(src, dst, 17, u.size());
    addBytes(all, u.data(), u.size());
    const uint16_t sum = onesSum(all);
    u[6] = (uint8_t)(sum >> 8);
    u[7] = (uint8_t)sum;
    return ipFrame(dstMac, src, dst, 17, u);
}

Bytes tcpFrame(uint32_t dst, unsigned sport, unsigned dport, uint32_t seq, uint32_t ack, int flags, unsigned wnd,
               const std::string& data, int mss = 0) {
    Bytes t;
    add16(t, sport);
    add16(t, dport);
    add32(t, seq);
    add32(t, ack);
    t.push_back(mss ? 0x60 : 0x50);
    t.push_back((uint8_t)flags);
    add16(t, wnd);
    add16(t, 0);
    add16(t, 0);
    if (mss) {
        t.push_back(2);
        t.push_back(4);
        add16(t, (unsigned)mss);
    }
    addBytes(t, data.data(), data.size());
    Bytes all = pseudo(kGuest, dst, 6, t.size());
    addBytes(all, t.data(), t.size());
    const uint16_t sum = onesSum(all);
    t[16] = (uint8_t)(sum >> 8);
    t[17] = (uint8_t)sum;
    return ipFrame(HostNat::GATEWAY_MAC, kGuest, dst, 6, t);
}

void sendFrame(HostNat& nat, const Bytes& f) { nat.send(f.data(), (int)f.size()); }

// フレームが返るまで ms ミリ秒まで待つ (X68000 がラスタごとに receive() を呼ぶのと同じに、繰り返し呼ぶ)。なければ空
Bytes waitFrame(HostNat& nat, int ms = 3000) {
    uint8_t buf[2048];
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    do {
        const int n = nat.receive(buf, (int)sizeof buf);
        if (n > 0) return Bytes(buf, buf + n);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    } while (Clock::now() < end);
    return Bytes();
}
// ms ミリ秒の間、フレームが返らないことを確かめる
bool noFrame(HostNat& nat, int ms = 100) { return waitFrame(nat, ms).empty(); }

// 返ってきた IP のフレーム
struct Ip {
    bool ok = false; // 形とチェックサムが正しい
    int proto = 0;
    uint32_t src = 0, dst = 0;
    Bytes payload;   // IP のデータ (IP の長さから取る。フレームの後ろの詰め物は含めない)
    uint8_t dstMac[6] = {};
};
Ip parseIp(const Bytes& f) {
    Ip r;
    if (f.size() < 60 || rd16(&f[12]) != 0x0800 || f[14] != 0x45) return r;
    if (memcmp(&f[6], HostNat::GATEWAY_MAC, 6) != 0) return r;
    memcpy(r.dstMac, &f[0], 6);
    const size_t total = rd16(&f[16]);
    if (total < 20 || 14 + total > f.size()) return r;
    if (onesSum(Bytes(f.begin() + 14, f.begin() + 34)) != 0) return r;
    r.proto = f[23];
    r.src = rd32(&f[26]);
    r.dst = rd32(&f[30]);
    r.payload.assign(f.begin() + 34, f.begin() + 14 + (long)total);
    Bytes all = pseudo(r.src, r.dst, r.proto, r.payload.size());
    addBytes(all, r.payload.data(), r.payload.size());
    if (r.proto == 1) r.ok = onesSum(r.payload) == 0;
    else r.ok = onesSum(all) == 0; // TCP と UDP は擬似ヘッダも足す
    return r;
}

struct Seg {
    bool ok = false;
    unsigned sport = 0, dport = 0, wnd = 0;
    uint32_t seq = 0, ack = 0, src = 0;
    int flags = 0, mss = 0;
    std::string data;
};
Seg parseTcp(const Bytes& f) {
    Seg s;
    const Ip ip = parseIp(f);
    if (!ip.ok || ip.proto != 6 || ip.dst != kGuest || ip.payload.size() < 20) return s;
    if (memcmp(ip.dstMac, kGuestMac, 6) != 0) return s;
    const uint8_t* t = ip.payload.data();
    const size_t hl = (size_t)(t[12] >> 4) * 4;
    if (hl < 20 || hl > ip.payload.size()) return s;
    s.src = ip.src;
    s.sport = rd16(t);
    s.dport = rd16(t + 2);
    s.seq = rd32(t + 4);
    s.ack = rd32(t + 8);
    s.flags = t[13];
    s.wnd = rd16(t + 14);
    if (hl == 24 && t[20] == 2 && t[21] == 4) s.mss = (int)rd16(t + 22);
    s.data.assign((const char*)t + hl, ip.payload.size() - hl);
    s.ok = true;
    return s;
}
Seg waitTcp(HostNat& nat, int ms = 3000) { return parseTcp(waitFrame(nat, ms)); }
// 順序番号が seq で、データか FIN のあるセグメントを待つ。ほかのもの (機械が重くて ACK が遅れたときの送り直しなど) は捨てる
Seg waitData(HostNat& nat, uint32_t seq) {
    const auto end = Clock::now() + std::chrono::seconds(5);
    while (Clock::now() < end) {
        const Seg s = waitTcp(nat, 1000);
        if (s.ok && s.seq == seq && (!s.data.empty() || (s.flags & FIN))) return s;
    }
    return Seg();
}

// 127.0.0.1 の空いているポートに開いたソケット (type は SOCK_DGRAM か SOCK_STREAM)。port にポートを返す
Sock localSocket(int type, unsigned& port) {
    const Sock fd = socket(AF_INET, type, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t l = sizeof a;
    if (fd == kNoSock || bind(fd, (sockaddr*)&a, sizeof a) < 0 || getsockname(fd, (sockaddr*)&a, &l) < 0) return kNoSock;
    if (type == SOCK_STREAM && listen(fd, 4) < 0) return kNoSock;
    port = ntohs(a.sin_port);
    return fd;
}
bool readable(Sock fd, int ms = 3000) {
    pollfd p = {fd, POLLIN, 0};
    return poll(&p, 1, ms) > 0;
}
// 待ち受けに来た接続のうち、ホストの側のポートが hostPort のもの (NAT の接続) を受け取る。待ち受けの列に知らない
// 接続が先に並んでいても、取り違えない (取り違えると、試験がホストの側で閉じたり送ったりする相手がずれる。CI の
// 機械で起きた)。知らない接続は、相手のポートを stderr に出して閉じる
Sock acceptPort(Sock listener, unsigned hostPort) {
    auto peerPort = [](Sock fd) -> unsigned {
        sockaddr_in a = {};
        socklen_t l = sizeof a;
        return getpeername(fd, (sockaddr*)&a, &l) == 0 ? ntohs(a.sin_port) : 0;
    };
    const auto end = Clock::now() + std::chrono::seconds(3);
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        if (left <= 0 || !readable(listener, (int)left)) break;
        const Sock fd = accept(listener, nullptr, nullptr);
        if (fd == kNoSock) break;
        const unsigned peer = peerPort(fd);
        if (peer == hostPort) return fd;
        fprintf(stderr, "  acceptPort: ホストのポート %u の接続より先に、ポート %u からの接続が来た (閉じる)\n", hostPort,
                peer);
        close(fd);
    }
    const bool arrived = false; // 3 秒待っても、NAT の接続が待ち受けに来なかった
    CHECK_EQ(arrived, true);
    return kNoSock;
}
// NAT が X68000 のポート guestPort のためにつないだ接続を受け取る
Sock acceptFor(HostNat& nat, Sock listener, unsigned guestPort) {
    const unsigned hostPort = nat.hostPortForTest(guestPort);
    CHECK_EQ(hostPort != 0, true); // NAT の接続が生きているときに呼ぶ
    return acceptPort(listener, hostPort);
}
// NAT を動かしながら、fd から n バイト読む (届かなくなって 3 秒たてば、そこまでを返す)。相手が閉じたら eof を true にする
std::string readHost(HostNat& nat, Sock fd, size_t n, bool* eof = nullptr, std::vector<Bytes>* seen = nullptr) {
    std::string got;
    uint8_t dummy[2048];
    auto last = Clock::now();
    if (eof) *eof = false;
    while (got.size() < n && Clock::now() - last < std::chrono::seconds(3)) {
        const int fl = nat.receive(dummy, (int)sizeof dummy); // 返事 (ACK) は捨てるか、seen に入れる
        if (fl > 0 && seen) seen->push_back(Bytes(dummy, dummy + fl));
        if (!readable(fd, 1)) continue;
        char buf[4096];
        const ssize_t r = recv(fd, buf, n - got.size() < sizeof buf ? n - got.size() : sizeof buf, 0);
        if (r == 0) {
            if (eof) *eof = true;
            break;
        }
        if (r > 0) {
            got.append(buf, (size_t)r);
            last = Clock::now();
        }
    }
    return got;
}

// ARP の問い合わせ (X68000 から)
Bytes arpRequest(uint32_t sender, uint32_t target) {
    Bytes f;
    addBytes(f, kBroadcast, 6);
    addBytes(f, kGuestMac, 6);
    add16(f, 0x0806);
    add16(f, 1);
    add16(f, 0x0800);
    f.push_back(6);
    f.push_back(4);
    add16(f, 1);
    addBytes(f, kGuestMac, 6);
    add32(f, sender);
    f.insert(f.end(), 6, 0);
    add32(f, target);
    while (f.size() < 60) f.push_back(0);
    return f;
}

void testArp() {
    HostNat nat;
    auto request = arpRequest;
    for (uint32_t target : {kGw, kDns}) {
        sendFrame(nat, request(kGuest, target));
        const Bytes r = waitFrame(nat);
        CHECK_EQ(r.size(), 60);
        if (r.size() != 60) continue;
        CHECK_EQ(memcmp(&r[0], kGuestMac, 6), 0);
        CHECK_EQ(memcmp(&r[6], HostNat::GATEWAY_MAC, 6), 0);
        CHECK_EQ(rd16(&r[12]), 0x0806);
        CHECK_EQ(rd16(&r[20]), 2); // 応答
        CHECK_EQ(memcmp(&r[22], HostNat::GATEWAY_MAC, 6), 0);
        CHECK_EQ(rd32(&r[28]), target);
        CHECK_EQ(memcmp(&r[32], kGuestMac, 6), 0);
        CHECK_EQ(rd32(&r[38]), kGuest);
    }
    // いない機械、X68000 自身のアドレス (重なりの確認、自分のアドレスの知らせ) には答えない
    sendFrame(nat, request(kGuest, 0x0a000263));
    sendFrame(nat, request(0, kGuest));
    sendFrame(nat, request(kGuest, kGuest));
    CHECK_EQ(noFrame(nat), true);
}

void testIcmp() {
    HostNat nat;
    auto echo = [](size_t dataLen) {
        Bytes p = {8, 0, 0, 0, 0x12, 0x34, 0x00, 0x07};
        for (size_t i = 0; i < dataLen; i++) p.push_back((uint8_t)(i * 7));
        const uint16_t sum = onesSum(p);
        p[2] = (uint8_t)(sum >> 8);
        p[3] = (uint8_t)sum;
        return p;
    };
    for (size_t dataLen : {(size_t)3, (size_t)56, (size_t)1472}) { // 奇数の長さ、普通の ping、1 フレームに入る最大
        const Bytes req = echo(dataLen);
        sendFrame(nat, ipFrame(HostNat::GATEWAY_MAC, kGuest, kGw, 1, req));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.proto, 1);
        CHECK_EQ(r.src, kGw);
        CHECK_EQ(r.dst, kGuest);
        CHECK_EQ(r.payload.size(), req.size());
        if (r.payload.size() != req.size()) continue;
        CHECK_EQ(r.payload[0], 0); // echo reply
        CHECK_EQ(memcmp(&r.payload[4], &req[4], req.size() - 4), 0);
    }
    sendFrame(nat, ipFrame(HostNat::GATEWAY_MAC, kGuest, kDns, 1, echo(8)));
    CHECK_EQ(parseIp(waitFrame(nat)).src, kDns);
    // 外への ping は通さない。分割したパケットも扱わない
    sendFrame(nat, ipFrame(HostNat::GATEWAY_MAC, kGuest, 0xc0000201, 1, echo(8)));
    // MF を立てたものと、オフセットが 0 でないもの。ヘッダのチェックサムは直し、分割の検査で捨てることを見る
    for (const uint16_t fragField : {(uint16_t)0x2000, (uint16_t)0x0001}) {
        Bytes frag = ipFrame(HostNat::GATEWAY_MAC, kGuest, kGw, 1, echo(8));
        frag[20] = (uint8_t)(fragField >> 8);
        frag[21] = (uint8_t)fragField;
        frag[24] = frag[25] = 0;
        const uint16_t sum = onesSum(Bytes(frag.begin() + 14, frag.begin() + 34));
        frag[24] = (uint8_t)(sum >> 8);
        frag[25] = (uint8_t)sum;
        sendFrame(nat, frag);
        CHECK_EQ(noFrame(nat), true);
    }
    // 同じ作りで分割していなければ答える (上の 2 つが、作り方の誤りで捨てられたのではないこと)
    Bytes whole = ipFrame(HostNat::GATEWAY_MAC, kGuest, kGw, 1, echo(8));
    whole[24] = whole[25] = 0;
    const uint16_t wsum = onesSum(Bytes(whole.begin() + 14, whole.begin() + 34));
    whole[24] = (uint8_t)(wsum >> 8);
    whole[25] = (uint8_t)wsum;
    sendFrame(nat, whole);
    CHECK_EQ(parseIp(waitFrame(nat)).src, kGw);
}

// DHCP のメッセージ (type は 53 番のオプションの値)。requested が 0 でなければ 50 番のオプションに入れる
Bytes dhcpMessage(int type, uint32_t requested, bool broadcastFlag) {
    Bytes d(240, 0);
    d[0] = 1;
    d[1] = 1;
    d[2] = 6;
    d[4] = 0xde;
    d[5] = 0xad;
    d[6] = 0xbe;
    d[7] = 0xef;
    if (broadcastFlag) d[10] = 0x80;
    memcpy(&d[28], kGuestMac, 6);
    d[236] = 0x63;
    d[237] = 0x82;
    d[238] = 0x53;
    d[239] = 0x63;
    d.push_back(53);
    d.push_back(1);
    d.push_back((uint8_t)type);
    if (requested) {
        d.push_back(50);
        d.push_back(4);
        add32(d, requested);
    }
    d.push_back(255);
    return d;
}
// DHCP の応答から code のオプションを探す (4 バイトまでの値)。なければ -1
long long dhcpOption(const Bytes& d, int code) {
    for (size_t i = 240; i + 1 < d.size();) {
        if (d[i] == 255) break;
        if (d[i] == 0) {
            i++;
            continue;
        }
        const size_t l = d[i + 1];
        if (i + 2 + l > d.size()) break;
        if (d[i] == code) {
            long long v = 0;
            for (size_t k = 0; k < l; k++) v = v << 8 | d[i + 2 + k];
            return v;
        }
        i += 2 + l;
    }
    return -1;
}

void testDhcp() {
    HostNat nat;
    struct Case {
        int type;
        uint32_t requested;
        bool broadcastFlag;
        int wantType;
    } cases[] = {{1, 0, false, 2}, {3, kGuest, false, 5}, {1, 0, true, 2}, {3, 0x0a000263, false, 6}};
    for (const Case& c : cases) {
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, dhcpMessage(c.type, c.requested, c.broadcastFlag)));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.proto, 17);
        CHECK_EQ(r.src, kGw);
        const bool nak = c.wantType == 6;
        // 頼まれたときと NAK はブロードキャスト、それ以外は配るアドレスへ (RFC 2131 の 4.1 節)
        CHECK_EQ(r.dst, c.broadcastFlag || nak ? 0xffffffffu : kGuest);
        if (!r.ok || r.payload.size() < 8 + 240) continue;
        CHECK_EQ(memcmp(r.dstMac, c.broadcastFlag || nak ? kBroadcast : kGuestMac, 6), 0);
        CHECK_EQ(rd16(&r.payload[0]), 67);
        CHECK_EQ(rd16(&r.payload[2]), 68);
        const Bytes d(r.payload.begin() + 8, r.payload.end());
        CHECK_EQ(d.size() >= 300, true); // BOOTP の最小の長さ
        CHECK_EQ(d[0], 2);
        CHECK_EQ(rd32(&d[4]), 0xdeadbeef);
        CHECK_EQ(memcmp(&d[28], kGuestMac, 6), 0);
        CHECK_EQ(rd32(&d[16]), nak ? 0 : kGuest); // yiaddr
        CHECK_EQ(dhcpOption(d, 53), c.wantType);
        CHECK_EQ(dhcpOption(d, 54), kGw);
        CHECK_EQ(dhcpOption(d, 1), nak ? -1 : (long long)HostNat::NETMASK);
        CHECK_EQ(dhcpOption(d, 3), nak ? -1 : (long long)kGw);
        CHECK_EQ(dhcpOption(d, 6), nak ? -1 : (long long)kDns);
        CHECK_EQ(dhcpOption(d, 51) > 0, !nak);
    }
    // 貸したアドレスを持っている相手 (ciaddr) の延長の REQUEST: ブロードキャストを頼んでも、ciaddr へ送る
    for (const bool bflag : {false, true}) {
        Bytes msg = dhcpMessage(3, 0, bflag);
        msg[12] = 10, msg[13] = 0, msg[14] = 2, msg[15] = 15; // ciaddr = 10.0.2.15
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 68, kGw, 67, msg));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.dst, kGuest);
        CHECK_EQ(memcmp(r.dstMac, kGuestMac, 6), 0);
        if (!r.ok || r.payload.size() < 8 + 240) continue;
        const Bytes d(r.payload.begin() + 8, r.payload.end());
        CHECK_EQ(dhcpOption(d, 53), 5);
        CHECK_EQ(rd32(&d[12]), kGuest); // ciaddr は REQUEST の値
        CHECK_EQ(rd32(&d[16]), kGuest); // yiaddr
    }
    // INFORM (アドレスは自分で決めた相手が、ほかの設定だけ聞く): ACK を ciaddr へ。アドレスと貸す時間は入れない
    {
        Bytes msg = dhcpMessage(8, 0, false);
        msg[12] = 10, msg[13] = 0, msg[14] = 2, msg[15] = 15;
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 68, kGw, 67, msg));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.dst, kGuest);
        if (r.ok && r.payload.size() >= 8 + 240) {
            const Bytes d(r.payload.begin() + 8, r.payload.end());
            CHECK_EQ(dhcpOption(d, 53), 5);
            CHECK_EQ(rd32(&d[12]), kGuest);
            CHECK_EQ(rd32(&d[16]), 0);
            CHECK_EQ(dhcpOption(d, 51), -1);
            CHECK_EQ(dhcpOption(d, 3), (long long)kGw);
        }
    }
    // 61 番 (Client Identifier) は、答えにそのまま入れる (RFC 6842)。OFFER、ACK、NAK のどれでも
    for (const int type : {1, 3}) {
        for (const uint32_t req : {kGuest, 0x0a000263u}) {
            if (type == 1 && req != kGuest) continue;
            Bytes msg = dhcpMessage(type, type == 3 ? req : 0, true);
            msg.pop_back();
            msg.push_back(61);
            const long idAt = (long)msg.size() + 1;
            msg.push_back(200); // 長いもの (前の 300 バイトの作りでは入らない)
            for (int k = 0; k < 200; k++) msg.push_back((uint8_t)(k * 7 + 1));
            msg.push_back(255);
            sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
            const Ip r = parseIp(waitFrame(nat));
            CHECK_EQ(r.ok, true);
            if (!r.ok || r.payload.size() < 8 + 240) continue;
            const Bytes d(r.payload.begin() + 8, r.payload.end());
            bool found = false;
            for (size_t i = 240; i + 1 < d.size() && d[i] != 255;) {
                if (d[i] == 0) {
                    i++;
                    continue;
                }
                if (d[i] == 61 && d[i + 1] == 200 && i + 2 + 200 <= d.size())
                    found = std::equal(d.begin() + (long)i + 2, d.begin() + (long)i + 202, msg.begin() + idAt);
                i += 2 + d[i + 1];
            }
            CHECK_EQ(found, true);
        }
    }
    // 分かれた 61 番 (RFC 3396): 300 バイトを 150 バイトずつ 2 つで送ると、つないで 255 バイトと 45 バイトで返す
    {
        Bytes msg = dhcpMessage(1, 0, true);
        msg.pop_back();
        Bytes id;
        for (int k = 0; k < 300; k++) id.push_back((uint8_t)(k * 13 + 5));
        for (int part = 0; part < 2; part++) {
            msg.push_back(61);
            msg.push_back(150);
            msg.insert(msg.end(), id.begin() + part * 150, id.begin() + part * 150 + 150);
        }
        msg.push_back(57), msg.push_back(2), msg.push_back(0x05), msg.push_back(0xdc); // 1500 バイトまで受け取れる
        msg.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        Bytes got;
        std::vector<int> lens;
        if (r.ok && r.payload.size() >= 8 + 240) {
            const Bytes d(r.payload.begin() + 8, r.payload.end());
            for (size_t i = 240; i + 1 < d.size() && d[i] != 255;) {
                if (d[i] == 0) {
                    i++;
                    continue;
                }
                if (d[i] == 61 && i + 2 + d[i + 1] <= d.size()) {
                    got.insert(got.end(), d.begin() + (long)i + 2, d.begin() + (long)i + 2 + d[i + 1]);
                    lens.push_back(d[i + 1]);
                }
                i += 2 + d[i + 1];
            }
        }
        CHECK_EQ(got == id, true);
        CHECK_EQ(lens == std::vector<int>({255, 45}), true);
        // 57 番がなければ 576 バイトまでなので、同じ 61 番では答えが入らず、答えない
        Bytes no57 = msg;
        no57.resize(no57.size() - 5);
        no57.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, no57));
        CHECK_EQ(noFrame(nat, 50), true);
    }
    // 答えの大きさの境界 (IP と UDP のヘッダを含む)。61 番が len バイトの OFFER は、DHCP の部分が 274 + len バイトに、
    // 255 バイトずつに分けた数の 2 倍を足したもの。57 番 (max、0 ならなし。なしなら 576) を超えるなら答えない
    struct SizeCase {
        int len;
        unsigned max;
        bool answer;
    } sizeCases[] = {{270, 0, true}, {271, 0, false}, {396, 702, true}, {397, 702, false}, {1000, 1500, true},
                     {1001, 1500, false}};
    for (const SizeCase& c : sizeCases) {
        Bytes msg = dhcpMessage(1, 0, true);
        msg.pop_back();
        Bytes id;
        for (int k = 0; k < c.len; k++) id.push_back((uint8_t)(k * 3 + 1));
        for (int at = 0; at < c.len; at += 250) {
            const int part = c.len - at < 250 ? c.len - at : 250;
            msg.push_back(61);
            msg.push_back((uint8_t)part);
            msg.insert(msg.end(), id.begin() + at, id.begin() + at + part);
        }
        if (c.max) msg.push_back(57), msg.push_back(2), msg.push_back((uint8_t)(c.max >> 8)), msg.push_back((uint8_t)c.max);
        msg.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        const Ip r = parseIp(waitFrame(nat, c.answer ? 3000 : 100));
        CHECK_EQ(r.ok, c.answer);
        if (!r.ok || r.payload.size() < 8 + 240) continue;
        CHECK_EQ(20 + r.payload.size() <= (c.max ? c.max : 576), true);
        const Bytes d(r.payload.begin() + 8, r.payload.end());
        Bytes got;
        for (size_t i = 240; i + 1 < d.size() && d[i] != 255;) {
            if (d[i] == 0) {
                i++;
                continue;
            }
            if (d[i] == 61 && i + 2 + d[i + 1] <= d.size())
                got.insert(got.end(), d.begin() + (long)i + 2, d.begin() + (long)i + 2 + d[i + 1]);
            i += 2 + d[i + 1];
        }
        CHECK_EQ(got == id, true);
    }
    // 52 番 (Option Overload) で file と sname の欄に続きを入れた 61 番も、options、file、sname の順につないで返す
    {
        Bytes msg = dhcpMessage(1, 0, true);
        msg.pop_back();
        msg.push_back(52);
        msg.push_back(1);
        msg.push_back(3); // file と sname の欄を使う
        msg.push_back(61);
        msg.push_back(2);
        msg.push_back(0xa1), msg.push_back(0xa2);
        msg.push_back(255);
        msg[108] = 61, msg[109] = 2, msg[110] = 0xb1, msg[111] = 0xb2, msg[112] = 255; // file
        msg[44] = 61, msg[45] = 1, msg[46] = 0xc1, msg[47] = 255;                     // sname
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.payload.size() >= 8 + 240, true);
        if (r.ok && r.payload.size() >= 8 + 240) {
            const Bytes d(r.payload.begin() + 8, r.payload.end());
            CHECK_EQ(dhcpOption(d, 61), 0xa1a2b1b2c1LL);
        }
    }
    // 50 番と 54 番も、分かれていたらつないで読む
    {
        Bytes msg = dhcpMessage(3, 0, false); // 50 番は下で 2 バイトずつ
        msg.pop_back();
        msg.push_back(50), msg.push_back(2), msg.push_back(10), msg.push_back(0);
        msg.push_back(50), msg.push_back(2), msg.push_back(2), msg.push_back(15);
        msg.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        CHECK_EQ(r.payload.size() >= 8 + 240, true);
        if (r.ok && r.payload.size() >= 8 + 240) CHECK_EQ(dhcpOption(Bytes(r.payload.begin() + 8, r.payload.end()), 53), 5);
        msg = dhcpMessage(3, kGuest, false);
        msg.pop_back();
        msg.push_back(54), msg.push_back(2), msg.push_back(10), msg.push_back(0);
        msg.push_back(54), msg.push_back(2), msg.push_back(2), msg.push_back(3); // 10.0.2.3 (ほかのサーバ)
        msg.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        CHECK_EQ(noFrame(nat, 50), true);
    }
    {
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, dhcpMessage(1, 0, true)));
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        if (r.ok && r.payload.size() >= 8 + 240) {
            const Bytes d(r.payload.begin() + 8, r.payload.end());
            CHECK_EQ(dhcpOption(d, 61), -1); // 頼まれなければ入れない
            CHECK_EQ(d.size(), 300u);
        }
    }
    // ほかのサーバを選んだ REQUEST (54 番が 10.0.2.2 でない) には答えない
    {
        Bytes msg = dhcpMessage(3, kGuest, false);
        msg.pop_back();
        msg.push_back(54);
        msg.push_back(4);
        add32(msg, 0x0a000203);
        msg.push_back(255);
        sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, msg));
        CHECK_EQ(noFrame(nat, 50), true);
    }
    // ブロードキャストと 10.0.2.2 のほかに送った DHCP には、内蔵のサーバは答えない (10.0.2.3 は DNS だけなので捨てる)
    sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, 0, 68, kDns, 67, dhcpMessage(1, 0, false)));
    CHECK_EQ(noFrame(nat, 50), true);
    CHECK_EQ(nat.udpCount(), 0);
}

void testUdp() {
    unsigned dnsPort = 0, echoPort = 0;
    const Sock dnsFd = localSocket(SOCK_DGRAM, dnsPort);   // DNS サーバの代わり
    const Sock echoFd = localSocket(SOCK_DGRAM, echoPort); // ホストの 127.0.0.1 で待つ UDP のサービス
    CHECK_EQ(dnsFd != kNoSock && echoFd != kNoSock, true);
    HostNat::Config cfg;
    cfg.dnsAddr = INADDR_LOOPBACK;
    cfg.dnsPort = (uint16_t)dnsPort;
    HostNat nat(cfg);
    CHECK_EQ(nat.dnsAddr(), INADDR_LOOPBACK);

    struct Case {
        Sock fd;
        uint32_t dst;
        unsigned dport;
    } cases[] = {{dnsFd, kDns, 53}, {echoFd, kGw, echoPort}};
    for (const Case& c : cases) {
        // 問い合わせ (中身は DNS の形でなくてよい。NAT は UDP のデータを見ない)。奇数の長さ
        const Bytes query = {0xab, 0xcd, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, 'x', '6', '8', 0, 0, 1, 0, 1, 0x99, 0x77};
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 40000, c.dst, c.dport, query));
        CHECK_EQ(readable(c.fd), true);
        uint8_t buf[512];
        sockaddr_in from = {};
        socklen_t fl = sizeof from;
        const ssize_t n = recvfrom(c.fd, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&from, &fl);
        CHECK_EQ(n, (long long)query.size());
        if (n != (ssize_t)query.size()) continue;
        CHECK_EQ(memcmp(buf, query.data(), query.size()), 0);
        // 応答を 2 つ返す。同じ組で X68000 に届く
        for (int k = 0; k < 2; k++) {
            Bytes answer = query;
            answer[2] = 0x81;
            answer.push_back((uint8_t)k);
            sendto(c.fd, answer.data(), answer.size(), 0, (sockaddr*)&from, fl);
            const Ip r = parseIp(waitFrame(nat));
            CHECK_EQ(r.ok, true);
            CHECK_EQ(r.proto, 17);
            CHECK_EQ(r.src, c.dst);
            CHECK_EQ(r.dst, kGuest);
            CHECK_EQ(memcmp(r.dstMac, kGuestMac, 6), 0);
            if (!r.ok || r.payload.size() != 8 + answer.size()) {
                CHECK_EQ(r.payload.size(), 8 + answer.size());
                continue;
            }
            CHECK_EQ(rd16(&r.payload[0]), c.dport);
            CHECK_EQ(rd16(&r.payload[2]), 40000);
            CHECK_EQ(rd16(&r.payload[4]), 8 + answer.size());
            CHECK_EQ(memcmp(&r.payload[8], answer.data(), answer.size()), 0);
        }
    }
    CHECK_EQ(nat.udpCount(), 2);
    // 10.0.2.3 の 53 番のほかは、nameserver に送らない
    sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 40001, kDns, dnsPort, Bytes(4, 1)));
    CHECK_EQ(nat.udpCount(), 2); // 組を作っていない (送り先を見ると、同じ機械のほかの試験から届くもので落ちることがある)
    // ブロードキャストと、この小さなネットワークのいない機械宛ては捨てる
    sendFrame(nat, udpFrame(kBroadcast, kGuest, 40001, 0xffffffff, 9, Bytes(4, 1)));
    sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 40001, 0x0a000263, 9, Bytes(4, 1)));
    CHECK_EQ(nat.udpCount(), 2);
    CHECK_EQ(noFrame(nat), true);
    close(dnsFd);
    close(echoFd);
}

// TCP の接続を 1 つ開くところまで。X68000 の側の順序番号などを持つ
struct Guest {
    HostNat& nat;
    unsigned sport, dport;
    uint32_t seq, ack = 0; // 次に送る順序番号、相手から次に来るはずの順序番号
    unsigned wnd;

    void send(int flags, const std::string& data = "", int mss = 0) {
        sendFrame(nat, tcpFrame(kGw, sport, dport, seq, ack, flags, wnd, data, mss));
        seq += (uint32_t)data.size() + ((flags & (SYN | FIN)) ? 1 : 0);
    }
    // SYN を送り、SYN+ACK を受け取って ACK を返す。ホストの側のソケットを返す
    Sock open(Sock listener, int mss) {
        const unsigned connects = nat.tcpConnectsForTest();
        send(SYN, "", mss);
        CHECK_EQ(nat.tcpConnectsForTest(), connects + 1); // SYN 1 つで、ホストの側へつなぎに行くのは 1 回
        const Seg s = waitTcp(nat);
        CHECK_EQ(s.ok, true);
        CHECK_EQ(s.flags, SYN | ACK);
        CHECK_EQ(s.src, kGw);
        CHECK_EQ(s.sport, dport);
        CHECK_EQ(s.dport, sport);
        CHECK_EQ(s.ack, seq);
        CHECK_EQ(s.mss, 1460);
        CHECK_EQ(s.data.size(), 0);
        ack = s.seq + 1;
        send(ACK); // データのない ACK。60 バイトに埋めたフレームの詰め物を、データと間違えないこと
        return acceptFor(nat, listener, sport);
    }
};

// ホストの相手が閉じたあと: X68000 に届く FIN を受け取り、こちらも FIN を送って、NAT の ACK を受け取る (次の試験に
// 古いフレームが残らないように)
void finishGuest(Guest& g) {
    const Seg f = waitData(g.nat, g.ack);
    CHECK_EQ(f.flags & FIN, FIN);
    g.ack++;
    g.send(FIN | ACK);
    const Seg a = waitTcp(g.nat);
    CHECK_EQ(a.ack, g.seq);
}

void testTcp() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    CHECK_EQ(listener != kNoSock, true);
    HostNat nat;
    Guest g = {nat, 50000, port, 1000, 0, 4096};
    const Sock fd = g.open(listener, 1000);
    CHECK_EQ(fd != kNoSock, true);
    CHECK_EQ(nat.tcpCount(), 1);
    CHECK_EQ(noFrame(nat, 50), true); // ACK には何も返さない

    // X68000 -> ホスト
    g.send(ACK | PSH, "hello");
    Seg s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(s.seq, g.ack);
    CHECK_EQ(readHost(nat, fd, 5) == "hello", true); // 前の ACK の詰め物の 0 が混ざっていない
    // 同じセグメントをもう 1 度 (送り直し): ホストには 2 度渡さず、ACK だけ返す
    g.seq -= 5;
    g.send(ACK | PSH, "hello");
    s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    // 間が抜けたセグメント: 受け取らず、今の位置の ACK を返す
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 100, g.ack, ACK, g.wnd, "later"));
    s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    g.send(ACK | PSH, " world");
    s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(readHost(nat, fd, 6) == " world", true);

    // ホスト -> X68000。3000 バイトは、X68000 の MSS (1000) ごとに分かれて届く
    std::string big(3000, 0);
    for (size_t i = 0; i < big.size(); i++) big[i] = (char)(i * 13 + (i >> 8));
    CHECK_EQ(::send(fd, big.data(), big.size(), 0), (long long)big.size());
    std::string got;
    while (got.size() < big.size()) {
        s = waitData(nat, g.ack);
        if (!s.ok) break;
        CHECK_EQ(s.data.size() > 0 && s.data.size() <= 1000, true);
        got += s.data;
        g.ack += (uint32_t)s.data.size();
        g.send(ACK);
    }
    CHECK_EQ(got == big, true);
    CHECK_EQ(noFrame(nat, 50), true);

    // X68000 のウィンドウより多くは送らない
    g.wnd = 100;
    g.send(ACK);
    CHECK_EQ(::send(fd, big.data(), 250, 0), 250);
    s = waitData(nat, g.ack);
    CHECK_EQ(s.data.size(), 100);
    CHECK_EQ(parseTcp(waitFrame(nat, 30)).seq != g.ack + 100, true); // ウィンドウの先は来ない
    g.ack += 100;
    g.wnd = 4096;
    g.send(ACK);
    s = waitData(nat, g.ack);
    CHECK_EQ(s.data.size(), 150);
    CHECK_EQ(s.data == big.substr(100, 150), true);
    g.ack += 150;
    g.send(ACK);

    // ホストが送る向きだけ閉じる: X68000 に FIN が届く。X68000 からはまだ送れる
    shutdown(fd, SHUT_WR);
    s = waitData(nat, g.ack);
    CHECK_EQ(s.flags, FIN | ACK);
    CHECK_EQ(s.data.size(), 0);
    g.ack++;
    g.send(ACK | PSH, "after fin");
    CHECK_EQ(readHost(nat, fd, 9) == "after fin", true);
    CHECK_EQ(nat.tcpCount(), 1);
    // X68000 が FIN を送る: ACK が返り、ホストの側は読み終わり (EOF) になり、接続が消える
    g.send(FIN | ACK);
    bool sawAck = false;
    for (int i = 0; i < 4 && !sawAck; i++) {
        s = waitTcp(nat);
        sawAck = s.ok && s.ack == g.seq;
    }
    CHECK_EQ(sawAck, true);
    bool eof = false;
    readHost(nat, fd, 1, &eof);
    CHECK_EQ(eof, true);
    CHECK_EQ(nat.tcpCount(), 0);
    close(fd);

    // 消えた接続のセグメントには RST を返す (順序番号は、届いた ACK の値)
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq, 0x11223344, ACK, 4096, ""));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, RST);
    CHECK_EQ(s.seq, 0x11223344);

    // X68000 が先に閉じる: ホストが読み終わり (EOF) を見て、残りを送ってから閉じる
    Guest h = {nat, 50001, port, 7000, 0, 4096};
    const Sock fd2 = h.open(listener, 0);
    h.send(FIN | ACK | PSH, "bye");
    s = waitTcp(nat);
    CHECK_EQ(s.ack, h.seq); // データと FIN の両方を受け取った
    bool eof2 = false;
    CHECK_EQ(readHost(nat, fd2, 100, &eof2) == "bye", true);
    CHECK_EQ(eof2, true);
    CHECK_EQ(::send(fd2, "last", 4, 0), 4);
    close(fd2);
    std::string tail;
    bool fin = false;
    while (!fin) {
        s = waitTcp(nat);
        if (!s.ok) break;
        if (s.seq != h.ack) continue; // 送り直しは捨てる
        tail += s.data;
        h.ack += (uint32_t)s.data.size();
        if (s.flags & FIN) {
            fin = true;
            h.ack++;
        }
        h.send(ACK);
    }
    CHECK_EQ(fin, true);
    CHECK_EQ(tail == "last", true);
    noFrame(nat, 5);
    CHECK_EQ(nat.tcpCount(), 0);

    // X68000 が RST を送ると、ホストの側も切れる
    Guest r = {nat, 50002, port, 9000, 0, 4096};
    const Sock fd3 = r.open(listener, 0);
    CHECK_EQ(nat.tcpCount(), 1);
    r.send(RST);
    CHECK_EQ(nat.tcpCount(), 0);
    char c;
    CHECK_EQ(readable(fd3), true);
    CHECK_EQ(recv(fd3, &c, 1, MSG_DONTWAIT) <= 0, true);
    close(fd3);

    // ホストの相手が RST で切ると、X68000 にも RST を送る。X68000 がまだ ACK していないデータがあるときは、
    // ACK が来た所 (sndUna) と、送ったデータの先 (sndMax) の 2 つの番号で送る
    Guest q = {nat, 50003, port, 9500, 0, 4096};
    const Sock fd4 = q.open(listener, 0);
    CHECK_EQ(::send(fd4, "0123456789", 10, 0), 10);
    s = waitData(nat, q.ack);
    CHECK_EQ(s.data == "0123456789", true); // ACK は返さない
    struct linger lg = {1, 0};
    setsockopt(fd4, SOL_SOCKET, SO_LINGER, &lg, sizeof lg);
    close(fd4);
    int rsts = 0;
    for (int i = 0; i < 8 && rsts < 2; i++) {
        s = waitTcp(nat);
        if (s.ok && (s.flags & RST)) {
            CHECK_EQ(s.flags, RST | ACK);
            CHECK_EQ(s.seq, rsts == 0 ? q.ack : q.ack + 10);
            CHECK_EQ(s.ack, q.seq);
            rsts++;
        }
    }
    CHECK_EQ(rsts, 2);
    CHECK_EQ(noFrame(nat, 50), true);
    CHECK_EQ(nat.tcpCount(), 0);

    // X68000 のウィンドウがデータで埋まっていれば、FIN も送らない (FIN も順序番号を 1 つ使う)。開くと FIN が届く。
    // 送り直しと区別するため、送り直すまでの時間を長くした NAT で見る (遅い機械でも、来ないことを確かめる間に送り直さない)
    HostNat::Config slowCfg;
    slowCfg.rtoMs = 5000;
    HostNat slow(slowCfg);
    Guest w = {slow, 50004, port, 9700, 0, 100};
    const Sock fd5 = w.open(listener, 0);
    const std::string hundred(100, 'w');
    CHECK_EQ(::send(fd5, hundred.data(), 100, 0), 100);
    shutdown(fd5, SHUT_WR);
    s = waitData(slow, w.ack);
    CHECK_EQ(s.data == hundred, true);
    CHECK_EQ(s.flags & FIN, 0);
    w.ack += 100;
    CHECK_EQ(noFrame(slow, 300), true); // ウィンドウの外の FIN は来ない
    w.wnd = 4096;
    w.send(ACK);
    s = waitTcp(slow);
    CHECK_EQ(s.flags, FIN | ACK);
    CHECK_EQ(s.seq, w.ack);
    CHECK_EQ(s.data.size(), 0);
    w.ack++;
    w.send(FIN | ACK);
    s = waitTcp(slow);
    CHECK_EQ(s.ack, w.seq);
    close(fd5);

    // X68000 が小さい MSS (32) を知らせたら、それより大きいセグメントは送らない
    Guest m = {nat, 50005, port, 9900, 0, 4096};
    const Sock fd6 = m.open(listener, 32);
    const std::string text(100, 'm');
    CHECK_EQ(::send(fd6, text.data(), 100, 0), 100);
    std::string gotM;
    for (int i = 0; i < 10 && gotM.size() < 100; i++) {
        s = waitData(nat, m.ack);
        if (!s.ok) break;
        CHECK_EQ(s.data.size() <= 32, true);
        gotM += s.data;
        m.ack += (uint32_t)s.data.size();
        m.send(ACK);
    }
    CHECK_EQ(gotM == text, true);
    close(fd6);
    finishGuest(m);

    // X68000 のウィンドウが 0 の間は、1 秒ごとに 1 バイトだけ送って確かめる。その 1 バイトを ACK せずにウィンドウを
    // 開くと、ACK された所から送り直す (2 バイト目からにはしない)
    Guest z = {slow, 50006, port, 9950, 0, 4096}; // 送り直しの RTO (5 秒) より前に送り直すことを見る
    const Sock fd7 = z.open(listener, 0);
    z.wnd = 0;
    z.send(ACK);
    CHECK_EQ(::send(fd7, "abcdefghij", 10, 0), 10);
    s = waitData(slow, z.ack);
    CHECK_EQ(s.data == "a", true); // 確かめるための 1 バイト
    z.send(ACK); // ウィンドウは 0 のまま。ACK も進めない
    // 確かめるのは 1 秒ごと (送り直しの RTO の 5 秒は待たない)。番号はいつも X68000 が待っている所
    s = waitTcp(slow, 2500);
    CHECK_EQ(s.seq, z.ack);
    CHECK_EQ(s.data == "a", true);
    // 確かめている間に X68000 がデータを送ってきたら、ACK の番号も X68000 が待っている所 (受け取られる番号)
    z.wnd = 0;
    z.send(ACK | PSH, "x");
    std::vector<Bytes> seenX; // readHost() が NAT から受け取ったフレーム
    CHECK_EQ(readHost(slow, fd7, 1, nullptr, &seenX) == "x", true);
    bool sawAckX = false;
    for (int i = 0; i < 4 && !sawAckX; i++) {
        if (i > 0) seenX.push_back(waitFrame(slow, 1500));
        for (const Bytes& f : seenX) {
            const Seg a = parseTcp(f);
            if (sawAckX || !a.ok || !a.data.empty() || a.ack != z.seq) continue;
            sawAckX = true;
            CHECK_EQ(a.seq, z.ack);
        }
    }
    CHECK_EQ(sawAckX, true);
    z.wnd = 4096;
    z.send(ACK); // その 1 バイトは ACK しない (ウィンドウの外なので捨てた)
    s = waitTcp(slow, 2000); // RTO を待たずにすぐ送る
    CHECK_EQ(s.seq, z.ack);
    CHECK_EQ(s.data == "abcdefghij", true);
    z.ack += 10;
    z.send(ACK);
    close(fd7);
    finishGuest(z);
    CHECK_EQ(noFrame(slow, 50), true);
    // 閉じ終えて消した接続に X68000 が FIN を送り直したら (こちらの最後の ACK が届かなかった)、RST ではなく ACK を返す
    z.seq--;
    z.send(FIN | ACK);
    s = waitTcp(slow);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.seq, z.ack);
    CHECK_EQ(s.ack, z.seq);
    CHECK_EQ(slow.tcpCount(), 0);
    // 番号の合わない FIN には、覚えていても RST を返す
    sendFrame(slow, tcpFrame(kGw, z.sport, z.dport, z.seq + 7, z.ack, FIN | ACK, 4096, ""));
    s = waitTcp(slow);
    CHECK_EQ(s.flags, RST);

    // X68000 が確かめの 1 バイトを受け取った (ウィンドウが開いた知らせが届かなかった): その ACK を受け付け、次の確かめは
    // 2 バイト目から。データが尽きてホストの相手が閉じたら、FIN で確かめ、その ACK で閉じる
    Guest y = {slow, 50010, port, 9960, 0, 4096};
    const Sock fd11 = y.open(listener, 0);
    y.wnd = 0;
    y.send(ACK);
    CHECK_EQ(::send(fd11, "ab", 2, 0), 2);
    s = waitData(slow, y.ack);
    CHECK_EQ(s.data == "a", true);
    y.ack++;
    y.send(ACK); // 'a' を受け取った。ウィンドウはまた 0
    s = waitData(slow, y.ack); // 1 秒ごとの確かめ (RTO の 5 秒は待たない)
    CHECK_EQ(s.seq, y.ack);
    CHECK_EQ(s.data == "b", true);
    y.ack++;
    y.send(ACK);
    shutdown(fd11, SHUT_WR);
    s = waitData(slow, y.ack);
    CHECK_EQ(s.flags, FIN | ACK);
    CHECK_EQ(s.seq, y.ack);
    y.ack++;
    y.send(ACK); // FIN を受け取った (ウィンドウは 0 のまま)
    y.send(FIN | ACK);
    s = waitTcp(slow);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, y.seq);
    CHECK_EQ(slow.tcpCount(), 0);
    close(fd11);

    // ホストの相手が、長くやり取りのなかった接続を閉じる: 片方が閉じたあとの期限はそこから数えるので、RST ではなく FIN
    Guest e = {nat, 50007, port, 9990, 0, 4096};
    const Sock fd8 = e.open(listener, 0);
    CHECK_EQ(noFrame(nat, 50), true);
    nat.ageTcpForTest(3 * 60 * 1000); // 3 分やり取りがなかったことにする
    shutdown(fd8, SHUT_WR);
    s = waitData(nat, e.ack);
    CHECK_EQ(s.flags, FIN | ACK);
    close(fd8);
    e.ack++;
    e.send(FIN | ACK);
    s = waitTcp(nat);
    CHECK_EQ(s.ack, e.seq);

    // ホストの相手が閉じたあと、X68000 が 120 秒やり取りしなければ RST で切る
    Guest hc = {nat, 50009, port, 9998, 0, 4096};
    const Sock fd10 = hc.open(listener, 0);
    shutdown(fd10, SHUT_WR);
    s = waitData(nat, hc.ack);
    CHECK_EQ(s.flags, FIN | ACK);
    hc.ack++;
    hc.send(ACK);
    CHECK_EQ(noFrame(nat, 50), true);
    nat.ageTcpForTest(121 * 1000);
    s = waitTcp(nat);
    CHECK_EQ(s.flags & RST, RST);
    CHECK_EQ(nat.tcpCount(), 0);
    close(fd10);

    // ホストの相手への書き込みが進んでいる間は、やり取りがあると数える (X68000 が FIN まで送り終えて黙っていても切らない)
    Guest w2 = {nat, 50011, port, 9996, 0, 4096};
    const Sock fd12 = w2.open(listener, 0);
    CHECK_EQ(noFrame(nat, 50), true);
    nat.holdHostWrites(true);
    w2.send(ACK | PSH | FIN, "slow");
    s = waitTcp(nat);
    CHECK_EQ(s.ack, w2.seq); // データと FIN を受け取った
    nat.ageTcpForTest(119 * 1000); // 片方が閉じたあとの期限 (120 秒) の少し前
    nat.holdHostWrites(false);
    CHECK_EQ(readHost(nat, fd12, 4) == "slow", true); // ここで書き込みが進む
    nat.ageTcpForTest(119 * 1000); // FIN からは 238 秒、書き込みからは 119 秒
    CHECK_EQ(noFrame(nat, 50), true);
    CHECK_EQ(nat.tcpCount(), 1);
    close(fd12);
    s = waitData(nat, w2.ack);
    CHECK_EQ(s.flags & FIN, FIN);
    w2.ack++;
    w2.send(ACK);
    CHECK_EQ(noFrame(nat, 50), true);
    CHECK_EQ(nat.tcpCount(), 0);

    // X68000 の keepalive (次の番号の 1 つ前の、データのない ACK) には ACK を返し、やり取りのない期限 (2 時間) を数え直す
    Guest k = {nat, 50008, port, 9995, 0, 4096};
    const Sock fd9 = k.open(listener, 0);
    CHECK_EQ(noFrame(nat, 50), true);
    nat.ageTcpForTest(2 * 60 * 60 * 1000 - 10 * 1000); // 2 時間の 10 秒前
    sendFrame(nat, tcpFrame(kGw, k.sport, k.dport, k.seq - 1, k.ack, ACK, 4096, ""));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, k.seq);
    nat.ageTcpForTest(20 * 1000); // 最後の本物のやり取りからは 2 時間を過ぎたが、keepalive からは 20 秒
    CHECK_EQ(noFrame(nat, 50), true);
    CHECK_EQ(nat.tcpCount(), 1);
    close(fd9);
    finishGuest(k);
    close(listener);
}

// ACK を返さなければ、同じセグメントを送り直す (待つ時間を短くした NAT で確かめる)
void testTcpRetransmit() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat::Config cfg;
    cfg.rtoMs = 100;
    HostNat nat(cfg);
    Guest g = {nat, 50030, port, 3000, 0, 4096};
    // SYN+ACK に ACK を返さない: SYN+ACK をもう 1 度送ってくる
    g.send(SYN, "", 1460);
    Seg s = waitTcp(nat);
    CHECK_EQ(s.flags, SYN | ACK);
    const uint32_t iss = s.seq;
    s = waitTcp(nat);
    CHECK_EQ(s.flags, SYN | ACK);
    CHECK_EQ(s.seq, iss);
    g.ack = iss + 1;
    g.send(ACK);
    const Sock fd = acceptFor(nat, listener, g.sport);
    // データに ACK を返さない: 同じ順序番号で 2 度、3 度と届く
    CHECK_EQ(::send(fd, "retx", 4, 0), 4);
    for (int i = 0; i < 3; i++) {
        s = waitData(nat, g.ack);
        CHECK_EQ(s.data == "retx", true);
    }
    g.ack += 4;
    g.send(ACK);
    // FIN に ACK を返さない: FIN も送り直す
    close(fd);
    for (int i = 0; i < 2; i++) {
        s = waitData(nat, g.ack);
        CHECK_EQ(s.flags, FIN | ACK);
    }
    g.ack++;
    g.send(FIN | ACK);
    bool acked = false;
    for (int i = 0; i < 6 && !acked; i++) {
        s = waitTcp(nat, 1000);
        acked = s.ok && s.ack == g.seq;
    }
    CHECK_EQ(acked, true);
    noFrame(nat, 5);
    CHECK_EQ(nat.tcpCount(), 0);
    close(listener);
}

// X68000 へのフレームの列が詰まって送り直せない間は、送り直しの回数を数えない (詰まりが解けたら送り直す)。
// 列は ARP の答えで詰まらせる (send() はすぐ答えを列に入れ、receive() は 1 つずつ取り出す)
void testTcpRetransmitQueueFull() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat::Config cfg;
    cfg.rtoMs = 1; // 回数を数えていれば、2 秒ほどで 10 回を超えて切れる
    HostNat nat(cfg);
    Guest g = {nat, 50031, port, 3100, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    CHECK_EQ(::send(fd, "full", 4, 0), 4);
    Seg s = waitData(nat, g.ack);
    CHECK_EQ(s.data == "full", true);
    for (int i = 0; i < 128; i++) sendFrame(nat, arpRequest(kGuest, kGw));
    const auto end = Clock::now() + std::chrono::milliseconds(2500);
    int popped = 0, data = 0;
    while (Clock::now() < end) {
        usleep(2000);
        const Seg x = parseTcp(waitFrame(nat, 1));
        if (x.ok && !x.data.empty()) data++;
        popped++;
        while (nat.queuedForTest() < 100) sendFrame(nat, arpRequest(kGuest, kGw));
    }
    CHECK_EQ(popped > 100, true);
    CHECK_EQ(data, 0);           // 列が詰まっている間は送り直さない
    CHECK_EQ(nat.tcpCount(), 1); // 回数を数えていないので切れていない
    // 列を空にすると、ACK された所から送り直す
    bool resent = false;
    for (int i = 0; i < 400 && !resent; i++) {
        const Seg x = parseTcp(waitFrame(nat, 50));
        if (x.ok && x.seq == g.ack && x.data == "full") resent = true;
    }
    CHECK_EQ(resent, true);
    g.ack += 4;
    g.send(ACK);
    close(fd);
    finishGuest(g);
    close(listener);
}

// X68000 が RST で切った接続の、X68000 に渡す前のデータは渡さない
void testTcpGuestRstDropsQueued() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat nat;
    Guest g = {nat, 50032, port, 3200, 0, 65535};
    const Sock fd = g.open(listener, 1460);
    CHECK_EQ(noFrame(nat, 50), true);
    const std::string big(4000, 'r');
    CHECK_EQ(::send(fd, big.data(), big.size(), 0), (ssize_t)big.size());
    usleep(50 * 1000);
    const Seg s = waitData(nat, g.ack);
    CHECK_EQ(s.data.size(), 1460u);
    CHECK_EQ(nat.queuedForTest() > 0, true);
    g.send(RST | ACK);
    CHECK_EQ(nat.tcpCount(), 0);
    CHECK_EQ(nat.queuedForTest(), 0);
    CHECK_EQ(noFrame(nat, 50), true);
    close(fd);
    close(listener);
}

// 待ち受けていないポートと、つなげない宛先には RST を返す
void testTcpRefused() {
    // 待ち受けていないポートは 1 番 (tcpmux) を使う。試験の機械では、1 番で誰も待ち受けていないことを前提にする。
    // 空いた番号を取って閉じる作りだと、同じ機械で同時に動くほかの試験がその番号で待ち受けることがあり、そこへ
    // つないでしまう (つながれた側は、待ち受けの列に知らない接続が並ぶ)。番号を取ったまま listen() しない作りは、
    // macOS で RST が返らなかった
    const unsigned port = 1;
    HostNat nat;
    sendFrame(nat, tcpFrame(kGw, 50010, port, 5000, 0, SYN, 4096, "", 1460));
    Seg s = waitTcp(nat);
    CHECK_EQ(s.ok, true);
    CHECK_EQ(s.flags, RST | ACK);
    CHECK_EQ(s.ack, 5001);
    CHECK_EQ(s.sport, port);
    CHECK_EQ(s.dport, 50010);
    CHECK_EQ(nat.tcpCount(), 0);
    // 10.0.2.3 の 53 番のほか (DNS の転送先を 127.0.0.1 にして、そこで待ち受けていても、つながない)
    {
        unsigned open = 0;
        const Sock listener = localSocket(SOCK_STREAM, open);
        HostNat::Config cfg;
        cfg.dnsAddr = INADDR_LOOPBACK;
        HostNat dnsNat(cfg);
        sendFrame(dnsNat, tcpFrame(kDns, 50012, open, 7000, 0, SYN, 4096, "", 1460));
        s = waitTcp(dnsNat);
        CHECK_EQ(s.flags, RST | ACK);
        CHECK_EQ(s.ack, 7001);
        CHECK_EQ(s.src, kDns);
        // つなぎに行っていない (待ち受けの列を見ると、同じ機械のほかの試験からの接続で落ちることがある)
        CHECK_EQ(dnsNat.tcpConnectsForTest(), 0u);
        close(listener);
    }
    // この小さなネットワークの、いない機械
    sendFrame(nat, tcpFrame(0x0a000263, 50011, 80, 6000, 0, SYN, 4096, "", 1460));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, RST | ACK);
    CHECK_EQ(s.ack, 6001);
    CHECK_EQ(s.src, 0x0a000263);
}

// ホストの相手が受け取らないとき: バッファがいっぱいになるとウィンドウが 0 になり、X68000 のデータを落とさない。
// 相手が読み始めたら、ウィンドウが開いたことを知らせ、全部が順に届く
void testTcpBackPressure() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat nat;
    Guest g = {nat, 50020, port, 100, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    std::string sent;
    unsigned wnd = 65535;
    const std::string chunk(1000, 'x');
    // 16MB まで。そこまでにホストのソケットのバッファと NAT のバッファが埋まる。ソケットのバッファの大きさは OS に任せる
    // (Linux で受け取る側を 1 セグメントより小さくすると、ウィンドウが 0 のまま 200ms ごとにしか進まなくなる)
    for (int i = 0; i < 16000 && wnd >= 1000; i++) {
        std::string data = chunk;
        data[0] = (char)('a' + i % 26);
        g.send(ACK, data);
        const Seg s = waitTcp(nat);
        if (!s.ok) break;
        CHECK_EQ(s.ack, g.seq);
        wnd = s.wnd;
        sent += data;
    }
    CHECK_EQ(wnd < 1000, true);
    // ホストの相手が読むと、ウィンドウが開いた知らせが来る
    std::vector<Bytes> seen;
    const std::string got = readHost(nat, fd, sent.size(), nullptr, &seen);
    CHECK_EQ(got == sent, true);
    bool opened = false;
    for (const Bytes& f : seen) {
        const Seg s = parseTcp(f);
        if (s.ok && s.flags == ACK && s.ack == g.seq && s.wnd >= 1460) opened = true;
    }
    CHECK_EQ(opened, true);
    close(fd);
    close(listener);
}

// fd に ms ミリ秒の間、何も届かないことを確かめる (NAT も動かす)
bool hostSilent(HostNat& nat, Sock fd, int ms = 60) {
    uint8_t dummy[2048];
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end) {
        nat.receive(dummy, (int)sizeof dummy);
        if (readable(fd, 1)) return false;
    }
    return true;
}

// つながった接続に、古い SYN の複製、ウィンドウの外のセグメント、範囲の外の ACK が来ても、状態が変わらない
void testTcpBadSegments() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat::Config cfg;
    cfg.rtoMs = 100;
    HostNat nat(cfg);
    Guest g = {nat, 50040, port, 20000, 0, 4096};
    const uint32_t isn = g.seq;
    const Sock fd = g.open(listener, 1460);
    g.send(ACK | PSH, "one");
    Seg s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(readHost(nat, fd, 3) == "one", true);

    // 古い SYN の複製 (最初の SYN と同じシーケンス番号): つなぎ直さず、今の位置の ACK を返す
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, isn, 0, SYN, 4096, "", 1460));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(s.seq, g.ack);
    // ウィンドウの中の SYN でも置き換えない
    const unsigned connectsBefore = nat.tcpConnectsForTest();
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 10, 0, SYN, 4096, "", 1460));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(nat.tcpCount(), 1);
    CHECK_EQ(nat.tcpConnectsForTest(), connectsBefore); // 新しくつなぎに行っていない

    // ウィンドウの外の RST (前と、ずっと先): 何も返さず、切れない
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq - 1, g.ack, RST, 4096, ""));
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 100000, g.ack, RST, 4096, ""));
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(nat.tcpCount(), 1);
    // ウィンドウの中だが、次のシーケンス番号ちょうどではない RST: 切らずに、今の位置の ACK を返す
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 5, g.ack, RST, 4096, ""));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(nat.tcpCount(), 1);

    // ウィンドウの外のデータ: ホストに渡さず、今の位置の ACK を返す
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 100000, g.ack, ACK | PSH, 4096, "far"));
    s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    // まだ送っていないものへの ACK が付いたデータ: セグメントごと捨てる
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq, g.ack + 1000, ACK | PSH, 4096, "bad"));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, ACK);
    CHECK_EQ(s.ack, g.seq);
    CHECK_EQ(hostSilent(nat, fd), true);

    // ホストが送って、まだ ACK されていないデータは、範囲の外の ACK や ウィンドウの外の ACK では消えない (送り直してくる)
    CHECK_EQ(::send(fd, "abcd", 4, 0), 4);
    s = waitData(nat, g.ack);
    CHECK_EQ(s.data == "abcd", true);
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq, g.ack + 4 + 500, ACK, 4096, ""));         // 先すぎる ACK
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + 100000, g.ack + 4, ACK, 4096, ""));     // シーケンス番号がウィンドウの外
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq - 100000, g.ack + 4, ACK, 4096, ""));
    s = waitData(nat, g.ack);
    CHECK_EQ(s.data == "abcd", true);
    g.ack += 4;
    g.send(ACK);

    // そのあとも、同じホストのソケットで続けられる
    g.send(ACK | PSH, "two");
    CHECK_EQ(readHost(nat, fd, 3) == "two", true);
    CHECK_EQ(nat.tcpCount(), 1);
    // 次のシーケンス番号ちょうどの RST では切れる
    g.send(RST);
    CHECK_EQ(nat.tcpCount(), 0);
    close(fd);

    // つなぐ途中 (SYN+ACK を返したあと) の、合わない ACK には RST を返し、つながったことにしない
    Guest h = {nat, 50041, port, 30000, 0, 4096};
    h.send(SYN, "", 1460);
    s = waitTcp(nat);
    CHECK_EQ(s.flags, SYN | ACK);
    const unsigned hHostPort = nat.hostPortForTest(h.sport); // NAT がつないだ接続のホストの側のポート
    CHECK_EQ(hHostPort != 0, true);
    sendFrame(nat, tcpFrame(kGw, h.sport, h.dport, h.seq, s.seq + 77, ACK | PSH, 4096, "early"));
    Seg r = waitTcp(nat);
    CHECK_EQ(r.flags, RST);
    CHECK_EQ(r.seq, s.seq + 77);
    const Sock fd2 = acceptPort(listener, hHostPort);
    CHECK_EQ(hostSilent(nat, fd2), true);
    close(fd2);
    close(listener);
}

// 1 バイト壊れたフレーム (チェックサムが合わない) は捨てる: 答えも返さず、ホストにも渡さず、接続も作らない
void testChecksum() {
    unsigned udpPort = 0, tcpPort = 0;
    const Sock udpFd = localSocket(SOCK_DGRAM, udpPort);
    const Sock listener = localSocket(SOCK_STREAM, tcpPort);
    HostNat nat;
    auto corrupt = [](Bytes f, size_t at) {
        f[at] ^= 0x04;
        return f;
    };
    // ICMP: IP のヘッダ (TTL)、ICMP のデータ
    Bytes echo = {8, 0, 0, 0, 0, 1, 0, 1, 'p', 'i', 'n', 'g'};
    const uint16_t es = onesSum(echo);
    echo[2] = (uint8_t)(es >> 8);
    echo[3] = (uint8_t)es;
    const Bytes ping = ipFrame(HostNat::GATEWAY_MAC, kGuest, kGw, 1, echo);
    sendFrame(nat, corrupt(ping, 14 + 8));
    sendFrame(nat, corrupt(ping, 34 + 9));
    CHECK_EQ(noFrame(nat, 30), true);
    sendFrame(nat, ping); // 壊していなければ答える
    CHECK_EQ(parseIp(waitFrame(nat)).ok, true);

    // UDP: データ、ポート
    const Bytes dgram = udpFrame(HostNat::GATEWAY_MAC, kGuest, 41000, kGw, udpPort, Bytes{'d', 'a', 't', 'a'});
    sendFrame(nat, corrupt(dgram, 34 + 8 + 1));
    sendFrame(nat, corrupt(dgram, 34 + 1));
    CHECK_EQ(nat.udpCount(), 0);
    // チェックサムが 0 の UDP は「付けていない」なので通す
    Bytes noSum = dgram;
    noSum[34 + 6] = noSum[34 + 7] = 0;
    sendFrame(nat, noSum);
    CHECK_EQ(readable(udpFd), true);
    char buf[16];
    CHECK_EQ(recv(udpFd, buf, sizeof buf, MSG_DONTWAIT), 4);
    sendFrame(nat, dgram);
    CHECK_EQ(readable(udpFd), true);
    CHECK_EQ(recv(udpFd, buf, sizeof buf, MSG_DONTWAIT), 4);
    CHECK_EQ(nat.udpCount(), 1);

    // TCP: 壊れた SYN では接続を作らない
    const unsigned connectsBefore = nat.tcpConnectsForTest();
    const Bytes syn = tcpFrame(kGw, 50050, tcpPort, 40000, 0, SYN, 4096, "", 1460);
    sendFrame(nat, corrupt(syn, 34 + 5));  // シーケンス番号
    sendFrame(nat, corrupt(syn, 14 + 1));  // IP のヘッダ
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(nat.tcpCount(), 0);
    CHECK_EQ(nat.tcpConnectsForTest(), connectsBefore); // つなぎに行っていない
    // つながった接続の壊れたデータ、壊れた RST: ACK も返さず、ホストにも渡さず、切れない
    Guest g = {nat, 50051, tcpPort, 41000, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    sendFrame(nat, corrupt(tcpFrame(kGw, g.sport, g.dport, g.seq, g.ack, ACK | PSH, 4096, "hello"), 34 + 20 + 2));
    sendFrame(nat, corrupt(tcpFrame(kGw, g.sport, g.dport, g.seq, g.ack, RST, 4096, ""), 34 + 15));
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(hostSilent(nat, fd), true);
    CHECK_EQ(nat.tcpCount(), 1);
    g.send(ACK | PSH, "hello");
    CHECK_EQ(readHost(nat, fd, 5) == "hello", true);
    close(fd);
    close(udpFd);
    close(listener);
}

// 形の崩れたフレーム: 短いもの、IP のヘッダの長さや TCP のデータの位置がおかしいもの、途中で切れたオプション。
// 範囲の外を読まず (ASan で見る)、答えも接続も作らない
void testMalformed() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat nat;
    const Bytes syn = tcpFrame(kGw, 50060, port, 50000, 0, SYN, 4096, "", 1460);
    // 途中で切ったフレーム (イーサネットのヘッダだけ、IP のヘッダの途中、TCP のヘッダの途中) と、長すぎるフレーム
    for (int len : {0, 13, 14, 20, 33, 34, 40, 53, 57}) nat.send(syn.data(), len);
    Bytes huge(1515, 0);
    nat.send(huge.data(), (int)huge.size());
    // チェックサムを付け直して IP のヘッダを書き換える
    auto reIp = [](Bytes f) {
        f[24] = f[25] = 0;
        size_t ihl = (size_t)(f[14] & 15) * 4;
        if (ihl > f.size() - 14) ihl = f.size() - 14;
        const uint16_t sum = onesSum(Bytes(f.begin() + 14, f.begin() + 14 + (long)ihl));
        f[24] = (uint8_t)(sum >> 8);
        f[25] = (uint8_t)sum;
        return f;
    };
    Bytes f = syn;
    f[14] = 0x44; // IHL が 16 バイト (20 より短い)
    sendFrame(nat, reIp(f));
    f = syn;
    f[14] = 0x4f; // IHL が 60 バイト (IP の長さ 44 より長い)
    sendFrame(nat, reIp(f));
    f = syn;
    f[14] = 0x65; // IPv6 の版の番号
    sendFrame(nat, reIp(f));
    f = syn;
    f[16] = 0x05; // IP の長さがフレームより長い
    sendFrame(nat, reIp(f));
    f = syn;
    f[17] = 30;   // IP の長さが TCP のヘッダより短い
    sendFrame(nat, reIp(f));
    // TCP のデータの位置 (ヘッダの長さ): 20 より短い、セグメントより長い。チェックサムは付け直す
    auto reTcp = [](Bytes f) {
        const size_t n = (size_t)rd16(&f[16]) - 20;
        f[34 + 16] = f[34 + 17] = 0;
        Bytes all = pseudo(kGuest, kGw, 6, n);
        addBytes(all, &f[34], n);
        const uint16_t sum = onesSum(all);
        f[34 + 16] = (uint8_t)(sum >> 8);
        f[34 + 17] = (uint8_t)sum;
        return f;
    };
    f = syn;
    f[34 + 12] = 0x40;
    sendFrame(nat, reTcp(f));
    f = syn;
    f[34 + 12] = 0xf0;
    sendFrame(nat, reTcp(f));
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(nat.tcpCount(), 0);

    // 途中で切れた TCP のオプション (MSS の長さが 10 で、ヘッダからはみ出す): オプションは使わず、接続はつなぐ
    f = syn;
    f[34 + 21] = 10;
    sendFrame(nat, reTcp(f));
    Seg s = waitTcp(nat);
    CHECK_EQ(s.flags, SYN | ACK);
    CHECK_EQ(s.ack, 50001);
    // 長さが 0 のオプション (進まなくなるもの) でも止まらない
    f = tcpFrame(kGw, 50061, port, 60000, 0, SYN, 4096, "", 1460);
    f[34 + 20] = 99;
    f[34 + 21] = 0;
    sendFrame(nat, reTcp(f));
    s = waitTcp(nat);
    CHECK_EQ(s.flags, SYN | ACK);
    CHECK_EQ(s.ack, 60001);

    // DHCP: 途中で切れたオプション (50 番の長さが 4 で、2 バイトしかない)。その前の種類 (DISCOVER) までは読んで OFFER を返す
    Bytes d = dhcpMessage(1, 0, false);
    d.pop_back(); // 終わりの 255 を外す
    d.push_back(50);
    d.push_back(4);
    d.push_back(10);
    d.push_back(0);
    sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, d));
    Ip r = parseIp(waitFrame(nat));
    CHECK_EQ(r.ok, true);
    if (r.ok) CHECK_EQ(dhcpOption(Bytes(r.payload.begin() + 8, r.payload.end()), 53), 2);
    // オプションの番号だけで終わる、BOOTP の形に足りない、magic cookie が違う: 答えない
    d = dhcpMessage(1, 0, false);
    d.pop_back();
    d.resize(240); // 種類のオプションもない
    d.push_back(53);
    sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, d));
    d = dhcpMessage(1, 0, false);
    d.resize(239);
    sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, d));
    d = dhcpMessage(1, 0, false);
    d[236] = 0;
    sendFrame(nat, udpFrame(kBroadcast, 0, 68, 0xffffffff, 67, d));
    // UDP の長さがパケットより長い、8 より短い
    Bytes u = udpFrame(HostNat::GATEWAY_MAC, kGuest, 41001, kGw, 9, Bytes(4, 1));
    u[34 + 5] = 200;
    sendFrame(nat, u);
    u[34 + 5] = 4;
    sendFrame(nat, u);
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(nat.udpCount(), 0);
    close(listener);
}

// 数の上限と期限: UDP の組と TCP の接続は 64 個まで (超えたら、いちばん長く使っていないものを閉じる)。
// 使わないまま時間がたったものは閉じる (TCP は X68000 に RST を送る)
void testLimits() {
    unsigned udpPort = 0, tcpPort = 0;
    const Sock udpFd = localSocket(SOCK_DGRAM, udpPort);
    const Sock listener = localSocket(SOCK_STREAM, tcpPort);
    {
        HostNat nat;
        // 1 つ送るごとにホストの側で読む (まとめて送ると、OS の受信バッファで落ちることがある)
        char buf[16];
        sockaddr_in from = {};
        socklen_t fl = sizeof from;
        ssize_t n = 0;
        for (unsigned i = 0; i < 70; i++) {
            sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 42000 + i, kGw, udpPort, Bytes(1, (uint8_t)i)));
            n = readable(udpFd) ? recvfrom(udpFd, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&from, &fl) : -1;
            CHECK_EQ(n, 1);
            if (n == 1) CHECK_EQ((uint8_t)buf[0], i);
        }
        CHECK_EQ(nat.udpCount(), 64);
        // 最後の組は残っていて、答えが届く
        sendto(udpFd, "r", 1, 0, (sockaddr*)&from, fl);
        const Ip r = parseIp(waitFrame(nat));
        CHECK_EQ(r.ok, true);
        if (r.ok) CHECK_EQ(rd16(&r.payload[2]), 42069);

        // 追い出した組の、X68000 に渡す前の答えも捨てる
        {
            unsigned p3 = 0;
            const Sock udp3 = localSocket(SOCK_DGRAM, p3);
            HostNat n3;
            sendFrame(n3, udpFrame(HostNat::GATEWAY_MAC, kGuest, 41000, kGw, p3, Bytes(1, 1)));
            sockaddr_in f3 = {};
            socklen_t l3 = sizeof f3;
            CHECK_EQ(readable(udp3) ? recvfrom(udp3, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&f3, &l3) : -1, 1);
            CHECK_EQ(sendto(udp3, "1", 1, 0, (sockaddr*)&f3, l3), 1);
            CHECK_EQ(sendto(udp3, "2", 1, 0, (sockaddr*)&f3, l3), 1);
            usleep(50 * 1000);
            CHECK_EQ(parseIp(waitFrame(n3)).ok, true); // 1 つだけ受け取る
            CHECK_EQ(n3.queuedForTest(), 1);           // もう 1 つは列にある
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            for (unsigned i = 0; i < 64; i++) // 64 個足すと、41000 の組を追い出す
                sendFrame(n3, udpFrame(HostNat::GATEWAY_MAC, kGuest, 41100 + i, kGw, p3, Bytes(1, 2)));
            CHECK_EQ(n3.udpCount(), 64);
            CHECK_EQ(noFrame(n3, 100), true);
            close(udp3);
        }

        // TCP: 65 個目をつなぐと、いちばん古い接続に RST が届く
        std::vector<Sock> fds;
        std::vector<Guest> guests;
        for (unsigned i = 0; i < 64; i++) {
            guests.push_back(Guest{nat, 51000 + i, tcpPort, 1000 * (i + 1), 0, 4096});
            fds.push_back(guests.back().open(listener, 1460));
            std::this_thread::sleep_for(std::chrono::milliseconds(2)); // 使った時刻 (1ms 刻み) に差をつける
        }
        CHECK_EQ(nat.tcpCount(), 64);
        // いちばん古い接続に、X68000 へ渡す前のデータを残す (1 つだけ受け取る)。ほかの接続は ACK で新しくする
        const std::string big(4000, 'o');
        CHECK_EQ(::send(fds[0], big.data(), big.size(), 0), (ssize_t)big.size());
        usleep(50 * 1000);
        const Seg first = waitData(nat, guests[0].ack);
        CHECK_EQ(first.data.size(), 1460u);
        CHECK_EQ(nat.queuedForTest() > 0, true); // 残りは列にある
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        for (unsigned i = 1; i < 64; i++) guests[i].send(ACK);
        Guest extra = {nat, 51100, tcpPort, 99000, 0, 4096};
        extra.send(SYN, "", 1460);
        bool sawRst = false, sawSynAck = false;
        int staleData = 0;
        for (Seg s = waitTcp(nat, 500); s.ok; s = waitTcp(nat, 300)) {
            if ((s.flags & RST) && s.dport == 51000) sawRst = true;
            if (!s.data.empty() && s.dport == 51000) staleData++; // 追い出した接続のデータは渡さない
            if (s.flags == (SYN | ACK) && s.dport == 51100) sawSynAck = true;
        }
        CHECK_EQ(sawRst, true);
        CHECK_EQ(staleData, 0);
        CHECK_EQ(sawSynAck, true);
        CHECK_EQ(nat.tcpCount(), 64);
        for (Sock fd : fds) close(fd);
        const Sock fdExtra = acceptFor(nat, listener, extra.sport);
        close(fdExtra);
    }
    {
        HostNat::Config cfg;
        cfg.udpIdleMs = 300;
        cfg.tcpIdleMs = 300;
        HostNat nat(cfg);
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 43000, kGw, udpPort, Bytes(1, 7)));
        CHECK_EQ(nat.udpCount(), 1);
        Guest g = {nat, 52000, tcpPort, 5000, 0, 4096};
        const Sock fd = g.open(listener, 1460);
        const Seg s = waitTcp(nat); // 期限が来て RST が届く
        CHECK_EQ(s.flags, RST | ACK);
        CHECK_EQ(s.seq, g.ack);
        CHECK_EQ(nat.tcpCount(), 0);
        noFrame(nat, 350);
        CHECK_EQ(nat.udpCount(), 0);
        char c;
        CHECK_EQ(readable(fd), true);
        CHECK_EQ(recv(fd, &c, 1, MSG_DONTWAIT) <= 0, true); // ホストの側も閉じている
        close(fd);
    }
    {
        // X68000 を止めている間 (pump() が呼ばれない) に期限が過ぎた組は、そのあと届いた答えを X68000 に渡さずに閉じる。
        // X68000 が同じ組で送り直しても、古い組は使わない (新しいソケットから出る)
        unsigned port2 = 0;
        const Sock udp2 = localSocket(SOCK_DGRAM, port2); // 前の試験の残りを読まないよう、別のソケット
        HostNat::Config cfg;
        cfg.udpIdleMs = 300;
        HostNat nat(cfg);
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 43001, kGw, port2, Bytes(1, 8)));
        char buf[4] = {};
        sockaddr_in from = {}, from2 = {};
        socklen_t fl = sizeof from, fl2 = sizeof from2;
        ssize_t n = readable(udp2) ? recvfrom(udp2, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&from, &fl) : -1;
        CHECK_EQ(n, 1);
        CHECK_EQ(buf[0], 8);
        usleep(400 * 1000);
        CHECK_EQ(sendto(udp2, "r", 1, 0, (sockaddr*)&from, fl), 1);
        usleep(50 * 1000);
        CHECK_EQ(noFrame(nat, 100), true);
        CHECK_EQ(nat.udpCount(), 0);
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 43002, kGw, port2, Bytes(1, 9)));
        n = readable(udp2) ? recvfrom(udp2, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&from, &fl) : -1;
        CHECK_EQ(n, 1);
        usleep(400 * 1000); // pump() を呼ばずに期限を過ぎる
        sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 43002, kGw, port2, Bytes(1, 10)));
        n = readable(udp2) ? recvfrom(udp2, buf, sizeof buf, MSG_DONTWAIT, (sockaddr*)&from2, &fl2) : -1;
        CHECK_EQ(n, 1);
        CHECK_EQ(buf[0], 10);
        CHECK_EQ(nat.udpOpenedForTest(), 3u); // 期限の過ぎた組は使わず、作り直した
        CHECK_EQ(nat.udpCount(), 1);
        // 受け取って X68000 に渡す前だった答えも、期限が過ぎたら捨てる
        CHECK_EQ(sendto(udp2, "1", 1, 0, (sockaddr*)&from2, fl2), 1);
        CHECK_EQ(sendto(udp2, "2", 1, 0, (sockaddr*)&from2, fl2), 1);
        usleep(50 * 1000);
        const Ip first = parseIp(waitFrame(nat));
        CHECK_EQ(first.ok, true);
        usleep(400 * 1000); // 1ms 以上たってから receive() を呼ぶので、先に期限を見る
        CHECK_EQ(noFrame(nat, 100), true);
        close(udp2);
    }
    {
        // TCP も同じ: 期限の過ぎた接続に届いたものは渡さず、RST で閉じる (ホストから届いたとき、X68000 から届いたとき)
        HostNat nat;
        Guest a = {nat, 52100, tcpPort, 5100, 0, 4096};
        const Sock fdA = a.open(listener, 1460);
        CHECK_EQ(noFrame(nat, 50), true);
        nat.ageTcpForTest(3 * 60 * 60 * 1000); // pump() を呼ばずに 3 時間たった
        CHECK_EQ(::send(fdA, "late", 4, 0), 4);
        usleep(50 * 1000);
        Seg s = waitTcp(nat);
        CHECK_EQ(s.flags & RST, RST);
        CHECK_EQ(s.data.empty(), true);
        CHECK_EQ(nat.tcpCount(), 0);
        close(fdA);

        Guest b = {nat, 52101, tcpPort, 5200, 0, 4096};
        const Sock fdB = b.open(listener, 1460);
        CHECK_EQ(noFrame(nat, 50), true);
        nat.ageTcpForTest(3 * 60 * 60 * 1000);
        b.send(ACK | PSH, "late"); // pump() より先に X68000 から届く
        s = waitTcp(nat);
        CHECK_EQ(s.flags & RST, RST);
        CHECK_EQ(nat.tcpCount(), 0);
        usleep(50 * 1000);
        char c;
        CHECK_EQ(recv(fdB, &c, 1, MSG_DONTWAIT) <= 0, true); // X68000 のデータはホストに渡していない
        close(fdB);
        while (waitTcp(nat, 100).ok) {
        } // 消えた接続へのセグメントとして、もう 1 つ RST が来る

        // 期限が過ぎる前に受け取って、X68000 に渡す前だったフレームも捨てる
        Guest q = {nat, 52102, tcpPort, 5300, 0, 65535};
        const Sock fdQ = q.open(listener, 1460);
        CHECK_EQ(noFrame(nat, 50), true);
        const std::string big(4000, 'q');
        CHECK_EQ(::send(fdQ, big.data(), big.size(), 0), (ssize_t)big.size());
        usleep(50 * 1000);
        s = waitData(nat, q.ack); // 1 つだけ受け取る (残りは列にある)
        CHECK_EQ(s.data.size(), 1460u);
        CHECK_EQ(nat.queuedForTest() > 0, true);
        nat.ageTcpForTest(3 * 60 * 60 * 1000);
        usleep(2000); // receive() がホストを見るのは 1ms に 1 回 (X68000 を止めていたなら、もっと時間がたっている)
        // RST が 2 つ (ACK された所と、送った一番先) だけ来て、列にあったデータは来ない
        int rsts = 0, datas = 0;
        for (Seg x = waitTcp(nat, 300); x.ok; x = waitTcp(nat, 300)) {
            if (x.flags & RST) rsts++;
            if (!x.data.empty()) datas++;
        }
        CHECK_EQ(rsts, 2);
        CHECK_EQ(datas, 0);
        CHECK_EQ(nat.tcpCount(), 0);
        close(fdQ);
    }
    close(udpFd);
    close(listener);
}

// reset() (ステートを読んだあと): 接続をすべて閉じる。X68000 が古い接続の続きを送ると RST を返し、新しい接続はつなげる
void testReset() {
    unsigned udpPort = 0, tcpPort = 0;
    const Sock udpFd = localSocket(SOCK_DGRAM, udpPort);
    const Sock listener = localSocket(SOCK_STREAM, tcpPort);
    HostNat nat;
    sendFrame(nat, udpFrame(HostNat::GATEWAY_MAC, kGuest, 44000, kGw, udpPort, Bytes(1, 7)));
    Guest g = {nat, 53000, tcpPort, 5000, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    CHECK_EQ(::send(fd, "queued", 6, 0), 6);
    Seg s = waitData(nat, g.ack); // 1 つ受け取り、ACK は返さない (送り直しが待っている状態)
    CHECK_EQ(s.data == "queued", true);
    CHECK_EQ(nat.tcpCount(), 1);
    CHECK_EQ(nat.udpCount(), 1);
    // X68000 へ渡す前のフレームが残っている状態にする (ARP の答え 2 つ。まだ receive() で取り出していない)
    for (int i = 0; i < 2; i++) {
        Bytes a;
        addBytes(a, kBroadcast, 6);
        addBytes(a, kGuestMac, 6);
        for (unsigned v : {0x0806u, 1u, 0x0800u, 0x0604u, 1u}) add16(a, v);
        addBytes(a, kGuestMac, 6);
        add32(a, kGuest);
        a.insert(a.end(), 6, 0);
        add32(a, kGw);
        sendFrame(nat, a);
    }
    nat.reset();
    CHECK_EQ(nat.tcpCount(), 0);
    CHECK_EQ(nat.udpCount(), 0);
    CHECK_EQ(noFrame(nat, 30), true); // X68000 には何も送らない
    char c;
    CHECK_EQ(readable(fd), true);
    CHECK_EQ(recv(fd, &c, 1, MSG_DONTWAIT) <= 0, true); // ホストの側は閉じている
    close(fd);
    // 古い接続の続きには RST
    g.send(ACK | PSH, "stale");
    s = waitTcp(nat);
    CHECK_EQ(s.flags, RST);
    CHECK_EQ(s.seq, g.ack);
    // 同じポートから、新しくつなげる
    Guest h = {nat, 53000, tcpPort, 900000, 0, 4096};
    const Sock fd2 = h.open(listener, 1460);
    h.send(ACK | PSH, "fresh");
    CHECK_EQ(readHost(nat, fd2, 5) == "fresh", true);
    close(fd2);
    close(udpFd);
    close(listener);
}

// ウィンドウの右端と FIN。FIN もシーケンス番号を 1 つ使うので、ウィンドウの中にあるときだけ受け取る:
// データがウィンドウの残りをちょうど埋めたときの FIN と、ウィンドウが 0 のときの FIN は、ACK しない
void testTcpFinWindow() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat nat;
    Guest g = {nat, 50070, port, 100, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    // NAT がホストのソケットに書くのを止めて送り、NAT のバッファ (32768 バイト) を残り 768 バイトまで埋める
    nat.holdHostWrites(true);
    std::string sent;
    unsigned wnd = 65535;
    for (int i = 0; i < 32; i++) {
        std::string data(1000, (char)('a' + i % 26));
        g.send(ACK, data);
        const Seg s = waitTcp(nat);
        CHECK_EQ(s.ack, g.seq);
        wnd = s.wnd;
        sent += data;
    }
    CHECK_EQ(wnd, 768);
    // ウィンドウの残りをちょうど埋めるデータ + FIN: データは受け取り、FIN は受け取らない (ウィンドウの右端の外)
    const std::string fill(wnd, 'Z');
    g.send(ACK | FIN, fill);
    Seg s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq - 1); // FIN の分は ACK していない
    CHECK_EQ(s.wnd, 0);
    sent += fill;
    g.seq--; // FIN は届いていないので、次も同じシーケンス番号から
    // ウィンドウが 0 のとき: FIN だけ、データ + FIN、データだけ。どれも受け取らず、今の位置の ACK を返す
    for (int k = 0; k < 3; k++) {
        sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq, g.ack, k == 2 ? ACK : ACK | FIN, 4096, k == 0 ? "" : "more"));
        s = waitTcp(nat);
        CHECK_EQ(s.flags, ACK);
        CHECK_EQ(s.ack, g.seq);
        CHECK_EQ(s.wnd, 0);
    }
    // ウィンドウが 0 でも、次のシーケンス番号ちょうどの空の ACK には何も返さない (ACK の応酬にしない)
    g.send(ACK);
    CHECK_EQ(noFrame(nat, 30), true);
    CHECK_EQ(hostSilent(nat, fd, 30), true);
    // ホストに書くのを再開する: 全部届くが、まだ読み終わり (EOF) にならない (FIN を受け取っていない)。
    // ウィンドウが開いた知らせが来る
    nat.holdHostWrites(false);
    std::vector<Bytes> seen;
    bool eof = false;
    CHECK_EQ(readHost(nat, fd, sent.size(), &eof, &seen) == sent, true);
    CHECK_EQ(eof, false);
    bool opened = false;
    for (const Bytes& f : seen) {
        const Seg u = parseTcp(f);
        if (u.ok && u.ack == g.seq && u.wnd >= 1460) opened = true;
    }
    CHECK_EQ(opened, true);
    CHECK_EQ(hostSilent(nat, fd), true);
    // FIN を送り直すと、今度は受け取る
    g.send(ACK | FIN);
    s = waitTcp(nat);
    CHECK_EQ(s.ack, g.seq);
    readHost(nat, fd, 1, &eof);
    CHECK_EQ(eof, true);
    close(fd);
    close(listener);
}

// シーケンス番号が 0xffffffff をまたぐ (X68000 の側も NAT の側も)。データ、ACK、FIN、前と一部が重なる送り直し。
// ウィンドウの判定の計算があふれないこと (次のシーケンス番号から 0x7fffffff 先のデータ)
void testTcpSeqWrap() {
    unsigned port = 0;
    const Sock listener = localSocket(SOCK_STREAM, port);
    HostNat::Config cfg;
    cfg.firstIss = 0xfffffff8;
    HostNat nat(cfg);
    Guest g = {nat, 50080, port, 0xfffffffa, 0, 4096};
    const Sock fd = g.open(listener, 1460);
    CHECK_EQ(g.ack, 0xfffffff9);
    CHECK_EQ(g.seq, 0xfffffffb);
    // X68000 -> ホスト: 10 バイトで 0 をまたぐ
    g.send(ACK | PSH, "0123456789");
    CHECK_EQ(g.seq, 5);
    Seg s = waitTcp(nat);
    CHECK_EQ(s.ack, 5);
    CHECK_EQ(readHost(nat, fd, 10) == "0123456789", true);
    // 前と一部が重なる送り直し (0xfffffffe からの 12 バイト。後ろの 5 バイトだけが新しい)
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, 0xfffffffe, g.ack, ACK | PSH, 4096, "3456789abcde"));
    g.seq = 10;
    s = waitTcp(nat);
    CHECK_EQ(s.ack, 10);
    CHECK_EQ(readHost(nat, fd, 5) == "abcde", true);
    // 0 をまたぐ前の古い複製は、ホストに渡さない
    sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, 0xfffffffb, g.ack, ACK | PSH, 4096, "0123"));
    s = waitTcp(nat);
    CHECK_EQ(s.ack, 10);
    // 次のシーケンス番号から 0x7fffffff、0x80000000 先のデータ (ウィンドウの外): 受け取らず、今の位置の ACK を返す
    for (uint32_t far : {0x7fffffffu, 0x7ffffffeu, 0x80000000u}) {
        sendFrame(nat, tcpFrame(kGw, g.sport, g.dport, g.seq + far, g.ack, ACK | PSH, 4096, "xyz"));
        s = waitTcp(nat);
        CHECK_EQ(s.flags, ACK);
        CHECK_EQ(s.ack, 10);
    }
    CHECK_EQ(hostSilent(nat, fd), true);

    // ホスト -> X68000: 20 バイトで 0 をまたぐ。ACK も 0 をまたいで進む
    CHECK_EQ(::send(fd, "ABCDEFGHIJKLMNOPQRST", 20, 0), 20);
    s = waitData(nat, 0xfffffff9);
    CHECK_EQ(s.data == "ABCDEFGHIJKLMNOPQRST", true);
    g.ack = 0xfffffffd; // 4 バイトだけ ACK する (まだ 0 の手前)
    g.send(ACK);
    g.ack = 13;         // 残りを ACK する (0 をまたぐ)
    g.send(ACK);
    CHECK_EQ(::send(fd, "uvw", 3, 0), 3);
    s = waitData(nat, 13);
    CHECK_EQ(s.data == "uvw", true);
    g.ack = 16;
    g.send(ACK);
    // 閉じる
    close(fd);
    s = waitData(nat, 16);
    CHECK_EQ(s.flags, FIN | ACK);
    g.ack = 17;
    g.send(ACK | FIN);
    s = waitTcp(nat);
    CHECK_EQ(s.ack, 11);
    noFrame(nat, 5);
    CHECK_EQ(nat.tcpCount(), 0);

    // X68000 の FIN が 0xffffffff にあるとき (FIN の次が 0)
    Guest h = {nat, 50081, port, 0xfffffffb, 0, 4096};
    const Sock fd2 = h.open(listener, 1460);
    h.send(ACK | PSH | FIN, "abc"); // データ 0xfffffffc-0xfffffffe、FIN 0xffffffff
    CHECK_EQ(h.seq, 0);
    s = waitTcp(nat);
    CHECK_EQ(s.ack, 0);
    bool eof = false;
    CHECK_EQ(readHost(nat, fd2, 10, &eof) == "abc", true);
    CHECK_EQ(eof, true);
    close(fd2);
    close(listener);
}

} // namespace

int main() {
    testArp();
    testIcmp();
    testDhcp();
    testUdp();
    testTcp();
    testTcpRetransmit();
    testTcpRetransmitQueueFull();
    testTcpGuestRstDropsQueued();
    testTcpRefused();
    testTcpBackPressure();
    testTcpBadSegments();
    testChecksum();
    testMalformed();
    testLimits();
    testReset();
    testTcpFinWindow();
    testTcpSeqWrap();
    return finish();
}
