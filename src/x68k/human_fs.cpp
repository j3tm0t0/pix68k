#include "x68k/human_fs.h"

#include <string.h>

#include "platform/jis_table.h"

namespace x68k {

namespace {

constexpr uint8_t TAB = 0x09; // namests のパスの区切り

bool sjisLead(uint8_t c) { return (c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc); }

// Unicode (BMP) から JIS X 0208 の区点を引く表。初めて使うときに platform/jis_table.h から作る (128KB)。
// 確保できなければ、表を端から探す
uint16_t* gUnicodeToJis = nullptr;
bool gUnicodeToJisTried = false;

uint16_t jisAt(int r, int c) {
    const int row = r < 8 ? 0x21 + r : 0x30 + (r - 8);
    return (uint16_t)(row << 8 | (0x21 + c));
}

uint16_t unicodeToJis(uint32_t cp) {
    if (cp < 0x80 || cp > 0xffff) return 0;
    if (!gUnicodeToJisTried) {
        gUnicodeToJisTried = true;
        gUnicodeToJis = new uint16_t[0x10000];
        if (gUnicodeToJis) {
            memset(gUnicodeToJis, 0, sizeof(uint16_t) * 0x10000);
            for (int r = 0; r < platform::JIS_TABLE_ROWS; r++)
                for (int c = 0; c < 94; c++) {
                    const uint16_t u = platform::kJisToUnicode[r][c];
                    if (u && !gUnicodeToJis[u]) gUnicodeToJis[u] = jisAt(r, c);
                }
            for (int i = 0; i < platform::JIS_ALT_SIZE; i++) {
                const uint16_t u = platform::kJisAltTable[i][0];
                if (!gUnicodeToJis[u]) gUnicodeToJis[u] = platform::kJisAltTable[i][1];
            }
        }
    }
    if (gUnicodeToJis) return gUnicodeToJis[cp];
    for (int r = 0; r < platform::JIS_TABLE_ROWS; r++)
        for (int c = 0; c < 94; c++)
            if (platform::kJisToUnicode[r][c] == cp) return jisAt(r, c);
    for (int i = 0; i < platform::JIS_ALT_SIZE; i++)
        if (platform::kJisAltTable[i][0] == cp) return platform::kJisAltTable[i][1];
    return 0;
}

// s[i] から UTF-8 の 1 字を読み、i を進める。正しくない並びなら false
bool utf8Next(const char* s, size_t& i, uint32_t& cp) {
    const uint8_t c = (uint8_t)s[i];
    int len;
    uint32_t v, min;
    if (c < 0x80) {
        cp = c;
        i++;
        return true;
    } else if ((c & 0xe0) == 0xc0) {
        len = 2, v = c & 0x1f, min = 0x80;
    } else if ((c & 0xf0) == 0xe0) {
        len = 3, v = c & 0x0f, min = 0x800;
    } else if ((c & 0xf8) == 0xf0) {
        len = 4, v = c & 0x07, min = 0x10000;
    } else {
        return false;
    }
    for (int k = 1; k < len; k++) {
        const uint8_t d = (uint8_t)s[i + (size_t)k];
        if ((d & 0xc0) != 0x80) return false; // 終わりの 0 もここで止まる
        v = v << 6 | (d & 0x3f);
    }
    if (v < min || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) return false;
    cp = v;
    i += (size_t)len;
    return true;
}

uint8_t upper(uint8_t c) { return c >= 'a' && c <= 'z' ? (uint8_t)(c - 0x20) : c; }

// 名前 (Shift_JIS、n バイト) の拡張子の前の "." の位置。最後の "." のうしろが 1〜3 バイトで、その "." が先頭でなければ
// 拡張子がある (XM6 TypeG の WINDRV と同じ。".tar.gz" の ".tar" と、".html" は主部に入る)。なければ n
// ("." は Shift_JIS の 2 バイト目には現れないので、後ろからバイトで探してよい)
size_t extDot(const char* s, size_t n) {
    for (size_t i = n; i > 1; i--)
        if (s[i - 1] == '.') {
            const size_t ext = n - i;
            return ext >= 1 && ext <= 3 ? i - 1 : n;
        }
    return n;
}

// 名前 (Shift_JIS、n バイト) を、主部 18 + 拡張子 3 の形 (空白で埋める) にする。主部が空か、長すぎれば false
bool makePattern(const char* s, size_t n, char pat[21]) {
    const size_t dot = extDot(s, n);
    const size_t base = dot, ext = dot < n ? n - dot - 1 : 0;
    if (base == 0 || base > 18) return false;
    memset(pat, ' ', 21);
    memcpy(pat, s, base);
    if (ext) memcpy(pat + 18, s + dot + 1, ext);
    return true;
}

// namests の名前 (主部 name1[8] + name2[10]、拡張子 ext[3]) を、makePattern() と同じ形にする
void namestsPattern(const uint8_t* ns, char pat[21]) {
    for (int i = 0; i < 8; i++) pat[i] = (char)ns[67 + i];
    for (int i = 0; i < 10; i++) pat[8 + i] = ns[78 + i] ? (char)ns[78 + i] : ' ';
    for (int i = 0; i < 3; i++) pat[18 + i] = (char)ns[75 + i];
}

// key (makePattern() の形のホストの名前) が pat に当たるか。? はどのバイトにも当たる。ASCII の英字は大文字と小文字を
// 区別しない (Shift_JIS の 2 バイト文字の中のバイトはそのまま比べる)
bool matchPattern(const char* pat, const char* key) {
    bool lead = false;
    for (int i = 0; i < 21; i++) {
        if (i == 18) lead = false;
        const uint8_t k = (uint8_t)key[i], p = (uint8_t)pat[i];
        const bool trail = lead;
        lead = !trail && sjisLead(k);
        if (p == '?') continue;
        if (trail || lead) {
            if (p != k) return false;
        } else if (upper(p) != upper(k)) {
            return false;
        }
    }
    return true;
}

bool appendPath(char* out, size_t size, const char* name) {
    size_t len = strlen(out);
    const size_t n = strlen(name);
    if (len + (len ? 1 : 0) + n + 1 > size) return false;
    if (len) out[len++] = '/';
    memcpy(out + len, name, n + 1);
    return true;
}

// 名前の形 (21 バイト) にワイルドカードがあるか (作る、消す、名前を変えるときは使えない)
bool hasWildcard(const char* pat) {
    for (int i = 0; i < 21; i++)
        if (pat[i] == '?' || pat[i] == '*') return true;
    return false;
}

// Human68k の名前に使えない 1 バイトの字
bool badAscii(uint8_t c) { return c <= 0x20 || c == 0x7f || strchr("\"*,/:;<=>?\\|", c); }

// Shift_JIS の 2 バイトの字を Unicode に直す。CGROM にある区 (platform/jis_table.h) になければ 0
uint32_t sjisToUnicode(uint8_t c1, uint8_t c2) {
    if (c2 < 0x40 || c2 == 0x7f || c2 > 0xfc) return 0;
    const int s1 = c1 >= 0xe0 ? c1 - 0x40 : c1;
    int row = (s1 - 0x81) * 2 + 0x21, col;
    if (c2 >= 0x9f) {
        row++;
        col = c2 - 0x7e;
    } else {
        col = c2 - (c2 >= 0x80 ? 0x20 : 0x1f);
    }
    int r;
    if (row >= 0x21 && row <= 0x28) r = row - 0x21;
    else if (row >= 0x30 && row < 0x30 + platform::JIS_TABLE_ROWS - 8) r = row - 0x30 + 8;
    else return 0;
    return platform::kJisToUnicode[r][col - 0x21];
}

// Unicode (BMP) の 1 字を UTF-8 で out[len] から書く。入らなければ false
bool putUtf8(char* out, size_t size, size_t& len, uint32_t cp) {
    uint8_t b[3];
    int n;
    if (cp < 0x80) {
        b[0] = (uint8_t)cp, n = 1;
    } else if (cp < 0x800) {
        b[0] = (uint8_t)(0xc0 | cp >> 6), b[1] = (uint8_t)(0x80 | (cp & 0x3f)), n = 2;
    } else {
        b[0] = (uint8_t)(0xe0 | cp >> 12), b[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3f)), b[2] = (uint8_t)(0x80 | (cp & 0x3f)), n = 3;
    }
    if (len + (size_t)n + 1 > size) return false;
    for (int i = 0; i < n; i++) out[len++] = (char)b[i];
    out[len] = 0;
    return true;
}

} // namespace

HumanFs::HumanFs(HostFs* fs, bool readOnly) : fs_(fs), readOnly_(readOnly) {}

HumanFs::~HumanFs() { reset(); }

void HumanFs::reset() {
    for (Search& s : searches_) freeSearch(s);
    for (Open& o : opens_)
        if (o.used) close(o.key);
}

HostFs::Time HumanFs::hostTime(uint16_t date, uint16_t time) {
    HostFs::Time t;
    t.year = 1980 + (date >> 9);
    t.month = (date >> 5) & 15;
    t.day = date & 31;
    t.hour = time >> 11;
    t.minute = (time >> 5) & 63;
    t.second = (time & 31) * 2;
    if (t.month < 1 || t.month > 12) t.month = 1;
    if (t.day < 1) t.day = 1;
    if (t.hour > 23) t.hour = 23;
    if (t.minute > 59) t.minute = 59;
    if (t.second > 59) t.second = 59;
    return t;
}

bool HumanFs::toHostName(const uint8_t* ns, char* out, size_t size) {
    // 主部 (name1[8] + name2[10]) と拡張子 (ext[3]) の後ろの空白と 0 を除き、"主部.拡張子" にする
    char sj[NAME_SIZE];
    int base = 0;
    for (int i = 0; i < 18; i++) sj[base++] = (char)(i < 8 ? ns[67 + i] : ns[78 + (i - 8)]);
    while (base > 0 && (sj[base - 1] == ' ' || sj[base - 1] == 0)) base--;
    int ext = 3;
    while (ext > 0 && (ns[75 + ext - 1] == ' ' || ns[75 + ext - 1] == 0)) ext--;
    if (base == 0) return false;
    int len = base;
    if (ext) {
        sj[len++] = '.';
        for (int i = 0; i < ext; i++) sj[len++] = (char)ns[75 + i];
    }
    sj[len] = 0;
    // UTF-8 に直す
    size_t n = 0;
    out[0] = 0;
    for (int i = 0; i < len; i++) {
        const uint8_t c = (uint8_t)sj[i];
        uint32_t cp;
        if (c < 0x80) {
            if (badAscii(c)) return false;
            cp = c;
        } else if (c >= 0xa1 && c <= 0xdf) { // 半角カタカナ
            cp = 0xff61 + (c - 0xa1);
        } else if (sjisLead(c) && i + 1 < len) {
            cp = sjisToUnicode(c, (uint8_t)sj[++i]);
            if (!cp) return false;
        } else {
            return false;
        }
        if (!putUtf8(out, size, n, cp)) return false;
    }
    // 見せる名前に戻して同じになるものだけ (主部が "." で終わる名前、拡張子と取り違える名前などは作らない)
    char back[NAME_SIZE];
    int b, e;
    bool truncated;
    return toHumanName(out, back, b, e, -1, &truncated) && !truncated && strcmp(back, sj) == 0;
}

uint16_t HumanFs::humanDate(const HostFs::Time& t) {
    if (t.year < 1980) return 1 << 5 | 1; // 1980-01-01
    const int y = t.year > 2107 ? 2107 : t.year;
    return (uint16_t)((y - 1980) << 9 | (t.month & 15) << 5 | (t.day & 31));
}

uint16_t HumanFs::humanTime(const HostFs::Time& t) {
    return (uint16_t)((t.hour & 31) << 11 | (t.minute & 63) << 5 | ((t.second / 2) & 31));
}

namespace {

// Shift_JIS に直した名前の 1 字。Human68k の名前に使えない字は bad
struct SjisChar {
    uint8_t b[2];
    uint8_t len;
    bool bad;
};

// s[0..n) の字を、合わせて max バイトまで out に写す (2 バイトの字を途中で切らない)。写したバイト数か、使えない字が
// 入れば -1
int copyChars(const SjisChar* s, int n, int max, uint8_t* out) {
    int len = 0;
    for (int k = 0; k < n && len + s[k].len <= max; k++) {
        if (s[k].bad) return -1;
        for (int j = 0; j < s[k].len; j++) out[len++] = s[k].b[j];
    }
    return len;
}

// UTF-8 の名前を 1 字ずつ Shift_JIS にして sj (HostFs::NAME_BUF 字まで) に入れ、字の数を返す。UTF-8 が正しくないか、
// 長すぎれば -1。空白と記号は、Human68k のファイル名に使えない字 (bad) にする
int toSjisChars(const char* utf8, SjisChar* sj) {
    int n = 0;
    size_t i = 0;
    while (utf8[i]) {
        if (n == HostFs::NAME_BUF) return -1;
        uint32_t cp;
        if (!utf8Next(utf8, i, cp)) return -1;
        SjisChar& c = sj[n++];
        c = SjisChar();
        if (cp < 0x80) {
            c.bad = cp <= 0x20 || cp == 0x7f || strchr("\"*,/:;<=>?\\|", (int)cp);
            c.b[0] = (uint8_t)cp;
            c.len = 1;
        } else if (cp >= 0xff61 && cp <= 0xff9f) { // 半角カタカナ
            c.b[0] = (uint8_t)(cp - 0xff61 + 0xa1);
            c.len = 1;
        } else {
            const uint16_t jis = unicodeToJis(cp);
            c.len = 2;
            if (!jis) {
                c.bad = true;
            } else {
                const int r = jis >> 8, col = jis & 0xff;
                int s1 = ((r - 0x21) >> 1) + 0x81;
                if (s1 > 0x9f) s1 += 0x40;
                int s2;
                if (r & 1) {
                    s2 = col + 0x1f;
                    if (s2 >= 0x7f) s2++;
                } else {
                    s2 = col + 0x7e;
                }
                c.b[0] = (uint8_t)s1;
                c.b[1] = (uint8_t)s2;
            }
        }
    }
    return n;
}

bool isDot(const SjisChar& c) { return c.len == 1 && c.b[0] == '.'; }

int bytesOf(const SjisChar* s, int n) {
    int len = 0;
    for (int k = 0; k < n; k++) len += s[k].len;
    return len;
}

} // namespace

bool HumanFs::toHumanName(const char* utf8, char out[NAME_SIZE], int& base, int& ext, int number, bool* truncated) {
    SjisChar sj[HostFs::NAME_BUF];
    const int n = toSjisChars(utf8, sj);
    if (n <= 0) return false;
    // 拡張子: 最後の "." (先頭のものは除く) のうしろが 1〜3 バイトなら
    int extAt = n;
    for (int k = n - 1; k >= 1; k--)
        if (isDot(sj[k])) {
            const int b = bytesOf(sj + k + 1, n - k - 1);
            if (b >= 1 && b <= 3) extAt = k;
            break;
        }
    if (isDot(sj[extAt - 1])) return false; // 主部が "." で終わる ("name." など)。Human68k からは開けない
    // 主部を、最初の "." (先頭のものは除く) の前 (ベース名) と、そこから後ろ (".tar" や ".html"。"." で区切った部分が
    // いくつか続く) に分ける
    int firstDot = extAt, lastDot = extAt;
    for (int k = 1; k < extAt; k++)
        if (isDot(sj[k])) {
            if (firstDot == extAt) firstDot = k;
            lastDot = k;
        }
    // 切って同じ名前になったものを見分ける印 ("@" と 36 進の番号)。前の部分と残す部分のあいだに入れる
    char num[8];
    int numLen = 0;
    if (number >= 0) {
        char digits[8];
        int nd = 0;
        unsigned v = (unsigned)number;
        do {
            digits[nd++] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[v % 36];
            v /= 36;
        } while (v && nd < 5);
        num[numLen++] = '@';
        while (nd) num[numLen++] = digits[--nd];
    }
    if (truncated) *truncated = bytesOf(sj, extAt) > 18;
    const int avail = 18 - numLen;
    // 18 バイトに収まらなければ、TwentyOne.x (VTwentyOne.x) と同じく後ろを多く残す: "." で区切った部分を後ろから、
    // ベース名の 1 字目が入るだけ空けて、まるごと入るだけ残し (入らない前の部分は捨てる)、ベース名の後ろを削る。
    // 最後の部分だけでも入らなければ、その後ろを削る
    //   This.Is.Very.Long.FileName.TXT -> This.Long.FileName.TXT
    const int limit = avail - sj[0].len;
    int mid = firstDot;
    if (firstDot < extAt && bytesOf(sj, extAt) + numLen > 18) {
        mid = lastDot;
        for (int k = firstDot; k < lastDot; k++)
            if (isDot(sj[k]) && bytesOf(sj + k, extAt - k) <= limit) {
                mid = k;
                break;
            }
    }
    uint8_t second[18];
    const int lenSecond = copyChars(sj + mid, extAt - mid, mid < extAt ? limit : 0, second);
    if (lenSecond < 0) return false;
    uint8_t buf[NAME_SIZE];
    const int lenFirst = copyChars(sj, firstDot, avail - lenSecond, buf);
    if (lenFirst <= 0) return false;
    memcpy(buf + lenFirst, num, (size_t)numLen);
    memcpy(buf + lenFirst + numLen, second, (size_t)lenSecond);
    base = lenFirst + numLen + lenSecond;
    ext = 0;
    int len = base;
    if (extAt < n) {
        buf[len++] = '.';
        ext = copyChars(sj + extAt + 1, n - extAt - 1, 3, buf + len);
        if (ext <= 0) return false;
        len += ext;
    }
    memcpy(out, buf, (size_t)len);
    out[len] = 0;
    return true;
}

bool HumanFs::toVolumeLabel(const char* utf8, char out[NAME_SIZE]) {
    SjisChar sj[HostFs::NAME_BUF];
    const int n = toSjisChars(utf8, sj);
    int len = 0;
    for (int k = 0; k < n; k++) {
        const SjisChar& c = sj[k];
        // 空白は使ってよい。Shift_JIS にない字、制御文字、"." と記号は落とす
        if (c.bad && !(c.len == 1 && c.b[0] == ' ')) continue;
        if (c.len == 1 && c.b[0] == '.') continue;
        if (len + c.len > NAME_SIZE - 2) break; // 主部 18 + 拡張子 3 の 21 バイトまで
        for (int j = 0; j < c.len; j++) out[len++] = (char)c.b[j];
    }
    while (len > 0 && out[len - 1] == ' ') len--;
    out[len] = 0;
    return len > 0;
}

bool HumanFs::entryName(const char* dir, int index, const char* hostName, char out[NAME_SIZE]) {
    int base, ext;
    bool truncated;
    if (!toHumanName(hostName, out, base, ext, -1, &truncated)) return false;
    if (!truncated) return true;
    // 切った名前が、ほかの項目の名前と同じになるか調べる。切らずに同じ名前のものがあれば、切ったものに先頭から @0、@1、...
    // を付ける。なければ、フォルダの並びで最初のものはそのままにし、2 つ目から @0、@1、... を付ける
    char key[21];
    makePattern(out, strlen(out), key);
    void* d = fs_->openDir(dir);
    if (!d) return true;
    int earlier = 0, j = 0;
    bool real = false;
    while (fs_->readDir(d, scan_)) {
        char other[NAME_SIZE], otherKey[21];
        bool otherTruncated;
        if (j != index && toHumanName(scan_.name, other, base, ext, -1, &otherTruncated)) {
            makePattern(other, strlen(other), otherKey);
            if (matchPattern(key, otherKey)) {
                if (!otherTruncated) real = true;
                else if (j < index) earlier++;
            }
        }
        j++;
    }
    fs_->closeDir(d);
    const int number = real ? earlier : earlier - 1;
    return number < 0 || toHumanName(hostName, out, base, ext, number);
}

bool HumanFs::find(const char* dir, const char* pattern, HostFs::Entry& e) {
    void* d = fs_->openDir(dir);
    if (!d) return false;
    // 番号の付いた名前 (@) か、? を含む名前なら、切った名前に番号を付けて比べる
    bool numbered = false;
    for (int i = 0; i < 18; i++)
        if (pattern[i] == '@' || pattern[i] == '?') numbered = true;
    bool found = false;
    for (int index = 0; !found && fs_->readDir(d, e); index++) {
        char name[NAME_SIZE], key[21];
        int base, ext;
        bool truncated;
        if (!toHumanName(e.name, name, base, ext, -1, &truncated)) continue;
        makePattern(name, strlen(name), key);
        const bool match = matchPattern(pattern, key);
        if (!truncated) {
            found = match;
        } else if ((match || numbered) && entryName(dir, index, e.name, name)) {
            makePattern(name, strlen(name), key);
            found = matchPattern(pattern, key);
        }
    }
    fs_->closeDir(d);
    return found;
}

bool HumanFs::resolveDir(const uint8_t* namests, char* out, size_t size) {
    const char* p = (const char*)namests + 2; // path[65]
    out[0] = 0;
    size_t i = 0;
    while (i < 65 && p[i]) {
        if ((uint8_t)p[i] == TAB) {
            i++;
            continue;
        }
        const size_t start = i;
        while (i < 65 && p[i] && (uint8_t)p[i] != TAB) i++;
        const char* comp = p + start;
        const size_t n = i - start;
        if (n == 1 && comp[0] == '.') continue;
        if (n == 2 && comp[0] == '.' && comp[1] == '.') { // 1 段上へ (フォルダの外には出ない)
            // 最後の '/' から後ろを捨てる (strrchr はベアメタルの libc にない)
            char* slash = nullptr;
            for (char* q = out; *q; q++)
                if (*q == '/') slash = q;
            if (slash) *slash = 0;
            else out[0] = 0;
            continue;
        }
        char pat[21];
        if (!makePattern(comp, n, pat)) return false;
        if (!find(out, pat, entry_) || !entry_.dir) return false;
        if (!appendPath(out, size, entry_.name)) return false;
    }
    return true;
}

void HumanFs::freeSearch(Search& s) {
    if (s.used && s.dir) fs_->closeDir(s.dir);
    s = Search();
}

bool HumanFs::nextMatch(Search& s, FileInfo& out) {
    for (;;) {
        switch (s.phase) {
        case 0:
            s.phase = 1;
            if (s.root && (s.attr & ATTR_VOLUME)) {
                out = FileInfo();
                out.attr = ATTR_VOLUME;
                out.time = humanTime(s.dirTime);
                out.date = humanDate(s.dirTime);
                char label[HostFs::NAME_BUF];
                if (!fs_->volumeLabel(label, (int)sizeof label) || !toVolumeLabel(label, out.name))
                    strcpy(out.name, VOLUME_LABEL);
                return true;
            }
            break;
        case 1:
        case 2: {
            const bool dotdot = s.phase == 2;
            s.phase++;
            if (s.root || !(s.attr & ATTR_DIR)) break;
            char key[21];
            memset(key, ' ', sizeof key);
            key[0] = '.';
            if (dotdot) key[1] = '.';
            if (!matchPattern(s.pattern, key)) break;
            out = FileInfo();
            out.attr = ATTR_DIR;
            out.time = humanTime(s.dirTime);
            out.date = humanDate(s.dirTime);
            strcpy(out.name, dotdot ? ".." : ".");
            return true;
        }
        default: {
            if (!s.dir || !fs_->readDir(s.dir, entry_)) return false;
            const int index = s.index++;
            const uint8_t attr = attrOf(entry_);
            if (!(attr & s.attr)) break;
            char name[NAME_SIZE], key[21];
            if (!entryName(s.path, index, entry_.name, name)) break;
            makePattern(name, strlen(name), key);
            if (!matchPattern(s.pattern, key)) break;
            out = FileInfo();
            out.attr = attr;
            out.time = humanTime(entry_.mtime);
            out.date = humanDate(entry_.mtime);
            out.size = entry_.dir ? 0 : entry_.size > 0xffffffffu ? 0xffffffffu : (uint32_t)entry_.size;
            memcpy(out.name, name, sizeof name);
            return true;
        }
        }
    }
}

uint8_t HumanFs::attrOf(const HostFs::Entry& e) {
    if (e.dir) return ATTR_DIR;
    return e.readOnly ? ATTR_ARCHIVE | ATTR_READONLY : ATTR_ARCHIVE;
}

int32_t HumanFs::hostError(int32_t err) {
    switch (err) {
    case HostFs::ERR_NOT_FOUND: return ERR_FILE_NOT_FOUND;
    case HostFs::ERR_EXISTS: return ERR_FILE_EXISTS;
    case HostFs::ERR_NOT_EMPTY: return ERR_DIR_NOT_EMPTY;
    case HostFs::ERR_DENIED: return ERR_WRITE_PROTECT;
    case HostFs::ERR_FULL: return ERR_DISK_FULL;
    default: return ERR_INVALID_FUNC;
    }
}

HumanFs::DiskFree HumanFs::diskFree() {
    DiskFree d;
    uint64_t freeBytes, totalBytes;
    if (fs_->diskFree(freeBytes, totalBytes)) {
        const uint64_t cluster = (uint64_t)CAP_SECTORS * CAP_BYTES;
        const uint64_t f = freeBytes / cluster, t = totalBytes / cluster;
        d.freeClusters = (uint16_t)(f > 0xffff ? 0xffff : f);
        d.clusters = (uint16_t)(t > 0xffff ? 0xffff : t < f ? d.freeClusters : t);
    }
    return d;
}

int32_t HumanFs::lookup(const uint8_t* namests, Target& t) {
    if (!resolveDir(namests, t.dir, sizeof t.dir)) return ERR_DIR_NOT_FOUND;
    namestsPattern(namests, t.pattern);
    t.found = find(t.dir, t.pattern, t.entry);
    return 0;
}

bool HumanFs::targetPath(const Target& t, const uint8_t* namests, char* out, size_t size) {
    char name[HostFs::NAME_BUF];
    if (t.found) {
        strcpy(name, t.entry.name);
    } else if (!toHostName(namests, name, sizeof name)) {
        return false;
    }
    if (strlen(t.dir) >= size) return false;
    strcpy(out, t.dir);
    return appendPath(out, size, name);
}

int32_t HumanFs::checkDir(const uint8_t* namests) {
    char path[PATH_SIZE];
    return resolveDir(namests, path, sizeof path) ? 0 : ERR_DIR_NOT_FOUND;
}

int32_t HumanFs::getAttribute(const uint8_t* namests) {
    char path[PATH_SIZE], pat[21];
    if (!resolveDir(namests, path, sizeof path)) return ERR_DIR_NOT_FOUND;
    namestsPattern(namests, pat);
    if (!find(path, pat, entry_)) return ERR_FILE_NOT_FOUND;
    return attrOf(entry_);
}

int32_t HumanFs::setAttribute(const uint8_t* namests, uint8_t attr) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (hasWildcard(t.pattern)) return ERR_BAD_NAME;
    if (!t.found) return ERR_FILE_NOT_FOUND;
    if (attr & ATTR_VOLUME) return ERR_CANT_ACCESS;
    if (t.entry.dir) return ATTR_DIR; // ディレクトリの読み出し専用は写さない
    const bool ro = (attr & ATTR_READONLY) != 0;
    if (ro != t.entry.readOnly) {
        char path[PATH_SIZE];
        if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
        if (const int32_t r = fs_->setReadOnly(path, ro)) return hostError(r);
        t.entry.readOnly = ro;
    }
    return attrOf(t.entry);
}

int32_t HumanFs::makeDir(const uint8_t* namests) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (hasWildcard(t.pattern)) return ERR_BAD_NAME;
    if (t.found) return t.entry.dir ? ERR_DIR_EXISTS : ERR_FILE_EXISTS;
    char path[PATH_SIZE];
    if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
    const int32_t r = fs_->makeDir(path);
    return r == 0 ? 0 : r == HostFs::ERR_EXISTS ? ERR_DIR_EXISTS : hostError(r);
}

int32_t HumanFs::removeDir(const uint8_t* namests) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (hasWildcard(t.pattern)) return ERR_BAD_NAME;
    if (!t.found || !t.entry.dir) return ERR_DIR_NOT_FOUND;
    char path[PATH_SIZE];
    if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
    // 消すディレクトリとその下の FILES の続きを捨てる (開いたままだと、ホストによっては消せない)
    const size_t n = strlen(path);
    for (Search& s : searches_)
        if (s.used && !strncmp(s.path, path, n) && (s.path[n] == 0 || s.path[n] == '/')) freeSearch(s);
    const int32_t r = fs_->removeDir(path);
    return r == 0 ? 0 : hostError(r);
}

int32_t HumanFs::remove(const uint8_t* namests) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (hasWildcard(t.pattern)) return ERR_BAD_NAME;
    if (!t.found) return ERR_FILE_NOT_FOUND;
    if (t.entry.dir) return ERR_CANT_ACCESS;
    if (t.entry.readOnly) return ERR_WRITE_PROTECT; // ホストに関係なく、読み出し専用のファイルは消さない
    char path[PATH_SIZE];
    if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
    const int32_t r = fs_->removeFile(path);
    return r == 0 ? 0 : hostError(r);
}

int32_t HumanFs::rename(const uint8_t* from, const uint8_t* to) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    Target& a = target_;
    Target& b = target2_;
    if (const int32_t r = lookup(from, a)) return r;
    if (hasWildcard(a.pattern)) return ERR_BAD_NAME;
    if (!a.found) return ERR_FILE_NOT_FOUND;
    if (const int32_t r = lookup(to, b)) return r;
    if (hasWildcard(b.pattern)) return ERR_BAD_NAME;
    char src[PATH_SIZE], dst[PATH_SIZE];
    if (!targetPath(a, from, src, sizeof src)) return ERR_BAD_NAME;
    if (b.found) {
        // 行き先の名前に当たるものがある。同じもの (大文字と小文字だけを変える) でなければ、断る
        if (strcmp(a.dir, b.dir) != 0 || strcmp(a.entry.name, b.entry.name) != 0) return ERR_FILE_EXISTS;
        b.found = false;
        if (!targetPath(b, to, dst, sizeof dst) || strcmp(src, dst) == 0) return 0;
    } else if (!targetPath(b, to, dst, sizeof dst)) {
        return ERR_BAD_NAME;
    }
    const int32_t r = fs_->renamePath(src, dst);
    if (r == 0) return 0;
    return r == HostFs::ERR_EXISTS || r == HostFs::ERR_NOT_FOUND || r == HostFs::ERR_DENIED ? hostError(r)
                                                                                            : ERR_CANT_RENAME;
}

int32_t HumanFs::files(uint32_t key, uint8_t attr, const uint8_t* namests, FileInfo& out) {
    char path[PATH_SIZE];
    if (!resolveDir(namests, path, sizeof path)) return ERR_DIR_NOT_FOUND;
    // 同じ key の続きがあれば捨てる。空きがなければ、いちばん古いものを捨てる
    Search* s = nullptr;
    for (Search& t : searches_)
        if (t.used && t.key == key) s = &t;
    if (!s)
        for (Search& t : searches_)
            if (!t.used) {
                s = &t;
                break;
            }
    if (!s) {
        s = &searches_[0];
        for (Search& t : searches_)
            if (t.age < s->age) s = &t;
    }
    freeSearch(*s);
    s->used = true;
    s->key = key;
    s->age = ++age_;
    s->attr = attr;
    namestsPattern(namests, s->pattern);
    s->root = path[0] == 0;
    strcpy(s->path, path);
    if (fs_->stat(path, entry_)) s->dirTime = entry_.mtime;
    s->dir = fs_->openDir(path);
    if (!nextMatch(*s, out)) {
        freeSearch(*s);
        return ERR_FILE_NOT_FOUND;
    }
    return 0;
}

int32_t HumanFs::nfiles(uint32_t key, FileInfo& out) {
    for (Search& s : searches_)
        if (s.used && s.key == key) {
            s.age = ++age_;
            if (nextMatch(s, out)) return 0;
            freeSearch(s);
            return ERR_NO_MORE_FILES;
        }
    return ERR_NO_MORE_FILES;
}

HumanFs::Open* HumanFs::findOpen(uint32_t key) {
    for (Open& o : opens_)
        if (o.used && o.key == key) return &o;
    return nullptr;
}

HumanFs::Open* HumanFs::newOpen(uint32_t key) {
    close(key); // 同じ FCB で開き直したときは、前のファイルを閉じる
    for (Open& t : opens_)
        if (!t.used) return &t;
    return nullptr;
}

void HumanFs::fillInfo(Open& o, const HostFs::Entry& e) {
    o.info.attr = attrOf(e);
    o.info.time = humanTime(e.mtime);
    o.info.date = humanDate(e.mtime);
    o.info.size = e.size > 0xffffffffu ? 0xffffffffu : (uint32_t)e.size;
}

int32_t HumanFs::open(uint32_t key, const uint8_t* namests, uint8_t mode, OpenInfo& out) {
    const int access = mode & 3;
    if (access == 3) return ERR_ILLEGAL_MODE;
    const bool write = access != 0;
    if (write && readOnly_) return ERR_WRITE_PROTECT;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (!t.found || t.entry.dir) return ERR_FILE_NOT_FOUND;
    if (write && t.entry.readOnly) return ERR_WRITE_PROTECT;
    char path[PATH_SIZE];
    if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
    Open* o = newOpen(key);
    if (!o) return ERR_TOO_MANY_OPEN;
    int32_t err = HostFs::ERR_NOT_FOUND;
    void* f = fs_->openFile(path, write, &err);
    if (!f) return hostError(err);
    *o = Open();
    o->used = true;
    o->key = key;
    o->file = f;
    o->write = write;
    strcpy(o->path, path);
    fillInfo(*o, t.entry);
    out = o->info;
    return 0;
}

int32_t HumanFs::create(uint32_t key, const uint8_t* namests, uint8_t attr, bool overwrite, OpenInfo& out) {
    if (readOnly_) return ERR_WRITE_PROTECT;
    if (attr & (ATTR_VOLUME | ATTR_DIR)) return ERR_CANT_ACCESS;
    Target& t = target_;
    if (const int32_t r = lookup(namests, t)) return r;
    if (hasWildcard(t.pattern)) return ERR_BAD_NAME;
    if (t.found) {
        if (t.entry.dir) return ERR_CANT_ACCESS;
        if (!overwrite) return ERR_FILE_EXISTS;
        if (t.entry.readOnly) return ERR_WRITE_PROTECT;
    }
    char path[PATH_SIZE];
    if (!targetPath(t, namests, path, sizeof path)) return ERR_BAD_NAME;
    Open* o = newOpen(key);
    if (!o) return ERR_TOO_MANY_OPEN;
    int32_t err = HostFs::ERR_FAILED;
    void* f = fs_->createFile(path, overwrite, &err);
    if (!f) return hostError(err);
    *o = Open();
    o->used = true;
    o->key = key;
    o->file = f;
    o->write = true;
    o->makeReadOnly = (attr & ATTR_READONLY) != 0;
    strcpy(o->path, path);
    HostFs::Entry& e = entry_;
    if (!fs_->stat(path, e)) e = HostFs::Entry();
    e.size = 0;
    e.readOnly = o->makeReadOnly;
    fillInfo(*o, e);
    out = o->info;
    return 0;
}

int32_t HumanFs::close(uint32_t key) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    if (o->file) {
        // 決めた日時を、閉じる前にもう一度決める (そのあとに書いて、ホストが更新時刻を変えていても戻す)
        if (o->timeSet) fs_->setFileTime(o->file, hostTime(o->info.date, o->info.time));
        fs_->closeFile(o->file);
    }
    if (o->makeReadOnly) fs_->setReadOnly(o->path, true);
    *o = Open();
    return 0;
}

int32_t HumanFs::read(uint32_t key, uint32_t pos, uint8_t* buf, uint32_t len) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    if (pos >= o->info.size) return 0;
    if (len > o->info.size - pos) len = o->info.size - pos;
    if (len > 0x7fffffffu) len = 0x7fffffffu;
    const int32_t n = fs_->readFile(o->file, pos, buf, len);
    return n < 0 ? ERR_INVALID_FUNC : n;
}

int32_t HumanFs::write(uint32_t key, uint32_t pos, const uint8_t* buf, uint32_t len) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    if (!o->write) return ERR_ILLEGAL_MODE;
    if (len == 0) { // 切り詰める
        if (!fs_->truncateFile(o->file, pos)) return ERR_CANT_SEEK;
        o->info.size = pos;
        return 0;
    }
    if (len > 0x7fffffffu - pos) { // 2GB を超えては書かない
        if (pos >= 0x7fffffffu) return ERR_DISK_FULL;
        len = 0x7fffffffu - pos;
    }
    const int32_t n = fs_->writeFile(o->file, pos, buf, len);
    if (n < 0) return ERR_INVALID_FUNC;
    if (pos + (uint32_t)n > o->info.size) o->info.size = pos + (uint32_t)n;
    return n;
}

int32_t HumanFs::seek(uint32_t key, uint32_t pos, int whence, int32_t offset) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    int64_t base;
    switch (whence) {
    case 0: base = 0; break;
    case 1: base = pos; break;
    case 2: base = o->info.size; break;
    default: return ERR_CANT_SEEK;
    }
    const int64_t p = base + offset;
    if (p < 0 || p > (int64_t)o->info.size || p > 0x7fffffff) return ERR_CANT_SEEK;
    return (int32_t)p;
}

int32_t HumanFs::fileDate(uint32_t key) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    return (int32_t)((uint32_t)o->info.date << 16 | o->info.time);
}

int32_t HumanFs::setFileDate(uint32_t key, uint16_t date, uint16_t time) {
    Open* o = findOpen(key);
    if (!o) return ERR_NOT_OPENED;
    if (readOnly_) return ERR_WRITE_PROTECT;
    if (!fs_->setFileTime(o->file, hostTime(date, time))) return ERR_WRITE_PROTECT;
    o->info.date = date;
    o->info.time = time;
    o->timeSet = true;
    return 0;
}

uint32_t HumanFs::fileSize(uint32_t key) {
    Open* o = findOpen(key);
    return o ? o->info.size : 0;
}

} // namespace x68k
