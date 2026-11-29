// Circle の wpa_supplicant (addon/wlan/hostap) と pix68k の間の小さな口 (#449。Wi-Fi を入れたカーネルだけ)。
// tools/circle_wlan_patch.sh が、このファイルと tools/circle_wlan/pix68k_wpa.cpp を wpa_supplicant のフォルダに写して
// 一緒にビルドする。
// wpa_supplicant は Circle のタスク (コア 0) で動き、設定を読み直すと中の構造を作り直す。ほかのタスク (主ループの設定
// メニュー) から直接触ると、途中で譲ったところの構造を壊しうるので、頼みごとは旗で渡し、wpa_supplicant のタスクが
// 0.25 秒ごとに見て行う。状態と走査の結果も、そのタスクが写しを作り、主ループは写しだけを読む。
// C++ のどちらの側 (Circle のアドオンと pix68k のカーネル) からも使う。SSID は画面とログに出さない側の責任。
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define PIX68K_WPA_MAX_BSS 32

// 網の暗号の種類 (走査の結果から決める)
enum pix68k_wpa_security {
    PIX68K_WPA_OPEN = 0, // パスワードなし
    PIX68K_WPA_WEP = 1,  // 対応しない
    PIX68K_WPA_PSK = 2,  // WPA / WPA2 のパスワード (対応する)
    PIX68K_WPA_PMF = 3,  // WPA2 だが管理フレームの保護 (PMF) が必須 (対応しない)
    PIX68K_WPA_SAE = 4,  // WPA3 だけ (対応しない)
    PIX68K_WPA_EAP = 5,  // 802.1X (企業向け。対応しない)
};

struct pix68k_wpa_bss {
    unsigned char ssid[32];
    unsigned char ssid_len;
    unsigned char security; // pix68k_wpa_security
    short level;            // dBm
    int freq;               // MHz
};

// wpa_supplicant の様子の写し
struct pix68k_wpa_snapshot {
    unsigned seq;           // 写しを作るたびに増える
    int running;            // wpa_supplicant が設定を読んで動いている
    int state;              // enum wpa_states (WPA_COMPLETED = 9 でつながっている)
    unsigned char ssid[32]; // つないでいる (つなごうとしている) 網
    unsigned char ssid_len;
    int level;              // その網の信号の強さ (dBm。走査の結果から。分からなければ 0)
    int scanning;           // 走査している
    unsigned scan_seq;      // 走査の結果が入るたびに増える
    unsigned connected_seq; // つながるたびに増える (WPA_COMPLETED になったとき)
    unsigned reload_seq;    // 設定を読み直すたびに増える
    int reload_failed;      // 最後の読み直しで設定を読めなかった (前の設定のまま)
    int bss_count;          // 見つけた網 (SSID ごとに 1 つ、強いもの。SSID を出さない AP は除く)
    struct pix68k_wpa_bss bss[PIX68K_WPA_MAX_BSS];
};

#define PIX68K_WPA_COMPLETED 9

// 写し (いつでも読める。wpa_supplicant が動いていなければ running が 0)
const struct pix68k_wpa_snapshot* pix68k_wpa_get(void);
// 走査を頼む (つながっているときか、つなぐ相手を探しているときに行う)
void pix68k_wpa_request_scan(void);
// 設定のファイルを読み直して、つなぎ直すよう頼む
void pix68k_wpa_request_reload(void);

// 以下は wpa_supplicant の側 (main_circle.cpp) が呼ぶ。global は struct wpa_global* (止まるときは 0)
void pix68k_wpa_attach(void* global);

// Circle の DHCP の口 (lib/net/dhcpclient.cpp。tools/circle_wlan_patch.sh が足す)。1 にすると、アドレスを捨てて
// 取り直す (別の網につなぎ直したとき)。取り直し始めたら 0 に戻る
extern volatile int pix68k_dhcp_restart;

// Circle の ARP の口 (lib/net/arphandler.cpp。tools/circle_wlan_patch.sh が足す)。1 にすると、ネットワークのタスクが
// 次に ARP を処理するときに、覚えている MAC アドレスを捨てて 0 に戻す (別の網につなぎ直したとき)
extern volatile int pix68k_arp_flush;

#ifdef __cplusplus
}
#endif
