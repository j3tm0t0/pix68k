// VNC のサーバのソケットを使わない部分 (platform/vnc.h。#499) のテスト: 手順、画素の形、変わった矩形、
// FramebufferUpdate の書き出し、keysym から USB のキー、ポインタ
#include "platform/vnc.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>
#include <vector>

using namespace platform;
using namespace platform::vnc;

struct Events {
    int pixelFormats = 0;
    PixelFormat pf;
    int encodings = 0;
    bool desktopSize = false;
    int requests = 0;
    bool incremental = false;
    uint16_t rx = 0, ry = 0, rw = 0, rh = 0;
    std::vector<uint32_t> keys; // down << 31 | keysym
    int pointers = 0;
    uint8_t mask = 0;
    uint16_t px = 0, py = 0;
    void onPixelFormat(const PixelFormat& f) {
        pixelFormats++;
        pf = f;
    }
    void onEncodings(bool ds) {
        encodings++;
        desktopSize = ds;
    }
    void onUpdateRequest(bool inc, uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
        requests++;
        incremental = inc;
        rx = x, ry = y, rw = w, rh = h;
    }
    void onKey(bool down, uint32_t ks) { keys.push_back((down ? 0x80000000u : 0) | ks); }
    void onPointer(uint8_t m, uint16_t x, uint16_t y) {
        pointers++;
        mask = m, px = x, py = y;
    }
};

static std::vector<uint8_t> drain(Server& s) {
    std::vector<uint8_t> v(s.out(), s.out() + s.outLen());
    s.consumed(s.outLen());
    return v;
}

static bool feedStr(Server& s, Events& e, const char* str) { return s.feed((const uint8_t*)str, (unsigned)strlen(str), e); }

static void testHandshake38() {
    Server s;
    Events e;
    s.start(768, 512, "pix68k");
    std::vector<uint8_t> v = drain(s);
    CHECK_EQ(v.size(), 12u);
    CHECK_EQ(memcmp(v.data(), "RFB 003.008\n", 12), 0);
    CHECK_EQ(feedStr(s, e, "RFB 003.008\n"), true);
    v = drain(s);
    CHECK_EQ(v.size(), 2u); // 種類の数 1、None
    CHECK_EQ(v[0], 1);
    CHECK_EQ(v[1], 1);
    const uint8_t none = 1;
    CHECK_EQ(s.feed(&none, 1, e), true);
    v = drain(s);
    CHECK_EQ(v.size(), 4u); // SecurityResult OK
    CHECK_EQ(get32(v.data()), 0u);
    CHECK_EQ(s.ready(), false);
    const uint8_t shared = 1;
    CHECK_EQ(s.feed(&shared, 1, e), true);
    CHECK_EQ(s.ready(), true);
    v = drain(s);
    CHECK_EQ(v.size(), 24u + 6u);
    CHECK_EQ(get16(v.data()), 768);
    CHECK_EQ(get16(v.data() + 2), 512);
    CHECK_EQ(v[4], 32);  // bpp
    CHECK_EQ(v[5], 24);  // depth
    CHECK_EQ(v[7], 1);   // true colour
    CHECK_EQ(v[14], 16); // R の位置
    CHECK_EQ(get32(v.data() + 20), 6u);
    CHECK_EQ(memcmp(v.data() + 24, "pix68k", 6), 0);
}

static Server readyServer(Events& e) {
    Server s;
    s.start(768, 512, "pix68k");
    feedStr(s, e, "RFB 003.008\n");
    const uint8_t b[2] = {1, 1};
    s.feed(b, 2, e);
    drain(s);
    return s;
}

static void testHandshakeOld() {
    // 3.3: サーバが None を決め (4 バイト)、SecurityResult は送らない
    Server s;
    Events e;
    s.start(256, 256, "x");
    drain(s);
    CHECK_EQ(feedStr(s, e, "RFB 003.003\n"), true);
    std::vector<uint8_t> v = drain(s);
    CHECK_EQ(v.size(), 4u);
    CHECK_EQ(get32(v.data()), 1u);
    const uint8_t shared = 0;
    CHECK_EQ(s.feed(&shared, 1, e), true);
    CHECK_EQ(s.ready(), true);
    // 3.7: 種類から選ぶが、None では SecurityResult を送らない
    Server t;
    t.start(256, 256, "x");
    drain(t);
    CHECK_EQ(feedStr(t, e, "RFB 003.007\n"), true);
    CHECK_EQ(drain(t).size(), 2u);
    const uint8_t none = 1;
    CHECK_EQ(t.feed(&none, 1, e), true);
    CHECK_EQ(t.outLen(), 0u);
    CHECK_EQ(t.feed(&shared, 1, e), true);
    CHECK_EQ(t.ready(), true);
    // ほかの版 (Apple の 3.889 など) は 3.3 として扱う (RFC 6143 の付録 A)
    Server a;
    a.start(256, 256, "x");
    drain(a);
    CHECK_EQ(feedStr(a, e, "RFB 003.889\n"), true);
    CHECK_EQ(a.minor(), 3);
    CHECK_EQ(drain(a).size(), 4u);
    // 使い回しても、前の接続の読みかけ (ClientCutText の本文) を引き継がない
    Events e3;
    Server r = readyServer(e3);
    const uint8_t cutHead[] = {6, 0, 0, 0, 0, 0, 1, 0};
    CHECK_EQ(r.feed(cutHead, 8, e3), true);
    r.start(256, 256, "x");
    drain(r);
    CHECK_EQ(feedStr(r, e3, "RFB 003.008\n"), true);
    CHECK_EQ(drain(r).size(), 2u);
    // RFB でない、None 以外を選んだ
    Server b;
    b.start(256, 256, "x");
    CHECK_EQ(feedStr(b, e, "GET / HTTP/1.1\r\n"), false);
    Server c;
    c.start(256, 256, "x");
    drain(c);
    feedStr(c, e, "RFB 003.008\n");
    drain(c);
    const uint8_t vncAuth = 2;
    CHECK_EQ(c.feed(&vncAuth, 1, e), false);
    std::vector<uint8_t> v2 = drain(c);
    CHECK_EQ(v2.size() > 8, true);
    CHECK_EQ(get32(v2.data()), 1u); // 失敗と理由
}

static void testMessages() {
    Events e;
    Server s = readyServer(e);
    // 全部を 1 バイトずつ送っても、まとめて送っても同じに読む
    std::vector<uint8_t> m;
    // SetPixelFormat (16bpp RGB565、ビッグエンディアン)
    uint8_t pf[20] = {0};
    PixelFormat f;
    f.bpp = 16, f.depth = 16, f.bigEndian = 1, f.rmax = 31, f.gmax = 63, f.bmax = 31, f.rshift = 11, f.gshift = 5, f.bshift = 0;
    writePixelFormat(pf + 4, f);
    m.insert(m.end(), pf, pf + 20);
    // SetEncodings: Raw、CopyRect、DesktopSize
    const uint8_t enc[] = {2, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 0xff, 0xff, 0xff, 0x21};
    m.insert(m.end(), enc, enc + sizeof enc);
    // ClientCutText 5 バイト (読み捨てる)
    const uint8_t cut[] = {6, 0, 0, 0, 0, 0, 0, 5, 'h', 'e', 'l', 'l', 'o'};
    m.insert(m.end(), cut, cut + sizeof cut);
    // FramebufferUpdateRequest
    const uint8_t req[] = {3, 1, 0, 1, 0, 2, 0x03, 0x00, 0x02, 0x00};
    m.insert(m.end(), req, req + sizeof req);
    // KeyEvent 'a' 押す、離す
    const uint8_t k1[] = {4, 1, 0, 0, 0, 0, 0, 'a'};
    const uint8_t k2[] = {4, 0, 0, 0, 0, 0, 0xff, 0x0d};
    m.insert(m.end(), k1, k1 + 8);
    m.insert(m.end(), k2, k2 + 8);
    // PointerEvent
    const uint8_t pt[] = {5, 5, 0x01, 0x00, 0x00, 0x80};
    m.insert(m.end(), pt, pt + 6);
    for (int pass = 0; pass < 2; pass++) {
        Events ev;
        Server t = readyServer(ev);
        if (pass == 0) {
            CHECK_EQ(t.feed(m.data(), (unsigned)m.size(), ev), true);
        } else {
            for (uint8_t b : m) CHECK_EQ(t.feed(&b, 1, ev), true);
        }
        CHECK_EQ(ev.pixelFormats, 1);
        CHECK_EQ(ev.pf.bpp, 16);
        CHECK_EQ(ev.pf.bigEndian, 1);
        CHECK_EQ(ev.pf.gmax, 63);
        CHECK_EQ(ev.encodings, 1);
        CHECK_EQ(ev.desktopSize, true);
        CHECK_EQ(ev.requests, 1);
        CHECK_EQ(ev.incremental, true);
        CHECK_EQ(ev.rx, 1);
        CHECK_EQ(ev.ry, 2);
        CHECK_EQ(ev.rw, 768);
        CHECK_EQ(ev.rh, 512);
        CHECK_EQ(ev.keys.size(), 2u);
        CHECK_EQ(ev.keys[0], 0x80000000u | 'a');
        CHECK_EQ(ev.keys[1], 0xff0du);
        CHECK_EQ(ev.pointers, 1);
        CHECK_EQ(ev.mask, 5);
        CHECK_EQ(ev.px, 256);
        CHECK_EQ(ev.py, 128);
    }
    // カラーマップを頼まれたら切る
    Events e2;
    Server u = readyServer(e2);
    uint8_t cm[20] = {0};
    cm[4] = 8, cm[5] = 8, cm[7] = 0; // true colour でない
    CHECK_EQ(u.feed(cm, 20, e2), false);
    // 知らないメッセージ
    Server w = readyServer(e2);
    const uint8_t bad = 99;
    CHECK_EQ(w.feed(&bad, 1, e2), false);
    (void)s;
}

static void hex(const char* h, uint8_t* out, int n) {
    for (int i = 0; i < n; i++) {
        unsigned v = 0;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static void testDes() {
    // FIPS 46 の例としてよく使われる値 (鍵 133457799BBCDFF1、平文 0123456789ABCDEF)
    uint8_t key[8], in[8], out[8], want[8];
    hex("133457799bbcdff1", key, 8);
    hex("0123456789abcdef", in, 8);
    hex("85e813540f0ab405", want, 8);
    desEncrypt(key, in, out);
    CHECK_EQ(memcmp(out, want, 8), 0);
    // VNC の答え。期待値は OpenSSL (openssl enc -des-ecb) で、バイトごとにビットを逆にした鍵で作った
    uint8_t ch[16], resp[16], w[16];
    for (int i = 0; i < 16; i++) ch[i] = (uint8_t)i;
    vncAuthResponse("password", ch, resp);
    hex("b866924125c8eebb9debc1db61c538e2", w, 16);
    CHECK_EQ(memcmp(resp, w, 16), 0);
    vncAuthResponse("abc", ch, resp); // 短いパスワードは 0 で埋める
    hex("9c22b4f2088c3465a1562c4b9d6edb04", w, 16);
    CHECK_EQ(memcmp(resp, w, 16), 0);
    vncAuthResponse("password-longer", ch, resp); // 先頭 8 文字だけを使う
    hex("b866924125c8eebb9debc1db61c538e2", w, 16);
    CHECK_EQ(memcmp(resp, w, 16), 0);
}

static void testAuth() {
    uint8_t ch[16], resp[16];
    for (int i = 0; i < 16; i++) ch[i] = (uint8_t)(0xa0 + i);
    for (int minor : {3, 7, 8}) {
        for (int good = 0; good < 2; good++) {
            Server s;
            Events e;
            s.start(768, 512, "pix68k", "secret12", ch);
            drain(s);
            char ver[13];
            snprintf(ver, sizeof ver, "RFB 003.%03d\n", minor);
            CHECK_EQ(feedStr(s, e, ver), true);
            std::vector<uint8_t> v = drain(s);
            if (minor == 3) {
                CHECK_EQ(v.size(), 4u + 16u);
                CHECK_EQ(get32(v.data()), 2u);
                CHECK_EQ(memcmp(v.data() + 4, ch, 16), 0);
            } else {
                CHECK_EQ(v.size(), 2u);
                CHECK_EQ(v[1], 2);
                const uint8_t none = 1; // 出していない種類は断る
                Server t;
                t.start(768, 512, "pix68k", "secret12", ch);
                drain(t);
                feedStr(t, e, ver);
                drain(t);
                CHECK_EQ(t.feed(&none, 1, e), false);
                const uint8_t vnc = 2;
                CHECK_EQ(s.feed(&vnc, 1, e), true);
                v = drain(s);
                CHECK_EQ(v.size(), 16u);
                CHECK_EQ(memcmp(v.data(), ch, 16), 0);
            }
            vncAuthResponse(good ? "secret12-and-more" : "secret13", ch, resp);
            CHECK_EQ(s.feed(resp, 16, e), good == 1);
            v = drain(s);
            CHECK_EQ(v.size() >= 4, true);
            CHECK_EQ(get32(v.data()), good ? 0u : 1u);
            if (!good) {
                CHECK_EQ(s.authFailed(), true);
                CHECK_EQ(v.size(), minor >= 8 ? 4u + 4u + 21u : 4u); // 3.8 だけ理由を送る
                continue;
            }
            CHECK_EQ(s.authenticated(), true);
            const uint8_t shared = 1;
            CHECK_EQ(s.feed(&shared, 1, e), true);
            CHECK_EQ(s.ready(), true);
        }
    }
    // None のときは authenticated() は false
    Events e;
    Server n = readyServer(e);
    CHECK_EQ(n.authenticated(), false);
}

static void testConverter() {
    PixelConverter c;
    const uint32_t px[2] = {0xff123456u, 0x00ffffffu};
    uint8_t out[8];
    c.convert(px, 2, out);
    CHECK_EQ(out[0], 0x56);
    CHECK_EQ(out[1], 0x34);
    CHECK_EQ(out[2], 0x12);
    CHECK_EQ(out[3], 0); // 上の 8 ビットは消す
    PixelFormat f;
    f.bpp = 16, f.depth = 16, f.bigEndian = 1, f.rmax = 31, f.gmax = 63, f.bmax = 31, f.rshift = 11, f.gshift = 5, f.bshift = 0;
    CHECK_EQ(formatSupported(f), true);
    c.setup(f);
    CHECK_EQ(c.bytesPerPixel(), 2u);
    const uint32_t white = 0xffffff, red = 0xff0000;
    c.convert(&white, 1, out);
    CHECK_EQ(get16(out), 0xffff);
    c.convert(&red, 1, out);
    CHECK_EQ(get16(out), 0xf800);
    f.bigEndian = 0;
    c.setup(f);
    c.convert(&red, 1, out);
    CHECK_EQ(out[0], 0x00);
    CHECK_EQ(out[1], 0xf8);
    // 8bpp BGR233
    PixelFormat g;
    g.bpp = 8, g.depth = 8, g.rmax = 7, g.gmax = 7, g.bmax = 3, g.rshift = 0, g.gshift = 3, g.bshift = 6;
    CHECK_EQ(formatSupported(g), true);
    c.setup(g);
    c.convert(&white, 1, out);
    CHECK_EQ(out[0], 0xff);
    // 収まらない形
    PixelFormat h = g;
    h.rshift = 6;
    CHECK_EQ(formatSupported(h), false);
    h = g;
    h.bpp = 24;
    CHECK_EQ(formatSupported(h), false);
}

static void testDirty() {
    const int W = 40, H = 20; // 区画は 3 × 2 (端は 8 画素と 4 ライン)
    std::vector<uint32_t> shadow(W * H, 0), src(W * H, 0);
    Canvas c{src.data(), W, H, W, H};
    Rect r[64];
    CHECK_EQ(dirtyRects(shadow.data(), c, r, 64, false), 0u);
    CHECK_EQ(dirtyRects(shadow.data(), c, r, 64, true), 1u);
    CHECK_EQ(r[0].w, W);
    CHECK_EQ(r[0].h, H);
    // 上の 8 ビットの違いは数えない
    src[5] = 0xff000000u;
    CHECK_EQ(dirtyRects(shadow.data(), c, r, 64, false), 0u);
    // 左と右の区画が変わった (1 行目)。つながらないので 2 つ
    src[1 * W + 3] = 0x111111;
    src[2 * W + 35] = 0x222222;
    unsigned n = dirtyRects(shadow.data(), c, r, 64, false);
    CHECK_EQ(n, 2u);
    CHECK_EQ(r[0].x, 0);
    CHECK_EQ(r[0].w, 16);
    CHECK_EQ(r[0].h, 16);
    CHECK_EQ(r[1].x, 32);
    CHECK_EQ(r[1].w, 8); // 端の区画は短い
    // 真ん中も変わると 1 つにつながる
    src[0 * W + 20] = 0x333333;
    n = dirtyRects(shadow.data(), c, r, 64, false);
    CHECK_EQ(n, 1u);
    CHECK_EQ(r[0].w, W);
    // 2 行目 (4 ライン)
    src[18 * W + 0] = 0x444444;
    n = dirtyRects(shadow.data(), c, r, 64, false);
    CHECK_EQ(n, 2u);
    CHECK_EQ(r[1].y, 16);
    CHECK_EQ(r[1].h, 4);
    // 写したら変わっていない
    applyRects(shadow.data(), c, r, n);
    CHECK_EQ(dirtyRects(shadow.data(), c, r, 64, false), 0u);
    // 入りきらなければ、下をまとめる (1 行に 2 つまで出るので、max 3 では 1 行目のあと)
    src[1 * W + 3] = 1;
    src[1 * W + 35] = 1;
    src[18 * W + 3] = 1;
    src[18 * W + 35] = 1;
    n = dirtyRects(shadow.data(), c, r, 4, false);
    CHECK_EQ(n, 3u);
    CHECK_EQ(r[2].y, 16);
    CHECK_EQ(r[2].w, W);
    // 頼まれた範囲で切る
    {
        Rect q[3] = {{0, 0, 16, 16}, {32, 0, 8, 16}, {0, 16, 40, 4}};
        Region g;
        CHECK_EQ(g.empty(), true);
        CHECK_EQ(clipRects(q, 3, g), 0u);
        g.add(8, 8, 0, 4); // 幅 0 は足さない
        CHECK_EQ(g.empty(), true);
        g.add(8, 8, 20, 4);
        g.add(30, 10, 4, 8); // 合わせて (8, 8)〜(34, 18)
        CHECK_EQ(g.x1, 34);
        CHECK_EQ(g.y1, 18);
        CHECK_EQ(clipRects(q, 3, g), 3u);
        CHECK_EQ(q[0].x, 8);
        CHECK_EQ(q[0].y, 8);
        CHECK_EQ(q[0].w, 8);
        CHECK_EQ(q[0].h, 8);
        CHECK_EQ(q[1].x, 32);
        CHECK_EQ(q[1].w, 2);
        CHECK_EQ(q[2].y, 16);
        CHECK_EQ(q[2].h, 2);
        CHECK_EQ(q[2].w, 26);
        Rect o[1] = {{100, 100, 4, 4}};
        CHECK_EQ(clipRects(o, 1, g), 0u);
    }
    // X68000 の画面が相手の画面より小さい: 足りない分は黒
    std::vector<uint32_t> small(8 * 8, 0x00abcdef);
    Canvas d{small.data(), 8, 8, W, H};
    std::vector<uint32_t> sh2(W * H, 0);
    n = dirtyRects(sh2.data(), d, r, 64, false);
    CHECK_EQ(n, 1u);
    CHECK_EQ(r[0].w, 16);
    applyRects(sh2.data(), d, r, n);
    CHECK_EQ(sh2[0], 0xabcdefu);
    CHECK_EQ(sh2[8], 0u);
    CHECK_EQ(sh2[8 * W], 0u);
}

static void testHeartbeat() {
    Rect r[1];
    Region full;
    full.add(0, 0, 768, 512);
    // 差分を頼まれていれば 1 画素 (矩形を 0 個にしない)
    CHECK_EQ(heartbeatRects(full, 768, 512, false, r), 1u);
    CHECK_EQ(r[0].x, 0);
    CHECK_EQ(r[0].w, 1);
    CHECK_EQ(r[0].h, 1);
    Region part;
    part.add(100, 50, 20, 10);
    CHECK_EQ(heartbeatRects(part, 768, 512, false, r), 1u);
    CHECK_EQ(r[0].x, 100);
    CHECK_EQ(r[0].y, 50);
    CHECK_EQ(r[0].w, 1);
    // 全体を頼まれていれば頼まれた範囲
    CHECK_EQ(heartbeatRects(part, 768, 512, true, r), 1u);
    CHECK_EQ(r[0].w, 20);
    CHECK_EQ(r[0].h, 10);
    // 画面の外だけを頼まれていれば送らない
    Region out;
    out.add(800, 600, 10, 10);
    CHECK_EQ(heartbeatRects(out, 768, 512, false, r), 0u);
    CHECK_EQ(heartbeatRects(out, 768, 512, true, r), 0u);
    CHECK_EQ(heartbeatRects(Region(), 768, 512, false, r), 0u);

    // shadow を無効にすると全部の区画が変わったことになり、色は残る (知らせは今の色で送る)
    std::vector<uint32_t> img(64 * 32), shadow(64 * 32);
    for (size_t i = 0; i < img.size(); i++) img[i] = (uint32_t)(i * 2654435761u) & 0xffffff;
    shadow = img;
    Canvas c{img.data(), 64, 32, 64, 32};
    Rect rects[16];
    CHECK_EQ(dirtyRects(shadow.data(), c, rects, 16, false), 0u);
    invalidateShadow(shadow.data(), shadow.size());
    const unsigned n = dirtyRects(shadow.data(), c, rects, 16, false);
    unsigned area = 0;
    for (unsigned i = 0; i < n; i++) area += (unsigned)rects[i].w * rects[i].h;
    CHECK_EQ(area, 64u * 32u);
    Canvas sh{shadow.data(), 64, 32, 64, 32};
    uint32_t px[4];
    sh.row(10, 5, 4, px);
    CHECK_EQ(px[0], img[5 * 64 + 10]);
    CHECK_EQ(px[3], img[5 * 64 + 13]);
}

static void testWriter() {
    const int W = 4, H = 2;
    uint32_t src[W * H];
    for (int i = 0; i < W * H; i++) src[i] = 0x010203u * (uint32_t)(i + 1);
    Canvas c{src, W, H, W, H};
    PixelConverter conv;
    Rect r[2] = {{0, 0, 4, 1}, {1, 1, 2, 1}};
    // 小さなバッファで少しずつ書いても、まとめて書いても同じ
    std::vector<uint8_t> all;
    {
        UpdateWriter w;
        w.begin(r, 2, &c, &conv, false);
        uint8_t buf[4096];
        const unsigned n = w.fill(buf, sizeof buf);
        all.assign(buf, buf + n);
        CHECK_EQ(w.active(), false);
        CHECK_EQ(all.size(), 4u + 12 + 16 + 12 + 8);
    }
    {
        UpdateWriter w;
        w.begin(r, 2, &c, &conv, false);
        std::vector<uint8_t> v;
        uint8_t buf[13]; // 矩形の頭 (12 バイト) が入る大きさなら、小さくてよい
        for (int guard = 0; w.active() && guard < 1000; guard++) {
            const unsigned n = w.fill(buf, sizeof buf);
            v.insert(v.end(), buf, buf + n);
        }
        CHECK_EQ(v == all ? 1 : 0, 1);
    }
    CHECK_EQ(all[0], 0);
    CHECK_EQ(get16(&all[2]), 2);
    CHECK_EQ(get16(&all[4 + 4]), 4); // w
    CHECK_EQ(get32(&all[4 + 8]), 0u); // Raw
    CHECK_EQ(all[16], 0x03); // 1 画素目 0x010203 の B
    // 2 つ目の矩形 (1, 1) は src[5]
    const unsigned p2 = 4 + 12 + 16;
    CHECK_EQ(get16(&all[p2]), 1);
    CHECK_EQ(get16(&all[p2 + 2]), 1);
    CHECK_EQ(all[p2 + 12], (uint8_t)(src[5] & 0xff));
    // DesktopSize だけの更新
    UpdateWriter d;
    Canvas c2{src, W, H, 512, 256};
    d.begin(r, 2, &c2, &conv, true);
    uint8_t buf[64];
    const unsigned n = d.fill(buf, sizeof buf);
    CHECK_EQ(n, 16u);
    CHECK_EQ(get16(buf + 2), 1);
    CHECK_EQ(get16(buf + 8), 512);
    CHECK_EQ(get16(buf + 10), 256);
    CHECK_EQ((int32_t)get32(buf + 12), ENC_DESKTOP_SIZE);
    // 矩形が 0 個の更新
    UpdateWriter z;
    z.begin(r, 0, &c, &conv, false);
    CHECK_EQ(z.fill(buf, sizeof buf), 4u);
    CHECK_EQ(z.active(), false);
}

static void testKeys() {
    KeyMap k;
    // 'a' は A のキー、SHIFT なし。'A' は SHIFT あり
    CHECK_EQ(keysymToKey('a', k), true);
    CHECK_EQ(k.usage, 0x04);
    CHECK_EQ(k.shift, 0);
    CHECK_EQ(keysymToKey('A', k), true);
    CHECK_EQ(k.usage, 0x04);
    CHECK_EQ(k.shift, 1);
    // JIS 配列: '@' は [ の左のキー (USB 0x2f) を SHIFT なし、'"' は 2 を SHIFT あり
    CHECK_EQ(keysymToKey('@', k), true);
    CHECK_EQ(k.usage, 0x2f);
    CHECK_EQ(k.shift, 0);
    CHECK_EQ(keysymToKey('"', k), true);
    CHECK_EQ(k.usage, 0x1f);
    CHECK_EQ(k.shift, 1);
    CHECK_EQ(keysymToKey(0xff0d, k), true);
    CHECK_EQ(k.usage, 0x28);
    CHECK_EQ(k.shift, -1);
    CHECK_EQ(keysymToKey(0xffbe, k), true); // F1
    CHECK_EQ(k.usage, 0x3a);
    CHECK_EQ(keysymToKey(0xffc9, k), true); // F12
    CHECK_EQ(k.usage, 0x45);
    CHECK_EQ(keysymToKey(0xffb0, k), true); // KP_0
    CHECK_EQ(k.usage, 0x62);
    CHECK_EQ(keysymToKey(0xffb5, k), true); // KP_5
    CHECK_EQ(k.usage, 0x5d);
    CHECK_EQ(keysymToKey(0xffe3, k), true); // Control_L
    CHECK_EQ(k.usage, 0);
    CHECK_EQ(k.mod, MOD_LCTRL);
    CHECK_EQ(keysymToKey(0x12345, k), false);

    KeyState s;
    uint8_t mods = 0, keys[6];
    // US 配列の相手が SHIFT + 2 で '@' を打つ: SHIFT を押したまま '@' が来る。X68000 には SHIFT を離して送る
    CHECK_EQ(s.event(true, 0xffe1), true);
    s.report(mods, keys);
    CHECK_EQ(mods, MOD_LSHIFT);
    CHECK_EQ(s.event(true, '@'), true);
    s.report(mods, keys);
    CHECK_EQ(mods, 0);
    CHECK_EQ(keys[0], 0x2f);
    // オートリピートは変わらない
    CHECK_EQ(s.event(true, '@'), false);
    // SHIFT を先に離してから、キーを離す (keysym は '2' で来る): 同じ usage でないので、keysym で探す
    CHECK_EQ(s.event(false, 0xffe1), true);
    CHECK_EQ(s.event(false, '@'), true);
    s.report(mods, keys);
    CHECK_EQ(keys[0], 0);
    // 押したときと違う keysym で離しても (SHIFT を先に離した 'A' → 'a')、同じ usage なら離す
    s.event(true, 0xffe1);
    s.event(true, 'A');
    s.report(mods, keys);
    CHECK_EQ(mods, MOD_LSHIFT);
    CHECK_EQ(keys[0], 0x04);
    s.event(false, 0xffe1);
    CHECK_EQ(s.event(false, 'a'), true);
    s.report(mods, keys);
    CHECK_EQ(keys[0], 0);
    CHECK_EQ(mods, 0);
    // SHIFT を先に離し、SHIFT なしの字 ('2') で離したと送ってくるクライアント: 組の表で '@' を離す
    s.event(true, 0xffe1);
    s.event(true, '@');
    s.event(false, 0xffe1);
    CHECK_EQ(s.event(false, '2'), true);
    s.report(mods, keys);
    CHECK_EQ(keys[0], 0);
    // 2 つの記号を押したまま SHIFT を離し、SHIFT なしの字で離す (US 配列。'@' と '"' は X68000 では別のキー)
    s.event(true, 0xffe1);
    s.event(true, '@');
    s.event(true, '"');
    s.event(false, 0xffe1);
    // '2' は US では '@'、JIS では '"' の組なので両方を離す ('\'' を離すときには残っていない)
    CHECK_EQ(s.event(false, '2'), true);
    s.report(mods, keys);
    for (int i = 0; i < 6; i++) CHECK_EQ(keys[i], 0);
    CHECK_EQ(mods, 0);
    CHECK_EQ(s.event(false, '\''), false);
    // JIS 配列で SHIFT + 6 の '&' と SHIFT + 7 の ' を押したまま SHIFT を離し、'7'、'6' の順で離す。
    // '7' は US 配列なら '&' の組なので、当てはまる両方を離す (押したままにならない)
    s.event(true, 0xffe1);
    s.event(true, '&');
    s.event(true, '\'');
    s.event(false, 0xffe1);
    CHECK_EQ(s.event(false, '7'), true);
    s.event(false, '6');
    s.report(mods, keys);
    for (int i = 0; i < 6; i++) CHECK_EQ(keys[i], 0);
    CHECK_EQ(mods, 0);
    // JIS 配列のクライアント: SHIFT + 2 の '"' を '2' で離す ('"' と '2' は X68000 でも同じキーなので usage で見つかる)。
    // JIS の SHIFT + : の '*' を ':' で離す (X68000 では '*' は : のキーの SHIFT。usage で見つかる)
    s.event(true, '*');
    CHECK_EQ(s.event(false, ':'), true);
    // JIS の SHIFT + ; の '+' を ';' で離す (X68000 の JIS 配列で '+' は ; のキー)
    s.event(true, '+');
    CHECK_EQ(s.event(false, ';'), true);
    // US の SHIFT + = の '+' を '=' で離す (組の表で見つける)
    s.event(true, '+');
    CHECK_EQ(s.event(false, '='), true);
    s.report(mods, keys);
    for (int i = 0; i < 6; i++) CHECK_EQ(keys[i], 0);
    // CTRL を押しているときは SHIFT を置き換えない
    s.event(true, 0xffe3);
    s.event(true, 'c');
    s.report(mods, keys);
    CHECK_EQ(mods, MOD_LCTRL);
    CHECK_EQ(keys[0], 0x06);
    s.releaseAll();
    s.report(mods, keys);
    CHECK_EQ(mods, 0);
    CHECK_EQ(keys[0], 0);
    // 7 つ目は捨てる
    const char seven[] = "qwertyu";
    for (int i = 0; i < 7; i++) CHECK_EQ(s.event(true, (uint32_t)seven[i]), i < 6);
}

// X68000 の側のまね: コア 0 が送ったイベントをフレームの初めに受け取り (x68k::Mouse と同じく移動量を溜め、押した
// ボタンを覚える)、pollEvery フレームに 1 回パケットを送る (±127 を超えた分は捨てる)。IOCS はパケットごとに加速を
// 掛けてカーソルを動かし、画面の端で止める。iocs が false なら IOCS はカーソルを動かさない (マウスを直接読むソフト。
// パケットの移動量の合計 rawX、rawY を見る)
struct FakeX68k {
    bool iocs = true;
    int w = 768, h = 512;
    int curX = 300, curY = 200; // IOCS のカーソル
    long rawX = 0, rawY = 0;    // パケットで送った移動量の合計
    int pollEvery = 1;          // 0 ならパケットを送らない (マウスを読まない)
    bool alwaysBusy = false;    // フレームの終わりには、いつも次のパケットを送っている途中
    int hold = 0;               // コア 0 で送れずに残す回数 (コア 1 へのキューが一杯)
    struct Ev2 {
        int dx, dy;
        uint8_t b;
    };
    std::vector<Ev2> held;
    uint8_t buttons = 0, latched = 0, sentButtons = 0;
    std::vector<int> clickX, clickY; // 左ボタンを押したと送ったパケットのときのカーソルの位置
    struct Ev {
        int dx, dy;
        uint8_t b;
    };
    std::vector<Ev> queue;
    uint16_t queued = 0, dispatched = 0;
    uint32_t packets = 0, packetsAtDispatch = 0;
    int accX = 0, accY = 0;
    long frames = 0;
    void push(int dx, int dy, uint8_t b) {
        if (hold > 0 || !held.empty()) {
            held.push_back(Ev2{dx, dy, b});
            return;
        }
        queue.push_back(Ev{dx, dy, b});
        queued++;
    }
    // コア 0 に残した分を送る (問い合わせのたびに呼ぶ)
    void tick() {
        if (hold > 0) {
            hold--;
            return;
        }
        for (const Ev2& e : held) {
            queue.push_back(Ev{e.dx, e.dy, e.b});
            queued++;
        }
        held.clear();
    }
    void frame() {
        for (const Ev& e : queue) {
            accX += e.dx;
            accY += e.dy;
            latched |= (uint8_t)(e.b & ~buttons);
            buttons = e.b;
            dispatched++;
            packetsAtDispatch = packets;
        }
        queue.clear();
        frames++;
        if (pollEvery == 0 || frames % pollEvery != 0) return;
        const uint8_t b = (uint8_t)(buttons | latched);
        latched = 0;
        int px = accX > 127 ? 127 : accX < -128 ? -128 : accX;
        int py = accY > 127 ? 127 : accY < -128 ? -128 : accY;
        accX = accY = 0;
        packets++;
        rawX += px;
        rawY += py;
        if (iocs) {
            curX += iocsMouseAccel(px);
            curY += iocsMouseAccel(py);
            curX = curX < 0 ? 0 : curX >= w ? w - 1 : curX;
            curY = curY < 0 ? 0 : curY >= h ? h - 1 : curY;
        }
        if ((b & 1) && !(sentButtons & 1)) {
            clickX.push_back(curX);
            clickY.push_back(curY);
        }
        sentButtons = b;
    }
    MouseFeedback fb() const {
        MouseFeedback f;
        f.queued = queued;
        f.dispatched = dispatched;
        const uint32_t since = packets - packetsAtDispatch;
        f.sent = since >= 2 || (since == 1 && !alwaysBusy);
        f.pending = !held.empty();
        f.iocsX = (int16_t)curX;
        f.iocsY = (int16_t)curY;
        return f;
    }
};

// フレームを進めながら、送るものがある間 PointerPacer から X68000 に送る (1 フレームに何回か問い合わせる)。
// refuse が 0 でなければ、その回数だけ送るのを断る (設定メニューを開いている)
static void pump(PointerPacer& p, FakeX68k& m, int frames, int* refuse = nullptr) {
    for (int f = 0; f < frames; f++) {
        for (int k = 0; k < 8; k++) {
            int dx, dy;
            uint8_t b;
            m.tick();
            if (p.next(m.fb(), dx, dy, b)) {
                CHECK_EQ(dx >= -127 && dx <= 127 && dy >= -127 && dy <= 127, true);
                if (refuse && *refuse > 0) {
                    (*refuse)--;
                    continue;
                }
                m.push(dx, dy, b);
                p.sent(m.fb());
            }
        }
        m.frame();
    }
}

static void testPointer() {
    CHECK_EQ(pointerButtons(1), 1); // 左
    CHECK_EQ(pointerButtons(2), 4); // 中
    CHECK_EQ(pointerButtons(4), 2); // 右
    CHECK_EQ(pointerButtons(8), 0); // ホイールは送らない

    // IOCS の加速 (ROM で測った値)
    const int accel[][2] = {{1, 1},   {3, 3},   {4, 5},    {7, 8},    {12, 15},  {15, 18},  {16, 40}, {17, 42},
                            {23, 57}, {24, 90}, {27, 101}, {31, 116}, {32, 160}, {39, 195}, {40, 250}, {43, 268},
                            {47, 293}, {48, 360}, {50, 375}, {51, 382}};
    for (const auto& a : accel) {
        CHECK_EQ(iocsMouseAccel(a[0]), a[1]);
        CHECK_EQ(iocsMouseAccel(-a[0]), -a[1]);
    }
    CHECK_EQ(iocsMouseAccel(0), 0);

    {
        // IOCS: 最初に IOCS かを見てから左上に寄せて動かすので、X68000 のカーソルがどこにあっても合う。
        // イベントの数は一周する
        PointerPacer p;
        FakeX68k m;
        m.queued = m.dispatched = 65530;
        m.curX = 500, m.curY = 400;
        p.event(0, 123, 45, 768, 512);
        pump(p, m, 30);
        CHECK_EQ(p.iocsMode(), true);
        CHECK_EQ(m.curX, 123);
        CHECK_EQ(m.curY, 45);
        CHECK_EQ(p.idle(), true);
        // 大きく動かしても (加速と ±127 で、そのまま送るとずれる) 合う
        const int path[][2] = {{700, 500}, {10, 20}, {384, 256}, {767, 0}, {1, 510}, {400, 300}, {405, 302}, {399, 299}};
        for (const auto& q : path) {
            p.event(0, q[0], q[1], 768, 512);
            pump(p, m, 20);
            CHECK_EQ(m.curX, q[0]);
            CHECK_EQ(m.curY, q[1]);
        }
        // 細かいイベントがフレームより速く来ても (重ねて送る) 合う
        for (int i = 0; i < 200; i++) {
            p.event(0, 400 + (i * 37) % 300, 300 - (i * 13) % 250, 768, 512);
            pump(p, m, i % 3 == 0 ? 1 : 0);
        }
        pump(p, m, 40);
        CHECK_EQ(m.curX, 400 + (199 * 37) % 300);
        CHECK_EQ(m.curY, 300 - (199 * 13) % 250);
        // X68000 の側でずれても (USB のマウスで動かした)、VNC のカーソルが端に着けば合う
        m.curX += 40;
        m.curY -= 30;
        p.event(0, 0, 0, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.curX, 0);
        CHECK_EQ(m.curY, 0);
        p.event(0, 200, 100, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.curX, 200);
        CHECK_EQ(m.curY, 100);
        // クリックは、その前の移動を送り終えてから (押した位置が合う)。X68000 がマウスを 3 フレームに 1 回しか
        // 読まなくても、押したことと次の移動が 1 パケットに混ざらない
        m.pollEvery = 3;
        m.clickX.clear();
        m.clickY.clear();
        p.event(0, 650, 420, 768, 512);
        p.event(1, 650, 420, 768, 512);
        p.event(0, 650, 420, 768, 512);
        p.event(0, 30, 40, 768, 512);
        p.event(1, 31, 41, 768, 512);
        p.event(1, 300, 200, 768, 512); // ドラッグ
        p.event(0, 300, 200, 768, 512);
        p.event(1, 500, 100, 768, 512);
        p.event(0, 500, 100, 768, 512);
        pump(p, m, 120);
        CHECK_EQ(m.clickX.size(), 3u);
        if (m.clickX.size() == 3) {
            CHECK_EQ(m.clickX[0], 650);
            CHECK_EQ(m.clickY[0], 420);
            CHECK_EQ(m.clickX[1], 31);
            CHECK_EQ(m.clickY[1], 41);
            CHECK_EQ(m.clickX[2], 500);
            CHECK_EQ(m.clickY[2], 100);
        }
        CHECK_EQ(m.curX, 500);
        CHECK_EQ(m.curY, 100);
        CHECK_EQ(m.sentButtons, 0);
        CHECK_EQ(p.buttons(), 0);
        m.pollEvery = 1;
        // X68000 がしばらくマウスを読まない間に大きく動かしても、読み始めたら合う (送った分を重ねない)
        m.pollEvery = 0;
        p.event(0, 700, 480, 768, 512);
        pump(p, m, 30);
        p.event(0, 20, 30, 768, 512);
        pump(p, m, 30);
        m.pollEvery = 1;
        pump(p, m, 30);
        CHECK_EQ(m.curX, 20);
        CHECK_EQ(m.curY, 30);
        // 送れなかった (設定メニューを開いていた) ものは送り直す
        int refuse = 5;
        p.event(0, 600, 300, 768, 512);
        p.event(1, 600, 300, 768, 512);
        pump(p, m, 30, &refuse);
        CHECK_EQ(m.curX, 600);
        CHECK_EQ(m.curY, 300);
        CHECK_EQ(m.sentButtons, 1);
        p.event(0, 600, 300, 768, 512);
        pump(p, m, 5);
        CHECK_EQ(m.sentButtons, 0);
        // X68000 が入力を受けない間のクリックは届かず、最後の位置とボタンの状態だけが届く
        m.clickX.clear();
        p.hold(1, 100, 100, 768, 512);
        p.hold(0, 100, 100, 768, 512);
        p.hold(0, 200, 150, 768, 512);
        CHECK_EQ(p.holding(), true);
        pump(p, m, 10);
        CHECK_EQ(m.curX, 600);
        p.resume();
        CHECK_EQ(p.holding(), false);
        pump(p, m, 20);
        CHECK_EQ(m.clickX.size(), 0u);
        CHECK_EQ(m.curX, 200);
        CHECK_EQ(m.curY, 150);
        p.hold(1, 220, 150, 768, 512); // 押したまま受けるようになれば、押したことは届く
        p.resume();
        pump(p, m, 20);
        CHECK_EQ(m.sentButtons, 1);
        p.event(0, 220, 150, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.sentButtons, 0);
        // 押したまま受けなくなり (カーネルがボタンを離す)、その間に離して動かしても、戻ったときに押し直さない
        p.event(1, 300, 200, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.sentButtons, 1);
        m.clickX.clear();
        m.sentButtons = 0; // OpenMenu() の releaseAll()
        p.releasedByHost();
        p.hold(0, 400, 250, 768, 512);
        p.resume();
        bool repressed = false;
        for (int i = 0; i < 20; i++) {
            pump(p, m, 1);
            if (m.sentButtons != 0) repressed = true;
        }
        CHECK_EQ(repressed, false);
        CHECK_EQ(m.clickX.size(), 0u);
        CHECK_EQ(m.curX, 400);
        CHECK_EQ(m.curY, 250);
        // 受けなくなる前にためていたクリックも、あとで送らない
        m.pollEvery = 0;
        p.event(0, 500, 250, 768, 512);
        p.event(1, 500, 250, 768, 512);
        p.event(0, 500, 250, 768, 512);
        pump(p, m, 2);
        p.releasedByHost();
        m.pollEvery = 1;
        pump(p, m, 20);
        CHECK_EQ(m.clickX.size(), 0u);
        CHECK_EQ(m.curX, 500);
        // 受けるようになった直後のイベントは、覚えたものを置き換える
        p.hold(1, 450, 250, 768, 512);
        p.event(0, 460, 260, 768, 512);
        CHECK_EQ(p.holding(), false);
        p.resume();
        pump(p, m, 20);
        CHECK_EQ(m.clickX.size(), 0u);
        CHECK_EQ(m.curX, 460);
        CHECK_EQ(m.curY, 260);
        p.event(0, 600, 300, 768, 512);
        pump(p, m, 20);
        // 相手の画面の大きさが変わっても (DesktopSize)、合う
        m.w = 512;
        m.h = 512;
        m.curX = m.curX < 511 ? m.curX : 511;
        p.resize(512, 512);
        p.event(0, 100, 50, 512, 512);
        pump(p, m, 30);
        CHECK_EQ(m.curX, 100);
        CHECK_EQ(m.curY, 50);
        // ためるイベントがあふれても止まらず、最後の位置とボタンに着く
        for (int i = 0; i < 100; i++) p.event((uint8_t)(i & 1), 10 + i * 3, 20 + i, 512, 512);
        p.event(0, 400, 400, 512, 512);
        pump(p, m, 200);
        CHECK_EQ(m.curX, 400);
        CHECK_EQ(m.curY, 400);
        CHECK_EQ(m.sentButtons, 0);
        CHECK_EQ(p.idle(), true);
        // ボタンの変化で一杯になったあとの、ボタンを変えない移動も届く
        for (int i = 0; i < 40; i++) p.event((uint8_t)(i & 1), 300, 200, 512, 512);
        p.event(0, 300, 200, 512, 512);
        p.event(0, 450, 350, 512, 512);
        p.event(0, 460, 360, 512, 512);
        pump(p, m, 300);
        CHECK_EQ(m.curX, 460);
        CHECK_EQ(m.curY, 360);
        CHECK_EQ(m.sentButtons, 0);
        CHECK_EQ(p.idle(), true);
        // フレームの終わりにいつも次のパケットを送っている途中でも止まらない
        m.alwaysBusy = true;
        p.event(0, 300, 300, 512, 512);
        p.event(1, 300, 300, 512, 512);
        p.event(0, 310, 300, 512, 512);
        pump(p, m, 60);
        CHECK_EQ(m.curX, 310);
        CHECK_EQ(m.sentButtons, 0);
        m.alwaysBusy = false;
        // コア 0 で送れずに残っても (コア 1 へのキューが一杯)、押したことと次の移動が混ざらない
        m.clickX.clear();
        p.event(0, 200, 200, 512, 512);
        p.event(1, 200, 200, 512, 512);
        p.event(0, 400, 100, 512, 512);
        for (int i = 0; i < 40; i++) {
            if (i % 2 == 0) m.hold = 3;
            pump(p, m, 1);
        }
        pump(p, m, 20);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) CHECK_EQ(m.clickX[0], 200);
        CHECK_EQ(m.curX, 400);
        CHECK_EQ(m.curY, 100);
        // 画面の大きさが変わっても、位置は合わせ直さず、ボタンにも触らない (ドラッグが切れない、余分なクリックが出ない)
        p.event(1, 100, 100, 512, 512);
        pump(p, m, 20);
        CHECK_EQ(m.sentButtons, 1);
        m.clickX.clear();
        m.pollEvery = 0; // 送れないうちに動かして離し、大きさが変わる
        p.event(1, 450, 450, 512, 512);
        p.event(0, 450, 450, 512, 512);
        pump(p, m, 5);
        p.resize(768, 512);
        m.w = 768;
        m.pollEvery = 1;
        pump(p, m, 30);
        CHECK_EQ(m.sentButtons, 0);
        CHECK_EQ(m.curX, 450);
        CHECK_EQ(m.curY, 450);
        CHECK_EQ(m.clickX.size(), 0u);
        p.event(1, 300, 200, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.sentButtons, 1);
        p.resize(512, 512);
        m.w = 512;
        bool released = false;
        for (int i = 0; i < 30; i++) {
            pump(p, m, 1);
            if (m.sentButtons == 0) released = true;
        }
        CHECK_EQ(released, false);
        CHECK_EQ(m.clickX.size(), 1u);
        p.event(1, 350, 250, 512, 512); // そのままドラッグを続けて離す
        p.event(0, 350, 250, 512, 512);
        pump(p, m, 20);
        CHECK_EQ(m.curX, 350);
        CHECK_EQ(m.curY, 250);
        CHECK_EQ(m.sentButtons, 0);
        CHECK_EQ(m.clickX.size(), 1u);
        // 移動の途中で別の位置を押してから大きさが変わっても、押した位置に届く
        m.clickX.clear();
        m.clickY.clear();
        m.pollEvery = 0;
        p.event(0, 200, 200, 512, 512);
        pump(p, m, 2);
        p.event(1, 400, 300, 512, 512);
        p.resize(768, 512);
        m.w = 768;
        m.pollEvery = 1;
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 30);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) {
            CHECK_EQ(m.clickX[0], 400);
            CHECK_EQ(m.clickY[0], 300);
        }
        CHECK_EQ(m.sentButtons, 0);
        // 移動の途中で縮んでも、押した位置に届く (前の画面で数えた残りの移動量は使わない)
        m.w = 768;
        p.resize(768, 512);
        p.event(0, 700, 300, 768, 512);
        pump(p, m, 20);
        m.clickX.clear();
        m.clickY.clear();
        m.pollEvery = 0;
        p.event(0, 100, 300, 768, 512);
        p.event(1, 400, 300, 768, 512);
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 2);
        m.w = 512;
        m.curX = m.curX < 511 ? m.curX : 511;
        p.resize(512, 512);
        m.pollEvery = 1;
        pump(p, m, 40);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) {
            CHECK_EQ(m.clickX[0], 400);
            CHECK_EQ(m.clickY[0], 300);
        }
        CHECK_EQ(m.curX, 400);
        // 前の画面の右端へ寄せている途中で広がっても、押した位置に届く
        m.clickX.clear();
        m.clickY.clear();
        m.pollEvery = 0;
        p.event(0, 511, 300, 512, 512);
        p.event(1, 400, 300, 512, 512);
        p.event(0, 400, 300, 512, 512);
        pump(p, m, 2);
        m.w = 768;
        p.resize(768, 512);
        m.pollEvery = 1;
        pump(p, m, 40);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) {
            CHECK_EQ(m.clickX[0], 400);
            CHECK_EQ(m.clickY[0], 300);
        }
        CHECK_EQ(m.curX, 400);
        CHECK_EQ(m.sentButtons, 0);
        // 最後の移動がまだ届いていないうちに縮んで、X68000 がカーソルを画面に収めても、押した位置に届く
        m.clickX.clear();
        p.event(0, 513, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.curX, 513);
        m.pollEvery = 0;
        p.event(1, 510, 300, 768, 512);
        p.event(0, 510, 300, 768, 512);
        pump(p, m, 2); // -3 を送って、まだ届いていない
        m.w = 512;
        m.curX = m.curX < 511 ? m.curX : 511;
        p.resize(512, 512);
        m.pollEvery = 1;
        pump(p, m, 40);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) CHECK_EQ(m.clickX[0], 510);
        CHECK_EQ(m.curX, 510);
        // 前の画面の右端へ寄せ始めてすぐ広がっても、押した位置に届く (端を越えて送るはずだった分は送らない)
        m.clickX.clear();
        p.event(0, 100, 300, 512, 512);
        pump(p, m, 20);
        m.pollEvery = 0;
        p.event(0, 511, 300, 512, 512);
        pump(p, m, 2); // 1 つ目を送って、まだ届いていない
        m.w = 768;
        p.resize(768, 512);
        p.event(1, 400, 300, 768, 512);
        p.event(0, 400, 300, 768, 512);
        m.pollEvery = 1;
        pump(p, m, 40);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) CHECK_EQ(m.clickX[0], 400);
        CHECK_EQ(m.curX, 400);
        // 寄せ直している途中で、もう一方の軸の大きさだけが変わっても、寄せ直しは続く
        m.clickX.clear();
        m.clickY.clear();
        p.event(0, 700, 200, 768, 512);
        pump(p, m, 20);
        m.pollEvery = 0;
        p.event(0, 400, 200, 768, 512);
        p.event(1, 400, 200, 768, 512);
        p.event(0, 400, 200, 768, 512);
        pump(p, m, 2);
        m.w = 512;
        m.curX = m.curX < 511 ? m.curX : 511;
        p.resize(512, 512);
        m.pollEvery = 1;
        pump(p, m, 1); // X を寄せ直し始める
        m.h = 256;
        p.resize(512, 256);
        pump(p, m, 40);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) {
            CHECK_EQ(m.clickX[0], 400);
            CHECK_EQ(m.clickY[0], 200);
        }
        CHECK_EQ(m.curX, 400);
        CHECK_EQ(m.curY, 200);
        m.h = 512;
        p.resize(512, 512);
        m.w = 768;
        p.resize(768, 512);
        // 幅だけが変わっても、縦のドラッグは端に飛ばない
        m.w = 512;
        p.event(1, 100, 200, 512, 512);
        pump(p, m, 20);
        m.pollEvery = 0;
        p.event(1, 100, 260, 512, 512);
        pump(p, m, 2);
        m.w = 768;
        p.resize(768, 512);
        m.pollEvery = 1;
        int minY = 1000, maxY = -1;
        for (int i = 0; i < 40; i++) {
            pump(p, m, 1);
            minY = m.curY < minY ? m.curY : minY;
            maxY = m.curY > maxY ? m.curY : maxY;
        }
        CHECK_EQ(minY >= 200, true);
        CHECK_EQ(maxY, 260);
        CHECK_EQ(m.curX, 100);
        p.event(0, 100, 260, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.sentButtons, 0);
        m.w = 512;
        p.resize(512, 512);
        // 縮んだ画面の外を向いていたら、新しい画面に収める
        p.event(0, 700, 500, 768, 512);
        pump(p, m, 20);
        m.w = 512;
        m.h = 256;
        m.curX = m.curX < 511 ? m.curX : 511; // X68000 の側でも収まる
        m.curY = m.curY < 255 ? m.curY : 255;
        p.resize(512, 256);
        p.event(0, 100, 100, 512, 256);
        pump(p, m, 20);
        CHECK_EQ(m.curX, 100);
        CHECK_EQ(m.curY, 100);
        // IOCS がカーソルを動かさなくなったら (端に寄せるとき以外に 4 回続けて動かない)、差をそのまま送る
        m.w = 768;
        m.h = 512;
        p.resize(768, 512);
        m.iocs = false;
        const long rx0 = m.rawX;
        p.event(0, 600, 300, 768, 512);
        pump(p, m, 10);
        p.event(0, 500, 300, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(p.rawMode(), true);
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 10);
        const long rx1 = m.rawX;
        p.event(0, 300, 300, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.rawX - rx1, -100);
        CHECK_EQ(rx1 - rx0, 300); // 動かなくなってからの相手の座標の差 (100 → 400) が、そのまま届いている
    }
    {
        // ドラッグ中に IOCS に切り替わって隅に寄せ直すときは、ボタンを離してから寄せ、着いてから押し直す
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        p.event(1, 400, 300, 768, 512);
        pump(p, m, 5);
        CHECK_EQ(m.sentButtons, 1);
        m.iocs = true;
        m.clickX.clear();
        bool pressedAtCorner = false;
        p.event(1, 420, 310, 768, 512);
        for (int i = 0; i < 60; i++) {
            pump(p, m, 1);
            if (m.curX == 0 && m.curY == 0 && (m.sentButtons & 1)) pressedAtCorner = true;
        }
        CHECK_EQ(p.iocsMode(), true);
        CHECK_EQ(pressedAtCorner, false);
        CHECK_EQ(m.curX, 420);
        CHECK_EQ(m.curY, 310);
        CHECK_EQ(m.sentButtons, 1);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) CHECK_EQ(m.clickX[0], 420);
    }
    {
        // X68000 がマウスを読まない間に端への移動で一杯になっても、そのあとのクリックは届く
        PointerPacer p;
        FakeX68k m;
        p.resize(768, 512);
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 30);
        m.pollEvery = 0;
        for (int i = 0; i < 40; i++) p.event(0, (i & 1) ? 767 : 0, 300, 768, 512);
        p.event(1, 500, 300, 768, 512);
        p.event(0, 500, 300, 768, 512);
        m.pollEvery = 1;
        pump(p, m, 200);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) {
            CHECK_EQ(m.clickX[0], 500);
            CHECK_EQ(m.clickY[0], 300);
        }
        CHECK_EQ(m.curX, 500);
        CHECK_EQ(m.sentButtons, 0);
        // IOCS からマウスを直接読むソフトに替わったあと、端への移動だけでも、差をそのまま送るようになる
        m.iocs = false;
        for (int i = 0; i < 8; i++) {
            p.event(0, (i & 1) ? 0 : 767, 300, 768, 512);
            pump(p, m, 10);
        }
        CHECK_EQ(p.rawMode(), true);
        const long r0 = m.rawX;
        p.event(0, 767, 300, 768, 512);
        pump(p, m, 10);
        p.event(0, 0, 300, 768, 512);
        pump(p, m, 10);
        const long r1 = m.rawX;
        p.event(0, 767, 300, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.rawX - r1, 767);
        CHECK_EQ(r1 - r0, 0); // 0 → 767 → 0
        // 端への移動の途中で切り替わっても、相手の座標の差だけが届く (端に寄せるための分は送らない)
        PointerPacer q;
        FakeX68k n;
        q.resize(768, 512);
        q.event(0, 40, 300, 768, 512);
        pump(q, n, 30);
        CHECK_EQ(q.iocsMode(), true);
        n.iocs = false;
        const long s0 = n.rawX;
        for (int x : {39, 38, 37, 0}) {
            q.event(0, x, 300, 768, 512);
            pump(q, n, 10);
        }
        CHECK_EQ(q.rawMode(), true);
        CHECK_EQ(n.rawX - s0, -40);
        // 端に着いてから切り替わっても、相手の座標の差だけが届く
        PointerPacer q2;
        FakeX68k n2;
        q2.resize(768, 512);
        q2.event(0, 40, 300, 768, 512);
        pump(q2, n2, 30);
        n2.iocs = false;
        const long s1 = n2.rawX;
        for (int x : {0, 1, 2, 3}) {
            q2.event(0, x, 300, 768, 512);
            pump(q2, n2, 10);
        }
        CHECK_EQ(q2.rawMode(), true);
        CHECK_EQ(n2.rawX - s1, -37);
        // 左端に着いた直後に切り替わっても、相手の座標の差だけが届く
        PointerPacer q3;
        FakeX68k n3;
        q3.resize(768, 512);
        q3.event(0, 40, 300, 768, 512);
        pump(q3, n3, 30);
        q3.event(0, 0, 300, 768, 512);
        long s2 = 0;
        for (int i = 0; i < 40 && n3.curX != 0; i++) pump(q3, n3, 1); // 左端に着くまで
        CHECK_EQ(n3.curX, 0);
        n3.iocs = false;
        s2 = n3.rawX;
        pump(q3, n3, 20); // 残りの端押し
        for (int x : {1, 2, 3, 4}) {
            q3.event(0, x, 300, 768, 512);
            pump(q3, n3, 10);
        }
        CHECK_EQ(q3.rawMode(), true);
        CHECK_EQ(n3.rawX - s2, 4);
        // 一杯のときに押して端までドラッグしても、押した位置は変わらない
        PointerPacer d;
        FakeX68k e;
        d.resize(768, 512);
        d.event(0, 400, 300, 768, 512);
        pump(d, e, 30);
        e.pollEvery = 0;
        for (int i = 0; i < 31; i++) d.event(0, (i & 1) ? 767 : 0, 300, 768, 512);
        d.event(1, 500, 300, 768, 512);
        d.event(1, 767, 300, 768, 512);
        d.event(0, 767, 300, 768, 512);
        e.pollEvery = 1;
        pump(d, e, 200);
        CHECK_EQ(e.clickX.size(), 1u);
        if (e.clickX.size() == 1) CHECK_EQ(e.clickX[0], 500);
        CHECK_EQ(e.curX, 767);
        CHECK_EQ(e.sentButtons, 0);
        // ボタンの変化だけで一杯でも、押したあとの端へのドラッグは押した位置を変えない
        d.event(1, 400, 300, 768, 512);
        pump(d, e, 30);
        CHECK_EQ(e.sentButtons, 1);
        e.clickX.clear();
        e.pollEvery = 0;
        for (int i = 0; i < 31; i++) d.event((uint8_t)(i & 1 ? 1 : 0), 100 + i, 300, 768, 512); // 最後は離す
        d.event(1, 500, 300, 768, 512);
        d.event(1, 767, 300, 768, 512);
        e.pollEvery = 1;
        pump(d, e, 300);
        CHECK_EQ(e.clickX.empty(), false);
        if (!e.clickX.empty()) CHECK_EQ(e.clickX.back(), 500);
        CHECK_EQ(e.curX, 767);
        CHECK_EQ(e.sentButtons, 1);
        d.event(0, 767, 300, 768, 512);
        pump(d, e, 20);
        CHECK_EQ(e.sentButtons, 0);
        // ボタンの変化 31 個と移動で一杯のあと、端へ行って戻っても、戻った位置に着く
        e.pollEvery = 0;
        for (int i = 0; i < 31; i++) d.event((uint8_t)(i & 1 ? 0 : 1), 100 + i, 300, 768, 512);
        d.event(1, 600, 300, 768, 512);
        d.event(1, 767, 300, 768, 512);
        d.event(1, 650, 300, 768, 512);
        e.pollEvery = 1;
        pump(d, e, 300);
        CHECK_EQ(e.curX, 650);
        CHECK_EQ(e.sentButtons, 1);
        d.event(0, 650, 300, 768, 512);
        pump(d, e, 20);
        // 一杯で別に覚えた端への移動も、端を越えて送る (X68000 のカーソルがずれていても端に着く)
        e.pollEvery = 0;
        d.event(1, 300, 300, 768, 512);
        for (int i = 0; i < 31; i++) d.event((uint8_t)(i & 1 ? 1 : 0), 100 + i, 300, 768, 512);
        d.event(1, 500, 300, 768, 512);
        d.event(1, 767, 300, 768, 512);
        e.pollEvery = 1;
        pump(d, e, 3); // 少し送ってから、X68000 の側だけ 40 ずれる (USB マウス)
        e.curX = e.curX >= 40 ? e.curX - 40 : 0;
        pump(d, e, 300);
        CHECK_EQ(e.curX, 767);
        d.event(0, 767, 300, 768, 512);
        pump(d, e, 20);
        CHECK_EQ(e.sentButtons, 0);
    }
    {
        // X68000 の画面が広がったことを知る前に、前の右端へ寄せた分が新しい画面で届いても、次の位置に合う
        PointerPacer p;
        FakeX68k m;
        p.resize(768, 512);
        p.event(0, 700, 300, 768, 512);
        pump(p, m, 30);
        CHECK_EQ(m.curX, 700);
        m.w = 1024; // X68000 の画面は先に広がる
        p.event(0, 767, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.curX > 767, true);
        p.resize(1024, 512);
        p.event(0, 750, 300, 1024, 512);
        pump(p, m, 30);
        CHECK_EQ(m.curX, 750);
        CHECK_EQ(m.curY, 300);
    }
    {
        // マウスを直接読むソフトでは、相手が前の画面の大きさのままでも、差は VNC の座標の差のまま
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.resize(768, 512);
        p.event(0, 700, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        const long r0 = m.rawX;
        p.resize(512, 512);
        p.event(0, 650, 300, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.rawX - r0, -50);
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 10);
        CHECK_EQ(m.rawX - r0, -300);
    }
    {
        // IOCS かを見ている途中で縮んでも、差は VNC の座標の差のまま
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.resize(768, 512);
        p.event(0, 700, 300, 768, 512);
        pump(p, m, 1);
        p.resize(512, 512);
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        CHECK_EQ(m.rawX, -300);
    }
    {
        // マウスを直接読むソフトでは、画面が縮んでも差は VNC の座標の差のまま
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.event(0, 700, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        const long rx = m.rawX;
        p.resize(512, 512);
        p.event(0, 400, 300, 512, 512);
        pump(p, m, 20);
        CHECK_EQ(m.rawX - rx, -300);
    }
    {
        // IOCS かを見ている途中で大きさが変わっても、+3 と -3 は対で送る (マウスを直接読むソフトに動きを残さない)
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 1);
        p.resize(512, 512);
        p.event(0, 400, 300, 512, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        CHECK_EQ(m.rawX, 0);
        CHECK_EQ(m.rawY, 0);
    }
    {
        // IOCS がカーソルを動かさない (マウスを直接読む) なら、最初に動きを見ても差し引き 0 で、隅には寄せない。
        // そのあとは差をそのまま送る
        PointerPacer p;
        FakeX68k m;
        m.iocs = false;
        p.event(0, 400, 300, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(p.rawMode(), true);
        CHECK_EQ(p.idle(), true);
        CHECK_EQ(m.rawX, 0);
        CHECK_EQ(m.rawY, 0);
        p.event(0, 100, 500, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.rawX, -300); // ±127 ずつに分けて、捨てられずに届く
        CHECK_EQ(m.rawY, 200);
        // 端に着いても余分には送らない
        p.event(0, 0, 511, 768, 512);
        pump(p, m, 20);
        CHECK_EQ(m.rawX, -400);
        CHECK_EQ(m.rawY, 211);
        // IOCS がカーソルを動かし始めたら (SX-Window を起動した)、隅に寄せ直して合わせる
        m.iocs = true;
        m.curX = 600;
        m.curY = 100;
        p.event(0, 100, 100, 768, 512);
        pump(p, m, 40);
        CHECK_EQ(p.iocsMode(), true);
        CHECK_EQ(m.curX, 100);
        CHECK_EQ(m.curY, 100);
    }
    {
        // IOCS でカーソルが画面の右下の隅にあっても、最初の +3 / -3 の -3 で動くので IOCS と分かる
        PointerPacer p;
        FakeX68k m;
        m.curX = 767;
        m.curY = 511;
        p.event(1, 50, 60, 768, 512); // ボタンを押したままつないだ
        pump(p, m, 30);
        CHECK_EQ(p.iocsMode(), true);
        CHECK_EQ(m.curX, 50);
        CHECK_EQ(m.curY, 60);
        CHECK_EQ(m.clickX.size(), 1u);
        if (m.clickX.size() == 1) CHECK_EQ(m.clickX[0], 50);
    }
}

int main() {
    testHandshake38();
    testHandshakeOld();
    testMessages();
    testDes();
    testAuth();
    testConverter();
    testDirty();
    testHeartbeat();
    testWriter();
    testKeys();
    testPointer();
    return finish();
}
