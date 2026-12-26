// ホスト版の Neptune-X のフレームの送受信の口。説明は host_ether.h
#include "host_ether.h"

#include <stdio.h>
#include <string.h>

#include <atomic>
#include <thread>

#ifndef _WIN32
#include "host_nat.h"
#endif
#include "platform/ether_peer.h"
#include "platform/frame_ring.h"
#include "platform/settings.h"

#ifdef PIX68K_HAVE_PCAP
#include <pcap.h>
#include <poll.h>
#endif

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __linux__
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {

#ifdef PIX68K_HAVE_PCAP
// libpcap。受け取るハンドルと送るハンドルを分ける (1 つのハンドルを 2 つのスレッドから使わない)
class PcapLink : public x68k::EtherLink {
public:
    ~PcapLink() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (rx_) pcap_close(rx_);
        if (tx_) pcap_close(tx_);
    }
    bool open(const char* dev, const uint8_t mac[6], char* err, size_t errSize) {
        char ebuf[PCAP_ERRBUF_SIZE] = {};
        rx_ = pcap_create(dev, ebuf);
        if (!rx_) return fail(err, errSize, ebuf);
        pcap_set_snaplen(rx_, 2048);
        pcap_set_promisc(rx_, 1);
        pcap_set_timeout(rx_, 10);
        pcap_set_immediate_mode(rx_, 1);
        if (pcap_activate(rx_) < 0) return fail(err, errSize, pcap_geterr(rx_));
        if (pcap_datalink(rx_) != DLT_EN10MB) return fail(err, errSize, "not an Ethernet interface");
        // ホストの OS 自身が送ったフレーム (ARP の要求など) もゲストへ届けるため、送信の向きも受け取る (PCAP_D_IN では
        // 落ちる)。そのままでは、ゲストが tx_ から送ったフレームも rx_ に戻ってくる (Linux の packet socket も macOS の
        // BPF も、送ったのとは別のハンドルには見せる) ので、送り元がゲストの MAC アドレスのフレームはフィルタで外す。
        // 宛先と送り元の MAC アドレスは起動時の値 (neptune_mac)。X68000 の側が PAR を変えると、新しい MAC アドレス宛ての
        // ユニキャストは届かず、新しい MAC アドレスから送ったフレームは戻ってくる (#485)
        pcap_setdirection(rx_, PCAP_D_INOUT);
        char filter[128];
        snprintf(filter, sizeof filter,
                 "(ether dst %02x:%02x:%02x:%02x:%02x:%02x or ether broadcast or ether multicast)"
                 " and not ether src %02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        // フィルタがなければ、ほかの機械宛てのフレームとゲストが送ったフレームが全部入るので、設定できなければ開かない
        bpf_program prog;
        if (pcap_compile(rx_, &prog, filter, 1, PCAP_NETMASK_UNKNOWN) != 0) return fail(err, errSize, pcap_geterr(rx_));
        const int set = pcap_setfilter(rx_, &prog);
        pcap_freecode(&prog);
        if (set != 0) return fail(err, errSize, pcap_geterr(rx_));
        // 受け取るスレッドは待たずに読み、poll() で 100ms までフレームを待つ (止めるときに pcap_next_ex() で
        // ずっと待たないように)
        if (pcap_setnonblock(rx_, 1, ebuf) < 0) return fail(err, errSize, ebuf);
        fd_ = pcap_get_selectable_fd(rx_);
        if (fd_ < 0) return fail(err, errSize, "cannot wait for frames on this interface");
        tx_ = pcap_open_live(dev, 64, 0, 10, ebuf);
        if (!tx_) return fail(err, errSize, ebuf);
        thread_ = std::thread([this] { run(); });
        return true;
    }
    void send(const uint8_t* f, int len) override { pcap_inject(tx_, f, (size_t)len); }
    int receive(uint8_t* buf, int cap) override { return ring_.pop(buf, cap); }

private:
    static bool fail(char* err, size_t errSize, const char* msg) {
        snprintf(err, errSize, "pcap: %s", msg);
        return false;
    }
    void run() {
        while (!stop_) {
            // 待たずに読み、なかったときだけ poll() で 100ms まで待つ (libpcap の中に残っているものを先に読む)
            pcap_pkthdr* h;
            const u_char* data;
            const int r = pcap_next_ex(rx_, &h, &data);
            if (r < 0) return;
            if (r == 0) {
                pollfd p = {fd_, POLLIN, 0};
                poll(&p, 1, 100);
                continue;
            }
            if (h->caplen == h->len && h->caplen >= (unsigned)MIN_FRAME && h->caplen <= (unsigned)MAX_FRAME)
                ring_.push(data, (int)h->caplen);
        }
    }

    pcap_t* rx_ = nullptr;
    pcap_t* tx_ = nullptr;
    int fd_ = -1;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    platform::FrameRing<64> ring_;
};
#endif

#ifdef _WIN32
// Windows: Npcap の wpcap.dll を実行するときに読む (ビルドに Npcap の SDK は要らない。Npcap が入っていなければ、
// その旨を出して pcap なしで動く)。使う関数と型は libpcap の pcap.h と同じ形で、ここに書く
namespace npcap {

struct pcap_t; // 中身は見ない
struct pcap_pkthdr {
    struct {
        long tv_sec, tv_usec; // Windows の struct timeval (long が 2 つ)
    } ts;
    uint32_t caplen, len;
};
struct pcap_if_t {
    pcap_if_t* next;
    char* name;
    char* description;
    void* addresses;
    uint32_t flags;
};
constexpr int ERRBUF_SIZE = 256;
constexpr int DLT_EN10MB = 1;
constexpr uint32_t IF_LOOPBACK = 1; // pcap_if_t の flags の PCAP_IF_LOOPBACK
enum direction_t { D_INOUT = 0, D_IN, D_OUT }; // pcap_direction_t

struct Api {
    pcap_t* (*create)(const char*, char*);
    int (*set_snaplen)(pcap_t*, int);
    int (*set_promisc)(pcap_t*, int);
    int (*set_timeout)(pcap_t*, int);
    int (*set_immediate_mode)(pcap_t*, int);
    int (*activate)(pcap_t*);
    int (*datalink)(pcap_t*);
    int (*setdirection)(pcap_t*, direction_t);
    char* (*geterr)(pcap_t*);
    pcap_t* (*open_live)(const char*, int, int, int, char*);
    int (*sendpacket)(pcap_t*, const uint8_t*, int);
    int (*next_ex)(pcap_t*, pcap_pkthdr**, const uint8_t**);
    void (*close)(pcap_t*);
    int (*findalldevs)(pcap_if_t**, char*);
    void (*freealldevs)(pcap_if_t*);
};

template <class F>
bool load(HMODULE dll, const char* name, F& f) {
    f = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
    return f != nullptr;
}

// wpcap.dll を読んで関数を集める。一度だけ読み、読めなければ nullptr (err に理由)。Npcap は System32\Npcap に
// wpcap.dll を置くので、そこを先に探す (同じディレクトリの Packet.dll も一緒に読めるよう、場所を書いて読む)。
// なければ、WinPcap と同じ場所 (System32) に入れる設定の Npcap のために、System32 を探す (exe のフォルダや
// カレントディレクトリ、PATH は探さない。そこに置かれた別の wpcap.dll を読まないように)
const Api* api(char* err, size_t errSize) {
    static Api a;
    static int state = 0; // 0: まだ、1: 読めた、-1: 読めなかった
    static char why[200];
    if (state == 0) {
        HMODULE dll = nullptr;
        char path[MAX_PATH];
        const UINT n = GetSystemDirectoryA(path, MAX_PATH);
        if (n != 0 && n + sizeof "\\Npcap\\wpcap.dll" <= MAX_PATH) {
            strcat(path, "\\Npcap\\wpcap.dll");
            // 頼る DLL (Packet.dll など) も、そのフォルダと System32 だけで探す
            dll = LoadLibraryExA(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        if (dll == nullptr) dll = LoadLibraryExA("wpcap.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dll == nullptr) {
            snprintf(why, sizeof why, "Npcap is not installed (no wpcap.dll; get it from https://npcap.com/)");
            state = -1;
        } else {
            const bool ok = load(dll, "pcap_create", a.create) && load(dll, "pcap_set_snaplen", a.set_snaplen) &&
                            load(dll, "pcap_set_promisc", a.set_promisc) && load(dll, "pcap_set_timeout", a.set_timeout) &&
                            load(dll, "pcap_set_immediate_mode", a.set_immediate_mode) &&
                            load(dll, "pcap_activate", a.activate) && load(dll, "pcap_datalink", a.datalink) &&
                            load(dll, "pcap_setdirection", a.setdirection) && load(dll, "pcap_geterr", a.geterr) &&
                            load(dll, "pcap_open_live", a.open_live) &&
                            load(dll, "pcap_sendpacket", a.sendpacket) && load(dll, "pcap_next_ex", a.next_ex) &&
                            load(dll, "pcap_close", a.close) && load(dll, "pcap_findalldevs", a.findalldevs) &&
                            load(dll, "pcap_freealldevs", a.freealldevs);
            if (!ok) {
                snprintf(why, sizeof why, "wpcap.dll is too old (install a current Npcap from https://npcap.com/)");
                state = -1;
            } else {
                state = 1;
            }
        }
    }
    if (state < 0) {
        snprintf(err, errSize, "%s", why);
        return nullptr;
    }
    return &a;
}

} // namespace npcap

// Npcap。受け取るハンドルと送るハンドルを分ける (1 つのハンドルを 2 つのスレッドから使わない)。POSIX 版の PcapLink と
// 同じ設定にする。受け取るスレッドは、Npcap の読み出しの時間切れ (10ms。届かなくても戻る) ごとに止めるかを見る
class PcapLink : public x68k::EtherLink {
public:
    explicit PcapLink(const npcap::Api& a) : a_(a) {}
    ~PcapLink() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (rx_) a_.close(rx_);
        if (tx_) a_.close(tx_);
    }
    bool open(const char* dev, const uint8_t mac[6], char* err, size_t errSize) {
        char ebuf[npcap::ERRBUF_SIZE] = {};
        rx_ = a_.create(dev, ebuf);
        if (!rx_) {
            listDevices();
            return fail(err, errSize, ebuf);
        }
        a_.set_snaplen(rx_, 2048);
        a_.set_promisc(rx_, 1);
        a_.set_timeout(rx_, 10);
        a_.set_immediate_mode(rx_, 1);
        if (a_.activate(rx_) < 0) {
            // 名前の違い (Windows の名前は \Device\NPF_{...}) が多いので、使える名前を標準エラーに並べる (err に入れると
            // 長さで切れる)
            listDevices();
            return fail(err, errSize, a_.geterr(rx_));
        }
        if (a_.datalink(rx_) != npcap::DLT_EN10MB) {
            listDevices();
            return fail(err, errSize, "not an Ethernet interface");
        }
        a_.setdirection(rx_, npcap::D_IN); // 自分が送ったフレームは受け取らない (Npcap では効かないことがある)
        // BPF は使わず、受け取るスレッドで絞る (run())。X68000 の側は MAC アドレス (PAR) を変えられ、Npcap は BPF を
        // 差し替えると受け取り済みのフレームを捨てるので、BPF を設定し直す方法では切り替えの前後でフレームを落とす
        startMac_ = macValue(mac);
        tx_ = a_.open_live(dev, 64, 0, 10, ebuf);
        if (!tx_) {
            listDevices();
            return fail(err, errSize, ebuf);
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }
    void send(const uint8_t* f, int len) override {
        // Npcap は自分が送ったフレームも受け取るので、送り元の MAC アドレスを覚え、受け取る側で捨てる
        if (len >= 12) rememberSrc(macValue(f + 6));
        a_.sendpacket(tx_, f, len);
    }
    int receive(uint8_t* buf, int cap) override { return ring_.pop(buf, cap); }

private:
    static bool fail(char* err, size_t errSize, const char* msg) {
        snprintf(err, errSize, "pcap: %s", msg);
        return false;
    }
    // Npcap が見つけたインタフェースの名前と説明を標準エラーに出す。ループバック (\Device\NPF_Loopback。イーサネットでは
    // ないので使えない) は出さない
    void listDevices() {
        npcap::pcap_if_t* all = nullptr;
        char ebuf[npcap::ERRBUF_SIZE];
        if (a_.findalldevs(&all, ebuf) != 0 || all == nullptr) return;
        fprintf(stderr, "neptune: interfaces found by Npcap (write as pcap:NAME):\n");
        for (npcap::pcap_if_t* d = all; d != nullptr; d = d->next)
            if (!(d->flags & npcap::IF_LOOPBACK))
                fprintf(stderr, "  %s  %s\n", d->name, d->description ? d->description : "");
        a_.freealldevs(all);
    }
    static uint64_t macValue(const uint8_t* m) {
        uint64_t v = 0;
        for (int i = 0; i < 6; i++) v = v << 8 | m[i];
        return v | 1ull << 48; // 0 (まだない) と分けるため
    }
    // 送り元に使った MAC アドレスを覚える (X68000 の側が使ったものを SRC_SLOTS 個まで。あふれたら古いものから捨てる)。
    // X68000 が以前使った MAC アドレスを、あとでほかの機械が使うと、その機械からのフレームは受け取れない (まれなので許す)
    void rememberSrc(uint64_t v) {
        for (auto& s : srcs_)
            if (s.load(std::memory_order_relaxed) == v) return;
        srcs_[srcNext_++ % SRC_SLOTS].store(v, std::memory_order_relaxed);
    }
    bool sentFrom(uint64_t v) const {
        for (const auto& s : srcs_)
            if (s.load(std::memory_order_relaxed) == v) return true;
        return false;
    }
    void run() {
        while (!stop_) {
            npcap::pcap_pkthdr* h;
            const uint8_t* data;
            const int r = a_.next_ex(rx_, &h, &data);
            if (r < 0) return;
            if (r == 0) continue; // 時間切れ
            if (h->caplen < 12) continue;
            // 自分が送ったもの (Npcap は自分が送ったフレームも受け取る) を捨てる
            if (sentFrom(macValue(data + 6))) continue;
            // 宛先で絞る: ブロードキャストとマルチキャスト、起動したときの MAC アドレス、送り元に使った MAC アドレス宛てだけを
            // リングに入れる (Windows 自身の通信でリングが埋まらないように)。最後は Neptune-X が PAR で見分ける
            const uint64_t dst = macValue(data);
            if (!(data[0] & 1) && dst != startMac_ && !sentFrom(dst)) continue;
            if (h->caplen == h->len && h->caplen >= (unsigned)MIN_FRAME && h->caplen <= (unsigned)MAX_FRAME)
                ring_.push(data, (int)h->caplen);
        }
    }

    const npcap::Api& a_;
    npcap::pcap_t* rx_ = nullptr;
    npcap::pcap_t* tx_ = nullptr;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    uint64_t startMac_ = 0; // 起動したときの MAC アドレス (macValue() の値)
    static constexpr unsigned SRC_SLOTS = 8;
    std::atomic<uint64_t> srcs_[SRC_SLOTS] = {}; // 送り元に使った MAC アドレス (0 は空き)
    unsigned srcNext_ = 0;                        // 送るスレッドだけが使う
    platform::FrameRing<64> ring_;
};
#endif

#ifdef __linux__
// Linux の tap デバイス
class TapLink : public x68k::EtherLink {
public:
    ~TapLink() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (fd_ >= 0) close(fd_);
    }
    bool open(const char* name, char* err, size_t errSize) {
        fd_ = ::open("/dev/net/tun", O_RDWR);
        if (fd_ < 0) {
            snprintf(err, errSize, "tap: cannot open /dev/net/tun");
            return false;
        }
        ifreq ifr;
        memset(&ifr, 0, sizeof ifr);
        ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
        snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
        if (ioctl(fd_, TUNSETIFF, &ifr) < 0) {
            snprintf(err, errSize, "tap: cannot attach to %s (create it with ip tuntap and allow your user)", name);
            return false;
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }
    void send(const uint8_t* f, int len) override {
        if (write(fd_, f, (size_t)len) < 0) {
            // 送れなければ捨てる
        }
    }
    int receive(uint8_t* buf, int cap) override { return ring_.pop(buf, cap); }

private:
    void run() {
        uint8_t buf[2048];
        while (!stop_) {
            pollfd p = {fd_, POLLIN, 0};
            if (poll(&p, 1, 10) <= 0) continue;
            const ssize_t n = read(fd_, buf, sizeof buf);
            if (n >= MIN_FRAME && n <= MAX_FRAME) ring_.push(buf, (int)n);
        }
    }

    int fd_ = -1;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    platform::FrameRing<64> ring_;
};
#endif

} // namespace

bool isHostNatLink(const char* spec) { return strcmp(spec, "nat") == 0; }

#ifdef _WIN32
// nat は POSIX のソケットで書いたので、Windows 版には入れていない (openHostEtherLink() が使えないと知らせる)
void hostEtherDropConnections(x68k::EtherLink*) {}
#else
// 最後に開いた nat の口 (x68k は RTTI なしで作るので、dynamic_cast の代わりにポインタを比べて見分ける)
static HostNat* sNat = nullptr;

void hostEtherDropConnections(x68k::EtherLink* link) {
    if (link && link == sNat) sNat->reset();
}
#endif

x68k::EtherLink* openHostEtherLink(const char* spec, const uint8_t mac[6], char* err, size_t errSize) {
    if (isHostNatLink(spec)) {
#ifdef _WIN32
        snprintf(err, errSize, "nat: not available on Windows");
        return nullptr;
#else
        HostNat* nat = new HostNat;
        sNat = nat;
        const uint32_t dns = nat->dnsAddr();
        if (dns)
            printf("neptune: nat: X68000 10.0.2.15/24 (DHCP), gateway 10.0.2.2 (this host), DNS 10.0.2.3 -> %u.%u.%u.%u\n",
                   dns >> 24, dns >> 16 & 0xff, dns >> 8 & 0xff, dns & 0xff);
        else
            printf("neptune: nat: X68000 10.0.2.15/24 (DHCP), gateway 10.0.2.2 (this host), DNS 10.0.2.3 -> none "
                   "(no IPv4 nameserver in /etc/resolv.conf)\n");
        return nat;
#endif
    }
#ifndef _WIN32
    sNat = nullptr; // nat でない口を開いた (前の nat の口は閉じてある)
#endif
    const char* arg = "";
    switch (platform::parseNeptuneLink(spec, arg)) {
    case platform::NeptuneLink::DEFAULT:
    case platform::NeptuneLink::ECHO: return new platform::EchoPeer;
    case platform::NeptuneLink::LOOPBACK: return new platform::LoopbackLink;
    case platform::NeptuneLink::PCAP: {
#if defined(_WIN32)
        const npcap::Api* a = npcap::api(err, errSize);
        if (a == nullptr) {
            // Npcap がない: 知らせて、pcap なし (echo) で動かす
            fprintf(stderr, "neptune: pcap: %s; using the echo link\n", err);
            if (errSize) err[0] = 0;
            return new platform::EchoPeer;
        }
        PcapLink* l = new PcapLink(*a);
        if (l->open(arg, mac, err, errSize)) return l;
        delete l;
#elif defined(PIX68K_HAVE_PCAP)
        PcapLink* l = new PcapLink;
        if (l->open(arg, mac, err, errSize)) return l;
        delete l;
#else
        (void)mac;
        snprintf(err, errSize, "pcap: this build has no libpcap");
#endif
        return nullptr;
    }
    case platform::NeptuneLink::TAP: {
#ifdef __linux__
        TapLink* l = new TapLink;
        if (l->open(arg, err, errSize)) return l;
        delete l;
#else
        snprintf(err, errSize, "tap: only on Linux");
#endif
        return nullptr;
    }
    case platform::NeptuneLink::ETH:
        // ベアメタル版と同じ設定ファイルを使えるよう、ホスト版では echo にする (警告は main() が出す)
        return new platform::EchoPeer;
    default:
        snprintf(err, errSize, "unknown link '%s' (echo, loopback, pcap:IF, tap:NAME, nat)", spec);
        return nullptr;
    }
}
