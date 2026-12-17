// ホスト版の MIDI の行き先 midi_out=host。host_midi.h を参照
#include "host_midi.h"

#include <ctype.h>
#include <string.h>

#include <chrono>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#endif

namespace {
// システムエクスクルーシブを溜める上限。これを超えたものは送らずに捨てる (MIDI ボードが送るものは数 KB まで)
constexpr size_t kSysexMax = 65536;
} // namespace

HostMidiOut::HostMidiOut(HostMidiPort* port, Family family, bool threaded)
    : UartMidi(family, 0), port_(port) {
    sysex_.reserve(1024);
    if (threaded) {
        setPumper(OTHER);
        thread_ = std::thread([this] { run(); });
    } else {
        setPumper(SELF);
    }
}

HostMidiOut::~HostMidiOut() {
    // 鳴っている音を止める。スレッドがなければここで送る
    const uint32_t gen = requestSilence();
    const auto t0 = std::chrono::steady_clock::now();
    while (!silenced(gen) && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(300)) {
        if (!thread_.joinable()) pump(nowUs());
        else std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop_.store(true, std::memory_order_release);
    if (thread_.joinable()) thread_.join();
    delete port_;
}

uint64_t HostMidiOut::nowUs() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void HostMidiOut::run() {
    while (!stop_.load(std::memory_order_acquire)) {
        if (pump(nowUs()) == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void HostMidiOut::sendShort(const uint8_t* msg, int n) {
    if (port_->shortMsg(msg, n)) messages_.fetch_add(1, std::memory_order_relaxed);
    else failed_.fetch_add(1, std::memory_order_relaxed);
}

void HostMidiOut::flushSysex() {
    inSysex_ = false;
    if (!sysexOver_ && sysex_.size() >= 2 && port_->longMsg(sysex_.data(), sysex_.size()))
        messages_.fetch_add(1, std::memory_order_relaxed);
    else
        failed_.fetch_add(1, std::memory_order_relaxed); // 大きすぎて捨てたものも数える
    sysex_.clear();
    sysexOver_ = false;
}

// UartMidi が並べたバイト (リアルタイム以外はステータスから始まるか、ランニングステータスの続き) を、メッセージにまとめて送る
void HostMidiOut::put(uint8_t b) {
    if (b >= 0xf8) { // リアルタイムは、メッセージの途中でもそのまま送る
        sendShort(&b, 1);
        return;
    }
    if (b & 0x80) {
        if (inSysex_) { // $F7 か、次のステータスでシステムエクスクルーシブが終わる (終わりのないものは $F7 で閉じて送る)
            if (!sysexOver_) sysex_.push_back(0xf7);
            flushSysex();
            if (b == 0xf7) return;
        }
        commonStatus_ = 0;
        if (b == 0xf0) {
            inSysex_ = true;
            sysexOver_ = false;
            sysex_.clear();
            sysex_.push_back(0xf0);
            status_ = 0;
            return;
        }
        if (b == 0xf7) return; // 対のない $F7
        if (b >= 0xf0) {       // システムコモンはランニングステータスを消す
            status_ = 0;
            have_ = 0;
            if (b == 0xf6) { // チューンリクエスト
                sendShort(&b, 1);
                return;
            }
            commonNeed_ = b == 0xf2 ? 2 : (b == 0xf1 || b == 0xf3) ? 1 : 0;
            if (commonNeed_ == 0) return; // $F4、$F5 (未定義)
            commonStatus_ = b;
            commonHave_ = 0;
            return;
        }
        status_ = b;
        need_ = ((b & 0xe0) == 0xc0) ? 1 : 2; // $Cx と $Dx はデータが 1 バイト
        have_ = 0;
        return;
    }
    if (inSysex_) {
        if (sysexOver_) return;
        if (sysex_.size() >= kSysexMax) {
            sysexOver_ = true;
            return;
        }
        sysex_.push_back(b);
        return;
    }
    if (commonStatus_ != 0) {
        commonData_[commonHave_++] = b;
        if (commonHave_ >= commonNeed_) {
            const uint8_t msg[3] = {commonStatus_, commonData_[0], commonData_[1]};
            sendShort(msg, 1 + commonNeed_);
            commonHave_ = 0; // 次のデータのバイトはステータスなしなので捨てる (commonStatus_ を消す)
            commonStatus_ = 0;
        }
        return;
    }
    if (status_ == 0) return; // ステータスのないデータは捨てる
    data_[have_++] = b;
    if (have_ >= need_) {
        const uint8_t msg[3] = {status_, data_[0], need_ > 1 ? data_[1] : (uint8_t)0};
        sendShort(msg, 1 + need_);
        have_ = 0; // 次はランニングステータス
    }
}

#ifdef _WIN32
namespace {

class WinMmPort : public HostMidiPort {
public:
    explicit WinMmPort(HMIDIOUT h) : h_(h) { timeBeginPeriod(1); } // 送るスレッドの 1ms の眠りを 15ms にしない
    ~WinMmPort() override {
        midiOutReset(h_);
        midiOutClose(h_);
        timeEndPeriod(1);
    }
    bool shortMsg(const uint8_t* msg, int n) override {
        DWORD v = 0;
        for (int i = 0; i < n && i < 3; i++) v |= (DWORD)msg[i] << (8 * i);
        return midiOutShortMsg(h_, v) == MMSYSERR_NOERROR;
    }
    bool longMsg(const uint8_t* data, size_t n) override {
        // ドライバが持っている間は MIDIHDR とバッファを解放できない。うまくいかなかったときは、ドライバがまだ持って
        // いるかもしれないので、解放せずに残す (まれ。システムエクスクルーシブ 1 つにつき数十バイトの漏れ)
        MIDIHDR* hdr = new MIDIHDR();
        char* buf = new char[n];
        memcpy(buf, data, n);
        hdr->lpData = buf;
        hdr->dwBufferLength = (DWORD)n;
        if (midiOutPrepareHeader(h_, hdr, sizeof *hdr) != MMSYSERR_NOERROR) {
            delete[] buf;
            delete hdr;
            return false;
        }
        bool ok = midiOutLongMsg(h_, hdr, sizeof *hdr) == MMSYSERR_NOERROR;
        if (!ok) {
            if (midiOutUnprepareHeader(h_, hdr, sizeof *hdr) == MMSYSERR_NOERROR) {
                delete[] buf;
                delete hdr;
            }
            return false;
        }
        // 31.25kbps の実機の音源につながるデバイスは、送り終えるまで 1 バイト 320us かかる
        const DWORD limit = 2000 + (DWORD)(n / 2);
        const DWORD t0 = GetTickCount();
        while (!(hdr->dwFlags & MHDR_DONE) && GetTickCount() - t0 < limit) Sleep(1);
        if (!(hdr->dwFlags & MHDR_DONE)) return false; // 残す
        if (midiOutUnprepareHeader(h_, hdr, sizeof *hdr) != MMSYSERR_NOERROR) return false;
        delete[] buf;
        delete hdr;
        return true;
    }

private:
    HMIDIOUT h_;
};

// デバイスの名前 (UTF-8)
void deviceName(UINT id, char* out, size_t size) {
    MIDIOUTCAPSW caps;
    out[0] = 0;
    if (midiOutGetDevCapsW(id, &caps, sizeof caps) != MMSYSERR_NOERROR) return;
    WideCharToMultiByte(CP_UTF8, 0, caps.szPname, -1, out, (int)size, nullptr, nullptr);
    out[size - 1] = 0;
}

bool containsNoCase(const char* hay, const char* needle) {
    const size_t n = strlen(needle);
    if (n == 0) return true;
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return false;
}

} // namespace

HostMidiPort* openHostMidiPort(const char* spec, char* err, size_t errSize) {
    err[0] = 0;
    const UINT num = midiOutGetNumDevs();
    UINT id = (UINT)MIDI_MAPPER;
    if (spec && spec[0]) {
        bool digits = true;
        for (const char* p = spec; *p; p++)
            if (!isdigit((unsigned char)*p)) digits = false;
        if (digits) {
            const unsigned long v = strtoul(spec, nullptr, 10);
            if (v >= num) {
                snprintf(err, errSize, "no MIDI output device %s (%u device(s); --midi-host-port list)", spec, num);
                return nullptr;
            }
            id = (UINT)v;
        } else {
            UINT found = num;
            for (UINT i = 0; i < num; i++) {
                char name[128];
                deviceName(i, name, sizeof name);
                if (containsNoCase(name, spec)) {
                    found = i;
                    break;
                }
            }
            if (found == num) {
                snprintf(err, errSize, "no MIDI output device matches \"%s\" (--midi-host-port list)", spec);
                return nullptr;
            }
            id = found;
        }
    } else if (num == 0) {
        snprintf(err, errSize, "no MIDI output device");
        return nullptr;
    }
    HMIDIOUT h = nullptr;
    const MMRESULT r = midiOutOpen(&h, id, 0, 0, CALLBACK_NULL);
    if (r != MMSYSERR_NOERROR) {
        char text[MAXERRORLENGTH] = {};
        midiOutGetErrorTextA(r, text, sizeof text);
        snprintf(err, errSize, "cannot open the MIDI output device: %s", text);
        return nullptr;
    }
    return new WinMmPort(h);
}

bool listHostMidiPorts(FILE* f) {
    const UINT num = midiOutGetNumDevs();
    for (UINT i = 0; i < num; i++) {
        char name[128];
        deviceName(i, name, sizeof name);
        fprintf(f, "%u: %s\n", i, name);
    }
    if (num == 0) fprintf(f, "(no MIDI output device)\n");
    return true;
}

#else

HostMidiPort* openHostMidiPort(const char*, char* err, size_t errSize) {
    snprintf(err, errSize, "midi_out=host is only available on Windows");
    return nullptr;
}

bool listHostMidiPorts(FILE*) { return false; }

#endif
