// キーボードの音量のホットキー (音量を上げる、下げる、消音) を読む (#805)。変えるのは音の出力先の音量
// (platform/output_volume.h) で、ミキサーの Master (vol_master) ではない。
//
// キーの届き方は 2 通りあり、どちらも受ける:
//   - Consumer Control (usage page 0x0C の Volume Increment 0xE9、Volume Decrement 0xEA、Mute 0xE2。HID Usage Tables の 15 章)。
//     どのインタフェースのどのレポートのどこに来るかは、レポート記述子から求める (HidVolumeMap)
//   - キーボードのキー (usage page 0x07 の Mute 0x7F、Volume Up 0x80、Volume Down 0x81)。これを X68000 のキーに割り当てている
//     ZUIKI X68000 Z のキーボード (platform/key_remap.h の kZuikiMap) では使わない (呼ぶ側が決める)
// USB の割り込みは VolumeKeyState に押している、いないを書くだけ。主ループが VolumeKeyRepeat で押した回数と繰り返しに直し、
// OutputVolume::apply() で音量にする。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

#include "platform/hid_input.h"

namespace platform {

enum VolumeKey { VOLUME_KEY_UP = 0, VOLUME_KEY_DOWN = 1, VOLUME_KEY_MUTE = 2, VOLUME_KEYS = 3 };

// usage のキーのビット (1 << VolumeKey)。音量のキーでなければ 0
inline uint8_t volumeKeyBit(uint32_t usage) {
    switch (usage) {
    case hidUsage(HID_PAGE_CONSUMER, 0xe9):
    case hidUsage(HID_PAGE_KEYBOARD, 0x80): return 1 << VOLUME_KEY_UP;
    case hidUsage(HID_PAGE_CONSUMER, 0xea):
    case hidUsage(HID_PAGE_KEYBOARD, 0x81): return 1 << VOLUME_KEY_DOWN;
    case hidUsage(HID_PAGE_CONSUMER, 0xe2):
    case hidUsage(HID_PAGE_KEYBOARD, 0x7f): return 1 << VOLUME_KEY_MUTE;
    default: return 0;
    }
}

// ブートプロトコルのキー 6 つのうち、押している音量のキー。ErrorRollOver など (1〜3) を含むなら false (前の状態のまま)
inline bool keyboardVolumeKeys(const uint8_t keys[6], uint8_t& down) {
    uint8_t d = 0;
    for (int i = 0; i < 6; i++) {
        if (keys[i] >= 1 && keys[i] <= 3) return false;
        d |= volumeKeyBit(hidUsage(HID_PAGE_KEYBOARD, keys[i]));
    }
    down = d;
    return true;
}

// Consumer Control の音量のキーが、どのレポートのどこにあるか。Input の項目を 6 つまで覚える (あふれた分は使わない)
class HidVolumeMap {
public:
    // 音量のキーがあれば true。記述子がおかしければ、何も覚えない
    bool parse(const uint8_t* desc, unsigned len) {
        n_ = 0;
        memset(down_, 0, sizeof down_);
        const int longest = forEachHidInput(desc, len, [this](const HidInputField& f) {
            if (n_ < MAX_FIELDS && hasKey(f)) fields_[n_++] = f;
        });
        broken_ = longest < 0;
        longest_ = broken_ ? 0 : (unsigned)longest;
        if (broken_) n_ = 0;
        // 音量のキーと同じ Report ID に、ほかのページの用途もあるか (あれば、いままでどおりドライバにも渡す)
        memset(shared_, 0, sizeof shared_);
        forEachHidInput(desc, len, [this](const HidInputField& f) {
            for (int i = 0; i < n_; i++)
                if (fields_[i].reportId == f.reportId && !f.onlyPage(HID_PAGE_CONSUMER)) shared_[i] = true;
        });
        return n_ > 0;
    }
    bool any() const { return n_ > 0; }
    bool broken() const { return broken_; } // 記述子がおかしかった
    unsigned longest() const { return longest_; } // いちばん長い Input のレポートのバイト数
    // レポートを受けて、いま押しているキー (1 << VolumeKey) を返す
    uint8_t update(const uint8_t* report, unsigned n) {
        uint8_t all = 0;
        for (int i = 0; i < n_; i++) {
            const HidInputField& f = fields_[i];
            if (n > 0 && (f.reportId == 0 || report[0] == f.reportId)) {
                uint8_t d = 0;
                forEachHidActive(f, report, n, [&d](uint32_t u) {
                    if (u >> 16 == HID_PAGE_CONSUMER) d |= volumeKeyBit(u);
                });
                down_[i] = d;
            }
            all |= down_[i];
        }
        return all;
    }
    // Consumer Control だけのレポートか (マウスなどのドライバに渡さなくてよい)
    bool onlyConsumer(const uint8_t* report, unsigned n) const {
        bool mine = false;
        for (int i = 0; i < n_; i++) {
            if (n == 0 || fields_[i].reportId == 0 || report[0] != fields_[i].reportId) continue;
            if (shared_[i]) return false;
            mine = true;
        }
        return mine;
    }
    // 失敗したとき: すべて離したことにする
    void release() { memset(down_, 0, sizeof down_); }

private:
    static constexpr int MAX_FIELDS = 6;
    static bool hasKey(const HidInputField& f) {
        for (int i = 0; i < f.nRanges; i++) {
            const HidInputField::Range& r = f.ranges[i];
            for (const uint16_t id : kIds)
                if (r.min <= hidUsage(HID_PAGE_CONSUMER, id) && hidUsage(HID_PAGE_CONSUMER, id) <= r.max) return true;
        }
        return false;
    }
    static constexpr uint16_t kIds[3] = {0xe9, 0xea, 0xe2};
    HidInputField fields_[MAX_FIELDS];
    uint8_t down_[MAX_FIELDS] = {};
    bool shared_[MAX_FIELDS] = {};
    int n_ = 0;
    unsigned longest_ = 0;
    bool broken_ = false;
};

// 押しているキーを、キーの元 (キーボードの枠、HID のインタフェース) ごとに覚え、合わせたものの押した回数を数える。
// 同じキーが 2 つの元から重なって届いても 1 回。割り込みか、割り込みを止めて触る
class VolumeKeyState {
public:
    static constexpr int SOURCES = 12;
    struct Input {
        uint8_t down;                 // いま押しているキー
        uint8_t presses[VOLUME_KEYS]; // 前に take() してから押した回数
    };
    void set(int source, uint8_t down) {
        if (source < 0 || source >= SOURCES) return;
        down_[source] = down;
        uint8_t all = 0;
        for (const uint8_t d : down_) all |= d;
        for (int k = 0; k < VOLUME_KEYS; k++)
            if ((all & ~in_.down) >> k & 1 && in_.presses[k] < 255) in_.presses[k]++;
        in_.down = all;
    }
    bool idle() const { return in_.down == 0 && !(in_.presses[0] | in_.presses[1] | in_.presses[2]); }
    Input take() {
        const Input r = in_;
        memset(in_.presses, 0, sizeof in_.presses);
        return r;
    }

private:
    uint8_t down_[SOURCES] = {};
    Input in_ = {};
};

// 押した回数と、押し続けたときの繰り返し (最初は 400 ms、そのあと 100 ms ごと。消音は繰り返さない) から、することを決める
class VolumeKeyRepeat {
public:
    struct Action {
        int steps = 0;    // 音量を上げる段の数 (負なら下げる)
        bool mute = false; // 消音を切り替える
        bool any() const { return steps != 0 || mute; }
    };
    static constexpr uint32_t DELAY_MS = 400, INTERVAL_MS = 100;
    Action update(const VolumeKeyState::Input& in, uint32_t nowMs) {
        Action a;
        a.steps = in.presses[VOLUME_KEY_UP] - in.presses[VOLUME_KEY_DOWN];
        a.mute = (in.presses[VOLUME_KEY_MUTE] & 1) != 0;
        // 上げると下げるを両方押していれば、繰り返さない
        const uint8_t both = 1 << VOLUME_KEY_UP | 1 << VOLUME_KEY_DOWN, held = in.down & both;
        const int dir = held == both ? 0 : held == 1 << VOLUME_KEY_UP ? 1 : held != 0 ? -1 : 0;
        if (dir == 0) {
            dir_ = 0;
        } else if (in.presses[dir > 0 ? VOLUME_KEY_UP : VOLUME_KEY_DOWN] != 0 || (dir_ != dir && dir_ != WAIT_RELEASE)) {
            dir_ = dir;
            next_ = nowMs + DELAY_MS;
        } else if (dir_ != WAIT_RELEASE && (int32_t)(nowMs - next_) >= 0) {
            a.steps += dir;
            next_ = nowMs + INTERVAL_MS; // 主ループが遅れた分を、まとめて動かさない
        }
        return a;
    }
    // 押し続けていても、一度離すまで繰り返さない (設定メニューを開いたときなど)
    void stop() { dir_ = WAIT_RELEASE; }

private:
    static constexpr int WAIT_RELEASE = 2;
    int dir_ = 0; // 繰り返している向き (1、-1)。0 ならなし、WAIT_RELEASE なら離すのを待っている
    uint32_t next_ = 0;
};

} // namespace platform
