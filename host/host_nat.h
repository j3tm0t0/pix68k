// ホスト版の Neptune-X の NAT (neptune_link=nat)。root の権限も tap も使わず、X68000 の TCP/IP をホストのソケットに
// つなぎ替える。X68000 からは、次の小さなネットワークに見える:
//   X68000      10.0.2.15 / 255.255.255.0 (DHCP で配る。手で設定してもよい)
//   ゲートウェイ 10.0.2.2  (ホストの 127.0.0.1 につながる。ping に答える)
//   DNS         10.0.2.3  (53 番だけ。ホストの DNS サーバ (Windows 以外は /etc/resolv.conf の最初の nameserver) に転送する。ping に答える)
// 扱うもの:
//   ARP   10.0.2.2 と 10.0.2.3 の問い合わせに GATEWAY_MAC で答える (RFC 826)
//   ICMP  10.0.2.2 と 10.0.2.3 宛ての echo request に答える (RFC 792)。外への ping は通さない
//   DHCP  DISCOVER / REQUEST / INFORM に答え、10.0.2.15 を配る (RFC 2131)
//   UDP   送り元と宛先の組ごとにホストの UDP のソケットを作って中継する (RFC 768)。60 秒使わなければ閉じる
//   TCP   X68000 からつなぐ接続を、ホストの TCP のソケットにつなぎ替える (RFC 793)。X68000 との間の TCP
//         (順序番号、ACK、ウィンドウ、送り直し、FIN) はここで終える。外から X68000 へつなぐことはできない
// 分割された IP のパケットと IPv6 は扱わない (捨てる)。X68000 が送ったパケットは、IP のヘッダ、ICMP、TCP、UDP (0 でないとき) の
// チェックサムを確かめ、合わなければ捨てる。
// X68000 を動かすスレッドの中だけで使う (スレッドは作らない)。ホストのソケットは待たない設定で開き、receive() が
// 1ms に 1 回まで poll() で見る。ステートには入れない。ステートを読むか X68000 をリセットしたら、reset() で接続をすべて捨てる
// (そのあとに X68000 が古い接続の続きを送ってきたら、RST を返す)。
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "x68k/ether_link.h"

class HostNat : public x68k::EtherLink {
public:
    // IP アドレスはホストのバイト順 (10.0.2.2 = 0x0a000202)
    static constexpr uint32_t GATEWAY_IP = 0x0a000202;
    static constexpr uint32_t DNS_IP = 0x0a000203;
    static constexpr uint32_t GUEST_IP = 0x0a00020f;
    static constexpr uint32_t NETMASK = 0xffffff00;
    static constexpr uint8_t GATEWAY_MAC[6] = {0x02, 0x00, 0x0a, 0x00, 0x02, 0x02};

    struct Config {
        uint32_t dnsAddr = 0;     // 10.0.2.3 の転送先 (ホストのバイト順)。0 ならホストの設定から探す
        uint16_t dnsPort = 53;    // 10.0.2.3 の 53 番の転送先のポート (テストで変える)
        unsigned rtoMs = 500;     // TCP の送り直しを始めるまでの時間 (送り直すたびに倍にする。上限 4 秒。4 秒より大きくしても、2 回目からは 4 秒)
        uint32_t firstIss = 0;    // 0 でなければ、最初の TCP の接続でこちらが使う最初のシーケンス番号 (テストで決める)
        unsigned udpIdleMs = 60 * 1000;           // UDP の組を、使わないまま置いておく時間
        unsigned tcpIdleMs = 2 * 60 * 60 * 1000;  // つながった TCP の接続を、やり取りがないまま置いておく時間
    };

    HostNat();
    explicit HostNat(const Config& config);
    ~HostNat() override;
    HostNat(const HostNat&) = delete;
    HostNat& operator=(const HostNat&) = delete;

    // ソケットを使えるようにできなければ、その理由の番号 (Windows の WSAStartup() の答え)。使えるなら 0
    int startError() const;

    void send(const uint8_t* frame, int len) override;
    int receive(uint8_t* buf, int cap) override;

    // TCP の接続と UDP の組をすべて閉じ、X68000 へ渡す前のフレームも捨てる (X68000 には何も送らない)。
    // ステートを読んだあとと、X68000 をリセットしたあとに呼ぶ (それまでの X68000 の接続は、もう続きがない)
    void reset();

    // テスト用。true の間、X68000 から受け取ったデータをホストのソケットに書かずに NAT のバッファ (32768 バイト) に
    // ためる (ホストの相手が受け取らないときと同じ状態を、OS のバッファの大きさによらずに作る)
    void holdHostWrites(bool hold);
    // テスト用: TCP の接続が ms だけ長くやり取りしていなかったことにする (期限を確かめるため)
    void ageTcpForTest(unsigned ms);

    // 10.0.2.3 の転送先 (ホストのバイト順)。見つからなければ 0 (DNS は使えない)
    uint32_t dnsAddr() const;
    // 開いている TCP の接続と UDP の組の数 (テスト用)
    int tcpCount() const;
    int udpCount() const;
    unsigned udpOpenedForTest() const; // UDP の組を作った数
    unsigned tcpConnectsForTest() const; // ホストの側へ TCP でつなぎに行った数
    int queuedForTest() const;         // X68000 に渡すのを待っているフレームの数
    // X68000 のポート guestPort の TCP の接続が、ホストの側で使っているポート (ホストのバイト順)。なければ 0
    unsigned hostPortForTest(unsigned guestPort) const;

private:
    struct Impl;
    Impl* impl_;
};
