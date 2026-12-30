// 起動の組み合わせ (pix68k-<名前>.cfg) のベアメタル版の部分 (#231。決まりは platform/boot_profile.h)。
//
// 流れ (ReadConfig() から ChooseProfile() を呼ぶ。X68000 を用意する前):
//   1. /pix68k の pix68k-*.cfg を一覧にする (ListProfiles())。1 つもなければ何もしない (今までどおり pix68k.cfg だけ)
//   2. /pix68k/profile.sel を読む。2 行目が once (POST /reboot?profile= か設定メニューの Boot profile で頼まれた) なら、メニューを出さずに
//      その組み合わせにし、once を消して書き直す
//   3. そうでなければ、HDMI にメニューを出す (RunBootMenu())。USB の装置は、ふだんは X68000 を動かし始めてから探すが、
//      メニューのキーボードとゲームパッドのため、ここで探す。メニューの間はログを画面に出さない
//   4. 前回と違うものを選んだら profile.sel を書く (SD カードに書くのは、選び直したときと頼まれたときだけ)
// autotype= は、X68000 を動かし始めてから主ループで打つ (StartAutoType()、ServiceAutoType())。
#include <circle/bcmframebuffer.h>
#include <circle/startup.h>
#include <circle/string.h>
#include <circle/util.h>

#include "kernel.h"

static const char FromProfile[] = "profile";

static uint32_t NowMs() { return (uint32_t)(CTimer::GetClockTicks64() / (CLOCKHZ / 1000)); }

static platform::ProfileFound FindFile(const char* drive, const char* name, bool tmp, FRESULT& r) {
    using platform::ProfileFound;
    char file[64];
    r = FR_INVALID_NAME;
    if (!platform::profileFileName(name, file, sizeof file, tmp)) return ProfileFound::UNKNOWN;
    CString path;
    path.Format("%s/pix68k/%s", drive, file);
    FILINFO fi;
    r = f_stat(path, &fi);
    if (r == FR_NO_FILE || r == FR_NO_PATH) return ProfileFound::NO;
    return r == FR_OK && !(fi.fattrib & AM_DIR) ? ProfileFound::YES : ProfileFound::UNKNOWN;
}

// 組み合わせのファイルがあるか (pix68k-<名前>.cfg か、保存の途中で止まって残った pix68k-<名前>.new。
// LoadConfigText() は .cfg がなければ .new を読む)。一覧の上限 (PROFILE_MAX) とは関係なく、ファイルを直接見る
bool CKernel::ProfileFileExists(const char* name) {
    FRESULT r;
    return FindFile(m_BootDrive, name, false, r) == platform::ProfileFound::YES || FindFile(m_BootDrive, name, true, r) == platform::ProfileFound::YES;
}

// 新しく保存する前に調べる。.cfg と .new のどちらかでも、SD カードを読めないか、同じ名前のフォルダがあれば UNKNOWN
// (その名前では保存しない。置き換えると .new を消すので、.cfg があっても .new を見る)
platform::ProfileFound CKernel::FindProfileFile(const char* name) {
    using platform::ProfileFound;
    ProfileFound found = ProfileFound::NO;
    for (int tmp = 0; tmp < 2; tmp++) {
        FRESULT r;
        const ProfileFound f = FindFile(m_BootDrive, name, tmp != 0, r);
        if (f == ProfileFound::UNKNOWN) {
            m_Logger.Write(FromProfile, LogWarning, "pix68k-%s.%s: %s (FRESULT %d)", name, tmp ? "new" : "cfg", r == FR_OK ? "is a folder" : "cannot check", (int)r);
            return f;
        }
        if (f == ProfileFound::YES) found = f;
    }
    return found;
}

// /pix68k の pix68k-<名前>.cfg を list に入れる (題はファイルの 1 行目)。保存の途中で止まって
// pix68k-<名前>.new だけが残っている組み合わせも入れる (選べば .new を読み、次に保存したときに .cfg に戻る)
// 読めなければ (フォルダを開けない、メモリが足りない) false
bool CKernel::ListProfiles(platform::ProfileList& list) {
    CString dirPath;
    dirPath.Format("%s/pix68k", m_BootDrive);
    static const char* const kPatterns[] = {"pix68k-*.cfg", "pix68k-*.new"};
    bool full = false, readable = true;
    for (const char* pattern : kPatterns) {
        DIR dir;
        FILINFO info;
        FRESULT r = f_findfirst(&dir, &info, dirPath, pattern);
        if (r != FR_OK) {
            readable = false;
            continue;
        }
        for (; !full && r == FR_OK && info.fname[0] != 0; r = f_findnext(&dir, &info)) {
            KeepAlive();
            if (info.fattrib & AM_DIR) continue;
            char name[platform::PROFILE_NAME_MAX + 1];
            bool tmp = false;
            if (!platform::profileNameFromFile(info.fname, name, sizeof name, &tmp)) {
                m_Logger.Write(FromProfile, LogWarning, "%s: not used (the name is letters, digits, - and _, up to %d)",
                               info.fname, platform::PROFILE_NAME_MAX);
                continue;
            }
            CString path;
            path.Format("%s/%s", (const char*)dirPath, info.fname);
            if (tmp) {
                // .cfg もあれば .new は書きかけなので見ない
                char cfg[64];
                CString cfgPath;
                platform::profileFileName(name, cfg, sizeof cfg);
                cfgPath.Format("%s/%s", (const char*)dirPath, cfg);
                FILINFO fi;
                if (f_stat(cfgPath, &fi) == FR_OK) continue;
                m_Logger.Write(FromProfile, LogWarning, "%s: only the file being rewritten is left; using it",
                               (const char*)path);
            }
            // 題は 1 行目だけなので、頭の 512 バイトを読む
            char head[512], title[platform::PROFILE_TITLE_MAX + 1] = "";
            bool sjis = false;
            FIL f;
            if (f_open(&f, path, FA_READ) == FR_OK) {
                UINT n = 0;
                // ファイルが読んだ分より長ければ、1 行目が頭の終わりで切れていることがある
                if (f_read(&f, head, sizeof head, &n) == FR_OK)
                    platform::profileTitle(head, n, title, sizeof title, &sjis, f_size(&f) > n);
                f_close(&f);
            }
            if (!list.add(name, title, sjis)) {
                m_Logger.Write(FromProfile, LogWarning, "out of memory; profiles not listed");
                full = true;
            }
        }
        if (r != FR_OK) readable = false;
        f_closedir(&dir);
    }
    if (list.dropped() != 0)
        m_Logger.Write(FromProfile, LogWarning, "more than %d profiles; %d not listed", platform::PROFILE_MAX,
                       list.dropped());
    return readable && !full;
}

// 組み合わせのファイル (.cfg か、保存の途中で残った .new) が 1 つでもあるか (題は読まない)。フォルダを 1 回だけたどり、
// 見つかったところでやめる。ファイルが多いと時間がかかるので、かかった時間をログに出す
bool CKernel::AnyProfile() {
    const uint32_t t0 = NowMs();
    CString dirPath;
    dirPath.Format("%s/pix68k", m_BootDrive);
    DIR dir;
    FILINFO info;
    bool found = false;
    FRESULT r = f_findfirst(&dir, &info, dirPath, "pix68k-*");
    if (r != FR_OK) return false;
    for (; !found && r == FR_OK && info.fname[0] != 0; r = f_findnext(&dir, &info)) {
        KeepAlive();
        char name[platform::PROFILE_NAME_MAX + 1];
        bool tmp = false;
        found = !(info.fattrib & AM_DIR) && platform::profileNameFromFile(info.fname, name, sizeof name, &tmp);
    }
    f_closedir(&dir);
    m_Logger.Write(FromProfile, LogNotice, "looked for boot profiles in %u ms (%s)", (unsigned)(NowMs() - t0), found ? "found" : "none");
    return found;
}

// /pix68k/profile.sel を書く (platform/boot_profile.h の formatProfileChoice())
bool CKernel::WriteProfileChoice(const char* name, bool once) {
    m_SaveUnknown = false;
    char data[platform::PROFILE_NAME_MAX + 16];
    const size_t n = platform::formatProfileChoice(name, once, data, sizeof data);
    if (n == 0) return false;
    MakeBootDir();
    CString path, tmp;
    path.Format("%s/pix68k/%s", m_BootDrive, platform::PROFILE_CHOICE_FILE);
    tmp.Format("%s/pix68k/%s", m_BootDrive, platform::PROFILE_CHOICE_TMP);
    const FRESULT r = WriteFileReplacing(path, tmp, data, (unsigned)n, &m_SaveUnknown);
    if (r != FR_OK) {
        m_Logger.Write(FromProfile, LogWarning, "%s: %s (FRESULT %d)", (const char*)path, m_SaveUnknown ? platform::SAVE_UNKNOWN_TEXT : "write failed", (int)r);
        return false;
    }
    return true;
}

// 起動の組み合わせを決めて m_Profile に入れる (空なら pix68k.cfg だけ)。m_Settings は pix68k.cfg を読んだもの
void CKernel::ChooseProfile() {
    m_Profile[0] = 0;
    // 前回の選択
    char last[platform::PROFILE_NAME_MAX + 1] = "";
    bool once = false;
    {
        // 書き直しの途中で止まって profile.sel がなければ profile.new を読む
        CString path, tmp;
        path.Format("%s/pix68k/%s", m_BootDrive, platform::PROFILE_CHOICE_FILE);
        tmp.Format("%s/pix68k/%s", m_BootDrive, platform::PROFILE_CHOICE_TMP);
        u8* data = nullptr;
        unsigned size = 0;
        if (ReadWithFallback(path, tmp, data, size).result == FR_OK &&
            !platform::parseProfileChoice(data != nullptr ? (const char*)data : "", size, last, sizeof last, once))
            m_Logger.Write(FromProfile, LogWarning, "%s: not a profile name; ignored", (const char*)path);
        delete[] data;
    }
    m_ProfileChoice.setSaved(last);
    // 前回の選択は、組み合わせが PROFILE_MAX を超えても一覧に残す
    platform::ProfileList list;
    list.keep(last);
    ListProfiles(list);
    // once を消せなければ (SD に書けない)、毎回 once の起動になってメニューが出なくなるので、この起動はメニューを出す
    if (once && !WriteProfileChoice(last, false)) {
        m_Logger.Write(FromProfile, LogWarning, "cannot clear the request in %s; showing the menu",
                       platform::PROFILE_CHOICE_FILE);
        once = false;
    }
    if (once) {
        // POST /reboot?profile= か設定メニューの Boot profile で頼まれた起動。メニューを出さずにその組み合わせにする。
        // 一覧 (名前の順で PROFILE_MAX まで) に入っていなくても、ファイルがあれば使う (頼まれたときもファイルの有無で受けた)
        if (last[0] != 0 && !ProfileFileExists(last)) {
            m_Logger.Write(FromProfile, LogWarning, "pix68k-%s.cfg (requested before the restart) not found; using pix68k.cfg",
                           last);
            return;
        }
        const int i = last[0] != 0 ? list.find(last) : -1;
        platform::copyString(m_Profile, sizeof m_Profile, i >= 0 ? list.at(i).name : last);
        m_Logger.Write(FromProfile, LogNotice, "%s (requested before the restart)", m_Profile[0] ? m_Profile : "pix68k.cfg");
        return;
    }
    if (list.count() == 0) return;
    int initial = 0;
    if (last[0] != 0) {
        const int i = list.find(last);
        if (i >= 0) initial = i + 1;
        else m_Logger.Write(FromProfile, LogWarning, "last profile pix68k-%s.cfg not found; using pix68k.cfg", last);
    }
    m_Logger.Write(FromProfile, LogNotice, "%d profile(s); last: %s", list.count(),
                   initial ? list.at(initial - 1).name : "pix68k.cfg");
    const int row = m_Settings.profileWait > 0 ? RunBootMenu(list, initial) : initial;
    const char* chosen = row > 0 ? list.at(row - 1).name : "";
    platform::copyString(m_Profile, sizeof m_Profile, chosen);
    // 前回と違うときだけ書く (大文字と小文字だけの違いも書かない)
    if ((row != initial || (last[0] != 0 && initial == 0)) && WriteProfileChoice(chosen, false))
        m_ProfileChoice.setSaved(chosen);
}

// メニューを出して、選んだ行 (0 は pix68k.cfg、i + 1 は list の i 番目) を返す。
// Ctrl + Alt + Delete なら再起動する (X68000 は動いていないので、書き戻すものはない)
int CKernel::RunBootMenu(const platform::ProfileList& list, int initial) {
    LogBootTime(BootProfile, "boot profile menu");
    // メニューの間はログを画面に出さない (UART と /log には出る)。題の字のために CGROM を先に読む (StartMachine() が使う)
    m_Tee.EnableSecond(false);
    if (m_pBootCgrom == nullptr) m_pBootCgrom = ReadRom("CGROM.DAT", x68k::Machine::CG_SIZE);
    platform::BootMenu menu;
    menu.open(&list, initial, NowMs(), (uint32_t)m_Settings.profileWait * 1000);
    FindRollback();
    menu.setRollback(rollbackVersion());
    DrawBootMenu(menu);
    m_MenuKeyHead = m_MenuKeyTail = 0;
    memset(m_BootMenuHeld, 0, sizeof m_BootMenuHeld);
    m_BootPadBits[0] = m_BootPadBits[1] = 0;
    m_BootPadReports[0] = m_BootPadReports[1] = 0;
    m_BootMenuActive = true;
    // キーボードとゲームパッドのために USB の装置を探す (Pi 3B+ で 2 秒ほど。X68000 を動かし始めてから探すのと同じ
    // ScanUsb()。2 回目からは何もしない)。探している間に過ぎた分は待つ時間に足さないが、探し終えてから 2 秒は待つ
    ScanUsb(false);
    menu.holdUntil(NowMs() + 2000);
    // ゲームパッドは、つないで 0.3 秒以内の最初のレポートを押す前の状態にする (platform::PadStartFilter)
    platform::PadStartFilter pads[2] = {platform::PadStartFilter(CLOCKHZ * 3 / 10),
                                        platform::PadStartFilter(CLOCKHZ * 3 / 10)};
    for (auto& p : pads) p.start(CTimer::GetClockTicks64());
    int shownSeconds = -2, shownCursor = -1, shownAsk = 0, row = -1;
    PauseHdmiGuard(); // ここで電源を切られても、起動の途中で止まったと数えない
    while (row < 0) {
        UpdateUsbDevices();
        KeepAlive();
        if (m_RebootRequest.take()) {
            m_Logger.Write(FromProfile, LogNotice, "restarting (Ctrl+Alt+Delete)");
            if (m_DeploySeconds != 0) FinishDeploy(false);
            PrepareRestart(); // 試している更新なら本採用にする (HTTP のサーバはまだ動いていないので、ほかの更新のタスクはない)
            RestoreHdmiMode();
            reboot();
        }
        if (m_HdmiRevert.due(CTimer::GetClockTicks64())) { // hdmi_mode= が映っていない (RunMachine() と同じ。まだ書き戻すものはない)
            m_Logger.Write(FromProfile, LogWarning, "hdmi_mode: not confirmed in time; restarting");
            if (m_DeploySeconds != 0) FinishDeploy(false);
            PrepareRestart();
            RestoreHdmiMode();
            reboot();
        }
        for (int u; row < 0 && (u = PopMenuKey()) >= 0;) row = menu.key((u8)u);
        for (int s = 0; s < 2 && row < 0; s++) {
            // レポートの数を先に読む (間に最初のレポートが来ても、次の周で基準にする)。つなぎ直すと
            // m_PadAttachTicks が変わり、数とビットは 0 に戻る (kernel.cpp の UpdateUsbDevices()、同じコア 0)
            const unsigned reports = m_BootPadReports[s];
            const uint8_t bits = m_BootPadBits[s];
            uint8_t keys[3];
            const int n = pads[s].keys(m_PadAttachTicks[s], reports, bits, CTimer::GetClockTicks64(), keys);
            for (int i = 0; i < n && row < 0; i++) row = menu.key(keys[i]);
        }
        const uint32_t now = NowMs();
        if (row == platform::BootMenu::ROW_ROLLBACK) {
            // 前の版に戻す (update_menu.cpp)。だめなら理由を出してメニューに戻る
            char buf[64];
            platform::MenuText msg(buf, sizeof buf);
            if (RollBack(msg)) {
                m_Logger.Write(FromProfile, LogNotice, "restarting (%s)", buf);
                if (m_DeploySeconds != 0) FinishDeploy(false);
                RestoreHdmiMode();
                reboot();
            }
            menu.setRollback(rollbackVersion());
            menu.setNote(buf);
            shownCursor = -1;
            row = -1;
        }
        if (row < 0) row = menu.tick(now);
        // 確かめている間と、戻せなかった理由を出している間は、カーソルが動かなくても描き直す
        const int ask = menu.asking() ? (menu.yes() ? 2 : 1) : menu.hasNote() ? 3 : 0;
        if (row < 0 && (menu.secondsLeft(now) != shownSeconds || menu.cursor() != shownCursor || ask != shownAsk)) {
            shownAsk = ask;
            shownSeconds = menu.secondsLeft(now);
            shownCursor = menu.cursor();
            DrawBootMenu(menu);
        }
        if (row < 0) IdleUntil(CTimer::GetClockTicks64() + CLOCKHZ / 100);
    }
    ResumeHdmiGuard();
    m_Logger.Write(FromProfile, LogNotice, "chosen: %s%s", menu.rowName(row), menu.waiting() ? " (timeout)" : "");
    // 決めるのに押したキー (Enter) とボタンを離すまで待つ (X68000 に送らないように。長くても 2 秒)。
    // m_BootPadBits はメニューの間だけ更新されるので、待ち終わるまで m_BootMenuActive を下ろさない
    const u64 t0 = CTimer::GetClockTicks64();
    for (;;) {
        u8 mods, down[32];
        EnterCritical();
        m_KeyMerge.merged(mods, down);
        LeaveCritical();
        bool any = mods != 0 || m_BootPadBits[0] != 0 || m_BootPadBits[1] != 0;
        for (int i = 0; i < 32; i++) any = any || down[i] != 0;
        if (!any || CTimer::GetClockTicks64() - t0 > 2 * CLOCKHZ) break;
        UpdateUsbDevices();
        IdleUntil(CTimer::GetClockTicks64() + CLOCKHZ / 100);
    }
    m_BootMenuActive = false;
    m_MenuKeyHead = m_MenuKeyTail = 0;
    // メニューを消して、ログを画面に戻す
    m_Screen.Write("\x1b[H\x1b[J", 6);
    m_Tee.EnableSecond(true);
    return row;
}

// メニューは画面全体を塗ってから描くので、下書き (MenuCanvas()) に描き終えてから写す (表示中のフレームバッファに描くと、
// 残りの秒を描き直すたびに、塗ってから描き終えるまでメニューが消えてちらつく。#282)。下書きがなければ直接描く
void CKernel::DrawBootMenu(const platform::BootMenu& menu) {
    CBcmFrameBuffer* fb = m_Screen.GetFrameBuffer();
    if (fb == nullptr || fb->GetDepth() != 32) return;
    const unsigned pitch = fb->GetPitch();
    const int sw = (int)m_Screen.GetWidth(), sh = (int)m_Screen.GetHeight();
    u8* const shown = (u8*)(uintptr)fb->GetBuffer();
    u8* const canvas = MenuCanvas();
    menu.draw((uint32_t*)(canvas != nullptr ? canvas : shown), (int)(pitch / 4), sw, sh, NowMs(), m_pBootCgrom,
              m_pBootCgrom ? x68k::Machine::CG_SIZE : 0, 0xff000000u);
    if (canvas != nullptr) platform::copyFrame(shown, pitch, canvas, pitch, sw, sh);
}

// メニューの間のキーボード (USB の割り込みか、割り込みを止めたコア 0)。新しく押したキーをメニューに渡す
void CKernel::BootMenuKeys(u8, const u8 down[32]) {
    for (int b = 0; b < 32; b++) {
        const u8 pressed = (u8)(down[b] & ~m_BootMenuHeld[b]);
        for (int i = 0; i < 8; i++)
            if (pressed & (1u << i)) PushMenuKey((u8)(b * 8 + i));
        m_BootMenuHeld[b] = down[b];
    }
}

// 組み合わせで keyboard= か hat= が変わったら、メニューのためにもうつないだキーボードとゲームパッドに当て直す
void CKernel::ReapplyInputSettings(int keyboard, int hat) {
    if (!m_UsbStarted) return;
    if (m_Settings.keyboard != keyboard)
        for (int s = 0; s < MaxKeyboards; s++)
            if (m_pKeyboard[s] != nullptr) SetupKeyLayout(s, "keyboard= of the profile");
    if (m_Settings.hat != hat)
        for (int s = 0; s < 2; s++)
            if (m_pGamePad[s] != nullptr) m_PadHat[s].reset(HatBase(m_pGamePad[s], m_PadKnown[s]));
}

// POST /reboot?profile= (HTTP のタスク)。次の起動の組み合わせを、この場で profile.sel に once 付きで書く
// (書けなければ WRITE_FAILED か UNKNOWN を返し、HTTP は再起動せずに 500 を返す)。
// name が nullptr (profile= なしの POST /reboot) なら、前に頼まれて、ディスクを書き戻せずに再起動を断った組み合わせを
// 忘れる (profile.sel を前回の選択に書き戻す)
platform::ProfileRequest CKernel::netBootProfile(const char* name) {
    if (name == nullptr) {
        return CancelProfileChoice() ? platform::ProfileRequest::OK : platform::ProfileRequest::UNKNOWN;
    }
    return RequestBootProfile(name, "requested over the network");
}

// 次の起動の組み合わせ (空なら pix68k.cfg だけ) を確かめて、profile.sel に once 付きで書く。who はログに出す
platform::ProfileRequest CKernel::RequestBootProfile(const char* name, const char* who) {
    if (m_BootDrive == nullptr) return platform::ProfileRequest::NO_DRIVE;
    if (name[0] != 0) {
        if (!platform::validProfileName(name)) return platform::ProfileRequest::BAD_NAME;
        if (!ProfileFileExists(name)) return platform::ProfileRequest::NOT_FOUND;
    }
    if (!RequestProfileChoice(name)) return m_ProfileChoice.pending() ? platform::ProfileRequest::UNKNOWN : platform::ProfileRequest::WRITE_FAILED;
    m_Logger.Write(FromProfile, LogNotice, "next boot: %s (%s)", name[0] ? name : "pix68k.cfg", who);
    return platform::ProfileRequest::OK;
}

// autotype= があれば、autotype_wait= 秒たったら打つ (X68000 を動かし始めたときに呼ぶ)
void CKernel::StartAutoType() {
    if (m_Settings.autotype[0] == 0) return;
    char text[platform::AutoTyper::MAX_TEXT];
    const size_t n = platform::unescapeTyped(m_Settings.autotype, strlen(m_Settings.autotype), text, sizeof text);
    m_AutoTyper.start(text, n, NowMs(), (uint32_t)m_Settings.autotypeWait * 1000);
    m_Logger.Write(FromProfile, LogNotice, "autotype: %u characters in %d s", (unsigned)n, m_Settings.autotypeWait);
}

// 主ループから呼ぶ。設定メニューかミキサーを開いている間は打たない
void CKernel::ServiceAutoType() {
    if (!m_AutoTyper.active() || InputToMenu()) return;
    const uint32_t now = NowMs();
    u8 mods, usage;
    while (m_AutoTyper.poll(now, mods, usage)) {
        const u8 keys[6] = {usage, 0, 0, 0, 0, 0};
        if (!netKeyReport(mods, keys)) return;
        m_AutoTyper.ack(now);
    }
    if (!m_AutoTyper.active())
        m_Logger.Write(FromProfile, LogNotice, "autotype: typed %u keys (%u characters skipped)", m_AutoTyper.typed(),
                       m_AutoTyper.skipped());
}
