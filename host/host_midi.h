// ホスト版の MIDI の行き先 midi_out=host: MIDI ボード (YM3802) が送ったバイトを、ホスト OS の MIDI 出力デバイスに送る。
// デバイスの API は Windows が WinMM、macOS が CoreMIDI、Linux が ALSA のシーケンサ (libasound なしでビルドしたときは
// 使えず、openHostMidiPort() が nullptr を返す)。
//
// バイトを溜めるリング、止めるバイトの差し込み、受けたバイトを MIDI のメッセージとして正しい順に並べることは、UART の出力
// (platform/uart_midi.h) と同じものを使う。ここはそのバイトを 1 メッセージずつにまとめて、デバイスに渡す部分。
// デバイスへの書き込みは待つことがある (システムエクスクルーシブはドライバが送り終えるまで待つ) ので、専用のスレッドで行う。
// 音を作るスレッドの midiByte() は、リングに入れるだけで待たない。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <atomic>
#include <thread>
#include <vector>

#include "platform/uart_midi.h"

// 出力デバイス 1 つ。試験では偽物に差し替える
class HostMidiPort {
public:
    virtual ~HostMidiPort() {}
    // チャネルメッセージ、システムコモン、リアルタイムの 1 メッセージ (1 から 3 バイト)。送れなければ false
    virtual bool shortMsg(const uint8_t* msg, int n) = 0;
    // $F0 から $F7 までのシステムエクスクルーシブ全体。送り終えるまで待つ。送れなければ false
    virtual bool longMsg(const uint8_t* data, size_t n) = 0;
};

// このビルドでデバイスに送れるか (デバイスがあるかは見ない)
bool hostMidiSupported();
// spec は midi_host_port= の値。空なら OS の既定の出力、数字ならその番号のデバイス、そのほかは名前の一部 (大文字と小文字は
// 区別しない) に合うデバイス。開けなければ nullptr を返し、err に理由を入れる。返したデバイスは delete で閉じる
HostMidiPort* openHostMidiPort(const char* spec, char* err, size_t errSize);
// 出力デバイスの一覧を f に書く (番号と名前。--midi-host-port list)。使えない OS では何も書かず false
bool listHostMidiPorts(FILE* f);

// MIDI ボードの行き先。port は HostMidiOut が持つ (消すときに delete する)
class HostMidiOut : public platform::UartMidi {
public:
    // threaded が false なら、スレッドを作らず midiByte() の中でデバイスに送る (試験用)
    HostMidiOut(HostMidiPort* port, Family family, bool threaded = true);
    // 鳴っている音を止めてから (300ms まで待つ) スレッドを止め、デバイスを閉じる
    ~HostMidiOut() override;

    // デバイスに渡したメッセージの数と、渡せなかった数
    uint32_t messages() const { return messages_.load(std::memory_order_relaxed); }
    uint32_t failed() const { return failed_.load(std::memory_order_relaxed); }

protected:
    void put(uint8_t b) override;
    uint64_t nowUs() override;

private:
    void run();
    void sendShort(const uint8_t* msg, int n);
    void flushSysex();

    HostMidiPort* port_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    // put() の状態 (読み手のスレッドだけが触る)
    uint8_t status_ = 0, need_ = 0, have_ = 0, data_[2] = {};
    uint8_t commonStatus_ = 0, commonNeed_ = 0, commonHave_ = 0, commonData_[2] = {};
    bool inSysex_ = false;
    bool sysexOver_ = false; // 上限を超えて捨てている
    std::vector<uint8_t> sysex_;
    std::atomic<uint32_t> messages_{0}, failed_{0};
};
