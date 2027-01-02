// USB キーボードのレポートが抜けたときの読み直し (platform/key_reread.h。#797)
#include "platform/key_reread.h"
#include "test_check.h"

using platform::KeyReread;
using platform::sameHeldKeys;

constexpr uint64_t S = 1000;

// キーを押していて、疑いがないときの答えが合っていた
static void trust(KeyReread& k, unsigned lost, unsigned suspect, unsigned reports, uint64_t t) {
    CHECK_EQ(k.update(lost, suspect, reports, true, t, S), KeyReread::READ);
    CHECK_EQ(k.done(true, true, true), KeyReread::IGNORE);
    CHECK_EQ(k.trust(), KeyReread::TRUSTED);
}

int main() {
    {
        KeyReread k; // つなぐ前の分は数えない。押していなければ読まない
        k.reset(3, 5);
        for (uint64_t t = 0; t < 10 * S; t += 10) CHECK_EQ(k.update(3, 5, 0, false, t, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 6, 0, false, 10 * S, S), KeyReread::NONE);
        trust(k, 3, 6, 1, 20 * S);
        for (uint64_t t = 20 * S; t < 30 * S; t += 10) CHECK_EQ(k.update(3, 6, 1, true, t, S), KeyReread::NONE); // 1 回だけ
        // 抜けたかもしれない
        CHECK_EQ(k.update(3, 7, 1, true, 30 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::APPLY);
        // 1 秒に 1 回まで。間の分は覚えておいて、あとで読む
        CHECK_EQ(k.update(3, 8, 1, true, 30 * S + 10, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 8, 1, true, 31 * S - 1, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 8, 1, true, 31 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, true, false), KeyReread::IGNORE); // 読んでいる間にレポートが届いた
        // 待っている間に次のレポートが届けば、読まない
        CHECK_EQ(k.update(3, 9, 2, true, 31 * S + 10, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 9, 3, true, 31 * S + 20, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 9, 3, true, 40 * S, S), KeyReread::NONE);
        // 押したレポートが抜けたかもしれない。疑いが続いても 10 秒に 1 回まで
        CHECK_EQ(k.update(3, 10, 3, false, 40 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(3, 10, 3, false, 41 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::APPLY);
        // 抜けた: 次のレポートが届けば読まない。同時に見えたときは、どちらが先か分からないので読む
        CHECK_EQ(k.update(4, 10, 3, false, 41 * S + 10, S), KeyReread::NONE);
        CHECK_EQ(k.update(4, 10, 4, true, 50 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(5, 10, 5, false, 50 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::LET_GO);
        // 答えが本当だと分かっているキーボードは、3 回続けて読めなければやめ、60 秒後にまた試す
        CHECK_EQ(k.update(5, 11, 5, true, 51 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(5, 12, 5, true, 52 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(5, 13, 5, true, 53 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(6, 13, 5, true, 54 * S, S), KeyReread::RELEASE);
        CHECK_EQ(k.update(6, 14, 5, true, 52 * S + 60 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::APPLY);
    }
    {
        // 読み直しを待っている抜けのあとに、キーを押したレポートが届き、同時に別の疑いも出た: 読めなくても離さない
        KeyReread k;
        k.reset();
        trust(k, 0, 0, 1, 0);
        CHECK_EQ(k.update(1, 0, 1, false, 10, S), KeyReread::NONE);
        CHECK_EQ(k.update(1, 1, 2, true, 20, S), KeyReread::NONE);
        CHECK_EQ(k.update(1, 1, 2, true, 2 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::IGNORE);
        // 新しい抜けと同時なら、どちらが先か分からないので、抜けたものとして扱う
        CHECK_EQ(k.update(2, 1, 3, true, 4 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::LET_GO);
    }
    {
        // 何も押していない間、疑いが増え続ける機器: 100 秒で 10 回。押していれば 1 秒に 1 回、抜けたのが確かなら待たない
        KeyReread k;
        k.reset();
        trust(k, 0, 0, 1, 0);
        unsigned suspect = 0;
        int idle = 0, held = 0;
        uint64_t t = S;
        for (; t <= 100 * S; t += 100)
            if (k.update(0, ++suspect, 1, false, t, S) == KeyReread::READ) idle++, k.done(true, false, true);
        CHECK_EQ(idle, 10);
        CHECK_EQ(k.update(1, suspect, 1, false, 101 * S, S), KeyReread::READ);
        k.done(true, false, true);
        for (t = 102 * S; t < 112 * S; t += 100)
            if (k.update(1, ++suspect, 1, true, t, S) == KeyReread::READ) held++, k.done(true, true, true);
        CHECK_EQ(held, 10);
    }
    {
        // いつも 0 を返すキーボードで、押し続けている間に疑いが出ても、離さない
        KeyReread k;
        k.reset();
        CHECK_EQ(k.update(0, 1, 1, true, 5, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.trust(), KeyReread::UNKNOWN); // 本当に離したのかもしれないので、まだ決めない
        CHECK_EQ(k.update(0, 1, 1, true, 5 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(0, 1, 2, true, 6 * S, S), KeyReread::READ); // 次のレポートのあとで確かめる
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(0, 1, 2, true, 7 * S - 1, S), KeyReread::NONE);
        CHECK_EQ(k.trust(), KeyReread::UNKNOWN);
        CHECK_EQ(k.update(0, 1, 2, true, 7 * S, S), KeyReread::NONE);
        CHECK_EQ(k.trust(), KeyReread::UNUSABLE);
        CHECK_EQ(k.update(0, 2, 2, true, 8 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(1, 2, 2, true, 9 * S, S), KeyReread::RELEASE); // 抜けたのが確かなら離す
    }
    {
        // 確かめる間にちょうど離した (レポートがあとから届く) か、疑いが出たなら、決めない
        KeyReread k;
        k.reset();
        CHECK_EQ(k.update(0, 0, 1, true, 5, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(0, 0, 2, false, 15, S), KeyReread::NONE);
        CHECK_EQ(k.update(0, 0, 3, true, 2 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(0, 1, 3, true, 2 * S + 10, S), KeyReread::NONE);
        CHECK_EQ(k.update(0, 1, 3, true, 3 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.update(0, 1, 3, true, 5 * S, S), KeyReread::NONE);
        CHECK_EQ(k.trust(), KeyReread::UNKNOWN);
        trust(k, 0, 1, 4, 6 * S);
    }
    {
        KeyReread k; // 確かめる前のキーボードは、1 回読めなければ休み、60 秒、120 秒と、間をあけて試し直す
        k.reset();
        CHECK_EQ(k.update(0, 1, 1, true, 5, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.trust(), KeyReread::UNKNOWN);
        CHECK_EQ(k.resting(), 60u);
        CHECK_EQ(k.update(0, 2, 2, true, 60 * S, S), KeyReread::NONE);
        CHECK_EQ(k.update(0, 2, 3, true, 60 * S + 5, S), KeyReread::READ);
        CHECK_EQ(k.done(false, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.resting(), 120u);
        CHECK_EQ(k.update(0, 2, 3, true, 180 * S, S), KeyReread::NONE);
        trust(k, 0, 2, 3, 181 * S); // 一時的な不調だった
        CHECK_EQ(k.resting(), 0u);
        uint64_t t = 200 * S;
        unsigned most = 0;
        for (unsigned n = 3; n < 30000; n++, t += S)
            if (k.update(0, n, 3, true, t, S) == KeyReread::READ) {
                k.done(false, false, true);
                if (k.resting() > most) most = k.resting();
            }
        CHECK_EQ(most, 960u);
        k.reset(0, 2); // つなぎ直した
        CHECK_EQ(k.update(1, 2, 2, false, 100 * S, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::APPLY); // 抜けたのが確かなら、確かめる前でも使う
    }
    {
        KeyReread k; // 試験用: つないだときに 1 回だけ。押していないので、答えが本当かは決めない
        k.reset(2, 2, true);
        CHECK_EQ(k.update(2, 2, 0, false, 5, S), KeyReread::READ);
        CHECK_EQ(k.done(true, false, true), KeyReread::IGNORE);
        CHECK_EQ(k.trust(), KeyReread::UNKNOWN);
        CHECK_EQ(k.update(2, 2, 0, false, 5 * S, S), KeyReread::NONE);
    }
    {
        const uint8_t none[6] = {}, ab[6] = {4, 5}, a[6] = {4};
        const uint8_t zero[8] = {}, ba[8] = {2, 0, 5, 4}, shift[8] = {2};
        CHECK_EQ(sameHeldKeys(zero, 0, none), false); // 何も押していない
        CHECK_EQ(sameHeldKeys(ba, 2, ab), true);
        CHECK_EQ(sameHeldKeys(ba, 0, ab), false);
        CHECK_EQ(sameHeldKeys(ba, 2, a), false);
        CHECK_EQ(sameHeldKeys(zero, 0, a), false);
        CHECK_EQ(sameHeldKeys(shift, 2, none), true);
    }
    return finish();
}
