// ソニーのゲームパッド (DualShock 4、DualSense) のタッチパッドを X68000 のマウスにする (#757)。
// サイバースティックにしたポート (joy1= / joy2= が cyber) では使わず、スロットルになる (input_map.h の CyberTouchThrottle)。
// TouchMouse が移動量とボタンを決め、TouchMousePacer が X68000 のマウスの 1 パケットに入る分ずつに分ける。そのあとは
// ほかのマウスと合わせて (MouseButtons)、同じ MouseTracker で X68000 に送る。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/platform.h"

namespace platform {

// 何台ものマウスが押しているボタンを合わせる。1 台が離しても、ほかの 1 台が押していれば押したまま
class MouseButtons {
public:
    enum Source { USB, VNC, TOUCH, SOURCES }; // TOUCH は 2 台のゲームパッドのタッチパッドを合わせたもの
    // source がいま押しているボタン (InputSink::MOUSE_*) を受け取り、全部を合わせたものを返す
    uint8_t set(int source, uint8_t buttons) {
        held_[source] = buttons;
        return all();
    }
    uint8_t held(int source) const { return held_[source]; }
    uint8_t all() const {
        uint8_t v = 0;
        for (uint8_t b : held_) v |= b;
        return v;
    }
    void clear() { *this = MouseButtons(); }

private:
    uint8_t held_[SOURCES] = {};
};

// タッチパッド 1 枚。座標は、横が 0 から WIDTH - 1、縦も同じ刻み
class TouchMouse {
public:
    static constexpr int WIDTH = 1920; // DualShock 4 も DualSense も同じ
    // 感度: 指がこの刻みだけ動くと、マウスが 1 動く。タッチパッドの端から端まで (約 5cm) で 640
    static constexpr int UNITS_PER_COUNT = 3;
    // 指のぶれ (刻み)。START は、置いてから動き出すまで。CLICK は、押し込んだときと離したときに指がずれる分で、これを超えて
    // 動かすまでカーソルを止める (ダブルクリックできるように。超えた分だけ動かす)。JITTER は、動かしている間も、これより小さい揺れを通さない
    static constexpr int START = 8, CLICK = 30, JITTER = 2;

    struct Finger {
        bool down = false;
        uint8_t id = 0; // 触れるたびに変わる番号
        int x = 0, y = 0;
    };
    struct Move {
        int dx = 0, dy = 0;
        uint8_t buttons = 0;  // いま押しているボタン (InputSink::MOUSE_*)
        bool changed = false; // 動いたか、ボタンが変わった
    };

    void reset() { *this = TouchMouse(); }
    // ボタンも指も離したことにする (設定メニューを開いたとき、入力を捨てるとき、USB と Bluetooth が入れ替わったとき)。
    // 押し込んだままなら、一度離すまで押したことにしない (click_ は残るので、押し込んだ瞬間とみなさない)
    void release() {
        buttons_ = 0;
        tracking_ = false;
    }
    // レポートを受け取る。click は押し込んでいるか。blocked の間は、覚えるだけで何も出さない。button は、押し込んだときのボタン
    // (0 なら指の位置で決める)、start は、置いてから動き出すまでの刻み (platform/ptp_mouse.h が使う)
    Move update(const Finger fingers[2], bool click, bool blocked, uint8_t button = 0, int start = START) {
        Move out;
        const uint8_t before = buttons_;
        // あとから置いた指を覚える (押し込んだのはその指とみなす)
        for (int i = 0; i < 2; i++) {
            const Finger& f = fingers[i];
            if (f.down && (!last_[i].down || last_[i].id != f.id)) newest_ = i;
            last_[i] = f;
        }
        if (!fingers[newest_].down && fingers[newest_ ^ 1].down) newest_ ^= 1;

        const bool wasClick = click_;
        click_ = click;
        if (blocked) {
            release();
            out.changed = before != 0;
            return out;
        }

        // 動かすのは先に置いた指。離したら、残っている指の今の位置から続ける (飛ばない)
        const Finger* f = nullptr;
        for (int i = 0; i < 2; i++)
            if (tracking_ && fingers[i].down && fingers[i].id == id_) f = &fingers[i];
        if (f == nullptr) {
            tracking_ = fingers[newest_].down;
            if (tracking_) {
                // 2 本とも置いてあれば、先に置いたほう (止めている間に、動かす指を忘れたとき)
                f = &fingers[fingers[newest_ ^ 1].down ? newest_ ^ 1 : newest_];
                id_ = f->id;
                lastX_ = f->x;
                lastY_ = f->y;
                hold(start);
            }
        }

        if (click != wasClick) {
            // 左右は押し込んだときに決め、離すまで変えない (真ん中をまたいでドラッグできる)。指が分からなければ左
            const Finger& at = fingers[newest_];
            if (click) buttons_ = button != 0 ? button : at.down && at.x >= WIDTH / 2 ? InputSink::MOUSE_RIGHT : InputSink::MOUSE_LEFT;
            else buttons_ = 0;
            if (f != nullptr) hold(CLICK);
        }

        if (f != nullptr) {
            if (hold_ != 0) {
                const int dx = f->x - x_, dy = f->y - y_;
                const int far = length(dx, dy);
                if (far > hold_) { // 止めていた分だけ基準を進め、超えた分は動かす
                    x_ += dx * hold_ / far;
                    y_ += dy * hold_ / far;
                    hold_ = 0;
                }
            }
            if (hold_ == 0) {
                out.dx = axis(f->x, x_, restX_);
                out.dy = axis(f->y, y_, restY_);
            }
            lastX_ = f->x;
            lastY_ = f->y;
        }
        out.buttons = buttons_;
        out.changed = out.dx != 0 || out.dy != 0 || buttons_ != before;
        return out;
    }

private:
    // 前のレポートの位置から radius を超えて動くまで止める
    void hold(int radius) {
        x_ = lastX_;
        y_ = lastY_;
        restX_ = restY_ = 0;
        hold_ = radius;
    }
    static int length(int dx, int dy) { // 切り捨て。座標は 12 ビットなので、あふれない
        const int n = dx * dx + dy * dy;
        int r = 0;
        for (int b = 1 << 12; b != 0; b >>= 1)
            if ((r + b) * (r + b) <= n) r += b;
        return r;
    }
    // 指が基準 (at) から JITTER を超えて動いた分を、マウスの移動量にする。割り切れない分は rest に残す
    static int axis(int now, int& at, int& rest) {
        int d = now - at;
        if (d > JITTER) d -= JITTER;
        else if (d < -JITTER) d += JITTER;
        else return 0;
        at += d;
        rest += d;
        const int n = rest / UNITS_PER_COUNT;
        rest -= n * UNITS_PER_COUNT;
        return n;
    }

    Finger last_[2];
    int newest_ = 0;
    bool click_ = false;
    uint8_t buttons_ = 0;
    bool tracking_ = false; // id_ の指で動かしている
    uint8_t id_ = 0;
    int lastX_ = 0, lastY_ = 0; // 前のレポートの、動かしている指の位置
    int x_ = 0, y_ = 0, restX_ = 0, restY_ = 0, hold_ = 0;
};

// タッチパッド 3 枚分 (ゲームパッド 2 台と、USB のタッチパッド) の動きをためて、X68000 のマウスの 1 パケットに入る分 (±127) ずつ送る。X68000 のマウスは入らない分を捨てる
// (x68k/mouse.h) ので、前に送った分がパケットになるのを待って、続きを送る。ボタンの変化も順番どおりに、1 パケットに 1 つずつ送る
// (速く動かしてから押したクリックやドラッグの終わりが、動いている途中の位置にならないように)。
// ためるのは決まった量までで、X68000 がマウスを読んでいない間 (MouseReading) とパッドが切れたときは、最後のボタンの状態だけを残して捨てる
// (ゲーム中に触れた動きやクリックが、あとでマウスを使うソフトに届かないように)
class TouchMousePacer {
public:
    static constexpr int PADS = 3, USB_PAD = 2; // add() などの pad: 0 と 1 はゲームパッドのポート、2 は USB のタッチパッド
    static constexpr int PACKET = 127;
    static constexpr int BACKLOG = 4 * PACKET; // ためる移動量の上限 (行きと帰りも足して数える)。移動だけで 4 パケット分 (ボタンの変化は別に、1 つに 1 パケット)
    static constexpr unsigned STEPS = 8;       // ためるボタンの変化の数。あふれたら途中の変化を省く (最後の状態は必ず送る)

    // 動きは、同じレポートのボタンの変化より前のものとする (ドラッグの終わりの動きも、押したまま動かした分になる)
    void add(int pad, int dx, int dy, uint8_t buttons) {
        if (dx != 0 || dy != 0) {
            if (n_ == 0) push(sent_);
            int room = BACKLOG;
            for (unsigned i = 0; i + 1 < n_; i++) room -= q_[(head_ + i) % STEPS].size();
            last().dx = clamp(last().dx + dx, room);
            last().dy = clamp(last().dy + dy, room);
        }
        pad_[pad] = buttons;
        const uint8_t b = held();
        if (b == (n_ == 0 ? sent_ : last().buttons)) return;
        if (n_ < STEPS) push(b);
        else last().buttons = b;
    }
    // TouchMouse の結果を受け取る。blocked (設定メニューや、入力を捨てている間) なら何もためない。止めている間に離したことを
    // 送れていなくても、止めが解けた最初のレポートで、ボタンの状態が合う
    void take(int pad, const TouchMouse::Move& m, bool blocked) {
        if (!blocked && (m.changed || pad_[pad] != m.buttons)) add(pad, m.dx, m.dy, m.buttons);
    }
    // ためたものを捨て、どのボタンも離したことにする (離したことは、呼んだ側が MouseTracker::releaseAll() で送る)
    void clear() {
        n_ = 0;
        for (uint8_t& p : pad_) p = 0;
        sent_ = 0;
        releaseNow_ = false;
    }
    // パッドが切れた。ためたものは (もう 1 台の分も) 捨て、そのパッドのボタンを離す
    void disconnect(int pad) {
        pad_[pad] = 0;
        drop();
        releaseNow_ = true;
    }
    bool pending() const { return n_ != 0; }
    // 読んでいない間の pump() で、捨てるものか、離すボタンがあるか
    bool stale() const {
        return n_ > 1 || (n_ == 1 && (q_[head_].size() != 0 || (sent_ & ~q_[head_].buttons) != 0));
    }
    // いま送れる分を emit(dx, dy, buttons) に渡す。taken は、前に渡した分を全部 X68000 のパケットにしたか。
    // reading は、X68000 がマウスを読んでいるか
    template <typename Emit>
    void pump(bool taken, bool reading, Emit&& emit) {
        if (taken) {
            flyX_ = flyY_ = 0;
            flyButton_ = false;
        }
        if (!reading || releaseNow_) {
            // 離したことだけは、前のボタンの変化がパケットになるのを待たずに伝える (押したままに見えないように)
            // 切れたときの分は disconnect() が捨ててあり、先頭に離す変化がある。そのあとにためた分 (もう 1 台の操作) は残す
            releaseNow_ = false;
            if (!reading) drop();
            const uint8_t still = n_ == 0 ? sent_ : (uint8_t)(sent_ & q_[head_].buttons);
            if (still != sent_) {
                flyButton_ = true;
                emit(0, 0, sent_ = still);
            }
            if (!reading) { // 押したことは、読み始めてから伝える
                if (n_ != 0 && last().buttons == sent_) n_ = 0;
                return;
            }
        }
        while (n_ != 0) {
            Step& s = q_[head_];
            // ボタンの変化を入れたパケットには、そのあとの動きを入れない (押した位置がずれないように)
            if (flyButton_ && (s.buttons != sent_ || s.dx != 0 || s.dy != 0)) return;
            if (s.buttons != sent_) {
                sent_ = s.buttons;
                flyButton_ = true;
                emit(0, 0, sent_);
                continue;
            }
            const int dx = room(s.dx, flyX_), dy = room(s.dy, flyY_);
            if (dx != 0 || dy != 0) {
                flyX_ += dx;
                flyY_ += dy;
                s.dx -= dx;
                s.dy -= dy;
                emit(dx, dy, sent_);
            }
            if (s.dx != 0 || s.dy != 0) return; // 続きは、次のパケットで
            head_ = (head_ + 1) % STEPS;
            n_--;
        }
    }

private:
    struct Step { // このボタンの状態で動かす量
        int dx = 0, dy = 0;
        uint8_t buttons = 0;
        int size() const {
            const int x = dx < 0 ? -dx : dx, y = dy < 0 ? -dy : dy;
            return x > y ? x : y;
        }
    };
    // ためた動きと途中のボタンの変化を捨て、最後のボタンの状態だけを残す
    void drop() {
        n_ = 0;
        const uint8_t b = held();
        if (b != sent_) push(b);
    }
    void push(uint8_t buttons) {
        q_[(head_ + n_++) % STEPS] = Step();
        last().buttons = buttons;
    }
    Step& last() { return q_[(head_ + n_ - 1) % STEPS]; }
    static int clamp(int v, int limit) { return v > limit ? limit : v < -limit ? -limit : v; }
    static int room(int v, int fly) { return clamp(fly + v, PACKET) - fly; }

    Step q_[STEPS];
    unsigned head_ = 0, n_ = 0;
    uint8_t held() const {
        uint8_t v = 0;
        for (uint8_t p : pad_) v |= p;
        return v;
    }
    uint8_t pad_[PADS] = {};
    uint8_t sent_ = 0;
    int flyX_ = 0, flyY_ = 0;  // 渡したが、まだパケットになっていない量
    bool releaseNow_ = false;  // パッドが切れたので、次の pump() ですぐに離す
    bool flyButton_ = false;   // 渡したボタンの変化が、まだパケットになっていない
};

// X68000 がマウスを読んでいるか。1 フレームに 1 回、X68000 のマウスが作ったパケットの数を渡す
class MouseReading {
public:
    static constexpr int FRAMES = 18; // このフレーム数 (約 0.3 秒) 続けてパケットを作らなければ、読んでいない
    void frame(uint32_t packets) {
        if (packets != packets_) idle_ = 0;
        else if (idle_ < FRAMES) idle_++;
        packets_ = packets;
    }
    bool reading() const { return idle_ < FRAMES; }

private:
    uint32_t packets_ = 0;
    int idle_ = FRAMES; // 最初は読んでいない
};

// TouchMousePacer を、コア 1 へのキュー (満杯で送れないことがある) につなぐ (ベアメタル版)。Port は次の 5 つを持つ:
//   bool full()                 前に渡した分が、まだ MouseTracker に残っている
//   uint16_t queued()           これまでにキューに入れたイベントの数
//   bool taken(uint16_t seq)    その数が seq だったときまでの分を、全部パケットにした
//   bool reading()              X68000 がマウスを読んでいる (MouseReading)
//   void report(dx, dy, buttons)  MouseTracker に渡す
class TouchMouseLink {
public:
    template <typename Port>
    void pump(TouchMousePacer& pacer, Port&& port) {
        if (port.full()) { // 先に MouseTracker の分を送る
            unsent_ = true;
            return;
        }
        if (unsent_) seq_ = port.queued();
        unsent_ = false;
        bool sent = false;
        pacer.pump(port.taken(seq_), port.reading(), [&](int dx, int dy, uint8_t buttons) {
            port.report(dx, dy, buttons);
            sent = true;
        });
        if (sent) seq_ = port.queued();
        unsent_ = port.full();
    }
    // いま pump() を呼べば続きを送れるか、捨てられるか
    template <typename Port>
    bool ready(const TouchMousePacer& pacer, Port&& port) const {
        return pacer.pending() && (unsent_ || (port.reading() ? port.taken(seq_) : pacer.stale()));
    }

private:
    uint16_t seq_ = 0;
    bool unsent_ = false;
};

// タッチパッドの押し込みと指の位置が、別々のイベントで届くとき (ホスト版の SDL) に順番を直す。押し込みが指の位置より先に届くと
// 左右を取り違えるので、押し込みは、まとめて届いたイベントを処理し終えるまで待ってから渡す。指が触れていなければ、さらに WAIT 回まで待つ。
// 待っている間に動いた分は、押した位置からの動き (ドラッグ) として、押し込みのあとに渡す
class TouchEvents {
public:
    static constexpr int WAIT = 3;
    void reset() { *this = TouchEvents(); }
    // change(fingers, click) が変わるたびに呼ばれる
    template <typename Change>
    void finger(int i, bool down, bool placed, int x, int y, Change&& change) {
        if (placed) fingers_[i].id = nextId_++; // SDL は指の番号を渡さないので、触れるたびに変える
        if (wait_ != 0 && !down) press(change); // 離す前に動いた分も、ドラッグとして渡す
        fingers_[i].down = down;
        fingers_[i].x = x;
        fingers_[i].y = y;
        if (wait_ == 0) change(fingers_, click_);
        else if (placed) at_[i] = fingers_[i]; // 押し込みと同じときに置いた指は、置いた位置で左右を決める
    }
    // blocked (設定メニューなどを開いている間) に押し込んだものは待たせず、押し込んでいることだけを覚える
    template <typename Change>
    void button(bool down, bool blocked, Change&& change) {
        if (down && blocked) {
            press(change);
            return;
        }
        if (down) {
            if (click_ || wait_ != 0) return;
            wait_ = WAIT;
            at_[0] = fingers_[0];
            at_[1] = fingers_[1];
            return;
        }
        if (wait_ != 0) press(change); // 待っている間に離した短いクリックも落とさない
        if (!click_) return;
        click_ = false;
        change(fingers_, false);
    }
    // 届いたイベントを処理し終えた (1 フレームに 1 回)
    template <typename Change>
    void tick(Change&& change) {
        if (wait_ == 0) return;
        if (at_[0].down || at_[1].down || --wait_ == 0) press(change);
    }
    // 待っている押し込みを取り消す (TouchMouse::release() と一緒に呼ぶ)。押し直すまで押したことにしない
    void cancel() { wait_ = 0; }

private:
    template <typename Change>
    void press(Change&& change) {
        if (wait_ != 0) change(at_, true);
        click_ = true;
        wait_ = 0;
        change(fingers_, true);
    }
    TouchMouse::Finger fingers_[2];
    TouchMouse::Finger at_[2]; // 押し込んだときの指
    uint8_t nextId_ = 0;
    bool click_ = false;
    int wait_ = 0;
};

} // namespace platform
