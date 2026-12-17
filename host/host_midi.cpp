// ホスト版の MIDI の行き先 midi_out=host。host_midi.h を参照
#include "host_midi.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <chrono>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#elif defined(PIX68K_HAVE_ALSA)
#include <alsa/asoundlib.h>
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

// ---- ここから OS ごとのデバイス (送る口と一覧) ----

#if defined(_WIN32) || defined(__APPLE__) || defined(PIX68K_HAVE_ALSA)
namespace {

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

// spec (番号か名前の一部) に合うデバイスの番号を返す。合うものがなければ -1 で、err に理由を入れる
int findPort(const char* spec, const std::vector<std::string>& names, char* err, size_t errSize) {
    bool digits = true;
    for (const char* p = spec; *p; p++)
        if (!isdigit((unsigned char)*p)) digits = false;
    if (digits) {
        const unsigned long v = strtoul(spec, nullptr, 10);
        if (v < names.size()) return (int)v;
        snprintf(err, errSize, "no MIDI output device %s (%u device(s); --midi-host-port list)", spec,
                 (unsigned)names.size());
        return -1;
    }
    for (size_t i = 0; i < names.size(); i++)
        if (containsNoCase(names[i].c_str(), spec)) return (int)i;
    snprintf(err, errSize, "no MIDI output device matches \"%s\" (--midi-host-port list)", spec);
    return -1;
}

void printPorts(FILE* f, const std::vector<std::string>& names) {
    for (size_t i = 0; i < names.size(); i++) fprintf(f, "%u: %s\n", (unsigned)i, names[i].c_str());
    if (names.empty()) fprintf(f, "(no MIDI output device)\n");
}

} // namespace
#endif

#if defined(_WIN32)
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

// デバイスの名前 (UTF-8)。番号は WinMM のデバイス番号と同じ
std::vector<std::string> portNames() {
    std::vector<std::string> names;
    const UINT num = midiOutGetNumDevs();
    for (UINT i = 0; i < num; i++) {
        MIDIOUTCAPSW caps;
        char name[128] = {};
        if (midiOutGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR)
            WideCharToMultiByte(CP_UTF8, 0, caps.szPname, -1, name, (int)sizeof name - 1, nullptr, nullptr);
        names.push_back(name);
    }
    return names;
}

} // namespace

bool hostMidiSupported() { return true; }

HostMidiPort* openHostMidiPort(const char* spec, char* err, size_t errSize) {
    err[0] = 0;
    UINT id = (UINT)MIDI_MAPPER;
    if (spec && spec[0]) {
        const int found = findPort(spec, portNames(), err, errSize);
        if (found < 0) return nullptr;
        id = (UINT)found;
    } else if (midiOutGetNumDevs() == 0) {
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
    printPorts(f, portNames());
    return true;
}

#elif defined(__APPLE__)
// MIDISend は新しい SDK では非推奨の扱い (UMP の MIDISendEventList に移った)。MIDI 1.0 のバイトをそのまま送れて、
// 古い macOS でも使えるので、こちらを使う
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
namespace {

class CoreMidiPort : public HostMidiPort {
public:
    CoreMidiPort(MIDIClientRef client, MIDIPortRef port, MIDIEndpointRef dest)
        : client_(client), port_(port), dest_(dest) {}
    ~CoreMidiPort() override { MIDIClientDispose(client_); } // ポートも一緒に消える
    bool shortMsg(const uint8_t* msg, int n) override {
        MIDIPacketList list;
        MIDIPacket* p = MIDIPacketListInit(&list);
        p = MIDIPacketListAdd(&list, sizeof list, p, 0, (ByteCount)n, msg); // 時刻 0 は「すぐに」
        return p != nullptr && MIDISend(port_, dest_, &list) == noErr;
    }
    bool longMsg(const uint8_t* data, size_t n) override {
        // 送り終えるまで要求とデータを解放できない。時間内に終わらなければ、中止を頼んで解放せずに残す (まれ)
        MIDISysexSendRequest* req = new MIDISysexSendRequest();
        Byte* buf = new Byte[n];
        memcpy(buf, data, n);
        req->destination = dest_;
        req->data = buf;
        req->bytesToSend = (UInt32)n;
        req->complete = false;
        req->completionProc = [](MIDISysexSendRequest*) {};
        req->completionRefCon = nullptr;
        if (MIDISendSysex(req) != noErr) {
            delete[] buf;
            delete req;
            return false;
        }
        const auto limit = std::chrono::milliseconds(2000 + n / 2);
        const auto t0 = std::chrono::steady_clock::now();
        const volatile Boolean* done = &req->complete;
        while (!*done && std::chrono::steady_clock::now() - t0 < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!*done) {
            req->complete = true; // 中止
            return false;
        }
        const bool ok = req->bytesToSend == 0;
        delete[] buf;
        delete req;
        return ok;
    }

private:
    MIDIClientRef client_;
    MIDIPortRef port_;
    MIDIEndpointRef dest_;
};

// 出力先 (destination) の名前。番号は CoreMIDI の destination の番号と同じ
std::vector<std::string> portNames() {
    std::vector<std::string> names;
    const ItemCount num = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < num; i++) {
        char name[256] = {};
        CFStringRef s = nullptr;
        if (MIDIObjectGetStringProperty(MIDIGetDestination(i), kMIDIPropertyDisplayName, &s) == noErr && s) {
            if (!CFStringGetCString(s, name, sizeof name, kCFStringEncodingUTF8)) name[0] = 0;
            CFRelease(s);
        }
        names.push_back(name);
    }
    return names;
}

} // namespace

bool hostMidiSupported() { return true; }

HostMidiPort* openHostMidiPort(const char* spec, char* err, size_t errSize) {
    err[0] = 0;
    MIDIClientRef client = 0;
    MIDIPortRef port = 0;
    // クライアントを先に作る (デバイスの一覧はそのあとで読む)
    if (MIDIClientCreate(CFSTR("pix68k"), nullptr, nullptr, &client) != noErr) {
        snprintf(err, errSize, "cannot create a CoreMIDI client");
        return nullptr;
    }
    const std::vector<std::string> names = portNames();
    int id = 0; // 指定がなければ最初の出力先
    if (spec && spec[0]) id = findPort(spec, names, err, errSize);
    else if (names.empty()) {
        snprintf(err, errSize, "no MIDI output device");
        id = -1;
    }
    if (id >= 0 && MIDIOutputPortCreate(client, CFSTR("out"), &port) != noErr) {
        snprintf(err, errSize, "cannot create a CoreMIDI output port");
        id = -1;
    }
    if (id < 0) {
        MIDIClientDispose(client);
        return nullptr;
    }
    return new CoreMidiPort(client, port, MIDIGetDestination((ItemCount)id));
}

bool listHostMidiPorts(FILE* f) {
    printPorts(f, portNames());
    return true;
}

#elif defined(PIX68K_HAVE_ALSA)
namespace {

struct AlsaDest {
    int client, port;
};

class AlsaPort : public HostMidiPort {
public:
    AlsaPort(snd_seq_t* seq, int port, snd_midi_event_t* coder) : seq_(seq), port_(port), coder_(coder) {}
    ~AlsaPort() override {
        snd_midi_event_free(coder_);
        snd_seq_close(seq_);
    }
    bool shortMsg(const uint8_t* msg, int n) override {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_midi_event_reset_encode(coder_);
        if (snd_midi_event_encode(coder_, msg, n, &ev) != n || ev.type == SND_SEQ_EVENT_NONE) return false;
        return send(ev);
    }
    bool longMsg(const uint8_t* data, size_t n) override {
        // シーケンサの 1 つのイベントに大きなものは入らないことがあるので、分けて送る (受け側でつながる)
        constexpr size_t CHUNK = 256;
        for (size_t at = 0; at < n; at += CHUNK) {
            snd_seq_event_t ev;
            snd_seq_ev_clear(&ev);
            const size_t len = n - at < CHUNK ? n - at : CHUNK;
            snd_seq_ev_set_sysex(&ev, (unsigned)len, const_cast<uint8_t*>(data + at));
            if (!send(ev)) return false;
        }
        return true;
    }

private:
    bool send(snd_seq_event_t& ev) {
        snd_seq_ev_set_source(&ev, port_);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        return snd_seq_event_output_direct(seq_, &ev) >= 0;
    }

    snd_seq_t* seq_;
    int port_;
    snd_midi_event_t* coder_;
};

// ALSA は、開けないときなどに自分でも stderr に書く。理由はこちらで知らせるので、黙らせる
void quietAlsa(const char*, int, const char*, int, const char*, ...) {}

snd_seq_t* openSeq() {
    snd_lib_error_set_handler(quietAlsa);
    snd_seq_t* seq = nullptr;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0) return nullptr;
    snd_seq_set_client_name(seq, "pix68k");
    return seq;
}

// 書き込めるシーケンサのポートの一覧。名前は「クライアント名:ポート名」。自分と System は除く
void listDests(snd_seq_t* seq, std::vector<AlsaDest>& dests, std::vector<std::string>& names) {
    snd_seq_client_info_t* ci;
    snd_seq_port_info_t* pi;
    snd_seq_client_info_alloca(&ci);
    snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    const int self = snd_seq_client_id(seq);
    constexpr unsigned need = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
    while (snd_seq_query_next_client(seq, ci) >= 0) {
        const int client = snd_seq_client_info_get_client(ci);
        if (client == self || client == SND_SEQ_CLIENT_SYSTEM) continue;
        snd_seq_port_info_set_client(pi, client);
        snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(seq, pi) >= 0) {
            const unsigned caps = snd_seq_port_info_get_capability(pi);
            if ((caps & need) != need || (caps & SND_SEQ_PORT_CAP_NO_EXPORT)) continue;
            dests.push_back({client, snd_seq_port_info_get_port(pi)});
            names.push_back(std::string(snd_seq_client_info_get_name(ci)) + ":" + snd_seq_port_info_get_name(pi));
        }
    }
}

} // namespace

bool hostMidiSupported() { return true; }

HostMidiPort* openHostMidiPort(const char* spec, char* err, size_t errSize) {
    err[0] = 0;
    snd_seq_t* seq = openSeq();
    if (!seq) {
        snprintf(err, errSize, "cannot open the ALSA sequencer");
        return nullptr;
    }
    std::vector<AlsaDest> dests;
    std::vector<std::string> names;
    listDests(seq, dests, names);
    int id = -1;
    if (spec && spec[0]) {
        id = findPort(spec, names, err, errSize);
    } else if (dests.empty()) {
        snprintf(err, errSize, "no MIDI output device");
    } else { // 指定がなければ、Midi Through (どこにもつながっていない口) でない最初のポート
        id = 0;
        for (size_t i = 0; i < names.size(); i++)
            if (!containsNoCase(names[i].c_str(), "Midi Through")) {
                id = (int)i;
                break;
            }
    }
    int port = -1;
    snd_midi_event_t* coder = nullptr;
    if (id >= 0) {
        port = snd_seq_create_simple_port(seq, "out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                          SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (port < 0 || snd_seq_connect_to(seq, port, dests[id].client, dests[id].port) < 0 ||
            snd_midi_event_new(16, &coder) < 0) {
            snprintf(err, errSize, "cannot connect to the MIDI output device \"%s\"", names[id].c_str());
            id = -1;
        }
    }
    if (id < 0) {
        snd_seq_close(seq);
        return nullptr;
    }
    return new AlsaPort(seq, port, coder);
}

bool listHostMidiPorts(FILE* f) {
    snd_seq_t* seq = openSeq();
    if (!seq) {
        fprintf(f, "(cannot open the ALSA sequencer)\n");
        return true;
    }
    std::vector<AlsaDest> dests;
    std::vector<std::string> names;
    listDests(seq, dests, names);
    printPorts(f, names);
    snd_seq_close(seq);
    return true;
}

#else

bool hostMidiSupported() { return false; }

HostMidiPort* openHostMidiPort(const char*, char* err, size_t errSize) {
    snprintf(err, errSize, "midi_out=host is not available in this build (no ALSA)");
    return nullptr;
}

bool listHostMidiPorts(FILE*) { return false; }

#endif
