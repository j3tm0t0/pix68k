// タッチパッドを X68000 のマウスにするところ (platform/touch_mouse.h。#757)
#include <initializer_list>

#include "platform/input_map.h"
#include "platform/sony_pad.h"
#include "platform/touch_mouse.h"
#include "test_check.h"
#include "x68k/mouse.h"

using namespace platform;

namespace {

constexpr uint8_t L = InputSink::MOUSE_LEFT, R = InputSink::MOUSE_RIGHT;
constexpr int U = TouchMouse::UNITS_PER_COUNT;

// 動いた量を足していく
struct Rig {
    TouchMouse m;
    TouchMouse::Finger f[2];
    bool click = false, blocked = false;
    int x = 0, y = 0;
    uint8_t buttons = 0;
    TouchMouse::Move step() {
        const TouchMouse::Move v = m.update(f, click, blocked);
        x += v.dx;
        y += v.dy;
        buttons = v.buttons;
        return v;
    }
    void put(int i, uint8_t id, int px, int py) {
        f[i] = {true, id, px, py};
        step();
    }
    void lift(int i) {
        f[i].down = false;
        step();
    }
    // 指 i を n 刻みずつ steps 回動かす
    void slide(int i, int nx, int ny, int steps) {
        for (int s = 0; s < steps; s++) {
            f[i].x += nx;
            f[i].y += ny;
            step();
        }
    }
    void press(bool on) {
        click = on;
        step();
    }
    bool still(int px, int py) const { return x == px && y == py; }
};

void testMove() {
    Rig r;
    r.put(0, 1, 1500, 700); // 置いただけでは動かない
    CHECK_EQ(r.still(0, 0), true);
    r.slide(0, 10, 0, 1); // 動き出すまでの分
    CHECK_EQ(r.still(0, 0), true);
    r.slide(0, 10, 0, 30);
    CHECK_EQ(r.x, (310 - TouchMouse::START - TouchMouse::JITTER) / U);
    CHECK_EQ(r.y, 0);
    const int x = r.x;
    r.lift(0); // 離しても動かない
    CHECK_EQ(r.still(x, 0), true);
    r.put(0, 2, 100, 100); // 遠くに置き直しても飛ばない
    CHECK_EQ(r.still(x, 0), true);
    r.slide(0, 0, -10, 31);
    CHECK_EQ(r.x, x);
    CHECK_EQ(r.y, -(310 - TouchMouse::START - TouchMouse::JITTER) / U);

    // 離したレポートが届かず、番号だけが変わったとき (1 つのレポートの間に離して置き直した)
    Rig n;
    n.put(0, 5, 200, 200);
    n.slide(0, 10, 10, 20);
    const int nx = n.x, ny = n.y;
    n.put(0, 6, 1800, 900);
    CHECK_EQ(n.still(nx, ny), true);
    n.slide(0, 10, 0, 2);
    CHECK_EQ(n.x > nx, true);

    // ゆっくり動かしても、速く動かしても、同じ距離なら同じだけ動く
    Rig slow, fast;
    slow.put(0, 1, 100, 100);
    fast.put(0, 1, 100, 100);
    slow.slide(0, 1, 0, 1500);
    fast.slide(0, 1500, 0, 1); // 次のレポートでもう遠くにある。止めている分を超えた残りは動く
    CHECK_EQ(slow.x, fast.x);
    CHECK_EQ(fast.x, (1500 - TouchMouse::START - TouchMouse::JITTER) / U);
    fast.lift(0);
    CHECK_EQ(fast.x, slow.x);
    // 斜めでも、向きは変わらない
    Rig d;
    d.put(0, 1, 100, 100);
    d.slide(0, 600, -300, 1);
    CHECK_EQ(d.x >= 194 && d.x <= 200, true);
    CHECK_EQ(d.y >= -100 && d.y <= -94, true);
}

void testJitter() {
    Rig r;
    r.put(0, 1, 900, 500);
    for (int i = 0; i < 100; i++) { // 置いただけの揺れ
        r.f[0].x = 900 + (i % 3 - 1) * 4;
        r.f[0].y = 500 + (i % 2) * 5;
        CHECK_EQ(r.step().changed, false);
    }
    r.slide(0, 20, 0, 5);
    const int x = r.x, y = r.y, at = r.f[0].x;
    for (int i = 0; i < 100; i++) { // 動かしたあと、止めている間の揺れ
        r.f[0].x = at + (i % 2 ? -1 : 0);
        r.step();
    }
    CHECK_EQ(r.still(x, y), true);
}

void testClick() {
    const struct {
        int x;
        uint8_t want;
    } kSides[] = {{0, L}, {TouchMouse::WIDTH / 2 - 1, L}, {TouchMouse::WIDTH / 2, R}, {TouchMouse::WIDTH - 1, R}};
    for (const auto& s : kSides) {
        Rig r;
        r.put(0, 1, s.x, 500);
        CHECK_EQ(r.buttons, 0);
        r.press(true);
        CHECK_EQ(r.buttons, s.want);
        CHECK_EQ(r.step().changed, false); // 押したままなら、もう送らない
        r.press(false);
        CHECK_EQ(r.buttons, 0);
    }
    // 押し込みと離しで指がずれても、カーソルは動かない
    Rig c;
    c.put(0, 1, 400, 500);
    c.slide(0, 20, 0, 5);
    const int x = c.x, y = c.y;
    c.press(true);
    c.slide(0, 4, 4, 4);
    c.press(false);
    c.slide(0, -4, -4, 4);
    CHECK_EQ(c.still(x, y), true);
    // ドラッグ: 真ん中を越えても、押したときのボタンのまま
    c.press(true);
    c.slide(0, 40, 0, 30);
    CHECK_EQ(c.f[0].x > TouchMouse::WIDTH / 2, true);
    CHECK_EQ(c.buttons, L);
    CHECK_EQ(c.x > x + 1000 / U, true);
    c.press(false);
    CHECK_EQ(c.buttons, 0);
    // 速いドラッグ: 押し込んだ次のレポートでもう遠くにあっても、離すレポートで動いていても、超えた分は動く
    Rig q;
    q.put(0, 1, 100, 500);
    q.press(true);
    q.slide(0, 900, 0, 1);
    CHECK_EQ(q.x, (900 - TouchMouse::CLICK - TouchMouse::JITTER) / U);
    const int qx = q.x;
    q.f[0].x += 330;
    q.press(false);
    CHECK_EQ(q.buttons, 0);
    CHECK_EQ(q.x - qx >= (300 - 2 * TouchMouse::JITTER) / U, true);
    // 指が分からないまま押し込んだら左
    Rig none;
    none.press(true);
    CHECK_EQ(none.buttons, L);
    // 押し込んだまま指だけ離れても、押し込みが戻るまでは押したまま
    c.press(true);
    c.lift(0);
    CHECK_EQ(c.buttons != 0, true);
    c.press(false);
    CHECK_EQ(c.buttons, 0);
}

void testTwoFingers() {
    Rig r;
    r.put(0, 1, 300, 300);
    r.slide(0, 10, 0, 11);
    int x = r.x;
    r.put(1, 2, 1700, 900); // 2 本目を置いても、動かしても、カーソルは動かない
    r.slide(1, 0, -20, 10);
    CHECK_EQ(r.still(x, 0), true);
    r.press(true); // あとから置いた指の側のボタン
    CHECK_EQ(r.buttons, R);
    r.slide(0, 10, 0, 20); // 1 本目でドラッグ
    CHECK_EQ(r.x > x, true);
    CHECK_EQ(r.buttons, R);
    r.press(false);
    x = r.x;
    const int y = r.y;
    r.lift(0); // 1 本目を離す: 残った指から続ける。飛ばない
    CHECK_EQ(r.still(x, y), true);
    r.slide(1, -10, 0, 20);
    CHECK_EQ(r.x < x, true);
    // 2 本目を先に離しても、1 本目がそのまま続く
    Rig s;
    s.put(0, 1, 300, 300);
    s.put(1, 2, 1700, 900);
    s.lift(1);
    s.slide(0, 10, 0, 10);
    CHECK_EQ(s.x > 0, true);
    s.press(true);
    CHECK_EQ(s.buttons, L);
}

// 止めている間 (USB と Bluetooth の入れ替わりなど) に動かす指を忘れても、2 本とも置いてあれば、先に置いたほうで続ける
void testOlderFinger() {
    for (int first = 0; first < 2; first++) {
        Rig r;
        const int second = first ^ 1;
        r.put(first, 1, 300, 300);
        r.put(second, 2, 1500, 300);
        r.m.release();
        r.step();
        r.slide(second, 0, 30, 10);
        CHECK_EQ(r.still(0, 0), true);
        r.slide(first, 30, 0, 10);
        CHECK_EQ(r.x > 0, true);
        CHECK_EQ(r.y, 0);
    }
}

// 設定メニューを開いている間、サイバースティックにしたとき、入力を捨てている間 (blocked) と、release()
void testBlocked() {
    for (const bool silent : {false, true}) { // silent: 止めている間にレポートが届かない
        Rig r;
        r.put(0, 1, 300, 300);
        r.slide(0, 20, 0, 5);
        r.press(true);
        CHECK_EQ(r.buttons, L);
        const int x = r.x, y = r.y;
        if (silent) {
            r.m.release();
        } else {
            r.blocked = true;
            const TouchMouse::Move v = r.step();
            CHECK_EQ(v.changed, true); // 離したことを渡す
            CHECK_EQ(v.buttons, 0);
            r.slide(0, 30, 30, 10);
        }
        r.blocked = false;
        r.f[0].x = 900; // 止めている間に動いた
        r.step();
        CHECK_EQ(r.still(x, y), true);
        CHECK_EQ(r.buttons, 0); // 押し込んだままでは、押したことにしない
        r.slide(0, 20, 0, 5);
        CHECK_EQ(r.x > x, true);
        CHECK_EQ(r.buttons, 0);
        r.press(false);
        r.press(true);
        CHECK_EQ(r.buttons != 0, true);
    }
    // 止めている間に押し込んで、戻ってから離しても何も送らない
    Rig p;
    p.blocked = true;
    p.put(0, 1, 300, 300);
    p.press(true);
    p.blocked = false;
    CHECK_EQ(p.step().changed, false);
    p.click = false;
    CHECK_EQ(p.step().changed, false);
}

// ほかのマウスと合わせて X68000 に送る
void testButtons() {
    MouseButtons b;
    CHECK_EQ(b.set(MouseButtons::USB, L), L);
    CHECK_EQ(b.set(MouseButtons::TOUCH, R), L | R);
    CHECK_EQ(b.set(MouseButtons::VNC, L), L | R);
    CHECK_EQ(b.set(MouseButtons::VNC, 0), L | R); // USB マウスの左は押したまま
    CHECK_EQ(b.set(MouseButtons::USB, 0), R);
    CHECK_EQ(b.held(MouseButtons::TOUCH), R);
    b.clear();
    CHECK_EQ(b.all(), 0);

    // 送り先が詰まっている間に速く動かしても、あとで全部届く
    Rig r;
    MouseTracker t;
    bool full = true;
    int sent = 0;
    auto emit = [&](int x, int, uint8_t) {
        if (full) return false;
        CHECK_EQ(x >= -2047 && x <= 2047, true);
        sent += x;
        return true;
    };
    for (int n = 0; n < 10; n++) {
        r.put(0, (uint8_t)n, 0, 500);
        for (int s = 0; s < 4; s++) {
            r.f[0].x += 450;
            const TouchMouse::Move v = r.step();
            if (v.changed) t.report(v.dx, v.dy, v.buttons, emit);
        }
    }
    CHECK_EQ(sent, 0);
    full = false;
    t.flush(emit);
    CHECK_EQ(r.x > 4000, true);
    CHECK_EQ(sent, r.x);
}

// X68000 のマウスのパケットまで通す: 送った 3 バイトを足し合わせる
struct Wire {
    x68k::Scc scc;
    x68k::Mouse mouse;
    TouchMousePacer pacer;
    MouseButtons all;
    uint32_t at = 0;
    uint64_t now = 0;
    int x = 0, y = 0, over = 0, packets = 0;
    uint8_t buttons = 0;
    bool reading = true;
    struct Edge {
        uint8_t buttons;
        int x;
    } edges[32];
    int nEdges = 0;
    Wire() {
        scc.setListener(&mouse);
        scc.reset();
        reg(3, 0xc1);
        reg(5, 0x60);
    }
    void reg(int r, uint8_t v) {
        scc.write(1, (uint8_t)r);
        scc.write(1, v);
    }
    void pump() {
        pacer.pump(mouse.packets() != at, reading, [this](int dx, int dy, uint8_t b) {
            mouse.onMouse(dx, dy, all.set(MouseButtons::TOUCH, b));
            at = mouse.packets();
        });
    }
    void add(int pad, int dx, int dy, uint8_t b) {
        pacer.add(pad, dx, dy, b);
        pump();
    }
    // X68000 が 1 回読む
    void read() {
        reg(5, 0x60);
        reg(5, 0x62);
        now += 4 * mouse.byteCycles();
        mouse.update(now, scc);
        const uint8_t st = scc.read(3);
        x += (int8_t)scc.read(3);
        y += (int8_t)scc.read(3);
        if (st & 0xf0) over++;
        if ((st & 3) != buttons) edges[nEdges++ & 31] = {(uint8_t)(st & 3), x};
        buttons = st & 3;
        packets++;
        pump();
    }
};

void testPackets() {
    { // 幅いっぱいを 1 レポートで動かしても、上限までは消えない。オーバーフローも出さない
        Wire w;
        w.add(0, 499, -300, 0);
        w.read();
        CHECK_EQ(w.x, 127); // 1 つ目のパケットから動く
        for (int i = 0; i < 6; i++) w.read();
        CHECK_EQ(w.x, 499);
        CHECK_EQ(w.y, -300);
        CHECK_EQ(w.over, 0);
        CHECK_EQ(w.pacer.pending(), false);
    }
    { // 普通の速さなら、待たずに次のパケットに入る
        Wire w;
        for (int i = 0; i < 4; i++) w.add(0, 20, 0, 0);
        CHECK_EQ(w.mouse.pendingDx(), 80);
        w.read();
        CHECK_EQ(w.x, 80);
    }
    { // X68000 が読まない間に動かし続けても、ためるのは上限まで。止めたあと、長く動き続けない
        Wire w;
        for (int i = 0; i < 1000; i++) w.add(0, 300, 0, 0);
        for (int i = 0; i < 5; i++) w.read();
        CHECK_EQ(w.x, TouchMousePacer::PACKET + TouchMousePacer::BACKLOG);
        for (int i = 0; i < 5; i++) w.read();
        CHECK_EQ(w.x, TouchMousePacer::PACKET + TouchMousePacer::BACKLOG);
        CHECK_EQ(w.over, 0);
        // 戻せばすぐ戻る
        w.add(0, 300, 0, 0);
        w.add(0, -300, 0, 0);
        for (int i = 0; i < 6; i++) w.read();
        CHECK_EQ(w.x, TouchMousePacer::PACKET + TouchMousePacer::BACKLOG);
    }
    { // 速く動かしてから押し、ドラッグして離し、すぐもう一度クリックする。どの変化も、動き終えた位置で届く
        Wire w;
        w.add(0, 400, 0, 0);
        w.add(0, 0, 0, L);
        w.add(0, -100, 0, L);
        w.add(0, 0, 0, 0);
        w.add(0, 0, 0, L);
        w.add(0, 0, 0, 0);
        for (int i = 0; i < 14; i++) w.read();
        CHECK_EQ(w.nEdges, 4);
        CHECK_EQ(w.edges[0].buttons, L);
        CHECK_EQ(w.edges[0].x, 400);
        CHECK_EQ(w.edges[1].buttons, 0);
        CHECK_EQ(w.edges[1].x, 300);
        CHECK_EQ(w.edges[2].buttons, L);
        CHECK_EQ(w.edges[2].x, 300);
        CHECK_EQ(w.edges[3].buttons, 0);
        CHECK_EQ(w.x, 300);
        CHECK_EQ(w.over, 0);
    }
    { // 離すレポートに入っていた動きは、押したまま動かした分になる
        Wire w;
        w.add(0, 0, 0, L);
        w.read();
        w.add(0, 90, 0, 0);
        for (int i = 0; i < 3; i++) w.read();
        CHECK_EQ(w.edges[1].buttons, 0);
        CHECK_EQ(w.edges[1].x, 90);
    }
    { // 押したときの位置: 動きを全部送るまで、押したことを送らない
        Wire w;
        w.add(0, 400, 0, 0);
        w.add(0, 0, 0, R);
        for (int i = 0; i < 6; i++) w.read();
        CHECK_EQ(w.nEdges, 1);
        CHECK_EQ(w.edges[0].buttons, R);
        CHECK_EQ(w.edges[0].x, 400);
    }
    { // ボタンの変化があふれても、最後の状態は届く
        Wire w;
        w.add(0, 500, 0, 0);
        for (int i = 0; i < 41; i++) w.add(0, 1, 0, i % 2 ? 0 : L);
        for (int i = 0; i < 40; i++) w.read();
        CHECK_EQ(w.buttons, L);
        CHECK_EQ(w.pacer.pending(), false);
    }
    { // 2 台: 1 台が切れても、もう 1 台のボタンは押したまま。clear() のあとは何も送らない
        Wire w;
        w.add(0, 0, 0, L);
        w.read();
        w.add(1, 0, 0, R);
        w.read();
        CHECK_EQ(w.buttons, L | R);
        w.add(0, 0, 0, 0);
        w.read();
        CHECK_EQ(w.buttons, R);
        w.add(1, 500, 0, R);
        w.pacer.clear();
        w.all.clear();
        w.mouse.onMouse(0, 0, 0);
        const int x = w.x + w.mouse.pendingDx();
        for (int i = 0; i < 4; i++) w.read();
        CHECK_EQ(w.buttons, 0);
        CHECK_EQ(w.x, x);
        w.add(1, 5, 0, 0);
        w.read();
        CHECK_EQ(w.x, x + 5);
    }
    { // ほかのマウスが動き続けていても、続きを送れる
        Wire w;
        w.add(0, 400, 0, 0);
        for (int i = 0; i < 8; i++) {
            w.mouse.onMouse(0, 1, w.all.all());
            w.read();
        }
        CHECK_EQ(w.x, 400);
        CHECK_EQ(w.y, 8);
    }
}

// 止めている間に離したことを送れなかったとき (入力を捨て始める直前に押した、など): 止めが解けた最初のレポートで離す
void testUnblock() {
    Wire w;
    Rig r;
    auto feed = [&] {
        w.pacer.take(0, r.step(), r.blocked);
        w.pump();
    };
    r.f[0] = {true, 1, 200, 500};
    r.click = true;
    feed();
    w.read();
    CHECK_EQ(w.buttons, L);
    r.blocked = true;
    feed();
    r.click = false;
    r.f[0].x = 1800;
    feed();
    w.read();
    CHECK_EQ(w.buttons, L); // 止めている間は送らない
    r.blocked = false;
    CHECK_EQ(r.m.update(r.f, false, false).changed, false); // TouchMouse から見れば変化がない
    feed();
    w.read();
    CHECK_EQ(w.buttons, 0);
    CHECK_EQ(w.x, 0);
}

// X68000 がマウスを読まない間 (ゲーム中など) のクリックと動きは、読み始めても届かない
void testNotReading() {
    MouseReading r;
    CHECK_EQ(r.reading(), false); // 起動した直後
    r.frame(0);
    CHECK_EQ(r.reading(), false);
    r.frame(1);
    CHECK_EQ(r.reading(), true);
    for (int i = 0; i < MouseReading::FRAMES - 1; i++) r.frame(1);
    CHECK_EQ(r.reading(), true); // 少し間が空いただけ
    r.frame(1);
    CHECK_EQ(r.reading(), false);

    for (const bool late : {false, true}) { // late: 読まなくなったと分かる前から触れている
        Wire w;
        w.read();
        w.reading = late;
        auto idle = [&] {
            w.reading = false;
            w.pump();
        };
        if (late) {
            w.add(0, 600, 0, 0);
            w.add(0, 0, 0, L);
            w.add(0, 0, 0, 0);
            idle();
        }
        for (int i = 0; i < 4; i++) {
            w.add(0, 200, 0, 0);
            w.add(0, 0, 0, L);
            w.add(0, 0, 0, 0);
        }
        CHECK_EQ(w.pacer.pending(), false);
        w.reading = true;
        for (int i = 0; i < 20; i++) w.read();
        CHECK_EQ(w.nEdges, 0);
        CHECK_EQ(w.x, late ? 127 : 0); // もう X68000 のマウスに渡していた分だけ
    }
    // 押したまま読まなくなり、離してから読み始めた: 最初のパケットからもう離れている
    Wire h;
    h.add(0, 0, 0, L);
    h.read();
    CHECK_EQ(h.buttons, L);
    h.reading = false;
    h.add(0, 0, 0, 0);
    h.reading = true;
    h.read();
    CHECK_EQ(h.buttons, 0);
    // 読まない間に押して、押したまま読み始めたら、押している
    h.reading = false;
    h.add(0, 0, 0, R);
    CHECK_EQ(h.pacer.pending(), true);
    h.reading = true;
    h.pump();
    h.read();
    CHECK_EQ(h.buttons, R);
}

// パッドが切れたら、送っていない動きとクリックは届かない。もう 1 台で押しているボタンは残る
void testDisconnect() {
    Wire w;
    w.add(1, 0, 0, R);
    w.read();
    w.add(0, 500, 0, 0);
    w.add(0, 0, 0, L);
    w.add(0, -200, 0, L);
    w.pacer.disconnect(0);
    w.pump();
    for (int i = 0; i < 10; i++) w.read();
    CHECK_EQ(w.x, 127);
    CHECK_EQ(w.buttons, R);
    CHECK_EQ(w.nEdges, 1);
    // 押したことがパケットになる前に切れたら、離したことを待たせない (押したことはもうマウスに届いているので、1 回のクリックになる)
    w.add(0, 0, 0, L);
    CHECK_EQ(w.all.all(), L | R);
    w.pacer.disconnect(0);
    w.pump();
    CHECK_EQ(w.all.all(), R);
    CHECK_EQ(w.pacer.pending(), false);
    w.read();
    w.read();
    CHECK_EQ(w.buttons, R);
    // 押したまま切れたら離す
    w.add(0, 0, 0, L);
    w.read();
    CHECK_EQ(w.buttons, L | R);
    w.pacer.disconnect(0);
    w.pump();
    w.read();
    CHECK_EQ(w.buttons, R);
}

// 行きと帰りの動きを交互にためても、上限を超えない
void testBacklogBothWays() {
    Wire w;
    for (int i = 0; i < 20; i++) w.add(0, i % 2 ? -508 : 508, 0, i % 2 ? L : 0);
    int n = 0;
    for (; w.pacer.pending() && n < 100; n++) w.read();
    CHECK_EQ(n <= TouchMousePacer::BACKLOG / TouchMousePacer::PACKET + (int)TouchMousePacer::STEPS + 1, true);
}

// コア 1 へのキューが満杯の間に、動かして、押して、離しても、空いてから全部が順番に届く
void testFullQueue(int firstRoom) {
    struct Event {
        int dx;
        uint8_t buttons;
    };
    struct Port {
        MouseTracker t;
        Event q[64];
        uint16_t in = 0, out = 0, packed = 0; // 入れた数、X68000 に届いた数、パケットにした数
        int room = 0;
        int x = 0, most = 0, sum = 0;
        uint8_t buttons = 0;
        int presses = 0, pressX = -1, releaseX = -1;
        bool on = true;
        bool reading() const { return on; }
        bool push(int dx, uint8_t b) {
            if (in - out >= room) return false;
            q[in++ % 64] = {dx, b};
            return true;
        }
        bool full() const { return t.pending(); }
        uint16_t queued() const { return in; }
        bool taken(uint16_t seq) const { return (int16_t)(uint16_t)(packed - seq) >= 0; }
        void report(int dx, int dy, uint8_t b) {
            t.report(dx, dy, b, [this](int x, int, uint8_t v) { return push(x, v); });
        }
        void packet() { // キューから全部受け取り、1 パケットにする
            sum = 0;
            while (out != in) {
                const Event e = q[out++ % 64];
                sum += e.dx;
                x += e.dx;
                if (e.buttons != buttons) (e.buttons ? pressX : releaseX) = x, presses += e.buttons != 0;
                buttons = e.buttons;
            }
            if (sum > most) most = sum;
            packed = out;
        }
    } p;
    // 数えている番号が 16 ビットで一周するところも通る
    p.in = p.out = p.packed = 65530;
    TouchMousePacer pacer;
    TouchMouseLink link;
    link.pump(pacer, p);
    auto step = [&](int dx, uint8_t b) {
        pacer.add(0, dx, 0, b);
        link.pump(pacer, p);
    };
    for (int i = 0; i < 3; i++) step(100, 0);
    step(0, L);
    step(-150, L);
    step(0, 0);
    CHECK_EQ(p.in, 65530);
    for (int i = 0; i < 20; i++) {
        p.room = i < 3 ? firstRoom : 8;
        p.t.flush([&](int x, int, uint8_t v) { return p.push(x, v); });
        if (link.ready(pacer, p)) link.pump(pacer, p);
        p.packet();
    }
    CHECK_EQ(p.x, 150);
    CHECK_EQ(p.presses, 1);
    CHECK_EQ(p.pressX, 300);
    CHECK_EQ(p.releaseX, 150);
    CHECK_EQ(p.buttons, 0);
    CHECK_EQ(p.most <= TouchMousePacer::PACKET, true);
    CHECK_EQ(pacer.pending(), false);
    // X68000 が読まない間は、することがない
    step(500, 0);
    CHECK_EQ(pacer.pending(), true);
    CHECK_EQ(link.ready(pacer, p), false);
    // 読まない間に押し込んだままなら、することがない
    {
        TouchMousePacer held;
        TouchMouseLink idle;
        Port none;
        none.on = false;
        none.room = 8;
        held.add(0, 0, 0, L);
        idle.pump(held, none);
        CHECK_EQ(held.pending(), true);
        CHECK_EQ(idle.ready(held, none), false);
        held.add(0, 50, 0, L);
        CHECK_EQ(idle.ready(held, none), true);
    }
    // 読まないまま 0.3 秒たったら捨てる
    p.on = false;
    CHECK_EQ(link.ready(pacer, p), true);
    link.pump(pacer, p);
    CHECK_EQ(pacer.pending(), false);
    // 満杯の間にパッドが切れたら、まだ渡していない動きとクリックは届かない
    p.on = true;
    p.packet();
    const int x = p.x, presses = p.presses;
    p.room = 0;
    step(100, 0);
    step(300, L);
    pacer.disconnect(0);
    link.pump(pacer, p);
    p.room = 8;
    for (int i = 0; i < 10; i++) {
        p.t.flush([&](int dx, int, uint8_t v) { return p.push(dx, v); });
        if (link.ready(pacer, p)) link.pump(pacer, p);
        p.packet();
    }
    CHECK_EQ(p.x, x + 100);
    CHECK_EQ(p.presses, presses);
    CHECK_EQ(p.buttons, 0);
    // 押したまま、満杯の間に切れて、そのあともう 1 台で動かして押した: 切れたパッドの分だけ消え、もう 1 台の分は全部届く
    step(0, L);
    p.packet();
    link.pump(pacer, p);
    CHECK_EQ(p.buttons, L);
    const int from = p.x;
    p.room = 0;
    step(100, L); // MouseTracker に残る
    step(300, L);
    pacer.disconnect(0);
    link.pump(pacer, p);
    pacer.add(1, 40, 0, 0);
    link.pump(pacer, p);
    pacer.add(1, 0, 0, L);
    link.pump(pacer, p);
    p.room = 8;
    p.releaseX = p.pressX = -1;
    for (int i = 0; i < 10; i++) {
        p.t.flush([&](int dx, int, uint8_t v) { return p.push(dx, v); });
        if (link.ready(pacer, p)) link.pump(pacer, p);
        p.packet();
    }
    CHECK_EQ(p.releaseX, from + 100);
    CHECK_EQ(p.pressX, from + 140);
    CHECK_EQ(p.x, from + 140);
    CHECK_EQ(p.buttons, L);
}

// 押し込みと指の位置が別々に届くとき、どちらが先でも同じボタンになる
void testEventOrder() {
    for (const int px : {200, 1700})
        for (int order = 0; order < 3; order++) {
            TouchEvents e;
            TouchMouse m;
            uint8_t seen = 0, now = 0;
            auto change = [&](const TouchMouse::Finger* f, bool click) {
                now = m.update(f, click, false).buttons;
                seen |= now;
            };
            if (order == 0) e.finger(0, true, true, px, 500, change);
            e.button(true, false, change);
            if (order == 2) e.tick(change); // 次のフレームで位置が届く
            if (order != 0) e.finger(0, true, true, px, 500, change);
            e.tick(change);
            CHECK_EQ(now, px < 960 ? L : R);
            // 離すほうも、どちらが先でもよい
            if (order == 1) e.finger(0, false, false, px, 500, change);
            e.button(false, false, change);
            CHECK_EQ(now, 0);
            CHECK_EQ(seen, px < 960 ? L : R);
        }
    // 1 本置いたまま、2 本目で押し込む。押し込みが先に届いても、2 本目の側になる
    TouchEvents two;
    TouchMouse t;
    uint8_t b = 0;
    auto put = [&](const TouchMouse::Finger* f, bool click) { b = t.update(f, click, false).buttons; };
    two.finger(0, true, true, 200, 500, put);
    two.tick(put);
    two.button(true, false, put);
    two.finger(1, true, true, 1700, 500, put);
    two.tick(put);
    CHECK_EQ(b, R);
    // 同じときに届いた、左に置く、押し込む、右に動かす: 左ボタンのドラッグで、押した位置から動く
    {
        TouchEvents e;
        TouchMouse m;
        int before = 0, dragged = 0;
        uint8_t now = 0;
        auto change = [&](const TouchMouse::Finger* f, bool click) {
            const TouchMouse::Move v = m.update(f, click, false);
            now = v.buttons;
            (now ? dragged : before) += v.dx;
        };
        e.finger(0, true, true, 300, 500, change);
        e.button(true, false, change);
        e.finger(0, true, false, 900, 500, change);
        e.finger(0, true, false, 1500, 500, change);
        e.tick(change);
        CHECK_EQ(now, L);
        CHECK_EQ(before, 0);
        CHECK_EQ(dragged, (1200 - TouchMouse::CLICK - TouchMouse::JITTER) / U);
        // 指を離すのが先に届いても、押した位置で決める
        TouchEvents q;
        TouchMouse n;
        uint8_t seen = 0;
        auto see = [&](const TouchMouse::Finger* f, bool click) { seen |= n.update(f, click, false).buttons; };
        q.finger(0, true, true, 1500, 500, see);
        q.button(true, false, see);
        q.finger(0, false, false, 1500, 500, see);
        q.button(false, false, see);
        CHECK_EQ(seen, R);
    }
    // 置く、押し込む、動かす、指を離す、押し込みを戻す、が同じときに届いても、動いた分はドラッグになる
    {
        TouchEvents e;
        TouchMouse m;
        int dragged = 0, moved = 0;
        uint8_t now = 0;
        auto change = [&](const TouchMouse::Finger* f, bool click) {
            const TouchMouse::Move v = m.update(f, click, false);
            now = v.buttons;
            (now == L ? dragged : moved) += v.dx;
        };
        e.finger(0, true, true, 300, 500, change);
        e.button(true, false, change);
        e.finger(0, true, false, 900, 500, change);
        e.finger(0, false, false, 900, 500, change);
        e.button(false, false, change);
        e.tick(change);
        CHECK_EQ(dragged, (600 - TouchMouse::CLICK - TouchMouse::JITTER) / U);
        CHECK_EQ(moved, 0);
        CHECK_EQ(now, 0);
    }
    // メニューを開いている間に押し込み、同じときにメニューが閉じても、一度離すまで押したことにしない
    {
        TouchEvents e;
        TouchMouse m;
        bool blocked = true;
        uint8_t seen = 0;
        auto change = [&](const TouchMouse::Finger* f, bool click) { seen |= m.update(f, click, blocked).buttons; };
        e.finger(0, true, true, 300, 500, change);
        e.button(true, blocked, change);
        blocked = false;
        for (int i = 0; i < 5; i++) e.tick(change);
        e.finger(0, true, false, 310, 500, change);
        CHECK_EQ(seen, 0);
        e.button(false, blocked, change);
        e.button(true, blocked, change);
        e.tick(change);
        CHECK_EQ(seen, L);
    }
    // 待っている間に、メニューを開いたりフォーカスを失ったりしたら、あとで押したことにしない
    {
        TouchEvents e;
        TouchMouse m;
        uint8_t seen = 0;
        auto see = [&](const TouchMouse::Finger* f, bool click) { seen |= m.update(f, click, false).buttons; };
        e.button(true, false, see);
        e.cancel();
        m.release();
        for (int i = 0; i < 5; i++) e.tick(see);
        e.finger(0, true, true, 1500, 500, see);
        e.button(false, false, see);
        CHECK_EQ(seen, 0);
        e.button(true, false, see);
        e.tick(see);
        CHECK_EQ(seen, R);
    }
    // 位置が届かなければ左。待っている間に離しても、クリックは落とさない
    for (const bool quick : {false, true}) {
        TouchEvents e;
        TouchMouse m;
        int presses = 0, releases = 0;
        uint8_t was = 0;
        auto change = [&](const TouchMouse::Finger* f, bool click) {
            const uint8_t n = m.update(f, click, false).buttons;
            presses += n == L && was == 0;
            releases += n == 0 && was == L;
            was = n;
        };
        e.button(true, false, change);
        CHECK_EQ(presses, 0);
        for (int i = 0; i < TouchEvents::WAIT && !quick; i++) e.tick(change);
        CHECK_EQ(presses, quick ? 0 : 1);
        e.button(false, false, change);
        CHECK_EQ(presses, 1);
        CHECK_EQ(releases, 1);
        e.tick(change);
        CHECK_EQ(presses, 1);
    }
}

// レポートからマウスまで: USB と Bluetooth の本体は同じ関数で読む (sony_pad_test) ので、ここでは機種の違いを見る
void testReports() {
    for (const BtPadKind kind : {BT_PAD_DS4, BT_PAD_DUALSENSE}) {
        const int touch = kind == BT_PAD_DS4 ? 35 : 33, press = kind == BT_PAD_DS4 ? 7 : 10;
        uint8_t r[64] = {0x01};
        Ds4State s;
        TouchMouse m;
        int x = 0;
        uint8_t buttons = 0;
        auto send = [&](bool down, uint8_t id, int fx, int fy, bool click) {
            if (kind == BT_PAD_DS4) r[33] = 1; // 記録の数
            r[touch] = (uint8_t)(id | (down ? 0 : 0x80));
            r[touch + 1] = (uint8_t)fx;
            r[touch + 2] = (uint8_t)((fx >> 8 & 0x0F) | (fy & 0x0F) << 4);
            r[touch + 3] = (uint8_t)(fy >> 4);
            r[touch + 4] = 0x80;
            r[press] = click ? 0x02 : 0;
            CHECK_EQ(sonyUsbParse(kind, r, sizeof r, s), true);
            const TouchMouse::Move v = sonyTouchMouse(m, s, (s.buttons & DS4_TOUCHPAD) != 0, false);
            x += v.dx;
            buttons = v.buttons;
        };
        send(true, 3, 1000, 400, false);
        CHECK_EQ(s.touch[0].id, 3);
        for (int i = 1; i <= 20; i++) send(true, 3, 1000 + i * 15, 400, false);
        CHECK_EQ(x, (20 * 15 - TouchMouse::START - TouchMouse::JITTER) / U);
        const int at = x;
        send(true, 4, 200, 100, false);
        CHECK_EQ(x, at);
        send(true, 4, 200, 100, true);
        CHECK_EQ(buttons, L);
        send(false, 4, 200, 100, false);
        CHECK_EQ(buttons, 0);
        // 触れた位置のない短いレポートでは、押していたボタンを離す
        send(true, 5, 1500, 100, true);
        CHECK_EQ(buttons, R);
        s.full = false;
        CHECK_EQ(sonyTouchMouse(m, s, true, false).buttons, 0);
    }
    // 番号だけが変わったレポートも、変わったものとして渡す (BtPadState::update())
    Ds4State a, b;
    a.touch[0] = b.touch[0] = {true, 10, 20, 1};
    CHECK_EQ(a == b, true);
    b.touch[0].id = 2;
    CHECK_EQ(a == b, false);

    PadMap map;
    CHECK_EQ(padMapUsesTouchClick(map, BT_PAD_DUALSENSE), false);
    map.src[PadMap::START] = {PadSource::BUTTON, 13};
    CHECK_EQ(padMapUsesTouchClick(map, BT_PAD_DUALSENSE), true);
    CHECK_EQ(padMapUsesTouchClick(map, BT_PAD_DS4), false);
    map.src[PadMap::START] = {PadSource::BUTTON, 21};
    CHECK_EQ(padMapUsesTouchClick(map, BT_PAD_DS4), true);
}

} // namespace

int main() {
    testMove();
    testJitter();
    testClick();
    testTwoFingers();
    testOlderFinger();
    testBlocked();
    testButtons();
    testPackets();
    testNotReading();
    testDisconnect();
    testBacklogBothWays();
    testUnblock();
    testFullQueue(1); // 1 つずつしか空かないとき
    testFullQueue(8); // 一度に空いたとき
    testEventOrder();
    testReports();
    return finish();
}
