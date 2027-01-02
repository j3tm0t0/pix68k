// FDC (uPD72065、$E94001 状態、$E94003 データ) とドライブ制御 ($E94005、$E94007)。
//
// データの受け渡しは DMAC のチャネル 0 が $E94003 を読み書きして行う (X68000 は常に DMA)。
// DMAC は dataReady() でデータが用意できているか確かめ、転送が終わると terminalCount() を呼ぶ
// (実機では DMAC の DONE が FDC の TC につながっている)。DMA が異常終了したときは abortTransfer() を呼ぶ。
// 時間はかけず、コマンドを受け取った時点でディスクのデータを用意する。
#pragma once

#include <stdint.h>

#include "x68k/fdd.h"

namespace x68k {

class StateIO;

class Fdc {
public:
    void state(StateIO& s); // 状態の保存と復元 (x68k/state.h、state.cpp)
    static constexpr int DRIVES = 4;

    void reset();
    uint8_t read(uint32_t offset);
    void write(uint32_t offset, uint8_t v);
    bool irq() const { return irq_; }
    // ディスクの出し入れの割り込み (IOC の FDD の要因)。$E94005 か $E94007 に書くと消える (FUK の fuk.cpp と同じ)
    bool fddIrq() const { return fddIrq_; }
    // OPM のレジスタ $1B の bit6 (CT1): FDD を強制レディにする (Inside X68000 の PDF 302 ページ)
    void setForceReady(bool on) { forceReady_ = on; }

    // ドライブにイメージを入れる / 出す (イメージは環境が持ち、ここは指すだけ)。
    // notify: 使う人が出し入れした。実機でディスクを抜き差ししたときのように、取り出すときと入れるときに FDD の
    // 割り込み (fddIrq()) を立てる。入れたディスクは SWAP_LINES ラスタの間 (swapLine() を呼んだ数)、入っていない
    // ように見せ、終わったら入ったことにしてもう一度割り込みを立てる。すぐに入れ替えると、Human68k はディスクが
    // 替わったことに気づかず、前のディスクの FAT やセクタを使い続ける (#515: RATECHK.R を替えたディスクから
    // 起動し直すと、前の版と混ざった中身が動き、CRTC におかしな値を書いて V-DISP が来なくなった)。
    // 転送の途中のドライブのイメージを替えたら、その転送は打ち切る (ノットレディ、FDC の割り込み)
    void insert(int drive, FloppyImage* image, bool notify = false);
    void eject(int drive, bool notify = false);
    static constexpr uint16_t SWAP_LINES = 3000; // 15kHz で約 0.19 秒、31kHz で約 0.095 秒
    bool swapping() const { return swapMask() != 0; } // 入っていないように見せているドライブがある
    void swapLine(); // 1 ラスタ進める (Machine::startLine())
    FloppyImage* image(int drive) const { return (drive >= 0 && drive < DRIVES) ? drive_[drive] : nullptr; }
    // ソフトウェアが排出を指示したか (環境がイメージを書き戻して外す)。読むと消える。
    // 読んでも、X68000 からの見え方 (softEjected()) は変わらない。書き戻せずに外すのが遅れても、入っていないように見せる
    bool takeEjectRequest(int drive);
    // ソフトウェアが排出したので、イメージはつないであるが、X68000 からは入っていないように見えるか。
    // insert()、eject()、reinsertEjected() で消える
    bool softEjected(int drive) const { return drive >= 0 && drive < DRIVES && ((softEjected_ >> drive) & 1); }
    // ソフトウェアが排出し、環境が外していないディスクを入れ直す (割り込みは立てない)。電源を入れ直すとき
    // (メニューの Reset も) に呼ぶ: 使う人がディスクを入れ直してから電源を入れたことにする
    void reinsertEjected();
    // ソフトウェアが LED の点滅や排出禁止を指示しているか (表示用)
    bool ejectMasked(int drive) const { return (ejectMask_ >> drive) & 1; }
    bool accessLed(int drive) const { return access_ >= 0 && access_ == drive; }
    // 読み書き系のコマンド (READ DATA、WRITE DATA、WRITE ID、SCAN など) が正常に終わって (ST0 の IC が 00) 結果を
    // 用意した回数。動作には使わない (ベンチマークが読み込みの回数を数える。状態の保存にも入れない)
    uint32_t transfersOk() const { return transfersOk_; }

    // ---- DMAC から ----
    bool dataReady();
    // DMA の読み込みをまとめてする: dataReady() を確かめてからデータのレジスタを読むことを、n バイトまで
    // (データがなくなるまで) 繰り返したのと同じことをして、dst に書いたバイト数を返す
    int readData(uint8_t* dst, int n);
    void terminalCount();
    // DMA が異常終了した (バスエラー、ソフトウェアアボート)
    void abortTransfer();

private:
    enum Phase { COMMAND, EXEC_READ, EXEC_WRITE, EXEC_WRITE_ID, RESULT };

    bool ready(int drive) const;
    bool seekPending() const; // SENSE INTERRUPT STATUS で返していないシークの終わりがある
    void execute();
    void startReadWrite();
    bool stepSector();       // R を次のセクタへ進める。EOT を過ぎたら false
    bool loadSector();       // 今の C/H/R/N のセクタを用意する。できなければ結果を作って false
    void advance();          // セクタを読み終えた / 書き終えたあとの処理
    void commitWrite();
    void compareScan();      // SCAN 系: 受け取ったセクタをディスクのデータと比べる
    void endRw(bool normal);  // 読み書き系のコマンドの終わり (結果 7 バイト + 割り込み)
    void abortForMediaChange(); // 転送の途中でディスクが替わった: ノットレディで打ち切る
    // コマンドが読み書きするディスク。入れ替えの途中 (入っていないように見せている間) と、ソフトウェアが排出したあとは、
    // 強制レディでも読ませない
    FloppyImage* media(int u) const { return inserted_[u] ? drive_[u] : nullptr; }
    void setResult(int n, bool interrupt);
    unsigned swapMask() const;
    int us() const { return cmd_[1] & 3; }
    int hd() const { return (cmd_[1] >> 2) & 1; }
    int track() const { return cylinder_[us()] * 2 + hd(); }

    FloppyImage* drive_[DRIVES] = {};
    bool inserted_[DRIVES] = {};
    uint8_t ejectReq_ = 0, ejectMask_ = 0; // ejectReq_ は環境への排出の依頼 (takeEjectRequest() で消える)
    uint8_t softEjected_ = 0;              // softEjected()
    int access_ = -1;

    Phase phase_ = COMMAND;
    uint8_t cmd_[9] = {};
    int cmdLen_ = 0, cmdNeed_ = 0;
    uint8_t result_[7] = {};
    int resultLen_ = 0, resultPos_ = 0;

    uint8_t st0_ = 0, st1_ = 0, st2_ = 0;
    uint8_t seekSt0_[DRIVES] = {};  // SENSE INTERRUPT STATUS で返すシーク結果 (0 = なし)
    uint8_t cylinder_[DRIVES] = {};
    uint8_t idIndex_[DRIVES] = {};  // READ ID / READ DIAGNOSTIC で次に読むセクタ
    bool irq_ = false;
    bool fddIrq_ = false;
    uint16_t swapLines_[DRIVES] = {}; // 入れ替えたディスクを、入っていないように見せる残りのラスタ数
    uint32_t transfersOk_ = 0;
    bool forceReady_ = false;
    bool nonDma_ = false;           // SPECIFY の ND
    uint8_t driveCtrl_ = 0;

    // 読み書きの途中の状態
    const FloppyImage::Sector* sector_ = nullptr;
    int bufLen_ = 0, bufPos_ = 0;
    bool sectorDone_ = false;
    bool lastSector_ = false; // デリーテッドデータなどで、このセクタで終わる
    uint8_t buf_[8192] = {};  // ステートに入るので、使う前の中身も決まった値にしておく
    uint8_t scanBuf_[8192] = {}; // SCAN 系: ディスクのデータ (buf_ には CPU からのデータが入る)
};

} // namespace x68k
