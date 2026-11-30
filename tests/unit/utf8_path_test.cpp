// 日本語 (非 ASCII) を含むパスを、ホスト版と同じ C の関数 (fopen、open、stat、opendir、rename、realpath など) で
// 扱えること。Windows では、host/windows/utf8.manifest でプロセスの ANSI のコードページを UTF-8 にしてあるので、
// char* の UTF-8 の文字列がそのまま使える。マニフェストがなければ、GitHub の Windows の runner (コードページ 1252)
// では「表」などが ? に化けて失敗する。ほかの OS では、ファイル名がそのまま UTF-8 なので何もしなくても通る。
// 「表」は CP932 では 2 バイト目が 0x5C (\) で、区切りと見誤りやすいので入れておく
#include "test_check.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
extern "C" __declspec(dllimport) unsigned __stdcall GetACP(void);
extern "C" __declspec(dllimport) int __stdcall MoveFileExA(const char*, const char*, unsigned long);
static int makeDir(const char* p) { return _mkdir(p); }
static char* fullPath(const char* p) { return _fullpath(nullptr, p, PATH_MAX); }
#define OPEN_BINARY O_BINARY
#else
static int makeDir(const char* p) { return mkdir(p, 0755); }
static char* fullPath(const char* p) { return realpath(p, nullptr); }
#define OPEN_BINARY 0
#endif

static const char kDir[] = "utf8_path_test_日本語表";
static const char kFile[] = "表ディスク.xdf";
static const char kRenamed[] = "ソフト 1 表.xdf";

static std::string join(const char* a, const char* b) { return std::string(a) + "/" + b; }

static bool listed(const char* dir, const char* name) {
    DIR* d = opendir(dir);
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d))
        if (!strcmp(e->d_name, name)) found = true;
    closedir(d);
    return found;
}

int main() {
#ifdef _WIN32
    // マニフェストが埋め込まれていない (または Windows 10 1903 より前) なら、ここで分かる
    printf("ANSI code page: %u\n", GetACP());
    CHECK_EQ(GetACP(), 65001u);
#endif
    const std::string file = join(kDir, kFile), renamed = join(kDir, kRenamed);
    // 前の実行の残り
    remove(file.c_str());
    remove(renamed.c_str());
    rmdir(kDir);

    CHECK_EQ(makeDir(kDir), 0);
    struct stat st;
    CHECK_EQ(stat(kDir, &st) == 0 && S_ISDIR(st.st_mode), true);

    // fopen で書いて、open で読む
    FILE* f = fopen(file.c_str(), "wb");
    CHECK_EQ(f != nullptr, true);
    if (f) {
        fputs("pix68k", f);
        fclose(f);
    }
    char buf[16] = {};
    const int fd = open(file.c_str(), O_RDONLY | OPEN_BINARY);
    CHECK_EQ(fd >= 0, true);
    if (fd >= 0) {
        CHECK_EQ((int)read(fd, buf, sizeof buf - 1), 6);
        close(fd);
    }
    CHECK_EQ(strcmp(buf, "pix68k"), 0);
    CHECK_EQ(stat(file.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 6, true);

    // ディレクトリの一覧に、同じ名前で出る
    CHECK_EQ(listed(kDir, kFile), true);

    // 絶対パスにしても名前が変わらない (ホスト版の realpath()、Windows では _fullpath)
    if (char* p = fullPath(file.c_str())) {
        const std::string full(p);
        free(p);
        CHECK_EQ(full.size() > strlen(kFile) && full.compare(full.size() - strlen(kFile), strlen(kFile), kFile) == 0, true);
    } else {
        CHECK_EQ(false, true);
    }

    // 名前を変える (Windows のホスト版は MoveFileExA で置き換える)
#ifdef _WIN32
    CHECK_EQ(MoveFileExA(file.c_str(), renamed.c_str(), 1 | 8) != 0, true);
#else
    CHECK_EQ(rename(file.c_str(), renamed.c_str()), 0);
#endif
    CHECK_EQ(listed(kDir, kRenamed), true);
    CHECK_EQ(listed(kDir, kFile), false);

    CHECK_EQ(remove(renamed.c_str()), 0);
    CHECK_EQ(rmdir(kDir), 0);
    return finish();
}
