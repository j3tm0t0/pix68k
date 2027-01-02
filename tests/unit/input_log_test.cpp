// 割り込みの中で覚えて、主ループで書くログ (platform/input_log.h。#797)
#include "platform/input_log.h"
#include "test_check.h"

using namespace platform;

int main() {
    InputLog log;
    InputLogEntry e, got;
    CHECK_EQ(log.pop(got), false);
    for (unsigned round = 0; round < 5; round++) {
        for (unsigned i = 0; i < 20; i++) {
            e.buttons = round * 100 + i;
            log.push(e);
        }
        for (unsigned i = 0; i < 20; i++) {
            CHECK_EQ(log.pop(got), true);
            CHECK_EQ(got.buttons, round * 100 + i);
        }
        CHECK_EQ(log.pop(got), false);
    }
    CHECK_EQ(log.dropped(), 0u);
    // あふれたら新しいほうを捨てて数える
    for (unsigned i = 0; i < InputLog::SIZE + 3; i++) {
        e.buttons = i;
        log.push(e);
    }
    CHECK_EQ(log.dropped(), 3u);
    for (unsigned i = 0; i < InputLog::SIZE; i++) {
        CHECK_EQ(log.pop(got), true);
        CHECK_EQ(got.buttons, i);
    }
    CHECK_EQ(log.pop(got), false);

    MouseLog m;
    MouseLog::Line l;
    CHECK_EQ(m.take(l, 5, 1000), false);
    m.push(0, 10, 5, 0); // 最初の 1 行はすぐ、そのままの値で (tools/qemu_smoke.sh が読む)
    CHECK_EQ(m.take(l, 5, 1000), true);
    CHECK_EQ(l.dx == 10 && l.dy == 5 && l.buttons == 0, true);
    m.push(1, 3, -2, 1);
    m.push(0, 4, -2, 0);
    CHECK_EQ(m.take(l, 1004, 1000), false);
    CHECK_EQ(m.pending(), true);
    CHECK_EQ(m.take(l, 1005, 1000), true);
    CHECK_EQ(l.dx == 7 && l.dy == -4 && l.wheel == 1 && l.buttons == 0, true);
    CHECK_EQ(m.take(l, 9000, 1000), false);
    return finish();
}
