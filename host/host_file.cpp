#include "host_file.h"

#ifdef _WIN32
#include <windows.h>

namespace host {

namespace {
bool fileId(const char* path, BY_HANDLE_FILE_INFORMATION& info) {
    // 属性を読むだけで開く (ほかが書き込みで開いていても開ける)。ディレクトリでないファイルだけを相手にする
    HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = GetFileInformationByHandle(h, &info) != 0;
    CloseHandle(h);
    return ok;
}
} // namespace

bool sameFile(const char* a, const char* b) {
    BY_HANDLE_FILE_INFORMATION x, y;
    if (!fileId(a, x) || !fileId(b, y)) return false;
    return x.dwVolumeSerialNumber == y.dwVolumeSerialNumber && x.nFileIndexHigh == y.nFileIndexHigh &&
           x.nFileIndexLow == y.nFileIndexLow;
}

bool nameTaken(const char* path) {
    // リンクはたどらず、リンク自体の属性を返す
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return true;
    const DWORD e = GetLastError();
    return e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND;
}

MoveNew moveNew(const char* from, const char* to, const MoveNewTest&) {
    // MOVEFILE_REPLACE_EXISTING を付けなければ、to があると失敗する
    if (MoveFileExA(from, to, MOVEFILE_WRITE_THROUGH)) return MoveNew::OK;
    const DWORD e = GetLastError();
    return e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS ? MoveNew::EXISTS : MoveNew::FAILED;
}

} // namespace host

#else
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace host {

bool sameFile(const char* a, const char* b) {
    struct stat x, y;
    if (stat(a, &x) != 0 || stat(b, &y) != 0) return false;
    return x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

bool nameTaken(const char* path) {
    struct stat st;
    return lstat(path, &st) == 0 || errno != ENOENT;
}

namespace {
// path そのもの (リンクはたどらない) が、開いてあるファイル fd か。fd を開いている間は、i-node の番号は使い回されない
bool isOpenFile(const char* path, int fd) {
    struct stat x, y;
    return lstat(path, &x) == 0 && fstat(fd, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

// 写すのに失敗したときに、fd で作った to を消す。確かめてから消すまでの間にほかのプログラムが to を置き換えても、それを消さないよう、
// ほかが使わない名前に変えてから、もう一度確かめて消す
MoveNew undoNew(const char* from, const char* to, int fd, const MoveNewTest& test) {
    if (test.atUndo) test.atUndo(0);
    if (!nameTaken(to)) return MoveNew::FAILED;
    if (!isOpenFile(to, fd)) return MoveNew::EXISTS; // もうほかのもの
    if (test.atUndo) test.atUndo(1);
    const std::string aside = std::string(from) + ".undo"; // from はこのプロセスだけの名前
    if (nameTaken(aside.c_str()) || rename(to, aside.c_str()) != 0) {
        fprintf(stderr, "warning: an unfinished file is left: %s\n", to);
        return MoveNew::LEFT;
    }
    if (!isOpenFile(aside.c_str(), fd)) {
        fprintf(stderr, "warning: %s was replaced by another program; that file is now %s\n", to, aside.c_str());
        return MoveNew::LEFT;
    }
    if (unlink(aside.c_str()) == 0) return MoveNew::FAILED;
    fprintf(stderr, "warning: an unfinished file is left: %s\n", aside.c_str());
    return MoveNew::LEFT;
}

// from の中身を、新しく作る to に写す
MoveNew copyNew(const char* from, const char* to, const MoveNewTest& test) {
    const int in = open(from, O_RDONLY);
    if (in < 0) return MoveNew::FAILED;
    const int out = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644); // リンク先のないシンボリックリンクでも EEXIST
    if (out < 0) {
        const bool exists = errno == EEXIST;
        close(in);
        return exists ? MoveNew::EXISTS : MoveNew::FAILED;
    }
    bool ok = true;
    char buf[4096];
    for (;;) {
        const ssize_t n = read(in, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) ok = false;
        if (n <= 0) break;
        for (ssize_t done = 0; ok && done < n;) {
            const ssize_t w = write(out, buf + done, (size_t)(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) ok = false;
            else done += w;
        }
        if (!ok) break;
    }
    close(in);
    if (ok && fsync(out) != 0) ok = false;
    // close() が失敗を返しても、後始末で自分のファイルかを確かめられるように、もう 1 つ開いておく
    const int keep = ok ? dup(out) : out;
    if (ok && close(out) != 0) ok = false;
    MoveNew r = MoveNew::OK;
    if (!ok && keep >= 0) r = undoNew(from, to, keep, test);
    else if (!ok) {
        fprintf(stderr, "warning: an unfinished file may be left: %s\n", to);
        r = MoveNew::LEFT;
    }
    if (keep >= 0) close(keep);
    return r;
}
} // namespace

MoveNew moveNew(const char* from, const char* to, const MoveNewTest& test) {
    // link() がないときの errno はシステムによって違う (EPERM、ENOTSUP、ENOSYS など) ので、EEXIST のほかはどれも写してみる
    if (test.noLink || link(from, to) != 0) {
        const bool exists = !test.noLink && errno == EEXIST;
        // NFS では、リンクができていても失敗を返すことがある (要求の再送)。to が from そのものなら、できている
        struct stat x, y;
        const bool linked = !test.noLink && lstat(from, &x) == 0 && lstat(to, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
        if (exists && !linked) return MoveNew::EXISTS;
        if (!linked) {
            const MoveNew r = copyNew(from, to, test);
            if (r != MoveNew::OK) return r;
        }
    }
    if (unlink(from) != 0) fprintf(stderr, "warning: cannot remove the work file: %s\n", from);
    return MoveNew::OK;
}

} // namespace host
#endif
