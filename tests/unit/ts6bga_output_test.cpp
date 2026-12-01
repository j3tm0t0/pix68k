// src/platform/ts6bga_output.h のテスト: ベアメタル版の TS-6BGA をどの画面に出すか (#476)
#include "platform/ts6bga_output.h"
#include "test_check.h"

namespace {

using namespace platform;

void testChoose() {
    CHECK_EQ((int)chooseTsOutput(0, 3, 0, -1), (int)TsOutput::OFF);
    CHECK_EQ((int)chooseTsOutput(3, 4, 2, 1), (int)TsOutput::BAD_OPTION);
    CHECK_EQ((int)chooseTsOutput(1, 2, 0, -1), (int)TsOutput::NEEDS_PI3);
    CHECK_EQ((int)chooseTsOutput(1, 1, 0, -1), (int)TsOutput::NEEDS_PI3);
    // Pi 3 は画面を数えない (0)。1 つと同じに共有する
    CHECK_EQ((int)chooseTsOutput(1, 3, 0, -1), (int)TsOutput::SHARED);
    CHECK_EQ((int)chooseTsOutput(2, 3, 1, -1), (int)TsOutput::SHARED);
    // Pi 5 で HDMI のケーブルが 1 本 (ファームウェアが 1 つだけ数える)
    CHECK_EQ((int)chooseTsOutput(1, 5, 1, -1), (int)TsOutput::SHARED);
    // Pi 4 / 5 で 2 つ: いままでどおり、もう一方の口
    CHECK_EQ((int)chooseTsOutput(1, 4, 2, 1), (int)TsOutput::SECOND);
    CHECK_EQ((int)chooseTsOutput(2, 5, 2, 0), (int)TsOutput::SECOND);
    CHECK_EQ((int)chooseTsOutput(1, 4, 2, -1), (int)TsOutput::NO_SECOND);
    CHECK_EQ(tsBase(1), 0xee0000u);
    CHECK_EQ(tsBase(2), 0xef0000u);
}

void testSwitch() {
    TsShareSwitch s;
    CHECK_EQ(s.tsShown, false);
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::KEEP);
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ(s.tsShown, true);
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::KEEP);
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_MAIN);
    CHECK_EQ(s.tsShown, false);
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::KEEP);
}

void testManualSwitch() {
    TsShareSwitch s;
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::KEEP);
    s.toggle(); // ゲストは X68000 を選んでいるが、利用者が TS-6BGA を出す
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ(s.manual, true);
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::KEEP);
    // ゲストが TS-6BGA を選んだら、利用者の切り替えをやめる (TS-6BGA のまま)
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::KEEP);
    CHECK_EQ(s.manual, false);
    s.toggle(); // ゲストは TS-6BGA を選んでいるが、利用者が X68000 を出す
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::SHOW_MAIN);
    s.toggle(); // もう一度押すとゲストに従う
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ(s.manual, false);
    s.toggle();
    CHECK_EQ((int)s.update(true, 0), (int)TsShareSwitch::SHOW_MAIN);
    // ゲストが X68000 に戻したら、利用者の切り替えをやめる (X68000 のまま)
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::KEEP);
    CHECK_EQ(s.manual, false);
    CHECK_EQ(s.tsShown, false);
    // ミキサーやゲームパッドの設定を開いている間は X68000 の画面。閉じたら戻る (利用者の切り替えは残る)
    s.toggle();
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ(s.notGuest(), true);
    CHECK_EQ((int)s.update(false, 0, true), (int)TsShareSwitch::SHOW_MAIN);
    CHECK_EQ(s.notGuest(), false); // ゲストと同じ X68000 を出している (「*」を付けない)
    CHECK_EQ((int)s.update(false, 0, true), (int)TsShareSwitch::KEEP);
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ(s.manual, true);
    s.toggle();
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_MAIN);
    // ゲストが表示選択 bit を往復させて同じ値に戻っても (変えた回数が増える)、利用者の切り替えをやめる
    s.toggle();
    CHECK_EQ((int)s.update(false, 0), (int)TsShareSwitch::SHOW_TS);
    CHECK_EQ((int)s.update(false, 2), (int)TsShareSwitch::SHOW_MAIN);
    CHECK_EQ(s.manual, false);
}

void testMainWait() {
    TsMainWait w;
    CHECK_EQ((int)w.check(100, 5, 10, false), (int)TsMainWait::NONE);
    w.start(0, 5); // 時刻 0 でも待つ
    CHECK_EQ(w.waiting(), true);
    CHECK_EQ((int)w.check(5, 5, 10, false), (int)TsMainWait::NONE);
    CHECK_EQ((int)w.check(6, 6, 10, false), (int)TsMainWait::DONE); // 新しいフレームを写した
    CHECK_EQ(w.waiting(), false);
    w.start(100, 7);
    CHECK_EQ((int)w.check(100, 7, 10, false), (int)TsMainWait::NONE); // 始めた時刻のまま (偶数でも)
    CHECK_EQ((int)w.check(109, 7, 10, false), (int)TsMainWait::NONE);
    CHECK_EQ((int)w.check(111, 7, 10, false), (int)TsMainWait::EXPIRED);
    CHECK_EQ((int)w.check(200, 7, 10, false), (int)TsMainWait::NONE);
    w.start(100, 7);
    CHECK_EQ((int)w.check(101, 7, 10, true), (int)TsMainWait::EXPIRED); // 止まっていればすぐ
}

void testFit() {
    // 1920x1080 に 640x480: 高さに合わせる
    TsFit f = tsFit(1920, 1080, 640, 480);
    CHECK_EQ(f.w, 1440);
    CHECK_EQ(f.h, 1080);
    CHECK_EQ(f.x, 240);
    CHECK_EQ(f.y, 0);
    // 1280x1024 に 640x480: 幅に合わせる
    f = tsFit(1280, 1024, 640, 480);
    CHECK_EQ(f.w, 1280);
    CHECK_EQ(f.h, 960);
    CHECK_EQ(f.y, 32);
    // 大きさが分からないときは画面全体
    f = tsFit(800, 600, 0, 0);
    CHECK_EQ(f.w, 800);
    CHECK_EQ(f.h, 600);
}

} // namespace

int main() {
    testChoose();
    testSwitch();
    testManualSwitch();
    testMainWait();
    testFit();
    return finish();
}
