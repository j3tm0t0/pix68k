// Wi-Fi (#407、試作。ベアメタル版の Pi 3 / Zero 2 W (#425)、Pi 4 / Pi 400、Pi 5 (#436) で、PIX68K_WIFI=1 でビルドしたカーネルだけ) のファイルの場所と、HTTP から
// 触らせないファイルの判定。SSID とパスワードは WIFI_CONFIG_FILE に平文で置く。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <string.h>

#include "platform/net_files.h"

namespace platform {

static constexpr const char* WIFI_CONFIG_FILE = "/pix68k/wifi.cfg"; // wpa_supplicant.conf の書き方
// brcmfmac*-sdio.bin / .txt / .clm_blob。ここになければ /pix68k/ の直下から読む (#451。tools/circle_wlan_patch.sh の 6)
static constexpr const char* WIFI_FIRMWARE_DIR = "/pix68k/wifi/";
// 設定メニュー (#449) が wifi.cfg を置き換えるときの書きかけ (platform/file_replace.h)。名前が wifi.cfg で始まるので、HTTP から
// 読めない (wifiSecretName())
static constexpr const char* WIFI_CONFIG_TMP = "/pix68k/wifi.cfg.new";
// wifi.cfg がないときに残っていた書きかけの wifi.cfg.new を、名前を替えて残すところ (#449)
static constexpr const char* WIFI_CONFIG_BAD = "/pix68k/wifi.cfg.bad";

// HTTP (/files、/sha256) で読ませず、書かせないファイルか (消すのは、試験のあとで SD カードから除くために許す)。path は
// ドライブの中のパス。/pix68k の wifi.cfg と、名前がそれで始まるもの (.part、.old、エディタの控えなど)。
// Bluetooth のパッドのリンクキーを入れた /pix68k/bt_keys.txt と、その書き換えの途中の bt_keys.new (#525) も同じ扱いにする。
// 書いた名前だけで決まるときの答え。UNKNOWN なら、別名かもしれないので SD カードを引いて決める (wifiSecretFile())。
// FatFs が書いた名前と違う名前のファイルを開くのは、短い名前 (WIFI~1.CFG など。長い名前と大文字と小文字のほかで違えば必ず ~ が
// 付く) と、ASCII 以外の字を大文字に直すとき (ı → I) だけ。ほかの名前への要求は、SD カードを読めないときも変わらない
inline ImageCheck wifiSecretName(const char* path) {
    static const char kName[] = "/PIX68K/WIFI.CFG", kBtKeys[] = "/PIX68K/BT_KEYS."; // bt_keys.txt と、書き換えの途中の bt_keys.new
    char c[300];
    if (!normalizePath(path, c, sizeof c, true)) return ImageCheck::UNKNOWN;
    if (strncmp(c, kName, sizeof kName - 1) == 0) return ImageCheck::IN_USE;
    if (strncmp(c, kBtKeys, sizeof kBtKeys - 1) == 0) return ImageCheck::IN_USE;
    for (const char* p = c; *p; p++)
        if (*p == '~' || (*p & 0x80) != 0) return ImageCheck::UNKNOWN;
    return ImageCheck::FREE;
}

// 上の答えに、ディレクトリエントリの長い名前に直して比べた答えを足したもの。引けず決められなければ UNKNOWN (断る)
template <class Fs> ImageCheck wifiSecretFile(Fs& fs, const char* path) {
    const ImageCheck byName = wifiSecretName(path);
    if (byName != ImageCheck::UNKNOWN) return byName;
    char c[300];
    if (!canonicalPath(fs, path, c, sizeof c)) return ImageCheck::UNKNOWN;
    return wifiSecretName(c) == ImageCheck::IN_USE ? ImageCheck::IN_USE : ImageCheck::FREE;
}

// HTTP の PUT で置き先のディレクトリがないときに、作ってよいディレクトリ (#302、#451)。path は normalizeFilePath() を通したもの
// ("." と ".." はない)。作る順に dirs に入れ、その数を返す (作らないなら 0)。作るのは /pix68k (LAN から起動する機械の SD カード
// には bootcode.bin しかないことがあるので) と /pix68k/wifi (有線で動いている機械に Wi-Fi のファームウェアを置けるように)、
// /pix68k/bt (Bluetooth のファームウェア。#525) だけ。
// ほかは作らない (URL の打ち間違いでディレクトリができないように)
inline int putDirsToMake(const char* path, const char* dirs[2]) {
    static const char kTop[] = "/pix68k/", kWifi[] = "/pix68k/wifi/";
    if (strncmp(path, kTop, sizeof kTop - 1) != 0) return 0;
    const char* name = path + sizeof kTop - 1;
    if (name[0] != 0 && strchr(name, '/') == nullptr) {
        dirs[0] = "/pix68k";
        return 1;
    }
    static const char kBt[] = "/pix68k/bt/";
    const bool bt = strncmp(path, kBt, sizeof kBt - 1) == 0;
    if (!bt && strncmp(path, kWifi, sizeof kWifi - 1) != 0) return 0;
    name = path + (bt ? sizeof kBt : sizeof kWifi) - 1;
    if (name[0] == 0 || strchr(name, '/') != nullptr) return 0;
    dirs[0] = "/pix68k";
    dirs[1] = bt ? "/pix68k/bt" : "/pix68k/wifi";
    return 2;
}

} // namespace platform
