#!/bin/sh
# Circle の USB HID の共通の部分を、キーボードの音量のキー (Consumer Control) を受け取れるように書き換える (#805)。
#   使い方: tools/circle_hid_patch.sh <元のファイル> <書き出す先> を次の順に 3 組:
#             usbhiddevice.h usbhiddevice.cpp usbdevicefactory.cpp
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# 音量のキーは、キーボードのキーとは別のレポート (usage page 0x0C) で届く。レポートは、キーボードと同じインタフェース、マウスと
# 同じインタフェース、それだけの別のインタフェースのどれに来るかが機種で違う。Circle は、キーボードをブートプロトコル (8 バイトの
# キーのレポートだけ) にし、マウスは自分のレポートだけを読み、それだけのインタフェースは使わない。pix68k の側
# (baremetal/usb_hid.cpp) に、次の 5 つの呼び出し口を作る。登録しなければ、Circle の動きは変わらない:
#   - g_pPix68kHidConfigure: インタフェースを始めるとき (タスクから)。受け取る置き場のバイト数 (元のままなら 0) を返す。
#     *pReportProtocol を TRUE にすると、キーボードもブートプロトコルにしない
#   - g_pPix68kHidReport: レポートが届いたとき (割り込みから)。ドライバに渡すレポートを返す (0 なら渡さない)。失敗なら pReport は 0
#   - g_pPix68kHidRemoved: 装置のドライバが消えるとき (タスクから)
#   - g_pPix68kHidLEDReport: キーボードの LED を送るとき (タスクから。使うのは tools/circle_kbd_patch.sh)。LED のレポートの
#     Report ID (0 なら元のまま、Report ID なしで送る) を返す
#   - g_pPix68kNewHid: ゲームパッドのドライバに渡す前に、レポート記述子を見て、pix68k のドライバを作る (0 なら元のまま)
# usbdevicefactory.cpp は、tools/circle_iso_patch.sh の結果に重ねる
set -eu
[ $# -eq 6 ] || { echo "usage: $0 (<in> <out>) x 3: usbhiddevice.h usbhiddevice.cpp usbdevicefactory.cpp" >&2; exit 2; }
fail() { echo "$1: the lines to patch were not found ($2)" >&2; exit 1; }

awk '
  index($0, "class CUSBHIDDevice : public CUSBFunction") == 1 {
    print "class CUSBHIDDevice;"
    print ""
    print "// pix68k (#805): see tools/circle_hid_patch.sh"
    print "extern unsigned (*g_pPix68kHidConfigure) (CUSBHIDDevice *pDevice, unsigned nMaxReportSize, boolean *pReportProtocol);"
    print "extern const u8 *(*g_pPix68kHidReport) (CUSBHIDDevice *pDevice, const u8 *pReport, unsigned *pReportSize);"
    print "extern void (*g_pPix68kHidRemoved) (CUSBHIDDevice *pDevice);"
    print "extern u8 (*g_pPix68kHidLEDReport) (CUSBHIDDevice *pDevice);"
    print ""
    n++
  }
  { print }
  END { if (n != 1) exit 1 }' "$1" > "$2" || fail "$1" "class CUSBHIDDevice"

awk '
  /^[A-Za-z].*::[~A-Za-z]+ \(/ { fn = $0; sub(/ \(.*/, "", fn); sub(/.*::/, "", fn) }
  $0 == "static const char FromUSBHID[] = \"usbhid\";" {
    print
    print ""
    print "// pix68k (#805): see tools/circle_hid_patch.sh"
    print "unsigned (*g_pPix68kHidConfigure) (CUSBHIDDevice *pDevice, unsigned nMaxReportSize, boolean *pReportProtocol) = 0;"
    print "const u8 *(*g_pPix68kHidReport) (CUSBHIDDevice *pDevice, const u8 *pReport, unsigned *pReportSize) = 0;"
    print "void (*g_pPix68kHidRemoved) (CUSBHIDDevice *pDevice) = 0;"
    print "u8 (*g_pPix68kHidLEDReport) (CUSBHIDDevice *pDevice) = 0;"
    n1++; next
  }
  fn == "~CUSBHIDDevice" && $0 == "\tdelete [] m_pReportBuffer;" {
    print "\tif (g_pPix68kHidRemoved != 0)\t// pix68k (#805)"
    print "\t{"
    print "\t\t(*g_pPix68kHidRemoved) (this);"
    print "\t}"
    print ""
    n2++
  }
  fn == "ConfigureHID" && $0 == "\tif (   GetInterfaceClass ()    == 3\t// HID class" {
    print "\tboolean bPix68kReportProtocol = FALSE;\t// pix68k (#805)"
    print "\tunsigned nPix68kReportSize = 0;"
    print "\tif (g_pPix68kHidConfigure != 0)"
    print "\t{"
    print "\t\tnPix68kReportSize = (*g_pPix68kHidConfigure) (this, m_nMaxReportSize != 0 ? m_nMaxReportSize : nMaxReportSize,"
    print "\t\t\t\t\t\t\t      &bPix68kReportProtocol);"
    print "\t}"
    print ""
    n3++
  }
  fn == "ConfigureHID" && $0 == "\t\t\t\t\t\tSET_PROTOCOL,   GetInterfaceProtocol () == 2" {
    print "\t\t\t\t\t\tSET_PROTOCOL,   GetInterfaceProtocol () == 2 || bPix68kReportProtocol"
    n4++; next
  }
  fn == "ConfigureHID" && $0 == "\tassert (m_pReportBuffer != 0);" {
    print "\tif (nPix68kReportSize > m_nMaxReportSize)\t// pix68k (#805)"
    print "\t{"
    print "\t\tdelete [] m_pReportBuffer;"
    print "\t\tm_nMaxReportSize = nPix68kReportSize;"
    print "\t\tm_pReportBuffer = new u8[m_nMaxReportSize];"
    print "\t}"
    n5++
  }
  fn == "CompletionRoutine" && $0 == "\t\tReportHandler (m_pReportBuffer, pURB->GetResultLength ());" {
    print "\t\tconst u8 *pPix68kReport = m_pReportBuffer;\t// pix68k (#805)"
    print "\t\tunsigned nPix68kSize = pURB->GetResultLength ();"
    print "\t\tif (g_pPix68kHidReport != 0)"
    print "\t\t{"
    print "\t\t\tpPix68kReport = (*g_pPix68kHidReport) (this, pPix68kReport, &nPix68kSize);"
    print "\t\t}"
    print "\t\tif (pPix68kReport != 0)"
    print "\t\t{"
    print "\t\t\tReportHandler (pPix68kReport, nPix68kSize);"
    print "\t\t}"
    n6++; next
  }
  fn == "CompletionRoutine" && $0 == "\t\tif (!GetHost ()->IsPlugAndPlay ())" {
    print "\t\tif (g_pPix68kHidReport != 0)\t// pix68k (#805)"
    print "\t\t{"
    print "\t\t\tunsigned nPix68kSize = 0;"
    print "\t\t\t(*g_pPix68kHidReport) (this, 0, &nPix68kSize);"
    print "\t\t}"
    print ""
    n7++
  }
  { print }
  END { if (n1 != 1 || n2 != 1 || n3 != 1 || n4 != 1 || n5 != 1 || n6 != 1 || n7 != 1) exit 1 }' "$3" > "$4" ||
  fail "$3" "FromUSBHID, ~CUSBHIDDevice, ConfigureHID, CompletionRoutine"

awk '
  /^[A-Za-z].*::[~A-Za-z]+ \(/ { fn = $0; sub(/ \(.*/, "", fn); sub(/.*::/, "", fn) }
  $0 == "CUSBFunction *CUSBDeviceFactory::GetGenericHIDDevice (CUSBFunction *pParent)" {
    print "// pix68k (#805): see tools/circle_hid_patch.sh"
    print "CUSBFunction *(*g_pPix68kNewHid) (CUSBFunction *pParent, const u8 *pDesc, unsigned nDescSize) = 0;"
    print ""
    n1++
  }
  fn == "GetGenericHIDDevice" && $0 == "\t\t\treturn new CUSBMouseDevice (pParent);" { inloop = 1 }
  fn == "GetGenericHIDDevice" && inloop && $0 == "\t}" {
    print
    print ""
    print "\tif (g_pPix68kNewHid != 0)\t// pix68k (#805)"
    print "\t{"
    print "\t\tCUSBFunction *pPix68kHid = (*g_pPix68kNewHid) (pParent, ReportDescriptor, usReportDescriptorLength);"
    print "\t\tif (pPix68kHid != 0)"
    print "\t\t{"
    print "\t\t\treturn pPix68kHid;"
    print "\t\t}"
    print "\t}"
    inloop = 0; n2++; next
  }
  { print }
  END { if (n1 != 1 || n2 != 1) exit 1 }' "$5" > "$6" || fail "$5" "GetGenericHIDDevice"
