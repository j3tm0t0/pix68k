#!/bin/sh
# ホスト版の設定メニューを --press で操作して確かめる。
#   1. 「Save settings」: 変えた項目 (clock) だけを足し、注釈と知らないキーを残す
#   2. ステートの保存と読み込み。合わないステート (壊したもの) は読まない
#   3. メニューを続けて開いたり閉じたりしても止まらない
#   4. 設定ファイルの中のディレクトリ (images/) に置いたイメージを選んで保存すると、設定ファイルからの相対パスで書く
#   5. 拡張ボード (FPU board、Mercury Unit、MIDI board、MIDI out) を変えて保存し、Restart でつないで作り直す
#   6. 画面の出し方 (Display のページの Scale、Scale up、Scale down、Scanlines、Mask) を変えて保存する。ホスト版では、前の crt= も scanline= も
#      保存時に残す (crt= は知らせて無視し、scanline= は v0.1.0 のホスト版と同じく読まない)
#   7. 音を鳴らしたまま変えるミキサー (Shift + F12): 開閉、音量だけの保存、X68000 が止まらないこと
#   8. SRAM の保存先 (--sram、--sram-dir、sram=、sram_dir=)
# 使い方: menu_test.sh <pix68k> [no-fpu-board] 。no-fpu-board は、数値演算プロセッサボードを外したビルド。ROM がなければ 77 (ctest の SKIP_RETURN_CODE)
set -eu
PIX68K=$1
FPU_BOARD=${2:-}
ROM_DIR=${PIX68K_ROM_DIR:-$HOME/.cache/pix68k/rom}
[ -f "$ROM_DIR/IPLROM.DAT" ] || { echo "SKIP: no IPLROM.DAT"; exit 77; }
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
cd "$WORK"
mkdir images
printf '# メニューの試験\nmystery = 1   # 知らないキー\n' > images/pix68k.cfg
run() {
  "$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames "$1" --press-after 60 --press "$2" \
    --state-dir . > out.txt 2>&1 || { cat out.txt; echo "NG: pix68k failed"; exit 1; }
  cat out.txt
}
want() { grep -qF -- "$1" out.txt || { echo "NG: $1"; exit 1; }; }
# 設定ファイルと --image-dir は絶対パスにするので、メニューが出すパスも絶対パスになる (#419)
wantre() { grep -qE -- "$1" out.txt || { echo "NG: $1"; exit 1; }; }

# 最初のページ: FD0 FD1 State Disks Input Display Sound System Save-settings Reset Restart Close。英数字のキーは、その字で始まる次の
# 項目に動く (16 は S、07 は D、05 は B、06 は C、0c は I)。System のページは CPU Clock RAM ...
run 200 menu,16,16,16,enter,down,left,esc,end,up,up,up,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^# メニューの試験$' images/pix68k.cfg || { echo "NG: comment lost"; exit 1; }
grep -q '^mystery = 1   # 知らないキー$' images/pix68k.cfg || { echo "NG: unknown key lost"; exit 1; }
grep -q '^clock=10$' images/pix68k.cfg || { echo "NG: clock=10 not written"; cat images/pix68k.cfg; exit 1; }

# Input のページ: Joystick-1 Joystick-2 swap-sticks invert-Y Cursor-keys-as-numpad Back。on にして保存する
run 200 menu,0c,enter,down,down,down,down,right,esc,end,up,up,up,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^cursor_numpad=on$' images/pix68k.cfg || { echo "NG: cursor_numpad=on not written"; cat images/pix68k.cfg; exit 1; }

# Save state、Load state
run 200 menu,16,enter,enter,down,enter
want 'menu: state saved to ./state0.p68'
want 'menu: state loaded from ./state0.p68'
want 'menu: closed (state 0 loaded)'
# 壊したステートは読まない
printf 'X' | dd of=state0.p68 bs=1 seek=100 conv=notrunc 2>/dev/null
run 200 menu,16,enter,down,enter,esc,esc
grep -qF 'state loaded' out.txt && { echo "NG: broken state was loaded"; exit 1; }
want 'menu: closed'

# 続けて開いたり閉じたりする
run 200 menu,esc,menu,esc,menu,down,esc,menu,menu,esc,menu,esc
[ "$(grep -c 'menu: opened' out.txt)" -ge 5 ] || { echo "NG: menu did not reopen"; exit 1; }

# images/ の中のイメージを FD1 に入れて保存すると、設定ファイルからの相対パス (GAME.XDF) で書く
head -c 1261568 /dev/zero > images/GAME.XDF
run 200 menu,down,enter,down,enter,end,up,up,up,enter,esc
wantre 'menu: fd1: /.*/images/GAME\.XDF$'
grep -q '^fd1=GAME.XDF$' images/pix68k.cfg || { echo "NG: fd1 path"; cat images/pix68k.cfg; exit 1; }
# 次の起動で読める (images/ が二重に付かない)
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames 3 > out.txt 2>&1 || { cat out.txt; echo "NG: second run"; exit 1; }
grep -qi 'cannot' out.txt && { cat out.txt; echo "NG: cannot load"; exit 1; }

# 拡張ボード: System のページの Boards で Enter。そのページは FPU-board Mercury-Unit Neptune-X Back。FPU board と Mercury Unit を on に
# する。Sound のページ (Sound-mixer MIDI-board (MIDI-out) Back) で MIDI board を on、MIDI out を mt32 (ホスト版は uart を飛ばすので、
# sf2 から右に 2 回) にし、Esc で戻って保存し、Restart で作り直す
# FPU board を外したビルド (第 2 引数が no-fpu-board) では、FPU board は off のままにして、ほかを同じに試す
fpu_on=right,
[ "$FPU_BOARD" = no-fpu-board ] && fpu_on=
run 200 "menu,16,16,16,enter,05,enter,${fpu_on}down,right,esc,esc,up,enter,down,right,down,right,right,esc,end,up,up,up,enter,end,up,enter"
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
for line in ${fpu_on:+fpu_board=on} mercury=on midi=on midi_out=mt32; do
  grep -q "^$line\$" images/pix68k.cfg || { echo "NG: $line not written"; cat images/pix68k.cfg; exit 1; }
done
grep -q '^neptune=' images/pix68k.cfg && { echo "NG: neptune written though not changed"; exit 1; }
# Restart のあと、選んだボードをつないで作り直している (最初の起動ではつないでいない)
want 'restarting with the new settings'
sed -n '/restarting with the new settings/,$p' out.txt > after.txt
[ -z "$fpu_on" ] || grep -qF 'FPU board (CZ-6BP1, MC68881) at $E9E000' after.txt || { echo "NG: FPU board not attached after Restart"; exit 1; }
grep -qF 'Mercury Unit at $ECC080' after.txt || { echo "NG: Mercury Unit not attached after Restart"; exit 1; }
sed '/restarting with the new settings/,$d' out.txt | grep -qF 'FPU board' && { echo "NG: FPU board before Restart"; exit 1; }
# 次の起動でも設定ファイルからつなぐ
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames 3 > out.txt 2>&1 || { cat out.txt; echo "NG: third run"; exit 1; }
[ -z "$fpu_on" ] || want 'FPU board (CZ-6BP1, MC68881) at $E9E000'
want 'Mercury Unit at $ECC080'

# 音のミキサー: Sound のページの Sound mixer で Enter。OPM を 3dB 下げ (左 3 回)、Master (下に 6 つ) を 2dB 上げ、
# Esc で戻って保存する。再起動は要らない
run 200 menu,16,16,enter,enter,left,left,left,down,down,down,down,down,down,right,right,esc,esc,end,up,up,up,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^vol_opm=-3$' images/pix68k.cfg || { echo "NG: vol_opm=-3 not written"; cat images/pix68k.cfg; exit 1; }
grep -q '^vol_master=2$' images/pix68k.cfg || { echo "NG: vol_master=2 not written"; cat images/pix68k.cfg; exit 1; }
grep -q '^vol_adpcm=' images/pix68k.cfg && { echo "NG: vol_adpcm written though not changed"; exit 1; }
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames 3 > out.txt 2>&1 || { cat out.txt; echo "NG: run with vol_ settings"; exit 1; }
grep -qi 'bad value\|unknown key: vol' out.txt && { cat out.txt; echo "NG: vol_ settings not read"; exit 1; }

# 画面の出し方: 最初のページの Display で Enter。そのページは Scale
# Scale-up Scale-down Scanlines Curve Mask Back。Scale を full に (ホスト版の既定の aspect の次)、Scale up を linear に (sharp の前)、
# Scale down を nearest に (area の次。最初に戻る)、Scanlines と Mask を on にし、Esc で戻って保存する。
# 次の起動でも設定ファイルから読む (読めない値なら bad value と出る)
run 200 menu,07,07,enter,right,down,left,down,right,down,right,down,down,right,esc,end,up,up,up,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^video_scale=full$' images/pix68k.cfg || { echo "NG: video_scale=full not written"; cat images/pix68k.cfg; exit 1; }
for line in scale_up=linear scale_down=nearest; do
  grep -q "^$line\$" images/pix68k.cfg || { echo "NG: $line not written"; cat images/pix68k.cfg; exit 1; }
done
grep -q '^video_filter=scanline,mask$' images/pix68k.cfg || { echo "NG: video_filter not written"; cat images/pix68k.cfg; exit 1; }
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames 3 > out.txt 2>&1 || { cat out.txt; echo "NG: fourth run"; exit 1; }
grep -qF 'bad value' out.txt && { cat out.txt; echo "NG: video settings not read"; exit 1; }

# crt= (公開版に出ていない) は読み替えずに知らせて無視する。v0.1.0 の scale= と scanline= は、v0.1.0 のホスト版と同じく
# 読まない (知らせない)。どちらも保存で書き直さない (ベアメタル版と共用の pix68k.cfg を変えない)
printf 'clock=10\ncrt = geom  # 前の書き方\nscanline=on\n' > images/pix68k.cfg
run 200 menu,end,up,up,up,enter,esc
want 'crt=geom is no longer supported; use video_filter= and video_scale= (ignored)'
grep -qF 'scanline=on' out.txt && { cat out.txt; echo "NG: scanline= warned on the host"; exit 1; }
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
printf 'clock=10\ncrt = geom  # 前の書き方\nscanline=on\n' > want.cfg
cmp -s want.cfg images/pix68k.cfg || { echo "NG: legacy lines rewritten on the host"; cat images/pix68k.cfg; exit 1; }
# 音を鳴らしたまま変えるミキサー (#364): Shift + F12 で開き、ADPCM (2 行目) を 2dB 上げ、Save の行 (上に 2 つ) で Enter。
# 音量だけを書く。F12 だけでも閉じ (設定メニューは開かない)、閉じたあとの F12 では設定メニューが開く。X68000 は止まらない
printf 'clock=10\n' > images/pix68k.cfg
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --clock 16 --no-sram --no-wait --frames 200 --press-after 60 \
  --press shift+f12,down,right,right,up,up,enter,f12,f12,esc > out.txt 2>&1 || { cat out.txt; echo "NG: mixer run"; exit 1; }
cat out.txt
for line in 'mixer: opened' 'mixer: volumes saved' 'mixer: closed' 'menu: opened' 'menu: closed'; do want "$line"; done
[ "$(grep -c 'menu: opened' out.txt)" = 1 ] || { echo "NG: F12 in the mixer opened the menu"; exit 1; }
printf 'clock=10\nvol_adpcm=2\n' > want.cfg
cmp -s want.cfg images/pix68k.cfg || { echo "NG: mixer save"; cat images/pix68k.cfg; exit 1; }
# Esc と Shift + Scroll Lock でも閉じる。保存しなければ書かない
run 200 shift+menu,right,esc,shift+menu,right,shift+menu
[ "$(grep -c 'mixer: opened' out.txt)" = 2 ] && [ "$(grep -c 'mixer: closed' out.txt)" = 2 ] || { echo "NG: mixer open/close"; exit 1; }
grep -qF 'menu: opened' out.txt && { echo "NG: Shift + menu key opened the menu"; exit 1; }
cmp -s want.cfg images/pix68k.cfg || { echo "NG: mixer wrote without Save"; cat images/pix68k.cfg; exit 1; }
# 開いている間も X68000 は止まらない (最後まで開いたままで、200 フレーム分進む)
run 200 shift+f12
want 'mixer: opened'
grep -qF 'mixer: closed' out.txt && { echo "NG: mixer closed by itself"; exit 1; }
sed -n 's/^200 frames: emulated \([0-9.]*\) s.*/\1/p' out.txt | awk '$1 > 3 { ok = 1 } END { exit !ok }' || { echo "NG: the X68000 stopped"; exit 1; }
# Alt + Enter (フルスクリーンの切り替え): メニューを開いていないときも、開いているときも切り替わる。メニューでは、その Enter で
# 選んでいる項目 (Close) を決めない (決めて閉じていたら、最後の menu でもう一度開くので、ログが変わる)。--fullscreen で始めれば、最初の Alt + Enter で戻る
"$PIX68K" -r "$ROM_DIR" --no-sram --no-wait --frames 120 --press-after 60 --press alt+enter,menu,end,alt+enter,menu --state-dir . \
  > out.txt 2>&1 || { cat out.txt; echo "NG: alt+enter run"; exit 1; }
cat out.txt
[ "$(grep -E '^(fullscreen|menu): ' out.txt | cut -d'(' -f1 | tr '\n' ',')" = "fullscreen: on,menu: opened,fullscreen: off,menu: closed ," ] || { echo "NG: alt+enter"; exit 1; }
"$PIX68K" -r "$ROM_DIR" --no-sram --no-wait --frames 80 --press-after 60 --press alt+enter --fullscreen > out.txt 2>&1 || { cat out.txt; echo "NG: --fullscreen run"; exit 1; }
want 'fullscreen: off'

# コマンドラインの値の検査。設定ファイルと同じ値で、間違いは終了コード 2
bad() {
  rc=0
  "$PIX68K" -r "$ROM_DIR" --no-sram --no-wait --no-audio --frames 2 "$@" > out.txt 2>&1 || rc=$?
  [ $rc = 2 ] || { cat out.txt; echo "NG: $* returned $rc, not 2"; exit 1; }
}
for v in 100x100 7681x4320 640 640x480x1 x; do bad --window-size "$v"; done
bad --scale-up area
bad --scale-down sharp
bad --video-scale big
bad --video-filter foo
bad --osd maybe
bad --cyber-usb-deadzone 51
bad --fuk-lead -1
# 設定ファイルの値より優先することは、メニューで変えられる項目だけ、Save settings でコマンドラインの値が書かれることで確かめる
printf 'fpu030=off\nboot_warn=off\nscale_up=nearest\n' > cli.cfg
"$PIX68K" -r "$ROM_DIR" --config cli.cfg --no-sram --no-wait --no-audio --frames 200 --window-size 320x240 --scale-up linear --scale-down nearest \
  --video-scale full --video-filter mask --osd off --cyber-usb-deadzone 5 --fuk-lead 100 --boot-warn --fpu \
  --press-after 60 --press menu,end,up,up,up,enter,esc > out.txt 2>&1 || { cat out.txt; echo "NG: command line settings"; exit 1; }
for line in scale_up=linear scale_down=nearest video_scale=full video_filter=mask osd=off; do
  grep -q "^$line\$" cli.cfg || { echo "NG: $line not taken from the command line"; cat out.txt cli.cfg; exit 1; }
done

# SRAM の保存先 (--sram、--sram-dir、sram=、sram_dir=)。新しい SRAM は IPL ROM が初期化するので、終了時に保存する
mkdir sr sr/cfgdir sr/clidir sr/prdir
sram_run() {
  rm -f sr/*.dat sr/*/*.dat
  "$PIX68K" -r "$ROM_DIR" --config sr/pix68k.cfg --no-wait --no-audio --frames 200 "$@" \
    > out.txt 2>&1 || { cat out.txt; echo "NG: sram run"; exit 1; }
}
saved() { wantre "^SRAM saved: (.*/)?$1\$"; [ -f "$1" ] || { cat out.txt; echo "NG: no $1"; exit 1; }; }
printf 'sram_dir=cfgdir\n' > sr/pix68k.cfg
sram_run
saved sr/cfgdir/sram.dat
sram_run --cpu 68030
saved sr/cfgdir/sram30.dat
sram_run --cpu 68060
saved sr/cfgdir/sram060.dat
# ファイルの指定はディレクトリより強く、CPU が違っても同じファイル
printf 'sram_dir=cfgdir\nsram=one.dat\n' > sr/pix68k.cfg
sram_run --cpu 68030
saved sr/one.dat
# コマンドラインは設定ファイルより強い。--sram は --sram-dir より強い (順は問わない)
sram_run --sram-dir sr/clidir
saved sr/clidir/sram.dat
sram_run --sram sr/cli.dat --sram-dir sr/clidir
saved sr/cli.dat
# 組み合わせの sram_dir= は、pix68k.cfg の sram= より強い。pix68k.cfg の指定は組み合わせでも使う
printf 'sram_dir=prdir\n' > sr/pix68k-dir.cfg
printf 'cpu=68030\n' > sr/pix68k-cpu.cfg
sram_run --profile dir
saved sr/prdir/sram.dat
sram_run --profile cpu
saved sr/one.dat
# --no-sram なら書かない
sram_run --no-sram
[ ! -e sr/one.dat ] || { cat out.txt; echo "NG: --no-sram wrote SRAM"; exit 1; }
# Save settings は sram= と sram_dir= の行を変えず、--sram-dir の値を書かない
rm sr/pix68k-*.cfg # 組み合わせがあると、System のページの項目がずれる (Boot profile)
printf 'sram_dir=cfgdir\nsram=one.dat\n' > sr/pix68k.cfg
sram_run --sram-dir sr/clidir --press-after 60 --press menu,16,16,16,enter,down,left,esc,end,up,up,up,enter,esc
want 'menu: settings saved to '
grep -q '^clock=10$' sr/pix68k.cfg || { cat out.txt sr/pix68k.cfg; echo "NG: clock not saved"; exit 1; }
[ "$(grep sram sr/pix68k.cfg)" = "$(printf 'sram_dir=cfgdir\nsram=one.dat')" ] || { cat sr/pix68k.cfg; echo "NG: sram lines changed"; exit 1; }
echo OK
