#!/bin/sh
# Raspberry Pi 5 版だけ: CM5 の USB 2.0 の口 (BCM2712 の DWC2) を、RP1 の xHCI と同時に使えるようにする (#797)。
#   使い方: tools/circle_dwc2_patch.sh <Circle の写し> <前の結果を置くフォルダ>
# ベアメタル版のビルド (tools/build_baremetal.sh) が、ほかの書き換えをすべて済ませた写しに対して呼ぶ。書き換えの中身は
# tools/circle_dwc2.patch。1 か所でも当たらなければ失敗する (Circle やほかの書き換えを変えたときに気づく)。
#
# Circle は、Pi 3 までは DWHCI (CDWHCIDevice)、Pi 4 からは xHCI と、USB のホストコントローラをコンパイルのときに決める。
# CM5 では、RP1 の xHCI 2 つのほかに、BCM2712 の中に Pi 3 までと同じ系統の DWC2 があり、基板の USB 2.0 の口につながっている
# (Argon ONE UP では、内蔵のキーボード、タッチパッド、音の機器、カメラがこの先のハブにある)。書き換えの内容:
# - CDWHCIDevice などを Pi 5 版にも入れ、CUSBSubSystem が CM5 / CM5 Lite のときだけ作る。cmdline.txt の pix68k_dwc2=off で
#   使わず、pix68k_dwc2=秒 (1〜600) で起動からその秒だけ待って始める。off でない値 (pix68k_dwc2=log など) を書くと、試験用の出力を出す
# - 装置、エンドポイント、ハブ、文字列の読み取りの、xHCI と DWHCI で違う所を、CUSBHostController::IsDWHCI() で装置ごとに選ぶ
# - レジスタの番地は 64 ビット。DWC2 の DMA の番地は ARM の番地のまま (/axi の dma-ranges。ほかの機器の BUS_ADDRESS() は変えない)。ID ピンに頼らず host mode にする
# - 終わらない転送を待ち続けない。control は 5 秒、ほかは 30 秒で、その転送だけを取り消す (CancelRequest())。同じ装置で 2 回続いたら、
#   その装置にはもう頼まない (control は 60 秒ごとに 1 回だけ試し直す)。キーボードの読み直しは 0.5 秒で取り消しを始める (nControlDeadline)。取り消せないときだけ、この口をあきらめて、起動を続ける
# - DMA には、転送ごとに取ったバッファだけを使う (CDWHCITransferStageData)。頼んだ側のバッファ (スタックのこともある) は渡さない。この口を
#   あきらめるときにリセットもできなければ、DMA が止まったと確かめられないので、そのバッファは返さずに残す。
#   メモリが尽きたら、Circle のほかの確保と同じく全体を止める (ログもヒープから取り、要求 (CUSBRequest) の専用の枠も
#   尽きれば Circle が止めるので、このバッファだけ失敗を返しても続けられない)。長さのレジスタに入らない転送 (0x7FFFF バイトを超える) も、確保の前に止める。
#   バッファは使い回すので、ふつうの使い方では増え続けない (上限は dwhcixferstagedata.h に書いた)
# - USB マウスのレポートの外を読まない (ふつうのマウスの動作は変わらない)。Precision Touchpad の扱いは DWC2 の先だけ
# - ハブの先の装置が使えなかったら、そのポートを止める。Circle は消した装置の番号をすぐ次の装置に使うが、装置のほうは前の番号のまま
#   答え続けるので、2 台が同じ番号で答え、次の装置の記述子が読めない (Argon ONE UP では、使えないカメラのせいで内蔵のキーボードが
#   使えなかった)。使えなかった装置は 1 回だけやり直し、つなぎ直すまでは探さない。
#   ポートを止めると切断と接続を報告するハブがある (Argon ONE UP) ので、止めてから 2 秒間の切断は抜いたとみなさない。
#   同じポートで 5 回使えなければ、あとは探さない
# - 失敗した転送を 24 件、要求を 40 件までログに出す。ハブの要求の失敗では止まらない
# - SOF の割り込み (High Speed で 1 秒に 8000 回、コア 0) を、16 マイクロフレーム以内に送るものがあるときだけ開ける。閉じている間は
#   100Hz のタイマで見る。割り込みの端点は、読めたあとも失敗のあとも、装置の決めた間隔をあけてから次を送る。Low Speed の装置への
#   送り始めは 1 マイクロフレームに 1 つ。割り込みの中ではログを書かない (UART で 1 行 5〜10ms かかる)
# - 割り込みの回数とかかった時間を数え、重ければ間隔を広げ、それでも重ければこの口だけを止める (CDWHCIDevice::CheckLoad())。
#   軽くなったら間隔を戻す (src/platform/usb_load.h。Circle の写しの include/circle/usb/pix68k_usb_load.h)。
#   試験用の出力を出すときは、様子を 5、20、60 秒後と、その後 1 分ごとにログに出す。3 回目までは /pix68k/dwc2.txt にも書く (kernel.cpp)
# - 装置を消すとき、その装置の転送だけを止め、チャネルに残っていれば終わるまで待つ (ほかの装置の転送を止めると、ハブが受け取っていた
#   キーボードのレポートが消える)
# - 抜けたレポート (DATA0 / DATA1 の食い違い) と、抜けたかもしれないレポート (complete split で結果を得られなかった) を装置ごとに数える。
#   キーボードなら kernel.cpp の RereadKeyboards() が読み直す (src/platform/key_reread.h)
# - キーボードなどが続けて失敗しても、聞くのをやめない (Circle は 50 回で黙ってやめ、押したキーがそのまま残る)。10 回ごとに間隔を
#   倍にして (最大約 1 秒)、20 回で 1 度だけログに出し、キーボードなら今の状態を読む (読めなければ全部のキーを離す)。答えたら元の間隔に戻す
# - ハブの変化の印 (suspend、過電流、ハブの電源) を消す。装置から来る値 (記述子の長さ、ハブの状態、レポートの並び) では assert で止まらない
# - USB の音 (CUsbAudio) と USB-FDD のドライバは xHCI が前提なので、この口の先では使わず、ログに出す
#
# 毎回同じ結果になるときは、前の結果を更新時刻ごと戻す (libusb.a などを毎回作り直さないように)
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <circle copy> <directory for the last result>" >&2; exit 2; }
CIRCLE=$1
LAST=$2
PATCH=$(cd "$(dirname "$0")" && pwd)/circle_dwc2.patch
command -v patch >/dev/null 2>&1 || { echo "patch コマンドがない" >&2; exit 1; }
FILES=$(sed -n 's|^+++ b/||p' "$PATCH")
[ -n "$FILES" ] || { echo "$PATCH: no files" >&2; exit 1; }
WORK=$LAST.work
rm -rf "$WORK"
for f in $FILES; do
  mkdir -p "$WORK/$(dirname "$f")" "$LAST/$(dirname "$f")"
  cp "$CIRCLE/$f" "$WORK/$f"
done
patch -s -p1 -F0 -d "$WORK" < "$PATCH" || { echo "$PATCH does not apply" >&2; exit 1; }
for f in $FILES; do
  cmp -s "$WORK/$f" "$LAST/$f" || cp "$WORK/$f" "$LAST/$f"
  cp -p "$LAST/$f" "$CIRCLE/$f"
done
rm -rf "$WORK"
