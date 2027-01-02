// hdmi_mode= (Pi 5) のモードの名前とタイミング、初めてのモードの確かめの記録。計算だけで、ハードウェアには触らない (ホストで試験する)。
// 使う側は hdmi_mode.cpp、信号を出す側は hdmi_signal.h。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

namespace platform {

struct HdmiMode {
    uint32_t width = 0, hFront = 0, hSync = 0, hBack = 0;  // 横 (画素): 絵、前の帰線、同期、後ろの帰線
    uint32_t height = 0, vFront = 0, vSync = 0, vBack = 0; // 縦 (行)
    uint32_t clockKHz = 0;                                  // ピクセルクロック
    bool hSyncPositive = true, vSyncPositive = true;
    uint8_t vic = 0; // CEA-861 のモードの番号 (0 はなし)
    // AVI InfoFrame の PB2 (CTA-861): 絵の形は信号と同じ (R = 8)。縦横比 (M) は、VIC がなく、形が 16:9 のときだけ書く (M = 2)。VIC があれば
    // それで決まる。4:3 でも 16:9 でもない形は M では表せない。9 つの数で書いた試験用のモードも VIC がないので、16:9 なら書く (画素は正方形とみなす)
    uint8_t aviAspect() const { return vic == 0 && width * 9 == height * 16 ? 0x28 : 0x08; }
    bool sameTiming(const HdmiMode& m) const {
        return width == m.width && hFront == m.hFront && hSync == m.hSync && hBack == m.hBack && height == m.height && vFront == m.vFront &&
               vSync == m.vSync && vBack == m.vBack && clockKHz == m.clockKHz;
    }
    uint32_t hTotal() const { return width + hFront + hSync + hBack; }
    uint32_t vTotal() const { return height + vFront + vSync + vBack; }
    // 1 フレームの時間 (ns。四捨五入)
    uint32_t periodNs() const {
        return clockKHz == 0 ? 0 : (uint32_t)(((uint64_t)hTotal() * vTotal() * 1000000u + clockKHz / 2) / clockKHz);
    }
};

// EDID の詳細タイミング (18 バイト。VESA E-EDID 1.4 の 3.10.2) からモードを作る。初めの 1 つが、モニターの推奨のタイミング。
// 読めない形 (飛び越し走査、枠つき、アナログか複合の同期、数の抜け) なら false で、m は空
inline bool hdmiModeFromDetailed(const uint8_t* d, HdmiMode& m) {
    m = HdmiMode();
    const uint32_t clock = d[0] | (uint32_t)d[1] << 8;
    if (clock == 0 || (d[17] & 0x98) != 0x18 || d[15] != 0 || d[16] != 0) return false;
    HdmiMode t;
    t.clockKHz = clock * 10;
    t.width = d[2] | (uint32_t)(d[4] >> 4) << 8;
    const uint32_t hBlank = d[3] | (uint32_t)(d[4] & 15) << 8;
    t.height = d[5] | (uint32_t)(d[7] >> 4) << 8;
    const uint32_t vBlank = d[6] | (uint32_t)(d[7] & 15) << 8;
    t.hFront = d[8] | (uint32_t)(d[11] >> 6) << 8;
    t.hSync = d[9] | (uint32_t)(d[11] >> 4 & 3) << 8;
    t.vFront = d[10] >> 4 | (uint32_t)(d[11] >> 2 & 3) << 4;
    t.vSync = (d[10] & 15) | (uint32_t)(d[11] & 3) << 4;
    if (t.width == 0 || t.height == 0 || t.hFront == 0 || t.hSync == 0 || t.vFront == 0 || t.vSync == 0 ||
        hBlank <= t.hFront + t.hSync || vBlank <= t.vFront + t.vSync)
        return false;
    t.hBack = hBlank - t.hFront - t.hSync;
    t.vBack = vBlank - t.vFront - t.vSync;
    t.vSyncPositive = (d[17] & 4) != 0, t.hSyncPositive = (d[17] & 2) != 0;
    m = t;
    return true;
}
// hdmi_mode= の値が、モニターの推奨のタイミングを使うものか。native はそのまま、native-55 は周期を 55.46Hz にする (hdmiNative55())
enum HdmiNative { HDMI_NATIVE_NO = 0, HDMI_NATIVE_EXACT, HDMI_NATIVE_55 };
inline HdmiNative hdmiNativeKind(const char* s) {
    const char* a = "native";
    while (*a != 0 && *a == *s) a++, s++;
    if (*a != 0) return HDMI_NATIVE_NO;
    if (*s == 0) return HDMI_NATIVE_EXACT;
    a = "-55";
    while (*a != 0 && *a == *s) a++, s++;
    return *a == 0 && *s == 0 ? HDMI_NATIVE_55 : HDMI_NATIVE_NO;
}
// 画素と行の数は変えずに、周期を X68000 の 31kHz のモード (55.46Hz) に合わせる。もともとそれより速くなければ false (m は変えない)
constexpr uint32_t kHdmiX68kPeriodNs = 18031746;
// lines と pixels は縦と横の合計。今より大きければ、後ろの帰線を足して延ばす (0 なら今のまま)。周期は同じで、ピクセルクロックだけが変わる
inline bool hdmiSlowTo55(HdmiMode& m, uint32_t lines = 0, uint32_t pixels = 0) {
    const uint32_t v = m.vTotal(), h = m.hTotal();
    if (lines == 0) lines = v;
    if (pixels == 0) pixels = h;
    if (lines < v || pixels < h) return false;
    const uint64_t kHz = ((uint64_t)pixels * lines * 1000000u + kHdmiX68kPeriodNs / 2) / kHdmiX68kPeriodNs;
    if (kHz == 0 || kHz >= m.clockKHz) return false;
    m.vBack += lines - v;
    m.hBack += pixels - h;
    m.clockKHz = (uint32_t)kHz;
    m.vic = 0;
    return true;
}
// ピクセルクロックの整数倍が、Wi-Fi の 2.4GHz 帯 (2400〜2483.5MHz) か、5GHz の ch 36〜48 (5170〜5250MHz) に入るか、8MHz 以内まで近いか。
// 観測 F (2027-01-01、1920x1200 の内蔵の画面、ch 40、幅 80MHz、#796): 154.228MHz (34 倍が 5243.8MHz) では Wi-Fi がほとんど通じなくなり、
// 155.736、155.975、159.718MHz (どの倍数も帯域に入らない) では悪くならなかった。測ったのは ch 40 だけなので、分かったのは 5GHz の
// ch 36〜48 の側だけ。2.4GHz 帯を避けるのと、余白の 8MHz は、実測ではなく自分で決めた (どれだけ離れれば足りるかは測っていない。
// 159.718MHz は、15 倍が 2395.8MHz なので、ここでは「近い」とみなすが、2.4GHz で実際に悪くなるかは分からない)
inline bool hdmiNearWifi(uint32_t kHz) {
    static const struct { uint32_t low, high; } kBands[] = {{2400000 - 8000, 2483500 + 8000}, {5170000 - 8000, 5250000 + 8000}};
    for (const auto& b : kBands)
        if (kHz != 0 && (b.low + kHz - 1) / kHz * kHz <= b.high) return true;
    return false;
}
// モニターが受けられる範囲 (EDID 1.4 の Display Range Limits)。0 の欄は書いていないとみなす (記述そのものがなければ、どれも 0)
struct HdmiRange {
    uint32_t vMin = 0, vMax = 0, hMin = 0, hMax = 0, clockMHz = 0; // Hz、Hz、kHz、kHz、MHz
    // 書いてある制限を、どれも守っているか。1 つも書いていなければ true。下限が上限より大きければ、守れる周波数がないので false
    bool allows(const HdmiMode& m) const {
        const uint32_t h = m.clockKHz * 1000 / m.hTotal(), v = (uint32_t)((uint64_t)m.clockKHz * 1000000 / ((uint64_t)m.hTotal() * m.vTotal()));
        return within(v, vMin, vMax) && within(h, hMin, hMax) && (clockMHz == 0 || m.clockKHz <= clockMHz * 1000);
    }

private:
    static bool within(uint32_t value, uint32_t min, uint32_t max) {
        return value >= min * 1000 && (max == 0 || value <= max * 1000);
    }
};
// native-55 の形: 倍数が Wi-Fi に近ければ、横の後ろの帰線を、避けられるところまで 2 画素ずつ延ばす。横の合計の 2% までに見つからなければ
// 延ばさない (クロックの低いモニターでは、どうしても入る)。延ばすとモニターの範囲を外れるときも延ばさない
// (周期と行の数は同じなので、横と縦の周波数は変わらず、クロックだけが上がる)。
// lines か pixels があれば (試験用)、選ばずにその形にする
inline bool hdmiNative55(HdmiMode& m, const HdmiRange& range, uint32_t lines = 0, uint32_t pixels = 0) {
    if (lines != 0 || pixels != 0) return hdmiSlowTo55(m, lines, pixels);
    const uint32_t h = m.hTotal();
    for (uint32_t add = 0; add <= h / 50; add += 2) {
        HdmiMode t = m;
        if (!hdmiSlowTo55(t, 0, h + add) || !range.allows(t)) break;
        if (hdmiNearWifi(t.clockKHz)) continue;
        m = t;
        return true;
    }
    return hdmiSlowTo55(m);
}
// 試験用の pix68k_hdmi_vtotal= と pix68k_hdmi_htotal= に書ける数 (#796 で 1920x1200 の画面のために選んだもの。2250 は、その画面の元の形)
inline bool hdmiTestLines(uint32_t lines) { return lines == 1250 || lines == 1280 || lines == 1337; }
inline bool hdmiTestPixels(uint32_t pixels) { return pixels == 2250 || pixels == 2272; }

// 出ている信号の、ハードウェアから読んだ値。h1 などの並びは hdmi_signal.cpp の OUT_H1、OUT_H2、GEN_V1、GEN_V2
struct HdmiShown {
    uint32_t pixels = 0, periodNs = 0; // 数えた 1 フレームの画素の数と時間
    uint32_t h1 = 0, h2 = 0;           // 前の帰線 << 16 | 同期の向き (bit 14、15) | 幅、後ろの帰線 << 16 | 同期
    uint32_t v1 = 0, v2 = 0;           // 後ろの帰線 << 16 | 同期、前の帰線 << 16 | 高さ
};
constexpr uint32_t kHdmiSyncBits = 0xc000; // h1 の同期の向き
// ファームウェアが、もう m のとおりに出しているか。数えた値だけでは、帰線の中の分け方の違いが分からないので、タイミングの設定も比べる。
// 同期の向きは、違っていても切り替えて変えるものではない (いつも正で出す) ので比べない。
// 時間の差は 0.05% まで同じとみなす (60Hz と 59.94Hz は 0.1% 違う)
enum HdmiSame { HDMI_DIFFERENT = 0, HDMI_SAME, HDMI_SAME_UNKNOWN }; // UNKNOWN は、読んだ値がおかしくて比べられない
inline HdmiSame hdmiSameTiming(const HdmiMode& m, const HdmiShown& s) {
    if (s.periodNs < 5000000 || s.periodNs > 100000000) return HDMI_SAME_UNKNOWN; // 10〜200Hz の外
    const uint32_t set[] = {s.pixels, s.h1, s.h2, s.v1, s.v2};
    for (uint32_t v : set)
        if (v == 0 || v == 0xffffffff) return HDMI_SAME_UNKNOWN;
    const uint32_t want = m.periodNs(), off = want > s.periodNs ? want - s.periodNs : s.periodNs - want;
    const bool same = s.pixels == m.hTotal() * m.vTotal() && off <= want / 2000 && (s.h1 & ~kHdmiSyncBits) == (m.hFront << 16 | m.width) &&
                      s.h2 == (m.hBack << 16 | m.hSync) && s.v1 == (m.vBack << 16 | m.vSync) && s.v2 == (m.vFront << 16 | m.height);
    return same ? HDMI_SAME : HDMI_DIFFERENT;
}

// モニターの EDID から見て、m を出してよいか。よければ nullptr、だめなら英語の理由。kind は hdmi_mode= の種類、preferred は EDID の推奨。
// 範囲の記述がなくてもよいのと、負の同期でもよいのは、native と native-55 で、推奨から作ったタイミングのときだけ。ほかのモードは、
// たまたま推奨と同じでも許さない
inline const char* hdmiEdidRefusal(HdmiNative kind, const HdmiMode& m, const HdmiMode& preferred, const HdmiRange& range) {
    // native は推奨そのものなので、範囲は見ない (書いていないモニターもある)
    if (kind == HDMI_NATIVE_EXACT && preferred.sameTiming(m)) return nullptr;
    // native-55 はクロックを 55.46Hz まで下げたもの (後ろの帰線を延ばしたものも含む) なので、書いてある範囲は守る
    // (一部だけでも)。書いてない分は、受けるかを出してみるまで分からないので、使う側の確かめ (3 分以内に設定メニューを開く) に任せる
    HdmiMode slow = preferred;
    const bool shape = kind == HDMI_NATIVE_55 && hdmiSlowTo55(slow, m.vTotal(), m.hTotal()) && slow.sameTiming(m);
    if (!shape && (!m.hSyncPositive || !m.vSyncPositive)) return "negative sync is not supported";
    // ほかのモードは、上限が 3 つとも書いてあるときだけ
    if (!shape && range.clockMHz == 0) return "the EDID has no range limits";
    const bool enough = shape || (range.vMax != 0 && range.hMax != 0);
    return enough && range.allows(m) ? nullptr : "the monitor does not support this timing";
}

// 名前 (2560x1080 など) か、「横,前,同期,後,縦,前,同期,後,kHz」の 9 つの数 (試験用。同期は正) からモードを作る。
// 読めないか、範囲を外れていれば false
inline bool hdmiParseMode(const char* s, HdmiMode& m) {
    m = HdmiMode();
    if (s == nullptr) return false;
    static const struct {
        const char* name;
        uint32_t v[9];
        uint8_t vic;
    } kNamed[] = {
        // CEA-861 の VIC 90 (2560x1080 60Hz、64:27)
        {"2560x1080", {2560, 248, 44, 148, 1080, 4, 5, 11, 198000}, 90},
        // 縦横比 2.4。帰線は CVT の reduced blanking を目安にした。X68000 の 31kHz のモードと同じ 55.46Hz
        {"2880x1200", {2880, 48, 32, 80, 1200, 3, 10, 27, 209054}, 0},
        // 縦横比 2.4。帰線は同じ決め方。55.46Hz と、試験用の 50Hz (340MHz を超えない)
        {"3840x1600", {3840, 48, 32, 80, 1600, 3, 10, 29, 364247}, 0},
        {"3840x1600-50", {3840, 48, 32, 80, 1600, 3, 10, 25, 327600}, 0},
        // 4K。帰線は CTA-861 の 3840x2160 60Hz (VIC 97) と同じで、ピクセルクロックだけを下げて 55.46Hz にする。帰線を詰めると (CVT の reduced
        // blanking を目安にすると 491.8MHz) クロックは 1 割下がるが、1 行の時間はほとんど変わらないので、絵を読む速さは楽にならない。テレビや
        // プロジェクターは、CTA のモードに合う行と画素の数しか受けないことがあるので、形を保つほうを選んだ
        {"3840x2160", {3840, 176, 88, 296, 2160, 8, 10, 72, 549032}, 0},
        // 試験用: 標準の 60Hz (VIC 97)。まだ実機で確かめていないので、映らなくてもモニターのせいとは決められない
        {"3840x2160-60", {3840, 176, 88, 296, 2160, 8, 10, 72, 594000}, 97},
    };
    uint32_t v[9] = {0};
    bool found = false;
    for (const auto& n : kNamed) {
        const char *a = n.name, *b = s;
        while (*a != 0 && *a == *b) a++, b++;
        if (*a != 0 || *b != 0) continue;
        for (int i = 0; i < 9; i++) v[i] = n.v[i];
        m.vic = n.vic;
        found = true;
    }
    if (!found) {
        for (int i = 0; i < 9; i++) {
            if (*s < '0' || *s > '9') return false;
            while (*s >= '0' && *s <= '9') {
                v[i] = v[i] * 10 + (uint32_t)(*s++ - '0');
                if (v[i] > 1000000) return false;
            }
            if (*s != (i < 8 ? ',' : 0)) return false;
            if (i < 8) s++;
        }
    }
    // 書き間違いを断るための、おおまかな範囲。ハードウェアで出せるかは hdmi_signal::CheckMode() が見る。600MHz は HDMI 2.0 の上限
    for (uint32_t x : v)
        if (x == 0) return false;
    if (v[0] < 640 || v[0] > 4096 || v[4] < 480 || v[4] > 2160 || v[8] < 25000 || v[8] > 600000) return false;
    for (int i = 1; i < 8; i++)
        if (i != 4 && v[i] > 1000) return false;
    m.width = v[0], m.hFront = v[1], m.hSync = v[2], m.hBack = v[3];
    m.height = v[4], m.vFront = v[5], m.vSync = v[6], m.vBack = v[7];
    m.clockKHz = v[8];
    return true;
}

// ピクセルクロックを作る値 (Pi 5。クロック = F x 13.5MHz / (5 x D)。F は 20 ビットが小数)。作れなければ false。
// D は、F x 13.5MHz が 4000MHz 以上になるいちばん小さい数にする。hdmi_signal.cpp の観測 A では、どのモードでも 4000〜5940MHz に入っていた
inline bool hdmiClockFor(uint32_t kHz, uint32_t& f, uint32_t& d) {
    for (d = 1; d < 16; d++) {
        const uint64_t k = (uint64_t)kHz * 5 * d;
        if (k < 4000000) continue;
        f = (uint32_t)(((k << 20) + 6750) / 13500);
        return k <= 5940000;
    }
    return false;
}

// pix68k.cfg の hdmi_mode= を初めて使うときの確かめ。映らないモニターで元に戻れるように、切り替える前に hdmi_mode.txt に
// 「trying 名前 モニター」と書き、画面が見えていると分かったら「ok 名前 モニター」に書き換える。「モニター」は hdmiRecordKey() が作り、
// 違うモニターか口につなぎ替えたときと、native と native-55 で出すタイミングが変わったときは、確かめからやり直す
enum HdmiTrial {
    HDMI_TRIAL_NEW = 0,    // 初めて (前に試したのは別のモード): 切り替えて確かめを待つ
    HDMI_TRIAL_FAILED,     // 前に切り替えたが、確かめられなかった: 切り替えない
    HDMI_TRIAL_OK,         // 確かめてある
    HDMI_TRIAL_UNREADABLE, // 記録があるのに読めない: 前に映らなかったのかもしれないので、切り替えない
};
enum HdmiRecord { HDMI_RECORD_NONE = 0, HDMI_RECORD_READ, HDMI_RECORD_ERROR }; // ファイルがない、読めた、読めなかった
// t が word で始まれば、その続き。違えば nullptr
inline const char* hdmiAfter(const char* t, const char* word) {
    while (*word != 0) if (*t++ != *word++) return nullptr;
    return t;
}
// text は読めたときの中身、name は「名前 モニター」
inline HdmiTrial hdmiTrialState(HdmiRecord record, const char* text, const char* name) {
    if (record == HDMI_RECORD_NONE) return HDMI_TRIAL_NEW;
    if (record != HDMI_RECORD_READ) return HDMI_TRIAL_UNREADABLE;
    const char* ok = hdmiAfter(text, "ok ");
    if (ok == nullptr) ok = hdmiAfter(text, "ok1 "); // 確かめてあり、続けて 1 回か 2 回、起動の途中で止まった (hdmiGuardPlan())
    if (ok == nullptr) ok = hdmiAfter(text, "ok2 ");
    const char* rest = ok != nullptr ? ok : hdmiAfter(text, "trying ");
    if (rest == nullptr) rest = hdmiAfter(text, "start ");
    if (rest == nullptr) rest = hdmiAfter(text, "start1 ");
    if (rest == nullptr) rest = hdmiAfter(text, "start2 ");
    if (rest == nullptr) rest = hdmiAfter(text, "check "); // CheckMode() の途中で止まった (HdmiBootGuard)
    if (rest == nullptr) return HDMI_TRIAL_UNREADABLE; // 空か、壊れている
    rest = hdmiAfter(rest, name);
    if (rest == nullptr || (*rest != 0 && *rest != '\r' && *rest != '\n' && *rest != ' ')) return HDMI_TRIAL_NEW;
    return ok != nullptr ? HDMI_TRIAL_OK : HDMI_TRIAL_FAILED;
}

// 確かめてあるモードで起動するときの守り。モニターを調べる前に記録を「ok」から「start」に替えてウォッチドッグを動かし、X68000 が動いて
// 主ループが回り始めたら「ok」に戻して止める。途中で止まると、ウォッチドッグの再起動のあとに「start」が残っているので、その起動では切り替えない。
// そのとき「ok1」にして、次の起動でまた切り替える (たまに止まるだけなら、何もしなくても元に戻る)。「ok1」からの起動 (「start1」) も止まったら
// 「ok2」、「ok2」からの起動 (「start2」) も止まったら「trying」にして、hdmi_mode.txt を消すまで切り替えない。起動の途中で電源を切ったときも、
// 止まったのと区別できないので数える。ただし、起動の組み合わせのメニューが操作を待つ間は守らず、数えない (HdmiBootGuard::pause())
enum HdmiGuard {
    HDMI_GUARD_NONE = 0, // 確かめてあるモードではない (hdmiTrialState() が決める)
    HDMI_GUARD_ARM,      // write と書いてから切り替える。断ったときと、起動の途中で再起動するときは back に戻す
    HDMI_GUARD_STOPPED,  // 前の起動が途中で止まった: write と書き、この起動では切り替えない
    HDMI_GUARD_GIVE_UP,  // 続けて 3 回止まった: write と書き、もう切り替えない
};
struct HdmiGuardPlan {
    HdmiGuard what = HDMI_GUARD_NONE;
    const char *write = nullptr, *back = nullptr; // 記録の初めの語
    const char* rest = nullptr;                   // 記録の続き (「名前 モニター」。text の中を指す)
};
// text は読めたときの記録の中身、mode は hdmi_mode= の名前。モニターはまだ分からないので見ない
inline HdmiGuardPlan hdmiGuardPlan(HdmiRecord record, const char* text, const char* mode) {
    static const struct {
        const char* word;
        HdmiGuardPlan plan;
    } kPlans[] = {
        {"ok ", {HDMI_GUARD_ARM, "start", "ok", nullptr}},
        {"ok1 ", {HDMI_GUARD_ARM, "start1", "ok1", nullptr}},
        {"ok2 ", {HDMI_GUARD_ARM, "start2", "ok2", nullptr}},
        {"start ", {HDMI_GUARD_STOPPED, "ok1", nullptr, nullptr}},
        {"start1 ", {HDMI_GUARD_STOPPED, "ok2", nullptr, nullptr}},
        {"start2 ", {HDMI_GUARD_GIVE_UP, "trying", nullptr, nullptr}},
    };
    if (record != HDMI_RECORD_READ) return {};
    for (const auto& p : kPlans) {
        const char* const rest = hdmiAfter(text, p.word);
        const char* const end = rest != nullptr ? hdmiAfter(rest, mode) : nullptr;
        if (end == nullptr || *end != ' ') continue;
        HdmiGuardPlan plan = p.plan;
        plan.rest = rest;
        return plan;
    }
    return {};
}

// 信号を出し、画面を作り直すまでの手順と、失敗したときの記録の扱い。Env が持つもの:
//   bool record(const char* word)  hdmi_mode.txt に word (trying か ok) を書く
//   bool forget()                  記録を消す (hdmiForget())
//   HdmiStart start()              信号を出す
//   bool resize()                  出した大きさで画面を作り直す
enum HdmiStart {
    HDMI_START_OK = 0,   // 出せた
    HDMI_START_KEPT,     // 何も変える前に断った。ファームウェアの画面のまま
    HDMI_START_RESTORED, // 信号を変えたが出せず、ファームウェアの画面に戻した
    HDMI_START_BROKEN,   // 出せず、ファームウェアの画面に戻せたかも分からない
};
enum HdmiSwitch {
    HDMI_SWITCHED = 0,
    HDMI_NOT_RECORDED, // trying と書けないので、切り替えなかった (映らないときに戻れなくなる)
    HDMI_KEPT,         // ファームウェアの画面のまま
    HDMI_RESTORED,     // 出せず、ファームウェアの画面に戻した
    HDMI_RESTART,      // 画面が出ないので、すぐ再起動する
    HDMI_STOP,         // 画面が出ないが、記録を変えられない。再起動すると同じ失敗を繰り返すので、止まる
};
// 記録を消す。hdmi_mode.txt がなければ hdmi_mode.new を読む (書き換えの途中で電源が切れたとき) ので、両方を消す。.new を先に消し、
// 消せなければ .txt に触らない (.txt だけを消すと、.new の古い記録が使われる)。
// files.remove(bool fresh) は .new (true) か .txt (false) を消し、もうなければ true を返す
template <class Files> bool hdmiForget(Files& files) { return files.remove(true) && files.remove(false); }
// 画面が出せずに再起動する前の記録。確かめてあったモードなら消して、次の起動で確かめからやり直す (モニターが抜けていたなど、1 回だけの
// 失敗かもしれない)。確かめていなければ trying のままにして、次の起動では切り替えない。なので、続けて失敗しても再起動は 2 回まで。
// 消すのも trying と書くのもできなければ false。次の起動でも同じモードに切り替えるので、使う側は再起動しない
template <class Env> bool hdmiMarkFailed(Env& env, bool confirmed) { return !confirmed || env.forget() || env.record("trying"); }
template <class Env> HdmiSwitch hdmiSwitch(Env& env, bool fromConfig, HdmiTrial trial) {
    const bool confirmed = trial == HDMI_TRIAL_OK;
    if (fromConfig && !confirmed && !env.record("trying")) return HDMI_NOT_RECORDED;
    const HdmiStart started = env.start();
    // 映らなかったのではないので、初めてなら、次の起動でまた試せるように、呼んだ側が記録を消す。ここで消すと、このあと起動の途中で
    // 止まるたびに、ウォッチドッグの再起動と切り替えを繰り返すので、消すのは主ループが回り始めてから
    if (started == HDMI_START_KEPT) return HDMI_KEPT;
    if (started == HDMI_START_RESTORED) return HDMI_RESTORED; // 記録はそのまま (初めてなら trying なので、次の起動では切り替えない)
    if (started == HDMI_START_OK && env.resize()) return HDMI_SWITCHED;
    return !fromConfig || hdmiMarkFailed(env, confirmed) ? HDMI_RESTART : HDMI_STOP;
}

// 起動の守りと記録の移り変わり。使う側 (CKernel::SetupHdmiMode()) は、次の順に呼ぶ:
//   begin()   記録を読み、CheckMode() を呼んでよいかを決める。よければ、記録を書き替えてウォッチドッグを動かしてある
//   trial()   CheckMode() が通ったあと、モニターまで見て、確かめてあるモードかを決める
//   refuse()  CheckMode() のあとに断ったとき。switched()  hdmiSwitch() のあと
//   poll()    主ループが 3 秒回ってから毎回。end(env, false)  起動の途中で頼まれた再起動の前
// 確かめてあるモードは「start」で主ループまで守る。初めてのモードと、確かめられなかった記録があるとき (モニターが替わったかを調べる) は、
// CheckMode() の間だけ「check 名前 -」と書いて守る。「check」が残っていたら、そこで止まったので、消すまで CheckMode() も呼ばない。
// Env が持つもの:
//   HdmiRecord read(char (&text)[64])  hdmi_mode.txt を読む
//   bool write(const char* line)       hdmi_mode.txt に 1 行書く (改行は付けていない)
//   bool forget()                      記録を消す
//   void watch(bool on)                ウォッチドッグを動かすか延ばす (true)、やめる (false)
//   bool answers()                     ファームウェアに問い合わせて、正しい答えが返った
enum HdmiBegin {
    HDMI_BEGIN_GUARDED = 0,  // 守っている。CheckMode() に進む
    HDMI_BEGIN_UNGUARDED,    // 確かめてあるモードだが、記録を書けないので守らずに進む (守ると、止まるたびに再起動を繰り返す)
    HDMI_BEGIN_STOPPED,      // ここから下は、CheckMode() も呼ばずに断る。前の起動が途中で止まった: 今回だけ
    HDMI_BEGIN_GIVE_UP,      // 続けて 3 回止まった
    HDMI_BEGIN_CHECK_HUNG,   // CheckMode() の途中で止まった
    HDMI_BEGIN_UNREADABLE,   // 記録を読めない
    HDMI_BEGIN_NOT_RECORDED, // 初めてのモードなのに、記録を書けない
};
class HdmiBootGuard {
public:
    bool on() const { return on_; }
    void drop() { on_ = checking_ = false; } // 記録は呼んだ側が決めた
    template <class Env> HdmiBegin begin(Env& env, const char* mode) {
        found_ = env.read(record_);
        const HdmiGuardPlan plan = hdmiGuardPlan(found_, record_, mode);
        if (plan.what != HDMI_GUARD_NONE) {
            join(key_, plan.rest, nullptr);
            const bool written = write(env, plan.write);
            if (plan.what != HDMI_GUARD_ARM) return plan.what == HDMI_GUARD_STOPPED ? HDMI_BEGIN_STOPPED : HDMI_BEGIN_GIVE_UP;
            if (!written) return HDMI_BEGIN_UNGUARDED;
            start(env, plan.write, plan.back, plan.back);
            return HDMI_BEGIN_GUARDED;
        }
        if (hdmiTrialState(found_, record_, "") == HDMI_TRIAL_UNREADABLE) return HDMI_BEGIN_UNREADABLE;
        const char* const hung = found_ == HDMI_RECORD_READ ? hdmiAfter(record_, "check ") : nullptr;
        const char* const end = hung != nullptr ? hdmiAfter(hung, mode) : nullptr;
        if (end != nullptr && (*end == 0 || *end == ' ' || *end == '\r' || *end == '\n')) return HDMI_BEGIN_CHECK_HUNG;
        join(key_, mode, "-");
        if (!write(env, "check")) return HDMI_BEGIN_NOT_RECORDED;
        start(env, "check", nullptr, nullptr);
        checking_ = true;
        return HDMI_BEGIN_GUARDED;
    }
    // key は「名前 モニター」
    HdmiTrial trial(const char* key) const { return hdmiTrialState(found_, record_, key); }
    // 切り替えずに進む。「check」なら記録を元に戻して終える。「start」なら主ループまで守り続ける
    // 元に戻せなければ false (「check」が残るので、消すまで使わない)
    template <class Env> bool refuse(Env& env) {
        if (!checking_) return true;
        drop();
        char line[64];
        join(line, record_, nullptr);
        const bool restored = found_ == HDMI_RECORD_READ ? env.write(line) : env.forget();
        env.watch(false);
        return restored;
    }
    // hdmiSwitch() の結果で、このあとの守り方を決める。fromConfig でなければ記録がなく、ウォッチドッグで再起動すると繰り返すので守らない。
    // 戻す値は refuse() と同じ
    template <class Env> bool switched(Env& env, HdmiSwitch result, bool fromConfig, bool confirmed, const char* key) {
        after_ = "ok";
        if (result == HDMI_NOT_RECORDED) return refuse(env);
        const bool kept = result == HDMI_KEPT || result == HDMI_RESTORED;
        if (fromConfig && confirmed && (kept || result == HDMI_SWITCHED)) return true; // 主ループまで守り続ける
        drop();
        if (!kept) return true; // 出せたのなら、確かめ (HdmiRevert) が見る。出せなかったのなら、すぐ再起動する
        if (!fromConfig) {
            env.watch(false);
            return true;
        }
        // 元の画面のまま動き続ける。ファームウェアが答えなくなって失敗したのなら、このあとの問い合わせで止まるので、主ループまで守る。
        // 何も変える前に断ったのなら、そのあと記録を消す (次の起動でまた試す)
        join(key_, key, nullptr);
        const char* const word = result == HDMI_KEPT ? "" : nullptr;
        start(env, "trying", word, word);
        return true;
    }
    // 守りを終える: 記録を決め、ウォッチドッグを止める。running は、主ループが回っている (false なら起動の途中で再起動する)。
    // 記録を書けなければ「start」のまま残るので、次の起動だけ切り替えない
    template <class Env> void end(Env& env, bool running) {
        if (!on_) return;
        if (checking_) {
            refuse(env);
            return;
        }
        env.watch(true); // 書く間
        drop();
        const char* const word = running ? after_ : back_;
        if (word != nullptr) {
            if (word[0] != 0) write(env, word);
            else env.forget();
        }
        env.watch(false);
    }
    // 起動の組み合わせのメニューが操作を待つ間は、止まっているのではないので休む: 記録を守る前に戻し、ウォッチドッグを止める。その間に電源を
    // 切っても数えない。記録を戻すのにウォッチドッグだけ動かしておくと、止まったときに数えずに繰り返す
    template <class Env> void pause(Env& env) {
        if (!on_ || back_ == nullptr) return;
        end(env, false);
        paused_ = true;
    }
    // 記録を書けなければ、守らずに false (begin() と同じ)
    template <class Env> bool resume(Env& env) {
        if (!paused_) return true;
        paused_ = false;
        if (!write(env, arm_)) return false;
        start(env, arm_, after_, back_);
        return true;
    }
    // ファームウェアが答えると確かめてから終える。答えが正しくなければ、守ったまま 1 秒おきに聞き直す (問い合わせから戻らなくなれば、
    // ウォッチドッグが再起動する)。初めて正しくなかったときだけ false
    template <class Env> bool poll(Env& env, uint64_t now, uint64_t second) {
        if (!on_ || now < next_) return true;
        if (env.answers()) {
            end(env, true);
            return true;
        }
        next_ = now + second;
        const bool first = !failed_;
        failed_ = true;
        return !first;
    }

private:
    // a の 1 行目 (b があれば、空白をはさんで続ける)
    static void join(char (&to)[64], const char* a, const char* b) {
        unsigned n = 0;
        for (; (unsigned char)*a >= ' ' && n + 1 < sizeof to; a++) to[n++] = *a;
        if (b != nullptr) {
            if (n + 1 < sizeof to) to[n++] = ' ';
            for (; *b != 0 && n + 1 < sizeof to; b++) to[n++] = *b;
        }
        to[n] = 0;
    }
    template <class Env> bool write(Env& env, const char* word) {
        char line[64];
        join(line, word, key_);
        return env.write(line);
    }
    template <class Env> void start(Env& env, const char* arm, const char* after, const char* back) {
        arm_ = arm, after_ = after, back_ = back;
        on_ = true;
        env.watch(true);
    }
    HdmiRecord found_ = HDMI_RECORD_NONE;
    char record_[64] = {}, key_[64] = {}; // 読んだ記録と、書く記録の続き (「名前 モニター」)
    // 記録の初めの語: 守っている間、守り終えたとき、途中で再起動するとき。"" なら記録を消し、nullptr なら変えない
    const char *arm_ = nullptr, *after_ = nullptr, *back_ = nullptr;
    bool on_ = false, checking_ = false, paused_ = false, failed_ = false;
    uint64_t next_ = 0;
};

// 試験用の pix68k_hdmi_mode= で起動する前に、目印のファイルを作る。確かめたとき、断ったとき、頼まれた再起動の前に消す。残っていれば、
// 前の起動が止まったか、確かめないまま時間が過ぎた (電源を切ったときも) ので、消して、その 1 回だけ指定を使わない。cmdline.txt に指定を
// 残したまま止まっても、再起動を繰り返さない。Env が持つもの: bool exists()、bool create()、void remove()
class HdmiTestMark {
public:
    enum Begin { USE = 0, SKIP, NOT_WRITTEN };
    template <class Env> Begin begin(Env& env) {
        if (env.exists()) {
            env.remove();
            return SKIP;
        }
        if (!env.create()) return NOT_WRITTEN;
        on_ = true;
        return USE;
    }
    template <class Env> void clear(Env& env) {
        if (on_) env.remove();
        on_ = false;
    }

private:
    bool on_ = false;
};

// 確かめを待つ時間。過ぎたら再起動して元の画面に戻す。ディスクか SRAM を書き戻せなければ再起動せず、書き戻せるまで繰り返し試す
// (変更は捨てない。電源を入れ直せば、trying の記録があるので元の画面で起動する)
class HdmiRevert {
public:
    void start(uint64_t at) { at_ = at; }
    void cancel() { at_ = 0; } // 確かめた
    bool waiting() const { return at_ != 0; }
    bool due(uint64_t now) const { return at_ != 0 && now >= at_; }
    unsigned left(uint64_t now, uint64_t second) const { return at_ > now ? (unsigned)((at_ - now) / second) : 0; } // 残りの秒数
    void refused(uint64_t now, uint64_t retry) { // 書き戻せなかった: retry 後にもう一度試す
        if (at_ != 0) at_ = now + retry;
    }

private:
    uint64_t at_ = 0; // 過ぎる時刻 (0 なら待っていない)
};
// 主ループから毎回呼ぶ。true なら、書き戻しは済んでいるので再起動する。Env が持つもの:
//   uint64_t now()
//   bool ready()      いま再起動してよいか (ほかの作業の途中なら false。次に呼ばれたときにまた聞く)
//   bool writeBack()  ディスクと SRAM を書き戻す。できなければ、変更を捨てずに X68000 を動かし直して false
template <class Env> bool hdmiRevertStep(HdmiRevert& revert, Env& env, uint64_t retry) {
    if (!revert.due(env.now()) || !env.ready()) return false;
    if (env.writeBack()) return true;
    revert.refused(env.now(), retry);
    return false;
}
// X68000 を動かしている間に、画面が出なくなった: 記録を変えてから、上の手順で再起動する。記録を変えられなければ再起動せずに false
template <class Env> bool hdmiRestartRunning(HdmiRevert& revert, Env& env, bool fromConfig, bool confirmed, uint64_t now) {
    if (fromConfig && !hdmiMarkFailed(env, confirmed)) return false;
    revert.start(now);
    return true;
}

// 記録の「名前 モニター」。モニターは製造元と型番 (hdmi_signal::MonitorId()) の 16 進 8 桁。HDMI1 なら「-1」、native と native-55 なら
// 「/タイミングを見分ける 8 桁」を、空白を入れずに続ける (hdmiTrialState() は、名前の続きが空白か行の終わりのときだけ同じとみなすので、
// 空白を入れると、HDMI1 の記録が HDMI0 でも使われる)。HDMI0 のほかのモードの記録は、前の版と同じ形。
// timing は native と native-55 のときだけ渡す (ほかのモードは、名前でタイミングが決まる)
constexpr unsigned kHdmiKeySize = 56; // 「start2 」を付けて 64 に入る
inline void hdmiRecordKey(char (&to)[kHdmiKeySize], const char* name, uint32_t monitor, unsigned port, const HdmiMode* timing) {
    unsigned n = 0;
    const auto put = [&](char c) { if (n + 1 < kHdmiKeySize) to[n++] = c; };
    const auto hex = [&](uint32_t v) { for (int i = 28; i >= 0; i -= 4) put("0123456789abcdef"[v >> i & 15]); };
    while (*name != 0) put(*name++);
    put(' ');
    hex(monitor);
    if (port != 0) put('-'), put((char)('0' + port));
    if (timing != nullptr) {
        const HdmiMode& m = *timing;
        const uint32_t v[] = {m.width, m.hFront, m.hSync, m.hBack, m.height, m.vFront, m.vSync, m.vBack, m.clockKHz,
                              (m.hSyncPositive ? 1u : 0u) | (m.vSyncPositive ? 2u : 0u)};
        uint32_t h = 2166136261u; // FNV-1a (32 ビット)
        for (uint32_t x : v)
            for (int i = 0; i < 4; i++, x >>= 8) h = (h ^ (x & 255)) * 16777619u;
        put('/');
        hex(h);
    }
    to[n] = 0;
}

// 起動したあと画面の左上に出す知らせ。枠は 10 桁 x 4 行 (platform/osd_message.h) なので、理由は 10 桁までの短い語にし、詳しくはログに出す
struct HdmiNote {
    char text[64] = "";
    bool openMenu = false; // 確かめてもらう知らせ (openMenu())
    const char* native = "native"; // 大きさが分かる前に断ったときに書く名前 (native-55 なら、使う側が替える。10 桁まで)
    void put(const char* s) {
        unsigned n = 0;
        while (text[n] != 0) n++;
        while (*s != 0 && n + 1 < sizeof text) text[n++] = *s++;
        text[n] = 0;
    }
    void put(unsigned v) {
        char digits[11];
        int i = 10;
        digits[i] = 0;
        do digits[--i] = (char)('0' + v % 10);
        while ((v /= 10) != 0);
        put(digits + i);
    }
    // hdmi_mode= を使わなかった
    void notUsed(unsigned width, unsigned height, const char* reason) {
        text[0] = 0, openMenu = false;
        put("hdmi_mode=\n");
        if (width != 0) put(width), put("x"), put(height);
        else put(native);
        put("\n"), put(reason), put("\nSee log");
    }
    void deleteFile(const char* reason) { // hdmi_mode.txt を消すまで使わない
        text[0] = 0, openMenu = false;
        put(reason), put("\nDelete\nhdmi_mode.\ntxt"); // 名前は 10 桁で折り返す
    }
    void noGuard() { // hdmi_mode.txt を書けないので、ウォッチドッグなしで切り替えた
        text[0] = 0, openMenu = false;
        put("hdmi_mode=\nCan't save\nNo guard\nSee log");
    }
    void badValue() { // 解像度も読めない
        text[0] = 0, openMenu = false;
        put("hdmi_mode=\nBad value\nSee log");
    }
    // 残り sec 秒のうちに設定メニューを開いてもらう。長いとき (試験用の pix68k_hdmi_revert=) は、秒を書かない
    void askMenu(unsigned sec) {
        text[0] = 0, openMenu = true;
        put("Open menu\n");
        if (sec <= 999) put("in "), put(sec), put(" s\n");
        put("to keep\nthis mode");
    }
};
// 知らせを、いま出してよいか。ほかのメッセージ (起動の警告など) が出ていれば、消えるまで待つ。設定メニューを開いてもらう知らせだけは、
// 待つのを 30 秒までにする (開いてもらう前に、戻す時間が来ないように)
inline bool hdmiNoteDue(bool otherShown, bool openMenu, uint64_t waited, uint64_t second) {
    return !otherShown || (openMenu && waited >= 30 * second);
}
// hdmi_signal::CheckMode() の理由を短くする。知らない理由なら「not used.」
inline const char* hdmiShortReason(const char* why) {
    static const char* const kShort[][2] = {
        {"this HDMI port or this revision of the BCM2712 is not supported", "Port/chip"},
        {"the EDID has no usable preferred timing", "No timing"},
        {"the preferred timing is not faster than 55.46 Hz", "No timing"},
        {"the mode is smaller than the framebuffer", "Too small"},
        {"the firmware set up the display in an unknown way", "Firmware"},
        {"negative sync is not supported", "Bad timing"},
        {"the timing is not supported", "Bad timing"},
        {"the pixel clock is not supported", "Bad clock"},
        {"cannot read the EDID", "No EDID"},
        {"the EDID has no range limits", "EDID range"},
        {"the monitor does not support this timing", "Monitor NG"},
        {"the monitor does not support clocks over 340 MHz", ">340MHz NG"},
    };
    for (const auto& s : kShort) {
        const char* const end = hdmiAfter(why, s[0]);
        if (end != nullptr && *end == 0) return s[1];
    }
    return "not used.";
}

// 起動の組み合わせで起動するときの hdmi_mode=。pix68k.cfg に書いてあれば (off でも)、そちらを使う
inline int hdmiChooseMode(bool baseWritten, int baseMode, int profileMode) { return baseWritten ? baseMode : profileMode; }

} // namespace platform
