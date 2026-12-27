// 設定メニューの Wi-Fi のページ (#449。platform/menu_wifi.h) のベアメタル版の部分。Wi-Fi を入れたカーネル (PIX68K_WIFI。配布の Pi 3 / 4 / 5 版) だけが
// CKernel::wifiHost() でこれを渡す。Wi-Fi の様子と頼みごとは CHostNet (host_net.cpp) に、wifi.cfg の読み書きは FatFs で行う。
// SSID とパスワードはログに出さない。
#include <circle/string.h>
#include <fatfs/ff.h>

#include "kernel.h"
#include "platform/wifi_config.h"

static const char FromWifiMenu[] = "wifi";

void CWifiMenu::wifiState(platform::WifiState& s) {
    s = platform::WifiState();
    if (m_Kernel.m_pHostNet == nullptr) {
        s.reason = "Wi-Fi needs net=on in pix68k.cfg";
        return;
    }
    m_Kernel.m_pHostNet->GetWifiState(s);
}

int CWifiMenu::wifiScanResults(platform::WifiScanEntry* out, int max) {
    return m_Kernel.m_pHostNet != nullptr ? m_Kernel.m_pHostNet->WifiScanResults(out, max) : 0;
}

bool CWifiMenu::wifiScan() { return m_Kernel.m_pHostNet != nullptr && m_Kernel.m_pHostNet->WifiScan(); }

bool CWifiMenu::wifiReconnect() { return m_Kernel.m_pHostNet != nullptr && m_Kernel.m_pHostNet->WifiReconnect(); }

void CWifiMenu::wifiPageOpen(bool open) {
    if (m_Kernel.m_pHostNet != nullptr) m_Kernel.m_pHostNet->WifiHold(open);
}

bool CWifiMenu::wifiJisKeyboard() const {
    // ZUIKI X68000 Z のキーボードも JIS 配列。Pi 400 の日本語版と同じく、つないでいるどれか 1 台が JIS なら JIS で始める
    // (打っているキーボードは見ない。違うときはページの中で US / JIS を切り替える)
    auto jis = [](platform::KeyLayout l) { return l == platform::KeyLayout::PI400_JP || l == platform::KeyLayout::ZUIKI; };
    if (!m_Kernel.m_KeyLayoutAuto && jis(m_Kernel.m_KeyLayoutCfg)) return true;
    for (int i = 0; i < CKernel::MaxKeyboards; i++)
        if (m_Kernel.m_pKeyboard[i] != nullptr && jis(m_Kernel.m_KeyRemap[i].layout())) return true;
    return false;
}

// wifi.cfg を読む。置き換えの途中で止まっていれば (wifi.cfg がなく wifi.cfg.new がある)、書き終えた写しを読む
bool CWifiMenu::wifiReadConfig(char* buf, size_t size, size_t& len) {
    len = 0;
    const char* drive = m_Kernel.m_BootDrive;
    if (drive == nullptr) return false;
    const char* const names[] = {platform::WIFI_CONFIG_FILE, platform::WIFI_CONFIG_TMP};
    for (const char* name : names) {
        CString path;
        path.Format("%s%s", drive, name);
        FIL f;
        const FRESULT r = f_open(&f, path, FA_READ | FA_OPEN_EXISTING);
        if (r == FR_NO_FILE) continue;
        if (r != FR_OK) return false;
        const FSIZE_t n = f_size(&f);
        UINT got = 0;
        const bool ok = n <= size && f_read(&f, buf, (UINT)n, &got) == FR_OK && got == n;
        f_close(&f);
        if (!ok) return false;
        // 写しは書き終えたものだけを使う (初めて書く途中で止まったものは、ないものとする)
        if (name == platform::WIFI_CONFIG_TMP && !platform::wifiCfgComplete(buf, got)) {
            memset(buf, 0, got);
            return true;
        }
        len = got;
        return true;
    }
    return true; // どちらもない
}

bool CWifiMenu::wifiWriteConfig(const char* text, size_t len, platform::MenuText& msg) {
    const char* drive = m_Kernel.m_BootDrive;
    if (drive == nullptr) {
        msg.add("no boot drive");
        return false;
    }
    CString path, tmp;
    path.Format("%s%s", drive, platform::WIFI_CONFIG_FILE);
    tmp.Format("%s%s", drive, platform::WIFI_CONFIG_TMP);
    bool unknown = false;
    const FRESULT r = CKernel::WriteFileReplacing(path, tmp, text, (unsigned)len, &unknown);
    if (r != FR_OK) {
        m_Kernel.m_Logger.Write(FromWifiMenu, LogWarning, "cannot write %s (FRESULT %d)", (const char*)path, (int)r);
        msg.add(unknown ? platform::SAVE_UNKNOWN_TEXT : "cannot write wifi.cfg");
        return false;
    }
    m_Kernel.m_Logger.Write(FromWifiMenu, LogNotice, "%s written from the settings menu (%u bytes)", (const char*)path,
                            (unsigned)len);
    return true;
}
