#include "x68k/cd_drive.h"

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
    attention_ = false; // 入れ替えたあとにリセットしたら、起動の最初のコマンドに UNIT ATTENTION を返さない
    // モードパラメータは既定に戻る (SCSI-2 の 8.2.9): 出力 0 はチャネル 0、出力 1 はチャネル 1、音量は最大
    audioFlags_ = 0x04;
    portSel_[0] = 1;
    portSel_[1] = 2;
    portSel_[2] = portSel_[3] = 0;
    portVol_[0] = portVol_[1] = 255;
    portVol_[2] = portVol_[3] = 0;
}

void CdDrive::setAudioPage(const uint8_t* page, uint32_t len) {
    if (len < 16 || (page[0] & 0x3f) != 0x0e || page[1] < 14) return;
    audioFlags_ = (uint8_t)(0x04 | (page[2] & 0x02)); // Immed は 1 のまま (PLAY AUDIO は始めたらすぐ終わる)。SOTC は覚えるだけ
    for (int i = 0; i < 4; i++) {
        portSel_[i] = page[8 + 2 * i] & 0x0f;
        portVol_[i] = page[9 + 2 * i];
    }
}

void CdDrive::audioPage(uint8_t out[16]) const {
    for (int i = 0; i < 16; i++) out[i] = 0;
    out[0] = 0x0e;
    out[1] = 14;
    out[2] = audioFlags_;
    for (int i = 0; i < 4; i++) {
        out[8 + 2 * i] = portSel_[i];
        out[9 + 2 * i] = portVol_[i];
    }
}

void CdDrive::audioPageChangeable(uint8_t out[16]) const {
    for (int i = 0; i < 16; i++) out[i] = 0;
    out[0] = 0x0e;
    out[1] = 14;
    out[2] = 0x02; // SOTC だけ変えられる (Immed は 1 に固定)
    for (int i = 0; i < 4; i++) {
        out[8 + 2 * i] = 0x0f;
        out[9 + 2 * i] = 0xff;
    }
}

bool CdDrive::play(uint32_t lba, uint32_t end) {
    const int t = toc_.find(lba);
    if (!ready() || t < 0 || !toc_.tracks[t].audio()) return false;
    stop();
    pos_ = lba;
    end_ = end < toc_.leadOut ? end : toc_.leadOut;
    if (audioFlags_ & 0x02) { // SOTC: トラックの境目で止まる
        const uint32_t trackEnd = toc_.end(t);
        if (end_ > trackEnd) end_ = trackEnd;
    }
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
