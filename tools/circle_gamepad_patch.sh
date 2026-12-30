#!/bin/sh
# Circle の USB ゲームパッドのドライバを pix68k 用に書き換える (#736)。
#   使い方: tools/circle_gamepad_patch.sh <usbgamepad.cpp> <書き出す先> <usbgamepad.h> <書き出す先> <usbgamepadps4.cpp> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# DualSense と DualShock 4 のタッチパッドは、サイバースティックのスロットルに使う。触れた位置は USB の入力レポートにあるが、
# Circle の TGamePadState には入らない。状態の知らせ (TGamePadStatusHandler) の中で、受け取ったレポートをそのまま読めるように、
# CUSBGamePadDevice に GetRawReport() と GetRawReportSize() を足す。知らせの外では 0 を返す (レポートのバッファは使い回されるため)。
#
# Circle を上げるときの確認: DualSense (054c:0ce6、054c:0df2) は CUSBGamePadStandardDevice、DualShock 4 は
# CUSBGamePadPS4Device で動くことを前提にしている。Circle が DualSense 専用のドライバを持つと、この書き換えは当たったまま、
# タッチパッドだけが動かなくなる。tests/tools/circle_gamepad_patch_test.sh が usbdevicefactory.cpp を見て、ソニーの機種の
# 振り分けが変わったら失敗する。そのときは、新しいドライバの ReportHandler() も書き換え、ボタンの並び (src/platform/input_map.h の
# findPadLayout()) も見直す
set -eu
[ $# -eq 6 ] || { echo "usage: $0 <usbgamepad.cpp> <out> <usbgamepad.h> <out> <usbgamepadps4.cpp> <out>" >&2; exit 2; }
patch_handler() { # <元> <先> <関数の頭>: ReportHandler() の知らせの呼び出しを、レポートを覚える行で挟む
  HEAD=$3 awk '
    index($0, ENVIRON["HEAD"]) == 1 { on = 1 }
    on && /^\t+\(\*m_pStatusHandler\) \(m_nDeviceNumber-1, &m_State\);$/ {
      t = $0; sub(/\(.*/, "", t)
      print t "m_pRawReport = pReport;\t// pix68k (#736)"
      print t "m_nRawReportSize = nReportSize;"
      print
      print t "m_pRawReport = 0;"
      print t "m_nRawReportSize = 0;"
      n++; next
    }
    on && $0 == "}" { on = 0 }
    { print }
    END { if (n != 1) exit 1 }' "$1" > "$2" ||
    { echo "$1: the line to patch was not found (m_pStatusHandler in ReportHandler)" >&2; exit 1; }
}
patch_handler "$1" "$2" 'void CUSBGamePadDevice::ReportHandler ('
patch_handler "$5" "$6" 'void CUSBGamePadPS4Device::ReportHandler ('
awk '
  $0 == "\tvirtual void RegisterStatusHandler (TGamePadStatusHandler *pStatusHandler);" {
    print
    print ""
    print "\t/// pix68k (#736): the report as received, valid only inside the status handler (0 otherwise)"
    print "\tconst u8 *GetRawReport (void) const { return m_pRawReport; }"
    print "\tunsigned GetRawReportSize (void) const { return m_nRawReportSize; }"
    a++; next
  }
  $0 == "\tTGamePadStatusHandler *m_pStatusHandler;" {
    print
    print "\tconst u8 *m_pRawReport = 0;\t// pix68k (#736)"
    print "\tunsigned m_nRawReportSize = 0;"
    b++; next
  }
  { print }
  END { if (a != 1 || b != 1) exit 1 }' "$3" > "$4" ||
  { echo "$3: the lines to patch were not found (RegisterStatusHandler, m_pStatusHandler)" >&2; exit 1; }
