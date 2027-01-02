// 何台かの USB キーボードのレポートを合わせて、1 台分の押しているキーにする (ベアメタル版)。
//
// キーボードごとに、最後のレポート (KeyRemap で書き換えたあと) の修飾キーと押しているキーを持ち、
// すべてのキーボードの OR を返す。同じキーを 2 台で押したときは、片方を離しても押したまま。
// 合わせたあとは 6 キーに収まらないことがあるので、押しているキーは usage ごとの 1 ビット (32 バイト) で返す
// (KeyTracker::reportBits()、MenuKeyFilter::filterBits() に渡す)。
// ErrorRollOver など (usage 1..3) を含むレポートは、そのキーボードの押しているキーが分からないので無視し、
// そのキーボードの前の状態を残す (KeyTracker::report() と同じ扱い)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

namespace platform {

template <int N>
class KeyMerger {
public:
    KeyMerger() {
        for (int s = 0; s < N; s++) clear(s);
    }
    // キーボード slot のレポート (キーは n 個。普通は 6。KeyRemap::applyAll() のあとは 6 を超えることがある)。
    // ErrorRollOver などを含むレポートなら何もせず false
    bool set(int slot, uint8_t mods, const uint8_t* keys, int n = 6) {
        if (slot < 0 || slot >= N) return false;
        for (int i = 0; i < n; i++)
            if (keys[i] >= 1 && keys[i] <= 3) return false;
        Slot& s = slots_[slot];
        s.mods = mods;
        memset(s.down, 0, sizeof s.down);
        for (int i = 0; i < n; i++) {
            const uint8_t u = keys[i];
            if (u == 0) continue;
            // 修飾キーの usage がキーの欄に来たら、修飾キーのビットにする
            if (u >= 0xe0 && u <= 0xe7) s.mods |= (uint8_t)(1u << (u - 0xe0));
            else s.down[u >> 3] |= (uint8_t)(1u << (u & 7));
        }
        return true;
    }
    // キーボード slot を外した (押していたキーを離したことにする)
    void clear(int slot) {
        if (slot < 0 || slot >= N) return;
        slots_[slot].mods = 0;
        memset(slots_[slot].down, 0, sizeof slots_[slot].down);
    }
    static constexpr int SLOTS = N;
    // キーボード slot がキー u を押しているか
    bool holds(int slot, uint8_t u) const {
        return slot >= 0 && slot < N && ((slots_[slot].down[u >> 3] >> (u & 7)) & 1) != 0;
    }
    // キーボード slot で押しているキー (修飾キーも) があるか
    bool any(int slot) const {
        if (slot < 0 || slot >= N) return false;
        uint8_t v = slots_[slot].mods;
        for (uint8_t b : slots_[slot].down) v |= b;
        return v != 0;
    }
    // すべてのキーボードを合わせた修飾キーと、押しているキー (修飾キーを除く usage ごとの 1 ビット)
    void merged(uint8_t& mods, uint8_t down[32]) const {
        mods = 0;
        memset(down, 0, 32);
        for (int s = 0; s < N; s++) {
            mods |= slots_[s].mods;
            for (int b = 0; b < 32; b++) down[b] |= slots_[s].down[b];
        }
    }

private:
    struct Slot {
        uint8_t mods;
        uint8_t down[32];
    };
    Slot slots_[N];
};

} // namespace platform
