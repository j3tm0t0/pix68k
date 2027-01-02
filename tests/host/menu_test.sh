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
#   9. 起動の組み合わせ (System のページの Boot profile) を切り替える
#  10. コマンドラインの指定、SRAM の保存先、起動の組み合わせを同時に使う
#  11. 「Save as new」で新しい組み合わせを作り、切り替える
#  12. 「Quit」で、ウィンドウを閉じたときと同じように終わる
# 使い方: menu_test.sh <pix68k> [IPLROM30.DAT] [no-fpu-board] 。IPLROM30.DAT がなければ ROM のディレクトリのものを使い、
# それもなければ 68030 と 68060 で動かす試験を飛ばす (68000 だけのビルドでは空にして、いつも飛ばす)。no-fpu-board は、数値演算プロセッサボードを外したビルド。ROM がなければ 77 (ctest の SKIP_RETURN_CODE)
set -eu
PIX68K=$1
IPL30=${2:-}
FPU_BOARD=${3:-}
ROM_DIR=${PIX68K_ROM_DIR:-$HOME/.cache/pix68k/rom}
[ -z "$IPL30" ] || [ -f "$IPL30" ] || IPL30=$ROM_DIR/IPLROM30.DAT
[ -f "$IPL30" ] || IPL30=
[ -f "$ROM_DIR/IPLROM.DAT" ] || { echo "SKIP: no IPLROM.DAT"; exit 77; }
WORK=$(mktemp -d)
trap 'chmod -R u+w "$WORK"; rm -rf "$WORK"' EXIT # 書けなくしたディレクトリ (Save as new の試験) が残っていても消せるように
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

# 最初のページ: FD0 FD1 State Disks Input Display Sound System Save-settings Reset Restart Quit Close。英数字のキーは、その字で始まる次の
# 項目に動く (16 は S、07 は D、05 は B、06 は C、0c は I)。System のページは CPU Clock RAM ...
# Save settings は Enter を 2 回: 保存先のページが出て、はじめは Overwrite
run 200 menu,16,16,16,enter,down,left,esc,end,up,up,up,up,enter,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^# メニューの試験$' images/pix68k.cfg || { echo "NG: comment lost"; exit 1; }
grep -q '^mystery = 1   # 知らないキー$' images/pix68k.cfg || { echo "NG: unknown key lost"; exit 1; }
grep -q '^clock=10$' images/pix68k.cfg || { echo "NG: clock=10 not written"; cat images/pix68k.cfg; exit 1; }

# Input のページ: Joystick-1 Joystick-2 swap-sticks invert-Y Cursor-keys-as-numpad Back。on にして保存する
run 200 menu,0c,enter,down,down,down,down,right,esc,end,up,up,up,up,enter,enter,esc
wantre 'menu: settings saved to /.*/images/pix68k\.cfg$'
grep -q '^cursor_numpad=on$' images/pix68k.cfg || { echo "NG: cursor_numpad=on not written"; cat images/pix68k.cfg; exit 1; }

# State のページ: Load-state Save-state State-slot Undo-last-load Undo-last-save Back。空のスロットなら Save state から始まる。
# 空の Load state では何も起きない。保存してから読み込み、開き直して Enter 2 回でもう一度読み込み、Undo last load で戻す
run 200 menu,16,enter,up,enter,down,enter,up,enter,menu,enter,enter,menu,enter,down,down,down,enter
[ "$(grep -c '^menu: state loaded from ./state0.p68' out.txt)" = 2 ] || { echo "NG: Load state"; exit 1; }
want 'menu: closed (load undone)'
grep -q 'no state 0' out.txt && { echo "NG: loaded an empty slot"; exit 1; }
want 'menu: state saved to ./state0.p68'
want 'menu: state loaded from ./state0.p68'
want 'menu: closed (state 0 loaded)'
# 読み込みに失敗しても、前の Undo last load は残る (スロット 1 は壊れたステート。1e は 1)
head -c 5000 state0.p68 > state1.p68
run 200 menu,16,enter,enter,menu,enter,1e,enter,down,down,down,enter
grep -q '^menu: cannot load ./state1.p68' out.txt || { echo "NG: broken state 1"; exit 1; }
want 'menu: closed (load undone)'
rm -f state1.p68
# 壊したステートは読まない
printf 'X' | dd of=state0.p68 bs=1 seek=100 conv=notrunc 2>/dev/null
run 200 menu,16,enter,enter,esc,esc
grep -qF 'state loaded' out.txt && { echo "NG: broken state was loaded"; exit 1; }
want 'menu: closed'

# 上書きする前のステートを控え (state0.bak) に残し、Undo last save で入れ替える (#788)。壊したステートの上に保存して確かめる
cp state0.p68 broken.p68
run 200 menu,16,enter,down,enter,esc,esc
want 'menu: state saved to ./state0.p68'
cmp state0.bak broken.p68 || { echo "NG: no backup"; exit 1; }
cp state0.p68 good.p68
run 200 menu,16,enter,down,down,down,down,enter,enter,enter,esc,esc
[ "$(grep -c '^menu: state 0 swapped with its backup' out.txt)" = 3 ] || { echo "NG: swap"; exit 1; }
cmp state0.p68 broken.p68 && cmp state0.bak good.p68 || { echo "NG: not swapped"; exit 1; }
[ ! -e state0.new ] && [ ! -e state0.swp ] || { echo "NG: work files left"; exit 1; }

# ゲームパッドの Select (Back) → Start で保存する (#788)。仮想のゲームパッドを、実時間で動かしながら押す。動かし始めとリセットの直後は
# 保存しない。押しっぱなしでは 1 回だけ。Start が先ならリセット、同じ回に両方を押せば
# どちらもしない
rm -f state0.p68 state0.bak
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --frames 580 --state-dir . \
  --pad-press '20:back,60:back+start,70:-,200:back+a,240:back+start+a,280:back+a,290:back+start,300:-,310:back,350:back+start,355:-,370:back+start,375:-,390:start,430:back+start,435:-,450:back,490:back+start,495:-' \
  > out.txt 2>&1 || { cat out.txt; echo "NG: gamepad save"; exit 1; }
cat out.txt
if grep -q 'no virtual gamepad' out.txt; then
  echo "skipped: gamepad save"
else
  grep '^gamepad [SA]' out.txt > got.txt || true
  [ "$(grep -c '^gamepad 1: Select first, Start [0-9]* ms later: save' out.txt)" = 4 ] || { echo "NG: gamepad order (Select first)"; exit 1; }
  grep -q '^gamepad 1: Start first, Select [0-9]* ms later: reset' out.txt || { echo "NG: gamepad order (Start first)"; exit 1; }
  want 'gamepad 1: Start and Select in the same report: order unclear, ignored'
  printf 'gamepad Select, Start: state 0 %s\n' 'not saved' saved saved > want.txt
  printf 'gamepad Start, Select: reset\ngamepad Select, Start: state 0 not saved\n' >> want.txt
  cmp got.txt want.txt || { cat got.txt; echo "NG: gamepad save"; exit 1; }
  [ -f state0.p68 ] && [ -f state0.bak ] || { echo "NG: gamepad save files"; exit 1; }
fi
rm -f state0.p68 state0.bak; cp good.p68 state0.p68
# State に入った直後 (72 ms) の A では読み込まない。描くのに時間がかかっても (75 回目に 400 ms)、描き終えたときから数える。Select + 上で閉じる。
# --pad-press の時計は 1 回に 18 ms 進み、実時間によらない
for slow in 0:0 75:400; do
export PIX68K_TEST_SLOW_DRAW=$slow
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --frames 120 --state-dir . \
  --pad-press '20:back,40:back+up,50:-,55:down,60:-,65:down,70:-,75:a,77:-,79:a,81:-,90:back,95:back+up,100:-' > out.txt 2>&1 || { cat out.txt; echo "NG: gamepad early load"; exit 1; }
cat out.txt
if ! grep -q 'no virtual gamepad' out.txt; then
  want 'menu: closed (too soon; press again to load)'
  grep -q '^menu: state loaded' out.txt && { echo "NG: loaded too soon"; exit 1; }
fi
done
unset PIX68K_TEST_SLOW_DRAW
# 壊れたステートの読み込みを断っただけなら、すぐに保存できる (3 秒の禁止を数え直さない)
cp broken.p68 state0.p68
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --frames 310 --state-dir . \
  --pad-press '200:back,205:back+up,210:-,215:down,220:-,225:down,230:-,235:a,238:-,260:a,263:-,270:back,275:back+up,280:-,285:back,290:back+start,295:-' \
  > out.txt 2>&1 || { cat out.txt; echo "NG: save after a refused load"; exit 1; }
cat out.txt
if ! grep -q 'no virtual gamepad' out.txt; then
  want 'menu: cannot load ./state0.p68'
  want 'gamepad Select, Start: state 0 saved'
fi
rm -f state0.bak; cp good.p68 state0.p68
# ゲームパッドの Select + 上で開いて State に入り、Load state を A で読み込む。A を連打していても、連打が止まるまでは読み込まない
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --frames 300 --state-dir . \
  --pad-press '20:back,40:back+up,50:-,55:down,60:-,65:down,70:-,75:a,78:-,81:a,84:-,87:a,90:-,150:a,155:-' > out.txt 2>&1 || { cat out.txt; echo "NG: gamepad load"; exit 1; }
cat out.txt
if ! grep -q 'no virtual gamepad' out.txt; then
  [ "$(grep -c '^menu: state loaded from' out.txt)" = 1 ] || { echo "NG: gamepad load"; exit 1; }
fi

# 続けて開いたり閉じたりする
run 200 menu,esc,menu,esc,menu,down,esc,menu,menu,esc,menu,esc
[ "$(grep -c 'menu: opened' out.txt)" -ge 5 ] || { echo "NG: menu did not reopen"; exit 1; }

# images/ の中のイメージを FD1 に入れて保存すると、設定ファイルからの相対パス (GAME.XDF) で書く
head -c 1261568 /dev/zero > images/GAME.XDF
run 200 menu,down,enter,down,enter,end,up,up,up,up,enter,enter,esc
wantre 'menu: fd1: /.*/images/GAME\.XDF$'
grep -q '^fd1=GAME.XDF$' images/pix68k.cfg || { echo "NG: fd1 path"; cat images/pix68k.cfg; exit 1; }
# 次の起動で読める (images/ が二重に付かない)
"$PIX68K" -r "$ROM_DIR" --config images/pix68k.cfg --no-sram --no-wait --frames 3 > out.txt 2>&1 || { cat out.txt; echo "NG: second run"; exit 1; }
grep -qi 'cannot' out.txt && { cat out.txt; echo "NG: cannot load"; exit 1; }

# 拡張ボード: System のページの Boards で Enter。そのページは FPU-board Mercury-Unit Neptune-X Back。FPU board と Mercury Unit を on に
# する。Sound のページ (Sound-mixer MIDI-board (MIDI-out) Back) で MIDI board を on、MIDI out を mt32 (ホスト版は uart を飛ばすので、
# sf2 から右に 2 回) にし、Esc で戻って保存し、Restart で作り直す
# FPU board を外したビルド (第 3 引数が no-fpu-board) では、FPU board は off のままにして、ほかを同じに試す
fpu_on=right,
[ "$FPU_BOARD" = no-fpu-board ] && fpu_on=
run 200 "menu,16,16,16,enter,05,enter,${fpu_on}down,right,esc,esc,up,enter,down,right,down,right,right,esc,end,up,up,up,up,enter,enter,end,up,up,enter"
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
run 200 menu,16,16,enter,enter,left,left,left,down,down,down,down,down,down,right,right,esc,esc,end,up,up,up,up,enter,enter,esc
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
run 200 menu,07,07,enter,right,down,left,down,right,down,right,down,down,right,esc,end,up,up,up,up,enter,enter,esc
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
run 200 menu,end,up,up,up,up,enter,enter,esc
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
  --press-after 60 --press menu,end,up,up,up,up,enter,enter,esc > out.txt 2>&1 || { cat out.txt; echo "NG: command line settings"; exit 1; }
for line in scale_up=linear scale_down=nearest video_scale=full video_filter=mask osd=off; do
  grep -q "^$line\$" cli.cfg || { echo "NG: $line not taken from the command line"; cat out.txt cli.cfg; exit 1; }
done

# 電源を入れ直す項目も、コマンドラインの値をメニューに出す。出しただけの値は Save settings で書かない
cli() {
  "$PIX68K" -r "$ROM_DIR" --config cli.cfg --no-sram --no-wait --no-audio --frames 200 --press-after 60 "$@" \
    > out.txt 2>&1 || { cat out.txt; echo "NG: command line in the menu"; exit 1; }
}
printf 'clock=24\n' > cli.cfg
cli --clock 10 --press menu,end,up,up,up,up,enter,enter,esc
grep -q '^clock=24$' cli.cfg || { cat out.txt cli.cfg; echo "NG: the command line clock was saved"; exit 1; }
# System のページの Clock で → を 1 回押して保存する。出ているのがコマンドラインの 10 なら 16 になる (24 からなら 10)
cli --clock 10 --press menu,16,16,16,enter,down,right,esc,end,up,up,up,up,enter,enter,esc
grep -q '^clock=16$' cli.cfg || { cat out.txt cli.cfg; echo "NG: the menu did not show the command line clock"; exit 1; }
# メニューの Restart でも、コマンドラインの指定は残る
printf '# Restart\n' > cli.cfg
cli --mercury --press menu,end,up,up,enter
[ "$(grep -c '^Mercury Unit at ' out.txt)" = 2 ] || { cat out.txt; echo "NG: Restart dropped --mercury"; exit 1; }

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
if [ -n "$IPL30" ]; then
  sram_run --cpu 68030 --ipl "$IPL30"
  saved sr/cfgdir/sram30.dat
  sram_run --cpu 68060 --ipl "$IPL30"
  saved sr/cfgdir/sram060.dat
fi
# ファイルの指定はディレクトリより強く、CPU が違っても同じファイル
printf 'sram_dir=cfgdir\nsram=one.dat\n' > sr/pix68k.cfg
sram_run
saved sr/one.dat
if [ -n "$IPL30" ]; then
  sram_run --cpu 68030 --ipl "$IPL30"
  saved sr/one.dat
fi
# コマンドラインは設定ファイルより強い。--sram は --sram-dir より強い (順は問わない)
sram_run --sram-dir sr/clidir
saved sr/clidir/sram.dat
sram_run --sram sr/cli.dat --sram-dir sr/clidir
saved sr/cli.dat
# 組み合わせの sram_dir= は、pix68k.cfg の sram= より強い。pix68k.cfg の指定は組み合わせでも使う
printf 'sram_dir=prdir\n' > sr/pix68k-dir.cfg
printf 'clock=10\n' > sr/pix68k-other.cfg
sram_run --profile dir
saved sr/prdir/sram.dat
sram_run --profile other
saved sr/one.dat
if [ -n "$IPL30" ]; then
  printf 'cpu=68030\n' > sr/pix68k-cpu.cfg
  sram_run --profile cpu --ipl "$IPL30"
  saved sr/one.dat
fi
# --no-sram なら書かない
sram_run --no-sram
[ ! -e sr/one.dat ] || { cat out.txt; echo "NG: --no-sram wrote SRAM"; exit 1; }
# Save settings は sram= と sram_dir= の行を変えず、--sram-dir の値を書かない
rm sr/pix68k-*.cfg # 組み合わせがあると、System のページの項目がずれる (Boot profile)
printf 'sram_dir=cfgdir\nsram=one.dat\n' > sr/pix68k.cfg
sram_run --sram-dir sr/clidir --press-after 60 --press menu,16,16,16,enter,down,left,esc,end,up,up,up,up,enter,enter,esc
want 'menu: settings saved to '
grep -q '^clock=10$' sr/pix68k.cfg || { cat out.txt sr/pix68k.cfg; echo "NG: clock not saved"; exit 1; }
[ "$(grep sram sr/pix68k.cfg)" = "$(printf 'sram_dir=cfgdir\nsram=one.dat')" ] || { cat sr/pix68k.cfg; echo "NG: sram lines changed"; exit 1; }

# 起動の組み合わせ: System のページの先頭の Boot profile で Enter。一覧は pix68k.cfg、alpha の順で、いまのものから始まる。
# 選んで Enter を押すと確かめ (はじめは No) が出るので、下の Yes を選ぶ
mkdir prof
printf '# base\n' > prof/pix68k.cfg
printf '# alpha profile\nmercury=on\n' > prof/pix68k-alpha.cfg
prof() {
  "$PIX68K" -r "$ROM_DIR" --config prof/pix68k.cfg --no-sram --no-wait --no-audio --frames 200 --press-after 60 "$@" \
    > out.txt 2>&1 || { cat out.txt; echo "NG: boot profile"; exit 1; }
}
after_switch() { sed -n '/^restarting with /,$p' out.txt > after.txt; }
prof --press menu,16,16,16,enter,enter,down,enter,down,enter
want 'restarting with profile alpha'
after_switch
grep -q '^Mercury Unit at ' after.txt || { cat out.txt; echo "NG: the profile was not used"; exit 1; }
# alpha から pix68k.cfg に戻る
prof --profile alpha --press menu,16,16,16,enter,enter,up,enter,down,enter
want 'restarting with pix68k.cfg'
after_switch
grep -q '^Mercury Unit at ' after.txt && { cat out.txt; echo "NG: still using the profile"; exit 1; }
# コマンドラインの指定は、切り替えたあとも組み合わせより優先する
prof --mercury --profile alpha --press menu,16,16,16,enter,enter,up,enter,down,enter
after_switch
grep -q '^Mercury Unit at ' after.txt || { cat out.txt; echo "NG: the switch dropped --mercury"; exit 1; }
# 切り替えは設定を保存しない
[ "$(cat prof/pix68k.cfg)" = '# base' ] || { echo "NG: pix68k.cfg was written"; cat prof/pix68k.cfg; exit 1; }

# ---- コマンドラインの指定、SRAM の保存先、起動の組み合わせを同時に使う
mkdir mix mix/x mix/pd mix/r1 mix/r2
mix() {
  "$PIX68K" -r "$ROM_DIR" --config mix/pix68k.cfg --no-wait --no-audio --frames 200 --press-after 60 "$@" \
    > out.txt 2>&1 || { cat out.txt; echo "NG: combined options"; exit 1; }
}
same() { [ "$(cat "$1")" = "$(printf "$2")" ] || { cat out.txt; echo "NG: $1"; cat "$1"; exit 1; }; }
base='sram=one.dat\nclock=16\nosd=off'
alpha='sram_dir=pd\nclock=24\nmercury=on\nmercury_rhythm=r2'
printf "$base\n" > mix/pix68k.cfg
printf "$alpha\n" > mix/pix68k-alpha.cfg
# --sram-dir は、組み合わせを替えたあとも、pix68k.cfg の sram= と組み合わせの sram_dir= より強い。切り替えではファイルを書かない
mix --sram-dir mix/x --press menu,16,16,16,enter,enter,down,enter,down,enter
want 'restarting with profile alpha'
[ "$(grep -cE '^SRAM saved: (.*/)?mix/x/sram\.dat$' out.txt)" -ge 1 ] || { cat out.txt; echo "NG: --sram-dir with a profile"; exit 1; }
[ ! -e mix/one.dat ] && [ ! -e mix/pd/sram.dat ] || { cat out.txt; echo "NG: SRAM went to the settings file's place"; exit 1; }
same mix/pix68k.cfg "$base"
same mix/pix68k-alpha.cfg "$alpha"
# 組み合わせで動かし、RAM だけを変えて保存する。--clock と --sram-dir の値は、どちらのファイルにも書かない
mix --sram-dir mix/x --clock 10 --profile alpha --press menu,16,16,16,enter,down,down,down,right,esc,end,up,up,up,up,enter,enter,esc
want 'menu: settings saved to '
same mix/pix68k.cfg "$base"
same mix/pix68k-alpha.cfg "$alpha\nram=5"
# --sram-dir がなければ、組み合わせの sram_dir= になる
mix --press menu,16,16,16,enter,enter,down,enter,down,enter
wantre '^SRAM saved: (.*/)?mix/one\.dat$'
wantre '^SRAM saved: (.*/)?mix/pd/sram\.dat$'
# リズムの音のディレクトリが違う組み合わせに替えたら、読み直す
printf 'mercury=on\nmercury_rhythm=r1\n' > mix/pix68k.cfg
mix --no-sram --press menu,16,16,16,enter,enter,down,enter,down,enter
wantre '^Mercury Unit: no rhythm sounds .*/mix/r1\)$'
wantre '^Mercury Unit: no rhythm sounds .*/mix/r2\)$'

# 設定のパスは 127 バイトまでなので、絶対パスにすると入りきらないことがある。Restart しても、同じパスから読む
long=$(printf 'd%.0s' 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20)
long=$long$long$long$long/$long$long$long$long
mkdir -p "$long"
printf 'midi=on\nmidi_out=sc55\nmidi_sc55=r\n' > "$long/pix68k.cfg"
printf '# base\n' > short.cfg
restart_midi() {
  "$PIX68K" -r "$ROM_DIR" "$@" --no-sram --no-wait --wav midi.wav --frames 200 --press-after 60 --press menu,end,up,up,enter \
    > out.txt 2>&1 || { cat out.txt; echo "NG: Restart with a long path"; exit 1; }
  [ "$(grep -c "^midi: .*/$long/r: no " out.txt)" = 2 ] || { cat out.txt; echo "NG: Restart changed the long path"; exit 1; }
}
restart_midi --config "$long/pix68k.cfg"
restart_midi --config short.cfg --midi --midi-out sc55 --midi-sc55 "$long/r"
# 相対パスなら入り、絶対パスにすると入りきらないディスクのイメージも同じ (設定ファイルが、今のディレクトリにあるときと、
# ほかにあるとき)
rel=$(printf 'r%.0s' 1 2 3 4 5 6 7 8 9 10 11)
rel=$rel$rel$rel$rel$rel$rel$rel$rel$rel$rel
mkdir "$rel"
dd if=/dev/zero of="$rel/a.hdf" bs=1024 count=10240 2>/dev/null
cp "$rel/a.hdf" "$rel/b.hds"
dd if=/dev/zero of="$rel/c.iso" bs=2048 count=32 2>/dev/null
restart_images() {
  files=$1
  shift
  for c in short.cfg mix/pix68k.cfg; do
    "$PIX68K" -r "$ROM_DIR" --config $c --read-only --no-sram --no-wait --no-audio --frames 200 --press-after 60 \
      --press menu,end,up,up,enter "$@" > out.txt 2>&1 || { cat out.txt; echo "NG: Restart with long image paths"; exit 1; }
    for f in $files; do
      [ "$(grep -cE "^S[AC]SI ID [0-9]( \(built-in\))?: $rel/$f \(" out.txt)" = 2 ] || { cat out.txt; echo "NG: Restart changed the path of $f"; exit 1; }
    done
  done
}
restart_images a.hdf -h "$rel/a.hdf"

if [ -n "$IPL30" ]; then
  # SCSI と CD-ROM は、X68030 の内蔵 SCSI につなぐ
  restart_images "b.hds c.iso" --cpu 68030 --ipl "$IPL30" --sc 0 "$rel/b.hds" --cd "$rel/c.iso"
  # cpu=68030 では clock= を使わないが、メニューには設定ファイルの値を出す。68000 にして → を押すと 24 から 10 になる
  printf 'cpu=68030\nclock=24\n' > cpu.cfg
  "$PIX68K" -r "$ROM_DIR" --ipl "$IPL30" --config cpu.cfg --no-sram --no-wait --no-audio --frames 200 --press-after 60 \
    --press menu,16,16,16,enter,left,down,right,esc,end,up,up,up,up,enter,enter,esc > out.txt 2>&1 || { cat out.txt; echo "NG: cpu run"; exit 1; }
  same cpu.cfg 'cpu=68000\nclock=10'
fi
# Save as new: 保存先のページで下に 1 つ。名前の案は入っている FD から作る (Game.xdf → game)。はじめは Save を選んであるので、
# 続けて Enter で保存する。元が pix68k.cfg だけなら、共通の項目 (osd) は写さない。--clock の値は書かない。
# 保存したあとに変えて Save settings (Overwrite) すると、新しい組み合わせに書く (組み合わせができたので、System のページの先頭に
# Boot profile が増える)。Restart でもそれを使い続ける
mkdir new
head -c 1261568 /dev/zero > new/Game.xdf
base='# base\nosd=off\nclock=16\nmystery=1\nfd1=Game.xdf'
printf "$base\n" > new/pix68k.cfg
new() {
  "$PIX68K" -r "$ROM_DIR" --config new/pix68k.cfg --no-sram --no-wait --no-audio --frames 300 --press-after 60 "$@" \
    > out.txt 2>&1 || { cat out.txt; echo "NG: Save as new"; exit 1; }
}
system=menu,16,16,16,enter
save=end,up,up,up,up,enter
new --clock 10 --press $system,down,down,right,esc,$save,down,enter,enter,16,16,16,enter,home,down,down,down,right,esc,$save,enter,end,up,up,enter
wantre 'menu: settings saved to /.*/new/pix68k-game\.cfg; now using profile game '
wantre 'menu: settings saved to /.*/new/pix68k-game\.cfg$'
want 'restarting with the new settings (profile game)'
same new/pix68k.cfg "$base"
same new/pix68k-game.cfg '# Game\n# base\nclock=16\nmystery=1\nfd1=Game.xdf\nram=6'
# 作った組み合わせで起動する。同じ名前の案は避けて番号が付く。共通の項目 (osd) の変更は pix68k.cfg に、ほかは新しいほうに書き、
# 元の組み合わせは変えない
cp new/pix68k-game.cfg game.cfg
new --profile game --osd on --press $system,down,down,down,right,esc,$save,down,enter,enter,esc
wantre 'menu: settings saved to /.*/new/pix68k-game-?2\.cfg; now using profile '
cmp new/pix68k-game.cfg game.cfg || { echo "NG: the old profile was changed"; exit 1; }
grep -q '^osd=on$' new/pix68k.cfg || { cat new/pix68k.cfg; echo "NG: osd not in pix68k.cfg"; exit 1; }
grep -q '^ram=7$' new/pix68k-game*2.cfg || { cat new/pix68k-game*2.cfg; echo "NG: ram not in the new profile"; exit 1; }
# 同じ名前を打つと、置き換えてよいかを尋ねる (題は、案の名前 game-3 のときのまま)。はじめは No で、名前に戻るだけ。Yes なら置き換える (0a,04,10,08 は g a m e)
ram="$system,home,down,down,down,right,esc" # 組み合わせがあるときの RAM を 1 つ増やす
del=2a,2a,2a,2a # Backspace
name="$save,down,enter,$del,$del,$del,0a,04,10,08,enter" # 案の名前を消して game と打ち、Save
cp -R new before
new --press $ram,$name,enter,esc,esc,esc,esc
diff -r new before || { echo "NG: replaced without a yes"; exit 1; }
new --press $ram,$name,down,enter,esc
wantre 'menu: settings saved to /.*/new/pix68k-game\.cfg; now using profile game '
same new/pix68k-game.cfg '# Game (3)\n# base\nclock=16\nmystery=1\nfd1=Game.xdf\nram=5'
[ "$(ls new)" = "$(ls before)" ] || { ls new; echo "NG: replacing made another file"; exit 1; }
# 動いている組み合わせと同じ名前なら、Overwrite と同じ
new --profile game --press $ram,$name,down,enter,esc
wantre 'menu: settings saved to /.*/new/pix68k-game\.cfg$'
same new/pix68k-game.cfg '# Game (3)\n# base\nclock=16\nmystery=1\nfd1=Game.xdf\nram=6'
# 大文字と小文字だけが違う名前も同じ組み合わせとみなす: 案は番号で避け、打てば尋ねて、その綴りのファイルを置き換える
mkdir case
cp new/Game.xdf case/Game.xdf
printf "$base\n" > case/pix68k.cfg
printf 'clock=24\n' > case/pix68k-GAME.cfg
if [ ! -e case/pix68k-game.cfg ]; then
  # 大文字と小文字を区別するファイルシステムで、「Replace?」に答えるまでの間に pix68k-game.cfg ができたら、どちらも置き換えない。
  # もう一度 Save を選ぶと尋ね直し、Yes なら、いま名前が合うほうを置き換える
  export PIX68K_TEST_NEW_PROFILE=ask=pix68k-game.cfg
  new --config case/pix68k.cfg --press $ram,$name,down,enter,esc,esc,esc,esc
  same case/pix68k-GAME.cfg 'clock=24'
  same case/pix68k-game.cfg other
  rm case/pix68k-game.cfg
  new --config case/pix68k.cfg --press $ram,$name,down,enter,enter,down,enter,esc
  unset PIX68K_TEST_NEW_PROFILE
  want 'now using profile game '
  same case/pix68k-GAME.cfg 'clock=24'
  rm case/pix68k-game.cfg
else
  echo 'skipped: names differing only in case, made while asking (case-insensitive file system)'
fi
new --config case/pix68k.cfg --press $ram,$name,enter,esc,esc,esc,esc
same case/pix68k-GAME.cfg 'clock=24'
new --config case/pix68k.cfg --press $ram,$name,down,enter,esc
want 'now using profile GAME (start with --profile GAME next time)'
grep -q '^ram=5$' case/pix68k-GAME.cfg || { cat case/pix68k-GAME.cfg; echo "NG: GAME was not replaced"; exit 1; }
new --config case/pix68k.cfg --press menu,$save,down,enter,enter,esc
want 'now using profile game-2 '
[ "$(ls case | LC_ALL=C sort | tr '\n' ' ')" = 'Game.xdf pix68k-GAME.cfg pix68k-game-2.cfg pix68k.cfg ' ] || { ls case; echo "NG: names differing only in case"; exit 1; }
# --config のファイル自身になる名前、それを指すシンボリックリンク、リンク先のないシンボリックリンクは断る。案の名前も避ける
mkdir self self/link self/dangling
printf "$base\n" > self/pix68k-game.cfg
cp self/pix68k-game.cfg self/link/pix68k-game.cfg
ln -s pix68k-game.cfg self/link/main.cfg
cp self/pix68k-game.cfg self/dangling/pix68k.cfg
ln -s nowhere.cfg self/dangling/pix68k-game.cfg
for d in self self/link self/dangling; do cp new/Game.xdf $d/Game.xdf; done
cp -R self self.before
for c in self/pix68k-game.cfg self/link/main.cfg self/dangling/pix68k.cfg; do
  # 断らなければ、確かめ (Yes) まで進んで置き換える並び
  new --config $c --press $ram,$name,down,enter,esc,esc,esc,esc
  grep -q 'settings saved' out.txt && { echo "NG: saved over $c"; exit 1; }
done
for f in pix68k-game.cfg link/pix68k-game.cfg dangling/pix68k.cfg; do
  cmp self/$f self.before/$f || { echo "NG: self/$f was changed"; exit 1; }
done
[ -L self/link/main.cfg ] && [ "$(readlink self/dangling/pix68k-game.cfg)" = nowhere.cfg ] || { echo "NG: a link was replaced"; exit 1; }
[ "$(cd self && find . | sort)" = "$(cd self.before && find . | sort)" ] || { find self; echo "NG: files made"; exit 1; }
new --config self/pix68k-game.cfg --press menu,$save,down,enter,enter,esc
want 'now using profile game-2 '
cmp self/pix68k-game.cfg self.before/pix68k-game.cfg || { echo "NG: the --config file was changed"; exit 1; }
# 名前を確かめたあとに、ほかのプログラムが同じ名前のファイルを作ったら、置き換えない。先に書いた共通の項目 (osd) も元に戻す。
# 失敗したあとの Overwrite は、前の組み合わせに書く
mkdir race
cp new/Game.xdf race/Game.xdf
printf "$base\n" > race/pix68k.cfg
printf 'clock=24\nfd1=Game.xdf\n' > race/pix68k-old.cfg
export PIX68K_TEST_NEW_PROFILE=commit=pix68k-game.cfg
new --config race/pix68k.cfg --profile old --osd on --press $ram,$save,down,enter,enter,esc,esc,esc,esc
want 'not saved; already exists: pix68k-game.cfg'
same race/pix68k-game.cfg other
same race/pix68k.cfg "$base"
same race/pix68k-old.cfg 'clock=24\nfd1=Game.xdf'
[ "$(ls race | wc -l)" -eq 4 ] || { ls race; echo "NG: work files left"; exit 1; }
rm race/pix68k-game.cfg
new --config race/pix68k.cfg --profile old --press $ram,$save,down,enter,enter,esc,esc,$save,enter,esc
unset PIX68K_TEST_NEW_PROFILE
want 'not saved; already exists: pix68k-game.cfg'
wantre 'menu: settings saved to /.*/race/pix68k-old\.cfg$'
same race/pix68k-old.cfg 'clock=24\nfd1=Game.xdf\nram=5'
same race/pix68k-game.cfg other
# 書けなければ、どのファイルも変えずに、作業ファイルも残さない (root は書けるので試さない)
if [ "$(id -u)" != 0 ]; then
  rm -r before; cp -R new before
  chmod a-w new
  new --press $ram,$save,down,enter,enter,esc,esc,esc
  chmod u+w new
  want 'not saved; cannot write pix68k-'
  diff -r new before || { echo "NG: files changed"; exit 1; }
fi
# --config がなければ、保存先は選べない
"$PIX68K" -r "$ROM_DIR" --no-sram --no-wait --no-audio --frames 200 --press-after 60 --press menu,$save,esc > out.txt 2>&1 ||
  { cat out.txt; echo "NG: no --config"; exit 1; }
want 'no settings file (use --config)'

# Quit: --frames を待たずに、作り直さずに、正常に終わる。SRAM も書く
"$PIX68K" -r "$ROM_DIR" --sram quit.dat --no-wait --no-audio --frames 2000 --press-after 200 --press menu,end,up,enter > out.txt 2>&1 ||
  { cat out.txt; echo "NG: Quit failed"; exit 1; }
want 'menu: closed'
grep -q '^restarting' out.txt && { cat out.txt; echo "NG: Quit restarted"; exit 1; }
frames=$(sed -n 's/^\([0-9]*\) frames: .*/\1/p' out.txt)
[ -n "$frames" ] && [ "$frames" -lt 2000 ] || { cat out.txt; echo "NG: Quit did not exit"; exit 1; }
# 終わるときに出す速さに、メニューを開いていた間を入れない (入れると 300 フレーム/秒を超える)
run 400 menu
sed -n 's/^400 frames: .* \([0-9.]*\) frames\/s emulated (menu: .*/\1/p' out.txt | awk '$1 > 45 && $1 < 70 { ok = 1 } END { exit !ok }' ||
  { echo "NG: the time in the menu was counted"; exit 1; }
[ -s quit.dat ] || { cat out.txt; echo "NG: Quit did not save SRAM"; exit 1; }
# --write-back のディスクも書き、変えた設定は捨てる。FD は、起動すると自分 (先頭のセクタ) を次のセクタに書いて止まる:
#   bra.s +2 / nop / lea $2000.w,a1 / move.w #$9070,d1 / move.l #$03000002,d2 / move.l #1024,d3 / moveq #$45,d0 (_B_WRITE) / trap #15 / bra.s *
mkdir quit
printf 'clock=16\nfd0=boot.xdf\n' > quit/pix68k.cfg
{ printf '\140\002\116\161\103\370\040\000\062\074\220\160\044\074\003\000\000\002\046\074\000\000\004\000\160\105\116\117\140\376'
  head -c 1261538 /dev/zero; } > quit/boot.xdf
head -c 1024 quit/boot.xdf > sector
cp quit/boot.xdf boot.xdf
for wb in '' --write-back; do
  "$PIX68K" -r "$ROM_DIR" --config quit/pix68k.cfg $wb --no-sram --no-wait --no-audio --frames 3000 --press-after 900 \
    --press $system,down,left,esc,end,up,enter > out.txt 2>&1 || { cat out.txt; echo "NG: Quit with a disk"; exit 1; }
  same quit/pix68k.cfg 'clock=16\nfd0=boot.xdf'
  if [ -z "$wb" ]; then
    want 'was written, but not saved (use --write-back)'
    cmp quit/boot.xdf boot.xdf || { echo "NG: Quit saved the disk without --write-back"; exit 1; }
  fi
done
wantre '^disk saved: /.*/quit/boot\.xdf$'
tail -c +1025 quit/boot.xdf | head -c 1024 | cmp - sector || { echo "NG: Quit did not save the disk"; exit 1; }
echo OK
