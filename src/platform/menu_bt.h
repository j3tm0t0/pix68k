// 設定メニュー (platform/menu.h) の Bluetooth のページ (#525)。内蔵の Bluetooth を持つ機種のカーネルだけが BtMenuHost を渡す。
// menu.h から読む (MenuText、Settings を使う)。単独では読まない。
//
// ページ: 2 行目にいまの様子 (使えるか、自分のアドレス。使えなければその理由)。
//   Bluetooth (bluetooth= の on / off。Restart で反映)
//   Find a pad: 周りのゲームパッドを探して登録する (約 60 秒。DualShock 4 は PS と SHARE をライトバーが速く点滅するまで
//     押し続ける)。探している間にもう一度選ぶと、やめる
//   登録済みのパッド (アドレス、つながっていればジョイスティックの番号): 選ぶと「もう一度 Enter で消す」と出し、
//     もう一度 Enter で登録を消す
//   Restart、Back
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

struct BtMenuState {
    bool live = false;      // Bluetooth が動いている (探したり、つないだりできる)
    bool starting = false;  // 始めている最中 (ファームウェアを読ませている)
    bool searching = false; // パッドを探している
    char reason[72] = "";   // 動いていない理由 (英語の短い文)
    char address[18] = "";  // 自分のアドレス (live のとき)
};

struct BtMenuPad {
    char address[18] = "";
    bool connected = false;
    int joystick = 0; // つながっているときの、ジョイスティックの番号 (1 か 2。割り当てが無ければ 0)
    bool usb = false; // 同じパッドを USB でも使っている (joystick は USB のほうの番号)
};

// 環境 (ベアメタル版のカーネル) が用意するもの
class BtMenuHost {
public:
    virtual void btMenuState(BtMenuState& s) = 0;
    // 登録済みのパッド。out に max 個まで入れ、数を返す
    virtual int btMenuPads(BtMenuPad* out, int max) = 0;
    // パッドを探し始める / やめる。始められなければ false
    virtual bool btMenuSearch(bool start) = 0;
    // 登録を消す (つながっていれば切る)。そのアドレスの登録が無ければ false
    virtual bool btMenuForget(const char* address) = 0;

protected:
    ~BtMenuHost() = default;
};

class MenuBt {
public:
    enum Result { STAY, LEAVE, CLOSE, RESTART };
    static constexpr int MAX_PADS = 8;

    void enter(BtMenuHost& h, MenuText& status) {
        cursor_ = 0;
        deleteArmed_ = false;
        wasSearching_ = false;
        refresh(h);
        status.clear();
    }
    // 様子と登録済みのパッドを読み直す (開いている間、環境が 0.5 秒ごとに呼ぶ)
    void refresh(BtMenuHost& h) {
        // 一覧が変わっても、カーソルが同じパッド (か、同じ項目) に残るようにする
        char under[18] = "";
        const int oldPads = padCount_;
        const bool onPad = cursor_ >= FIRST_PAD && cursor_ < FIRST_PAD + oldPads;
        if (onPad) memcpy(under, pads_[cursor_ - FIRST_PAD].address, sizeof under);
        state_ = BtMenuState();
        h.btMenuState(state_);
        padCount_ = h.btMenuPads(pads_, MAX_PADS);
        if (padCount_ < 0) padCount_ = 0;
        if (padCount_ > MAX_PADS) padCount_ = MAX_PADS;
        if (onPad) {
            int found = -1;
            for (int i = 0; i < padCount_; i++)
                if (strcmp(pads_[i].address, under) == 0) found = i;
            if (found >= 0) {
                cursor_ = FIRST_PAD + found;
            } else { // そのパッドは消えた
                deleteArmed_ = false;
                if (cursor_ >= rowCount()) cursor_ = rowCount() - 1;
            }
        } else if (cursor_ >= FIRST_PAD) {
            cursor_ += padCount_ - oldPads; // Restart / Back に置いたまま
        }
        if (cursor_ < 0) cursor_ = 0;
        if (cursor_ >= rowCount()) cursor_ = rowCount() - 1;
    }
    // 探し終わったら、状態の行を直す (refresh() のあとに呼ぶ)
    void settle(MenuText& status) {
        if (wasSearching_ && !state_.searching) {
            deleteArmed_ = false; // 「もう一度 Enter で消す」の文を消すので、確かめ直してもらう
            status.clear();
            status.add(padCount_ > padsAtSearch_ ? "paired" : "search ended");
        }
        wasSearching_ = state_.searching;
    }

    // 主のページの「Bluetooth」の行の値
    void summary(const Settings& running, MenuText& t) const {
        if (!state_.live) {
            t.add(state_.starting ? "starting" : running.bluetooth ? "not running" : "off");
            return;
        }
        int connected = 0;
        for (int i = 0; i < padCount_; i++)
            if (pads_[i].connected) connected++;
        t.add((long)connected).add(connected == 1 ? " pad" : " pads");
    }

    Result key(BtMenuHost& h, Settings& pending, uint8_t u, MenuText& status) {
        if (isMenuKeyUsage(u)) {
            deleteArmed_ = false; // 閉じる前の確かめから戻ったあとの Enter で、登録を消さないように (#536)
            return CLOSE;
        }
        if (u == 0x29 /* Esc */ || u == 0x2a /* BS */) {
            status.clear();
            return LEAVE;
        }
        const int n = rowCount();
        switch (u) {
        case 0x52: // ↑
            cursor_ = (cursor_ + n - 1) % n;
            deleteArmed_ = false;
            break;
        case 0x51: // ↓
            cursor_ = (cursor_ + 1) % n;
            deleteArmed_ = false;
            break;
        case 0x4a: // Home
        case 0x4b: // Page Up
            cursor_ = 0;
            deleteArmed_ = false;
            break;
        case 0x4d: // End
        case 0x4e: // Page Down
            cursor_ = n - 1;
            deleteArmed_ = false;
            break;
        case 0x50: // ←
        case 0x4f: // →
            if (cursor_ == R_ONOFF) pending.bluetooth = !pending.bluetooth;
            break;
        case 0x28: // Enter
        case 0x58: // テンキーの Enter
            return activate(h, pending, status);
        default: break;
        }
        return STAY;
    }

    // 行を作る。line(s) は 1 行足す。hl にカーソルの行を入れる
    template <class Line> void build(const Settings& pending, const Settings& running, Line line, int& hl, int& rows,
                                     const char* status) const {
        char buf[120];
        MenuText t(buf, sizeof buf);
        auto add = [&](const char* s, bool sel) {
            if (sel) hl = rows;
            line(s);
            rows++;
        };
        add("Bluetooth  (Esc: back)", false);
        t.clear();
        if (state_.live) t.add("ready, address ").add(state_.address);
        else if (state_.starting) t.add("starting...");
        else t.add(state_.reason[0] ? state_.reason : "Bluetooth is off");
        add(t.str(), false);
        const int n = rowCount();
        const int cur = cursor_ < n ? cursor_ : n - 1;
        for (int i = 0; i < n; i++) {
            t.clear();
            if (i == R_ONOFF) {
                t.add(pending.bluetooth != running.bluetooth ? "*" : " ").add("Bluetooth        ").add(pending.bluetooth ? "on" : "off");
            } else if (i == R_FIND) {
                t.add(state_.searching ? " Stop searching" : " Find a pad");
            } else if (i < FIRST_PAD + padCount_) {
                const BtMenuPad& p = pads_[i - FIRST_PAD];
                t.add(" ").add(p.address).add("  ");
                if (p.connected && p.joystick > 0) t.add("joystick ").add((long)p.joystick).add(p.usb ? " (USB)" : "");
                else t.add(p.connected ? "connected" : "paired");
            } else {
                // on / off を変えてあれば、Restart は保存もすることを名前で見せる
                t.add(i == n - 2 ? (pending.bluetooth != running.bluetooth ? " Save and restart" : " Restart") : " Back");
            }
            add(t.str(), i == cur);
        }
        add(pending.bluetooth != running.bluetooth ? "* = applied after Restart" : "", false);
        add(status, false);
    }

    // テスト用: 選んでいる項目の名前
    const char* currentLabel(char* buf, size_t size) const {
        MenuText t(buf, size);
        const int n = rowCount();
        if (cursor_ == R_ONOFF) t.add("Bluetooth");
        else if (cursor_ == R_FIND) t.add(state_.searching ? "Stop searching" : "Find a pad");
        else if (cursor_ < FIRST_PAD + padCount_) t.add(pads_[cursor_ - FIRST_PAD].address);
        else t.add(cursor_ == n - 2 ? "Restart" : "Back");
        return t.str();
    }
    const BtMenuState& state() const { return state_; }
    int padCount() const { return padCount_; }

private:
    enum { R_ONOFF = 0, R_FIND = 1, FIRST_PAD = 2 };
    // 設定メニューを開閉するキー (menu_wifi.h と同じ。F12 は、設定で設定メニューのキーにしていなくても閉じる)
    static bool isMenuKeyUsage(uint8_t u) { return u == 0x47 || u == 0x65 || u == 0x76 || u == 0x45; }
    int rowCount() const { return FIRST_PAD + padCount_ + 2; }

    Result activate(BtMenuHost& h, Settings& pending, MenuText& status) {
        const int n = rowCount();
        const bool armed = deleteArmed_;
        deleteArmed_ = false;
        status.clear();
        if (cursor_ == R_ONOFF) {
            pending.bluetooth = !pending.bluetooth;
        } else if (cursor_ == R_FIND) {
            if (state_.searching) {
                h.btMenuSearch(false);
                status.add("stopping...");
            } else if (h.btMenuSearch(true)) {
                padsAtSearch_ = padCount_;
                wasSearching_ = true;
                status.add("searching: hold PS + SHARE (DualShock 4)"); // メニューの幅 (44 文字) に入る長さ
            } else {
                status.add(state_.live ? "cannot search now" : state_.reason[0] ? state_.reason : "Bluetooth is not running");
            }
            refresh(h);
        } else if (cursor_ < FIRST_PAD + padCount_) {
            if (!armed) {
                deleteArmed_ = true;
                status.add("press Enter again to remove this pad");
            } else {
                status.add(h.btMenuForget(pads_[cursor_ - FIRST_PAD].address) ? "removed" : "could not remove");
                refresh(h);
            }
        } else if (cursor_ == n - 2) {
            return RESTART;
        } else {
            return LEAVE;
        }
        return STAY;
    }

    BtMenuState state_;
    BtMenuPad pads_[MAX_PADS];
    int padCount_ = 0;
    int cursor_ = 0;
    bool deleteArmed_ = false;
    bool wasSearching_ = false;
    int padsAtSearch_ = 0;
};

} // namespace platform
