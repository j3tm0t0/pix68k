// Linux のホスト版の midi_out=host の行き先: MIDI ボードが送ったバイトを ALSA のシーケンサのポートに出す。
// (Windows と macOS の midi_out=host は host/host_midi.h の HostMidiOut。)
// 同じマシンの音源 (mt32-pi の Linux 版、fluidsynth など) や、USB-MIDI のケーブルの先の実機の音源を鳴らす。
//
// ポートは "pix68k" のクライアントの "MIDI Out" (読める、購読できる、MIDI_GENERIC)。つなぐ先は midi_host_port= で選ぶ
// (host/host_midi.h の alsaFindHostDest()。選び方は Windows と macOS と同じ)。選べなければ開かない。
//
// 時刻: MIDI ボードのバイトは、音を作るときに出力のフレームの位置で届く (x68k/midi_out.h)。音はそのあと音のリングに
// 溜まってから鳴るので、すぐに出すと OPM の音より早く、まとめて作ったフレームの分だけ揃わずに届く。そこで、
// 受けたフレームの位置と音のリングのたまり具合から鳴る時刻を求め、シーケンサのキューで delayMs だけ先に予定して出す
// (host/alsa_midi_clock.h)。
#pragma once

#include <stddef.h>

#include "x68k/midi_out.h"

namespace x68k {
class AudioRing;
}

namespace host {

// このビルドで ALSA のシーケンサに出せるか (PIX68K_HAVE_ALSA を付けてビルドしたか)
bool alsaMidiAvailable();

// ポートを開く。rate は出力の周波数 (フレームの位置を時刻に直す)。spec は midi_host_port= の値 (空なら Midi Through で
// ない最初のポート)。family は止めるバイトの選び方 (platform/uart_midi.h)。ring は出力の音のリング (たまり具合を見る。消えるまで使う)。
// 音のデバイスで鳴らしていないとき (--wav、--no-audio など。フレームは実時間と関係なく進む) は nullptr にし、今 + delayMs に予定する。
// つなぐ先を選べないか、つなげないときも開かず、err に理由を書いて nullptr を返す
x68k::MidiOut* openAlsaMidi(x68k::MidiOut::Family family, int rate, const x68k::AudioRing* ring, const char* spec,
                            int delayMs, char* err, size_t errSize);

} // namespace host
