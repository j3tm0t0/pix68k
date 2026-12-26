// AudioRing::trim() (USB の音の出力が止まって、もとの出力に戻すとき。#650) のテスト
#include "test_check.h"
#include "x68k/sound.h"

#include <memory>

int main() {
    auto ring = std::make_unique<x68k::AudioRing>();
    int16_t out[2 * 512];
    int16_t next = 0;
    const auto push = [&](int n) {
        for (int i = 0; i < n; i++, next = (int16_t)(next + 1)) CHECK_EQ(ring->push(next, next), true);
    };
    constexpr unsigned KEEP = 1920; // 20ms の 2 倍
    ring->setPrebuffer(KEEP);
    CHECK_EQ(ring->trim(KEEP), 0);
    push(KEEP);
    ring->readAudio(out, 336);
    CHECK_EQ(out[0], 0);
    // 読む側が 100ms 止まった
    push(336 + 4800);
    const unsigned written = ring->written();
    CHECK_EQ(ring->fill(), KEEP + 4800);
    CHECK_EQ(ring->trim(KEEP), 4800);
    CHECK_EQ(ring->fill(), KEEP);
    CHECK_EQ(ring->written(), written);
    CHECK_EQ(ring->trim(KEEP), 0); // 余りがなければ捨てない
    CHECK_EQ(ring->playing(), true);
    // 新しいほうが残り、続けて読める。足りなくなったとは数えない
    ring->readAudio(out, 512);
    CHECK_EQ(out[0], 336 + 4800);
    CHECK_EQ(out[2 * 511], 336 + 4800 + 511);
    for (int i = 0; i < 200; i++) {
        push(512);
        ring->readAudio(out, 512);
    }
    CHECK_EQ(ring->underruns(), 0);
    CHECK_EQ(ring->takeMissing(), 0);
    CHECK_EQ(ring->fill(), KEEP - 512);
    // 満杯で書けなくなったあと
    while (ring->push(1, 1)) {}
    ring->trim(KEEP);
    CHECK_EQ(ring->fill(), KEEP);
    return finish();
}
