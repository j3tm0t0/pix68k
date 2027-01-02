// src/platform/menu.h のテスト: メニューの操作 (項目の移動、値の変更、ディスクの入れ替え、保存、再起動)、
// 開いている間と閉じたあとのキーの扱い (MenuKeyFilter)、小さな画面に描いても枠の外に書かないこと
#include "platform/menu.h"
#include "platform/menu_glyphs.h"
#include "platform/menu_paint.h"
#include "platform/menu_restart.h"
#include "platform/settings_file.h"
#include "platform/sound_info.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <algorithm>
#include <vector>
#include "x68k/keyboard.h"

namespace {

using namespace platform;
namespace mk = platform::menu_key;

class FakeHost : public MenuHost {
public:
    char disk[2][96] = {"HUMAN302.XDF", ""};
    int inserts = 0, resets = 0, saves = 0, loads = 0, settingsSaves = 0, restarts = 0;
    int lastSlot = -1;
    Settings saved;
    bool cpu020 = true;
    // 書き戻せないことにする (機械の側と同じく、続けてもう一度選んだら書き戻さずに進める)
    bool cannotWrite = false;
    MenuDiscardConfirm discard;
    int discarded = 0;
    void beginAction(int action) override { discard.begin(action); }
    bool listFiles(MenuFileKind kind, const char*, MenuFileList& list) override {
        static const char* const names[] = {"b.xdf", "A.XDF", "game.d88", "hd.hdf", "readme.txt", "C.DIM", "game.iso", "big.hds",
                                            "music.cue", "music.bin"};
        for (const char* n : names)
            if (MenuFileList::matches(n, kind)) list.add(n);
        return true;
    }
    bool insertDisk(int drive, const char* name, MenuText& msg) override {
        if (!name[0] && cannotWrite) {
            if (!discard.confirmed()) {
                msg.add("cannot write back");
                discard.arm(MENU_ACTION_EJECT + drive);
                return false;
            }
            discarded++;
        }
        if (strcmp(name, "game.d88") == 0) {
            msg.add("cannot read game.d88");
            return false;
        }
        copyString(disk[drive], sizeof disk[drive], name);
        inserts++;
        return true;
    }
    const char* diskName(int drive) override { return disk[drive]; }
    bool ejected[2] = {}; // X68000 のソフトが排出した
    bool diskEjected(int drive) override { return ejected[drive]; }
    // CD-ROM 装置: cdResult が 0 ならつないでいない、1 なら入れ替える、-1 なら読めない
    int cdResult = 0, cdChanges = 0;
    bool cdLocked = false; // X68000 が取り出しを禁止していた
    char cd[96] = "";
    int changeCd(const char* name, MenuText& msg) override {
        if (cdResult > 0 && !cdLocked) {
            copyString(cd, sizeof cd, name);
            cdChanges++;
        } else if (cdResult == -2) {
            cd[0] = 0; // 前の媒体を外したあとで失敗した
            menuCdEmptyText(msg, name);
        } else if (cdResult > 0 && cdLocked) {
            copyString(cd, sizeof cd, name);
            cdChanges++;
            menuCdChangedText(msg, name[0] != 0, true);
        } else if (cdResult < 0) {
            msg.add("cannot load ").add(name);
        }
        return cdResult;
    }
    void resetMachine() override { resets++; }
    bool saveState(int slot, MenuText&) override {
        saves++;
        lastSlot = slot;
        return true;
    }
    bool loadState(int slot, MenuText& msg) override {
        loads++;
        lastSlot = slot;
        if (loadsOk) return true;
        msg.add("version mismatch");
        return false;
    }
    bool loadsOk = false;
    int swaps = 0, looks = 0;
    unsigned slotFiles[10] = {}; // 0 なら分からない
    unsigned stateFiles(int slot) override { return looks++, slotFiles[slot]; }
    bool swapState(int slot, MenuText& msg) override {
        swaps++;
        lastSlot = slot;
        if (slotFiles[slot] & STATE_BACKUP) return true;
        msg.add("no backup");
        return false;
    }
    bool saveSettings(const Settings& s, MenuText& msg) override {
        if (cannotSave) {
            msg.add("cannot write pix68k.cfg");
            return false;
        }
        saved = s;
        settingsSaves++;
        if (saveWarns) msg.add("settings saved; disks not written");
        else if (saveSaysSaved) msg.add("settings saved");
        return true;
    }
    bool cannotSave = false;
    bool saveWarns = false; // 保存はできたが、ディスクを書き戻せなかった
    bool saveSaysSaved = false; // ホスト版と同じ (保存できたら「settings saved」と返す)
    bool savesOnRestart = false; // ベアメタル版と同じ (Restart が設定を保存する)
    bool restartSaves() const override { return savesOnRestart; }
    bool restart(const Settings& s, MenuText& msg) override {
        if (cannotWrite) {
            if (!discard.confirmed()) {
                msg.add("cannot write back");
                discard.arm(MENU_ACTION_RESTART);
                return false;
            }
            discarded++;
        }
        saved = s;
        restarts++;
        return true;
    }
    bool has020() const override { return cpu020; }
    bool updateCheck = false;
    const char* updateText = nullptr;
    bool hasUpdateCheck() const override { return updateCheck; }
    const char* updateInfo() const override { return updateText; }
    const char* newVersion = nullptr;
    int updatesStarted = 0;
    bool updateStarts = true;
    const char* updateVersion() const override { return newVersion; }
    const char* updateNote() const override { return "the new version is tried once"; }
    bool startUpdate(MenuText& msg) override {
        updatesStarted++;
        msg.add(updateStarts ? "updating..." : "cannot write back; Update again to discard");
        return updateStarts;
    }
    const char* prevVersion = nullptr;
    int rollBacks = 0;
    bool rollBackOk = true, rollBackGone = true;
    const char* rollbackVersion() const override { return prevVersion; }
    bool rollBack(MenuText& msg) override {
        rollBacks++;
        msg.add(rollBackOk ? "rolled back" : "has changed");
        if (!rollBackOk && rollBackGone) prevVersion = nullptr;
        return rollBackOk;
    }
    // 実物のフロッピーディスクドライブ (USB-FDD) から読んだディスクが入っているドライブ
    int writeUnit = -1, prepares = 0, writesRun = 0, writeCancels = 0;
    bool prepareOk = true, writePartial = false, accepted = false;
    char writeName[64] = {};
    int floppyWriteUnit() const override { return writeUnit; }
    bool prepareFloppyWrite(const char* name, FloppyWriteInfo& info, MenuText& msg) override {
        prepares++;
        copyString(writeName, sizeof writeName, name);
        copyString(info.line[0], sizeof info.line[0], "Backup: FD-00000000.XDF");
        info.count = 1;
        if (writePartial) {
            info.partial = true;
            copyString(info.bad[0], sizeof info.bad[0], "C10H0");
            info.badCount = 1;
        }
        if (!prepareOk) msg.add("write protected");
        return prepareOk;
    }
    bool runFloppyWrite(bool acceptPartial, MenuText& msg) override {
        accepted = acceptPartial;
        writesRun++;
        msg.add("written and verified");
        return true;
    }
    void cancelFloppyWrite() override { writeCancels++; }
    bool realFloppy[2] = {false, false};
    int imageSaves = 0, lastImageDrive = -1;
    const char* imageMsg = "saved as FD-602F7858.XDF";
    bool imageOk = true;
    bool hasRealFloppy(int drive) const override { return realFloppy[drive]; }
    bool saveFloppyImage(int drive, MenuText& msg) override {
        imageSaves++;
        lastImageDrive = drive;
        if (imageMsg) msg.add(imageMsg);
        return imageOk;
    }
};

// label の項目までカーソルを動かす
bool moveTo(Menu& m, const char* label) {
    for (int i = 0; i < 32; i++) {
        if (strcmp(m.currentLabel(), label) == 0) return true;
        m.key(mk::DOWN);
    }
    printf("  no item %s\n", label);
    failures++;
    return false;
}

// 実物のディスクへの書き込み (experimental)。はじめは No で、Yes を選んで Enter を押したときだけ書く
void testFloppyWrite() {
    printf("floppy write\n");
    FakeHost host;
    Menu m(host);
    m.open(Settings(), Settings());
    for (int i = 0; i < 40; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "Write XDF") != 0, true); // 許していなければ出ない
        m.key(mk::DOWN);
    }
    host.writeUnit = 2;
    m.open(Settings(), Settings());
    CHECK_EQ(moveTo(m, "Write XDF"), true);
    auto choose = [&] {
        m.key(mk::ENTER);
        m.key(mk::DOWN);
        m.key(mk::ENTER);
    };
    m.key(mk::ENTER);
    m.key(mk::ENTER); // [Cancel]
    CHECK_EQ(host.prepares, 0);
    choose();
    CHECK_EQ(host.prepares, 1);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::ENTER); // No
    CHECK_EQ(host.writesRun, 0);
    CHECK_EQ(host.writeCancels, 1);
    choose();
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0); // 上と左は No
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Yes"), 0);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::DOWN);
    m.key(mk::ESC);
    CHECK_EQ(host.writesRun, 0);
    CHECK_EQ(host.writeCancels, 2);
    choose();
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0); // 毎回 No から
    m.close();
    CHECK_EQ(host.writeCancels, 3);
    m.open(Settings(), Settings());
    moveTo(m, "Write XDF");
    host.prepareOk = false;
    choose();
    CHECK_EQ(strstr(m.status(), "write protected") != nullptr, true);
    m.key(mk::DOWN);
    CHECK_EQ(host.writesRun, 0);
    host.prepareOk = true;
    moveTo(m, "Write XDF");
    choose();
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.writesRun, 1);
    CHECK_EQ(strstr(m.status(), "verified") != nullptr, true);
    CHECK_EQ(strcmp(m.currentLabel(), "Write XDF"), 0);
    CHECK_EQ(host.accepted, false);
    // 控えが欠けている: 別の確認 (No から) のあとで、書いてよいかを尋ねる (また No から)
    host.writePartial = true;
    const int cancels = host.writeCancels;
    choose();
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(host.writeCancels, cancels + 1);
    choose();
    m.key(mk::DOWN);
    m.key(mk::ENTER); // 欠けたままでよい
    CHECK_EQ(host.writesRun, 1);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::ENTER); // 書かない
    CHECK_EQ(host.writesRun, 1);
    CHECK_EQ(host.writeCancels, cancels + 2);
    choose(); // 前に認めたことは残らない
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.writesRun, 1);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.writesRun, 2);
    CHECK_EQ(host.accepted, true);
    host.writePartial = false;
    choose();
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.accepted, false);
    // 設定を変えてある: 書き込みの確かめで設定メニューのキーを押すと、書き込みをやめてから、閉じてよいかを尋ねる (#536)
    moveTo(m, "RAM");
    m.key(mk::RIGHT);
    moveTo(m, "Write XDF");
    const int cancels2 = host.writeCancels;
    choose();
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(host.writeCancels, cancels2 + 1);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
}

// 新しい版があるかを調べる (#438)。選ぶと「調べている」と出し、環境が takeUpdateCheck() を見て調べる
void testUpdateCheck() {
    printf("update check\n");
    FakeHost host;
    Menu m(host);
    m.open(Settings(), Settings());
    for (int i = 0; i < 40; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "Check for update") != 0, true); // ネットワークが使えなければ出ない
        m.key(mk::DOWN);
    }
    host.updateCheck = true;
    m.open(Settings(), Settings());
    CHECK_EQ(m.takeUpdateCheck(), false);
    CHECK_EQ(moveTo(m, "Check for update"), true);
    m.key(mk::RIGHT); // ←→ では何もしない
    CHECK_EQ(m.takeUpdateCheck(), false);
    m.key(mk::ENTER);
    CHECK_EQ(strstr(m.status(), "checking") != nullptr, true);
    CHECK_EQ(m.isOpen(), true);
    CHECK_EQ(m.restartRequested(), false);
    CHECK_EQ(m.takeUpdateCheck(), true);
    CHECK_EQ(m.takeUpdateCheck(), false); // 1 回だけ
    host.updateText = "v0.2.6 available";
    m.updateChecked("v0.2.6 is available (running v0.2.5)");
    CHECK_EQ(strcmp(m.status(), "v0.2.6 is available (running v0.2.5)"), 0);
    CHECK_EQ(strcmp(m.currentLabel(), "Check for update"), 0);
    // 項目の横に結果が出る
    char lines[44][Menu::LINE_BYTES];
    int hl = 0;
    const int n = m.linesForTest(lines, hl);
    CHECK_EQ(hl >= 0 && hl < n && strstr(lines[hl], "v0.2.6 available") != nullptr, true);
    // 選んだまま閉じて開き直したら、調べない
    m.key(mk::ENTER);
    m.key(mk::ESC);
    m.open(Settings(), Settings());
    CHECK_EQ(m.takeUpdateCheck(), false);
}

// 新しい版に更新する (#438)。調べて新しい版があったときだけ項目が出て、はじめは No
void testUpdateApply() {
    printf("update apply\n");
    FakeHost host;
    Menu m(host);
    host.updateCheck = true;
    m.open(Settings(), Settings());
    for (int i = 0; i < 40; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "Update") != 0, true); // 新しい版が見つかるまで出ない
        m.key(mk::DOWN);
    }
    // 調べて見つかったら、Check for update のすぐ下に出る (カーソルは Check for update のまま)
    CHECK_EQ(moveTo(m, "Check for update"), true);
    m.key(mk::ENTER);
    CHECK_EQ(m.takeUpdateCheck(), true);
    host.newVersion = "v0.2.6";
    m.updateChecked("v0.2.6 is available (running v0.2.5)");
    CHECK_EQ(strcmp(m.currentLabel(), "Check for update"), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Update"), 0);
    char lines[44][Menu::LINE_BYTES];
    int hl = 0;
    int n = m.linesForTest(lines, hl);
    CHECK_EQ(hl >= 0 && hl < n && strstr(lines[hl], "to v0.2.6") != nullptr, true);
    m.key(mk::RIGHT); // ←→ では何もしない
    CHECK_EQ(host.updatesStarted, 0);
    // Enter で確かめるページ。注意書きが出て、はじめは No
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    CHECK_EQ(strcmp(m.status(), "the new version is tried once"), 0);
    n = m.linesForTest(lines, hl);
    CHECK_EQ(strstr(lines[0], "Update to the new version?") != nullptr, true);
    m.key(mk::ENTER); // No
    CHECK_EQ(strcmp(m.currentLabel(), "Update"), 0);
    CHECK_EQ(host.updatesStarted, 0);
    m.key(mk::ENTER);
    m.key(mk::ESC); // Esc でも戻る
    CHECK_EQ(strcmp(m.currentLabel(), "Update"), 0);
    CHECK_EQ(m.isOpen(), true);
    // 始められなければ (書き戻せない)、理由を出して主のページに戻る
    host.updateStarts = false;
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Yes, update and restart"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(host.updatesStarted, 1);
    CHECK_EQ(strcmp(m.currentLabel(), "Update"), 0);
    CHECK_EQ(strstr(m.status(), "cannot write back") != nullptr, true);
    CHECK_EQ(m.restartRequested(), false);
    // 始められたら、ページはそのままで進み具合が出る。書き終えたら閉じて再起動する
    host.updateStarts = true;
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.updatesStarted, 2);
    CHECK_EQ(strcmp(m.status(), "updating..."), 0);
    CHECK_EQ(m.isOpen(), true);
    m.updateChecked("downloading  4.2 / 11.2 MB");
    CHECK_EQ(strcmp(m.status(), "downloading  4.2 / 11.2 MB"), 0);
    CHECK_EQ(m.restartRequested(), false);
    m.restartAfterUpdate();
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(m.restartRequested(), true);
    // 開き直したら、再起動の予定は消えている
    m.open(Settings(), Settings());
    CHECK_EQ(m.restartRequested(), false);
}

// 前の版に戻す。はじめは No
void testRollback() {
    printf("rollback\n");
    FakeHost host;
    Menu m(host);
    m.open(Settings(), Settings());
    for (int i = 0; i < 40; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "Roll back") != 0, true); // 戻せる版がなければ出ない
        m.key(mk::DOWN);
    }
    host.prevVersion = "v0.2.4";
    m.open(Settings(), Settings());
    CHECK_EQ(moveTo(m, "Roll back"), true);
    m.key(mk::RIGHT); // ←→ では何もしない
    CHECK_EQ(strcmp(m.currentLabel(), "Roll back"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "Roll back"), 0);
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::RIGHT);
    m.key(mk::ESC);
    CHECK_EQ(host.rollBacks, 0);
    CHECK_EQ(m.isOpen(), true);
    host.rollBackOk = false;
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "No"), 0); // 毎回 No から
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.rollBacks, 1);
    CHECK_EQ(m.isOpen(), true);
    CHECK_EQ(m.restartRequested(), false);
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0); // 隣の Restart に重ならない
    // 項目が残る失敗 (SHA-256 の違い、書き戻せない) なら、カーソルは Roll back のまま
    host.rollBackGone = false;
    host.prevVersion = "v0.2.4";
    moveTo(m, "Roll back");
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.rollBacks, 2);
    CHECK_EQ(strcmp(m.currentLabel(), "Roll back"), 0);
    CHECK_EQ(m.isOpen(), true);
    host.discard.arm(MENU_ACTION_ROLLBACK); // 書き戻せずに断った: 続けて選ぶと confirmed()
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.discard.confirmed(), true);
    host.discard.arm(MENU_ACTION_ROLLBACK); // No を選ぶと忘れる
    m.key(mk::ENTER);
    m.key(mk::ENTER);
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.discard.confirmed(), false);
    host.rollBacks = 1;
    host.rollBackOk = true;
    moveTo(m, "Roll back");
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.rollBacks, 2);
    CHECK_EQ(m.isOpen(), false);
    CHECK_EQ(m.restartRequested(), true);
    CHECK_EQ(host.restarts, 0); // pix68k.cfg は書かない
}

// X68000 のソフトが排出したディスクは、名前の前に (ejected) と出す (#818)
void testEjectedLabel() {
    printf("ejected label\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    char buf[128];
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0);
    copyString(host.disk[0], sizeof host.disk[0], "dir/game1.xdf");
    m.open(s, s);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "game1.xdf"), 0);
    host.ejected[0] = true;
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "(ejected) game1.xdf"), 0);
    // FD1 だけが排出された: FD0 には付かない
    host.ejected[0] = false;
    host.ejected[1] = true;
    copyString(host.disk[1], sizeof host.disk[1], "game2.xdf");
    m.open(s, s);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "game1.xdf"), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "FD1"), 0);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "(ejected) game2.xdf"), 0);
    host.ejected[0] = true;
    host.disk[0][0] = 0; // ディスクがなければ出さない
    m.open(s, s);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "(empty)"), 0);
}

void testNavigate() {
    printf("navigate\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0);
    m.key(mk::UP); // 一番上から上で一番下へ
    CHECK_EQ(strcmp(m.currentLabel(), "Close"), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0);
    // 68000 ではクロックがあり (10、16、24MHz を順に回る)、ハイメモリとローカルメモリはない
    moveTo(m, "Clock");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().clockMHz, 24);
    m.key(mk::RIGHT); // 24 の次は 10 に戻る
    CHECK_EQ(m.pending().clockMHz, 10);
    m.key(mk::LEFT); // 10 の前は 24
    CHECK_EQ(m.pending().clockMHz, 24);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().clockMHz, 16);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().clockMHz, 10);
    moveTo(m, "CPU");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().cpu, 68030);
    moveTo(m, "High memory");
    m.key(mk::RIGHT);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().highMemMB, 2);
    moveTo(m, "CPU");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().cpu, 68060);
    moveTo(m, "Local memory");
    m.key(mk::LEFT); // 既定の 128MB から 16MB ずつ
    CHECK_EQ(m.pending().localMemMB, 112);
    // 060turbo のクロックは Menu::kClocks060 (25 から 196) を順に回る (68000 で選んだ 10 は 68060 では 50 と読む)
    CHECK_EQ(m.pending().effectiveClockMHz(), 50);
    moveTo(m, "Clock");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().clockMHz, 60);
    CHECK_EQ(m.pending().effectiveClockMHz(), 60);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().clockMHz, 66);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().clockMHz, 60);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().clockMHz, 50);
    for (int i = 0; i < 3; i++) m.key(mk::LEFT); // 40、33、25
    CHECK_EQ(m.pending().clockMHz, 25);
    m.key(mk::LEFT); // 25 の前は 196
    CHECK_EQ(m.pending().clockMHz, 196);
    m.key(mk::RIGHT); // 196 の次は 25
    CHECK_EQ(m.pending().clockMHz, 25);
    for (int i = 0; i < 6; i++) m.key(mk::RIGHT); // 33、40、50、60、66、75
    CHECK_EQ(m.pending().clockMHz, 75);
    moveTo(m, "CPU");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().cpu, 68000);
    CHECK_EQ(m.pending().effectiveClockMHz(), 16); // 75 は 68000 では使わない (既定の 16MHz)
    moveTo(m, "RAM");
    for (int i = 0; i < 20; i++) m.key(mk::RIGHT);
    CHECK_EQ(m.pending().ramMB, 12);
    // Esc で閉じる。「*」の付いた変更があるので尋ねる (#536)。変更を捨てて閉じる
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Close without saving"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 0);
    // 68030 / 68060 のないビルド (Pi 3) では CPU は 68000 のまま
    FakeHost h3;
    h3.cpu020 = false;
    Menu m3(h3);
    m3.open(s, s);
    moveTo(m3, "CPU");
    m3.key(mk::RIGHT);
    CHECK_EQ(m3.pending().cpu, 68000);
    // メニューのキーでも閉じる
    m3.key(mk::SCROLL_LOCK);
    CHECK_EQ(m3.isOpen(), 0);
}

void testDisks() {
    printf("disks\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    CHECK_EQ(strcmp(m.pending().fd[0], "HUMAN302.XDF"), 0); // いま入っているもの
    // FD1 に A.XDF を入れる (一覧は名前の順: [Eject] A.XDF b.xdf C.DIM game.d88)
    moveTo(m, "FD1");
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), 1);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), 0);
    CHECK_EQ(strcmp(host.disk[1], "A.XDF"), 0);
    CHECK_EQ(strcmp(m.pending().fd[1], "A.XDF"), 0);
    CHECK_EQ(strcmp(m.status(), "FD1: inserted"), 0);
    // 読めないイメージは入れ替えず、理由を出す
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), 1);
    for (int i = 0; i < 3; i++) m.key(mk::DOWN); // A.XDF (今のもの) から 3 つ下が game.d88
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.disk[1], "A.XDF"), 0);
    CHECK_EQ(strcmp(m.status(), "cannot read game.d88"), 0);
    // 取り出す
    m.key(mk::ENTER);
    m.key(mk::HOME);
    m.key(mk::ENTER);
    CHECK_EQ(host.disk[1][0], 0);
    CHECK_EQ(m.pending().fd[1][0], 0);
    // ESC で一覧から戻る (メニューは閉じない)
    m.key(mk::ENTER);
    m.key(mk::ESC);
    CHECK_EQ(m.inFileList(), 0);
    CHECK_EQ(m.isOpen(), 1);
    // HD0 は一覧から選ぶと、次の起動からになる
    // 一覧には HDS も出る (SASI ポートにつなぐ SCSI のハードディスク。x68k/sasi.h)。名前の順で big.hds の次
    moveTo(m, "HD0 (SASI)");
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().hd0, "hd.hdf"), 0);
    CHECK_EQ(host.inserts, 2); // A.XDF を入れたのと取り出したの
    // CD-ROM も一覧から選び、次の起動からになる。68000 で外付け SCSI ボードがなければそう出す
    moveTo(m, "CD-ROM");
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().cd, "game.iso"), 0);
    CHECK_EQ(strcmp(m.status(), "CD-ROM needs scsi_ex=on or X68030"), 0);
    CHECK_EQ(MenuFileList::matches("GAME.ISO", MenuFileKind::CDROM), 1);
    CHECK_EQ(MenuFileList::matches("GAME.ISO", MenuFileKind::HARD_DISK), 0);
    // CUE シートも一覧に出る (BIN は出ない)
    CHECK_EQ(MenuFileList::matches("MUSIC.CUE", MenuFileKind::CDROM), 1);
    CHECK_EQ(MenuFileList::matches("music.bin", MenuFileKind::CDROM), 0);
    // CD-ROM 装置をつないでいれば、媒体をすぐ入れ替える (次の起動を待たない)
    host.cdResult = 1;
    m.key(mk::ENTER); // 一覧は (none)、game.iso、music.cue。いま選んでいる game.iso にいる
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.cdChanges, 1);
    CHECK_EQ(strcmp(host.cd, "music.cue"), 0);
    CHECK_EQ(strcmp(m.pending().cd, "music.cue"), 0);
    CHECK_EQ(strcmp(m.status(), "CD-ROM: inserted"), 0);
    // 読めなければ、設定は変えない
    host.cdResult = -1;
    m.key(mk::ENTER);
    m.key(mk::UP);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().cd, "music.cue"), 0);
    CHECK_EQ(strcmp(m.status(), "cannot load game.iso"), 0);
    // 前の媒体を外したあとで失敗したら (装置は空)、設定も媒体なしにする
    host.cdResult = -2;
    m.key(mk::ENTER);
    m.key(mk::UP);
    m.key(mk::ENTER);
    CHECK_EQ(m.pending().cd[0], 0);
    CHECK_EQ(strcmp(m.status(), "drive is empty: cannot load game.iso"), 0);
    // 環境が実際に出す文 (ホスト版とベアメタル版で共通の関数) が、状態の行 (COLS 文字) に切れずに入る
    {
        char line[Menu::COLS + 1], full[200];
        for (int inserted = 0; inserted < 2; inserted++) {
            for (int locked = 0; locked < 2; locked++) {
                MenuText a(line, sizeof line), b(full, sizeof full);
                menuCdChangedText(a, inserted != 0, locked != 0);
                menuCdChangedText(b, inserted != 0, locked != 0);
                CHECK_EQ(strcmp(line, full), 0);
            }
        }
        // 装置が空になったときの文は、名前が長くて後ろが切れても、「装置は空」が残る
        MenuText a(line, sizeof line);
        menuCdEmptyText(a, "A_VERY_LONG_FILE_NAME_OF_A_CD_ROM_IMAGE_0123456789.CUE");
        CHECK_EQ(strlen(line), (size_t)Menu::COLS);
        CHECK_EQ(strncmp(line, "drive is empty: cannot load A_VERY_LONG", 39), 0);
    }
    // X68000 が取り出しを禁止していたときに入れ替えると、そのことが状態の行に出る (切れない)
    host.cdResult = 1;
    host.cdLocked = true;
    m.key(mk::ENTER); // 一覧の先頭 ((none)) にいる
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().cd, "game.iso"), 0);
    CHECK_EQ(strcmp(m.status(), "CD-ROM: inserted (was locked by the X68000)"), 0);
    m.key(mk::ENTER);
    m.key(mk::UP);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.status(), "CD-ROM: ejected (was locked by the X68000)"), 0);
    host.cdLocked = false;
    host.cdResult = 1;
    m.key(mk::ENTER); // 一覧の先頭 ((none)) にいる
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().cd, "music.cue"), 0);
    // 取り出す
    m.key(mk::ENTER);
    m.key(mk::UP);
    m.key(mk::UP);
    m.key(mk::ENTER);
    CHECK_EQ(host.cdChanges, 5);
    CHECK_EQ(host.cd[0], 0);
    CHECK_EQ(m.pending().cd[0], 0);
    CHECK_EQ(strcmp(m.status(), "CD-ROM: ejected"), 0);
    // 後ろの試験のために、次の起動からの選び方で game.iso に戻す
    host.cdResult = 0;
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().cd, "game.iso"), 0);
    // SCSI のハードディスク (SC0〜SC6) も一覧 (.hds) から選び、次の起動からになる
    CHECK_EQ(MenuFileList::matches("BIG.HDS", MenuFileKind::SCSI_DISK), 1);
    CHECK_EQ(MenuFileList::matches("hd.hdf", MenuFileKind::SCSI_DISK), 0);
    CHECK_EQ(MenuFileList::matches("SXSI.HDS", MenuFileKind::HARD_DISK), 1);
    moveTo(m, "SC2");
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), 1);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.pending().sc[2], "big.hds"), 0);
    CHECK_EQ(strcmp(m.status(), "SC2 needs scsi_ex=on or X68030"), 0);
    moveTo(m, "SCSI board");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().scsiEx, 1);
    moveTo(m, "SC6"); // CD-ROM と同じ ID (既定の 6)
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.status(), "SC6 is used by the CD-ROM"), 0);
    moveTo(m, "SC2");
    m.key(mk::ENTER);
    m.key(mk::HOME);
    m.key(mk::ENTER);
    CHECK_EQ(m.pending().sc[2][0], 0);
    // X68030 には外付け SCSI ボードの項目はない
    moveTo(m, "CPU");
    m.key(mk::RIGHT);
    for (int i = 0; i < 30; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "SCSI board") != 0, 1);
        m.key(mk::DOWN);
    }
}

void testActions() {
    printf("actions\n");
    FakeHost host;
    Menu m(host);
    Settings running;
    m.open(running, running);
    moveTo(m, "State slot");
    m.key(mk::LEFT); // 0 → 9
    CHECK_EQ(m.stateSlot(), 9);
    moveTo(m, "Save state");
    m.key(mk::ENTER);
    CHECK_EQ(host.saves, 1);
    CHECK_EQ(host.lastSlot, 9);
    CHECK_EQ(strcmp(m.status(), "state saved"), 0);
    CHECK_EQ(m.isOpen(), 1);
    moveTo(m, "Load state");
    m.key(mk::ENTER);
    CHECK_EQ(host.loads, 1);
    CHECK_EQ(strcmp(m.status(), "version mismatch"), 0);
    CHECK_EQ(m.isOpen(), 1); // 読めなければ開いたまま
    // 設定を変えて保存する
    moveTo(m, "Clock");
    m.key(mk::LEFT); // 16 の前は 10
    moveTo(m, "Save settings");
    m.key(mk::ENTER);
    CHECK_EQ(host.settingsSaves, 1);
    CHECK_EQ(host.saved.clockMHz, 10);
    CHECK_EQ(strcmp(host.saved.fd[0], "HUMAN302.XDF"), 0);
    // 再起動を選ぶと閉じて、restartRequested() が true
    moveTo(m, "Restart");
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 1);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(m.restartRequested(), 1);
    // リセットで閉じる
    m.open(running, running);
    CHECK_EQ(m.restartRequested(), 0);
    moveTo(m, "Reset");
    m.key(mk::ENTER);
    CHECK_EQ(host.resets, 1);
    CHECK_EQ(m.isOpen(), 0);
}

// label の項目があるか (カーソルは一周して元に戻る)
bool hasItem(Menu& m, const char* label) {
    bool found = false;
    char first[64];
    copyString(first, sizeof first, m.currentLabel());
    for (int i = 0; i < 64; i++) {
        if (strcmp(m.currentLabel(), label) == 0) found = true;
        m.key(mk::DOWN);
        if (strcmp(m.currentLabel(), first) == 0) break;
    }
    return found;
}

// いまのページの項目の数 (カーソルは一周して元に戻る)
int countItems(Menu& m) {
    char first[64];
    copyString(first, sizeof first, m.currentLabel());
    for (int n = 1; n < 64; n++) {
        m.key(mk::DOWN);
        if (strcmp(m.currentLabel(), first) == 0) return n;
    }
    return -1;
}

// 「Save FD<N> image」は、USB-FDD から読んだディスクが入っているドライブの分だけ出る
void testFloppyImage() {
    printf("floppy image\n");
    FakeHost host;
    Menu m(host);
    Settings running;
    m.open(running, running);
    CHECK_EQ(hasItem(m, "Save FD0 image"), false);
    CHECK_EQ(hasItem(m, "Save FD1 image"), false);
    const int rows = countItems(m);

    host.realFloppy[1] = true;
    m.open(running, running);
    CHECK_EQ(hasItem(m, "Save FD0 image"), false);
    CHECK_EQ(hasItem(m, "Save FD1 image"), true);
    CHECK_EQ(countItems(m), rows + 1);
    // FD1 の次の行に出る
    moveTo(m, "FD1");
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Save FD1 image"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(host.imageSaves, 1);
    CHECK_EQ(host.lastImageDrive, 1);
    CHECK_EQ(strcmp(m.status(), "saved as FD-602F7858.XDF"), 0);
    CHECK_EQ(m.isOpen(), 1);
    // 左右のキーでは何も起きない
    m.key(mk::LEFT);
    m.key(mk::RIGHT);
    CHECK_EQ(host.imageSaves, 1);
    // 失敗したら、相手の文をそのまま出す
    host.imageMsg = "cannot write FD-602F7858.XDF";
    host.imageOk = false;
    m.key(mk::ENTER);
    CHECK_EQ(host.imageSaves, 2);
    CHECK_EQ(strcmp(m.status(), "cannot write FD-602F7858.XDF"), 0);
    // 文がなければ「image saved」
    host.imageMsg = nullptr;
    host.imageOk = true;
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.status(), "image saved"), 0);

    host.realFloppy[0] = true;
    m.open(running, running);
    CHECK_EQ(countItems(m), rows + 2);
    moveTo(m, "Save FD0 image");
    m.key(mk::ENTER);
    CHECK_EQ(host.lastImageDrive, 0);
}

void testKeyFilter() {
    printf("key filter\n");
    MenuKeyFilter f;
    uint8_t mods, out[6], ev[6];
    int n;
    const uint8_t a[6] = {0x04, 0, 0, 0, 0, 0};
    CHECK_EQ(f.filter(0x02, a, false, mods, out, ev, n), MenuKeyFilter::PASS);
    CHECK_EQ(out[0], 0x04);
    CHECK_EQ(mods, 0x02);
    // A を押したままメニューのキー: 開く (呼んだ側が A と SHIFT を離したことにする)
    const uint8_t aMenu[6] = {0x04, mk::SCROLL_LOCK, 0, 0, 0, 0};
    CHECK_EQ(f.filter(0x02, aMenu, false, mods, out, ev, n), MenuKeyFilter::OPEN);
    // 開いている間は、新しく押したキーだけをメニューに渡す
    const uint8_t down[6] = {0x04, mk::SCROLL_LOCK, mk::DOWN, 0, 0, 0};
    CHECK_EQ(f.filter(0, down, true, mods, out, ev, n), MenuKeyFilter::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::DOWN);
    const uint8_t enter[6] = {mk::ENTER, 0, 0, 0, 0, 0};
    CHECK_EQ(f.filter(0, enter, true, mods, out, ev, n), MenuKeyFilter::MENU);
    CHECK_EQ(n, 1);
    CHECK_EQ(ev[0], mk::ENTER);
    // Enter で閉じた。押したままの Enter は X68000 に送らない
    f.closed(0);
    const uint8_t enterB[6] = {mk::ENTER, 0x05, 0, 0, 0, 0};
    CHECK_EQ(f.filter(0, enterB, false, mods, out, ev, n), MenuKeyFilter::PASS);
    CHECK_EQ(out[0], 0x05);
    CHECK_EQ(out[1], 0);
    // Enter を離して押し直せば送る
    const uint8_t none[6] = {0, 0, 0, 0, 0, 0};
    f.filter(0, none, false, mods, out, ev, n);
    CHECK_EQ(f.filter(0, enter, false, mods, out, ev, n), MenuKeyFilter::PASS);
    CHECK_EQ(out[0], mk::ENTER);
    // メニューのキーは X68000 のキーではない
    CHECK_EQ(x68k::Keyboard::fromHid(mk::SCROLL_LOCK), 0);
    CHECK_EQ(x68k::Keyboard::fromHid(mk::APPLICATION), 0);
    CHECK_EQ(x68k::Keyboard::fromHid(mk::MENU), 0);
    CHECK_EQ(isMenuKey(mk::F12), 0);
    CHECK_EQ(isMenuKey(mk::F12, true), 1);

    MenuKeyRepeat r;
    CHECK_EQ(r.update(mk::DOWN, 1000), 0);
    CHECK_EQ(r.update(mk::DOWN, 1399), 0);
    CHECK_EQ(r.update(mk::DOWN, 1400), mk::DOWN);
    CHECK_EQ(r.update(mk::DOWN, 1430), 0);
    CHECK_EQ(r.update(mk::DOWN, 1460), mk::DOWN);
    CHECK_EQ(r.update(0, 1500), 0);
}

// 画面の大きさごとに描き、枠の外 (番兵) を書き換えないことと、何か描いたことを見る
// stereo=sbs: 左半分と右半分に同じメニューを描き、半分の外 (と画面の外) には書かない
void testDrawHalves() {
    printf("draw in both halves (stereo=sbs)\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    static const int sizes[][3] = {{1920, 1080, 960}, {1280, 720, 640}, {1366, 768, 680}};
    for (const auto& sz : sizes) {
        const int w = sz[0], h = sz[1], half = sz[2], pitch = w + 8;
        std::vector<uint32_t> buf((size_t)pitch * (h + 2), 0x12345678u);
        uint32_t* px = buf.data() + pitch;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) px[y * pitch + x] = 0;
        m.drawHalves(px, pitch, w, h, half, 0xff000000u);
        int bad = 0, diff = 0, drawn = 0;
        for (int y = -1; y <= h; y++)
            for (int x = 0; x < pitch; x++) {
                const uint32_t v = px[y * pitch + x];
                const bool inside = y >= 0 && y < h && x < half * 2;
                if (!inside && v != (y >= 0 && y < h && x < w ? 0u : 0x12345678u)) bad++;
                if (inside && x < half) {
                    if (v != 0) drawn++;
                    if (v != px[y * pitch + x + half]) diff++;
                }
            }
        CHECK_EQ(bad, 0);
        CHECK_EQ(diff, 0);
        CHECK_EQ(drawn > 0, 1);
        // 左半分は、幅 half の画面に描いたものと同じ
        std::vector<uint32_t> one((size_t)half * h, 0);
        m.draw(one.data(), half, half, h, 0xff000000u);
        int same = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < half; x++) same += one[(size_t)y * half + x] == px[y * pitch + x];
        CHECK_EQ(same, half * h);
    }
    // half が 0 なら draw() と同じ
    std::vector<uint32_t> a((size_t)768 * 512, 0), b((size_t)768 * 512, 0);
    m.drawHalves(a.data(), 768, 768, 512, 0);
    m.draw(b.data(), 768, 768, 512);
    CHECK_EQ(a == b, true);
}

void testDraw() {
    printf("draw\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    static const int sizes[][2] = {{768, 512}, {512, 512}, {256, 256}, {256, 240}, {64, 32}, {1920, 1080}};
    for (const auto& sz : sizes) {
        const int w = sz[0], h = sz[1], pitch = w + 8;
        static uint32_t buf[(1920 + 8) * 1082];
        for (size_t i = 0; i < sizeof buf / 4; i++) buf[i] = 0x12345678u;
        uint32_t* px = buf + pitch; // 上に 1 行の番兵
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) px[y * pitch + x] = 0;
        m.draw(px, pitch, w, h);
        int bad = 0, drawn = 0;
        for (int y = -1; y <= h; y++)
            for (int x = 0; x < pitch; x++) {
                const uint32_t v = px[y * pitch + x];
                const bool inside = y >= 0 && y < h && x < w;
                if (!inside && v != 0x12345678u) bad++;
                if (inside && v != 0) drawn++;
            }
        CHECK_EQ(bad, 0);
        CHECK_EQ(drawn > 0, 1);
    }
    // 一覧が長くても、選んでいる行が見える範囲を描く (落ちないこと)
    m.key(mk::ENTER);
    for (int i = 0; i < 4; i++) m.key(mk::DOWN);
    static uint32_t small[256 * 64];
    m.draw(small, 256, 256, 64);

    // 行の上限 (44) より多いイメージがあっても、選んでいる行 (青) を描く
    struct ManyHost : FakeHost {
        bool listFiles(MenuFileKind kind, const char*, MenuFileList& list) override {
            if (kind != MenuFileKind::FLOPPY) return true;
            for (int i = 0; i < 60; i++) {
                char name[16] = "DISK00.XDF";
                name[4] = (char)('0' + i / 10);
                name[5] = (char)('0' + i % 10);
                list.add(name);
            }
            return true;
        }
    } many;
    Menu mm(many);
    mm.open(s, s);
    mm.key(mk::ENTER);
    static uint32_t big[768 * 1024];
    for (int k = 0; k < 3; k++) {
        if (k == 1) mm.key(mk::END);
        if (k == 2) for (int i = 0; i < 25; i++) mm.key(mk::UP); // 真ん中のあたり
        for (size_t i = 0; i < sizeof big / 4; i++) big[i] = 0;
        mm.draw(big, 768, 768, 1024);
        int sel = 0;
        for (size_t i = 0; i < sizeof big / 4; i++) sel += big[i] == 0x2050b0u;
        CHECK_EQ(sel > 0, 1);
    }
}

// 書き戻せずに断った操作は、ほかの操作をはさまずに続けて同じ操作を選んだときだけ、書き戻さずに進める
void testDiscardConfirm() {
    printf("discard confirmation\n");
    FakeHost host;
    host.cannotWrite = true;
    Menu m(host);
    Settings s;
    m.open(s, s);
    // Restart → 断る → Save settings → Restart: まだ断る (間に別の操作をした)
    moveTo(m, "Restart");
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 0);
    CHECK_EQ(m.isOpen(), 1);
    moveTo(m, "Save settings");
    m.key(mk::ENTER);
    moveTo(m, "Restart");
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 0);
    CHECK_EQ(host.discarded, 0);
    // 値を変えても忘れる
    moveTo(m, "RAM");
    m.key(mk::RIGHT);
    moveTo(m, "Restart");
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 0);
    // 続けてもう一度 (カーソルを動かすのは操作に数えない)
    m.key(mk::UP);
    m.key(mk::DOWN);
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 1);
    CHECK_EQ(host.discarded, 1);

    // FD の取り出し: 同じドライブで続けたときだけ。別のドライブの取り出しや、別の FD を入れるのをはさむと忘れる
    FakeHost h2;
    h2.cannotWrite = true;
    copyString(h2.disk[1], sizeof h2.disk[1], "A.XDF");
    Menu m2(h2);
    m2.open(s, s);
    auto eject = [&](const char* drive) {
        moveTo(m2, drive);
        m2.key(mk::ENTER);
        m2.key(mk::HOME);
        m2.key(mk::ENTER);
    };
    eject("FD0");
    CHECK_EQ(h2.disk[0][0] != 0, true);
    eject("FD1"); // 別のドライブ: FD1 も断る (FD0 の確認は忘れる)
    CHECK_EQ(h2.disk[1][0] != 0, true);
    eject("FD0");
    CHECK_EQ(h2.disk[0][0] != 0, true);
    eject("FD0"); // 続けて同じドライブ: 書き戻さずに取り出す
    CHECK_EQ(h2.disk[0][0], 0);
    CHECK_EQ(h2.discarded, 1);
    // メニューを閉じても忘れる (機械の側は CloseMenu() で clear() する。ここでは beginAction の並びだけを見る)
    eject("FD1");
    CHECK_EQ(h2.disk[1][0] != 0, true);
    moveTo(m2, "FD1");
    m2.key(mk::ENTER);
    m2.key(mk::DOWN); // A.XDF を入れ直す (別の操作)
    m2.key(mk::ENTER);
    eject("FD1");
    CHECK_EQ(h2.disk[1][0] != 0, true);
    CHECK_EQ(h2.discarded, 1);
}

} // namespace

// 拡大と縮小の補間 (Scale up と Scale down)。hasResample() が true の環境 (ホスト版) だけ、Display のページの Scale の下に出す。
// hasResample() が false のとき (ベアメタル版) に出さないことは、testScale() の行の並びで確かめている
void testResample() {
    printf("scale up and scale down\n");
    using namespace platform;
    struct ResampleHost : FakeHost {
        int up = -1, down = -1, calls = 0;
        bool hasVideo() const override { return true; }
        bool hasResample() const override { return true; }
        void resampleChanged(int u, int d) override {
            up = u;
            down = d;
            calls++;
        }
    } host;
    Menu m(host);
    Settings running, saved;
    running.scaleDown = RESAMPLE_LINEAR; // いまの値は linear、保存してある値は既定の area
    m.open(running, saved);
    // 開いただけでは、いまの値と保存してある値が違っていても尋ねない
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 0);
    m.open(running, saved);
    if (!moveTo(m, "Display")) return;
    m.key(mk::ENTER);
    static const char* const kRows[] = {"Scale", "Scale up", "Scale down", "Scanlines", "Curve", "Mask", PIX68K_ARCADE_CRT_LABEL, "Back"};
    for (const char* row : kRows) {
        CHECK_EQ(strcmp(m.currentLabel(), row), 0);
        m.key(mk::DOWN);
    }
    char buf[64];
    if (!moveTo(m, "Scale down")) return;
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "linear"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "area"), 0);
    CHECK_EQ(host.down, (int)RESAMPLE_BEST);
    m.key(mk::ENTER); // Enter は右と同じで、最後の値の次は最初に戻る
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "nearest"), 0);
    CHECK_EQ(host.down, (int)RESAMPLE_NEAREST);
    CHECK_EQ(host.up, (int)RESAMPLE_BEST); // もう片方はそのまま
    if (!moveTo(m, "Scale up")) return;
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "sharp"), 0);
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "linear"), 0);
    CHECK_EQ(host.up, (int)RESAMPLE_LINEAR);
    CHECK_EQ(host.down, (int)RESAMPLE_NEAREST);
    CHECK_EQ(host.calls, 3);
    // 保存していないので、閉じる前に尋ねる
    m.key(mk::ESC);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true);
}

// HDMI の解像度 (hdmi_mode=)。hasHdmiMode() のとき (Pi 5) だけ出し、再起動で反映する項目として「*」を付ける
void testHdmiMode() {
    printf("hdmi mode\n");
    using namespace platform;
    struct HdmiHost : FakeHost {
        bool has = true;
        bool hasVideo() const override { return true; }
        bool hasHdmiMode() const override { return has; }
    } host;
    Settings s;
    static Menu::View v;
    for (bool has : {true, false}) {
        host.has = has;
        Menu m(host);
        m.open(s, s);
        if (!moveTo(m, "Display")) return;
        m.key(mk::ENTER);
        m.buildView(v);
        int found = 0;
        for (int i = 0; i < v.count; i++) found += strcmp(v.rows[i].label, "HDMI mode") == 0;
        CHECK_EQ(found, has ? 1 : 0);
        if (!has) continue;
        if (!moveTo(m, "HDMI mode")) return;
        char buf[64];
        const char* const* const names = settings_detail::kHdmiModeChoices;
        for (int n = 0; names[n] != nullptr; n++) {
            CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), names[n]), 0);
            m.buildView(v);
            CHECK_EQ(v.restartNeeded, n != 0);
            m.key(mk::RIGHT);
        }
        CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "off"), 0); // 一周した
        m.key(mk::LEFT);
        CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "native-55"), 0);
    }
}

// arcade_crt_glow= (CRT glow)。Arcade CRT が on のときだけ、そのすぐ下に出す。変えたらすぐに知らせ、保存していなければ尋ねる
void testArcadeGlow() {
    printf("arcade crt glow\n");
    using namespace platform;
    struct GlowHost : FakeHost {
        int glow = -1, calls = 0;
        bool hasVideo() const override { return true; }
        bool hasArcadeCrt() const override { return true; }
        void arcadeGlowChanged(int g) override {
            glow = g;
            calls++;
        }
    } host;
    Menu m(host);
    Settings s;
    char buf[64];
    m.open(s, s);
    if (!moveTo(m, "Display")) return;
    m.key(mk::ENTER);
    if (!moveTo(m, PIX68K_ARCADE_CRT_LABEL)) return;
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0); // off の間は出さない
    m.key(mk::UP);
    m.key(mk::RIGHT);
    CHECK_EQ(strcmp(m.currentLabel(), PIX68K_ARCADE_CRT_LABEL), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "CRT glow"), 0);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "normal"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(strcmp(m.currentValue(buf, sizeof buf), "strong"), 0);
    CHECK_EQ(host.glow, (int)ARCADE_GLOW_STRONG);
    m.key(mk::RIGHT); // 最後の値の次は最初
    CHECK_EQ(host.glow, (int)ARCADE_GLOW_NORMAL);
    m.key(mk::LEFT);
    CHECK_EQ(host.glow, (int)ARCADE_GLOW_STRONG);
    CHECK_EQ(host.calls, 3);
    // Arcade CRT を off に戻しても値は残る。glow だけが違っていても、閉じる前に尋ねる
    m.key(mk::UP);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().videoFilter, (int)CRT_OFF);
    CHECK_EQ(m.pending().arcadeGlow, (int)ARCADE_GLOW_STRONG);
    m.key(mk::ESC);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true);
}

// 画面の出し方 (Display のページ)。hasVideo() が true の環境だけに出す。Scale (video_scale=) と、効果 (video_filter=) の
// Scanlines、Curve、Mask。開いたときはいまの値を出し、変えたらすぐに知らせる。選べない組み合わせ (videoAllowed()) は選ばない
void testScale() {
    printf("video scale and filter\n");
    using namespace platform;
    // 選べない環境では、Display の行を出さない
    {
        FakeHost host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        for (int i = 0; i < 30; i++) {
            CHECK_EQ(strcmp(m.currentLabel(), "Display") != 0, 1);
            CHECK_EQ(strcmp(m.currentLabel(), "Scale") != 0, 1);
            m.key(mk::DOWN);
        }
    }
    // pi3 なら curve と、full + mask を選べない (試験用の決まり)
    struct VideoHost : FakeHost {
        int scale = -1, filter = -1, calls = 0;
        bool pi3 = false, arcade = true;
        bool hasVideo() const override { return true; }
        bool hasArcadeCrt() const override { return arcade; }
        bool videoAllowed(int sc, int f) const override {
            return !pi3 || ((f & CRT_CURVE) == 0 && !(sc == VIDEO_SCALE_FULL && (f & CRT_MASK)));
        }
        void videoChanged(int sc, int f) override {
            scale = sc;
            filter = f;
            calls++;
        }
    } vh;
    // CRT_ARCADE を選べない機種 (Pi 3 / 4) で、設定に arcade_crt がある: 写すときだけ外す。ほかの項目は変えられ、
    // 保存しても arcade_crt は消えない (baremetal/kernel.h の videoAllowed() と videoChanged()、StartCrt() と同じ決まり)
    {
        struct NoArcadeHost : FakeHost {
            int filter = -1, drawn = -1;
            bool hasVideo() const override { return true; }
            bool hasArcadeCrt() const override { return false; }
            bool videoAllowed(int sc, int f) const override {
                const int d = videoFilterDrawn(f, false);
                return (d & CRT_ARCADE) == 0 && videoAllowedPi3(sc, d);
            }
            void videoChanged(int, int f) override {
                filter = f;
                drawn = videoFilterDrawn(f, false);
            }
        } nh;
        Settings file;
        CHECK_EQ((int)applySetting(file, "video_filter", "scanline,curve," PIX68K_ARCADE_CRT_VALUE), (int)SettingResult::OK);
        Settings run = file;
        run.videoFilter = videoFilterKept(file.videoFilter, CRT_SCANLINE); // StartCrt() が arcade_crt と curve を外した
        CHECK_EQ(run.videoFilter, (int)(CRT_SCANLINE | CRT_ARCADE));
        CHECK_EQ(videoFilterKept(CRT_CURVE, 0), 0);
        CHECK_EQ(videoFilterDrawn(CRT_ARCADE | CRT_MASK, true), (int)(CRT_ARCADE | CRT_MASK));
        Menu m(nh);
        char b[64];
        m.open(run, file);
        moveTo(m, "Display");
        m.key(mk::ENTER);
        moveTo(m, "Scale");
        const int before = m.pending().videoScale;
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().videoScale != before, 1);
        moveTo(m, "Mask");
        m.key(mk::RIGHT);
        CHECK_EQ(nh.drawn & CRT_ARCADE, 0);
        CHECK_EQ(m.pending().videoFilter & CRT_ARCADE, (int)CRT_ARCADE);
        moveTo(m, "Scanlines");
        m.key(mk::LEFT);
        CHECK_EQ(nh.filter & CRT_ARCADE, (int)CRT_ARCADE);
        // 保存するときに書く値
        formatSetting(m.pending(), *findSettingKey("video_filter"), b, sizeof b);
        CHECK_EQ(strstr(b, PIX68K_ARCADE_CRT_VALUE) != nullptr, 1);
    }
    Menu ms(vh);
    Settings running, saved;
    running.videoScale = VIDEO_SCALE_OFF; // メニューで off にしたが、保存していない
    saved.videoScale = VIDEO_SCALE_INTEGER;
    ms.open(running, saved);
    char buf[64];
    auto openDisplay = [&](Menu& m) {
        if (!moveTo(m, "Display")) return false;
        m.key(mk::ENTER);
        return true;
    };
    if (moveTo(ms, "Display")) {
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "off"), 0);
        ms.key(mk::ENTER);
        static const char* const kRows[] = {"Scale", "Scanlines", "Curve", "Mask", PIX68K_ARCADE_CRT_LABEL, "Back"};
        for (int i = 0; i < 6; i++) {
            CHECK_EQ(strcmp(ms.currentLabel(), kRows[i]), 0);
            ms.key(mk::DOWN);
        }
        CHECK_EQ(strcmp(ms.currentLabel(), "Scale"), 0); // 一周する
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "off"), 0);
        // off → integer → aspect → full → off。左と Enter
        static const char* const kScales[] = {"integer", "aspect", "full", "off"};
        for (int i = 0; i < 4; i++) {
            ms.key(mk::RIGHT);
            CHECK_EQ(ms.pending().videoScale, (i + 1) % 4);
            CHECK_EQ(vh.scale, (i + 1) % 4); // 変えたらすぐに環境に知らせる (描き直しを待たない)
            CHECK_EQ(vh.filter, 0);
            CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), kScales[i]), 0);
        }
        ms.key(mk::LEFT);
        CHECK_EQ(ms.pending().videoScale, (int)VIDEO_SCALE_FULL);
        ms.key(mk::ENTER); // Enter は右と同じ
        CHECK_EQ(ms.pending().videoScale, (int)VIDEO_SCALE_OFF);
        ms.key(mk::RIGHT);
        CHECK_EQ(vh.calls, 7);
        // 効果は 1 つずつ on / off
        moveTo(ms, "Scanlines");
        ms.key(mk::RIGHT);
        CHECK_EQ(ms.pending().videoFilter, (int)CRT_SCANLINE);
        CHECK_EQ(vh.filter, (int)CRT_SCANLINE);
        CHECK_EQ(vh.scale, (int)VIDEO_SCALE_INTEGER);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "on"), 0);
        moveTo(ms, "Curve");
        ms.key(mk::RIGHT);
        moveTo(ms, "Mask");
        ms.key(mk::ENTER);
        CHECK_EQ(vh.filter, (int)CRT_FULL);
        moveTo(ms, "Scanlines");
        ms.key(mk::LEFT);
        CHECK_EQ(vh.filter, (int)(CRT_CURVE | CRT_MASK));
        CHECK_EQ(vh.calls, 11);
        // CRT_ARCADE とほかの 3 つは、on にしたほうだけが残る
        moveTo(ms, PIX68K_ARCADE_CRT_LABEL);
        ms.key(mk::RIGHT);
        CHECK_EQ(vh.filter, (int)CRT_ARCADE);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "on"), 0);
        ms.key(mk::ESC);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "integer + " PIX68K_ARCADE_CRT_LABEL), 0);
        ms.key(mk::ENTER);
        // 選べない環境では項目を出さず、設定にあっても名前を出さない
        vh.arcade = false;
        for (int i = 0; i < 12; i++) {
            ms.key(mk::DOWN);
            CHECK_EQ(strcmp(ms.currentLabel(), PIX68K_ARCADE_CRT_LABEL) != 0, 1);
        }
        ms.key(mk::ESC);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "integer"), 0);
        ms.key(mk::ENTER);
        moveTo(ms, "Curve"); // ほかの効果を変えても、設定の CRT_ARCADE は消さない
        ms.key(mk::RIGHT);
        CHECK_EQ(vh.filter, (int)(CRT_ARCADE | CRT_CURVE));
        ms.key(mk::LEFT);
        CHECK_EQ(vh.filter, (int)CRT_ARCADE);
        vh.arcade = true;
        moveTo(ms, "Curve");
        ms.key(mk::RIGHT);
        CHECK_EQ(vh.filter, (int)CRT_CURVE);
        moveTo(ms, "Mask");
        ms.key(mk::RIGHT);
        CHECK_EQ(vh.filter, (int)(CRT_CURVE | CRT_MASK));
        vh.calls = 11;
        // Esc で主のページの Display に戻る。値はまとめて出す
        ms.key(mk::ESC);
        CHECK_EQ(ms.isOpen(), 1);
        CHECK_EQ(strcmp(ms.currentLabel(), "Display"), 0);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "integer + curve,mask"), 0);
        // 切り替えてすぐに Esc で閉じても、閉じる前に知らせてある
        ms.key(mk::ENTER);
        ms.key(mk::RIGHT); // Scale を aspect
        ms.key(mk::ESC);
        CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "aspect + curve,mask"), 0);
        ms.key(mk::ESC);
        // 保存していないので、閉じる前に尋ねる (#536)。「Close without saving」を選ぶ
        CHECK_EQ(ms.inLeavePrompt(), true);
        ms.key(mk::DOWN);
        CHECK_EQ(strcmp(ms.currentLabel(), "Close without saving"), 0);
        ms.key(mk::ENTER);
        CHECK_EQ(ms.isOpen(), 0);
        CHECK_EQ(vh.scale, (int)VIDEO_SCALE_ASPECT);
        CHECK_EQ(vh.calls, 12);
    }
    // 開いたときは、いま動いている値を出す
    running.videoScale = VIDEO_SCALE_FULL;
    running.videoFilter = CRT_SCANLINE;
    ms.open(running, saved);
    if (moveTo(ms, "Display")) CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "full + scanline"), 0);
    // 選べない組み合わせ: Scale は飛ばし、効果は変えずに状態の行で知らせる
    {
        vh.pi3 = true;
        vh.calls = 0;
        running.videoScale = VIDEO_SCALE_ASPECT;
        running.videoFilter = CRT_MASK;
        ms.open(running, saved);
        if (openDisplay(ms)) {
            ms.key(mk::RIGHT); // aspect → full は full + mask が選べないので飛ばして off
            CHECK_EQ(ms.pending().videoScale, (int)VIDEO_SCALE_OFF);
            ms.key(mk::LEFT); // off → full も飛ばして aspect
            CHECK_EQ(ms.pending().videoScale, (int)VIDEO_SCALE_ASPECT);
            CHECK_EQ(vh.calls, 2);
            moveTo(ms, "Curve");
            ms.key(mk::RIGHT);
            CHECK_EQ(ms.pending().videoFilter, (int)CRT_MASK); // 変えない
            CHECK_EQ(strcmp(ms.status(), "not available on this machine"), 0);
            CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "off"), 0);
            CHECK_EQ(vh.calls, 2);
            moveTo(ms, "Mask");
            ms.key(mk::RIGHT);
            CHECK_EQ(ms.pending().videoFilter, (int)CRT_OFF);
            moveTo(ms, "Scale");
            ms.key(mk::RIGHT); // mask がなければ full を選べる
            CHECK_EQ(ms.pending().videoScale, (int)VIDEO_SCALE_FULL);
            moveTo(ms, "Mask");
            ms.key(mk::RIGHT); // full + mask は選べない
            CHECK_EQ(ms.pending().videoFilter, (int)CRT_OFF);
            CHECK_EQ(vh.calls, 4);
        }
        vh.pi3 = false;
    }
    // モニタの枠 (Bezel)。hasBezel() が true の環境だけに出す。off → cz-600de → cz-600db、効果のビットは変えない。
    // 効果を切り替えても枠は残る。選べない枠 (絵のファイルがない) は飛ばす
    {
        struct BezelHost : VideoHost {
            bool noDe = false, noDb = false; // 絵が読めない枠
            mutable int asked = 0;            // bezelAvailable() を呼んだ回数
            bool hasBezel() const override { return true; }
            bool bezelAvailable(int f) const override {
                asked++;
                return !(noDe && (f & CRT_BEZEL_DE)) && !(noDb && (f & CRT_BEZEL_DB));
            }
        } bh;
        Menu mb(bh);
        running = Settings();
        running.videoScale = VIDEO_SCALE_INTEGER;
        running.videoFilter = CRT_SCANLINE;
        mb.open(running, saved);
        if (openDisplay(mb)) {
            static const char* const kRows[] = {"Scale", "Scanlines", "Curve", "Mask", PIX68K_ARCADE_CRT_LABEL, "Bezel", "Back"};
            for (int i = 0; i < 7; i++) {
                CHECK_EQ(strcmp(mb.currentLabel(), kRows[i]), 0);
                mb.key(mk::DOWN);
            }
            moveTo(mb, "Bezel");
            CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "off"), 0);
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_SCANLINE | CRT_BEZEL_DE));
            CHECK_EQ(bh.filter, (int)(CRT_SCANLINE | CRT_BEZEL_DE));
            CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "cz-600de"), 0);
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_SCANLINE | CRT_BEZEL_DB));
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)CRT_SCANLINE);
            mb.key(mk::LEFT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_SCANLINE | CRT_BEZEL_DB));
            // 効果を切り替えても枠は残る
            moveTo(mb, "Curve");
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_GEOM | CRT_BEZEL_DB));
            // 選べない枠は飛ばす (cz-600de → off)
            bh.noDb = true;
            moveTo(mb, "Bezel");
            mb.key(mk::LEFT); // cz-600db → cz-600de
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_GEOM | CRT_BEZEL_DE));
            mb.key(mk::RIGHT); // cz-600de → (cz-600db は選べない) → off
            CHECK_EQ(mb.pending().videoFilter, (int)CRT_GEOM);
            // 選べる枠がほかにない: 変えずに知らせる
            bh.noDb = false;
            mb.key(mk::ESC);
            CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "integer + scanline,curve"), 0);
        }
        // 枠があれば、まとめた値は拡大の代わりに枠の名前 (枠だけなら名前だけ)
        running.videoFilter = CRT_FULL | CRT_BEZEL_DE;
        mb.open(running, saved);
        if (moveTo(mb, "Display"))
            CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "cz-600de + scanline,curve,mask"), 0);
        running.videoFilter = CRT_BEZEL_DB;
        mb.open(running, saved);
        if (moveTo(mb, "Display")) CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "cz-600db"), 0);
        // 設定に枠があって絵が読めない: 枠なしで写しているので、Scale と効果は変えられ、絵が読めるかは聞かない。
        // Display の行は拡大と効果だけ
        bh.noDe = true;
        bh.pi3 = true;
        running = Settings();
        running.videoScale = VIDEO_SCALE_INTEGER;
        running.videoFilter = CRT_SCANLINE | CRT_BEZEL_DE;
        mb.open(running, saved);
        if (moveTo(mb, "Display"))
            CHECK_EQ(strcmp(mb.currentValue(buf, sizeof buf), "integer + scanline"), 0);
        if (openDisplay(mb)) {
            bh.asked = 0;
            moveTo(mb, "Scale");
            mb.key(mk::RIGHT); // integer → aspect
            CHECK_EQ(mb.pending().videoScale, (int)VIDEO_SCALE_ASPECT);
            CHECK_EQ(bh.scale, (int)VIDEO_SCALE_ASPECT);
            moveTo(mb, "Mask");
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_SCANLINE | CRT_MASK | CRT_BEZEL_DE));
            CHECK_EQ(bh.filter, (int)(CRT_SCANLINE | CRT_MASK | CRT_BEZEL_DE));
            moveTo(mb, "Scanlines");
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_MASK | CRT_BEZEL_DE));
            CHECK_EQ(bh.asked, 0);
            // Pi 3 の制限は、枠があっても今までどおり (aspect → full は mask があるので飛ばす)
            moveTo(mb, "Scale");
            mb.key(mk::RIGHT);
            CHECK_EQ(mb.pending().videoScale != (int)VIDEO_SCALE_FULL, 1);
            // Bezel を替えるときだけ聞く: cz-600de (読めない) → cz-600db
            moveTo(mb, "Bezel");
            mb.key(mk::RIGHT);
            CHECK_EQ(bh.asked > 0, 1);
            CHECK_EQ(mb.pending().videoFilter, (int)(CRT_MASK | CRT_BEZEL_DB));
            mb.key(mk::ESC);
        }
        bh.noDe = false;
        bh.pi3 = false;
        // hasBezel() が false の環境 (ホスト版) では出さず、Display の行にも枠の名前を出さない (枠なしで写している)
        running = Settings();
        running.videoScale = VIDEO_SCALE_INTEGER;
        running.videoFilter = CRT_SCANLINE | CRT_BEZEL_DB;
        ms.open(running, saved);
        if (moveTo(ms, "Display")) CHECK_EQ(strcmp(ms.currentValue(buf, sizeof buf), "integer + scanline"), 0);
        ms.open(running, saved);
        if (openDisplay(ms))
            for (int i = 0; i < 6; i++) {
                CHECK_EQ(strcmp(ms.currentLabel(), "Bezel") != 0, 1);
                ms.key(mk::DOWN);
            }
    }
    // どちらもすぐに反映する項目なので、「*」(Restart で反映) は付けない。ホスト版でも使う
    static const char* const kVideoKeys[] = {"video_scale", "video_filter"};
    for (const char* key : kVideoKeys) {
        const SettingKey* k = findSettingKey(key);
        CHECK_EQ(k != nullptr && !k->restart && k->host, 1);
    }
    // 「Save settings」は Display の項目があっても、最後から 3 つ目のまま
    running = Settings();
    ms.open(running, saved);
    ms.key(mk::END);
    ms.key(mk::UP);
    ms.key(mk::UP);
    CHECK_EQ(strcmp(ms.currentLabel(), "Save settings"), 0);
}

// Gamepad setup は hasPadSetup() のとき (ベアメタル版) だけ出し、選ぶと閉じてから始める。主のページが 32 行になり、
// 960x540 (31 行) では、選んでいる行が入るようにずらして出す
void testPadSetup() {
    printf("gamepad setup\n");
    Settings s;
    {
        FakeHost h;
        Menu m(h);
        m.open(s, s);
        int found = 0;
        for (int i = 0; i < 40; i++, m.key(mk::DOWN)) found += strcmp(m.currentLabel(), "Gamepad setup") == 0;
        CHECK_EQ(found, 0);
    }
    struct PadHost : FakeHost {
        int starts = 0;
        bool hasVideo() const override { return true; }
        bool hasMixer() const override { return true; }
        bool hasOsdBars() const override { return true; }
        bool hasPadSetup() const override { return true; }
        void startPadSetup() override { starts++; }
    } h;
    Menu m(h);
    m.open(s, s);
    // どの行を選んでいても、その行 (青) がすべての高さで見える
    static uint32_t buf[960 * 540];
    static const char* const kEnds[] = {"FD0", "Input", "Close"};
    for (const char* label : kEnds) {
        CHECK_EQ(moveTo(m, label), 1);
        for (size_t i = 0; i < sizeof buf / 4; i++) buf[i] = 0;
        m.draw(buf, 960, 960, 540);
        int sel = 0, rows = 0;
        for (int y = 0; y < 540; y++) {
            int n = 0;
            for (int x = 0; x < 960; x++) n += buf[y * 960 + x] == 0x2050b0u;
            sel += n;
            rows += n > 0;
        }
        CHECK_EQ(sel > 0, 1);
        CHECK_EQ(rows, 16); // 1 行の全体
    }
    // Gamepad setup は入力のページ (Input)にある (#526)
    CHECK_EQ(moveTo(m, "Input"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(moveTo(m, "Gamepad setup"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(h.starts, 1);
    CHECK_EQ(m.isOpen(), 0);
}

// 画面の右下の使用率のバー (osd_bars=) の項目は、hasOsdBars() のとき (ベアメタル版) だけ出す。既定は off で、
// 変えたらすぐに知らせる
void testOsdBars() {
    printf("osd_bars\n");
    CHECK_EQ(Settings().osdBars, 0);
    {
        FakeHost h;
        Menu m(h);
        Settings s;
        m.open(s, s);
        int found = 0; // ホスト版には出さない
        for (int i = 0; i < 40; i++, m.key(mk::DOWN))
            if (strcmp(m.currentLabel(), "OSD bars") == 0) found++;
        CHECK_EQ(found, 0);
    }
    struct BarsHost : FakeHost {
        int on = -1, calls = 0;
        bool hasOsdBars() const override { return true; }
        void osdBarsChanged(int v) override {
            on = v;
            calls++;
        }
    } bh;
    Menu m(bh);
    Settings running, saved;
    m.open(running, saved);
    CHECK_EQ(moveTo(m, "OSD bars"), 1);
    char v[Menu::COLS + 1];
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "off"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().osdBars, 1);
    CHECK_EQ(bh.on, 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "on"), 0);
    m.key(mk::LEFT);
    CHECK_EQ(bh.on, 0);
    CHECK_EQ(bh.calls, 2);
    // 保存してあるのは off、メニューで on にして保存せずに閉じた → 開き直すと on (いま動いている値) を出し、
    // Save settings で on を保存する
    m.key(mk::RIGHT);
    CHECK_EQ(bh.on, 1);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true); // 保存していないので尋ねる (#536)。設定メニューのキーなら、何もせずに閉じる
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    running.osdBars = bh.on; // ベアメタル版の osdBarsChanged() は、いま動いている設定を書き換える
    m.open(running, saved);
    CHECK_EQ(moveTo(m, "OSD bars"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "on"), 0);
    CHECK_EQ(moveTo(m, "Save settings"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(bh.settingsSaves, 1);
    CHECK_EQ(bh.saved.osdBars, 1);
    const SettingKey* k = findSettingKey("osd_bars");
    CHECK_EQ(k != nullptr, 1);
    if (k) {
        CHECK_EQ(k->restart, 0);
        CHECK_EQ(k->host, 0);
    }
}

// USB DAC に音を出すか (usb_audio=。#650) の項目は、hasUsbAudio() のときだけ出す。変えたらすぐに知らせ、再起動は要らない
void testUsbAudio() {
    printf("usb_audio\n");
    CHECK_EQ(Settings().usbAudio, 0);
    Settings running, saved;
    {
        FakeHost h;
        Menu m(h);
        m.open(running, saved);
        int found = 0;
        for (int i = 0; i < 40; i++, m.key(mk::DOWN)) found += strcmp(m.currentLabel(), "USB audio") == 0;
        CHECK_EQ(found, 0);
    }
    struct UsbHost : FakeHost {
        int on = -1;
        bool hasUsbAudio() const override { return true; }
        void usbAudioChanged(int v) override { on = v; }
    } uh;
    Menu m(uh);
    m.open(running, saved);
    CHECK_EQ(moveTo(m, "USB audio"), 1);
    char v[Menu::COLS + 1];
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "off"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(uh.on, 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "on"), 0);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true); // 保存していないので尋ねる
    m.key(mk::SCROLL_LOCK);
    running.usbAudio = uh.on; // ベアメタル版の usbAudioChanged() は、いま動いている設定を書き換える
    m.open(running, saved);
    CHECK_EQ(moveTo(m, "USB audio"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "on"), 0);
    CHECK_EQ(moveTo(m, "Save settings"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(uh.saved.usbAudio, 1);
    const SettingKey* k = findSettingKey("usb_audio");
    CHECK_EQ(k != nullptr && !k->restart && !k->host, 1);
    // ページに分ける並び: Sound のページの Sound mixer の次。「*」は付かず、説明が出る。使えない機種では出ない
    struct PagedUsbHost : UsbHost {
        bool usb = true;
        bool hasUsbAudio() const override { return usb; }
        bool hasMixer() const override { return true; }
        MenuLayout menuLayout() const override { return MENU_LAYOUT_PAGES; }
    } ph;
    static Menu::View view;
    for (bool usb : {true, false}) {
        ph.usb = usb;
        Menu n(ph);
        n.open(saved, saved);
        CHECK_EQ(moveTo(n, "Sound"), 1);
        n.key(mk::ENTER);
        CHECK_EQ(strcmp(n.currentLabel(), "Sound mixer"), 0);
        n.key(mk::DOWN);
        CHECK_EQ(strcmp(n.currentLabel(), usb ? "USB audio" : "MIDI board"), 0);
        if (!usb) break;
        n.key(mk::RIGHT);
        n.buildView(view);
        CHECK_EQ(ph.on, 1);
        CHECK_EQ(menuIconFor(view.rows[1].item) != MenuIcon::NONE, 1);
        // Display のページの項目は、どれもアイコンを持つ
        for (int it = Menu::I_SCALE; it <= Menu::I_DISPLAY_BACK; it++) CHECK_EQ(menuIconFor(it) != MenuIcon::NONE, 1);
        CHECK_EQ(strcmp(view.rows[1].label, "USB audio"), 0);
        CHECK_EQ(strcmp(view.rows[1].value, "on"), 0);
        CHECK_EQ(view.rows[1].adjustable && view.rows[1].selected, 1);
        CHECK_EQ(view.rows[1].changed || view.restartNeeded, 0);
        CHECK_EQ(view.help[0] != 0 && strlen(view.help) <= 36, 1);
    }
}

// 音のミキサー (#300): 「Sound mixer」のページで音源ごとの音量と全体の音量を 1dB ずつ変える。変えたらすぐに知らせ、
// Save settings で vol_*= を保存する。再起動は要らない (「*」は付かない)
void testMixer() {
    printf("sound mixer\n");
    {
        FakeHost h; // 出さない環境 (hasMixer() が false) には、項目がない
        Menu m(h);
        Settings running, saved;
        m.open(running, saved);
        int found = 0;
        for (int i = 0; i < 40; i++, m.key(mk::DOWN))
            if (strcmp(m.currentLabel(), "Sound mixer") == 0) found++;
        CHECK_EQ(found, 0);
    }
    struct MixHost : FakeHost {
        int group = -1, dB = 0, calls = 0, asked = 0;
        bool hasMixer() const override { return true; }
        void volumeChanged(int g, int v) override {
            group = g;
            dB = v;
            calls++;
        }
        bool soundInfo(SoundInfo& info) override {
            asked++;
            const int peak[Settings::VOLUMES] = {53, 7, -1, -1, 120, -1, 100};
            for (int i = 0; i < Settings::VOLUMES; i++) info.peak[i] = peak[i];
            info.clipped = 12;
            platform::copyString(info.sources, sizeof info.sources, "OPM ADPCM MIDI:MT-32");
            return true;
        }
    } mh;
    Menu m(mh);
    Settings running, saved;
    m.open(running, saved);
    char v[Menu::COLS + 1];
    CHECK_EQ(moveTo(m, "Sound mixer"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "default"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(mh.asked, 1);
    // 7 つの行と Back。最初は OPM
    CHECK_EQ(strcmp(m.currentLabel(), "OPM"), 0);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[##########...]   0 dB  53%"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(mh.group, 0);
    CHECK_EQ(mh.dB, 1);
    CHECK_EQ(m.pending().volume[0], 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[##########...]  +1 dB  53%"), 0);
    for (int i = 0; i < 20; i++) m.key(mk::RIGHT); // +12 で止まる
    CHECK_EQ(m.pending().volume[0], 12);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[#############] +12 dB  53%"), 0);
    for (int i = 0; i < 52; i++) m.key(mk::LEFT); // -40 まで
    CHECK_EQ(m.pending().volume[0], -40);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[.............] -40 dB  53%"), 0);
    m.key(mk::LEFT); // その下は無音
    CHECK_EQ(m.pending().volume[0], Settings::VOLUME_OFF);
    CHECK_EQ(mh.dB, Settings::VOLUME_OFF);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[.............]    off  53%"), 0);
    m.key(mk::LEFT); // それより下はない
    CHECK_EQ(m.pending().volume[0], Settings::VOLUME_OFF);
    m.key(mk::RIGHT); // 無音から上げると -40
    CHECK_EQ(m.pending().volume[0], -40);
    // ほかの行: つないでいない音源の最大は「-」、100% を超えたら「!」
    CHECK_EQ(moveTo(m, "Mercury PCM"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[##########...]   0 dB    -"), 0);
    CHECK_EQ(moveTo(m, "MIDI"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[##########...]   0 dB 120%!"), 0);
    m.key(mk::LEFT);
    CHECK_EQ(mh.group, 4);
    CHECK_EQ(mh.dB, -1);
    CHECK_EQ(moveTo(m, "Master"), 1);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "[##########...]   0 dB 100%"), 0);
    // 行はメニューの幅に入る。見出しの下に音源、下に止めたフレームの数
    {
        char lines[44][Menu::LINE_BYTES];
        int hl = -1;
        const int n = m.linesForTest(lines, hl);
        CHECK_EQ(n >= 12, 1);
        for (int i = 0; i < n; i++) CHECK_EQ(strlen(lines[i]) <= (size_t)Menu::COLS, 1);
        CHECK_EQ(strncmp(lines[0], "Sound mixer", 11), 0);
        CHECK_EQ(strcmp(lines[1], "OPM ADPCM MIDI:MT-32"), 0);
        CHECK_EQ(strstr(lines[n - 2], "clipped frames: 12") != nullptr, 1);
        int stars = 0;
        for (int i = 0; i < n; i++) stars += lines[i][0] == '*';
        CHECK_EQ(stars, 0); // 再起動は要らないので「*」は付かない
    }
    // Esc で主のページに戻る。主のページの行には、変えた数が出る
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(strcmp(m.currentLabel(), "Sound mixer"), 0);
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "2 changed"), 0);
    CHECK_EQ(moveTo(m, "Save settings"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(mh.settingsSaves, 1);
    CHECK_EQ(mh.saved.volume[0], -40);
    CHECK_EQ(mh.saved.volume[4], -1);
    CHECK_EQ(mh.saved.volume[6], 0);
    // 保存しないで閉じたあとに開き直すと、いま鳴っている音量 (running) を出し、そこから変える (Codex のレビュー)
    {
        Settings run2, saved2;
        run2.volume[0] = -10;
        m.close();
        m.open(run2, saved2);
        CHECK_EQ(moveTo(m, "Sound mixer"), 1);
        CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "1 changed"), 0);
        m.key(mk::ENTER);
        CHECK_EQ(strcmp(m.currentLabel(), "OPM"), 0);
        CHECK_EQ(strstr(m.currentValue(v, sizeof v), "] -10 dB") != nullptr, 1);
        m.key(mk::LEFT);
        CHECK_EQ(mh.dB, -11);
        CHECK_EQ(m.pending().volume[0], -11);
    }
}

// 画面の隅の音源の行 (#310): osdSound() はつないでいる音源だけを出し、振れ幅 (Levels::swing) がしきい値 (64) を超えた音源を
// 鳴ったとする。明るさは SoundWindow::takeUnread() (前に見てから閉じた区間) で決める
void testOsdSound() {
    printf("osd sound sources\n");
    using S = x68k::Sound;
    platform::SoundSources src;
    S::Levels lv = {};
    lv.swing[S::SWING_OPM] = 65;
    lv.swing[S::SWING_ADPCM] = 64; // ちょうどしきい値は鳴っていない
    lv.adpcm = 10000;              // 最大が大きくても、振れ幅がなければ (止まって最後の値のまま) 鳴っていない (Fable のレビュー)
    lv.swing[S::SWING_PCM] = lv.swing[S::SWING_OPN] = lv.swing[S::SWING_MIDI] = lv.swing[S::SWING_CD] = 1000; // つないでいない
    platform::OsdStats st;
    platform::osdSound(st, src, lv);
    CHECK_EQ(st.soundSources, (unsigned)(platform::OSD_SND_OPM | platform::OSD_SND_ADPCM));
    CHECK_EQ(st.soundActive, (unsigned)platform::OSD_SND_OPM);
    src.mercury = src.midi = src.cd = true;
    src.midiOut = 4;
    lv = {};
    lv.swing[S::SWING_PCM] = 100;
    lv.swing[S::SWING_MIDI] = 100;
    platform::osdSound(st, src, lv);
    CHECK_EQ(st.soundSources, (unsigned)platform::OSD_SND_ALL);
    CHECK_EQ(st.soundActive, (unsigned)(platform::OSD_SND_PCM | platform::OSD_SND_MIDI));
    CHECK_EQ(st.midiOut, 4);
    CHECK_EQ(st.midiFault, (int)platform::OSD_MIDI_OK);
    // 用意できなかったとき (#362)。いちばん長い行も 48 バイトに入る
    char line[48];
    platform::soundSourcesLine(src, line, sizeof line);
    CHECK_EQ(strcmp(line, "OPM ADPCM MERC(PCM+OPN3) MIDI:SC-55 CD"), 0);
    src.midiFault = platform::OSD_MIDI_NO_FILE;
    platform::osdSound(st, src, lv);
    CHECK_EQ(st.midiFault, (int)platform::OSD_MIDI_NO_FILE);
    platform::soundSourcesLine(src, line, sizeof line);
    CHECK_EQ(strcmp(line, "OPM ADPCM MERC(PCM+OPN3) MIDI:SC-55 (no ROM) CD"), 0);
    src.midiOut = 2; // none (鳴らさない設定) には理由を出さない
    platform::soundSourcesLine(src, line, sizeof line);
    CHECK_EQ(strcmp(line, "OPM ADPCM MERC(PCM+OPN3) MIDI:none CD"), 0);
    src.midiOut = 4;
    src.midiFault = platform::OSD_MIDI_OK;
    platform::Settings ms;
    ms.midiOut = 3;
    CHECK_EQ(platform::soundSources(ms, platform::OSD_MIDI_FAILED).midiFault, (int)platform::OSD_MIDI_FAILED);
    CHECK_EQ(platform::soundSources(ms).midiFault, (int)platform::OSD_MIDI_OK);
    lv = {};
    lv.swing[S::SWING_OPN] = 100;
    lv.swing[S::SWING_CD] = 100;
    platform::osdSound(st, src, lv);
    CHECK_EQ(st.soundActive, (unsigned)(platform::OSD_SND_OPN | platform::OSD_SND_CD));
    // lastSecond(): tick() の前は前の区間 (最初は空)、tick() のあとは閉じたばかりの区間。10 回進めると一周して空
    platform::SoundWindow w;
    S::Levels a = {};
    a.opm = 500;
    w.add(a);
    CHECK_EQ(w.lastSecond().opm, 0u);
    w.tick();
    CHECK_EQ(w.lastSecond().opm, 500u);
    S::Levels b = {};
    b.adpcm = 7;
    w.add(b); // いまの区間に入り、lastSecond() には入らない
    CHECK_EQ(w.lastSecond().adpcm, 0u);
    w.tick();
    CHECK_EQ(w.lastSecond().opm, 0u);
    CHECK_EQ(w.lastSecond().adpcm, 7u);
    // takeUnread(): 前に取ってから閉じた区間を全部合わせる (2 つ閉じていれば両方。画面の隅の 1 秒と別の時計なので取りこぼさない)。
    // 1 つも閉じていなければ前の区間
    S::Levels u = w.takeUnread();
    CHECK_EQ(u.opm, 500u);
    CHECK_EQ(u.adpcm, 7u);
    u = w.takeUnread();
    CHECK_EQ(u.opm, 0u);
    CHECK_EQ(u.adpcm, 7u); // 閉じていないので lastSecond()
    for (int i = 0; i < platform::SoundWindow::SECONDS; i++) w.tick();
    CHECK_EQ(w.lastSecond().adpcm, 0u);
    // 振れ幅も区間をまたいで合わさり、osdSound() の明るさになる: 1 つ目の区間で OPM、2 つ目で MIDI が鳴り、そのあと 1 回だけ
    // 見ると両方とも白。次に見るときに新しい区間で何も鳴っていなければ灰色
    platform::SoundWindow w2;
    w2.takeUnread();
    S::Levels c = {};
    c.swing[S::SWING_OPM] = 500;
    w2.add(c);
    w2.tick();
    S::Levels d = {};
    d.swing[S::SWING_MIDI] = 300;
    w2.add(d);
    w2.tick();
    platform::osdSound(st, src, w2.takeUnread());
    CHECK_EQ(st.soundActive, (unsigned)(platform::OSD_SND_OPM | platform::OSD_SND_MIDI));
    w2.tick();
    platform::osdSound(st, src, w2.takeUnread());
    CHECK_EQ(st.soundActive, 0u);
    // 長く見なかったあと (画面の隅を消していた間) は、新しい 2 区間だけを合わせる (Fable のレビュー): 5 区間前に鳴った OPM は
    // 白にしない
    w2.takeUnread();
    w2.add(c); // OPM
    for (int i = 0; i < 5; i++) w2.tick();
    platform::osdSound(st, src, w2.takeUnread());
    CHECK_EQ(st.soundActive, 0u);
    w2.add(c);
    w2.tick();
    w2.tick();
    platform::osdSound(st, src, w2.takeUnread()); // 2 区間前の OPM は入る
    CHECK_EQ(st.soundActive, (unsigned)platform::OSD_SND_OPM);
    w2.add(c);
    for (int i = 0; i < 3; i++) w2.tick();
    platform::osdSound(st, src, w2.takeUnread()); // 3 区間前は入らない
    CHECK_EQ(st.soundActive, 0u);
    for (int i = 0; i < 15; i++) w2.tick(); // 10 区間より長く見なかったあとも、新しい 2 区間を見る
    w2.add(c);
    w2.tick();
    platform::osdSound(st, src, w2.takeUnread());
    CHECK_EQ(st.soundActive, (unsigned)platform::OSD_SND_OPM);
}

// 16 ビットを超えたら、切り捨てで 100% になっても 101% (「!」が付く) にする (Fable のレビュー)
void testSoundPercent() {
    printf("sound percent\n");
    CHECK_EQ(platform::soundPercent(0), 0);
    CHECK_EQ(platform::soundPercent(32767), 100);
    CHECK_EQ(platform::soundPercent(32768), 101);
    CHECK_EQ(platform::soundPercent(33094), 101);
    CHECK_EQ(platform::soundPercent(40000), 122);
}

// ミキサーの画面の直近 10 秒 (platform::SoundWindow): 区間ごとの最大と止めた数を合わせ、10 区間より古いものは捨てる
void testSoundWindow() {
    printf("sound window\n");
    platform::SoundWindow w;
    x68k::Sound::Levels lv = {};
    lv.opm = 30000;
    lv.clipped = 5;
    w.add(lv);
    x68k::Sound::Levels r = w.recent();
    CHECK_EQ(r.opm, 30000u);
    CHECK_EQ(r.clipped, 5u);
    // 同じ区間にもう 1 回: 最大は大きい方、止めた数は足す
    lv.opm = 1000;
    lv.clipped = 2;
    w.add(lv);
    r = w.recent();
    CHECK_EQ(r.opm, 30000u);
    CHECK_EQ(r.clipped, 7u);
    // 9 回進めても残り、10 回目で消える
    for (int i = 0; i < 9; i++) w.tick();
    CHECK_EQ(w.recent().opm, 30000u);
    lv = {};
    lv.adpcm = 200;
    w.add(lv);
    w.tick();
    r = w.recent();
    CHECK_EQ(r.opm, 0u);
    CHECK_EQ(r.clipped, 0u);
    CHECK_EQ(r.adpcm, 200u);
    // 進めなければ (メニューを開いて止めている間)、何度見ても同じ
    CHECK_EQ(w.recent().adpcm, 200u);
    CHECK_EQ(w.recent().adpcm, 200u);

    // 進める時 (SoundRunTimer): 止めている間 (0 を渡す) は数えず、止める前後の端数はつながる (Codex のレビュー:
    // 秒の切れ目のたびにメニューを開くと、前は 1 度も進まなかった)
    platform::SoundRunTimer t;
    int ticks = 0;
    for (int i = 0; i < 16; i++) { // 0.6 秒動いて、長く止める、を 16 回 (動いたのは 9.6 秒)
        ticks += t.add(600, 1000);
        for (int k = 0; k < 5; k++) ticks += t.add(0, 1000);
    }
    CHECK_EQ(ticks, 9);
    CHECK_EQ(t.run, 600u);
    // 2 秒以上たまっていたら 1 回だけ進めて捨てる
    CHECK_EQ(t.add(5000, 1000), true);
    CHECK_EQ(t.run, 0u);
    CHECK_EQ(t.add(999, 1000), false);
    CHECK_EQ(t.add(1, 1000), true);
    // ベアメタル版 (SoundRunClock): メニューを開いている間と、閉じた回 (ステートの読み込みに 3 秒かかった) は数えない
    {
        platform::SoundRunClock c(0);
        int n = 0;
        n += c.update(600, false, 1000);   // 0.6 秒動いた
        n += c.update(700, true, 1000);    // 開いた (この回の 0.1 秒も数えない)
        n += c.update(5000, true, 1000);   // 開いている
        n += c.update(8000, false, 1000);  // 閉じた回: ステートの読み込みの 3 秒は数えない
        CHECK_EQ(n, 0);
        CHECK_EQ(c.timer.run, 600u);
        n += c.update(8300, false, 1000);  // 0.3 秒動いた (合わせて 0.9 秒)
        CHECK_EQ(n, 0);
        n += c.update(8400, false, 1000);  // 1 秒になった
        CHECK_EQ(n, 1);
    }
    // ホスト版の runFrame() の前後のサイクル数: 進んだ分を数え、戻っていたら 0
    CHECK_EQ(platform::soundCyclesElapsed(1000000, 1290000), 290000u);
    CHECK_EQ(platform::soundCyclesElapsed(1290000, 1000000), 0u);
}

// 画面の隅の数字 (osd=) の項目は、どちらの環境にも出し、開いたときはいまの値を出す。変えたらすぐに知らせる
void testOsd() {
    printf("osd\n");
    struct OsdHost : FakeHost {
        int osd = -1, calls = 0;
        void osdChanged(int v) override {
            osd = v;
            calls++;
        }
    } oh;
    Menu m(oh);
    Settings running, saved;
    running.osd = 1; // メニューで fps にしたが、保存していない
    saved.osd = 0;
    m.open(running, saved);
    if (moveTo(m, "OSD")) {
        CHECK_EQ(m.pending().osd, 1);
        char v[Menu::COLS + 1];
        CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "fps"), 0);
        // off (0) → on (2) → fps (1) → off の順に変わる
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().osd, 0);
        CHECK_EQ(oh.osd, 0);
        CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "off"), 0);
        m.key(mk::RIGHT);
        CHECK_EQ(oh.osd, 2);
        CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "on"), 0);
        m.key(mk::RIGHT);
        CHECK_EQ(oh.osd, 1);
        m.key(mk::LEFT);
        CHECK_EQ(oh.osd, 2);
        m.key(mk::LEFT);
        CHECK_EQ(oh.osd, 0);
        // 切り替えてすぐに Esc で閉じても、閉じる前に知らせてある
        m.key(mk::LEFT);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(oh.osd, 1);
        CHECK_EQ(oh.calls, 6);
    }
    const SettingKey* k = findSettingKey("osd");
    CHECK_EQ(k != nullptr, 1);
    if (k) {
        CHECK_EQ(k->restart, 0);
        CHECK_EQ(k->host, 1);
    }
    m.open(running, saved);
    m.key(mk::END);
    m.key(mk::UP);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Save settings"), 0);
}

// 拡張ボードのページに入る (主のページの「Boards」で Enter)
bool openBoards(Menu& m) {
    if (!moveTo(m, "Boards")) return false;
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "FPU board"), 0);
    return strcmp(m.currentLabel(), "FPU board") == 0;
}

// 拡張ボードの項目 (fpu_board、mercury、neptune、midi、midi_out)。主のページの「Boards」から入る別のページにある
void testBoards() {
    printf("boards\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    // 主のページには出さない
    for (int i = 0; i < 40; i++) {
        CHECK_EQ(strcmp(m.currentLabel(), "FPU board") != 0 && strcmp(m.currentLabel(), "MIDI board") != 0, 1);
        m.key(mk::DOWN);
    }
    if (!openBoards(m)) return;
    // MIDI ボードをつながないときは、MIDI の行き先を出さない (FPU board、Mercury Unit、Neptune-X、MIDI board、Back)
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Sprite RAM"), 0); // スプライトのメモリの増設 (sprite_ram=。#434)
    {
        // 主のページの Boards の行は、全部つないでも枠の幅に入る (項目の名前の欄 16 字 + 値)
        FakeHost host2;
        Menu all(host2);
        Settings full;
        full.fpuBoard = 2;
        full.mercury = full.neptune = full.midi = full.spriteRam = 1;
        all.open(full, full);
        CHECK_EQ(moveTo(all, "Boards"), 1);
        char value[Menu::LINE_BYTES];
        CHECK_EQ(strcmp(all.currentValue(value, sizeof value), "FPUx2 Mercury Neptune MIDI SPR "), 0);
        CHECK_EQ(16 + (int)strlen(value) <= Menu::COLS, 1);
    }
    CHECK_EQ(m.pending().spriteRam, 0);
    {
        char value[32];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "32KB"), 0); // 既定は改造なしの 32KB (#456)
    }
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().spriteRam, 1);
    {
        char value[32];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "64KB"), 0);
    }
    m.key(mk::ENTER);
    CHECK_EQ(m.pending().spriteRam, 0);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "MIDI board"), 0);
    m.key(mk::HOME);
    // on / off を切り替える
    static const char* const kBoards[] = {"FPU board", "Mercury Unit", "Neptune-X", "MIDI board"};
    for (const char* b : kBoards) {
        if (!moveTo(m, b)) return;
        m.key(mk::RIGHT);
    }
    CHECK_EQ(m.pending().fpuBoard, 1);
    CHECK_EQ(m.pending().mercury, 1);
    CHECK_EQ(m.pending().neptune, 1);
    CHECK_EQ(m.pending().midi, 1);
    // FPU board は off、on、2 (2 枚) の順に回る
    moveTo(m, "FPU board");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().fpuBoard, 2);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().fpuBoard, 0);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().fpuBoard, 2);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().fpuBoard, 1);
    moveTo(m, "Mercury Unit");
    m.key(mk::ENTER); // Enter でも切り替わる
    CHECK_EQ(m.pending().mercury, 0);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().mercury, 1);
    // MIDI の行き先は pix68k.cfg の選択肢の順 (sf2、uart、none、mt32、sc55、host、usb) に回る
    if (!moveTo(m, "MIDI out")) return;
    CHECK_EQ(m.pending().midiOut, 0);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().midiOut, 6); // usb (USB MIDI の機器) は要るファイルがない
    CHECK_EQ(m.status()[0], 0);
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().midiOut, 5); // host (ホスト OS の MIDI デバイス) も要るファイルがない
    CHECK_EQ(m.status()[0], 0);
    // ファイル名を書いていない行き先では、要るキーを知らせる
    m.key(mk::LEFT);
    CHECK_EQ(m.pending().midiOut, 4);
    CHECK_EQ(strcmp(m.status(), "SC-55 needs midi_sc55= in pix68k.cfg"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midiOut, 5);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midiOut, 6);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midiOut, 0);
    CHECK_EQ(strcmp(m.status(), "SoundFont needs midi_sf2= in pix68k.cfg"), 0);
    m.key(mk::RIGHT); // uart は要るファイルがないので、前の案内を消す
    CHECK_EQ(m.pending().midiOut, 1);
    CHECK_EQ(m.status()[0], 0);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midiOut, 2);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midiOut, 3);
    CHECK_EQ(strcmp(m.status(), "MT-32 needs midi_mt32_ctrl= and midi_mt32_pcm="), 0);
    // Esc で主のページの「Boards」に戻る (メニューは閉じない)。案内は残る
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(strcmp(m.currentLabel(), "Boards"), 0);
    CHECK_EQ(strcmp(m.status(), "MT-32 needs midi_mt32_ctrl= and midi_mt32_pcm="), 0);
    // 「Back」でも戻る
    m.key(mk::ENTER);
    m.key(mk::END);
    CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "Boards"), 0);
    // 68030 / 68060 でも出す
    moveTo(m, "CPU");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().cpu, 68030);
    CHECK_EQ(openBoards(m), 1);
    CHECK_EQ(moveTo(m, "MIDI out"), 1);
    m.key(mk::BACKSPACE);
    CHECK_EQ(strcmp(m.currentLabel(), "Boards"), 0);
    // Save settings と Restart に値が渡る
    moveTo(m, "Save settings");
    m.key(mk::ENTER);
    CHECK_EQ(host.settingsSaves, 1);
    CHECK_EQ(host.saved.fpuBoard, 1);
    CHECK_EQ(host.saved.mercury, 1);
    CHECK_EQ(host.saved.neptune, 1);
    CHECK_EQ(host.saved.midi, 1);
    CHECK_EQ(host.saved.midiOut, 3);
    openBoards(m);
    moveTo(m, "MIDI board");
    m.key(mk::RIGHT);
    m.key(mk::ESC);
    moveTo(m, "Restart");
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 1);
    CHECK_EQ(host.saved.midi, 0);
    CHECK_EQ(host.saved.fpuBoard, 1);
    CHECK_EQ(m.restartRequested(), 1);

    // 拡張ボードのページでも、メニューのキーはメニューを閉じる。次に開いたときは主のページ
    m.open(s, s);
    openBoards(m);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    m.open(s, s);
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0);
    // 主のページの Clock は上から 6 つ目、「Save settings」は最後から 3 つ目のまま (試験のキーの列が数えている)。
    // 「Boards」は OSD の 1 つ上 (ホスト版。tests/host/menu_test.sh が下から数える)
    for (int i = 0; i < 5; i++) m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Clock"), 0);
    m.key(mk::END);
    m.key(mk::UP);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Save settings"), 0);
    for (int i = 0; i < 5; i++) m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "OSD"), 0);
    m.key(mk::UP);
    CHECK_EQ(strcmp(m.currentLabel(), "Boards"), 0);

    // 案内が要らないときは、状態の行 (操作の説明や「settings saved」) を変えない
    Settings withSf2;
    platform::copyString(withSf2.midiSf2, sizeof withSf2.midiSf2, "gm.sf2");
    m.open(withSf2, withSf2);
    char before[Menu::COLS + 1];
    platform::copyString(before, sizeof before, m.status());
    CHECK_EQ(before[0] != 0, 1);
    openBoards(m);
    moveTo(m, "MIDI board");
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().midi, 1);
    CHECK_EQ(strcmp(m.status(), before), 0);
    moveTo(m, "MIDI out");
    m.key(mk::RIGHT); // uart
    m.key(mk::RIGHT); // none
    CHECK_EQ(m.pending().midiOut, 2);
    CHECK_EQ(strcmp(m.status(), before), 0);
    // MIDI board を on にしたあとも、主のページの OSD / Save settings に動ける
    m.key(mk::ESC);
    CHECK_EQ(moveTo(m, "OSD"), 1);
    CHECK_EQ(moveTo(m, "Save settings"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(host.saved.midi, 1);
    CHECK_EQ(host.saved.midiOut, 2);
    // Scale のある環境 (ベアメタル版) でも、Boards の下は Display、OSD
    struct ScaleHost : FakeHost {
        bool hasVideo() const override { return true; }
    } sh;
    Menu ms(sh);
    ms.open(withSf2, withSf2);
    openBoards(ms);
    moveTo(ms, "MIDI board");
    ms.key(mk::RIGHT);
    ms.key(mk::ESC);
    ms.key(mk::DOWN);
    CHECK_EQ(strcmp(ms.currentLabel(), "Display"), 0);
    ms.key(mk::DOWN);
    CHECK_EQ(strcmp(ms.currentLabel(), "OSD"), 0);
    ms.key(mk::END);
    ms.key(mk::UP);
    ms.key(mk::UP);
    CHECK_EQ(strcmp(ms.currentLabel(), "Save settings"), 0);

    // この環境で選べない行き先 (Pi 3 の sc55 と usb、ホスト版の uart と usb、ベアメタル版の host) は飛ばす。
    // 設定ファイルに書いてあった値は開いたときはそのまま
    struct NoHost : FakeHost {
        bool none = false;
        bool hasMidiOut(int out) const override { return !none && out != 1 && out != 4 && out != 5 && out != 6; }
    } nh;
    Menu mn(nh);
    Settings saved = withSf2;
    saved.midi = 1;
    saved.midiOut = 4;
    mn.open(saved, saved);
    if (!openBoards(mn) || !moveTo(mn, "MIDI out")) return;
    CHECK_EQ(mn.pending().midiOut, 4);
    mn.key(mk::RIGHT); // sc55 の次は sf2
    CHECK_EQ(mn.pending().midiOut, 0);
    mn.key(mk::RIGHT); // uart を飛ばして none
    CHECK_EQ(mn.pending().midiOut, 2);
    mn.key(mk::RIGHT);
    CHECK_EQ(mn.pending().midiOut, 3);
    mn.key(mk::RIGHT); // sc55 を飛ばして sf2
    CHECK_EQ(mn.pending().midiOut, 0);
    mn.key(mk::LEFT);
    CHECK_EQ(mn.pending().midiOut, 3);
    mn.key(mk::LEFT);
    mn.key(mk::LEFT);
    CHECK_EQ(mn.pending().midiOut, 0);
    // どれも選べなければ、値は変わらない
    nh.none = true;
    mn.key(mk::RIGHT);
    CHECK_EQ(mn.pending().midiOut, 0);
    mn.key(mk::LEFT);
    mn.key(mk::ENTER);
    CHECK_EQ(mn.pending().midiOut, 0);

    // どのキーも Restart で反映する項目 (動いている値と違えば「*」を付ける) で、ホスト版でも使う
    static const char* const kKeys[] = {"fpu_board", "mercury", "neptune", "midi", "midi_out", "sprite_ram", "joy1", "joy2"};
    for (const char* key : kKeys) {
        const SettingKey* k = findSettingKey(key);
        CHECK_EQ(k != nullptr && k->restart && k->host, 1);
    }
}

//FIT-BEGIN
// buf (w x h、下の画面は 0) に描いたメニューの中に、text を scale 倍、color で描いたものがあるか。
// メニューの中の地の色は、下の画面が 0 なら 0x101028 (draw() の暗くする式)
bool findText(const uint32_t* buf, int w, int h, const char* text, int scale, uint32_t color) {
    const int tw = (int)strlen(text) * 8 * scale, th = 16 * scale;
    if (tw > w || th > h) return false;
    static uint32_t ref[Menu::COLS * 8 * 3 * 16 * 3];
    for (int i = 0; i < tw * th; i++) ref[i] = 0x101028u;
    Menu::drawText(ref, tw, tw, th, 0, 0, text, Menu::COLS, scale, color);
    for (int y = 0; y + th <= h; y++)
        for (int x = 0; x + tw <= w; x++) {
            if (buf[y * w + x] != ref[0]) continue;
            bool same = true;
            for (int ty = 0; ty < th && same; ty++)
                same = memcmp(buf + (y + ty) * w + x, ref + ty * tw, (size_t)tw * 4) == 0;
            if (same) return true;
        }
    return false;
}

// buf (w x h、下の画面は 0) に描いたメニューの中に、升目 cells (n 桁) を scale 倍、color、cgrom で描いたものがあるか。
// findText() と同じく、1 行の左から右までが一致する所を探す
bool findCells(const uint32_t* buf, int w, int h, const uint16_t* cells, int n, int scale, uint32_t color,
               const uint8_t* cgrom, size_t cgromSize) {
    const int tw = n * 8 * scale, th = 16 * scale;
    if (tw > w || th > h) return false;
    static uint32_t ref[Menu::COLS * 8 * 3 * 16 * 3];
    for (int i = 0; i < tw * th; i++) ref[i] = 0x101028u;
    drawCells(ref, tw, tw, th, 0, 0, cells, n, scale, color, cgrom, cgromSize);
    for (int y = 0; y + th <= h; y++)
        for (int x = 0; x + tw <= w; x++) {
            bool same = true;
            for (int ty = 0; ty < th && same; ty++)
                same = memcmp(buf + (y + ty) * w + x, ref + ty * tw, (size_t)tw * 4) == 0;
            if (same) return true;
        }
    return false;
}

// 升目を作る小さな道具: ASCII の文字列、全角の区点 (count 字)、「…」を足す
struct Cells {
    uint16_t c[Menu::COLS + 2];
    int n = 0;
    Cells& ascii(const char* s) {
        while (*s) c[n++] = (uint8_t)*s++;
        return *this;
    }
    Cells& wide(uint16_t code, int count = 1) {
        for (int i = 0; i < count; i++) {
            c[n++] = code;
            c[n++] = MSG_CELL_RIGHT;
        }
        return *this;
    }
};

// 日本語のファイル名 (#275): UTF-8 の名前を切らずに行にし、全角と半角カタカナを CGROM の字で描く。桁があふれたら
// 最後を「…」にする。CGROM がなければ全角は豆腐、半角カタカナは「?」。NAME バイトに入らない名前は一覧に出さない
bool anyLineHas(Menu& m, const char* text) {
    char lines[44][Menu::LINE_BYTES];
    int hl = -1;
    const int n = m.linesForTest(lines, hl);
    for (int i = 0; i < n; i++)
        if (strstr(lines[i], text) != nullptr) return true;
    return false;
}

// 060turbo のクロックの項目: clock= の値をそのまま出す。一覧にない値 (clock=61) からは隣の一覧の値に進む。
// 古い書き方の speed060= は clock= に読み替えて出し、クロックを変えたら speed060 を 100 に戻す (保存すると speed060 の行も直る)
void testClock060() {
    printf("clock 060\n");
    const struct {
        int clock, speed;
        const char* value;
        int right, left; // RIGHT / LEFT を 1 回押したあとの clock
    } cases[] = {
        {50, 100, "50 MHz", 60, 40},
        {60, 100, "60 MHz (overclock)", 66, 50},
        {61, 100, "61 MHz (overclock)", 66, 60},
        {25, 100, "25 MHz", 33, 196},
        {196, 100, "196 MHz (overclock)", 25, 150},
        {50, 120, "60 MHz (overclock)", 66, 50},
        {75, 110, "83 MHz (overclock)", 100, 80},
    };
    for (const auto& c : cases) {
        for (int d = 0; d < 2; d++) {
            FakeHost host;
            Menu m(host);
            Settings s;
            s.cpu = 68060;
            s.clockMHz = c.clock;
            s.speed060 = c.speed;
            m.open(s, s);
            moveTo(m, "Clock");
            char v[64];
            CHECK_EQ(strcmp(m.currentValue(v, sizeof v), c.value), 0);
            m.key(d == 0 ? mk::RIGHT : mk::LEFT);
            CHECK_EQ(m.pending().clockMHz, d == 0 ? c.right : c.left);
            CHECK_EQ(m.pending().speed060, 100);
            CHECK_EQ(m.pending().effectiveClockMHz(), d == 0 ? c.right : c.left);
        }
    }
    // speed060= と max_speed_limit= を書いた cfg: クロックを変えて戻しても、上限の速さ (MHz) は変わらない。
    // 50MHz の speed060=120 (60MHz) の max_speed_limit=150 は 75MHz なので、60MHz の 125
    {
        FakeHost host;
        Menu m(host);
        Settings s;
        s.cpu = 68060;
        s.clockMHz = 50;
        s.speed060 = 120;
        s.maxSpeedLimit = 150;
        m.open(s, s);
        moveTo(m, "Clock");
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().clockMHz, 66);
        CHECK_EQ(m.pending().speed060, 100);
        CHECK_EQ(m.pending().maxSpeedLimit, 125);
        m.key(mk::LEFT);
        CHECK_EQ(m.pending().clockMHz, 60);
        CHECK_EQ(m.pending().maxSpeedLimit, 125);
        CHECK_EQ(m.pending().effectiveMaxSpeedLimit(), 125);
    }
    // 68000 のクロックを変えても speed060 と max_speed_limit はそのまま (68000 では使わない)
    {
        FakeHost host;
        Menu m(host);
        Settings s;
        s.cpu = 68000;
        s.clockMHz = 16;
        s.speed060 = 120;
        s.maxSpeedLimit = 150;
        m.open(s, s);
        moveTo(m, "Clock");
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().clockMHz, 24);
        CHECK_EQ(m.pending().speed060, 120);
        CHECK_EQ(m.pending().maxSpeedLimit, 150);
    }
}

// 保存と再起動の確かめ (#536): 閉じようとしたとき、「*」の変更や保存していない変更が残っていれば尋ねる
void testLeavePrompt() {
    printf("leave prompt\n");
    struct Host : FakeHost {
        bool hasVideo() const override { return true; }
        bool hasMixer() const override { return true; }
    };
    // 何も変えていなければ、尋ねずに閉じる (Esc、Close、設定メニューのキー)
    {
        Host host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
        m.open(s, s);
        moveTo(m, "Close");
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 0);
        m.open(s, s);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.isOpen(), 0);
    }
    // ベアメタル版: RAM を変えて Esc → Enter 1 回で保存して再起動する
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        CHECK_EQ(strcmp(m.status(), "* changed: choose Save and restart to apply"), 0);
        CHECK_EQ(anyLineHas(m, " Save and restart"), true); // 主のページの Restart の出し方も変わる
        // 元に戻すと、案内も消える
        m.key(mk::LEFT);
        CHECK_EQ(m.status()[0], 0);
        CHECK_EQ(anyLineHas(m, " Save and restart"), false);
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 1);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changes marked * need a restart"), true);
        CHECK_EQ(strcmp(m.currentLabel(), "Save and restart"), 0);
        // Esc と Back は元のページに戻る
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), false);
        CHECK_EQ(m.isOpen(), 1);
        CHECK_EQ(strcmp(m.currentLabel(), "RAM"), 0);
        m.key(mk::ESC);
        m.key(mk::UP);
        CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0);
        m.key(mk::ENTER);
        CHECK_EQ(m.inLeavePrompt(), false);
        CHECK_EQ(m.isOpen(), 1);
        // Close の項目でも尋ねる
        moveTo(m, "Close");
        m.key(mk::ENTER);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::DOWN);
        CHECK_EQ(strcmp(m.currentLabel(), "Close without saving"), 0);
        m.key(mk::UP);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 1);
        CHECK_EQ(host.saved.ramMB, m.pending().ramMB);
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(m.restartRequested(), true);
    }
    // 保存してから閉じる: 尋ねるが、2 行目は「次の再起動で反映」になる。開き直したあと (何も変えていない) は尋ねない
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        CHECK_EQ(strcmp(m.status(), "settings saved; * applied after a restart"), 0);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::DOWN);
        CHECK_EQ(strcmp(m.currentLabel(), "Close (applied after the next restart)"), 0);
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(host.restarts, 0);
        m.open(s, host.saved);
        CHECK_EQ(anyLineHas(m, "* = applied after Restart"), true);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
        // 開き直して別の項目を変えたら、また尋ねる
        m.open(s, host.saved);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::SCROLL_LOCK); // 設定メニューのキー: 何もせずに閉じる
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(host.restarts, 0);
        CHECK_EQ(host.settingsSaves, 1);
    }
    // ホスト版 (Restart は保存しない): 項目の名前は Restart のまま。
    {
        Host host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        CHECK_EQ(strcmp(m.status(), "* changed: choose Restart to apply"), 0);
        CHECK_EQ(anyLineHas(m, " Save and restart"), false);
        // 閉じるときは、再起動は勧めず (ホスト版の Restart は書き戻していないディスクを確かめずに捨てる)、保存だけ尋ねる
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changed settings are not saved"), true);
        CHECK_EQ(strcmp(m.currentLabel(), "Save settings and close"), 0);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        CHECK_EQ(host.settingsSaves, 1);
        CHECK_EQ(m.isOpen(), 0);
    }
    // 拡張ボードのページから設定メニューのキーで閉じるときも尋ね、Back でそのページに戻る
    {
        Host host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        openBoards(m);
        moveTo(m, "MIDI board");
        m.key(mk::RIGHT);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::ESC);
        CHECK_EQ(strcmp(m.currentLabel(), "MIDI board"), 0);
        // ファイルの一覧からも
        m.key(mk::ESC);
        moveTo(m, "FD0");
        m.key(mk::ENTER);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::DOWN);
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 0);
    }
    // ディスクを書き戻せないとき: 断られたら確かめに残り、もう一度 Enter で進む
    {
        Host host;
        host.cannotWrite = true;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(strcmp(m.status(), "cannot write back"), 0);
        CHECK_EQ(anyLineHas(m, "cannot write back"), true);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 1);
        CHECK_EQ(host.discarded, 1);
        CHECK_EQ(m.isOpen(), 0);
    }
    // すぐ反映される設定 (音量) を変えて閉じる: 保存するかを尋ねる
    {
        Host host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::LEFT);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changed settings are not saved"), true);
        CHECK_EQ(strcmp(m.currentLabel(), "Save settings and close"), 0);
        // 保存できなければ、理由を出して残る
        host.cannotSave = true;
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 1);
        CHECK_EQ(strcmp(m.status(), "cannot write pix68k.cfg"), 0);
        host.cannotSave = false;
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(host.settingsSaves, 1);
        CHECK_EQ(host.saved.volume[0], m.pending().volume[0]);
        CHECK_EQ(host.restarts, 0);
        // Save settings のあとは尋ねない
        m.open(s, s);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::LEFT);
        m.key(mk::ESC);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
        // 保存したあとで、開いたときの値に戻した: 保存してある値と違うので尋ねる
        m.open(s, s);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::LEFT);
        m.key(mk::ESC);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().volume[0], s.volume[0]);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::SCROLL_LOCK);
        // 「settings saved; disks not written」は、値を変えないキーでは消さない
        host.saveWarns = true;
        m.open(s, s);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        m.key(mk::RIGHT);
        CHECK_EQ(strcmp(m.status(), "settings saved; disks not written"), 0);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
    }
    // 主のページの Restart で断られたあと、Esc で確かめを出す: 断りの文は消えているので、Enter 1 回では書き戻さずに進まない
    {
        Host host;
        host.cannotWrite = true;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        moveTo(m, "Restart");
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        CHECK_EQ(strcmp(m.status(), "cannot write back"), 0);
        // 主のページの Restart で断られたあとでファイルの一覧を開き、Esc か ← で戻ったとき (断りの文が消える) も、数え直す
        m.key(mk::ESC);
        const uint8_t kBack[2] = {mk::ESC, mk::LEFT};
        for (const uint8_t back : kBack) {
            moveTo(m, "Restart");
            m.key(mk::ENTER);
            CHECK_EQ(host.restarts, 0);
            CHECK_EQ(strcmp(m.status(), "cannot write back"), 0);
            moveTo(m, "FD0");
            m.key(mk::ENTER);
            m.key(back);
            CHECK_EQ(m.status()[0], 0);
        }
        moveTo(m, "Restart");
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        m.key(mk::ESC);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        // 確かめで断られたあと、戻って出し直したときも同じ
        m.key(mk::ESC);
        CHECK_EQ(m.status()[0], 0);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 0);
        CHECK_EQ(host.discarded, 0);
        m.key(mk::DOWN); // カーソルを動かすのは数えない
        m.key(mk::UP);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 1);
        CHECK_EQ(host.discarded, 1);
    }
    // 保存したあとで元の値に戻した: 「*」はないが、保存してある値と違うので、保存するかを尋ねる
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        CHECK_EQ(host.saved.ramMB != s.ramMB, true);
        moveTo(m, "RAM");
        m.key(mk::LEFT);
        CHECK_EQ(m.pending().ramMB, s.ramMB);
        CHECK_EQ(m.status()[0], 0); // 「settings saved...」は残さない
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changed settings are not saved"), true);
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 0);
        CHECK_EQ(host.saved.ramMB, s.ramMB);
        CHECK_EQ(host.restarts, 0);
        // 保存のあとでまた変えたら、「settings saved」の文は残さない
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        CHECK_EQ(strcmp(m.status(), "* changed: choose Save and restart to apply"), 0);
    }
    // 保存してあって再起動を待っている変更がある。CD を入れ替えただけ (すぐ反映される) なら尋ねない
    {
        Host host;
        host.cdResult = 1;
        Menu m(host);
        Settings s, saved;
        saved.ramMB = 8;
        m.open(s, saved);
        moveTo(m, "CD-ROM");
        m.key(mk::ENTER);
        m.key(mk::DOWN);
        m.key(mk::ENTER);
        CHECK_EQ(host.cdChanges, 1);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
    }
    // 保存してあって再起動を待っている値 (4MB) がある。別の値にして保存し、開いたときの値に戻した: 動いている値とも
    // 保存してある値とも違うので、保存と再起動を尋ねる。保存済みの「*」に、保存していない音量の変更が混ざったら、
    // 2 行目は「Close without saving」
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings running, saved;
        running.ramMB = 2;
        saved.ramMB = 4;
        m.open(running, saved);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        const int other = m.pending().ramMB;
        CHECK_EQ(other != 4, true);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        m.key(mk::DOWN);
        CHECK_EQ(strcmp(m.currentLabel(), "Close (applied after the next restart)"), 0);
        m.key(mk::ESC);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::LEFT);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(anyLineHas(m, "Changes marked * need a restart"), true);
        m.key(mk::DOWN);
        CHECK_EQ(strcmp(m.currentLabel(), "Close without saving"), 0);
        m.key(mk::ESC);
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        moveTo(m, "RAM");
        m.key(mk::LEFT);
        CHECK_EQ(m.pending().ramMB, 4);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changes marked * need a restart"), true);
        CHECK_EQ(strcmp(m.currentLabel(), "Save and restart"), 0);
        m.key(mk::ENTER);
        CHECK_EQ(host.restarts, 1);
        CHECK_EQ(host.saved.ramMB, 4);
    }
    // 68060 のローカルメモリ (書いていなければ 128MB) を 128 → 別の値 → 128 と動かした: 実際の値は変わっていないので、
    // 前から再起動を待っている RAM の変更を巻き込んで再起動を勧めないし、保存も尋ねない
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings running, saved;
        running.cpu = saved.cpu = 68060;
        saved.ramMB = running.ramMB == 12 ? 8 : 12;
        m.open(running, saved);
        if (moveTo(m, "Local memory")) {
            m.key(mk::RIGHT);
            CHECK_EQ(m.pending().localMemMB != 128, true);
            m.key(mk::LEFT);
            CHECK_EQ(m.pending().localMemMB, 128);
            m.key(mk::ESC);
            CHECK_EQ(m.isOpen(), 0);
        } else {
            CHECK_EQ(1, 0);
        }
        // クロックも同じ: 68030 で動いていて、68060 にして保存してある (clock は書いていない = 68060 では 50MHz)。
        // 50 → 別の値 → 50 と動かしても尋ねない。別の値のまま閉じれば、保存と再起動を尋ねる
        Settings r30, s60;
        r30.cpu = 68030;
        s60.cpu = 68060;
        m.open(r30, s60);
        if (moveTo(m, "Clock")) {
            const int mhz = m.pending().effectiveClockMHz();
            m.key(mk::RIGHT);
            CHECK_EQ(m.pending().effectiveClockMHz() != mhz, true);
            m.key(mk::LEFT);
            CHECK_EQ(m.pending().effectiveClockMHz(), mhz);
            m.key(mk::ESC);
            CHECK_EQ(m.isOpen(), 0);
            m.open(r30, s60);
            moveTo(m, "Clock");
            m.key(mk::RIGHT);
            m.key(mk::ESC);
            CHECK_EQ(m.inLeavePrompt(), true);
            CHECK_EQ(strcmp(m.currentLabel(), "Save and restart"), 0);
            m.key(mk::SCROLL_LOCK);
        } else {
            CHECK_EQ(1, 0);
        }
    }
    // 保存したあとで拡張ボードのページの項目を変えて戻ったら、「settings saved...」は残さない
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "RAM");
        m.key(mk::RIGHT);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        openBoards(m); // 見て戻るだけなら、そのまま
        m.key(mk::ESC);
        CHECK_EQ(strcmp(m.status(), "settings saved; * applied after a restart"), 0);
        openBoards(m);
        moveTo(m, "FPU board");
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        CHECK_EQ(strcmp(m.status(), "* changed: choose Save and restart to apply"), 0);
        m.key(mk::SCROLL_LOCK);
        m.key(mk::SCROLL_LOCK);
    }
    // CD-ROM 装置をつないでいないときの CD の設定は「*」の変更。保存したあとで外したら、保存するかを尋ねる
    {
        Host host;
        host.savesOnRestart = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "CD-ROM");
        m.key(mk::ENTER);
        m.key(mk::DOWN);
        m.key(mk::ENTER);
        CHECK_EQ(m.pending().cd[0] != 0, true);
        // 選んだ直後に閉じようとしたら、出ていた知らせは確かめの下にも出す
        CHECK_EQ(strcmp(m.status(), "CD-ROM needs scsi_ex=on or X68030"), 0);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "CD-ROM needs scsi_ex=on or X68030"), true);
        m.key(mk::ESC);
        // 主のページの Close でも同じ (何もせずに確かめから戻っただけなら、知らせは残っている)
        CHECK_EQ(strcmp(m.status(), "CD-ROM needs scsi_ex=on or X68030"), 0);
        moveTo(m, "Close");
        m.key(mk::ENTER);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "CD-ROM needs scsi_ex=on or X68030"), true);
        CHECK_EQ(strcmp(m.currentLabel(), "Back"), 0); // 再起動しても使えないので、再起動は勧めない
        m.key(mk::ESC);
        moveTo(m, "Save settings");
        m.key(mk::ENTER);
        // 保存の結果も「再起動で反映」とは言わない。閉じるときの 2 行目も
        CHECK_EQ(strcmp(m.status(), "settings saved; CD-ROM needs scsi_ex=on or 68030"), 0);
        m.key(mk::ESC);
        CHECK_EQ(anyLineHas(m, "CD-ROM needs scsi_ex=on or 68030"), true);
        m.key(mk::UP);
        CHECK_EQ(strcmp(m.currentLabel(), "Close (saved)"), 0);
        m.key(mk::ESC);
        moveTo(m, "CD-ROM");
        m.key(mk::ENTER);
        m.key(mk::UP);
        m.key(mk::ENTER);
        CHECK_EQ(m.pending().cd[0], 0);
        m.key(mk::ESC);
        CHECK_EQ(m.inLeavePrompt(), true);
        CHECK_EQ(anyLineHas(m, "Changed settings are not saved"), true);
        m.key(mk::SCROLL_LOCK);
    }
    // すぐ反映される設定を変えて、保存せずに閉じた。開き直しただけでは尋ねない。保存してある値に戻しても尋ねない
    {
        Host host;
        Menu m(host);
        Settings saved, running;
        running.volume[0] = saved.volume[0] - 1; // 前に変えて、保存せずに閉じた
        m.open(running, saved);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
        m.open(running, saved);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::RIGHT);
        CHECK_EQ(m.pending().volume[0], saved.volume[0]);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.isOpen(), 0);
        // さらに変えたら尋ねる
        running.volume[0] = saved.volume[0];
        m.open(running, saved);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::RIGHT);
        m.key(mk::SCROLL_LOCK);
        CHECK_EQ(m.inLeavePrompt(), true);
        // ホスト版は、保存できたら「settings saved」と返す: そのまま閉じる
        host.saveSaysSaved = true;
        m.key(mk::ENTER);
        CHECK_EQ(host.settingsSaves, 1);
        CHECK_EQ(m.isOpen(), 0);
    }
    // 保存して閉じる: 保存はできたが知らせがあるときは、閉じずに元のページに出す
    {
        Host host;
        host.saveWarns = true;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "Sound mixer");
        m.key(mk::ENTER);
        m.key(mk::LEFT);
        m.key(mk::SCROLL_LOCK);
        m.key(mk::ENTER);
        CHECK_EQ(host.settingsSaves, 1);
        CHECK_EQ(m.isOpen(), 1);
        CHECK_EQ(m.inLeavePrompt(), false);
        CHECK_EQ(strcmp(m.status(), "settings saved; disks not written"), 0);
        m.key(mk::SCROLL_LOCK); // もう保存してあるので、尋ねずに閉じる
        CHECK_EQ(m.isOpen(), 0);
    }
    // FD を入れ替えただけでは尋ねない
    {
        Host host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        moveTo(m, "FD0");
        m.key(mk::ENTER);
        m.key(mk::DOWN);
        m.key(mk::ENTER);
        m.key(mk::ESC);
        CHECK_EQ(m.isOpen(), 0);
    }
}

void testJapaneseNames() {
    printf("japanese names\n");
    // 「あ」20 字と .XDF (64 バイト。前は 1 行 48 バイトで切れていた。先頭の空白と合わせて 45 桁で入る)、
    // 「あ」25 字と .XDF (先頭の空白と合わせて 55 桁で、48 桁に入らない)、半角カタカナ、長すぎる名前 (100 バイト)
    static char kLong[128], kWide[80], kOver[96];
    kLong[0] = kWide[0] = kOver[0] = 0;
    for (int i = 0; i < 32; i++) strcat(kLong, "あ");
    strcat(kLong, ".XDF");
    for (int i = 0; i < 20; i++) strcat(kWide, "あ");
    strcat(kWide, ".XDF");
    for (int i = 0; i < 25; i++) strcat(kOver, "あ");
    strcat(kOver, ".XDF");
    static const char kKana[] = "\xef\xbd\xb8\xef\xbe\x9e\xef\xbe\x97.XDF"; // ｸﾞﾗ.XDF
    struct JaHost : FakeHost {
        bool listFiles(MenuFileKind, const char*, MenuFileList& list) override {
            list.add(kWide);
            list.add(kOver);
            list.add(kKana);
            list.add(kLong);
            return true;
        }
    } host;
    MenuFileList l;
    host.listFiles(MenuFileKind::FLOPPY, "", l);
    CHECK_EQ(l.count(), 3); // 長すぎる名前は出さない
    // 95 バイトの名前は出し、96 バイトの名前は出さない
    char n95[100], n96[100];
    memset(n95, 'a', 91);
    memcpy(n95 + 91, ".XDF", 5);
    memset(n96, 'a', 92);
    memcpy(n96 + 92, ".XDF", 5);
    CHECK_EQ(strlen(n95), 95u);
    MenuFileList edge;
    edge.add(n95);
    edge.add(n96);
    CHECK_EQ(edge.count(), 1);
    CHECK_EQ(strcmp(edge.name(0), n95), 0);
    // 日本語の名前は英数字の名前のあとに並ぶ
    MenuFileList order;
    order.add(kWide);
    order.add("ZZZ.XDF");
    CHECK_EQ(strcmp(order.name(0), "ZZZ.XDF"), 0);

    Menu m(host);
    Settings s;
    m.open(s, s);
    moveTo(m, "FD0");
    m.key(menu_key::ENTER);
    CHECK_EQ(m.inFileList(), 1);
    // 字形を見分けられるようにした CGROM:「あ」(0x2422) は縞、「…」(0x2144) は塗りつぶし、ｸ ﾞ ﾗ は別の縞
    static uint8_t cg[x68k::Machine::CG_SIZE];
    memset(cg, 0, sizeof cg);
    memset(cg + cgromFont16Offset(0x2422), 0xaa, 32);
    memset(cg + cgromFont16Offset(MSG_JIS_ELLIPSIS), 0xff, 32);
    static const int kKanaCodes[] = {0xb8, 0xde, 0xd7};
    for (int k : kKanaCodes) memset(cg + CGROM_FONT8X16 + k * 16, 0x55, 16);
    static uint32_t buf[768 * 512];
    memset(buf, 0, sizeof buf);
    m.draw(buf, 768, 768, 512, 0, cg, sizeof cg);
    const uint32_t white = 0xffffffu;
    // 「あ」20 字の行は、最後の .XDF まで 1 行に描かれている
    Cells wide;
    wide.ascii(" ").wide(0x2422, 20).ascii(".XDF");
    CHECK_EQ(findCells(buf, 768, 512, wide.c, wide.n, 1, white, cg, sizeof cg), 1);
    // 「あ」25 字の行は 48 桁に入らないので、「あ」22 字のあとを「…」にする (全角の途中で切らない)
    Cells over;
    over.ascii(" ").wide(0x2422, 22).wide(MSG_JIS_ELLIPSIS);
    CHECK_EQ(findCells(buf, 768, 512, over.c, over.n, 1, white, cg, sizeof cg), 1);
    // 半角カタカナの行
    Cells kana;
    kana.ascii(" ");
    kana.c[kana.n++] = 0xb8;
    kana.c[kana.n++] = 0xde;
    kana.c[kana.n++] = 0xd7;
    kana.ascii(".XDF");
    CHECK_EQ(findCells(buf, 768, 512, kana.c, kana.n, 1, white, cg, sizeof cg), 1);

    // CGROM がなければ、全角は豆腐 (「…」は点 3 つ)、半角カタカナは「?」
    memset(buf, 0, sizeof buf);
    m.draw(buf, 768, 768, 512, 0, nullptr, 0);
    Cells tofu;
    tofu.ascii(" ").wide(MSG_CELL_TOFU, 20).ascii(".XDF");
    CHECK_EQ(findCells(buf, 768, 512, tofu.c, tofu.n, 1, white, nullptr, 0), 1);
    Cells tofuOver;
    tofuOver.ascii(" ").wide(MSG_CELL_TOFU, 22).wide(MSG_JIS_ELLIPSIS);
    CHECK_EQ(findCells(buf, 768, 512, tofuOver.c, tofuOver.n, 1, white, nullptr, 0), 1);
    CHECK_EQ(findText(buf, 768, 512, " ???.XDF", 1, white), 1);

    // 選ぶと、切れていない名前で入れる (一覧は [Eject]、「あ」20 字、「あ」25 字、ｸﾞﾗ.XDF の順)
    m.key(menu_key::DOWN);
    m.key(menu_key::ENTER);
    CHECK_EQ(strcmp(host.disk[0], kWide), 0);
    m.key(menu_key::ENTER);
    m.key(menu_key::DOWN); // 今の「あ」20 字から 1 つ下
    m.key(menu_key::ENTER);
    CHECK_EQ(strcmp(host.disk[0], kOver), 0);
}

// 768x512 (ホスト版がメニューを描く大きさ) では、どの項目を選んでいても、下の「*」の説明と状態の行が描かれる。
// 1920x1080 では文字が 2 倍のまま。68000 / 68030 / 68060 を、Scale の項目のある環境 (ベアメタル版) とない環境
// (ホスト版) で見る。MIDI board を on にした場合 (前の版では MIDI out の行が増えた) も見る
void testFit() {
    printf("fit\n");
    static const char kStatus[] = "Arrows: select/change  Enter: OK  Esc: close";
    static const char kLegend[] = "* = applied after Restart";
    static const char kTitle[] = "pix68k menu  (X68000 is paused)";
    static uint32_t buf[1920 * 1080];
    struct FitHost : FakeHost {
        bool scale = false;
        bool hasVideo() const override { return scale; }
    } host;
    static const int kCpus[] = {68000, 68030, 68060};
    for (int cpu : kCpus)
        for (int withScale = 0; withScale < 2; withScale++)
            for (int midi = 0; midi < 2; midi++) {
                host.scale = withScale != 0;
                Menu m(host);
                Settings running, saved;
                running.cpu = saved.cpu = cpu;
                saved.ramMB = 8; // 動いている値と違う (「*」の説明が出る)
                saved.midi = midi;
                m.open(running, saved);
                // 一番下の項目 (Close) に行くまで、項目を 1 つずつ選んで描く
                int missingStatus = 0, missingLegend = 0, items = 0;
                for (int i = 0; i < 60; i++) {
                    memset(buf, 0, (size_t)768 * 512 * 4);
                    m.draw(buf, 768, 768, 512);
                    if (!findText(buf, 768, 512, kStatus, 1, 0xffffffu)) missingStatus++;
                    if (!findText(buf, 768, 512, kLegend, 1, 0xffffffu)) missingLegend++;
                    items++;
                    if (strcmp(m.currentLabel(), "Close") == 0) break;
                    m.key(mk::DOWN);
                }
                if (missingStatus || missingLegend)
                    printf("  cpu %d scale %d midi %d: %d items, status missing %d, legend missing %d\n", cpu, withScale,
                           midi, items, missingStatus, missingLegend);
                CHECK_EQ(missingStatus, 0);
                CHECK_EQ(missingLegend, 0);
                // 1920x1080 では 2 倍 (見出しは 0xffe080)。一番下と一番上の項目を選んで見る
                for (int k = 0; k < 2; k++) {
                    memset(buf, 0, sizeof buf);
                    m.draw(buf, 1920, 1920, 1080);
                    CHECK_EQ(findText(buf, 1920, 1080, kTitle, 2, 0xffe080u), 1);
                    CHECK_EQ(findText(buf, 1920, 1080, kStatus, 2, 0xffffffu), 1);
                    CHECK_EQ(findText(buf, 1920, 1080, kLegend, 2, 0xffffffu), 1);
                    m.key(mk::HOME);
                }
            }
}
//FIT-END

// 主のページの項目の数と、拡張ボードのページ。項目は 68000 のベアメタル版が一番多く 26 (768x512 に出せるのは 30 行で、
// 見出し、空行、「*」の説明、状態の 4 行を足すとちょうど入る)
void testFitPages() {
    printf("fit pages\n");
    static uint32_t buf[768 * 512];
    struct FitHost : FakeHost {
        bool scale = false;
        bool hasVideo() const override { return scale; }
    } host;
    static const int kCpus[] = {68000, 68030, 68060};
    for (int cpu : kCpus)
        for (int withScale = 0; withScale < 2; withScale++) {
            host.scale = withScale != 0;
            Menu m(host);
            Settings running, saved;
            running.cpu = saved.cpu = cpu;
            saved.midi = 1; // 拡張ボードのページの項目が一番多い (「*」の説明も出る)
            m.open(running, saved);
            m.key(mk::END);
            int items = 1;
            while (strcmp(m.currentLabel(), "FD0") != 0 && items < 60) {
                m.key(mk::UP);
                items++;
            }
            CHECK_EQ(items, (cpu == 68030 ? 25 : 26) + withScale); // クロックの項目は 68000 と 68060。Input (#526) で 1 行増えた
            // 拡張ボードのページ: 7 項目。どれを選んでも、見出し、「*」の説明、状態が描かれる
            if (!openBoards(m)) continue;
            int boards = 0;
            for (int i = 0; i < 10; i++) {
                memset(buf, 0, sizeof buf);
                m.draw(buf, 768, 768, 512);
                CHECK_EQ(findText(buf, 768, 512, "Expansion boards  (Esc: back)", 1, 0xffe080u), 1);
                CHECK_EQ(findText(buf, 768, 512, "* = applied after Restart", 1, 0xffffffu), 1);
                // 拡張ボードのページでは Esc は戻るなので、操作の説明も「Esc: back」
                CHECK_EQ(findText(buf, 768, 512, Menu::HELP_BOARDS, 1, 0xffffffu), 1);
                CHECK_EQ(findText(buf, 768, 512, Menu::HELP, 1, 0xffffffu), 0);
                boards++;
                if (strcmp(m.currentLabel(), "Back") == 0) break;
                m.key(mk::DOWN);
            }
            CHECK_EQ(boards, 7);
        }
}

// 主のページの「Boards」の行: 値はつなぐボードの名前 (なければ (none))。ボードだけを変えても、「Boards」の行に「*」が
// 付き、下に「*」の説明が出る。68000 / 68030 / 68060 で見る
// 項目の行の文字列 (「*」か空白と名前を 16 文字に詰め、値を続ける。Menu::buildLines() と同じ)
const char* row(const char* label, const char* value) {
    static char b[Menu::COLS + 1];
    snprintf(b, sizeof b, "%-16s%s", label, value);
    return b;
}

void testBoardsMainRow() {
    printf("boards row on the main page\n");
    static uint32_t buf[768 * 512];
    static const int kCpus[] = {68000, 68030, 68060};
    for (int cpu : kCpus) {
        FakeHost host;
        Menu m(host);
        Settings s;
        s.cpu = cpu;
        m.open(s, s);
        if (!moveTo(m, "Boards")) return;
        memset(buf, 0, sizeof buf);
        m.draw(buf, 768, 768, 512);
        CHECK_EQ(findText(buf, 768, 512, "* = applied after Restart", 1, 0xffffffu), 0);
        m.key(mk::DOWN); // 選んでいる行は地の色が違うので、「Boards」から外して描く
        memset(buf, 0, sizeof buf);
        m.draw(buf, 768, 768, 512);
        CHECK_EQ(findText(buf, 768, 512, row(" Boards", "(none)"), 1, 0xffffffu), 1);
        m.key(mk::UP);
        // FPU board と MIDI board だけを on にする
        openBoards(m);
        moveTo(m, "FPU board");
        m.key(mk::RIGHT);
        moveTo(m, "MIDI board");
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        CHECK_EQ(strcmp(m.currentLabel(), "Boards"), 0);
        m.key(mk::DOWN);
        memset(buf, 0, sizeof buf);
        m.draw(buf, 768, 768, 512);
        CHECK_EQ(findText(buf, 768, 512, row("*Boards", "FPU MIDI"), 1, 0xffffffu), 1);
        CHECK_EQ(findText(buf, 768, 512, "* = applied after Restart", 1, 0xffffffu), 1);
        // 4 つともつなぐと、名前を全部並べる
        m.key(mk::UP);
        openBoards(m);
        moveTo(m, "Mercury Unit");
        m.key(mk::RIGHT);
        moveTo(m, "Neptune-X");
        m.key(mk::RIGHT);
        m.key(mk::ESC);
        m.key(mk::DOWN);
        memset(buf, 0, sizeof buf);
        m.draw(buf, 768, 768, 512);
        CHECK_EQ(findText(buf, 768, 512, row("*Boards", "FPU Mercury Neptune MIDI"), 1, 0xffffffu), 1);
        // 元に戻すと「*」も説明も消える
        m.key(mk::UP);
        openBoards(m);
        static const char* const kAll[] = {"FPU board", "Mercury Unit", "Neptune-X", "MIDI board"};
        for (const char* b : kAll) {
            moveTo(m, b);
            m.key(mk::LEFT);
        }
        m.key(mk::ESC);
        m.key(mk::DOWN);
        memset(buf, 0, sizeof buf);
        m.draw(buf, 768, 768, 512);
        CHECK_EQ(findText(buf, 768, 512, row(" Boards", "(none)"), 1, 0xffffffu), 1);
        CHECK_EQ(findText(buf, 768, 512, "* = applied after Restart", 1, 0xffffffu), 0);
    }
}

// 高さ 480 のフレームバッファ (640x480、720x480) では主のページの行 (68000 のベアメタル版で 30 行) が入りきらない
// (28 行)。どの項目を選んでいても、選んでいる項目、「*」の説明、状態の行が描かれる
void testFit480() {
    printf("fit 480\n");
    static uint32_t buf[720 * 480];
    struct FitHost : FakeHost {
        bool hasVideo() const override { return true; }
    } host;
    static const int kWidths[] = {640, 720};
    static const int kCpus[] = {68000, 68030, 68060};
    // real = 1: 「Save FD0 image」「Save FD1 image」の 2 行が増えたとき (USB-FDD から読んだディスクが入っている)
    for (int real = 0; real < 2; real++)
    for (int w : kWidths)
        for (int cpu : kCpus) {
            host.realFloppy[0] = host.realFloppy[1] = real != 0;
            Menu m(host);
            Settings running, saved;
            running.cpu = saved.cpu = cpu;
            saved.ramMB = 8; // 「*」の説明を出す
            m.open(running, saved);
            int missing = 0, items = 0;
            for (int i = 0; i < 60; i++) {
                memset(buf, 0, sizeof buf);
                m.draw(buf, w, w, 480);
                if (!findText(buf, w, 480, Menu::HELP, 1, 0xffffffu)) missing++;
                if (!findText(buf, w, 480, "* = applied after Restart", 1, 0xffffffu)) missing++;
                items++;
                if (strcmp(m.currentLabel(), "Close") == 0) break;
                m.key(mk::DOWN);
            }
            // 一番下の項目 (Close) を選んでいても、選んでいる行が出る (地の色 0x2050b0 の行がある)
            bool sel = false;
            for (int i = 0; i < w * 480 && !sel; i++) sel = buf[i] == 0x2050b0u;
            if (missing) printf("  %dx480 cpu %d: %d items, %d missing\n", w, cpu, items, missing);
            CHECK_EQ(missing, 0);
            CHECK_EQ(sel, true);
            // 一番上 (FD0) に戻すと見出しも出る
            m.key(mk::HOME);
            memset(buf, 0, sizeof buf);
            m.draw(buf, w, w, 480);
            CHECK_EQ(findText(buf, w, 480, "pix68k menu  (X68000 is paused)", 1, 0xffe080u), 1);
            CHECK_EQ(findText(buf, w, 480, Menu::HELP, 1, 0xffffffu), 1);
        }
}

// 文字の倍率はページを移っても変わらない (主のページの行の数で決める)。1920x1080 では、主のページ (30 行前後) が 2 倍
// なので、行の少ない拡張ボードのページとファイルの一覧も 2 倍
void testScalePages() {
    printf("scale pages\n");
    static uint32_t buf[1920 * 1080];
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    memset(buf, 0, sizeof buf);
    m.draw(buf, 1920, 1920, 1080);
    CHECK_EQ(findText(buf, 1920, 1080, "pix68k menu  (X68000 is paused)", 2, 0xffe080u), 1);
    openBoards(m);
    memset(buf, 0, sizeof buf);
    m.draw(buf, 1920, 1920, 1080);
    CHECK_EQ(findText(buf, 1920, 1080, "Expansion boards  (Esc: back)", 2, 0xffe080u), 1);
    CHECK_EQ(findText(buf, 1920, 1080, Menu::HELP_BOARDS, 2, 0xffffffu), 1);
    CHECK_EQ(findText(buf, 1920, 1080, "Expansion boards  (Esc: back)", 3, 0xffe080u), 0);
    m.key(mk::ESC);
    // ファイルの一覧 (FD0)
    m.key(mk::HOME);
    CHECK_EQ(strcmp(m.currentLabel(), "FD0"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), true);
    memset(buf, 0, sizeof buf);
    m.draw(buf, 1920, 1920, 1080);
    CHECK_EQ(findText(buf, 1920, 1080, "FD0: choose an image", 2, 0xffe080u), 1);
    CHECK_EQ(findText(buf, 1920, 1080, "FD0: choose an image", 3, 0xffe080u), 0);
}

// フォルダのあるイメージの置き場 (#419)。名前は一覧の根からの相対パスで、フォルダは / で終わる
struct TreeHost : FakeHost {
    struct Node {
        const char* path;
        bool hidden;
    };
    // 長い名前のフォルダ (55 バイト)。2 段で一覧の 2 行目 (48 桁) に入らない
    static constexpr const char* kLongDir = "a-folder-with-a-rather-long-name-for-the-folder-line-x/";
    const Node* nodes = kNodes;
    int lists = 0;
    char listedDir[Settings::PATH_SIZE] = {};
    static constexpr Node kNodes[] = {
        {"b.xdf", false},
        {"hidden.xdf", true},                // 隠しの属性
        {"._b.xdf", false},                  // macOS の写し
        {".Spotlight-V100/", false},         // macOS のフォルダ
        {"System Volume Information/", true}, // Windows のフォルダ
        {"$RECYCLE.BIN/", false},
        {"GAMES/", false},
        {"GAMES/z.xdf", false},
        {"GAMES/A.dim", false},
        {"GAMES/RPG/", false},
        {"GAMES/RPG/deep.xdf", false},
        {"GAMES/hd.hdf", false},
        {"empty/", false},
        {"a-folder-with-a-rather-long-name-for-the-folder-line-x/", false},
        {"a-folder-with-a-rather-long-name-for-the-folder-line-x/a-folder-with-a-rather-long-name-for-the-folder-line-x/", false},
        {nullptr, false},
    };
    const char* failDir = nullptr; // 開けないことにするフォルダ
    bool listFiles(MenuFileKind kind, const char* dir, MenuFileList& list) override {
        lists++;
        if (failDir && strcmp(dir, failDir) == 0) return false;
        copyString(listedDir, sizeof listedDir, dir);
        const size_t n = strlen(dir);
        bool found = n == 0;
        // FAT と同じく、フォルダの名前は大文字と小文字を区別しない
        for (const Node* e = nodes; e->path; e++) {
            if (strcasecmp(e->path, dir) == 0) found = true;
            if (strncasecmp(e->path, dir, n) != 0 || e->path[n] == 0) continue;
            // dir のすぐ下のものだけ
            const char* rest = e->path + n;
            const char* slash = strchr(rest, '/');
            if (slash && slash[1] != 0) continue;
            char name[128];
            copyString(name, sizeof name, rest);
            const bool isDir = slash != nullptr;
            if (isDir) name[strlen(name) - 1] = 0;
            menuAddEntry(list, kind, name, isDir, e->hidden);
        }
        return found;
    }
};
constexpr TreeHost::Node TreeHost::kNodes[];

// いまのページの行を lines に入れ、行の数を返す。hl は選んでいる行
int fileLines(const Menu& m, char (*lines)[Menu::LINE_BYTES], int& hl) { return m.linesForTest(lines, hl); }
bool hasLine(const Menu& m, const char* text) {
    static char lines[44][Menu::LINE_BYTES];
    int hl = -1;
    const int n = fileLines(m, lines, hl);
    for (int i = 0; i < n; i++)
        if (strcmp(lines[i], text) == 0) return true;
    return false;
}
const char* selectedLine(const Menu& m) {
    static char lines[44][Menu::LINE_BYTES];
    int hl = -1;
    fileLines(m, lines, hl);
    return hl >= 0 ? lines[hl] : "";
}

void testFolders() {
    printf("folders\n");
    TreeHost host;
    copyString(host.disk[0], sizeof host.disk[0], "");
    Menu m(host);
    Settings s;
    m.open(s, s);
    moveTo(m, "FD0");
    const int before = host.lists;
    m.key(mk::ENTER);
    CHECK_EQ(host.lists, before + 1); // 開いたときだけ読む
    // 根: [Eject]、フォルダ (名前の順、大文字と小文字は区別しない)、ファイル。隠しのもの、. で始まるもの、Windows のフォルダは出さない
    static char lines[44][Menu::LINE_BYTES];
    int hl = -1;
    int n = fileLines(m, lines, hl);
    CHECK_EQ(n, 9);
    CHECK_EQ(strcmp(lines[1], " /"), 0); // 一覧の根 (MenuHost::imageRootName() の既定)
    CHECK_EQ(strcmp(lines[2], " [Eject]"), 0);
    CHECK_EQ(strcmp(lines[3], " a-folder-with-a-rather-long-name-for-the-folder-line-x/"), 0);
    CHECK_EQ(strcmp(lines[4], " empty/"), 0);
    CHECK_EQ(strcmp(lines[5], " GAMES/"), 0);
    CHECK_EQ(strcmp(lines[6], " b.xdf"), 0);
    CHECK_EQ(hl, 2);
    // 描いても読み直さない
    static uint32_t buf[768 * 512];
    m.draw(buf, 768, 768, 512);
    CHECK_EQ(host.lists, before + 1);
    // GAMES に入る: [..]、フォルダ、ファイル。カーソルは中の最初の名前
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(selectedLine(m), " GAMES/"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, "GAMES/"), 0);
    n = fileLines(m, lines, hl);
    CHECK_EQ(strcmp(lines[1], " /GAMES/"), 0);
    CHECK_EQ(strcmp(lines[3], " [..]"), 0);
    CHECK_EQ(strcmp(lines[4], " RPG/"), 0);
    CHECK_EQ(strcmp(lines[5], " A.dim"), 0);
    CHECK_EQ(strcmp(lines[6], " z.xdf"), 0);
    CHECK_EQ(n, 9); // hd.hdf は出さない
    CHECK_EQ(strcmp(selectedLine(m), " RPG/"), 0);
    // → でもフォルダに入る。← で一つ上へ戻り、出てきたフォルダを選んでいる
    m.key(mk::RIGHT);
    CHECK_EQ(strcmp(host.listedDir, "GAMES/RPG/"), 0);
    CHECK_EQ(strcmp(selectedLine(m), " deep.xdf"), 0);
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(host.listedDir, "GAMES/"), 0);
    CHECK_EQ(strcmp(selectedLine(m), " RPG/"), 0);
    // [..] の Enter も上へ
    m.key(mk::UP);
    CHECK_EQ(strcmp(selectedLine(m), " [..]"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(selectedLine(m), " GAMES/"), 0);
    // BS も上へ。根では主のページに戻る
    m.key(mk::ENTER);
    m.key(mk::BACKSPACE);
    CHECK_EQ(m.inFileList(), 1);
    CHECK_EQ(strcmp(selectedLine(m), " GAMES/"), 0);
    m.key(mk::BACKSPACE);
    CHECK_EQ(m.inFileList(), 0);
    // ファイルを選ぶと、根からの相対パスで入れる
    m.key(mk::ENTER);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::ENTER); // GAMES/
    m.key(mk::DOWN);
    m.key(mk::DOWN); // z.xdf
    CHECK_EQ(strcmp(selectedLine(m), " z.xdf"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(m.inFileList(), 0);
    CHECK_EQ(strcmp(host.disk[0], "GAMES/z.xdf"), 0);
    CHECK_EQ(strcmp(m.pending().fd[0], "GAMES/z.xdf"), 0);
    char v[64];
    CHECK_EQ(strcmp(m.currentValue(v, sizeof v), "z.xdf"), 0); // 主のページには名前だけ
    // 開き直すと、入っているディスクのフォルダから始め、そのディスクを選んでいる
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, "GAMES/"), 0);
    CHECK_EQ(strcmp(selectedLine(m), " z.xdf"), 0);
    m.key(mk::ESC); // Esc はフォルダの中でも主のページに戻る
    CHECK_EQ(m.inFileList(), 0);
    CHECK_EQ(m.isOpen(), 1);

    // 保存した設定 (pix68k.cfg) に相対パスで書き、読み戻して次の起動でも同じものを使う
    moveTo(m, "Save settings");
    m.key(mk::ENTER);
    CHECK_EQ(host.settingsSaves, 1);
    ConfigText text;
    CHECK_EQ(text.load("fd0=HUMAN302.XDF\n", 17), 1);
    Settings base;
    copyString(base.fd[0], sizeof base.fd[0], "HUMAN302.XDF");
    CHECK_EQ(writeSettings(text, host.saved, base), 1);
    CHECK_EQ(strstr(text.data(), "fd0=GAMES/z.xdf\n") != nullptr, 1);
    Settings back;
    readSettings(text, back, [](const char*, const char*, SettingResult) { failures++; }, [](const char*) { failures++; });
    CHECK_EQ(strcmp(back.fd[0], "GAMES/z.xdf"), 0);
    TreeHost host2;
    copyString(host2.disk[0], sizeof host2.disk[0], back.fd[0]);
    Menu m2(host2);
    m2.open(back, back);
    moveTo(m2, "FD0");
    m2.key(mk::ENTER);
    CHECK_EQ(strcmp(host2.listedDir, "GAMES/"), 0);
    CHECK_EQ(strcmp(selectedLine(m2), " z.xdf"), 0);

    // 空のフォルダ: [..] と「no image files」だけ
    m.close();
    m.open(s, s);
    moveTo(m, "FD1");
    m.key(mk::ENTER);
    // FD1 は空なので、フロッピーディスクの一覧で前に開いていたフォルダから (FD0 と FD1 で同じ)
    CHECK_EQ(strcmp(host.listedDir, "GAMES/"), 0);
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(selectedLine(m), " GAMES/"), 0);
    m.key(mk::UP);
    m.key(mk::ENTER); // empty/
    CHECK_EQ(strcmp(host.listedDir, "empty/"), 0);
    CHECK_EQ(hasLine(m, " [..]"), 1);
    CHECK_EQ(hasLine(m, "- no image files found"), 1);
    CHECK_EQ(strcmp(selectedLine(m), " [..]"), 0);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(selectedLine(m), " [..]"), 0); // 2 行を回る
    // 深いフォルダ: フォルダの行が入らなければ頭を「…」にして後ろを出す
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(selectedLine(m), " empty/"), 0);
    m.key(mk::UP);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, TreeHost::kLongDir), 0);
    CHECK_EQ(strcmp(selectedLine(m), " a-folder-with-a-rather-long-name-for-the-folder-line-x/"), 0);
    m.key(mk::ENTER);
    n = fileLines(m, lines, hl);
    CHECK_EQ(strncmp(lines[1], " \xe2\x80\xa6", 4), 0);
    CHECK_EQ(strstr(lines[1], "-line-x/") != nullptr && strcmp(strstr(lines[1], "-line-x/"), "-line-x/") == 0, 1);
    uint16_t cells[Menu::COLS + 2];
    CHECK_EQ(layoutLine(lines[1], cells, 200) <= Menu::COLS, 1);
    // 種類ごとに、前に開いていたフォルダを覚える (FD1 は空なので、覚えているフォルダから)
    m.key(mk::ESC);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, "a-folder-with-a-rather-long-name-for-the-folder-line-x/a-folder-with-a-rather-long-name-for-the-folder-line-x/"), 0);
    m.key(mk::ESC);
    // HD0 は別に覚える (まだ開いていないので根から)
    moveTo(m, "HD0 (SASI)");
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, ""), 0);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    m.key(mk::ENTER); // GAMES/
    m.key(mk::DOWN);
    m.key(mk::ENTER); // hd.hdf
    CHECK_EQ(strcmp(m.pending().hd0, "GAMES/hd.hdf"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(selectedLine(m), " hd.hdf"), 0);
    m.key(mk::ESC);

    // 根の外を指す設定の値 (/ で始まる、.. を含む) と、なくなったフォルダは根から始める
    const char* const outside[] = {"/abs/x.xdf", "../x.xdf", "GAMES/../../x.xdf", "gone/x.xdf", "GAMES//z.xdf"};
    for (const char* o : outside) {
        TreeHost h;
        copyString(h.disk[0], sizeof h.disk[0], o);
        Menu mo(h);
        mo.open(s, s);
        mo.key(mk::ENTER);
        CHECK_EQ(mo.inFileList(), 1);
        CHECK_EQ(strcmp(h.listedDir, ""), 0);
        CHECK_EQ(strcmp(selectedLine(mo), " [Eject]"), 0);
    }
    // 開けないフォルダ: 理由を出し、そのフォルダを選んだまま (Enter で取り出しにならない)
    {
        TreeHost h;
        copyString(h.disk[0], sizeof h.disk[0], "");
        h.failDir = "empty/";
        Menu mo(h);
        mo.open(s, s);
        mo.key(mk::ENTER);
        mo.key(mk::DOWN);
        mo.key(mk::DOWN);
        mo.key(mk::ENTER);
        CHECK_EQ(strcmp(mo.status(), "cannot open empty/"), 0);
        CHECK_EQ(strcmp(selectedLine(mo), " empty/"), 0);
        mo.key(mk::ENTER);
        CHECK_EQ(mo.inFileList(), 1);
        CHECK_EQ(h.inserts, 0);
    }
    // 大文字と小文字が違っても、入っているディスクを選ぶ (FAT)。上に戻ったときも、出てきたフォルダを選ぶ
    {
        TreeHost h;
        copyString(h.disk[0], sizeof h.disk[0], "games/Z.XDF");
        Menu mo(h);
        mo.open(s, s);
        mo.key(mk::ENTER);
        CHECK_EQ(strcmp(h.listedDir, "games/"), 0);
        CHECK_EQ(strcmp(selectedLine(mo), " z.xdf"), 0);
        mo.key(mk::LEFT);
        CHECK_EQ(strcmp(selectedLine(mo), " GAMES/"), 0);
    }
    // 大文字と小文字だけが違うファイル (ホスト版) は、同じ名前のほうを選ぶ
    static const char* const kCases[] = {"A.XDF", "a.xdf"};
    for (const char* cur : kCases) {
        struct CaseHost : FakeHost {
            bool listFiles(MenuFileKind kind, const char*, MenuFileList& list) override {
                menuAddEntry(list, kind, "a.xdf", false, false);
                menuAddEntry(list, kind, "A.XDF", false, false);
                return true;
            }
        } h;
        copyString(h.disk[0], sizeof h.disk[0], cur);
        Menu mo(h);
        mo.open(s, s);
        mo.key(mk::ENTER);
        char want[16] = " ";
        strcat(want, cur);
        CHECK_EQ(strcmp(selectedLine(mo), want), 0);
    }
}

// ベアメタル版の一覧: 根は起動したドライブの /、初めは /pix68k/ から。/pix68k/ の下は /pix68k/ からの相対パス、
// ほかは / から始まるパスで設定に入れる (MenuDriveRoot)
void testDriveRoot() {
    printf("drive root\n");
    // MenuDriveRoot の直し方
    char out[160];
    MenuDriveRoot::toList("games/x.dim", out, sizeof out);
    CHECK_EQ(strcmp(out, "pix68k/games/x.dim"), 0);
    MenuDriveRoot::toList("/games/x.dim", out, sizeof out);
    CHECK_EQ(strcmp(out, "games/x.dim"), 0);
    MenuDriveRoot::toList("/pix68k/a.xdf", out, sizeof out);
    CHECK_EQ(strcmp(out, "pix68k/a.xdf"), 0);
    MenuDriveRoot::fromList("pix68k/games/x.dim", out, sizeof out);
    CHECK_EQ(strcmp(out, "games/x.dim"), 0);
    MenuDriveRoot::fromList("PIX68K/a.xdf", out, sizeof out);
    CHECK_EQ(strcmp(out, "a.xdf"), 0);
    MenuDriveRoot::fromList("games/x.dim", out, sizeof out);
    CHECK_EQ(strcmp(out, "/games/x.dim"), 0);
    MenuDriveRoot::fromList("pix68kx/a.xdf", out, sizeof out);
    CHECK_EQ(strcmp(out, "/pix68kx/a.xdf"), 0);
    MenuDriveRoot::fromList("top.xdf", out, sizeof out);
    CHECK_EQ(strcmp(out, "/top.xdf"), 0);

    static const TreeHost::Node kDrive[] = {
        {"kernel8.img", false},      {"config.txt", false},   {"start4.elf", false},  {"top.xdf", false},
        {"games/", false},           {"games/out.xdf", false}, {"pix68k/", false},     {"pix68k/a.xdf", false},
        {"pix68k/sub/", false},      {"pix68k/sub/b.xdf", false}, {nullptr, false},
    };
    struct DriveHost : TreeHost {
        DriveHost() { nodes = kDrive; }
        const char* imageHomeDir() override { return MenuDriveRoot::HOME; }
        bool toListPath(const char* value, char* o, size_t size) override { return MenuDriveRoot::toList(value, o, size); }
        void fromListPath(const char* path, char* o, size_t size) override { MenuDriveRoot::fromList(path, o, size); }
    } host;
    copyString(host.disk[0], sizeof host.disk[0], "");
    Menu m(host);
    Settings s;
    m.open(s, s);
    // 初めは /pix68k/ から。[..] で / に上がれる
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, "pix68k/"), 0);
    CHECK_EQ(hasLine(m, " /pix68k/"), 1);
    CHECK_EQ(hasLine(m, " [..]"), 1);
    m.key(mk::LEFT);
    CHECK_EQ(strcmp(host.listedDir, ""), 0);
    CHECK_EQ(hasLine(m, " /"), 1);
    CHECK_EQ(hasLine(m, " [..]"), 0); // / より上には出ない
    CHECK_EQ(hasLine(m, " kernel8.img"), 0);
    CHECK_EQ(hasLine(m, " start4.elf"), 0);
    CHECK_EQ(strcmp(selectedLine(m), " pix68k/"), 0);
    // / の下のフォルダのファイルは / から始まるパスで入れる
    m.key(mk::UP);
    CHECK_EQ(strcmp(selectedLine(m), " games/"), 0);
    m.key(mk::ENTER);
    m.key(mk::ENTER); // out.xdf
    CHECK_EQ(strcmp(host.disk[0], "/games/out.xdf"), 0);
    CHECK_EQ(strcmp(m.pending().fd[0], "/games/out.xdf"), 0);
    // 開き直すと、そのフォルダから
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, "games/"), 0);
    CHECK_EQ(strcmp(selectedLine(m), " out.xdf"), 0);
    // / のファイル
    m.key(mk::LEFT);
    m.key(mk::END);
    CHECK_EQ(strcmp(selectedLine(m), " top.xdf"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.disk[0], "/top.xdf"), 0);
    // /pix68k/ の下は今までどおり相対パス
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(host.listedDir, ""), 0);
    m.key(mk::HOME);
    m.key(mk::DOWN);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(selectedLine(m), " pix68k/"), 0);
    m.key(mk::ENTER);
    // 入ると中の最初の名前 (sub/) を選んでいる
    CHECK_EQ(strcmp(selectedLine(m), " sub/"), 0);
    m.key(mk::ENTER);
    m.key(mk::ENTER); // b.xdf
    CHECK_EQ(strcmp(host.disk[0], "sub/b.xdf"), 0);
    // /pix68k/ で始まる絶対パスの値も /pix68k/ の下とみなす
    {
        DriveHost h;
        copyString(h.disk[0], sizeof h.disk[0], "/pix68k/sub/b.xdf");
        Menu mo(h);
        mo.open(s, s);
        mo.key(mk::ENTER);
        CHECK_EQ(strcmp(h.listedDir, "pix68k/sub/"), 0);
        CHECK_EQ(strcmp(selectedLine(mo), " b.xdf"), 0);
    }
    // 設定の値の長さ: / の下は / の分、/pix68k/ の下は pix68k/ を除いた分で決める
    {
        DriveHost h;
        char value[160];
        h.fromListPath("", value, sizeof value);
        CHECK_EQ(strcmp(value, "/"), 0);
        h.fromListPath("pix68k/", value, sizeof value);
        CHECK_EQ(strcmp(value, ""), 0);
    }
}

// 一覧の上限と長い名前 (#419)
void testFileListLimits() {
    printf("file list limits\n");
    // 上限を超えたら、並べて先頭から MAX 個を残す (読んだ順によらず、フォルダは残る)
    MenuFileList l;
    l.clear();
    char name[32];
    for (int i = MenuFileList::MAX + 99; i >= 0; i--) {
        snprintf(name, sizeof name, "F%04d.XDF", i);
        CHECK_EQ(l.add(name), 1);
    }
    CHECK_EQ(l.add("ZZZ", true), 1);
    CHECK_EQ(l.count(), MenuFileList::MAX);
    CHECK_EQ(l.full(), 1);
    CHECK_EQ(strcmp(l.name(0), "ZZZ/"), 0);
    CHECK_EQ(l.isDir(0), 1);
    CHECK_EQ(strcmp(l.name(1), "F0000.XDF"), 0);
    CHECK_EQ(strcmp(l.name(MenuFileList::MAX - 1), "F0510.XDF"), 0);
    for (int i = 2; i < l.count(); i++) CHECK_EQ(strcmp(l.name(i - 1), l.name(i)) < 0, 1);
    // 大文字と小文字だけが違う名前 (ホスト版) は両方出し、並びは決まっている
    MenuFileList c;
    c.clear();
    c.add("a.xdf");
    c.add("A.XDF");
    c.add("B.xdf");
    CHECK_EQ(c.count(), 3);
    CHECK_EQ(strcmp(c.name(0), "A.XDF"), 0);
    CHECK_EQ(strcmp(c.name(1), "a.xdf"), 0);
    CHECK_EQ(strcmp(c.name(2), "B.xdf"), 0);
    // 根からのパス (prefix + 名前) が Settings::PATH_SIZE (128) に入らないものは出さない
    MenuFileList p;
    p.clear(100);
    char n27[40], n28[40];
    memset(n27, 'a', 23);
    memcpy(n27 + 23, ".XDF", 5);
    memset(n28, 'a', 24);
    memcpy(n28 + 24, ".XDF", 5);
    p.add(n27);
    p.add(n28);
    p.add("aaaaaaaaaaaaaaaaaaaaaaaaaa", true); // 26 + / で 127
    p.add("aaaaaaaaaaaaaaaaaaaaaaaaaaa", true); // 27 + / で 128
    CHECK_EQ(p.count(), 2);
    CHECK_EQ(p.skipped(), 2);
    CHECK_EQ(p.full(), 0);
    // 足すときの決まり (menuAddEntry): 隠し、. で始まるもの、Windows のフォルダ、違う種類のファイルは出さない
    MenuFileList e;
    e.clear();
    menuAddEntry(e, MenuFileKind::FLOPPY, "a.xdf", false, true);
    menuAddEntry(e, MenuFileKind::FLOPPY, "._a.xdf", false, false);
    menuAddEntry(e, MenuFileKind::FLOPPY, ".Trashes", true, false);
    menuAddEntry(e, MenuFileKind::FLOPPY, "system volume information", true, false);
    menuAddEntry(e, MenuFileKind::FLOPPY, "a.hdf", false, false);
    menuAddEntry(e, MenuFileKind::FLOPPY, "games", true, false);
    menuAddEntry(e, MenuFileKind::FLOPPY, "x.dim", false, false);
    CHECK_EQ(e.count(), 2);
    CHECK_EQ(strcmp(e.name(0), "games/"), 0);
    CHECK_EQ(strcmp(e.name(1), "x.dim"), 0);

    // 一覧が多いとき: 状態の行で知らせ、PageDown / End で最後まで動ける
    struct BigHost : FakeHost {
        bool listFiles(MenuFileKind kind, const char*, MenuFileList& list) override {
            char n[32];
            for (int i = 0; i < MenuFileList::MAX + 10; i++) {
                snprintf(n, sizeof n, "D%04d.XDF", i);
                menuAddEntry(list, kind, n, false, false);
            }
            return true;
        }
    } big;
    Menu m(big);
    Settings s;
    m.open(s, s);
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.status(), "too many files; the first 512 are listed"), 0);
    m.key(mk::END);
    CHECK_EQ(strcmp(selectedLine(m), " D0511.XDF"), 0);
    m.key(mk::PAGE_UP);
    CHECK_EQ(strcmp(selectedLine(m), " D0501.XDF"), 0);
    CHECK_EQ(hasLine(m, "too many files; the first 512 are listed"), 1);
}

// Cyber Stick: swap sticks / invert Y はすぐ反映するが、保存しないと次の起動で戻るので、閉じるときに尋ねる (#536)
void testJoystickPageLeavePrompt() {
    printf("joystick page: leave prompt\n");
    for (int which = 0; which < 2; which++) {
        FakeHost host;
        Menu m(host);
        Settings s;
        m.open(s, s);
        if (!moveTo(m, "Input")) return;
        m.key(mk::ENTER);
        if (!moveTo(m, which ? "Cyber Stick: invert Y" : "Cyber Stick: swap sticks")) return;
        m.key(mk::RIGHT);
        CHECK_EQ(which ? m.pending().cyberInvertY : m.pending().cyberSwap, 1);
        m.key(mk::ESC); // 主のページへ
        m.key(mk::ESC); // 閉じようとする
        CHECK_EQ(m.isOpen(), 1);
        CHECK_EQ(m.inLeavePrompt(), true);
    }
}

// Cursor keys as numpad (cursor_numpad=。#676): 変えるとすぐ知らせ、保存せずに閉じようとすると尋ねる。Save settings で保存する
void testCursorNumpadItem() {
    printf("cursor_numpad item\n");
    class Host : public FakeHost {
    public:
        int on = -1, calls = 0;
        void cursorNumpadChanged(int v) override {
            on = v;
            calls++;
        }
    } host;
    Menu m(host);
    Settings running, saved;
    CHECK_EQ(running.cursorNumpad, 0);
    m.open(running, saved);
    if (!moveTo(m, "Input")) return;
    m.key(mk::ENTER);
    if (!moveTo(m, "Cursor keys as numpad")) return;
    char value[Menu::LINE_BYTES];
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "off"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(host.on, 1);
    CHECK_EQ(host.calls, 1);
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "on"), 0);
    m.key(mk::ESC);
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(m.inLeavePrompt(), true);
    // 保存せずに閉じて開き直すと、いま動いている値が出る
    running.cursorNumpad = 1;
    m.open(running, saved);
    CHECK_EQ(m.pending().cursorNumpad, 1);
    if (!moveTo(m, "Save settings")) return;
    m.key(mk::ENTER);
    CHECK_EQ(host.saved.cursorNumpad, 1);
}

// Menu OK button (joy_menu_ok=): ホスト版だけ出す。変えるとすぐ知らせ、Save settings で保存する
void testJoyMenuOkItem() {
    printf("joy_menu_ok item\n");
    class Host : public FakeHost {
    public:
        int cross = -1;
        bool hasJoyMenuOk() const override { return true; }
        void joyMenuOkChanged(int v) override { cross = v; }
    } host;
    Menu m(host);
    Settings running, saved;
    m.open(running, saved);
    if (!moveTo(m, "Input")) return;
    m.key(mk::ENTER);
    if (!moveTo(m, "Menu OK button")) return;
    char value[Menu::LINE_BYTES];
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "circle"), 0);
    m.key(mk::RIGHT);
    CHECK_EQ(host.cross, 1);
    CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "cross"), 0);
    m.key(mk::ESC);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), true);
    running.joyMenuOk = 1;
    m.open(running, saved);
    if (!moveTo(m, "Save settings")) return;
    m.key(mk::ENTER);
    CHECK_EQ(host.saved.joyMenuOk, 1);
}

// 入力のページ (#526、#676): 主のページの「Input」から入る。Joystick 1 / 2、Cyber Stick: swap sticks、
// Cyber Stick: invert Y、(ベアメタル版だけ Gamepad setup)、Back
void testJoystickPage() {
    printf("joystick page\n");
    FakeHost host;
    Menu m(host);
    Settings s;
    m.open(s, s);
    if (!moveTo(m, "Input")) return;
    {
        char value[Menu::LINE_BYTES];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "digital / digital"), 0);
    }
    m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.currentLabel(), "Joystick 1"), 0);
    {
        char value[32];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "digital"), 0); // 既定はふつうのジョイスティック
    }
    // 右で digital、Cyber Stick、Capcom 6B、Mega Drive の順に回り、左で戻る
    {
        static const char* const kNames[] = {"Cyber Stick", "Capcom 6B", "Mega Drive", "digital"};
        char value[32];
        for (int i = 0; i < 4; i++) {
            m.key(mk::RIGHT);
            CHECK_EQ(m.pending().joy[0], (i + 1) % 4);
            CHECK_EQ(strcmp(m.currentValue(value, sizeof value), kNames[i]), 0);
        }
        m.key(mk::LEFT);
        CHECK_EQ(m.pending().joy[0], platform::JOY_MEGADRIVE);
        m.key(mk::RIGHT);
    }
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().joy[0], 1);
    CHECK_EQ(m.pending().joy[1], 0);
    {
        char value[32];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "Cyber Stick"), 0);
    }
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Joystick 2"), 0);
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Cyber Stick: swap sticks"), 0);
    CHECK_EQ(m.pending().cyberSwap, 0);
    m.key(mk::RIGHT);
    CHECK_EQ(m.pending().cyberSwap, 1);
    {
        char value[32];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "on"), 0);
    }
    m.key(mk::DOWN);
    CHECK_EQ(strcmp(m.currentLabel(), "Cyber Stick: invert Y"), 0);
    CHECK_EQ(m.pending().cyberInvertY, 0);
    m.key(mk::ENTER);
    CHECK_EQ(m.pending().cyberInvertY, 1);
    CHECK_EQ(m.pending().cyberSwap, 1);
    // 値は決まった桁から書く。名前が長くても、値との間が空く
    {
        char lines[44][Menu::LINE_BYTES];
        int hl = 0;
        const int n = m.linesForTest(lines, hl);
        bool title = false, swap = false, invert = false, joy1 = false;
        for (int i = 0; i < n; i++) {
            title = title || strcmp(lines[i], "Input  (Esc: back)") == 0;
            swap = swap || strcmp(lines[i], " Cyber Stick: swap sticks on") == 0;
            invert = invert || strcmp(lines[i], " Cyber Stick: invert Y    on") == 0;
            joy1 = joy1 || strcmp(lines[i], "*Joystick 1               Cyber Stick") == 0; // 動いている値と違うので「*」
            CHECK_EQ((int)strlen(lines[i]) <= Menu::COLS, 1);
        }
        CHECK_EQ(title, 1);
        CHECK_EQ(swap, 1);
        CHECK_EQ(invert, 1);
        CHECK_EQ(joy1, 1);
    }
    // Esc で主のページに戻る。主のページの Input の行に、つなぐものが出る
    m.key(mk::ESC);
    CHECK_EQ(strcmp(m.currentLabel(), "Input"), 0);
    {
        char value[Menu::LINE_BYTES];
        CHECK_EQ(strcmp(m.currentValue(value, sizeof value), "Cyber Stick / digital"), 0);
    }
    CHECK_EQ(m.isOpen(), 1);
    // cyber_swap / cyber_invert_y はすぐに反映する項目 (Restart は要らない) で、ホスト版でも使う
    static const char* const kLive[] = {"cyber_swap", "cyber_invert_y", "cursor_numpad", "joy_menu_ok"};
    for (const char* key : kLive) {
        const SettingKey* k = findSettingKey(key);
        CHECK_EQ(k != nullptr && !k->restart && k->host, 1);
    }
}

// ---- ページに分けた並び (MENU_LAYOUT_PAGES) と、板とアイコンの描画 (#651) ----
class PagedHost : public FakeHost {
public:
    MenuGuide guide = MENU_GUIDE_KEYBOARD;
    MenuLayout menuLayout() const override { return MENU_LAYOUT_PAGES; }
    MenuGuide menuGuide() const override { return guide; }
    bool hasVideo() const override { return true; }
    bool hasMixer() const override { return true; }
    int files = 0;       // 0 なら FakeHost の一覧。-1 なら空。ほかは長い日本語の名前をこの数だけ
    bool radio = false;  // Wi-Fi と Bluetooth のページを出す
    int badLines = 0;    // Write XDF: 読めないセクタの行
    bool listFiles(MenuFileKind kind, const char* dir, MenuFileList& list) override {
        if (files == 0) return FakeHost::listFiles(kind, dir, list);
        if (files < 0) return true;
        menuAddEntry(list, kind, "とても長い名前の日本語のフォルダその一とその二", true, false);
        for (int i = 0; i < files; i++) {
            char name[96];
            snprintf(name, sizeof name, "%02d鬱とても長い名前のディスク%s (%d).xdf", i, i % 3 ? "" : "ABCのその続きの漢字", i);
            menuAddEntry(list, kind, name, false, false);
        }
        return true;
    }
    bool prepareFloppyWrite(const char* name, FloppyWriteInfo& info, MenuText& msg) override {
        if (badLines == 0) return FakeHost::prepareFloppyWrite(name, info, msg);
        info.partial = true;
        for (int i = 0; i < badLines; i++) info.addBad("C10 H0: sector 1, 2, 3");
        return true;
    }
    struct Wifi : WifiHost {
        void wifiState(WifiState& s) override {
            s.live = s.connected = true;
            memcpy(s.ssid, "home", 4), s.ssidLen = 4;
        }
        int wifiScanResults(WifiScanEntry*, int) override { return 0; }
        bool wifiScan() override { return true; }
        bool wifiReconnect() override { return true; }
        char cfg[256] = "";
        bool wifiReadConfig(char* b, size_t n, size_t& len) override {
            copyString(b, n, cfg);
            len = strlen(b);
            return true;
        }
        bool wifiWriteConfig(const char*, size_t, MenuText&) override { return true; }
    } wifi;
    struct Bt : BtMenuHost {
        void btMenuState(BtMenuState&) override {}
        int btMenuPads(BtMenuPad*, int) override { return 0; }
        bool btMenuSearch(bool) override { return true; }
        bool btMenuForget(const char*) override { return true; }
    } bt;
    WifiHost* wifiHost() override { return radio ? &wifi : nullptr; }
    BtMenuHost* btMenuHost() override { return radio ? &bt : nullptr; }
};
void pagedOpen(Menu& m) {
    Settings s;
    s.cpu = 68000;
    m.open(s, s);
}

// Quit (ホスト版だけ): 最初のページの Close の上に出て、選ぶと閉じて quitRequested() が true になる
void testQuit() {
    struct QuitHost : PagedHost {
        bool hasQuit() const override { return true; }
    } host;
    Menu m(host);
    const auto at = [&m](const char* label) { return strcmp(m.currentLabel(), label) == 0; };
    pagedOpen(m);
    m.key(mk::UP);
    CHECK_EQ(at("Close"), 1); // 「↑、Enter」は、いままでどおり閉じるだけ
    m.key(mk::UP);
    CHECK_EQ(at("Quit"), 1);
    CHECK_EQ(m.quitRequested(), 0);
    CHECK_EQ(m.key(mk::ENTER), 0);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(m.quitRequested(), 1);
    CHECK_EQ(m.restartRequested(), 0);
    pagedOpen(m); // 開き直したら取り消し。Quit の行は覚えない
    CHECK_EQ(m.quitRequested(), 0);
    CHECK_EQ(at("Quit"), 0);
    // 終われない環境 (ベアメタル版) には出さない
    PagedHost bare;
    Menu b(bare);
    pagedOpen(b);
    b.key(mk::UP);
    b.key(mk::UP);
    CHECK_EQ(strcmp(b.currentLabel(), "Restart"), 0);
}

// ---- 起動の組み合わせの一覧 (#696) ----
class ProfileHost : public PagedHost {
public:
    int count = 45;             // g00、g01、...
    const char* current = "g01"; // nullptr なら項目を出さない
    bool classic = false, readable = true;
    int lists = 0, starts = 0;
    const char* refuse = nullptr; // 再起動を断る理由 (profile.sel を書けないなど)
    char chosen[PROFILE_NAME_MAX + 1] = "?";
    Settings with;
    MenuLayout menuLayout() const override { return classic ? MENU_LAYOUT_CLASSIC : MENU_LAYOUT_PAGES; }
    bool restartSaves() const override { return true; }
    const char* bootProfile() const override { return current; }
    bool listProfiles(ProfileList& l) override {
        lists++;
        for (int i = count - 1; i >= 0; i--) {
            char n[16];
            snprintf(n, sizeof n, "g%02d", i);
            if (i == 2) l.add(n, "\x93\xfa\x96\x7b\x8c\xea \xb1\xb2", true); // Shift_JIS の「日本語 ｱｲ」
            else if (i == 3) l.add(n, "on");
            else l.add(n, i % 2 ? "ゲームの題" : "");
        }
        if (count > 0) l.add("human", "Human68k");
        return readable;
    }
    bool restartWithProfile(const Settings& s, const char* name, bool, MenuText& msg) override {
        starts++;
        copyString(chosen, sizeof chosen, name);
        with = s;
        if (cannotWrite && !discard.confirmed()) {
            msg.add("cannot write back; Yes again to discard");
            discard.arm(MENU_ACTION_PROFILE);
            return false;
        }
        if (refuse != nullptr) {
            msg.add(refuse);
            return false;
        }
        return true;
    }
};
void openProfileList(Menu& m) {
    pagedOpen(m);
    moveTo(m, "System");
    m.key(mk::ENTER);
    CHECK_EQ(moveTo(m, "Boot profile"), true);
    m.key(mk::ENTER);
}
// 「Save settings」の保存先の選択と、名前の編集 (#696)
void testSaveTo() {
    class Host : public ProfileHost {
    public:
        bool can = true;
        const char *fd0 = "宇宙/Star Ship (Disk 1).xdf", *failure = nullptr;
        int over = 0, made = 0;
        char name[PROFILE_NAME_MAX + 1] = "", title[PROFILE_TITLE_MAX + 1] = "";
        Settings got;
        bool canSaveProfile() const override { return can; }
        bool unreadable = false, replaced = false, uncertain = false;
        bool saveUncertain() const override { return uncertain; }
        const char* blocked = "";
        ProfileFound findProfile(const char* n) override { return strcmp(n, blocked) == 0 ? ProfileFound::BLOCKED : unreadable ? ProfileFound::UNKNOWN : strcmp(n, "human") == 0 ? ProfileFound::YES : ProfileFound::NO; }
        const char* diskName(int d) override { return d == 0 ? fd0 : ""; }
        bool saveSettings(const Settings& s, MenuText&) override { return got = s, over++, true; }
        bool saveSettingsAs(const Settings& s, const char* n, const char* t, bool replace, MenuText& msg) override {
            replaced = replace;
            if (failure != nullptr) return msg.add(failure), false;
            copyString(name, sizeof name, n);
            copyString(title, sizeof title, t);
            current = name;
            return got = s, made++, true;
        }
    } h;
    static Menu::View v;
    Menu m(h);
    const auto at = [&](const char* label) { return strcmp(m.currentLabel(), label) == 0; };
    const auto open = [&] {
        pagedOpen(m);
        CHECK_EQ(moveTo(m, "Save settings"), true);
        m.key(mk::ENTER);
    };
    const auto type = [&](const char* s) {
        for (; *s; s++) m.key((uint8_t)(*s == '-' ? 0x2d : *s >= 'a' ? *s - 'a' + 4 : *s == '0' ? 0x27 : *s - '1' + 0x1e));
    };
    // 組み合わせを作れない環境では、すぐ保存する
    h.can = false;
    open();
    CHECK_EQ(h.over, 1);
    h.can = true;
    // はじめは上書き: 続けて Enter なら前と同じ保存
    open();
    CHECK_EQ(h.over, 1);
    m.buildView(v);
    CHECK_EQ(strcmp(v.title, "Save settings"), 0);
    CHECK_EQ(at("Overwrite"), 1);
    char val[64];
    CHECK_EQ(strcmp(m.currentValue(val, sizeof val), "g01"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(h.over, 2);
    CHECK_EQ(at("Save settings"), 1);
    CHECK_EQ(strcmp(m.status(), "settings saved"), 0);
    // Esc で戻る: 何も書かない
    open();
    m.key(mk::ESC);
    CHECK_EQ(at("Save settings"), 1);
    // 前の保存で書けたかを確かめられなければ、値を変えていなくても、閉じるときに尋ねる
    pagedOpen(m);
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 0);
    h.uncertain = true;
    pagedOpen(m);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), 1);
    h.uncertain = false;
    // 新しく保存: 案の名前のまま、Enter だけで保存できる。変えた値を渡す
    pagedOpen(m);
    moveTo(m, "System"), m.key(mk::ENTER), moveTo(m, "RAM");
    const int ram = m.pending().ramMB;
    m.key(mk::RIGHT), m.key(mk::ESC);
    moveTo(m, "Save settings");
    m.key(mk::ENTER), m.key(mk::DOWN);
    CHECK_EQ(at("Save as new"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    CHECK_EQ(strcmp(m.newProfileName(), "star-ship"), 0);
    CHECK_EQ(at("Save"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(h.made, 1);
    CHECK_EQ(h.replaced, 0);
    CHECK_EQ(strcmp(h.name, "star-ship"), 0);
    CHECK_EQ(strcmp(h.title, "Star Ship"), 0);
    CHECK_EQ(h.got.ramMB, ram + 1);
    CHECK_EQ(at("Save settings"), 1);
    CHECK_EQ(strcmp(m.status(), "saved; now using star-ship"), 0);
    m.buildView(v);
    CHECK_EQ(strcmp(v.sub, "star-ship / X68000 is paused"), 0);
    m.key(mk::ESC); // 保存はしたが、RAM は再起動しないと反映されないので、それを尋ねる
    CHECK_EQ(m.inLeavePrompt(), 1);
    // キーボードで名前を打つ。使えない字は入れない。大文字も入る
    open();
    m.key(mk::DOWN), m.key(mk::ENTER);
    for (int i = 0; i < 40; i++) m.key(mk::BACKSPACE);
    CHECK_EQ(m.newProfileName()[0], 0);
    m.key(mk::ENTER); // 空では保存しない
    CHECK_EQ(h.made, 1);
    CHECK_EQ(strcmp(m.status(), "enter a name"), 0);
    type("ab-10");
    m.key(0x2c), m.key(0x37); // 空白と .
    CHECK_EQ(strcmp(m.newProfileName(), "ab-10"), 0);
    for (int i = 0; i < 40; i++) type("x");
    CHECK_EQ(strlen(m.newProfileName()), (size_t)PROFILE_NAME_MAX);
    for (int i = 0; i < 40; i++) m.key(mk::BACKSPACE);
    // 同じ名前がある: No から尋ね、No と Esc は名前に戻る
    type("human");
    m.key(mk::ENTER);
    CHECK_EQ(at("No, change the name"), 1);
    m.buildView(v);
    CHECK_EQ(strcmp(v.title, "Replace human?"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ESC);
    CHECK_EQ(m.inNameEditor(), 1);
    CHECK_EQ(strcmp(m.newProfileName(), "human"), 0);
    CHECK_EQ(h.made, 1);
    // あるかどうかを確かめられない: 保存も、置き換えの確認もしない
    h.unreadable = true;
    m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    CHECK_EQ(at("Save"), 1);
    CHECK_EQ(h.made, 1);
    CHECK_EQ(strcmp(m.status(), "not saved; cannot check the name (SD card?)"), 0);
    h.unreadable = false;
    // 組み合わせに使えない名前も同じ
    h.blocked = "human";
    m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    CHECK_EQ(h.made, 1);
    CHECK_EQ(strcmp(m.status(), PROFILE_BLOCKED_TEXT), 0);
    // 案は、使えない名前を避ける
    h.blocked = "star-ship";
    open();
    m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(strcmp(m.newProfileName(), "star-ship-2"), 0);
    h.blocked = "";
    for (int i = 0; i < 40; i++) m.key(mk::BACKSPACE);
    type("human");
    // 書けない: 理由を出して名前のページに残る
    h.failure = "cannot write pix68k-human.cfg";
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    CHECK_EQ(strcmp(m.status(), h.failure), 0);
    h.failure = nullptr;
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(h.made, 2);
    CHECK_EQ(h.replaced, 1);
    CHECK_EQ(strcmp(h.name, "human"), 0);
    // パッドだけ (方向、Enter、Esc) で名前を打って保存する。どの字にも届く
    open();
    m.key(mk::DOWN), m.key(mk::ENTER);
    const auto go = [&](const char* label) {
        for (int r = 0; r < 4; r++, m.key(mk::DOWN))
            for (int c = 0; c < 13; c++, m.key(mk::RIGHT))
                if (at(label)) return true;
        return false;
    };
    CHECK_EQ(go("Delete"), 1);
    for (int i = 0; i < 40; i++) m.key(mk::ENTER);
    CHECK_EQ(m.newProfileName()[0], 0);
    const char* const kAll = "abcdefghijklmnopqrstuvwxyz012345";
    for (const char* p = kAll; *p; p++) {
        const char one[2] = {*p, 0};
        CHECK_EQ(go(one), 1);
        m.key(mk::ENTER);
    }
    CHECK_EQ(strcmp(m.newProfileName(), kAll), 0);
    CHECK_EQ(go("Delete"), 1);
    m.key(mk::ENTER), m.key(mk::ENTER);
    CHECK_EQ(go("-"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(go("_"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(go("Save"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(h.made, 3);
    CHECK_EQ(strcmp(h.name, "abcdefghijklmnopqrstuvwxyz0123-_"), 0);
    // Cancel は保存先のページに戻る
    open();
    m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(go("Cancel"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at("Save as new"), 1);
    CHECK_EQ(h.made, 3);
    // 閉じるときの「Save settings and close」と Restart は、保存先を尋ねずに、いまの組み合わせに書く
    pagedOpen(m);
    m.key(mk::HOME);
    moveTo(m, "Sound"), m.key(mk::ENTER), moveTo(m, "Sound mixer"), m.key(mk::ENTER);
    m.key(mk::HOME), m.key(mk::LEFT);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), 1);
    CHECK_EQ(at("Save settings and close"), 1);
    const int over = h.over, restarts = h.restarts;
    m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(h.over, over + 1);
    pagedOpen(m);
    moveTo(m, "System"), m.key(mk::ENTER), moveTo(m, "RAM"), m.key(mk::RIGHT), m.key(mk::ESC);
    m.key(mk::END), m.key(mk::UP), m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(h.restarts, restarts + 1);
    CHECK_EQ(h.made, 3);
}

// 切り替えの確かめの「保存せずに再起動」(#696)
void testSwitchDiscard() {
    class Host : public ProfileHost {
    public:
        int saved = -1;
        bool wouldSave(const Settings& s) const override { return s.ramMB != Settings().ramMB; }
        bool restartWithProfile(const Settings& s, const char* name, bool save, MenuText& msg) override {
            saved = save;
            return ProfileHost::restartWithProfile(s, name, save, msg);
        }
    } h;
    static Menu::View v;
    Menu m(h);
    for (int change = 0; change < 2; change++) {
        pagedOpen(m);
        moveTo(m, "System"), m.key(mk::ENTER);
        if (change) moveTo(m, "RAM"), m.key(mk::RIGHT);
        moveTo(m, "Boot profile");
        m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
        m.buildView(v);
        // 保存する変更がないときは出さない
        CHECK_EQ(v.count, change ? 3 : 2);
        if (!change) continue;
        CHECK_EQ(strcmp(m.currentLabel(), "No"), 0);
        m.key(mk::UP); // 最後の行
        CHECK_EQ(strcmp(m.currentLabel(), v.rows[2].label), 0);
        m.key(mk::ENTER);
        CHECK_EQ(h.saved, 0);
        CHECK_EQ(m.restartRequested(), 1);
    }
}

// 「Close without saving」で閉じた、すぐ反映される変更も、再起動すれば保存される。それを項目の名前と確かめに出す (#697)
void testRestartSaves() {
    class Host : public ProfileHost {
    public:
        Settings file; // 保存してある設定
        const char* fd0 = "";
        bool choiceFails = false;
        bool hasMixer() const override { return true; }
        const char* diskName(int d) override { return d == 0 ? fd0 : ""; }
        bool wouldSave(const Settings& s) const override { return anySettingDiffers(s, file); }
        bool restartWithProfile(const Settings& s, const char*, bool save, MenuText& msg) override {
            if (save) file = s;
            if (choiceFails) msg.add("cannot write profile.sel; not restarted");
            return !choiceFails;
        }
    } h;
    static Menu::View v;
    Menu m(h);
    Settings running;
    h.file = running;
    const auto shows = [&](const char* restart, const char* yes, bool status) {
        m.open(running, h.file);
        CHECK_EQ(moveTo(m, "System"), true);
        m.key(mk::ENTER);
        m.buildView(v);
        bool found = false;
        for (int i = 0; i < v.count; i++) found = found || strcmp(v.rows[i].label, restart) == 0;
        CHECK_EQ(found, 1);
        moveTo(m, "Boot profile");
        m.key(mk::ENTER), m.key(mk::HOME), m.key(mk::ENTER);
        m.buildView(v);
        CHECK_EQ(strcmp(v.rows[1].label, yes), 0);
        CHECK_EQ(v.status[0] != 0, status);
    };
    shows("Restart", "Yes, restart", false);
    // 前に開いたときに音量を変えて、保存せずに閉じた: 動いている値だけが違う
    running.volume[0] = -6;
    shows("Save and restart", "Yes, save and restart", true);
    // 閉じるときは、前に断った分を尋ね直さない (今までどおり)
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    // 保存はできて profile.sel を書けない: メニューに残り、もう保存する変更はない
    shows("Save and restart", "Yes, save and restart", true);
    h.choiceFails = true;
    m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(strcmp(m.status(), "cannot write profile.sel; not restarted"), 0);
    m.buildView(v);
    CHECK_EQ(strcmp(v.rows[1].label, "Yes, restart"), 0);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(v.count, 2); // 捨てる変更がなければ、「保存せずに」は出さない
    // 入れ替えた FD も保存される
    h.fd0 = "B.XDF";
    h.choiceFails = false;
    shows("Save and restart", "Yes, save and restart", true);
    // 保存せずに切り替える: 保存してある設定は変わらない
    CHECK_EQ(v.count, 3);
    CHECK_EQ(strcmp(v.rows[2].label, "Yes, restart without saving"), 0);
    m.key(mk::DOWN), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.restartRequested(), 1);
    CHECK_EQ(h.file.fd[0][0], 0);
}
// 再起動の前の手順: SRAM を書けないときも断る。profile.sel は、設定を保存し終えてから最後に書く (#697)
void testRestartSteps() {
    struct {
        bool disks = true, sram = true;
        int sramWrites = 0;
        bool flushDisks() { return disks; }
        bool flushSram() { return sramWrites++, sram; }
    } f;
    MenuDiscardConfirm discard;
    char buf[80];
    MenuText msg(buf, sizeof buf);
    const auto run = [&](int action) {
        discard.begin(action);
        msg.clear();
        return flushForRestart(f, discard, action, "Restart", msg);
    };
    CHECK_EQ(run(MENU_ACTION_RESTART), 1);
    f.sram = false;
    CHECK_EQ(run(MENU_ACTION_RESTART), 0);
    CHECK_EQ(strcmp(buf, "cannot save SRAM; Restart again to discard"), 0);
    CHECK_EQ(run(MENU_ACTION_PROFILE), 0); // ほかの操作をはさんだら、また断る
    CHECK_EQ(run(MENU_ACTION_RESTART), 0);
    CHECK_EQ(run(MENU_ACTION_RESTART), 1); // 続けてもう一度なら進む
    f.disks = false, f.sram = true, f.sramWrites = 0;
    CHECK_EQ(run(MENU_ACTION_RESTART), 0);
    CHECK_EQ(strcmp(buf, "cannot save disks; Restart again to discard"), 0);
    CHECK_EQ(f.sramWrites, 1); // ディスクを書けなくても、SRAM は書いておく
    f.sram = false;
    CHECK_EQ(run(MENU_ACTION_PROFILE), 0);
    CHECK_EQ(strcmp(buf, "cannot save disks+SRAM; Restart again to discard"), 0);
    CHECK_EQ(strlen(buf) <= (size_t)Menu::COLS, 1);
    CHECK_EQ(run(MENU_ACTION_PROFILE), 1);
    // 1 回目と違うものを書けなかったら、知らせてもう一度断る。知らせたものだけなら進む
    for (int first = 0; first < 2; first++) {
        discard.clear();
        f.disks = first != 0, f.sram = first == 0;
        CHECK_EQ(run(MENU_ACTION_RESTART), 0);
        f.disks = !f.disks, f.sram = !f.sram;
        CHECK_EQ(run(MENU_ACTION_RESTART), 0);
        CHECK_EQ(strcmp(buf, first ? "cannot save disks; Restart again to discard" : "cannot save SRAM; Restart again to discard"), 0);
        f.disks = first != 0, f.sram = first == 0; // どちらも知らせてある
        CHECK_EQ(run(MENU_ACTION_RESTART), 1);
        // ほかの操作をはさんだら、知らせたことも忘れる
        discard.clear();
        CHECK_EQ(run(MENU_ACTION_RESTART), 0);
        discard.begin(MENU_ACTION_OTHER);
        CHECK_EQ(run(MENU_ACTION_RESTART), 0);
        // 片方だけ知らせたあとで両方書けなければ、両方を知らせる。そのあと片方だけなら進む
        f.disks = f.sram = false;
        CHECK_EQ(run(MENU_ACTION_RESTART), 0);
        CHECK_EQ(strcmp(buf, "cannot save disks+SRAM; Restart again to discard"), 0);
        f.sram = true;
        CHECK_EQ(run(MENU_ACTION_RESTART), 1);
    }

    struct Steps {
        int fail; // この番目の手順で失敗する (電源が切れたとみてもよい)
        char log[8] = {};
        bool step(char c) {
            const size_t n = strlen(log);
            log[n] = c;
            return (int)n != fail;
        }
        bool exists() { return step('e'); }
        bool flush() { return step('f'); }
        bool saveSettings() { return step('s'); }
        bool choose() { return step('c'); }
    };
    static const struct {
        int fail;
        ProfileRestart result;
        const char* log;
    } kCases[] = {{0, ProfileRestart::NOT_FOUND, "e"}, {1, ProfileRestart::NOT_FLUSHED, "ef"}, {2, ProfileRestart::SETTINGS_FAILED, "efs"},
                  {3, ProfileRestart::CHOICE_FAILED, "efsc"}, {9, ProfileRestart::OK, "efsc"}};
    for (const auto& c : kCases) {
        Steps s{c.fail};
        CHECK_EQ((int)prepareProfileRestart(s), (int)c.result);
        CHECK_EQ(strcmp(s.log, c.log), 0);
    }
}
void testProfiles() {
    static Menu::View v;
    const auto at = [](Menu& m, const char* label) { return strcmp(m.currentLabel(), label) == 0; };
    {
        // 組み合わせがない環境では、項目も、最初のページの名前も出さない
        ProfileHost h;
        h.current = nullptr;
        Menu m(h);
        pagedOpen(m);
        m.buildView(v);
        CHECK_EQ(strcmp(v.sub, "X68000 is paused"), 0);
        moveTo(m, "System");
        m.key(mk::ENTER);
        CHECK_EQ(at(m, "CPU"), 1);
        m.buildView(v);
        for (int i = 0; i < v.count; i++) CHECK_EQ(strcmp(v.rows[i].label, "Boot profile") != 0, 1);
        CHECK_EQ(h.lists, 0);
    }
    ProfileHost h;
    Menu m(h);
    pagedOpen(m);
    m.buildView(v);
    CHECK_EQ(strcmp(v.sub, "g01 / X68000 is paused"), 0);
    char val[64];
    openProfileList(m);
    CHECK_EQ(m.inProfileList(), 1);
    CHECK_EQ(h.lists, 1);
    CHECK_EQ(at(m, "g01"), 1); // 動いているものから始める
    m.buildView(v);
    CHECK_EQ((int)v.kind, (int)Menu::View::FILES);
    CHECK_EQ(strcmp(v.sub, "now: g01"), 0);
    CHECK_EQ(v.total, 47); // pix68k.cfg、g00-g44、human (MAX_ROWS より多い)
    CHECK_EQ(v.count, Menu::MAX_ROWS);
    CHECK_EQ(v.first, 0);
    CHECK_EQ(strcmp(v.rows[0].label, "pix68k.cfg"), 0);
    CHECK_EQ(strcmp(v.rows[1].label, "g00"), 0);
    CHECK_EQ(strcmp(v.rows[2].value, "ゲームの題"), 0);
    CHECK_EQ(strcmp(v.rows[3].value, "日本語 ｱｲ"), 0);
    // 下の行まで動く。どこにいても、選んでいる行が 1 つだけ入っている
    for (int i = 0; i < 47; i++) {
        m.buildView(v);
        int sel = 0;
        for (int k = 0; k < v.count; k++)
            if (v.rows[k].selected) {
                sel++;
                CHECK_EQ(strcmp(v.rows[k].label, m.currentLabel()), 0);
            }
        CHECK_EQ(sel, 1);
        CHECK_EQ(v.first >= 0 && v.first + v.count <= v.total, 1);
        m.key(mk::DOWN);
    }
    CHECK_EQ(at(m, "g01"), 1); // 1 周した
    m.key(mk::UP), m.key(mk::UP), m.key(mk::UP);
    CHECK_EQ(at(m, "human"), 1);
    m.buildView(v);
    CHECK_EQ(v.first, 47 - Menu::MAX_ROWS);
    m.key(mk::HOME);
    CHECK_EQ(at(m, "pix68k.cfg"), 1);
    m.key(0x0b); // H
    CHECK_EQ(at(m, "human"), 1);
    m.key(mk::PAGE_UP);
    CHECK_EQ(at(m, "g35"), 1);
    m.key(mk::PAGE_DOWN), m.key(mk::PAGE_DOWN);
    CHECK_EQ(at(m, "human"), 1);
    // 確かめは No から。No でも Esc でも一覧に戻り、行は変わらない
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "No"), 1);
    m.buildView(v);
    CHECK_EQ(strcmp(v.title, "Restart with human?"), 0);
    CHECK_EQ(strcmp(v.rows[1].label, "Yes, restart"), 0);
    CHECK_EQ(v.status[0], 0);
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "human"), 1);
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ESC);
    CHECK_EQ(at(m, "human"), 1);
    CHECK_EQ(h.starts, 0);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "Boot profile"), 1);
    CHECK_EQ(strcmp(m.currentValue(val, sizeof val), "g01"), 0);
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "g01"), 1); // 開き直すと、動いているものから
    CHECK_EQ(h.lists, 2);
    // profile.sel に書けない: 再起動せず、理由を出して残る
    h.refuse = "cannot write profile.sel; not restarted";
    m.key(mk::DOWN), m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(h.starts, 1);
    CHECK_EQ(m.isOpen(), 1);
    CHECK_EQ(m.restartRequested(), 0);
    CHECK_EQ(strcmp(m.status(), h.refuse), 0);
    CHECK_EQ(at(m, "Yes, restart"), 1);
    m.key(mk::ESC);
    CHECK_EQ(m.status()[0], 0);
    // ディスクを書き戻せない: 1 回は断り、続けて選べば進む。間に戻ったら、また断る
    h.refuse = nullptr;
    h.cannotWrite = true;
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 1);
    m.key(mk::ESC), m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 1);
    m.key(mk::ENTER);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(m.restartRequested(), 1);
    CHECK_EQ(strcmp(h.chosen, "g02"), 0);
    h.cannotWrite = false;
    // 保存していない変更: Yes が保存もすることを出し、変えた値を渡す。先頭の行は空の名前 (pix68k.cfg だけ)
    pagedOpen(m);
    CHECK_EQ(m.restartRequested(), 0);
    moveTo(m, "System");
    m.key(mk::ENTER);
    moveTo(m, "RAM");
    const int ram = m.pending().ramMB;
    m.key(mk::RIGHT);
    moveTo(m, "Boot profile");
    m.key(mk::ENTER), m.key(mk::HOME), m.key(mk::ENTER);
    m.buildView(v);
    CHECK_EQ(strcmp(v.title, "Restart with pix68k.cfg?"), 0);
    CHECK_EQ(strcmp(v.rows[1].label, "Yes, save and restart"), 0);
    // 書き込む先 (動いている組み合わせ) を出す
    char saved[64];
    MenuText savedTo(saved, sizeof saved);
    savedTo.add("save writes to ").add(h.current);
    CHECK_EQ(strcmp(v.status, saved), 0);
    m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.restartRequested(), 1);
    CHECK_EQ(h.chosen[0], 0);
    CHECK_EQ(h.with.ramMB, ram + 1);
    CHECK_EQ(h.restarts, 0);
    // 一覧でメニューのキー: 変更がなければそのまま閉じる
    openProfileList(m);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    CHECK_EQ(m.restartRequested(), 0);
    // 読めない、動いているもののファイルが消えている (先頭から始める)
    h.readable = false;
    h.count = 0;
    openProfileList(m);
    CHECK_EQ(at(m, "pix68k.cfg"), 1);
    CHECK_EQ(strcmp(m.status(), "cannot read the profiles"), 0);
    m.key(mk::DOWN), m.key(mk::UP), m.key(mk::PAGE_DOWN), m.key(mk::END);
    CHECK_EQ(at(m, "pix68k.cfg"), 1);
    // 上限を超えても、動いているものは残る
    h.readable = true;
    h.count = PROFILE_MAX + 5;
    h.current = "human";
    openProfileList(m);
    CHECK_EQ(at(m, "human"), 1);
    m.buildView(v);
    CHECK_EQ(v.total, PROFILE_MAX + 1);
    CHECK_EQ(strcmp(m.status(), "too many profiles; 6 not listed"), 0);
    // 文字の行: 長い題でも行からはみ出さず、選んだ行が入る
    static char lines[Menu::MAX_ROWS][Menu::LINE_BYTES];
    int hl = -1;
    const int n = m.linesForTest(lines, hl);
    CHECK_EQ(n <= Menu::MAX_ROWS && hl >= 0, 1);
    CHECK_EQ(strncmp(lines[hl], " human", 6), 0);
    // ページに分けない並びでも選べる
    h.classic = true;
    h.count = 3;
    h.current = "";
    m.key(mk::SCROLL_LOCK);
    pagedOpen(m);
    CHECK_EQ(moveTo(m, "Boot profile"), true);
    CHECK_EQ(strcmp(m.currentValue(val, sizeof val), "pix68k.cfg"), 0);
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    m.linesForTest(lines, hl);
    CHECK_EQ(strcmp(lines[0], "Restart with g00?"), 0);
    CHECK_EQ(strcmp(lines[hl], " No"), 0);
    m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(strcmp(h.chosen, "g00"), 0);
    CHECK_EQ(m.restartRequested(), 1);
}

// 一覧の絵: カーソルを動かしたときの描き直しが、すべて描いた絵と同じ (題が "on" の行も、スイッチにしない)
void testPaintProfiles() {
    static Menu::View v;
    static uint8_t memory[MenuGlyphCache::BYTES + 8];
    static MenuGlyphCache g;
    g.init((void*)(((uintptr_t)memory + 7) & ~(uintptr_t)7));
    const int w = 768, h = 512;
    static uint32_t all[w * h], part[w * h];
    for (MenuLook look : {MenuLook::SMOOTH, MenuLook::DOTS}) {
        ProfileHost host;
        Menu m(host);
        openProfileList(m);
        MenuPainter p(look), q(look);
        m.buildView(v);
        memset(part, 0, sizeof part);
        p.draw(part, w, w, h, v, &g);
        for (int i = 0; i < 60; i++) {
            m.key(i < 50 ? mk::DOWN : mk::UP);
            m.buildView(v);
            memset(all, 0, sizeof all);
            q.draw(all, w, w, h, v, &g);
            MenuPainter::Rect r[MenuPainter::MAX_RECTS];
            const int n = p.movedRects(w, h, v, r);
            CHECK_EQ(n > 0, 1);
            for (int k = 0; k < n; k++) {
                for (int y = r[k].y0; y < r[k].y1; y++)
                    for (int x = r[k].x0; x < r[k].x1; x++) part[y * w + x] = 0;
                p.draw(part, w, w, h, v, &g, 0, nullptr, 0, &r[k]);
            }
            CHECK_EQ(memcmp(all, part, sizeof all), 0);
        }
    }
}

// 名前を打つページ: 同じ行の中で字を移っただけでも描き直す (行の番号だけを見て、描かずに済ませない)
void testPaintNameEditor() {
    static Menu::View v;
    static uint32_t px[768 * 512];
    struct : ProfileHost {
        bool canSaveProfile() const override { return true; }
    } host;
    Menu m(host);
    pagedOpen(m);
    moveTo(m, "Save settings");
    m.key(mk::ENTER), m.key(mk::DOWN), m.key(mk::ENTER);
    CHECK_EQ(m.inNameEditor(), 1);
    MenuPainter p(MenuLook::DOTS);
    for (uint8_t u : {mk::RIGHT, mk::UP, mk::RIGHT, mk::ENTER, mk::BACKSPACE}) {
        m.buildView(v);
        p.draw(px, 768, 768, 512, v, nullptr);
        m.key(u);
        m.buildView(v);
        MenuPainter::Rect r[MenuPainter::MAX_RECTS];
        CHECK_EQ(p.movedRects(768, 512, v, r), 0); // 0 なら、呼ぶ側が全部描く
    }
}

// State のページの Load state (#788)
void testLoadState() {
    printf("load state row\n");
    struct Host : PagedHost {
        uint64_t now = 0;
        bool dated = false, undo = false;
        int undos = 0;
        uint64_t clockMs() override { return now; }
        bool stateTime(int, MenuTime& t) override {
            t = {2026, 1, 2, 3, 4};
            return dated;
        }
        bool hasLoadUndo() override { return undo; }
        bool undoLoad(MenuText&) override { return undos++, undo; }
    };
    static Menu::View v;
    const unsigned KNOWN = MenuHost::STATE_KNOWN, USED = KNOWN | MenuHost::STATE_USED;
    const auto openState = [](Menu& m) {
        pagedOpen(m);
        moveTo(m, "State");
        m.key(mk::ENTER);
    };
    const auto row = [](Menu& m, int item) -> const Menu::ViewRow& {
        m.buildView(v);
        for (int i = 0; i < v.count; i++)
            if (v.rows[i].item == item) return v.rows[i];
        failures++;
        return v.rows[0];
    };
    {
        Host h;
        Menu m(h);
        h.now = 1000;
        h.slotFiles[0] = KNOWN;
        pagedOpen(m);
        m.buildView(v);
        for (int i = 0; i < v.count; i++) CHECK_EQ(v.rows[i].item == Menu::I_LOAD_STATE, false); // 最初のページにはない
        moveTo(m, "State");
        m.key(mk::ENTER);
        CHECK_EQ(strcmp(m.currentLabel(), "Save state"), 0); // 空のスロット
        m.buildView(v);
        CHECK_EQ(v.rows[0].item, Menu::I_LOAD_STATE); // 一番上
        CHECK_EQ(v.rows[0].dim, true);
        CHECK_EQ(strcmp(v.rows[0].value, "0 (empty)"), 0);
        m.key(mk::UP); // 空: 決定しても何も起きない
        CHECK_EQ(strcmp(m.currentLabel(), "Load state"), 0);
        for (h.now = 5000; h.now < 9000; h.now += 1000) m.key(mk::ENTER);
        CHECK_EQ(h.loads, 0);
        CHECK_EQ(m.isOpen(), 1);
        m.buildView(v);
        CHECK_EQ(v.status[0], 0);
        m.key(mk::SCROLL_LOCK);
        h.slotFiles[0] = USED;
        openState(m);
        CHECK_EQ(row(m, Menu::I_LOAD_STATE).dim, false);
        CHECK_EQ(strcmp(row(m, Menu::I_LOAD_STATE).value, "0 (saved)"), 0); // 日時が分からない
        m.key(mk::SCROLL_LOCK);
        h.dated = true;
        openState(m);
        CHECK_EQ(strcmp(row(m, Menu::I_LOAD_STATE).value, "0 (2026-01-02 03:04)"), 0);
        m.key(mk::SCROLL_LOCK);
        h.slotFiles[0] = 0; // SD カードを読めず分からない: 選べる
        openState(m);
        CHECK_EQ(row(m, Menu::I_LOAD_STATE).dim, false);
        CHECK_EQ(strcmp(m.currentLabel(), "Load state"), 0);
    }
    // State のページに入る前からの連打では、止まるまで読み込まない
    {
        Host h;
        Menu m(h);
        h.slotFiles[0] = USED;
        h.loadsOk = true;
        h.now = 1000;
        openState(m);
        CHECK_EQ(strcmp(m.currentLabel(), "Load state"), 0);
        for (int i = 0; i < 20; i++) {
            h.now += i % 2 ? 100 : 299;
            m.key(mk::ENTER);
        }
        CHECK_EQ(h.loads, 0);
        CHECK_EQ(m.isOpen(), 1);
        h.now += 300;
        m.key(mk::ENTER);
        CHECK_EQ(h.loads, 1);
        CHECK_EQ(m.isOpen(), 0);
        // 描くのに時間がかかったら、入ってはじめて描き終えたときから数える。そのあと描き直しても、数え直さない
        openState(m);
        h.now += 500;
        m.drawn();
        m.key(mk::ENTER);
        CHECK_EQ(h.loads, 1);
        h.now += 299;
        m.drawn();
        h.now += 1;
        m.key(mk::ENTER);
        CHECK_EQ(h.loads, 2);
    }
    // Undo last load: 読み込んでいなければ暗い。戻したら閉じる
    {
        Host h;
        Menu m(h);
        h.slotFiles[0] = USED;
        openState(m);
        static const int kOrder[] = {Menu::I_LOAD_STATE, Menu::I_SAVE_STATE, Menu::I_SLOT, Menu::I_UNDO_LOAD, Menu::I_SWAP_STATE, Menu::I_PAGE_BACK};
        m.buildView(v);
        CHECK_EQ(v.count, 6);
        for (int i = 0; i < 6; i++) CHECK_EQ(v.rows[i].item, kOrder[i]);
        CHECK_EQ(row(m, Menu::I_UNDO_LOAD).dim, true);
        CHECK_EQ(row(m, Menu::I_SWAP_STATE).dim, true);
        moveTo(m, "Undo last load");
        m.key(mk::ENTER);
        CHECK_EQ(m.isOpen(), 1);
        h.undo = true;
        CHECK_EQ(row(m, Menu::I_UNDO_LOAD).dim, false);
        m.key(mk::ENTER);
        CHECK_EQ(h.undos, 2);
        CHECK_EQ(m.isOpen(), 0);
    }
}

// 行を覚える、頭文字での移動、数字でのスロットの選択
void testPaged() {
    PagedHost host;
    Menu m(host);
    const auto at = [&m](const char* label) { return strcmp(m.currentLabel(), label) == 0; };
    const unsigned KNOWN = MenuHost::STATE_KNOWN, USED = KNOWN | MenuHost::STATE_USED;
    host.loadsOk = true;
    for (unsigned& f : host.slotFiles) f = KNOWN;
    pagedOpen(m);
    CHECK_EQ(at("FD0"), 1);
    m.key(0x16); // S
    CHECK_EQ(at("State"), 1);
    m.key(0x16);
    CHECK_EQ(at("Sound"), 1);
    m.key(0x16);
    CHECK_EQ(at("System"), 1);
    m.key(0x16);
    CHECK_EQ(at("Save settings"), 1);
    m.key(0x16); // 頭に戻る
    CHECK_EQ(at("State"), 1);
    m.key(0x1d); // Z で始まる項目はない
    CHECK_EQ(at("State"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at("Save state"), 1); // 空のスロット: 保存から
    m.key(0x22); // 5
    m.key(mk::ENTER);
    CHECK_EQ(host.saves, 1);
    CHECK_EQ(host.lastSlot, 5);
    CHECK_EQ(m.isOpen(), 1);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    // 開き直すと、前に選んだ State から。ステートがあれば、State のページは Load state から。スロットは 5 のまま
    host.slotFiles[5] = USED;
    pagedOpen(m);
    CHECK_EQ(at("State"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at("Load state"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(host.loads, 1);
    CHECK_EQ(host.lastSlot, 5);
    CHECK_EQ(m.isOpen(), 0);
    pagedOpen(m);
    CHECK_EQ(at("State"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at("Load state"), 1);
    m.key(mk::DOWN);
    CHECK_EQ(at("Save state"), 1);
    m.key(mk::ESC);
    CHECK_EQ(at("State"), 1); // 開いている間は、元の行に戻る
    m.key(mk::ENTER);
    CHECK_EQ(at("Load state"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(host.loads, 2);
    CHECK_EQ(m.isOpen(), 0);
    testLoadState();
    for (unsigned& f : host.slotFiles) f = KNOWN;
    // スロットの中身と控え (#788)。上下左右と Enter だけで、スロットを選び、保存し、上書きする前に戻せる
    {
        PagedHost h;
        Menu s(h);
        char val[64];
        h.slotFiles[0] = MenuHost::STATE_KNOWN | MenuHost::STATE_USED;
        h.slotFiles[1] = MenuHost::STATE_KNOWN;
        h.slotFiles[2] = 7;
        pagedOpen(s);
        moveTo(s, "State");
        CHECK_EQ(h.looks, 0); // State のページを開くまで SD カードを読まない
        s.key(mk::ENTER);
        CHECK_EQ(h.looks, 1);
        CHECK_EQ(strcmp(s.currentLabel(), "Load state"), 0);
        s.key(mk::DOWN);
        s.key(mk::DOWN);
        CHECK_EQ(strcmp(s.currentLabel(), "State slot"), 0);
        CHECK_EQ(strcmp(s.currentValue(val, sizeof val), "0 (saved)"), 0);
        s.key(mk::RIGHT);
        CHECK_EQ(strcmp(s.currentValue(val, sizeof val), "1 (empty)"), 0);
        s.key(mk::DOWN);
        s.key(mk::DOWN);
        CHECK_EQ(strcmp(s.currentLabel(), "Undo last save"), 0);
        CHECK_EQ(strcmp(s.currentValue(val, sizeof val), "(no backup)"), 0);
        s.key(mk::ENTER);
        CHECK_EQ(h.swaps, 1);
        CHECK_EQ(strcmp(s.status(), "no backup"), 0);
        s.key(0x1f); // 2
        CHECK_EQ(strcmp(s.currentLabel(), "Undo last save"), 0);
        CHECK_EQ(strcmp(s.currentValue(val, sizeof val), "backup"), 0);
        s.key(mk::ENTER);
        CHECK_EQ(h.swaps, 2);
        CHECK_EQ(h.lastSlot, 2);
        CHECK_EQ(strcmp(s.status(), "swapped with the backup"), 0);
        CHECK_EQ(s.isOpen(), 1);
        // 中身のあるスロットへの保存でも尋ねない (Enter 1 回)。保存したら中身を見直す
        moveTo(s, "Save state");
        const int before = h.looks;
        s.key(mk::ENTER);
        CHECK_EQ(h.saves, 1);
        CHECK_EQ(h.looks, before + 1);
        s.key(mk::SCROLL_LOCK);
    }
    // 覚えた項目が、次に開いたときにない: 先頭から (Clock は 68030 では出ない)
    pagedOpen(m);
    moveTo(m, "System");
    m.key(mk::ENTER);
    moveTo(m, "Clock");
    m.key(mk::SCROLL_LOCK);
    Settings s030;
    s030.cpu = 68030;
    m.open(s030, s030);
    CHECK_EQ(at("System"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at("CPU"), 1);
    m.key(mk::SCROLL_LOCK);
    pagedOpen(m);
    moveTo(m, "State");
    m.key(mk::ENTER);
    m.key(mk::SCROLL_LOCK);
    // 変更があって「Save and restart」と出ている行は、S で見つかり、R では見つからない
    {
        PagedHost h;
        h.savesOnRestart = true;
        Menu n(h);
        pagedOpen(n);
        moveTo(n, "System");
        n.key(mk::ENTER);
        moveTo(n, "RAM");
        n.key(mk::RIGHT);
        n.key(mk::ESC);
        n.key(0x16); // S: Save settings
        n.key(0x16);
        CHECK_EQ(strcmp(n.currentLabel(), "Restart"), 0);
        n.key(0x15); // R: Reset
        CHECK_EQ(strcmp(n.currentLabel(), "Reset"), 0);
        n.key(0x15);
        CHECK_EQ(strcmp(n.currentLabel(), "Reset"), 0);
    }
    // どちらの並びでも、すべての項目に出すページがある (足した項目の入れ忘れを見つける)
    for (int it = 0; it < Menu::I_COUNT; it++) {
        CHECK_EQ(Menu::placedForTest(it, MENU_LAYOUT_CLASSIC), true);
        if (!Menu::placedForTest(it, MENU_LAYOUT_PAGES)) printf("item %d is on no page\n", it);
        CHECK_EQ(Menu::placedForTest(it, MENU_LAYOUT_PAGES), true);
    }
    // Reset は覚えない (開いてすぐの Enter でリセットしない)
    pagedOpen(m);
    m.key(0x15); // R
    CHECK_EQ(at("Reset"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(host.resets, 1);
    pagedOpen(m);
    CHECK_EQ(at("State"), 1);
    m.key(mk::ESC);
    // どのページの項目も、並べる一覧のどれか 1 つにある (Restart は最初のページと System の両方)
    static const char* const kAll[] = {"HD0 (SASI)", "CD-ROM", "SCSI board", "Clock", "RAM", "Max speed", "FPU board", "MIDI board", "Sound mixer", "Scanlines", "OSD"};
    for (const char* want : kAll) {
        int found = 0;
        static const uint8_t kDown[] = {0, 1, 2, 3, 4, 5, 6, 7};
        for (uint8_t d : kDown) {
            PagedHost h;
            Menu n(h);
            pagedOpen(n);
            for (int i = 0; i < d; i++) n.key(mk::DOWN);
            if (d >= 2) n.key(mk::ENTER);
            static Menu::View v;
            n.buildView(v);
            for (int i = 0; i < v.count; i++) found += strcmp(v.rows[i].label, want) == 0;
            // System の中の Boards
            if (d == 7) {
                n.key(0x05);
                n.key(mk::ENTER);
                n.buildView(v);
                for (int i = 0; i < v.count; i++) found += strcmp(v.rows[i].label, want) == 0;
            }
        }
        if (found != 1) printf("%s: %d\n", want, found);
        CHECK_EQ(found, 1);
    }
}

// ページに分けた並びで、下のページから開いたページから戻る先、閉じる前の確かめ、更新、前の版に戻すページ
void testPagedReturn() {
    const auto at = [](Menu& m, const char* label) { return strcmp(m.currentLabel(), label) == 0; };
    const auto open = [](Menu& m, const char* page) {
        pagedOpen(m);
        moveTo(m, page);
        m.key(mk::ENTER);
    };
    PagedHost host;
    host.savesOnRestart = true;
    host.updateCheck = true;
    Menu m(host);
    open(m, "System");
    moveTo(m, "Boards");
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "FPU board"), 1);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "Boards"), 1);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "System"), 1);
    m.key(mk::ESC);
    CHECK_EQ(m.isOpen(), 0);
    open(m, "Sound");
    moveTo(m, "Sound mixer");
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "OPM"), 1);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "Sound mixer"), 1);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "Sound"), 1);
    m.key(mk::ESC);
    // 下のページのファイルの一覧から戻る
    open(m, "Disks / SCSI");
    moveTo(m, "HD0 (SASI)");
    m.key(mk::ENTER);
    m.key(mk::ESC);
    CHECK_EQ(at(m, "HD0 (SASI)"), 1);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    // 新しい版が見つかると、Check for update の下に Update が出る。No で System に戻る
    open(m, "System");
    CHECK_EQ(moveTo(m, "Check for update"), true);
    m.key(mk::ENTER);
    CHECK_EQ(m.takeUpdateCheck(), true);
    host.newVersion = "v9.9.9";
    m.updateChecked("v9.9.9 is available");
    CHECK_EQ(at(m, "Check for update"), 1);
    m.key(mk::DOWN);
    CHECK_EQ(at(m, "Update"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "No"), 1);
    m.key(0x1c); // Y を押しても、確かめるページでは動かない
    CHECK_EQ(at(m, "No"), 1);
    m.key(mk::ENTER);
    CHECK_EQ(at(m, "Update"), 1);
    CHECK_EQ(host.updatesStarted, 0);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.isOpen(), 0);
    // System のページで RAM を変えて、メニューのキーで閉じる: 尋ねる。Esc で System に戻り、もう一度なら保存して再起動
    open(m, "System");
    moveTo(m, "RAM");
    m.key(mk::RIGHT);
    m.key(mk::SCROLL_LOCK);
    CHECK_EQ(m.inLeavePrompt(), true);
    m.key(mk::ESC);
    CHECK_EQ(m.inLeavePrompt(), false);
    CHECK_EQ(at(m, "RAM"), 1);
    m.key(mk::SCROLL_LOCK);
    m.key(mk::ENTER);
    CHECK_EQ(host.restarts, 1);
    CHECK_EQ(host.saved.ramMB, m.pending().ramMB);
    CHECK_EQ(m.isOpen(), 0);
}

// 説明、再起動しないと反映されない変更の知らせ、操作の案内。説明は、8x16 の字で 320 画素の幅 (左右に余白を残す) に入る
void testPagedView() {
    PagedHost host;
    host.guide = MENU_GUIDE_PAD;
    Menu m(host);
    static Menu::View v;
    pagedOpen(m);
    m.buildView(v);
    CHECK_EQ(v.guide, MENU_GUIDE_PAD);
    CHECK_EQ(v.restartNeeded, 0);
    CHECK_EQ(v.help[0] != 0, 1);
    for (int i = 0; i < 3; i++) m.key(0x16);
    m.key(mk::ENTER);
    m.key(mk::DOWN); // Clock
    m.buildView(v);
    CHECK_EQ(v.rows[1].adjustable && v.rows[1].selected, 1);
    m.key(mk::RIGHT);
    m.buildView(v);
    CHECK_EQ(v.restartNeeded, 1);
    CHECK_EQ(v.rows[1].changed, 1);
    CHECK_EQ(v.status[0], 0);
    for (int p = 0; p < 8; p++) {
        Menu n(host);
        pagedOpen(n);
        for (int i = 0; i < p; i++) n.key(mk::DOWN);
        if (p >= 2) n.key(mk::ENTER);
        n.buildView(v);
        for (int i = v.count; i-- > 0;) {
            n.buildView(v);
            CHECK_EQ(strlen(v.help) <= 36, 1);
            n.key(mk::DOWN);
        }
    }
}

// カーソルを動かしただけのときの描き直し (movedRects() の範囲だけ) が、すべて描いた絵と同じになること。
// 板の外と、描き直す範囲の外に書かないこと
void testPaint() {
    static uint8_t memory[MenuGlyphCache::BYTES + 8];
    MenuGlyphCache glyphs;
    glyphs.init((void*)(((uintptr_t)memory + 7) & ~(uintptr_t)7));
    std::vector<uint8_t> cg(0xc0000);
    for (size_t i = 0; i < cg.size(); i++) cg[i] = (uint8_t)(i * 37 >> 3);
    glyphs.setCgrom(cg.data(), cg.size());
    static const struct {
        int w, h;
    } kSizes[] = {{1920, 1080}, {1920, 540}, {960, 540}, {768, 512}, {640, 480}, {640, 240}, {320, 240}, {160, 120}, {1920, 240}, {2560, 1440}, {100, 100}};
    static Menu::View v;
    for (const auto& z : kSizes) {
        const size_t n = (size_t)z.w * z.h;
        std::vector<uint32_t> under(n), a(n + 8, 0x12345678), b(n);
        for (size_t i = 0; i < n; i++) under[i] = 0xff000000u | (uint32_t)(i * 2654435761u >> 8);
        for (int page = 0; page < 9; page++) {
            PagedHost host;
            Menu m(host);
            pagedOpen(m);
            for (int i = 0; i < page; i++) m.key(mk::DOWN);
            if (page != 8) m.key(mk::ENTER);
            MenuPainter p(menuLookFor(z.w, z.h, true)), q(p.look());
            CHECK_EQ(p.look() == MenuLook::DOTS, z.h < 400);
            memcpy(a.data(), under.data(), n * 4);
            m.buildView(v);
            p.draw(a.data(), z.w, z.w, z.h, v, &glyphs, 0xff000000u, cg.data(), cg.size());
            if (z.w < 160) {
                CHECK_EQ(memcmp(a.data(), under.data(), n * 4), 0);
                continue;
            }
            const MenuPainter::Rect panel = p.panelRect();
            int partial = 0;
            static const uint8_t kKeys[] = {mk::DOWN, mk::DOWN, mk::UP, mk::END, mk::HOME, mk::PAGE_DOWN, mk::UP, mk::PAGE_UP, 0x16, 0x07};
            for (uint8_t key : kKeys) {
                CHECK_EQ(Menu::movesOnly(key), 1);
                m.key(key);
                m.buildView(v);
                MenuPainter::Rect r[MenuPainter::MAX_RECTS];
                const int count = p.movedRects(z.w, z.h, v, r);
                partial += count > 1;
                CHECK_EQ(count > 0, 1);
                for (int i = 0; i < count; i++) {
                    for (int y = r[i].y0; y < r[i].y1; y++)
                        memcpy(&a[(size_t)y * z.w + r[i].x0], &under[(size_t)y * z.w + r[i].x0], (size_t)(r[i].x1 - r[i].x0) * 4);
                    p.draw(a.data(), z.w, z.w, z.h, v, &glyphs, 0xff000000u, cg.data(), cg.size(), &r[i]);
                }
                // 同じ位置から始めて、すべて描く
                memcpy(b.data(), under.data(), n * 4);
                q = p;
                q.draw(b.data(), z.w, z.w, z.h, v, &glyphs, 0xff000000u, cg.data(), cg.size());
                CHECK_EQ(memcmp(a.data(), b.data(), n * 4), 0);
            }
            CHECK_EQ(partial > 0, 1);
            bool outside = true;
            for (int y = 0; y < z.h; y++)
                for (int x = 0; x < z.w; x++)
                    if ((x < panel.x0 || x >= panel.x1 || y < panel.y0 || y >= panel.y1) && a[(size_t)y * z.w + x] != under[(size_t)y * z.w + x]) outside = false;
            CHECK_EQ(outside, 1);
            CHECK_EQ(a[n], 0x12345678u);
        }
        // 値を変えたら、すべて描き直す
        if (z.w < 160) continue;
        PagedHost host;
        Menu m(host);
        MenuPainter p(menuLookFor(z.w, z.h, true));
        pagedOpen(m);
        m.key(0x16), m.key(mk::ENTER);
        m.buildView(v);
        p.draw(a.data(), z.w, z.w, z.h, v, &glyphs);
        m.key(0x20); // 3: スロットが変わる
        m.buildView(v);
        MenuPainter::Rect r[MenuPainter::MAX_RECTS];
        CHECK_EQ(p.movedRects(z.w, z.h, v, r), 0);
        CHECK_EQ(p.movedRects(z.w + 1, z.h, v, r), 0);
    }
}

// 上の testPaint() と同じ比べ方を、項目のページのほかで: 長い日本語の名前の一覧 (真ん中と頭の省略、40 行を超える数)、空の一覧、
// 閉じる前の確かめ、Wi-Fi、Bluetooth、Write XDF。倍率が 2 以上のドットの字でも
void testPaintPages() {
    static uint8_t memory[MenuGlyphCache::BYTES + 8];
    MenuGlyphCache glyphs;
    glyphs.init((void*)(((uintptr_t)memory + 7) & ~(uintptr_t)7));
    // すべての画素が塗られた字にして、行の外にはみ出す分が必ず見えるようにする
    std::vector<uint8_t> cg(0xc0000, 0xff);
    glyphs.setCgrom(cg.data(), cg.size());
    static const struct {
        int w, h;
        bool dots;
    } kSizes[] = {{1920, 1080, false}, {1920, 1080, true}, {1280, 720, true}, {640, 480, false}, {640, 480, true}, {1920, 540, true}, {640, 240, true}, {320, 240, true}, {160, 120, true}};
    enum { LONG_LIST, LONG_FOLDER, EMPTY, PROMPT, WIFI, BLUETOOTH, WRITE, WRITE_BAD, PAGES };
    static Menu::View v;
    for (const auto& z : kSizes) {
        const size_t n = (size_t)z.w * z.h;
        std::vector<uint32_t> under(n), a(n), b(n);
        for (size_t i = 0; i < n; i++) under[i] = 0xff000000u | (uint32_t)(i * 2654435761u >> 8);
        for (int page = 0; page < PAGES; page++) {
            PagedHost host;
            host.radio = true;
            host.files = page == LONG_LIST || page == LONG_FOLDER ? 60 : page == EMPTY ? -1 : 0;
            host.badLines = page == WRITE_BAD ? 10 : 0;
            host.writeUnit = 1;
            Menu m(host);
            pagedOpen(m);
            const auto enter = [&m](const char* label) {
                CHECK_EQ(moveTo(m, label), true);
                m.key(mk::ENTER);
            };
            if (page <= EMPTY) enter("FD0");
            if (page == LONG_FOLDER) m.key(mk::HOME), m.key(mk::DOWN), m.key(mk::ENTER);
            if (page == PROMPT) enter("System"), moveTo(m, "RAM"), m.key(mk::RIGHT), m.key(mk::SCROLL_LOCK);
            if (page == WIFI) enter("System"), enter("Wi-Fi");
            if (page == BLUETOOTH) enter("System"), enter("Bluetooth");
            if (page == WRITE || page == WRITE_BAD) enter("Disks / SCSI"), enter("Write XDF"), m.key(mk::DOWN), m.key(mk::ENTER);
            m.buildView(v);
            CHECK_EQ((int)v.kind, (int)(page <= EMPTY ? Menu::View::FILES : page == PROMPT ? Menu::View::PROMPT : Menu::View::TEXT));
            if (page == LONG_LIST) CHECK_EQ(v.total > Menu::MAX_ROWS, 1);
            if (page == LONG_FOLDER) CHECK_EQ(strlen(v.sub) > 40, 1);
            const auto draw = [&](MenuPainter& p, std::vector<uint32_t>& d, const MenuPainter::Rect* clip) {
                p.draw(d.data(), z.w, z.w, z.h, v, z.dots ? nullptr : &glyphs, 0xff000000u, cg.data(), cg.size(), clip);
            };
            MenuPainter p(z.dots ? MenuLook::DOTS : MenuLook::SMOOTH), q(p.look());
            a = under;
            draw(p, a, nullptr);
            int partial = 0;
            static const uint8_t kKeys[] = {mk::DOWN, mk::UP, mk::DOWN, mk::DOWN, mk::UP, mk::PAGE_DOWN, mk::PAGE_DOWN, mk::UP, mk::UP, mk::END, mk::UP, mk::UP, mk::HOME, mk::DOWN};
            for (uint8_t key : kKeys) {
                m.key(key);
                m.buildView(v);
                MenuPainter::Rect r[MenuPainter::MAX_RECTS];
                const int count = p.movedRects(z.w, z.h, v, r);
                partial += count > 1;
                for (int i = 0; i < count; i++) {
                    for (int y = r[i].y0; y < r[i].y1; y++)
                        memcpy(&a[(size_t)y * z.w + r[i].x0], &under[(size_t)y * z.w + r[i].x0], (size_t)(r[i].x1 - r[i].x0) * 4);
                    draw(p, a, &r[i]);
                }
                if (count == 0) a = under, draw(p, a, nullptr);
                b = under;
                q = p;
                draw(q, b, nullptr);
                if (a != b) printf("%dx%d dots %d page %d key %02x\n", z.w, z.h, z.dots, page, key);
                CHECK_EQ(a == b, 1);
            }
            if (page != EMPTY && page != WIFI && page != BLUETOOTH) CHECK_EQ(partial > 0, 1);
            if (page != WRITE && page != WRITE_BAD) continue;
            // 質問と No / Yes は、いつも見える (書き換えると絵が変わる)。ほかの行は、入らない分の数を出す
            CHECK_EQ(v.pinned, 3);
            CHECK_EQ(strcmp(v.rows[v.count - 2].label, "No"), 0);
            a = under;
            q = MenuPainter(p.look());
            draw(q, a, nullptr);
            for (int i = 0; i < 3; i++) {
                char keep[Menu::LINE_BYTES];
                copyString(keep, sizeof keep, v.rows[v.count - 1 - i].label);
                copyString(v.rows[v.count - 1 - i].label, Menu::LINE_BYTES, "#");
                b = under;
                q = MenuPainter(p.look());
                draw(q, b, nullptr);
                CHECK_EQ(a != b, 1);
                copyString(v.rows[v.count - 1 - i].label, Menu::LINE_BYTES, keep);
            }
        }
    }
}

// 描いた絵に、字 text があるか。字の絵は 8x16 のドット (DOTS は Spleen、SMOOTH は下の PlainGlyphs) なので、明るい画素が
// 字のドットとちょうど合う場所を探す。sx / sy は 1 ドットの画素の数
bool seen(const std::vector<uint32_t>& a, int w, int h, const char* text, int sx, int sy, int y0, int y1) {
    const int n = (int)strlen(text);
    std::vector<uint32_t> bits((size_t)n * 8 * 16);
    for (int i = 0; i < n; i++) {
        const uint16_t cell = (uint8_t)text[i];
        if (cell != ' ') drawCells(bits.data(), n * 8, n * 8, 16, i * 8, 0, &cell, 1, 1, 1, nullptr, 0);
    }
    const auto lit = [&a, w](int x, int y) {
        const uint32_t p = a[(size_t)y * w + x];
        return (p >> 16 & 255) >= 0x80 && (p >> 8 & 255) >= 0x80;
    };
    for (int y = y0; y + 16 * sy <= h && y + 16 * sy <= y1; y++)
        for (int x = 0; x + n * 8 * sx <= w; x++) {
            bool same = true;
            for (int j = 0; same && j < 16; j++)
                for (int i = 0; same && i < n * 8; i++) same = (bits[(size_t)j * n * 8 + i] != 0) == lit(x + i * sx, y + j * sy);
            if (same) return true;
        }
    return false;
}
// SMOOTH の描き方で、どの大きさでも 8x16 のドットの字を渡す (seen() で読むため)
struct PlainGlyphs : MenuGlyphs {
    uint8_t dots[128][8 * 16];
    MenuGlyph g[128];
    PlainGlyphs() {
        for (int c = 0; c < 128; c++) {
            uint32_t bits[8 * 16] = {};
            const uint16_t cell = (uint16_t)c;
            if (c > ' ' && c < 127) drawCells(bits, 8, 8, 16, 0, 0, &cell, 1, 1, 1, nullptr, 0);
            for (int i = 0; i < 8 * 16; i++) dots[c][i] = bits[i] ? 255 : 0;
            g[c].a = dots[c], g[c].w = 8, g[c].h = 16, g[c].y0 = -12, g[c].adv = 8 * 64;
        }
    }
    const MenuGlyph* glyph(uint32_t cp, int, int) override { return cp < 128 ? &g[cp] : nullptr; }
    const MenuGlyph* icon(MenuIcon, int, int) override { return nullptr; }
};

// 全体を描いた絵に、選んでいる行の名前と値、見出しが実際に描かれていること (描き直しの比べ方では、どちらの絵にも
// ない字を見つけられない)。対応するいちばん小さい画面 (320x240) と、よく使う大きさで見る。160x120 は番号と名前だけ
void testPaintShowsText() {
    static PlainGlyphs plain;
    static const struct {
        int w, h;
    } kSizes[] = {{320, 240}, {640, 240}, {640, 480}, {1280, 720}, {160, 120}};
    static Menu::View v;
    for (const auto& z : kSizes) {
        std::vector<uint32_t> a((size_t)z.w * z.h);
        const bool tiny = z.w < 320;
        MenuPainter p(menuLookFor(z.w, z.h, true));
        const bool dots = p.look() == MenuLook::DOTS;
        const MenuPainter::Metrics mt = MenuPainter::metrics(p.look(), z.w, z.h);
        const int sy = dots ? mt.px / 16 : 1, sx = dots ? sy * mt.xs : 1;
        const auto draw = [&](Menu& m) {
            m.buildView(v);
            std::fill(a.begin(), a.end(), 0xff000000u);
            p.draw(a.data(), z.w, z.w, z.h, v, &plain, 0xff000000u);
        };
        const auto has = [&](const char* text, bool title = false) {
            const bool ok = seen(a, z.w, z.h, text, sx, sy, title ? 0 : mt.listY, title ? mt.listY : mt.listY + mt.rows * mt.rowH);
            if (!ok) printf("%dx%d: \"%s\" is not drawn\n", z.w, z.h, text);
            CHECK_EQ(ok, 1);
        };
        const auto enter = [](Menu& m, const char* label) {
            CHECK_EQ(moveTo(m, label), true);
            m.key(mk::ENTER);
        };
        PagedHost host;
        host.radio = true;
        // どのページの、どの項目を選んでも、名前と値が見える
        static const char* const kPages[] = {"", "State", "Disks / SCSI", "Input", "Display", "Sound", "System", "Boards", "Sound mixer"};
        for (const char* page : kPages) {
            Menu m(host);
            pagedOpen(m);
            if (strcmp(page, "Boards") == 0) enter(m, "System");
            if (strcmp(page, "Sound mixer") == 0) enter(m, "Sound");
            if (page[0]) enter(m, page);
            m.buildView(v);
            for (int i = 0; i < v.count; i++, m.key(mk::DOWN)) {
                draw(m);
                const Menu::ViewRow& r = v.rows[i];
                CHECK_EQ(r.selected, true);
                const bool volume = Menu::isVolume(r.item);
                if (tiny && !volume && r.item != Menu::I_SLOT) continue;
                if (!tiny || strcmp(r.label, "Mercury PCM") != 0) has(r.label);
                if (volume) {
                    char val[Menu::LINE_BYTES];
                    const char* s = strchr(r.value, ']') + 1;
                    while (*s == ' ') s++;
                    copyString(val, sizeof val, s);
                    if (char* e = strstr(val, " dB"); e && tiny) e[3] = 0;
                    has(val);
                } else if (r.value[0] && (dots || (strcmp(r.value, "on") != 0 && strcmp(r.value, "off") != 0))) {
                    has(r.value);
                }
            }
        }
        // 右を押すとスロットの番号が変わる
        {
            Menu m(host);
            pagedOpen(m);
            enter(m, "State");
            moveTo(m, "State slot");
            for (int slot = 1; slot < 10; slot++) {
                m.key(mk::RIGHT);
                draw(m);
                const char want[] = {(char)('0' + slot), 0};
                CHECK_EQ(strcmp(v.rows[2].value, want), 0);
                has(want);
            }
        }
        if (tiny) continue;
        // 「[」で始まるファイル名は、音量の棒にしない
        {
            PagedHost h;
            copyString(h.disk[0], sizeof h.disk[0], "[Disk 1] Game.xdf");
            Settings s;
            s.cpu = 68000;
            copyString(s.fd[0], sizeof s.fd[0], "[Disk 1] Game.xdf");
            copyString(s.hd0, sizeof s.hd0, "[A.hdf");
            Menu m(h);
            m.open(s, s);
            draw(m);
            has("[Disk 1] Game.xdf");
            enter(m, "Disks / SCSI");
            draw(m);
            has("[A.hdf");
        }
        // Wi-Fi と Bluetooth の見出し。消す確かめのあいだも、消す SSID (32 桁まで) が見える
        {
            Menu m(host);
            pagedOpen(m);
            enter(m, "System");
            enter(m, "Bluetooth");
            draw(m);
            has("Bluetooth", true);
        }
        static const char* const kSsids[] = {"home", "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345", "a (Esc: b) c", "on"};
        for (const char* ssid : kSsids) {
            PagedHost h;
            h.radio = true;
            snprintf(h.wifi.cfg, sizeof h.wifi.cfg, "network={\n\tssid=\"%s\"\n\tpsk=\"password\"\n}\n", ssid);
            Menu m(h);
            pagedOpen(m);
            enter(m, "System");
            enter(m, "Wi-Fi");
            draw(m);
            has("Wi-Fi", true);
            enter(m, "Saved networks");
            draw(m);
            has("Saved Wi-Fi networks", true);
            has(ssid);
            m.key(mk::ENTER);
            enter(m, "Delete");
            draw(m);
            CHECK_EQ(strcmp(v.title, ssid), 0);
            has(ssid, true);
            has("Delete (Enter again)");
            enter(m, "Change password");
            draw(m);
            has("Wi-Fi: password", true);
            if (strlen(ssid) >= 32) continue;
            // SSID の行だけを見る (「on」は「Save and connect」にも入っている。スイッチの絵にしていないこと)
            int k = 0;
            while (k < v.count && strncmp(v.rows[k].label, " SSID ", 6) != 0) k++;
            CHECK_EQ(k < v.count && v.total <= mt.rows, 1);
            const int y = mt.listY + k * mt.rowH;
            CHECK_EQ(seen(a, z.w, z.h, ssid, sx, sy, y, y + mt.rowH), 1);
        }
    }
}

// USB MIDI の機器を選ぶ項目 (midi_usb_device=、#649)
void testMidiDevice() {
    printf("midi device\n");
    struct Host : PagedHost {
        std::vector<UsbMidiId> ids;
        bool usbMidiDevice(int i, UsbMidiId& id) const override {
            if (i < 0 || i >= (int)ids.size() || ids[(size_t)i].vendor == 0) return false; // 0 は、出力のない機器
            id = ids[(size_t)i];
            return true;
        }
    } h;
    static Menu::View v;
    const auto open = [](Menu& m, const char* device, const char* running = nullptr) {
        Settings s;
        s.cpu = 68000;
        s.midi = 1;
        s.midiOut = 6;
        copyString(s.midiUsbDevice, sizeof s.midiUsbDevice, device);
        Settings r = s;
        if (running) copyString(r.midiUsbDevice, sizeof r.midiUsbDevice, running);
        m.open(r, s);
        moveTo(m, "Sound");
        m.key(mk::ENTER);
        CHECK_EQ(moveTo(m, "MIDI device"), true);
    };
    const auto shows = [](const Menu& m, const char* value, bool changed) {
        m.buildView(v);
        const Menu::ViewRow* r = nullptr;
        for (int i = 0; i < v.count; i++)
            if (v.rows[i].selected) r = &v.rows[i];
        const bool ok = r != nullptr && strcmp(r->value, value) == 0 && r->changed == changed && r->adjustable;
        if (!ok) printf("want \"%s\" %d, got \"%s\" %d\n", value, changed, r ? r->value : "", r ? r->changed : 0);
        CHECK_EQ(ok, true);
    };
    // 何もつながっていない
    {
        Menu m(h);
        open(m, "");
        shows(m, "No. 1 (not found)", false);
        m.key(mk::RIGHT);
        shows(m, "No. 1 (not found)", false);
        open(m, "1A86:752D"); // 保存してある機器は、外れていても選び直せる
        shows(m, "1a86:752d (not found)", false);
        m.key(mk::RIGHT);
        shows(m, "No. 1 (not found)", true);
        m.key(mk::LEFT);
        shows(m, "1a86:752d (not found)", false);
    }
    // ミキサーと変換ケーブル。同じ ID が 2 つと、出力のない機器もある
    h.ids = {{0x0499, 0x1757, ""}, {0, 0, ""}, {0x1a86, 0x752d, ""}, {0x1a86, 0x752d, ""}}; // 名前なし
    {
        Menu m(h);
        open(m, "1"); // 「1」と書いてあれば、戻したときに変更なしになる
        shows(m, "No. 1 0499:1757", false);
        m.key(mk::RIGHT);
        shows(m, "0499:1757", true);
        m.key(mk::RIGHT);
        shows(m, "1a86:752d", true);
        CHECK_EQ(strcmp(m.pending().midiUsbDevice, "1a86:752d"), 0);
        m.key(mk::RIGHT);
        shows(m, "No. 1 0499:1757", false);
        m.key(mk::LEFT);
        shows(m, "1a86:752d", true);
        // 番号で選んであれば、その番号も残す
        open(m, "4");
        shows(m, "No. 4 1a86:752d", false);
        m.key(mk::RIGHT);
        shows(m, "No. 1 0499:1757", true);
        m.key(mk::LEFT);
        shows(m, "No. 4 1a86:752d", false);
        open(m, "2");
        shows(m, "No. 2 (not found)", false);
        // 動いている設定と、保存してある設定が違う
        open(m, "1a86:752d", "");
        shows(m, "1a86:752d", true);
        m.key(mk::RIGHT);
        shows(m, "No. 1 0499:1757", false);
    }
    // 機器の名前。ID は説明の行に出す
    h.ids = {{0x0499, 0x1757, "Yamaha AG06MK2"}, {0, 0, ""}, {0x1a86, 0x752d, "USB MIDI Interface"}, {0x1234, 0xabcd, "\x1b[31m A  very\tlong \xe3\x81\x82 product name "}};
    {
        Menu m(h);
        open(m, "");
        shows(m, "No. 1 Yamaha AG06MK2", false);
        CHECK_EQ(strcmp(v.help, "USB 0499:1757. After restart"), 0);
        m.key(mk::RIGHT);
        shows(m, "Yamaha AG06MK2", true);
        m.key(mk::RIGHT);
        shows(m, "USB MIDI Interface", true);
        CHECK_EQ(strcmp(v.help, "USB 1a86:752d. After restart"), 0);
        CHECK_EQ(strcmp(m.pending().midiUsbDevice, "1a86:752d"), 0); // 書くのは ID
        m.key(mk::RIGHT);
        shows(m, "[31m A verylong pr...", true); // 見えない字を除き、21 字に切る
        open(m, "3");
        shows(m, "No. 3 USB MIDI Int...", false);
        open(m, "1a86:ffff");
        shows(m, "1a86:ffff (not found)", false);
        CHECK_EQ(strcmp(v.help, "USB 1a86:ffff. After restart"), 0);
        open(m, "2");
        shows(m, "No. 2 (not found)", false);
        CHECK_EQ(strcmp(v.help, "USB MIDI device. After restart"), 0);
        // 終わりの 0 がない名前でも、読みすぎない
        memset(h.ids[0].name, 'x', sizeof h.ids[0].name);
        open(m, "1");
        shows(m, "No. 1 xxxxxxxxxxxx...", false);
        h.ids[0] = {0x0499, 0x1757, "Yamaha AG06MK2"};
    }
    // USB MIDI を選んでいるときだけ出す
    {
        Menu m(h);
        open(m, "");
        moveTo(m, "MIDI out");
        m.key(mk::LEFT);
        m.buildView(v);
        for (int i = 0; i < v.count; i++) CHECK_EQ(strcmp(v.rows[i].label, "MIDI device") != 0, true);
        moveTo(m, "MIDI out");
        m.key(mk::RIGHT);
        CHECK_EQ(moveTo(m, "MIDI device"), true);
    }
    // 絵のメニューでも、対応するいちばん小さい画面 (320x240) から、いちばん長い値と説明が見える
    static PlainGlyphs plain;
    static const struct {
        int w, h;
    } kSizes[] = {{320, 240}, {640, 240}, {640, 480}, {768, 512}, {1280, 720}};
    static const struct {
        const char *device, *value, *help;
    } kTexts[] = {{"ffff:ffff", "ffff:ffff (not found)", "USB ffff:ffff. After restart"},
                  {"3", "No. 3 USB MIDI Int...", "USB 1a86:752d. After restart"},
                  {"8", "No. 8 (not found)", "USB MIDI device. After restart"}};
    for (const auto& z : kSizes)
        for (const auto& x : kTexts) {
            Menu m(h);
            open(m, x.device);
            m.buildView(v);
            std::vector<uint32_t> a((size_t)z.w * z.h, 0xff000000u);
            MenuPainter p(menuLookFor(z.w, z.h, true));
            const bool dots = p.look() == MenuLook::DOTS;
            const MenuPainter::Metrics mt = MenuPainter::metrics(p.look(), z.w, z.h);
            const int sy = dots ? mt.px / 16 : 1, sx = dots ? sy * mt.xs : 1;
            p.draw(a.data(), z.w, z.w, z.h, v, &plain, 0xff000000u);
            for (const char* text : {"MIDI device", x.value, x.help}) {
                const bool ok = seen(a, z.w, z.h, text, sx, sy, mt.listY, z.h);
                if (!ok) printf("%dx%d: \"%s\" is not drawn\n", z.w, z.h, text);
                CHECK_EQ(ok, 1);
            }
        }
}

// 今までの並び (CLASSIC。MenuHost の既定) の、ページごとの項目の順
void testClassicOrder() {
    struct ClassicHost : PagedHost {
        MenuLayout menuLayout() const override { return MENU_LAYOUT_CLASSIC; }
        bool hasOsdBars() const override { return true; }
        bool hasResample() const override { return true; }
        bool hasBezel() const override { return true; }
        bool hasPadSetup() const override { return true; }
        bool hasUsbAudio() const override { return true; }
    } host;
    host.radio = host.updateCheck = host.realFloppy[0] = host.realFloppy[1] = true;
    host.writeUnit = 0;
    host.newVersion = "v9.9.9";
    host.prevVersion = "v0.0.1";
    static const char* const kMain[] = {"FD0", "FD1", "Save FD0 image", "Save FD1 image", "Write XDF", "HD0 (SASI)", "CD-ROM", "CPU", "Clock", "RAM",
        "High memory", "Local memory", "Max speed", "SCSI board", "SC0", "SC1", "SC2", "SC3", "SC4", "SC5", "SC6", "Input", "Boards", "Display",
        "Sound mixer", "USB audio", "OSD", "OSD bars", "Wi-Fi", "Bluetooth", "State slot", "Save state", "Load state", "Reset", "Save settings", "Check for update",
        "Update", "Roll back", "Restart", "Close", nullptr};
    static const char* const kBoards[] = {"FPU board", "Mercury Unit", "Neptune-X", "MIDI board", "MIDI out", "Sprite RAM", "Back", nullptr};
    static const char* const kBoardsUsb[] = {"FPU board", "Mercury Unit", "Neptune-X", "MIDI board", "MIDI out", "MIDI device", "Sprite RAM", "Back", nullptr};
    static const char* const kJoystick[] = {"Joystick 1", "Joystick 2", "Cyber Stick: swap sticks", "Cyber Stick: invert Y", "Cursor keys as numpad", "Gamepad setup", "Back", nullptr};
    static const char* const kDisplay[] = {"Scale", "Scale up", "Scale down", "Scanlines", "Curve", "Mask", PIX68K_ARCADE_CRT_LABEL, "Bezel", "Back", nullptr};
    static const char* const kMixer[] = {"OPM", "ADPCM", "Mercury PCM", "YMF288", "MIDI", "CD", "Master", "Back", nullptr};
    static const struct {
        const char* open;
        const char* const* items;
    } kPages[] = {{nullptr, kMain}, {"Boards", kBoards}, {"Boards", kBoardsUsb}, {"Input", kJoystick}, {"Display", kDisplay}, {"Sound mixer", kMixer}};
    static Menu::View v;
    for (int cpu : {68000, 68030, 68060})
        for (const auto& page : kPages) {
            Settings s;
            s.cpu = cpu;
            s.midi = 1;
            s.midiOut = page.items == kBoardsUsb ? 6 : 0; // MIDI device は、MIDI out が USB MIDI のときだけ
            Menu m(host);
            m.open(s, s);
            if (page.open) moveTo(m, page.open), m.key(mk::ENTER);
            m.buildView(v);
            int n = 0;
            for (const char* const* want = page.items; *want; want++) {
                if (page.items == kMain) {
                    if (cpu == 68030 && strcmp(*want, "Clock") == 0) continue;
                    if (cpu != 68030 && strcmp(*want, "High memory") == 0) continue;
                    if (cpu != 68060 && strcmp(*want, "Local memory") == 0) continue;
                    if (cpu != 68000 && strcmp(*want, "SCSI board") == 0) continue;
                }
                if (n >= v.count || strcmp(v.rows[n].label, *want) != 0) printf("%d: row %d is not %s\n", cpu, n, *want);
                CHECK_EQ(n < v.count && strcmp(v.rows[n].label, *want) == 0, 1);
                n++;
            }
            CHECK_EQ(n, v.count);
        }
}

// 字とアイコンの絵: 範囲、覚えた字が変わらないこと、いっぱいになったら捨てること、CGROM がなくても動くこと
void testGlyphs() {
    static uint8_t memory[MenuGlyphCache::BYTES + 8];
    MenuGlyphCache g;
    CHECK_EQ(g.glyph('A', 20, 1) == nullptr, 1);
    g.init((void*)(((uintptr_t)memory + 7) & ~(uintptr_t)7));
    static const int kPx[] = {1, 11, 14, 20, 30, 40, 63};
    int most = 0;
    for (int px : kPx)
        for (int xs = 1; xs <= 2; xs++) {
            for (uint32_t cp = 0x20; cp < 0x7f; cp++) {
                const MenuGlyph* e = g.glyph(cp, px, xs);
                CHECK_EQ(e != nullptr && (e->adv > 0 || px == 1), 1);
                if (cp != ' ' && px >= 11 && px <= 40) CHECK_EQ(e->a != nullptr, 1);
                CHECK_EQ(e->w <= 128 && e->h <= 64, 1);
            }
            for (int i = 1; i < (int)MenuIcon::UPDOWN; i++) {
                const MenuGlyph* e = g.icon((MenuIcon)i, px, xs);
                CHECK_EQ(e->h == px || e->a == nullptr, 1);
                if (px >= 11 && px <= 40) {
                    int sum = 0;
                    for (int k = 0; k < e->w * e->h; k++) sum += e->a[k];
                    CHECK_EQ(sum > 255 * px * px * xs / 50 && sum < 255 * px * px * xs * 3 / 4, 1);
                }
            }
            if (g.count() > most) most = g.count();
        }
    CHECK_EQ(most <= 1024 * 3 / 4, 1);
    // 「-」は横棒なので、塗った面積が幅 x 高さに近い。「I」の真ん中の行は、線の太さだけ塗られる
    const MenuGlyph* dash = g.glyph('-', 40, 1);
    int sum = 0;
    for (int k = 0; k < dash->w * dash->h; k++) sum += dash->a[k];
    CHECK_EQ(sum > 255 * (dash->w - 2) * (dash->h - 2) && sum <= 255 * dash->w * dash->h, 1);
    // 覚えた字は同じ絵を返す
    const MenuGlyph* one = g.glyph('A', 24, 1);
    const uint8_t* const p = one->a;
    g.glyph('B', 24, 1);
    CHECK_EQ(g.glyph('A', 24, 1)->a == p, 1);
    // 漢字を多く使う: いっぱいになっても、作り直して続ける
    for (uint32_t cp = 0x4e00; cp < 0x4e00 + 3000; cp++) CHECK_EQ(g.glyph(cp, 40, 2) != nullptr, 1);
    CHECK_EQ(g.used() <= 256 * 1024, 1);
    for (uint32_t cp : {0u, 1u, 0x80u, 0xffffu, 0x1f600u, 0x10ffffu}) CHECK_EQ(g.glyph(cp, 20, 1) != nullptr, 1);
}

int main() {
    testPaged();
    testQuit();
    testProfiles();
    testSaveTo();
    testSwitchDiscard();
    testRestartSaves();
    testRestartSteps();
    testPaintProfiles();
    testPaintNameEditor();
    testPagedReturn();
    testPagedView();
    testPaint();
    testPaintPages();
    testPaintShowsText();
    testMidiDevice();
    testClassicOrder();
    testGlyphs();
    testJoystickPage();
    testJoystickPageLeavePrompt();
    testCursorNumpadItem();
    testJoyMenuOkItem();
    testBoards();
    testBoardsMainRow();
    testFit480();
    testScalePages();
    testFit();
    testFitPages();
    testScale();
    testResample();
    testHdmiMode();
    testArcadeGlow();
    testMixer();
    testSoundWindow();
    testOsdSound();
    testSoundPercent();
    testOsd();
    testPadSetup();
    testOsdBars();
    testUsbAudio();
    testDiscardConfirm();
    testLeavePrompt();
    testNavigate();
    testEjectedLabel();
    testClock060();
    testFloppyWrite();
    testUpdateCheck();
    testUpdateApply();
    testRollback();
    testDisks();
    testJapaneseNames();
    testFolders();
    testFileListLimits();
    testDriveRoot();
    testActions();
    testFloppyImage();
    testKeyFilter();
    testDraw();
    testDrawHalves();
    return finish();
}
