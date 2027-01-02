// 8255 (PPI、$E9A001-$E9A007)。モード 0 だけ作る。
//   $E9A001 ポート A: ジョイスティック 1 (読むだけ)
//   $E9A003 ポート B: ジョイスティック 2 (読むだけ)
//   $E9A005 ポート C: 書くと出力 (読むと書いた値)
//     bit7 ジョイスティック 1 のトリガ B を L にする、bit6 トリガ A を L にする、
//     bit5 ジョイスティック 2 の 8 番ピン、bit4 ジョイスティック 1 の 8 番ピン (ストローブ。ここでは見ない)、
//     bit3-2 ADPCM のサンプリング周波数の選択、bit1-0 ADPCM の出力 (bit0 = 1 で右を切る、bit1 = 1 で左を切る)
//   $E9A007 制御: bit7 = 1 ならモードの設定 (出力のラッチは 0 になる)、0 ならポート C のビットセット /
//           リセット (bit3-1 がビット番号、bit0 が値)
//
// ジョイスティックのポート (ATARI 規格): 押すと 0。bit0 上、bit1 下、bit2 左、bit3 右、bit5 トリガ A、
// bit6 トリガ B。bit4 と bit7 はつながっていないものとして 1 を読む (実機では確かめていない)。
// ポート C の bit6 / bit7 を 1 にすると、ジョイスティック 1 のトリガの線が L になる (押したのと同じに読める)。
//
// ポート C の bit4 / bit5 (ジョイスティック 1 / 2 の 8 番ピン) は、ふつうのジョイスティック (DIGITAL) では書いた値を
// 覚えるだけで、ポート A / B の読める値には使わない (ATARI 規格の 2 ボタンのパッドは 8 番ピンを見ない)。
//
// サイバースティック (CZ-8NJ2 / XE-1AJ) のアナログモード (setDevice(port, CYBER)):
//   8 番ピン (REQ) を 1 から 0 にすると、スティックが自分のタイマで 4 ビットのデータを 12 個、順に出す。
//   1〜4 番ピン (bit0-3) がデータ、6 番ピン (bit5) が L/H (奇数番目で 0、偶数番目で 1)、7 番ピン (bit6) が ACK
//   (0 の間、データが有効)。何もしていないときは ACK = 1、L/H = 0、データ = 1111。
//     1: A (A か A')、B (B か B')、C、D    2: E1、E2、START、SELECT    (D3 から D0 の順。押すと 0)
//     3-6: CH0 (スティックの上下)、CH1 (左右)、CH2 (スロットル)、CH3 の上位 4 ビット    7-10: 同じ順に下位 4 ビット
//     11: A、B、A'、B'    12: 1111
//   軸は 8 ビットで、上 / 左が $00、下 / 右が $FF、中央が $80。
//   速さは 4 段階 (2 個分の周期が 50 / 96 / 144 / 192 マイクロ秒)。スティックは 2、4、6、8 個目の ACK の立ち下がりの
//   少しあとに REQ を見て、最初に 1 だった位置で決める (1 つ目なら最高速)。電源を入れた直後は最も遅く、速くした
//   あとは電源を入れ直すまで遅くならない (本体のリセットでは変わらない)。
//   ここまではシャープの AJOY.X の文書とドライバ、マイコン BASIC マガジン 1990 年 10 月号の「XE-1AP 資料」による。
//   REQ から最初の ACK までの時間 (71〜86 マイクロ秒) と、L/H と ACK の前後関係は、公開されている実測の値。
//   推測で決めたところ: 見た速さは次の転送から使う。転送の途中の REQ の立ち下がりは新しい転送にしない。
//   軸とボタンは REQ の立ち下がりで取り込む。CH3 は渡された値をそのまま出す。
//   時間は X68000 の時間 (read() / write() に渡す CPU の時刻) で進む。CPU が速くても延ばさない。
//
// 6 ボタンのコントローラー (#822。根拠と、推測のままの所は docs/six-button-pad.md)。8 番ピンで、線の意味が変わる:
//   カプコンの 6 ボタンのコントローラー + アダプター (CAPCOM)。8 番ピンの値だけで決まる:
//     8 番ピン = 0: bit0-3 上下左右、bit5 A、bit6 B       1: bit0 R、bit1 Y、bit2 X、bit3 SELECT、bit5 L、bit6 START
//   メガドライブの 6 ボタンのパッド + 通称チェルノブアダプタ (MEGADRIVE)。本体の 7 / 8 / 9 番ピンがパッドの 9 / 7 / 8 番ピンに
//   つながるので、8 番ピンがパッドの TH、bit5 がパッドの 6 番ピン、bit6 が 9 番ピンになる:
//     TH = 1: bit0-3 上下左右、bit5 B、bit6 C             0: bit0-1 上下、bit2-3 は 0、bit5 A、bit6 START
//     TH が 2 回上がったあとの TH = 0 は bit0-3 が 0、次の TH = 1 は bit0 Z、bit1 Y、bit2 X、bit3 MODE、
//     その次の TH = 0 は bit0-3 が 1。そのあとは、数え始めに戻るまで上の 2 行 (3 ボタンのパッドと同じ)
//     最初に TH が上がってから MD_WINDOW_NS たつと、数え始めに戻る
//   どちらも、8 番ピンを 0 のままにするソフトでは 2 ボタンのパッドと同じ読み方をする。MEGADRIVE では左と右が同時に押された
//   ように見える (実物と同じく、対応したソフトだけで使える)。
//
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない。
#pragma once

#include <stdint.h>

namespace x68k {

class StateIO;

class Ppi {
public:
    void state(StateIO& s); // 状態の保存と復元 (x68k/state.h、state.cpp)
    // setJoystick() の bits (押していれば 1。platform::InputSink と同じ)
    // JOY_X から下は、6 ボタンのコントローラーをつないだポートだけが見る。そのポートでは、スーパーファミコンの
    // コントローラーの位置で A が右、B が下、X が上、Y が左のボタン
    enum Joy : uint16_t {
        JOY_UP = 0x01, JOY_DOWN = 0x02, JOY_LEFT = 0x04, JOY_RIGHT = 0x08, JOY_A = 0x10, JOY_B = 0x20,
        JOY_X = 0x040, JOY_Y = 0x080, JOY_L = 0x100, JOY_R = 0x200, JOY_START = 0x400, JOY_SELECT = 0x800,
        JOY_MASK = 0xfff
    };

    // ポートにつなぐもの
    enum Device : uint8_t { DIGITAL = 0, CYBER = 1, CAPCOM = 2, MEGADRIVE = 3 };
    static constexpr int DEVICES = 4;
    // メガドライブの 6 ボタンのパッドが、最初に TH が上がってから数え始めに戻るまで。実測は 1.6 ミリ秒までは続きが読め、
    // 1.8 ミリ秒からは初めから読める (docs/six-button-pad.md)。その間は決めごと
    static constexpr uint32_t MD_WINDOW_NS = 1700000;
    // サイバースティックのボタン (押していれば 1)
    enum Button : uint16_t {
        BTN_A = 0x001, BTN_B = 0x002, BTN_C = 0x004, BTN_D = 0x008, BTN_E1 = 0x010, BTN_E2 = 0x020,
        BTN_START = 0x040, BTN_SELECT = 0x080, BTN_A2 = 0x100, BTN_B2 = 0x200, // A2 / B2 は A' / B'
        BTN_MASK = 0x3ff
    };
    // サイバースティックの状態。ch[0] スティックの上下、ch[1] 左右、ch[2] スロットル、ch[3] オプション ($80 が中央)
    struct Analog {
        uint8_t ch[4] = {0x80, 0x80, 0x80, 0x80};
        uint16_t buttons = 0;
    };
    static constexpr int NIBBLES = 12;
    // 速さごとの時間 (ns)。start は REQ の立ち下がりから最初の ACK まで、a / c は 1 個目 / 2 個目の ACK が 0 の長さ、
    // b はその間、cycle は 2 個分の周期。lh は ACK が 1 に戻ってから L/H が変わるまで
    struct Timing {
        uint32_t start, a, b, c, cycle, lh;
    };
    static const Timing kTiming[4];
    static constexpr uint32_t DATA_SETUP_NS = 6000;  // データが変わってから ACK が 0 になるまで
    static constexpr uint32_t LH_HOLD_NS = 4000; // 2 個目の ACK が 1 に戻ってから、L/H が 0 に戻るまで
    static constexpr uint32_t REQ_SAMPLE_NS = 4000;  // ACK の立ち下がりから REQ を見るまで (資料では 2〜6 マイクロ秒)
    static constexpr uint8_t SPEED_POWER_ON = 3;     // 電源を入れた直後は最も遅い

    // now は CPU の時刻 (サイバースティックの転送の途中でリセットしたときに、それまでの REQ を速さの選択に数えるため)
    void reset(uint64_t now = 0);
    // 電源を入れた: スティックの電源は本体から来るので、速さも最も遅い値に戻る (reset() では戻らない)
    void powerOn();
    // now は CPU の時刻 (サイクル数。setClock() のクロック)。サイバースティックをつないだポートだけが使う
    uint8_t read(uint32_t offset, uint64_t now = 0);
    void write(uint32_t offset, uint8_t v, uint64_t now = 0);
    void setClock(uint32_t cpuHz) { cpuHz_ = cpuHz ? cpuHz : 1; }

    // ポートにつなぐものを選ぶ (電源を入れる前に呼ぶ。変えるとスティックは電源を入れた直後の状態になる)
    void setDevice(int port, Device d);
    Device device(int port) const { return port >= 0 && port <= 1 ? (Device)device_[port] : DIGITAL; }
    // サイバースティックの今の状態 (次の REQ の立ち下がりで取り込む)
    void setAnalog(int port, const Analog& a);
    // サイバースティックの今の速さ (0 が最高速、3 が最も遅い。試験用)
    int stickSpeed(int port) const { return stick_[port & 1].speed; }
    // サイバースティックが始めた転送の数 (電源を入れてから。ステートには入れない。ソフトが読みにきているかを見るため)
    uint32_t stickTransfers(int port) const { return transfers_[port & 1]; }
    // 取り込んだ状態から、n 番目 (0 から 11) に出す 4 ビット
    static uint8_t nibble(const Analog& a, int n);

    // ジョイスティックの状態 (port は 0 か 1、bits は JOY_* の組み合わせ)
    void setJoystick(int port, uint16_t bits);
    // ジョイスティックの状態をポートの値 (押すと 0) に変える
    static uint8_t portValue(uint8_t bits);
    // 6 ボタンのコントローラーの線 (ポートの値)。pin8 は 8 番ピン、rises は数え始めてから 8 番ピンが上がった回数
    static uint8_t capcomPins(uint16_t bits, bool pin8);
    static uint8_t megaDrivePins(uint16_t bits, bool pin8, int rises);

    uint8_t portC() const { return portC_; }
    uint8_t control() const { return control_; }
    // ADPCM の出力の選択 (ポート C の bit1-0) とサンプリング周波数の選択 (bit3-2)
    uint8_t adpcmPan() const { return portC_ & 3; }
    uint8_t adpcmRate() const { return (portC_ >> 2) & 3; }

private:
    // サイバースティック 1 本の状態 (ステートに入れる)
    struct Stick {
        uint64_t fall = 0;   // 転送を始めた REQ の立ち下がりの時刻
        Analog latched;      // 立ち下がりで取り込んだ状態
        uint8_t busy = 0;    // 転送を始めた (終わったあとも、次の転送を始めるまで 1)
        uint8_t sampled = 0; // REQ を見終えた回数 (0 から 4)
        uint8_t picked = PICK_NONE; // REQ が最初に 1 だった回 (0 から 3。次の転送からの速さ)。まだなければ PICK_NONE
        uint8_t speed = SPEED_POWER_ON;
    };
    static constexpr uint8_t PICK_NONE = 0xff;
    uint64_t toNs(uint64_t cycles) const;
    void reqEdge(int port, bool level, uint64_t now);
    void sampleReq(Stick& st, bool level, uint64_t now);
    uint8_t stickPins(int port, uint64_t now);
    uint8_t pins(int port, uint64_t now); // つないだものが出している線
    // メガドライブのパッドが数えた、8 番ピンが上がった回数 (ステートに入れる)
    struct MdCounter {
        uint64_t first = 0; // 最初に上がった時刻
        uint8_t rises = 0;  // MD_RISES_MAX で止まる
    };
    static constexpr uint8_t MD_RISES_MAX = 4;
    void expireMd(MdCounter& c, uint64_t now) const;

    uint8_t joy_[2] = {0, 0}; // 今の状態の下の 8 ビット
    uint8_t portC_ = 0;
    uint8_t control_ = 0x9b; // リセット後はすべて入力
    // ここから下はステートの版 26 (STATE_CYBER_STICK) から
    uint8_t device_[2] = {DIGITAL, DIGITAL}; // 設定 (ステートには入れない)
    uint32_t cpuHz_ = 16000000;              // 設定 (ステートには入れない)
    Analog analog_[2];                       // 今の状態 (ステートには入れない。フロントエンドが入れ直す)
    Stick stick_[2];
    uint32_t transfers_[2] = {0, 0};
    uint8_t joyHigh_[2] = {0, 0}; // 今の状態の上の 8 ビット (ステートには入れない。読んだあとに、フロントエンドが
                                  // joy_ と一緒に入れ直す。platform::resendJoysticks())
    MdCounter md_[2];             // ステートの版 38 (STATE_SIX_BUTTON) から
};

} // namespace x68k
