// USB の割り込みの中で、ログに出すことを覚えておき、主ループで書く (#797)。UART への 1 行は 5ms ほどかかるので、割り込みの中で
// 書くと、USB のほかの処理 (CM5 の USB 2.0 の口のキーボードの読み取りなど) が遅れる。
// push() は割り込みか割り込みを止めた所、pop() は主ループから、同じコアで呼ぶ。あふれた分は捨てて、数だけ数える
#pragma once

#include <stdint.h>

namespace platform {

struct InputLogEntry {
    enum Kind : uint8_t { KEY, PAD, PAD_DROPPED };
    static constexpr int NO_HAT = -100; // ハットを書かない
    Kind kind = KEY;
    uint8_t slot = 0;
    uint8_t mods = 0, keys[6] = {}; // KEY
    unsigned buttons = 0, count = 0; // PAD、PAD_DROPPED
    int hat = 0;
};

class InputLog {
public:
    static constexpr unsigned SIZE = 32;
    void push(const InputLogEntry& e) {
        const unsigned w = w_;
        if (w - r_ >= SIZE) {
            dropped_ = dropped_ + 1;
            return;
        }
        entry_[w % SIZE] = e;
        __atomic_store_n(&w_, w + 1, __ATOMIC_RELEASE);
    }
    bool pop(InputLogEntry& e) {
        const unsigned r = r_;
        if (__atomic_load_n(&w_, __ATOMIC_ACQUIRE) == r) return false;
        e = entry_[r % SIZE];
        __atomic_store_n(&r_, r + 1, __ATOMIC_RELEASE);
        return true;
    }
    unsigned dropped() const { return dropped_; }

private:
    InputLogEntry entry_[SIZE];
    unsigned w_ = 0, r_ = 0;
    volatile unsigned dropped_ = 0;
};

// X68000 を動かしていないときのマウスの動き。レポートごとには書かず、書くまでの動きを足して、1 秒に 1 行までにする
// (最初の 1 行はすぐ)。push() と take() は、割り込みか割り込みを止めた所で呼ぶ
class MouseLog {
public:
    struct Line {
        unsigned buttons = 0;
        int dx = 0, dy = 0, wheel = 0;
    };
    void push(unsigned buttons, int dx, int dy, int wheel) {
        line_.buttons = buttons;
        line_.dx += dx;
        line_.dy += dy;
        line_.wheel += wheel;
        pending_ = true;
    }
    bool pending() const { return pending_; }
    bool take(Line& out, uint64_t ticks, uint64_t second) {
        if (!pending_ || (written_ && ticks - last_ < second)) return false;
        out = line_;
        line_ = Line();
        pending_ = false;
        written_ = true;
        last_ = ticks;
        return true;
    }

private:
    Line line_;
    volatile bool pending_ = false;
    bool written_ = false;
    uint64_t last_ = 0;
};

} // namespace platform
