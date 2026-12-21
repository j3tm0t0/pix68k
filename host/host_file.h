// ホスト版のファイルの小さな道具
#pragma once

namespace host {

// a と b が同じファイルか。名前の違い (相対パス、リンク、Windows の大文字小文字やジャンクション) は見ず、
// ファイルそのもので比べる: POSIX は stat() の装置と i-node、Windows は開いたファイルのボリュームの番号とファイルの番号。
// どちらかが開けなければ false
bool sameFile(const char* a, const char* b);

} // namespace host
