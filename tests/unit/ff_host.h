// FatFs (Circle の addon/fatfs) の ff.h をホストの試験で読む。ff.h は diskio.h より先に読む (diskio.h は ff.h の型を使う)。
// Windows では ff.h が windows.h を読み、そのマクロ (ERROR、DELETE、far など) が pix68k のヘッダの名前 (FsResult::ERROR、
// HttpRequest::DELETE など) とぶつかるので、ここで消す。FatFs の型 (BYTE、WORD など) は windows.h のものを使う
#pragma once

#include "ff.h"

#ifdef _WIN32
#undef ERROR
#undef DELETE
#undef isnan
#undef isinf
#undef far
#undef near
#endif
