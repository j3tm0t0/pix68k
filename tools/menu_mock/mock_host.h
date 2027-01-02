// 画面案の道具と測定で使う、項目がすべて出る MenuHost。名前はどれも作り物
#pragma once

#include <string.h>

#include "platform/menu.h"
#include "x68k/keyboard.h"

// Wi-Fi のパスワードの入力でだけ使う。道具では打たないので、X68000 のコードをリンクせずに済むよう空にする
uint8_t x68k::Keyboard::fromHid(uint8_t) { return 0; }
uint8_t x68k::Keyboard::fromAscii(char, bool&) { return 0; }

namespace mock {
using namespace platform;

class Host : public MenuHost, public WifiHost, public BtMenuHost {
public:
    MenuLayout layout = MENU_LAYOUT_PAGES;
    bool all = false; // ときどきしか出ない項目 (USB-FDD、更新、戻す) も出す
    char fd[2][Settings::PATH_SIZE] = {"HUMAN302.XDF", "games/ゲームディスク (1).xdf"};

    MenuGuide guide = MENU_GUIDE_KEYBOARD;
    int resets = 0;

    MenuLayout menuLayout() const override { return layout; }
    MenuGuide menuGuide() const override { return guide; }
    bool listFiles(MenuFileKind kind, const char* dir, MenuFileList& list) override {
        static const char* const kNames[] = {
            "HUMAN302.XDF", "blank.xdf", "ゲームディスク (1).xdf", "ゲームディスク (2).xdf", "SAMPLE_GAME_DISK_A.DIM",
            "とても長い名前のゲームのディスク (1).xdf", "とても長い名前のゲームのディスク (2).xdf",
            "A_VERY_LONG_FILE_NAME_FOR_THE_MENU_TEST_1992_(DISK_1_OF_2).XDF",
            "A_VERY_LONG_FILE_NAME_FOR_THE_MENU_TEST_1992_(DISK_2_OF_2).XDF", "音楽データ集.dim", "開発ツール.xdf", "ﾊﾝｶｸｶﾅ.xdf",
            "system.hdf", "work.hds", "data.hds", "music.cue", "辞書.iso"};
        if (strcmp(dir, "games/") == 0) {
            list.add("rpg", true), list.add("アクション", true), list.add("シューティング", true);
        } else {
            list.add("games", true), list.add("ツール", true);
        }
        for (const char* n : kNames)
            if (MenuFileList::matches(n, kind)) list.add(n);
        return true;
    }
    const char* imageRootName() override { return "/pix68k/"; }
    bool insertDisk(int d, const char* n, MenuText&) override { return copyString(fd[d], sizeof fd[d], n), true; }
    const char* diskName(int d) override { return fd[d]; }
    const char* bootProfile() const override { return profiles ? current : nullptr; }
    char current[PROFILE_NAME_MAX + 1] = "action";
    bool profiles = true; // 起動の組み合わせがある
    bool listProfiles(ProfileList& l) override {
        static const char* const kTitles[][2] = {{"action", "アクションゲーム (10MHz)"}, {"human", "Human68k ver 3.02"}, {"music", "音楽を聴く (MIDI: SC-55)"},
                                                 {"puzzle", ""}, {"racing-060", "レースゲーム (060turbo、とても長い題の組み合わせの見本)"}, {"sxwindow", "SX-WINDOW ver 3.1"}, {"x68030", "X68030 の開発環境"}};
        for (const auto& t : kTitles) l.add(t[0], t[1]);
        for (int i = 1; i <= 35; i++) {
            char n[16];
            MenuText b(n, sizeof n);
            b.add(i < 10 ? "game-0" : "game-").add((long)i);
            l.add(n, "ゲームの題");
        }
        return true;
    }
    bool canSaveProfile() const override { return profiles; }
    ProfileFound findProfile(const char* n) override { return strcmp(n, "action") == 0 || strcmp(n, "human") == 0 ? ProfileFound::YES : ProfileFound::NO; }
    bool saveSettingsAs(const Settings&, const char* n, const char*, bool, MenuText&) override { return copyString(current, sizeof current, n), true; }
    bool restartWithProfile(const Settings&, const char*, bool, MenuText&) override { return true; }
    void resetMachine() override { resets++; }
    bool saveState(int, MenuText&) override { return true; }
    bool loadState(int, MenuText&) override { return true; }
    bool stateTime(int, platform::MenuTime& t) override {
        t = {2026, 1, 2, 3, 4};
        return true;
    }
    unsigned stateFiles(int slot) override { return slot == 0 ? STATE_KNOWN | STATE_USED | STATE_BACKUP : (unsigned)STATE_KNOWN; }
    bool saveSettings(const Settings&, MenuText&) override { return true; }
    bool restart(const Settings&, MenuText&) override { return true; }
    bool restartSaves() const override { return true; }
    bool has020() const override { return true; }
    bool hasVideo() const override { return true; }
    bool hasBezel() const override { return true; }
    bool hasMixer() const override { return true; }
    bool hasUsbAudio() const override { return true; }
    bool soundInfo(SoundInfo& i) override {
        static const int kPeak[] = {53, 31, -1, -1, 72, -1, 88};
        copyString(i.sources, sizeof i.sources, "OPM ADPCM MIDI:MT-32");
        for (int k = 0; k < Settings::VOLUMES; k++) i.peak[k] = kPeak[k];
        i.clipped = 0;
        return true;
    }
    bool hasOsdBars() const override { return true; }
    bool hasPadSetup() const override { return true; }
    WifiHost* wifiHost() override { return this; }
    BtMenuHost* btMenuHost() override { return this; }
    bool hasRealFloppy(int d) const override { return all && d == 0; }
    int floppyWriteUnit() const override { return all ? 1 : -1; }
    bool prepareFloppyWrite(const char*, FloppyWriteInfo& info, MenuText&) override {
        info.partial = true;
        for (int i = 0; i < FloppyWriteInfo::BAD_LINES; i++) {
            char b[48];
            MenuText t(b, sizeof b);
            t.add("C").add((long)(i * 7)).add(" H0: sector 1, 2, 5");
            info.addBad(t.str());
        }
        return true;
    }
    const char* rollbackVersion() const override { return all ? "v0.2.8" : nullptr; }
    bool hasQuit() const override { return true; }
    bool hasUpdateCheck() const override { return true; }
    const char* updateInfo() const override { return all ? "v0.3.0 available" : nullptr; }
    const char* updateVersion() const override { return all ? "v0.3.0" : nullptr; }

    void wifiState(WifiState& s) override {
        s.live = s.connected = true;
        memcpy(s.ssid, "home-network", 12), s.ssidLen = 12;
        s.level = -52;
        s.ip = 0xc0a80114;
    }
    int wifiScanResults(WifiScanEntry*, int) override { return 0; }
    bool wifiScan() override { return true; }
    bool wifiReconnect() override { return true; }
    bool wifiReadConfig(char* b, size_t n, size_t& len) override {
        copyString(b, n, "network={\n\tssid=\"home\"\n\tpsk=\"password\"\n}\n");
        len = strlen(b);
        return true;
    }
    bool wifiWriteConfig(const char*, size_t, MenuText&) override { return true; }
    void btMenuState(BtMenuState&) override {}
    int btMenuPads(BtMenuPad*, int) override { return 0; }
    bool btMenuSearch(bool) override { return true; }
    bool btMenuForget(const char*) override { return true; }
};

inline Settings settings(int cpu = 68000) {
    Settings s;
    s.cpu = cpu;
    s.ramMB = 4;
    s.midi = 1;
    s.wifi = 1;
    copyString(s.hd0, sizeof s.hd0, "system.hdf");
    copyString(s.sc[0], sizeof s.sc[0], "work.hds");
    return s;
}
// 名前の項目までカーソルを動かす
inline bool moveTo(Menu& m, const char* label) {
    for (int i = 0; i < 60; i++) {
        if (strcmp(m.currentLabel(), label) == 0) return true;
        m.key(menu_key::DOWN);
    }
    return false;
}
inline void enter(Menu& m, const char* label) {
    if (moveTo(m, label)) m.key(menu_key::ENTER);
}

// 768x512 の、X68000 らしい作り物の画面 (字は 8x16 のメニューの字)
inline void fakeScreen(uint32_t* px) {
    for (int y = 0; y < 512; y++)
        for (int x = 0; x < 768; x++) {
            uint32_t c = 0x000028 + ((uint32_t)(y / 4) << 8 & 0x7f00) / 2 + (uint32_t)(y / 6);
            const int hx = x - 560, hy = y - 170, d = hx * hx + hy * hy;
            if (d < 90 * 90) c = 0xf0a030 - (uint32_t)(y - 80) / 3 * 0x000300;
            const int m1 = 330 + (x * 7 % 211 > 105 ? 211 - x * 7 % 211 : x * 7 % 211) / 3;
            if (y > m1) c = 0x204020 + ((uint32_t)(y - m1) / 8 << 8);
            if (y > 420) c = ((x / 32 + y / 23) & 1) ? 0x705030 : 0x503820;
            px[y * 768 + x] = c;
        }
    auto say = [&](int x, int y, const char* s) {
        Menu::drawText(px, 768, 768, 512, x, y, s, 48, 1, 0xffffff);
    };
    say(8, 8, "Human68k version 3.02");
    say(8, 40, "A>dir /w");
    say(8, 72, "COMMAND.X   CONFIG.SYS  AUTOEXEC.BAT");
    say(8, 104, "A>_");
    say(8, 488, "SCORE 0012300   HI 0050000   LEFT 3");
}

} // namespace mock
