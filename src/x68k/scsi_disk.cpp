// SCSI のハードディスクのコマンドの中身 (説明と根拠は scsi_disk.h)。
#include "x68k/scsi_disk.h"

#include <string.h>

namespace x68k {
namespace scsi {

void inquiryData(uint8_t* buf, bool cd, bool present) {
    memset(buf, 0, INQUIRY_BYTES);
    if (!present) {
        buf[0] = 0x7f;
    } else {
        buf[0] = cd ? 0x05 : 0x00;
        buf[1] = cd ? 0x80 : 0x00;
    }
    buf[2] = 2; // ANSI の版: SCSI-2 (コマンドとセンスデータを SCSI-2 に沿って作っている)
    buf[3] = 2; // 応答データの形式: SCSI-2
    buf[4] = 31;
    memcpy(buf + 8, "PIX68K  ", 8);
    memcpy(buf + 16, cd ? "CD-ROM DRIVE    " : "HARD DISK       ", 16);
    memcpy(buf + 32, "1.00", 4);
}

void senseData(uint8_t* buf, uint8_t code, uint8_t key, uint8_t asc, uint8_t ascq) {
    memset(buf, 0, SENSE_BYTES);
    buf[0] = code ? code : 0x70;
    buf[2] = key;
    buf[7] = 10;
    buf[12] = asc;
    buf[13] = ascq;
}

bool modeSenseData(uint8_t* buf, const uint8_t* cdb, const uint8_t (*pages)[MODE_PAGE_BYTES], int count,
                   const BlockDescriptor& desc, bool writeProtected, uint32_t& len, uint8_t& asc, bool changeable) {
    const bool ten = cdb[0] == OP_MODE_SENSE10;
    const uint8_t pc = cdb[2] >> 6, page = cdb[2] & 0x3f;
    const bool dbd = (cdb[1] & 0x08) != 0;
    const uint32_t alloc = ten ? be16(cdb + 7) : cdb[4];
    if (pc == 3) {
        asc = ASC_NO_SAVING;
        return false;
    }
    bool found = page == 0x3f || page == 0x00;
    for (int i = 0; i < count; i++) found = found || pages[i][0] == page;
    if (!found) {
        asc = ASC_BAD_CDB_FIELD;
        return false;
    }
    memset(buf, 0, MODE_SENSE_MAX);
    uint32_t n = ten ? 8 : 4;
    if (!dbd) {
        uint8_t* b = buf + n;
        b[0] = desc.density;
        put24(b + 1, desc.blocks > 0xffffff ? 0xffffff : desc.blocks);
        put24(b + 5, desc.blockSize);
        n += 8;
    }
    for (int i = 0; i < count; i++) {
        const uint8_t* p = pages[i];
        if (page != 0x3f && page != p[0]) continue;
        const uint32_t size = 2u + p[1];
        // PC=1 (変えられるビット) で、変えられるビットを持たないページは、ページコードと長さの 2 バイトだけを写す
        // (残りは上の memset() の 0)。変えられるビットを持つページ (changeable) は、呼び出し側が用意したビットをそのまま返す。
        // 2 バイトの写しを大きさが変数の memcpy() と分けて書くのは、GCC 13 が大きさの条件式付き memcpy() を
        // 1 つの memcpy() の呼び出しにまとめ、PC=1 の分岐では大きさ 2 の定数で呼んでいたため。tools/baremetal_hot_mem.sh が
        // これを小さい定数の memcpy() の呼び出しとして見つけた (#609)
        buf[n] = p[0];
        buf[n + 1] = p[1];
        if (!(pc == 1 && !changeable)) memcpy(buf + n + 2, p + 2, size - 2);
        n += size;
    }
    const uint8_t wp = writeProtected ? 0x80 : 0x00;
    if (ten) {
        put16(buf, n - 2);
        buf[3] = wp;
        put16(buf + 6, dbd ? 0 : 8);
    } else {
        buf[0] = (uint8_t)(n - 1);
        buf[2] = wp;
        buf[3] = dbd ? 0 : 8;
    }
    len = alloc < n ? alloc : n;
    return true;
}

namespace {

DiskResult good() { return DiskResult(); }

DiskResult check(uint8_t key, uint8_t asc) {
    DiskResult r;
    r.kind = DiskResult::CHECK;
    r.key = key;
    r.asc = asc;
    return r;
}

DiskResult transfer(DiskResult::Kind kind, uint32_t len, uint64_t offset = 0) {
    if (!len) return good(); // 転送するバイトがなければ、すぐにステータスへ
    DiskResult r;
    r.kind = kind;
    r.len = len;
    r.offset = offset;
    return r;
}

DiskResult readWrite(const HardDiskImage& img, bool write, uint32_t lba, uint32_t count) {
    const uint32_t blocks = img.blocks(), size = img.blockSize();
    if (lba > blocks || count > blocks - lba) return check(KEY_ILLEGAL, ASC_LBA_RANGE);
    if (write && img.writeProtected()) return check(KEY_PROTECT, ASC_PROTECTED);
    return transfer(write ? DiskResult::DISK_OUT : DiskResult::DISK_IN, count * size, (uint64_t)lba * size);
}

// ハードディスクの MODE SENSE のページ: 03h (フォーマットのパラメータ。SCSI-2 の 9.3.3.3、表 163) と
// 04h (ドライブの形。9.3.3.7、表 171)。イメージに形はないので、1 シリンダを 8 ヘッド × 32 セクタとして、
// シリンダ数をブロック数から決める (端数は切り捨て)
void diskModePages(const HardDiskImage& img, uint8_t (*pages)[MODE_PAGE_BYTES]) {
    const uint32_t kHeads = 8, kSectors = 32;
    const uint32_t cylinders = img.blocks() / (kHeads * kSectors);
    memset(pages, 0, 2 * MODE_PAGE_BYTES);
    uint8_t* f = pages[0];
    f[0] = 0x03;
    f[1] = 0x16;
    put16(f + 2, kHeads);           // 1 ゾーンのトラック数 (1 シリンダ)
    put16(f + 10, kSectors);        // 1 トラックのセクタ数
    put16(f + 12, img.blockSize()); // 物理セクタのバイト数
    put16(f + 14, 1);               // インタリーブ
    f[20] = 0x40;                   // HSEC: ハードセクタ
    uint8_t* g = pages[1];
    g[0] = 0x04;
    g[1] = 0x16;
    put24(g + 2, cylinders > 0xffffff ? 0xffffff : cylinders ? cylinders : 1);
    g[5] = (uint8_t)kHeads;
    put16(g + 20, 3600); // 回転数 (rpm)
}

} // namespace

DiskResult diskCommand(const uint8_t* cdb, const HardDiskImage& img, uint8_t* buf) {
    switch (cdb[0]) {
    case OP_TEST_UNIT_READY:
    case OP_REZERO_UNIT:
    case OP_START_STOP_UNIT:
    case OP_SEND_DIAGNOSTIC:   // SEND DIAGNOSTIC
    case OP_PREVENT_ALLOW:     // PREVENT ALLOW MEDIUM REMOVAL
    case OP_SYNCHRONIZE_CACHE: // SYNCHRONIZE CACHE
        return good();
    case OP_FORMAT_UNIT: // FORMAT UNIT: 中身はそのまま (初期化のあとの中身は決まっていない)
        return img.writeProtected() ? check(KEY_PROTECT, ASC_PROTECTED) : good();
    case OP_READ6:  // READ(6): 番地は 21 ビット、ブロック数 0 は 256
    case OP_WRITE6: // WRITE(6)
        return readWrite(img, cdb[0] == OP_WRITE6, be24(cdb + 1) & 0x1fffff, cdb[4] ? cdb[4] : 256);
    case OP_READ10:       // READ(10): ブロック数 0 は、何も転送しない
    case OP_WRITE10:      // WRITE(10)
    case OP_WRITE_VERIFY: // WRITE AND VERIFY
        return readWrite(img, cdb[0] != OP_READ10, be32(cdb + 2), be16(cdb + 7));
    case OP_SEEK6:
    case OP_SEEK10:
    case OP_VERIFY: {
        // VERIFY: データは転送しない。長さ 0 はエラーではない (SCSI-2 の 9.2.19)。範囲の見方は READ(10) と同じ。
        // SEEK は、ないブロックの番地ならエラー
        const bool verify = cdb[0] == OP_VERIFY;
        const uint32_t lba = cdb[0] == OP_SEEK6 ? be24(cdb + 1) & 0x1fffff : be32(cdb + 2);
        const uint32_t count = verify ? be16(cdb + 7) : 1;
        if (lba > img.blocks() || count > img.blocks() - lba) return check(KEY_ILLEGAL, ASC_LBA_RANGE);
        return good();
    }
    case OP_MODE_SELECT6: return transfer(DiskResult::BUF_OUT, cdb[4]);         // MODE SELECT(6): 受け取るだけ
    case OP_MODE_SELECT10: return transfer(DiskResult::BUF_OUT, be16(cdb + 7)); // MODE SELECT(10)
    case OP_MODE_SENSE6:
    case OP_MODE_SENSE10: {
        uint8_t pages[2][MODE_PAGE_BYTES];
        diskModePages(img, pages);
        const BlockDescriptor desc = {0x00, img.blocks(), img.blockSize()};
        uint32_t len = 0;
        uint8_t asc = 0;
        if (!modeSenseData(buf, cdb, pages, 2, desc, img.writeProtected(), len, asc)) return check(KEY_ILLEGAL, asc);
        return transfer(DiskResult::BUF_IN, len);
    }
    case OP_READ_CAPACITY: // READ CAPACITY: 最後の論理ブロックの番地と、ブロックの長さ (Inside X68000 の図 31)
        put32(buf, img.blocks() - 1);
        put32(buf + 4, img.blockSize());
        return transfer(DiskResult::BUF_IN, 8);
    default: return check(KEY_ILLEGAL, ASC_INVALID_COMMAND);
    }
}

} // namespace scsi
} // namespace x68k
