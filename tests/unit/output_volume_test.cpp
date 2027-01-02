// 出力先の音量 (platform/output_volume.h。#805) の試験: volume.txt の読み書き、ホットキーでの変わり方、保存する時機、
// USB の機器に送る値と計算で下げる分、音に掛ける倍率
#include "platform/output_volume.h"

#include <cmath>
#include <string>

#include "test_check.h"

using namespace platform;

namespace {

#define CHECK(c) CHECK_EQ((bool)(c), true)
const int OFF = Settings::VOLUME_OFF;

std::string text(const OutputVolumeTable& t) {
    char b[OutputVolumeTable::TEXT_MAX];
    return std::string(b, t.format(b));
}
void load(OutputVolumeTable& t, const std::string& s) { t.load(s.data(), s.size()); }

void testTable() {
    printf("table\n");
    OutputVolumeTable t;
    load(t, "# comment\r\nusb-0d8c:0014=-30\r\n hdmi = -6 \n\npwm=0\n"
            "i2s=-51\nbad key=-4\nUSB-1=-4\nnull=1\na=-\nb=\nc=--4\nd=-4x\ne=-100\nf\n=-4\n0123456789abcdef=-2\ntail=-8\ncut=-3");
    CHECK_EQ(t.get("usb-0d8c:0014", 7), -30);
    CHECK_EQ(t.get("hdmi", 7), -6);
    CHECK_EQ(t.get("pwm", 7), 0);
    CHECK_EQ(t.get("tail", 7), -8);
    CHECK_EQ(t.get("cut", 7), 7); // 改行がない: -30 の書きかけかもしれない
    for (const char* k : {"i2s", "bad key", "USB-1", "null", "a", "b", "c", "d", "e", "f", "", "0123456789abcdef"}) CHECK_EQ(t.get(k, 7), 7);
    t.set("i2s", -51);
    t.set("i2s", 1);
    CHECK_EQ(t.get("i2s", 7), 7);
    OutputVolumeTable u;
    load(u, text(t));
    CHECK(u == t);
    CHECK(text(u) == text(t));
    u.set("pwm", -2);
    CHECK(!(u == t));
    u.set("pwm", 0); // 元に戻せば、順が替わっていても同じ
    CHECK(u == t);
    // 一杯なら、変えてからいちばん長くたったものを捨てる。長さは TEXT_MAX に収まる
    OutputVolumeTable full;
    const auto key = [](int i) { return "usb-ffff:ffff-" + std::string(1, (char)('a' + i)); };
    for (int i = 0; i < OutputVolumeTable::MAX; i++) full.set(key(i).c_str(), -50);
    CHECK(text(full).size() <= OutputVolumeTable::TEXT_MAX);
    full.set(key(0).c_str(), -48);
    full.set("hdmi", -10);
    CHECK_EQ(full.get(key(0).c_str(), 7), -48);
    CHECK_EQ(full.get(key(1).c_str(), 7), 7);
    CHECK_EQ(full.get("hdmi", 7), -10);
    // 壊れた中身
    uint32_t seed = 805;
    for (int round = 0; round < 3000; round++) {
        std::string s = text(t);
        for (int k = 0; k < 4; k++) {
            seed = seed * 1103515245u + 12345u;
            s[(seed >> 8) % s.size()] = (char)(seed >> 24);
        }
        s.resize((seed >> 12) % (s.size() + 1));
        OutputVolumeTable b;
        load(b, s);
        const int v = b.get("hdmi", 0);
        CHECK(v <= 0 && v >= OUTPUT_MIN_DB);
    }
}

VolumeKeyRepeat::Action act(int n, bool mute = false) {
    VolumeKeyRepeat::Action a;
    a.steps = n;
    a.mute = mute;
    return a;
}

void testKeys() {
    printf("keys\n");
    OutputVolume v;
    v.apply(act(-1), 0); // 出力先がない
    CHECK(!v.selected() && !v.saveDue(99999));
    v.select("hdmi", false);
    CHECK_EQ(v.shown(), 0);
    v.apply(act(1), 0);
    CHECK_EQ(v.shown(), 0);
    CHECK(!v.saveDue(99999)); // 変わっていない
    v.apply(act(-2), 0);
    CHECK_EQ(v.shown(), -4);
    // 消音と戻し。下げても消音のまま、上げると元の音量から
    v.apply(act(0, true), 0);
    CHECK_EQ(v.shown(), OFF);
    CHECK_EQ(v.level(), -4);
    v.apply(act(-1), 0);
    CHECK_EQ(v.shown(), OFF);
    v.apply(act(0, true), 0);
    CHECK_EQ(v.shown(), -4);
    v.apply(act(0, true), 0);
    v.apply(act(1), 0);
    CHECK_EQ(v.shown(), -2);
    // いちばん下と、その下
    v.apply(act(-24), 0);
    CHECK_EQ(v.shown(), -50);
    v.apply(act(-1), 0);
    CHECK_EQ(v.shown(), OFF);
    CHECK_EQ(v.levelOf("hdmi", false), -50);
    v.apply(act(1), 0);
    CHECK_EQ(v.shown(), -48);
    v.apply(act(-5), 0);
    CHECK_EQ(v.shown(), OFF);
    v.apply(act(0, true), 0);
    CHECK_EQ(v.shown(), -50);
    // 手で書いた半端な値でも、-50 で一度止まる
    OutputVolume odd;
    odd.load("hdmi=-49\n", 9, 0);
    odd.select("hdmi", false);
    odd.apply(act(-1), 0);
    CHECK_EQ(odd.shown(), -50);
    // 出力先ごとに別。消音は続ける。内蔵のスピーカーは小さい音から
    v.select("usb-0d8c:0014", true);
    CHECK_EQ(v.shown(), -30);
    v.apply(act(0, true), 0);
    v.select("hdmi", false);
    CHECK_EQ(v.shown(), OFF);
    CHECK_EQ(v.level(), -50);
    v.select("", false);
    CHECK(!v.selected());
}

void testSave() {
    printf("save\n");
    OutputVolume v;
    char b[OutputVolumeTable::TEXT_MAX];
    v.load("hdmi=-10\n", 9, 0);
    v.select("hdmi", false);
    CHECK_EQ(v.takeSave(b), (size_t)0);
    const uint32_t t = 0xfffffff0u; // 時計が一周するところ
    v.apply(act(-1), t);
    v.apply(act(-1), t + 2000);
    CHECK(!v.saveDue(t + 4999));
    CHECK(v.saveDue(t + 5000));
    size_t n = v.takeSave(b);
    CHECK(std::string(b, n).find("\nhdmi=-14\n") != std::string::npos);
    CHECK(!v.saveDue(t + 9000));
    CHECK(v.takeSave(b) != 0); // 書けなかったら、再起動の前にもう一度
    v.saved();
    CHECK_EQ(v.takeSave(b), (size_t)0);
    // 消音は保存しない。元に戻したときも書かない
    v.apply(act(0, true), t);
    CHECK(!v.saveDue(t + 9000));
    v.apply(act(1), t);
    v.apply(act(-1), t);
    CHECK(v.saveDue(t + 3000));
    CHECK_EQ(v.takeSave(b), (size_t)0);
    // 書けたか分からなければ、元の音量に戻しても書く
    v.apply(act(-1), t);
    CHECK(v.takeSave(b) != 0);
    v.saveFailed();
    v.apply(act(1), t);
    CHECK(v.takeSave(b) != 0);
    v.saved();
    CHECK_EQ(v.takeSave(b), (size_t)0);
    // 読めなかった: 変えた分を、あとで読めたファイルに合わせる。ほかの出力先は消さない
    OutputVolume u;
    u.loadFailed();
    u.select("hdmi", false);
    CHECK(!u.loaded());
    u.apply(act(-1), t);
    u.select("usb-0d8c:0014", true);
    CHECK_EQ(u.shown(), -30); // 内蔵のスピーカーは、読めなくても小さい音から
    const char file[] = "usb-1234:5678=-20\nhdmi=-10\nusb-0d8c:0014=-44\n";
    CHECK(u.saveDue(t + 3000));
    CHECK(u.takeSave(b) != 0); // 保存の前の読み直しも失敗した
    u.loadFailed();
    CHECK(!u.saveDue(t + 9000));
    OutputVolume gone = u;
    u.load(file, sizeof file - 1, t + 10000);
    CHECK(u.loaded());
    CHECK(u.saveDue(t + 10000)); // 変えた分を、あとで読めたときに保存する
    gone.noFile(t + 10000);
    CHECK(gone.loaded() && gone.saveDue(t + 10000));
    OutputVolume same; // 変えていなければ、読めても書かない
    same.loadFailed();
    same.load(file, sizeof file - 1, t);
    CHECK(!same.saveDue(t + 9000));
    CHECK_EQ(u.shown(), -44); // まだ変えていなければ、ファイルの値
    CHECK_EQ(u.levelOf("hdmi", false), -2);
    CHECK_EQ(u.levelOf("usb-1234:5678", false), -20);
    n = u.takeSave(b);
    CHECK(std::string(b, n).find("\nusb-1234:5678=-20\n") != std::string::npos);
    CHECK(std::string(b, n).find("\nhdmi=-2\n") != std::string::npos);
    // 変えていない出力先の初期値は書かない
    v.select("usb-0d8c:0014", true);
    CHECK_EQ(v.takeSave(b), (size_t)0);
}

DeviceVolumeRange range(int lo, int hi, int res) {
    DeviceVolumeRange r;
    r.lo = lo;
    r.hi = hi;
    r.res = res;
    return r;
}

void testDevice() {
    printf("device\n");
    // Argon ONE UP の内蔵の機器: 左右、-37〜0 dB、1 dB ずつ
    DeviceVolume d;
    for (const uint16_t c : {0x201, 0x202}) d.add(c, range(-37 * 256, 0, 256));
    d.set(-30);
    CHECK_EQ(d.next(), 0);
    CHECK_EQ(d.value(), -30 * 256);
    CHECK_EQ(d.soft(0), 0);
    d.done(0, d.value());
    CHECK_EQ(d.next(), 1);
    CHECK_EQ(d.control(1), 0x202);
    d.set(-34); // 右に送る前に、続けて押された: 左から送り直し、どちらも最後の値になる
    int sent = 0;
    for (int i; (i = d.next()) >= 0; sent++) d.done(i, d.value());
    CHECK_EQ(sent, 2);
    CHECK_EQ(d.value(), -34 * 256);
    d.set(-50);
    CHECK_EQ(d.value(), -37 * 256);
    CHECK_EQ(d.soft(0), -13 * 256);
    for (int i; (i = d.next()) >= 0;) d.done(i, d.value());
    d.set(-40); // 機器の値は変わらない
    CHECK_EQ(d.next(), -1);
    CHECK_EQ(d.soft(0), -3 * 256);
    // 断られた: 最後に送れた値から、計算で下げる。上げるほうは、そこまで
    d.set(-36);
    d.refuse();
    CHECK_EQ(d.next(), -1);
    CHECK_EQ(d.soft(0), 0);
    d.set(-44);
    CHECK_EQ(d.soft(0), -7 * 256);

    // どの範囲と刻みでも、機器は範囲と刻みを守り、合計はほしい音量
    const DeviceVolumeRange ranges[] = {range(-37 * 256, 0, 256),  range(-127 * 256, 0, 128), range(-60 * 256, 6 * 256, 768),
                                        range(-90 * 256, -5 * 256, 1), range(-32768, 0, 0),   range(-25 * 256 - 77, 0, 400)};
    for (const DeviceVolumeRange& r : ranges) {
        DeviceVolume e;
        e.add(0x200, r);
        CHECK(e.usable());
        for (int dB = 0; dB >= OUTPUT_MIN_DB; dB--) {
            e.set(dB);
            const int res = r.res ? r.res : 256;
            CHECK(e.value() >= r.lo && e.value() <= r.top());
            CHECK(e.value() == r.top() || (e.value() - r.lo) % res == 0);
            CHECK_EQ(e.value() + e.soft(0), r.top() + dB * 256);
            if (r.top() + dB * 256 >= r.lo) CHECK(e.soft(0) > -res);
        }
    }
    // 音量がない、動かない、左右で範囲が違う: 計算だけ
    DeviceVolume none, fixed, differ;
    fixed.add(0x200, range(0, 0, 0));
    differ.add(0x201, range(-10 * 256, 0, 256));
    differ.add(0x202, range(-20 * 256, 0, 256));
    for (DeviceVolume* e : {&none, &fixed, &differ}) {
        e->set(-12);
        CHECK(!e->usable());
        CHECK_EQ(e->next(), -1);
        for (int i = 0; i < 2; i++) CHECK_EQ(e->soft(i), -12 * 256);
        // 0 dB を送る。送れても送れなくても、計算で下げる分は同じ
        for (int i = 0; i < e->channels(); i++) {
            CHECK(e->needsZero(i));
            CHECK_EQ(e->zero(i), 0);
            e->done(i, e->zero(i));
            CHECK(!e->needsZero(i));
            for (int k = 0; k < 2; k++) CHECK_EQ(e->soft(k), -12 * 256);
        }
    }
    CHECK_EQ(differ.channels(), 2);
    // 左だけ送れて右が断られた: 左も計算で下げて、左右をそろえる
    DeviceVolume half;
    for (const uint16_t c : {0x201, 0x202}) half.add(c, range(-37 * 256, 0, 256));
    half.set(-10);
    CHECK(!half.needsZero(0));
    for (int i; (i = half.next()) >= 0;) half.done(i, half.value());
    half.set(-6);
    half.done(0, half.value());
    half.refuse();
    CHECK_EQ(half.soft(0), -4 * 256); // 左は -6、右は -10 のまま。-10 にそろえる
    CHECK_EQ(half.soft(1), 0);
    half.set(-20);
    CHECK_EQ(half.soft(0), -14 * 256);
    CHECK_EQ(half.soft(1), -10 * 256);
    // 答えがなかった: どちらの値になっていても、ほしい音量より大きくならない
    for (const int to : {-4, -20}) {
        DeviceVolume lost;
        lost.add(0x200, range(-37 * 256, 0, 256));
        lost.set(-10);
        lost.done(0, lost.value());
        lost.set(to);
        lost.timedOut(0, lost.value());
        CHECK(!lost.usable());
        for (int want = 0; want >= OUTPUT_MIN_DB; want -= 2) {
            lost.set(want);
            for (const int device : {-10, to}) CHECK(device * 256 + lost.soft(0) <= (want > -4 ? -4 : want) * 256);
        }
        lost.set(-30);
        CHECK_EQ(lost.soft(0), to == -4 ? -26 * 256 : -20 * 256);
    }
    // 始めるときに右が断られたら、左を 0 dB に戻す。それも送れなければ、右を 0 dB とみなして計算でそろえる
    DeviceVolume start;
    for (const uint16_t c : {0x201, 0x202}) start.add(c, range(-37 * 256, 0, 256));
    start.set(-10);
    start.done(0, start.value());
    start.refuse();
    CHECK(start.needsZero(0) && start.needsZero(1));
    CHECK_EQ(start.soft(0), 0);
    CHECK_EQ(start.soft(1), -10 * 256);
    start.done(0, start.zero(0));
    for (int i = 0; i < 2; i++) CHECK_EQ(start.soft(i), -10 * 256);
    // 1 度も送れなかった
    DeviceVolume never;
    never.add(0x200, range(-20 * 256, 0, 256));
    never.set(-6);
    never.refuse();
    CHECK_EQ(never.soft(0), -6 * 256);
    never.reset();
    never.add(0x200, range(-20 * 256, 0, 256));
    CHECK(never.usable());
}

struct Tone : AudioSource {
    void readAudio(int16_t* out, int frames) override {
        for (int i = 0; i < frames; i++) out[2 * i] = 32767, out[2 * i + 1] = -32768;
    }
};

void testGain() {
    printf("gain\n");
    CHECK_EQ(volumeGain16(0), 65536u);
    for (int v = -1; v >= OUTPUT_MIN_DB * 256; v--) {
        CHECK(volumeGain16(v) <= volumeGain16(v + 1));
        const double want = 65536 * std::pow(10, v / 256.0 / 20);
        CHECK(std::fabs(volumeGain16(v) - want) < want * 0.006 + 1);
    }
    Tone tone;
    VolumeSource s;
    s.setSource(&tone);
    int16_t b[2 * 1000];
    s.readAudio(b, 1000);
    CHECK_EQ(b[0], 32767);
    CHECK_EQ(b[1999], -32768);
    s.setGain(0); // 10ms かけて 0 に
    s.readAudio(b, 1000);
    CHECK(b[0] > 32000);
    for (int i = 1; i < 1000; i++) {
        CHECK(b[2 * i] <= b[2 * i - 2] && b[2 * i - 2] - b[2 * i] < 100);
        CHECK(b[2 * i + 1] >= b[2 * i - 1]);
    }
    CHECK_EQ(b[2 * 480], 0);
    s.setGain(65536);
    s.readAudio(b, 1000);
    CHECK(b[0] < 200);
    CHECK_EQ(b[2 * 480], 32767);
    s.jump(volumeGain16(-20 * 256));
    s.readAudio(b, 1);
    CHECK_EQ(b[0], 3277);
    s.jump(65536, 0); // 左右で別
    s.readAudio(b, 10);
    CHECK_EQ(b[18], 32767);
    CHECK_EQ(b[19], 0);
    s.setGain(0, 65536);
    s.readAudio(b, 1000);
    CHECK_EQ(b[1998], 0);
    CHECK_EQ(b[1999], -32768);
}

} // namespace

int main() {
    testTable();
    testKeys();
    testSave();
    testDevice();
    testGain();
    return finish();
}
