// midi_out=host (host/host_midi.h): MIDI ボードが送ったバイトを、1 メッセージずつにまとめてデバイスに渡すこと。
// デバイスは偽物 (FakePort) に差し替える。Windows の WinMM は、デバイスがなくても開けるかだけ見る (音は鳴らさない)。
#include <stdint.h>
#include <string.h>

#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

#include "host_midi.h"
#include "test_check.h"

namespace {

using Msg = std::vector<uint8_t>;

struct Log {
    std::mutex m;
    std::vector<Msg> shorts;  // shortMsg() と longMsg() で渡したものを、渡した順に
    std::vector<bool> isLong; // それが longMsg() か
    bool failLong = false;
    size_t count() {
        std::lock_guard<std::mutex> g(m);
        return shorts.size();
    }
};

struct FakePort : HostMidiPort {
    explicit FakePort(Log* l) : log(l) {}
    bool shortMsg(const uint8_t* msg, int n) override {
        std::lock_guard<std::mutex> g(log->m);
        log->shorts.push_back(Msg(msg, msg + n));
        log->isLong.push_back(false);
        return true;
    }
    bool longMsg(const uint8_t* data, size_t n) override {
        std::lock_guard<std::mutex> g(log->m);
        if (log->failLong) return false;
        log->shorts.push_back(Msg(data, data + n));
        log->isLong.push_back(true);
        return true;
    }
    Log* log;
};

void feed(HostMidiOut& o, std::initializer_list<uint8_t> bytes) {
    for (uint8_t b : bytes) o.midiByte(b);
}

bool same(Log& l, const std::vector<Msg>& want) {
    std::lock_guard<std::mutex> g(l.m);
    return l.shorts == want;
}

// スレッドのない HostMidiOut は midiByte() の中で送る
void testMessages() {
    Log log;
    {
        HostMidiOut o(new FakePort(&log), x68k::MidiOut::GENERAL, false);
        feed(o, {0x90, 0x3c, 0x40});                // ノートオン
        feed(o, {0x3e, 0x41});                      // ランニングステータス
        feed(o, {0xc1, 0x05});                      // プログラムチェンジ (データ 1 バイト)
        feed(o, {0x06});                            // $Cx のランニングステータス
        feed(o, {0xe0, 0x00, 0x40});                // ピッチベンド
        feed(o, {0x80, 0x3c});                      // 途中で
        feed(o, {0xf8});                            // リアルタイムが入っても
        feed(o, {0x00});                            // メッセージは続く
        feed(o, {0xf2, 0x01, 0x02});                // ソングポジション (システムコモン)
        feed(o, {0x05});                            // システムコモンのあとのデータはステータスなしなので捨てる
        feed(o, {0xf6});                            // チューンリクエスト
        feed(o, {0xf0, 0x41, 0x10, 0x42, 0xf7});    // システムエクスクルーシブ
        feed(o, {0x40, 0x7f});                      // ステータスなしのデータ (システムエクスクルーシブのあと) は捨てる
        feed(o, {0xf0, 0x7e, 0x09, 0x01, 0x90, 0x3c, 0x40}); // $F7 なしで次のステータス: $F7 で閉じる
        CHECK_EQ(o.failed(), 0u);
    }
    std::vector<Msg> want = {
        {0x90, 0x3c, 0x40}, {0x90, 0x3e, 0x41}, {0xc1, 0x05}, {0xc1, 0x06}, {0xe0, 0x00, 0x40},
        {0xf8},             {0x80, 0x3c, 0x00}, {0xf2, 0x01, 0x02}, {0xf6},
        {0xf0, 0x41, 0x10, 0x42, 0xf7},
        {0xf0, 0x7e, 0x09, 0x01, 0xf7}, {0x90, 0x3c, 0x40},
    };
    // 終わるときに止めるバイト (音を鳴らしたあとなので送る): 16 チャネルのオールサウンドオフとオールノートオフ
    for (int ch = 0; ch < 16; ch++) {
        want.push_back({(uint8_t)(0xb0 | ch), 120, 0});
        want.push_back({(uint8_t)(0xb0 | ch), 123, 0});
    }
    // 止めたあと、受けていたメッセージのステータスを送り直すと、そのステータスにデータがなく、メッセージにならない
    CHECK_EQ(same(log, want), true);
    std::lock_guard<std::mutex> g(log.m);
    // システムエクスクルーシブだけが longMsg
    size_t longs = 0;
    for (bool b : log.isLong) longs += b;
    CHECK_EQ(longs, 2u);
}

void testResetFamilies() {
    for (int mt32 = 0; mt32 < 2; mt32++) {
        Log log;
        {
            HostMidiOut o(new FakePort(&log), mt32 ? x68k::MidiOut::MT32 : x68k::MidiOut::GENERAL, false);
            o.midiReset(); // 初めは前に何が鳴っていたか分からないので送る
            CHECK_EQ(log.count(), 32u);
            {
                std::lock_guard<std::mutex> g(log.m);
                CHECK_EQ(log.shorts[0] == Msg({0xb0, (uint8_t)(mt32 ? 64 : 120), 0}), true);
                CHECK_EQ(log.shorts[1] == Msg({0xb0, 123, 0}), true);
                CHECK_EQ(log.shorts[31] == Msg({0xbf, 123, 0}), true);
            }
            o.midiReset(); // チャネルメッセージを送っていなければ、もう送らない
            CHECK_EQ(log.count(), 32u);
        }
        CHECK_EQ(log.count(), 32u); // 終わるときも送らない
    }
}

void testSysexTooLarge() {
    Log log;
    HostMidiOut o(new FakePort(&log), x68k::MidiOut::GENERAL, false);
    o.midiByte(0xf0);
    for (int i = 0; i < 70000; i++) o.midiByte(0x10);
    o.midiByte(0xf7);
    CHECK_EQ(log.count(), 0u);   // 大きすぎるものは送らない
    CHECK_EQ(o.failed(), 1u);
    feed(o, {0xf0, 0x01, 0xf7}); // 次のものは送る
    CHECK_EQ(log.count(), 1u);
}

void testLongFails() {
    Log log;
    log.failLong = true;
    HostMidiOut o(new FakePort(&log), x68k::MidiOut::GENERAL, false);
    feed(o, {0xf0, 0x01, 0xf7});
    CHECK_EQ(o.failed(), 1u);
    CHECK_EQ(o.messages(), 0u);
    feed(o, {0x90, 0x3c, 0x40}); // 失敗のあとも続ける
    CHECK_EQ(o.messages(), 1u);
}

// スレッドで送る。midiByte() は待たずにリングに入れ、スレッドが順に送る。終わるときは止めてから閉じる
void testThread() {
    Log log;
    const int N = 3000;
    {
        HostMidiOut o(new FakePort(&log), x68k::MidiOut::GENERAL);
        for (int i = 0; i < N; i++) {
            o.midiByte(0x90);
            o.midiByte((uint8_t)(i & 0x7f));
            o.midiByte(0x40);
        }
        const auto t0 = std::chrono::steady_clock::now();
        while (log.count() < (size_t)N && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK_EQ(log.count(), (size_t)N);
        CHECK_EQ(o.dropped(), 0u);
    }
    std::lock_guard<std::mutex> g(log.m);
    CHECK_EQ(log.shorts.size(), (size_t)N + 32); // 終わるときの止めるバイト
    bool order = true;
    for (int i = 0; i < N && order; i++) order = log.shorts[i] == Msg({0x90, (uint8_t)(i & 0x7f), 0x40});
    CHECK_EQ(order, true);
}

// どの OS でも: ない名前のデバイスは開かずに理由を返す。一覧は、使えるビルドなら書ける (デバイスがなくてもよい)
void testNoDevice() {
    char err[256] = {};
    CHECK_EQ(openHostMidiPort("no such device name", err, sizeof err) == nullptr, true);
    CHECK_EQ(err[0] != 0, true);
    CHECK_EQ(listHostMidiPorts(stdout), hostMidiSupported());
}

#ifdef _WIN32
// WinMM: 番号が範囲外、名前が合わないときは開かずに理由を返す。開けるデバイスがあるときは開いて閉じる (鳴らさない)
void testWinMm() {
    char err[256];
    CHECK_EQ(openHostMidiPort("9999", err, sizeof err) == nullptr, true);
    CHECK_EQ(strstr(err, "9999") != nullptr, true);
    CHECK_EQ(openHostMidiPort("no such device name", err, sizeof err) == nullptr, true);
    CHECK_EQ(strstr(err, "no such device name") != nullptr, true);
    HostMidiPort* p = openHostMidiPort("", err, sizeof err);
    if (p) {
        const uint8_t off[3] = {0xb0, 123, 0}; // オールノートオフ (鳴っていない)
        CHECK_EQ(p->shortMsg(off, 3), true);
        const uint8_t gm[6] = {0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7}; // GM システムオン
        CHECK_EQ(p->longMsg(gm, sizeof gm), true);
        delete p;
    } else {
        printf("  (no MIDI output device: %s)\n", err);
    }
}
#endif

} // namespace

int main() {
    testMessages();
    testResetFamilies();
    testSysexTooLarge();
    testLongFails();
    testThread();
    testNoDevice();
#ifdef _WIN32
    testWinMm();
#endif
    return finish();
}
