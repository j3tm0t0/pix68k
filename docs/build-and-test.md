# ビルドとテスト (ホスト)

ホスト版 (macOS / Linux、SDL2) のビルド、ctest と速さの測り方、オプション、入力、CI。

文中の #番号 は、開発用の非公開リポジトリの issue と PR の番号。

```sh
git submodule update --init # external/circle と external/yac68k (68000 のコア) を取る
tools/fetch_sst.sh          # 68000 のテスト (SingleStepTests) を ~/.cache/pix68k/sst に取得・変換
cmake -S . -B build
cmake --build build -j
(cd build && ctest)         # SingleStepTests と、例外・割り込みなどの単体テスト
./build/bench               # ホスト上での CPU コアの速度 (68000)
./build/cpu020_bench        # 68030 / 68060 のコアだけの速さ (周辺機器なし。--cpu 68030 で 68030)
./build/machine_bench --profile   # X68000 全体 (CPU、周辺機器、画面と音の合成) の速さと内訳
./build/pix68k -0 disk.xdf  # ホスト版 (SDL2)。X68000 を実時間で動かす。IPL ROM と CGROM は ~/.cache/pix68k/rom から読む (-r で変える。
                            # IPL ROM がなければテストパターンを出す)。オプションの一覧は host/main.cpp の先頭、入力は下の「ホスト版の入力」
```

68000 の CPU コアは submodule の `external/yac68k` (MIT) にある。CMake はそのソースの一覧 (`external/yac68k/yac68k.cmake`) を
`m68k` ライブラリに入れ、ベアメタル版の Makefile は `external/yac68k/yac68k.mk` を読む。単体試験の `cpu_test`、`cpu_divbcd_test` のソースも
`external/yac68k/tests` にある。SingleStepTests/680x0 の試験 (`sst68000`) は pix68k の `tests/sst` にある。

`tools/fetch_sst.sh` は `tools/sst_files.txt` にある版 (コミットの SHA) とファイルの一覧を使い、raw.githubusercontent.com から取る (一覧のファイルがそろわないか、取った中身が一覧と違えば失敗する)。もうあるファイルは、中身が一覧と同じなら取り直さない。一覧の作り直し方と確かめ方は `tools/make_sst_list.sh` の先頭にある。

ホスト版には SDL2 が要る (`brew install sdl2`)。見つからなければホスト版だけビルドしない。

Release のビルドは `-fomit-frame-pointer` を付ける (#224。aarch64 の GCC で命令数が 1% ほど減る)。`perf record -g` などでフレームポインタを
たどって呼び出し元を見たいときは、`cmake -S . -B build -DPIX68K_FRAME_POINTER=ON` でビルドする。

68030 / 68060 のコアを外した構成は `-DPIX68K_NO_CPU020=ON`、数値演算プロセッサボードを外した構成は `-DPIX68K_NO_FPU_BOARD=ON` でビルドする
(両方を付けてもよい)。外したものだけを使う試験は、登録しないか飛ばす。

Linux (Ubuntu 26.04 の GCC 15 で確かめている) では、次のパッケージを入れると同じ手順でビルドできる。

```sh
sudo apt install build-essential cmake ninja-build libsdl2-dev libasound2-dev python3
```

Windows では MSYS2 の UCRT64 端末でビルドできる。手元でビルドする人向けで、Windows 版はリリースに含めず、動作も保証しない。
こちらでは Windows の実機で動かしておらず、確かめているのは公開リポジトリの CI (`host-windows`) のビルドと ctest だけ。
ビルドの手順は x68k-xvi さんが用意したもの。

1. [MSYS2](https://www.msys2.org/) を入れ、スタートメニューの「MSYS2 UCRT64」で端末を開く
2. 要るパッケージを入れる (`git` と `diffutils` は、試験のスクリプトが使う)

   ```sh
   pacman -S git diffutils mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,SDL2,python}
   ```

3. ソースを取ってビルドする。改行を CRLF に変えられると sh の試験とスクリプトが動かないので、clone の前に
   `git config --global core.autocrlf false` にしておく

   ```sh
   git clone https://github.com/j3tm0t0/pix68k.git
   cd pix68k
   git submodule update --init --depth 1   # 68000 のコア (external/yac68k) はビルドに要る。Circle は試験 (circle_*_patch_test、fatfs_names_test など) が使う
   cmake -S . -B build -G Ninja -DPIX68K_REQUIRE_SDL2=ON
   cmake --build build
   ```

4. 試験を動かす (任意)。`tools/fetch_sst.sh` で SingleStepTests を取っておくと、`sst68000` も動く (取らなければ飛ばされる)

   ```sh
   (cd build && ctest -j 4 --output-on-failure)
   ```

libgcc と libstdc++ は静的にリンクするが、`build/pix68k.exe` を動かすには `SDL2.dll` が要る (UCRT64 端末の外から動かすときは、
`C:\msys64\ucrt64\bin` を PATH に足すか、`SDL2.dll` を `pix68k.exe` と同じフォルダに置く)。ROM や SRAM のファイルの既定の置き場所は、
ほかの OS と同じ `~/.cache/pix68k/` (環境変数 `HOME` がなければ `%USERPROFILE%\.cache\pix68k\`)。

日本語などを含むファイル名とフォルダ名も使える。`pix68k.exe` に埋め込んだマニフェスト (`host/windows/utf8.manifest`) で、
プロセスのコードページを UTF-8 にしているため。この設定は Windows 10 version 1903 以降でだけ有効になり、それより前の Windows では
ファイルとフォルダの名前を英数字にしておく。確かめたのは MSYS2 UCRT64 でビルドしたものだけで、下のクロスビルドの exe (C ランタイムが違う) では確かめていない。
設定ファイル (`pix68k.cfg` など) に日本語を含むパスを書くときは、ファイルを UTF-8 で保存する (Shift_JIS で保存するとパスが合わない)。
先頭の BOM はあってもなくてもよい。

Windows 版でも、RS-232C の TCP (`--rs232c`)、FUK (`--fuk`)、Neptune-X の `pcap:IF` と `nat` を使える。Windows 11 で試験 (下の 5 つ) は通したが、
FUK を実物の COM ポートでつないだことと、Npcap を入れて `pcap:IF` を使ったことはまだない。
FUK は `--fuk COM3,COM4` のように 2 本の COM ポートの名前を書く (`on` でポートを探すのは Linux だけ)。
`pcap:IF` は [Npcap](https://npcap.com/) の `wpcap.dll` を起動したあとに読み込む (ビルドに Npcap の SDK は要らない)。Npcap が入っていなければ、
そう知らせて `echo` で動く。IF は `\Device\NPF_{...}` の形の名前で、開けない名前やイーサネットでないインタフェースを書くと、Npcap が見つけたインタフェース (ループバックは除く) の名前を並べて終わる。
`host_serial_test`、`host_fuk_test` (pty の代わりに名前付きパイプの先に偽物の装置を置く)、FatFs を使う `fatfs_names_test` など 3 つの試験も、
Windows でビルドする。
`state_test` は Windows でも動くが、`alarm()` がないので、1 回ごとの 60 秒の打ち切りはせず、ctest の 600 秒の時間切れだけで止める。

Linux の上で MinGW-w64 を使って `pix68k.exe` をクロスビルドすることもできる (手順は `cmake/mingw-w64-x86_64.cmake` の先頭。試験は動かせない)。
開発用のリポジトリの CI の `mingw` の job は、この手順でホスト版と libretro のコアのビルドだけを確かめる。

CI は `.github/workflows/ci.yml`。開発用の非公開リポジトリでは持ち主の機械の self-hosted runner で動かし、公開リポジトリ (j3tm0t0/pix68k) に
書き出すときに、`ci.yml` を GitHub のホストの runner の設定に差し替える。公開リポジトリの CI の job は 5 つある。
IPL ROM、CGROM、ディスクのイメージは置いていないので、それが要る試験は飛ばされる。

- `host-linux` (Ubuntu、GCC): ホスト版のビルドと ctest、`pico_kbd` のホストの試験
- `host-macos` (macOS、clang): ホスト版のビルドと ctest
- `host-windows` (Windows、MSYS2 の UCRT64 の GCC): ホスト版と libretro のコアのビルドと ctest
- `pix68kcli` (Ubuntu、Go): HTTP の口を操作するコマンド (`tools/pix68kcli`) の go vet、go test、macOS / Linux / Windows 向けのクロスビルド
- `baremetal` (Ubuntu、`aarch64-linux-gnu-gcc`): ベアメタル版 (QEMU 用の Raspberry Pi 3、Raspberry Pi 3 の 68000 だけの版、Raspberry Pi 3、Raspberry Pi 4、Raspberry Pi 5) のビルドと、
  ROM の要らない QEMU での起動の確認 (`tools/qemu_smoke.sh`)。ベアメタル版は `PREFIX64=aarch64-linux-gnu-` でビルドする。
  Raspberry Pi 2 の 32 ビット版は、開発用のリポジトリの CI では `arm-none-eabi-gcc` (Arm GNU Toolchain) でビルドだけする (QEMU での起動は確かめない)。公開リポジトリの CI ではビルドしない

音 (OPM の FM 音源と ADPCM) はホスト版では SDL2 で 48kHz で出す。`--no-audio` で出さない。`--wav out.wav` で、出す代わりに WAV に書く
(`--no-wait` と組み合わせられる)。`x68k_boot` も `--wav` で WAV を書ける。
SDL2 で出すときは、ホストの処理が実時間に間に合わない間、ベアメタル版と同じく音を途切れさせずに遅く鳴らす (OPM と ADPCM は
低く鳴り、MIDI の音源は音の高さが変わらない。[baremetal.md](baremetal.md) の音の説明を参照)。WAV に書くときは、この調整をしない。
RTC の時刻は、既定ではホストの今の時刻から始まる。ゲームによっては RTC の値で動きが変わる (悪魔城ドラキュラは、起動した
時刻の秒によって約 10 秒からの音が変わる) ので、WAV や画面を前の版と比べるときは、`pix68k` も `x68k_boot` も
`--time 秒数` で時刻を決めておく。秒数は地方時の 1970-01-01 00:00:00 からの秒数として、時間帯を見ずにそのまま RTC に
入れる (`--time 1700000000` は、どの時間帯のホストでも 2023-11-14 22:13:20 になる)。
RTC が表せるのは 1980〜2079 年なので、その外の秒数は端 (1980-01-01 00:00:00 か 2079-12-31 23:59:59) にする。
`machine_bench` は IPL ROM と Human68k の起動ディスク (`~/.cache/pix68k`) で、起動、プロンプトのまま、計算のループ、
512x512 の画面とスプライトと OPM 8 チャネルを使う場面を動かし、実時間の何倍で動くか、最も重いフレームの時間、
場面の終わりの状態のチェックサム (タイミングを変えない変更の前後で同じになるはず) を出す。Pi では先頭の注釈の手順でビルドする。
Raspberry Pi 3 Model B+ の Linux (16MHz、画面と音の合成込み、1.2GHz と 1.4GHz が混じる) では、プロンプトのままと計算のループで実時間の約 2.5 倍、
gfx の場面 (512x512 で 4 ページ + スプライト 128 枚 + BG、OPM 8 チャネル) で約 1.08 倍。
`--render-thread` を付けると、画面の合成を別のスレッドで行う (ベアメタル版でコア 2 に置くのと同じしくみ。`src/x68k/video_replay.h`)。
`--sound-thread` を付けると、音の合成を別のスレッドで行う (コア 3 に置くのと同じしくみ。`src/x68k/sound_replay.h`)。
`--pin 1 2 -1` で 2 つのスレッドを別の CPU に固定して測ると、Raspberry Pi 3 Model B+ の Linux で gfx の場面が約 1.03 倍から約 1.76 倍に、
プロンプトのままで約 2.3 倍から約 3.1 倍になった (チェックサムは同じ。PR #27 の音の直流を切るフィルタなどを入れたあとの値)。
gfx の場面では合成するスレッドがほぼ休まず動いていて、Pi 3 で合成だけを受け持つコアの上限が実時間の約 1.8 倍になる。
`--sound-thread --pin 1 2 3` で音の合成も別の CPU に置くと、gfx の場面が約 1.83 倍、プロンプトのままで約 3.4 倍になった。
OPM の合成の速さは `./build/opm_bench` で測る (Raspberry Pi 3 Model B+ の Linux で、8 チャネルすべてを鳴らして 1 秒分に約 85ms、鳴っていなければ約 7ms)。

`block_lockstep` は、yac68k の 68030 / 68060 が読み終えた命令を置くメモリの有無で、結果と時刻が変わらないことを、乱数で作ったプログラムで
確かめる。ctest では短く動かす。yac68k を上げたときは、種を変えて長く動かす
(`./build/block_lockstep --cpu 68030 --seed 5 --programs 100000 --ipl IPLROM30.DAT -0 HUMAN302.XDF`)。

ホスト版のオプションと設定メニューの一覧は [option.md](option.md) にある。

ホスト版の入力:

- キーボード: ホストのキーを物理的な位置で X68000 の JIS 配列のキーにする (`src/x68k/keyboard.cpp`)
- Alt + Enter (Mac は option + return): 枠なしのフルスクリーンに切り替える。`--fullscreen` で起動すれば、はじめからフルスクリーンになる
- マウス: ウィンドウの中を左クリックすると、ホストのマウスを X68000 のマウスにする (カーソルが消え、ウィンドウから出なくなる)。
  中ボタンのクリックか、Ctrl と Alt (Mac は control と option) を同時に押すと元に戻る。フォーカスが外れたときも戻る
- タッチパッド: DualShock 4 と DualSense のタッチパッドも X68000 のマウスになる (ホストのマウスを取り込んでいなくても使える。SDL 2.0.14 以降)。
  動きはベアメタル版と同じ ([baremetal.md](baremetal.md) の「タッチパッドのマウス」)。`--joy1 cyber` / `--joy2 cyber` のポートではスロットルになる。
  同じパッドを USB と Bluetooth の両方でつないだとき、1 台として見えるか 2 台に見えるかは SDL と OS による (pix68k は見分けない。確かめていない)。
  2 台に見えるときは、どちらか一方だけをつなぐ
- ジョイスティック: SDL のゲームコントローラ (つないだ順にジョイスティック 1、2)。十字キーと左スティックが上下左右、A がトリガ A、B がトリガ B、Y (上のボタン、△) がトリガ A の連射、X (左のボタン、□) がトリガ B の連射 (2 フレーム押して 2 フレーム離す。SDL が Switch の Pro コントローラと見分けたものは、上の X が A の連射、左の Y が B の連射)。ソニーのゲームコントローラ (SDL が PS3 / PS4 / PS5 と見分けたもの) は、○ がトリガ A (メニューでは決定)、× がトリガ B (戻る)。
  `--joy1 cyber` / `--joy2 cyber` で、そのポートをサイバースティックのアナログモードにする (右スティックがスティック、左スティックの上下とタッチパッドがスロットル。[cyberstick.md](cyberstick.md))。`--joy1 capcom` / `--joy1 megadrive` では 6 ボタンのコントローラーになる ([six-button-pad.md](six-button-pad.md))
  Start を押しながら Back (Select) を押すと X68000 をリセットし、Back を押しながら Start を押すとステートを保存する。同時に押すと、どちらもせずに押し方の案内を出す (ベアメタル版と同じ。ボタンは 1 フレームごとに見る。メニューを開いている間は扱わない)。
  Guide か、Back を押しながら上で設定メニューを開く / 閉じる。中では十字キーと左スティックが ↑↓←→、A / Y が Enter、B / X が Esc
  `--joy-keys` を付けると、カーソルキーと Z / X をジョイスティック 1 にする (そのキーは X68000 のキーボードには送らない。既定では送る)
- `--clock 10` で CPU を 10MHz (初代〜SUPER) にする。既定は 16MHz (XVI)。16MHz は 16.0MHz で動かす (実機の XVI は 16.67MHz)。
  68000 の機種では、VRAM、I/O、SRAM、ROM の読み書きのウェイトと、メインメモリの DRAM リフレッシュで遅れる分を入れている
  (値と出どころは `src/x68k/machine.cpp` の `setupBusWaits()` と `refreshWait()`)。TOMY さんの cpupower.r で測ると、
  10MHz で CPU / I/O / グラフィック VRAM / テキスト VRAM が 100.00% / 98.78% / 98.65% / 98.72% (実機の XVI 10MHz がすべて 100%)、
  16MHz で 160.67% / 106.58% / 143.14% / 148.08% (説明書の XVI 16.67MHz の値をクロックの比 16 / 16.67 で直すと 161.5% / 106.5% / 143.0% / 148.6%)
- `--clock 24` で、XVI を 24MHz にクロックアップした実機 (16MHz モードのまま水晶を替えたもの) にする。クロックアップした実機は
  本体のバスも同じクロックで動くので、VRAM のウェイトはクロック数でほぼ変わらず、I/O のウェイトは時間でほぼ変わらない。
  ウェイトの値は cpupower.r の説明書にある 24.00MHz の実機の値から決めた。cpupower.r で測ると 242.37% / 128.57% / 214.71% / 226.47%
  (説明書の値は 246.55% / 128.57% / 214.71% / 225.87%。CPU の値は説明書にも「結構誤差が出ます」とある)。
  si.r の processor performance は 239.71% (16MHz の 159.10% の 1.51 倍)、system performance は 182.93% (16MHz は 135.57%)。
  システムポート ($E8E00B) の値は 16MHz と同じ $FE。タイマー、OPM、ADPCM、画面のタイミングは実時間のまま
- 既定 (`--sram-memsize fix`) では、起動するときに SRAM のメインメモリの容量をエミュレータの容量 (`--ram`、既定 4MB) に書き換える。`--sram-memsize keep` なら SRAM の値を変えない
- `--sram-boot DEV` を付けると、起動するときに SRAM の起動装置を書き換える。値は実機の SWITCH.X の `BOOT=` と同じ書き方 (`std`、`hd0`-`hd15`、`scsi0`-`scsi6`、`2hd0`-`2hd3`、`rom$XXXXXX`、`ram$XXXXXX`。大文字でもよい) で、`keep` (既定) は変えない。`std` は起動装置だけを変え、ROM 起動の番地 ($ED000C) はそのままにする。標準の起動はフロッピーディスクなどで起動できなければこの番地を使うので、一度 `scsi0` で起動して SRAM のファイルに番地を残してから `std` にすると、フロッピーディスク、SCSI の順になる。外付け SCSI ボードの ID 0 のハードディスクから起動するなら `scsi0` (`rom$EA0020` と同じ)。`scsiN` の番地は、`--scsi-ex` があれば外付けボード、なければ内蔵 SCSI (X68030、060turbo) のものになる。SWITCH.X で変えた起動装置も、次の起動で指定の値に戻る。書き換えた値は SRAM のファイルに保存される。設定ファイルでは `sram_boot=scsi0`。`rom$` と `ram$` をシェルから指定するときは `$` を展開されないように引用する (バッチファイルではそのまま書ける)
- キーボードの LED (CAPS、かな、INS など) は、点灯しているものをウィンドウのタイトルに出す
- MIDI の音源を用意できないときは、ウィンドウのタイトルに理由を出す (`MT-32 (no ROM)`、`SF2 (no SF2)` など)

68000 の CPU コアは、SingleStepTests/680x0 と食い違う所では、SingleStepTests/m68000 (別のエミュレータで作られた試験データ) か、WinUAE (Amiga のエミュレータ) の動作か、実機の計測値 (DIVS のオーバーフローのサイクル数など) に合わせている。
アドレスエラーになるテスト (約 18 万件) は、サイクル数が 680x0 のデータより 8 多く、積む PC なども違う。1 件ずつ一覧に書かず、違ってよい所だけが違うかと、
結果のハッシュが `tests/sst/address_errors.txt` と同じかを見る (違ってよい所と作り直し方は `tests/sst/sst_runner.cpp` の先頭と `addressErrorOk()`)。
それ以外で、合わせた結果テストと合わないもの (ASR のフラグ、ADDQ.l #,An のサイクル数、除算のオーバーフロー・ゼロ除算の未定義フラグ、LINK A7 が積む値、CHK のフラグとサイクル数など) は
`tests/sst/expected_failures.txt` に理由付きで載せている。一覧は `tools/classify_sst.py` で作る。
