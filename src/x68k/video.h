// CRTC (表示タイミングのレジスタ、テキスト VRAM の同時アクセスとラスタコピー) と、
// 画面まわりのメモリ (テキスト VRAM、グラフィック VRAM、パレット、スプライト) の置き場所。
// 画面への描画 (合成) は render.h の Renderer が、ここにある VRAM とレジスタを読んで行う。
#pragma once

#include <stdint.h>
#include <string.h>

#include "x68k/video_journal.h"

namespace x68k {

class StateIO;

// パレットの 1 語 (16 ビット) を画面の 0x00RRGGBB に直す。
// 語の並びは上から G 5 ビット (15-11)、R 5 ビット (10-6)、B 5 ビット (5-1)、I 1 ビット (0)。
// I は輝度のビットで、3 色に共通の最下位ビットとして足される。各色は (5 ビット << 1) | I の 6 ビット
// (0〜63) の階調になる。グラフィック ($E82000-)、テキストとスプライト ($E82200-) のパレットで同じ形式。
// 6 ビットを 8 ビットへは、上位 2 ビットを下に繰り返して広げる (0 → 0x00、63 → 0xFF)。
// 根拠: パレットの番地は X68k:IOMAP のビデオコントローラの表。ビットの並びは chibiakumas の X68000 の解説と
// x68000-dev-guide (JC-000) の docs/graphics.md。graphics.md の I の足し方の段落は、MAME のソースを出どころに
// した第三者の資料 (MAME のソースそのものは読んでいない)。8 ビットへの広げ方は、graphics.md に MAME の変換関数の
// 名前 (pal6bit) が出ているだけで計算の中身は書かれていないので、ここで選んだもの。
// render.cpp は 65536 色のときに上位バイトと下位バイトを別々にこの関数で変換して OR する。そのため変換は
// 各出力ビットが入力の 1 ビットだけで決まる (ビットを繰り返す) 方式でないと、65536 色の描画が壊れる。
inline uint32_t paletteToRgb(uint16_t word) {
    // 3 色の 5 ビットの場所 (G は bit15-11、R は bit10-6、B は bit5-1)。I (bit0) は 3 色とも 6 ビット目の最下位になる
    const uint32_t lowest = word & 1u;
    uint32_t level[3];
    const unsigned shift[3] = {6, 11, 1}; // R、G、B の順
    for (int k = 0; k < 3; k++) {
        const uint32_t six = (((uint32_t)word >> shift[k]) & 0x1fu) * 2u + lowest; // 0..63
        level[k] = six * 4u + six / 16u; // 0..255。上位 2 ビットを下に繰り返す
    }
    return level[0] << 16 | level[1] << 8 | level[2];
}

class Video {
public:
    Video() { clearSpriteExt(); }
    void state(StateIO& s); // 状態の保存と復元 (x68k/state.h、state.cpp)
    void copyStateFrom(const Video& from); // x68k::copyVideoState()
    static constexpr uint32_t TVRAM_SIZE = 0x80000;  // 128KB x 4 プレーン
    static constexpr uint32_t GVRAM_SIZE = 0x80000;  // 512KB
    static constexpr uint32_t PALETTE_SIZE = 0x800;  // $E82000-$E827FF (パレットとビデオコントローラ)
    static constexpr uint32_t SPRITE_SIZE = 0x10000; // $EB0000-$EBFFFF

    void reset();

    // 状態を変える操作をすべて journal に記録する (画面の合成を別のコアで行うとき。video_journal.h)。nullptr でやめる
    void setJournal(VideoJournal* journal) { journal_ = journal; }

    // CRTC のレジスタ ($E80000-$E8002F、R00..R23) と動作ポート ($E80481)
    uint8_t crtcRead(uint32_t offset);
    void crtcWrite(uint32_t offset, uint8_t v);
    uint16_t reg(int n) const { return crtc_[n]; }
    // CRTC のレジスタに書いた回数。前に見た値と同じなら、CRTC から求めた値 (画面の大きさなど) を使い回してよい
    uint32_t crtcGeneration() const { return crtcWrites_; }
    // 表示する画面の幅と高さ (ドット)。高さは VRAM のライン数で数える。31kHz の 256 ライン (1 ラインを 2 ラスタで出す)
    // は 256、インタレースは 2 フィールドを合わせたライン数
    void screenSize(int& w, int& h) const;

    // テキスト VRAM ($E00000-$E7FFFF)
    uint8_t tvramRead(uint32_t offset) const { return tvram_[offset & (TVRAM_SIZE - 1)]; }
    void tvramWrite(uint32_t offset, uint8_t v);
    const uint8_t* tvram() const { return tvram_; }

    // グラフィック VRAM ($C00000-$DFFFFF、offset は $C00000 からの位置)。
    // 実体は 512x512 ワード。CPU からの見え方は CRTC R20 のメモリモード (色数と 1024 モード) で変わる (gvram.cpp)
    uint8_t gvramRead(uint32_t offset) const;
    void gvramWrite(uint32_t offset, uint8_t v);
    // ワードの書き込み。offset は偶数。結果も journal の記録も、上位、下位の順に gvramWrite() を 2 回呼ぶのと同じ
    void gvramWrite16(uint32_t offset, uint16_t v);
    // 実体のワード (i = y * 512 + x)
    uint16_t gvramWord(uint32_t i) const { return gvram_[i & (GVRAM_SIZE / 2 - 1)]; }
    // 実体の先頭 (512x512 ワード。y * 512 + x の順)
    const uint16_t* gvramWords() const { return &gvram_[0]; }

    // $E82000-$E827FF の 0x800 バイトの読み書き (offset は $E82000 からのバイト数)。
    // $E82000-$E823FF はパレット (グラフィック 256 語、テキストとスプライト 256 語) で、そのまま置く。
    // $E82400-、$E82500-、$E82600- はビデオコントローラの R0、R1、R2 で、それぞれ 0x100 バイトの範囲で
    // 同じ 1 語が繰り返し見える (x68000-dev-guide の docs/graphics.md。この節は MAME のソースを出どころにした
    // 第三者の資料)。下の paletteSlot で範囲の先頭の 2 バイトにまとめる。$E82700-$E827FF は資料がなく、
    // main と同じ動作にするため、同じ規則で 0x700 の 2 バイトにまとめる。
    uint8_t paletteRead(uint32_t offset) const;
    void paletteWrite(uint32_t offset, uint8_t value);
    const uint8_t* palette() const { return palette_; }
    // ビデオコントローラのレジスタ R0 ($E82400)、R1 ($E82500)、R2 ($E82600) の 16 ビットの値。
    // R0 は実画面の大きさと色数、R1 は画面の優先順位、R2 は画面ごとの表示のオンオフと特殊プライオリティ / 半透明
    // (X68k:IOMAP のビデオコントローラの節)
    uint16_t videoControl(int n) const {
        const uint32_t at = 0x400u + (uint32_t)n * 0x100u;
        return (uint16_t)(palette_[at] << 8 | palette_[at + 1]);
    }
    // パレットの 16 ビットの値 (512 語) と、それを paletteToRgb() で変換した色。添字の 0..255 はグラフィック、
    // 256..511 はテキストとスプライト。添字 512 はどの番号にも当たらない色 0 (黒) で、パレットに書いても変わらない
    const uint16_t* paletteColors() const { return colors_.word; }
    const uint32_t* paletteXrgb() const { return colors_.xrgb; }
    // 65536 色モードで、画素の値 (16 ビット) を色に直す表 (グラフィックパレットに書くたびに作り直す)。
    // 画素の上位バイトを H、下位バイトを L として、色は color64kHigh()[H] | color64kLow()[L]。
    // color64kHigh() は色の上位バイトを bit15-8 に置いた値、color64kLow() は色の下位バイトだけ
    const uint16_t* color64kHigh() const { return colors_.high; }
    const uint16_t* color64kLow() const { return colors_.low; }

    // スプライトのメモリの増設 (CYNTHIA の 2 組目のチップセレクト XPC1/PCS1 に、PCG と BG のデータ用の SRAM 32KB を足す改造。
    // pix68k.cfg の sprite_ram=64k)。足した SRAM を「拡張側」、もとからある $EB8000-$EBFFFF の SRAM を「標準側」と呼ぶ。
    // どちらを使うかは、用途ごとに別のビットで選ぶ (0 が標準側、1 が拡張側):
    //   スプライトの第 4 ワード ($EB0006 + 8n) の bit2   そのスプライトのパターン
    //   BG コントロール ($EB0808) の bit10                CPU から $EB8000-$EBFFFF に見える側
    //   同 bit5 / bit2                                    BG1 / BG0 が使う BG のデータ (BG のパターンはいつも標準側)
    // 根拠: XEiJ の説明のページ (feature.htm の「フルパターンメモリ」の節。ソースは読んでいない)、紅茶羊羹さんと
    // GIMONS さんの投稿 (#434 のコメントにまとめた)。
    // off (既定) は改造していない実機と同じ: 拡張側には何もつながっていないので、どこを読んでも $FF が返り、書いても残らない。
    // スプライトの bit2 を 1 にすると、パターンが全部 $F の塗りつぶしの四角 (豆腐) になる。BG のデータを拡張側にすると、
    // 全部のブロックが $FFFF (上下左右反転、色コードの上位 15、標準側のパターン 255) になる。
    // off のときも拡張側の配列 (全部 $FF) を同じ手順で読むので、描く側と CPU からの読み出しに on / off の分岐はない
    // (拡張側への書き込みだけ、off なら捨てる)。
    // ビットを 1 にしないソフト (増設より前のソフト) の動きは、on でも off でも変わらない。
    // 切り替えは Machine を動かす前に (Machine::setSpriteRam())。拡張側の中身は、on なら reset() で 0 にする
    static constexpr uint32_t SPRITE_RAM_SIZE = 0x8000;
    static constexpr uint32_t SPRITE_CONTROL = 0x808;  // BG コントロールの上位バイトの位置
    static constexpr uint8_t SPRITE_CONTROL_CPU = 0x04; // その bit2 (語の bit10): CPU から見える側
    bool spriteRam() const { return spriteRam_; }
    void setSpriteRam(bool on) {
        if (on == spriteRam_) return;
        if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CONTROL, VideoJournal::CTL_SPRITE_RAM, on));
        spriteRam_ = on;
        clearSpriteExt();
    }
    // chip が 0 なら標準側 (sprite() + 0x8000)、1 なら拡張側の先頭 (SPRITE_RAM_SIZE バイト。$EB8000 に当たる位置が先頭)。
    // sprite_ram=32k のときの拡張側は、全部 $FF (何もつながっていない)
    const uint8_t* spriteBank(unsigned chip) const { return (chip & 1) ? spriteExt_ : sprite_ + 0x8000; }

    uint8_t spriteRead(uint32_t offset) const {
        const uint32_t at = offset & (SPRITE_SIZE - 1);
        if (at >= 0x8000 && spriteCpuExt_) return spriteExt_[at - 0x8000];
        return sprite_[at];
    }
    void spriteWrite(uint32_t offset, uint8_t v) {
        if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_SPRITE, offset, v));
        const uint32_t at = offset & (SPRITE_SIZE - 1);
        if (at >= 0x8000) {
            if (!spriteCpuExt_) sprite_[at] = v;
            else if (spriteRam_) spriteExt_[at - 0x8000] = v; // 増設していなければ、書いても残らない
            return;
        }
        // Only Y and priority affect which scanlines can contain a sprite.
        if (at < 0x400 && ((at & 7) == 2 || (at & 7) == 3 || (at & 7) == 7) && sprite_[at] != v)
            spriteRowsWrites_++;
        sprite_[at] = v;
        if (at == SPRITE_CONTROL) updateSpriteCpuBank();
    }
    const uint8_t* sprite() const { return sprite_; }
    uint32_t spriteRowsGeneration() const { return spriteRowsWrites_; }

    // コントラスト (システムポート $E8E001 の bit3-0。0..15)。Renderer が、合成したラインの明るさに掛ける
    // (render.cpp の先頭)。Video のリセットでは変えない (Machine が SysPort の値を入れる)。ステートにも書かない
    // (Machine がステートを読んだあとに SysPort の値を入れる)
    uint8_t contrast() const { return contrast_; }
    void setContrast(uint8_t v) {
        v &= 0x0f;
        if (v == contrast_) return;
        if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CONTROL, VideoJournal::CTL_CONTRAST, v));
        contrast_ = v;
    }

    // 立体視端子のシャッター (システムポート $E8E003 の bit1-0。bit0 が右目、bit1 が左目)。合成には
    // 使わない。画面を出す側が、表示期間の終わり (LineListener::onFrameEnd()) に読んで、そのフレームがどちらの目の絵かを
    // 決める (platform/stereo_sbs.h)。コントラストと同じく、Video のリセットでは変えず、ステートにも書かない
    // (Machine が SysPort の値を入れる)
    uint8_t stereo() const { return stereo_; }
    void setStereo(uint8_t v) {
        v &= 0x03;
        if (v == stereo_) return;
        if (journal_) journal_->push(VideoJournal::make(VideoJournal::OP_CONTROL, VideoJournal::CTL_STEREO, v));
        stereo_ = v;
    }

    // ---- 表示タイミング ----
    // 1 ラスタの長さは「水平のドット数 (R00 + 1) x 8」/ ドットクロック。1 フレームは R04 + 1 ラスタ
    //
    // タイミングのレジスタは、資料 (Data Crystal の X68k:IOMAP) の幅でマスクしてから使う。幅の外のビットは見ない:
    //   R00 (水平の全体)、R02 / R03 (水平表示の始まりと終わり) は bit7-0
    //   R04 (垂直の全体)、R06 / R07 (垂直表示の始まりと終わり)、R09 (ラスタ割り込み) は bit9-0
    // これらのレジスタを使う所 (screenSize()、horizontalDisplay()、Machine のラスタと表示期間の判定、
    // Renderer のスプライトの位置) は、すべて下のアクセサを通す。reg() は書いた 16 ビットの値をそのまま返す。
    // R01 (水平同期パルスの終わり) は bit7-0 だけを使う。R05、R08 (垂直の同期パルスと水平の調整) はどこからも読まないので、
    // アクセサを置いていない
    bool highResolution() const { return (crtc_[20] & 0x10) != 0; }
    int horizontalTotal() const { return crtc_[0] & 0xff; } // R00
    // 水平同期パルスの幅 (8 ドット単位)。パルスはラスタの始まりから始まり、幅は R01 + 1 (Inside X68000 の PDF 236、237 ページ。
    // 標準の設定値から計算すると、PDF 235 ページの 3.45us / 3.30us になる)
    int horizontalSyncWidth() const { return (crtc_[1] & 0xff) + 1; }
    uint32_t horizontalTotalDots() const { return ((uint32_t)horizontalTotal() + 1) * 8; }
    // Hz。hrl はシステムポート $E8E007 の bit1 (HRL)
    uint32_t dotClock(bool hrl = false) const;
    // 水平表示期間の終わりに、ラスタごとに 1 回呼ぶ (ラスタコピーと、高速クリアの 1 ラスタ分)。rasterJobs() が偽なら呼ばなくてよい。
    void horizontalBlank();
    bool rasterJobs() const { return rasterJobs_ != 0; } // horizontalBlank() ですることがあるか
    // ラスタを描くとき (LineListener::onRaster() と同じ時) に呼ぶ。raster も onRaster() と同じ。高速クリアの実行中なら、このラスタの
    // horizontalBlank() で消す範囲を決める。描いたあとでレジスタが変わっても、描いたラインを消すため
    void beginRaster(int raster) {
        if (graphicClearing()) latchGraphicClear(raster);
    }
    void dropRaster() { clearDots_ = 0; } // beginRaster() で決めた範囲を捨てる (ステートを読んだとき)
    // 垂直表示期間の始まり (V-DISP の立ち上がり) に呼ぶ (高速クリアを始める / 終える)
    void beginVerticalDisplay();
    // インタレースの画面か (31kHz の 1024 ライン、15kHz の 512 ライン)
    bool interlaced() const;
    // 高速クリアの実行中か (動作ポートの bit1 に 1 が読める間)。始まりと終わりは垂直表示期間の始まりだけ。
    // この間は、グラフィックがどのページも色コード 0 として表示される (render.cpp)
    bool graphicClearing() const { return clearFieldsLeft_ > 0; }
    int verticalTotal() const;       // (R04 & 0x3ff) + 1。16 より小さければ 16
    // 表示期間 (R02 / R03 は 8 ドット単位、R06 / R07 はラスタ単位)
    int horizontalDisplayStart() const { return crtc_[2] & 0xff; }
    int horizontalDisplayEnd() const { return crtc_[3] & 0xff; }
    int verticalDisplayStart() const { return crtc_[6] & 0x3ff; }
    int verticalDisplayEnd() const { return crtc_[7] & 0x3ff; }
    int rasterInterruptLine() const { return crtc_[9] & 0x3ff; } // R09
    // 1 ラスタの中で水平表示期間が占める範囲 (0..1 を 65536 倍した値)
    void horizontalDisplay(uint32_t& start, uint32_t& end) const;
    // 1 ラスタの中で水平同期パルスが終わる位置 (同じ単位)。ラスタより長い設定なら 65536
    uint32_t horizontalSyncEnd() const;

private:
    // $E82000-$E827FF のバイトの位置を palette_ の添字にする。パレット (0x000-0x3FF) はそのまま。
    // 0x400 から先は 0x100 バイトの範囲ごとに 1 語なので、範囲の中の位置の bit7-1 を捨てる
    static uint32_t paletteSlot(uint32_t offset) { return offset < 0x400u ? offset : (offset & ~0xfeu); }
    // 語 w (0..511) の colors_.word / colors_.xrgb と、グラフィックの語なら 65536 色の表を作り直す
    void updatePaletteWord(uint32_t w);
    // パレットから作る表を全部作り直す
    void rebuildPaletteTables();
    void rasterCopy();
    void advanceGraphicClear();
    void latchGraphicClear(int raster);
    void clearGraphicLine();
    static constexpr uint8_t OP_CLEAR = 0x02;       // 動作ポートの bit1
    static constexpr uint8_t OP_RASTER_COPY = 0x08; // 動作ポートの bit3
    // ラスタごとにすることがあるかを、1 回で見られるようにする
    void updateRasterJobs() { rasterJobs_ = (uint8_t)((operation_ & OP_RASTER_COPY) | (graphicClearing() ? OP_CLEAR : 0)); }
    VideoJournal* journal_ = nullptr;
    uint16_t crtc_[24] = {};
    uint32_t crtcWrites_ = 0;
    uint32_t spriteRowsWrites_ = 0; // Derived renderer cache generation; not serialized.
    uint8_t operation_ = 0; // 動作ポートに書いた値。bit1 (高速クリア) は入れない
    uint8_t rasterJobs_ = 0; // updateRasterJobs()。ステートには書かない
    uint8_t contrast_ = 14; // SysPort::CONTRAST_POWER_ON
    uint8_t stereo_ = 0;    // 立体視端子のシャッター (setStereo())
    // 高速クリア (video.cpp の advanceGraphicClear() の前の説明)
    bool clearWanted_ = false; // 要求があり、次の垂直表示期間の始まりで始める
    int clearFieldsLeft_ = 0;  // 実行中なら、終わるまでの垂直表示期間の数 (1 か 2)。していなければ 0
    bool clearErased_ = false; // 実行中だが、全部を消してある (前の版のステート)。終わるまで何も消さない
    // 今のラスタで消す範囲。描くときに決め、水平表示期間の終わりに消したら clearDots_ を 0 にする
    uint16_t clearX_ = 0, clearY_ = 0; // 左端 (0..510 の偶数) と行 (0..511)
    uint16_t clearDots_ = 0;           // 語の数 (0..512)。0 なら消さない
    uint16_t clearBits_ = 0;           // 消すビット
    uint8_t tvram_[TVRAM_SIZE];
    uint16_t gvram_[GVRAM_SIZE / 2];
    uint8_t palette_[PALETTE_SIZE];
    uint8_t sprite_[SPRITE_SIZE];
    // スプライトのメモリの増設 (setSpriteRam())。写し (copyStateFrom()) が中身ごと写るよう、配列で持つ
    // 増設していないときは全部 $FF (何もつながっていない所を読んだ値)
    uint8_t spriteExt_[SPRITE_RAM_SIZE];
    bool spriteRam_ = false;
    bool spriteCpuExt_ = false; // CPU から拡張側が見えているか (BG コントロールの bit10。ステートには書かない)
    void updateSpriteCpuBank() { spriteCpuExt_ = (sprite_[SPRITE_CONTROL] & SPRITE_CONTROL_CPU) != 0; }
    void clearSpriteExt() { memset(spriteExt_, spriteRam_ ? 0 : 0xff, sizeof spriteExt_); }
    // palette_ から作る表 (updatePaletteWord()、rebuildPaletteTables())。ステートには、この順に書く
    struct ColorTables {
        uint16_t word[513]; // 語の値。512 は色 0 (どの番号にも当たらない)
        uint32_t xrgb[513]; // word を paletteToRgb() で変換したもの
        uint16_t high[256]; // 65536 色の、画素の上位バイトから色の上位バイト
        uint16_t low[256];  // 65536 色の、画素の下位バイトから色の下位バイト
    } colors_;
    // ステートの読み書きで、色の表を書く (state.cpp)
    void colorTablesState(StateIO& s);
};

} // namespace x68k
