// エミュレータ本体と、動かす環境 (Mac の SDL2 版 / Raspberry Pi のベアメタル版) の境目。
// エミュレータ本体はこのインタフェースだけを使い、環境ごとの実装を差し替える。
// ベアメタル (Circle、C++ 標準ライブラリなし) でも使えるよう、STL は使わない。
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace platform {

// 画面: エミュレータが描いた XRGB8888 の画像を表示する
class Video {
public:
    virtual ~Video() {}
    // pixels は width x height、1 行 pitch 画素
    virtual void present(const uint32_t* pixels, int width, int height, int pitch) = 0;
};

// 入力: キーは USB HID の usage ID (キーボード/キーパッドのページ) で渡す。
// SDL の scancode と Circle の生キーコードはどちらもこの値なので、変換せずに使える。
// マウスとジョイスティックは、受け取らない実装 (キーボードだけのものなど) のために既定では何もしない。
class InputSink {
public:
    // onMouse() の buttons (今押しているボタン)
    enum MouseButton : uint8_t { MOUSE_LEFT = 0x01, MOUSE_RIGHT = 0x02, MOUSE_MIDDLE = 0x04 };
    // onJoystick() の bits (押していれば 1)。A / B は ATARI 規格のトリガ A / B
    // JOY_X から下は、6 ボタンのコントローラーにしたポートだけで使う。そのポートでは、A が右、B が下、X が上、Y が左のボタン
    enum JoyBit : uint16_t {
        JOY_UP = 0x01, JOY_DOWN = 0x02, JOY_LEFT = 0x04, JOY_RIGHT = 0x08, JOY_A = 0x10, JOY_B = 0x20,
        JOY_X = 0x040, JOY_Y = 0x080, JOY_L = 0x100, JOY_R = 0x200, JOY_START = 0x400, JOY_SELECT = 0x800,
    };

    // onAnalogStick() の状態 (サイバースティック CZ-8NJ2 / XE-1AJ のアナログモード)。
    // ch[0] スティックの上下 (上が $00、下が $FF)、ch[1] 左右 (左が $00)、ch[2] スロットル (値が大きいほうが速い)、ch[3] オプション。
    // 中央は $80。buttons は押していれば 1 (A2 / B2 は A' / B')
    enum AnalogButton : uint16_t {
        ANALOG_A = 0x001, ANALOG_B = 0x002, ANALOG_C = 0x004, ANALOG_D = 0x008, ANALOG_E1 = 0x010, ANALOG_E2 = 0x020,
        ANALOG_START = 0x040, ANALOG_SELECT = 0x080, ANALOG_A2 = 0x100, ANALOG_B2 = 0x200,
    };
    struct AnalogStick {
        uint8_t ch[4] = {0x80, 0x80, 0x80, 0x80};
        uint16_t buttons = 0;
        bool operator==(const AnalogStick& o) const {
            return ch[0] == o.ch[0] && ch[1] == o.ch[1] && ch[2] == o.ch[2] && ch[3] == o.ch[3] && buttons == o.buttons;
        }
        bool operator!=(const AnalogStick& o) const { return !(*this == o); }
    };

    virtual ~InputSink() {}
    virtual void onKey(uint8_t usage, bool down) = 0;
    // マウスが動いた / ボタンが変わった。dx、dy は前回からの移動量 (右と下が正)
    virtual void onMouse(int dx, int dy, uint8_t buttons) {
        (void)dx;
        (void)dy;
        (void)buttons;
    }
    // ジョイスティックの状態が変わった (port は 0 か 1)
    virtual void onJoystick(int port, uint16_t bits) {
        (void)port;
        (void)bits;
    }
    // サイバースティックにしたポート (port は 0 か 1) の、今の軸とボタン。ふつうのジョイスティックのポートでは使わない
    virtual void onAnalogStick(int port, const AnalogStick& stick) {
        (void)port;
        (void)stick;
    }
};

// ファイル: ROM やディスクイメージを読む。path は環境ごとの置き場所からの相対パス
// (ホスト版はコマンドラインで指定したディレクトリ、ベアメタル版は SD カードの /pix68k)
class Storage {
public:
    virtual ~Storage() {}
    // ファイルの大きさを返す。ないときは -1
    virtual long fileSize(const char* path) = 0;
    // 先頭から size バイト読む。読めたら true
    virtual bool readFile(const char* path, void* buffer, size_t size) = 0;
    virtual bool writeFile(const char* path, const void* buffer, size_t size) = 0;
};

// 音: エミュレータは int16 のステレオのフレーム (L, R の順に交互に並べたもの) を作ってためておき、
// 音を出す側 (SDL のコールバック、Circle の音のデバイスの割り込みなど) が取り出す。
// エミュレータとは別のスレッドやコアから呼んでよい (読み手は 1 つだけ)
class AudioSource {
public:
    virtual ~AudioSource() {}
    // out に frames フレームを必ず書く。たまっている分が足りなければ、残りは直前の値から無音へ向かう値で埋める
    virtual void readAudio(int16_t* out, int frames) = 0;
};

// 時刻とログ
class System {
public:
    virtual ~System() {}
    virtual uint64_t microseconds() = 0;
    virtual void log(const char* message) = 0;
};

} // namespace platform
