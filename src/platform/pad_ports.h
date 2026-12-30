// ゲームパッドをジョイスティックのポート (1 と 2) に割り当てる (#736)。ベアメタル版の USB と Bluetooth のゲームパッドで使う。
//
// - つないだ順に、空いているポートに入れる
// - 同じパッドが USB と Bluetooth の両方でつながったら、USB だけを使う。Bluetooth はつないだまま待たせる (切ると、
//   USB を抜いたあとに PS ボタンでつなぎ直すことになる)
//   - Bluetooth で使っているパッドに USB をつないだら、USB が同じポートを引き継ぐ (ポートが両方埋まっていてもよい)
//   - USB を抜いたら、待たせていた Bluetooth が同じポートを引き継ぐ
// - 同じパッドかは Bluetooth のアドレスだけで決める。USB のほうのアドレスを読めなければ、別のパッドとして扱う (同じ機種を
//   2 台つないだときに、片方を使えなくしないため。両方でつないでいれば 2 台分になる)
// - USB どうしは、アドレスが同じでも別のパッドとして扱う (どの個体も同じアドレスを返す互換品があっても使えるように)
// 主ループからだけ呼ぶ。ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include "platform/bt_host.h"

namespace platform {

class PadPorts {
public:
    static constexpr int PORTS = 2, LINKS = BtHost::MAX_LINKS;
    static constexpr int NONE = -1;

    struct Result {
        int port = NONE; // 入ったポート。空きがなければ NONE
        int link = NONE; // attachUsb: ポートを譲った Bluetooth のリンク。detachUsb: ポートを引き継いだリンク
    };

    bool free(int port) const { return ports_[port].kind == Port::FREE; }

    // USB のパッドをつないだ。addr はパッドの Bluetooth のアドレス (読めなければ nullptr)
    Result attachUsb(const BtAddr* addr) {
        Result r;
        if (addr != nullptr)
            for (int p = 0; p < PORTS; p++)
                if (ports_[p].kind == Port::BT && links_[ports_[p].link].addr == *addr) {
                    r.port = p;
                    r.link = ports_[p].link;
                }
        if (r.port == NONE) r.port = firstFree();
        if (r.port == NONE) return r;
        ports_[r.port] = Port();
        ports_[r.port].kind = Port::USB;
        identifyUsb(r.port, addr);
        return r;
    }
    // USB のパッドのアドレスが、つないだあとで分かった (Bluetooth を始めたとき。まだ Bluetooth のパッドはない)
    void identifyUsb(int port, const BtAddr* addr) {
        if (ports_[port].kind != Port::USB) return;
        ports_[port].hasAddr = addr != nullptr;
        if (addr != nullptr) ports_[port].addr = *addr;
    }
    // USB のパッドが外れた
    Result detachUsb(int port) {
        Result r;
        if (ports_[port].kind != Port::USB) return r;
        const Port old = ports_[port];
        ports_[port] = Port();
        r.port = port;
        if (!old.hasAddr || usbPort(old.addr) != NONE) return r;
        for (int l = 0; l < LINKS; l++)
            if (links_[l].used && links_[l].addr == old.addr && btPort(l) == NONE) {
                assign(port, l);
                r.link = l;
                break;
            }
        return r;
    }

    // Bluetooth のパッドのレポートが届いた (何度呼んでもよい)。使うポートを返す。空きがないか、USB のほうを使っていれば NONE
    int attachBt(int link, const BtAddr& addr) {
        links_[link].used = true;
        links_[link].addr = addr;
        const int now = btPort(link);
        if (now != NONE) return now;
        if (usbPort(addr) != NONE) return NONE;
        const int p = firstFree();
        if (p != NONE) assign(p, link);
        return p;
    }
    // Bluetooth のパッドが切れた。使っていたポートを返す (使っていなければ NONE)
    int detachBt(int link) {
        const int p = btPort(link);
        if (p != NONE) ports_[p] = Port();
        links_[link].used = false;
        return p;
    }

    // Bluetooth のリンクが使っているポート
    int btPort(int link) const {
        for (int p = 0; p < PORTS; p++)
            if (ports_[p].kind == Port::BT && ports_[p].link == link) return p;
        return NONE;
    }
    // このアドレスのパッドを USB で使っているポート
    int usbPort(const BtAddr& addr) const {
        for (int p = 0; p < PORTS; p++)
            if (ports_[p].kind == Port::USB && ports_[p].hasAddr && ports_[p].addr == addr) return p;
        return NONE;
    }

    // アドレスの分かっている USB のパッドと、Bluetooth のパッドを、別のパッドとして両方使っているか (ログに出すため)。
    // REVERSED は、バイトの順を逆にすると一致する組がある (USB の読み方の誤り)
    enum class Pair { NONE, DIFFERENT, REVERSED };
    Pair pair() const {
        Pair r = Pair::NONE;
        for (const Port& u : ports_)
            for (const Port& b : ports_) {
                if (u.kind != Port::USB || !u.hasAddr || b.kind != Port::BT) continue;
                if (r == Pair::NONE) r = Pair::DIFFERENT;
                bool same = true;
                for (int i = 0; i < 6; i++) same = same && u.addr.b[i] == links_[b.link].addr.b[5 - i];
                if (same) r = Pair::REVERSED;
            }
        return r;
    }

private:
    struct Port {
        enum Kind : uint8_t { FREE, USB, BT } kind = FREE;
        int link = NONE;      // BT
        bool hasAddr = false; // USB
        BtAddr addr;          // USB
    };
    struct Link {
        bool used = false;
        BtAddr addr;
    };
    int firstFree() const {
        for (int p = 0; p < PORTS; p++)
            if (free(p)) return p;
        return NONE;
    }
    void assign(int port, int link) {
        ports_[port] = Port();
        ports_[port].kind = Port::BT;
        ports_[port].link = link;
    }
    Port ports_[PORTS];
    Link links_[LINKS];
};

// USB のパッドから読んだ Bluetooth のアドレスを、外すまで覚える。空きがなくてポートに入れなかったパッドは、USB の装置が
// 変わるたびに見直すので、そのたびに読み直さず、ログも出さないようにする。読めなかったことも覚える。
// device は装置を見分けるだけに使う (中は見ない)。外したら forget() を呼ぶ (同じ番地が次の装置に使われるため)
class PadAddressCache {
public:
    static constexpr int SIZE = 4; // upad1 から upad4

    struct Entry {
        const void* device = nullptr;
        bool ok = false; // 読めた
        BtAddr addr;
    };
    // 覚えていなければ nullptr
    const Entry* find(const void* device) const {
        for (const Entry& e : entries_)
            if (device != nullptr && e.device == device) return &e;
        return nullptr;
    }
    // addr は読めなければ nullptr。覚えるところがなければ false
    bool store(const void* device, const BtAddr* addr) {
        for (Entry& e : entries_)
            if (e.device == nullptr) {
                e.device = device;
                e.ok = addr != nullptr;
                if (addr != nullptr) e.addr = *addr;
                return true;
            }
        return false;
    }
    void forget(const void* device) {
        for (Entry& e : entries_)
            if (e.device == device) e = Entry();
    }

private:
    Entry entries_[SIZE];
};

} // namespace platform
