// baremetal/hdmi_flip.h のテスト: フレームバッファ 2 枚の切り替え、時間切れ、描いている間や、モニターとの通信の途中に表示を変えられたとき
#include "../../baremetal/hdmi_flip.h"
#include "../../baremetal/scdc_watch.h"
#include "test_check.h"

using platform::HdmiFlip;

// 帰線ごとに、頼まれた番号に切り替わる表示のまね。時刻を聞かれるたびに 100us 進む
struct FakeHw {
    static constexpr uint64_t kPeriod = 18000;
    uint64_t now = 0, vblank = kPeriod;
    int asked = 0, showing = 0;
    bool dead = false;    // 頼んでも切り替わらない
    bool taken = false;   // 表示をほかのものに変えられた
    bool unknown = false; // 1 枚に決められない
    bool stopped = false;
    bool seen = false;    // 変えられたのを stillOurs() が見つけた (そのあとは戻らない)
    // stop() の待ちの途中、show() のすぐあと、shown() が答えるときに、表示を変えられる。brief ならすぐに元に戻る
    bool takenInStop = false, takenInShow = false, takenInShown = false, brief = false;
    int shows = 0, stops = 0, afterTaken = 0; // 頼んだ数、変えられたあとに頼んだ数

    void advance(uint64_t us) {
        now += us;
        while (now >= vblank) {
            if (!dead && !taken) showing = asked;
            vblank += kPeriod;
        }
    }
    int shown() {
        if (!takenInShown) return showing;
        takenInShown = false;
        taken = !brief;
        return -1;
    }
    void show(unsigned n) {
        shows++;
        if (taken) afterTaken++;
        if (!stopped) asked = (int)n;
        if (takenInShow) taken = true, showing = 0;
    }
    int stop() { // hdmi_signal::StopFlip() の約束: 答えたあとは、その番号から変わらない
        stops++;
        if (taken) afterTaken++;
        stopped = true;
        if (takenInStop) {
            taken = true;
            stillOurs(); // 待つ間に見つける
            if (brief) taken = false;
            return -1;
        }
        asked = showing;
        return unknown ? -1 : showing;
    }
    bool stillOurs() { // hdmi_signal::StillOurs() の約束: 一度 false を返したら、ずっと false
        if (taken) seen = true;
        return !seen;
    }
    void stopLink() {}
    uint64_t nowUs() {
        advance(100);
        return now;
    }
};

// モニターとの通信のまね。送り受けは、ケーブルが抜けると終わらない
struct FakeBus {
    uint64_t now = 0, doneAt = 0;
    bool busy = false, connected = true;
    int begins = 0;
    void begin() { busy = true, begins++, doneAt = now + 250; }
    void sendAddress(uint8_t) { begin(); }
    void startRead() { begin(); }
    void startWrite(uint8_t, uint8_t) { begin(); }
    bool done() { return connected && now >= doneAt; }
    uint8_t value() { return 0; } // 設定が消えている (書き直す段も通る)
    void rest() { busy = false; }
};
struct LinkHw : FakeHw {
    FakeBus bus;
    platform::ScdcWatch<FakeBus> scdc;
    int linkStops = 0;
    void stopLink() { linkStops++, scdc.stop(bus); }
};

// 主ループのまね。100us ごとに見張りを進め、at us で表示を変えられる。変えられたときに通信の途中だったかを返す
static bool testLinkLost(uint64_t at) {
    LinkHw hw;
    HdmiFlip f; // フレームバッファが 1 枚でも同じ
    bool wasBusy = false;
    int beginsAtLoss = 0, told = 0;
    for (uint64_t us = 0; us < at + 50000; us += 100) {
        hw.bus.now = us;
        if (us == at) {
            hw.taken = true;
            hw.bus.connected = false;
            wasBusy = hw.bus.busy;
            beginsAtLoss = hw.bus.begins;
        }
        const HdmiFlip::Watch w = f.watch(hw);
        if (w == HdmiFlip::WATCH_OK) hw.scdc.poll(hw.bus, us);
        if (w == HdmiFlip::WATCH_LOST) told++;
        if (us >= at) CHECK_EQ(hw.bus.busy, false); // 見つけたその回に終わらせる
    }
    CHECK_EQ(told, 1);
    CHECK_EQ(hw.linkStops, 1);
    CHECK_EQ(hw.bus.begins, beginsAtLoss); // そのあとは通信しない
    return wasBusy;
}

static HdmiFlip ready() {
    HdmiFlip f;
    f.buffer[0] = 0x1000, f.buffer[1] = 0x2000;
    f.on = true;
    return f;
}

int main() {
    { // 周期が合っているとき (wait): どの絵も出し、見せているほうには描かない
        FakeHw hw;
        HdmiFlip f = ready();
        for (int i = 0; i < 100; i++) {
            CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_OTHER);
            CHECK_EQ(f.front != (unsigned)hw.showing, true);
            hw.advance(3000);
            CHECK_EQ(f.front != (unsigned)hw.showing, true);
            CHECK_EQ(f.end(hw), true);
        }
        CHECK_EQ(f.shown, 100u);
        CHECK_EQ(f.replaced, 0u);
        CHECK_EQ(f.timeouts, 0u);
        CHECK_EQ(f.waitMaxUs <= FakeHw::kPeriod, true);
    }
    { // 写す役を取る前に待つとき (waitSwitch()): 役を取ってからは待たず、待った時間は同じように数える
        FakeHw hw, hw2;
        HdmiFlip f = ready(), g = ready();
        for (int i = 0; i < 100; i++) {
            const int shows = hw.shows;
            f.waitSwitch(hw);
            CHECK_EQ(hw.shows, shows);           // 何も頼まない
            CHECK_EQ(hw.showing, (int)f.front);  // 終わっている
            const uint64_t t0 = hw.now;
            CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_OTHER);
            CHECK_EQ(hw.now, t0); // 時計も見ない
            CHECK_EQ(i == 0 || (f.blockedUs > 0 && f.blockedUs <= FakeHw::kPeriod), true);
            hw.advance(3000);
            f.end(hw);
            g.begin(hw2, true);
            hw2.advance(3000);
            g.end(hw2);
            CHECK_EQ(hw.showing, hw2.showing); // 切り替わる時刻は、写し始めてから待つときと変わらない
            CHECK_EQ(hw.now > hw2.now ? hw.now - hw2.now <= 200 : hw2.now - hw.now <= 200, true);
        }
        CHECK_EQ(f.waited, 99u);
        CHECK_EQ(f.waited, g.waited);
        CHECK_EQ(f.waitedBefore, 99u);
        CHECK_EQ(g.waitedBefore, 0u);
        CHECK_EQ(f.timeouts + f.replaced, 0u);
        const uint32_t a = f.waitTotalUs / f.waited, b = g.waitTotalUs / g.waited;
        CHECK_EQ(a > b ? a - b <= 200 : b - a <= 200, true);
    }
    { // 切り替えが壊れた: waitSwitch() は時間切れで戻るだけで、2 枚をやめるのは begin()
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        hw.dead = true;
        const uint64_t t0 = hw.now;
        f.waitSwitch(hw);
        CHECK_EQ(hw.now - t0 <= HdmiFlip::kTimeoutUs + 200, true);
        CHECK_EQ(f.on, true);
        CHECK_EQ(f.timeouts, 0u);
        CHECK_EQ(hw.stops, 0);
        CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(f.timeouts, 1u);
        CHECK_EQ(hw.now - t0 <= HdmiFlip::kTimeoutUs + 400, true); // 期限は waitSwitch() と合わせて 1 つ
        CHECK_EQ(f.waited, 1u); // 待ったのも 1 回
        CHECK_EQ(f.waitedBefore, 1u);
        CHECK_EQ(f.waitTotalUs, f.blockedUs);
        CHECK_EQ(f.waitMaxUs, f.blockedUs);
        CHECK_EQ(f.blockedUs >= HdmiFlip::kTimeoutUs && f.blockedUs <= HdmiFlip::kTimeoutUs + 400, true);
        const uint64_t t1 = hw.now;
        f.waitSwitch(hw); // 1 枚になったら待たない
        CHECK_EQ(hw.now, t1);
    }
    { // 同じ切り替えを waitSwitch() が 2 回待っても、期限は 1 つ
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        hw.dead = true;
        const uint64_t t0 = hw.now;
        f.waitSwitch(hw);
        f.waitSwitch(hw);
        CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(hw.now - t0 <= HdmiFlip::kTimeoutUs + 600, true);
    }
    { // 待っている間にほかのコアが 1 枚か 2 枚進めた: 待った時間は次の切り替えに持ち越さず、次は期限いっぱいまで待つ。
      // 2 枚なら front は元の番号に戻るので、front だけでは見分けられない
        struct Racing : FakeHw {
            HdmiFlip* other = nullptr;
            int steps = 0;
            uint64_t at = 0;
            uint64_t nowUs() {
                const uint64_t t = FakeHw::nowUs();
                if (other != nullptr && t >= at) {
                    HdmiFlip* const f = other;
                    other = nullptr;
                    for (int i = 0; i < steps; i++) {
                        showing = asked; // ほかのコアが見たときには終わっていた
                        f->begin(static_cast<FakeHw&>(*this), true);
                        f->end(static_cast<FakeHw&>(*this));
                    }
                }
                return t;
            }
        };
        for (int steps = 1; steps <= 2; steps++) {
            Racing hw;
            HdmiFlip f = ready();
            f.begin(hw, true);
            f.end(hw);
            hw.dead = true;
            hw.other = &f, hw.steps = steps, hw.at = hw.now + 30000;
            const uint64_t t0 = hw.now;
            f.waitSwitch(hw);
            CHECK_EQ(f.shown, 1u + steps);
            CHECK_EQ(hw.now - t0 <= 30400, true); // すぐやめる
            hw.showing = 1 - (int)f.front; // 新しい切り替えは終わらない
            const uint64_t t1 = hw.now;
            CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
            CHECK_EQ(hw.now - t1 >= HdmiFlip::kTimeoutUs, true);
            CHECK_EQ(f.blockedUs <= HdmiFlip::kTimeoutUs + 200, true);
        }
    }
    { // waitSwitch() で待った時間は、次の begin() が 1 回だけ受け取る。その次の begin() では 0
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        f.waitSwitch(hw);
        f.begin(hw, true); // その時間を受け取る
        CHECK_EQ(f.blockedUs > 0, true);
        f.end(hw);
        hw.advance(FakeHw::kPeriod);
        f.begin(hw, true);
        CHECK_EQ(f.blockedUs, 0u);
    }
    { // 待つ前に表示を変えられていた: 待たない
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        hw.taken = true;
        const uint64_t t0 = hw.now;
        f.waitSwitch(hw);
        CHECK_EQ(hw.now, t0);
        CHECK_EQ(hw.afterTaken, 0);
    }
    { // HDMI のほうが遅いとき: 前の頼みを取り消して、同じ 1 枚に描く。見せているほうには描かない
        FakeHw hw;
        HdmiFlip f = ready();
        for (int i = 0; i < 200; i++) {
            f.begin(hw, false);
            CHECK_EQ(f.front != (unsigned)hw.showing, true);
            hw.advance(2000);
            CHECK_EQ(f.front != (unsigned)hw.showing, true);
            f.end(hw);
            hw.advance(11000);
        }
        CHECK_EQ(f.on, true);
        CHECK_EQ(f.replaced > 20, true);
        CHECK_EQ(f.waited, 0u);
    }
    { // 周期が同じで、帰線がいつも描いている間に来るとき: 取り消し続けて画面が止まらないよう、続いたら 1 回待つ
        FakeHw hw;
        HdmiFlip f = ready();
        hw.advance(FakeHw::kPeriod - 1000);
        int changes = 0, last = hw.showing;
        for (int i = 0; i < 100; i++) {
            const uint64_t t0 = hw.now;
            f.begin(hw, false);
            hw.advance(2000);
            f.end(hw);
            if (hw.now - t0 < FakeHw::kPeriod) hw.advance(FakeHw::kPeriod - (hw.now - t0));
            if (hw.showing != last) changes++;
            last = hw.showing;
        }
        CHECK_EQ(changes > 20, true);
        CHECK_EQ(f.timeouts, 0u);
        CHECK_EQ(f.on, true);
    }
    // 切り替えが壊れた: そのフレームから 1 枚にし、実際に見せているほうに描く
    for (int showing = 0; showing < 2; showing++)
        for (int wait = 0; wait < 2; wait++) {
            FakeHw hw;
            HdmiFlip f = ready();
            f.begin(hw, true);
            f.end(hw);
            if (showing == 0) hw.dead = true; // 1 番に替わらない
            else {
                f.begin(hw, true); // 1 番になったのを待ってから、0 番に替わらなくなる
                hw.dead = true;
                f.end(hw);
            }
            HdmiFlip::Draw d = HdmiFlip::DRAW_OTHER;
            for (int i = 0; i < 10 && f.on; i++) {
                d = f.begin(hw, wait != 0);
                if (f.on) f.end(hw);
                hw.advance(16000);
            }
            CHECK_EQ(f.on, false);
            CHECK_EQ((int)d, (int)HdmiFlip::DRAW_ONE);
            CHECK_EQ(f.front, (unsigned)showing);
            CHECK_EQ(f.timeouts, 1u);
            CHECK_EQ(hw.stops, 1);
            CHECK_EQ(f.stuck, false);
            CHECK_EQ(hw.stillOurs(), true);
            hw.dead = false; // 切り替えがまた動きだしても、描いているほうが映ったまま
            for (int i = 0; i < 5; i++) {
                hw.advance(FakeHw::kPeriod);
                CHECK_EQ(hw.showing, (int)f.front);
            }
        }
    { // やめたあと、どちらを見せているか決まらない: 0 番に描き、使う側に再起動させる
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        hw.dead = true;
        hw.unknown = true;
        CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(f.on, false);
        CHECK_EQ(f.front, 0u);
        CHECK_EQ(f.stuck, true);
        CHECK_EQ(hw.stillOurs(), true);
    }
    { // 描いている間に表示を変えられた: 切り替えを頼まず、次のフレームで 2 枚をやめる。戻ったように見えても、もう頼まない
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        f.begin(hw, true);
        hw.taken = true;
        CHECK_EQ(f.end(hw), false);
        CHECK_EQ(f.shown, 1u);
        CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(f.on, false);
        CHECK_EQ(hw.afterTaken, 0);
        hw.taken = false;
        CHECK_EQ(hw.stillOurs(), false);
    }
    // やめるのを待っている間に表示を変えられた (brief: 待ち終わる前に元に戻る): 再起動はさせず、1 枚に描き続ける。もう何も頼まない
    for (int brief = 0; brief < 2; brief++) {
        FakeHw hw;
        hw.brief = brief != 0;
        HdmiFlip f = ready();
        f.begin(hw, true);
        f.end(hw);
        hw.dead = hw.takenInStop = true;
        CHECK_EQ((int)f.begin(hw, true), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(f.on, false);
        CHECK_EQ(f.front, 0u);
        CHECK_EQ(f.stuck, false);
        const int shows = hw.shows;
        for (int i = 0; i < 10; i++) {
            hw.taken = i % 2 == 0; // 戻ったように見えても同じ
            CHECK_EQ(f.end(hw), false);
            CHECK_EQ((int)f.watch(hw), (int)(i == 0 ? HdmiFlip::WATCH_LOST : HdmiFlip::WATCH_GONE));
        }
        CHECK_EQ(hw.shows, shows);
        CHECK_EQ(hw.stops, 1);
        CHECK_EQ(f.stuck, false);
        CHECK_EQ(f.front, 0u);
    }
    // 描き始めに見たすぐあとで表示を変えられた (取り消す前): 何も頼まずに、2 枚をやめる
    // brief: 見つける前に元に戻ったら、取り消さずに切り替わるのを待ち、そのまま続ける
    for (int brief = 0; brief < 2; brief++) {
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, false);
        f.end(hw); // 1 番を頼み、まだ 0 番を見せている
        const int shows = hw.shows;
        hw.takenInShown = true;
        hw.brief = brief != 0;
        CHECK_EQ((int)f.begin(hw, false), (int)(brief != 0 ? HdmiFlip::DRAW_OTHER : HdmiFlip::DRAW_ONE));
        CHECK_EQ(hw.shows, shows);
        CHECK_EQ(hw.stops, 0);
        CHECK_EQ(f.on, brief != 0);
        CHECK_EQ(f.stuck, false);
        CHECK_EQ(f.waited, (uint32_t)brief);
    }
    { // 前の頼みを取り消したすぐあとに表示を変えられた: 頼み直さずに、2 枚をやめる
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, false);
        f.end(hw);
        f.begin(hw, true);
        f.end(hw); // 0 番を頼み、まだ 1 番を見せている
        const int shows = hw.shows;
        hw.takenInShow = true;
        CHECK_EQ((int)f.begin(hw, false), (int)HdmiFlip::DRAW_ONE);
        CHECK_EQ(hw.shows, shows + 1);
        CHECK_EQ(hw.afterTaken, 0);
        CHECK_EQ(f.on, false);
        CHECK_EQ(f.stuck, false);
    }
    { // コア 0 が先に見つけたとき: 描いているコアは、表示が戻ったように見えても頼まない
        FakeHw hw;
        HdmiFlip f = ready();
        f.begin(hw, true);
        hw.taken = true;
        CHECK_EQ(hw.stillOurs(), false);
        hw.taken = false;
        CHECK_EQ(f.end(hw), false);
        CHECK_EQ(hw.shows, 0);
    }
    { // 1 枚のときも、表示を変えられたことは分かる
        FakeHw hw;
        HdmiFlip f;
        CHECK_EQ((int)f.watch(hw), (int)HdmiFlip::WATCH_OK);
        hw.taken = true;
        CHECK_EQ((int)f.watch(hw), (int)HdmiFlip::WATCH_LOST);
        hw.taken = false;
        CHECK_EQ((int)f.watch(hw), (int)HdmiFlip::WATCH_GONE);
    }
    int busy = 0, idle = 0;
    for (uint64_t at = 100; at < 4000; at += 100) (testLinkLost(at) ? busy : idle)++;
    CHECK_EQ(busy > 0 && idle > 0, true);
    return finish();
}
