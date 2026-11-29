// 設定メニューのファイルの一覧を、FatFs のフォルダから作る (ベアメタル版の CKernel::listFiles())。
// FatFs をホストで動かす試験 (tests/unit/fatfs_names_test.cpp) からも使う。FatFs の ff.h を先に include しておくこと
// (Circle の <fatfs/ff.h> か、試験の "ff.h")。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include "platform/menu.h"
#include "platform/net_files.h"

namespace platform {

// root (ドライブの "SD:" など) の下のフォルダ dir ("" か "pix68k/games/" のように / で終わる) にある、kind のイメージとフォルダを
// list に足す (読む途中で失敗したら false)。隠しとシステムの属性のもの、置き換えの一時ファイル (.new、.part、.old) は出さない。driveRoot (ドライブの /)
// なら、Raspberry Pi のファームウェアの overlays/ も出さない (ファームウェアのほかのファイルは拡張子で出ない)。開けなければ false
inline bool menuListFatDir(const char* root, const char* dir, MenuFileKind kind, MenuFileList& list, bool driveRoot = false) {
    char path[400];
    MenuText p(path, sizeof path);
    p.add(root);
    size_t n = strlen(path);
    if (dir[0]) {
        if (n == 0 || path[n - 1] != '/') p.add("/");
        p.add(dir);
        n = strlen(path);
        if (n > 0 && path[n - 1] == '/') path[--n] = 0; // FatFs のフォルダの名前は / で終えない
    } else if (n > 0 && path[n - 1] == ':') {
        p.add("/"); // ドライブの / ("SD:/")
        n++;
    }
    if (n + 1 >= sizeof path) return false;
    DIR d;
    if (f_opendir(&d, path) != FR_OK) return false;
    FILINFO fi;
    FRESULT r;
    while ((r = f_readdir(&d, &fi)) == FR_OK && fi.fname[0] != 0) {
        const bool isDir = (fi.fattrib & AM_DIR) != 0;
        // 置き換えの一時ファイル (ネットワークの口が書いている <名前>.part など) は出さない
        if (!isDir && isReplaceTempName(fi.fname)) continue;
        if (isDir && driveRoot && MenuFileList::sameName(fi.fname, "overlays")) continue;
        if (!menuAddEntry(list, kind, fi.fname, isDir, (fi.fattrib & (AM_HID | AM_SYS)) != 0)) break;
    }
    f_closedir(&d);
    return r == FR_OK;
}

} // namespace platform
