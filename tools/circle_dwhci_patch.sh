#!/bin/sh
# Pi Zero / Pi 1 から Pi 3 までの USB のホストコントローラ (DWHCI) で、キーボードやゲームパッドのレポートが抜けないようにする (#830)。
#   使い方: tools/circle_dwhci_patch.sh <元の dwhciframeschedper.cpp> <書き出す先> <元の dwhcidevice.cpp> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# ロースピードとフルスピードの装置は、ハブを通して、頼む (start split) のと答えを取りに行く (complete split) のを分けて読む。
# 頼んだマイクロフレーム (125us) を Y とすると、答えを取りに行けるのは Y+2、Y+3、Y+4 で (USB 2.0 の仕様の 11.18)、過ぎるとハブは
# 答えを捨てる。装置は渡せたと思っているので、送り直さない。キーを押した (離した) レポートなら、そのキーが抜ける (押したままになる)。
#
# 定期の転送は、チャネルに書いた偶奇 (HCCHAR の OddFrm) と合うマイクロフレームで送られる。元の Circle は、Y+2 の割り込みの中で、
# 今と同じ偶奇を書く。割り込みが数 us 遅れると Y+2 には間に合わず、偶奇の合う Y+4 に送られて、ハブはもう答えを捨てている
# (Pi 3B+ で測ると、フレームの頭から約 4us 遅れると起きることがあり、レポートの 0.2% から 0.4% が抜けた)。そこで:
#   - 1 回目は、Y+1 の割り込みで、次のマイクロフレームの偶奇を書いて予約する。割り込みは約 120us まで遅れても Y+2 に間に合う
#   - ハブがまだ答えを持っていなかったとき (NYET) は、次の SOF の割り込みを待たずにその場で予約し、Y+3、Y+4 と続けて取りに行く。
#     元は次の SOF の割り込みの中で今の偶奇を書くので、その割り込みが遅れれば、ここでも 1 つ飛ぶ (コードを読んでの判断。
#     測った記録で飛んでいたのは 1 回目だけで、Y+4 のあとは Y+5、Y+6 と続いていた)
# 間にハイスピードのハブがない装置は、分けて読まない (CUSBDevice の m_bSplitTransfer) ので、この書き換えは効かない。
# アイソクロナスとコントロール、バルクの転送は変えない。Pi 4 / Pi 5 はこのドライバを使わない (CM5 の USB 2.0 の口は
# tools/circle_dwc2_patch.sh)
set -eu
[ $# -eq 4 ] || { echo "usage: $0 <dwhciframeschedper.cpp> <out.cpp> <dwhcidevice.cpp> <out.cpp>" >&2; exit 2; }
fail() { echo "$1: the lines to patch were not found" >&2; exit 1; }
# 書き換えたあとのファイルに、もう一度当てない (dwhcidevice.cpp は、足したあとも目印の行が残る)
for f in "$1" "$3"; do
  if grep -qF 'pix68k (#830)' "$f"; then echo "$f: already patched" >&2; exit 1; fi
done

awk '
  index($0, "boolean CDWHCIFrameSchedulerPeriodic::CompleteSplit (void)") == 1 { cs = 1 }
  index($0, "boolean CDWHCIFrameSchedulerPeriodic::IsOddFrame (void) const") == 1 { odd = 1 }
  /^}/ { cs = odd = 0 }
  cs && $0 == "\t\tm_usFrameOffset = 2;" {
    print "\t\tm_usFrameOffset = 1;\t// pix68k (#830): sent in the microframe after this one, see IsOddFrame ()"
    n1++; next
  }
  odd && $0 == "\treturn !!(FrameNumber.Read () & 1);" {
    print "\tboolean bOdd = !!(FrameNumber.Read () & 1);"
    print ""
    print "\t// pix68k (#830): have a complete split sent in the next microframe, not in this one, which may be missed"
    print "\tif (   m_nState == StateCompleteSplit"
    print "\t    || m_nState == StateCompleteRetry)"
    print "\t{"
    print "\t\tbOdd = !bOdd;"
    print "\t}"
    print ""
    print "\treturn bOdd;"
    n2++; next
  }
  { print }
  END { if (n1 != 1 || n2 != 1) exit 1 }' "$1" > "$2" || fail "$1"

awk '
  # case StageStateCompleteSplit: の中の、最初の QueueTransaction() までを見る
  $0 == "\tcase StageStateCompleteSplit:" { s = 1 }
  s == 1 && $0 == "\t\tif (pStageData->GetFrameScheduler ()->CompleteSplit ())" { s = 2 }
  s == 2 && $0 == "\t\t\tm_pStageData[nChannel] = 0;" {
    print "\t\t\t// pix68k (#830): try again in the next microframe, do not wait for its SOF interrupt"
    print "\t\t\tif (   pStageData->IsPeriodic ()"
    print "\t\t\t    && !pStageData->IsIsochronous ())"
    print "\t\t\t{"
    print "\t\t\t\tStartTransaction (pStageData);"
    print ""
    print "\t\t\t\tbreak;"
    print "\t\t\t}"
    print ""
    s = 0; n++
  }
  { print }
  END { if (n != 1) exit 1 }' "$3" > "$4" || fail "$3"
