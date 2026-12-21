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

} // namespace host

#else
#include <sys/stat.h>

namespace host {

bool sameFile(const char* a, const char* b) {
    struct stat x, y;
    if (stat(a, &x) != 0 || stat(b, &y) != 0) return false;
    return x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

} // namespace host
#endif
