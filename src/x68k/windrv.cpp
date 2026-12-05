#include "x68k/windrv.h"

#include <string.h>

#include "x68k/machine.h"

namespace x68k {

namespace {

// 要求ヘッダ (Human68k のリモートデバイス)
constexpr uint32_t REQ_COMMAND = 0x02; // コマンド ($40-$58)
constexpr uint32_t REQ_ERR_LOW = 0x03, REQ_ERR_HIGH = 0x04; // デバイスのエラー
constexpr uint32_t REQ_ATTR = 0x0d;    // 属性、ユニット数 (init)、drvctrl の状態、seek の起点
constexpr uint32_t REQ_ADDR = 0x0e;    // namests、バッファなどのアドレス
constexpr uint32_t REQ_STATUS = 0x12;  // 引数 (FILBUF のアドレス、長さ、オフセット) と戻り値
constexpr uint32_t REQ_FCB = 0x16;     // FCB のアドレス

// FILBUF (FILES のバッファ)
constexpr uint32_t FILES_ATTR = 21, FILES_TIME = 22, FILES_DATE = 24, FILES_SIZE = 26, FILES_NAME = 30;
// FCB
constexpr uint32_t FCB_POS = 6, FCB_MODE = 14, FCB_ATTR = 47, FCB_TIME = 58, FCB_DATE = 60, FCB_SIZE = 64;

constexpr int REG_D0 = 0, REG_A5 = 13;

} // namespace

uint8_t Windrv::rd8(uint32_t a) {
    uint8_t v = 0;
    m_.guestRead8(a, v);
    return v;
}

uint32_t Windrv::rd32(uint32_t a) {
    return (uint32_t)rd8(a) << 24 | (uint32_t)rd8(a + 1) << 16 | (uint32_t)rd8(a + 2) << 8 | rd8(a + 3);
}

void Windrv::wr8(uint32_t a, uint8_t v) { m_.guestWrite8(a, v); }

void Windrv::wr16(uint32_t a, uint16_t v) {
    wr8(a, (uint8_t)(v >> 8));
    wr8(a + 1, (uint8_t)v);
}

void Windrv::wr32(uint32_t a, uint32_t v) {
    wr16(a, (uint16_t)(v >> 16));
    wr16(a + 2, (uint16_t)v);
}

void Windrv::readNamests(uint32_t a, uint8_t* out) {
    for (int i = 0; i < HumanFs::NAMESTS_SIZE; i++) out[i] = rd8(a + (uint32_t)i);
}

void Windrv::writeFcb(uint32_t fcb, const HumanFs::OpenInfo& o) {
    wr32(fcb + FCB_POS, 0);
    wr8(fcb + FCB_ATTR, o.attr);
    wr16(fcb + FCB_TIME, o.time);
    wr16(fcb + FCB_DATE, o.date);
    wr32(fcb + FCB_SIZE, o.size);
}

void Windrv::writeFiles(uint32_t a, const HumanFs::FileInfo& f) {
    wr8(a + FILES_ATTR, f.attr);
    wr16(a + FILES_TIME, f.time);
    wr16(a + FILES_DATE, f.date);
    wr32(a + FILES_SIZE, f.size);
    for (int i = 0; i < HumanFs::NAME_SIZE; i++) wr8(a + FILES_NAME + (uint32_t)i, (uint8_t)f.name[i]);
}

void Windrv::write(int port, uint8_t v) {
    if (port == 0) { // WINDRV 互換の手順: 実行し、D0.W にデバイスのエラー (なし) を返す
        execute(m_.cpuReg(REG_A5));
        m_.setCpuReg(REG_D0, m_.cpuReg(REG_D0) & 0xffff0000u);
    } else if (v == 0x00) { // WindrvXM の手順の Execute: 実行し、D0.L にハンドルを返す
        execute(m_.cpuReg(REG_A5));
        m_.setCpuReg(REG_D0, 0);
    }
    // $FF (Release) とほかの値は何もしない
}

void Windrv::execute(uint32_t req) {
    const uint8_t cmd = (uint8_t)((rd8(req + REQ_COMMAND) & 0x1f) | 0x40);
    const uint8_t attr = rd8(req + REQ_ATTR);
    const uint32_t addr = rd32(req + REQ_ADDR);
    const uint32_t arg = rd32(req + REQ_STATUS);
    const uint32_t fcb = rd32(req + REQ_FCB);
    int32_t r = 0;
    switch (cmd) {
    case 0x40: // init: ユニット数
        fs_.reset();
        wr8(req + REQ_ATTR, 1);
        break;
    case 0x41: // chdir
        readNamests(addr, ns_);
        r = fs_.checkDir(ns_);
        break;
    case 0x42: // mkdir
        readNamests(addr, ns_);
        r = fs_.makeDir(ns_);
        break;
    case 0x43: // rmdir
        readNamests(addr, ns_);
        r = fs_.removeDir(ns_);
        break;
    case 0x44: // rename (addr = 前の名前、arg = 新しい名前の namests のアドレス)
        readNamests(addr, ns_);
        readNamests(arg, ns2_);
        r = fs_.rename(ns_, ns2_);
        break;
    case 0x45: // delete
        readNamests(addr, ns_);
        r = fs_.remove(ns_);
        break;
    case 0x46: // chmod (属性 $FF で読む)
        readNamests(addr, ns_);
        r = attr == 0xff ? fs_.getAttribute(ns_) : fs_.setAttribute(ns_, attr);
        break;
    case 0x47: { // files (arg = FILBUF)
        readNamests(addr, ns_);
        HumanFs::FileInfo f;
        r = fs_.files(arg, attr, ns_, f);
        if (r == 0) writeFiles(arg, f);
        break;
    }
    case 0x48: { // nfiles (arg = FILBUF)
        HumanFs::FileInfo f;
        r = fs_.nfiles(arg, f);
        if (r == 0) writeFiles(arg, f);
        break;
    }
    case 0x49: { // create (attr = 属性、arg = 0 でなければ、あるファイルを空にする)
        readNamests(addr, ns_);
        HumanFs::OpenInfo o;
        r = fs_.create(fcb, ns_, attr, arg != 0, o);
        if (r == 0) writeFcb(fcb, o);
        break;
    }
    case 0x4a: { // open
        readNamests(addr, ns_);
        HumanFs::OpenInfo o;
        r = fs_.open(fcb, ns_, rd8(fcb + FCB_MODE), o);
        if (r == 0) writeFcb(fcb, o);
        break;
    }
    case 0x4b: // close
        r = fs_.close(fcb);
        break;
    case 0x4c: { // read (arg = 長さ、addr = バッファ)。読んだバイト数を返し、FCB の位置を進める
        uint32_t pos = rd32(fcb + FCB_POS), done = 0;
        while (done < arg) {
            const uint32_t want = arg - done < sizeof buf_ ? arg - done : (uint32_t)sizeof buf_;
            const int32_t n = fs_.read(fcb, pos, buf_, want);
            if (n < 0) {
                r = n;
                break;
            }
            for (int32_t i = 0; i < n; i++) wr8(addr + done + (uint32_t)i, buf_[i]);
            done += (uint32_t)n;
            pos += (uint32_t)n;
            if ((uint32_t)n < want) break;
        }
        if (r == 0) {
            r = (int32_t)done;
            wr32(fcb + FCB_POS, pos);
        }
        break;
    }
    case 0x4d: { // write (arg = 長さ、addr = データ)。書いたバイト数を返し、FCB の位置と長さを進める。長さ 0 は切り詰め
        uint32_t pos = rd32(fcb + FCB_POS), done = 0;
        if (arg == 0) {
            r = fs_.write(fcb, pos, buf_, 0);
        } else {
            while (done < arg) {
                const uint32_t want = arg - done < sizeof buf_ ? arg - done : (uint32_t)sizeof buf_;
                for (uint32_t i = 0; i < want; i++) buf_[i] = rd8(addr + done + i);
                const int32_t n = fs_.write(fcb, pos, buf_, want);
                if (n < 0) {
                    if (done == 0) r = n; // 書けた分があれば、その長さを返す
                    break;
                }
                done += (uint32_t)n;
                pos += (uint32_t)n;
                if ((uint32_t)n < want) break;
            }
            if (r == 0) r = (int32_t)done;
        }
        if (r >= 0) {
            wr32(fcb + FCB_POS, pos);
            wr32(fcb + FCB_SIZE, fs_.fileSize(fcb));
        }
        break;
    }
    case 0x4e: // seek (attr = 起点、arg = オフセット)
        r = fs_.seek(fcb, rd32(fcb + FCB_POS), attr, (int32_t)arg);
        if (r >= 0) wr32(fcb + FCB_POS, (uint32_t)r);
        break;
    case 0x4f: // filedate (arg = 0 なら読む。でなければ date << 16 | time に決める)
        r = arg == 0 ? fs_.fileDate(fcb) : fs_.setFileDate(fcb, (uint16_t)(arg >> 16), (uint16_t)arg);
        break;
    case 0x50: { // dskfre: 空きクラスタ、全クラスタ、クラスタのセクタ数、セクタのバイト数。空きのバイト数を返す
        const HumanFs::DiskFree d = fs_.diskFree();
        wr16(addr, d.freeClusters);
        wr16(addr + 2, d.clusters);
        wr16(addr + 4, d.sectors);
        wr16(addr + 6, d.bytes);
        r = (int32_t)((uint32_t)d.freeClusters * d.sectors * d.bytes);
        break;
    }
    case 0x51: // drvctrl: 状態
        wr8(req + REQ_ATTR, fs_.driveStatus());
        break;
    case 0x52: { // getdpb: DPB の +2 から 16 バイト (セクタのバイト数、クラスタのセクタ数 - 1、シフト、...)
        const HumanFs::DiskFree d = fs_.diskFree();
        for (uint32_t i = 0; i < 16; i++) wr8(addr + i, 0);
        wr16(addr, d.bytes);
        wr8(addr + 2, (uint8_t)(d.sectors - 1));
        wr8(addr + 3, 6); // 64 セクタ = 1 << 6
        wr16(addr + 12, d.clusters);
        break;
    }
    case 0x53: // diskred (セクタの読み書きはない)
    case 0x54: // diskwrt
        r = HumanFs::ERR_INVALID_FUNC;
        break;
    case 0x55: // ioctl
    case 0x56: // abort
    case 0x57: // mediacheck
    case 0x58: // lock
        break;
    default:
        r = HumanFs::ERR_INVALID_FUNC;
        break;
    }
    wr32(req + REQ_STATUS, (uint32_t)r);
    // デバイスのエラー (なし)。WindrvXM の手順のドライバは、ここを書かずに戻る (Human68k は 0 でなければエラーの
    // 窓を出す)。互換の手順では、ドライバが D0.W (0) を同じ所に写す
    wr8(req + REQ_ERR_LOW, 0);
    wr8(req + REQ_ERR_HIGH, 0);
}

} // namespace x68k
