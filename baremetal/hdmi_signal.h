// Pi 5 の HDMI から、ファームウェアが選ばない大きさと周期の信号を出す部分 (hdmi_mode=)。
//
// ここには、それぞれの関数の役目と、守ることを書く。レジスタの番地と値、書く順番と、その根拠は hdmi_signal.cpp にある。
// ファームウェアの 1080p の信号を控えてから、ピクセルクロック、タイミング、AVI InfoFrame、絵を読む側の設定を書き替える。書いて試したのは
// チップの版が C1 と D0 の Pi 5 の HDMI0 と D0 の HDMI1 と、2560x1080、2880x1200、3840x1600 (50Hz と 55.46Hz) と、C1 での
// 3840x2160 (55.46Hz) だけ。ほかの版では CheckMode() が断る。
// 使う側は hdmi_mode.cpp。設定、確かめと自動の戻し、フレームバッファの用意、2 枚の使い分けはそちらで済ませてあるので、ハードウェアに
// 触るのはこのファイルの関数だけにする。
//
// Pi 5 のほかの機種では、どの関数も何もせず、「できない」と答える。
#pragma once

#include "hdmi_mode.h"

#include <circle/types.h>

namespace hdmi_signal {

// モニターが EDID で推奨しているタイミング (初めの詳細タイミング) を読む。
//   入力: port は口 (0 が HDMI0、1 が HDMI1)
//   出力: 読めたら nullptr。range はモニターが受けられる範囲。読めないなら、ログに出す短い英語の理由
//   守ること: 画面と信号を変えない。CheckMode() と同じ所で、その前に呼ばれる
const char* NativeMode(unsigned port, platform::HdmiMode& mode, platform::HdmiRange& range);

// ファームウェアが、もう mode のとおりに出しているか (platform::hdmiSameTiming())。
//   守ること: レジスタを読むだけ。NativeMode() が nullptr を返したあと、Start() の前に呼ばれる
platform::HdmiSame FirmwareShows(const platform::HdmiMode& mode);

// この口とチップの版を使えるか。
//   守ること: レジスタに触らず、画面と信号を変えない
bool PortSupported(unsigned port);

// このモードを出せるか。
//   入力: port は口 (0 が HDMI0、1 が HDMI1)、fwWidth x fwHeight はファームウェアが出している画面の大きさ、kind は hdmi_mode= の種類、
//         mode は出したいモード
//   出力: 出せるなら nullptr。出せないなら、ログに出す短い英語の理由
//   守ること: 何も変えない。Start() が断ることになる理由は、できるだけここで見つける
const char* CheckMode(unsigned port, unsigned fwWidth, unsigned fwHeight, platform::HdmiNative kind, const platform::HdmiMode& mode);

// モニターの種類を見分ける値。
//   出力: EDID の番地 8〜11 (製造元 2 バイト、型番 2 バイト) を、番地 8 を上にして並べた値。分からなければ 0
//   守ること: CheckMode() が nullptr を返したあとに呼ばれる。CheckMode() が読んだ値を返すだけで、読み直さない
u32 MonitorId();

// mode の信号を出し、frameBuffer の絵を画面いっぱいに見せる。
//   入力: frameBuffer は絵の番地 (64KB にそろえてある。1 画素 4 バイトの 0xAARRGGBB、1 行は mode.width * 4 バイト、すき間なし。
//         キャッシュしないメモリ)。CheckMode() が nullptr を返したあと、1 回だけ、コア 0 だけが動いているときに呼ばれる
//   出力: START_OK は出せた。START_KEPT は、信号を何も書く前に断った (画面はそのまま)。START_RESTORED は、新しい信号を書いたが
//         出せず、ファームウェアの信号に戻したと確かめた。START_BROKEN は出せず、ファームウェアの画面に戻せたことも確かめられない。使う側は PrepareRestart() だけを呼び、すぐ再起動する
//   守ること: 引き伸ばさず、欠けず、色が変わらない。HDMI の音も、正しい高さで途切れずに出る。
//         途中で止まっても、使う側のウォッチドッグ (約 15 秒) で再起動するので、それより長くかけない
enum StartResult { START_OK = 0, START_KEPT, START_RESTORED, START_BROKEN };
StartResult Start(const platform::HdmiMode& mode, u32 frameBuffer);
// 最後の Start() が、どこまで進んだか (ログに出す短い英語。失敗したところが分かる)
const char* LastStep();
// 出している信号の様子 (ログに出す)。レジスタを読むだけ。Start() が START_OK を返したあとに呼ぶ
struct Status {
    unsigned port = 0;                // 0 が HDMI0、1 が HDMI1
    bool packets = false, scdc = false; // InfoFrame を送っている (false なら DVI)、モニターの SCDC を使っている
    u32 pixels = 0, periodNs = 0;     // ハードウェアが数えた 1 フレームの画素の数と時間
    u32 unknown = 0;                  // 役目の分からない、映り方に関わるレジスタ (hdmi_signal.cpp の kUnknown)
    int shown = -1;                   // Shown()
};
Status GetStatus();

// HDMI の音の再生が始まったあとに 1 回だけ呼ばれる (Start() が START_OK を返していて、音が HDMI のとき)。
//   入力: sampleRate は音の周波数 (Hz)
//   守ること: 音の時計 (CTS) を、実際のピクセルクロックに合わせる。音のドライバは、再生を始めるときに、ファームウェアに聞いた
//         クロックから 1 回だけ決め、それは実際のピクセルクロックと違うので、Start() で書いても上書きされる
void SoundStarted(unsigned sampleRate);

// 再起動の直前に呼ばれる (Start() が START_OK か START_BROKEN を返したあと。START_KEPT か START_RESTORED のあとに呼ばれたら何もしない)。
//   守ること: 再起動したあと、ファームウェアの画面がモニターに映る。2 回呼ばれてもよい
void PrepareRestart();

// Start() で出した信号と画面が、まだそのままか。
//   出力: ケーブルの抜き差しなどで、ほかのもの (ファームウェアなど) に変えられていたら false。
//         一度 false を返したら、表示が元の値に戻って見えても、次の Start() まで、どのコアにも false を返す
//   守ること: 主ループから毎回と、描く役のコアが切り替えを頼む直前に呼ばれる。どのコアからも、同時にも呼ばれる。待たずに数 us で戻る
bool StillOurs();

// モニターのスクランブルの設定が消えていないかを見て、消えていたら書き直す (340MHz を超えるモードだけ。scdc_watch.h)。
//   出力: 消えているのを見つけたら LINK_LOST、書き直した値を読み直せたら LINK_RESTORED、ほかは LINK_SAME
//   守ること: 主ループ (コア 0) から毎回呼ばれるので、待たずに数 us で戻る。StillOurs() が false になったら呼ばない
enum LinkEvent { LINK_SAME = 0, LINK_LOST, LINK_RESTORED };
LinkEvent PollLink();

// PollLink() の途中の通信を片付け、見張りを終える。
//   守ること: コア 0 から、待たずに数 us で戻る。画面と信号の設定は変えない。通信していないときと、2 回目は何もしない。
//         StillOurs() が false になったあとか、true のまま使う側が見張りをやめると決めたときに、1 回呼ばれる。
//         そのあと PollLink() は呼ばれず、PrepareRestart() はあとで呼ばれうる
void StopLink();

// 2 枚のフレームバッファを切り替えて見せる用意をする。
//   入力: 0 番は Start() に渡したもの、1 番は second (大きさと形は同じ)。X68000 とほかのコアを動かす前に 1 回だけ呼ばれる
//   出力: FLIP_READY は 2 枚を使える (0 番を見せている)。FLIP_ONE は 2 枚は使えないが、0 番を見せていると確かめた。
//         FLIP_BROKEN は 0 番を見せていると確かめられない (使う側は再起動する)
//   守ること: 切り替えが画面の途中でなく、フレームの切れ目で効くことを、その場で確かめてから FLIP_READY を返す
enum FlipResult { FLIP_READY = 0, FLIP_ONE, FLIP_BROKEN };
FlipResult SetupFlip(u32 second);

// 2 枚の切り替えをやめる: 0 番に戻すように頼み、見せるものが決まるのを待つ (flip_stop.h)。
//   出力: 実際に見せている番号 (0 か 1)。そのあとは、その番号から変わらない (使う側はその 1 枚に直接書き続ける)。決まらなければ -1
//   守ること: 60ms 以内に戻る。そのあとの Show() は何もしない。SetupFlip() が FLIP_READY を返したあと、切り替えが時間内に
//         終わらなかったときに 1 回、写す役のコア (0 か 2) から呼ばれる。Show() とは重ならない。
//         表示をほかのものに変えられていたら、何も書かずに -1。待つ間に変えられたら、そのあとは何も書かずに -1
int StopFlip();

// 次のフレームの切れ目から n 番 (0 か 1) を見せるように頼む。
//   守ること: 待たずに戻る。いま見せている途中のフレームは変わらない。まだ効いていない前の頼みは、新しい頼みで置き換わる。
//         写す役のコア (0、2 のどちらか) から呼ばれる。同時に 2 つのコアからは呼ばれない
void Show(unsigned n);

// ハードウェアがいま読んでいるのは何番か。
//   出力: 0 か 1。どちらでもなければ -1
//   守ること: 頼んだものでなく、実際に読んでいるほうを答える (使う側は、もう一方に書く)
int Shown();

// 画面にいま出ている絵の行。使う側は、X68000 のフレームを HDMI のフレームに合わせるのに使う (vsync_lock=on)。
//   出力: 0 (絵のいちばん上) から mode.height - 1。絵の行を出していない間は mode.height 以上。分からなければ -1
//   守ること: 待たずに 1us ほどで戻り、何も変えない。どのコアからも、同時にも呼ばれる
int ScanLine();

// HDMI の 1 フレームの時間 (ns)。
//   出力: CTimer::GetClockTicks64() の時計で実際に測った値。分からなければ 0
//   守ること: 誤差は 20ppm まで。1 秒以内に戻る。Start() が START_OK を返したあと、X68000 を動かす前に、コア 0 から 1 回呼ばれる
u32 PeriodNs();

} // namespace hdmi_signal
