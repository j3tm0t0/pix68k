#!/bin/sh
# Circle の xHCI のドライバ (Pi 4 / Pi 400 / Pi 5) を、USB の音の出力 (baremetal/usb_audio.cpp、#650) 用に書き換える。
#   使い方: tools/circle_iso_patch.sh <元のファイル> <書き出す先> を次の順に 7 組:
#             usbdevicefactory.cpp usbrequest.h xhcieventmanager.cpp xhciendpoint.h xhciendpoint.cpp
#             xhcicommandmanager.h xhcicommandmanager.cpp
# ベアメタル版のビルド (tools/build_baremetal.sh) が使う。書き換える行が見つからなければ失敗する (Circle を上げたときに気づく)。
#   - 音のクラスのインタフェース (int1-2-0 / int1-2-20) のドライバは、Circle のもの (CUSBAudioStreamingDevice) ではなく、
#     g_pPix68kNewUsbAudio が指す関数で作る (なければ使わない)。int1-1-* (CUSBAudioControlDevice) は、Circle の
#     ドライバのためのものなので作らない。Circle のドライバを使わないのは、つないだときの周波数の調べ方が範囲で書く機器を
#     断ること、ビット数が cmdline.txt で決め打ちなこと、パケット 1 つごとに転送を出すので High Speed では 1 秒に 8000 回
#     割り込みがかかり、次の転送までの余裕が 0.25ms しかないこと、抜いたあとに戻れないことのため
#   - 1 回のアイソクロナス転送のパケットの数の上限 (CUSBRequest::MaxIsoPackets) を 32 から 56 (High Speed で 7ms) にする。
#     転送のリングは、アイソクロナスのエンドポイントだけ 64 から 128 にする (56 パケットの転送を 2 つ並べられる。128 なら
#     2048 バイトで、抜き差しのたびに確保し直しても Circle の共有メモリが減らない)
#   - TRB の TD Size を 0 にする。パケットごとに 1 つの TD なので、残りは 0 が正しい。元は後ろのパケットの数を入れていて、
#     5 ビットの欄からあふれる
#   - エンドポイントの CErr を 0 にする (xHCI の仕様 6.2.3。アイソクロナスは送り直さない)
#   - 転送の終わりの決め方: 元は、アイソクロナスのエンドポイントに届いたイベントなら何でも転送 1 つの終わりとみなす。エラーの
#     イベントはパケットごとに届くので、途中のパケットのエラーで、まだ送っている転送を終わりにしてしまう (その置き場に次の
#     音を書いてしまい、転送を並べる順もくずれる)。イベントが指す TRB の位置を見て、転送の最後のパケットのときだけ
#     終わりにする。後ろの転送のイベントが先に届いたら、前の転送の終わりのイベントは失われたとみなして終わらせる
#   - Pix68kBadPackets(): 終わった転送の、失敗したパケット (フィードバックの、届いた値だけを使うため。成功したパケットは、
#     転送の最後のもののほかはイベントが来ない)
#   - 数える (g_Pix68kIsoStats。[0] が送り、[1] が受け): パケットのエラー、間に合わなかったパケット (Missed Service)、
#     送るものがなくなった回数 (Ring Underrun / Overrun。止めたときにも 1 回増える)
#   - Pix68kSetTimeout(): そのエンドポイントで転送の終わりを待つ時間 (元は 3 秒)。音の機器への制御転送を短く切り上げるのに使う。
#     USB-FDD の書き換え (tools/circle_ufd_patch.sh) が変えた行を、さらに書き換える
#   - Pix68kCancel(): 出したままの転送を取り消す (Stop Endpoint と Set TR Dequeue Pointer)。終わりの関数は呼ばない。
#     主ループから呼ぶ (コマンドが終わるのを待つ)。Set TR Dequeue Pointer は、エンドポイントが止まっているときだけ成功する
#     (xHCI の仕様 4.6.10) ので、成功すれば、コントローラは前の転送の置き場をもう使わない。止まったと確かめられなければ
#     FALSE を返し、転送を忘れず、そのエンドポイントには新しい転送を出させない (呼ぶ側は置き場を使い回さないこと)。
#     もう一度呼んで成功すれば、また使える
#   - Transfer(): 転送を出せなかったとき、待っている状態を元に戻す (元は、次の Transfer() が assert で止まる)
# 元のファイルの版は、ほかの書き換えを受けないものは SHA-256 で、受けるもの (xhciendpoint.cpp) は、書き換える行がどの関数に
# あるかで確かめる。Circle を上げて失敗したら、上の理由と書き換える行がまだ合っているかを見直してから、値を替える
set -eu
[ $# -eq 14 ] || { echo "usage: $0 (<in> <out>) x 7: usbdevicefactory.cpp usbrequest.h xhcieventmanager.cpp xhciendpoint.h xhciendpoint.cpp xhcicommandmanager.h xhcicommandmanager.cpp" >&2; exit 2; }
fail() { echo "$1: the lines to patch were not found ($2)" >&2; exit 1; }

sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum < "$1"; else shasum -a 256 < "$1"; fi | cut -c1-64; }
known() { [ "$(sha256 "$1")" = "$2" ] || { echo "$1: not the version this patch was written for (SHA-256)" >&2; exit 1; }; }
known "$1" e26bd4f1e411663fe9f07f9ce9e57f9a79a1cbc7d08c6fb55540fe59e5ae02d4
known "$3" d9e8fd0da29e8d20cdf1282f775d26e8bbf3991a067faf93abe97ebda5ca05f5
known "$5" c5aef9dec2684cb555678241cb6e96abcdf63b0663b58240f9c750c1a18858c2
known "$7" 3b49ecf172cdab522094c9dafe97b20ed4fe4a6f6a8b0a41d8faf3ae063474f8

awk '
  $0 == "CUSBFunction *CUSBDeviceFactory::GetDevice (CUSBFunction *pParent, CString *pName)" {
    print "CUSBFunction *(*g_pPix68kNewUsbAudio) (CUSBFunction *pParent) = 0;\t// pix68k (#650): the USB audio driver"
    print ""
    n1++
  }
  $0 == "\telse if (   pName->Compare (\"int1-1-0\") == 0" {
    # int1-1-* の分岐 (5 行) を外す
    getline a; getline b; getline c; getline d
    if (a != "\t\t || pName->Compare (\"int1-1-20\") == 0)" || b != "\t{" ||
        c != "\t\tpResult = new CUSBAudioControlDevice (pParent);" || d != "\t}") { bad = 1; exit 1 }
    n2++; next
  }
  $0 == "\t\tpResult = new CUSBAudioStreamingDevice (pParent);" {
    print "\t\tif (g_pPix68kNewUsbAudio != 0)\t// pix68k (#650)"
    print "\t\t{"
    print "\t\t\tpResult = (*g_pPix68kNewUsbAudio) (pParent);"
    print "\t\t}"
    n3++; next
  }
  { print }
  END { if (bad || n1 != 1 || n2 != 1 || n3 != 1) exit 1 }' "$1" > "$2" || fail "$1" "GetDevice, CUSBAudioControlDevice, CUSBAudioStreamingDevice"

awk '
  $0 == "\tstatic const unsigned MaxIsoPackets = 32;" { print "\tstatic const unsigned MaxIsoPackets = 56;\t// pix68k (#650): was 32"; n++; next }
  { print }
  END { if (n != 1) exit 1 }' "$3" > "$4" || fail "$3" MaxIsoPackets

awk '
  $0 == "static const char From[] = \"xhcievt\";" { print; print ""; print "extern u64 g_nPix68kXHCIEventTRB;\t// pix68k (#650): xhciendpoint.cpp"; n1++; next }
  $0 == "\t\tm_pXHCIDevice->GetSlotManager ()->TransferEvent (" {
    print "\t\tg_nPix68kXHCIEventTRB = pEventTRB->Parameter;\t// pix68k (#650)"
    n2++
  }
  { print }
  END { if (n1 != 1 || n2 != 1) exit 1 }' "$5" > "$6" || fail "$5" "From, TransferEvent"

awk '
  $0 == "class CXHCIEndpoint\t/// Encapsulates a single endpoint of an USB device for the xHCI driver" {
    print "struct TPix68kIsoStats\t// pix68k (#650): isochronous packets (counted since boot)"
    print "{"
    print "\tvolatile unsigned nErrors;"
    print "\tvolatile unsigned nMissed;"
    print "\tvolatile unsigned nRingEmpty;"
    print "};"
    print "extern TPix68kIsoStats g_Pix68kIsoStats[2];\t// [0] = OUT, [1] = IN"
    print ""
    n1++
  }
  $0 == "\tboolean ResetFromHalted (void);" {
    print
    print ""
    print "\tboolean Pix68kCancel (void);\t// pix68k (#650): forget the pending transfers (TASK_LEVEL), FALSE: may still be running"
    print "\tu64 Pix68kBadPackets (void) const { return m_nPix68kBadDone; }\t// for the completion routine of an isochronous transfer"
    print "\tvoid Pix68kSetTimeout (unsigned nTicks) { m_nPix68kTimeout = nTicks; }\t// of Transfer(), 0: the default (3 s)"
    n2++; next
  }
  $0 == "\tCUSBRequest\t*m_pURB[2];" {
    print
    print "\tunsigned\t m_nPix68kFirst[2] = {};\t// pix68k (#650): the TRBs of an isochronous transfer on the ring"
    print "\tunsigned\t m_nPix68kLast[2] = {};"
    print "\tu64\t\t m_nPix68kBad[2] = {};\t// failed packets of the transfer (bit 0: the first one)"
    print "\tu64\t\t m_nPix68kBadDone = 0;"
    print "\tunsigned\t m_nPix68kTimeout = 0;"
    print "\tboolean\t\t m_bPix68kStuck = FALSE;\t// Pix68kCancel() failed: no more transfers"
    print "\tvoid Pix68kIsoEvent (u8 uchCompletionCode, u32 nTransferLength);"
    print "\tboolean Pix68kIsoContains (unsigned nURB, unsigned nTRB) const;"
    n3++; next
  }
  { print }
  END { if (n1 != 1 || n2 != 1 || n3 != 1) exit 1 }' "$7" > "$8" || fail "$7" "class CXHCIEndpoint, ResetFromHalted, m_pURB"

awk '
  # いまの関数。2 つ目のコンストラクタ (EP1-30) は、ディスクリプタを受け取るもの
  /^[A-Za-z].*::[~A-Za-z]+ \(/ {
    fn = $0; sub(/ \(.*/, "", fn); sub(/.*::/, "", fn)
    if (fn == "CXHCIEndpoint" && $0 ~ /const TUSBEndpointDescriptor \*pDesc,$/) fn = "CXHCIEndpoint2"
  }
  $0 == "static const char From[] = \"xhciep\";" {
    print
    print ""
    print "// pix68k (#650): set by the event manager for each transfer event; counters (see tools/circle_iso_patch.sh)"
    print "u64 g_nPix68kXHCIEventTRB = 0;"
    print "TPix68kIsoStats g_Pix68kIsoStats[2];"
    n1++; next
  }
  fn == "CXHCIEndpoint2" && $0 == "\t\t\t\t\t XHCI_CONFIG_TRANSFER_RING_SIZE, pXHCIDevice);" {
    print "\t\t\t\t\t (pDesc->bmAttributes & 3) == 1 ? 128\t// pix68k (#650)"
    print "\t\t\t\t\t\t: XHCI_CONFIG_TRANSFER_RING_SIZE, pXHCIDevice);"
    ring++; next
  }
  fn == "TransferAsync" && $0 == "\t\tu32 nPackets = pURB->GetNumIsoPackets ();" {
    print
    print "\t\tunsigned nPix68kURB = m_pURB[0] == pURB ? 0 : 1;\t// pix68k (#650)"
    print "\t\tTXHCITRB *pPix68kTRB = m_pTransferRing->GetEnqueueTRB ();"
    print "\t\tif (pPix68kTRB == 0)"
    print "\t\t{"
    print "\t\t\tgoto EnqueueError;"
    print "\t\t}"
    print "\t\tm_nPix68kFirst[nPix68kURB] = pPix68kTRB - m_pTransferRing->GetFirstTRB ();"
    print "\t\tm_nPix68kLast[nPix68kURB] =   (m_nPix68kFirst[nPix68kURB] + nPackets-1)"
    print "\t\t\t\t\t    % (m_pTransferRing->GetTRBCount () - 1);"
    print "\t\tm_nPix68kBad[nPix68kURB] = 0;"
    n2++; next
  }
  fn == "TransferAsync" && $0 == "\t\t\t\t\t | (nPackets-i-1) << XHCI_TRANSFER_TRB_STATUS_TD_SIZE__SHIFT," {
    print "\t\t\t\t\t | 0 << XHCI_TRANSFER_TRB_STATUS_TD_SIZE__SHIFT,\t// pix68k (#650): one TRB per TD"
    n3++; next
  }
  fn == "TransferEvent" && $0 == "\tCUSBRequest *pURB = m_pURB[0];" {
    print "\tif ((m_uchEndpointType & 3) == 1)\t// pix68k (#650): isochronous EP"
    print "\t{"
    print "\t\tPix68kIsoEvent (uchCompletionCode, nTransferLength);"
    print ""
    print "\t\treturn;"
    print "\t}"
    print ""
    n4++
  }
  fn == "Transfer" && $0 == "\t\tif (CTimer::Get ()->GetTicks () - nStartTicks >= (bPix68kLong ? 30*HZ : 3*HZ))" {
    print "\t\tif (CTimer::Get ()->GetTicks () - nStartTicks"
    print "\t\t    >= (bPix68kLong ? 30*HZ : m_nPix68kTimeout != 0 ? m_nPix68kTimeout : 3*HZ))\t// pix68k (#650)"
    n6++; next
  }
  fn == "TransferAsync" && $0 == "\tif (!m_bValid)" {
    print "\tif (   !m_bValid"
    print "\t    || m_bPix68kStuck)\t// pix68k (#650)"
    n7++; next
  }
  fn == "Transfer" && $0 == "\t\treturn FALSE;" && prev == "\t{" && prev2 == "\tif (!TransferAsync (pURB, nTimeoutMs))" {
    print "\t\tm_bTransferCompleted = TRUE;\t// pix68k (#650)"
    print ""
    n8++
  }
  fn == "GetInputContextConfigureEndpoint" && $0 == "\tcase XHCI_EP_CONTEXT_EP_TYPE_ISOCH_IN:" {
    print
    print "\t\tpEPContext->CErr = 0;\t\t// pix68k (#650): no retries (xHCI 6.2.3)"
    n5++; next
  }
  { print; prev2 = prev; prev = $0 }
  END {
    if (ring != 1 || n1 != 1 || n2 != 1 || n3 != 1 || n4 != 1 || n5 != 1 || n6 != 1 || n7 != 1 || n8 != 1) exit 1
    print ""
    print "// ---- pix68k (#650): isochronous transfers (see tools/circle_iso_patch.sh) ----"
    print ""
    print "boolean CXHCIEndpoint::Pix68kIsoContains (unsigned nURB, unsigned nTRB) const"
    print "{"
    print "\tif (m_pURB[nURB] == 0)"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print ""
    print "\tunsigned nFirst = m_nPix68kFirst[nURB];"
    print "\tunsigned nLast = m_nPix68kLast[nURB];"
    print ""
    print "\treturn nFirst <= nLast ? nFirst <= nTRB && nTRB <= nLast : nFirst <= nTRB || nTRB <= nLast;"
    print "}"
    print ""
    print "void CXHCIEndpoint::Pix68kIsoEvent (u8 uchCompletionCode, u32 nTransferLength)"
    print "{"
    print "\tTPix68kIsoStats *pStats = &g_Pix68kIsoStats[m_uchEndpointAddress & 0x80 ? 1 : 0];"
    print "\tboolean bOK =    XHCI_TRB_SUCCESS (uchCompletionCode)"
    print "\t\t      || uchCompletionCode == XHCI_TRB_COMPLETION_CODE_SHORT_PACKET;"
    print ""
    print "\tif (   uchCompletionCode == XHCI_TRB_COMPLETION_CODE_RING_UNDERRUN"
    print "\t    || uchCompletionCode == XHCI_TRB_COMPLETION_CODE_RING_OVERRUN)"
    print "\t{"
    print "\t\tpStats->nRingEmpty = pStats->nRingEmpty + 1;"
    print ""
    print "\t\treturn;"
    print "\t}"
    print ""
    print "\t// Stopped, Stopped - Length Invalid, Stopped - Short Packet: Pix68kCancel() is running"
    print "\tif (26 <= uchCompletionCode && uchCompletionCode <= 28)"
    print "\t{"
    print "\t\treturn;"
    print "\t}"
    print ""
    print "\tif (uchCompletionCode == XHCI_TRB_COMPLETION_CODE_MISSED_SERVICE_ERROR)"
    print "\t{"
    print "\t\t// the TRB pointer may be 0 here; a transfer whose last packet was missed is completed"
    print "\t\t// by the next event of the transfer behind it"
    print "\t\tpStats->nMissed = pStats->nMissed + 1;"
    print "\t}"
    print "\telse if (!bOK)"
    print "\t{"
    print "\t\tpStats->nErrors = pStats->nErrors + 1;"
    print "\t}"
    print ""
    print "\tuintptr nTRBAddress = (uintptr) XHCI_FROM_DMA (g_nPix68kXHCIEventTRB);"
    print "\tuintptr nRingAddress = (uintptr) m_pTransferRing->GetFirstTRB ();"
    print "\tif (   nTRBAddress < nRingAddress"
    print "\t    || nTRBAddress >= nRingAddress + (m_pTransferRing->GetTRBCount () - 1) * sizeof (TXHCITRB))"
    print "\t{"
    print "\t\treturn;"
    print "\t}"
    print "\tunsigned nTRB = (nTRBAddress - nRingAddress) / sizeof (TXHCITRB);"
    print ""
    print "\tif (!bOK)"
    print "\t{"
    print "\t\tunsigned nRing = m_pTransferRing->GetTRBCount () - 1;"
    print "\t\tfor (unsigned i = 0; i < 2; i++)"
    print "\t\t{"
    print "\t\t\tif (Pix68kIsoContains (i, nTRB))"
    print "\t\t\t{"
    print "\t\t\t\tm_nPix68kBad[i] |= (u64) 1 << (nTRB + nRing - m_nPix68kFirst[i]) % nRing;"
    print "\t\t\t}"
    print "\t\t}"
    print "\t}"
    print ""
    print "\tunsigned nURBs;\t\t\t// number of transfers, which are completed by this event"
    print "\tboolean bLast = FALSE;"
    print "\tif (Pix68kIsoContains (0, nTRB))"
    print "\t{"
    print "\t\tbLast = nTRB == m_nPix68kLast[0];"
    print "\t\tnURBs = bLast ? 1 : 0;"
    print "\t}"
    print "\telse if (Pix68kIsoContains (1, nTRB))"
    print "\t{"
    print "\t\tbLast = nTRB == m_nPix68kLast[1];"
    print "\t\tnURBs = bLast ? 2 : 1;"
    print "\t}"
    print "\telse"
    print "\t{"
    print "\t\treturn;\t\t\t// a late event of a transfer, which is completed or canceled"
    print "\t}"
    print ""
    print "\twhile (nURBs-- > 0)"
    print "\t{"
    print "\t\tCUSBRequest *pURB = m_pURB[0];"
    print "\t\tif (m_uchEndpointAddress & 0x80)"
    print "\t\t{"
    print "\t\t\tCleanAndInvalidateDataCacheRange ((uintptr) pURB->GetBuffer (), pURB->GetBufLen ());"
    print "\t\t}"
    print ""
    print "\t\tif (bLast && nURBs == 0 && bOK && nTransferLength <= pURB->GetBufLen ())"
    print "\t\t{"
    print "\t\t\tpURB->SetResultLen (pURB->GetBufLen () - nTransferLength);"
    print "\t\t\tpURB->SetStatus (1);"
    print "\t\t}"
    print ""
    print "\t\tm_SpinLock.Acquire ();"
    print "\t\tm_pURB[0] = m_pURB[1];"
    print "\t\tm_nPix68kFirst[0] = m_nPix68kFirst[1];"
    print "\t\tm_nPix68kLast[0] = m_nPix68kLast[1];"
    print "\t\tm_nPix68kBadDone = m_nPix68kBad[0];"
    print "\t\tm_nPix68kBad[0] = m_nPix68kBad[1];"
    print "\t\tm_pURB[1] = 0;"
    print "\t\tm_SpinLock.Release ();"
    print ""
    print "\t\tpURB->CallCompletionRoutine ();"
    print "\t}"
    print "}"
    print ""
    print "boolean CXHCIEndpoint::Pix68kCancel (void)"
    print "{"
    print "\tCXHCICommandManager *pCommands = m_pXHCIDevice->GetCommandManager ();"
    print "\tu8 uchSlotID = m_pDevice->GetSlotID ();"
    print ""
    print "\t// Context State Error (19): the endpoint is not running"
    print "\tint nResult = pCommands->Pix68kStopEndpoint (uchSlotID, m_uchEndpointID);"
    print "\tboolean bStopped = XHCI_CMD_SUCCESS (nResult) || nResult == 19;"
    print "\tif (bStopped)"
    print "\t{"
    print "\t\t// succeeds only, if the endpoint is in the Stopped or Error state (xHCI 4.6.10)"
    print "\t\tnResult = pCommands->SetTRDequeuePointer (uchSlotID, m_uchEndpointID,"
    print "\t\t\t\t\t\t\t  m_pTransferRing->GetEnqueueTRB (),"
    print "\t\t\t\t\t\t\t  !!m_pTransferRing->GetCycleState ());"
    print "\t\tif (nResult == 19)\t// halted by an error, just before it was stopped"
    print "\t\t{"
    print "\t\t\tpCommands->ResetEndpoint (uchSlotID, m_uchEndpointID);"
    print "\t\t\tnResult = pCommands->SetTRDequeuePointer (uchSlotID, m_uchEndpointID,"
    print "\t\t\t\t\t\t\t\t  m_pTransferRing->GetEnqueueTRB (),"
    print "\t\t\t\t\t\t\t\t  !!m_pTransferRing->GetCycleState ());"
    print "\t\t}"
    print "\t\tbStopped = XHCI_CMD_SUCCESS (nResult);"
    print "\t}"
    print ""
    print "\tif (!bStopped)"
    print "\t{"
    print "\t\tm_bPix68kStuck = TRUE;\t\t// the controller may still use the buffers"
    print "\t\tCLogger::Get ()->Write (From, LogError, \"Cannot cancel the transfers on endpoint %u (%d)\","
    print "\t\t\t\t\t(unsigned) m_uchEndpointID, nResult);"
    print ""
    print "\t\treturn FALSE;"
    print "\t}"
    print ""
    print "\tm_SpinLock.Acquire ();"
    print "\tm_pURB[0] = m_pURB[1] = 0;"
    print "\tm_bPix68kStuck = FALSE;\t\t// an earlier call may have failed"
    print "\tm_SpinLock.Release ();"
    print ""
    print "\treturn TRUE;"
    print "}"
  }' "$9" > "${10}" || fail "$9" "From, the transfer ring, GetNumIsoPackets, TD_SIZE, TransferEvent, ISOCH_IN, 3*HZ, m_bValid, TransferAsync"

awk '
  $0 == "\tint NoOp (void);" { print "\tint Pix68kStopEndpoint (u8 uchSlotID, u8 uchEndpointID);\t// pix68k (#650)"; n++ }
  { print }
  END { if (n != 1) exit 1 }' "${11}" > "${12}" || fail "${11}" NoOp

awk '
  $0 == "int CXHCICommandManager::NoOp (void)" {
    print "// pix68k (#650): the slot ID and the endpoint ID are at the same place as in the Reset Endpoint command"
    print "int CXHCICommandManager::Pix68kStopEndpoint (u8 uchSlotID, u8 uchEndpointID)"
    print "{"
    print "\tassert (XHCI_IS_SLOTID (uchSlotID));"
    print "\tassert (XHCI_IS_ENDPOINTID (uchEndpointID));"
    print "\treturn DoCommand (  XHCI_TRB_TYPE_CMD_STOP_ENDPOINT << XHCI_TRB_CONTROL_TRB_TYPE__SHIFT"
    print "\t\t\t  | (u32) uchSlotID << XHCI_CMD_TRB_RESET_ENDPOINT_CONTROL_SLOTID__SHIFT"
    print "\t\t\t  | (u32) uchEndpointID << XHCI_CMD_TRB_RESET_ENDPOINT_CONTROL_ENDPOINTID__SHIFT);"
    print "}"
    print ""
    n++
  }
  { print }
  END { if (n != 1) exit 1 }' "${13}" > "${14}" || fail "${13}" NoOp
