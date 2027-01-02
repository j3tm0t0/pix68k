// 何台かの USB キーボードを合わせる処理 (src/platform/key_merge.h) と、Ctrl + Alt + Delete (Raspberry Pi の再起動。
// src/platform/reboot_keys.h) のテスト。ベアメタル版の CKernel::KeyReport() / DispatchKeys() / SendKeyReport() と
// 同じ順 (KeyRemap → KeyMerger → RebootKeyFilter → MenuKeyFilter::filterBits() → KeyTracker::reportBits()) で通し、
// X68000 に届くキー (x68k::Keyboard::fromHid() の値) で確かめる
#include "platform/key_merge.h"
#include "platform/key_remap.h"
#include "platform/key_tracker.h"
#include "platform/menu.h"
#include "platform/reboot_keys.h"
#include "test_check.h"

#include <string.h>
#include <initializer_list>
#include "x68k/keyboard.h"

namespace {

using platform::KeyLayout;

// X68000 のキー (fromHid() の値) ごとに押しているか。capacity を超えたら送れない (キューが満杯)
struct X68kSink {
    int capacity = 1000;
    int count = 0;
    int down[128] = {};
    bool operator()(uint8_t usage, bool d) {
        if (count >= capacity) return false;
        count++;
        const uint8_t c = x68k::Keyboard::fromHid(usage);
        if (c != 0 && c < 128) down[c] += d ? 1 : -1;
        return true;
    }
    int held() const {
        int n = 0;
        for (int v : down) n += v != 0;
        return n;
    }
};

// ベアメタル版のキーの扱いを真似たもの
struct Pipeline {
    static constexpr int N = 4;
    static constexpr int USB = 3; // 残りの枠は POST /key や VNC の代わり
    platform::KeyRemap remap[N];
    platform::KeyMerger<N> merge;
    platform::RebootKeyFilter reboot;
    platform::MenuKeyFilter menu;
    platform::KeyTracker keys;
    X68kSink sink;
    bool cursorNumpad = false; // cursor_numpad=
    bool menuOpen = false;
    bool mixerOpen = false; // X68000 を止めないミキサー (キーは設定メニューと同じく X68000 に送らない)
    int mixerOpens = 0;
    int reboots = 0;
    int menuOpens = 0;
    uint8_t menuEvents[16] = {};
    int nMenuEvents = 0;
    uint8_t lastMods = 0; // CKernel::m_LastMods (メニューに渡す前の修飾キー)

    void report(int slot, uint8_t mods, const uint8_t k[6]) {
        uint8_t m, out[6];
        remap[slot].apply(mods, k, m, out);
        if (!merge.set(slot, m, out)) return;
        dispatch();
    }
    void report(int slot, uint8_t mods, uint8_t k0 = 0, uint8_t k1 = 0, uint8_t k2 = 0, uint8_t k3 = 0) {
        const uint8_t k[6] = {k0, k1, k2, k3, 0, 0};
        report(slot, mods, k);
    }
    void remove(int slot) {
        remap[slot].reset();
        merge.clear(slot);
        dispatch();
    }
    void dispatch() {
        uint8_t mods, down[32];
        merge.merged(mods, down);
        if (reboot.filter(mods, down)) reboots++;
        lastMods = mods;
        uint8_t outMods = 0, outDown[32], ev[6];
        int n = 0;
        switch (menu.filterBits(mods, down, menuOpen || mixerOpen, outMods, outDown, ev, n)) {
        case platform::MenuKeyFilter::SWITCH_SCREEN: // TS-6BGA と画面を共有していないとき (CKernel::SendKeyReport())
        case platform::MenuKeyFilter::OPEN:
            keys.releaseAll(sink);
            menuOpen = true;
            menuOpens++;
            return;
        case platform::MenuKeyFilter::MENU:
            for (int i = 0; i < n && nMenuEvents < 16; i++) menuEvents[nMenuEvents++] = ev[i];
            return;
        case platform::MenuKeyFilter::OPEN_MIXER:
            keys.releaseAll(sink);
            mixerOpen = true;
            mixerOpens++;
            return;
        case platform::MenuKeyFilter::PASS:
            break;
        }
        if (cursorNumpad) platform::cursorKeysToNumpad(outDown, merge, USB);
        keys.reportBits(outMods, outDown, sink);
    }
    // メニューを閉じる (CKernel::CloseMenu() と同じく、いま押しているキーは一度離すまで送らない)
    void closeMenu() {
        menu.closed(lastMods);
        menuOpen = mixerOpen = false;
    }
    int x(uint8_t usage) const { return sink.down[x68k::Keyboard::fromHid(usage)]; }
};

constexpr uint8_t LCTRL = 0x01, LALT = 0x04, LGUI = 0x08, RCTRL = 0x10, RALT = 0x40, LSHIFT = 0x02;
constexpr uint8_t DEL = 0x4c, F11 = 0x44, A = 0x04, B = 0x05;

void testMergeSameKey() {
    printf("same key on two keyboards\n");
    Pipeline p;
    p.report(0, 0, A);
    p.report(1, 0, A);
    CHECK_EQ(p.x(A), 1);
    // 片方を離しても押したまま
    p.report(0, 0);
    CHECK_EQ(p.x(A), 1);
    p.report(1, 0);
    CHECK_EQ(p.x(A), 0);
    // SHIFT も同じ
    p.report(0, LSHIFT);
    p.report(1, LSHIFT, B);
    p.report(0, 0);
    CHECK_EQ(p.x(0xe1), 1);
    CHECK_EQ(p.x(B), 1);
    p.report(1, 0);
    CHECK_EQ(p.sink.held(), 0);
}

void testRemove() {
    printf("remove one keyboard\n");
    Pipeline p;
    p.report(0, LSHIFT, A);
    p.report(1, 0, A, B);
    p.remove(1);
    // キーボード 1 の A と SHIFT は残り、B だけ離す
    CHECK_EQ(p.x(A), 1);
    CHECK_EQ(p.x(B), 0);
    CHECK_EQ(p.x(0xe1), 1);
    p.remove(0);
    CHECK_EQ(p.sink.held(), 0);
}

void testMoreThanSix() {
    printf("more than 6 keys over two keyboards\n");
    Pipeline p;
    p.report(0, 0, 0x04, 0x05, 0x06, 0x07);
    p.report(1, 0, 0x08, 0x09, 0x0a, 0x0b);
    CHECK_EQ(p.sink.held(), 8);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 4);
    p.report(1, 0);
    CHECK_EQ(p.sink.held(), 0);
}

void testRollOver() {
    printf("ErrorRollOver keeps the keyboard's previous keys\n");
    Pipeline p;
    p.report(0, 0, A);
    p.report(1, 0, B);
    const uint8_t ro[6] = {1, 1, 1, 1, 1, 1};
    p.report(0, LSHIFT, ro);
    CHECK_EQ(p.x(A), 1);
    CHECK_EQ(p.x(B), 1);
    CHECK_EQ(p.x(0xe1), 0);
    p.report(0, 0);
    CHECK_EQ(p.x(A), 0);
    CHECK_EQ(p.x(B), 1);
}

void testQueueFull() {
    printf("queue full, then resync\n");
    Pipeline p;
    p.report(0, 0, A);
    p.report(1, 0, B);
    p.sink.capacity = p.sink.count; // 送れない
    p.remove(0);
    p.remove(1);
    CHECK_EQ(p.keys.pending(), 1);
    p.sink.capacity = 1000;
    p.keys.resync(p.sink);
    CHECK_EQ(p.keys.pending(), 0);
    CHECK_EQ(p.sink.held(), 0);
}

void testRebootCombo() {
    printf("Ctrl+Alt+Delete\n");
    {
        Pipeline p;
        p.report(0, LCTRL);
        p.report(0, LCTRL | LALT);
        CHECK_EQ(p.x(0xe0), 1); // CTRL
        CHECK_EQ(p.x(0xe2), 1); // XF1
        p.report(0, LCTRL | LALT, DEL);
        CHECK_EQ(p.reboots, 1);
        // Delete は送らず、Ctrl と Alt は離したことにする
        CHECK_EQ(p.x(DEL), 0);
        CHECK_EQ(p.sink.held(), 0);
        // 押したままのあいだは送らない。もう一度 Delete を押しても、Ctrl と Alt を離していなければ X68000 には送らない
        p.report(0, LCTRL | LALT);
        p.report(0, LCTRL | LALT, DEL);
        CHECK_EQ(p.reboots, 2); // 再起動を断ったあとにもう一度押した (主ループが書き戻さずに再起動する)
        CHECK_EQ(p.sink.held(), 0);
        // 離せば、また送る
        p.report(0, 0);
        p.report(0, LCTRL, A);
        CHECK_EQ(p.x(0xe0), 1);
        CHECK_EQ(p.x(A), 1);
    }
    {
        // 右 Ctrl + 右 Alt でも、同じレポートで押しても
        Pipeline p;
        p.report(0, RCTRL | RALT, DEL);
        CHECK_EQ(p.reboots, 1);
        CHECK_EQ(p.sink.held(), 0);
    }
    {
        // Delete を先に押したときは再起動しない (Delete は X68000 に送ってある)
        Pipeline p;
        p.report(0, 0, DEL);
        p.report(0, LCTRL | LALT, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
    }
    {
        // Ctrl をキーボード 1、Alt + Delete をキーボード 2 で押しても再起動する
        Pipeline p;
        p.report(0, LCTRL);
        p.report(1, LALT);
        p.report(1, LALT, DEL);
        CHECK_EQ(p.reboots, 1);
        CHECK_EQ(p.sink.held(), 0);
        // キーボード 1 の Ctrl を離さずに、キーボード 2 だけ離して押し直しても、Ctrl は送らない
        p.report(1, 0);
        CHECK_EQ(p.x(0xe0), 0);
    }
}

// Ctrl + F11 + Delete は Pi の再起動にせず、X68000 に CTRL + XF1 + DEL としてそのまま送る
void testCtrlXf1Delete() {
    printf("Ctrl+F11+Delete goes to the X68000 (CTRL+XF1+DEL)\n");
    CHECK_EQ(x68k::Keyboard::fromHid(F11), x68k::Keyboard::fromHid(0xe2)); // F11 も 左 Alt も XF1
    {
        Pipeline p;
        p.report(0, LCTRL);
        p.report(0, LCTRL, F11);
        p.report(0, LCTRL, F11, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(0xe0), 1);
        CHECK_EQ(p.x(F11), 1);
        CHECK_EQ(p.x(DEL), 1);
    }
    {
        // Ctrl + Alt + F11 + Delete も X68000 に送る (Alt と F11 はどちらも XF1)
        Pipeline p;
        p.report(0, LCTRL | LALT, F11);
        p.report(0, LCTRL | LALT, F11, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
        CHECK_EQ(p.x(F11), 2); // XF1 は Alt と F11 の 2 つの usage から押している
    }
    {
        // F11 を別のキーボードで押していても同じ
        Pipeline p;
        p.report(1, 0, F11);
        p.report(0, LCTRL | RALT, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
    }
    {
        // F20 (XF1。Pi 400 のラズベリー + 1) を押していても再起動しない
        Pipeline p;
        p.report(0, LCTRL | LALT, 0x6f, DEL);
        CHECK_EQ(p.reboots, 0);
    }
}

void testX68kReset() {
    printf("Ctrl+GUI+Delete (CTRL+OPT.1+DEL) goes to the X68000\n");
    {
        Pipeline p;
        p.report(0, LCTRL | LGUI, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(0xe3), 1); // OPT.1
        CHECK_EQ(p.x(DEL), 1);
    }
    {
        // GUI を押していれば、Alt があっても X68000 に送る
        Pipeline p;
        p.report(0, LCTRL | LALT | LGUI, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
    }
}

void testPi400() {
    printf("Pi 400\n");
    {
        // Ctrl + Alt + Delete はそのまま再起動
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL | LALT, DEL);
        CHECK_EQ(p.reboots, 1);
    }
    {
        // ラズベリー + Delete は INS (Insert) になるので、Ctrl + Alt + ラズベリー + Delete は X68000 に送る
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL | LALT | LGUI, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(0x49), 1); // INS
        CHECK_EQ(p.x(DEL), 0);
    }
    {
        // ラズベリー + O (OPT.1) を押したまま Ctrl + Delete: X68000 のリセット (CTRL + OPT.1 + DEL)。Delete は INS にならない
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL | LGUI, 0x12);
        p.report(0, LCTRL | LGUI, 0x12, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(0xe0), 1);
        CHECK_EQ(p.x(0xe3), 1);
        CHECK_EQ(p.x(DEL), 1);
        CHECK_EQ(p.x(0x49), 0);
    }
    {
        // O と Delete を同じレポートで押しても同じ (O を先に決める)
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL | LGUI, 0x12, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(0xe3), 1);
        CHECK_EQ(p.x(DEL), 1);
        CHECK_EQ(p.x(0x49), 0);
    }
    {
        // Alt も押していても (Ctrl + Alt + ラズベリー + O + Delete)、OPT.1 を押しているので再起動しない
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL | LALT | LGUI, 0x12);
        p.report(0, LCTRL | LALT | LGUI, 0x12, DEL);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
    }
    {
        // Delete を先に押してからラズベリー + O: Delete はラズベリーを押す前に決まった Delete のまま
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LCTRL, DEL);
        p.report(0, LCTRL | LGUI, DEL, 0x12);
        CHECK_EQ(p.reboots, 0);
        CHECK_EQ(p.x(DEL), 1);
        CHECK_EQ(p.x(0xe3), 1);
    }
    {
        // Pi 400 の本体 (キーボード 1) と、外付けの普通のキーボード (キーボード 2)。置き換えは本体だけ
        Pipeline p;
        p.remap[0].setLayout(KeyLayout::PI400_US);
        p.report(0, LGUI, 0x0e); // ラズベリー + K → かな (F16)
        p.report(1, LGUI, 0x0e); // 外付けの GUI + K は OPT.1 + K
        CHECK_EQ(p.x(0x6b), 1);
        CHECK_EQ(p.x(0xe3), 1);
        CHECK_EQ(p.x(0x0e), 1);
    }
}

void testMenuWithReboot() {
    printf("menu keys and Ctrl+Alt+Delete with the menu open\n");
    Pipeline p;
    p.report(1, 0, 0x47); // Scroll Lock (キーボード 2)
    CHECK_EQ(p.menuOpens, 1);
    p.report(1, 0);
    p.report(0, 0, 0x51); // ↓ (キーボード 1)
    CHECK_EQ(p.nMenuEvents, 1);
    CHECK_EQ(p.menuEvents[0], 0x51);
    // メニューを開いていても再起動する。Delete はメニューに渡さない
    p.report(0, LCTRL | LALT, DEL);
    CHECK_EQ(p.reboots, 1);
    CHECK_EQ(p.nMenuEvents, 1);
}

void testMenuCloseWithKeysHeld() {
    printf("close the menu while keys are held on two keyboards\n");
    Pipeline p;
    p.report(0, LCTRL, A);
    CHECK_EQ(p.x(A), 1);
    p.report(1, 0, 0x47); // キーボード 2 の Scroll Lock でメニューを開く
    CHECK_EQ(p.menuOpens, 1);
    CHECK_EQ(p.sink.held(), 0); // 押していたキーは離したことにする
    p.report(1, 0, 0x28);       // Enter (キーボード 2) を押したまま閉じる
    p.closeMenu();
    // キーボード 1 の CTRL + A と、キーボード 2 の Enter は、離すまで送らない
    p.report(1, 0, 0x28, B);
    CHECK_EQ(p.x(B), 1);
    CHECK_EQ(p.x(A), 0);
    CHECK_EQ(p.x(0x28), 0);
    CHECK_EQ(p.x(0xe0), 0);
    p.report(1, 0);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
    p.report(0, LCTRL, A);
    CHECK_EQ(p.x(A), 1);
    CHECK_EQ(p.x(0xe0), 1);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
}

void testRemoveInMenu() {
    printf("remove a keyboard while the menu is open\n");
    Pipeline p;
    p.report(0, 0, 0x47);
    p.report(0, 0);
    p.report(1, 0, 0x51); // キーボード 2 で ↓ を押したまま
    CHECK_EQ(p.menu.isHeld(0x51), 1);
    p.remove(1);
    CHECK_EQ(p.menu.isHeld(0x51), 0); // 繰り返しが止まる
    p.closeMenu();
    p.report(0, 0, A);
    CHECK_EQ(p.x(A), 1);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
}

void testRebootRefusedThenClose() {
    printf("Ctrl+Alt+Delete refused in the menu, then close\n");
    Pipeline p;
    p.report(0, 0, 0x47);
    p.report(0, 0);
    p.report(0, LCTRL | LALT, DEL); // メニューを開いたまま再起動を頼む (主ループが断ったとする)
    CHECK_EQ(p.reboots, 1);
    CHECK_EQ(p.nMenuEvents, 0);
    p.closeMenu(); // Ctrl と Alt を押したまま閉じる
    p.report(0, LCTRL | LALT, A);
    CHECK_EQ(p.x(A), 1);
    CHECK_EQ(p.x(0xe0), 0);
    CHECK_EQ(p.x(0xe2), 0);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
    // 離したあとは普通に送る
    p.report(0, LCTRL, A);
    CHECK_EQ(p.x(0xe0), 1);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
    // メニューを開かずに断ったときも、離せば X68000 に送る
    p.report(1, RCTRL | RALT, DEL);
    CHECK_EQ(p.reboots, 2);
    p.report(1, 0);
    p.report(1, RCTRL, DEL);
    CHECK_EQ(p.x(0xe4), 1);
    CHECK_EQ(p.x(DEL), 1);
    p.report(1, 0);
    CHECK_EQ(p.sink.held(), 0);
}

// Ctrl + Alt + Delete の受け渡しと、書けずに断ったあとの 2 回目 (CKernel::RebootFromKeyboard() の判定)
void testRebootRequest() {
    printf("reboot request: refusal and the second press\n");
    const uint64_t S = 1000; // 1 秒を 1000 とする
    platform::RebootRequest r(60 * S);
    CHECK_EQ(r.take(), 0);
    r.press();
    CHECK_EQ(r.take(), 1);
    CHECK_EQ(r.take(), 0);
    // 1 回目を処理している間 (書いている最中) に押し直した
    r.press();
    // 1 回目は書けずに断る: 断る前の押し直しは捨てる (2 回目と取り違えない)
    CHECK_EQ(r.refused(10 * S), 0);
    CHECK_EQ(r.take(), 0);
    // 断ったあとに押した 2 回目: もう一度書けなければ、書かずに再起動してよい
    r.press();
    CHECK_EQ(r.take(), 1);
    CHECK_EQ(r.refused(10 * S + 700), 1);
    // 60 秒を過ぎたら、もう一度断る (時刻を覚え直す)
    platform::RebootRequest q(60 * S);
    CHECK_EQ(q.refused(5 * S), 0);
    CHECK_EQ(q.refused(65 * S), 1);  // ちょうど 60 秒は 2 回目として扱う
    CHECK_EQ(q.refused(126 * S), 0); // 61 秒後: 断り直す
    CHECK_EQ(q.refused(127 * S), 1);
}

// MenuKeyFilter::filterBits() を直接確かめる
void testFilterBits() {
    printf("MenuKeyFilter::filterBits\n");
    auto bits = [](uint8_t* d, uint8_t a = 0, uint8_t b = 0) {
        memset(d, 0, 32);
        if (a) d[a >> 3] |= (uint8_t)(1u << (a & 7));
        if (b) d[b >> 3] |= (uint8_t)(1u << (b & 7));
    };
    auto has = [](const uint8_t* d, uint8_t u) { return (d[u >> 3] >> (u & 7)) & 1; };
    uint8_t down[32], out[32], ev[6], outMods = 0;
    int n = 0;
    {
        // メニューのキーを押したまま、メニューを開かなかった (開けなかった) とき: 2 回目からは PASS だが、メニューのキーは送らない
        platform::MenuKeyFilter f;
        bits(down, 0x47, A);
        CHECK_EQ((int)f.filterBits(0, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::OPEN);
        CHECK_EQ((int)f.filterBits(0, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::PASS);
        CHECK_EQ(has(out, 0x47), 0);
        CHECK_EQ(has(out, A), 1);
    }
    {
        // Ctrl + メニューのキーは SWITCH_SCREEN、Ctrl + Shift + メニューのキーはミキサー (#476)
        platform::MenuKeyFilter f;
        bits(down, 0x47);
        CHECK_EQ((int)f.filterBits(LCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::SWITCH_SCREEN);
        bits(down);
        f.filterBits(LCTRL, down, false, outMods, out, ev, n);
        bits(down, 0x65);
        CHECK_EQ((int)f.filterBits(RCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::SWITCH_SCREEN);
        bits(down);
        f.filterBits(0, down, false, outMods, out, ev, n);
        bits(down, 0x76);
        CHECK_EQ((int)f.filterBits(LCTRL | LSHIFT, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::OPEN_MIXER);
    }
    {
        // SWITCH_SCREEN のときも、メニューのキーを除いたレポートを out に入れる (同じレポートで A を離したことを送る)
        platform::MenuKeyFilter f;
        bits(down, A);
        CHECK_EQ((int)f.filterBits(LCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::PASS);
        CHECK_EQ(has(out, A), 1);
        bits(down, 0x47);
        CHECK_EQ((int)f.filterBits(LCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::SWITCH_SCREEN);
        CHECK_EQ(has(out, A), 0);
        CHECK_EQ(has(out, 0x47), 0);
        CHECK_EQ(outMods, LCTRL);
        // 押したままなら、次のレポートは PASS (切り替えは 1 回だけ)
        CHECK_EQ((int)f.filterBits(LCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::PASS);
    }
    {
        // closed() のときに押していたキーと修飾キーは、離すまで送らない。離して押し直せば送る
        platform::MenuKeyFilter f;
        bits(down, A);
        f.filterBits(LSHIFT, down, true, outMods, out, ev, n);
        f.closed(LSHIFT);
        bits(down, A, B);
        CHECK_EQ((int)f.filterBits(LSHIFT | LCTRL, down, false, outMods, out, ev, n), (int)platform::MenuKeyFilter::PASS);
        CHECK_EQ(has(out, A), 0);
        CHECK_EQ(has(out, B), 1);
        CHECK_EQ(outMods, LCTRL);
        bits(down);
        f.filterBits(0, down, false, outMods, out, ev, n);
        bits(down, A);
        f.filterBits(LSHIFT, down, false, outMods, out, ev, n);
        CHECK_EQ(has(out, A), 1);
        CHECK_EQ(outMods, LSHIFT);
    }
    {
        // メニューを開いている間、新しく押したキーだけをメニューに渡す (押したままのキーは渡さない)
        platform::MenuKeyFilter f;
        bits(down, 0x51);
        CHECK_EQ((int)f.filterBits(0, down, true, outMods, out, ev, n), (int)platform::MenuKeyFilter::MENU);
        CHECK_EQ(n, 1);
        CHECK_EQ(ev[0], 0x51);
        bits(down, 0x51, 0x52);
        f.filterBits(0, down, true, outMods, out, ev, n);
        CHECK_EQ(n, 1);
        CHECK_EQ(ev[0], 0x52);
        CHECK_EQ(f.isHeld(0x51), 1);
    }
}

// KeyMerger::set() はキーの欄に来た修飾キーの usage を修飾キーのビットにする。KeyTracker::reportBits() は usage 1..3 を無視する
void testBitsEdges() {
    printf("modifier usages in the key array, usage 1..3 in bits\n");
    platform::KeyMerger<2> m;
    const uint8_t k[6] = {0xe1, A, 0, 0, 0, 0};
    CHECK_EQ(m.set(0, 0, k), 1);
    uint8_t mods, down[32];
    m.merged(mods, down);
    CHECK_EQ(mods, LSHIFT);
    CHECK_EQ((down[0xe1 >> 3] >> (0xe1 & 7)) & 1, 0);
    CHECK_EQ((down[A >> 3] >> (A & 7)) & 1, 1);

    platform::KeyTracker t;
    X68kSink sink;
    int events = 0;
    uint8_t bits[32] = {};
    bits[0] = 0x0e; // usage 1, 2, 3
    t.reportBits(0, bits, [&](uint8_t u, bool d) {
        events++;
        return sink(u, d);
    });
    CHECK_EQ(events, 0);
    CHECK_EQ(t.pending(), 0);
}

} // namespace

// Shift + メニューのキーでミキサーを開く。キーを押したまま開き、押したまま閉じる
void testMixerWithKeysHeld() {
    printf("open and close the mixer while keys are held\n");
    Pipeline p;
    p.report(0, LSHIFT, A);
    CHECK_EQ(p.x(A), 1);
    p.report(1, 0, 0x47); // キーボード 2 の Scroll Lock
    CHECK_EQ(p.mixerOpens, 1);
    CHECK_EQ(p.menuOpens, 0);
    CHECK_EQ(p.sink.held(), 0); // 押していたキーと Shift は離したことにする
    CHECK_EQ(p.nMenuEvents, 0);
    p.report(1, 0, 0x50); // ←
    CHECK_EQ(p.nMenuEvents, 1);
    CHECK_EQ(p.menuEvents[0], 0x50);
    p.report(0, LSHIFT, A, B); // 開いている間に押した B もミキサーへ
    CHECK_EQ(p.sink.held(), 0);
    p.closeMenu();
    p.report(1, 0);
    CHECK_EQ(p.sink.held(), 0); // SHIFT、A、B は押したまま
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
    p.report(0, LSHIFT, A);
    CHECK_EQ(p.x(A), 1);
    CHECK_EQ(p.x(0xe1), 1);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
}

// Pi 400 は Shift + ラズベリー + M
void testMixerPi400() {
    printf("Pi 400: Shift + raspberry + M opens the mixer\n");
    Pipeline p;
    p.remap[0].setLayout(platform::KeyLayout::PI400_JP);
    p.report(0, LSHIFT | 0x08, 0x10);
    CHECK_EQ(p.mixerOpens, 1);
    CHECK_EQ(p.menuOpens, 0);
    CHECK_EQ(p.sink.held(), 0);
}

// 普通の USB キーボードでも、左 Windows + M で設定メニュー、Shift + 左 Windows + M でミキサー、
// Ctrl + 左 Windows + M で画面の切り替えになる (#511)
void testWinMStandard() {
    printf("standard keyboard: left Win + M opens the menu\n");
    {
        Pipeline p;
        p.report(0, LGUI);
        CHECK_EQ(p.x(0xe3), 1); // 左 Windows 単体は OPT.1
        p.report(0, LGUI, 0x10);
        CHECK_EQ(p.menuOpens, 1);
        CHECK_EQ(p.mixerOpens, 0);
        CHECK_EQ(p.sink.held(), 0); // OPT.1 も離したことにする
        p.report(0, LGUI);
        p.report(0, 0);
        // 開いている間の左 Windows + M は Menu としてメニューに渡す (閉じる)
        p.report(0, LGUI, 0x10);
        CHECK_EQ(p.nMenuEvents, 1);
        CHECK_EQ(p.menuEvents[0], 0x76);
        p.closeMenu();
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
        // 閉じたあとの M は M
        p.report(0, 0, 0x10);
        CHECK_EQ(p.x(0x10), 1);
        p.report(0, 0);
    }
    {
        Pipeline p;
        p.report(0, LSHIFT | LGUI, 0x10);
        CHECK_EQ(p.mixerOpens, 1);
        CHECK_EQ(p.menuOpens, 0);
        CHECK_EQ(p.sink.held(), 0);
        p.report(0, 0);
        // 開いている間の左 Windows + M はミキサーに渡す (Menu で閉じる)
        p.report(0, LGUI, 0x10);
        CHECK_EQ(p.nMenuEvents, 1);
        CHECK_EQ(p.menuEvents[0], 0x76);
    }
    {
        // 閉じたあと、左 Windows を先に離して M を押したままでも、M も OPT.1 も X68000 に送らない
        Pipeline p;
        p.report(0, LGUI, 0x10);
        CHECK_EQ(p.menuOpens, 1);
        p.report(0, 0);
        p.report(0, LGUI, 0x10); // 閉じる
        p.closeMenu();
        p.report(0, LGUI, 0x10);
        CHECK_EQ(p.sink.held(), 0);
        p.report(0, 0, 0x10);
        CHECK_EQ(p.sink.held(), 0);
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
        p.report(0, LGUI);
        CHECK_EQ(p.x(0xe3), 1); // 離して押し直した左 Windows は OPT.1
        p.report(0, 0);
    }
    {
        // キーボードをまたいだ左 Windows + M は置き換えない (OPT.1 + M)
        Pipeline p;
        p.report(0, LGUI);
        p.report(1, 0, 0x10);
        CHECK_EQ(p.menuOpens, 0);
        CHECK_EQ(p.x(0xe3), 1);
        CHECK_EQ(p.x(0x10), 1);
    }
    {
        // Ctrl + 左 Windows + M: TS-6BGA と画面を共有していないので、メニューを開く (Pipeline は SWITCH_SCREEN を OPEN と同じに扱う)
        Pipeline p;
        p.report(0, LCTRL | LGUI, 0x10);
        CHECK_EQ(p.menuOpens, 1);
    }
    {
        // SWITCH_SCREEN では、左 Windows を先に離しても M は X68000 に届かない
        platform::KeyRemap r;
        platform::MenuKeyFilter f;
        uint8_t m, out[6], down[32] = {}, outMods = 0, outDown[32], ev[6];
        int n = 0;
        const uint8_t k[6] = {0x10, 0, 0, 0, 0, 0};
        auto toBits = [&](const uint8_t keys[6]) {
            memset(down, 0, sizeof down);
            for (int i = 0; i < 6; i++)
                if (keys[i]) down[keys[i] >> 3] |= (uint8_t)(1u << (keys[i] & 7));
        };
        r.apply(LCTRL | LGUI, k, m, out);
        toBits(out);
        CHECK_EQ((int)f.filterBits(m, down, false, outMods, outDown, ev, n), (int)platform::MenuKeyFilter::SWITCH_SCREEN);
        CHECK_EQ((outDown[0x10 >> 3] >> (0x10 & 7)) & 1, 0);
        r.apply(LCTRL, k, m, out);
        toBits(out);
        CHECK_EQ((int)f.filterBits(m, down, false, outMods, outDown, ev, n), (int)platform::MenuKeyFilter::PASS);
        CHECK_EQ(outMods, LCTRL);
        CHECK_EQ((outDown[0x10 >> 3] >> (0x10 & 7)) & 1, 0);
    }
    {
        // 左 Windows + ほかのキーは前と同じ (OPT.1 + K)
        Pipeline p;
        p.report(0, LGUI, 0x0e);
        CHECK_EQ(p.x(0xe3), 1);
        CHECK_EQ(p.x(0x0e), 1);
        CHECK_EQ(p.menuOpens, 0);
    }
}

constexpr uint8_t UP = 0x52, DOWN = 0x51, LEFT = 0x50, RIGHT = 0x4f, ROLL_DOWN = 0x4b;
constexpr uint8_t KP8 = 0x60, KP2 = 0x5a, KP4 = 0x5c, KP6 = 0x5e, SCROLL_LOCK = 0x47;

// cursor_numpad=on: カーソルキーがテンキーの 8 / 2 / 4 / 6 として届く (#676)
void testCursorNumpad() {
    printf("cursor_numpad\n");
    // X68000 のキーコード (キーボードのスキャンコード: テンキーの 8 = $44、2 = $4C、4 = $47、6 = $49)
    CHECK_EQ(x68k::Keyboard::fromHid(KP8), 0x44);
    CHECK_EQ(x68k::Keyboard::fromHid(KP2), 0x4c);
    CHECK_EQ(x68k::Keyboard::fromHid(KP4), 0x47);
    CHECK_EQ(x68k::Keyboard::fromHid(KP6), 0x49);
    static const uint8_t kPairs[4][2] = {{UP, KP8}, {DOWN, KP2}, {LEFT, KP4}, {RIGHT, KP6}};
    for (bool on : {false, true})
        for (const auto& k : kPairs) {
            Pipeline p;
            p.cursorNumpad = on;
            p.report(0, 0, k[0]);
            CHECK_EQ(p.x(k[0]), on ? 0 : 1);
            CHECK_EQ(p.x(k[1]), on ? 1 : 0);
            CHECK_EQ(p.sink.held(), 1);
            p.report(0, 0);
            CHECK_EQ(p.sink.held(), 0);
        }
    { // 斜め。片方ずつ離す。修飾キーとほかのキーは変えない
        Pipeline p;
        p.cursorNumpad = true;
        p.report(0, LSHIFT, UP, RIGHT, A);
        CHECK_EQ(p.x(KP8), 1);
        CHECK_EQ(p.x(KP6), 1);
        CHECK_EQ(p.x(A), 1);
        CHECK_EQ(p.x(0xe1), 1);
        CHECK_EQ(p.sink.held(), 4);
        p.report(0, 0, RIGHT);
        CHECK_EQ(p.x(KP6), 1);
        CHECK_EQ(p.sink.held(), 1);
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
    }
    { // 本物のテンキーと両方押したら、両方を離すまで押したまま。同じキーボードでも別のキーボードでも
        for (int slot : {0, 1})
            for (bool cursorFirst : {false, true}) {
                Pipeline p;
                p.cursorNumpad = true;
                if (slot == 0) {
                    p.report(0, 0, KP8, UP);
                    p.report(0, 0, cursorFirst ? KP8 : UP);
                } else {
                    p.report(0, 0, KP8);
                    p.report(1, 0, UP);
                    p.report(cursorFirst ? 1 : 0, 0);
                }
                CHECK_EQ(p.x(KP8), 1);
                CHECK_EQ(p.sink.held(), 1);
                p.report(0, 0);
                p.report(1, 0);
                CHECK_EQ(p.sink.held(), 0);
            }
    }
    { // 抜いたら離れる
        Pipeline p;
        p.cursorNumpad = true;
        p.report(0, 0, UP, LEFT);
        p.remove(0);
        CHECK_EQ(p.sink.held(), 0);
    }
    { // POST /key と VNC のカーソルキーは置き換えない。USB と同時に押しても混ざらない
        Pipeline p;
        p.cursorNumpad = true;
        p.report(Pipeline::USB, 0, UP);
        CHECK_EQ(p.x(UP), 1);
        CHECK_EQ(p.x(KP8), 0);
        p.report(0, 0, UP);
        CHECK_EQ(p.x(UP), 1);
        CHECK_EQ(p.x(KP8), 1);
        p.report(Pipeline::USB, 0);
        CHECK_EQ(p.x(UP), 0);
        CHECK_EQ(p.x(KP8), 1);
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
    }
    { // 押したまま設定が変わっても、前のキーは離れる
        Pipeline p;
        p.report(0, 0, UP);
        p.cursorNumpad = true;
        p.report(0, 0, UP, A);
        CHECK_EQ(p.x(UP), 0);
        CHECK_EQ(p.x(KP8), 1);
        p.cursorNumpad = false;
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
    }
    { // キューが満杯でも、離したことは後で届く
        Pipeline p;
        p.cursorNumpad = true;
        p.report(0, 0, UP);
        p.sink.capacity = p.sink.count;
        p.report(0, 0);
        CHECK_EQ(p.x(KP8), 1);
        p.sink.capacity = 1000;
        p.keys.resync(p.sink);
        CHECK_EQ(p.sink.held(), 0);
    }
}

// メニューとミキサーには、cursor_numpad=on でもカーソルキーのまま届く。開くときに離し、閉じたあとは一度離すまで送らない
void testCursorNumpadMenu() {
    printf("cursor_numpad and the menu\n");
    for (bool mixer : {false, true}) {
        const uint8_t mod = mixer ? LSHIFT : 0;
        Pipeline p;
        p.cursorNumpad = true;
        p.report(0, 0, UP);
        CHECK_EQ(p.x(KP8), 1);
        p.report(0, mod, UP, SCROLL_LOCK);
        CHECK_EQ(p.menuOpens + p.mixerOpens, 1);
        CHECK_EQ(p.sink.held(), 0);
        p.report(0, 0, UP);
        CHECK_EQ(p.nMenuEvents, 0); // 押したままの ↑ はメニューの操作にならない
        p.report(0, 0);
        p.report(0, 0, DOWN);
        CHECK_EQ(p.nMenuEvents, 1);
        CHECK_EQ(p.menuEvents[0], DOWN);
        CHECK_EQ(p.sink.held(), 0);
        // ↓ を押したまま閉じる。設定を切り替えて閉じても同じ
        for (bool on : {true, false}) {
            p.cursorNumpad = on;
            p.closeMenu();
            p.report(0, 0, DOWN, A);
            CHECK_EQ(p.x(A), 1);
            CHECK_EQ(p.sink.held(), 1);
            p.report(0, 0, DOWN);
            CHECK_EQ(p.sink.held(), 0);
        }
        p.cursorNumpad = true;
        p.report(0, 0);
        p.report(0, 0, DOWN);
        CHECK_EQ(p.x(KP2), 1);
        p.report(0, 0);
        CHECK_EQ(p.sink.held(), 0);
    }
}

// cursor_numpad= で変わるのは X68000 に送るキーだけ: 同じ操作を on と off の両方に流し、pix68k が受け取るもの (メニューに渡るキー、
// メニューとミキサーを開くキー、Ctrl + Alt + Delete) が同じで、X68000 に送るものは ↑↓←→ とテンキーの 8 / 2 / 4 / 6 しか違わないこと
void testCursorNumpadOnlyX68k() {
    printf("cursor_numpad changes only what the X68000 gets\n");
    static const uint8_t kKeys[] = {UP, DOWN, LEFT, RIGHT, KP8, KP2, KP4, KP6, A, B, DEL, 0x10, 0x28, 0x29, SCROLL_LOCK, F11};
    static const uint8_t kMods[] = {0, 0, 0, LSHIFT, LCTRL, LALT, (uint8_t)(LCTRL | LALT), LGUI};
    uint32_t rng = 12345;
    auto next = [&rng](uint32_t n) {
        rng = rng * 1103515245u + 12345u;
        return (rng >> 16) % n;
    };
    int opens = 0, mixers = 0, reboots = 0, arrowsInMenu = 0, converted = 0;
    for (int run = 0; run < 400; run++) {
        Pipeline off, on;
        on.cursorNumpad = true;
        if (run & 1) {
            off.remap[0].setLayout(KeyLayout::PI400_US);
            on.remap[0].setLayout(KeyLayout::PI400_US);
        }
        for (int i = 0; i < 60; i++) {
            const int slot = (int)next(Pipeline::N);
            const uint8_t mods = kMods[next(sizeof kMods)];
            uint8_t k[6] = {};
            const int n = (int)next(4);
            for (int j = 0; j < n; j++) k[j] = kKeys[next(sizeof kKeys)];
            off.nMenuEvents = on.nMenuEvents = 0;
            off.report(slot, mods, k);
            on.report(slot, mods, k);
            if (off.menuOpen || off.mixerOpen) {
                if (next(6) == 0) {
                    off.closeMenu();
                    on.closeMenu();
                }
            }
            bool same = off.nMenuEvents == on.nMenuEvents && memcmp(off.menuEvents, on.menuEvents, (size_t)off.nMenuEvents) == 0;
            same = same && off.menuOpens == on.menuOpens && off.mixerOpens == on.mixerOpens && off.reboots == on.reboots &&
                   off.menuOpen == on.menuOpen && off.mixerOpen == on.mixerOpen;
            CHECK_EQ(same, 1);
            for (int j = 0; j < off.nMenuEvents; j++) arrowsInMenu += off.menuEvents[j] >= RIGHT && off.menuEvents[j] <= UP;
            for (int c = 0; c < 128; c++) {
                bool pair = false;
                for (const platform::KeyLayerEntry& e : platform::kCursorNumpad)
                    pair = pair || c == x68k::Keyboard::fromHid(e.from) || c == x68k::Keyboard::fromHid(e.to);
                if (!pair) CHECK_EQ(off.sink.down[c], on.sink.down[c]);
            }
            for (const platform::KeyLayerEntry& e : platform::kCursorNumpad) {
                CHECK_EQ(off.x(e.from) || off.x(e.to), on.x(e.from) || on.x(e.to));
                converted += off.x(e.from) && !on.x(e.from);
            }
        }
        opens += off.menuOpens;
        mixers += off.mixerOpens;
        reboots += off.reboots;
    }
    // 見たい場面が、どれも起きている
    CHECK_EQ(opens > 0 && mixers > 0 && reboots > 0 && arrowsInMenu > 0 && converted > 0, 1);
}

// Pi 400 のラズベリー + ↑ は ROLL DOWN のまま (キーボードの種類の置き換えが先)
void testCursorNumpadPi400() {
    printf("cursor_numpad and the Pi 400 layer\n");
    Pipeline p;
    p.remap[0].setLayout(KeyLayout::PI400_US);
    p.cursorNumpad = true;
    p.report(0, LGUI, UP);
    CHECK_EQ(p.x(ROLL_DOWN), 1);
    CHECK_EQ(p.sink.held(), 1);
    p.report(0, 0);
    p.report(0, 0, UP);
    CHECK_EQ(p.x(KP8), 1);
    CHECK_EQ(p.sink.held(), 1);
    p.report(0, 0);
    CHECK_EQ(p.sink.held(), 0);
}

// ホスト版 (キーが 1 つずつ来る) の置き換え。HostInput と同じく、0 が返ったら送らない
void testCursorNumpadKeys() {
    printf("CursorNumpadKeys\n");
    platform::CursorNumpadKeys c;
    bool on = false;
    // off: すべてそのまま
    for (int u = 1; u < 256; u++) {
        CHECK_EQ(c.event((uint8_t)u, true, on), u);
        CHECK_EQ(c.event((uint8_t)u, false, on), u);
    }
    on = true;
    static const uint8_t kPairs[4][2] = {{UP, KP8}, {DOWN, KP2}, {LEFT, KP4}, {RIGHT, KP6}};
    for (const auto& k : kPairs) {
        CHECK_EQ(c.event(k[0], true, on), k[1]);
        CHECK_EQ(c.event(k[0], false, on), k[1]);
        // 本物のテンキーと両方: 送るのは、最初に押したときと、最後に離したときだけ
        for (int first : {0, 1})
            for (int release : {0, 1}) {
                CHECK_EQ(c.event(k[first], true, on), k[1]);
                CHECK_EQ(c.event(k[1 - first], true, on), 0);
                CHECK_EQ(c.event(k[release], false, on), 0);
                CHECK_EQ(c.event(k[1 - release], false, on), k[1]);
            }
    }
    // 斜め
    CHECK_EQ(c.event(UP, true, on), KP8);
    CHECK_EQ(c.event(LEFT, true, on), KP4);
    CHECK_EQ(c.event(UP, false, on), KP8);
    CHECK_EQ(c.event(LEFT, false, on), KP4);
    CHECK_EQ(c.event(A, true, on), A);
    // 押したまま切り替えても、押したときのキーを離す。次に押すキーからは、切り替えたあとの値になる
    CHECK_EQ(c.event(UP, true, on), KP8);
    on = false;
    CHECK_EQ(c.event(UP, false, on), KP8);
    CHECK_EQ(c.event(UP, true, on), UP);
    on = true;
    CHECK_EQ(c.event(UP, false, on), UP);
}

int main() {
    {
        platform::KeyMerger<2> m; // その枠で押しているキーがあるか (修飾キーも)
        const uint8_t a[6] = {0, 0, 4}, none[6] = {};
        CHECK_EQ(m.any(0), false);
        m.set(0, 0, a);
        CHECK_EQ(m.any(0), true);
        CHECK_EQ(m.any(1), false);
        m.set(0, 2, none);
        CHECK_EQ(m.any(0), true);
        m.set(0, 0, none);
        CHECK_EQ(m.any(0), false);
        CHECK_EQ(m.any(-1) || m.any(2), false);
    }
    testCursorNumpad();
    testCursorNumpadMenu();
    testCursorNumpadOnlyX68k();
    testCursorNumpadPi400();
    testCursorNumpadKeys();
    testWinMStandard();
    testMixerWithKeysHeld();
    testMixerPi400();
    testMergeSameKey();
    testRemove();
    testMoreThanSix();
    testRollOver();
    testQueueFull();
    testRebootCombo();
    testCtrlXf1Delete();
    testX68kReset();
    testPi400();
    testMenuWithReboot();
    testMenuCloseWithKeysHeld();
    testRemoveInMenu();
    testRebootRefusedThenClose();
    testRebootRequest();
    testFilterBits();
    testBitsEdges();
    return finish();
}
