// baremetal/hdmi_mode.h のテスト: モードの読み取り、周期、確かめの記録、切り替えに失敗したときの戻し
#include "../../baremetal/hdmi_mode.h"
#include "../../baremetal/hdmi_flip.h"
#include "platform/osd_message.h"
#include "platform/vsync_lock.h"
#include "test_check.h"

#include <initializer_list>
#include <stdio.h>
#include <string.h>

#define CHECK(x) CHECK_EQ((x) ? 1 : 0, 1)

using platform::HdmiMode;

static bool within(uint32_t ns, uint32_t want, uint32_t ppm) {
    const uint64_t d = ns > want ? ns - want : want - ns;
    return d * 1000000 <= (uint64_t)want * ppm;
}

// 1 回の起動のまね。順番は CKernel::SetupHdmiMode()、起動の組み合わせのメニュー、主ループと同じ。hang で決めた所で止まる
enum Boot { PLAIN, SWITCHED, HUNG, HUNG_FOREVER }; // 元の解像度、切り替えた、止まって再起動した、ウォッチドッグなしで止まった
enum Hang { NO_HANG, IN_CHECK, IN_SWITCH, IN_MENU, AFTER_MENU };
struct GuardEnv {
    char file[64] = ""; // hdmi_mode.txt (空ならない)
    char mode[16] = "3840x1600", monitor[12] = "2cee1234";
    bool canRead = true, canWrite = true, refuses = false, noMemory = false, menu = false, restartInMenu = false, menuReadOnly = false;
    platform::HdmiStart starts = platform::HDMI_START_OK;
    Hang hang = NO_HANG;
    int silent = 0; // ファームウェアが正しく答えない回数
    // 結果
    platform::HdmiBegin begun = platform::HDMI_BEGIN_GUARDED;
    int checks = 0, starts_ = 0, writes = 0, asked = 0;
    bool watchdog = false, unconfirmed = false, resumed = true;
    char inMenu[64] = "", atHang[64] = "";

    platform::HdmiRecord read(char (&text)[64]) {
        strcpy(text, file);
        return !canRead ? platform::HDMI_RECORD_ERROR : file[0] != 0 ? platform::HDMI_RECORD_READ : platform::HDMI_RECORD_NONE;
    }
    bool write(const char* line) {
        if (canWrite) writes++, snprintf(file, sizeof file, "%s\n", line);
        return canWrite;
    }
    bool forget() {
        if (canWrite) file[0] = 0;
        return canWrite;
    }
    void watch(bool on) { watchdog = on || unconfirmed; }
    bool answers() { return ++asked > silent; }
    bool record(const char* word) {
        char line[64];
        snprintf(line, sizeof line, "%s %s %s", word, mode, monitor);
        return write(line);
    }
    bool resize() { return true; }
    platform::HdmiStart start() {
        starts_++;
        return starts;
    }
    bool is(const char* word) const { // 記録が「word 名前 モニター」
        char line[64];
        snprintf(line, sizeof line, "%s %s %s\n", word, mode, monitor);
        return strcmp(file, line) == 0;
    }
    Boot stop() const { return watchdog ? HUNG : HUNG_FOREVER; }
    Boot boot() {
        using namespace platform;
        HdmiBootGuard guard;
        watchdog = unconfirmed = false;
        checks = starts_ = writes = asked = 0;
        Boot out = PLAIN;
        begun = guard.begin(*this, mode);
        if (begun == HDMI_BEGIN_GUARDED || begun == HDMI_BEGIN_UNGUARDED) {
            checks++;
            CHECK_EQ(watchdog, begun == HDMI_BEGIN_GUARDED);
            if (hang == IN_CHECK) return stop();
            char key[64];
            snprintf(key, sizeof key, "%s %s", mode, monitor);
            const HdmiTrial trial = guard.trial(key);
            const bool confirmed = trial == HDMI_TRIAL_OK;
            if (refuses || trial == HDMI_TRIAL_FAILED || noMemory) {
                guard.refuse(*this);
            } else {
                if (hang == IN_SWITCH) {
                    if (!confirmed) CHECK(record("trying")); // hdmiSwitch() が start() の前に書く
                    return stop();
                }
                const HdmiSwitch r = hdmiSwitch(*this, true, trial);
                if (starts_ != 0) unconfirmed = !confirmed && r == HDMI_SWITCHED, watchdog = !confirmed || guard.on();
                guard.switched(*this, r, true, confirmed, key);
                if (r == HDMI_SWITCHED) out = SWITCHED;
                else CHECK(r == HDMI_KEPT || r == HDMI_RESTORED || r == HDMI_NOT_RECORDED);
            }
        }
        if (menu) {
            guard.pause(*this);
            strcpy(inMenu, file);
            if (hang == IN_MENU) return stop(); // 電源を切った
            if (restartInMenu) {
                guard.end(*this, false);
                return out;
            }
            if (menuReadOnly) canWrite = false;
            resumed = guard.resume(*this);
        }
        if (hang == AFTER_MENU) return stop();
        if (restartInMenu) guard.end(*this, false); // 起動の途中で頼まれた再起動
        for (uint64_t t = 3; guard.on() && t < 100; t++) {
            CHECK(watchdog); // 終えるまで守っている
            const bool quiet = guard.poll(*this, t, 1);
            CHECK_EQ(quiet, !(asked == 1 && silent > 0)); // 知らせるのは 1 回だけ
        }
        CHECK_EQ(watchdog, unconfirmed || silent > 90);
        return out;
    }
};

static void testGuard() {
    using namespace platform;
    GuardEnv e;
    const auto set = [&e](const char* word) { snprintf(e.file, sizeof e.file, "%s 3840x1600 2cee1234\n", word); };
    const auto boot = [&e](Hang hang) {
        e.hang = hang;
        return (int)e.boot();
    };
    set("ok");
    CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
    CHECK(e.is("ok"));
    CHECK_EQ(e.writes, 2);
    for (Hang at : {IN_CHECK, IN_SWITCH, AFTER_MENU}) {
        // 1 回だけ止まった: 次の 1 回だけ元の解像度で (CheckMode() も呼ばない)、その次からまた切り替える
        CHECK_EQ(boot(at), (int)HUNG);
        CHECK(e.is("start"));
        CHECK_EQ(boot(NO_HANG), (int)PLAIN);
        CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_STOPPED);
        CHECK_EQ(e.checks, 0);
        CHECK(e.is("ok1"));
        CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
        CHECK(e.is("ok"));
        // 続けて 2 回止まっても、その次に起動できれば、数え直す
        for (int i = 0; i < 2; i++) {
            CHECK_EQ(boot(at), (int)HUNG);
            CHECK_EQ(boot(NO_HANG), (int)PLAIN);
        }
        CHECK(e.is("ok2"));
        CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
        CHECK(e.is("ok"));
    }
    // いつも止まる: 3 回でやめる。CheckMode() で止まるなら、モニターを調べる 4 回目でも止まるが、そのあとは CheckMode() も呼ばない
    for (Hang at : {IN_CHECK, IN_SWITCH}) {
        set("ok");
        int hung = 0;
        for (int i = 0; i < 20; i++) {
            const int r = boot(at);
            CHECK(r == HUNG || r == PLAIN);
            hung += r == HUNG;
        }
        CHECK_EQ(hung, at == IN_CHECK ? 4 : 3);
        CHECK_EQ((int)e.begun, (int)(at == IN_CHECK ? HDMI_BEGIN_CHECK_HUNG : HDMI_BEGIN_GUARDED));
        CHECK_EQ(e.checks, at == IN_CHECK ? 0 : 1);
        CHECK_EQ(strcmp(e.file, at == IN_CHECK ? "check 3840x1600 -\n" : "trying 3840x1600 2cee1234\n"), 0);
    }
    // 書けない SD カード: 止まった記録があれば切り替えず、確かめてあればウォッチドッグなしで切り替える (再起動を繰り返さない)。
    // 初めてのモードと、確かめられなかった記録があるときは、CheckMode() も呼ばない
    e.canWrite = false;
    for (const char* word : {"start", "start1", "start2", "trying", "check", ""}) {
        if (word[0] != 0) set(word);
        else e.file[0] = 0;
        for (int i = 0; i < 3; i++) {
            CHECK_EQ(boot(IN_CHECK), (int)PLAIN);
            CHECK_EQ(e.checks, 0);
            CHECK(!e.watchdog);
        }
    }
    CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_NOT_RECORDED);
    set("ok");
    CHECK_EQ(boot(IN_SWITCH), (int)HUNG_FOREVER);
    CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
    CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_UNGUARDED);
    e.canWrite = true;

    // 初めてのモード: 記録がないときと、別のモードの記録があるとき
    for (const char* before : {"", "ok 2880x1200 2cee1234\n", "check 2880x1200 -\n"}) {
        strcpy(e.file, before);
        CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
        CHECK(e.is("trying"));
        CHECK(e.watchdog); // 確かめるまで
        // CheckMode() が断ったときと、メモリが足りないときは、記録を元のままにして守りを終え、次の起動でまた試す
        strcpy(e.file, before);
        e.refuses = true;
        CHECK_EQ(boot(NO_HANG), (int)PLAIN);
        CHECK_EQ(strcmp(e.file, before), 0);
        CHECK_EQ(e.asked, 0); // 主ループまで待たない
        e.refuses = false, e.noMemory = true;
        CHECK_EQ(boot(NO_HANG), (int)PLAIN);
        CHECK_EQ(strcmp(e.file, before), 0);
        e.noMemory = false;
        // CheckMode() の途中で止まった: 次からは CheckMode() も呼ばない。モニターを替えても同じ
        CHECK_EQ(boot(IN_CHECK), (int)HUNG);
        strcpy(e.monitor, "11112222");
        CHECK_EQ(boot(IN_CHECK), (int)PLAIN);
        CHECK_EQ(e.checks, 0);
        CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_CHECK_HUNG);
        strcpy(e.monitor, "2cee1234");
    }
    // 信号を何も変える前に断った: 主ループまで「trying」で守り、そのあと記録を消す
    e.file[0] = 0;
    e.starts = HDMI_START_KEPT;
    CHECK_EQ(boot(NO_HANG), (int)PLAIN);
    CHECK_EQ(e.asked, 1);
    CHECK_EQ((int)e.file[0], 0);
    e.menu = true; // メニューで待つ間は休み、記録を消しておく。そのあとまた守る
    CHECK_EQ(boot(IN_MENU), (int)HUNG_FOREVER);
    CHECK_EQ((int)e.file[0], 0);
    CHECK_EQ(boot(AFTER_MENU), (int)HUNG);
    CHECK(e.is("trying"));
    e.menu = false;
    CHECK_EQ(boot(NO_HANG), (int)PLAIN); // 次は切り替えない
    CHECK_EQ(e.starts_, 0);
    // 信号を変えたが元に戻した: 主ループまで守り、記録は「trying」のまま
    e.file[0] = 0;
    e.starts = HDMI_START_RESTORED;
    CHECK_EQ(boot(AFTER_MENU), (int)HUNG);
    CHECK(e.is("trying"));
    e.file[0] = 0;
    CHECK_EQ(boot(NO_HANG), (int)PLAIN);
    CHECK_EQ(e.asked, 1);
    CHECK(e.is("trying"));
    // 確かめてあるモードなら、どちらも「ok」に戻り、次の起動でまた切り替える
    for (HdmiStart s : {HDMI_START_KEPT, HDMI_START_RESTORED}) {
        set("ok1");
        e.starts = s;
        CHECK_EQ(boot(AFTER_MENU), (int)HUNG);
        CHECK(e.is("start1"));
        set("ok1");
        CHECK_EQ(boot(NO_HANG), (int)PLAIN);
        CHECK(e.is("ok"));
    }
    e.starts = HDMI_START_OK;

    // モニターが替わった: 確かめからやり直す。前に確かめられなかったモニターから替えたときも同じ
    for (const char* word : {"ok", "ok2", "trying"}) {
        set(word);
        strcpy(e.monitor, "11112222");
        CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
        CHECK(e.is("trying"));
        CHECK(e.unconfirmed);
        strcpy(e.monitor, "2cee1234");
    }
    // 替わっていなければ「trying」のまま切り替えない
    set("trying");
    CHECK_EQ(boot(NO_HANG), (int)PLAIN);
    CHECK(e.is("trying"));
    CHECK_EQ(e.starts_, 0);
    // 読めない記録: CheckMode() も呼ばず、書き替えない
    strcpy(e.file, "ok3 3840x1600 2cee1234\n");
    CHECK_EQ(boot(NO_HANG), (int)PLAIN);
    CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_UNREADABLE);
    CHECK_EQ(e.checks + e.writes, 0);
    set("ok");
    e.canRead = false;
    CHECK_EQ(boot(NO_HANG), (int)PLAIN);
    CHECK_EQ((int)e.begun, (int)HDMI_BEGIN_UNREADABLE);
    CHECK_EQ(e.checks + e.writes, 0);
    e.canRead = true;

    // 起動の組み合わせのメニュー: 待つ間は守る前の記録に戻し、数えない。閉じたらまた守る
    e.menu = true;
    set("ok1");
    CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
    CHECK_EQ(strcmp(e.inMenu, "ok1 3840x1600 2cee1234\n"), 0);
    CHECK(e.is("ok"));
    CHECK_EQ(e.writes, 4);
    set("ok1");
    CHECK_EQ(boot(IN_MENU), (int)HUNG_FOREVER);
    CHECK(e.is("ok1"));
    CHECK_EQ(boot(AFTER_MENU), (int)HUNG);
    CHECK(e.is("start1"));
    // メニューの間に書けなくなった: 守らずに続ける
    set("ok1");
    e.menuReadOnly = true;
    CHECK_EQ(boot(AFTER_MENU), (int)HUNG_FOREVER);
    CHECK(!e.resumed);
    CHECK(e.is("ok1"));
    e.menuReadOnly = false, e.canWrite = true;
    // 起動の途中で頼まれた再起動 (メニューの中と外): 守る前の記録に戻す
    e.restartInMenu = true;
    for (bool menu : {true, false}) {
        e.menu = menu;
        set("ok1");
        CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
        CHECK(e.is("ok1"));
        CHECK(!e.watchdog);
    }
    e.restartInMenu = e.menu = false;

    // ファームウェアが正しく答えるまで、守りを終えない
    set("ok");
    e.silent = 3;
    CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
    CHECK_EQ(e.asked, 4);
    CHECK(e.is("ok"));
    e.silent = 1000;
    CHECK_EQ(boot(NO_HANG), (int)SWITCHED);
    CHECK(e.watchdog);
    CHECK(e.is("start"));

    // cmdline.txt の指定 (記録を使わない) で元の画面に戻ったら、守らない
    for (HdmiSwitch r : {HDMI_KEPT, HDMI_RESTORED}) {
        HdmiBootGuard guard;
        e.watchdog = true;
        e.file[0] = 0;
        guard.switched(e, r, false, false, "3840x1600 2cee1234");
        CHECK(!guard.on() && !e.watchdog && e.file[0] == 0);
    }

    // 守るのは、同じ名前で、モニターまで書いてある記録だけ
    using platform::hdmiGuardPlan;
    static const char* const kNone[] = {"", "ok", "ok ", "ok 3840x1600\n", "ok 2880x1200 2cee1234\n", "ok 3840x1600-50 2cee1234\n",
                                        "trying 3840x1600 2cee1234\n", "ok3 3840x1600 2cee1234\n"};
    for (const char* s : kNone) CHECK_EQ((int)hdmiGuardPlan(platform::HDMI_RECORD_READ, s, "3840x1600").what, (int)platform::HDMI_GUARD_NONE);
    CHECK_EQ((int)hdmiGuardPlan(platform::HDMI_RECORD_ERROR, "ok 3840x1600 2cee1234", "3840x1600").what, (int)platform::HDMI_GUARD_NONE);
}

// cmdline.txt の pix68k_hdmi_mode= が残ったまま止まり続けても、続けて再起動しない
struct MarkEnv {
    bool file = false, canWrite = true;
    bool exists() { return file; }
    bool create() {
        if (canWrite) file = true;
        return canWrite;
    }
    void remove() {
        if (canWrite) file = false;
    }
};
static void testMark() {
    using platform::HdmiTestMark;
    MarkEnv e;
    for (int i = 0; i < 6; i++) { // いつも止まる (消さずに再起動する): 1 回おきに、使わずに起動する
        HdmiTestMark m;
        CHECK_EQ((int)m.begin(e), (int)(i % 2 == 0 ? HdmiTestMark::USE : HdmiTestMark::SKIP));
        if (i % 2 != 0) m.clear(e);
        CHECK_EQ(e.file, i % 2 == 0);
    }
    for (int i = 0; i < 3; i++) { // 頼まれた再起動や、確かめたときは、毎回使う
        HdmiTestMark m;
        CHECK_EQ((int)m.begin(e), (int)HdmiTestMark::USE);
        m.clear(e);
        CHECK(!e.file);
    }
    for (bool file : {false, true}) { // 書けない SD カード: 使わない
        e.file = file, e.canWrite = false;
        for (int i = 0; i < 3; i++) {
            HdmiTestMark m;
            CHECK_EQ((int)m.begin(e), (int)(file ? HdmiTestMark::SKIP : HdmiTestMark::NOT_WRITTEN));
        }
    }
    // 起動の守りで「check」と書いたあと、元に戻せなければ知らせる
    struct : GuardEnv {
        bool forget() { return false; }
    } g;
    platform::HdmiBootGuard guard;
    CHECK_EQ((int)guard.begin(g, "3840x1600"), (int)platform::HDMI_BEGIN_GUARDED);
    CHECK(!guard.refuse(g));
    CHECK(!g.watchdog);
}

// 枠 (10 桁 x 4 行) に 4 行とも折り返しも省略もなく収まる
static bool fits(const char* text) {
    platform::MessageLayout out;
    platform::layoutMessage(text, strlen(text), out);
    int lines = 1, col = 0;
    for (const char* p = text; *p != 0; p++) {
        if (*p == '\n') lines++, col = 0;
        else if (++col > platform::MSG_COLS) return false;
    }
    if (lines > platform::MSG_LINES || out.lines != lines) return false;
    for (int c = 0; c < platform::MSG_COLS; c++)
        if (out.cell[lines - 1][c] == platform::MSG_JIS_ELLIPSIS) return false;
    return true;
}

static void testNote() {
    platform::HdmiNote note;
    static const char* const kReasons[] = {"2 displays", "Not HDMI0", "Too small", "Last stop", "Last fail", "Bad record", "No memory",
                                           "Can't save", "Not ready", "Failed"};
    for (const char* r : kReasons) {
        note.notUsed(4096, 2160, r);
        CHECK(fits(note.text));
        CHECK(!note.openMenu);
    }
    for (const char* r : {"Last stop", "Last fail", "Bad record"}) {
        note.deleteFile(r);
        CHECK(fits(note.text));
    }
    CHECK_EQ(strcmp(note.text, "Bad record\nDelete\nhdmi_mode.\ntxt"), 0);
    note.noGuard();
    CHECK(fits(note.text));
    CHECK_EQ(strcmp(note.text, "hdmi_mode=\nCan't save\nNo guard\nSee log"), 0);
    note.badValue();
    CHECK(fits(note.text));
    note.notUsed(3840, 1600, "No EDID");
    CHECK_EQ(strcmp(note.text, "hdmi_mode=\n3840x1600\nNo EDID\nSee log"), 0);
    for (unsigned sec : {0u, 5u, 180u, 999u, 1000u, 100000u, 4294967295u}) {
        note.askMenu(sec);
        CHECK(fits(note.text));
        CHECK(note.openMenu);
    }
    note.askMenu(180);
    CHECK_EQ(strcmp(note.text, "Open menu\nin 180 s\nto keep\nthis mode"), 0);
    CHECK_EQ(strcmp(platform::hdmiShortReason("something new"), "not used."), 0);

    // hdmi_signal.cpp の CheckMode() が返す理由は、どれも短い語がある
    FILE* const f = fopen(PIX68K_SOURCE_DIR "/baremetal/hdmi_signal.cpp", "rb");
    CHECK(f != nullptr);
    if (f == nullptr) return;
    int found = 0;
    bool inside = false;
    char line[512];
    while (fgets(line, sizeof line, f) != nullptr) {
        if (strncmp(line, "const char* CheckMode(", 22) == 0) inside = strchr(line, '}') == nullptr;
        else if (line[0] == '}') inside = false;
        char* const at = inside ? strstr(line, "return \"") : nullptr;
        if (at == nullptr) continue;
        char* const why = at + 8;
        char* const end = strchr(why, '"');
        if (end == nullptr) continue;
        *end = 0;
        if (strcmp(why, "already started") == 0) continue; // 1 回の起動で 2 度呼んだときだけ
        found++;
        const char* const s = platform::hdmiShortReason(why);
        if (strcmp(s, "not used.") == 0) printf("no short reason: %s\n", why);
        CHECK(strcmp(s, "not used.") != 0);
        note.notUsed(4096, 2160, s);
        CHECK(fits(note.text));
    }
    fclose(f);
    CHECK_EQ(found, 9);

    // ほかのメッセージが出ていれば待つ。設定メニューを開いてもらう知らせだけは 30 秒まで
    constexpr uint64_t kSec = 1000000;
    CHECK(platform::hdmiNoteDue(false, false, 0, kSec));
    CHECK(!platform::hdmiNoteDue(true, false, 1000 * kSec, kSec));
    CHECK(!platform::hdmiNoteDue(true, true, 29 * kSec, kSec));
    CHECK(platform::hdmiNoteDue(true, true, 30 * kSec, kSec));
    platform::HdmiRevert revert;
    CHECK_EQ(revert.left(0, kSec), 0u);
    revert.start(180 * kSec);
    CHECK_EQ(revert.left(15 * kSec, kSec), 165u);
    CHECK_EQ(revert.left(181 * kSec, kSec), 0u);
}

// hdmi_mode.txt、hdmi_mode.new と信号のまね
struct FakeEnv {
    char file[32] = "", fresh[32] = ""; // .txt と .new の中身 (空ならない)
    bool canWrite = true, canDelete = true, resizes = true;
    platform::HdmiStart starts = platform::HDMI_START_OK;
    int started = 0;
    bool record(const char* word) {
        if (canWrite) strcpy(file, word), fresh[0] = 0; // .new に書いて .txt に替える
        return canWrite;
    }
    bool remove(bool isFresh) {
        char* const f = isFresh ? fresh : file;
        if (f[0] != 0 && canDelete) f[0] = 0;
        return f[0] == 0;
    }
    bool forget() { return platform::hdmiForget(*this); }
    platform::HdmiTrial trial() const { // 次の起動で読む記録: .txt がなければ .new
        const char* const word = file[0] != 0 ? file : fresh;
        char text[48];
        snprintf(text, sizeof text, "%s x", word);
        return platform::hdmiTrialState(word[0] != 0 ? platform::HDMI_RECORD_READ : platform::HDMI_RECORD_NONE, text, "x");
    }
    platform::HdmiStart start() {
        started++;
        return starts;
    }
    bool resize() { return resizes; }
};

static void testSwitch() {
    using namespace platform;
    const HdmiTrial kTrials[] = {HDMI_TRIAL_NEW, HDMI_TRIAL_OK};
    for (HdmiTrial t : kTrials) {
        const char* const before = t == HDMI_TRIAL_OK ? "ok" : "";
        FakeEnv good;
        strcpy(good.file, before);
        CHECK_EQ((int)hdmiSwitch(good, true, t), (int)HDMI_SWITCHED);
        CHECK_EQ(strcmp(good.file, t == HDMI_TRIAL_OK ? "ok" : "trying"), 0);

        FakeEnv kept; // 元の画面のまま: 確かめ済みは ok のまま。初めてなら trying のままで、起動し終えたら呼んだ側が消す
        strcpy(kept.file, before);
        kept.starts = HDMI_START_KEPT;
        CHECK_EQ((int)hdmiSwitch(kept, true, t), (int)HDMI_KEPT);
        CHECK_EQ(strcmp(kept.file, t == HDMI_TRIAL_OK ? "ok" : "trying"), 0);

        FakeEnv restored; // 信号を変えたあとで失敗し、元の画面に戻した: 再起動しない。確かめ済みは ok のまま、初めてなら trying のまま
        strcpy(restored.file, before);
        restored.starts = HDMI_START_RESTORED;
        CHECK_EQ((int)hdmiSwitch(restored, true, t), (int)HDMI_RESTORED);
        CHECK_EQ((int)restored.trial(), (int)(t == HDMI_TRIAL_OK ? HDMI_TRIAL_OK : HDMI_TRIAL_FAILED));

        // 画面が出ない: 再起動する。確かめてあったモードなら、記録を消して確かめからやり直す
        const char* const after = t == HDMI_TRIAL_OK ? "" : "trying";
        FakeEnv broken; // 元の画面に戻せたか分からない
        strcpy(broken.file, before);
        broken.starts = HDMI_START_BROKEN;
        CHECK_EQ((int)hdmiSwitch(broken, true, t), (int)HDMI_RESTART);
        CHECK_EQ(strcmp(broken.file, after), 0);

        FakeEnv noScreen; // 画面を作り直せない
        strcpy(noScreen.file, before);
        noScreen.resizes = false;
        CHECK_EQ((int)hdmiSwitch(noScreen, true, t), (int)HDMI_RESTART);
        CHECK_EQ(strcmp(noScreen.file, after), 0);

        FakeEnv option; // cmdline.txt の指定では、記録に触らない
        option.starts = HDMI_START_BROKEN;
        CHECK_EQ((int)hdmiSwitch(option, false, HDMI_TRIAL_NEW), (int)HDMI_RESTART);
        CHECK_EQ((int)option.file[0], 0);
    }
    // 確かめてあったモードが毎回失敗する: 再起動は多くても 2 回で、そのあとは切り替えない。記録は .txt、.new だけ、両方のどれでも同じ
    for (int where = 0; where < 3; where++)
        for (int canWrite = 0; canWrite < 2; canWrite++)
            for (int canDelete = 0; canDelete < 2; canDelete++) {
                FakeEnv always;
                if (where != 1) strcpy(always.file, "ok");
                if (where != 0) strcpy(always.fresh, "ok");
                CHECK_EQ((int)always.trial(), (int)HDMI_TRIAL_OK);
                always.resizes = false;
                always.canWrite = canWrite != 0;
                always.canDelete = canDelete != 0;
                int restarts = 0, stops = 0, boots = 0;
                for (; boots < 5; boots++) {
                    const HdmiTrial t = always.trial();
                    if (t == HDMI_TRIAL_FAILED) break;
                    const HdmiSwitch r = hdmiSwitch(always, true, t);
                    if (r == HDMI_RESTART) restarts++;
                    if (r == HDMI_STOP) stops++;
                    if (r != HDMI_RESTART) break; // 止まったか、切り替えずに動いている
                }
                CHECK(boots < 5);
                // 消せれば確かめからやり直すので 2 回 (trying と書けなければ、2 回目は切り替えない)。消せなくても trying と書ければ 1 回
                CHECK_EQ(restarts, canDelete != 0 && canWrite != 0 ? 2 : canDelete != 0 || canWrite != 0 ? 1 : 0);
                CHECK_EQ(stops, canDelete == 0 && canWrite == 0 ? 1 : 0);
            }
    { // .new を消せないときは .txt を消さない (.txt だけを消すと、.new の古い記録が使われる)
        struct {
            int txt = 0;
            bool remove(bool fresh) {
                if (!fresh) txt++;
                return !fresh;
            }
        } files;
        CHECK(!hdmiForget(files));
        CHECK_EQ(files.txt, 0);
    }
    FakeEnv readOnly;
    readOnly.canWrite = false;
    CHECK_EQ((int)hdmiSwitch(readOnly, true, HDMI_TRIAL_NEW), (int)HDMI_NOT_RECORDED);
    CHECK_EQ(readOnly.started, 0);
}

// 主ループのまね: 書き戻しが何回か失敗してから成功するまで再起動せず、X68000 を動かし続ける
struct LoopEnv {
    uint64_t t = 0;
    int failures = 0, tries = 0;
    bool busy = false, dirty = true;
    uint64_t lastTry = 0, shortest = ~0ull; // 前に試した時刻と、試した間隔の最短
    uint64_t now() const { return t; }
    bool ready() const { return !busy; }
    bool writeBack() {
        if (tries++ > 0 && t - lastTry < shortest) shortest = t - lastTry;
        lastTry = t;
        t += 30; // 書くのにかかる時間
        if (tries <= failures) return false;
        dirty = false;
        return true;
    }
};
static void testRevert() {
    using namespace platform;
    for (int failures = 0; failures < 5; failures++) {
        LoopEnv env;
        env.failures = failures;
        HdmiRevert revert;
        revert.start(18000);
        bool restarted = false;
        while (env.t < 100000 && !restarted) {
            env.t += 10;
            env.busy = env.t < 20000; // 時間が過ぎたときは、ほかの作業の途中
            restarted = hdmiRevertStep(revert, env, 500);
            if (!restarted) CHECK(env.dirty && revert.waiting());
        }
        CHECK(restarted && !env.dirty);
        CHECK_EQ(env.tries, failures + 1);
        CHECK(env.shortest >= 500);
        CHECK(env.t >= 20000u + 500u * failures && env.t < 20000u + 600u * (failures + 1));
    }
    { // 試している間に確かめたら、やめる
        LoopEnv env;
        env.failures = 100;
        HdmiRevert revert;
        revert.start(100);
        env.t = 200;
        CHECK(!hdmiRevertStep(revert, env, 500));
        revert.cancel();
        env.t = 5000;
        CHECK(!hdmiRevertStep(revert, env, 500));
        CHECK_EQ(env.tries, 1);
    }
    // 動いている間に画面が出なくなった: 記録を変えてから再起動する。変えられなければ再起動しない
    for (int confirmed = 0; confirmed < 2; confirmed++)
        for (int writable = 0; writable < 2; writable++) {
            FakeEnv record;
            strcpy(record.file, confirmed != 0 ? "ok" : "trying");
            record.canWrite = record.canDelete = writable != 0;
            HdmiRevert revert;
            const bool restart = hdmiRestartRunning(revert, record, true, confirmed != 0, 1000);
            CHECK_EQ(restart, confirmed == 0 || writable != 0);
            CHECK_EQ(revert.due(1000), restart);
            if (restart) CHECK_EQ((int)record.trial(), (int)(confirmed != 0 ? HDMI_TRIAL_NEW : HDMI_TRIAL_FAILED));
        }
    { // cmdline.txt の指定では、記録に触らない
        FakeEnv record;
        strcpy(record.file, "ok");
        HdmiRevert revert;
        CHECK(hdmiRestartRunning(revert, record, false, true, 1000));
        CHECK_EQ((int)record.trial(), (int)HDMI_TRIAL_OK);
    }
}

// hdmi_mode= を指定しないとき: フレームバッファは 1 枚で、自動の戻しは動かず、vsync_lock の決め方も 1 枚のときのまま
// (設定の読み書きは boot_profile_test.cpp)
static void testUnset() {
    using namespace platform;
    CHECK(!HdmiFlip().on);
    CHECK(!HdmiRevert().due(~0ull));

    VsyncPhaseLock l;
    l.setTwoBuffers(false); // Emulator::setVsyncLock() の既定の値
    l.setHdmiPeriod(16666667);
    CHECK_EQ(l.lead(), VsyncPhaseLock::kInitialLeadNs);
    for (int32_t until = -8000000; until <= 8000000; until += 1000000)
        for (int64_t ahead = -20000000; ahead <= 20000000; ahead += 5000000) CHECK_EQ(l.scheduleUntil(until, ahead), until);
}

// 3840x2160: 帰線の形は CTA-861 の 60Hz (VIC 97) と同じ。周期は X68000 の 31kHz のモード
static void test4K() {
    HdmiMode m, s;
    CHECK(platform::hdmiParseMode("3840x2160", m));
    CHECK(platform::hdmiParseMode("3840x2160-60", s));
    CHECK(within(m.periodNs(), 18031746, 10));
    CHECK_EQ(s.periodNs(), 16666667u);
    CHECK_EQ((unsigned)m.vic, 0u); // 60Hz ではないので、番号を名乗らない
    CHECK_EQ((unsigned)s.vic, 97u);
    CHECK_EQ(m.width, 3840u);
    CHECK_EQ(m.height, 2160u);
    CHECK_EQ(m.hTotal(), 4400u);
    CHECK_EQ(m.vTotal(), 2250u);
    CHECK_EQ(m.hFront, s.hFront);
    CHECK_EQ(m.hSync, s.hSync);
    CHECK_EQ(m.hBack, s.hBack);
    CHECK_EQ(m.vFront, s.vFront);
    CHECK_EQ(m.vSync, s.vSync);
    CHECK_EQ(m.vBack, s.vBack);
    // 55.46Hz を試したプロジェクター (#785) の EDID の範囲: 垂直 49〜65Hz、水平 30〜250kHz、600MHz まで (HF-VSDB)
    for (const HdmiMode* p : {&m, &s}) {
        const uint32_t hHz = p->clockKHz * 1000 / p->hTotal(), vHz = hHz / p->vTotal();
        CHECK(hHz >= 30000 && hHz <= 250000);
        CHECK(vHz >= 49 && vHz <= 65);
        CHECK(p->clockKHz > 340000 && p->clockKHz <= 600000);
    }
    // 記録は別のモードとして扱う
    CHECK_EQ((int)platform::hdmiTrialState(platform::HDMI_RECORD_READ, "trying 3840x2160-60 60ed3081\n", "3840x2160 60ed3081"),
             (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)platform::hdmiGuardPlan(platform::HDMI_RECORD_READ, "ok 3840x2160 60ed3081\n", "3840x2160").what,
             (int)platform::HDMI_GUARD_ARM);

    // AVI の縦横比は、VIC がなくて 16:9 のときだけ書く
    CHECK_EQ((unsigned)m.aviAspect(), 0x28u);
    CHECK_EQ((unsigned)s.aviAspect(), 0x08u);
    for (const char* name : {"2560x1080", "2880x1200", "3840x1600", "3840x1600-50"}) {
        CHECK(platform::hdmiParseMode(name, m));
        CHECK_EQ((unsigned)m.aviAspect(), 0x08u);
    }

    // 9 つの数で書いたモードには VIC がないので、16:9 ちょうどなら書く。1 画素でも違えば書かない
    static const struct {
        const char* text;
        unsigned pb2;
    } kNumbers[] = {{"1920,88,44,148,1080,4,5,36,148500", 0x28},       {"2560,48,32,80,1440,3,5,33,241500", 0x28},
                    {"3840,176,88,296,2160,8,10,72,549032", 0x28},     {"1922,88,44,146,1080,4,5,36,148500", 0x08},
                    {"1920,88,44,148,1200,4,5,36,148500", 0x08},       {"1600,88,44,148,1200,4,5,36,148500", 0x08},
                    {"3840,48,32,80,1600,3,10,29,364247", 0x08}};
    for (const auto& c : kNumbers) {
        CHECK(platform::hdmiParseMode(c.text, m));
        CHECK_EQ((unsigned)m.vic, 0u);
        CHECK_EQ((unsigned)m.aviAspect(), c.pb2);
    }

    // クロックを作る値: できるクロックとの差は 1kHz まで。594MHz は範囲の上の端
    static const struct {
        uint32_t kHz, d;
    } kClocks[] = {{198000, 5}, {209054, 4}, {327600, 3}, {364247, 3}, {491799, 2}, {549032, 2}, {593952, 2}, {594000, 2}};
    for (const auto& c : kClocks) {
        uint32_t f, d;
        CHECK(platform::hdmiClockFor(c.kHz, f, d));
        CHECK_EQ(d, c.d);
        CHECK(f < 1u << 29);
        const uint32_t made = (uint32_t)(((uint64_t)f * 13500 / (5 * d) + (1u << 19)) >> 20);
        CHECK(made + 1 >= c.kHz && made <= c.kHz + 1);
    }
    uint32_t f, d;
    CHECK(!platform::hdmiClockFor(594001, f, d));
}

static platform::HdmiTrial trialOf(const char* text, const char* name) {
    return platform::hdmiTrialState(platform::HDMI_RECORD_READ, text, name);
}

int main() {
    testSwitch();
    testRevert();
    testUnset();
    HdmiMode m;
    CHECK(platform::hdmiParseMode("1920,88,44,148,1080,4,5,36,148500", m));
    CHECK_EQ(m.width, 1920u);
    CHECK_EQ(m.hFront, 88u);
    CHECK_EQ(m.vBack, 36u);
    CHECK_EQ(m.periodNs(), 16666667u);
    CHECK_EQ((unsigned)m.vic, 0u);

    CHECK(platform::hdmiParseMode("2560x1080", m));
    CHECK_EQ((unsigned)m.vic, 90u);
    CHECK_EQ(m.hTotal(), 3000u);
    CHECK_EQ(m.vTotal(), 1100u);
    CHECK_EQ(m.periodNs(), 16666667u);

    // X68000 の 31kHz のモードの周期 (vsync_lock が合わせられるのは 400ppm 以内)
    CHECK(platform::hdmiParseMode("2880x1200", m));
    CHECK(within(m.periodNs(), 18031746, 10));
    CHECK(platform::hdmiParseMode("3840x1600", m));
    CHECK_EQ(m.width, 3840u);
    CHECK_EQ(m.height, 1600u);
    CHECK(within(m.periodNs(), 18031746, 10));
    CHECK(platform::hdmiParseMode("3840x1600-50", m));
    CHECK(within(m.periodNs(), 20000000, 100));
    CHECK(m.clockKHz <= 340000);
    test4K();

    static const char* const kBad[] = {"", "off", "2560x1081", "2560x10801", "2560x108", "1920,88,44,148,1080,4,5,36",
                                       "1920,88,44,148,1080,4,5,36,148500,1", "1920,0,44,148,1080,4,5,36,148500",
                                       "5120,88,44,148,1440,4,5,36,148500", "1920,88,44,148,1080,4,5,36,700000",
                                       "1920,88,44,148,1080,4,5,36,99999999999"};
    for (const char* s : kBad) CHECK(!platform::hdmiParseMode(s, m));
    CHECK(!platform::hdmiParseMode(nullptr, m));

    // 記録がないときだけが「初めて」。読めない、空、壊れているときは切り替えない
    CHECK_EQ((int)platform::hdmiTrialState(platform::HDMI_RECORD_NONE, "", "3840x1600"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)platform::hdmiTrialState(platform::HDMI_RECORD_ERROR, "", "3840x1600"), (int)platform::HDMI_TRIAL_UNREADABLE);
    CHECK_EQ((int)trialOf("", "3840x1600"), (int)platform::HDMI_TRIAL_UNREADABLE);
    CHECK_EQ((int)trialOf("tryi", "3840x1600"), (int)platform::HDMI_TRIAL_UNREADABLE);
    CHECK_EQ((int)trialOf("trying 3840x1600\n", "3840x1600"), (int)platform::HDMI_TRIAL_FAILED);
    CHECK_EQ((int)trialOf("ok 3840x1600\r\n", "3840x1600"), (int)platform::HDMI_TRIAL_OK);
    CHECK_EQ((int)trialOf("ok 3840x1600", "3840x1600"), (int)platform::HDMI_TRIAL_OK);
    CHECK_EQ((int)trialOf("ok 2880x1200\n", "3840x1600"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)trialOf("ok 3840x1600-50\n", "3840x1600"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)trialOf("ok", "3840x1600"), (int)platform::HDMI_TRIAL_UNREADABLE);
    // 名前とモニターの組。違うモニターか、モニターのない記録なら、確かめからやり直す
    CHECK_EQ((int)trialOf("ok 3840x1600 2cee1234\n", "3840x1600 2cee1234"), (int)platform::HDMI_TRIAL_OK);
    CHECK_EQ((int)trialOf("trying 3840x1600 2cee1234\n", "3840x1600 2cee1234"), (int)platform::HDMI_TRIAL_FAILED);
    CHECK_EQ((int)trialOf("ok 3840x1600 2cee1234\n", "3840x1600 2cee1235"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)trialOf("trying 3840x1600 2cee1234\n", "3840x1600 2cee1235"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)trialOf("ok 3840x1600\n", "3840x1600 2cee1234"), (int)platform::HDMI_TRIAL_NEW);

    // 確かめがないまま時間が過ぎた: 書き戻せない間は再起動せず、5 秒おきに何回でも試す
    constexpr uint64_t kSec = 1000000;
    platform::HdmiRevert revert;
    CHECK(!revert.due(1000 * kSec)); // 待っていない
    revert.start(180 * kSec);
    int asked = 0;
    uint64_t restarted = 0;
    for (uint64_t now = 0; now < 300 * kSec && restarted == 0; now += kSec / 10) {
        if (!revert.due(now)) continue;
        asked++;
        if (now >= 200 * kSec) restarted = now; // ここから書き戻せる
        else revert.refused(now, 5 * kSec);
    }
    CHECK_EQ(asked, 5);
    CHECK_EQ(restarted, 200 * kSec);
    revert.start(180 * kSec);
    revert.cancel(); // 確かめた
    revert.refused(181 * kSec, 5 * kSec);
    CHECK(!revert.due(1000 * kSec));

    // pix68k.cfg に書いてあれば、off でも組み合わせのファイルより優先する
    CHECK_EQ(platform::hdmiChooseMode(true, 0, 3), 0);
    CHECK_EQ(platform::hdmiChooseMode(true, 1, 3), 1);
    CHECK_EQ(platform::hdmiChooseMode(false, 0, 3), 3);
    CHECK_EQ(platform::hdmiChooseMode(false, 0, 0), 0);
    testGuard();
    testMark();
    testNote();
    return finish();
}
