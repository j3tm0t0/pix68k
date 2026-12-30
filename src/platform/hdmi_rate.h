// HDMI の周期を、動いている最中に X68000 の画面モードの周期に合わせて切り替える (pix68k.cfg の hdmi_rate=auto。
// ベアメタル版の Pi 2〜5)。ハードウェアとファームウェアに頼む部分は baremetal/hdmi_rate.cpp にあり、ここは計算だけ
// (ホストで試験する)。
//
// 切り替え方: 解像度はそのままで、ピクセルクロックだけを変える。Pi 2〜4 はファームウェアに timings を渡して頼む
// (渡す値は hdmiPackTimingRequest())。Pi 5 は pix68k が自分で変える (baremetal/hdmi_period_pi5.h)。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

namespace platform {

// HDMI の timings (config.txt の hdmi_timings と同じ並びの値)
struct HdmiTimings {
    uint32_t clockKHz = 0; // ピクセルクロック (kHz。Pi 2〜4 のファームウェアが kHz で受け取る)
    uint16_t hActive = 0, hFrontPorch = 0, hSync = 0, hBackPorch = 0;
    uint16_t vActive = 0, vFrontPorch = 0, vSync = 0, vBackPorch = 0;
    bool hSyncPositive = true, vSyncPositive = true;
    uint32_t hTotal() const { return (uint32_t)hActive + hFrontPorch + hSync + hBackPorch; }
    uint32_t vTotal() const { return (uint32_t)vActive + vFrontPorch + vSync + vBackPorch; }
    // 1 フレームの時間 (ns。四捨五入)。クロックが 0 なら 0
    uint32_t periodNs() const {
        if (clockKHz == 0) return 0;
        return (uint32_t)(((uint64_t)hTotal() * vTotal() * 1000000u + clockKHz / 2) / clockKHz);
    }
};

// X68000 の画面モードの 1 フレームの時間 (ns。四捨五入): 1 ラスタのドット数 x ラスタ数 / ドットクロック (Hz)。
// 分からなければ (どれかが 0) 0。32 ビットに入らなければ 0xffffffff
inline uint32_t hdmiFramePeriodNs(uint32_t dotClockHz, uint32_t dotsPerLine, uint32_t lines) {
    if (dotClockHz == 0 || dotsPerLine == 0 || lines == 0) return 0;
    const uint64_t ns = ((uint64_t)dotsPerLine * lines * 1000000000u + dotClockHz / 2) / dotClockHz;
    return ns > 0xffffffffu ? 0xffffffffu : (uint32_t)ns;
}

// X68000 の画面モードの周期のうち、切り替える範囲 (48.8Hz〜62.5Hz)。31kHz のモードは 55.46Hz、15kHz は 61.46Hz。
// 1920x1080 ではピクセルクロックが 120.7〜154.7MHz になる (Pi 2 / Pi 3 の上限は 162MHz)
static constexpr uint32_t kHdmiRateMinFrameNs = 16000000;
static constexpr uint32_t kHdmiRateMaxFrameNs = 20500000;

// 画面の大きさ (HDMI に出している大きさ) の、もとになる timings (CEA-861 の 1080p と 720p の帰線。起動時のモードの帰線が
// 違っていても、切り替えたあとはこの帰線になる)。クロックは入れない。
// ほかの大きさは false (切り替えない)
inline bool hdmiBaseTimings(unsigned width, unsigned height, HdmiTimings& t) {
    t = HdmiTimings();
    if (width == 1920 && height == 1080) {
        t.hActive = 1920, t.hFrontPorch = 88, t.hSync = 44, t.hBackPorch = 148; // 2200
        t.vActive = 1080, t.vFrontPorch = 4, t.vSync = 5, t.vBackPorch = 36;    // 1125
        return true;
    }
    if (width == 1280 && height == 720) {
        t.hActive = 1280, t.hFrontPorch = 110, t.hSync = 40, t.hBackPorch = 220; // 1650
        t.vActive = 720, t.vFrontPorch = 5, t.vSync = 5, t.vBackPorch = 20;      // 750
        return true;
    }
    return false;
}

// 1 フレームが frameNs にいちばん近くなるピクセルクロックの timings を作る。画面の大きさが hdmiBaseTimings() にないか、
// frameNs が範囲の外なら false。クロックが kHz の刻みなので、周期の差は 1080p で 5ppm、720p で 9ppm まで
inline bool hdmiTimingsForPeriod(unsigned width, unsigned height, uint32_t frameNs, HdmiTimings& t) {
    if (frameNs < kHdmiRateMinFrameNs || frameNs > kHdmiRateMaxFrameNs) return false;
    if (!hdmiBaseTimings(width, height, t)) return false;
    t.clockKHz = (uint32_t)(((uint64_t)t.hTotal() * t.vTotal() * 1000000u + frameNs / 2) / frameNs);
    return true;
}

// Pi 2〜4: ファームウェアに timings を渡して頼むときの値 (kHdmiTimingRequestSize バイト) を作る。
// 入力: t は切り替える先の timings、display は画面の口の ID (HDMI0 は 2、HDMI1 は 7)。out に書けたら true、書けなければ
// (t のクロックが 0、縦横比が 16:9 でない、16 ビットに入らない数がある) false (呼んだ側は、ファームウェアに何も送らない)。
// 並び (2 バイト以上の値は下のバイトから。挙げていないバイトは 0):
//   0 口の ID、2 テレビ向けのモード番号 (使わないので 0)、4 ピクセルクロック (kHz、4 バイト)、
//   8 / 10 / 12 / 14 横の 表示 / 同期の始まり / 同期の終わり / 全体、18 / 20 / 22 / 24 縦の同じもの、
//   28 1 秒のフレーム数 (四捨五入)、32 bit 0 横の同期が正、bit 1 縦の同期が正、bit 4〜7 縦横比 (16:9 は 2)
static constexpr unsigned kHdmiTimingRequestSize = 36;
inline bool hdmiPackTimingRequest(const HdmiTimings& t, uint8_t display, uint8_t* out) {
    const uint32_t hTotal = t.hTotal(), vTotal = t.vTotal();
    if (t.clockKHz == 0 || t.hActive == 0 || t.vActive == 0 || hTotal > 0xffff || vTotal > 0xffff) return false;
    if ((uint32_t)t.hActive * 9 != (uint32_t)t.vActive * 16) return false; // ほかの縦横比の番号は分からない
    const uint64_t pixels = (uint64_t)hTotal * vTotal;
    const uint64_t hz = ((uint64_t)t.clockKHz * 1000 + pixels / 2) / pixels;
    if (hz > 0xffff) return false;
    for (unsigned i = 0; i < kHdmiTimingRequestSize; i++) out[i] = 0;
    const auto put = [out](unsigned at, uint32_t v, unsigned bytes) {
        for (unsigned i = 0; i < bytes; i++) out[at + i] = (uint8_t)(v >> (i * 8));
    };
    put(0, display, 1);
    put(4, t.clockKHz, 4);
    put(8, t.hActive, 2);
    put(10, (uint32_t)t.hActive + t.hFrontPorch, 2);
    put(12, (uint32_t)t.hActive + t.hFrontPorch + t.hSync, 2);
    put(14, hTotal, 2);
    put(18, t.vActive, 2);
    put(20, (uint32_t)t.vActive + t.vFrontPorch, 2);
    put(22, (uint32_t)t.vActive + t.vFrontPorch + t.vSync, 2);
    put(24, vTotal, 2);
    put(28, (uint32_t)hz, 2);
    put(32, (t.hSyncPositive ? 1u : 0u) | (t.vSyncPositive ? 2u : 0u) | 2u << 4, 4);
    return true;
}

// ファームウェアの設定の一覧 (gencmd の「get_config int」の返事。「名前=値」が 1 行ずつ。Pi 4 は「hdmi_mode:0=87」のように
// 口の番号が付く) に、hdmi_mode=87 (config.txt の hdmi_timings や hdmi_cvt で作ったモード) があるか。
// このモードで起動していると、ファームウェアは timings を受け取っても何も変えない (Pi 4 で確かめた)
// hdmi_group は見ない (CEA に 87 番のモードはない)。使っていない口の hdmi_mode:1=87 でも true (切り替えないだけで害はない)
inline bool hdmiConfigHasCustomMode(const char* text) {
    static const char kKey[] = "hdmi_mode";
    const unsigned kn = sizeof kKey - 1;
    for (const char* p = text; *p;) {
        // 行の頭が hdmi_mode で、続きが「=87」か「:数字=87」
        bool hit = true;
        for (unsigned i = 0; i < kn; i++) {
            if (p[i] != kKey[i]) {
                hit = false;
                break;
            }
        }
        if (hit) {
            const char* q = p + kn;
            if (*q == ':') {
                q++;
                while (*q >= '0' && *q <= '9') q++;
            }
            if (q[0] == '=' && q[1] == '8' && q[2] == '7' && !(q[3] >= '0' && q[3] <= '9')) return true;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return false;
}

// Pi 5: 周期を basePeriodNs から periodNs に変えるときの、ピクセルクロックの倍率 (2 の 20 乗を 1 とした 29 ビットの数) を作る。
// ピクセルクロック = 倍率 x 13.5MHz / (5 x 分周) (2026-12-28 に Pi 5 で 38 のモードを読んで決めた式)。分周は変えないので、
// 周期に反比例させるだけでよい。倍率 x 13.5MHz が、そのとき見た範囲 (4000〜5940MHz) を外れるなら 0 (書かない)
inline uint32_t hdmiClockFactorFor(uint32_t baseFactor, uint32_t basePeriodNs, uint32_t periodNs) {
    if (baseFactor == 0 || baseFactor >= 1u << 29 || basePeriodNs == 0 || periodNs == 0) return 0;
    const uint64_t f = ((uint64_t)baseFactor * basePeriodNs + periodNs / 2) / periodNs;
    // f / 2^20 x 13.5 が 4000 以上 5940 以下
    if (f * 27 < (uint64_t)8000 << 20 || f * 27 > (uint64_t)11880 << 20) return 0;
    return (uint32_t)f;
}

// Pi 5: HDMI の音の CTS (モニタが音のクロックを作り直すのに使う値)。モニタが作り直す音の速さは
// TMDS のクロック x N / (128 x CTS) なので、CTS = TMDS のクロック x N / (128 x サンプリング周波数) (HDMI の規格の式)。
// TMDS のクロックは、1 フレームの画素の数 (帰線を含む) / 周期 (8 ビットの色)。
// 引数が 0 なら 0 (書かない)
inline uint32_t hdmiCtsFor(uint32_t totalPixels, uint32_t periodNs, uint32_t n, uint32_t sampleRate) {
    if (totalPixels == 0 || periodNs == 0 || n == 0 || sampleRate == 0) return 0;
    const uint64_t clockHz = ((uint64_t)totalPixels * 1000000000u + periodNs / 2) / periodNs;
    const uint64_t den = (uint64_t)128 * sampleRate;
    const uint64_t v = (clockHz * n + den / 2) / den;
    return v > 0xffffffffu ? 0xffffffffu : (uint32_t)v;
}

// 測った周期が、ふつうの HDMI のモードの周期 (60Hz、59.94Hz、50Hz) に 30ppm 以内なら、その値にする (起動時の周期を
// 32 フレームで測ると 2ppm ほどの誤差があり、それが切り替えたあとの周期に乗らないように)。離れていれば測った値のまま
inline uint32_t hdmiSnapPeriodNs(uint32_t measuredNs) {
    static constexpr uint32_t kKnown[] = {16666667, 16683333, 20000000};
    for (uint32_t k : kKnown) {
        const uint64_t diff = measuredNs > k ? measuredNs - k : k - measuredNs;
        if (diff * 1000000u <= (uint64_t)k * 30) return k;
    }
    return measuredNs;
}

// a と b の差が ppm 以内か (b に対して)
inline bool hdmiPeriodWithin(uint32_t a, uint32_t b, uint32_t ppm) {
    const uint64_t diff = a > b ? a - b : b - a;
    return diff * 1000000u <= (uint64_t)b * ppm;
}

// 測った HDMI の周期が、頼んだ周期にこれ以内なら切り替わったとみる (baremetal/hdmi_rate.cpp)。クロックが kHz の刻みで
// 頼んだ周期は画面モードの周期から 9ppm までずれるので、足しても HdmiRateDecider::kKeepPpm より小さくして、
// 切り替わった直後にもう 1 度切り替えようとしないようにする
static constexpr uint32_t kHdmiSwitchedPpm = 200;

// 同じ値を 2 回目から見分ける (断ったことを、同じ周期で何度もログに出さないため)。覚えるのは kMax 個まで
class HdmiSeenPeriods {
public:
    static constexpr unsigned kMax = 32; // 画面モードの周期の種類はこれより少ない。あふれたら、もう出さない
    bool first(uint32_t ns) {            // 初めて見る値なら true
        for (unsigned i = 0; i < count_; i++)
            if (seen_[i] == ns) return false;
        if (count_ == kMax) return false;
        seen_[count_++] = ns;
        return true;
    }

private:
    uint32_t seen_[kMax] = {};
    unsigned count_ = 0;
};

// hdmi_rate の動きの状態。切り替えるのをやめたあとも、設定がほかから変えられていないかは見張り続ける (Pi 5):
// vsync_lock と音の時計は、やめたあとも、最後に測った周期と最後に書いたクロックに合わせてあるので、変えられたら
// 合わなくなる。変えられていなければ、映像の設定には何も書かず、音の時計だけを合わせ続ける (hdmi_pi5::watch())
class HdmiRateState {
public:
    void start() { on_ = watch_ = true; }               // 起動時に、切り替えられると分かった
    void giveUp() { on_ = false; }                      // 失敗が続いた: もう切り替えない
    void lose() { on_ = watch_ = false, lost_ = true; } // 設定がほかから変えられた: 何もしない (再起動まで)
    bool switching() const { return on_; }              // 切り替える
    bool watching() const { return watch_; }            // 設定を見張る
    bool settingLost() const { return lost_; }

private:
    bool on_ = false, watch_ = false, lost_ = false;
};

// いつ切り替えるかを決める (コア 0 の主ループが呼ぶ)。
//   - X68000 の画面モードの周期 (CRTC の設定から決まる値。Machine::framePeriodNs()) が kSettleUs の間変わらず、
//     今の HDMI の周期と kKeepPpm より離れていたら切り替える (CRTC を書き換えている途中や、短い間だけのモードでは切り替えない)
//   - kKeepPpm は vsync_lock が合わせ始める差 (VsyncPhaseLock::kEngagePpm、400ppm) より小さくして、切り替えなくても
//     合わせられる差では切り替えない (切り替えるたびにモニタが同期を取り直して、1〜2 秒映らない)
//   - 前の切り替えから kMinIntervalUs は切り替えない
//   - 切り替えに失敗した周期は、別の周期の画面モードを見るまで頼まない。kMaxFailures 回続けて失敗したら、もう頼まない
//     (gaveUp()。ファームウェアが timings の頼みを知らないときなどに、画面モードが変わるたびに試し続けない)
//   - X68000 を止めている間は呼ばず、動かし始めたら restart() を呼ぶ (止めていた時間を落ち着いた時間に数えない)。
//     主ループが長く戻らなかったあとと、X68000 をリセットしたあとも restart() を呼ぶ (baremetal/hdmi_rate.cpp)
//   - HDMI の側で作れない周期 (step() の reach が false) は、失敗に数えない。その画面モードの間は今の周期のままにして、
//     ほかの画面モードでは切り替える
class HdmiRateDecider {
public:
    static constexpr uint32_t kKeepPpm = 300;
    static constexpr uint64_t kSettleUs = 700000;
    static constexpr uint64_t kMinIntervalUs = 3000000;
    static constexpr unsigned kMaxFailures = 3;

    // frameNs: X68000 の今の画面モードの周期 (分からなければ 0)。hdmiNs: 今の HDMI の周期 (測れていなければ 0)。
    // 切り替えるなら true (切り替える先は frameNs。呼んだ側は切り替えてから switched() か retryLater() を呼ぶ)
    bool update(uint64_t nowUs, uint32_t frameNs, uint32_t hdmiNs) {
        if (frameNs != candidate_ || restart_) {
            // 失敗した周期を忘れるのは、別の周期の画面モードを見たときだけ (周期が分からない (0) 間は忘れない。
            // X68000 をリセットした直後は、最初のフレームを終えるまで 0 になる)
            if (frameNs != 0 && frameNs != failed_) failed_ = 0;
            candidate_ = frameNs;
            since_ = nowUs;
            restart_ = false;
            return false;
        }
        if (gaveUp()) return false;
        if (frameNs < kHdmiRateMinFrameNs || frameNs > kHdmiRateMaxFrameNs) return false;
        if (frameNs == failed_) return false;
        if (hdmiNs != 0 && hdmiPeriodWithin(frameNs, hdmiNs, kKeepPpm)) return false;
        if (nowUs - since_ < kSettleUs) return false;
        if (tried_ && nowUs - lastTry_ < kMinIntervalUs) return false;
        return true;
    }
    enum class Step {
        WAIT,    // 何もしない
        SWITCH,  // 切り替える (update() の true と同じ)
        REFUSED, // 範囲の外なので切り替えない (同じ周期では、起動してから 1 回だけ返す。ログに出すため)
    };
    // update() に、作れる周期かの確かめを足したもの。reach(frameNs) は、HDMI の側でその周期を作れるか
    template <class Reach> Step step(uint64_t nowUs, uint32_t frameNs, uint32_t hdmiNs, Reach&& reach) {
        if (frameNs != 0 && frameNs != skipped_) skipped_ = 0;
        const bool want = update(nowUs, frameNs, hdmiNs);
        if (gaveUp() || frameNs == 0 || frameNs == skipped_) return Step::WAIT;
        if (want) {
            if (reach(frameNs)) return Step::SWITCH;
        } else {
            const bool inside = frameNs >= kHdmiRateMinFrameNs && frameNs <= kHdmiRateMaxFrameNs;
            if (inside || nowUs - since_ < kSettleUs) return Step::WAIT;
        }
        skipped_ = frameNs;
        return refused_.first(frameNs) ? Step::REFUSED : Step::WAIT;
    }
    // 落ち着いた時間を数え直す (X68000 を止めていたあと)
    void restart() { restart_ = true; }
    // 切り替えを試みたあとに呼ぶ。ok でなければ、同じ周期は画面モードが変わるまで頼まない
    void switched(uint64_t nowUs, bool ok) {
        tried_ = true;
        lastTry_ = nowUs;
        if (ok) {
            failures_ = 0;
        } else {
            failed_ = candidate_;
            if (failures_ < kMaxFailures) failures_++;
        }
    }
    // 切り替えずにやめた (コア 1 が応えなかった、頼む直前に画面モードが変わった)。失敗には数えず、kMinIntervalUs 後にまた試す
    void retryLater(uint64_t nowUs) {
        tried_ = true;
        lastTry_ = nowUs;
    }
    // kMaxFailures 回続けて失敗した (もう切り替えない)
    bool gaveUp() const { return failures_ >= kMaxFailures; }

private:
    uint32_t candidate_ = 0; // 最後に見た周期
    uint64_t since_ = 0;     // その周期になった時刻
    uint32_t failed_ = 0;    // 切り替えに失敗した周期
    uint32_t skipped_ = 0;   // 作れないので見送っている周期
    HdmiSeenPeriods refused_; // REFUSED を返した周期
    bool restart_ = false;
    bool tried_ = false;
    uint64_t lastTry_ = 0;
    unsigned failures_ = 0; // 続けて失敗した数
};
static_assert(kHdmiSwitchedPpm + 9 < HdmiRateDecider::kKeepPpm, "a successful switch must not trigger another one");

} // namespace platform
