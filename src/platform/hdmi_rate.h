// HDMI の周期を、動いている最中に X68000 の画面モードの周期に合わせて切り替える (pix68k.cfg の hdmi_rate=auto。
// ベアメタル版の Pi 2〜5、#504、#503)。ファームウェアに頼む部分 (メールボックスのタグ) は baremetal/hdmi_rate.cpp にあり、
// ここは計算だけ (ホストで試験する)。
//
// 切り替え方: メールボックスの Set timing (0x00048017。Linux の vc4_firmware_kms.c が使うもの) に、解像度はそのままで
// ピクセルクロックだけを変えた timings を渡す。ファームウェアがフレームバッファのレイヤーを外すので、続けて
// Allocate buffer (0x00040001) を送って戻す (番地は変わらない)。Pi 4 で 150〜210ms かかった。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
// Pi 5 (#503) は Set timing の代わりに HDMI の PLL のレジスタを書き換える (下の hdmiRmOffsetForPeriod())。
#pragma once

#include <stdint.h>

namespace platform {

// HDMI の timings (config.txt の hdmi_timings と同じ並びの値)
struct HdmiTimings {
    uint32_t clockKHz = 0; // ピクセルクロック (kHz。Set timing が kHz で受け取る)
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

// Set timing (0x00048017) の値 (36 バイト。Linux の vc4_firmware_kms.c の struct set_timings、リトルエンディアン)。
// display は Get display ID (0x00040016) が返す口の ID (HDMI0 は 2)。VIC は付けず (0)、16:9、RGB はフルレンジ、HDMI
// (config.txt の hdmi_group=2、hdmi_mode=87 と同じ扱い)。DVI のモニタにつないで起動していても、HDMI として送る
static constexpr unsigned kHdmiSetTimingSize = 36;
inline void hdmiPackSetTiming(const HdmiTimings& t, uint8_t display, uint8_t out[kHdmiSetTimingSize]) {
    unsigned n = 0;
    auto put16 = [&](uint32_t v) {
        out[n++] = (uint8_t)v;
        out[n++] = (uint8_t)(v >> 8);
    };
    auto put32 = [&](uint32_t v) {
        put16(v & 0xffff);
        put16(v >> 16);
    };
    out[n++] = display;
    out[n++] = 0;
    put16(0); // video_id_code
    put32(t.clockKHz);
    put16(t.hActive);
    put16((uint32_t)t.hActive + t.hFrontPorch);          // hsync_start
    put16((uint32_t)t.hActive + t.hFrontPorch + t.hSync); // hsync_end
    put16(t.hTotal());
    put16(0); // hskew
    put16(t.vActive);
    put16((uint32_t)t.vActive + t.vFrontPorch);
    put16((uint32_t)t.vActive + t.vFrontPorch + t.vSync);
    put16(t.vTotal());
    put16(0); // vscan
    const uint32_t ns = t.periodNs();
    put16(ns == 0 ? 0 : (1000000000u + ns / 2) / ns); // vrefresh (Hz)
    put16(0);
    put32((t.hSyncPositive ? 1u : 0u) | (t.vSyncPositive ? 2u : 0u) | 2u << 4); // 極性、16:9
}

// ファームウェアの設定の一覧 (gencmd の「get_config int」の返事。「名前=値」が 1 行ずつ。Pi 4 は「hdmi_mode:0=87」のように
// 口の番号が付く) に、hdmi_mode=87 (config.txt の hdmi_timings や hdmi_cvt で作ったモード) があるか。
// このモードで起動していると、ファームウェアは Set timing を受け取っても何も変えない (Pi 4 で確かめた)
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

// Pi 5 (BCM2712、#503): ファームウェアが config.txt の hdmi_timings を読まないので、Set timing は使わず、HDMI の PLL の
// レジスタ RM_OFFSET (HDMI0 は 0x107c702018) を pix68k が書き換える。値 (bit 30:0) は VCO / 108MHz を 2^22 倍したもので
// (Linux の vc4_hdmi_phy.c の phy_get_rm_offset())、VCO はピクセルクロックの整数倍なので、周期は値に反比例する。
// 起動時の値 baseOffset と、そのときの周期 basePeriodNs から、周期を wantPeriodNs にする値を作る (四捨五入)。
// VCO が 8〜12GHz (Linux が使う範囲) を外れるか、引数が 0 なら false
static constexpr uint32_t kHdmiRmOffsetMin = (uint32_t)((8000ull << 22) / 108);  // VCO 8GHz
static constexpr uint32_t kHdmiRmOffsetMax = (uint32_t)((12000ull << 22) / 108); // VCO 12GHz
inline bool hdmiRmOffsetForPeriod(uint32_t baseOffset, uint32_t basePeriodNs, uint32_t wantPeriodNs, uint32_t& offset) {
    if (baseOffset == 0 || basePeriodNs == 0 || wantPeriodNs == 0) return false;
    const uint64_t v = ((uint64_t)baseOffset * basePeriodNs + wantPeriodNs / 2) / wantPeriodNs;
    if (v < kHdmiRmOffsetMin || v > kHdmiRmOffsetMax) return false;
    offset = (uint32_t)v;
    return true;
}

// Pi 5: HDMI の音の CTS (モニタが音のクロックを作り直すのに使う値)。モニタが作り直す音の速さは
// TMDS のクロック x N / (128 x CTS) なので、CTS = TMDS のクロック x N / (128 x サンプリング周波数) (HDMI の規格の式。
// Linux の vc4_hdmi_set_n_cts() と同じ)。TMDS のクロックは、1 フレームの画素の数 (帰線を含む) / 周期 (8 ビットの色)。
// Circle は Pi 4 / Pi 5 では別のクロック (BVB) から計算した値を書くので、実際のクロックの値に書き直す。
// 引数が 0 なら 0 (書かない)
inline uint32_t hdmiCtsFor(uint32_t totalPixels, uint32_t periodNs, uint32_t n, uint32_t sampleRate) {
    if (totalPixels == 0 || periodNs == 0 || n == 0 || sampleRate == 0) return 0;
    const uint64_t clockHz = ((uint64_t)totalPixels * 1000000000u + periodNs / 2) / periodNs;
    const uint64_t den = (uint64_t)128 * sampleRate;
    const uint64_t v = (clockHz * n + den / 2) / den;
    return v > 0xffffffffu ? 0xffffffffu : (uint32_t)v;
}

// Pi 5: ピクセルバルブのレジスタ (Linux の vc4_regs.h の PV_HORZA = HBP << 16 | HSYNC、PV_HORZB = HFP << 16 | HACTIVE、
// PV_VERTA = VBP << 16 | VSYNC、PV_VERTB = VFP << 16 | VACTIVE) から、1 フレームの画素の数 (帰線を含む) を出す。
// 横の単位は HACTIVE から決める (画面の幅と同じなら 1 画素、半分なら 2 画素。実機 (D0、1080p60) は 960 で 2 画素だった)。
// 幅か高さが合わなければ 0 (読み方が違うとみて、CTS を書かない)
inline uint32_t hdmiPvTotalPixels(uint32_t horzA, uint32_t horzB, uint32_t vertA, uint32_t vertB, unsigned width, unsigned height) {
    const uint32_t hActive = horzB & 0xffff, vActive = vertB & 0xffff;
    if (width == 0 || height == 0 || vActive != height) return 0;
    uint32_t unit;
    if (hActive == width) unit = 1;
    else if (hActive * 2 == width) unit = 2;
    else return 0;
    const uint32_t hTotal = unit * ((horzA >> 16) + (horzA & 0xffff) + (horzB >> 16) + hActive);
    const uint32_t vTotal = (vertA >> 16) + (vertA & 0xffff) + (vertB >> 16) + vActive;
    // 帰線が画面より長いことはない
    if (hTotal >= 2 * width || vTotal >= 2 * height) return 0;
    return hTotal * vTotal;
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

// いつ切り替えるかを決める (コア 0 の主ループが呼ぶ)。
//   - X68000 の画面モードの周期 (CRTC の設定から決まる値。Machine::framePeriodNs()) が kSettleUs の間変わらず、
//     今の HDMI の周期と kKeepPpm より離れていたら切り替える (CRTC を書き換えている途中や、短い間だけのモードでは切り替えない)
//   - kKeepPpm は vsync_lock が合わせ始める差 (VsyncPhaseLock::kEngagePpm、400ppm) より小さくして、切り替えなくても
//     合わせられる差では切り替えない (切り替えるたびにモニタが同期を取り直して、1〜2 秒映らない)
//   - 前の切り替えから kMinIntervalUs は切り替えない
//   - 切り替えに失敗した周期は、別の周期の画面モードを見るまで頼まない。kMaxFailures 回続けて失敗したら、もう頼まない
//     (gaveUp()。ファームウェアが Set timing を知らないときなどに、画面モードが変わるたびに試し続けない)
//   - X68000 を止めている間は呼ばず、動かし始めたら restart() を呼ぶ (止めていた時間を落ち着いた時間に数えない)。
//     主ループが長く戻らなかったあとと、X68000 をリセットしたあとも restart() を呼ぶ (baremetal/hdmi_rate.cpp)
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
    bool restart_ = false;
    bool tried_ = false;
    uint64_t lastTry_ = 0;
    unsigned failures_ = 0; // 続けて失敗した数
};
static_assert(kHdmiSwitchedPpm + 9 < HdmiRateDecider::kKeepPpm, "a successful switch must not trigger another one");

} // namespace platform
