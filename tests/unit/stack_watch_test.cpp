// platform/stack_watch.h の試験。実行: ctest -R stack_watch_test
#include "platform/stack_watch.h"

#include <cstdio>
#include <cstring>

using platform::StackWatch;

static int failures = 0;
#define CHECK(c) ((c) ? (void)0 : (void)(printf("%s:%d: %s\n", __FILE__, __LINE__, #c), failures++))

alignas(64) static uint8_t mem[256 * 1024 + 64];

int main() {
    const size_t size = 256 * 1024;
    const uintptr_t bottom = (uintptr_t)mem + 64; // その下 (ほかのコアのスタック) は触らない
    StackWatch w;
    CHECK(!w.low());
    CHECK(w.used() == 0);

    // 範囲がスタックの外なら、書かず、見張りも始めない
    w.fill(bottom, bottom - 8, size);
    w.fill(bottom, bottom + size + 8, size);
    CHECK(w.used() == 0);
    CHECK(!w.low());
    CHECK(mem[63] == 0 && mem[64] == 0 && mem[64 + size - 1] == 0);
    // 境目: 空 (end == bottom) と、ちょうど全体
    StackWatch empty, full;
    empty.fill(bottom, bottom, size);
    CHECK(mem[64] == 0);
    CHECK(empty.used() == size);
    full.fill(bottom, bottom + size, size);
    CHECK(full.used() == 0);
    CHECK(mem[63] == 0);
    CHECK(!full.low());
    memset(mem, 0, sizeof mem);

    w.fill(bottom, bottom + size - 1024, size); // 上の 1024 バイトはもう使っている
    CHECK(mem[63] == 0);
    CHECK(mem[64 + size - 1024] == 0);
    CHECK(w.used() == 1024);
    CHECK(!w.low());

    memset(mem + 64 + size - 40000, 1, 40000);
    CHECK(w.used() >= 40000 && w.used() < 40000 + StackWatch::kStep);
    CHECK(!w.low());

    // 残りがちょうど 16KB ならまだ知らせず、1 つ下まで使うと知らせる
    memset(mem + 64 + StackWatch::kReserve, 1, 64);
    CHECK(!w.low());
    CHECK(w.used() == size - StackWatch::kReserve);
    memset(mem + 64 + StackWatch::kReserve - 64, 1, 64);
    CHECK(w.low());
    // いちばん下まで使った
    memset(mem + 64, 1, 8);
    CHECK(w.low());
    CHECK(w.used() == size);
    if (!failures) printf("ok\n");
    return failures != 0;
}
