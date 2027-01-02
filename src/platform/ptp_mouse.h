// タッチパッドの入力レポート (platform/ptp.h) を、X68000 のマウスの動きとボタンにする (#797)。
// 動かすのは TouchMouse (ソニーのゲームパッドのタッチパッドと同じ) で、ここでは、指を見分け、座標を mm あたりの刻みに直し、
// 押し込みの左右とタップを決める。
//   - 1 本指で動かす。置いた瞬間には動かない
//   - 押し込み: 左。右下 (右半分の下の 3 割) を押すか、2 本の指を置いて押すと右。機器が右のボタンとして送れば右
//   - タップ: 1 本で左、2 本で右。押して離すのを 1 組にして返す
#pragma once

#include "platform/ptp.h"
#include "platform/touch_mouse.h"

namespace platform {

class PtpMouse {
public:
    static constexpr int UNITS_PER_MM = 24;       // TouchMouse に渡す刻み。1mm でマウスが 8 動く
    static constexpr int START = 16;              // 置いてから動き出すまで (約 0.7mm)
    static constexpr int TAP_MOVE = 48;           // これ (2mm) より動いたらタップではない
    static constexpr unsigned TAP_MS = 250;       // これより長く触れていたらタップではない
    static constexpr int DEFAULT_WIDTH = 10000;   // 大きさの分からないタッチパッドの横幅 (100mm)

    struct Result {
        TouchMouse::Move move;
        uint8_t tap = 0; // タップした (InputSink::MOUSE_*)。move のあとに、押して離す
    };

    // 動かす速さ (%)
    void setSpeed(int percent) { speed_ = percent < 25 ? 25 : percent > 400 ? 400 : percent; }
    // 機器が外れた
    void reset() {
        const int s = speed_;
        *this = PtpMouse();
        speed_ = s;
    }
    // ボタンも指も離したことにする (設定メニューを開いたときなど)
    void release() {
        mouse_.release();
        tapOk_ = false;
    }

    // 入力レポートを 1 つ受け取る。ms は時刻。blocked の間は、覚えるだけで何も出さない
    Result report(const PtpLayout& l, const uint8_t* p, unsigned len, unsigned ms, bool blocked) {
        Result r;
        if (!l.valid || len < l.bytes || (l.reportId != 0 && p[0] != l.reportId)) return r;
        const int total = (int)l.count.get(p, len);
        // 触れている指が 1 つのレポートに入りきらなければ、続きは数が 0 のレポートで届く
        int here = l.fingers;
        if (l.count.bits != 0 && l.fingers > 1) {
            if (total != 0) left_ = total;
            here = left_ < l.fingers ? left_ : l.fingers;
            left_ -= here;
        }
        bool seen[2] = {false, false};
        const bool wasDown = finger_[0].down || finger_[1].down;
        for (int i = 0; i < here; i++) touch(l, l.finger[i], p, len, seen);
        // 全部の指が入ったレポートに出てこない指は、離れている
        if (l.count.bits != 0 && total != 0 && total <= here)
            for (int i = 0; i < 2; i++)
                if (!seen[i]) finger_[i].down = false;

        const int down = (finger_[0].down ? 1 : 0) + (finger_[1].down ? 1 : 0);
        if (!wasDown && down != 0) {
            tapStart_ = ms;
            tapFingers_ = 0;
            tapOk_ = true;
        }
        if (down > tapFingers_) tapFingers_ = down;
        if (total > 2) tapOk_ = false;

        const bool right = l.button[1].get(p, len) != 0;
        const bool click = right || l.button[0].get(p, len) != 0;
        if (click || blocked) tapOk_ = false;
        r.move = mouse_.update(finger_, click, blocked, right || down == 2 || corner(l) ? InputSink::MOUSE_RIGHT : InputSink::MOUSE_LEFT, START);
        if (wasDown && down == 0) {
            if (tapOk_ && ms - tapStart_ <= TAP_MS) r.tap = tapFingers_ == 2 ? InputSink::MOUSE_RIGHT : InputSink::MOUSE_LEFT;
            tapOk_ = false;
        }
        return r;
    }

private:
    static int width(const PtpLayout& l) { return l.sizeX != 0 ? l.sizeX : DEFAULT_WIDTH; }
    static int height(const PtpLayout& l) {
        return l.sizeX != 0 && l.sizeY != 0 ? l.sizeY : (int)((long long)width(l) * l.maxY / l.maxX);
    }
    // 座標を刻みに直す。TouchMouse の計算に収まるように、8191 までにする
    int scale(unsigned v, int max, int size) const {
        const long long n = (long long)v * size * UNITS_PER_MM * speed_ / (100LL * 100 * max);
        return n > 8191 ? 8191 : (int)n;
    }
    void touch(const PtpLayout& l, const PtpLayout::Finger& f, const uint8_t* p, unsigned len, bool seen[2]) {
        const uint8_t id = (uint8_t)f.id.get(p, len);
        // confidence が 0 なら、手のひらなど
        const bool on = f.tip.get(p, len) != 0 && (f.confidence.bits == 0 || f.confidence.get(p, len) != 0);
        int s = -1;
        for (int i = 0; i < 2; i++)
            if (finger_[i].down && hw_[i] == id) s = i;
        if (!on) {
            if (s >= 0) finger_[s].down = false;
            return;
        }
        const unsigned rx = f.x.get(p, len), ry = f.y.get(p, len);
        const int x = scale(rx, l.maxX, width(l)), y = scale(ry, l.maxY, height(l));
        if (s < 0) {
            s = !finger_[0].down ? 0 : !finger_[1].down ? 1 : -1;
            if (s < 0) { // 3 本目からは使わない
                tapOk_ = false;
                return;
            }
            hw_[s] = id;
            finger_[s].down = true;
            finger_[s].id = next_++;
            startX_[s] = x;
            startY_[s] = y;
        }
        seen[s] = true;
        finger_[s].x = x;
        finger_[s].y = y;
        last_ = s;
        rawX_[s] = rx;
        rawY_[s] = ry;
        const int dx = x - startX_[s], dy = y - startY_[s];
        if (dx > TAP_MOVE || dx < -TAP_MOVE || dy > TAP_MOVE || dy < -TAP_MOVE) tapOk_ = false;
    }
    // 触れている指が右下にあるか
    bool corner(const PtpLayout& l) const {
        const int s = finger_[last_].down ? last_ : last_ ^ 1;
        return finger_[s].down && rawX_[s] * 2 >= (unsigned)l.maxX && rawY_[s] * 10 >= (unsigned)l.maxY * 7;
    }

    TouchMouse mouse_;
    TouchMouse::Finger finger_[2];
    uint8_t hw_[2] = {0, 0}; // 機器の付けた指の番号
    uint8_t next_ = 0;
    int startX_[2] = {0, 0}, startY_[2] = {0, 0};
    unsigned rawX_[2] = {0, 0}, rawY_[2] = {0, 0};
    int last_ = 0; // 最後に届いた指
    int left_ = 0;
    int speed_ = 100;
    unsigned tapStart_ = 0;
    int tapFingers_ = 0;
    bool tapOk_ = false;
};

} // namespace platform
