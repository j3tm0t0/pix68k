// 一度だめになったら、reset() までだめと答え続ける確かめ (hdmi_signal.cpp の StillOurs())。
// どのコアからも、同時にも呼べる (reset() だけは、ほかのコアが動いていないときに呼ぶ)。待たない
#pragma once

namespace platform {

class LostLatch {
public:
    void reset() { __atomic_store_n(&lost_, false, __ATOMIC_SEQ_CST); }
    // good() はいまの状態を見て、よければ true を返す。だめだったことがあれば、呼ばずに false
    template <typename Good> bool ok(Good&& good) {
        if (__atomic_load_n(&lost_, __ATOMIC_SEQ_CST)) return false;
        if (!good()) {
            __atomic_store_n(&lost_, true, __ATOMIC_SEQ_CST);
            return false;
        }
        return !__atomic_load_n(&lost_, __ATOMIC_SEQ_CST); // 見ている間に、ほかのコアがだめと答えた
    }

private:
    bool lost_ = false;
};

} // namespace platform
