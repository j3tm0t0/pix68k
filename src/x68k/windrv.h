// WindrvXM 互換の口。X68000 の Human68k に組み込むデバイスドライバ WindrvXM.SYS (と XM6 の WINDRV.SYS) の要求を
// I/O ポートで受け、ホストのフォルダ (x68k/human_fs.h) を Human68k のドライブとして見せる。
//
// ポートは $E9F000 と $E9F001 (どちらも 1 バイト)。手順は WindrvXM.SYS のソース (WindrvXM.S、co 氏、CC0。
// https://github.com/yunkya2/windrvxm-boot に入っている) から読み取ったもの:
//   - 検出: ドライバが $E9F000 を読む。'Y' なら WindrvXM の手順、'W' なら WINDRV 互換の手順。ここは 'Y' を返す
//     (CTRL を押して起動すると、ドライバは互換の手順を使う)。口をつないでいなければバスエラー (ドライバは「デバイスなし」)
//   - 互換の手順: A5 = 要求ヘッダ、D0.B = コマンドで、$E9F000 にコマンドを書く。書き込みの中で要求を実行し、
//     D0.W にデバイスのエラー (ここはいつも 0) を返す (ドライバは D0 を要求ヘッダの +3 と +4 に写す)
//   - WindrvXM の手順: A5 = 要求ヘッダで $E9F001 に $00 を書く (Execute)。D0.L にハンドル (負なら、ドライバは書き直す)。
//     $E9F001 を読んで 0 でなくなるまで待ち (Status)、$FF を書く (Release)。ここは Execute の中で要求を終え、
//     D0 = 0 を返し、Status はいつも 1 を返す
// 要求ヘッダと引数の並びは Human68k のリモートデバイスのもの (windrv.cpp)。
// readOnly で作ると、書き込みの要求には、書き込みできない (HumanFs::ERR_WRITE_PROTECT) を返す。
//
// 状態はステートに入れない (要求はポートへの書き込みの中で終わる)。ステートを読んだら reset() を呼ぶ (Machine::state())。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない。
#pragma once

#include <stdint.h>

#include "x68k/human_fs.h"

namespace x68k {

class Machine;

class Windrv {
public:
    static constexpr uint32_t PORT = 0xe9f000;
    static constexpr uint8_t ID_WINDRVXM = 'Y'; // $E9F000 を読んだ値

    Windrv(Machine& machine, HostFs* fs, bool readOnly = false) : m_(machine), fs_(fs, readOnly) {}

    // port は 0 ($E9F000) か 1 ($E9F001)
    uint8_t read(int port) const { return port == 0 ? ID_WINDRVXM : 1; }
    void write(int port, uint8_t v);
    // 開いているファイルと FILES の続きを捨てる
    void reset() { fs_.reset(); }
    HumanFs& fs() { return fs_; }

private:
    void execute(uint32_t req);
    uint8_t rd8(uint32_t a);
    uint32_t rd32(uint32_t a);
    void wr8(uint32_t a, uint8_t v);
    void wr16(uint32_t a, uint16_t v);
    void wr32(uint32_t a, uint32_t v);
    void readNamests(uint32_t a, uint8_t* out);
    void writeFcb(uint32_t fcb, const HumanFs::OpenInfo& o);
    void writeFiles(uint32_t a, const HumanFs::FileInfo& f);

    Machine& m_;
    HumanFs fs_;
    uint8_t ns_[HumanFs::NAMESTS_SIZE] = {};
    uint8_t ns2_[HumanFs::NAMESTS_SIZE] = {}; // rename の新しい名前
    uint8_t buf_[4096]; // read と write で写すときの作業用
};

} // namespace x68k
