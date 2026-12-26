// 設定メニューから Wi-Fi を設定する (#449) のテスト: psk の計算 (platform/wifi_psk.h)、wifi.cfg の書き換え
// (platform/wifi_cfg_edit.h)、文字の入力 (platform/menu_text_input.h)、Wi-Fi のページ (platform/menu_wifi.h)。
// SSID とパスワードは試験用の作りもの
#include "platform/key_type.h"
#include "platform/menu.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

using namespace platform;

namespace {

#define CHECK_STR(a, b)                                                                                  \
    do {                                                                                                 \
        const char* sa_ = (a);                                                                           \
        const char* sb_ = (b);                                                                           \
        if (strcmp(sa_, sb_) != 0) {                                                                     \
            printf("  %s:%d: %s\n    got  [%s]\n    want [%s]\n", __FILE__, __LINE__, #a, sa_, sb_);     \
            failures++;                                                                                  \
        }                                                                                                \
    } while (0)

const uint8_t* U(const char* s) { return (const uint8_t*)s; }

void testSha1AndPbkdf2() {
    // FIPS 180 の "abc"
    Sha1 s;
    s.update("abc", 3);
    uint8_t d[20];
    s.finish(d);
    static const uint8_t kAbc[20] = {0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e,
                                     0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
    CHECK_EQ(memcmp(d, kAbc, 20), 0);
    // RFC 6070 (c = 2)
    uint8_t k[20];
    pbkdf2Sha1("password", 8, "salt", 4, 2, k, 20);
    static const uint8_t kR2[20] = {0xea, 0x6c, 0x01, 0x4d, 0xc7, 0x2d, 0x6f, 0x8c, 0xcd, 0x1e,
                                    0xd9, 0x2a, 0xce, 0x1d, 0x41, 0xf0, 0xd8, 0xde, 0x89, 0x57};
    CHECK_EQ(memcmp(k, kR2, 20), 0);
    // IEEE 802.11i-2004 H.4 の例
    char hex[65];
    CHECK_EQ(wifiPskHex("password", 8, U("IEEE"), 4, hex, sizeof hex), true);
    CHECK_STR(hex, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e");
    CHECK_EQ(wifiPskHex("ThisIsAPassword", 15, U("ThisIsASSID"), 11, hex, sizeof hex), true);
    CHECK_STR(hex, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af");
    // 長さと文字の確かめ
    CHECK_EQ(wifiPskHex("short", 5, U("x"), 1, hex, sizeof hex), false);
    CHECK_EQ(wifiPassphraseValid("abcdefg\x01", 8), false);
    CHECK_EQ(wifiPassphraseValid("a b\"c#d!", 8), true);
}

void testCfgParse() {
    const char* cfg = "# comment\n"
                      "country=JP\n"
                      "network={\n"
                      "\tssid=\"Home AP\"\n"
                      "\tpsk=\"secret12\" # trailing\n"
                      "\tpriority=3\n"
                      "}\n"
                      "network={\n"
                      "  ssid=5465737432\n"
                      "  key_mgmt=NONE\n"
                      "}\n"
                      "network={\n"
                      "ssid=P\"a\\\"b\\x41\"\n"
                      "}\n";
    WifiCfgNetwork n[4];
    CHECK_EQ(wifiCfgNetworks(cfg, strlen(cfg), n, 4), 3);
    CHECK_EQ(n[0].ssidKnown, true);
    CHECK_EQ(n[0].ssidLen, 7);
    CHECK_EQ(memcmp(n[0].ssid, "Home AP", 7), 0);
    CHECK_EQ(n[0].priority, 3);
    CHECK_EQ(n[0].open, false);
    CHECK_EQ(n[1].ssidLen, 5);
    CHECK_EQ(memcmp(n[1].ssid, "Test2", 5), 0);
    CHECK_EQ(n[1].open, true);
    CHECK_EQ(n[2].ssidLen, 4);
    CHECK_EQ(memcmp(n[2].ssid, "a\"bA", 4), 0);
    CHECK_EQ(wifiCfgHasCountry(cfg, strlen(cfg)), true);
    CHECK_EQ(wifiCfgHasCountry("network={\ncountry=US\n}\n", 22), false);
    // 置き換えの途中で止まった写しを使ってよいか
    CHECK_EQ(wifiCfgComplete(cfg, strlen(cfg)), true);
    CHECK_EQ(wifiCfgComplete("country=JP\n", 11), true);
    CHECK_EQ(wifiCfgComplete("country=JP\nnetwork={\n\tssid=\"A\"\n", 29), false); // } がない
    CHECK_EQ(wifiCfgComplete("country=JP", 10), false);                                // 改行で終わらない
    CHECK_EQ(wifiCfgComplete("country=JP\n\0\0\n", 14), false);                     // 0 のバイト
    CHECK_EQ(wifiCfgComplete("", 0), false);
    // 元の最後の行に改行がなくても、書いたものは改行で終わる (PREFER、REMOVE、ADD)
    const char* noNl = "country=JP\nnetwork={\n\tssid=\"A\"\n\tpsk=\"password1\"\n}\n# end";
    char out[WIFI_CFG_MAX];
    size_t outLen = 0;
    WifiCfgChange c;
    c.ssid = (const uint8_t*)"A";
    c.ssidLen = 1;
    const WifiCfgChange::Kind kinds[3] = {WifiCfgChange::PREFER, WifiCfgChange::REMOVE, WifiCfgChange::ADD};
    for (WifiCfgChange::Kind k : kinds) {
        c.kind = k;
        CHECK_EQ(wifiCfgApply(noNl, strlen(noNl), c, out, sizeof out, outLen), true);
        CHECK_EQ(outLen > 0 && out[outLen - 1] == '\n', true);
        CHECK_EQ(wifiCfgComplete(out, outLen), true);
        CHECK_EQ(strstr(out, "# end\n") != nullptr, true);
    }
}

void testCfgApply() {
    char out[2048];
    size_t len = 0;
    const char* psk = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    // 空のファイルに足す: country=JP を足す
    WifiCfgChange c;
    c.ssid = U("Cafe");
    c.ssidLen = 4;
    c.pskHex = psk;
    CHECK_EQ(wifiCfgApply("", 0, c, out, sizeof out, len), true);
    CHECK_STR(out, "country=JP\nnetwork={\n\tssid=\"Cafe\"\n\tpsk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                   "\tpriority=1\n}\n");
    CHECK_EQ(len, strlen(out));
    // ほかの行を残し、同じ SSID は置き換え、priority はほかの最大 + 1
    const char* cfg = "ctrl_interface=x\ncountry=GB\n\nnetwork={\n ssid=\"Home\"\n psk=\"oldpass1\"\n priority=5\n}\n"
                      "network={\n ssid=\"Cafe\"\n key_mgmt=NONE\n}\n# end";
    CHECK_EQ(wifiCfgApply(cfg, strlen(cfg), c, out, sizeof out, len), true);
    CHECK_STR(out, "ctrl_interface=x\ncountry=GB\n\nnetwork={\n ssid=\"Home\"\n psk=\"oldpass1\"\n priority=5\n}\n# end\n"
                   "network={\n\tssid=\"Cafe\"\n\tpsk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
                   "\tpriority=6\n}\n");
    // 消す
    c.kind = WifiCfgChange::REMOVE;
    c.ssid = U("Home");
    CHECK_EQ(wifiCfgApply(cfg, strlen(cfg), c, out, sizeof out, len), true);
    CHECK_STR(out, "ctrl_interface=x\ncountry=GB\n\nnetwork={\n ssid=\"Cafe\"\n key_mgmt=NONE\n}\n# end\n"); // 最後の行に改行を足す
    // 選ぶ (priority を書き換える。ほかの行は残す)
    c.kind = WifiCfgChange::PREFER;
    c.ssid = U("Cafe");
    CHECK_EQ(wifiCfgApply(cfg, strlen(cfg), c, out, sizeof out, len), true);
    CHECK_STR(out, "ctrl_interface=x\ncountry=GB\n\nnetwork={\n ssid=\"Home\"\n psk=\"oldpass1\"\n priority=5\n}\n"
                   "network={\n ssid=\"Cafe\"\n key_mgmt=NONE\n\tpriority=6\n}\n# end\n"); // 最後の行に改行を足す
    c.ssid = U("Home");
    CHECK_EQ(wifiCfgApply(cfg, strlen(cfg), c, out, sizeof out, len), true);
    CHECK_STR(out, "ctrl_interface=x\ncountry=GB\n\nnetwork={\n ssid=\"Home\"\n psk=\"oldpass1\"\n\tpriority=1\n}\n"
                   "network={\n ssid=\"Cafe\"\n key_mgmt=NONE\n}\n# end\n"); // 最後の行に改行を足す
    c.ssid = U("None");
    CHECK_EQ(wifiCfgApply(cfg, strlen(cfg), c, out, sizeof out, len), false);
    // 引用符や制御文字を含む SSID は 16 進。手で入れた (hidden) は scan_ssid=1。パスワードなしは key_mgmt=NONE
    c = WifiCfgChange();
    c.ssid = U("a\"b");
    c.ssidLen = 3;
    c.hidden = true;
    CHECK_EQ(wifiCfgApply("country=JP\n", 11, c, out, sizeof out, len), true);
    CHECK_STR(out, "country=JP\nnetwork={\n\tssid=612262\n\tscan_ssid=1\n\tkey_mgmt=NONE\n\tpriority=1\n}\n");
    // UTF-8 は引用符で囲む
    c.ssid = U("\xe3\x81\x82");
    c.hidden = false;
    CHECK_EQ(wifiCfgApply("country=JP", 10, c, out, sizeof out, len), true);
    CHECK_STR(out, "country=JP\nnetwork={\n\tssid=\"\xe3\x81\x82\"\n\tkey_mgmt=NONE\n\tpriority=1\n}\n");
    // 足りない、正しくない
    CHECK_EQ(wifiCfgApply("", 0, c, out, 20, len), false);
    CHECK_EQ(out[0], 0);
    c.pskHex = "xyz";
    CHECK_EQ(wifiCfgApply("", 0, c, out, sizeof out, len), false);
    c.pskHex = nullptr;
    c.ssidLen = 0;
    CHECK_EQ(wifiCfgApply("", 0, c, out, sizeof out, len), false);
    // 書いたものを読み直すと同じ SSID
    c = WifiCfgChange();
    c.ssid = U("x#y\x01");
    c.ssidLen = 4;
    CHECK_EQ(wifiCfgApply("", 0, c, out, sizeof out, len), true);
    WifiCfgNetwork n[2];
    CHECK_EQ(wifiCfgNetworks(out, len, n, 2), 1);
    CHECK_EQ(n[0].ssidLen, 4);
    CHECK_EQ(memcmp(n[0].ssid, "x#y\x01", 4), 0);
}

void testTextInput() {
    CHECK_EQ(hidToChar(0x04, false, false), 'a');
    CHECK_EQ(hidToChar(0x04, true, false), 'A');
    CHECK_EQ(hidToChar(0x1f, true, false), '@');
    CHECK_EQ(hidToChar(0x1f, true, true), '"'); // JIS の Shift + 2
    CHECK_EQ(hidToChar(0x2f, false, true), '@'); // JIS の @
    CHECK_EQ(hidToChar(0x2c, false, true), ' ');
    CHECK_EQ(hidToChar(0x59, false, false), '1');
    CHECK_EQ(hidToChar(0x28, false, false), 0);
    // JIS では /type (asciiToUsage()) で打った文字がそのまま入る
    for (int c = 0x20; c < 0x7f; c++) {
        uint8_t u;
        bool sh;
        if (!asciiToUsage((char)c, u, sh)) continue;
        if (hidToChar(u, sh, true) != (char)c) {
            printf("  JIS: %c -> %02x %d -> %c\n", c, u, sh, hidToChar(u, sh, true));
            failures++;
        }
    }
}

// ---- Wi-Fi のページ ----

class FakeWifi : public WifiHost {
public:
    WifiState st;
    WifiScanEntry scan[4];
    int scanCount = 0;
    char cfg[WIFI_CFG_MAX] = "";
    size_t cfgLen = 0;
    int scans = 0, reconnects = 0, writes = 0;
    bool open = false, jis = false;
    void wifiState(WifiState& s) override { s = st; }
    int wifiScanResults(WifiScanEntry* out, int max) override {
        for (int i = 0; i < scanCount && i < max; i++) out[i] = scan[i];
        return scanCount;
    }
    bool wifiScan() override {
        scans++;
        return st.live;
    }
    bool wifiReconnect() override {
        reconnects++;
        return st.live;
    }
    bool wifiReadConfig(char* buf, size_t size, size_t& len) override {
        if (cfgLen > size) return false;
        memcpy(buf, cfg, cfgLen);
        len = cfgLen;
        return true;
    }
    bool wifiWriteConfig(const char* text, size_t len, MenuText&) override {
        memcpy(cfg, text, len);
        cfg[len] = 0;
        cfgLen = len;
        writes++;
        return true;
    }
    bool wifiJisKeyboard() const override { return jis; }
    void wifiPageOpen(bool o) override { open = o; }
};

bool g_paged = false; // ページに分けた並び (#651) で同じ試験をする。Wi-Fi と Bluetooth は System のページにある

class Host : public MenuHost {
public:
    MenuLayout menuLayout() const override { return g_paged ? MENU_LAYOUT_PAGES : MENU_LAYOUT_CLASSIC; }
    FakeWifi* wifi = nullptr;
    int restarts = 0;
    Settings restarted;
    bool listFiles(MenuFileKind, const char*, MenuFileList&) override { return true; }
    bool insertDisk(int, const char*, MenuText&) override { return true; }
    const char* diskName(int) override { return ""; }
    void resetMachine() override {}
    bool saveState(int, MenuText&) override { return true; }
    bool loadState(int, MenuText&) override { return true; }
    bool saveSettings(const Settings&, MenuText&) override { return true; }
    bool restart(const Settings& s, MenuText&) override {
        restarts++;
        restarted = s;
        return true;
    }
    WifiHost* wifiHost() override { return wifi; }
    bool savesOnRestart = false;
    bool restartSaves() const override { return savesOnRestart; }
};

// 主のページの label の項目まで下へ動かす
bool onPage(Menu& m, const char* label) {
    for (int i = 0; i < 60; i++) {
        if (strcmp(m.currentLabel(), label) == 0) return true;
        m.key(menu_key::DOWN);
    }
    return false;
}
bool moveTo(Menu& m, const char* label) {
    // ページに分けた並びで、このページになければ、最初のページからは System に入り、System からは最初のページに戻る
    if (g_paged && !onPage(m, label)) m.key(onPage(m, "System") ? menu_key::ENTER : menu_key::ESC);
    for (int i = 0; i < 60; i++) {
        if (strcmp(m.currentLabel(), label) == 0) return true;
        m.key(menu_key::DOWN);
    }
    printf("  no item %s\n", label);
    failures++;
    return false;
}

// usage を US 配列で打つ
void typeUs(Menu& m, const char* s) {
    for (; *s; s++) {
        const char c = *s;
        bool done = false;
        for (int u = 4; u < 0x39 && !done; u++)
            for (int sh = 0; sh < 2 && !done; sh++)
                if (hidToCharUs((uint8_t)u, sh != 0) == c) {
                    m.key((uint8_t)u, sh ? 0x02 : 0);
                    done = true;
                }
    }
}

bool anyLineHas(Menu& m, const char* text) {
    char lines[40][Menu::LINE_BYTES];
    int hl = -1;
    const int n = m.linesForTest(lines, hl);
    for (int i = 0; i < n; i++)
        if (strstr(lines[i], text) != nullptr) return true;
    return false;
}

void testNoWifiBuild() {
    Host h;
    Menu m(h);
    Settings s;
    m.open(s, s);
    for (int i = 0; i < 60; i++) {
        if (strcmp(m.currentLabel(), "Wi-Fi") == 0) {
            printf("  Wi-Fi item without WifiHost\n");
            failures++;
        }
        m.key(menu_key::DOWN);
    }
}

void testScanAndSave() {
    FakeWifi w;
    w.st.live = true;
    w.st.connected = true;
    memcpy(w.st.ssid, "Home", 4);
    w.st.ssidLen = 4;
    w.st.level = -50;
    w.st.ip = 0xc0a80114;
    strcpy(w.cfg, "country=JP\nnetwork={\n\tssid=\"Home\"\n\tpsk=\"homepass\"\n}\n");
    w.cfgLen = strlen(w.cfg);
    memcpy(w.scan[0].ssid, "Weak", 4);
    w.scan[0].ssidLen = 4;
    w.scan[0].level = -80;
    w.scan[0].security = WIFI_SEC_PSK;
    memcpy(w.scan[1].ssid, "Cafe", 4);
    w.scan[1].ssidLen = 4;
    w.scan[1].level = -40;
    w.scan[1].security = WIFI_SEC_PSK;
    memcpy(w.scan[2].ssid, "Home", 4);
    w.scan[2].ssidLen = 4;
    w.scan[2].level = -50;
    w.scan[2].security = WIFI_SEC_PSK;
    memcpy(w.scan[3].ssid, "New3", 4);
    w.scan[3].ssidLen = 4;
    w.scan[3].level = -60;
    w.scan[3].security = WIFI_SEC_SAE;
    w.scanCount = 4;
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    char v[64];
    CHECK_STR(m.currentValue(v, sizeof v), "Home");
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inWifi(), true);
    CHECK_EQ(w.open, true);
    CHECK_EQ(anyLineHas(m, "connected: Home"), true);
    CHECK_EQ(anyLineHas(m, "192.168.1.20"), true);
    CHECK_STR(m.currentLabel(), "Wi-Fi");
    m.key(menu_key::DOWN);
    CHECK_STR(m.currentLabel(), "Find networks");
    m.key(menu_key::ENTER);
    CHECK_EQ(w.scans, 1);
    // 強い順: Cafe、Home (saved)、New3 (WPA3)、Weak
    CHECK_STR(m.currentLabel(), "Cafe");
    CHECK_EQ(anyLineHas(m, "saved"), true);
    m.key(menu_key::DOWN);
    m.key(menu_key::DOWN);
    CHECK_STR(m.currentLabel(), "New3");
    m.key(menu_key::ENTER);
    CHECK_EQ(strstr(m.status(), "not supported") != nullptr, true);
    m.key(menu_key::HOME);
    m.key(menu_key::ENTER); // Cafe
    CHECK_STR(m.currentLabel(), "Password");
    typeUs(m, "Sh0rt");
    CHECK_EQ(m.wifiForTest().passLenForTest(), 5u);
    // 画面にパスワードを出さない
    CHECK_EQ(anyLineHas(m, "Sh0rt"), false);
    CHECK_EQ(anyLineHas(m, "*****_"), true);
    m.key(menu_key::DOWN); // Keyboard
    m.key(menu_key::DOWN); // Save
    CHECK_STR(m.currentLabel(), "Save and connect");
    m.key(menu_key::ENTER);
    CHECK_STR(m.status(), "the password is 8 to 63 characters");
    CHECK_EQ(w.writes, 0);
    m.key(menu_key::UP);
    m.key(menu_key::UP);
    CHECK_STR(m.currentLabel(), "Password");
    m.key(menu_key::BACKSPACE);
    typeUs(m, "t-Pass!");
    CHECK_EQ(m.wifiForTest().passLenForTest(), 11u);
    m.key(menu_key::ENTER); // 次の行 (Keyboard)
    m.key(menu_key::ENTER); // JIS に
    m.key(menu_key::ENTER); // US に戻す
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER); // 保存
    CHECK_EQ(w.writes, 1);
    CHECK_EQ(w.reconnects, 1);
    CHECK_STR(m.status(), "saved; connecting...");
    CHECK_EQ(m.wifiForTest().passWipedForTest(), true);
    // 平文のパスワードは書かない。psk は "Sh0rt-Pass!" と "Cafe" から作ったもの
    CHECK_EQ(strstr(w.cfg, "Sh0rt") == nullptr, true);
    char hex[65];
    wifiPskHex("Sh0rt-Pass!", 11, U("Cafe"), 4, hex, sizeof hex);
    CHECK_EQ(strstr(w.cfg, hex) != nullptr, true);
    CHECK_EQ(strstr(w.cfg, "ssid=\"Home\"") != nullptr, true);
    CHECK_EQ(strstr(w.cfg, "\tpriority=1\n") != nullptr, true);
    CHECK_STR(m.currentLabel(), "Wi-Fi");
    // Saved networks: 2 つ。Cafe を選んで消す (2 度押し)
    moveTo(m, "Saved networks");
    CHECK_EQ(anyLineHas(m, "Saved networks  2"), true);
    m.key(menu_key::ENTER);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_STR(m.currentLabel(), "Connect now");
    m.key(menu_key::DOWN);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_EQ(w.writes, 1);
    CHECK_STR(m.status(), "press Enter again to delete");
    m.key(menu_key::ENTER);
    CHECK_EQ(w.writes, 2);
    CHECK_EQ(strstr(w.cfg, "Cafe") == nullptr, true);
    CHECK_STR(m.status(), "deleted");
    // Esc で主のページへ。メニューの外から見て Wi-Fi のページを閉じた
    m.key(menu_key::ESC);
    CHECK_EQ(m.inWifi(), false);
    CHECK_EQ(w.open, false);
    CHECK_STR(m.currentLabel(), "Wi-Fi");
}

void testManualAndRestart() {
    // Wi-Fi が動いていない (wifi=off): 保存すると wifi=on にして Restart を勧める
    FakeWifi w;
    w.st.live = false;
    w.st.restartHelps = true;
    w.st.reason = "Wi-Fi is off";
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    char v[64];
    CHECK_STR(m.currentValue(v, sizeof v), "off");
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "Wi-Fi is off"), true);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER); // Find networks: 走査できない
    CHECK_STR(m.status(), "Wi-Fi is off");
    CHECK_STR(m.currentLabel(), "Find networks");
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER); // Add by name
    CHECK_STR(m.currentLabel(), "SSID");
    typeUs(m, "Hide");
    m.key(menu_key::BACKSPACE);
    typeUs(m, "den");
    m.key(menu_key::ENTER);
    CHECK_STR(m.currentLabel(), "Password");
    m.key(menu_key::DOWN);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER); // パスワードなしで保存 (open)
    CHECK_EQ(w.writes, 1);
    CHECK_STR(w.cfg, "country=JP\nnetwork={\n\tssid=\"Hidden\"\n\tscan_ssid=1\n\tkey_mgmt=NONE\n\tpriority=1\n}\n");
    CHECK_STR(m.status(), "saved; Restart to use Wi-Fi");
    CHECK_EQ(m.pending().wifi, 1);
    // wifi が on になったので、その場で保存と再起動を尋ねる (#536)。状態の行はそのまま出す
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_STR(m.currentLabel(), "Restart");
    CHECK_EQ(anyLineHas(m, "saved; Restart to use Wi-Fi"), true);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inWifi(), true);
    CHECK_STR(m.currentLabel(), "Restart");
    CHECK_EQ(anyLineHas(m, "* = applied after Restart"), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(h.restarts, 1);
    CHECK_EQ(h.restarted.wifi, 1);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(w.open, false);
}

void testCloseWipes() {
    FakeWifi w;
    w.st.live = true;
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    moveTo(m, "Add by name");
    m.key(menu_key::ENTER);
    typeUs(m, "Net");
    m.key(menu_key::DOWN);
    w.jis = true;
    typeUs(m, "secretpass");
    CHECK_EQ(m.wifiForTest().passLenForTest(), 10u);
    // メニューのキーで閉じる: パスワードを消す
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(m.wifiForTest().passWipedForTest(), true);
    CHECK_EQ(w.open, false);
    CHECK_EQ(w.writes, 0);
    // 設定を変えてある: 閉じる前の確かめ (#536) が出る。戻ればパスワードは残り、閉じれば消す
    m.open(s, s);
    moveTo(m, "RAM");
    m.key(menu_key::RIGHT);
    moveTo(m, "Wi-Fi");
    m.key(menu_key::ENTER);
    moveTo(m, "Add by name");
    m.key(menu_key::ENTER);
    typeUs(m, "Net");
    m.key(menu_key::DOWN);
    typeUs(m, "secretpass");
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), true);
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_EQ(m.wifiForTest().passLenForTest(), 10u);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inWifi(), true);
    CHECK_EQ(m.wifiForTest().passLenForTest(), 10u);
    CHECK_EQ(w.open, true);
    m.key(menu_key::SCROLL_LOCK);
    m.key(menu_key::DOWN);
    CHECK_STR(m.currentLabel(), "Close without saving");
    m.key(menu_key::ENTER);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(m.wifiForTest().passWipedForTest(), true);
    CHECK_EQ(w.open, false);
    CHECK_EQ(w.writes, 0);
    // Esc での取り消しも消す
    m.open(s, s);
    moveTo(m, "Wi-Fi");
    m.key(menu_key::ENTER);
    moveTo(m, "Add by name");
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "Keyboard    JIS"), true); // Pi 400 の日本語版なら JIS から
    m.key(menu_key::DOWN);
    typeUs(m, "abc");
    m.key(menu_key::ESC);
    CHECK_STR(m.status(), "not saved");
    CHECK_EQ(m.wifiForTest().passWipedForTest(), true);
    CHECK_STR(m.currentLabel(), "Add by name");
}

// 名前を打って足した網 (scan_ssid=1) のパスワードを変えても、scan_ssid=1 を残す
// Wi-Fi の on / off を変えたら、その場で保存と再起動を尋ねる (#536)。on にしても再起動で動かないとき (net=off など) は
// 出さない (ページの 2 行目の理由を隠さない)
void testToggleAsksRestart() {
    FakeWifi w;
    w.st.live = false;
    w.st.restartHelps = true;
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    CHECK_STR(m.currentLabel(), "Wi-Fi");
    m.key(menu_key::RIGHT);
    CHECK_EQ(m.pending().wifi, 1);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(h.restarts, 1);
    CHECK_EQ(h.restarted.wifi, 1);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(w.open, false);
    // 再起動しても動かない
    w.st.restartHelps = false;
    w.st.reason = "Wi-Fi needs net=on in pix68k.cfg";
    h.savesOnRestart = true; // ベアメタル版と同じ
    m.open(s, s);
    moveTo(m, "Wi-Fi");
    m.key(menu_key::ENTER);
    m.key(menu_key::RIGHT);
    CHECK_EQ(m.pending().wifi, 1);
    CHECK_EQ(m.inLeavePrompt(), false);
    // そのまま閉じようとしたときの確かめには、動かない理由を出す
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_EQ(anyLineHas(m, "Wi-Fi needs net=on in pix68k.cfg"), true);
    // Back で戻り、主のページで保存する: 「再起動で反映」とは言わず、理由を添える。閉じるときの 2 行目も同じ
    m.key(menu_key::ESC);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inWifi(), false);
    moveTo(m, "Save settings");
    m.key(menu_key::ENTER);
    CHECK_STR(m.status(), "settings saved; Wi-Fi needs net=on in pix68k.cfg");
    m.key(menu_key::ESC);
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_EQ(anyLineHas(m, "Wi-Fi needs net=on in pix68k.cfg"), true);
    CHECK_STR(m.currentLabel(), "Back"); // 再起動は勧めない
    m.key(menu_key::UP);
    CHECK_STR(m.currentLabel(), "Close (saved)");
    m.key(menu_key::ENTER);
    CHECK_EQ(m.isOpen(), false);
    // 動いているのを off にする
    w.st.live = true;
    Settings on;
    on.wifi = 1;
    m.open(on, on);
    moveTo(m, "Wi-Fi");
    m.key(menu_key::ENTER);
    m.key(menu_key::RIGHT);
    CHECK_EQ(m.pending().wifi, 0);
    CHECK_EQ(m.inLeavePrompt(), true);
}

// 消す確かめ (Delete の 1 回目) のあとで設定メニューのキーを押し、閉じる前の確かめ (#536) から戻ったら、次の Enter では消さない
void testDeleteDisarmedByLeavePrompt() {
    FakeWifi w;
    w.st.live = true;
    strcpy(w.cfg, "country=JP\nnetwork={\n\tssid=\"Hidden\"\n\tscan_ssid=1\n\tpsk=\"oldpass1\"\n\tpriority=1\n}\n");
    w.cfgLen = strlen(w.cfg);
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "RAM")) return;
    m.key(menu_key::RIGHT);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    if (!moveTo(m, "Saved networks")) return;
    m.key(menu_key::ENTER);
    m.key(menu_key::ENTER); // Hidden
    if (!moveTo(m, "Delete")) return;
    m.key(menu_key::ENTER);
    CHECK_STR(m.status(), "press Enter again to delete");
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inWifi(), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(w.writes, 0);
    CHECK_STR(m.status(), "press Enter again to delete");
    m.key(menu_key::ENTER);
    CHECK_EQ(w.writes, 1);
}

void testChangePasswordKeepsHidden() {
    FakeWifi w;
    w.st.live = true;
    strcpy(w.cfg, "country=JP\nnetwork={\n\tssid=\"Hidden\"\n\tscan_ssid=1\n\tpsk=\"oldpass1\"\n\tpriority=1\n}\n");
    w.cfgLen = strlen(w.cfg);
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    if (!moveTo(m, "Saved networks")) return;
    m.key(menu_key::ENTER);
    m.key(menu_key::ENTER); // Hidden
    if (!moveTo(m, "Change password")) return;
    m.key(menu_key::ENTER);
    CHECK_STR(m.currentLabel(), "Password");
    typeUs(m, "newpass12");
    if (!moveTo(m, "Save and connect")) return;
    m.key(menu_key::ENTER);
    CHECK_EQ(w.writes, 1);
    CHECK_EQ(strstr(w.cfg, "\tscan_ssid=1\n") != nullptr, true);
    CHECK_EQ(strstr(w.cfg, "oldpass1") == nullptr, true);
    CHECK_EQ(strstr(w.cfg, "newpass12") == nullptr, true);
    CHECK_EQ(strstr(w.cfg, "\tpsk=") != nullptr, true);
}

// つなぎ直しを頼んだあと、つながったら状態の行が connected になる
void testReconnectSettles() {
    FakeWifi w;
    w.st.live = true;
    w.st.connected = true;
    w.st.connectedSeq = 3;
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    if (!moveTo(m, "Reconnect")) return;
    m.key(menu_key::ENTER);
    CHECK_EQ(w.reconnects, 1);
    CHECK_STR(m.status(), "reconnecting...");
    m.tick(); // まだ前の接続のまま
    CHECK_STR(m.status(), "reconnecting...");
    w.st.connected = false;
    m.tick();
    CHECK_STR(m.status(), "reconnecting...");
    w.st.connected = true;
    w.st.connectedSeq = 4;
    m.tick();
    CHECK_STR(m.status(), "connected");
}

// 読み直しに失敗したとき、保存した網と違う網につながったとき
void testReconnectFailures() {
    FakeWifi w;
    w.st.live = true;
    w.st.connected = true;
    memcpy(w.st.ssid, "Home", 4);
    w.st.ssidLen = 4;
    w.st.connectedSeq = 1;
    w.st.reloadSeq = 5;
    w.st.reloadFailed = true; // 前の読み直しの結果は見ない
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    if (!moveTo(m, "Reconnect")) return;
    m.key(menu_key::ENTER);
    m.tick();
    CHECK_STR(m.status(), "reconnecting...");
    w.st.reloadSeq = 6; // 読めなかった
    m.tick();
    CHECK_STR(m.status(), "wifi.cfg error; kept the previous settings");
    // 走査から新しい網を足したが、前の網に戻った
    w.st.reloadFailed = false;
    memcpy(w.scan[0].ssid, "Cafe", 4);
    w.scan[0].ssidLen = 4;
    w.scan[0].level = -40;
    w.scan[0].security = WIFI_SEC_PSK;
    w.scanCount = 1;
    if (!moveTo(m, "Find networks")) return;
    m.key(menu_key::ENTER);
    CHECK_STR(m.currentLabel(), "Cafe");
    m.key(menu_key::ENTER);
    typeUs(m, "cafepass1");
    if (!moveTo(m, "Save and connect")) return;
    m.key(menu_key::ENTER);
    CHECK_STR(m.status(), "saved; connecting...");
    w.st.reloadSeq = 7;
    w.st.connectedSeq = 2; // Home のまま
    m.tick();
    CHECK_STR(m.status(), "could not join; connected to another saved network");
    // Connect now で Cafe を選び直し、今度はつながった
    if (!moveTo(m, "Saved networks")) return;
    m.key(menu_key::ENTER);
    m.key(menu_key::ENTER); // 保存した網は Cafe だけ
    CHECK_STR(m.currentLabel(), "Connect now");
    m.key(menu_key::ENTER);
    CHECK_STR(m.status(), "saved; connecting...");
    memcpy(w.st.ssid, "Cafe", 4);
    w.st.connectedSeq = 3;
    m.tick();
    CHECK_STR(m.status(), "connected");
}

// 走査の一覧を並べ直しても、カーソルは同じ網に残る
void testScanCursorFollows() {
    FakeWifi w;
    w.st.live = true;
    const char* names[3] = {"AAAA", "BBBB", "CCCC"};
    const int levels[3] = {-40, -50, -60};
    for (int i = 0; i < 3; i++) {
        memcpy(w.scan[i].ssid, names[i], 4);
        w.scan[i].ssidLen = 4;
        w.scan[i].level = (int16_t)levels[i];
        w.scan[i].security = WIFI_SEC_PSK;
    }
    w.scanCount = 3;
    Host h;
    h.wifi = &w;
    Menu m(h);
    Settings s;
    s.wifi = 1;
    m.open(s, s);
    if (!moveTo(m, "Wi-Fi")) return;
    m.key(menu_key::ENTER);
    if (!moveTo(m, "Find networks")) return;
    m.key(menu_key::ENTER);
    m.key(menu_key::DOWN);
    CHECK_STR(m.currentLabel(), "BBBB");
    w.scan[1].level = -30; // BBBB が先頭へ
    m.tick();
    CHECK_STR(m.currentLabel(), "BBBB");
    w.scanCount = 2; // CCCC が消えても BBBB のまま
    m.tick();
    CHECK_STR(m.currentLabel(), "BBBB");
}

} // namespace

void runAll() {
    testSha1AndPbkdf2();
    testCfgParse();
    testCfgApply();
    testTextInput();
    testNoWifiBuild();
    testScanAndSave();
    testManualAndRestart();
    testCloseWipes();
    testToggleAsksRestart();
    testDeleteDisarmedByLeavePrompt();
    testChangePasswordKeepsHidden();
    testReconnectSettles();
    testReconnectFailures();
    testScanCursorFollows();
}

int main() {
    runAll();
    g_paged = true;
    runAll();
    return finish();
}
