// ホスト版のファイルの道具 (host/host_file.h) の単体テスト。いまのディレクトリに作業用のファイルを作る。
// 引数にディレクトリを渡すと、そこで試す (link() のないファイルシステムを確かめるとき)
#include <stdio.h>
#include <string.h>

#include <string>

#include "host_file.h"
#include "test_check.h"

#ifndef _WIN32
#include <signal.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace {

using host::MoveNew;

void put(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    CHECK_EQ(f != nullptr, 1);
    if (!f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}
// 読めなければ "(none)"
std::string get(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "(none)";
    std::string s;
    char buf[1000];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
    fclose(f);
    return s;
}

void testMoveNew(const std::string& base, bool withoutLink) {
    host::MoveNewTest noLink;
    noLink.noLink = withoutLink;
    const std::string from = base + "from", to = base + "to", missing = base + "missing";
    std::string big; // 写すときの 1 回分より大きい中身
    for (int i = 0; i < 3000; i++) big += "line\r\n";
    remove(from.c_str()), remove(to.c_str()), remove(missing.c_str());
    CHECK_EQ(host::nameTaken(to.c_str()), 0);
    put(from, big);
    CHECK_EQ(host::moveNew(from.c_str(), to.c_str(), noLink), MoveNew::OK);
    CHECK_EQ(get(to) == big, 1);
    CHECK_EQ(host::nameTaken(from.c_str()), 0);
    CHECK_EQ(host::nameTaken(to.c_str()), 1);
    // もうあれば、どちらも変えない
    put(from, "new");
    CHECK_EQ(host::moveNew(from.c_str(), to.c_str(), noLink), MoveNew::EXISTS);
    CHECK_EQ(get(to) == big, 1);
    CHECK_EQ(get(from) == "new", 1);
    remove(to.c_str());
    // 元がなければ失敗し、何も作らない
    CHECK_EQ(host::moveNew(missing.c_str(), to.c_str(), noLink), MoveNew::FAILED);
    CHECK_EQ(host::nameTaken(to.c_str()), 0);
#ifndef _WIN32
    // リンク先のないシンボリックリンクも、あるとみなす (シンボリックリンクのないファイルシステムでは試さない)
    if (symlink("missing-target", to.c_str()) == 0) {
        CHECK_EQ(host::nameTaken(to.c_str()), 1);
        CHECK_EQ(host::moveNew(from.c_str(), to.c_str(), noLink), MoveNew::EXISTS);
        char target[64] = "";
        CHECK_EQ(readlink(to.c_str(), target, sizeof target - 1), (ssize_t)strlen("missing-target"));
        CHECK_EQ(host::nameTaken((base + "missing-target").c_str()), 0);
        CHECK_EQ(get(from) == "new", 1);
    }
#endif
    remove(from.c_str()), remove(to.c_str());
}

#ifndef _WIN32
// 写す途中で書けなくなったとき (ファイルの大きさの上限で、本当に失敗させる)。when の時に、ほかのプログラムが to を置き換える
// (when が 2 なら消す、-1 なら何もしない)
std::string undoTo, undoOther;
int undoWhen;
void replaceAt(int step) {
    struct rlimit r;
    getrlimit(RLIMIT_FSIZE, &r);
    r.rlim_cur = r.rlim_max;
    setrlimit(RLIMIT_FSIZE, &r);
    if (step == 0 && undoWhen == 2) remove(undoTo.c_str());
    if (step != undoWhen) return;
    put(undoOther, "other");
    CHECK_EQ(rename(undoOther.c_str(), undoTo.c_str()), 0);
}
void testCopyFails(const std::string& base) {
    const std::string from = base + "from", to = base + "to", aside = from + ".undo", big(10000, 'x');
    undoTo = to, undoOther = base + "other";
    signal(SIGXFSZ, SIG_IGN);
    const auto run = [&](int when) {
        remove(to.c_str()), remove(aside.c_str());
        put(from, big);
        undoWhen = when;
        host::MoveNewTest test;
        test.noLink = true;
        test.atUndo = replaceAt;
        struct rlimit old, r;
        getrlimit(RLIMIT_FSIZE, &old);
        r = old;
        r.rlim_cur = 5000;
        setrlimit(RLIMIT_FSIZE, &r);
        const MoveNew got = host::moveNew(from.c_str(), to.c_str(), test);
        setrlimit(RLIMIT_FSIZE, &old);
        CHECK_EQ(get(from) == big, 1); // 元はいつも残る
        return got;
    };
    // 書きかけの to は消す
    CHECK_EQ(run(-1), MoveNew::FAILED);
    CHECK_EQ(host::nameTaken(to.c_str()), 0);
    CHECK_EQ(host::nameTaken(aside.c_str()), 0);
    // 確かめる前に消えていた
    CHECK_EQ(run(2), MoveNew::FAILED);
    CHECK_EQ(host::nameTaken(aside.c_str()), 0);
    // 確かめる前に置き換わっていたら、触らない
    CHECK_EQ(run(0), MoveNew::EXISTS);
    CHECK_EQ(get(to) == "other", 1);
    CHECK_EQ(host::nameTaken(aside.c_str()), 0);
    // 確かめたあとに置き換わっても、中身は消さない (別の名前で残して知らせる)
    CHECK_EQ(run(1), MoveNew::LEFT);
    CHECK_EQ(get(aside) == "other", 1);
    remove(from.c_str()), remove(to.c_str()), remove(aside.c_str());
}
// link() が EEXIST を返しても、to が from そのものなら、できている
void testAlreadyLinked(const std::string& base) {
    const std::string from = base + "from", to = base + "to";
    put(from, "new");
    if (link(from.c_str(), to.c_str()) == 0) { // link() のないファイルシステムでは試さない
        CHECK_EQ(host::moveNew(from.c_str(), to.c_str()), MoveNew::OK);
        CHECK_EQ(get(to) == "new", 1);
        CHECK_EQ(host::nameTaken(from.c_str()), 0);
    }
    remove(from.c_str()), remove(to.c_str());
}
#endif

} // namespace

int main(int argc, char** argv) {
    const std::string base = std::string(argc > 1 ? argv[1] : ".") + "/host_file_test_";
    testMoveNew(base, false);
    testMoveNew(base, true);
#ifndef _WIN32
    testCopyFails(base);
    testAlreadyLinked(base);
#endif
    return finish();
}
