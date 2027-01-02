# ホスト版のコマンドラインオプション

ホスト版 (`pix68k`、SDL2) のオプションの一覧。ベアメタル版には設定ファイル (`pix68k.cfg`) があり、ホスト版は `--config` で同じ形式のファイルを読む。設定ファイルの項目は [config-reference.md](config-reference.md) と README の表を参照。

- コマンドラインは設定ファイルより優先する。
- 設定ファイルのキーと同じ項目は、表の「設定ファイルのキー」の列に書いた。値は設定ファイルと同じ。
- 設定ファイルの `on` / `off` を反対の値にするオプションがある項目は、`--no-fpu` と `--fpu` のように 2 つを並べて書いた。並べていない項目は、設定ファイルで変える。
- 知らないオプションや範囲の外の値などの間違いは、メッセージを出して終了コード 2 で終わる。`--press` の知らないキーは、警告を出して飛ばす。
- 実行例: `pix68k -r C:\x68k\rom -0 game.xdf --vol master=-6`

```
pix68k [-r ROM のディレクトリ] [-0 FD0] [-1 FD1] [-h HDF] [その他]
```

## 目次

1. [ROM とディスク](#rom-とディスク)
2. [本体と CPU](#本体と-cpu)
3. [速さ](#速さ)
4. [SRAM](#sram)
5. [拡張ボード](#拡張ボード)
6. [画面の出し方](#画面の出し方)
7. [音と MIDI](#音と-midi)
8. [入力 (ジョイスティック、キー)](#入力-ジョイスティックキー)
9. [設定メニュー (F12)](#設定メニュー-f12)
10. [設定ファイルと起動の組み合わせ](#設定ファイルと起動の組み合わせ)
11. [試験、診断用](#試験診断用)
12. [画面のないところで使う (CI 用)](#画面のないところで使う-ci-用)

## ROM とディスク

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `-r DIR` | - | `IPLROM.DAT` と `CGROM.DAT` の場所 (既定 `~/.cache/pix68k/rom`) |
| `--ipl FILE` | - | IPL ROM のファイル (既定は `-r` の場所の `IPLROM.DAT`、X68030 は `IPLROM30.DAT`、060turbo は `IPLROM060.DAT`、なければ `IPLROM30.DAT`) |
| `-0 FILE`、`-1 FILE` | `fd0`、`fd1` | フロッピーディスクのイメージ (XDF / DIM / D88)。書き込めるが、既定ではファイルに書き戻さない |
| `-h FILE` | `hd0` | SASI のハードディスクのイメージ (HDF、256 バイト / レコード) を ID 0 につなぐ。名前が `.hds` なら、SASI ポートにつないだ SCSI のハードディスク (512 バイト / ブロック) |
| `--write-back` | - | ディスク (FD、HD) に書き込まれていたら、終了時にイメージのファイルを書き換える (設定ファイルの `write_back` はベアメタル版だけの項目で、ホスト版は読まない) |
| `--read-only` | - | ディスク (FD、HD) を書き込み禁止にする |
| `--sc ID FILE` | `sc0`〜`sc6` | SCSI のハードディスクのイメージ (HDS、512 バイト / ブロック) を SCSI ID (0〜6) につなぐ。外付け SCSI ボードがあればそちら、なければ内蔵 SCSI (X68030 と 060turbo) |
| `--cd FILE` | `cd` | CD-ROM のイメージ (ISO、または CUE シートと BIN / WAV) を SCSI の CD-ROM 装置としてつなぐ (読み出しだけ)。つなぐ先は `--sc` と同じ。CUE のオーディオのトラックは PLAY AUDIO で再生できる |
| `--cd-id N` | `cd_id` | `--cd` の SCSI ID (0〜6、既定 6) |
| `--image-dir DIR` | - | メニューでディスクのイメージを選ぶディレクトリ (既定は `--config` のディレクトリ、なければ `~/.cache/pix68k/disk`) |
| `--state-dir DIR` | - | ステートのファイル (`state0.p68`〜`state9.p68` と、上書きする前の控え `state0.bak`〜`state9.bak`) の場所 (既定 `~/.cache/pix68k`) |
| `--fuk SPEC` | `fuk` | FUK (USB でつなぐ実物の FDC と FDD) を内蔵の FDC の代わりに使う。`on` で Linux のポートの名前から探し、`PORT_A,PORT_B` でシリアルポートの名前を指定。使っている間は `-0` / `-1` のイメージを使わず、ステートは保存できない ([fuk.md](fuk.md)) |
| `--fuk-lead US` | `fuk_lead` | FUK から読んだデータを X68000 に渡し始めるまでの時間 (マイクロ秒、0〜200000。既定の 0 は自動。[fuk.md](fuk.md)) |
| `--fuk-read N FILE` | - | FUK のドライブ N (0〜3) のディスク (2HD) を XDF の FILE に読み出して終わる (`--fuk` も要る。ディスクには書かない。FILE があれば上書きしない) |

## 本体と CPU

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--cpu 68000\|68030\|68060` | `cpu` | 68030 なら X68030 (25MHz、68882)。68060 なら 060turbo (50MHz)。IPL ROM と SRAM の既定のファイルが変わる ([x68030.md](x68030.md)、[060turbo.md](060turbo.md)) |
| `--clock MHZ` | `clock` | CPU のクロック。68000 は 10、16 (既定)、24。68060 は 25 から 196 (既定 50。実機の 060turbo は 50)。CPU に合わないクロックは警告を出して既定にする |
| `--ram MB` | `ram` | 本体のメモリ (1〜12MB、既定 4MB) |
| `--high-mem MB` | `high_mem` | X68030 のハイメモリ (`$01000000` から、最大 16MB) |
| `--local-mem MB` | `local_mem` | 060turbo のローカルメモリ (`$10000000` から、最大 256MB、既定 128MB) |
| `--cpu32-core C` | `cpu32_core` | 68030 と 68060 の CPU コア。`prev` (既定) は今までのコア、`yac68k` は yac68k のコア。`yac68k` で保存したステートは `prev` では読めない ([yac68k-cpu32.md](yac68k-cpu32.md)) |
| `--cpu060-wait W` | `cpu060_wait` | `cpu32_core=yac68k` の 68060 のバスの時間。`estimate` (既定)、`none`、ns の値 7 つを `,` で区切ったもの ([yac68k-cpu32.md](yac68k-cpu32.md)) |
| `--no-fpu`、`--fpu` | `fpu030` | 68030 の FPU (68882) を使わない / 使う (既定は使う) |
| `--bus-sync-sprite` | `bus_sync_sprite` | X68030 と 060turbo で、スプライト (`$EB0000`〜`$EBFFFF`) の読み書きも I/O と同じ 1.6 マイクロ秒ごとの区切りにそろえる (既定はそろえない) |
| `--fc2-cut` | `cut_fc2_pin` | FC2 ピンをカットした本体にする。CPU のアクセスにスーパーバイザ保護が働かなくなる (NetBSD/x68k の X サーバ向け) |
| `--internal-scsi auto\|on\|off` | `internal_scsi` | 内蔵 SCSI のある機種か (既定 `auto`)。内蔵 SCSI の ROM がないときの `$FC0000`〜`$FDFFFF` が、`on` ではバスエラー、`off` では IPL ROM と同じ内容になる。`auto` は、`cpu=68000` で、IPL ROM がシャープが公開した XVI か Compact のものと同じファイルでなければ `off` と同じ (SRAM の ROM 起動の番地が `$FC0000`〜`$FDFFFF` のときはバスエラー)。XVI、Compact と、`cpu=68000` 以外では `on` と同じ。内蔵 SCSI のある機種でも、一覧にない IPL ROM (SUPER など) を内蔵 SCSI の ROM なしで使うと、IPL ROM と同じ内容になることがある。それで困るときは `on` にする。見え方の違う設定で保存したステートは読めない。v0.2.13 までに保存したステートは、`auto` で保存したものとして扱う。このうち、`cpu=68000` で、内蔵 SCSI の ROM がなく、IPL ROM が一覧 (EXPERT、XVI、Compact) になく、SRAM の ROM 起動の番地が `$FC0000`〜`$FDFFFF` の外のものは、この範囲の見え方が保存したときと違うことがある (どちらだったかはステートから分からない)。読んだときにログに 1 行出す。読んだあとにソフトが止まるときは、ディスクから起動し直す。起動し直しても止まるときは `on` にする (`on` では、このステートは読めない) |
| `--sprite-ram 32k\|64k` | `sprite_ram` | スプライトのメモリの量。`64k` でスプライトのメモリを増設した状態にする (PCG を 512 個にする改造) |
| `--time N` | - | RTC の時刻を、地方時の 1970-01-01 00:00:00 から N 秒の時刻から始める (ホストの時間帯は見ない。既定はホストの今の地方時) |

## 速さ

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--no-wait` | - | 実時間に合わせず、できるだけ速く動かす |
| `--max-speed` | `max_speed` | CPU の命令を、実時間に間に合う範囲で一番速く動かす (周辺機器と画面は実時間のまま)。終わるときに速さを出す |
| `--speed060 N` | `speed060` | 古い書き方。060turbo のクロックを `--clock` × N / 100 (MHz。四捨五入して 25 から 196) に読み替える (5〜6400、既定 100)。`--max-speed-limit` も、上限の速さが同じになるよう読み替える |
| `--max-speed-limit N` | `max_speed_limit` | 060turbo で `--max-speed` が上げる速さの上限 (同じ単位。0〜6400。既定の 0 は上限なし) |

## SRAM

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--sram FILE` | `sram` | SRAM の保存先 (既定 `~/.cache/pix68k/sram.dat`。68030 は `sram30.dat`、060turbo は `sram060.dat`)。起動時に読み、書き換えられていたら終了時に書く |
| `--sram-dir DIR` | `sram_dir` | SRAM の保存先のディレクトリ。ファイル名は CPU ごとに `sram.dat`、`sram30.dat`、`sram060.dat`。ディレクトリは作らないので、先に作っておく。強い順に `--sram`、`--sram-dir`、`sram=`、`sram_dir=`。`sram=` と `sram_dir=` はホスト版だけで、組み合わせ (`--profile`) の指定が pix68k.cfg より優先する |
| `--no-sram` | - | SRAM のファイルを読み書きしない |
| `--sram-memsize fix\|keep` | `sram_memsize` | `fix` (既定) は起動のたびに、SRAM のメインメモリの容量を `--ram` の値に書き換える。`keep` は SRAM の値のまま |
| `--sram-boot DEV` | `sram_boot` | 起動のたびに SRAM の起動装置を書き換える (`std`、`hd0`〜`hd15`、`scsi0`〜`scsi6`、`2hd0`〜`2hd3`、`rom$XXXXXX`、`ram$XXXXXX`。既定 `keep` は変えない) |
| `--no-boot-warn`、`--boot-warn` | `boot_warn` | SRAM からの起動と、FD のブートセクタの書き換えを知らせない / 知らせる (既定は知らせる) |

SRAM を保存しない場合 (どれも警告を出す):

- 指定したファイルがあるのに、SRAM のファイルとして読めないとき (動かしている間にそうなったときも同じ)。間違えて指した別のファイルを壊さないため、終了時にも書き換えない。壊れた SRAM のファイルを作り直すときは、そのファイルを消してから起動する
- 設定ファイルの `sram=` か `sram_dir=` に使えない行があるとき (値が空、127 バイトを超えるなど)。ほかの保存先は使わない。`--sram` か `--sram-dir` を付ければ、そちらを使う
- 設定ファイルのディレクトリやファイル名を足したパスが 1023 バイトを超えるとき

## 拡張ボード

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--scsi-ex`、`--no-scsi-ex` | `scsi_ex` | 外付け SCSI ボード (CZ-6BS1 相当) をつなぐ / つながない。ROM は `-r` の場所の `SCSIEXROM.DAT` |
| `--scsi-ex-rom FILE` | `scsi_ex_rom` | 外付け SCSI ボードの ROM のファイル。指定すると `--scsi-ex` も付けたことになる |
| `--fpu-board [N]`、`--no-fpu-board` | `fpu_board` | 数値演算プロセッサボード (CZ-6BP1 相当、MC68881) をつなぐ (`$E9E000`)。続けて 2 を書くと 2 枚目も `$E9E080` につなぐ |
| `--mercury`、`--no-mercury` | `mercury` | まーきゅりーゆにっと (16 ビットの PCM と YMF288 2 個、`$ECC080`) をつなぐ / 外す |
| `--mercury-rhythm DIR` | `mercury_rhythm` | YMF288 のリズム音源の WAV (`2608_BD.WAV` など 6 つ) を置いたディレクトリ。指定すると `--mercury` も付けたことになる。なければ ROM のディレクトリから探す |
| `--neptune`、`--no-neptune` | `neptune` | ネットワークボード Neptune-X (NE2000 互換、`$ECE000`) をつなぐ / 外す |
| `--neptune-link L` | `neptune_link` | フレームの送受信の先 (`echo` (既定)、`loopback`、`pcap:IF`、`tap:NAME`、`nat`)。`--neptune` も付けたことになる |
| `--neptune-mac M` | `neptune_mac` | ボードの MAC アドレス (既定 `02:68:6b:00:00:01`) |
| `--rs232c SPEC` | `rs232c` | RS-232C (SCC のチャネル A) の相手。`tcp:PORT` で 127.0.0.1 の PORT に待ち受け、`tcp:ADDR:PORT` で ADDR に待ち受ける。`off` (既定) はつながない |
| `--stereo off\|sbs` | `stereo` | 立体視端子 (3D スコープ) を使うソフトの絵の出し方。`sbs` は左右の目の絵を左右に並べて出す |
| `--stereo-swap`、`--no-stereo-swap` | `stereo_swap` | 左右の目を入れ替える / 入れ替えない |
| `--ts6bga 0\|1\|2` | - | TS-6BGA 互換のグラフィックボードの VRAM の窓を `$EE0000` (1) か `$EF0000` (2) に置く。0 (既定) はつながない ([ts6bga.md](ts6bga.md)) |
| `--midi`、`--no-midi` | `midi` | MIDI ボード CZ-6BM1 (YM3802、`$EAFA00`) をつなぐ / 外す |

## 画面の出し方

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--window-size WxH` | - | 起動したときのウィンドウの大きさ (`1280x960` のように書く。320x240〜7680x4320、既定 768x512)。タイトルバーと枠は含まない。Mac の Retina など、OS が画面を拡大して出しているときは、拡大する前の大きさ。起動したあとも、ふつうに大きさを変えられる |
| `--fullscreen` | - | 枠なしのフルスクリーンで起動する。動いている間は Alt + Enter (Mac は option + return) で切り替える (下の「フルスクリーン」) |
| `--video-scale S` | `video_scale` | X68000 の画面の拡大の仕方。`off`、`integer`、`aspect` (既定)、`full` ([README の「画面の出し方」](../README.md#画面の出し方-video_scalevideo_filter)) |
| `--video-filter F` | `video_filter` | ブラウン管のように見せる効果。`scanline`、`curve`、`mask` を `,` でつなぐか、`arcade_crt` (Mac の Apple シリコンと、AVX2、FMA、F16C に対応した x86_64 の CPU。[video.md](video.md))。`none` (既定) で効果なし。モニタの枠 (`cz-600de`、`cz-600db`) はベアメタル版だけ |
| `--arcade-crt-glow G` | `arcade_crt_glow` | `video_filter=arcade_crt` の、明るい所のまわりに広がる光の強さ。`normal` (既定)、`strong` ([video.md](video.md)) |
| `--scale-up F` | `scale_up` | 拡大して出すときの補間。`nearest`、`linear`、`sharp` (既定) |
| `--scale-down F` | `scale_down` | 縮小して出すときの補間。`nearest`、`linear`、`area` (既定) |
| `--osd M` | `osd` | 画面の右上の数字 (fps、速さなど)。`on` (既定) は X68000 の画面の外の余白に入るときだけ出し、`fps` は余白がなければ重ねて出す。`off` は出さない |
| `--message TEXT` | - | ウィンドウの左上に TEXT (UTF-8、`\n` は改行) を重ねて出す。1 行は半角 10 桁、4 行まで |
| `--message-sec N` | - | `--message` が消えるまでの秒数 (0〜86400、既定 10。0 なら出したまま) |

### フルスクリーン

- Alt + Enter は、設定メニューを開いていても使える。Alt は左右どちらでもよい。テンキーの Enter では切り替わらない。この Enter は X68000 にもメニューにも渡さない。Alt は X68000 の XF1 (左) / XF5 (右) なので、先に押した Alt は X68000 に届く (離せば、離したことも届く)。
- 戻すと、フルスクリーンにする前のウィンドウの大きさになる。メニューの Restart や Boot profile で起動し直したあともフルスクリーンのままだが、そこから戻すと `--window-size` の大きさ (なければ 768x512) になる。
- Alt + Enter を別の機能に使うウィンドウマネージャでは、キーが pix68k に届かない。そのときは `--fullscreen` で起動する。
- Linux の X11 でウィンドウマネージャを動かしていないときは、フルスクリーンにしてもウィンドウの大きさが変わらない。`--window-size` に画面の大きさを書いて起動する。

## 音と MIDI

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--no-audio` | - | 音を出さない (`--no-wait` のときも出さない) |
| `--wav FILE` | - | 音を出す代わりに、48kHz の WAV に書く (`--no-wait` でも書ける) |
| `--vol NAME=dB` | `vol_opm` など | 音量。NAME は `opm`、`adpcm`、`mercury`、`ymf288`、`midi`、`cd`、`master`。dB は -40〜12 の整数か `off` (既定 0)。何度でも書ける。設定ファイルでは `vol_opm=-6` のように書く |
| `--midi-out OUT` | `midi_out` | MIDI の音源。`sf2` (既定)、`mt32`、`sc55`、`host` (ホスト OS の MIDI 出力デバイス)、`uart` (ベアメタル版向け。バイト列を `--midi-dump` に書く)、`usb` (ベアメタル版だけ。ホスト版では知らせて鳴らさない。USB MIDI の機器には `host` で送る)、`none` (捨てる) |
| `--midi-sf2 FILE` | `midi_sf2` | SoundFont (SF2)。`--midi` と `--midi-out sf2` も付けたことになる |
| `--midi-voices N` | `midi_voices` | SoundFont の同時に鳴らすボイスの数 (4〜256、既定 48) |
| `--midi-mt32-ctrl FILE`、`--midi-mt32-pcm FILE` | `midi_mt32_ctrl`、`midi_mt32_pcm` | MT-32 / CM-32L の CONTROL と PCM の ROM。`--midi` と `--midi-out mt32` も付けたことになる |
| `--midi-sc55 DIR` | `midi_sc55` | SC-55mkII の 5 つの ROM を置いたディレクトリ。`--midi` と `--midi-out sc55` も付けたことになる |
| `--midi-host-port list\|N\|NAME` | `midi_host_port` | `--midi-out host` の出力デバイス。`list` は一覧を出して終わる。N は番号、NAME は名前の一部。`--midi` と `--midi-out host` も付けたことになる |
| `--midi-uart-family gs\|mt32` | `midi_uart_family` | `--midi-out uart` と `host` の先の音源 (既定 `gs`)。止めるバイトが変わる |
| `--midi-delay MS` | `midi_host_delay` | Linux の `--midi-out host` で、MIDI をそのフレームが鳴る時刻より何 ms 遅らせるか (0〜500、既定 0) |
| `--midi-dump FILE` | - | MIDI のバイト列をファイルに書く (試験用) |

## 入力 (ジョイスティック、キー)

| オプション | 設定ファイルのキー | 内容 |
|---|---|---|
| `--joy-keys` | - | カーソルキーと Z / X をジョイスティック 1 (上下左右とトリガ A / B) にする。これらのキーは X68000 のキーボードには送らない |
| `--joy-menu-ok circle\|cross` | `joy_menu_ok` | ソニーのゲームパッド (DualShock、DualSense) の、設定メニューの決定のボタン。`circle` (既定) は ○ が決定で × が戻る、`cross` はその逆。△ と □、ゲームのトリガは変わらない |
| `--joy1 D`、`--joy2 D` | `joy1`、`joy2` | ジョイスティックのポート 1 / 2 につなぐもの。`digital` (既定)、`cyber` (サイバースティックのアナログモード。[cyberstick.md](cyberstick.md))、`capcom` と `megadrive` (6 ボタンのコントローラー。[six-button-pad.md](six-button-pad.md)) |
| `--joy1-map M`、`--joy2-map M` | `joy1_map`、`joy2_map` | `capcom` か `megadrive` にしたポートで、ゲームパッドの位置ごとに送るボタン (例: `"right:b down:c left:a"`。[six-button-pad.md](six-button-pad.md)) |
| `--cyber-swap` | `cyber_swap` | サイバースティックのポートで、左スティックをスティック、右スティックの上下をスロットルにする |
| `--cyber-invert-y` | `cyber_invert_y` | サイバースティックのポートで、スティックの上下を反転する |
| `--cursor-numpad`、`--no-cursor-numpad` | `cursor_numpad` | カーソルキーを、テンキーの 8 / 2 / 4 / 6 (上 / 下 / 左 / 右) として X68000 に送る / 送らない (既定は送らない。[keyboard.md](keyboard.md)) |
| `--cyber-usb-deadzone N` | `cyber_usb_deadzone` | USB の CYBER STICK の、スティックの遊び (%、0〜50、既定 12。[cyberstick.md](cyberstick.md)) |
| `--cyber-debug` | - | サイバースティックの軸の値を標準エラーに出す (環境変数 `PIX68K_CYBER_DEBUG` でも同じ) |

## 設定メニュー (F12)

実行中に F12 (か Scroll Lock、Application、Menu) を押すと、画面の上に設定メニューが開く。開いている間は X68000 を止め、キーも X68000 には送らない。ホスト版では F12 をメニューに使うので、X68000 の XF2 は F12 では打てない (JIS キーボードの無変換で打てる)。ウィンドウを左クリックするとマウスを X68000 のマウスにする (中ボタンのクリックか Ctrl + Alt で戻る)。

| キー | 操作 |
|---|---|
| ↑ ↓ | 項目を選ぶ (押し続けると繰り返す) |
| ← → | 値を変える |
| Enter | 決める (値の項目は → と同じ) |
| Esc、BS | 戻る、閉じる |
| Alt + Enter | フルスクリーンを切り替える |
| Shift + F12 | 音を鳴らしたまま音量を変えるミキサーを開く、閉じる |

- メニューは、コマンドラインで指定した値を反映して出す。**Restart** しても、コマンドラインの指定は残る (メニューで替えた項目は、替えた値になる)。
- 値を変えただけでは保存しない。**Save settings** で `--config` のファイルに書く (`--config` を付けていなければ保存できない)。`--profile` を付けたときは、ネットワークや画面の出し方などの共通の項目を `--config` のファイルに、ほかの項目を `pix68k-NAME.cfg` に書く。共通の項目でも、`pix68k-NAME.cfg` に行があればそちらに書く。保存していない変更があるまま閉じようとすると、尋ねる。コマンドラインで指定しただけの、電源を入れ直す項目の値は書かない (すぐに反映する項目は、出ている値を書く)。
- 電源を入れ直さないと反映されない項目は、動いている値と違うとき項目の横に `*` が付く。**Restart** で反映する (設定ファイルには書かない)。
- 画面の出し方、画面の隅の数字 (OSD)、音量、サイバースティックの設定は、変えるとすぐに反映する。

### 項目

設定メニューは、よく使う項目を最初のページに置き、ほかを State、Disks / SCSI、Input、Display、Sound、System のページに分けている (どの項目がどのページにあるかは [settings-menu.md](settings-menu.md))。

| 項目 | 設定ファイルのキー | 内容 |
|---|---|---|
| FD0、FD1 | `fd0`、`fd1` | ディスクの入れ替えと取り出し (ファイルの一覧から選ぶ) |
| HD0 (SASI)、CD-ROM | `hd0`、`cd` | ハードディスクと CD-ROM のイメージ |
| CPU、Clock | `cpu`、`clock` | CPU の種類とクロック (Clock は 68000 と 68060 のとき) |
| RAM、High memory、Local memory | `ram`、`high_mem`、`local_mem` | メモリの量 (High memory は 68030、Local memory は 68060 のとき) |
| Max speed | `max_speed` | 実時間に間に合う範囲で一番速く動かす |
| SCSI board、SC0〜SC6 | `scsi_ex`、`sc0`〜`sc6` | 外付け SCSI ボード (68000 のとき) と、SCSI のハードディスクのイメージ |
| Input | - | 入力 (ジョイスティックとカーソルキー) のページを開く |
| Boards | - | 拡張ボードのページを開く |
| Display | - | 画面の出し方のページを開く (値は「aspect + scanline,curve」のようにまとめて出す) |
| Sound mixer | `vol_*` | ミキサーのページを開く |
| USB audio | `usb_audio` | USB DAC に音を出す (ベアメタル版の Raspberry Pi 4 / 400 / 5 だけ) |
| OSD | `osd` | 画面の右上の数字。`off`、`on`、`fps` |
| Load state、Save state、State slot | - | ステートの保存と読み込み (スロット 0〜9) |
| Reset | - | X68000 をリセットする |
| Save settings | - | 設定ファイルに保存する。「Overwrite」はいまのファイルに書き、「Save as new」は `--config` のディレクトリに新しい組み合わせ `pix68k-NAME.cfg` を作ってそれに切り替える。次に起動するときは `--profile NAME` を付ける |
| Boot profile | - | 起動の組み合わせを選んで再起動する。ホスト版では、`--config` のディレクトリに `pix68k-NAME.cfg` があるときに出る。`--profile` をその組み合わせに替えて起動し直すので、ほかのコマンドラインの指定は組み合わせより優先する。設定は保存しない (残すなら、先に Save settings) |
| Restart | - | 電源を入れ直す |
| Close | - | メニューを閉じる |

### ページ

| ページ | 項目 |
|---|---|
| Input | Joystick 1、Joystick 2 (`joy1`、`joy2`。`digital`、Cyber Stick、Capcom 6B、Mega Drive)、Cyber Stick: swap sticks (`cyber_swap`)、Cyber Stick: invert Y (`cyber_invert_y`)、Cursor keys as numpad (`cursor_numpad`)、Menu OK button (`joy_menu_ok`) |
| Boards | FPU board (`fpu_board`)、Mercury Unit (`mercury`)、Neptune-X (`neptune`)、MIDI board (`midi`)、MIDI out (`midi_out`。MIDI board をつなぐときだけ)、MIDI device (`midi_usb_device`。MIDI out が USB MIDI のときだけ)、Sprite RAM (`sprite_ram`) |
| Display | Scale (`video_scale`。off、integer、aspect、full)、Scale up (`scale_up`。nearest、linear、sharp)、Scale down (`scale_down`。nearest、linear、area)、Scanlines、Curve、Mask、Arcade CRT (`video_filter`。それぞれ on / off。Arcade CRT は選べる環境だけ) |
| Sound mixer | OPM、ADPCM、Mercury PCM、YMF288、MIDI、CD、Master (`vol_*`。-40〜12dB、または off) |

音源の ROM や SoundFont のファイル名は、メニューでは変えない (設定ファイルかオプションで指定する)。

## 設定ファイルと起動の組み合わせ

| オプション | 内容 |
|---|---|
| `--config FILE` | 設定ファイル (ベアメタル版の `pix68k.cfg` と同じ形式と項目)。コマンドラインのほうが優先する。ファイル名の値は、`/` で始まらなければ設定ファイルのディレクトリから。メニューの Save settings はこのファイルに書く (`--profile` を付けたときは「[設定メニュー](#設定メニュー-f12)」を参照) |
| `--profile NAME` | 起動の組み合わせ (`--config` も要る)。`--config` のディレクトリの `pix68k-NAME.cfg` を、`--config` のファイルの共通の項目 (ネットワーク、画面の出し方など) に重ねて読む。`autotype=` があれば `--type` / `--type-after` にする |
| `--type TEXT` | 起動して `--type-after` フレーム (既定 900) たったら、TEXT をキーボードから打つ (`\n` は改行)。`autotype=` の代わり |
| `--type-after N` | `--type` を打ち始めるまでのフレーム数。設定ファイルの `autotype_wait=` (秒。55 フレーム / 秒で換算) と同じ |

## 試験、診断用

| オプション | 内容 |
|---|---|
| `--screenshot FILE` | 終了時の画面を PPM で書き出す |
| `--ts6bga-screenshot FILE` | 終了時の TS-6BGA の VRAM を、元の解像度の PPM で書き出す (`--ts6bga 1` か `2` も要る) |
| `--dump-text` | 終了時のテキスト画面を、読めた半角の字で書き出す |
| `--cpu-diagnostics` | 終了時に、CPU の状態を JSON で標準出力に出す (読み取りだけ) |
| `--test-pattern` | X68000 を動かさず、M0 のテストパターンを出す (キーを押すと色が変わる)。画面のオプションは `--window-size`、`--fullscreen`、`--scale-up`、`--scale-down` だけを使い、Alt + Enter では切り替わらない |
| `--message-dump FILE` | `--message` の字の絵 (1 倍) を PPM で書き出す |
| `--press KEYS` | `--press-after` 回 (既定 60) 回ってから、KEYS (コンマで区切ったキーの名前か usage の 16 進。例 `menu,down,enter`) を 2 回に 1 つずつ押して離す。`shift+` か `alt+` を前に付けると、左 Shift か左 Alt を押しながら押す |
| `--press-after N` | `--press` を始めるまでの回数 |
| `--pad-press LIST` | 仮想のゲームパッドをつなぎ、LIST (コンマで区切った `回:ボタン`) のとおりに押す。その回から、書いたボタン (`back`、`start`、`a`、`up`、`down` を `+` でつなぐ。`-` は全部離す) だけを押したままにする。例 `200:back,240:back+start,250:-` (SDL 2.0.14 から) |
| `--hold-key U:N` | N 回めから、usage が U (16 進) のキーを押したままにする (`e3` は OPT.1) |
| `--cyber-test P:Y,X,T,B` | サイバースティックにしたポート P (1 か 2) の軸 (0〜255) とボタン (16 進) を、この値に固定する |

## 画面のないところで使う (CI 用)

| オプション | 内容 |
|---|---|
| `--frames N` | X68000 の N フレーム分動かしたら終わる。`SDL_VIDEODRIVER=dummy` と組み合わせる |

例: `SDL_VIDEODRIVER=dummy pix68k --frames 120 --no-wait --no-audio --no-sram --screenshot out.ppm`

## このファイルの更新

オプションを足したら、`host/main.cpp` の冒頭のコメントと、使い方の表示 (`usage:` で始まる文字列) と、この表をそろえて更新する。設定ファイルと同じ項目の名前は、`src/platform/settings.h` の `kSettingKeys` を参照。
