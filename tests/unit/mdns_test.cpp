// mDNS の答え方 (platform/mdns.h、#421) と、Host: の .local (platform/net_http.h の checkHost()) のテスト
#include "platform/mdns.h"
#include "platform/net_http.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

using namespace platform;
using namespace platform::mdns;

namespace {

// テスト用の問い合わせを組み立てる
struct Msg {
    uint8_t b[1500];
    size_t n = 12;
    Msg(uint16_t id = 0, uint16_t flags = 0) {
        memset(b, 0, sizeof b);
        b[0] = (uint8_t)(id >> 8), b[1] = (uint8_t)id;
        b[2] = (uint8_t)(flags >> 8), b[3] = (uint8_t)flags;
    }
    void count(int section, uint16_t v) { b[4 + section * 2] = (uint8_t)(v >> 8), b[5 + section * 2] = (uint8_t)v; }
    void u16(uint16_t v) { b[n++] = (uint8_t)(v >> 8), b[n++] = (uint8_t)v; }
    void u32(uint32_t v) { u16((uint16_t)(v >> 16)), u16((uint16_t)v); }
    // "a.b.c" を wire 形式で
    void name(const char* s) {
        while (*s) {
            const char* dot = strchr(s, '.');
            const size_t len = dot ? (size_t)(dot - s) : strlen(s);
            b[n++] = (uint8_t)len;
            memcpy(b + n, s, len);
            n += len;
            s += len;
            if (*s == '.') s++;
        }
        b[n++] = 0;
    }
    void ptr(uint16_t off) { u16((uint16_t)(0xC000 | off)); }
    void question(const char* nm, uint16_t type, uint16_t cls = CLASS_IN) {
        name(nm);
        u16(type), u16(cls);
    }
    size_t rdlenAt = 0;
    void rr(const char* nm, uint16_t type, uint16_t cls, uint32_t ttl) {
        name(nm);
        u16(type), u16(cls), u32(ttl);
        rdlenAt = n;
        u16(0);
    }
    void endRR() {
        const size_t len = n - rdlenAt - 2;
        b[rdlenAt] = (uint8_t)(len >> 8), b[rdlenAt + 1] = (uint8_t)len;
    }
};

Responder makeResponder(const char* host = "pix68k", bool service = true) {
    Responder r;
    r.setHost(host);
    r.ip[0] = 192, r.ip[1] = 168, r.ip[2] = 1, r.ip[3] = 50;
    r.service = service;
    return r;
}

// 応答を読み、Answer と Additional の記録の (type) を数える
struct Parsed {
    bool ok = false;
    uint16_t id = 0, flags = 0, qd = 0, an = 0, ns = 0, ar = 0;
    unsigned nA = 0, nPtr = 0, nSrv = 0, nTxt = 0, nNsec = 0;
    bool anyFlushOnShared = false, anyFlush = false;
    uint32_t maxTtl = 0;
    uint8_t aData[4] = {};
};
Parsed parse(const uint8_t* p, size_t n) {
    Parsed r;
    if (n < 12) return r;
    r.id = detail::get16(p), r.flags = detail::get16(p + 2);
    r.qd = detail::get16(p + 4), r.an = detail::get16(p + 6), r.ns = detail::get16(p + 8), r.ar = detail::get16(p + 10);
    size_t pos = 12;
    uint8_t nm[MAX_NAME];
    for (unsigned i = 0; i < r.qd; i++) {
        if (!readName(p, n, pos, nm)) return r;
        pos += 4;
    }
    for (unsigned i = 0; i < (unsigned)(r.an + r.ns + r.ar); i++) {
        detail::RR rr;
        if (!detail::readRR(p, n, pos, rr)) return r;
        if (rr.ttl > r.maxTtl) r.maxTtl = rr.ttl;
        if (rr.cls & 0x8000) r.anyFlush = true;
        switch (rr.type) {
        case TYPE_A:
            r.nA++;
            if (rr.rdLen == 4) memcpy(r.aData, p + rr.rdPos, 4);
            break;
        case TYPE_PTR:
            r.nPtr++;
            if (rr.cls & 0x8000) r.anyFlushOnShared = true;
            break;
        case TYPE_SRV: r.nSrv++; break;
        case TYPE_TXT: r.nTxt++; break;
        case TYPE_NSEC: r.nNsec++; break;
        }
    }
    r.ok = pos == n;
    return r;
}

} // namespace

static void testNames() {
    CHECK_EQ(validLabel("pix68k"), true);
    CHECK_EQ(validLabel("X68000-pi5"), true);
    CHECK_EQ(validLabel(""), false);
    CHECK_EQ(validLabel("a.b"), false);
    CHECK_EQ(validLabel("-a"), false);
    CHECK_EQ(validLabel("a-"), false);
    CHECK_EQ(validLabel("a b"), false);
    char l64[65];
    memset(l64, 'a', 64);
    l64[64] = 0;
    CHECK_EQ(validLabel(l64), false);
    l64[63] = 0;
    CHECK_EQ(validLabel(l64), true);

    char out[MAX_LABEL + 1];
    numberedName("pix68k", 2, out);
    CHECK_EQ(strcmp(out, "pix68k-2"), 0);
    numberedName("pix68k", 13, out);
    CHECK_EQ(strcmp(out, "pix68k-13"), 0);
    numberedName(l64, 2, out); // 63 文字に切る
    CHECK_EQ(strlen(out), 63u);
    CHECK_EQ(strcmp(out + 61, "-2"), 0);

    Responder r = makeResponder();
    const uint8_t host[] = {6, 'p', 'i', 'x', '6', '8', 'k', 5, 'l', 'o', 'c', 'a', 'l', 0};
    CHECK_EQ(memcmp(r.hostName, host, sizeof host), 0);
    const uint8_t upper[] = {6, 'P', 'I', 'X', '6', '8', 'K', 5, 'L', 'o', 'C', 'a', 'L', 0};
    CHECK_EQ(detail::sameName(r.hostName, upper), true);
    const uint8_t other[] = {6, 'p', 'i', 'x', '6', '8', 'j', 5, 'l', 'o', 'c', 'a', 'l', 0};
    CHECK_EQ(detail::sameName(r.hostName, other), false);
}

static void testReadName() {
    Msg m;
    m.name("pix68k.local"); // 12
    const size_t second = m.n;
    m.b[m.n++] = 3, m.b[m.n++] = 'w', m.b[m.n++] = 'w', m.b[m.n++] = 'w';
    m.ptr(12 + 7); // "local"
    uint8_t nm[MAX_NAME];
    size_t pos = second;
    CHECK_EQ(readName(m.b, m.n, pos, nm), true);
    CHECK_EQ(pos, m.n);
    const uint8_t want[] = {3, 'w', 'w', 'w', 5, 'l', 'o', 'c', 'a', 'l', 0};
    CHECK_EQ(memcmp(nm, want, sizeof want), 0);
    // 自分か後ろを指す圧縮は読まない (輪)
    Msg loop;
    loop.ptr(12);
    pos = 12;
    CHECK_EQ(readName(loop.b, loop.n, pos, nm), false);
    // 範囲の外
    Msg cut;
    cut.b[cut.n++] = 10, cut.b[cut.n++] = 'a';
    pos = 12;
    CHECK_EQ(readName(cut.b, cut.n, pos, nm), false);
    // 255 バイトを超える名前
    Msg big;
    for (int i = 0; i < 5; i++) {
        big.b[big.n++] = 60;
        memset(big.b + big.n, 'a', 60);
        big.n += 60;
    }
    big.b[big.n++] = 0;
    pos = 12;
    CHECK_EQ(readName(big.b, big.n, pos, nm), false);
}

static void testAQuery() {
    Responder r = makeResponder();
    Msg q;
    q.count(0, 1);
    q.question("PIX68K.local", TYPE_A); // 大文字小文字を区別しない
    Plan p;
    CHECK_EQ(planReply(r, q.b, q.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_A);
    CHECK_EQ(p.additional, (unsigned)R_HOST_NSEC);
    CHECK_EQ(p.unicast, false);
    CHECK_EQ(p.legacy, false);
    CHECK_EQ((int)p.delay, (int)Plan::NOW);
    uint8_t out[MAX_PACKET];
    const size_t n = buildReply(r, p, p.answers, p.additional, q.b, out, sizeof out);
    Parsed a = parse(out, n);
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.id, 0);
    CHECK_EQ(a.flags, 0x8400);
    CHECK_EQ(a.qd, 0);
    CHECK_EQ(a.an, 1);
    CHECK_EQ(a.ar, 1);
    CHECK_EQ(a.nA, 1u);
    CHECK_EQ(a.nNsec, 1u);
    CHECK_EQ(a.anyFlush, true);
    CHECK_EQ(memcmp(a.aData, r.ip, 4), 0);
    CHECK_EQ(a.maxTtl, TTL_HOST);

    // QU (unicast での答えを望む)
    Msg qu;
    qu.count(0, 1);
    qu.question("pix68k.local", TYPE_A, CLASS_IN | CLASS_TOP);
    CHECK_EQ(planReply(r, qu.b, qu.n, PORT, p), true);
    CHECK_EQ(p.unicast, true);
    CHECK_EQ(p.answers, (unsigned)R_A);

    // AAAA はない: NSEC を Answer に
    Msg q6;
    q6.count(0, 1);
    q6.question("pix68k.local", TYPE_AAAA);
    CHECK_EQ(planReply(r, q6.b, q6.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_HOST_NSEC);
    CHECK_EQ(p.additional, (unsigned)R_A); // ないことの答えには、ある記録を付ける (RFC 6762 の 6.2)

    // A と AAAA を 1 つのパケットで: 待たない (どちらもこちらの unique な名前)。AAAA の NSEC は A と一緒なので Additional
    Msg q46;
    q46.count(0, 2);
    q46.question("pix68k.local", TYPE_A);
    q46.question("pix68k.local", TYPE_AAAA);
    CHECK_EQ(planReply(r, q46.b, q46.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_A);
    CHECK_EQ(p.additional, (unsigned)R_HOST_NSEC);
    CHECK_EQ((int)p.delay, (int)Plan::NOW);
    // A を知っていれば (known answer)、AAAA への NSEC を Answer に出す。A は Additional にも入れない
    Msg q46k;
    q46k.count(0, 2);
    q46k.question("pix68k.local", TYPE_A);
    q46k.question("pix68k.local", TYPE_AAAA);
    q46k.count(1, 1);
    q46k.rr("pix68k.local", TYPE_A, CLASS_IN | CLASS_TOP, 120);
    memcpy(q46k.b + q46k.n, r.ip, 4);
    q46k.n += 4;
    q46k.endRR();
    CHECK_EQ(planReply(r, q46k.b, q46k.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_HOST_NSEC);
    CHECK_EQ(p.additional, 0u);
    CHECK_EQ(p.known, (unsigned)R_A);
    // すぐ答える経路: rate limit は NSEC を回す前 (asked) に掛ける。A だけを 1 秒以内に送ってあっても、NSEC は Answer に出す
    {
        CHECK_EQ(planReply(r, q46.b, q46.n, PORT, p), true);
        RateLimit rl;
        rl.mark(R_A, 1000);
        unsigned ans = rl.allowed(p.asked, 1500, 1000);
        const unsigned moved = moveNsec(ans);
        CHECK_EQ(ans, (unsigned)R_HOST_NSEC);
        CHECK_EQ(moved, 0u);
        CHECK_EQ(rl.allowed((p.additional | moved) & additionalFor(r, ans), 1500, 1000), 0u);
    }
    // 待たせる応答は NSEC を回す前のもの (asked) を覚える。TC の続きで A を知っていると言われたら、NSEC を Answer に出す
    {
        Msg tq(0, 0x0200);
        tq.count(0, 2);
        tq.question("pix68k.local", TYPE_A);
        tq.question("pix68k.local", TYPE_AAAA);
        CHECK_EQ(planReply(r, tq.b, tq.n, PORT, p), true);
        CHECK_EQ(p.answers, (unsigned)R_A);
        CHECK_EQ(p.asked, (unsigned)(R_A | R_HOST_NSEC));
        const uint8_t from[4] = {192, 168, 1, 7};
        Pending pend;
        pend.add(p.asked, p.additional, from, 1450, true);
        pend.known(R_A, from, false, 0);
        const unsigned wantAdd = pend.additional();
        unsigned ans = pend.take();
        const unsigned moved = moveNsec(ans);
        CHECK_EQ(ans, (unsigned)R_HOST_NSEC);
        CHECK_EQ((wantAdd | moved) & additionalFor(r, ans), 0u);
        // 続きがなければ、A を Answer に、NSEC を Additional に
        Pending pend2;
        pend2.add(p.asked, p.additional, from, 1450, true);
        const unsigned wantAdd2 = pend2.additional();
        unsigned ans2 = pend2.take();
        const unsigned moved2 = moveNsec(ans2);
        CHECK_EQ(ans2, (unsigned)R_A);
        CHECK_EQ((wantAdd2 | moved2) & additionalFor(r, ans2), (unsigned)R_HOST_NSEC);
    }
    // ほかの名前の質問もあれば待つ (ほかの機械も答える)
    Msg q2o;
    q2o.count(0, 2);
    q2o.question("pix68k.local", TYPE_A);
    q2o.question("other.local", TYPE_A);
    CHECK_EQ(planReply(r, q2o.b, q2o.n, PORT, p), true);
    CHECK_EQ((int)p.delay, (int)Plan::SHORT);

    // ANY: A と NSEC
    Msg qa;
    qa.count(0, 1);
    qa.question("pix68k.local", TYPE_ANY);
    CHECK_EQ(planReply(r, qa.b, qa.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_A);
    CHECK_EQ(p.additional, (unsigned)R_HOST_NSEC);

    // ほかの名前、ほかのクラス
    Msg qo;
    qo.count(0, 1);
    qo.question("other.local", TYPE_A);
    CHECK_EQ(planReply(r, qo.b, qo.n, PORT, p), false);
    Msg qc;
    qc.count(0, 1);
    qc.question("pix68k.local", TYPE_A, 3);
    CHECK_EQ(planReply(r, qc.b, qc.n, PORT, p), false);
    // pix68k.local.example のようなもの
    Msg qx;
    qx.count(0, 1);
    qx.question("pix68k.local.example", TYPE_A);
    CHECK_EQ(planReply(r, qx.b, qx.n, PORT, p), false);

    // 応答 (QR=1)、OPCODE が 0 でない、RCODE が 0 でないものには答えない
    Msg resp(0, 0x8000);
    resp.count(0, 1);
    resp.question("pix68k.local", TYPE_A);
    CHECK_EQ(planReply(r, resp.b, resp.n, PORT, p), false);
    Msg op(0, 0x2000);
    op.count(0, 1);
    op.question("pix68k.local", TYPE_A);
    CHECK_EQ(planReply(r, op.b, op.n, PORT, p), false);
    Msg rc(0, 0x0003);
    rc.count(0, 1);
    rc.question("pix68k.local", TYPE_A);
    CHECK_EQ(planReply(r, rc.b, rc.n, PORT, p), false);
    // 短い、壊れた
    CHECK_EQ(planReply(r, q.b, 11, PORT, p), false);
    CHECK_EQ(planReply(r, q.b, q.n - 1, PORT, p), false);
}

static void testLegacy() {
    Responder r = makeResponder();
    Msg q(0x1234, 0x0100); // RD は見ない
    q.count(0, 2);
    q.question("pix68k.local", TYPE_A);
    // 2 つ目の質問は 1 つ目の名前を圧縮で指す
    q.ptr(12);
    q.u16(TYPE_AAAA), q.u16(CLASS_IN);
    Plan p;
    CHECK_EQ(planReply(r, q.b, q.n, 54321, p), true);
    CHECK_EQ(p.legacy, true);
    CHECK_EQ(p.id, 0x1234);
    CHECK_EQ(p.answers, (unsigned)R_A); // AAAA の NSEC は A と一緒なので Additional
    CHECK_EQ(p.additional, (unsigned)R_HOST_NSEC);
    uint8_t out[MAX_PACKET];
    const size_t n = buildReply(r, p, p.answers, p.additional, q.b, out, sizeof out);
    Parsed a = parse(out, n);
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.id, 0x1234);
    CHECK_EQ(a.qd, 2);
    CHECK_EQ(memcmp(out + 12, q.b + 12, q.n - 12), 0); // 質問はそのまま
    CHECK_EQ(a.anyFlush, false);                       // legacy は cache-flush を付けない
    CHECK_EQ(a.maxTtl, TTL_LEGACY);
}

static void testService() {
    Responder r = makeResponder();
    Msg q;
    q.count(0, 1);
    q.question("_http._tcp.local", TYPE_PTR);
    Plan p;
    CHECK_EQ(planReply(r, q.b, q.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_SVC_PTR);
    CHECK_EQ(p.additional, (unsigned)(R_SRV | R_TXT | R_A | R_HOST_NSEC | R_INST_NSEC));
    CHECK_EQ((int)p.delay, (int)Plan::SHORT); // shared なので待つ
    uint8_t out[MAX_PACKET];
    size_t n = buildReply(r, p, p.answers, p.additional, q.b, out, sizeof out);
    Parsed a = parse(out, n);
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.an, 1);
    CHECK_EQ(a.ar, 5);
    CHECK_EQ(a.nPtr, 1u);
    CHECK_EQ(a.nSrv, 1u);
    CHECK_EQ(a.nTxt, 1u);
    CHECK_EQ(a.nA, 1u);
    CHECK_EQ(a.nNsec, 2u);
    CHECK_EQ(a.anyFlushOnShared, false);

    // TC があれば長く待つ
    Msg tc(0, 0x0200);
    tc.count(0, 1);
    tc.question("_http._tcp.local", TYPE_PTR);
    CHECK_EQ(planReply(r, tc.b, tc.n, PORT, p), true);
    CHECK_EQ((int)p.delay, (int)Plan::LONG);

    // 知っている答え (TTL が半分以上) があれば答えない
    Msg ka;
    ka.count(0, 1);
    ka.count(1, 1);
    ka.question("_http._tcp.local", TYPE_PTR);
    ka.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 4000);
    ka.name("PIX68K._http._tcp.local");
    ka.endRR();
    CHECK_EQ(planReply(r, ka.b, ka.n, PORT, p), false);
    // PTR と SRV を尋ね、SRV を知っている: SRV は答えにも Additional にも入れない
    Msg ks;
    ks.count(0, 2);
    ks.count(1, 1);
    ks.question("_http._tcp.local", TYPE_PTR);
    ks.question("pix68k._http._tcp.local", TYPE_SRV);
    ks.rr("pix68k._http._tcp.local", TYPE_SRV, CLASS_IN, 120);
    ks.u16(0), ks.u16(0), ks.u16(80);
    ks.name("pix68k.local");
    ks.endRR();
    CHECK_EQ(planReply(r, ks.b, ks.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_SVC_PTR);
    CHECK_EQ(p.known, (unsigned)R_SRV);
    CHECK_EQ(p.additional & R_SRV, 0u);
    // TTL が半分より少なければ答える
    Msg ka2;
    ka2.count(0, 1);
    ka2.count(1, 1);
    ka2.question("_http._tcp.local", TYPE_PTR);
    ka2.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 1000);
    ka2.ptr(12); // rdata の名前を圧縮 (_http._tcp.local を指す。こちらのインスタンスではない)
    ka2.endRR();
    CHECK_EQ(planReply(r, ka2.b, ka2.n, PORT, p), true);
    // ほかの機械のインスタンスを知っていても、こちらは答える
    Msg ka3;
    ka3.count(0, 1);
    ka3.count(1, 1);
    ka3.question("_http._tcp.local", TYPE_PTR);
    ka3.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 4500);
    ka3.name("printer._http._tcp.local");
    ka3.endRR();
    CHECK_EQ(planReply(r, ka3.b, ka3.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_SVC_PTR);

    // SRV、TXT、ANY
    Msg qs;
    qs.count(0, 1);
    qs.question("pix68k._http._tcp.local", TYPE_SRV);
    CHECK_EQ(planReply(r, qs.b, qs.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_SRV);
    CHECK_EQ(p.additional, (unsigned)(R_A | R_HOST_NSEC | R_INST_NSEC));
    CHECK_EQ((int)p.delay, (int)Plan::NOW);
    Msg qany;
    qany.count(0, 1);
    qany.question("pix68k._http._tcp.local", TYPE_ANY);
    CHECK_EQ(planReply(r, qany.b, qany.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)(R_SRV | R_TXT));

    // サービスの一覧
    Msg qe;
    qe.count(0, 1);
    qe.question("_services._dns-sd._udp.local", TYPE_PTR);
    CHECK_EQ(planReply(r, qe.b, qe.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_ENUM_PTR);
    CHECK_EQ(p.additional, 0u);

    // DNS-SD を出さないときは答えない
    Responder off = makeResponder("pix68k", false);
    CHECK_EQ(planReply(off, q.b, q.n, PORT, p), false);
    CHECK_EQ(planReply(off, qs.b, qs.n, PORT, p), false);

    // 2 つの質問 (片方は QM) なら multicast で。どちらもこちらの unique な名前なので待たない
    Msg q2;
    q2.count(0, 2);
    q2.question("pix68k.local", TYPE_A, CLASS_IN | CLASS_TOP);
    q2.question("pix68k._http._tcp.local", TYPE_SRV);
    CHECK_EQ(planReply(r, q2.b, q2.n, PORT, p), true);
    CHECK_EQ(p.unicast, false);
    CHECK_EQ((int)p.delay, (int)Plan::NOW);
    // shared の記録 (PTR) も尋ねられたら待つ
    Msg q3;
    q3.count(0, 2);
    q3.question("pix68k.local", TYPE_A);
    q3.question("_http._tcp.local", TYPE_PTR);
    CHECK_EQ(planReply(r, q3.b, q3.n, PORT, p), true);
    CHECK_EQ((int)p.delay, (int)Plan::SHORT);
    // SRV、TXT がないことの答え (NSEC) には、SRV と TXT を付ける
    Msg qn;
    qn.count(0, 1);
    qn.question("pix68k._http._tcp.local", TYPE_AAAA);
    CHECK_EQ(planReply(r, qn.b, qn.n, PORT, p), true);
    CHECK_EQ(p.answers, (unsigned)R_INST_NSEC);
    CHECK_EQ(p.additional, (unsigned)(R_SRV | R_TXT));
}

static void testAnnounceProbe() {
    Responder r = makeResponder();
    uint8_t out[MAX_PACKET];
    size_t n = buildAnnounce(r, out, sizeof out);
    Parsed a = parse(out, n);
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.flags, 0x8400);
    CHECK_EQ(a.an, 5);
    CHECK_EQ(a.ar, 2);
    CHECK_EQ(a.nPtr, 2u);
    CHECK_EQ(a.anyFlushOnShared, false);
    // DNS-SD なし
    Responder off = makeResponder("pix68k", false);
    a = parse(out, buildAnnounce(off, out, sizeof out));
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.an, 1);
    CHECK_EQ(a.ar, 1);

    n = buildProbe(r, out, sizeof out);
    a = parse(out, n);
    CHECK_EQ(a.ok, true);
    CHECK_EQ(a.flags, 0);
    CHECK_EQ(a.qd, 2);
    CHECK_EQ(a.ns, 3);
    CHECK_EQ(a.anyFlush, false);
    // 探りの質問は ANY、QU
    size_t pos = 12;
    uint8_t nm[MAX_NAME];
    CHECK_EQ(readName(out, n, pos, nm), true);
    CHECK_EQ(detail::get16(out + pos), TYPE_ANY);
    CHECK_EQ(detail::get16(out + pos + 2), CLASS_IN | CLASS_TOP);

    // 他の機械の探り (同じ名前) には、すぐに答える (守る)
    Plan p;
    Responder other = makeResponder();
    other.ip[3] = 99;
    uint8_t probe[MAX_PACKET];
    const size_t pn = buildProbe(other, probe, sizeof probe);
    CHECK_EQ(planReply(r, probe, pn, PORT, p), true);
    CHECK_EQ(p.probe, true);
    CHECK_EQ((int)p.delay, (int)Plan::NOW);
    CHECK_EQ(p.unicast, true);
    CHECK_EQ(p.answers, (unsigned)(R_A | R_SRV | R_TXT));

    // 長い名前でも入る
    char l63[64];
    memset(l63, 'z', 63);
    l63[63] = 0;
    Responder big = makeResponder(l63);
    CHECK_EQ(parse(out, buildAnnounce(big, out, sizeof out)).ok, true);
    CHECK_EQ(parse(out, buildProbe(big, out, sizeof out)).ok, true);
    // 入らなければ 0
    CHECK_EQ(buildAnnounce(r, out, 40), 0u);
}

static void testPeer() {
    Responder r = makeResponder();
    // 同じ名前で違うアドレスの答え
    Msg c(0, 0x8400);
    c.count(1, 1);
    c.rr("pix68k.local", TYPE_A, CLASS_IN | CLASS_TOP, 120);
    c.u32(0xC0A80163);
    c.endRR();
    CHECK_EQ((int)checkPeer(r, c.b, c.n, PORT, false), (int)Peer::CONFLICT);
    CHECK_EQ((int)checkPeer(r, c.b, c.n, PORT, true), (int)Peer::CONFLICT);
    CHECK_EQ((int)checkPeer(r, c.b, c.n, 1234, false), (int)Peer::NONE); // 5353 からでない応答は見ない
    // 同じアドレスならぶつからない
    Msg same(0, 0x8400);
    same.count(1, 1);
    same.rr("pix68k.local", TYPE_A, CLASS_IN | CLASS_TOP, 120);
    same.u32(0xC0A80132);
    same.endRR();
    CHECK_EQ((int)checkPeer(r, same.b, same.n, PORT, false), (int)Peer::NONE);
    // 別れの告知 (TTL 0) はぶつからない
    Msg bye(0, 0x8400);
    bye.count(1, 1);
    bye.rr("pix68k.local", TYPE_A, CLASS_IN, 0);
    bye.u32(0xC0A80163);
    bye.endRR();
    CHECK_EQ((int)checkPeer(r, bye.b, bye.n, PORT, false), (int)Peer::NONE);
    // AAAA: 探っている最中だけぶつかる
    Msg v6(0, 0x8400);
    v6.count(1, 1);
    v6.rr("pix68k.local", TYPE_AAAA, CLASS_IN | CLASS_TOP, 120);
    for (int i = 0; i < 4; i++) v6.u32(0x20010db8);
    v6.endRR();
    CHECK_EQ((int)checkPeer(r, v6.b, v6.n, PORT, false), (int)Peer::NONE);
    CHECK_EQ((int)checkPeer(r, v6.b, v6.n, PORT, true), (int)Peer::CONFLICT);
    // SRV が別の機械を指す
    Msg srv(0, 0x8400);
    srv.count(3, 1);
    srv.rr("pix68k._http._tcp.local", TYPE_SRV, CLASS_IN | CLASS_TOP, 120);
    srv.u16(0), srv.u16(0), srv.u16(80);
    srv.name("other.local");
    srv.endRR();
    CHECK_EQ((int)checkPeer(r, srv.b, srv.n, PORT, false), (int)Peer::CONFLICT);
    // 同じ SRV (名前の大文字小文字は別でも、比べるのは中身のバイト。ここでは同じ)
    Msg srv2(0, 0x8400);
    srv2.count(1, 1);
    srv2.rr("pix68k._http._tcp.local", TYPE_SRV, CLASS_IN | CLASS_TOP, 120);
    srv2.u16(0), srv2.u16(0), srv2.u16(80);
    srv2.ptr(12); // pix68k._http._tcp.local の頭を指すが、ここでは宛先の名前として別物
    srv2.endRR();
    CHECK_EQ((int)checkPeer(r, srv2.b, srv2.n, PORT, false), (int)Peer::CONFLICT);
    // 宛先の名前の大文字小文字だけが違う SRV はぶつからない
    Msg srv3(0, 0x8400);
    srv3.count(1, 1);
    srv3.rr("pix68k._http._tcp.local", TYPE_SRV, CLASS_IN | CLASS_TOP, 120);
    srv3.u16(0), srv3.u16(0), srv3.u16(80);
    srv3.name("PIX68K.Local");
    srv3.endRR();
    CHECK_EQ((int)checkPeer(r, srv3.b, srv3.n, PORT, false), (int)Peer::NONE);
    // ポートが違えばぶつかる
    Msg srv4(0, 0x8400);
    srv4.count(1, 1);
    srv4.rr("pix68k._http._tcp.local", TYPE_SRV, CLASS_IN | CLASS_TOP, 120);
    srv4.u16(0), srv4.u16(0), srv4.u16(8080);
    srv4.name("pix68k.local");
    srv4.endRR();
    CHECK_EQ((int)checkPeer(r, srv4.b, srv4.n, PORT, false), (int)Peer::CONFLICT);
    // ほかの名前の答えは関係ない
    Msg o(0, 0x8400);
    o.count(1, 1);
    o.rr("printer.local", TYPE_A, CLASS_IN | CLASS_TOP, 120);
    o.u32(0xC0A80163);
    o.endRR();
    CHECK_EQ((int)checkPeer(r, o.b, o.n, PORT, true), (int)Peer::NONE);
    // こちらの告知はぶつからない
    uint8_t out[MAX_PACKET];
    size_t n = buildAnnounce(r, out, sizeof out);
    CHECK_EQ((int)checkPeer(r, out, n, PORT, true), (int)Peer::NONE); // 同じ中身 (網から返ってきた自分の告知など)
}

static void testTiebreak() {
    // 同時に同じ名前を探っている: アドレスの大きいほうが勝つ (RFC 6762 の 8.2)
    Responder me = makeResponder();
    Responder big = makeResponder();
    big.ip[2] = 200;
    Responder small = makeResponder();
    small.ip[2] = 0;
    uint8_t probe[MAX_PACKET];
    size_t n = buildProbe(big, probe, sizeof probe);
    CHECK_EQ((int)checkPeer(me, probe, n, PORT, true), (int)Peer::LOST);
    CHECK_EQ((int)checkPeer(me, probe, n, PORT, false), (int)Peer::NONE); // 探っていなければ見ない
    n = buildProbe(small, probe, sizeof probe);
    CHECK_EQ((int)checkPeer(me, probe, n, PORT, true), (int)Peer::NONE);
    // 同じ中身 (自分の探りの写し) は負けない
    n = buildProbe(me, probe, sizeof probe);
    CHECK_EQ((int)checkPeer(me, probe, n, PORT, true), (int)Peer::NONE);
    // 相手の記録が多くても、並び順によらず全部を並べて比べる (自分 .50、相手 .51〜.54 と .1 なら、相手の最小の .1 と比べて勝つ)
    auto multi = [&](const uint8_t* last4, int count) {
        Msg q;
        q.count(0, 1);
        q.count(2, (uint16_t)count);
        q.question("pix68k.local", TYPE_ANY, CLASS_IN | CLASS_TOP);
        for (int i = 0; i < count; i++) {
            q.rr("pix68k.local", TYPE_A, CLASS_IN, 120);
            q.u32(0xC0A80100u | last4[i]);
            q.endRR();
        }
        return (int)checkPeer(me, q.b, q.n, PORT, true);
    };
    const uint8_t order1[] = {51, 52, 53, 54, 1};
    CHECK_EQ(multi(order1, 5), (int)Peer::NONE);
    const uint8_t order2[] = {1, 51, 52, 53, 54};
    CHECK_EQ(multi(order2, 5), (int)Peer::NONE);
    const uint8_t higher[] = {60};
    CHECK_EQ(multi(higher, 1), (int)Peer::LOST);
    const uint8_t many[] = {1, 1, 1, 1, 1, 1, 1, 1, 1}; // 比べきれない数は負けにする
    CHECK_EQ(multi(many, 9), (int)Peer::LOST);
    // A の比べ方: 符号なしのバイト (169.254.99.200 と 169.254.200.50 は後者の勝ち)
    Responder a = makeResponder("printer", false), b = makeResponder("printer", false);
    const uint8_t ia[4] = {169, 254, 99, 200}, ib[4] = {169, 254, 200, 50};
    memcpy(a.ip, ia, 4), memcpy(b.ip, ib, 4);
    n = buildProbe(b, probe, sizeof probe);
    CHECK_EQ((int)checkPeer(a, probe, n, PORT, true), (int)Peer::LOST);
    n = buildProbe(a, probe, sizeof probe);
    CHECK_EQ((int)checkPeer(b, probe, n, PORT, true), (int)Peer::NONE);
}

// TC の付いた問い合わせの続き (知っている答えだけのパケット)
static void testKnownAnswers() {
    Responder r = makeResponder();
    Msg q(0, 0x0200); // TC
    q.count(0, 1);
    q.question("_http._tcp.local", TYPE_PTR);
    Plan p;
    CHECK_EQ(planReply(r, q.b, q.n, PORT, p), true);
    CHECK_EQ(p.truncated, true);
    Msg more; // 質問なし、TC なし
    more.count(1, 2);
    more.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 4000);
    more.name("pix68k._http._tcp.local");
    more.endRR();
    more.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 4000);
    more.name("printer._http._tcp.local");
    more.endRR();
    bool tc = true;
    CHECK_EQ(knownAnswers(r, more.b, more.n, tc), (unsigned)R_SVC_PTR);
    CHECK_EQ(tc, false);
    CHECK_EQ(planReply(r, more.b, more.n, PORT, p), false); // 質問がないので、答えることはない
    // TTL が半分より少ない、応答 (QR=1) は数えない
    Msg low(0, 0x0200);
    low.count(1, 1);
    low.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 100);
    low.name("pix68k._http._tcp.local");
    low.endRR();
    CHECK_EQ(knownAnswers(r, low.b, low.n, tc), 0u);
    CHECK_EQ(tc, true);
    Msg resp(0, 0x8400);
    resp.count(1, 1);
    resp.rr("_http._tcp.local", TYPE_PTR, CLASS_IN, 4500);
    resp.name("pix68k._http._tcp.local");
    resp.endRR();
    CHECK_EQ(knownAnswers(r, resp.b, resp.n, tc), 0u);
}

// 待たせている応答 (TC の続きと、複数の相手)
static void testPending() {
    const uint8_t a[4] = {192, 168, 1, 7}, b[4] = {192, 168, 1, 8};
    Pending p;
    CHECK_EQ(p.empty(), true);
    // A が TC 付きで PTR を尋ね、B が A と SRV を尋ねる。A の続きが PTR を知っていれば、PTR だけを除く
    p.add(R_SVC_PTR, 0, a, 1450, true);
    p.add(R_A | R_SRV, 0, b, 1100, false);
    CHECK_EQ(p.due(), 1450u); // TC の待ちは早めない
    p.known(R_SVC_PTR, a, false, 0);
    CHECK_EQ(p.answers(), (unsigned)(R_A | R_SRV));
    // B が知っていると言っても、A の尋ねた記録は除かない
    Pending q;
    q.add(R_SVC_PTR, 0, a, 1450, true);
    q.known(R_SVC_PTR, b, false, 0);
    CHECK_EQ(q.answers(), (unsigned)R_SVC_PTR);
    // 2 つの相手が尋ねた記録は、片方が知っていても除かない
    q.add(R_SVC_PTR, 0, b, 1100, false);
    q.known(R_SVC_PTR, a, false, 0);
    CHECK_EQ(q.answers(), (unsigned)R_SVC_PTR);
    // 続きにさらに TC があれば延ばす
    Pending t;
    t.add(R_SVC_PTR | R_ENUM_PTR, 0, a, 1450, true);
    t.known(R_ENUM_PTR, a, true, 1900);
    CHECK_EQ(t.answers(), (unsigned)R_SVC_PTR);
    CHECK_EQ(t.due(), 1900u);
    // TC がなければ早いほうに
    Pending s2;
    s2.add(R_SVC_PTR, 0, a, 1100, false);
    s2.add(R_ENUM_PTR, 0, b, 1050, false);
    CHECK_EQ(s2.due(), 1050u);
    CHECK_EQ(s2.take(), (unsigned)(R_SVC_PTR | R_ENUM_PTR));
    CHECK_EQ(s2.empty(), true);
    // 取り出したあとは、前の相手を覚えていない
    s2.add(R_SVC_PTR, 0, a, 2000, false);
    s2.known(R_SVC_PTR, a, false, 0);
    CHECK_EQ(s2.empty(), true);
    // Additional にだけ入る記録も、求めた相手が知っていれば除く (PTR だけを尋ね、続きで SRV を知っている)
    Responder r = makeResponder();
    const unsigned ptrAdd = additionalFor(r, R_SVC_PTR);
    Pending k;
    k.add(R_SVC_PTR, ptrAdd, a, 1450, true);
    k.known(R_SRV, a, false, 0);
    CHECK_EQ(k.answers(), (unsigned)R_SVC_PTR);
    CHECK_EQ(k.additional(), ptrAdd & ~(unsigned)R_SRV);
    // ほかの相手も Additional で求めた記録は残す (B が PTR、A が TC 付きで SRV、A が SRV を知っている)
    Pending k2;
    k2.add(R_SVC_PTR, ptrAdd, b, 1100, false);
    k2.add(R_SRV, additionalFor(r, R_SRV), a, 1450, true);
    k2.known(R_SRV, a, false, 0);
    CHECK_EQ(k2.answers() & R_SRV, (unsigned)R_SRV); // B も (Additional として) 求めている
    CHECK_EQ(k2.additional() & R_A, (unsigned)R_A);
    // 答えがなくなれば Additional も送らない
    Pending k3;
    k3.add(R_SVC_PTR, ptrAdd, a, 1450, true);
    k3.known(R_SVC_PTR, a, false, 0);
    CHECK_EQ(k3.empty(), true);
    CHECK_EQ(k3.additional(), 0u);
    // Additional は残った答えから決める
    CHECK_EQ(additionalFor(r, R_A), (unsigned)R_HOST_NSEC);
    CHECK_EQ(additionalFor(r, R_HOST_NSEC), (unsigned)R_A);
    CHECK_EQ(additionalFor(r, R_SVC_PTR), (unsigned)(R_SRV | R_TXT | R_A | R_HOST_NSEC | R_INST_NSEC));
}

static void testRateLimit() {
    RateLimit rl;
    CHECK_EQ(rl.allowed(R_A | R_SRV, 0, 1000), (unsigned)(R_A | R_SRV));
    CHECK_EQ(rl.fresh(R_A, 0), false);
    rl.mark(R_A, 5000);
    CHECK_EQ(rl.allowed(R_A | R_SRV, 5500, 1000), (unsigned)R_SRV);
    CHECK_EQ(rl.allowed(R_A | R_SRV, 5500, 250), (unsigned)(R_A | R_SRV));
    CHECK_EQ(rl.allowed(R_A, 6000, 1000), (unsigned)R_A);
    CHECK_EQ(rl.fresh(R_A, 5000 + 29999), true); // TTL 120 秒の 4 分の 1 は 30 秒
    CHECK_EQ(rl.fresh(R_A, 5000 + 30000), false);
    CHECK_EQ(rl.fresh(R_A | R_SRV, 5001), false);
    CHECK_EQ(rl.nextAllowed(R_A | R_SRV, 5500, 1000), 6000u);
    CHECK_EQ(rl.nextAllowed(R_SRV, 5500, 1000), 5500u);
    CHECK_EQ(rl.nextAllowed(R_A, 7000, 1000), 7000u);
    rl.reset();
    CHECK_EQ(rl.fresh(R_A, 5001), false);
    const uint8_t a[4] = {192, 168, 1, 50}, b[4] = {192, 168, 1, 7}, c[4] = {192, 168, 2, 7}, m[4] = {255, 255, 255, 0};
    CHECK_EQ(sameSubnet(a, b, m), true);
    CHECK_EQ(sameSubnet(a, c, m), false);
}

static void testHostLocal() {
    const uint8_t self[4] = {192, 168, 1, 50};
    auto check = [&](const char* host, const char* name, const char* mdnsName) {
        char req[256];
        snprintf(req, sizeof req, "GET / HTTP/1.1\r\nHost: %s\r\n\r\n", host);
        HttpRequest q;
        if (!parseHttpRequest(req, q)) return -1;
        return (int)checkHost(q, self, name, mdnsName);
    };
    const int OK = (int)HostCheck::OK, OTHER = (int)HostCheck::OTHER;
    CHECK_EQ(check("pix68k.local", "pix68k", nullptr), OK);
    CHECK_EQ(check("PIX68K.Local:80", "pix68k", nullptr), OK);
    CHECK_EQ(check("pix68k.local.", "pix68k", nullptr), OK);
    CHECK_EQ(check("pix68k", "pix68k", nullptr), OK);
    CHECK_EQ(check("pix68k.lan", "pix68k", nullptr), OTHER); // .local だけを足す
    CHECK_EQ(check("pix68k.local.evil.example", "pix68k", nullptr), OTHER);
    CHECK_EQ(check("evil.pix68k.local", "pix68k", nullptr), OTHER);
    CHECK_EQ(check(".local", "pix68k", nullptr), OTHER);
    CHECK_EQ(check("local", "pix68k", nullptr), OTHER);
    CHECK_EQ(check(".local", "", nullptr), OTHER);
    CHECK_EQ(check("x.local", "", nullptr), OTHER);
    // 付け直した名前
    CHECK_EQ(check("pix68k-2.local", "pix68k", "pix68k-2"), OK);
    CHECK_EQ(check("pix68k-2", "pix68k", "pix68k-2"), OTHER); // .local なしは net_name= だけ
    CHECK_EQ(check("pix68k-3.local", "pix68k", "pix68k-2"), OTHER);
    CHECK_EQ(check("pix68k.local", "pix68k", "pix68k-2"), OK);
    CHECK_EQ(check("pix68k-2.local", "pix68k", ""), OTHER);
}

int main() {
    testNames();
    testReadName();
    testAQuery();
    testLegacy();
    testService();
    testAnnounceProbe();
    testPeer();
    testTiebreak();
    testKnownAnswers();
    testPending();
    testRateLimit();
    testHostLocal();
    return finish();
}
