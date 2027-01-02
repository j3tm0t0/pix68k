#!/bin/sh
# Circle の USB キーボードのドライバ (lib/usb/usbkeyboard.cpp) を pix68k 用に書き換える (#565)。
#   使い方: tools/circle_kbd_patch.sh <元の usbkeyboard.cpp> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# Circle はキーボードをつないだとき (ConfigureKeyboard())、一部のキーボードのアダプタを動かすために SetLEDs() で標準の LED の
# 出力レポート (interface 0 への SET_REPORT Output) を送る。ZUIKI X68000 Z のキーボード (VID:PID 33DD:0011) は、これを
# 受けたあと、Z の LED (interface 1 への Feature report。src/platform/zuiki_kbd.h) が点かなくなることがあるという報告が
# ある (kani7/USBKBD2X68K。再現性は不明) ので、このキーボードには送らない。
#
# もう 1 つ: 音量のキーを受け取るためにレポートプロトコルにしたキーボード (#805。tools/circle_hid_patch.sh) で、LED のレポートに
# Report ID があれば、SetLEDs() はそれを付けて送る (HID 1.11 の 7.2.2)。ほかのキーボードには元のまま送る
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <usbkeyboard.cpp> <out.cpp>" >&2; exit 2; }
awk '
  index($0, "boolean CUSBKeyboardDevice::ConfigureKeyboard (unsigned nReportSize)") == 1 { on = 1 }
  on && $0 == "\tSetLEDs (m_ucLastLEDStatus);" {
    print "\t// pix68k (#565): not for the ZUIKI X68000 Z keyboard; its own LEDs may stop working after this"
    print "\tconst TUSBDeviceDescriptor *pDesc = GetDevice ()->GetDeviceDescriptor ();"
    print "\tif (   pDesc == 0"
    print "\t    || pDesc->idVendor != 0x33DD"
    print "\t    || pDesc->idProduct != 0x0011)"
    print "\t{"
    print "\t\tSetLEDs (m_ucLastLEDStatus);"
    print "\t}"
    n++; next
  }
  $0 == "boolean CUSBKeyboardDevice::SetLEDs (u8 ucStatus)" { led = 1 }
  led && $0 == "\tDMA_BUFFER (u8, Buffer, 1) = {ucStatus};" {
    print "\t// pix68k (#805): the report ID is needed, if the keyboard is in the report protocol"
    print "\tu8 ucReportID = g_pPix68kHidLEDReport != 0 ? (*g_pPix68kHidLEDReport) (this) : 0;"
    print "\tif (ucReportID != 0)"
    print "\t{"
    print "\t\tDMA_BUFFER (u8, Report, 2) = {ucReportID, ucStatus};"
    print ""
    print "\t\treturn GetHost ()->ControlMessage (GetEndpoint0 (),"
    print "\t\t\t\t\t\t   REQUEST_OUT | REQUEST_CLASS | REQUEST_TO_INTERFACE,"
    print "\t\t\t\t\t\t   SET_REPORT, REPORT_TYPE_OUTPUT << 8 | ucReportID,"
    print "\t\t\t\t\t\t   GetInterfaceNumber (), Report, 2) >= 0;"
    print "\t}"
    print ""
    m++; led = 0
  }
  on && $0 == "}" { on = 0 }
  { print }
  END { if (n != 1 || m != 1) exit 1 }' "$1" > "$2" ||
  { echo "$1: the line to patch was not found (SetLEDs in ConfigureKeyboard, Buffer in SetLEDs)" >&2; exit 1; }
