// MIDI ボードが送ったバイトを、USB MIDI の機器 (USB Device Class Definition for MIDI Devices 1.0) に送る (midi_out=usb、#649)。
// ここは機種によらない部分: バイト列を 4 バイトのイベントパケットに直すこと (UsbMidiPacker) と、パケットを USB の転送の側に
// 渡すこと (UsbMidi)。転送を出す submit() と、その側を起こす kick() は、使う側 (ベアメタル版は baremetal/usb_midi_out.h) が作る。
//
// UsbMidi は UartMidi (platform/uart_midi.h) を継ぐ。バイトを溜めるリング、31.25kbps の速さの配分、鳴っている音を止めるバイトの
// 差し込みは UART と同じ。安い変換器は、受けた先が 31.25kbps なのに速く送るとあふれるので、USB でも同じ速さに抑える。
// 数えるのは、変換器が MIDI の線に出すバイト数: USB MIDI のパケットはいつもステータスを持つので、ランニングステータスで届いた
// 2 バイトのノートは 3 バイトになる (変換器がステータスを省くかは確かめていない。省かないとみなすほうが、あふれない)。
// 線がいつ空くかは、転送が終わった (機器に届いた) 時刻から数える (lineBusy_)。まだ届いていない分と、届いて線に出ている途中の
// 分を合わせて FIFO の大きさ (12 バイトと、最後のパケットの端数) までしか作らないので、転送が詰まっても溜まらず、詰まりが
// 解けたあとに、止まっていた時間を取り戻そうと速く送ることはない (遅れは X68000 の演奏が休むところで縮む)。
//
// 使う側は 2 つに分かれる:
//   - パケットを作る側: UartMidi の読み手 (pump() を呼ぶコア)。できたパケットをキュー (QUEUE 個) に入れて kick() を呼ぶ。待たない
//   - 転送の側: attach()、detach()、send()、sent()、checkStall()。互いに重ならないように呼ぶこと (ベアメタル版はコア 0 で、
//     割り込みを止めてか、割り込みの中から)。転送は 1 つずつ出し、終わったら次を出す
// つなぐたびに番号 (link_) を変え、パケットには、作る側がそのとき見ていた番号を付ける。転送の側は、番号の違うパケット (前の
// 機器に向けて作ったもの。作っている途中で機器が替わることがある) を捨てる。
// 作る側は、機器がない間はバイトを捨て、番号が変わったら設定の送り直しを頼み (takeRestoreRequest())、それが届くまでのバイトも
// 捨てる。新しい機器には、止めるバイト、設定、その続きの順に届く (外している間に受けたノートは出ない)。
// 転送が STALL_US たっても終わらないか、失敗したら、その機器は使うのをやめる (failed())。挿し直すと attach() でまた使う。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/uart_midi.h"

namespace platform {

// MIDI のバイト列をイベントパケットに直す。パケットは [ケーブル番号 << 4 | CIN, バイト 1, バイト 2, バイト 3] (足りない分は 0)
//   - ランニングステータス: パケットごとにステータスを入れる
//   - システムエクスクルーシブ: 3 バイトずつ CIN 4、終わりは残りの長さで CIN 5 / 6 / 7。$F7 がないまま次のステータスが
//     来たら、$F7 を足して閉じる (host/host_midi.cpp と同じ。開いたままだと、機器が次のメッセージを取り違えうる)
//   - リアルタイム: ほかのメッセージの途中でも、すぐに 1 つのパケット (CIN 15) にする
//   - 未定義のステータス ($F4、$F5、$F9、$FD) と、ステータスのないデータ、始まりのない $F7 は捨てる。$F4 と $F5 は、ほかの
//     システムコモンと同じくランニングステータスを消し、システムエクスクルーシブを終わらせる
class UsbMidiPacker {
public:
    static constexpr int MAX_PACKETS = 2; // 1 バイトで出るパケットの数の上限 (閉じるパケットと、1 バイトのメッセージ)

    explicit UsbMidiPacker(unsigned cable = 0) : cable_((uint8_t)(cable & 15)) {}
    void setCable(unsigned cable) { cable_ = (uint8_t)(cable & 15); }

    // 1 バイト受ける。できたパケットを out(const uint8_t packet[4], unsigned bytes) に渡す (bytes は MIDI のバイト数、1-3)
    template <class Out> void feed(uint8_t b, Out&& out) {
        if (b >= 0xf8) {
            if (b == 0xf9 || b == 0xfd) ignored_++;
            else emit(out, 0xf, b, 0, 0, 1);
            return;
        }
        if (b < 0x80) {
            data(b, out);
            return;
        }
        if (sysex_) {
            // $F7 か、$F7 のない終わり
            held_[n_++] = 0xf7;
            emitHeld(out, 4u + n_);
            sysex_ = false;
            n_ = 0;
            if (b == 0xf7) return;
        }
        n_ = 0;
        status_ = 0;
        if (b == 0xf0) {
            sysex_ = true;
            held_[n_++] = b;
        } else if (b < 0xf0) {
            status_ = b;
            need_ = (b & 0xe0) == 0xc0 ? 1 : 2; // $Cx と $Dx はデータが 1 バイト
        } else if (b == 0xf1 || b == 0xf3) {
            status_ = b;
            need_ = 1;
        } else if (b == 0xf2) {
            status_ = b;
            need_ = 2;
        } else if (b == 0xf6) {
            emit(out, 5, b, 0, 0, 1);
        } else {
            ignored_++; // $F4、$F5、始まりのない $F7
        }
    }
    // 送り先が替わった: 途中のメッセージとランニングステータスを忘れる
    void restart() {
        sysex_ = false;
        status_ = n_ = 0;
    }
    uint32_t ignored() const { return ignored_; } // 捨てたバイトの数

private:
    template <class Out> void data(uint8_t b, Out&& out) {
        if (sysex_) {
            held_[n_++] = b;
            if (n_ == 3) {
                emitHeld(out, 4);
                n_ = 0;
            }
            return;
        }
        if (status_ == 0) {
            ignored_++;
            return;
        }
        held_[n_++] = b;
        if (n_ < need_) return;
        n_ = 0;
        const unsigned cin = status_ < 0xf0 ? status_ >> 4 : need_ + 1u; // システムコモンは 2 バイトが CIN 2、3 バイトが CIN 3
        emit(out, cin, status_, held_[0], need_ == 2 ? held_[1] : 0, need_ + 1u);
        if (status_ >= 0xf0) status_ = 0;
    }
    template <class Out> void emitHeld(Out&& out, unsigned cin) {
        emit(out, cin, held_[0], n_ > 1 ? held_[1] : 0, n_ > 2 ? held_[2] : 0, n_);
    }
    template <class Out> void emit(Out&& out, unsigned cin, uint8_t a, uint8_t b, uint8_t c, unsigned bytes) {
        const uint8_t p[4] = {(uint8_t)(cable_ << 4 | cin), a, b, c};
        out(p, bytes);
    }

    uint8_t cable_;
    uint8_t status_ = 0;  // チャネルメッセージ (ランニングステータス) か、データを待っているシステムコモン
    uint8_t need_ = 0;    // データのバイト数
    uint8_t held_[3] = {}; // まだパケットにしていないバイト (n_ 個)
    uint8_t n_ = 0;
    bool sysex_ = false;
    uint32_t ignored_ = 0;
};

class UsbMidi : public UartMidi {
public:
    static constexpr uint32_t QUEUE = 64;           // パケット。2 のべき乗
    static constexpr unsigned MAX_TRANSFER = 16;    // 1 回の転送に入れるパケットの数の上限
    static constexpr uint64_t STALL_US = 1000000;   // 転送がこれだけ終わらなければ、機器が止まったとみなす

    explicit UsbMidi(Family family) : UartMidi(family) { mute(); }

    // ---- 転送の側 ----
    // 機器をつなぐ。maxPackets は 1 回の転送に入れるパケットの数、cable はケーブル番号 (0 から)
    void attach(unsigned maxPackets, unsigned cable = 0) {
        __atomic_store_n(&cable_, cable, __ATOMIC_RELAXED); // link_ より先に書く
        maxPackets_ = maxPackets < 1 ? 1 : maxPackets > MAX_TRANSFER ? MAX_TRANSFER : maxPackets;
        finish(0);
        failed_ = false;
        if (++lastLink_ == 0) lastLink_ = 1;
        __atomic_store_n(&link_, lastLink_, __ATOMIC_RELEASE);
        send(); // 前の機器への残りを捨てる
    }
    // 機器が外れた (か、使うのをやめた)。出したままの転送の sent() は、このあと呼ばないこと
    void detach() {
        __atomic_store_n(&link_, 0u, __ATOMIC_RELEASE);
        finish(0);
    }
    // 転送を出していなければ、溜まったパケットを出す
    void send() {
        if (!online() || sending_) return;
        // キューから取り出す前に「送っている」にする (txIdle() が、キューが空で、送ってもいない一瞬を見ないように)
        store(sending_, true);
        uint8_t buf[MAX_TRANSFER * 4];
        const uint32_t head = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        uint32_t tail = tail_, n = 0;
        for (; tail != head && n < maxPackets_; tail++) {
            const Queued& p = queue_[tail & (QUEUE - 1)];
            if (p.link != link_) { // 前の機器に向けて作ったもの
                add(discarded_, 1);
                add(doneWire_, p.wire);
                continue;
            }
            for (int k = 0; k < 4; k++) buf[n * 4 + k] = p.b[k];
            flyingWire_ += p.wire;
            n++;
        }
        __atomic_store_n(&tail_, tail, __ATOMIC_RELEASE);
        if (n == 0) {
            store(sending_, false);
            return;
        }
        sentAt_ = nowUs();
        inFlight_ = n;
        if (!submit(buf, n * 4)) fail();
    }
    // 転送が終わった
    void sent(bool ok) {
        if (!sending_) return;
        if (!ok) {
            fail();
            return;
        }
        add(packets_, inFlight_);
        finish(nowUs());
        send();
    }
    // 出した転送が STALL_US たっても終わらなければ、使うのをやめて true
    bool checkStall(uint64_t now) {
        if (!online() || !sending_ || now - sentAt_ < STALL_US || now < sentAt_) return false;
        fail();
        return true;
    }
    bool failed() const { return failed_; } // 転送が失敗したか止まって、使うのをやめた (attach() で消える)

    // ---- どのコアからでも ----
    bool online() const { return __atomic_load_n(&link_, __ATOMIC_ACQUIRE) != 0; }
    // 作ったパケットを送り終えた (機器がなければ、いつも true)
    bool txIdle() const {
        if (!online()) return true;
        if (__atomic_load_n(&head_, __ATOMIC_ACQUIRE) != __atomic_load_n(&tail_, __ATOMIC_ACQUIRE)) return false;
        return !__atomic_load_n(&sending_, __ATOMIC_ACQUIRE);
    }
    // 作ったパケットが線に出終える時刻。txIdle() になるまでは見積もり
    uint64_t drainedAt() const override {
        const uint64_t made = UartMidi::drainedAt(), line = __atomic_load_n(&lineBusy_, __ATOMIC_ACQUIRE);
        return made > line ? made : line;
    }
    uint32_t packets() const { return __atomic_load_n(&packets_, __ATOMIC_RELAXED); }     // 送り終えたパケット
    uint32_t discarded() const { return __atomic_load_n(&discarded_, __ATOMIC_RELAXED); } // 作ったあとで機器が替わって捨てたパケット
    uint32_t ignored() const { return __atomic_load_n(&ignored_, __ATOMIC_RELAXED); }     // 送れないので捨てたバイト

protected:
    // 転送を 1 つ出す (n は 4 の倍数)。待たない。終わったら sent() を呼ぶ (submit() の中からは呼ばないこと)。
    // 出せなければ false
    virtual bool submit(const uint8_t* data, unsigned n) = 0;
    // キューにパケットを入れた。転送の側で send() を呼ばせる
    virtual void kick() = 0;

    void put(uint8_t b) override {
        wire_ = 0;
        packer_.feed(b, [this](const uint8_t* p, unsigned bytes) {
            wire_ += bytes;
            push(p, bytes);
        });
        __atomic_store_n(&ignored_, packer_.ignored(), __ATOMIC_RELAXED);
    }
    // 速さの配分で 14 バイトまでしか溜まらないので、いっぱいになるのは、前の機器への残りがまだあるときだけ
    bool canPut() override {
        return seenLink_ == 0 || head_ - __atomic_load_n(&tail_, __ATOMIC_ACQUIRE) <= QUEUE - UsbMidiPacker::MAX_PACKETS;
    }
    unsigned wireBytes() const override { return wire_; }
    // ランニングステータスで届いた 1 バイトのデータ ($Cx、$Dx) は、ステータスを付けて 2 バイトになる
    uint64_t maxWireBytes(uint64_t n) const override { return n * 2; }
    bool sleepWhenFull() const override { return true; } // 転送が終わるのを待っている間に、空回りしない
    uint64_t lineBusyUntil(uint64_t now) override {
        // 届いた数を先に読む (転送の側は lineBusy_ を先に書く)
        const uint32_t unsent = madeWire_ - __atomic_load_n(&doneWire_, __ATOMIC_ACQUIRE);
        const uint64_t line = __atomic_load_n(&lineBusy_, __ATOMIC_ACQUIRE);
        return unsent == 0 ? line : (line > now ? line : now) + (uint64_t)unsent * BYTE_US;
    }
    void beforePump() override {
        const uint32_t link = __atomic_load_n(&link_, __ATOMIC_ACQUIRE);
        if (link == seenLink_) return;
        seenLink_ = link;
        packer_.restart();
        if (link == 0) {
            mute();
            return;
        }
        // 読んでいる間にまた替わったら、ケーブル番号は次の機器のものかもしれないが、そのパケットは番号が違うので捨てられる
        packer_.setCable(__atomic_load_n(&cable_, __ATOMIC_RELAXED));
        waitForRestore();
    }

private:
    struct Queued {
        uint8_t b[4];
        uint32_t link; // どの機器に向けて作ったか
        uint8_t wire;  // 線に出るバイト数
    };
    static void store(bool& v, bool x) { __atomic_store_n(&v, x, __ATOMIC_RELEASE); }
    static void add(uint32_t& v, uint32_t n) { __atomic_store_n(&v, v + n, __ATOMIC_RELEASE); }
    // 出していた転送を片付ける。at は機器に届いた時刻 (0 なら届いていない)
    void finish(uint64_t at) {
        if (at != 0)
            __atomic_store_n(&lineBusy_, (lineBusy_ > at ? lineBusy_ : at) + (uint64_t)flyingWire_ * BYTE_US, __ATOMIC_RELEASE);
        add(doneWire_, flyingWire_); // lineBusy_ のあとに見せる
        flyingWire_ = 0;
        store(sending_, false);
    }
    void fail() {
        detach();
        failed_ = true;
    }
    void push(const uint8_t* p, unsigned wire) {
        const uint32_t head = head_;
        Queued& q = queue_[head & (QUEUE - 1)];
        for (int k = 0; k < 4; k++) q.b[k] = p[k];
        q.link = seenLink_;
        q.wire = (uint8_t)wire;
        madeWire_ += wire;
        __atomic_store_n(&head_, head + 1, __ATOMIC_RELEASE);
        kick();
    }

    UsbMidiPacker packer_;
    unsigned wire_ = 0;
    uint32_t seenLink_ = 0; // 作る側が見た link_
    uint32_t madeWire_ = 0; // 作ったパケットの線のバイト数の合計
    // キュー (作る側が head_、転送の側が tail_ を進める)
    Queued queue_[QUEUE] = {};
    uint32_t head_ = 0, tail_ = 0;
    // 転送の側
    unsigned cable_ = 0;
    uint32_t link_ = 0;     // つながっていなければ 0、つながっていれば何回目か
    uint32_t lastLink_ = 0;
    bool sending_ = false;
    bool failed_ = false;
    unsigned maxPackets_ = 1;
    uint32_t inFlight_ = 0;
    uint32_t flyingWire_ = 0;            // 出している転送の線のバイト数
    uint32_t doneWire_ = 0;              // 機器に届いたか、捨てたパケットの線のバイト数の合計
    uint64_t lineBusy_ = 0;              // 機器に届いた分が線に出終える時刻 (us)
    uint64_t sentAt_ = 0;
    uint32_t packets_ = 0, discarded_ = 0, ignored_ = 0;
};

} // namespace platform
