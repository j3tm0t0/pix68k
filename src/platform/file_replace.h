// ファイルを、書いている途中で止まっても前の内容が残るように書き直す (ベアメタル版の pix68k.cfg とステート)。
//
// 手順: tmp (pix68k.new など) に書き終えてから、path を消して tmp の名前を path に変える
// (FatFs の f_rename は上書きしないので、消してから変える)。読む側は、path がないときだけ tmp を読む。
// 前の置き換えの途中 (path を消したあと、名前を変える前) で止まっていれば、tmp が唯一の写しなので、
// 書く前に名前を path に戻す。戻せたことを確かめられなければ書かない。読む側の手順は readWithFallback()。
//
// ファイルの操作は Fs に任せる (ベアメタル版は FatFs、試験は作り物)。Fs が持つもの:
//   FsResult exists(const char* path)                     ある: OK、ない: NO_FILE、分からないかフォルダ: ERROR
//   FsResult write(const char* path, const void*, unsigned) 作り直して全部を書き、閉じる。書ききれなければ、自分で
//                                                         作ったファイルを (有無を確かめずに) 消して ERROR
//   FsResult remove(const char* path)                     ないときは NO_FILE。フォルダは消さずに ERROR
//   FsResult rename(const char* from, const char* to)
//   bool canRename(const char* from, const char* to)      なくてもよい。途中で止まった置き換えを戻す名前の変更の前に聞く
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

namespace platform {

enum class FsResult { OK, NO_FILE, ERROR, UNKNOWN }; // UNKNOWN は replaceFile() だけが返す

// Fs に bool canRename(const char* from, const char* to) があればそれを呼ぶ。なければ true
template <class Fs>
auto canRecoverRename(Fs& fs, const char* from, const char* to, int) -> decltype(fs.canRename(from, to)) {
    return fs.canRename(from, to);
}
template <class Fs> bool canRecoverRename(Fs&, const char*, const char*, long) { return true; }

// 失敗のあとで、path があるかを確かめ直す
template <class Fs> FsResult recheck(Fs& fs, const char* path) {
    FsResult r = FsResult::ERROR;
    for (int i = 0; i < 3 && r == FsResult::ERROR; i++) r = fs.exists(path);
    return r;
}

// 書いたかを確かめられないとき (replaceFile() と commitFile() の UNKNOWN) に画面に出す文
constexpr const char SAVE_UNKNOWN_TEXT[] = "cannot check whether it was saved (SD card?)";

// path を置き換える。戻り値は、読む側が何を読むか:
//   OK      新しい中身
//   ERROR   前のまま
//   UNKNOWN SD カードの失敗のため、どちらになったか分からない。前の中身か新しい中身のどちらかで、半端にはならない。
//           例外は、path も tmp もないところに初めて書く途中で失敗し、書きかけの tmp を何度試しても消せないとき
//           (tmp が残れば、半端なまま読まれる)
template <class Fs>
FsResult replaceFile(Fs& fs, const char* path, const char* tmp, const void* data, unsigned size) {
    const FsResult p = fs.exists(path);
    if (p == FsResult::ERROR) return FsResult::ERROR;
    bool first = false; // どちらもない
    if (p == FsResult::NO_FILE) {
        const FsResult t = fs.exists(tmp);
        if (t == FsResult::ERROR) return FsResult::ERROR;
        first = t == FsResult::NO_FILE;
        if (t == FsResult::OK) {
            // 前の置き換えの途中で止まった: tmp を path に戻す。戻せなければ、唯一の写しの tmp を書き直さない。
            // Fs に canRename() があれば、名前を変える前に聞く (名前を変えるとディレクトリが伸びることがあるので、
            // 空きが少ないドライブでは断る)。断られたら戻さず、tmp が唯一の写しのまま残る (読む側は tmp を読む)
            if (!canRecoverRename(fs, tmp, path, 0)) return FsResult::ERROR;
            if (fs.rename(tmp, path) != FsResult::OK) return FsResult::ERROR;
            if (fs.exists(path) != FsResult::OK || fs.exists(tmp) != FsResult::NO_FILE) return FsResult::ERROR;
        }
    }
    // ここでは、path が今の内容を持っているか、どちらもない。tmp があっても (path を消す前に止まったもの)
    // path のほうが読まれるので、書き直してよい
    FsResult r = fs.write(tmp, data, size);
    if (r != FsResult::OK) {
        // 書きかけの tmp は要らないので、path があるかによらず消す (write() も自分で消す。ここはその消し直し)
        r = FsResult::ERROR;
        for (int i = 0; i < 3 && r == FsResult::ERROR; i++) r = fs.remove(tmp);
        return first && r == FsResult::ERROR ? FsResult::UNKNOWN : FsResult::ERROR;
    }
    r = fs.remove(path);
    if (r != FsResult::OK && r != FsResult::NO_FILE) {
        // 失敗が返っても消えていることがある。tmp は書き終えているので、path がまだあると分かったときだけ消す
        // (両方なくさないように。残すと、あとで path がなくなったときに古い tmp を読むことになる)
        r = recheck(fs, path);
        if (r == FsResult::ERROR) return FsResult::UNKNOWN;
        if (r == FsResult::OK) {
            fs.remove(tmp); // path を消せない (読み取り専用など): path は前のまま読まれる
            return FsResult::ERROR;
        }
    }
    // ここで失敗しても、path はなく tmp が新しい内容を持つ (読む側が tmp を読み、次に書くときに path に戻す)
    return fs.rename(tmp, path) == FsResult::OK ? FsResult::OK : FsResult::UNKNOWN;
}

// path の新しい中身を、先に work へ書いておく (path にも tmp にも触らない)。work は、読む側が読まない名前にする
// (途中で電源が切れて残った work は、中身が欠けているかもしれない)。残っていた work は書く前に消す
template <class Fs> FsResult prepareFile(Fs& fs, const char* work, const void* data, unsigned size) {
    if (fs.remove(work) == FsResult::ERROR) return FsResult::ERROR;
    if (fs.write(work, data, size) == FsResult::OK) return FsResult::OK;
    fs.remove(work);
    return FsResult::ERROR;
}

enum class CommitResult {
    DONE,    // 新しい中身になった
    KEPT,    // 前のまま
    UNKNOWN, // SD カードの失敗が続き、前の中身か新しい中身のどちらになったかを確かめられない (半端な中身にはならない)
};

// prepareFile() で書き終えた work を path にする。中身は書かず、名前を変えるのと消すのだけなので、空きがなくても進む。
// path か tmp がもうあれば、overwrite のときだけ置き換える。戻り値は、読む側 (path があれば path、なければ tmp) が何を
// 読むか。途中で電源が切れても、前の中身か新しい中身のどちらか。path か tmp がフォルダなら、触らずに KEPT。
// 消すのと名前を変えるのは、失敗が返っても済んでいることがあるので、失敗したら path を確かめ直す
template <class Fs> CommitResult commitFile(Fs& fs, const char* path, const char* tmp, const char* work, bool overwrite) {
    const FsResult p = fs.exists(path), t = fs.exists(tmp);
    if (p == FsResult::ERROR || t == FsResult::ERROR) return CommitResult::KEPT;
    if (p == FsResult::NO_FILE && t == FsResult::NO_FILE) {
        if (fs.rename(work, path) == FsResult::OK) return CommitResult::DONE;
        const FsResult r = recheck(fs, path);
        return r == FsResult::OK ? CommitResult::DONE : r == FsResult::NO_FILE ? CommitResult::KEPT : CommitResult::UNKNOWN;
    }
    if (!overwrite) return CommitResult::KEPT;
    if (p == FsResult::NO_FILE) { // 前の置き換えの途中で止まった: tmp が今の中身なので、先に path に戻す
        if (fs.rename(tmp, path) != FsResult::OK) return CommitResult::KEPT;
    } else if (t == FsResult::OK && fs.remove(tmp) != FsResult::OK) {
        return CommitResult::KEPT;
    }
    // ここから path を消すまでは、path (前の中身) が読まれる
    if (fs.rename(work, tmp) != FsResult::OK) {
        fs.remove(tmp);
        return CommitResult::KEPT;
    }
    if (fs.remove(path) != FsResult::OK) {
        // path がまだあると分かったときだけ tmp を消す (両方なくさないように)
        const FsResult r = recheck(fs, path);
        if (r == FsResult::ERROR) return CommitResult::UNKNOWN;
        if (r == FsResult::OK) {
            fs.remove(tmp);
            return CommitResult::KEPT;
        }
    }
    fs.rename(tmp, path); // できなくても、path はなく tmp が新しい中身を持つので、読む側は新しいほうを読む
    return CommitResult::DONE;
}

// replaceFile() で書いたファイルを読む。path があれば path を読み (空でも path)、path がないときだけ tmp を読む。
// 読んだファイルのパス (path か tmp) と、tmp を読めたかも返す (書きかけの tmp の中身を、path のものと取り違えないように)。
// 結果は、path を読んだ結果か、path がなくて tmp を読んだ結果
// (tmp もなければ path の結果)。結果の型 R は Fs が決める (ベアメタル版は FatFs の FRESULT)。Fs が持つもの:
//   R    read(const char* path)   読む (読んだ中身は Fs が持つ)
//   bool missing(R r)             ファイルがない (FatFs では FR_NO_FILE と FR_NO_PATH)
//   bool ok(R r)                  読めた
template <class R> struct ReadFrom {
    R result;
    const char* path; // 読んだファイル (呼んだ側が渡した path か tmp のポインタ)。読めなければ path
    bool usedTmp;     // tmp を読めた
};

template <class Fs>
auto readWithFallback(Fs& fs, const char* path, const char* tmp) -> ReadFrom<decltype(fs.read(path))> {
    bool usedTmp = false;
    auto r = fs.read(path);
    if (fs.missing(r)) {
        auto t = fs.read(tmp);
        if (fs.ok(t)) usedTmp = true;
        if (!fs.missing(t)) r = t;
    }
    return {r, usedTmp ? tmp : path, usedTmp};
}

} // namespace platform
