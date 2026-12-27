// src/platform/buffer_spread.h のテスト: 余りの計算と、バッファをずらす量
#include "platform/buffer_spread.h"
#include "test_check.h"

using namespace platform;

namespace {

size_t nearest(uintptr_t p, const uintptr_t* others, int n, size_t period = BUFFER_SPREAD) {
    size_t gap = BUFFER_SPREAD;
    for (int i = 0; i < n; i++) {
        const size_t g = bufferGap(bufferOffset(p, others[i]), period);
        if (g < gap) gap = g;
    }
    return gap;
}

void testOffset() {
    CHECK_EQ(bufferOffset(0x3c144c0, 0x1ba4540), 0x7f80u); // #697 のあとの Pi 3B+
    CHECK_EQ(bufferOffset(0x3c144c0, 0x1b98540), 0x3f80u); // その前
    CHECK_EQ(bufferOffset(0x1ba4540, 0x3c144c0), 0x80u);   // 後ろにあるほうを引いても、余りは 0-0x7fff
    CHECK_EQ(bufferGap(0), 0u);
    CHECK_EQ(bufferGap(0x7f80), 0x80u);
    CHECK_EQ(bufferGap(0x80), 0x80u);
    CHECK_EQ(bufferGap(0x4000), 0x4000u);
    CHECK_EQ(bufferGap(0x4000, BUFFER_SPREAD_FINE), 0u);
    CHECK_EQ(bufferGap(0x3800, BUFFER_SPREAD_FINE), 0x800u);
    CHECK_EQ(bufferGap(0x3c40, BUFFER_SPREAD_FINE), 0x3c0u);
}

// 1 つだけなら、どこに確保されても余りは 0x3800
void testOne() {
    for (uintptr_t block = 0x1000000; block < 0x1010000; block += 0x7c0) {
        const uintptr_t other = 0x2345640;
        const size_t shift = spreadShift(block, &other, 1);
        CHECK_EQ(shift < BUFFER_SPREAD, true);
        CHECK_EQ(shift % 64, 0u);
        CHECK_EQ(bufferOffset(block + shift, other), 0x3800u);
    }
}

// 続けて確保した 3 枚のフレーム (0x40 ずつずれる)。どこに確保されても同じ余りになり、4KB の倍数からも離れる
void testFrames() {
    const uintptr_t row[3] = {0x1ba4540, 0x1fa4580, 0x23a45c0};
    for (uintptr_t block = 0x3000000; block < 0x3010000; block += 0x7c0) {
        const uintptr_t p = block + spreadShift(block, row, 3);
        CHECK_EQ(bufferOffset(p, row[0]), 0x3840u);
        CHECK_EQ(bufferOffset(p, row[1]), 0x3800u);
        CHECK_EQ(bufferOffset(p, row[2]), 0x37c0u);
    }
}

// ばらばらの 3 枚。32KB の倍数から 8KB 離せる位置があるなら、必ずそうする。ないときも、できるだけ離す
void testAnywhere() {
    for (uintptr_t a = 0; a < BUFFER_SPREAD; a += 0x940)
        for (uintptr_t b = 0; b < BUFFER_SPREAD; b += 0x940) {
            const uintptr_t any[3] = {0x1000000, 0x1400000 + a, 0x1800000 + b};
            size_t most = 0;
            for (size_t shift = 0; shift < BUFFER_SPREAD; shift += 64) {
                const size_t g = nearest(0x3000000 + shift, any, 3);
                if (g > most) most = g;
            }
            const size_t got = nearest(0x3000000 + spreadShift(0x3000000, any, 3), any, 3);
            CHECK_EQ(got >= 0x1500u, true); // 周期の 1/6 (約 5.3KB) 近く
            if (most > BUFFER_SPREAD_MIN)
                CHECK_EQ(got >= BUFFER_SPREAD_MIN, true);
            else if (most < BUFFER_SPREAD_MIN)
                CHECK_EQ(got, most);
        }
}

void testNone() { CHECK_EQ(spreadShift(0x1234540, nullptr, 0), 0u); }

} // namespace

int main() {
    testOffset();
    testOne();
    testFrames();
    testAnywhere();
    testNone();
    return finish();
}
