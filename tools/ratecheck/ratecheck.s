| RATECHK.R: X68000 の画面の周期 (55.46Hz / 61.46Hz など) を、目と耳で確かめるプログラム (#508)。Human68k の上で動かす。
| hdmi_rate=auto と vsync_lock (#503 #504) を実機の Pi で確かめるのに使う。
|
|   - グラフィック画面に縦じま (白 16 ドット、黒 16 ドット) と赤い棒を描き、垂直帰線期間に入るたびに
|     スクロールのレジスタ (CRTC R12) を 1 ドットずつ進める。HDMI の周期が合っていればなめらかに流れ、
|     合っていなければカクつく
|   - SPACE (か +) で次の、BS (か -) で前の画面モードに替える (CRTMOD 0〜19 と、CRTC を直接書く 4 つのモード C1〜C4)。
|     1〜5 のキーはよく使うモードへ飛ぶ (CRTMOD 16 / 0 / 2 / 1 / 3)
|   - 画面モードは、_CRTMOD を呼んだあと、このプログラムの表 (modes) の CRTC R00〜R08、R20 を書いて決める。
|     CRTMOD 0〜19 の値は IPL ROM の _CRTMOD の表と同じ (0〜18 は X68000 の IPL ROM、19 は X68030 の IPL ROM 1.3 から
|     写した。19 がない ROM でも、表の値を書くので 640x480 になる)。水平周波数、垂直周波数と、hdmi_rate=auto で
|     HDMI が切り替わるはずの周波数は、この表の値から計算する (pix68k の Video::dotClock() と Machine::frameRate() と同じ式):
|       ドットクロック = 69.552MHz (R20 の bit 4 = 1、31kHz) か 38.864MHz (bit 4 = 0) を、R20 の bit 1-0 で分周
|         (31kHz: 1/6、1/3、1/2、1/2。システムポート $E8E007 の bit 1 (HRL) が 1 なら 1/8、1/4、1/2、1/2。
|          15kHz: 1/8、1/4、1/2、1/2)
|       水平周波数 = ドットクロック / ((R00 + 1) x 8)、垂直周波数 = 水平周波数 / ((R04 & $3FF) + 1)
|       hdmi_rate=auto: 1 フレームが 16.0〜20.5ms (62.5〜48.78Hz) なら HDMI もその周波数になる
|         (#504 の src/platform/hdmi_rate.h の kHdmiRateMinFrameNs / kHdmiRateMaxFrameNs。1080p のピクセルクロックが
|         kHz 刻みなので 5ppm (720p は 9ppm) までずれる)。範囲の外なら切り替えない
|   - T で OPM の 440Hz (A4) の音を鳴らす / 止める。チューナーで音の高さを確かめる
|   - 画面の上に、いまのモード、表示の大きさ、CRTC R20 の値、計算した周波数、フレームの数、起動からの秒数、
|     測った fps を出す
|     秒数と fps は IOCS の _ONTIME (1/100 秒、MFP のタイマ C の割り込みで数える) で測るので、垂直同期とは別の時計
|   - ESC で終わる (音を止め、768x512 の画面に戻してコマンドラインに戻る)
|   - グラフィック画面を IOCS の _TGUSEMD でシステムかほかのアプリケーションが使っていれば (RAM ディスクなど)、
|     何もせずに終わる。使い始めると「アプリケーションが使用中」、終わると「破壊した」にする
|
| 再配置のない .R 形式 (読み込んだ先頭から実行する) なので、番地は PC 相対か、a5 (変数の先頭) からの相対で書く。
| I/O の番地 (数値) を直接書くのは再配置にならない。組み方は tools/ratecheck/build.sh。
|
| 出典:
|   - MFP の GPIP の bit 4 が CRTC の V-DISP (1 で垂直表示期間、0 で垂直帰線期間): Inside X68000 の PDF 85 ページ
|   - グラフィックのスクロールのレジスタ R12 ($E80018、X)、R13 ($E8001A、Y): Inside X68000 の PDF 201 ページ
|   - 実画面 1024x1024 (16 色) の GVRAM: CPU から見ると 1 ドットが 1 語 (下位 4 ビットが色) で、
|     番地は $C00000 + Y x 2048 + X x 2 ($C00000-$DFFFFF)。pix68k の src/x68k/gvram.cpp の説明に合わせた
|   - OPM の音程: KC = $4A、KF = 0 がクロック 3.579545MHz で 440Hz。X68000 の OPM は 4MHz なので
|     1200 x log2(4 / 3.579545) = 192.27 セント高くなる。そこで 2 半音下の G (KC = $48) に KF = 5 (1 は 1/64 半音)
|     を足す: 440 x 2^((-200 + 5 x 100/64) / 1200) x 4 / 3.579545 = 440.02Hz
|   - IOCS コールの番号と引数は Inside X68000 に一覧がない。ホスト版の pix68k で本物の IPL ROM と
|     Human68k 3.02 を使って動かして確かめた

	.text

| IOCS コール
_B_KEYINP	= 0x00
_B_KEYSNS	= 0x01
_TGUSEMD	= 0x0e
_CRTMOD		= 0x10
_B_PRINT	= 0x21
_B_COLOR	= 0x22
_B_LOCATE	= 0x23
_B_CLR_ST	= 0x2a
_OPMSET		= 0x68
_ONTIME		= 0x7f
_OS_CURON	= 0xae
_OS_CUROFF	= 0xaf

| I/O
GPIP		= 0xe88001	| MFP の GPIP。bit 4 が V-DISP
CRTC_R12	= 0xe80018	| グラフィックのスクロール X (実画面 1024x1024 では R12/R13 だけを使う)
CRTC_R13	= 0xe8001a
CRTC_R20	= 0xe80028
CRTC_R00	= 0xe80000
SYSPORT7	= 0xe8e007	| システムポート #4。bit 1 が HRL
GPAL		= 0xe82000	| グラフィックのパレット
GVRAM		= 0xc00000
VC_R0		= 0xe82400	| ビデオコントローラ R0 (実画面の大きさと色数)
VC_R2		= 0xe82600	| ビデオコントローラ R2 (画面ごとの表示 ON/OFF)

| 画面の配置
TEXT_ROWS	= 9		| 文字を出す行の数 (256x256 でも入るよう 32 桁以内、16 ドット x 9 = 144 ライン)
BAND		= 152		| グラフィックの上からこのラインまでは黒 (文字を読みやすくする)
LINE_W		= 31		| 1 行の桁数 (256x256 の 32 桁に収める)
DAY_TICKS	= 8640000	| _ONTIME の 1 日分 (1/100 秒)
OPM_CH		= 6		| 鳴らす OPM のチャンネル (7 はノイズと共用なので避ける)

| 変数 (a5 からの位置)
V_SSP		= 0		| _SUPER の前のスーパーバイザスタック
V_MODE		= 4		| いまのモードの番号 (modes の何番目か)
V_FRAMES	= 8		| モードを替えてからのフレームの数
V_T0		= 12		| 起動したときの _ONTIME
V_TM		= 16		| モードを替えたときの _ONTIME
V_SCROLL	= 20		| スクロールの X
V_TONE		= 24		| 音を鳴らしていれば 1
V_ROW		= 28		| 次に書き直す行 (毎フレーム 1 行)
V_FNK		= 32		| 起動したときのファンクションキーの行の表示 (DOS _CONCTRL の 14)
V_HHZ		= 36		| 計算した水平周波数 (Hz)
V_VMHZ		= 40		| 計算した垂直周波数 (1/1000 Hz)
V_W		= 44		| 表示の幅 (ドット)
V_H		= 48		| 表示の高さ (ライン)
V_IL		= 52		| インタレースなら 1
V_HDMI		= 56		| hdmi_rate=auto で切り替える範囲なら 1
V_BUF		= 60		| 1 行分の文字の組み立て (LINE_W + 1 バイト)
V_SIZE		= 92

REC		= 24		| modes の 1 項目のバイト数
NMODES		= 24		| modes の項目の数
START_MODE	= 16		| 起動したときのモード (CRTMOD 16)

	.macro	IOCS	n
	moveq	#\n,%d0
	trap	#15
	.endm

	.macro	IOCSL	n	| 番号が moveq に入らないとき
	move.l	#\n,%d0
	trap	#15
	.endm

start:
	lea	vars(%pc),%a5
	moveq	#V_SIZE/4-1,%d0
	move.l	%a5,%a0
1:	clr.l	(%a0)+
	dbra	%d0,1b
	moveq	#0,%d1			| グラフィック画面の使用状況を読む (0: 未使用、1: システム、2: アプリケーション、3: 破壊)
	moveq	#-1,%d2
	IOCS	_TGUSEMD
	cmp.b	#1,%d0
	beq.s	1f
	cmp.b	#2,%d0
	bne.s	2f
1:	lea	s_inuse(%pc),%a1
	IOCS	_B_PRINT
	.dc.w	0xff00			| DOS _EXIT
2:	moveq	#0,%d1			| アプリケーションが使用中にする
	moveq	#2,%d2
	IOCS	_TGUSEMD
	move.w	#-1,-(%sp)		| DOS _CONCTRL (14, -1): ファンクションキーの行の表示を読む
	move.w	#14,-(%sp)
	.dc.w	0xff23
	addq.l	#4,%sp
	move.l	%d0,V_FNK(%a5)
	clr.l	-(%sp)			| DOS _SUPER: I/O を触るのでスーパーバイザモードにする
	.dc.w	0xff20
	addq.l	#4,%sp
	move.l	%d0,V_SSP(%a5)		| 負ならもともとスーパーバイザモード (終わるときに戻さない)

	IOCS	_ONTIME
	move.l	%d0,V_T0(%a5)
	bsr	opm_init
	IOCSL	_OS_CUROFF
	moveq	#START_MODE,%d0
	bsr	set_mode

main_loop:
	| 垂直帰線期間の始まりを待つ (帰線期間なら表示期間になるまで待ち、表示期間が終わるまで待つ)
1:	btst	#4,GPIP
	beq.s	1b
2:	btst	#4,GPIP
	bne.s	2b
	move.l	V_SCROLL(%a5),%d0
	addq.l	#1,%d0
	and.w	#1023,%d0
	move.l	%d0,V_SCROLL(%a5)
	move.w	%d0,CRTC_R12
	addq.l	#1,V_FRAMES(%a5)
	bsr	draw_row
	bsr	poll_key
	tst.l	%d0
	beq.s	main_loop

	| 終わる: 音を止め、768x512 (Human68k の既定) に戻し、入力バッファを空にしてコマンドラインに戻る。
	| グラフィック画面は「破壊した」にし、ファンクションキーの行を起動したときの表示に戻す (_CRTMOD で消えるので)
	moveq	#8,%d1			| キーオフ
	moveq	#OPM_CH,%d2
	IOCS	_OPMSET
	moveq	#16,%d1
	IOCS	_CRTMOD
	moveq	#3,%d1
	IOCS	_B_COLOR
	moveq	#2,%d1
	IOCS	_B_CLR_ST
3:	IOCS	_B_KEYSNS
	tst.l	%d0
	beq.s	4f
	IOCS	_B_KEYINP
	bra.s	3b
4:	moveq	#0,%d1
	moveq	#3,%d2
	IOCS	_TGUSEMD
	IOCSL	_OS_CURON
	move.l	V_SSP(%a5),%d0
	bmi.s	5f
	move.l	%d0,-(%sp)		| ユーザモードに戻る
	.dc.w	0xff20
	addq.l	#4,%sp
5:	move.w	V_FNK+2(%a5),-(%sp)	| DOS _CONCTRL (14, 起動したときの値)
	move.w	#14,-(%sp)
	.dc.w	0xff23
	addq.l	#4,%sp
	.dc.w	0xff00			| DOS _EXIT

| 画面モードを d0 (modes の何番目か) にする: _CRTMOD、CRTC を書き、グラフィックを描いて表示し、数え直す
set_mode:
	move.l	%d0,V_MODE(%a5)
	bsr	mode_rec
	moveq	#0,%d1
	move.b	(%a3),%d1		| _CRTMOD の番号 (C1〜C4 は、もとにするモード)
	IOCS	_CRTMOD
	IOCSL	_OS_CUROFF		| _CRTMOD でカーソルが戻る
	| グラフィックは _G_CLR_ON を使わず、メモリモードを自分で決めて全部描いてから表示を ON にする
	| (_CRTMOD のあとは R20 の bit 11-8 が %1011 (グラフィックを使わない状態) だった。ホスト版の pix68k では
	| _G_CLR_ON が戻ってこなかったので使わない。#510)。実画面 1024x1024、16 色: R20 の bit 11-8 = %0100、VC R0 = 4
	bsr	write_crtc
	bsr	calc_rates
	move.w	#4,VC_R0
	move.w	#0x0000,GPAL		| 0: 黒
	move.w	#0xfffe,GPAL+2		| 1: 白 (GGGGGRRRRRBBBBBI)
	move.w	#0x07c0,GPAL+4		| 2: 赤
	clr.w	CRTC_R13
	bsr	draw_stripes
	clr.l	V_SCROLL(%a5)
	clr.w	CRTC_R12
	move.w	#0x0030,VC_R2		| 表示: bit4 実画面 1024x1024 のグラフィック、bit5 テキスト
	moveq	#3,%d1
	IOCS	_B_COLOR
	moveq	#2,%d1
	IOCS	_B_CLR_ST
	moveq	#0,%d7			| 全部の行を書く
1:	move.l	%d7,V_ROW(%a5)
	bsr	draw_row
	addq.w	#1,%d7
	cmp.w	#TEXT_ROWS,%d7
	bne.s	1b
	clr.l	V_ROW(%a5)
	IOCS	_ONTIME
	move.l	%d0,V_TM(%a5)
	clr.l	V_FRAMES(%a5)
	rts

| a3 = いまのモードの modes の項目
mode_rec:
	move.l	V_MODE(%a5),%d0
	mulu	#REC,%d0
	lea	modes(%pc),%a3
	add.w	%d0,%a3
	rts

| modes の項目 (a3) の R00〜R08 と R20 (bit 11-8 は %0100) を CRTC に書く。Inside X68000 の PDF 241 ページの順に従い、
| 高い表示モード (R20 の bit 4、1、0 の順に比べる) へ替えるときは R00、R01〜R08、R20 の順に、
| 同じか低いほうへは R20、R01〜R08、R00 の順に書く
write_crtc:
	move.w	2(%a3),%d0
	or.w	#0x0400,%d0
	move.w	%d0,%d2
	and.w	#0x13,%d2
	move.w	CRTC_R20,%d3
	and.w	#0x13,%d3
	cmp.w	%d3,%d2
	bhi.s	1f
	move.w	%d0,CRTC_R20		| 同じか低いほうへ: R20、R01〜R08、R00
	bsr.s	2f
	move.w	4(%a3),CRTC_R00
	rts
1:	move.w	4(%a3),CRTC_R00		| 高いほうへ: R00、R01〜R08、R20
	bsr.s	2f
	move.w	%d0,CRTC_R20
	rts
2:	lea	6(%a3),%a0		| R01〜R08
	move.l	#CRTC_R00+2,%a1
	moveq	#7,%d1
3:	move.w	(%a0)+,(%a1)+
	dbra	%d1,3b
	rts

| modes の項目 (a3) から、水平周波数、垂直周波数、表示の大きさを計算して V_HHZ、V_VMHZ、V_W、V_H、V_IL に入れる
| (udiv32 は d0、d2、d4 を壊すので、残す値は d3、d5〜d7 に置く)
calc_rates:
	move.w	2(%a3),%d3		| R20
	moveq	#3,%d0
	and.w	%d3,%d0			| bit 1-0: 分周
	lea	div15(%pc),%a0
	move.l	#38864000,%d5
	btst	#4,%d3
	beq.s	1f
	move.l	#69552000,%d5
	lea	div31(%pc),%a0
	btst	#1,SYSPORT7		| HRL
	beq.s	1f
	lea	div31hrl(%pc),%a0
1:	moveq	#0,%d1
	move.b	(%a0,%d0.w),%d1
	move.l	%d5,%d0
	bsr	udiv32
	move.l	%d0,%d5			| ドットクロック (Hz)
	moveq	#0,%d6
	move.b	5(%a3),%d6		| R00 の下位 8 ビット
	addq.w	#1,%d6
	lsl.w	#3,%d6			| 1 ラスタのドット数
	move.l	%d6,%d0			| 水平周波数 (Hz、四捨五入)
	lsr.l	#1,%d0
	add.l	%d5,%d0
	move.l	%d6,%d1
	bsr	udiv32
	move.l	%d0,V_HHZ(%a5)
	move.w	12(%a3),%d7		| R04
	and.w	#0x3ff,%d7
	addq.w	#1,%d7			| 1 フレームのラスタ数 (16 より小さければ 16。pix68k と同じ)
	cmp.w	#16,%d7
	bcc.s	2f
	moveq	#16,%d7
2:	mulu	%d6,%d7			| 1 フレームのドット数 (2^21 まで)
	| hdmi_rate=auto の範囲: 1 フレーム (ドット数 / ドットクロック) が 16.0ms 以上 20.5ms 以下
	|   16.0ms 以上: ドット数 x 125 >= ドットクロック x 2、20.5ms 以下: ドット数 x 2000 <= ドットクロック x 41
	moveq	#0,%d2
	move.l	%d7,%d0
	lsl.l	#7,%d0
	sub.l	%d7,%d0
	sub.l	%d7,%d0
	sub.l	%d7,%d0			| ドット数 x 125
	move.l	%d5,%d1
	add.l	%d1,%d1			| ドットクロック x 2
	cmp.l	%d1,%d0
	bcs.s	8f
	move.l	%d7,%d0
	lsl.l	#4,%d0			| 16
	move.l	%d0,%d1
	add.l	%d1,%d1			| 32
	add.l	%d0,%d1			| 48
	move.l	%d7,%d0
	lsl.l	#8,%d0
	lsl.l	#3,%d0			| 2048
	sub.l	%d1,%d0			| ドット数 x 2000 (2^32 未満)
	move.l	%d5,%d1
	lsl.l	#5,%d1			| 32
	move.l	%d5,%d4
	lsl.l	#3,%d4			| 8
	add.l	%d4,%d1
	add.l	%d5,%d1			| ドットクロック x 41
	cmp.l	%d1,%d0
	bhi.s	8f
	moveq	#1,%d2
8:	move.l	%d2,V_HDMI(%a5)
	move.l	%d5,%d0
	move.l	%d7,%d1
	bsr	udiv32			| d0 = 垂直周波数の整数部、d2 = 余り
	mulu	#1000,%d0
	move.l	%d0,%d6
	move.l	%d2,%d0			| 余り x 1000 (余りは 2^21 未満なので 32 ビットに収まる) + 四捨五入の分
	lsl.l	#3,%d0			| 8r
	move.l	%d0,%d1
	lsl.l	#7,%d1			| 1024r
	sub.l	%d0,%d1
	add.l	%d0,%d0
	sub.l	%d0,%d1			| 1024r - 8r - 16r = 1000r
	move.l	%d7,%d0
	lsr.l	#1,%d0
	add.l	%d1,%d0
	move.l	%d7,%d1
	bsr	udiv32
	add.l	%d6,%d0
	move.l	%d0,V_VMHZ(%a5)
	| 表示の大きさ (pix68k の Video::screenSize() と同じ)
	moveq	#0,%d0
	move.b	11(%a3),%d0		| R03
	moveq	#0,%d1
	move.b	9(%a3),%d1		| R02
	sub.w	%d1,%d0
	bpl.s	3f
	moveq	#0,%d0
3:	lsl.l	#3,%d0
	move.l	%d0,V_W(%a5)
	moveq	#0,%d0
	move.w	18(%a3),%d0		| R07
	and.w	#0x3ff,%d0
	move.w	16(%a3),%d1		| R06
	and.w	#0x3ff,%d1
	sub.w	%d1,%d0
	bpl.s	4f
	moveq	#0,%d0
4:	move.w	%d3,%d1
	lsr.w	#2,%d1
	and.w	#3,%d1			| R20 の bit 3-2 (VD)
	moveq	#0,%d2
	btst	#4,%d3
	beq.s	5f
	cmp.w	#2,%d1			| 31kHz: VD = %10 / %11 はインタレース、%00 は 2 ラスタで 1 ライン
	bcc.s	6f
	tst.w	%d1
	bne.s	7f
	lsr.l	#1,%d0
	bra.s	7f
5:	tst.w	%d1			| 15kHz: VD = %00 のほかはインタレース
	beq.s	7f
6:	add.l	%d0,%d0
	moveq	#1,%d2
7:	move.l	%d0,V_H(%a5)
	move.l	%d2,V_IL(%a5)
	rts
div31:		.dc.b	6, 3, 2, 2
div31hrl:	.dc.b	8, 4, 2, 2
div15:		.dc.b	8, 4, 2, 2

| GVRAM を描く。実画面 1024x1024、16 色では、CPU から見ると 1 ドットが 1 語 (下位 4 ビットが色) で、
| 1 ラインが 2048 バイト ($C00000-$DFFFFF の 1024 ライン)。BAND ラインまでは黒、そこから下は
| 白 16 ドット、黒 16 ドットのしまで、X = 0〜15 と 512〜527 は赤
draw_stripes:
	move.l	#GVRAM,%a0
	moveq	#0,%d0
	move.w	#BAND*2048/16-1,%d7
1:	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	dbra	%d7,1b
	move.l	#0x00010001,%d0		| 白 2 ドット
	moveq	#0,%d1
	move.l	#0x00020002,%d2		| 赤 2 ドット
	move.w	#1024-BAND-1,%d6
2:	moveq	#2-1,%d4		| 半分 (512 ドット) ずつ 2 回
3:	moveq	#7,%d5			| 左端の 16 ドットは赤
4:	move.l	%d2,(%a0)+
	dbra	%d5,4b
	moveq	#7,%d5
5:	move.l	%d1,(%a0)+
	dbra	%d5,5b
	moveq	#15-1,%d7		| 残りの 15 組 (白 16 ドット + 黒 16 ドット)
6:	moveq	#7,%d5
7:	move.l	%d0,(%a0)+
	dbra	%d5,7b
	moveq	#7,%d5
8:	move.l	%d1,(%a0)+
	dbra	%d5,8b
	dbra	%d7,6b
	dbra	%d4,3b
	dbra	%d6,2b
	rts

| V_ROW の行を書き直し、V_ROW を次の行へ進める (毎フレーム 1 行だけ書いて、1 フレームの処理を短くする)
draw_row:
	lea	V_BUF(%a5),%a4
	move.l	V_ROW(%a5),%d0
	move.l	%d0,-(%sp)
	bsr	mode_rec		| a3: いまのモードの表の項目
	move.l	(%sp)+,%d0
	add.w	%d0,%d0
	move.w	rows(%pc,%d0.w),%d0
	jsr	rows(%pc,%d0.w)
	| 行の残りを空白で埋めて出す
1:	lea	V_BUF+LINE_W(%a5),%a0
	cmp.l	%a0,%a4
	bcc.s	2f
	move.b	#' ',(%a4)+
	bra.s	1b
2:	clr.b	(%a4)
	moveq	#0,%d1
	move.l	V_ROW(%a5),%d2
	IOCS	_B_LOCATE
	lea	V_BUF(%a5),%a1
	IOCS	_B_PRINT
	move.l	V_ROW(%a5),%d0
	addq.w	#1,%d0
	cmp.w	#TEXT_ROWS,%d0
	bcs.s	3f
	moveq	#0,%d0
3:	move.l	%d0,V_ROW(%a5)
	rts

rows:	.dc.w	row_title-rows, row_mode-rows, row_size-rows, row_hz-rows, row_hdmi-rows
	.dc.w	row_frames-rows, row_time-rows, row_fps-rows, row_tone-rows

row_title:
	lea	s_title(%pc),%a0
	bra	buf_str
row_mode:				| "MODE 16/23 CRTMOD 16"、"MODE 20/23 C1 384x256 31k"
	lea	s_mode(%pc),%a0
	bsr	buf_str
	move.l	V_MODE(%a5),%d0
	moveq	#2,%d1
	bsr	buf_dec
	move.b	#'/',(%a4)+
	moveq	#NMODES-1,%d0
	moveq	#1,%d1
	bsr	buf_dec
	move.b	#' ',(%a4)+
	move.w	22(%a3),%d0		| C1〜C4 は名前
	bne.s	1f
	lea	s_crtmod(%pc),%a0
	bsr	buf_str
	moveq	#0,%d0
	move.b	(%a3),%d0
	moveq	#1,%d1
	bra	buf_dec
1:	lea	modes(%pc),%a0
	add.w	%d0,%a0
	bra	buf_str
row_size:				| "SIZE 768x512 R20=$0416" (インタレースは 512x512i)
	lea	s_size(%pc),%a0
	bsr	buf_str
	move.l	V_W(%a5),%d0
	moveq	#1,%d1
	bsr	buf_dec
	move.b	#'x',(%a4)+
	move.l	V_H(%a5),%d0
	moveq	#1,%d1
	bsr	buf_dec
	tst.l	V_IL(%a5)
	beq.s	1f
	move.b	#'i',(%a4)+
1:	lea	s_r20(%pc),%a0
	bsr	buf_str
	move.w	CRTC_R20,%d0
	bra	buf_hex4
row_hz:					| "H 31.500kHz V 55.458Hz"
	lea	s_h(%pc),%a0
	bsr	buf_str
	move.l	V_HHZ(%a5),%d0
	moveq	#1,%d1
	bsr	buf_fix3
	lea	s_khzv(%pc),%a0
	bsr	buf_str
	move.l	V_VMHZ(%a5),%d0
	moveq	#1,%d1
	bsr	buf_fix3
	lea	s_hz(%pc),%a0
	bra	buf_str
row_hdmi:				| "HDMI auto: 55.458Hz" か "HDMI auto: stays (no switch)"
	lea	s_hdmi(%pc),%a0
	bsr	buf_str
	tst.l	V_HDMI(%a5)
	beq.s	1f
	move.l	V_VMHZ(%a5),%d0
	moveq	#1,%d1
	bsr	buf_fix3
	lea	s_hz(%pc),%a0
	bra	buf_str
1:	lea	s_stays(%pc),%a0
	bra	buf_str
row_frames:				| "FRAMES      330" (モードを替えてから)
	lea	s_frames(%pc),%a0
	bsr	buf_str
	move.l	V_FRAMES(%a5),%d0
	moveq	#8,%d1
	bra	buf_dec
row_time:				| "TIME        12.34 s"
	lea	s_time(%pc),%a0
	bsr	buf_str
	move.l	V_T0(%a5),%d1
	bsr	elapsed
	moveq	#8,%d1
	bsr	buf_fix2
	lea	s_sec(%pc),%a0
	bra	buf_str
row_fps:				| "FPS         55.46" (モードを替えてからのフレームの数 / 経過時間)
	lea	s_fps(%pc),%a0
	bsr	buf_str
	move.l	V_TM(%a5),%d1
	bsr	elapsed
	tst.l	%d0
	beq.s	9f			| 測り始めたばかり
	move.l	%d0,%d3
	move.l	V_FRAMES(%a5),%d0
	cmp.l	#400000,%d0		| x 10000 があふれないうちだけ (55Hz で 2 時間)
	bcc.s	9f
	mulu	#10000,%d0		| フレームの数は 400000 未満だが mulu は 16 ビットなので分ける
	move.l	V_FRAMES(%a5),%d1
	swap	%d1
	mulu	#10000,%d1
	swap	%d1
	clr.w	%d1
	add.l	%d1,%d0
	move.l	%d3,%d1
	bsr	udiv32			| fps x 100 = フレーム x 10000 / (1/100 秒)
	moveq	#5,%d1
	bra	buf_fix2
9:	lea	s_dash(%pc),%a0
	bra	buf_str
row_tone:
	lea	s_toneoff(%pc),%a0
	tst.l	V_TONE(%a5)
	beq.s	1f
	lea	s_toneon(%pc),%a0
1:	bra	buf_str

| d0 = いまの _ONTIME - d1 (1/100 秒。0 時をまたいだら 1 日足す)
elapsed:
	move.l	%d1,-(%sp)
	IOCS	_ONTIME
	sub.l	(%sp)+,%d0
	bpl.s	1f
	add.l	#DAY_TICKS,%d0
1:	rts

| 入力バッファにキーがあれば取り出して処理する。ESC なら d0 = 1、ほかは d0 = 0
poll_key:
	IOCS	_B_KEYSNS
	tst.l	%d0
	beq.s	9f
	IOCS	_B_KEYINP
	cmp.b	#0x1b,%d0
	beq.s	8f
	cmp.b	#' ',%d0		| SPACE、+ (と、同じキーの ;) で次のモード
	beq.s	5f
	cmp.b	#'+',%d0
	beq.s	5f
	cmp.b	#';',%d0
	beq.s	5f
	cmp.b	#0x08,%d0		| BS、- で前のモード
	beq.s	6f
	cmp.b	#'-',%d0
	beq.s	6f
	move.b	%d0,%d1
	sub.b	#'1',%d1		| 1〜5 (小文字にそろえる前に見る。CTRL+Q などが数字にならないように)
	cmp.b	#5,%d1
	bcs.s	7f
	or.b	#0x20,%d0		| 英字は小文字にそろえる
	cmp.b	#'t',%d0
	beq.s	tone
	bra.s	9f
5:	move.l	V_MODE(%a5),%d0
	addq.l	#1,%d0
	cmp.l	#NMODES,%d0
	bcs.s	4f
	moveq	#0,%d0
	bra.s	4f
6:	move.l	V_MODE(%a5),%d0
	subq.l	#1,%d0
	bpl.s	4f
	moveq	#NMODES-1,%d0
	bra.s	4f
7:	and.w	#0xff,%d1
	moveq	#0,%d0
	move.b	presets(%pc,%d1.w),%d0
4:	bsr	set_mode
	bra.s	9f
presets:	.dc.b	16, 0, 2, 1, 3	| 1〜5 のキーで飛ぶモード
	.even
8:	moveq	#1,%d0
	rts
9:	moveq	#0,%d0
	rts

tone:
	eor.l	#1,V_TONE(%a5)
	moveq	#8,%d1			| キーオン ($78: 4 つのスロット) / キーオフ
	moveq	#OPM_CH,%d2
	tst.l	V_TONE(%a5)
	beq.s	1f
	or.b	#0x78,%d2
1:	IOCS	_OPMSET
	moveq	#0,%d0
	rts

| OPM のチャンネル OPM_CH を 440Hz のサイン波にする (CON = 7、M1 だけ TL = 8 で鳴らし、ほかは TL = 127)
opm_init:
	moveq	#8,%d1			| キーオフ
	moveq	#OPM_CH,%d2
	IOCS	_OPMSET
	lea	opm_regs(%pc),%a2
1:	moveq	#0,%d1
	move.b	(%a2)+,%d1
	beq.s	2f
	moveq	#0,%d2
	move.b	(%a2)+,%d2
	add.w	#OPM_CH,%d1
	IOCS	_OPMSET
	bra.s	1b
2:	rts

| 文字列 a0 を a4 に写す (0 は写さない)
buf_str:
	move.b	(%a0)+,%d0
	beq.s	1f
	move.b	%d0,(%a4)+
	bra.s	buf_str
1:	rts

| d0 を 10 進で、d1 桁以上 (左を空白で埋める) で a4 に書く
buf_dec:
	lea	-12(%sp),%sp
	move.l	%sp,%a1			| 下の桁から積む
	moveq	#0,%d3
1:	bsr	div10
	add.b	#'0',%d2
	move.b	%d2,(%a1)+
	addq.w	#1,%d3
	tst.l	%d0
	bne.s	1b
2:	cmp.w	%d1,%d3
	bcc.s	3f
	move.b	#' ',(%a4)+
	subq.w	#1,%d1
	bra.s	2b
3:	move.b	-(%a1),(%a4)+
	subq.w	#1,%d3
	bne.s	3b
	lea	12(%sp),%sp
	rts

| d0 (100 倍の値) を "整数.小数 2 桁" で、整数部を d1 桁以上にして a4 に書く
buf_fix2:
	bsr	div10
	move.w	%d2,-(%sp)		| 小数 2 桁目
	bsr	div10
	move.w	%d2,-(%sp)		| 小数 1 桁目
	bsr	buf_dec
	move.b	#'.',(%a4)+
	move.w	(%sp)+,%d0
	add.b	#'0',%d0
	move.b	%d0,(%a4)+
	move.w	(%sp)+,%d0
	add.b	#'0',%d0
	move.b	%d0,(%a4)+
	rts

| d0 (1000 倍の値) を "整数.小数 3 桁" で、整数部を d1 桁以上にして a4 に書く
buf_fix3:
	bsr	div10
	move.w	%d2,-(%sp)		| 小数 3 桁目
	bsr	buf_fix2
	move.w	(%sp)+,%d0
	add.b	#'0',%d0
	move.b	%d0,(%a4)+
	rts

| d0 = d0 / 10、d2 = 余り (32 ビット。d1 は壊さない)
div10:
	move.l	%d0,%d2
	clr.w	%d2
	swap	%d2
	divu	#10,%d2			| 上位 16 ビット / 10
	move.l	%d2,-(%sp)		| 下位語: 上位の商
	move.w	%d0,%d2			| 上位の余り:下位 16 ビット
	divu	#10,%d2
	move.l	(%sp)+,%d0
	swap	%d0
	move.w	%d2,%d0			| 商 = 上位の商:下位の商
	clr.w	%d2
	swap	%d2
	rts

| d0 = d0 / d1 (32 ビットどうし、符号なし。d1 は 0 でないこと)
udiv32:
	moveq	#0,%d2			| 余り
	moveq	#31,%d4
1:	add.l	%d0,%d0
	addx.l	%d2,%d2
	cmp.l	%d1,%d2
	bcs.s	2f
	sub.l	%d1,%d2
	addq.l	#1,%d0
2:	dbra	%d4,1b
	rts

| d0.w を "$" と 16 進 4 桁で a4 に書く
buf_hex4:
	move.b	#'$',(%a4)+
	moveq	#3,%d2
1:	rol.w	#4,%d0
	move.w	%d0,%d1
	and.w	#15,%d1
	move.b	hexdig(%pc,%d1.w),(%a4)+
	dbra	%d2,1b
	rts
hexdig:	.ascii	"0123456789ABCDEF"

| モードの表 (1 項目 REC バイト): _CRTMOD の番号 (C1〜C4 はもとにするモード)、予備、R20 (bit 7-0)、R00〜R08、
| 名前の位置 (modes から。0 なら "CRTMOD n")。CRTMOD 0〜18 は X68000 の IPL ROM、19 は X68030 の IPL ROM 1.3 の
| _CRTMOD の表と同じ値 (4〜15 は色数だけが違い、CRTC の値は 0〜3 と同じ)。
| C1〜C4 は CRTMOD の値をもとに、表示の範囲 (R02/R03、R06/R07) か 1 フレームのラスタ数 (R04) を変えたもの:
|   C1 384x256 31kHz: CRTMOD 0 の水平 (512 ドットのドットクロック) の表示を左右 8 文字ずつ狭め、垂直は 256 ライン (2 ラスタで 1 ライン)
|   C2 512x240 15kHz: CRTMOD 1 の水平と CRTMOD 3 の垂直 (インタレースでない 240 ライン)
|   C3 576x512 31kHz: CRTMOD 0 の表示を左右 4 文字ずつ広げる (横 72 文字)
|   C4 512x512 31kHz 50Hz: CRTMOD 0 の 1 フレームを 630 ラスタにする (31.5kHz / 630 = 50.0Hz)
modes:
	.dc.b	0, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x0011, 0x0051, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 0
	.dc.b	1, 0
	.dc.w	0x05, 0x004b, 0x0003, 0x0005, 0x0045, 0x0103, 0x0002, 0x0010, 0x0100, 0x002c, 0	| CRTMOD 1
	.dc.b	2, 0
	.dc.w	0x10, 0x002d, 0x0004, 0x0006, 0x0026, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 2
	.dc.b	3, 0
	.dc.w	0x00, 0x0025, 0x0001, 0x0000, 0x0020, 0x0103, 0x0002, 0x0010, 0x0100, 0x0024, 0	| CRTMOD 3
	.dc.b	4, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x0011, 0x0051, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 4
	.dc.b	5, 0
	.dc.w	0x05, 0x004b, 0x0003, 0x0005, 0x0045, 0x0103, 0x0002, 0x0010, 0x0100, 0x002c, 0	| CRTMOD 5
	.dc.b	6, 0
	.dc.w	0x10, 0x002d, 0x0004, 0x0006, 0x0026, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 6
	.dc.b	7, 0
	.dc.w	0x00, 0x0025, 0x0001, 0x0000, 0x0020, 0x0103, 0x0002, 0x0010, 0x0100, 0x0024, 0	| CRTMOD 7
	.dc.b	8, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x0011, 0x0051, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 8
	.dc.b	9, 0
	.dc.w	0x05, 0x004b, 0x0003, 0x0005, 0x0045, 0x0103, 0x0002, 0x0010, 0x0100, 0x002c, 0	| CRTMOD 9
	.dc.b	10, 0
	.dc.w	0x10, 0x002d, 0x0004, 0x0006, 0x0026, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 10
	.dc.b	11, 0
	.dc.w	0x00, 0x0025, 0x0001, 0x0000, 0x0020, 0x0103, 0x0002, 0x0010, 0x0100, 0x0024, 0	| CRTMOD 11
	.dc.b	12, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x0011, 0x0051, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 12
	.dc.b	13, 0
	.dc.w	0x05, 0x004b, 0x0003, 0x0005, 0x0045, 0x0103, 0x0002, 0x0010, 0x0100, 0x002c, 0	| CRTMOD 13
	.dc.b	14, 0
	.dc.w	0x10, 0x002d, 0x0004, 0x0006, 0x0026, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 14
	.dc.b	15, 0
	.dc.w	0x00, 0x0025, 0x0001, 0x0000, 0x0020, 0x0103, 0x0002, 0x0010, 0x0100, 0x0024, 0	| CRTMOD 15
	.dc.b	16, 0
	.dc.w	0x16, 0x0089, 0x000e, 0x001c, 0x007c, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, 0	| CRTMOD 16
	.dc.b	17, 0
	.dc.w	0x16, 0x00af, 0x000f, 0x001f, 0x009f, 0x01d0, 0x0007, 0x0020, 0x01c8, 0x001b, 0	| CRTMOD 17
	.dc.b	18, 0
	.dc.w	0x1a, 0x00af, 0x000f, 0x001f, 0x009f, 0x01d0, 0x0007, 0x0020, 0x01c8, 0x001b, 0	| CRTMOD 18
	.dc.b	19, 0
	.dc.w	0x17, 0x0063, 0x000b, 0x000d, 0x005d, 0x020c, 0x0001, 0x0021, 0x0201, 0x001b, 0	| CRTMOD 19
	.dc.b	2, 0
	.dc.w	0x11, 0x005b, 0x0009, 0x0019, 0x0049, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, n_c1-modes	| C1
	.dc.b	3, 0
	.dc.w	0x01, 0x004b, 0x0003, 0x0005, 0x0045, 0x0103, 0x0002, 0x0010, 0x0100, 0x002c, n_c2-modes	| C2
	.dc.b	0, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x000d, 0x0055, 0x0237, 0x0005, 0x0028, 0x0228, 0x001b, n_c3-modes	| C3
	.dc.b	0, 0
	.dc.w	0x15, 0x005b, 0x0009, 0x0011, 0x0051, 0x0275, 0x0005, 0x0028, 0x0228, 0x001b, n_c4-modes	| C4
	.if	(. - modes) != REC * NMODES
	.err
	.endif
n_c1:	.asciz	"C1 384x256 31k"
n_c2:	.asciz	"C2 512x240 15k"
n_c3:	.asciz	"C3 576x512 31k"
n_c4:	.asciz	"C4 512x512 31k 50Hz"
	.even

| OPM のレジスタ (チャンネル 0 のときの番号、値)。番号 0 で終わり。スロットは +0 M1、+8 M2、+16 C1、+24 C2
opm_regs:
	.dc.b	0x20, 0xc7		| RL = 両方、FB = 0、CON = 7
	.dc.b	0x28, 0x48		| KC: オクターブ 4 の G
	.dc.b	0x30, 5<<2		| KF = 5
	.dc.b	0x38, 0x00		| PMS = 0、AMS = 0
	.dc.b	0x40, 0x01, 0x48, 0x01, 0x50, 0x01, 0x58, 0x01	| DT1 = 0、MUL = 1
	.dc.b	0x60, 0x08, 0x68, 0x7f, 0x70, 0x7f, 0x78, 0x7f	| TL: M1 だけ鳴らす
	.dc.b	0x80, 0x1f, 0x88, 0x1f, 0x90, 0x1f, 0x98, 0x1f	| KS = 0、AR = 31
	.dc.b	0xa0, 0x00, 0xa8, 0x00, 0xb0, 0x00, 0xb8, 0x00	| AMS-EN = 0、D1R = 0
	.dc.b	0xc0, 0x00, 0xc8, 0x00, 0xd0, 0x00, 0xd8, 0x00	| DT2 = 0、D2R = 0
	.dc.b	0xe0, 0x0f, 0xe8, 0x0f, 0xf0, 0x0f, 0xf8, 0x0f	| D1L = 0、RR = 15
	.dc.b	0

s_inuse:	.asciz	"RATECHK: graphic screen is in use (IOCS _TGUSEMD)\r\n"
s_title:	.asciz	"RATECHK SPC/BS 1-5 MODE T TONE"
s_mode:		.asciz	"MODE "
s_crtmod:	.asciz	"CRTMOD "
s_size:		.asciz	"SIZE "
s_r20:		.asciz	" R20="
s_h:		.asciz	"H "
s_khzv:		.asciz	"kHz V "
s_hz:		.asciz	"Hz"
s_hdmi:		.asciz	"HDMI auto: "
s_stays:	.asciz	"stays (no switch)"
s_frames:	.asciz	"FRAMES "
s_time:		.asciz	"TIME  "
s_sec:		.asciz	" s"
s_fps:		.asciz	"FPS      "
s_dash:		.asciz	"  ---"
s_toneoff:	.asciz	"TONE OFF"
s_toneon:	.asciz	"TONE 440Hz ON (OPM KC48 KF05)"

	.even
vars:	.space	V_SIZE
