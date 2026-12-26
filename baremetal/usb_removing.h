// USB の装置の破棄が始まる (抜いた) ことを、装置に転送を出している所に知らせる (#295、#649)。
// Circle の xHCI のドライバ (Pi 4 / Pi 5。tools/circle_fuk_patch.sh で書き換えたもの) が、装置のスロットを無効にする前に、
// プラグアンドプレイの処理 (コア 0 の主ループ) の中から呼ぶ。スロットを無効にしてから、装置のドライバ (USB シリアル、USB MIDI など)
// が消えるまでの間に転送を出すと、Circle の assert で止まる。呼ばれた側は、割り込みを止めて、その装置に転送を出すのを
// やめること。呼び出し口は Circle の側に 1 つしかないので、ここで登録した全員に配る。
// Pi 3 (DWHCI) には呼び出し口がなく、登録しても呼ばれない。
#pragma once

class CUSBDevice;

namespace usb_removing {

typedef void Handler(CUSBDevice* device);
constexpr int MAX_HANDLERS = 4;

// どちらもコア 0 から。Add() は、同じものを 2 回足しても 1 回。枠がなければ false
bool Add(Handler* handler);
void Remove(Handler* handler);

} // namespace usb_removing
