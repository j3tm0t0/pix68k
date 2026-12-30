// Pi 5: HDMI0 の周期を、動いている最中に変える (hdmi_rate=auto。使う側は hdmi_rate.cpp)。
// レジスタの読み書きと時刻は Hw に頼むので、ホストでも試せる (tests/unit/hdmi_period_pi5_test.cpp)。Hw に要るもの:
//   uint32_t read(uint64_t at);  void write(uint64_t at, uint32_t v);  uint64_t nowUs();
//
// 番地と役目は、公開の資料にないので、2026-12-28 と 29 に自分で実機を読み、書いて決めた (GPL のドライバのソースは見ていない)。
//   観測 A: Pi 5 8GB (チップの版 C1、Linux。書かない) で 38 のモードを出させて読んだ値 (うち 10 は、この機能で使う 1080p と 720p の
//           49〜62.5Hz)。下の番地は、どれもこの版で見つけた
//   観測 B: Pi 5 1GB (チップの版 D0) で、ファームウェアの 1080p の状態を読み、書いて試した結果
//   観測 C: 観測 A と同じ版 (C1) で、観測 B で決めた手順のまま書いて試した結果。ファームウェアの 1080p の状態は、下の番地では B と
//           同じ値だった。50.00、53.12、55.46、61.46Hz に 38 回切り替え、どれも測った周期が合い、画面にも映った
// レジスタの名前は公開されていないので、役目で名前を付けた
#pragma once
#include <stdint.h>

#include "platform/hdmi_rate.h"

namespace platform {
namespace hdmi_pi5 {

constexpr uint64_t kClockFactor = 0x107c702018; // 観測 A、B: 下 29 ビットが倍率 (hdmiClockFactorFor())、bit 31 は 1
constexpr uint32_t kClockFactorOn = 0x80000000u, kClockFactorMask = 0x1fffffffu;
constexpr uint64_t kClockDivider = 0x107c701d2c; // 下 5 ビットが分周 (観測 A では 5〜16)
// タイミングを動かす桁。観測 B: 0 を書くと、帰線の中で行の数えが止まる。3 を書くと 1 行目から動く
// ほかの桁は変えない: 観測 A では bit 29 も 1 (0x20000003。38 モードで同じで、続けて読んでも動かない)、観測 B では 0。役目は分からない
constexpr uint64_t kRun = 0x107c410004;
constexpr uint32_t kRunOn = 3;
// 観測 A、B: 1 行ごとに 1 増える。bit 16 は絵の行を出している間だけ 1 で、そのとき下の 12 ビットは 1 から高さまで
constexpr uint64_t kLine = 0x107c701564;
constexpr uint32_t kLineActive = 1u << 16, kLineMask = 0xfff;
constexpr uint64_t kOutV = 0x107c410014;       // 前の帰線 << 16 | 同期 (行)
constexpr uint64_t kHeight = 0x107c410018;     // 後ろの帰線 << 16 | 絵の高さ
constexpr uint64_t kFramePeriod = 0x107c701578; // 観測 A、B: ハードウェアが測った 1 フレームの長さ (648MHz で数えた数)
constexpr uint64_t kFramePixels = 0x107c701580; // 観測 A、B: ハードウェアが数えた 1 フレームの画素の数
// HDMI の側のタイミング。観測 A、B: 前の帰線 << 16 | 同期の向き (bit 14、15) | 幅、後ろの帰線 << 16 | 同期
constexpr uint64_t kOutH1 = 0x107c7014ec, kOutH2 = 0x107c7014f0;

// 覚えて見張る設定。初めの 1 つだけを書き換える。残りは、クロックの分周と、タイミング、絵の大きさ
constexpr uint64_t kSetting[] = {
    kClockFactor, kClockDivider, 0x107c41000c, 0x107c410010, kOutV,        kHeight, kOutH1, kOutH2, 0x107c7014f4, 0x107c7014f8,
    0x107c701500, 0x107c701504,  0x107c7015e4, // 最後のものは観測 A: 340MHz を超えると bit 0 が立つ (スクランブル)
};
constexpr unsigned kSettings = sizeof kSetting / sizeof kSetting[0];

// 音の時計 (モニタが音のクロックを作り直すのに使う値)。観測 A: N の下 20 ビットと、CTS の 2 語が、HDMI の規格の式
// CTS = クロック x N / (128 x 音の周波数) に合う
constexpr uint64_t kAudioN = 0x107c7014d0;
constexpr uint64_t kAudioCts[2] = {0x107c7014d4, 0x107c7014d8};

// 使ってよいチップの版か (stepping は Circle の TSoCStepping の値)。書いて確かめた版だけ。ほかの版は、番地が同じかも分からない
constexpr bool chipSupported(unsigned stepping) {
    return stepping == 0x21     // C1: 観測 C
           || stepping == 0x30; // D0: 観測 B
}

// 口 port (0 が HDMI0、1 が HDMI1) に、画面のどの行を出しているか (hdmi_rate.cpp の ScanLinePi5())。
// 使えない口か版 (chipOk が false) なら、何も読まずに -1
template <class Hw> int scanLine(Hw& hw, unsigned port, bool chipOk) {
    if (port != 0 || !chipOk) return -1; // HDMI1 と、ほかの版のチップは確かめていない
    const uint32_t v = hw.read(kLine), n = v & kLineMask;
    if ((v & kLineActive) == 0) return (int)(hw.read(kHeight) & 0xffff);
    return n == 0 ? 0 : (int)n - 1;
}

// 音の時計を、1 フレームの画素の数と周期から決まるピクセルクロックに合わせる (hdmiCtsFor()。音は 48000Hz)。
// 画素の数か周期が 0 のとき、音を動かし始めていないとき、もう合わせてあるときは、何も書かない
template <class Hw> void syncAudio(Hw& hw, uint32_t totalPixels, uint32_t periodNs) {
    if (totalPixels == 0) return;
    const uint32_t n = hw.read(kAudioN) & 0xfffff; // 観測 B: 音を動かし始めるまで 0
    const uint32_t cts = hdmiCtsFor(totalPixels, periodNs, n, 48000);
    if (cts == 0) return;
    for (const uint64_t at : kAudioCts)
        if (hw.read(at) != cts) hw.write(at, cts);
}

} // namespace hdmi_pi5

template <class Hw> class HdmiPeriodPi5 {
public:
    enum Open { OPEN_OK, OPEN_NO_PORT, OPEN_NOT_HDMI0, OPEN_CHIP, OPEN_SETTING };
    // 1 回の書き込みの結果。CHANGED は、設定がほかから変えられていて、書くのをやめた
    enum Write { WRITE_OK, WRITE_RANGE, WRITE_NOT_STOPPED, WRITE_NO_PICTURE, WRITE_NO_RESTART, WRITE_CHANGED };
    enum Result { SWITCHED, RESTORED, NOT_RESTORED, CHANGED };
    struct Current {
        uint32_t periodNs, totalPixels; // 分からなければ 0
    };

    explicit HdmiPeriodPi5(Hw& hw) : hw_(hw) {}

    // 起動時の設定を覚える。何も書かない。display は画面を出している口の ID (2 が HDMI0、7 が HDMI1。確かめられなければ 0)。
    // OPEN_NO_PORT、OPEN_NOT_HDMI0、OPEN_CHIP のときは、レジスタを 1 つも読まない
    Open open(unsigned display, bool chipOk, unsigned width, unsigned height) {
        open_ = false;
        if (display == 0) return OPEN_NO_PORT;
        if (display != 2) return OPEN_NOT_HDMI0;
        if (!chipOk) return OPEN_CHIP;
        for (unsigned i = 0; i < hdmi_pi5::kSettings; i++) boot_[i] = hw_.read(hdmi_pi5::kSetting[i]);
        clock_ = boot_[0];
        // 知っている形か: 動いていて、大きさが合い、倍率と分周がふつうで、スクランブルしていない (340MHz 以下)
        if (!running() || (boot_[5] & 0xffff) != height || (boot_[6] & 0x3fff) != width ||
            (boot_[0] & ~hdmi_pi5::kClockFactorMask) != hdmi_pi5::kClockFactorOn || (boot_[1] & 31) == 0 || (boot_[12] & 1) != 0 ||
            totalPixels() == 0)
            return OPEN_SETTING;
        open_ = true;
        return OPEN_OK;
    }
    uint32_t boot(unsigned i) const { return boot_[i]; }

    // 起動時の周期 (測った値) を覚える
    void setBase(uint32_t periodNs) { base_ = period_ = periodNs; }
    uint32_t baseNs() const { return base_; }
    // いまの周期の記録。最後に書いたクロックの周期か、測って違っていれば測った周期
    uint32_t periodNs() const { return period_; }
    Write lastWrite() const { return lastWrite_; }

    // 設定が、覚えた値 (起動時か、最後にここで書いた値) のままで、動いているか。主ループの毎回呼ばれる
    bool kept() { return open_ && running() && same(); }

    // 周期 periodNs に切り替えられるか。確かめた範囲を外れる周期は false。何も読まず、書かない
    bool inRange(uint32_t periodNs) const {
        return periodNs >= kHdmiRateMinFrameNs && periodNs <= kHdmiRateMaxFrameNs && factorFor(periodNs) != 0;
    }

    // 周期を wantNs にして、測って確かめる。なっていなければ、起動時の設定に戻して、また測る。
    // measure(ns) は、周期が ns になったはずのときに呼ぶ。測った周期 (ns。測れなければ 0) を返す。
    //   SWITCHED      wantNs になった
    //   RESTORED      起動時の設定に戻した。周期が起動時の値なのを測って確かめた
    //   NOT_RESTORED  どちらも確かめられなかった (measuredNs() が測った周期。測れなければ 0)
    //   CHANGED       途中で、設定がほかから変えられた。そこからは何も書いていない。使う側は follow() を呼び、もう切り替えない
    template <class Measure> Result change(uint32_t wantNs, Measure&& measure) {
        wroteClock_ = 0;
        firstWrite_ = write(wantNs);
        // 書いていれば、書いた語 (起動時の設定に戻す前の値)
        if (wroteAny_) wroteClock_ = clock_;
        if (firstWrite_ == WRITE_CHANGED) return CHANGED;
        firstNs_ = measured_ = measure(wantNs);
        if (!kept()) return CHANGED; // 測っている間に変えられたなら、測った周期も使わない
        if (firstWrite_ == WRITE_OK && isAt(wantNs)) return SWITCHED;
        const Write back = write(base_);
        if (back == WRITE_CHANGED) return CHANGED;
        measured_ = measure(base_);
        if (!kept()) return CHANGED;
        if (back == WRITE_OK && isAt(base_)) return RESTORED;
        if (measured_ != 0) period_ = measured_; // 書いた値でなく、測った値に合わせる
        return NOT_RESTORED;
    }
    // change() の書き込みの手順の結果と、測った周期が合っていたかは別のもの (手順が時間切れでも、周期は合っていることがある)
    Write firstWrite() const { return firstWrite_; } // change() の、wantNs にする書き込みの結果
    uint32_t firstNs() const { return firstNs_; }    // そのとき測った周期 (測れなければ 0)
    uint32_t measuredNs() const { return measured_; }
    // change() が wantNs のために設定したピクセルクロック (kHz。四捨五入)。書いた倍率と、起動時に読んだ分周から出す。
    // 書く前にやめたなら 0
    uint32_t wroteClockKHz() const {
        const uint32_t divider = boot_[1] & 31;
        if (wroteClock_ == 0 || divider == 0) return 0;
        const uint64_t hz = ((uint64_t)(wroteClock_ & hdmi_pi5::kClockFactorMask) * 2700000 / divider) >> 20;
        return (uint32_t)((hz + 500) / 1000);
    }

    // 設定がほかから変えられたあとに 1 回呼ぶ。変わり終えて、測った長さがそろうのを待って (合わせて長くて約 0.8 秒)、いまの周期と画素の数を
    // 答える。
    // タイミングもクロックも書かない。書くのは 1 つだけで、write() が止めてからずっと、止まったままだったときに、動かす桁を
    // 1 に戻す (止めたままだと画面が出ない)。ほかのものが動かす桁を片方でも 1 にしたのを見ていれば、いま止まっていても、それは
    // 相手が止めたものなので動かさない。変わり終えなければ、それも書かない。
    // 周期は、ハードウェアが測った長さと、クロックの設定から計算した長さが合うときだけ答える
    Current follow() {
        const Current unknown = {0, 0};
        if (!settle()) return unknown;
        const uint32_t run = readRun();
        if (stopped_) hw_.write(hdmi_pi5::kRun, run | hdmi_pi5::kRunOn);
        stopped_ = false;
        // 測った長さが新しくなるまで待つ。まず 63ms (48Hz で 3 フレーム)。止まっていたのを動かし直したあとは、初めの数フレームの
        // 長さがそろわない (観測 B: 60Hz で、56ms 後に正しくなった回と、63ms では足りなかった回がある)。5ms ごとに見直し、0.3 秒を過ぎた分は使わない
        const uint64_t t0 = hw_.nowUs();
        for (uint32_t wait = 63000;; wait = 5000) {
            delay(wait);
            if (!running()) return unknown;
            const Current now = current();
            const uint64_t us = hw_.nowUs() - t0;
            if (us > kFollowUs) return unknown;
            if (now.periodNs != 0) return now;
            if (us + 5000 >= kFollowUs) return unknown; // 次に見るころには過ぎている
        }
    }

    // 1 フレームの画素の数 (帰線を含む。1080p60 なら 2200 x 1125)。ハードウェアが数えた値と、タイミングの設定から出した値が
    // 合わなければ 0
    uint32_t totalPixels() {
        const uint32_t counted = hw_.read(hdmi_pi5::kFramePixels);
        const uint32_t h1 = hw_.read(hdmi_pi5::kOutH1), h2 = hw_.read(hdmi_pi5::kOutH2);
        const uint32_t v1 = hw_.read(hdmi_pi5::kOutV), v2 = hw_.read(hdmi_pi5::kHeight);
        const uint32_t h = (h1 >> 16) + (h1 & 0x3fff) + (h2 >> 16) + (h2 & 0xffff);
        const uint32_t v = (v1 >> 16) + (v1 & 0xffff) + (v2 >> 16) + (v2 & 0xffff);
        return counted == h * v ? counted : 0;
    }

private:
    static constexpr uint32_t kFollowUs = 300000; // follow() が、測った長さがそろうのを待つ長さ
    // いま測っている周期。クロックとタイミングの設定から出した周期と合わなければ {0, 0}
    Current current() {
        const uint32_t total = totalPixels(), divider = hw_.read(hdmi_pi5::kClockDivider) & 31;
        const uint32_t factor = hw_.read(hdmi_pi5::kClockFactor) & hdmi_pi5::kClockFactorMask;
        const uint64_t measured = (uint64_t)hw_.read(hdmi_pi5::kFramePeriod) * 125 / 81; // 1000 / 648
        if (total == 0 || divider == 0 || factor == 0 || measured == 0 || measured > 50000000) return {0, 0};
        // クロック = 倍率 / 2^20 x 13.5MHz / (5 x 分周)
        const uint64_t clockHz = ((uint64_t)factor * 2700000 / divider) >> 20;
        if (clockHz == 0) return {0, 0};
        const uint64_t set = (uint64_t)total * 1000000000u / clockHz;
        if (set > 50000000 || !hdmiPeriodWithin((uint32_t)measured, (uint32_t)set, kHdmiSwitchedPpm)) return {0, 0};
        return {(uint32_t)measured, total};
    }
    uint32_t factorFor(uint32_t periodNs) const {
        return hdmiClockFactorFor(boot_[0] & hdmi_pi5::kClockFactorMask, base_, periodNs);
    }
    bool isAt(uint32_t ns) const { return measured_ != 0 && hdmiPeriodWithin(measured_, ns, kHdmiSwitchedPpm); }
    // 動かす桁の語を読む。write() が止めたあとに、桁の片方でも 1 になったのを見たら、こちらが止めたという扱いをやめる。
    // どこで読んでも見逃さないように、この語は必ずここから読む
    uint32_t readRun() {
        const uint32_t v = hw_.read(hdmi_pi5::kRun);
        if ((v & hdmi_pi5::kRunOn) != 0) stopped_ = false;
        return v;
    }
    bool running() { return (readRun() & hdmi_pi5::kRunOn) == hdmi_pi5::kRunOn; }
    bool lineActive() { return (hw_.read(hdmi_pi5::kLine) & hdmi_pi5::kLineActive) != 0; }
    bool same() {
        if (hw_.read(hdmi_pi5::kSetting[0]) != clock_) return false;
        for (unsigned i = 1; i < hdmi_pi5::kSettings; i++)
            if (hw_.read(hdmi_pi5::kSetting[i]) != boot_[i]) return false;
        return true;
    }
    // write() が止めてからずっと、止まったままで、設定もほかから変えられていないか
    bool stillStopped() {
        readRun();
        return stopped_ && same();
    }
    bool waitStopped(uint32_t us) { // us の間、stillStopped() を見続ける
        const uint64_t t0 = hw_.nowUs();
        do {
            if (!stillStopped()) return false;
        } while (hw_.nowUs() - t0 <= us);
        return true;
    }
    void delay(uint32_t us) {
        const uint64_t t0 = hw_.nowUs();
        while (hw_.nowUs() - t0 <= us) {}
    }

    Write write(uint32_t periodNs) { return lastWrite_ = writeSteps(periodNs); }
    // 解像度も、帰線を含めた 1 フレームの画素の数も変えず、フレームバッファにも触らない。periodNs が base_ なら、起動時の設定に戻す。
    // 観測 B: タイミングを止め、帰線で止まってから倍率を書き、動かすと、クロックが変わり、モニターも受けた。行の番号が戻るまで
    // 待って約 65ms かかる。
    // 待つ間も、書く直前も、設定がほかから変えられていないかを見る。変えられていたら、そこで何も書かずにやめる
    // (見てから書くまでの 1us ほどの間に変えられた分は、そのあとの確かめで見つかる)
    Write writeSteps(uint32_t periodNs) {
        wroteAny_ = false;
        if (!inRange(periodNs)) return WRITE_RANGE;
        if (!kept()) return WRITE_CHANGED;
        hw_.write(hdmi_pi5::kRun, readRun() & ~hdmi_pi5::kRunOn);
        stopped_ = true;
        if (!waitStopped(25000)) return WRITE_CHANGED; // 帰線に入るまでは動き続ける。どの周期も 20.5ms まで
        const bool halted = !lineActive();
        if (halted) {
            const uint32_t clock = periodNs == base_ ? boot_[0] : hdmi_pi5::kClockFactorOn | factorFor(periodNs);
            if (!stillStopped()) return WRITE_CHANGED;
            hw_.write(hdmi_pi5::kClockFactor, clock);
            wroteAny_ = true;
            clock_ = clock; // 書いたら、あとで失敗とみても、クロックと周期の記録は一緒に替える (音の時計は記録の周期に合わせる)
            period_ = periodNs;
            if (!waitStopped(2000)) return WRITE_CHANGED;
        }
        if (!stillStopped()) return WRITE_CHANGED;
        const uint32_t run = readRun();
        if (!stopped_) return WRITE_CHANGED;
        hw_.write(hdmi_pi5::kRun, run | hdmi_pi5::kRunOn); // 止まらなかったときも、動かしたままにする
        stopped_ = false;
        const Write r = waitPicture();
        if (!kept()) return WRITE_CHANGED;
        return r != WRITE_OK ? r : halted ? WRITE_OK : WRITE_NOT_STOPPED;
    }
    // 絵の行を出し始め (長くて 50ms。48Hz で 2 フレームと少し)、行の番号が 1 に戻る (長くて 100ms。48Hz で 2 フレームは 42ms)
    // まで待つ。観測 B: 動かして 2 フレーム目だけは番号が戻らず、1080p では 2205 (1080 + 1125) まで続く。そこから測ると、
    // フレームの境目が 1 つ余計に見えて、周期がそろわない
    Write waitPicture() {
        uint64_t t0 = hw_.nowUs();
        while (!lineActive())
            if (hw_.nowUs() - t0 > 50000) return WRITE_NO_PICTURE;
        t0 = hw_.nowUs();
        for (uint32_t last = 0; hw_.nowUs() - t0 <= 100000;) {
            const uint32_t v = hw_.read(hdmi_pi5::kLine), n = v & hdmi_pi5::kLineMask;
            if ((v & hdmi_pi5::kLineActive) == 0) continue;
            if (n < last) return WRITE_OK;
            last = n;
        }
        return WRITE_NO_RESTART;
    }
    // 設定が 100ms 変わらなくなるまで待つ。0.5 秒で落ち着かなければ false
    bool settle() {
        uint32_t seen[hdmi_pi5::kSettings + 1];
        const auto update = [&] {
            bool moved = false;
            for (unsigned i = 0; i <= hdmi_pi5::kSettings; i++) {
                const uint32_t v = i < hdmi_pi5::kSettings ? hw_.read(hdmi_pi5::kSetting[i]) : readRun();
                moved |= v != seen[i];
                seen[i] = v;
            }
            return moved;
        };
        for (uint32_t& v : seen) v = 0;
        update();
        const uint64_t t0 = hw_.nowUs();
        for (uint64_t since = t0;;) {
            const uint64_t now = hw_.nowUs();
            if (update()) since = now;
            else if (now - since >= 100000) return true;
            if (now - t0 > 500000) return false;
        }
    }

    Hw& hw_;
    uint32_t boot_[hdmi_pi5::kSettings] = {}; // 起動時の設定 (kSetting の順)
    uint32_t clock_ = 0;                      // クロックの倍率の語の、最後に書いた値 (起動時は boot_[0])
    uint32_t wroteClock_ = 0;                 // change() が wantNs のために書いた語 (書いていなければ 0)
    bool wroteAny_ = false;                   // 最後の writeSteps() が、クロックを書いた
    uint32_t base_ = 0, period_ = 0;
    uint32_t firstNs_ = 0, measured_ = 0;
    Write firstWrite_ = WRITE_OK, lastWrite_ = WRITE_OK;
    bool open_ = false;
    bool stopped_ = false; // write() がタイミングを止めて、そのあと、こちらもほかのものも動かしていない
};

namespace hdmi_pi5 {

// 主ループの毎回の見張り。映像の設定がほかから変えられていたら、何も書かずに false (使う側は後始末をして、もう呼ばない)。
// 変えられていなければ true。映像の設定には書かず、音の時計だけを、いまの周期の記録に合わせる (audioPixels は 1 フレームの
// 画素の数。HDMI0 から音を出していなければ 0)。
// 失敗が続いて切り替えるのをやめたあとも同じ: HDMI は最後の周期のまま動いているので、音の時計が合っていないと音の速さがずれる。
// 音を動かし始めるのが、やめたあとになることもある
template <class Hw> bool watch(Hw& hw, const HdmiRateState& state, HdmiPeriodPi5<Hw>& period, uint32_t audioPixels) {
    if (!state.watching()) return true;
    if (!period.kept()) return false;
    syncAudio(hw, audioPixels, period.periodNs());
    return true;
}

} // namespace hdmi_pi5
} // namespace platform
