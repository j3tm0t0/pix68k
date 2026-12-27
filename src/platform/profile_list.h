// 起動の組み合わせ (pix68k-<名前>.cfg) の名前と一覧。起動時のメニュー (platform/boot_profile.h) と設定メニュー
// (platform/menu.h) が使う。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/settings.h"

namespace platform {

static constexpr int PROFILE_NAME_MAX = 32;   // 名前の長さの上限 (字)
static constexpr int PROFILE_TITLE_MAX = 120; // 題の長さの上限 (バイト。字の切れ目で切る)
static constexpr int PROFILE_MAX = 128;       // 一覧に出す数の上限 (名前の順で先のもの)

namespace profile_detail {
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
inline bool equalNoCase(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if (lower(*a) != lower(*b)) return false;
    return *a == *b;
}
inline int compareNoCase(const char* a, const char* b) {
    for (;; a++, b++) {
        const char x = lower(*a), y = lower(*b);
        if (x != y || x == 0) return (unsigned char)x - (unsigned char)y;
    }
}
} // namespace profile_detail

// 組み合わせの名前として使えるか (英数字、-、_ だけで、1 字から PROFILE_NAME_MAX 字)
inline bool validProfileName(const char* s) {
    int n = 0;
    for (; s[n]; n++) {
        const char c = s[n];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok || n >= PROFILE_NAME_MAX) return false;
    }
    return n > 0;
}

class ProfileList {
public:
    struct Entry {
        char name[PROFILE_NAME_MAX + 1];
        char title[PROFILE_TITLE_MAX + 1];
        bool sjis; // title が Shift_JIS (boot_profile.h の profileTitle() の *sjis)
    };
    ProfileList() {}
    ~ProfileList() { delete[] entries_; }
    ProfileList(const ProfileList&) = delete;
    ProfileList& operator=(const ProfileList&) = delete;

    // 空にする (メモリは使い回す)
    void clear() { count_ = dropped_ = 0; }
    // 上限を超えても捨てない名前 (前回の選択か、動いているもの)。add() の前に呼ぶ。空なら何もしない
    void keep(const char* name) { copyString(keep_, sizeof keep_, name ? name : ""); }

    // 名前の順 (大文字と小文字を区別しない) に入れる。同じ名前はあとから足したものを捨てる。
    // PROFILE_MAX を超えたら、名前の順で後ろのものを捨てる (keep() の名前は捨てない)。メモリが足りなければ false。
    // sjis は title が Shift_JIS か
    bool add(const char* name, const char* title, bool sjis = false) {
        if (!validProfileName(name)) return false;
        if (entries_ == nullptr) {
            entries_ = new Entry[PROFILE_MAX];
            if (entries_ == nullptr) return false;
        }
        if (find(name) >= 0) return true;
        int at = count_;
        while (at > 0 && profile_detail::compareNoCase(entries_[at - 1].name, name) > 0) at--;
        if (count_ == PROFILE_MAX) {
            // 捨てるのは名前の順で最後のもの。ただし keep() の名前はその 1 つ前を捨てる
            int victim = count_ - 1;
            if (isKept(entries_[victim].name)) victim--;
            dropped_++;
            if (at > victim && !isKept(name)) return true; // 足すものが捨てる側
            for (int i = victim; i < count_ - 1; i++) entries_[i] = entries_[i + 1];
            count_--;
            if (at > victim) at--;
        }
        for (int i = count_; i > at; i--) entries_[i] = entries_[i - 1];
        copyString(entries_[at].name, sizeof entries_[at].name, name);
        copyString(entries_[at].title, sizeof entries_[at].title, title ? title : "");
        entries_[at].sjis = sjis && title != nullptr && title[0] != 0;
        count_++;
        return true;
    }
    int count() const { return count_; }
    int dropped() const { return dropped_; }
    const Entry& at(int i) const { return entries_[i]; }
    // 名前 (大文字と小文字を区別しない) の位置。なければ -1
    int find(const char* name) const {
        for (int i = 0; i < count_; i++)
            if (profile_detail::equalNoCase(entries_[i].name, name)) return i;
        return -1;
    }

private:
    bool isKept(const char* name) const { return keep_[0] != 0 && profile_detail::equalNoCase(keep_, name); }
    Entry* entries_ = nullptr;
    int count_ = 0, dropped_ = 0;
    char keep_[PROFILE_NAME_MAX + 1] = {};
};

} // namespace platform
