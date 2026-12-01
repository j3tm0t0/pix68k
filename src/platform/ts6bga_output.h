// ベアメタル版の TS-6BGA (docs/ts6bga.md) をどの画面に出すか (#476)。
//
//   - ファームウェアが数えた画面が 1 つ以下 (Pi 3 はいつも 0 か 1、Pi 5 で HDMI のケーブルが 1 本のとき):
//     X68000 の画面と同じフレームバッファを使う (SHARED)。ゲストの表示選択 ($E9E210 の bit6) が 1 の間は TS-6BGA、
//     0 の間は X68000 の画面を出す。TS-6BGA を写すのはコア 0
//   - 2 つ以上で、第 2 の画面を作れる機種 (Pi 4 / 5) なら、もう一方の口に出す (SECOND。いままでどおり)
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once
#include <stdint.h>

namespace platform {

enum class TsOutput { OFF, BAD_OPTION, NEEDS_PI3, SHARED, SECOND, NO_SECOND };

// option: cmdline.txt の pix68k_ts6bga (0 は無効、1 は $EE0000、2 は $EF0000)。raspi: RASPPI。
// displays: ファームウェアが数えた画面の数 (Pi 3 では数えないので 0)。otherIndex: 主でない口の番号 (なければ -1)
inline TsOutput chooseTsOutput(unsigned option, unsigned raspi, unsigned displays, int otherIndex) {
    if (option == 0) return TsOutput::OFF;
    if (option != 1 && option != 2) return TsOutput::BAD_OPTION;
    if (raspi < 3) return TsOutput::NEEDS_PI3;
    if (displays <= 1) return TsOutput::SHARED;
    if (raspi >= 4 && otherIndex >= 0) return TsOutput::SECOND;
    return TsOutput::NO_SECOND;
}

inline uint32_t tsBase(unsigned option) { return option == 2 ? 0xef0000 : 0xee0000; }

// 共有するフレームバッファに、いまどちらを出しているか。コア 0 だけが持つ。
// ふだんはゲストの表示選択 bit に従う。利用者が Ctrl + メニューのキーで切り替えると (toggle())、もう一方を出す
// (manual)。ゲストが表示選択 bit を変えたら (往復して同じ値に戻っても)、利用者の切り替えをやめてゲストに従う
struct TsShareSwitch {
    enum Step { KEEP, SHOW_TS, SHOW_MAIN };
    bool tsShown = false;
    bool manual = false; // 利用者の切り替えで、ゲストの選んでいない方を出している
    bool guest = false;  // 最後に見たゲストの表示選択 bit
    uint32_t changes = 0; // 最後に見た、ゲストが表示選択 bit を変えた回数
    // selected: 最後に受け取った TS-6BGA のスナップショットの表示選択 bit。
    // selectChanges: そのスナップショットの Ts6bga::selectChanges() (変えた回数)。
    // forceMain: X68000 の画面に重ねて描くもの (ミキサー、ゲームパッドの設定) を開いている間は、X68000 の画面を出す
    // (閉じたら戻る。manual は変えない)
    Step update(bool selected, uint32_t selectChanges, bool forceMain = false) {
        if (selected != guest || selectChanges != changes) {
            guest = selected;
            changes = selectChanges;
            manual = false;
        }
        const bool want = !forceMain && guest != manual;
        if (want == tsShown) return KEEP;
        tsShown = want;
        return want ? SHOW_TS : SHOW_MAIN;
    }
    void toggle() { manual = !manual; } // 次の update() で切り替わる
    // いまゲストが選んでいない方を出しているか (隅の数字の「*」)。ミキサーなどで X68000 の画面を出しているときは、
    // manual でも、ゲストが X68000 を選んでいれば false
    bool notGuest() const { return tsShown != guest; }
};

// TS-6BGA から X68000 の画面に戻したあと、次のフレームを待つ。来なければ (X68000 の画面に表示期間がないときなど)
// limit たつか止まったところで、呼び手が最後のフレームを写す
struct TsMainWait {
    enum Step { NONE, DONE, EXPIRED };
    bool active = false;
    uint64_t since = 0;
    uint32_t frames = 0;
    void start(uint64_t now, uint32_t shown) {
        active = true;
        since = now;
        frames = shown;
    }
    void stop() { active = false; }
    bool waiting() const { return active; }
    // shown: X68000 の画面をフレームバッファに描いた数 (コア 0 と合成するコアの合計)
    Step check(uint64_t now, uint32_t shown, uint64_t limit, bool paused) {
        if (!active) return NONE;
        if (shown != frames) {
            active = false;
            return DONE;
        }
        if (now - since >= limit || paused) {
            active = false;
            return EXPIRED;
        }
        return NONE;
    }
};

// 画面 (sw x sh) にアスペクト比を保って iw x ih を置く枠。Ts6bga::renderRows() と同じ丸め方
struct TsFit { int x, y, w, h; };
inline TsFit tsFit(int sw, int sh, unsigned iw, unsigned ih) {
    TsFit f{0, 0, sw, sh};
    if (iw == 0 || ih == 0 || sw <= 0 || sh <= 0) return f;
    f.h = (int)((uint64_t)sw * ih / iw);
    if (f.h > sh) {
        f.h = sh;
        f.w = (int)((uint64_t)sh * iw / ih);
    }
    f.x = (sw - f.w) / 2;
    f.y = (sh - f.h) / 2;
    return f;
}

} // namespace platform
