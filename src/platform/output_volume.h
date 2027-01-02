// 音の出力先 (USB の音の機器、HDMI、PWM、I2S) の音量 (#805)。キーボードの音量のホットキーで変える。ミキサーの Master (vol_master=) とは
// 別のもので、pix68k.cfg と起動の組み合わせに関係なく、出力先ごとに 1 つ持つ。
//   範囲   0 dB (USB の機器なら、機器の 0 dB か、それにいちばん近い値) から -50 dB。その下は消音
//   USB    機器の音量 (Feature Unit) を動かし、機器の範囲より下の分と、刻みの端数だけを計算で下げる (DeviceVolume)
//   ほか   計算で下げる (VolumeSource)
//   保存   /pix68k/volume.txt に「出力先=dB」を 1 行ずつ (例: usb-0d8c:0014=-30、hdmi=-10)。読めない行と、範囲の外の値は無視する。
//          改行で終わらない最後の行も、書きかけかもしれないので無視する。消音は保存しない
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/platform.h"
#include "platform/settings.h"
#include "platform/volume_keys.h"

namespace platform {

static constexpr int OUTPUT_MIN_DB = -50, OUTPUT_STEP_DB = 2;
// 0 dB で鳴らすと大きすぎる機器 (内蔵のスピーカー) の、まだ変えていないときの音量
static constexpr int OUTPUT_QUIET_DB = -30;

// 出力先ごとの音量の表 (volume.txt の中身)
class OutputVolumeTable {
public:
    static constexpr int MAX = 16, KEY_SIZE = 16;
    static constexpr size_t TEXT_MAX = 128 + MAX * (KEY_SIZE + 5);

    static bool validKey(const char* k, size_t n) {
        if (n == 0 || n >= (size_t)KEY_SIZE) return false;
        for (size_t i = 0; i < n; i++)
            if (!((k[i] >= 'a' && k[i] <= 'z') || (k[i] >= '0' && k[i] <= '9') || k[i] == '-' || k[i] == ':')) return false;
        return true;
    }
    void load(const char* s, size_t n) {
        count_ = 0;
        for (size_t at = 0; at < n;) {
            size_t end = at;
            while (end < n && s[end] != '\n') end++;
            if (end == n) break; // 書きかけの行 (-30 が -3 で切れたものなど) かもしれない
            line(s + at, end - at);
            at = end + 1;
        }
    }
    int get(const char* key, int def) const {
        for (int i = 0; i < count_; i++)
            if (strcmp(e_[i].key, key) == 0) return e_[i].dB;
        return def;
    }
    // 一杯なら、変えてからいちばん長くたったものを捨てる
    void set(const char* key, int dB) {
        if (!validKey(key, strlen(key)) || dB < OUTPUT_MIN_DB || dB > 0) return;
        int i = 0;
        while (i < count_ && strcmp(e_[i].key, key) != 0) i++;
        if (i < count_ && e_[i].dB == dB) return;
        if (i == count_ && count_ == MAX) i = 0;
        if (i < count_) {
            for (; i + 1 < count_; i++) e_[i] = e_[i + 1];
            count_--;
        }
        e_[count_] = Entry();
        strcpy(e_[count_].key, key);
        e_[count_++].dB = (int8_t)dB;
    }
    // o に入っているものを上書きする
    void merge(const OutputVolumeTable& o) {
        for (int i = 0; i < o.count_; i++) set(o.e_[i].key, o.e_[i].dB);
    }
    // 長さを返す (out は TEXT_MAX)
    size_t format(char* out) const {
        static const char kHead[] = "# pix68k: volume of each sound output in dB (volume keys). Delete this file to reset.\n";
        static_assert(sizeof kHead <= 128, "TEXT_MAX");
        size_t n = sizeof kHead - 1;
        memcpy(out, kHead, n);
        for (int i = 0; i < count_; i++) {
            const size_t k = strlen(e_[i].key);
            memcpy(out + n, e_[i].key, k);
            n += k;
            out[n++] = '=';
            int v = e_[i].dB;
            if (v < 0) {
                out[n++] = '-';
                v = -v;
            }
            if (v >= 10) out[n++] = (char)('0' + v / 10);
            out[n++] = (char)('0' + v % 10);
            out[n++] = '\n';
        }
        return n;
    }
    // 同じ出力先に、同じ音量が入っている (順は問わない)
    bool operator==(const OutputVolumeTable& o) const {
        if (count_ != o.count_) return false;
        for (int i = 0; i < count_; i++)
            if (o.get(e_[i].key, 1) != e_[i].dB) return false;
        return true;
    }

private:
    struct Entry {
        char key[KEY_SIZE] = {};
        int8_t dB = 0;
    };
    void line(const char* s, size_t n) {
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
        while (n > 0 && space(s[n - 1])) n--;
        while (n > 0 && space(*s)) s++, n--;
        size_t eq = 0;
        while (eq < n && s[eq] != '=') eq++;
        if (eq == n) return;
        size_t k = eq, v = eq + 1;
        while (k > 0 && space(s[k - 1])) k--;
        while (v < n && space(s[v])) v++;
        if (!validKey(s, k)) return;
        const bool minus = v < n && s[v] == '-';
        if (minus) v++;
        if (v >= n || n - v > 2) return;
        int dB = 0;
        for (; v < n; v++) {
            if (s[v] < '0' || s[v] > '9') return;
            dB = dB * 10 + (s[v] - '0');
        }
        char key[KEY_SIZE] = {};
        memcpy(key, s, k);
        set(key, minus ? -dB : dB); // 範囲の外は set() が無視する
    }
    Entry e_[MAX];
    int count_ = 0;
};

// 出力先ごとの音量と、いまの出力先、保存する時機。触るのはコア 0 の主ループと HTTP のタスク (POST /mixer?ch=output。Yield() する
// ところでだけ切り替わる) で、割り込みとほかのコアからは触らない
class OutputVolume {
public:
    static constexpr uint32_t SAVE_MS = 3000; // 最後に変えてから、保存するまで
    // ファイルの中身。loadFailed() のあとなら、それまでに変えた分は残し、ほかをファイルの値にする。変えた分は、すぐに保存する
    void load(const char* s, size_t n, uint32_t nowMs) {
        const OutputVolumeTable changed = table_;
        table_.load(s, n);
        saved_ = table_;
        table_.merge(changed);
        known_ = true;
        found(nowMs);
        if (selected()) level_ = table_.get(key_, level_);
    }
    // ファイルがあるのに読めなかった。load() するまで、ファイルを書き換えてはいけない (ほかの出力先の音量が消える)
    void loadFailed() { loaded_ = false; }
    void noFile(uint32_t nowMs) { found(nowMs); }
    bool loaded() const { return loaded_; }
    // quiet: 0 dB では大きすぎる機器
    int levelOf(const char* key, bool quiet) const { return table_.get(key, quiet ? OUTPUT_QUIET_DB : 0); }
    // いまの出力先を決める (空なら、音を出していない)。消音は、出力先が替わっても続ける
    void select(const char* key, bool quiet) {
        if (strcmp(key, key_) == 0) return;
        key_[0] = 0;
        if (!OutputVolumeTable::validKey(key, strlen(key))) return;
        strcpy(key_, key);
        level_ = levelOf(key, quiet);
    }
    const char* key() const { return key_; }
    bool selected() const { return key_[0] != 0; }
    int level() const { return level_; } // 消音の間は、戻したときの音量
    bool muted() const { return muted_; }
    int shown() const { return muted_ ? Settings::VOLUME_OFF : level_; }

    // 音量 (dB) と消音を決める
    void set(int dB, bool muted, uint32_t nowMs) {
        if (!selected()) return;
        muted_ = muted;
        dB = dB > 0 ? 0 : dB < OUTPUT_MIN_DB ? OUTPUT_MIN_DB : dB;
        if (dB == level_) return;
        level_ = dB;
        table_.set(key_, dB);
        wait_ = true;
        due_ = nowMs + SAVE_MS;
    }
    // ホットキー。消音しているときに上げると、元の音量から上げる。下げても消音のまま。いちばん下からさらに下げると消音になる
    void apply(const VolumeKeyRepeat::Action& a, uint32_t nowMs) {
        int dB = level_;
        bool m = muted_ != a.mute;
        if (a.steps > 0) {
            m = false;
            dB += a.steps * OUTPUT_STEP_DB;
        }
        for (int n = a.steps; n < 0 && !m; n++) {
            if (dB <= OUTPUT_MIN_DB) m = true;
            else dB = dB - OUTPUT_STEP_DB < OUTPUT_MIN_DB ? OUTPUT_MIN_DB : dB - OUTPUT_STEP_DB;
        }
        set(dB, m, nowMs);
    }

    bool saveDue(uint32_t nowMs) const { return wait_ && (int32_t)(nowMs - due_) >= 0; }
    // 保存する中身を out (OutputVolumeTable::TEXT_MAX) に作る。ファイルと同じなら 0 (書かなくてよい)。書けたら saved()、
    // 書けなければ saveFailed() を呼ぶ。書けなければ、次に音量を変えたときと、再起動の前にまた書く
    size_t takeSave(char* out) {
        wait_ = false;
        return known_ && table_ == saved_ ? 0 : table_.format(out);
    }
    void saved() {
        saved_ = table_;
        known_ = true;
    }
    void saveFailed() { known_ = false; } // 失敗が返っても、書き換わっていることがある。元の音量に戻したときも書く

private:
    void found(uint32_t nowMs) {
        loaded_ = true;
        if (table_ == saved_) return;
        wait_ = true;
        due_ = nowMs;
    }
    OutputVolumeTable table_, saved_;
    char key_[OutputVolumeTable::KEY_SIZE] = {};
    int level_ = 0;
    bool muted_ = false, wait_ = false;
    bool loaded_ = true, known_ = true; // known_: ファイルの中身は saved_
    uint32_t due_ = 0;
};

// USB の機器の音量 (Feature Unit)。値はどれも 1/256 dB (USB Audio Class の値)
struct DeviceVolumeRange {
    int lo = 0, hi = 0, res = 0;
    int top() const { return hi < 0 ? hi : lo > 0 ? lo : 0; } // 0 dB のときの値 (usbAudioVolume() と同じ)
    bool operator==(const DeviceVolumeRange& o) const { return lo == o.lo && hi == o.hi && res == o.res; }
};

// 動かすチャンネル (全体が 1 つか、左右の 2 つ) に送る値と、計算で下げる分を決める。主ループだけが触る。
// 機器の値は、刻みに合う値のうち、ほしい値以上でいちばん小さいもの。残りを計算で下げるので、合計はほしい音量になる。
// 1 度に 1 つのチャンネルだけを送る。続けて押されたら、途中の値は飛ばして最後の値だけを送る。
// 動かせない機器 (usable() が false) は、始めるときに 0 dB にして (needsZero())、計算だけで下げる
class DeviceVolume {
public:
    static constexpr int MAX_CHANNELS = 2;
    void reset() { *this = DeviceVolume(); }
    // 全体の 1 つか、左、右の順に足す
    void add(uint16_t control, const DeviceVolumeRange& r) {
        if (n_ == MAX_CHANNELS) return;
        if (n_ > 0 && !(r == range_[0])) same_ = false;
        range_[n_] = r;
        control_[n_] = control;
        sent_[n_++] = UNKNOWN;
    }
    void refuse() { failed_ = true; } // 範囲を読めないか、断られた (機器の値は前のまま)。このあとは計算だけで下げる
    // 答えがなく、v になったか前の値のままか分からない。大きいほうだとみなして計算で下げるので、ほしい音量より大きくはならない
    // (小さくなることはある)
    void timedOut(int i, int v) {
        failed_ = true;
        if (sent_[i] != UNKNOWN && v > sent_[i]) sent_[i] = v;
    }
    // 動かせる。範囲が左右で違う機器は動かさない (左右の大きさがずれないように)
    bool usable() const { return n_ > 0 && same_ && !failed_ && range_[0].lo < range_[0].top(); }
    void set(int dB) { dB_ = dB; }
    int want() const { return range_[0].top() + dB_ * 256; }
    int value() const {
        const DeviceVolumeRange& r = range_[0];
        const int top = r.top(), res = r.res > 0 ? r.res : 256;
        if (want() <= r.lo) return r.lo;
        const int v = r.lo + (want() - r.lo + res - 1) / res * res;
        return v > top ? top : v;
    }
    // 次に送るチャンネル。なければ -1
    int next() const {
        for (int i = 0; usable() && i < n_; i++)
            if (sent_[i] != value()) return i;
        return -1;
    }
    int channels() const { return n_; }
    uint16_t control(int i) const { return control_[i]; }
    void done(int i, int v) { sent_[i] = v; }
    // 動かせない機器で、0 dB (なければ、それにいちばん近い値) を送る必要がある
    int zero(int i) const { return range_[i].top(); }
    bool needsZero(int i) const { return !usable() && sent_[i] != zero(i); }
    // side (0 が左、1 が右) を計算で下げる分 (0 以下)。途中で送れなくなった機器では、左右が最後に送れた値のまま違っていることが
    // あるので、小さいほうにそろえる (ほしい音量がそれより大きければ、そこまで)。1 度も送れていなければ
    // 0 dB とみなす (機器が前の値を覚えていると左右が違うことがあるが、知る方法がない)
    int soft(int side) const {
        if (usable()) return want() < value() ? want() - value() : 0;
        int target = dB_ * 256;
        for (int i = 0; i < n_; i++)
            if (offset(i) < target) target = offset(i);
        return target - (n_ > 0 ? offset(n_ == 2 ? side : 0) : 0);
    }

private:
    static constexpr int UNKNOWN = -0x10000;
    int offset(int i) const { return sent_[i] == UNKNOWN ? 0 : sent_[i] - zero(i); } // 0 dB からの差
    DeviceVolumeRange range_[MAX_CHANNELS];
    uint16_t control_[MAX_CHANNELS] = {};
    int sent_[MAX_CHANNELS] = {}; // 最後に送れた値
    int n_ = 0, dB_ = 0;
    bool same_ = true, failed_ = false;
};

// 1/256 dB (0 以下) を、2^16 倍した倍率に直す
inline uint32_t volumeGain16(int dB256) {
    // 65536 * 10^(-n/20)。0 dB は下の 65536
    static const uint16_t kGain[] = {65535, 58409, 52057, 46396, 41350, 36854, 32846, 29274, 26090, 23253, 20724, 18471, 16462,
                                     14672, 13076, 11654, 10387, 9257,  8250,  7353,  6554,  5841,  5206,  4640,  4135,  3685,
                                     3285,  2927,  2609,  2325,  2072,  1847,  1646,  1467,  1308,  1165,  1039,  926,   825,
                                     735,   655,   584,   521,   464,   414,   369,   328,   293,   261,   233,   207,   185};
    static constexpr unsigned N = sizeof kGain / sizeof kGain[0];
    if (dB256 >= 0) return 65536;
    const unsigned n = (unsigned)-dB256 >> 8, f = (unsigned)-dB256 & 255;
    if (n + 1 >= N) return kGain[N - 1];
    return kGain[n] - ((uint32_t)(kGain[n] - kGain[n + 1]) * f + 128) / 256;
}

// 音のデバイスが音を取り出すところに挟み、音量を掛ける。倍率は主ループが置き、音のデバイスの割り込みが読む。
// 急に変えるとプツッと鳴るので、少しずつ変える (0 から 1 倍まで 10ms)。1 倍なら何もしない
class VolumeSource : public AudioSource {
public:
    void setSource(AudioSource* s) { source_ = s; }
    void setGain(uint32_t g) { setGain(g, g); }
    void setGain(uint32_t left, uint32_t right) { // 2^16 倍した倍率
        __atomic_store_n(&target_[0], left, __ATOMIC_RELAXED);
        __atomic_store_n(&target_[1], right, __ATOMIC_RELAXED);
    }
    // すぐに変える (音を取り出していないときか、割り込みを止めて呼ぶ)
    void jump(uint32_t g) { jump(g, g); }
    void jump(uint32_t left, uint32_t right) {
        setGain(left, right);
        now_[0] = left;
        now_[1] = right;
    }
    void readAudio(int16_t* out, int frames) override {
        source_->readAudio(out, frames);
        for (int c = 0; c < 2; c++) {
            const uint32_t target = __atomic_load_n(&target_[c], __ATOMIC_RELAXED);
            uint32_t g = now_[c];
            if (g == 65536 && target == 65536) continue;
            for (int i = 0; i < frames; i++) {
                if (g < target) g = target - g > STEP ? g + STEP : target;
                else if (g > target) g = g - target > STEP ? g - STEP : target;
                out[2 * i + c] = (int16_t)(((int64_t)out[2 * i + c] * g + 32768) >> 16);
            }
            now_[c] = g;
        }
    }

private:
    static constexpr uint32_t STEP = 137; // 48kHz で 65536 / 480
    AudioSource* source_ = nullptr;
    uint32_t target_[2] = {65536, 65536}, now_[2] = {65536, 65536}; // 左右
};

} // namespace platform
