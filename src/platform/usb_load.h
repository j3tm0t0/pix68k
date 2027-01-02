// CM5 の USB 2.0 の口 (DWC2、#797) の割り込みの重さから、装置を読む間隔を決める。コア 0 (ネットワーク、画面、メニュー) を守る。
// 1 秒ごとの割り込みの時間と回数を受け取り、重い状態が 2 回続いたら間隔を広げる (段 1 で 4 倍、段 2 で 16 倍)。
// 軽くなったら戻す: 重くした機器を外したあとも、内蔵のキーボードが遅いままにならないように。戻すとまた重くなる機器がつながって
// いるときに行き来し続けないよう、戻してすぐ重くなったら、次に戻すまでの時間を倍にする。
// いちばん広い間隔でも重ければ、その口を止める。
// Circle の写しにも入れる (include/circle/usb/pix68k_usb_load.h) ので、ほかのヘッダを読まない
#ifndef PIX68K_PLATFORM_USB_LOAD_H
#define PIX68K_PLATFORM_USB_LOAD_H

namespace platform {

class UsbLoad {
public:
    enum Action { NONE, CHANGED, STOP };
    static constexpr unsigned MAX_LEVEL = 2;
    static constexpr unsigned HIGH_WINDOWS = 2;                // 重いとみなすまで (秒)
    static constexpr unsigned MIN_WAIT = 10, MAX_WAIT = 640;   // 戻すまでの、軽い時間 (秒)
    static constexpr unsigned PERCENT = 15, PERCENT_BUSY = 50; // 割り込みの時間の上限。BUSY は、終わるのを待つ転送があるとき
    static constexpr unsigned RATE = 5000;                     // 割り込みの回数の上限 (1 秒)

    // 1 秒分。blocking は、終わるのを待つ転送 (control、ブロックの読み書き) があったか。あれば、割り込みは 1 秒に
    // 8000 回より多いのがふつうなので、回数は見ない
    Action update(unsigned percent, unsigned rate, bool blocking) {
        if (sinceBack_ < MAX_WAIT) sinceBack_++;
        else if (level_ == 0) wait_ = MIN_WAIT;
        if (percent < (blocking ? PERCENT_BUSY : PERCENT) && (blocking || rate < RATE)) {
            high_ = 0;
            if (level_ == 0 || ++calm_ < wait_) return NONE;
            level_ = level_ - 1;
            calm_ = 0;
            sinceBack_ = 0;
            return CHANGED;
        }
        calm_ = 0;
        if (++high_ < HIGH_WINDOWS) return NONE;
        high_ = 0;
        if (level_ >= MAX_LEVEL) return STOP;
        if (sinceBack_ < wait_ && wait_ < MAX_WAIT) wait_ *= 2;
        level_ = percent >= PERCENT_BUSY ? MAX_LEVEL : level_ + 1;
        return CHANGED;
    }
    unsigned level() const { return level_; }

private:
    volatile unsigned level_ = 0;
    unsigned high_ = 0, calm_ = 0;
    unsigned wait_ = MIN_WAIT;
    unsigned sinceBack_ = MAX_WAIT; // 最後に間隔を戻してから (秒)
};

} // namespace platform

#endif
