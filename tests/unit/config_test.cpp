// src/platform/config_text.h と settings.h のテスト: pix68k.cfg の読み方、書き換えたときに注釈・知らない行・
// 改行の形が残ること、項目の表 (範囲、選択肢)
#include "platform/config_text.h"
#include "platform/settings.h"
#include "platform/settings_file.h"
#include "platform/setting_warning.h"
#include "test_check.h"

#include <initializer_list>
#include <string.h>

namespace {

using platform::ConfigText;
using platform::Settings;
using platform::SettingResult;

bool same(const ConfigText& c, const char* want) {
    bool ok = c.size() == strlen(want) && memcmp(c.data(), want, c.size()) == 0;
    if (!ok) printf("  got:\n%.*s\n  want:\n%s\n", (int)c.size(), c.data(), want);
    return ok;
}

void testRead() {
    printf("read\n");
    const char* text = "# pix68k の設定\n"
                       "fd0 = HUMAN302.XDF   # 起動ディスク\n"
                       "  clock=10\n"
                       "garbage line\n"
                       "\n"
                       "clock = 16\r\n"
                       "sc0=HUMAN.HDS\n"
                       "cpu=68030";
    ConfigText c;
    CHECK_EQ(c.load(text, strlen(text)), 1);
    int entries = 0, bad = 0;
    char last[64] = {};
    c.forEach(
        [&](const ConfigText::Entry& e) {
            entries++;
            platform::copyString(last, sizeof last, e.key);
        },
        [&](const char* line) {
            bad++;
            CHECK_EQ(strcmp(line, "garbage line"), 0);
        });
    CHECK_EQ(entries, 5);
    CHECK_EQ(bad, 1);
    CHECK_EQ(strcmp(last, "cpu"), 0);
    char v[64];
    CHECK_EQ(c.get("fd0", v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "HUMAN302.XDF"), 0);
    CHECK_EQ(c.get("clock", v, sizeof v), 1); // 後の行が勝つ
    CHECK_EQ(strcmp(v, "16"), 0);
    CHECK_EQ(c.get("cpu", v, sizeof v), 1); // 最後の行に改行がなくても読む
    CHECK_EQ(strcmp(v, "68030"), 0);
    CHECK_EQ(c.get("hd0", v, sizeof v), 0);
}

void testWrite() {
    printf("write\n");
    // 注釈、知らない行 (PR #38 のキーなど)、空行、値の後ろの注釈が残る。最後の行の値だけが変わる
    const char* text = "# pix68k の設定\n"
                       "fd0 = HUMAN302.XDF   # 起動ディスク\n"
                       "clock=10\n"
                       "ram=4\n"
                       "scsi_ex=on\n"
                       "sc0=HUMAN.HDS\n"
                       "cd=GAME.ISO\n"
                       "cd_id=6\n"
                       "\n"
                       "clock = 16 # 後の行\n"
                       "mystery=1\n";
    ConfigText c;
    c.load(text, strlen(text));
    CHECK_EQ(c.set("clock", "10"), 1);
    CHECK_EQ(c.set("fd0", "GAME.XDF"), 1);
    CHECK_EQ(c.set("cpu", "68030"), 1); // ない行は最後に足す
    CHECK_EQ(c.set("fd1", ""), 1);
    CHECK_EQ(same(c, "# pix68k の設定\n"
                     "fd0 = GAME.XDF   # 起動ディスク\n"
                     "clock=10\n"
                     "ram=4\n"
                     "scsi_ex=on\n"
                     "sc0=HUMAN.HDS\n"
                     "cd=GAME.ISO\n"
                     "cd_id=6\n"
                     "\n"
                     "clock = 10 # 後の行\n"
                     "mystery=1\n"
                     "cpu=68030\n"
                     "fd1=\n"),
             1);
    // 値に # や改行は書けない
    CHECK_EQ(c.set("fd0", "A#B"), 0);
    CHECK_EQ(c.set("fd0", "A\nB"), 0);
    // 空の値の行も書き換えられる
    CHECK_EQ(c.set("fd1", "X.XDF"), 1);
    char v[64];
    CHECK_EQ(c.get("fd1", v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "X.XDF"), 0);
}

void testCrlf() {
    printf("crlf\n");
    // CRLF のファイルには CRLF で足す。最後の行に改行がなければ先に足す
    const char* text = "fd0=A.XDF\r\nclock=16";
    ConfigText c;
    c.load(text, strlen(text));
    CHECK_EQ(c.set("clock", "10"), 1);
    CHECK_EQ(c.set("cpu", "68000"), 1);
    CHECK_EQ(same(c, "fd0=A.XDF\r\nclock=10\r\ncpu=68000\r\n"), 1);
    // 空のファイル
    ConfigText e;
    e.load("", 0);
    CHECK_EQ(e.set("fd0", "B.XDF"), 1);
    CHECK_EQ(same(e, "fd0=B.XDF\n"), 1);
    // 注釈の中の = や、注釈にしたキーは行とみなさない
    const char* t2 = "#fd0=OLD.XDF\nfd1=C.XDF # a=b\n";
    ConfigText d;
    d.load(t2, strlen(t2));
    CHECK_EQ(d.set("fd0", "NEW.XDF"), 1);
    CHECK_EQ(same(d, "#fd0=OLD.XDF\nfd1=C.XDF # a=b\nfd0=NEW.XDF\n"), 1);
}

void testBom() {
    printf("bom\n");
    // 先頭の UTF-8 の BOM は読み飛ばす。書き換えても BOM は残る
    const char* text = "\xef\xbb\xbf" "fd0 = 表ディスク.XDF\r\nclock=16\r\n";
    ConfigText c;
    c.load(text, strlen(text));
    int entries = 0, bad = 0;
    c.forEach([&](const ConfigText::Entry&) { entries++; }, [&](const char*) { bad++; });
    CHECK_EQ(entries, 2);
    CHECK_EQ(bad, 0);
    char v[64];
    CHECK_EQ(c.get("fd0", v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "表ディスク.XDF"), 0);
    CHECK_EQ(c.set("fd0", "B.XDF"), 1);
    CHECK_EQ(same(c, "\xef\xbb\xbf" "fd0 = B.XDF\r\nclock=16\r\n"), 1);
    // BOM のあとがすぐ注釈、BOM だけ、BOM のあとに空白
    const char* t2 = "\xef\xbb\xbf# 注釈\ncpu=68030\n";
    ConfigText d;
    d.load(t2, strlen(t2));
    entries = bad = 0;
    d.forEach([&](const ConfigText::Entry&) { entries++; }, [&](const char*) { bad++; });
    CHECK_EQ(entries, 1);
    CHECK_EQ(bad, 0);
    ConfigText e;
    e.load("\xef\xbb\xbf", 3);
    bad = 0;
    e.forEach([&](const ConfigText::Entry&) {}, [&](const char*) { bad++; });
    CHECK_EQ(bad, 0);
    ConfigText f;
    f.load("\xef\xbb\xbf  clock = 10\n", 16);
    CHECK_EQ(f.get("clock", v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "10"), 0);
    // BOM だけのファイルに足すときは、BOM の直後に続ける (改行を挟まない)
    CHECK_EQ(e.set("fd0", "A.XDF"), 1);
    CHECK_EQ(same(e, "\xef\xbb\xbf" "fd0=A.XDF\n"), 1);
    // 1 行目を消しても BOM は残る (2 行目以降の同じキーも消す)
    const char* t3 = "\xef\xbb\xbf" "crt=full\ncpu=68030\ncrt=off\n";
    ConfigText h;
    h.load(t3, strlen(t3));
    CHECK_EQ(h.removeLines("crt"), 2);
    CHECK_EQ(same(h, "\xef\xbb\xbf" "cpu=68030\n"), 1);
    // 続く 1 行目も同じキーなら、それも消す
    const char* t4 = "\xef\xbb\xbf" "crt=full\r\ncrt=off\r\n";
    ConfigText k;
    k.load(t4, strlen(t4));
    CHECK_EQ(k.removeLines("crt"), 2);
    CHECK_EQ(same(k, "\xef\xbb\xbf"), 1);
    // 注釈の行を先頭に足す: BOM の直後。改行の形はほかの行に合わせ、制御文字は空白にする
    ConfigText top;
    top.load(t4, strlen(t4));
    CHECK_EQ(top.prependComment("題\n x"), 1);
    CHECK_EQ(same(top, "\xef\xbb\xbf" "# 題  x\r\ncrt=full\r\ncrt=off\r\n"), 1);
    ConfigText empty;
    CHECK_EQ(empty.prependComment("a"), 1);
    CHECK_EQ(same(empty, "# a\n"), 1);
    ConfigText lf;
    lf.load("\ncpu=68030", 10);
    CHECK_EQ(lf.prependComment("a"), 1);
    CHECK_EQ(same(lf, "# a\n\ncpu=68030"), 1);
    // BOM でない 3 バイト (「表」の UTF-8 は E8 A1 A8) は読み飛ばさない
    ConfigText g;
    g.load("\xe8\xa1\xa8=1\n", 6);
    CHECK_EQ(g.get("\xe8\xa1\xa8", v, sizeof v), 1);
}

void testSettings() {
    printf("settings\n");
    Settings s;
    CHECK_EQ(s.fpu030, 1);
    CHECK_EQ((int)applySetting(s, "fpu030", "off"), (int)SettingResult::OK);
    x68k::Config noFpuConfig; s.toConfig(noFpuConfig);
    CHECK_EQ(noFpuConfig.fpu030, false);
    CHECK_EQ((int)applySetting(s, "fpu030", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.cpu32Core, 0);
    CHECK_EQ((int)applySetting(s, "cpu32_core", "yac68k"), (int)SettingResult::OK);
    x68k::Config yacConfig; s.toConfig(yacConfig);
    CHECK_EQ(yacConfig.cpu32Core == x68k::Config::Cpu32Core::YAC, true);
    CHECK_EQ(x68k::Config::yacBlockKBFor(16384, 700ull << 20), 16384u);
    CHECK_EQ(x68k::Config::yacBlockKBFor(16384, 5u << 20), 4096u);
    CHECK_EQ(x68k::Config::yacBlockKBFor(4096, 256u << 10), 256u);
    CHECK_EQ(x68k::Config::yacBlockKBFor(4096, 255u << 10), 0u);
    // MFP の待ちは、cpu32_core= のあとに読む設定 (bus_sync_sprite= など) がバスの表を作り直しても残る
    // (68060 では、cpu060_wait= の VRAM の時間)
    CHECK_EQ((int)applySetting(s, "cpu", "68030"), (int)SettingResult::OK);
    const int mfp = x68k::Config::BUS_AREA_MFP;
    for (int turn060 = 0; turn060 < 4; turn060++) {
        const bool is060 = turn060 >= 2;
        const char* const sprite = turn060 & 1 ? "on" : "off";
        CHECK_EQ((int)applySetting(s, "cpu", is060 ? "68060" : "68030"), (int)SettingResult::OK);
        CHECK_EQ((int)applySetting(s, "bus_sync_sprite", sprite), (int)SettingResult::OK);
        x68k::Config yac030;
        s.toConfig(yac030);
        if (yac030.has020() && !is060) CHECK_EQ(yac030.busArea[mfp].read.pre, x68k::Config::MFP_WAIT030_NS);
        if (yac030.has020() && !is060) CHECK_EQ(yac030.busArea[mfp].write.period, 0);
        if (yac030.has020() && is060) {
            for (int area : {(int)x68k::Config::BUS_AREA_GVRAM, (int)x68k::Config::BUS_AREA_TVRAM}) {
                CHECK_EQ(yac030.busArea[area].read.pre, x68k::Config::WAIT060_ESTIMATE.vram - 120);
                CHECK_EQ(yac030.busArea[area].write.pre, x68k::Config::WAIT060_ESTIMATE.vram - 120);
            }
        }
        // 前のコアに戻すと、初めから前のコアだったときと同じ表になる。もう一度 yac68k にすれば、MFP の待ちも戻る
        CHECK_EQ((int)applySetting(s, "cpu32_core", "prev"), (int)SettingResult::OK);
        x68k::Config prev030;
        s.toConfig(prev030);
        CHECK_EQ((int)applySetting(s, "cpu32_core", "yac68k"), (int)SettingResult::OK);
        x68k::Config back = yac030;
        auto sameWait = [](const x68k::Config::BusTiming& a, const x68k::Config::BusTiming& b) { return a.pre == b.pre && a.period == b.period; };
        for (int turn = 0; turn < 2; turn++) {
            back.setCpu32Core(x68k::Config::Cpu32Core::PREV);
            for (int i = 0; i < x68k::Config::BUS_AREAS; i++)
                CHECK_EQ(sameWait(back.busArea[i].read, prev030.busArea[i].read) && sameWait(back.busArea[i].write, prev030.busArea[i].write), true);
            back.setCpu32Core(x68k::Config::Cpu32Core::YAC);
            for (int i = 0; i < x68k::Config::BUS_AREAS; i++)
                CHECK_EQ(sameWait(back.busArea[i].read, yac030.busArea[i].read) && sameWait(back.busArea[i].write, yac030.busArea[i].write), true);
        }
    }
    CHECK_EQ((int)applySetting(s, "bus_sync_sprite", "off"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "cpu", "68000"), (int)SettingResult::OK);
    // cpu060_wait=
    {
        auto is = [](const x68k::Config::Wait060& a, const x68k::Config::Wait060& b) {
            return a.mainRead == b.mainRead && a.mainWrite == b.mainWrite && a.mainBurst == b.mainBurst && a.localRead == b.localRead &&
                   a.localWrite == b.localWrite && a.localBurst == b.localBurst && a.vram == b.vram;
        };
        x68k::Config c;
        s.toConfig(c);
        CHECK_EQ(is(c.wait060, x68k::Config::WAIT060_ESTIMATE), true);
        CHECK_EQ((int)applySetting(s, "cpu060_wait", "none"), (int)SettingResult::OK);
        s.toConfig(c);
        CHECK_EQ(is(c.wait060, x68k::Config::WAIT060_NONE), true);
        CHECK_EQ((int)applySetting(s, "cpu060_wait", "1,2,3,40,500,2000,0"), (int)SettingResult::OK);
        for (const char* bad : {"1,2,3,4,5,6", "1,2,3,4,5,6,7,8", "1,2,3,4,5,6,", "1,2,3,4,5,6,2001", "-1,2,3,4,5,6,7", "1 ,2,3,4,5,6,7", "fast"})
            CHECK_EQ((int)applySetting(s, "cpu060_wait", bad), (int)SettingResult::BAD_VALUE);
        s.toConfig(c);
        CHECK_EQ(is(c.wait060, x68k::Config::Wait060{1, 2, 3, 40, 500, 2000, 0}), true);
        CHECK_EQ((int)applySetting(s, "cpu060_wait", "estimate"), (int)SettingResult::OK);
        s.toConfig(c);
        CHECK_EQ(is(c.wait060, x68k::Config::WAIT060_ESTIMATE), true);
    }
    CHECK_EQ((int)applySetting(s, "cpu32_core", "68030"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "cpu32_core", "prev"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "clock", "10"), (int)SettingResult::OK);
    CHECK_EQ(s.clockMHz, 10);
    CHECK_EQ((int)applySetting(s, "clock", "12"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.clockMHz, 10);
    CHECK_EQ((int)applySetting(s, "clock", "24"), (int)SettingResult::OK);
    CHECK_EQ(s.clockMHz, 24);
    CHECK_EQ(s.effectiveClockMHz(), 24);
    { x68k::Config c24; s.toConfig(c24); CHECK_EQ(c24.cpuHz, 24000000); }
    CHECK_EQ(Settings::clockFor(68060, 24), 50); // 24 は 68000 だけ
    CHECK_EQ(Settings::clockFor(68030, 24), 25);
    CHECK_EQ(Settings::clockFor(68000, 50), 16); // 68060 のクロックは 68000 では既定の 16
    CHECK_EQ((int)applySetting(s, "clock", "10"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "cpu", "68020"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "cpu", "68060"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "ram", "13"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "ram", "12"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "local_mem", "x"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "max_speed", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.maxSpeed, 1);
    CHECK_EQ((int)applySetting(s, "max_speed", "yes"), (int)SettingResult::BAD_VALUE);
    // 060turbo の命令の速さと、最高速モードの上限 (実機の 68060 を 100 とした %)
    CHECK_EQ(s.speed060, 100);
    CHECK_EQ(s.maxSpeedLimit, 0);
    CHECK_EQ((int)applySetting(s, "speed060", "30"), (int)SettingResult::OK);
    CHECK_EQ(s.speed060, 30);
    CHECK_EQ((int)applySetting(s, "speed060", "4"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "speed060", "6401"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.speed060, 30);
    CHECK_EQ((int)applySetting(s, "speed060", "6400"), (int)SettingResult::OK); // 上限 (Machine::SPEED_MAX)
    CHECK_EQ(s.speed060, x68k::Machine::SPEED_MAX);
    CHECK_EQ((int)applySetting(s, "speed060", "30"), (int)SettingResult::OK);
    CHECK_EQ(s.busSyncSprite, 0); // 既定はそろえない (#218)
    CHECK_EQ((int)applySetting(s, "bus_sync_sprite", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.busSyncSprite, 1);
    CHECK_EQ((int)applySetting(s, "bus_sync_sprite", "1600"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "bus_sync_sprite", "off"), (int)SettingResult::OK);
    CHECK_EQ(s.busSyncSprite, 0);
    CHECK_EQ(s.cutFc2Pin, 0); // 既定はカットしていない
    CHECK_EQ((int)applySetting(s, "cut_fc2_pin", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.cutFc2Pin, 1);
    {
        x68k::Config cfg;
        s.toConfig(cfg);
        CHECK_EQ(cfg.cutFc2Pin, true);
    }
    CHECK_EQ((int)applySetting(s, "cut_fc2_pin", "2"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "cut_fc2_pin", "off"), (int)SettingResult::OK);
    CHECK_EQ(s.cutFc2Pin, 0);
    {
        x68k::Config cfg;
        s.toConfig(cfg);
        CHECK_EQ(cfg.cutFc2Pin, false);
    }
    CHECK_EQ(s.internalScsi, (int)x68k::Config::INTERNAL_SCSI_AUTO); // 既定は IPL ROM で見分ける
    for (auto v : {x68k::Config::INTERNAL_SCSI_ON, x68k::Config::INTERNAL_SCSI_OFF, x68k::Config::INTERNAL_SCSI_AUTO}) {
        const char* const text = v == x68k::Config::INTERNAL_SCSI_ON ? "on" : v == x68k::Config::INTERNAL_SCSI_OFF ? "off" : "auto";
        CHECK_EQ((int)applySetting(s, "internal_scsi", text), (int)SettingResult::OK);
        x68k::Config cfg;
        s.toConfig(cfg);
        CHECK_EQ((int)cfg.internalScsi, (int)v);
    }
    CHECK_EQ((int)applySetting(s, "internal_scsi", "yes"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "max_speed_limit", "100"), (int)SettingResult::OK);
    CHECK_EQ(s.maxSpeedLimit, 100);
    CHECK_EQ((int)applySetting(s, "max_speed_limit", "-1"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "max_speed_limit", "6401"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "max_speed_limit", "6400"), (int)SettingResult::OK);
    CHECK_EQ(s.maxSpeedLimit, x68k::Machine::SPEED_MAX);
    CHECK_EQ((int)applySetting(s, "max_speed_limit", "100"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "keyboard", "pi400"), (int)SettingResult::OK);
    CHECK_EQ(s.keyboard, 2);
    // ZUIKI X68000 Z のキーボード (#565)。読んだあと、ほかの値に戻す
    CHECK_EQ((int)applySetting(s, "keyboard", "zuiki"), (int)SettingResult::OK);
    CHECK_EQ(s.keyboard, 4);
    CHECK_EQ((int)applySetting(s, "keyboard", "pi400"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(s, "hat", "1"), (int)SettingResult::OK);
    CHECK_EQ(s.hat, 1);
    CHECK_EQ(s.padLog, 0);
    CHECK_EQ((int)applySetting(s, "pad_log", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.padLog, 1);
    CHECK_EQ((int)applySetting(s, "sram_memsize", "keep"), (int)SettingResult::OK);
    {
        // 値は SWITCH.X が SRAM に書くものと同じ
        struct Case {
            const char* value;
            bool scsiEx;
            int32_t device;
            uint32_t address;
        };
        static const Case kCases[] = {
            {"keep", false, -1, 0},           {"STD", false, 0, 0},
            {"hd0", false, 0x8000, 0},        {"HD15", false, 0x8f00, 0},
            {"2hd0", false, 0x9070, 0},       {"2HD3", false, 0x9370, 0},
            {"scsi0", true, 0xa000, 0xea0020}, {"SCSI1", true, 0xa000, 0xea0024},
            {"scsi0", false, 0xa000, 0xfc0000}, {"scsi6", false, 0xa000, 0xfc0018},
            {"rom$EA0020", false, 0xa000, 0xea0020}, {"RAM$ed0100", false, 0xb000, 0xed0100},
        };
        int32_t device;
        uint32_t address;
        for (const Case& c : kCases) {
            CHECK_EQ(platform::parseSramBoot(c.value, c.scsiEx, device, address), true);
            CHECK_EQ(device, c.device);
            CHECK_EQ(address, c.address);
        }
        static const char* const kBad[] = {"rom", "rom$", "rom$EA0021", "rom$1000000", "ram$xyz", "hd", "hd16",
                                           "2hd4", "scsi7", "scsi", "fd0"};
        for (const char* v : kBad) CHECK_EQ(platform::parseSramBoot(v, false, device, address), false);
        platform::Settings b;
        CHECK_EQ((int)applySetting(b, "sram_boot", "rom$ea0020"), (int)SettingResult::OK);
        CHECK_EQ((int)applySetting(b, "sram_boot", "typo"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(strcmp(b.sramBoot, "rom$ea0020"), 0);
        // scsiN は SCSI のない構成 (68000 で scsi_ex=off) では使えない (ホスト版は最初の起動で断る)
        CHECK_EQ(platform::sramBootIsScsi("SCSI0"), true);
        CHECK_EQ(platform::sramBootIsScsi("sc"), false);
        CHECK_EQ(platform::sramBootIsScsi("std"), false);
        CHECK_EQ(platform::sramBootUsable("scsi0", 68000, false), false);
        CHECK_EQ(platform::sramBootUsable("scsi0", 68000, true), true);
        CHECK_EQ(platform::sramBootUsable("scsi0", 68030, false), true);
        CHECK_EQ(platform::sramBootUsable("scsi0", 68060, false), true);
        CHECK_EQ(platform::sramBootUsable("rom$ea0020", 68000, false), true);
        platform::Settings c;
        x68k::Config cfg;
        CHECK_EQ((int)applySetting(c, "sram_boot", "scsi0"), (int)SettingResult::OK);
        // toConfig() は scsiN の N を渡し、番地は Machine がつながっている SCSI で決める (x68k_test)
        c.toConfig(cfg);
        CHECK_EQ(cfg.sramBootDevice, 0xa000);
        CHECK_EQ(cfg.sramBootScsiId, 0);
        CHECK_EQ((int)applySetting(c, "sram_boot", "SCSI3"), (int)SettingResult::OK);
        c.toConfig(cfg);
        CHECK_EQ(cfg.sramBootScsiId, 3);
        CHECK_EQ((int)applySetting(c, "sram_boot", "rom$ea0020"), (int)SettingResult::OK);
        c.toConfig(cfg);
        CHECK_EQ(cfg.sramBootScsiId, -1);
        CHECK_EQ(cfg.sramBootAddress, 0xea0020u);
        // 書かなければ (既定) 変えない
        platform::Settings d;
        x68k::Config dcfg;
        d.toConfig(dcfg);
        CHECK_EQ(dcfg.sramBootDevice, -1);
        CHECK_EQ(dcfg.sramBootScsiId, -1);
    }
    CHECK_EQ(s.fixSramMemsize, 0);
    // video_scale= と video_filter= (画面の出し方)
    {
        using namespace platform;
        Settings v;
        CHECK_EQ(v.videoScale, VIDEO_SCALE_ASPECT);  // 既定は 4:3 で高さいっぱい
        CHECK_EQ(v.videoFilter, CRT_OFF);            // 既定は効果なし
        static const char* const kScales[] = {"off", "integer", "aspect", "full"};
        for (int i = 0; i < 4; i++) {
            CHECK_EQ((int)applySetting(v, "video_scale", kScales[i]), (int)SettingResult::OK);
            CHECK_EQ(v.videoScale, i);
            CHECK_EQ(strcmp(videoScaleName(i), kScales[i]), 0);
        }
        CHECK_EQ((int)applySetting(v, "video_scale", "auto"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(v.videoScale, VIDEO_SCALE_FULL); // 変えない
        // arcade_crt_glow= (video_filter=arcade_crt の、広い光の強さ)
        {
            Settings g;
            CHECK_EQ(g.arcadeGlow, (int)ARCADE_GLOW_NORMAL);
            CHECK_EQ((int)applySetting(g, "arcade_crt_glow", "strong"), (int)SettingResult::OK);
            CHECK_EQ(g.arcadeGlow, (int)ARCADE_GLOW_STRONG);
            CHECK_EQ(g.videoFilter, (int)CRT_OFF); // 効果は変えない
            CHECK_EQ((int)applySetting(g, "arcade_crt_glow", "128"), (int)SettingResult::BAD_VALUE);
            CHECK_EQ(g.arcadeGlow, (int)ARCADE_GLOW_STRONG);
            char out[32];
            formatSetting(g, *findSettingKey("arcade_crt_glow"), out, sizeof out);
            CHECK_EQ(strcmp(out, "strong"), 0);
        }
        // scale_up= と scale_down= (ホスト版の補間)。片方を変えても、もう片方は変わらない
        CHECK_EQ(v.scaleUp, (int)RESAMPLE_BEST); // 既定は sharp と area
        CHECK_EQ(v.scaleDown, (int)RESAMPLE_BEST);
        static const char* const kUps[] = {"nearest", "linear", "sharp"};
        static const char* const kDowns[] = {"nearest", "linear", "area"};
        for (int i = 0; i < 3; i++) {
            CHECK_EQ((int)applySetting(v, "scale_up", kUps[i]), (int)SettingResult::OK);
            CHECK_EQ(v.scaleUp, i);
            CHECK_EQ(v.scaleDown, i == 0 ? 2 : i - 1);
            CHECK_EQ((int)applySetting(v, "scale_down", kDowns[i]), (int)SettingResult::OK);
            CHECK_EQ(v.scaleDown, i);
            CHECK_EQ(strcmp(scaleUpName(i), kUps[i]), 0);
            CHECK_EQ(strcmp(scaleDownName(i), kDowns[i]), 0);
        }
        // もう片方にだけある値は受け付けない
        CHECK_EQ((int)applySetting(v, "scale_up", "area"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(v, "scale_down", "sharp"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(v.scaleUp, (int)RESAMPLE_BEST);
        CHECK_EQ(v.scaleDown, (int)RESAMPLE_BEST);
        CHECK_EQ(strcmp(scaleUpName(3), "?"), 0);
        CHECK_EQ(strcmp(scaleDownName(-1), "?"), 0);
        {
            const SettingKey* up = findSettingKey("scale_up");
            const SettingKey* down = findSettingKey("scale_down");
            CHECK_EQ(up != nullptr && up->host && !up->restart, 1);
            CHECK_EQ(down != nullptr && down->host && !down->restart, 1);
        }
        // 縦か横のどちらかでも縮むなら scale_down=、等倍なら補間しない、ほかは scale_up=
        static const struct {
            int sw, sh, dw, dh, mode;
            bool shrink;
        } kPicks[] = {
            {768, 512, 768, 512, RESAMPLE_NEAREST, false}, // 等倍
            {768, 512, 1440, 1080, RESAMPLE_LINEAR, false}, // 両方とも拡大
            {768, 512, 768, 1024, RESAMPLE_LINEAR, false},  // 横は等倍、縦は拡大
            {768, 512, 682, 512, RESAMPLE_BEST, true},      // 横だけ縮む
            {1024, 424, 1000, 750, RESAMPLE_BEST, true},    // 横は縮み、縦は拡大
            {768, 512, 384, 256, RESAMPLE_BEST, true},      // 両方とも縮む
        };
        for (const auto& c : kPicks) {
            const ResamplePick p = pickResample(RESAMPLE_LINEAR, RESAMPLE_BEST, c.sw, c.sh, c.dw, c.dh);
            CHECK_EQ(p.mode, c.mode);
            CHECK_EQ(p.shrink, c.shrink);
        }
        // video_filter= は , で並べる。順番は問わず、前後の空白と空の項目は無視する。「none」か空なら効果なし。
        // 知らない名前 (後の版で増える名前) は飛ばして、知っている名前だけを使い、IGNORED_NAME を返す。
        // 枠 (cz-600de、cz-600db) はどちらか 1 つで、両方を書いたらあとのものを使い、EXCLUSIVE_NAME を返す
        const int OK = (int)SettingResult::OK, IGN = (int)SettingResult::IGNORED_NAME,
                  EXC = (int)SettingResult::EXCLUSIVE_NAME;
        static const struct {
            const char* value;
            int bits, result;
        } kFilters[] = {
            {"scanline", CRT_SCANLINE, OK},
            {"curve", CRT_CURVE, OK},
            {"mask", CRT_MASK, OK},
            {"scanline,curve,mask", CRT_FULL, OK},
            {"mask, scanline", CRT_GRILLE, OK},
            {" curve ,scanline ", CRT_GEOM, OK},
            {"curve,curve", CRT_CURVE, OK},
            {"none", CRT_OFF, OK},
            {"", CRT_OFF, OK},
            {"scanline,", CRT_SCANLINE, OK},
            {",scanline", CRT_SCANLINE, OK},
            {"scanline,,mask", CRT_GRILLE, OK},
            {"scanline,none", CRT_SCANLINE, OK},
            {PIX68K_ARCADE_CRT_VALUE, CRT_ARCADE, OK},
            {PIX68K_ARCADE_CRT_VALUE ",cz-600de", CRT_ARCADE | CRT_BEZEL_DE, OK},
            {"scanline,cz-600xx", CRT_SCANLINE, IGN},
            {"scanline,cz-600de", CRT_SCANLINE | CRT_BEZEL_DE, OK},
            {"cz-600db", CRT_BEZEL_DB, OK},
            {"cz-600db,curve,mask", CRT_CURVE | CRT_MASK | CRT_BEZEL_DB, OK},
            {"cz-600de,cz-600de", CRT_BEZEL_DE, OK},
            {"cz-600de,scanline,cz-600db", CRT_SCANLINE | CRT_BEZEL_DB, EXC},
            {"cz-600db,cz-600de", CRT_BEZEL_DE, EXC},
            {"cz-600db,cz-600de,bezel", CRT_BEZEL_DE, IGN},
            {"grille", CRT_OFF, IGN},
            {"Scanline", CRT_OFF, IGN},
        };
        for (const auto& f : kFilters) {
            v.videoFilter = CRT_MASK;
            CHECK_EQ((int)applySetting(v, "video_filter", f.value), f.result);
            CHECK_EQ(v.videoFilter, f.bits);
        }
        {
            char msg[120];
            formatSettingWarning(msg, sizeof msg, "video_filter", "scanline,cz-600xx", SettingResult::IGNORED_NAME);
            CHECK_EQ(strcmp(msg, "video_filter=scanline,cz-600xx: unknown names ignored"), 0);
            formatSettingWarning(msg, sizeof msg, "video_filter", "cz-600de,cz-600db", SettingResult::EXCLUSIVE_NAME);
            CHECK_EQ(strcmp(msg, "video_filter=cz-600de,cz-600db: only one bezel can be used; using the last one"), 0);
        }
        // 書く形は「scanline,curve,mask」の順。効果がなければ「none」
        const SettingKey* fk = findSettingKey("video_filter");
        const SettingKey* sk = findSettingKey("video_scale");
        CHECK_EQ(fk != nullptr && sk != nullptr, 1);
        // どちらもホスト版でも使い、すぐに反映する (「*」を付けない)
        CHECK_EQ(fk && sk && !fk->restart && fk->host && !sk->restart && sk->host, 1);
        if (fk && sk) {
            // 枠のビットも書いて読み戻す (書く形は効果のあとに枠の名前)
            for (int i = 0; i < CRT_PRESET_COUNT * 6; i++) {
                const int bz = i / CRT_PRESET_COUNT % 3;
                const int b = (i & CRT_EFFECT_BITS) | (bz == 1 ? CRT_BEZEL_DE : bz == 2 ? CRT_BEZEL_DB : 0) | (i >= CRT_PRESET_COUNT * 3 ? CRT_ARCADE : 0);
                char out[40];
                v.videoFilter = b;
                CHECK_EQ(formatSetting(v, *fk, out, sizeof out), 1);
                CHECK_EQ(strcmp(out, videoFilterName(b)), 0);
                // 書いた値を読むと同じになる
                Settings w;
                CHECK_EQ((int)applySetting(w, "video_filter", out), (int)SettingResult::OK);
                CHECK_EQ(w.videoFilter, b);
            }
            char small[6];
            v.videoFilter = CRT_FULL;
            CHECK_EQ(formatSetting(v, *fk, small, sizeof small), 0); // 入りきらない
        }
        CHECK_EQ(strcmp(videoFilterName(CRT_GRILLE), "scanline,mask"), 0);
        CHECK_EQ(strcmp(videoFilterName(CRT_FULL | CRT_BEZEL_DB), "scanline,curve,mask,cz-600db"), 0);
        CHECK_EQ(strcmp(videoFilterName(CRT_BEZEL_DE), "cz-600de"), 0);
        CHECK_EQ(strcmp(videoFilterName(CRT_ARCADE), PIX68K_ARCADE_CRT_VALUE), 0);
        CHECK_EQ(strcmp(videoFilterName(CRT_ARCADE | CRT_BEZEL_DB), "cz-600db," PIX68K_ARCADE_CRT_VALUE), 0);
        CHECK_EQ(strcmp(videoFilterName(CRT_BEZEL_BITS), "?"), 0);
        CHECK_EQ(videoBezel(CRT_SCANLINE | CRT_BEZEL_DB), 2);
        CHECK_EQ(videoBezelName(CRT_FULL) == nullptr, true);
        CHECK_EQ(strcmp(videoFilterName(CRT_OFF), "none"), 0);
        // 前の書き方 (scale=、scanline=、crt=) は読み替えて LEGACY を返す (知らせる)。
        // 項目の表にはない (保存では書かない)
        CHECK_EQ(findSettingKey("scale") == nullptr && findSettingKey("scanline") == nullptr &&
                     findSettingKey("crt") == nullptr && findSettingKey("curve") == nullptr &&
                     findSettingKey("mask") == nullptr,
                 1);
        CHECK_EQ(isLegacySettingKey("scale") && isLegacySettingKey("scanline") && !isLegacySettingKey("crt") &&
                     !isLegacySettingKey("video_scale"),
                 1);
        // 行を順に読んだあとの値 (公開版 v0.1.0 のベアメタル版と同じ見た目になる。scale=off は 1 倍、auto は整数倍、
        // scanline=on はスキャンライン。scale= を書いていなければ拡大の仕方は今の既定 (aspect、#365))。legacy は前の書き方の行の数、removed は crt= の行の数
        static const struct {
            const char* lines;
            int scale, filter, legacy, removed;
        } kLegacy[] = {
            {"scale=off", VIDEO_SCALE_OFF, CRT_OFF, 1, 0},
            {"scale=auto", VIDEO_SCALE_INTEGER, CRT_OFF, 1, 0},
            {"scanline=on", VIDEO_SCALE_ASPECT, CRT_SCANLINE, 1, 0},
            {"scanline=on\nscanline=off", VIDEO_SCALE_ASPECT, CRT_OFF, 2, 0},
            {"scale=off\nscanline=on", VIDEO_SCALE_OFF, CRT_SCANLINE, 2, 0},
            {"scale=off\nscale=auto", VIDEO_SCALE_INTEGER, CRT_OFF, 2, 0},
            // いまの書き方とまざったら、キーごとにあとの行が勝つ
            {"video_scale=full\nscale=auto", VIDEO_SCALE_INTEGER, CRT_OFF, 1, 0},
            {"scale=off\nvideo_scale=full", VIDEO_SCALE_FULL, CRT_OFF, 1, 0},
            {"video_filter=mask\nscanline=on", VIDEO_SCALE_ASPECT, CRT_SCANLINE, 1, 0},
            {"scanline=on\nvideo_filter=mask", VIDEO_SCALE_ASPECT, CRT_MASK, 1, 0},
            {"scanline=on\nvideo_filter=mask\nscanline=off", VIDEO_SCALE_ASPECT, CRT_OFF, 2, 0},
            // scale= と video_filter=、scanline= と video_scale= は互いに関係しない
            {"scale=off\nvideo_filter=curve", VIDEO_SCALE_OFF, CRT_CURVE, 1, 0},
            {"video_scale=aspect\nscanline=on", VIDEO_SCALE_ASPECT, CRT_SCANLINE, 1, 0},
            // 受け付けなかった video_scale= / video_filter= の行は、前の scale= / scanline= を消さない
            {"scale=off\nvideo_scale=typo", VIDEO_SCALE_OFF, CRT_OFF, 1, 0},
            {"scanline=on\nvideo_filter=scanline,", VIDEO_SCALE_ASPECT, CRT_SCANLINE, 1, 0},
            {"scanline=on\nvideo_filter=cz-600xx", VIDEO_SCALE_ASPECT, CRT_OFF, 1, 0}, // 知らない名前だけでも受け付けた行
            {"scanline=on\nvideo_filter=cz-600de", VIDEO_SCALE_ASPECT, CRT_BEZEL_DE, 1, 0}, // 枠だけの行も、前の scanline= に勝つ
            // crt= (公開版に出ていない) は読み替えずに無視する
            {"crt=full", VIDEO_SCALE_ASPECT, CRT_OFF, 0, 1},
            {"crt=full\nscanline=off", VIDEO_SCALE_ASPECT, CRT_OFF, 1, 1},
            {"scale=off\ncrt=grille", VIDEO_SCALE_OFF, CRT_OFF, 1, 1},
            {"video_filter=mask\ncrt=off", VIDEO_SCALE_ASPECT, CRT_MASK, 0, 1},
        };
        for (const auto& l : kLegacy) {
            ConfigText c;
            c.load(l.lines, strlen(l.lines));
            Settings t;
            int legacy = 0, removed = 0;
            readSettings(
                c, t,
                [&](const char*, const char*, SettingResult r) {
                    legacy += r == SettingResult::LEGACY;
                    removed += r == SettingResult::REMOVED;
                },
                [](const char*) {});
            CHECK_EQ(t.videoScale, l.scale);
            CHECK_EQ(t.videoFilter, l.filter);
            CHECK_EQ(legacy, l.legacy);
            CHECK_EQ(removed, l.removed);
        }
        {
            // ホスト版 (legacyVideo が 0) は、v0.1.0 のホスト版と同じく scale= と scanline= を読まず、知らせもしない
            const char* text = "scale=off\nscanline=on\nscale=typo\nscanline=typo\n";
            ConfigText c;
            c.load(text, strlen(text));
            Settings h;
            h.videoScale = VIDEO_SCALE_ASPECT;
            h.legacyVideo = 0;
            int warned = 0;
            readSettings(c, h, [&](const char*, const char*, SettingResult) { warned++; }, [](const char*) {});
            CHECK_EQ(warned, 0);
            CHECK_EQ(h.videoScale, (int)VIDEO_SCALE_ASPECT);
            CHECK_EQ(h.videoFilter, (int)CRT_OFF);
        }
        Settings b;
        CHECK_EQ((int)applySetting(b, "crt", "on"), (int)SettingResult::REMOVED);
        CHECK_EQ((int)applySetting(b, "scale", "2"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(b, "scanline", "50"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(b.videoScale == VIDEO_SCALE_ASPECT && b.videoFilter == CRT_OFF, 1); // 変えない
        CHECK_EQ((int)applySetting(b, "curve", "on"), (int)SettingResult::UNKNOWN_KEY); // 出していない書き方
        // ログの文言
        char msg[160];
        formatSettingWarning(msg, sizeof msg, "crt", "full", SettingResult::REMOVED);
        CHECK_EQ(strcmp(msg, "crt=full is no longer supported; use video_filter= and video_scale= (ignored)"), 0);
        formatSettingWarning(msg, sizeof msg, "scale", "auto", SettingResult::LEGACY);
        CHECK_EQ(strcmp(msg, "scale=auto is old; use video_scale= (Save settings rewrites it)"), 0);
        formatSettingWarning(msg, sizeof msg, "scanline", "on", SettingResult::LEGACY);
        CHECK_EQ(strcmp(msg, "scanline=on is old; use video_filter= (Save settings rewrites it)"), 0);
    }
    CHECK_EQ(s.osd, 2); // 既定は on (余白に入るときだけ出す)
    CHECK_EQ((int)applySetting(s, "osd", "fps"), (int)SettingResult::OK);
    CHECK_EQ(s.osd, 1);
    CHECK_EQ((int)applySetting(s, "osd", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.osd, 2);
    CHECK_EQ((int)applySetting(s, "osd", "yes"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "osd", "off"), (int)SettingResult::OK);
    CHECK_EQ(s.osd, 0);
    CHECK_EQ((int)applySetting(s, "fd1", "DISK.XDF"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.fd[1], "DISK.XDF"), 0);
    CHECK_EQ((int)applySetting(s, "scsi_ex", "on"), (int)SettingResult::OK); // PR #38 の項目
    CHECK_EQ((int)applySetting(s, "sc7", "X.HDS"), (int)SettingResult::UNKNOWN_KEY);
    CHECK_EQ((int)applySetting(s, "cd_id", "7"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "mystery", "1"), (int)SettingResult::UNKNOWN_KEY);
    CHECK_EQ((int)applySetting(s, "neptune", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.neptune, 1);
    CHECK_EQ((int)applySetting(s, "neptune_mac", "02:68:6B:00:00:2a"), (int)SettingResult::OK);
    uint8_t mac[6];
    CHECK_EQ(platform::parseMac(s.neptuneMac, mac), 1);
    CHECK_EQ(mac[3] << 16 | mac[4] << 8 | mac[5], 0x00002a);
    CHECK_EQ(mac[2], 0x6b);
    CHECK_EQ(platform::parseMac("02-00-00-00-00-01", mac), 1);
    CHECK_EQ(platform::parseMac("03:00:00:00:00:01", mac), 0); // マルチキャスト
    CHECK_EQ(platform::parseMac("02:00:00:00:00", mac), 0);
    CHECK_EQ(platform::parseMac("02:00:00:00:00:011", mac), 0);
    CHECK_EQ(platform::parseMac("02:00:00:00:0g:01", mac), 0);
    // 数値演算プロセッサボード: on / off と、2 枚の 2
    CHECK_EQ(s.fpuBoard, 0); // 既定は off
    CHECK_EQ((int)applySetting(s, "fpu_board", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.fpuBoard, 1);
    CHECK_EQ((int)applySetting(s, "fpu_board", "2"), (int)SettingResult::OK);
    CHECK_EQ(s.fpuBoard, 2);
    CHECK_EQ((int)applySetting(s, "fpu_board", "3"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "fpu_board", "yes"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.fpuBoard, 2);
    {
        char fv[8];
        const platform::SettingKey* fk = platform::findSettingKey("fpu_board");
        CHECK_EQ(fk != nullptr && fk->restart && fk->host, 1);
        CHECK_EQ(formatSetting(s, *fk, fv, sizeof fv), 1);
        CHECK_EQ(strcmp(fv, "2"), 0); // 2 枚は 2 のまま書く (on に丸めない)
        Settings f;
        CHECK_EQ((int)applySetting(f, "fpu_board", "1"), (int)SettingResult::OK);
        CHECK_EQ(f.fpuBoard, 1);
        CHECK_EQ(formatSetting(f, *fk, fv, sizeof fv), 1);
        CHECK_EQ(strcmp(fv, "on"), 0);
        CHECK_EQ((int)applySetting(f, "fpu_board", "0"), (int)SettingResult::OK);
        CHECK_EQ(formatSetting(f, *fk, fv, sizeof fv), 1);
        CHECK_EQ(strcmp(fv, "off"), 0);
    }
    // 立体視端子の絵の出し方 (#541): stereo= は off (既定) と sbs (左右に並べる)。stereo_swap=on で左右の目を入れ替える
    {
        Settings st;
        CHECK_EQ(st.stereo, 0);
        CHECK_EQ((int)applySetting(st, "stereo", "sbs"), (int)SettingResult::OK);
        CHECK_EQ(st.stereo, 1);
        CHECK_EQ((int)applySetting(st, "stereo", "on"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(st, "stereo", "SBS"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(st.stereo, 1); // 不正な値では変わらない
        char sv[16];
        const platform::SettingKey* sk = platform::findSettingKey("stereo");
        CHECK_EQ(sk != nullptr && sk->restart && sk->host, 1);
        CHECK_EQ(formatSetting(st, *sk, sv, sizeof sv), 1);
        CHECK_EQ(strcmp(sv, "sbs"), 0);
        CHECK_EQ((int)applySetting(st, "stereo", "sbs_swap"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(st.stereoSwap, 0);
        CHECK_EQ((int)applySetting(st, "stereo_swap", "on"), (int)SettingResult::OK);
        CHECK_EQ(st.stereoSwap, 1);
        CHECK_EQ(st.stereo, 1);
        const platform::SettingKey* wk = platform::findSettingKey("stereo_swap");
        CHECK_EQ(wk != nullptr && wk->restart && wk->host, 1);
        CHECK_EQ((int)applySetting(st, "stereo", "off"), (int)SettingResult::OK);
        CHECK_EQ(st.stereo, 0);
    }
    // スプライトのメモリの量 (#456): 32k (既定、改造なし) と 64k (増設した本体)。on / off は受け付けない
    {
        Settings sp;
        CHECK_EQ(sp.spriteRam, 0);
        CHECK_EQ((int)applySetting(sp, "sprite_ram", "64k"), (int)SettingResult::OK);
        CHECK_EQ(sp.spriteRam, 1);
        CHECK_EQ((int)applySetting(sp, "sprite_ram", "on"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(sp, "sprite_ram", "64K"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(sp, "sprite_ram", "128k"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(sp.spriteRam, 1); // 不正な値では変わらない
        char sv[8];
        const platform::SettingKey* sk = platform::findSettingKey("sprite_ram");
        CHECK_EQ(sk != nullptr && sk->restart && sk->host, 1);
        CHECK_EQ(formatSetting(sp, *sk, sv, sizeof sv), 1);
        CHECK_EQ(strcmp(sv, "64k"), 0);
        CHECK_EQ((int)applySetting(sp, "sprite_ram", "32k"), (int)SettingResult::OK);
        CHECK_EQ(sp.spriteRam, 0);
        // joy1= / joy2=: ジョイスティックのポートにつなぐもの (#526、#822)。digital (既定)、cyber、capcom、megadrive
        CHECK_EQ(sp.joy[0], 0);
        CHECK_EQ(sp.joy[1], 0);
        CHECK_EQ((int)applySetting(sp, "joy2", "cyber"), (int)SettingResult::OK);
        CHECK_EQ(sp.joy[0], 0);
        CHECK_EQ(sp.joy[1], 1);
        CHECK_EQ((int)applySetting(sp, "joy1", "cyber"), (int)SettingResult::OK);
        CHECK_EQ((int)applySetting(sp, "joy1", "analog"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ(sp.joy[0], 1);
        CHECK_EQ((int)applySetting(sp, "joy1", "capcom"), (int)SettingResult::OK);
        CHECK_EQ(sp.joy[0], platform::JOY_CAPCOM);
        CHECK_EQ((int)applySetting(sp, "joy1", "megadrive"), (int)SettingResult::OK);
        CHECK_EQ(sp.joy[0], platform::JOY_MEGADRIVE);
        CHECK_EQ(sp.joy[1], platform::JOY_CYBER);
        {
            // 書き出した値を読むと元に戻る
            const platform::SettingKey* jk = platform::findSettingKey("joy1");
            for (int v = 0; v < platform::JOY_DEVICES; v++) {
                char text[16];
                platform::Settings a, b;
                a.joy[0] = v;
                CHECK_EQ(formatSetting(a, *jk, text, sizeof text), 1);
                CHECK_EQ((int)applySetting(b, "joy1", text), (int)SettingResult::OK);
                CHECK_EQ(b.joy[0], v);
            }
        }
        CHECK_EQ((int)applySetting(sp, "joy1", "digital"), (int)SettingResult::OK);
        // joy1_map= / joy2_map= (#828): 書き方が違えば、前の値のまま
        CHECK_EQ((int)applySetting(sp, "joy1_map", "right:b down:c left:a up:b*"), (int)SettingResult::OK);
        CHECK_EQ((int)applySetting(sp, "joy2_map", "l:x  r:y*"), (int)SettingResult::OK);
        for (const char* bad : {"right", "right:", "right:d", "right:bb", "right:b,down:a", "start:a", "right:b right:a", "right:b**", "Right:b"})
            CHECK_EQ((int)applySetting(sp, "joy1_map", bad), (int)SettingResult::BAD_VALUE);
        {
            const platform::SettingKey* mk = platform::findSettingKey("joy1_map");
            char text[platform::Settings::PATH_SIZE];
            CHECK_EQ(formatSetting(sp, *mk, text, sizeof text), 1);
            CHECK_EQ(strcmp(text, "right:b down:c left:a up:b*"), 0);
            CHECK_EQ(strcmp(sp.joyMap[1], "l:x  r:y*"), 0);
        }
        CHECK_EQ((int)applySetting(sp, "joy1_map", ""), (int)SettingResult::OK);
        CHECK_EQ((int)applySetting(sp, "joy2_map", ""), (int)SettingResult::OK);
        CHECK_EQ(sp.joy[0], 0);
        // cyber_swap= / cyber_invert_y=: サイバースティックにしたポートの、スティックの入れ替えと上下の反転 (on / off)
        CHECK_EQ(sp.cyberSwap, 0);
        CHECK_EQ(sp.cyberInvertY, 0);
        CHECK_EQ((int)applySetting(sp, "cyber_swap", "on"), (int)SettingResult::OK);
        CHECK_EQ(sp.cyberSwap, 1);
        CHECK_EQ(sp.cyberInvertY, 0);
        CHECK_EQ((int)applySetting(sp, "cyber_invert_y", "on"), (int)SettingResult::OK);
        CHECK_EQ(sp.cyberInvertY, 1);
        // cursor_numpad=: カーソルキーをテンキーの 8 / 2 / 4 / 6 として送る (on / off、既定 off。#676)
        CHECK_EQ(sp.cursorNumpad, 0);
        CHECK_EQ((int)applySetting(sp, "cursor_numpad", "on"), (int)SettingResult::OK);
        CHECK_EQ(sp.cursorNumpad, 1);
        CHECK_EQ((int)applySetting(sp, "cursor_numpad", "numpad"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(sp, "cursor_numpad", "off"), (int)SettingResult::OK);
        CHECK_EQ(sp.cursorNumpad, 0);
        // joy_menu_ok=: ソニーのゲームパッドの、設定メニューの決定のボタン (circle / cross、既定 circle)
        CHECK_EQ(sp.joyMenuOk, 0);
        CHECK_EQ((int)applySetting(sp, "joy_menu_ok", "cross"), (int)SettingResult::OK);
        CHECK_EQ(sp.joyMenuOk, 1);
        CHECK_EQ((int)applySetting(sp, "joy_menu_ok", "triangle"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(sp, "joy_menu_ok", "circle"), (int)SettingResult::OK);
        CHECK_EQ(sp.joyMenuOk, 0);
        // cyber_usb_deadzone=: USB の CYBER STICK のスティックの遊び (0〜50 %、既定 12)
        CHECK_EQ(sp.cyberUsbDeadzone, 12);
        CHECK_EQ((int)applySetting(sp, "cyber_usb_deadzone", "20"), (int)SettingResult::OK);
        CHECK_EQ(sp.cyberUsbDeadzone, 20);
        CHECK_EQ((int)applySetting(sp, "cyber_usb_deadzone", "0"), (int)SettingResult::OK);
        CHECK_EQ(sp.cyberUsbDeadzone, 0);
        CHECK_EQ(applySetting(sp, "cyber_usb_deadzone", "51") == SettingResult::OK, false);
        CHECK_EQ((int)applySetting(sp, "cyber_swap", "modern"), (int)SettingResult::BAD_VALUE);
        CHECK_EQ((int)applySetting(sp, "cyber_swap", "off"), (int)SettingResult::OK);
        CHECK_EQ(sp.cyberSwap, 0);
        CHECK_EQ((int)applySetting(sp, "cyber_map", "classic"), (int)SettingResult::UNKNOWN_KEY); // やめたキー
        CHECK_EQ(formatSetting(sp, *sk, sv, sizeof sv), 1);
        CHECK_EQ(strcmp(sv, "32k"), 0);
    }
    // MIDI ボード
    CHECK_EQ(s.midi, 0); // 既定は off
    CHECK_EQ(s.midiOut, 0);
    CHECK_EQ(s.midiVoices, 48);
    CHECK_EQ((int)applySetting(s, "midi", "on"), (int)SettingResult::OK);
    CHECK_EQ(s.midi, 1);
    CHECK_EQ((int)applySetting(s, "midi_out", "uart"), (int)SettingResult::OK);
    CHECK_EQ(s.midiOut, 1);
    CHECK_EQ((int)applySetting(s, "midi_out", "host"), (int)SettingResult::OK);
    CHECK_EQ(s.midiOut, 5);
    CHECK_EQ(s.midiHostPort[0], 0);
    CHECK_EQ((int)applySetting(s, "midi_host_port", "Roland"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiHostPort, "Roland"), 0);
    CHECK_EQ(s.midiHostDelay, 0);
    CHECK_EQ((int)applySetting(s, "midi_host_delay", "25"), (int)SettingResult::OK);
    CHECK_EQ(s.midiHostDelay, 25);
    CHECK_EQ((int)applySetting(s, "midi_host_delay", "501"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_host_delay", "-1"), (int)SettingResult::BAD_VALUE);
    s.midiHostDelay = 0;
    CHECK_EQ((int)applySetting(s, "midi_out", "usb"), (int)SettingResult::OK); // USB MIDI の機器 (#649)
    CHECK_EQ(s.midiOut, 6);
    CHECK_EQ(s.midiUsbDevice[0], 0);
    CHECK_EQ(s.midiUsbCable, 1);
    CHECK_EQ((int)applySetting(s, "midi_usb_device", "8"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiUsbDevice, "8"), 0);
    static const char* const kBadUsb[] = {"1a86", "1a86:", "1a86:752", "1a86:752d0", "1a86-752d", "1a86:752g", "11", "x", ":"};
    for (const char* bad : kBadUsb) CHECK_EQ((int)applySetting(s, "midi_usb_device", bad), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(strcmp(s.midiUsbDevice, "8"), 0);
    platform::UsbDeviceSelect usb;
    CHECK_EQ(platform::parseUsbDeviceSelect("8", usb) && !usb.byId && usb.index == 7, true);
    CHECK_EQ((int)applySetting(s, "midi_usb_device", "1a86:752D"), (int)SettingResult::OK); // USB の ID
    CHECK_EQ(platform::parseUsbDeviceSelect(s.midiUsbDevice, usb) && usb.byId && usb.vendor == 0x1A86 && usb.product == 0x752D, true);
    CHECK_EQ(platform::parseUsbDeviceSelect("", usb) && !usb.byId && usb.index == 0, true);
    // 機器が返した製品名: 見えない字を除き、長さを切る
    static const struct {
        const char* in;
        size_t size;
        const char* want; // nullptr なら、名前なし
    } kNames[] = {{"Yamaha AG06MK2", 32, "Yamaha AG06MK2"}, {"  a \t  b\r\n", 32, "a b"}, {"\x1b[2Jx\x7f\x80\xff", 32, "[2Jx"},
                  {"12345678", 9, "12345678"}, {"123456789", 9, "12345..."}, {"1234 6789", 9, "1234..."}, {"12345678   ", 9, "12345678"},
                  {"", 32, nullptr}, {"  \x01", 32, nullptr}, {"____ __", 32, nullptr}, {"_a", 32, "_a"}, {"________abc", 9, nullptr}, {"_____abcdef", 9, nullptr}, {"____abcdef", 9, "____a..."}, {nullptr, 32, nullptr}, {"abc", 4, nullptr}};
    for (const auto& n : kNames) {
        char out[33];
        memset(out, '#', sizeof out);
        const bool ok = platform::usbProductName(n.in, out, n.size);
        CHECK_EQ(ok, n.want != nullptr);
        CHECK_EQ(strcmp(out, n.want ? n.want : ""), 0);
        CHECK_EQ(out[n.size], '#');
    }
    CHECK_EQ((int)applySetting(s, "midi_usb_device", "0"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_usb_device", "9"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_usb_cable", "16"), (int)SettingResult::OK);
    CHECK_EQ(s.midiUsbCable, 16);
    CHECK_EQ((int)applySetting(s, "midi_usb_cable", "0"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_usb_cable", "17"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.midiDelay, 0);
    CHECK_EQ((int)applySetting(s, "midi_delay", "-20"), (int)SettingResult::OK);
    CHECK_EQ(s.midiDelay, -20);
    CHECK_EQ((int)applySetting(s, "midi_delay", "-101"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_delay", "501"), (int)SettingResult::BAD_VALUE);
    s.midiDelay = 0;
    CHECK_EQ(s.midiSync, 1);
    CHECK_EQ((int)applySetting(s, "midi_sync", "off"), (int)SettingResult::OK);
    CHECK_EQ(s.midiSync, 0);
    CHECK_EQ((int)applySetting(s, "midi_sync", "2"), (int)SettingResult::BAD_VALUE);
    s.midiSync = 1;
    s.midiUsbDevice[0] = 0;
    s.midiUsbCable = 1;
    CHECK_EQ((int)applySetting(s, "midi_out", "midi"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_sf2", "GeneralUser.sf2"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiSf2, "GeneralUser.sf2"), 0);
    // 音量 (vol_*=。#300): dB の整数 (-40 から 12。+ を付けてもよい) か off。書くときは + を付けない
    for (int i = 0; i < platform::Settings::VOLUMES; i++) CHECK_EQ(s.volume[i], 0);
    CHECK_EQ((int)applySetting(s, "vol_opm", "-6"), (int)SettingResult::OK);
    CHECK_EQ(s.volume[0], -6);
    CHECK_EQ((int)applySetting(s, "vol_master", "+12"), (int)SettingResult::OK);
    CHECK_EQ(s.volume[6], 12);
    CHECK_EQ((int)applySetting(s, "vol_midi", "off"), (int)SettingResult::OK);
    CHECK_EQ(s.volume[4], platform::Settings::VOLUME_OFF);
    CHECK_EQ((int)applySetting(s, "vol_cd", "-40"), (int)SettingResult::OK);
    CHECK_EQ(s.volume[5], -40);
    CHECK_EQ((int)applySetting(s, "vol_adpcm", "13"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "vol_adpcm", "-41"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "vol_adpcm", "loud"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.volume[1], 0);
    {
        char text[16];
        CHECK_EQ(platform::formatSetting(s, *platform::findSettingKey("vol_master"), text, sizeof text), true);
        CHECK_EQ(strcmp(text, "12"), 0);
        CHECK_EQ(platform::formatSetting(s, *platform::findSettingKey("vol_midi"), text, sizeof text), true);
        CHECK_EQ(strcmp(text, "off"), 0);
        CHECK_EQ(platform::formatSetting(s, *platform::findSettingKey("vol_opm"), text, sizeof text), true);
        CHECK_EQ(strcmp(text, "-6"), 0);
    }
    // 並びは x68k::Sound::Volume と同じ (ホスト版とベアメタル版が、添字をそのまま Sound::setVolume() に渡す)
    CHECK_EQ(platform::findSettingKey("vol_ymf288")->offset, offsetof(platform::Settings, volume) + 3 * sizeof(int));
    CHECK_EQ(platform::findSettingKey("vol_master")->offset, offsetof(platform::Settings, volume) + 6 * sizeof(int));
    for (int i = 0; i < platform::Settings::VOLUMES; i++) s.volume[i] = 0;
    CHECK_EQ((int)applySetting(s, "midi_voices", "3"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_voices", "32"), (int)SettingResult::OK);
    CHECK_EQ(s.midiVoices, 32);
    CHECK_EQ((int)applySetting(s, "midi_out", "mt32"), (int)SettingResult::OK);
    CHECK_EQ(s.midiOut, 3);
    CHECK_EQ(s.midiMt32Ctrl[0], 0);
    CHECK_EQ((int)applySetting(s, "midi_mt32_ctrl", "MT32_CONTROL.ROM"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiMt32Ctrl, "MT32_CONTROL.ROM"), 0);
    CHECK_EQ((int)applySetting(s, "midi_mt32_pcm", "/roms/MT32_PCM.ROM"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiMt32Pcm, "/roms/MT32_PCM.ROM"), 0);
    CHECK_EQ((int)applySetting(s, "midi_out", "sc55"), (int)SettingResult::OK);
    CHECK_EQ(s.midiOut, 4);
    CHECK_EQ(s.mercuryRhythm[0], 0);
    CHECK_EQ((int)applySetting(s, "mercury_rhythm", "OPNA"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.mercuryRhythm, "OPNA"), 0);
    CHECK_EQ(s.midiSc55[0], 0);
    CHECK_EQ((int)applySetting(s, "midi_sc55", "SC55MK2"), (int)SettingResult::OK);
    CHECK_EQ(strcmp(s.midiSc55, "SC55MK2"), 0);
    CHECK_EQ(s.midiUart, 0);
    CHECK_EQ((int)applySetting(s, "midi_uart", "3"), (int)SettingResult::OK);
    CHECK_EQ(s.midiUart, 3);
    CHECK_EQ((int)applySetting(s, "midi_uart", "10"), (int)SettingResult::OK);
    CHECK_EQ(s.midiUart, 10);
    CHECK_EQ((int)applySetting(s, "midi_uart", "6"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_uart", "11"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(s.midiUart, 10);
    CHECK_EQ(s.midiUartFamily, 0);
    CHECK_EQ((int)applySetting(s, "midi_uart_family", "mt32"), (int)SettingResult::OK);
    CHECK_EQ(s.midiUartFamily, 1);
    CHECK_EQ((int)applySetting(s, "midi_uart_family", "gm"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(s, "midi_uart_family", "gs"), (int)SettingResult::OK);
    CHECK_EQ(s.midiUartFamily, 0);
    const char* arg = nullptr;
    CHECK_EQ((int)platform::parseNeptuneLink("", arg), (int)platform::NeptuneLink::DEFAULT);
    CHECK_EQ((int)platform::parseNeptuneLink("echo", arg), (int)platform::NeptuneLink::ECHO);
    CHECK_EQ((int)platform::parseNeptuneLink("pcap:en0", arg), (int)platform::NeptuneLink::PCAP);
    CHECK_EQ(strcmp(arg, "en0"), 0);
    CHECK_EQ((int)platform::parseNeptuneLink("pcap", arg), (int)platform::NeptuneLink::BAD);
    CHECK_EQ((int)platform::parseNeptuneLink("echo:x", arg), (int)platform::NeptuneLink::BAD);
    CHECK_EQ((int)platform::parseNeptuneLink("tap:tap0", arg), (int)platform::NeptuneLink::TAP);

    // 書く形
    char v[32];
    const platform::SettingKey* k = platform::findSettingKey("keyboard");
    CHECK_EQ(formatSetting(s, *k, v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "pi400us"), 0);
    k = platform::findSettingKey("local_mem");
    CHECK_EQ(formatSetting(Settings(), *k, v, sizeof v), 0); // 書いていない (-1)
    k = platform::findSettingKey("hat");
    CHECK_EQ(formatSetting(Settings(), *k, v, sizeof v), 1);
    CHECK_EQ(strcmp(v, "auto"), 0);
    // rs232c= (RS-232C の相手)
    {
        unsigned port = 1;
        char addr[16] = "x";
        CHECK_EQ((int)platform::parseRs232c("", port, addr, sizeof addr), (int)platform::Rs232cLink::OFF);
        CHECK_EQ((int)platform::parseRs232c("off", port, addr, sizeof addr), (int)platform::Rs232cLink::OFF);
        CHECK_EQ((int)platform::parseRs232c("tcp:2324", port, addr, sizeof addr), (int)platform::Rs232cLink::TCP);
        CHECK_EQ(port, 2324u);
        CHECK_EQ(addr[0], 0);
        CHECK_EQ((int)platform::parseRs232c("tcp:0.0.0.0:23", port, addr, sizeof addr), (int)platform::Rs232cLink::TCP);
        CHECK_EQ(port, 23u);
        CHECK_EQ(strcmp(addr, "0.0.0.0"), 0);
        static const char* const kBad[] = {"tcp:", "tcp:0", "tcp:65536", "tcp:12x", "udp:1", "tcp::5", "tcp:1:",
                                           "tcp:255.255.255.255.1:5"};
        for (const char* v : kBad)
            CHECK_EQ((int)platform::parseRs232c(v, port, addr, sizeof addr), (int)platform::Rs232cLink::BAD);
        Settings r;
        CHECK_EQ((int)applySetting(r, "rs232c", "tcp:2324"), (int)SettingResult::OK);
        CHECK_EQ(strcmp(r.rs232c, "tcp:2324"), 0);
    }
    // fuk= (FUK を内蔵の FDC の代わりに使う)
    {
        char a[32] = "x", b[32] = "y";
        CHECK_EQ((int)platform::parseFuk("", a, b, sizeof a), (int)platform::FukPorts::OFF);
        CHECK_EQ((int)platform::parseFuk("off", a, b, sizeof a), (int)platform::FukPorts::OFF);
        CHECK_EQ((int)platform::parseFuk("on", a, b, sizeof a), (int)platform::FukPorts::AUTO);
        CHECK_EQ(a[0], 0);
        CHECK_EQ((int)platform::parseFuk("/dev/cu.usbmodem1,/dev/cu.usbmodem3", a, b, sizeof a), (int)platform::FukPorts::PATHS);
        CHECK_EQ(strcmp(a, "/dev/cu.usbmodem1"), 0);
        CHECK_EQ(strcmp(b, "/dev/cu.usbmodem3"), 0);
        static const char* const kBad[] = {"yes", "/dev/ttyACM0", ",b", "a,", "a,b,c",
                                           "0123456789012345678901234567890123456789,b"};
        for (const char* v : kBad) CHECK_EQ((int)platform::parseFuk(v, a, b, sizeof a), (int)platform::FukPorts::BAD);
        Settings r;
        CHECK_EQ((int)applySetting(r, "fuk", "on"), (int)SettingResult::OK);
        CHECK_EQ(strcmp(r.fuk, "on"), 0);
    }
    // 表のすべての項目で、既定の値を書いて読むと同じになる
    for (const platform::SettingKey& key : platform::kSettingKeys) {
        Settings a, b;
        if (!formatSetting(a, key, v, sizeof v)) continue;
        CHECK_EQ((int)applySetting(b, key.key, v), (int)SettingResult::OK);
        CHECK_EQ(sameSetting(a, b, key), 1);
    }

    // Config に写す: 68030 のときは clock を使わない、060turbo のローカルメモリの既定は 128MB
    Settings c;
    applySetting(c, "cpu", "68060");
    x68k::Config cfg;
    c.toConfig(cfg);
    if (x68k::Config::has020()) {
        CHECK_EQ(cfg.cpuHz, 50000000u);
        CHECK_EQ(cfg.localMemSize, 128u << 20);
    }
    CHECK_EQ(cfg.speed060, 100);
    CHECK_EQ(cfg.maxSpeedLimit060, 0);
    // スプライトの読み書きは、既定ではそろえない。bus_sync_sprite=on で I/O と同じ 1600ns になる (#218)
    if (x68k::Config::has020()) {
        CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_RTC].read.period, 1600);
        CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_SPRITE].write.period, 0);
        applySetting(c, "bus_sync_sprite", "on");
        c.toConfig(cfg);
        CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_SPRITE].write.period, 1600);
        CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_PCG].write.period, 1600);
        applySetting(c, "bus_sync_sprite", "off");
        c.toConfig(cfg);
        CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_SPRITE].write.period, 0);
    }
    // 古い書き方の speed060= は clock= に読み替える (50MHz の 40% は 20MHz で、下限の 25MHz にする)。Config::speed060 は
    // 100 のまま。max_speed_limit= は、上限の速さが同じになるよう limit × 100 / speed060 にする
    applySetting(c, "speed060", "40");
    applySetting(c, "max_speed_limit", "150");
    c.toConfig(cfg);
    CHECK_EQ(cfg.speed060, 100);
    if (x68k::Config::has020()) CHECK_EQ(cfg.cpuHz, 25000000u);
    CHECK_EQ(cfg.maxSpeedLimit060, 300); // 50MHz の 150% = 75MHz は、読み替えた 25MHz の 300%
    CHECK_EQ(c.usesSpeed060(), true);
    applySetting(c, "speed060", "100");
    CHECK_EQ(c.usesSpeed060(), false);
    CHECK_EQ(c.effectiveMaxSpeedLimit(), 150);
    applySetting(c, "max_speed_limit", "0");
    Settings d;
    applySetting(d, "clock", "10");
    x68k::Config cfg2;
    d.toConfig(cfg2);
    CHECK_EQ(cfg2.cpuHz, 10000000u);
    CHECK_EQ(cfg2.localMemSize, 0u);

    // clock= は CPU ごとに読む: 68060 は 25 から 196 (既定 50)、68000 は 10、16 (既定)、24。合わない値はその CPU の既定
    Settings e;
    CHECK_EQ((int)applySetting(e, "clock", "75"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "100"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "125"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "50"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "60"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "25"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "196"), (int)SettingResult::OK);
    CHECK_EQ((int)applySetting(e, "clock", "197"), (int)SettingResult::BAD_VALUE); // $0CB8 が 16 ビットの符号付きに入らない
    CHECK_EQ((int)applySetting(e, "clock", "9"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ((int)applySetting(e, "clock", "11"), (int)SettingResult::BAD_VALUE); // 10、16、24 の間は 68000 にも 68060 にもない
    CHECK_EQ((int)applySetting(e, "clock", "23"), (int)SettingResult::BAD_VALUE);
    CHECK_EQ(e.clockMHz, 196);
    CHECK_EQ(Settings::clockFor(68060, 24), 50); // 68000 のクロックは 68060 では既定の 50
    CHECK_EQ(Settings::clockFor(68060, 25), 25);
    CHECK_EQ(Settings::clockFor(68060, 61), 61);
    CHECK_EQ(Settings::clockFor(68060, 196), 196);
    CHECK_EQ(Settings::clockFor(68000, 60), 16);
    // speed060= の読み替え: clock × speed060 / 100 を四捨五入して 25 から 196 に収める
    CHECK_EQ(Settings::clockWithSpeed060(68060, 50, 120), 60);
    CHECK_EQ(Settings::clockWithSpeed060(68060, 75, 110), 83); // 82.5
    CHECK_EQ(Settings::clockWithSpeed060(68060, 16, 120), 60); // clock=16 のままなら 50MHz の 120%
    CHECK_EQ(Settings::clockWithSpeed060(68060, 100, 6400), 196);
    CHECK_EQ(Settings::clockWithSpeed060(68060, 50, 5), 25);
    CHECK_EQ(Settings::clockWithSpeed060(68060, 75, 100), 75);
    CHECK_EQ(Settings::clockWithSpeed060(68000, 16, 200), 16); // 68060 だけ
    // 範囲に収める前の値 (範囲の外ならログに出す)
    CHECK_EQ(Settings::speed060ClockUnclamped(68060, 50, 20), 10);
    CHECK_EQ(Settings::speed060ClockUnclamped(68060, 100, 400), 400);
    CHECK_EQ(Settings::speed060ClockUnclamped(68060, 50, 120), 60);
    CHECK_EQ(Settings::speed060ClockUnclamped(68060, 75, 100), 75);
    // max_speed_limit= は上限の速さ (MHz) を変えない: clock × limit / 読み替えたクロック
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 50, 200, 120), 167);  // 100MHz / 60MHz
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 50, 150, 120), 125);  // 75MHz / 60MHz
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 50, 150, 40), 300);   // 75MHz / 25MHz (下限で丸めたクロック)
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 50, 800, 600), 204);  // 400MHz / 196MHz (上限で丸めたクロック)
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 75, 200, 110), 181);  // 150MHz / 83MHz (四捨五入したクロック)
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 50, 0, 120), 0);      // 上限なしのまま
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68060, 100, 6400, 5), 6400); // 6400MHz / 25MHz は SPEED_MAX まで
    CHECK_EQ(Settings::maxSpeedLimitWithSpeed060(68000, 16, 200, 120), 200);
    CHECK_EQ(Settings::clockFor(68000, 75), 16);
    CHECK_EQ(Settings::clockFor(68000, 10), 10);
    CHECK_EQ(Settings::clockFor(68030, 10), 25);
    CHECK_EQ(Settings::clockFor(68060, 16), 50); // 既定の clock=16 のままの cpu=68060 は 50MHz
    CHECK_EQ(Settings::clockFor(68060, 75), 75);
    CHECK_EQ(Settings::clockFor(68060, 100), 100);
    CHECK_EQ(Settings::clockFor(68000, 100), 16);
    CHECK_EQ(Settings::clockFor(68030, 100), 25);
    if (x68k::Config::has020()) {
        Settings f;
        applySetting(f, "cpu", "68060");
        x68k::Config cfg3;
        f.toConfig(cfg3);
        CHECK_EQ(cfg3.cpuHz, 50000000u);
        CHECK_EQ(cfg3.busWait060, 6);
        applySetting(f, "clock", "75");
        x68k::Config cfg4;
        f.toConfig(cfg4);
        CHECK_EQ(cfg4.cpuHz, 75000000u);
        CHECK_EQ(cfg4.busWait060, 9);
        applySetting(f, "clock", "100");
        x68k::Config cfg100;
        f.toConfig(cfg100);
        CHECK_EQ(cfg100.cpuHz, 100000000u);
        CHECK_EQ(cfg100.busWait060, 12);
        // 好きな MHz (オシレータを替えたのと同じ): 60MHz の 68060。本体のバスの 1 回は 120ns のまま (7.2 サイクル)
        applySetting(f, "clock", "60");
        x68k::Config cfg60;
        f.toConfig(cfg60);
        CHECK_EQ(cfg60.cpuHz, 60000000u);
        CHECK_EQ(cfg60.busWait060, 7);
        CHECK_EQ(cfg60.busWait060Sub, 72ull * m68k::Cpu020::SUB / 10);
        CHECK_EQ(cfg60.speed060, 100);
        // 古い書き方: clock=50 と speed060=120 は clock=60 と同じ Config
        Settings g;
        applySetting(g, "cpu", "68060");
        applySetting(g, "clock", "50");
        applySetting(g, "speed060", "120");
        x68k::Config cfgOld;
        g.toConfig(cfgOld);
        CHECK_EQ(cfgOld.cpuHz, cfg60.cpuHz);
        CHECK_EQ(cfgOld.busWait060Sub, cfg60.busWait060Sub);
        CHECK_EQ(cfgOld.speed060, 100);
        CHECK_EQ(g.effectiveClockMHz(), 60);
        applySetting(f, "cpu", "68000");
        x68k::Config cfg5;
        f.toConfig(cfg5);
        CHECK_EQ(cfg5.cpuHz, 16000000u); // 75 は 68000 では使わない
    }
}

// メニューで取り出して保存すると「fd0=」を書く (ベアメタル版は空の fd0= を「ドライブを空にする」と読む)
void testEject() {
    printf("eject\n");
    const char* text = "fd0=GAME.XDF # 起動\nclock=10\n";
    ConfigText c;
    c.load(text, strlen(text));
    Settings base;
    platform::readSettings(c, base, [](const char*, const char*, SettingResult) {}, [](const char*) {});
    Settings s = base;
    s.fd[0][0] = 0;
    CHECK_EQ(platform::writeSettings(c, s, base), 1);
    CHECK_EQ(same(c, "fd0= # 起動\nclock=10\n"), 1);
    char v[8];
    CHECK_EQ(c.get("fd0", v, sizeof v), 1); // 行はある (空の値)
    CHECK_EQ(v[0], 0);
}

// keyboard=zuiki を保存し、読み直すと同じ値になる (#565)
void testKeyboardZuikiSave() {
    printf("keyboard=zuiki: save and reload\n");
    const char* text = "keyboard=auto\n";
    ConfigText c;
    c.load(text, strlen(text));
    Settings base;
    platform::readSettings(c, base, [](const char*, const char*, SettingResult) {}, [](const char*) {});
    CHECK_EQ(base.keyboard, 0);
    Settings z = base;
    z.keyboard = 4;
    CHECK_EQ(platform::writeSettings(c, z, base), 1);
    CHECK_EQ(same(c, "keyboard=zuiki\n"), 1);
    Settings again;
    platform::readSettings(c, again, [](const char*, const char*, SettingResult) {}, [](const char*) {});
    CHECK_EQ(again.keyboard, 4);
}

// bus_sync_sprite を変えて保存し、読み直すと同じ値になる (on にする場合と、off に戻す場合。#218)
void testBusSyncSpriteSave() {
    printf("bus_sync_sprite: save and reload\n");
    const auto read = [](const ConfigText& c) {
        Settings s;
        platform::readSettings(c, s, [](const char*, const char*, SettingResult) {}, [](const char*) {});
        return s;
    };
    const char* text = "cpu=68060\n";
    ConfigText c;
    c.load(text, strlen(text));
    const Settings base = read(c);
    CHECK_EQ(base.busSyncSprite, 0);
    // 変えていなければ行を足さない
    CHECK_EQ(platform::writeSettings(c, base, base), 1);
    CHECK_EQ(same(c, "cpu=68060\n"), 1);
    // off (既定) から on
    Settings on = base;
    on.busSyncSprite = 1;
    CHECK_EQ(platform::writeSettings(c, on, base), 1);
    CHECK_EQ(same(c, "cpu=68060\nbus_sync_sprite=on\n"), 1);
    const Settings reloaded = read(c);
    CHECK_EQ(reloaded.busSyncSprite, 1);
    x68k::Config cfg;
    reloaded.toConfig(cfg);
    if (x68k::Config::has020()) CHECK_EQ(cfg.busArea[x68k::Config::BUS_AREA_SPRITE].write.period, x68k::Config::BUS_SYNC_NS);
    // on から off
    Settings off = reloaded;
    off.busSyncSprite = 0;
    CHECK_EQ(platform::writeSettings(c, off, reloaded), 1);
    CHECK_EQ(same(c, "cpu=68060\nbus_sync_sprite=off\n"), 1);
    const Settings again = read(c);
    CHECK_EQ(again.busSyncSprite, 0);
    x68k::Config cfg2;
    again.toConfig(cfg2);
    if (x68k::Config::has020()) CHECK_EQ(cfg2.busArea[x68k::Config::BUS_AREA_SPRITE].write.period, 0);
}

// 前の書き方の行 (v0.1.0 の scale=、scanline=) は、保存するときに消し、読んだときの値で video_scale= と video_filter= を
// 書く (行があれば最後の行を書き換え、なければ足す)。変えた項目がなくても書き直す。crt= の行は触らない
void testLegacySave() {
    printf("legacy video settings: rewritten on save\n");
    using namespace platform;
    const auto read = [](const ConfigText& c) {
        Settings s;
        readSettings(c, s, [](const char*, const char*, SettingResult) {}, [](const char*) {});
        return s;
    };
    {
        const char* text = "clock=10\r\n  scale = off  # 1 倍\r\nscanline=on\r\nosd=on\r\n";
        ConfigText c;
        c.load(text, strlen(text));
        const Settings base = read(c);
        CHECK_EQ(base.videoFilter, CRT_SCANLINE);
        CHECK_EQ(base.videoScale, VIDEO_SCALE_OFF);
        CHECK_EQ(writeSettings(c, base, base), 1);
        CHECK_EQ(same(c, "clock=10\r\nosd=on\r\nvideo_scale=off\r\nvideo_filter=scanline\r\n"), 1);
        const Settings again = read(c);
        CHECK_EQ(again.videoFilter == base.videoFilter && again.videoScale == base.videoScale, 1);
        // 変えた値は、書いた行を書き換える
        Settings s = base;
        s.videoFilter = CRT_MASK;
        CHECK_EQ(writeSettings(c, s, again), 1);
        CHECK_EQ(same(c, "clock=10\r\nosd=on\r\nvideo_scale=off\r\nvideo_filter=mask\r\n"), 1);
    }
    {
        // scale= だけなら video_scale= だけ、scanline= だけなら video_filter= だけを書く。値が正しくない行も消す。
        // crt= の行は残す (読み替えないので、ログの知らせを見て直してもらう)
        const char* text = "scale=off\n";
        ConfigText c;
        c.load(text, strlen(text));
        const Settings base = read(c);
        CHECK_EQ(writeSettings(c, base, base), 1);
        CHECK_EQ(same(c, "video_scale=off\n"), 1);
        const char* text2 = "scanline=on\ncrt=full\nscanline=bogus\n";
        ConfigText c2;
        c2.load(text2, strlen(text2));
        const Settings base2 = read(c2);
        CHECK_EQ(migrateLegacySettings(c2, base2), 1);
        CHECK_EQ(same(c2, "crt=full\nvideo_filter=scanline\n"), 1);
        // crt= だけなら何もしない
        const char* text3 = "crt=full\n";
        ConfigText c3;
        c3.load(text3, strlen(text3));
        CHECK_EQ(migrateLegacySettings(c3, read(c3)), 0);
        CHECK_EQ(same(c3, "crt=full\n"), 1);
        // ホスト版は scale= と scanline= を読まないので、行も書き直さない
        Settings host = read(c);
        host.legacyVideo = 0;
        ConfigText c4;
        c4.load(text, strlen(text));
        CHECK_EQ(migrateLegacySettings(c4, host), 0);
        CHECK_EQ(same(c4, "scale=off\n"), 1);
    }
    {
        // いまの書き方の行があれば、そこを書き換える (あとの scanline=on が勝つので scanline だけ)
        const char* text = "video_filter=mask\nscanline=on\n";
        ConfigText c;
        c.load(text, strlen(text));
        CHECK_EQ(migrateLegacySettings(c, read(c)), 1);
        CHECK_EQ(same(c, "video_filter=scanline\n"), 1);
    }
    {
        // 前の書き方の行がなければ何も変えない
        const char* text = "video_filter=curve\n";
        ConfigText c;
        c.load(text, strlen(text));
        CHECK_EQ(migrateLegacySettings(c, read(c)), 0);
        CHECK_EQ(same(c, "video_filter=curve\n"), 1);
    }
    {
        // 1 行目が前の書き方の行でも、先頭の UTF-8 の BOM は残す (removeLines() で 1 行目を消すとき)
        const char* text = "\xef\xbb\xbf" "scale=off\r\nscanline=on\r\nclock=10\r\n";
        ConfigText c;
        c.load(text, strlen(text));
        const Settings base = read(c);
        CHECK_EQ(base.videoScale, VIDEO_SCALE_OFF);
        CHECK_EQ(base.videoFilter, CRT_SCANLINE);
        CHECK_EQ(writeSettings(c, base, base), 1);
        CHECK_EQ(same(c, "\xef\xbb\xbf" "clock=10\r\nvideo_scale=off\r\nvideo_filter=scanline\r\n"), 1);
        // 前の書き方の行しかないファイルでも、BOM の直後に続けて書く
        const char* text2 = "\xef\xbb\xbf" "scanline=on";
        ConfigText c2;
        c2.load(text2, strlen(text2));
        CHECK_EQ(migrateLegacySettings(c2, read(c2)), 1);
        CHECK_EQ(same(c2, "\xef\xbb\xbf" "video_filter=scanline\n"), 1);
    }
    {
        // removeLines() は key の行をすべて消す (注釈の行、ほかのキーは残す)
        const char* text = "# crt=full\ncrt=full\ncrtx=1\n crt = off # x\n";
        ConfigText c;
        c.load(text, strlen(text));
        CHECK_EQ(c.removeLines("crt"), 2);
        CHECK_EQ(same(c, "# crt=full\ncrtx=1\n"), 1);
    }
}

} // namespace

int main() {
    testRead();
    testWrite();
    testCrlf();
    testBom();
    testSettings();
    testEject();
    testKeyboardZuikiSave();
    testBusSyncSpriteSave();
    testLegacySave();
    return finish();
}
