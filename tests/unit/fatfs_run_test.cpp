// FatFs の f_read() の書き換え (tools/fatfs_run_patch.sh、#801): fast seek の表のあるファイルで、ディスクの上で続いている
// クラスタを 1 回の disk_read() で読む。読んだ中身と、そのあとの読み書きの位置が変わらないことを、メモリの上の FAT の
// ディスクで確かめる (表のないファイルは元の動きのままなので、回数はそれと比べる)
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "ff_host.h" // diskio.h より先に
#include "diskio.h"
#include "test_check.h"

namespace {
constexpr LBA_t kMaxSectors = 80000;   // 40MB。512 バイトのクラスタで FAT32 になる
constexpr LBA_t kSmallSectors = 40000; // 20MB (FAT12 と FAT16)
LBA_t g_sectors = kSmallSectors;
std::vector<BYTE> g_disk(kMaxSectors * 512);
unsigned g_reads = 0;   // disk_read() の回数
UINT g_maxCount = 0;    // 1 回の最大のセクタ数
bool g_crossed = false; // 1 クラスタより長い読み込みが、バッファの 64KB の境目をまたいだ
UINT g_cluster = 0;     // クラスタの大きさ (セクタ数)
} // namespace

extern "C" {
DSTATUS disk_initialize(BYTE) { return 0; }
DSTATUS disk_status(BYTE) { return 0; }
DRESULT disk_read(BYTE, BYTE* buf, LBA_t sector, UINT count) {
    if (sector + count > g_sectors) return RES_PARERR;
    memcpy(buf, &g_disk[sector * 512], count * 512);
    g_reads++;
    if (count > g_maxCount) g_maxCount = count;
    if (count > g_cluster && ((uintptr_t)buf >> 16) != (((uintptr_t)buf + count * 512 - 1) >> 16)) g_crossed = true;
    return RES_OK;
}
DRESULT disk_write(BYTE, const BYTE* buf, LBA_t sector, UINT count) {
    if (sector + count > g_sectors) return RES_PARERR;
    memcpy(&g_disk[sector * 512], buf, count * 512);
    return RES_OK;
}
DRESULT disk_ioctl(BYTE, BYTE cmd, void* buf) {
    if (cmd == GET_SECTOR_COUNT) *(LBA_t*)buf = g_sectors;
    if (cmd == GET_SECTOR_SIZE) *(WORD*)buf = 512;
    if (cmd == GET_BLOCK_SIZE) *(DWORD*)buf = 1;
    return RES_OK;
}
void* ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void* p) { free(p); }
}

namespace {
constexpr UINT kChunk = 16384;
constexpr UINT kSize = 40 * kChunk + 700; // 端数のあるファイル
std::vector<BYTE> g_room(5 * 65536);
BYTE* const g_buf = (BYTE*)(((uintptr_t)g_room.data() + 65535) & ~(uintptr_t)65535); // 64KB の境目から 256KB

uint32_t g_rand = 1;
uint32_t rnd(uint32_t n) {
    g_rand = g_rand * 1664525u + 1013904223u;
    return (g_rand >> 8) % n;
}

// kind (FM_FAT / FM_FAT32) でフォーマットし直して、つなぐ
void format(FATFS& fs, BYTE kind, UINT cluster) {
    static BYTE work[4096];
    const MKFS_PARM opt = {kind, 0, 0, 0, cluster};
    g_sectors = kind == FM_FAT32 ? kMaxSectors : kSmallSectors;
    g_cluster = cluster / 512;
    CHECK_EQ(f_mkfs("0:", &opt, work, sizeof work), FR_OK);
    CHECK_EQ(f_mount(&fs, "0:", 1), FR_OK);
    CHECK_EQ(fs.csize, g_cluster);
}

// path を作る。fragment なら、別のファイルと交互に書いて、続いているクラスタを 1 個から数個に切る
void create(const char* path, const std::vector<BYTE>& data, bool fragment) {
    static FIL f, other;
    UINT n;
    CHECK_EQ(f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE), FR_OK);
    if (fragment) CHECK_EQ(f_open(&other, "0:/other", FA_CREATE_ALWAYS | FA_WRITE), FR_OK);
    for (UINT at = 0; at < data.size(); at += n) {
        UINT len = fragment ? (1 + rnd(12)) * g_cluster * 512 : (UINT)data.size();
        if (len > data.size() - at) len = (UINT)data.size() - at;
        CHECK_EQ(f_write(&f, &data[at], len, &n), FR_OK);
        CHECK_EQ(n, len);
        if (fragment) {
            UINT m;
            CHECK_EQ(f_write(&other, &data[0], g_cluster * 512, &m), FR_OK);
        }
        if (n == 0) return;
    }
    if (fragment) CHECK_EQ(f_close(&other), FR_OK);
    CHECK_EQ(f_close(&f), FR_OK);
}

DWORD g_table[4096];
void open(FIL& f, const char* path, bool fast) {
    CHECK_EQ(f_open(&f, path, FA_READ | FA_WRITE), FR_OK);
    if (!fast) return;
    g_table[0] = 4096;
    f.cltbl = g_table;
    CHECK_EQ(f_lseek(&f, CREATE_LINKMAP), FR_OK);
}

// at から len バイトを buf に読んで比べる
void readCheck(FIL& f, const std::vector<BYTE>& data, BYTE* buf, UINT len) {
    const UINT at = (UINT)f_tell(&f);
    const UINT want = len > data.size() - at ? (UINT)data.size() - at : len;
    UINT n = 0;
    memset(buf, 0xEE, len);
    CHECK_EQ(f_read(&f, buf, len, &n), FR_OK);
    CHECK_EQ(n, want);
    CHECK_EQ(memcmp(buf, &data[at], want), 0);
    CHECK_EQ(f_tell(&f), at + want);
}

// 1 チャンク (16KB) を読むときの disk_read() の回数
unsigned chunkReads(FIL& f, const std::vector<BYTE>& data, UINT chunk, BYTE* buf) {
    CHECK_EQ(f_lseek(&f, chunk * kChunk), FR_OK);
    g_reads = 0;
    readCheck(f, data, buf, kChunk);
    return g_reads;
}

// 1 回の読み込みの結果 (FRESULT、読めた長さ、そのあとの位置、中身)
struct Result {
    FRESULT r = FR_OK;
    UINT n = 0;
    FSIZE_t at = 0;
    std::vector<BYTE> bytes;
};
Result readOnce(const char* path, UINT at, BYTE* buf, UINT len) {
    static FIL f;
    Result x;
    open(f, path, true);
    CHECK_EQ(f_lseek(&f, at), FR_OK);
    x.r = f_read(&f, buf, len, &x.n);
    x.at = f_tell(&f);
    x.bytes.assign(buf, buf + x.n);
    f_close(&f);
    return x;
}

// FAT の鎖がファイルの大きさより短いとき、元の f_read() と同じ所で同じエラーになること。元の動きは、そろっていないバッファで
// 読んで確かめる (まとめる対象にならない)。entry は鎖を切る所に書く値
void testShortChain(FATFS& fs, const std::vector<BYTE>& data, DWORD entry) {
    static FIL f;
    create("0:/short", data, false);
    open(f, "0:/short", false);
    const DWORD first = f.obj.sclust;
    CHECK_EQ(f_close(&f), FR_OK);
    const UINT keep = 21; // 残すクラスタの数
    const LBA_t fat = fs.fatbase;
    const DWORD last = first + keep - 1;
    const BYTE type = fs.fs_type; // 外すと 0 になる
    CHECK_EQ(f_mount(nullptr, "0:", 0), FR_OK);
    if (type == FS_FAT32) {
        BYTE* p = &g_disk[fat * 512 + last * 4];
        CHECK_EQ(p[0] | p[1] << 8 | p[2] << 16, last + 1); // 続いているファイル
        for (int i = 0; i < 4; i++) p[i] = (BYTE)(entry >> (8 * i));
    } else {
        BYTE* p = &g_disk[fat * 512 + last * 2];
        CHECK_EQ(p[0] | p[1] << 8, last + 1);
        for (int i = 0; i < 2; i++) p[i] = (BYTE)(entry >> (8 * i));
    }
    CHECK_EQ(f_mount(&fs, "0:", 1), FR_OK);
    const UINT end = keep * g_cluster * 512;
    const UINT starts[] = {0, end - 2 * 512, end / 2 / 512 * 512, end - g_cluster * 512};
    for (UINT at : starts)
        for (UINT len : {kChunk, 2 * kChunk, 3 * kChunk}) {
            const Result was = readOnce("0:/short", at, g_buf + 4, len);
            const Result now = readOnce("0:/short", at, g_buf, len);
            CHECK_EQ(now.r, was.r);
            CHECK_EQ(now.n, was.n);
            CHECK_EQ(now.at, was.at);
            CHECK_EQ(now.bytes == was.bytes, 1);
            CHECK_EQ(now.r, at + len > end ? FR_INT_ERR : FR_OK);
            CHECK_EQ(now.n, at + len > end ? end - at : len);
            CHECK_EQ(memcmp(now.bytes.data(), &data[at], now.n), 0);
        }
}

void testCluster(UINT cluster, BYTE kind, BYTE type) {
    static FATFS fs;
    static FIL f;
    format(fs, kind, cluster);
    if (type) CHECK_EQ(fs.fs_type, type);
    std::vector<BYTE> data(kSize);
    for (BYTE& b : data) b = (BYTE)rnd(256);

    // 続いているファイル: 表がなければクラスタごと、あれば 1 回
    create("0:/run", data, false);
    open(f, "0:/run", false);
    g_maxCount = 0;
    const unsigned before = chunkReads(f, data, 5, g_buf);
    CHECK_EQ(g_maxCount, cluster > kChunk ? 32 : g_cluster);
    CHECK_EQ(before >= (cluster > kChunk ? 1 : kChunk / cluster), 1); // FAT を読む分だけ多いことがある
    CHECK_EQ(f_close(&f), FR_OK);
    open(f, "0:/run", true);
    const unsigned after = chunkReads(f, data, 5, g_buf);
    CHECK_EQ(after, 1);
    printf("FAT%d, %5u-byte clusters: 16KB in %u -> %u disk_read()\n", fs.fs_type == FS_FAT12 ? 12 : fs.fs_type == FS_FAT16 ? 16 : 32, cluster, before, after);
    // そろっていないバッファは元のまま。64KB の境目をまたぐバッファは、そこで分ける
    CHECK_EQ(chunkReads(f, data, 6, g_buf + 4), cluster > kChunk ? 1 : kChunk / cluster);
    g_crossed = false;
    if (cluster < kChunk) CHECK_EQ(chunkReads(f, data, 7, g_buf + 65536 - 8192), 2);
    CHECK_EQ(g_crossed, 0);
    // 長い読み込みでも、1 回は 16KB (クラスタが大きければクラスタ) まで
    CHECK_EQ(f_lseek(&f, 0), FR_OK);
    g_maxCount = 0;
    readCheck(f, data, g_buf, 10 * kChunk);
    CHECK_EQ(g_maxCount, cluster > kChunk ? g_cluster : 32);
    CHECK_EQ(f_close(&f), FR_OK);

    // 断片のファイル: f_lseek() をはさまない読み書きも混ぜて、メモリの写しと比べる
    create("0:/frag", data, true);
    open(f, "0:/frag", true);
    for (int i = 0; i < 6000; i++) {
        if (rnd(3) == 0) CHECK_EQ(f_lseek(&f, rnd(2) ? rnd(kSize) : rnd(kSize / 512) * 512), FR_OK);
        if (f_tell(&f) == kSize) CHECK_EQ(f_lseek(&f, 0), FR_OK);
        // 長さは、セクタの倍数、クラスタの倍数、端数。位置もそろえたりずらしたりする
        const UINT shape = rnd(4);
        UINT len = shape == 0 ? 1 + rnd(3000) : shape == 1 ? (1 + rnd(40)) * 512 : shape == 2 ? (1 + rnd(6)) * cluster : kChunk;
        if (len > 65536) len = 65536;
        BYTE* buf = g_buf + rnd(2048) * 64 + (rnd(4) ? 0 : rnd(64));
        if (rnd(3)) {
            readCheck(f, data, buf, len);
        } else { // 書く (sync しない。FIL のバッファに残ったセクタを、あとの読み込みがまたぐ)
            const UINT at = (UINT)f_tell(&f);
            if (len > kSize - at) len = kSize - at; // 表のあるファイルは伸ばせない
            for (UINT k = 0; k < len; k++) buf[k] = (BYTE)rnd(256);
            memcpy(&data[at], buf, len);
            UINT n = 0;
            CHECK_EQ(f_write(&f, buf, len, &n), FR_OK);
            CHECK_EQ(n, len);
        }
        if (failures) return;
    }
    CHECK_EQ(g_crossed, 0);
    CHECK_EQ(f_close(&f), FR_OK);
    // 書いたものがディスクの上でも正しい (表なしで読み直す)
    open(f, "0:/frag", false);
    for (UINT at = 0; at < kSize; at += 65536) readCheck(f, data, g_buf, 65536);
    CHECK_EQ(f_close(&f), FR_OK);

    if (type) {
        for (DWORD entry : {type == FS_FAT32 ? (DWORD)0x0fffffff : (DWORD)0xffff, fs.n_fatent + 3}) { // 鎖の終わり、範囲の外の番号
            format(fs, kind, cluster);
            testShortChain(fs, data, entry);
        }
    }
}
} // namespace

int main() {
    for (UINT cluster : {512u, 1024u, 2048u, 4096u, 8192u, 16384u, 32768u}) testCluster(cluster, FM_FAT, 0);
    testCluster(512, FM_FAT, FS_FAT16);
    testCluster(512, FM_FAT32, FS_FAT32);
    return finish();
}
