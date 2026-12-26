// FPUMEAS.X: X68030 の 68882 (68881) の時間と、資料だけでは決めにくい結果を調べる (Human68k、68030、メモリ 4MB)。
// ビルドと使い方は fpumeas.sh。結果は画面 (時間だけ) と、実行した場所の FPUMEAS.TXT (全部。値は 16 進) に出す。
//
// - 時間: 繰り返しを約 0.3 秒ずつ動かし、空の繰り返しの分を引く。IOCS _ONTIME (1/100 秒) と、その元の MFP の Timer-C の
//   カウンタ (50us) を合わせて読む。割り込みは止めないので、その分は空の繰り返しも測る命令も同じ割合で延びる
// - FLOAT4.X などの関数: 組み込まれているときだけ、2 万回ずつ
// - 値: 例外は禁止のまま実行し、FP0 と FPSR を読む。命令は RAM に組み立てて 1 つずつ実行する。その間は割り込みを止め、
//   F ラインや FPU の例外が起きたら、ベクタの番号を記録して次へ進む
// - 定義されていない命令を実行する項目は最後にまとめ、その前までの結果をファイルに書き終えてから始める
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

asm("	.text\n"
    "	.globl _start\n"
    "_start:	bsr.l cmain\n"
    "	.short 0xff00\n"
    "	.even\n"
    "	.globl dosPrint\n"
    "dosPrint:	move.l 4(%sp),-(%sp)\n"
    "	.short 0xff09\n"
    "	addq.l #4,%sp\n"
    "	rts\n"
    "	.globl dosCreate\n"
    "dosCreate:	move.w #0x20,-(%sp)\n"
    "	move.l 6(%sp),-(%sp)\n"
    "	.short 0xff3c\n"
    "	addq.l #6,%sp\n"
    "	rts\n"
    "	.globl dosWrite\n" // dosWrite(fd, p, n)
    "dosWrite:	move.l 12(%sp),-(%sp)\n"
    "	move.l 12(%sp),-(%sp)\n"
    "	move.w 14(%sp),-(%sp)\n"
    "	.short 0xff40\n"
    "	lea 10(%sp),%sp\n"
    "	rts\n"
    "	.globl dosClose\n"
    "dosClose:	move.w 6(%sp),-(%sp)\n"
    "	.short 0xff3e\n"
    "	addq.l #2,%sp\n"
    "	rts\n"
    "	.globl dosOpen\n" // 読み書き
    "dosOpen:	move.w #2,-(%sp)\n"
    "	move.l 6(%sp),-(%sp)\n"
    "	.short 0xff3d\n"
    "	addq.l #6,%sp\n"
    "	rts\n"
    "	.globl dosSeekEnd\n"
    "dosSeekEnd:	move.w #2,-(%sp)\n"
    "	clr.l -(%sp)\n"
    "	move.w 12(%sp),-(%sp)\n"
    "	.short 0xff42\n"
    "	addq.l #8,%sp\n"
    "	rts\n"
    // スーパーバイザモードにする。0 を渡すと前の SSP を返し、それを渡すと戻る
    "	.globl dosSuper\n"
    "dosSuper:	move.l 4(%sp),-(%sp)\n"
    "	.short 0xff20\n"
    "	addq.l #4,%sp\n"
    "	rts\n"
    "	.globl ontime\n"
    "ontime:	movem.l %d2-%d7/%a2-%a6,-(%sp)\n"
    "	moveq #0x7f,%d0\n"
    "	trap #15\n"
    "	movem.l (%sp)+,%d2-%d7/%a2-%a6\n"
    "	rts\n"
    "	.globl memcpy\n" // GCC が構造体の代入に使う (どれも 4 の倍数)
    "memcpy:	movem.l 4(%sp),%d0/%a0\n"
    "	movea.l %d0,%a1\n"
    "	move.l 12(%sp),%d1\n"
    "	lsr.l #2,%d1\n"
    "	bra 2f\n"
    "1:	move.l (%a0)+,(%a1)+\n"
    "2:	dbra %d1,1b\n"
    "	rts\n"
    "	.globl getCacr\n"
    "getCacr:	movec %cacr,%d0\n"
    "	rts\n"
    "	.globl setCacr\n"
    "setCacr:	move.l 4(%sp),%d0\n"
    "	movec %d0,%cacr\n"
    "	rts\n"
    "	.globl flush\n" // 命令キャッシュとデータキャッシュを空にする (有効か無効かは変えない)
    "flush:	movec %cacr,%d0\n"
    "	or.w #0x0808,%d0\n"
    "	movec %d0,%cacr\n"
    "	rts\n"
    "	.globl getTc\n"
    "getTc:	clr.l -(%sp)\n"
    "	pmove %tc,(%sp)\n"
    "	move.l (%sp)+,%d0\n"
    "	rts\n");
int dosPrint(const char*);
int dosCreate(const char*);
int dosOpen(const char*);
int dosWrite(int, const void*, int);
int dosClose(int);
int dosSeekEnd(int);
u32 dosSuper(u32);
u32 ontime(void);
u32 getCacr(void);
void setCacr(u32);
void flush(void);
u32 getTc(void);

// ---- 文字列 ----
static char out[240000];
static int outLen;
static void c1(char c) { if (outLen < (int)sizeof out) out[outLen++] = c; }
static void str(const char* s) { while (*s) c1(*s++); }
static void hex(u32 v, int digits) { while (digits--) c1("0123456789ABCDEF"[v >> (digits * 4) & 15]); }
static void dec(u32 v, int width) {
    char b[12];
    int n = 0;
    do b[n++] = (char)('0' + v % 10), v /= 10; while (v);
    while (width-- > n) c1(' ');
    while (n) c1(b[--n]);
}
static void sdec(int v) { if (v < 0) c1('-'), v = -v; dec((u32)v, 0); }
static void nl(void) { c1('\r'), c1('\n'); }
static void pad(const char* s, int w) { while (*s) c1(*s++), w--; while (w-- > 0) c1(' '); }
static int shown; // ここまで画面に出した
static void show(void) { out[outLen] = 0; dosPrint(out + shown); shown = outLen; }
static const char kFile[] = "FPUMEAS.TXT";
static int fileMade;
// out の中身をファイルの終わりに足して閉じる
static int save(void) {
    int fd = fileMade ? dosOpen(kFile) : dosCreate(kFile);
    if (fd < 0) return 0;
    if (fileMade) dosSeekEnd(fd);
    fileMade = 1;
    const int n = dosWrite(fd, out, outLen);
    const int ok = dosClose(fd) >= 0 && n == outLen;
    outLen = shown = 0;
    return ok;
}

// ---- 時計 (50us 単位) ----
static u32 now(void) {
    for (;;) {
        const u32 a = ontime();
        const u32 t = *(volatile u8*)0xe88023; // Timer-C: 200 から 1 まで下がり、10ms ごとに割り込む
        const u32 b = ontime();
        if (a == b) return a * 200 + (200 - t);
    }
}

// ---- 命令の実行 ----
typedef struct { u32 x[3]; } X;
static struct {
    X fp0, fp1;     // 入れる値、終わりの値 (0, 4*3)
    u32 fpcr, fpsr; // 24, 28
    u32 fpiar;      // 32
    u32 d0;         // 36
    u32 a0;         // 40
    u32 sp;         // 44
    u32 vector;     // 48
    u32 sr;         // 52
} g __attribute__((used));
static u16 code[64] __attribute__((aligned(16)));
static u32 buf[64] __attribute__((aligned(16)));
static u32 nullFrame __attribute__((used));
static u32 frame[80] __attribute__((used));
void execFp(void);
void trapFp(void);
asm("	.globl execFp\n"
    "execFp:	movem.l %d2-%d7/%a2-%a6,-(%sp)\n"
    "	move.w %sr,g+54\n"
    "	ori.w #0x700,%sr\n"
    "	clr.l g+48\n"
    "	move.l %sp,g+44\n"
    "	fmove.l #0,%fpcr\n"
    "	fmovem.x g,%fp0-%fp1\n"
    "	move.l g+36,%d0\n"
    "	movea.l g+40,%a0\n"
    "	fmove.l g+32,%fpiar\n"
    "	fmove.l g+28,%fpsr\n"
    "	fmove.l g+24,%fpcr\n"
    "	jsr code\n"
    "1:	fmove.l %fpsr,g+28\n" // 前の命令が終わるまで待つ
    "	fmove.l %fpiar,g+32\n"
    "	fmove.l %fpcr,g+24\n"
    "	fmove.l #0,%fpcr\n"
    "	fmovem.x %fp0-%fp1,g\n"
    "	move.l %d0,g+36\n"
    "	move.l %a0,g+40\n"
    "	move.w g+54,%sr\n"
    "	movem.l (%sp)+,%d2-%d7/%a2-%a6\n"
    "	rts\n"
    // 例外: 種類を記録し、FPU をリセットの状態にして、execFp の呼び出しへ戻る (積まれたフレームは捨てる)
    "	.globl trapFp\n"
    "trapFp:	moveq #0,%d1\n"
    "	move.w 6(%sp),%d1\n"
    "	and.w #0xfff,%d1\n"
    "	lsr.w #2,%d1\n"
    "	move.l %d1,g+48\n"
    "	fsave frame\n"
    "	frestore nullFrame\n"
    "	move.l g+44,%sp\n"
    "	bra 1b\n");
static u32 saved[64];
static const u8 vecs[] = {4, 11, 13, 48, 49, 50, 51, 52, 53, 54};
static void hook(int on) {
    volatile u32* const v = (volatile u32*)0;
    asm volatile("ori.w #0x700,%sr");
    for (int i = 0; i < N(vecs); i++) {
        if (on) saved[vecs[i]] = v[vecs[i]], v[vecs[i]] = (u32)trapFp;
        else v[vecs[i]] = saved[vecs[i]];
    }
    asm volatile("andi.w #0xf8ff,%sr");
}
static int codeLen;
static void op(u16 w) { code[codeLen++] = w; }
// code の命令を、FP0 = a、FP1 = b、FPCR = fpcr、FPSR = 0 で 1 回実行する
static void run(const X* a, const X* b, u32 fpcr) {
    static const X zero = {{0, 0, 0}};
    op(0x4e75), op(0x4e71);
    codeLen = 0;
    g.fp0 = a ? *a : zero, g.fp1 = b ? *b : zero;
    g.fpcr = fpcr, g.fpsr = 0, g.fpiar = 0x11111110;
    hook(1);
    flush();
    execFp();
    hook(0);
}
static void x96(const X* x) { hex(x->x[0] >> 16, 4), c1(' '), hex(x->x[1], 8), hex(x->x[2], 8); }
static void psr(void) {
    str(" FPSR "), hex(g.fpsr, 8);
    if (g.vector) str(" VECTOR "), dec(g.vector, 0);
}

static const X kOne = {{0x3fff0000, 0x80000000, 0}}, k15 = {{0x3fff0000, 0xc0000000, 0}}, kZero = {{0, 0, 0}},
               kPi = {{0x40000000, 0xc90fdaa2, 0x2168c235}}, kInf = {{0x7fff0000, 0, 0}},
               kNan = {{0x7fff0000, 0xc0000000, 0x00001234}}, kSnan = {{0x7fff0000, 0x80000000, 0x00001234}},
               kM2 = {{0xc0000000, 0x80000000, 0}}, kE100 = {{0x414b0000, 0x924d692c, 0xa61be758}},
               kE4000 = {{0x73e60000, 0xa7c5ac47, 0x1b478423}}, k123 = {{0x400f0000, 0xf12064fd, 0xf3b645a1}};

// ---- 時間 ----
static u32 loopN __attribute__((used));
static u32 fpIn[6] __attribute__((used)), *argA0 __attribute__((used)), *argA1 __attribute__((used)), argD0 __attribute__((used));
// 1 回の繰り返しは、測る命令、SUBQ.L #1,D6、BNE。先頭は 16 バイト境界に置く
#define LOOP(name, body) LOOPB(name, body, "bne.s")
#define LOOPB(name, body, bne)                                                                                       \
    void name(void);                                                                                             \
    asm("	.balign 16\n	.globl " #name "\n" #name ":	movem.l %d2-%d7/%a2-%a6,-(%sp)\n"                             \
        "	fmove.l #0,%fpcr\n	fmovem.x fpIn,%fp0-%fp1\n	move.l argD0,%d0\n	movea.l argA0,%a0\n	movea.l argA1,%a1\n" \
        "	move.l loopN,%d6\n	fnop\n	.balign 16\n1:	" body "\n	subq.l #1,%d6\n	" bne " 1b\n	fnop\n"                \
        "	movem.l (%sp)+,%d2-%d7/%a2-%a6\n	rts\n");
LOOP(lpEmpty, "")
LOOP(lpPout0, "fmove.p %fp0,(%a1){#0}")
LOOP(lpPout1, "fmove.p %fp0,(%a1){#1}")
LOOP(lpPout3, "fmove.p %fp0,(%a1){#3}")
LOOP(lpPout10, "fmove.p %fp0,(%a1){#10}")
LOOP(lpPout17, "fmove.p %fp0,(%a1){#17}")
LOOP(lpPoutM3, "fmove.p %fp0,(%a1){#-3}")
LOOP(lpPoutM10, "fmove.p %fp0,(%a1){#-10}")
LOOP(lpPoutD, "fmove.p %fp0,(%a1){%d0}")
LOOP(lpPin, "fmove.p (%a0),%fp1")
LOOP(lpLout, "fmove.l %fp0,(%a1)")
LOOP(lpWout, "fmove.w %fp0,(%a1)")
LOOP(lpBout, "fmove.b %fp0,(%a1)")
LOOP(lpSout, "fmove.s %fp0,(%a1)")
LOOP(lpDout, "fmove.d %fp0,(%a1)")
LOOP(lpXout, "fmove.x %fp0,(%a1)")
LOOP(lpLoutR, "fmove.l %fp0,%d1")
LOOP(lpWoutR, "fmove.w %fp0,%d1")
LOOP(lpBoutR, "fmove.b %fp0,%d1")
LOOP(lpLin, "fmove.l (%a0),%fp1")
LOOP(lpWin, "fmove.w (%a0),%fp1")
LOOP(lpBin, "fmove.b (%a0),%fp1")
LOOP(lpSin, "fmove.s (%a0),%fp1")
LOOP(lpDin, "fmove.d (%a0),%fp1")
LOOP(lpXin, "fmove.x (%a0),%fp1")
LOOP(lpNop, "fnop")
LOOPB(lpQ32, ".rept 32\n	moveq #0,%d1\n	.endr", "bne.w")
LOOPB(lpQ96, ".rept 96\n	moveq #0,%d1\n	.endr", "bne.w")
LOOP(lpMove, "fmove.x %fp0,%fp1\n	fnop")
LOOP(lpAdd, "fadd.x %fp0,%fp1\n	fnop")
LOOP(lpAddD, "fadd.d (%a0),%fp1\n	fnop")
LOOP(lpMul, "fmove.x %fp0,%fp1\n	fmul.x %fp0,%fp1\n	fnop")
LOOP(lpDiv, "fmove.x %fp0,%fp1\n	fdiv.x %fp0,%fp1\n	fnop")
LOOP(lpSqrt, "fsqrt.x %fp0,%fp1\n	fnop")
LOOP(lpSinx, "fsin.x %fp0,%fp1\n	fnop")
LOOP(lpAtan, "fatan.x %fp0,%fp1\n	fnop")
LOOP(lpEtox, "fetox.x %fp0,%fp1\n	fnop")
LOOP(lpLogn, "flogn.x %fp0,%fp1\n	fnop")
LOOP(lpRom, "fmovecr #0,%fp1\n	fnop")
LOOP(lpBcc, ".short 0xf28e,2")
LOOP(lpBccN, ".short 0xf281,2")
LOOP(lpMm, "fmovem.x %fp0-%fp3,(%a1)")
// FE ファンクション。D0-D3 に引数、A0 に文字列かバッファ
static u32 feArg[4] __attribute__((used));
static char* feStr __attribute__((used));
#define FE(name, code)                                                                                             \
    void name(void);                                                                                               \
    asm("	.balign 16\n	.globl " #name "\n" #name ":	movem.l %d2-%d7/%a2-%a6,-(%sp)\n	move.l loopN,%d6\n"              \
        "1:	movem.l feArg,%d0-%d3\n	movea.l feStr,%a0\n	moveq #0,%d4\n	.short " #code "\n	subq.l #1,%d6\n	bne 1b\n" \
        "	movem.l %d0-%d1,feRes\n	movem.l (%sp)+,%d2-%d7/%a2-%a6\n	rts\n");
static u32 feRes[2] __attribute__((used));
FE(feLtod, 0xfe1a) FE(feDtol, 0xfe1b) FE(feVal, 0xfe20) FE(feUsing, 0xfe21) FE(feStod, 0xfe22) FE(feDtos, 0xfe23)
FE(feEcvt, 0xfe24) FE(feGcvt, 0xfe26) FE(feDcmp, 0xfe29) FE(feDadd, 0xfe2b) FE(feDmul, 0xfe2d) FE(feDdiv, 0xfe2e)
FE(feDsin, 0xfe36) FE(feDtan, 0xfe38) FE(feDlog, 0xfe3a) FE(feDexp, 0xfe3b) FE(feDsqr, 0xfe3c) FE(feDpow, 0xfe3f)

static u32 timeOf(void (*f)(void), u32 n) {
    loopN = n;
    const u32 t = now();
    f();
    return now() - t;
}
// 1 回あたりの時間 (0.1ns)。回数は、0.3 秒ほどになるように決める
static u32 perLoop(void (*f)(void), u32* times) {
    u32 n = 50, t;
    timeOf(f, 4); // キャッシュに入れる
    for (;;) {
        t = timeOf(f, n);
        if (t >= 300) break; // 15ms
        n *= 4;
    }
    n = (u32)((unsigned long long)n * 6000 / t);
    t = timeOf(f, n);
    *times = n;
    return (u32)((unsigned long long)t * 500000 / n);
}
static u32 emptyNs10;
static void ns(u32 v) { dec(v / 10, 9), c1('.'), dec(v % 10, 0); }
static void item(const char* name, void (*f)(void), const X* x, const void* a0, u32 d0) {
    static const X zero = {{0, 0, 0}};
    u32 n;
    if (!x) x = &zero;
    for (int i = 0; i < 3; i++) fpIn[i] = x->x[i], fpIn[3 + i] = kOne.x[i];
    argA0 = (u32*)a0, argA1 = buf, argD0 = d0;
    const u32 t = perLoop(f, &n);
    pad(name, 30), ns(t > emptyNs10 ? t - emptyNs10 : 0), str(" ns "), dec(n, 8), nl();
    show();
}
static const u32 pkPi[] = {0x00000003, 0x14159265, 0x35897932}, pk1[] = {0x00000001, 0, 0},
                 pk3[] = {0x00000003, 0x14000000, 0}, pkE100[] = {0x01000001, 0, 0},
                 pkM300[] = {0x43000001, 0x23456789, 0x01234567}, pk0[] = {0, 0, 0},
                 pkE999[] = {0x09990001, 0x23456789, 0x01234567};
static const u32 memD[] = {0x400921fb, 0x54442d18}, memS[] = {0x40490fdb}, memL[] = {123456}, memW[] = {0x30390000},
                 memB[] = {0x63000000};

static void empty(void) {
    u32 n;
    argA0 = buf, argA1 = buf;
    emptyNs10 = 0;
    emptyNs10 = perLoop(lpEmpty, &n);
    pad("empty loop (SUBQ.L + BNE)", 30), ns(emptyNs10), str(" ns "), dec(n, 8), nl();
    show();
}
// 命令キャッシュを逆の設定にして、主なものだけ測る
static void timingOther(void) {
    const u32 cacr = getCacr();
    setCacr((cacr & 0x3312) | (~cacr & 1) | 8);
    str(cacr & 1 ? "[TIME, I-cache off]" : "[TIME, I-cache on]"), nl();
    empty();
    item("FNOP", lpNop, 0, 0, 0);
    item("FMOVE.P out pi k=10", lpPout10, &kPi, 0, 0);
    item("FMOVE.P in pi 17 digits", lpPin, 0, pkPi, 0);
    item("FMOVE.L out mem pi", lpLout, &kPi, 0, 0);
    item("FMOVE.L out D1 pi", lpLoutR, &kPi, 0, 0);
    item("FMOVE.X in", lpXin, 0, &kPi, 0);
    item("FADD.X reg + FNOP", lpAdd, &kPi, 0, 0);
    item("FSIN.X 1.5 + FNOP", lpSinx, &k15, 0, 0);
    setCacr((cacr & 0x3313) | 8);
}
static void timing(void) {
    str("[TIME] ns per instruction, empty loop subtracted. last column = loop count"), nl();
    empty();
    item("FNOP", lpNop, 0, 0, 0);
    item("FMOVE.P out pi k=0", lpPout0, &kPi, 0, 0);
    item("FMOVE.P out pi k=1", lpPout1, &kPi, 0, 0);
    item("FMOVE.P out pi k=3", lpPout3, &kPi, 0, 0);
    item("FMOVE.P out pi k=10", lpPout10, &kPi, 0, 0);
    item("FMOVE.P out pi k=17", lpPout17, &kPi, 0, 0);
    item("FMOVE.P out pi k=-3", lpPoutM3, &kPi, 0, 0);
    item("FMOVE.P out pi k=-10", lpPoutM10, &kPi, 0, 0);
    item("FMOVE.P out pi k=D0(10)", lpPoutD, &kPi, 0, 10);
    item("FMOVE.P out 1.0 k=10", lpPout10, &kOne, 0, 0);
    item("FMOVE.P out 1.0 k=17", lpPout17, &kOne, 0, 0);
    item("FMOVE.P out 1E100 k=10", lpPout10, &kE100, 0, 0);
    item("FMOVE.P out 1E100 k=17", lpPout17, &kE100, 0, 0);
    item("FMOVE.P out big k=17", lpPout17, &kE4000, 0, 0);
    item("FMOVE.P out 0 k=17", lpPout17, &kZero, 0, 0);
    item("FMOVE.P out inf k=17", lpPout17, &kInf, 0, 0);
    item("FMOVE.P in 0", lpPin, 0, pk0, 0);
    item("FMOVE.P in 1", lpPin, 0, pk1, 0);
    item("FMOVE.P in 3.14", lpPin, 0, pk3, 0);
    item("FMOVE.P in pi 17 digits", lpPin, 0, pkPi, 0);
    item("FMOVE.P in 1E100", lpPin, 0, pkE100, 0);
    item("FMOVE.P in 17 digits E-300", lpPin, 0, pkM300, 0);
    item("FMOVE.P in 17 digits E+999", lpPin, 0, pkE999, 0);
    item("FMOVE.L out mem pi", lpLout, &kPi, 0, 0);
    item("FMOVE.L out mem 123456.789", lpLout, &k123, 0, 0);
    item("FMOVE.L out mem 0", lpLout, &kZero, 0, 0);
    item("FMOVE.W out mem pi", lpWout, &kPi, 0, 0);
    item("FMOVE.B out mem pi", lpBout, &kPi, 0, 0);
    item("FMOVE.L out D1 pi", lpLoutR, &kPi, 0, 0);
    item("FMOVE.W out D1 pi", lpWoutR, &kPi, 0, 0);
    item("FMOVE.B out D1 pi", lpBoutR, &kPi, 0, 0);
    item("FMOVE.S out mem pi", lpSout, &kPi, 0, 0);
    item("FMOVE.D out mem pi", lpDout, &kPi, 0, 0);
    item("FMOVE.X out mem pi", lpXout, &kPi, 0, 0);
    item("FMOVEM.X 4 regs out", lpMm, &kPi, 0, 0);
    item("FMOVE.L in", lpLin, 0, memL, 0);
    item("FMOVE.W in", lpWin, 0, memW, 0);
    item("FMOVE.B in", lpBin, 0, memB, 0);
    item("FMOVE.S in", lpSin, 0, memS, 0);
    item("FMOVE.D in", lpDin, 0, memD, 0);
    item("FMOVE.X in", lpXin, 0, &kPi, 0);
    item("FMOVE.X reg + FNOP", lpMove, &kPi, 0, 0);
    item("FADD.X reg + FNOP", lpAdd, &kPi, 0, 0);
    item("FADD.D mem + FNOP", lpAddD, &kPi, memD, 0);
    item("FMOVE.X + FMUL.X reg + FNOP", lpMul, &kPi, 0, 0);
    item("FMOVE.X + FDIV.X reg + FNOP", lpDiv, &kPi, 0, 0);
    item("FSQRT.X + FNOP", lpSqrt, &kPi, 0, 0);
    item("FSIN.X 1.5 + FNOP", lpSinx, &k15, 0, 0);
    item("FATAN.X 1.5 + FNOP", lpAtan, &k15, 0, 0);
    item("FETOX.X 1.5 + FNOP", lpEtox, &k15, 0, 0);
    item("FLOGN.X 1.5 + FNOP", lpLogn, &k15, 0, 0);
    item("FMOVECR pi + FNOP", lpRom, 0, 0, 0);
    item("FBNE.W taken", lpBcc, 0, 0, 0);
    item("FBEQ.W not taken", lpBccN, 0, 0, 0);
}

// FLOATn.X が組み込まれているか。F ラインの処理の直前に "FEfn" の 4 文字がある
static int hasFloat(void) {
    const u32 v = *(volatile u32*)0x2c;
    return v >= 0x1000 && v < 0xc00000 && !(v & 1) && *(u16*)(v - 4) == 0x4645 && *(u16*)(v - 2) == 0x666e;
}
static void floats(void) {
    static const struct { const char* name; void (*f)(void); u32 a[4]; int kind; } t[] = {
        {"LTOD", feLtod, {123456}, 0},
        {"DTOL", feDtol, {0x400921fb, 0x54442d18, 0x40020000, 0}, 0},
        {"VAL", feVal, {0}, 1},
        {"USING", feUsing, {0x400921fb, 0x54442d18, 10, 5}, 2},
        {"STOD", feStod, {0}, 1},
        {"DTOS", feDtos, {0x400921fb, 0x54442d18, 0, 0}, 2},
        {"ECVT", feEcvt, {0x400921fb, 0x54442d18, 10, 0}, 2},
        {"GCVT", feGcvt, {0x400921fb, 0x54442d18, 10, 0}, 2},
        {"DCMP", feDcmp, {0x3ff80000, 0, 0x40020000, 0}, 0},
        {"DADD", feDadd, {0x3ff80000, 0, 0x40020000, 0}, 0},
        {"DMUL", feDmul, {0x3ff80000, 0, 0x40020000, 0}, 0},
        {"DDIV", feDdiv, {0x3ff80000, 0, 0x40020000, 0}, 0},
        {"DSIN", feDsin, {0x3ff80000, 0, 0, 0}, 0},
        {"DTAN", feDtan, {0x3ff80000, 0, 0, 0}, 0},
        {"DLOG", feDlog, {0x3ff80000, 0, 0, 0}, 0},
        {"DEXP", feDexp, {0x3ff80000, 0, 0, 0}, 0},
        {"DSQR", feDsqr, {0x3ff80000, 0, 0, 0}, 0},
        {"DPOWER", feDpow, {0x3ff80000, 0, 0x40020000, 0}, 0},
    };
    static char number[] = "3.14159265", text[256];
    str("[FLOAT] 20000 calls each, 1/100 s"), nl();
    if (!hasFloat()) { str("FLOATn.X not found, skipped"), nl(), show(); return; }
    show();
    for (int i = 0; i < N(t); i++) {
        for (int j = 0; j < 4; j++) feArg[j] = t[i].a[j];
        feStr = t[i].kind == 1 ? number : text;
        const u32 c = timeOf(t[i].f, 20000);
        pad(t[i].name, 8), dec(c / 200, 6), c1('.'), dec(c % 200 / 20, 0), str("  ");
        if (t[i].kind == 2) { for (int j = 0; j < 40 && text[j]; j++) c1(text[j]); }
        else hex(feRes[0], 8), c1(' '), hex(feRes[1], 8);
        nl(), show();
    }
}

// ---- 値 ----
static void section(const char* s) { c1('['), str(s), c1(']'), nl(); dosPrint(s), dosPrint("\r\n"); }
static void fmovecr(void) {
    section("FMOVECR offset FPCR value FPSR");
    for (u32 pc = 0; pc < 0xc0; pc += 0x10)
        for (u32 n = 0; n < 0x80; n++) {
            u32 r[4];
            int diff = 0;
            for (int k = 0; k < 2; k++) { // 2 回測って比べる
                op(0xf200), op((u16)(0x5c00 + n));
                run(0, 0, pc);
                if (k) diff = r[0] != g.fp0.x[0] || r[1] != g.fp0.x[1] || r[2] != g.fp0.x[2] || r[3] != g.fpsr;
                r[0] = g.fp0.x[0], r[1] = g.fp0.x[1], r[2] = g.fp0.x[2], r[3] = g.fpsr;
            }
            hex(n, 2), c1(' '), hex(pc, 2), c1(' '), x96(&g.fp0), psr();
            if (diff) str(" UNSTABLE");
            nl();
        }
}
static const struct { const char* name; X x; } pv[] = {
    {"0.125", {{0x3ffc0000, 0x80000000, 0}}},   {"0.5", {{0x3ffe0000, 0x80000000, 0}}},
    {"0.0625", {{0x3ffb0000, 0x80000000, 0}}},  {"9.5", {{0x40020000, 0x98000000, 0}}},
    {"-0.125", {{0xbffc0000, 0x80000000, 0}}},  {"123456.789", {{0x400f0000, 0xf12064fd, 0xf3b645a1}}},
    {"1e100", {{0x414b0000, 0x924d692c, 0xa61be758}}}, {"big", {{0x73e60000, 0xa7c5ac47, 0x1b478423}}},
    {"0", {{0, 0, 0}}},  {"-0", {{0x80000000, 0, 0}}}, {"inf", {{0x7fff0000, 0, 0}}},
    {"nan", {{0x7fff0000, 0xc0000000, 0x00001234}}},   {"snan", {{0x7fff0000, 0x80000000, 0x00001234}}},
};
static void packedOut(void) {
    static const signed char ks[] = {18, 17, 2, 1, 0, -1, -2, -3, -5, -16, -17, -20, -64, 63};
    section("FMOVE.P out: value k rounding packed FPSR");
    for (int v = 0; v < N(pv); v++)
        for (int k = 0; k < N(ks); k++)
            for (u32 rm = 0; rm < 4; rm++) {
                buf[0] = buf[1] = buf[2] = 0xa5a5a5a5;
                g.a0 = (u32)buf;
                op(0xf210), op((u16)(0x6c00 | (ks[k] & 0x7f))); // FMOVE.P FP0,(A0){#k}
                run(&pv[v].x, 0, rm << 4);
                str(pv[v].name), c1(' '), sdec(ks[k]), c1(' '), hex(rm, 1), c1(' ');
                hex(buf[0], 8), c1(' '), hex(buf[1], 8), c1(' '), hex(buf[2], 8), psr(), nl();
            }
}
static void packedIn(void) {
    static const u32 p[][3] = {
        {0x0000000a, 0, 0}, {0x0000000f, 0, 0}, {0x00000001, 0xa0000000, 0}, {0x00000000, 0, 0x0000000a},
        {0x00000009, 0xffffffff, 0xffffffff}, {0x000a0001, 0, 0}, {0x00f00001, 0, 0}, {0x0a000001, 0, 0},
        {0x0fff0001, 0, 0}, {0x40010001, 0, 0}, {0x00000001, 0, 0}, {0x0000fff1, 0, 0}, {0x0001fff1, 0, 0},
        {0x30000001, 0, 0}, {0x20000001, 0, 0}, {0x10000001, 0, 0}, {0x7fff0000, 0, 0}, {0xffff0000, 0, 0},
        {0x7fff0000, 0x40000000, 0x1234}, {0x7fff0000, 0x80000000, 0x1234}, {0x7fff0005, 0, 0}, {0x7fff0000, 0, 1},
        {0x80000000, 0, 0}, {0x49990000, 0, 0}, {0x09990009, 0x99999999, 0x99999999},
    };
    section("FMOVE.P in: packed rounding value FPSR");
    for (int i = 0; i < N(p); i++)
        for (u32 rm = 0; rm < 4; rm++) {
            g.a0 = (u32)p[i];
            op(0xf210), op(0x4c00);
            run(0, 0, rm << 4);
            for (int j = 0; j < 3; j++) hex(p[i][j], 8), c1(' ');
            hex(rm, 1), c1(' '), x96(&g.fp0), psr(), nl();
        }
}
static const struct { const char* name; X x; } sv[] = {
    {"2^-100", {{0x3f9b0000, 0x80000000, 0}}}, {"2^100", {{0x40630000, 0x80000000, 0}}}, {"1.5", {{0x3fff0000, 0xc0000000, 0}}},
    {"max", {{0x7ffe0000, 0xffffffff, 0xffffffff}}}, {"min normal", {{0x00010000, 0x80000000, 0}}},
    {"denorm", {{0, 0x40000000, 1}}}, {"0", {{0, 0, 0}}}, {"inf", {{0x7fff0000, 0, 0}}}, {"nan", {{0x7fff0000, 0xc0000000, 0x1234}}},
};
static void fscale(void) {
    static const struct { const char* name; X x; } n[] = {
        {"+16383", {{0x400c0000, 0xfffc0000, 0}}}, {"-16383", {{0xc00c0000, 0xfffc0000, 0}}},
        {"+16384", {{0x400d0000, 0x80000000, 0}}}, {"-16384", {{0xc00d0000, 0x80000000, 0}}},
        {"+16385", {{0x400d0000, 0x80020000, 0}}}, {"-16385", {{0xc00d0000, 0x80020000, 0}}},
        {"+32768", {{0x400e0000, 0x80000000, 0}}}, {"-32768", {{0xc00e0000, 0x80000000, 0}}},
        {"+65536", {{0x400f0000, 0x80000000, 0}}}, {"-65536", {{0xc00f0000, 0x80000000, 0}}},
        {"+2^31", {{0x401e0000, 0x80000000, 0}}}, {"-2^31", {{0xc01e0000, 0x80000000, 0}}},
        {"+2^100", {{0x40630000, 0x80000000, 0}}}, {"-2^100", {{0xc0630000, 0x80000000, 0}}},
        {"+16384.5", {{0x400d0000, 0x80010000, 0}}}, {"+0.5", {{0x3ffe0000, 0x80000000, 0}}}, {"-1.5", {{0xbfff0000, 0xc0000000, 0}}},
        {"-16500", {{0xc00d0000, 0x80e80000, 0}}}, {"+inf", {{0x7fff0000, 0, 0}}}, {"-inf", {{0xffff0000, 0, 0}}},
        {"nan", {{0x7fff0000, 0xc0000000, 0x5678}}},
    };
    section("FSCALE: FP0 source rounding result FPSR");
    for (int i = 0; i < N(sv); i++)
        for (int j = 0; j < N(n); j++)
            for (u32 rm = 0; rm < 4; rm++) {
                op(0xf200), op(0x0426); // FSCALE.X FP1,FP0
                run(&sv[i].x, &n[j].x, rm << 4);
                str(sv[i].name), c1(' '), str(n[j].name), c1(' '), hex(rm, 1), c1(' '), x96(&g.fp0), psr(), nl();
            }
}
// opmode を FP1 (ソース) と FP0 に実行して 1 行書く
static void one(u32 opmode, const X* src, const X* dst, u32 fpcr) {
    op(0xf200), op((u16)(0x0400 | opmode));
    run(dst, src, fpcr);
    hex(opmode, 2), c1(' '), x96(src), c1(' '), x96(dst), c1(' '), hex(fpcr, 2), c1(' '), x96(&g.fp0), psr(), nl();
}
static void arith(void) {
    static const X inexact = {{0xc0050000, 0xfedcba98, 0x76543211}}, big = {{0x7ffe0000, 0xffffffff, 0xffffffff}},
                   den = {{0, 0x00000001, 0x80000001}}, mInf = {{0xffff0000, 0, 0}};
    section("operations: opmode source destination FPCR result FPSR");
    for (u32 pc = 0; pc < 0xc0; pc += 0x40) { // FGETMAN、FGETEXP は精度で丸めるか
        one(0x1f, &inexact, &kZero, pc), one(0x1f, &big, &kZero, pc), one(0x1f, &den, &kZero, pc);
        one(0x1e, &inexact, &kZero, pc), one(0x1e, &den, &kZero, pc);
    }
    // 演算で作る NaN
    one(0x20, &kZero, &kZero, 0), one(0x20, &kInf, &kInf, 0), one(0x22, &mInf, &kInf, 0), one(0x28, &kInf, &kInf, 0);
    one(0x23, &kZero, &kInf, 0), one(0x04, &kM2, &kZero, 0), one(0x14, &kM2, &kZero, 0), one(0x15, &kM2, &kZero, 0);
    one(0x16, &kM2, &kZero, 0), one(0x06, &kM2, &kZero, 0), one(0x0c, &kM2, &kZero, 0), one(0x1c, &kM2, &kZero, 0);
    one(0x0d, &kM2, &kZero, 0), one(0x0e, &kInf, &kZero, 0), one(0x1d, &kInf, &kZero, 0), one(0x0f, &kInf, &kZero, 0);
    one(0x21, &kZero, &kOne, 0), one(0x25, &kZero, &kOne, 0), one(0x21, &kOne, &kInf, 0), one(0x25, &kOne, &kInf, 0);
    one(0x1f, &kInf, &kZero, 0), one(0x1e, &kInf, &kZero, 0);
    one(0x22, &kSnan, &kOne, 0), one(0x22, &kNan, &kSnan, 0), one(0x22, &kSnan, &kNan, 0);
    // 丸め 4 通りの超越関数
    static const u8 fn[] = {0x02, 0x06, 0x08, 0x09, 0x0a, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x14, 0x15, 0x16, 0x19, 0x1c, 0x1d};
    static const X in[] = {{{0x3ffd0000, 0xaaaaaaaa, 0xaaaaaaab}}, {{0x3fe00000, 0x80000000, 0}}, {{0x40010000, 0xb504f333, 0xf9de6484}},
                           {{0x401e0000, 0xc90fdaa2, 0x2168c235}}};
    for (int f = 0; f < N(fn); f++)
        for (int i = 0; i < N(in); i++)
            for (u32 rm = 0; rm < 4; rm++) one(fn[f], &in[i], &kZero, rm << 4);
}
// FPCR、FPSR、FPIAR、条件の命令
static void control(void) {
    static const u32 fc[] = {0, 0x200, 0x8000, 0x4000};
    section("control registers");
    str("FPCR <- FFFFFFFF:  "), op(0xf23c), op(0x9000), op(0xffff), op(0xffff), op(0xf200), op(0xb000); // FMOVE.L FPCR,D0
    op(0xf23c), op(0x9000), op(0), op(0);
    run(0, 0, 0), hex(g.d0, 8), psr(), nl();
    str("FPSR <- FFFFFFFF:  "), op(0xf23c), op(0x8800), op(0xffff), op(0xffff);
    run(0, 0, 0), hex(g.fpsr, 8), nl();
    str("FPSR FF00, FNOP:   "), op(0xf23c), op(0x8800), op(0), op(0xff00), op(0xf280), op(0);
    run(0, 0, 0), hex(g.fpsr, 8), nl();
    str("FPSR 0100FF00, FBGT: "), op(0xf23c), op(0x8800), op(0x0100), op(0xff00), op(0xf292), op(2); // NaN で BSUN
    run(0, 0, 0), hex(g.fpsr, 8), nl();
    // FPIAR (はじめの値は 11111110)。どの命令も許可した例外を起こさない
    for (int i = 0; i < N(fc); i++) {
        static const struct { const char* n; u16 w[2]; } t[] = {{"FMOVE.X FP1,FP0", {0xf200, 0x0400}}, {"FADD.X FP1,FP0", {0xf200, 0x0422}},
            {"FMOVE.L FP0,D0", {0xf200, 0x6000}}, {"FMOVECR #$0F", {0xf200, 0x5c0f}}, {"FNOP", {0xf280, 0}}, {"FMOVE.L FPSR,D0", {0xf200, 0xa800}}};
        for (int j = 0; j < N(t); j++) {
            op(t[j].w[0]), op(t[j].w[1]);
            run(&kOne, &kOne, fc[i]);
            str("FPIAR FPCR="), hex(fc[i], 4), c1(' '), pad(t[j].n, 18);
            if (g.fpiar == (u32)code) str("= instruction address"); else hex(g.fpiar, 8);
            psr(), nl();
        }
    }
    buf[0] = 0, op(0xf279), op(0x000f), op((u16)((u32)buf >> 16)), op((u16)(u32)buf); // FST.B (xxx).L
    run(0, 0, 0), str("FST.B (xxx).L: "), hex(buf[0], 8), psr(), nl();
}
static void dumpFrame(const char* s, const u32* f) {
    // NULL (版が 0) は先頭の 4 バイトだけで、大きさの欄に意味はない (881UM 6.4.2.1、表 6-6。実機の 68882 は $38 と書く)
    const int n = f[0] >> 24 ? (f[0] >> 16 & 0xff) / 4 + 1 : 1;
    str(s), dec((u32)n * 4, 4), str(" bytes:");
    for (int i = 0; i < n && i < 60; i++) c1(' '), hex(f[i], 8);
    nl();
}
static u32 frNull[64] __attribute__((used)), frIdle[64] __attribute__((used)), frPend[64] __attribute__((used)),
    frWait[64] __attribute__((used));
void getFrames(void);
asm("	.globl getFrames\n"
    "getFrames:	movem.l %d2-%d7/%a2-%a6,-(%sp)\n" // 例外が起きたら execFp と同じところへ戻るので、始まりをそろえる
    "	move.w %sr,g+54\n"
    "	ori.w #0x700,%sr\n"
    "	move.l %sp,g+44\n"
    "	frestore nullFrame\n"
    "	fsave frNull\n"
    "	fmove.l #0,%fpcr\n"
    "	fmove.x %fp0,%fp0\n"
    "	fnop\n"
    "	fsave frIdle\n"
    "	frestore nullFrame\n"
    // 0 で割る例外を許可して保留にし、FPU の次の命令の代わりに FSAVE で取り出す
    "	fmove.l #0x400,%fpcr\n"
    "	fmove.l #1,%fp0\n"
    "	fdiv.l #0,%fp0\n"
    "	move.w #1000,%d0\n"
    "1:	dbra %d0,1b\n"
    "	fsave frPend\n"
    "	frestore nullFrame\n"
    // 長い演算の途中で FSAVE する
    "	fmove.l #0,%fpcr\n"
    "	fmove.l #3,%fp0\n"
    "	fsin.x %fp0,%fp1\n"
    "	nop\n"
    "	fsave frWait\n"
    "	frestore nullFrame\n"
    "	move.w g+54,%sr\n"
    "	movem.l (%sp)+,%d2-%d7/%a2-%a6\n"
    "	rts\n");
static void frames(void) {
    section("FSAVE frames");
    hook(1), getFrames(), hook(0);
    dumpFrame("NULL     ", frNull), dumpFrame("IDLE     ", frIdle), dumpFrame("DZ pending", frPend), dumpFrame("during FSIN", frWait);
}
// 881UM 表 4-13 の注 3 の重複した opmode と、組の合わない FMOVEM
static void undefined(void) {
    static const u8 t[] = {0x04, 0x05, 0x06, 0x07, 0x0a, 0x0b, 0x12, 0x13, 0x16, 0x17, 0x1a, 0x1b, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d,
                           0x2e, 0x2f, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f};
    section("duplicate opmodes: opmode source destination FPCR result FPSR");
    for (int i = 0; i < N(t); i++) one(t[i], &k15, &kPi, 0);
    section("FMOVEM.X FP0/FP1 with list C0 or 03: mode, 8 longs, A0");
    for (int m = 0; m < 4; m++)
        for (int l = 0; l < 2; l++)
            for (int ea = 0; ea < 2; ea++) { // (A0) と -(A0)
                for (int i = 0; i < 16; i++) buf[i] = 0xa5a5a5a5;
                g.a0 = (u32)(buf + (ea ? 8 : 0)), g.d0 = l ? 3 : 0xc0;
                op((u16)(ea ? 0xf220 : 0xf210)), op((u16)(0xe000 | m << 11 | (m & 1 ? 0 : l ? 3 : 0xc0))); // m & 1: D0 で選ぶ
                run(&kPi, &k15, 0);
                str(ea ? "-(A0) " : "(A0)  "), hex((u32)m, 1), c1(' '), hex(l ? 3 : 0xc0, 2);
                for (int i = 0; i < 8; i++) c1(' '), hex(buf[i], 8);
                str(" A0+"), sdec((int)(g.a0 - (u32)buf)), psr(), nl();
            }
}

static int fpuPresent(void) {
    // FPU がなければ F ライン例外になる。execFp も FPU の命令を使うので、同じ仕組みは使えない
    int ok = 0;
    asm volatile("	move.w %%sr,-(%%sp)\n	ori.w #0x700,%%sr\n	move.l 0x2c.w,%%d1\n	move.l %%sp,%%a1\n	move.l #1f,0x2c.w\n"
                 "	moveq #0,%0\n	frestore nullFrame\n	moveq #1,%0\n1:	move.l %%a1,%%sp\n	move.l %%d1,0x2c.w\n	move.w (%%sp)+,%%sr\n"
                 : "=&d"(ok) : : "d1", "a1", "cc", "memory");
    return ok;
}
static void header(void) {
    const u32 cacr = getCacr();
    u32 n;
    hook(1), getFrames(), hook(0);
    str("FPUMEAS 1  FPU: ");
    const u32 size = frIdle[0] >> 16 & 0xff;
    str(size == 0x18 ? "MC68881" : size == 0x38 ? "MC68882" : "unknown"), str("  IDLE frame "), hex(frIdle[0], 8), nl();
    str("CPU 680"), dec(*(u8*)0xcbc, 0), str("0  CACR "), hex(cacr, 8), str(cacr & 1 ? "  I-cache on" : "  I-cache off");
    str(cacr & 0x100 ? "  D-cache on" : "  D-cache off"), str("  TC "), hex(getTc(), 8), nl();
    // MOVEQ は命令キャッシュに入っていれば 2 クロック (030UM 11.6)。96 個と 32 個の繰り返しの差が 128 クロックになる
    setCacr(cacr | 9);
    argA0 = argA1 = buf;
    const u32 a = perLoop(lpQ96, &n), b = perLoop(lpQ32, &n);
    setCacr((cacr & 0x3313) | 8);
    const u32 mhz10 = 12800000 / (a - b);
    str("CPU clock "), dec(mhz10 / 10, 0), c1('.'), dec(mhz10 % 10, 0), str(" MHz (from 64 x MOVEQ = 128 clocks)"), nl();
    show();
}

__attribute__((used)) void cmain(void) {
    dosPrint("FPUMEAS\r\n");
    const u32 ssp = dosSuper(0);
    int ok = 1;
    if (*(u8*)0xcbc != 3) str("68030 only"), nl(), show();
    else if (!fpuPresent()) str("68882 / 68881 not found"), nl(), show();
    else {
        const u32 t0 = ontime();
        header(), timing(), timingOther(), floats();
        ok &= save();
        dosPrint("values (no output on screen)\r\n");
        frames(), control(), fscale();
        ok &= save();
        packedOut(), packedIn();
        ok &= save();
        arith(), fmovecr();
        ok &= save();
        undefined();
        const u32 sec = (ontime() - t0) / 100;
        str("[END] "), dec(sec, 0), str(" s"), nl();
        ok &= save();
        asm volatile("frestore nullFrame");
        str(ok ? "FPUMEAS.TXT written, " : "FPUMEAS.TXT WRITE ERROR, "), dec(sec, 0), str(" s. END"), nl(), show();
    }
    dosSuper(ssp);
}
