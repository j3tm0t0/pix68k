// Pi だけで更新する機能 (#438) の、試してから切り替える手順 (platform/ota_apply.h) の途中で電源が切れたときに、
// 起動に使うファイル (config.txt と、その kernel= のファイル) が残り、次の起動で続きか後始末ができるか。
// update_cut_test.cpp と同じく、Circle の FatFs をホストで動かし、メモリの上の FAT のディスクで、ベアメタル版
// (baremetal/ota_update.cpp) と同じ順に書く。セクタの書き込みを 1 回目、2 回目 … で打ち切り、毎回マウントし直して確かめる。
//   用意 (前の版が動いている): 新しいカーネルを書く → update-pending.txt → tryboot.txt
//   仕上げ (新しい版が試しの起動で動いている): config.txt の 1 セクタを書き換える → update.txt → tryboot.txt と update-pending.txt を消す
#include <stdlib.h>
#include <string.h>

#include "ff_host.h" // diskio.h より先に
#include "diskio.h"
#include "platform/config_kernel.h"
#include "platform/net_files.h"
#include "platform/ota_apply.h"
#include "test_check.h"

namespace {
constexpr int kSectors = 72000; // 35MB (FAT32 になる大きさ)
BYTE g_disk[kSectors * 512], g_base[kSectors * 512];
long g_left = -1; // あと何セクタ書けるか (-1 なら制限なし)
bool g_error = false; // 打ち切った後の書き込みをエラーにする (false なら黙って捨てる)
long g_writes = 0;
} // namespace

extern "C" {
DSTATUS disk_initialize(BYTE) { return 0; }
DSTATUS disk_status(BYTE) { return 0; }
DRESULT disk_read(BYTE, BYTE* buf, LBA_t sector, UINT count) {
    memcpy(buf, g_disk + sector * 512, count * 512);
    return RES_OK;
}
DRESULT disk_write(BYTE, const BYTE* buf, LBA_t sector, UINT count) {
    for (UINT i = 0; i < count; i++) {
        g_writes++;
        if (g_left == 0) {
            if (g_error) return RES_ERROR;
            continue;
        }
        if (g_left > 0) g_left--;
        memcpy(g_disk + (sector + i) * 512, buf + i * 512, 512);
    }
    return RES_OK;
}
DRESULT disk_ioctl(BYTE, BYTE cmd, void* buf) {
    if (cmd == GET_SECTOR_COUNT) *(LBA_t*)buf = kSectors;
    if (cmd == GET_SECTOR_SIZE) *(WORD*)buf = 512;
    if (cmd == GET_BLOCK_SIZE) *(DWORD*)buf = 1;
    return RES_OK;
}
void* ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void* p) { free(p); }
}

namespace {
constexpr UINT kSize = 70000; // カーネルの代わり
BYTE g_old[kSize], g_new[kSize], g_stale[kSize], g_buf[kSize + 16];
// 2 つ目は、kernel= が 2 番目のセクタにある (配布している config.txt の Pi 4 / Pi 5 と同じ)
#define CONFIG_HEAD "# 0123456789012345678901234567890123456789012345678901234567890\n"
#define CONFIG_TAIL "# comment\narm_64bit=1\n[pi4]\nkernel=kernel8-rpi4.img\n[pi3]\nkernel=kernel8.img\ngpu_mem=64\n[all]\n"
const char kConfig1[] = CONFIG_TAIL;
const char kConfig2[] = CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_HEAD CONFIG_TAIL;
const char* g_config = kConfig1;
UINT g_configSize = sizeof kConfig1 - 1;
const char* const kPi3B[] = {"pi3", nullptr};

struct Fs {
    platform::FsResult conv(FRESULT r) {
        if (r == FR_OK) return platform::FsResult::OK;
        return r == FR_NO_FILE || r == FR_NO_PATH ? platform::FsResult::NO_FILE : platform::FsResult::ERROR;
    }
    platform::FsResult exists(const char* p) { FILINFO fi; return conv(f_stat(p, &fi)); }
    bool isDirectory(const char* p) { FILINFO fi; return f_stat(p, &fi) == FR_OK && (fi.fattrib & AM_DIR) != 0; }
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
        const char* colon = strchr(b, ':');
        return conv(f_rename(a, colon ? colon + 1 : b));
    }
};

bool put(const char* path, const void* data, UINT n) {
    char part[64], old[64];
    platform::withSuffix(path, ".ota", part, sizeof part);
    platform::withSuffix(path, ".old", old, sizeof old);
    FIL f;
    if (f_open(&f, part, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    for (UINT i = 0; i < n;) {
        UINT k = n - i > 32768 ? 32768 : n - i, done = 0;
        if (f_write(&f, (const BYTE*)data + i, k, &done) != FR_OK || done != k) return false;
        i += k;
    }
    const FRESULT s = f_sync(&f), c = f_close(&f);
    if (s != FR_OK || c != FR_OK) return false;
    Fs fs;
    return platform::commitUpload(fs, path, part, old) == platform::FsResult::OK;
}

bool load(const char* path, void* data, UINT max, UINT& n) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    const bool ok = f_read(&f, data, max, &n) == FR_OK;
    f_close(&f);
    return ok;
}

struct Sector {
    BYTE pdrv;
    LBA_t sect;
    bool read(uint8_t* b) { return disk_read(pdrv, b, sect, 1) == RES_OK; }
    bool write(const uint8_t* b) { return disk_write(pdrv, b, sect, 1) == RES_OK; }
    bool sync() { return disk_ioctl(pdrv, CTRL_SYNC, nullptr) == RES_OK; }
};

bool switchTo(const char* from, const char* to) {
    FIL f;
    static char text[1024];
    UINT n = 0, one = 0;
    uint8_t b1[512], b2[512];
    if (f_open(&f, "0:/config.txt", FA_READ) != FR_OK) return false;
    if (f_read(&f, text, sizeof text, &n) != FR_OK) return false;
    size_t off = 0;
    if (platform::planKernelSwitch(text, n, kPi3B, 3, from, to, off) != nullptr) return false;
    BYTE c;
    if (f_lseek(&f, off) != FR_OK || f_read(&f, &c, 1, &one) != FR_OK || one != 1) return false;
    Sector d{f.obj.fs->pdrv, f.sect};
    const bool ok = platform::switchKernelSector(d, text, n, off, to, b1, b2) == platform::SwitchResult::OK;
    f_close(&f);
    return ok;
}

platform::OtaPending makePending() {
    platform::OtaPending p;
    strcpy(p.from, "kernel8.img");
    strcpy(p.to, "pix68k8.img");
    strcpy(p.fromVersion, "v0.3.0");
    strcpy(p.fromCommit, "abc1234");
    memset(p.fromSha256, 'a', 64);
    strcpy(p.toVersion, "v0.3.1");
    strcpy(p.toCommit, "def5678");
    memset(p.toSha256, 'b', 64);
    return p;
}

// 用意 (ota_update.cpp の OtaWriteUpdate() の tryboot のほう)。書き込みを捨てているときは、読み戻しの確認で止まる
bool prepare() {
    Fs fs;
    UINT n = 0;
    if (!put("0:/pix68k8.img", g_new, kSize)) return false;
    if (!load("0:/pix68k8.img", g_buf, sizeof g_buf, n) || n != kSize || memcmp(g_buf, g_new, kSize) != 0) return false;
    char text[platform::OTA_PENDING_MAX];
    const size_t pn = platform::otaFormatPending(makePending(), text, sizeof text);
    if (platform::replaceFile(fs, "0:/pix68k/update-pending.txt", "0:/pix68k/update-pending.new", text, (unsigned)pn) != platform::FsResult::OK)
        return false;
    platform::OtaApplyPlan plan;
    if (platform::planOtaApply(g_config, g_configSize, kPi3B, 3, plan) != nullptr) return false;
    static char tryboot[1024];
    platform::otaTrybootText(g_config, g_configSize, plan, tryboot);
    return platform::replaceFile(fs, "0:/tryboot.txt", "0:/tryboot.new", tryboot, g_configSize) == platform::FsResult::OK;
}

// 仕上げ (OtaFinishTrial())。state は SWITCH か FINISH
bool finish(platform::OtaTrial state) {
    Fs fs;
    if (state == platform::OtaTrial::SWITCH && !switchTo("kernel8.img", "pix68k8.img")) return false;
    char text[platform::UPDATE_TXT_MAX];
    const size_t n = platform::otaFormatUpdateTxt(makePending(), text, sizeof text);
    if (platform::replaceFile(fs, "0:/pix68k/update.txt", "0:/pix68k/update.new", text, (unsigned)n) != platform::FsResult::OK) return false;
    f_unlink("0:/tryboot.txt");
    f_unlink("0:/tryboot.new");
    f_unlink("0:/pix68k/update-pending.txt");
    f_unlink("0:/pix68k/update-pending.new");
    return true;
}

static FATFS g_fs;
bool mount() { return f_mount(&g_fs, "0:", 1) == FR_OK; }

// config.txt と、その kernel= のファイル。0 = 前の版で起動する、1 = 新しい版、-1 = 起動できない
int bootable(const char* configName = "0:/config.txt") {
    if (!mount()) return -1;
    static char text[1024];
    UINT n = 0;
    if (!load(configName, text, sizeof text, n) || n != g_configSize) return -1;
    const platform::ConfigKernel k = platform::findConfigKernel(text, n, kPi3B);
    if (k.error != nullptr || k.length != 11) return -1;
    char path[32] = "0:/";
    memcpy(path + 3, text + k.offset, 11);
    path[14] = 0;
    const bool isNew = strcmp(path, "0:/pix68k8.img") == 0;
    memcpy(text + k.offset, "kernel8.img", 11);
    if (memcmp(text, g_config, n) != 0) return -1; // 値のほかは変わっていない
    if (!load(path, g_buf, sizeof g_buf, n) || n != kSize) return -1;
    return memcmp(g_buf, isNew ? g_new : g_old, kSize) == 0 ? isNew : -1;
}

// 起動したときの判定 (OtaReadTrial())。running は 0 = 前の版、1 = 新しい版
platform::OtaTrial trial(int running) {
    static char text[platform::OTA_PENDING_MAX + 1], config[1024];
    UINT n = 0, cn = 0;
    FILINFO fi;
    if (f_stat("0:/pix68k/update-pending.txt", &fi) != FR_OK) return platform::OtaTrial::NONE;
    platform::OtaPending p;
    if (!load("0:/pix68k/update-pending.txt", text, platform::OTA_PENDING_MAX, n) || !platform::otaParsePending(text, n, 3, p))
        return platform::OtaTrial::FOREIGN;
    char name[24] = "";
    const char* kernelName = nullptr;
    if (load("0:/config.txt", config, sizeof config, cn)) {
        const platform::ConfigKernel k = platform::findConfigKernel(config, cn, kPi3B);
        if (k.error == nullptr && k.length < sizeof name) {
            memcpy(name, config + k.offset, k.length);
            kernelName = name;
        }
    }
    return platform::otaResolveTrial(&p, kernelName, running ? "v0.3.1" : "v0.3.0", running ? "def5678" : "abc1234");
}

bool exists(const char* path) {
    FILINFO fi;
    return f_stat(path, &fi) == FR_OK;
}

// 前の版に戻す判定が、今の config.txt と update.txt で通るか (新しい版が動いているとして)
bool canRollBack() {
    static char config[1024], update[platform::UPDATE_TXT_MAX];
    UINT cn = 0, un = 0;
    if (!load("0:/config.txt", config, sizeof config, cn) || !load("0:/pix68k/update.txt", update, sizeof update, un)) return false;
    platform::RollbackPlan plan;
    return platform::planRollback(config, cn, update, un, kPi3B, 3, "v0.3.1", "def5678", plan) == nullptr;
}
} // namespace

int main() {
    for (UINT i = 0; i < kSize; i++) {
        g_old[i] = (BYTE)(i * 7 + 1);
        g_new[i] = (BYTE)(i * 13 + 5);
        g_stale[i] = (BYTE)(i * 29 + 9);
    }
    static BYTE prepared[sizeof g_disk];
    for (int second = 0; second < 2; second++) {
        if (second) {
            g_config = kConfig2;
            g_configSize = sizeof kConfig2 - 1;
        }
        for (int fmt = 0; fmt < 2; fmt++) {
            for (int stale = 0; stale < 2; stale++) {
                static BYTE work[4096];
                g_left = -1;
                memset(g_disk, 0, sizeof g_disk);
                const MKFS_PARM opt = {(BYTE)(fmt == 0 ? FM_FAT : FM_FAT32), 0, 0, 0, fmt == 0 ? 2048u : 512u};
                CHECK_EQ(f_mkfs("0:", &opt, work, sizeof work), FR_OK);
                CHECK_EQ(mount(), true);
                CHECK_EQ(f_mkdir("0:/pix68k"), FR_OK);
                CHECK_EQ(put("0:/config.txt", g_config, g_configSize), true);
                CHECK_EQ(put("0:/kernel8.img", g_old, kSize), true);
                if (stale) { // 前の更新の残り (使っていない名前の古い版と、その update.txt)
                    CHECK_EQ(put("0:/pix68k8.img", g_stale, kSize), true);
                    CHECK_EQ(put("0:/pix68k/update.txt", "previous=x\n", 11), true);
                }
                f_unmount("0:");
                memcpy(g_base, g_disk, sizeof g_disk);

                // ---- 用意。切らなければ: config.txt は前のまま、tryboot.txt は新しい版、記録がある
                g_writes = 0;
                CHECK_EQ(mount(), true);
                CHECK_EQ(prepare(), true);
                const long total = g_writes;
                CHECK_EQ(total > 20, true);
                CHECK_EQ(bootable(), 0);
                CHECK_EQ(bootable("0:/tryboot.txt"), 1);
                CHECK_EQ(trial(0) == platform::OtaTrial::FAILED, true); // 前の版で起動したら、後始末
                CHECK_EQ(trial(1) == platform::OtaTrial::SWITCH, true); // 新しい版で起動したら、切り替え
                CHECK_EQ(canRollBack(), false);                         // まだ戻す項目は出ない
                memcpy(prepared, g_disk, sizeof g_disk);
                // どこで切れても: config.txt は前の版で起動できる。tryboot.txt があれば (tryboot を頼んだあとに読まれうる)、
                // 中身が全部あって、新しいカーネルのファイルも全部ある。記録は、ないか、読めて後始末になる
                for (int error = 0; error < 2; error++) {
                    for (long cut = 0; cut < total; cut++) {
                        memcpy(g_disk, g_base, sizeof g_disk);
                        CHECK_EQ(mount(), true);
                        g_left = cut;
                        g_error = error != 0;
                        prepare();
                        g_left = -1;
                        g_error = false;
                        f_unmount("0:");
                        CHECK_EQ(bootable(), 0);
                        if (exists("0:/tryboot.txt")) CHECK_EQ(bootable("0:/tryboot.txt"), 1);
                        const platform::OtaTrial t = trial(0);
                        CHECK_EQ(t == platform::OtaTrial::NONE || t == platform::OtaTrial::FAILED, true);
                        // 新しい版が試しの起動で動いたなら (tryboot.txt があったとき)、切り替えに進める
                        if (exists("0:/tryboot.txt")) CHECK_EQ(trial(1) == platform::OtaTrial::SWITCH, true);
                    }
                }

                // ---- 仕上げ。切らなければ: config.txt は新しい版、記録と tryboot.txt はなく、前の版に戻せる
                memcpy(g_disk, prepared, sizeof g_disk);
                g_writes = 0;
                CHECK_EQ(mount(), true);
                CHECK_EQ(finish(platform::OtaTrial::SWITCH), true);
                const long total2 = g_writes;
                CHECK_EQ(total2 > 3, true);
                CHECK_EQ(bootable(), 1);
                CHECK_EQ(trial(1) == platform::OtaTrial::NONE, true);
                CHECK_EQ(exists("0:/tryboot.txt"), false);
                CHECK_EQ(canRollBack(), true);
                // どこで切れても: config.txt は前か新しい版で起動できる。次に新しい版で起動すれば、続き (SWITCH か FINISH) を
                // やり直して同じ結果になる。前の版で起動すれば (config.txt を書き換える前に切れた)、後始末になる
                for (int error = 0; error < 2; error++) {
                    for (long cut = 0; cut < total2; cut++) {
                        memcpy(g_disk, prepared, sizeof g_disk);
                        CHECK_EQ(mount(), true);
                        g_left = cut;
                        g_error = error != 0;
                        finish(platform::OtaTrial::SWITCH);
                        g_left = -1;
                        g_error = false;
                        f_unmount("0:");
                        const int boot = bootable();
                        CHECK_EQ(boot == 0 || boot == 1, true);
                        const platform::OtaTrial t = trial(boot);
                        if (boot == 0) {
                            CHECK_EQ(t == platform::OtaTrial::FAILED, true);
                        } else {
                            // 記録が消えているなら、update.txt まで書けている
                            if (t == platform::OtaTrial::NONE) CHECK_EQ(canRollBack(), true);
                            else CHECK_EQ(t == platform::OtaTrial::FINISH, true);
                            if (t == platform::OtaTrial::FINISH) {
                                CHECK_EQ(mount(), true);
                                CHECK_EQ(finish(t), true);
                                CHECK_EQ(bootable(), 1);
                                CHECK_EQ(trial(1) == platform::OtaTrial::NONE, true);
                                CHECK_EQ(canRollBack(), true);
                            }
                        }
                    }
                }
            }
        }
    }
    return finish();
}
