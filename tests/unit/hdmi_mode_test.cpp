// baremetal/hdmi_mode.h のテスト: モードの読み取り、周期、確かめの記録、切り替えに失敗したときの戻し
#include "../../baremetal/hdmi_mode.h"
#include "../../baremetal/hdmi_flip.h"
#include "platform/osd_message.h"
#include "platform/vsync_lock.h"
#include "test_check.h"

#include <initializer_list>
#include <stdio.h>
#include <string>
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
    CHECK_EQ(found, 6); // ほかの 3 つは hdmiEdidRefusal() (testNative() で見る)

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

// EDID の詳細タイミング。数は 1920x1200 のノート PC 型の画面 (#796)
static void testNative() {
    uint8_t d[18] = {0x2c, 0x41, 0x80, 0x4a, 0x71, 0xb0, 0x24, 0x40, 0x10, 0x10, 0x3e, 0x00, 0x2e, 0xbc, 0x10, 0x00, 0x00, 0x1a};
    HdmiMode m;
    CHECK(platform::hdmiModeFromDetailed(d, m));
    CHECK_EQ(m.width, 1920u);
    CHECK_EQ(m.hFront, 16u);
    CHECK_EQ(m.hSync, 16u);
    CHECK_EQ(m.hBack, 298u);
    CHECK_EQ(m.height, 1200u);
    CHECK_EQ(m.vFront, 3u);
    CHECK_EQ(m.vSync, 14u);
    CHECK_EQ(m.vBack, 19u);
    CHECK_EQ(m.clockKHz, 166840u);
    CHECK_EQ(m.hTotal(), 2250u);
    CHECK_EQ(m.vTotal(), 1236u);
    CHECK(m.hSyncPositive && !m.vSyncPositive);
    CHECK_EQ((unsigned)m.vic, 0u);
    CHECK_EQ((unsigned)m.aviAspect(), 0x08u);
    uint32_t f, div;
    CHECK(platform::hdmiClockFor(m.clockKHz, f, div));
    CHECK_EQ(div, 5u);

    HdmiMode same;
    CHECK(platform::hdmiParseMode("1920,16,16,298,1200,3,14,19,166840", same));
    CHECK(m.sameTiming(same)); // 向きは見ない
    CHECK(platform::hdmiParseMode("1920,16,16,298,1200,3,14,19,166830", same));
    CHECK(!m.sameTiming(same));
    CHECK(!HdmiMode().sameTiming(m));

    // 上の桁が分かれている数: 1080p60 の前の帰線 88 を 344 (0x158)、同期を 300 (0x12c) に、縦の前の帰線を 20、同期を 18 にしたもの
    const uint8_t wide[18] = {0x02, 0x3a, 0x80, 0x18, 0x73, 0x38, 0x2d, 0x40, 0x58, 0x2c, 0x42, 0x55, 0, 0, 0, 0, 0, 0x1e};
    CHECK(platform::hdmiModeFromDetailed(wide, m));
    CHECK_EQ(m.hFront, 0x158u);
    CHECK_EQ(m.hSync, 0x12cu);
    CHECK_EQ(m.hBack, 0x318u - 0x158u - 0x12cu);
    CHECK_EQ(m.vFront, 20u);
    CHECK_EQ(m.vSync, 18u);
    CHECK_EQ(m.vBack, 7u);
    CHECK(m.hSyncPositive && m.vSyncPositive);

    // 使えない形
    const auto bad = [&](unsigned at, uint8_t v) {
        uint8_t x[18];
        memcpy(x, d, sizeof x);
        x[at] = v;
        HdmiMode r;
        CHECK(!platform::hdmiModeFromDetailed(x, r));
        CHECK_EQ(r.width, 0u);
    };
    bad(17, 0x9a); // 飛び越し走査
    bad(17, 0x0a); // アナログの同期
    bad(17, 0x12); // 複合の同期
    bad(15, 1);    // 枠
    bad(16, 1);
    bad(9, 0);     // 同期の幅がない
    bad(6, 17);    // 帰線が、前の帰線と同期で埋まっている
    d[0] = d[1] = 0; // 詳細タイミングでない記述
    CHECK(!platform::hdmiModeFromDetailed(d, m));

    CHECK_EQ((int)platform::hdmiNativeKind("native"), (int)platform::HDMI_NATIVE_EXACT);
    CHECK_EQ((int)platform::hdmiNativeKind("native-55"), (int)platform::HDMI_NATIVE_55);
    for (const char* s : {"nativ", "native1", "native-", "native-5", "native-555", "off", ""}) CHECK_EQ((int)platform::hdmiNativeKind(s), (int)platform::HDMI_NATIVE_NO);
    // native-55: 形はそのままで、周期だけを X68000 に合わせる
    HdmiMode slow = same;
    CHECK(platform::hdmiSlowTo55(slow));
    CHECK_EQ(slow.clockKHz, 154228u);
    CHECK_EQ(slow.hTotal(), 2250u);
    CHECK_EQ(slow.vTotal(), 1236u);
    CHECK(within(slow.periodNs(), 18031746, 10));
    CHECK(platform::hdmiClockFor(slow.clockKHz, f, div));
    CHECK(!platform::hdmiSlowTo55(slow)); // もう遅い
    CHECK_EQ(slow.clockKHz, 154228u);
    CHECK(platform::hdmiParseMode("3840x2160-60", slow));
    CHECK(platform::hdmiSlowTo55(slow));
    CHECK_EQ(slow.clockKHz, 549032u); // 3840x2160 と同じ
    CHECK_EQ((unsigned)slow.vic, 0u);
    // 試験用の縦の合計 (#796): 周期と横はそのままで、後ろの帰線とクロックだけが変わる
    const struct { uint32_t lines, vBack, kHz; } kLines[] = {{1337, 120, 166831}, {1280, 63, 159718}, {1250, 33, 155975}};
    HdmiMode asked;
    CHECK(platform::hdmiParseMode("1920,16,16,298,1200,3,14,19,166840", asked));
    for (const auto& t : kLines) {
        HdmiMode x = asked;
        CHECK(platform::hdmiSlowTo55(x, t.lines));
        CHECK_EQ(x.vTotal(), t.lines);
        CHECK_EQ(x.vBack, t.vBack);
        CHECK_EQ(x.clockKHz, t.kHz);
        CHECK_EQ(x.hTotal(), 2250u);
        CHECK_EQ(x.vFront, asked.vFront);
        CHECK_EQ(x.vSync, asked.vSync);
        CHECK(x.hSyncPositive == asked.hSyncPositive && x.vSyncPositive == asked.vSyncPositive);
        CHECK(x.clockKHz < asked.clockKHz); // 推奨のクロックを超えない
        CHECK(within(x.periodNs(), 18031746, 60));
        CHECK(platform::hdmiClockFor(x.clockKHz, f, div));
    }
    for (uint32_t bad : {1u, 1235u, 1338u, 0xffffffffu}) { // 今より短い、クロックが推奨を超える
        HdmiMode x = asked;
        CHECK(!platform::hdmiSlowTo55(x, bad));
        CHECK(x.sameTiming(asked));
    }
    for (uint32_t n : {1236u, 1249u, 1338u, 2250u}) CHECK(!platform::hdmiTestLines(n));
    for (uint32_t n : {0u, 1280u, 2270u, 2274u}) CHECK(!platform::hdmiTestPixels(n));
    // native-55 が選ぶ形: この画面では横の合計が 2272
    const platform::HdmiRange any; // 範囲の記述なし
    HdmiMode picked = asked;
    CHECK(platform::hdmiNative55(picked, any));
    CHECK_EQ(picked.hTotal(), 2272u);
    CHECK_EQ(picked.vTotal(), 1236u);
    CHECK_EQ(picked.clockKHz, 155736u);
    HdmiMode old = asked;
    CHECK(platform::hdmiNative55(old, any, 0, 2250) && old.clockKHz == 154228 && old.hBack == asked.hBack); // 試験用: 元の形
    // 倍数が Wi-Fi に入るか
    for (uint32_t kHz : {154228u, 155599u, 159718u, 166831u, 25175u}) CHECK(platform::hdmiNearWifi(kHz));
    for (uint32_t kHz : {155736u, 155975u, 0u}) CHECK(!platform::hdmiNearWifi(kHz));
    // 初めから入らなければ延ばさない。2% までに避けられなければ、そのまま
    HdmiMode big;
    CHECK(platform::hdmiParseMode("3840x2160-60", big) && platform::hdmiNative55(big, any));
    CHECK_EQ(big.clockKHz, 549032u);
    HdmiMode small;
    CHECK(platform::hdmiParseMode("1024,24,136,160,768,3,6,29,65000", small));
    HdmiMode kept = small;
    CHECK(platform::hdmiNative55(kept, any) && platform::hdmiNearWifi(kept.clockKHz) && kept.hTotal() == small.hTotal());
    // 標準の 1080p60 でも避けられ、横は偶数のまま
    CHECK(platform::hdmiParseMode("1920,88,44,148,1080,4,5,36,148500", small));
    HdmiMode hd = small;
    CHECK(platform::hdmiNative55(hd, any) && !platform::hdmiNearWifi(hd.clockKHz) && hd.hTotal() % 2 == 0 && hd.hTotal() - small.hTotal() <= small.hTotal() / 50);
    CHECK(within(hd.periodNs(), 18031746, 80));
    CHECK_EQ(hd.hTotal(), 2220u);
    HdmiMode longer = asked;
    CHECK(platform::hdmiSlowTo55(longer, 0, 2272));
    CHECK_EQ(longer.hTotal(), 2272u);
    CHECK_EQ(longer.vTotal(), 1236u);
    CHECK_EQ(longer.hBack, 320u);
    CHECK_EQ(longer.clockKHz, 155736u);
    CHECK(within(longer.periodNs(), 18031746, 60));
    CHECK(platform::hdmiClockFor(longer.clockKHz, f, div));
    HdmiMode slow2 = asked;
    CHECK(platform::hdmiSlowTo55(slow2, longer.vTotal(), longer.hTotal()) && slow2.sameTiming(longer)); // CheckMode() の見方
    slow2 = asked;
    CHECK(!platform::hdmiSlowTo55(slow2, 0, 2248) && slow2.sameTiming(asked));
    // 延ばすとモニターの範囲を外れるなら、延ばさない形に戻る。行の数と周期が同じなので横と縦の周波数は変わらず、
    // 外れるのはクロックの上限だけ
    platform::HdmiRange range;
    range.vMin = 50, range.vMax = 60, range.hMin = 30, range.hMax = 80, range.clockMHz = 170;
    HdmiMode fits = asked;
    CHECK(platform::hdmiNative55(fits, range) && fits.hTotal() == 2272 && range.allows(fits));
    range.clockMHz = 155; // 155.736MHz は外れ、154.228MHz は入る
    HdmiMode back = asked;
    CHECK(platform::hdmiNative55(back, range) && back.hTotal() == 2250 && back.clockKHz == 154228 && range.allows(back));
    CHECK(!range.allows(fits));
    range.clockMHz = 150; // どちらも外れる: 延ばさない形で、CheckMode() が断る
    back = asked;
    CHECK(platform::hdmiNative55(back, range) && back.hTotal() == 2250 && !range.allows(back));
    range.clockMHz = 170, range.hMin = 69;
    CHECK(!range.allows(fits));
    range.hMin = 30, range.vMin = 56;
    CHECK(!range.allows(fits));
    range.clockMHz = 0; // クロックだけ書いていない: 縦の下限は守る
    CHECK(!range.allows(fits));
    CHECK(platform::HdmiRange().allows(fits)); // どれも書いていない

    // 記録: 口とタイミングが違えば、確かめからやり直す
    char key0[platform::kHdmiKeySize], key1[platform::kHdmiKeySize], other[platform::kHdmiKeySize];
    const auto with = [](const char* word, const char* key) {
        static char text[64];
        snprintf(text, sizeof text, "%s %s\n", word, key);
        return (int)platform::hdmiTrialState(platform::HDMI_RECORD_READ, text, key);
    };
    const auto read = [](const char* word, const char* saved, const char* now) {
        char text[64];
        snprintf(text, sizeof text, "%s %s\n", word, saved);
        return (int)platform::hdmiTrialState(platform::HDMI_RECORD_READ, text, now);
    };
    platform::hdmiRecordKey(key0, "2560x1080", 0x09e58b08, 0, nullptr);
    CHECK_EQ(strcmp(key0, "2560x1080 09e58b08"), 0); // 前の版の記録と同じ
    CHECK_EQ(read("ok", "2560x1080 09e58b08", key0), (int)platform::HDMI_TRIAL_OK);
    platform::hdmiRecordKey(key1, "2560x1080", 0x09e58b08, 1, nullptr);
    CHECK_EQ(strcmp(key1, "2560x1080 09e58b08-1"), 0);
    for (const char* word : {"ok", "ok1", "ok2", "trying"}) {
        CHECK_EQ(read(word, key0, key1), (int)platform::HDMI_TRIAL_NEW);
        CHECK_EQ(read(word, key1, key0), (int)platform::HDMI_TRIAL_NEW);
    }
    CHECK_EQ(with("ok", key1), (int)platform::HDMI_TRIAL_OK);
    CHECK_EQ(with("trying", key1), (int)platform::HDMI_TRIAL_FAILED);
    platform::hdmiRecordKey(key0, "native-55", 0x09e58b08, 1, &fits);
    CHECK_EQ(with("ok", key0), (int)platform::HDMI_TRIAL_OK);
    CHECK_EQ(with("start2", key0), (int)platform::HDMI_TRIAL_FAILED); // 切れずに 64 文字に入る
    CHECK_EQ(read("ok", "native-55 09e58b08", key0), (int)platform::HDMI_TRIAL_NEW); // タイミングのない記録
    platform::hdmiRecordKey(other, "native-55", 0x09e58b08, 0, &fits);
    CHECK_EQ(read("ok", other, key0), (int)platform::HDMI_TRIAL_NEW);
    { // 起動の守りは名前だけで見つけ、書き直しても口とタイミングを落とさない
        const struct { const char *word, *next; platform::HdmiGuard what; } kSteps[] = {
            {"ok", "start", platform::HDMI_GUARD_ARM}, {"start", "ok1", platform::HDMI_GUARD_STOPPED},
            {"ok1", "start1", platform::HDMI_GUARD_ARM}, {"start1", "ok2", platform::HDMI_GUARD_STOPPED},
            {"ok2", "start2", platform::HDMI_GUARD_ARM}, {"start2", "trying", platform::HDMI_GUARD_GIVE_UP}};
        struct Env {
            char file[64];
            platform::HdmiRecord read(char (&text)[64]) { snprintf(text, sizeof text, "%s", file); return platform::HDMI_RECORD_READ; }
            bool write(const char* line) { snprintf(file, sizeof file, "%s", line); return true; }
            bool forget() { file[0] = 0; return true; }
            void watch(bool) {}
            bool answers() { return true; }
        };
        for (const auto& s : kSteps) {
            Env env;
            snprintf(env.file, sizeof env.file, "%s %s", s.word, key0);
            CHECK_EQ((int)platform::hdmiGuardPlan(platform::HDMI_RECORD_READ, env.file, "native-55").what, (int)s.what);
            CHECK_EQ((int)platform::hdmiGuardPlan(platform::HDMI_RECORD_READ, env.file, "native").what, (int)platform::HDMI_GUARD_NONE);
            platform::HdmiBootGuard guard;
            guard.begin(env, "native-55");
            char want[64];
            snprintf(want, sizeof want, "%s %s", s.next, key0);
            CHECK_EQ(strcmp(env.file, want), 0);
        }
    }
    HdmiMode changes[10];
    for (HdmiMode& c : changes) c = fits;
    changes[0].hBack += 2, changes[1].vBack++, changes[2].clockKHz += 10, changes[3].hFront += 2, changes[4].hSync += 2;
    changes[5].vFront++, changes[6].vSync++, changes[7].hSyncPositive = !fits.hSyncPositive, changes[8].vSyncPositive = !fits.vSyncPositive;
    changes[9].hBack -= 2, changes[9].hFront += 2; // 合計は同じ
    for (const HdmiMode& c : changes) {
        platform::hdmiRecordKey(other, "native-55", 0x09e58b08, 1, &c);
        CHECK_EQ(read("ok", other, key0), (int)platform::HDMI_TRIAL_NEW);
        CHECK_EQ(read("trying", other, key0), (int)platform::HDMI_TRIAL_NEW);
    }

    // ファームウェアが、もう推奨のタイミングで出しているか
    {
        const auto shows = [](const HdmiMode& m) { // m を出しているときに読める値
            platform::HdmiShown x;
            x.pixels = m.hTotal() * m.vTotal(), x.periodNs = m.periodNs();
            x.h1 = m.hFront << 16 | platform::kHdmiSyncBits | m.width, x.h2 = m.hBack << 16 | m.hSync;
            x.v1 = m.vBack << 16 | m.vSync, x.v2 = m.vFront << 16 | m.height;
            return x;
        };
        const auto same = [&](const platform::HdmiShown& x) { return (int)platform::hdmiSameTiming(asked, x); };
        platform::HdmiShown x = shows(asked);
        CHECK_EQ(same(x), (int)platform::HDMI_SAME);
        for (uint32_t bits : {0u, 0x4000u, 0x8000u}) { // 同期の向きは比べない
            x.h1 = (x.h1 & ~platform::kHdmiSyncBits) | bits;
            CHECK_EQ(same(x), (int)platform::HDMI_SAME);
        }
        for (uint32_t ns : {20000000u, 16685333u}) { // 50Hz と、0.1% 遅い 59.94Hz
            x = shows(asked), x.periodNs = ns;
            CHECK_EQ(same(x), (int)platform::HDMI_DIFFERENT);
        }
        // 合計と周期は同じで、帰線と同期の分け方だけが違う
        HdmiMode split[6];
        for (HdmiMode& c : split) c = asked;
        split[0].hFront += 8, split[0].hBack -= 8;
        split[1].hSync += 8, split[1].hBack -= 8;
        split[2].hFront -= 1, split[2].hSync += 1; // 1 画素だけ
        split[3].vFront += 1, split[3].vBack -= 1;
        split[4].vSync += 1, split[4].vBack -= 1;
        split[5].vFront += 1, split[5].vSync -= 1;
        for (const HdmiMode& c : split) {
            x = shows(c);
            CHECK(x.pixels == 2250 * 1236 && x.periodNs == asked.periodNs());
            CHECK_EQ(same(x), (int)platform::HDMI_DIFFERENT);
        }
        // 読めない
        for (uint32_t bad : {0u, 0xffffffffu}) {
            for (uint32_t platform::HdmiShown::*field : {&platform::HdmiShown::periodNs, &platform::HdmiShown::h1, &platform::HdmiShown::h2,
                                                         &platform::HdmiShown::v1, &platform::HdmiShown::v2}) {
                x = shows(asked), x.*field = bad;
                CHECK_EQ(same(x), (int)platform::HDMI_SAME_UNKNOWN);
            }
        }
        x = shows(asked), x.pixels = 0;
        CHECK_EQ(same(x), (int)platform::HDMI_SAME_UNKNOWN);
    }

    // EDID に範囲がなくてもよいのは native と native-55 だけ。固定のモードは、推奨とまったく同じでも断る
    {
        const auto refusal = [](platform::HdmiNative kind, const HdmiMode& m, const HdmiMode& preferred, const platform::HdmiRange& limits) {
            const char* const why = platform::hdmiEdidRefusal(kind, m, preferred, limits);
            if (why != nullptr) CHECK(strcmp(platform::hdmiShortReason(why), "not used.") != 0);
            return std::string(why != nullptr ? why : "");
        };
        const std::string noRange = "the EDID has no range limits", notThis = "the monitor does not support this timing",
                          negative = "negative sync is not supported";
        HdmiMode wide;
        CHECK(platform::hdmiParseMode("2560x1080", wide));
        HdmiMode wide55 = wide;
        CHECK(platform::hdmiNative55(wide55, any));
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, wide, any) == noRange);
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide55, wide, any) == noRange);
        CHECK(refusal(platform::HDMI_NATIVE_EXACT, wide, wide, any).empty());
        CHECK(refusal(platform::HDMI_NATIVE_55, wide55, wide, any).empty());
        CHECK(refusal(platform::HDMI_NATIVE_EXACT, wide, asked, any) == noRange); // 推奨と違う (読み直したら変わっていた)
        CHECK(refusal(platform::HDMI_NATIVE_55, wide55, asked, any) == noRange);
        platform::HdmiRange limits;
        limits.vMin = 50, limits.vMax = 75, limits.hMin = 30, limits.hMax = 90, limits.clockMHz = 200;
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, wide, limits).empty());
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, asked, limits).empty());
        limits.clockMHz = 150; // 範囲があって外れていれば、そのまま使えるのは native だけ
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, wide, limits) == notThis);
        CHECK(refusal(platform::HDMI_NATIVE_55, wide55, wide, limits) == notThis);
        CHECK(refusal(platform::HDMI_NATIVE_EXACT, wide, wide, limits).empty());
        limits.clockMHz = 200;
        wide.vSyncPositive = wide55.vSyncPositive = false;
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, wide, limits) == negative);
        CHECK(refusal(platform::HDMI_NATIVE_EXACT, wide, wide, limits).empty());
        CHECK(refusal(platform::HDMI_NATIVE_55, wide55, wide, limits).empty());
        wide.vSyncPositive = wide55.vSyncPositive = true;

        // 範囲の一部だけが書いてある。wide55 は縦 55.46Hz、横 61.0kHz、183MHz。固定のモードは、上限が 1 つでも欠けていれば断る (前の版と同じ)。
        // native-55 は、書いてある分だけを守る。native はいつも通る
        const struct { uint32_t vMin, vMax, hMin, hMax, clockMHz; bool fits; } kPartial[] = {
            {60, 75, 30, 90, 0, false}, {50, 75, 30, 90, 0, true}, {50, 55, 30, 90, 0, false}, // クロックだけがない
            {50, 75, 62, 90, 0, false}, {50, 75, 30, 60, 0, false},
            {0, 0, 30, 90, 200, true}, {0, 0, 62, 90, 200, false}, {0, 0, 30, 90, 180, false}, // 縦だけがない
            {50, 75, 0, 0, 200, true}, {60, 75, 0, 0, 200, false}, {50, 75, 0, 0, 180, false}, // 横だけがない
            {50, 0, 30, 0, 200, true}, {60, 0, 30, 0, 200, false}, {50, 0, 62, 0, 200, false}, // 下限だけ
            {0, 0, 0, 0, 200, true}, {0, 0, 0, 0, 180, false},                                 // クロックだけ
            {75, 50, 30, 90, 0, false}, {75, 50, 30, 90, 200, false}, {50, 75, 90, 30, 200, false}, // 上限と下限が逆
        };
        for (const auto& t : kPartial) {
            platform::HdmiRange part;
            part.vMin = t.vMin, part.vMax = t.vMax, part.hMin = t.hMin, part.hMax = t.hMax, part.clockMHz = t.clockMHz;
            CHECK(refusal(platform::HDMI_NATIVE_55, wide55, wide, part) == (t.fits ? "" : notThis));
            CHECK(refusal(platform::HDMI_NATIVE_NO, wide55, wide, part) == (t.clockMHz == 0 ? noRange : notThis));
            CHECK(refusal(platform::HDMI_NATIVE_EXACT, wide, wide, part).empty());
        }
        platform::HdmiRange top; // 下限がないだけなら、固定のモードも使える (前の版と同じ)
        top.vMax = 75, top.hMax = 90, top.clockMHz = 200;
        CHECK(refusal(platform::HDMI_NATIVE_NO, wide, wide, top).empty());
    }

    HdmiMode plain = asked;
    CHECK(platform::hdmiSlowTo55(plain, asked.vTotal()) && plain.clockKHz == 154228 && plain.vBack == asked.vBack);
    // 記録は native と native-55 で別 (片方が映っても、もう片方は確かめからやり直す)
    CHECK_EQ((int)platform::hdmiTrialState(platform::HDMI_RECORD_READ, "ok native 09e58b08\n", "native-55 09e58b08"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)platform::hdmiTrialState(platform::HDMI_RECORD_READ, "trying native-55 09e58b08\n", "native 09e58b08"), (int)platform::HDMI_TRIAL_NEW);
    CHECK_EQ((int)platform::hdmiGuardPlan(platform::HDMI_RECORD_READ, "ok native-55 09e58b08\n", "native").what, (int)platform::HDMI_GUARD_NONE);
    platform::HdmiNote note;
    note.notUsed(0, 0, "No EDID"); // 大きさが分かる前
    CHECK_EQ(strcmp(note.text, "hdmi_mode=\nnative\nNo EDID\nSee log"), 0);
    note.native = "native-55";
    note.notUsed(0, 0, "No EDID");
    CHECK_EQ(strcmp(note.text, "hdmi_mode=\nnative-55\nNo EDID\nSee log"), 0);
    note.notUsed(1920, 1200, "Failed"); // 大きさが分かれば、名前は書かない
    CHECK_EQ(strcmp(note.text, "hdmi_mode=\n1920x1200\nFailed\nSee log"), 0);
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
    testNative();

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
