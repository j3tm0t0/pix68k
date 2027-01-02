// pix68k と Circle の wpa_supplicant の間の口 (#449)。説明は src/platform/wifi_wpa.h。
// tools/circle_wlan_patch.sh が wpa_supplicant のフォルダに写し、Makefile.circle に足してビルドする (Wi-Fi 版だけ)。
// SSID、パスワード、鍵はログに出さない。
extern "C" {

#include "includes.h"

#include "common.h"
#include "common/defs.h"
#include "common/ieee802_11_defs.h"
#include "common/wpa_common.h"
#include "drivers/driver.h"
#include "utils/eloop.h"
#include "utils/list.h"
#include "wpa_supplicant_i.h"
#include "bss.h"
#include "config.h"
#include "scan.h"

}

#include "pix68k_wifi_wpa.h"

static_assert(WPA_COMPLETED == PIX68K_WPA_COMPLETED, "enum wpa_states changed");

namespace {

struct wpa_global* s_global = nullptr;
pix68k_wpa_snapshot s_snap;
volatile int s_reqScan = 0, s_reqReload = 0, s_reqMeasure = 0;
int s_lastState = -1;
bool s_polling = false;

// 走査の結果の網の暗号の種類
unsigned char Security(const struct wpa_bss* bss) {
    const u8* rsn = wpa_bss_get_ie(bss, WLAN_EID_RSN);
    if (rsn != nullptr) {
        struct wpa_ie_data d;
        if (wpa_parse_wpa_ie_rsn(rsn, 2 + rsn[1], &d) != 0) return PIX68K_WPA_PSK; // 読めなければ試させる
        const int psk = WPA_KEY_MGMT_PSK | WPA_KEY_MGMT_PSK_SHA256 | WPA_KEY_MGMT_FT_PSK;
        if (d.key_mgmt & psk) return (d.capabilities & WPA_CAPABILITY_MFPR) ? PIX68K_WPA_PMF : PIX68K_WPA_PSK;
        if (d.key_mgmt & (WPA_KEY_MGMT_SAE | WPA_KEY_MGMT_FT_SAE)) return PIX68K_WPA_SAE;
        return PIX68K_WPA_EAP;
    }
    if (wpa_bss_get_vendor_ie(bss, WPA_IE_VENDOR_TYPE) != nullptr) return PIX68K_WPA_PSK; // WPA (1)
    if (bss->caps & IEEE80211_CAP_PRIVACY) return PIX68K_WPA_WEP;
    return PIX68K_WPA_OPEN;
}

// つながっている網の電波と、周波数ごとの様子 (SSID と BSSID は写さない)
void FillRadio(struct wpa_supplicant* wpa_s) {
    pix68k_wpa_snapshot& s = s_snap;
    s.freq = s.age = 0;
    s.has_vht = 0;
    os_memset(s.ht, 0, sizeof s.ht);
    os_memset(s.vht, 0, sizeof s.vht);
    const struct wpa_bss* cur = wpa_s->current_bss;
    if (cur != nullptr && s.state == PIX68K_WPA_COMPLETED) {
        s.freq = cur->freq;
        struct os_reltime now;
        os_get_reltime(&now);
        s.age = (int)(now.sec - cur->last_update.sec);
        const u8* ht = wpa_bss_get_ie(cur, WLAN_EID_HT_OPERATION);
        if (ht != nullptr && ht[1] >= sizeof s.ht) os_memcpy(s.ht, ht + 2, sizeof s.ht);
        const u8* vht = wpa_bss_get_ie(cur, WLAN_EID_VHT_OPERATION);
        if (vht != nullptr && vht[1] >= sizeof s.vht) {
            os_memcpy(s.vht, vht + 2, sizeof s.vht);
            s.has_vht = 1;
        }
    }
    int n = 0;
    struct wpa_bss* bss;
    dl_list_for_each(bss, &wpa_s->bss, struct wpa_bss, list) {
        int i = 0;
        while (i < n && s.radio[i].freq != bss->freq) i++;
        if (i == PIX68K_WPA_MAX_RADIO) continue;
        pix68k_wpa_radio& r = s.radio[i];
        if (i == n) {
            n++;
            r.freq = bss->freq;
            r.count = 0;
            r.level = -32768;
        }
        r.count++;
        if ((short)bss->level > r.level) r.level = (short)bss->level;
    }
    s.radio_count = n;
}

void Fill(struct wpa_supplicant* wpa_s) {
    pix68k_wpa_snapshot& s = s_snap;
    s.running = 1;
    s.state = (int)wpa_s->wpa_state;
    if (s.state == PIX68K_WPA_COMPLETED && s_lastState != PIX68K_WPA_COMPLETED) s.connected_seq++;
    s_lastState = s.state;
    s.ssid_len = 0;
    s.level = 0;
    if (wpa_s->current_ssid != nullptr && wpa_s->current_ssid->ssid != nullptr && wpa_s->current_ssid->ssid_len <= 32) {
        os_memcpy(s.ssid, wpa_s->current_ssid->ssid, wpa_s->current_ssid->ssid_len);
        s.ssid_len = (unsigned char)wpa_s->current_ssid->ssid_len;
    }
    // driver_circle.cpp は RSSI (16 ビットの符号付き) を符号を広げずに入れるので、16 ビットに戻す
    if (wpa_s->current_bss != nullptr) s.level = (short)wpa_s->current_bss->level;
    s.scanning = wpa_s->scanning;
    s.scan_seq = wpa_s->bss_update_idx;
    // SSID ごとに一番強いものを残す。入りきらなければ一番弱いものと入れ替える
    int n = 0;
    struct wpa_bss* bss;
    dl_list_for_each(bss, &wpa_s->bss, struct wpa_bss, list) {
        if (bss->ssid_len == 0 || bss->ssid_len > 32) continue;
        bool zero = true;
        for (size_t i = 0; i < bss->ssid_len && zero; i++) zero = bss->ssid[i] == 0;
        if (zero) continue; // SSID を隠した AP (0 で埋めたもの)
        int found = -1;
        for (int i = 0; i < n && found < 0; i++)
            if (s.bss[i].ssid_len == bss->ssid_len && os_memcmp(s.bss[i].ssid, bss->ssid, bss->ssid_len) == 0) found = i;
        if (found < 0 && n < PIX68K_WPA_MAX_BSS) {
            found = n++;
            s.bss[found].level = -32768;
        } else if (found < 0) {
            int weakest = 0;
            for (int i = 1; i < n; i++)
                if (s.bss[i].level < s.bss[weakest].level) weakest = i;
            if (s.bss[weakest].level >= (short)bss->level) continue;
            found = weakest;
            s.bss[found].level = -32768;
        }
        if ((short)bss->level <= s.bss[found].level) continue;
        os_memcpy(s.bss[found].ssid, bss->ssid, bss->ssid_len);
        s.bss[found].ssid_len = (unsigned char)bss->ssid_len;
        s.bss[found].level = (short)bss->level;
        s.bss[found].freq = bss->freq;
        s.bss[found].security = Security(bss);
    }
    s.bss_count = n;
    FillRadio(wpa_s);
    s.seq++;
}

void Poll(void* eloop_ctx, void* timeout_ctx) {
    (void)eloop_ctx;
    (void)timeout_ctx;
    struct wpa_supplicant* wpa_s = s_global != nullptr ? s_global->ifaces : nullptr;
    if (wpa_s != nullptr) {
        if (s_reqReload) {
            s_reqReload = 0;
            s_snap.reload_failed = wpa_supplicant_reload_configuration(wpa_s) != 0;
            s_snap.reload_seq++;
        }
        if (s_reqScan) {
            s_reqScan = 0;
            // ctrl_iface.c の SCAN と同じ条件 (つないでいる途中は走査しない)
            if (!wpa_s->scanning && !wpa_s->sched_scanning &&
                (wpa_s->wpa_state <= WPA_SCANNING || wpa_s->wpa_state == WPA_COMPLETED)) {
                if (wpa_s->scan_res_handler == scan_only_handler) wpa_s->scan_res_handler = nullptr; // 前の測るだけの走査が失敗していた
                wpa_s->normal_scans = 0;
                wpa_s->scan_req = wpa_supplicant::MANUAL_SCAN_REQ;
                wpa_supplicant_req_scan(wpa_s, 0, 0);
            }
        }
        if (s_reqMeasure) {
            s_reqMeasure = 0;
            // 測るだけ: scan_only_handler なら、結果を見て網を選び直さない (ctrl_iface.c の SCAN TYPE=ONLY と同じ)
            if (!wpa_s->scanning && !wpa_s->sched_scanning && wpa_s->wpa_state == WPA_COMPLETED) {
                wpa_s->scan_res_handler = scan_only_handler;
                wpa_s->normal_scans = 0;
                wpa_s->scan_req = wpa_supplicant::MANUAL_SCAN_REQ;
                wpa_supplicant_req_scan(wpa_s, 0, 0);
            }
        }
        Fill(wpa_s);
    }
    eloop_register_timeout(0, 250000, Poll, nullptr, nullptr);
}

} // namespace

extern "C" {

const struct pix68k_wpa_snapshot* pix68k_wpa_get(void) { return &s_snap; }

void pix68k_wpa_request_scan(void) { s_reqScan = 1; }

void pix68k_wpa_request_measure(void) { s_reqMeasure = 1; }

void pix68k_wpa_request_reload(void) { s_reqReload = 1; }

void pix68k_wpa_attach(void* global) {
    s_global = (struct wpa_global*)global;
    if (s_global == nullptr) {
        s_snap.running = 0;
        s_snap.seq++;
        if (s_polling) eloop_cancel_timeout(Poll, nullptr, nullptr);
        s_polling = false;
        return;
    }
    if (!s_polling) eloop_register_timeout(0, 0, Poll, nullptr, nullptr);
    s_polling = true;
}

}
