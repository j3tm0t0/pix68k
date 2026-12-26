// 設定メニュー (platform/menu.h) の Wi-Fi のページ (#449)。Wi-Fi を入れたカーネル (PIX68K_WIFI。配布の Pi 3 / 4 / 5 版) だけが WifiHost を渡す。
// menu.h から読む (MenuText、copyString を使う)。単独では読まない。
//
// ページ:
//   Wi-Fi: 2 行目にいまの様子 (つないでいる SSID、信号の強さ、IP アドレス。使えなければその理由)。
//     Wi-Fi (wifi= の on / off。Restart で反映)、Find networks、Add by name、Saved networks、Reconnect、Restart、Back
//   Find networks: 周りの網を強い順に並べる (SSID ごとに 1 行)。選ぶと、保存していなければパスワードの入力へ、
//     保存してあれば Connect now / Change password / Delete のページへ
//   パスワードの入力: SSID (手で入れるときだけ打てる)、Password (伏せ字)、Keyboard (US / JIS)、Save and connect、Cancel
//   Saved networks: wifi.cfg の network={...} の SSID を並べる。選ぶと Connect now / Change password / Delete
// 保存は wifi.cfg を書き換え (platform/wifi_cfg_edit.h。パスワードは wifi_psk.h で psk= の 16 進にする)、Wi-Fi が動いて
// いればすぐにつなぎ直す。動いていなければ wifi=on にして「Restart で反映」と出す。
// 打ったパスワードは、保存するか取り消すか、メニューを閉じたら消す (0 で埋める)。画面には * だけを出す。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/menu_text_input.h"
#include "platform/wifi_state.h"
#include "platform/wifi_cfg_edit.h"
#include "platform/wifi_psk.h"

namespace platform {

// 環境 (ベアメタル版のカーネル) が用意するもの
class WifiHost {
public:
    virtual void wifiState(WifiState& s) = 0;
    // 走査の結果 (最後に見たもの)。out に max 個まで入れ、数を返す
    virtual int wifiScanResults(WifiScanEntry* out, int max) = 0;
    // 走査を頼む / wifi.cfg を読み直してつなぎ直すよう頼む。live でなければ false
    virtual bool wifiScan() = 0;
    virtual bool wifiReconnect() = 0;
    // wifi.cfg を読む (なければ len = 0 で true)。大きすぎる、読めないなら false
    virtual bool wifiReadConfig(char* buf, size_t size, size_t& len) = 0;
    // wifi.cfg を書く (書き終えるまで前の中身を残す)。書けなければ msg に理由を入れて false
    virtual bool wifiWriteConfig(const char* text, size_t len, MenuText& msg) = 0;
    // パスワードの入力の、はじめのキーボードの配列 (Pi 400 の日本語版なら JIS)
    virtual bool wifiJisKeyboard() const { return false; }
    // Wi-Fi のページを開いている (有線への切り替えを待たせる)
    virtual void wifiPageOpen(bool open) { (void)open; }
};

class MenuWifi {
public:
    enum Result { STAY, LEAVE, CLOSE, RESTART };
    // wifi=on にして再起動すれば Wi-Fi が動く見込みか (動いていない理由が net=off などなら false。ページの 2 行目に理由が出ている)
    bool restartHelps() const { return state_.restartHelps; }
    // 動いていない理由 (ページの 2 行目に出す文。「Wi-Fi needs net=on in pix68k.cfg」など)
    const char* reason() const { return state_.reason; }
    static constexpr int MAX_SCAN = 32, MAX_SAVED = 24;
    static constexpr size_t PASSWORD_MAX = 64;

    // 主のページから入る
    void enter(WifiHost& h, MenuText& status) {
        wipe();
        page_ = W_MAIN;
        cursor_ = 0;
        h.wifiPageOpen(true);
        loadConfig(h);
        refresh(h);
        status.clear();
    }
    // 打ったパスワードと読んだ設定を消す (閉じるとき、ページを出るとき)
    void wipe() {
        secureWipe(pass_, sizeof pass_);
        passLen_ = 0;
        memset(cfg_, 0, sizeof cfg_);
        memset(work_, 0, sizeof work_);
        cfgLen_ = 0;
        deleteArmed_ = false;
        waitConnect_ = false;
    }
    // 様子と走査の結果を読み直す (開いている間、環境が 0.5 秒ごとに呼ぶ)
    void refresh(WifiHost& h) {
        state_ = WifiState();
        h.wifiState(state_);
        // 走査の一覧では、並べ直してもカーソルが同じ網 ([Rescan] / [Back] ならその行) に残るようにする
        const int oldCount = scanCount_;
        WifiScanEntry under;
        const bool onEntry = page_ == W_SCAN && cursor_ < oldCount;
        if (onEntry) under = scan_[cursor_];
        scanCount_ = h.wifiScanResults(scan_, MAX_SCAN);
        if (scanCount_ < 0) scanCount_ = 0;
        if (scanCount_ > MAX_SCAN) scanCount_ = MAX_SCAN;
        // 強い順 (同じなら SSID の順)
        for (int i = 1; i < scanCount_; i++)
            for (int j = i; j > 0 && stronger(scan_[j], scan_[j - 1]); j--) {
                const WifiScanEntry t = scan_[j];
                scan_[j] = scan_[j - 1];
                scan_[j - 1] = t;
            }
        if (page_ != W_SCAN) return;
        if (onEntry) {
            cursor_ = scanCount_; // 消えたら [Rescan]
            for (int i = 0; i < scanCount_; i++)
                if (scan_[i].ssidLen == under.ssidLen && memcmp(scan_[i].ssid, under.ssid, under.ssidLen) == 0) {
                    cursor_ = i;
                    break;
                }
        } else if (oldCount > 0) {
            cursor_ = scanCount_ + (cursor_ - oldCount);
        } // 一覧が空だったら、出てきた先頭の網に置く
    }
    const WifiState& state() const { return state_; }
    // つなぎ直しを頼んだあと、つながったら状態の行を「connected」にする (refresh() のあとに呼ぶ)
    // 読み直しに失敗したら「wifi.cfg error」、保存した網と違う網 (前の網) につながったら、そう出す
    void settle(MenuText& status) {
        if (!waitConnect_) return;
        if (state_.reloadSeq != waitReloadSeq_ && state_.reloadFailed) {
            waitConnect_ = false;
            status.clear();
            status.add("wifi.cfg error; kept the previous settings");
            return;
        }
        if (!state_.connected || state_.connectedSeq == waitSeq_) return;
        waitConnect_ = false;
        status.clear();
        if (waitSsidLen_ > 0 && (state_.ssidLen != waitSsidLen_ || memcmp(state_.ssid, waitSsid_, waitSsidLen_) != 0))
            status.add("could not join; connected to another saved network");
        else
            status.add("connected");
    }

    // 主のページの「Wi-Fi」の行の値
    void summary(const Settings& running, MenuText& t) const {
        if (state_.live && state_.connected) {
            char s[WIFI_SSID_MAX * 3 + 1];
            wifiSsidDisplay(state_.ssid, state_.ssidLen, s, sizeof s);
            t.add(s);
        } else if (state_.live) {
            t.add("not connected");
        } else {
            t.add(running.wifi ? "not running" : "off");
        }
    }

    Result key(WifiHost& h, Settings& pending, const Settings& running, uint8_t u, bool shift, MenuText& status) {
        if (page_ == W_EDIT) return editKey(h, pending, u, shift, status);
        if (isMenuKeyUsage(u)) {
            // 打ったパスワードは、Menu が実際に閉じるときに消す (leaveWifi()。閉じる前の確かめから戻れるように。#536)。
            // 消す確かめ (Delete の 2 度押し) は取り消す (確かめから戻ったあとの Enter で消さないように)
            deleteArmed_ = false;
            return CLOSE;
        }
        if (u == 0x29 /* Esc */ || u == 0x2a /* BS */) {
            deleteArmed_ = false;
            if (page_ == W_MAIN) {
                h.wifiPageOpen(false);
                wipe();
                status.clear();
                return LEAVE;
            }
            back();
            status.clear();
            return STAY;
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
            break;
        case 0x4d: // End
        case 0x4e: // Page Down
            cursor_ = n - 1;
            break;
        case 0x50: // ←
        case 0x4f: // →
            if (page_ == W_MAIN && mainRow(cursor_) == R_ONOFF) pending.wifi = !pending.wifi;
            break;
        case 0x28: // Enter
        case 0x58: // テンキーの Enter
            return activate(h, pending, running, status);
        default:
            break;
        }
        return STAY;
    }

    // 行を作る。line(s) は 1 行足す。hl にカーソルの行を入れる
    template <class Line> void build(const Settings& pending, const Settings& running, Line line, int& hl, int& rows,
                                     const char* status) const {
        char buf[200];
        MenuText t(buf, sizeof buf);
        auto add = [&](const char* s, bool sel) {
            if (sel) hl = rows;
            line(s);
            rows++;
        };
        const int n = rowCount();
        const int cur = cursor_ < n ? cursor_ : n - 1;
        switch (page_) {
        case W_MAIN: {
            add("Wi-Fi  (Esc: back)", false);
            t.clear();
            stateText(t);
            add(t.str(), false);
            for (int i = 0; i < n; i++) {
                t.clear();
                const MainRow r = mainRow(i);
                t.add(r == R_ONOFF && pending.wifi != running.wifi ? "*" : " ");
                static const char* const kLabels[] = {"Wi-Fi", "Find networks", "Add by name", "Saved networks", "Reconnect", "Restart", "Back"};
                // on / off を変えてあれば、Restart は保存もすることを名前で見せる
                t.add(r == R_RESTART && pending.wifi != running.wifi ? "Save and restart" : kLabels[r]);
                if (r == R_ONOFF) pad(t, 17).add(pending.wifi ? "on" : "off");
                if (r == R_SAVED) pad(t, 17).add((long)savedCount_);
                add(t.str(), i == cur);
            }
            add(pending.wifi != running.wifi ? "* = applied after Restart" : "", false);
            break;
        }
        case W_SCAN: {
            add("Wi-Fi networks  (Esc: back)", false);
            t.clear();
            if (!state_.live) t.add(state_.reason);
            else if (state_.scanning) t.add("scanning...");
            else t.add((long)scanCount_).add(scanCount_ == 1 ? " network" : " networks");
            add(t.str(), false);
            for (int i = 0; i < scanCount_; i++) {
                t.clear();
                t.add(" ");
                ssidCell(t, scan_[i].ssid, scan_[i].ssidLen, 26);
                t.add(" ");
                char lv[8];
                MenuText l(lv, sizeof lv);
                l.add((long)scan_[i].level);
                for (size_t k = strlen(lv); k < 4; k++) t.add(" ");
                t.add(lv).add(" ").add(securityName(scan_[i].security));
                if (savedIndex(scan_[i].ssid, scan_[i].ssidLen) >= 0) t.add(" saved");
                add(t.str(), i == cur);
            }
            add(" [Rescan]", cur == scanCount_);
            add(" [Back]", cur == scanCount_ + 1);
            add("", false);
            break;
        }
        case W_SAVED: {
            add("Saved Wi-Fi networks  (Esc: back)", false);
            add(cfgOk_ ? "" : "- wifi.cfg cannot be read", false);
            for (int i = 0; i < savedShown(); i++) {
                t.clear();
                t.add(" ");
                if (saved_[i].ssidKnown) ssidCell(t, saved_[i].ssid, saved_[i].ssidLen, 32);
                else t.add("(cannot read the ssid)");
                if (saved_[i].open) t.add(" open");
                add(t.str(), i == cur);
            }
            add(" [Back]", cur == savedShown());
            add("", false);
            break;
        }
        case W_ITEM: {
            t.clear();
            // 消すかどうかをこの見出しで確かめるので、SSID を 32 桁まで出す
            ssidCell(t, itemSsid_, itemSsidLen_, 32, false);
            t.add("  (Esc: back)");
            add(t.str(), false);
            add("", false);
            static const char* const kItem[] = {" Connect now", " Change password", " Delete", " Back"};
            for (int i = 0; i < 4; i++) add(i == 2 && deleteArmed_ ? " Delete (Enter again)" : kItem[i], i == cur);
            add("", false);
            break;
        }
        case W_EDIT: {
            add(manual_ ? "Wi-Fi: add a network by name  (Esc: cancel)" : "Wi-Fi: password  (Esc: cancel)", false);
            add(open_ ? "open network (no password)" : "the password is not shown", false);
            for (int i = 0; i < n; i++) {
                const EditRow r = editRow(i);
                t.clear();
                const bool sel = i == cur;
                switch (r) {
                case E_SSID:
                    t.add(" SSID");
                    pad(t, 13);
                    ssidCell(t, ssid_, ssidLen_, 32);
                    if (sel && manual_) t.add("_");
                    break;
                case E_PASS:
                    t.add(" Password");
                    pad(t, 13);
                    for (size_t k = 0; k < passLen_ && k < 32; k++) t.add("*");
                    if (passLen_ > 32) t.add("+");
                    if (sel) t.add("_");
                    break;
                case E_KBD:
                    t.add(" Keyboard");
                    pad(t, 13).add(jis_ ? "JIS" : "US").add("  (Left / Right)");
                    break;
                case E_SAVE: t.add(" Save and connect"); break;
                case E_CANCEL: t.add(" Cancel"); break;
                }
                add(t.str(), sel);
            }
            add("", false);
            break;
        }
        }
        add(status, false);
    }

    // テスト用
    const char* currentLabel(char* buf, size_t size) const {
        MenuText t(buf, size);
        const int n = rowCount();
        const int cur = cursor_ < n ? cursor_ : n - 1;
        switch (page_) {
        case W_MAIN: {
            static const char* const k[] = {"Wi-Fi", "Find networks", "Add by name", "Saved networks", "Reconnect", "Restart", "Back"};
            t.add(k[mainRow(cur)]);
            break;
        }
        case W_SCAN:
            if (cur < scanCount_) {
                char s[WIFI_SSID_MAX * 3 + 1];
                wifiSsidDisplay(scan_[cur].ssid, scan_[cur].ssidLen, s, sizeof s);
                t.add(s);
            } else t.add(cur == scanCount_ ? "[Rescan]" : "[Back]");
            break;
        case W_SAVED:
            t.add(cur < savedShown() ? "saved" : "[Back]");
            break;
        case W_ITEM: {
            static const char* const k[] = {"Connect now", "Change password", "Delete", "Back"};
            t.add(k[cur]);
            break;
        }
        case W_EDIT: {
            static const char* const k[] = {"SSID", "Password", "Keyboard", "Save and connect", "Cancel"};
            t.add(k[editRow(cur)]);
            break;
        }
        }
        return t.str();
    }
    size_t passLenForTest() const { return passLen_; }
    bool passWipedForTest() const {
        for (size_t i = 0; i < sizeof pass_; i++)
            if (pass_[i] != 0) return false;
        return true;
    }

private:
    enum Page { W_MAIN, W_SCAN, W_SAVED, W_ITEM, W_EDIT };
    enum MainRow { R_ONOFF, R_FIND, R_ADD, R_SAVED, R_RECONNECT, R_RESTART, R_BACK, R_COUNT };
    enum EditRow { E_SSID, E_PASS, E_KBD, E_SAVE, E_CANCEL };

    static bool isMenuKeyUsage(uint8_t u) { return u == 0x47 || u == 0x65 || u == 0x76 || u == 0x45; }
    static bool stronger(const WifiScanEntry& a, const WifiScanEntry& b) {
        if (a.level != b.level) return a.level > b.level;
        const size_t n = a.ssidLen < b.ssidLen ? a.ssidLen : b.ssidLen;
        const int c = memcmp(a.ssid, b.ssid, n);
        return c != 0 ? c < 0 : a.ssidLen < b.ssidLen;
    }
    static const char* securityName(uint8_t s) {
        switch (s) {
        case WIFI_SEC_OPEN: return "open";
        case WIFI_SEC_WEP: return "WEP";
        case WIFI_SEC_PSK: return "WPA2";
        case WIFI_SEC_PMF: return "PMF";
        case WIFI_SEC_SAE: return "WPA3";
        default: return "802.1X";
        }
    }
    static MenuText& pad(MenuText& t, size_t col) {
        while (strlen(t.str()) < col) t.add(" ");
        return t;
    }
    // SSID を、画面の桁 (半角 1、全角 2) で cols 桁までにして足す (後ろは空白で埋めない。入りきらなければ切る)
    static void ssidCell(MenuText& t, const uint8_t* ssid, size_t len, int cols, bool fill = true) {
        char s[WIFI_SSID_MAX * 3 + 1];
        wifiSsidDisplay(ssid, len, s, sizeof s);
        char out[WIFI_SSID_MAX * 3 + 1];
        size_t o = 0;
        int used = 0;
        for (size_t i = 0; s[i];) {
            const uint8_t c = (uint8_t)s[i];
            const int bytes = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
            // 半角カタカナ (U+FF61-FF9F、EF BD A1 - EF BE 9F) は 1 桁
            const bool half = c < 0x80 || (bytes == 3 && c == 0xef && ((uint8_t)s[i + 1] == 0xbd || (uint8_t)s[i + 1] == 0xbe));
            const int w = half ? 1 : 2;
            if (used + w > cols) break;
            memcpy(out + o, s + i, (size_t)bytes);
            o += (size_t)bytes;
            i += (size_t)bytes;
            used += w;
        }
        out[o] = 0;
        t.add(out);
        // 桁をそろえる (SSID の後ろに続けて出す値のため)
        for (; fill && used < cols && cols < 32; used++) t.add(" ");
    }

    int savedShown() const { return savedCount_ < MAX_SAVED ? savedCount_ : MAX_SAVED; }
    int savedIndex(const uint8_t* ssid, size_t len) const {
        for (int i = 0; i < savedShown(); i++)
            if (saved_[i].ssidKnown && saved_[i].ssidLen == len && memcmp(saved_[i].ssid, ssid, len) == 0) return i;
        return -1;
    }
    MainRow mainRow(int i) const { return (MainRow)(i < 0 ? 0 : i >= R_COUNT ? R_COUNT - 1 : i); }
    EditRow editRow(int i) const {
        // パスワードなしの網 (走査で見つけた open) は Password の行を出さない。SSID の行はいつも出す
        static const EditRow kAll[] = {E_SSID, E_PASS, E_KBD, E_SAVE, E_CANCEL};
        static const EditRow kOpen[] = {E_SSID, E_SAVE, E_CANCEL};
        if (open_) return kOpen[i < 0 ? 0 : i > 2 ? 2 : i];
        return kAll[i < 0 ? 0 : i > 4 ? 4 : i];
    }
    int rowCount() const {
        switch (page_) {
        case W_MAIN: return R_COUNT;
        case W_SCAN: return scanCount_ + 2;
        case W_SAVED: return savedShown() + 1;
        case W_ITEM: return 4;
        default: return open_ ? 3 : 5;
        }
    }

    void stateText(MenuText& t) const {
        if (!state_.live) {
            t.add(state_.reason);
            return;
        }
        if (state_.connected) {
            t.add("connected: ");
            ssidCell(t, state_.ssid, state_.ssidLen, 20, false);
            if (state_.level != 0) t.add(" ").add((long)state_.level).add(" dBm");
            if (state_.ip != 0) {
                t.add(" ");
                for (int i = 3; i >= 0; i--) {
                    t.add((long)((state_.ip >> (i * 8)) & 0xff));
                    if (i) t.add(".");
                }
            } else {
                t.add(" (getting an address)");
            }
        } else if (state_.ssidLen != 0) {
            t.add("connecting: ");
            ssidCell(t, state_.ssid, state_.ssidLen, 24, false);
        } else {
            t.add(state_.scanning ? "searching for a saved network" : "not connected");
        }
    }

    void loadConfig(WifiHost& h) {
        memset(cfg_, 0, sizeof cfg_);
        cfgLen_ = 0;
        cfgOk_ = h.wifiReadConfig(cfg_, sizeof cfg_ - 1, cfgLen_);
        if (!cfgOk_) cfgLen_ = 0;
        savedCount_ = wifiCfgNetworks(cfg_, cfgLen_, saved_, MAX_SAVED);
    }

    void back() {
        switch (page_) {
        case W_ITEM:
            page_ = itemFrom_;
            cursor_ = itemFromCursor_;
            break;
        case W_EDIT:
            secureWipe(pass_, sizeof pass_);
            passLen_ = 0;
            page_ = editFrom_;
            cursor_ = editFromCursor_;
            break;
        default:
            page_ = W_MAIN;
            cursor_ = mainCursor_;
            break;
        }
    }
    void go(Page p) {
        if (page_ == W_MAIN) mainCursor_ = cursor_;
        page_ = p;
        cursor_ = 0;
    }
    void openItem(const uint8_t* ssid, size_t len) {
        itemFrom_ = page_;
        itemFromCursor_ = cursor_;
        if (page_ == W_MAIN) mainCursor_ = cursor_;
        memcpy(itemSsid_, ssid, len);
        itemSsidLen_ = (uint8_t)len;
        page_ = W_ITEM;
        cursor_ = 0;
        deleteArmed_ = false;
    }
    // hidden: 保存するときに scan_ssid=1 を付ける (名前を打って足すときと、そうして足した網のパスワードを変えるとき)
    void openEdit(WifiHost& h, const uint8_t* ssid, size_t len, bool manual, bool open, bool hidden, MenuText& status) {
        editFrom_ = page_;
        editFromCursor_ = cursor_;
        if (page_ == W_MAIN) mainCursor_ = cursor_;
        memset(ssid_, 0, sizeof ssid_);
        if (len) memcpy(ssid_, ssid, len);
        ssidLen_ = (uint8_t)len;
        manual_ = manual;
        open_ = open;
        hidden_ = hidden || manual;
        secureWipe(pass_, sizeof pass_);
        passLen_ = 0;
        jis_ = h.wifiJisKeyboard();
        page_ = W_EDIT;
        cursor_ = manual ? 0 : open ? 1 : 1; // 走査から選んだら Password (open なら Save) から
        status.clear();
        status.add(manual ? "type the SSID and the password (none: open)" : open ? "Enter: save and connect" : "type the password, then Enter");
    }

    // wifi.cfg に change を当てて書く。書けたら true
    bool writeChange(WifiHost& h, const WifiCfgChange& change, MenuText& status) {
        loadConfig(h); // メニューの外で書き換わっているかもしれないので読み直す
        if (!cfgOk_) {
            status.clear();
            status.add("cannot read wifi.cfg");
            return false;
        }
        size_t outLen = 0;
        if (!wifiCfgApply(cfg_, cfgLen_, change, work_, sizeof work_, outLen)) {
            status.clear();
            status.add("cannot change wifi.cfg (too large?)");
            return false;
        }
        status.clear();
        const bool ok = h.wifiWriteConfig(work_, outLen, status);
        memset(work_, 0, sizeof work_);
        if (!ok) {
            if (status.str()[0] == 0) status.add("cannot write wifi.cfg");
            return false;
        }
        loadConfig(h);
        return true;
    }
    // 書いたあと: Wi-Fi が動いていればつなぎ直す。動いていなければ wifi=on にして Restart を勧める
    void applyAfterWrite(WifiHost& h, Settings& pending, const char* done, const uint8_t* ssid, size_t ssidLen,
                         MenuText& status) {
        status.clear();
        status.add(done);
        if (state_.live && h.wifiReconnect()) {
            status.add("; connecting...");
            waitForConnect(ssid, ssidLen);
        } else if (!state_.live && state_.restartHelps) {
            pending.wifi = 1;
            status.add("; Restart to use Wi-Fi");
        } else if (!state_.live) {
            status.add("; ").add(state_.reason);
        }
    }

    Result activate(WifiHost& h, Settings& pending, const Settings& running, MenuText& status) {
        (void)running;
        const int n = rowCount();
        const int cur = cursor_ < n ? cursor_ : n - 1;
        switch (page_) {
        case W_MAIN:
            status.clear();
            switch (mainRow(cur)) {
            case R_ONOFF:
                pending.wifi = !pending.wifi;
                break;
            case R_FIND:
                if (!h.wifiScan()) {
                    status.add(state_.reason[0] ? state_.reason : "Wi-Fi is not running");
                    break;
                }
                go(W_SCAN);
                refresh(h);
                status.add("scanning (a few seconds)...");
                break;
            case R_ADD:
                openEdit(h, nullptr, 0, true, false, true, status);
                break;
            case R_SAVED:
                loadConfig(h);
                go(W_SAVED);
                break;
            case R_RECONNECT:
                if (h.wifiReconnect()) {
                    status.add("reconnecting...");
                    waitForConnect();
                } else status.add(state_.reason[0] ? state_.reason : "Wi-Fi is not running");
                break;
            case R_RESTART:
                wipe();
                return RESTART;
            default:
                h.wifiPageOpen(false);
                wipe();
                return LEAVE;
            }
            return STAY;
        case W_SCAN:
            if (cur == scanCount_) {
                status.clear();
                status.add(h.wifiScan() ? "scanning (a few seconds)..." : state_.reason);
                return STAY;
            }
            if (cur > scanCount_) {
                back();
                return STAY;
            }
            {
                const WifiScanEntry& e = scan_[cur];
                status.clear();
                if (savedIndex(e.ssid, e.ssidLen) >= 0) {
                    openItem(e.ssid, e.ssidLen);
                } else if (e.security == WIFI_SEC_OPEN || e.security == WIFI_SEC_PSK) {
                    openEdit(h, e.ssid, e.ssidLen, false, e.security == WIFI_SEC_OPEN, false, status);
                } else {
                    status.add(securityName(e.security)).add(" networks are not supported (WPA2 only)");
                }
            }
            return STAY;
        case W_SAVED:
            if (cur >= savedShown()) {
                back();
                return STAY;
            }
            if (!saved_[cur].ssidKnown) {
                status.clear();
                status.add("edit wifi.cfg on a PC to change this one");
                return STAY;
            }
            openItem(saved_[cur].ssid, saved_[cur].ssidLen);
            return STAY;
        case W_ITEM: {
            WifiCfgChange c;
            c.ssid = itemSsid_;
            c.ssidLen = itemSsidLen_;
            if (cur == 0) {
                c.kind = WifiCfgChange::PREFER;
                if (writeChange(h, c, status)) applyAfterWrite(h, pending, "saved", itemSsid_, itemSsidLen_, status);
                page_ = W_MAIN;
                cursor_ = 0;
            } else if (cur == 1) {
                // パスワードを付け直すので、open の網でも Password の行を出す。scan_ssid=1 は残す
                const int si = savedIndex(itemSsid_, itemSsidLen_);
                openEdit(h, itemSsid_, itemSsidLen_, false, false, si >= 0 && saved_[si].scanSsid, status);
            } else if (cur == 2) {
                if (!deleteArmed_) {
                    deleteArmed_ = true;
                    status.clear();
                    status.add("press Enter again to delete");
                    return STAY;
                }
                deleteArmed_ = false;
                c.kind = WifiCfgChange::REMOVE;
                if (writeChange(h, c, status)) {
                    status.clear();
                    status.add("deleted");
                    if (state_.live) h.wifiReconnect();
                }
                page_ = W_MAIN;
                cursor_ = 0;
            } else {
                back();
            }
            return STAY;
        }
        default:
            return STAY;
        }
    }

    Result editKey(WifiHost& h, Settings& pending, uint8_t u, bool shift, MenuText& status) {
        const int n = rowCount();
        if (cursor_ >= n) cursor_ = n - 1;
        const EditRow r = editRow(cursor_);
        if (isMenuKeyUsage(u)) {
            // 打ったパスワードは、Menu が実際に閉じるときに消す (leaveWifi()。閉じる前の確かめから戻れるように。#536)。
            // 消す確かめ (Delete の 2 度押し) は取り消す (確かめから戻ったあとの Enter で消さないように)
            deleteArmed_ = false;
            return CLOSE;
        }
        switch (u) {
        case 0x29: // Esc: 取り消す
            back();
            status.clear();
            status.add("not saved");
            return STAY;
        case 0x52:
            cursor_ = (cursor_ + n - 1) % n;
            return STAY;
        case 0x51:
            cursor_ = (cursor_ + 1) % n;
            return STAY;
        case 0x2a: // BS: 1 字消す
            if (r == E_SSID && manual_ && ssidLen_ > 0) ssid_[--ssidLen_] = 0;
            if (r == E_PASS && passLen_ > 0) pass_[--passLen_] = 0;
            return STAY;
        case 0x50:
        case 0x4f:
            if (r == E_KBD) jis_ = !jis_;
            return STAY;
        case 0x28:
        case 0x58:
            if (r == E_KBD) jis_ = !jis_;
            else if (r == E_SAVE) save(h, pending, status);
            else if (r == E_CANCEL) {
                back();
                status.clear();
                status.add("not saved");
            } else cursor_ = (cursor_ + 1) % n; // 入力の行では次の行へ
            return STAY;
        default:
            break;
        }
        const char c = hidToChar(u, shift, jis_);
        if (c == 0) return STAY;
        if (r == E_SSID && manual_ && ssidLen_ < WIFI_SSID_MAX) ssid_[ssidLen_++] = (uint8_t)c;
        else if (r == E_PASS && passLen_ < PASSWORD_MAX) pass_[passLen_++] = c;
        return STAY;
    }

    void save(WifiHost& h, Settings& pending, MenuText& status) {
        status.clear();
        if (ssidLen_ == 0) {
            status.add("type the SSID");
            cursor_ = 0;
            return;
        }
        const bool open = open_ || (manual_ && passLen_ == 0);
        char psk[65] = {};
        if (!open) {
            bool hex = passLen_ == 64;
            for (size_t i = 0; hex && i < 64; i++) hex = wifi_cfg_detail::hexVal(pass_[i]) >= 0;
            if (hex) {
                memcpy(psk, pass_, 64);
            } else if (!wifiPskHex(pass_, passLen_, ssid_, ssidLen_, psk, sizeof psk)) {
                status.add("the password is 8 to 63 characters");
                return;
            }
        }
        WifiCfgChange c;
        c.kind = WifiCfgChange::ADD;
        c.ssid = ssid_;
        c.ssidLen = ssidLen_;
        c.pskHex = open ? nullptr : psk;
        c.hidden = hidden_;
        const bool ok = writeChange(h, c, status);
        secureWipe(psk, sizeof psk);
        if (!ok) return;
        secureWipe(pass_, sizeof pass_);
        passLen_ = 0;
        applyAfterWrite(h, pending, "saved", ssid_, ssidLen_, status);
        page_ = W_MAIN;
        cursor_ = !state_.live && state_.restartHelps ? (int)R_RESTART : 0;
    }

    Page page_ = W_MAIN;
    int cursor_ = 0, mainCursor_ = 0;
    WifiState state_;
    WifiScanEntry (&scan_)[MAX_SCAN] = store().scan;
    int scanCount_ = 0;
    // 大きい領域はメニュー (ベアメタル版では CKernel ごとコア 0 のスタックにある) に持たず、静的な領域に置く (#449。
    // Wi-Fi なしのカーネルのスタックも減らさない)。MenuWifi は同時に 1 つしか使わない
    struct Store {
        char cfg[WIFI_CFG_MAX + 1];
        char work[WIFI_CFG_MAX + 1];
        WifiScanEntry scan[MAX_SCAN];
        WifiCfgNetwork saved[MAX_SAVED];
    };
    static Store& store() {
        static Store s;
        return s;
    }
    char (&cfg_)[WIFI_CFG_MAX + 1] = store().cfg;
    char (&work_)[WIFI_CFG_MAX + 1] = store().work;
    size_t cfgLen_ = 0;
    bool cfgOk_ = false;
    WifiCfgNetwork (&saved_)[MAX_SAVED] = store().saved;
    int savedCount_ = 0;
    // Connect now / Change password / Delete のページの網
    uint8_t itemSsid_[WIFI_SSID_MAX] = {};
    uint8_t itemSsidLen_ = 0;
    Page itemFrom_ = W_MAIN;
    int itemFromCursor_ = 0;
    bool deleteArmed_ = false;
    // パスワードの入力
    uint8_t ssid_[WIFI_SSID_MAX] = {};
    uint8_t ssidLen_ = 0;
    char pass_[PASSWORD_MAX + 1] = {};
    size_t passLen_ = 0;
    bool manual_ = false, open_ = false, hidden_ = false, jis_ = false;
    bool waitConnect_ = false; // つなぎ直しを頼んで、つながるのを待っている (settle())
    unsigned waitSeq_ = 0;     // 頼んだときの state_.connectedSeq
    uint8_t waitSsid_[WIFI_SSID_MAX] = {}; // つなぐはずの網 (Reconnect では空)
    uint8_t waitSsidLen_ = 0;
    unsigned waitReloadSeq_ = 0;           // 頼んだときの state_.reloadSeq
    void waitForConnect(const uint8_t* ssid = nullptr, size_t len = 0) {
        waitConnect_ = true;
        waitSeq_ = state_.connectedSeq;
        waitReloadSeq_ = state_.reloadSeq;
        waitSsidLen_ = ssid != nullptr && len <= WIFI_SSID_MAX ? (uint8_t)len : 0;
        if (waitSsidLen_) memcpy(waitSsid_, ssid, waitSsidLen_);
    }
    Page editFrom_ = W_MAIN;
    int editFromCursor_ = 0;
};

} // namespace platform
