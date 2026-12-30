// 更新 (#369) で残した前の版に、設定メニューと起動メニューから戻す。戻せるかの判定は platform/update_rollback.h、
// config.txt の書き換えは SwitchConfigKernel() (POST /config/kernel と同じ) だけ
#include <circle/bcmpropertytags.h>
#include <circle/string.h>
#include <circle/util.h>

#include "build_info.h" // tools/build_baremetal.sh が作る
#include "config_switch.h"
#include "kernel.h"
#ifdef PIX68K_OTA
#include <circle/machineinfo.h>
#include <circle/sched/task.h>

#include "ota_net.h"
#endif
#include "platform/sha256.h"

static const char FromUpdate[] = "update";

namespace {
// path を buf に max バイトまで読む。読めない、大きすぎるなら false
bool ReadSmallFile(const char* path, u8* buf, size_t max, size_t& size) {
    FIL f;
    if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return false;
    const FSIZE_t n = f_size(&f);
    UINT got = 0;
    const bool ok = n <= max && f_read(&f, buf, (UINT)n, &got) == FR_OK && got == n;
    f_close(&f);
    size = got;
    return ok;
}
} // namespace

// 戻せる版があるかを SD カードから読み直す (メニューを開くとき)。書かない
void CKernel::FindRollback() {
    m_HasRollback = false;
    if (m_BootDrive == nullptr || strcmp(m_BootDrive, "SD:") != 0) return;
    if (m_pRollbackBuf == nullptr) m_pRollbackBuf = new u8[platform::CONFIG_TXT_MAX + platform::UPDATE_TXT_MAX + CONFIG_SWITCH_BUF];
    u8* const config = m_pRollbackBuf;
    u8* const update = config + platform::CONFIG_TXT_MAX;
    size_t updateSize = 0, configSize = 0;
    if (!ReadSmallFile("SD:/pix68k/update.txt", update, platform::UPDATE_TXT_MAX, updateSize) ||
        !ReadSmallFile("SD:/config.txt", config, platform::CONFIG_TXT_MAX, configSize))
        return;
    const char* why = platform::planRollback((const char*)config, configSize, (const char*)update, updateSize,
                                             netConfigSections(), (unsigned)RASPPI, PIX68K_VERSION, PIX68K_COMMIT, m_Rollback);
    if (why != nullptr) return; // 更新していない (update.txt がない) のと同じく、項目を出さない
    m_HasRollback = true;
}

// 前の版に戻すように config.txt を書き換える。再起動は呼ぶ側
bool CKernel::RollBack(platform::MenuText& msg, bool cancelChoice) {
#ifdef PIX68K_OTA
    // HTTP の POST /update/apply が書いている間は断る (書き込み先の名前に kernel= を向けると、起動に使うカーネルを
    // 書き換えることになる)
    if (OtaBusy()) {
        msg.add("an update is being written; try again later");
        return false;
    }
#endif
    FindRollback(); // メニューを開いてから変わっていないか
    if (!m_HasRollback) {
        msg.add("no previous version");
        return false;
    }
    // ファイルが、更新したときの前の版と同じか
    CString path;
    path.Format("SD:/%s", m_Rollback.to);
    char hex[65] = "";
    FIL f;
    const FRESULT opened = f_open(&f, path, FA_READ | FA_OPEN_EXISTING);
    if (opened == FR_OK) {
        platform::Sha256 hash;
        const FSIZE_t size = f_size(&f);
        FSIZE_t done = 0;
        while (done < size) {
            UINT got = 0;
            if (f_read(&f, m_pRollbackBuf, platform::CONFIG_TXT_MAX, &got) != FR_OK || got == 0) break;
            hash.update(m_pRollbackBuf, got);
            done += got;
            KeepAlive();
        }
        f_close(&f);
        if (size > 0 && done == size) hash.finishHex(hex);
    }
    if (hex[0] == 0) {
        const bool missing = opened == FR_NO_FILE || opened == FR_NO_PATH;
        m_Logger.Write(FromUpdate, LogWarning, "%s: %s; not written", (const char*)path, missing ? "not found" : "cannot read");
        msg.add(missing ? "no " : "cannot read ").add(m_Rollback.to).add("; not rolled back");
        return false;
    }
    if (strcmp(hex, m_Rollback.sha256) != 0) {
        m_Logger.Write(FromUpdate, LogWarning, "%s is not the previous version; not written", (const char*)path);
        msg.add(m_Rollback.to).add(" has changed; not rolled back");
        return false;
    }
    // 断った POST /reboot?profile= の取り消しは、戻せると分かってから、config.txt を替える前に済ませる (取り消せなければ再起動できない)
    if (cancelChoice && !CancelProfileChoiceForRestart("menu Roll back")) {
        msg.add("cannot cancel /reboot request; not rolled back");
        return false;
    }
    int status = 0;
    const char* error = nullptr;
    u8* const buf = m_pRollbackBuf + platform::CONFIG_TXT_MAX + platform::UPDATE_TXT_MAX;
    if (!SwitchConfigKernel("SD:", netConfigSections(), m_Rollback.from, m_Rollback.to, buf, status, error)) {
        m_Logger.Write(FromUpdate, LogWarning, "config.txt kernel=%s -> %s: %s", m_Rollback.from, m_Rollback.to, error);
        msg.add(error);
        return false;
    }
    m_Logger.Write(FromUpdate, LogNotice, "config.txt: kernel=%s -> %s (rolled back to %s)", m_Rollback.from, m_Rollback.to,
                   m_Rollback.version);
    m_HasRollback = false;
    msg.add("rolled back to ").add(m_Rollback.version);
    return true;
}

// 設定メニューの「Roll back」。X68000 は止まっている
bool CKernel::rollBack(platform::MenuText& msg) {
    // Restart と同じく、書き戻せなければ 1 回は断り、続けてもう一度選んだら、書き戻さずに進む
    if (!FlushDisks()) {
        if (!m_Discard.confirmed()) {
            msg.add("cannot write back; Roll back again to discard");
            m_Discard.arm(platform::MENU_ACTION_ROLLBACK);
            return false;
        }
        m_Logger.Write(FromUpdate, LogWarning, "rolling back without writing back disks");
    }
    return RollBack(msg, true);
}

#ifdef PIX68K_OTA
// ---- Pi だけで更新する機能 (#438): 設定メニューの「Check for update」と「Update」、起動したあとの仕上げ ----
//
// 版の確認と更新は、別のタスク (COtaTask) で動かす。ネットワークの待ち (とくに Circle の TCP の接続。相手が返事をしないと
// 約 3 分戻らない) の間も、主ループと設定メニューは動き続け、進み具合を描く。X68000 は止まっている (メニューを開いている)。
// タスクが動いている間、メニューのキーは受け付けない (閉じることも、ほかの操作もできない)。HTTP からの書き込みは、
// メニューを開いている間は断っている (netBusy())

namespace {
// TLS (BearSSL) と zip の展開を動かすので、Circle の既定 (32KB) より大きくする。使った量はログに出す
constexpr unsigned OTA_TASK_STACK = 64 * 1024;

class COtaTask : public CTask {
public:
    explicit COtaTask(CKernel* kernel) : CTask(OTA_TASK_STACK), m_pKernel(kernel) { SetName("ota"); }
    void Run() override { m_pKernel->OtaJobRun(); }

private:
    CKernel* m_pKernel;
};

void JobProgress(void* ctx, const char* stage, unsigned long long done, unsigned long long total);
} // namespace

// この機種では、新しい版を 1 回だけ試してから切り替える (tryboot) か。SD カードから起動して、書き込み → 試しの起動 →
// 本採用と、試している版が本採用の前に止まったら前の版に戻ることを、実機で確かめた機種だけ true にする。
// ほかの機種は、すぐ config.txt を書き換える (pix68kcli update --no-tryboot と同じ)。
// cmdline.txt の pix68k_update_tryboot=1 / 0 で、試験のために変えられる
bool CKernel::UpdateUsesTryboot() const {
    const unsigned forced = m_Options.GetAppOptionDecimal("pix68k_update_tryboot", 2);
    if (forced <= 1) return forced == 1;
    switch (CMachineInfo::Get()->GetMachineModel()) {
    case MachineModel3APlus: return true; // 2026-11-28 (#438): 試しの起動、本採用、固まったらウォッチドッグで前の版に戻ること (電源の入れ直しは未確認)
    // 2026-11-29 (#452): SD カードから起動して、試しの起動、30 秒あとの本採用、ふつうの再起動で新しい版のまま、試している版が
    // 固まるとウォッチドッグで再起動して前の版に戻り記録が消えること。電源の入れ直しは未確認。
    // Zero 2 W と Pi 400 は Wi-Fi で (どの再起動のあとも Wi-Fi が戻った)、この表で tryboot を選んで確かめた。
    // Pi 3B+ / Pi 4 / Pi 5 は有線で、LAN 起動の試験機を一時的に SD カードから起動させ、書く側を pix68k_update_tryboot=1 にして確かめた
    // (試す側と本採用の処理は表によらない)。Pi 5 は、この表のままで written=tryboot になること、試している最中に電源ボタンの
    // 長押しで電源を切って入れ直すと前の版で起動して記録が消えることも確かめた
    case MachineModelZero2W:
    case MachineModel400:
    case MachineModel3BPlus:
    case MachineModel4B:
    case MachineModel5: return true;
    // Pi 3B と CM などは確かめていない
    default: return false;
    }
}

// 更新できない理由 (できるなら nullptr)。書く前にもう一度 OtaWriteUpdate() が確かめる
const char* CKernel::UpdateRefused() const {
    if (m_BootDrive == nullptr || strcmp(m_BootDrive, "SD:") != 0) return "updates work only when started from the SD card";
    if (const_cast<CKernel*>(this)->netConfigSections() == nullptr) return "updates are not supported on this model";
    if (m_DeploySeconds != 0) return "not while started by deploy";
    return nullptr;
}

bool CKernel::FillOtaWriteEnv(OtaWriteEnv& env) {
    if (m_pOtaBuf == nullptr) m_pOtaBuf = new u8[OTA_UPDATE_BUF];
    env = OtaWriteEnv();
    env.drive = m_BootDrive;
    env.sections = netConfigSections();
    env.version = PIX68K_VERSION;
    env.commit = PIX68K_COMMIT;
    env.tryboot = UpdateUsesTryboot();
    env.buf = m_pOtaBuf;
    return m_pOtaBuf != nullptr && UpdateRefused() == nullptr;
}

const char* CKernel::updateNote() const {
    if (const char* why = UpdateRefused()) return why;
    return UpdateUsesTryboot() ? "the new version is tried once; if it does not start, turn the power off and on"
                               : "WARNING: if the new version does not start, fix config.txt on a PC";
}

namespace {
void JobProgress(void* ctx, const char* stage, unsigned long long done, unsigned long long total) {
    ((CKernel*)ctx)->OtaJobProgress(stage, done, total);
}
} // namespace

void CKernel::OtaJobProgress(const char* stage, unsigned long long done, unsigned long long total) {
    strncpy(m_Ota.stage, stage, sizeof m_Ota.stage - 1);
    m_Ota.stage[sizeof m_Ota.stage - 1] = 0;
    m_Ota.doneBytes = done;
    m_Ota.total = total;
    m_Ota.changed = true;
}

bool CKernel::StartOtaJob(OtaJob job) {
    if (m_Ota.running || m_Ota.done || OtaBusy()) return false;
    m_Ota = OtaJobState();
    m_Ota.job = job;
    m_Ota.running = true;
    m_Ota.changed = true;
    if (new COtaTask(this) == nullptr) { // 終わったタスクは Circle のスケジューラが消す
        m_Ota.running = false;
        return false;
    }
    return true;
}

// タスクの中身。終わったら m_Ota.done にし、結果は主ループ (ServiceOtaJob()) が受け取る
void CKernel::OtaJobRun() {
    // スタックを使った量を測る: 今の位置より下を決まった値で埋めておき、終わってから、書き換わったいちばん下を探す
    volatile u8 here = 0;
    u8* const top = (u8*)&here - 512;
    u8* const bottom = top - (OTA_TASK_STACK - 4096);
    memset(bottom, 0xA5, (size_t)(top - bottom));

    OtaCheckResult r;
    CNetSubSystem* net = m_pHostNet != nullptr ? m_pHostNet->Net() : nullptr;
    // 待つたびに deploy のときのウォッチドッグを延ばす必要は、もうない (主ループが動いている)
    const OtaEnv env = {this, nullptr, [](void* self, size_t bytes) { return ((CKernel*)self)->netCanAllocate((unsigned)bytes); }, JobProgress};
    bool ok = false;
    if (net == nullptr) {
        strcpy(r.error, "network is not connected");
    } else if (m_Ota.job == OtaJob::CHECK) {
        ok = OtaRun(net, OtaMode::CHECK, nullptr, 0, nullptr, r, nullptr, &env);
    } else if (m_Ota.job == OtaJob::UPDATE) {
        OtaWriteEnv w;
        if (!FillOtaWriteEnv(w)) strcpy(r.error, UpdateRefused() != nullptr ? UpdateRefused() : "out of memory");
        else ok = OtaRun(net, OtaMode::UPDATE, platform::releaseKernelName((unsigned)RASPPI), 0, &w, r, nullptr, &env);
        if (ok) m_TrybootWanted = w.tryboot;
    }
    m_Ota.ok = ok;
    m_Ota.written = r.written;
    m_Ota.order = r.order;
    strncpy(m_Ota.latest, r.latest, sizeof m_Ota.latest - 1);
    strncpy(m_Ota.error, r.error, sizeof m_Ota.error - 1);
    u8* p = bottom;
    while (p < top && *p == 0xA5) p++;
    m_Ota.stackUsed = (unsigned)((u8*)&here - p);
    m_Ota.running = false;
    m_Ota.done = true;
}

// 進み具合を、状態の行に出す文にする
void CKernel::OtaProgressText(CString& text) const {
    const char* s = m_Ota.stage;
    const unsigned doneKB = (unsigned)(m_Ota.doneBytes / 1024), totalKB = (unsigned)(m_Ota.total / 1024);
    if (strcmp(s, "time") == 0) text = "getting the time...";
    else if (strcmp(s, "latest") == 0) text = "looking for the latest version...";
    else if (strcmp(s, "sums") == 0) text = "downloading the checksums...";
    else if (strcmp(s, "zip") == 0) text.Format("downloading  %u.%u / %u.%u MB", doneKB / 1024, doneKB % 1024 * 10 / 1024, totalKB / 1024, totalKB % 1024 * 10 / 1024);
    else if (strcmp(s, "unpack") == 0) text = "unpacking...";
    else if (strcmp(s, "check") == 0) text = "checking the SD card...";
    else if (strcmp(s, "write") == 0) text.Format("writing  %u.%u / %u.%u MB  (do not turn the power off)", doneKB / 1024, doneKB % 1024 * 10 / 1024, totalKB / 1024, totalKB % 1024 * 10 / 1024);
    else if (strcmp(s, "verify") == 0) text = "verifying what was written...";
    else text = m_Ota.job == OtaJob::UPDATE ? "updating..." : "checking for a new version...";
}

// ServiceMenu() から毎回呼ぶ。タスクが動いている間は true (メニューのキーを捨て、進み具合を描く)。終わったら結果を出す
bool CKernel::ServiceOtaJob() {
    if (m_Ota.running) {
        EnterCritical();
        m_MenuKeyHead = m_MenuKeyTail = 0;
        LeaveCritical();
        // 描き直すのは 1 秒に 5 回まで (DrawMenu() は画面全体を写す)
        const u64 now = CTimer::GetClockTicks64();
        if (m_Ota.changed && now - m_Ota.drawnAt >= CLOCKHZ / 5) {
            m_Ota.changed = false;
            m_Ota.drawnAt = now;
            CString text;
            OtaProgressText(text);
            m_Menu.updateChecked(text);
            DrawMenu();
        }
        return true;
    }
    if (!m_Ota.done) return false;
    m_Ota.done = false;
    CString text;
    if (m_Ota.job == OtaJob::CHECK) {
        m_UpdateInfo[0] = m_UpdateVersion[0] = 0;
        if (!m_Ota.ok) {
            text.Format("cannot check: %s", m_Ota.error);
        } else {
            CString info;
            switch (m_Ota.order) {
            case platform::OtaOrder::Newer:
                text.Format("%s is available (running %s)", m_Ota.latest, PIX68K_VERSION);
                info.Format("%s available", m_Ota.latest);
                // 更新できる起動のしかた (SD カード) のときだけ「Update」を出す
                if (UpdateRefused() == nullptr) strncpy(m_UpdateVersion, m_Ota.latest, sizeof m_UpdateVersion - 1);
                break;
            case platform::OtaOrder::Same:
                text.Format("up to date (%s is the latest release)", m_Ota.latest);
                info = "up to date";
                break;
            case platform::OtaOrder::Older:
                text.Format("running %s, newer than the latest release %s", PIX68K_VERSION, m_Ota.latest);
                info.Format("latest %s", m_Ota.latest);
                break;
            default: // 動いているのが nightly や手元でビルドした版で、前後を比べられない
                text.Format("the latest release is %s (running %s)", m_Ota.latest, PIX68K_VERSION);
                info.Format("latest %s", m_Ota.latest);
                break;
            }
            strncpy(m_UpdateInfo, info, sizeof m_UpdateInfo - 1);
        }
        m_Logger.Write(FromUpdate, LogNotice, "check: %s (task stack %u bytes)", (const char*)text, m_Ota.stackUsed);
        m_Menu.updateChecked(text);
    } else if (m_Ota.job == OtaJob::UPDATE) {
        if (m_Ota.ok && m_Ota.written) {
            m_Logger.Write(FromUpdate, LogNotice, "%s written (%s); restarting (task stack %u bytes)", m_Ota.latest,
                           m_TrybootWanted ? "to be tried once" : "config.txt switched", m_Ota.stackUsed);
            m_UpdateVersion[0] = 0;
            m_Menu.restartAfterUpdate(); // ServiceMenu() が CloseMenu() を呼び、SRAM を書いて再起動する
            return false;
        }
        text.Format("not updated: %s", m_Ota.error);
        m_Logger.Write(FromUpdate, LogWarning, "%s (task stack %u bytes)", (const char*)text, m_Ota.stackUsed);
        m_Menu.updateChecked(text);
    }
    DrawMenu();
    return false;
}

// 設定メニューの「Update」の Yes。X68000 は止まっている。始められたら true (結果は ServiceOtaJob() が出す)
bool CKernel::startUpdate(platform::MenuText& msg) {
    if (const char* why = UpdateRefused()) {
        msg.add(why);
        return false;
    }
    // Restart と同じく、書き戻せなければ 1 回は断り、続けてもう一度選んだら、書き戻さずに進む
    if (!FlushDisks()) {
        if (!m_Discard.confirmed()) {
            msg.add("cannot write back; Update again to discard");
            m_Discard.arm(platform::MENU_ACTION_UPDATE);
            return false;
        }
        m_Logger.Write(FromUpdate, LogWarning, "updating without writing back disks");
    }
    // 断った POST /reboot?profile= の取り消しは、書く前に済ませる (取り消せなければ再起動できない)
    if (!CancelProfileChoiceForRestart("menu Update")) {
        msg.add("cannot cancel /reboot request; not updated");
        return false;
    }
    if (!StartOtaJob(OtaJob::UPDATE)) {
        msg.add("busy; try again");
        return false;
    }
    msg.add("updating...");
    return true;
}

// Initialize() で SD カードをマウントした直後に呼ぶ。tryboot で試している新しい版 (記録があり、動いているのが記録の新しい版で、
// config.txt はまだ前の版を指している) なら、ウォッチドッグを上限 (15 秒) で動かす。以後は KeepAlive() が延ばし続け、
// 固まれば再起動して、config.txt の前の版で起動する。deploy のときは何もしない (deploy のウォッチドッグがある)
void CKernel::StartTrialWatchdog() {
    if (m_DeploySeconds != 0) return;
    OtaWriteEnv w;
    if (m_BootDrive == nullptr || strcmp(m_BootDrive, "SD:") != 0 || !FillOtaWriteEnv(w)) return;
    platform::OtaPending p;
    if (OtaReadTrial(w, p) != platform::OtaTrial::SWITCH) return;
    m_TrialWatchdog = true;
    m_Watchdog.Start(CBcmWatchdog::MaxTimeoutSeconds);
    m_Logger.Write(FromUpdate, LogNotice, "trying %s: watchdog started (%u s; if this version hangs, the Pi restarts with %s)",
                   p.toVersion, CBcmWatchdog::MaxTimeoutSeconds, p.fromVersion);
}

// 試しが終わった (本採用にした、やめた、記録がなかった): ウォッチドッグを止める
void CKernel::StopTrialWatchdog() {
    if (!m_TrialWatchdog) return;
    m_TrialWatchdog = false;
    if (!WatchdogOn()) m_Watchdog.Stop(); // deploy か hdmi_mode= の試しが使っていれば、止めない
    m_Logger.Write(FromUpdate, LogNotice, "trial watchdog stopped");
}

// 起動したあとに主ループから呼ぶ。試している途中の記録 (/pix68k/update-pending.txt) があれば片付ける (platform/ota_apply.h):
//   新しい版が動いている → 起動して 30 秒動いたら、config.txt を書き換えて本採用にする
//   前の版が動いている   → 新しい版は起動しなかった。記録と tryboot.txt を消し、画面に出す
void CKernel::ServiceUpdateTrial() {
    if (m_TrialStep == 2) return;
    const u64 now = CTimer::GetClockTicks64();
    if (m_TrialStep == 0) {
        if (now < 3 * (u64)CLOCKHZ) return; // 起動の直後は避ける
        m_TrialStep = 2;
        OtaWriteEnv w;
        if (m_BootDrive == nullptr || strcmp(m_BootDrive, "SD:") != 0 || !FillOtaWriteEnv(w)) {
            StopTrialWatchdog();
            return;
        }
        m_TrialState = OtaReadTrial(w, m_TrialPending);
        if (m_TrialState != platform::OtaTrial::SWITCH && m_TrialState != platform::OtaTrial::FINISH) StopTrialWatchdog();
        CString text;
        switch (m_TrialState) {
        case platform::OtaTrial::NONE: return;
        case platform::OtaTrial::FOREIGN:
            m_Logger.Write(FromUpdate, LogWarning, "/pix68k/" PIX68K_OTA_PENDING_NAME " is not for the running version; left as it is");
            return;
        case platform::OtaTrial::FAILED:
            OtaDropTrial(w);
            text.Format("update to %s did not start; still %s", m_TrialPending.toVersion, PIX68K_VERSION);
            m_Logger.Write(FromUpdate, LogWarning, "%s", (const char*)text);
            netMessage(text, text.GetLength(), 30);
            return;
        default:
            // 新しい版が試しの起動で動いている。30 秒動いたら本採用にする (cmdline.txt の pix68k_update_trial_wait=秒 で、試験の
            // ために延ばせる。その間に電源を入れ直して、前の版に戻ることを確かめる)
            const unsigned wait = m_Options.GetAppOptionDecimal("pix68k_update_trial_wait", 30);
            text.Format("trying %s (keep the power on)", m_TrialPending.toVersion);
            m_Logger.Write(FromUpdate, LogNotice, "%s; config.txt will be switched in %u s", (const char*)text, wait);
            netMessage(text, text.GetLength(), 30);
            m_TrialAt = now + wait * (u64)CLOCKHZ;
            // 試験用: 起動から pix68k_update_trial_hang= 秒で固まる (ウォッチドッグで前の版に戻ることを確かめる)
            if (const unsigned hang = m_Options.GetAppOptionDecimal("pix68k_update_trial_hang", 0)) m_TrialHangAt = hang * (u64)CLOCKHZ;
            m_TrialStep = 1;
            return;
        }
    }
    if (m_TrialHangAt != 0 && now >= m_TrialHangAt && m_TrialWatchdog) {
        m_Logger.Write(FromUpdate, LogWarning, "pix68k_update_trial_hang: hanging on purpose; the watchdog should restart the Pi");
        for (;;) asm volatile("wfi"); // ウォッチドッグを延ばさずに止まる (割り込みは受ける)
    }
    // 設定メニューを開いている間と、ほかの更新が動いている間は待つ
    if (now < m_TrialAt || m_MenuActive || OtaBusy() || m_RebootRequested) return;
    FinishTrialNow();
}

// 試している新しい版を本採用にする (config.txt を書き換え、update.txt を書き、記録と tryboot.txt を消す)
void CKernel::FinishTrialNow() {
    m_TrialStep = 2;
    OtaWriteEnv w;
    if (!FillOtaWriteEnv(w)) {
        StopTrialWatchdog();
        return;
    }
    // SD カードを読み書きする間 (カーネルのファイルの SHA-256 で 0.3 秒ほど)、画面は合成するコアに任せる。OtaFinishTrial() は
    // 確かめてから config.txt を書き換えるまで、ほかのタスクに譲らない
    netBeginHeavy();
    const char* error = OtaFinishTrial(w, m_TrialPending, m_TrialState);
    netEndHeavy();
    StopTrialWatchdog(); // 本採用にした (失敗したときも、このカーネルは動いているので止める。次の再起動は前の版)
    CString text;
    if (error == nullptr) {
        text.Format("updated to %s", m_TrialPending.toVersion);
        m_Logger.Write(FromUpdate, LogNotice, "%s (config.txt: kernel=%s; %s is kept for Roll back)", (const char*)text, m_TrialPending.to, m_TrialPending.from);
    } else {
        text.Format("update not finished: %s", error);
        m_Logger.Write(FromUpdate, LogWarning, "%s", (const char*)text);
    }
    netMessage(text, text.GetLength(), 20);
}

// 利用者が再起動を頼んだ (設定メニューの Restart、Ctrl+Alt+Delete、POST /reboot): 試している途中なら、待ち時間の前でも
// 本採用にしてから再起動する。新しい版が動いて操作を受け付けたことが、動いた証拠になる
void CKernel::FinishTrialBeforeRestart() {
    if (m_TrialStep == 0 && m_TrialWatchdog) {
        // 起動の直後か起動の組み合わせのメニューで、まだ記録を読んでいない (ServiceUpdateTrial() は 3 秒待つ)。
        // m_TrialWatchdog は、SD カードから起動して記録が SWITCH だったときだけ立っている (StartTrialWatchdog())
        OtaWriteEnv w;
        if (!FillOtaWriteEnv(w)) return;
        m_TrialState = OtaReadTrial(w, m_TrialPending);
        if (m_TrialState != platform::OtaTrial::SWITCH && m_TrialState != platform::OtaTrial::FINISH) return;
        m_TrialStep = 1;
    }
    if (m_TrialStep != 1) return;
    if (OtaBusy()) { // HTTP の版の確認が、作業用の場所を使っているかもしれない
        m_Logger.Write(FromUpdate, LogWarning, "restart while trying %s and another update task runs; not finished (the previous version starts)",
                       m_TrialPending.toVersion);
        return;
    }
    m_Logger.Write(FromUpdate, LogNotice, "restart requested while trying %s; finishing the update first", m_TrialPending.toVersion);
    FinishTrialNow();
}

// 利用者が頼んだ再起動を、いま受け取らずに待つか: 試している途中で、ほかの更新のタスク (HTTP の POST /update/check) が
// 作業用の場所を使っているかもしれないときは、終わってから本採用にして再起動する (確認は長くて 3 分で終わる)
bool CKernel::RestartMustWait() const {
    return (m_TrialStep == 1 || (m_TrialStep == 0 && m_TrialWatchdog)) && OtaBusy();
}

const char* CKernel::netUpdateEnv(OtaWriteEnv& env) {
    if (const char* why = UpdateRefused()) return why;
    return FillOtaWriteEnv(env) ? nullptr : "out of memory";
}
#else
const char* CKernel::netUpdateEnv(OtaWriteEnv&) { return "not built in (PIX68K_OTA=0)"; }
#endif // PIX68K_OTA

// 再起動を断ったときに呼ぶ: 試すはずだった更新をやめる (頼んだことが、関係のない次の再起動まで残らないように)。
// 書いた新しいカーネルは残るが、config.txt は前の版のまま
void CKernel::DropTrybootWanted(const char* why) {
    if (!m_TrybootWanted) return;
    m_TrybootWanted = false;
#ifdef PIX68K_OTA
    OtaWriteEnv w;
    FillOtaWriteEnv(w);
    if (w.drive != nullptr && w.buf != nullptr) OtaDropTrialIfPending(w);
#endif
    m_Logger.Write(FromUpdate, LogWarning, "%s; the trial start is dropped", why);
}

// 利用者が頼んだ再起動の直前に呼ぶ (deploy の終わりの再起動では呼ばない)
void CKernel::PrepareRestart() {
    EndHdmiGuard(); // hdmi_mode= の起動の途中で頼まれた再起動 (止まったのではない)
#ifdef PIX68K_OTA
    // POST /reboot?tryboot=1 (試験用) なら本採用にせず、頼まれたとおり tryboot.txt で起動する
    if (!m_TrybootWanted) FinishTrialBeforeRestart();
#endif
    ArmTrybootIfWanted();
}

// 再起動の直前に呼ぶ: 書き終えた更新を試すなら、ファームウェアに tryboot を頼む。頼めなければ、記録と tryboot.txt を
// 消して、そのまま (前の版で) 再起動する。再起動を断られることがある所 (ディスクを書き戻せない) より後で呼ぶ:
// 先に頼むと、関係のない次の再起動が tryboot になる
void CKernel::ArmTrybootIfWanted() {
    if (!m_TrybootWanted) return;
    m_TrybootWanted = false;
    if (ArmTryboot()) return;
#ifdef PIX68K_OTA
    OtaWriteEnv w;
    FillOtaWriteEnv(w);
    if (w.drive != nullptr && w.buf != nullptr) OtaDropTrial(w);
#endif
    m_Logger.Write(FromUpdate, LogWarning, "cannot ask the firmware for a trial start; the update is dropped");
}

// 次の再起動を tryboot にする: ファームウェアが、次の 1 回だけ config.txt の代わりに tryboot.txt で起動する。
// Linux の reboot "0 tryboot" と同じく、ファームウェアに再起動のフラグ (0x00038064 の 1) を渡す。再起動そのものは呼ぶ側。
// ファームウェアが答えなければ false (古いファームウェア、QEMU)
bool CKernel::ArmTryboot() {
    // Circle の GetTag() は、応答の長さが 0 だと失敗にし、ファームウェアが知らないタグでも成功にするので、
    // 応答したか (長さの語の最上位ビット) を自分で見る
    TPropertyTagSimple tag;
    tag.Tag.nTagId = 0x00038064;
    tag.Tag.nValueBufSize = 4;
    tag.Tag.nValueLength = 4;
    tag.nValue = 1; // tryboot
    CBcmPropertyTags tags;
    const bool sent = tags.GetTags(&tag, sizeof tag);
    const bool ok = sent && (tag.Tag.nValueLength & VALUE_LENGTH_RESPONSE) != 0;
    m_Logger.Write(FromUpdate, ok ? LogNotice : LogWarning, "tryboot flag: %s (sent %d, length 0x%X)",
                   ok ? "set for the next restart" : "the firmware did not answer", (int)sent, (unsigned)tag.Tag.nValueLength);
    return ok;
}
