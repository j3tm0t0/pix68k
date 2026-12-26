#include "x68k/cd_drive.h"

#include <string.h>

namespace x68k {

void CdDrive::setMedium(HardDiskImage* image, const CdToc* toc, bool changed) {
    stop();
    pos_ = 0;
    image_ = image;
    trayOpen_ = false;
    attention_ = image != nullptr && changed;
    toc_.count = 0;
    toc_.leadOut = 0;
    if (!image) return;
    if (!toc) {
        // イメージの全体がデータトラック 1 つ (ISO)
        CdTrack& t = toc_.tracks[0];
        t = CdTrack();
        t.sector = (uint16_t)image->blockSize();
        t.fileEnd = image->blocks();
        toc_.count = 1;
        toc_.leadOut = image->blocks();
        return;
    }
    toc_ = *toc;
    if (toc_.count > CdToc::MAX_TRACKS) toc_.count = CdToc::MAX_TRACKS;
    // イメージの外を指すトラックは、入っている分だけにする (その後ろは無音、データなら読めない)
    const uint64_t bytes = image->bytes();
    for (int i = 0; i < toc_.count; i++) {
        CdTrack& t = toc_.tracks[i];
        if (t.sector == 0) t.sector = 2048;
        const uint64_t have = t.offset < bytes ? (bytes - t.offset) / t.sector : 0;
        if (t.fileEnd < t.fileLba) t.fileEnd = t.fileLba;
        if (t.fileEnd - t.fileLba > have) t.fileEnd = t.fileLba + (uint32_t)have;
    }
}

void CdDrive::setTray(bool open) {
    if (open == trayOpen_) return;
    stop();
    trayOpen_ = open;
    if (!open && image_) attention_ = true;
}

void CdDrive::reset() {
    stop();
    prevent_ = false;
    trayOpen_ = false;
    attention_ = resetAttention_ = false; // 入れ替えたあとにリセットしたら、起動の最初のコマンドに UNIT ATTENTION を返さない
    modeSelectForget();
    resetAudioPage(); // MODE SELECT で変えた値も既定に戻る (SCSI-2 の 8.2.10)
}

void CdDrive::modeSelectForget() {
    modePart_ = MODE_NONE;
    modeCode_ = 0;
    modeLeft_ = 0;
    modeFound_ = false;
    memset(modePage_, 0, sizeof modePage_);
}

void CdDrive::modeSelectBegin(bool ten) {
    modeSelectForget();
    modePart_ = MODE_HEADER;
    modeLeft_ = ten ? 6 : 3;
    modeCode_ = ten; // ブロックディスクリプタの終わりまで、(10) かどうかを覚える
}

bool CdDrive::modeValid(uint8_t part, uint8_t code, uint16_t left, bool found, const uint8_t* page) {
    const bool pageOk = isAudioPage(page[0]) && page[1] == AUDIO_PAGE_BYTES - 2;
    if (found && !pageOk) return false;
    switch (part) {
    case MODE_HEADER: return !found && code <= 1 && left >= 1 && left <= (code ? 6 : 3);
    case MODE_BLOCKS_HI: return !found && code == 1 && left == 0;
    case MODE_BLOCKS_LO: return !found && code <= 1 && (left & (code ? 0xff : 0xffff)) == 0;
    case MODE_BLOCKS: return !found && code <= 1 && left >= 1 && (code || left <= 255);
    case MODE_CODE:
    case MODE_LENGTH: return left == 0;
    case MODE_BODY:
        if (isAudioPage(code)) return !found && pageOk && page[0] == code && left >= 1 && left <= AUDIO_PAGE_BYTES - 2;
        return left >= 1 && left <= 255;
    default: return !found && left == 0; // MODE_NONE、MODE_BAD
    }
}

void CdDrive::modeSelectByte(uint8_t v) {
    switch (modePart_) {
    case MODE_HEADER:
        if (--modeLeft_ == 0) modePart_ = modeCode_ ? MODE_BLOCKS_HI : MODE_BLOCKS_LO;
        break;
    case MODE_BLOCKS_HI:
        modeLeft_ = (uint16_t)(v << 8);
        modePart_ = MODE_BLOCKS_LO;
        break;
    case MODE_BLOCKS_LO:
        modeLeft_ = (uint16_t)(modeLeft_ | v);
        modePart_ = modeLeft_ ? MODE_BLOCKS : MODE_CODE;
        break;
    case MODE_CODE:
        modeCode_ = v;
        modePart_ = MODE_LENGTH;
        break;
    case MODE_LENGTH:
        if (modeAudio()) {
            modeFound_ = false; // 前の 0Eh があれば上書きする (このページが途中で終われば、全体を断る)
            if (v != AUDIO_PAGE_BYTES - 2) {
                modePart_ = MODE_BAD;
                break;
            }
            modePage_[0] = modeCode_;
            modePage_[1] = v;
        }
        modeLeft_ = v;
        modePart_ = v ? MODE_BODY : MODE_CODE;
        break;
    case MODE_BODY:
        if (modeAudio()) {
            if (modeLeft_ < AUDIO_PAGE_BYTES) modePage_[AUDIO_PAGE_BYTES - modeLeft_] = v;
            modeFound_ = modeLeft_ == 1;
        }
        if (--modeLeft_ == 0) modePart_ = MODE_CODE;
        break;
    case MODE_BLOCKS:
        if (--modeLeft_ == 0) modePart_ = MODE_CODE;
        break;
    default: break;
    }
}

uint8_t CdDrive::modeSelectEnd() {
    uint8_t asc = 0;
    if (modePart_ == MODE_BAD) asc = scsi::ASC_BAD_PARAMETER;
    // ページの境目で終わっていること。境目のあとの 0 は、長さ 0 のページ (2 バイト) として読み進めているので、
    // 0 が奇数個余ったときだけ、最後の 1 個がページコードの位置に残る。これも余りとみなして受け入れる (規格では途中で終わったページ)
    else if (modePart_ != MODE_NONE && modePart_ != MODE_CODE && !(modePart_ == MODE_LENGTH && modeCode_ == 0)) asc = scsi::ASC_PARAMETER_LENGTH;
    if (!asc && modeFound_) setAudioPage(modePage_);
    modeSelectForget();
    return asc;
}

// 出力 0 はチャネル 0、出力 1 はチャネル 1、音量は最大 (規格は 25% 以下を勧めているが、MODE SELECT を出さないソフトの音の大きさを変えない)
void CdDrive::resetAudioPage() {
    sotc_ = false;
    for (int i = 0; i < 4; i++) {
        portSel_[i] = i < 2 ? (uint8_t)(1 << i) : 0;
        portVol_[i] = i < 2 ? 255 : 0;
    }
}

void CdDrive::setAudioPage(const uint8_t* page) {
    sotc_ = (page[2] & 0x02) != 0;
    for (int i = 0; i < 4; i++) {
        portSel_[i] = page[8 + 2 * i] & 0x0f;
        portVol_[i] = page[9 + 2 * i];
    }
    // 再生中と一時停止中なら、止まる位置もここで決め直す。終わりまで来ていれば (次の produce() で終わる)、そのまま
    if ((audio_ == AUDIO_PLAY || audio_ == AUDIO_PAUSED) && pos_ < end_) updateEnd();
}

void CdDrive::audioPage(uint8_t* out) const {
    for (uint32_t i = 0; i < AUDIO_PAGE_BYTES; i++) out[i] = 0;
    out[0] = 0x0e;
    out[1] = AUDIO_PAGE_BYTES - 2;
    out[2] = sotc_ ? 0x06 : 0x04; // Immed はいつも 1
    for (int i = 0; i < 4; i++) {
        out[8 + 2 * i] = portSel_[i];
        out[9 + 2 * i] = portVol_[i];
    }
}

void CdDrive::audioPageChangeable(uint8_t* out) {
    for (uint32_t i = 0; i < AUDIO_PAGE_BYTES; i++) out[i] = 0;
    out[0] = 0x0e;
    out[1] = AUDIO_PAGE_BYTES - 2;
    out[2] = 0x02; // SOTC。Immed は変えられない
    for (int i = 0; i < 4; i++) {
        out[8 + 2 * i] = 0x0f;
        out[9 + 2 * i] = 0xff;
    }
}

void CdDrive::updateEnd() {
    end_ = playEnd_;
    const int t = sotc_ ? toc_.find(pos_) : -1;
    if (t >= 0 && end_ > toc_.end(t)) end_ = toc_.end(t);
}

bool CdDrive::play(uint32_t lba, uint32_t end) {
    const int t = toc_.find(lba);
    if (!ready() || t < 0 || !toc_.tracks[t].audio()) return false;
    stop();
    pos_ = lba;
    playEnd_ = end < toc_.leadOut ? end : toc_.leadOut;
    updateEnd();
    audio_ = pos_ < end_ ? AUDIO_PLAY : AUDIO_DONE;
    return true;
}

void CdDrive::stop() {
    audio_ = AUDIO_NONE;
    deferKey_ = deferAsc_ = 0;
    frame_ = acc_ = owed_ = 0;
    cursor_.stop();
    runLba_ = runEnd_ = 0;
}

bool CdDrive::pause(bool resume) {
    if (audio_ != AUDIO_PLAY && audio_ != AUDIO_PAUSED) return false;
    audio_ = resume ? AUDIO_PLAY : AUDIO_PAUSED;
    if (!resume) acc_ = owed_ = 0;
    return true;
}

// 今の位置から続けて読める範囲を決める。オーディオのトラックでなければ false
bool CdDrive::openRun() {
    cursor_.stop();
    const int ti = toc_.find(pos_);
    if (ti < 0 || !image_) return false;
    const CdTrack& t = toc_.tracks[ti];
    if (!t.audio() || t.sector != FRAMES_PER_SECTOR * 4) return false;
    runLba_ = pos_;
    runSwap_ = t.swap;
    if (pos_ < t.fileLba) { // プリギャップ (イメージにない)
        runSilent_ = true;
        runEnd_ = t.fileLba;
    } else if (pos_ < t.fileEnd) {
        runSilent_ = false;
        runEnd_ = t.fileEnd;
        cursor_.start(image_, t.offset + (uint64_t)(pos_ - t.fileLba) * t.sector, (runEnd_ - runLba_) * (uint32_t)t.sector);
    } else { // トラックの終わりまでイメージにない
        runSilent_ = true;
        runEnd_ = toc_.end(ti);
    }
    if (runEnd_ > toc_.end(ti)) runEnd_ = toc_.end(ti);
    return runEnd_ > runLba_;
}

int CdDrive::produce(uint32_t clocks, int16_t* out, int max) {
    if (audio_ != AUDIO_PLAY) return 0;
    // 4MHz のクロック 40000 個が 441 フレーム (44.1kHz)
    uint64_t acc = (uint64_t)clocks * 441 + acc_;
    owed_ += (uint32_t)(acc / 40000);
    acc_ = (uint32_t)(acc % 40000);
    int n = 0;
    while (owed_ && n < max) {
        if (pos_ >= end_) {
            stop();
            audio_ = AUDIO_DONE;
            break;
        }
        if (pos_ < runLba_ || pos_ >= runEnd_ || (!runSilent_ && !cursor_.active())) {
            if (!openRun()) {
                // データトラックに入った: BLANK CHECK、END OF USER AREA ENCOUNTERED ON THIS TRACK (SCSI-2 の 14.1.7)
                fail(0x08, 0x63);
                break;
            }
        }
        int16_t l = 0, r = 0;
        if (!runSilent_) {
            const uint32_t p = (pos_ - runLba_) * (FRAMES_PER_SECTOR * 4) + frame_ * 4;
            uint8_t b[4];
            int i = 0;
            // チャンクの境目をまたぐことがあるので、1 バイトずつ確かめて写す
            for (; i < 4 && cursor_.ready(p + (uint32_t)i); i++) b[i] = cursor_.at(p + (uint32_t)i);
            if (i < 4) {
                if (cursor_.failed()) { // イメージから読めなかった: MEDIUM ERROR、UNRECOVERED READ ERROR
                    fail(0x03, 0x11);
                } else {
                    owed_ = 0; // 読み込みを待つ (位置は進めない)
                }
                break;
            }
            if (runSwap_) {
                l = (int16_t)(uint16_t)(b[0] << 8 | b[1]);
                r = (int16_t)(uint16_t)(b[2] << 8 | b[3]);
            } else {
                l = (int16_t)(uint16_t)(b[1] << 8 | b[0]);
                r = (int16_t)(uint16_t)(b[3] << 8 | b[2]);
            }
        }
        // 出力ポート 0 (左) と 1 (右) のチャネル選択と音量 (ページ 0Eh) を掛ける。
        // 既定 (選択 1 / 2、音量 255) では元の値のまま
        int32_t mix[2];
        for (int port = 0; port < 2; port++) {
            const uint8_t sel = portSel_[port];
            int32_t v = 0;
            if (sel & 1) v += l;
            if (sel & 2) v += r;
            if ((sel & 3) == 3) v /= 2; // 左右の両方を選んだら平均
            mix[port] = v * portVol_[port] / 255;
        }
        out[2 * n] = (int16_t)mix[0];
        out[2 * n + 1] = (int16_t)mix[1];
        n++;
        owed_--;
        if (++frame_ >= FRAMES_PER_SECTOR) {
            frame_ = 0;
            pos_++;
        }
    }
    return n;
}

} // namespace x68k
