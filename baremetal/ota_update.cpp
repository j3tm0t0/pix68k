// Pi だけで更新する機能 (#438) の、SD カードに書く部分。説明は ota_update.h
#include "ota_update.h"

#include <circle/sched/scheduler.h>
#include <circle/string.h>
#include <circle/util.h>
#include <fatfs/ff.h>

#include "platform/net_files.h"
#include "platform/ota_release.h"
#include "platform/sha256.h"

namespace {
constexpr unsigned CHUNK = 32 * 1024; // SD カードに 1 回で読み書きする量
constexpr unsigned OVERLAP = 128;     // 版の文字列 (「version 」+ 版 64 文字まで + 「, commit 」+ 40 文字 = 121 バイトまで) が、読む単位の境目にまたがっても見つけるための重なり

// ほかのタスクに譲る。スケジューラがないとき (net=off で起動して、試したあとの仕上げだけをするとき) は何もしない
void YieldIfAny() {
    if (CScheduler::IsActive()) CScheduler::Get()->Yield();
}

// FatFs で置き換える (platform/file_replace.h の replaceFile() と platform/net_files.h の commitUpload() の Fs)
struct CFs {
    platform::FsResult conv(FRESULT r) {
        if (r == FR_OK) return platform::FsResult::OK;
        return r == FR_NO_FILE || r == FR_NO_PATH ? platform::FsResult::NO_FILE : platform::FsResult::ERROR;
    }
    platform::FsResult exists(const char* p) {
        FILINFO fi;
        return conv(f_stat(p, &fi));
    }
    bool isDirectory(const char* p) {
        FILINFO fi;
        return f_stat(p, &fi) == FR_OK && (fi.fattrib & AM_DIR) != 0;
    }
    platform::FsResult write(const char* p, const void* data, unsigned size) {
        FIL f;
        if (f_open(&f, p, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return platform::FsResult::ERROR;
        UINT done = 0;
        FRESULT r = f_write(&f, data, size, &done);
        if (r == FR_OK && done != size) r = FR_DENIED;
        if (r == FR_OK) r = f_sync(&f);
        const FRESULT rc = f_close(&f);
        return r == FR_OK && rc == FR_OK ? platform::FsResult::OK : platform::FsResult::ERROR;
    }
    platform::FsResult remove(const char* p) { return conv(f_unlink(p)); }
    platform::FsResult rename(const char* a, const char* b) {
        const char* colon = strchr(b, ':'); // FatFs の f_rename の新しい名前にはドライブ名を付けない
        return conv(f_rename(a, colon ? colon + 1 : b));
    }
};

struct Paths {
    CString config, tryboot, trybootNew, pending, pendingNew, update, updateNew, backup, backupNew;
    explicit Paths(const char* drive) {
        config.Format("%s/config.txt", drive);
        tryboot.Format("%s/tryboot.txt", drive);
        trybootNew.Format("%s/tryboot.new", drive);
        pending.Format("%s/pix68k/" PIX68K_OTA_PENDING_NAME, drive);
        pendingNew.Format("%s/pix68k/update-pending.new", drive);
        update.Format("%s/pix68k/update.txt", drive);
        updateNew.Format("%s/pix68k/update.new", drive);
        backup.Format("%s/pix68k/config.txt.bak", drive);
        backupNew.Format("%s/pix68k/config.txt.new", drive);
    }
};

// path を buf に max バイトまで読む。ない、読めない、大きすぎるなら false
bool ReadSmall(const char* path, u8* buf, unsigned max, unsigned& size) {
    FIL f;
    if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return false;
    const FSIZE_t n = f_size(&f);
    UINT got = 0;
    const bool ok = n <= max && f_read(&f, buf, (UINT)n, &got) == FR_OK && got == n;
    f_close(&f);
    size = got;
    return ok;
}

// ファイルの SHA-256 と、中の版の文字列を読む。work は CHUNK + OVERLAP バイト。読めなければ false。
// 版の文字列がなければ version は空。yield が false なら、読む間ほかのタスクに譲らない (読んだ中身と、そのあとの
// config.txt の書き換えの間に、ほかのタスクがファイルを入れ替えられないように)
bool HashKernelFile(const char* path, u8* work, char sha256[65], char version[65], char commit[41], unsigned& bytes, bool yield = true) {
    version[0] = commit[0] = 0;
    FIL f;
    if (f_open(&f, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return false;
    platform::Sha256 hash;
    unsigned keep = 0; // work の先頭に残した、前の読みの終わりの部分
    bytes = 0;
    bool ok = true;
    for (;;) {
        UINT got = 0;
        if (f_read(&f, work + keep, CHUNK, &got) != FR_OK) {
            ok = false;
            break;
        }
        if (got == 0) {
            // ちょうど読む単位の倍数で終わった: 最後に残した部分も、終わりまで見る
            if (version[0] == 0) platform::otaKernelVersion(work, keep, version, commit);
            break;
        }
        hash.update(work + keep, got);
        bytes += got;
        const unsigned total = keep + got;
        // 終わりの OVERLAP バイトから始まるものは、切れているかもしれないので、次の回に先頭に残して見る (ファイルの終わりなら見る)
        if (version[0] == 0)
            platform::otaKernelVersion(work, total, version, commit, got < CHUNK || total < OVERLAP ? total : total - OVERLAP);
        keep = total < OVERLAP ? total : OVERLAP;
        memmove(work, work + total - keep, keep);
        if (yield) YieldIfAny();
    }
    f_close(&f);
    if (ok) hash.finishHex(sha256);
    return ok;
}

const char* Fail(const OtaWriteEnv& env, const char* a, const char* b = "", const char* c = "") {
    CString s;
    s.Format("%s%s%s", a, b, c);
    char* out = (char*)env.buf; // 理由は作業用の場所の先頭に置く (もう config.txt は要らない)
    strncpy(out, s, 199);
    out[199] = 0;
    return out;
}
} // namespace

void OtaDropTrial(const OtaWriteEnv& env) {
    const Paths p(env.drive);
    f_unlink(p.tryboot);
    f_unlink(p.trybootNew);
    f_unlink(p.pending);
    f_unlink(p.pendingNew);
}

bool OtaDropTrialIfPending(const OtaWriteEnv& env) {
    if (env.drive == nullptr || strcmp(env.drive, "SD:") != 0) return false;
    const Paths p(env.drive);
    FILINFO fi;
    if (f_stat(p.pending, &fi) != FR_OK) return false;
    OtaDropTrial(env);
    return true;
}

const char* OtaWriteUpdate(const OtaWriteEnv& env, const u8* kernel, unsigned size, const char* version, const char* commit) {
    // SD カードだけ (config.txt の書き換えが SD カードだけ。config_switch.cpp)
    if (env.drive == nullptr || strcmp(env.drive, "SD:") != 0) return "only when started from the SD card";
    const Paths p(env.drive);
    char* const config = (char*)env.buf;
    u8* const switchBuf = env.buf + platform::CONFIG_TXT_MAX;
    u8* const work = switchBuf + CONFIG_SWITCH_BUF;
    CFs fs;
    // 前の更新が途中のまま (起動したときに片付けられなかった記録がある) なら、重ねない
    if (fs.exists(p.pending) != platform::FsResult::NO_FILE) return "an earlier update is not finished; restart first";
    unsigned configSize = 0;
    if (!ReadSmall(p.config, (u8*)config, platform::CONFIG_TXT_MAX, configSize)) return "cannot read config.txt";
    platform::OtaApplyPlan plan;
    if (const char* e = platform::planOtaApply(config, configSize, env.sections, (unsigned)RASPPI, plan)) return e;
    if (strcmp(version, env.version) == 0 && strcmp(commit, env.commit) == 0) return "this version is already running";
    if (env.tryboot && !platform::otaKernelCanFinishTrial(kernel, size)) return "the new version cannot finish a trial start";
    // config.txt が指しているカーネルが、今動いているものか (LAN から起動したときや、手で入れ替えたあとは断る)
    platform::OtaPending pending;
    strcpy(pending.from, plan.from);
    strcpy(pending.to, plan.to);
    CString fromPath, toPath;
    fromPath.Format("%s/%s", env.drive, plan.from);
    toPath.Format("%s/%s", env.drive, plan.to);
    if (env.progress != nullptr) env.progress(env.ctx, "check", 0, 0);
    unsigned fromBytes = 0;
    if (!HashKernelFile(fromPath, work, pending.fromSha256, pending.fromVersion, pending.fromCommit, fromBytes))
        return Fail(env, "cannot read ", plan.from);
    if (strcmp(pending.fromVersion, env.version) != 0 || strcmp(pending.fromCommit, env.commit) != 0)
        return Fail(env, plan.from, " on the SD card is not the running version");
    if (strlen(version) >= sizeof pending.toVersion || strlen(commit) >= sizeof pending.toCommit) return "bad version name";
    strcpy(pending.toVersion, version);
    strcpy(pending.toCommit, commit);
    platform::Sha256 hash;
    hash.update(kernel, size);
    hash.finishHex(pending.toSha256);
    // 書きかけの名前は PUT /files の .part と分ける (受け取っている途中の PUT と、同じファイルを開かないように)
    char part[64], old[64];
    if (!platform::withSuffix(toPath, ".ota", part, sizeof part) || !platform::withSuffix(toPath, ".old", old, sizeof old)) return "path too long";
    // 前の更新が書いている途中で止まって残った .ota は、空きを見る前に消す (残りの分だけ空きが足りずに、やり直せなくならないように)
    f_unlink(part);
    // 空き: 新しいカーネルと、1MB の余裕 (前の更新の残りの、同じ名前のファイルは置き換えるまで残る)
    DWORD clusters = 0;
    FATFS* fat = nullptr;
    if (f_getfree(env.drive, &clusters, &fat) != FR_OK || fat == nullptr) return "cannot read the free space";
    const unsigned long long freeBytes = (unsigned long long)clusters * fat->csize * 512;
    if (freeBytes < (unsigned long long)size + (1u << 20)) return "not enough free space on the SD card";

    // 1. 新しいカーネルを、使っていない名前に書く (.ota に書き終えてから置き換える。PUT /files と同じ手順)
    FIL f;
    if (f_open(&f, part, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return Fail(env, "cannot create ", plan.to, ".ota");
    const char* error = nullptr;
    for (unsigned done = 0; done < size && error == nullptr;) {
        const unsigned k = size - done < CHUNK ? size - done : CHUNK;
        UINT wrote = 0;
        const FRESULT r = f_write(&f, kernel + done, k, &wrote);
        if (r != FR_OK) error = "write failed";
        else if (wrote != k) error = "the SD card is full";
        done += wrote;
        if (env.progress != nullptr) env.progress(env.ctx, "write", done, size);
        YieldIfAny();
    }
    const FRESULT sync = error == nullptr ? f_sync(&f) : FR_OK, close = f_close(&f);
    if (error == nullptr && (sync != FR_OK || close != FR_OK)) error = "write failed";
    if (error != nullptr) {
        f_unlink(part);
        return Fail(env, plan.to, ": ", error);
    }
    // 置き換える直前に config.txt を読み直す。カーネルを書いている間 (ほかのタスクに譲った間) に、設定メニューの「Roll back」
    // などで kernel= が plan.to に替わっていたら、起動に使うカーネルを置き換えることになるので、やめる。ここから置き換え
    // 終わるまで譲らない (FatFs と SD カードのドライバは待つ間も譲らない)
    {
        unsigned again = 0;
        char* const now = (char*)switchBuf;
        if (!ReadSmall(p.config, (u8*)now, platform::CONFIG_TXT_MAX, again) || again != configSize || memcmp(now, config, configSize) != 0) {
            f_unlink(part);
            return "config.txt changed during the update; not written";
        }
    }
    if (platform::commitUpload(fs, toPath, part, old) != platform::FsResult::OK) return Fail(env, "cannot replace ", plan.to);
    // 書いたものを読み直す
    if (env.progress != nullptr) env.progress(env.ctx, "verify", 0, 0);
    char sum[65], gotVersion[65], gotCommit[41];
    unsigned toBytes = 0;
    if (!HashKernelFile(toPath, work, sum, gotVersion, gotCommit, toBytes) || toBytes != size || strcmp(sum, pending.toSha256) != 0)
        return Fail(env, plan.to, ": what was written does not read back the same");

    char text[platform::OTA_PENDING_MAX];
    if (env.tryboot) {
        // 2. 途中だという記録  3. tryboot.txt。config.txt はまだ変えない (新しいカーネルが動いてから、そのカーネルが変える)
        const size_t n = platform::otaFormatPending(pending, text, sizeof text);
        if (n == 0 || platform::replaceFile(fs, p.pending, p.pendingNew, text, (unsigned)n) != platform::FsResult::OK) {
            OtaDropTrial(env);
            return "cannot write /pix68k/" PIX68K_OTA_PENDING_NAME;
        }
        // config.txt を読み直す (カーネルを書いている間に変わっていないか)。tryboot.txt は読み直したものから作る
        unsigned again = 0;
        char* const tryboot = (char*)switchBuf;
        if (!ReadSmall(p.config, (u8*)tryboot, platform::CONFIG_TXT_MAX, again) || again != configSize || memcmp(tryboot, config, configSize) != 0) {
            OtaDropTrial(env);
            return "config.txt changed during the update; not switched";
        }
        platform::otaTrybootText(config, configSize, plan, tryboot);
        if (platform::replaceFile(fs, p.tryboot, p.trybootNew, tryboot, configSize) != platform::FsResult::OK) {
            OtaDropTrial(env);
            return "cannot write tryboot.txt";
        }
        return nullptr;
    }
    // すぐ切り替える: config.txt の控え、update.txt、config.txt の書き換え (pix68kcli update --no-tryboot と同じ順)
    if (platform::replaceFile(fs, p.backup, p.backupNew, config, configSize) != platform::FsResult::OK) return "cannot write /pix68k/config.txt.bak";
    const size_t n = platform::otaFormatUpdateTxt(pending, text, sizeof text);
    if (n == 0 || platform::replaceFile(fs, p.update, p.updateNew, text, (unsigned)n) != platform::FsResult::OK) return "cannot write /pix68k/update.txt";
    int status = 0;
    if (!SwitchConfigKernel(env.drive, env.sections, plan.from, plan.to, switchBuf, status, error)) return Fail(env, "config.txt: ", error);
    return nullptr;
}

platform::OtaTrial OtaReadTrial(const OtaWriteEnv& env, platform::OtaPending& pending) {
    if (env.drive == nullptr || strcmp(env.drive, "SD:") != 0) return platform::OtaTrial::NONE;
    const Paths p(env.drive);
    char* const config = (char*)env.buf;
    u8* const text = env.buf + platform::CONFIG_TXT_MAX;
    unsigned n = 0;
    FILINFO fi;
    if (f_stat(p.pending, &fi) != FR_OK) return platform::OtaTrial::NONE;
    // 記録はあるのに読めない (壊れている、ほかの機種のもの) なら、何もしない
    if (!ReadSmall(p.pending, text, platform::OTA_PENDING_MAX, n) || !platform::otaParsePending((const char*)text, n, (unsigned)RASPPI, pending))
        return platform::OtaTrial::FOREIGN;
    unsigned configSize = 0;
    char name[24] = "";
    const char* kernelName = nullptr;
    if (env.sections != nullptr && ReadSmall(p.config, (u8*)config, platform::CONFIG_TXT_MAX, configSize)) {
        const platform::ConfigKernel k = platform::findConfigKernel(config, configSize, env.sections);
        if (k.error == nullptr && k.length < sizeof name) {
            memcpy(name, config + k.offset, k.length);
            kernelName = name;
        }
    }
    return platform::otaResolveTrial(&pending, kernelName, env.version, env.commit);
}

const char* OtaFinishTrial(const OtaWriteEnv& env, const platform::OtaPending& pending, platform::OtaTrial state) {
    const Paths p(env.drive);
    u8* const switchBuf = env.buf + platform::CONFIG_TXT_MAX;
    u8* const work = switchBuf + CONFIG_SWITCH_BUF;
    CFs fs;
    if (state == platform::OtaTrial::SWITCH) {
        // 動いているカーネルのファイルが、書いたときのままか (config.txt を、中身の違うファイルに向けない)
        CString toPath;
        toPath.Format("%s/%s", env.drive, pending.to);
        char sum[65], version[65], commit[41];
        unsigned bytes = 0;
        // 確かめてから config.txt を書き換えるまで譲らない (その間に HTTP の PUT /files がこのファイルを入れ替えないように。
        // カーネル 1 つで 0.3 秒ほど)
        if (!HashKernelFile(toPath, work, sum, version, commit, bytes, false) || strcmp(sum, pending.toSha256) != 0)
            return Fail(env, pending.to, " has changed since the update; config.txt not switched");
        int status = 0;
        const char* error = nullptr;
        if (!SwitchConfigKernel(env.drive, env.sections, pending.from, pending.to, switchBuf, status, error)) return Fail(env, "config.txt: ", error);
    } else if (state != platform::OtaTrial::FINISH) {
        return "no update to finish";
    }
    // update.txt (前の版に戻すための記録) を書いてから、記録と tryboot.txt を消す。途中で止まっても、次の起動で FINISH からやり直す
    char text[platform::UPDATE_TXT_MAX];
    const size_t n = platform::otaFormatUpdateTxt(pending, text, sizeof text);
    if (n == 0 || platform::replaceFile(fs, p.update, p.updateNew, text, (unsigned)n) != platform::FsResult::OK) return "cannot write /pix68k/update.txt";
    OtaDropTrial(env);
    return nullptr;
}
