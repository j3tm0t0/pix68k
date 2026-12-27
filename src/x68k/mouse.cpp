#include "x68k/mouse.h"

namespace x68k {

void Mouse::setClock(uint32_t cpuHz) {
    // 4800bps、1 バイト 11 ビット
    byteCycles_ = (uint64_t)(cpuHz ? cpuHz : 1) * 11 / 4800;
    if (byteCycles_ == 0) byteCycles_ = 1;
}

void Mouse::reset() {
    dx_ = dy_ = 0;
    buttons_ = latched_ = 0;
    sent_ = 3;
    nextByte_ = 0;
    lastNow_ = 0;
    packets_ = 0;
}

// 溜める量は int の範囲で飽和させる (pix68k の決めごと。#639)
static int32_t addClamped(int32_t sum, int d) {
    const int64_t v = (int64_t)sum + d;
    return v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : (int32_t)v;
}

// 溜めた量が 1 パケットに入らなければ、makePacket() がオーバーフロー / アンダーフローのビットを立てる
// (Inside X68000 の PDF 371〜372 ページ)。左右のボタンのビットは mouse.h の Status。中ボタンは X68000 のマウスにないので捨てる
void Mouse::onMouse(int dx, int dy, uint8_t buttons) {
    dx_ = addClamped(dx_, dx);
    dy_ = addClamped(dy_, dy);
    const uint8_t now = (uint8_t)((buttons & BTN_LEFT ? ST_LEFT : 0) | (buttons & BTN_RIGHT ? ST_RIGHT : 0));
    latched_ |= (uint8_t)(now & ~buttons_); // 新しく押したボタンは、次に送るまで残す
    buttons_ = now;
}

// 移動量 v を符号付き 8 ビット ($80 が -128、$7F が +127) にする。入らないときは、over か under のビットを status に
// 加えて、近いほうの端の値にする。あふれたときのデータの値は資料になく、端の値にするのは pix68k の決めごと。
// 実機では未確認
static uint8_t moveByte(int v, uint8_t over, uint8_t under, uint8_t& status) {
    if (v > 127) {
        status |= over;
        return 0x7f;
    }
    if (v < -128) {
        status |= under;
        return 0x80;
    }
    return (uint8_t)v;
}

// マウスが送る 3 バイト。送る順は、状態、X、Y (Inside X68000 の PDF 371 ページ)。
// 状態のビットの並びは PDF 372 ページの図 22。左右のボタンだけは図が逆で、非公式の正誤表 (P.368 図22) の
// bit0 = 左、bit1 = 右に従う。bit3-2 は図のとおり 0
void Mouse::makePacket(int dx, int dy, uint8_t buttons, uint8_t out[3]) {
    uint8_t status = (uint8_t)(buttons & (ST_LEFT | ST_RIGHT));
    out[1] = moveByte(dx, ST_X_OVER, ST_X_UNDER, status);
    out[2] = moveByte(dy, ST_Y_OVER, ST_Y_UNDER, status);
    out[0] = status;
}

void Mouse::onRts(int ch, bool asserted) {
    if (ch != Scc::CH_B || !asserted || busy()) return;
    makePacket(dx_, dy_, (uint8_t)(buttons_ | latched_), packet_);
    dx_ = dy_ = 0;
    latched_ = 0;
    sent_ = 0;
    nextByte_ = lastNow_ + byteCycles_;
    packets_++;
}

void Mouse::sendDue(uint64_t now, Scc& scc) {
    while (busy() && now >= nextByte_) {
        scc.receive(Scc::CH_B, packet_[sent_++]);
        nextByte_ += byteCycles_;
    }
}

} // namespace x68k
