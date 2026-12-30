// 設定メニューの Bluetooth のページ (platform/menu_bt.h、#525) のテスト
#include "platform/menu.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

using namespace platform;

namespace {

struct FakeBt : BtMenuHost {
    BtMenuState st;
    std::vector<BtMenuPad> pads;
    int searches = 0, stops = 0;
    bool searchOk = true;
    std::string forgotten;
    void btMenuState(BtMenuState& s) override { s = st; }
    int btMenuPads(BtMenuPad* out, int max) override {
        int n = 0;
        for (; n < (int)pads.size() && n < max; n++) out[n] = pads[n];
        return n;
    }
    bool btMenuSearch(bool start) override {
        if (!start) {
            stops++;
            st.searching = false;
            return true;
        }
        if (!searchOk || !st.live) return false; // 動いていなければ探せない
        searches++;
        st.searching = true;
        return true;
    }
    bool btMenuForget(const char* address) override {
        for (size_t i = 0; i < pads.size(); i++)
            if (strcmp(pads[i].address, address) == 0) {
                forgotten = address;
                pads.erase(pads.begin() + (long)i);
                return true;
            }
        return false;
    }
};

bool g_paged = false; // ページに分けた並び (#651) で同じ試験をする。Wi-Fi と Bluetooth は System のページにある

class Host : public MenuHost {
public:
    MenuLayout menuLayout() const override { return g_paged ? MENU_LAYOUT_PAGES : MENU_LAYOUT_CLASSIC; }
    FakeBt* bt = nullptr;
    int restarts = 0;
    bool restartSaves() const override { return true; } // ベアメタル版と同じ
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
    BtMenuHost* btMenuHost() override { return bt; }
};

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

bool anyLineHas(Menu& m, const char* text) {
    char lines[40][Menu::LINE_BYTES];
    int hl = -1;
    const int n = m.linesForTest(lines, hl);
    for (int i = 0; i < n; i++)
        if (strstr(lines[i], text) != nullptr) return true;
    return false;
}

BtMenuPad pad(const char* address, bool connected, int joystick) {
    BtMenuPad p;
    strcpy(p.address, address);
    p.connected = connected;
    p.joystick = joystick;
    return p;
}

// Bluetooth を使えない機種では、項目を出さない
void testNoItem() {
    Host h;
    Menu m(h);
    Settings s;
    m.open(s, s);
    for (int i = 0; i < 60; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "Bluetooth") != 0, true);
        m.key(menu_key::DOWN);
    }
}

// 止めてあるとき: 理由を出し、on にして Restart できる。探すことはできない
void testOff() {
    FakeBt b;
    strcpy(b.st.reason, "Bluetooth is off (bluetooth=off)");
    Host h;
    h.bt = &b;
    Menu m(h);
    Settings s;
    m.open(s, s);
    CHECK_EQ(moveTo(m, "Bluetooth"), true);
    char value[40];
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "off"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inBluetooth(), true);
    CHECK_EQ(anyLineHas(m, "Bluetooth is off (bluetooth=off)"), true);
    CHECK_EQ(strcmp(m.currentLabel(), "Bluetooth"), 0);
    m.key(menu_key::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Find a pad"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.searches, 0);
    CHECK_EQ(anyLineHas(m, "Bluetooth is off (bluetooth=off)"), true);
    m.key(menu_key::UP);
    // on にすると、その場で保存と再起動を尋ねる (#536)。Esc でページに戻れる
    m.key(menu_key::RIGHT);
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_EQ(anyLineHas(m, "Changes marked * need a restart"), true);
    CHECK_EQ(strcmp(m.currentLabel(), "Save and restart"), 0);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inLeavePrompt(), false);
    CHECK_EQ(m.inBluetooth(), true);
    CHECK_EQ(anyLineHas(m, "*Bluetooth        on"), true);
    CHECK_EQ(anyLineHas(m, "* = applied after Restart"), true);
    CHECK_EQ(anyLineHas(m, " Save and restart"), true); // ページの Restart の行
    // off に戻すときは尋ねない (動いている値と同じ)。もう一度 on にして、Enter 1 回で保存して再起動する
    m.key(menu_key::RIGHT);
    CHECK_EQ(m.inLeavePrompt(), false);
    CHECK_EQ(anyLineHas(m, " Save and restart"), false);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(h.restarts, 1);
    CHECK_EQ(h.restarted.bluetooth, 1);
    CHECK_EQ(m.isOpen(), false);
    // on にしたあと、ページの Restart の行でも同じ
    m.open(s, s);
    moveTo(m, "Bluetooth");
    m.key(menu_key::ENTER);
    m.key(menu_key::RIGHT);
    m.key(menu_key::ESC);
    m.key(menu_key::DOWN);
    m.key(menu_key::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Restart"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(h.restarts, 2);
    // on にしたまま設定メニューのキーで閉じようとすると尋ね、Back でページに戻る
    m.open(s, s);
    moveTo(m, "Bluetooth");
    m.key(menu_key::ENTER);
    m.key(menu_key::RIGHT);
    m.key(menu_key::ESC);
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(menu_key::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inBluetooth(), true);
    m.key(menu_key::SCROLL_LOCK);
    m.key(menu_key::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Close without saving"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(h.restarts, 2);
}

// 動いているとき: 探して登録し、一覧に出る。つながるとジョイスティックの番号が出る。消せる
void testFindAndRemove() {
    FakeBt b;
    b.st.live = true;
    strcpy(b.st.address, "02:00:00:00:00:01");
    Host h;
    h.bt = &b;
    Menu m(h);
    Settings s;
    s.bluetooth = 1;
    m.open(s, s);
    CHECK_EQ(moveTo(m, "Bluetooth"), true);
    char value[40];
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "0 pads"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "ready, address 02:00:00:00:00:01"), true);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.searches, 1);
    CHECK_EQ(anyLineHas(m, "hold PS + SHARE"), true);
    CHECK_EQ(strcmp(m.currentLabel(), "Stop searching"), 0);
    // 探している間に見つかって登録された
    CHECK_EQ(m.tick(), true);
    b.pads.push_back(pad("02:00:00:00:00:02", true, 1));
    b.st.searching = false;
    CHECK_EQ(m.tick(), true);
    CHECK_EQ(anyLineHas(m, "paired"), true);
    CHECK_EQ(anyLineHas(m, "02:00:00:00:00:02  joystick 1"), true);
    // 同じパッドを USB でも使っている (#736)
    CHECK_EQ(anyLineHas(m, "(USB)"), false);
    b.pads.back().usb = true;
    CHECK_EQ(m.tick(), true);
    CHECK_EQ(anyLineHas(m, "joystick 1 (USB)"), true);
    b.pads.back().usb = false;
    CHECK_EQ(strcmp(m.currentLabel(), "Find a pad"), 0);
    // 見つからずに終わったとき、途中でやめたとき
    m.key(menu_key::ENTER);
    CHECK_EQ(b.searches, 2);
    b.st.searching = false;
    m.tick();
    CHECK_EQ(anyLineHas(m, "search ended"), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.searches, 3);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.stops, 1);
    m.tick();
    // 消す確認の途中で探索が終わったら、確認は取り消す (確認の文が消えるので)
    m.key(menu_key::ENTER);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "press Enter again"), true);
    b.st.searching = false;
    m.tick();
    CHECK_EQ(anyLineHas(m, "press Enter again"), false);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.forgotten.empty(), true);
    CHECK_EQ(anyLineHas(m, "press Enter again"), true);
    m.key(menu_key::UP);
    // 始められなかったとき
    b.searchOk = false;
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "cannot search now"), true);
    b.searchOk = true;

    // 2 台目は登録だけ (つながっていない)。一覧が増えても、カーソルは同じパッドに残る
    m.key(menu_key::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "02:00:00:00:00:02"), 0);
    b.pads.insert(b.pads.begin(), pad("AA:BB:CC:DD:EE:FF", false, 0));
    m.tick();
    CHECK_EQ(strcmp(m.currentLabel(), "02:00:00:00:00:02"), 0);
    CHECK_EQ(anyLineHas(m, "AA:BB:CC:DD:EE:FF  paired"), true);
    // 消す: 1 回目の Enter では確かめるだけ。ほかへ動いたら取り消し
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "press Enter again to remove this pad"), true);
    CHECK_EQ(b.forgotten.empty(), true);
    m.key(menu_key::UP);
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.forgotten.empty(), true);
    // 確かめの途中で設定メニューのキーを押し、閉じる前の確かめ (#536) から戻ったら、消す確かめは取り消してある
    auto go = [&m](const char* label) {
        for (int i = 0; i < 10 && strcmp(m.currentLabel(), label) != 0; i++) m.key(menu_key::UP);
    };
    go("Bluetooth");
    m.key(menu_key::RIGHT); // off にする → その場の確かめ
    CHECK_EQ(m.inLeavePrompt(), true);
    CHECK_EQ(m.tick(), false); // 確かめを出している間は読み直さない (状態の行を書き換えない)
    m.key(menu_key::ESC);
    go("02:00:00:00:00:02");
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "press Enter again to remove this pad"), true);
    m.key(menu_key::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(menu_key::ESC);
    CHECK_EQ(anyLineHas(m, "press Enter again to remove this pad"), false);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.forgotten.empty(), true);
    CHECK_EQ(anyLineHas(m, "press Enter again to remove this pad"), true);
    go("Bluetooth");
    m.key(menu_key::RIGHT); // on に戻す (動いている値と同じなので尋ねない)
    CHECK_EQ(m.inLeavePrompt(), false);
    go("02:00:00:00:00:02");
    m.key(menu_key::ENTER);
    CHECK_EQ(b.forgotten.empty(), true);
    m.key(menu_key::ENTER);
    CHECK_EQ(b.forgotten == "02:00:00:00:00:02", true);
    CHECK_EQ(anyLineHas(m, "removed"), true);
    CHECK_EQ(anyLineHas(m, "02:00:00:00:00:02"), false);
    CHECK_EQ(strcmp(m.currentLabel(), "Restart"), 0); // 消えたパッドのあとの行に残る
    // Restart / Back に置いているとき、一覧が減ってもその項目のまま
    m.key(menu_key::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
    b.pads.clear();
    m.tick();
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inBluetooth(), false);
    CHECK_EQ(strcmp(m.currentLabel(), "Bluetooth"), 0);
    // Esc でも戻れる。設定メニューのキーで閉じる
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inBluetooth(), true);
    m.key(menu_key::ESC);
    CHECK_EQ(m.inBluetooth(), false);
    m.key(menu_key::ENTER);
    CHECK_EQ(m.key(menu_key::SCROLL_LOCK), false);
    CHECK_EQ(m.tick(), false);
}

// 始めている最中と、失敗したとき
void testStartingAndFailed() {
    FakeBt b;
    b.st.starting = true;
    Host h;
    h.bt = &b;
    Menu m(h);
    Settings s;
    s.bluetooth = 1;
    m.open(s, s);
    CHECK_EQ(moveTo(m, "Bluetooth"), true);
    char value[40];
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "starting"), 0);
    m.key(menu_key::ENTER);
    CHECK_EQ(anyLineHas(m, "starting..."), true);
    b.st.starting = false;
    strcpy(b.st.reason, "put BCM4345C5.hcd in /pix68k/bt/");
    m.tick();
    CHECK_EQ(anyLineHas(m, "put BCM4345C5.hcd in /pix68k/bt/"), true);
    m.key(menu_key::ESC);
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "not running"), 0);
}

} // namespace

void runAll() {
    testNoItem();
    testOff();
    testFindAndRemove();
    testStartingAndFailed();
}

int main() {
    runAll();
    g_paged = true;
    runAll();
    return finish();
}
