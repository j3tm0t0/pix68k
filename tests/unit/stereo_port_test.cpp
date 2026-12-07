// 立体視端子のシャッター ($E8E003 の bit1-0、#541) の試験のうち、Machine を通すもの: 書き込みが Video に届くこと、
// RESET 命令と電源の入れ直し、ステートの読み込み、合成するコアへの引き渡し (RenderLink)、Renderer が表示期間の終わりの
// 値を覚えること。左右に並べる処理は stereo_sbs_test
#include <stdint.h>
#include <string.h>
#include <vector>

#include "test_check.h"
#include "x68k/machine.h"
#include "x68k/render.h"
#include "x68k/state.h"
#include "x68k/video_replay.h"

namespace {

const uint32_t PORT = 0xe8e003;

// プログラムを $FF0010 に置いた IPL ROM で起動する
void boot(x68k::Machine& m, const std::vector<uint16_t>& program) {
    static uint8_t ipl[x68k::Machine::IPL_SIZE];
    memset(ipl, 0xff, sizeof ipl);
    const uint8_t vectors[8] = {0x00, 0x00, 0x20, 0x00, 0x00, 0xff, 0x00, 0x10};
    memcpy(ipl + 0x10000, vectors, sizeof vectors);
    size_t at = 0x10010;
    for (uint16_t w : program) {
        ipl[at++] = (uint8_t)(w >> 8);
        ipl[at++] = (uint8_t)w;
    }
    ipl[at++] = 0x60; // bra.s *
    ipl[at++] = 0xfe;
    m.setIplRom(ipl, sizeof ipl);
    m.powerOn();
}

void setPort(x68k::Machine& m, uint8_t v) { m.write8(PORT, v, m68k::FC_SUPER_DATA); }

std::vector<uint8_t> save(x68k::Machine& m) {
    std::vector<uint8_t> buf(x68k::stateSize(m) + 4096);
    size_t n = 0;
    CHECK_EQ(x68k::saveState(m, buf.data(), buf.size(), n, x68k::STATE_VERSION), true);
    buf.resize(n);
    return buf;
}

void testPort() {
    printf("write, RESET instruction, power on, state\n");
    auto* m = new x68k::Machine;
    CHECK_EQ(m->video().stereo(), 0);
    boot(*m, {0x4e70}); // reset
    setPort(*m, 0x01);
    CHECK_EQ(m->video().stereo(), 1);
    setPort(*m, 0x0a); // bit3 (ディスプレイの制御) は別のもの
    CHECK_EQ(m->video().stereo(), 2);
    CHECK_EQ(m->read8(PORT, m68k::FC_SUPER_DATA), 0xfa);
    m->write8(0xe8e001, 0x05, m68k::FC_SUPER_DATA); // 隣のレジスタ (コントラスト)
    CHECK_EQ(m->video().stereo(), 2);
    m->write16(PORT - 1, 0x0003, m68k::FC_SUPER_DATA);
    CHECK_EQ(m->video().stereo(), 3);
    const std::vector<uint8_t> both = save(*m);
    m->run(1000); // RESET 命令でシステムポートが 0 に戻る
    CHECK_EQ(m->video().stereo(), 0);
    setPort(*m, 0x02);
    m->powerOn();
    CHECK_EQ(m->video().stereo(), 0);
    setPort(*m, 0x01);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*m, both.data(), both.size(), err), true);
    CHECK_EQ(m->video().stereo(), 3);
    delete m;
}

void testRenderLink() {
    printf("RenderLink: attach, writes, RESET, state load\n");
    auto* m = new x68k::Machine;
    boot(*m, {0x4e70}); // reset
    const std::vector<uint8_t> none = save(*m);
    setPort(*m, 0x01);
    auto* shadow = new x68k::Video;
    auto* renderer = new x68k::Renderer(*shadow);
    static uint32_t ring[1u << 14];
    x68k::VideoJournal journal;
    journal.init(ring, 14);
    x68k::VideoReplayer replayer(journal, *shadow, *renderer);
    x68k::RenderLink link;
    auto drain = [&] {
        journal.publish();
        while (replayer.step()) {
        }
    };
    link.attach(*m, journal, *shadow, replayer);
    CHECK_EQ(shadow->stereo(), 1); // つないだときの値が写る
    setPort(*m, 0x02);
    drain();
    CHECK_EQ(shadow->stereo(), 2);
    m->run(1000); // RESET 命令
    drain();
    CHECK_EQ(shadow->stereo(), 0);
    setPort(*m, 0x01);
    drain();
    CHECK_EQ(shadow->stereo(), 1);
    const char* err = nullptr;
    CHECK_EQ(x68k::loadState(*m, none.data(), none.size(), err), true);
    drain();
    CHECK_EQ(shadow->stereo(), 0);
    setPort(*m, 0x02);
    m->powerOn();
    drain();
    CHECK_EQ(shadow->stereo(), 0);
    link.detach(*m);
    delete m;
    delete renderer;
    delete shadow;
}

// フレームの終わりを数え、そのときに Renderer が覚えた値を取っておく
struct Frames : x68k::Renderer {
    std::vector<uint8_t> stereo;
    explicit Frames(const x68k::Video& v) : Renderer(v) {}
    void onFrameEnd() override {
        Renderer::onFrameEnd();
        stereo.push_back(frameStereo());
    }
};

// Renderer は、表示期間の終わり (onFrameEnd()) のビットを覚える。表示期間の途中で書いた値は、そのフレームのものになる
// (表示期間の上のほうのラスタ割り込みで書くソフトがある)
void testFrameEnd() {
    printf("the renderer keeps the bits at the end of the display period\n");
    auto* m = new x68k::Machine;
    boot(*m, {});
    auto* r = new Frames(m->video());
    static uint32_t pixels[x68k::Renderer::MAX_WIDTH * x68k::Renderer::MAX_HEIGHT];
    r->setTarget(pixels, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_WIDTH, x68k::Renderer::MAX_HEIGHT);
    m->setLineListener(r);
    CHECK_EQ(r->frameStereo(), 0);
    // フレームの終わりごとに次の値を書く: そのフレームの間ずっと同じ値で、終わりに覚える
    const uint8_t values[] = {1, 2, 1, 0, 2, 3, 1};
    size_t done = 0;
    for (uint8_t v : values) {
        setPort(*m, v);
        while (r->stereo.size() == done) m->run(2000);
        CHECK_EQ(r->stereo.size(), done + 1);
        CHECK_EQ(r->stereo[done], v);
        CHECK_EQ(r->frameStereo(), v);
        done = r->stereo.size();
    }
    // 表示期間の途中 (垂直表示期間の中のラスタ) で書いた値も、そのフレームの終わりに覚える
    setPort(*m, 1);
    const int mid = (m->video().verticalDisplayStart() + m->video().verticalDisplayEnd()) / 2;
    while (m->rasterLine() != mid) m->run(200);
    CHECK_EQ(r->stereo.size(), done);
    setPort(*m, 2);
    while (r->stereo.size() == done) m->run(2000);
    CHECK_EQ(r->stereo[done], 2);
    m->setLineListener(nullptr);
    delete r;
    delete m;
}

// $E8E002 のワードに書いた時刻を覚える Machine
struct Probe : x68k::Machine {
    uint64_t wroteAt = 0;
    void write16(uint32_t addr, uint16_t value, int fc) override {
        if (addr == PORT - 1) wroteAt = cycles();
        x68k::Machine::write16(addr, value, fc);
    }
};

// 最初のフレームの終わりの時刻と、そのときのビット
struct FirstEnd : x68k::LineListener {
    x68k::Machine& m;
    uint64_t at = 0;
    int stereo = -1;
    explicit FirstEnd(x68k::Machine& machine) : m(machine) {}
    void onRaster(int) override {}
    void onFrameEnd() override {
        if (stereo >= 0) return;
        at = m.cycles();
        stereo = m.video().stereo();
    }
};

// 長い命令 (MOVEM。書き終わるまで 120 サイクルほど) の最後にビットを書く。命令の途中で表示期間が終わったフレームは、
// 書く前の値で終える (垂直帰線期間に入ってすぐ書くソフトで、終わったフレームが反対の目のものにならないように)
void testOrder() {
    printf("a frame that ended before the write keeps the old bits\n");
    auto program = [](int nops, bool write) {
        std::vector<uint16_t> p = {
            0x41f9, 0x00e8, 0xdfc8, // lea $e8dfc8,a0 (プリンタのポート。MOVEM の最後のワードが $E8E002 に入る)
            // movea.l #$000e0001,a6: 最後のワードが 1。その前のワードは $E8E000 (コントラスト) に入るので、
            // 今と同じ 14 にして、コントラストの書き込みでは周辺機器が同期されないようにする
            0x2c7c, 0x000e, 0x0001,
        };
        for (int i = 0; i < nops; i++) p.push_back(0x4e71);
        if (write) {
            p.push_back(0x48d0); // movem.l d0-d7/a0-a6,(a0)
            p.push_back(0x7fff);
        }
        return p;
    };
    static const int RUN = 40000, SLACK = 8;
    const auto setup = [](x68k::Machine& m) {
        // 電源を入れてすぐに表示が始まり、20 ラスタで表示期間が終わる
        const uint16_t regs[9] = {91, 9, 17, 81, 567, 0, 0, 20, 27};
        for (int i = 0; i < 9; i++) m.write16(0xe80000 + (uint32_t)i * 2, regs[i], m68k::FC_SUPER_DATA);
    };
    uint64_t end = 0;
    {
        auto* m = new x68k::Machine;
        boot(*m, program(RUN / 4, false));
        setup(*m);
        FirstEnd f(*m);
        m->setLineListener(&f);
        m->run(RUN - 200);
        end = f.at;
        CHECK_EQ(f.stereo, 0);
        m->setLineListener(nullptr);
        delete m;
    }
    CHECK_EQ(end > 2000 && end < (uint64_t)RUN - 2000, true);
    // NOP の数から書く時刻を見積もる (NOP 1 つのサイクル数はバスの待ちで変わるので、2 回走らせて測る)
    uint64_t at100 = 0, at200 = 0;
    for (int i = 0; i < 2; i++) {
        auto* m = new Probe;
        boot(*m, program(i ? 200 : 100, true));
        setup(*m);
        m->run(RUN - 200);
        (i ? at200 : at100) = m->wroteAt;
        delete m;
    }
    const int perNop = (int)(at200 - at100) / 100;
    CHECK_EQ(perNop >= 4 && perNop <= 16 && at100 > 0, true);
    const int mid = perNop > 0 ? 100 + (int)((int64_t)(end - at100) / perNop) : 1000;
    int inside = 0, before = 0, after = 0, wrong = 0;
    for (int nops = mid - 60; nops < mid + 60; nops += 1) {
        auto* m = new Probe;
        boot(*m, program(nops, true));
        setup(*m);
        FirstEnd f(*m);
        m->setLineListener(&f);
        m->run(RUN - 200);
        CHECK_EQ(m->video().stereo(), 1);
        if (m->wroteAt + SLACK < end) {
            wrong += f.stereo != 1;
            before++;
        } else if (m->wroteAt > end + SLACK) {
            wrong += f.stereo != 0;
            after++;
            inside += m->wroteAt < end + 100;
        }
        m->setLineListener(nullptr);
        delete m;
    }
    CHECK_EQ(wrong, 0);
    CHECK_EQ(before > 10 && after > 10, true);
    CHECK_EQ(inside > 3, true); // 命令の途中で表示期間が終わる場合を通った
}

} // namespace

int main() {
    testPort();
    testRenderLink();
    testFrameEnd();
    testOrder();
    return finish();
}
