// HDMI の vsync に X68000 のフレームを合わせる (pix68k.cfg の vsync_lock=on。ベアメタル版、#494)。
// ハードウェアを読む部分 (HVS のレジスタ) は baremetal/kernel.cpp と machine_run.cpp にあり、ここは計算だけ (ホストで試験する)。
//
// 合わせ方:
//   - 起動時に HDMI の周期を測る (HVS の行の番号が 0 に戻る間隔。CKernel::MeasureVsync())。
//   - コア 1 はフレームごとに X68000 の 1 フレームの時間を渡す (VsyncPhaseLock::updateGate())。平均が HDMI の周期に
//     kEngagePpm 以内なら合わせ始め、kReleasePpm を超えたらやめる (60Hz の HDMI と 55.46Hz の画面モードなどは合わせない)。
//   - 合わせている間、画面を写すコア (コア 0 か合成するコア) は、フレームバッファに写す前に HVS が画面を読んでいない区間
//     (VsyncWindow) まで待ち、待った時間をコア 1 に返す。早く着いたら正、窓に入ってから着いたら負 (遅れた分)。
//   - コア 1 は、X68000 の 1 フレームを終えたときに HVS の行の番号を読み、次の窓までの時間が lead になるよう、次のフレームの
//     時刻を少しずつずらす (VsyncPhaseLock::correction())。lead は、写すコアの待ち時間が kTargetWaitNs になるよう
//     ゆっくり変える (adaptLead())。待ち時間だけでずらすと、写すコアが窓を待つ間に次のフレームの合成が遅れ、写せる時刻が
//     前の窓に引きずられて、コア 1 をずらしても待ち時間が変わらない状態に入る (Pi 4 で起きた) ので、コア 1 の位相は
//     HVS から直接測る。1 フレームにずらす量は周期の kMaxStepPpm まで。ずらした分だけ X68000 の速さが実時間からずれ、音を作る量もずれる。
//     音は Sound のリングバッファのたまり具合で刻みを 0.5% まで変えて合わせるが (x68k/sound.cpp)、遅い向きは
//     たまり具合が目標の 3/4 を切ると音の高さを下げる処理 (stretchIfLow()) が働くので、0.5% より狭くしてある。
//     HDMI の周期を hdmi_timings で X68000 に合わせておけば (docs/baremetal.md)、差は数 ppm で、ずらす量もその程度になる。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

namespace platform {

// 画面の今の行の番号から、フレームバッファに写し始めてよいかを決める。
// endLine 以上 (画面の終わりの近くと、そのあとの帰線の間) か、topLines 未満 (次のフレームの読み始め。ふつうは 0) なら開いている。
// 写すのは上の行からで、HVS が読むより速いので (1080 行を 3〜9ms。HVS は 16ms ほど)、帰線の間に写し始めれば追い越されない
struct VsyncWindow {
    unsigned endLine = 0;
    unsigned topLines = 0;
    bool open(unsigned line) const { return line >= endLine || line < topLines; }
};

// 測った HVS の行の番号の最大 (maxLine) と、最大のまま止まっている時間 (idleNs、1 フレームあたり) から窓を決める。
// 最大で止まる区間 (HVS がすべての行を読み終えて次のフレームを待つ間) が 50us 以上あれば、その区間だけ (endLine = maxLine)。
// そこで写し始めれば、HVS がまだ読んでいない前のフレームの行を書き換えることはなく、上の行は HVS より速く写すので
// 追い越されない。Pi 4 の 1080p 55.46Hz (docs/baremetal.md の hdmi_timings) では行の番号は 0〜1080 で、1080 のまま 126us 止まっていた。
// 止まる区間が短すぎて待つ間に見落としそうなら、最後の 1/16 から (下の行を HVS が読む前に書き換えることがあるので、
// SetupVsyncLock() はこのときは合わせない)
inline VsyncWindow vsyncWindowFor(unsigned maxLine, uint32_t idleNs) {
    VsyncWindow w;
    w.endLine = idleNs >= 50000 ? maxLine : maxLine - maxLine / 16;
    w.topLines = 0;
    return w;
}

// フレームを終えてから写せるまで (合成と、写す前の準備) の時間のうち、重いフレームのものを覚える。VsyncPhaseLock::adaptLead() が、
// 軽いフレームが続いても重いフレームの分の lead を残すのに使う。
// 覚えるのは 2 番目に長かった時間 (1 回だけの外れ値は使わない)。kFrames フレームごとに区切り、前の区切りと今の区切りの長いほうを
// 使うので、重いフレームが来なくなれば、kFrames〜2 * kFrames フレーム (55Hz で 1〜2 分) で忘れる
class HeavyFrames {
public:
    static constexpr int32_t kMaxSlackNs = 5000000; // 残す分の上限 (5ms)
    static constexpr unsigned kFrames = 3600;
    // このフレームの時間を足し、重いフレームとの差を返す (0〜kMaxSlackNs)。learn が false なら、覚えずに差だけ返す
    int32_t slackNs(int32_t ns, bool learn = true) {
        if (!learn) return slack(ns);
        if (++n_ > kFrames) {
            n_ = 1;
            before_ = second_;
            first_ = second_ = 0;
        }
        if (ns > first_) {
            second_ = first_;
            first_ = ns;
        } else if (ns > second_) {
            second_ = ns;
        }
        return slack(ns);
    }

private:
    int32_t slack(int32_t ns) const {
        const int32_t d = (second_ > before_ ? second_ : before_) - ns;
        return d <= 0 ? 0 : d < kMaxSlackNs ? d : kMaxSlackNs;
    }
    int32_t first_ = 0, second_ = 0, before_ = 0;
    unsigned n_ = 0;
};

class VsyncPhaseLock {
public:
    // 合わせ始める差と、やめる差。ずらす量の上限 (kMaxStepPpm) より小さくして、周期の差をずらして埋められるときだけ合わせる。
    // 1 フレームの時間の平均 (1/16 ずつ寄せる) は、hdmi_timings で合わせた Pi 4 で ±80ppm ほど揺れた
    static constexpr uint32_t kEngagePpm = 400;  // 0.04%
    static constexpr uint32_t kReleasePpm = 500; // 0.05%
    // 1 フレームにずらす量の上限 (周期に対して)。音のたまり具合の調整 (比例で最大 0.5%) がこのずれを吸収すると、たまり具合が
    // 目標から 0.06/0.5 = 12% 下がる。stretchIfLow() が働く 25% 下がりまで余裕を残す
    static constexpr uint32_t kMaxStepPpm = 600;
    static constexpr int32_t kTargetWaitNs = 1000000; // 写すコアが窓を待つ時間の目標 (1ms)
    static constexpr int32_t kInitialLeadNs = 6000000; // フレームを終えてから窓までの時間の初め (6ms)
    static constexpr int32_t kMinLeadNs = 500000;      // その下限 (0.5ms)。上限は maxLead()
    static constexpr unsigned kWarmupFrames = 32; // 合わせ始める前に平均を取るフレーム数
    static constexpr int kGainShift = 3;      // 位相の差の 1/8 ずつずらす
    static constexpr int kLeadGainShift = 4;  // 待ち時間の差の 1/16 ずつ lead を変える
    static constexpr int32_t kLeadStepNs = 5000;      // 1 回に lead を変える量の上限 (5us)
    static constexpr int32_t kLeadLateStepNs = 20000; // 遅れたとき (待ち時間が負) に延ばす量の上限 (20us)
    static constexpr unsigned kPullFrames = 8; // 上限までずらすフレームがこれだけ続いたら、位相を寄せている途中とみる

    // フレームバッファが 2 枚 (vsyncFlipWaitNs())。setHdmiPeriod() の前に呼ぶ。
    // 窓に合わせて書く必要はないので、lead は半周期のまま変えない: 帰線から半周期たったところでフレームを終える。
    //   - 合成と写しが半周期までに終われば、次の帰線で出る。前の切り替えはもう効いているので、待たない
    //   - それより重いフレームが来ると、前の絵を 1 回だけ 2 度出し、そのあとは 1 つ後の帰線で出す状態になる。この状態では
    //     合成に 1 周期まで使えるので、重いフレームがまた来ても遅れない
    // 待ち時間に合わせて lead を変えることもできる (Pi 5、3840x1600、軽い画面で 11 分、置き換わるフレームは増えなかった) が、
    // 待ち時間の見積もりが外れると lead も外れるので、変えない
    void setTwoBuffers(bool on) { two_ = on; }
    // フレームバッファが 2 枚のときに correction() に渡す時間。untilWindowNs はフレームを終えたときの、次の窓までの時間、aheadNs は
    // そのときから次のフレームを始める予定の時刻 (基準の時刻から決まる) までの時間 (予定を過ぎていれば負)。
    // フレームを終える時刻は、合成と写しが重いと、コア 1 がコア 2 を待って、写し終わる時刻に引きずられる。それで合わせると、
    // 基準をいくらずらしても差が縮まず、基準だけが先へ進み続ける (Pi 5、3840x1600 の scanline,curve,mask で 7 分に 0.16 秒進み、
    // 絵が 8 枚、出ずに置き換わった。2026-12-28)。予定の時刻は、ずらした分だけ必ず動くので、これで合わせる。
    // 予定は、フレームを終えてほしい時刻 (窓の lead() 前) の 1/4 周期前に置く (X68000 の 1 フレームの処理にかかる分。Pi 5 で 2〜4ms)
    int32_t scheduleUntil(int32_t untilWindowNs, int64_t aheadNs) const {
        return two_ ? (int32_t)(untilWindowNs - aheadNs - (int64_t)(hdmiNs_ / 4)) : untilWindowNs;
    }

    // HDMI の周期 (ns)。0 なら合わせない
    void setHdmiPeriod(uint32_t ns) {
        hdmiNs_ = ns;
        engaged_ = false;
        avgNs16_ = 0;
        samples_ = 0;
        lead_ = two_ ? (int32_t)(ns / 2) : kInitialLeadNs;
        resetPull();
        if (ns != 0 && lead_ > maxLead()) lead_ = maxLead();
    }
    uint32_t hdmiPeriodNs() const { return hdmiNs_; }

    // コア 1 がフレームごとに呼ぶ。frameNs はこのフレームの X68000 の時間 (進めたサイクル数を時間にしたもの)。
    // 1 フレームの時間は命令の区切りでばらつくので、平均 (1/16 ずつ寄せる) で比べる。合わせるなら true
    bool updateGate(uint32_t frameNs) {
        if (hdmiNs_ == 0 || frameNs == 0) {
            resetPull();
            return engaged_ = false;
        }
        if (avgNs16_ == 0)
            avgNs16_ = (uint64_t)frameNs << 4;
        else
            avgNs16_ += (int64_t)frameNs - (int64_t)(avgNs16_ >> 4);
        // 平均がそろうまで (kWarmupFrames フレーム) は合わせない (電源を入れた直後のフレームは長さがまちまち)
        if (samples_ < kWarmupFrames) {
            samples_++;
            resetPull();
            return engaged_ = false;
        }
        const uint64_t avg = avgNs16_ >> 4;
        const uint64_t diff = avg > hdmiNs_ ? avg - hdmiNs_ : hdmiNs_ - avg;
        const uint64_t limit = (uint64_t)hdmiNs_ * (engaged_ ? kReleasePpm : kEngagePpm) / 1000000;
        engaged_ = diff <= limit;
        if (!engaged_) resetPull(); // 合わせ直したら、寄せている途中かを数え直す
        return engaged_;
    }
    bool engaged() const { return engaged_; }
    uint32_t averageFrameNs() const { return (uint32_t)(avgNs16_ >> 4); }

    // コア 1 が X68000 の 1 フレームを終えたときの、次の窓までの時間 (ns。HVS の行の番号から見積もる) から、次のフレームの
    // 時刻をずらす量 (ns。正なら遅らせる) を返す。窓の lead() 前にフレームを終えるよう合わせる。位相は周期でひと回り
    // するので、差は ±半周期に直す
    // 同じ向きに上限までずらすフレームが kPullFrames 続いている間 (位相を寄せている途中) は、adaptLead() は lead を変えない
    // (1 フレームだけの上限は、X68000 の処理時間の揺れでも起きる)
    int32_t correction(int32_t untilWindowNs) {
        if (hdmiNs_ == 0) return 0;
        const int64_t period = hdmiNs_;
        error_ = (int32_t)wrap((int64_t)untilWindowNs - lead_);
        int64_t step = (int64_t)error_ / (1 << kGainShift);
        const int64_t most = period * kMaxStepPpm / 1000000;
        const int dir = step > most ? 1 : step < -most ? -1 : 0;
        if (dir != 0 && dir == saturatedDir_) {
            if (saturated_ < kPullFrames) saturated_++;
        } else {
            saturated_ = dir != 0 ? 1 : 0; // 同じ向きに続いた数だけ数える (処理時間の揺れでは向きが変わる)
        }
        saturatedDir_ = dir;
        pulling_ = saturated_ >= kPullFrames;
        if (step > most) step = most;
        if (step < -most) step = -most;
        return (int32_t)step;
    }
    bool pulling() const { return pulling_; }

    // 写すコアが返した待ち時間 (ns。早く着いて待ったら正、窓を過ぎてから着いたら負で遅れた分) から、lead (フレームを終えて
    // から窓までの時間) を変える。待ち時間が目標より長ければ lead を短く (窓の近くで終える)、遅れたら長くする。フレームを
    // 終えてから写せるまで (合成の残り) にかかる時間に lead を合わせる。
    // 写すコアは半周期より長くは待たない (vsyncShouldWait())ので、待ち時間は ±半周期に収まり、早いか遅いかを取り違えない。
    // 待ち時間がどのフレームのものかは分からなくてよい (届くのが数フレーム遅れても、lead をゆっくり変えるので同じ向きに寄る)。
    // lead を速く動かすと、位相を合わせる側 (1 フレームに周期の kMaxStepPpm まで) が追いつかないので、1 回に kLeadStepNs まで。
    // 遅れたときは、合成が急に重くなった (画面モードやフィルタの切り替え、コア 0 の主ループが止まった) とみて kLeadLateStepNs まで
    // 位相を寄せている途中 (pulling()) は変えない: 寄せる間に窓をまたいで遅れたフレームで lead を延ばすと、寄せ終えたあとに
    // 長すぎる lead を少しずつ縮めることになり、合わせ終えるのが遅れる (Pi 4 で lead が 8.5ms まで延びた)
    // heavyKey: 0 でなければ、軽いフレームでも重いフレームの分を残す (HeavyFrames。GPU 版の video_filter=arcade_crt)。動きの少ない
    // 場面で lead が縮んだあと、場面が変わったときの重いフレームが窓に遅れるのを防ぐ。値 (画面の大きさと写し方ごとの番号。HeavyKey) が変わったら覚え直す
    void adaptLead(int32_t waitNs, uint32_t heavyKey = 0) {
        if (hdmiNs_ == 0 || pulling_ || two_) return;
        if (heavyKey != heavyKey_) {
            heavyKey_ = heavyKey;
            heavy_ = HeavyFrames();
        }
        if (heavyKey != 0) {
            // 時間は lead と待ち時間の差で測る。位相が lead に追いついていない間は、差が長く出るので覚えない
            const int32_t slack = heavy_.slackNs(lead_ - waitNs, error_ < kSettledNs && error_ > -kSettledNs);
            if (waitNs >= 0) waitNs -= slack;
        }
        // 待ち時間は ±半周期に収まっていて、正なら早い、負なら遅いと決まっているので、折り返さずに目標との差を使う
        int64_t d = ((int64_t)waitNs - kTargetWaitNs) / (1 << kLeadGainShift);
        if (d > kLeadStepNs) d = kLeadStepNs;
        const int32_t up = waitNs < 0 ? kLeadLateStepNs : kLeadStepNs; // 遅れたら速く延ばす
        if (d < -up) d = -up;
        int64_t lead = (int64_t)lead_ - d;
        const int64_t hi = maxLead();
        if (lead > hi) lead = hi;
        if (lead < kMinLeadNs) lead = kMinLeadNs;
        lead_ = (int32_t)lead;
    }
    int32_t lead() const { return lead_; }
    // lead の上限 (半周期)。lead が長すぎると、写すコアが前のフレームを写し終える前に次のフレームの合成が終わるはずの
    // 時刻が来て、合成が写し終えるのを待ち、どのフレームも 1 つ後の窓で写す状態に落ち着く (待ち時間は写し終えてから
    // 窓までになり、lead を変えても動かない)。lead が合成の残り + 目標の待ち時間ほどなら、写す時間が周期より短い限り
    // その状態にならないので、半周期で止める
    int32_t maxLead() const { return (int32_t)(hdmiNs_ / 2); }

private:
    int64_t wrap(int64_t e) const {
        const int64_t period = hdmiNs_;
        while (e > period / 2) e -= period;
        while (e < -period / 2) e += period;
        return e;
    }
    bool two_ = false; // setTwoBuffers()
    static constexpr int32_t kSettledNs = 300000;
    int32_t error_ = 0; // 最後の correction() の、位相と lead の差
    HeavyFrames heavy_;
    uint32_t heavyKey_ = 0;
    uint32_t hdmiNs_ = 0;
    uint64_t avgNs16_ = 0; // 1 フレームの時間の平均の 16 倍
    unsigned samples_ = 0;
    int32_t lead_ = kInitialLeadNs;
    bool engaged_ = false;
    void resetPull() {
        pulling_ = false;
        saturated_ = 0;
        saturatedDir_ = 0;
    }
    bool pulling_ = false;   // 位相を寄せている途中 (correction())
    unsigned saturated_ = 0; // 同じ向きに上限までずらしたフレームが続いた数 (kPullFrames まで)
    int saturatedDir_ = 0;   // 最後に上限までずらした向き (0 なら上限でなかった)
};

// 写すフレームの大きさと写し方。写す前の準備の時間がこれで変わる。srcW が 0 なら、覚えない (GPU 版の video_filter=arcade_crt でない)
struct HeavyShape {
    int srcW = 0, srcH = 0, dstW = 0, dstH = 0;
    bool direct = false; // GPU がフレームバッファに直接書く
    bool operator==(const HeavyShape& o) const {
        return srcW == o.srcW && srcH == o.srcH && dstW == o.dstW && dstH == o.dstH && direct == o.direct;
    }
};
// HeavyShape が変わるたびに変わる番号 (adaptLead() の heavyKey)。覚えないときは 0
class HeavyKey {
public:
    void set(const HeavyShape& s) {
        if (s == shape_) return;
        shape_ = s;
        if (s.srcW != 0 && ++serial_ == 0) serial_ = 1;
    }
    uint16_t key() const { return shape_.srcW != 0 ? serial_ : 0; }

private:
    HeavyShape shape_;
    uint16_t serial_ = 0;
};
// 写すコアがコア 1 に渡す待ち時間。同じフレームの組だと分かるように、番号と heavyKey を 1 つの 64 ビットで渡す
struct VsyncReport {
    int32_t waitNs;
    uint16_t seq, heavyKey;
    uint64_t pack() const { return (uint64_t)(uint32_t)waitNs | (uint64_t)seq << 32 | (uint64_t)heavyKey << 48; }
    static VsyncReport unpack(uint64_t v) { return {(int32_t)(uint32_t)v, (uint16_t)(v >> 32), (uint16_t)(v >> 48)}; }
};

// HVS の行の番号 (line、0〜maxLine) から、次の窓 (行の番号が maxLine になるとき) までの時間を見積もる。lineNs は 1 行の時間。
// すでに maxLine (窓の中) なら 0
inline int32_t vsyncUntilWindowNs(unsigned line, unsigned maxLine, uint32_t lineNs) {
    return line >= maxLine ? 0 : (int32_t)((maxLine - line) * lineNs);
}

// 写すコアが、窓までの時間 (untilWindowNs) を見て、窓を待つか。半周期より長いなら、窓を過ぎたばかり (遅れた) とみて
// 待たずに写す (ティアリングが出うる)。待つと、窓を待つ間に次のフレームの合成が遅れ、どのフレームも 1 つ後の窓で写す状態に
// 落ち着いて、そこから抜けない (Pi 4 で起きた)。位相が合っていれば、写すコアは窓の kTargetWaitNs 前に着く
inline bool vsyncShouldWait(int32_t untilWindowNs, uint32_t periodNs) { return untilWindowNs <= (int32_t)(periodNs / 2); }

// フレームバッファが 2 枚のとき (hdmi_mode=) に、コア 1 に返す待ち時間 (VsyncPhaseLock::adaptLead())。
// 裏に書き終えてから切り替えるので、窓に遅れても絵はずれない。1 つ後の帰線で出るだけなので、半周期より長く待っても遅れとは
// みなさない (みなすと lead が上限まで延び、前の切り替えが効くのをいつも待つことになって、表示がさらに遅れる)。
// 遅れは、前の絵を 2 回以上出したとき (repeated) だけ。
// untilWindowNs: 書き終えてから次の帰線まで。blockedNs: 書く前に、前の切り替えが効くのを待った時間
inline int32_t vsyncFlipWaitNs(int32_t untilWindowNs, int64_t blockedNs, uint32_t periodNs, bool repeated) {
    if (repeated) {
        const int32_t late = (int32_t)periodNs - untilWindowNs; // 見落とした帰線からの時間
        return late > 0 ? -late : -1;
    }
    const int64_t ns = untilWindowNs + blockedNs;
    return ns > (int64_t)periodNs * 2 ? (int32_t)(periodNs * 2) : (int32_t)ns;
}

// ns の端数を持ち越して、us の刻みに直す (コア 1 が baseTicks をずらすのに使う)
class NsAccumulator {
public:
    // ns を足し、us の整数分を返す (残りは持ち越す)
    int64_t addNs(int64_t ns) {
        acc_ += ns;
        const int64_t us = acc_ / 1000;
        acc_ -= us * 1000;
        return us;
    }

private:
    int64_t acc_ = 0;
};

} // namespace platform
