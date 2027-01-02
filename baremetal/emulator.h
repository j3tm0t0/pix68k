// ベアメタル版で X68000 を動かす部分。コア 1 が run() で X68000 を実時間で動かし、
// コア 2 が runRender() で画面を合成し、コア 3 が runSound() で音 (OPM と ADPCM) を合成する
// (render_core=off / sound_core=off なら、コア 1 がそれも行う)。
// コア 0 (画面、USB、SD カード) とは下のやり方でデータを受け渡す。
//   入力:     コア 0 (USB の割り込み) → コア 1。ロックのない 1 対 1 のリングバッファ (キー、マウス、ジョイスティック)
//   LED:      コア 1 がフレームの切れ目でキーボードの LED の状態を置き、コア 0 が USB キーボードに送る
//   合成:     コア 1 → コア 2。Video への書き込みとラスタの区切りを記録したリング (x68k/video_replay.h)。
//             コア 2 は Video の写しに記録を当てながら 1 ラスタずつ描く。リングが満杯ならコア 1 が待つ
//   音の合成: コア 1 → コア 3。OPM と ADPCM への書き込み、ADPCM の設定、進めたクロック数を記録したリング
//             (x68k/sound_replay.h)。コア 1 の Sound は CPU から見える状態 (タイマ、割り込み、BUSY、ADPCM の
//             転送の要求) だけを計算し、コア 3 の Sound が記録を当てて音を作る。リングが満杯ならコア 1 が待つ
//   画面:     コア 2 (render_core=off ならコア 1) → コア 0。3 枚のバッファを atomic な交換で回す
//             (書き手と読み手が待たない)
//   SRAM:     コア 1 がフレームの切れ目で写しを作り、コア 0 がファイルに書く
//   ディスク: コア 1 がフレームの切れ目で、X68000 が書いたチャンクを写し、コア 0 がイメージのファイルに書く
//             (platform/disk_sync.h の DiskChannel。コア 0 が頼んだときだけ写す)
//   テキスト画面のダンプ: コア 0 が頼み、コア 1 がフレームの切れ目で読んで渡す
//   一時停止: コア 0 が頼み (requestPause())、コア 1 はフレームの切れ目でコア 2 / 3 への記録を処理し終えるまで待ってから
//             止まり、止まったことを返す (paused())。止まっている間は、コア 0 が Machine を触ってよい
//             (設定メニューのディスクの入れ替え、リセット、ステートの保存と読み込み)
//   音:       コア 3 (sound_core=off ならコア 1 の Machine の Sound) → コア 0 (音のデバイスの割り込み)。
//             ロックのない 1 対 1 のリングバッファ
// コア 1 が触るのは Machine、ここのバッファと atomic な変数だけ。コア 2 が触るのは Video の写し、Renderer、
// 画面のバッファだけ。
// FatFs、ログ、USB、ヒープ (Circle の new はスピンロックを使う) はコア 0 だけが使う。
#pragma once

#include <circle/timer.h>
#include <circle/memio.h>
#include <stdint.h>

#include "single_core.h"
#include "platform/frame_handoff.h"
#include "platform/input_map.h"
#include "platform/core_work.h"
#include "platform/interval_handoff.h"
#include "platform/stereo_sbs.h"
#include "platform/touch_mouse.h"
#include "platform/vsync_lock.h"
#include "x68k/machine.h"
#include "x68k/render.h"
#include "x68k/textscreen.h"
#include "x68k/sound_replay.h"
#include "x68k/video_replay.h"

// 画面の今の行の番号を読む。lineReg は CKernel::MeasureVsync() が選んだもの (Pi 2〜4 は行の番号のレジスタの番地、
// Pi 5 は画面の口の番号 + 1)
#if RASPPI >= 5
int ScanLinePi5(unsigned port); // hdmi_rate.cpp
inline uint32_t readScanLine(uintptr_t lineReg) {
    const int line = ScanLinePi5((unsigned)lineReg - 1);
    return line < 0 ? 0 : (uint32_t)line;
}
#else
static constexpr uint32_t kScanLineMask = 0xfff;
inline uint32_t readScanLine(uintptr_t lineReg) { return read32(lineReg) & kScanLineMask; }
#endif

namespace platform {
class DiskChannel;
}

// 1 つの書き手と 1 つの読み手のための、ロックのないリングバッファ
class InputRing {
public:
    // 書き手 (コア 0)。満杯なら false (捨てる)
    bool push(uint32_t v);
    // 読み手 (コア 1)。空なら false
    bool pop(uint32_t& v);

private:
    static constexpr unsigned SIZE = 256; // 2 のべき乗
    uint32_t buf_[SIZE];
    unsigned head_ = 0; // 書き手だけが書く
    unsigned tail_ = 0; // 読み手だけが書く
};

class Emulator {
public:
    struct Frame {
        uint32_t* pixels = nullptr; // XRGB8888、1 行 framePitch() 画素
        int width = 0, height = 0;
        // 左右の目の絵を並べたフレームか (stereo=sbs。platform/stereo_sbs.h)。width は並べた幅。写す側は、表示の幅
        // いっぱいの枠に写す
        bool stereo = false;
    };
    static constexpr int PITCH = x68k::Renderer::MAX_WIDTH;
    // stereo=sbs のときの 1 行の画素数。並べた絵は、余白を入れて片目の幅の 8/3 倍 (1920x1080 の表示。512 ドットで 1366。
    // 768 ドットは 2048 になり表示の幅を超えるので、横を半分にして 1024)
    static constexpr int STEREO_PITCH = 2048;

    Emulator() {}
    ~Emulator();
    Emulator(const Emulator&) = delete;
    Emulator& operator=(const Emulator&) = delete;

    // ---- コア 0 で、コア 1 を動かす前に呼ぶ ----
    // cg は nullptr でもよい (文字が出ず、テキストのダンプもできない)。メモリが足りなければ false。
    // renderCore なら画面の合成をコア 2 で (コア 2 で runRender() を呼ぶこと)、soundCore なら音の合成を
    // コア 3 で行う (コア 3 で runSound() を呼ぶこと)。scsiRom は X68030 / 060turbo の $FC0000 からの ROM
    // (SCSI_ROM_SIZE バイト)。nullptr なら IPL ROM から作る
    bool init(const uint8_t* ipl, const uint8_t* cg, int64_t localSeconds, const x68k::Config& config = x68k::Config(),
              bool renderCore = true, bool soundCore = true, const uint8_t* scsiRom = nullptr);
    x68k::Machine& machine() { return *machine_; }
    // フレームの 1 行の画素数 (ふだんは PITCH、enableStereo() のあとは STEREO_PITCH)
    int framePitch() const { return framePitch_; }
    // フレームのバッファの番地 (platform/buffer_spread.h で、読み比べるバッファをここから離すため。#713)
    static constexpr int FRAME_COUNT = 3;
    const uint32_t* framePixels(int i) const { return frames_[i].pixels; }
    // stereo=sbs: 立体視端子を使うソフトの左右の目の絵を、1 枚のフレームに左右に並べて渡す (platform/stereo_sbs.h、#541)。
    // init() の前に呼ぶ (フレームのバッファを広く取る)。メモリが足りなければ false (並べない)
    // swap なら左右の目を入れ替える (stereo_swap=on)
    bool enableStereo(bool swap = false);
    // 左右に並べる用意ができているか。enableStereo() が true を返しても、init() で広いバッファが取れなければ false になる
    // (そのときは、ふつうの幅のバッファで動く)
    bool stereoEnabled() const { return stereo_ != nullptr; }
    // 並べた絵を出す表示の大きさと、余白の付け方 (fill なら余白なし。video_scale=full)。コア 0 が呼ぶ (起動のときと、
    // 設定メニューで video_scale= を変えたとき)。呼ぶまでと、sw か sh が 0 のときは並べない
    void setStereoDisplay(int sw, int sh, bool fill) {
        const uint32_t v = sw > 0 && sh > 0 && sw < 0x8000 && sh < 0x8000 ? (uint32_t)sw << 16 | (uint32_t)sh << 1 | (fill ? 1u : 0u) : 0u;
        __atomic_store_n(&stereoDisplay_, v, __ATOMIC_RELEASE);
    }
    // retainMain: 合成するコアが写した X68000 のフレームもコア 0 に渡す (FrameHandoff::retainSelfFrames())。第2 HDMI に
    // X68000 の画面を写す 2 画面のときだけ要る。画面を共有するとき (#476) は false (渡すとコア 0 が同じフレームを
    // もう一度フレームバッファに写し、写した fps も 2 倍に数える)
    bool initTs6bga(uint32_t base, bool retainMain = true);
    const x68k::Ts6bga* takeTs6bga() {
        const int i = tsHandoff_.take();
        return i < 0 ? nullptr : tsFrames_ + i;
    }
    // コア 0 で、X68000 を止めている間 (paused()) に呼ぶ。メニューでのリセットやステートの読み込みで TS-6BGA が変わっていれば、
    // コア 1 が動き出すのを待たずにスナップショットを渡す (止まっている間はコア 1 は渡さないので、渡す側が入れ替わるだけ。
    // 動き出すときの requestPause(false) の release で、コア 1 は更新した書き先を見る)
    void publishTs6bgaPaused() {
        // 再開を頼んだあと (pauseReq_ が 0)、コア 1 が動き出すまでの間も paused() は true なので、頼みも見る
        if (tsFrames_ == nullptr || !paused() || __atomic_load_n(&pauseReq_, __ATOMIC_ACQUIRE) == 0) return;
        x68k::Ts6bga* b = machine_->ts6bga();
        if (b == nullptr || !b->dirty()) return;
        b->snapshot(tsFrames_[tsHandoff_.writer()]);
        tsHandoff_.publish([](unsigned) {});
    }

    // ---- コア 1 ----
    // 電源を入れ、フレームごとに実時間に合わせて動かし続ける (戻らない)。
    // 合成をコア 2 / コア 3 で行う設定なら、まずそのコアが runRender() / runSound() に入るのを待つ。
    // 1 秒待っても入らなければ、コア 1 で合成する (renderCoreActive() / soundCoreActive() が false になる)
    void run();

    // ---- コア 2 ----
    // コア 1 から届く記録を処理し、画面を合成し続ける (戻らない)。合成をコア 2 で行わない設定ならすぐ戻る
    void runRender();
    // 合成をコア 2 で行っているか (コア 1 が run() で決めたあとに意味を持つ)
    bool renderCoreActive() const { return __atomic_load_n(&renderCoreActive_, __ATOMIC_ACQUIRE) != 0; }
    bool renderCoreRequested() const { return replayer_ != nullptr; }
    // コア 1 が、どちらのコアで合成するかを決め終えたか
    bool renderCoreDecided() const { return __atomic_load_n(&renderCoreGo_, __ATOMIC_ACQUIRE) != 0; }

    // ---- コア 3 ----
    // コア 1 から届く記録を処理し、音を合成し続ける (戻らない)。音の合成をコア 3 で行わない設定ならすぐ戻る
    void runSound();
    bool soundCoreActive() const { return __atomic_load_n(&soundCoreGo_, __ATOMIC_ACQUIRE) == 1; }
    // コア 1 が、音をどちらのコアで合成するかを決め終えたか
    bool soundCoreDecided() const { return __atomic_load_n(&soundCoreGo_, __ATOMIC_ACQUIRE) != 0; }
    bool soundCoreRequested() const { return soundReplayer_ != nullptr; }
    // 音を出すか (enableSound() で周波数を決めたか)。出さないなら sound_core=on でもコア 1 が計算する
    bool soundOutputEnabled() const { return soundRate_ != 0; }
    // コア 3 が wfe から起きた回数と、そのうち記録がなかった (ほかのコアへの sev で起きた) 回数
    void soundCoreWakes(uint32_t& wakes, uint32_t& empty) const {
        wakes = __atomic_load_n(&soundWakes_, __ATOMIC_RELAXED);
        empty = __atomic_load_n(&soundEmptyWakes_, __ATOMIC_RELAXED);
    }

    // コア 2 が画面の合成に、コア 3 が音の合成に使った時間 (ログ用)。which は 0 が画面、1 が音。
    // 初めて呼ぶと区間の区切りを頼んで false を返す。合成するコアが次のフレームの終わりで区切ったあとに呼ぶと、
    // 前に受け取ってからの区間 (合計の時間、フレームの数、1 フレームの最大) を返して true (platform/core_work.h)
    bool takeCoreWork(int which, platform::CoreWork& out) { return (which == 0 ? renderWork_ : soundWork_).take(out); }
    // コア 1、2、3 が仕事をした時間の、起動してからの合計 (us。画面の右下の使用率のバー。#239)。core は 1 から 3。
    // 書くのはそのコアだけで、フレームの区切りで 1 回足す。コア 1 はフレームの処理時間からコア 2 / 3 を待った時間を除き、
    // 次のフレームの時刻まで待つ時間 (wfe と空回り) は入れない。コア 2 / 3 は合成に使った時間 (takeCoreWork() と同じ)。
    // コア 0 が 1 秒ごとに読んで差を取る (takeCoreWork() は 10 秒ごとのログが区間を使うので、別に持つ)
    uint64_t coreBusyUs(int core) const {
        return core >= 1 && core <= 3 ? __atomic_load_n(&busyTotal_[core * BUSY_STRIDE], __ATOMIC_RELAXED) : 0;
    }

    // ---- コア 0 ----
    // 入力をコア 1 に送る。リングバッファが満杯なら false (呼んだ側が後で送り直す)。
    // 書き手は 1 つでなければならないので、USB の割り込みか、割り込みを止めたコア 0 から呼ぶ
    // USB HID のキーが押された / 離された
    // setDiscardInput(true) の間は送らずに捨て、true を返す (X68000 をずっと止めておくとき。キューが一杯にならないように)
    bool keyEvent(uint8_t usage, bool down) { return discard() || input_.push(EV_KEY | usage | (down ? 0x100u : 0u)); }
    // マウス: 移動量は ±2047 まで (platform::MouseTracker で切り分ける)、buttons は InputSink::MOUSE_*
    bool mouseEvent(int dx, int dy, uint8_t buttons) {
        if (discard()) return true;
        if (!input_.push(EV_MOUSE | (uint32_t)(buttons & 7) << 24 | ((uint32_t)dy & 0xfff) << 12 | ((uint32_t)dx & 0xfff)))
            return false;
        __atomic_store_n(&mouseQueued_, (uint16_t)(mouseQueued_ + 1), __ATOMIC_RELAXED);
        return true;
    }
    // マウスの様子 (VNC のサーバが 1 パケットずつ送るため。#501)。queued はコア 0 が送ったマウスのイベントの数、
    // dispatched はコア 1 が受け取った数 (どちらも下位 16 ビット)。sent は最後にイベントを受け取ったあとのパケットを
    // X68000 のマウスが送り終えたか。iocsX、iocsY は IOCS のマウスカーソルの座標 (IOCS のワーク $0ACE、$0AD0)。
    // dispatched 以降はコア 1 がフレームの終わりに書く
    void mouseFeedback(uint16_t& queued, uint16_t& dispatched, bool& sent, int16_t& iocsX, int16_t& iocsY) const {
        queued = __atomic_load_n(&mouseQueued_, __ATOMIC_RELAXED);
        const uint64_t v = __atomic_load_n(&mouseFeedback_, __ATOMIC_ACQUIRE);
        dispatched = (uint16_t)(v >> 48);
        sent = (v >> 33 & 1) != 0;
        iocsX = (int16_t)(uint16_t)(v >> 16);
        iocsY = (int16_t)(uint16_t)v;
    }
    // コア 0 が送ったマウスのイベントの数 (下位 16 ビット。割り込みを止めて読む)
    uint16_t mouseQueued() const { return __atomic_load_n(&mouseQueued_, __ATOMIC_RELAXED); }
    // その数が seq だったときまでのイベントを、全部 X68000 のマウスのパケットにしたか (送り終えていなくてもよい)。
    // mouseFeedback() の sent と違い、あとからほかのマウスのイベントが続いていても分かる
    bool mouseTaken(uint16_t seq) const { return (int16_t)(uint16_t)(__atomic_load_n(&mouseTaken_, __ATOMIC_RELAXED) - seq) >= 0; }
    // X68000 がマウスを読んでいるか (platform::MouseReading。コア 1 がフレームの終わりに書く)
    bool mouseReading() const { return __atomic_load_n(&mouseReadingNow_, __ATOMIC_RELAXED); }
    // X68000 の画面の大きさ (VNC で送る画面と同じ。合成するコアがフレームごとに書く。まだなければ 0)
    void screenSize(int& width, int& height) const {
        const uint32_t v = __atomic_load_n(&screenSize_, __ATOMIC_ACQUIRE);
        width = (int)(v >> 16);
        height = (int)(v & 0xffff);
    }
    // ジョイスティック (port は 0 か 1、bits は InputSink::JOY_*)
    // turbo は、bits のうち連射にするボタン (JOY_A から JOY_R まで。方向と Start / Select は連射にしない)。フレームごとに押す / 離すを繰り返す (dispatchAnalog())
    bool joystickEvent(int port, uint16_t bits, uint16_t turbo = 0) {
        return discard() || input_.push(EV_JOY | platform::JoyWord::pack(port, bits, turbo));
    }
    // サイバースティックにしたポートの、今の軸とボタン (USB の割り込みから。値が細かく揺れるのでリングには積まず、
    // 最新の値だけを置く。コア 1 がフレームの切れ目で Machine に渡す。軸とボタンは別々の 32 ビットで、片方だけ新しい
    // ことがあってもよい)
    // turbo は連射にするボタン (押している間。platform::cyberStickFromPad() の turbo)。コア 1 が 2 フレームごとに押す / 離す
    // 押したボタン (連射のボタンも) は、コア 1 が次のフレームの切れ目で見るまで覚えておく (analogPressed_)。フレームの
    // 間に押して離しても、1 フレームは押したことになる。forget が true なら、覚えていた分を捨てる (設定メニューを開く
    // ときなど、離したことにするとき)
    void setAnalogStick(int port, const platform::InputSink::AnalogStick& st, uint16_t turbo = 0, bool forget = false) {
        const uint32_t axes = (uint32_t)st.ch[0] | (uint32_t)st.ch[1] << 8 | (uint32_t)st.ch[2] << 16 | (uint32_t)st.ch[3] << 24;
        const uint32_t buttons = (uint32_t)st.buttons | (uint32_t)turbo << 16;
        __atomic_store_n(&analogAxes_[port & 1], axes, __ATOMIC_RELAXED);
        __atomic_store_n(&analogButtons_[port & 1], buttons, __ATOMIC_RELAXED);
        // 覚えるのは、押し始めたボタンだけ (押し続けたボタンを離したときに、1 フレーム余計に押したことにしない)
        const uint32_t rise = buttons & ~analogStored_[port & 1];
        analogStored_[port & 1] = buttons;
        if (forget) __atomic_store_n(&analogPressed_[port & 1], 0u, __ATOMIC_RELAXED);
        else if (rise) __atomic_fetch_or(&analogPressed_[port & 1], rise, __ATOMIC_RELAXED);
    }
    bool discardingInput() const { return __atomic_load_n(&discardInput_, __ATOMIC_ACQUIRE) != 0; }
    void setDiscardInput(bool on) { __atomic_store_n(&discardInput_, on ? 1u : 0u, __ATOMIC_RELEASE); }
    // X68000 のキーボードの LED (Keyboard::leds() の値)
    uint8_t leds() const { return (uint8_t)__atomic_load_n(&leds_, __ATOMIC_RELAXED); }
    // LED の明るさ (Keyboard::ledBrightness() の値。0 が最も明るい)。LED と同じ値から読む (leds() と別々に読むと、間で変わることがある)
    void leds(uint8_t& leds, uint8_t& brightness) const {
        const uint16_t v = __atomic_load_n(&leds_, __ATOMIC_RELAXED);
        leds = (uint8_t)v;
        brightness = (uint8_t)(v >> 8);
    }
    // マウス: X68000 に送ったパケットの数と、受け取った移動量の合計 (ログ用)
    void mouseStats(uint32_t& packets, int32_t& dx, int32_t& dy) const {
        packets = __atomic_load_n(&mousePackets_, __ATOMIC_RELAXED);
        dx = __atomic_load_n(&mouseDx_, __ATOMIC_RELAXED);
        dy = __atomic_load_n(&mouseDy_, __ATOMIC_RELAXED);
    }
    // 新しいフレームがあれば返す。次に呼ぶまでコア 1 はそのバッファに書かない
    const Frame* takeFrame();
    // 画面をフレームバッファに写す役を、しばらく合成するコア (コア 2、コア 2 を使わなければコア 1) に任せる。
    // コア 0 が USB の転送で長く止まる間 (装置を探す、キーボードの LED を送る) は takeFrame() を呼べず、フレームが
    // 置き換わって表示されなくなるので、その間は合成するコアが publishFrame() の中で fn(ctx, フレーム) を呼んで写す。
    // 受け渡しの順序とメモリのバリアは platform/frame_handoff.h に書いた。setPresenter() はコア 1 を起動する前に 1 回呼ぶ
    // before があれば、合成するコアが自分で写すフレームごとに、写し始める前に呼ぶ (FrameHandoff::publish()。前の絵が出るのを待つなど、
    // 画面に書かずに済むことをする。写し始めてから待つと、endComposerPresent() でコア 0 も一緒に待つことになる)
    void setPresenter(void (*fn)(void* ctx, const Frame& frame), void* ctx, void (*before)(void* ctx) = nullptr) {
        presentFn_ = fn;
        beforePresentFn_ = before;
        presentCtx_ = ctx;
    }
    // コア 0 で呼ぶ。呼んだあと endComposerPresent() が返るまで、コア 0 は takeFrame() を呼ばず、フレームバッファに書かない
    void beginComposerPresent() {
        if (presentFn_ != nullptr) handoff_.begin();
    }
    // 写す役を合成するコアに任せられる (setPresenter() で写す関数を渡した)。false なら beginComposerPresent() は
    // 何もせず、takeFrameWhileHanded() はいつも nullptr を返す (コア 0 が写す役を持ったまま。takeFrame() で受け取る)
    bool hasPresenter() const { return presentFn_ != nullptr; }
    // コア 0 で呼ぶ。写す役をコア 0 に戻す。合成するコアが写している途中なら、写し終えるまで wait(ctx) を繰り返し呼ぶ
    void endComposerPresent(void (*wait)(void* ctx), void* ctx) {
        uint64_t t0 = 0;
        handoff_.end([&] {
            if (t0 == 0) t0 = CTimer::GetClockTicks64();
            if (wait != nullptr) wait(ctx);
        });
        if (t0 == 0) return;
        const uint32_t us = (uint32_t)((CTimer::GetClockTicks64() - t0) / (CLOCKHZ / 1000000));
        handBack_.count++;
        handBack_.totalUs += us;
        if (us > handBack_.maxUs) handBack_.maxUs = us;
    }
    // endComposerPresent() で、写し終えるのをコア 0 が待った回数と時間 (コア 0 が書いて読む。ログ用)
    struct HandBack {
        uint32_t count = 0, maxUs = 0;
        uint64_t totalUs = 0;
    };
    const HandBack& handBack() const { return handBack_; }
    // コア 0 で、beginComposerPresent() のあとに呼ぶ。役を一度戻してフレームを受け取り (受け渡し中に残っていてそれが
    // いちばん新しければそれ、なければ次に合成し終えたもの)、show(ctx, フレーム) で写してから、また任せる
    // (platform::FrameHandoff::takeWhileHanded())。合成するコアが写し終えるのを待つ間は waitPresent(ctx) を呼ぶ
    // (打ち切らない)。フレームを待つ間は wait(ctx) を呼び、false を返したら写さずに nullptr。受け取ったフレームは
    // takeFrame() と同じく、次に takeFrame() かこれを呼ぶまで書き換わらない
    const Frame* takeFrameWhileHanded(void (*waitPresent)(void* ctx), bool (*wait)(void* ctx),
                                      void (*show)(void* ctx, const Frame* frame), void* ctx) {
        if (presentFn_ == nullptr) return nullptr; // 任せていない (beginComposerPresent() は何もしていない)
        const int i = handoff_.takeWhileHanded([&] { waitPresent(ctx); }, [&] { return wait(ctx); },
                                               [&](unsigned n) { show(ctx, &frames_[n]); });
        return i < 0 ? nullptr : &frames_[i];
    }
    // コア 0 で、X68000 が止まっている (paused()) 間に、最後に合成し終えたフレームを返す (写す役をどちらが持っていても、
    // 合成するコアが自分で写してコア 0 に渡らなかったものでも)。止まっていなければ、まだ 1 つも合成していなければ nullptr。
    // コア 1 は合成するコアが記録を処理し終えるのを待ってから止まったことを知らせるので (pauseHere())、止まっている間は
    // 合成するコアはこのバッファに描かない。再開すると書き換わるので、再開を頼む前に読み終えること。
    // コア 1 は次のフレームの表示期間に入ったところで止まるので、合成するコアは次のフレームの頭の数ラスタを描いて
    // いることがある。描く先は別のバッファなので、返すフレームには混ざらない (platform/frame_handoff.h)
    // 再開を頼んだあと、コア 1 が動き出して paused() が false になるまでの間も nullptr (止めるよう頼んでいることも見る)
    const Frame* latestFrameWhilePaused() const {
        if (!__atomic_load_n(&pauseReq_, __ATOMIC_ACQUIRE) || !paused()) return nullptr;
        const int i = handoff_.latest();
        return i < 0 ? nullptr : &frames_[i];
    }
    uint32_t framesSelfPresented() const { return handoff_.selfPresented(); }
    // SRAM の写しが書き戻しを待っていれば返す。書き終えたら sramSaved() を呼ぶ
    const uint8_t* pendingSram();
    void sramSaved();
    // テキスト画面のダンプを頼む。できていれば textDump() が返す (読み終えたら textDumpDone())
    void requestTextDump();
    const char (*textDump())[x68k::TEXT_COLS + 1];
    void textDumpDone();
    bool canDumpText() const { return cg_ != nullptr; }
    // 画面の写し (VNC のサーバ。#499)。コア 0 で頼み、合成するコアが次に合成し終えたフレームを dst に写す
    // (1 行 width 画素に詰める。capacity 画素に入らなければ大きさ 0 を返す)。写し終えたら takeCapture() が大きさを返す。
    // 写し終えるまでは頼み直しても何もしない (dst と capacity は変えないこと。写している途中かもしれない)。
    // X68000 が止まっている間は合成しないので、写さない
    void requestCapture(uint32_t* dst, unsigned capacity);
    bool takeCapture(int& width, int& height);
    // CGROM の写し (CG_SIZE バイト。画面の左上のメッセージの字にも使う)。CGROM を読めていなければ nullptr
    const uint8_t* cgRom() const { return cg_; }
    // 一時停止を頼む / やめる。コア 1 が止まったら paused() が true になる (それまでは Machine を触らない)。
    // 再開すると、コア 1 は止まっていた時間を取り戻そうとせずに、実時間の基準を取り直す
    void requestPause(bool on) { __atomic_store_n(&pauseReq_, on ? 1u : 0u, __ATOMIC_RELEASE); }
    bool paused() const { return __atomic_load_n(&pausedAck_, __ATOMIC_ACQUIRE) != 0; }
    // 止めている間に Machine の状態を丸ごと替えた (ステートを読んだ) あとに呼ぶ。コア 2 の Video の写しと
    // コア 3 の音の合成の状態を、Machine のものに合わせる。ジョイスティックは、最後に送ったボタンを入れ直す
    void resyncAfterLoad();
    // 止めている間、ステートを保存する前に呼ぶ。音をコア 3 で合成しているときは、Machine の Sound は CPU から見える
    // 状態 (タイマなど) しか進めないので、コア 3 の合成の状態 (鳴っている音のエンベロープなど) を Machine に写す
    void prepareSave();
    // 起動してからの X68000 の CPU サイクル、実時間 (us)、フレーム数
    void stats(uint64_t& cycles, uint64_t& micros, uint64_t& frames) const;
    // 最高速モード (x68k/max_speed.h)。run() の前に呼ぶ。cpuSpeed() はそのときの速さ (既定のクロックの何 % か)
    void setMaxSpeed(bool on) { maxSpeed_ = on; }
    // 次のフレームの時刻まで待つ間、コア 1 を wfe で眠らせる (event_wait.h)。run() の前に呼ぶ。
    // コア 0 でイベントストリームが届くと確かめたときだけ true にする (false なら前と同じく空回りする)
    void setEventStream(bool on) { eventStream_ = on; }
    // ディスクの書き戻しの受け渡し。run() の前に呼ぶ (nullptr なら書き戻さない)
    void setDiskChannel(platform::DiskChannel* ch) { disks_ = ch; }
    int cpuSpeed() const { return __atomic_load_n(&cpuSpeed_, __ATOMIC_RELAXED); }
    // フレームごとの時間の統計 (前に takeFrameTiming() を呼んでからの区間)
    struct FrameTiming {
        uint32_t frames = 0;      // フレーム数
        uint64_t cycles = 0;      // CPU サイクルの合計
        uint32_t minCycles = 0, maxCycles = 0; // 1 フレームの CPU サイクルの最小と最大
        uint64_t busyUs = 0;      // 処理時間 (X68000 を動かし、入力と頼まれたことを片付けるまで) の合計
        uint32_t worstBusyUs = 0; // 最も時間のかかったフレームの処理時間
        int32_t minSpareUs = 0;   // 処理を終えてから次のフレームまでの残り時間の最小値 (負なら遅れた)
        uint32_t late = 0;        // 残り時間が負だったフレームの数
        uint32_t renderWaits = 0; // 起動してから、コア 1 が合成を待った (リングが満杯だったか、2 フレーム以上遅れていた) 回数 (区間ではない)
        uint32_t soundWaits = 0;  // 起動してから、コア 1 が音の合成を待った回数 (区間ではない)
        uint64_t sleptUs = 0;     // 次のフレームの時刻まで wfe で眠った時間の合計
        uint32_t worstWakeUs = 0; // wfe で眠ったとき、起きる予定の時刻から実際に起きるまでの最大 (イベントストリームの周期以内のはず)
        uint32_t streamUs = 0;    // コア 1 のイベントストリームの周期 (0 なら使っていない。空回りで待つ)
        uint32_t probeWakes = NOT_PROBED; // run() の始めにコア 1 で 2ms 眠って戻った回数 (確かめていなければ NOT_PROBED)
        uint32_t probeOnTime = 0; // 続けて確かめた、期限のすぐあとに起きられた回数 (event_wait::wakesOnTime()。見なければ 0)
        uint32_t worstLateUs = 0; // 待ち終えた時刻の、フレームの時刻に対する遅れの最大 (眠っても空回りでも数える)
        // コア 2 / 3 を待った時間 (リングが満杯、合成が 2 フレーム以上遅れた)。処理時間 (busyUs) に入っている
        uint64_t waitUs = 0;      // 合計
        uint32_t worstOwnUs = 0;  // 処理時間からこの待ちを除いた時間の、フレームごとの最大
        uint32_t lateByWait = 0;  // 遅れたフレームのうち、待ちを除けば遅れなかったもの
        uint32_t latePresenting = 0; // 遅れたフレームのうち、その処理の間にコア 2 がフレームバッファに写していた
                                     // (コア 0 が USB の転送などで止まっている間。WithComposerPresenting()) もの。
                                     // コア 2 で合成しているときだけ数える (FrameHandoff::presentSeq())
        static constexpr uint32_t NOT_PROBED = 0xFFFFFFFFu;
    };
    // 前に返してからの区間の統計を返す。待たない: 初めて呼ぶと区切りを頼んで false を返し、コア 1 が
    // フレームの終わりで区切ったあとに呼ぶと、その区間を返して true (返すまでは同じ頼みのまま)
    bool takeFrameTiming(FrameTiming& out);
    uint32_t cpuHz() const { return machine_->cpuHz(); }
    // 音: コア 1 を動かす前に enableSound() で出力の周波数を決める。音のデバイスは audioSource() から取り出す
    // (音の合成をどのコアで行うかはコア 1 が run() で決めるので、ここでは周波数を覚えておき、決めたときに設定する)
    void enableSound(unsigned rate, unsigned latencyFrames) {
        soundRate_ = rate;
        soundLatency_ = latencyFrames;
    }
    platform::AudioSource* audioSource() { return &audioProxy_; }
    // 音量 (x68k::Sound::setVolume()。#300)。音を作るのが Machine の Sound でもコア 3 の Sound でもよいように、両方に渡す
    // (音を作らない方は使わない)。コア 1 やコア 3 が動いている間に呼んでよい
    void setVolume(x68k::Sound::Volume which, int dB) {
        machine_->sound().setVolume(which, dB);
        if (synth_ != nullptr) synth_->setVolume(which, dB);
    }
    // MIDI ボードの音源 (SoundFont、UART)。コア 1 が動いている間に呼んでよい。音をコア 3 で作るならコア 3 の
    // SoundReplayer が、そうでなければ Machine が使う (どちらで作るかはコア 1 が run() で決めるので、両方に渡す。
    // 使わない方は音源を呼ばない: コア 3 で作るときの Machine の Sound は記録するだけで音を作らない)。out は消さないこと
    void setMidiOut(x68k::MidiOut* out) {
        if (soundReplayer_ != nullptr) soundReplayer_->setMidiOut(out);
        // それまでに送ったプログラムチェンジなどの設定を、コア 1 が次に MIDI ボードを進めるときに送り直す
        machine_->setMidiOut(out, true);
    }
    unsigned audioUnderruns() const { return audioProxy_.underruns(); }
    // 音のリングバッファに今たまっているフレーム数と、たまり具合の最小値の目標 (ログ用。x68k::Sound::latencyGoal())
    unsigned audioFill() const { return audioProxy_.fill(); }
    // 書いたフレームの数 (音を作るコアから呼ぶ。x68k::AudioRing::written())
    unsigned audioWritten() const { return audioProxy_.written(); }
    // 音を取り出す側の位置 (platform/playout_clock.h に渡す)。コア 0 で、割り込みを止めて呼ぶ。音を作っていなければ false
    struct AudioPosition {
        unsigned next;     // 次に取り出すフレームの番号
        unsigned wait;     // 鳴らし始めるまでに、まだためるフレーム数 (鳴っていれば 0)
        bool playing;
        uint64_t readAt;   // 最後に音のデバイスが取り出した時刻 (us) と、そのフレーム数
        unsigned readFrames;
    };
    bool audioPosition(AudioPosition& p) const { return audioProxy_.position(p); }
    // リングバッファに、鳴らし始めるときの量 (と、足りなくなったときに目標に足した量) より多くたまった分を捨てる。捨てた
    // フレーム数を返す。音のデバイスが読むのと同じコアで、割り込みを止めて呼ぶ
    unsigned trimAudio() { return audioProxy_.trim(audioGoal()); }
    unsigned audioGoal() const {
        const unsigned go = __atomic_load_n(&soundCoreGo_, __ATOMIC_ACQUIRE);
        return go == 1 ? synth_->latencyGoal() : go == 2 ? machine_->sound().latencyGoal() : 0;
    }
    // 前に取ってからの音の大きさ (ログ用。x68k::Sound::takeLevels())。音を作っている方の Sound から取る
    x68k::Sound::Levels takeAudioLevels() {
        const unsigned go = __atomic_load_n(&soundCoreGo_, __ATOMIC_ACQUIRE);
        if (go == 1) return synth_->takeLevels();
        if (go == 2) return machine_->sound().takeLevels();
        return {0, 0, 0};
    }
    // 合成したフレームの数と、そのうちコア 0 が取る前に次のフレームで置き換わった (画面に出なかった) 数
    void frameCounts(uint32_t& published, uint32_t& dropped) const {
        published = handoff_.published();
        dropped = handoff_.dropped();
    }

    // ---- HDMI の vsync に合わせる (vsync_lock=on。platform/vsync_lock.h、#494) ----
    // コア 0 で、コア 1 を動かす前に呼ぶ。測った HDMI の周期 (ns。0 なら合わせない)、行の番号を読むレジスタ、
    // 行の番号の最大、1 行の時間 (ns)
    // hdmi_mode= のとき: twoBuffers はフレームバッファが 2 枚 (platform::vsyncFlipWaitNs())、scanLine は画面のいまの行を答える関数
    // (hdmi_signal::ScanLine()。あれば lineReg は使わず、maxLine は絵の高さ)
    using ScanLineFn = int (*)();
    void setVsyncLock(uint32_t hdmiPeriodNs, uintptr_t lineReg, unsigned maxLine, uint32_t lineNs, bool twoBuffers = false,
                      ScanLineFn scanLine = nullptr) {
        vsyncLock_.setTwoBuffers(twoBuffers);
        vsyncLock_.setHdmiPeriod(hdmiPeriodNs);
        vsyncReg_ = lineReg;
        vsyncScanLine_ = scanLine;
        vsyncMaxLine_ = maxLine;
        vsyncLineNs_ = lineNs;
        __atomic_store_n(&vsyncHdmiNs_, hdmiPeriodNs, __ATOMIC_RELAXED);
    }
    // 合わせる先の HDMI の周期 (ns。0 なら合わせない)。コア 0 がログに使う (コア 1 が applyVsyncChange() で入れ替える)
    uint32_t vsyncHdmiPeriodNs() const { return __atomic_load_n(&vsyncHdmiNs_, __ATOMIC_RELAXED); }
    // コア 1 を動かしたあとに、コア 0 が HDMI の周期などを変える (hdmi_rate=auto で HDMI の周期を切り替えたとき。#504)。
    // コア 1 が次のフレームの終わりで受け取り、合わせるのをやめて平均を取り直す (hdmiPeriodNs が 0 なら合わせない)。
    // 受け取るまで次を頼まないこと (vsyncChangeDone() で確かめる)
    void requestVsyncChange(uint32_t hdmiPeriodNs, uintptr_t lineReg, unsigned maxLine, uint32_t lineNs) {
        vsyncNew_.periodNs = hdmiPeriodNs;
        vsyncNew_.reg = lineReg;
        vsyncNew_.maxLine = maxLine;
        vsyncNew_.lineNs = lineNs;
        __atomic_store_n(&vsyncNewSeq_, vsyncNewSeq_ + 1, __ATOMIC_RELEASE);
    }
    // vsync_lock を再起動までやめさせる (コア 0 が呼ぶ。Pi 5 で HDMI の設定がほかから変えられたとき)。
    // requestVsyncChange() と違って、コア 1 が前の頼みを受け取るのを待たなくてよい。コア 1 は次のフレームから合わせず、
    // 写すコアはすぐに窓を待たなくなる (CKernel::WaitVsyncWindow())。あとから届いた requestVsyncChange() も合わせない
    void stopVsyncLock() { __atomic_store_n(&vsyncStopped_, 1u, __ATOMIC_RELEASE); }
    bool vsyncStopped() const { return __atomic_load_n(&vsyncStopped_, __ATOMIC_ACQUIRE) != 0; }
    bool vsyncChangeDone() const {
        return __atomic_load_n(&vsyncNewAck_, __ATOMIC_ACQUIRE) == __atomic_load_n(&vsyncNewSeq_, __ATOMIC_RELAXED);
    }
    // X68000 の今の画面モードの 1 フレームの時間 (ns。Machine::framePeriodNs()。コア 1 がフレームごとに書く。まだなら 0)
    uint32_t x68kFramePeriodNs() const { return __atomic_load_n(&x68kFramePeriodNs_, __ATOMIC_RELAXED); }
    // コア 1 を止めている間にコア 0 が呼ぶ: 画面モードの周期を「まだ分からない」に戻す (X68000 をリセットするとき。
    // 動かし始めて最初のフレームを終えるまで、リセットの前の周期を見せない)
    void forgetX68kFramePeriod() { __atomic_store_n(&x68kFramePeriodNs_, 0u, __ATOMIC_RELAXED); }
    // 合わせているか (コア 1 がフレームごとに決める)。写すコアが、写す前に窓を待つかを決めるのに使う
    bool vsyncLocked() const { return __atomic_load_n(&vsyncEngaged_, __ATOMIC_ACQUIRE) != 0; }
    // 合わせている間の番号 (合わせ始めるたびに変わる。0 なら合わせていない)
    unsigned vsyncLockSerial() const { return __atomic_load_n(&vsyncEngaged_, __ATOMIC_ACQUIRE); }
    // 写すコア (コア 0 か合成するコア。同時には写さない) が、窓を待った時間を返す (早く着いて待ったら正、遅れたら負。ns)
    void reportVsyncWait(int32_t ns) {
        __atomic_store_n(&vsyncReport_, platform::VsyncReport{ns, ++vsyncReportSeq_, vsyncHeavy_.key()}.pack(), __ATOMIC_RELEASE);
    }
    // 写すコアが、窓を待つ前に呼ぶ。このフレームの大きさと写し方 (platform::VsyncPhaseLock::adaptLead() の heavyKey の元)。
    // 番号にして、待ち時間と一緒に reportVsyncWait() で渡す
    void setVsyncHeavy(const platform::HeavyShape& shape) { vsyncHeavy_.set(shape); }
    // ログ用。起動してからの、合わせたフレームの数、ずらした量の合計 (ns、正なら遅らせた)、X68000 の 1 フレームの時間の
    // 平均 (ns。コア 1 が最後に見た値)
    // lead は、X68000 のフレームを終えてから窓までの時間 (ns。platform::VsyncPhaseLock::lead())
    void vsyncStats(uint32_t& lockedFrames, int64_t& shiftNs, uint32_t& frameNs, int32_t& leadNs) const {
        lockedFrames = __atomic_load_n(&vsyncLockedFrames_, __ATOMIC_RELAXED);
        shiftNs = __atomic_load_n(&vsyncShiftNs_, __ATOMIC_RELAXED);
        frameNs = __atomic_load_n(&vsyncFrameNs_, __ATOMIC_RELAXED);
        leadNs = __atomic_load_n(&vsyncLeadNs_, __ATOMIC_RELAXED);
    }

private:
    x68k::Ts6bga* tsFrames_ = nullptr;
    platform::FrameHandoff tsHandoff_;
    // 表示期間が終わったら (onFrameEnd)、描き終えたフレームをコア 0 に渡す
    class FrameRenderer : public x68k::Renderer {
    public:
        FrameRenderer(const x68k::Video& video, Emulator& owner) : Renderer(video), owner_(owner) {}
        void onFrameEnd() override {
            Renderer::onFrameEnd();
            owner_.publishFrame();
        }
#ifndef ARM_ALLOW_MULTI_CORE
        // コアが 1 つの機種 (#432): 1 ラインを合成したあと、主ループに頼まれた時刻を過ぎていたら主ループに戻る
        // (single_core.h)。X68000 が実時間より遅いと 1 フレームが数十 ms かかるので、フレームの終わりまで待たせない
        void onRaster(int raster) override {
            Renderer::onRaster(raster);
            single_core::pollYield();
        }
#endif

    private:
        Emulator& owner_;
    };

    void publishFrame();
    void chooseCores();
    void pauseHere();
    void dispatchInput(uint32_t v);
    void dispatchAnalog(bool frame = true); // setAnalogStick() の値が変わっていたら Machine に渡す (frame: フレームの切れ目から)
    void serviceRequests();
    void publishMouseFeedback(); // フレームの終わりにマウスの様子を出す (コア 1)
    void publishStats(uint64_t cycles, uint64_t micros, uint64_t frames);
    void addFrameTiming(uint32_t cycles, uint32_t busyUs, int32_t spareUs, uint32_t sleptUs, uint32_t wakeUs,
                        uint32_t lateUs, uint32_t waitUs, bool presenting);
    // コア 1 がコア 2 / 3 を待った時間の合計 (us。journal の setClock() で測る)
    uint64_t coreWaitUs() const {
        return journal_.stats().waitTicks + link_.frameWaitTicks() + soundJournal_.stats().waitTicks;
    }

    x68k::Machine* machine_ = nullptr;
    FrameRenderer* renderer_ = nullptr; // 合成に使っている Renderer (下の 2 つのどちらか)
    FrameRenderer* liveRenderer_ = nullptr;   // コア 1 で合成するとき (Machine の Video を読む)
    FrameRenderer* shadowRenderer_ = nullptr; // コア 2 で合成するとき (Video の写しを読む)

    // コア 2 で合成するとき
    static constexpr unsigned JOURNAL_LOG2 = 18; // リングの記録の数 (2^18 個、1MB)
    x68k::Video* shadow_ = nullptr;
    uint32_t* journalBuf_ = nullptr;
    x68k::VideoJournal journal_;
    x68k::VideoReplayer* replayer_ = nullptr; // nullptr なら合成はコア 1
    x68k::RenderLink link_;
    unsigned renderCoreEntered_ = 0; // コア 2 が runRender() に入った
    unsigned renderCoreGo_ = 0;      // 1: コア 2 で合成する、2: しない (コア 1 が決める)
    unsigned renderCoreActive_ = 0;

    // コア 3 で音を合成するとき
    static constexpr unsigned SOUND_JOURNAL_LOG2 = 14; // 記録の数 (2^14 個、64KB。1ms ごとに見せる)
    x68k::Sound* synth_ = nullptr;
    uint32_t* soundJournalBuf_ = nullptr;
    x68k::VideoJournal soundJournal_;
    x68k::SoundReplayer* soundReplayer_ = nullptr; // nullptr なら音の合成はコア 1
    x68k::SoundLink soundLink_;
    unsigned soundCoreEntered_ = 0; // コア 3 が runSound() に入った
    unsigned soundCoreGo_ = 0;      // 1: コア 3 で合成する、2: しない (コア 1 が決める)
    // コア 2 / コア 3 が合成に使った時間 (足すのはそのコアだけ。コア 0 が takeCoreWork() で区間ごとに受け取る)
    platform::CoreWorkMeter renderWork_, soundWork_;
    // coreBusyUs() の合計。コアごとに 64 バイト離して置く (書くコアが違う値を、同じキャッシュラインに置かない)
    static constexpr int BUSY_STRIDE = 8;
    uint64_t busyTotal_[4 * BUSY_STRIDE] = {};
    void addBusy(int core, uint64_t us) {
        uint64_t& t = busyTotal_[core * BUSY_STRIDE];
        __atomic_store_n(&t, t + us, __ATOMIC_RELAXED);
    }
    uint32_t soundWakes_ = 0;       // コア 3 が wfe から起きた回数 (書くのはコア 3)
    uint32_t soundEmptyWakes_ = 0;  // そのうち記録がなかった回数 (書くのはコア 3)
    unsigned soundRate_ = 0, soundLatency_ = 0;
    // 音のデバイスに渡す AudioSource。音を作っている Sound のリングから取り出す (決まるまでは無音)
    class AudioProxy : public platform::AudioSource {
    public:
        explicit AudioProxy(Emulator& owner) : owner_(owner) {}
        void readAudio(int16_t* out, int frames) override;
        unsigned underruns() const;
        unsigned fill() const;
        unsigned written() const;
        bool position(AudioPosition& p) const;
        unsigned trim(unsigned goal);

    private:
        uint64_t readAt_ = 0; // コア 0 (readAudio() の割り込みと、割り込みを止めた position())
        unsigned readFrames_ = 0;
        x68k::AudioRing* ring() const;
        Emulator& owner_;
    };
    AudioProxy audioProxy_{*this};
    uint8_t* cg_ = nullptr; // テキストのダンプ用の CGROM の写し

    // 入力のリングバッファの値: bit31-28 が種類
    static constexpr uint32_t EV_KEY = 0u << 28, EV_MOUSE = 1u << 28, EV_JOY = 2u << 28;
    InputRing input_;
    uint16_t joyBits_[2] = {0, 0}, joySent_[2] = {0, 0};
    uint16_t joyTurbo_[2] = {0, 0}; // ジョイスティックの連射 (コア 1 だけが使う)
    platform::TurboPhase joyPhase_[2], analogPhase_[2]; // 連射の押す / 離す (ふつうのジョイスティックと、サイバースティック)
    unsigned long analogFrame_ = 0; // dispatchAnalog() を呼んだ回数 (連射の押す / 離すを決める)
    static constexpr uint32_t ANALOG_CENTER = 0x80808080u;
    uint32_t analogAxes_[2] = {ANALOG_CENTER, ANALOG_CENTER}, analogButtons_[2] = {0, 0};          // USB の割り込みが書く
    uint32_t analogStored_[2] = {0, 0};  // setAnalogStick() が最後に置いたボタン (呼ぶ側のコア 0 だけが使う)
    uint32_t analogPressed_[2] = {0, 0}; // 前のフレームの切れ目のあとに押されたボタン (USB の割り込みが足し、コア 1 が取る)
    uint16_t joyTurboSeen_[2] = {0, 0};
    uint16_t joyTurboPressed_[2] = {0, 0}; // 同じく、ふつうのジョイスティックの連射のトリガ (コア 1 だけが使う)
    uint32_t analogAxesSent_[2] = {ANALOG_CENTER, ANALOG_CENTER}, analogButtonsSent_[2] = {0, 0}; // コア 1 が Machine に渡した値
    uint16_t leds_ = 0xff; // 下位 8 ビットが Keyboard::leds()、上位が Keyboard::ledBrightness()
    uint32_t mousePackets_ = 0;
    uint16_t mouseQueued_ = 0;     // コア 0 (USB の割り込みか、割り込みを止めたコア 0) が書く
    uint16_t mouseDispatched_ = 0; // コア 1 が書く
    uint16_t mouseTaken_ = 0;      // mouseDispatched_ のうち、パケットにした分まで (コア 1 が書く)
    void noteMouseTaken();
    platform::MouseReading mouseReading_; // コア 1 だけが使う
    bool mouseReadingNow_ = false;
    uint32_t mousePacketsAtDispatch_ = 0; // 最後にマウスのイベントを受け取ったときの、X68000 のマウスのパケットの数 (コア 1)
    uint32_t screenSize_ = 0;      // screenSize() の値 (幅 << 16 | 高さ)
    uint64_t mouseFeedback_ = 0;   // mouseFeedback() の値をまとめたもの (コア 1 がフレームの終わりに書く)
    int32_t mouseDx_ = 0, mouseDy_ = 0;

    int framePitch_ = PITCH;
    platform::StereoSbs* stereo_ = nullptr; // enableStereo()。合成するコアが使う
    uint32_t* stereoEyes_[2] = {nullptr, nullptr}; // stereo_ に渡した、左目と右目の絵のメモリ
    uint32_t stereoDisplay_ = 0;            // setStereoDisplay() (幅 << 16 | 高さ << 1 | fill)
    uint32_t stereoReset_ = 0;              // ステートを読んだ (resyncAfterLoad())。次のフレームで、持っている目の絵を捨てる
    // 3 枚のバッファ: 書き手 (合成するコア) の 1 枚、読み手 (コア 0) の 1 枚、受け渡し中の 1 枚。番号は handoff_ が持つ
    Frame frames_[FRAME_COUNT];
    platform::FrameHandoff handoff_;
    void (*presentFn_)(void* ctx, const Frame& frame) = nullptr;
    void (*beforePresentFn_)(void* ctx) = nullptr;
    HandBack handBack_;
    void* presentCtx_ = nullptr;

    platform::DiskChannel* disks_ = nullptr;
    uint8_t* sramShadow_ = nullptr;
    unsigned sramPending_ = 0; // 1: sramShadow_ が書き戻しを待っている

    enum { DUMP_IDLE, DUMP_REQUESTED, DUMP_READY };
    unsigned dumpState_ = DUMP_IDLE;
    // 画面の写し (requestCapture())。dst と capacity はコア 0 が頼む前に書き、合成するコアは頼みを見てから読む
    enum { CAPTURE_IDLE, CAPTURE_REQUESTED, CAPTURE_READY };
    unsigned captureState_ = CAPTURE_IDLE;
    uint32_t* captureDst_ = nullptr;
    unsigned captureCapacity_ = 0;
    int captureWidth_ = 0, captureHeight_ = 0;
    char (*dump_)[x68k::TEXT_COLS + 1] = nullptr;

    // 速さの統計。3 つを 1 組で読めるよう、statSeq_ を書く前後で 1 ずつ増やす (奇数の間は書いている途中)
    unsigned statSeq_ = 0;
    uint64_t statCycles_ = 0, statMicros_ = 0, statFrames_ = 0;
    bool maxSpeed_ = false;
    bool eventStream_ = false;
    unsigned streamUs_ = 0; // コア 1 のイベントストリームの周期 (run() が決める)
    uint32_t streamProbeWakes_ = FrameTiming::NOT_PROBED; // run() の始めに確かめた結果 (FrameTiming::probeWakes)
    uint32_t streamProbeOnTime_ = 0;                      // 同じく (FrameTiming::probeOnTime)
    int cpuSpeed_ = 100; // Machine::cpuSpeed() の写し (init() で入れ、最高速モードではフレームごとに書く)
    unsigned pauseReq_ = 0;  // コア 0 が書く
    unsigned discardInput_ = 0; // コア 0 が書く (入力を送る側が読む)
    bool discard() const { return __atomic_load_n(&discardInput_, __ATOMIC_ACQUIRE) != 0; }
    unsigned pausedAck_ = 0; // コア 1 が書く
    // フレームの時間の統計。コア 1 が足し、コア 0 に頼まれたらフレームの終わりで区切って渡す
    // (区切るのはコア 1 なので、コア 0 が読んでから区切るまでに終わったフレームも落とさない)
    platform::IntervalHandoff<FrameTiming> timing_;
    // vsync に合わせる (コア 1 だけが vsyncLock_ を使う。setVsyncLock() はコア 1 を動かす前。動かしたあとに周期を
    // 変えるときは、コア 0 が requestVsyncChange() で頼み、コア 1 が applyVsyncChange() で入れ替える)
    platform::VsyncPhaseLock vsyncLock_;
    unsigned vsyncEngaged_ = 0;      // コア 1 が書く (合わせている間の番号。0 なら合わせていない)
    unsigned vsyncEngageSerial_ = 0; // コア 1 だけが使う
    uint16_t vsyncReportSeq_ = 0;    // 写すコアだけが書く
    uint64_t vsyncReport_ = 0;       // platform::VsyncReport::pack()。写すコアが書き、コア 1 が読む
    platform::HeavyKey vsyncHeavy_;  // 写すコアだけが触る
    uint32_t vsyncLockedFrames_ = 0; // ログ用。コア 1 が書く
    int64_t vsyncShiftNs_ = 0;
    uint32_t vsyncFrameNs_ = 0;
    int32_t vsyncLeadNs_ = 0;
    uint16_t vsyncSeenSeq_ = 0;          // コア 1 だけが使う
    platform::NsAccumulator vsyncAcc_;   // 同じ
    uintptr_t vsyncReg_ = 0;             // setVsyncLock() で決める
    ScanLineFn vsyncScanLine_ = nullptr; // 同じ (hdmi_mode= のときだけ)
    unsigned vsyncMaxLine_ = 0;
    uint32_t vsyncLineNs_ = 0;
    // requestVsyncChange() の頼み (コア 0 が中身を書いてから番号を進め、コア 1 が受け取って vsyncNewAck_ に番号を書く)
    struct VsyncChange {
        uint32_t periodNs = 0, lineNs = 0;
        unsigned maxLine = 0;
        uintptr_t reg = 0;
    } vsyncNew_;
    uint32_t vsyncNewSeq_ = 0; // コア 0 が書く
    uint32_t vsyncStopped_ = 0; // コア 0 が書く (stopVsyncLock()。1 にしたら戻さない)
    uint32_t vsyncNewAck_ = 0; // コア 1 が書く
    void applyVsyncChange();   // コア 1
    uint32_t x68kFramePeriodNs_ = 0; // コア 1 が書く
    uint32_t vsyncHdmiNs_ = 0;       // vsyncLock_ の HDMI の周期の写し (コア 0 が読む)
    // コア 1 がフレームごとに呼ぶ。合わせるなら、基準の時刻 (baseTicks) をずらす量 (us) を返す。untilWindowNs は
    // フレームを終えたときの、次の窓までの時間 (フレームバッファが 2 枚なら VsyncPhaseLock::scheduleUntil() の値)
    int64_t vsyncStep(uint64_t frameCycles, uint64_t hz, int32_t untilWindowNs);
};
