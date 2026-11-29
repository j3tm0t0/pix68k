// Wi-Fi の様子と走査の結果 (#449)。設定メニューの Wi-Fi のページ (platform/menu_wifi.h) と、ベアメタル版のネットワークの口
// (baremetal/host_net.h) の間で受け渡す。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stdint.h>

#include "platform/wifi_cfg_edit.h"

namespace platform {

// 網の暗号の種類 (platform/wifi_wpa.h の pix68k_wpa_security と同じ値)
enum WifiSecurity : uint8_t { WIFI_SEC_OPEN = 0, WIFI_SEC_WEP = 1, WIFI_SEC_PSK = 2, WIFI_SEC_PMF = 3, WIFI_SEC_SAE = 4, WIFI_SEC_EAP = 5 };

struct WifiScanEntry {
    uint8_t ssid[WIFI_SSID_MAX] = {};
    uint8_t ssidLen = 0;
    uint8_t security = WIFI_SEC_OPEN;
    int16_t level = 0; // dBm
};

// Wi-Fi の様子
struct WifiState {
    bool live = false;          // いま Wi-Fi で動いている (走査とつなぎ直しができる)
    bool restartHelps = false;  // live でない理由が、wifi=on にして Restart すれば直るもの
    const char* reason = "";    // live でない理由 (短い英語)
    bool connected = false;     // 網につながっている
    bool scanning = false;
    uint8_t ssid[WIFI_SSID_MAX] = {};
    uint8_t ssidLen = 0;
    int level = 0;              // dBm (分からなければ 0)
    uint32_t ip = 0;            // 192.168.1.27 なら 0xc0a8011b (まだなければ 0)
    unsigned connectedSeq = 0;  // つながるたびに増える (つなぎ直しが済んだかを見る)
    unsigned reloadSeq = 0;     // wifi.cfg を読み直すたびに増える
    bool reloadFailed = false;  // 最後の読み直しで wifi.cfg を読めなかった (前の設定のまま)
};

} // namespace platform
