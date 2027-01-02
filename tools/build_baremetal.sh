#!/bin/sh
# ベアメタル版をビルドする。
#   使い方: tools/build_baremetal.sh <1|2|3|4|5> [--qemu]
#   PIX68K_CPU020=0 を付けると 68030 / 68060 のコアを入れない (68000 だけ)。既定は 1 (入れる)
#   出力: build/baremetal-raspi<N>[-qemu]/app/kernel.img (Pi Zero / Zero W / Pi 1) / kernel7.img (Pi 2) / kernel8.img (Pi 3) / kernel8-rpi4.img (Pi 4、Pi 400) /
#         kernel_2712.img (Pi 5)
# Pi Zero / Zero W / Pi 1 (BCM2835、ARM1176。<N> は 1) は 32 ビットで、コアが 1 つ (baremetal/single_core.h。試験中、#432)。
# Pi 2 (BCM2836、Cortex-A7) も 32 ビット (AArch32) で、どちらもコンパイラは arm-none-eabi-gcc (PREFIX32 で接頭辞を変えられる)。
# Homebrew の 16.2.0 と Arm GNU Toolchain 15.2.Rel1 で確かめてある。Ubuntu のパッケージの 14.2.1 は使えない (Cortex-A7 で
# 未定義命令になる ldrd を出す。ビルドの最後の tools/baremetal_arm32_check.sh が見つけて失敗にする)。
# Pi 2 版は 68000 だけで、68030 / 68060 のコアは入らない (FPU の計算が 128 ビットの整数 (unsigned __int128) を使い、
# 32 ビットの ARM の GCC にはないため)。数値演算プロセッサボードも入れていない
# Circle はビルド先ごとに設定が違うので、external/circle をビルドディレクトリに写してからビルドする。
set -eu
usage() { echo "usage: $0 <1|2|3|4|5> [--qemu]" >&2; exit 2; }
[ $# -ge 1 ] && [ $# -le 2 ] || usage
N=$1
case $N in 1|2|3|4|5) ;; *) usage ;; esac
QEMU=
if [ $# -eq 2 ]; then
  [ "$2" = --qemu ] || usage
  [ "$N" = 3 ] || { echo "QEMU は raspi3b だけ対応している" >&2; exit 2; }
  QEMU=--qemu
fi
if [ "$N" -le 2 ]; then
  PREFIX=${PREFIX32:-arm-none-eabi-}
else
  PREFIX=${PREFIX64:-aarch64-elf-}
fi
ROOT=$(cd "$(dirname "$0")/.." && pwd)
# 68000 のコアは submodule の external/yac68k にある
[ -f "$ROOT/external/yac68k/yac68k.mk" ] ||
  { echo "external/yac68k がない (git submodule update --init external/yac68k)" >&2; exit 2; }
# USB-FDD の実物のディスクに書く関数 (#386) は Pi 4 / Pi 5 だけに入れる (使うには pix68k.cfg の experimental_usb_fdd_write= が要る)
case $N in 4|5) UFD_WRITE=1 ;; *) UFD_WRITE= ;; esac
# Pi だけで更新する機能 (#438。GitHub の Releases に HTTPS でつなぐ。BearSSL を使い、カーネルが約 160KB 大きくなる) は、
# 既定で入れる。PIX68K_OTA=0 なら入れない。
# Pi Zero / Pi 1 版 (N=1) には入れない。リリースの zip に Pi 1 のカーネルがなく、config.txt の kernel= の入れ替え
# (src/platform/config_kernel.h の otherKernelName) にも Pi 1 の組がないので、更新できない
if [ "$N" = 1 ]; then
  [ "${PIX68K_OTA:-0}" = 0 ] || { echo "Pi Zero / Pi 1 版には Pi だけで更新する機能を入れられない (PIX68K_OTA=${PIX68K_OTA})" >&2; exit 2; }
  OTA=0
else
  OTA=${PIX68K_OTA:-1}
fi
# Wi-Fi (#407、試作) を入れるのは PIX68K_WIFI=1 のときだけ (Pi 3 / Zero 2 W (#425)、Pi 4 / Pi 400、Pi 5 (#436))。既定のカーネルには入らない。
# QEMU 用のビルドには入れない (Circle の configure --qemu が NO_SDHOST を付け、SD カードと Wi-Fi が同じ EMMC を取り合う)
WIFI=
if [ "${PIX68K_WIFI:-0}" = 1 ]; then
  case $N in 3|4|5) ;; *) echo "PIX68K_WIFI=1 は Pi 3 / Zero 2 W 版、Pi 4 / Pi 400 版、Pi 5 版だけ" >&2; exit 2 ;; esac
  [ -z "$QEMU" ] || { echo "PIX68K_WIFI=1 は QEMU 用のビルドには使えない" >&2; exit 2; }
  WIFI=1
  [ -f "$ROOT/external/circle/addon/wlan/hostap/README" ] ||
    { echo "hostap がない (git -C external/circle submodule update --init --depth 1 addon/wlan/hostap)" >&2; exit 2; }
fi
# 試験用 (#571): PIX68K_TICK_WRAP_TEST=<秒> を付けると、Circle の時刻の換算 (CTimer::GetClockTicks64()) の前にカウンタに値を
# 足し、Circle の元の式なら起動からその秒数であふれる時刻にする (理由は tools/circle_timer_patch.sh に書いた)。
# 起動から約 95 時間たったときの動きを数分で確かめるためのもので、配るカーネルには付けない。付けたときは版の後ろに
# -tickwrap<秒> を足し (起動時のログと GET /version に出る)、ふだんのビルドと別のフォルダ (build/baremetal-raspi<N>-tickwrap<秒>) に
# 作る (ふだんのカーネルを上書きして、試験用のものを誤って配らないように)。AArch64 の Pi 3 / Pi 4 / Pi 5 版だけ。
# 秒は 1〜86400 (1 日)。0 から始まる数も 10 進数として読む
TICK_WRAP=${PIX68K_TICK_WRAP_TEST:-}
if [ -n "$TICK_WRAP" ]; then
  case $TICK_WRAP in *[!0-9]*) echo "PIX68K_TICK_WRAP_TEST は秒の数: $TICK_WRAP" >&2; exit 2 ;; esac
  TICK_WRAP=$(printf %s "$TICK_WRAP" | sed 's/^0*//')
  case $TICK_WRAP in ''|??????*) echo "PIX68K_TICK_WRAP_TEST は 1〜86400: ${PIX68K_TICK_WRAP_TEST}" >&2; exit 2 ;; esac
  [ "$TICK_WRAP" -le 86400 ] || { echo "PIX68K_TICK_WRAP_TEST は 1〜86400: $TICK_WRAP" >&2; exit 2; }
  case $N in 3|4|5) ;; *) echo "PIX68K_TICK_WRAP_TEST は Pi 3 / Pi 4 / Pi 5 版だけ" >&2; exit 2 ;; esac
fi
OUT=$ROOT/build/baremetal-raspi$N${QEMU:+-qemu}${TICK_WRAP:+-tickwrap$TICK_WRAP}
mkdir -p "$OUT"
# 前のビルドのイメージを先に消す。途中のどこで失敗しても (Circle の設定、ライブラリ、アプリ、最後の _end の検査)、
# 古いイメージが残って、誤って SD カードに写すことがないようにする
rm -f "$OUT"/app/kernel*.img

# ソースは --delete で揃える (submodule の更新で消えたファイルを残さない)。
# ビルドの生成物は除外するので消えない。external/circle の中で直接ビルドしたときの生成物も写さない
rsync -a --delete --exclude .git \
  --exclude '*.o' --exclude '*.a' --exclude '*.d' --exclude '*.elf' --exclude '*.img' --exclude '*.map' \
  --exclude '*.lst' --exclude Config.mk --exclude .pix68k-config --exclude /addon/fatfs/ffconf.h --exclude /addon/fatfs/ff.c \
  --exclude /include/circle/timer.h --exclude /lib/usb/dwhcidevice.cpp --exclude /lib/usb/dwhciframeschedper.cpp --exclude /lib/net/udpconnection.cpp \
  --exclude /lib/usb/usbfloppydevice.cpp --exclude /include/circle/usb/usbfloppydevice.h --exclude /lib/usb/xhciendpoint.cpp \
  --exclude /lib/usb/usbdevicefactory.cpp --exclude /include/circle/usb/usbrequest.h --exclude /lib/usb/xhcieventmanager.cpp \
  --exclude /include/circle/usb/xhciendpoint.h \
  --exclude /lib/usb/usbserialhost.cpp --exclude /include/circle/usb/usbserialhost.h \
  --exclude /lib/dmachannel.cpp --exclude /lib/dma4channel.cpp --exclude /lib/sound/dmasoundbuffers.cpp \
  --exclude /lib/usb/xhcirootport.cpp --exclude /lib/usb/usbstandardhub.cpp --exclude /lib/usb/xhcicommandmanager.cpp \
  --exclude /include/circle/usb/xhcicommandmanager.h --exclude /lib/usb/xhciusbdevice.cpp --exclude /lib/usb/usbdevice.cpp \
  --exclude /lib/bcm54213.cpp --exclude /lib/usb/usbkeyboard.cpp --exclude /lib/bcmframebuffer.cpp --exclude /include/circle/usb/pix68k_ufi_gate.h --exclude /include/circle/usb/pix68k_ptp.h --exclude /include/circle/usb/pix68k_usb_load.h \
  --exclude /lib/timer.cpp --exclude /include/circle/pix68k_counter_ticks.h \
  --exclude /lib/usb/usbmidihost.cpp --exclude /include/circle/usb/usbmidihost.h --exclude /include/circle/usb/usbdevice.h \
  --exclude /lib/usb/usbgamepad.cpp --exclude /include/circle/usb/usbgamepad.h --exclude /lib/usb/usbgamepadps4.cpp \
  --exclude /lib/usb/usbhiddevice.cpp --exclude /include/circle/usb/usbhiddevice.h \
  "$ROOT/external/circle/" "$OUT/circle/"
cd "$OUT/circle"
if [ -n "$WIFI" ]; then sh "$ROOT/tools/circle_wlan_patch.sh" "$ROOT/external/circle" .; fi
# FatFs の設定は tools/ffconf_patch.sh で書き換える (fast seek、UTF-8 のファイル名など。理由はそちらに書いた)。
# submodule は変えず、写した先だけを書き換える (中身が変わったときだけ置き換え、毎回 FatFs を作り直さないようにする)
FFCONF=addon/fatfs/ffconf.h
sh "$ROOT/tools/ffconf_patch.sh" "$ROOT/external/circle/$FFCONF" "$FFCONF.tmp"
if cmp -s "$FFCONF.tmp" "$FFCONF"; then rm "$FFCONF.tmp"; else mv "$FFCONF.tmp" "$FFCONF"; fi
# FatFs の読み込み: ディスクの上で続いているクラスタを 1 回で読む (#801。理由は tools/fatfs_run_patch.sh に書いた)
FFC=addon/fatfs/ff.c
sh "$ROOT/tools/fatfs_run_patch.sh" "$ROOT/external/circle/$FFC" "$FFC.tmp"
if cmp -s "$FFC.tmp" "$FFC"; then rm "$FFC.tmp"; else mv "$FFC.tmp" "$FFC"; fi
# CTimer::MsDelay(): pix68k_msdelay_hook (baremetal/kernel.cpp) が nullptr でなければ、それを呼ぶ (ほかのコアが読む間に
# コア 0 が nullptr に戻すことがあるので、1 回だけ読む)。
# USB の装置を探している間 (ハブの電源を入れて待つなど、待ち時間のほとんどは MsDelay()) に、コア 0 が画面を写し、
# 大きなイメージのチャンクを読めるようにする (kernel.cpp の ScanUsb())。ffconf.h と同じく、写した先だけを書き換える
TIMERH=include/circle/timer.h
awk -v old='{ SimpleMsDelay (nMilliSeconds); }' \
    -v new='{ void (*h) (unsigned) = pix68k_msdelay_hook; if (h) h (nMilliSeconds); else SimpleMsDelay (nMilliSeconds); }' '
  /^class CTimer/ && !d { print "extern \"C\" void (*volatile pix68k_msdelay_hook) (unsigned nMilliSeconds);"; d = 1 }
  index($0, "void MsDelay (unsigned nMilliSeconds)") && (i = index($0, old)) {
    $0 = substr($0, 1, i - 1) new substr($0, i + length(old)); m = 1
  }
  { print }
  END { if (!d || !m) exit 1 }' "$ROOT/external/circle/$TIMERH" > "$TIMERH.tmp" ||
  { echo "CTimer::MsDelay() not found in $TIMERH" >&2; exit 1; }
if cmp -s "$TIMERH.tmp" "$TIMERH"; then rm "$TIMERH.tmp"; else mv "$TIMERH.tmp" "$TIMERH"; fi
# QEMU 用のビルドだけ、DWHCI (Pi 3 の USB ホストコントローラ) のドライバの、転送が終わったときの割り込みの状態から、
# 転送が終わっている (XFER_COMPLETE) ときは NAK と NYET を外す。QEMU の DWC2 (hw/usb/hcd-dwc2.c) は、bulk の IN に
# 装置が NAK を返すと、HCINT に NAK を立てたまま自分で送り直し、データが届いて終わったときも NAK を消さない。
# Circle はその NAK を見て「データがない」と扱い、受け取った長さを 0 にするので、usb-net のフレームが消える
# (Mac の QEMU 11.1 で、USE_NAK_USB_FIX がないと DHCP の答えを受け取れなかったのはこのため)。
# 前は Circle の USE_NAK_USB_FIX (NAK で転送を終え、チャネルを止める) で避けていたが、QEMU はチャネルを止めても
# (HCCHAR の CHDIS) 送り直しをやめない。止めたチャネルがフレームを受け取り、Circle が次の転送でそれを上書きするので、
# HTTP の SYN などがほとんど届かなかった (#117。x86_64 の Linux の QEMU 10.2 の -trace で確かめた)。
# 実機のビルドは写すだけで、書き換えない (実機では確かめていない)
DWHCI=lib/usb/dwhcidevice.cpp
if [ -n "$QEMU" ]; then
  awk -v old='pStageData->TransactionComplete (ChanInterrupt.Read (),' \
      -v new='pStageData->TransactionComplete ((ChanInterrupt.Read () & DWHCI_HOST_CHAN_INT_XFER_COMPLETE) ? (ChanInterrupt.Get () & ~(DWHCI_HOST_CHAN_INT_NAK | DWHCI_HOST_CHAN_INT_NYET)) : ChanInterrupt.Get (),' '
    (i = index($0, old)) { $0 = substr($0, 1, i - 1) new substr($0, i + length(old)); m++ }
    { print }
    END { if (m != 1) exit 1 }' "$ROOT/external/circle/$DWHCI" > "$DWHCI.qemu" ||
    { echo "TransactionComplete (ChanInterrupt.Read (), ... not found once in $DWHCI" >&2; exit 1; }
else
  cp "$ROOT/external/circle/$DWHCI" "$DWHCI.qemu"
fi
# QEMU 用のビルドだけ、閉じた UDP の接続 (CUDPConnection) は、届いたパケットを受け取らない (PacketReceived() の頭で
# 0 を返し、一覧の次の接続に回す)。Circle の DHCP (lib/net/dhcpclient.cpp) は Bind(68) で作った接続を Connect() の中で
# 閉じて作り直すが、閉じた接続が一覧から消えるのは次の CTransportLayer::Process() のとき。それより先に OFFER が届くと、
# 一覧で前にある閉じた接続が OFFER を「受け取った」と返して捨て、4 秒後の送り直しまでアドレスが決まらなかった
# (#136。QEMU の slirp は OFFER をすぐ返し、#117 の直しで受信の転送がいつも待ち受けるので、x86_64 の Linux の QEMU 10.2 でも
# Mac の QEMU 11.1 でも毎回起きた)。
# 実機でも DHCP サーバの答えが速ければ起きうるが、実機では確かめていないので、実機のビルドは写すだけで書き換えない
UDPCONN=lib/net/udpconnection.cpp
if [ -n "$QEMU" ]; then
  awk -v head='int CUDPConnection::PacketReceived (CNetBuffer *pPacket,' '
    index($0, head) == 1 { h++; on = 1 }
    { print }
    on && $0 == "{" { print "\tif (!m_bOpen)\t\t// pix68k (#136): a closed connection must not consume packets"; print "\t{"; print "\t\treturn 0;"; print "\t}"; print ""; on = 0; m++ }
    END { if (h != 1 || m != 1) exit 1 }' "$ROOT/external/circle/$UDPCONN" > "$UDPCONN.tmp" ||
    { echo "CUDPConnection::PacketReceived() not found once in $UDPCONN" >&2; exit 1; }
else
  cp "$ROOT/external/circle/$UDPCONN" "$UDPCONN.tmp"
fi
if cmp -s "$UDPCONN.tmp" "$UDPCONN"; then rm "$UDPCONN.tmp"; else mv "$UDPCONN.tmp" "$UDPCONN"; fi
# USB-FDD のドライバ (CUSBFloppyDiskDevice、ufd1): 1024 バイト/セクタのディスク (X68000 の 2HD) を受け付け、書き込みは
# 送らないようにする。xHCI の転送の時間切れ (3 秒) も、USB-FDD を読む間だけ延ばせるようにする (#286。理由は
# tools/circle_ufd_patch.sh に書いた)。ffconf.h と同じく、写した先だけを書き換える
# xhciendpoint.cpp は下の USB の音の書き換えも重ねるので、ここでは中間のファイル ($XHCIEP.286) に書き出す
UFDCPP=lib/usb/usbfloppydevice.cpp
UFDH=include/circle/usb/usbfloppydevice.h
XHCIEP=lib/usb/xhciendpoint.cpp
sh "$ROOT/tools/circle_ufd_patch.sh" "$ROOT/external/circle/$UFDCPP" "$UFDCPP.tmp" "$ROOT/external/circle/$UFDH" "$UFDH.tmp" \
  "$ROOT/external/circle/$XHCIEP" "$XHCIEP.286" ${UFD_WRITE:+"$ROOT/baremetal/ufd_write.inc"}
UFDGATE=include/circle/usb/pix68k_ufi_gate.h
if [ -n "$UFD_WRITE" ]; then
  cmp -s "$ROOT/src/platform/ufi_gate.h" "$UFDGATE" || cp "$ROOT/src/platform/ufi_gate.h" "$UFDGATE"
fi
for f in "$UFDCPP" "$UFDH"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# DMA のチャネルと、PWM / I2S の音のバッファ: 繰り返し送る転送 (HDMI、PWM、I2S の音) で、送り終えたバッファを割り込みの回数ではなく DMA のレジスタから決める
# (#296。割り込みを取りこぼしたあと、音が 16ms ごとに飛び続けた。理由は tools/circle_dma_patch.sh に書いた)。
# ffconf.h と同じく、写した先だけを書き換える
DMACPP=lib/dmachannel.cpp
DMA4CPP=lib/dma4channel.cpp
DMASND=lib/sound/dmasoundbuffers.cpp
sh "$ROOT/tools/circle_dma_patch.sh" "$ROOT/external/circle/$DMACPP" "$DMACPP.tmp" "$ROOT/external/circle/$DMA4CPP" "$DMA4CPP.tmp" \
  "$ROOT/external/circle/$DMASND" "$DMASND.tmp"
for f in "$DMACPP" "$DMA4CPP" "$DMASND"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# あとからつないだ装置: つないでからリセットするまで待ち、読めなければ探し直す (#308。理由は tools/circle_hotplug_patch.sh に
# 書いた)。ffconf.h と同じく、写した先だけを書き換える
XHCIRP=lib/usb/xhcirootport.cpp
USBHUB=lib/usb/usbstandardhub.cpp
USBDEV=lib/usb/usbdevice.cpp
sh "$ROOT/tools/circle_hotplug_patch.sh" "$ROOT/external/circle/$XHCIRP" "$XHCIRP.tmp" "$ROOT/external/circle/$USBHUB" "$USBHUB.tmp" \
  "$ROOT/external/circle/$USBDEV" "$USBDEV.308" # usbdevice.cpp は、下の USB MIDI の書き換えも重ねる
for f in "$XHCIRP" "$USBHUB"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# xHCI の命令が時間切れになったら命令の列を止め、装置を消すときの失敗で止まらない (#308。理由は
# tools/circle_xhci_cmd_patch.sh に書いた)
XHCICMD=lib/usb/xhcicommandmanager.cpp
XHCICMDH=include/circle/usb/xhcicommandmanager.h
XHCIDEV=lib/usb/xhciusbdevice.cpp
# xhciusbdevice.cpp は下の FUK の書き換えも、xhcicommandmanager は USB の音の書き換えも重ねるので、ここでは中間のファイル (.308) に書き出す
sh "$ROOT/tools/circle_xhci_cmd_patch.sh" "$ROOT/external/circle/$XHCICMD" "$XHCICMD.308" "$ROOT/external/circle/$XHCICMDH" "$XHCICMDH.308" \
  "$ROOT/external/circle/$XHCIDEV" "$XHCIDEV.308"
# USB の音の出力 (#650。理由は tools/circle_iso_patch.sh に書いた): 音の機器のドライバを baremetal/usb_audio.cpp のものにし、
# xHCI のアイソクロナス転送を直す
USBFAC=lib/usb/usbdevicefactory.cpp
USBREQ=include/circle/usb/usbrequest.h
XHCIEV=lib/usb/xhcieventmanager.cpp
XHCIEPH=include/circle/usb/xhciendpoint.h
sh "$ROOT/tools/circle_iso_patch.sh" "$ROOT/external/circle/$USBFAC" "$USBFAC.650" "$ROOT/external/circle/$USBREQ" "$USBREQ.tmp" \
  "$ROOT/external/circle/$XHCIEV" "$XHCIEV.tmp" "$ROOT/external/circle/$XHCIEPH" "$XHCIEPH.tmp" "$XHCIEP.286" "$XHCIEP.tmp" \
  "$XHCICMDH.308" "$XHCICMDH.tmp" "$XHCICMD.308" "$XHCICMD.tmp"
rm "$XHCIEP.286" "$XHCICMD.308" "$XHCICMDH.308"
for f in "$USBREQ" "$XHCIEV" "$XHCIEPH" "$XHCIEP" "$XHCICMD" "$XHCICMDH"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# USB シリアルのドライバ (CUSBSerialHostDevice。CDC もこれを継ぐ) に、待たずに送る関数と、受信の転送を出したままにする
# 関数を足す。FUK (USB でつなぐ実物の FDC と FDD) とのやり取りに使う (#295。理由は tools/circle_fuk_patch.sh に書いた)
USHCPP=lib/usb/usbserialhost.cpp
USHH=include/circle/usb/usbserialhost.h
# xHCI のドライバ (Pi 4 / Pi 5) には、USB の装置を破棄する最初に pix68k へ知らせる呼び出しを足す。xhciusbdevice.cpp は
# 上の #308 の書き換えの結果 ($XHCIDEV.308) に重ねる。中身が変わったときだけ置き換える (毎回置き換えると、更新時刻が
# 変わって xhciusbdevice.o と libusb.a を毎回作り直す)
sh "$ROOT/tools/circle_fuk_patch.sh" "$ROOT/external/circle/$USHCPP" "$USHCPP.tmp" "$ROOT/external/circle/$USHH" "$USHH.tmp" \
  "$XHCIDEV.308" "$XHCIDEV.tmp"
rm "$XHCIDEV.308"
for f in "$USHCPP" "$USHH" "$XHCIDEV"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# USB MIDI のドライバ (CUSBMIDIHostDevice) に、待たずに送る関数を、CUSBDevice に、つないだときに読んだ製品名を覚える所を足す。
# MIDI を USB MIDI の機器に送る midi_out=usb に使う
# (#649。理由は tools/circle_usbmidi_patch.sh に書いた)
UMIDICPP=lib/usb/usbmidihost.cpp
UMIDIH=include/circle/usb/usbmidihost.h
USBDEVH=include/circle/usb/usbdevice.h
sh "$ROOT/tools/circle_usbmidi_patch.sh" "$ROOT/external/circle/$UMIDICPP" "$UMIDICPP.tmp" "$ROOT/external/circle/$UMIDIH" "$UMIDIH.tmp" \
  "$USBDEV.308" "$USBDEV.tmp" "$ROOT/external/circle/$USBDEVH" "$USBDEVH.tmp"
rm "$USBDEV.308"
for f in "$UMIDICPP" "$UMIDIH" "$USBDEV" "$USBDEVH"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# Pi 4 / Pi 400 の Ethernet: 送信クロックを MAC で遅らせる (#356。Pi 400 で送信の 2〜6 割が失われた。理由は
# tools/circle_genet_patch.sh に書いた)
GENET=lib/bcm54213.cpp
sh "$ROOT/tools/circle_genet_patch.sh" "$ROOT/external/circle/$GENET" "$GENET.tmp"
if cmp -s "$GENET.tmp" "$GENET"; then rm "$GENET.tmp"; else mv "$GENET.tmp" "$GENET"; fi
# USB キーボード: ZUIKI X68000 Z のキーボードには、つないだときの SetLEDs() を送らない (#565。理由は tools/circle_kbd_patch.sh に書いた)
USBKBD=lib/usb/usbkeyboard.cpp
sh "$ROOT/tools/circle_kbd_patch.sh" "$ROOT/external/circle/$USBKBD" "$USBKBD.tmp"
if cmp -s "$USBKBD.tmp" "$USBKBD"; then rm "$USBKBD.tmp"; else mv "$USBKBD.tmp" "$USBKBD"; fi
# USB ゲームパッド: 受け取ったレポートをそのまま読めるようにする (DualSense と DualShock 4 のタッチパッド。#736。理由は
# tools/circle_gamepad_patch.sh に書いた)
USBPAD=lib/usb/usbgamepad.cpp
USBPADH=include/circle/usb/usbgamepad.h
USBPS4=lib/usb/usbgamepadps4.cpp
sh "$ROOT/tools/circle_gamepad_patch.sh" "$ROOT/external/circle/$USBPAD" "$USBPAD.tmp" "$ROOT/external/circle/$USBPADH" "$USBPADH.tmp" \
  "$ROOT/external/circle/$USBPS4" "$USBPS4.tmp"
for f in "$USBPAD" "$USBPADH" "$USBPS4"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# フレームバッファ: pix68k が用意したものを使えるようにする (hdmi_mode=。理由は tools/circle_fb_patch.sh に書いた)
FBCPP=lib/bcmframebuffer.cpp
sh "$ROOT/tools/circle_fb_patch.sh" "$ROOT/external/circle/$FBCPP" "$FBCPP.tmp"
if cmp -s "$FBCPP.tmp" "$FBCPP"; then rm "$FBCPP.tmp"; else mv "$FBCPP.tmp" "$FBCPP"; fi
# USB HID: キーボードの音量のキーのレポートを受け取る呼び出し口 (#805。理由は tools/circle_hid_patch.sh に書いた)。
# usbdevicefactory.cpp は、上の circle_iso_patch.sh の結果 ($USBFAC.650) に重ねる
HIDH=include/circle/usb/usbhiddevice.h
HIDCPP=lib/usb/usbhiddevice.cpp
sh "$ROOT/tools/circle_hid_patch.sh" "$ROOT/external/circle/$HIDH" "$HIDH.tmp" "$ROOT/external/circle/$HIDCPP" "$HIDCPP.tmp" \
  "$USBFAC.650" "$USBFAC.tmp"
rm "$USBFAC.650"
for f in "$HIDH" "$HIDCPP" "$USBFAC"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# タイマ: AArch64 の CTimer::GetClockTicks() / GetClockTicks64() の us への換算が、Pi 4 / Pi 400 / Pi 5 では起動から約 95 時間で
# あふれる (#571。理由は tools/circle_timer_patch.sh に書いた)。換算の関数 (src/platform/counter_ticks.h) を写し、それを使うように書き換える
TICKH=include/circle/pix68k_counter_ticks.h
cmp -s "$ROOT/src/platform/counter_ticks.h" "$TICKH" || cp "$ROOT/src/platform/counter_ticks.h" "$TICKH"
TIMERCPP=lib/timer.cpp
sh "$ROOT/tools/circle_timer_patch.sh" "$ROOT/external/circle/$TIMERCPP" "$TIMERCPP.tmp" ${TICK_WRAP:+"$TICK_WRAP"}
if cmp -s "$TIMERCPP.tmp" "$TIMERCPP"; then rm "$TIMERCPP.tmp"; else mv "$TIMERCPP.tmp" "$TIMERCPP"; fi
# Pi 3 まで: USB のキーボードやゲームパッドのレポートが抜けないようにする (#830。理由は tools/circle_dwhci_patch.sh に書いた)。
# dwhcidevice.cpp は、上の QEMU 用の書き換えの結果 ($DWHCI.qemu) に重ねる。ほかの機種では、元のまま写す (Pi 5 版は下で書き換える)
DWHCIPER=lib/usb/dwhciframeschedper.cpp
if [ "$N" -le 3 ]; then
  sh "$ROOT/tools/circle_dwhci_patch.sh" "$ROOT/external/circle/$DWHCIPER" "$DWHCIPER.tmp" "$DWHCI.qemu" "$DWHCI.tmp"
else
  cp "$ROOT/external/circle/$DWHCIPER" "$DWHCIPER.tmp"
  cp "$DWHCI.qemu" "$DWHCI.tmp"
fi
rm "$DWHCI.qemu"
for f in "$DWHCIPER" "$DWHCI"; do
  if cmp -s "$f.tmp" "$f"; then rm "$f.tmp"; else mv "$f.tmp" "$f"; fi
done
# Pi 5 版だけ: CM5 の USB 2.0 の口 (#797。理由は tools/circle_dwc2_patch.sh に書いた)。上の書き換えの結果に重ねるので、最後に行う
if [ "$N" = 5 ]; then sh "$ROOT/tools/circle_dwc2_patch.sh" . "$OUT/dwc2"; fi
# USB のタッチパッドのレポートの並びを読む所 (#797。Pi 5 版の usbmouse.cpp だけが使う)
PTPH=include/circle/usb/pix68k_ptp.h
cmp -s "$ROOT/src/platform/ptp.h" "$PTPH" || cp "$ROOT/src/platform/ptp.h" "$PTPH"
# CM5 の USB 2.0 の口の、割り込みの重さの見張り (#797。Pi 5 版の dwhcidevice.cpp だけが使う)
LOADH=include/circle/usb/pix68k_usb_load.h
cmp -s "$ROOT/src/platform/usb_load.h" "$LOADH" || cp "$ROOT/src/platform/usb_load.h" "$LOADH"

# カーネルの大きさの上限 (Circle の KERNEL_MAX_SIZE。MB の単位。既定は 2MB)。.bss を含めた終わり (_end) が
# 読み込む番地 (64 ビットは 0x80000、32 ビットの Pi 2 は 0x8000) + この値を超えると、Circle の sysinit() が何も表示せずに止まる。Pi 3 / Pi 4 / Pi 5 は 68030 / 68060 の命令表
# (512KB ずつ) や yac68k の 68030 / 68060 などで 8MB も超えるので 12MB にする。Circle の configure --kernel-max-size で渡す (Config.mk の DEFINE に
# -DKERNEL_MAX_SIZE が入り、Circle のライブラリとアプリの C++ とアセンブラのすべてに渡る。KASAN を使うときの shadow の
# 位置 (KASAN_SHADOW_MAPPING_OFFSET) も configure がこの値から決める)。
# 2 にすると、configure は Circle の既定と同じなので -DKERNEL_MAX_SIZE を書かない。下の Config.mk の確かめでは、
# そのときは 1 つもないことを確かめる。ただし今のカーネルは 2MB を超えるので、最後の _end の検査で必ず失敗する
KERNEL_MAX_SIZE_MB=12
KERNEL_MAX_SIZE=$((KERNEL_MAX_SIZE_MB * 0x100000))
# コア 1 つ分のスタック (Circle の KERNEL_STACK_SIZE。既定は 128KB)。使った量は、動いている間に CKernel::WatchStack() がログに出す (コア 0 と 1)
# - コア 0 では、main() の枠 (CKernel。約 100KB) のほかに、Circle の sysinit() が約 10KB、main() の中から呼ぶ処理が 14KB まで使う
#   (Pi 5 で測った。設定の保存がいちばん深い)。128KB では残りが 1.4KB だったので、256KB にする
# - コア 1 (X68000) では、yac68k の 68030 と 68060 が、読み終えた命令を置くメモリを使うときにスタックを最大で約 64KB 多く使う (yac68k の README。
#   pix68k 全体で測った最大は、1.4.0 で 61KB、1.5.0 で 18KB)。4 つのコアのスタックは続けて並ぶので、あふれると、すぐ下の CKernel が何も表示されずに壊れる
KERNEL_STACK_KB=256
# Pi Zero / Pi 1 (BCM2835) はコアが 1 つなので --multicore を付けない
if [ "$N" = 1 ]; then MULTICORE=; else MULTICORE=--multicore; fi
OPTS="-r $N -p $PREFIX $MULTICORE --keymap US --kernel-max-size $KERNEL_MAX_SIZE_MB -f $QEMU"
SHIM=$ROOT/baremetal/shim
ADDONS="addon/SDCard addon/fatfs"
[ "$N" = 5 ] && ADDONS="$ADDONS addon/nvme"
[ -n "$WIFI" ] && ADDONS="$ADDONS addon/wlan"
# Linux 向けの GCC (CI の baremetal の job。PREFIX64=aarch64-linux-gnu-) かどうか。下で Config.mk に書くオプションが変わる
command -v "${PREFIX}gcc" >/dev/null 2>&1 ||
  { echo "コンパイラ ${PREFIX}gcc がない (PREFIX64 で接頭辞を変えられる。例: PREFIX64=aarch64-linux-gnu-。Pi 2 は PREFIX32)" >&2; exit 1; }
case $("${PREFIX}gcc" -dumpmachine) in
  *-linux-*) LINUX_GCC=1 ;;
  *) LINUX_GCC= ;;
esac
# Pi 2 (32 ビット) は arm-none-eabi-gcc でだけ確かめてある。Linux 向けの GCC 用に下で足すオプションには AArch64 専用の
# もの (-mno-outline-atomics) がある
if [ "$N" -le 2 ] && [ -n "$LINUX_GCC" ]; then
  echo "Pi Zero / Pi 2 版は Linux 向けの GCC (${PREFIX}gcc) ではビルドできない。arm-none-eabi-gcc を使うこと" >&2
  exit 1
fi
# 設定 (shim の場所を含む) が変わったときだけ作り直す
# Pi Zero / Pi 1 (RASPPI=1): 割り込みの入口で VFP のレジスタを退避させる。Circle は RASPPI >= 2 で GCC 12 以降のときだけ
# 自動で有効にする (include/circle/sysconfig.h)。GCC は整数の 64 ビットの読み書きにも VFP のレジスタを使うことがあり、
# 退避しないと、割り込みの処理が X68000 の計算の途中の値を壊す
if [ "$N" = 1 ]; then SAVE_VFP=1; else SAVE_VFP=; fi
if [ "$N" = 5 ]; then DWC2=1; else DWC2=; fi
CONFIG="$OPTS shim=$SHIM depth=32 fastseek=1 nocalibrate=1 stack=$KERNEL_STACK_KB msdelayhook=1 qemudwc2nak=1 qemuudpclosed=1 ufd1024=1 dmaresync=3 hotplug308=2 fuk295=1 iso650=4 hid805=1 umidi649=2${DWC2:+ dwc2=1}${UFD_WRITE:+ ufdwrite=1}${WIFI:+ wifi=1}${SAVE_VFP:+ savevfp=1}${LINUX_GCC:+ nooutlineatomics=1 nounwind=1 nopie=1}"
if [ ! -f .pix68k-config ] || [ "$(cat .pix68k-config)" != "$CONFIG" ]; then
  # 設定をやり直している間は .pix68k-config を置かない。途中で失敗したとき、次のビルドが前の設定のまま
  # configure を飛ばさないようにする (書くのは、この if の最後まで成功したとき)
  rm -f .pix68k-config
  ./configure $OPTS >/dev/null
  # configure が KERNEL_MAX_SIZE を 1 つだけ書いたことを確かめる (configure の書き方が変わったときに気づくため)。
  # 2MB のときは configure が書かないので、1 つもないことを確かめる
  if [ "$KERNEL_MAX_SIZE_MB" -eq 2 ]; then
    KMAX_DEF=
  else
    KMAX_DEF=-DKERNEL_MAX_SIZE=$(printf '0x%X' $KERNEL_MAX_SIZE)
  fi
  KMAX_FOUND=$(awk '{ for (i = 1; i <= NF; i++) if (index($i, "-DKERNEL_MAX_SIZE=") == 1) print $i }' Config.mk)
  [ "$KMAX_FOUND" = "$KMAX_DEF" ] ||
    { echo "Config.mk の -DKERNEL_MAX_SIZE が '$KMAX_DEF' のはずが '$KMAX_FOUND' だった" >&2; exit 1; }
  # Homebrew の aarch64-elf-gcc は C ライブラリのヘッダを持たないので、<string.h> などを Circle の関数で置き換える
  echo "EXTRAINCLUDE += -I $SHIM" >> Config.mk
  # 画面は 32 ビット (X68000 の画面を XRGB8888 のまま写す)。DEPTH は Circle のライブラリとアプリで揃える
  echo "DEFINE += -DDEPTH=32" >> Config.mk
  echo "DEFINE += -DKERNEL_STACK_SIZE=$(printf '0x%X' $((KERNEL_STACK_KB * 1024)))" >> Config.mk
  # 遅延ループの較正 (CTimer::TuneMsDelay()) をしない。起動のたびに約 1 秒分のループを回す (Pi 3 の 600MHz で
  # 0.5 秒ほど、QEMU で 0.2 秒) が、結果を使うのは nsDelay() だけで、Circle も pix68k も使っていない
  # (Circle の include/circle/sysconfig.h の CALIBRATE_DELAY の注釈を参照)
  echo "DEFINE += -DNO_CALIBRATE_DELAY" >> Config.mk
  if [ -n "$SAVE_VFP" ]; then echo "DEFINE += -DSAVE_VFP_REGS_ON_IRQ -DSAVE_VFP_REGS_ON_FIQ" >> Config.mk; fi
  # Linux 向けの GCC (aarch64-linux-gnu-) では、アトミックな操作 (__atomic_*) を、libgcc の関数の呼び出しにせず、
  # その場の命令にする。LSE のない CPU (Pi 3 の Cortex-A53、Pi 4 の Cortex-A72) では libgcc の関数 (__aarch64_cas4 など)
  # を呼ぶのが GCC の既定で、Linux 向けの libgcc のその関数は、LSE の有無を __getauxval() で調べるので、ベアメタルでは
  # リンクできない。aarch64-elf- の libgcc は __getauxval() を使わずリンクできるので、そちらのビルドは変えない。
  # アプリの部分には baremetal/Makefile が同じオプションを付ける (速さのため。どのコンパイラでも)。ここで足すのは、
  # Circle のライブラリにも渡すため (ライブラリに libgcc の関数の呼び出しが残ると、やはりリンクできない)
  if [ -n "$LINUX_GCC" ]; then echo "CFLAGS += -mno-outline-atomics" >> Config.mk; fi
  # Linux 向けの GCC は、例外を使わないコードにも、スタックを巻き戻すための表 (.eh_frame) を作る
  # (-fasynchronous-unwind-tables が既定)。ベアメタルでは誰も読まないのに、カーネルに入って約 300KB を占めていた (Pi 5)。
  # Ubuntu の GCC は、位置に依存しないコード (-fPIE) も既定で、大域変数の番地を表 (.got) から読む命令が出る。
  # どちらも aarch64-elf- の GCC にはないので、そちらに合わせて止める (#204)
  if [ -n "$LINUX_GCC" ]; then
    echo "CFLAGS += -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-pie" >> Config.mk
  fi
  # Circle の USE_NAK_USB_FIX は入れない (QEMU 用のビルドでも。上の dwhcidevice.cpp の書き換えを参照)
  ./makeall clean >/dev/null 2>&1 || true
  for d in $ADDONS; do make -C "$d" clean >/dev/null 2>&1 || true; done
  # 古い依存ファイル (.d) が残っていると、消えたヘッダを探して make が止まることがあるので消す
  find . -name '*.d' -delete
  echo "$CONFIG" > .pix68k-config
fi
./makeall --nosample -j8 >/dev/null
for d in $ADDONS; do make -C "$d" -j8 >/dev/null; done
if [ -n "$WIFI" ]; then make -C addon/wlan/hostap/wpa_supplicant -f Makefile.circle -j8 >/dev/null; fi

# アプリは毎回写し直す (--delete で app/ の生成物も消えるので、毎回すべてビルドし直す。3 ファイルなので数秒)
rsync -a --delete "$ROOT/baremetal/" "$OUT/app/"
# 起動時のログと GET /version に出す版とコミット (baremetal/kernel.cpp が読む)。版は PIX68K_VERSION (tools/make_release.sh が
# 渡す)、なければ git describe。git が使えなければ unknown。文字列に書けない文字は _ にする
VER=${PIX68K_VERSION:-$(git -C "$ROOT" describe --tags --match 'v[0-9]*' --always --dirty 2>/dev/null || echo unknown)}
COMMIT=$(git -C "$ROOT" rev-parse --verify HEAD 2>/dev/null || echo unknown)
VER=$VER${TICK_WRAP:+-tickwrap$TICK_WRAP}
VER=$(printf %s "$VER" | tr -c 'A-Za-z0-9._+-' _)
# コミットの時刻 (1970 年からの秒)。Pi だけで更新する機能 (#438) が、これより前の時刻を信じないために使う。分からなければ 0
COMMIT_TIME=$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)
case $COMMIT_TIME in ''|*[!0-9]*) COMMIT_TIME=0 ;; esac
printf '#define PIX68K_VERSION "%s"\n#define PIX68K_COMMIT "%s"\n#define PIX68K_COMMIT_TIME %sU\n' "$VER" "$COMMIT" "$COMMIT_TIME" > "$OUT/app/build_info.h"
# 68030 / 68060 のコアは Pi 3 / Pi 4 / Pi 5 のすべてに入れる。PIX68K_CPU020=0 を付けて実行すると入れない (68000 だけ)
# Pi 2 版にはどちらも入れず、数値演算プロセッサボードも入れない (このファイルの先頭の説明を参照)
if [ "$N" -le 2 ]; then
  [ "${PIX68K_CPU020:-0}" = 0 ] || { echo "Pi Zero / Pi 2 版には 68030 / 68060 のコアを入れられない (PIX68K_CPU020=${PIX68K_CPU020})" >&2; exit 2; }
  CPU020=
  FPU_BOARD=0
else
  case "${PIX68K_CPU020:-1}" in
    1) CPU020=1 ;;
    0) CPU020= ;;
    *) echo "PIX68K_CPU020 は 0 か 1: ${PIX68K_CPU020}" >&2; exit 2 ;;
  esac
  FPU_BOARD=1
fi
# アプリの make がイメージを作ったあとで失敗したときも (set -e で抜ける)、検査していないイメージを残さない
trap 'rm -f "$OUT"/app/kernel*.img' EXIT
make -C "$OUT/app" -j8 CIRCLEHOME="$OUT/circle" PIX68K_SRC="$ROOT/src" PIX68K_QEMU=${QEMU:+1} PIX68K_CPU020=$CPU020 \
  PIX68K_FPU_BOARD=$FPU_BOARD PIX68K_WIFI=$WIFI PIX68K_OTA=$OTA
ls -l "$OUT"/app/kernel*.img
# _end が上限を超えていたら失敗にする (超えたカーネルは実機で何も表示せずに止まり、原因が分かりにくい)。
# 確かめられなかったとき (ELF がない、nm が失敗した、_end がない) も失敗にする。どちらでも、誤って SD カードに
# 写さないように、できたばかりのイメージを消す
fail() {
  echo "$1" >&2
  rm -f "$OUT"/app/kernel*.img
  exit 1
}
# Circle の Rules.mk がビルド先ごとに決める名前 (app/ は毎回写し直すので、ほかの名前の ELF は残らない)
# LOADADDR は Circle がカーネルを置く番地 (Rules.mk の LOADADDR、memorymap.h の MEM_KERNEL_START)
case $N in
  1) KERNEL=kernel; LOADADDR=0x8000 ;;
  2) KERNEL=kernel7; LOADADDR=0x8000 ;;
  3) KERNEL=kernel8; LOADADDR=0x80000 ;;
  4) KERNEL=kernel8-rpi4; LOADADDR=0x80000 ;;
  5) KERNEL=kernel_2712; LOADADDR=0x80000 ;;
esac
ELF=$OUT/app/$KERNEL.elf
[ -f "$ELF" ] || fail "$ELF がない"
set -- "$OUT"/app/kernel*.elf
[ $# -eq 1 ] || fail "$OUT/app に ELF が $# 個ある (1 つのはず): $*"
SYMS=$(${PREFIX}nm "$ELF") || fail "${PREFIX}nm $ELF が失敗した"
END=$(printf '%s\n' "$SYMS" | awk '$3 == "_end" { print $1 }')
case $END in
  ''|*[!0-9a-fA-F]*) fail "_end が $ELF にない (nm の答え: '$END')" ;;
esac
LIMIT=$((LOADADDR + KERNEL_MAX_SIZE))
if [ $((0x$END)) -gt $LIMIT ]; then
  fail "$(printf '%s の _end (0x%x) が Circle の上限 (0x%x = 0x%x + KERNEL_MAX_SIZE) を超えている。KERNEL_MAX_SIZE_MB を大きくすること' \
    "$ELF" $((0x$END)) $LIMIT $((LOADADDR)))"
fi
printf '_end 0x%x (上限 0x%x、残り %d KB)\n' $((0x$END)) $LIMIT $(((LIMIT - 0x$END) / 1024))
# main() がスタックに取る大きさを確かめる。CKernel は main() のローカル変数 (baremetal/main.cpp) で、Circle のスタックは
# KERNEL_STACK_KB (上で決めた 256KB)。CKernel のメンバに大きい配列を足してこれを超えると、スタックがカーネルの領域にはみ出す
# (Pi 4 / Pi 5 では、スタックに置いた USB のバッファが xhciendpoint.cpp の assert に掛かって、起動の途中で止まる。#525)。
# 大きさは、コンパイラが書く main.su (baremetal/Makefile が main.o に -fstack-usage を付ける) から読む。逆アセンブルの
# 「sub sp, sp, ...」を数える方法は、コンパイラの版によって命令の形が違い (即値を分ける、レジスタに入れてから引く)、
# 数え損なう。104KB を超えていたら失敗にする (残りは、main() から呼ばれる関数の分)
SU=$OUT/app/main.su
[ -f "$SU" ] || fail "$SU がない (baremetal/Makefile の main.o の -fstack-usage)"
MAIN_FRAME=$(awk -F'\t' '$1 ~ /[: ]main(\(|$)/ { print $2; exit }' "$SU")
case $MAIN_FRAME in ''|*[!0-9]*) fail "$SU から main() のスタックの大きさを読めない ('$MAIN_FRAME')" ;; esac
[ "$MAIN_FRAME" -gt 4096 ] || fail "$SU の main() のスタックの大きさ ($MAIN_FRAME) が小さすぎる。CKernel が main() のローカル変数でなくなったなら、この検査を直すこと"
# 上限は、残り (sysinit() と、main() から呼ぶ処理の分) が 96KB になるように決めた
MAIN_FRAME_LIMIT=$((160 * 1024))
if [ "$MAIN_FRAME" -gt $MAIN_FRAME_LIMIT ]; then
  fail "main() がスタックに $((MAIN_FRAME / 1024)) KB を取っている (上限 $((MAIN_FRAME_LIMIT / 1024)) KB。Circle のスタックは $KERNEL_STACK_KB KB)。CKernel のメンバの大きい配列をヒープに移すこと"
fi
printf 'main() のスタック %d KB (上限 %d KB)\n' $((MAIN_FRAME / 1024)) $((MAIN_FRAME_LIMIT / 1024))
# 割り込みの入口 (exceptionstub64.S) が、コア 0 の割り込みの時間を数える __wrap_InterruptHandler() (kernel.cpp) を
# 呼んでいるか (Makefile の --wrap=InterruptHandler が外れると、画面の右下のバーの C0 が割り込みの時間を数えなくなる)
grep -q 'bl.*<__wrap_InterruptHandler>' "$OUT/app/$KERNEL.lst" ||
  fail "$OUT/app/$KERNEL.lst で、割り込みの入口が __wrap_InterruptHandler() を呼んでいない (Makefile の --wrap=InterruptHandler)"
# CPU のコアと画面の合成の関数に memcpy() の呼び出しが残っていたら失敗にする (baremetal/builtin_mem.h が読まれなく
# なったときなどに気づくため)。memcpy() / memset() (baremetal/mem_fast.cpp) が、ほかの関数、NEON、スタックを使って
# いないことと、Circle のものがリンクされていないことも調べる (tools/baremetal_hot_mem.sh の説明を参照)
# Pi 2 版では当面この検査をしない。tools/baremetal_hot_mem.sh は AArch64 の逆アセンブル (レジスタの名前、命令) を読むので、
# 32 ビットの ARM の逆アセンブルには使えない。Circle の memcpy() / memset() がリンクされていないことだけ、map で確かめる
if [ "$N" -le 2 ]; then
  if grep -q 'util_fast\.o' "$OUT/app/$KERNEL.map"; then
    fail "Circle の memcpy() / memset() (lib/util_fast.S) がリンクされている ($OUT/app/$KERNEL.map)"
  fi
  echo "32 ビット版: memcpy() / memset() の逆アセンブルの検査 (tools/baremetal_hot_mem.sh) はしていない"
  # Cortex-A7 で未定義命令の例外になる ldrd / strd がないこと (Ubuntu の arm-none-eabi-gcc 14.2.1 が出す。
  # tools/baremetal_arm32_check.sh の説明を参照)
  ARM32=$(sh "$ROOT/tools/baremetal_arm32_check.sh" "$OUT/app/$KERNEL.lst") ||
    fail "32 ビットのカーネルの検査 (tools/baremetal_arm32_check.sh) で見つかった:
$ARM32"
else
  HOT=$(sh "$ROOT/tools/baremetal_hot_mem.sh" "$OUT/app/$KERNEL.lst" "$OUT/app/$KERNEL.map") ||
    fail "memcpy() / memset() の検査 (tools/baremetal_hot_mem.sh) で見つかった:
$HOT"
fi
trap - EXIT
