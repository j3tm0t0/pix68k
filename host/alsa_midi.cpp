// Linux のホスト版の midi_out=host の行き先: ALSA のシーケンサのポート (alsa_midi.h)
#include "alsa_midi.h"

#include <stdio.h>

#ifdef PIX68K_HAVE_ALSA

#include <alsa/asoundlib.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>

#include <chrono>
#include <thread>

#include "alsa_midi_clock.h"
#include "host_midi.h"
#include "platform/uart_midi.h"
#include "x68k/sound.h"

namespace host {
namespace {

// UartMidi (platform/uart_midi.h) の、止めるバイトの差し込みとシステムエクスクルーシブの閉じ方をそのまま使い、
// put() で受けたバイトを snd_midi_event でシーケンサのイベントに組み立てて出す。UartMidi の速さの配分は使わず
// (fifoBytes = 0)、鳴らす時刻と速さの配分は AlsaMidiClock (alsa_midi_clock.h) が決める。
//
// 出し方: イベントはノンブロッキングで出す。カーネルのプールが満杯なら (予定したイベントは delay の間プールに残るので、
// 送り直しで埋まることがある)、残りはユーザー側のバッファに溜まる。その残りは、64 フレームごと (mixFrame()) と、
// ホスト版の主ループが X68000 を止めている間も呼ぶ idleWork() で出し直す (メニューを開いたときの止めるバイトを残さないため)。
class AlsaMidi : public platform::UartMidi {
public:
    AlsaMidi(Family family, int rate, const x68k::AudioRing* ring, int delayMs)
        : UartMidi(family, 0), ring_(ring), delayMs_(delayMs), clock_(rate, (int64_t)delayMs * 1000000) {}

    ~AlsaMidi() override {
        if (!seq_) return;
        if (port_ >= 0) {
            // まだ鳴らしていない予定を捨て、鳴っている音をすぐに止める。ノンブロッキングのまま送る (送り先が受け取らずに
            // プールが埋まっていても、閉じるのが止まらないように)。詰まっていれば 1ms ずつ待って送り直すが、全体で
            // SILENCE_LIMIT_MS を過ぎたら、残りは 1 回だけ試す (host/host_midi.cpp の HostMidiOut と同じ扱い)
            snd_seq_drop_output(seq_);
            const auto t0 = std::chrono::steady_clock::now();
            auto elapsedMs = [&] {
                return (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
                    .count();
            };
            auto send = [&](int ch, int cc) {
                // 期限を過ぎたら abort() のあとと同じ扱い (1 回だけ試す。host/host_midi.h の alsaSendWithRetry())
                alsaSendWithRetry([&] { return sendDirectCc(ch, cc, 0); }, -EAGAIN,
                                  [&] { return elapsedMs() >= SILENCE_LIMIT_MS; }, elapsedMs,
                                  [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }, SILENCE_LIMIT_MS);
            };
            for (int ch = 0; ch < 16; ch++) {
                send(ch, 64);  // ホールドペダルを離す
                send(ch, 123); // オールノートオフ
                if (midiFamily() == GENERAL) send(ch, 120); // オールサウンドオフ (MT-32 は受けない)
            }
        }
        if (dropped_ || clock_.reanchors() || clock_.late() || clock_.overrun())
            fprintf(stderr, "midi: ALSA: %u events, %u dropped, %u late, re-timed %u times, %u over pacing\n", events_,
                    dropped_, clock_.late(), clock_.reanchors(), clock_.overrun());
        if (enc_) snd_midi_event_free(enc_);
        snd_seq_close(seq_);
    }

    bool open(const char* spec, char* err, size_t errSize) {
        seq_ = alsaOpenHostSeq(); // ノンブロッキング、名前は "pix68k" (host/host_midi.h)
        if (!seq_) {
            snprintf(err, errSize, "cannot open the ALSA sequencer");
            return false;
        }
        // つなぐ先を midi_host_port= で選ぶ (選び方は Windows と macOS の midi_out=host と同じ)。選べなければ開かない
        int client = -1, dport = -1;
        char name[256] = "";
        if (!alsaFindHostDest(seq_, spec, &client, &dport, name, sizeof name, err, errSize)) {
            snd_seq_close(seq_);
            seq_ = nullptr;
            return false;
        }
        int r;
        port_ = snd_seq_create_simple_port(seq_, "MIDI Out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                           SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (port_ < 0) {
            snprintf(err, errSize, "cannot create the ALSA sequencer port: %s", snd_strerror(port_));
            return false;
        }
        // 予定したイベントはキューで待つので、送り直し (最大 6.4KB ほど) が入るくらいの量を持てるようにする。
        // 決められた上限より大きければ断られるが、そのときは既定の量のまま使う (入らない分は idleWork() で出し直す)
        snd_seq_set_client_pool_output(seq_, 2000);
        snd_seq_set_output_buffer_size(seq_, 65536);
        queue_ = snd_seq_alloc_named_queue(seq_, "pix68k");
        if (queue_ < 0) {
            snprintf(err, errSize, "cannot allocate an ALSA sequencer queue: %s", snd_strerror(queue_));
            return false;
        }
        r = snd_seq_start_queue(seq_, queue_, nullptr);
        if (r >= 0) r = snd_seq_drain_output(seq_);
        if (r < 0) {
            snprintf(err, errSize, "cannot start the ALSA sequencer queue: %s", snd_strerror(r));
            return false;
        }
        // MT-32 のシステムエクスクルーシブ (最大 266 バイトほど) と GS のものが 1 つのイベントに入る大きさ
        r = snd_midi_event_new(4096, &enc_);
        if (r < 0) {
            enc_ = nullptr;
            snprintf(err, errSize, "cannot create the MIDI encoder: %s", snd_strerror(r));
            return false;
        }
        // 相手が先につないでいれば (mt32-pi の midi_autoconnect)、-EBUSY が返る。-EBUSY は相手のポートを別のクライアントが
        // 占めているときにも返るので、本当につながっているかを確かめる
        r = snd_seq_connect_to(seq_, port_, client, dport);
        if (r == -EBUSY && subscribed(client, dport)) r = 0;
        if (r < 0) {
            snprintf(err, errSize, "cannot connect to the MIDI output device \"%s\": %s", name, snd_strerror(r));
            return false;
        }
        printf("MIDI: ALSA sequencer port %d:%d -> %s (%s, delay %d ms%s)\n", snd_seq_client_id(seq_), port_, name,
               midiFamily() == MT32 ? "mt32" : "gs", delayMs_, ring_ ? "" : ", not timed to audio");
        setPumper(SELF);
        return true;
    }

    void mixFrame(int32_t& l, int32_t& r) override {
        (void)l;
        (void)r;
        // フレームの位置は、音のリングに書けたフレームの数で数える (満杯で書けずに捨てたフレームは鳴らないので数えない。
        // 数えると鳴る時刻の観測が下がり続ける)。mixFrame() はフレームを書く前に呼ばれるので、前のフレームを書けたかが分かる
        if (ring_) {
            const unsigned h = ring_->written();
            const int32_t d = (int32_t)(h - lastHead_);
            lastHead_ = h;
            if (d >= 0 && d <= 64) {
                if (d == 0) return;
                frames_ += (uint64_t)d;
            } else {
                // リングを 0 に戻した (AudioRing::clearStopped()。今は libretro 版だけが呼び、ホスト版では起きない)。
                // そこまでのフレームは鳴らないので、基準を取り直す
                clock_.restart();
                return;
            }
        } else {
            frames_++;
        }
        if ((frames_ & 63) == 0) {
            if (ring_) clock_.observe(monoNs(), frames_, ring_->fill());
            if (pending_) drain();
        }
    }

    // ホスト版の主ループが毎回呼ぶ (X68000 を止めている間も)。ユーザー側のバッファに残ったイベントを出し直す
    bool idleWork() override {
        if (pending_) drain();
        return UartMidi::idleWork();
    }

protected:
    void put(uint8_t b) override {
        // リアルタイムのバイト ($F8 以上) はメッセージの途中にも入り、それだけで 1 つのイベントになる。組み立て中の
        // メッセージ (システムエクスクルーシブなど) のバイト数には足さない
        const bool realtime = b >= 0xf8;
        if (!realtime) msgBytes_++;
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        if (snd_midi_event_encode_byte(enc_, b, &ev) <= 0) return; // まだメッセージの途中
        const unsigned bytes = realtime ? 1 : msgBytes_;
        if (!realtime) msgBytes_ = 0;
        snd_seq_ev_set_source(&ev, port_);
        snd_seq_ev_set_subs(&ev);
        const int64_t mono = monoNs();
        const AlsaMidiClock::Mark before = clock_.mark();
        const int64_t t = ring_ ? clock_.schedule(mono, queueNowNs(), frames_, ring_->fill(), bytes)
                                : clock_.scheduleNow(queueNowNs(), bytes);
        snd_seq_real_time_t rt;
        rt.tv_sec = (unsigned)(t / 1000000000);
        rt.tv_nsec = (unsigned)(t % 1000000000);
        snd_seq_ev_schedule_real(&ev, queue_, 0, &rt);
        events_++;
        // ユーザー側のバッファ (64KB) も満杯なら捨てる (X68000 を止めないため)
        if (snd_seq_event_output(seq_, &ev) < 0) {
            dropped_++;
            clock_.rewind(before); // 出さなかったイベントの分は、あとのイベントを待たせない
        } else {
            unsent_++;
        }
        drain();
    }
    uint64_t nowUs() override { return 0; }

private:
    static int64_t monoNs() {
        timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
    }

    // キューの今の時刻 (ns)
    int64_t queueNowNs() {
        snd_seq_queue_status_t* st;
        snd_seq_queue_status_alloca(&st);
        if (snd_seq_get_queue_status(seq_, queue_, st) < 0) return 0;
        const snd_seq_real_time_t* rt = snd_seq_queue_status_get_real_time(st);
        return (int64_t)rt->tv_sec * 1000000000 + rt->tv_nsec;
    }

    // ユーザー側のバッファをカーネルに渡す。残れば (-EAGAIN はプールが満杯、正の値は渡しきれなかった) 次に出し直す。
    // そのほかのエラーは出し直しても直らないので、一度だけ知らせ、まだ鳴らしていない予定をすべて捨てる (ユーザー側の
    // バッファとカーネルのキューの両方。どこまで渡ったかは分からないので、一部だけ捨てるとイベントの順番が崩れる)。
    // 速さの配分を取り直し、鳴っている音を止めるバイトをすぐに 1 回ずつ送る (送れなくても繰り返さない)
    void drain() {
        const int r = snd_seq_drain_output(seq_);
        pending_ = r > 0 || r == -EAGAIN;
        if (r == 0) unsent_ = 0; // 全部カーネルに渡した
        if (r < 0 && r != -EAGAIN) {
            snd_seq_drop_output(seq_);
            dropped_ += unsent_; // 少なくとも、まだ渡していなかった分 (カーネルで捨てた分は数えない)
            unsent_ = 0;
            clock_.resetPacing();
            for (int ch = 0; ch < 16; ch++) {
                sendDirectCc(ch, 64, 0);
                sendDirectCc(ch, 123, 0);
                if (midiFamily() == GENERAL) sendDirectCc(ch, 120, 0);
            }
            if (!drainErrorShown_) fprintf(stderr, "midi: ALSA: cannot send events: %s\n", snd_strerror(r));
            drainErrorShown_ = true;
        }
    }

    // すぐに送る (キューを通さない)。snd_seq_event_output_direct() の値を返す
    int sendDirectCc(int ch, int cc, int value) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, port_);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        snd_seq_ev_set_controller(&ev, ch, cc, value);
        return snd_seq_event_output_direct(seq_, &ev);
    }

    // 相手のポートに、自分のポートからの購読があるか
    bool subscribed(int client, int dport) {
        snd_seq_port_subscribe_t* sub;
        snd_seq_port_subscribe_alloca(&sub);
        snd_seq_addr_t sender = {(unsigned char)snd_seq_client_id(seq_), (unsigned char)port_};
        snd_seq_addr_t dest = {(unsigned char)client, (unsigned char)dport};
        snd_seq_port_subscribe_set_sender(sub, &sender);
        snd_seq_port_subscribe_set_dest(sub, &dest);
        return snd_seq_get_port_subscription(seq_, sub) >= 0;
    }

    static constexpr int SILENCE_LIMIT_MS = 300; // 閉じるときに止めるバイトを送り直す時間の上限

    snd_seq_t* seq_ = nullptr;
    snd_midi_event_t* enc_ = nullptr;
    int port_ = -1;
    int queue_ = -1;
    const x68k::AudioRing* ring_; // 音のデバイスで鳴らしていなければ nullptr (今 + delay に予定する)
    const int delayMs_;
    AlsaMidiClock clock_;
    uint64_t frames_ = 0;   // 出力のフレームの位置: 音のリングに書けたフレームの数 (ring_ がなければ mixFrame() を呼ばれた数)
    unsigned msgBytes_ = 0; // 組み立て中のメッセージのバイト数
    bool pending_ = false;  // ユーザー側のバッファにイベントが残っている
    bool drainErrorShown_ = false;
    unsigned unsent_ = 0;              // 最後に全部カーネルに渡したあとに出したイベントの数
    unsigned lastHead_ = 0;            // 前に見た ring_->written()
    unsigned events_ = 0, dropped_ = 0;
};

} // namespace

bool alsaMidiAvailable() { return true; }

x68k::MidiOut* openAlsaMidi(x68k::MidiOut::Family family, int rate, const x68k::AudioRing* ring, const char* spec,
                            int delayMs, char* err, size_t errSize) {
    AlsaMidi* m = new AlsaMidi(family, rate, ring, delayMs);
    if (!m->open(spec, err, errSize)) {
        delete m;
        return nullptr;
    }
    return m;
}

} // namespace host

#else // PIX68K_HAVE_ALSA

namespace host {

bool alsaMidiAvailable() { return false; }

x68k::MidiOut* openAlsaMidi(x68k::MidiOut::Family, int, const x68k::AudioRing*, const char*, int, char* err,
                            size_t errSize) {
    snprintf(err, errSize, "this build has no ALSA sequencer output (Linux with libasound only)");
    return nullptr;
}

} // namespace host

#endif // PIX68K_HAVE_ALSA
