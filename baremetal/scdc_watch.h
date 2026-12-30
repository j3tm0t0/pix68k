// 340MHz を超える信号 (HDMI 2.0) を出している間、モニターのスクランブルの設定 (SCDC の 0x20) が消えていないかを見張り、消えていたら
// 書き直す手順。モニターの電源の入れ直し、入力の切り替え、ケーブルの抜き差しで消えることに備える。
// ハードウェアには触らない (Bus を通す。ホストで試験する)。使う側は hdmi_signal.cpp。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
//
// 根拠は、試験に使った Pi 5 での観測 (2026-12-28): 0x20 が 0 になると、モニターの状態 (0x40) が 0f から 01 に落ち、信号を止めずに 3 を
// 書き直すと 0f に戻った。電源、入力、ケーブルのどれで消えるかは、まだ確かめていない
#pragma once

#include <stdint.h>

namespace platform {

// Bus に要るもの (どれも待たずに戻る):
//   void sendAddress(uint8_t at)         SCDC の at 番地を送り始める (続けて読む)
//   void startRead()                     1 バイトを読み始める
//   void startWrite(uint8_t at, uint8_t) 1 バイトを書き始める
//   bool done()                          いまの送り受けが終わったか
//   uint8_t value()                      読んだ値
//   void rest()                          休みに戻す
template <typename Bus> class ScdcWatch {
public:
    enum Event {
        NONE = 0,
        LOST,     // 消えているのを見つけた (これから書き直す)
        RESTORED, // 書き直した値を読み直せた
    };
    static constexpr uint8_t kConfig = 0x20, kWanted = 3; // bit 0 スクランブル、bit 1 クロックが 1/40
    // 間隔は自分で決めた
    static constexpr uint32_t kEveryUs = 1000000; // 見る間隔。書き直しても直らないときに、次に書く間隔も同じ
    static constexpr uint32_t kGapUs = 500;       // 送り受けの間を空ける (hdmi_signal.cpp の ddcRest() と同じ)
    static constexpr uint32_t kTimeoutUs = 10000; // 1 回の送り受けの限度。モニターがなければ終わらないことがある

    // 主ループから呼ぶ。1 回に進むのは 1 段だけで、待たない。nowUs は増え続ける時刻
    Event poll(Bus& bus, uint64_t nowUs) {
        switch (m_Step) {
        case IDLE:
            if (nowUs < m_At) return NONE;
            bus.sendAddress(kConfig);
            next(ADDRESS, nowUs + kTimeoutUs);
            return NONE;
        case ADDRESS:
            if (!finished(bus, nowUs)) return NONE;
            bus.startRead();
            next(READ, nowUs + kTimeoutUs);
            return NONE;
        case READ: {
            if (!finished(bus, nowUs)) return NONE;
            const uint8_t v = bus.value();
            bus.rest();
            const bool was = m_Lost;
            m_Lost = v != kWanted;
            if (!m_Lost) {
                next(IDLE, nowUs + kEveryUs);
                return was ? RESTORED : NONE;
            }
            next(GAP, nowUs + (was ? kEveryUs : kGapUs));
            return was ? NONE : LOST;
        }
        case GAP:
            if (nowUs < m_At) return NONE;
            bus.startWrite(kConfig, kWanted);
            next(WRITE, nowUs + kTimeoutUs);
            return NONE;
        case WRITE:
            if (!finished(bus, nowUs)) return NONE;
            bus.rest();
            next(IDLE, nowUs + kGapUs); // すぐ読み直して確かめる
            return NONE;
        }
        return NONE;
    }
    // 途中でやめる (ほかの送り受けを始める前に呼ぶ)
    void stop(Bus& bus) {
        if (m_Step == ADDRESS || m_Step == READ || m_Step == WRITE) bus.rest();
        *this = ScdcWatch();
    }

private:
    enum Step { IDLE, ADDRESS, READ, GAP, WRITE };
    void next(Step step, uint64_t at) { m_Step = step, m_At = at; }
    // 終わったら true。限度を過ぎたら休みに戻し、1 秒後に読むところからやり直す
    bool finished(Bus& bus, uint64_t nowUs) {
        if (bus.done()) return true;
        if (nowUs >= m_At) {
            bus.rest();
            next(IDLE, nowUs + kEveryUs);
        }
        return false;
    }
    Step m_Step = IDLE;
    uint64_t m_At = 0; // 次に進む時刻か、送り受けの限度の時刻
    bool m_Lost = false;
};

} // namespace platform
