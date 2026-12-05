// ホストのフォルダを Human68k のドライブにする処理のテスト。
// - HumanFs (x68k/human_fs.h): メモリの上の作り物のフォルダ (FakeFs) で、名前の変換、FILES / NFILES、開く、読む、
//   位置を決める、作る、書く、消す、名前を変える、読み出しだけのドライブを調べる
// - Windrv (x68k/windrv.h): テスト用の IPL ROM の 68000 の命令から、WindrvXM.SYS と同じ手順で $E9F000 と $E9F001 を
//   読み書きし、要求ヘッダと FILBUF、FCB に書き戻された値を調べる。口をつながなければバスエラーのままなことも
#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include <string>
#include <vector>

#include "test_check.h"
#include "x68k/human_fs.h"
#include "x68k/machine.h"
#include "x68k/windrv.h"

namespace {

using x68k::HostFs;
using x68k::HumanFs;

// ---------------------------------------------------------------- 作り物のフォルダ

struct FakeFs : HostFs {
    struct Node {
        std::string path; // "SUB/a.txt" など
        bool dir;
        std::string data;
        Time t;
        bool readOnly = false;
    };
    struct Dir {
        std::string path;
        size_t next = 0;
    };
    // 開いたファイル (パスで持つ。nodes を足したり消したりしても使えるように)
    struct Handle {
        std::string path;
        bool write;
    };
    std::vector<Node> nodes;
    int openDirs = 0, openFiles = 0;
    int64_t freeLeft = -1; // 書ける残りのバイト数 (-1 は限りなし)
    bool hasDiskFree = false;
    uint64_t freeBytes = 0, totalBytes = 0;

    void add(const std::string& path, const std::string& data, int year = 2024) {
        Node n{path, false, data, Time()};
        n.t.year = year;
        n.t.month = 3;
        n.t.day = 15;
        n.t.hour = 12;
        n.t.minute = 34;
        n.t.second = 56;
        nodes.push_back(n);
    }
    void addDir(const std::string& path) {
        Node n{path, true, "", Time()};
        n.t.year = 2001;
        n.t.month = 2;
        n.t.day = 3;
        nodes.push_back(n);
    }
    static std::string parent(const std::string& p) {
        const size_t s = p.rfind('/');
        return s == std::string::npos ? "" : p.substr(0, s);
    }
    Node* lookup(const std::string& p) {
        for (Node& n : nodes)
            if (n.path == p) return &n;
        return nullptr;
    }
    bool parentIsDir(const std::string& p) {
        const std::string d = parent(p);
        if (d.empty()) return true;
        const Node* n = lookup(d);
        return n && n->dir;
    }

    void* openDir(const char* path) override {
        if (path[0]) {
            const Node* n = lookup(path);
            if (!n || !n->dir) return nullptr;
        }
        openDirs++;
        Dir* d = new Dir;
        d->path = path;
        return d;
    }
    bool readDir(void* dir, Entry& e) override {
        Dir* d = (Dir*)dir;
        while (d->next < nodes.size()) {
            const Node& n = nodes[d->next++];
            if (parent(n.path) != d->path) continue;
            const std::string name = n.path.substr(d->path.empty() ? 0 : d->path.size() + 1);
            snprintf(e.name, sizeof e.name, "%s", name.c_str());
            e.dir = n.dir;
            e.readOnly = n.readOnly;
            e.size = n.data.size();
            e.mtime = n.t;
            return true;
        }
        return false;
    }
    void closeDir(void* dir) override {
        openDirs--;
        delete (Dir*)dir;
    }
    bool stat(const char* path, Entry& e) override {
        if (!path[0]) {
            e.dir = true;
            e.readOnly = false;
            e.size = 0;
            e.mtime = Time();
            e.mtime.year = 1999;
            return true;
        }
        const Node* n = lookup(path);
        if (!n) return false;
        e.dir = n->dir;
        e.readOnly = n->readOnly;
        e.size = n->data.size();
        e.mtime = n->t;
        return true;
    }
    void* openFile(const char* path, bool write, int32_t* err) override {
        const Node* n = lookup(path);
        if (!n || n->dir) {
            *err = ERR_NOT_FOUND;
            return nullptr;
        }
        if (write && n->readOnly) {
            *err = ERR_DENIED;
            return nullptr;
        }
        openFiles++;
        return new Handle{path, write};
    }
    int32_t readFile(void* file, uint64_t pos, uint8_t* buf, uint32_t len) override {
        const Node* n = lookup(((Handle*)file)->path);
        if (!n) return -1;
        if (pos >= n->data.size()) return 0;
        const size_t k = n->data.size() - pos < len ? n->data.size() - pos : len;
        memcpy(buf, n->data.data() + pos, k);
        return (int32_t)k;
    }
    void closeFile(void* file) override {
        openFiles--;
        delete (Handle*)file;
    }
    std::string label; // 空ならボリュームラベルなし
    bool volumeLabel(char* out, int size) override {
        if (label.empty()) return false;
        snprintf(out, (size_t)size, "%s", label.c_str());
        return true;
    }
    bool diskFree(uint64_t& f, uint64_t& t) override {
        f = freeBytes;
        t = totalBytes;
        return hasDiskFree;
    }
    void* createFile(const char* path, bool overwrite, int32_t* err) override {
        if (Node* n = lookup(path)) {
            if (!overwrite) {
                *err = ERR_EXISTS;
                return nullptr;
            }
            n->data.clear();
        } else {
            if (!parentIsDir(path)) {
                *err = ERR_NOT_FOUND;
                return nullptr;
            }
            add(path, "", 2030);
        }
        openFiles++;
        return new Handle{path, true};
    }
    int32_t writeFile(void* file, uint64_t pos, const uint8_t* buf, uint32_t len) override {
        Handle* h = (Handle*)file;
        Node* n = lookup(h->path);
        if (!n || !h->write) return -1;
        if (freeLeft >= 0 && len > freeLeft) len = (uint32_t)freeLeft;
        if (freeLeft >= 0) freeLeft -= len;
        if (n->data.size() < pos + len) n->data.resize(pos + len, '\0');
        memcpy(&n->data[pos], buf, len);
        n->t = Time(); // 書くと、更新時刻は「いま」(ここでは 2030 年) になる
        n->t.year = 2030;
        return (int32_t)len;
    }
    bool truncateFile(void* file, uint64_t size) override {
        Node* n = lookup(((Handle*)file)->path);
        if (!n) return false;
        n->data.resize(size, '\0');
        return true;
    }
    bool setFileTime(void* file, const Time& t) override {
        Node* n = lookup(((Handle*)file)->path);
        if (!n) return false;
        n->t = t;
        return true;
    }
    int32_t removeFile(const char* path) override {
        for (size_t i = 0; i < nodes.size(); i++)
            if (nodes[i].path == path && !nodes[i].dir) {
                nodes.erase(nodes.begin() + (long)i);
                return 0;
            }
        return ERR_NOT_FOUND;
    }
    int32_t makeDir(const char* path) override {
        if (lookup(path)) return ERR_EXISTS;
        if (!parentIsDir(path)) return ERR_NOT_FOUND;
        addDir(path);
        return 0;
    }
    int32_t removeDir(const char* path) override {
        for (const Node& n : nodes)
            if (parent(n.path) == path) return ERR_NOT_EMPTY;
        for (size_t i = 0; i < nodes.size(); i++)
            if (nodes[i].path == path && nodes[i].dir) {
                nodes.erase(nodes.begin() + (long)i);
                return 0;
            }
        return ERR_NOT_FOUND;
    }
    int32_t renamePath(const char* from, const char* to) override {
        if (lookup(to)) return ERR_EXISTS;
        if (!lookup(from)) return ERR_NOT_FOUND;
        if (!parentIsDir(to)) return ERR_NOT_FOUND;
        const std::string a = from, prefix = a + "/";
        for (Node& n : nodes) {
            if (n.path == a) n.path = to;
            else if (n.path.compare(0, prefix.size(), prefix) == 0) n.path = std::string(to) + "/" + n.path.substr(prefix.size());
        }
        return 0;
    }
    int32_t setReadOnly(const char* path, bool readOnly) override {
        Node* n = lookup(path);
        if (!n) return ERR_NOT_FOUND;
        n->readOnly = readOnly;
        return 0;
    }
};

const char kSjisNihongo[] = "\x93\xfa\x96\x7b\x8c\xea.txt"; // 日本語.txt
const char kSjisHankaku[] = "\xca\xdd\xb6\xb8.TXT";         // ﾊﾝｶｸ.TXT
const char kSjisA[] = "\x83\x41.txt";                       // ア.txt (2 バイト目が 'A')
const char kSjisAbcd[] = "ABCD\x8c\x8e\x8e\x9f\x8f\x57\x8c\x76\x83\x63\x81\x5b\x83\x8b.pdf"; // ABCD月次集計ツール.pdf

void fillFolder(FakeFs& fs) {
    fs.add("readme.txt", "0123456789abcdef");
    fs.add("LongFileName123456.doc", "long");
    fs.add("toolongname12345678.txt", "first"); // 主部 19 バイト: 18 バイトで切る
    fs.add("toolongname12345679.txt", "second"); // 切ると上と同じ名前になる: @0 を付ける
    fs.add(".git", "x");                      // "." で始まる: 拡張子のない名前
    fs.add("a.b.c", "x");                     // "." が 2 つ: 主部 a.b、拡張子 c
    fs.add("space name.txt", "x");            // 空白: 見せない
    fs.add("emoji\xf0\x9f\x98\x80.txt", "x"); // 絵文字 (Shift_JIS にない): 見せない
    fs.add("ext.toolong", "x");               // 4 バイト以上のうしろは拡張子にしない: 主部 ext.toolong
    // ABCD月次集計ツール（ テスト用の名前）.pdf: 切って残る部分には空白も全角の括弧もない
    fs.add("ABCD\xe6\x9c\x88\xe6\xac\xa1\xe9\x9b\x86\xe8\xa8\x88\xe3\x83\x84\xe3\x83\xbc\xe3\x83\xab"
           "\xef\xbc\x88 \xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88\xe7\x94\xa8\xe3\x81\xae\xe5\x90\x8d\xe5\x89\x8d.pdf",
           "abcd");
    fs.add("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt", "nihongo"); // 日本語.txt
    fs.add("\xef\xbe\x8a\xef\xbe\x9d\xef\xbd\xb6\xef\xbd\xb8.TXT", "hankaku"); // ﾊﾝｶｸ.TXT
    fs.add("\xe3\x82\xa2.txt", "a");          // ア.txt
    fs.add("noext", "n", 2050);
    fs.addDir("SUB");
    fs.add("SUB/inner.bin", "inner data");
    fs.addDir("SUB/Deep");
    fs.add("SUB/Deep/x.x", "deep");
}

// namests を作る。path は "\tSUB\t" の形 (区切りは '\t')。name は主部 (18 バイトまで)、ext は拡張子。
// name が "*" なら、主部と拡張子をすべて ? にする (Human68k が * を広げた形)
std::vector<uint8_t> ns(const char* path, const char* name = "", const char* ext = "") {
    std::vector<uint8_t> v(HumanFs::NAMESTS_SIZE, 0);
    memcpy(&v[2], path, strlen(path));
    memset(&v[67], ' ', 8);
    memset(&v[75], ' ', 3);
    if (!strcmp(name, "*")) {
        memset(&v[67], '?', 8);
        memset(&v[78], '?', 10);
        memset(&v[75], '?', 3);
        return v;
    }
    const size_t n = strlen(name);
    for (size_t i = 0; i < n && i < 18; i++) v[i < 8 ? 67 + i : 78 + (i - 8)] = (uint8_t)name[i];
    memcpy(&v[75], ext, strlen(ext));
    return v;
}

// FILES / NFILES で返る名前を並べる
std::vector<std::string> list(HumanFs& h, const std::vector<uint8_t>& n, uint8_t attr, uint32_t key = 1) {
    std::vector<std::string> out;
    HumanFs::FileInfo f;
    int32_t r = h.files(key, attr, n.data(), f);
    while (r == 0) {
        out.push_back(f.name);
        r = h.nfiles(key, f);
    }
    CHECK_EQ(out.empty() ? r == HumanFs::ERR_FILE_NOT_FOUND : r == HumanFs::ERR_NO_MORE_FILES, 1);
    return out;
}

bool same(const std::vector<std::string>& a, std::initializer_list<const char*> b) {
    if (a.size() != b.size()) {
        printf("  got %zu names:", a.size());
        for (const std::string& s : a) printf(" [%s]", s.c_str());
        printf("\n");
        return false;
    }
    size_t i = 0;
    for (const char* s : b)
        if (a[i++] != s) {
            printf("  name %zu: got [%s], want [%s]\n", i - 1, a[i - 1].c_str(), s);
            return false;
        }
    return true;
}

void testNames() {
    printf("human fs: names\n");
    char out[HumanFs::NAME_SIZE];
    int base, ext;
    CHECK_EQ(HumanFs::toHumanName("readme.txt", out, base, ext), true);
    CHECK_EQ(base, 6);
    CHECK_EQ(ext, 3);
    CHECK_EQ(HumanFs::toHumanName("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt", out, base, ext), true);
    CHECK_EQ(strcmp(out, kSjisNihongo), 0);
    CHECK_EQ(base, 6);
    CHECK_EQ(HumanFs::toHumanName("\xef\xbe\x8a\xef\xbe\x9d\xef\xbd\xb6\xef\xbd\xb8.TXT", out, base, ext), true);
    CHECK_EQ(strcmp(out, kSjisHankaku), 0);
    CHECK_EQ(HumanFs::toHumanName("123456789012345678.abc", out, base, ext), true); // 18 + 3 ちょうど
    // 長い名前は主部を 18 バイトで切る
    bool truncated = false;
    CHECK_EQ(HumanFs::toHumanName("12345678901234567890", out, base, ext, -1, &truncated), true);
    CHECK_EQ(strcmp(out, "123456789012345678"), 0);
    CHECK_EQ(truncated, true);
    CHECK_EQ(HumanFs::toHumanName("readme.txt", out, base, ext, -1, &truncated), true);
    CHECK_EQ(truncated, false);
    // 4 バイト以上のうしろは拡張子にせず、主部の最後の "." から後ろとして残す (XM6 TypeG で見た形)
    CHECK_EQ(HumanFs::toHumanName("test_123456789123456789a.html", out, base, ext), true);
    CHECK_EQ(strcmp(out, "test_12345678.html"), 0);
    CHECK_EQ(base, 18);
    CHECK_EQ(ext, 0);
    CHECK_EQ(HumanFs::toHumanName("test_123456789123456789a.html", out, base, ext, 0), true);
    CHECK_EQ(strcmp(out, "test_123456@0.html"), 0);
    CHECK_EQ(HumanFs::toHumanName("test_123456789123456789c.tar.gz", out, base, ext), true);
    CHECK_EQ(strcmp(out, "test_123456789.tar.gz"), 0);
    CHECK_EQ(base, 18);
    CHECK_EQ(ext, 2);
    CHECK_EQ(HumanFs::toHumanName(".test_123456789123456789d.tar.gz", out, base, ext), true);
    CHECK_EQ(strcmp(out, ".test_12345678.tar.gz"), 0);
    CHECK_EQ(HumanFs::toHumanName(".test_123456789123456789e", out, base, ext), true);
    CHECK_EQ(strcmp(out, ".test_123456789123"), 0);
    // VTwentyOne.x の説明書の例: "." で区切った部分を後ろからまるごと残し、ベース名を削る
    CHECK_EQ(HumanFs::toHumanName("LongFileName.TXT", out, base, ext), true);
    CHECK_EQ(strcmp(out, "LongFileName.TXT"), 0);
    CHECK_EQ(HumanFs::toHumanName("ThisIsVeryLongFileName.TXT", out, base, ext), true);
    CHECK_EQ(strcmp(out, "ThisIsVeryLongFile.TXT"), 0);
    CHECK_EQ(HumanFs::toHumanName("This.Is.Very.Long.FileName.TXT", out, base, ext), true);
    CHECK_EQ(strcmp(out, "This.Long.FileName.TXT"), 0);
    CHECK_EQ(HumanFs::toHumanName("ThisIs.Very.Long.FileName.TXT", out, base, ext), true);
    CHECK_EQ(strcmp(out, "This.Long.FileName.TXT"), 0);
    CHECK_EQ(HumanFs::toHumanName("a.b.c.d.txt", out, base, ext), true); // 収まれば、そのまま
    CHECK_EQ(strcmp(out, "a.b.c.d.txt"), 0);
    CHECK_EQ(HumanFs::toHumanName("x.verylongextension12345", out, base, ext), true); // ベース名の 1 字目は残す
    CHECK_EQ(strcmp(out, "x.verylongextensio"), 0);
    CHECK_EQ(HumanFs::toHumanName("1234567890123456789.txt", out, base, ext, 36), true); // 番号は 36 進
    CHECK_EQ(strcmp(out, "123456789012345@10.txt"), 0);
    // 2 バイトの字は途中で切らない (17 バイト目から 2 バイトの字なら 17 バイトで切る)
    CHECK_EQ(HumanFs::toHumanName("12345678901234567\xe6\x97\xa5\xe6\x9c\xac.txt", out, base, ext), true);
    CHECK_EQ(strcmp(out, "12345678901234567.txt"), 0);
    CHECK_EQ(base, 17);
    CHECK_EQ(ext, 3);
    // "." で始まる名前と、"." をいくつも含む名前
    CHECK_EQ(HumanFs::toHumanName(".profile", out, base, ext), true);
    CHECK_EQ(base, 8);
    CHECK_EQ(ext, 0);
    CHECK_EQ(HumanFs::toHumanName(".gz", out, base, ext), true);
    CHECK_EQ(ext, 0);
    CHECK_EQ(HumanFs::toHumanName("a.tar.gz", out, base, ext), true);
    CHECK_EQ(base, 5);
    CHECK_EQ(ext, 2);
    // 切って捨てる部分の字は問わない。残す部分に使えない字があれば見せない
    CHECK_EQ(HumanFs::toHumanName("123456789012345678 \xf0\x9f\x98\x80.txt", out, base, ext), true);
    CHECK_EQ(strcmp(out, "123456789012345678.txt"), 0);
    CHECK_EQ(HumanFs::toHumanName("1234 \xf0\x9f\x98\x80.txt", out, base, ext), false);
    CHECK_EQ(HumanFs::toHumanName("name.", out, base, ext), false);
    CHECK_EQ(HumanFs::toHumanName("a.b..txt", out, base, ext), false); // 主部が "." で終わる
    // ボリュームラベル: 空白は残し、"." と使えない字は落とし、21 バイトで切る
    CHECK_EQ(HumanFs::toVolumeLabel("DATA", out), true);
    CHECK_EQ(strcmp(out, "DATA"), 0);
    CHECK_EQ(HumanFs::toVolumeLabel("Local Disk.v2\xf0\x9f\x98\x80", out), true);
    CHECK_EQ(strcmp(out, "Local Diskv2"), 0);
    CHECK_EQ(HumanFs::toVolumeLabel("1234567890123456789012345", out), true);
    CHECK_EQ(strcmp(out, "123456789012345678901"), 0);
    CHECK_EQ(HumanFs::toVolumeLabel("\xf0\x9f\x98\x80", out), false);
    CHECK_EQ(HumanFs::toHumanName("a*b", out, base, ext), false);
    CHECK_EQ(HumanFs::toHumanName("bad\xff", out, base, ext), false); // 正しくない UTF-8
    // 日付と時刻
    HostFs::Time t;
    t.year = 2024, t.month = 3, t.day = 15, t.hour = 12, t.minute = 34, t.second = 56;
    CHECK_EQ(HumanFs::humanDate(t), (44 << 9) | (3 << 5) | 15);
    CHECK_EQ(HumanFs::humanTime(t), (12 << 11) | (34 << 5) | 28);
    t.year = 1970;
    CHECK_EQ(HumanFs::humanDate(t), (1 << 5) | 1);
}

void testFiles() {
    printf("human fs: files / nfiles\n");
    FakeFs fs;
    fillFolder(fs);
    HumanFs h(&fs);
    // ルートの全部 (ボリュームラベルを含む属性)。見せない名前は出ない
    CHECK_EQ(same(list(h, ns("\t", "*"), 0x3f), {HumanFs::VOLUME_LABEL, "readme.txt", "LongFileName123456.doc",
                                                  "toolongname1234567.txt", "toolongname12345@0.txt", ".git", "a.b.c",
                                                  "ext.toolong", kSjisAbcd, kSjisNihongo, kSjisHankaku, kSjisA, "noext",
                                                  "SUB"}),
             true);
    // ファイルだけ (ディレクトリとボリュームラベルは出ない)
    CHECK_EQ(same(list(h, ns("\t", "*"), 0x20), {"readme.txt", "LongFileName123456.doc", "toolongname1234567.txt",
                                                 "toolongname12345@0.txt", ".git", "a.b.c", "ext.toolong", kSjisAbcd,
                                                 kSjisNihongo, kSjisHankaku, kSjisA, "noext"}),
             true);
    // *.TXT は大文字と小文字を区別しない
    std::vector<uint8_t> n = ns("\t", "*");
    memcpy(&n[75], "TXT", 3);
    CHECK_EQ(same(list(h, n, 0x30), {"readme.txt", "toolongname1234567.txt", "toolongname12345@0.txt", kSjisNihongo,
                                     kSjisHankaku, kSjisA}),
             true);
    // 切った名前で開ける。同じ名前になったものは、2 つ目に @0
    HumanFs::OpenInfo oi;
    CHECK_EQ(h.open(50, ns("\t", "toolongname1234567", "txt").data(), 0, oi), 0);
    CHECK_EQ(oi.size, 5); // "first"
    CHECK_EQ(h.close(50), 0);
    CHECK_EQ(h.open(50, ns("\t", "TOOLONGNAME12345@0", "TXT").data(), 0, oi), 0);
    CHECK_EQ(oi.size, 6); // "second"
    CHECK_EQ(h.close(50), 0);
    CHECK_EQ(h.open(50, ns("\t", "a.b", "c").data(), 0, oi), 0);
    CHECK_EQ(h.close(50), 0);
    CHECK_EQ(h.open(50, ns("\t", ".git").data(), 0, oi), 0);
    CHECK_EQ(h.close(50), 0);
    CHECK_EQ(h.open(50, ns("\t", "ext.toolong").data(), 0, oi), 0);
    CHECK_EQ(h.open(51, ns("\t", "ABCD\x8c\x8e\x8e\x9f\x8f\x57\x8c\x76\x83\x63\x81\x5b\x83\x8b", "pdf").data(), 0, oi), 0);
    CHECK_EQ(oi.size, 4); // "abcd"
    CHECK_EQ(h.close(50), 0);
    CHECK_EQ(h.close(51), 0);
    // ボリュームラベルは、ホストのドライブのラベル
    fs.label = "Data Disk";
    CHECK_EQ(same(list(h, ns("\t", "*"), 0x08), {"Data Disk"}), true);
    fs.label.clear();
    // ワイルドカードのない名前 (README.TXT)
    CHECK_EQ(same(list(h, ns("\t", "README", "TXT"), 0x20), {"readme.txt"}), true);
    // 2 バイト文字の 2 バイト目は、大文字と小文字を同じにしない (ア = 83 41 に 83 61 は当たらない)
    CHECK_EQ(same(list(h, ns("\t", "\x83\x61", "TXT"), 0x20), {}), true);
    CHECK_EQ(same(list(h, ns("\t", "\x83\x41", "TXT"), 0x20), {kSjisA}), true);
    // サブディレクトリ (小文字で書いてもよい)。"." と ".." が先に出る
    CHECK_EQ(same(list(h, ns("\tsub\t", "*"), 0x3f), {".", "..", "inner.bin", "Deep"}), true);
    CHECK_EQ(same(list(h, ns("\tSUB\tdeep\t", "*"), 0x20), {"x.x"}), true);
    // ないディレクトリ
    HumanFs::FileInfo f;
    CHECK_EQ(h.files(1, 0x20, ns("\tNONE\t", "*").data(), f), HumanFs::ERR_DIR_NOT_FOUND);
    // FILES の中身
    CHECK_EQ(h.files(7, 0x20, ns("\t", "README", "TXT").data(), f), 0);
    CHECK_EQ(f.attr, HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(f.size, 16);
    CHECK_EQ(f.date, (44 << 9) | (3 << 5) | 15);
    CHECK_EQ(f.time, (12 << 11) | (34 << 5) | 28);
    CHECK_EQ(h.nfiles(7, f), HumanFs::ERR_NO_MORE_FILES);
    CHECK_EQ(h.nfiles(7, f), HumanFs::ERR_NO_MORE_FILES); // 終わったあとも
    CHECK_EQ(h.files(1, 0x20, ns("\t", "*").data(), f), 0); // 途中でやめる
    CHECK_EQ(fs.openDirs, 1);
    // 同じ key で FILES をし直すと、前の続きは捨てる
    CHECK_EQ(h.files(1, 0x20, ns("\t", "*").data(), f), 0);
    CHECK_EQ(fs.openDirs, 1);
    // 続けられる数を超えると、いちばん古いものを捨てる
    for (uint32_t k = 100; k < 100 + HumanFs::MAX_SEARCHES + 5; k++) CHECK_EQ(h.files(k, 0x20, ns("\t", "*").data(), f), 0);
    CHECK_EQ(fs.openDirs, HumanFs::MAX_SEARCHES);
    CHECK_EQ(h.nfiles(1, f), HumanFs::ERR_NO_MORE_FILES); // 捨てられた
    h.reset();
    CHECK_EQ(fs.openDirs, 0);
}

void testOpenRead() {
    printf("human fs: open / read / seek / close\n");
    FakeFs fs;
    fillFolder(fs);
    HumanFs h(&fs);
    CHECK_EQ(h.checkDir(ns("\tSUB\t").data()), 0);
    CHECK_EQ(h.checkDir(ns("\tSUB\tDEEP\t").data()), 0);
    CHECK_EQ(h.checkDir(ns("\tNONE\t").data()), HumanFs::ERR_DIR_NOT_FOUND);
    CHECK_EQ(h.checkDir(ns("\treadme.txt\t").data()), HumanFs::ERR_DIR_NOT_FOUND); // ファイルはディレクトリではない
    CHECK_EQ(h.checkDir(ns("\tSUB\t..\t..\t").data()), 0);                         // 外には出ない
    CHECK_EQ(h.getAttribute(ns("\t", "SUB").data()), HumanFs::ATTR_DIR);
    CHECK_EQ(h.getAttribute(ns("\t", "README", "TXT").data()), HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(h.getAttribute(ns("\t", "NONE").data()), HumanFs::ERR_FILE_NOT_FOUND);

    HumanFs::OpenInfo o;
    CHECK_EQ(h.open(0x1000, ns("\t", "NONE", "TXT").data(), 0, o), HumanFs::ERR_FILE_NOT_FOUND);
    CHECK_EQ(h.open(0x1000, ns("\t", "SUB").data(), 0, o), HumanFs::ERR_FILE_NOT_FOUND);
    CHECK_EQ(h.open(0x1000, ns("\t", "README", "TXT").data(), 0, o), 0);
    CHECK_EQ(o.size, 16);
    CHECK_EQ(o.attr, HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(fs.openFiles, 1);
    uint8_t buf[32] = {};
    CHECK_EQ(h.read(0x1000, 0, buf, 4), 4);
    CHECK_EQ(memcmp(buf, "0123", 4), 0);
    CHECK_EQ(h.read(0x1000, 12, buf, 32), 4); // 終わりまで
    CHECK_EQ(memcmp(buf, "cdef", 4), 0);
    CHECK_EQ(h.read(0x1000, 16, buf, 32), 0);
    CHECK_EQ(h.seek(0x1000, 4, 1, 3), 7);
    CHECK_EQ(h.seek(0x1000, 4, 2, -3), 13);
    CHECK_EQ(h.seek(0x1000, 4, 0, 16), 16);
    CHECK_EQ(h.seek(0x1000, 4, 0, 17), HumanFs::ERR_CANT_SEEK);
    CHECK_EQ(h.seek(0x1000, 4, 1, -5), HumanFs::ERR_CANT_SEEK);
    CHECK_EQ(h.fileDate(0x1000), (int32_t)((uint32_t)((44 << 9) | (3 << 5) | 15) << 16 | ((12 << 11) | (34 << 5) | 28)));
    // 同じ FCB で開き直すと、前のファイルは閉じる
    CHECK_EQ(h.open(0x1000, ns("\tsub\t", "INNER", "BIN").data(), 0, o), 0);
    CHECK_EQ(fs.openFiles, 1);
    CHECK_EQ(h.read(0x1000, 0, buf, 32), 10);
    CHECK_EQ(memcmp(buf, "inner data", 10), 0);
    CHECK_EQ(h.open(0x2000, ns("\t", kSjisNihongo, "").data(), 0, o), HumanFs::ERR_FILE_NOT_FOUND); // "." を含めて渡さない
    CHECK_EQ(h.open(0x2000, ns("\t", "\x93\xfa\x96\x7b\x8c\xea", "TXT").data(), 0, o), 0);
    CHECK_EQ(h.read(0x2000, 0, buf, 32), 7);
    CHECK_EQ(memcmp(buf, "nihongo", 7), 0);
    CHECK_EQ(fs.openFiles, 2);
    CHECK_EQ(h.close(0x1000), 0);
    CHECK_EQ(h.close(0x1000), HumanFs::ERR_NOT_OPENED);
    CHECK_EQ(h.read(0x1000, 0, buf, 4), HumanFs::ERR_NOT_OPENED);
    CHECK_EQ(fs.openFiles, 1);
    h.reset();
    CHECK_EQ(fs.openFiles, 0);
    // 開ける数の上限
    for (uint32_t k = 0; k < HumanFs::MAX_OPEN; k++) CHECK_EQ(h.open(k, ns("\t", "NOEXT").data(), 0, o), 0);
    CHECK_EQ(h.open(HumanFs::MAX_OPEN, ns("\t", "NOEXT").data(), 0, o), HumanFs::ERR_TOO_MANY_OPEN);
    h.reset();
    CHECK_EQ(fs.openFiles, 0);
}

std::string dataOf(FakeFs& fs, const char* path) {
    const FakeFs::Node* n = fs.lookup(path);
    return n ? n->data : std::string("(none)");
}

void testWrite() {
    printf("human fs: create / write / truncate / filedate\n");
    FakeFs fs;
    fillFolder(fs);
    HumanFs h(&fs);
    CHECK_EQ(h.driveStatus() & HumanFs::DRIVE_WRITE_PROTECT, 0);
    HumanFs::OpenInfo o;
    // 作って書く
    CHECK_EQ(h.create(1, ns("\t", "NEW", "TXT").data(), HumanFs::ATTR_ARCHIVE, false, o), 0);
    CHECK_EQ(o.size, 0);
    CHECK_EQ(o.attr, HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(dataOf(fs, "NEW.TXT") == "", true);
    CHECK_EQ(h.write(1, 0, (const uint8_t*)"hello", 5), 5);
    CHECK_EQ(h.write(1, 5, (const uint8_t*)"!!", 2), 2);
    CHECK_EQ(h.fileSize(1), 7);
    CHECK_EQ(dataOf(fs, "NEW.TXT") == "hello!!", true);
    uint8_t buf[16] = {};
    CHECK_EQ(h.read(1, 0, buf, 16), 7);
    CHECK_EQ(memcmp(buf, "hello!!", 7), 0);
    CHECK_EQ(h.seek(1, 0, 2, 0), 7);
    // 長さ 0 で書くと、そこで切り詰める
    CHECK_EQ(h.write(1, 5, buf, 0), 0);
    CHECK_EQ(h.fileSize(1), 5);
    CHECK_EQ(dataOf(fs, "NEW.TXT") == "hello", true);
    // 日時を決めたあとに書いても、閉じると決めた日時になる
    const uint16_t date = (40 << 9) | (5 << 5) | 6, time = (7 << 11) | (8 << 5) | 5; // 2020-05-06 07:08:10
    CHECK_EQ(h.setFileDate(1, date, time), 0);
    CHECK_EQ(h.fileDate(1), (int32_t)((uint32_t)date << 16 | time));
    CHECK_EQ(h.write(1, 5, (const uint8_t*)"?", 1), 1);
    CHECK_EQ(fs.lookup("NEW.TXT")->t.year, 2030);
    CHECK_EQ(h.close(1), 0);
    CHECK_EQ(fs.lookup("NEW.TXT")->t.year, 2020);
    CHECK_EQ(fs.lookup("NEW.TXT")->t.second, 10);
    CHECK_EQ(fs.openFiles, 0);
    // あれば、上書きしない作り方は断る。上書きする作り方なら空にする
    CHECK_EQ(h.create(1, ns("\t", "new", "txt").data(), HumanFs::ATTR_ARCHIVE, false, o), HumanFs::ERR_FILE_EXISTS);
    CHECK_EQ(h.create(1, ns("\t", "new", "txt").data(), HumanFs::ATTR_ARCHIVE, true, o), 0);
    CHECK_EQ(dataOf(fs, "NEW.TXT") == "", true); // ホストの名前はそのまま
    CHECK_EQ(fs.lookup("new.txt") == nullptr, true);
    CHECK_EQ(h.close(1), 0);
    // 切って見せている名前で作ると、そのホストのファイルを上書きする
    CHECK_EQ(h.create(1, ns("\t", "toolongname1234567", "txt").data(), 0x20, true, o), 0);
    CHECK_EQ(h.write(1, 0, (const uint8_t*)"new", 3), 3);
    CHECK_EQ(h.close(1), 0);
    CHECK_EQ(dataOf(fs, "toolongname12345678.txt") == "new", true);
    // 書き込みで開いても、中身は残る。読み出しで開いたものには書けない
    CHECK_EQ(h.open(2, ns("\t", "README", "TXT").data(), 1, o), 0);
    CHECK_EQ(o.size, 16);
    CHECK_EQ(h.write(2, 2, (const uint8_t*)"XY", 2), 2);
    CHECK_EQ(h.close(2), 0);
    CHECK_EQ(dataOf(fs, "readme.txt") == "01XY456789abcdef", true);
    CHECK_EQ(h.open(2, ns("\t", "README", "TXT").data(), 2, o), 0);
    CHECK_EQ(h.write(2, 16, (const uint8_t*)"+", 1), 1);
    CHECK_EQ(h.close(2), 0);
    CHECK_EQ(dataOf(fs, "readme.txt") == "01XY456789abcdef+", true);
    CHECK_EQ(h.open(2, ns("\t", "README", "TXT").data(), 3, o), HumanFs::ERR_ILLEGAL_MODE);
    CHECK_EQ(h.open(2, ns("\t", "README", "TXT").data(), 0, o), 0);
    CHECK_EQ(h.write(2, 0, (const uint8_t*)"z", 1), HumanFs::ERR_ILLEGAL_MODE);
    CHECK_EQ(h.close(2), 0);
    // 日本語の名前で作る (ホストの名前は UTF-8)。サブディレクトリにも
    CHECK_EQ(h.create(3, ns("\t", "\x93\xfa\x96\x7b\x8c\xea\xb6\xc5", "txt").data(), 0x20, false, o), 0); // 日本語ｶﾅ.txt
    CHECK_EQ(h.close(3), 0);
    CHECK_EQ(fs.lookup("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xef\xbd\xb6\xef\xbe\x85.txt") != nullptr, true);
    CHECK_EQ(h.create(3, ns("\tSUB\t", "in", "sub").data(), 0x20, false, o), 0);
    CHECK_EQ(h.close(3), 0);
    CHECK_EQ(fs.lookup("SUB/in.sub") != nullptr, true);
    CHECK_EQ(h.create(3, ns("\tNONE\t", "x").data(), 0x20, false, o), HumanFs::ERR_DIR_NOT_FOUND);
    // 作れない名前
    CHECK_EQ(h.create(3, ns("\t", "a?b").data(), 0x20, false, o), HumanFs::ERR_BAD_NAME);   // ワイルドカード
    CHECK_EQ(h.create(3, ns("\t", "abc.").data(), 0x20, false, o), HumanFs::ERR_BAD_NAME);  // 主部が "." で終わる
    CHECK_EQ(h.create(3, ns("\t", "\x81\x40", "x").data(), 0x20, false, o), 0);             // 全角の空白は使える
    CHECK_EQ(h.close(3), 0);
    CHECK_EQ(h.create(3, ns("\t", "\x87\x40", "x").data(), 0x20, false, o), HumanFs::ERR_BAD_NAME); // 13 区の① (CGROM にない)
    CHECK_EQ(h.create(3, ns("\t", "SUB").data(), 0x20, true, o), HumanFs::ERR_CANT_ACCESS);         // ディレクトリ
    CHECK_EQ(h.create(3, ns("\t", "vol").data(), HumanFs::ATTR_VOLUME, false, o), HumanFs::ERR_CANT_ACCESS);
    CHECK_EQ(fs.openFiles, 0);
    // 空きがなければ、書けた分を返す
    CHECK_EQ(h.create(4, ns("\t", "FULL").data(), 0x20, false, o), 0);
    fs.freeLeft = 3;
    CHECK_EQ(h.write(4, 0, (const uint8_t*)"hello", 5), 3);
    CHECK_EQ(h.fileSize(4), 3);
    CHECK_EQ(h.close(4), 0);
    fs.freeLeft = -1;
    // 空きの大きさ (32KB のクラスタ。0xffff で頭打ち)
    HumanFs::DiskFree d = h.diskFree();
    CHECK_EQ(d.freeClusters, 0xffff);
    fs.hasDiskFree = true;
    fs.freeBytes = 100 * 32768 + 5;
    fs.totalBytes = 1000ull * 1000 * 1000 * 1000;
    d = h.diskFree();
    CHECK_EQ(d.freeClusters, 100);
    CHECK_EQ(d.clusters, 0xffff);
}

void testModify() {
    printf("human fs: attributes / delete / mkdir / rmdir / rename\n");
    FakeFs fs;
    fillFolder(fs);
    HumanFs h(&fs);
    HumanFs::OpenInfo o;
    // 読み出し専用で作ると、閉じたあとに読み出し専用になる
    CHECK_EQ(h.create(1, ns("\t", "RO", "TXT").data(), 0x21, false, o), 0);
    CHECK_EQ(o.attr, 0x21);
    CHECK_EQ(h.write(1, 0, (const uint8_t*)"ro", 2), 2); // 開いているあいだは書ける
    CHECK_EQ(fs.lookup("RO.TXT")->readOnly, false);
    CHECK_EQ(h.close(1), 0);
    CHECK_EQ(fs.lookup("RO.TXT")->readOnly, true);
    CHECK_EQ(h.getAttribute(ns("\t", "RO", "TXT").data()), 0x21);
    CHECK_EQ(same(list(h, ns("\t", "RO", "TXT"), 0x20), {"RO.TXT"}), true);
    CHECK_EQ(h.open(1, ns("\t", "RO", "TXT").data(), 1, o), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.create(1, ns("\t", "RO", "TXT").data(), 0x20, true, o), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.remove(ns("\t", "RO", "TXT").data()), HumanFs::ERR_WRITE_PROTECT);
    // chmod で戻す
    CHECK_EQ(h.setAttribute(ns("\t", "RO", "TXT").data(), 0x20), 0x20);
    CHECK_EQ(fs.lookup("RO.TXT")->readOnly, false);
    CHECK_EQ(h.setAttribute(ns("\t", "RO", "TXT").data(), 0x01), 0x21);
    CHECK_EQ(h.setAttribute(ns("\t", "RO", "TXT").data(), 0x20), 0x20);
    CHECK_EQ(h.setAttribute(ns("\t", "SUB").data(), 0x11), HumanFs::ATTR_DIR); // ディレクトリには写さない
    CHECK_EQ(h.setAttribute(ns("\t", "NONE").data(), 0x20), HumanFs::ERR_FILE_NOT_FOUND);
    CHECK_EQ(h.setAttribute(ns("\t", "RO", "TXT").data(), 0x28), HumanFs::ERR_CANT_ACCESS);
    // 消す
    CHECK_EQ(h.remove(ns("\t", "RO", "TXT").data()), 0);
    CHECK_EQ(fs.lookup("RO.TXT") == nullptr, true);
    CHECK_EQ(h.remove(ns("\t", "RO", "TXT").data()), HumanFs::ERR_FILE_NOT_FOUND);
    CHECK_EQ(h.remove(ns("\t", "SUB").data()), HumanFs::ERR_CANT_ACCESS);
    CHECK_EQ(h.remove(ns("\t", "TOOLONGNAME12345@0", "TXT").data()), 0); // 番号の付いた名前
    CHECK_EQ(fs.lookup("toolongname12345679.txt") == nullptr, true);
    CHECK_EQ(fs.lookup("toolongname12345678.txt") != nullptr, true);
    // ディレクトリを作る、消す
    CHECK_EQ(h.makeDir(ns("\t", "NEWDIR").data()), 0);
    CHECK_EQ(fs.lookup("NEWDIR") != nullptr && fs.lookup("NEWDIR")->dir, true);
    CHECK_EQ(h.makeDir(ns("\t", "newdir").data()), HumanFs::ERR_DIR_EXISTS);
    CHECK_EQ(h.makeDir(ns("\t", "README", "TXT").data()), HumanFs::ERR_FILE_EXISTS);
    CHECK_EQ(h.makeDir(ns("\tNONE\t", "X").data()), HumanFs::ERR_DIR_NOT_FOUND);
    CHECK_EQ(h.makeDir(ns("\tNEWDIR\t", "INNER").data()), 0);
    CHECK_EQ(h.removeDir(ns("\t", "NEWDIR").data()), HumanFs::ERR_DIR_NOT_EMPTY);
    CHECK_EQ(h.removeDir(ns("\tNEWDIR\t", "INNER").data()), 0);
    HumanFs::FileInfo f;
    CHECK_EQ(h.files(9, 0x10, ns("\tNEWDIR\t", "*").data(), f), 0); // FILES の途中でも消せる (続きは捨てる)
    CHECK_EQ(fs.openDirs, 1);
    CHECK_EQ(h.removeDir(ns("\t", "NEWDIR").data()), 0);
    CHECK_EQ(fs.openDirs, 0);
    CHECK_EQ(h.removeDir(ns("\t", "NEWDIR").data()), HumanFs::ERR_DIR_NOT_FOUND);
    CHECK_EQ(h.removeDir(ns("\t", "README", "TXT").data()), HumanFs::ERR_DIR_NOT_FOUND);
    // 名前を変える
    CHECK_EQ(h.rename(ns("\t", "NOEXT").data(), ns("\t", "renamed", "dat").data()), 0);
    CHECK_EQ(fs.lookup("noext") == nullptr && fs.lookup("renamed.dat") != nullptr, true);
    CHECK_EQ(h.rename(ns("\t", "RENAMED", "DAT").data(), ns("\t", "a.b", "c").data()), HumanFs::ERR_FILE_EXISTS);
    CHECK_EQ(h.rename(ns("\t", "RENAMED", "DAT").data(), ns("\t", "RENAMED", "DAT").data()), 0); // 大文字と小文字だけ
    CHECK_EQ(fs.lookup("RENAMED.DAT") != nullptr, true);
    CHECK_EQ(h.rename(ns("\t", "RENAMED", "DAT").data(), ns("\tSUB\t", "moved", "bin").data()), 0); // 別のディレクトリへ
    CHECK_EQ(dataOf(fs, "SUB/moved.bin") == "n", true);
    CHECK_EQ(h.rename(ns("\t", "NONE").data(), ns("\t", "X").data()), HumanFs::ERR_FILE_NOT_FOUND);
    CHECK_EQ(h.rename(ns("\t", "README", "TXT").data(), ns("\tNONE\t", "X").data()), HumanFs::ERR_DIR_NOT_FOUND);
    CHECK_EQ(h.rename(ns("\t", "README", "TXT").data(), ns("\t", "a*").data()), HumanFs::ERR_BAD_NAME);
    CHECK_EQ(h.rename(ns("\t", "SUB").data(), ns("\t", "SUB2").data()), 0); // ディレクトリも
    CHECK_EQ(dataOf(fs, "SUB2/Deep/x.x") == "deep", true);
    CHECK_EQ(same(list(h, ns("\tSUB2\t", "*"), 0x20), {"moved.bin", "inner.bin"}), true);
}

void testReadOnlyDrive() {
    printf("human fs: read-only drive\n");
    FakeFs fs;
    fillFolder(fs);
    HumanFs h(&fs, true);
    CHECK_EQ(h.driveStatus() & HumanFs::DRIVE_WRITE_PROTECT, HumanFs::DRIVE_WRITE_PROTECT);
    HumanFs::OpenInfo o;
    CHECK_EQ(h.open(1, ns("\t", "README", "TXT").data(), 1, o), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.open(1, ns("\t", "README", "TXT").data(), 2, o), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.create(1, ns("\t", "NEW").data(), 0x20, true, o), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.makeDir(ns("\t", "NEW").data()), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.removeDir(ns("\t", "SUB").data()), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.remove(ns("\t", "README", "TXT").data()), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.rename(ns("\t", "README", "TXT").data(), ns("\t", "X").data()), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.setAttribute(ns("\t", "README", "TXT").data(), 0x21), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.open(1, ns("\t", "README", "TXT").data(), 0, o), 0);
    CHECK_EQ(h.setFileDate(1, 0x1234, 0x5678), HumanFs::ERR_WRITE_PROTECT);
    CHECK_EQ(h.close(1), 0);
    CHECK_EQ(dataOf(fs, "readme.txt") == "0123456789abcdef", true);
}

void testHostName() {
    printf("human fs: host names for new files\n");
    char out[HostFs::NAME_BUF];
    CHECK_EQ(HumanFs::toHostName(ns("\t", "readme", "txt").data(), out, sizeof out), true);
    CHECK_EQ(strcmp(out, "readme.txt"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "123456789012345678", "abc").data(), out, sizeof out), true);
    CHECK_EQ(strcmp(out, "123456789012345678.abc"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "a.tar", "gz").data(), out, sizeof out), true); // TwentyOne.x の名前
    CHECK_EQ(strcmp(out, "a.tar.gz"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", ".git").data(), out, sizeof out), true);
    CHECK_EQ(strcmp(out, ".git"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "\x83\x41").data(), out, sizeof out), true); // ア
    CHECK_EQ(strcmp(out, "\xe3\x82\xa2"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "\x81\x60").data(), out, sizeof out), true); // 〜 は cp932 (Windows) と同じ U+FF5E
    CHECK_EQ(strcmp(out, "\xef\xbd\x9e"), 0);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "").data(), out, sizeof out), false);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "a b").data(), out, sizeof out), false);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "a:b").data(), out, sizeof out), false);
    CHECK_EQ(HumanFs::toHostName(ns("\t", "x\x83").data(), out, sizeof out), false); // 2 バイト目がない
    CHECK_EQ(HumanFs::toHostName(ns("\t", "ab", ".").data(), out, sizeof out), false);
    // 日付と時刻をホストの形に
    const HostFs::Time t = HumanFs::hostTime((44 << 9) | (3 << 5) | 15, (12 << 11) | (34 << 5) | 28);
    CHECK_EQ(t.year, 2024);
    CHECK_EQ(t.month, 3);
    CHECK_EQ(t.day, 15);
    CHECK_EQ(t.hour, 12);
    CHECK_EQ(t.minute, 34);
    CHECK_EQ(t.second, 56);
}

// ---------------------------------------------------------------- 68000 から $E9F000 と $E9F001 を読み書きする

struct Rom {
    uint8_t b[x68k::Machine::IPL_SIZE];
    uint32_t pos = 0x100;
    Rom() {
        memset(b, 0xff, sizeof b);
        put32(0x10000, 0x00002000);
        put32(0x10004, 0x00fe0100);
        put16(0x0f00, 0x7e01); // バスエラー: moveq #1,d7
        put16(0x0f02, 0x60fe);
        code({0x21fc, 0x00fe, 0x0f00, 0x0008}); // move.l #$fe0f00,$8.w
    }
    void put16(uint32_t o, uint16_t v) {
        b[o] = (uint8_t)(v >> 8);
        b[o + 1] = (uint8_t)v;
    }
    void put32(uint32_t o, uint32_t v) {
        put16(o, (uint16_t)(v >> 16));
        put16(o + 2, (uint16_t)v);
    }
    void code(std::initializer_list<uint16_t> words) {
        for (uint16_t w : words) {
            put16(pos, w);
            pos += 2;
        }
    }
};

void poke8(x68k::Machine& m, uint32_t a, uint8_t v) { m.mainRam()[a] = v; }
void poke32(x68k::Machine& m, uint32_t a, uint32_t v) {
    for (int i = 0; i < 4; i++) m.mainRam()[a + (uint32_t)i] = (uint8_t)(v >> (24 - 8 * i));
}
uint32_t peek32(x68k::Machine& m, uint32_t a) {
    const uint8_t* p = m.mainRam() + a;
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
uint16_t peek16(x68k::Machine& m, uint32_t a) { return (uint16_t)(m.mainRam()[a] << 8 | m.mainRam()[a + 1]); }
void pokeNs(x68k::Machine& m, uint32_t a, const std::vector<uint8_t>& n) { memcpy(m.mainRam() + a, n.data(), n.size()); }

// 要求ヘッダを置く (REQ: +2 コマンド、+$0D 属性、+$0E アドレス、+$12 引数、+$16 FCB)
void request(x68k::Machine& m, uint32_t req, uint8_t cmd, uint8_t attr, uint32_t addr, uint32_t arg, uint32_t fcb) {
    memset(m.mainRam() + req, 0, 26);
    m.mainRam()[req] = 26;
    poke8(m, req + 2, cmd);
    poke8(m, req + 0x0d, attr);
    poke32(m, req + 0x0e, addr);
    poke32(m, req + 0x12, arg);
    poke32(m, req + 0x16, fcb);
}

void testWindrvFrom68000(int cpu) {
    printf("windrv: driven by %d code at $E9F000 / $E9F001\n", cpu);
    x68k::Config config;
    if (cpu != 68000) {
        if (!x68k::Config::has020()) return;
        config.setCpu(cpu);
    }
    Rom rom;
    rom.code({
        0x1239, 0x00e9, 0xf000, // move.b $e9f000,d1     ('Y')
        0x4bf9, 0x0000, 0x3000, // lea $3000,a5          (chdir の要求ヘッダ)
        0x203c, 0x1234, 0x5678, // move.l #$12345678,d0
        0x102d, 0x0002,         // move.b 2(a5),d0       (互換の手順: D0.B = コマンド)
        0x13c0, 0x00e9, 0xf000, // move.b d0,$e9f000
        0x2400,                 // move.l d0,d2          (D0.W はデバイスのエラー = 0)
        0x4bf9, 0x0000, 0x3200, // lea $3200,a5          (files の要求ヘッダ)
        0x70ff,                 // moveq #-1,d0
        0x51f9, 0x00e9, 0xf001, // sf.b $e9f001          (Execute)
        0x2600,                 // move.l d0,d3          (ハンドル = 0)
        0x1839, 0x00e9, 0xf001, // move.b $e9f001,d4     (Status: 0 でない)
        0x50f9, 0x00e9, 0xf001, // st.b $e9f001          (Release)
        0x7c01, 0x60fe,         // moveq #1,d6; bra.s *
    });
    FakeFs fs;
    fillFolder(fs);
    x68k::Machine m(config);
    x68k::Windrv w(m, &fs);
    m.setWindrv(&w);
    m.setIplRom(rom.b, sizeof rom.b);
    m.powerOn();
    request(m, 0x3000, 0x41, 0, 0x3100, 0xffffffff, 0);
    pokeNs(m, 0x3100, ns("\tsub\t"));
    request(m, 0x3200, 0x47, 0x20, 0x3300, 0x3400, 0);
    pokeNs(m, 0x3300, ns("\t", "README", "TXT"));
    m.run(cpu == 68000 ? 20000 : 200000);
    m68k::Registers r;
    m.getRegisters(r);
    CHECK_EQ(r.d[6], 1);
    CHECK_EQ(r.d[7] & 0xff, 0); // バスエラーにならない
    CHECK_EQ(r.d[1] & 0xff, 'Y');
    CHECK_EQ(r.d[2], 0x12340000);
    CHECK_EQ(peek32(m, 0x3012), 0); // chdir できた
    CHECK_EQ(r.d[3], 0);
    CHECK_EQ(r.d[4] & 0xff, 1);
    CHECK_EQ(peek32(m, 0x3212), 0); // files で見つかった
    CHECK_EQ(m.mainRam()[0x3400 + 21], HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(peek32(m, 0x3400 + 26), 16);
    CHECK_EQ(strcmp((const char*)m.mainRam() + 0x3400 + 30, "readme.txt"), 0);
}

void testWindrvAbsent() {
    printf("windrv: bus error when not connected\n");
    Rom rom;
    rom.code({0x1239, 0x00e9, 0xf000, 0x7c01, 0x60fe}); // move.b $e9f000,d1; moveq #1,d6; bra.s *
    x68k::Machine m;
    m.setIplRom(rom.b, sizeof rom.b);
    m.powerOn();
    m.run(20000);
    m68k::Registers r;
    m.getRegisters(r);
    CHECK_EQ(r.d[7] & 0xff, 1);
    CHECK_EQ(r.d[6] & 0xff, 0);
}

// CPU を動かさずに、A5 を決めて $E9F000 に書き、要求ごとの結果を調べる
void testWindrvRequests() {
    printf("windrv: requests\n");
    FakeFs fs;
    fillFolder(fs);
    x68k::Machine m;
    x68k::Windrv w(m, &fs);
    m.setWindrv(&w);
    m.powerOn();
    const uint32_t REQ = 0x3000, NS = 0x3100, FCB = 0x3200, BUF = 0x4000, FILBUF = 0x3300;
    auto exec = [&](uint8_t cmd, uint8_t attr, uint32_t addr, uint32_t arg, uint32_t fcb) {
        request(m, REQ, cmd, attr, addr, arg, fcb);
        m.setCpuReg(13, REQ);
        m.write8(0xe9f000, cmd, m68k::FC_SUPER_DATA);
        return (int32_t)peek32(m, REQ + 0x12);
    };
    // init: ユニット数 1
    poke8(m, REQ + 0x0d, 0xff);
    CHECK_EQ(exec(0x40, 0xff, 0, 0, 0), 0);
    CHECK_EQ(m.mainRam()[REQ + 0x0d], 1);
    // files / nfiles
    pokeNs(m, NS, ns("\tSUB\t", "*"));
    CHECK_EQ(exec(0x47, 0x30, NS, FILBUF, 0), 0);
    CHECK_EQ(strcmp((const char*)m.mainRam() + FILBUF + 30, "."), 0);
    CHECK_EQ(m.mainRam()[FILBUF + 21], HumanFs::ATTR_DIR);
    CHECK_EQ(peek16(m, FILBUF + 24), (21 << 9) | (2 << 5) | 3); // SUB の日付 (2001-02-03)
    CHECK_EQ(exec(0x48, 0, 0, FILBUF, 0), 0);
    CHECK_EQ(strcmp((const char*)m.mainRam() + FILBUF + 30, ".."), 0);
    CHECK_EQ(exec(0x48, 0, 0, FILBUF, 0), 0);
    CHECK_EQ(strcmp((const char*)m.mainRam() + FILBUF + 30, "inner.bin"), 0);
    CHECK_EQ(peek32(m, FILBUF + 26), 10);
    CHECK_EQ(exec(0x48, 0, 0, FILBUF, 0), 0);
    CHECK_EQ(exec(0x48, 0, 0, FILBUF, 0), HumanFs::ERR_NO_MORE_FILES);
    // open / read / seek / filedate / close
    memset(m.mainRam() + FCB, 0xaa, 96);
    poke8(m, FCB + 14, 0); // 読み出し
    pokeNs(m, NS, ns("\t", "README", "TXT"));
    CHECK_EQ(exec(0x4a, 0, NS, 0, FCB), 0);
    CHECK_EQ(peek32(m, FCB + 6), 0);
    CHECK_EQ(peek32(m, FCB + 64), 16);
    CHECK_EQ(m.mainRam()[FCB + 47], HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(peek16(m, FCB + 60), (44 << 9) | (3 << 5) | 15);
    memset(m.mainRam() + BUF, 0, 32);
    CHECK_EQ(exec(0x4c, 0, BUF, 10, FCB), 10);
    CHECK_EQ(memcmp(m.mainRam() + BUF, "0123456789", 10), 0);
    CHECK_EQ(peek32(m, FCB + 6), 10);
    CHECK_EQ(exec(0x4c, 0, BUF, 100, FCB), 6); // 終わりまで
    CHECK_EQ(memcmp(m.mainRam() + BUF, "abcdef", 6), 0);
    CHECK_EQ(peek32(m, FCB + 6), 16);
    CHECK_EQ(exec(0x4e, 0, 0, 2, FCB), 2); // 先頭から 2
    CHECK_EQ(peek32(m, FCB + 6), 2);
    CHECK_EQ(exec(0x4e, 2, 0, 0xfffffffc, FCB), 12); // 終わりから -4
    CHECK_EQ(exec(0x4e, 1, 0, 100, FCB), HumanFs::ERR_CANT_SEEK);
    CHECK_EQ(peek32(m, FCB + 6), 12);
    CHECK_EQ(exec(0x4c, 0, BUF, 2, FCB), 2);
    CHECK_EQ(memcmp(m.mainRam() + BUF, "cd", 2), 0);
    CHECK_EQ((uint32_t)exec(0x4f, 0, 0, 0, FCB) >> 16, (44u << 9) | (3 << 5) | 15);
    CHECK_EQ(exec(0x4b, 0, 0, 0, FCB), 0);
    CHECK_EQ(exec(0x4c, 0, BUF, 2, FCB), HumanFs::ERR_NOT_OPENED);
    CHECK_EQ(fs.openFiles, 0);
    // 4KB を超える読み出し (作業用のバッファで分けて写す)
    std::string big(10000, 0);
    for (size_t i = 0; i < big.size(); i++) big[i] = (char)(i * 7);
    fs.add("big.dat", big);
    pokeNs(m, NS, ns("\t", "BIG", "DAT"));
    CHECK_EQ(exec(0x4a, 0, NS, 0, FCB), 0);
    CHECK_EQ(exec(0x4c, 0, 0x10000, 10000, FCB), 10000);
    CHECK_EQ(memcmp(m.mainRam() + 0x10000, big.data(), 10000), 0);
    CHECK_EQ(exec(0x4b, 0, 0, 0, FCB), 0);
    // chmod: 読む、変える
    pokeNs(m, NS, ns("\t", "SUB"));
    CHECK_EQ(exec(0x46, 0xff, NS, 0, 0), HumanFs::ATTR_DIR);
    pokeNs(m, NS, ns("\t", "BIG", "DAT"));
    CHECK_EQ(exec(0x46, 0x21, NS, 0, 0), 0x21);
    CHECK_EQ(fs.lookup("big.dat")->readOnly, true);
    CHECK_EQ(exec(0x46, 0x20, NS, 0, 0), 0x20);
    // create (arg = 0: あれば断る) / write / filedate / close
    pokeNs(m, NS, ns("\t", "OUT", "BIN"));
    memset(m.mainRam() + FCB, 0xaa, 96);
    CHECK_EQ(exec(0x49, 0x20, NS, 0, FCB), 0);
    CHECK_EQ(peek32(m, FCB + 6), 0);
    CHECK_EQ(peek32(m, FCB + 64), 0);
    CHECK_EQ(m.mainRam()[FCB + 47], HumanFs::ATTR_ARCHIVE);
    CHECK_EQ(exec(0x4d, 0, 0x10000, 10000, FCB), 10000); // 4KB を超える書き込み
    CHECK_EQ(peek32(m, FCB + 6), 10000);
    CHECK_EQ(peek32(m, FCB + 64), 10000);
    CHECK_EQ(dataOf(fs, "OUT.BIN") == big, true);
    poke32(m, FCB + 6, 100);
    CHECK_EQ(exec(0x4d, 0, 0x10000, 0, FCB), 0); // 長さ 0: 切り詰める
    CHECK_EQ(peek32(m, FCB + 64), 100);
    CHECK_EQ(dataOf(fs, "OUT.BIN").size(), 100);
    CHECK_EQ(exec(0x4f, 0, 0, (uint32_t)((40 << 9) | (5 << 5) | 6) << 16 | 0x1234, FCB), 0);
    CHECK_EQ((uint32_t)exec(0x4f, 0, 0, 0, FCB), (uint32_t)((40 << 9) | (5 << 5) | 6) << 16 | 0x1234);
    CHECK_EQ(exec(0x4b, 0, 0, 0, FCB), 0);
    CHECK_EQ(fs.lookup("OUT.BIN")->t.year, 2020);
    CHECK_EQ(exec(0x49, 0x20, NS, 0, FCB), HumanFs::ERR_FILE_EXISTS);
    CHECK_EQ(exec(0x49, 0x20, NS, 1, FCB), 0); // arg != 0: 空にして作る
    CHECK_EQ(exec(0x4b, 0, 0, 0, FCB), 0);
    CHECK_EQ(dataOf(fs, "OUT.BIN") == "", true);
    // rename (arg = 新しい名前の namests)
    pokeNs(m, NS + 0x100, ns("\tSUB\t", "MOVED", "BIN"));
    CHECK_EQ(exec(0x44, 0, NS, NS + 0x100, 0), 0);
    CHECK_EQ(fs.lookup("SUB/MOVED.BIN") != nullptr, true);
    // mkdir / rmdir / delete
    pokeNs(m, NS, ns("\t", "D"));
    CHECK_EQ(exec(0x42, 0, NS, 0, 0), 0);
    CHECK_EQ(exec(0x42, 0, NS, 0, 0), HumanFs::ERR_DIR_EXISTS);
    CHECK_EQ(exec(0x43, 0, NS, 0, 0), 0);
    pokeNs(m, NS, ns("\tSUB\t", "MOVED", "BIN"));
    CHECK_EQ(exec(0x45, 0, NS, 0, 0), 0);
    CHECK_EQ(fs.lookup("SUB/MOVED.BIN") == nullptr, true);
    CHECK_EQ(exec(0x54, 0, NS, 0, 0), HumanFs::ERR_INVALID_FUNC); // diskwrt (セクタはない)
    CHECK_EQ(fs.openFiles, 0);
    // dskfre、drvctrl、getdpb
    CHECK_EQ(exec(0x50, 0, BUF, 0, 0), (int32_t)(0xffffu * 64 * 512));
    CHECK_EQ(peek16(m, BUF), 0xffff);
    CHECK_EQ(peek16(m, BUF + 4), 64);
    CHECK_EQ(peek16(m, BUF + 6), 512);
    CHECK_EQ(exec(0x51, 0, 0, 0, 0), 0);
    CHECK_EQ(m.mainRam()[REQ + 0x0d], HumanFs::DRIVE_STATUS);
    CHECK_EQ(exec(0x52, 0, BUF, 0, 0), 0);
    CHECK_EQ(peek16(m, BUF), 512);
    // WindrvXM の手順の Execute でも同じに動く。D0 は 0 になる
    pokeNs(m, NS, ns("\tSUB\t"));
    request(m, REQ, 0x41, 0, NS, 0xffffffff, 0);
    m.setCpuReg(13, REQ);
    m.setCpuReg(0, 0xffffffff);
    poke8(m, REQ + 3, 0x7c); // 前の値が残っていても、エラーの欄は 0 にする (ドライバはここを書かない)
    poke8(m, REQ + 4, 0x12);
    m.write8(0xe9f001, 0x00, m68k::FC_SUPER_DATA);
    CHECK_EQ(peek32(m, REQ + 0x12), 0);
    CHECK_EQ(m.mainRam()[REQ + 3], 0);
    CHECK_EQ(m.mainRam()[REQ + 4], 0);
    CHECK_EQ(m.cpuReg(0), 0);
    CHECK_EQ(m.read8(0xe9f001, m68k::FC_SUPER_DATA), 1);
    // ステートを読むと、開いていたファイルを捨てる
    pokeNs(m, NS, ns("\t", "README", "TXT"));
    poke8(m, FCB + 14, 0);
    CHECK_EQ(exec(0x4a, 0, NS, 0, FCB), 0);
    CHECK_EQ(fs.openFiles, 1);
    w.reset();
    CHECK_EQ(fs.openFiles, 0);
}

} // namespace

int main() {
    testNames();
    testFiles();
    testOpenRead();
    testWrite();
    testModify();
    testReadOnlyDrive();
    testHostName();
    testWindrvFrom68000(68000);
    testWindrvFrom68000(68030);
    testWindrvAbsent();
    testWindrvRequests();
    return finish();
}
