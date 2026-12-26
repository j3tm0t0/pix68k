// SCSI のハードディスク (ダイレクトアクセス装置) のコマンドの中身。バスのフェーズとは切り離してあり、
// SPC (x68k/spc.cpp。内蔵 SCSI と外付け SCSI ボード) と、SASI ポートにつないだ SCSI 装置 (x68k/sasi.cpp。
// SxSI のような SASI ポート用の SCSI IOCS が使う) の両方から使う。
//
// 根拠にした資料: 「Inside X68000」の SCSI の章 (図 24 のコマンド、図 26 の INQUIRY、図 27、28 の MODE SENSE、
// 図 31 の READ CAPACITY、図 35 の拡張センスデータ)、SCSI-2 の規格 (X3T9.2/375R revision 10L)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない。
#pragma once

#include <stdint.h>

#include "x68k/hdd.h"

namespace x68k {
namespace scsi {

inline uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
inline uint32_t be24(const uint8_t* p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
inline uint32_t be32(const uint8_t* p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
inline void put16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
inline void put24(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 16);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)v;
}
inline void put32(uint8_t* p, uint32_t v) {
    put16(p, v >> 16);
    put16(p + 2, v & 0xffff);
}

// コマンドの長さ: 1 バイト目の上位 3 ビット (グループ) で決まる (SCSI-2 の 7.2.1)。
// グループ 3、4 (予約) と 6、7 (ベンダ固有) は 6 バイトとして受け取る
inline unsigned cdbSize(uint8_t op) {
    switch (op >> 5) {
    case 1:
    case 2: return 10;
    case 5: return 12;
    default: return 6;
    }
}

// ステータスとセンスキー (SCSI-2 の表 27、表 69)
enum : uint8_t { ST_GOOD = 0x00, ST_CHECK = 0x02 };
enum SenseKey : uint8_t {
    KEY_NONE = 0x0,
    KEY_NOT_READY = 0x2,
    KEY_MEDIUM_ERROR = 0x3,
    KEY_ILLEGAL = 0x5,
    KEY_ATTENTION = 0x6,
    KEY_PROTECT = 0x7,
    KEY_BLANK = 0x8,
};

// 追加センスコード (SCSI-2 の表 71)
enum AdditionalSense : uint8_t {
    ASC_WRITE_ERROR = 0x0c,
    ASC_READ_ERROR = 0x11,
    ASC_PARAMETER_LENGTH = 0x1a, // PARAMETER LIST LENGTH ERROR
    ASC_INVALID_COMMAND = 0x20, // INVALID COMMAND OPERATION CODE
    ASC_LBA_RANGE = 0x21,
    ASC_BAD_CDB_FIELD = 0x24,   // INVALID FIELD IN CDB
    ASC_NO_LUN = 0x25,
    ASC_BAD_PARAMETER = 0x26,   // INVALID FIELD IN PARAMETER LIST
    ASC_PROTECTED = 0x27,       // WRITE PROTECTED
    ASC_MEDIUM_CHANGED = 0x28,
    ASC_RESET = 0x29,           // POWER ON, RESET, OR BUS DEVICE RESET OCCURRED
    ASC_SEQUENCE = 0x2c,
    ASC_NO_SAVING = 0x39,
    ASC_NO_MEDIUM = 0x3a,
    ASC_REMOVAL_PREVENTED = 0x53, // クオリファイア 02h
    ASC_ILLEGAL_MODE_FOR_TRACK = 0x64,
};

// コマンドの操作コード。名前は T10 の操作コードの一覧 (https://www.t10.org/lists/op-num.htm) のもの。
// 48h (PLAY AUDIO TRACK INDEX) と A5h (PLAY AUDIO(12)) は SCSI-2 の CD-ROM 装置のコマンド (14 章)
enum : uint8_t {
    OP_TEST_UNIT_READY = 0x00,
    OP_REZERO_UNIT = 0x01,
    OP_REQUEST_SENSE = 0x03,
    OP_FORMAT_UNIT = 0x04,
    OP_READ6 = 0x08,
    OP_WRITE6 = 0x0a,
    OP_SEEK6 = 0x0b,
    OP_INQUIRY = 0x12,
    OP_MODE_SELECT6 = 0x15,
    OP_MODE_SENSE6 = 0x1a,
    OP_START_STOP_UNIT = 0x1b,
    OP_SEND_DIAGNOSTIC = 0x1d,
    OP_PREVENT_ALLOW = 0x1e,
    OP_READ_CAPACITY = 0x25,
    OP_READ10 = 0x28,
    OP_WRITE10 = 0x2a,
    OP_SEEK10 = 0x2b,
    OP_WRITE_VERIFY = 0x2e,
    OP_VERIFY = 0x2f,
    OP_SYNCHRONIZE_CACHE = 0x35,
    OP_READ_SUB_CHANNEL = 0x42,
    OP_READ_TOC = 0x43,
    OP_PLAY_AUDIO10 = 0x45,
    OP_PLAY_AUDIO_MSF = 0x47,
    OP_PLAY_TRACK_INDEX = 0x48,
    OP_PAUSE_RESUME = 0x4b,
    OP_MODE_SELECT10 = 0x55,
    OP_MODE_SENSE10 = 0x5a,
    OP_PLAY_AUDIO12 = 0xa5,
};

static constexpr uint32_t INQUIRY_BYTES = 36;
static constexpr uint32_t SENSE_BYTES = 18;
static constexpr uint32_t MODE_PAGE_BYTES = 24; // ページ 1 つの最大 (ページコードと長さの 2 バイトを含む)
// MODE SENSE の答えの最大: ヘッダ (10 バイトのコマンドで 8)、ブロックディスクリプタ (8)、ページ 3 つ
static constexpr uint32_t MODE_SENSE_MAX = 8 + 8 + 3 * MODE_PAGE_BYTES;

// INQUIRY の答え (36 バイト。Inside X68000 の図 26、SCSI-2 の表 45): 装置の種類 ($00 ダイレクトアクセス、$05 CD-ROM)、
// 取り外しできるか、準拠する規格、ベンダと製品の名前。論理ユニットがなければ (present = false)、種類は $7F
void inquiryData(uint8_t* buf, bool cd, bool present);

// 拡張センスデータ (18 バイト。Inside X68000 の図 35、SCSI-2 の表 65)。code が 0 なら $70 (今のエラー)
void senseData(uint8_t* buf, uint8_t code, uint8_t key, uint8_t asc, uint8_t ascq);

// MODE SENSE(6) / (10) の答えを buf (MODE_SENSE_MAX バイト) に作る (SCSI-2 の 8.2.10、8.2.11)。
// ヘッダ、ブロックディスクリプタ (DBD = 1 なら省く)、ページ (pages の count 個。どれも [0] がページコード、[1] が長さ)。
// PC = 1 (変えられるビット) は全部 0 (changeable = true のときは pages の値をそのまま返す。呼ぶ側が
// 変えられるビットの形にしておく)、PC = 2 (既定の値) は pages の値、PC = 3 (保存した値) はない。
// 転送するバイト数 (割り当て長で切った数) を len に入れて true。断るときは追加センスコードを asc に入れて false
struct BlockDescriptor {
    uint8_t density;
    uint32_t blocks;
    uint32_t blockSize;
};
bool modeSenseData(uint8_t* buf, const uint8_t* cdb, const uint8_t (*pages)[MODE_PAGE_BYTES], int count,
                   const BlockDescriptor& desc, bool writeProtected, uint32_t& len, uint8_t& asc,
                   bool changeable = false);

// ハードディスクのコマンドを 1 つ実行した結果。バスの側 (SPC か SASI) が、この結果どおりにフェーズを進める
struct DiskResult {
    enum Kind : uint8_t {
        GOOD,     // データなしで正常に終わる
        CHECK,    // CHECK CONDITION で終わり、key と asc をセンスデータに残す
        BUF_IN,   // buf の先頭 len バイトをデータインで渡す
        BUF_OUT,  // len バイトをデータアウトで受け取る (MODE SELECT のパラメータ。使わない)
        DISK_IN,  // イメージの offset から len バイトをデータインで渡す (READ)
        DISK_OUT, // イメージの offset から len バイトにデータアウトで受け取る (WRITE)
    };
    Kind kind = GOOD;
    uint8_t key = 0, asc = 0;
    uint32_t len = 0;
    uint64_t offset = 0;
};

// ハードディスク (ダイレクトアクセス装置) のコマンド。Inside X68000 の図 24 の、SCSI のドライバが求める
// コマンドと、X3.131-1986 / SCSI-2 のダイレクトアクセス装置のコマンドのうち、データを変えずに答えられるもの。
// REQUEST SENSE と INQUIRY と、論理ユニット番号は、呼ぶ側が先に扱う。buf は MODE_SENSE_MAX バイト以上
DiskResult diskCommand(const uint8_t* cdb, const HardDiskImage& img, uint8_t* buf);

} // namespace scsi
} // namespace x68k
