// 起動にかかわる書き換えの警告 (boot_warn=。#371)。知らせるだけで、X68000 の動作も書き込みも変えない。
//
// 1. 起動のとき、ファイルから読んだ SRAM の起動装置 ($ED0018 のワード) が SRAM ($B000) なら知らせる。初期化されていない
//    SRAM (先頭の識別子がない) では出さない。ステートから読んだ SRAM は見ない
// 2. フロッピーディスクのイメージのブートセクタ (先頭のトラックの R = 1。1024 バイトまで) の中身が X68000 の書き込みで変わったら知らせる
//    (x68k::FloppyImage::takeBootChanged())。同じイメージのファイルについては 1 回の起動で 1 回だけ (BootWarnSeen)
//
// 3. 起動のとき、SCSI の ID 0 に装置があるのに、SRAM の起動装置が STD ($0xxx) か ROM ($Axxx) で、ROM 起動の番地 ($ED000C) が
//    SCSI の ROM の ID 1〜7 のアドレス (内蔵 SCSI は $FC0000 + ID x 4、外付け SCSI ボードは $EA0020 + ID x 4) を指していれば知らせる。
//    IPL ROM は STD 起動でも、SCSI からはこの番地の ID から起動する (#560。X68030 の IPL ROM と、68000 + 外付け SCSI ボードで
//    動かして確かめた)。ch30_omake.sys の ID の選択画面で ID 1 を選ぶと、$ED000C が ID 1 のアドレスになる (確かめた)。
//    この番地が残っていると、起動装置を STD にしても ID 0 からは起動しない
// 4. 起動のとき、68000 の機種 (内蔵 SCSI の ROM がない) の外付け SCSI ボードの ID 0 に装置があり、フロッピーディスクと SASI の
//    ID 0 に何もないのに、SRAM が SCSI から起動しない設定なら知らせる。SRAM が初期化されていない (IPL ROM が初期値を書く) か、
//    起動装置が STD で $ED000C が外付け SCSI ボードの ROM ($EA0020 + ID x 4) を指していないとき。IPL ROM 1.0 の STD の起動は
//    FD、SASI の順に見てから $ED000C の番地の ROM から起動する。$ED000C の初期値は IPL ROM 1.0 が $BFFFFC、XVI 以降が $FC0000 で、
//    どちらも外付け SCSI ボードを指さない (#560)。
//    順番は、$ED000C を $EA0020 (試験用の ROM) に向けて IPL ROM 1.0 で確かめた: FD と SASI の両方に起動できる Human68k が
//    あれば FD から、片方だけならそのディスクから、どちらもなければ試験用の ROM から起動した。
//    初期値は、空の SRAM で IPL ROM 1.0、XVI、Compact、X68030 を起動して読んだ
//
// どれも正規の使い方でも起きる (SRAM に置いたプログラムからの起動、FORMAT、SYS、ID 0 以外からの起動など)。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

// 画面の左上に出す文 (1 行 5 字、4 行まで。platform/osd_message.h) と、出しておく秒数
static const char kBootWarnSram[] = "起動装置がSRAMになっています";
static const char kBootWarnFd[2][64] = {"FD0のブートセクタが書き換えられました", "FD1のブートセクタが書き換えられました"};
static const char kBootWarnScsiEx[] = "SRAMの設定では外付けSCSIから起動しません";
static constexpr unsigned BOOT_WARN_SEC = 15;
// scsiBootWarn() が返す値のうち、上の 4 (kBootWarnScsiEx) を表すもの。0〜7 は上の 3 の ID
static constexpr int SCSI_BOOT_WARN_EX = 8;

// SRAM (16KB) の起動装置が SRAM か。address には SRAM の起動の番地 ($ED0010 の 4 バイト) を入れる
inline bool sramBootsFromSram(const uint8_t* sram, uint32_t& address) {
    static const uint8_t kMagic[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
    if (memcmp(sram, kMagic, sizeof kMagic) != 0) return false;
    address = (uint32_t)sram[0x10] << 24 | (uint32_t)sram[0x11] << 16 | (uint32_t)sram[0x12] << 8 | sram[0x13];
    return sram[0x18] == 0xb0 && sram[0x19] == 0x00;
}

// SRAM の ROM 起動の番地 ($ED000C) の 4 バイト
inline uint32_t sramBootRomRaw(const uint8_t* sram) {
    return (uint32_t)sram[0x0c] << 24 | (uint32_t)sram[0x0d] << 16 | (uint32_t)sram[0x0e] << 8 | sram[0x0f];
}

// SRAM の ROM 起動の番地を、本体のバスの番地にする。bus24 なら上の 8 ビットを無視する: 呼ぶ側が、CPU がこの番地を
// 本体の 24 ビットのバスに出すか (x68k::Machine::reachesBus24()) を渡す。68000 はいつも。68030 と 68060 も、ハイメモリと
// 060turbo のローカルメモリの範囲でなければ ($FFEA0024 は $EA0024 と同じ)。bus24 でなければ、そのまま返す
// (24 ビットの範囲の外なので、SCSI の ROM の番地にはならない)
inline uint32_t sramBootRomAddress(const uint8_t* sram, bool bus24) {
    const uint32_t a = sramBootRomRaw(sram);
    return bus24 ? a & 0xffffff : a;
}

// SRAM の ROM 起動の番地が、SCSI の ID 1〜7 のアドレスを指しているか (上の 3)。指していれば、外付け SCSI ボードの ROM か
// (external) と ID を返す。初期化されていない SRAM と、起動装置が STD でも ROM でもないときは false。
// 起動装置は IPL ROM と同じく上の 4 ビットで見る ($0xxx が STD、$Axxx が ROM)。bus24 は sramBootRomAddress() を参照
inline bool sramScsiBootId(const uint8_t* sram, bool bus24, bool& external, int& id) {
    static const uint8_t kMagic[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
    if (memcmp(sram, kMagic, sizeof kMagic) != 0) return false;
    if ((sram[0x18] & 0xf0) != 0x00 && (sram[0x18] & 0xf0) != 0xa0) return false;
    const uint32_t a = sramBootRomAddress(sram, bus24);
    static const uint32_t kBase[2] = {0xfc0000, 0xea0020}; // 内蔵 SCSI、外付け SCSI ボード
    for (int e = 0; e < 2; e++) {
        if (a < kBase[e] + 4 || a > kBase[e] + 7 * 4 || (a - kBase[e]) % 4 != 0) continue;
        external = e == 1;
        id = (int)((a - kBase[e]) / 4);
        return true;
    }
    return false;
}

// SRAM が外付け SCSI ボードから起動しない設定か (上の 4)。初期化されていない SRAM なら true。起動装置が STD で、$ED000C が
// 外付け SCSI ボードの ROM の ID 0〜7 のアドレスでなければ true。起動装置が STD でなければ false (SRAM、ROM、FD などは
// 利用者が選んだもの)
inline bool sramSkipsScsiEx(const uint8_t* sram, bool bus24) {
    static const uint8_t kMagic[8] = {0x82, 0x77, '6', '8', '0', '0', '0', 'W'};
    if (memcmp(sram, kMagic, sizeof kMagic) != 0) return true;
    if ((sram[0x18] & 0xf0) != 0x00) return false;
    const uint32_t a = sramBootRomAddress(sram, bus24);
    return !(a >= 0xea0020 && a <= 0xea0020 + 7 * 4 && (a - 0xea0020) % 4 == 0);
}

// 上の 3 と 4 を決める。知らせるなら scsiBootWarnText() に渡す値 (3 は ID、4 は SCSI_BOOT_WARN_EX)、知らせないなら -1。
// bus24: sramBootRomAddress() を参照。scsiRom / scsiEx: 内蔵 SCSI の ROM / 外付け SCSI ボードがある。intId0 / exId0:
// 内蔵 SCSI / 外付け SCSI ボードの ID 0 に装置がある。otherBootDisk: フロッピーディスクか SASI の ID 0 に装置がある
// (STD の起動で SCSI より先に見る。FUK のように、ディスクが入っているか分からないときも true にする)。
// $ED000C が SCSI の ID 1〜7 の番地でも、その SCSI がなければ (68000 で内蔵 SCSI の ID 1 の番地 $FC0004 など) 4 を見る
inline int scsiBootWarn(const uint8_t* sram, bool bus24, bool scsiRom, bool scsiEx, bool intId0, bool exId0, bool otherBootDisk) {
    bool external = false;
    int id = 0;
    if (sramScsiBootId(sram, bus24, external, id) && (external ? scsiEx && exId0 : scsiRom && intId0)) return id;
    if (!scsiRom && scsiEx && exId0 && !otherBootDisk && sramSkipsScsiEx(sram, bus24)) return SCSI_BOOT_WARN_EX;
    return -1;
}

// 上の 3 の文 (「SCSIの起動IDが1になっています」) と 4 の文 (id が SCSI_BOOT_WARN_EX)。out は 64 バイトあれば足りる
inline void scsiBootWarnText(int id, char* out, size_t size) {
    if (id == SCSI_BOOT_WARN_EX) {
        if (size < sizeof kBootWarnScsiEx) {
            if (size) out[0] = 0;
            return;
        }
        memcpy(out, kBootWarnScsiEx, sizeof kBootWarnScsiEx);
        return;
    }
    static const char kHead[] = "SCSIの起動IDが";
    static const char kTail[] = "になっています";
    if (size < sizeof kHead + sizeof kTail) {
        if (size) out[0] = 0;
        return;
    }
    memcpy(out, kHead, sizeof kHead - 1);
    size_t n = sizeof kHead - 1;
    out[n++] = (char)('0' + (id & 7));
    memcpy(out + n, kTail, sizeof kTail);
}

// 知らせたイメージ。パスの文字列のハッシュで覚える。MAX 個を超えたら古いものから忘れる (忘れたものは、また知らせる)
class BootWarnSeen {
public:
    static constexpr int MAX = 32;
    // path を初めて見たなら覚えて true。foldCase なら ASCII の大文字と小文字を区別しない (FAT のパス)
    bool first(const char* path, bool foldCase) {
        uint64_t h = 14695981039346656037ull;
        for (; *path; path++) {
            uint8_t c = (uint8_t)*path;
            if (foldCase && c >= 'A' && c <= 'Z') c = (uint8_t)(c + 0x20);
            h = (h ^ c) * 1099511628211ull;
        }
        for (int i = 0; i < n_; i++)
            if (seen_[i] == h) return false;
        seen_[next_] = h;
        next_ = (next_ + 1) % MAX;
        if (n_ < MAX) n_++;
        return true;
    }

private:
    uint64_t seen_[MAX] = {};
    int n_ = 0, next_ = 0;
};

} // namespace platform
