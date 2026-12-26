// OPM (YM2151) の LFO とノイズの試験。値の根拠は ymfm (BSD 3-Clause、https://github.com/aaronsgiles/ymfm。コミット 7c148285) の
// opm_registers (LFO の波形と周波数、ノイズの周波数) と fm_operator (ノイズの大きさ)。
//
// チャネル 7 の C2 をノイズにして TL = 0、AR = 31 で鳴らすと、出力の大きさは (1023 - 減衰量) x 2 になる (対数から戻さない)。
// これに AMS = 3 の AM をかけると減衰量は LFO の AM の値 x 4 なので、出力から LFO の AM の値がそのまま読める
#include <stdlib.h>

#include <initializer_list>

#include "test_check.h"
#include "x68k/opm.h"

namespace {

using x68k::Opm;

void w(Opm& opm, int reg, int v) {
    opm.write(1, (uint8_t)reg);
    opm.write(3, (uint8_t)v);
}

int32_t sample(Opm& opm) {
    int32_t out[2] = {0, 0};
    opm.clockSample(out);
    return out[0];
}

// チャネル 7 の C2 だけをノイズで鳴らす。nfrq はノイズの周波数 ($0F の下位 5 ビット)
void setupNoise(Opm& opm, int nfrq, int tl = 0) {
    w(opm, 0x27, 0xc7);                                        // L / R、アルゴリズム 7
    for (int s = 0; s < 4; s++) w(opm, 0x67 + 8 * s, s == 3 ? tl : 127);
    w(opm, 0x9f, 31);                                          // C2 の AR
    w(opm, 0x0f, 0x80 | nfrq);
    w(opm, 0x08, 0x47);                                        // C2 をキーオン
    for (int i = 0; i < 16; i++) sample(opm);                  // 立ち上がりが済むまで
}

// LFO の AM の値 (0 から 255 x AMD / 128) を出力から求める
int amOf(int32_t v) { return (1023 - abs(v) / 2) / 4; }

// ノイズの大きさは、減衰量 (TL は 1 で 8 段) を 10 ビットで反転して 2 倍したもの。符号だけがノイズで変わる
void testNoiseLevel() {
    printf("noise level is linear in the attenuation\n");
    for (int tl : {0, 1, 16, 64, 100}) {
        Opm opm;
        setupNoise(opm, 31, tl);
        int plus = 0, minus = 0, other = 0;
        const int32_t want = (1023 - tl * 8) * 2;
        for (int i = 0; i < 4000; i++) {
            const int32_t v = sample(opm);
            if (v == want) plus++;
            else if (v == -want) minus++;
            else other++;
        }
        CHECK_EQ(other, 0);
        CHECK_EQ(plus > 1500 && minus > 1500, true);
    }
}

// ノイズを作る 17 ビットのシフトレジスタは最長の周期 (2^17 - 1) を持ち、1 サンプルに 2 回進む。周期が奇数なので、
// サンプルで見た並びの周期も 131071 になる
void testNoisePeriod() {
    printf("noise sequence repeats after 2^17 - 1 samples\n");
    const int period = 131071, look = 400;
    static int8_t sign[131071 + 400];
    Opm opm;
    setupNoise(opm, 31);
    for (int i = 0; i < period + look; i++) sign[i] = sample(opm) > 0 ? 1 : 0;
    int differ = 0, ones = 0;
    for (int i = 0; i < look; i++) differ += sign[i] != sign[i + period];
    for (int i = 0; i < period; i++) ones += sign[i];
    CHECK_EQ(differ, 0);
    CHECK_EQ(abs(ones * 2 - period), 1); // 最長の系列では、1 と 0 の数の差が 1
}

// NFRQ が小さいほど、値を取り出す間隔が長い: 32 x (32 - NFRQ) クロック = (32 - NFRQ) / 2 サンプル
void testNoiseRate() {
    printf("noise frequency register\n");
    for (int nfrq : {0, 16, 24, 30}) {
        Opm opm;
        setupNoise(opm, nfrq);
        const int hold = (32 - nfrq) / 2;
        int last = -1, changes = 0, bad = 0;
        bool before = sample(opm) > 0;
        for (int i = 0; i < 40000; i++) {
            const bool now = sample(opm) > 0;
            if (now != before) {
                if (last >= 0 && (i - last) % hold) bad++; // 変わるのは、取り出す間隔の倍数のところだけ
                last = i;
                changes++;
            }
            before = now;
        }
        CHECK_EQ(bad, 0);
        const int slots = 40000 / hold;
        CHECK_EQ(changes > slots * 2 / 5 && changes < slots * 3 / 5, true); // 半分ほどの所で変わる
    }
}

// LFO の 1 周は 2^30 / ((16 + LFRQ の下位 4 ビット) << 上位 4 ビット) サンプル。のこぎり波の AM は 1 周で 1 回跳ね上がる
void testLfoRate() {
    printf("lfo frequency\n");
    for (int lfrq : {0xff, 0xf0, 0xe5}) {
        Opm opm;
        w(opm, 0x18, lfrq);
        w(opm, 0x19, 127); // AMD
        w(opm, 0x1b, 0);   // のこぎり波
        w(opm, 0x3f, 0x03);
        w(opm, 0xbf, 0x80); // C2 に AM をかける
        setupNoise(opm, 31);
        const double want = 1073741824.0 / ((16 + (lfrq & 15)) << (lfrq >> 4));
        int before = amOf(sample(opm)), first = -1, last = -1, laps = 0;
        for (int i = 0; i < (int)(want * 12); i++) {
            const int now = amOf(sample(opm));
            if (now > before + 100) {
                if (first < 0) first = i;
                else laps++;
                last = i;
            }
            before = now;
        }
        CHECK_EQ(laps >= 10, true);
        const double got = (double)(last - first) / laps;
        CHECK_EQ(got > want - 1 && got < want + 1, true);
    }
}

// 1 周の AM の形。のこぎり波は 255 から 0 へ下がり、矩形波は前の半周が 255、後が 0、三角波は 254 から 0 へ下がって
// 254 へ戻る (偶数だけ)。出力は AMD / 128 倍 (切り捨て)
void testLfoAmShape() {
    printf("lfo am waveforms\n");
    const int amd = 127;
    for (int wave = 0; wave < 3; wave++) {
        Opm opm;
        w(opm, 0x01, 0x02); // LFO を先頭で止める
        w(opm, 0x18, 0xc0); // 1 段 (1 周の 1/256) が 64 サンプル
        w(opm, 0x19, amd);
        w(opm, 0x1b, wave);
        w(opm, 0x3f, 0x03);
        w(opm, 0xbf, 0x80);
        setupNoise(opm, 31);
        auto expected = [&](int pos) {
            const int am = wave == 0 ? 255 - pos : wave == 1 ? (pos < 128 ? 255 : 0) : pos < 128 ? 254 - 2 * pos : 2 * pos - 256;
            return am * amd / 128;
        };
        // $01 の bit1 が 1 の間は、LFO は先頭の値のまま
        for (int i = 0; i < 1000; i++) sample(opm);
        CHECK_EQ(amOf(sample(opm)), expected(0));
        w(opm, 0x01, 0x00);
        int bad = 0;
        for (int i = 1; i <= 256 * 64 * 2; i++) {
            const int32_t v = sample(opm);
            if (i % 64 != 32) continue; // 段の真ん中で見る
            const int want = expected(i / 64 & 255);
            if (amOf(v) != want) bad++;
        }
        CHECK_EQ(bad, 0);
    }
}

// 0 を負から正へ横切る間隔から周波数 (Hz) を求める
double frequency(Opm& opm, int samples) {
    int first = -1, last = -1, count = 0;
    int32_t before = sample(opm);
    for (int i = 1; i < samples; i++) {
        const int32_t now = sample(opm);
        if (before < 0 && now >= 0) {
            if (first < 0) first = i;
            last = i;
            count++;
        }
        before = now;
    }
    return count > 1 ? (count - 1) * 62500.0 / (last - first) : 0;
}

// PM の向き: のこぎり波は前の半周が高く後の半周が低い。矩形波も同じ。三角波は 0 から上がって下がり、後の半周は負の側へ振れる。
// PMD = 0 なら揺れない
void testLfoPmShape() {
    printf("lfo pm waveforms\n");
    for (int wave = 0; wave < 3; wave++) {
        for (int pmd : {0, 127}) {
            Opm opm;
            w(opm, 0x01, 0x02);
            w(opm, 0x18, 0x90); // 1 周 131072 サンプル
            w(opm, 0x19, 0x80 | pmd);
            w(opm, 0x1b, wave);
            w(opm, 0x20, 0xc7);
            w(opm, 0x28, 0x5a);
            w(opm, 0x38, 0x60); // PMS = 6
            for (int s = 0; s < 4; s++) w(opm, 0x60 + 8 * s, s == 3 ? 0 : 127);
            w(opm, 0x58, 1);
            w(opm, 0x98, 31);
            w(opm, 0x08, 0x40);
            double base = frequency(opm, 16384); // 止めている間 (先頭)
            w(opm, 0x01, 0x00);
            double f[8]; // 1 周を 8 つに分けたそれぞれの平均の周波数
            for (double& x : f) x = frequency(opm, 16384);
            if (!pmd) {
                for (double x : f) CHECK_EQ(x > base * 0.998 && x < base * 1.002, true);
                continue;
            }
            CHECK_EQ(f[1] > f[6] * 1.05, true);
            if (wave == 0) {
                CHECK_EQ(f[0] < f[1] && f[1] < f[2] && f[2] < f[3], true);
                CHECK_EQ(f[4] < f[5] && f[5] < f[6] && f[6] < f[7], true);
                CHECK_EQ(f[3] > f[4] * 1.05, true);
            } else if (wave == 1) {
                for (int i = 1; i < 4; i++) CHECK_EQ(f[i] > f[0] * 0.998 && f[i] < f[0] * 1.002, true);
                for (int i = 5; i < 8; i++) CHECK_EQ(f[i] > f[4] * 0.998 && f[i] < f[4] * 1.002, true);
            } else {
                CHECK_EQ(f[0] < f[1] && f[2] > f[3], true);
                CHECK_EQ(f[4] > f[5] && f[6] < f[7], true);
            }
        }
    }
}

// ノイズの波形では、LFO の段が進むときに値が変わり、段の間は同じ値のまま。段が進めば、いろいろな値になる
void testLfoNoiseWave() {
    printf("lfo noise waveform holds for one step\n");
    Opm opm;
    w(opm, 0x01, 0x02);
    w(opm, 0x18, 0xc0); // 1 段が 64 サンプル
    w(opm, 0x19, 127);
    w(opm, 0x1b, 3);
    w(opm, 0x3f, 0x03);
    w(opm, 0xbf, 0x80);
    setupNoise(opm, 31);
    w(opm, 0x01, 0x00);
    bool seen[256] = {};
    int kinds = 0, changes = 0, off = 0, last = -1, before = amOf(sample(opm));
    for (int i = 0; i < 64 * 256; i++) {
        const int now = amOf(sample(opm));
        if (now != before) {
            if (last >= 0 && (i - last) % 64) off++;
            last = i;
            changes++;
        }
        before = now;
        if (now >= 0 && now < 256 && !seen[now]) {
            seen[now] = true;
            kinds++;
        }
    }
    CHECK_EQ(off, 0);
    CHECK_EQ(changes > 230, true);
    CHECK_EQ(kinds > 80, true);
}

// 途中で AMD を書き直すと、次のサンプルから新しい深さになる (LFO の段が進むのを待たない)
void testDepthWrite() {
    printf("lfo depth takes effect on the next sample\n");
    Opm opm;
    w(opm, 0x01, 0x02);
    w(opm, 0x18, 0x00); // 段がほとんど進まない
    w(opm, 0x1b, 1);    // 矩形波 (先頭は 255)
    w(opm, 0x3f, 0x03);
    w(opm, 0xbf, 0x80);
    setupNoise(opm, 31);
    w(opm, 0x01, 0x00);
    for (int amd : {127, 64, 1, 0, 100}) {
        w(opm, 0x19, amd);
        CHECK_EQ(amOf(sample(opm)), 255 * amd / 128);
    }
    w(opm, 0x1b, 0); // 波形を変えたときも同じ (のこぎり波の先頭も 255)
    CHECK_EQ(amOf(sample(opm)), 255 * 100 / 128);
}

// ノイズの波形の値は、段の途中で AMD や波形を書き直しても変わらない。ほかの波形の間に段が進んでも取り直している
void testLfoNoiseKept() {
    printf("lfo noise value survives register writes\n");
    Opm opm, same;
    for (Opm* o : {&opm, &same}) {
        w(*o, 0x01, 0x02);
        w(*o, 0x18, 0xc0); // 1 段が 64 サンプル
        w(*o, 0x19, 127);
        w(*o, 0x1b, 3);
        w(*o, 0x3f, 0x03);
        w(*o, 0xbf, 0x80);
        setupNoise(*o, 31);
        w(*o, 0x01, 0x00);
    }
    int bad = 0;
    for (int i = 0; i < 64 * 40; i++) {
        // 片方だけ、段の途中から次の段の途中までのこぎり波にして戻す
        if (i % 128 == 40) w(opm, 0x1b, 0);
        if (i % 128 == 90) w(opm, 0x1b, 3);
        if (i % 128 == 95) w(opm, 0x19, 127);
        const int a = amOf(sample(opm)), b = amOf(sample(same));
        if ((i % 128 < 40 || i % 128 >= 90) && a != b) bad++;
    }
    CHECK_EQ(bad, 0);
}

// $01 の bit1 で途中の段から先頭に戻ると、ノイズの波形の値を取り直し、止めている間は変えない (pix68k の決めごと。#639)。
// はじめから先頭にいたときは、段が変わらないので取り直さない
void testLfoNoiseReset() {
    printf("lfo noise value on reset\n");
    int changed = 0, moved = 0, movedAtTop = 0;
    for (int k = 0; k < 64; k++) {
        Opm opm;
        w(opm, 0x01, 0x02);
        w(opm, 0x18, 0xc0); // 1 段が 64 サンプル
        w(opm, 0x19, 127);
        w(opm, 0x1b, 3);
        w(opm, 0x3f, 0x03);
        w(opm, 0xbf, 0x80);
        setupNoise(opm, 31);
        w(opm, 0x01, 0x00);
        const int top = amOf(sample(opm));
        for (int i = 0; i < 10; i++) sample(opm); // まだ先頭の段
        w(opm, 0x01, 0x02);
        for (int i = 0; i < 100; i++) movedAtTop += amOf(sample(opm)) != top;
        w(opm, 0x01, 0x00);
        for (int i = 0; i < 64 * 3 + 20 + k; i++) sample(opm); // 段 3 か 4 の途中
        const int before = amOf(sample(opm));
        w(opm, 0x01, 0x02);
        const int held = amOf(sample(opm));
        changed += held != before;
        for (int i = 0; i < 200; i++) moved += amOf(sample(opm)) != held;
    }
    CHECK_EQ(changed > 48, true); // 取り直した値が、たまたま前と同じこともある
    CHECK_EQ(moved, 0);
    CHECK_EQ(movedAtTop, 0);
}

// PM の値を、1 周の 256 段すべてで ymfm の opm_registers::opm_registers() の表と比べる。
// PMS = 7 では音程が PM の値 x 4 (半音の 1/64 単位) だけずれる。同じ音程を KC と KF で直に指定した LFO なしの音と、
// キーオンから同じ波形になることを見る (PMD = 127 なので、値は 127 / 128 倍を切り捨てたもの)
void testLfoPmValues() {
    printf("lfo pm value at every step\n");
    // 音程 pitch (半音の 1/64 単位。1 オクターブが 768) の KC と KF
    auto setPitch = [](Opm& o, int pitch) {
        const int note = pitch % 768 / 64;
        w(o, 0x28, (pitch / 768) << 4 | (note + note / 3)); // 音名は 3 つごとに 1 つ飛ぶ
        w(o, 0x30, (pitch % 64) << 2);
    };
    auto setVoice = [](Opm& o) {
        w(o, 0x20, 0xc7);
        for (int s = 0; s < 4; s++) w(o, 0x60 + 8 * s, s == 3 ? 0 : 127);
        w(o, 0x58, 1);
        w(o, 0x98, 31);
    };
    const int center = 5 * 768 + 6 * 64;
    for (int wave = 0; wave < 3; wave++) {
        Opm opm;
        setVoice(opm);
        setPitch(opm, center);
        w(opm, 0x38, 0x70); // PMS = 7
        w(opm, 0x19, 0x80 | 127);
        w(opm, 0x1b, wave);
        w(opm, 0x01, 0x02);
        w(opm, 0x18, 0xc0); // 1 段が 64 サンプル
        sample(opm);
        w(opm, 0x01, 0x00);
        int bad = 0;
        for (int p = 0; p < 256; p++) {
            w(opm, 0x18, 0x00); // 段 p の始めで、ほとんど進まないようにする
            const uint8_t am = (uint8_t)(wave == 1 ? (p & 0x80 ? 0 : 0xff) : p & 0x80 ? p << 1 : (p ^ 0xff) << 1);
            const uint8_t pm = (uint8_t)(wave == 0 ? p : wave == 1 ? am ^ 0x80 : p & 0x40 ? am : ~am);
            Opm still;
            setVoice(still);
            setPitch(still, center + ((int8_t)pm * 127 >> 7) * 4);
            w(opm, 0x08, 0x00);
            w(opm, 0x08, 0x40);
            w(still, 0x08, 0x40);
            bool same = true;
            for (int i = 0; i < 600; i++) same &= sample(opm) == sample(still);
            if (!same) bad++;
            w(opm, 0x01, 0x02); // 数え方の端数が残らないよう、先頭から次の段まで進め直す
            sample(opm);
            w(opm, 0x01, 0x00);
            w(opm, 0x18, 0xc0);
            for (int i = 0; i < 64 * (p + 1); i++) sample(opm);
        }
        CHECK_EQ(bad, 0);
    }
}

// ノイズの波形の値そのもの。ymfm の clock_noise_and_lfo() と同じシフトレジスタ (1 サンプルに 2 回進む) を別に動かし、
// 段が進んだときの値が、1 つ前のサンプルのあとのビット 17 から 24 (先に出たビットほど上) であることを見る
void testLfoNoiseValues() {
    printf("lfo noise value comes from the noise shift register\n");
    Opm opm;
    w(opm, 0x01, 0x02);
    w(opm, 0x18, 0xc0); // 1 段が 64 サンプル
    w(opm, 0x19, 127);
    w(opm, 0x1b, 3);
    w(opm, 0x3f, 0x03);
    w(opm, 0xbf, 0x80);
    uint32_t bits = 1;
    auto shift = [&] {
        for (int i = 0; i < 2; i++) {
            bits <<= 1;
            bits |= (bits >> 17 ^ bits >> 14 ^ 1) & 1;
        }
    };
    setupNoise(opm, 31);
    for (int i = 0; i < 16; i++) shift(); // setupNoise() が進めたサンプル
    w(opm, 0x01, 0x00);
    int bad = 0, value = 0;
    for (int i = 1; i <= 64 * 300; i++) {
        if (i % 64 == 0) value = bits >> 17 & 0xff;
        shift();
        if (amOf(sample(opm)) != value * 127 / 128) bad++;
    }
    CHECK_EQ(bad, 0);
}

} // namespace

int main() {
    testNoiseLevel();
    testNoisePeriod();
    testNoiseRate();
    testLfoRate();
    testLfoAmShape();
    testLfoPmShape();
    testLfoNoiseWave();
    testDepthWrite();
    testLfoNoiseKept();
    testLfoNoiseReset();
    testLfoPmValues();
    testLfoNoiseValues();
    return finish();
}
