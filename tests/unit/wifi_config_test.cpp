// platform/wifi_config.h (HTTP から Wi-Fi の設定のファイルに触らせない) のテスト
#include "platform/wifi_channel.h"
#include "platform/wifi_config.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

using namespace platform;

namespace {
// 短い名前でも引けるディレクトリ: /pix68k (PIX68K)、/pix68k/wifi.cfg (短い名前は WIFI~1.CFG と PW~1.X)、/pix68k/wifi.cfg.part
struct Fs {
    bool error = false;
    NameLookup longName(const char* path, char* out, size_t size) {
        if (error) return NameLookup::ERROR;
        struct { const char *name, *real; } static const k[] = {
            {"/pix68k", "pix68k"}, {"/PIX68~1", "pix68k"}, {"/pix68k/WIFI~1.CFG", "wifi.cfg"}, {"/pix68k/PW~1.X", "Wifi.Cfg.part"},
            {"/pix68k/wifi.cfg", "wifi.cfg"}, {"/pix68k/w\xc4\xb1" "fi.cfg", "wifi.cfg"}, {"/pix68k/pix68k.cfg", "pix68k.cfg"}, {"/pix68k/wifi", "wifi"},
        };
        for (const auto& e : k)
            if (samePathNoCase(e.name, path)) {
                if (strlen(e.real) >= size) return NameLookup::ERROR;
                strcpy(out, e.real);
                return NameLookup::FOUND;
            }
        return NameLookup::MISSING;
    }
};
} // namespace

int main() {
    Fs fs;
    static const char* const secret[] = {"/pix68k/wifi.cfg", "/PIX68K/WIFI.CFG", "//pix68k//./wifi.cfg", "/pix68k/../pix68k/wifi.cfg",
                                         "/pix68k/wifi.cfg.part", "/pix68k/wifi.cfg.old", "/pix68k/wifi.cfg~", "/pix68k/wifi.cfg. ",
                                         "\\pix68k\\wifi.cfg", "SD:/pix68k/wifi.cfg", "/pix68k/WIFI~1.CFG", "/PIX68~1/wifi~1.cfg",
                                         "/pix68k/pw~1.x", "/pix68k./wifi.cfg", "/pix68k /wifi.cfg", ("/pix68k/w\xc4\xb1" "fi.cfg")};
    for (const char* s : secret) {
        if (wifiSecretFile(fs, s) != ImageCheck::IN_USE) printf("  %s\n", s);
        CHECK_EQ(wifiSecretFile(fs, s) == ImageCheck::IN_USE, true);
    }
    static const char* const open[] = {"/", "/pix68k", "/pix68k/pix68k.cfg", "/pix68k/wifi", "/pix68k/wifi/brcmfmac43456-sdio.bin", "/wifi.cfg",
                                       "/pix68k/new.xdf"};
    for (const char* s : open) CHECK_EQ(wifiSecretFile(fs, s) == ImageCheck::FREE, true);
    // SD カードを読めなければ決められない (名前だけで分かるものは断る)
    fs.error = true;
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/pw~1.x") == ImageCheck::UNKNOWN, true);
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/wifi.cfg") == ImageCheck::IN_USE, true);
    // 設定メニュー (#449) の書きかけ
    CHECK_EQ(wifiSecretFile(fs, WIFI_CONFIG_TMP) == ImageCheck::IN_USE, true);
    CHECK_EQ(wifiSecretFile(fs, WIFI_CONFIG_BAD) == ImageCheck::IN_USE, true);
    // Bluetooth のパッドのリンクキー (#525)
    fs.error = false;
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/bt_keys.txt") == ImageCheck::IN_USE, true);
    CHECK_EQ(wifiSecretFile(fs, "/PIX68K/BT_KEYS.TXT.old") == ImageCheck::IN_USE, true);
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/bt_keys.new") == ImageCheck::IN_USE, true);
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/bt_keysx.txt") == ImageCheck::FREE, true);
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/bt/BCM4345C5.hcd") == ImageCheck::FREE, true);
    fs.error = true;
    // 別名になりえない名前は、読めなくても今までと同じ
    CHECK_EQ(wifiSecretFile(fs, "/pix68k/pix68k.cfg") == ImageCheck::FREE, true);

    // PUT で作ってよいディレクトリ (#302、#451): /pix68k と /pix68k/wifi だけ
    const char* dirs[2] = {nullptr, nullptr};
    CHECK_EQ(putDirsToMake("/pix68k/pix68k.cfg", dirs), 1);
    CHECK_EQ(strcmp(dirs[0], "/pix68k"), 0);
    CHECK_EQ(putDirsToMake("/pix68k/wifi", dirs), 1); // /pix68k の直下のファイル
    CHECK_EQ(putDirsToMake("/pix68k/bt/BCM4345C5.hcd", dirs), 2);
    CHECK_EQ(strcmp(dirs[1], "/pix68k/bt"), 0);
    CHECK_EQ(putDirsToMake("/pix68k/bt/x/y", dirs), 0);
    CHECK_EQ(putDirsToMake("/pix68k/bt", dirs), 1);
    CHECK_EQ(putDirsToMake("/pix68k/wifi/brcmfmac43456-sdio.bin", dirs), 2);
    CHECK_EQ(strcmp(dirs[0], "/pix68k"), 0);
    CHECK_EQ(strcmp(dirs[1], "/pix68k/wifi"), 0);
    CHECK_EQ(putDirsToMake("/pix68k/wifi/brcmfmac43436s-sdio.txt", dirs), 2);
    static const char* const none[] = {"/", "/pix68k", "/pix68k/", "/pix68k/wifi/", "/pix68k/wifi/a/b", "/pix68k/disk/a.xdf",
                                       "/pix68k/WIFI/a.bin", "/pix68k/wifi2/a.bin", "/pix68k/wifix/a.bin", "/wifi/a.bin",
                                       "/PIX68K/a.bin", "/other/pix68k/a.bin", "/pix68k/a/b/c"};
    for (const char* s : none) {
        if (putDirsToMake(s, dirs) != 0) printf("  %s\n", s);
        CHECK_EQ(putDirsToMake(s, dirs), 0);
    }
    // AP のチャネルと幅 (#796)
    const struct { uint8_t ht[2]; int vht[3]; int channel, freq, width, low, high; } kCh[] = {
        {{0, 0}, {-1, 0, 0}, 0, 0, 0, 0, 0},
        {{13, 0}, {-1, 0, 0}, 13, 2472, 20, 2462, 2482},
        {{6, 7}, {-1, 0, 0}, 6, 2437, 40, 2407, 2447},      // 下に副チャネル
        {{36, 5}, {0, 0, 0}, 36, 5180, 40, 5170, 5210},     // VHT だが 40MHz
        {{36, 5}, {1, 42, 0}, 36, 5180, 80, 5170, 5250},
        {{48, 7}, {1, 42, 0}, 48, 5240, 80, 5170, 5250},
        {{36, 5}, {1, 42, 50}, 36, 5180, 160, 5170, 5330},
        {{36, 5}, {2, 50, 0}, 36, 5180, 160, 5170, 5330},   // 古い書き方
        {{36, 5}, {1, 42, 155}, 36, 5180, 160, 5170, 5250}, // 80+80 は初めの 80MHz
        {{36, 1}, {-1, 0, 0}, 36, 5180, 20, 5170, 5190},    // 幅の印がない
        {{200, 5}, {1, 42, 0}, 0, 0, 0, 0, 0},
    };
    for (const auto& t : kCh) {
        const uint8_t vht[3] = {(uint8_t)t.vht[0], (uint8_t)t.vht[1], (uint8_t)t.vht[2]};
        const WifiChannel c = wifiChannel(t.ht, t.vht[0] < 0 ? nullptr : vht);
        CHECK_EQ(c.channel, t.channel);
        CHECK_EQ(c.freq, t.freq);
        CHECK_EQ(c.width, t.width);
        CHECK_EQ(c.low, t.low);
        CHECK_EQ(c.high, t.high);
    }
    return finish();
}
