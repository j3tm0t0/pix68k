// MIDI ボードが送ったバイトを、UART (31.25kbps) から実機の MIDI 音源に送る (midi_out=uart)。
// ここは機種によらない部分: バイトを溜めるリング、UART に送る速さの配分、鳴っている音を止めるバイトの差し込み。
// UART に 1 バイト書く put() と、今の時刻を返す nowUs() は、使う側 (ベアメタル版は baremetal/kernel.h) が作る。
//
// 速さの配分: UART の送信 FIFO にバイトが何個残っているかを時刻から計算し (1 バイト 320us)、fifoBytes 個までしか
// 入れない。FIFO が満杯になる前にやめるので、put() は待たない。入らなかったバイトはリング (RING_SIZE 個) に残し、
// 次に pump() を呼んだときに送る。MIDI ボード (YM3802) も 31.25kbps で送るので、ふだんは溜まった量は増え続けない。
// 増えるのは、送り直し (x68k/midi_shadow.h の emit()。最大 6.4KB ほど) と、記録をまとめて処理したとき。
// リングがあふれたら (overflow())、待たずに次のようにする。ノートオフを失うと音が鳴り続けるため:
//   - 書き手は、設定の送り直しが始まる (midiRestore()) まで、受けたバイトをすべて捨てて数える (dropped())
//   - 満杯のリングとは別に、捨てる区切り (discardTo_) を書いて、読み手に溜まったバイトを捨てさせ (flushed()。どれも 5 秒ほど
//     遅れている)、すぐに止めるバイトを送らせる。止める頼みの番号や期限とは別の変数なので、同時に来た頼みと混ざらない
//   - 設定の送り直しを頼む (takeRestoreRequest())。Machine が、捨てた分も含めてそれまでに MIDI ボードが送ったバイトから覚えた
//     設定と、読みかけの状態 (ランニングステータスなど) を送り直すので、そこから元の演奏に戻る。送り直さないもの
//     (音色のシステムエクスクルーシブなど) は x68k/midi_shadow.h
//
// 鳴っている音を止める (midiReset() と requestSilence()): 16 のチャネルに、gs ではオールサウンドオフ (CC 120) と
// オールノートオフ (CC 123)、mt32 ではホールドペダルを離す (CC 64 = 0) とオールノートオフを送る (MT-32 は CC 120 を
// 受けず、ホールドペダルを踏んだままではオールノートオフで音が止まらないため)。
//   - システムエクスクルーシブの途中なら、先に $F7 で閉じ、残りのデータのバイトは次のステータスのバイトまで捨てる
//   - チャネルメッセージの途中なら、止めるバイトのあとに、そのステータスと受けたデータのバイトを送り直す
//     (ランニングステータスを変えないため)
//   - 前に止めてからチャネルメッセージを 1 つも送っていなければ、何も送らない (メニューを開くたびに 80 バイト送らない)
// midiReset() は、それまでに受けたバイトの後ろに並べる (リセットやステートを読んだときは順番が大事)。
// requestSilence() は、ほかのコアから呼んでよい (一時停止、再起動の前)。頼んだときにリングに入っていたバイト (リングの
// 書き込み位置を区切りとして覚える) を送り終えたところで差し込む (先に止めると、溜まっていたノートオンがそのあとに
// 届いて鳴り続けるため)。頼んだあとに入ったバイト (メニューを閉じて再開したあとの演奏) は、止めるバイトのあとに送る。
// 期限 (deadlineUs) を付けたときは、区切りまでのバイトと止めるバイトを期限までに送り終えられなければ、区切りまでの
// バイトを読み手の側で捨てて (flushed())、止めるバイトを先に送る (再起動の前。31.25kbps で 300ms に送れるのは
// 937 バイトなので、止めるバイト (最大 84) を除いて 850 バイトほどより多く溜まっていれば捨てる。捨てたあとに残る途中の
// メッセージは、システムエクスクルーシブなら $F7 で閉じ、チャネルメッセージなら送り直さずに捨てる)。
// 読み手は、頼みの番号、区切り、リングの書き込み位置の順に acquire で読む (頼む側は書き込み位置を読んでから区切りを、
// 区切りを書いてから番号を release で書くので、番号が見えれば区切りまでのバイトも見える)。
// 頼みには世代の番号を付ける: requestSilence() が返した番号を silenced() に渡すと、その頼み (とそれより前の頼み) の
// 止めるバイトを FIFO に入れ終えたかが分かる。入れ終えたことは、最後のバイトを put() して drainedAt() を更新したあとに
// 見せるので、silenced() が true になったあとの drainedAt() を過ぎれば、止めるバイトは UART から出終えている。
//
// コアの分け方: 書き手 (midiByte() / midiReset()) は 1 つのコア、読み手 (pump()) も 1 つのコアで、同じでも違ってもよい
// (ロックのないリング)。setPumper(SELF) なら midiByte() と idleWork() の中で pump() を呼ぶ (書き手と読み手が同じコア)。
// idleWork() は、送るものが残っている間は true を返す (合成のコアが眠らずに呼び続け、FIFO が空になる前に次を入れる)。
// OTHER なら、ほかのコアが pump() を呼ぶ。NONE (初め) なら誰も送らず、リングに溜める。
// 出口が UART でないとき (USB MIDI。platform/usb_midi.h) のために、次を継ぐ側で変えられる (既定は UART のとおり):
// canPut() (いま put() してよいか)、wireBytes() (put() で線に出るバイト数)、maxWireBytes() (n バイトが線に出る数の上限)、
// lineBusyUntil() (線がいつ空くか)、sleepWhenFull() (空きがないときに眠ってよいか)、beforePump() (pump() の初め)。
// beforePump() からは、mute() (送り先がない。バイトも止める頼みも捨てる) と waitForRestore() (送り先が替わった) を呼べる。
// waitForRestore() のあとは、止めるバイトのほかは、そのとき頼んだ設定の送り直し (番号で見分ける。前の機器の頼みに応えたものが、
// 音を作るコアへの記録に残っていて、あとから届くことがある) が届くまで捨てる。新しい送り先には、
// 止めるバイト、設定、その続きの順に届く。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/playout_clock.h"
#include "x68k/midi_out.h"

namespace platform {

class UartMidi : public x68k::MidiOut {
public:
    static constexpr uint32_t BYTE_US = 320;   // 31.25kbps で 1 バイト (スタートビット、8 ビット、ストップビット)
    static constexpr uint32_t RING_SIZE = 16384; // 2 のべき乗
    static constexpr int DEFAULT_FIFO = 12;      // PL011 の FIFO は 16 バイト。時刻のずれの分だけ少なくする
    enum Pumper { NONE, SELF, OTHER };

    // fifoBytes が 0 以下なら速さを配分しない (pump() で溜まった分をすべて送る。ホスト版でファイルに書くとき)
    explicit UartMidi(Family family = GENERAL, int fifoBytes = DEFAULT_FIFO) : family_(family), fifo_(fifoBytes) {}

    // バイトを、同じ所の音が出力に出る時刻まで待ってから送る (platform/playout_clock.h。使い始める前に呼ぶ)。trimUs は、
    // そこからさらに遅らせる時間 (負なら早める)。clock が nullptr か、まだ時刻が分からなければ、受けた時刻から数える。
    // 呼ばなければ待たずに送る。止める頼みが来たら、待っているバイトもすぐに送る。
    // 受けたときに覚えるのは「書いたフレームの番号」で、時刻は送る直前に求める。音が足りなくなって溜め直す間は、音が出る
    // 時刻の見積もりが変わっていくため (受けたときの見積もりで送ると、溜め直しが速いときに MIDI が遅れ、詰まって出る)
    void setClock(const PlayoutClock* clock, int32_t trimUs) {
        clock_ = clock;
        trimUs_ = trimUs;
        timed_ = true;
    }

    // ---- 書き手 ----
    void midiByte(uint8_t b) override {
        if (lost_) countDrop();
        else if (!push(b)) overflow();
        if (pumper() == SELF) pump(nowUs());
    }
    void midiReset() override {
        // 捨てている間は、もう止めるよう頼んである
        if (!lost_ && !push(RESET_ENTRY)) overflow();
        if (pumper() == SELF) pump(nowUs());
    }
    void midiRestore(uint32_t request) override {
        // あふれたあとなら、どの頼みの送り直しからでも戻ってよい (この続きは、そこから欠けずに届く)
        if (push(RESTORE_ENTRY | (request & RESTORE_REQUEST_MASK) << REQUEST_SHIFT)) lost_ = false;
        else overflow(); // 読み手がまだリングを空けていない。もう一度頼む
        if (pumper() == SELF) pump(nowUs());
    }
    // 設定の送り直し (最大 6.4KB ほど) が入るだけリングが空くまでは、まだ頼まない
    uint32_t takeRestoreRequest() override {
        const uint32_t r = __atomic_load_n(&restoreReq_, __ATOMIC_ACQUIRE);
        if (r == restoreTaken_ || backlog() > RING_SIZE / 4) return 0;
        const uint32_t id = r & RESTORE_REQUEST_MASK;
        if (id != 0) restoreTaken_ = r; // 0 は使わない番号 (wantRestore() がすぐ次に進める)
        return id;
    }
    Family midiFamily() const override { return family_; }
    bool idleWork() override {
        if (pumper() != SELF) return false;
        // 送る時刻を待っているだけなら、眠ってよい (呼ぶ側は長くても数十 us で起きて、また呼ぶ)
        return pump(nowUs()) != 0 || (!idle() && !held_ && !sleepWhenFull());
    }

    // ---- どのコアからでも ----
    // 鳴っている音を止めるよう頼む。deadlineUs (0 なら期限なし) までに止めるバイトを UART から出し終えられるよう、
    // 間に合わなければ溜まったバイトを捨てる。返した番号を silenced() に渡す
    uint32_t requestSilence(uint64_t deadlineUs = 0) {
        // 区切り (今のリングの書き込み位置) と期限は番号より先に書く (読み手は番号を acquire で読んでから読む)。
        // 前の頼みをまだ済ませていなければ、区切りは新しいほうになる (前の頼みもそこで済ませる。二つのコアから同時に
        // 頼んでも先へ進んだほうを残す)。期限は近いほうを残す。期限のある頼みの区切りは別にも持ち、期限より先に書く
        // (読み手が、前の頼みを済ませたときに、まだ済ませていない頼みの期限を消さないように)。
        // 区切りは release で書く: 読み手が区切りを acquire で読んでからリングの書き込み位置を読めば、区切りを書く前に
        // ここで読んだ位置 h より前の位置は読まない (読み手の位置 head >= 区切り。まだ書いていない所を読まない)。
        // 位置は 64 ビットなので、一周して比べ方が壊れることはない (最大の速さで 1 億年ほど)
        const uint64_t h = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        raise(silenceMark_, h);
        if (deadlineUs != 0) raise(deadlineMark_, h);
        if (deadlineUs != 0) nearerDeadline(deadlineUs);
        return __atomic_add_fetch(&silenceReq_, 1u, __ATOMIC_ACQ_REL);
    }
    // 番号 gen の頼みの止めるバイトを FIFO に入れ終えた
    bool silenced(uint32_t gen) const { return (int32_t)(__atomic_load_n(&silenceDone_, __ATOMIC_ACQUIRE) - gen) >= 0; }
    void setPumper(Pumper p) { __atomic_store_n(&pumper_, (unsigned)p, __ATOMIC_RELEASE); }
    Pumper pumper() const { return (Pumper)__atomic_load_n(&pumper_, __ATOMIC_ACQUIRE); }
    // リングに溜まっている数 (止めるために差し込むバイトは入らない)
    uint32_t backlog() const {
        return (uint32_t)(__atomic_load_n(&head_, __ATOMIC_ACQUIRE) - __atomic_load_n(&tail_, __ATOMIC_ACQUIRE));
    }
    // 送るものがない (止める頼みを済ませ、差し込むバイトもなく、リングも空)
    bool idle() const {
        const uint32_t req = __atomic_load_n(&silenceReq_, __ATOMIC_ACQUIRE);
        if ((int32_t)(__atomic_load_n(&silenceDone_, __ATOMIC_ACQUIRE) - req) < 0) return false;
        // リングの残りを先に読む (読み手は RESET_ENTRY を読むと injDone_ を false にしてから tail_ を書くので、
        // この順なら、差し込みを始めたところを空と見誤らない)
        if (backlog() != 0) return false;
        return __atomic_load_n(&injDone_, __ATOMIC_ACQUIRE);
    }
    // FIFO に入れたバイトを線に送り終える時刻 (us)。idle() になったあと、これを過ぎれば線も空いている
    virtual uint64_t drainedAt() const { return __atomic_load_n(&busyUntil_, __ATOMIC_ACQUIRE); }
    uint32_t sent() const { return __atomic_load_n(&sent_, __ATOMIC_RELAXED); }
    uint32_t dropped() const { return __atomic_load_n(&dropped_, __ATOMIC_RELAXED); } // リングがあふれて捨てた
    uint32_t flushed() const { return __atomic_load_n(&flushed_, __ATOMIC_RELAXED); } // 期限に間に合わず捨てた
    uint32_t maxBacklog() const { return __atomic_load_n(&maxBacklog_, __ATOMIC_RELAXED); }
    uint32_t overflows() const { return __atomic_load_n(&overflows_, __ATOMIC_RELAXED); } // リングがあふれた回数
    // 送り先がないか、設定の送り直しを待っていて捨てたバイト
    uint32_t muted() const { return __atomic_load_n(&muted_, __ATOMIC_RELAXED); }
    // 最後に送ったバイトが、受けてから送るまで待った時間 (us。ログ用)
    uint32_t holdUs() const { return __atomic_load_n(&holdUs_, __ATOMIC_RELAXED); }
    uint32_t resets() const { return __atomic_load_n(&resets_, __ATOMIC_RELAXED); }

    // ---- 読み手 ----
    // 時刻 now (us) に、FIFO に入るだけ送る。送ったバイトの数を返す
    int pump(uint64_t now) {
        int n = 0;
        uint64_t tail = tail_;
        // 番号、区切り、リングの書き込み位置の順に、どれも acquire で読む。頼む側は書き込み位置を読んでから区切りを、
        // 区切りを書いてから番号を release で書くので、番号が見えれば区切りも見え、区切りが見えれば書き込み位置は
        // 区切りより前にならない (区切りまでのバイトは書き終えている)
        const uint32_t req = __atomic_load_n(&silenceReq_, __ATOMIC_ACQUIRE);
        bool pending = req != silenceSeen_;
        uint64_t mark = tail;
        if (pending) mark = __atomic_load_n(&silenceMark_, __ATOMIC_ACQUIRE);
        betweenReads();
        // あふれたときに捨てる区切りも、リングの書き込み位置より先に読む (書く側は、書き込み位置を進めたあとに書く)
        const uint64_t discardTo = __atomic_load_n(&discardTo_, __ATOMIC_ACQUIRE);
        const uint64_t head = __atomic_load_n(&head_, __ATOMIC_ACQUIRE);
        beforePump();
        const uint64_t line = lineBusyUntil(now);
        if (line != busyUntil_) __atomic_store_n(&busyUntil_, line, __ATOMIC_RELEASE);
        int room = gate_ == CLOSED ? 1 << 30 : space(now);
        if (discardTo > tail) {
            __atomic_store_n(&flushed_, flushed_ + (uint32_t)(discardTo - tail), __ATOMIC_RELAXED);
            tail = discardTo;
            // 捨てたメッセージの続きは送らない。すぐに止める (止めるバイトを差し込んでいる途中なら、初めから)
            status_ = 0;
            have_ = 0;
            restartReset();
        }
        if (mark < tail) mark = tail; // もう送った位置 (前に済ませた頼みの区切り)
        if (mark > head) mark = head; // 上のとおり起きないが、まだ書いていない所は読まない
        uint64_t deadline = 0;
        if (pending) deadline = __atomic_load_n(&silenceDeadline_, __ATOMIC_ACQUIRE);
        if (pending && mark != tail) {
            // 期限のある頼み: 区切りまでのバイト、止めるバイト、FIFO に残っている分を期限までに送れなければ、
            // 区切りまでのバイトを捨てる
            const uint64_t busy = busyUntil_ > now ? busyUntil_ - now : 0;
            const uint64_t need = busy + maxWireBytes(mark - tail + (injLen_ - injPos_) + sizeof inj_) * BYTE_US;
            if (deadline != 0 && now + need > deadline) {
                __atomic_store_n(&flushed_, flushed_ + (uint32_t)(mark - tail), __ATOMIC_RELAXED);
                tail = mark;
                // 送っていたチャネルメッセージの続きは捨てたので、止めたあとに送り直さない (ランニングステータスも
                // 消し、次のステータスのバイトまでデータは捨てる)。システムエクスクルーシブとシステムコモンは閉じる
                status_ = 0;
                have_ = 0;
            }
        }
        held_ = false;
        for (;;) {
            if (gate_ != OPEN && injPos_ == injLen_ && tail != head && !(pending && tail == mark)) {
                // 送り先がないか、設定の送り直しを待っている。時刻を待たずに捨てる
                const uint32_t e = ring_[(uint32_t)tail & (RING_SIZE - 1)];
                if (gate_ == CLOSED || (e & KIND) != RESTORE_ENTRY || !answers(e >> REQUEST_SHIFT)) {
                    tail++;
                    if ((e & KIND) < RESET_ENTRY) __atomic_store_n(&muted_, muted_ + 1, __ATOMIC_RELAXED);
                    continue;
                }
            }
            if (room <= 0 || !canPut()) break;
            uint8_t b;
            bool last = false; // 差し込むバイトの最後
            if (injPos_ < injLen_) {
                b = inj_[injPos_++];
                last = injPos_ == injLen_;
            } else if (pending && tail == mark) {
                // 区切りまで送った (requestSilence())。req までの頼みをまとめて済ませる
                pending = false;
                silenceSeen_ = req;
                // 済ませた頼みの期限を消す。そのあとで区切りを見て、ここより先にあれば、まだ済ませていない頼み (req を読んだ
                // あとに来た) のものなので戻す。頼む側は区切りを書いてから期限を見るので (どれも seq_cst)、同時に頼まれても、
                // 頼む側が消えた期限を見て自分の期限を書くか、ここで新しい区切りが見えるかのどちらかになり、失われない。
                // 区切りが同じなら、捨てるものがないので消してよい
                clearingDeadline(false);
                if (deadline != 0 && __atomic_compare_exchange_n(&silenceDeadline_, &deadline, (uint64_t)0, false,
                                                                 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
                    clearingDeadline(true);
                    if (__atomic_load_n(&deadlineMark_, __ATOMIC_SEQ_CST) > tail) nearerDeadline(deadline);
                }
                startReset();
                injGen_ = req;
                if (injLen_ == 0) finishInjection(); // 止めるものがない
                continue;
            } else if (tail != head) {
                const uint32_t slot = (uint32_t)tail & (RING_SIZE - 1);
                if (timed_) {
                    if (!pending && waiting(slot, now)) {
                        held_ = true;
                        break;
                    }
                    __atomic_store_n(&holdUs_, (uint32_t)now - receivedAt_[slot], __ATOMIC_RELAXED);
                }
                const uint32_t e = ring_[slot] & KIND;
                tail++;
                if (e == RESET_ENTRY || e == RESTORE_ENTRY) {
                    gate_ = OPEN;
                    startReset();
                    continue;
                }
                b = (uint8_t)e;
                if (!accept(b)) continue;
            } else {
                break;
            }
            put(b);
            const unsigned wire = wireBytes();
            __atomic_store_n(&busyUntil_, (busyUntil_ > now ? busyUntil_ : now) + wire * BYTE_US, __ATOMIC_RELEASE);
            if (last) finishInjection(); // put() と busyUntil_ のあとに見せる
            room -= (int)wire;
            n++;
        }
        __atomic_store_n(&tail_, tail, __ATOMIC_RELEASE);
        if (n) __atomic_store_n(&sent_, sent_ + (uint32_t)n, __ATOMIC_RELAXED);
        return n;
    }

protected:
    // UART に 1 バイト書く (FIFO に空きがあるときだけ呼ぶ)
    virtual void put(uint8_t b) = 0;
    // 今の時刻 (us)。setPumper(SELF) のときに使う
    virtual uint64_t nowUs() = 0;
    // いま put() してよいか (false なら、バイトはリングに残して次の pump() で送る)
    virtual bool canPut() { return true; }
    // 直前の put() で線に出るバイト数 (まとめてから出すなら、まとまるまで 0)
    virtual unsigned wireBytes() const { return 1; }
    // リングの n バイトが線に出るときの数の上限 (期限に間に合うかの見積もり)
    virtual uint64_t maxWireBytes(uint64_t n) const { return n; }
    // put() したバイトを線に送り終える時刻。pump() のたびに求め直し、FIFO の空きと期限に使う (既定は put() した時刻から数える)
    virtual uint64_t lineBusyUntil(uint64_t now) {
        (void)now;
        return busyUntil_;
    }
    // FIFO に空きがない間は、idleWork() が false を返して眠ってよいか。UART では、FIFO が空になる前に次を入れるため眠らない
    virtual bool sleepWhenFull() const { return false; }
    // pump() の初めに呼ぶ (読み手のコア)
    virtual void beforePump() {}
    // beforePump() から: 送り先がない。リングのバイトと止める頼みを捨てる
    void mute() {
        forget();
        gate_ = CLOSED;
        if (injPos_ < injLen_) {
            injPos_ = injLen_ = 0;
            finishInjection();
        }
    }
    // beforePump() から: 送り先が替わった。設定の送り直しを頼み、それが届くまでリングのバイトを捨てる。止めるバイトを
    // 差し込んでいる途中なら、新しい送り先に初めから送る
    void waitForRestore() {
        forget();
        gate_ = WAITING;
        if (injPos_ < injLen_) restartReset();
        voice_ = true;
        gateRequest_ = wantRestore();
    }
    // 試験用: pump() が頼みの番号を読んだあと、リングの書き込み位置を読む前に呼ぶ (読む順番の試験で、その間に書き手が
    // バイトと頼みを入れる)
    virtual void betweenReads() {}
    // 試験用: 済ませた頼みの期限を消す直前 (cleared = false) と直後 (true) に呼ぶ
    virtual void clearingDeadline(bool cleared) { (void)cleared; }
    // 試験用: リングが空のときに、読み書きの位置を pos にする (長く動かしたあとを真似る)
    void setPositionForTest(uint64_t pos) { head_ = tail_ = pos; }

private:
    // リングの要素: 下の 9 ビットがバイトか印、その上が HAS_FRAME、REQUEST_SHIFT から上は RESTORE_ENTRY の頼みの番号
    static constexpr uint32_t KIND = 0x1ff, REQUEST_SHIFT = 10;
    static constexpr uint32_t RESET_ENTRY = 0x100;
    static constexpr uint32_t RESTORE_ENTRY = 0x101; // midiRestore(): 音を止め、続くバイトが設定の送り直し
    static constexpr uint32_t HAS_FRAME = 0x200; // frame_ に、受けたときに書いてあったフレームの番号がある
    // 受けてからこれだけたてば、音が出ていなくても送る (音のバッファ 340ms と微調整 500ms より長く)
    static constexpr int32_t MAX_HOLD_US = 2000000;

    bool push(uint32_t e) {
        const uint64_t head = head_;
        const uint32_t used = (uint32_t)(head - __atomic_load_n(&tail_, __ATOMIC_ACQUIRE));
        if (used >= RING_SIZE) return false;
        const uint32_t slot = (uint32_t)head & (RING_SIZE - 1);
        if (timed_) {
            uint64_t due;
            receivedAt_[slot] = (uint32_t)nowUs();
            if (clock_ != nullptr) {
                frame_[slot] = clock_->written();
                if (clock_->dueUs(frame_[slot], due)) e |= HAS_FRAME;
            }
        }
        ring_[slot] = e;
        __atomic_store_n(&head_, head + 1, __ATOMIC_RELEASE);
        if (used + 1 > maxBacklog_) __atomic_store_n(&maxBacklog_, used + 1, __ATOMIC_RELAXED);
        return true;
    }
    // リングの slot のバイトは、まだ送る時刻でない
    bool waiting(uint32_t slot, uint64_t now) const {
        const int32_t waited = (int32_t)((uint32_t)now - receivedAt_[slot]); // ほかのコアが今入れたものなら、負になりうる
        if (waited >= MAX_HOLD_US) return false;
        uint64_t due;
        if ((ring_[slot] & HAS_FRAME) == 0 || !clock_->dueUs(frame_[slot], due)) return waited < trimUs_;
        const int64_t left = (int64_t)(due - now) + trimUs_;
        return left > 0 && left <= MAX_HOLD_US; // これより先なら、時刻がおかしいとみなして待たない
    }
    // 書き手: リングがあふれた (先頭の説明)
    void overflow() {
        lost_ = true;
        countDrop();
        __atomic_store_n(&overflows_, overflows_ + 1, __ATOMIC_RELAXED);
        __atomic_store_n(&discardTo_, head_, __ATOMIC_RELEASE); // 溜まったバイトを捨てて、すぐに止める
        (void)wantRestore();
    }
    // 設定の送り直しを頼み、番号を返す (書き手と読み手のどちらからも呼ぶ)
    uint32_t wantRestore() {
        uint32_t id;
        do id = __atomic_add_fetch(&restoreReq_, 1u, __ATOMIC_ACQ_REL) & RESTORE_REQUEST_MASK;
        while (id == 0);
        return id;
    }
    // 番号 request の送り直しは、読み手が待っている頼みか、それよりあとの頼みに応えたもの (番号は 18 ビットで一周する)
    bool answers(uint32_t request) const {
        return request != 0 && ((request - gateRequest_) & RESTORE_REQUEST_MASK) <= RESTORE_REQUEST_MASK / 2;
    }
    // 止める頼みの期限を、今あるものより近ければ us にする
    void nearerDeadline(uint64_t us) {
        uint64_t d = __atomic_load_n(&silenceDeadline_, __ATOMIC_SEQ_CST);
        while ((d == 0 || us < d) &&
               !__atomic_compare_exchange_n(&silenceDeadline_, &d, us, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        }
    }
    static void raise(uint64_t& v, uint64_t to) {
        uint64_t m = __atomic_load_n(&v, __ATOMIC_SEQ_CST);
        while (to > m && !__atomic_compare_exchange_n(&v, &m, to, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        }
    }
    // 読み手: 受け取る側の状態を忘れる (送り先が替わった)。何が鳴っているかは分からない
    void forget() {
        status_ = have_ = common_ = 0;
        inSysex_ = skip_ = false;
        voice_ = true;
    }
    void countDrop() { __atomic_store_n(&dropped_, dropped_ + 1, __ATOMIC_RELAXED); }
    // 差し込むバイトを FIFO に入れ終えた (止める頼みのものなら、その番号を済ませたことにする。midiReset() のものなら
    // injGen_ は済ませた番号のままなので変わらない)
    void finishInjection() {
        __atomic_store_n(&silenceDone_, injGen_, __ATOMIC_RELEASE);
        __atomic_store_n(&injDone_, true, __ATOMIC_RELEASE);
    }

    // FIFO にあと何バイト入れてよいか
    int space(uint64_t now) const {
        if (fifo_ <= 0) return 1 << 30;
        if (busyUntil_ <= now) return fifo_;
        const uint64_t left = (busyUntil_ - now + BYTE_US - 1) / BYTE_US; // まだ送り終えていないバイト
        return left >= (uint64_t)fifo_ ? 0 : fifo_ - (int)left;
    }

    // X68000 が送ったバイトを UART に送るか決め、受け取る側がどこまで読んだかを覚える
    bool accept(uint8_t b) {
        if (b >= 0xf8) return true; // リアルタイム
        if (b & 0x80) {
            if (skip_) {
                skip_ = false;
                if (b == 0xf7) return false; // 閉じたシステムエクスクルーシブの終わり
            }
            inSysex_ = b == 0xf0;
            common_ = 0;
            if (b >= 0xf0) {
                status_ = 0; // システムのメッセージはランニングステータスを消す
                if (b == 0xf2) common_ = 2;
                else if (b == 0xf1 || b == 0xf3) common_ = 1;
            } else {
                status_ = b;
                need_ = ((b & 0xe0) == 0xc0) ? 1 : 2; // $Cx と $Dx はデータが 1 バイト
                have_ = 0;
                voice_ = true;
            }
            return true;
        }
        if (skip_) return false;
        if (inSysex_) return true;
        if (common_ > 0) {
            common_--;
            return true;
        }
        // ステータスのないデータのバイトは捨てる (止めるバイトを送ったあと、受け取る側には $Bx が残っているため)
        if (status_ == 0) return false;
        data_[have_++] = b;
        if (have_ >= need_) have_ = 0;
        voice_ = true;
        return true;
    }

    // 止めるバイトを、差し込んでいる途中なら初めから作り直す (済ませる頼みの番号は変えない)
    void restartReset() {
        const bool busy = injPos_ < injLen_;
        const uint32_t gen = injGen_;
        if (busy) voice_ = true;
        startReset();
        if (busy) injGen_ = gen;
    }
    // 鳴っている音を止めるバイトを作る (送るのは pump())
    void startReset() {
        int n = 0;
        if (gate_ == CLOSED) { // 送り先がない
            injPos_ = injLen_ = 0;
            injGen_ = silenceDone_;
            return;
        }
        if (inSysex_ || common_ > 0) {
            if (inSysex_) inj_[n++] = 0xf7;
            inSysex_ = false;
            common_ = 0;
            skip_ = true;
        }
        if (voice_) {
            for (uint8_t ch = 0; ch < 16; ch++) {
                inj_[n++] = (uint8_t)(0xb0 | ch);
                inj_[n++] = family_ == MT32 ? 64 : 120;
                inj_[n++] = 0;
                inj_[n++] = 123;
                inj_[n++] = 0;
            }
            if (status_ != 0) {
                inj_[n++] = status_;
                for (int i = 0; i < have_; i++) inj_[n++] = data_[i];
            }
            voice_ = false;
            __atomic_store_n(&resets_, resets_ + 1, __ATOMIC_RELAXED);
        }
        injPos_ = 0;
        injLen_ = n;
        injGen_ = silenceDone_; // midiReset() のものなら、済ませた番号は変えない (requestSilence() のものは呼び手が置き換える)
        __atomic_store_n(&injDone_, n == 0, __ATOMIC_RELEASE);
    }

    const Family family_;
    const int fifo_;
    unsigned pumper_ = NONE;
    // 止める頼み: 書くのは requestSilence() (silenceReq_、silenceDeadline_) と読み手 (silenceDone_、silenceSeen_)
    uint32_t silenceReq_ = 0, silenceDone_ = 0, silenceSeen_ = 0, injGen_ = 0;
    uint64_t silenceDeadline_ = 0;
    uint64_t deadlineMark_ = 0; // 期限のある頼みの区切り
    uint64_t discardTo_ = 0;    // あふれた: ここまで捨てて止める (書き手が書く)
    uint64_t silenceMark_ = 0; // 頼んだときのリングの書き込み位置 (ここまで送ったら止めるバイトを入れる)
    // リング (書き手が head_、読み手が tail_ を進める)
    uint32_t ring_[RING_SIZE];
    // 設定の送り直しの頼みの番号と、そのうち takeRestoreRequest() が返したもの (X68000 を動かすコアだけが書く)。X68000 を
    // 動かすコアが何度も読むので、よく書く変数から離しておく
    uint32_t restoreReq_ = 0, restoreTaken_ = 0;
    // そのバイトを受けた時刻 (us の下位 32 ビット) と、そのとき書いてあったフレームの番号 (setClock() を呼んだときだけ使う)
    uint32_t receivedAt_[RING_SIZE], frame_[RING_SIZE];
    const PlayoutClock* clock_ = nullptr;
    int32_t trimUs_ = 0;
    bool timed_ = false;
    bool held_ = false; // 読み手: 送る時刻を待っている
    uint32_t holdUs_ = 0;
    uint64_t head_ = 0, tail_ = 0; // 一周しないよう 64 ビット
    bool lost_ = false; // 書き手: あふれたので、midiRestore() まで捨てる
    // 読み手の状態
    uint64_t busyUntil_ = 0; // FIFO に入れたバイトを送り終える時刻 (us)
    uint8_t status_ = 0, need_ = 0, have_ = 0, data_[2] = {};
    uint8_t common_ = 0; // システムコモンの残りのデータのバイト
    bool inSysex_ = false, skip_ = false;
    bool voice_ = true; // 前に止めてからチャネルメッセージを送った (初めは、前に何が鳴っていたか分からないので true)
    // リングのバイトを送るか: OPEN なら送る、WAITING なら頼み gateRequest_ に応えた RESTORE_ENTRY まで捨てる、CLOSED なら捨てる
    enum Gate : uint8_t { OPEN, WAITING, CLOSED } gate_ = OPEN;
    uint32_t gateRequest_ = 0;
    uint8_t inj_[1 + 16 * 5 + 3];
    int injPos_ = 0, injLen_ = 0;
    bool injDone_ = true;
    // 数 (読むのはほかのコア)
    uint32_t sent_ = 0, dropped_ = 0, flushed_ = 0, maxBacklog_ = 0, resets_ = 0, overflows_ = 0, muted_ = 0;
};

} // namespace platform
