| KEYCHK.R: X68000 のキー入力を確かめるプログラム (#491)。Human68k の上で動かす。
| テキスト画面が 96 桁 x 31 行 (Human68k の既定) であることを前提にしている (表は 88 桁、DOWN: の行は 93 桁まで使う)。
|
|   - IOCS の _BITSNS で 16 グループ x 8 ビット (キーコード $00-$7F) を読み、押しているキーを表の中で反転して出す
|   - IOCS の _B_KEYSNS / _B_KEYINP で入力バッファの中身を取り出し、スキャンコード (上位バイト)、文字コード
|     (下位バイト)、_B_SFTSNS の値を下の欄に 1 行ずつ出す。キーを押した (_BITSNS で見える) のに欄に出なければ
|     文字にならなかったということ
|   - ESC を 2 秒押し続けると終わる (ESC そのものも確かめられるように)
|
| 再配置のない .R 形式 (読み込んだ先頭から実行する) なので、番地は PC 相対か、a5 (変数の先頭) からの相対で書く。
| 組み方は tools/keycheck/build.sh。
|
| キーコードと配置は Inside X68000 の PDF 362 ページ (印刷 358 ページ) の図 6「キー配列とキーコード」と、
| pix68k の src/x68k/keyboard.cpp の対応表に合わせた。
| IOCS コールの番号と引数は Inside X68000 に一覧がないので出典はなく、ホスト版の pix68k で本物の IPL ROM と
| Human68k 3.02 を使って動かし、期待どおりの値が返るのを確かめた (tests/x68k/keycheck.sh)。

	.text

| IOCS コール
_B_KEYINP	= 0x00
_B_KEYSNS	= 0x01
_B_SFTSNS	= 0x02
_BITSNS		= 0x04
_B_PUTC		= 0x20
_B_PRINT	= 0x21
_B_COLOR	= 0x22
_B_LOCATE	= 0x23
_B_CLR_ST	= 0x2a
_ONTIME		= 0x7f
_OS_CURON	= 0xae
_OS_CUROFF	= 0xaf

| 画面の配置
TABLE_Y		= 3		| 表の 1 行目 (グループ 0)
CELL_W		= 11		| 表の 1 マスの幅 (キーコード 2 桁 + 空白 + 名前 8 文字)
DOWN_Y		= 20		| 押しているキーの一覧の行
LOG_Y		= 22		| 入力の欄の 1 行目
LOG_ROWS	= 8		| 2 のべきにする (and で余りを取る)
ESC_HOLD	= 200		| ESC を押し続けて終わるまでの時間 (1/100 秒)
DAY_TICKS	= 8640000	| _ONTIME の 1 日分 (1/100 秒)

| 変数 (a5 からの位置)
V_OLD		= 0		| 前に読んだ _BITSNS の 16 バイト
V_NEW		= 16		| 今回読んだ 16 バイト
V_ESCT		= 32		| ESC を押し始めた時刻 (_ONTIME)。-1 なら押していない
V_LOGN		= 36		| 入力の欄に出した数
V_SIZE		= 40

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
	moveq	#-1,%d0
	move.l	%d0,V_ESCT(%a5)
	| 最初に全部のマスを描かせるため、V_OLD を $FF にしておく (draw_table は V_NEW と違うグループだけを描く)
	move.l	%a5,%a0
	moveq	#3,%d0
2:	move.l	#-1,(%a0)+
	dbra	%d0,2b

	IOCSL	_OS_CUROFF
	moveq	#2,%d1
	IOCS	_B_CLR_ST
	moveq	#2,%d1			| 黄色
	IOCS	_B_COLOR
	moveq	#0,%d1
	moveq	#0,%d2
	IOCS	_B_LOCATE
	lea	s_title(%pc),%a1
	IOCS	_B_PRINT
	moveq	#3,%d1			| 白
	IOCS	_B_COLOR
	moveq	#0,%d1
	moveq	#1,%d2
	IOCS	_B_LOCATE
	lea	s_help(%pc),%a1
	IOCS	_B_PRINT
	moveq	#0,%d1
	moveq	#LOG_Y-1,%d2
	IOCS	_B_LOCATE
	lea	s_loghead(%pc),%a1
	IOCS	_B_PRINT
	bsr	read_keys
	bsr	draw_table		| V_OLD が $FF なので全部描く (押していないキーは反転しない)

main_loop:
	bsr	read_keys
	bsr	draw_table
	bsr	poll_input
	bsr	check_esc
	tst.l	%d0
	beq.s	main_loop

	| 終わる: ESC を離すまで待ち (押したままだとキーリピートの ESC がコマンドラインに入る)、入力バッファを空にし、
	| 画面を消してカーソルを戻す
	moveq	#0,%d1
	moveq	#DOWN_Y,%d2
	IOCS	_B_LOCATE
	lea	s_release(%pc),%a1
	IOCS	_B_PRINT
2:	moveq	#0,%d1
	IOCS	_BITSNS
	btst	#1,%d0
	bne.s	2b
3:	IOCS	_B_KEYSNS
	tst.l	%d0
	beq.s	4f
	IOCS	_B_KEYINP
	bra.s	3b
4:	moveq	#3,%d1
	IOCS	_B_COLOR
	moveq	#2,%d1
	IOCS	_B_CLR_ST
	IOCSL	_OS_CURON
	.dc.w	0xff00			| DOS _EXIT

| _BITSNS で 16 グループを V_NEW に読む
read_keys:
	lea	V_NEW(%a5),%a2
	moveq	#0,%d3
1:	move.l	%d3,%d1
	IOCS	_BITSNS
	move.b	%d0,(%a2)+
	addq.w	#1,%d3
	cmp.w	#16,%d3
	bne.s	1b
	rts

| V_OLD と違うグループの行を描き直し、変わっていれば押しているキーの一覧も書き直す。最後に V_OLD = V_NEW
draw_table:
	moveq	#0,%d6			| 変わったグループがあれば 1
	moveq	#0,%d3			| グループ
1:	move.b	V_NEW(%a5,%d3.w),%d4
	cmp.b	V_OLD(%a5,%d3.w),%d4
	beq.s	3f
	moveq	#1,%d6
	moveq	#0,%d5			| ビット
2:	bsr	draw_cell
	addq.w	#1,%d5
	cmp.w	#8,%d5
	bne.s	2b
	move.b	%d4,V_OLD(%a5,%d3.w)
3:	addq.w	#1,%d3
	cmp.w	#16,%d3
	bne.s	1b
	tst.w	%d6
	beq.s	9f
	bsr	draw_down
9:	rts

| 表の 1 マス (グループ d3、ビット d5、そのグループの値 d4) を描く
draw_cell:
	move.w	%d5,%d1
	mulu	#CELL_W,%d1
	move.w	%d3,%d2
	add.w	#TABLE_Y,%d2
	IOCS	_B_LOCATE
	moveq	#3,%d1			| 押していなければ白
	btst	%d5,%d4
	beq.s	1f
	moveq	#3+8,%d1		| 押していれば白の反転
1:	IOCS	_B_COLOR
	move.w	%d3,%d0
	lsl.w	#3,%d0
	add.w	%d5,%d0			| キーコード
	move.w	%d0,-(%sp)
	bsr	put_hex2
	moveq	#' ',%d1
	IOCS	_B_PUTC
	move.w	(%sp)+,%d0
	bsr	put_name
	moveq	#3,%d1
	IOCS	_B_COLOR
	moveq	#' ',%d1		| マスの間の空白は反転しない
	IOCS	_B_PUTC
	rts

| 押しているキーの一覧 (DOWN: 34 70 ...) を書き直す
draw_down:
	moveq	#0,%d1
	moveq	#DOWN_Y,%d2
	IOCS	_B_LOCATE
	lea	s_down(%pc),%a1
	IOCS	_B_PRINT
	moveq	#6,%d7			| 書いた文字数 ("DOWN: ")
	moveq	#0,%d3			| キーコード
1:	move.w	%d3,%d0
	lsr.w	#3,%d0
	move.b	V_NEW(%a5,%d0.w),%d0
	move.w	%d3,%d1			| データレジスタへの btst はビット番号を 32 で割った余りを使うので、下位 3 ビットに切る
	and.w	#7,%d1
	btst	%d1,%d0
	beq.s	3f
	cmp.w	#90,%d7			| 行からあふれる分は出さない
	bcc.s	3f
	move.w	%d3,%d0
	bsr	put_hex2
	moveq	#' ',%d1
	IOCS	_B_PUTC
	addq.w	#3,%d7
3:	addq.w	#1,%d3
	cmp.w	#128,%d3
	bne.s	1b
4:	cmp.w	#93,%d7			| 行の残りを消す
	bcc.s	5f
	moveq	#' ',%d1
	IOCS	_B_PUTC
	addq.w	#1,%d7
	bra.s	4b
5:	rts

| 入力バッファにあるものを全部取り出して欄に出す
poll_input:
	IOCS	_B_KEYSNS
	tst.l	%d0
	beq.s	9f
	IOCS	_B_KEYINP
	move.w	%d0,%d4			| 上位バイト: スキャンコード、下位バイト: 文字コード
	IOCS	_B_SFTSNS
	move.w	%d0,%d5
	bsr	log_line
	bra.s	poll_input
9:	rts

| 欄に 1 行書く (d4: _B_KEYINP の値、d5: _B_SFTSNS の値)
| 形式: "#0012 SCAN 34 _ RO       CHAR 5F _  SFT 0001  >" (離したときは名前のあとに UP)
| 行は LOG_ROWS 行を順に使い、いま書いた行の終わりに > を付け、前の行の > を消す
log_line:
	move.l	V_LOGN(%a5),%d0		| 前の行の > を消す
	beq.s	1f
	subq.l	#1,%d0
	and.w	#LOG_ROWS-1,%d0		| LOG_ROWS は 2 のべき
	moveq	#0,%d2
	move.w	%d0,%d2
	add.w	#LOG_Y,%d2
	moveq	#LOG_MARK_X,%d1
	IOCS	_B_LOCATE
	moveq	#' ',%d1
	IOCS	_B_PUTC
1:	move.l	V_LOGN(%a5),%d0
	and.w	#LOG_ROWS-1,%d0		| 書く行
	moveq	#0,%d2
	move.w	%d0,%d2
	add.w	#LOG_Y,%d2
	moveq	#0,%d1
	IOCS	_B_LOCATE
	moveq	#'#',%d1
	IOCS	_B_PUTC
	move.l	V_LOGN(%a5),%d0
	bsr	put_hex4
	lea	s_scan(%pc),%a1
	IOCS	_B_PRINT
	move.w	%d4,%d0
	lsr.w	#8,%d0
	move.w	%d0,-(%sp)
	bsr	put_hex2
	moveq	#' ',%d1
	IOCS	_B_PUTC
	move.w	(%sp)+,%d0
	and.w	#0x7f,%d0		| 名前の表は $00-$7F
	bsr	put_name
	lea	s_make(%pc),%a1		| bit 7 が立っていれば離したとき (SHIFT などは離したときも入る)
	btst	#15,%d4
	beq.s	5f
	lea	s_break(%pc),%a1
5:	IOCS	_B_PRINT
	lea	s_char(%pc),%a1
	IOCS	_B_PRINT
	move.w	%d4,%d0
	bsr	put_hex2
	moveq	#' ',%d1
	IOCS	_B_PUTC
	moveq	#0,%d1
	move.b	%d4,%d1
	cmp.b	#0x20,%d1		| そのまま出せる 1 バイトの文字 ($20-$7E、半角カタカナ $A1-$DF) だけ出す
	bcs.s	1f
	cmp.b	#0x7f,%d1
	bcs.s	2f
	cmp.b	#0xa1,%d1
	bcs.s	1f
	cmp.b	#0xe0,%d1
	bcs.s	2f
1:	moveq	#'-',%d1
2:	IOCS	_B_PUTC
	lea	s_sft(%pc),%a1
	IOCS	_B_PRINT
	move.w	%d5,%d0
	bsr	put_hex4
	lea	s_mark(%pc),%a1
	IOCS	_B_PRINT
	addq.l	#1,V_LOGN(%a5)
	rts
LOG_MARK_X	= 46			| > を書く桁: "#0012 SCAN 34 _ RO       CHAR 5F _  SFT 0001  " の長さ

| ESC (キーコード $01、グループ 0 のビット 1) を ESC_HOLD より長く押していれば d0 = 1
check_esc:
	btst	#1,V_NEW(%a5)
	bne.s	1f
	moveq	#-1,%d0
	move.l	%d0,V_ESCT(%a5)
	moveq	#0,%d0
	rts
1:	IOCS	_ONTIME
	move.l	V_ESCT(%a5),%d1
	bpl.s	2f
	move.l	%d0,V_ESCT(%a5)		| 押し始め
	moveq	#0,%d0
	rts
2:	sub.l	%d1,%d0
	bpl.s	3f
	add.l	#DAY_TICKS,%d0		| 0 時をまたいだ
3:	cmp.l	#ESC_HOLD,%d0
	scc	%d0
	and.l	#1,%d0
	rts

| d0.b を 16 進 2 桁で出す
put_hex2:
	move.w	%d0,-(%sp)
	lsr.b	#4,%d0
	bsr.s	put_digit
	move.w	(%sp)+,%d0
put_digit:
	and.w	#15,%d0
	move.b	hexdig(%pc,%d0.w),%d1
	and.w	#0xff,%d1
	IOCS	_B_PUTC
	rts
hexdig:	.ascii	"0123456789ABCDEF"

| d0.w を 16 進 4 桁で出す
put_hex4:
	move.w	%d0,-(%sp)
	lsr.w	#8,%d0
	bsr.s	put_hex2
	move.w	(%sp)+,%d0
	bra.s	put_hex2

| キーコード d0 ($00-$7F) の名前を 8 文字で出す
put_name:
	lea	names(%pc),%a1
	and.w	#0x7f,%d0
	lsl.w	#3,%d0
	add.w	%d0,%a1
	moveq	#7,%d2
1:	moveq	#0,%d1
	move.b	(%a1)+,%d1
	IOCS	_B_PUTC
	dbra	%d2,1b
	rts

s_title:	.asciz	"KEYCHK: X68000 key test"
s_help:		.asciz	"Table: key code + name, reversed while pressed (IOCS _BITSNS).  Hold ESC 2 s to quit."
s_loghead:	.asciz	"Input buffer (IOCS _B_KEYINP): SCAN = upper byte, CHAR = lower byte, SFT = _B_SFTSNS"
s_down:		.asciz	"DOWN: "
s_release:	.asciz	"Release ESC to quit."
s_scan:		.asciz	" SCAN "
s_make:		.asciz	"  "
s_break:	.asciz	"UP"
s_char:		.asciz	" CHAR "
s_sft:		.asciz	"  SFT "
s_mark:		.asciz	"  >"

	.even
| キーコード $00-$7F の名前 (8 文字ずつ)。T はテンキー
names:
	.ascii	"        "	| $00
	.ascii	"ESC     "	| $01
	.ascii	"1 !     "	| $02
	.ascii	"2 \"     "	| $03
	.ascii	"3 #     "	| $04
	.ascii	"4 $     "	| $05
	.ascii	"5 %     "	| $06
	.ascii	"6 &     "	| $07
	.ascii	"7 '     "	| $08
	.ascii	"8 (     "	| $09
	.ascii	"9 )     "	| $0A
	.ascii	"0       "	| $0B
	.ascii	"- =     "	| $0C
	.ascii	"^ ~     "	| $0D
	.ascii	"\\ |     "	| $0E
	.ascii	"BS      "	| $0F
	.ascii	"TAB     "	| $10
	.ascii	"Q       "	| $11
	.ascii	"W       "	| $12
	.ascii	"E       "	| $13
	.ascii	"R       "	| $14
	.ascii	"T       "	| $15
	.ascii	"Y       "	| $16
	.ascii	"U       "	| $17
	.ascii	"I       "	| $18
	.ascii	"O       "	| $19
	.ascii	"P       "	| $1A
	.ascii	"@ `     "	| $1B
	.ascii	"[ {     "	| $1C
	.ascii	"RETURN  "	| $1D
	.ascii	"A       "	| $1E
	.ascii	"S       "	| $1F
	.ascii	"D       "	| $20
	.ascii	"F       "	| $21
	.ascii	"G       "	| $22
	.ascii	"H       "	| $23
	.ascii	"J       "	| $24
	.ascii	"K       "	| $25
	.ascii	"L       "	| $26
	.ascii	"; +     "	| $27
	.ascii	": *     "	| $28
	.ascii	"] }     "	| $29
	.ascii	"Z       "	| $2A
	.ascii	"X       "	| $2B
	.ascii	"C       "	| $2C
	.ascii	"V       "	| $2D
	.ascii	"B       "	| $2E
	.ascii	"N       "	| $2F
	.ascii	"M       "	| $30
	.ascii	", <     "	| $31
	.ascii	". >     "	| $32
	.ascii	"/ ?     "	| $33
	.ascii	"_ RO    "	| $34
	.ascii	"SPACE   "	| $35
	.ascii	"HOME    "	| $36
	.ascii	"DEL     "	| $37
	.ascii	"ROLLUP  "	| $38
	.ascii	"ROLLDN  "	| $39
	.ascii	"UNDO    "	| $3A
	.ascii	"LEFT    "	| $3B
	.ascii	"UP      "	| $3C
	.ascii	"RIGHT   "	| $3D
	.ascii	"DOWN    "	| $3E
	.ascii	"CLR     "	| $3F
	.ascii	"T/      "	| $40
	.ascii	"T*      "	| $41
	.ascii	"T-      "	| $42
	.ascii	"T7      "	| $43
	.ascii	"T8      "	| $44
	.ascii	"T9      "	| $45
	.ascii	"T+      "	| $46
	.ascii	"T4      "	| $47
	.ascii	"T5      "	| $48
	.ascii	"T6      "	| $49
	.ascii	"T=      "	| $4A
	.ascii	"T1      "	| $4B
	.ascii	"T2      "	| $4C
	.ascii	"T3      "	| $4D
	.ascii	"TENTER  "	| $4E
	.ascii	"T0      "	| $4F
	.ascii	"T,      "	| $50
	.ascii	"T.      "	| $51
	.ascii	"KIGOU   "	| $52
	.ascii	"TOUROKU "	| $53
	.ascii	"HELP    "	| $54
	.ascii	"XF1     "	| $55
	.ascii	"XF2     "	| $56
	.ascii	"XF3     "	| $57
	.ascii	"XF4     "	| $58
	.ascii	"XF5     "	| $59
	.ascii	"KANA    "	| $5A
	.ascii	"ROMAJI  "	| $5B
	.ascii	"CODE    "	| $5C
	.ascii	"CAPS    "	| $5D
	.ascii	"INS     "	| $5E
	.ascii	"HIRA    "	| $5F
	.ascii	"ZENKAKU "	| $60
	.ascii	"BREAK   "	| $61
	.ascii	"COPY    "	| $62
	.ascii	"F1      "	| $63
	.ascii	"F2      "	| $64
	.ascii	"F3      "	| $65
	.ascii	"F4      "	| $66
	.ascii	"F5      "	| $67
	.ascii	"F6      "	| $68
	.ascii	"F7      "	| $69
	.ascii	"F8      "	| $6A
	.ascii	"F9      "	| $6B
	.ascii	"F10     "	| $6C
	.ascii	"        "	| $6D
	.ascii	"        "	| $6E
	.ascii	"        "	| $6F
	.ascii	"SHIFT   "	| $70
	.ascii	"CTRL    "	| $71
	.ascii	"OPT.1   "	| $72
	.ascii	"OPT.2   "	| $73
	.ascii	"        "	| $74
	.ascii	"        "	| $75
	.ascii	"        "	| $76
	.ascii	"        "	| $77
	.ascii	"        "	| $78
	.ascii	"        "	| $79
	.ascii	"        "	| $7A
	.ascii	"        "	| $7B
	.ascii	"        "	| $7C
	.ascii	"        "	| $7D
	.ascii	"        "	| $7E
	.ascii	"        "	| $7F
	.if	(. - names) != 1024
	.err
	.endif

	.even
vars:	.space	V_SIZE
