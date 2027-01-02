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

// 走査で見えた電波の様子 (#796 の調査用)。周波数ごとにまとめる。SSID と BSSID は持たない
#define PIX68K_WPA_MAX_RADIO 24
struct pix68k_wpa_radio {
    int freq;    // MHz。走査の結果のチャネルの番号から。幅の広い網では中心のことがある
    short count; // 網の数
    short level; // 一番強いもの (dBm)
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
    // つながっている網の電波 (最後の走査の結果から。つながっていなければ freq が 0)
    int freq;               // pix68k_wpa_radio::freq と同じ
    int age;                // その結果が何秒前のものか
    unsigned char ht[2];    // HT Operation の初めの 2 バイト (主チャネル、幅の向き)。なければ 0
    unsigned char vht[3];   // VHT Operation の初めの 3 バイト (幅、中心 0、中心 1)
    unsigned char has_vht;
    int radio_count;
    struct pix68k_wpa_radio radio[PIX68K_WPA_MAX_RADIO];
};

#define PIX68K_WPA_COMPLETED 9

// 写し (いつでも読める。wpa_supplicant が動いていなければ running が 0)
const struct pix68k_wpa_snapshot* pix68k_wpa_get(void);
// 走査を頼む (つながっているときか、つなぐ相手を探しているときに行う)
void pix68k_wpa_request_scan(void);
// 測るだけの走査を頼む (つながっているときだけ。結果で網を選び直さない)
void pix68k_wpa_request_measure(void);
// 設定のファイルを読み直して、つなぎ直すよう頼む
void pix68k_wpa_request_reload(void);

// Wi-Fi の送信の待ち行列 (addon/wlan/ether4330.c。tools/circle_wlan_patch.sh が足す)。数えるのは前に読んでから
struct pix68k_wlan_tx {
    unsigned queued;     // 今、待っているフレーム
    unsigned max_queued; // 待っていた数の最大
    unsigned credit;     // 今、送ってよい残りの数 (チップが知らせる枠)
    unsigned stopped;    // 今、チップが送信を止めている (fcmask)
    unsigned sent;       // 送ったフレーム
    unsigned no_credit;  // 待っているフレームがあるのに枠がなくて止まった回数
    unsigned flow_off;   // 待っているフレームがあるのにチップに止められた回数
    unsigned max_stall;  // 止まってから次に送れるまでの最長 (ミリ秒、10 刻み。続いているものも含む)
};
void pix68k_wlan_tx_take(struct pix68k_wlan_tx* t);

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
