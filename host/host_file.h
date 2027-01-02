// ホスト版のファイルの小さな道具
#pragma once

namespace host {

// a と b が同じファイルか。名前の違い (相対パス、リンク、Windows の大文字小文字やジャンクション) は見ず、
// ファイルそのもので比べる: POSIX は stat() の装置と i-node、Windows は開いたファイルのボリュームの番号とファイルの番号。
// どちらかが開けなければ false
bool sameFile(const char* a, const char* b);

// path に何かあるか (ファイル、ディレクトリ、リンク先のないシンボリックリンクも)。確かめられないときも true (空いているとみなさない)
bool nameTaken(const char* path);

// from の名前を to に変える。to に何かあれば (リンク先のないシンボリックリンクも)、何も変えずに EXISTS。あるかどうかの確かめと
// 作るのを 1 つの操作でするので、その間にほかのプログラムが to を作っても置き換えない。
// POSIX では link() で作る。link() のないファイルシステム (exFAT など) では、to を O_EXCL で作って中身を写す。この場合だけ、
// 写している途中で電源が切れると、書きかけの to が残る。写すのに失敗したら、to が自分の作ったファイルだと確かめられたときだけ消す。
//   OK:     to ができた。from は消すが、消せなければ標準エラー出力に知らせて残す
//   EXISTS: to はほかのもの (触っていない)。from は残る
//   FAILED: 作れなかった。from は残る
//   LEFT:   作れず、後始末もできなかった (何が残ったかを標準エラー出力に知らせる)。from は残る
enum class MoveNew { OK, EXISTS, FAILED, LEFT };
// 試験用: link() を使わない。atUndo は、写すのに失敗したあとの後始末で呼ぶ (0: to を確かめる前、1: 確かめたあと)
struct MoveNewTest {
    bool noLink = false;
    void (*atUndo)(int step) = nullptr;
};
MoveNew moveNew(const char* from, const char* to, const MoveNewTest& test = MoveNewTest());

} // namespace host
