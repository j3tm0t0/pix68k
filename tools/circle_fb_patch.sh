#!/bin/sh
# Circle のフレームバッファ (lib/bcmframebuffer.cpp) を pix68k 用に書き換える。
#   使い方: tools/circle_fb_patch.sh <元の bcmframebuffer.cpp> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#
# hdmi_mode= (Pi 5) は、ファームウェアが用意できない大きさ (3840x1600 など) のフレームバッファを pix68k が用意する
# (baremetal/hdmi_mode.cpp)。g_Pix68kFrameBuffer に番地と大きさがあり、頼まれた大きさと同じなら、Initialize() は
# ファームウェアに頼まずにそれを使う。番地が 0 (既定) なら、動きは変わらない。
set -eu
[ $# -eq 2 ] || { echo "usage: $0 <bcmframebuffer.cpp> <out.cpp>" >&2; exit 2; }
awk '
  $0 == "boolean CBcmFrameBuffer::Initialize (void)" {
    print "// pix68k: framebuffer provided by the application {address, width, height}; not used if the address is 0"
    print "u32 g_Pix68kFrameBuffer[3];"
    print ""
    on = 1
  }
  { print }
  on && $0 == "\tSetDisplay ();" {
    print ""
    print "\tif (   g_Pix68kFrameBuffer[0] != 0"
    print "\t    && m_nDisplay == 0"
    print "\t    && m_nDepth == 32"
    print "\t    && m_nWidth  == g_Pix68kFrameBuffer[1]"
    print "\t    && m_nHeight == g_Pix68kFrameBuffer[2])"
    print "\t{"
    print "\t\tm_nBufferPtr  = g_Pix68kFrameBuffer[0];"
    print "\t\tm_nPitch      = m_nWidth * 4;"
    print "\t\tm_nBufferSize = m_nPitch * m_nHeight;"
    print ""
    print "\t\treturn TRUE;"
    print "\t}"
    n++
  }
  on && $0 == "}" { on = 0 }
  END { if (n != 1) exit 1 }' "$1" > "$2" ||
  { echo "$1: the line to patch was not found (SetDisplay in Initialize)" >&2; exit 1; }
