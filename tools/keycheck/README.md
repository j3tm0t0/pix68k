# KEYCHK.R: X68000 のキー入力の確認

Human68k で実行すると、いま押しているキーと、キーを押して IOCS の入力バッファに入ったもの (スキャンコードと文字コード) を画面に出す。
XF1〜XF5、かな、OPT.1 など、コマンドラインでは文字が出ないキーが X68000 に届いているかを見るのに使う。
ホスト版の pix68k で、Human68k 3.02 (ASK68K を常駐させたもの) から動かして確かめた。実機の X68000 では試していない。

## 画面

```
KEYCHK: X68000 key test
Table: key code + name, reversed while pressed (IOCS _BITSNS).  Hold ESC 2 s to quit.

00         01 ESC     02 1 !     03 2 "     04 3 #     05 4 $     06 5 %     07 6 &
...
70 SHIFT   71 CTRL    72 OPT.1   73 OPT.2   74         75         76         77
78         79         7A         7B         7C         7D         7E         7F

DOWN: 34 70
Input buffer (IOCS _B_KEYINP): SCAN = upper byte, CHAR = lower byte, SFT = _B_SFTSNS
#0000 SCAN 34 _ RO       CHAR 00 -  SFT 0000
#0001 SCAN 70 SHIFT      CHAR 00 -  SFT 0001
#0002 SCAN 34 _ RO       CHAR 5F _  SFT 0001  >
```

- 上の表: X68000 のキーコード $00〜$7F と名前。押している間、そのマスを反転して出す。IOCS の `_BITSNS` で
  16 グループ (1 グループ 8 キー) を読んでいて、表の 1 行が 1 グループ。名前の `T` はテンキー
  (`T7` はテンキーの 7)、`RO` は ろ、`HIRA` は ひらがな、`ZENKAKU` は 全角
- `DOWN:` の行: いま押しているキーのキーコード (小さい順)
- 下の欄: IOCS の `_B_KEYSNS` と `_B_KEYINP` で入力バッファから取り出したもの。1 回取り出すごとに 1 行で、
  最後に書いた行の終わりに `>` を付ける (8 行を順に使い回す)
  - `#` のあとは何回目か (16 進)
  - `SCAN` は `_B_KEYINP` の値の上位バイト (スキャンコード) とその名前。bit 7 が立っていれば離したときで、名前のあとに `UP` を付ける。
    SHIFT、CTRL、OPT.1、OPT.2 は押したときも離したときも入る
  - `CHAR` は下位バイト (文字コード) と、その文字 ($20〜$7E と半角カタカナ $A1〜$DF のときだけ。ほかは `-`)
  - `SFT` は取り出したときの `_B_SFTSNS` の値 (bit 0 が SHIFT、bit 1 が CTRL、bit 2 が OPT.1、bit 3 が OPT.2 など)

表で反転したのに欄に何も出なければ、キーは X68000 に届いているが入力バッファには入らなかった。
欄に出て `CHAR 00` なら、スキャンコードは入ったが文字にはならなかった。

ESC を 2 秒押し続けると終わる (ESC を短く押すだけなら、ほかのキーと同じく表と欄に出る)。
ESC を離すまで待ってから、入力バッファを空にして画面を消し、コマンドラインに戻る。

## 使い方

1. テキスト画面が 96 桁の状態 (Human68k の既定) で使う。表は 88 桁、`DOWN:` の行は 93 桁まで使う
2. `KEYCHK.XDF` (下の「作り方」) を B: ドライブなどに入れる。中身は `KEYCHK.R` だけ。起動ディスクではない
3. Human68k のコマンドラインで `B:KEYCHK` (拡張子の `.R` は省ける) を打つ

pix68k では、HTTP の `/key` でキーを押したままにしたり、`/type` で文字を打ったりして、どう届くかを見られる
([network-api.md](../../docs/network-api.md))。たとえば JIS の ろ (USB の usage 0x87、X68000 のキーコード $34) を、
SHIFT なしと SHIFT ありで押す。`/key` は書き込みの扱いなので、`pix68k.cfg` に `net_allow=` か `net_token=` が要る
(どちらもなければ 403 で断られる。`net_token=` を書いたときは `-H 'X-Pix68k-Token: <トークン>'` を付ける):

```
curl -X POST 'http://<Pi の IP>/key?down=87'; curl -X POST 'http://<Pi の IP>/key?up'
curl -X POST 'http://<Pi の IP>/key?down=87&mod=02'; curl -X POST 'http://<Pi の IP>/key?up'
```

Raspberry Pi 400 のラズベリーのキーとの組み合わせは [keyboard.md](../../docs/keyboard.md) の表にある。

気をつけること:

- 下の欄は IOCS の `_B_KEYINP` の結果なので、FEP (かな漢字変換) が IOCS を横取りしていれば、その影響を受けるかもしれない
  (ASK68K を常駐させた状態では、FEP を動かさなければ普通に出た。CTRL + XF1 で ASK68K を動かしたときは試していない)。
  表は `_BITSNS` で、押しているキーの状態をそのまま読む
- OPT.1 と OPT.2 をいっしょに押すと、電卓 (IOCS か Human68k の機能) が画面の右下に出て、そのあとのキーを受け取る
- COPY を押すと、IOCS が画面をプリンタに印刷しようとする。プリンタがつながっていないと、エラーの窓が出て止まる
  (ホスト版で確かめた)
- SHIFT を押しながらテンキーを押すと、表では反転するが欄には出なかった (ホスト版、Human68k 3.02)

## 作り方

```
tools/keycheck/build.sh [出力のディレクトリ]
```

`keycheck.s` (68000 のアセンブリ、GNU as の書式) を組んで `KEYCHK.R` にし、それを入れた 2HD のイメージ `KEYCHK.XDF` を作る
(既定の出力先は `build/keycheck/`)。使うのは m68k の GNU binutils の as、objcopy、objdump (`m68k-xelf-` (elf2x68k)、Ubuntu の
`binutils-m68k-linux-gnu` の `m68k-linux-gnu-`、`m68k-elf-` のどれか。3 つがそろった組を使う)。

- `KEYCHK.R` は組んだものをコミットしてある。アセンブラがなくても `python3 -I tools/keycheck/make_xdf.py KEYCHK.XDF tools/keycheck/KEYCHK.R`
  でイメージを作れる
- `keycheck.s` を変えたら `tools/keycheck/build.sh --update` で `KEYCHK.R` を作り直してコミットする。`--update` なしでは、
  組んだものがコミットしてある `KEYCHK.R` と違えば失敗する (ctest の `keycheck_build`。アセンブラがなければ飛ばす)
- `.R` は再配置の情報を持たない形式 (読み込んだ先頭から実行する) なので、番地は PC 相対か、変数の先頭 (a5) からの相対で書く

ctest の `x68k_boot_keycheck` (`tests/x68k/keycheck.sh`) は、ホスト版で Human68k を起動して `KEYCHK.R` を動かし、ろ (SHIFT なしとあり)、
F11 (XF1)、SHIFT と ろ を押したままにしたときの `DOWN:` の行、ESC (約 1.8 秒では終わらず、約 2.3 秒で終わる) を確かめる。ROM と Human68k の起動ディスクがなければ飛ばす。

キーコードと配置は、Inside X68000 の PDF 362 ページ (印刷 358 ページ) の図 6「キー配列とキーコード」と、
`src/x68k/keyboard.cpp` の USB の usage からの対応表に合わせた。
