// src/platform/counter_ticks.h のテスト (#571): カウンタの us への換算が、Circle の元の式 (count * 10^6 / hz) があふれる
// 約 95 時間 (54MHz) を過ぎても、128 ビットで計算した値と同じで、単調に増えること
#include "platform/counter_ticks.h"
#include "test_check.h"

namespace {

constexpr uint64_t kHz[] = {19200000, 54000000, 62500000, 1000000, 1000000000}; // Pi 3、Pi 4 / Pi 5、QEMU、1MHz、1GHz
constexpr uint64_t kWrap = 18446744073710ull; // count * 10^6 が 2^64 以上になる最小の count (hz によらない)

uint64_t reference(uint64_t count, uint64_t hz) { return (uint64_t)((unsigned __int128)count * 1000000 / hz); }
uint64_t oldCircle(uint64_t count, uint64_t hz) { return count * 1000000 / hz; }

void checkAt(uint64_t count, uint64_t hz) { CHECK_EQ(platform::counterToTicks(count, hz, 1000000), reference(count, hz)); }

void testReference() {
    printf("reference\n");
    for (uint64_t hz : kHz) {
        // 起動直後、1 時間、94.9 時間 (あふれる手前)、95 時間、300 時間、1000 時間
        const uint64_t secs[] = {0, 1, 3600, 341000, 342000, 300ull * 3600, 1000ull * 3600};
        for (uint64_t sec : secs) {
            checkAt(sec * hz, hz);
            checkAt(sec * hz + hz - 1, hz);
        }
        for (uint64_t d = 0; d < 3; d++) {
            checkAt(kWrap - 1 - d, hz);
            checkAt(kWrap + d, hz);
        }
        checkAt(1ull << 62, hz);
        checkAt((1ull << 63) - 1, hz);
        checkAt(1ull << 63, hz);
        checkAt(UINT64_MAX - 1, hz);
        checkAt(UINT64_MAX, hz);
    }
}

// あふれる前は Circle の元の式と同じ値 (起動から 94 時間までの動きは変わらない)
void testSameAsOld() {
    printf("same as old\n");
    for (uint64_t hz : kHz) {
        const uint64_t counts[] = {0, 1, hz - 1, hz, 12345678901ull, kWrap / 2, kWrap - 1};
        for (uint64_t c : counts) {
            CHECK_EQ(platform::counterToTicks(c, hz, 1000000), oldCircle(c, hz));
        }
    }
    // 元の式は kWrap で約 0 に戻る (このテストが確かめている桁あふれ)
    CHECK_EQ(oldCircle(kWrap, 54000000) < oldCircle(kWrap - 1, 54000000), true);
}

// 単調に増え、1 カウントで 1us より大きく飛ばない (hz が 1MHz 以上のとき)。下の 32 ビット (GetClockTicks() が返す値) も
// 128 ビットの計算の下の 32 ビットと同じ (元の式があふれる所と、2^32 us ごとの折り返しをまたぐ)
void testMonotonic() {
    printf("monotonic\n");
    for (uint64_t hz : kHz) {
        const uint64_t starts[] = {kWrap - 2 * hz, (1ull << 63) - hz, UINT64_MAX - 3 * hz};
        for (uint64_t start : starts) {
            uint64_t prev = platform::counterToTicks(start, hz, 1000000);
            const uint64_t step = hz / 997 + 1;
            for (uint64_t c = start + step; c - start < 2 * hz; c += step) {
                const uint64_t t = platform::counterToTicks(c, hz, 1000000);
                CHECK_EQ(t >= prev, true);
                CHECK_EQ(t - prev <= step * 1000000 / hz + 1, true);
                CHECK_EQ((uint32_t)t, (uint32_t)reference(c, hz)); // GetClockTicks() の値
                prev = t;
            }
        }
        // 2^32 us (約 71.6 分) の折り返しの前後: GetClockTicks() の値が 0xFFFFFFFF から 0 に進む
        const uint64_t c32 = (1ull << 32) * hz / 1000000 + 1; // 2^32 us をはじめて超えるあたりのカウント
        for (uint64_t c = c32 - 2 * hz / 1000000 - 2; c <= c32 + 2 * hz / 1000000 + 2; c++)
            CHECK_EQ((uint32_t)platform::counterToTicks(c, hz, 1000000), (uint32_t)reference(c, hz));
        CHECK_EQ((uint32_t)platform::counterToTicks(c32 - 2 * hz / 1000000 - 2, hz, 1000000) > 0xFFFFFFF0u, true);
        CHECK_EQ((uint32_t)platform::counterToTicks(c32 + 2 * hz / 1000000 + 2, hz, 1000000) < 0x10u, true);
        // 1 カウントずつ (元の式があふれる所の前後)
        uint64_t prev = platform::counterToTicks(kWrap - 1000, hz, 1000000);
        for (uint64_t c = kWrap - 999; c <= kWrap + 1000; c++) {
            const uint64_t t = platform::counterToTicks(c, hz, 1000000);
            CHECK_EQ(t >= prev && t - prev <= 1, true);
            prev = t;
        }
    }
}

// 試験用のビルドの値: 足したあとのカウンタは、wrapSeconds 秒たつと kWrap になる
void testWrapTestOffset() {
    printf("wrap test offset\n");
    for (uint64_t hz : kHz) {
        const uint64_t off = platform::tickWrapTestOffset(hz, 180);
        CHECK_EQ(off + 180 * hz, kWrap);
        CHECK_EQ(oldCircle(off + 180 * hz - 1, hz) > oldCircle(off + 180 * hz, hz), true);
        checkAt(off + 180 * hz, hz);
    }
}

} // namespace

int main() {
    testReference();
    testSameAsOld();
    testMonotonic();
    testWrapTestOffset();
    return finish();
}
