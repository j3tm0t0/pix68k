// bt_probe: ベアメタル版と同じ Bluetooth のスタック (src/platform/bt_host.h、#525) を、Linux の HCI のソケットにつないで
// 本物のゲームパッドで確かめる道具。Linux だけ。
//
//   sudo ./bt_probe [-i 0] [-k keys.txt] [-v] [-f] pair   周りを探し、見つけたゲームパッドとペアリングして、入力を表示する
//   sudo ./bt_probe [-i 0] [-k keys.txt] [-v] [-f] wait   登録済みのパッドからの接続を待ち、入力を表示する
//
//   -i <番号>   使うコントローラ (hci0 なら 0)
//   -k <ファイル> リンクキーを保存するファイル (既定は ./bt_probe_keys.txt)。1 行に「アドレス 鍵 (16 進 32 桁) 鍵の種類」
//   -v          HCI のパケットを 16 進で表示する
//   -l          Secure Simple Pairing を使わず、古い方式 (PIN 0000) でペアリングする。DualShock 4 の pair には、これを付ける
//               (付けないと、ペアリングの途中で進まなかった)
//   -f          つながったら全部入りの入力レポート (0x11) に切り替えさせ、ライトバーを青にする
//   -a <アドレス> pair で、探さずにこのアドレスにつなぐ
//
// HCI のユーザーチャネルを使う (Linux の Bluetooth のスタックを通さず、コントローラと直接やりとりする)。
// そのため root の権限が要り、コントローラは DOWN になっていること (sudo hciconfig hci0 down)。
// DualShock 4 は、PS と SHARE をライトバーが速く点滅するまで押し続けるとペアリングの状態になる。
// 終わるときは Ctrl+C。
#include "platform/bt_dualsense.h"
#include "platform/bt_h4.h"
#include "platform/bt_host.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

using namespace platform;

namespace {

// <bluetooth/hci.h> (BlueZ の開発用のパッケージ) が無くてもビルドできるよう、要るものだけここに書く
constexpr int kAfBluetooth = 31, kBtProtoHci = 1, kHciChannelUser = 1;
struct SockaddrHci {
    unsigned short family;
    unsigned short dev;
    unsigned short channel;
};

volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

uint32_t nowMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void dump(const char* dir, uint8_t type, const uint8_t* p, size_t n) {
    printf("%s %02x:", dir, type);
    for (size_t i = 0; i < n && i < 64; i++) printf(" %02x", p[i]);
    printf(n > 64 ? " ...\n" : "\n");
}

struct Probe : BtTransport, BtListener {
    int fd = -1;
    bool verbose = false, wantFull = false, pairing = false;
    const char* keyFile = "bt_probe_keys.txt";
    BtHost host{*this, *this};
    bool ready = false, failed = false, reachedReady = false, keyFailed = false;
    BtInquiryResult target;
    bool haveTarget = false;
    int targetLink = -1; // pair でつなぎにいったパッドのリンク
    int rounds = 0;
    Ds4State last[BtHost::MAX_LINKS];
    bool haveLast[BtHost::MAX_LINKS] = {};
    BtPadKind outputKind[BtHost::MAX_LINKS] = {}; // -f: ライトバーの出力を、どの種類のパッドとして送ったか
    uint32_t readyAt[BtHost::MAX_LINKS] = {};       // フィーチャーレポートを頼んだ時刻
    bool featureSent[BtHost::MAX_LINKS] = {};       // フィーチャーレポート (全部入りに切り替えさせる) を頼んだ
    bool ds5SetupSent[BtHost::MAX_LINKS] = {};      // DualSense に、最初の点滅を消す指示を送った
    uint8_t ds5Seq[BtHost::MAX_LINKS] = {};
    unsigned shortCount = 0, fullCount = 0, ds5Count = 0, badCount = 0;
    uint32_t rateAt = 0;

    bool btSend(uint8_t type, const uint8_t* data, size_t size) override {
        if (verbose) dump(">", type, data, size);
        uint8_t buf[1 + 300];
        if (size > 300) return false;
        buf[0] = type;
        memcpy(buf + 1, data, size);
        return write(fd, buf, size + 1) == (ssize_t)(size + 1);
    }
    void btReady(const BtAddr& local) override {
        char a[18];
        local.format(a);
        printf("controller ready, address %s\n", a);
        ready = true;
    }
    void btFault(const char* what, uint32_t value) override {
        printf("FAULT: %s (%x)\n", what, value);
        failed = true;
    }
    void btInquiryResult(const BtInquiryResult& r) override {
        char a[18];
        r.addr.format(a);
        printf("found %s class %06x rssi %d %s%s\n", a, r.cod, r.rssi, r.name ? r.name : "", btCodIsGamepad(r.cod) ? " [gamepad]" : "");
        if (!haveTarget && btCodIsGamepad(r.cod)) {
            target = r;
            target.name = nullptr;
            haveTarget = true;
        }
    }
    void btInquiryDone() override {
        if (haveTarget) {
            startConnect();
        } else if (++rounds < 6) {
            printf("no gamepad yet, searching again (%d)\n", rounds);
            host.startInquiry(8);
        } else {
            printf("no gamepad found\n");
            g_stop = 1;
        }
    }
    void startConnect() {
        char a[18];
        target.addr.format(a);
        printf("connecting to %s\n", a);
        targetLink = host.connect(target.addr, target.pageScanMode, target.clockOffset, true);
        if (targetLink < 0) {
            printf("connect() failed\n");
            g_stop = 1;
        }
    }
    bool btAcceptConnection(const BtAddr& addr, uint32_t cod) override {
        uint8_t key[16];
        const bool known = !pairing && btLoadLinkKey(addr, key); // pair の間は、ほかのパッドからの接続を受けない
        char a[18];
        addr.format(a);
        printf("connection request from %s class %06x: %s\n", a, cod, known ? "accept" : "reject (not paired)");
        return known;
    }
    bool btLoadLinkKey(const BtAddr& addr, uint8_t* key) override {
        FILE* f = fopen(keyFile, "r");
        if (!f) return false;
        char line[128], a[18];
        addr.format(a);
        bool found = false;
        while (fgets(line, sizeof line, f)) {
            char la[32], lk[64];
            if (sscanf(line, "%31s %63s", la, lk) != 2 || strcasecmp(la, a) != 0 || strlen(lk) != 32) continue;
            for (int i = 0; i < 16; i++) {
                unsigned v = 0;
                sscanf(lk + i * 2, "%2x", &v);
                key[i] = (uint8_t)v;
            }
            found = true; // 同じアドレスの行がいくつもあれば、後の行が勝つ
        }
        fclose(f);
        return found;
    }
    void btStoreLinkKey(const BtAddr& addr, const uint8_t* key, uint8_t keyType) override {
        char a[18];
        addr.format(a);
        // 鍵が入るので、持ち主だけが読めるファイルにする
        const int kfd = open(keyFile, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        FILE* f = kfd >= 0 ? fdopen(kfd, "a") : nullptr;
        if (kfd >= 0) fchmod(kfd, 0600);
        if (!f) {
            if (kfd >= 0) close(kfd);
            printf("cannot write %s\n", keyFile);
            keyFailed = true;
            return;
        }
        // 前の行が改行で終わっていなくても、新しい行として読めるようにする (空の行は読み飛ばされる)
        fprintf(f, "\n%s ", a);
        for (int i = 0; i < 16; i++) fprintf(f, "%02x", key[i]);
        fprintf(f, " %u\n", keyType);
        const bool bad = ferror(f) != 0;
        if (fclose(f) != 0 || bad) {
            printf("cannot write %s\n", keyFile);
            keyFailed = true;
            return;
        }
        printf("link key stored for %s (type %u) in %s\n", a, keyType, keyFile);
    }
    void btForgetLinkKey(const BtAddr& addr) override {
        char a[18];
        addr.format(a);
        printf("the stored link key for %s does not match; remove it from %s and pair again\n", a, keyFile);
    }
    void btLinkState(int link, const BtAddr& addr, BtLinkState state, uint16_t reason) override {
        char a[18];
        addr.format(a);
        static const char* const names[] = {"connected", "ready", "closed"};
        printf("link %d %s: %s (reason %x)\n", link, a, names[state], reason);
        if (state == BT_LINK_READY) {
            haveLast[link] = false;
            if (link == targetLink) reachedReady = true;
            outputKind[link] = BT_PAD_UNKNOWN;
            ds5Seq[link] = 0;
            featureSent[link] = ds5SetupSent[link] = false;
            // ライトバーの出力は、全部入りのレポートの番号でパッドの種類が分かってから送る (sendOutput())
            if (wantFull) requestFull(link);
        } else if (state == BT_LINK_CLOSED && pairing && link == targetLink) {
            g_stop = 1;
        }
    }
    void btHidInput(int link, const uint8_t* data, size_t size) override {
        Ds4State s;
        if (haveLast[link]) s = last[link]; // タッチパッドの記録が無いレポートでは、前の状態が残る
        if (!btPadParse(data, size, s)) {
            if (badCount++ < 5) dump("unknown input", 0xA1, data, size);
            return;
        }
        (!s.full ? shortCount : s.kind == BT_PAD_DUALSENSE ? ds5Count : fullCount)++;
        if (wantFull) {
            if (!featureSent[link]) requestFull(link); // 待ち行列が埋まっていて送れなかった
            if (s.kind != BT_PAD_UNKNOWN) {
                // DualSense は、つないだ直後のライトバーの動きが終わってから (bt_pads と同じ)
                const bool ledReady = s.kind != BT_PAD_DUALSENSE || dualSenseSensorTime(data, size) >= DS5_LED_READY_TIME;
                if (outputKind[link] != s.kind && ledReady) sendOutput(link, s.kind);
            } else if (featureSent[link] && outputKind[link] == BT_PAD_UNKNOWN && nowMs() - readyAt[link] >= 500) {
                sendOutput(link, BT_PAD_DS4); // 0.5 秒たっても短いまま: DualShock 4 として
            }
        }
        if (haveLast[link] && s == last[link]) return;
        last[link] = s;
        haveLast[link] = true;
        printf("pad %d [%s] L %3u,%3u R %3u,%3u L2 %3u R2 %3u hat %u buttons %04x", link, !s.full ? "0x01" : s.kind == BT_PAD_DUALSENSE ? "0x31" : "0x11", s.lx, s.ly, s.rx, s.ry,
               s.l2, s.r2, s.hat, s.buttons);
        for (int i = 0; i < 2; i++)
            if (s.touch[i].down) printf(" touch%d %u,%u", i, s.touch[i].x, s.touch[i].y);
        printf("\n");
    }
    // フィーチャーレポート 0x05 を読み、全部入りのレポートに切り替えさせる (bt_pads と同じ)
    void requestFull(int link) {
        if (!host.hidGetReport(link, 3, DS4_FEATURE_CALIBRATION_BT)) return;
        featureSent[link] = true;
        readyAt[link] = nowMs();
    }
    // ライトバーを青に (DualSense は、つないだ直後の点滅を消してから、プレイヤーの LED も)。
    // 送れなかったら、次の入力のときにもう一度 (点滅を消す指示を送れていれば、色と LED だけ)
    void sendOutput(int link, BtPadKind kind) {
        if (kind == BT_PAD_DUALSENSE) {
            uint8_t out[DS5_REPORT_FULL_SIZE];
            if (!ds5SetupSent[link]) {
                dualSenseBuildOutput(out, ds5Seq[link], true);
                if (!host.hidSendOutput(link, out, sizeof out)) return;
                ds5Seq[link]++;
                ds5SetupSent[link] = true;
            }
            dualSenseBuildOutput(out, ds5Seq[link], false, 0, 0, 64, DS5_PLAYER_LED_1);
            if (!host.hidSendOutput(link, out, sizeof out)) return;
            ds5Seq[link]++;
        } else {
            uint8_t out[DS4_REPORT_FULL_SIZE];
            ds4BuildOutput(out, 0, 0, 64);
            if (!host.hidSendOutput(link, out, sizeof out)) return;
        }
        outputKind[link] = kind;
    }
    void btHidControl(int link, const uint8_t* data, size_t size) override {
        printf("pad %d control, %zu bytes:", link, size);
        for (size_t i = 0; i < size && i < 16; i++) printf(" %02x", data[i]);
        printf("\n");
    }
    void btLog(const char* text, uint32_t a, uint32_t b) override { printf("log: %s (%x, %x)\n", text, a, b); }

    void everySecond(uint32_t now) {
        if (now - rateAt < 1000) return;
        rateAt = now;
        if (shortCount || fullCount || ds5Count || badCount)
            printf("reports/s: 0x01 %u, 0x11 %u, 0x31 %u, unknown %u\n", shortCount, fullCount, ds5Count, badCount);
        shortCount = fullCount = ds5Count = badCount = 0;
    }
};

} // namespace

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    static Probe p;
    int dev = 0;
    const char* mode = nullptr;
    const char* addrText = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-i") && i + 1 < argc)
            dev = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-k") && i + 1 < argc)
            p.keyFile = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc)
            addrText = argv[++i];
        else if (!strcmp(argv[i], "-v"))
            p.verbose = true;
        else if (!strcmp(argv[i], "-l"))
            p.host.setSimplePairing(false);
        else if (!strcmp(argv[i], "-f"))
            p.wantFull = true;
        else if (!mode && (!strcmp(argv[i], "pair") || !strcmp(argv[i], "wait")))
            mode = argv[i];
        else
            mode = "";
    }
    if (!mode || !*mode) {
        fprintf(stderr, "usage: bt_probe [-i hci-number] [-k key-file] [-a address] [-v] [-f] [-l] pair|wait\n");
        return 2;
    }
    p.pairing = !strcmp(mode, "pair");
    if (addrText) {
        if (!BtAddr::parse(addrText, p.target.addr)) {
            fprintf(stderr, "bad address: %s\n", addrText);
            return 2;
        }
        p.haveTarget = true;
    }

    p.fd = socket(kAfBluetooth, SOCK_RAW | SOCK_CLOEXEC, kBtProtoHci);
    if (p.fd < 0) {
        perror("socket");
        return 1;
    }
    SockaddrHci sa = {(unsigned short)kAfBluetooth, (unsigned short)dev, (unsigned short)kHciChannelUser};
    if (bind(p.fd, (const sockaddr*)&sa, sizeof sa) < 0) {
        perror("bind (needs root, and the controller must be down: sudo hciconfig hci0 down)");
        return 1;
    }
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);

    p.host.start(nowMs());
    bool started = false;
    while (!g_stop && !p.failed) {
        pollfd pfd = {p.fd, POLLIN, 0};
        const int r = poll(&pfd, 1, 50);
        if (r < 0 && errno != EINTR) {
            perror("poll");
            p.failed = true;
            break;
        }
        if (r > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            fprintf(stderr, "the controller is gone\n");
            p.failed = true;
            break;
        }
        if (r > 0 && (pfd.revents & POLLIN)) {
            uint8_t buf[1 + BtH4Parser::MAX_PACKET];
            const ssize_t n = read(p.fd, buf, sizeof buf);
            if (n <= 0) {
                perror("read");
                p.failed = true;
                break;
            }
            if (p.verbose) dump("<", buf[0], buf + 1, (size_t)n - 1);
            p.host.onPacket(buf[0], buf + 1, (size_t)n - 1);
        }
        const uint32_t now = nowMs();
        p.host.tick(now);
        p.everySecond(now);
        if (p.ready && !started) {
            started = true;
            if (!p.pairing) {
                printf("waiting for a paired pad (press the PS button)\n");
            } else if (p.haveTarget) {
                p.startConnect();
            } else {
                printf("searching; put the pad into pairing mode (DualShock 4: hold PS + SHARE until the light bar flashes quickly)\n");
                p.host.startInquiry(8);
            }
        }
    }
    // つないだままにしない
    for (int i = 0; i < BtHost::MAX_LINKS; i++) p.host.disconnect(i);
    for (int i = 0; i < 20; i++) {
        pollfd pfd = {p.fd, POLLIN, 0};
        if (poll(&pfd, 1, 50) > 0) {
            uint8_t buf[1 + BtH4Parser::MAX_PACKET];
            const ssize_t n = read(p.fd, buf, sizeof buf);
            if (n > 0) p.host.onPacket(buf[0], buf + 1, (size_t)n - 1);
        }
    }
    close(p.fd);
    // pair は、パッドが使えるようになって、鍵を保存できたら成功
    return p.failed || p.keyFailed || (p.pairing && !p.reachedReady) ? 1 : 0;
}
