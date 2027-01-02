// pix68k.cfg の項目の表と、読んだ値を入れる Settings。ベアメタル版 (baremetal/machine_run.cpp) と
// ホスト版 (host/main.cpp の --config) と設定メニュー (platform/menu.h) が同じ表を使う。
//
// 項目を足すときは、Settings にメンバを足し、kSettingKeys に 1 行足す。値の読み方 (範囲、選択肢) は表の種類で決まる:
//   PATH   ファイル名 (文字列)
//   INT    lo..hi の整数。values があれば、その中の値だけ (-2 のあとの 2 つは範囲 (下限と上限))
//   ONOFF  on / off
//   CHOICE choices の文字列のどれか。Settings には choiceValues の同じ位置の整数を入れる
// 読んだ値を x68k::Config などに写すのは、それぞれの環境が行う (toConfig())。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/usb_device_select.h"
#include "platform/crt_preset.h"
#include "platform/six_map.h"
#include "x68k/machine.h"

namespace platform {

// sram_boot= の値 (SRAM の起動装置の上書き)。実機の SWITCH.X の BOOT= の書き方に合わせる (大文字と小文字は区別しない)
//   空、keep       変えない (device = -1)
//   std            標準の起動 ($ED0018 = $0000)。FD などで起動できなければ ROM 起動の番地 ($ED000C) を使うので、
//                  そこが外付け SCSI ボードを指していれば SCSI から起動する。std は $ED000C を変えない (SWITCH.X と同じ)
//   hd0 - hd15     SASI のハードディスク ($8000 - $8F00)
//   2hd0 - 2hd3    フロッピーディスク ($9070 - $9370)
//   scsi0 - scsi6  SCSI の ID。ROM 起動 ($A000) で、番地は外付け SCSI ボード (scsiEx) があれば $EA0020 + ID x 4、
//                  なければ内蔵 SCSI の $FC0000 + ID x 4
//   rom$XXXXXX     ROM の XXXXXX 番地から起動 ($A000、番地は $ED000C)
//   ram$XXXXXX     SRAM の XXXXXX 番地から起動 ($B000、番地は $ED0010)
// SWITCH.X が書く値は、実際に動かして SRAM を読んで確かめた。番地は 16 進で 24 ビットまでの偶数。読めなければ false。
// scsiId を渡せば、scsiN の N を入れる (scsiN でなければ -1)
inline bool parseSramBoot(const char* s, bool scsiEx, int32_t& device, uint32_t& address, int* scsiId = nullptr) {
    device = -1;
    address = 0;
    if (scsiId) *scsiId = -1;
    if (*s == 0) return true;
    char v[16]; // 小文字にした値
    size_t len = 0;
    for (; s[len]; len++) {
        if (len + 1 >= sizeof v) return false;
        v[len] = s[len] >= 'A' && s[len] <= 'Z' ? (char)(s[len] + 0x20) : s[len];
    }
    v[len] = 0;
    if (strcmp(v, "keep") == 0) return true;
    if (strcmp(v, "std") == 0) {
        device = 0;
        return true;
    }
    // 名前のあとの 10 進の番号 (0 から max)。読めなければ -1
    auto number = [](const char* p, int max) {
        int n = 0;
        if (*p == 0) return -1;
        for (; *p; p++) {
            if (*p < '0' || *p > '9') return -1;
            n = n * 10 + (*p - '0');
            if (n > max) return -1;
        }
        return n;
    };
    if (strncmp(v, "hd", 2) == 0) {
        const int n = number(v + 2, 15);
        if (n < 0) return false;
        device = 0x8000 + n * 0x100;
        return true;
    }
    if (strncmp(v, "2hd", 3) == 0) {
        const int n = number(v + 3, 3);
        if (n < 0) return false;
        device = 0x9070 + n * 0x100;
        return true;
    }
    if (strncmp(v, "scsi", 4) == 0) {
        const int n = number(v + 4, 6);
        if (n < 0) return false;
        device = 0xa000;
        address = (scsiEx ? 0xea0020u : 0xfc0000u) + (uint32_t)n * 4;
        if (scsiId) *scsiId = n;
        return true;
    }
    const bool rom = strncmp(v, "rom$", 4) == 0;
    if ((!rom && strncmp(v, "ram$", 4) != 0) || v[4] == 0) return false;
    uint32_t a = 0;
    for (const char* p = v + 4; *p; p++) {
        int d;
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else return false;
        a = a * 16 + (uint32_t)d;
        if (a > 0xffffff) return false;
    }
    if (a & 1) return false;
    device = rom ? 0xa000 : 0xb000;
    address = a;
    return true;
}

// cpu060_wait= の値 (yac68k の 68060 のバスの時間)。estimate (推定の値。空も同じ) か none (どこも最短) か、ns の値 7 つを
// , で区切ったもの: 本体のメモリの読み、書き、ラインの 2 本目から、ローカルメモリの読み、書き、ラインの 2 本目から、VRAM
// (x68k::Config::Wait060 の順。0 から 2000)
inline bool parseCpu060Wait(const char* s, x68k::Config::Wait060& w) {
    if (*s == 0 || strcmp(s, "estimate") == 0) {
        w = x68k::Config::WAIT060_ESTIMATE;
        return true;
    }
    if (strcmp(s, "none") == 0) {
        w = x68k::Config::WAIT060_NONE;
        return true;
    }
    int v[7];
    for (int i = 0; i < 7; i++) {
        if (*s < '0' || *s > '9') return false;
        v[i] = 0;
        for (; *s >= '0' && *s <= '9'; s++) {
            v[i] = v[i] * 10 + (*s - '0');
            if (v[i] > 2000) return false;
        }
        if (*s != (i < 6 ? ',' : 0)) return false;
        if (i < 6) s++;
    }
    w = x68k::Config::Wait060{v[0], v[1], v[2], v[3], v[4], v[5], v[6]};
    return true;
}
inline void cpu060WaitToConfig(const char* s, x68k::Config& c) { // 読めない値は estimate
    x68k::Config::Wait060 w = x68k::Config::WAIT060_ESTIMATE;
    parseCpu060Wait(s, w);
    c.setWait060(w);
}

// sram_boot= の値が scsiN か (大文字と小文字は区別しない)。scsiN は SCSI の装置から起動するので、外付け SCSI ボードも
// 内蔵 SCSI (X68030、060turbo) もない構成 (68000 で scsi_ex=off) では使えない (sramBootUsable())
inline bool sramBootIsScsi(const char* s) {
    static const char kScsi[] = "scsi";
    for (int i = 0; i < 4; i++)
        if ((s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] + 0x20) : s[i]) != kScsi[i]) return false;
    return true;
}

// sram_boot= の値を、この構成 (cpu= と scsi_ex=) で使えるか。使えないのは、SCSI のない構成での scsiN だけ。
// 設定だけで分かる範囲の判定で、SCSI の ROM が読めたかは見ない (x68k::Machine::sramBootScsiMissing() が見る)
inline bool sramBootUsable(const char* s, int cpu, bool scsiEx) {
    return !sramBootIsScsi(s) || scsiEx || cpu != 68000;
}

// sram_boot= の値を x68k::Config に写す。読めない値は書かなかったことにする (SRAM を変えない)。scsiN の番地は、電源を
// 入れたときにつながっている SCSI で x68k::Machine が決める (つながっていなければ SRAM を変えない)
inline void sramBootToConfig(const char* s, bool scsiEx, x68k::Config& c) {
    if (!parseSramBoot(s, scsiEx, c.sramBootDevice, c.sramBootAddress, &c.sramBootScsiId)) {
        c.sramBootDevice = -1;
        c.sramBootScsiId = -1;
    }
}

// joy1= / joy2= の値 (値は x68k::Ppi::Device と同じ)
enum JoyDevice {
    JOY_DIGITAL = 0,   // ふつうのジョイスティック (2 ボタン)
    JOY_CYBER = 1,     // サイバースティックのアナログモード
    JOY_CAPCOM = 2,    // カプコンの 6 ボタンのコントローラー + アダプター
    JOY_MEGADRIVE = 3, // メガドライブの 6 ボタンのパッド + 通称チェルノブアダプタ
    JOY_DEVICES = 4,
};
// ゲームパッドのボタンを、位置のとおりに 6 つのボタンとして送るポートか (docs/six-button-pad.md)
constexpr bool joySixButton(int device) { return device == JOY_CAPCOM || device == JOY_MEGADRIVE; }
// 設定メニューと起動のログに出す名前
inline const char* joyDeviceName(int device) {
    return device == JOY_CYBER ? "Cyber Stick" : device == JOY_CAPCOM ? "Capcom 6B" : device == JOY_MEGADRIVE ? "Mega Drive" : "digital";
}

struct Settings {
    static constexpr size_t PATH_SIZE = 128;
    char fd[2][PATH_SIZE] = {}; // fd0= / fd1= (空なら、ベアメタル版は /pix68k/fd<N>.{xdf,dim,d88} を探す)
    char hd0[PATH_SIZE] = {};   // hd0= (SASI ID 0)
    int clockMHz = 16;          // clock= (68000 では 10、16、24、68060 では 25 から 196。clockFor() が CPU に合わせて読む)
    int fpu030 = 1;             // fpu030= (off なら X68030 から 68882 を外す。68030 の MMU はそのまま)
    int cpu32Core = 0;          // cpu32_core= (68030 / 68060 のコア。0 prev = 前のコア、1 yac68k。#723 で比べる間だけ)
    char cpu060Wait[PATH_SIZE] = {}; // cpu060_wait= (yac68k の 68060 のバスの時間。空なら estimate。parseCpu060Wait())
    int cpu = 68000;            // cpu= (68000、68030、68060)
    int ramMB = 4;              // ram= (本体のメモリ、1..12)
    int highMemMB = 0;          // high_mem= (X68030 のハイメモリ)
    int localMemMB = -1;        // local_mem= (060turbo のローカルメモリ。-1 は書いていない: 060turbo では 128)
    int maxSpeed = 0;           // max_speed=
    int speed060 = 100;         // speed060= (古い書き方。060turbo のクロックを clock × speed060 / 100 に読み替える。effectiveClockMHz())
    int maxSpeedLimit = 0;      // max_speed_limit= (060turbo の最高速モードの上限。クロックの実機の 68060 を 100 とした %。0 は上限なし)
    int busSyncSprite = 0;      // bus_sync_sprite= (X68030 と 060turbo で、スプライトの読み書きも 1.6 マイクロ秒ごとにそろえる)
    int cutFc2Pin = 0;          // cut_fc2_pin= (FC2 ピンをカットした本体にする。CPU のアクセスにスーパーバイザ保護が働かなくなる)
    int internalScsi = 0;       // internal_scsi= (内蔵 SCSI のある機種か。auto 0、on 1、off 2。x68k::Config::InternalScsi)
    int renderCore = 1;         // render_core= (ベアメタル版だけ)
    int soundCore = 1;          // sound_core= (ベアメタル版だけ)
    int hat = -1;               // hat= (ベアメタル版だけ。-1 auto、0、1)
    int joy[2] = {0, 0};        // joy1= / joy2= (ジョイスティックのポートにつなぐもの。JoyDevice)
    char joyMap[2][PATH_SIZE] = {}; // joy1_map= / joy2_map= (6 ボタンのポートで、ゲームパッドの位置ごとに送るボタン。SixMap)
    int cyberSwap = 0;          // cyber_swap= (サイバースティックにしたポート: on なら左スティックがスティック、右スティックの上下がスロットル。platform::CYBER_SWAP)
    int cyberInvertY = 0;       // cyber_invert_y= (サイバースティックにしたポート: on ならスティックの上下を反転する。platform::CYBER_INVERT_Y)
    int cyberUsbDeadzone = 12;  // cyber_usb_deadzone= (USB の CYBER STICK のスティックの遊び。中央から振れ幅の何 % か。platform::cyberUsbAnalog())
    int padLog = 0;             // pad_log= (ベアメタル版だけ。ゲームパッドのボタンとハットの生の値が変わったらログに出す)
    int cursorNumpad = 0;       // cursor_numpad= (on なら、カーソルキーをテンキーの 8 / 2 / 4 / 6 として X68000 に送る。platform/key_remap.h)
    int joyMenuOk = 0;          // joy_menu_ok= (ホスト版だけ。ソニーのゲームパッドで、設定メニューの決定のボタン。0 circle (○)、1 cross (×))
    int keyboard = 0;           // keyboard= (ベアメタル版だけ。0 auto、1 usb、2 pi400us、3 pi400jp、4 zuiki)
    int fixSramMemsize = 1;     // sram_memsize= (1 fix、0 keep)
    char sramBoot[PATH_SIZE] = {}; // sram_boot= (SRAM の起動装置の上書き。空か keep なら変えない。parseSramBoot())
    char sram[PATH_SIZE] = {};    // sram= (SRAM の保存先のファイル。ホスト版だけ)
    char sramDir[PATH_SIZE] = {}; // sram_dir= (SRAM の保存先のディレクトリ。ファイル名は CPU ごと。ホスト版だけ)
    int scsiEx = 0;             // scsi_ex= (外付け SCSI ボード)
    char scsiExRom[PATH_SIZE] = {}; // scsi_ex_rom= (外付け SCSI ボードの ROM。空なら SCSIEXROM.DAT)
    char sc[7][PATH_SIZE] = {}; // sc0= から sc6= (SCSI のハードディスクのイメージ)
    char cd[PATH_SIZE] = {};    // cd= (CD-ROM のイメージ)
    int cdId = 6;               // cd_id= (CD-ROM をつなぐ SCSI ID)
    int fpuBoard = 0;           // fpu_board= (数値演算プロセッサボードの枚数 0..2。on は 1 枚、2 は 2 枚。cpu= に関係なくつなぐ)
    int mercury = 0;            // mercury= (まーきゅりーゆにっと)
    char mercuryRhythm[PATH_SIZE] = {}; // mercury_rhythm= (まーきゅりーゆにっとの YMF288 のリズムの WAV を置いたディレクトリ)
    int neptune = 0;            // neptune= (ネットワークボード Neptune-X)
    int stereo = 0;             // stereo= (0 off、1 sbs。立体視端子を使うソフトの左右の目の絵を、左右に並べて出す。platform/stereo_sbs.h の StereoMode、#541)
    int stereoSwap = 0;         // stereo_swap= (on なら、stereo= で出すときに左右の目を入れ替える)
    int spriteRam = 0;          // sprite_ram= (32k なら 0、64k なら 1。スプライトのメモリの増設。PCG を 512 個にする改造。x68k::Video::setSpriteRam())
    char neptuneMac[PATH_SIZE] = {};  // neptune_mac= (ボードの MAC アドレス。空なら x68k::Neptune::DEFAULT_MAC)
    char neptuneLink[PATH_SIZE] = {}; // neptune_link= (フレームの送受信の先。空なら環境の既定。parseNeptuneLink())
    char rs232c[PATH_SIZE] = {};      // rs232c= (RS-232C の相手。空か off ならつながない。parseRs232c())
    char fuk[PATH_SIZE] = {};         // fuk= (FUK を内蔵の FDC の代わりに使う。空か off なら使わない。parseFuk())
    int fukLead = 0;                  // fuk_lead= (FUK から届いた Read のデータを DMAC に渡すまでの遅れ (us)。0 なら自動 (1 フレーム + 1/8 を上限に決める)。遅れなしは指定できない (1 で代用)。x68k::Fuk::setLeadUs())
    int midi = 0;               // midi= (MIDI ボード CZ-6BM1)
    int midiOut = 0;            // midi_out= (MIDI の行き先: 0 sf2、1 uart (ベアメタル版だけ)、2 none、3 mt32、4 sc55、5 host (ホスト版だけ。ホスト OS の MIDI 出力デバイス)、6 usb (ベアメタル版の Pi 4 / Pi 5 だけ。USB MIDI の機器))
    char midiSf2[PATH_SIZE] = {}; // midi_sf2= (SoundFont のファイル。空なら鳴らさない)
    int midiVoices = 48;        // midi_voices= (SoundFont の音源の同時に鳴らすボイスの数)
    // vol_opm=、vol_adpcm=、vol_mercury=、vol_ymf288=、vol_midi=、vol_cd=、vol_master= (音源ごとの音量と全体の音量。dB で
    // -40 から 12、VOLUME_OFF (off) で無音。既定は 0。並びは x68k::Sound::Volume と同じ。#300)
    static constexpr int VOLUMES = 7, VOLUME_OFF = -128;
    int volume[VOLUMES] = {};
    char midiMt32Ctrl[PATH_SIZE] = {}; // midi_mt32_ctrl= (MT-32 / CM-32L の CONTROL の ROM)
    char midiMt32Pcm[PATH_SIZE] = {};  // midi_mt32_pcm= (MT-32 / CM-32L の PCM の ROM)
    char midiSc55[PATH_SIZE] = {};     // midi_sc55= (SC-55mkII の ROM を置いたディレクトリ)
    char midiHostPort[PATH_SIZE] = {}; // midi_host_port= (midi_out=host の出力デバイス。番号か名前の一部。空なら OS ごとの既定。host/host_midi.h)
    int midiHostDelay = 0;      // midi_host_delay= (Linux の midi_out=host で、MIDI をフレームが鳴る時刻より遅らせる ms。0-500。host/alsa_midi.h)
    int midiUart = 0;           // midi_uart= (ベアメタル版だけ。midi_out=uart で使う UART。Circle の CSerialDevice の番号)
    int midiUartFamily = 0;     // midi_uart_family= (midi_out=uart、midi_out=usb、midi_out=host の先の音源: 0 gs、1 mt32。送り直しと音の止め方を決める)
    char midiUsbDevice[PATH_SIZE] = {}; // midi_usb_device= (ベアメタル版だけ。midi_out=usb で使う機器。見つけた順の 1〜8 か
                                // USB の ID (1a86:752d)。空なら 1。usb_device_select.h)
    int midiSync = 1;           // midi_sync= (ベアメタル版だけ。midi_out=uart、usb で、MIDI を同じ所の音が出力に出る時刻まで待たせる。0 なら受けたらすぐ送る)
    int midiDelay = 0;          // midi_delay= (ベアメタル版だけ。midi_out=uart、usb で、音に合わせた時刻 (midi_sync=off なら受けた時刻) からさらに遅らせる ms。負なら早める)
    int midiUsbCable = 1;       // midi_usb_cable= (ベアメタル版だけ。midi_out=usb で使うケーブル (ポート) の番号。1 から)
    int writeBack = 1;          // write_back= (ベアメタル版だけ。X68000 が書いた内容をイメージのファイルに書き戻す)
    int bootWarn = 1;           // boot_warn= (SRAM からの起動と、FD のブートセクタの書き換えを知らせる。platform/boot_warn.h)
    char usbFddWrite[PATH_SIZE] = {}; // experimental_usb_fdd_write= (#386)。知らないキーとして警告しないためだけにあり、読まない (決めるのは platform/ufd_write_config.h)
    char writeProtect[PATH_SIZE] = {}; // write_protect= (ベアメタル版だけ。書き込み禁止にするディスク。「fd1,sc0」のように並べる)
    // ネットワークの口 (ベアメタル版だけ。baremetal/host_net.h、platform/net_config.h)
    int net = 0;                // net= (on なら TCP/IP を動かし、HTTP の口と syslog を使う)
    int wifi = 0;               // wifi= (試作。on なら有線の代わりに Wi-Fi を使う。platform/wifi_config.h、#407)
    int bluetooth = 0;          // bluetooth= (ベアメタル版だけ。on なら内蔵の Bluetooth でゲームパッドをつなぐ。#525)
    char netIp[PATH_SIZE] = {}; // net_ip= (「192.168.1.50/24」。空なら DHCP)
    char netGw[PATH_SIZE] = {}; // net_gw= (固定の IP のときのゲートウェイ)
    char netDns[PATH_SIZE] = {}; // net_dns= (固定の IP のときの DNS サーバ)
    char netName[PATH_SIZE] = {}; // net_name= (DHCP で送るホスト名。空なら pix68k)
    char netAllow[PATH_SIZE] = {}; // net_allow= (受け付ける送り元。「192.168.1.0/24,10.0.0.5」)
    char netToken[PATH_SIZE] = {}; // net_token= (書く操作に要るトークン)
    char syslog[PATH_SIZE] = {}; // syslog= (ログを送る先。「192.168.1.2」か「192.168.1.2:514」)
    int mdns = 1;               // mdns= (net=on のとき、mDNS で <net_name>.local に答え、HTTP の口を DNS-SD で出す。#421)
    int vnc = 0;                // vnc= (net=on のとき、5900 番で VNC のサーバを動かす。platform/vnc.h、#499)
    // 画面の出し方 (platform/crt_preset.h、platform/crt_effect.h)。公開版 v0.1.0 の scale= と scanline= は、
    // 読み終えてから resolveLegacySettings() がこの 2 つに読み替える
    // video_filter= (ブラウン管のように見せる効果。CRT_SCANLINE、CRT_CURVE、CRT_MASK を重ねた数。既定は効果なし)
    int videoFilter = 0;
    // arcade_crt_glow= (video_filter=arcade_crt の、広い光の強さ。ArcadeGlow)
    int arcadeGlow = ARCADE_GLOW_NORMAL;
    // video_scale= (VideoScale。off: 1 倍、integer: 整数倍、aspect: 4:3 で高さいっぱい、full: 画面全体)。
    // 既定は aspect (ベアメタル版の Pi 2 だけ integer。crt_preset.h の kDefaultVideoScale)
    int videoScale = kDefaultVideoScale;
    // scale_up= と scale_down= (Resample。ホスト版だけ。効果なしで拡大 / 縮小して出すときの補間)。既定は sharp と area
    int scaleUp = RESAMPLE_BEST, scaleDown = RESAMPLE_BEST;
    // v0.1.0 の scale= と scanline= を読み替えるか。v0.1.0 ではどちらもベアメタル版だけの項目で、ホスト版は読まなかった
    // ので、ホスト版は 0 (hostDefaultSettings()。読んでも何もせず、保存でも行を書き直さない)
    int legacyVideo = 1;
    // scale= と scanline= の生の値 (-1 は書いていない)。保存はしない (kSettingKeys にない)
    int legacyScale = -1;    // 1 auto、0 off
    int legacyScanline = -1; // 1 on、0 off
    // 行を読んだ順番 (あとの行が勝つ)。scanline= の行と video_filter= の行、scale= の行と video_scale= の行の
    // どちらがあとかを resolveLegacySettings() が比べる。video_filter= / video_scale= は、受け付けた値の行だけ数える
    int lineSeq = 0, legacyFilterSeq = 0, legacyScaleSeq = 0, videoFilterSeq = 0, videoScaleSeq = 0;
    // osd= (画面の隅にフレームの数、速さ、温度などを出す。platform/osd.h)。0 off、2 on: X68000 の画面の外の余白に
    // 入るときだけ出す (既定)、1 fps: 余白に入らなければ X68000 の画面に重ねる
    int osd = 2;
    // osd_bars= (ベアメタル版だけ。osd= が off でないとき、画面の右下に各コアとメモリの使用率のバーも出すか。
    // platform/osd_bars.h)。0 off (既定。右上の数字だけ出す)、1 on
    int osdBars = 0;
    // usb_audio= (ベアメタル版の Pi 4 / Pi 400 / Pi 5 だけ。USB DAC などをつないだら、音を HDMI などの代わりにそこに出すか。
    // baremetal/usb_audio.h)。0 off (既定)、1 on
    int usbAudio = 0;
    // vsync_lock= (ベアメタル版だけ。#494)。1 on なら、HDMI の周期が X68000 の画面モードのフレームの周期とほぼ同じとき
    // (VsyncPhaseLock::kEngagePpm 以内)、X68000 のフレームを HDMI の vsync に合わせ、フレームバッファに写すのを HVS が画面を読んでいない間にする
    // (platform/vsync_lock.h)。0 off (既定)
    int vsyncLock = 0;
    // hdmi_rate= (ベアメタル版の Pi 2〜5。#504、#503)。1 auto なら、動いている最中に HDMI の周期を X68000 の画面モードの
    // 周期 (31kHz は 55.46Hz、15kHz は 61.46Hz) に切り替える (platform/hdmi_rate.h)。0 off (既定)
    int hdmiRate = 0;
    // hdmi_mode= (ベアメタル版の Pi 5 だけ)。横に広いモニターや 4K に、ファームウェアが選ばない解像度で出す
    // (baremetal/hdmi_mode.cpp)。0 off (既定。ファームウェアのまま)、ほかは kHdmiModeChoices の番号
    int hdmiMode = 0;
    // 起動の組み合わせ (platform/boot_profile.h)
    char autotype[PATH_SIZE] = {}; // autotype= (X68000 を動かし始めて autotype_wait= 秒たったら打つ文字列。/type と同じエスケープ)
    int autotypeWait = 10;      // autotype_wait= (秒)
    int profileWait = 5;        // profile_wait= (ベアメタル版だけ。起動の組み合わせのメニューで待つ秒数。0 ならメニューを出さない)

    // cpu と clock の組み合わせから、実際に使うクロック (MHz) を決める。組み合わせが合わなければ (68060 で clock=16 など)
    // その CPU の既定 (68000 は 16、68060 は 50) にする。68030 はいつも 25
    static int clockFor(int cpu, int clockMHz) {
        if (cpu == 68030) return 25;
        if (cpu == 68060) return x68k::Config::valid060MHz(clockMHz) ? clockMHz : 50;
        return x68k::Config::valid000MHz(clockMHz) ? clockMHz : 16;
    }
    // 古い書き方の speed060= (選んだクロックの実機の 68060 を 100 とした %) を、clock= に読み替えたクロック (MHz)。
    // clock × speed060 / 100 を四捨五入して、68060 のクロックの範囲 (Config::CLOCK060_MIN から CLOCK060_MAX) に収める。
    // 68060 でないときと speed060 が 100 のときは clockFor() と同じ
    static int clockWithSpeed060(int cpu, int clockMHz, int speed060) {
        const int r = speed060ClockUnclamped(cpu, clockMHz, speed060);
        if (cpu != 68060) return r; // 68000 と 68030 は clockFor() のまま
        return r < x68k::Config::CLOCK060_MIN   ? x68k::Config::CLOCK060_MIN
               : r > x68k::Config::CLOCK060_MAX ? x68k::Config::CLOCK060_MAX
                                                : r;
    }
    // clockWithSpeed060() の、範囲に収める前の値 (clock × speed060 / 100 の四捨五入)。範囲の外なら、ログにそう出す
    // (speed060=20 は前は 10MHz 相当の軽さだったが、読み替えると下限の 25MHz になり、ホストの負荷が上がる)
    static int speed060ClockUnclamped(int cpu, int clockMHz, int speed060) {
        const int c = clockFor(cpu, clockMHz);
        if (cpu != 68060 || speed060 == 100 || speed060 <= 0) return c;
        return (int)(((long)c * speed060 + 50) / 100);
    }
    // 実際に使うクロック (MHz。speed060= を読み替えたもの)。設定メニューと toConfig() はこの値を使う
    int effectiveClockMHz() const { return clockWithSpeed060(cpu, clockMHz, speed060); }
    // speed060= を clock= に読み替えたか (読み替えたら、ログに clock= に書き直すよう出す)
    bool usesSpeed060() const { return cpu == 68060 && speed060 != 100; }
    // max_speed_limit= (クロックの実機の 68060 を 100 とした %) を、speed060= を読み替えたあとのクロックに合わせた値。
    // 上限の速さ (clock × limit / 100 MHz) が読み替える前と同じになるよう、clock × limit / 読み替えたクロック にする
    // (四捨五入して 1 から Machine::SPEED_MAX。読み替えたクロックは丸めと範囲で clock × speed060 / 100 と違うことがある。
    // 0 は上限なしのまま)
    static int maxSpeedLimitWithSpeed060(int cpu, int clockMHz, int limit, int speed060) {
        if (cpu != 68060 || speed060 == 100 || limit <= 0 || speed060 <= 0) return limit;
        const long from = clockFor(cpu, clockMHz), to = clockWithSpeed060(cpu, clockMHz, speed060);
        const long r = (from * limit + to / 2) / to;
        return r < 1 ? 1 : r > x68k::Machine::SPEED_MAX ? x68k::Machine::SPEED_MAX : (int)r;
    }
    int effectiveMaxSpeedLimit() const { return maxSpeedLimitWithSpeed060(cpu, clockMHz, maxSpeedLimit, speed060); }

    // x68k::Config に写す。cpu と clock の組み合わせが合わなければ (68030 で clock=10 など) clock は使わない。
    // speed060= はクロックに読み替えるので、Config::speed060 は既定の 100 のまま
    void toConfig(x68k::Config& c) const {
        c.setCpu(cpu);
        c.setCpu32Core((x68k::Config::Cpu32Core)cpu32Core);
        cpu060WaitToConfig(cpu060Wait, c);
        c.fpu030 = fpu030 != 0;
        c.setClockMHz(effectiveClockMHz());
        c.setBusSyncSprite(busSyncSprite != 0);
        c.setCutFc2Pin(cutFc2Pin != 0);
        c.internalScsi = (x68k::Config::InternalScsi)internalScsi;
        c.ramSize = (uint32_t)ramMB << 20;
        c.highMemSize = (uint32_t)highMemMB << 20;
        c.localMemSize = (uint32_t)(localMemMB >= 0 ? localMemMB : (cpu == 68060 ? 128 : 0)) << 20;
        c.fixSramMemorySize = fixSramMemsize != 0;
        sramBootToConfig(sramBoot, scsiEx != 0, c);
        c.speed060 = 100;
        c.maxSpeedLimit060 = effectiveMaxSpeedLimit();
    }
};

struct SettingKey {
    // FLAGS は choices の名前を , で並べて書き、choiceValues のビットを重ねた数にする (「none」か空なら 0)
    enum Kind : uint8_t { PATH, INT, ONOFF, CHOICE, FLAGS };
    const char* key;
    Kind kind;
    size_t offset; // Settings の中の位置 (PATH は char[PATH_SIZE]、ほかは int)
    int lo, hi;    // INT の範囲
    const int* values;          // INT で、使える値の並び (nullptr なら lo..hi のすべて)。-1 で終わる
    const char* const* choices; // CHOICE の文字列 (nullptr で終わる)
    const int* choiceValues;    // CHOICE の文字列に対応する値
    bool restart;  // 変えたら電源を入れ直す (エミュレータを作り直す) まで反映されない
    bool host;     // ホスト版でも使う (false ならホスト版は黙って無視する)
    int exclusive = 0; // FLAGS で、どれか 1 つだけを使うビット (2 つ以上書いたら、あとに書いたものを使う)
};

namespace settings_detail {
// 10、16、24 は cpu=68000、25 から 196 は cpu=68060 のとき (Config::CLOCK060_MIN、CLOCK060_MAX)
static const int kClockValues[] = {10, 16, 24, -2, x68k::Config::CLOCK060_MIN, x68k::Config::CLOCK060_MAX, -1};
static const int kCpuValues[] = {68000, 68030, 68060, -1};
static const char* const kHatChoices[] = {"auto", "0", "1", nullptr};
static const int kHatValues[] = {-1, 0, 1};
static const char* const kJoyChoices[] = {"digital", "cyber", "capcom", "megadrive", nullptr};
static const int kJoyValues[] = {JOY_DIGITAL, JOY_CYBER, JOY_CAPCOM, JOY_MEGADRIVE};
static const char* const kJoyMenuOkChoices[] = {"circle", "cross", nullptr};
static const int kJoyMenuOkValues[] = {0, 1};
static const char* const kKeyboardChoices[] = {"auto", "usb", "pi400us", "pi400jp", "pi400", "zuiki", nullptr};
static const int kKeyboardValues[] = {0, 1, 2, 3, 2, 4};
static const char* const kInternalScsiChoices[] = {"auto", "on", "off", nullptr};
static const int kInternalScsiValues[] = {x68k::Config::INTERNAL_SCSI_AUTO, x68k::Config::INTERNAL_SCSI_ON, x68k::Config::INTERNAL_SCSI_OFF};
static const char* const kSramChoices[] = {"fix", "keep", nullptr};
static const int kSramValues[] = {1, 0};
static const char* const kVideoScaleChoices[] = {"off", "integer", "aspect", "full", nullptr};
static const int kVideoScaleValues[] = {VIDEO_SCALE_OFF, VIDEO_SCALE_INTEGER, VIDEO_SCALE_ASPECT, VIDEO_SCALE_FULL};
static const char* const kOsdChoices[] = {"off", "on", "fps", nullptr};
static const int kOsdValues[] = {0, 2, 1};
static const char* const kHdmiRateChoices[] = {"off", "auto", nullptr};
static const int kHdmiRateValues[] = {0, 1};
static const char* const kHdmiModeChoices[] = {"off", "2560x1080", "2880x1200", "3840x1600", "3840x2160", "native", "native-55", nullptr};
static const int kHdmiModeValues[] = {0, 1, 2, 3, 4, 5, 6};
// fpu_board= は on / off のほか、2 で 2 枚目のボード ($E9E080) もつなぐ。1 と 0 も受け付ける (書くときは on / off)
static const char* const kFpuBoardChoices[] = {"off", "on", "2", "0", "1", nullptr};
static const int kFpuBoardValues[] = {0, 1, 2, 0, 1};
static const char* const kMidiOutChoices[] = {"sf2", "uart", "none", "mt32", "sc55", "host", "usb", nullptr};
static const int kMidiOutValues[] = {0, 1, 2, 3, 4, 5, 6};
// 使えるかは機種で違う (Pi 3 は 0、Pi 4 は 0 と 2-5、Pi 5 は 0-4 と 10。ベアメタル版の StartMidiUart() が確かめる)
static const int kMidiUartValues[] = {0, 1, 2, 3, 4, 5, 10, -1};
// vol_*= は dB の整数 (-40 から 12。+6 のように + を付けてもよい) か off。書くときは + を付けない
static const char* const kVolumeChoices[] = {"off", "-40", "-39", "-38", "-37", "-36", "-35", "-34", "-33", "-32", "-31", "-30", "-29", "-28", "-27", "-26", "-25", "-24", "-23", "-22", "-21", "-20", "-19", "-18", "-17", "-16", "-15", "-14", "-13", "-12", "-11", "-10", "-9", "-8", "-7", "-6", "-5", "-4", "-3", "-2", "-1", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "+1", "+2", "+3", "+4", "+5", "+6", "+7", "+8", "+9", "+10", "+11", "+12", nullptr};
static const int kVolumeValues[] = {-128, -40, -39, -38, -37, -36, -35, -34, -33, -32, -31, -30, -29, -28, -27, -26, -25, -24, -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12, -11, -10, -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
static const char* const kMidiUartFamilyChoices[] = {"gs", "mt32", nullptr};
static const int kMidiUartFamilyValues[] = {0, 1};
// stereo= は立体視端子 (3D スコープ) の絵の出し方。off (0) は今までどおり、sbs (1) は左右の目の絵を左右に並べる
// (platform/stereo_sbs.h の StereoMode)。出し方を足すときは、ここに値を足す
static const char* const kStereoChoices[] = {"off", "sbs", nullptr};
static const int kStereoValues[] = {0, 1};
// sprite_ram= はスプライトのメモリの量。32k が改造なし (0)、64k が増設した本体 (1)
static const char* const kSpriteRamChoices[] = {"32k", "64k", nullptr};
static const int kSpriteRamValues[] = {0, 1};
static const char* const kCpu32CoreChoices[] = {"prev", "yac68k", nullptr};
static const int kCpu32CoreValues[] = {(int)x68k::Config::Cpu32Core::PREV, (int)x68k::Config::Cpu32Core::YAC};
} // namespace settings_detail

#define PIX68K_OFF(m) offsetof(Settings, m)
// clang-format off
static const SettingKey kSettingKeys[] = {
    // key            kind                 offset                       lo  hi    values / choices                                                                 restart host
    {"fd0",          SettingKey::PATH,   PIX68K_OFF(fd[0]),           0, 0,   nullptr, nullptr, nullptr,                                                          false, true},
    {"fd1",          SettingKey::PATH,   PIX68K_OFF(fd[1]),           0, 0,   nullptr, nullptr, nullptr,                                                          false, true},
    {"hd0",          SettingKey::PATH,   PIX68K_OFF(hd0),             0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"clock",        SettingKey::INT,    PIX68K_OFF(clockMHz),        10, x68k::Config::CLOCK060_MAX, settings_detail::kClockValues, nullptr, nullptr,                                    true,  true},
    {"cpu",          SettingKey::INT,    PIX68K_OFF(cpu),             68000, 68060, settings_detail::kCpuValues, nullptr, nullptr,                                true,  true},
    {"ram",          SettingKey::INT,    PIX68K_OFF(ramMB),           1, 12,  nullptr, nullptr, nullptr,                                                          true,  true},
    {"high_mem",     SettingKey::INT,    PIX68K_OFF(highMemMB),       0, 16,  nullptr, nullptr, nullptr,                                                          true,  true},
    {"local_mem",    SettingKey::INT,    PIX68K_OFF(localMemMB),      0, 256, nullptr, nullptr, nullptr,                                                          true,  true},
    {"max_speed",    SettingKey::ONOFF,  PIX68K_OFF(maxSpeed),        0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"speed060",     SettingKey::INT,    PIX68K_OFF(speed060),        5, x68k::Machine::SPEED_MAX, nullptr, nullptr, nullptr,                                                         true,  true},
    {"max_speed_limit", SettingKey::INT, PIX68K_OFF(maxSpeedLimit),   0, x68k::Machine::SPEED_MAX, nullptr, nullptr, nullptr,                                                         true,  true},
    {"bus_sync_sprite", SettingKey::ONOFF, PIX68K_OFF(busSyncSprite), 0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"cut_fc2_pin",  SettingKey::ONOFF,  PIX68K_OFF(cutFc2Pin),     0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"internal_scsi", SettingKey::CHOICE, PIX68K_OFF(internalScsi),   0, 0,   nullptr, settings_detail::kInternalScsiChoices, settings_detail::kInternalScsiValues, true,  true},
    {"render_core",  SettingKey::ONOFF,  PIX68K_OFF(renderCore),      0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"sound_core",   SettingKey::ONOFF,  PIX68K_OFF(soundCore),       0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"sram_memsize", SettingKey::CHOICE, PIX68K_OFF(fixSramMemsize),  0, 0,   nullptr, settings_detail::kSramChoices, settings_detail::kSramValues,               true,  true},
    {"sram",        SettingKey::PATH,   PIX68K_OFF(sram),               0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sram_dir",    SettingKey::PATH,   PIX68K_OFF(sramDir),            0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sram_boot",    SettingKey::PATH,   PIX68K_OFF(sramBoot),        0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"hat",          SettingKey::CHOICE, PIX68K_OFF(hat),             0, 0,   nullptr, settings_detail::kHatChoices, settings_detail::kHatValues,                 true,  false},
    {"joy1",         SettingKey::CHOICE, PIX68K_OFF(joy[0]),          0, 0,   nullptr, settings_detail::kJoyChoices, settings_detail::kJoyValues,                 true,  true},
    {"joy2",         SettingKey::CHOICE, PIX68K_OFF(joy[1]),          0, 0,   nullptr, settings_detail::kJoyChoices, settings_detail::kJoyValues,                 true,  true},
    {"joy1_map",     SettingKey::PATH,   PIX68K_OFF(joyMap[0]),       0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"joy2_map",     SettingKey::PATH,   PIX68K_OFF(joyMap[1]),       0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"joy_menu_ok",  SettingKey::CHOICE, PIX68K_OFF(joyMenuOk),       0, 0,   nullptr, settings_detail::kJoyMenuOkChoices, settings_detail::kJoyMenuOkValues,   false, true},
    {"cyber_swap",   SettingKey::ONOFF,  PIX68K_OFF(cyberSwap),       0, 1,   nullptr, nullptr, nullptr,                                                          false, true},
    {"cyber_invert_y", SettingKey::ONOFF, PIX68K_OFF(cyberInvertY),   0, 1,   nullptr, nullptr, nullptr,                                                          false, true},
    {"cyber_usb_deadzone", SettingKey::INT, PIX68K_OFF(cyberUsbDeadzone), 0, 50, nullptr, nullptr, nullptr,                                                       true,  true},
    {"pad_log",      SettingKey::ONOFF,  PIX68K_OFF(padLog),          0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"keyboard",     SettingKey::CHOICE, PIX68K_OFF(keyboard),        0, 0,   nullptr, settings_detail::kKeyboardChoices, settings_detail::kKeyboardValues,       true,  false},
    {"cursor_numpad", SettingKey::ONOFF, PIX68K_OFF(cursorNumpad),    0, 1,   nullptr, nullptr, nullptr,                                                          false, true},
    {"scsi_ex",      SettingKey::ONOFF,  PIX68K_OFF(scsiEx),          0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"scsi_ex_rom",  SettingKey::PATH,   PIX68K_OFF(scsiExRom),       0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc0",          SettingKey::PATH,   PIX68K_OFF(sc[0]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc1",          SettingKey::PATH,   PIX68K_OFF(sc[1]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc2",          SettingKey::PATH,   PIX68K_OFF(sc[2]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc3",          SettingKey::PATH,   PIX68K_OFF(sc[3]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc4",          SettingKey::PATH,   PIX68K_OFF(sc[4]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc5",          SettingKey::PATH,   PIX68K_OFF(sc[5]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sc6",          SettingKey::PATH,   PIX68K_OFF(sc[6]),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"cd",           SettingKey::PATH,   PIX68K_OFF(cd),              0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"cd_id",        SettingKey::INT,    PIX68K_OFF(cdId),            0, 6,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"fpu030",       SettingKey::ONOFF,  PIX68K_OFF(fpu030),          0, 1,   nullptr, nullptr, nullptr, true, true},
    {"cpu32_core",   SettingKey::CHOICE, PIX68K_OFF(cpu32Core),       0, 0,   nullptr, settings_detail::kCpu32CoreChoices, settings_detail::kCpu32CoreValues,       true,  true},
    {"cpu060_wait",  SettingKey::PATH,   PIX68K_OFF(cpu060Wait),      0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"fpu_board",    SettingKey::CHOICE, PIX68K_OFF(fpuBoard),        0, 0,   nullptr, settings_detail::kFpuBoardChoices, settings_detail::kFpuBoardValues,       true,  true},
    {"mercury",      SettingKey::ONOFF,  PIX68K_OFF(mercury),         0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"mercury_rhythm", SettingKey::PATH, PIX68K_OFF(mercuryRhythm),   0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"neptune",      SettingKey::ONOFF,  PIX68K_OFF(neptune),         0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"neptune_mac",  SettingKey::PATH,   PIX68K_OFF(neptuneMac),      0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"neptune_link", SettingKey::PATH,   PIX68K_OFF(neptuneLink),     0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"stereo",       SettingKey::CHOICE, PIX68K_OFF(stereo),          0, 0,   nullptr, settings_detail::kStereoChoices, settings_detail::kStereoValues,       true,  true},
    {"stereo_swap",  SettingKey::ONOFF,  PIX68K_OFF(stereoSwap),      0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"sprite_ram",   SettingKey::CHOICE, PIX68K_OFF(spriteRam),       0, 0,   nullptr, settings_detail::kSpriteRamChoices, settings_detail::kSpriteRamValues, true,  true},
    {"rs232c",       SettingKey::PATH,   PIX68K_OFF(rs232c),          0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"fuk",          SettingKey::PATH,   PIX68K_OFF(fuk),             0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"fuk_lead",     SettingKey::INT,    PIX68K_OFF(fukLead),         0, 200000, nullptr, nullptr, nullptr,                                                       true,  true},
    {"midi",         SettingKey::ONOFF,  PIX68K_OFF(midi),            0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_out",     SettingKey::CHOICE, PIX68K_OFF(midiOut),         0, 0,   nullptr, settings_detail::kMidiOutChoices, settings_detail::kMidiOutValues,         true,  true},
    {"midi_sf2",     SettingKey::PATH,   PIX68K_OFF(midiSf2),         0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_voices",  SettingKey::INT,    PIX68K_OFF(midiVoices),      4, 256, nullptr, nullptr, nullptr,                                                          true,  true},
    {"vol_opm", SettingKey::CHOICE, PIX68K_OFF(volume[0]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_adpcm", SettingKey::CHOICE, PIX68K_OFF(volume[1]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_mercury", SettingKey::CHOICE, PIX68K_OFF(volume[2]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_ymf288", SettingKey::CHOICE, PIX68K_OFF(volume[3]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_midi", SettingKey::CHOICE, PIX68K_OFF(volume[4]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_cd", SettingKey::CHOICE, PIX68K_OFF(volume[5]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"vol_master", SettingKey::CHOICE, PIX68K_OFF(volume[6]), 0, 0, nullptr, settings_detail::kVolumeChoices, settings_detail::kVolumeValues, false, true},
    {"midi_mt32_ctrl", SettingKey::PATH, PIX68K_OFF(midiMt32Ctrl),    0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_mt32_pcm", SettingKey::PATH,  PIX68K_OFF(midiMt32Pcm),     0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_sc55",    SettingKey::PATH,   PIX68K_OFF(midiSc55),        0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_host_port", SettingKey::PATH, PIX68K_OFF(midiHostPort),    0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_host_delay", SettingKey::INT, PIX68K_OFF(midiHostDelay),   0, 500, nullptr, nullptr, nullptr,                                                          true,  true},
    {"midi_uart",    SettingKey::INT,    PIX68K_OFF(midiUart),        0, 10,  settings_detail::kMidiUartValues, nullptr, nullptr,                                 true,  false},
    {"midi_uart_family", SettingKey::CHOICE, PIX68K_OFF(midiUartFamily), 0, 0, nullptr, settings_detail::kMidiUartFamilyChoices, settings_detail::kMidiUartFamilyValues, true, true},
    {"midi_usb_device", SettingKey::PATH, PIX68K_OFF(midiUsbDevice),0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"midi_sync",    SettingKey::ONOFF,  PIX68K_OFF(midiSync),        0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"midi_delay", SettingKey::INT, PIX68K_OFF(midiDelay), -100, 500, nullptr, nullptr, nullptr,                                                          true,  false},
    {"midi_usb_cable", SettingKey::INT, PIX68K_OFF(midiUsbCable), 1, 16,  nullptr, nullptr, nullptr,                                                          true,  false},
    {"write_back",   SettingKey::ONOFF,  PIX68K_OFF(writeBack),       0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"boot_warn",    SettingKey::ONOFF,  PIX68K_OFF(bootWarn),        0, 1,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"experimental_usb_fdd_write", SettingKey::PATH, PIX68K_OFF(usbFddWrite), 0, 0, nullptr, nullptr, nullptr,                                                    true,  false},
    {"write_protect", SettingKey::PATH,  PIX68K_OFF(writeProtect),    0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net",          SettingKey::ONOFF,  PIX68K_OFF(net),             0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"wifi",         SettingKey::ONOFF,  PIX68K_OFF(wifi),            0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"bluetooth",    SettingKey::ONOFF,  PIX68K_OFF(bluetooth),       0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_ip",       SettingKey::PATH,   PIX68K_OFF(netIp),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_gw",       SettingKey::PATH,   PIX68K_OFF(netGw),           0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_dns",      SettingKey::PATH,   PIX68K_OFF(netDns),          0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_name",     SettingKey::PATH,   PIX68K_OFF(netName),         0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_allow",    SettingKey::PATH,   PIX68K_OFF(netAllow),        0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"net_token",    SettingKey::PATH,   PIX68K_OFF(netToken),        0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"syslog",       SettingKey::PATH,   PIX68K_OFF(syslog),          0, 0,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"mdns",         SettingKey::ONOFF,  PIX68K_OFF(mdns),            0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"vnc",          SettingKey::ONOFF,  PIX68K_OFF(vnc),             0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"video_filter", SettingKey::FLAGS,  PIX68K_OFF(videoFilter),     0, 0,   nullptr, kVideoFilterNames, kVideoFilterBits, false, true, kVideoFilterExclusive},
    {"arcade_crt_glow", SettingKey::CHOICE, PIX68K_OFF(arcadeGlow),   0, 0,   nullptr, kArcadeGlowNames, kArcadeGlowValues,                                      false, true},
    {"video_scale",  SettingKey::CHOICE, PIX68K_OFF(videoScale),      0, 0,   nullptr, settings_detail::kVideoScaleChoices, settings_detail::kVideoScaleValues,   false, true},
    {"scale_up",     SettingKey::CHOICE, PIX68K_OFF(scaleUp),         0, 0,   nullptr, kScaleUpNames,   kResampleValues,                                          false, true},
    {"scale_down",   SettingKey::CHOICE, PIX68K_OFF(scaleDown),       0, 0,   nullptr, kScaleDownNames, kResampleValues,                                          false, true},
    {"osd",          SettingKey::CHOICE, PIX68K_OFF(osd),             0, 0,   nullptr, settings_detail::kOsdChoices,   settings_detail::kOsdValues,               false, true},
    {"osd_bars",     SettingKey::ONOFF,  PIX68K_OFF(osdBars),         0, 1,   nullptr, nullptr, nullptr,                                                          false, false},
    {"usb_audio",    SettingKey::ONOFF,  PIX68K_OFF(usbAudio),        0, 1,   nullptr, nullptr, nullptr,                                                          false, false},
    {"vsync_lock",   SettingKey::ONOFF,  PIX68K_OFF(vsyncLock),       0, 1,   nullptr, nullptr, nullptr,                                                          true,  false},
    {"hdmi_rate",    SettingKey::CHOICE, PIX68K_OFF(hdmiRate),        0, 0,   nullptr, settings_detail::kHdmiRateChoices, settings_detail::kHdmiRateValues,       true,  false},
    {"hdmi_mode",    SettingKey::CHOICE, PIX68K_OFF(hdmiMode),        0, 0,   nullptr, settings_detail::kHdmiModeChoices, settings_detail::kHdmiModeValues,       true,  false},
    {"autotype",     SettingKey::PATH,   PIX68K_OFF(autotype),        0, 0,   nullptr, nullptr, nullptr,                                                          true,  true},
    {"autotype_wait", SettingKey::INT,   PIX68K_OFF(autotypeWait),    0, 600, nullptr, nullptr, nullptr,                                                          true,  true},
    {"profile_wait", SettingKey::INT,    PIX68K_OFF(profileWait),     0, 60,  nullptr, nullptr, nullptr,                                                          true,  false},
};
// clang-format on
#undef PIX68K_OFF
static constexpr int kSettingKeyCount = (int)(sizeof kSettingKeys / sizeof kSettingKeys[0]);

inline const SettingKey* findSettingKey(const char* key) {
    for (const SettingKey& k : kSettingKeys)
        if (strcmp(k.key, key) == 0) return &k;
    return nullptr;
}

inline int* settingInt(Settings& s, const SettingKey& k) { return (int*)((char*)&s + k.offset); }
inline const int* settingInt(const Settings& s, const SettingKey& k) { return (const int*)((const char*)&s + k.offset); }
inline char* settingPath(Settings& s, const SettingKey& k) { return (char*)&s + k.offset; }
inline const char* settingPath(const Settings& s, const SettingKey& k) { return (const char*)&s + k.offset; }

// 10 進の整数 (先頭に - があってもよい)。数字以外があれば false
inline bool parseDecimal(const char* s, long& out) {
    bool neg = *s == '-';
    if (neg) s++;
    if (*s == 0) return false;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 100000000) return false;
        v = v * 10 + (*s - '0');
    }
    out = neg ? -v : v;
    return true;
}

// パスの最後の / から後 (/ がなければ全体)。Circle には strrchr がない
inline const char* baseName(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/') b = p + 1;
    return b;
}

inline void copyString(char* out, size_t size, const char* s) {
    if (size == 0) return;
    size_t n = strlen(s);
    if (n >= size) n = size - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

inline void formatDecimal(long v, char* out, size_t size) {
    char tmp[24];
    int n = 0;
    unsigned long u = v < 0 ? (unsigned long)(-v) : (unsigned long)v;
    do {
        tmp[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0) tmp[n++] = '-';
    char rev[24];
    for (int i = 0; i < n; i++) rev[i] = tmp[n - 1 - i];
    rev[n] = 0;
    copyString(out, size, rev);
}

// write_protect= の値 (「fd1,sc0」のように , か空白で区切ったディスクの名前) に name があるか (大文字と小文字は区別しない)
inline bool listHas(const char* list, const char* name) {
    const size_t n = strlen(name);
    for (const char* p = list; *p;) {
        while (*p == ',' || *p == ' ') p++;
        const char* e = p;
        while (*e && *e != ',' && *e != ' ') e++;
        if ((size_t)(e - p) == n) {
            size_t i = 0;
            for (; i < n; i++) {
                char a = p[i], b = name[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) break;
            }
            if (i == n) return true;
        }
        p = e;
    }
    return false;
}

// MAC アドレス (「02:68:6b:00:00:01」の形。区切りは : か -)。読めなければ false。
// 送り元に使えないアドレス (先頭のバイトの bit0 が 1 のマルチキャスト) も false
inline bool parseMac(const char* s, uint8_t out[6]) {
    for (int i = 0; i < 6; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = *s++;
            int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return false;
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
        if (i < 5 && *s != ':' && *s != '-') return false;
        if (i < 5) s++;
    }
    return *s == 0 && !(out[0] & 1);
}

// neptune_link= の値。kind は種類、arg は : の後ろ (なければ空)
enum class NeptuneLink { DEFAULT, ETH, ECHO, LOOPBACK, PCAP, TAP, BAD };
inline NeptuneLink parseNeptuneLink(const char* s, const char*& arg) {
    static const struct {
        const char* name;
        NeptuneLink kind;
        bool hasArg;
    } kLinks[] = {{"eth", NeptuneLink::ETH, false},       {"echo", NeptuneLink::ECHO, false},
                  {"loopback", NeptuneLink::LOOPBACK, false}, {"pcap", NeptuneLink::PCAP, true},
                  {"tap", NeptuneLink::TAP, true}};
    arg = "";
    if (*s == 0) return NeptuneLink::DEFAULT;
    for (const auto& l : kLinks) {
        const size_t n = strlen(l.name);
        if (strncmp(s, l.name, n) != 0) continue;
        if (s[n] == 0 && !l.hasArg) return l.kind;
        if (s[n] == ':' && l.hasArg && s[n + 1] != 0) {
            arg = s + n + 1;
            return l.kind;
        }
    }
    return NeptuneLink::BAD;
}

// fuk= の値 (FUK。USB でつなぐ実物の FDC と FDD を、内蔵の FDC の代わりに使う。x68k/fuk.h)
//   空、off        使わない
//   on             USB につないだ FUK を探して使う (ベアメタル版は VID:PID 04D8:E6B1、ホスト版は Linux のポートの名前)
//   PORT_A,PORT_B  ホスト版で、FUK の 2 本のシリアルポートの名前を書く (ベアメタル版では on と同じ)
// a と b には、PATHS のときにポートの名前を size バイトまで入れる
enum class FukPorts { OFF, AUTO, PATHS, BAD };
inline FukPorts parseFuk(const char* s, char* a, char* b, size_t size) {
    if (size != 0) a[0] = b[0] = 0;
    if (s == nullptr || *s == 0 || strcmp(s, "off") == 0) return FukPorts::OFF;
    if (strcmp(s, "on") == 0) return FukPorts::AUTO;
    const char* comma = strchr(s, ',');
    if (comma == nullptr || comma == s || comma[1] == 0 || strchr(comma + 1, ',') != nullptr) return FukPorts::BAD;
    const size_t na = (size_t)(comma - s), nb = strlen(comma + 1);
    if (na + 1 > size || nb + 1 > size) return FukPorts::BAD;
    memcpy(a, s, na);
    a[na] = 0;
    memcpy(b, comma + 1, nb + 1);
    return FukPorts::PATHS;
}

// rs232c= の値 (RS-232C の相手)
//   空、off       つながない
//   tcp:PORT      TCP の PORT で待ち受け、つないできた 1 つの相手とやり取りする (ホスト版は 127.0.0.1、ベアメタル版は
//                 net=on の IP アドレス)
//   tcp:ADDR:PORT ホスト版で、待ち受けるアドレスを ADDR にする (0.0.0.0 ならすべて。ベアメタル版は ADDR を見ない)
// addr には ADDR (なければ空) を、addrSize バイトまで入れる
enum class Rs232cLink { OFF, TCP, BAD };
inline Rs232cLink parseRs232c(const char* s, unsigned& port, char* addr, size_t addrSize) {
    port = 0;
    if (addrSize) addr[0] = 0;
    if (*s == 0 || strcmp(s, "off") == 0) return Rs232cLink::OFF;
    if (strncmp(s, "tcp:", 4) != 0) return Rs232cLink::BAD;
    s += 4;
    const char* colon = nullptr; // 最後の : (Circle には strrchr() がない)
    for (const char* p = s; *p; p++)
        if (*p == ':') colon = p;
    const char* num = s;
    if (colon) {
        const size_t n = (size_t)(colon - s);
        if (n == 0 || n + 1 > addrSize) return Rs232cLink::BAD;
        memcpy(addr, s, n);
        addr[n] = 0;
        num = colon + 1;
    }
    if (*num == 0) return Rs232cLink::BAD;
    unsigned v = 0;
    for (; *num; num++) {
        if (*num < '0' || *num > '9') return Rs232cLink::BAD;
        v = v * 10 + (unsigned)(*num - '0');
        if (v > 65535) return Rs232cLink::BAD;
    }
    if (v == 0) return Rs232cLink::BAD;
    port = v;
    return Rs232cLink::TCP;
}

// 前の書き方のキー (公開版 v0.1.0 の scale= と scanline=。#241 で video_scale= と video_filter= にした)。読むときは
// applySetting() が生の値を持ち、読み終えたら resolveLegacySettings() が読み替える。保存するときは
// platform/settings_file.h の migrateLegacySettings() が行を書き直す。
// 公開版に出ていない crt= (#229) は読み替えず、REMOVED を返して無視する (行はそのまま残す)
inline bool isLegacySettingKey(const char* key) { return strcmp(key, "scale") == 0 || strcmp(key, "scanline") == 0; }

// 値を読んで Settings に入れる。LEGACY は前の書き方 (isLegacySettingKey()) で、読み替える。REMOVED は使えなくなった
// キー (crt=) で、無視した。IGNORED_NAME は名前を並べる値 (video_filter=) に知らない名前があり、それを飛ばして入れた
// (どれも知らせる。platform/setting_warning.h)。EXCLUSIVE_NAME は、どれか 1 つだけを使う名前 (video_filter= の枠) を
// 2 つ以上書いたので、あとのものを使った
enum class SettingResult { OK, UNKNOWN_KEY, BAD_VALUE, LEGACY, IGNORED_NAME, REMOVED, EXCLUSIVE_NAME };
inline SettingResult applyKnownSetting(Settings& s, const char* key, const char* value);
inline SettingResult applySetting(Settings& s, const char* key, const char* value) {
    // 前の書き方は、生の値を持っておき、読み終えたら resolveLegacySettings() が v0.1.0 の決まりで読み替える
    s.lineSeq++;
    if (strcmp(key, "scale") == 0 || strcmp(key, "scanline") == 0) {
        // ホスト版は v0.1.0 と同じく読まない (値を見る前に飛ばすので、scale=typo も知らせない)
        if (!s.legacyVideo) return SettingResult::OK;
        const bool isScale = strcmp(key, "scale") == 0;
        int v;
        if (strcmp(value, isScale ? "auto" : "on") == 0) v = 1;
        else if (strcmp(value, "off") == 0) v = 0;
        else return SettingResult::BAD_VALUE;
        (isScale ? s.legacyScale : s.legacyScanline) = v;
        (isScale ? s.legacyScaleSeq : s.legacyFilterSeq) = s.lineSeq;
        return SettingResult::LEGACY;
    }
    if (strcmp(key, "crt") == 0) return SettingResult::REMOVED;
    const SettingResult r = applyKnownSetting(s, key, value);
    // video_filter= / video_scale= は、受け付けた値の行だけ順番を数える (video_scale=typo で、前の scale=off を消さない)
    if (r == SettingResult::OK || r == SettingResult::IGNORED_NAME || r == SettingResult::EXCLUSIVE_NAME) {
        if (strcmp(key, "video_filter") == 0) s.videoFilterSeq = s.lineSeq;
        if (strcmp(key, "video_scale") == 0) s.videoScaleSeq = s.lineSeq;
    }
    return r;
}

// applySetting() の、kSettingKeys にあるキーを読むところ
inline SettingResult applyKnownSetting(Settings& s, const char* key, const char* value) {
    const SettingKey* k = findSettingKey(key);
    if (k == nullptr) return SettingResult::UNKNOWN_KEY;
    switch (k->kind) {
    case SettingKey::PATH: {
        char* p = settingPath(s, *k);
        size_t n = strlen(value);
        if (n >= Settings::PATH_SIZE) return SettingResult::BAD_VALUE;
        int32_t device;
        uint32_t address;
        if (strcmp(key, "sram_boot") == 0 && !parseSramBoot(value, false, device, address)) return SettingResult::BAD_VALUE;
        x68k::Config::Wait060 wait;
        if (strcmp(key, "cpu060_wait") == 0 && !parseCpu060Wait(value, wait)) return SettingResult::BAD_VALUE;
        if ((strcmp(key, "joy1_map") == 0 || strcmp(key, "joy2_map") == 0) && !SixMap::valid(value)) return SettingResult::BAD_VALUE;
        UsbDeviceSelect usb;
        if (strcmp(key, "midi_usb_device") == 0 && !parseUsbDeviceSelect(value, usb)) return SettingResult::BAD_VALUE;
        memcpy(p, value, n + 1);
        return SettingResult::OK;
    }
    case SettingKey::INT: {
        long v;
        if (!parseDecimal(value, v) || v < k->lo || v > k->hi) return SettingResult::BAD_VALUE;
        if (k->values) {
            bool ok = false;
            for (const int* p = k->values; *p != -1; p++) {
                if (*p == -2) {
                    ok = ok || (v >= p[1] && v <= p[2]);
                    p += 2;
                } else {
                    ok = ok || *p == v;
                }
            }
            if (!ok) return SettingResult::BAD_VALUE;
        }
        *settingInt(s, *k) = (int)v;
        return SettingResult::OK;
    }
    case SettingKey::ONOFF:
        if (strcmp(value, "on") == 0) *settingInt(s, *k) = 1;
        else if (strcmp(value, "off") == 0) *settingInt(s, *k) = 0;
        else return SettingResult::BAD_VALUE;
        return SettingResult::OK;
    case SettingKey::CHOICE:
        for (int i = 0; k->choices[i]; i++)
            if (strcmp(k->choices[i], value) == 0) {
                *settingInt(s, *k) = k->choiceValues[i];
                return SettingResult::OK;
            }
        return SettingResult::BAD_VALUE;
    case SettingKey::FLAGS: {
        // 「scanline,curve」のように , で並べる (前後の空白と、空の項目は無視する)。「none」は何も足さない (空なら 0)。
        // 知らない名前は飛ばして、知っている名前だけを使い、IGNORED_NAME を返す (ログで知らせる。後の版で増える名前を
        // 書いたファイルを、前の版で読んでも止めないため)。名前を増やすときは choices と choiceValues に足す
        int bits = 0;
        bool unknown = false, twice = false;
        const char* p = value;
        while (*p) {
            while (*p == ' ' || *p == '\t') p++;
            const char* e = p;
            while (*e && *e != ',') e++;
            const char* t = e;
            while (t > p && (t[-1] == ' ' || t[-1] == '\t')) t--;
            const size_t n = (size_t)(t - p);
            if (n > 0 && !(n == 4 && memcmp(p, "none", 4) == 0)) {
                int i = 0;
                while (k->choices[i] && !(strlen(k->choices[i]) == n && memcmp(k->choices[i], p, n) == 0)) i++;
                if (k->choices[i]) {
                    const int b = k->choiceValues[i];
                    if (b & k->exclusive) {
                        // どれか 1 つだけ: 前に書いたものを外す (同じ名前を 2 回書いたのは知らせない)
                        if ((bits & k->exclusive & ~b) != 0) twice = true;
                        bits &= ~k->exclusive;
                    }
                    bits |= b;
                } else {
                    unknown = true;
                }
            }
            p = *e ? e + 1 : e;
        }
        *settingInt(s, *k) = bits;
        return unknown ? SettingResult::IGNORED_NAME : twice ? SettingResult::EXCLUSIVE_NAME : SettingResult::OK;
    }
    }
    return SettingResult::BAD_VALUE;
}

// Settings の値を pix68k.cfg に書く形にする。書く値がなければ (local_mem が -1 など) false
// 公開版 v0.1.0 の scale= と scanline= を、v0.1.0 と同じ見た目になるように video_scale と video_filter に読み替える
// (読み終えたあとに呼ぶ。起動の組み合わせなら、pix68k.cfg と重ねて読んだあと)。v0.1.0 のベアメタル版の決まり:
//   scale=off は 1 倍 (off)、auto は整数倍 (integer)。scanline=on はスキャンライン (縦 2 倍以上のとき各行の最後を暗くする)
// scale= の行より video_scale= の行があと (重ねて読んだときは組み合わせのファイルの行があと) なら video_scale= が勝つ。
// scanline= と video_filter= も同じ。ホスト版 (legacyVideo が 0) は v0.1.0 と同じく何もしない
inline void resolveLegacySettings(Settings& s) {
    if (!s.legacyVideo) return;
    if (s.legacyScanline >= 0 && s.legacyFilterSeq > s.videoFilterSeq)
        s.videoFilter = s.legacyScanline ? (int)CRT_SCANLINE : (int)CRT_OFF;
    if (s.legacyScale >= 0 && s.legacyScaleSeq > s.videoScaleSeq)
        s.videoScale = s.legacyScale ? (int)VIDEO_SCALE_INTEGER : (int)VIDEO_SCALE_OFF;
}

inline bool formatSetting(const Settings& s, const SettingKey& k, char* out, size_t size) {
    switch (k.kind) {
    case SettingKey::PATH:
        copyString(out, size, settingPath(s, k));
        return true;
    case SettingKey::INT: {
        int v = *settingInt(s, k);
        if (v < k.lo || v > k.hi) return false;
        formatDecimal(v, out, size);
        return true;
    }
    case SettingKey::ONOFF:
        copyString(out, size, *settingInt(s, k) ? "on" : "off");
        return true;
    case SettingKey::CHOICE: {
        int v = *settingInt(s, k);
        for (int i = 0; k.choices[i]; i++)
            if (k.choiceValues[i] == v) {
                copyString(out, size, k.choices[i]);
                return true;
            }
        return false;
    }
    case SettingKey::FLAGS: {
        // choices の順に , でつなぐ。どれもなければ「none」
        const int v = *settingInt(s, k);
        size_t n = 0;
        if (size == 0) return false;
        out[0] = 0;
        for (int i = 0; k.choices[i]; i++) {
            if ((v & k.choiceValues[i]) == 0) continue;
            const size_t len = strlen(k.choices[i]);
            if (n + (n ? 1 : 0) + len + 1 > size) return false;
            if (n) out[n++] = ',';
            memcpy(out + n, k.choices[i], len + 1);
            n += len;
        }
        if (n == 0) copyString(out, size, "none");
        return true;
    }
    }
    return false;
}

// 2 つの Settings で key の値が同じか
inline bool sameSetting(const Settings& a, const Settings& b, const SettingKey& k) {
    if (k.kind == SettingKey::PATH) return strcmp(settingPath(a, k), settingPath(b, k)) == 0;
    return *settingInt(a, k) == *settingInt(b, k);
}
// 2 つの Settings で、どれかのキーの値が違うか
inline bool anySettingDiffers(const Settings& a, const Settings& b) {
    for (const SettingKey& k : kSettingKeys)
        if (!sameSetting(a, b, k)) return true;
    return false;
}

// キーの集まり。保存の結果を確かめられなかった (platform/file_replace.h の UNKNOWN) ときに、ファイルの値が分からないキーを
// 覚えておき、次の保存で、前に読んだ値と同じでも必ず書く (writeSettings() と writeProfileSettings() の force)
struct SettingKeySet {
    bool has[kSettingKeyCount] = {};
    bool any() const {
        for (const bool h : has)
            if (h) return true;
        return false;
    }
    // a と b で値が違うキーを足す
    void addDifferent(const Settings& a, const Settings& b) {
        for (int i = 0; i < kSettingKeyCount; i++) has[i] = has[i] || !sameSetting(a, b, kSettingKeys[i]);
    }
    void remove(const SettingKeySet& o) {
        for (int i = 0; i < kSettingKeyCount; i++) has[i] = has[i] && !o.has[i];
    }
    // 音量 (vol_*) だけ
    SettingKeySet volumes() const {
        SettingKeySet v;
        for (int i = 0; i < kSettingKeyCount; i++) v.has[i] = has[i] && strncmp(kSettingKeys[i].key, "vol_", 4) == 0;
        return v;
    }
};

} // namespace platform
