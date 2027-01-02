// ホスト版 (Mac/Linux、SDL2) のエントリポイント。X68000 を実時間で動かし、画面を出し、キーボードをつなぐ。
//   pix68k [-r ROM のディレクトリ] [-0 FD0] [-1 FD1] [-h HDF] [--frames N] [その他]
//   -r DIR           IPLROM.DAT と CGROM.DAT の場所 (既定 ~/.cache/pix68k/rom)
//   -0 / -1 FILE     フロッピーディスクのイメージ (XDF / DIM / D88)。書き込めるが、既定ではファイルに書き戻さない
//   -h FILE          SASI のハードディスクのイメージ (HDF、256 バイト / レコード) を ID 0 につなぐ
//                    (名前が .hds なら、SASI ポートにつないだ SCSI のハードディスク。512 バイト / ブロック)
//   --write-back     ディスク (FD、HD) に書き込まれていたら、終了時にイメージのファイルを書き換える
//   --read-only      ディスク (FD、HD) を書き込み禁止にする
//   --frames N       X68000 の N フレーム分動かしたら終わる (CI 用。SDL_VIDEODRIVER=dummy と組み合わせる)
//   --no-wait        実時間に合わせず、できるだけ速く動かす
//   --sram FILE      SRAM の保存先 (既定 ~/.cache/pix68k/sram.dat)。起動時に読み、書き換えられていたら終了時に書く
//   --sram-dir DIR   SRAM の保存先のディレクトリ。ファイル名は CPU ごと (sram.dat、sram30.dat、sram060.dat)。--sram が勝つ。
//                    設定ファイルの sram= と sram_dir= でも指定できる (コマンドラインが優先)
//   --no-sram        SRAM のファイルを読み書きしない
//   --no-boot-warn   SRAM からの起動と、FD のブートセクタの書き換えを知らせない (設定ファイルの boot_warn=off)
//   --screenshot F   終了時の画面を PPM で書き出す
//   --ts6bga 0|1|2   TS-6BGA 互換の VRAM 窓を $EE0000 (1) か $EF0000 (2) に置く (0 はつながない)
//   --ts6bga-screenshot F  終了時の TS-6BGA の VRAM を元の解像度の PPM で書き出す (--ts6bga 1|2 が要る)
//   --type TEXT      起動して --type-after フレーム (既定 900) たったら、TEXT をキーボードから打つ (\n は改行)
//   --no-audio       音を出さない (--no-wait のときも出さない)
//   --wav FILE       音を出す代わりに、48kHz の WAV に書く (--no-wait でも書ける)
//   --time N         RTC の時刻を、地方時の 1970-01-01 00:00:00 から N 秒の時刻から始める (ホストの時間帯は見ない。
//                    1700000000 はどこでも 2023-11-14 22:13:20)。既定はホストの今の地方時。
//                    ゲームによっては RTC の値で動きが変わるので、WAV や画面を前の版と比べるときは決めておく。
//                    RTC が表せるのは 1980〜2079 年なので、その外の時刻は端 (1980-01-01 か 2079-12-31 23:59:59) にする
//   --dump-text      終了時のテキスト画面を、読めた半角の字で書き出す (読めない字は ?。試験用)
//   --message TEXT   ウィンドウの左上に TEXT (UTF-8。\n は改行) を重ねて出す (ベアメタル版の POST /message と同じ。
//                    platform/osd_message.h)。1 行は半角 10 桁 (全角は 2 桁) で折り返し、4 行まで。入りきらなければ
//                    4 行目の終わりを「…」にする。--message-sec N 秒 (既定 10、0 なら出したまま) で消える
//   --message-dump F 試験用。--message の字の絵 (1 倍) を PPM で書き出す (CGROM の全角の字を確かめる)
//   --test-pattern   X68000 を動かさず、M0 のテストパターンを出す (キーを押すと色が変わる)
//   --clock 10|16|24 X68000 の CPU のクロック (MHz)。10 は初代〜SUPER、16 は XVI (既定)、24 は XVI を 24MHz に
//                    クロックアップしたもの
//   --clock 25..196  --cpu 68060 のときの 68060 のクロック (MHz)。50 は実機の 060turbo (既定)。ほかの値は、ボードの
//                    オシレータを替えたのと同じ扱いで、本体のバス (25MHz) の時間は変わらない。CPU に合わないクロックは
//                    使わない (警告を出して、その CPU の既定にする)
//   --cpu 68000|68030  68030 なら X68030 (68030 25MHz と 68882)。IPL ROM は IPLROM30.DAT を読み、
//                    SRAM の既定は ~/.cache/pix68k/sram30.dat になる
//   --ipl FILE       IPL ROM のファイル (既定は -r の場所の IPLROM.DAT / IPLROM30.DAT)
//   --high-mem MB    X68030 のハイメモリ ($01000000 から、最大 16MB)
//   --cpu 68060      060turbo (68060 50MHz、FPU は 68060 の内蔵)。IPL ROM は -r の場所の IPLROM060.DAT (68060 で動く
//                    IPL ROM。XEiJ の IPLROM 1.6 を書き出したものなど)、なければ IPLROM30.DAT (x68k/machine.cpp の
//                    patchIplFor060)。IPLROM060.DAT のときは、ROM30_060.DAT があれば $FC0000 からの ROM にする。
//                    SRAM の既定は sram060.dat
//   --local-mem MB   060turbo のローカルメモリ ($10000000 から、最大 256MB、既定 128MB)
//   --ram MB         本体のメモリ (1-12MB、既定 4MB)
//   --scsi-ex        外付け SCSI ボード (CZ-6BS1 相当) をつなぐ。ROM は -r の場所の SCSIEXROM.DAT
//   --no-scsi-ex     外付け SCSI ボードをつながない (設定ファイルの scsi_ex=on を打ち消す)
//   --scsi-ex-rom F  外付け SCSI ボードの ROM のファイル ($EA0000 からの 8192 バイトか $EA0020 からの 8160 バイト)。
//                    指定すると --scsi-ex も付けたことになる
//   --fpu-board [N]  数値演算プロセッサボード (CZ-6BP1 相当、MC68881) をつなぐ ($E9E000。--no-fpu-board で外す)。
//                    続けて 2 を書くと 2 枚目も $E9E080 につなぐ (1 なら 1 枚。--fpu-board だけと同じ)
//   --mercury        まーきゅりーゆにっと (16 ビットの PCM と YMF288 2 個、$ECC080) をつなぐ (--no-mercury で外す)
//   --mercury-rhythm DIR  YMF288 のリズム音源の音 (2608_BD.WAV など 6 つの WAV。platform/opn_rhythm.h) を置いたディレクトリ。
//                    指定しなければ ROM のディレクトリから探す。なければリズムは鳴らない
//   --joy1 D / --joy2 D  ジョイスティックのポート 1 / 2 につなぐもの (設定ファイルの joy1= / joy2=)。digital (既定) はふつうの
//                    ジョイスティック、cyber はサイバースティックのアナログモード (ゲームコントローラの右スティックと、スロットルに左スティックの上下とタッチパッド)、
//                    capcom はカプコンの 6 ボタンのコントローラー、megadrive はメガドライブの 6 ボタンのパッド (docs/six-button-pad.md)
//   --joy1-map M / --joy2-map M  capcom か megadrive にしたポートで、ゲームパッドの位置ごとに送るボタン
//                    (設定ファイルの joy1_map= / joy2_map=。「right:b down:c left:a up:b*」のように書く。docs/six-button-pad.md)
//   --cyber-swap     サイバースティックにしたポートで、左スティックをスティック、右スティックの上下をスロットルにする
//                    (設定ファイルの cyber_swap=on。既定は右スティックがスティック)
//   --cyber-invert-y サイバースティックにしたポートで、スティックの上下を反転する (設定ファイルの cyber_invert_y=on)
//   --cursor-numpad  カーソルキーをテンキーの 8 / 2 / 4 / 6 として X68000 に送る (設定ファイルの cursor_numpad=on。
//                    --no-cursor-numpad で打ち消す)
//   --hold-key U:N   試験用。N 回めから、usage が U (16 進) のキーを押したままにする (押し続けないと読まれないキーのため。e3 は OPT.1)
//   --cyber-debug    サイバースティックにしたポートについて、ゲームコントローラから読んだ軸、覚えた中央、X68000 に渡す値を
//                    標準エラーに出す (1 秒に 4 回まで。環境変数 PIX68K_CYBER_DEBUG でも同じ)
//   --cyber-test P:Y,X,T,B  試験用。サイバースティックにしたポート P (1 か 2) の軸 (上下、左右、スロットル。0-255) とボタン
//                    (16 進。platform::InputSink::AnalogButton) を、この値に固定する。終わるときに転送の数と速さを出す
//   --sprite-ram S   スプライトのメモリの量 (設定ファイルの sprite_ram=)。32k (既定) は改造なし、64k はスプライトのメモリを
//                    増設した状態にする (PCG を 512 個にする改造。x68k/video.h)
//   --stereo S       立体視端子 (3D スコープ) を使うソフトの絵の出し方 (設定ファイルの stereo=)。off (既定) は今までどおり、
//                    sbs は左右の目の絵を左右に並べて出す (Side by Side。platform/stereo_sbs.h)。--screenshot は、
//                    並べて出していれば並べた絵を書く
//   --window-size WxH  起動時のウィンドウの大きさ (画素。例: 1280x960。既定は 768x512。320x240 から 7680x4320)。起動後は
//                    ふつうに大きさを変えられる
//   --fullscreen     枠なしのフルスクリーンで起動する (Alt + Enter で切り替え)
//   --video-scale S / --video-filter F / --arcade-crt-glow G / --osd M / --cyber-usb-deadzone N / --fuk-lead US
//                    設定ファイルの video_scale= / video_filter= / arcade_crt_glow= / osd= / cyber_usb_deadzone= / fuk_lead= と同じ値
//   --cpu32-core C   68030 / 68060 のコア (設定ファイルの cpu32_core= と同じ値。prev (既定) か yac68k)
//   --cpu060-wait W  yac68k の 68060 のバスの時間 (設定ファイルの cpu060_wait= と同じ値。estimate (既定)、none、
//                    ns の値 7 つを , で区切ったもの)
//   --boot-warn / --fpu  設定ファイルの boot_warn=off / fpu030=off を打ち消す (--no-boot-warn、--no-fpu の反対)
//   --scale-up F     画面を拡大して出すときの補間 (設定ファイルの scale_up=)。nearest (最近傍)、linear (バイリニア)、
//                    sharp (最近傍で整数倍に広げてからバイリニア。既定)
//   --scale-down F   画面を縮小して出すときの補間 (設定ファイルの scale_down=)。nearest、linear、area (CPU の面積平均。既定)
//   --stereo-swap    左右の目を入れ替える (設定ファイルの stereo_swap=on。--no-stereo-swap で打ち消す)
//   --neptune        ネットワークボード Neptune-X (NE2000 互換、$ECE000) をつなぐ (--no-neptune で外す)
//   --neptune-link L フレームの送受信の先 (echo (既定)、loopback、pcap:IF、tap:NAME、nat。host_ether.h)。--neptune も付けたことになる
//   --neptune-mac M  ボードの MAC アドレス (既定 02:68:6b:00:00:01)
//   --rs232c SPEC    RS-232C (SCC のチャネル A) の相手 (設定ファイルの rs232c=)。tcp:PORT で 127.0.0.1 の PORT に待ち受け、
//                    tcp:ADDR:PORT で ADDR に待ち受ける。off (既定) はつながない (host_serial.h)
//   --fuk SPEC       FUK (USB でつなぐ実物の FDC と FDD) を、内蔵の FDC の代わりに使う (設定ファイルの fuk=)。
//                    on で Linux のポートの名前から探し、PORT_A,PORT_B で 2 本のシリアルポートの名前を書く (host_fuk.h)。
//                    使っている間は -0 / -1 のイメージを使わず、ステートは保存できない。見つからなければ内蔵の FDC のまま動かす
//   --fuk-read N FILE  FUK のドライブ N (0-3) のディスク (2HD) を XDF のイメージ FILE に読み出して終わる (X68000 は動かさない。
//                    --fuk も要る。ディスクには書かない。FILE があれば上書きしない)
//   --midi           MIDI ボード CZ-6BM1 (YM3802、$EAFA00、IRQ4) をつなぐ (--no-midi で外す)
//   --midi-sf2 FILE  MIDI ボードが送った MIDI を、この SoundFont (SF2) で鳴らして音に混ぜる。--midi も付けたことになる
//                    (指定しなければ、送った MIDI は捨てる)
//   --midi-voices N  SoundFont の音源の同時に鳴らすボイスの数 (4-256、既定 48)
//   --vol NAME=dB    音量。NAME は opm、adpcm、mercury (まーきゅりーゆにっとの PCM)、ymf288、midi、cd、master (全体)。
//                    dB は -40 から 12 の整数か off (既定は 0)。何度でも書ける。設定ファイルでは vol_opm=-6 のように書く
//   --midi-out OUT   MIDI の音源: sf2 (既定。--midi-sf2 の SoundFont)、mt32 (--midi-mt32-ctrl と --midi-mt32-pcm の
//                    ROM で Munt を鳴らす)、sc55 (--midi-sc55 の ROM で Nuked-SC55 を鳴らす)、none (捨てる)。
//                    host (ホスト OS の MIDI 出力デバイスに送る。--midi-host-port で選ぶ)、
//                    uart (ベアメタル版で UART から実機の音源に送るバイト列を、--midi-dump のファイルに書く)
//   --midi-host-port list|N|NAME  --midi-out host の出力デバイス。list は一覧を出して終わる。N は一覧の番号、NAME は名前の
//                    一部 (大文字と小文字は区別しない)。指定しなければ OS の既定。--midi と --midi-out host も付けたことになる
//                    (設定ファイルでは midi_host_port=)。--midi-uart-family で、止めるバイトと送り直しを MT-32 向けにできる。
//                    Linux は ALSA のシーケンサのキューで、そのフレームが鳴る時刻に合わせて送る (host/alsa_midi.h)
//   --midi-delay MS  Linux の --midi-out host で、MIDI をそのフレームが鳴る時刻より何 ms 遅らせるか
//                    (既定 0。0-500。相手の音源の遅れの分を合わせる。設定ファイルでは midi_host_delay=)
//   --midi-mt32-ctrl FILE  MT-32 / CM-32L の CONTROL の ROM。--midi と --midi-out mt32 も付けたことになる
//   --midi-mt32-pcm FILE   MT-32 / CM-32L の PCM の ROM。--midi と --midi-out mt32 も付けたことになる
//   --midi-sc55 DIR  SC-55mkII の 5 つの ROM を置いたディレクトリ (platform/sc55_synth.h)。--midi と --midi-out sc55 も
//                    付けたことになる
//   --midi-dump FILE MIDI のバイト列をファイルに書く (試験用)。--midi-out uart なら、ベアメタル版が UART に送るバイト列
//                    (リセットのときに止めるバイトを差し込んだもの。platform/uart_midi.h)。それ以外なら、音源に渡したバイト列
//                    (音源が鳴らせなくても書く)
//   --midi-uart-family gs|mt32  --midi-out uart と host の先の音源 (設定ファイルの midi_uart_family=)。止めるバイトが変わる
//   --sc ID FILE     SCSI のハードディスクのイメージ (HDS、512 バイト / ブロック) を SCSI ID (0-6) につなぐ。
//                    外付け SCSI ボードがあればそちら、なければ内蔵 SCSI (X68030 と 060turbo) につなぐ
//   --cd FILE        CD-ROM のイメージ (ISO、2048 バイト / セクタ。または CUE シートと、そこに書かれた BIN / WAV) を
//                    SCSI の CD-ROM 装置としてつなぐ (読み出しだけ)。つなぐ先は --sc と同じ。ID は --cd-id (既定 6)。
//                    CUE シートのオーディオのトラックは、PLAY AUDIO のコマンドで再生できる (音は、X68000 の出力のフィルタを通さずに OPM / ADPCM の音に足す)。
//                    メニューの CD-ROM で、動かしたまま媒体を入れ替えられる (x68k/cd_drive.h)
//   --max-speed      CPU (68000 / 68030 / 68060) の命令を、実時間に間に合う範囲で一番速く動かす (x68k/max_speed.h。周辺機器と
//                    画面は実時間のまま)。終わるときに、そのときの速さ (既定のクロックの何 % か。060turbo では
//                    選んだクロック (--clock) の実機の 68060 の何 % か) を出す
//   --speed060 N     古い書き方。060turbo のクロックを --clock × N / 100 (MHz。四捨五入して 25 から 196) に読み替える
//                    (5 から 6400、既定 100)。--max-speed-limit も、上限の速さが同じになるよう読み替える
//   --max-speed-limit N  060turbo で、--max-speed が上げる速さの上限 (同じ単位。既定の 0 は上限なし。100 で実機の速さまで)
//   --bus-sync-sprite  X68030 と 060turbo で、スプライト ($EB0000-$EBFFFF) の読み書きも、I/O と同じ 1.6 マイクロ秒ごとの
//                    区切りにそろえる (既定はそろえない。測っていない仮定の値。設定ファイルの bus_sync_sprite=on)
//   --fc2-cut        FC2 ピンをカットした本体にする。本体が CPU のユーザモードとスーパーバイザモードを区別できなくなり、
//                    CPU のアクセスにスーパーバイザ保護が働かなくなる (DMAC の転送には働く。既定はカットしていない。
//                    設定ファイルの cut_fc2_pin=on)。
//                    NetBSD/x68k の X サーバを動かすときの改造 (機種や CPU を問わない) で、ユーザプロセスがスーパーバイザ専用の I/O を mmap して直接使う OS では要る
//   --internal-scsi auto|on|off  内蔵 SCSI のある機種か (既定 auto は IPL ROM のファイルで見分ける)。内蔵 SCSI の ROM が
//                    ないときの $FC0000-$FDFFFF を、on はバスエラー、off は IPL ROM と同じものにする (設定ファイルの internal_scsi=)
//   --sram-memsize fix|keep  fix (既定) なら起動のたびに、SRAM に書かれたメインメモリの容量をエミュレータの容量
//                    (--ram、既定 4MB) に書き換える。keep なら SRAM の値をそのまま使う (設定ファイルの sram_memsize=)
//   --sram-boot DEV  起動のたびに SRAM の起動装置を書き換える (SWITCH.X の BOOT= の書き方。std、hd0-hd15、scsi0-scsi6、
//                    2hd0-2hd3、rom$XXXXXX、ram$XXXXXX。既定 keep は変えない)。SRAM のファイルにも保存される
//                    (設定ファイルの sram_boot=)
//   --joy-keys       カーソルキーと Z / X をジョイスティック 1 (上下左右とトリガ A / B) にする。
//   --joy-menu-ok circle|cross  ソニーのゲームパッドの、設定メニューの決定のボタン (設定ファイルの joy_menu_ok=。
//                    既定は circle (○)。ゲームのトリガは変わらない)
//                    これらのキーは X68000 のキーボードには送らない (既定では送る)
//   --config FILE    設定ファイル (ベアメタル版の pix68k.cfg と同じ形式と項目。platform/settings.h)。
//                    コマンドラインのほうが優先する。ファイル名の値は、/ で始まらなければ設定ファイルのディレクトリから。
//                    メニューの「Save settings」はこのファイルに書く (知らない行と注釈は残す)
//   --profile NAME   起動の組み合わせ: --config のディレクトリの pix68k-NAME.cfg を、--config のファイルの共通の項目
//                    (ネットワーク、画面の出し方など) に重ねて読む (platform/boot_profile.h。ベアメタル版の起動時の
//                    メニューで選ぶのと同じ)。autotype= があれば --type / --type-after (autotype_wait= 秒を 55 フレーム / 秒で
//                    数える) にする。メニューの「Save settings」は、共通の項目を --config に、そのほかを pix68k-NAME.cfg に書く
//                    (「Save as new」なら、新しい pix68k-NAME.cfg を作って切り替える。--profile がなくても選べる)
//                    組み合わせはメニューの「Boot profile」でも切り替えられる
//   --image-dir DIR  メニューでディスクのイメージを選ぶディレクトリ (既定は --config のディレクトリ、
//                    なければ ~/.cache/pix68k/disk)
//   --state-dir DIR  ステートのファイル (state0.p68 から state9.p68) の場所 (既定 ~/.cache/pix68k)
//   --press KEYS     試験用。--press-after 回 (既定 60) 回ってから、KEYS (コンマで区切ったキーの名前か usage の
//                    16 進: menu f12 up down left right enter esc home end pgup pgdn、例 menu,down,enter) を
//                    2 回に 1 つずつ押して離す。shift+ か alt+ を前に付けると、左 Shift か左 Alt を押しながら押す (例 shift+f12)。
//                    メニューを開いている間も数える
//   --pad-press LIST 試験用。仮想のゲームパッドをつなぎ、LIST (コンマで区切った 回:ボタン) のとおりに押す。その回から、書いた
//                    ボタンだけを押したままにする (ボタンは back start a b x y l r up down left right を + でつなぐ。- は全部離す。例 200:back,240:back+start,250:-)
// 設定メニュー: F12 (か Scroll Lock、Application) で開く (platform/menu.h)。開いている間は X68000 を止める。
// 音を鳴らしたまま変えるミキサー (#364): Shift + F12 (か Scroll Lock、Application) で開く / 閉じる (platform/mixer.h)。
// X68000 は止めないが、開いている間、キー、マウス、ゲームコントローラは X68000 に送らない。
// ホスト版では F12 をメニューに使うので、X68000 の XF2 は F12 では打てない (JIS キーボードの無変換で打てる)。
// マウス: ウィンドウの中を左クリックすると、ホストのマウスを X68000 のマウスにする (カーソルは消え、
// ウィンドウから出なくなる)。中ボタンのクリックか、Ctrl と Alt (Mac は control と option) を同時に押すと戻る。
// ウィンドウからフォーカスが外れたときも戻る。
// ジョイスティック: SDL のゲームコントローラ (つないだ順に 1、2) の十字キーと左スティックを上下左右、
// A をトリガ A、B をトリガ B、Y (上のボタン) をトリガ A の連射、X (左のボタン) をトリガ B の連射にする。
// ウィンドウのタイトルに、キーボードの LED (CAPS、かな、INS など) とマウスの状態を出す。
// ROM がなければ、そのことを表示してテストパターンを出す (ROM のない CI でも host_smoke が通るように)。
#include <SDL.h>
#include <dirent.h>

#ifdef _WIN32
// Windows (MinGW) にない POSIX の関数の置き換え
#include <io.h>
#include <stdlib.h>
extern "C" __declspec(dllimport) int __stdcall MoveFileExA(const char*, const char*, unsigned long);
extern "C" __declspec(dllimport) unsigned long __stdcall GetFileAttributesA(const char*);
extern "C" __declspec(dllimport) unsigned __stdcall GetConsoleOutputCP(void);
extern "C" __declspec(dllimport) int __stdcall SetConsoleOutputCP(unsigned);
static inline int fsync(int fd) { return _commit(fd); }
#include <mbctype.h>
// パスの区切りの \ を / にそろえる。ふだんはマニフェストでコードページを UTF-8 にしてあり、UTF-8 の 2 バイト目以降に
// 0x5C は出てこない。マニフェストが無視される古い Windows (CP932) のために、2 バイト文字の 2 バイト目 (「表」は 95 5C) は変えない
extern "C" __declspec(dllimport) unsigned __stdcall GetACP(void);
static void toSlashes(char* s) {
    const bool utf8 = GetACP() == 65001; // UTF-8 の多バイトの扱いは _ismbblead に任せない
    for (unsigned char* c = (unsigned char*)s; *c; c++) {
        if (!utf8 && _ismbblead(*c) && c[1]) c++;
        else if (*c == '\\') *c = '/';
    }
}
// _fullpath は区切りを \ で返すので / にそろえる (cfgValue() は / で、設定ファイルのディレクトリの中かを見る)。
// out が nullptr なら、realpath() と同じく malloc した領域を返す
static inline char* realpath(const char* p, char* out) {
    char* r = _fullpath(out, p, PATH_MAX);
    if (!r) return nullptr;
    toSlashes(r);
    return r;
}
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <limits.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <system_error>
#include <vector>

#include "host_ether.h"
#include "fuk_read.h"
#include "host_file.h"
#include "host_fuk.h"
#include "host_midi.h"
#include "host_serial.h"
#include "real_floppy_dev.h"
#include "alsa_midi.h"
#include "window_icon.h"

#include "platform/crt_effect.h"
#include "platform/crt_arcade.h"
#include "platform/cyber_usb.h"
#include "platform/input_map.h"
#include "platform/boot_profile.h"
#include "platform/cue_sheet.h"
#include "platform/key_remap.h"
#include "platform/menu.h"
#include "platform/menu_glyphs.h"
#include "platform/menu_paint.h"
#include "platform/mixer.h"
#include "platform/osd.h"
#include "platform/boot_warn.h"
#include "platform/osd_message.h"
#include "platform/platform.h"
#include "platform/setting_warning.h"
#include "platform/settings_file.h"
#include "platform/mt32_synth.h"
#include "platform/opn_rhythm.h"
#include "platform/sc55_synth.h"
#include "platform/sf2_synth.h"
#include "platform/uart_midi.h"
#include "platform/time_arg.h"
#include "platform/sound_info.h"
#include "platform/state_files.h"
#include "platform/stereo_sbs.h"
#include "platform/wav_file.h"
#include "platform/test_pattern.h"
#include "platform/touch_mouse.h"
#include "x68k/machine.h"
#ifndef PIX68K_NO_CPU020
#include "yac68k/m68060.h"
#endif
#include "x68k/max_speed.h"
#include "x68k/render.h"
#include "x68k/sram_file.h"
#include "x68k/state.h"
#include "x68k/textscreen.h"

namespace {

// FUK の異常終了したコマンドと、つなぎ直した理由 (#400)
void logFukEvents(x68k::Fuk& fuk) {
    x68k::Fuk::Event e;
    while (fuk.takeEvent(e)) {
        char text[x68k::Fuk::EVENT_TEXT];
        x68k::Fuk::formatEvent(e, text, sizeof text);
        fprintf(stderr, "fuk: %s\n", text);
    }
}

// ホスト版の設定の既定の値。video_scale はウィンドウに合わせて 4:3 を保って最大 (aspect。ウィンドウが小さくても切らない)。
// v0.1.0 の scale= と scanline= は、v0.1.0 のホスト版と同じく読まない
// (ベアメタル版の項目として残す。保存でも書き直さない)
platform::Settings hostDefaultSettings() {
    platform::Settings d;
    d.videoScale = platform::VIDEO_SCALE_ASPECT;
    d.legacyVideo = 0;
    return d;
}

// stereo=sbs (#541): 表示期間の終わり (x68k::Renderer::setFrameEndHook()) に、描き終えたフレームを目の絵として写す。
// Machine::runFrame() は次のフレームの表示期間に入ってから戻ることがあり、戻ってから写すと、次のフレーム (反対の目) の
// 上のほうのラインが混ざるため (ベアメタル版は Emulator::publishFrame() が同じ時機に写す)
struct HostStereo {
    platform::StereoSbs sbs;
    const x68k::Renderer* renderer = nullptr;
    const uint32_t* screen = nullptr; // Renderer の描く先 (1 行 pitch 画素)
    int pitch = 0;
    bool ready = false; // 最後に終えたフレームを、左右に並べて出すか
    static void frameEnd(void* ctx) {
        HostStereo& h = *(HostStereo*)ctx;
        h.ready = h.sbs.update(h.renderer->frameStereo(), h.screen, h.pitch, h.renderer->width(), h.renderer->height());
    }
    bool takeReady() {
        const bool r = ready;
        ready = false;
        return r;
    }
};

class SdlVideo : public platform::Video {
public:
    // texW は X68000 の画面を受け取るテクスチャの幅 (stereo=sbs なら、左右に並べた絵が入る幅)
    bool init(int w, int h, int texW = x68k::Renderer::MAX_WIDTH) {
        texW_ = texW;
        window_ = SDL_CreateWindow("pix68k", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window_) return false;
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 16)
        // Windows キー (X68000 の OPT.1 / OPT.2) を押しても、スタートメニューが開かないようにする。このウィンドウが
        // 選ばれている間だけ効き、Alt + Tab は使える (SDL_HINT_ALLOW_ALT_TAB_WHILE_GRABBED の既定)
        SDL_SetWindowKeyboardGrab(window_, SDL_TRUE);
#endif
        // ウィンドウのアイコン (host/window_icon.h。macOS では Dock のアイコンも変わる)。作れなければ既定のまま
        if (SDL_Surface* icon = SDL_CreateRGBSurfaceFrom(const_cast<uint32_t*>(kWindowIcon), kWindowIconSize, kWindowIconSize, 32,
                                                         kWindowIconSize * 4, 0xff000000u, 0x00ff0000u, 0x0000ff00u, 0x000000ffu)) {
            SDL_SetWindowIcon(window_, icon);
            SDL_FreeSurface(icon);
        }
        // 速さは X68000 の時間に合わせるので、ホストの垂直同期 (60Hz) は待たない
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer_) return false;
        texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING,
                                     texW_, x68k::Renderer::MAX_HEIGHT);
        if (!texture_) return false;
        // テクスチャの大きさの上限 (分からなければ、どの GPU でも使える大きさ)
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(renderer_, &info) == 0) {
            // 0 は上限なし (SDL のソフトウェアの描画)
            maxTexW_ = info.max_texture_width > 0 ? info.max_texture_width : 8192;
            maxTexH_ = info.max_texture_height > 0 ? info.max_texture_height : 8192;
        }
        return true;
    }
    // ウィンドウの中の描く範囲の大きさ (画素)。取れなければ false
    bool outputSize(int& w, int& h) const {
        return SDL_GetRendererOutputSize(renderer_, &w, &h) == 0 && w > 0 && h > 0;
    }
    // 次の present() に渡す絵が、左右の目の絵を並べたものか (stereo=sbs。platform/stereo_sbs.h)。並べた絵は、
    // video_scale= に関係なくウィンドウいっぱいに出し、ゆがみ (curve) は掛けない (ベアメタル版の CKernel::ShowFrame() と同じ)
    void setStereo(bool on) { stereo_ = on; }
    void setTitle(const char* title) {
        if (window_) SDL_SetWindowTitle(window_, title);
    }
    // 枠なしのフルスクリーン (モニタの解像度のまま)。戻すと、フルスクリーンにする前のウィンドウの大きさに戻る
    void setFullscreen(bool on) {
        if (window_ && SDL_SetWindowFullscreen(window_, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0)
            fprintf(stderr, "cannot change the fullscreen mode: %s\n", SDL_GetError());
    }
    bool fullscreen() const { return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0; }
    // 画面の隅の数字 (osd=fps。platform/osd.h)。valid() でなければ出さない。次の present() から出す
    // overlay が false (osd=on) なら、X68000 の画面に重なるときは出さない
    void setOsd(const platform::OsdValue& packed, bool overlay = true) {
        osd_ = packed;
        osdOverlay_ = overlay;
    }
    // 左上のメッセージ (platform/osd_message.h)。g が nullptr なら出さない。gen が変わったら描き直す。次の present() から出す
    void setMessage(const platform::MessageGlyphs* g, uint32_t gen) {
        msg_ = g;
        msgGen_ = gen;
    }
    // 左下のミキサー (platform/mixer.h)。v が nullptr か、閉じていれば出さない。次の present() から出す
    void setMixer(const platform::MixerView* v) { mixer_ = v; }
    // 画面の出し方 (video_scale= の VideoScale と、video_filter= の CrtPreset のビット)。次の present() から使う
    // モニタの枠 (cz-600de、cz-600db) はホスト版では使わない (起動するときにログで知らせる)
    void setVideo(int scale, int filter, int glow) {
        scale_ = scale;
        arcadeGlow_ = glow;
        arcadeCrt_ = platform::arcadeCrtOnHost() && (filter & platform::CRT_ARCADE) != 0;
        crt_ = arcadeCrt_ ? 0 : filter & platform::CRT_EFFECT_BITS; // arcade_crt とほかの効果は一緒に掛けない
    }
    // 拡大と縮小の補間の仕方 (scale_up= と scale_down= の platform::Resample)。次の present() から使う
    void setScaleFilter(int up, int down) {
        scaleUp_ = up;
        scaleDown_ = down;
    }
    ~SdlVideo() override {
        if (crtTexture_) SDL_DestroyTexture(crtTexture_);
        for (Part& p : parts_) {
            if (p.shrink) SDL_DestroyTexture(p.shrink);
            if (p.enlarge) SDL_DestroyTexture(p.enlarge);
        }
        if (mixerTexture_) SDL_DestroyTexture(mixerTexture_);
        if (msgTexture_) SDL_DestroyTexture(msgTexture_);
        if (osdTexture_) SDL_DestroyTexture(osdTexture_);
        if (texture_) SDL_DestroyTexture(texture_);
        if (renderer_) SDL_DestroyRenderer(renderer_);
        if (window_) SDL_DestroyWindow(window_);
    }
    // X68000 の画面をウィンドウに描く。置き方はベアメタル版と同じ (platform::videoWindowFrame())。
    // 描くのはウィンドウの画素の座標で (SDL_RenderSetLogicalSize() は使わない)
    void present(const uint32_t* pixels, int width, int height, int pitch) override {
        if (width <= 0 || height <= 0) return;
        if (width > texW_) width = texW_;
        if (height > x68k::Renderer::MAX_HEIGHT) height = x68k::Renderer::MAX_HEIGHT;
        width_ = width;
        height_ = height;
        // 前のフレームで中間のテクスチャからウィンドウに戻せなかったら、戻せるまで何も描かない
        if (SDL_GetRenderTarget(renderer_) != nullptr) targetLost_ = true;
        if (targetLost_ && SDL_SetRenderTarget(renderer_, nullptr) != 0) return;
        targetLost_ = false;
        SDL_RenderClear(renderer_);
        int ow = 0, oh = 0;
        if (SDL_GetRendererOutputSize(renderer_, &ow, &oh) != 0 || ow <= 0 || oh <= 0) ow = oh = 0;
        if (stereo_ && ow > 0) {
            // 左右に並べた絵はウィンドウの幅いっぱいに出す。4:3 より縦に長いウィンドウでは (video_scale=full でなければ)、
            // 高さを 幅 * 3 / 4 にして上下を空ける (HMD が左右の半分を横に伸ばしたあとの絵が 4:3 になる)。
            // ベアメタル版は並べた絵の中に上下の余白を入れるが、ホスト版は縦に長いウィンドウでバッファの行数が足りなくなるので、
            // ウィンドウの中の置き方で合わせる
            const int sh = platform::stereoWindowHeight(ow, oh, scale_ == platform::VIDEO_SCALE_FULL);
            frame_ = platform::videoWindowFrame(platform::VIDEO_SCALE_FULL, ow, sh, width, height);
            frame_.s.dstY += (oh - sh) / 2;
        } else {
            frame_ = platform::videoWindowFrame(scale_, ow, oh, width, height);
        }
        const platform::FrameScale& fs = frame_.s;
        if (fs.dstW > 0 && !presentCrt(pixels, pitch)) {
            // 効果がなければ、scale_up= / scale_down= の補間で写す (SDL_HINT_RENDER_SCALE_QUALITY には左右されない)
            const SDL_Rect src = {fs.srcX, fs.srcY, fs.srcW, fs.srcH};
            const SDL_Rect dst = {fs.dstX, fs.dstY, fs.dstW, fs.dstH};
            const platform::ResamplePick pick = platform::pickResample(scaleUp_, scaleDown_, src.w, src.h, dst.w, dst.h);
            const bool area = pick.mode == platform::RESAMPLE_BEST && pick.shrink;
            if (!area) uploadFrame(pixels, width, height, pitch, pick.mode != platform::RESAMPLE_NEAREST);
            if (pick.mode == platform::RESAMPLE_NEAREST) {
                copyFrame(SDL_ScaleModeNearest, src, dst);
            } else if (stereo_ && src.w % 2 == 0 && dst.w >= 2) {
                // 左右の目の絵を並べた絵は、真ん中で反対の目の絵が混ざらないように、半分ずつ写す
                const int sw = src.w / 2, dw = dst.w / 2;
                resample(parts_[0], pick, pixels, pitch, {src.x, src.y, sw, src.h}, {dst.x, dst.y, dw, dst.h}, true);
                if (!targetLost_)
                    resample(parts_[1], pick, pixels, pitch, {src.x + sw, src.y, sw, src.h}, {dst.x + dw, dst.y, dst.w - dw, dst.h}, true);
            } else {
                resample(parts_[0], pick, pixels, pitch, src, dst, false);
            }
        }
        if (targetLost_) return;
        osdRect_ = platform::OsdRect();
        // 隅の表示を置く範囲。並べた絵を出しているときは、ウィンドウの左半分に置き、右半分の同じ位置にも描く
        // (左右の目の両方に見えるように。ベアメタル版と同じ platform::osdStereoHalf())
        half_ = stereo_ && fs.dstX == 0 && fs.dstW == ow ? platform::osdStereoHalf(ow) : 0;
        placeW_ = half_ != 0 ? half_ : ow;
        picW_ = half_ != 0 ? half_ : fs.dstW;
        // ミキサーに重なる数字とメッセージは出さない (ベアメタル版と同じ)
        const bool mixer = mixer_ != nullptr && mixer_->open && ow > 0;
        // 片目の幅に入らなければ (縦に長い小さなウィンドウ)、左右の目にまたがって 1 つだけ出す (platform::placeStereoMixer())
        mixerRect_ = mixer ? platform::placeStereoMixer(ow, oh, fs.dstX, fs.dstY, fs.dstW, fs.dstH, half_) : platform::OsdRect();
        if (osd_.valid()) drawOsd();
        if (msg_ != nullptr && msg_->lines != 0) drawMessage();
        if (mixerRect_.w > 0) drawMixer();
        SDL_RenderPresent(renderer_);
    }

private:
    // 1 つの軸の、縮小の重みの表。出力の画素 o ごとに、元の画素 start[o] から cnt[o] 個を、w (合計 kWeightOne) で混ぜる
    struct AxisWeights {
        int srcN = 0, dstN = 0;
        std::vector<int> start, cnt, off; // off[o] は w の中の位置
        std::vector<uint32_t> w;
    };
    // 1 枚の絵 (立体視なら片目の絵) を写すのに使うもの
    struct Part {
        SDL_Texture* shrink = nullptr; // 縮小して出すときの、CPU で面積平均した絵 (dst の大きさ)
        int shrinkW = 0, shrinkH = 0;
        AxisWeights x, y;
        SDL_Texture* enlarge = nullptr; // 拡大して出すときの、整数倍に広げた絵 (presentEnlarged())
        int enlargeW = 0, enlargeH = 0;
    };
    static constexpr int kWeightOne = 4096;
    static constexpr uint64_t kHalf = kWeightOne / 2; // 四捨五入に足す
    // XRGB の 3 色を、64 ビットの数の 42、21、0 ビット目からに置く
    static uint64_t spreadRgb(uint32_t c) {
        return (uint64_t)(c & 0xff0000) << 26 | (uint64_t)(c & 0xff00) << 13 | (c & 0xff);
    }

    // 元の n 画素を m 画素に出す表を作る。出力 1 画素が覆う範囲の、元の画素との重なりの長さで混ぜる (面積平均)。
    // 等倍ならそのまま。拡大の軸 (縮小の軸と一緒に出すとき) は、画素の中は元の 1 画素で、境目の画素だけ 2 画素を混ぜる
    static void buildAxis(AxisWeights& a, int n, int m) {
        a.srcN = n;
        a.dstN = m;
        a.start.assign((size_t)m, 0);
        a.cnt.assign((size_t)m, 1);
        a.off.assign((size_t)m, 0);
        a.w.clear();
        for (int o = 0; o < m; o++) {
            a.off[(size_t)o] = (int)a.w.size();
            // 元の画素 i は [i * m, (i + 1) * m)、出力の画素 o は [o * n, (o + 1) * n) (どちらも m * n を n、m 個に割った単位)
            const int64_t lo = (int64_t)o * n, hi = lo + n;
            const int i0 = (int)(lo / m);
            int i1 = (int)((hi - 1) / m);
            if (i1 >= n) i1 = n - 1;
            a.start[(size_t)o] = i0;
            a.cnt[(size_t)o] = i1 - i0 + 1;
            // 端からの累計を丸めて差を取る (合計がちょうど kWeightOne になり、丸めの誤差が 1 つの画素に集まらない)
            int before = 0;
            for (int i = i0; i <= i1; i++) {
                const int64_t e = (int64_t)(i + 1) * m < hi ? (int64_t)(i + 1) * m : hi;
                const int upTo = (int)(((e - lo) * kWeightOne + n / 2) / n);
                a.w.push_back((uint32_t)(upTo - before));
                before = upTo;
            }
        }
    }

    // 絵 (か片目の絵) を、scale_up= / scale_down= の補間で写す。alone なら、src の外の画素を混ぜない
    void resample(Part& p, const platform::ResamplePick& pick, const uint32_t* pixels, int pitch, const SDL_Rect& src,
                  const SDL_Rect& dst, bool alone) {
        const bool best = pick.mode == platform::RESAMPLE_BEST;
        if (best && pick.shrink) {
            if (presentShrunk(p, pixels, pitch, src, dst)) return;
            uploadFrame(pixels, src.x + src.w, src.y + src.h, pitch, false);
            copyFrame(SDL_ScaleModeNearest, src, dst);
        } else if (best || alone) {
            presentEnlarged(p, src, dst, best, alone);
        } else {
            copyFrame(SDL_ScaleModeLinear, src, dst);
        }
    }

    // X68000 の画面を texture_ に写す。edge なら、右と下の隣の 1 画素に端の画素を写しておく。texture_ は画面より大きく、
    // バイリニアは端の画素を描くときに隣の画素も読むので、写しておかないと前の画面モードの絵が端に混ざる
    void uploadFrame(const uint32_t* pixels, int width, int height, int pitch, bool edge) {
        const SDL_Rect r = {0, 0, width, height};
        SDL_UpdateTexture(texture_, &r, pixels, pitch * 4);
        if (!edge) return;
        const bool right = width < texW_, below = height < x68k::Renderer::MAX_HEIGHT;
        if (right) {
            edge_.resize((size_t)height);
            for (int y = 0; y < height; y++) edge_[(size_t)y] = pixels[(size_t)y * pitch + width - 1];
            const SDL_Rect c = {width, 0, 1, height};
            SDL_UpdateTexture(texture_, &c, edge_.data(), 4);
        }
        if (below) {
            const uint32_t* last = pixels + (size_t)(height - 1) * pitch;
            edge_.assign(last, last + width);
            edge_.push_back(last[width - 1]);
            const SDL_Rect c = {0, height, width + (right ? 1 : 0), 1};
            SDL_UpdateTexture(texture_, &c, edge_.data(), (width + 1) * 4);
        }
    }
    void copyFrame(SDL_ScaleMode mode, const SDL_Rect& src, const SDL_Rect& dst) {
        SDL_SetTextureScaleMode(texture_, mode);
        SDL_RenderCopy(renderer_, texture_, &src, &dst);
    }

    // scale_up=sharp: 最近傍で整数倍に広げた中間のテクスチャを作り、それをバイリニアで dst の大きさにする (シャープバイリニア)。
    // 素のバイリニアは画素の境目を広く混ぜてぼけ、最近傍は倍率が整数でないと行や列の太さがばらつく。dst 以上になる最小の
    // 整数倍に広げれば、あとの縮小率は 2 倍未満なので、バイリニアが読む 2 画素で足り、画素の真ん中はそのままで、境目だけが混ざる。
    // 倍率が縦も横も整数なら、最近傍と同じ絵になるので、最近傍で写す。中間のテクスチャがレンダラーの上限を超えるときは倍率を
    // 下げ、作れないときは素のバイリニアで写す。
    // sharp が false なら広げない (素のバイリニア。中間のテクスチャには src の範囲だけが入るので、外の画素を混ぜない)。
    // alone なら、作れないときに、外の画素を混ぜない最近傍で写す
    void presentEnlarged(Part& p, const SDL_Rect& src, const SDL_Rect& dst, bool sharp, bool alone) {
        if (sharp && dst.w % src.w == 0 && dst.h % src.h == 0) {
            copyFrame(SDL_ScaleModeNearest, src, dst);
            return;
        }
        int kx = sharp ? (dst.w + src.w - 1) / src.w : 1, ky = sharp ? (dst.h + src.h - 1) / src.h : 1;
        while (kx > 1 && src.w * kx > maxTexW_) kx--;
        while (ky > 1 && src.h * ky > maxTexH_) ky--;
        const int tw = src.w * kx, th = src.h * ky;
        if (!p.enlarge || p.enlargeW != tw || p.enlargeH != th) {
            if (p.enlarge) SDL_DestroyTexture(p.enlarge);
            p.enlarge = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, tw, th);
            p.enlargeW = tw;
            p.enlargeH = th;
            if (p.enlarge) SDL_SetTextureScaleMode(p.enlarge, SDL_ScaleModeLinear);
        }
        if (!p.enlarge || SDL_SetRenderTarget(renderer_, p.enlarge) != 0) {
            copyFrame(alone ? SDL_ScaleModeNearest : SDL_ScaleModeLinear, src, dst);
            return;
        }
        SDL_SetTextureScaleMode(texture_, SDL_ScaleModeNearest);
        SDL_RenderCopy(renderer_, texture_, &src, nullptr);
        if (SDL_SetRenderTarget(renderer_, nullptr) != 0) {
            targetLost_ = true; // このフレームはもう描かない (present())
            return;
        }
        SDL_RenderCopy(renderer_, p.enlarge, nullptr, &dst);
    }

    // 縮小して出すとき (dst が src より小さい。aspect で 768x512 を 682 の幅に出すなど) だけ、CPU で面積平均して
    // dst の大きさの絵を作り、そのまま (1 画素が 1 画素で) 描く。最近傍で縮めると画素が欠け、線形は近い 2 画素しか
    // 混ぜないので、縮める範囲が広いと読み飛ばした行や列が細く見える。面積平均なら、元の画素を重なる分だけ漏れなく混ぜる。
    // 横と縦に分けて計算する (横を済ませた 16 ビットの値を tmp に持つ)。作れないときは false を返す
    // (texture_ には写していないので、呼び出し側が写してから描く)
    bool presentShrunk(Part& p, const uint32_t* pixels, int pitch, const SDL_Rect& src, const SDL_Rect& dst) {
        if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return false;
        if (!p.shrink || p.shrinkW != dst.w || p.shrinkH != dst.h) {
            if (p.shrink) SDL_DestroyTexture(p.shrink);
            p.shrink = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, dst.w, dst.h);
            p.shrinkW = p.shrinkH = 0;
            if (!p.shrink) return false;
            SDL_SetTextureScaleMode(p.shrink, SDL_ScaleModeNearest); // 1 画素が 1 画素に出る
            p.shrinkW = dst.w;
            p.shrinkH = dst.h;
        }
        if (p.x.srcN != src.w || p.x.dstN != dst.w) buildAxis(p.x, src.w, dst.w);
        if (p.y.srcN != src.h || p.y.dstN != dst.h) buildAxis(p.y, src.h, dst.h);
        void* tex = nullptr;
        int texPitch = 0;
        if (SDL_LockTexture(p.shrink, nullptr, &tex, &texPitch) != 0) return false;
        const uint32_t* base = pixels + (size_t)src.y * pitch + src.x;
        // 縦が等倍なら (既定のウィンドウの 768x512 など)、横だけを混ぜて、そのまま書く
        const bool rowsOnly = src.h == dst.h;
        const size_t vals = (size_t)dst.w * 3;
        if (!rowsOnly) {
            shrinkTmp_.resize(vals * src.h);
            shrinkSum_.resize(vals);
        }
        for (int y = 0; y < src.h; y++) {
            const uint32_t* row = base + (size_t)y * pitch;
            const uint32_t* w = p.x.w.data();
            uint32_t* line = rowsOnly ? (uint32_t*)((uint8_t*)tex + (size_t)y * texPitch) : nullptr;
            uint16_t* out = rowsOnly ? nullptr : &shrinkTmp_[(size_t)y * vals];
            for (int x = 0; x < dst.w; x++) {
                const uint32_t* c = row + p.x.start[(size_t)x];
                const int n = p.x.cnt[(size_t)x];
                // 3 色を 1 つの 64 ビットの数に 21 ビットずつ並べて、まとめて混ぜる (1 色は 255 * kWeightOne で 20 ビット)
                uint64_t sum = spreadRgb(c[0]) * w[0];
                for (int i = 1; i < n; i++) sum += spreadRgb(c[i]) * w[i];
                w += n;
                if (rowsOnly) {
                    sum += kHalf << 42 | kHalf << 21 | kHalf;
                    line[x] = 0xff000000u | (uint32_t)(sum >> 54 & 0xff) << 16 | (uint32_t)(sum >> 33 & 0xff) << 8 |
                              (uint32_t)(sum >> 12 & 0xff);
                } else { // 色ごとに 0..255 * kWeightOne / 16 = 0..65280
                    out[x * 3] = (uint16_t)(sum >> 46);
                    out[x * 3 + 1] = (uint16_t)(sum >> 25);
                    out[x * 3 + 2] = (uint16_t)(sum >> 4 & 0xffff);
                }
            }
        }
        // 縦: dst.h 行にする (65280 * kWeightOne >> 20 = 255)。行ごとに足すので、コンパイラが SIMD にできる
        for (int y = 0; !rowsOnly && y < dst.h; y++) {
            const uint32_t* w = &p.y.w[(size_t)p.y.off[(size_t)y]];
            const uint16_t* in = &shrinkTmp_[(size_t)p.y.start[(size_t)y] * vals];
            uint32_t* sum = shrinkSum_.data();
            for (size_t i = 0; i < vals; i++) sum[i] = in[i] * w[0] + (1u << 19);
            for (int k = 1; k < p.y.cnt[(size_t)y]; k++) {
                const uint16_t* q = in + (size_t)k * vals;
                const uint32_t wk = w[k];
                for (size_t i = 0; i < vals; i++) sum[i] += q[i] * wk;
            }
            uint32_t* line = (uint32_t*)((uint8_t*)tex + (size_t)y * texPitch);
            for (int x = 0; x < dst.w; x++)
                line[x] = 0xff000000u | sum[x * 3] >> 20 << 16 | sum[x * 3 + 1] >> 20 << 8 | sum[x * 3 + 2] >> 20;
        }
        SDL_UnlockTexture(p.shrink);
        SDL_RenderCopy(renderer_, p.shrink, nullptr, &dst);
        return true;
    }

    // テクスチャ tex の src を dst に描く。r.mirror があれば (並べた絵を出しているとき)、右半分の同じ位置にも描く
    void copyOverlay(SDL_Texture* tex, const SDL_Rect* src, const platform::OsdRect& r) {
        for (int c = 0; c < (r.mirror != 0 ? 2 : 1); c++) {
            const SDL_Rect dst = {r.x + c * r.mirror, r.y, r.w, r.h};
            SDL_RenderCopy(renderer_, tex, src, &dst);
        }
    }

    // video_filter=arcade_crt (platform/crt_arcade.h) の表を用意する。作れなければ (縮めて出すとき、メモリが足りないときなど) false (効果なしで描く)
    bool buildArcadeCrt(int sw, int sh, int cw, int ch) {
        if (cw > arcadeCrtMap_.maxW || ch > arcadeCrtMap_.maxH || sw > arcadeCrtMap_.maxSrcW) {
            const uint32_t serial = arcadeCrtMap_.serial;
            arcadeCrtMap_ = platform::ArcadeCrtMap();
            arcadeCrtMap_.serial = serial; // 番号は戻さない (同じ番号は同じ表のこと)
            arcadeCrtMem_.reset(new (std::nothrow) uint64_t[platform::arcadeCrtBytes(cw, ch, sw) / 8 + 1]);
            arcadeCrtLine_.reset(new (std::nothrow) uint32_t[(size_t)cw + 8]);
            if (!arcadeCrtMem_ || !arcadeCrtLine_) return false;
            platform::arcadeCrtInit(arcadeCrtMap_, arcadeCrtMem_.get(), cw, ch, sw);
        }
        if (!arcadeCrtShownMem_) {
            arcadeCrtShownMem_.reset(new (std::nothrow) uint64_t[platform::arcadeCrtShownBytes(platform::kCrtMaxSrc) / 8 + 1]);
            if (!arcadeCrtShownMem_) return false;
            platform::arcadeCrtShownInit(arcadeCrtShown_, arcadeCrtShownMem_.get(), platform::kCrtMaxSrc);
        }
        const platform::ArcadeCrtParams look = platform::arcadeCrtParams(arcadeGlow_);
        if (!arcadeCrtMap_.tried(sw, sh, cw, ch) || arcadeCrtMap_.glow != look.glow) platform::arcadeCrtBuild(arcadeCrtMap_, sw, sh, cw, ch, look);
        return arcadeCrtMap_.valid;
    }

    // 効果 (video_filter=) を掛けた絵を、表 (frame_.cw x frame_.ch) の大きさで CPU で作り、SDL に絵の大きさまで拡大させて
    // 描く (ベアメタル版と同じ platform/crt_effect.h)。掛けなかったら (効果がない、表を作れない) false を返す。
    // X68000 の画面 (pixels) は変えない (--screenshot とステートには入らない)。右上の数字と左上のメッセージはこのあとに
    // 描くので、ゆがまない
    bool presentCrt(const uint32_t* pixels, int pitch) {
        const int crt = stereo_ ? crt_ & ~platform::CRT_CURVE : crt_; // 並べた絵にはゆがみを掛けない
        const bool arcade = arcadeCrt_ && !stereo_; // 並べた絵には掛けない (左右の目の絵に、もう一方の光が広がるため)
        if (!arcade && (crt <= platform::CRT_OFF || crt >= platform::CRT_PRESET_COUNT)) return false;
        const platform::FrameScale& fs = frame_.s;
        const int cw = frame_.cw, ch = frame_.ch;
        if (cw == 0) return false;
        if (arcade && !buildArcadeCrt(fs.srcW, fs.srcH, cw, ch)) return false;
        // 表の大きさで描くか (1 画素が 1 画素)、SDL に拡大させるか
        const bool scaled = cw != fs.dstW || ch != fs.dstH;
        if (!arcade && !crtMap_.tried(crt, fs.srcW, fs.srcH, cw, ch)) {
            if (cw > crtMap_.maxW || ch > crtMap_.maxH) {
                crtMem_.assign(platform::crtMapBytes(cw, ch) / 4 + 1, 0);
                platform::crtMapInit(crtMap_, crtMem_.data(), cw, ch);
                crtLine_[0].assign((size_t)cw + 4, 0);
                crtLine_[1].assign((size_t)cw + 4, 0);
            }
            platform::crtBuildMap(crtMap_, crt, fs.srcW, fs.srcH, cw, ch);
        }
        if (!arcade && !crtMap_.valid) return false;
        if (!crtTexture_ || crtTexW_ != cw || crtTexH_ != ch) {
            if (crtTexture_) SDL_DestroyTexture(crtTexture_);
            crtTexture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, cw, ch);
            if (!crtTexture_) return false;
            crtTexW_ = cw;
            crtTexH_ = ch;
        }
        // 1 画素が 1 画素に出るときは混ぜない (アパーチャーグリルの縦じまをそのまま出す)
        SDL_SetTextureScaleMode(crtTexture_, scaled ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
        void* tex = nullptr;
        int texPitch = 0;
        if (SDL_LockTexture(crtTexture_, nullptr, &tex, &texPitch) != 0) return false;
        const uint32_t* src = pixels + (size_t)fs.srcY * pitch + fs.srcX;
        if (arcade) {
            platform::FrameScale gs; // テクスチャの中の置き方 (左上から、表の大きさ)
            gs.kx = gs.ky = 0;
            gs.srcW = fs.srcW;
            gs.srcH = fs.srcH;
            gs.dstW = cw;
            gs.dstH = ch;
            platform::presentArcadeCrt(src, pitch, (uint8_t*)tex, (size_t)texPitch, gs, arcadeCrtMap_, arcadeCrtShown_, arcadeCrtLine_.get());
        }
        for (int y = 0; !arcade && y < ch; y++) {
            const uint32_t* line = platform::crtRenderRow(crtMap_, src, pitch, y, crtLine_[0].data(), crtLine_[1].data());
            memcpy((uint8_t*)tex + (size_t)y * texPitch, line, (size_t)cw * 4);
        }
        SDL_UnlockTexture(crtTexture_);
        const SDL_Rect dst = {fs.dstX, fs.dstY, fs.dstW, fs.dstH};
        SDL_RenderCopy(renderer_, crtTexture_, nullptr, &dst);
        return true;
    }

    // 画面の隅の数字を、ウィンドウの右上に描く (X68000 の画面の外の余白に入ればそこ、入らなければ重ねる)。
    // 大きさはウィンドウの画素で決める (論理的な大きさで描くと、256 ラインの画面では大きくなりすぎる)。
    // 文字は数字が変わったときだけ小さなテクスチャに描き直す。X68000 の画面 (screen) には描かない
    // (--screenshot とメニューの下の画面に入らないように)
    void drawOsd() {
        int ow = 0, oh = 0;
        if (SDL_GetRendererOutputSize(renderer_, &ow, &oh) != 0 || ow <= 0 || oh <= 0) return;
        // 真ん中に置いた X68000 の画面の位置 (video_scale= の枠。present())
        const platform::FrameScale& fs = frame_.s;
        const int scale = oh / 512 < 1 ? 1 : oh / 512 > 4 ? 4 : oh / 512;
        // 横 1 行の文字数は出す項目で決める (ホスト版は THR とファンを出さないので OSD_CHARS_BASE)。
        // テクスチャの幅は OSD_CHARS なので、それより長くしない (ホスト版は IP アドレスを入れないが、念のため)
        const int n = platform::osdChars(osd_);
        const int chars = n < platform::OSD_CHARS ? n : platform::OSD_CHARS;
        // 並べた絵はウィンドウいっぱいなので、osd=on (重ねない) でも重ねて出す
        const platform::OsdRect rect =
            platform::osdMirror(platform::placeOsd(placeW_, oh, fs.dstX, fs.dstY, picW_, fs.dstH, scale, chars), half_);
        if (rect.w <= 0 || (rect.overlay && !osdOverlay_ && half_ == 0) || platform::mixerCovers(rect, mixerRect_)) return;
        osdRect_ = rect;
        const int tw = platform::OSD_CHARS * 8, th = 16;
        if (!osdTexture_) {
            osdTexture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
            if (!osdTexture_) return;
            SDL_SetTextureScaleMode(osdTexture_, SDL_ScaleModeNearest);
            osdDrawn_ = platform::OsdValue();
        }
        if (osd_ != osdDrawn_) {
            char text[platform::OSD_CHARS + 1];
            platform::formatOsd(text, osd_);
            uint32_t pixels[16][platform::OSD_CHARS * 8];
            for (int y = 0; y < th; y++) platform::renderOsdRow(pixels[y], text, y, 1);
            SDL_UpdateTexture(osdTexture_, nullptr, pixels, tw * 4);
            osdDrawn_ = osd_;
        }
        // 文字は右寄せなので、テクスチャの右の chars 文字分を写す
        const SDL_Rect src = {tw - chars * 8, 0, chars * 8, th};
        copyOverlay(osdTexture_, &src, rect);
    }

    // 左上のメッセージを、ウィンドウの左上に描く (置き方はベアメタル版と同じ platform::placeMessage()。右上の数字と
    // 同じ行に並ぶときは、数字にかからないよう右を切る)。字は 1 倍でテクスチャに描き、倍率は SDL が拡大する
    void drawMessage() {
        int ow = 0, oh = 0;
        if (SDL_GetRendererOutputSize(renderer_, &ow, &oh) != 0 || ow <= 0 || oh <= 0) return;
        const platform::FrameScale& fs = frame_.s;
        const int scale = oh / 512 < 1 ? 1 : oh / 512;
        const int limitX = platform::messageLimitX(placeW_, oh, osdRect_, *msg_, scale);
        const platform::OsdRect r = platform::osdMirror(
            platform::placeMessage(placeW_, oh, fs.dstX, fs.dstY, picW_, fs.dstH, *msg_, scale, limitX), half_);
        if (r.w <= 0 || platform::mixerCovers(r, mixerRect_)) return;
        const int tw = platform::MSG_COLS * 8, th = platform::MSG_LINES * 16;
        if (!msgTexture_) {
            msgTexture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
            if (!msgTexture_) return;
            SDL_SetTextureScaleMode(msgTexture_, SDL_ScaleModeNearest);
            msgDrawn_ = !msgGen_;
        }
        if (msgGen_ != msgDrawn_) {
            static uint32_t pixels[platform::MSG_LINES * 16 * platform::MSG_COLS * 8];
            platform::OsdRect full;
            full.w = tw;
            full.h = th;
            platform::renderMessage(pixels, full, *msg_);
            SDL_UpdateTexture(msgTexture_, nullptr, pixels, tw * 4);
            msgDrawn_ = msgGen_;
        }
        const SDL_Rect src = {0, 0, r.w / r.scale, r.h / r.scale};
        copyOverlay(msgTexture_, &src, r);
    }

    // 左下のミキサー。1 倍の絵をテクスチャに描き (変わった行だけ)、倍率は SDL が拡大する
    void drawMixer() {
        const int tw = platform::MIXER_COLS * 8, th = platform::MIXER_ROWS * 16;
        if (!mixerTexture_) {
            mixerTexture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
            if (!mixerTexture_) return;
            SDL_SetTextureScaleMode(mixerTexture_, SDL_ScaleModeNearest);
            mixerImage_.assign((size_t)tw * th, 0);
        }
        platform::OsdRect one;
        one.w = tw;
        one.h = th;
        one.scale = 1;
        const unsigned rows = mixerState_.update(true, *mixer_, one).rows;
        for (int i = 0; i < platform::MIXER_ROWS; i++)
            if (rows >> i & 1) platform::renderMixerRow(mixerImage_.data(), one, *mixer_, i);
        if (rows) SDL_UpdateTexture(mixerTexture_, nullptr, mixerImage_.data(), tw * 4);
        copyOverlay(mixerTexture_, nullptr, mixerRect_);
    }

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    SDL_Texture* osdTexture_ = nullptr;
    SDL_Texture* msgTexture_ = nullptr;
    // 画面の出し方 (setVideo())
    int scale_ = platform::VIDEO_SCALE_ASPECT;
    int crt_ = 0;
    platform::CrtWindowFrame frame_; // 最後の present() の置き方
    SDL_Texture* crtTexture_ = nullptr;
    int crtTexW_ = 0, crtTexH_ = 0;
    Part parts_[2]; // [1] は、左右の目の絵を並べて出すときの右の絵
    bool targetLost_ = false; // 描く先を、中間のテクスチャからウィンドウに戻せなかった
    int scaleUp_ = platform::RESAMPLE_BEST, scaleDown_ = platform::RESAMPLE_BEST;
    int maxTexW_ = 2048, maxTexH_ = 2048;
    std::vector<uint32_t> edge_; // uploadFrame() が使う
    std::vector<uint16_t> shrinkTmp_;
    std::vector<uint32_t> shrinkSum_;
    platform::CrtMap crtMap_;
    bool arcadeCrt_ = false;
    int arcadeGlow_ = platform::ARCADE_GLOW_NORMAL; // arcade_crt_glow=
    platform::ArcadeCrtMap arcadeCrtMap_;
    platform::ArcadeCrtShown arcadeCrtShown_;
    std::unique_ptr<uint64_t[]> arcadeCrtMem_, arcadeCrtShownMem_;
    std::unique_ptr<uint32_t[]> arcadeCrtLine_;
    std::vector<uint32_t> crtMem_, crtLine_[2];
    platform::OsdRect osdRect_; // 最後に描いた右上の数字の場所 (描かなければ w = 0)
    const platform::MixerView* mixer_ = nullptr;
    platform::OsdRect mixerRect_; // 最後に描いたミキサーの場所 (描かなければ w = 0)
    platform::MixerState mixerState_;
    std::vector<uint32_t> mixerImage_;
    SDL_Texture* mixerTexture_ = nullptr;
    const platform::MessageGlyphs* msg_ = nullptr;
    uint32_t msgGen_ = 0, msgDrawn_ = 0;
    platform::OsdValue osd_, osdDrawn_;
    bool osdOverlay_ = true;
    int width_ = 0, height_ = 0;
    int texW_ = x68k::Renderer::MAX_WIDTH;
    bool stereo_ = false;
    // 最後の present() で隅の表示を置いた範囲: 表示の幅、X68000 の画面の幅、左右の両方に出すときの半分の幅 (出さなければ 0)
    int placeW_ = 0, picW_ = 0, half_ = 0;
};

class KeyLogger : public platform::InputSink {
public:
    uint8_t lastKey = 0;
    void onKey(uint8_t usage, bool down) override {
        if (down) lastKey = usage;
        printf("key %02X %s\n", usage, down ? "down" : "up");
    }
};

// SDL のイベントを処理する。キーは input に渡す。終了の要求があれば true
bool pollEvents(platform::InputSink& input) {
    bool quit = false;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) quit = true;
        // SDL の scancode は USB HID の usage ID と同じ値 (4 = A ... 0xE7 = 右 GUI)。
        // OS のキーリピート (e.key.repeat) は捨てる。リピートは X68000 のキーボードがする
        if ((e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && !e.key.repeat && e.key.keysym.scancode < 256)
            input.onKey((uint8_t)e.key.keysym.scancode, e.type == SDL_KEYDOWN);
    }
    return quit;
}

// ゲームパッドとメニューの操作の間隔を見る時計 (ミリ秒。0 にはならない)。--pad-press を使っている間は、実時間ではなく、1 回回るたびに
// 18 ms 進む (試験の結果が、機械の速さや混み具合で変わらないように)。環境変数 PIX68K_TEST_SLOW_DRAW=回:ミリ秒 は、その回の
// メニューを描くのにかかったことにする時間
struct ScriptClock {
    bool on = false;
    uint64_t ms = 0;
    long slowFrame = -1;
    uint64_t slowMs = 0;
    void start() {
        *this = ScriptClock();
        on = true;
        if (const char* e = getenv("PIX68K_TEST_SLOW_DRAW")) {
            char* end = nullptr;
            const long at = strtol(e, &end, 10);
            if (*end == ':') slowFrame = at, slowMs = strtoul(end + 1, nullptr, 10);
        }
    }
    void menuDrawn(long frame) {
        if (on && frame == slowFrame) ms += slowMs;
    }
};
static ScriptClock scriptClock;
static uint64_t inputClockMs() {
    return (scriptClock.on ? scriptClock.ms : SDL_GetPerformanceCounter() / (SDL_GetPerformanceFrequency() / 1000)) + 1;
}

// X68000 を動かすときの入力: キー、マウス (捕まえている間だけ)、ゲームコントローラ、ジョイスティックにするキー。
// 設定メニュー (menu) かミキサー (mixer) を開いている間は、キーはそちらに渡し、X68000 には何も送らない
class HostInput {
public:
    using Sink = platform::InputSink;
    HostInput(Sink& sink, bool joyKeys, platform::Menu* menu = nullptr, std::function<void()> onOpen = nullptr,
              platform::Mixer* mixer = nullptr)
        : sink_(sink), joyKeys_(joyKeys), menu_(menu), mixer_(mixer), onOpen_(onOpen) {
        const char* driver = SDL_GetCurrentVideoDriver();
        // 画面のないドライバ (CI の dummy) では、マウスを捕まえない
        canCapture_ = !(driver && !strcmp(driver, "dummy"));
    }
    ~HostInput() {
        // Restart で作り直したときに同じポートへ戻せるように、どのパッドがどのポートかを覚えておく
        for (int i = 0; i < 2; i++) {
            lastPadId_[i] = pads_[i] ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) : -1;
            if (pads_[i]) SDL_GameControllerClose(pads_[i]);
        }
    }
    HostInput(const HostInput&) = delete;
    HostInput& operator=(const HostInput&) = delete;
    bool captured() const { return captured_; }
    // つないであるパッドを開く。SDL は追加イベントを最初の 1 回しか出さないので、Restart で作り直したときに要る
    // 前の HostInput でポートについていたパッドは、同じポートに戻す (1 台目を抜いたあとの Restart で、2 台目がポート 1 に
    // 移らないように)。残りは空いたポートの先頭から
    void openConnectedPads() {
        const int n = SDL_NumJoysticks();
        for (int slot = 0; slot < 2; slot++)
            for (int i = 0; i < n && lastPadId_[slot] >= 0; i++)
                if (SDL_JoystickGetDeviceInstanceID(i) == lastPadId_[slot]) openPad(i, slot);
        for (int i = 0; i < n; i++) openPad(i);
    }

    // イベントを処理する。終了の要求があれば true
    bool poll() {
        bool quit = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit = true; break;
            case SDL_KEYDOWN:
            case SDL_KEYUP:
                if (e.key.keysym.scancode < 256)
                    key((uint8_t)e.key.keysym.scancode, e.type == SDL_KEYDOWN, e.key.repeat != 0);
                break;
            case SDL_MOUSEMOTION:
                if (captured_ && !mixerOpen() && (e.motion.xrel || e.motion.yrel))
                    sink_.onMouse(e.motion.xrel, e.motion.yrel, mouseButtons_.set(MouseButtons::USB, mouseMask_.report(buttons_, false)));
                break;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP: mouseButton(e.button); break;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    setCapture(false);
                    releaseMouse(); // フォーカスのない間は、タッチパッドを離したことが届かない
                    // SDL は、フォーカスを失うときに、押しているキーの SDL_KEYUP をこのイベントの前に出すので、ふつうは残っていない。
                    // 残っていれば、ここで離す (cursorNumpad_ が覚えている押したキーも、これで空になる)
                    releaseSentKeys();
                    if (keyJoy_) {
                        keyJoy_ = 0;
                        updateJoysticks();
                    }
                }
                break;
            case SDL_CONTROLLERDEVICEADDED: openPad(e.cdevice.which); break;
            // SDL の表にないジョイスティックは SDL_CONTROLLERDEVICEADDED が来ないので、USB の CYBER STICK はこちらで開く
            // (openPad() が割り当てを足す。ゲームコントローラは上と両方来るが、開いているものは開き直さない)
            case SDL_JOYDEVICEADDED: openPad(e.jdevice.which); break;
            case SDL_CONTROLLERDEVICEREMOVED: closePad(e.cdevice.which); break;
            case SDL_CONTROLLERBUTTONDOWN:
                // 押したボタンは、次のフレームが終わるまで覚えておく (padTap_)。押して離すのが同じ poll() に収まっても、
                // 1 フレームは押したことになる (ボタンはいまの状態を読むので、覚えておかないと見えない)
                // USB の CYBER STICK は覚えない (まれに送る中身の違うレポートで、START + SELECT を押したことにしないため)
                for (int i = 0; i < 2; i++)
                    if (pads_[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) == e.cbutton.which &&
                        e.cbutton.button < 32 && !cyberUsb_[i])
                        padTap_[i] |= 1u << e.cbutton.button, padOrder_[i].down(1u << e.cbutton.button);
                touchButton(e.cbutton);
                updateJoysticks();
                break;
            case SDL_JOYBUTTONDOWN:
                // USB の CYBER STICK の A〜E2 (ボタン 1〜6) を押したことを、次のフレームが終わるまで覚えておく (padTap_ と同じ。
                // START / SELECT は覚えない: まれに来る中身の違うレポートで、リセットにしないため)
                // 製品ページにないボタン (9〜13) は、中身の違うレポート (platform::cyberUsbReportValid()) から来たもの。
                // 覚えた押下は、この poll() のイベントを処理し終えてから使う (commitCyberUsbTaps())。それまでに
                // 9〜13 のイベントが来たら、この poll() で覚えた分を捨てる
                for (int i = 0; i < 2; i++) {
                    if (!cyberUsb_[i] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) != e.jbutton.which)
                        continue;
                    if (e.jbutton.button >= 8) {
                        cyberUsbOdd_[i] = true;
                    } else if (e.jbutton.button < 6) {
                        // 押したときの行き先 (X68000 かメニュー / ミキサーか) を覚える。確定するときに変わっていたら捨てる
                        // (ゲーム中に押した A が、同じ poll() で開いたメニューの決定にならないように)
                        if (!cyberUsbPending_[i]) cyberUsbPendingMenu_[i] = inputToMenu();
                        else if (cyberUsbPendingMenu_[i] != inputToMenu()) cyberUsbOdd_[i] = true;
                        cyberUsbPending_[i] |= 1u << e.jbutton.button;
                    }
                }
                break;
            case SDL_CONTROLLERAXISMOTION:
                // LT / RT (サイバースティックのトリガ A / B) を引いたことも、同じように覚えておく (軸はいまの値を読むので、
                // 引いて戻すのが同じ poll() に収まると見えない)
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                    const platform::CyberPadAxis ax = {e.caxis.value, 0, 32767};
                    if (platform::cyberTrigger(ax) > 0x20)
                        for (int i = 0; i < 2; i++)
                            if (pads_[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) == e.caxis.which)
                                padTap_[i] |= e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? TAP_LT : TAP_RT;
                }
                updateJoysticks();
                break;
            case SDL_CONTROLLERBUTTONUP:
                for (int i = 0; i < 2; i++)
                    if (pads_[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) == e.cbutton.which &&
                        e.cbutton.button < 32)
                        padOrder_[i].up(1u << e.cbutton.button);
                touchButton(e.cbutton);
                updateJoysticks();
                break;
#if SDL_VERSION_ATLEAST(2, 0, 14)
            case SDL_CONTROLLERTOUCHPADDOWN:
            case SDL_CONTROLLERTOUCHPADUP:
            case SDL_CONTROLLERTOUCHPADMOTION:
                // タッチパッドのスロットル (DualShock 4 など): 1 本目の指を前後に動かした分だけ動かす (離しても残る)。
                // まとめて届いたイベントも、1 つずつ順に渡す (いまの指の位置を読み直すと、途中の動きや離したことを落とす)
                // 設定メニューやミキサーを開いている間は動かさない (触れていても、離したものとして扱う)
                // サイバースティックでないポートでは、X68000 のマウスを動かす (2 本目の指も見る。#757)
                if (e.ctouchpad.touchpad == 0 && e.ctouchpad.finger >= 0 && e.ctouchpad.finger < 2)
                    for (int i = 0; i < 2; i++) {
                        if (!pads_[i] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) != e.ctouchpad.which) continue;
                        // SDL は、幅も高さも 0 から 1 で渡す。縦の刻みを横に合わせる
                        const int height = SDL_GameControllerGetType(pads_[i]) == SDL_CONTROLLER_TYPE_PS4 ? 942 : 1080;
                        touchEvents_[i].finger(e.ctouchpad.finger, e.type != SDL_CONTROLLERTOUCHPADUP,
                                               e.type == SDL_CONTROLLERTOUCHPADDOWN,
                                               (int)(e.ctouchpad.x * (platform::TouchMouse::WIDTH - 1)),
                                               (int)(e.ctouchpad.y * (height - 1)),
                                               [&](const platform::TouchMouse::Finger* f, bool click) { updateTouchMouse(i, f, click); });
                    }
                if (e.ctouchpad.touchpad == 0 && e.ctouchpad.finger == 0) {
                    for (int i = 0; i < 2; i++) {
                        if (!pads_[i] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) != e.ctouchpad.which) continue;
                        if (e.type == SDL_CONTROLLERTOUCHPADUP || inputToMenu()) touchThrottle_[i].release();
                        else touchThrottle_[i].touch((int)(e.ctouchpad.y * 1000.0f), 1001);
                    }
                }
                updateJoysticks();
                break;
#endif
            default: break;
            }
        }
        commitCyberUsbTaps();
        tickTouchMouse();
        repeatPadMenuKey();
        return quit;
    }

    // キーを押した / 離した (SDL の scancode は USB HID の usage ID と同じ値。--press からも呼ぶ)
    void key(uint8_t sc, bool down, bool repeat = false) {
        if (sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT) {
            const uint8_t bit = sc == SDL_SCANCODE_LSHIFT ? 1 : 2;
            shift_ = (uint8_t)(down ? shift_ | bit : shift_ & ~bit);
        }
        if (sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT) {
            const uint8_t bit = sc == SDL_SCANCODE_LALT ? 1 : 2;
            alt_ = (uint8_t)(down ? alt_ | bit : alt_ & ~bit);
        }
        // Alt + Enter: フルスクリーンの切り替え (メニューを開いていても使う)。この Enter は、離すまで (Alt を先に離しても)
        // X68000 にもメニューにも渡さない。Alt より先に押した Enter は X68000 に渡してあるので、離したことも渡す
        if (sc == SDL_SCANCODE_RETURN && onFullscreen_) {
            if (down && !repeat && alt_) {
                altEnter_ = true;
                onFullscreen_();
                return;
            }
            if (down && !repeat) altEnter_ = false; // 離したことが届いていなくても、次に押した Enter は渡す
            if (altEnter_) {
                if (!down) altEnter_ = false;
                return;
            }
        }
        if (menuOpen()) {
            // メニューには押したときと、上下左右の OS のキーリピートを渡す (↑↓ を押し続けて動かせるように)。ほかのキーの
            // 繰り返しは渡さない (F12 や Enter を押し続けて、閉じる前の確かめをそのまま通り抜けないように。#536)
            if (down) guide_ = platform::MENU_GUIDE_KEYBOARD;
            if (down && (!repeat || platform::MenuKeyRepeat::repeats(sc))) menu_->key(sc);
            return;
        }
        if (mixerOpen()) {
            // 上下左右だけは、ミキサーで押したキーの OS のキーリピートも渡す (開いたキーの繰り返しで閉じないように)
            if (down) releaseMouseByKeys();
            if (!down || (repeat && (sc != mixerLastKey_ || !platform::MenuKeyRepeat::repeats(sc)))) return;
            mixerLastKey_ = sc;
            if (platform::isMenuKey(sc, true)) sc = platform::menu_key::ESC; // F12 でも閉じる
            mixerKey(sc);
            return;
        }
        // OS のキーリピートは捨てる。リピートは X68000 のキーボードがする
        if (repeat) return;
        if (down && mixer_ && shift_ && platform::isMenuKey(sc, true)) {
            openMixer();
            return;
        }
        if (down && menu_ && platform::isMenuKey(sc, true)) {
            guide_ = platform::MENU_GUIDE_KEYBOARD;
            openMenu();
            return;
        }
        // X68000 に押したと送っていないキーを離した (メニューを開いている間に押したキー、メニューのキー) なら捨てる
        if (!down && !sent(sc)) return;
        if (joyKeys_) {
            uint8_t bit = 0;
            switch (sc) {
            case SDL_SCANCODE_UP: bit = Sink::JOY_UP; break;
            case SDL_SCANCODE_DOWN: bit = Sink::JOY_DOWN; break;
            case SDL_SCANCODE_LEFT: bit = Sink::JOY_LEFT; break;
            case SDL_SCANCODE_RIGHT: bit = Sink::JOY_RIGHT; break;
            case SDL_SCANCODE_Z: bit = Sink::JOY_A; break;
            case SDL_SCANCODE_X: bit = Sink::JOY_B; break;
            default: break;
            }
            if (bit) {
                if (down) keyJoy_ |= bit;
                else keyJoy_ &= (uint8_t)~bit;
                setSent(sc, down);
                updateJoysticks();
                return;
            }
        }
        sendKey(sc, down);
        setSent(sc, down);
        if (down) releaseMouseByKeys();
    }

    // 最後にメニューを操作した機器 (操作の案内に使う)
    platform::MenuGuide guide() const {
        if (guide_ == platform::MENU_GUIDE_PAD_SONY && joyMenuOk_ && *joyMenuOk_) return platform::MENU_GUIDE_PAD_SONY_CROSS;
        return guide_;
    }
    // メニューかミキサーを閉じたあとに呼ぶ (ゲームコントローラの今の状態を X68000 に送り直す)
    void refresh() { updateJoysticks(); }
    // ステートを読んだあとに、ジョイスティックのいまのボタンを入れ直す
    void resendJoysticks() { platform::resendJoysticks(sink_, joy_); }
    // サイバースティックにしたポート (joy1= / joy2= が cyber)
    void setCyber(int port, bool on) { cyber_[port & 1] = on; }
    // 6 ボタンのコントローラーにしたポート (joy1= / joy2= が capcom か megadrive)
    void setSixButton(int port, bool on, const platform::SixMap& map) { six_[port & 1] = on, sixMap_[port & 1] = map; }
    void setCyberDebug(bool on) { cyberDebug_ = on; }
    // X68000 のフレームごとに呼ぶ。連射のボタンを押していれば、押す / 離すの切り替わりで X68000 に渡し直す
    void tickCyber(unsigned long frame) {
        // このあと (次のフレームの前の poll()) に届くイベントは、次のフレームで X68000 に見える。連射のボタンを押した
        // フレームを 1 つ前に数えると、最初の「押す」が 1 フレームで終わるので、戻る前に次のフレームの番号にしておく
        struct Next {
            unsigned long& f;
            unsigned long v;
            ~Next() { f = v; }
        } next{cyberFrame_, frame + 1};
        cyberFrame_ = frame;
        // 押して離すのがフレームの間に収まったボタン (padTap_) は、このフレームの間だけ押したことにし、次のフレームで離す
        const bool tapped = padTap_[0] != 0 || padTap_[1] != 0 || cyberUsbTap_[0] != 0 || cyberUsbTap_[1] != 0;
        struct Taps {
            HostInput& in;
            bool tapped;
            ~Taps() {
                in.padTap_[0] = in.padTap_[1] = 0;
                in.cyberUsbTap_[0] = in.cyberUsbTap_[1] = 0;
                in.padTapRelease_ = tapped;
            }
        } taps{*this, tapped};
        // (前のフレームで押したことにしたボタンは、ここで離したことを渡す)
        // USB の CYBER STICK をつないでいる間は、毎フレーム読む (ハットだけの変化などで、イベントが来ないことがあるため)
        if (!cyber_[0] && !cyber_[1] && !cyberUsb_[0] && !cyberUsb_[1] && !joyTurbo_[0] && !joyTurbo_[1] && !tapped &&
            !padTapRelease_)
            return;
        // フレームごとに軸を読む: 連射の押す / 離すを切り替える。スティックが止まっていれば中央を覚えるが、数えるのは
        // 実時間の 14 ミリ秒に 1 回まで (最高速モードではフレームが速く進むので、フレームの数では 1 秒にならない。
        // 60Hz のフレームの間隔が 15 ミリ秒と読める回も数えるよう、16 ではなく 14)
        const Uint32 now = SDL_GetTicks();
        cyberLearn_ = now - cyberLearnAt_ >= 14;
        if (cyberLearn_) cyberLearnAt_ = now;
        updateJoysticks();
        cyberLearn_ = false;
    }
    void setCyberFlags(unsigned flags) { cyberFlags_ = flags; } // platform::CyberFlag (cyber_swap= / cyber_invert_y=)
    // cursor_numpad= の値。設定メニューが書き換えたら次のキーから反映するよう、キーを送るたびに読む
    void setCursorNumpad(const bool* on) { cursorNumpadOn_ = on; }
    // joy_menu_ok=cross: ソニーのゲームパッドのメニューで、× を決定、○ を戻るにする
    // 設定メニューが書き換えたら、次の操作から反映するよう、使うたびに読む
    void setJoyMenuOk(const int* cross) { joyMenuOk_ = cross; }
    void setCyberUsbDeadzone(int percent) { cyberUsbDeadzone_ = percent; } // cyber_usb_deadzone=
    // ゲームコントローラの Start + Select (Back) を押したときに呼ぶもの (X68000 のリセット)
    void setPadReset(std::function<void()> onReset) { onPadReset_ = onReset; }
    void setPadSave(std::function<void()> onSave) { onPadSave_ = onSave; }
    void setPadHint(std::function<void()> onHint) { onPadHint_ = onHint; }
    // Alt + Enter を押したときに呼ぶもの (フルスクリーンの切り替え)。このキーは X68000 に送らない
    void setMousePackets(std::function<uint32_t()> f) { mousePackets_ = std::move(f); }
    void setFullscreenToggle(std::function<void()> onToggle) { onFullscreen_ = onToggle; }

private:
    bool menuOpen() const { return menu_ && menu_->isOpen(); }

    // Ctrl と Alt を同時に押したら、マウスを放す
    void releaseMouseByKeys() {
        const SDL_Keymod mod = captured_ ? SDL_GetModState() : KMOD_NONE;
        if ((mod & KMOD_CTRL) && (mod & KMOD_ALT)) setCapture(false);
    }

    bool mixerOpen() const { return mixer_ && mixer_->isOpen(); }
    bool inputToMenu() const { return menuOpen() || mixerOpen() || saving_; }

    // ミキサーに渡す。閉じたときに押したままのマウスのボタンは、一度離すまで X68000 に送らない
    // (キーは押したと送っていないので、離しても何も送らない。ゲームコントローラは platform::PadPairInput が同じことをする)
    void mixerKey(uint8_t u) {
        mixer_->key(u);
        if (!mixer_->isOpen()) mouseMask_.closed();
    }
    // メニューかミキサーを開いている間の、ゲームコントローラのキー
    void menuKey(uint8_t u) {
        if (menuOpen()) menu_->key(u);
        else if (mixerOpen()) mixerKey(u);
    }

    // ミキサーを開く: メニューと同じく、押しているものをすべて離したことにする。マウスは捕まえたまま
    void openMixer() {
        releaseKeys();
        releaseMouse();
        mixerLastKey_ = 0;
        mixer_->open();
        updateJoysticks();
    }

    // メニューを開く: 押しているキー、マウスのボタン、ジョイスティックをすべて離したことにして、マウスを放す
    void openMenu() {
        releaseKeys();
        setCapture(false);
        releaseMouse();
        if (onOpen_) onOpen_();
        updateJoysticks();
    }
    // どのマウスのボタンも離したことにする。タッチパッドを押し込んだままなら、一度離すまで押したことにしない
    void releaseMouse() {
        for (platform::TouchEvents& t : touchEvents_) t.cancel();
        for (platform::TouchMouse& t : touchMouse_) t.release();
        touchPacer_.clear();
        if (!mouseButtons_.all()) return;
        mouseButtons_.clear();
        sink_.onMouse(0, 0, 0);
    }
    // タッチパッドを X68000 のマウスにする (サイバースティックでないポート。#757)
    void updateTouchMouse(int i, const platform::TouchMouse::Finger* fingers, bool click) {
        const bool blocked = inputToMenu();
        const platform::TouchMouse::Move m = touchMouse_[i].update(fingers, click, blocked || cyber_[i]);
        if (blocked) return;
        touchPacer_.take(i, m, blocked);
        pumpTouchMouse();
    }
    // ためた動きとボタンのうち、いま送れる分を送る。前に送った分は、X68000 のマウスが次のパケットを作れば届いている
    void pumpTouchMouse() {
        touchPacer_.pump(mousePackets_ && mousePackets_() != touchPackets_, mouseReading_.reading(), [this](int dx, int dy, uint8_t buttons) {
            sink_.onMouse(dx, dy, mouseButtons_.set(MouseButtons::TOUCH, buttons));
            if (mousePackets_) touchPackets_ = mousePackets_();
        });
    }
    // 届いたイベントを処理し終えたら (1 フレームに 1 回)、待っていた押し込みと、ためた動きの続きを渡す
    void tickTouchMouse() {
        if (mousePackets_) mouseReading_.frame(mousePackets_());
        for (int i = 0; i < 2; i++)
            touchEvents_[i].tick([&](const platform::TouchMouse::Finger* f, bool click) { updateTouchMouse(i, f, click); });
        pumpTouchMouse();
    }
    void releaseKeys() {
        releaseSentKeys();
        keyJoy_ = 0;
        padLastKey_ = 0;
    }
    // X68000 に押したと送ったキーを、すべて離す
    void releaseSentKeys() {
        for (int u = 0; u < 256; u++)
            if (sent((uint8_t)u)) {
                setSent((uint8_t)u, false);
                if (!(joyKeys_ && joyKeyBit((uint8_t)u))) sendKey((uint8_t)u, false);
            }
    }
    // X68000 にキーを送る (cursor_numpad=on なら、カーソルキーをテンキーにする)
    void sendKey(uint8_t sc, bool down) {
        if (const uint8_t u = cursorNumpad_.event(sc, down, cursorNumpadOn_ && *cursorNumpadOn_)) sink_.onKey(u, down);
    }
    static bool joyKeyBit(uint8_t sc) {
        return sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT ||
               sc == SDL_SCANCODE_Z || sc == SDL_SCANCODE_X;
    }
    bool sent(uint8_t u) const { return (sent_[u >> 3] >> (u & 7)) & 1; }
    void setSent(uint8_t u, bool on) {
        if (on) sent_[u >> 3] |= (uint8_t)(1u << (u & 7));
        else sent_[u >> 3] &= (uint8_t)~(1u << (u & 7));
    }

    // タッチパッドの押し込み (押して離すのが同じ poll() に収まっても、1 回ずつ渡す)
    void touchButton(const SDL_ControllerButtonEvent& b) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
        if (b.button != SDL_CONTROLLER_BUTTON_TOUCHPAD) return;
        for (int i = 0; i < 2; i++) {
            if (!pads_[i] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) != b.which) continue;
            touchEvents_[i].button(b.type == SDL_CONTROLLERBUTTONDOWN, inputToMenu(),
                                   [&](const platform::TouchMouse::Finger* f, bool click) { updateTouchMouse(i, f, click); });
        }
#else
        (void)b;
#endif
    }
    void mouseButton(const SDL_MouseButtonEvent& b) {
        if (menuOpen()) return;
        bool down = b.type == SDL_MOUSEBUTTONDOWN;
        if (b.button == SDL_BUTTON_MIDDLE) {
            if (down) setCapture(!captured_);
            return;
        }
        if (!captured_) {
            // 捕まえていないときの左クリックは、捕まえるだけで X68000 には送らない
            if (down && !mixerOpen() && b.button == SDL_BUTTON_LEFT) setCapture(true);
            return;
        }
        uint8_t bit = b.button == SDL_BUTTON_LEFT ? Sink::MOUSE_LEFT : b.button == SDL_BUTTON_RIGHT ? Sink::MOUSE_RIGHT : 0;
        if (!bit) return;
        if (down) buttons_ |= bit;
        else buttons_ &= (uint8_t)~bit;
        const uint8_t v = mouseMask_.report(buttons_, mixerOpen());
        if (!mixerOpen()) sink_.onMouse(0, 0, mouseButtons_.set(MouseButtons::USB, v));
    }

    void setCapture(bool on) {
        if (on && !canCapture_) return;
        if (on == captured_) return;
        if (SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE) != 0) {
            fprintf(stderr, "cannot capture the mouse: %s\n", SDL_GetError());
            return;
        }
        captured_ = on;
        if (!on && buttons_) {
            buttons_ = 0;
            mouseMask_.reset();
            sink_.onMouse(0, 0, mouseButtons_.set(MouseButtons::USB, 0));
        }
    }

    // slot が 0 か 1 なら、そのポートが空いているときだけ、そこに開く
    void openPad(int index, int slot = -1) {
        // USB の CYBER STICK (#591) は SDL のゲームコントローラの表にないので、ボタンと軸の割り当てを足してから開く。
        // 値は生のボタン、ハット、軸から読む (cyberUsbState())。割り当ては、動かしたときに SDL がイベントを出すためのもの。
        // SDL の表の割り当ては置き換える。利用者が SDL_GAMECONTROLLERCONFIG で入れた割り当ては残ることがあるが、値は生の
        // ボタンと軸を毎フレーム読み直すので、動きは変わらない
        if (platform::isCyberUsb(SDL_JoystickGetDeviceVendor(index), SDL_JoystickGetDeviceProduct(index))) {
            char guid[33];
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(index), guid, sizeof guid);
            std::string mapping = guid;
            mapping += platform::kCyberUsbSdlMapping;
            if (SDL_GameControllerAddMapping(mapping.c_str()) < 0)
                fprintf(stderr, "CYBER STICK: cannot add the mapping: %s\n", SDL_GetError());
        }
        if (!SDL_IsGameController(index)) return;
        // 開いているパッドは開き直さない (openConnectedPads() で開いたあとに、同じパッドの追加イベントが来る)
        const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
        for (int i = 0; i < 2; i++)
            if (pads_[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) == id) return;
        for (int i = 0; i < 2; i++) {
            if (pads_[i] || (slot >= 0 && i != slot)) continue;
            pads_[i] = SDL_GameControllerOpen(index);
            cyberUsb_[i] = pads_[i] && platform::isCyberUsb(SDL_GameControllerGetVendor(pads_[i]),
                                                            SDL_GameControllerGetProduct(pads_[i]));
            cyberUsbLast_[i] = platform::CyberUsbReport();
            cyberUsbTap_[i] = cyberUsbPending_[i] = 0;
            uint32_t held = 0;
            for (int b = 0; pads_[i] && b < SDL_CONTROLLER_BUTTON_MAX && b < 32; b++)
                if (SDL_GameControllerGetButton(pads_[i], (SDL_GameControllerButton)b)) held |= 1u << b;
            padOrder_[i].reset(held);
            padInput_.reset(i);
            if (pads_[i]) printf("joystick %d: %s\n", i + 1, SDL_GameControllerName(pads_[i]));
            updateJoysticks();
            return;
        }
    }

    void closePad(SDL_JoystickID id) {
        for (int i = 0; i < 2; i++) {
            if (!pads_[i] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads_[i])) != id) continue;
            SDL_GameControllerClose(pads_[i]);
            pads_[i] = nullptr;
            cyberUsb_[i] = false;
            cyberUsbTap_[i] = cyberUsbPending_[i] = 0;
            touchThrottle_[i].reset();
            touchMouse_[i].reset();
            touchEvents_[i].reset();
            touchPacer_.disconnect(i);
            pumpTouchMouse();
            cyberCenter_[i].forget();
            padOrder_[i].reset();
            padInput_.reset(i);
            printf("joystick %d removed\n", i + 1);
        }
        updateJoysticks();
    }

    // Guide、Back、Start、L1、R1 を TGamePadButton の Home、Select、Start、L1、R1 のビットにする (platform::PadPairInput)
    // ボタンを押しているか。tap は、前のフレームのあとに押したボタン (padTap_。もう離していても、押したことにする)
    // 任天堂の並びのゲームコントローラ (Switch の Pro コントローラなど) か。SDL は刻印のとおり、上のボタンを X、左のボタンを
    // Y で返す。連射とサイバースティックの C / D はボタンの位置で決めるので、X と Y を入れ替えて読む
    // (ベアメタル版の platform::padButtonsByPosition() と同じ)
    static bool padNintendo(SDL_GameController* p) {
#if SDL_VERSION_ATLEAST(2, 0, 12)
        // SDL_GAMECONTROLLER_USE_BUTTON_LABELS=0 なら、SDL がもう位置で返している (入れ替えない)
        return SDL_GameControllerGetType(p) == SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO &&
               SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE);
#else
        (void)p;
        return false;
#endif
    }
    static SDL_GameControllerButton padTop(SDL_GameController* p) {
        return padNintendo(p) ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y;
    }
    static SDL_GameControllerButton padLeft(SDL_GameController* p) {
        return padNintendo(p) ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X;
    }

    static bool padPressed(SDL_GameController* p, uint32_t tap, SDL_GameControllerButton b) {
        return SDL_GameControllerGetButton(p, b) != 0 || ((unsigned)b < 32 && (tap >> (unsigned)b & 1));
    }

    static unsigned padButtons(SDL_GameController* p, uint32_t tap) {
        if (!p) return 0;
        unsigned v = 0;
        if (padPressed(p, tap, SDL_CONTROLLER_BUTTON_GUIDE)) v |= platform::PadMenuInput::HOME_BITS;
        // Back と Start は、いま押しているかだけを見る (リセット、保存、Back + 上に使う。短い押下を覚えた分を入れると、Back を
        // 離してから Start を押しても、同じ poll() に収まれば同時に押したことになってしまう)。1 回の poll() で両方が立てば、
        // 順番が分からないので何もしない (SDL のイベントの順は、1 つのレポートの中ではボタンの番号の順で、押した順ではない)
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_BACK)) v |= platform::PadMenuInput::SELECT_BITS;
        if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_START)) v |= platform::PadResetCombo::START_BITS;
        if (padPressed(p, tap, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) v |= platform::PadMenuInput::PAGE_UP_BITS;
        if (padPressed(p, tap, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) v |= platform::PadMenuInput::PAGE_DOWN_BITS;
        return v;
    }

    static bool padSony(SDL_GameController* p) {
        bool sony = false;
#if SDL_VERSION_ATLEAST(2, 0, 12)
        const SDL_GameControllerType type = SDL_GameControllerGetType(p);
        sony = type == SDL_CONTROLLER_TYPE_PS3 || type == SDL_CONTROLLER_TYPE_PS4;
#endif
#if SDL_VERSION_ATLEAST(2, 0, 14)
        sony = sony || SDL_GameControllerGetType(p) == SDL_CONTROLLER_TYPE_PS5;
#endif
        (void)p;
        return sony;
    }

    // 6 ボタンのコントローラーにしたポートに送るボタン (platform::sixButtonBits() の入力)。bits は padBits() の値 (方向だけ使う)。
    // Start と Back も、短い押下を 1 フレームは送る (組み合わせの判定との違いは platform::sixStartSelect() がそろえる)
    // tapOnly なら、いま押しているかは見ず、tap のボタンだけにする
    static platform::GamePadInput padSix(SDL_GameController* p, uint32_t tap, uint8_t bits, bool tapOnly = false) {
        using namespace platform::pad_bit;
        platform::GamePadInput in;
        in.known = true;
        in.eastA = padNintendo(p);
        const struct {
            SDL_GameControllerButton sdl;
            uint32_t bit;
        } kMap[] = {{SDL_CONTROLLER_BUTTON_A, A}, {SDL_CONTROLLER_BUTTON_B, B}, {padTop(p), Y}, {padLeft(p), X},
                    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, LB}, {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, RB},
                    {SDL_CONTROLLER_BUTTON_START, START}, {SDL_CONTROLLER_BUTTON_BACK, SELECT}};
        for (const auto& m : kMap)
            if (tapOnly ? (tap >> (unsigned)m.sdl & 1) != 0 : padPressed(p, tap, m.sdl)) in.buttons |= m.bit;
        if (bits & Sink::JOY_UP) in.buttons |= UP;
        if (bits & Sink::JOY_DOWN) in.buttons |= DOWN;
        if (bits & Sink::JOY_LEFT) in.buttons |= LEFT;
        if (bits & Sink::JOY_RIGHT) in.buttons |= RIGHT;
        return in;
    }

    static uint8_t padBits(SDL_GameController* p, uint32_t tap, uint8_t* turbo = nullptr) {
        if (turbo) *turbo = 0;
        if (!p) return 0;
        const int dead = 12000; // 左スティックの遊び (最大 32767)
        auto btn = [p, tap](SDL_GameControllerButton b) { return padPressed(p, tap, b); };
        int ax = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX);
        int ay = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
        uint8_t v = 0;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_UP) || ay < -dead) v |= Sink::JOY_UP;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ay > dead) v |= Sink::JOY_DOWN;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || ax < -dead) v |= Sink::JOY_LEFT;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || ax > dead) v |= Sink::JOY_RIGHT;
        // ソニーのゲームパッド (DualShock など) は、○ をトリガ A (メニューでは決定)、× をトリガ B (戻る) にする
        // (ベアメタル版の platform::GamePadInput::sony と同じ)。SDL の A は下のボタン (×)、B は右のボタン (○)
        const bool sony = padSony(p);
        const SDL_GameControllerButton a = sony ? SDL_CONTROLLER_BUTTON_B : SDL_CONTROLLER_BUTTON_A;
        const SDL_GameControllerButton b = sony ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B;
        // SDL の Y (上のボタン、△) はトリガ A の連射、X (左のボタン、□) はトリガ B の連射 (ベアメタル版と同じ。
        // platform::joystickTurboBits())。turbo には、連射のボタンだけで押しているトリガを返す
        const SDL_GameControllerButton top = padTop(p), left = padLeft(p);
        if (btn(a) || btn(top)) v |= Sink::JOY_A;
        if (btn(b) || btn(left)) v |= Sink::JOY_B;
        if (turbo) {
            *turbo = 0;
            if (btn(top) && !btn(a)) *turbo |= Sink::JOY_A;
            if (btn(left) && !btn(b)) *turbo |= Sink::JOY_B;
        }
        return v;
    }

    // サイバースティックにしたポート (joy1= / joy2= が cyber) に渡す、今の軸とボタン。ボタンは Circle の TGamePadButton の
    // ビットに並べ、ベアメタル版と同じ platform::cyberStickFromPad() で割り当てる (割り当てはそこの説明)
    Sink::AnalogStick padAnalog(int slot, bool learn) {
        SDL_GameController* p = pads_[slot];
        cyberTurbo_[slot] = 0;
        cyberBusy_[slot] = false;
        if (!p) return Sink::AnalogStick();
        if (cyberUsb_[slot]) {
            // USB の CYBER STICK (#591): 軸とボタンをそのまま渡す (中央の補正、タッチパッド、連射は使わない。本体にある)
            const platform::CyberUsbReport r = cyberUsbState(slot);
            const Sink::AnalogStick st = platform::cyberUsbAnalog(r, cyberUsbDeadzone_);
            if (cyberDebug_) {
                const Uint32 now = SDL_GetTicks();
                if (now - cyberDebugAt_[slot] >= 250) {
                    cyberDebugAt_[slot] = now;
                    snprintf(cyberDebugLine_[slot], sizeof cyberDebugLine_[slot],
                             "cyber%d raw buttons=%04x axes=%d,%d,%d,%d", slot + 1, r.buttons, r.axis[0], r.axis[1],
                             r.axis[2], r.axis[3]);
                    cyberDebugDue_[slot] = true;
                }
            }
            return st;
        }
        const uint32_t tap = padTap_[slot];
        auto btn = [p, tap](SDL_GameControllerButton b) { return padPressed(p, tap, b); };
        unsigned b = 0;
        if (btn(SDL_CONTROLLER_BUTTON_A)) b |= 1u << 9;
        if (btn(SDL_CONTROLLER_BUTTON_B)) b |= 1u << 8;
        if (btn(padLeft(p))) b |= 1u << 10;
        if (btn(padTop(p))) b |= 1u << 7;
        if (btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) b |= 1u << 5;
        if (btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= 1u << 6;
        if (btn(SDL_CONTROLLER_BUTTON_LEFTSTICK)) b |= 1u << 12;
        if (btn(SDL_CONTROLLER_BUTTON_RIGHTSTICK)) b |= 1u << 13;
        if (btn(SDL_CONTROLLER_BUTTON_START)) b |= 1u << 14;
        if (btn(SDL_CONTROLLER_BUTTON_BACK)) b |= 1u << 11;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= 1u << 15;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= 1u << 16;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= 1u << 17;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= 1u << 18;
        static const SDL_GameControllerAxis kAxes[4] = {SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY,
                                                        SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY};
        platform::CyberPadAxis axes[6];
        for (int i = 0; i < 4; i++) axes[i] = {SDL_GameControllerGetAxis(p, kAxes[i]), -32768, 32767};
        axes[4] = {SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERLEFT), 0, 32767}; // 離して 0
        axes[5] = {SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERRIGHT), 0, 32767};
        const int rawLt = axes[4].value, rawRt = axes[5].value; // --cyber-debug には、引いたことにする前の値を出す
        // 前のフレームのあとに引いたトリガは、もう戻していても、引いたことにする
        if (tap & TAP_LT) axes[4].value = 32767;
        if (tap & TAP_RT) axes[5].value = 32767;
        // 手を離して止まっているときの値を中央にする (フレームごとに見て、1 秒ほど動かなければ覚える。platform::CyberCenter)。
        // learn が false のとき (フレームの途中のイベント) は、覚えた中央を当てるだけ
        // スロットルに使うスティックは、覚えさせない (倒した位置を保つ使い方をする)
        if (learn) cyberCenter_[slot].apply(axes, 6, platform::cyberAimSticks(cyberFlags_));
        else cyberCenter_[slot].assign(axes, 6);
        const Sink::AnalogStick st =
            platform::cyberStickFromPad(b, 6, axes, touchThrottle_[slot].value(), cyberFlags_, &cyberTurbo_[slot], &cyberBusy_[slot]);
        if (cyberDebug_) {
            // --cyber-debug: SDL から読んだ軸 (左 X、左 Y、右 X、右 Y、LT、RT)、覚えた中央、渡す値を、1 秒に 4 回まで出す。
            // ここでは前半だけを作り、渡す値は updateJoysticks() で連射と抑えを当てたあとに足す (cyberDebugOut())
            const Uint32 now = SDL_GetTicks();
            if (now - cyberDebugAt_[slot] >= 250) {
                cyberDebugAt_[slot] = now;
                char* line = cyberDebugLine_[slot];
                const size_t size = sizeof cyberDebugLine_[slot];
                int len = snprintf(line, size, "cyber%d raw lx=%d ly=%d rx=%d ry=%d lt=%d rt=%d | center", slot + 1,
                                   axes[0].value, axes[1].value, axes[2].value, axes[3].value, rawLt, rawRt);
                for (int i = 0; i < 4 && len > 0 && (size_t)len < size; i++) {
                    if (!cyberCenter_[slot].learned() || cyberCenter_[slot].center(i) == platform::CyberPadAxis::NOMINAL)
                        len += snprintf(line + len, size - len, " -");
                    else len += snprintf(line + len, size - len, " %d", cyberCenter_[slot].center(i));
                }
                cyberDebugDue_[slot] = true;
            }
        }
        return st;
    }

    // メニューを開いている間は、ジョイスティックを離したことにする。
    // Guide (Home) か、Back (Select) を押しながら上で、設定メニューを開く / 閉じる。メニューの中では、十字キーと左スティックを
    // ↑↓←→、A / Y を Enter、B / X を Esc にする。Start を押しながら Back で X68000 をリセットし、Back を押しながら Start で
    // ステートを保存する (メニューを開いている間は扱わない)。
    // 判定はベアメタル版と同じ platform::PadResetCombo と PadMenuInput (2 台をまとめて platform::PadPairInput)
    void updateJoysticks() {
        const bool wasOpen = inputToMenu();
        platform::PadPairInput::Pad in[2];
        platform::GamePadInput press[2], before[2]; // いま届いた「押した」イベントのボタンと、その直前に押していたボタン
        for (int i = 0; i < 2; i++) {
            uint32_t down = 0, held = 0;
            if (padOrder_[i].take(down, held) && pads_[i]) {
                press[i] = padSix(pads_[i], down, 0, true);
                before[i] = padSix(pads_[i], held, 0, true);
            }
            in[i].present = pads_[i] != nullptr;
            in[i].buttons = padButtons(pads_[i], padTap_[i]);
            // Back を押している間は、方向もいま押しているかだけを見る (Back + 上でメニューを開く判定に、前に短く押した
            // 上が残らないように)
            const bool back = pads_[i] && SDL_GameControllerGetButton(pads_[i], SDL_CONTROLLER_BUTTON_BACK);
            uint8_t turbo = 0;
            in[i].bits = padBits(pads_[i], back ? 0 : padTap_[i], &turbo);
            joyTurbo_[i] = turbo;
            in[i].sixPort = six_[i];
            // ゲームに送る方向には、Back を押している間の短い押下も入れる (Back もゲームのボタンなので)
            if (six_[i] && pads_[i])
                in[i].six = platform::sixButtonBits(padSix(pads_[i], padTap_[i], padBits(pads_[i], padTap_[i])));
            if (joyMenuOk_ && *joyMenuOk_ && pads_[i] && !cyberUsb_[i] && padSony(pads_[i])) {
                // SDL の B は右のボタン (○)、A は下のボタン (×)
                in[i].crossOk = true;
                in[i].circle = padPressed(pads_[i], padTap_[i], SDL_CONTROLLER_BUTTON_B);
                in[i].cross = padPressed(pads_[i], padTap_[i], SDL_CONTROLLER_BUTTON_A);
            }
            // USB の CYBER STICK は、ベアメタル版と同じ割り当て (platform::cyberUsbPadInput()。スティックの遊びが広い)
            // (メニューを開く SELECT とリセットの START + SELECT も、同じ割り当てのボタンで決める)
            if (cyberUsb_[i]) {
                const platform::GamePadInput pin = platform::cyberUsbPadInput(cyberUsbState(i));
                in[i].bits = platform::joystickBits(pin);
                in[i].buttons = pin.buttons;
                in[i].six = platform::sixButtonBits(pin);
                joyTurbo_[i] = 0;
            }
        }
        const platform::PadPairInput::Result r = padInput_.update(in, wasOpen, inputClockMs());
        for (int i = 0; i < 2; i++) {
            if (r.combo[i] == platform::PadResetCombo::NONE) continue;
            // 組み合わせに使った Start と Back は、短い押下としても残さない。残すと、離したあともフレームが終わるまで押したことになり、
            // 押し直しがゲームに届かない (PadMenuInput::comboPressed())
            if (six_[i]) padTap_[i] &= ~(1u << SDL_CONTROLLER_BUTTON_START | 1u << SDL_CONTROLLER_BUTTON_BACK);
            char text[96];
            platform::MenuText t(text, sizeof text);
            padInput_.describe(i, r.combo[i], t);
            printf("gamepad %d: %s%s\n", i + 1, text, wasOpen ? " (menu open)" : "");
        }
        if (r.unclear && onPadHint_) onPadHint_();
        if (r.open || r.nEvents > 0) {
            // 操作の案内は、メニューを操作したパッドに合わせる
            const int from = r.from;
            guide_ = pads_[from] && !cyberUsb_[from] && padSony(pads_[from]) ? platform::MENU_GUIDE_PAD_SONY : platform::MENU_GUIDE_PAD;
        }
        // 1 台目でメニューを閉じたら、2 台目のキーは渡さない
        for (int e = 0; e < r.nEvents && inputToMenu(); e++) {
            menuKey(r.events[e]);
            padLastKey_ = r.events[e];
        }
        for (int i = 0; i < 2; i++) {
            uint16_t v = r.joy[i];
            // 連射のボタンを離して押し直すのが 1 回の poll() に収まると、いまの状態ではずっと押していたように見えるので、
            // 押したイベントで「押す」から始め直す (ベアメタル版の Emulator::joyTurboPressed_ と同じ)
            // (digital では、padSix() の上と左のボタンのビットが、そのまま連射のトリガになる)
            static_assert(platform::pad_bit::Y == platform::JOY_TURBO_A_BUTTON && platform::pad_bit::X == platform::JOY_TURBO_B_BUTTON,
                          "padSix() と joystickTurboBits() のビットが違う");
            uint16_t again = platform::joystickTurboBits(press[i]);
            if (six_[i]) { // 6 ボタンのポートの連射は joy1_map= / joy2_map= で決める
                // メニューを閉じたあとの抑えなどで、押していても X68000 に送っていない位置は、押していなかったことにする
                const uint16_t unsent = (uint16_t)(in[i].six & ~v);
                again = sixMap_[i].again(platform::sixButtonBits(press[i]), (uint16_t)(platform::sixButtonBits(before[i]) & ~unsent));
                v = sixMap_[i].apply(v, joyTurbo_[i]);
            }
            // 連射のトリガ: 2 フレーム押して 2 フレーム離す (キーボードで同じトリガを押していれば、押したまま)
            joyTurbo_[i] &= v;
            if (i == 0 && !wasOpen) joyTurbo_[i] &= (uint16_t)~keyJoy_;
            // 押したフレームから「押す」で始める
            v = (uint16_t)((v & ~joyTurbo_[i]) | joyPhase_[i].on(joyTurbo_[i], cyberFrame_, again));
            if (i == 0 && !wasOpen) v |= keyJoy_;
            if (v != joy_[i]) {
                joy_[i] = v;
                sink_.onJoystick(i, v);
            }
            if (cyber_[i]) {
#if SDL_VERSION_ATLEAST(2, 0, 14)
                // タッチパッドを押し込むと、スロットルを中央に戻す。押し込んだ瞬間だけ見る (メニューやミキサーを開いて
                // いる間に押し込んだまま戻ってきても、中央に戻さない)
                const bool click = pads_[i] && padPressed(pads_[i], padTap_[i], SDL_CONTROLLER_BUTTON_TOUCHPAD);
                if (click && !touchClick_[i] && !inputToMenu()) touchThrottle_[i].center();
                touchClick_[i] = click;
#endif
                // メニューを開いている間と、閉じたあとにスティックとボタンをすべて離すまでは、中央で何も押していない
                if (inputToMenu()) {
                    cyberTurbo_[i] = 0; // メニューを開いている間は、連射のボタンも握っているトリガも見ない
                    cyberBusy_[i] = false;
                    // タッチパッドは離したものとして扱う (指を置いたまま開閉しても、閉じたあとの最初の動きは、そこからの分だけ動く)
                    touchThrottle_[i].release();
                }
                Sink::AnalogStick st = inputToMenu() ? Sink::AnalogStick() : padAnalog(i, cyberLearn_);
                if (i == 0 && keyJoy_) {
                    // --joy-keys: カーソルキーはスティックを端まで倒し、Z / X は A / B にする
                    // 上下は cyber_invert_y= に合わせる (on なら、上のキーで $FF の側)
                    const bool inv = (cyberFlags_ & platform::CYBER_INVERT_Y) != 0;
                    if ((keyJoy_ & Sink::JOY_UP) && !(keyJoy_ & Sink::JOY_DOWN)) st.ch[0] = inv ? 0xff : 0x00;
                    if ((keyJoy_ & Sink::JOY_DOWN) && !(keyJoy_ & Sink::JOY_UP)) st.ch[0] = inv ? 0x00 : 0xff;
                    if ((keyJoy_ & Sink::JOY_LEFT) && !(keyJoy_ & Sink::JOY_RIGHT)) st.ch[1] = 0x00;
                    if ((keyJoy_ & Sink::JOY_RIGHT) && !(keyJoy_ & Sink::JOY_LEFT)) st.ch[1] = 0xff;
                    if (keyJoy_ & Sink::JOY_A) st.buttons |= Sink::ANALOG_A;
                    if (keyJoy_ & Sink::JOY_B) st.buttons |= Sink::ANALOG_B;
                }
                // 連射のボタン: 押している間は押したものとして抑えの判定に入れ、渡すときに 2 フレームごとに押す / 離す
                const uint16_t plain = st.buttons;
                st.buttons |= cyberTurbo_[i];
                // USB の CYBER STICK のスロットルはレバーなので、抑えの判定では、いまの位置を中央とみなす
                if (cyberUsb_[i]) {
                    // メニューを開いている間も、スロットルはレバーの位置のまま
                    if (inputToMenu()) st.ch[2] = platform::cyberUsbAnalog(cyberUsbState(i)).ch[2];
                    st = platform::cyberUsbHold(cyberHold_[i], inputToMenu(), st);
                } else {
                    st = cyberHold_[i].update(inputToMenu(), st, touchThrottle_[i].value(), cyberBusy_[i]);
                }
                // (押したフレームから「押す」で始める。抑えている間は、ボタンは 0 のまま)
                const uint16_t pressed = cyberPhase_[i].on(cyberTurbo_[i], cyberFrame_);
                if (st.buttons) st.buttons = (uint16_t)((plain | pressed) & st.buttons);
                if (cyberDebugDue_[i]) cyberDebugOut(i, st);
                if (st != analog_[i]) {
                    analog_[i] = st;
                    sink_.onAnalogStick(i, st);
                }
            }
        }
        if (r.reset && onPadReset_) onPadReset_();
        if (r.save && onPadSave_ && !inputToMenu()) padSave();
        if (r.open && menu_ && !inputToMenu()) openMenu();
    }
    // Back → Start: ステートを保存する (ベアメタル版の CKernel::ServicePadSave() と同じ)。押しているキー、マウスのボタン、
    // ジョイスティックをすべて離したことにしてから保存し、押したままのものは一度離すまで X68000 に送らない
    void padSave() {
        releaseKeys();
        releaseMouse();
        saving_ = true;
        updateJoysticks();
        onPadSave_();
        saving_ = false;
        mouseMask_.closed();
        updateJoysticks();
    }
    // --cyber-debug の 1 行を出す。st はゲームに渡す値
    void cyberDebugOut(int slot, const Sink::AnalogStick& st) {
        cyberDebugDue_[slot] = false;
        SDL_GameController* p = pads_[slot];
        const char* name = p && SDL_GameControllerName(p) ? SDL_GameControllerName(p) : "?";
        fprintf(stderr, "%s | touch=%02x | out ch0(Y)=%02x ch1(X)=%02x ch2(T)=%02x ch3=%02x btn=%03x | %s\n",
                cyberDebugLine_[slot], touchThrottle_[slot].value(), st.ch[0], st.ch[1], st.ch[2], st.ch[3], st.buttons, name);
    }
    // USB の CYBER STICK の、いま SDL が持っている値 (ボタン、軸。ハットは SDL が直したものなので使わない)
    platform::CyberUsbReport cyberUsbReport(int slot) const {
        SDL_Joystick* j = SDL_GameControllerGetJoystick(pads_[slot]);
        platform::CyberUsbReport r;
        const int nb = SDL_JoystickNumButtons(j);
        for (int i = 0; i < nb && i < 32; i++)
            if (SDL_JoystickGetButton(j, i)) r.buttons |= 1u << i;
        r.naxes = SDL_JoystickNumAxes(j) < 4 ? SDL_JoystickNumAxes(j) : 4;
        for (int i = 0; i < r.naxes; i++) r.axis[i] = platform::cyberUsbAxis8(SDL_JoystickGetAxis(j, i));
        return r;
    }
    // poll() のイベントを処理し終えたら、USB の CYBER STICK の短い押下 (cyberUsbPending_) を、次のフレームまで押したことに
    // する (cyberUsbTap_)。この poll() で中身の違うレポートのボタンが来たか、いまもそのレポートなら、捨てる
    // (同じ poll() に正しい短い押下があっても捨てるが、中身の違うレポートはまれなので、それでよいとする)。
    // 押したあとにメニューかミキサーを開いた / 閉じたときも捨てる
    void commitCyberUsbTaps() {
        bool changed = false;
        for (int i = 0; i < 2; i++) {
            if (cyberUsb_[i] && cyberUsbPending_[i] && !cyberUsbOdd_[i] && cyberUsbPendingMenu_[i] == inputToMenu() &&
                cyberUsbValid(i)) {
                cyberUsbTap_[i] |= cyberUsbPending_[i];
                changed = true;
            }
            cyberUsbPending_[i] = 0;
            cyberUsbOdd_[i] = false;
        }
        if (changed) updateJoysticks();
    }
    bool cyberUsbValid(int slot) const { return platform::cyberUsbReportValid(cyberUsbReport(slot).buttons); }
    // X68000 とメニューに渡す値: 中身の違うレポート (platform::cyberUsbReportValid()) なら、最後に受け取った正しいレポートを
    // 使う。ハットは SDL が直した値から読み、前のフレームのあとに押した A〜E2 (cyberUsbTap_) は押したことにする
    platform::CyberUsbReport cyberUsbState(int slot) {
        platform::CyberUsbReport r = cyberUsbReport(slot);
        if (platform::cyberUsbReportValid(r.buttons)) {
            SDL_Joystick* j = SDL_GameControllerGetJoystick(pads_[slot]);
            const Uint8 h = SDL_JoystickNumHats(j) > 0 ? SDL_JoystickGetHat(j, 0) : SDL_HAT_CENTERED;
            static const struct {
                Uint8 sdl;
                int hat;
            } kHat[] = {{SDL_HAT_UP, 0},   {SDL_HAT_RIGHTUP, 1},  {SDL_HAT_RIGHT, 2}, {SDL_HAT_RIGHTDOWN, 3},
                        {SDL_HAT_DOWN, 4}, {SDL_HAT_LEFTDOWN, 5}, {SDL_HAT_LEFT, 6},  {SDL_HAT_LEFTUP, 7}};
            for (const auto& k : kHat)
                if (h == k.sdl) r.hat = k.hat;
            cyberUsbLast_[slot] = r;
        } else {
            r = cyberUsbLast_[slot];
        }
        r.buttons |= cyberUsbTap_[slot];
        return r;
    }
    // メニューの中で、ゲームコントローラの上下左右を押し続けたら繰り返す (キーボードは OS のキーリピートを渡している)
    void repeatPadMenuKey() {
        uint8_t held = 0;
        if (inputToMenu() && platform::MenuKeyRepeat::repeats(padLastKey_) &&
            padInput_.holds(padLastKey_))
            held = padLastKey_;
        if (const uint8_t r = padRepeat_.update(held, SDL_GetTicks())) menuKey(r);
    }

    Sink& sink_;
    bool joyKeys_;
    const bool* cursorNumpadOn_ = nullptr;
    platform::CursorNumpadKeys cursorNumpad_; // カーソルキーをテンキーとして送る (cursor_numpad=)
    platform::Menu* menu_;
    platform::Mixer* mixer_;
    platform::MouseButtonMask mouseMask_;
    using MouseButtons = platform::MouseButtons;
    MouseButtons mouseButtons_;           // 捕まえたマウスとタッチパッドが押しているボタン
    platform::TouchMouse touchMouse_[2];  // サイバースティックでないポートのタッチパッド
    platform::TouchEvents touchEvents_[2];
    platform::TouchMousePacer touchPacer_;
    platform::MouseReading mouseReading_;
    std::function<uint32_t()> mousePackets_; // X68000 のマウスが作ったパケットの数
    uint32_t touchPackets_ = 0;              // touchPacer_ から最後に送ったときの、その数
    uint8_t mixerLastKey_ = 0; // ミキサーに最後に渡した、キーボードのキー
    uint8_t shift_ = 0;        // 押している Shift (bit0 左、bit1 右)
    uint8_t alt_ = 0;          // 押している Alt (同じ)
    bool altEnter_ = false;    // フルスクリーンを切り替えた Enter を押したまま (離すまで、どこにも渡さない)
    std::function<void()> onOpen_;
    std::function<void()> onPadReset_;
    std::function<void()> onPadSave_;
    std::function<void()> onPadHint_;
    bool saving_ = false;            // ゲームパッドでステートを保存している (padSave())
    std::function<void()> onFullscreen_;
    platform::PadPairInput padInput_;
    platform::MenuGuide guide_ = platform::MENU_GUIDE_KEYBOARD; // 最後にメニューを操作した機器
    platform::MenuKeyRepeat padRepeat_;
    uint8_t padLastKey_ = 0; // メニューに最後に渡した、ゲームコントローラのキー
    const int* joyMenuOk_ = nullptr; // joy_menu_ok= (0 circle、1 cross)
    bool canCapture_ = true;
    bool captured_ = false;
    uint8_t buttons_ = 0;
    uint8_t keyJoy_ = 0;
    uint16_t joy_[2] = {0, 0};
    platform::TurboPhase joyPhase_[2], cyberPhase_[2]; // 連射の押す / 離す
    uint16_t joyTurbo_[2] = {0, 0}; // 連射にしているボタン (連射のボタンだけで押している間)
    bool six_[2] = {false, false};   // 6 ボタンのコントローラーにしたポート (setSixButton())
    platform::SixMap sixMap_[2];     // そのポートで、位置ごとに送るボタン (joy1_map= / joy2_map=)
    bool cyber_[2] = {false, false}; // サイバースティックにしたポート (setCyber())
    Sink::AnalogStick analog_[2];
    platform::CyberStickHold cyberHold_[2];
    Uint32 cyberLearnAt_ = 0;            // 最後に中央を数えた時刻 (SDL_GetTicks())
    bool cyberLearn_ = false;            // tickCyber() から呼んでいる (中央を覚えてよい)
    bool cyberBusy_[2] = {false, false}; // まだ握っているトリガがある (platform::cyberStickFromPad() の busy)
    uint16_t cyberTurbo_[2] = {0, 0}; // 連射にしているサイバースティックのボタン (連射のボタンを押している間)
    unsigned long cyberFrame_ = 0;
    bool cyberDebug_ = false; // --cyber-debug
    unsigned cyberFlags_ = 0; // platform::CyberFlag
    Uint32 cyberDebugAt_[2] = {0, 0};
    // --cyber-debug の行の前半 (軸と中央)。後半の out は、連射と抑えを当てたあとの値を足して出す
    char cyberDebugLine_[2][192] = {};
    bool cyberDebugDue_[2] = {false, false};
    // 前の HostInput (Restart の前) で、ポートごとについていたパッドの instance ID。なければ -1
    static inline SDL_JoystickID lastPadId_[2] = {-1, -1};
    platform::CyberCenter cyberCenter_[2] = {platform::CyberCenter(60), platform::CyberCenter(60)};           // スティックの中央の補正
    // padTap_ のうち、ボタンではないもの: LT / RT を引いた (SDL_GameControllerButton は 21 個ほどで、上のビットは空いている)
    static constexpr uint32_t TAP_LT = 1u << 30, TAP_RT = 1u << 31;
    uint32_t padTap_[2] = {0, 0}; // 前のフレームのあとに押したボタン (SDL_GameControllerButton のビット)
    platform::PadPressOrder padOrder_[2]; // 届いた順に追ったボタン (SDL_GameControllerButton のビット。updateJoysticks() が使う)
    bool padTapRelease_ = false;  // 前のフレームで padTap_ を使った (次のフレームで、離したことを渡す)
    bool touchClick_[2] = {false, false}; // タッチパッドを押し込んでいる
    platform::CyberTouchThrottle touchThrottle_[2]; // タッチパッドで決めたスロットルの位置
    uint8_t sent_[32] = {}; // X68000 に押したと送ったキー (ジョイスティックにしたキーを含む)
    SDL_GameController* pads_[2] = {nullptr, nullptr};
    bool cyberUsb_[2] = {false, false}; // USB の CYBER STICK (platform::isCyberUsb())
    platform::CyberUsbReport cyberUsbLast_[2]; // 最後に受け取った正しいレポート
    int cyberUsbDeadzone_ = 12;                 // スティックの遊び (cyber_usb_deadzone=、%)
    uint32_t cyberUsbTap_[2] = {0, 0};          // 前のフレームのあとに押した A〜E2 (USB のボタンの番号のビット)
    uint32_t cyberUsbPending_[2] = {0, 0};      // この poll() で押した A〜E2 (commitCyberUsbTaps() が cyberUsbTap_ に移す)
    bool cyberUsbOdd_[2] = {false, false};      // この poll() で、製品ページにないボタンのイベントが来た (捨てる)
    bool cyberUsbPendingMenu_[2] = {false, false}; // cyberUsbPending_ を押したとき、入力をメニューかミキサーに渡していた
};

// ウィンドウのタイトル: キーボードの LED (点灯しているもの) とマウスの状態
// sources は使える音源の 1 行 (platform::soundSourcesLine()。#310。ホスト版の画面の隅の数字は横 1 行で入らないので、
// ウィンドウのタイトルに出す)。nullptr なら出さない
void makeTitle(uint8_t leds, bool captured, char* out, size_t size, const char* sources = nullptr) {
    static const struct {
        uint8_t bit;
        const char* name;
    } kLeds[] = {
        {x68k::Keyboard::LED_KANA, "かな"},       {x68k::Keyboard::LED_ROMAJI, "ローマ字"},
        {x68k::Keyboard::LED_CODE, "コード入力"}, {x68k::Keyboard::LED_CAPS, "CAPS"},
        {x68k::Keyboard::LED_INS, "INS"},         {x68k::Keyboard::LED_HIRAGANA, "ひらがな"},
        {x68k::Keyboard::LED_ZENKAKU, "全角"},
    };
    int n = snprintf(out, size, "pix68k");
    if (sources != nullptr && sources[0] != 0 && n >= 0 && (size_t)n < size)
        n += snprintf(out + n, size - (size_t)n, " (%s)", sources);
    for (const auto& l : kLeds)
        if (!(leds & l.bit) && n >= 0 && (size_t)n < size) n += snprintf(out + n, size - (size_t)n, " [%s]", l.name);
    if (n >= 0 && (size_t)n < size)
        snprintf(out + n, size - (size_t)n, "%s",
                 captured ? " - mouse captured (middle click or Ctrl+Alt to release)" : " - click to use the mouse");
}

int runTestPattern(long maxFrames, int windowW, int windowH, bool fullscreen, int scaleUp, int scaleDown) {
    static platform::TestPattern pattern;
    SdlVideo video;
    KeyLogger input;
    if (!video.init(windowW, windowH)) {
        fprintf(stderr, "video init: %s\n", SDL_GetError());
        return 1;
    }
    if (fullscreen) video.setFullscreen(true);
    video.setScaleFilter(scaleUp, scaleDown);
    bool quit = false;
    for (long frame = 0; !quit && (maxFrames < 0 || frame < maxFrames); frame++) {
        quit = pollEvents(input);
        uint32_t t0 = SDL_GetTicks();
        pattern.draw(input.lastKey, (int)frame);
        video.present(pattern.pixels, platform::TestPattern::kWidth, platform::TestPattern::kHeight,
                      platform::TestPattern::kWidth);
        uint32_t dt = SDL_GetTicks() - t0;
        if (dt < 16) SDL_Delay(16 - dt);
    }
    printf("frames done\n");
    return 0;
}

// ---------------------------------------------------------------- ファイル

bool loadFile(const char* path, uint8_t* buf, size_t size) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(buf, 1, size, f);
    int extra = fgetc(f);
    fclose(f);
    return n == size && extra == EOF;
}

uint8_t* loadWhole(const char* path, size_t& size) {
    FILE* f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = n > 0 ? (uint8_t*)malloc((size_t)n) : nullptr;
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = nullptr;
    }
    fclose(f);
    size = buf ? (size_t)n : 0;
    return buf;
}

// MT-32 の ROM を new[] で確保したバッファに読む (Mt32Synth::load() が引き取る)。大きさが ROM のものでなければ
// 読まずに大きさだけを返す
uint8_t* loadRom(const char* path, size_t& size, bool (*sizeOk)(uint64_t)) {
    size = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* buf = nullptr;
    if (n > 0 && sizeOk((uint64_t)n)) {
        buf = new uint8_t[(size_t)n];
        if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
            delete[] buf;
            buf = nullptr;
        }
    }
    fclose(f);
    size = n > 0 ? (size_t)n : 0;
    return buf;
}

// path のあるディレクトリを書き終える (名前の変更を、電源が切れても残す)。書けなければ false。
// Windows では何もしない (ディレクトリは open で開けない)。ディレクトリの fsync() がないファイルシステムでは、確かめようがないので true
bool syncDirOf(const char* path) {
#ifdef _WIN32
    (void)path;
    return true;
#else
    char dir[1200];
    snprintf(dir, sizeof dir, "%s", path);
    char* slash = strrchr(dir, '/');
    if (slash == dir) slash[1] = 0;
    else if (slash) *slash = 0;
    else snprintf(dir, sizeof dir, ".");
    int dfd = open(dir, O_RDONLY);
    if (dfd < 0) return false;
    const bool ok = fsync(dfd) == 0 || errno == EINVAL || errno == ENOTSUP || errno == ENOSYS;
    close(dfd);
    return ok;
#endif
}

// from の名前を to に変える。to があれば、一度に置き換える (途中で止まっても、to は前の中身か新しい中身のどちらか)
bool renameOver(const char* from, const char* to) {
#ifdef _WIN32
    // Windows の rename は置き換え先があると失敗する。MOVEFILE_REPLACE_EXISTING (1) | MOVEFILE_WRITE_THROUGH (8)
    if (MoveFileExA(from, to, 1 | 8)) return true;
    errno = EACCES;
    return false;
#else
    return rename(from, to) == 0;
#endif
}

// 書いている途中で止まっても元のファイルが壊れないよう、同じディレクトリの一時ファイルに書いて
// fsync してから rename で置き換え、ディレクトリも fsync する
bool saveFile(const char* path, const uint8_t* buf, size_t size) {
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.tmp%ld", path, (long)getpid());
#ifdef _WIN32
    // テキストモードだと 0x0A を 0x0D 0x0A にしてしまう
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
#else
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
#endif
    if (fd < 0) return false;
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        // 1 回の write() に渡す量を抑える。Darwin の write() は INT_MAX バイトを超える count を
        // 部分書きでなく EINVAL で弾くため、2GB 以上のイメージをそのまま渡すと最初の 1 回で失敗する
        // (Linux は上限まで書いて残りを返すので起きない)
        size_t chunk = size - done;
        if (chunk > 0x7ffff000) chunk = 0x7ffff000;
        ssize_t n = write(fd, buf + done, chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else done += (size_t)n;
    }
    if (ok && fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (ok && !renameOver(tmp, path)) ok = false;
    if (!ok) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return false;
    }
    (void)syncDirOf(path); // ステートは、あとの名前の変更で確かめる (HostStateFs::rename())
    return true;
}

void writePpm(const uint32_t* pixels, int pitch, int w, int h, const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t c = pixels[y * pitch + x];
            uint8_t rgb[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
            fwrite(rgb, 1, 3, f);
        }
    fclose(f);
}

// コマンドラインの \n を改行にする
void unescape(const char* in, char* out, size_t size) {
    size_t n = 0;
    for (; *in && n + 1 < size; in++) {
        if (in[0] == '\\' && in[1] == 'n') {
            out[n++] = '\n';
            in++;
        } else {
            out[n++] = *in;
        }
    }
    out[n] = 0;
}

// 今の地方時を「1970 年からの秒数」で返す (Machine::setTime() は地方時を受け取る)
int64_t localSeconds() {
    time_t now = time(nullptr);
#ifdef _WIN32
    // tm_gmtoff がないので、地方時と UTC を同じように mktime() に通した差を時差にする
    struct tm lt, gt;
    localtime_s(&lt, &now);
    gmtime_s(&gt, &now);
    lt.tm_isdst = 0;
    gt.tm_isdst = 0;
    return (int64_t)now + (int64_t)difftime(mktime(&lt), mktime(&gt));
#else
    struct tm lt;
    localtime_r(&now, &lt);
    return (int64_t)now + lt.tm_gmtoff;
#endif
}

struct Options {
    char romDir[1024];
    bool readOnly = false;
    bool writeBack = false;
    long maxFrames = -1;
    bool noWait = false;
    char sram[1024] = {0}; // SRAM のファイル (chooseSram() が決める。空なら SRAM を読み書きしない)
    bool useSram = true;
    const char* screenshot = nullptr;
    int ts6bga = 0;                         // --ts6bga (0 は無効、1 は $EE0000、2 は $EF0000)
    const char* ts6bgaScreenshot = nullptr; // --ts6bga-screenshot
    char typeText[1024] = {0};
    char messageText[1024] = {0}; // --message
    long messageSec = platform::MSG_SEC_DEFAULT;
    const char* messageDump = nullptr; // --message-dump
    long typeAfter = 900;
    bool testPattern = false;
    bool noAudio = false;
    const char* wav = nullptr;
    int64_t startTime = -1; // --time (-1 ならホストの今の地方時)
    bool cpuDiagnostics = false; // read-only exit JSON on stdout
    bool dumpText = false;  // --dump-text
    bool joyKeys = false;
    int clockMHz = 16;
    bool fpu030 = true;
    int cpu32Core = 0; // platform::Settings::cpu32Core
    char cpu060Wait[platform::Settings::PATH_SIZE] = {0}; // --cpu060-wait (空なら estimate)
    int cpu = 68000;
    const char* ipl = nullptr;
    int highMemMB = 0;
    int localMemMB = 128;
    int ramMB = 4;
    bool maxSpeed = false;
    int speed060 = 100;    // --speed060 (古い書き方。clock × speed060 / 100 の MHz に読み替える)
    int maxSpeedLimit = 0; // --max-speed-limit (060turbo の最高速モードの上限。0 は上限なし)
    bool busSyncSprite = false; // --bus-sync-sprite (スプライトの読み書きも 1.6 マイクロ秒ごとにそろえる)
    bool cutFc2Pin = false;     // --fc2-cut (FC2 ピンをカットした本体にする)
    int internalScsi = 0;       // --internal-scsi (x68k::Config::InternalScsi)
    int osd = 2;                // osd= (画面の隅の数字。メニューで変えるとすぐに反映する)
    int windowW = 768, windowH = 512; // --window-size (起動時のウィンドウの大きさ)
    bool fullscreen = false;    // --fullscreen (枠なしのフルスクリーンで起動する。Alt + Enter で切り替える)
    int scaleUp = platform::RESAMPLE_BEST;     // scale_up= / --scale-up (拡大して出すときの補間)
    int scaleDown = platform::RESAMPLE_BEST;  // scale_down= / --scale-down (縮小して出すときの補間)
    int videoScale = platform::VIDEO_SCALE_ASPECT; // video_scale= (メニューで変えるとすぐに反映する。既定は hostDefaultSettings())
    int videoFilter = 0;                            // video_filter= (同じ)
    int arcadeGlow = platform::ARCADE_GLOW_NORMAL;  // arcade_crt_glow= (同じ)
    char sramFile[1024] = {0};  // --sram (空ならなし)
    char sramDir[1024] = {0};   // --sram-dir (空ならなし。設定ファイルの sram= と sram_dir= は fileSettings にある)
    bool sramSettingBad = false; // 設定ファイルに、使えない sram= か sram_dir= がある
    bool bootWarn = true;          // --no-boot-warn (boot_warn=。platform/boot_warn.h)
    bool fixSramMemorySize = true; // --sram-memsize (false なら keep)
    bool restarted = false;        // メニューの Restart で runMachine() を呼び直した (最初の起動ではない)
    char sramBoot[platform::Settings::PATH_SIZE] = {0}; // --sram-boot (空か keep なら変えない)
    char config[1024] = {0};    // --config (空ならなし)
    char profile[64] = {0};     // --profile (空ならなし)
    char profilePath[1024] = {0}; // --profile のファイル (--config のディレクトリの pix68k-NAME.cfg)
    char imageDir[1024] = {0};  // --image-dir
    char stateDir[1024] = {0};  // --state-dir
    char press[32768] = {0};    // --press (PressScript は 4096 個まで)
    long pressAfter = 60;
    const char* padPress = nullptr; // --pad-press
    // 設定ファイルを読んだときの値 (メニューの「Save settings」は、これと違う項目だけを書く)
    platform::Settings fileSettings = hostDefaultSettings();
    // 設定ファイルの値にコマンドラインの指定を重ねたもの (rememberCommandLine())。fromCommandLine[] は、コマンドラインで
    // 変えた項目 (kSettingKeys の順)。menuSettings は、次に作り直すときの設定 (メニューに出す。Restart と Save settings で替わる)
    platform::Settings commandLine, menuSettings;
    bool fromCommandLine[platform::kSettingKeyCount] = {};
    // ディスクのイメージの名前 (-0 / -1 / -h か設定ファイル。メニューで替えると書き換える)
    char diskPath[2][1024] = {{0}, {0}};
    char hdfPath[1024] = {0};
    bool scsiEx = false;          // 外付け SCSI ボード
    int fpuBoard = 0;             // 数値演算プロセッサボードの枚数 (0..2)
    bool mercury = false;         // まーきゅりーゆにっと
    char mercuryRhythm[1024] = {0}; // その YMF288 のリズムの WAV のディレクトリ (空なら romDir)
    bool neptune = false;         // Neptune-X
    bool spriteRam = false;       // スプライトのメモリの増設
    int stereo = 0;               // 立体視端子の絵の出し方 (platform::StereoMode)
    bool stereoSwap = false;      // 左右の目を入れ替える
    int holdKey = 0;         // --hold-key (試験用。usage)
    long holdAfter = 0;
    bool cyberDebug = false; // --cyber-debug
    bool cursorNumpad = false; // --cursor-numpad (設定ファイルの cursor_numpad=)
    int joyMenuOk = 0;         // --joy-menu-ok (設定ファイルの joy_menu_ok=。0 circle、1 cross)
    bool cyberSwap = false;    // --cyber-swap (設定ファイルの cyber_swap=)
    bool cyberInvertY = false; // --cyber-invert-y (設定ファイルの cyber_invert_y=)
    int cyberUsbDeadzone = 12; // 設定ファイルの cyber_usb_deadzone= (USB の CYBER STICK のスティックの遊び、%)
    int cyberTest[2][4] = {{-1, 0, 0, 0}, {-1, 0, 0, 0}}; // --cyber-test (先頭が -1 なら使わない)
    int joy[2] = {0, 0}; // ジョイスティックのポートにつなぐもの (joy1= / joy2=。platform::JoyDevice)
    char joyMap[2][platform::Settings::PATH_SIZE] = {{0}, {0}}; // --joy1-map / --joy2-map (joy1_map= / joy2_map=。platform::SixMap)
    char neptuneMac[platform::Settings::PATH_SIZE] = {0};  // その MAC アドレス (空なら既定)
    char neptuneLink[platform::Settings::PATH_SIZE] = {0}; // フレームの送受信の先 (空なら echo)
    char rs232c[platform::Settings::PATH_SIZE] = {0};      // RS-232C の相手 (空ならつながない)
    char fuk[platform::Settings::PATH_SIZE] = {0};         // FUK (空なら使わない)
    int fukReadDrive = -1;                                  // --fuk-read
    const char* fukReadPath = nullptr;
    int fukLead = 0;                                        // fuk_lead= (us。0 なら自動)
    bool midi = false;            // MIDI ボード
    char midiSf2[1024] = {0};     // その音源の SoundFont (空なら鳴らさない)
    int midiVoices = 48;
    int volume[platform::Settings::VOLUMES] = {}; // --vol / vol_*= (音源ごとの音量と全体の音量。dB。x68k::Sound::Volume の順)
    int midiOut = 0;              // MIDI の音源 (platform::Settings::midiOut と同じ値。0 sf2、1 uart、2 none、3 mt32、4 sc55、5 host、6 usb)
    char midiMt32Ctrl[1024] = {0}; // MT-32 の音源の ROM
    char midiMt32Pcm[1024] = {0};
    char midiSc55[1024] = {0};     // SC-55mkII の ROM のディレクトリ
    char midiHostPort[1024] = {0}; // midi_out=host の出力デバイス (番号か名前の一部。空なら OS の既定)
    char midiDump[1024] = {0};     // --midi-dump のファイル (空なら書かない)
    int midiUartFamily = 0;        // --midi-out uart と host の先の音源 (0 gs、1 mt32)
    int midiDelay = 0;             // --midi-delay (Linux の --midi-out host で、フレームが鳴る時刻より遅らせる ms)
    char scsiExRom[1024] = {0};   // その ROM (空なら romDir/SCSIEXROM.DAT)
    char sc[8][1024] = {};        // SCSI ID ごとのハードディスクのイメージ
    char cd[1024] = {0};          // CD-ROM のイメージ
    int cdId = 6;
};

// ---------------------------------------------------------------- 音

// SDL の音のコールバック (SDL の音のスレッド) から、Machine のリングバッファの音を取り出す
void audioCallback(void* userdata, Uint8* stream, int len) {
    platform::AudioSource* src = (platform::AudioSource*)userdata;
    src->readAudio((int16_t*)stream, len / 4);
}

// 音の出力を開く。開けなければ 0 (音なしで続ける)
SDL_AudioDeviceID openAudio(x68k::Machine& m) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "audio: %s; continuing without sound\n", SDL_GetError());
        return 0;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512; // 約 10ms ずつ取り出す
    want.callback = audioCallback;
    want.userdata = static_cast<platform::AudioSource*>(&m.sound().ring());
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (dev == 0) {
        fprintf(stderr, "audio: %s; continuing without sound\n", SDL_GetError());
        return 0;
    }
    m.sound().setOutputRate(have.freq);
    // リングバッファのたまり具合の最小値が 20ms 分になるよう、作る速さを合わせる (x68k/sound.h)
    m.sound().setLatency((unsigned)have.freq * 20 / 1000);
    SDL_PauseAudioDevice(dev, 0);
    return dev;
}

// ---------------------------------------------------------------- X68000

struct Disk {
    x68k::FloppyImage image;
    uint8_t* data = nullptr;
    size_t size = 0;
    char path[1024] = {0};
    bool real = false; // 実物のドライブから読んだ (書き戻さない)
};

// メニューを開いている間の画面の大きさ (X68000 の画面をこの大きさに引き伸ばしてメニューを重ねる)
const int kMenuWidth = 768, kMenuHeight = 512;
// runMachine() の戻り値: メニューの「Restart」で、新しい設定で作り直す
const int kRestart = 3;
// runMachine() と runWithArgs() の戻り値: メニューの「Boot profile」で、別の組み合わせにしてコマンドラインから読み直す
const int kSwitchProfile = 4;

// 実物のフロッピーディスクドライブ (Linux のブロックデバイス。USB-FDD の /dev/sdX) から、ディスクの全体を読む (#286)。
// 読めなければ理由を出して nullptr。デバイスは読むだけで開く (host/real_floppy_dev.h)
uint8_t* loadRealFloppy(const char* path, size_t& size) {
    host::BlockDeviceFloppy dev;
    if (!dev.open(path)) {
        perror(path);
        return nullptr;
    }
    typedef platform::RealFloppyReader Reader;
    uint8_t* buf = (uint8_t*)malloc(Reader::IMAGE_BYTES);
    Reader r;
    if (buf && r.begin(&dev, buf, Reader::IMAGE_BYTES)) {
        printf("%s: reading the floppy disk (%u tracks)\n", path, (unsigned)Reader::TRACKS);
        while (r.step()) {
            if (r.track() % 22 == 0) {
                printf("%s: %u/%u tracks\n", path, (unsigned)r.track(), (unsigned)Reader::TRACKS);
                fflush(stdout);
            }
        }
    }
    if (buf && r.status() == Reader::DONE) {
        size = Reader::IMAGE_BYTES;
        return buf;
    }
    switch (r.error()) {
    case Reader::NO_DISK: fprintf(stderr, "%s: no disk in the drive\n", path); break;
    case Reader::BAD_FORMAT:
        fprintf(stderr, "%s: %u blocks of %u bytes; only X68000 2HD (1232 blocks of 1024 bytes) is supported\n", path,
                (unsigned)r.blocks(), (unsigned)r.blockBytes());
        break;
    case Reader::READ_ERROR:
        fprintf(stderr, "%s: cannot read block %u (cylinder %u, head %u, sector %u)\n", path, (unsigned)r.badBlock(),
                (unsigned)r.badCylinder(), (unsigned)r.badHead(), (unsigned)r.badSector());
        break;
    default: fprintf(stderr, "%s: out of memory\n", path); break;
    }
    free(buf);
    size = 0;
    return nullptr;
}

bool loadDisk(Disk& d, const char* path, bool readOnly) {
    // ブロックデバイスは実物のドライブとして読み、いつも書き込み禁止にする (ディスクには書かない)
    d.real = host::isBlockDevice(path);
    if (d.real) {
        d.data = loadRealFloppy(path, d.size);
        readOnly = true;
    } else {
        d.data = loadWhole(path, d.size);
    }
    if (!d.data || !d.image.load(d.data, d.size, readOnly, path)) {
        free(d.data);
        d.data = nullptr;
        return false;
    }
    snprintf(d.path, sizeof d.path, "%s", path);
    return true;
}

// ドライブから取り出す。書き込まれていて --write-back なら、イメージのファイルに書き戻す
void unloadDisk(x68k::Machine& m, int drive, Disk& d, bool writeBack) {
    if (!d.data) return;
    // 実物のドライブから読んだディスクは書き込み禁止で入れるので dirty にならないが、書き戻さないことをここでも確かめる
    if (d.image.dirty() && !d.real) {
        if (!writeBack) printf("disk %s was written, but not saved (use --write-back)\n", d.path);
        else if (saveFile(d.path, d.data, d.size)) printf("disk saved: %s\n", d.path);
        else perror(d.path);
    }
    m.ejectDisk(drive, true); // 入っていれば FDD の割り込みを立てる (実機で取り出したとき)
    d.image.unload();
    free(d.data);
    d.data = nullptr;
    d.path[0] = 0;
}

// path の最後の / までを dir に入れる (なければ ".")
void dirName(const char* path, char* dir, size_t size) {
    snprintf(dir, size, "%s", path);
    char* slash = strrchr(dir, '/');
#ifdef _WIN32
    char* back = strrchr(dir, '\\'); // Windows は \ も区切り (--config C:\dir\pix68k.cfg)
    if (back && (!slash || back > slash)) slash = back;
    if (slash && slash == dir + 2 && dir[1] == ':') { // ドライブの直下 (C:\pix68k.cfg) なら C:\ を返す
        slash[1] = 0;
        return;
    }
#endif
    if (slash == dir) slash[1] = 0;
    else if (slash) *slash = 0;
    else snprintf(dir, size, ".");
}

// 絶対パスか (Windows はドライブ付きと \ で始まるものも)
bool isAbsolutePath(const char* p) {
    if (p[0] == '/') return true;
#ifdef _WIN32
    if (p[0] == '\\') return true;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') return true;
#endif
    return false;
}

// 相対パスを、今のディレクトリを前に付けて絶対パスにする。. と .. と重なった / は、文字の上で畳む
// (シンボリックリンクはたどらない。リンクの置き場所を基準に書いた設定の値の意味を変えないため)。入りきらなければそのまま
void absolutePath(char* path, size_t size) {
    if (path[0] == 0) return;
#ifdef _WIN32
    // ドライブ付きのパスは下の / の扱いでは畳めないので、_fullpath (GetFullPathName。リンクはたどらず、文字の上で
    // . と .. を畳む) に任せ、区切りを / にそろえる
    {
        char full[PATH_MAX + 1100];
        if (!_fullpath(full, path, sizeof full)) return;
        toSlashes(full);
        if (strlen(full) < size) memcpy(path, full, strlen(full) + 1);
        return;
    }
#endif
    char in[PATH_MAX + 1100];
    if (path[0] == '/') {
        snprintf(in, sizeof in, "%s", path);
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd)) return;
        snprintf(in, sizeof in, "%s/%s", cwd, path);
    }
    char out[sizeof in];
    size_t n = 0;
    for (const char* p = in; *p;) {
        while (*p == '/') p++;
        const char* e = p;
        while (*e && *e != '/') e++;
        const size_t len = (size_t)(e - p);
        if (len == 0 || (len == 1 && p[0] == '.')) {
            // 空と . は飛ばす
        } else if (len == 2 && p[0] == '.' && p[1] == '.') {
            while (n > 0 && out[n - 1] != '/') n--; // 一つ上へ (/ より上には行かない)
            if (n > 0) n--;
        } else {
            out[n++] = '/';
            memcpy(out + n, p, len);
            n += len;
        }
        p = e;
    }
    if (n == 0) out[n++] = '/';
    out[n] = 0;
    if (n < size) memcpy(path, out, n + 1);
}

// path が dir (絶対パス) の下なら、dir からの相対パスを返す (dir が / なら先頭の / を除いたもの)。下でなければ nullptr
const char* underDir(const char* path, const char* dir) {
    const size_t n = strlen(dir);
    if (n == 0) return nullptr;
    if (n == 1 && dir[0] == '/') return path[0] == '/' && path[1] != 0 ? path + 1 : nullptr;
    if (strncmp(path, dir, n) == 0 && path[n] == '/' && path[n + 1] != 0) return path + n + 1;
    return nullptr;
}

// 設定ファイルの値のファイル名: / で始まらなければ、設定ファイルのあるディレクトリから。入りきらずに切れたら false
bool configPath(const char* cfg, const char* value, char* out, size_t size) {
    if (value[0] == 0 || isAbsolutePath(value) || !cfg[0]) return (size_t)snprintf(out, size, "%s", value) < size;
    char dir[1024];
    dirName(cfg, dir, sizeof dir);
    return (size_t)snprintf(out, size, "%s/%s", dir, value) < size;
}

// SRAM のファイルを読む。正しければ data (SRAM_SIZE バイト。nullptr なら捨てる) に写す。
// 正しい SRAM でないファイルは、名前を間違えて指したほかのファイルかもしれないので、書き換えない (BAD)
enum class SramFile { MISSING, OK, BAD };
SramFile readSram(const char* path, uint8_t* data, size_t& size) {
    size = 0;
    struct stat st;
    if (stat(path, &st) != 0) {
        if (errno != ENOENT) return SramFile::BAD;
        // リンク先のないシンボリックリンクは置き換えない
#ifdef _WIN32
        if (GetFileAttributesA(path) != 0xffffffff) return SramFile::BAD; // リンク自体の属性を返す。なければ -1
#else
        if (lstat(path, &st) == 0) return SramFile::BAD;
#endif
        return SramFile::MISSING;
    }
    if (!S_ISREG(st.st_mode)) return SramFile::BAD; // FIFO は、開くと止まる
    uint8_t* buf = loadWhole(path, size);
    if (!buf) return SramFile::BAD;
    uint32_t generation;
    const bool ok = x68k::SramSlots::parse(buf, size, generation);
    if (ok && data) memcpy(data, buf, x68k::Machine::SRAM_SIZE);
    free(buf);
    return ok ? SramFile::OK : SramFile::BAD;
}

// SRAM のファイルを opt.sram に決める。強い順に --sram、--sram-dir、sram=、sram_dir=、既定 (~/.cache/pix68k)。
// 決められなければ opt.sram を空にし、理由を返す。ほかの保存先には替えない (別の構成の SRAM を書き換えないように)
const char* chooseSram(Options& opt, const char* home) {
    // X68030 と 060turbo の SRAM は X68000 のものと分ける (メモリの容量などが違う)
    const char* file = opt.cpu == 68030 ? "sram30.dat" : opt.cpu == 68060 ? "sram060.dat" : "sram.dat";
    const platform::Settings& s = opt.fileSettings;
    char dir[1024];
    bool fits;
    if (opt.sramFile[0]) {
        fits = (size_t)snprintf(opt.sram, sizeof opt.sram, "%s", opt.sramFile) < sizeof opt.sram;
    } else if (!opt.sramDir[0] && opt.sramSettingBad) {
        opt.sram[0] = 0;
        return "sram= or sram_dir= in the settings file cannot be used";
    } else if (!opt.sramDir[0] && s.sram[0]) {
        fits = configPath(opt.config, s.sram, opt.sram, sizeof opt.sram);
    } else {
        if (opt.sramDir[0]) fits = (size_t)snprintf(dir, sizeof dir, "%s", opt.sramDir) < sizeof dir;
        else if (s.sramDir[0]) fits = configPath(opt.config, s.sramDir, dir, sizeof dir);
        else fits = (size_t)snprintf(dir, sizeof dir, "%s/.cache/pix68k", home ? home : ".") < sizeof dir;
        fits = fits && (size_t)snprintf(opt.sram, sizeof opt.sram, "%s/%s", dir, file) < sizeof opt.sram;
    }
    if (fits) return nullptr;
    opt.sram[0] = 0;
    return "the path is too long";
}

// 設定 (pix68k.cfg の項目) を Options に写す
void applySettings(const platform::Settings& s, Options& opt) {
    for (int d = 0; d < 2; d++) configPath(opt.config, s.fd[d], opt.diskPath[d], sizeof opt.diskPath[d]);
    configPath(opt.config, s.hd0, opt.hdfPath, sizeof opt.hdfPath);
    opt.cpu = s.cpu;
    // 68060 では 25 から 196 (speed060= の読み替えは、Machine を作るときに clockWithSpeed060() で行う)
    opt.clockMHz = s.cpu == 68030 ? 16 : platform::Settings::clockFor(s.cpu, s.clockMHz);
    opt.ramMB = s.ramMB;
    opt.highMemMB = s.highMemMB;
    opt.localMemMB = s.localMemMB >= 0 ? s.localMemMB : 128;
    opt.maxSpeed = s.maxSpeed != 0;
    opt.speed060 = s.speed060;
    opt.maxSpeedLimit = s.maxSpeedLimit;
    opt.busSyncSprite = s.busSyncSprite != 0;
    opt.cutFc2Pin = s.cutFc2Pin != 0;
    opt.internalScsi = s.internalScsi;
    opt.osd = s.osd;
    opt.videoScale = s.videoScale;
    opt.scaleUp = s.scaleUp;
    opt.scaleDown = s.scaleDown;
    opt.videoFilter = s.videoFilter;
    opt.arcadeGlow = s.arcadeGlow;
    opt.fixSramMemorySize = s.fixSramMemsize != 0;
    platform::copyString(opt.sramBoot, sizeof opt.sramBoot, s.sramBoot);
    opt.bootWarn = s.bootWarn != 0;
    opt.scsiEx = s.scsiEx != 0;
    configPath(opt.config, s.scsiExRom, opt.scsiExRom, sizeof opt.scsiExRom);
    for (int id = 0; id < 7; id++) configPath(opt.config, s.sc[id], opt.sc[id], sizeof opt.sc[id]);
    configPath(opt.config, s.cd, opt.cd, sizeof opt.cd);
    opt.cdId = s.cdId;
    opt.fpu030 = s.fpu030 != 0;
    opt.cpu32Core = s.cpu32Core;
    platform::copyString(opt.cpu060Wait, sizeof opt.cpu060Wait, s.cpu060Wait);
    opt.fpuBoard = s.fpuBoard;
    opt.mercury = s.mercury != 0;
    configPath(opt.config, s.mercuryRhythm, opt.mercuryRhythm, sizeof opt.mercuryRhythm);
    opt.neptune = s.neptune != 0;
    opt.spriteRam = s.spriteRam != 0;
    opt.stereo = s.stereo;
    opt.stereoSwap = s.stereoSwap != 0;
    for (int i = 0; i < 2; i++) opt.joy[i] = s.joy[i];
    for (int i = 0; i < 2; i++) platform::copyString(opt.joyMap[i], sizeof opt.joyMap[i], s.joyMap[i]);
    opt.cyberSwap = s.cyberSwap != 0;
    opt.cursorNumpad = s.cursorNumpad != 0;
    opt.joyMenuOk = s.joyMenuOk;
    opt.cyberInvertY = s.cyberInvertY != 0;
    opt.cyberUsbDeadzone = s.cyberUsbDeadzone;
    platform::copyString(opt.neptuneMac, sizeof opt.neptuneMac, s.neptuneMac);
    platform::copyString(opt.neptuneLink, sizeof opt.neptuneLink, s.neptuneLink);
    platform::copyString(opt.rs232c, sizeof opt.rs232c, s.rs232c);
    platform::copyString(opt.fuk, sizeof opt.fuk, s.fuk);
    opt.fukLead = s.fukLead;
    opt.midi = s.midi != 0;
    configPath(opt.config, s.midiSf2, opt.midiSf2, sizeof opt.midiSf2);
    opt.midiVoices = s.midiVoices;
    for (int i = 0; i < platform::Settings::VOLUMES; i++) opt.volume[i] = s.volume[i];
    opt.midiOut = s.midiOut;
    configPath(opt.config, s.midiMt32Ctrl, opt.midiMt32Ctrl, sizeof opt.midiMt32Ctrl);
    configPath(opt.config, s.midiMt32Pcm, opt.midiMt32Pcm, sizeof opt.midiMt32Pcm);
    configPath(opt.config, s.midiSc55, opt.midiSc55, sizeof opt.midiSc55);
    platform::copyString(opt.midiHostPort, sizeof opt.midiHostPort, s.midiHostPort);
    opt.midiDelay = s.midiHostDelay;
    opt.midiUartFamily = s.midiUartFamily;
}

// 設定ファイルの値のファイル名を、Options と同じ形 (設定ファイルのディレクトリから。設定ファイルは絶対パスなので
// 絶対パス) にする。opt.fileSettings はこの形で持つ (メニューの値と比べ、メニューの一覧を始めるフォルダを決めるため)
void fileSettingsPaths(const Options& opt, platform::Settings& s) {
    char tmp[1100];
    auto fix = [&](char* v, size_t size) {
        configPath(opt.config, v, tmp, sizeof tmp);
        platform::copyString(v, size, tmp);
    };
    for (int d = 0; d < 2; d++) fix(s.fd[d], sizeof s.fd[d]);
    fix(s.hd0, sizeof s.hd0);
    fix(s.scsiExRom, sizeof s.scsiExRom);
    for (int id = 0; id < 7; id++) fix(s.sc[id], sizeof s.sc[id]);
    fix(s.cd, sizeof s.cd);
}

// メニューの「Restart」の設定を Options に写す。ファイル名は、動いている値と同じ (Settings に入りきらずに
// 切れたものを含む) なら今のまま、メニューで選んだものなら、設定ファイルのディレクトリか --image-dir の
// どちらかにあるほうを使う (メニューは --image-dir の一覧から選ぶ)
void restartPath(const Options& opt, const char* value, char* cur, size_t size) {
    char trunc[platform::Settings::PATH_SIZE];
    platform::copyString(trunc, sizeof trunc, cur);
    if (strcmp(trunc, value) == 0) return;
    // メニューのフロッピーディスクの値は --image-dir からの相対パス (HostMenu::diskName())。同じものなら今のまま
    {
        char abs[1100];
        snprintf(abs, sizeof abs, "%s", cur);
        absolutePath(abs, sizeof abs);
        const char* r = underDir(abs, opt.imageDir);
        if (r && strcmp(r, value) == 0) return;
    }
    if (value[0] != 0 && !isAbsolutePath(value)) {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", opt.imageDir, value);
        if (access(path, R_OK) == 0) {
            char inCfg[1100];
            configPath(opt.config, value, inCfg, sizeof inCfg);
            if (!opt.config[0] || access(inCfg, R_OK) != 0) {
                platform::copyString(cur, size, path); // 入りきらなければ切る (設定のパスの長さの上限)
                return;
            }
        }
    }
    configPath(opt.config, value, cur, size);
}

// メニューの設定を設定ファイルに書く値に直す。動いている値は「今のディレクトリからのパス」(メニューで選んだ
// HD0 / CD-ROM は --image-dir の中の名前) なので、設定ファイルからの相対パス (設定ファイルのディレクトリの中なら)
// か絶対パスにする。設定ファイルの値をそのまま使っているもの (切れたものを含む) は、書いてあったとおりにする
void cfgValue(const Options& opt, const char* value, const char* base, char* out, size_t size) {
    char resolved[1100];
    configPath(opt.config, base, resolved, sizeof resolved);
    char trunc[platform::Settings::PATH_SIZE];
    platform::copyString(trunc, sizeof trunc, resolved);
    // 絶対パスどうしは . と .. を畳んでから比べる (動いている値は畳んである。runningSettings())
    bool same = false;
    if (isAbsolutePath(value) && isAbsolutePath(resolved)) {
        char a[1100], b[1100];
        snprintf(a, sizeof a, "%s", value);
        snprintf(b, sizeof b, "%s", resolved);
        absolutePath(a, sizeof a);
        absolutePath(b, sizeof b);
        same = strcmp(a, b) == 0;
    }
    if (value[0] == 0 || same || strcmp(value, base) == 0 || strcmp(value, trunc) == 0) {
        snprintf(out, size, "%s", value[0] == 0 ? "" : base);
        return;
    }
    // realpath() の答え (PATH_MAX まで) が入る大きさにする。小さいと、長い絶対パスが途中で切れて別のパスになる
    // (macOS は PATH_MAX が 1024 なので、前と同じ 1100 より小さくはしない)
    char path[PATH_MAX > 1100 ? PATH_MAX : 1100];
    platform::copyString(path, sizeof path, value);
    if (!strchr(value, '/')) {
        snprintf(path, sizeof path, "%s/%s", opt.imageDir, value);
        if (access(path, R_OK) != 0) configPath(opt.config, value, path, sizeof path);
    } else if (!isAbsolutePath(value)) {
        // メニューで --image-dir の下のフォルダから選んだもの (games/x.hdf など) は --image-dir から
        // (メニューの値は --image-dir からの相対パス。HostMenu::diskName())。--image-dir になければ、今のディレクトリからのパス
        char inImages[1100];
        snprintf(inImages, sizeof inImages, "%s/%s", opt.imageDir, value);
        if (access(inImages, R_OK) == 0) platform::copyString(path, sizeof path, inImages);
    }
    char abs[PATH_MAX];
    if (!isAbsolutePath(path) && realpath(path, abs)) platform::copyString(path, sizeof path, abs);
    char dir[1100], dirAbs[PATH_MAX];
    dirName(opt.config, dir, sizeof dir);
    if (realpath(dir, dirAbs)) {
        const size_t n = strlen(dirAbs);
        if (strncmp(path, dirAbs, n) == 0 && path[n] == '/') {
            platform::copyString(out, size, path + n + 1);
            return;
        }
    }
    platform::copyString(out, size, path); // 入りきらなければ切る (設定のパスの長さの上限)
}

platform::Settings settingsForFile(const Options& opt, const platform::Settings& s) {
    platform::Settings f = s;
    const platform::Settings& b = opt.fileSettings;
    for (int d = 0; d < 2; d++) cfgValue(opt, s.fd[d], b.fd[d], f.fd[d], sizeof f.fd[d]);
    cfgValue(opt, s.hd0, b.hd0, f.hd0, sizeof f.hd0);
    cfgValue(opt, s.scsiExRom, b.scsiExRom, f.scsiExRom, sizeof f.scsiExRom);
    for (int id = 0; id < 7; id++) cfgValue(opt, s.sc[id], b.sc[id], f.sc[id], sizeof f.sc[id]);
    cfgValue(opt, s.cd, b.cd, f.cd, sizeof f.cd);
    return f;
}

platform::Settings runningSettings(const Options& opt);
void applyRestartSettings(const platform::Settings& s, Options& opt) {
    Options before = opt;
    const platform::Settings running = runningSettings(before);
    applySettings(s, opt);
    // running は、動いている値をメニューに渡した形 (絶対パスなどに直してある)。それと同じなら、切れていても今のまま
    auto keep = [&](const char* value, const char* run, const char* old, char* cur, size_t size) {
        snprintf(cur, size, "%s", old);
        if (strcmp(value, run) != 0) restartPath(opt, value, cur, size);
    };
    for (int d = 0; d < 2; d++) keep(s.fd[d], running.fd[d], before.diskPath[d], opt.diskPath[d], sizeof opt.diskPath[d]);
    keep(s.hd0, running.hd0, before.hdfPath, opt.hdfPath, sizeof opt.hdfPath);
    keep(s.scsiExRom, running.scsiExRom, before.scsiExRom, opt.scsiExRom, sizeof opt.scsiExRom);
    for (int id = 0; id < 7; id++) keep(s.sc[id], running.sc[id], before.sc[id], opt.sc[id], sizeof opt.sc[id]);
    keep(s.cd, running.cd, before.cd, opt.cd, sizeof opt.cd);
    // Settings に入りきらずに切れたパスも、動いている値と同じなら今のまま
    auto keepLong = [](const char* value, const char* old, char* cur, size_t size) {
        char trunc[platform::Settings::PATH_SIZE];
        platform::copyString(trunc, sizeof trunc, old);
        if (strcmp(trunc, value) == 0) snprintf(cur, size, "%s", old);
    };
    keepLong(s.mercuryRhythm, before.mercuryRhythm, opt.mercuryRhythm, sizeof opt.mercuryRhythm);
    keepLong(s.midiSf2, before.midiSf2, opt.midiSf2, sizeof opt.midiSf2);
    keepLong(s.midiMt32Ctrl, before.midiMt32Ctrl, opt.midiMt32Ctrl, sizeof opt.midiMt32Ctrl);
    keepLong(s.midiMt32Pcm, before.midiMt32Pcm, opt.midiMt32Pcm, sizeof opt.midiMt32Pcm);
    keepLong(s.midiSc55, before.midiSc55, opt.midiSc55, sizeof opt.midiSc55);
}

// いま動いている設定 (メニューに渡す)。ホスト版で使わない項目 (render_core など) は設定ファイルの値のまま
static unsigned cyberFlagsOf(const Options& opt) {
    return (opt.cyberSwap ? platform::CYBER_SWAP : 0u) | (opt.cyberInvertY ? platform::CYBER_INVERT_Y : 0u);
}

platform::Settings runningSettings(const Options& opt) {
    platform::Settings s = opt.fileSettings;
    for (int d = 0; d < 2; d++) platform::copyString(s.fd[d], sizeof s.fd[d], opt.diskPath[d]);
    platform::copyString(s.hd0, sizeof s.hd0, opt.hdfPath);
    s.cpu = opt.cpu;
    s.clockMHz = opt.clockMHz;
    s.ramMB = opt.ramMB;
    s.highMemMB = opt.highMemMB;
    if (!(s.localMemMB < 0 && opt.localMemMB == 128)) s.localMemMB = opt.localMemMB;
    s.maxSpeed = opt.maxSpeed;
    s.speed060 = opt.speed060;
    s.maxSpeedLimit = opt.maxSpeedLimit;
    s.busSyncSprite = opt.busSyncSprite ? 1 : 0;
    s.cutFc2Pin = opt.cutFc2Pin ? 1 : 0;
    s.internalScsi = opt.internalScsi;
    s.osd = opt.osd;
    s.videoScale = opt.videoScale;
    s.scaleUp = opt.scaleUp;
    s.scaleDown = opt.scaleDown;
    s.videoFilter = opt.videoFilter;
    s.arcadeGlow = opt.arcadeGlow;
    s.fixSramMemsize = opt.fixSramMemorySize;
    platform::copyString(s.sramBoot, sizeof s.sramBoot, opt.sramBoot);
    s.bootWarn = opt.bootWarn ? 1 : 0;
    s.scsiEx = opt.scsiEx;
    platform::copyString(s.scsiExRom, sizeof s.scsiExRom, opt.scsiExRom);
    for (int id = 0; id < 7; id++) platform::copyString(s.sc[id], sizeof s.sc[id], opt.sc[id]);
    platform::copyString(s.cd, sizeof s.cd, opt.cd);
    s.cdId = opt.cdId;
    s.fpu030 = opt.fpu030;
    s.cpu32Core = opt.cpu32Core;
    platform::copyString(s.cpu060Wait, sizeof s.cpu060Wait, opt.cpu060Wait);
    s.fpuBoard = opt.fpuBoard;
    s.mercury = opt.mercury;
    platform::copyString(s.mercuryRhythm, sizeof s.mercuryRhythm, opt.mercuryRhythm);
    s.neptune = opt.neptune;
    s.spriteRam = opt.spriteRam;
    s.stereo = opt.stereo;
    s.stereoSwap = opt.stereoSwap;
    for (int i = 0; i < 2; i++) s.joy[i] = opt.joy[i];
    for (int i = 0; i < 2; i++) platform::copyString(s.joyMap[i], sizeof s.joyMap[i], opt.joyMap[i]);
    s.cyberSwap = opt.cyberSwap;
    s.cursorNumpad = opt.cursorNumpad;
    s.joyMenuOk = opt.joyMenuOk;
    s.cyberInvertY = opt.cyberInvertY;
    s.cyberUsbDeadzone = opt.cyberUsbDeadzone;
    platform::copyString(s.neptuneMac, sizeof s.neptuneMac, opt.neptuneMac);
    platform::copyString(s.neptuneLink, sizeof s.neptuneLink, opt.neptuneLink);
    platform::copyString(s.rs232c, sizeof s.rs232c, opt.rs232c);
    platform::copyString(s.fuk, sizeof s.fuk, opt.fuk);
    s.fukLead = opt.fukLead;
    s.midi = opt.midi;
    platform::copyString(s.midiSf2, sizeof s.midiSf2, opt.midiSf2);
    s.midiVoices = opt.midiVoices;
    for (int i = 0; i < platform::Settings::VOLUMES; i++) s.volume[i] = opt.volume[i];
    s.midiOut = opt.midiOut;
    platform::copyString(s.midiMt32Ctrl, sizeof s.midiMt32Ctrl, opt.midiMt32Ctrl);
    platform::copyString(s.midiMt32Pcm, sizeof s.midiMt32Pcm, opt.midiMt32Pcm);
    platform::copyString(s.midiSc55, sizeof s.midiSc55, opt.midiSc55);
    platform::copyString(s.midiHostPort, sizeof s.midiHostPort, opt.midiHostPort);
    s.midiHostDelay = opt.midiDelay;
    s.midiUartFamily = opt.midiUartFamily;
    // コマンドラインで今のディレクトリから渡したもの (-0、-h、--sc、--cd など) は絶対パスにする。相対パスの値は
    // メニューで選んだ --image-dir からのパスとみなすため (cfgValue())
    for (int d = 0; d < 2; d++) absolutePath(s.fd[d], sizeof s.fd[d]);
    absolutePath(s.hd0, sizeof s.hd0);
    absolutePath(s.scsiExRom, sizeof s.scsiExRom);
    for (int id = 0; id < 7; id++) absolutePath(s.sc[id], sizeof s.sc[id]);
    absolutePath(s.cd, sizeof s.cd);
    // ファイル名は設定ファイルに書く形にそろえる (メニューが設定ファイルの値と比べて「*」を付けるため)
    return settingsForFile(opt, s);
}

// すぐに反映する項目。メニューはいまの値を出し (Menu::open())、Save settings はその値を書く
bool isLiveSettingKey(const char* key) {
    static const char* const kLive[] = {"fd0",       "fd1",        "osd",      "osd_bars",   "usb_audio",  "video_scale",
                                        "video_filter", "arcade_crt_glow", "scale_up", "scale_down", "cyber_swap", "cyber_invert_y",
                                        "cursor_numpad", "joy_menu_ok"};
    for (const char* k : kLive)
        if (strcmp(k, key) == 0) return true;
    return strncmp(key, "vol_", 4) == 0;
}

void copySetting(platform::Settings& to, const platform::Settings& from, const platform::SettingKey& k) {
    const size_t size = k.kind == platform::SettingKey::PATH ? (size_t)platform::Settings::PATH_SIZE : sizeof(int);
    memcpy((char*)&to + k.offset, (const char*)&from + k.offset, size);
}

// コマンドラインを読む前と後に呼び、違う項目を「コマンドラインで変えた」とみなす (rememberCommandLine())。
// メニューの Restart は、相対パスを設定ファイルのディレクトリからとして読む。コマンドラインで今のディレクトリから
// 渡したものは、絶対パスにしておく
platform::Settings settingsWithFullPaths(Options& opt) {
    for (char* p : {opt.mercuryRhythm, opt.midiSf2, opt.midiMt32Ctrl, opt.midiMt32Pcm, opt.midiSc55})
        absolutePath(p, sizeof opt.midiSf2);
    return runningSettings(opt);
}

// コマンドラインを読み終えたときに呼ぶ。before は、読む前の settingsWithFullPaths()。
// 動いている値は、コマンドラインの指定がなくても設定ファイルの値と違うことがある (相対パスは絶対パスになり、cpu=68030 の
// clock= は使わない)。それをコマンドラインの指定と取り違えないよう、設定ファイルの値とは比べない
void rememberCommandLine(Options& opt, const platform::Settings& before) {
    const platform::Settings now = settingsWithFullPaths(opt);
    // CPU を替えたときは、clock= を使うかどうかも変わるので、動いているクロックを引き継ぐ
    const bool cpuGiven = now.cpu != before.cpu;
    opt.menuSettings = opt.fileSettings;
    for (int i = 0; i < platform::kSettingKeyCount; i++) {
        const platform::SettingKey& k = platform::kSettingKeys[i];
        const bool clock = cpuGiven && strcmp(k.key, "clock") == 0 && !platform::sameSetting(now, opt.fileSettings, k);
        opt.fromCommandLine[i] = !isLiveSettingKey(k.key) && (clock || !platform::sameSetting(now, before, k));
        if (opt.fromCommandLine[i]) copySetting(opt.menuSettings, now, k);
    }
    opt.commandLine = opt.menuSettings;
}

// メニューに「保存してある (次に起動したときの) 設定」として渡す値。設定ファイルの値に、コマンドラインと、
// メニューで Restart した値を重ねる
platform::Settings menuSavedSettings(const Options& opt) {
    platform::Settings s = opt.fileSettings;
    for (int i = 0; i < platform::kSettingKeyCount; i++) {
        const platform::SettingKey& k = platform::kSettingKeys[i];
        if (!isLiveSettingKey(k.key)) copySetting(s, opt.menuSettings, k);
    }
    return s;
}

// 設定ファイルを読み、Options と opt.fileSettings に入れる。読めなければ false。
// --profile があれば、そのファイルを設定ファイルの共通の項目に重ねて読む (platform/boot_profile.h)
bool readConfigFile(Options& opt) {
    size_t size = 0;
    uint8_t* data = loadWhole(opt.config, size);
    if (!data) {
        fprintf(stderr, "--config: cannot read %s\n", opt.config);
        return false;
    }
    platform::ConfigText text, prof;
    text.load((const char*)data, size);
    free(data);
    if (opt.profile[0]) {
        char name[64], dir[1024];
        if (!platform::profileFileName(opt.profile, name, sizeof name)) {
            fprintf(stderr, "--profile: %s: use letters, digits, - and _ (up to %d)\n", opt.profile,
                    platform::PROFILE_NAME_MAX);
            return false;
        }
        dirName(opt.config, dir, sizeof dir);
        if ((size_t)snprintf(opt.profilePath, sizeof opt.profilePath, "%s/%s", dir, name) >= sizeof opt.profilePath) {
            fprintf(stderr, "--profile: the path is too long\n");
            return false;
        }
        data = loadWhole(opt.profilePath, size);
        if (!data) {
            fprintf(stderr, "--profile: cannot read %s\n", opt.profilePath);
            return false;
        }
        prof.load((const char*)data, size);
        free(data);
    }
    platform::Settings s;
    platform::readProfileSettings(
        text, opt.profile[0] ? &prof : nullptr, s, true,
        // net_token の値は出さない (ベアメタル版と同じ。platform/setting_warning.h)
        [&](bool fromProfile, const char* key, const char* value, platform::SettingResult r) {
            if (strcmp(key, "sram") == 0 || strcmp(key, "sram_dir") == 0) opt.sramSettingBad = true;
            char msg[384];
            platform::formatSettingWarning(msg, sizeof msg, key, value, r);
            fprintf(stderr, "%s: %s\n", fromProfile ? opt.profilePath : opt.config, msg);
        },
        [&](bool fromProfile, const char* line) {
            char word[16] = {0}; // = を書き忘れた「sram one.dat」も、使えない指定として扱う
            sscanf(line, "%15s", word);
            if (strcmp(word, "sram") == 0 || strcmp(word, "sram_dir") == 0) opt.sramSettingBad = true;
            char msg[384];
            platform::formatIgnoredLine(msg, sizeof msg, line);
            fprintf(stderr, "%s: %s\n", fromProfile ? opt.profilePath : opt.config, msg);
        },
        hostDefaultSettings());
    // 空の sram= と sram_dir= を「指定なし」と読むと、ほかの保存先の SRAM を書き換えるので、使えない指定とする
    for (const platform::ConfigText* t : {&text, &prof})
        t->forEach(
            [&](const platform::ConfigText::Entry& e) {
                if (e.value[0] || (strcmp(e.key, "sram") != 0 && strcmp(e.key, "sram_dir") != 0)) return;
                opt.sramSettingBad = true;
                fprintf(stderr, "%s: %s= is empty\n", t == &prof ? opt.profilePath : opt.config, e.key);
            },
            [](const char*) {});
    // autotype= (起動したあとに打つ文字列)。コマンドラインの --type / --type-after のほうが勝つ (あとで読む)
    if (s.autotype[0]) {
        platform::unescapeTyped(s.autotype, strlen(s.autotype), opt.typeText, sizeof opt.typeText);
        opt.typeAfter = (long)s.autotypeWait * 55;
    }
    if (!x68k::Config().setCpu(s.cpu)) {
        fprintf(stderr, "%s: cpu=%d: this build has no 68030 / 68060; using 68000\n",
                opt.profile[0] ? opt.profilePath : opt.config, s.cpu);
        s.cpu = 68000;
    }
    // モニタの枠 (video_filter= の cz-600de / cz-600db) はベアメタル版だけ。設定は残し (保存しても消さない)、使わない
    if (const char* bz = platform::videoBezelName(s.videoFilter))
        fprintf(stderr, "%s: video_filter=%s: the bezel is not supported by the host version; ignored\n",
                opt.profile[0] ? opt.profilePath : opt.config, bz);
    applySettings(s, opt);
    // ファイル名は Options と同じ形 (設定ファイルのディレクトリから) にしておく (メニューの値と比べるため)
    for (int d = 0; d < 2; d++) platform::copyString(s.fd[d], sizeof s.fd[d], opt.diskPath[d]);
    platform::copyString(s.hd0, sizeof s.hd0, opt.hdfPath);
    platform::copyString(s.scsiExRom, sizeof s.scsiExRom, opt.scsiExRom);
    for (int id = 0; id < 7; id++) platform::copyString(s.sc[id], sizeof s.sc[id], opt.sc[id]);
    platform::copyString(s.cd, sizeof s.cd, opt.cd);
    opt.fileSettings = s;
    return true;
}

// X68000 の画面 (w x h) を kMenuWidth x kMenuHeight に引き伸ばし、メニューを重ねる
// cgrom は日本語のファイル名の字に使う (なければ nullptr)
void composeMenu(const uint32_t* screen, int w, int h, uint32_t* out, const platform::Menu& menu, const uint8_t* cgrom,
                 size_t cgromSize) {
    static platform::MenuGlyphCache glyphs;
    static platform::MenuPainter painter;
    static platform::Menu::View view;
    if (!glyphs.ready()) glyphs.init(malloc(platform::MenuGlyphCache::BYTES));
    for (int y = 0; y < kMenuHeight; y++) {
        uint32_t* row = out + (size_t)y * kMenuWidth;
        if (w <= 0 || h <= 0) {
            memset(row, 0, (size_t)kMenuWidth * 4);
            continue;
        }
        const uint32_t* src = screen + (size_t)(y * h / kMenuHeight) * x68k::Renderer::MAX_WIDTH;
        for (int x = 0; x < kMenuWidth; x++) row[x] = src[x * w / kMenuWidth];
    }
    glyphs.setCgrom(cgrom, cgromSize);
    menu.buildView(view);
    painter.setLook(platform::menuLookFor(kMenuWidth, kMenuHeight, glyphs.ready()));
    painter.draw(out, kMenuWidth, kMenuWidth, kMenuHeight, view, &glyphs, 0, cgrom, cgromSize);
}

// --pad-press: 仮想のゲームパッドのボタンを、決めた回に押す (SDL 2.0.14 から)
class PadScript {
public:
    explicit PadScript(const char* list) : next_(list) {
        if (!next_) return;
#if SDL_VERSION_ATLEAST(2, 0, 14)
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        const int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
        if (index >= 0) pad_ = SDL_JoystickOpen(index);
#endif
        if (pad_) scriptClock.start();
        else printf("--pad-press: no virtual gamepad\n");
    }
    ~PadScript() {
        if (pad_) SDL_JoystickClose(pad_);
        scriptClock.on = false;
    }
    PadScript(const PadScript&) = delete;
    PadScript& operator=(const PadScript&) = delete;
    // 毎回、入力を読む前に呼ぶ
    void step(long frame) {
        scriptClock.ms += 18;
        while (pad_ && next_ && *next_) {
            char* end = nullptr;
            const long at = strtol(next_, &end, 10);
            if (end == next_ || *end != ':') {
                printf("--pad-press: bad list: %s\n", next_);
                next_ = nullptr;
                return;
            }
            if (frame < at) return;
            const char* p = end + 1;
            const size_t len = strcspn(p, ",");
            const std::string names = "+" + std::string(p, len) + "+";
            static const struct {
                const char* name;
                int button;
            } kButtons[] = {{"+back+", SDL_CONTROLLER_BUTTON_BACK}, {"+start+", SDL_CONTROLLER_BUTTON_START}, {"+a+", SDL_CONTROLLER_BUTTON_A}, {"+up+", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"+down+", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
                          {"+left+", SDL_CONTROLLER_BUTTON_DPAD_LEFT}, {"+right+", SDL_CONTROLLER_BUTTON_DPAD_RIGHT}, {"+b+", SDL_CONTROLLER_BUTTON_B}, {"+x+", SDL_CONTROLLER_BUTTON_X}, {"+y+", SDL_CONTROLLER_BUTTON_Y},
                          {"+l+", SDL_CONTROLLER_BUTTON_LEFTSHOULDER}, {"+r+", SDL_CONTROLLER_BUTTON_RIGHTSHOULDER}};
#if SDL_VERSION_ATLEAST(2, 0, 14)
            for (const auto& b : kButtons) SDL_JoystickSetVirtualButton(pad_, b.button, names.find(b.name) != std::string::npos);
#endif
            next_ = p + len + (p[len] == ',');
        }
    }

private:
    const char* next_;
    SDL_Joystick* pad_ = nullptr;
};

// --press: 決めた回から、キーを 2 回に 1 つずつ押して離す (試験用)
class PressScript {
public:
    PressScript(const char* list, long after) : after_(after) {
        static char buf[4096 * 8]; // 長い並びも試験に使う
        snprintf(buf, sizeof buf, "%s", list);
        for (char* tok = strtok(buf, ","); tok && count_ < (int)(sizeof keys_ / sizeof keys_[0]); tok = strtok(nullptr, ",")) {
            static const struct {
                const char* name;
                uint8_t usage;
            } kNames[] = {
                {"menu", platform::menu_key::SCROLL_LOCK}, {"f12", platform::menu_key::F12},
                {"up", platform::menu_key::UP},            {"down", platform::menu_key::DOWN},
                {"left", platform::menu_key::LEFT},        {"right", platform::menu_key::RIGHT},
                {"enter", platform::menu_key::ENTER},      {"esc", platform::menu_key::ESC},
                {"home", platform::menu_key::HOME},        {"end", platform::menu_key::END},
                {"pgup", platform::menu_key::PAGE_UP},     {"pgdn", platform::menu_key::PAGE_DOWN},
            };
            int u = -1;
            const bool shift = strncmp(tok, "shift+", 6) == 0;
            if (shift) tok += 6;
            const bool alt = !shift && strncmp(tok, "alt+", 4) == 0;
            if (alt) tok += 4;
            for (const auto& n : kNames)
                if (!strcmp(tok, n.name)) u = n.usage;
            if (u < 0) u = (int)strtol(tok, nullptr, 16);
            if (u > 0 && u < 256) keys_[count_++] = (uint16_t)(u | (shift ? SHIFT : 0) | (alt ? ALT : 0));
            else fprintf(stderr, "--press: unknown key: %s\n", tok);
        }
    }
    void step(long frame, HostInput& input) {
        const long i = frame - after_;
        if (i < 0 || i >= 2L * count_) return;
        const uint16_t k = keys_[i / 2];
        const bool down = (i & 1) == 0;
        if ((k & SHIFT) && down) input.key(SDL_SCANCODE_LSHIFT, true);
        if ((k & ALT) && down) input.key(SDL_SCANCODE_LALT, true);
        input.key((uint8_t)k, down);
        if ((k & SHIFT) && !down) input.key(SDL_SCANCODE_LSHIFT, false);
        if ((k & ALT) && !down) input.key(SDL_SCANCODE_LALT, false);
    }

private:
    long after_;
    static constexpr uint16_t SHIFT = 0x100, ALT = 0x200;
    uint16_t keys_[4096];
    int count_ = 0;
};

struct ScsiUnit {
    x68k::HardDiskImage image;
    uint8_t* data = nullptr;
    size_t size = 0;
    const char* path = nullptr;
    bool cdrom = false;
    x68k::CdToc* toc = nullptr; // CD-ROM のトラックの並び (CUE シートのとき。ISO なら nullptr)
};

// CD-ROM のイメージを読む。path が .cue なら CUE シートで、そこに書かれたファイル (BIN、WAV) を CUE シートと同じ
// ディレクトリから読み、順につなげて 1 つのイメージにする (toc にトラックの並び、blockSize は 1)。
// それ以外は ISO (toc は nullptr、blockSize は 2048)。読めなければ false (err に理由)
bool loadCdImage(const char* path, uint8_t*& data, size_t& size, x68k::CdToc*& toc, uint32_t& blockSize, std::string& err) {
    data = nullptr;
    size = 0;
    toc = nullptr;
    blockSize = 2048;
    const size_t n = strlen(path);
    if (n < 4 || strcasecmp(path + n - 4, ".cue") != 0) {
        data = loadWhole(path, size);
        if (!data) err = "cannot read the file";
        return data != nullptr;
    }
    size_t textSize = 0;
    uint8_t* text = loadWhole(path, textSize);
    if (!text) {
        err = "cannot read the file";
        return false;
    }
    std::unique_ptr<platform::CueSheet> cue(new platform::CueSheet);
    std::vector<uint8_t*> parts;
    std::vector<size_t> sizes;
    uint64_t base[platform::CueSheet::MAX_FILES], bytes[platform::CueSheet::MAX_FILES];
    bool ok = cue->parse((const char*)text, textSize);
    if (!ok) err = cue->error();
    char dir[1100];
    dirName(path, dir, sizeof dir);
    uint64_t total = 0;
    for (int i = 0; ok && i < cue->fileCount(); i++) {
        char name[512], file[1700];
        ok = cue->fileName(i, name, sizeof name);
        if (!ok) {
            err = "a FILE name is too long";
            break;
        }
        if (isAbsolutePath(name)) snprintf(file, sizeof file, "%s", name);
        else snprintf(file, sizeof file, "%s/%s", dir, name);
        size_t partSize = 0;
        uint8_t* part = loadWhole(file, partSize);
        if (!part) {
            err = std::string("cannot read ") + file;
            ok = false;
            break;
        }
        parts.push_back(part);
        sizes.push_back(partSize);
        uint32_t offset = 0;
        uint64_t len = partSize;
        if (cue->fileType(i) == platform::CueSheet::WAVE) {
            const char* why = nullptr;
            ok = platform::wavData(part, partSize < 4096 ? partSize : 4096, partSize, offset, len, why);
            if (!ok) err = std::string(file) + ": " + why;
        }
        base[i] = total + offset;
        bytes[i] = len;
        total += partSize;
    }
    toc = new x68k::CdToc;
    if (ok && !cue->layout(base, bytes, *toc)) {
        err = cue->error();
        ok = false;
    }
    free(text); // CueSheet はファイルの名前を text の中に指しているので、使い終わってから
    if (ok && parts.size() == 1) { // ファイルが 1 つなら、そのまま使う
        data = parts[0];
        parts.clear();
    } else if (ok) {
        data = (uint8_t*)malloc((size_t)total);
        size_t at = 0;
        for (size_t i = 0; data && i < parts.size(); i++) {
            memcpy(data + at, parts[i], sizes[i]);
            at += sizes[i];
        }
        if (!data) {
            err = "out of memory";
            ok = false;
        }
    }
    for (uint8_t* p : parts) free(p);
    if (!ok) {
        delete toc;
        toc = nullptr;
        return false;
    }
    size = (size_t)total;
    blockSize = 1;
    return true;
}

// メニューから頼まれたことをする (ホスト版)
// ステートのファイルの操作 (platform/state_files.h)
struct HostStateFs {
    bool full = false; // 直前の write() が空き不足で失敗した
    platform::FsResult exists(const char* path) {
        struct stat st;
        if (stat(path, &st) != 0) return errno == ENOENT ? platform::FsResult::NO_FILE : platform::FsResult::ERROR;
        return S_ISDIR(st.st_mode) ? platform::FsResult::ERROR : platform::FsResult::OK;
    }
    platform::FsResult write(const char* path, const void* data, unsigned size) {
        errno = 0;
        const bool ok = saveFile(path, (const uint8_t*)data, size);
        full = !ok && errno == ENOSPC;
        return ok ? platform::FsResult::OK : platform::FsResult::ERROR;
    }
    platform::FsResult remove(const char* path) {
        const platform::FsResult r = exists(path);
        if (r != platform::FsResult::OK) return r;
        return unlink(path) == 0 ? platform::FsResult::OK : platform::FsResult::ERROR;
    }
    platform::FsResult rename(const char* from, const char* to) {
        if (exists(to) != platform::FsResult::NO_FILE) return platform::FsResult::ERROR; // FatFs と同じく上書きしない
        if (::rename(from, to) != 0) return platform::FsResult::ERROR;
        // 名前は変わったが、電源を切っても残るか分からなければ ERROR (platform/state_files.h が確かめ直し、最後なら UNKNOWN にする)
        return syncDirOf(to) ? platform::FsResult::OK : platform::FsResult::ERROR;
    }
    bool noRoom() const { return full; }
    platform::FsResult sameData(const char*, const char*) { return platform::FsResult::NO_FILE; } // 名前の変更は OS に任せる
    bool roomWithout(const char* bak, unsigned size) {
        if (!full) return false;
        struct stat st;
        std::error_code ec;
        const std::filesystem::space_info room = std::filesystem::space(std::filesystem::path(bak).parent_path(), ec);
        return !ec && stat(bak, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)room.available + (uint64_t)st.st_size >= size;
    }
};

class HostMenu : public platform::MenuHost, public platform::MixerControl {
public:
    HostMenu(Options& opt, x68k::Machine& m, Disk* disks, ScsiUnit* units) : opt_(opt), m_(m), disks_(disks), units_(units) {}

    platform::MenuLayout menuLayout() const override { return platform::MENU_LAYOUT_PAGES; }
    platform::MenuGuide menuGuide() const override { return input ? input->guide() : platform::MENU_GUIDE_KEYBOARD; }
    const HostInput* input = nullptr; // 操作の案内に使う

    // --image-dir の下のフォルダ dir にあるイメージとフォルダ (メニューの一覧を開いたときと、フォルダを出入りしたときだけ)
    bool listFiles(platform::MenuFileKind kind, const char* dir, platform::MenuFileList& list) override {
        char path[1100];
        snprintf(path, sizeof path, "%s/%s", opt_.imageDir, dir);
        DIR* d = opendir(path);
        if (!d) return false;
        while (struct dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            char full[1400];
            snprintf(full, sizeof full, "%s/%s", path, e->d_name);
            struct stat st;
            if (stat(full, &st) != 0) continue; // 先のないシンボリックリンクなど
            if (!platform::menuAddEntry(list, kind, e->d_name, S_ISDIR(st.st_mode), false)) break;
        }
        closedir(d);
        return true;
    }
    const char* imageRootName() override {
        snprintf(rootName_, sizeof rootName_, "%s%s", opt_.imageDir, strcmp(opt_.imageDir, "/") == 0 ? "" : "/");
        return rootName_;
    }
    // 絶対パスの --image-dir/ で始まるパスは、その後ろ。ほかの相対パスは --image-dir からとみなす
    // (メニューの値と diskName() は --image-dir からの相対パス。--image-dir の既定は設定ファイルのディレクトリ)。
    // 相対パスの --image-dir は、同じ名前の下のフォルダと見分けられないので、取り除かない
    // --image-dir と設定ファイルは絶対パスにしてあるので、相対パスの値はメニューで選んだもの (--image-dir から)、
    // 絶対パスの値は設定ファイルかコマンドラインのもの
    bool toListPath(const char* value, char* out, size_t size) override {
        if (!isAbsolutePath(value)) {
            platform::copyString(out, size, value);
            return true;
        }
        // 設定ファイルの値に . や .. があっても、畳んでから根と比べる
        char abs[1100];
        snprintf(abs, sizeof abs, "%s", value);
        absolutePath(abs, sizeof abs);
        const char* p = underDir(abs, opt_.imageDir);
        if (p == nullptr) return false;
        platform::copyString(out, size, p);
        return true;
    }
    bool insertDisk(int drive, const char* name, platform::MenuText& msg) override {
        char path[1100] = {0};
        if (name[0]) snprintf(path, sizeof path, "%s/%s", opt_.imageDir, name);
        // 読めるかを先に確かめる (読めなければ入っているディスクはそのまま)
        Disk next;
        if (name[0] && !loadDisk(next, path, opt_.readOnly)) {
            msg.add("cannot load ").add(name);
            return false;
        }
        unloadDisk(m_, drive, disks_[drive], opt_.writeBack);
        opt_.diskPath[drive][0] = 0;
        if (name[0]) {
            // Disk の image はデータを指しているので、読んだものを入れ直す
            next.image.unload();
            free(next.data);
            next.data = nullptr;
            if (!loadDisk(disks_[drive], path, opt_.readOnly)) {
                msg.add("cannot load ").add(name);
                return false;
            }
            m_.insertDisk(drive, &disks_[drive].image, true); // 設定メニュー: 少しあとに入れ、割り込みを立てる (#515)
            snprintf(opt_.diskPath[drive], sizeof opt_.diskPath[drive], "%s", path);
        }
        printf("menu: fd%d: %s\n", drive, name[0] ? path : "ejected");
        return true;
    }
    // --image-dir の中のイメージは、--image-dir からの相対パス (メニューの一覧と同じ。Settings の 128 バイトに
    // --image-dir の分まで入れて切れないように)。ほかは opt_.diskPath のまま
    // --image-dir の外の相対パス (-0 で今のディレクトリから渡したものなど) は絶対パスにして、メニューの値と見分ける
    bool diskEjected(int drive) override { return m_.fdc().softEjected(drive); }
    const char* diskName(int drive) override {
        snprintf(diskAbs_[drive], sizeof diskAbs_[drive], "%s", opt_.diskPath[drive]);
        absolutePath(diskAbs_[drive], sizeof diskAbs_[drive]);
        if (const char* r = underDir(diskAbs_[drive], opt_.imageDir)) return r;
        return diskAbs_[drive];
    }
    // CD-ROM 装置の媒体を、動かしたまま入れ替える (name が空なら取り出す)。装置がなければ 0 (次の起動から)
    int changeCd(const char* name, platform::MenuText& msg) override {
        x68k::CdDrive* drive = m_.cdDrive();
        if (!drive) return 0;
        ScsiUnit& u = units_[drive->id()];
        char path[1100] = {0};
        uint8_t* data = nullptr;
        size_t size = 0;
        x68k::CdToc* toc = nullptr;
        uint32_t blockSize = 2048;
        if (name[0]) {
            // 読めなければ、入っている媒体はそのまま
            snprintf(path, sizeof path, "%s/%s", opt_.imageDir, name);
            std::string err;
            if (!loadCdImage(path, data, size, toc, blockSize, err)) {
                msg.add("cannot load ").add(name);
                fprintf(stderr, "menu: CD-ROM: %s: %s\n", path, err.c_str());
                return -1;
            }
        }
        const bool prevented = drive->prevented();
        m_.changeCd(nullptr); // 前のイメージを外してから解放する
        u.image.unload();
        free(u.data);
        delete u.toc;
        u.data = data;
        u.size = size;
        u.toc = toc;
        u.cdrom = true;
        if (data && !u.image.load(data, size, blockSize, true)) {
            free(u.data);
            delete u.toc;
            u.data = nullptr;
            u.toc = nullptr;
            platform::menuCdEmptyText(msg, name);
            opt_.cd[0] = 0;
            return -2; // 前の媒体は外した: 装置は空
        }
        if (data) m_.changeCd(&u.image, u.toc);
        snprintf(opt_.cd, sizeof opt_.cd, "%s", path);
        u.path = opt_.cd;
        printf("menu: CD-ROM: %s%s\n", name[0] ? path : "ejected", prevented ? " (was locked by the X68000)" : "");
        // X68000 が取り出しを禁止していた (PREVENT ALLOW MEDIUM REMOVAL) ことを、メニューに出す
        if (prevented) platform::menuCdChangedText(msg, name[0] != 0, true);
        return 1;
    }
    // メニューでリセットしたか、ステートを読んだ (stereo=sbs で、前の目の絵を捨てる。閉じたときに下ろす)
    bool machineChanged = false;
    uint64_t padSaveBase = 0; // 動かし始めたか、リセットしたか、ステートを読んだときの totalCycles() (platform::padSaveReady())
    void resetMachine() override {
        m_.powerOn();
        padSaveBase = m_.totalCycles();
        if (m_.neptune()) hostEtherDropConnections(m_.neptune()->link()); // NAT の古い接続を捨てる
        machineChanged = true;
        printf("menu: reset\n");
    }
    // ステートのファイルの名前 (platform/state_files.h)
    struct StatePaths {
        std::string path, tmp, bak, swp;
        platform::StateFileNames names() const { return {path.c_str(), tmp.c_str(), bak.c_str(), swp.c_str()}; }
    };
    StatePaths statePaths(int slot) const {
        const std::string s = std::string(opt_.stateDir) + "/state" + std::to_string(slot);
        return {s + ".p68", s + ".new", s + ".bak", s + ".swp"};
    }
    platform::StateSave saveStateSlot(int slot) {
        platform::StateSave out;
        const StatePaths p = statePaths(slot);
        if (m_.fuk()) {
            out.result = platform::StateSave::FUK;
            fprintf(stderr, "menu: cannot save %s: FUK in use\n", p.path.c_str());
            return out;
        }
        const uint64_t t0 = SDL_GetPerformanceCounter();
        const size_t cap = x68k::stateSize(m_);
        uint8_t* buf = (uint8_t*)malloc(cap);
        size_t n = 0;
        if (buf && x68k::saveState(m_, buf, cap, n)) {
            HostStateFs fs;
            platform::saveStateFile(fs, p.names(), buf, (unsigned)n, out);
        } else {
            out.result = platform::StateSave::NO_MEMORY;
        }
        free(buf);
        if (out.result == platform::StateSave::OK)
            printf("menu: state saved to %s (%zu bytes, %.1f ms)\n", p.path.c_str(), n,
                   (double)(SDL_GetPerformanceCounter() - t0) * 1000 / (double)SDL_GetPerformanceFrequency());
        else fprintf(stderr, "menu: cannot save %s%s\n", p.path.c_str(), out.noBackup ? "; backup removed" : "");
        return out;
    }
    bool saveState(int slot, platform::MenuText& msg) override {
        const platform::StateSave r = saveStateSlot(slot);
        platform::stateSaveText(r, slot, msg);
        return r.result == platform::StateSave::OK;
    }
    unsigned stateFiles(int slot) override {
        HostStateFs fs;
        return platform::stateFilesPresent(fs, statePaths(slot).names());
    }
    bool swapState(int slot, platform::MenuText& msg) override {
        HostStateFs fs;
        bool linked = false;
        const platform::FsResult r = platform::swapStateFile(fs, statePaths(slot).names(), linked);
        platform::stateSwapText(r, linked, slot, msg);
        printf("menu: %s\n", msg.str());
        return r == platform::FsResult::OK;
    }
    bool loadState(int slot, platform::MenuText& msg) override {
        char path[1100];
        statePath(slot, path, sizeof path);
        size_t size = 0;
        uint8_t* data = loadWhole(path, size);
        if (!data) {
            // 保存か、控えとの入れ替えの途中で止まった (platform/state_files.h)
            HostStateFs fs;
            const StatePaths p = statePaths(slot);
            for (const std::string* f : {&p.tmp, &p.swp})
                if (!data && fs.exists(p.path.c_str()) == platform::FsResult::NO_FILE && fs.exists(f->c_str()) == platform::FsResult::OK)
                    data = loadWhole(f->c_str(), size);
        }
        if (!data) {
            msg.add("no state ").add((long)slot);
            return false;
        }
        // 読めると分かってから、Undo last load の分を替える (読めなければ、前の分を残す)
        const char* err = nullptr;
        const bool good = x68k::checkState(m_, data, size, err);
        if (good) {
            std::vector<uint8_t>().swap(loadUndo_); // 新しい分のために、先に空ける
            loadUndo_ = snapshot();
            undoMissed = loadUndo_.empty();
        }
        const bool ok = applyState(good, err, data, size, path, slot, msg);
        free(data);
        return ok;
    }
    bool stateTime(int slot, platform::MenuTime& t) override {
        struct stat st;
        struct tm tm;
        if (stat(statePaths(slot).path.c_str(), &st) != 0) return false;
        const time_t saved = st.st_mtime;
#ifdef _WIN32
        if (localtime_s(&tm, &saved) != 0) return false;
#else
        if (!localtime_r(&saved, &tm)) return false;
#endif
        t = {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min};
        return true;
    }
    // --press のキーは 1 回の更新ごとに押すので、時刻では待たない
    uint64_t clockMs() override { return opt_.press[0] ? 0 : inputClockMs(); }
    bool hasLoadUndo() override { return !loadUndo_.empty(); }
    bool undoLoad(platform::MenuText& msg) override {
        if (loadUndo_.empty()) {
            msg.add("no load to undo");
            return false;
        }
        const char* err = nullptr;
        const bool good = x68k::checkState(m_, loadUndo_.data(), loadUndo_.size(), err);
        std::vector<uint8_t> now;
        if (good) now = snapshot();
        if (!applyState(good, err, loadUndo_.data(), loadUndo_.size(), "memory (undo last load)", -1, msg)) return false;
        loadUndo_.swap(now); // もう一度選べば、戻す前に戻る
        return true;
    }
    // 今の X68000 のステート (作れないか、メモリが足りなければ空)
    std::vector<uint8_t> snapshot() {
        std::vector<uint8_t> v;
        if (m_.fuk()) return v;
        try {
            v.resize(x68k::stateSize(m_));
        } catch (const std::bad_alloc&) {
            fprintf(stderr, "menu: no memory for Undo last load\n");
            return v;
        }
        size_t n = 0;
        if (!x68k::saveState(m_, v.data(), v.size(), n)) n = 0;
        v.resize(n);
        return v;
    }
    std::vector<uint8_t> loadUndo_; // 最後に読み込む前の X68000
    bool undoMissed = false;        // 読み込めたが、loadUndo_ を作れなかった (閉じたあとに知らせる)
    // good と err は x68k::checkState() の結果。slot が負なら、読み込む前に戻す
    bool applyState(bool good, const char* err, const uint8_t* data, size_t size, const char* path, int slot, platform::MenuText& msg) {
        // 確かめて断っただけなら、X68000 は変わっていない (パッドの保存も禁止しない)
        const bool ok = good && x68k::loadCheckedState(m_, data, size, err);
        if (good) {
            machineChanged = true;
            padSaveBase = m_.totalCycles();
            if (m_.neptune()) hostEtherDropConnections(m_.neptune()->link()); // NAT の古い接続を捨てる
        }
        const bool scsiViewUnknown = ok && x68k::stateScsiViewUnknown(m_, data);
        if (!ok) {
            if (slot >= 0) msg.add("state ").add((long)slot).add(": ");
            msg.add(err ? err : "error");
            printf("menu: cannot load %s: %s\n", path, err ? err : "error");
            return false;
        }
        printf("menu: state loaded from %s\n", path);
        if (scsiViewUnknown) printf("menu: %s%s\n", x68k::STATE_SCSI_VIEW_NOTE, x68k::STATE_SCSI_VIEW_HINT);
        if (slot >= 0) msg.add("state ").add((long)slot).add(" loaded");
        else msg.add("load undone");
        return true;
    }
    bool saveSettings(const platform::Settings& s, platform::MenuText& msg) override {
        if (!writeSettingsFile(s, msg)) return false;
        settingsWritten(s);
        return true;
    }
    // s を保存したあと。メニューで替えて保存した項目は、もうコマンドラインの指定とみなさない
    void settingsWritten(const platform::Settings& s) {
        for (int i = 0; i < platform::kSettingKeyCount; i++)
            if (!platform::sameSetting(s, opt_.commandLine, platform::kSettingKeys[i])) opt_.fromCommandLine[i] = false;
        opt_.menuSettings = s;
    }
    // メニューの設定 s を、ファイルに書く値にする。コマンドラインで指定しただけの値は書かない (メニューで替えた値は書く)
    platform::Settings valuesToWrite(const platform::Settings& s) const {
        platform::Settings fileValues = settingsForFile(opt_, s);
        for (int i = 0; i < platform::kSettingKeyCount; i++) {
            const platform::SettingKey& k = platform::kSettingKeys[i];
            if (opt_.fromCommandLine[i] && platform::sameSetting(s, opt_.commandLine, k))
                copySetting(fileValues, opt_.fileSettings, k);
        }
        return fileValues;
    }
    // --config のファイルを text に読む。ないか空なら、空の text。あるのに読めなければ false (空のファイルとして書くと、
    // ほかの設定が消える)
    bool loadBaseConfig(platform::ConfigText& text) const {
        size_t size = 0;
        uint8_t* data = loadWhole(opt_.config, size);
        if (!data) {
            struct stat st;
            const int r = stat(opt_.config, &st);
            const bool missing = r != 0 && errno == ENOENT, empty = r == 0 && st.st_size == 0;
            if (!missing && !empty) return false;
        }
        const bool ok = text.load(data ? (const char*)data : "", data ? size : 0);
        free(data);
        return ok;
    }
    bool writeSettingsFile(const platform::Settings& s, platform::MenuText& msg) {
        if (!opt_.config[0]) {
            msg.add("no settings file (use --config)");
            return false;
        }
        // 知らない行と注釈を残すため、ファイルを読み直してから、変えた項目の行だけを書き換える。
        platform::ConfigText text;
        if (!loadBaseConfig(text)) {
            msg.add("cannot read the settings file");
            fprintf(stderr, "menu: cannot read %s; settings not saved\n", opt_.config);
            return false;
        }
        const platform::Settings fileValues = valuesToWrite(s);
        size_t size = 0;
        if (opt_.profile[0]) {
            // --profile のときは、共通の項目を --config に、そのほかを組み合わせのファイルに書く (platform/boot_profile.h)
            uint8_t* data = loadWhole(opt_.profilePath, size);
            if (!data) {
                msg.add("cannot read the profile");
                fprintf(stderr, "menu: cannot read %s; settings not saved\n", opt_.profilePath);
                return false;
            }
            platform::ConfigText prof;
            prof.load((const char*)data, size);
            free(data);
            bool changedBase = false, changedProfile = false;
            if (!platform::writeProfileSettings(text, prof, fileValues, opt_.fileSettings, changedBase, changedProfile,
                                               hostDefaultSettings()) ||
                (changedProfile && !saveFile(opt_.profilePath, (const uint8_t*)prof.data(), prof.size())) ||
                (changedBase && !saveFile(opt_.config, (const uint8_t*)text.data(), text.size()))) {
                msg.add("cannot write the settings file");
                return false;
            }
            opt_.fileSettings = fileValues;
            fileSettingsPaths(opt_, opt_.fileSettings);
            printf("menu: settings saved to %s%s%s\n", changedProfile ? opt_.profilePath : "",
                   changedProfile && changedBase ? " and " : "", changedBase ? opt_.config : "");
            msg.add("settings saved");
            return true;
        }
        if (!platform::writeSettings(text, fileValues, opt_.fileSettings) ||
            !saveFile(opt_.config, (const uint8_t*)text.data(), text.size())) {
            msg.add("cannot write the settings file");
            return false;
        }
        opt_.fileSettings = fileValues;
        fileSettingsPaths(opt_, opt_.fileSettings);
        printf("menu: settings saved to %s\n", opt_.config);
        msg.add("settings saved");
        return true;
    }
    // 「Save settings」の「Save as new」。動いている組み合わせ (なければ --config のファイル) の中身を写して、--config の
    // ディレクトリに pix68k-<name>.cfg を作り、それを動いている組み合わせにする (#696 のベアメタル版と同じ。手順は
    // platform/boot_profile.h の saveAsProfile())。profile.sel はないので、次の起動では --profile で選んでもらう
    bool canSaveProfile() const override { return opt_.config[0] != 0; }
    platform::ProfileFound findProfile(const char* name) override {
        char actual[platform::PROFILE_NAME_MAX + 1], path[1200];
        const platform::ProfileFound f = lookUpProfile(name, actual, path, sizeof path);
        platform::copyString(askedPath_, sizeof askedPath_, f == platform::ProfileFound::YES ? path : "");
        return f;
    }
    // 試験用: 環境変数 PIX68K_TEST_NEW_PROFILE=<時>=<ファイル名> の時 (ask: 「Replace?」に答えたとき、commit: 新しいファイルに名前を
    // 付ける直前) に、ほかのプログラムが --config のディレクトリにそのファイルを作ったことにする。あるファイルは変えない
    void testNewProfile(const char* when) const {
        const char* e = getenv("PIX68K_TEST_NEW_PROFILE");
        const size_t n = strlen(when);
        if (!e || strncmp(e, when, n) != 0 || e[n] != '=' || !e[n + 1]) return;
        char path[1200];
        if (!configPath(opt_.config, e + n + 1, path, sizeof path)) return;
        const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0) return;
        if (write(fd, "other", 5) != 5) perror(path);
        close(fd);
    }
    // 組み合わせ name を探し、ファイルの名前どおりの綴りを actual に、パスを path に入れる (なければ name のまま)。一覧
    // (ProfileList) と FAT は大文字と小文字を区別しないので、綴りの大文字と小文字だけが違うファイルも、同じ組み合わせとみなす。
    // --config のファイル自身になる名前 (pix68k-game.cfg の game。新しい組み合わせで置き換えると、もとの設定が消える)、
    // ファイルでないもの、リンク先のないシンボリックリンクは BLOCKED
    platform::ProfileFound lookUpProfile(const char* name, char (&actual)[platform::PROFILE_NAME_MAX + 1], char* path, size_t size) const {
        using platform::ProfileFound;
        using platform::profile_detail::equalNoCase;
        platform::copyString(actual, sizeof actual, name);
        if (!profilePathOf(name, path, size) || strlen(path) >= sizeof opt_.profilePath) return ProfileFound::BLOCKED;
        const char* base = opt_.config;
        for (const char* p = base; *p; p++) {
            if (*p == '/') base = p + 1;
#ifdef _WIN32
            if (*p == '\\') base = p + 1;
#endif
        }
        char found[platform::PROFILE_NAME_MAX + 1];
        if (platform::profileNameFromFile(base, found, sizeof found) && equalNoCase(found, name))
            return ProfileFound::BLOCKED;
        // 同じ綴りのファイルがあればそれ、なければ大文字と小文字だけが違うもの
        char dir[1024];
        dirName(opt_.config, dir, sizeof dir);
        if (DIR* d = opendir(dir)) {
            while (dirent* e = readdir(d)) {
                char other[1200];
                if (!platform::profileNameFromFile(e->d_name, found, sizeof found) || !equalNoCase(found, name)) continue;
                const bool exact = strcmp(found, name) == 0;
                if (!exact && strcmp(actual, name) != 0) continue; // 一覧と同じく、先に見つけたほう
                if (!profilePathOf(found, other, sizeof other) || !host::nameTaken(other)) continue;
                platform::copyString(actual, sizeof actual, found);
                if (exact) break;
            }
            closedir(d);
        }
        profilePathOf(actual, path, size);
        if (!host::nameTaken(path)) return ProfileFound::NO;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || host::sameFile(path, opt_.config)) return ProfileFound::BLOCKED;
        return ProfileFound::YES;
    }
    bool saveSettingsAs(const platform::Settings& s, const char* typed, const char* title, bool replace, platform::MenuText& msg) override {
        char name[platform::PROFILE_NAME_MAX + 1], path[1200], work[1300];
        if (replace) testNewProfile("ask");
        // どのファイルにも書かないうちに断る
        const platform::ProfileFound found = lookUpProfile(typed, name, path, sizeof path);
        if (found != platform::ProfileFound::NO && found != platform::ProfileFound::YES) {
            msg.add(platform::PROFILE_BLOCKED_TEXT);
            return false;
        }
        // 「Replace?」で尋ねたときのファイルでなければ置き換えない (大文字と小文字だけが違うファイルが、答えるまでの間にできたなど)。
        // メニューは名前のページに戻るので、もう一度 Save を選べば尋ね直す
        if (found == platform::ProfileFound::YES && replace && strcmp(path, askedPath_) != 0) {
            msg.add("not saved; the files changed. Try again");
            return false;
        }
        // 動いている組み合わせと同じファイルなら、上書きと同じ
        if (found == platform::ProfileFound::YES && platform::profile_detail::equalNoCase(name, opt_.profile) && host::sameFile(path, opt_.profilePath))
            return saveSettings(s, msg);
        if (found == platform::ProfileFound::YES && !replace) { // 名前を確かめたあとにできた
            msg.add("not saved; already exists: pix68k-").add(name).add(".cfg");
            return false;
        }
        snprintf(work, sizeof work, "%s.save%ld", path, (long)getpid()); // 組み合わせの一覧に出ない名前
        struct {
            HostMenu& h;
            const char *name, *path, *work;
            bool replace, exists, left;
            bool loadBase(platform::ConfigText& t) { return h.loadBaseConfig(t); }
            bool loadCurrent(platform::ConfigText& t) {
                size_t size = 0;
                uint8_t* data = loadWhole(h.opt_.profilePath, size);
                const bool ok = data && t.load((const char*)data, size);
                free(data);
                return ok;
            }
            bool prepareProfile(const platform::ConfigText& t) { return saveFile(work, (const uint8_t*)t.data(), t.size()); }
            bool writeBase(const platform::ConfigText& t) { return saveFile(h.opt_.config, (const uint8_t*)t.data(), t.size()); }
            platform::CommitResult commitProfile() {
                // 確かめのあとに変わっていないか、もう一度見る。置き換えるのは、置き換えてよいと答えたファイルがまだあるときだけ。
                // なければ、できていたら失敗する方法で作る (見たあとに、ほかのプログラムが作ることもある)
                char now[platform::PROFILE_NAME_MAX + 1], nowPath[1200];
                const platform::ProfileFound f = h.lookUpProfile(name, now, nowPath, sizeof nowPath);
                if (f == platform::ProfileFound::YES && replace && strcmp(path, nowPath) == 0) {
                    if (!renameOver(work, path)) return platform::CommitResult::KEPT;
                } else if (f == platform::ProfileFound::NO) {
                    h.testNewProfile("commit");
                    const host::MoveNew r = host::moveNew(work, path);
                    exists = r == host::MoveNew::EXISTS;
                    left = r == host::MoveNew::LEFT;
                    if (r != host::MoveNew::OK) return platform::CommitResult::KEPT;
                } else {
                    exists = true;
                    return platform::CommitResult::KEPT;
                }
                (void)syncDirOf(path);
                return platform::CommitResult::DONE;
            }
            void discardProfile() { unlink(work); }
            bool choose() { return true; }
        } ops = {*this, name, path, work, replace, false, false};
        const platform::Settings fileValues = valuesToWrite(s);
        switch (platform::saveAsProfile(ops, opt_.profile[0] == 0, title, fileValues, opt_.fileSettings, hostDefaultSettings())) {
        case platform::ProfileSave::OK:
        case platform::ProfileSave::CHOICE_FAILED: break;
        case platform::ProfileSave::NOT_READ: msg.add("cannot read the settings file; not saved"); break;
        case platform::ProfileSave::BAD_VALUE: msg.add("cannot write a value (# in a name?); not saved"); break;
        case platform::ProfileSave::PROFILE_FAILED:
            if (ops.exists) msg.add("not saved; already exists: pix68k-").add(name).add(".cfg");
            else if (ops.left) msg.add("not saved; a file is left (see the log)");
            else msg.add("not saved; cannot write pix68k-").add(name).add(".cfg");
            break;
        case platform::ProfileSave::BASE_FAILED: msg.add("not saved; cannot write the settings file"); break;
        case platform::ProfileSave::BASE_LEFT: msg.add("not saved; the settings file may have changed"); break;
        case platform::ProfileSave::UNKNOWN: msg.add("cannot check whether it was saved"); break;
        }
        if (msg.str()[0]) {
            fprintf(stderr, "menu: %s: %s\n", path, msg.str());
            return false;
        }
        // これからの保存と、メニューの Restart は、新しい組み合わせを使う
        platform::copyString(opt_.profile, sizeof opt_.profile, name);
        platform::copyString(opt_.profilePath, sizeof opt_.profilePath, path);
        opt_.fileSettings = fileValues;
        fileSettingsPaths(opt_, opt_.fileSettings);
        settingsWritten(s);
        hasProfiles_ = true;
        printf("menu: settings saved to %s; now using profile %s (start with --profile %s next time)\n", path, name, name);
        msg.add("saved; start with --profile ").add(name);
        return true;
    }
    bool restart(const platform::Settings& s, platform::MenuText&) override {
        restart_ = s;
        return true;
    }
    const platform::Settings& restartSettings() const { return restart_; }
    bool hasQuit() const override { return true; }
    // 起動の組み合わせ。--config のディレクトリに pix68k-NAME.cfg があるときだけ、メニューに「Boot profile」を出す。
    // ディレクトリは、メニューを開くときに refreshProfiles() で見る (bootProfile() は描くたびに呼ばれる)
    void refreshProfiles() { hasProfiles_ = opt_.config[0] && (opt_.profile[0] || scanProfiles(nullptr)); }
    const char* bootProfile() const override { return hasProfiles_ ? opt_.profile : nullptr; }
    bool listProfiles(platform::ProfileList& list) override {
        scanProfiles(&list);
        return listed_;
    }
    // ホスト版の Restart と同じく、設定は保存しない (残すなら、先に Save settings)
    bool restartWithProfile(const platform::Settings&, const char* name, bool, platform::MenuText& msg) override {
        if (name[0]) {
            char path[1200];
            struct stat st;
            if (!profilePathOf(name, path, sizeof path) || stat(path, &st) != 0) {
                msg.add("not found: pix68k-").add(name).add(".cfg");
                return false;
            }
        }
        platform::copyString(nextProfile_, sizeof nextProfile_, name);
        switchProfile_ = true;
        msg.add("restarting with ").add(name[0] ? name : "pix68k.cfg");
        return true;
    }
    bool switchProfile() const { return switchProfile_; }
    const char* nextProfile() const { return nextProfile_; }
    bool profilePathOf(const char* name, char* path, size_t size) const {
        char file[64], dir[1024];
        if (!platform::profileFileName(name, file, sizeof file)) return false;
        dirName(opt_.config, dir, sizeof dir);
        snprintf(path, size, "%s/%s", dir, file);
        return true;
    }
    // --config のディレクトリの組み合わせを list に足す。list が nullptr なら、1 つでもあるかだけを返す
    bool scanProfiles(platform::ProfileList* list) {
        char dir[1024];
        dirName(opt_.config, dir, sizeof dir);
        DIR* d = opendir(dir);
        listed_ = d != nullptr;
        if (!d) return false;
        bool found = false;
        while (dirent* e = readdir(d)) {
            char name[platform::PROFILE_NAME_MAX + 1], path[1200];
            bool tmp = false;
            if (!platform::profileNameFromFile(e->d_name, name, sizeof name, &tmp) || tmp) continue;
            struct stat st;
            if (!profilePathOf(name, path, sizeof path) || stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            found = true;
            if (!list) break;
            // 題は 1 行目だけなので、頭の 512 バイトを読む
            char head[512], title[platform::PROFILE_TITLE_MAX + 1] = "";
            bool sjis = false;
            if (FILE* f = fopen(path, "rb")) {
                const size_t n = fread(head, 1, sizeof head, f);
                platform::profileTitle(head, n, title, sizeof title, &sjis, (size_t)st.st_size > n);
                fclose(f);
            }
            if (!list->add(name, title, sjis)) listed_ = false;
        }
        closedir(d);
        return found;
    }
    void osdChanged(int osd) override { opt_.osd = osd; }
    void cursorNumpadChanged(int on) override { opt_.cursorNumpad = on != 0; } // HostInput がキーを送るたびに読む
    bool hasJoyMenuOk() const override { return true; }
    void joyMenuOkChanged(int cross) override { opt_.joyMenuOk = cross != 0; } // HostInput が使うたびに読む
    void cyberOptionsChanged(int swap, int invertY) override { // 主ループが HostInput に渡す
        opt_.cyberSwap = swap != 0;
        opt_.cyberInvertY = invertY != 0;
    }
    // 音のミキサー (#300)。音量はこの Machine の Sound にすぐ渡す。ミキサーの画面の最大は、X68000 が動いていた直近の
    // 10 秒ほど (メニューを閉じている間、X68000 の 1 秒ごとに tickSound() で進める)
    bool hasMixer() const override { return true; }
    void volumeChanged(int group, int dB) override {
        opt_.volume[group] = dB;
        m_.sound().setVolume((x68k::Sound::Volume)group, dB);
    }
    // 音の大きさを取り、画面に出す直近 10 秒と、終わるときのログに出す分の両方に足す
    void takeSound() {
        const x68k::Sound::Levels lv = m_.sound().takeLevels();
        soundWindow_.add(lv);
        x68k::Sound::mergeLevels(levelsSeen, lv);
        x68k::Sound::mergeLevels(mixerLevels_, lv);
    }
    void tickSound() {
        takeSound();
        soundWindow_.tick();
    }
    // 使える音源 (ミキサーの画面と、ウィンドウのタイトル。#310)
    platform::SoundSources sources() const {
        platform::SoundSources src;
        src.mercury = opt_.mercury;
        src.cd = opt_.cd[0] != 0;
        src.midi = opt_.midi;
        src.midiOut = opt_.midiOut;
        src.midiFault = midiFault;
        return src;
    }
    // MixerControl (platform/mixer.h)。takeLevels() は takeSound() だけが呼ぶ
    int mixerVolume(int group) const override { return opt_.volume[group]; }
    void setMixerVolume(int group, int dB) override { volumeChanged(group, dB); }
    x68k::Sound::Levels takeMixerLevels() override {
        takeSound();
        const x68k::Sound::Levels lv = mixerLevels_;
        mixerLevels_ = {};
        return lv;
    }
    platform::SoundSources mixerSources() const override { return sources(); }
    // 音量だけを書く (メニューで変えて保存していない音量以外の項目と、コマンドラインで変えた音量以外の項目は書かない)
    bool saveMixerVolumes() override {
        platform::Settings s = opt_.fileSettings;
        memcpy(s.volume, opt_.volume, sizeof s.volume);
        char buf[64];
        platform::MenuText msg(buf, sizeof buf);
        const bool ok = writeSettingsFile(s, msg);
        if (!ok) fprintf(stderr, "mixer: volumes not saved: %s\n", buf);
        return ok;
    }
    bool soundInfo(SoundInfo& info) override {
        takeSound();
        platform::fillSoundInfo(info, soundWindow_.recent(), sources());
        return true;
    }
    int midiFault = platform::OSD_MIDI_OK; // MIDI の音源を用意できなかったか (runMachine() が決める。#362)
    x68k::Sound::Levels levelsSeen = {}; // takeSound() が取った分の合計 (終わるときのログに出す)
    platform::SoundWindow soundWindow_;
    x68k::Sound::Levels mixerLevels_ = {}; // ミキサーがまだ取っていない分
    // ホスト版はどの組み合わせも選べる (CRT_ARCADE は、計算が間に合う CPU 向けのビルドだけ)
    bool hasVideo() const override { return true; }
    bool hasArcadeCrt() const override { return platform::arcadeCrtOnHost(); }
    void videoChanged(int scale, int filter) override {
        opt_.videoScale = scale;
        opt_.videoFilter = filter;
    }
    void arcadeGlowChanged(int glow) override { opt_.arcadeGlow = glow; }
    bool hasResample() const override { return true; }
    void resampleChanged(int up, int down) override {
        opt_.scaleUp = up;
        opt_.scaleDown = down;
    }
    // uart はベアメタル版の行き先。ホスト版は --midi-dump でバイト列をファイルに書くときだけ使える。
    // host (ホスト OS の MIDI デバイス) は、その API を使えるビルドだけ
    bool hasMidiOut(int out) const override {
        if (out == 5) return hostMidiSupported();
        if (out == 6) return false; // USB MIDI の機器には、host で OS を通して送る
        return out != 1 || opt_.midiDump[0] != 0;
    }

private:
    void statePath(int slot, char* out, size_t size) const { snprintf(out, size, "%s/state%d.p68", opt_.stateDir, slot); }
    Options& opt_;
    x68k::Machine& m_;
    Disk* disks_;
    ScsiUnit* units_;
    platform::Settings restart_;
    bool hasProfiles_ = false, listed_ = false, switchProfile_ = false;
    char nextProfile_[platform::PROFILE_NAME_MAX + 1] = {};
    char askedPath_[1200] = {}; // 直前の findProfile() で見つけたファイル (なければ空)。「Replace?」はこれについて尋ねる
    char rootName_[1100] = {};
    char diskAbs_[2][1100] = {};
};

// --midi-out uart --midi-dump FILE: ベアメタル版が UART に送るバイト列 (platform/uart_midi.h) をファイルに書く。
// 速さは配分せず、受けたらすぐ書く
class MidiUartDump : public platform::UartMidi {
public:
    MidiUartDump(FILE* f, Family family) : UartMidi(family, 0), f_(f) { setPumper(SELF); }
    ~MidiUartDump() override { fclose(f_); }

protected:
    void put(uint8_t b) override { fputc(b, f_); }
    uint64_t nowUs() override { return 0; }

private:
    FILE* f_;
};

// --midi-dump FILE (--midi-out uart 以外): 音源に渡すバイトをファイルにも書く。inner (nullptr なら捨てる) に渡す
class MidiDumpTee : public x68k::MidiOut {
public:
    MidiDumpTee(FILE* f, x68k::MidiOut* inner) : f_(f), inner_(inner) {}
    ~MidiDumpTee() override { fclose(f_); }
    void midiByte(uint8_t b) override {
        fputc(b, f_);
        if (inner_) inner_->midiByte(b);
    }
    void midiReset() override {
        if (inner_) inner_->midiReset();
    }
    void midiRestore(uint32_t request) override {
        if (inner_) inner_->midiRestore(request);
    }
    uint32_t takeRestoreRequest() override { return inner_ ? inner_->takeRestoreRequest() : 0; }
    Family midiFamily() const override { return inner_ ? inner_->midiFamily() : GENERAL; }
    void mixFrame(int32_t& l, int32_t& r) override {
        if (inner_) inner_->mixFrame(l, r);
    }
    bool idleWork() override { return inner_ && inner_->idleWork(); }

private:
    FILE* f_;
    x68k::MidiOut* inner_;
};

// SC-55mkII の ROM をディレクトリ dir から読み、Nuked-SC55 を起動する。読めなければ知らせて nullptr
x68k::MidiOut* loadSc55(const char* dir, int rate) {
    using platform::Sc55Synth;
    std::vector<std::string> names;
    std::vector<uint64_t> sizes;
    if (DIR* d = opendir(dir)) {
        while (dirent* e = readdir(d)) {
            const std::string path = std::string(dir) + "/" + e->d_name;
            struct stat st;
            if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
                names.push_back(e->d_name);
                sizes.push_back((uint64_t)st.st_size);
            }
        }
        closedir(d);
    }
    std::vector<const char*> cnames;
    for (const std::string& n : names) cnames.push_back(n.c_str());
    int index[Sc55Synth::ROM_COUNT];
    const int missing = Sc55Synth::pickRoms(cnames.data(), sizes.data(), (int)names.size(), index);
    if (missing >= 0) {
        fprintf(stderr, "midi: %s: no %s (%s, %u bytes); MIDI is not played\n", dir, Sc55Synth::romFileName(missing),
                Sc55Synth::romPartName(missing), Sc55Synth::romSize(missing));
        return nullptr;
    }
    uint8_t* data[Sc55Synth::ROM_COUNT] = {};
    bool ok = true;
    for (int i = 0; i < Sc55Synth::ROM_COUNT; i++) {
        size_t size = 0;
        data[i] = loadWhole((std::string(dir) + "/" + names[index[i]]).c_str(), size);
        if (!data[i] || size != Sc55Synth::romSize(i)) ok = false;
    }
    Sc55Synth* synth = new Sc55Synth;
    const uint8_t* const roms[Sc55Synth::ROM_COUNT] = {data[0], data[1], data[2], data[3], data[4]};
    const Sc55Synth::Result r = ok ? synth->load(roms, rate) : Sc55Synth::READ_FAILED;
    for (uint8_t* p : data) free(p);
    if (r != Sc55Synth::OK) {
        fprintf(stderr, "midi: cannot load the SC-55mkII ROMs in %s: %s; MIDI is not played\n", dir,
                Sc55Synth::resultText(r));
        delete synth;
        return nullptr;
    }
    printf("MIDI: SC-55mkII (Nuked-SC55): %s\n", dir);
    return synth;
}

// まーきゅりーゆにっとの YMF288 のリズムの音を dir から読む。読んだ音は持ち続け、メニューの「Boot profile」で dir が
// 替わったときだけ読み直す (前の Machine を消したあとに呼ぶこと)。
// ファイルの名前は大文字と小文字のどちらでもよい
void loadOpnRhythm(const char* dir) {
    static platform::OpnRhythm rhythm;
    static uint8_t* files[x68k::Opn3::RHYTHMS] = {}; // rhythm が指しているファイルの中身
    static std::string loadedDir;
    static bool loaded = false;
    if (loaded && loadedDir == dir) return;
    x68k::Opn3::setRhythm(nullptr);
    rhythm = platform::OpnRhythm();
    for (uint8_t*& f : files) {
        free(f);
        f = nullptr;
    }
    loaded = true;
    loadedDir = dir;
    int found = 0;
    for (int i = 0; i < x68k::Opn3::RHYTHMS; i++) {
        char name[32], path[1100];
        snprintf(name, sizeof name, "%s", platform::kOpnRhythmFiles[i]);
        size_t size = 0;
        uint8_t* file = nullptr;
        for (int lower = 0; lower < 2 && !file; lower++) {
            if (lower)
                for (char* c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
            snprintf(path, sizeof path, "%s/%s", dir, name);
            file = loadWhole(path, size);
        }
        if (!file) continue;
        if (rhythm.add(i, file, size)) {
            files[i] = file;
            found++;
        } else {
            fprintf(stderr, "%s: not a 16-bit PCM WAV file; not used\n", path);
            free(file);
        }
    }
    if (found) {
        x68k::Opn3::setRhythm(&rhythm.set);
        printf("Mercury Unit: %d rhythm sounds from %s\n", found, dir);
    } else {
        printf("Mercury Unit: no rhythm sounds (%s and others are not in %s)\n", platform::kOpnRhythmFiles[0], dir);
    }
}

// MIDI ボードの音源を用意する (opt.midiOut で選ぶ)。読めなければ知らせて nullptr (MIDI は鳴らさずに続ける)
x68k::MidiOut* loadMidiSynth(const Options& opt, int rate) {
    if (opt.midiOut == 2) return nullptr; // none
    if (opt.midiOut == 4) {               // sc55
        if (!opt.midiSc55[0]) {
            fprintf(stderr, "midi: --midi-out sc55 needs --midi-sc55; MIDI is not played\n");
            return nullptr;
        }
        return loadSc55(opt.midiSc55, rate);
    }
    if (opt.midiOut == 3) {               // mt32
        if (!opt.midiMt32Ctrl[0] || !opt.midiMt32Pcm[0]) {
            fprintf(stderr, "midi: --midi-out mt32 needs --midi-mt32-ctrl and --midi-mt32-pcm; MIDI is not played\n");
            return nullptr;
        }
        size_t ctrlSize = 0, pcmSize = 0;
        uint8_t* ctrl = loadRom(opt.midiMt32Ctrl, ctrlSize, platform::Mt32Synth::controlSizeOk);
        uint8_t* pcm = loadRom(opt.midiMt32Pcm, pcmSize, platform::Mt32Synth::pcmSizeOk);
        platform::Mt32Synth* synth = new platform::Mt32Synth;
        const platform::Mt32Synth::Result r = synth->load(ctrl, ctrlSize, pcm, pcmSize, rate);
        if (r != platform::Mt32Synth::OK) {
            fprintf(stderr, "midi: cannot load the MT-32 ROMs %s and %s: %s; MIDI is not played\n", opt.midiMt32Ctrl,
                    opt.midiMt32Pcm, platform::Mt32Synth::resultText(r));
            delete synth;
            return nullptr;
        }
        printf("MIDI: MT-32 (Munt): %s, %s\n", synth->controlName(), synth->pcmName());
        return synth;
    }
    // sf2。SoundFont を指定していなければ、送った MIDI は捨てる (uart は runMachine() で扱う)
    if (!opt.midiSf2[0]) return nullptr;
    size_t size = 0;
    uint8_t* data = loadWhole(opt.midiSf2, size);
    platform::Sf2Synth* synth = new platform::Sf2Synth;
    if (!data || !synth->load(data, size, rate, opt.midiVoices)) {
        fprintf(stderr, "midi: cannot load the SoundFont %s; MIDI is not played\n", opt.midiSf2);
        delete synth;
        synth = nullptr;
    } else {
        printf("MIDI: SoundFont %s (%d presets, %d voices)\n", opt.midiSf2, synth->presetCount(), opt.midiVoices);
    }
    free(data);
    return synth;
}

// Read-only observation after runFrame() has returned and before Machine teardown.
// CPU execution is synchronous in this host loop; no CPU worker can mutate these
// fields while the exit diagnostic is formatted.
void printCpuDiagnostics(x68k::Machine& m) {
    const auto& cfg = m.config();
    const int model = cfg.cpuModel == m68k::CpuModel::M68030 ? 68030 :
                      cfg.cpuModel == m68k::CpuModel::M68060 ? 68060 : 68000;
    m68k::Registers regs;
    uint32_t tc = 0;
    bool translation = false, backend = false, legacy = false;
    unsigned atc = 0;
    const char* fpu = "none";
#ifndef PIX68K_NO_CPU020
    if (auto* c = m.cpu020()) {
        c->getRegisters(regs);
        tc = model == 68030 ? c->tc030_ : c->tc060_;
        legacy = model == 68030 && c->legacyMmu030_;
        translation = !legacy && ((tc & (model == 68030 ? 0x80000000u : 0x8000u)) != 0);
        backend = c->mmuOn_;
        fpu = model == 68060 ? "68060" : c->fpuEnabled030_ ? "68882" : "none";
        if (model == 68030) for (const auto& e : c->atc030_) if (e.valid) atc++;
    } else if (auto* y = m.yacCpu32()) {
        y->core().getRegisters(regs);
        m68k::MmuState mmu;
        m68k::Mmu060State mmu060;
        if (y->core().saveMmu060State(mmu060)) {
            tc = mmu060.registers.tc;
            translation = backend = (tc & 0x8000u) != 0;
        } else if (y->core().saveMmuState(mmu)) {
            tc = mmu.registers.tc;
            translation = backend = (tc & 0x80000000u) != 0;
            for (uint32_t tag : mmu.atcTag) atc += tag & 1; // bit0 が有効
        }
        fpu = model == 68060 ? "68060" : cfg.fpu030 ? "68882" : "none";
    } else
#endif
        m.cpu().getRegisters(regs);
    printf("CPU_DIAGNOSTICS {\"model\":%d,\"clock_hz\":%u,\"ram_bytes\":%u,"
           "\"fpu\":\"%s\",\"pc\":\"0x%08x\",\"sr\":\"0x%04x\",\"tc\":\"0x%08x\","
           "\"translation_enabled\":%s,\"backend_active\":%s,\"legacy_mmu030\":%s,"
           "\"atc030_valid\":%u,\"halted\":%s}\n",
           model, (unsigned)m.cpuHz(), (unsigned)cfg.ramSize, fpu, regs.pc, regs.sr, tc,
           translation ? "true" : "false", backend ? "true" : "false", legacy ? "true" : "false",
           atc, m.halted() ? "true" : "false");
}

int runMachine(Options& opt) {
    bool restart = false;
    std::unique_ptr<x68k::EtherLink> etherLink; // Neptune-X の送受信の口 (Machine を消したあとに閉じる)
    std::unique_ptr<x68k::SerialLink> serialLink; // RS-232C の相手 (同じく Machine を消したあとに閉じる)
    std::unique_ptr<x68k::FukLink> fukLink;       // FUK のシリアルポート (同じく)
    std::unique_ptr<x68k::Fuk> fuk;               // FUK (fukLink より先に消す)
    std::unique_ptr<x68k::MidiOut> midiSynth; // MIDI ボードの音源 (Machine を消したあとに消す)
    std::unique_ptr<x68k::MidiOut> midiTee;   // --midi-dump で音源に渡すバイトを書くとき (midiSynth より先に消す)
    static uint8_t ipl[x68k::Machine::IPL_SIZE], cg[x68k::Machine::CG_SIZE];
    char path[1100];
    // X68030 と 060turbo は X68030 の内蔵 SCSI を持つ
    const bool x68030 = opt.cpu == 68030 || opt.cpu == 68060;
    if (opt.ipl) snprintf(path, sizeof path, "%s", opt.ipl);
    else snprintf(path, sizeof path, "%s/%s", opt.romDir, x68030 ? "IPLROM30.DAT" : "IPLROM.DAT");
    bool ipl060 = false; // IPLROM060.DAT を使う (ROM30_060.DAT と組で使う)
    if (!opt.ipl && opt.cpu == 68060) {
        char p060[1100];
        snprintf(p060, sizeof p060, "%s/IPLROM060.DAT", opt.romDir);
        if (loadFile(p060, ipl, sizeof ipl)) {
            snprintf(path, sizeof path, "%s", p060);
            ipl060 = true;
        }
    }
    if (!loadFile(path, ipl, sizeof ipl)) {
        fprintf(stderr, "cannot read %s (128KB); showing the test pattern instead (see -r)\n", path);
        // X68000 を動かさないので、TS-6BGA もつながない (試験の画面を閉じる前に知らせる)
        if (opt.ts6bgaScreenshot) fprintf(stderr, "--ts6bga-screenshot: not written (no X68000 without the IPL ROM)\n");
        const int rc = runTestPattern(opt.maxFrames, opt.windowW, opt.windowH, opt.fullscreen, opt.scaleUp, opt.scaleDown);
        return opt.ts6bgaScreenshot ? 1 : rc;
    }
    snprintf(path, sizeof path, "%s/CGROM.DAT", opt.romDir);
    bool haveCg = loadFile(path, cg, sizeof cg);
    if (!haveCg) fprintf(stderr, "warning: cannot read %s (768KB); characters will be blank\n", path);

    // Machine は大きいので (メイン RAM、SRAM、FDC のバッファなど) ヒープに置く
    x68k::Config config;
    config.setCpu(opt.cpu);
    config.setCpu32Core((x68k::Config::Cpu32Core)opt.cpu32Core);
    platform::cpu060WaitToConfig(opt.cpu060Wait, config);
    config.fpu030 = opt.fpu030;
    // 古い書き方の speed060 (--speed060、speed060=) は、クロックに読み替える (clock × speed060 / 100)
    config.setClockMHz(platform::Settings::clockWithSpeed060(opt.cpu, opt.clockMHz, opt.speed060));
    if (opt.cpu == 68060 && opt.speed060 != 100) {
        // max_speed_limit も読み替えるので、書き直す値を一緒に出す (clock= だけ直すと上限の速さが変わる)
        const unsigned mhz = (unsigned)(config.cpuHz / 1000000);
        const int limit = platform::Settings::maxSpeedLimitWithSpeed060(opt.cpu, opt.clockMHz, opt.maxSpeedLimit, opt.speed060);
        if (limit > 0)
            fprintf(stderr, "speed060=%d is the old setting; using clock=%u max_speed_limit=%d (write them and remove speed060)\n",
                    opt.speed060, mhz, limit);
        else
            fprintf(stderr, "speed060=%d is the old setting; using clock=%u (write clock=%u and remove speed060)\n", opt.speed060, mhz,
                    mhz);
        // 範囲 (25 から 196MHz) に収めたときは、そう出す (前と同じ速さにはならない)
        const int raw = platform::Settings::speed060ClockUnclamped(opt.cpu, opt.clockMHz, opt.speed060);
        if (raw != (int)mhz)
            fprintf(stderr, "speed060=%d: %d MHz is outside %d..%d MHz, so the speed differs from before\n", opt.speed060, raw,
                    x68k::Config::CLOCK060_MIN, x68k::Config::CLOCK060_MAX);
    }
    config.setBusSyncSprite(opt.busSyncSprite);
    config.setCutFc2Pin(opt.cutFc2Pin);
    config.internalScsi = (x68k::Config::InternalScsi)opt.internalScsi;
    config.highMemSize = (uint32_t)opt.highMemMB << 20;
    config.localMemSize = (uint32_t)opt.localMemMB << 20;
    config.ramSize = (uint32_t)opt.ramMB << 20;
    if (!opt.fixSramMemorySize) config.fixSramMemorySize = false; // --sram-memsize keep
    platform::sramBootToConfig(opt.sramBoot, opt.scsiEx != 0, config); // 値は確かめてある
    // SCSI のない構成の scsiN は、最初の起動なら断って終わる。メニューの Restart で構成が変わったときは、終わらずに
    // SRAM を変えないで続ける (SCSI の ROM をつないだあとに知らせる。ベアメタル版と同じ)
    if (!opt.restarted && !platform::sramBootUsable(opt.sramBoot, opt.cpu, opt.scsiEx != 0)) {
        fprintf(stderr, "sram_boot=%s: no SCSI (use --scsi-ex or --cpu 68030)\n", opt.sramBoot);
        return 2;
    }
    config.maxSpeedLimit060 = platform::Settings::maxSpeedLimitWithSpeed060(opt.cpu, opt.clockMHz, opt.maxSpeedLimit, opt.speed060);
    x68k::Machine* m = new x68k::Machine(config);
    if (!m || !m->ok()) {
        fprintf(stderr, "out of memory\n");
        delete m;
        return 1;
    }
    if (opt.ts6bga && !m->setTs6bga(true, opt.ts6bga == 2 ? 0xef0000 : 0xee0000)) {
        fprintf(stderr, "--ts6bga: cannot attach the board\n");
        delete m;
        return 1;
    }
    if (opt.ts6bga) printf("TS-6BGA at $%06X\n", opt.ts6bga == 2 ? 0xef0000u : 0xee0000u);
    m->setIplRom(ipl, sizeof ipl);
    if (haveCg) m->setCgRom(cg, sizeof cg);
    if (x68030) { // X68030 の内蔵 SCSI の ROM は IPL ROM から作る (IPLROM060.DAT を使い、ROM30_060.DAT があればそれ)
        static uint8_t scsi30[x68k::Machine::SCSI_ROM_SIZE];
        snprintf(path, sizeof path, "%s/ROM30_060.DAT", opt.romDir);
        if (!ipl060 || !loadFile(path, scsi30, sizeof scsi30)) x68k::Machine::makeScsiRom30(ipl, scsi30);
        m->setScsiRom(scsi30, sizeof scsi30);
    }

    if (opt.scsiEx) {
        if (opt.scsiExRom[0]) snprintf(path, sizeof path, "%s", opt.scsiExRom);
        else snprintf(path, sizeof path, "%s/SCSIEXROM.DAT", opt.romDir);
        size_t size = 0;
        uint8_t* rom = loadWhole(path, size);
        if (!rom || !m->setScsiExRom(rom, size)) {
            fprintf(stderr, "cannot load the SCSI board ROM %s (8192 bytes or less)\n", path);
            free(rom);
            delete m;
            return 1;
        }
        free(rom);
        printf("SCSI board (CZ-6BS1): %s\n", path);
    }
    if (m->sramBootScsiMissing())
        fprintf(stderr, "sram_boot=%s: no SCSI (use --scsi-ex or --cpu 68030); ignored\n", opt.sramBoot);
    if ((opt.fpuBoard && !m->setFpuBoards(opt.fpuBoard)) || (opt.mercury && !m->setMercury(true))) {
        fprintf(stderr, "out of memory\n");
        delete m;
        return 1;
    }
    for (int i = 0; i < 2; i++) {
        if (opt.cyberTest[i][0] >= 0 && opt.joy[i] != platform::JOY_CYBER)
            fprintf(stderr, "--cyber-test %d:...: joystick %d is not a Cyber Stick (add --joy%d cyber); ignored\n", i + 1, i + 1, i + 1);
        if (opt.joyMap[i][0] && !platform::joySixButton(opt.joy[i]))
            fprintf(stderr, "joy%d_map: not used (joystick %d is %s)\n", i + 1, i + 1, platform::joyDeviceName(opt.joy[i]));
        if (!opt.joy[i]) continue;
        m->setJoyDevice(i, (x68k::Ppi::Device)opt.joy[i]);
        if (opt.joy[i] == platform::JOY_CYBER) printf("joystick %d: Cyber Stick (analog mode)\n", i + 1);
        else printf("joystick %d: %s\n", i + 1, platform::joyDeviceName(opt.joy[i]));
        if (opt.joy[i] == platform::JOY_CYBER && opt.cyberTest[i][0] >= 0) {
            platform::InputSink::AnalogStick st;
            for (int c = 0; c < 3; c++) st.ch[c] = (uint8_t)opt.cyberTest[i][c];
            st.buttons = (uint16_t)opt.cyberTest[i][3];
            m->input().onAnalogStick(i, st);
        }
    }
    if (opt.spriteRam) {
        m->setSpriteRam(true);
        printf("Sprite RAM expansion (512 patterns)\n");
    }
    if (opt.midi) {
        if (!m->setMidiBoard(true)) {
            fprintf(stderr, "out of memory\n");
            delete m;
            return 1;
        }
        printf("MIDI board (CZ-6BM1, YM3802) at $EAFA00\n");
    }
    if (opt.fpuBoard) printf("FPU board (CZ-6BP1, MC68881) at $E9E000\n");
    if (opt.fpuBoard >= 2) printf("FPU board (CZ-6BP1, MC68881) at $E9E080\n");
    if (opt.mercury) {
        printf("Mercury Unit at $ECC080\n");
        loadOpnRhythm(opt.mercuryRhythm[0] ? opt.mercuryRhythm : opt.romDir);
    }
    if (opt.neptune) {
        uint8_t mac[6];
        memcpy(mac, x68k::Neptune::DEFAULT_MAC, 6);
        if (opt.neptuneMac[0] && !platform::parseMac(opt.neptuneMac, mac)) {
            fprintf(stderr, "neptune: bad MAC address %s (like 02:68:6b:00:00:01)\n", opt.neptuneMac);
            delete m;
            return 1;
        }
        char err[256] = {0};
        etherLink.reset(openHostEtherLink(opt.neptuneLink, mac, err, sizeof err));
        if (!etherLink || !m->setNeptune(true)) {
            fprintf(stderr, "neptune: %s\n", err[0] ? err : "out of memory");
            delete m;
            return 1;
        }
        m->neptune()->setMac(mac);
        m->neptune()->setLink(etherLink.get());
        printf("Neptune-X at $ECE000 (MAC %02x:%02x:%02x:%02x:%02x:%02x, link %s)\n", mac[0], mac[1], mac[2], mac[3],
               mac[4], mac[5], opt.neptuneLink[0] ? opt.neptuneLink : "echo");
    }
    if (opt.rs232c[0]) {
        char err[256] = {0};
        serialLink.reset(openHostSerialLink(opt.rs232c, err, sizeof err));
        if (!serialLink && err[0]) {
            fprintf(stderr, "rs232c: %s\n", err);
            delete m;
            return 1;
        }
        m->setSerialLink(serialLink.get());
    }
    if (opt.fuk[0]) {
        // FUK: 見つかって見分けられたら、内蔵の FDC の代わりに使う。だめなら内蔵の FDC のまま動かす
        char err[256] = {0};
        fukLink.reset(openHostFukLink(opt.fuk, err, sizeof err));
        if (!fukLink) {
            if (err[0]) fprintf(stderr, "fuk: %s; using the built-in FDC\n", err);
        } else {
            fuk.reset(new x68k::Fuk(*fukLink));
            fuk->setLeadUs((uint32_t)opt.fukLead);
            if (fuk->start(3000)) {
                m->setFuk(fuk.get());
                printf("FUK: connected (%s); the built-in FDC and -0 / -1 are not used\n", opt.fuk);
            } else {
                fprintf(stderr, "fuk: no answer from the device on %s; using the built-in FDC\n", opt.fuk);
                fuk.reset();
                fukLink.reset();
            }
        }
    }
    // SCSI の装置: 外付け SCSI ボードがあればそちら、なければ内蔵 SCSI (X68030 と 060turbo)
    static ScsiUnit units[8];
    for (int id = 0; id < 8; id++) {
        const bool isCd = opt.cd[0] && id == opt.cdId;
        const char* file = isCd ? opt.cd : opt.sc[id];
        if (!file[0]) continue;
        if (!m->hasScsiEx() && !x68030) {
            fprintf(stderr, "SCSI ID %d: %s: no SCSI interface (use --scsi-ex, or --cpu 68030)\n", id, file);
            delete m;
            return 1;
        }
        ScsiUnit& u = units[id];
        u.path = file;
        u.cdrom = isCd;
        uint32_t blockSize = 512;
        std::string err = "not an image";
        if (isCd) loadCdImage(file, u.data, u.size, u.toc, blockSize, err);
        else u.data = loadWhole(file, u.size);
        if (!u.data || !u.image.load(u.data, u.size, blockSize, isCd || opt.readOnly)) {
            fprintf(stderr, "cannot load SCSI image %s%s%s\n", file, isCd ? ": " : "", isCd ? err.c_str() : "");
            delete m;
            return 1;
        }
        if (m->hasScsiEx()) m->attachScsiEx(id, &u.image, isCd, u.toc);
        else m->attachScsi(id, &u.image, isCd, u.toc);
        if (isCd) {
            const x68k::CdToc& toc = m->cdDrive()->toc();
            int audio = 0;
            for (int t = 0; t < toc.count; t++) audio += toc.tracks[t].audio();
            printf("SCSI ID %d (%s): %s (%u blocks, %d tracks, %d audio), CD-ROM\n", id, m->hasScsiEx() ? "board" : "built-in",
                   file, toc.leadOut, toc.count, audio);
        } else {
            printf("SCSI ID %d (%s): %s (%u blocks)\n", id, m->hasScsiEx() ? "board" : "built-in", file, u.image.blocks());
        }
    }

    static Disk disks[2];
    for (int d = 0; d < 2; d++) {
        if (!opt.diskPath[d][0]) continue;
        if (!loadDisk(disks[d], opt.diskPath[d], opt.readOnly)) {
            fprintf(stderr, "cannot load disk image %s\n", opt.diskPath[d]);
            delete m;
            return 1;
        }
        m->insertDisk(d, &disks[d].image);
    }
    static x68k::HardDiskImage hd;
    uint8_t* hdData = nullptr;
    size_t hdSize = 0;
    if (opt.hdfPath[0]) {
        // SCSI にも同じファイルをつないでいれば、SASI のほう (あとに読むほう) を書き込み禁止にする (別々のバッファに読むので、
        // 両方に書くと書き戻すときにどちらかの書き込みを失う。ベアメタル版の DiskReadOnly() と同じ扱い)
        int sameId = -1;
        for (int id = 0; id < 8 && sameId < 0; id++) {
            if (opt.sc[id][0] && !(opt.cd[0] && id == opt.cdId) && host::sameFile(opt.hdfPath, opt.sc[id])) sameId = id;
        }
        if (sameId >= 0 && !opt.readOnly) {
            fprintf(stderr, "hard disk image %s is also SCSI ID %d; SASI ID 0 is write-protected\n", opt.hdfPath, sameId);
        }
        hdData = loadWhole(opt.hdfPath, hdSize);
        if (!hdData || !hd.load(hdData, hdSize, x68k::Sasi::blockSizeForFile(opt.hdfPath), opt.readOnly || sameId >= 0)) {
            fprintf(stderr, "cannot load hard disk image %s\n", opt.hdfPath);
            free(hdData);
            delete m;
            return 1;
        }
        m->attachSasi(0, &hd);
        printf("SASI ID 0: %s (%u records%s)\n", opt.hdfPath, hd.blocks(),
               hd.blockSize() != x68k::Sasi::BLOCK_SIZE ? ", SCSI hard disk on the SASI port" : "");
    }

    bool sramBootWarn = false;
    int scsiBootWarnId = -1; // SCSI の起動の設定の警告 (platform/boot_warn.h の 3 と 4。scsiBootWarn())
    bool saveSram = false; // 終わるときに SRAM をファイルに書いてよい
    if (opt.useSram && opt.sram[0]) {
        // 正しい SRAM のファイル (16KB か、ベアメタル版の 16KB + 後書き。x68k/sram_file.h) のときだけ写す
        // (途中までのファイルで SRAM を半端に書き換えない)
        size_t size = 0;
        const SramFile r = readSram(opt.sram, m->sram(), size);
        saveSram = r != SramFile::BAD; // まだなければ、新しく作る
        if (r == SramFile::OK) {
            printf("SRAM: %s\n", opt.sram);
        } else if (r == SramFile::BAD && size) {
            fprintf(stderr, "SRAM: %s is not a valid SRAM file (%zu bytes); ignored, and it will not be overwritten\n", opt.sram, size);
        } else if (r == SramFile::BAD) {
            fprintf(stderr, "SRAM: cannot read %s; it will not be overwritten\n", opt.sram);
        }
    }
    if (opt.bootWarn) {
        // SCSI から起動する ID と、外付け SCSI ボードから起動しない SRAM (platform/boot_warn.h の 3 と 4)。SRAM のファイルが
        // ないときも見る (IPL ROM が初期値を書く)
        uint8_t s[x68k::Machine::SRAM_HEAD_SIZE];
        m->sramHeadWithBootOverride(s); // --sram-boot で上書きしたあとの内容を見る
        // 起動装置が SRAM (platform/boot_warn.h の 1)。SRAM のファイルがなくても、--sram-boot ram$... なら知らせる
        uint32_t address;
        if (platform::sramBootsFromSram(s, address)) {
            sramBootWarn = true;
            fprintf(stderr, "SRAM: the boot device is SRAM ($ED0018 = $B000, address $%08X) (boot_warn)\n", (unsigned)address);
        }
        auto id0 = [](x68k::Spc& spc) { return spc.image(0) != nullptr || spc.isCdrom(0); };
        // FUK (実物の FDD) にディスクが入っているかは分からないので、FUK のときは FD があるとみる
        const bool otherBootDisk = m->fuk() != nullptr || m->fdc().image(0) != nullptr || m->fdc().image(1) != nullptr ||
                                   m->sasi().image(0) != nullptr;
        scsiBootWarnId = platform::scsiBootWarn(s, m->reachesBus24(platform::sramBootRomRaw(s)), m->scsiRom() != nullptr,
                                                m->hasScsiEx(), m->scsiRom() && id0(m->spc()), m->hasScsiEx() && id0(m->spcEx()),
                                                otherBootDisk);
        if (scsiBootWarnId == platform::SCSI_BOOT_WARN_EX)
            fprintf(stderr, "SRAM: SCSI ID 0 of the external SCSI board is not the boot target ($ED0018 = $%02X%02X, $ED000C = $%02X%02X%02X%02X%s) (boot_warn)\n",
                    s[0x18], s[0x19], s[0x0c], s[0x0d], s[0x0e], s[0x0f], memcmp(s, "\x82\x77" "68000W", 8) ? ", not initialized" : "");
        else if (scsiBootWarnId >= 0)
            fprintf(stderr, "SRAM: the SCSI boot ID is %d, not 0 ($ED000C = $%02X%02X%02X%02X) (boot_warn)\n", scsiBootWarnId,
                    s[0x0c], s[0x0d], s[0x0e], s[0x0f]);
    }
    m->setTime(opt.startTime >= 0 ? opt.startTime : localSeconds());

    uint32_t* screen = (uint32_t*)calloc((size_t)x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT, 4);
    // メニューを開いている間に出す画面 (X68000 の画面を 768x512 に引き伸ばし、メニューを重ねる)
    uint32_t* overlay = (uint32_t*)calloc((size_t)kMenuWidth * kMenuHeight, 4);
    SdlVideo* video = new SdlVideo;
    // 設定は残し (保存しても消さない)、掛けない (SdlVideo::setVideo())
    if (!platform::arcadeCrtOnHost() && (opt.videoFilter & platform::CRT_ARCADE) != 0)
        fprintf(stderr, "video_filter=" PIX68K_ARCADE_CRT_VALUE ": too slow on this CPU (needs AVX2, FMA and F16C, or FP16); ignored\n");
    // stereo=sbs (#541): 左右の目の絵を並べた絵 (1 行 kStereoPitch 画素)。並べないフレームは screen をそのまま出す
    static constexpr int kStereoPitch = 2048;
    bool stereoOn = opt.stereo == platform::STEREO_SBS;
    HostStereo stereo;
    uint32_t* stereoScreen = nullptr;
    uint32_t* stereoEyes[2] = {nullptr, nullptr}; // 左目と右目の絵 (calloc() で取る。取れなければ並べない)
    int stereoWidth = 0, stereoHeight = 0; // 最後に出したフレームが並べた絵なら、その大きさ (--screenshot 用)
    bool menuStereo = false; // メニューを開いている間、メニューを重ねた絵を左右に並べて出したか
    int stereoShotW = 0, stereoShotH = 0; // そのときのウィンドウの大きさ (--screenshot は、画面に出ているとおりにこの大きさで書く)
    if (stereoOn) {
        stereoScreen = (uint32_t*)calloc((size_t)kStereoPitch * x68k::Renderer::MAX_HEIGHT, 4);
        for (uint32_t*& e : stereoEyes) e = (uint32_t*)calloc((size_t)x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT, 4);
        if (!stereoScreen ||
            !stereo.sbs.init(stereoEyes[0], stereoEyes[1], x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_HEIGHT)) {
            fprintf(stderr, "stereo=sbs: out of memory; showing one picture\n");
            stereoOn = false;
        }
        stereo.sbs.setSwap(opt.stereoSwap);
    }
    if (!screen || !overlay || !video->init(opt.windowW, opt.windowH, stereoOn ? kStereoPitch : x68k::Renderer::MAX_WIDTH)) {
        fprintf(stderr, "video init: %s\n", SDL_GetError());
        delete video;
        free(screen);
        free(stereoScreen);
        free(stereoEyes[0]);
        free(stereoEyes[1]);
        free(overlay);
        delete m;
        return 1;
    }
    if (opt.fullscreen) video->setFullscreen(true);
    x68k::Renderer renderer(m->video());
    renderer.setTarget(screen, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_HEIGHT);
    if (stereoOn) {
        stereo.renderer = &renderer;
        stereo.screen = screen;
        stereo.pitch = x68k::Renderer::MAX_WIDTH;
        renderer.setFrameEndHook(HostStereo::frameEnd, &stereo);
    }
    m->setLineListener(&renderer);
    static platform::WavFile wav;
    static int16_t audioBuf[2 * 4096];
    // 音量 (#300)。音を作るのはこの Machine の Sound
    // 設定の音量 (Settings::volume) と Sound の音量は、同じ並び、同じ無音の値 (#300)
    static_assert(platform::Settings::VOLUMES == x68k::Sound::VOL_COUNT, "volume groups differ");
    static_assert(platform::Settings::VOLUME_OFF == x68k::Sound::VOLUME_OFF, "VOLUME_OFF differs");
    for (int i = 0; i < platform::Settings::VOLUMES; i++) m->sound().setVolume((x68k::Sound::Volume)i, opt.volume[i]);
    SDL_AudioDeviceID audioDev = 0;
    if (opt.wav) {
        m->sound().setOutputRate(48000);
        if (!wav.open(opt.wav, 48000)) perror(opt.wav);
    } else if (!opt.noAudio && !opt.noWait) {
        audioDev = openAudio(*m);
    }
    // MIDI ボードの音源: 音を作る周波数が決まってから SoundFont か ROM を読む (音を出さないなら読まない)
    int midiFault = platform::OSD_MIDI_OK;
    HostMidiOut* hostMidi = nullptr; // midi_out=host の行き先 (midiSynth が持つ)。メニューを開いたときに音を止める
    x68k::MidiOut* alsaMidi = nullptr; // Linux の midi_out=host の行き先 (midiSynth が持つ。host/alsa_midi.h)
    if (opt.midi) {
        FILE* dump = nullptr;
        if (opt.midiDump[0] && !(dump = fopen(opt.midiDump, "wb"))) perror(opt.midiDump);
        if (opt.midiOut == 1) { // uart
            if (dump) {
                const bool mt32 = opt.midiUartFamily == 1;
                midiSynth.reset(new MidiUartDump(dump, mt32 ? x68k::MidiOut::MT32 : x68k::MidiOut::GENERAL));
                printf("MIDI: UART bytes to %s (%s)\n", opt.midiDump, mt32 ? "mt32" : "gs");
            } else {
                fprintf(stderr, "midi: --midi-out uart needs --midi-dump FILE on the host; MIDI is not played\n");
                midiFault = platform::OSD_MIDI_FAILED;
            }
        } else if (opt.midiOut == 6) { // usb: ベアメタル版だけ
            fprintf(stderr, "midi: midi_out=usb is for the bare-metal build only (use midi_out=host here); MIDI is not played\n");
            midiFault = platform::OSD_MIDI_FAILED;
            if (dump) midiTee.reset(new MidiDumpTee(dump, nullptr));
        } else if (opt.midiOut == 5) { // host: ホスト OS の MIDI 出力デバイス
            char err[256];
#ifdef PIX68K_HAVE_ALSA
            // Linux: ALSA のシーケンサのキューで、そのフレームが鳴る時刻に合わせて送る
            const bool mt32 = opt.midiUartFamily == 1;
            alsaMidi = host::openAlsaMidi(mt32 ? x68k::MidiOut::MT32 : x68k::MidiOut::GENERAL, m->sound().outputRate(),
                                          audioDev ? &m->sound().ring() : nullptr, opt.midiHostPort, opt.midiDelay,
                                          err, sizeof err);
            if (alsaMidi) {
                midiSynth.reset(alsaMidi);
            } else {
#else
            if (HostMidiPort* port = openHostMidiPort(opt.midiHostPort, err, sizeof err)) {
                const bool mt32 = opt.midiUartFamily == 1;
                hostMidi = new HostMidiOut(port, mt32 ? x68k::MidiOut::MT32 : x68k::MidiOut::GENERAL);
                midiSynth.reset(hostMidi);
                printf("MIDI: host MIDI output device%s%s (%s)\n", opt.midiHostPort[0] ? " " : "", opt.midiHostPort,
                       mt32 ? "mt32" : "gs");
            } else {
#endif
                fprintf(stderr, "midi: %s; MIDI is not played\n", err);
                midiFault = platform::OSD_MIDI_FAILED;
            }
            if (dump) midiTee.reset(new MidiDumpTee(dump, midiSynth.get()));
        } else {
            if (m->sound().outputRate() > 0) {
                midiSynth.reset(loadMidiSynth(opt, m->sound().outputRate()));
                if (!midiSynth) midiFault = platform::OSD_MIDI_NO_FILE; // none のときは表示に出ない (osdMidiFaultText())
            }
            if (dump) midiTee.reset(new MidiDumpTee(dump, midiSynth.get()));
        }
    }
    if (midiTee) m->setMidiOut(midiTee.get());
    else if (midiSynth) m->setMidiOut(midiSynth.get());
    m->powerOn();

    // 速さの合わせ方: X68000 が進めた CPU サイクルを実時間に直し、その時刻まで待つ。
    // フレームの長さは CRTC の設定から決まるので、31kHz の画面なら約 55.46Hz になる
    const uint64_t freq = SDL_GetPerformanceFrequency();
    const double cpuHz = (double)m->cpuHz();
    uint64_t baseTicks = SDL_GetPerformanceCounter();
    bool fukSpin = false; // FUK を使う間、眠らずに回って待つ (SDL_Delay が寝過ごしたあと)
    // サイクル数は totalCycles() で見る (runFrame() が時刻を戻しても、差が狂わない。Machine::rebaseTime())
    uint64_t baseCycles = m->totalCycles();
    const uint64_t startTicks = baseTicks, startCycles = baseCycles;
    const char* typing = opt.typeText[0] ? opt.typeText : nullptr;
    // 左上のメッセージ (--message)。ベアメタル版の POST /message と同じ部品で作り、ログも同じ形で出す
    static platform::MessageGlyphs message;
    uint64_t messageDeadline = 0;
    uint32_t messageGen = 0;
    if (opt.messageText[0]) {
        static platform::MessageLayout lay;
        const size_t n = strlen(opt.messageText);
        platform::layoutMessage(opt.messageText, n, lay);
        platform::rasterMessage(lay, haveCg ? cg : nullptr, haveCg ? sizeof cg : 0, message);
        messageGen = 1;
        if (opt.messageSec > 0) messageDeadline = (uint64_t)SDL_GetTicks() + (uint64_t)opt.messageSec * 1000;
        char line[256];
        platform::formatMessageLog(line, sizeof line, opt.messageText, n, (unsigned)opt.messageSec, message.lines == 0);
        printf("%s\n", line);
        if (opt.messageDump) {
            static uint32_t pixels[platform::MSG_LINES * 16 * platform::MSG_COLS * 8];
            platform::OsdRect r;
            r.w = message.maxCols() * 8;
            r.h = message.lines * 16;
            platform::renderMessage(pixels, r, message);
            if (r.w > 0 && r.h > 0) writePpm(pixels, r.w, r.w, r.h, opt.messageDump);
        }
    }

    // 起動にかかわる書き換えの警告 (platform/boot_warn.h)。--message と同じ場所に出す
    platform::BootWarnSeen bootWarnSeen;
    bool padSaveMessage = false; // 出ている (最後に出した) 文は、ゲームパッドでの保存の結果か、押し方の案内
    auto showMessage = [&](const char* text, unsigned sec) {
        padSaveMessage = false;
        static platform::MessageLayout lay;
        platform::layoutMessage(text, strlen(text), lay);
        platform::rasterMessage(lay, haveCg ? cg : nullptr, haveCg ? sizeof cg : 0, message);
        messageGen++;
        messageDeadline = (uint64_t)SDL_GetTicks() + (uint64_t)sec * 1000;
    };
    auto showWarn = [&](const char* text) { showMessage(text, platform::BOOT_WARN_SEC); };
    if (sramBootWarn) showWarn(platform::kBootWarnSram);
    else if (scsiBootWarnId >= 0 && !opt.messageText[0]) { // --message の文を優先する
        char text[64];
        platform::scsiBootWarnText(scsiBootWarnId, text, sizeof text);
        showWarn(text);
    }

    HostMenu menuHost(opt, *m, disks, units);
    menuHost.padSaveBase = startCycles;
    menuHost.midiFault = midiFault;
    platform::Menu menu(menuHost);
    platform::Mixer mixer(menuHost);
    HostInput input(m->input(), opt.joyKeys, &menu, [&]() {
        menuHost.refreshProfiles();
        menu.open(runningSettings(opt), menuSavedSettings(opt));
        printf("menu: opened\n");
    }, &mixer);
    menuHost.input = &input;
    // --cyber-test で値を固定したポートには、ゲームコントローラの値を渡さない
    for (int i = 0; i < 2; i++) input.setCyber(i, opt.joy[i] == platform::JOY_CYBER && opt.cyberTest[i][0] < 0);
    for (int i = 0; i < 2; i++) {
        platform::SixMap map;
        if (platform::joySixButton(opt.joy[i]) && !map.set(opt.joyMap[i], opt.joy[i] == platform::JOY_MEGADRIVE))
            fprintf(stderr, "joy%d_map=%s: no such button on %s; ignored\n", i + 1, opt.joyMap[i], platform::joyDeviceName(opt.joy[i]));
        input.setSixButton(i, platform::joySixButton(opt.joy[i]), map);
    }
    input.setCyberFlags(cyberFlagsOf(opt));
    input.setCyberUsbDeadzone(opt.cyberUsbDeadzone);
    input.setCursorNumpad(&opt.cursorNumpad);
    input.setJoyMenuOk(&opt.joyMenuOk);
    input.setCyberDebug(opt.cyberDebug || getenv("PIX68K_CYBER_DEBUG") != nullptr);
    input.openConnectedPads();
    input.setMousePackets([&]() { return m->mouse().packets(); });
    input.setFullscreenToggle([&]() {
        video->setFullscreen(!video->fullscreen());
        printf("fullscreen: %s\n", video->fullscreen() ? "on" : "off");
    });
    input.setPadReset([&]() {
        m->powerOn();
        menuHost.padSaveBase = m->totalCycles();
        if (m->neptune()) hostEtherDropConnections(m->neptune()->link()); // NAT の古い接続を捨てる
        printf("gamepad Start, Select: reset\n");
    });
    input.setPadHint([&]() {
        // ほかの案内が出ていれば消さない (ベアメタル版の CKernel::ServicePadHint() と同じ)
        if (!padSaveMessage && platform::messageVisible(message, messageDeadline, (uint64_t)SDL_GetTicks())) return;
        showMessage(platform::kPadComboHint, platform::STATE_MESSAGE_SEC);
        padSaveMessage = true;
    });
    bool padSaved = false; // ゲームパッドでステートを保存した (止まっていた時間を数えないため)
    input.setPadSave([&]() {
        const int slot = menu.stateSlot();
        platform::StateSave r;
        r.result = platform::StateSave::BUSY;
        if (platform::padSaveReady(m->totalCycles(), menuHost.padSaveBase, m->cpuHz())) {
            // メニューを開いたときと同じく、止めている間に外の音源を鳴らし続けない
            if (hostMidi) (void)hostMidi->requestSilence();
            if (alsaMidi) alsaMidi->midiReset();
            r = menuHost.saveStateSlot(slot);
            padSaved = true;
        }
        // 断っただけなら、出ている案内 (起動の警告など) を消さない。前の保存の結果 (saved など) は置き換える
        if (r.result != platform::StateSave::BUSY || padSaveMessage || !platform::messageVisible(message, messageDeadline, (uint64_t)SDL_GetTicks())) {
            char text[64];
            platform::MenuText t(text, sizeof text);
            platform::stateSaveMessage(r, slot, t);
            showMessage(text, platform::STATE_MESSAGE_SEC);
            padSaveMessage = true;
        }
        printf("gamepad Select, Start: state %d %s\n", slot, r.result == platform::StateSave::OK ? "saved" : "not saved");
    });
    PressScript press(opt.press, opt.pressAfter);
    PadScript padPress(opt.padPress);
    int shownLeds = -1;
    char shownSources[48] = {};
    bool shownCapture = false;
    bool quit = false;
    bool menuWasOpen = false, mixerWasOpen = false;
    // メニューを開いていた間 (X68000 は止まっている) の時間、サイクル数 (ステートを読むと変わる)、フレーム数。終わるときに出す速さから除く
    uint64_t menuTicks = 0, menuCycles = 0, menuOpenTicks = 0, menuOpenCycles = 0;
    long menuFrames = 0;
    const auto countMenu = [&] {
        menuTicks += SDL_GetPerformanceCounter() - menuOpenTicks;
        menuCycles += m->totalCycles() - menuOpenCycles;
    };
    uint32_t mixerTicks = 0;
    // ミキサーの画面の直近 10 秒 (menuHost.tickSound()) は、X68000 の時間 (CPU のサイクル数) の 1 秒ごとに進める。
    platform::SoundRunTimer soundTimer;
    long frame = 0;
    x68k::MaxSpeed maxSpeed;
    // 画面の隅の数字 (osd=on / fps): 1 秒ごとに、その間に出したフレームの数と速さを数える。ホスト版は合成したフレームを
    // すべてそのまま出すので、合成した数と出した数は同じで、置き換わった数は 0。温度は出さない
    platform::OsdValue osdValue;
    unsigned osdEffMHz = 0; // 最高速モードの実効のクロック (platform::osdEffMHzShown())
    uint64_t osdTicks = baseTicks, osdCycles = baseCycles;
    long osdFrame = 0;
    for (; !quit && (opt.maxFrames < 0 || frame < opt.maxFrames); frame++) {
        const uint64_t frameTicks = SDL_GetPerformanceCounter(), frameCycles = m->totalCycles();
        padPress.step(frame);
        quit = input.poll();
        press.step(frame, input);
        input.setCyberFlags(cyberFlagsOf(opt)); // 設定メニューで変えたら、すぐに反映する
        input.tickCyber((unsigned long)frame);
        if (opt.holdKey && frame == opt.holdAfter) input.key((uint8_t)opt.holdKey, true); // --hold-key
        // ミキサー (#364)。X68000 は止めない
        if (mixer.isOpen() != mixerWasOpen) {
            mixerWasOpen = mixer.isOpen();
            printf("mixer: %s\n", mixerWasOpen ? "opened" : "closed");
            mixerTicks = SDL_GetTicks();
            if (!mixerWasOpen) input.refresh();
        }
        if (mixer.takeSave()) {
            const bool ok = menuHost.saveMixerVolumes();
            mixer.saved(ok);
            if (ok) printf("mixer: volumes saved\n");
        }
        if (mixerWasOpen && SDL_GetTicks() - mixerTicks >= 100) {
            mixerTicks = SDL_GetTicks();
            mixer.tick();
        }
        // 使える音源 (#310) はメニューで CD を入れ替えると変わるので、毎回作って比べる (短い文字列なので軽い)
        char sources[48];
        platform::soundSourcesLine(menuHost.sources(), sources, sizeof sources);
        if (m->keyboard().leds() != shownLeds || input.captured() != shownCapture || strcmp(sources, shownSources) != 0) {
            shownLeds = m->keyboard().leds();
            shownCapture = input.captured();
            memcpy(shownSources, sources, sizeof shownSources);
            char title[256];
            makeTitle((uint8_t)shownLeds, shownCapture, title, sizeof title, sources);
            video->setTitle(title);
        }
        // 効果は、メニューを開いている間も掛ける (メニューで変えると、すぐに見た目が変わる)
        video->setVideo(opt.videoScale, opt.videoFilter, opt.arcadeGlow);
        video->setScaleFilter(opt.scaleUp, opt.scaleDown);
        // Linux の midi_out=host: 出しきれずに残ったイベントを出し直す (X68000 を止めている間も。host/alsa_midi.cpp)
        if (alsaMidi) alsaMidi->idleWork();
        if (menu.isOpen()) {
            // メニューを開いている間は X68000 を止め、止めたときの画面にメニューを重ねて出す。
            // midi_out=host の外の音源は、止めた間も鳴り続けるので、開いたときに音を止める (ベアメタル版の uart と同じ)
            if (!menuWasOpen && hostMidi) (void)hostMidi->requestSilence();
            // Linux (host/alsa_midi.cpp) は音を作るのもこのスレッドなので、そのまま止めるバイトを送る
            if (!menuWasOpen && alsaMidi) alsaMidi->midiReset();
            if (!menuWasOpen) {
                menuOpenTicks = SDL_GetPerformanceCounter();
                menuOpenCycles = m->totalCycles();
            }
            menuFrames++;
            menuWasOpen = true;
            composeMenu(screen, renderer.width(), renderer.height(), overlay, menu, haveCg ? cg : nullptr,
                        haveCg ? sizeof cg : 0);
            video->setOsd(platform::OsdValue()); // メニューを開いている間は出さない
            video->setMessage(nullptr, messageGen);
            video->setMixer(nullptr);
            // 左右に並べた絵を出していたら (stereo=sbs)、メニューを重ねた絵を左右の目の両方に並べて出す
            int mw = 0, mh = 0;
            platform::StereoLayout ml;
            if (stereoWidth != 0 && video->outputSize(mw, mh))
                ml = platform::stereoWindowLayout(kMenuWidth, kMenuHeight, mw, mh, opt.videoScale == platform::VIDEO_SCALE_FULL,
                                                  kStereoPitch);
            if (ml.ok()) {
                platform::StereoSbs::composePair(overlay, overlay, kMenuWidth, kMenuWidth, kMenuHeight, stereoScreen,
                                                 kStereoPitch, ml);
                video->setStereo(true);
                video->present(stereoScreen, ml.width(), ml.height, kStereoPitch);
                // メニューを開いたまま終わったときの --screenshot も、左右に並べた絵を書く
                stereoWidth = ml.width();
                stereoHeight = ml.height;
                stereoShotW = mw;
                stereoShotH = mh;
                menuStereo = true;
            } else {
                menuStereo = false;
                video->setStereo(false);
                video->present(overlay, kMenuWidth, kMenuHeight, kMenuWidth);
            }
            scriptClock.menuDrawn(frame);
            menu.drawn(); // Load state の決定よけは、State のページを描き終えたときから数える
            if (!opt.noWait) SDL_Delay(16);
            continue;
        }
        if (menuWasOpen) {
            menuWasOpen = false;
            countMenu();
            menuStereo = false;
            // メニューでステートを読んだりリセットしたりしたあとは、前の目の絵と並べない
            // (最初に終わるフレームは使わない。上のほうに、読む前のラインが残っていることがある)。
            // そのほかで閉じたときは、目の絵を捨てない (捨てると、そろうまでの 2 フレームが 1 枚の絵で出て、HMD では
            // 左右の目に画面の別々の半分が見える)
            if (menuHost.machineChanged) {
                stereo.sbs.reset(1);
                input.resendJoysticks();
            }
            menuHost.machineChanged = false;
            if (menuHost.undoMissed) {
                showMessage(platform::kNoLoadUndo, platform::STATE_MESSAGE_SEC);
                padSaveMessage = true;
                menuHost.undoMissed = false;
            }
            stereo.takeReady();
            printf("menu: closed (%s)\n", menu.status());
            input.refresh();
            if (menu.restartRequested()) {
                restart = true;
                break;
            }
            if (menu.quitRequested()) break; // ウィンドウを閉じたときと同じ後始末をして終わる
            // 止めていた間は数えない
            baseTicks = SDL_GetPerformanceCounter();
            baseCycles = m->totalCycles();
            osdTicks = baseTicks;
            osdCycles = baseCycles;
            osdFrame = frame;
            osdValue = platform::OsdValue(); // 数え直すまで出さない (ベアメタル版と同じ)
        }
        if (padSaved) { // 止まっていた間は数えない (メニューを閉じたときと同じ)
            padSaved = false;
            baseTicks = SDL_GetPerformanceCounter();
            baseCycles = m->totalCycles();
            osdTicks = baseTicks;
            osdCycles = baseCycles;
            osdFrame = frame;
            osdValue = platform::OsdValue();
        }
        if (typing && frame >= opt.typeAfter && !mixer.isOpen()) {
            while (*typing && m->keyboard().queued() < x68k::Keyboard::QUEUE_SIZE / 2) m->keyboard().typeAscii(*typing++);
            if (!*typing) typing = nullptr;
        }
        const uint64_t cyclesBefore = m->totalCycles();
        m->runFrame();
        for (int d = 0; d < 2; d++) {
            if (!disks[d].image.takeBootChanged() || !opt.bootWarn) continue;
            char* real = realpath(disks[d].path, nullptr); // 相対パスやリンクで開き直しても同じものとみなす
            const bool first = bootWarnSeen.first(real ? real : disks[d].path, false);
            free(real);
            if (!first) continue;
            fprintf(stderr, "fd%d: the boot sector of %s was changed (boot_warn)\n", d, disks[d].path);
            showWarn(platform::kBootWarnFd[d]);
        }
        // ミキサーの画面の直近 10 秒は、runFrame() で進んだサイクル数だけを数える (ステートを読んで飛んだ分は入らない)
        if (soundTimer.add(platform::soundCyclesElapsed(cyclesBefore, m->totalCycles()), config.cpuHz)) menuHost.tickSound();
        if (opt.wav) {
            int n;
            while ((n = m->sound().ring().drain(audioBuf, 4096)) > 0) wav.write(audioBuf, n);
        }
        {
            const uint64_t now = SDL_GetPerformanceCounter();
            if (now - osdTicks >= freq) {
                platform::OsdStats st;
                const double emu = (double)(m->totalCycles() - osdCycles) / cpuHz;
                const double wall = (double)(now - osdTicks) / (double)freq;
                // 経過時間で割って 1 秒あたりにする (ベアメタル版と同じ)
                st.composedDeci = st.shownDeci = (unsigned)((double)(frame - osdFrame) * 10.0 / wall + 0.5);
                st.speedPct = (unsigned)(emu / wall * 100.0 + 0.5);
                // MPU とクロック (縦に並べるときのいちばん上。ベアメタル版と同じ)
                const m68k::CpuModel model = m->config().cpuModel;
                st.mpu = model == m68k::CpuModel::M68060 ? 68060 : model == m68k::CpuModel::M68030 ? 68030 : 68000;
                st.mpuMHz = (unsigned)((m->cpuHz() + 500000) / 1000000);
                // 最高速モードなら、実効のクロック (クロック × cpuSpeed() / 100)。ベアメタル版と同じ値を詰める
                // (ホスト版は横 1 行で、MPU の行は出さないので、今は表示に出ない)
                osdEffMHz = opt.maxSpeed ? platform::osdEffMHzShown(osdEffMHz, platform::osdEffKHz(m->cpuHz(), m->cpuSpeed()))
                                         : 0;
                st.effMHz = osdEffMHz;
                osdValue = platform::packOsd(st);
                osdTicks = now;
                osdCycles = m->totalCycles();
                osdFrame = frame;
            }
            video->setOsd(opt.osd ? osdValue : platform::OsdValue(), opt.osd == platform::OSD_MODE_FPS);
            video->setMessage(platform::messageVisible(message, messageDeadline, (uint64_t)SDL_GetTicks()) ? &message : nullptr,
                              messageGen);
            video->setMixer(&mixer.view());
        }
        // stereo=sbs: 左右の目の絵がそろっていれば、左右に並べた絵を出す (ウィンドウを表示とみなして並べる)
        stereoWidth = 0;
        int ow = 0, oh = 0;
        if (stereoOn && stereo.takeReady() && video->outputSize(ow, oh)) {
            // 上下の余白は入れない (縦に長いウィンドウでは SdlVideo::present() が上下を空ける)
            const platform::StereoLayout l = platform::stereoWindowLayout(
                stereo.sbs.width(), stereo.sbs.height(), ow, oh, opt.videoScale == platform::VIDEO_SCALE_FULL, kStereoPitch);
            if (l.ok()) {
                stereo.sbs.compose(stereoScreen, kStereoPitch, l);
                stereoWidth = l.width();
                stereoHeight = l.height;
                stereoShotW = ow;
                stereoShotH = oh;
            }
        }
        video->setStereo(stereoWidth != 0);
        if (stereoWidth != 0) video->present(stereoScreen, stereoWidth, stereoHeight, kStereoPitch);
        else video->present(screen, renderer.width(), renderer.height(), x68k::Renderer::MAX_WIDTH);
        if (fuk) logFukEvents(*fuk);
        if (opt.maxSpeed)
            maxSpeed.update(*m, (uint64_t)((double)(m->totalCycles() - frameCycles) * 1e6 / cpuHz),
                            (SDL_GetPerformanceCounter() - frameTicks) * 1000000 / freq);
        if (opt.noWait) continue;
        double emu = (double)(m->totalCycles() - baseCycles) / cpuHz;
        double wall = (double)(SDL_GetPerformanceCounter() - baseTicks) / (double)freq;
        if (emu > wall && fuk) {
            // FUK を使う間は、待ちの最後の 2 ms を回って待つ。寝過ごすと X68000 が実時間より遅れ、そのあと速く動いて
            // 追いつく間に、FUK から届いたバイトを渡す時刻に間に合わなくなる (docs/fuk.md の「Read のデータを渡す時刻」)。
            // 一度でも 1 ms を超えて寝過ごしたら、そのあとは眠らずに回って待つ (Mac で 15 ms 眠ると 120 ms 後に戻ったことがある)
            const double left = emu - wall;
            if (!fukSpin && left > 0.002) {
                const uint32_t ms = (uint32_t)((left - 0.002) * 1000.0);
                const uint64_t t0 = SDL_GetPerformanceCounter();
                SDL_Delay(ms);
                const double slept = (double)(SDL_GetPerformanceCounter() - t0) / (double)freq;
                if (slept > ms / 1000.0 + 0.001) {
                    fukSpin = true;
                    fprintf(stderr, "fuk: SDL_Delay(%u) took %.1f ms; waiting by spinning from now on\n", ms, slept * 1000.0);
                }
            }
            const uint64_t until = baseTicks + (uint64_t)(emu * (double)freq);
            while (SDL_GetPerformanceCounter() < until) {
            }
        } else if (emu > wall) {
            SDL_Delay((uint32_t)((emu - wall) * 1000.0));
        } else if (wall - emu > 0.25) {
            // 大きく遅れたら (ホストが重い、ウィンドウを動かしていたなど) 追いつこうとせずに基準を取り直す
            baseTicks = SDL_GetPerformanceCounter();
            baseCycles = m->totalCycles();
        }
    }
    if (opt.cpuDiagnostics) printCpuDiagnostics(*m);
    if (menuWasOpen) countMenu(); // メニューを開いたまま終わった
    double emuSec = (double)(m->totalCycles() - startCycles - menuCycles) / cpuHz;
    double wallSec = (double)(SDL_GetPerformanceCounter() - startTicks - menuTicks) / (double)freq;
    printf("%ld frames: emulated %.3f s, wall %.3f s (%.1f%% of real time), %.2f frames/s emulated", frame, emuSec,
           wallSec, wallSec > 0 ? emuSec / wallSec * 100.0 : 0.0, emuSec > 0 ? (frame - menuFrames) / emuSec : 0.0);
    if (menuFrames > 0) printf(" (menu: %ld frames, %.3f s, not counted)", menuFrames, (double)menuTicks / (double)freq);
    printf("\n");
    for (int i = 0; i < 2; i++)
        if (opt.cyberTest[i][0] >= 0)
            printf("joystick %d: Cyber Stick: %u transfers, speed %d\n", i + 1, m->ppi().stickTransfers(i), m->ppi().stickSpeed(i));
    if (fuk) {
        logFukEvents(*fuk);
        while (fuk->flushEvents()) logFukEvents(*fuk);
        logFukEvents(*fuk);
        const x68k::Fuk::Stats& st = fuk->stats();
        printf("fuk: %u reads (reply in %llu us on average, %u us at most), %u read frames, %u write frames; "
               "waited %u times (%llu us, %u timed out), yielded %llu us; %u timeouts, %u links, %u stray bytes, %u cancelled writes, "
               "%u refused writes, %u events not logged\n",
               st.reads, (unsigned long long)(st.replies ? st.replyUs / st.replies : 0), st.replyMaxUs, st.readFrames,
               st.writeFrames, st.waits, (unsigned long long)st.waitUs, st.waitTimeouts, (unsigned long long)st.yieldUs,
               st.timeouts, st.links, st.stray, st.cancelledWrites, st.refusedWrites, fuk->eventsDropped());
        printf("fuk: stray bytes: %u port 1, %u late result, %u unknown port 2, %u 'W', %u 'w', %u 'R'; odd replies: %u early, "
               "%u result, %u PCN, %u status, %u sync\n", st.strays[0], st.strays[1], st.strays[2], st.strays[3], st.strays[4],
               st.strays[5], st.odd[0], st.odd[1], st.odd[2], st.odd[3], st.odd[4]);
        // DMA の Read を届いた時刻の間隔で渡したもの (#320)。late は、渡す時刻より 64 us を超えて遅れて届いたバイトのあった Read
        printf("fuk: %u timed reads, lead %llu us in all, %u late (%u us at most), %u stamps dropped\n", st.timedReads,
               (unsigned long long)st.leadUs, st.lateReads, st.lateMaxUs, fukLink ? fukLink->droppedStamps() : 0u);
    }
    if (opt.maxSpeed) {
        // 060turbo の 100% は、命令のサイクル数が選んだクロックの実機の 68060 と同じという意味 (m68k/cpu060_cycles.inc)
        if (opt.cpu == 68060)
            printf("max speed: %d%% of a real 68060 (%u MHz)\n", m->cpuSpeed(), (unsigned)(cpuHz / 1000000));
        else printf("max speed: %d%% of %u MHz\n", m->cpuSpeed(), (unsigned)(cpuHz / 1000000));
    }
    if (audioDev) {
        SDL_CloseAudioDevice(audioDev);
        printf("audio: %u underrun(s)\n", m->sound().ring().underruns());
    }
    if (opt.wav) {
        printf("wav: %u frames to %s\n", wav.frames(), opt.wav);
        wav.close();
    }
    // 音の大きさ (x68k::Sound::takeLevels())。MIDI の音源が鳴ったか、足して 16 ビットを超えて止めたフレームがあるときだけ出す
    {
        menuHost.takeSound();
        const x68k::Sound::Levels lv = menuHost.levelsSeen;
        if (lv.midi != 0 || lv.clipped != 0)
            printf("sound level: peak %u before MIDI, MIDI peak %u (of 32767), %u frame(s) clipped after the mix\n",
                   (unsigned)lv.base, (unsigned)lv.midi, (unsigned)lv.clipped);
        // 音源ごとの最大と、足したあと (MIDI の音源を足す前) に止めた数、MIDI の音源の出力が上限に届いた数、捨てた数。
        // 音が出たときだけ出す
        if (lv.mix != 0 || lv.midi != 0 || lv.dropped != 0)
            printf("sound sources: OPM peak %u, ADPCM %u, Mercury PCM %u, YMF288 %u, sum %u (of 32767); %u sample(s) clipped before MIDI, "
                   "%u MIDI frame(s) at full scale, %u frame(s) dropped\n",
                   (unsigned)lv.opm, (unsigned)lv.adpcm, (unsigned)lv.mercury, (unsigned)lv.opn, (unsigned)lv.mix, (unsigned)lv.mixClipped,
                   (unsigned)lv.midiFull, (unsigned)lv.dropped);
    }

    if (opt.dumpText && haveCg) {
        static char text[x68k::TEXT_ROWS][x68k::TEXT_COLS + 1];
        x68k::readTextScreen(m->video(), cg, text);
        for (int row = 0; row < x68k::TEXT_ROWS; row++) printf("|%s\n", text[row]);
    }
    bool ts6bgaShotFailed = false; // 書けなければ終了コードを 1 にする
    if (opt.ts6bgaScreenshot && m->ts6bga() && !restart) { // メニューの Restart では書かない (本当に終わるときに書く)
        // 幅は CR1 から最大 2048、高さは最大 1024 ドット (バッファは 2048x2048 で足りる)
        std::vector<uint8_t> rgb(2048u * 2048u * 3u);
        int w = 0, h = 0;
        ts6bgaShotFailed = true;
        if (!m->ts6bga()->snapshotRgb(rgb.data(), (unsigned)rgb.size(), w, h) || w <= 0 || h <= 0) {
            fprintf(stderr, "--ts6bga-screenshot: cannot take the TS-6BGA screen\n");
        } else if (FILE* f = fopen(opt.ts6bgaScreenshot, "wb")) {
            bool ok = fprintf(f, "P6\n%d %d\n255\n", w, h) > 0;
            ok = fwrite(rgb.data(), 3, (size_t)w * h, f) == (size_t)w * h && ok;
            ok = fclose(f) == 0 && ok;
            if (ok)
                printf("ts6bga screenshot %dx%d: %s\n", w, h, opt.ts6bgaScreenshot);
            else
                fprintf(stderr, "--ts6bga-screenshot: cannot write %s\n", opt.ts6bgaScreenshot);
            ts6bgaShotFailed = !ok;
        } else {
            fprintf(stderr, "--ts6bga-screenshot: cannot open %s: %s\n", opt.ts6bgaScreenshot, strerror(errno));
        }
    }
    if (opt.screenshot && menu.isOpen() && !(menuStereo && stereoWidth != 0)) {
        // メニューを開いたまま終わったときは、メニューを重ねた画面を書き出す
        writePpm(overlay, kMenuWidth, kMenuWidth, kMenuHeight, opt.screenshot);
        printf("screenshot %dx%d (menu): %s\n", kMenuWidth, kMenuHeight, opt.screenshot);
    } else if (opt.screenshot && stereoWidth != 0) {
        // 画面に出ているとおり (ウィンドウの大きさ、縦に長いウィンドウなら上下に余白) に書く
        std::vector<uint32_t> shot((size_t)stereoShotW * stereoShotH);
        platform::stereoToWindow(stereoScreen, kStereoPitch, stereoWidth, stereoHeight, shot.data(), stereoShotW, stereoShotH,
                                 opt.videoScale == platform::VIDEO_SCALE_FULL);
        writePpm(shot.data(), stereoShotW, stereoShotW, stereoShotH, opt.screenshot);
        printf("screenshot %dx%d (stereo=sbs): %s\n", stereoShotW, stereoShotH, opt.screenshot);
    } else if (opt.screenshot && renderer.width() > 0 && renderer.height() > 0) {
        writePpm(screen, x68k::Renderer::MAX_WIDTH, renderer.width(), renderer.height(), opt.screenshot);
        printf("screenshot %dx%d: %s\n", renderer.width(), renderer.height(), opt.screenshot);
    }
    if (saveSram && m->sramDirty()) {
        size_t size = 0; // 動いている間に、同じ名前で SRAM でないファイルができていないかも見る
        if (readSram(opt.sram, nullptr, size) == SramFile::BAD)
            fprintf(stderr, "SRAM: %s is no longer a valid SRAM file; not saved\n", opt.sram);
        else if (saveFile(opt.sram, m->sram(), x68k::Machine::SRAM_SIZE)) printf("SRAM saved: %s\n", opt.sram);
        else perror(opt.sram);
        m->clearSramDirty();
    }
    for (int d = 0; d < 2; d++) unloadDisk(*m, d, disks[d], opt.writeBack);
    if (hdData) {
        if (hd.dirty()) {
            if (!opt.writeBack) printf("hard disk %s was written, but not saved (use --write-back)\n", opt.hdfPath);
            else if (saveFile(opt.hdfPath, hdData, hdSize)) printf("hard disk saved: %s\n", opt.hdfPath);
            else perror(opt.hdfPath);
        }
        m->attachSasi(0, nullptr);
        hd.unload();
        free(hdData);
    }
    for (int id = 0; id < 8; id++) {
        ScsiUnit& u = units[id];
        if (!u.data) continue;
        if (u.image.dirty()) {
            if (!opt.writeBack) printf("SCSI disk %s was written, but not saved (use --write-back)\n", u.path);
            else if (saveFile(u.path, u.data, u.size)) printf("SCSI disk saved: %s\n", u.path);
            else perror(u.path);
        }
        m->attachScsiEx(id, nullptr);
        m->attachScsi(id, nullptr);
        u.image.unload();
        free(u.data);
        delete u.toc;
        u.toc = nullptr;
        u.data = nullptr;
    }
    m->setLineListener(nullptr);
    opt.fullscreen = video->fullscreen(); // メニューの Restart で作り直したウィンドウも、同じ状態で開く
    delete video;
    free(stereoScreen);
    free(stereoEyes[0]);
    free(stereoEyes[1]);
    free(screen);
    free(overlay);
    delete m;
    if (restart && menuHost.switchProfile()) {
        platform::copyString(opt.profile, sizeof opt.profile, menuHost.nextProfile());
        printf("restarting with %s%s\n", opt.profile[0] ? "profile " : "pix68k.cfg", opt.profile);
        return kSwitchProfile;
    }
    if (restart) {
        // メニューで選んだ設定で作り直す (main() がもう一度 runMachine() を呼ぶ)
        applyRestartSettings(menuHost.restartSettings(), opt);
        opt.menuSettings = menuHost.restartSettings();
        opt.press[0] = 0; // --press は最初の起動だけ
        printf("restarting with the new settings");
        if (opt.profile[0]) printf(" (profile %s)", opt.profile);
        printf("\n");
        return kRestart;
    }
    return ts6bgaShotFailed ? 1 : 0;
}

void usage(const char* argv0) {
    fprintf(stderr,
            "usage: %s [-r romdir] [-0 fd0] [-1 fd1] [-h hdf] [--write-back | --read-only] [--frames N] [--no-wait]\n"
            "          [--sram file | --sram-dir dir | --no-sram] [--screenshot out.ppm] [--type text] [--type-after N]\n"
            "          [--no-audio] [--wav out.wav] [--time seconds] [--cpu-diagnostics] [--dump-text] [--test-pattern] [--joy-keys] [--joy-menu-ok circle|cross] [--clock 10|16|24|25..196]\n"
            "          [--sram-memsize fix|keep] [--sram-boot keep|std|hdN|scsiN|2hdN|rom$ADDR|ram$ADDR] [--cpu 68000|68030|68060] [--ipl file] [--high-mem MB]\n"
            "          [--local-mem MB] [--ram MB] [--max-speed] [--scsi-ex | --no-scsi-ex] [--scsi-ex-rom file]\n"
            "          [--speed060 percent] [--max-speed-limit percent] [--bus-sync-sprite] [--fc2-cut] [--internal-scsi auto|on|off] [--ts6bga 0|1|2] [--ts6bga-screenshot out.ppm]\n"
            "          [--sc id file]... [--cd file] [--cd-id id] [--fpu-board [1|2]] [--mercury] [--mercury-rhythm dir] [--sprite-ram 32k|64k] [--stereo off|sbs] [--stereo-swap | --no-stereo-swap] [--window-size WxH] [--fullscreen] [--video-scale off|integer|aspect|full] [--arcade-crt-glow normal|strong] [--video-filter none|scanline,curve,mask|" PIX68K_ARCADE_CRT_VALUE "] [--osd on|fps|off] [--boot-warn | --no-boot-warn] [--fpu | --no-fpu] [--cursor-numpad | --no-cursor-numpad] [--cyber-usb-deadzone percent] [--fuk-lead us] [--scale-up nearest|linear|sharp] [--scale-down nearest|linear|area] [--config file] [--profile name] [--image-dir dir]\n"
            "          [--neptune] [--neptune-link echo|loopback|pcap:IF|tap:NAME|nat] [--neptune-mac MAC]\n"
            "          [--rs232c off|tcp:PORT|tcp:ADDR:PORT] [--fuk off|on|PORT_A,PORT_B] [--fuk-read drive out.xdf]\n"
            "          [--midi] [--midi-sf2 file.sf2] [--midi-voices N] [--midi-out sf2|mt32|sc55|host|none] [--vol name=dB]...\n"
            "          [--midi-mt32-ctrl control.rom] [--midi-mt32-pcm pcm.rom] [--midi-sc55 dir] [--midi-host-port list|N|name]\n"
            "          [--midi-uart-family gs|mt32] [--midi-delay ms] [--midi-dump file]\n"
            "          [--state-dir dir] [--press keys] [--press-after N] [--pad-press list]\n",
            argv0);
}

bool parseCount(const char* s, long& out) {
    char* end;
    out = strtol(s, &end, 10);
    return *s && *end == 0 && out >= 0;
}

// 値の検査 (コマンドラインと設定ファイルで共通)。正しくなければ false
bool parseRange(const char* s, int lo, int hi, int& out) {
    char* end;
    long v = strtol(s, &end, 10);
    if (!*s || *end || v < lo || v > hi) return false;
    out = (int)v;
    return true;
}

} // namespace

// --sram と --sram-dir の値を写す。空か、入りきらなければ false (ほかの保存先を使わないよう、誤りにする)
static bool sramArg(const char* value, char* out, size_t size) {
    return value[0] != 0 && (size_t)snprintf(out, size, "%s", value) < size;
}

// コマンドラインを読んで動かす。profile が nullptr でなければ、--profile の代わりにそれを使う (空なら組み合わせなし。
// メニューの「Boot profile」で切り替えたとき)。kSwitchProfile を返すときは、nextProfile に次の組み合わせを入れる
static int runWithArgs(int argc, char** argv, const char* profile, char* nextProfile, size_t nextSize) {
    static Options opt;
    const bool fullscreen = opt.fullscreen; // 前の組み合わせで動かしたウィンドウの状態 (runMachine() が入れる)
    opt = Options();
    const char* home = getenv("HOME");
#ifdef _WIN32
    if (!home) home = getenv("USERPROFILE");
#endif
    snprintf(opt.romDir, sizeof opt.romDir, "%s/.cache/pix68k/rom", home ? home : ".");
    snprintf(opt.stateDir, sizeof opt.stateDir, "%s/.cache/pix68k", home ? home : ".");
    // 設定ファイル (--config) と組み合わせ (--profile) を先に読む (コマンドラインのほうを優先する)。ほかのオプションの値 (--type "--config" など) を
    // 拾わないよう、値を取るオプションはその値を飛ばす
    static const char* const kTakesValue[] = {
        "--frames", "-r", "-0", "-1", "-h", "--sram", "--sram-dir", "--screenshot", "--type", "--type-after", "--wav", "--time",
        "--sram-memsize", "--sram-boot", "--cpu", "--ipl", "--high-mem", "--local-mem", "--ram", "--clock", "--scsi-ex-rom",
        "--cd", "--cd-id", "--image-dir", "--state-dir", "--press", "--press-after", "--pad-press", "--midi-sf2", "--midi-voices", "--vol", "--midi-out",
        "--midi-mt32-ctrl", "--midi-mt32-pcm", "--midi-sc55", "--midi-host-port", "--mercury-rhythm", "--midi-dump", "--midi-uart-family", "--midi-delay", "--speed060",
        "--max-speed-limit", "--scale-up", "--scale-down", "--video-filter", "--video-scale", "--arcade-crt-glow", "--osd", "--cyber-usb-deadzone", "--fuk-lead", "--window-size", "--message", "--message-sec", "--message-dump", "--profile", "--sprite-ram", "--ts6bga",
        "--ts6bga-screenshot", "--internal-scsi", "--cpu32-core", "--cpu060-wait", "--joy-menu-ok"};
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--sc")) {
            i += 2;
            continue;
        }
        if (!strcmp(argv[i], "--profile") && i + 1 < argc) {
            snprintf(opt.profile, sizeof opt.profile, "%s", argv[i + 1]);
            i++;
            continue;
        }
        bool skip = false;
        for (const char* o : kTakesValue) skip = skip || !strcmp(argv[i], o);
        if (skip) {
            i++;
            continue;
        }
        if (strcmp(argv[i], "--config") != 0 || i + 1 >= argc) continue;
        if ((size_t)snprintf(opt.config, sizeof opt.config, "%s", argv[i + 1]) >= sizeof opt.config) {
            fprintf(stderr, "--config: the path is too long\n"); // 切れた名前の、別の設定ファイルを読まない
            return 2;
        }
        i++;
    }
    if (profile) snprintf(opt.profile, sizeof opt.profile, "%s", profile);
    // 設定ファイルは絶対パスにしておく。設定の値のパス (設定ファイルのディレクトリから) が絶対パスになり、メニューの値
    // (--image-dir からの相対パス) と見分けられる
    absolutePath(opt.config, sizeof opt.config);
    if (opt.profile[0] && !opt.config[0]) {
        fprintf(stderr, "--profile needs --config (the profile is pix68k-NAME.cfg next to it)\n");
        return 2;
    }
    if (opt.config[0] && !readConfigFile(opt)) return 2;
    const platform::Settings beforeCommandLine = settingsWithFullPaths(opt);
    bool clockGiven = false; // --clock を書いた (CPU に合わなければ警告する)
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        bool hasArg = i + 1 < argc;
        if ((!strcmp(a, "--config") || !strcmp(a, "--profile")) && hasArg) {
            i++; // 上で読んだ
        } else if (!strcmp(a, "--image-dir") && hasArg) {
            snprintf(opt.imageDir, sizeof opt.imageDir, "%s", argv[++i]);
        } else if (!strcmp(a, "--state-dir") && hasArg) {
            snprintf(opt.stateDir, sizeof opt.stateDir, "%s", argv[++i]);
        } else if (!strcmp(a, "--press") && hasArg) {
            snprintf(opt.press, sizeof opt.press, "%s", argv[++i]);
        } else if (!strcmp(a, "--pad-press") && hasArg) {
            opt.padPress = argv[++i];
        } else if (!strcmp(a, "--press-after") && hasArg) {
            if (!parseCount(argv[++i], opt.pressAfter)) {
                fprintf(stderr, "--press-after: not a number: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--scsi-ex")) {
            opt.scsiEx = true;
        } else if (!strcmp(a, "--no-scsi-ex")) {
            opt.scsiEx = false; // 設定ファイルの scsi_ex=on を打ち消す
        } else if (!strcmp(a, "--fpu-board")) {
            // 続く引数がちょうど 1 か 2 なら枚数として読む (ほかの引数はみな - で始まるので、取り違えない)
            opt.fpuBoard = 1;
            if (hasArg && (!strcmp(argv[i + 1], "1") || !strcmp(argv[i + 1], "2"))) opt.fpuBoard = argv[++i][0] - '0';
        } else if (!strcmp(a, "--cpu32-core") && hasArg) {
            platform::Settings t;
            if (platform::applySetting(t, "cpu32_core", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--cpu32-core: %s: want prev or yac68k\n", argv[i]);
                return 1;
            }
            opt.cpu32Core = t.cpu32Core;
        } else if (!strcmp(a, "--cpu060-wait") && hasArg) {
            platform::Settings t;
            if (platform::applySetting(t, "cpu060_wait", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--cpu060-wait: %s: want estimate, none or 7 numbers (ns) separated by commas\n", argv[i]);
                return 1;
            }
            platform::copyString(opt.cpu060Wait, sizeof opt.cpu060Wait, t.cpu060Wait);
        } else if (!strcmp(a, "--no-fpu")) {
            opt.fpu030 = false;
        } else if (!strcmp(a, "--fpu")) {
            opt.fpu030 = true; // 設定ファイルの fpu030=off を打ち消す
        } else if (!strcmp(a, "--no-fpu-board")) {
            opt.fpuBoard = 0;
        } else if (!strcmp(a, "--mercury") || !strcmp(a, "--no-mercury")) {
            opt.mercury = a[2] == 'm';
        } else if (!strcmp(a, "--cursor-numpad") || !strcmp(a, "--no-cursor-numpad")) {
            opt.cursorNumpad = a[2] == 'c';
        } else if (!strcmp(a, "--cyber-swap")) {
            opt.cyberSwap = true;
        } else if (!strcmp(a, "--cyber-invert-y")) {
            opt.cyberInvertY = true;
        } else if (!strcmp(a, "--hold-key") && hasArg) { // 試験用: USAGE:N。N 回めから、usage (16 進) のキーを押したままにする
            unsigned u = 0;
            long n = 0;
            if (sscanf(argv[++i], "%x:%ld", &u, &n) != 2 || u == 0 || u > 0xff || n < 0) {
                fprintf(stderr, "--hold-key: must be USAGE:N (hex usage, count): %s\n", argv[i]);
                return 2;
            }
            opt.holdKey = (int)u;
            opt.holdAfter = n;
        } else if (!strcmp(a, "--cyber-debug")) {
            opt.cyberDebug = true;
        } else if (!strcmp(a, "--cyber-test") && hasArg) {
            int port = 0, y = 0, x = 0, t = 0;
            unsigned b = 0;
            if (sscanf(argv[++i], "%d:%d,%d,%d,%x", &port, &y, &x, &t, &b) != 5 || port < 1 || port > 2 || (y | x | t) < 0 ||
                y > 255 || x > 255 || t > 255 || b > 0x3ff) {
                fprintf(stderr, "--cyber-test: must be P:Y,X,T,B (P 1-2, Y X T 0-255, B hex 0-3ff): %s\n", argv[i]);
                return 2;
            }
            opt.cyberTest[port - 1][0] = y, opt.cyberTest[port - 1][1] = x, opt.cyberTest[port - 1][2] = t;
            opt.cyberTest[port - 1][3] = (int)b;
        } else if ((!strcmp(a, "--joy1") || !strcmp(a, "--joy2")) && hasArg) { // 設定ファイルの joy1= / joy2= と同じ値
            platform::Settings tmp;
            const int port = a[5] - '1';
            if (platform::applySetting(tmp, a + 2, argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "%s: must be digital, cyber, capcom or megadrive: %s\n", a, argv[i]);
                return 2;
            }
            opt.joy[port] = tmp.joy[port];
        } else if ((!strcmp(a, "--joy1-map") || !strcmp(a, "--joy2-map")) && hasArg) { // 設定ファイルの joy1_map= / joy2_map= と同じ値
            platform::Settings tmp;
            const int port = a[5] - '1';
            if (platform::applySetting(tmp, port ? "joy2_map" : "joy1_map", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "%s: must be like \"right:b down:c left:a up:b*\": %s\n", a, argv[i]);
                return 2;
            }
            platform::copyString(opt.joyMap[port], sizeof opt.joyMap[port], tmp.joyMap[port]);
        } else if (!strcmp(a, "--sprite-ram") && hasArg) { // 設定ファイルの sprite_ram= と同じ値
            platform::Settings tmp;
            if (platform::applySetting(tmp, "sprite_ram", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--sprite-ram: must be 32k or 64k: %s\n", argv[i]);
                return 2;
            }
            opt.spriteRam = tmp.spriteRam != 0;
        } else if (!strcmp(a, "--stereo") && hasArg) { // 設定ファイルの stereo= と同じ値
            platform::Settings tmp;
            if (platform::applySetting(tmp, "stereo", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--stereo: must be off or sbs: %s\n", argv[i]);
                return 2;
            }
            opt.stereo = tmp.stereo;
        } else if (!strcmp(a, "--stereo-swap") || !strcmp(a, "--no-stereo-swap")) {
            opt.stereoSwap = a[2] == 's';
        } else if (!strcmp(a, "--mercury-rhythm") && hasArg) {
            snprintf(opt.mercuryRhythm, sizeof opt.mercuryRhythm, "%s", argv[++i]);
            opt.mercury = true;
        } else if (!strcmp(a, "--neptune") || !strcmp(a, "--no-neptune")) {
            opt.neptune = a[2] == 'n' && a[3] == 'e';
        } else if (!strcmp(a, "--neptune-link") && hasArg) {
            platform::copyString(opt.neptuneLink, sizeof opt.neptuneLink, argv[++i]);
            opt.neptune = true;
        } else if (!strcmp(a, "--midi") || !strcmp(a, "--no-midi")) {
            opt.midi = a[2] == 'm';
        } else if (!strcmp(a, "--midi-sf2") && hasArg) {
            snprintf(opt.midiSf2, sizeof opt.midiSf2, "%s", argv[++i]);
            opt.midi = true;
            opt.midiOut = 0;
        } else if ((!strcmp(a, "--midi-mt32-ctrl") || !strcmp(a, "--midi-mt32-pcm")) && hasArg) {
            const bool ctrl = a[12] == 'c';
            char* dst = ctrl ? opt.midiMt32Ctrl : opt.midiMt32Pcm;
            snprintf(dst, sizeof opt.midiMt32Ctrl, "%s", argv[++i]);
            opt.midi = true;
            opt.midiOut = 3;
        } else if (!strcmp(a, "--midi-sc55") && hasArg) {
            snprintf(opt.midiSc55, sizeof opt.midiSc55, "%s", argv[++i]);
            opt.midi = true;
            opt.midiOut = 4;
        } else if (!strcmp(a, "--window-size") && hasArg) {
            int w = 0, h = 0;
            char tail = 0;
            if (sscanf(argv[++i], "%5dx%5d%c", &w, &h, &tail) != 2 || w < 320 || h < 240 || w > 7680 || h > 4320) {
                fprintf(stderr, "--window-size: want WxH from 320x240 to 7680x4320, e.g. 1280x960: %s\n", argv[i]);
                return 2;
            }
            opt.windowW = w;
            opt.windowH = h;
        } else if (!strcmp(a, "--fullscreen")) {
            opt.fullscreen = true;
        } else if ((!strcmp(a, "--video-filter") || !strcmp(a, "--video-scale") || !strcmp(a, "--arcade-crt-glow") || !strcmp(a, "--osd") ||
                    !strcmp(a, "--cyber-usb-deadzone") || !strcmp(a, "--fuk-lead")) &&
                   hasArg) {
            // 設定ファイルと同じ値。キーはオプション名の「-」を「_」にしたもの (video_filter、cyber_usb_deadzone など)
            char key[32];
            snprintf(key, sizeof key, "%s", a + 2);
            for (char* p = key; *p; p++)
                if (*p == '-') *p = '_';
            platform::Settings tmp;
            if (platform::applySetting(tmp, key, argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "%s: bad value (same values as %s= in the config file): %s\n", a, key, argv[i]);
                return 2;
            }
            if (!strcmp(key, "video_filter")) opt.videoFilter = tmp.videoFilter;
            else if (!strcmp(key, "arcade_crt_glow")) opt.arcadeGlow = tmp.arcadeGlow;
            else if (!strcmp(key, "video_scale")) opt.videoScale = tmp.videoScale;
            else if (!strcmp(key, "osd")) opt.osd = tmp.osd;
            else if (!strcmp(key, "cyber_usb_deadzone")) opt.cyberUsbDeadzone = tmp.cyberUsbDeadzone;
            else opt.fukLead = tmp.fukLead;
        } else if ((!strcmp(a, "--scale-up") || !strcmp(a, "--scale-down")) && hasArg) {
            const bool up = a[8] == 'u';
            platform::Settings tmp;
            if (platform::applySetting(tmp, up ? "scale_up" : "scale_down", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "%s: want %s: %s\n", a, up ? "nearest, linear or sharp" : "nearest, linear or area", argv[i]);
                return 2;
            }
            if (up) opt.scaleUp = tmp.scaleUp;
            else opt.scaleDown = tmp.scaleDown;
        } else if (!strcmp(a, "--midi-host-port") && hasArg) {
            if (!strcmp(argv[i + 1], "list")) { // 出力デバイスの一覧を出して終わる
                if (!listHostMidiPorts(stdout)) fprintf(stderr, "--midi-host-port list: not available in this build (no ALSA)\n");
                return 0;
            }
            snprintf(opt.midiHostPort, sizeof opt.midiHostPort, "%s", argv[++i]);
            opt.midi = true;
            opt.midiOut = 5;
        } else if (!strcmp(a, "--midi-out") && hasArg) {
            platform::Settings tmp;
            if (platform::applySetting(tmp, "midi_out", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--midi-out: want sf2, mt32, sc55, host, uart or none: %s\n", argv[i]);
                return 2;
            }
            opt.midiOut = tmp.midiOut;
        } else if (!strcmp(a, "--midi-delay") && hasArg) {
            char* end = nullptr;
            const long v = strtol(argv[++i], &end, 10);
            opt.midiDelay = (int)v;
            if (end == argv[i] || *end != 0 || v < 0 || v > 500) {
                fprintf(stderr, "--midi-delay: want 0-500 (ms): %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--midi-dump") && hasArg) {
            snprintf(opt.midiDump, sizeof opt.midiDump, "%s", argv[++i]);
        } else if (!strcmp(a, "--midi-uart-family") && hasArg) {
            platform::Settings tmp;
            if (platform::applySetting(tmp, "midi_uart_family", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--midi-uart-family: want gs or mt32: %s\n", argv[i]);
                return 2;
            }
            opt.midiUartFamily = tmp.midiUartFamily;
        } else if (!strcmp(a, "--vol") && hasArg) {
            // --vol opm=-6 のように書く。名前と値は設定ファイルの vol_opm=-6 と同じ
            const char* eq = strchr(argv[++i], '=');
            char key[32];
            platform::Settings tmp;
            const size_t n = eq ? (size_t)(eq - argv[i]) : 0;
            bool ok = eq != nullptr && n > 0 && n + 5 <= sizeof key;
            if (ok) {
                snprintf(key, sizeof key, "vol_%.*s", (int)n, argv[i]);
                const platform::SettingKey* k = platform::findSettingKey(key);
                ok = k != nullptr && k->offset >= offsetof(platform::Settings, volume) &&
                     platform::applySetting(tmp, key, eq + 1) == platform::SettingResult::OK;
                if (ok) {
                    const size_t idx = (k->offset - offsetof(platform::Settings, volume)) / sizeof(int);
                    opt.volume[idx] = tmp.volume[idx];
                }
            }
            if (!ok) {
                fprintf(stderr, "--vol: want opm|adpcm|mercury|ymf288|midi|cd|master=dB (-40..12 or off): %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--midi-voices") && hasArg) {
            if (!parseRange(argv[++i], 4, 256, opt.midiVoices)) {
                fprintf(stderr, "--midi-voices: want 4..256: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--rs232c") && hasArg) {
            platform::copyString(opt.rs232c, sizeof opt.rs232c, argv[++i]);
        } else if (!strcmp(a, "--fuk") && hasArg) {
            platform::copyString(opt.fuk, sizeof opt.fuk, argv[++i]);
        } else if (!strcmp(a, "--fuk-read") && i + 2 < argc) {
            if (!parseRange(argv[i + 1], 0, 3, opt.fukReadDrive)) {
                fprintf(stderr, "--fuk-read: drive must be 0..3: %s\n", argv[i + 1]);
                return 2;
            }
            opt.fukReadPath = argv[i + 2];
            i += 2;
        } else if (!strcmp(a, "--neptune-mac") && hasArg) {
            platform::copyString(opt.neptuneMac, sizeof opt.neptuneMac, argv[++i]);
        } else if (!strcmp(a, "--scsi-ex-rom") && hasArg) {
            snprintf(opt.scsiExRom, sizeof opt.scsiExRom, "%s", argv[++i]);
            opt.scsiEx = true;
        } else if (!strcmp(a, "--sc") && i + 2 < argc) {
            int id;
            if (!parseRange(argv[i + 1], 0, 6, id)) {
                fprintf(stderr, "--sc: SCSI ID must be 0..6: %s\n", argv[i + 1]);
                return 2;
            }
            snprintf(opt.sc[id], sizeof opt.sc[id], "%s", argv[i + 2]);
            i += 2;
        } else if (!strcmp(a, "--cd") && hasArg) {
            snprintf(opt.cd, sizeof opt.cd, "%s", argv[++i]);
        } else if (!strcmp(a, "--cd-id") && hasArg) {
            if (!parseRange(argv[++i], 0, 6, opt.cdId)) {
                fprintf(stderr, "--cd-id: must be 0..6: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--frames") && hasArg) {
            if (!parseCount(argv[++i], opt.maxFrames)) {
                fprintf(stderr, "--frames: not a number: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "-r") && hasArg) {
            snprintf(opt.romDir, sizeof opt.romDir, "%s", argv[++i]);
        } else if (!strcmp(a, "-0") && hasArg) {
            snprintf(opt.diskPath[0], sizeof opt.diskPath[0], "%s", argv[++i]);
        } else if (!strcmp(a, "-1") && hasArg) {
            snprintf(opt.diskPath[1], sizeof opt.diskPath[1], "%s", argv[++i]);
        } else if (!strcmp(a, "-h") && hasArg) {
            snprintf(opt.hdfPath, sizeof opt.hdfPath, "%s", argv[++i]);
        } else if (!strcmp(a, "--write-back")) {
            opt.writeBack = true;
        } else if (!strcmp(a, "--read-only")) {
            opt.readOnly = true;
        } else if (!strcmp(a, "--no-wait")) {
            opt.noWait = true;
        } else if (!strcmp(a, "--sram-dir") && hasArg) {
            if (!sramArg(argv[++i], opt.sramDir, sizeof opt.sramDir)) {
                fprintf(stderr, "--sram-dir: empty or too long\n");
                return 2;
            }
        } else if (!strcmp(a, "--sram") && hasArg) {
            if (!sramArg(argv[++i], opt.sramFile, sizeof opt.sramFile)) {
                fprintf(stderr, "--sram: empty or too long\n");
                return 2;
            }
        } else if (!strcmp(a, "--no-boot-warn")) {
            opt.bootWarn = false;
        } else if (!strcmp(a, "--boot-warn")) {
            opt.bootWarn = true; // 設定ファイルの boot_warn=off を打ち消す
        } else if (!strcmp(a, "--no-sram")) {
            opt.useSram = false;
        } else if (!strcmp(a, "--screenshot") && hasArg) {
            opt.screenshot = argv[++i];
        } else if (!strcmp(a, "--ts6bga") && hasArg) {
            if (!parseRange(argv[++i], 0, 2, opt.ts6bga)) {
                fprintf(stderr, "--ts6bga: must be 0, 1 or 2: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--ts6bga-screenshot") && hasArg) {
            opt.ts6bgaScreenshot = argv[++i];
        } else if (!strcmp(a, "--type") && hasArg) {
            unescape(argv[++i], opt.typeText, sizeof opt.typeText);
        } else if (!strcmp(a, "--message") && hasArg) {
            unescape(argv[++i], opt.messageText, sizeof opt.messageText);
        } else if (!strcmp(a, "--message-sec") && hasArg) {
            if (!parseCount(argv[++i], opt.messageSec) || opt.messageSec > (long)platform::MSG_SEC_MAX) {
                fprintf(stderr, "--message-sec: seconds from 0 to %u: %s\n", platform::MSG_SEC_MAX, argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--message-dump") && hasArg) {
            opt.messageDump = argv[++i];
        } else if (!strcmp(a, "--type-after") && hasArg) {
            if (!parseCount(argv[++i], opt.typeAfter)) {
                fprintf(stderr, "--type-after: not a number: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--no-audio")) {
            opt.noAudio = true;
        } else if (!strcmp(a, "--wav") && hasArg) {
            opt.wav = argv[++i];
        } else if (!strcmp(a, "--time") && hasArg) {
            const char* v = argv[++i];
            if (!platform::parseTimeArg(v, opt.startTime)) {
                fprintf(stderr, "--time: want seconds since 1970-01-01 00:00:00 local time (0 or more), got '%s'\n", v);
                return 2;
            }
        } else if (!strcmp(a, "--cpu-diagnostics")) {
            opt.cpuDiagnostics = true;
        } else if (!strcmp(a, "--dump-text")) {
            opt.dumpText = true;
        } else if (!strcmp(a, "--test-pattern")) {
            opt.testPattern = true;
        } else if (!strcmp(a, "--joy-keys")) {
            opt.joyKeys = true;
        } else if (!strcmp(a, "--joy-menu-ok") && hasArg) { // 設定ファイルの joy_menu_ok= と同じ値
            platform::Settings tmp;
            if (platform::applySetting(tmp, "joy_menu_ok", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--joy-menu-ok: circle or cross\n");
                return 2;
            }
            opt.joyMenuOk = tmp.joyMenuOk;
        } else if (!strcmp(a, "--sram-boot") && hasArg) { // 設定ファイルの sram_boot= と同じ値
            platform::Settings tmp;
            if (platform::applySetting(tmp, "sram_boot", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--sram-boot: must be keep, std, hdN, scsiN, 2hdN, rom$ADDR or ram$ADDR: %s\n", argv[i]);
                return 2;
            }
            platform::copyString(opt.sramBoot, sizeof opt.sramBoot, tmp.sramBoot);
        } else if (!strcmp(a, "--sram-memsize") && hasArg) { // 設定ファイルの sram_memsize= と同じ値
            platform::Settings tmp;
            if (platform::applySetting(tmp, "sram_memsize", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--sram-memsize: must be fix or keep: %s\n", argv[i]);
                return 2; // fix と keep のほかは受け付けない
            }
            opt.fixSramMemorySize = tmp.fixSramMemsize != 0;
        } else if (!strcmp(a, "--cpu") && hasArg) {
            opt.cpu = atoi(argv[++i]);
            if (!x68k::Config().setCpu(opt.cpu)) {
                fprintf(stderr, "--cpu: must be 68000, 68030 or 68060: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--ipl") && hasArg) {
            opt.ipl = argv[++i];
        } else if (!strcmp(a, "--high-mem") && hasArg) {
            opt.highMemMB = atoi(argv[++i]);
            if (opt.highMemMB < 0 || opt.highMemMB > 16) {
                fprintf(stderr, "--high-mem: must be 0..16: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--max-speed")) {
            opt.maxSpeed = true;
        } else if (!strcmp(a, "--bus-sync-sprite")) {
            opt.busSyncSprite = true;
        } else if (!strcmp(a, "--fc2-cut")) {
            opt.cutFc2Pin = true;
        } else if (!strcmp(a, "--internal-scsi") && hasArg) {
            platform::Settings t;
            if (platform::applySetting(t, "internal_scsi", argv[++i]) != platform::SettingResult::OK) {
                fprintf(stderr, "--internal-scsi: must be auto, on or off: %s\n", argv[i]);
                return 2;
            }
            opt.internalScsi = t.internalScsi;
        } else if (!strcmp(a, "--speed060") && hasArg) {
            opt.speed060 = atoi(argv[++i]);
            if (opt.speed060 < 5 || opt.speed060 > x68k::Machine::SPEED_MAX) {
                fprintf(stderr, "--speed060: must be 5..%d: %s\n", x68k::Machine::SPEED_MAX, argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--max-speed-limit") && hasArg) {
            opt.maxSpeedLimit = atoi(argv[++i]);
            if (opt.maxSpeedLimit < 0 || opt.maxSpeedLimit > x68k::Machine::SPEED_MAX) {
                fprintf(stderr, "--max-speed-limit: must be 0..%d: %s\n", x68k::Machine::SPEED_MAX, argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--local-mem") && hasArg) {
            opt.localMemMB = atoi(argv[++i]);
            if (opt.localMemMB < 0 || opt.localMemMB > 256) {
                fprintf(stderr, "--local-mem: must be 0..256: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--ram") && hasArg) {
            opt.ramMB = atoi(argv[++i]);
            if (opt.ramMB < 1 || opt.ramMB > 12) {
                fprintf(stderr, "--ram: must be 1..12: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "--clock") && hasArg) {
            opt.clockMHz = atoi(argv[++i]);
            if (!x68k::Config::valid000MHz(opt.clockMHz) && !x68k::Config::valid060MHz(opt.clockMHz)) {
                fprintf(stderr, "--clock: must be 10, 16, 24 (68000) or %d to %d (68060): %s\n", x68k::Config::CLOCK060_MIN,
                        x68k::Config::CLOCK060_MAX, argv[i]);
                return 2;
            }
            clockGiven = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    // メニューでイメージを選ぶディレクトリ: 設定ファイルのディレクトリ、なければ ~/.cache/pix68k/disk
    if (!opt.imageDir[0]) {
        if (opt.config[0]) dirName(opt.config, opt.imageDir, sizeof opt.imageDir);
        else snprintf(opt.imageDir, sizeof opt.imageDir, "%s/.cache/pix68k/disk", home ? home : ".");
    }
    // --image-dir も絶対パスにする (メニューの値は --image-dir からの相対パス。HostMenu::diskName())
    absolutePath(opt.imageDir, sizeof opt.imageDir);
    {
        // 最後の / は除く (一覧の根の名前と、パスの比べ方をそろえる。/ だけは残す)
        size_t n = strlen(opt.imageDir);
        while (n > 1 && opt.imageDir[n - 1] == '/') opt.imageDir[--n] = 0;
    }
    // ハイメモリは X68030 だけ (68000 のアドレスバスは 24 ビットで $01000000 から上を区別できない。060turbo は
    // ローカルメモリを使う)
    if (opt.highMemMB && opt.cpu != 68030) fprintf(stderr, "warning: --high-mem is for --cpu 68030 only; ignored\n");
    // クロックは CPU ごとに選べる値が違う (68000 は 10、16、24、68060 は 25 から 196、68030 は 25 だけ)
    if (clockGiven && platform::Settings::clockFor(opt.cpu, opt.clockMHz) != opt.clockMHz)
        fprintf(stderr, "warning: --clock %d is not for --cpu %d; using %d MHz\n", opt.clockMHz, opt.cpu,
                platform::Settings::clockFor(opt.cpu, opt.clockMHz));
    if (opt.cd[0] && opt.sc[opt.cdId][0]) {
        fprintf(stderr, "--cd: SCSI ID %d is already used by --sc\n", opt.cdId);
        return 2;
    }
    // --ts6bga-screenshot はボードがなければ書けない (ROM がなく試験の画面を出すときも誤りにする)
    if (opt.ts6bgaScreenshot && !opt.ts6bga) {
        fprintf(stderr, "--ts6bga-screenshot: needs --ts6bga 1 or 2\n");
        return 2;
    }
    if (opt.ts6bgaScreenshot && (opt.testPattern || opt.fukReadPath)) { // どちらも X68000 を動かさない
        fprintf(stderr, "--ts6bga-screenshot: cannot be used with %s\n", opt.testPattern ? "--test-pattern" : "--fuk-read");
        return 2;
    }
    // Neptune-X の MAC アドレスと送受信の先は、ROM を読む前に確かめる (ROM がなく試験の画面を出すときも誤りにする)
    if (opt.neptune) {
        uint8_t mac[6];
        const char* arg;
        if (opt.neptuneMac[0] && !platform::parseMac(opt.neptuneMac, mac)) {
            fprintf(stderr, "neptune: bad MAC address %s (like 02:68:6b:00:00:01)\n", opt.neptuneMac);
            return 2;
        }
        // nat はホスト版だけの値 (host_ether.h)
        const platform::NeptuneLink kind =
            isHostNatLink(opt.neptuneLink) ? platform::NeptuneLink::ECHO : platform::parseNeptuneLink(opt.neptuneLink, arg);
        if (kind == platform::NeptuneLink::BAD) { // eth はベアメタル版の値なので、ホスト版は echo にする (host_ether.cpp)
            fprintf(stderr, "neptune: bad link '%s' (echo, loopback, pcap:IF, tap:NAME, nat)\n", opt.neptuneLink);
            return 2;
        }
        if (kind == platform::NeptuneLink::ETH)
            fprintf(stderr, "neptune: link eth is for the bare metal build; using echo (use pcap:IF for a host interface)\n");
    }
    // RS-232C の相手も、ROM を読む前に確かめる
    {
        unsigned port;
        char addr[64];
        if (platform::parseRs232c(opt.rs232c, port, addr, sizeof addr) == platform::Rs232cLink::BAD) {
            fprintf(stderr, "rs232c: bad value '%s' (off, tcp:PORT or tcp:ADDR:PORT)\n", opt.rs232c);
            return 2;
        }
    }
    {
        char a[platform::Settings::PATH_SIZE], b[platform::Settings::PATH_SIZE];
        if (platform::parseFuk(opt.fuk, a, b, sizeof a) == platform::FukPorts::BAD) {
            fprintf(stderr, "fuk: bad value '%s' (off, on or PORT_A,PORT_B)\n", opt.fuk);
            return 2;
        }
    }
    if (opt.fukReadPath != nullptr) return readFukDisk(opt.fuk, opt.fukReadDrive, opt.fukReadPath);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    // ゲームコントローラは使えなくても動かす
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
        fprintf(stderr, "warning: game controllers are not available: %s\n", SDL_GetError());
    if (profile) {
        opt.press[0] = 0;     // --press は最初の起動だけ
        opt.restarted = true; // 構成が変わって使えなくなった sram_boot= では、終わらない (Restart と同じ)
        opt.fullscreen = fullscreen; // Restart と同じく、新しいウィンドウも同じ状態で開く
    }
    int rc;
    if (opt.testPattern) {
        rc = runTestPattern(opt.maxFrames, opt.windowW, opt.windowH, opt.fullscreen, opt.scaleUp, opt.scaleDown);
    } else {
        rememberCommandLine(opt, beforeCommandLine);
        do {
            const char* noSram = chooseSram(opt, home); // Restart で CPU が替わると、ファイル名も替わる
            if (noSram && opt.useSram) fprintf(stderr, "SRAM: %s; SRAM is not loaded or saved\n", noSram);
            rc = runMachine(opt);
            opt.restarted = true;
        } while (rc == kRestart);
    }
    if (rc == kSwitchProfile) {
        snprintf(nextProfile, nextSize, "%s", opt.profile);
        return rc;
    }
    SDL_Quit();
    return rc;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    // 文字列は UTF-8 (host/windows/utf8.manifest でコードページを UTF-8 にしてある)。コマンドプロンプトに出すパスが
    // 化けないよう、コンソールの出力のコードページを UTF-8 にし、終わるときに戻す。マニフェストが無視される
    // Windows 10 1903 より前では、文字列は ANSI のコードページ (CP932 など) のままなので、コンソールも変えない
    static unsigned consoleCp = GetConsoleOutputCP();
    if (GetACP() == 65001 && consoleCp != 0 && consoleCp != 65001 && SetConsoleOutputCP(65001))
        atexit([] { SetConsoleOutputCP(consoleCp); });
#endif
    char profile[64] = {0};
    int rc = runWithArgs(argc, argv, nullptr, profile, sizeof profile);
    while (rc == kSwitchProfile) {
        const std::string name = profile;
        rc = runWithArgs(argc, argv, name.c_str(), profile, sizeof profile);
    }
    return rc;
}
