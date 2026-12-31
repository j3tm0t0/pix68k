// ZDOT.X: BG のパターンのドットが 0 で、色の上位 4 ビット (ブロック) が 0 でない所が、ほかの画面とどう重なるかを見るプログラム。
//   ZDOT [R1 の上位バイト (16 進、既定 06)] [表示する秒数 (既定 40)] [BG (1 = BG0、2 = BG1、3 = 両方。既定 3)]
//        [R2 (16 進、既定 6F)] [色 (0 = 下のとおり、1 = z と y の色を $0000、2 = テキストパレット 0 を灰色、
//        3 = z の色だけ $0000、テキストパレット 0 を灰色、4 = z の色だけ $0000、
//        5 = T の色を $0000。既定 0)] [大きさ (0 = 256x256、1 = 512x512。既定 0)]
// 組み方 (elf2x68k): m68k-xelf-gcc -m68000 -O2 -Wall zdot.c -o ZDOT.X
// 256x256 (31kHz)、16 色、BG0 と BG1 (8x8 ドットのパターン)。512x512 では BG は 16x16 ドットで、BG0 だけが出る
// (BG1 の表示のビットは、指定のとおりに書く)。Human68k の上で動かす。ディスクには書かない。
// 40x40 ドット (512x512 では 48x48) の四角が 12 個出る。名前は、その四角に置いてあるもの (見えている色が手前):
//   z BG0 のドット 0、ブロック 2 = 黄    b BG1 のドット 1 = 緑    y BG1 のドット 0、ブロック 5 = 水色
//   P1、P2 スプライトのドット 1 (優先度 1 = BG の後ろ、2 = BG0 と BG1 の間) = 紫
//   Q2、Q3 スプライトのドット 0、ブロック 6 (優先度 2、3) = 白    G グラフィック = 青    T テキスト = 赤
// 上の段から z、y、z+b、z+y / z+P1、y+P1、y+P2、z+Q3 / y+Q2、z+G、y+G、z+T+G。
// R2 の上位バイトを 0 でない値にすると、半透明 (1D6F など) と特殊プライオリティ (146F) も見られる。そのときの G は、
// 領域に入る色コード 3 で描く (出る色は色コード 2 の青。灰色がかった緑が出たら、色コード 3 のまま)。
// R2 でテキストを消すと、名前も消える (四角の並びは同じ)。
// 標準出力には、書いた値と読み戻した値を出す。終わるときに画面モード、パレット、スプライトのメモリを戻す
// (グラフィック VRAM は消える)。
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <x68k/dos.h>
#include <x68k/iocs.h>

#define W16(a) (*(volatile uint16_t*)(a))
#define TPAL 0xe82200
#define GPAL 0xe82000
#define BGCTL 0xeb0808
#define PCG 0xeb8000
#define BGMAP0 0xebc000
#define BGMAP1 0xebe000

enum { Z0 = 1, B1 = 2, Y1 = 4, P1 = 8, P2 = 16, Q2 = 32, Q3 = 64, G = 128, T = 256 };
static const struct { const char* name; int what; } tiles[12] = {
    {"z", Z0},       {"y", Y1},       {"z+b", Z0 | B1}, {"z+y", Z0 | Y1},
    {"z+P1", Z0 | P1}, {"y+P1", Y1 | P1}, {"y+P2", Y1 | P2}, {"z+Q3", Z0 | Q3},
    {"y+Q2", Y1 | Q2}, {"z+G", Z0 | G}, {"y+G", Y1 | G},   {"z+T+G", Z0 | T | G},
};
static uint16_t savedTpal[256], savedGpal[256], savedSpr[0x200], savedPcg[0x4000], savedCtl[5], savedScroll[4];

static void label(int x, int y, const char* s) {
    _iocs_b_locate(x, y);
    _iocs_b_print(s);
}

// 四角を描くプレーン 2 を消す (_CRTMOD はプレーン 0 と 1 しか消さない)
static void clearText(void) {
    for (uint32_t a = 0xe40000; a < 0xe60000; a += 2) W16(a) = 0;
}

int main(int argc, char** argv) {
    unsigned ranks = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 16) & 0x3f : 0x06;
    int sec = argc > 2 ? atoi(argv[2]) : 40;
    if (sec < 1 || sec > 600) sec = 40;
    const int bgs = argc > 3 ? atoi(argv[3]) & 3 : 3;
    const uint16_t r2 = argc > 4 ? (uint16_t)strtoul(argv[4], NULL, 16) & 0x7fff : 0x6f;
    const int pal = argc > 5 ? atoi(argv[5]) : 0;
    const int wide = argc > 6 && atoi(argv[6]) == 1;
    const int cell = wide ? 16 : 8, side = wide ? 48 : 40, cells = side / cell, step = (side - 16) / 2;
    int used = _iocs_tgusemd(0, -1);
    if (used == 1 || used == 2) {
        printf("ZDOT: graphic screen is in use\n");
        return 1;
    }
    const uint16_t r1 = (uint16_t)(ranks << 8 | 0xe4);
    printf("ZDOT R1=$%04X BG=%d R2=$%04X C=%d %d sec\n", r1, bgs, r2, pal, sec);
    fflush(stdout);

    _iocs_tgusemd(0, 2);
    const int oldMode = _iocs_crtmod(-1);
    const int fnk = _dos_c_fnkmod(-1);
    const int ssp = _iocs_b_super(0);
    int i, x, y, t;
    for (i = 0; i < 256; i++) savedTpal[i] = W16(TPAL + i * 2), savedGpal[i] = W16(GPAL + i * 2);

    _iocs_crtmod(wide ? 4 : 6);
    _iocs_os_curof();
    W16(0xe82600) = 0; // 描いている間は何も出さない
    for (i = 0; i < 5; i++) savedCtl[i] = W16(BGCTL + i * 2);
    for (i = 0; i < 4; i++) savedScroll[i] = W16(BGCTL - 8 + i * 2); // BG0 と BG1 のスクロール
    W16(BGCTL) = 0;
    for (i = 0; i < 0x200; i++) savedSpr[i] = W16(0xeb0000 + i * 2), W16(0xeb0000 + i * 2) = 0;
    for (i = 0; i < 0x4000; i++) savedPcg[i] = W16(PCG + i * 2), W16(PCG + i * 2) = 0;

    W16(0xe80028) = W16(0xe80028) & 0x00ff; // R20: 実画面 512x512、16 色
    W16(0xe82400) = 0;
    for (i = 0; i < 4; i++) W16(0xe80018 + i * 4) = 0, W16(0xe8001a + i * 4) = 0; // R12-R19
    for (i = 0; i < 4 * 512 * 512; i++) W16(0xc00000 + i * 2) = 0; // 16 色の 4 ページ

    clearText();
    // パレット (GGGGGRRRRRBBBBBI)
    for (i = 0; i < 256; i++) W16(TPAL + i * 2) = 0;
    for (i = 0; i < 16; i++) W16(GPAL + i * 2) = 0;
    for (i = 1; i < 4; i++) W16(TPAL + i * 2) = 0xffff; // ラベル: 白
    W16(TPAL + 4 * 2) = 0x07c0;    // T: 赤
    W16(TPAL + 0x20 * 2) = 0xffc0; // z: 黄
    W16(TPAL + 0x41 * 2) = 0xf800; // b: 緑
    W16(TPAL + 0x50 * 2) = 0xf83e; // y: 水色
    if (pal == 1 || pal >= 3) W16(TPAL + 0x20 * 2) = 0;
    if (pal == 1) W16(TPAL + 0x50 * 2) = 0;
    if (pal == 2 || pal == 3) W16(TPAL) = 0x4210;
    if (pal == 5) W16(TPAL + 4 * 2) = 0;
    W16(TPAL + 0x31 * 2) = 0x07fe; // P: 紫
    W16(TPAL + 0x60 * 2) = 0xfffe; // Q: 白
    W16(GPAL + 1 * 2) = 0x003e;    // G: 青
    W16(GPAL + 2 * 2) = 0x003e;
    W16(GPAL + 3 * 2) = 0x8210;
    const uint16_t dot = r2 & 0x7f00 ? 3 : 1;

    // 8x8 のパターン: 0 は全部 0、1 は全部 1。スプライト (16x16) のパターン 1 は 8x8 の 4〜7 で全部 1、2 は 8〜11 で全部 0
    // (16x16 の BG のパターン 0 は 8x8 の 0〜3 なので、512x512 では 1 を書かない)
    for (i = 0; i < 16 && !wide; i++) W16(PCG + 32 + i * 2) = 0x1111;
    for (i = 0; i < 64; i++) W16(PCG + 128 + i * 2) = 0x1111;

    char title[40];
    snprintf(title, sizeof title, "R1=%04X BG=%d R2=%X C=%d%s", r1, bgs, r2, pal, wide ? " 512" : "");
    label(2, 0, title);
    int spr = 0;
    for (t = 0; t < 12; t++) {
        const int px = (t & 3) * (wide ? 128 : 64) + (wide ? 32 : 16), py = (t >> 2) * (wide ? 160 : 80) + (wide ? 64 : 32), what = tiles[t].what;
        label(px / 8 - 1, py / 16 - 1, tiles[t].name);
        for (y = 0; y < cells; y++)
            for (x = 0; x < cells; x++) {
                const int at = ((py / cell + y) * 64 + px / cell + x) * 2;
                if (what & Z0) W16(BGMAP0 + at) = 0x0200;
                if (what & B1) W16(BGMAP1 + at) = 0x0401;
                if (what & Y1) W16(BGMAP1 + at) = 0x0500;
            }
        if (what & (P1 | P2 | Q2 | Q3)) // 16x16 の 9 枚で (重ねて) 覆う
            for (y = 0; y < 3; y++)
                for (x = 0; x < 3; x++, spr++) {
                    W16(0xeb0000 + spr * 8) = (uint16_t)(px + x * step + 16);
                    W16(0xeb0002 + spr * 8) = (uint16_t)(py + y * step + 16);
                    W16(0xeb0004 + spr * 8) = (what & (P1 | P2)) ? 0x0301 : 0x0602;
                    W16(0xeb0006 + spr * 8) = (what & P1) ? 1 : (what & (P2 | Q2)) ? 2 : 3;
                }
        if (what & T)
            for (y = 0; y < side; y++)
                for (x = 0; x < side / 8; x++) *(volatile uint8_t*)(0xe40000 + (py + y) * 128 + px / 8 + x) = 0xff;
        if (what & G)
            for (y = 0; y < side; y++)
                for (x = 0; x < side; x++) W16(0xc00000 + ((py + y) * 512 + px + x) * 2) = dot;
    }
    // スプライト画面: 256 ドット。位置は _CRTMOD が入れた値のまま
    for (i = -4; i < 0; i++) W16(BGCTL + i * 2) = 0; // BG のスクロール
    // BG0 のデータは $EBC000、BG1 は $EBE000
    W16(BGCTL) = (uint16_t)(0x0210 | (bgs & 1) | (bgs & 2 ? 8 : 0));
    W16(0xe82500) = r1;
    W16(0xe82600) = r2;
    const uint16_t r0r = W16(0xe82400), r1r = W16(0xe82500), r2r = W16(0xe82600), r20 = W16(0xe80028), bg = W16(BGCTL);
    const uint16_t pos[3] = {W16(BGCTL + 4), W16(BGCTL + 6), W16(BGCTL + 8)};

    const unsigned start = (unsigned)_iocs_ontime().sec;
    for (;;) {
        int now = _iocs_ontime().sec - (int)start; // 1/100 秒。0 時をまたぐと戻る
        if (now < 0) now += 8640000;
        if (now >= sec * 100) break;
    }

    // 元に戻す
    W16(0xe82600) = 0;
    W16(BGCTL) = 0;
    for (i = 0; i < 0x200; i++) W16(0xeb0000 + i * 2) = savedSpr[i];
    for (i = 0; i < 0x4000; i++) W16(PCG + i * 2) = savedPcg[i];
    for (i = 0; i < 4 * 512 * 512; i++) W16(0xc00000 + i * 2) = 0; // 16 色の 4 ページ
    for (i = 1; i < 5; i++) W16(BGCTL + i * 2) = savedCtl[i];
    for (i = 0; i < 4; i++) W16(BGCTL - 8 + i * 2) = savedScroll[i];
    W16(BGCTL) = savedCtl[0];
    clearText();
    _iocs_crtmod(oldMode);
    for (i = 0; i < 256; i++) W16(TPAL + i * 2) = savedTpal[i], W16(GPAL + i * 2) = savedGpal[i];
    _iocs_os_curon();
    if (ssp > 0) _iocs_b_super(ssp);
    _iocs_tgusemd(0, 3);
    _dos_c_fnkmod(fnk);
    printf("ZDOT R0=$%04X R1=$%04X R2=$%04X R20=$%04X BG=$%04X POS=%04X,%04X,%04X %s\n", r0r, r1r, r2r, r20, bg, pos[0], pos[1], pos[2],
           r1r == r1 ? "done" : "R1 MISMATCH");
    return 0;
}
