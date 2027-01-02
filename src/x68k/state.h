// 実行状態の保存と復元 (ステートセーブ / ロード)。
//
// CPU (68000、68030 / 68060 と FPU)、メモリ (メイン RAM、ハイメモリ、060turbo のローカルメモリ、SRAM)、Video、
// 周辺機器 (MFP、キーボード、RTC、システムポート、IOC、FDC、OPM と ADPCM、DMAC、SCC、マウス、8255、SASI、SPC、
// つないでいれば数値演算プロセッサボード (2 枚まで)、まーきゅりーゆにっと、Neptune-X) と、Machine の時間の状態を 1 つのバイト列にする。ROM とディスクのイメージは入れない (環境が持つもの)。
// フロッピーディスクとハードディスクは、読むときに今つないでいるイメージをそのまま使う
// (保存したときのイメージの有無と大きさは入れておき、違えば転送の途中の状態を捨てる)。
//
// 形式 (数値はすべてリトルエンディアン):
//   +0   "PIX68KST" (8 バイト)
//   +8   版 (STATE_VERSION)。違う版は読まない (版 2 は、拡張ボードのない Machine にだけ読む。版 3 からあとも読む。
//        版 11 までの SASI と SPC の状態は読み飛ばす)
//   +12  ヘッダの大きさ (HEADER_SIZE)
//   +16  CPU の種類 (m68k::CpuModel の値)、+20 メイン RAM、+24 ハイメモリ、+28 ローカルメモリ (バイト)、
//   +32  CPU のクロック (Hz)、+36 IPL ROM の CRC-32、+40 内蔵 SCSI の ROM の CRC-32 (なければ 0)、
//   +44  外付け SCSI ボードの ROM の CRC-32 (ボードがなければ 0)
//   +48  中身の大きさ (64 ビット)、+56 中身の CRC-32、
//   +60  つないでいる拡張ボード (bit0 数値演算プロセッサボード、bit1 まーきゅりーゆにっと、bit2 Neptune-X、bit3 MIDI ボード、
//        bit4 2 枚目の数値演算プロセッサボード (版 16 から)、bit5 TS-6BGA、bit6 TS-6BGA が $EF0000 (版 17 から)、
//        bit7 スプライトのメモリの増設 (版 23 から)、bit8 68882 のない X68030 (版 24 から)、
//        bit9 と bit10 internal_scsi= で $FC0000-$FDFFFF の見え方を変えている (Machine::fcRuleDiffers()。既定の auto では 0。
//        版 31 まではこのビットがなく、auto と同じ見え方のときだけ読む)
//   +64  中身 (各部の状態を決まった順に並べたもの。メモリは 4KB ごとに、全部 0 なら省く)
// 機種、メモリの大きさ、クロック、ROM (IPL、内蔵 SCSI、外付け SCSI ボード)、拡張ボードのどれかが違えば読まない (Machine を作り直してから読むこと)。
//
// 読み書きは、各クラスの state(StateIO&) が保存と復元の両方を受け持つ (並べる順は 1 か所に書く)。
// 保存と復元は、Machine を動かしていない間 (フレームの切れ目など) に呼ぶ。
// ベアメタルでも使えるよう、例外、RTTI、STL、stdio は使わない。
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "x68k/scsi_disk.h"

namespace m68k {
namespace fp {
struct X;
}
} // namespace m68k

namespace x68k {

class Machine;
class Sound;
class Video;

static constexpr uint32_t STATE_VERSION = 38; // 3: 拡張ボード (+60 と、中身の最後のボードの状態) を足した
                                             // 4: SPC の、TEMP に入れるバイトの読み込みを待っているか (Spc::tempPending_)
                                             // 5: 68000 の速さを変えて動かしたときの時間の端数 (Machine::speedFrac_)
                                             // 6: 68000 のバスのウェイトと DRAM リフレッシュの端数 (Machine の TIME の最後)
                                             // 7: 並びは 6 と同じ。DMAC のアレイチェーンの BTC を、表を読んだときに減らす
                                             //    (6 まではブロックの終わりに減らしていた。Dmac::state())
                                             // 8: CD-ROM 装置の状態 (Spc の最後。x68k/cd_drive.h)
                                             // 9: 68060 の MMU が有効な間の TLB と ATC (68030 / 68060 のとき、END の前)
                                             // 10: 68060 のサイクル数の数え方の状態 (同時実行、分岐の折りたたみ、分岐キャッシュ、
                                             //     命令の取り出しの位置。68030 / 68060 のとき、9 の次)
                                             // 11: Neptune-X の送っているフレームの残りの時間と、最初の poll() の前か (Neptune の最後)
                                             // 12: SASI と SPC (SCSI) を書き直して、状態の並びが変わった (Sasi::state()、Spc::state())。
                                             //     CD-ROM 装置の状態は、装置があるときだけ入れる。版 11 までの SASI と SPC の
                                             //     状態は、SPC のレジスタだけを戻し、ほかは読み飛ばして、バスフリーから始める
                                             //     (SCSI のコマンドの途中で保存したものは読まない)
                                             // 13: ADPCM (Adpcm) を書き直して、メンバごとに書く。12 までの 32 バイトは読み捨てる
                                             // 14: SCC の RS-232C (チャネル A の送受信の時刻、外部 / 状態の割り込み、
                                             //     特殊受信条件) と、2 つのチャネルで 1 つにしたレジスタの選択のポインタ
                                             // 15: 並びは 14 と同じ。68030 / 68060 の時刻 (Cpu020::sub_) の単位が 1/800 サイクルから
                                             //     1/12800 サイクル (Cpu020::SUB) になった。14 までは読むときに 16 倍する
                                             // 16: 2 枚目の数値演算プロセッサボード ($E9E080)。+60 の bit4 と、中身の "FPU2"
                                             //     (1 枚目の "FPUB" の次。2 枚目があるときだけ)。0 枚か 1 枚なら並びは 15 と同じ
// 38: 8255 (Ppi) の、メガドライブのパッド (joy1=megadrive) が数えている 8 番ピンの回数と時刻 ("Ppi" の最後。Ppi::state())。
//     37 までを読んだら、数え始めの状態にする
// 37: ソフトウェアが排出して、入っていないように見せているドライブ (1 バイト。"FDC " の最後。Fdc::state()、#818)。36 までを
//     読んだら、ディスクは入ったままにし、残っている排出の依頼を消す
// 36: 68030 / 68060 の状態の前に、どちらのコアのステートか (1 バイト。0 前のコア、1 yac68k。#723)。1 のときの並びは
//     yac_cpu32_state.cpp。35 までと 0 は、yac68k の 68030 でも読める (キャッシュと ATC は空で始める)。1 は前のコアでは読めない
// 35: グラフィックの高速クリアで、全部を消してあるか (1 バイト) と、今のラスタで消す範囲 (8 バイト) を、"VID" の残りの垂直表示期間の数の
//     次に足した (Video::state())。34 までは始まりで全部を消していたので、実行中のものを読んだら「消してある」にし、もう消さずに
//     終わりを待つ
// 34: 33 に、32 で足した空の SRAM の初期化の進み具合を合わせたもの (stateHasSramInit())
// 33: 並びは 31 と同じ。+60 の bit9 と bit10 (internal_scsi=) を書くようになったので、書いていない 31 までと見分けるために上げた
// 32: 空の SRAM の初期化の進み具合 (1 バイト。0 から 2。Machine::SramInit)。SRAM の次の 12 バイトの先頭に入れ、残りは 0 (Machine::state())。
//     これのない版 (31 までと 33) を読むときは SRAM の識別子から決める。31 と別に作った版で、30 にこれだけを足したもの。
//     31 の CD-ROM 装置の分は入っていない (stateHasCdAudioPage())
// 31: CD-ROM 装置のオーディオ制御ページ (SOTC、チャネル選択、音量)、PLAY AUDIO で指定された終わり、BUS DEVICE RESET を
//     まだ知らせていないこと、MODE SELECT のパラメータをどこまで読んだか ("CD  " の最後の 35 バイト。CdDrive::state())。30 までを読んだら、ページは既定の値 (出力 0 はチャネル 0、出力 1 はチャネル 1、音量は最大、SOTC = 0)
//     にする。CD-ROM 装置がなければ並びは 30 と同じ。公開リポジトリの PR #23 のビルドは、別の並びを版 29 として書いていた
//     (そのステートは、CD-ROM 装置をつないでいると中身の長さが合わないので読めない)
// 30: 数値演算プロセッサボードを yac68k の MC68881 (m68k::Mc68881) に替えた。"6881" の中身が Mc68881State のメンバを順に並べた
//     ものになった (203 バイト。FpuBoard::state())。29 までは 378 バイトの前の並びを読み、手順の途中でも続きから動く。引き継げ
//     ないのは次の 4 つ (結果は docs/expansion.md): FSAVE / FRESTORE の BUSY のフレームの途中 (その命令を捨てる)、読んでいない
//     応答 $4900 ($0900 になり、FPIAR は前の命令のまま)、命令アドレスの上位の語だけを書いた所 (前の値の上位のまま)、語の
//     上位バイトだけを受け渡した所 (その語の最初に戻る)。29 までの版で書くときは、手順の途中でも待機の形で書く
// 29: 並びは 28 と同じ。68000 が STOP で止まっているときの、命令の先読みの 2 語 (IRD と IRC) が、STOP の次の 2 語から STOP の
//     命令の 2 語になった (yac68k 1.0.0)。28 までを読むときは STOP の命令に直す (state.cpp の stateCpu68000())
// 28: 空の SRAM で起動したときに使う状態が 10 バイト増えた ("MEM " の sram_ のあとの 2 バイトの次)
// 27: SASI ポートにつないだ SCSI のハードディスク ("SASI" の stage の次に、選ばれた ID が SCSI か (1 バイト)。
//     コマンドは 12 バイト、SASI の 4 バイトのセンスデータの次に SCSI の ID ごとのセンスデータ、バッファは scsi::MODE_SENSE_MAX
//     バイトになった。Sasi::state())。26 までは 6 バイトと 16 バイトを
//     読み、SASI のコントローラとして戻す
// 26: 8255 (Ppi) のサイバースティックの転送の状態 ("Ppi" の 4 バイトの次。Ppi::state())。25 までを読んだら、
//     転送していない状態にする (速さは電源を入れた直後の値)
// 25: FDC のディスクの出し入れの割り込みと、使う人が入れ替えたディスクを入っていないように見せている残りのラスタ数
//     ("FDC " の最後。Fdc::state())。24 までを読んだら、どちらも 0 にする
// 24: 68030 の MMU のアドレス変換。ATC の 22 項目 ("03AT"。Cpu020::stateMmu030()) と、+60 の bit8 (68882 のない X68030)。
//     23 までの 68030 のステートは、MMU のレジスタを持つだけで変換をしなかったので、読んだあとも PMOVE で TC、TT0、TT1 を
//     書くまでは変換しない (Cpu020::legacyMmu030_)
// 23: スプライトのメモリの増設 (Video::setSpriteRam())。+60 の bit7 と、増設しているときだけ Video の最後に拡張側の SRAM 32KB。
//     増設していなければ並びは 22 と同じ (拡張側は全部 $FF で、ステートには入れない)
// 22: 並びは 21 と同じ。システムポートのコントラストを画面に反映する (Video には SysPort の値を入れる)。21 までの 0 は、
//     電源投入時の値とみなす (SysPort::state())
// 21: まーきゅりーゆにっとの PCM を 62.5kHz に直すフィルタの履歴 ("MERC" の最後。Mercury::state())。20 までを読んだら、
//     履歴は今の出力の値で埋める
// 20: 音を出力の周波数に直すフィルタの履歴 ("SND " の最後。Sound::state())。19 までを読んだら、履歴は
//     前のサンプル (線形補間のときに持っていた値) で埋める
// 19: まーきゅりーゆにっとの YMF288 (2 個) と、その割り込みの状態 ("MERC" の PCM の 40 バイトの後ろ。Mercury::state())。
//     18 までを読んだら、YMF288 はリセットしたときの状態にする
// 18: TS-6BGA の BitBLT host 転送の途中の入力位置とDWORD FIFO。
// 17: TS-6BGA の VRAM とレジスタ、+60 の bit5 (接続) と bit6 ($EF0000)。
static constexpr uint32_t STATE_SIX_BUTTON = 38; // Ppi: メガドライブのパッドが数えている回数
static constexpr size_t STATE_SIX_BUTTON_BYTES = 2 * (8 + 1); // 版 38 で増えた大きさ (Ppi::state())
static constexpr uint32_t STATE_SOFT_EJECT = 37; // FDC: ソフトウェアが排出したドライブ
static constexpr size_t STATE_SOFT_EJECT_BYTES = 1; // 版 37 で増えた大きさ
static constexpr uint32_t STATE_CPU32_YAC = 36; // 68030 / 68060: どちらのコアのステートか
static constexpr uint32_t STATE_REWRITTEN_SCSI = 12;
static constexpr uint32_t STATE_CONTRAST = 22;
static constexpr uint32_t STATE_SPRITE_RAM = 23;
static constexpr uint32_t STATE_SASI_SCSI = 27; // Sasi: SASI ポートの SCSI のハードディスク
static constexpr uint32_t STATE_INTERNAL_SCSI = 32; // この版から、+60 の bit9 と bit10 があり、いつも合わなければ読まない
static constexpr uint32_t STATE_GRAPHIC_CLEAR = 35; // Video: 高速クリアで、全部を消してあるかと、今のラスタで消す範囲
static constexpr size_t STATE_GRAPHIC_CLEAR_BYTES = 9; // 版 35 で増えた大きさ
static constexpr uint32_t STATE_SCSI_AUTO_RULE = 33; // この版から、internal_scsi=auto の見え方の決め方が今と同じ (stateScsiViewUnknown())
static constexpr uint32_t STATE_SRAM_BOOT = 28; // Machine: 空の SRAM で起動したときに使う状態が増えた
static constexpr size_t STATE_SRAM_BOOT_BYTES = 10; // 版 28 で増えた大きさ
// 空の SRAM の初期化の進み具合 (Machine) があるか。版 33 は 32 と別に作ったので、ない
static constexpr bool stateHasSramInit(uint32_t version) { return version == 32 || version >= 34; }
static constexpr uint32_t STATE_CD_AUDIO_PAGE = 31; // CdDrive: オーディオ制御ページ、指定された終わり、リセットの通知、MODE SELECT の途中
static constexpr size_t STATE_CD_AUDIO_PAGE_BYTES = 1 + 4 + 4 + 4 + 1 + 5 + 16; // 版 31 で増えた大きさ (CD-ROM 装置があるときだけ)
// 版 32 は 31 と別に作ったので、CD-ROM 装置の分がない
static constexpr bool stateHasCdAudioPage(uint32_t version) { return version == STATE_CD_AUDIO_PAGE || version >= 33; }
static constexpr uint32_t STATE_FPU_CHIP = 30; // FpuBoard: yac68k の Mc68881State の並び
static constexpr uint32_t STATE_CPU_STOP = 29; // 68000 が STOP で止まっているときの IRD と IRC の意味
static constexpr uint32_t STATE_CYBER_STICK = 26; // Ppi: サイバースティックの転送の状態
static constexpr uint32_t STATE_DISK_SWAP = 25; // FDC: ディスクの出し入れの割り込みと、入れ替えの途中で隠しているラスタ数
static constexpr size_t STATE_DISK_SWAP_BYTES = 1 + 4 * 2; // 版 25 で増えた大きさ (Fdc::state())
static constexpr size_t STATE_CYBER_STICK_BYTES = 2 * (8 + 4 + 2 + 4); // 版 26 で増えた大きさ (Ppi::state())
// 版 27 で増えた大きさ (Sasi::state()。SCSI か、コマンドの 6 バイト、SCSI のセンスデータ、バッファの残り)
static constexpr size_t STATE_SASI_SCSI_BYTES = 1 + (12 - 6) + 8 * 4 + (scsi::MODE_SENSE_MAX - 16);
// Sasi のバッファ (scsi::MODE_SENSE_MAX バイト) はステートにそのまま入る。MODE SENSE のページを足して大きさが変わるなら、
// ステートの版を上げて、古い版を読む処理を足す
static_assert(scsi::MODE_SENSE_MAX == 88, "the SASI buffer in the state changed; bump STATE_VERSION");
static constexpr uint32_t STATE_REWRITTEN_ADPCM = 13;
static constexpr uint32_t STATE_SCC_RS232C = 14;
static constexpr uint32_t STATE_CPU020_SUB = 15;
static constexpr uint32_t STATE_FPU_BOARD2 = 16;
static constexpr uint32_t STATE_MERCURY_OPN = 19;
static constexpr uint32_t STATE_SOUND_FIR = 20;
static constexpr uint32_t STATE_MERCURY_PCM_FIR = 21;
static constexpr uint32_t STATE_MMU030 = 24;
static constexpr uint64_t STATE_CPU020_SUB_OLD = 800; // 版 14 までの Cpu020::sub_ の単位 (1/800 サイクル)
static constexpr size_t STATE_HEADER_SIZE = 64;
// 読むステートの CPU の時刻 (電源を入れてからのサイクル数) を、そのまま使う上限。これを超える時刻のステートは
// 断らずに読み、時刻を小さい値に直す (stateKeptTime())。CPU の時刻と、時刻で持っているほかの値 (ラスタの始まり、
// キーボード、マウス、MIDI ボードなど。StateIO::time()) を同じだけ戻すので、値どうしの差は変わらず、続きは同じに動く。
// 直さないと、64 ビットの上限の近くで進める先の時刻の足し算があふれる: 68030 / 68060 は CPU が進まないまま
// Machine::run() が戻らなくなり、68000 は進まずに戻る。
// 直したあとの時刻は STATE_CPU_TIME_PAST 以上で、上限の半分 + STATE_CPU_TIME_PAST より小さい。
// STATE_CPU_TIME_PAST (約 2^40 サイクル、50MHz で 6 時間ぶん) は、今より前の時刻を表すための余裕: 時刻で持っている値は、
// 今より約 2^40 サイクル以上前でなければ、差を保ったまま戻せる (それより前の値は 0 にする。どちらも「とうに過ぎた時刻」)。
// 読んだあとの時刻はいつも上限以下なので、そこから動かせる時間は、上限からあふれるまでの時間より短くならない。
// - 68000: 2^62 サイクル。16MHz で動かし続けて 9 千年ぶんで、あふれるまではその 3 倍ある。ふつうに動かして
//   届くことはなく、超えるステートは手で作らないかぎりできない
// - 68030 / 68060: 約 2^49 サイクル。中では 1/12800 サイクル (Cpu020::SUB) の単位で数えるので、64 ビットに入るのは
//   2^64 / 12800 = 1.4 x 10^15 サイクルまで。2^49 サイクルは 50MHz で動かし続けて 130 日ぶんで、そこからあふれるまでは
//   50MHz でさらに 203 日ぶんある。130 日を超えて動かし続けたステートは、読むと時刻が直る (保存はいつでもでき、読める)。
//   続けて動かしたときは、上限を超えたあとのフレームの切れ目で、同じ戻し方で時刻を戻すので、あふれない
//   (Machine::rebaseTime()。#165。前は、ステートを読まずに 50MHz で 333 日動かし続けると、あふれて止まった)。
//   版 14 までは 1/800 サイクルの単位で、上限は 2^53 サイクルだった (読むときに今の単位と上限に直す)
static constexpr uint64_t STATE_CPU_CYCLES_MAX = 1ull << 62;
// 68030 / 68060 の上限と余裕は、2^49 と 2^40 をそれぞれ 960 と 480 の倍数に切り下げた値にする。X68030 と 060turbo の本体の I/O の
// 読み書きは、CPU の時刻を 1.6 マイクロ秒 (25MHz の 40 サイクル、50MHz の 80 サイクル、75MHz の 120 サイクル、100MHz の 160 サイクル) で割った余りで待ち時間を決める
// (Config::busArea の period)。戻す量 (上限の半分の倍数 - 余裕) が 480 サイクル (40、80、120、160 の最小公倍数) の倍数なら、
// 時刻を直しても余りは変わらず、続きは同じに動く (2^48 を 480 で割った余りは 256 なので、切り下げなければ区切りの位置がずれる)。
// 100MHz を足す前 (#430 より前) は 240 サイクルだった。上限と余裕の値が少し変わっただけで、ステートの並びは変わらない
// 区切りの位置が保たれるのは、既定の 1600ns (25 / 50 / 75 / 100MHz) のように、周期が 480 サイクルの約数の場合。68060 の
// clock= が 25、30、50、60、75、100、150 以外のとき (Config::valid060MHz()) と、ほかの値を入れたとき (x68k_boot の
// --bus-sync や --bus-area) は、約数とは限らないので、時刻を戻すと位置がずれることがある
// (Machine::busSyncKeepsPhase() で分かる)
static constexpr uint64_t STATE_TIME_SHIFT_UNIT = 480;
static constexpr uint64_t STATE_CPU020_CYCLES_MAX = (1ull << 49) / (2 * STATE_TIME_SHIFT_UNIT) * (2 * STATE_TIME_SHIFT_UNIT);
static constexpr uint64_t STATE_CPU_TIME_PAST = (1ull << 40) / STATE_TIME_SHIFT_UNIT * STATE_TIME_SHIFT_UNIT;
// 時刻を戻す処理は、どれも「上限の半分の倍数 - 余裕」だけ戻す (stateKeptTime())。この 2 つが 480 の倍数であること
static_assert(STATE_CPU020_CYCLES_MAX / 2 % STATE_TIME_SHIFT_UNIT == 0 && STATE_CPU_TIME_PAST % STATE_TIME_SHIFT_UNIT == 0,
              "the time shift must keep the phase of Config::busArea");
// 読んだ時刻 t を、使う時刻に直す。limit は上限、past は今より前の時刻のための余裕 (どちらも t と同じ単位)。
// 上限以下ならそのまま。超えていれば past + (t を上限の半分で割った余り)
constexpr uint64_t stateKeptTime(uint64_t t, uint64_t limit, uint64_t past) {
    return t > limit ? past + t % (limit / 2) : t;
}

// 保存に要るバイト数 (このあと Machine を動かさずに saveState() を呼べば、この大きさになる)
size_t stateSize(Machine& m);
// ゼロページを省かない場合の上限。同じ機種・接続機器のままなら、実行中に増えない。
size_t stateSizeBound(Machine& m);
// out (cap バイト) に書く。足りなければ false
// version は試験用 (古い版の並びで書く。2 以上 STATE_VERSION 以下。版 11 までの SASI と SPC の状態は、バスフリーの形で書く)
bool saveState(Machine& m, uint8_t* out, size_t cap, size_t& written, uint32_t version = STATE_VERSION);
// data から読んで m に戻す。ヘッダ、機種、CRC、中身の並びをすべて確かめてから戻す
// (合わなければ m を変えずに false を返し、error に理由 (英語の短い文) を入れる)
bool loadState(Machine& m, const uint8_t* data, size_t size, const char*& error);
// loadState() が読めるかだけを同じように確かめる (m は変えない)
bool checkState(Machine& m, const uint8_t* data, size_t size, const char*& error);
// checkState() が真を返した data を、確かめ直さずに戻す (その間に m の機種とつないだ機器を変えないこと)
bool loadCheckedState(Machine& m, const uint8_t* data, size_t size, const char*& error);
// loadState() が真を返した直後の m と、そのとき読んだ data で、Machine::stateScsiViewUnknown() を調べる。真なら、環境が
// STATE_SCSI_VIEW_NOTE をログに出す (internal_scsi= のある環境は STATE_SCSI_VIEW_HINT も続ける)
bool stateScsiViewUnknown(const Machine& m, const uint8_t* data);
extern const char STATE_SCSI_VIEW_NOTE[];
extern const char STATE_SCSI_VIEW_HINT[];
// 音の合成の状態 (OPM、ADPCM、フィルタ) を写す。to の出力の周波数、リング、記録の設定は変えない。
// ベアメタル版で音をコア 3 の Sound で作っているとき、読んだあとに Machine の Sound からコア 3 の Sound へ、
// 保存の前にコア 3 の Sound から Machine の Sound へ写す (state.cpp の説明を参照)
void copySoundState(const Sound& from, Sound& to);
// Video の内容を写す。to の記録の先 (setJournal()) は変えない。読んだあとに、コア 2 の写しを Machine の Video と
// 同じにするのに使う
void copyVideoState(const Video& from, Video& to);

// 詰め物: メンバを丸ごと書く io()、raw()、rawChecked() (state.cpp) は、メンバの間や終わりに詰め物のバイトがある型を
// 受け付けない (static_assert)。詰め物のバイトの値は決まっていない (メモリを 0 で埋めてから作っても、GCC は
// コンストラクタの前に書いた値を捨ててよいものとして memset() を消す) ので、入れると、同じ状態を保存しても違う
// バイト列になる。詰め物のできる並びのクラスには、同じ位置に uint8_t のメンバ (pad_ など。0 で始める) を置く。
// 並びは変えない (ステートのファイルの形が変わる)。float と double を持つ型もこの検査に通らない
// 状態の読み書き。SIZE は数えるだけ、SAVE は書く、CHECK は読むが何も変えない (並びの確認)、LOAD は読んで戻す。
// SHIFT は読み書きをせず、時刻で持っている値 (time()) だけを setTimeShift() の量だけ戻す (Machine::shiftTime()。
// 値は今のものをそのまま使うので、並びの確認は CHECK と同じに通る)
class StateIO {
public:
    enum Mode { SIZE, SAVE, CHECK, LOAD, SHIFT };
    StateIO(Mode mode, uint8_t* buf, size_t cap, uint32_t version = STATE_VERSION)
        : mode_(mode), buf_(buf), cap_(cap), version_(version) {}
    Mode mode() const { return mode_; }
    // 読んでいるファイルの版 (保存するときは STATE_VERSION)。古い版にない値は、版を見て読み飛ばす
    uint32_t version() const { return version_; }
    bool saving() const { return mode_ == SAVE || mode_ == SIZE; }
    bool applying() const { return mode_ == LOAD; }
    bool ok() const { return ok_; }
    size_t pos() const { return pos_; }
    // 同じファイルを at から LOAD で読むもの。CHECK の間に、Machine の外に作ったものへ読んで、使えるかを確かめるため
    StateIO loadFrom(size_t at) const {
        StateIO s(LOAD, buf_, cap_, version_);
        s.pos_ = at;
        return s;
    }
    void countFullMemory() { fullMemory_ = true; }
    void fail() { ok_ = false; }
    // 理由を付けて読むのをやめる (loadState() のエラーの文になる。最初の理由だけを残す)
    void fail(const char* why) {
        if (ok_ && !why_) why_ = why;
        ok_ = false;
    }
    const char* why() const { return why_; }
    // CPU の時刻を上限 (STATE_CPU_CYCLES_MAX) に収めるために戻したサイクル数 (LOAD と SHIFT のときだけ。ふつうは 0)。
    // CPU の状態を読むところが決め、そのあとに読む、時刻で持っている値 (time()) を同じだけ戻す
    void setTimeShift(uint64_t cycles) { timeShift_ = cycles; }
    uint64_t timeShift() const { return timeShift_; }
    // CPU の時刻 (サイクル数) で持っている値。CPU の時刻を戻したら、同じだけ戻す (戻す量より小さければ 0)
    void time(uint64_t& v) {
        bytes(&v, sizeof v);
        if (((applying() && ok_) || mode_ == SHIFT) && timeShift_) v = v >= timeShift_ ? v - timeShift_ : 0;
    }

    // メンバの値 (n バイト)。CHECK では読み飛ばす
    void bytes(void* p, size_t n);
    // 読んだ値で並びが決まるもの (フラグ、長さ)。CHECK でも読む (p は呼んだ側の一時変数)
    void local(void* p, size_t n);
    template <class T> void io(T& v) {
        static_assert(__has_unique_object_representations(T), "io() needs a type without padding");
        bytes(&v, sizeof v);
    }
    // FPU の拡張精度の値。se と m の間の詰め物は 0 で書き、読むときは捨てる (上の「詰め物」の説明)
    void io(m68k::fp::X& v);
    template <size_t N> void io(m68k::fp::X (&v)[N]) {
        for (m68k::fp::X& x : v) io(x);
    }
    template <class T> void loc(T& v) { local(&v, sizeof v); }
    // bool。0 か 1 でなければ読まない (ほかの値を bool として読むと未定義の動作になる)。CHECK で確かめるので、
    // Machine を変える前に断る
    void io(bool& v) {
        uint8_t t = v;
        local(&t, 1);
        if (saving()) return;
        if (t > 1) fail();
        else if (applying()) v = t != 0;
    }
    // 添字や個数など、lo 以上 hi 以下でなければならない値。外れていれば読まない (CHECK で確かめる)。
    // 読んだ値を返す (CHECK ではメンバは変わらないので、続く値の範囲を決めるのに使う)
    // lo と hi の型は v から決める (引数からは推論させない)。uint32_t が unsigned long の処理系 (arm-none-eabi) では、
    // uint32_t の v に 0u や 3u を渡すと型が合わず、推論できない
    template <class T> struct SameAs {
        typedef T type;
    };
    template <class T> T range(T& v, typename SameAs<T>::type lo, typename SameAs<T>::type hi) {
        T t = v;
        local(&t, sizeof t);
        if (saving()) return t;
        if (t < lo || t > hi) fail();
        else if (applying()) v = t;
        return t;
    }
    // 列挙の値 (0 以上 count 未満)。外れていれば読まない。
    // ファイルには、いつも 32 ビットで書く。列挙の型の大きさは処理系で変わる: arm-none-eabi (Pi 2 の 32 ビット版) は
    // -fshort-enums が既定で、値が 0〜4 の列挙は 1 バイトになる。型の大きさのまま書くと、Pi 2 のステートだけ形式が
    // ずれて、64 ビット版と読み合えない (#302)。ホスト版と 64 ビット版では、型を決めていない列挙は 4 バイトなので、
    // 今までのステートと同じ形式になる
    template <class E> void en(E& v, int count) {
        static_assert(sizeof(E) <= sizeof(uint32_t), "en() writes 32 bits");
        uint32_t t = (uint32_t)v;
        local(&t, sizeof t);
        if (saving()) return;
        if (count < 0 || t >= (uint32_t)count) fail();
        else if (applying()) v = (E)t;
    }
    // ポインタも仮想関数も持たないクラスを丸ごと
    template <class T> void raw(T& v) {
        static_assert(__is_trivially_copyable(T), "raw() needs a trivially copyable type");
        static_assert(__has_unique_object_representations(T), "raw() needs a type without padding");
        bytes(&v, sizeof v);
    }
    // 区切りの印。読むときに合わなければ失敗にする (並びのずれを早く見つける)
    void tag(uint32_t t);
    // 大きなメモリ。4KB ごとに、全部 0 なら 1 バイトの印だけにする
    void memory(uint8_t* p, size_t n);

private:
    Mode mode_;
    uint8_t* buf_;
    size_t cap_;
    uint32_t version_;
    size_t pos_ = 0;
    bool ok_ = true;
    const char* why_ = nullptr;
    uint64_t timeShift_ = 0;
    bool fullMemory_ = false;
};

} // namespace x68k
