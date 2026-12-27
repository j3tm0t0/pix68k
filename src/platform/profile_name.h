// 設定を新しい起動の組み合わせ (pix68k-<名前>.cfg) に保存するときの、名前と題の案 (#696)。
// ディスクのイメージのファイル名から作る。拡張子と、「(Disk 1)」のような何枚目かの字を落とし、題はそのまま (日本語も)、
// 名前は英数字と - と _ だけを小文字で残す。残らなければ、いまの組み合わせの名前に番号を付ける。
// menu.h から読む (MenuText、copyString を使う)。単独では読まない。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/profile_list.h"
#include "platform/text_cells.h"

namespace platform {

namespace profile_detail {
inline bool alnum(char c) { return (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z'); }
inline bool separator(char c) { return c == ' ' || c == '_' || c == '-' || c == '.'; }

// パスから、フォルダと拡張子を除いた名前を out に入れる
inline void fileStem(const char* path, char* out, size_t size) {
    // (strrchr() はベアメタルの Circle にない)
    const char* from = path;
    for (const char* p = path; *p; p++)
        if (*p == '/') from = p + 1;
    copyString(out, size, from);
    for (size_t i = strlen(out); i-- > 1;)
        if (out[i] == '.') {
            out[i] = 0;
            break;
        }
}
// s の先頭 n バイトの終わりにある「disk」「disc」「ディスク」の長さ。前が字とつながっていれば (「mydisk」「ゲームディスク」)、
// 名前の一部とみて 0
inline size_t diskWordBefore(const char* s, size_t n) {
    static const char* const kWords[] = {"disk", "disc", "ディスク"};
    for (const char* w : kWords) {
        const size_t len = strlen(w);
        if (n < len) continue;
        bool same = true;
        for (size_t i = 0; i < len; i++) same = same && lower(s[n - len + i]) == w[i];
        if (!same) continue;
        const char before = n > len ? s[n - len - 1] : ' ';
        return separator(before) || before == '(' || before == '[' ? len : 0;
    }
    return 0;
}
// 何枚目かの字 (at の 1 バイト) を、前の「disk」や囲みのかっこごと消す。何も残らなければ消さない
inline void cutDiskNumber(char* s, size_t at) {
    const size_t n = strlen(s);
    size_t from = at, to = at + 1;
    while (from > 0 && separator(s[from - 1])) from--;
    if (const size_t w = diskWordBefore(s, from)) from -= w;
    if (from > 0 && (s[from - 1] == '(' || s[from - 1] == '[')) {
        // 「(1 of 2)」のように、閉じるかっこまで消す
        size_t e = to;
        while (e < n && s[e] != (s[from - 1] == '(' ? ')' : ']')) e++;
        if (e == n) return;
        from--, to = e + 1;
    }
    while (from > 0 && separator(s[from - 1])) from--;
    if (from == 0) {
        while (to < n && separator(s[to])) to++;
        if (to == n) return;
    }
    memmove(s + from, s + to, n - to + 1);
}
// a (FD0) から、何枚目かの字を消す。b (FD1。なければ空) と 1 字だけ違えば、そこを何枚目かの字とみる。
// 違わなければ「disk 1」の形のものだけを消す (「GAME_2」の 2 は、続編の番号かもしれないので残す)
inline void dropDiskNumber(char* a, const char* b) {
    const size_t n = strlen(a);
    if (strlen(b) == n) {
        size_t at = n, diff = 0;
        for (size_t i = 0; i < n; i++)
            if (a[i] != b[i]) at = i, diff++;
        if (diff == 1 && alnum(a[at]) && alnum(b[at])) {
            cutDiskNumber(a, at);
            return;
        }
    }
    for (size_t i = 1; i < n; i++) {
        if (!alnum(a[i]) || (i + 1 < n && alnum(a[i + 1]))) continue;
        size_t w = i;
        while (w > 0 && separator(a[w - 1])) w--;
        if (diskWordBefore(a, w) == 0) continue;
        cutDiskNumber(a, i);
        return;
    }
}
// text から、組み合わせの名前に使える字だけを小文字で out に入れる (全角の英数字は半角にする。空白や記号は - にする。
// かなと漢字は落とす)。英数字が残らないか、字を落として数字だけが残ったら (「冒険2」の 2) false
inline bool nameFromText(const char* text, char* out, size_t size) {
    const size_t n = strlen(text);
    size_t len = 0;
    bool gap = false, letter = false, digit = false, dropped = false;
    uint32_t cp;
    for (size_t i = 0; utf8Next(text, n, i, cp);) {
        if (cp >= 0xff01 && cp <= 0xff5e) cp -= 0xfee0;
        if (cp >= 0x80) {
            dropped = true;
            continue;
        }
        const char c = lower((char)cp);
        if (!alnum(c) && c != '_') {
            gap = len > 0;
            continue;
        }
        if (len + (gap ? 2 : 1) >= size) break;
        if (gap) out[len++] = '-';
        gap = false;
        out[len++] = c;
        (c >= '0' && c <= '9' ? digit : letter) = true; // _ も字に数えるが、_ だけなら下で消える
    }
    while (len > 0 && (out[len - 1] == '-' || out[len - 1] == '_')) len--;
    if (!letter && (!digit || dropped)) len = 0;
    out[len] = 0;
    return len > 0;
}
// base に「-<n>」を付けて out (PROFILE_NAME_MAX + 1 バイト) に入れる (長ければ base を切る)
inline void numberedName(const char* base, int n, char* out) {
    const size_t digits = n < 10 ? 1 : n < 100 ? 2 : 3;
    size_t len = strlen(base);
    if (len > PROFILE_NAME_MAX - 1 - digits) len = PROFILE_NAME_MAX - 1 - digits;
    memcpy(out, base, len);
    out[len++] = '-';
    for (size_t i = digits; i-- > 0; n /= 10) out[len + i] = (char)('0' + n % 10);
    out[len + digits] = 0;
}
} // namespace profile_detail

// 名前 (name、PROFILE_NAME_MAX + 1 バイト) と題 (title、PROFILE_TITLE_MAX + 1 バイト。UTF-8) の案を作る。
// disk0 と disk1 はイメージのパス (1 枚目を先に。なければ空)、current はいまの組み合わせの名前 (なければ空)。
// exists(名前) が true のものは、番号を付けて避ける (題にも同じ番号を付ける。同じ題が並ばないように)
template <class Exists>
void proposeProfile(const char* disk0, const char* disk1, const char* current, char* name, char* title, Exists&& exists) {
    using namespace profile_detail;
    char a[Settings::PATH_SIZE], b[Settings::PATH_SIZE], base[PROFILE_NAME_MAX + 1];
    fileStem(disk0, a, sizeof a);
    fileStem(disk1, b, sizeof b);
    dropDiskNumber(a, b);
    int n = 0;
    if (!nameFromText(a, base, sizeof base)) {
        copyString(base, sizeof base, current[0] ? current : "profile");
        // 「game-2」の次は「game-2-2」でなく「game-3」
        size_t len = strlen(base), d = len;
        while (d > 0 && base[d - 1] >= '0' && base[d - 1] <= '9') d--;
        if (d < len && len - d <= 2 && d > 1 && base[d - 1] == '-') base[d - 1] = 0;
        n = 2;
    }
    if (n == 0) copyString(name, PROFILE_NAME_MAX + 1, base);
    else numberedName(base, n, name);
    while (n < 999 && exists((const char*)name)) numberedName(base, n = n < 2 ? 2 : n + 1, name);
    const char* t = a[0] ? a : base;
    const size_t len = utf8Truncate(t, strlen(t), PROFILE_TITLE_MAX - 6);
    memcpy(title, t, len);
    title[len] = 0;
    if (n > 0) {
        MenuText m(title + len, PROFILE_TITLE_MAX + 1 - len);
        m.add(" (").add((long)n).add(")");
    }
}

} // namespace platform
