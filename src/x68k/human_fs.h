// Human68k のリモートドライブの処理。ホストのフォルダ (x68k/host_fs.h) を、Human68k のドライブとして見せる。
// X68000 との通り道 (WindrvXM の I/O ポート、x68k/windrv.h) とは切り離してあり、ここはゲストのメモリの並びを扱わない。
// 通り道が要求ヘッダや構造体を読み、ここの関数を呼び、結果を書き戻す。
//
// 書き込み (作成、削除、名前の変更、書き込み、ディレクトリの作成と削除、読み出し専用の属性と日時の設定) もできる。
// readOnly で作ると、書き込みの要求には ERR_WRITE_PROTECT を返す。
//
// 名前: ホストの名前 (UTF-8) を Shift_JIS に直し、XM6 TypeG の WINDRV (TwentyOne.x の規則) と同じ形で見せる。
// - 最後の "." のうしろが 1〜3 バイトならそこが拡張子。".html" のように 4 バイト以上なら、主部に入る
// - 主部は 18 バイトまで。主部の最後の "." から後ろ (".tar.gz" の ".tar" など) は残し、その前を削る (2 バイトの字は途中で
//   切らない)。"." で始まる名前 (".git") と、"." をいくつも含む名前も見せる
// - 切って同じ名前になったものは "@" と番号 (36 進) を入れて見分ける (entryName())
// 比べるときは ASCII の大文字と小文字を区別しない。残す部分に Shift_JIS にない字か Human68k の名前に使えない字
// (空白、" * , / : ; < = > ? \ | と制御文字) を含む名前と、主部が "." で終わる名前は見せない。
// 作る、名前を変えるとき: 見せている名前に当たる項目があれば、それ (ホストの名前) を使う。なければ、namests の名前を
// UTF-8 に直したものを新しいホストの名前にする (toHostName())。
// ボリュームラベルは HostFs::volumeLabel() (ホスト版は見せるフォルダの名前) を 21 バイトまでにしたもの。なければ VOLUME_LABEL。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない。
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "x68k/host_fs.h"

namespace x68k {

class HumanFs {
public:
    // Human68k のエラー番号 (DOS コールの戻り値と同じ)
    static constexpr int32_t ERR_INVALID_FUNC = -1; // 知らない要求と、ホストで読めなかったとき
    static constexpr int32_t ERR_FILE_NOT_FOUND = -2;
    static constexpr int32_t ERR_DIR_NOT_FOUND = -3;
    static constexpr int32_t ERR_TOO_MANY_OPEN = -4;
    static constexpr int32_t ERR_CANT_ACCESS = -5; // ディレクトリやボリュームラベルをファイルとして扱おうとした
    static constexpr int32_t ERR_NOT_OPENED = -6;
    static constexpr int32_t ERR_ILLEGAL_MODE = -12; // オープンモードが違う (読み出しで開いたファイルに書く)
    static constexpr int32_t ERR_BAD_NAME = -13;
    static constexpr int32_t ERR_ILLEGAL_PARAM = -14;
    static constexpr int32_t ERR_NO_MORE_FILES = -18;
    static constexpr int32_t ERR_WRITE_PROTECT = -19; // 書き込みできない (読み出しだけのドライブ、読み出し専用のファイル)
    static constexpr int32_t ERR_DIR_EXISTS = -20;
    static constexpr int32_t ERR_DIR_NOT_EMPTY = -21;
    static constexpr int32_t ERR_CANT_RENAME = -22;
    static constexpr int32_t ERR_DISK_FULL = -23;
    static constexpr int32_t ERR_CANT_SEEK = -25;
    static constexpr int32_t ERR_FILE_EXISTS = -80;

    // ファイルの属性
    static constexpr uint8_t ATTR_READONLY = 0x01;
    static constexpr uint8_t ATTR_VOLUME = 0x08;
    static constexpr uint8_t ATTR_DIR = 0x10;
    static constexpr uint8_t ATTR_ARCHIVE = 0x20;

    static constexpr int NAMESTS_SIZE = 88; // namests の大きさ
    static constexpr int NAME_SIZE = 23;    // FILES の名前 ("主部.拡張子" と終わりの 0)
    static constexpr int MAX_SEARCHES = 32; // 同時に続けられる FILES の数 (超えたら、いちばん古いものを捨てる)
    static constexpr int MAX_OPEN = 96;     // 同時に開けるファイルの数

    // 容量 (dskfre)。クラスタは 64 セクタ x 512 バイト (32KB) で、数は 0xffff (約 2GB) まで。ホストの空きがわからなければ、
    // PiSCSI の RASDRV と同じく、どちらも 0xffff
    static constexpr uint16_t CAP_FREE_CLUSTERS = 0xffff, CAP_CLUSTERS = 0xffff, CAP_SECTORS = 64, CAP_BYTES = 512;
    static constexpr uint8_t MEDIA_BYTE = 0xf3;   // リモートドライブ
    static constexpr uint8_t DRIVE_STATUS = 0x42; // drvctrl の状態: 媒体あり (0x02)。読み出しだけなら書き込み禁止 (0x08) も
    static constexpr uint8_t DRIVE_WRITE_PROTECT = 0x08;
    static constexpr const char* VOLUME_LABEL = "HOSTFS";

    // FILES の 1 件
    struct FileInfo {
        uint8_t attr = 0;
        uint16_t time = 0, date = 0;
        uint32_t size = 0;
        char name[NAME_SIZE] = {}; // Shift_JIS、0 で終わる
    };
    // 開いたファイルの情報 (FCB に書く分)
    struct OpenInfo {
        uint8_t attr = 0;
        uint16_t time = 0, date = 0;
        uint32_t size = 0;
    };
    // 容量 (dskfre)
    struct DiskFree {
        uint16_t freeClusters = CAP_FREE_CLUSTERS, clusters = CAP_CLUSTERS, sectors = CAP_SECTORS, bytes = CAP_BYTES;
    };

    explicit HumanFs(HostFs* fs, bool readOnly = false);
    ~HumanFs();
    HumanFs(const HumanFs&) = delete;
    HumanFs& operator=(const HumanFs&) = delete;

    // 開いているファイルと続きの FILES をすべて捨てる (init と、ステートを読んだとき)
    void reset();

    bool readOnly() const { return readOnly_; }
    uint8_t driveStatus() const { return readOnly_ ? DRIVE_STATUS | DRIVE_WRITE_PROTECT : DRIVE_STATUS; }
    DiskFree diskFree();

    // namests は Human68k の namests (NAMESTS_SIZE バイト)
    int32_t checkDir(const uint8_t* namests);     // chdir。あれば 0
    int32_t getAttribute(const uint8_t* namests); // chmod で属性を読む。属性か、エラー
    // chmod で属性を変える。ホストに写すのは読み出し専用 (ATTR_READONLY) だけ。変えたあとの属性か、エラー
    int32_t setAttribute(const uint8_t* namests, uint8_t attr);
    int32_t makeDir(const uint8_t* namests);
    int32_t removeDir(const uint8_t* namests);
    int32_t remove(const uint8_t* namests); // ファイルを消す
    // 名前を変える。to のディレクトリが違えば、そこへ移す
    int32_t rename(const uint8_t* from, const uint8_t* to);
    // FILES。key は続きを見分ける値 (WindrvXM では FILBUF のアドレス)。見つかれば 0。なければ ERR_FILE_NOT_FOUND
    int32_t files(uint32_t key, uint8_t attr, const uint8_t* namests, FileInfo& out);
    // NFILES。終わりなら ERR_NO_MORE_FILES
    int32_t nfiles(uint32_t key, FileInfo& out);
    // 開く。key は FCB を見分ける値 (WindrvXM では FCB のアドレス)。mode は FCB のオープンモード (下位 2 ビットが 0 で
    // 読み出し、1 で書き込み、2 で読み書き。書き込みでも中身は残す)
    int32_t open(uint32_t key, const uint8_t* namests, uint8_t mode, OpenInfo& out);
    // 作って読み書きで開く。overwrite なら、あるファイルを空にする。でなければ、あるとき ERR_FILE_EXISTS。
    // attr に ATTR_READONLY があれば、閉じたあとに読み出し専用にする
    int32_t create(uint32_t key, const uint8_t* namests, uint8_t attr, bool overwrite, OpenInfo& out);
    int32_t close(uint32_t key);
    // pos から最大 len バイトを読む。読んだバイト数か、エラー
    int32_t read(uint32_t key, uint32_t pos, uint8_t* buf, uint32_t len);
    // pos から len バイトを書く。書いたバイト数か、エラー (空きが足りなければ、書けた分)。len が 0 なら pos で切り詰める
    // (Human68k の決まり)。どちらもファイルの長さ (info.size) を合わせる
    int32_t write(uint32_t key, uint32_t pos, const uint8_t* buf, uint32_t len);
    // 位置を決める。whence は 0 (先頭から)、1 (pos から)、2 (終わりから)。新しい位置か ERR_CANT_SEEK
    int32_t seek(uint32_t key, uint32_t pos, int whence, int32_t offset);
    // 日時 (date << 16 | time)
    int32_t fileDate(uint32_t key);
    // 日時を決める。0 かエラー。あとで書いても変わらないよう、閉じるときにもう一度決める
    int32_t setFileDate(uint32_t key, uint16_t date, uint16_t time);
    // 開いているファイルの長さ (書いたあと FCB に写す)。開いていなければ 0
    uint32_t fileSize(uint32_t key);

    // Human68k の日付と時刻
    static uint16_t humanDate(const HostFs::Time& t);
    static uint16_t humanTime(const HostFs::Time& t);
    static HostFs::Time hostTime(uint16_t date, uint16_t time);
    // ホストの名前 (UTF-8) を Human68k の名前 ("主部.拡張子"、Shift_JIS) に直す。見せない名前なら false。
    // base と ext には、主部と拡張子のバイト数を入れる。number が 0 以上なら、"@" と番号を入れる。truncated には、
    // 主部を切ったか (番号を入れる前の長さで) を入れる
    static bool toHumanName(const char* utf8, char out[NAME_SIZE], int& base, int& ext, int number = -1,
                            bool* truncated = nullptr);
    // ホストのボリュームラベル (UTF-8) を、FILES で返す名前 (Shift_JIS、21 バイトまで) に直す。何も残らなければ false
    static bool toVolumeLabel(const char* utf8, char out[NAME_SIZE]);
    // namests の名前 (主部と拡張子) から、新しく作るホストの名前 (UTF-8) を作る。Shift_JIS として正しくないか、
    // 使えない字 (ワイルドカードを含む) があるか、直した名前を toHumanName() で戻して同じ名前にならなければ false
    static bool toHostName(const uint8_t* namests, char* out, size_t size);

private:
    static constexpr int PATH_SIZE = 2048; // ホストのパス (UTF-8) の上限

    struct Search {
        bool used = false;
        uint32_t key = 0;
        uint32_t age = 0;    // 新しいほど大きい
        void* dir = nullptr; // HostFs のディレクトリ
        uint8_t attr = 0;
        char pattern[21] = {}; // 主部 18 + 拡張子 3 (空白で埋め、? はどの字にも当たる)
        int phase = 0;         // 0: ボリュームラベル、1: "."、2: ".."、3: ホストの項目
        int index = 0;         // 次に読むホストの項目の番号
        bool root = false;
        char path[PATH_SIZE] = {}; // ホストのディレクトリ
        HostFs::Time dirTime;
    };
    struct Open {
        bool used = false;
        uint32_t key = 0;
        void* file = nullptr;
        bool write = false;        // 書き込みができる
        bool timeSet = false;      // setFileDate() で日時を決めた (閉じるときにもう一度決める)
        bool makeReadOnly = false; // 閉じたあとに読み出し専用にする (create の属性)
        char path[PATH_SIZE] = {}; // ホストのパス
        OpenInfo info;
    };
    // 名前の要求の対象: ディレクトリのホストのパスと、namests の名前に当たる項目
    struct Target {
        char dir[PATH_SIZE];
        char pattern[21];
        bool found;
        HostFs::Entry entry; // found のとき
    };

    // namests のパス (0x09 区切り) をたどり、ホストのパスを out に入れる。なければ false
    bool resolveDir(const uint8_t* namests, char* out, size_t size);
    // dir の中で、名前が pattern (21 バイト) に当たる最初の項目を探す
    bool find(const char* dir, const char* pattern, HostFs::Entry& e);
    // dir の index 番目 (readDir() の順) の項目 hostName の Human68k の名前。切って同じ名前になるものがあれば番号を付ける
    bool entryName(const char* dir, int index, const char* hostName, char out[NAME_SIZE]);
    bool nextMatch(Search& s, FileInfo& out);
    void freeSearch(Search& s);
    Open* findOpen(uint32_t key);
    // 開いたファイルを key で表に入れる。同じ key で開いていたものは閉じる。空きがなければ nullptr
    Open* newOpen(uint32_t key);
    // namests のディレクトリをたどり、名前に当たる項目を探す (t.found)。ディレクトリがなければ ERR_DIR_NOT_FOUND
    int32_t lookup(const uint8_t* namests, Target& t);
    // t.dir の中のホストのパス。t.found なら見つけた項目、でなければ namests の名前から作る。作れなければ false
    bool targetPath(const Target& t, const uint8_t* namests, char* out, size_t size);
    static uint8_t attrOf(const HostFs::Entry& e);
    static int32_t hostError(int32_t err);
    void fillInfo(Open& o, const HostFs::Entry& e);

    HostFs* fs_;
    bool readOnly_;
    Search searches_[MAX_SEARCHES];
    Open opens_[MAX_OPEN];
    uint32_t age_ = 0;
    HostFs::Entry entry_; // 作業用 (大きいので持っておく)
    HostFs::Entry scan_;  // entryName() の作業用
    Target target_;       // 名前の要求の作業用
    Target target2_;      // rename の行き先
};

} // namespace x68k
