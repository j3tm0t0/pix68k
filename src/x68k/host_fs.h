// ホストのフォルダを読み書きする口。Human68k のリモートドライブ (x68k/human_fs.h) が使い、実際のファイル操作は環境が受け持つ
// (ホスト版は host/host_fs.cpp)。パスは共有するフォルダからの相対で、UTF-8、区切りは '/'。"" がフォルダそのもの。
// 環境は、パスがフォルダの外を指さないこと ("." と ".." の段を含まないこと) を HumanFs が保証するものとしてよい。
// 書き込みの関数は、既定では断る (ERR_DENIED) ので、読み出しだけの環境は読み出しの関数だけを作ればよい。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない。
#pragma once

#include <stdint.h>

namespace x68k {

class HostFs {
public:
    // 名前のバイト数の上限 (終わりの 0 を含む)。入りきらない名前は readDir() が飛ばす。Windows の 255 字の名前
    // (UTF-16) が UTF-8 で最大 765 バイトになるのが入る大きさ
    static constexpr int NAME_BUF = 768;

    // 書き込みの関数の結果 (0 が成功)
    static constexpr int32_t ERR_NOT_FOUND = -1; // ない
    static constexpr int32_t ERR_EXISTS = -2;    // もうある
    static constexpr int32_t ERR_NOT_EMPTY = -3; // ディレクトリが空でない
    static constexpr int32_t ERR_DENIED = -4;    // 許されない (読み出し専用のファイル、書き込めない場所など)
    static constexpr int32_t ERR_FULL = -5;      // 空きがない
    static constexpr int32_t ERR_FAILED = -6;    // そのほか

    // 更新時刻 (地方時)。year は西暦
    struct Time {
        int year = 1980, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    };
    struct Entry {
        char name[NAME_BUF] = {}; // readDir() だけが入れる ("." と ".." は返さない)
        bool dir = false;
        bool readOnly = false; // 書き込めないファイル (ディレクトリでは使わない)
        uint64_t size = 0;
        Time mtime;
    };

    virtual ~HostFs() {}
    // ディレクトリを開く。開けなければ nullptr
    virtual void* openDir(const char* path) = 0;
    // 次の項目を e に入れる。終わりなら false
    virtual bool readDir(void* dir, Entry& e) = 0;
    virtual void closeDir(void* dir) = 0;
    // ファイルかディレクトリの情報 (e.name は使わない)。なければ false
    virtual bool stat(const char* path, Entry& e) = 0;
    // ファイルを開く。write なら読み書き (中身は残す)。開けなければ nullptr で、err があればそこに ERR_*
    virtual void* openFile(const char* path, bool write, int32_t* err) = 0;
    // pos から最大 len バイトを buf に読み、読んだバイト数を返す (終わりなら 0、失敗は -1)
    virtual int32_t readFile(void* file, uint64_t pos, uint8_t* buf, uint32_t len) = 0;
    virtual void closeFile(void* file) = 0;
    // ボリュームラベルにする名前 (UTF-8)。ホスト版は、見せるフォルダの名前 (ドライブのルートならドライブのラベル)。
    // なければ false
    virtual bool volumeLabel(char* out, int size) {
        (void)out;
        (void)size;
        return false;
    }
    // 空きと全体のバイト数。わからなければ false
    virtual bool diskFree(uint64_t& freeBytes, uint64_t& totalBytes) {
        (void)freeBytes;
        (void)totalBytes;
        return false;
    }

    // ---- 書き込み
    // ファイルを作って読み書きで開く。overwrite なら、あるファイルを空にして開く。なければ、あるとき ERR_EXISTS
    virtual void* createFile(const char* path, bool overwrite, int32_t* err) {
        (void)path;
        (void)overwrite;
        if (err) *err = ERR_DENIED;
        return nullptr;
    }
    // pos から len バイトを書き、書いたバイト数を返す (空きがなければ len より少ない。失敗は -1)
    virtual int32_t writeFile(void* file, uint64_t pos, const uint8_t* buf, uint32_t len) {
        (void)file;
        (void)pos;
        (void)buf;
        (void)len;
        return -1;
    }
    // 長さを size にする
    virtual bool truncateFile(void* file, uint64_t size) {
        (void)file;
        (void)size;
        return false;
    }
    // 開いているファイルの更新時刻を決める
    virtual bool setFileTime(void* file, const Time& t) {
        (void)file;
        (void)t;
        return false;
    }
    // 以下は 0 か ERR_*
    virtual int32_t removeFile(const char* path) {
        (void)path;
        return ERR_DENIED;
    }
    virtual int32_t makeDir(const char* path) {
        (void)path;
        return ERR_DENIED;
    }
    virtual int32_t removeDir(const char* path) {
        (void)path;
        return ERR_DENIED;
    }
    // 名前を変える (別のディレクトリへ移すこともある)。to があれば ERR_EXISTS
    virtual int32_t renamePath(const char* from, const char* to) {
        (void)from;
        (void)to;
        return ERR_DENIED;
    }
    // ファイルを読み出し専用にするか、戻す
    virtual int32_t setReadOnly(const char* path, bool readOnly) {
        (void)path;
        (void)readOnly;
        return ERR_DENIED;
    }
};

} // namespace x68k
