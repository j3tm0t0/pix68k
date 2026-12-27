#include "x68k/video.h"

#include <string.h>

namespace x68k {

void Video::reset() {
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CONTROL, VideoJournal::CTL_RESET, 0));
    // 電源投入時の CRTC は不定。IPL ROM が設定するまでの間も表示タイミングが回るよう、
    // 768x512 (31kHz) の値を入れておく
    static const uint16_t kDefault[24] = {
        0x0089, 0x000e, 0x001c, 0x007c, 0x0237, 0x0005, 0x0028, 0x0228,
        0x001b, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
        0x0000, 0x0000, 0x0000, 0x0000, 0x0016, 0x0000, 0x0000, 0x0000,
    };
    for (int i = 0; i < 24; i++) crtc_[i] = kDefault[i];
    operation_ = 0;
    clearWanted_ = false;
    clearFieldsLeft_ = 0;
    clearErased_ = false;
    clearDots_ = 0;
    updateRasterJobs();
    memset(tvram_, 0, sizeof tvram_);
    memset(gvram_, 0, sizeof gvram_);
    memset(palette_, 0, sizeof palette_);
    memset(sprite_, 0, sizeof sprite_);
    clearSpriteExt(); // 増設の有無 (spriteRam_) は変えない
    updateSpriteCpuBank();
    rebuildPaletteTables(); // パレットが全部 0 のときの表にする
    crtcWrites_++;
    spriteRowsWrites_++;
}

// パレット ($E82000-$E823FF) とビデオコントローラのレジスタへの書き込み。
// 書いた語は colors_.word / colors_.xrgb (0..255 がグラフィック、256..511 がテキスト / スプライト) にも入れる。
// 65536 色モードは、グラフィックパレットの 512 バイトを色コードの下位バイト用と上位バイト用の 2 組の表として使う
// (Data Crystal の X68k:IOMAP のグラフィックパレットの節):
//   色の下位バイト CL = $E82000 + PL x 2 - (PL & 1) のバイト (PL = 画素の下位バイト)。偶数番のワードの 2 バイト
//   色の上位バイト CH = $E82002 + PH x 2 - (PH & 1) のバイト (PH = 画素の上位バイト)。奇数番のワードの 2 バイト
void Video::paletteWrite(uint32_t offset, uint8_t value) {
    // 窓の外は無視する。記録より先に調べる (記録のオフセットは下位 21 ビットしか持たないので、
    // 窓の外の書き込みを記録すると、再生する側では窓の中への書き込みになってしまう)
    const bool inside = offset < PALETTE_SIZE;
    if (!inside) return;
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_PALETTE, offset, value));
    const uint32_t at = paletteSlot(offset);
    palette_[at] = value;
    // パレットの部分 (語 0..511) なら、その語から作る表も直す。ビデオコントローラのレジスタは表に入らない
    if (at < 0x400u) updatePaletteWord(at / 2u);
}

uint8_t Video::paletteRead(uint32_t offset) const {
    if (offset >= PALETTE_SIZE) return 0;
    return palette_[paletteSlot(offset)];
}

void Video::updatePaletteWord(uint32_t w) {
    const uint16_t c = (uint16_t)(palette_[w * 2] << 8 | palette_[w * 2 + 1]);
    colors_.word[w] = c;
    colors_.xrgb[w] = paletteToRgb(c);
    if (w >= 256) return; // テキストとスプライトのパレットは 65536 色の表に入らない
    // 上の式で、L = 2k と 2k + 1 のバイトは語 2k の上位と下位 ($E82000 + 4k、+ 4k + 1)、
    // H = 2k と 2k + 1 のバイトは語 2k + 1 の上位と下位 ($E82002 + 4k、+ 4k + 3)
    const uint32_t k2 = w & ~1u;
    if (w & 1) {
        colors_.high[k2] = (uint16_t)(c & 0xff00);
        colors_.high[k2 + 1] = (uint16_t)(c << 8);
    } else {
        colors_.low[k2] = (uint16_t)(c >> 8);
        colors_.low[k2 + 1] = (uint16_t)(c & 0xff);
    }
}

void Video::rebuildPaletteTables() {
    for (uint32_t w = 0; w < 512; w++) updatePaletteWord(w);
    colors_.word[512] = 0;
    colors_.xrgb[512] = 0;
}

// 表示の大きさは、CRTC の表示期間のレジスタから求める (Data Crystal の X68k:IOMAP の CRTC R02、R03、R06、R07):
//   R02 = 水平表示の始まり、R03 = 水平表示の終わり。単位は 8 ドット (R00 の説明の「データ表示期間 x 8」と同じ単位)
//   R06 = 垂直表示の始まり、R07 = 垂直表示の終わり。単位はラスタ (水平同期 1 回分)
// 1 ラスタに出るデータのライン数は、R20 の HF (bit4) と VD (bit3-2) で決まる:
//   31kHz (HF = 1): VD = %00 は 256 ラインを 2 回ずつ出す (2 ラスタで 1 ライン)、%01 は 512 ライン (1 ラスタで 1 ライン)、
//                   %10 / %11 は 1024 ラインのインタレース (1 ラスタで 2 ライン。2 フィールドで全ラインを出す)
//   15kHz (HF = 0): VD = %00 は 256 ライン (1 ラスタで 1 ライン)、それ以外は 512 ラインのインタレース (1 ラスタで 2 ライン)
// 終わりが始まり以下なら 0 にする。
// 資料では R02 / R03 は 8 ビット、R06 / R07 は 10 ビットのレジスタなので、その幅の外のビットは見ない
// (horizontalDisplayStart() などのアクセサでマスクする。video.h の表示タイミングの説明)
void Video::screenSize(int& w, int& h) const {
    const int columns = horizontalDisplayEnd() - horizontalDisplayStart(); // 8 ドット単位
    const int rasters = verticalDisplayEnd() - verticalDisplayStart();
    w = columns > 0 ? columns * 8 : 0;
    if (rasters <= 0) {
        h = 0;
        return;
    }
    const unsigned vd = (crtc_[20] >> 2) & 3u;
    const bool khz31 = (crtc_[20] & 0x10) != 0;
    if (interlaced()) h = rasters * 2;          // 1 ラスタで 2 ライン
    else if (khz31 && vd == 0) h = rasters / 2; // 2 ラスタで 1 ライン
    else h = rasters;                           // 1 ラスタで 1 ライン
}

// CRTC の窓は 0x800 バイトごとに同じものが見え、レジスタは $E80000-$E803FF の中で 0x40 バイトごとに繰り返す
uint8_t Video::crtcRead(uint32_t offset) {
    offset &= 0x7ff;
    if (offset < 0x400) {
        offset &= 0x3f;
        // 読めるのは R20 と R21 だけで、ほかは 0 が読める。実機 (X68000 Compact XVI、68000 24MHz、2026-12-27) で、画面モードを
        // IOCS _CRTMOD で 16 と 10 にして読んだ (測定を 2 回し、各回で語を 2 回、上下のバイトを 1 回ずつ):
        //   - R10〜R19、R22、R23 は、0 でない値を書いても 0。R00〜R09 (測定では値を書いていない) も 0
        //   - R20 は $0B16 (モード 16) と $0B10 (モード 10)。測定のプログラムが直接書いた値ではない
        //   - R21 は 0 を書いて 0。0 でない値は書いていないので、書いた値が読めるかは実機では未確認 (X68k:IOMAP による)
        int n = (int)(offset >> 1);
        if (n != 20 && n != 21) return 0;
        return (offset & 1) ? (uint8_t)crtc_[n] : (uint8_t)(crtc_[n] >> 8);
    }
    // 動作ポート。bit1 は高速クリアの実行中だけ 1 (要求しただけでは 0。advanceGraphicClear())
    if (offset == 0x481) return (uint8_t)(operation_ | (graphicClearing() ? OP_CLEAR : 0));
    return 0;
}

void Video::crtcWrite(uint32_t offset, uint8_t v) {
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CRTC, offset, v));
    offset &= 0x7ff;
    if (offset < 0x400) {
        offset &= 0x3f;
        if (offset >= 0x30) return;
        int n = (int)(offset >> 1);
        crtcWrites_++;
        if (offset & 1) crtc_[n] = (uint16_t)((crtc_[n] & 0xff00) | v);
        else crtc_[n] = (uint16_t)((crtc_[n] & 0x00ff) | (v << 8));
        return;
    }
    if (offset == 0x481) {
        // bit3: テキストのラスタコピー。立っている間、水平表示期間の終わりごとに R22 の転送をする (horizontalBlank)
        // bit1: グラフィックの高速クリア。1 を書くと要求になる。0 を書いても、要求も実行中のクリアも取り消されない。
        //       実行中に書いた 1 は要求にならない (advanceGraphicClear())
        // bit0: 画像入力 (未実装)
        if ((v & OP_CLEAR) && !graphicClearing()) clearWanted_ = true;
        operation_ = (uint8_t)(v & ~OP_CLEAR);
        updateRasterJobs();
    }
}

void Video::tvramWrite(uint32_t offset, uint8_t v) {
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_TVRAM, offset, v));
    offset &= TVRAM_SIZE - 1;
    uint16_t r21 = crtc_[21];
    // R21 bit9: R23 のビットマスクを使う (1 のビットは書き換えない)
    uint8_t mask = 0;
    if (r21 & 0x0200) mask = (offset & 1) ? (uint8_t)crtc_[23] : (uint8_t)(crtc_[23] >> 8);
    if (r21 & 0x0100) {
        // R21 bit8: 同時アクセス。bit4..7 で選んだプレーンに同じ値を書く
        uint32_t o = offset & 0x1ffff;
        for (int p = 0; p < 4; p++) {
            if (!(r21 & (0x10 << p))) continue;
            uint8_t& d = tvram_[p * 0x20000 + o];
            d = (uint8_t)((d & mask) | (v & ~mask));
        }
    } else {
        uint8_t& d = tvram_[offset];
        d = (uint8_t)((d & mask) | (v & ~mask));
    }
}

void Video::horizontalBlank() {
    if (!rasterJobs_) return; // ラスタコピーも高速クリアもしていない (ふつう)
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_HBLANK, 0, VideoJournal::HBLANK_END));
    if (rasterJobs_ & OP_RASTER_COPY) rasterCopy();
    if (rasterJobs_ & OP_CLEAR) clearGraphicLine();
}

void Video::beginVerticalDisplay() {
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CONTROL, VideoJournal::CTL_VDISP, 0));
    if (clearWanted_ || clearFieldsLeft_) advanceGraphicClear();
}

// グラフィックの高速クリア (動作ポートの bit1)
//
// 根拠は、実機 (X68000 Compact XVI、68000 24MHz、2026-12-26 と 27、issue #665) の測定と、Inside X68000 の PDF 207 ページ:
//   - 1 を書くと、次の V-DISP の立ち上がりで始まり、その次の立ち上がりで終わる。bit1 はその間だけ 1 が読める
//     (書いた直後は 0)。インタレースでは垂直表示期間 2 回分かかる (本による。実機では測っていない)
//   - 始まる前に 0 を書いても始まる。途中で 0 を書いても最後まで消え、bit1 も最後まで 1。途中で 1 を書いても、やり直しも
//     延長もしない。終わった直後に 1 を書けば、次の V-DISP の立ち上がりからもう一度消す
//   - 表示に合わせて、上から 1 ラスタずつ消える。31kHz の 256 ラインでは 2 ラスタで 1 ライン。先頭のラインが 0 になるのは、
//     V-DISP の立ち上がりの約 30us あと (水平 15kHz、_CRTMOD 7 では 52us と 54us) で、水平表示期間の終わりのころ。
//     horizontalBlank() で消す
//   - 消えるのは表示の大きさの分で、位置はページ 0 のスクロール (R12、R13) で決まる。ほかのページのスクロールは関係ない
//   - 実画面 512x512 では、R21 の CP (bit3-0) の 1 のビットが、語の 4 ビットずつを選ぶ。0 なら何も消えないが、bit1 は 1 になる。
//     実画面 1024x1024 では、CP に関係なく消える
//   - 実行中は、消さないページも含めて、グラフィックが色コード 0 として表示される。テキストはそのまま (Renderer::buildGraphicLine())。
//     動画で見たのは 16 色と 256 色 (実画面 512x512) だけ
// 実機で未確認:
//   - 実行中の表示: スプライトと BG、65536 色、実画面 1024x1024、半透明と特殊プライオリティ
//   - 実行中に画面モードや垂直表示期間 (R06、R07) を変えたとき。ここでは安全な側にして、描いたラスタだけで、描いたのと同じ
//     ラインを消す。終わるまでの垂直表示期間の数は、始まりに決めたまま
//   - CP、スクロール、表示の幅をいつの値で使うか (ここではラスタごとに、描く時の値。消す前に変えても、次のラスタから)
//   - 2 ラスタで 1 ラインのときに、2 回目のラスタでも消すか (ここでは 1 回目だけ)
//   - スクロール X が奇数のとき (ここでは偶数に切り下げる)
//   - インタレース、水平 15kHz の消える範囲 (15kHz で測ったのは、時刻と、1 ラスタに 1 行ずつ消えることだけ)、ほかの機種

// 垂直表示期間の始まり: 実行中なら 1 回分終わり、要求があれば始める
void Video::advanceGraphicClear() {
    if (clearFieldsLeft_ > 0) {
        clearFieldsLeft_--;
        if (!clearFieldsLeft_) clearErased_ = false;
    } else {
        clearWanted_ = false;
        clearFieldsLeft_ = interlaced() ? 2 : 1;
    }
    updateRasterJobs();
}

// 描くラスタの、消す範囲を決める。負 (R06 を後ろに変えたときなど) なら Renderer も描かないので、消さない
void Video::latchGraphicClear(int raster) {
    if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_HBLANK, (uint32_t)raster, VideoJournal::HBLANK_BEGIN));
    clearDots_ = 0;
    if (raster < 0 || clearErased_) return;
    int line = raster;
    if (interlaced()) {
        // 1 回目の垂直表示期間で偶数のライン、2 回目で奇数のライン (どちらが先かは分からない)
        line = raster * 2 + (clearFieldsLeft_ == 1);
    } else if ((crtc_[20] & 0x1c) == 0x10) { // 31kHz の 256 ライン
        if (raster & 1) return;
        line = raster / 2;
    }
    const int dots = (horizontalDisplayEnd() - horizontalDisplayStart()) * 8;
    if (dots <= 0) return;
    const uint32_t y = (uint32_t)crtc_[13] + (uint32_t)line;
    uint16_t bits = 0;
    if (crtc_[20] & 0x0400) {
        // 実画面 1024x1024: 同じ語に、上半分の左右 (bit7-0) と下半分の左右 (bit15-8) が入っている。ラインのある半分の、左右とも消す
        bits = (y & 512) ? 0xff00 : 0x00ff;
    } else {
        for (int page = 0; page < 4; page++)
            if (crtc_[21] >> page & 1) bits |= (uint16_t)(0x000f << page * 4);
    }
    clearX_ = crtc_[12] & 510u;
    clearY_ = y & 511u;
    clearDots_ = (uint16_t)(dots < 512 ? dots : 512); // 横は 512 語で 1 周する
    clearBits_ = bits;
}

// 描いたときに決めた範囲を消す。描かなかったラスタでは何も消さない (帰線期間に CPU が書いたものを消さない)
void Video::clearGraphicLine() {
    const int dots = clearDots_;
    clearDots_ = 0;
    if (!dots || !clearBits_) return;
    uint16_t* const row = &gvram_[clearY_ * 512u];
    const int first = dots < 512 - clearX_ ? dots : 512 - clearX_; // 右端までの語。残りは左端から
    const uint16_t kept = (uint16_t)~clearBits_;
    for (int i = 0; i < first; i++) row[clearX_ + i] &= kept;
    for (int i = 0; i < dots - first; i++) row[i] &= kept;
}

// インタレースの画面か (R20 の HF と VD。31kHz の 1024 ライン、15kHz の 512 ライン。screenSize() と同じ分け方)
bool Video::interlaced() const {
    const unsigned vd = (crtc_[20] >> 2) & 3u;
    return (crtc_[20] & 0x10) ? vd >= 2 : vd != 0; // 31kHz は %10 / %11、15kHz は %00 のほか全部
}

uint32_t Video::dotClock(bool hrl) const {
    // R20 の bit4 が 1 なら 31kHz (69.552MHz の発振)、0 なら 15kHz (38.864MHz の発振)。
    // bit1..0 (水平解像度) で分周する: 31kHz は 256/512/768 ドットで 1/6、1/3、1/2
    // (システムポートの HRL が 1 なら 256/512 ドットは 1/8、1/4)、15kHz は 1/8、1/4、1/2
    int hres = crtc_[20] & 3;
    if (crtc_[20] & 0x10) {
        static const uint8_t kDiv[4] = {6, 3, 2, 2};
        static const uint8_t kDivHrl[4] = {8, 4, 2, 2};
        return 69552000u / (hrl ? kDivHrl[hres] : kDiv[hres]);
    }
    static const uint8_t kDiv[4] = {8, 4, 2, 2};
    return 38864000u / kDiv[hres];
}

void Video::rasterCopy() {
    // R22 の上位 8 ビットが転送元、下位 8 ビットが転送先のラスタ番号。1 ラスタ = 4 ライン = 512 バイト
    // R21 の bit0..3 が 1 のプレーンをコピーする。実機 (X68000 Compact XVI、68000 24MHz、2026-12-27) で測り、1 = 選択だった
    // ($0001、$0002、$0004、$0008 はそれぞれプレーン 0、1、2、3 だけにコピーし、$0000 はどこにもコピーしない)
    uint32_t src = (uint32_t)(crtc_[22] >> 8) * 512;
    uint32_t dst = (uint32_t)(crtc_[22] & 0xff) * 512;
    for (int p = 0; p < 4; p++) {
        if (!(crtc_[21] & (1 << p))) continue;
        memmove(tvram_ + p * 0x20000 + dst, tvram_ + p * 0x20000 + src, 512);
    }
}

int Video::verticalTotal() const {
    int t = (crtc_[4] & 0x3ff) + 1;
    return t < 16 ? 16 : t;
}

void Video::horizontalDisplay(uint32_t& start, uint32_t& end) const {
    uint32_t total = (uint32_t)horizontalTotal() + 1;
    start = (uint32_t)horizontalDisplayStart() * 65536 / total;
    end = (uint32_t)horizontalDisplayEnd() * 65536 / total;
    if (end > 65536) end = 65536;
}

uint32_t Video::horizontalSyncEnd() const {
    const uint32_t end = (uint32_t)horizontalSyncWidth() * 65536 / ((uint32_t)horizontalTotal() + 1);
    return end > 65536 ? 65536 : end;
}

} // namespace x68k
