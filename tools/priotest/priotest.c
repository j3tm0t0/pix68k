// PRIOTEST.X: ビデオコントローラ R1 ($E82500) の優先順位が同じ値のとき、どの画面が手前に出るかを見るプログラム (#752)。
//   PRIOTEST [R1 の上位バイト (16 進、既定 01)] [表示する秒数 (既定 40)]
// 組み方 (elf2x68k): m68k-xelf-gcc -m68000 -O2 -Wall priotest.c -o PRIOTEST.X
// 512x512 (31kHz)、16 色、BG0 (16x16 ドットのパターン)。Human68k の上で動かす。ディスクには書かない。
// 画面には 80x80 ドットの四角が 12 個出る。名前は、その四角に置いてあるもの:
//   S スプライト画面 (BG) = 赤    T テキスト = 緑    G グラフィック = 青
//   Z BG のパターンのドットが 0 で、色の上位 4 ビットが 2。テキストパレット $20 (黄) が出るか、透明か
//   Y 同じことをスプライトで。上位 4 ビットは 3。テキストパレット $30 (紫) が出るか、透明か
// 上の段から S、T、G、Z / ST、SG、TG、STG / ZT、ZG、ZTG、Y。重ねた四角は、見えている色のものが手前。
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
#define BGMAP 0xebc000

enum { S = 1, T = 2, G = 4, Z = 8, Y = 16 };
static const struct { const char* name; int what; } tiles[12] = {
    {"S", S},      {"T", T},      {"G", G},           {"Z", Z},
    {"S+T", S | T}, {"S+G", S | G}, {"T+G", T | G},     {"S+T+G", S | T | G},
    {"Z+T", Z | T}, {"Z+G", Z | G}, {"Z+T+G", Z | T | G}, {"Y", Y},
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
    unsigned ranks = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 16) & 0x3f : 0x01;
    int sec = argc > 2 ? atoi(argv[2]) : 40;
    if (sec < 1 || sec > 600) sec = 40;
    int used = _iocs_tgusemd(0, -1);
    if (used == 1 || used == 2) {
        printf("PRIOTEST: graphic screen is in use\n");
        return 1;
    }
    const uint16_t r1 = (uint16_t)(ranks << 8 | 0xe4);
    printf("PRIOTEST R1=$%04X (S=%u T=%u G=%u) %d sec\n", r1, ranks >> 4 & 3, ranks >> 2 & 3, ranks & 3, sec);
    fflush(stdout);

    _iocs_tgusemd(0, 2);
    const int oldMode = _iocs_crtmod(-1);
    const int fnk = _dos_c_fnkmod(-1);
    const int ssp = _iocs_b_super(0);
    int i, x, y, t;
    for (i = 0; i < 256; i++) savedTpal[i] = W16(TPAL + i * 2), savedGpal[i] = W16(GPAL + i * 2);

    _iocs_crtmod(4);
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
    W16(TPAL + 4 * 2) = 0xf800;    // T: 緑
    W16(TPAL + 0x11 * 2) = 0x07c0; // S: 赤
    W16(TPAL + 0x20 * 2) = 0xffc0; // Z: 黄
    W16(TPAL + 0x30 * 2) = 0x07fe; // Y: 紫
    W16(GPAL + 1 * 2) = 0x003e;    // G: 青

    // パターン 0 は全部 0、パターン 1 (16x16) は全部 1
    for (i = 0; i < 64; i++) W16(PCG + 128 + i * 2) = 0x1111;

    char title[40];
    snprintf(title, sizeof title, "R1=$%04X  S=%u T=%u G=%u", r1, ranks >> 4 & 3, ranks >> 2 & 3, ranks & 3);
    label(2, 0, title);
    int spr = 0;
    for (t = 0; t < 12; t++) {
        const int px = (t & 3) * 128 + 16, py = (t >> 2) * 160 + 64, what = tiles[t].what;
        label(px / 8, py / 16 - 1, tiles[t].name);
        if (what & (S | Z))
            for (y = 0; y < 5; y++)
                for (x = 0; x < 5; x++)
                    W16(BGMAP + ((py / 16 + y) * 64 + px / 16 + x) * 2) = (what & S) ? 0x0101 : 0x0200;
        if (what & Y)
            for (y = 0; y < 5; y++)
                for (x = 0; x < 5; x++, spr++) {
                    W16(0xeb0000 + spr * 8) = (uint16_t)(px + x * 16 + 16);
                    W16(0xeb0002 + spr * 8) = (uint16_t)(py + y * 16 + 16);
                    W16(0xeb0004 + spr * 8) = 0x0300;
                    W16(0xeb0006 + spr * 8) = 3;
                }
        if (what & T)
            for (y = 0; y < 80; y++)
                for (x = 0; x < 10; x += 2) W16(0xe40000 + (py + y) * 128 + px / 8 + x) = 0xffff;
        if (what & G)
            for (y = 0; y < 80; y++)
                for (x = 0; x < 80; x++) W16(0xc00000 + ((py + y) * 512 + px + x) * 2) = 1;
    }
    // スプライト画面: BG0 だけ、位置は 512x512 (31kHz) の CRTC (R02 = $11、R06 = $28) に合わせる
    W16(BGCTL - 8) = 0;
    W16(BGCTL - 6) = 0;
    W16(BGCTL + 2) = 0x00ff;
    W16(BGCTL + 4) = 0x0015;
    W16(BGCTL + 6) = 0x0028;
    W16(BGCTL + 8) = 0x0015;
    W16(BGCTL) = 0x0201;
    W16(0xe82500) = r1;
    W16(0xe82600) = 0x006f; // スプライト、テキスト、グラフィック (512x512 の 4 面)
    const uint16_t r0r = W16(0xe82400), r1r = W16(0xe82500), r2r = W16(0xe82600), r20 = W16(0xe80028), bg = W16(BGCTL);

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
    printf("PRIOTEST R0=$%04X R1=$%04X R2=$%04X R20=$%04X BG=$%04X %s\n", r0r, r1r, r2r, r20, bg,
           r1r == r1 ? "done" : "R1 MISMATCH");
    return 0;
}
