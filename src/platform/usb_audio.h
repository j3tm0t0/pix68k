// USB の音の出力 (USB DAC、USB のヘッドホン。ベアメタル版の Pi 4 / Pi 400 / Pi 5、#650) の、機種によらない部分:
//   - コンフィグレーションディスクリプタを読み、音を出せる形式 (alternate setting) を選ぶ (parseUsbAudio()、bestUsbAudio())
//   - 16 ビットのステレオを、機器の形式 (16 / 24 / 32 ビット、1〜8 チャンネル) に直す (convertUsbAudio())
//   - 1 つのパケットで送るフレームの数を、機器の時計に合わせて決める (UsbAudioPacer)
//   - 音のリングバッファを読むのを、もとの出力 (HDMI など) と USB のどちらか 1 つだけにする (AudioRouter)
//   - つないだ、外した、止まったときの動き (UsbAudioRoute)
// USB の転送を出すのは baremetal/usb_audio.cpp。
//
// 読むのは USB Audio Class 1.0 と 2.0 の PCM (Type I)。3.0 と、圧縮した形式 (AC-3 など)、浮動小数点は使わない。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "platform/platform.h"

namespace platform {

static constexpr uint32_t USB_AUDIO_RATE = 48000;  // 送る周波数 (これを受け付けない機器は使わない)
static constexpr unsigned USB_AUDIO_URB_MS = 7;    // 1 回の転送の長さ
static constexpr unsigned USB_AUDIO_MAX_PACKETS = 8 * USB_AUDIO_URB_MS; // 1 回の転送のパケットの数 (High Speed で 125us ごとのとき)
static constexpr unsigned USB_AUDIO_MAX_CHANNELS = 8;
// 1 回の転送で送るフレームの上限。フィードバックは 48kHz の +1/4 まで受け付ける (UsbAudioPacer)。端数の繰り越しで 1 増えることがある
static constexpr unsigned USB_AUDIO_MAX_FRAMES = USB_AUDIO_RATE / 1000 * USB_AUDIO_URB_MS * 5 / 4 + 1;
static constexpr unsigned USB_AUDIO_BUFFER_BYTES = 16384; // 1 回の転送の置き場 (32 ビット 8 チャンネルで 13472 バイト)
static_assert(USB_AUDIO_MAX_FRAMES * USB_AUDIO_MAX_CHANNELS * 4 <= USB_AUDIO_BUFFER_BYTES, "USB audio buffer");

// 音を出せる alternate setting 1 つ
struct UsbAudioFormat {
    uint8_t interfaceNumber = 0, alternate = 0;
    uint8_t controlInterface = 0; // AudioControl のインタフェースの番号
    bool uac2 = false;
    uint8_t terminalLink = 0;     // つながっているターミナルの番号 (時計と音量を探すのに使う)
    uint8_t channels = 0, bytes = 0, bits = 0; // bytes は 1 サンプルのバイト数。値は上のビットに詰める
    bool rateControl = false;     // UAC 1.0: エンドポイントに周波数を設定できる
    uint8_t endpoint = 0;         // データのエンドポイントの番地
    uint8_t feedback = 0;         // フィードバックのエンドポイントの番地 (なければ 0)
    uint8_t feedbackPackets = 0;  // フィードバックを 1 回に続けて読む数
    uint16_t packetsPerSecond = 0;
    uint16_t maxPacket = 0;
    uint16_t endpointOffset = 0, feedbackOffset = 0; // ディスクリプタの先頭から、それぞれのエンドポイントディスクリプタまで
    unsigned frameBytes() const { return (unsigned)channels * bytes; }
    unsigned maxFrames() const { return frameBytes() ? maxPacket / frameBytes() : 0; }
};

// フィードバックを 1 回に続けて読む数。およそ 8ms 分にする (1〜8)。間隔の長い機器 (16ms に 1 回など) で何回分もまとめると、
// 読み終わるのが遅れ、機器の時計に合わせるのも遅れる
static constexpr unsigned USB_AUDIO_MAX_FEEDBACK_PACKETS = 8;
inline unsigned usbAudioFeedbackPackets(unsigned interval, bool highSpeed) {
    const unsigned shift = interval < 1 ? 0 : interval > 16 ? 15 : interval - 1; // 間隔は 2^shift (マイクロ) フレーム
    const unsigned n = (highSpeed ? 64u : 8u) >> shift;
    return n < 1 ? 1 : n > USB_AUDIO_MAX_FEEDBACK_PACKETS ? USB_AUDIO_MAX_FEEDBACK_PACKETS : n;
}

// アイソクロナスの 1 つのパケットの上限 (USB 2.0 の 5.6.3)。ディスクリプタの欄は 11 ビットなので、壊れていれば 2047 まで書ける
inline constexpr unsigned usbAudioPacketLimit(bool highSpeed) { return highSpeed ? 1024 : 1023; }
static constexpr unsigned USB_AUDIO_FEEDBACK_BYTES = usbAudioPacketLimit(true) * USB_AUDIO_MAX_FEEDBACK_PACKETS; // 読む置き場
// フィードバックの値の長さ: Full Speed は 3 バイト (10.14)、High Speed は 4 バイト (16.16)
inline constexpr unsigned usbAudioFeedbackBytes(bool highSpeed) { return highSpeed ? 4 : 3; }
// エンドポイントの番地が正しいか (番号は 1〜15。ビット 4〜6 は 0)
inline constexpr bool usbAudioEndpointOk(uint8_t address) { return (address & 0x70) == 0 && (address & 0x0f) != 0; }

// 使えなかった理由 (ログ用)
enum class UsbAudioReject : uint8_t { NONE, NOT_OUTPUT, NOT_PCM, FORMAT, RATE, PACKET, BROKEN };
inline const char* usbAudioRejectName(UsbAudioReject r) {
    switch (r) {
    case UsbAudioReject::NONE: return "ok";
    case UsbAudioReject::NOT_OUTPUT: return "not an output";
    case UsbAudioReject::NOT_PCM: return "not PCM";
    case UsbAudioReject::FORMAT: return "unsupported number of bits or channels";
    case UsbAudioReject::RATE: return "no 48000 Hz";
    case UsbAudioReject::PACKET: return "unsupported packet size or interval";
    default: return "broken descriptor";
    }
}

namespace usb_audio_detail {
inline uint32_t le16(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
inline uint32_t le24(const uint8_t* p) { return le16(p) | (uint32_t)p[2] << 16; }
inline uint32_t le32(const uint8_t* p) { return le24(p) | (uint32_t)p[3] << 24; }

// ディスクリプタを順に読む (長さが 2 未満か、終わりを越えるものがあれば、そこで止める)
struct Walker {
    const uint8_t* p;
    size_t left;
    const uint8_t* next() {
        if (left < 2 || p[0] < 2 || p[0] > left) return nullptr;
        const uint8_t* d = p;
        p += d[0];
        left -= d[0];
        return d;
    }
};
static constexpr uint8_t INTERFACE = 4, ENDPOINT = 5, CS_INTERFACE = 0x24, CS_ENDPOINT = 0x25;
} // namespace usb_audio_detail

// 1 つの alternate setting を読む。iface は、そのインタフェースディスクリプタの位置 (cfg の先頭から)
inline UsbAudioReject parseUsbAudio(const uint8_t* cfg, size_t len, size_t iface, bool highSpeed, UsbAudioFormat& f) {
    using namespace usb_audio_detail;
    f = UsbAudioFormat();
    if (iface >= len) return UsbAudioReject::BROKEN;
    Walker w{cfg + iface, len - iface};
    const uint8_t* d = w.next();
    if (d == nullptr || d[0] < 9 || d[1] != INTERFACE) return UsbAudioReject::BROKEN;
    if (d[5] != 1 || d[6] != 2 || (d[7] != 0 && d[7] != 0x20)) return UsbAudioReject::NOT_OUTPUT;
    if (d[4] == 0) return UsbAudioReject::NOT_OUTPUT; // 止めておくための設定 (エンドポイントがない)
    f.interfaceNumber = d[2];
    f.alternate = d[3];
    f.uac2 = d[7] == 0x20;
    bool general = false, format = false, pcm = false, rate = f.uac2, fullPackets = false, inData = false;
    uint8_t interval = 0, synch = 0, dataAttributes = 0;
    unsigned feedbackPacket = 0;
    while ((d = w.next()) != nullptr && d[1] != INTERFACE) {
        if (d[1] == CS_INTERFACE && d[0] >= 3 && d[2] == 1) { // AS_GENERAL
            if (d[0] < (f.uac2 ? 16 : 7)) return UsbAudioReject::BROKEN;
            general = true;
            f.terminalLink = d[3];
            if (f.uac2) {
                pcm = d[5] == 1 && (le32(d + 6) & 1) != 0;
                f.channels = d[10];
            } else {
                pcm = le16(d + 5) == 1;
            }
        } else if (d[1] == CS_INTERFACE && d[0] >= 4 && d[2] == 2) { // FORMAT_TYPE
            if (d[3] != 1) return UsbAudioReject::NOT_PCM;
            if (d[0] < (f.uac2 ? 6 : 8)) return UsbAudioReject::BROKEN;
            format = true;
            if (f.uac2) {
                f.bytes = d[4];
                f.bits = d[5];
            } else {
                f.channels = d[4];
                f.bytes = d[5];
                f.bits = d[6];
                const unsigned n = d[7];
                if (d[0] < 8 + 3 * (n == 0 ? 2 : n)) return UsbAudioReject::BROKEN;
                if (n == 0) rate = le24(d + 8) <= USB_AUDIO_RATE && USB_AUDIO_RATE <= le24(d + 11);
                for (unsigned i = 0; i < n; i++) rate = rate || le24(d + 8 + 3 * i) == USB_AUDIO_RATE;
            }
        } else if (d[1] == ENDPOINT) {
            if (d[0] < 7) return UsbAudioReject::BROKEN;
            inData = false;
            if ((d[3] & 3) != 1) continue; // アイソクロナスでない
            if (!usbAudioEndpointOk(d[2])) return UsbAudioReject::BROKEN;
            const uint16_t at = (uint16_t)(d - cfg);
            if (!(d[2] & 0x80)) {
                if (f.endpoint != 0) continue;
                f.endpoint = d[2];
                f.endpointOffset = at;
                f.maxPacket = (uint16_t)(le16(d + 4) & 0x7ff);
                interval = d[6];
                dataAttributes = d[3];
                synch = d[0] >= 9 ? d[8] : 0;
                inData = true;
            } else if (f.feedback == 0 && f.endpoint != 0 && ((d[3] & 0x30) == 0x10 || (synch != 0 && d[2] == synch))) {
                f.feedback = d[2];
                f.feedbackOffset = at;
                feedbackPacket = le16(d + 4) & 0x7ff;
                f.feedbackPackets = (uint8_t)usbAudioFeedbackPackets(d[6], highSpeed);
            }
        } else if (d[1] == CS_ENDPOINT && inData && d[0] >= 4 && d[2] == 1) { // EP_GENERAL
            if (!f.uac2) f.rateControl = (d[3] & 1) != 0;
            fullPackets = (d[3] & 0x80) != 0;
        }
    }
    if (f.endpoint == 0) return UsbAudioReject::NOT_OUTPUT;
    if (!general || !format) return UsbAudioReject::BROKEN;
    if (!pcm) return UsbAudioReject::NOT_PCM;
    if (f.channels < 1 || f.channels > USB_AUDIO_MAX_CHANNELS || f.bytes < 2 || f.bytes > 4 || f.bits < 16 ||
        f.bits > f.bytes * 8)
        return UsbAudioReject::FORMAT;
    if (!rate) return UsbAudioReject::RATE;
    // 送る間隔は 1ms まで。いつもいっぱいのパケットを求める機器 (MaxPacketsOnly) は使わない
    if (highSpeed ? interval < 1 || interval > 4 : interval != 1) return UsbAudioReject::PACKET;
    f.packetsPerSecond = (uint16_t)(highSpeed ? 8000u >> (interval - 1) : 1000u);
    const unsigned need = (USB_AUDIO_RATE + f.packetsPerSecond - 1) / f.packetsPerSecond;
    if (fullPackets || f.maxFrames() < need || f.maxPacket > usbAudioPacketLimit(highSpeed)) return UsbAudioReject::PACKET;
    // 機器の時計に合わせる (asynchronous) 形式でなければ、フィードバックは読まない
    if ((dataAttributes & 0x0c) != 0x04) f.feedback = 0;
    if (f.feedback != 0 && feedbackPacket > usbAudioPacketLimit(highSpeed)) return UsbAudioReject::PACKET;
    if (feedbackPacket < usbAudioFeedbackBytes(highSpeed)) f.feedback = 0; // 値が入らない
    return UsbAudioReject::NONE;
}

// 形式の好み (大きいほどよい): ステレオ、なければ多チャンネル、モノラルの順。同じなら 1 サンプルのバイト数が少ないもの
// (もとの音は 16 ビットなので、大きい形式にしても音は変わらず、USB の転送が増えるだけ)
inline int usbAudioScore(const UsbAudioFormat& f) {
    const int ch = f.channels == 2 ? 200 : f.channels > 2 ? 100 - f.channels : 50;
    return ch * 10 - f.bytes;
}

// interfaceNumber の alternate setting の中から、いちばんよいものを選ぶ。なければ false で、why は最後に見た理由
// (NOT_OUTPUT より詳しいものを優先する)
inline bool bestUsbAudio(const uint8_t* cfg, size_t len, uint8_t interfaceNumber, bool highSpeed, UsbAudioFormat& best,
                         UsbAudioReject& why) {
    using namespace usb_audio_detail;
    why = UsbAudioReject::NOT_OUTPUT;
    bool found = false;
    uint8_t control = 0; // このインタフェースより前にある、最後の AudioControl
    Walker w{cfg, len};
    while (const uint8_t* d = w.next()) {
        if (d[1] != INTERFACE || d[0] < 9) continue;
        if (d[5] == 1 && d[6] == 1) control = d[2];
        if (d[2] != interfaceNumber) continue;
        UsbAudioFormat f;
        const UsbAudioReject r = parseUsbAudio(cfg, len, (size_t)(d - cfg), highSpeed, f);
        if (r != UsbAudioReject::NONE) {
            if (r != UsbAudioReject::NOT_OUTPUT) why = r;
            continue;
        }
        f.controlInterface = control;
        if (!found || usbAudioScore(f) > usbAudioScore(best)) best = f;
        found = true;
    }
    if (found) why = UsbAudioReject::NONE;
    return found;
}

// ---- AudioControl のインタフェースのつながり (時計と音量) ----
class UsbAudioTopology {
public:
    UsbAudioTopology(const uint8_t* cfg, size_t len, uint8_t controlInterface, bool uac2) : uac2_(uac2) {
        for (uint8_t& i : index_) i = NONE;
        using namespace usb_audio_detail;
        Walker w{cfg, len};
        bool in = false;
        while (const uint8_t* d = w.next()) {
            if (d[1] == INTERFACE && d[0] >= 9) {
                if (in) break;
                in = d[2] == controlInterface && d[5] == 1 && d[6] == 1;
            } else if (in && d[1] == CS_INTERFACE && d[0] >= 4 && d[2] >= 2 && count_ < MAX_UNITS) { // HEADER (1) は除く
                if (index_[d[3]] == NONE) index_[d[3]] = (uint8_t)count_; // 同じ番号がいくつもあれば、はじめのもの
                unit_[count_++] = d;
            }
        }
    }
    // 番号が id の時計の選択器 (CLOCK_SELECTOR) か。そうなら入力の数を返す (違えば 0)
    unsigned clockSelectorPins(uint8_t id) const {
        const uint8_t* d = find(id);
        return uac2_ && d != nullptr && d[2] == 0x0b && d[0] >= 6 && d[4] <= d[0] - 5 ? d[4] : 0;
    }
    uint8_t clockSelectorInput(uint8_t id, unsigned pin) const { // pin は 1 から
        return pin >= 1 && pin <= clockSelectorPins(id) ? find(id)[4 + pin] : 0;
    }
    // ターミナルの時計 (CLOCK_SOURCE か CLOCK_SELECTOR。分周器は通り抜ける) の番号。なければ 0
    uint8_t clockOf(uint8_t terminal) const {
        const uint8_t* d = find(terminal);
        if (!uac2_ || d == nullptr) return 0;
        if (d[2] == 2 && d[0] >= 8) return throughMultiplier(d[7]);
        if (d[2] == 3 && d[0] >= 9) return throughMultiplier(d[8]);
        return 0;
    }
    uint8_t throughMultiplier(uint8_t id) const {
        for (int i = 0; i < 4; i++) {
            const uint8_t* d = find(id);
            if (d == nullptr) return 0;
            if (d[2] != 0x0c || d[0] < 5) return id;
            id = d[4];
        }
        return 0;
    }
    // CLOCK_SOURCE の周波数を設定できるか
    bool clockSettable(uint8_t id) const {
        const uint8_t* d = find(id);
        return d != nullptr && d[2] == 0x0a && d[0] >= 6 && (d[5] & 3) == 3;
    }
    // terminal から出た音が通る FEATURE_UNIT (音量と消音) の番号を out に入れ、数を返す
    int featureUnits(uint8_t terminal, uint8_t* out, int max) const {
        int n = 0;
        for (int i = 0; i < count_ && n < max; i++)
            if (unit_[i][2] == 6 && unit_[i][0] >= 6 && reaches(unit_[i][4], terminal)) out[n++] = unit_[i][3];
        return n;
    }
    // FEATURE_UNIT のチャンネル ch (0 は全体) で、消音 / 音量を設定できるか
    bool hasMute(uint8_t unit, unsigned ch) const { return control(unit, ch, 0); }
    bool hasVolume(uint8_t unit, unsigned ch) const { return control(unit, ch, 1); }

private:
    static constexpr int MAX_UNITS = 64;
    static constexpr uint8_t NONE = 255;
    const uint8_t* find(uint8_t id) const { return id == 0 || index_[id] == NONE ? nullptr : unit_[index_[id]]; }
    // id の入力をさかのぼると terminal に着くか。1 つの部品は 1 度だけ調べる (輪になっていても、同じ部品をいくつもの入力が
    // 指していても、調べる回数は部品と入力の数で決まる)
    bool reaches(uint8_t id, uint8_t terminal) const {
        uint8_t todo[MAX_UNITS];
        uint64_t seen = 0;
        int n = 0;
        const auto visit = [&](uint8_t input) {
            if (input == terminal) return true;
            const uint8_t at = input == 0 ? NONE : index_[input];
            if (at != NONE && (seen >> at & 1) == 0) {
                seen |= (uint64_t)1 << at;
                todo[n++] = at;
            }
            return false;
        };
        if (visit(id)) return true;
        while (n > 0) {
            const uint8_t* d = unit_[todo[--n]];
            const int type = d[2], len = d[0];
            if (type == 6) { // FEATURE_UNIT
                if (len >= 5 && visit(d[4])) return true;
                continue;
            }
            if (uac2_ && type == 7) { // EFFECT_UNIT
                if (len >= 7 && visit(d[6])) return true;
                continue;
            }
            int at = 0;                                       // 入力の数の位置 (そのあとに入力の番号が並ぶ)
            if (type == 4 || type == 5) at = 4;               // MIXER_UNIT、SELECTOR_UNIT
            else if (type == 7 || type == 8) at = 6;          // UAC 1.0 の PROCESSING / EXTENSION、2.0 の PROCESSING
            else if (uac2_ && type == 9) at = 6;              // UAC 2.0 の EXTENSION
            if (at == 0 || len <= at) continue;
            for (int i = 0; i < d[at] && at + 1 + i < len; i++)
                if (visit(d[at + 1 + i])) return true;
        }
        return false;
    }
    bool control(uint8_t unit, unsigned ch, unsigned which) const {
        const uint8_t* d = find(unit);
        if (d == nullptr || d[2] != 6) return false;
        // 最後の 1 バイトは名前の番号
        if (uac2_) return 5 + 4 * (ch + 1) + 1 <= d[0] && (d[5 + 4 * ch] >> (2 * which) & 3) == 3;
        if (d[0] < 7) return false;
        const unsigned size = d[5];
        return size != 0 && 6 + size * (ch + 1) + 1 <= d[0] && (d[6 + size * ch] >> which & 1) != 0;
    }
    bool uac2_;
    int count_ = 0;
    uint8_t index_[256]; // 番号から unit_ の位置
    const uint8_t* unit_[MAX_UNITS];
};

// 音量の値 (1/256 dB)。0dB にし、範囲に入らなければ近い端にする
inline int16_t usbAudioVolume(int16_t lo, int16_t hi) { return hi < 0 ? hi : lo > 0 ? lo : 0; }

// 16 ビットのステレオ frames フレームを、機器の形式に直す。チャンネル 1 と 2 が左右で、残りは無音。モノラルは左右の平均。
// 24 / 32 ビットでは、値を上のビットに詰める (下は 0)
inline void convertUsbAudio(const int16_t* in, unsigned frames, uint8_t* out, unsigned channels, unsigned bytes) {
    for (unsigned f = 0; f < frames; f++) {
        for (unsigned c = 0; c < channels; c++) {
            const int v = channels == 1 ? (in[2 * f] + in[2 * f + 1]) >> 1 : c < 2 ? in[2 * f + c] : 0;
            for (unsigned b = 2; b < bytes; b++) *out++ = 0;
            *out++ = (uint8_t)((unsigned)v & 0xff);
            *out++ = (uint8_t)((unsigned)v >> 8 & 0xff);
        }
    }
}

// 1 つのパケットで送るフレームの数。はじめは 48kHz ちょうど。機器がフィードバック (自分の時計で 1 フレーム / マイクロフレームに
// 使うサンプルの数) を返したら、その速さに合わせる
class UsbAudioPacer {
public:
    void start(const UsbAudioFormat& f, bool highSpeed) {
        nominal_ = (uint32_t)(((uint64_t)USB_AUDIO_RATE << 16) / f.packetsPerSecond);
        shift_ = 0;
        for (unsigned pps = highSpeed ? 8000 : 1000; pps > f.packetsPerSecond; pps >>= 1) shift_++;
        maxFrames_ = f.maxFrames();
        packetsPerSecond_ = f.packetsPerSecond;
        rate_ = nominal_;
        left_ = 0;
    }
    unsigned next() {
        left_ += rate_;
        const unsigned n = left_ >> 16;
        left_ &= 0xffff;
        return n < maxFrames_ ? n : maxFrames_;
    }
    // bytes が 3 なら 10.14 (Full Speed)、4 なら 16.16。違う桁で返す機器もあるので、48kHz に近くなる桁を探す。
    // 48kHz の -1/8 から +1/4 に入らなければ使わない
    bool feedback(uint32_t raw, unsigned bytes) {
        uint64_t v = bytes == 3 ? raw & 0xffffff : raw;
        const uint64_t base = nominal_ >> shift_; // 1 フレーム / マイクロフレームの分
        if (bytes < 3 || v == 0 || base == 0) return false;
        while (v < base - base / 4) v <<= 1;
        while (v > base + base / 2) v >>= 1;
        if (v < base - base / 8 || v > base + base / 4) return false;
        rate_ = (uint32_t)(v << shift_);
        return true;
    }
    // いま合わせている速さ (Hz。ログ用)
    uint32_t hz() const { return (uint32_t)(((uint64_t)rate_ * packetsPerSecond_ + 0x8000) >> 16); }

private:
    uint32_t nominal_ = 0, rate_ = 0, left_ = 0; // 1 パケットのフレーム数 (16.16)
    unsigned shift_ = 0, maxFrames_ = 0, packetsPerSecond_ = 0;
};

// フィードバックの読み取り 1 回 (packets 個のパケット。置き場は packet バイトずつ) から、最後に届いた値を取り出す。なければ 0。
// bad: 失敗したパケット (ビット 0 がはじめのもの)。値を何 ms かに 1 度しか答えない機器では、ほかのパケットは失敗になる。
// パケットごとの長さは分からないので、読む前に置き場を USB_AUDIO_FEEDBACK_EMPTY で埋めておく。値のいちばん上のバイトが 0xff に
// なることはないので、そのままなら届いていないか、途中までしか届いていない
static constexpr uint8_t USB_AUDIO_FEEDBACK_EMPTY = 0xff;
inline uint32_t usbAudioFeedbackValue(const uint8_t* buffer, unsigned packet, unsigned packets, uint64_t bad, bool highSpeed) {
    const unsigned bytes = usbAudioFeedbackBytes(highSpeed);
    if (packet < bytes || packets > 64) return 0;
    for (unsigned p = packets; p-- > 0;) {
        const uint8_t* d = buffer + p * packet;
        if ((bad >> p & 1) != 0 || d[bytes - 1] == USB_AUDIO_FEEDBACK_EMPTY) continue;
        const uint32_t v = highSpeed ? usb_audio_detail::le32(d) : usb_audio_detail::le24(d);
        if (v != 0) return v;
    }
    return 0;
}

// 終わった転送で音が出たとみなすか: 最後のパケットを送れて (lastOk)、送れなかったパケット (badPackets) が半分より少ない
inline bool usbAudioTransferGood(bool lastOk, unsigned badPackets, unsigned packets) { return lastOk && badPackets * 2 < packets; }

// 転送の置き場をそろえる。xHCI の TRB の置き場は 64KB の境界をまたげないので、size (2 のべき乗、64KB まで) バイト以下の
// 置き場は size にそろえる。確保するのは size + size - 1 バイト以上
inline constexpr uintptr_t usbAudioAlign(uintptr_t address, unsigned size) { return (address + size - 1) & ~(uintptr_t)(size - 1); }

// 割り込みの中で続けて働いた時間の、いちばん長いもの (us)。1 回の割り込みで転送が 2 つ終わることがあるので、間が GAP_US
// より短ければ、続きとみなして合わせる
class UsbAudioBusy {
public:
    static constexpr unsigned GAP_US = 20;
    void add(uint64_t startUs, uint64_t endUs) {
        if (endUs_ == 0 || startUs - endUs_ > GAP_US) startUs_ = startUs;
        endUs_ = endUs;
        if (endUs - startUs_ > max_) max_ = (uint32_t)(endUs - startUs_);
    }
    uint32_t take() { // 前に呼んでからの最長
        const uint32_t m = max_;
        max_ = 0;
        return m;
    }

private:
    uint64_t startUs_ = 0, endUs_ = 0;
    uint32_t max_ = 0;
};

// 設定で off にしたあと、出してある転送がすべて終わってから、1 度だけ機器の口を閉じる。止まったか始められなかった機器は、
// すぐには閉じず (答えない機器を、もう 1 度待つことになる)、やり直す前に off にしたときに閉じる
class UsbAudioPark {
public:
    void request(unsigned serial) { serial_ = serial; }
    void leaveOpen(unsigned serial) { open_ = serial; }
    void cancel() { serial_ = open_ = 0; }
    // serial: いまの機器の番号 (なければ 0)、out / feedback: 送り / フィードバックの転送が残っているか。閉じるときに true
    // (止まった機器では、転送が残っていることがある。終わるのを待たないので、呼ぶ側が取り消してから閉じる)
    bool poll(bool wanted, unsigned serial, bool out, bool feedback) {
        if (open_ != 0 && (!wanted || serial != open_)) {
            const bool park = serial == open_;
            open_ = 0;
            return park;
        }
        if (serial_ == 0) return false;
        if (serial == serial_ && (out || feedback)) return false;
        const bool park = serial == serial_;
        serial_ = 0;
        return park;
    }

private:
    unsigned serial_ = 0, open_ = 0;
};

// 機器の設定にかける時間の上限。要求 1 つの上限だけでは、遅れて答える機器で、要求の数だけ長くなる
class UsbAudioDeadline {
public:
    void start(uint64_t nowUs, unsigned totalMs) { end_ = nowUs + (uint64_t)totalMs * 1000; }
    // 次の要求を待ってよい時間 (ms、10 の倍数。timeoutMs まで)。残りが minMs より短ければ 0 (要求を出さない)
    unsigned timeoutMs(uint64_t nowUs, unsigned timeoutMs, unsigned minMs) const {
        const uint64_t left = nowUs < end_ ? (end_ - nowUs) / 1000 : 0;
        if (left < minMs) return 0;
        return (unsigned)(left < timeoutMs ? left : timeoutMs) / 10 * 10;
    }

private:
    uint64_t end_ = 0;
};

// 音のリングバッファ (AudioSource) を読むのを、もとの出力 (HDMI、PWM、I2S、または捨てるだけ) と USB のどちらか 1 つにする。
// 読まない側には、最後の値から 0 に近づく音を渡す (プツッと鳴らないように)。もとの出力は動かし続けるので、いつでも戻せる。
// setUsb() と、割り込みの外からの read は、どちらの側の割り込みも止めて (同じコアで) 呼ぶこと
class AudioRouter {
public:
    explicit AudioRouter(AudioSource* source = nullptr) : base(*this, false), usb(*this, true), source_(source) {}
    void setSource(AudioSource* source) { source_ = source; }
    void setUsb(bool on) { toUsb_ = on; }
    bool toUsb() const { return toUsb_; }

    class Port : public AudioSource {
    public:
        Port(AudioRouter& router, bool usb) : router_(router), usb_(usb) {}
        void readAudio(int16_t* out, int frames) override {
            if (router_.toUsb_ == usb_ && router_.source_ != nullptr) {
                router_.source_->readAudio(out, frames);
                if (frames > 0) {
                    last_[0] = out[2 * frames - 2];
                    last_[1] = out[2 * frames - 1];
                }
                return;
            }
            for (int i = 0; i < 2 * frames; i++) {
                int& v = last_[i & 1];
                v -= v / 64 + (v > 0) - (v < 0);
                out[i] = (int16_t)v;
            }
        }

    private:
        AudioRouter& router_;
        const bool usb_;
        int last_[2] = {};
    };
    Port base, usb;

private:
    AudioSource* source_;
    volatile bool toUsb_ = false;
};

// 音の遅れ (作った音が USB の線に出るまでの時間)。転送が 1 つ終わって次の分を入れたとき (7ms ごと) に、リングバッファに
// 残っているフレームと、出してある転送のフレームの和を渡し、1/16 ずつならす (時定数は約 0.1 秒)。いつも転送の同じ位置で
// 測るので、主ループの速さや、音がまとめて作られる間隔では値が片寄らない。機器の中の遅れは含まない。
// MIDI の機器に送る時刻を音に合わせるのに使う (#649)
class UsbAudioLatency {
public:
    void reset() {
        started_ = false;
        __atomic_store_n(&us_, 0u, __ATOMIC_RELAXED);
        lo_ = hi_ = 0;
    }
    void add(uint32_t frames) {
        const int32_t v = (int32_t)((uint64_t)frames * 1000000 / USB_AUDIO_RATE);
        smooth_ = started_ ? smooth_ + (v - smooth_) / 16 : v;
        const uint32_t us = (uint32_t)smooth_;
        if (!started_ || us < lo_) lo_ = us;
        if (!started_ || us > hi_) hi_ = us;
        started_ = true;
        __atomic_store_n(&us_, us, __ATOMIC_RELAXED);
    }
    uint32_t us() const { return __atomic_load_n(&us_, __ATOMIC_RELAXED); } // どのコアから読んでもよい。0 は USB に出していない
    // 前に呼んでからの最小と最大 (ログ用)。add() と重ならないように、割り込みを止めて呼ぶ
    void takeRange(uint32_t& lo, uint32_t& hi) {
        lo = lo_;
        hi = hi_;
        lo_ = hi_ = us();
    }

private:
    bool started_ = false;
    int32_t smooth_ = 0;
    uint32_t us_ = 0, lo_ = 0, hi_ = 0;
};

// USB の出力を始める、使う、やめるを決める。主ループが poll() を呼び、返ってきたことをする。
// 転送を始めても、実際に送れる (good が増える) のを見るまでは、もとの出力で鳴らす。鳴らしている途中で 100ms の間
// 1 つも送れなければ (終わらないか、失敗ばかり) 止まったとみなし、もとの出力に戻して、1 秒後にやり直す (2 回目からは 2 秒後)。
// 始められないか、鳴ってから 10 秒たたずに止まるのが 3 回続けば、挿し直すか、設定を入れ直すまでやめる (機器が答えない間は
// 主ループが止まり、切り替えるたびに音も途切れるため)
class UsbAudioRoute {
public:
    enum Action : uint8_t {
        NOTHING,
        START,  // 転送を始める (無音から)。始めたら started()、できなければ startFailed() を呼ぶ
        SWITCH, // リングバッファを USB に読ませる
        STOP,   // もとの出力に戻し、転送を止める
    };
    enum State : uint8_t { IDLE, STARTING, PLAYING };
    static constexpr uint32_t STALL_US = 100000, RETRY_US = 1000000;
    static constexpr unsigned MAX_FAILURES = 3;
    static constexpr uint32_t STABLE_US = 10000000; // これだけ続けて鳴ったら、それまでの失敗を忘れる

    // wanted: 設定で USB を使う、device: つながっている機器 (なければ nullptr。前と違えば別の機器とみなす)、
    // good: 送れた転送の数 (usbAudioTransferGood()。失敗で終わったものは数えない)
    Action poll(uint64_t nowUs, bool wanted, const void* device, uint32_t good) {
        if (state_ != IDLE) {
            if (!wanted || device != device_) {
                state_ = IDLE;
                retryAt_ = 0;
                failures_ = 0;
                return STOP;
            }
            if (good != seen_) {
                seen_ = good;
                movedAt_ = nowUs;
                if (state_ == STARTING) {
                    state_ = PLAYING;
                    playingAt_ = nowUs;
                    return SWITCH;
                }
                if (nowUs - playingAt_ >= STABLE_US) failures_ = 0;
            } else if (nowUs - movedAt_ >= STALL_US) {
                stalls_++;
                failures_++; // 鳴ってすぐ止まるのを繰り返す機器も、やめる
                state_ = IDLE;
                retryAt_ = nowUs + retryDelay();
                return STOP;
            }
            return NOTHING;
        }
        if (device != device_ || !wanted) retryAt_ = failures_ = 0; // 挿し直したら待たない
        device_ = device;
        if (!wanted || device == nullptr || nowUs < retryAt_ || gaveUp()) return NOTHING;
        state_ = STARTING;
        seen_ = good;
        movedAt_ = nowUs;
        return START;
    }
    // START のあと、転送を出し終えたときに呼ぶ。機器の設定にかかった時間を、止まっている時間に数えない。
    // good: 新しい転送を出す直前の、送れた転送の数。START のあとに前の転送が終わって増えた分を、新しい転送の成功に数えない
    void started(uint64_t nowUs, uint32_t good) {
        movedAt_ = nowUs;
        seen_ = good;
    }
    // forGood: やり直しても始められない (挿し直すまで使えない)
    void startFailed(uint64_t nowUs, bool forGood = false) {
        state_ = IDLE;
        failures_ = forGood ? MAX_FAILURES : failures_ + 1;
        retryAt_ = nowUs + retryDelay();
    }
    bool gaveUp() const { return failures_ >= MAX_FAILURES; }
    unsigned retrySeconds() const { return retryDelay() / 1000000; } // 次にやり直すまで (ログ用)
    State state() const { return state_; }
    uint32_t stalls() const { return stalls_; }

private:
    uint32_t retryDelay() const { return failures_ > 1 ? 2 * RETRY_US : RETRY_US; }
    State state_ = IDLE;
    const void* device_ = nullptr;
    uint32_t seen_ = 0, stalls_ = 0;
    unsigned failures_ = 0; // 始められないか、STABLE_US 鳴る前に止まったのが、続いた回数
    uint64_t movedAt_ = 0, retryAt_ = 0, playingAt_ = 0;
};

} // namespace platform
