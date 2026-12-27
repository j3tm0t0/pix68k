// MB89352 (SPC) と SCSI の装置 (説明と根拠は spc.h)。
//
// 前半が SPC (レジスタ、セレクション、マニュアル転送、ハード転送と FIFO)、後半がバスの向こうのターゲット
// (フェーズの進め方、メッセージ、ハードディスクと CD-ROM 装置のコマンド)。
#include "x68k/spc.h"

#include "x68k/scsi_disk.h"

#include <string.h>

namespace x68k {

// 共通の部品 (be16 など、cdbSize()、追加センスコード ASC_*、操作コード OP_*)。センスキーとステータスは Spc のものを使う
using namespace scsi;

namespace {

// CD の番地: 論理ブロックのまま (4 バイト) か、分・秒・フレーム (0、M、S、F)。1 秒は 75 フレーム
void putMsf(uint8_t* p, uint32_t frames) {
    p[0] = 0;
    p[1] = (uint8_t)(frames / (60 * 75));
    p[2] = (uint8_t)(frames / 75 % 60);
    p[3] = (uint8_t)(frames % 75);
}
// 絶対位置: MSF では、論理ブロック 0 が 00:02:00 (150 フレーム。SCSI-2 の 14.1.1)
void putAddress(uint8_t* p, uint32_t lba, bool msf) {
    if (msf) putMsf(p, lba + 150);
    else put32(p, lba);
}

} // namespace

Spc::~Spc() { delete cd_; }

// ================================================================ SPC

// X68000 のリセット: SPC はリセットと切り離しの状態 (SCTL の bit7 = 1) になり、バスの装置もリセットされる
void Spc::reset() { // 説明は上
    chipReset();
    sctl_ = SCTL_RESET;
    bdid_ = 0;
    for (auto& s : sense_) memset(s, 0, sizeof s); // どの装置のセンスデータもなし
    if (cd_) cd_->reset();
}

// SCTL の bit7: レジスタと制御回路のリセット。バスから切り離される (BDID と SCTL はそのまま)
void Spc::chipReset() {
    dropBus();
    scmd_ = 0;
    ints_ = 0;
    sdgc_ = 0;
    pctl_ = 0;
    temp_ = 0;
    transferCount_ = 0;
    fifoCount_ = 0;
    endInts_ = 0;
    fifoIn_ = false;
    atnOut_ = false;
    selWait_ = false;
}

// SCSI バスのリセット (RST): 装置はコマンドを捨ててバスフリーになり、センスデータも消える。
// (SCSI-2 の 6.2.2.1 では、リセットのあとの最初のコマンドに UNIT ATTENTION を返す。ここでは返さない:
// 起動の最初のコマンドを失敗させないため。CD-ROM 装置の媒体の入れ替えの UNIT ATTENTION も、リセットで消す)
// SPC は Reset Condition の割り込みを出す (BDID、SCTL、SCMD、PCTL、転送カウンタは変わらない。Inside X68000)
void Spc::busReset() {
    dropBus();
    fifoCount_ = 0;
    endInts_ = 0;
    atnOut_ = false;
    selWait_ = false;
    for (auto& s : sense_) memset(s, 0, sizeof s);
    if (cd_) cd_->reset();
    ints_ |= INTS_RESET;
}

uint8_t Spc::popFifo() {
    const uint8_t head = fifo_[0];
    fifoCount_--;
    memmove(fifo_, fifo_ + 1, fifoCount_);
    if (fifoCount_ == 0 && endInts_) { // 読み終えたので、ハード転送が終わる
        ints_ |= endInts_;
        endInts_ = 0;
    }
    return head;
}

// レジスタを読む (並びとビットは spc.h の表)。表にない番号 (3、15) は $FF
uint8_t Spc::read(int index) {
    if (index == DREG) return readData(); // FIFO から取り出す (前後でバスの転送を進める)
    run(); // ほかのレジスタは、読む前にバスの上の転送を進めておく
    if (index == TEMP) return readTemp();
    if (index == PSNS) return psns();
    if (index == SSTS) return ssts();
    if (index >= TCH && index <= TCL) {
        const int shift = 8 * (TCL - index); // TCH が bit23-16、TCM が bit15-8、TCL が bit7-0
        return (uint8_t)(transferCount_ >> shift);
    }
    if (index == BDID) return (uint8_t)(1u << bdid_); // 自分の ID のビット
    if (index == MBC) return (uint8_t)(transferCount_ & 0x0f);
    if (index == SERR) return 0x00; // パリティなどのエラーは起きない
    // 書いた値をそのまま返すレジスタ
    const uint8_t* held = index == SCTL ? &sctl_ : index == SCMD ? &scmd_ : index == INTS ? &ints_ : index == PCTL ? &pctl_ : nullptr;
    return held ? *held : 0xff;
}

uint8_t Spc::readData() {
    run();
    const uint8_t byte = fifoIn_ && fifoCount_ ? popFifo() : 0; // 入力の向きで FIFO にあるときだけ
    run(); // 空いた分を、バスから取り込む
    return byte;
}

// マニュアル転送: ターゲットが出しているバスのデータ (ACK を返したあとも、戻すまでは同じバイト)。
// 出していなければ、書いた値。
// ACK を出している間は、Set ACK のときに覚えたバイトを返す (ステートを戻した直後は、イメージが
// まだ読み込まれていないことがある)
uint8_t Spc::readTemp() {
    const bool targetDrives = connected_ && (tphase_ & PSNS_IO); // 入力のフェーズのターゲットがバスにデータを出す
    if (!targetDrives) return temp_;
    if (ack_) return ackValid_ ? ackByte_ : temp_;
    return req() ? busIn() : temp_;
}

// レジスタに書く。表にない番号と、読むだけのレジスタ (MBC、SSTS、SERR) は、書いても何も起きない
void Spc::write(int index, uint8_t value) {
    switch (index) {
    case BDID: bdid_ = value & 7; return;
    case SCTL: writeControl(value); return;
    case SCMD: writeCommand(value); return;
    case INTS: clearInterrupts(value); return;
    case SDGC: sdgc_ = value; return;
    case PCTL: pctl_ = value & (PCTL_BUSFREE_INT | 7); return;
    case DREG: pushFifo(value); return;
    case TEMP: temp_ = value; return; // タイムアウトのあとは $00 を書いて、バスに出している ID を下げる (Inside X68000)
    case TCH: setCounterByte(16, value); return;
    case TCM: setCounterByte(8, value); return;
    case TCL: setCounterByte(0, value); return;
    }
}

// SCTL。bit7 はレジスタと制御回路のリセット、bit6 は転送の制御回路だけのリセット (バスとの結合は変わらない)
// リセットを解くときに SCMD の RST は残っていない (writeCommand() と同じ理由。前の版のステートを読むと、残っていることがある)
void Spc::writeControl(uint8_t value) {
    if (sctl_ & SCTL_RESET) scmd_ &= (uint8_t)~SCMD_RST;
    sctl_ = value;
    if (value & SCTL_RESET) {
        chipReset();
        return;
    }
    if (value & SCTL_CONTROL_RESET) {
        xfer_ = pad_ = false;
        fifoCount_ = 0;
        endInts_ = 0;
    }
}

// SCMD。リセットの間 (SCTL の bit7) は、RST もコマンドも受け付けない。RST の操作は無効 (Inside X68000 の PDF 480 ページ) なので、
// 書いた RST は残さない (残すと、リセットを解いたときに、バスをリセットしていないのに RST が出ていることになる)。
// RST (bit4) を 0 から 1 にしたときにバスがリセットされる。RST が 1 の間はコマンドを実行しない
void Spc::writeCommand(uint8_t value) {
    const bool rstWasOn = (scmd_ & SCMD_RST) != 0;
    if (sctl_ & SCTL_RESET) {
        scmd_ = value & (uint8_t)~SCMD_RST;
        return;
    }
    scmd_ = value;
    if (!(value & SCMD_RST)) command(value);
    else if (!rstWasOn) busReset();
}

// INTS に書く: 1 のビットの要因を消す。
// 答えのなかったセレクションのあと (SEL を出したまま): Time Out を消したとき、転送カウンタが 0 なら信号をすべて
// 戻して、結合していない状態になる。新しい待ち時間を転送カウンタに入れてから消すと、その時間だけもう一度応答を
// 待ち、また Time Out になる。Time Out が出たとき、転送カウンタは 0 になっている (MB89352 のデータシートの
// Select コマンドの説明。富士通 1989 SCSI Product Guide)
void Spc::clearInterrupts(uint8_t bits) {
    ints_ &= (uint8_t)~bits;
    if (!(bits & INTS_TIMEOUT) || !selWait_) return;
    if (transferCount_ == 0) {
        selWait_ = false;
    } else {
        transferCount_ = 0;
        ints_ |= INTS_TIMEOUT; // 待ち直した時間が過ぎた
    }
}

// DREG に書く: データアウトのハード転送の間だけ、FIFO に空きがあれば入れる
void Spc::pushFifo(uint8_t value) {
    if (xfer_ && !fifoIn_ && fifoCount_ < FIFO_SIZE) fifo_[fifoCount_++] = value;
    run();
}

// 転送カウンタ (24 ビット) の 1 バイト。shift は TCH が 16、TCM が 8、TCL が 0
void Spc::setCounterByte(unsigned shift, uint8_t value) {
    transferCount_ = (transferCount_ & ~(0xffu << shift)) | (uint32_t)value << shift;
}

uint8_t Spc::psns() {
    uint8_t v = 0;
    if (connected_) {
        v |= PSNS_BSY | tphase_;
        if (req()) v |= PSNS_REQ;
        if (atnOut_) v |= PSNS_ATN;
    }
    if (ack_) v |= PSNS_ACK;
    if (selWait_) v |= PSNS_SEL;
    return v;
}

// SSTS。ビットの意味と、上位 4 ビットの組み合わせの表は Inside X68000 の PDF 485〜487 ページ (図 18):
//   1000 結合中で実行中の動作なし、1001 REQ は来ているが転送していない、1010 セレクションの実行中、1011 ハード転送の実行中
// (図 18 の 1010 の説明は「リセレクション」だが、1000 番台はイニシエータの状態なので、セレクションと読んだ)。
// データインのハード転送は、FIFO のデータがすべて引き取られるまで終わらない (PDF 483 ページの Service Required) ので、
// バスの上の転送が終わっても、FIFO にデータがある間は 1011。バスから切り離されたあとは 0000 とする (0011 は表にない)。
// 答えのなかったセレクション: Time Out を消したときに非結合状態になる (PDF 492 ページの Reset ATN) ので、それまでは
// 結合中 (INIT = 1) とする。応答がなければ Time Out の割り込みが出る (PDF 491 ページ)。
// ここからは推定 (Time Out のあとの SSTS の値は本に書かれていない): Time Out が出たら Select の実行は終わったとみて
// SPC Busy は 0、待ち時間が無限大で Time Out が出ていない間は実行中とみて 1 にする。INIT を 1 にするのも、上の説明からの推定
// RST は SCSI バスの上の RST の状態 (PDF 486、487 ページ)。ここのバスで RST を出すのは SPC だけなので、SCMD の RST で決まる。
// SCTL の bit7 が 1 の間は SCMD の RST の操作が無効 (PDF 480 ページ) なので 0
uint8_t Spc::ssts() {
    uint8_t v = 0;
    if (connected_ || selWait_) v |= SSTS_INIT;
    if (connected_ && (xfer_ || endInts_)) v |= SSTS_BUSY | SSTS_TRIP;
    else if (selWait_ && !(ints_ & INTS_TIMEOUT)) v |= SSTS_BUSY;
    else if (req()) v |= SSTS_TRIP;
    if ((scmd_ & SCMD_RST) && !(sctl_ & SCTL_RESET)) v |= SSTS_RST;
    if (transferCount_ == 0) v |= SSTS_TC0;
    if (fifoCount_ == 0) v |= SSTS_EMPTY;
    else if (fifoCount_ == FIFO_SIZE) v |= SSTS_FULL;
    return v;
}

void Spc::command(uint8_t v) {
    switch (v & CMD_MASK) {
    case CMD_BUS_RELEASE: selWait_ = false; break; // 待っている Select の取り消し (ターゲットのときの動きは作っていない)
    case CMD_SELECT: select(); break;
    case CMD_RESET_ATN: atnOut_ = false; break; // ATN を戻す
    case CMD_SET_ATN: atnOut_ = true; break;    // ATN を出す (セレクションの前に出すと、ATN つきのセレクションになる)
    case CMD_TRANSFER: startTransfer(); break;
    case CMD_TRANSFER_PAUSE: break; // ターゲットのときだけのコマンド
    case CMD_SET_ACK:
        // マニュアル転送: REQ に ACK で答える。バスのバイトはここで受け渡す (入力はターゲットが出しているバイトを
        // 覚え、出力は TEMP の値をターゲットが受け取る)。データアウトのバイトは、ここでイメージかバッファに入れる
        if (ack_ || xfer_) break;
        ackValid_ = req();
        if (ackValid_) {
            ackByte_ = tphase_ & PSNS_IO ? busIn() : temp_;
            if (tphase_ == PH_DATA_OUT) store(ackByte_);
        }
        ack_ = true;
        break;
    case CMD_RESET_ACK: releaseAck(); break;
    }
}

// Reset ACK/REQ: ACK を戻す。それが REQ に答えた ACK なら、ターゲットは次のバイトか次のフェーズへ進む。
// ACK を出していなければ何もしない
void Spc::releaseAck() {
    if (!ack_) return;
    const bool answered = ackValid_ && connected_;
    ack_ = ackValid_ = false;
    if (!answered) return;
    if (tphase_ & PSNS_IO) took();
    else if (tphase_ == PH_DATA_OUT) stored(ackByte_); // バイトは Set ACK のときに入れてある
    else gave(ackByte_);
}

// Select: TEMP に自分と相手の ID のビット、TCH / TCM に応答を待つ時間。PCTL の bit0 が 1 ならリセレクション。
// 相手がいれば Command Complete、いなければ Time Out (待つ時間が 0 なら無限大で、割り込みは出ない)。
// 答えがなければ SEL を出したままになる。アービトレーションは、ほかにイニシエータがいないのでいつも勝つ
void Spc::select() {
    if (connected_) return;
    selWait_ = false;
    endInts_ = 0; // 前の結合で FIFO を読み切っていなくても、その転送はもう続かない (割り込みも SSTS も次の結合に持ち込まない)
    int id = -1; // 選ぶ相手 (いなければ -1)
    if (!(pctl_ & PSNS_IO)) {
        const uint8_t others = temp_ & (uint8_t)~(1u << bdid_);
        for (int i = 7; i >= 0 && id < 0; i--)
            if (others & (1u << i)) id = i;
    }
    if (!present(id)) {
        atnOut_ = false;
        selWait_ = true;
        if (transferCount_ >> 8) { // 待つ間に転送カウンタは 0 まで減る
            transferCount_ = 0;
            ints_ |= INTS_TIMEOUT;
        }
        return;
    }
    connected_ = true;
    target_ = (uint8_t)id;
    lun_ = 0; // IDENTIFY が来るまでは 0
    identified_ = false;
    cdbLen_ = 0;
    msgExt_ = 0;
    ack_ = ackValid_ = false;
    src_ = SRC_NONE;
    // ATN を出して選ばれたターゲットは、コマンドの前にメッセージアウトフェーズにする (SCSI-2 の 6.2.1)
    tphase_ = atnOut_ ? PH_MSG_OUT : PH_COMMAND;
    ints_ |= INTS_COMPLETE;
}

// Transfer: PCTL のフェーズで、転送カウンタのバイト数をハード転送する。
// 転送カウンタが 0 で、ターミネーションモードが 1 のデータのフェーズなら、パディング転送
// (ターゲットがフェーズを変えるまで、受け取ったデータは捨て、送るデータは $00)
void Spc::startTransfer() {
    if (!connected_) return;
    xfer_ = true;
    pad_ = false;
    fifoCount_ = 0;
    endInts_ = 0;
    fifoIn_ = (pctl_ & PSNS_IO) != 0;
    if (transferCount_ == 0) {
        // 数が 0 で、データフェーズでパディングを指示されたときだけ転送を続ける。ほかはすぐ終わる
        const bool padding = (scmd_ & SCMD_TERM) && (pctl_ & 6) == 0;
        if (!padding) {
            endTransfer(INTS_COMPLETE);
            return;
        }
        pad_ = true;
    }
    run();
}

// バスの上の転送が終わった。受け取ったデータが FIFO に残っていれば、割り込みは FIFO を読み終えたときに出す:
// 「データ入力時には、内部バッファのデータがすべて引き取られるまで転送動作は終結しない」(Inside X68000 の
// Service Required の説明)。IPL ROM のドライバも、割り込みが出たあとは DREG を読まない (動かして見た結果)
void Spc::endTransfer(uint8_t ints) {
    xfer_ = pad_ = false;
    if (fifoIn_ && fifoCount_) {
        endInts_ |= ints;
        return;
    }
    ints_ |= ints;
    if (!fifoIn_) fifoCount_ = 0;
}

// ハード転送を、進められるところまで進める: FIFO とバスの間で、ターゲットが REQ を出しているバイトを受け渡す。
//   - 転送カウンタが 0 になったら Command Complete
//   - ターゲットが PCTL と違うフェーズにしたら Service Required
//   - メッセージアウトの最後のバイトの前に ATN を戻す。メッセージインの最後のバイトでは ACK を出したままにする
//     (Reset ACK/REQ コマンドで戻す)。どちらも Inside X68000 の SPC のコマンドの説明
void Spc::run() {
    checkMedia();
    while (xfer_ && connected_) {
        const uint8_t want = pctl_ & 7;
        if (tphase_ != want) {
            if (!ack_) endTransfer(INTS_SERVICE);
            return;
        }
        if (!pad_ && transferCount_ == 0) { // 転送の途中で転送カウンタに 0 を書いた: そこで終わる (ターゲットの REQ を待たない)
            endTransfer(INTS_COMPLETE);
            return;
        }
        if (!req()) {
            checkMedia();
            if (tphase_ == want && !req()) return;
            continue;
        }
        if (pad_) {
            if (want & PSNS_IO) took();
            else gave(0);
            continue;
        }
        if (want & PSNS_IO) {
            if (fifoCount_ == FIFO_SIZE) return;
            const uint8_t v = busIn();
            fifo_[fifoCount_++] = v;
            transferCount_--;
            if (want == PH_MSG_IN && transferCount_ == 0) {
                ack_ = ackValid_ = true;
                ackByte_ = v;
            }
            else took();
        } else {
            if (fifoCount_ == 0) return;
            const uint8_t v = popFifo();
            if (want == PH_MSG_OUT && transferCount_ == 1) atnOut_ = false;
            transferCount_--;
            gave(v);
        }
        if (transferCount_ == 0) {
            endTransfer(INTS_COMPLETE);
            return;
        }
    }
}

bool Spc::dataReady() {
    run();
    if (scmd_ & SCMD_PT) return false;
    if (fifoIn_) return fifoCount_ > 0;
    return xfer_ && fifoCount_ < FIFO_SIZE;
}

int Spc::readData(uint8_t* dst, int n, bool needRequest) {
    run();
    if (!fifoIn_ || (pctl_ & 7) != PH_DATA_IN) return 0;
    if (needRequest && (scmd_ & SCMD_PT)) return 0;
    int done = 0;
    // FIFO に取り込んである分
    while (done < n && fifoCount_) dst[done++] = popFifo();
    // その続きを、FIFO を通さずにターゲットから写す (1 バイトずつ FIFO を通したのと同じ順で、同じ数になる)
    while (done < n && xfer_ && !pad_ && connected_ && tphase_ == PH_DATA_IN && req()) {
        uint32_t k = src_ == SRC_DISK ? cursor_.avail(pos_) : len_ - pos_;
        if (k > len_ - pos_) k = len_ - pos_;
        if (k > (uint32_t)(n - done)) k = (uint32_t)(n - done);
        if (k > transferCount_) k = transferCount_;
        if (k == 0) break;
        memcpy(dst + done, sourceAt(pos_), k);
        done += (int)k;
        transferCount_ -= k;
        pos_ += k - 1;
        took(); // 最後の 1 バイトで、データの終わりならステータスフェーズへ
        if (transferCount_ == 0) endTransfer(INTS_COMPLETE);
    }
    run();
    return done;
}

// ================================================================ 装置をつなぐ

void Spc::attach(int id, HardDiskImage* image, bool cdrom, const CdToc* toc) {
    if (id < 0 || id > 7) return;
    if (connected_ && target_ == id) detach(); // コマンドの途中の装置を替えたら、コマンドは捨てる
    memset(sense_[id], 0, sizeof sense_[id]);
    disk_[id] = nullptr;
    if (cd_ && (cdrom || cd_->id() == id)) {
        if (connected_ && target_ == cd_->id()) detach();
        delete cd_;
        cd_ = nullptr;
    }
    HardDiskImage* loaded = image && image->loaded() ? image : nullptr;
    if (!cdrom) {
        disk_[id] = loaded;
        return;
    }
    cd_ = new CdDrive;
    if (!cd_) return;
    cd_->setId(id);
    cd_->setMedium(loaded, toc, false);
}

bool Spc::changeCd(HardDiskImage* image, const CdToc* toc) {
    if (!cd_) return false;
    if (connected_ && target_ == cd_->id()) detach();
    cd_->setMedium(image && image->loaded() ? image : nullptr, toc, true);
    return true;
}

// ================================================================ ターゲット

// ターゲットがバスを放す (バスフリー、リセット、つなぎ直し): 割り込みは出さない。
// バスフリーになったら、イニシエータが出していた ATN も戻す (次のセレクションは、Set ATN をし直さなければ ATN なし)
void Spc::dropBus() {
    connected_ = false;
    atnOut_ = false;
    xfer_ = pad_ = false;
    ack_ = ackValid_ = false;
    cursor_.stop();
    src_ = SRC_NONE;
    writing_ = false;
    pos_ = len_ = 0;
    if (cd_) cd_->modeSelectForget();
}

// ターゲットがバスを放す (コマンドの終わり)。PCTL の bit7 が 1 なら Disconnected の割り込み
void Spc::busFree() {
    dropBus();
    if (pctl_ & PCTL_BUSFREE_INT) ints_ |= INTS_DISCONNECTED;
}

// イメージが読めなかったら (x68k/disk_cache.h)、MEDIUM ERROR で終わる
void Spc::checkMedia() {
    if (!connected_ || src_ != SRC_DISK || (tphase_ != PH_DATA_IN && tphase_ != PH_DATA_OUT)) return;
    if (!cursor_.ready(pos_) && cursor_.failed()) check(KEY_MEDIUM_ERROR, writing_ ? ASC_WRITE_ERROR : ASC_READ_ERROR);
}

// コマンドの途中の装置を外した、媒体を替えた: コマンドを捨て、FIFO に残っているその装置のデータと、
// FIFO を読み終えたら出すはずだった割り込みも捨てる (外した装置のデータを DMA に渡さない)
void Spc::detach() {
    dropBus();
    fifoCount_ = 0;
    endInts_ = 0;
}

// ターゲットが REQ を出しているか。ACK が出ている間と、イメージの読み込みを待つ間は出さない
bool Spc::req() {
    if (!connected_ || ack_) return false;
    if (src_ == SRC_DISK && (tphase_ == PH_DATA_IN || tphase_ == PH_DATA_OUT)) return cursor_.ready(pos_);
    return true;
}

uint8_t* Spc::sourceAt(uint32_t pos) {
    switch (src_) {
    case SRC_CD: return cd_->buf() + pos;
    case SRC_DISK: return &cursor_.at(pos);
    default: return buf_ + pos;
    }
}

// 入力のフェーズで、ターゲットがバスに出しているバイト
uint8_t Spc::busIn() {
    switch (tphase_) {
    case PH_DATA_IN: return *sourceAt(pos_);
    case PH_STATUS: return status_;
    case PH_MSG_IN: return msgIn_;
    default: return 0;
    }
}

// 入力のフェーズのバイトを受け取った: 次のバイトか、次のフェーズへ。
// ステータスの次は COMMAND COMPLETE のメッセージ、そのあとバスフリー (SCSI-2 の 6.6.5)
void Spc::took() {
    switch (tphase_) {
    case PH_DATA_IN:
        if (++pos_ >= len_) good();
        break;
    case PH_STATUS:
        tphase_ = PH_MSG_IN;
        msgIn_ = 0x00;
        msgThenFree_ = true;
        break;
    case PH_MSG_IN:
        if (msgThenFree_) {
            busFree();
        } else {
            tphase_ = PH_COMMAND;
            cdbLen_ = 0;
        }
        break;
    default: break;
    }
}

// 出力のフェーズのバイトを受け取った
void Spc::gave(uint8_t v) {
    switch (tphase_) {
    case PH_MSG_OUT: message(v); break;
    case PH_COMMAND:
        if (cdbLen_ < sizeof cdb_) cdb_[cdbLen_++] = v;
        if (cdbLen_ >= cdbSize(cdb_[0])) execute();
        break;
    case PH_DATA_OUT: // マニュアル転送のデータアウト
        store(v);
        stored(v);
        break;
    default: break;
    }
}

// データアウトのバイトを、イメージかバッファに入れる (REQ を出しているとき = イメージが読み込まれているとき)
void Spc::store(uint8_t v) {
    if (src_ == SRC_DISK) {
        cursor_.at(pos_) = v;
        disk_[target_]->markDirty(cursor_.base() + pos_);
    } else if (pos_ < sizeof buf_) {
        buf_[pos_] = v; // MODE SELECT のパラメータ (256 バイトを超えた分は捨てる。CD-ROM 装置は stored() で全部を読む)
    }
}

// データアウトのバイトを入れ終えた: 次のバイトか、ステータスへ
void Spc::stored(uint8_t v) {
    const bool cdParameter = src_ == SRC_BUF && isCdrom(target_); // CD-ROM 装置のデータアウトは MODE SELECT だけ
    if (cdParameter) cd_->modeSelectByte(v);
    if (++pos_ < len_) return;
    if (cdParameter) cdModeSelect();
    else good();
}

// CD-ROM 装置の MODE SELECT(6) / (10) のパラメータを受け取り終えた (SCSI-2 の 8.2.8、8.2.9)。ページ 0Eh (オーディオの制御) だけを
// 反映し、ヘッダ、ブロックディスクリプタ、ほかのページの値は見ずに捨てる。断るときは何も変わらない:
//   ヘッダ、ブロックディスクリプタ、ページの途中で終わっている: PARAMETER LIST LENGTH ERROR
//   ページ 0Eh の長さが MODE SENSE で返す長さと違う: INVALID FIELD IN PARAMETER LIST
// PF (ページ形式) が 0 のときの中身を、規格は装置ごとの形としている。Sony CDU-541 と Texel DM-xx28 は PF を見ないので、
// ページの並びとして読めれば PF = 1 と同じに反映する。読めなければ、エラーにせず何もしない。
// 次の送り方は、規格 (8.2.8) ではエラーだが、受け取って捨てていたときは GOOD だったので、互換性のために受け入れる:
//   SP = 1 (保存はしない)、予約のビットと PS が 1、変えられない項目 (Immed など) や扱えないブロックディスクリプタ (値は変わらない)、
//   ページの並びのあとに余った 1 バイトの 0
void Spc::cdModeSelect() {
    const uint8_t asc = cd_->modeSelectEnd();
    if (asc && (cdb_[1] & 0x10)) check(KEY_ILLEGAL, asc);
    else good();
}

// メッセージアウト (SCSI-2 の 6.1.9.2、6.6)。ATN が出ている間はメッセージを受け取り続け、戻ったらコマンドフェーズへ。
//   IDENTIFY ($80-$FF): 論理ユニット番号を覚える (ディスコネクトの許可は使わない)
//   ABORT ($06)、BUS DEVICE RESET ($0C): バスフリーにする。BUS DEVICE RESET では装置もリセットする
//   拡張メッセージ ($01、長さ、中身。同期転送の相談など): 受け取ってから MESSAGE REJECT ($07) を返す
//   ほか (NO OPERATION など) は何もしない
void Spc::message(uint8_t v) {
    if (msgExt_ == 1) {
        msgExt_ = (uint16_t)((v ? v : 256) + 1); // 長さ 0 は 256 バイト (SCSI-2 の 6.5 の表 11)
        return;
    }
    if (msgExt_ > 1) {
        if (--msgExt_ > 1) return;
        msgExt_ = 0;
        tphase_ = PH_MSG_IN;
        msgIn_ = 0x07;
        msgThenFree_ = false;
        return;
    }
    if (v & 0x80) {
        lun_ = v & 7;
        identified_ = true;
    } else if (v == 0x01) {
        msgExt_ = 1;
        return;
    } else if (v == 0x06 || v == 0x0c) {
        if (v == 0x0c) {
            memset(sense_[target_], 0, sizeof sense_[target_]);
            if (isCdrom(target_)) cd_->deviceReset();
        }
        busFree();
        return;
    }
    if (!atnOut_) {
        tphase_ = PH_COMMAND;
        cdbLen_ = 0;
    }
}

void Spc::toStatus(uint8_t status) {
    cursor_.stop();
    src_ = SRC_NONE;
    writing_ = false;
    status_ = status;
    tphase_ = PH_STATUS;
    if (traceHook_) traceHook_(traceUser_, target_, cdb_, status);
}

// CHECK CONDITION で終わり、センスデータを残す (REQUEST SENSE で引き取る)。code は $70 (今のエラー) か $71 (遅れて知らせるエラー)
void Spc::check(uint8_t key, uint8_t asc, uint8_t ascq, uint8_t code) {
    uint8_t* s = sense_[target_];
    s[0] = code;
    s[1] = key;
    s[2] = asc;
    s[3] = ascq;
    toStatus(ST_CHECK);
}

void Spc::dataIn(Source src, uint32_t len) {
    if (!len) { // 転送するバイトがなければ、すぐにステータスへ
        good();
        return;
    }
    src_ = src;
    pos_ = 0;
    len_ = len;
    tphase_ = PH_DATA_IN;
}

void Spc::dataOut(Source src, uint32_t len) {
    if (!len) {
        good();
        return;
    }
    src_ = src;
    writing_ = src == SRC_DISK;
    pos_ = 0;
    len_ = len;
    tphase_ = PH_DATA_OUT;
}

// コマンドがそろった。REQUEST SENSE と INQUIRY は、どの状態でも実行する (SCSI-2 の 7.9、8.2.5、8.2.14)。
// ほかのコマンドは、前のセンスデータを消してから実行する。論理ユニットは 0 だけ: ほかの番号では、INQUIRY は装置の種類 $7F、
// REQUEST SENSE は LOGICAL UNIT NOT SUPPORTED、ほかのコマンドは CHECK CONDITION (SCSI-2 の 7.5.3)。
// IDENTIFY を受け取っていれば、コマンドの中の論理ユニット番号は見ない (7.2.2)
void Spc::execute() {
    const uint8_t op = cdb_[0];
    if (op == OP_REQUEST_SENSE) {
        requestSense();
        return;
    }
    // ない論理ユニットへのコマンドは、論理ユニット 0 のセンスデータを変えない (REQUEST SENSE は LOGICAL UNIT NOT SUPPORTED を作って返す)
    if (lunZero()) memset(sense_[target_], 0, sizeof sense_[target_]);
    if (op == OP_INQUIRY) {
        inquiry();
        return;
    }
    if (!lunZero()) {
        toStatus(ST_CHECK);
        return;
    }
    if (isCdrom(target_)) executeCd();
    else executeDisk();
}

// REQUEST SENSE: 拡張センスデータ (Inside X68000 の図 35、SCSI-2 の表 65)。18 バイトのうち割り当て長まで。
// 割り当て長 0 は 4 バイト (SCSI-1 の決まり。SCSI-2 の 8.2.1 の注 62 も、SCSI-1 / CCS として動く装置は 4 バイトを返すとしている)
void Spc::requestSense() {
    uint8_t* s = sense_[target_];
    uint8_t code = s[0], key = s[1], asc = s[2], ascq = s[3];
    const bool cd = isCdrom(target_);
    if (!lunZero()) {
        code = 0x70;
        key = KEY_ILLEGAL;
        asc = ASC_NO_LUN;
        ascq = 0;
    } else if (!code && cd) {
        if (const uint8_t attention = cd_->takeAttention()) {
            // 媒体の入れ替えか BUS DEVICE RESET のあとの最初のコマンドが REQUEST SENSE なら、ここで UNIT ATTENTION を知らせる
            key = KEY_ATTENTION;
            asc = attention;
        } else if (cd_->audioStatus() == CdDrive::AUDIO_PLAY || cd_->audioStatus() == CdDrive::AUDIO_PAUSED) {
            // 再生の状態: NO SENSE で、クオリファイアがオーディオステータス (SCSI-2 の表 71 の 00h 11h、00h 12h)
            ascq = cd_->audioStatus();
        }
    }
    senseData(buf_, code, key, asc, ascq);
    if (lunZero()) memset(s, 0, sizeof sense_[target_]);
    const uint32_t alloc = cdb_[4] ? cdb_[4] : 4;
    dataIn(SRC_BUF, alloc < 18 ? alloc : 18);
}

// INQUIRY (x68k/scsi_disk.h の inquiryData())
void Spc::inquiry() {
    inquiryData(buf_, isCdrom(target_), lunZero());
    dataIn(SRC_BUF, cdb_[4] < INQUIRY_BYTES ? cdb_[4] : INQUIRY_BYTES);
}

// CD-ROM 装置の MODE SENSE(6) / (10) (x68k/scsi_disk.h の modeSenseData())。ページ 01h (読み出しのエラー回復)、
// 0Dh (CD-ROM のパラメータ)、0Eh (オーディオの制御) を持つ (SCSI-2 の 14.3.3)。
// ページ 0Eh は PC = 0 で今の値、PC = 1 で変えられるビット、PC = 2 で既定の値を返す
void Spc::cdModeSense() {
    static const uint8_t kCdPages[][MODE_PAGE_BYTES] = {
        {0x01, 0x06, 0, 0, 0, 0, 0, 0},
        {0x0d, 0x06, 0, 0x0d, 0, 60, 0, 75}, // 1 分 = 60 秒、1 秒 = 75 フレーム
        {0x0e, 0x0e, 0x04, 0, 0, 0, 0, 0, 0x01, 0xff, 0x02, 0xff, 0, 0, 0, 0}, // 既定の値 (PC = 2)
    };
    uint8_t pages[3][MODE_PAGE_BYTES];
    memcpy(pages, kCdPages, sizeof pages);
    const uint8_t pc = cdb_[2] >> 6;
    if (pc == 0) {
        cd_->audioPage(pages[2]);
    } else if (pc == 1) {
        for (int i = 0; i < 2; i++) // ページ 01h と 0Dh に、変えられるビットはない
            for (uint32_t k = 2; k < 8; k++) pages[i][k] = 0;
        CdDrive::audioPageChangeable(pages[2]);
    }
    const BlockDescriptor desc = {0x01, cd_->blocks(), 2048};
    uint32_t len = 0;
    uint8_t asc = 0;
    if (!modeSenseData(buf_, cdb_, pages, 3, desc, false, len, asc, pc == 1)) check(KEY_ILLEGAL, asc);
    else dataIn(SRC_BUF, len);
}

// ハードディスクのコマンド (x68k/scsi_disk.h の diskCommand())。結果どおりにフェーズを進める
void Spc::executeDisk() {
    HardDiskImage* img = disk_[target_];
    const DiskResult r = diskCommand(cdb_, *img, buf_);
    switch (r.kind) {
    case DiskResult::GOOD: good(); break;
    case DiskResult::CHECK: check(r.key, r.asc); break;
    case DiskResult::BUF_IN: dataIn(SRC_BUF, r.len); break;
    case DiskResult::BUF_OUT: dataOut(SRC_BUF, r.len); break;
    case DiskResult::DISK_IN:
    case DiskResult::DISK_OUT:
        cursor_.start(img, r.offset, r.len);
        if (r.kind == DiskResult::DISK_OUT) dataOut(SRC_DISK, r.len);
        else dataIn(SRC_DISK, r.len);
        break;
    }
}

// ---------------------------------------------------------------- CD-ROM 装置 (SCSI-2 の 14 章)

// READ: データトラックの中の、イメージに入っている範囲だけ読める。1 ブロックは 2048 バイト。
// 2352 バイト / セクタなどのイメージでは、セクタの中のユーザデータだけを渡す (x68k/cd_drive.h の CdTrack)。
// オーディオのトラックにかかれば BLANK CHECK / ILLEGAL MODE FOR THIS TRACK (SCSI-2 の表 71 の 64h)
void Spc::cdRead(uint32_t lba, uint32_t count) {
    const CdToc& toc = cd_->toc();
    if (lba >= toc.leadOut || count > toc.leadOut - lba) {
        check(KEY_ILLEGAL, ASC_LBA_RANGE);
        return;
    }
    const int t = toc.find(lba);
    if (t < 0 || toc.tracks[t].audio() || lba + count > toc.end(t)) {
        check(KEY_BLANK, ASC_ILLEGAL_MODE_FOR_TRACK);
        return;
    }
    const CdTrack& tr = toc.tracks[t];
    if (lba < tr.fileLba || lba + count > tr.fileEnd) {
        check(KEY_ILLEGAL, ASC_LBA_RANGE);
        return;
    }
    cd_->stop(); // 読むと再生は止まる
    cd_->setPosition(lba + count);
    if (count == 0) {
        good();
        return;
    }
    const uint64_t base = tr.offset + (uint64_t)(lba - tr.fileLba) * tr.sector + tr.dataOffset;
    if (tr.sector == 2048) cursor_.start(cd_->image(), base, count * 2048);
    else cursor_.start(cd_->image(), base, count * 2048, tr.sector, 2048);
    dataIn(SRC_DISK, count * 2048);
}

// READ TOC (SCSI-2 の 14.2.11、表 260、261): ヘッダ (長さ、最初と最後のトラック) と、開始トラックからのトラックごとの
// 8 バイト (ADR とコントロール、トラック番号、番地)、最後にリードアウト (トラック番号 AAh)
void Spc::cdReadToc() {
    const CdToc& toc = cd_->toc();
    const bool msf = (cdb_[1] & 0x02) != 0;
    const uint8_t start = cdb_[6];
    const uint32_t alloc = be16(cdb_ + 7);
    const uint8_t first = toc.count ? toc.tracks[0].number : 0, last = toc.count ? toc.tracks[toc.count - 1].number : 0;
    if (start > last && start != 0xaa) {
        check(KEY_ILLEGAL, ASC_BAD_CDB_FIELD);
        return;
    }
    uint8_t* b = cd_->buf();
    uint32_t n = 4;
    b[2] = first;
    b[3] = last;
    for (int i = 0; i <= toc.count; i++) {
        const bool leadOut = i == toc.count;
        const CdTrack& tr = toc.tracks[leadOut && toc.count ? toc.count - 1 : leadOut ? 0 : i]; // トラックがなくても配列の中
        if (!leadOut && tr.number < start) continue;
        uint8_t* e = b + n;
        e[0] = 0;
        e[1] = (uint8_t)(0x10 | (tr.control & 0x0f));
        e[2] = leadOut ? 0xaa : tr.number;
        e[3] = 0;
        putAddress(e + 4, leadOut ? toc.leadOut : tr.start, msf);
        n += 8;
    }
    put16(b, n - 2);
    dataIn(SRC_CD, alloc < n ? alloc : n);
}

// READ SUB-CHANNEL (SCSI-2 の 14.2.10、表 251 から 259): ヘッダ (オーディオステータス、長さ) と、SubQ = 1 なら形式ごとのデータ。
//   形式 00h: 今の位置と、媒体のカタログ番号、ISRC (どちらも持っていない)。48 バイト
//   形式 01h: 今の位置 (ADR とコントロール、トラック、インデックス、絶対位置、トラックの中の位置)。16 バイト
//   形式 02h: 媒体のカタログ番号、形式 03h: ISRC。24 バイト
void Spc::cdSubChannel() {
    const bool msf = (cdb_[1] & 0x02) != 0, subq = (cdb_[2] & 0x40) != 0;
    const uint8_t format = cdb_[3];
    const uint32_t alloc = be16(cdb_ + 7);
    uint32_t n = 4;
    if (subq) {
        if (format > 3) {
            check(KEY_ILLEGAL, ASC_BAD_CDB_FIELD);
            return;
        }
        n = format == 0 ? 48 : format == 1 ? 16 : 24;
    }
    memset(buf_, 0, 48);
    buf_[1] = cd_->audioStatus();
    put16(buf_ + 2, n - 4);
    if (subq) {
        const CdToc& toc = cd_->toc();
        buf_[4] = format;
        if (format <= 1) {
            // リードアウトまで進んだあとは、最後のブロックを今の位置として返す
            uint32_t pos = cd_->position();
            if (pos >= toc.leadOut && toc.leadOut) pos = toc.leadOut - 1;
            const int t = toc.find(pos);
            if (t >= 0) {
                const CdTrack& tr = toc.tracks[t];
                buf_[5] = (uint8_t)(0x10 | (tr.control & 0x0f));
                buf_[6] = tr.number;
                buf_[7] = pos < tr.start ? 0 : 1; // INDEX 01 の前 (プリギャップ) はインデックス 0
                putAddress(buf_ + 8, pos, msf);
                // トラックの中の位置は INDEX 01 から。プリギャップでは、LBA は負、MSF は INDEX 01 までの残り
                const uint32_t rel = pos - tr.start;
                if (msf) putMsf(buf_ + 12, pos < tr.start ? tr.start - pos : rel);
                else put32(buf_ + 12, rel);
            }
        } else if (format == 3) {
            buf_[6] = cdb_[6];
            for (int i = 0; i < toc.count; i++)
                if (toc.tracks[i].number == cdb_[6]) buf_[5] = (uint8_t)(0x10 | (toc.tracks[i].control & 0x0f));
        }
    }
    cd_->audioStatusRead(); // 「終わった」「エラーで止まった」は 1 回だけ返す
    dataIn(SRC_BUF, alloc < n ? alloc : n);
}

// [lba, end) を再生する。始まりがリードアウトより後ろなら LBA OUT OF RANGE、オーディオのトラックでなければ
// ILLEGAL MODE FOR THIS TRACK。終わりがリードアウトより後ろなら、リードアウトまで。
// エラーにしたときは、今の再生を止めない
void Spc::cdPlay(uint32_t lba, uint32_t end) {
    const CdToc& toc = cd_->toc();
    if (lba >= toc.leadOut) {
        check(KEY_ILLEGAL, ASC_LBA_RANGE);
        return;
    }
    if (!cd_->play(lba, end < toc.leadOut ? end : toc.leadOut)) {
        check(KEY_BLANK, ASC_ILLEGAL_MODE_FOR_TRACK);
        return;
    }
    good();
}

void Spc::executeCd() {
    const uint8_t op = cdb_[0];
    // 媒体を入れ替えたあとの最初のコマンドは UNIT ATTENTION (SCSI-2 の 7.9)。再生がエラーで止まっていたら、
    // 次のコマンドに遅れて知らせる (エラーコード 71h。SCSI-2 の 14.1.3)
    if (const uint8_t attention = cd_->takeAttention()) {
        check(KEY_ATTENTION, attention);
        return;
    }
    uint8_t key = 0, asc = 0;
    if (cd_->takeDeferred(key, asc)) {
        check(key, asc, 0, 0x71);
        return;
    }
    // 媒体がなくても答えるコマンド
    switch (op) {
    case OP_MODE_SENSE6:
    case OP_MODE_SENSE10: cdModeSense(); return;
    case OP_MODE_SELECT6: // 受け取り終えたら cdModeSelect()
        if (cdb_[4]) cd_->modeSelectBegin(false);
        dataOut(SRC_BUF, cdb_[4]);
        return;
    case OP_MODE_SELECT10:
        if (be16(cdb_ + 7)) cd_->modeSelectBegin(true);
        dataOut(SRC_BUF, be16(cdb_ + 7));
        return;
    case OP_SEND_DIAGNOSTIC: good(); return;                           // SEND DIAGNOSTIC
    case OP_PREVENT_ALLOW: // Prevent (bit0) で取り出しを禁止する
        cd_->setPrevent((cdb_[4] & 1) != 0);
        good();
        return;
    case OP_START_STOP_UNIT: {
        // START STOP UNIT: LoEj (bit1) があればトレイを動かす。なければ、Start の値によらず再生を止める (一時停止中も)。
        // Start = 1 は「使える状態にする」で、SCSI-2 は再生がどうなるかを書いていない。東芝の CD-ROM 装置 (SCSI-2 の仕様書
        // Ver. 5.0 の 5-3.12) は、回転させてからトラックの上で待つ状態になる。Sony CDU-541 (5.2.33) は最後の番地へシークし、
        // 再生を止めないコマンドの一覧 (4-12 ページ) にもない。CDDRV.SYS と SUSIE.x は、演奏の停止をこの Start = 1 で送る。
        // トレイが閉じているときの LoEj = 1、Start = 1 は何もしない (再生も続く)
        const bool loej = (cdb_[4] & 2) != 0, start = (cdb_[4] & 1) != 0;
        if (loej && !start && cd_->prevented()) {
            check(KEY_ILLEGAL, ASC_REMOVAL_PREVENTED, 0x02);
            return;
        }
        if (loej) cd_->setTray(!start);
        else cd_->stop();
        good();
        return;
    }
    case OP_TEST_UNIT_READY:
    case OP_REZERO_UNIT:
    case OP_READ6:
    case OP_SEEK6:
    case OP_READ_CAPACITY:
    case OP_READ10:
    case OP_SEEK10:
    case OP_VERIFY:
    case OP_READ_SUB_CHANNEL:
    case OP_READ_TOC:
    case OP_PLAY_AUDIO10:
    case OP_PLAY_AUDIO_MSF:
    case OP_PLAY_TRACK_INDEX:
    case OP_PAUSE_RESUME:
    case OP_PLAY_AUDIO12: break;
    default: check(KEY_ILLEGAL, ASC_INVALID_COMMAND); return;
    }
    if (!cd_->ready()) {
        check(KEY_NOT_READY, ASC_NO_MEDIUM);
        return;
    }
    const CdToc& toc = cd_->toc();
    switch (op) {
    case OP_TEST_UNIT_READY: good(); break; // TEST UNIT READY
    case OP_REZERO_UNIT:                // REZERO UNIT
        cd_->stop();
        cd_->setPosition(0);
        good();
        break;
    case OP_READ6: cdRead(be24(cdb_ + 1) & 0x1fffff, cdb_[4] ? cdb_[4] : 256); break; // READ(6)
    case OP_READ10: cdRead(be32(cdb_ + 2), be16(cdb_ + 7)); break;                     // READ(10)
    case OP_SEEK6: // SEEK(6)
    case OP_SEEK10: { // SEEK(10): 再生は止まる
        const uint32_t lba = op == OP_SEEK6 ? be24(cdb_ + 1) & 0x1fffff : be32(cdb_ + 2);
        if (lba >= toc.leadOut) {
            check(KEY_ILLEGAL, ASC_LBA_RANGE);
            break;
        }
        cd_->stop();
        cd_->setPosition(lba);
        good();
        break;
    }
    case OP_VERIFY: { // VERIFY: 再生は止まる。長さ 0 はエラーではない (SCSI-2 の 9.2.19)
        const uint32_t lba = be32(cdb_ + 2), count = be16(cdb_ + 7);
        if (lba > toc.leadOut || count > toc.leadOut - lba) {
            check(KEY_ILLEGAL, ASC_LBA_RANGE);
            break;
        }
        cd_->stop();
        good();
        break;
    }
    case OP_READ_CAPACITY: // READ CAPACITY: 最後の論理ブロックと 2048
        put32(buf_, toc.leadOut - 1);
        put32(buf_ + 4, 2048);
        dataIn(SRC_BUF, 8);
        break;
    case OP_READ_SUB_CHANNEL: cdSubChannel(); break;
    case OP_READ_TOC: cdReadToc(); break;
    case OP_PLAY_AUDIO10:   // PLAY AUDIO(10): 始まりの論理ブロックと長さ (16 ビット)
    case OP_PLAY_AUDIO12: { // PLAY AUDIO(12): 長さが 32 ビット
        // 始まりが FFFFFFFFh なら今の位置から。長さ 0 は何もしない (エラーではない)。SCSI-2 の 14.2.2
        uint32_t lba = be32(cdb_ + 2);
        const uint32_t len = op == OP_PLAY_AUDIO10 ? be16(cdb_ + 7) : be32(cdb_ + 6);
        if (len == 0) {
            good();
            break;
        }
        if (lba == 0xffffffffu) lba = cd_->position();
        cdPlay(lba, len > 0xffffffffu - lba ? 0xffffffffu : lba + len);
        break;
    }
    case OP_PLAY_AUDIO_MSF: { // PLAY AUDIO MSF: 始まりと終わりを分・秒・フレームで。始まりが FF:FF:FF なら今の位置から
        const bool current = cdb_[3] == 0xff && cdb_[4] == 0xff && cdb_[5] == 0xff;
        const uint32_t s = (uint32_t)cdb_[3] * 60 * 75 + (uint32_t)cdb_[4] * 75 + cdb_[5];
        const uint32_t e = (uint32_t)cdb_[6] * 60 * 75 + (uint32_t)cdb_[7] * 75 + cdb_[8];
        if ((!current && s < 150) || e < 150) {
            check(KEY_ILLEGAL, ASC_LBA_RANGE);
            break;
        }
        const uint32_t lba = current ? cd_->position() : s - 150, end = e - 150;
        if (lba == end) { // 始まりと終わりが同じなら何もしない
            good();
            break;
        }
        if (lba > end) {
            check(KEY_ILLEGAL, ASC_BAD_CDB_FIELD);
            break;
        }
        cdPlay(lba, end);
        break;
    }
    case OP_PLAY_TRACK_INDEX: {
        // PLAY AUDIO TRACK INDEX (SCSI-2 の 14.2.5): 始まりのトラックとインデックスから、終わりのトラックの
        // 終わりのインデックスの最後のブロックまで。トラックとインデックスの正しい値は 1 から 99。
        // イメージから分かるインデックスは 0 (プリギャップ。14.1.1) と 1 だけなので、
        //   始まりのインデックス 0: プリギャップの始まりから (規格は 0 のときを決めていない)
        //   始まりのインデックス 1: プリギャップのあとの最初のブロックから
        //   始まりのインデックス 2 以上: トラックにないインデックス。SOTC = 0 なので、次のトラックの始まりから
        //     (エラーではない。SOTC = 1 なら、再生せずにエラーにする)。終わりが同じトラックか、次のトラックがなければ、鳴らすところがないので、
        //     何もせずに正常に終わる (PLAY AUDIO MSF の、始まりと終わりが同じときと同じ)
        //   終わりのインデックス: 0 でも 1 以上でも、終わりのトラックの終わりまで (0 は正しい値ではないが、
        //     0 のまま送るドライバでも鳴るように、受け付ける)
        // 終わりのトラックが最後より後ろなら、最後のトラックまで
        int first = -1, last = -1;
        for (int i = 0; i < toc.count; i++) {
            if (toc.tracks[i].number == cdb_[4]) first = i;
            if (toc.tracks[i].number <= cdb_[7]) last = i;
        }
        if (first < 0 || last < first) {
            check(KEY_ILLEGAL, ASC_BAD_CDB_FIELD);
            break;
        }
        if (cdb_[5] > 1 && cd_->stopOnTrackCrossing()) {
            check(KEY_ILLEGAL, ASC_BAD_CDB_FIELD);
            break;
        }
        const CdTrack& t = toc.tracks[first];
        const uint32_t lba = cdb_[5] == 0 ? t.begin : cdb_[5] == 1 ? t.start : toc.end(first);
        const uint32_t end = toc.end(last);
        if (lba >= end) { // ないインデックスから、同じトラックの終わりまで
            good();
            break;
        }
        cdPlay(lba, end);
        break;
    }
    case OP_PAUSE_RESUME: // PAUSE RESUME: 再生中でも一時停止中でもなければ COMMAND SEQUENCE ERROR
        if (cd_->pause((cdb_[8] & 1) != 0)) good();
        else check(KEY_ILLEGAL, ASC_SEQUENCE);
        break;
    default: check(KEY_ILLEGAL, ASC_INVALID_COMMAND); break;
    }
}

} // namespace x68k
