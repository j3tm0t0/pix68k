// 作り方と使い方は busymeas.sh、実機の結果は docs/x68030.md の「OPM の BUSY と読み書きの時間」。
// BUSYMEAS.X: OPM (YM2151) に書いたあと、ステータスの BUSY (bit7) がいつ立ち、いつ消えるかを測る (Human68k、68000 以上)。
// 使っていないレジスタ $02 に 0 を書くだけなので、音は鳴らない。結果は 1 画面に出して止まる (写真に撮る)。
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#define KS 17
#define NR 128
asm(".text\n.globl _start\n_start: bsr.w cmain\n .short 0xff00\n .even\n"
".globl dosPrint\ndosPrint: move.l 4(%sp),-(%sp)\n .short 0xff09\n addq.l #4,%sp\n rts\n"
".globl dosCreate\ndosCreate: move.w #0x20,-(%sp)\n move.l 6(%sp),-(%sp)\n .short 0xff3c\n addq.l #6,%sp\n rts\n"
".globl dosWrite\ndosWrite: move.l 12(%sp),-(%sp)\n move.l 12(%sp),-(%sp)\n move.w 14(%sp),-(%sp)\n .short 0xff40\n lea 10(%sp),%sp\n rts\n"
".globl dosClose\ndosClose: move.w 6(%sp),-(%sp)\n .short 0xff3e\n addq.l #2,%sp\n rts\n"
".globl super\nsuper: move.l %a1,-(%sp)\n sub.l %a1,%a1\n moveq #0xffffff81,%d0\n trap #15\n move.l (%sp)+,%a1\n rts\n"
".globl ontime\nontime: move.l %d1,-(%sp)\n moveq #0x7f,%d0\n trap #15\n move.l (%sp)+,%d1\n rts\n"
// 静かになるまで待ってから、番地 d1 を選び、また待つ
"quiet: moveq #60,%d2\n1: tst.b (%a1)\n bmi.s quiet\n dbra %d2,1b\n rts\n"
// k 個の NOP をはさんで、書いて 1 回読む。戻り値は読んだ値
".macro ONE k\n.globl one\\k\none\\k: move.l %d2,-(%sp)\n movea.l #0xe90001,%a0\n movea.l #0xe90003,%a1\n bsr quiet\n move.b #2,(%a0)\n bsr quiet\n"
" move.w %sr,-(%sp)\n ori.w #0x700,%sr\n moveq #0,%d0\n moveq #0,%d1\n move.b %d1,(%a1)\n .rept \\k\n nop\n .endr\n move.b (%a1),%d0\n move.w (%sp)+,%sr\n move.l (%sp)+,%d2\n rts\n"
// 時間を測るもの (n 回)。待たずに続けて書いて読む
".globl tim\\k\ntim\\k: move.l 4(%sp),%d1\n movea.l #0xe90003,%a1\n moveq #0,%d0\n1: move.b %d0,(%a1)\n .rept \\k\n nop\n .endr\n tst.b (%a1)\n subq.l #1,%d1\n bne 1b\n rts\n.endm\n"
" .irp k,0,1,2,3,4,5,6,7,8,10,12,14,16,20,24,28,32\n ONE \\k\n .endr\n"
".globl timLoop\ntimLoop: move.l 4(%sp),%d1\n1: subq.l #1,%d1\n bne.s 1b\n rts\n"
".globl timRead\ntimRead: move.l 4(%sp),%d1\n movea.l #0xe90003,%a1\n1: tst.b (%a1)\n subq.l #1,%d1\n bne.s 1b\n rts\n"
".globl timBurst\ntimBurst: move.l 4(%sp),%d1\n movea.l #0xe90003,%a1\n1: move.l 8(%sp),%a0\n .rept 128\n move.b (%a1),(%a0)+\n .endr\n subq.l #1,%d1\n bne 1b\n rts\n"
// 書いた直後から 128 回続けて読む。d: 0 = データを書く、1 = 番地だけ書く
".globl burst\nburst: move.l %d2,-(%sp)\n movea.l #0xe90001,%a0\n movea.l #0xe90003,%a1\n bsr quiet\n move.b #2,(%a0)\n bsr quiet\n move.l 8(%sp),%a0\n tst.l 12(%sp)\n bne.w 2f\n"
" move.w %sr,-(%sp)\n ori.w #0x700,%sr\n moveq #0,%d0\n move.b %d0,(%a1)\n .rept 128\n move.b (%a1),(%a0)+\n .endr\n move.w (%sp)+,%sr\n move.l (%sp)+,%d2\n rts\n"
"2: move.l %a2,-(%sp)\n movea.l #0xe90001,%a2\n move.w %sr,-(%sp)\n ori.w #0x700,%sr\n moveq #2,%d0\n move.b %d0,(%a2)\n .rept 128\n move.b (%a1),(%a0)+\n .endr\n move.w (%sp)+,%sr\n move.l (%sp)+,%a2\n move.l (%sp)+,%d2\n rts\n"
// X68030 用のソフトにある書き方: 書いた直後に読んで、立っていれば書き直す。戻り値は書いた回数 (上限 1000)
".globl again\nagain: move.l %d2,-(%sp)\n movea.l #0xe90001,%a0\n movea.l #0xe90003,%a1\n bsr quiet\n move.b #2,(%a0)\n bsr quiet\n lea zero(%pc),%a0\n moveq #0,%d0\n"
"1: tst.b (%a1)\n bmi.s 1b\n addq.l #1,%d0\n cmpi.l #1000,%d0\n beq.s 3f\n move.b (%a0),(%a1)\n tst.b (%a1)\n bmi.s 1b\n3: move.l (%sp)+,%d2\n rts\nzero: .short 0\n .even\n");
void dosPrint(const char*); int dosCreate(const char*); int dosWrite(int, const void*, int); void dosClose(int);
void super(void); u32 ontime(void); void burst(u8*, int); u32 again(void);
void timLoop(u32), timRead(u32), timBurst(u32, u8*);
#define D(k) u32 one##k(void); void tim##k(u32);
D(0)D(1)D(2)D(3)D(4)D(5)D(6)D(7)D(8)D(10)D(12)D(14)D(16)D(20)D(24)D(28)D(32)
static char out[12000]; static int outN; static u8 buf[NR]; static u16 rise[NR + 1], fall[NR + 1];
static void ch(char c) { if (outN < (int)sizeof out - 1) out[outN++] = c; }
static int shown;
static void str(const char* s) { while (*s) ch(*s++); }
static void num(u32 v, int w) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (w-- > n) ch(' '); while (n) ch(t[--n]); }
static void nl(void) { ch('\r'); ch('\n'); out[outN] = 0; dosPrint(out + shown); shown = outN; }
static u32 sync(void) { u32 a = ontime(), b; while ((b = ontime()) == a) {} return b; }
// 1 回あたりのナノ秒 (約 0.4 秒動かす)
static u32 ns(void (*f)(u32)) {
    u32 n = 2000; for (;;) { u32 t = sync(); f(n); t = ontime() - t; if (t >= 40) return t * 10000 / (n / 1000); n *= t < 4 ? 8 : 2; } }
static u32 nsBurst(void) { u32 n = 2500, t = sync(); timBurst(n, buf); t = ontime() - t; return t * 10000 / (n * NR / 1000); }
static void runs(const char* name, int mode) {
    int i, j; for (i = 0; i <= NR; i++) rise[i] = fall[i] = 0;
    for (i = 0; i < 300; i++) { burst(buf, mode); int r = NR, f = NR; for (j = 0; j < NR; j++) if (buf[j] & 0x80) { r = j; break; }
        for (j = r; j < NR; j++) if (!(buf[j] & 0x80)) { f = j; break; } rise[r]++; fall[f]++; }
    str(name); str(" first busy read no.:"); for (i = 0; i <= NR; i++) if (rise[i]) { ch(' '); if (i == NR) str("never"); else num((u32)i, 0); ch('x'); num(rise[i], 0); } nl();
    str(name); str(" first clear read no.:"); for (i = 0; i <= NR; i++) if (fall[i]) { ch(' '); if (i == NR) str("never"); else num((u32)i, 0); ch('x'); num(fall[i], 0); } nl(); }
void cmain(void) {
    static const u8 kk[KS] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32};
    static u32 (*const one[KS])(void) = {one0, one1, one2, one3, one4, one5, one6, one7, one8, one10, one12, one14, one16, one20, one24, one28, one32};
    static void (*const tim[KS])(u32) = {tim0, tim1, tim2, tim3, tim4, tim5, tim6, tim7, tim8, tim10, tim12, tim14, tim16, tim20, tim24, tim28, tim32};
    int i, j; super();
    dosPrint("\x1a"); str("BUSYMEAS 3  MPU type "); num(*(volatile u8*)0xcbc, 0); nl();
    u32 l = ns(timLoop); str("empty loop ns "); num(l, 0); nl();
    str("status read ns "); num(ns(timRead) - l, 0); nl();
    str("read in burst ns "); num(nsBurst(), 0); nl();
    str("write, k NOPs, read: k / ns of the whole / busy in 500"); nl();
    for (i = 0; i < KS; i++) { u32 c = 0, t = ns(tim[i]) - l; for (j = 0; j < 500; j++) c += one[i]() >> 7 & 1; num(kk[i], 3); num(t, 8); num(c, 6); if (i & 1 || i == KS - 1) nl(); else str("   |"); }
    runs("data write", 0); runs("address write", 1);
    u32 mx = 0, sum = 0; for (i = 0; i < 300; i++) { u32 a = again(); sum += a; if (a > mx) mx = a; }
    str("write again while busy: writes in 300 tries "); num(sum, 0); str(" max "); num(mx, 0); nl();
    str("END - please take a photo of this screen"); nl(); for (;;) {} }
