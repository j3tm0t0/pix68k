// midi_out=host (host/host_midi.h): MIDI ボードが送ったバイトを、1 メッセージずつにまとめてデバイスに渡すこと。
// デバイスは偽物 (FakePort) に差し替える。Windows の WinMM は、デバイスがなくても開けるかだけ見る (音は鳴らさない)。
#include <stdint.h>
#include <string.h>

#include <algorithm>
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
    // 上限は $F0 と $F7 を含めて 65536 バイト: データが 65534 バイトなら送り、65535 バイトなら捨てる
    for (int extra = 0; extra < 2; extra++) {
        o.midiByte(0xf0);
        for (int i = 0; i < 65534 + extra; i++) o.midiByte(0x10);
        o.midiByte(0xf7);
    }
    CHECK_EQ(log.count(), 2u);
    CHECK_EQ(o.failed(), 2u);
    std::lock_guard<std::mutex> g(log.m);
    CHECK_EQ(log.shorts.back().size(), (size_t)65536);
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

// システムエクスクルーシブを送り終えないデバイス (止まったドライバ): 消すときは待つのをやめさせ (abort())、すぐに終わり、
// 止めるバイトは送る。ここで見るのは HostMidiOut の閉じ方で、OS ごとの longMsg() が aborting() を見て戻るか
// (WinMM、CoreMIDI の待つループ、ALSA のノンブロッキングの送り直し) は、本物のデバイスがないので試せない
struct StuckPort : FakePort {
    explicit StuckPort(Log* l) : FakePort(l) {}
    bool longMsg(const uint8_t*, size_t) override {
        const auto t0 = std::chrono::steady_clock::now();
        while (!aborting() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return false;
    }
};

void testStuckSysex() {
    Log log;
    const auto t0 = std::chrono::steady_clock::now();
    {
        HostMidiOut o(new StuckPort(&log), x68k::MidiOut::GENERAL);
        feed(o, {0x90, 0x3c, 0x40});            // ノートオン
        feed(o, {0xf0, 0x41, 0x10, 0x42, 0xf7}); // 送り終えないシステムエクスクルーシブ
        const auto t1 = std::chrono::steady_clock::now();
        while (log.count() < 1 && std::chrono::steady_clock::now() - t1 < std::chrono::seconds(5))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // longMsg() で待ち始める
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK_EQ(ms < 2000, true);
    std::lock_guard<std::mutex> g(log.m);
    CHECK_EQ(log.shorts.size(), (size_t)1 + 32); // ノートオンと、止めるバイト (16 のチャネルに 2 つずつ)
    if (!log.shorts.empty()) CHECK_EQ(log.shorts.back() == Msg({0xbf, 123, 0}), true);
}

// ALSA の送り直しの判断 (alsaSendNext())。ALSA なしでも試せる。EAGAIN の値は ALSA と同じでなくてよい
void testAlsaSendNext() {
    const int EAG = -11, OTHER = -32;
    CHECK_EQ((int)alsaSendNext(0, EAG, false, 0, 1000), (int)AlsaSend::DONE);
    CHECK_EQ((int)alsaSendNext(5, EAG, true, 0, 1000), (int)AlsaSend::DONE);      // 閉じる前でも、送れたら送れた
    CHECK_EQ((int)alsaSendNext(EAG, EAG, false, 0, 1000), (int)AlsaSend::RETRY);   // 詰まっていれば送り直す
    CHECK_EQ((int)alsaSendNext(EAG, EAG, false, 999, 1000), (int)AlsaSend::RETRY);
    CHECK_EQ((int)alsaSendNext(EAG, EAG, false, 1000, 1000), (int)AlsaSend::GIVE_UP); // 1 秒まで
    CHECK_EQ((int)alsaSendNext(EAG, EAG, true, 0, 1000), (int)AlsaSend::GIVE_UP);   // abort() のあとは 1 回だけ
    CHECK_EQ((int)alsaSendNext(OTHER, EAG, false, 0, 1000), (int)AlsaSend::GIVE_UP); // ほかのエラーは送り直さない

    // 送り直しのループ (alsaSendWithRetry())。results の順に送った結果を返す偽物で、送った回数と待った回数を数える
    struct Fake {
        std::vector<int> results;
        size_t sent = 0;
        int waits = 0, now = 0;
        bool aborting = false;
        bool run(int limit) {
            // 送った回数は毎回数える。results を使い切ったら最後の値を返し続ける
            return alsaSendWithRetry([&] { return results[std::min(sent++, results.size() - 1)]; }, EAG,
                                     [&] { return aborting; }, [&] { return now; },
                                     [&] {
                                         waits++;
                                         now++; // 1ms 待った
                                     },
                                     limit);
        }
    };
    {
        Fake f; // 詰まって 2 回断られ、3 回目に送れる
        f.results = {EAG, EAG, 0};
        CHECK_EQ(f.run(1000), true);
        CHECK_EQ(f.sent, (size_t)3);
        CHECK_EQ(f.waits, 2);
    }
    {
        Fake f; // abort() のあとは 1 回だけ
        f.results = {EAG, 0};
        f.aborting = true;
        CHECK_EQ(f.run(1000), false);
        CHECK_EQ(f.sent, (size_t)1);
        CHECK_EQ(f.waits, 0);
    }
    {
        Fake f; // ずっと詰まっていれば、上限の時間でやめる
        f.results = {EAG};
        CHECK_EQ(f.run(5), false);
        CHECK_EQ(f.sent, (size_t)6); // 6 回送って 5 回待つ
        CHECK_EQ(f.waits, 5);
    }
    {
        Fake f; // ほかのエラーは 1 回でやめる
        f.results = {OTHER, 0};
        CHECK_EQ(f.run(1000), false);
        CHECK_EQ(f.sent, (size_t)1);
    }
}

// どの OS でも: ない名前のデバイスは開かずに理由を返す。一覧は、使えるビルドなら書ける (デバイスがなくてもよい)
void testNoDevice() {
#ifndef PIX68K_HAVE_ALSA // Linux は host/alsa_midi.h で開く
    char err[256] = {};
    CHECK_EQ(openHostMidiPort("no such device name", err, sizeof err) == nullptr, true);
    CHECK_EQ(err[0] != 0, true);
#endif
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
    testStuckSysex();
    testAlsaSendNext();
    testNoDevice();
#ifdef _WIN32
    testWinMm();
#endif
    return finish();
}
