// ホスト版の、共有するフォルダを読み書きする口 (x68k::HostFs)。--windrv / windrv= で選んだフォルダを、WindrvXM 互換の口
// (x68k/windrv.h) から Human68k のドライブとして見せる。Windows ではワイド文字の API で扱い、名前は UTF-8 で渡す。
#pragma once

#include <stddef.h>

#include "x68k/host_fs.h"

// root (フォルダ) を読む口を作る。フォルダでなければ nullptr を返し、err に理由を入れる。返した口は delete で閉じる
x68k::HostFs* openHostFs(const char* root, char* err, size_t errSize);
