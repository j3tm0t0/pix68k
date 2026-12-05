#include "host_fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#endif

namespace {

using x68k::HostFs;

// パスの最後の段の名前 (ボリュームラベルにする)。"/" や "D:\" のように名前がなければ false
bool folderName(const std::string& path, char* out, int size) {
    size_t end = path.size();
    while (end > 0 && (path[end - 1] == '/' || path[end - 1] == '\\')) end--;
    size_t start = end;
    while (start > 0 && path[start - 1] != '/' && path[start - 1] != '\\' && path[start - 1] != ':') start--;
    if (start == end || (end - start == 1 && path[start] == '.') || (end - start == 2 && path.compare(start, 2, "..") == 0))
        return false;
    snprintf(out, (size_t)size, "%.*s", (int)(end - start), path.c_str() + start);
    return true;
}

#ifdef _WIN32

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &w[0], n);
    return w;
}

bool narrow(const wchar_t* w, char* out, size_t size) {
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, out, (int)size, nullptr, nullptr);
    return n > 0;
}

x68k::HostFs::Time toTime(const FILETIME& ft) {
    FILETIME local;
    SYSTEMTIME st;
    x68k::HostFs::Time t;
    if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st)) {
        t.year = st.wYear;
        t.month = st.wMonth;
        t.day = st.wDay;
        t.hour = st.wHour;
        t.minute = st.wMinute;
        t.second = st.wSecond;
    }
    return t;
}

int32_t winError(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return HostFs::ERR_NOT_FOUND;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS: return HostFs::ERR_EXISTS;
    case ERROR_DIR_NOT_EMPTY: return HostFs::ERR_NOT_EMPTY;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION: return HostFs::ERR_DENIED;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL: return HostFs::ERR_FULL;
    default: return HostFs::ERR_FAILED;
    }
}

// Windows の装置の名前 (CON、NUL、COM1 など。拡張子が付いていても装置になる) か。作ると装置を開いてしまうので断る
bool deviceName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    std::string base = path.substr(slash == std::string::npos ? 0 : slash + 1);
    base = base.substr(0, base.find('.'));
    for (char& c : base)
        if (c >= 'a' && c <= 'z') c = (char)(c - 0x20);
    static const char* const kNames[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    for (const char* n : kNames)
        if (base == n) return true;
    return base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) && base[3] >= '0' &&
           base[3] <= '9';
}

struct WinDir {
    HANDLE h = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAW fd;
    bool pending = false; // fd に、まだ返していない項目がある
};

class HostFsWin : public x68k::HostFs {
public:
    explicit HostFsWin(const std::string& root) : root_(root) {}

    void* openDir(const char* path) override {
        std::wstring pattern = widen(full(path));
        if (pattern.empty()) return nullptr;
        pattern += L"\\*";
        WinDir* d = new WinDir;
        d->h = FindFirstFileW(pattern.c_str(), &d->fd);
        if (d->h == INVALID_HANDLE_VALUE) {
            delete d;
            return nullptr;
        }
        d->pending = true;
        return d;
    }

    bool readDir(void* dir, Entry& e) override {
        WinDir* d = (WinDir*)dir;
        for (;;) {
            if (!d->pending && !FindNextFileW(d->h, &d->fd)) return false;
            d->pending = false;
            const wchar_t* n = d->fd.cFileName;
            if (!wcscmp(n, L".") || !wcscmp(n, L"..")) continue;
            if (!narrow(n, e.name, sizeof e.name)) continue;
            fill(d->fd.dwFileAttributes, d->fd.nFileSizeHigh, d->fd.nFileSizeLow, d->fd.ftLastWriteTime, e);
            return true;
        }
    }

    void closeDir(void* dir) override {
        WinDir* d = (WinDir*)dir;
        FindClose(d->h);
        delete d;
    }

    bool stat(const char* path, Entry& e) override {
        const std::wstring w = widen(full(path));
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (w.empty() || !GetFileAttributesExW(w.c_str(), GetFileExInfoStandard, &a)) return false;
        fill(a.dwFileAttributes, a.nFileSizeHigh, a.nFileSizeLow, a.ftLastWriteTime, e);
        return true;
    }

    void* openFile(const char* path, bool write, int32_t* err) override {
        const std::wstring w = widen(full(path));
        if (w.empty()) return fail(err, ERR_NOT_FOUND);
        // 読み出しでも、日時を決められるよう FILE_WRITE_ATTRIBUTES を求める (断られたら、読み出しだけで開く)
        HANDLE h = open(w, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ | FILE_WRITE_ATTRIBUTES, OPEN_EXISTING);
        if (h == INVALID_HANDLE_VALUE && !write && GetLastError() == ERROR_ACCESS_DENIED)
            h = open(w, GENERIC_READ, OPEN_EXISTING);
        if (h == INVALID_HANDLE_VALUE) return fail(err, winError(GetLastError()));
        return (void*)h;
    }

    int32_t readFile(void* file, uint64_t pos, uint8_t* buf, uint32_t len) override {
        OVERLAPPED ov = {};
        ov.Offset = (DWORD)pos;
        ov.OffsetHigh = (DWORD)(pos >> 32);
        DWORD n = 0;
        if (!ReadFile((HANDLE)file, buf, len, &n, &ov)) return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
        return (int32_t)n;
    }

    void closeFile(void* file) override { CloseHandle((HANDLE)file); }

    bool volumeLabel(char* out, int size) override {
        // フォルダの名前。ドライブのルート ("D:\") なら、ドライブのボリュームラベル
        if (folderName(root_, out, size)) return true;
        const std::wstring w = widen(full(""));
        wchar_t vol[MAX_PATH + 1], label[MAX_PATH + 1];
        if (w.empty() || !GetVolumePathNameW(w.c_str(), vol, MAX_PATH + 1)) return false;
        if (!GetVolumeInformationW(vol, label, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0)) return false;
        return label[0] && narrow(label, out, (size_t)size);
    }

    bool diskFree(uint64_t& freeBytes, uint64_t& totalBytes) override {
        const std::wstring w = widen(full(""));
        ULARGE_INTEGER avail, total;
        if (w.empty() || !GetDiskFreeSpaceExW(w.c_str(), &avail, &total, nullptr)) return false;
        freeBytes = avail.QuadPart;
        totalBytes = total.QuadPart;
        return true;
    }

    void* createFile(const char* path, bool overwrite, int32_t* err) override {
        const std::string p = full(path);
        if (deviceName(p)) return fail(err, ERR_DENIED);
        const std::wstring w = widen(p);
        if (w.empty()) return fail(err, ERR_FAILED);
        HANDLE h = open(w, GENERIC_READ | GENERIC_WRITE, overwrite ? CREATE_ALWAYS : CREATE_NEW);
        if (h == INVALID_HANDLE_VALUE) return fail(err, winError(GetLastError()));
        return (void*)h;
    }

    int32_t writeFile(void* file, uint64_t pos, const uint8_t* buf, uint32_t len) override {
        OVERLAPPED ov = {};
        ov.Offset = (DWORD)pos;
        ov.OffsetHigh = (DWORD)(pos >> 32);
        DWORD n = 0;
        if (!WriteFile((HANDLE)file, buf, len, &n, &ov)) {
            const DWORD e = GetLastError();
            return e == ERROR_DISK_FULL || e == ERROR_HANDLE_DISK_FULL ? (int32_t)n : -1;
        }
        return (int32_t)n;
    }

    bool truncateFile(void* file, uint64_t size) override {
        FILE_END_OF_FILE_INFO info;
        info.EndOfFile.QuadPart = (LONGLONG)size;
        return SetFileInformationByHandle((HANDLE)file, FileEndOfFileInfo, &info, sizeof info) != 0;
    }

    bool setFileTime(void* file, const Time& t) override {
        SYSTEMTIME st = {};
        st.wYear = (WORD)t.year;
        st.wMonth = (WORD)t.month;
        st.wDay = (WORD)t.day;
        st.wHour = (WORD)t.hour;
        st.wMinute = (WORD)t.minute;
        st.wSecond = (WORD)t.second;
        FILETIME local, ft;
        if (!SystemTimeToFileTime(&st, &local) || !LocalFileTimeToFileTime(&local, &ft)) return false;
        return SetFileTime((HANDLE)file, nullptr, nullptr, &ft) != 0;
    }

    int32_t removeFile(const char* path) override {
        const std::wstring w = widen(full(path));
        return !w.empty() && DeleteFileW(w.c_str()) ? 0 : winError(GetLastError());
    }

    int32_t makeDir(const char* path) override {
        const std::string p = full(path);
        if (deviceName(p)) return ERR_DENIED;
        const std::wstring w = widen(p);
        return !w.empty() && CreateDirectoryW(w.c_str(), nullptr) ? 0 : winError(GetLastError());
    }

    int32_t removeDir(const char* path) override {
        const std::wstring w = widen(full(path));
        return !w.empty() && RemoveDirectoryW(w.c_str()) ? 0 : winError(GetLastError());
    }

    int32_t renamePath(const char* from, const char* to) override {
        const std::string t = full(to);
        if (deviceName(t)) return ERR_DENIED;
        const std::wstring a = widen(full(from)), b = widen(t);
        // 置き換えない (あれば ERROR_ALREADY_EXISTS)。大文字と小文字だけを変えるのはできる
        return !a.empty() && !b.empty() && MoveFileExW(a.c_str(), b.c_str(), 0) ? 0 : winError(GetLastError());
    }

    int32_t setReadOnly(const char* path, bool readOnly) override {
        const std::wstring w = widen(full(path));
        const DWORD a = w.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(w.c_str());
        if (a == INVALID_FILE_ATTRIBUTES) return winError(GetLastError());
        const DWORD b = readOnly ? a | FILE_ATTRIBUTE_READONLY : a & ~(DWORD)FILE_ATTRIBUTE_READONLY;
        if (a == b) return 0;
        return SetFileAttributesW(w.c_str(), b) ? 0 : winError(GetLastError());
    }

private:
    static void fill(DWORD attr, DWORD sizeHigh, DWORD sizeLow, const FILETIME& mtime, Entry& e) {
        e.dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.readOnly = !e.dir && (attr & FILE_ATTRIBUTE_READONLY) != 0;
        e.size = (uint64_t)sizeHigh << 32 | sizeLow;
        e.mtime = toTime(mtime);
    }
    static HANDLE open(const std::wstring& w, DWORD access, DWORD disposition) {
        return CreateFileW(w.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, disposition,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    static void* fail(int32_t* err, int32_t e) {
        if (err) *err = e;
        return nullptr;
    }
    std::string full(const char* path) const {
        std::string s = root_;
        if (path[0]) s += "\\" + std::string(path);
        for (char& c : s)
            if (c == '/') c = '\\';
        return s;
    }
    std::string root_;
};

#else

x68k::HostFs::Time toTime(time_t t) {
    struct tm tm;
    x68k::HostFs::Time r;
    if (localtime_r(&t, &tm)) {
        r.year = tm.tm_year + 1900;
        r.month = tm.tm_mon + 1;
        r.day = tm.tm_mday;
        r.hour = tm.tm_hour;
        r.minute = tm.tm_min;
        r.second = tm.tm_sec;
    }
    return r;
}

int32_t posixError(int e) {
    switch (e) {
    case ENOENT:
    case ENOTDIR: return HostFs::ERR_NOT_FOUND;
    case EEXIST: return HostFs::ERR_EXISTS;
    case ENOTEMPTY: return HostFs::ERR_NOT_EMPTY;
    case EACCES:
    case EPERM:
    case EROFS:
    case EBUSY: return HostFs::ERR_DENIED;
    case ENOSPC:
#ifdef EDQUOT
    case EDQUOT:
#endif
        return HostFs::ERR_FULL;
    default: return HostFs::ERR_FAILED;
    }
}

struct PosixDir {
    DIR* d = nullptr;
    std::string path;
};

class HostFsPosix : public x68k::HostFs {
public:
    explicit HostFsPosix(const std::string& root) : root_(root) {}

    void* openDir(const char* path) override {
        const std::string p = full(path);
        DIR* d = opendir(p.c_str());
        if (!d) return nullptr;
        PosixDir* pd = new PosixDir;
        pd->d = d;
        pd->path = p;
        return pd;
    }

    bool readDir(void* dir, Entry& e) override {
        PosixDir* pd = (PosixDir*)dir;
        while (struct dirent* de = readdir(pd->d)) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            if (strlen(de->d_name) >= sizeof e.name) continue;
            struct stat st;
            if (::stat((pd->path + "/" + de->d_name).c_str(), &st) != 0) continue; // 切れたシンボリックリンクなど
            if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) continue;
            strcpy(e.name, de->d_name);
            fill(st, e);
            return true;
        }
        return false;
    }

    void closeDir(void* dir) override {
        PosixDir* pd = (PosixDir*)dir;
        closedir(pd->d);
        delete pd;
    }

    bool stat(const char* path, Entry& e) override {
        struct stat st;
        if (::stat(full(path).c_str(), &st) != 0) return false;
        fill(st, e);
        return true;
    }

    void* openFile(const char* path, bool write, int32_t* err) override {
        return handle(::open(full(path).c_str(), write ? O_RDWR : O_RDONLY), err);
    }

    int32_t readFile(void* file, uint64_t pos, uint8_t* buf, uint32_t len) override {
        const ssize_t n = pread(fd(file), buf, len, (off_t)pos);
        return n < 0 ? -1 : (int32_t)n;
    }

    void closeFile(void* file) override { close(fd(file)); }

    bool volumeLabel(char* out, int size) override { return folderName(root_, out, size); }

    bool diskFree(uint64_t& freeBytes, uint64_t& totalBytes) override {
        struct statvfs v;
        if (statvfs(root_.c_str(), &v) != 0) return false;
        freeBytes = (uint64_t)v.f_bavail * v.f_frsize;
        totalBytes = (uint64_t)v.f_blocks * v.f_frsize;
        return true;
    }

    void* createFile(const char* path, bool overwrite, int32_t* err) override {
        return handle(::open(full(path).c_str(), O_RDWR | O_CREAT | (overwrite ? O_TRUNC : O_EXCL), 0666), err);
    }

    int32_t writeFile(void* file, uint64_t pos, const uint8_t* buf, uint32_t len) override {
        uint32_t done = 0;
        while (done < len) {
            const ssize_t n = pwrite(fd(file), buf + done, len - done, (off_t)(pos + done));
            if (n < 0) {
                if (errno == EINTR) continue;
                if (done == 0 && errno != ENOSPC) return -1;
                break; // 空きがない: 書けた分
            }
            if (n == 0) break;
            done += (uint32_t)n;
        }
        return (int32_t)done;
    }

    bool truncateFile(void* file, uint64_t size) override { return ftruncate(fd(file), (off_t)size) == 0; }

    bool setFileTime(void* file, const Time& t) override {
        struct tm tm = {};
        tm.tm_year = t.year - 1900;
        tm.tm_mon = t.month - 1;
        tm.tm_mday = t.day;
        tm.tm_hour = t.hour;
        tm.tm_min = t.minute;
        tm.tm_sec = t.second;
        tm.tm_isdst = -1;
        const time_t v = mktime(&tm);
        if (v == (time_t)-1) return false;
        struct timespec ts[2];
        ts[0].tv_sec = 0;
        ts[0].tv_nsec = UTIME_OMIT; // 最後に読んだ時刻は変えない
        ts[1].tv_sec = v;
        ts[1].tv_nsec = 0;
        return futimens(fd(file), ts) == 0;
    }

    int32_t removeFile(const char* path) override { return unlink(full(path).c_str()) == 0 ? 0 : posixError(errno); }

    int32_t makeDir(const char* path) override { return mkdir(full(path).c_str(), 0777) == 0 ? 0 : posixError(errno); }

    int32_t removeDir(const char* path) override {
        if (rmdir(full(path).c_str()) == 0) return 0;
        return errno == EEXIST ? ERR_NOT_EMPTY : posixError(errno);
    }

    int32_t renamePath(const char* from, const char* to) override {
        const std::string a = full(from), b = full(to);
        // rename() は行き先を置き換えるので、先に調べる。同じもの (大文字と小文字を区別しないファイルシステムで
        // 大文字と小文字だけを変える) ならよい
        struct stat sa, sb;
        if (lstat(b.c_str(), &sb) == 0) {
            if (lstat(a.c_str(), &sa) != 0) return posixError(errno);
            if (sa.st_dev != sb.st_dev || sa.st_ino != sb.st_ino) return ERR_EXISTS;
        }
        return ::rename(a.c_str(), b.c_str()) == 0 ? 0 : posixError(errno);
    }

    int32_t setReadOnly(const char* path, bool readOnly) override {
        const std::string p = full(path);
        struct stat st;
        if (::stat(p.c_str(), &st) != 0) return posixError(errno);
        const mode_t m = readOnly ? st.st_mode & ~(mode_t)0222 : st.st_mode | S_IWUSR;
        if ((m & 07777) == (st.st_mode & 07777)) return 0;
        return chmod(p.c_str(), m & 07777) == 0 ? 0 : posixError(errno);
    }

private:
    static void fill(const struct stat& st, Entry& e) {
        e.dir = S_ISDIR(st.st_mode);
        e.readOnly = !e.dir && !(st.st_mode & S_IWUSR);
        e.size = (uint64_t)st.st_size;
        e.mtime = toTime(st.st_mtime);
    }
    static int fd(void* file) { return (int)(intptr_t)file - 1; }
    static void* handle(int f, int32_t* err) {
        if (f < 0) {
            if (err) *err = posixError(errno);
            return nullptr;
        }
        return (void*)(intptr_t)(f + 1); // 0 を nullptr と区別する
    }
    std::string full(const char* path) const { return path[0] ? root_ + "/" + path : root_; }
    std::string root_;
};

#endif

} // namespace

x68k::HostFs* openHostFs(const char* root, char* err, size_t errSize) {
    std::string r = root;
    while (r.size() > 1 && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    // 絶対パスにする (ボリュームラベルにするフォルダの名前を "." などから取れるように)
#ifdef _WIN32
    if (r.size() == 2 && r[1] == ':') r += '\\'; // "C:" はドライブのいまのフォルダになるので、ルートにする
    {
        const std::wstring w = widen(r);
        const DWORD need = w.empty() ? 0 : GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
        if (need > 0) {
            std::wstring abs(need, L'\0');
            const DWORD n = GetFullPathNameW(w.c_str(), need, &abs[0], nullptr);
            std::string u((size_t)need * 3 + 1, '\0');
            if (n > 0 && n < need && narrow(abs.c_str(), &u[0], u.size())) r = u.c_str();
        }
    }
    HostFsWin* fs = new HostFsWin(r);
#else
    if (char* abs = realpath(r.c_str(), nullptr)) {
        r = abs;
        free(abs);
    }
    HostFsPosix* fs = new HostFsPosix(r);
#endif
    x68k::HostFs::Entry e;
    if (!fs->stat("", e) || !e.dir) {
        snprintf(err, errSize, "%s: not a folder", root);
        delete fs;
        return nullptr;
    }
    return fs;
}
