// コアのスタックをどこまで使ったかの見張り (#723)。スタックを決まった値で埋めておき、書き換わった所をコア 0 が探す。
// Circle のスタックはコアごとに続けて並び、間に空きがない。コア 1 (X68000) がはみ出すと、コア 0 の main() のスタックを
// 壊し、原因の分からない止まり方をする。コア 0 がはみ出すと、Pi 4 / 5 では USB の assert で止まることがある。そこで、はみ出す前にログへ出す。
// 使った所のうち書かれなかった所 (大きい配列の使わなかった部分など) は埋めた値のまま残るので、使用量は少なめに出ることがある。
// 使用量も low() の境目も概算。kStep おきに先頭の 8 バイトだけを見るので、上から続けて書かれた場合、走査の間隔による差は最大 56 バイト。
// 間を空けて書かれると、もっと少なく出ることがある
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace platform {

class StackWatch {
public:
    static constexpr uint64_t kFill = 0x5ac3a55a3cc3f00f;
    static constexpr size_t kStep = 64;            // これだけおきに 1 つ読む (キャッシュの 1 行)
    static constexpr size_t kReserve = 16 * 1024;  // 残りがこれより少なくなったら知らせる

    // そのスタックで動いているコアが、使い始めに 1 回呼ぶ。bottom はいちばん低い番地 (8 の倍数)、end は埋める終わり
    // (今のスタックポインタより下)、size はスタック全体。end がスタックの外なら、ほかのメモリを壊さないよう、何も書かず、見張りも始めない
    void fill(uintptr_t bottom, uintptr_t end, size_t size) {
        if (bottom > end || end - bottom > size) return;
        for (uintptr_t p = bottom; p + 8 <= end; p += 8) __atomic_store_n(reinterpret_cast<uint64_t*>(p), kFill, __ATOMIC_RELAXED);
        size_ = size;
        __atomic_store_n(&bottom_, bottom, __ATOMIC_RELEASE);
    }
    // 残りが kReserve より少なくなったか。読むのは 256 か所。埋める前は false
    bool low() const { return ready() && free(kReserve) < kReserve; }
    // 使った量のいちばん多かった値 (バイト)。スタック全体を kStep おきに読む。埋める前は 0
    size_t used() const { return ready() ? size_ - free(size_) : 0; }
    size_t size() const { return size_; }

private:
    bool ready() const { return __atomic_load_n(&bottom_, __ATOMIC_ACQUIRE) != 0; }
    // 下から limit バイトまでの、埋めた値が続いている長さ
    size_t free(size_t limit) const {
        size_t n = 0;
        while (n < limit && __atomic_load_n(reinterpret_cast<const uint64_t*>(bottom_ + n), __ATOMIC_RELAXED) == kFill) n += kStep;
        return n < limit ? n : limit;
    }

    uintptr_t bottom_ = 0;
    size_t size_ = 0;
};

} // namespace platform
