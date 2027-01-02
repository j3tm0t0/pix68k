// 6 ボタンのコントローラーにしたポート (joy1= / joy2= が capcom か megadrive) で、ゲームパッドの位置ごとに送るボタンを変える
// (joy1_map= / joy2_map=。#828、docs/six-button-pad.md)。ベアメタル版とホスト版が同じものを使う。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>
#include <string.h>

#include "platform/platform.h"

namespace platform {

// joy1_map= の値。「位置:ボタン」を空白で区切って並べる (例: right:b down:c left:a up:b*)。
// 位置は right、down、left、up (4 つのボタンの位置。十字キーではない)、l、r。ボタンは a、b、c、x、y、z、l、r で、
// ポートにつないだコントローラーにあるもの。後ろに * を付けると連射。書かない位置は元の並び
class SixMap {
public:
    static constexpr int POSITIONS = 6;

    // 書き方が正しいか (コントローラーにあるボタンかは見ない。joy1= と joy1_map= の行は、どちらが先でもよいので)
    static bool valid(const char* text) {
        Entry e[POSITIONS];
        return parse(text, e);
    }
    // text を読む。megadrive: メガドライブのパッド (false ならカプコンのコントローラー)。
    // 書き方が違うか、コントローラーにないボタンがあれば、元の並びにして false を返す (1 つの間違いで、行の全部を使わない)
    bool set(const char* text, bool megadrive) {
        *this = SixMap();
        Entry e[POSITIONS];
        if (!parse(text, e)) return false;
        SixMap m;
        for (int i = 0; i < POSITIONS; i++) {
            if (e[i].button == 0) continue;
            m.to_[i] = buttonBit(e[i].button, megadrive);
            if (m.to_[i] == 0) return false;
            m.turbo_[i] = e[i].turbo;
        }
        *this = m;
        return true;
    }
    // 位置のビット (sixButtonBits() の並び) を、ポートに送るビットにする。方向と Start / Select はそのまま。
    // turbo には、連射の位置だけで押しているボタンを返す (戻り値にも入っている。同じボタンのふつうの位置も押していれば、押したまま)
    uint16_t apply(uint16_t bits, uint16_t& turbo) const {
        uint16_t out = bits, fast = 0;
        for (int i = 0; i < POSITIONS; i++) out &= (uint16_t)~position(i);
        for (int i = 0; i < POSITIONS; i++)
            if (bits & position(i)) (turbo_[i] ? fast : out) |= to_[i];
        turbo = (uint16_t)(fast & ~out);
        return (uint16_t)(out | fast);
    }
    // 連射の位置を押して、押し始めたボタン (TurboPhase::on() の again)。pressed はいま押した位置、before は、押す直前に
    // 押していた位置 (PadPressOrder)。同じボタンのほかの位置を押していれば、そのボタンは離れていないので入れない
    uint16_t again(uint16_t pressed, uint16_t before) const {
        uint16_t turbo = 0, rest = 0;
        apply(pressed, turbo);
        return (uint16_t)(turbo & ~apply(before, rest));
    }

private:
    typedef InputSink S;
    struct Entry {
        char button = 0; // 0 は書いていない
        bool turbo = false;
    };
    // 位置 i (right、down、left、up、l、r) のビット
    static constexpr uint16_t position(int i) {
        return i == 0 ? S::JOY_A : i == 1 ? S::JOY_B : i == 2 ? S::JOY_Y : i == 3 ? S::JOY_X : i == 4 ? S::JOY_L : S::JOY_R;
    }
    // ボタンの名前 → ポートに送るビット (x68k::Ppi の capcomPins() と megadrivePins() が読むもの)。なければ 0
    static uint16_t buttonBit(char c, bool megadrive) {
        if (megadrive)
            return c == 'a' ? S::JOY_B : c == 'b' ? S::JOY_A : c == 'c' ? S::JOY_R : c == 'x' ? S::JOY_Y : c == 'y' ? S::JOY_X
                 : c == 'z' ? S::JOY_L : 0;
        return c == 'a' ? S::JOY_A : c == 'b' ? S::JOY_B : c == 'x' ? S::JOY_X : c == 'y' ? S::JOY_Y : c == 'l' ? S::JOY_L
             : c == 'r' ? S::JOY_R : 0;
    }
    static bool parse(const char* p, Entry (&e)[POSITIONS]) {
        static const char* const kNames[POSITIONS] = {"right", "down", "left", "up", "l", "r"};
        for (;;) {
            while (*p == ' ' || *p == '\t') p++;
            if (*p == 0) return true;
            const char* name = p;
            while (*p >= 'a' && *p <= 'z') p++;
            const size_t n = (size_t)(p - name);
            int i = 0;
            while (i < POSITIONS && !(strlen(kNames[i]) == n && memcmp(kNames[i], name, n) == 0)) i++;
            if (i == POSITIONS || e[i].button != 0 || *p++ != ':') return false; // 知らない位置、2 回目の位置
            if (*p == 0 || strchr("abcxyzlr", *p) == nullptr) return false;
            e[i].button = *p++;
            if (*p == '*') e[i].turbo = true, p++;
            if (*p != 0 && *p != ' ' && *p != '\t') return false;
        }
    }

    uint16_t to_[POSITIONS] = {position(0), position(1), position(2), position(3), position(4), position(5)};
    bool turbo_[POSITIONS] = {};
};

// ホスト版で、ゲームパッドのボタンのイベントを届いた順に追う。SDL が返すいまの状態は、1 回の poll() の最初のイベントを見る
// ときにはもう最後の状態になっていて、途中で離したことが分からないので、押す直前に押していたボタンをイベントの順から求める。
// ビットの意味は使う側で決める
class PadPressOrder {
public:
    // つないだとき: もう押しているボタン
    void reset(uint32_t held = 0) { held_ = held, pressed_ = before_ = 0; }
    void down(uint32_t bit) {
        before_ = held_ & ~bit;
        pressed_ = bit;
        held_ |= bit;
    }
    void up(uint32_t bit) { held_ &= ~bit; }
    // いま押したボタンと、その直前に押していたボタン。1 回の down() につき 1 回だけ返す (なければ false)
    bool take(uint32_t& pressed, uint32_t& before) {
        pressed = pressed_, before = before_;
        pressed_ = before_ = 0;
        return pressed != 0;
    }

private:
    uint32_t held_ = 0, pressed_ = 0, before_ = 0;
};

} // namespace platform
