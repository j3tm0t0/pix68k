#!/bin/sh
# Circle の USB MIDI のドライバ (lib/usb/usbmidihost.cpp と include/circle/usb/usbmidihost.h) に、pix68k が MIDI を送る
# (midi_out=usb。#649) ための口を足す。
#   使い方: tools/circle_usbmidi_patch.sh <元の .cpp> <書き出す .cpp> <元の .h> <書き出す .h>
#             <元の usbdevice.cpp> <書き出す先> <元の usbdevice.h> <書き出す先>
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
# 元のドライバの送信 (CUSBMIDIDevice::SendPlainMIDI()、SendEventPackets()) は、転送が終わるまで呼んだ所で待つ
# (xHCI では最大 3 秒)。待つ間は割り込みの中からもほかのコアからも使えないので、次を足す (元の関数は変えない):
#   - Pix68kSend(): 終わるのを待たずに送る (Pix68kBufferSize バイトまで)。送り終えたら、割り込みの中から
#     送り終わりの関数を呼ぶ。前の送信が終わる前に呼んだら false
#   - Pix68kGet(): Configure() が済んだ機器の一覧。番号は空いている小さいものから使うので、挿したままの機器の番号は
#     ほかの機器を抜いても変わらない (Circle の umidiN と同じ順)。機器が消えるときは、消える前に「外した」の関数を呼ぶ
#   - Pix68kStop(): これ以上転送を出さず、ハンドラも呼ばないようにする (機器を外すとき)
#   - Pix68kCables(): 送信のエンドポイントのケーブル (ポート) の数。分からなければ 0
#   - Pix68kMaxTransfer(): 1 回の転送で送ってよいバイト数。bulk のエンドポイントでは 1 つのイベント (4 バイト) だけにする
#     (4 バイトより長い転送を受けられない変換器があるため。CH345 (1A86:752D) もその 1 つとされる)。interrupt の
#     エンドポイントは転送の間隔が決まっているので、パケットの大きさまで入れる
#   - Pix68kHasOut(): 送信のエンドポイントがある
# どれもコア 0 から (割り込みの中か、割り込みを止めて) 呼ぶこと。
# また、CUSBDevice (usbdevice.cpp、usbdevice.h) に、製品名を覚えて返す Pix68kProduct() を足す。Circle は装置をつないだときに
# (CUSBDevice::Initialize()) 製品名を読み、ログに出して捨てている。それを写すだけなので、転送は増えない。63 字まで、
# 読めなければ空。
set -eu
[ $# -eq 8 ] || { echo "usage: $0 <usbmidihost.cpp> <out.cpp> <usbmidihost.h> <out.h> <usbdevice.cpp> <out.cpp> <usbdevice.h> <out.h>" >&2; exit 2; }
awk '
  $0 == "private:" && !done {
    print "public:\t// pix68k (#649): asynchronous send (see tools/circle_usbmidi_patch.sh)"
    print "\tstatic const unsigned Pix68kBufferSize = 64;"
    print "\tstatic const unsigned Pix68kMaxDevices = 8;"
    print "\ttypedef void TPix68kSentHandler (boolean bOK, void *pParam);"
    print "\ttypedef void TPix68kRemovedHandler (void *pParam);"
    print "\tstatic CUSBMIDIHostDevice *Pix68kGet (unsigned nIndex);"
    print "\tvoid Pix68kSetHandlers (TPix68kSentHandler *pSent, TPix68kRemovedHandler *pRemoved, void *pParam);"
    print "\tboolean Pix68kSend (const void *pData, unsigned nLength);"
    print "\tvoid Pix68kStop (void);"
    print "\tboolean Pix68kHasOut (void) const\t{ return m_pEndpointOut != 0; }"
    print "\tunsigned Pix68kCables (void) const\t{ return m_nPix68kCables; }"
    print "\tunsigned Pix68kMaxTransfer (void) const\t{ return m_nPix68kMaxTransfer; }"
    print ""
    print "private:"
    print "\tvoid Pix68kRegister (void);"
    print "\tvoid Pix68kUnregister (void);"
    print "\tstatic void Pix68kSentStub (CUSBRequest *pURB, void *pParam, void *pContext);"
    print ""
    print "\tTPix68kSentHandler *m_pPix68kSent = 0;"
    print "\tTPix68kRemovedHandler *m_pPix68kRemoved = 0;"
    print "\tvoid *m_pPix68kParam = 0;"
    print "\tu8 *m_pPix68kAlloc = 0;"
    print "\tu8 *m_pPix68kTx = 0;"
    print "\tunsigned m_nPix68kCables = 0;"
    print "\tunsigned m_nPix68kMaxTransfer = CUSBMIDIDevice::EventPacketSize;"
    print "\tCUSBRequest *m_pPix68kURB = 0;"
    print "\tvolatile boolean m_bPix68kSending = FALSE;"
    print "\tboolean m_bPix68kStopped = FALSE;"
    print ""
    done = 1
  }
  { print }
  END { if (!done) exit 1 }' "$3" > "$4" || { echo "private: not found in $3" >&2; exit 1; }
awk '
  want {
    if ($0 != "{") { bad = 1; exit 1 }
    print
    print "\tPix68kUnregister ();\t// pix68k (#649)"
    print ""
    want = 0; n1++
    next
  }
  $0 == "CUSBMIDIHostDevice::~CUSBMIDIHostDevice (void)" { want = 1 }
  { print }
  $0 == "\t\t\tassert (m_pEndpointOut != 0);" {
    print ""
    print "\t\t\t// pix68k (#649): the number of cables, and how much one transfer may carry"
    print "\t\t\tif (!bIsRoland)"
    print "\t\t\t{"
    print "\t\t\t\tm_nPix68kCables = ((TUSBMIDIStreamingEndpointDescriptor *)"
    print "\t\t\t\t\t((u8 *) pEndpointDesc + pEndpointDesc->bLength))->bNumEmbMIDIJack;"
    print "\t\t\t}"
    print "\t\t\tif ((pEndpointDesc->bmAttributes & 3) == 3)\t// interrupt EP"
    print "\t\t\t{"
    print "\t\t\t\tunsigned nMax = pEndpointDesc->wMaxPacketSize & 0x7FF;"
    print "\t\t\t\tif (nMax > Pix68kBufferSize)"
    print "\t\t\t\t{"
    print "\t\t\t\t\tnMax = Pix68kBufferSize;"
    print "\t\t\t\t}"
    print "\t\t\t\tnMax -= nMax % CUSBMIDIDevice::EventPacketSize;"
    print "\t\t\t\tif (nMax > m_nPix68kMaxTransfer)"
    print "\t\t\t\t{"
    print "\t\t\t\t\tm_nPix68kMaxTransfer = nMax;"
    print "\t\t\t\t}"
    print "\t\t\t}"
    n2++
  }
  $0 == "\tm_pInterface->RegisterSendEventsHandler (SendEventsHandler, this);" {
    print ""
    print "\tPix68kRegister ();\t// pix68k (#649)"
    n3++
  }
  END {
    if (bad || n1 != 1 || n2 != 1 || n3 != 1) exit 1
    print ""
    print "// ---- pix68k (#649): asynchronous send (see tools/circle_usbmidi_patch.sh) ----"
    print ""
    print "static CUSBMIDIHostDevice *s_pPix68kDevice[CUSBMIDIHostDevice::Pix68kMaxDevices];"
    print ""
    print "CUSBMIDIHostDevice *CUSBMIDIHostDevice::Pix68kGet (unsigned nIndex)"
    print "{"
    print "\treturn nIndex < Pix68kMaxDevices ? s_pPix68kDevice[nIndex] : 0;"
    print "}"
    print ""
    print "void CUSBMIDIHostDevice::Pix68kRegister (void)"
    print "{"
    print "\tfor (unsigned i = 0; i < Pix68kMaxDevices; i++)"
    print "\t{"
    print "\t\tif (s_pPix68kDevice[i] == 0)"
    print "\t\t{"
    print "\t\t\ts_pPix68kDevice[i] = this;"
    print "\t\t\treturn;"
    print "\t\t}"
    print "\t}"
    print "}"
    print ""
    print "void CUSBMIDIHostDevice::Pix68kUnregister (void)"
    print "{"
    print "\tfor (unsigned i = 0; i < Pix68kMaxDevices; i++)"
    print "\t{"
    print "\t\tif (s_pPix68kDevice[i] == this)"
    print "\t\t{"
    print "\t\t\ts_pPix68kDevice[i] = 0;"
    print "\t\t}"
    print "\t}"
    print "\tif (m_pPix68kRemoved != 0)"
    print "\t{"
    print "\t\t(*m_pPix68kRemoved) (m_pPix68kParam);"
    print "\t}"
    print "\tPix68kStop ();"
    print "\t// A transfer may have been pending when the device went away. The derived class (CXHCIUSBDevice) has already"
    print "\t// disabled and freed the slot in its destructor, which runs before CUSBDevice deletes this function: the"
    print "\t// controller has dropped the transfer, and no event for it is passed on any more. Nobody else frees the request."
    print "\tif (m_bPix68kSending)"
    print "\t{"
    print "\t\tdelete m_pPix68kURB;"
    print "\t\tm_bPix68kSending = FALSE;"
    print "\t}"
    print "\tm_pPix68kURB = 0;"
    print "\tdelete [] m_pPix68kAlloc;"
    print "\tm_pPix68kAlloc = m_pPix68kTx = 0;"
    print "}"
    print ""
    print "// The device is going away: submit no more transfers and call no more handlers"
    print "void CUSBMIDIHostDevice::Pix68kStop (void)"
    print "{"
    print "\tm_bPix68kStopped = TRUE;"
    print "\tm_pPix68kSent = 0;"
    print "\tm_pPix68kRemoved = 0;"
    print "}"
    print ""
    print "void CUSBMIDIHostDevice::Pix68kSetHandlers (TPix68kSentHandler *pSent, TPix68kRemovedHandler *pRemoved,"
    print "\t\t\t\t\t    void *pParam)"
    print "{"
    print "\tm_pPix68kSent = pSent;"
    print "\tm_pPix68kRemoved = pRemoved;"
    print "\tm_pPix68kParam = pParam;"
    print "\tif (m_pPix68kTx == 0)"
    print "\t{"
    print "\t\t// the transfer buffer must not share a cache line with other data"
    print "\t\tm_pPix68kAlloc = new u8[Pix68kBufferSize + 128];"
    print "\t\tassert (m_pPix68kAlloc != 0);"
    print "\t\tm_pPix68kTx = (u8 *) (((uintptr) m_pPix68kAlloc + 63) & ~(uintptr) 63);"
    print "\t}"
    print "}"
    print ""
    print "boolean CUSBMIDIHostDevice::Pix68kSend (const void *pData, unsigned nLength)"
    print "{"
    print "\tif (   m_pEndpointOut == 0 || m_pPix68kTx == 0 || m_bPix68kSending || m_bPix68kStopped"
    print "\t    || nLength == 0 || nLength > Pix68kBufferSize)"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print ""
    print "\tmemcpy (m_pPix68kTx, pData, nLength);"
    print "\tCUSBRequest *pURB = new CUSBRequest (m_pEndpointOut, m_pPix68kTx, nLength);"
    print "\tassert (pURB != 0);"
    print "\tpURB->SetCompletionRoutine (Pix68kSentStub, 0, this);"
    print "\tm_pPix68kURB = pURB;"
    print "\tm_bPix68kSending = TRUE;"
    print "\tif (!GetHost ()->SubmitAsyncRequest (pURB))"
    print "\t{"
    print "\t\tm_bPix68kSending = FALSE;"
    print "\t\tm_pPix68kURB = 0;"
    print "\t\tdelete pURB;"
    print ""
    print "\t\treturn FALSE;"
    print "\t}"
    print ""
    print "\treturn TRUE;"
    print "}"
    print ""
    print "void CUSBMIDIHostDevice::Pix68kSentStub (CUSBRequest *pURB, void *pParam, void *pContext)"
    print "{"
    print "\tCUSBMIDIHostDevice *pThis = static_cast <CUSBMIDIHostDevice *> (pContext);"
    print "\tassert (pThis != 0);"
    print "\tassert (pURB != 0);"
    print ""
    print "\tboolean bOK = pURB->GetStatus () != 0;"
    print "\tdelete pURB;"
    print "\tpThis->m_pPix68kURB = 0;"
    print "\tpThis->m_bPix68kSending = FALSE;"
    print "\tif (pThis->m_pPix68kSent != 0)"
    print "\t{"
    print "\t\t(*pThis->m_pPix68kSent) (bOK, pThis->m_pPix68kParam);"
    print "\t}"
    print "}"
  }' "$1" > "$2" || { echo "the lines to patch were not found in $1" >&2; exit 1; }
awk '
  index($0, "boolean CUSBDevice::Initialize (void)") == 1 { infn = 1 }
  infn && $0 == "\tCString SerialNumber;" {
    print "\t// pix68k (#649): keep the product name (see tools/circle_usbmidi_patch.sh)"
    print "\tstrncpy (m_Pix68kProduct, Product.c_str (), sizeof m_Pix68kProduct - 1);"
    print "\tm_Pix68kProduct[sizeof m_Pix68kProduct - 1] = 0;"
    print ""
    n++
  }
  $0 == "}" { infn = 0 }
  $0 == "\t\tProduct = USBString.Get ();" { p++ }
  $0 == "#include <circle/util.h>" { u++ }
  { print }
  END { if (n != 1 || p != 1 || u != 1) exit 1 }' "$5" > "$6" || { echo "the lines to patch were not found in $5" >&2; exit 1; }
awk '
  { print }
  $0 == "\tCUSBHostController *GetHost (void) const;" {
    print "\tconst char *Pix68kProduct (void) const\t{ return m_Pix68kProduct; }\t// pix68k (#649)"
    n++
  }
  $0 == "\tCUSBFunction *m_pFunction[USBDEV_MAX_FUNCTIONS];" {
    print "\tchar m_Pix68kProduct[64] = \"\";\t// pix68k (#649)"
    m++
  }
  END { if (n != 1 || m != 1) exit 1 }' "$7" > "$8" || { echo "the lines to patch were not found in $7" >&2; exit 1; }
