// CRTC の動作ポート ($E80481) の高速クリアと、65536 色モードのパレットの表のテスト。
// 高速クリアの期待値は、実機 (X68000 Compact XVI、24MHz、2026-12-26 と 27) の測定から作った (issue #665。T1〜T6 は FCLR.XDF の
// 結果の行の名前)。測っていないものは、そう書いてある。パレットの期待値は Data Crystal の X68k:IOMAP のグラフィックパレットの節から
#include <stdio.h>

#include <initializer_list>

#include "x68k/video.h"

namespace {

int failures = 0;

#define CHECK_EQ(a, b)                                                                                 \
    do {                                                                                               \
        unsigned long long va_ = (unsigned long long)(a), vb_ = (unsigned long long)(b);              \
        if (va_ != vb_) {                                                                              \
            printf("  %s:%d: %s == %s: got %llx, want %llx\n", __FILE__, __LINE__, #a, #b, va_, vb_); \
            failures++;                                                                                \
        }                                                                                              \
    } while (0)

x68k::Video g_video; // VRAM を持つので大きい

void crtc(x68k::Video& v, int n, uint16_t val) {
    v.crtcWrite((uint32_t)n * 2, (uint8_t)(val >> 8));
    v.crtcWrite((uint32_t)n * 2 + 1, (uint8_t)val);
}

void palette(x68k::Video& v, int word, uint16_t c) {
    v.paletteWrite((uint32_t)word * 2, (uint8_t)(c >> 8));
    v.paletteWrite((uint32_t)word * 2 + 1, (uint8_t)c);
}

// 65536 色のメモリモードにして、グラフィック VRAM の全部のワードを val にする
void fill(x68k::Video& v, uint16_t r20, uint16_t val) {
    crtc(v, 20, 0x0300);
    for (uint32_t o = 0; o < x68k::Video::GVRAM_SIZE; o += 2) {
        v.gvramWrite(o, (uint8_t)(val >> 8));
        v.gvramWrite(o + 1, (uint8_t)val);
    }
    crtc(v, 20, r20);
}

// すべてのワードが val か
bool all(const x68k::Video& v, uint16_t val) {
    for (uint32_t i = 0; i < x68k::Video::GVRAM_SIZE / 2; i++)
        if (v.gvramWord(i) != val) return false;
    return true;
}

uint8_t fc(x68k::Video& v) { return (uint8_t)(v.crtcRead(0x481) & 0x02); }

int g_raster = 0; // 垂直表示期間の始まりから数えたラスタ
void begin(x68k::Video& v) {
    g_raster = 0;
    v.beginVerticalDisplay();
}
// n ラスタ進める。Machine と同じく、beginRaster() は垂直表示期間の中だけで呼ぶ
void rasters(x68k::Video& v, int n) {
    for (int i = 0; i < n; i++, g_raster++) {
        if (g_raster < v.verticalDisplayEnd() - v.verticalDisplayStart()) v.beginRaster(g_raster);
        v.horizontalBlank();
    }
}

// 垂直表示期間の始まりから次の始まりの手前まで (Machine が呼ぶのと同じ順)
void field(x68k::Video& v) {
    begin(v);
    rasters(v, v.verticalTotal());
}

// 列 0 の、0 になった行の数と、0 の行が上から続いているか
int zeroRows(const x68k::Video& v) {
    int n = 0;
    while (n < 512 && v.gvramWord((uint32_t)n * 512) == 0) n++;
    for (int y = n; y < 512; y++)
        if (v.gvramWord((uint32_t)y * 512) == 0) return -1;
    return n;
}

// bit1 の変わり方と、途中の書き込み (T1、T3、T6)
void testFastClear() {
    printf("fast clear\n");
    x68k::Video& v = g_video;
    v.reset(); // 31kHz、768x512
    const uint16_t kFill = 0xa5c3;
    auto start = [&] {
        fill(v, 0x0315, kFill);
        crtc(v, 21, 0x000f);
        v.crtcWrite(0x481, 0x02);
    };
    // T1: 書いた直後は 0 のまま。次の V-DISP の始まりで 1、その次で 0
    start();
    CHECK_EQ(fc(v), 0x00);
    rasters(v, 300); // 始まるまでのラスタでは消えない
    CHECK_EQ(all(v, kFill), true);
    begin(v);
    CHECK_EQ(fc(v), 0x02);
    CHECK_EQ(all(v, kFill), true); // V-DISP の始まりでは、まだ 1 行も消えていない
    // T2T: 1 ラスタに 1 行ずつ、上から
    for (int n = 1; n <= 512; n++) {
        rasters(v, 1);
        if (n < 4 || n == 257 || n >= 511) CHECK_EQ(zeroRows(v), n);
    }
    CHECK_EQ(all(v, 0), true);
    rasters(v, 56);
    CHECK_EQ(fc(v), 0x02); // 帰線期間が終わるまで 1
    begin(v);
    CHECK_EQ(fc(v), 0x00);
    // 要求しなければ、もう消えない
    fill(v, 0x0315, kFill);
    field(v);
    field(v);
    CHECK_EQ(all(v, kFill), true);

    // T3 off_pending、on_dm_off_75%: 始まる前に 0 を書いても消える
    start();
    v.crtcWrite(0x481, 0x00);
    CHECK_EQ(fc(v), 0x00);
    begin(v);
    CHECK_EQ(fc(v), 0x02);
    rasters(v, 568);
    CHECK_EQ(all(v, 0), true);
    begin(v);
    CHECK_EQ(fc(v), 0x00);

    // T3 off_25%、off_75%、off_25%_on: 途中で 0 を書いても (続けて 1 を書いても) 最後まで消え、延びない
    for (int at : {128, 384})
        for (bool on : {false, true}) {
            start();
            begin(v);
            rasters(v, at);
            v.crtcWrite(0x481, 0x00);
            CHECK_EQ(fc(v), 0x02);
            if (on) v.crtcWrite(0x481, 0x02);
            CHECK_EQ(fc(v), 0x02);
            rasters(v, 568 - at);
            CHECK_EQ(all(v, 0), true);
            begin(v);
            CHECK_EQ(fc(v), 0x00);
            fill(v, 0x0315, kFill);
            field(v);
            CHECK_EQ(all(v, kFill), true);
        }

    // T3 on_50%: 途中で上の 8 行を書き戻して 1 を書いても、やり直さない (rows=n0-7,z8-511)
    start();
    begin(v);
    rasters(v, 256);
    for (uint32_t y = 0; y < 8; y++) v.gvramWrite(y * 1024 + 1, 0xff);
    v.crtcWrite(0x481, 0x02);
    rasters(v, 312);
    for (uint32_t y = 0; y < 512; y++) CHECK_EQ(v.gvramWord(y * 512) != 0, y < 8);
    begin(v);
    CHECK_EQ(fc(v), 0x00);
    field(v);
    CHECK_EQ(fc(v), 0x00);
    CHECK_EQ(v.gvramWord(0) != 0, true);

    // T3 on_pending: 始まる前に 2 回書いても 1 回だけ
    start();
    v.crtcWrite(0x481, 0x02);
    field(v);
    begin(v);
    CHECK_EQ(fc(v), 0x00);
    field(v);
    CHECK_EQ(fc(v), 0x00);

    // T3 end_off、end_on: 終わった直後の 0 は何もしない。1 は次の V-DISP の始まりからもう一度消す
    start();
    field(v);
    begin(v);
    v.crtcWrite(0x481, 0x00);
    CHECK_EQ(fc(v), 0x00);
    field(v);
    CHECK_EQ(fc(v), 0x00);
    start();
    field(v);
    begin(v);
    start();
    CHECK_EQ(fc(v), 0x00);
    rasters(v, 568);
    CHECK_EQ(all(v, kFill), true);
    field(v);
    CHECK_EQ(fc(v), 0x02);
    CHECK_EQ(all(v, 0), true);
    begin(v);
    CHECK_EQ(fc(v), 0x00);

    // T6: 終わるたびに 1 を書き続けると、278 フレームで 139 回
    int clears = 0;
    for (int f = 0; f < 278; f++) {
        if (!fc(v)) v.crtcWrite(0x481, 0x02);
        begin(v);
        if (fc(v)) clears++;
    }
    CHECK_EQ(clears, 139);
    while (fc(v)) begin(v);

    // ラスタコピーのビット (bit3) は書いた値が読め、高速クリアと同時に動く
    start();
    v.crtcWrite(0x481, 0x08);
    CHECK_EQ(v.crtcRead(0x481), 0x08);
    begin(v);
    CHECK_EQ(v.crtcRead(0x481), 0x0a);
    crtc(v, 22, 0x0001);
    v.tvramWrite(0, 0x5a);
    rasters(v, 1);
    CHECK_EQ(v.tvramRead(512), 0x5a);
    CHECK_EQ(zeroRows(v), 1);
    begin(v);
    CHECK_EQ(v.crtcRead(0x481), 0x08);
    v.crtcWrite(0x481, 0x00);

    // T4: CP の 1 のビットの 4 ビットずつが消える。色数によらない。0 なら何も消えないが、bit1 は 1 になる
    for (uint16_t r20 : {0x0015, 0x0115, 0x0315})
        for (uint16_t cp = 0; cp < 16; cp++) {
            uint16_t left = 0xffff;
            for (int n = 0; n < 4; n++)
                if (cp >> n & 1) left = (uint16_t)(left & ~(0xf << 4 * n));
            fill(v, r20, 0xffff);
            crtc(v, 21, cp);
            v.crtcWrite(0x481, 0x02);
            field(v);
            CHECK_EQ(fc(v), 0x02);
            CHECK_EQ(all(v, left), true);
            begin(v);
            CHECK_EQ(fc(v), 0x00);
        }

    // T2U (m=6): 31kHz の 256 ラインは 2 ラスタで 1 行
    crtc(v, 21, 0x000f);
    fill(v, 0x0310, kFill);
    v.crtcWrite(0x481, 0x02);
    begin(v);
    for (int n = 1; n <= 512; n++) {
        rasters(v, 1);
        if (n < 5 || n > 508) CHECK_EQ(zeroRows(v), (n + 1) / 2);
    }
    rasters(v, 56);
    CHECK_EQ(zeroRows(v), 256);
    begin(v);
    // T2T (m=7): 15kHz の 256 ラインは 1 ラスタで 1 行
    fill(v, 0x0300, kFill);
    v.crtcWrite(0x481, 0x02);
    begin(v);
    rasters(v, 100);
    CHECK_EQ(zeroRows(v), 100);
    begin(v);
    CHECK_EQ(fc(v), 0x00);

    // インタレース (31kHz の 1024 ライン、15kHz の 512 ライン) は垂直表示期間 2 回分 (Inside X68000 の PDF 207 ページ。
    // 実機では測っていない)
    for (uint16_t r20 : {0x0319, 0x0305}) {
        fill(v, r20, kFill);
        crtc(v, 7, 0x0028 + 256);
        v.crtcWrite(0x481, 0x02);
        field(v);
        CHECK_EQ(all(v, 0), false);
        CHECK_EQ(fc(v), 0x02);
        field(v);
        CHECK_EQ(fc(v), 0x02);
        CHECK_EQ(all(v, 0), true);
        begin(v);
        CHECK_EQ(fc(v), 0x00);
    }
}

uint16_t word(const x68k::Video& v, int x, int y) { return v.gvramWord((uint32_t)(y * 512 + x)); }

// 消す範囲 (T5。R12 = 400、R13 = 300 の値は測定と同じ): 表示の大きさ、スクロールの位置、実画面 1024x1024
void testFastClearArea() {
    printf("fast clear area\n");
    x68k::Video& v = g_video;
    v.reset();
    // 256x256 の表示 (31kHz、256 ドット、256 ラインの 2 度読み): 水平 R02..R03 が 32 文字、垂直 R06..R07 が 512 ラスタ
    crtc(v, 2, 0x000a);
    crtc(v, 3, 0x002a);
    crtc(v, 6, 0x0028);
    crtc(v, 7, 0x0228);
    fill(v, 0x0010, 0xffff);
    crtc(v, 21, 0x0001);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 0, 0), 0xfff0);
    CHECK_EQ(word(v, 255, 255), 0xfff0);
    CHECK_EQ(word(v, 256, 0), 0xffff); // 表示の外は残る
    CHECK_EQ(word(v, 0, 256), 0xffff);
    CHECK_EQ(word(v, 300, 300), 0xffff);
    begin(v);
    CHECK_EQ(fc(v), 0x00);

    // スクロール: 位置はページ 0 の R12 / R13 から。(400, 300) にすると、消えるのは x = 400..511 と 0..143、
    // y = 300..511 と 0..43。ほかのページを選んでも、ページ 0 のスクロールを使う (ページ 1 の R14 / R15 は関係しない)
    fill(v, 0x0010, 0xffff);
    crtc(v, 12, 400);
    crtc(v, 13, 300);
    crtc(v, 14, 0x0010);
    crtc(v, 15, 0x0020);
    crtc(v, 21, 0x0002);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 400, 300), 0xff0f);
    CHECK_EQ(word(v, 511, 511), 0xff0f);
    CHECK_EQ(word(v, 0, 0), 0xff0f);
    CHECK_EQ(word(v, 143, 43), 0xff0f);
    CHECK_EQ(word(v, 144, 43), 0xffff);
    CHECK_EQ(word(v, 143, 44), 0xffff);
    CHECK_EQ(word(v, 399, 300), 0xffff);
    CHECK_EQ(word(v, 400, 299), 0xffff);
    begin(v);
    // X のスクロールの bit0 は見ない: 7 は 6 から (実機で未確認)
    fill(v, 0x0010, 0xffff);
    crtc(v, 12, 7);
    crtc(v, 13, 0);
    crtc(v, 21, 0x0001);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 5, 0), 0xffff);
    CHECK_EQ(word(v, 6, 0), 0xfff0);
    CHECK_EQ(word(v, 261, 0), 0xfff0);
    CHECK_EQ(word(v, 262, 0), 0xffff);
    begin(v);

    // 実画面 1024x1024、768x512 の表示 (リセットのあとの CRTC の値)。走査のラインは上半分なので、ページ 0 と 1 の
    // 全体が消える。CP は 0 でも消える
    v.reset();
    fill(v, 0x0416, 0xffff);
    crtc(v, 21, 0x0000);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 5, 5), 0xff00);
    CHECK_EQ(all(v, 0xff00), true); // 下の 2 ページ (2、3) は残る
    begin(v);
    CHECK_EQ(fc(v), 0x00);

    // 実画面 1024x1024 の Y のスクロールは R13 の下位 10 ビット。256x256 の表示で (1000, 700) にすると、
    // ライン 700..955 は下半分なので、ページ 2 と 3 の y = 188..443、x = 488..511 と 0..231 が消える
    crtc(v, 2, 0x000a);
    crtc(v, 3, 0x002a);
    fill(v, 0x0410, 0xffff);
    crtc(v, 12, 1000);
    crtc(v, 13, 700);
    crtc(v, 21, 0x0001);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 488, 188), 0x00ff);
    CHECK_EQ(word(v, 231, 443), 0x00ff);
    CHECK_EQ(word(v, 232, 188), 0xffff);
    CHECK_EQ(word(v, 487, 188), 0xffff);
    CHECK_EQ(word(v, 488, 187), 0xffff);
    CHECK_EQ(word(v, 488, 444), 0xffff);
    begin(v);
    // 上半分と下半分にまたがる: Y = 496 から 256 ライン。ページ 0 と 1 の y = 496..511、ページ 2 と 3 の y = 0..239
    fill(v, 0x0410, 0xffff);
    crtc(v, 12, 0);
    crtc(v, 13, 496);
    v.crtcWrite(0x481, 0x02);
    field(v);
    CHECK_EQ(word(v, 0, 495), 0xffff);
    CHECK_EQ(word(v, 0, 496), 0xff00);
    CHECK_EQ(word(v, 255, 511), 0xff00);
    CHECK_EQ(word(v, 0, 0), 0x00ff);
    CHECK_EQ(word(v, 255, 239), 0x00ff);
    CHECK_EQ(word(v, 0, 240), 0xffff);
    CHECK_EQ(word(v, 256, 0), 0xffff);
    begin(v);

    // 実画面 1024x1024 で、表示の高さが 512 ラインを超える場合。31kHz の 1024 ラインのインタレース (R20 = $0519) で、
    // R06..R07 が 300 ラスタなので 600 ライン、幅は 64 文字で 512 ドット。Y は R13 = $0B54 の下位 10 ビットで 852。
    // ライン 852..1023 (下半分。ページ 2 と 3 の y = 340..511) と 0..427 (上半分。ページ 0 と 1 の y = 0..427) が消える。
    // CP (R21 = $000D) は見ない
    crtc(v, 2, 0x001c);
    crtc(v, 3, 0x005c);
    crtc(v, 6, 0x0028);
    crtc(v, 7, 0x0028 + 300);
    fill(v, 0x0519, 0xffff);
    crtc(v, 12, 0);
    crtc(v, 13, 0x0b54);
    crtc(v, 21, 0x000d);
    v.crtcWrite(0x481, 0x02);
    field(v);
    field(v); // インタレースなので 2 回分
    CHECK_EQ(word(v, 0, 0), 0xff00);
    CHECK_EQ(word(v, 511, 339), 0xff00);
    CHECK_EQ(word(v, 0, 340), 0x0000);
    CHECK_EQ(word(v, 511, 427), 0x0000);
    CHECK_EQ(word(v, 0, 428), 0x00ff);
    CHECK_EQ(word(v, 511, 511), 0x00ff);
    begin(v);
}

// ラスタを描いてから消すまでの間にレジスタを変えても、描いたときの位置、幅、ビットを消す。変えた値は次のラスタから (実機で未確認)
void testFastClearLatch() {
    printf("fast clear: registers changed after the line was drawn\n");
    x68k::Video& v = g_video;
    const uint16_t writes[][2] = {{2, 0x0030}, {3, 0x0020}, {6, 0x0014}, {7, 0x0030}, {12, 0x0100}, {13, 0x0064},
                                  {20, 0x0310}, {20, 0x0319}, {20, 0x0715}, {21, 0x0002}};
    for (const auto& w : writes) {
        v.reset();
        crtc(v, 2, 0x000a);
        crtc(v, 3, 0x002a); // 256 ドット
        fill(v, 0x0315, 0xffff);
        crtc(v, 21, 0x0005);
        v.crtcWrite(0x481, 0x02);
        begin(v);
        rasters(v, 7);
        v.beginRaster(7);
        const uint16_t before = v.reg(w[0]);
        crtc(v, w[0], w[1]);
        v.horizontalBlank();
        crtc(v, w[0], before);
        v.horizontalBlank(); // 描いていないので、消さない
        int wrong = 0;
        for (int y = 0; y < 512; y++)
            for (int x = 0; x < 512; x++) wrong += word(v, x, y) != (y < 8 && x < 256 ? 0xf0f0 : 0xffff);
        if (wrong) printf("  R%02d = $%04x\n", w[0], w[1]);
        CHECK_EQ(wrong, 0);
        begin(v);
    }
}

void testPalette65536() {
    printf("palette tables of the 65536 color mode\n");
    x68k::Video& v = g_video;
    v.reset();
    // CL = $E82000 + PL x 2 - (PL & 1)、CH = $E82002 + PH x 2 - (PH & 1)
    palette(v, 0, 0x1234); // $E82000 = PL $00、$E82001 = PL $01
    palette(v, 1, 0x5678); // $E82002 = PH $00、$E82003 = PH $01
    palette(v, 2, 0x9abc); // $E82004 = PL $02、$E82005 = PL $03
    palette(v, 254, 0xa1b2); // $E821FC = PL $FE、$E821FD = PL $FF
    palette(v, 255, 0xc3d4); // $E821FE = PH $FE、$E821FF = PH $FF
    CHECK_EQ(v.color64kLow()[0x00], 0x12);
    CHECK_EQ(v.color64kLow()[0x01], 0x34);
    CHECK_EQ(v.color64kHigh()[0x00], 0x5600);
    CHECK_EQ(v.color64kHigh()[0x01], 0x7800);
    CHECK_EQ(v.color64kLow()[0x02], 0x9a);
    CHECK_EQ(v.color64kLow()[0x03], 0xbc);
    CHECK_EQ(v.color64kLow()[0xfe], 0xa1);
    CHECK_EQ(v.color64kLow()[0xff], 0xb2);
    CHECK_EQ(v.color64kHigh()[0xfe], 0xc300);
    CHECK_EQ(v.color64kHigh()[0xff], 0xd400);
    CHECK_EQ(v.color64kHigh()[0x02], 0x0000); // 書いていない所はそのまま
    // ワードとしての値と XRGB
    CHECK_EQ(v.paletteColors()[1], 0x5678);
    CHECK_EQ(v.paletteXrgb()[1], x68k::paletteToRgb(0x5678));
    CHECK_EQ(v.paletteRead(0x1fe), 0xc3);

    // ワード 2k と 2k+1 を (2k << 8) | (2k+1) にすると、画素の値がそのまま色になる
    for (int k = 0; k < 128; k++) {
        palette(v, 2 * k, (uint16_t)((2 * k) << 8 | (2 * k + 1)));
        palette(v, 2 * k + 1, (uint16_t)((2 * k) << 8 | (2 * k + 1)));
    }
    int wrong = 0;
    for (int i = 0; i < 256; i++)
        if (v.color64kHigh()[i] != (i << 8) || v.color64kLow()[i] != i) wrong++;
    CHECK_EQ(wrong, 0);

    // テキストパレット ($E82200-) は 65536 色の表に関係しない
    palette(v, 256, 0xffff);
    palette(v, 257, 0xffff);
    CHECK_EQ(v.color64kLow()[0], 0x00);
    CHECK_EQ(v.color64kHigh()[0], 0x0000);
    CHECK_EQ(v.paletteColors()[256], 0xffff);
}

} // namespace

int main() {
    testFastClear();
    testFastClearArea();
    testFastClearLatch();
    testPalette65536();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
