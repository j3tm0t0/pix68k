// ステートのファイル (state<N>.p68) の置き換えと、上書きする前のステートの控え (state<N>.bak。スロットごとに 1 つ)。#788
//
// 1 つのスロットの名前:
//   path  state<N>.p68  いまのステート
//   tmp   state<N>.new  書いている途中の新しいステート (file_replace.h と同じ)
//   bak   state<N>.bak  上書きする前のステート
//   swp   state<N>.swp  path と bak を入れ替える途中だけ使う名前
//
// 保存 (saveStateFile()): tmp に書き終えてから、前の bak を消し、path を bak に、tmp を path に名前を変える。中身を写さないので、
// 控えを残しても書く量と時間は増えない。
// 入れ替え (swapStateFile()): bak → swp、path → bak、swp → path と名前を変える。もう一度入れ替えると元に戻る。
// 読む側は、path、tmp、swp の順に、最初にあるものを読む。path に正しいステートがあるところから始めれば、途中のどこで電源が切れても、
// 読む側が読むのは前の中身か新しい中身のどちらか (控えは、保存の途中でなくなることがある)。はじめての保存の途中で切れると、書きかけの
// tmp が読まれる (ステートの CRC で断る)。下のクロスリンクと、ディスクそのものの故障は防げない。
// 途中で止まった続きは、次に書くか入れ替えるときに片付ける (recoverStateFile())。
//
// 空きが足りないとき: bak を残したまま tmp を書けなければ、どうせ消す前の bak を先に消して、1 回だけ書き直す
// (消せば書けると分かるときだけ)。そのあとは同じ手順なので、上書きする前のステートはやはり bak に残る。
//
// Fs は file_replace.h のもの (exists、write、remove、rename、なくてもよい canRename) に、次を足したもの:
//   bool roomWithout(const char* bak, unsigned size)  直前の write() が空き不足で失敗し、bak を消せば size バイトを書けるか
//   bool noRoom() const                               直前の write() が空き不足で失敗したか
//   FsResult sameData(const char* a, const char* b)   2 つの名前が、ディスクの同じ場所を指しているか (OK 指している、NO_FILE 別、ERROR 確かめられない)
//
// FAT の名前の変更は、新しい名前を書いてから古い名前を消す。2 つの名前がディレクトリの同じセクタにあれば 1 回で書くが、別のセクタだと、
// その間に電源が切れたときに 2 つの名前が同じ中身を指す (クロスリンク)。読むことはできるが、片方を消すと、もう片方の場所も空きになり、
// あとでほかのファイルと混ざる。片方の名前だけを消す方法は FatFs にないので、見つけたら何も書かず、消さずに失敗にする
// (PC でディスクの検査をすれば直る。ほかのスロットは使える)
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/file_replace.h"
#include "platform/menu.h"

namespace platform {

struct StateFileNames {
    const char *path, *tmp, *bak, *swp;
};

struct StateSave {
    enum Result {
        OK,
        NO_MEMORY,   // ステートを作るメモリがない (か作れない)
        NO_ROOM,     // 空きが足りない。path は前のまま
        WRITE_ERROR, // 書けない。path は前のまま
        UNKNOWN,     // SD カードの失敗が続き、保存できたか確かめられない
        FUK,         // FUK (USB でつなぐ実物の FDC) を使っている間は保存できない
        LINKED,      // 2 つの名前がディスクの同じ場所を指している (stateFilesLinked())。何もしていない
        BUSY,        // いまは保存しない (何もしていない)
    };
    Result result = WRITE_ERROR;
    bool noBackup = false;       // 保存できず、前の控えだけ消えた (いまのステートは残っている)
    bool disksUnwritten = false; // ディスクのイメージに書き戻せなかった
};

// 4 つの名前のどれか 2 つが、ディスクの同じ場所を指しているか (OK 指している、NO_FILE どれも別、ERROR 確かめられない)
template <class Fs> FsResult stateFilesLinked(Fs& fs, const StateFileNames& f) {
    const char* const n[4] = {f.path, f.tmp, f.bak, f.swp};
    bool there[4];
    for (int i = 0; i < 4; i++) {
        const FsResult r = fs.exists(n[i]);
        if (r == FsResult::ERROR) return r;
        there[i] = r == FsResult::OK;
    }
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < i; k++)
            if (there[i] && there[k]) {
                const FsResult r = fs.sameData(n[i], n[k]);
                if (r != FsResult::NO_FILE) return r;
            }
    return FsResult::NO_FILE;
}

// 途中で止まった入れ替えと保存を片付ける。path があるか、どれもない (first) ようにする。片付けられなければ false
template <class Fs> bool recoverStateFile(Fs& fs, const StateFileNames& f, bool& first) {
    const FsResult p = fs.exists(f.path), t = fs.exists(f.tmp), s = fs.exists(f.swp);
    if (p == FsResult::ERROR || t == FsResult::ERROR || s == FsResult::ERROR) return false;
    first = false;
    const char* from = nullptr;
    const char* to = f.path;
    if (p == FsResult::NO_FILE) {
        from = t == FsResult::OK ? f.tmp : s == FsResult::OK ? f.swp : nullptr;
        first = from == nullptr;
    } else if (s == FsResult::OK) { // 入れ替えの 1 つ目で止まった: swp は控え
        const FsResult b = fs.exists(f.bak);
        if (b == FsResult::ERROR) return false;
        if (b == FsResult::OK) return fs.remove(f.swp) == FsResult::OK;
        from = f.swp;
        to = f.bak;
    }
    if (from == nullptr) return true;
    if (!canRecoverRename(fs, from, to, 0)) return false;
    if (fs.rename(from, to) != FsResult::OK) return false;
    return fs.exists(to) == FsResult::OK && fs.exists(from) == FsResult::NO_FILE;
}

template <class Fs> void saveStateFile(Fs& fs, const StateFileNames& f, const void* data, unsigned size, StateSave& out) {
    out.result = StateSave::WRITE_ERROR;
    out.noBackup = false;
    const FsResult linked = stateFilesLinked(fs, f);
    if (linked == FsResult::OK) out.result = StateSave::LINKED;
    if (linked != FsResult::NO_FILE) return;
    bool first = false;
    if (!recoverStateFile(fs, f, first)) return;
    if (first) {
        // 控えだけが残っている: いまのステートに戻してから始める。空きのために消したり、書きかけの tmp と控えだけになったりしない
        const FsResult b = fs.exists(f.bak);
        if (b == FsResult::ERROR) return;
        if (b == FsResult::OK) {
            if (!canRecoverRename(fs, f.bak, f.path, 0) || fs.rename(f.bak, f.path) != FsResult::OK) return;
            first = false;
        }
    }
    FsResult w = fs.write(f.tmp, data, size);
    bool full = w != FsResult::OK && fs.noRoom();
    // 書きかけが残っていれば、その分も空けてから、控えを消せば足りるかを見る
    // (控えがあるなら、いまのステートが path にある。書き直しに失敗しても、それは残る)
    if (full && fs.remove(f.tmp) != FsResult::ERROR && fs.roomWithout(f.bak, size)) {
        // 失敗が返っても消えていることがあるので、確かめ直す
        out.noBackup = fs.remove(f.bak) == FsResult::OK || recheck(fs, f.bak) == FsResult::NO_FILE;
        if (out.noBackup) {
            w = fs.write(f.tmp, data, size);
            full = w != FsResult::OK && fs.noRoom();
        }
    }
    if (w != FsResult::OK) {
        FsResult r = FsResult::ERROR;
        for (int i = 0; i < 3 && r == FsResult::ERROR; i++) r = fs.remove(f.tmp); // 書きかけを残さない
        out.result = first && r == FsResult::ERROR ? StateSave::UNKNOWN : full ? StateSave::NO_ROOM : StateSave::WRITE_ERROR;
        return;
    }
    if (!first) {
        // ここから path の名前を変えるまでは、path (前のステート) が読まれる。失敗したら tmp を消して、前のままにする
        FsResult b = fs.remove(f.bak);
        if (b == FsResult::ERROR) b = recheck(fs, f.bak) == FsResult::NO_FILE ? FsResult::OK : FsResult::ERROR;
        if (b == FsResult::ERROR) {
            fs.remove(f.tmp);
            return;
        }
        if (b == FsResult::OK) out.noBackup = true; // path を控えにできるまで
        if (fs.rename(f.path, f.bak) != FsResult::OK) {
            // 失敗が返っても済んでいることがあるので、確かめ直す
            const FsResult p = recheck(fs, f.path);
            if (p == FsResult::OK) fs.remove(f.tmp);
            if (p == FsResult::ERROR) out.result = StateSave::UNKNOWN;
            if (p != FsResult::NO_FILE) return;
        }
        out.noBackup = false;
    }
    // ここで失敗しても、path はなく tmp が新しい中身を持つ (読む側が tmp を読み、次に書くときに path に戻す)
    out.result = fs.rename(f.tmp, f.path) == FsResult::OK ? StateSave::OK : StateSave::UNKNOWN;
}

// path と bak を入れ替える (path がなければ、bak を path に戻すだけ)。
// OK: 入れ替えた、NO_FILE: 控えがない、ERROR: 前のまま、UNKNOWN: どちらになったか、電源を切っても残るかを確かめられない
// linked: 2 つの名前がディスクの同じ場所を指していたので、何もしなかった (ERROR)
template <class Fs> FsResult swapStateFile(Fs& fs, const StateFileNames& f, bool& linked) {
    const FsResult l = stateFilesLinked(fs, f);
    linked = l == FsResult::OK;
    if (l != FsResult::NO_FILE) return FsResult::ERROR;
    bool first = false;
    if (!recoverStateFile(fs, f, first)) return FsResult::ERROR;
    const FsResult b = fs.exists(f.bak);
    if (b != FsResult::OK) return b;
    if (first) {
        if (fs.rename(f.bak, f.path) == FsResult::OK) return FsResult::OK;
        return recheck(fs, f.path) == FsResult::NO_FILE ? FsResult::ERROR : FsResult::UNKNOWN;
    }
    // path がない間に、残っていた古い tmp が読まれないようにする
    if (fs.remove(f.tmp) == FsResult::ERROR) return FsResult::ERROR;
    if (fs.rename(f.bak, f.swp) != FsResult::OK) {
        const FsResult r = recheck(fs, f.bak);
        if (r != FsResult::NO_FILE) return FsResult::ERROR; // path には触っていない
    }
    if (fs.rename(f.path, f.bak) != FsResult::OK) {
        const FsResult p = recheck(fs, f.path);
        if (p == FsResult::OK) fs.rename(f.swp, f.bak); // できなくても、次に recoverStateFile() が戻す
        if (p != FsResult::NO_FILE) return p == FsResult::OK ? FsResult::ERROR : FsResult::UNKNOWN;
    }
    // 失敗して path がなくても、読む側は swp (戻したステート) を読む
    return fs.rename(f.swp, f.path) == FsResult::OK ? FsResult::OK : FsResult::UNKNOWN;
}

// スロットの中身 (MenuHost::stateFiles() のビット)
template <class Fs> unsigned stateFilesPresent(Fs& fs, const StateFileNames& f) {
    const FsResult p = fs.exists(f.path), t = fs.exists(f.tmp), b = fs.exists(f.bak), s = fs.exists(f.swp);
    if (p == FsResult::ERROR || t == FsResult::ERROR || b == FsResult::ERROR || s == FsResult::ERROR) return 0;
    const bool now = p == FsResult::OK;
    const bool used = now || t == FsResult::OK || s == FsResult::OK;
    const bool backup = b == FsResult::OK || (now && s == FsResult::OK);
    return MenuHost::STATE_KNOWN | (used ? MenuHost::STATE_USED : 0u) | (backup ? MenuHost::STATE_BACKUP : 0u);
}

// メニューの状態の行に出す文
inline void stateSaveText(const StateSave& s, int slot, MenuText& t) {
    switch (s.result) {
    case StateSave::OK:
        t.add("state ").add((long)slot).add(" saved");
        if (s.disksUnwritten) t.add("; disks not written");
        return;
    case StateSave::UNKNOWN: t.add(SAVE_UNKNOWN_TEXT); return;
    default: break;
    }
    t.add("cannot save state ").add((long)slot);
    if (s.result == StateSave::NO_ROOM) t.add(": disk full");
    if (s.result == StateSave::NO_MEMORY) t.add(": no memory");
    if (s.result == StateSave::FUK) t.add(": FUK in use");
    if (s.result == StateSave::LINKED) t.add(": check disk on PC");
    if (s.noBackup) t.add("; backup lost");
}

inline void stateSwapText(FsResult r, bool linked, int slot, MenuText& t) {
    if (r == FsResult::OK) t.add("state ").add((long)slot).add(" swapped with its backup");
    else if (r == FsResult::NO_FILE) t.add("state ").add((long)slot).add(" has no backup");
    else if (r == FsResult::UNKNOWN) t.add(SAVE_UNKNOWN_TEXT);
    else t.add("cannot swap state ").add((long)slot).add(linked ? ": check disk on PC" : "");
}

// ゲームパッドで保存したときに画面の左上に出す文 (osd_message.h。1 行 10 桁、4 行まで)
inline void stateSaveMessage(const StateSave& s, int slot, MenuText& t) {
    t.add("State ").add((long)slot);
    if (s.result == StateSave::OK) {
        t.add("\nsaved");
        if (s.disksUnwritten) t.add("\ndisk error");
        return;
    }
    if (s.result == StateSave::UNKNOWN) {
        t.add("\nsaved?\ncheck disk");
        return;
    }
    t.add("\nnot saved\n");
    switch (s.result) {
    case StateSave::NO_ROOM: t.add("disk full"); break;
    case StateSave::NO_MEMORY: t.add("no memory"); break;
    case StateSave::FUK: t.add("FUK in use"); break;
    case StateSave::LINKED: t.add("check disk\non PC"); break;
    case StateSave::BUSY: t.add("busy"); break;
    default: t.add("disk error"); break;
    }
    if (s.noBackup) t.add("\nno backup");
}
static constexpr unsigned STATE_MESSAGE_SEC = 4;
// 読み込めたが、メモリが足りずに Undo last load を用意できなかったとき、左上に出す文
inline constexpr const char* kNoLoadUndo = "State\nloaded, no\nundo (low\nmemory)";

// X68000 が動き始めてから、リセットしてから、ステートを読んでから、X68000 の時間で 3 秒は、ゲームパッドからは保存しない
// (起動の途中の画面や、読んだばかりの同じ中身で上書きしない)。cycles は X68000 が動いたサイクル数、base はその始まりの値
static constexpr unsigned STATE_PAD_MIN_SEC = 3;
inline bool padSaveReady(uint64_t cycles, uint64_t base, uint64_t cpuHz) { return cycles - base >= STATE_PAD_MIN_SEC * cpuHz; }

} // namespace platform
