# 設定の一覧

SD カードに置くファイル、pix68k.cfg のキー、cmdline.txt のオプションの詳しい説明。キーの短い一覧は [README](../README.md#pix68kcfg) の表にある。

## SD カードに置くファイル

ベアメタル版は、boot パーティション (か USB メモリ) の `/pix68k/` (ROM はルートでもよい) から次のファイルを読む。`pix68k.cfg` の行は、キーの説明をまとめて書いたもの。

| ファイル | 内容 |
| --- | --- |
| `IPLROM.DAT` | IPL ROM (128KB)。なければ X68000 は動かさず、[baremetal.md](baremetal.md) の M0 の動作をする |
| `IPLROM30.DAT` | X68030 の IPL ROM (128KB)。`pix68k.cfg` で `cpu=68030` のとき、`cpu=68060` で `IPLROM060.DAT` がないときに読む |
| `IPLROM060.DAT` | 060turbo の IPL ROM (128KB、なくてよい)。`cpu=68060` のときに先に探す ([060turbo.md](060turbo.md) を参照) |
| `CGROM.DAT` | CGROM (768KB)。なければ文字が出ない |
| `fd0.xdf`、`fd1.xdf` | フロッピーディスクのイメージ (`.dim`、`.d88` も可)。書き込みはファイルに書き戻す ([disks-and-scsi.md](disks-and-scsi.md) の「ディスクの書き戻しと大きなイメージ (ベアメタル版)」を参照) |
| `hd0.hdf` | SASI ID 0 のハードディスクのイメージ (HDF)。48MB まで (SASI の 40MB のドライブが入る)。書き込みはファイルに書き戻す。`hd0=` の名前が `.hds` なら、SASI ポートにつないだ SCSI のハードディスク (SxSI で使う。[disks-and-scsi.md](disks-and-scsi.md) の「SxSI で初期化したハードディスク」) |
| `SCSIEXROM.DAT` | 外付け SCSI ボードの ROM (なくてよい)。`pix68k.cfg` の `scsi_ex=on` のときに読む ([disks-and-scsi.md](disks-and-scsi.md) の「増設メモリ、外付け SCSI ボード、CD-ROM」を参照) |
| `pix68k.cfg` | 設定 (なくてよい)。`fd0=HUMAN302.XDF`、`hd0=HUMAN302.HDF` のように、ディスクのイメージの名前を指定する (`/` で始まらなければ `/pix68k` から)。`clock=10` で CPU を 10MHz にする (既定は `clock=16`、XVI)。`clock=24` で、XVI を 24MHz にクロックアップした実機にする (VRAM と I/O のウェイトもその実機の値。[build-and-test.md](build-and-test.md) の `--clock` を参照)。`cpu=68030` で X68030 にする (IPL ROM は `IPLROM30.DAT`、SRAM は `SRAM30.DAT` / `SRAM30.BAK` を使う。`high_mem=16` で 16MB のハイメモリを置く)。`cpu=68060` で 060turbo にする (SRAM は `SRAM060.DAT` / `SRAM060.BAK`、`local_mem=` でローカルメモリの容量 (MB、0 から 256、既定 128)、`clock=60` で 68060 を 60MHz にする (25 から 196。既定は 50MHz。060turbo のオシレータを替えたのと同じで、本体のバスの時間は変わらない。[060turbo.md](060turbo.md) の「060turbo (68060)」を参照))。`max_speed=on` で最高速モード (68000 でも使える。[060turbo.md](060turbo.md) の「最高速モード」を参照)。`speed060=` は古い書き方 (`clock=` に読み替える。`clock=50` と `speed060=120` は `clock=60` と同じで、ログに `clock=` に書き直すよう出る)、`max_speed_limit=` で 060turbo の最高速モードの上限 ([060turbo.md](060turbo.md) の「68060 のサイクル数」と「最高速モード」を参照)。`bus_sync_sprite=on` で、X68030 と 060turbo のスプライト ($EB0000-$EBFFFF) の読み書きも I/O と同じ 1.6 マイクロ秒ごとの区切りにそろえる (既定は `off`。測っていない仮定の値で、`on` にすると Outrun (CBX68) のスプライトが崩れる。[060turbo.md](060turbo.md) の「X68030 と 060turbo の本体のバス」)。`cut_fc2_pin=on` で、FC2 ピンをカットした本体にする。本体が CPU のユーザモードとスーパーバイザモードを区別できなくなり、CPU のアクセスにスーパーバイザ保護が働かなくなる (DMAC の転送には働く。既定は `off`)。本体の保護の話なので、設定は機種や CPU を問わず使える。NetBSD/x68k の X サーバは、ユーザモードからスーパーバイザ専用の I/O のレジスタを mmap して直接読み書きするので、この設定が要る ([060turbo.md](060turbo.md) の「NetBSD を動かすとき」)。`sram_memsize=keep` で SRAM に書かれたメインメモリの容量をそのまま使う (既定の `fix` では `ram=` の容量に合わせる)。`sram_boot=scsi0` で、起動のたびに SRAM の起動装置を書き換える (値は `SWITCH.X` の `BOOT=` と同じ書き方。既定の `keep` は変えない。`SWITCH.X` で変えた起動装置も次の起動で戻る。[disks-and-scsi.md](disks-and-scsi.md) の「68000 の機種で SCSI から起動できないとき」を参照)。`ram=8` で本体のメモリを 8MB にする (1 から 12)。`fpu030=off` で X68030 から 68882 を外す (既定は `on`。68030 の MMU はそのまま使える。[m68030-pmmu.md](m68030-pmmu.md))。`fpu_board=on` で数値演算プロセッサボード (`fpu_board=2` で 2 枚)、`mercury=on` でまーきゅりーゆにっとをつなぐ (YMF288 のリズム音源の WAV は `/pix68k` に置く。`mercury_rhythm=DIR` で別のディレクトリ。[expansion.md](expansion.md) の「数値演算プロセッサボード、まーきゅりーゆにっと」を参照)。`neptune=on` でネットワークボード Neptune-X をつなぐ (`neptune_mac=`、`neptune_link=`。[expansion.md](expansion.md) の「ネットワークボード Neptune-X」を参照)。`rs232c=tcp:2324` で RS-232C を TCP の 2324 番につなぐ (`net=on` が要る。[expansion.md](expansion.md) の「RS-232C (SCC のチャネル A)」を参照)。`fuk=on` で、USB につないだ FUK (ふろっぴU君。実物の FDC と FDD) を内蔵の FDC の代わりに使う (Pi 4 と Pi 5 だけ。見つからなければ内蔵の FDC のまま動く。[fuk.md](fuk.md) を参照)。`midi=on` で MIDI ボード CZ-6BM1 をつなぐ (`midi_sf2=` で SoundFont、`midi_out=`、`midi_voices=`、`midi_out=mt32` のときの `midi_mt32_ctrl=` と `midi_mt32_pcm=`、`midi_out=sc55` のときの `midi_sc55=`、`midi_out=uart` のときの `midi_uart=` と `midi_uart_family=`、`midi_out=usb` (Pi 4 と Pi 5) のときの `midi_usb_device=`、`midi_usb_cable=`、`midi_uart_family=`、`uart` と `usb` を音に合わせて待たせるかを選ぶ `midi_sync=` (既定は `on`)、時刻を微調整する `midi_delay=`、ホスト版の `midi_out=host` のときの `midi_host_port=` (Linux では `midi_host_delay=` で、MIDI をそのフレームが鳴る時刻より何 ms 遅らせるか (0〜500、既定 0))。[midi.md](midi.md) の「MIDI ボード CZ-6BM1 (YM3802)」を参照)。`net=on` で Pi の Ethernet に HTTP のサーバと syslog の送信を動かす (`net_ip=`、`net_token=`、`syslog=` など。`mdns=off` で mDNS の `<net_name>.local` をやめる (既定は `on`)。`vnc=on` で 5900 番に VNC のサーバを動かす (既定は `off`。LAN の中だけで使う。パスワードは `net_token=` の先頭 8 文字)。[network-api.md](network-api.md) を参照)。`scsi_ex=on` で外付け SCSI ボードをつなぎ (ROM は `SCSIEXROM.DAT`。`scsi_ex_rom=` でファイル名を変えられる)、`sc0=HUMAN.HDS` から `sc6=` で SCSI のハードディスク (HDS)、`cd=GAME.ISO` か `cd=GAME.CUE` で CD-ROM (`cd_id=` で ID、既定 6) をつなぐ (外付け SCSI ボードがなければ X68030 / 060turbo の内蔵 SCSI。イメージは使うチャンクだけを読む。書き込みはファイルに書き戻す。[disks-and-scsi.md](disks-and-scsi.md) の「増設メモリ、外付け SCSI ボード、CD-ROM」と「ディスクの書き戻しと大きなイメージ (ベアメタル版)」を参照)。`write_back=off` でディスクの書き戻しをやめ、`write_protect=fd1,sc0` で書き込み禁止にするディスクを並べる。`keyboard=` でキーボードの種類を選ぶ (既定の `auto` ではつないだキーボードの VID:PID から決め、Pi 400 の英語版と日本語版はファームウェアが渡す配列の番号で見分ける。`usb` は普通の USB キーボード、`pi400us` / `pi400jp` は Raspberry Pi 400 の英語版 / 日本語版、`zuiki` は ZUIKI X68000 Z のキーボード。[keyboard.md](keyboard.md) の「Pi 400 のキーボード」と「ZUIKI X68000 Z のキーボード」を参照)。`cursor_numpad=on` で、カーソルキーをテンキーの 8 / 2 / 4 / 6 (上 / 下 / 左 / 右) として X68000 に送る (既定は `off`。[keyboard.md](keyboard.md) の「カーソルキーをテンキーの 2 / 4 / 6 / 8 として使う」)。`hat=0` / `hat=1` でゲームパッドのハットの値の範囲を 0-7 / 1-8 に固定する (既定の `auto` ではレポート記述子か値から決める。[baremetal.md](baremetal.md) を参照)。`pad_log=on` で、ゲームパッドのボタンとハットの生の値が変わるたびに `gamepad N: buttons=... hat=...` の行でログに出す (既定は `off`。配置の分からないゲームパッドの並びを調べるため。ログは USB の割り込みの中で書くので、調べ終えたら `off` に戻す)。`video_scale=off` で X68000 の画面を拡大しない (既定の `aspect` では 4:3 で高さいっぱいに拡大し、Raspberry Pi 2 の既定の `integer` では整数倍に拡大する。`aspect`、`full` と、`video_filter=` の効果は README の「画面の出し方」を参照)。`scale_up=` (`nearest`、`linear`、`sharp`) と `scale_down=` (`nearest`、`linear`、`area`) は、ホスト版だけの、拡大と縮小の補間 (既定は `sharp` と `area`。README の「画面の出し方」)。ベアメタル版は読むだけで使わない。`video_filter=scanline,curve,mask` (`,` で並べる) でブラウン管のように見せる (既定は `none`。それぞれスキャンライン、たる型のゆがみと四隅の暗さ、アパーチャーグリルとにじみで、自由に組み合わせられる。`arcade_crt` は光の点とまわりに広がる光で、ほかの 3 つとは一緒に掛けない。Raspberry Pi 5 と、Mac (Apple シリコン) か AVX2、FMA、F16C に対応した x86_64 の CPU で動くホスト版で使える。Raspberry Pi 3 / 4 は、`cmdline.txt` の `pix68k_gpu_crt=1` で GPU 版の試作を動かしたときだけ使える ([gpu-crt.md](gpu-crt.md))。まわりに広がる光の強さは `arcade_crt_glow=normal` (既定) か `strong` で選ぶ ([video.md](video.md))。[baremetal.md](baremetal.md) の「画面の出し方」を参照。公開版 v0.1.0 の `scale=` と `scanline=` は読み替え、`crt=` は無視する)。`video_filter=` に `cz-600de` (グレー) か `cz-600db` (黒) を足すと、モニタの枠の絵 (`/pix68k/bezel-cz-600de.bin` など) を出し、X68000 の画面をそのガラスの部分に写す (フレームバッファが 1920x1080 のときだけ。README の「モニタの枠」と [baremetal.md](baremetal.md) の「モニタの枠」を参照)。画面の右上にフレームの数、速さ、温度、IP アドレスなどを出す (既定の `osd=on`。`osd=off` で出さない。ベアメタル版は余白が足りなければ `osd=on` でも X68000 の画面に重ねる (`osd=fps` との違いは、フレームバッファの高さが 148 ラインより低いときだけ)。ホスト版は `osd=on` では重ねず、`osd=fps` なら余白がないときに重ねる。[baremetal.md](baremetal.md) を参照)。`osd_bars=on` で、画面の右下に各コアとメモリの使用率のバーも出す (ベアメタル版だけ。既定は `off`。`osd=off` のときは出さない。[baremetal.md](baremetal.md) を参照)。`usb_audio=on` で、USB DAC をつないでいる間、音を HDMI の代わりに USB DAC に出す (ベアメタル版の Raspberry Pi 4 / 400 / 5。既定は `off`。[baremetal.md](baremetal.md) の「USB DAC」を参照)。`vsync_lock=on` で、HDMI の周期が X68000 の画面モードとほぼ同じ (0.04% 以内) で、HDMI の出力が 1 つのとき (Pi 2〜4 では、周期が安定している HVS のチャンネルが 1 つのとき)、X68000 のフレームを HDMI の vsync に合わせて写す (ベアメタル版の Pi 2〜5。Pi 5 では、モニターを 1 台だけ HDMI0 につないだときに合わせる。合わせない条件 (コア 2 で合成しないときなど) は [baremetal.md](baremetal.md) の「`vsync_lock=on` のときの動き」を参照。既定は `off`。Pi 2〜4 は、`config.txt` の `hdmi_timings` で HDMI を 55.46Hz に固定するか、次の `hdmi_rate=auto` のどちらか一方と組み合わせて使う。Pi 5 は `hdmi_timings` が使えないので、HDMI を 55.46Hz にするには `hdmi_rate=auto` と組み合わせる (`vsync_lock=on` だけでも動くが、60Hz のままでは 31kHz の画面モードに合わない)。[baremetal.md](baremetal.md) の「HDMI を X68000 と同じ周期にする」を参照)。`hdmi_mode=2560x1080` / `2880x1200` / `3840x1600` / `3840x2160` / `native` / `native-55` で、横に広いモニターや 4K のモニターに合わせた解像度で出す (`native` はモニターの推奨の解像度、`native-55` はその周期を 55.46Hz に合わせたもの。ベアメタル版の Pi 5 だけ。モニターを 1 台だけつないだときに使える。HDMI1 はチップの版が D0 のものだけ。`hdmi_rate=auto` とは一緒に使えない。既定は `off`。[baremetal.md](baremetal.md) の「ウルトラワイドと 4K のモニターに出す」を参照)。`hdmi_rate=auto` で、動いている最中に HDMI の周期を X68000 の画面モードの周期 (31kHz は 55.46Hz、15kHz は 61.46Hz) に切り替える (ベアメタル版の Pi 2〜5。Pi 5 では、画面が HDMI0 の 1 つだけのときに使える。既定は `off`。切り替えるたびにモニタが 1〜2 秒ほど映らない。Pi 2〜4 は、`config.txt` に `hdmi_timings` (`hdmi_mode=87`) を書いてあると切り替えられないので、その行は消す (Pi 5 のファームウェアはこの行を読まないので、あってもよい)。`cmdline.txt` に `width=` / `height=` を書いてあるときも切り替えない。[baremetal.md](baremetal.md) の「動いている最中に HDMI の周期を切り替える (`hdmi_rate=auto`)」を参照)。`render_core=off` で画面の合成も、`sound_core=off` で音の合成もコア 1 で行う (既定はどちらも `on`。コア 2 / コア 3 が 1 秒以内に動き出さなければ、`on` でもコア 1 で行う。音を出さない設定なら、`sound_core=on` でもコア 3 は使わない) |
| `pads.txt` | ゲームパッドのボタンの並び (なくてよい)。書き方は下の「pads.txt」。書き直しの途中で止まって `pads.txt` がなく `pads.new` だけがあるときは、`pads.new` を読む |
| `pix68k-<名前>.cfg` | 起動の組み合わせ (なくてよい)。1 つでもあれば起動時にメニューで選ぶ。`pix68k.cfg` からは共通の項目だけを受け継ぐ ([README](../README.md) の「起動の組み合わせ」と、下の「起動の組み合わせ」を参照) |
| `profile.sel` | 前回選んだ起動の組み合わせの名前 (pix68k が書く。`profile.new` は書き直すときの一時ファイル) |
| `volume.txt` | 音の出力先ごとの音量。キーボードの音量のホットキーで変えると pix68k が書く (`volume.new` は書き直すときの一時ファイル)。消すと初期値に戻る ([keyboard.md](keyboard.md) の「音量のホットキー」) |
| `SRAM.DAT`、`SRAM.BAK` | SRAM。起動時に読み、書き換えられたら書き戻す (5 秒に 1 回まで)。電源投入のたびに、SRAM に書かれたメインメモリの容量 ($ED0008) をエミュレータのメモリの容量に合わせる (XEiJ の説明書 parameter.htm の modifymemorysize と同じ働き。`pix68k.cfg` の `sram_memsize=keep` で止められる)。書いている途中で電源が切れても前の内容が残るよう、2 つのファイルに世代番号と CRC を付けて交互に書き、正しくて新しいほうを読む (形式は `src/x68k/sram_file.h`。先頭の 16KB は SRAM そのもので、16KB だけの SRAM.DAT も読める) |

## pix68k.cfg の書き方

pix68k.cfg のキーは `src/platform/settings.h` の `kSettingKeys` の表に 1 か所にまとめてある (ベアメタル版、ホスト版の `--config`、設定メニューが同じ表を使う)。
fd0 / fd1 / hd0 / sc0〜sc6 / cd / scsi_ex_rom はファイル名 (`/` で始まらなければ `/pix68k/` から)。`fd0=games/GAME.XDF` のように `/pix68k/` の下のフォルダも書ける。`fd0=/games/GAME.XDF` のように `/` から始めると、起動したドライブの `/` からのパスになる (`/pix68k/` の外のイメージ)。設定メニューでイメージを選んで「Save settings」を選ぶと、`/pix68k/` の下ならこの相対パスで、ほかは `/` から始まるパスで書く。パスは 127 バイトまで。
fd0 / fd1 に `usb-fdd:` と書くと、USB-FDD に入れた実物のディスク (X68000 の 2HD) を読む (`usb-fdd:0` が 1 台目、`usb-fdd:1` が 2 台目で、`usb-fdd:3` まで。`usb-fdd:` は `usb-fdd:0` と同じ。番号は、ディスクが入っていて読めたドライブに、読めた順に付く。ベアメタル版だけの書き方で、ホスト版は Linux に限りデバイス (`/dev/sda` など) を渡す。読むだけで、書かない。[disks-and-scsi.md](disks-and-scsi.md) の「実物のフロッピーディスクを USB-FDD から読む」を参照)。
ファイル名には日本語も使える。`pix68k.cfg` は UTF-8 で書く (Shift_JIS で書いた名前は読み替えない)。ベアメタル版は SD カードのファイル名を UTF-8 で扱い、長い名前のない古い 8.3 の名前は CP932 (Shift_JIS) として読む。設定メニューのイメージの一覧は、日本語の名前を CGROM の字で出す (CGROM.DAT がなければ、全角は四角、半角カタカナは `?`)。一覧に出すのは、名前が拡張子を含めて 95 バイトまでのもの (UTF-8 の全角は 1 字 3 バイトなので、全角だけの名前なら、`.XDF` のような 4 バイトの拡張子を除いて 30 字まで)。前の版のベアメタル版で、HTTP の `PUT /files` から日本語の名前で置いたファイルは、SD カードに化けた名前で書かれているので、この版では名前が化けて見える。その場合は、消してから置き直す (PC で SD カードに書いた日本語の名前は、そのまま読める)。
clock (68000 では 10、16、24。68060 では 25〜196)、cpu (68000、68030、68060)、ram (1〜12)、high_mem (0〜16)、local_mem (0〜256)、cd_id (0〜6)、speed060 (5〜6400)、max_speed_limit (0〜6400) は数。
autotype_wait (0〜600)、profile_wait (0〜60) も数。autotype は文字列 (`POST /type` と同じエスケープ)。
internal_scsi は auto / on / off (既定は auto)。max_speed、bus_sync_sprite、cut_fc2_pin、render_core、sound_core、scsi_ex、write_back、boot_warn は on / off。sprite_ram は 32k / 64k で、64k はスプライトのメモリを増設した本体 (PCG のパターンが 512 個) として動かす (既定は 32k で、改造していない本体。[video.md](video.md) の「スプライトのメモリの増設」)。stereo は off / sbs で、sbs は立体視端子 (3D スコープ) を使うソフトの左右の目の絵を Side by Side 表示で出す (既定は off。stereo_swap=on で左右の目を入れ替える。[video.md](video.md) の「立体視端子の絵を Side by Side 表示で出す」)。experimental_usb_fdd_write は `usb-fdd:0`〜`usb-fdd:3` (既定は off。**experimental (試験中)**。ベアメタル版の Pi 4 / Pi 5 だけ。その USB-FDD に入れた実物のディスクに、設定メニューの「Write XDF」で書けるようにする (書くたびに確かめる)。対象は、この値の 1 台だけ。番号は USB-FDD を見つけた順で、抜き差しすると別のドライブが同じ番号になることがある。X68000 の fd0 / fd1 への割り当てはメニューで変わるので、fd0 / fd1 では指定しない。実物で試した範囲は [disks-and-scsi.md](disks-and-scsi.md) にある。`pix68k.cfg` に書いたときだけ有効で、組み合わせのファイルに書いても無視する)。write_protect はディスクの名前 (fd0 fd1 hd0 sc0〜sc6) を「,」か空白で区切って並べる。sram_memsize は fix / keep、sram_boot は keep / std / hd0〜hd15 / scsi0〜scsi6 / 2hd0〜2hd3 / rom$XXXXXX / ram$XXXXXX (大文字でもよい)、hat は auto / 0 / 1、keyboard は auto / usb / pi400us / pi400jp / zuiki。

joy1、joy2 はジョイスティックのポート 1 / 2 につなぐもの。digital (既定) はふつうのジョイスティック、cyber はサイバースティックのアナログモード ([cyberstick.md](cyberstick.md))、capcom はカプコンの 6 ボタンのコントローラー、megadrive はメガドライブの 6 ボタンのパッド ([six-button-pad.md](six-button-pad.md))。USB の CYBER STICK (XE1AJ-USB) は、cyber ならサイバースティック、digital ならふつうのジョイスティックとして使える (設定はほかに要らない。cyber_swap と cyber_invert_y はゲームパッド用で、USB の CYBER STICK には使わない)。cyber_usb_deadzone は USB の CYBER STICK のスティックの遊びで、中央から振れ幅の何 % までを中央にするか (0〜50、既定 12。スロットルには入れない。[cyberstick.md](cyberstick.md) の「スティックの遊び」)。cyber_swap、cyber_invert_y は on / off (既定は off)。サイバースティックにしたポートで、左スティックをスティックにする (既定は右スティック)、スティックの上下を反転する。
joy1_map、joy2_map は、capcom か megadrive にしたポートで、ゲームパッドの位置ごとに送るボタン。`right:b down:c left:a up:b*` のように「位置:ボタン」を空白で区切って並べる (`*` は連射)。書かない位置は元の並び。書き間違いがあれば警告を出して、その行を使わない ([six-button-pad.md](six-button-pad.md) の「割り当てを変える」)。
wifi は on / off (既定は off。**試作 (#407)**。配布のカーネルでは、v0.2.6 から Pi 3 / Zero 2 W、Pi 4 / Pi 400、Pi 5 のものに入っている (#444。Pi 2 にはない)。自分でビルドするときは、Pi 4 / Pi 400 は `PIX68K_WIFI=1 tools/build_baremetal.sh 4`、Pi 3 / Zero 2 W は `PIX68K_WIFI=1 tools/build_baremetal.sh 3`、Pi 5 は `PIX68K_WIFI=1 tools/build_baremetal.sh 5` (付けないと入らない))。`net=on` と `net_token=` が要る (`net_token=` がなければ Wi-Fi を始めず、有線を使う)。SSID とパスワードは `/pix68k/wifi.cfg` に wpa_supplicant.conf の書き方で書く (`country=JP` が要る。`network={...}` は複数書ける)。設定メニューの Wi-Fi のページで、周りの網を探して選び、パスワードを打って `wifi.cfg` に足すこともできる ([settings-menu.md](settings-menu.md)。#449。`wifi.cfg` がなければ、`network={...}` のない `wifi.cfg` を作って Wi-Fi を始める)。ファームウェアは `/pix68k/wifi/` に置く。そこになければ `/pix68k/` の直下から読む (ファイルごとに探す。#451。どこから読んだかはログの `ether4330: read` の行に出る)。有線で動いている機械なら、SD カードを PC に挿さなくても、HTTP の PUT (`curl -T brcmfmac43455-sdio.bin -H "X-Pix68k-Token: ..." http://<アドレス>/files/pix68k/wifi/brcmfmac43455-sdio.bin`) で置ける (`/pix68k/wifi/` がなければ作る。[network-api.md](network-api.md))。ファイルの取り方と試した範囲 (ファイルは Circle の `addon/wlan/firmware` の `make` で取れる。Pi 3B は `brcmfmac43430-sdio.*`、Pi 3B+、Pi 4、Pi 5、CM5 は `brcmfmac43455-sdio.*`、Pi 400 は `brcmfmac43456-sdio.*`。Circle の `make` は Pi 5 用に `brcmfmac43455-sdio.raspberrypi,5-model-b.*` も取るが、中身は同じで、pix68k は読まない。Pi 5 は Wi-Fi の MAC アドレスを device tree から読むので、`bcm2712-rpi-5-b.dtb` (D0 の基板は `bcm2712d0-rpi-5-b.dtb`) も要る。Pi 5 は 1GB の 1 台 (D0 の基板) で、家の Wi-Fi につながることと、SSID が見つからないときに 60 秒あまりで有線に切り替わることを確かめた (LAN から起動し、ファームウェアは `/pix68k/` の直下から読むように替えたカーネルで試した)。C1 の基板、16GB、Pi 500、Compute Module 5、SD カードからの起動、`/pix68k/wifi/` から読むことは試していない。Zero 2 W は Wi-Fi のチップが 2 種類あり、43436P は `brcmfmac43436-sdio.*`、43436S は `brcmfmac43436s-sdio.bin` と `.txt` を読むので、両方を置く。どちらを読んだかはログの `ether4330: firmware` の行に出る。Zero 2 W は 43436S の 1 台で、家の Wi-Fi につながることを確かめた。Pi 3A+ (SD カードから起動) でも、家の Wi-Fi につながり、Pi だけの更新 (#438、#444) に使えた。43436P、Pi 3B、Pi 3B+ と、Pi 3 の USB の Ethernet への切り替えは試していない)。Zero 2 W のように有線のない機械では、Wi-Fi だけを使う (つながるまで待ち続ける)。`wifi.cfg` で始まる名前は、どのカーネルでも HTTP (`/files`、`/sha256`) から読むことも書くこともできない (`DELETE` で消すことはできる。ディレクトリの一覧に名前と大きさは出る)。ただし、この制限がない前の版のカーネルでは読める。Wi-Fi を入れていないカーネル (Pi 2 版、`PIX68K_WIFI=1` なしでビルドしたもの、v0.2.5 までの配布のもの) や前の版に戻すときは、**戻す前に** SD カードから `wifi.cfg` を消す。つなげるのは WPA2-PSK (と WPA) の網とパスワードなしの網 (WPA3 だけの AP、管理フレームの保護 (PMF) が必須の AP、WEP、802.1X にはつながらない)。実機で確かめたのは WPA2-PSK だけ。周波数は、2.4GHz の網のほか、Pi 3A+ で 5GHz も使える網にはつながったが、どちらの周波数でつながったかは確かめていない。テザリングや共用の Wi-Fi では、`net_allow=` も書く。書かないと、同じ網の全員が `/log` や `/screen.ppm` を見られる。HTTP も syslog も暗号化しないので、`net_token` は信頼できる網だけで使う。
bluetooth は on / off (既定は off。**試作 (#525)**。ベアメタル版の Pi 4 / Pi 400 / Pi 5 だけ。ほかの機種では無視する)。on にすると、内蔵の Bluetooth でゲームパッド (DualShock 4、DualSense) をつなげる。チップのファームウェア (`BCM4345C5.hcd` など) を `/pix68k/bt/` に置き、設定メニューの Bluetooth のページで登録する。on の間、Pi 4 / Pi 400 では GPIO 14 のシリアルのログは出ない (Pi 5 のログは 3 ピンの UART の端子に出ていて、止まらない)。置くファイルと使い方は [bluetooth.md](bluetooth.md)。
知らないキーと正しくない値は、ログに警告を出して無視する。数のあとに文字が付いた値 (`high_mem=8MB` など) も正しくない値として無視する (前は数の部分だけを読んでいた)。
`fd0=` / `fd1=` を空で書くと、ドライブを空にする (`fd0.xdf` などを探さない。メニューで取り出してから「Save settings」を選ぶとこう書く)。ほかのファイル名のキー (`hd0=`、`sc0=` など) は、空なら指定しなかったのと同じ。

## 起動の組み合わせ

決まりは `src/platform/boot_profile.h`、ベアメタル版の処理は `baremetal/boot_menu.cpp` にある (#231)。

- 一覧に出すのは `/pix68k` の `pix68k-<名前>.cfg` のうち、名前が英数字と `-`、`_` だけ (32 字まで) のもの。ほかの名前のファイルはログに警告を出して飛ばす。名前の順に 128 個まで。画面に入らない分は、カーソルを動かすとスクロールする (`POST /reboot?profile=` は、一覧に入らなかった組み合わせも、ファイルがあれば使う)
- 保存の途中で止まって `pix68k-<名前>.new` (書き直すときの一時ファイル) だけが残った組み合わせも一覧に出す。選ぶと `.new` を読み、次に「Save settings」を選んだときに `.cfg` に戻る
- `POST /reboot?profile=` で `once` 付きで書いたあと、ディスクを書き戻せずに再起動を断ったら、`profile.sel` を前回の選択に書き戻す (戻せなかったときは、`profile=` なしの `POST /reboot`、Ctrl + Alt + Delete、設定メニューの Restart の前にもう一度戻し、それでも戻せなければ再起動しない。画面の左上に「再起動中止」と出す)。書けたか、戻せたかは、次の起動と同じ読み方で `profile.sel` (なければ `profile.new`) を読み直して決める
- メニューの題は、ファイルの 1 行目が `#` で始まれば、その残り (120 バイトまで)。全角と半角カタカナは CGROM の字で描くので、メニューを出すときは CGROM.DAT を先に読む (X68000 を用意するときはそれを使う)
  - 題の字は UTF-8 か Shift_JIS。1 行目が正しい UTF-8 なら UTF-8、そうでなければ Shift_JIS として読む (先頭に UTF-8 の BOM があれば UTF-8)。ただし、半角カタカナだけの題で、並びがたまたま正しい UTF-8 にもなるもの (`ﾂｰ` = 0xC2 0xB0 など) は、UTF-8 として読んで化ける。全角の字を混ぜるか、UTF-8 で書けば正しく出る。また、UTF-8 の題に壊れたバイトが 1 つでも混じると、題全体を Shift_JIS として読むので化ける (前はそのバイトだけが `?` になっていた)。題のほかの値 (ファイル名など) の読み方は変わらない
- `profile.sel` の 1 行目は名前 (空なら `pix68k.cfg` だけ)。`POST /reboot?profile=` と設定メニューの「Boot profile」のときは、頼まれたときに 2 行目に `once` を付けて書き (書けなければ再起動しない)、次の起動はメニューを出さずにその組み合わせにして、`once` を消す (この起動で 1 回書く)。
  メニューで前回と同じものを選んだときと、時間が来て前回のものになったときは書かない
- 設定メニューの「Boot profile」の一覧は、開くたびにファイルから読み直す。題の読み方は起動時のメニューと同じ ([settings-menu.md](settings-menu.md))
- 設定メニューの「Save settings」→「Save as new」で新しい組み合わせを作るとき (#696) は、次のようにする (ホスト版も写すものと書く順番は同じ。ただし `pix68k.cfg` は `--config` のファイルで、作業ファイルは `pix68k-<名前>.cfg.save<番号>`、`profile.sel` は書かない。
  新しく作るときは、あれば失敗する操作で名前を付けるので、名前を確かめたあとにほかのプログラムが作ったファイルも置き換えない。ハードリンクのないファイルシステム (exFAT など) では、作業ファイルの名前を変える代わりに中身を写すので、
  その途中で電源が切れると、書きかけの新しいファイルが残る)
  - 動いている組み合わせのファイルをすべて写し (注釈、知らないキー、共通の項目の行も)、変えた項目を書き換える。組み合わせに `net_token=` や `wifi=` を書いていれば、その行も写る (組み合わせの行は `pix68k.cfg` の行に勝つので、写さないと新しい組み合わせだけ動きが変わる)。題は 1 行目に `# <題>` の行を足す (同じ題なら足さない)。元の題は、その下に注釈として残る
  - 組み合わせなし (`pix68k.cfg` だけ) で動いているときは、`pix68k.cfg` から共通の項目の行を除いたものを写す。共通の項目は、これまでどおり `pix68k.cfg` から受け継ぐ (`net_token=` なども写さない)
  - 変えた項目のうち、共通の項目は `pix68k.cfg` に書く (写したファイルに行があれば、そちらに書く)
  - 書く順番は次のとおり。どこかで書けなければ、`pix68k.cfg` も、置き換えようとした組み合わせも、前のままにして「not saved」と出す
    1. 新しい中身を `pix68k-save.tmp` に全部書く。途中で電源が切れるとこのファイルが残るが、組み合わせの一覧には出ない (次に新しく保存するときに消す。手で消してもよい)
    2. `pix68k.cfg` を書く (共通の項目を変えたときだけ)
    3. `pix68k-save.tmp` の名前を `pix68k-<名前>.cfg` に変える。できなければ、`pix68k.cfg` を前の中身に戻す
    4. `profile.sel` を書く。これだけ書けないときは、保存はできているので「saved, but cannot write profile.sel」と出す
  - 次の 2 つのときは、片方のファイルだけが新しくなることがある。どちらのファイルも、前の中身か新しい中身のどちらかで、書きかけにはならない
    - 2 と 3 の間で電源が切れたとき: 共通の項目の変更だけが `pix68k.cfg` に残る。組み合わせのファイルは前のまま
    - SD カードの読み書きが続けて失敗したとき: 組み合わせのファイルがどちらになったかを確かめられなければ「cannot check whether it was saved (SD card?)」、`pix68k.cfg` を戻せたか確かめられなければ「not saved; pix68k.cfg may have changed」と出す
  - ふつうの保存 (上書き、ステート、音量、`pads.txt`、`wifi.cfg`) でも、書けたかを確かめられなければ「cannot check whether it was saved (SD card?)」と出す (ミキサーの画面では「cannot check (SD?)」)。次の保存では、確かめられなかった項目を、値を元に戻していても必ず書く
  - 同じ名前のファイルがあるかを確かめられないとき (SD カードを読めないなど) と、`pix68k-<名前>.cfg` か `.new` と同じ名前のフォルダがあるときは、保存しない
- 前回の組み合わせのファイルがなくなっていれば、`pix68k.cfg` を選んだ状態でメニューを出す
- メニューの間は、ログを画面に出さない (UART と `/log` には出る)。Ctrl + Alt + Delete で再起動する
- 決めたあと、決めるのに押したキーとボタンを離すまで (長くても 2 秒) 待ってから X68000 を動かす (Enter が X68000 に届かないように)
- 組み合わせの `keyboard=` か `hat=` が `pix68k.cfg` と違えば、メニューのためにつないだキーボードとゲームパッドに当て直す
- `autotype` は USB キーボードと同じ経路で打つ (`POST /type` と同じく、押して 40ms、離して 40ms)。設定メニューか、音を鳴らしたまま変えるミキサーを開いている間は待つ。`autotype=` の値は 127 バイトまで (エスケープを戻す前)

## pads.txt (ゲームパッドのボタンの並び)

ベアメタル版で、Circle も pix68k も並びを知らないゲームパッドや、並びを変えたいゲームパッドのボタンを `/pix68k/pads.txt` に書く。起動のときに 1 回だけ読むので、書き換えたら再起動する。1 行に 1 機種で、行の先頭は `VID:PID` (16 進 4 桁ずつ。つないだときの `gamepad attached` のログに出る)。続けて `項目=入力` を空白で区切って書く。`#` から行末までは注釈。

```
0f0d:0138 if=0 up=h0.0 right=h0.2 down=h0.4 left=h0.6 a=b2 b=b1 select=b8 start=b9 # PCEngine PAD
0583:2060 if=0 up=x1- down=x1+ left=x0- right=x0+ a=b0 b=b1 start=b7 select=b6 turbo_a=b2 turbo_b=b3 l=b4 r=b5 # iBuffalo
```

0583:2060 は、行がなければ pix68k の表の並びで使える。連射と L / R のない前の行があると、そちらが優先されて X、Y、L、R が効かない。行を消して再起動するか、Gamepad setup をやり直す。

| 書くもの | 意味 |
|---|---|
| `up` `down` `left` `right` `a` | 上下左右とトリガ A。必ず書く |
| `b` `start` `select` `home` | トリガ B と、Start、Select、Home (設定メニュー)。書かなくてよい |
| `turbo_a` `turbo_b` | トリガ A の連射とトリガ B の連射 (押している間、押す / 離すを繰り返す。[baremetal.md](baremetal.md))。設定メニューの中では `a`、`b` と同じ。6 ボタンのコントローラーにしたポート (`joy1=capcom` など) では連射にならず、上と左のボタンになる ([six-button-pad.md](six-button-pad.md))。書かなくてよい (#820) |
| `l` `r` | L と R。設定メニューの中で PageUp / PageDown になる。ゲーム中は、6 ボタンのコントローラーにしたポートでだけ L と R として送る。書かなくてよい (#820) |
| `b<番号>` | ボタン。`pad_log=on` の `buttons=` (16 進) のビットの番号で、最下位が `b0` (`buttons=4` は `b2`)。Circle が配置を知っているゲームパッドでは、レポートの中の順ではなく Circle の番号になる。十字キーもハットではなくボタン (上、右、下、左の順に `b15` から `b18`) で来る |
| `h<番号>.<向き>` | ハット。番号は 0 から、向きは 0 が上、2 が右、4 が下、6 が左。`h0.0` は最初のハットの上 |
| `x<番号>+` `x<番号>-` | 軸。番号は 0 から (`x0` が最初の軸)。真ん中から振れ幅の 40% を超えて、値の大きいほう (`+`) か小さいほう (`-`) に倒したときに押したことになる。離したときに端にある軸 (アナログのトリガ) では、離したときの側を書くと押したままになるので、反対の側を書く |
| `if=<番号>` | USB のインタフェースの番号。同じ VID:PID で 2 台分に見える機種を分けるときに書く。書かなければどれにも当てる |
| `hatmin=0` `hatmin=1` | ハットの値が 0-7 の機種 (0) か 1-8 の機種 (1) か。書かなければ、最初のハットは `hat=` の設定と同じに決め、2 番目からは 0 |

入力は 1 つの項目に 1 つで、同じ入力を 2 つの項目には使えない。割り当てていないボタン、ハット、軸は使わない。同じ VID:PID と `if=` の行が 2 つあれば後の行を使い、`if=` の合う行があれば `if=` のない行より優先する。32 機種まで。使えない行は、行の番号と理由をログに出して読み飛ばす (ログに出すのは 8 件まで)。番号の先頭に余分な 0 は付けない (`b01` は使えない)。改行は LF、CR LF、CR のどれでもよい。

`pad_log` に出るのはボタンと最初のハットだけなので、2 番目のハットと軸は設定メニューの Gamepad setup の画面に出る生の値で調べる (軸は 2 行に入る分だけ。16 ビットの値なら `x0` から `x5` ほど)。

設定メニューの「Gamepad setup」([settings-menu.md](settings-menu.md)) で決めた並びも、この形で `pads.txt` に書く。同じ VID:PID と `if=` の行は (行末の注釈も) 消して最後に足し、ほかの行と注釈はそのまま残す。保存した並びは、再起動しなくてもすぐに使う。

`turbo_a`、`turbo_b`、`l`、`r` を知らない前の版では、これらを書いた行は使えない行として、行ごと読み飛ばす。前の版に戻すときは、これらの項目を消す。

## cmdline.txt のオプション

boot パーティションのルートの `cmdline.txt` (1 行) に、空白で区切って書く。Circle が読むもの (`width=` など) と、pix68k が読む `pix68k_` で始まるものがある。

| オプション | 内容 | 既定 | 詳しい説明 |
| --- | --- | --- | --- |
| `width=768 height=512` | フレームバッファの大きさ (Circle のオプション) | HDMI の解像度 | [baremetal.md](baremetal.md) |
| `pix68k_sound=` | 音の出し先。`pwm` (3.5mm のジャック、Raspberry Pi 5 は GPIO 12 / 13)、`i2s` (I2S の DAC)、`usb` (USB DAC。Raspberry Pi 4 / 400 / 5。つないでいない間は HDMI)、`off`。`null` は試験用 | HDMI (QEMU 用のビルドは `off`) | [baremetal.md](baremetal.md) |
| `pix68k_sound_buffer=` | 音のバッファの目標 (ms)。5〜100。小さくすると音の遅れが減り、途切れやすくなる | `20` | [baremetal.md](baremetal.md) の「USB DAC」 |
| `pix68k_i2s_dac=` | I2S の DAC の設定のしかた。`auto`、`none`、I2C の番地 (`0x4c` など) | `auto` | [baremetal.md](baremetal.md) の「I2S の DAC」 |
| `pix68k_fan=` | Pi 5 のファン。`auto` (温度で 4 段階)、`full` (いつも全開)、`off` (触らない) | `auto` | [baremetal.md](baremetal.md) |
| `pix68k_bt=on` / `off` | 内蔵の Bluetooth を使うか。`pix68k.cfg` の `bluetooth=` より優先する | `pix68k.cfg` の `bluetooth=` | [bluetooth.md](bluetooth.md) |
| `pix68k_bt_pair=回数` | 試験用。起動したら周りのゲームパッドを探して登録する (1 回が約 10 秒)。ふだんは設定メニューの `Find a pad` を使う | しない | [bluetooth.md](bluetooth.md) |
| `pix68k_bt_restart=秒` | 試験用。Bluetooth が使えるようになってからその秒数のあと、受信を取りこぼしたときと同じやり直し (つないでいるパッドを外し、チップとのやりとりを最初から) を 1 回する | しない | [bluetooth.md](bluetooth.md) |
| `pix68k_drive=` | `/pix68k` を読むドライブ。`auto`、`usb`、`sd`、`nvme` | `auto` | [baremetal.md](baremetal.md) の「USB メモリから読み書きする」 |
| `pix68k_id=` | USB メモリを選ぶとき、`/pix68k/id.txt` の値がこれと同じものを使う | なし | 同上 |
| `pix68k_usb_wait=` | USB メモリが出てくるのを待つ上限 (ミリ秒) | `2000` | 同上 |
| `pix68k_dwc2=` | 試作 (#797)。CM5 の USB 2.0 の口 (Argon ONE UP の内蔵キーボードなど)。`off` で使わない。`log` で、試験用の出力を出す: 割り込みの回数などの様子を、始めてから 5、20、60 秒後とその後 1 分ごとにログに出し (3 回目までは `/pix68k/dwc2.txt` にも書き足す)、タッチパッドのレポート記述子と最初のレポートもログに出す。`1`〜`600` は、試験用の出力を出し、起動からその秒数だけ待って始める。書かなければ、どれも出さずに使う。CM5 / CM5 Lite のほかでは無視する | 起動のときに始める | [baremetal.md](baremetal.md) |
| `pix68k_touchpad=` | CM5 の USB 2.0 の口 (Argon ONE UP の内蔵など) の先の、Precision Touchpad の形のタッチパッド。ほかの口では働かない。`mouse` (マウスの形に切り替えるように頼む) か `touchpad` (指の位置から pix68k が動きを作る) | `mouse` | [baremetal.md](baremetal.md) |
| `pix68k_touchpad_speed=` | 指の位置から動きを作るときの速さ (%)。`25`〜`400` | `100` | [baremetal.md](baremetal.md) |
| `pix68k_gpu_scale=` | `2` でフレームバッファを縦横 1/2 にして、2 倍の拡大を GPU に任せる。`1x2` で縦だけ。`1` で使わない | 使わない (Raspberry Pi 2 は `2`) | [baremetal.md](baremetal.md) |
| `pix68k_gpu_crt=1` | 試作。`video_filter=arcade_crt` を GPU で描く (Pi 3 / 4 / 5)。起動時の検査に落ちたら使わない | `0` (使わない) | [gpu-crt.md](gpu-crt.md) |
| `pix68k_display=` | Pi 4 / 400 / 5 で X68000 の画面を出す HDMI の口。`auto` はモニタ (EDID が読める口) を探し、両方にあれば HDMI0、どちらにもなければファームウェアの画面 0。`hdmi0` / `hdmi1` で口を決める。選んだ結果は起動時のログに出る。選ぶのは起動時の 1 回だけなので、起動時にモニタの電源が切れていると画面 0 になる。Pi 400 は本体に番号が書かれていない。microSD カード側の口が `hdmi0`、USB-C の電源側の口が `hdmi1` (Pi 400 の c03130 で確かめた)。電源側の口だけを使うなら `hdmi1` と書いておく。HDMI0 に EDID を返さない機器 (キャプチャ、分配器など)、HDMI1 に EDID を返す機器がつながっていると HDMI1 に出る。`hdmi0` で戻せる | `auto` | |
| `pix68k_ts6bga=1` | TS-6BGA 互換 VRAM をつなぐ (Pi 3 / 4 / 5)。画面が 1 つ (Pi 3 など) なら X68000 の画面と同じ HDMI に出し、ゲストの表示選択で切り替える。画面が 2 つ (Pi 4 / 5) なら第2 HDMI に出す。`1` は `$EE0000`、`2` は `$EF0000` | `0` (無効) | [ts6bga.md](ts6bga.md) |
| `pix68k_fb_rows=0` | 試験用。変わっていない行も毎回フレームバッファに書く (書く行を減らす前の動きと比べるため) | | [baremetal.md](baremetal.md) |
| `pix68k_vsync_measure=600` | 試験用。起動の途中で HDMI の周期を測り、ログに詳しく出す (1〜3000。測る時間は値 x 18ms で、600 なら約 11 秒止まる) | | [baremetal.md](baremetal.md) |
| `pix68k_wfe=0` | 試験用。コア 0 とコア 1 が待つ間、wfe で眠らせずに空回りで待つ (温度や速さを比べるため) | | [baremetal.md](baremetal.md) |
| `pix68k_net=` などの `pix68k_` + ネットワークのキー | `pix68k.cfg` の `net`、`net_ip`、`net_gw`、`net_dns`、`net_name`、`net_allow`、`net_token`、`syslog`、`wifi` と同じ。`cmdline.txt` のほうを使う (`rs232c` は読まない) | | [network-api.md](network-api.md) |
| `pix68k_textdump=N` | 試験用。N 秒ごとにテキスト画面を読み、変わっていればログに出す | | [baremetal.md](baremetal.md) |
| `pix68k_fail_core=N` | 試験用。N 番以降のコアが起動しなかったことにする | | [baremetal.md](baremetal.md) |
| `pix68k_net_probe=1` | 試験用。Neptune-X (`neptune_link=eth`) のリンクがつながったら、X68000 の MAC アドレスから ARP の問い合わせを出し、答えが届いたらログに出す (`baremetal/net_bridge.h`) | | |
| `pix68k_vnc=on` | `pix68k.cfg` の `vnc` と同じ。VNC のサーバを 5900 番で動かす (既定は `off`。`net=on` のときだけ動く) | `off` | [network-api.md](network-api.md) |
| `pix68k_mdns=off` | `pix68k.cfg` の `mdns` と同じ。mDNS で `<net_name>.local` に答えるのをやめる (既定は `on`。`net=on` のときだけ動く) | `on` | [network-api.md](network-api.md) |
| `pix68k_stream_min=0` | 試験用。SASI のイメージを全体を読まずにチャンクだけ読む (`tools/qemu_human68k.sh` の `STREAM=1`) | | [baremetal.md](baremetal.md) |
| `pix68k_deploy=秒数` | `tools/deploy_pi.sh` が使う。指定の秒数動いたらログを書いて再起動する | | [disks-and-scsi.md](disks-and-scsi.md)、[baremetal.md](baremetal.md) |
| `pix68k_update_tryboot=1` / `0` | 試験用。Pi だけでの更新 (#438) で、新しい版を 1 回だけ試してから切り替える (tryboot) かを、機種によらずに決める | 機種による | [settings-menu.md](settings-menu.md) |
| `pix68k_update_trial_wait=秒` | 試験用。tryboot で試している新しい版が、config.txt を書き換えて本採用にするまでの時間 | `30` | [settings-menu.md](settings-menu.md) |
| `pix68k_update_trial_hang=秒` | 試験用。tryboot で試している新しい版が、起動から指定の秒数で固まる (ウォッチドッグを延ばさずに止まる)。ウォッチドッグで再起動し、前の版に戻ることを確かめる。`pix68k_update_trial_wait=` より短くする | | [settings-menu.md](settings-menu.md) |

## ホスト版のコマンドラインのオプション

ホスト版の `pix68k` のオプションの一覧は `host/main.cpp` の先頭の注釈にある。よく使うものは [README](../README.md#ホスト版のオプション) に、
音、RTC の時刻、入力のオプションは [build-and-test.md](build-and-test.md) にある。`--config FILE` で `pix68k.cfg` と同じ形式の設定ファイルを読める
(コマンドラインのほうが優先する。README の表の「ホスト版」の列が「-」のキーは、ホスト版では黙って無視する)。
