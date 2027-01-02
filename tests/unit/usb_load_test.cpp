// CM5 の USB 2.0 の口の割り込みの重さの見張り (platform/usb_load.h。#797)
#include "platform/usb_load.h"
#include "test_check.h"

using platform::UsbLoad;

namespace {

int run(UsbLoad& u, int seconds, unsigned percent, unsigned rate, bool blocking = false) {
    int changes = 0;
    for (int i = 0; i < seconds; i++) changes += u.update(percent, rate, blocking) != UsbLoad::NONE;
    return changes;
}

} // namespace

int main() {
    {
        UsbLoad u; // ふだん (実測で 1〜2%、毎秒 1000 回ほど) は何もしない
        CHECK_EQ(run(u, 1000, 2, 1000), 0);
        // 1 秒だけ重いのは見逃す
        CHECK_EQ(u.update(60, 9000, false), UsbLoad::NONE);
        CHECK_EQ(run(u, 5, 2, 1000), 0);
        // 続けば広げ、軽くなって 10 秒で戻す
        CHECK_EQ(run(u, 2, 20, 1000), 1);
        CHECK_EQ(u.level(), 1u);
        CHECK_EQ(run(u, 9, 2, 1000), 0);
        CHECK_EQ(run(u, 1, 2, 1000), 1);
        CHECK_EQ(u.level(), 0u);
    }
    {
        UsbLoad u; // 50% 以上なら、すぐいちばん広く。それでも重ければ止める
        CHECK_EQ(run(u, 2, 60, 1000), 1);
        CHECK_EQ(u.level(), 2u);
        CHECK_EQ(u.update(60, 1000, false), UsbLoad::NONE);
        CHECK_EQ(u.update(60, 1000, false), UsbLoad::STOP);
    }
    {
        UsbLoad u; // 回数だけが多いとき。終わるのを待つ転送がある間は、回数を見ない
        CHECK_EQ(run(u, 100, 10, 9000, true), 0);
        CHECK_EQ(run(u, 100, 40, 9000, true), 0);
        CHECK_EQ(run(u, 2, 5, 9000), 1);
        CHECK_EQ(u.level(), 1u);
    }
    {
        // 間隔 1ms の機器をつないだまま: 広げると軽く、戻すと重い。行き来はだんだん減り、止まりはしない
        UsbLoad u;
        int ups = 0, early = 0, late = 0;
        for (int s = 0; s < 7200; s++) {
            const unsigned before = u.level();
            const UsbLoad::Action a = u.update(5, before == 0 ? 8000 : 2000, false);
            CHECK_EQ(a == UsbLoad::STOP, false);
            if (a == UsbLoad::CHANGED && u.level() > before) {
                ups++;
                if (s < 3600) early++;
                else late++;
            }
        }
        CHECK_EQ(ups <= 20, true);
        CHECK_EQ(late <= 6, true);
        CHECK_EQ(early > 0, true);
        // 抜けば、いちばん長くても 640 秒で戻り、そのままになる
        int s = 0;
        while (u.level() != 0 && s < 2000) u.update(2, 1000, false), s++;
        CHECK_EQ(s <= (int)UsbLoad::MAX_WAIT, true);
        CHECK_EQ(run(u, 2000, 2, 1000), 0);
        // 十分たてば、待つ時間も元に戻る
        CHECK_EQ(run(u, 2, 20, 1000), 1);
        CHECK_EQ(run(u, 10, 2, 1000), 1);
    }
    return finish();
}
