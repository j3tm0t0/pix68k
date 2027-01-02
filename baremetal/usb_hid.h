// USB の装置の音量のキー (Consumer Control。#805) を受け取る。Circle の USB HID の共通の部分 (tools/circle_hid_patch.sh で
// 書き換えたもの) から呼ばれ、レポート記述子に音量のキーがあるインタフェースだけを見る (platform/volume_keys.h の HidVolumeMap):
//   - キーボードと同じインタフェース: ブートプロトコルでは届かないので、レポートプロトコルにする。キーのレポートは、Report ID を外すと
//     ブートプロトコルと同じ並びになるときだけ (platform::hidBootKeyboardId())、外して Circle のドライバに渡す。並びが違うキーボードは
//     ブートプロトコルのままにする (キーが打てることを優先し、音量のキーは使えない)
//   - マウスと同じインタフェース: マウスのドライバに渡す前に見る
//   - それだけのインタフェース: Circle は使わないので、受け取るだけのドライバを作る
// 1 つのレポートが 1 パケットに収まらないインタフェースと、キーのレポートを自分で読み替えるドライバのキーボード (8BitDo、THEC64) は使わない。
// ZUIKI X68000 Z のキーボードと、Circle に専用のドライバがあるソニーと任天堂のゲームパッドには、何もしない。
#pragma once

#include <circle/types.h>

class CUSBHIDDevice;

namespace usb_hid {

constexpr int MAX_INTERFACES = 8;

// index (0 から MAX_INTERFACES - 1) のインタフェースで、いま押しているキー (1 << platform::VolumeKey)。USB の割り込みか、
// 割り込みを止めたコア 0 から呼ぶ
typedef void Handler(int index, u8 down);

// USB を始める前に 1 回
void Install(Handler* handler);

// レポートプロトコルにしたキーボードの、キーのレポートの Report ID (0 なら ID なし)。GET_REPORT で読むときに使う (#797)
u8 KeyboardReportId(CUSBHIDDevice* device);

} // namespace usb_hid
