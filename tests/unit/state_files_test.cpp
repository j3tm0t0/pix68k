// src/platform/state_files.h のテスト: 作り物のファイルシステムで、SD カードへの操作を 1 つずつ失敗させるか、そこで電源を切り、
// どこで止まっても、いまのステートと控えのどちらも半端にならず、いまのステートが前のものか新しいものであること
#include "platform/state_files.h"

#include <initializer_list>
#include <string.h>

#include "platform/input_map.h"
#include "platform/osd_message.h"
#include "test_check.h"

namespace {

using platform::FsResult;
using platform::StateSave;

enum { PATH, TMP, BAK, SWP, FILES };

struct Fs {
    const char* names[FILES] = {"p68", "new", "bak", "swp"};
    bool there[FILES] = {};
    char data[FILES][8] = {};
    int calls = 0, failAt = 0, last = 0; // failAt 回目から last 回目までの操作が失敗する
    bool done = false;                   // 消すのと名前を変えるのは、失敗を返すが済んでいる
    int room = 100;                      // 置けるファイルの数 (空き)
    bool full = false;
    int linkA = -1, linkB = -1;          // 同じ中身を指している 2 つの名前 (名前の変更の途中で電源が切れた)
    bool fails() { return calls++, failAt != 0 && calls >= failAt && calls <= last; }
    int at(const char* n) const {
        for (int i = 0; i < FILES; i++)
            if (!strcmp(n, names[i])) return i;
        return 0;
    }
    int count() const { return there[0] + there[1] + there[2] + there[3]; }
    void put(int i, const char* s) {
        there[i] = true;
        platform::copyString(data[i], sizeof data[i], s);
    }
    FsResult exists(const char* n) { return fails() ? FsResult::ERROR : there[at(n)] ? FsResult::OK : FsResult::NO_FILE; }
    FsResult write(const char* n, const void* d, unsigned size) {
        full = false;
        const int i = at(n);
        there[i] = false;
        if (fails()) return FsResult::ERROR;
        if (count() >= room) { // いっぱいになるまで書いて止まる (書きかけが残り、空きを使っている)
            put(i, "half");
            return full = true, FsResult::ERROR;
        }
        const bool bad = fails();
        put(i, "half");
        if (!bad) platform::copyString(data[i], (size_t)size + 1, (const char*)d);
        if (bad && !fails()) there[i] = false;
        return bad ? FsResult::ERROR : FsResult::OK;
    }
    FsResult remove(const char* n) {
        const FsResult r = exists(n);
        if (r != FsResult::OK) return r;
        const bool bad = fails();
        if (!bad || done) there[at(n)] = false;
        return bad ? FsResult::ERROR : FsResult::OK;
    }
    FsResult rename(const char* a, const char* b) {
        const bool bad = fails();
        if ((bad && !done) || !there[at(a)] || there[at(b)]) return FsResult::ERROR;
        put(at(b), data[at(a)]);
        there[at(a)] = false;
        return bad ? FsResult::ERROR : FsResult::OK;
    }
    bool noRoom() const { return full; }
    FsResult sameData(const char* a, const char* b) {
        if (fails()) return FsResult::ERROR;
        return (at(a) == linkA && at(b) == linkB) || (at(a) == linkB && at(b) == linkA) ? FsResult::OK : FsResult::NO_FILE;
    }
    bool roomWithout(const char* bak, unsigned) { return there[at(bak)] && count() - 1 < room; }

    // 読む側 (path、tmp、swp の順)
    const char* now() const { return there[PATH] ? data[PATH] : there[TMP] ? data[TMP] : there[SWP] ? data[SWP] : ""; }
    const char* backup() const { return there[BAK] ? data[BAK] : there[PATH] && there[SWP] ? data[SWP] : ""; }
    void powerCycle() { failAt = 0, full = false; }
};

const platform::StateFileNames kNames = {"p68", "new", "bak", "swp"};
bool is(const char* a, const char* b) { return strcmp(a, b) == 0; }
StateSave save(Fs& fs, const char* s) {
    StateSave r;
    platform::saveStateFile(fs, kNames, s, (unsigned)strlen(s), r);
    return r;
}

FsResult swap(Fs& fs) {
    bool linked = false;
    return platform::swapStateFile(fs, kNames, linked);
}

void testNormal() {
    printf("save and swap\n");
    Fs fs;
    CHECK_EQ(platform::stateFilesPresent(fs, kNames), platform::MenuHost::STATE_KNOWN);
    CHECK_EQ((int)swap(fs), (int)FsResult::NO_FILE);
    StateSave r = save(fs, "one");
    CHECK_EQ(r.result, StateSave::OK);
    CHECK_EQ(r.noBackup, false); // 空のスロットへの保存。控えがないのはふつう
    CHECK_EQ(is(fs.now(), "one") && is(fs.backup(), ""), true);
    CHECK_EQ(platform::stateFilesPresent(fs, kNames), platform::MenuHost::STATE_KNOWN | platform::MenuHost::STATE_USED);
    CHECK_EQ((int)swap(fs), (int)FsResult::NO_FILE);
    CHECK_EQ(is(fs.now(), "one"), true);
    save(fs, "two");
    r = save(fs, "three"); // 控えは 1 つだけ
    CHECK_EQ(r.result == StateSave::OK && !r.noBackup, true);
    CHECK_EQ(is(fs.now(), "three") && is(fs.backup(), "two") && fs.count() == 2, true);
    CHECK_EQ(platform::stateFilesPresent(fs, kNames), 7u);
    // 戻す。もう一度で入れ替わる
    CHECK_EQ((int)swap(fs), (int)FsResult::OK);
    CHECK_EQ(is(fs.now(), "two") && is(fs.backup(), "three") && fs.count() == 2, true);
    CHECK_EQ((int)swap(fs), (int)FsResult::OK);
    CHECK_EQ(is(fs.now(), "three") && is(fs.backup(), "two") && fs.count() == 2, true);
    // いまのステートだけ消してあれば、控えを戻すだけ
    fs.there[PATH] = false;
    CHECK_EQ((int)swap(fs), (int)FsResult::OK);
    CHECK_EQ(is(fs.now(), "two") && is(fs.backup(), ""), true);
}

void testRoom() {
    printf("no room\n");
    // いまのステートと控えの 2 つ分しかない: 前の控えを先に消して書く。上書きする前のステートは控えに残る
    Fs fs;
    fs.put(PATH, "cur"), fs.put(BAK, "old");
    fs.room = 2;
    StateSave r = save(fs, "next");
    CHECK_EQ(r.result == StateSave::OK && !r.noBackup, true);
    CHECK_EQ(is(fs.now(), "next") && is(fs.backup(), "cur"), true);
    // 控えを消しても書けないなら、控えも消さない
    Fs f2;
    f2.put(PATH, "cur"), f2.put(BAK, "old");
    f2.room = 1;
    r = save(f2, "next");
    CHECK_EQ(r.result == StateSave::NO_ROOM && !r.noBackup, true);
    CHECK_EQ(is(f2.now(), "cur") && is(f2.backup(), "old") && f2.count() == 2, true); // 書きかけも残さない
    // 控えだけがあって、新しいステートと両方は置けない: 唯一のステートを消さずに断る
    Fs f3;
    f3.put(BAK, "old");
    f3.room = 1;
    r = save(f3, "next");
    CHECK_EQ(r.result == StateSave::NO_ROOM && !r.noBackup, true);
    CHECK_EQ(is(f3.now(), "old") && f3.count() == 1, true);
    // 控えを消したあとの書き直しにも失敗した: いまのステートは残り、控えがなくなったことを知らせる
    int lost = 0;
    for (int failAt = 1; failAt <= 40; failAt++) {
        Fs f4;
        f4.put(PATH, "cur"), f4.put(BAK, "old");
        f4.room = 2;
        f4.failAt = f4.last = failAt;
        r = save(f4, "next");
        if (!r.noBackup) continue;
        lost++;
        CHECK_EQ(r.result, StateSave::WRITE_ERROR);
        CHECK_EQ(is(f4.now(), "cur") && is(f4.backup(), "") && f4.count() == 1, true);
        char line[128];
        platform::MenuText t(line, sizeof line);
        platform::stateSaveText(r, 0, t);
        CHECK_EQ(is(line, "cannot save state 0; backup lost"), true);
    }
    CHECK_EQ(lost > 0, true);
}

// 失敗する所と、続く回数を全部回す (続く回数が多いものは、そこで電源が切れたのと同じ)。そのあと、書き直しと入れ替えができること
// 控えだけが残っているところから: 空きが足りなくても、どこで止まっても、そのステートは残る
void testBackupOnly() {
    printf("backup only\n");
    for (int op = 0; op < 2; op++)
        for (int room : {1, 2, 100})
            for (int done = 0; done < 2; done++)
                for (int failAt = 0; failAt <= 40; failAt++)
                    for (int n : {1, 2, 3, 4, 1000}) {
                        Fs fs;
                        fs.put(BAK, "old");
                        fs.room = room;
                        fs.failAt = failAt;
                        fs.last = failAt + n - 1;
                        fs.done = done != 0;
                        if (op == 0) {
                            const StateSave r = save(fs, "next");
                            if (r.result == StateSave::OK) CHECK_EQ(is(fs.now(), "next") && is(fs.backup(), "old"), true);
                            if (failAt == 0) CHECK_EQ(r.result, room == 1 ? StateSave::NO_ROOM : StateSave::OK);
                        } else {
                            swap(fs);
                        }
                        CHECK_EQ(is(fs.now(), "old") || is(fs.backup(), "old"), true);
                        // 書きかけが読まれることはない
                        CHECK_EQ(is(fs.now(), "half"), false);
                    }
}

// 名前は変わったが、それがディスクに残るか確かめられない (ホスト版のディレクトリの fsync() の失敗): 成功とは言わない
void testNotSynced() {
    printf("rename not synced\n");
    for (int op = 0; op < 2; op++) {
        Fs count;
        count.put(PATH, "cur"), count.put(BAK, "old");
        if (op == 0) save(count, "next");
        else swap(count);
        Fs fs;
        fs.put(PATH, "cur"), fs.put(BAK, "old");
        fs.failAt = fs.last = count.calls; // 最後の操作 (path への名前の変更)
        fs.done = true;
        if (op == 0) CHECK_EQ(save(fs, "next").result, StateSave::UNKNOWN);
        else CHECK_EQ((int)swap(fs), (int)FsResult::UNKNOWN);
        CHECK_EQ(is(fs.now(), op == 0 ? "next" : "old") && is(fs.backup(), "cur"), true);
    }
}

void testEveryFailure() {
    printf("every failure\n");
    for (int op = 0; op < 2; op++)             // 0 保存、1 入れ替え
        for (int before = 0; before < 7; before++) // 始める前の様子 (前に止まった途中も)
            for (int room = 2; room <= 100; room += 98)
                for (int done = 0; done < 2; done++)
                    for (int failAt = 0; failAt <= 30; failAt++)
                        for (int n : {1, 2, 3, 4, 1000}) {
                            Fs fs;
                            const char* cur = "cur";
                            const char* bak = "old";
                            switch (before) {
                            case 0: fs.put(PATH, "cur"), bak = ""; break;
                            case 1: fs.put(PATH, "cur"), fs.put(BAK, "old"); break;
                            case 2: fs.put(PATH, "cur"), fs.put(BAK, "old"), fs.put(TMP, "half"); break; // 書いている途中で切れた
                            case 3: fs.put(TMP, "cur"), fs.put(BAK, "old"); break;                       // 控えにしたあとで切れた
                            case 4: fs.put(PATH, "cur"), fs.put(SWP, "old"); break;                      // 入れ替えの 1 つ目のあと
                            case 6: fs.put(TMP, "half"), cur = "half", bak = ""; break; // 初めての保存の書きかけだけ (中身は読むときに CRC で断る)
                            case 5: fs.put(BAK, "old"), fs.put(SWP, "cur"); break;                       // 入れ替えの 2 つ目のあと
                            }
                            fs.room = room;
                            fs.failAt = failAt;
                            fs.last = failAt + n - 1;
                            fs.done = done != 0;
                            if (op == 0) {
                                const StateSave r = save(fs, "next");
                                const bool isNew = is(fs.now(), "next"), isCur = is(fs.now(), cur);
                                CHECK_EQ(isNew || isCur, true);
                                if (r.result == StateSave::OK) CHECK_EQ(isNew && is(fs.backup(), cur) && !r.noBackup, true);
                                else if (r.result != StateSave::UNKNOWN) CHECK_EQ(isCur, true);
                                // 新しいステートになったなら、上書きする前のステートは必ず控えにある
                                if (isNew) CHECK_EQ(is(fs.backup(), cur), true);
                                if (failAt == 0) CHECK_EQ(r.result, StateSave::OK);
                            } else {
                                const FsResult r = swap(fs);
                                const bool swapped = is(fs.now(), "old"), same = is(fs.now(), cur);
                                CHECK_EQ(swapped || same, true);
                                if (r == FsResult::OK) CHECK_EQ(swapped && is(fs.backup(), cur), true);
                                else if (r != FsResult::UNKNOWN) CHECK_EQ(same, true);
                                // どこで止まっても、2 つともなくならない
                                CHECK_EQ(is(fs.backup(), swapped ? cur : bak), true);
                                if (failAt == 0) CHECK_EQ((int)r, (int)(before == 0 || before == 6 ? FsResult::NO_FILE : FsResult::OK));
                            }
                            // SD カードが戻れば、続きを片付けて保存でき、読めていたものが控えになる
                            fs.powerCycle();
                            fs.room = 100;
                            char was[8];
                            platform::copyString(was, sizeof was, fs.now());
                            const StateSave again = save(fs, "last");
                            CHECK_EQ(again.result, StateSave::OK);
                            CHECK_EQ(is(fs.now(), "last") && is(fs.backup(), was) && fs.count() == 2, true);
                        }
}

// 名前の変更の途中で電源が切れ、2 つの名前が同じ中身を指している: 片方を消すともう片方も壊れるので、何も変えずに失敗にする
void testLinked() {
    printf("cross-linked names\n");
    for (int a = 0; a < FILES; a++)
        for (int b = 0; b < a; b++) {
            Fs fs;
            fs.put(a, "same"), fs.put(b, "same");
            fs.linkA = a, fs.linkB = b;
            CHECK_EQ(save(fs, "next").result, StateSave::LINKED);
            bool linked = false;
            CHECK_EQ((int)platform::swapStateFile(fs, kNames, linked), (int)FsResult::ERROR);
            CHECK_EQ(linked, true);
            CHECK_EQ(fs.count() == 2 && is(fs.data[a], "same") && is(fs.data[b], "same"), true);
        }
}

// 動かし始め、リセット、ステートの読み込みから 3 秒は、ゲームパッドでは保存しない
void testReady() {
    const uint64_t hz = 10000000;
    CHECK_EQ(platform::padSaveReady(3 * hz - 1, 0, hz), false);
    CHECK_EQ(platform::padSaveReady(3 * hz, 0, hz), true);
    CHECK_EQ(platform::padSaveReady(9 * hz, 7 * hz, hz), false);
    CHECK_EQ(platform::padSaveReady(10 * hz, 7 * hz, hz), true);
}

// 画面の左上の文は 4 行に収まる (1 行 10 桁。折り返しも省略もしない)
void testMessages() {
    printf("messages\n");
    char buf[64], line[128];
    for (int res = StateSave::OK; res <= StateSave::BUSY; res++)
        for (int flags = 0; flags < 4; flags++) {
            StateSave s;
            s.result = (StateSave::Result)res;
            s.noBackup = (flags & 1) && res != StateSave::OK && res != StateSave::LINKED;
            s.disksUnwritten = flags & 2;
            platform::MenuText t(buf, sizeof buf);
            platform::stateSaveMessage(s, 9, t);
            int lines = 1, cols = 0;
            for (const char* p = buf; *p; p++) {
                if (*p == '\n') lines++, cols = 0;
                else CHECK_EQ(++cols <= platform::MSG_COLS, true);
            }
            CHECK_EQ(lines <= platform::MSG_LINES, true);
            platform::MenuText m(line, sizeof line);
            platform::stateSaveText(s, 9, m);
            CHECK_EQ((int)strlen(line) <= platform::Menu::COLS, true);
        }
    StateSave ok;
    ok.result = StateSave::OK;
    platform::MenuText t(buf, sizeof buf);
    platform::stateSaveMessage(ok, 0, t);
    CHECK_EQ(is(buf, "State 0\nsaved"), true);
    // Start と Select の押し方の案内と、Undo last load を用意できなかった知らせも、折り返さずに収まる
    for (const char* text : {platform::kPadComboHint, platform::kNoLoadUndo}) {
        int lines = 1, cols = 0;
        for (const char* p = text; *p; p++) {
            if (*p == '\n') lines++, cols = 0;
            else CHECK_EQ(++cols <= platform::MSG_COLS, true);
        }
        CHECK_EQ(lines <= platform::MSG_LINES, true);
    }
    platform::MenuText m(line, sizeof line);
    platform::stateSaveText(ok, 3, m);
    CHECK_EQ(is(line, "state 3 saved"), true);
}

} // namespace

int main() {
    testNormal();
    testRoom();
    testEveryFailure();
    testBackupOnly();
    testNotSynced();
    testLinked();
    testReady();
    testMessages();
    return finish();
}
