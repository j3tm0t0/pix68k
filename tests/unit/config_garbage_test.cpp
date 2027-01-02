// 壊れた設定ファイルを読ませるテスト: pix68k.cfg (platform/config_text.h、platform/settings.h) と profile.sel (platform/boot_profile.h)。
// 途中で切れたもの、終わりの 0 がないもの、512 バイト分がでたらめか 0 のものを読んでも、範囲の外を読み書きせずに戻ること。
// 範囲の外の読み書きは ASan / UBSan のビルド (config_garbage_asan_test) で見つける。乱数の種は決まった値。
// ConfigText は中身より大きいバッファを取るので、ASan のビルドでは、中身のあとの余りも読めないようにする (GuardTail)
#include "platform/boot_profile.h"
#include "platform/setting_warning.h"
#include "platform/settings.h"
#include "test_check.h"

#include <memory>
#include <random>
#include <string.h>
#include <string>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define WITH_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define WITH_ASAN 1
#endif
#ifdef WITH_ASAN
#include <sanitizer/asan_interface.h>
extern "C" size_t __sanitizer_get_allocated_size(const volatile void* p); // GCC には、これを宣言した allocator_interface.h がない
#endif

using namespace platform;

namespace {

// ファイルの中身と同じ大きさだけを確保する (終わりの 0 を付けない)。これを直接読む ConfigText::load() と
// parseProfileChoice() が 1 バイトでも余分に読めば、ASan が止める
std::unique_ptr<char[]> exactCopy(const std::string& s) {
    std::unique_ptr<char[]> p(new char[s.size()]);
    if (!s.empty()) memcpy(p.get(), s.data(), s.size());
    return p;
}

// ConfigText の中身のあとからバッファの終わりまでを、ASan に読み書きを禁じさせる。行を読む処理が中身の直後の 1 バイトを読んでも止まる
class GuardTail {
public:
#ifdef WITH_ASAN
    explicit GuardTail(const ConfigText& t)
        : p_(t.data() + t.size()), n_(__sanitizer_get_allocated_size(t.data()) - t.size()) {
        CHECK_EQ(n_ > 0, 1);
        __asan_poison_memory_region(p_, n_);
        CHECK_EQ(__asan_address_is_poisoned(p_), 1);
    }
    ~GuardTail() { __asan_unpoison_memory_region(p_, n_); }

private:
    const char* p_;
    size_t n_;
#else
    explicit GuardTail(const ConfigText&) {}
    ~GuardTail() {}
#endif
};

long messages = 0;
long results[(int)SettingResult::EXCLUSIVE_NAME + 1] = {}; // 知らせた行の数 (種類ごと)

std::unique_ptr<Settings> readConfig(const std::string& s) {
    const auto p = exactCopy(s);
    ConfigText text;
    CHECK_EQ(text.load(p.get(), s.size()), 1);
    const GuardTail guard(text);
    auto settings = std::make_unique<Settings>();
    char msg[384];
    readProfileSettings(
        text, nullptr, *settings, true,
        [&](bool, const char* key, const char* value, SettingResult r) {
            formatSettingWarning(msg, sizeof msg, key, value, r);
            messages++;
            results[(int)r]++;
        },
        [&](bool, const char* line) {
            formatIgnoredLine(msg, sizeof msg, line);
            messages++;
        });
    return settings;
}

struct Choice {
    bool ok, once;
    std::string name;
};

Choice readChoice(const std::string& s) {
    const auto p = exactCopy(s);
    const auto name = std::make_unique<char[]>(PROFILE_NAME_MAX + 1);
    memset(name.get(), 'x', PROFILE_NAME_MAX + 1); // 終わりの 0 を書き忘れたら分かるように、0 でない値にしておく
    bool once = true;
    const bool ok = parseProfileChoice(p.get(), s.size(), name.get(), PROFILE_NAME_MAX + 1, once);
    const bool ended = memchr(name.get(), 0, PROFILE_NAME_MAX + 1) != nullptr;
    CHECK_EQ(ended, 1);
    const Choice c{ok, once, ended ? name.get() : ""};
    if (!ok) CHECK_EQ(c.name.empty() && !once, 1);
    if (ok && !c.name.empty()) CHECK_EQ(validProfileName(c.name.c_str()), 1);
    return c;
}

// 種の設定。知らないキーと、= のない行のほかは、kSettingKeys にあるキーか前の書き方 (scale= など) で、値の読み方ごとに 1 つは入れる
const char* const kConfig = "# comment\r\nfd0=HUMAN302.XDF\r\ncpu=68030\r\nram=12\r\n\r\nclock=25 # MHz\nsc0=a.hds\n"
                            "video_filter=scanline, curve\nvideo_scale=integer\nmax_speed=on\nkeyboard=usb\n"
                            "sram_boot=2hd0\ncpu060_wait=80,80,40,20,20,20,200\nmidi_usb_device=1234:5678\njoy1_map=right:b down:c left:a up:b* # MD\n"
                            "net_token=abc\nscale=auto\nscanline=on\ncrt=on\njunk line\nunknown=1\nstereo_swap=on\n";

// 種がそのまま読めて、知らせるのが決まった行だけであること
void testSeed(const std::string& cfg) {
    messages = 0;
    memset(results, 0, sizeof results);
    const auto s = readConfig(cfg);
    CHECK_EQ(strcmp(s->fd[0], "HUMAN302.XDF"), 0);
    CHECK_EQ(strcmp(s->sc[0], "a.hds"), 0);
    CHECK_EQ(s->cpu, 68030);
    CHECK_EQ(s->clockMHz, 25);
    CHECK_EQ(s->maxSpeed, 1);
    CHECK_EQ(strcmp(s->sramBoot, "2hd0"), 0);
    CHECK_EQ(strcmp(s->cpu060Wait, "80,80,40,20,20,20,200"), 0);
    CHECK_EQ(strcmp(s->midiUsbDevice, "1234:5678"), 0);
    CHECK_EQ(strcmp(s->joyMap[0], "right:b down:c left:a up:b*"), 0);
    CHECK_EQ(strcmp(s->netToken, "abc"), 0);
    CHECK_EQ(s->stereoSwap, 1);
    // 知らせるのは、scale= と scanline=、crt=、unknown=、= のない行だけ (ほかは、知っているキーの正しい値)
    CHECK_EQ(results[(int)SettingResult::LEGACY], 2);
    CHECK_EQ(results[(int)SettingResult::REMOVED], 1);
    CHECK_EQ(results[(int)SettingResult::UNKNOWN_KEY], 1);
    CHECK_EQ(messages, 5);
}

void testConfig() {
    const std::string cfg = kConfig, bom = "\xef\xbb\xbf";
    testSeed(cfg);
    testSeed(bom + cfg);
    CHECK_EQ(readConfig(bom + "cpu=68030")->cpu, 68030);
    for (size_t n = 0; n <= cfg.size(); n++) readConfig(cfg.substr(0, n));
    for (size_t n = 0; n <= bom.size() + 20; n++) readConfig((bom + cfg).substr(0, n));
    std::string big;
    while (big.size() < 1500) big += cfg;
    std::mt19937 rnd(751);
    for (int i = 0; i < 6000; i++) {
        std::string s = i % 12 < 6 ? big : bom + big;
        const size_t at = rnd() % s.size();
        switch (i % 6) {
        case 0: // 8 バイトを書き換える
            for (int k = 0; k < 8; k++) s[rnd() % s.size()] = (char)rnd();
            break;
        case 1: // 512 バイト分がでたらめ
            for (size_t k = at; k < s.size() && k < at + 512; k++) s[k] = (char)rnd();
            break;
        case 2: // 512 バイト分が 0
            for (size_t k = at; k < s.size() && k < at + 512; k++) s[k] = 0;
            break;
        case 3: // 全部でたらめ
            s.resize(rnd() % 3000);
            for (char& c : s) c = (char)rnd();
            break;
        case 4: // 長い値
            if (const size_t eq = s.find('=', at); eq != s.npos) {
                const size_t n = rnd() % 700; // 引数の中で 2 回呼ぶと、順がコンパイラで変わる
                const char c = "0a,:-#\t"[rnd() % 7];
                s.insert(eq + 1, n, c);
            }
            break;
        case 5: // キーを残して、値のどこかの 1 文字を書き換える (全部の行で)
            for (size_t eq = s.find('='); eq != s.npos; eq = s.find('=', eq + 1)) {
                const size_t end = s.find('\n', eq), n = (end == s.npos ? s.size() : end) - eq - 1;
                if (n == 0) continue;
                const size_t k = eq + 1 + rnd() % n;
                const unsigned v = rnd();
                s[k] = v & 1 ? "0a,:-# \t"[v >> 1 & 7] : (char)(v >> 8);
            }
            break;
        }
        readConfig(s);
    }
    for (long n : {results[(int)SettingResult::BAD_VALUE], results[(int)SettingResult::IGNORED_NAME]}) CHECK_EQ(n > 1000, 1);
}

void testChoice() {
    const std::string sel = "gr2\nonce\n";
    for (size_t n = 0; n <= sel.size(); n++) {
        const Choice c = readChoice(sel.substr(0, n));
        CHECK_EQ(c.ok, 1);
        CHECK_EQ(c.name == sel.substr(0, n < 3 ? n : 3), 1);
        CHECK_EQ(c.once, n >= 8); // once の最後の字まで
    }
    CHECK_EQ(readChoice("\xef\xbb\xbf" + sel).name == "gr2", 1);
    CHECK_EQ(readChoice(std::string(PROFILE_NAME_MAX, 'a')).ok, 1);
    CHECK_EQ(readChoice(std::string(PROFILE_NAME_MAX + 1, 'a')).ok, 0);
    std::mt19937 rnd(752);
    for (int i = 0; i < 20000; i++) {
        std::string s = sel;
        if (i % 3 == 0) {
            for (int k = 0; k < 3; k++) s[rnd() % s.size()] = (char)rnd();
        } else {
            s.resize(rnd() % 600);
            for (char& c : s) c = i % 3 == 1 ? (char)rnd() : "ab\n\r o"[rnd() % 6];
        }
        readChoice(s);
    }
}

} // namespace

int main() {
    testConfig();
    testChoice();
    return finish();
}
