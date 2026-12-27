// VNC (RFB 3.8、RFC 6143) のサーバの、ソケットを使わない部分 (ベアメタル版の vnc=on。baremetal/host_net.cpp の CVncTask。#499)。
//   Server         受け取ったバイトを読み、手順 (版、認証 (None か VNC の認証)、ClientInit) を進め、メッセージを Sink に渡す
//   desEncrypt()   VNC の認証に使う DES (1 ブロック)
//   PixelConverter X68000 の画面 (XRGB8888) を相手の頼んだ画素の形 (8 / 16 / 32bpp の true colour) に直す
//   dirtyRects()   前に送った画面と比べ、変わった 16x16 の区画を横につないだ矩形の並びにする
//   UpdateWriter   FramebufferUpdate (Raw) を少しずつバッファに書く (送れるだけ送り、残りは次に書く)
//   keysymToKey()  X11 の keysym を USB キーボードのキー (HID の usage) と修飾キーに直す
//   KeyState       押しているキーを覚え、USB キーボードのレポート (修飾キーと 6 キー) を作る
//   PointerPacer   絶対座標のポインタを、X68000 のマウスの移動量とボタンにして、1 パケットずつ送る (IOCS の加速の逆を取る)
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "platform/key_type.h"

namespace platform {
namespace vnc {

constexpr uint16_t PORT = 5900;
constexpr int TILE = 16; // 変わったかを比べる区画の大きさ

inline void put16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
inline void put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
inline uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
inline uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// ---- 画素の形 (RFC 6143 7.4) ----

struct PixelFormat {
    uint8_t bpp = 32, depth = 24, bigEndian = 0, trueColour = 1;
    uint16_t rmax = 255, gmax = 255, bmax = 255;
    uint8_t rshift = 16, gshift = 8, bshift = 0;
};

inline void writePixelFormat(uint8_t out[16], const PixelFormat& f) {
    out[0] = f.bpp;
    out[1] = f.depth;
    out[2] = f.bigEndian ? 1 : 0;
    out[3] = f.trueColour ? 1 : 0;
    put16(out + 4, f.rmax);
    put16(out + 6, f.gmax);
    put16(out + 8, f.bmax);
    out[10] = f.rshift;
    out[11] = f.gshift;
    out[12] = f.bshift;
    out[13] = out[14] = out[15] = 0;
}

inline PixelFormat readPixelFormat(const uint8_t in[16]) {
    PixelFormat f;
    f.bpp = in[0];
    f.depth = in[1];
    f.bigEndian = in[2] != 0;
    f.trueColour = in[3] != 0;
    f.rmax = get16(in + 4);
    f.gmax = get16(in + 6);
    f.bmax = get16(in + 8);
    f.rshift = in[10];
    f.gshift = in[11];
    f.bshift = in[12];
    return f;
}

// 直せる形か。カラーマップ (true colour でない) は扱わない
inline bool formatSupported(const PixelFormat& f) {
    if (!f.trueColour || (f.bpp != 8 && f.bpp != 16 && f.bpp != 32)) return false;
    const uint16_t m[3] = {f.rmax, f.gmax, f.bmax};
    const uint8_t s[3] = {f.rshift, f.gshift, f.bshift};
    for (int i = 0; i < 3; i++) {
        if (m[i] == 0 || s[i] >= f.bpp) return false;
        // 最大値 m のビットが画素の幅に収まる
        if (((uint64_t)m[i] << s[i]) >> f.bpp != 0) return false;
    }
    return true;
}

// XRGB8888 を相手の画素の形に直す。色ごとの表を引いて OR する
class PixelConverter {
public:
    PixelConverter() { setup(PixelFormat()); }
    void setup(const PixelFormat& f) {
        bytes_ = f.bpp / 8;
        big_ = f.bigEndian;
        for (unsigned v = 0; v < 256; v++) {
            r_[v] = (uint32_t)((v * f.rmax + 127) / 255) << f.rshift;
            g_[v] = (uint32_t)((v * f.gmax + 127) / 255) << f.gshift;
            b_[v] = (uint32_t)((v * f.bmax + 127) / 255) << f.bshift;
        }
        // 既定の形 (32bpp、リトルエンディアン、R が 16 ビット目) なら、そのまま写せばよい
        identity_ = bytes_ == 4 && !big_ && f.rmax == 255 && f.gmax == 255 && f.bmax == 255 && f.rshift == 16 &&
                    f.gshift == 8 && f.bshift == 0;
    }
    unsigned bytesPerPixel() const { return bytes_; }
    // n 画素を out (n × bytesPerPixel() バイト) に書く
    void convert(const uint32_t* src, unsigned n, uint8_t* out) const {
        if (identity_) {
            for (unsigned i = 0; i < n; i++) {
                const uint32_t p = src[i] & 0xffffffu;
                out[0] = (uint8_t)p;
                out[1] = (uint8_t)(p >> 8);
                out[2] = (uint8_t)(p >> 16);
                out[3] = 0;
                out += 4;
            }
            return;
        }
        for (unsigned i = 0; i < n; i++) {
            const uint32_t s = src[i];
            const uint32_t p = r_[(s >> 16) & 255] | g_[(s >> 8) & 255] | b_[s & 255];
            if (bytes_ == 1) {
                *out++ = (uint8_t)p;
            } else if (bytes_ == 2) {
                if (big_) put16(out, p);
                else out[0] = (uint8_t)p, out[1] = (uint8_t)(p >> 8);
                out += 2;
            } else {
                if (big_) put32(out, p);
                else out[0] = (uint8_t)p, out[1] = (uint8_t)(p >> 8), out[2] = (uint8_t)(p >> 16), out[3] = (uint8_t)(p >> 24);
                out += 4;
            }
        }
    }

private:
    uint32_t r_[256], g_[256], b_[256];
    unsigned bytes_ = 4;
    bool big_ = false;
    bool identity_ = true;
};

// ---- 変わった矩形 ----

struct Rect {
    uint16_t x, y, w, h;
};

// 送る画面 (相手の画面の大きさ cw × ch)。X68000 の画面 (src、srcW × srcH、1 行 srcW 画素) を左上に置き、はみ出た分は
// 切り、足りない分は黒にする (相手が DesktopSize を受けないときに X68000 の画面の大きさが変わった場合)
struct Canvas {
    const uint32_t* src = nullptr;
    int srcW = 0, srcH = 0;
    int cw = 0, ch = 0;
    // (x, y) から n 画素を out に写す (行の中だけ)
    void row(int x, int y, int n, uint32_t* out) const {
        int i = 0;
        if (y < srcH) {
            const uint32_t* s = src + (size_t)y * srcW;
            for (; i < n && x + i < srcW; i++) out[i] = s[x + i] & 0xffffffu;
        }
        for (; i < n; i++) out[i] = 0;
    }
};

// shadow (相手が持っている画面。cw × ch、1 行 cw 画素) と canvas を TILE ごとに比べ、変わった区画を横につないだ矩形を
// out に書いて数を返す (max まで。入りきらなくなったら残りの行を 1 つの矩形にまとめる)。full なら全体を 1 つの矩形にする
inline unsigned dirtyRects(const uint32_t* shadow, const Canvas& c, Rect* out, unsigned max, bool full) {
    if (c.cw <= 0 || c.ch <= 0 || max == 0) return 0;
    if (full) {
        out[0] = Rect{0, 0, (uint16_t)c.cw, (uint16_t)c.ch};
        return 1;
    }
    uint32_t line[TILE];
    unsigned n = 0;
    // 1 行の区画から出る矩形の数の上限 (変わった区画と変わらない区画が交互に並ぶとき)
    const unsigned perRow = ((unsigned)(c.cw + TILE - 1) / TILE + 1) / 2;
    for (int ty = 0; ty < c.ch; ty += TILE) {
        const int th = c.ch - ty < TILE ? c.ch - ty : TILE;
        if (n + perRow + 1 > max) { // 次の行が入りきらないかもしれなければ、ここから下を 1 つにまとめる
            out[n++] = Rect{0, (uint16_t)ty, (uint16_t)c.cw, (uint16_t)(c.ch - ty)};
            return n;
        }
        int runStart = -1;
        for (int tx = 0; tx < c.cw; tx += TILE) {
            const int tw = c.cw - tx < TILE ? c.cw - tx : TILE;
            bool dirty = false;
            for (int y = ty; y < ty + th && !dirty; y++) {
                c.row(tx, y, tw, line);
                if (memcmp(line, shadow + (size_t)y * c.cw + tx, (size_t)tw * 4) != 0) dirty = true;
            }
            if (dirty && runStart < 0) runStart = tx;
            if (!dirty && runStart >= 0) {
                out[n++] = Rect{(uint16_t)runStart, (uint16_t)ty, (uint16_t)(tx - runStart), (uint16_t)th};
                runStart = -1;
            }
        }
        if (runStart >= 0) out[n++] = Rect{(uint16_t)runStart, (uint16_t)ty, (uint16_t)(c.cw - runStart), (uint16_t)th};
    }
    return n;
}

// 頼まれた範囲 (FramebufferUpdateRequest を合わせたもの)。x1、y1 は含まない
struct Region {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    void add(int x, int y, int w, int h) {
        if (w <= 0 || h <= 0) return;
        if (empty()) {
            x0 = x, y0 = y, x1 = x + w, y1 = y + h;
            return;
        }
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + w > x1) x1 = x + w;
        if (y + h > y1) y1 = y + h;
    }
};

// 矩形を region の中に切り詰め、空になったものを除いて、残った数を返す
inline unsigned clipRects(Rect* r, unsigned n, const Region& region) {
    unsigned k = 0;
    for (unsigned i = 0; i < n; i++) {
        const int x0 = r[i].x > region.x0 ? r[i].x : region.x0;
        const int y0 = r[i].y > region.y0 ? r[i].y : region.y0;
        const int x1 = r[i].x + r[i].w < region.x1 ? r[i].x + r[i].w : region.x1;
        const int y1 = r[i].y + r[i].h < region.y1 ? r[i].y + r[i].h : region.y1;
        if (x1 <= x0 || y1 <= y0) continue;
        r[k++] = Rect{(uint16_t)x0, (uint16_t)y0, (uint16_t)(x1 - x0), (uint16_t)(y1 - y0)};
    }
    return k;
}

// 頼まれたまま画面が変わらないときに送る知らせの矩形 (相手が持っている画面から送る)。全体を頼まれていれば
// (full) 頼まれた範囲、そうでなければ頼まれた範囲の左上の 1 画素。矩形が 0 個の更新を受けると次を頼まない
// クライアントがあるので、範囲が画面の外でなければ 1 個は送る (#501)。cw × ch は相手の画面の大きさ
inline unsigned heartbeatRects(const Region& region, int cw, int ch, bool full, Rect* out) {
    if (cw <= 0 || ch <= 0) return 0;
    out[0] = full || region.empty() ? Rect{0, 0, (uint16_t)cw, (uint16_t)ch}
                                    : Rect{(uint16_t)(region.x0 < 0 ? 0 : region.x0), (uint16_t)(region.y0 < 0 ? 0 : region.y0), 1, 1};
    Region screen;
    screen.add(0, 0, cw, ch);
    return clipRects(out, clipRects(out, 1, region), screen);
}

// 相手が持っている画面 (shadow) を、どの画素とも合わない値にする (次の dirtyRects() ですべての区画が変わったことになる)。
// Canvas::row() が返す画素は上位 8 ビットが 0 なので、上位 8 ビットを立てる
inline void invalidateShadow(uint32_t* shadow, size_t pixels) {
    // 色 (下位 24 ビット) は残す (画面が変わらない間の知らせは、shadow から今の色で送る)
    for (size_t i = 0; i < pixels; i++) shadow[i] |= 0xff000000u;
}

// 送った矩形を shadow に写す
inline void applyRects(uint32_t* shadow, const Canvas& c, const Rect* r, unsigned n) {
    for (unsigned i = 0; i < n; i++)
        for (int y = r[i].y; y < r[i].y + r[i].h; y++) c.row(r[i].x, y, r[i].w, shadow + (size_t)y * c.cw + r[i].x);
}

// ---- FramebufferUpdate (Raw) を少しずつ書く ----

constexpr int32_t ENC_RAW = 0;
constexpr int32_t ENC_DESKTOP_SIZE = -223;

class UpdateWriter {
public:
    // 矩形 rects (n 個) を Raw で送る。desktopSize なら、代わりに大きさ (canvas の cw × ch) を知らせる矩形だけを送る
    void begin(const Rect* rects, unsigned n, const Canvas* canvas, const PixelConverter* conv, bool desktopSize) {
        rects_ = rects;
        n_ = desktopSize ? 0 : n;
        canvas_ = canvas;
        conv_ = conv;
        desktop_ = desktopSize;
        stage_ = HEADER;
        rect_ = 0;
        y_ = x_ = 0;
        active_ = true;
    }
    bool active() const { return active_; }
    // out (cap バイト。12 以上) に書けるだけ書き、書いたバイト数を返す。書き終えたら active() が false になる
    unsigned fill(uint8_t* out, unsigned cap) {
        unsigned w = 0;
        while (active_) {
            if (stage_ == HEADER) {
                if (cap - w < 4) break;
                out[w] = 0;
                out[w + 1] = 0;
                put16(out + w + 2, desktop_ ? 1 : n_);
                w += 4;
                stage_ = desktop_ ? DESKTOP : RECT_HEAD;
                if (!desktop_ && n_ == 0) active_ = false;
            } else if (stage_ == DESKTOP) {
                if (cap - w < 12) break;
                putRectHead(out + w, 0, 0, (uint16_t)canvas_->cw, (uint16_t)canvas_->ch, ENC_DESKTOP_SIZE);
                w += 12;
                active_ = false;
            } else if (stage_ == RECT_HEAD) {
                if (cap - w < 12) break;
                const Rect& r = rects_[rect_];
                putRectHead(out + w, r.x, r.y, r.w, r.h, ENC_RAW);
                w += 12;
                y_ = x_ = 0;
                stage_ = r.w && r.h ? PIXELS : RECT_HEAD;
                if (stage_ == RECT_HEAD && ++rect_ == n_) active_ = false;
            } else {
                const Rect& r = rects_[rect_];
                const unsigned bpp = conv_->bytesPerPixel();
                unsigned room = (cap - w) / bpp;
                if (room == 0) break;
                // 1 行の残りか、入る分だけ
                unsigned cnt = (unsigned)(r.w - x_);
                if (cnt > room) cnt = room;
                if (cnt > CHUNK) cnt = CHUNK;
                canvas_->row(r.x + x_, r.y + y_, (int)cnt, line_);
                conv_->convert(line_, cnt, out + w);
                w += cnt * bpp;
                x_ += cnt;
                if (x_ == r.w) {
                    x_ = 0;
                    if (++y_ == r.h) {
                        stage_ = RECT_HEAD;
                        if (++rect_ == n_) active_ = false;
                    }
                }
            }
        }
        return w;
    }

private:
    static void putRectHead(uint8_t* p, uint16_t x, uint16_t y, uint16_t w, uint16_t h, int32_t enc) {
        put16(p, x);
        put16(p + 2, y);
        put16(p + 4, w);
        put16(p + 6, h);
        put32(p + 8, (uint32_t)enc);
    }
    enum Stage { HEADER, DESKTOP, RECT_HEAD, PIXELS };
    static constexpr unsigned CHUNK = 256;
    const Rect* rects_ = nullptr;
    unsigned n_ = 0, rect_ = 0;
    const Canvas* canvas_ = nullptr;
    const PixelConverter* conv_ = nullptr;
    bool desktop_ = false, active_ = false;
    Stage stage_ = HEADER;
    unsigned x_ = 0, y_ = 0;
    uint32_t line_[CHUNK];
};

// ---- VNC の認証 (RFC 6143 7.2.2。DES のチャレンジ・レスポンス) ----
// パスワードの先頭 8 バイト (足りなければ 0 で埋める) を、バイトごとにビットの並びを逆にして DES の鍵にし、
// サーバが送った 16 バイトのチャレンジを 8 バイトずつ DES (ECB) で暗号化したものが答え

namespace des_detail {
inline uint64_t permute(uint64_t in, int inBits, const uint8_t* table, int n) {
    uint64_t out = 0;
    for (int i = 0; i < n; i++) out = out << 1 | ((in >> (inBits - table[i])) & 1);
    return out;
}
} // namespace des_detail

// DES で 1 ブロック (8 バイト) を暗号化する (FIPS 46-3。鍵の 8 ビット目ごとのパリティは見ない)
inline void desEncrypt(const uint8_t key[8], const uint8_t in[8], uint8_t out[8]) {
    using des_detail::permute;
    static const uint8_t kIP[64] = {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4,
                                    62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
                                    57, 49, 41, 33, 25, 17, 9,  1, 59, 51, 43, 35, 27, 19, 11, 3,
                                    61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};
    static const uint8_t kFP[64] = {40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31,
                                    38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
                                    36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27,
                                    34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9,  49, 17, 57, 25};
    static const uint8_t kE[48] = {32, 1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,  8,  9,  10, 11,
                                   12, 13, 12, 13, 14, 15, 16, 17, 16, 17, 18, 19, 20, 21, 20, 21,
                                   22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1};
    static const uint8_t kP[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1,  15, 23, 26, 5,  18, 31, 10,
                                   2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6,  22, 11, 4,  25};
    static const uint8_t kPC1[56] = {57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18,
                                     10, 2,  59, 51, 43, 35, 27, 19, 11, 3,  60, 52, 44, 36,
                                     63, 55, 47, 39, 31, 23, 15, 7,  62, 54, 46, 38, 30, 22,
                                     14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};
    static const uint8_t kPC2[48] = {14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,
                                     26, 8,  16, 7,  27, 20, 13, 2,  41, 52, 31, 37, 47, 55, 30, 40,
                                     51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};
    static const uint8_t kShifts[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};
    static const uint8_t kS[8][64] = {
        {14, 4,  13, 1, 2,  15, 11, 8,  3,  10, 6,  12, 5,  9,  0, 7,  0, 15, 7,  4,  14, 2,  13, 1,  10, 6, 12, 11, 9,  5,  3,  8,
         4,  1,  14, 8, 13, 6,  2,  11, 15, 12, 9,  7,  3,  10, 5, 0,  15, 12, 8,  2,  4,  9,  1,  7,  5,  11, 3, 14, 10, 0,  6,  13},
        {15, 1,  8,  14, 6,  11, 3,  4,  9,  7, 2,  13, 12, 0, 5,  10, 3,  13, 4,  7,  15, 2,  8,  14, 12, 0, 1,  10, 6,  9,  11, 5,
         0,  14, 7,  11, 10, 4,  13, 1,  5,  8, 12, 6,  9,  3, 2,  15, 13, 8,  10, 1,  3,  15, 4,  2,  11, 6, 7,  12, 0,  5,  14, 9},
        {10, 0,  9,  14, 6, 3,  15, 5,  1,  13, 12, 7,  11, 4,  2,  8,  13, 7,  0,  9,  3,  4,  6,  10, 2,  8, 5,  14, 12, 11, 15, 1,
         13, 6,  4,  9,  8, 15, 3,  0,  11, 1,  2,  12, 5,  10, 14, 7,  1,  10, 13, 0,  6,  9,  8,  7,  4,  15, 14, 3,  11, 5,  2,  12},
        {7,  13, 14, 3, 0,  6,  9,  10, 1,  2, 8, 5,  11, 12, 4,  15, 13, 8,  11, 5,  6,  15, 0,  3,  4,  7, 2,  12, 1,  10, 14, 9,
         10, 6,  9,  0, 12, 11, 7,  13, 15, 1, 3, 14, 5,  2,  8,  4,  3,  15, 0,  6,  10, 1,  13, 8,  9,  4, 5,  11, 12, 7,  2,  14},
        {2,  12, 4,  1,  7,  10, 11, 6,  8,  5,  3,  15, 13, 0, 14, 9,  14, 11, 2,  12, 4,  7,  13, 1,  5,  0, 15, 10, 3,  9,  8,  6,
         4,  2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,  6,  3, 0,  14, 11, 8,  12, 7,  1,  14, 2,  13, 6,  15, 0, 9,  10, 4,  5,  3},
        {12, 1,  10, 15, 9, 2,  6,  8,  0,  13, 3,  4,  14, 7,  5,  11, 10, 15, 4,  2,  7,  12, 9,  5,  6,  1, 13, 14, 0,  11, 3,  8,
         9,  14, 15, 5,  2, 8,  12, 3,  7,  0,  4,  10, 1,  13, 11, 6,  4,  3,  2,  12, 9,  5,  15, 10, 11, 14, 1, 7,  6,  0,  8,  13},
        {4,  11, 2,  14, 15, 0, 8,  13, 3,  12, 9, 7,  5,  10, 6, 1,  13, 0,  11, 7,  4,  9,  1,  10, 14, 3, 5,  12, 2,  15, 8,  6,
         1,  4,  11, 13, 12, 3, 7,  14, 10, 15, 6, 8,  0,  5,  9, 2,  6,  11, 13, 8,  1,  4,  10, 7,  9,  5, 0,  15, 14, 2,  3,  12},
        {13, 2,  8,  4, 6,  15, 11, 1,  10, 9,  3,  14, 5,  0,  12, 7,  1,  15, 13, 8,  10, 3,  7,  4,  12, 5, 6,  11, 0,  14, 9,  2,
         7,  11, 4,  1, 9,  12, 14, 2,  0,  6,  10, 13, 15, 3,  5,  8,  2,  1,  14, 7,  4,  10, 8,  13, 15, 12, 9, 0,  3,  5,  6,  11}};
    uint64_t k = 0, b = 0;
    for (int i = 0; i < 8; i++) {
        k = k << 8 | key[i];
        b = b << 8 | in[i];
    }
    // 鍵の予定 (16 個の 48 ビットの副鍵)
    const uint64_t cd = permute(k, 64, kPC1, 56);
    uint32_t c = (uint32_t)(cd >> 28) & 0xfffffff, d = (uint32_t)cd & 0xfffffff;
    uint64_t sub[16];
    for (int r = 0; r < 16; r++) {
        for (int j = 0; j < kShifts[r]; j++) {
            c = ((c << 1) | (c >> 27)) & 0xfffffff;
            d = ((d << 1) | (d >> 27)) & 0xfffffff;
        }
        sub[r] = permute((uint64_t)c << 28 | d, 56, kPC2, 48);
    }
    b = permute(b, 64, kIP, 64);
    uint32_t l = (uint32_t)(b >> 32), rr = (uint32_t)b;
    for (int r = 0; r < 16; r++) {
        const uint64_t x = permute(rr, 32, kE, 48) ^ sub[r];
        uint32_t f = 0;
        for (int i = 0; i < 8; i++) {
            const unsigned six = (unsigned)(x >> (42 - 6 * i)) & 63;
            const unsigned row = (six >> 4 & 2) | (six & 1), col = six >> 1 & 15;
            f = f << 4 | kS[i][row * 16 + col];
        }
        f = (uint32_t)permute(f, 32, kP, 32);
        const uint32_t t = l ^ f;
        l = rr;
        rr = t;
    }
    b = permute((uint64_t)rr << 32 | l, 64, kFP, 64);
    for (int i = 7; i >= 0; i--) {
        out[i] = (uint8_t)b;
        b >>= 8;
    }
}

// パスワード (先頭 8 バイトだけを使う) とチャレンジから、クライアントが返すはずの答えを作る
inline void vncAuthResponse(const char* password, const uint8_t challenge[16], uint8_t out[16]) {
    uint8_t key[8] = {};
    for (int i = 0; i < 8 && password[i] != 0; i++) {
        uint8_t v = (uint8_t)password[i], r = 0;
        for (int bit = 0; bit < 8; bit++) r = (uint8_t)(r << 1 | (v >> bit & 1));
        key[i] = r;
    }
    desEncrypt(key, challenge, out);
    desEncrypt(key, challenge + 8, out + 8);
    memset(key, 0, sizeof key);
}

// ---- 手順とクライアントからのメッセージ (RFC 6143 7.1〜7.5) ----
// Sink は次を持つ:
//   void onPixelFormat(const PixelFormat& f)                         (直せない形なら Server が切る)
//   void onEncodings(bool desktopSize)                               (SetEncodings を読み終えたとき)
//   void onUpdateRequest(bool incremental, uint16_t x, uint16_t y, uint16_t w, uint16_t h)
//   void onKey(bool down, uint32_t keysym)
//   void onPointer(uint8_t mask, uint16_t x, uint16_t y)
class Server {
public:
    // 最初に送る版 ("RFB 003.008\n") を出力に積む。width × height と name は ServerInit で送る。
    // password が nullptr でなければ VNC の認証 (チャレンジは challenge の 16 バイト) を求め、なければ None にする。
    // パスワードは覚えず、答えだけを覚える
    void start(uint16_t width, uint16_t height, const char* name, const char* password = nullptr,
               const uint8_t* challenge = nullptr) {
        state_ = VERSION;
        auth_ = password != nullptr && challenge != nullptr;
        authenticated_ = authFailed_ = false;
        if (auth_) {
            memcpy(challenge_, challenge, 16);
            vncAuthResponse(password, challenge, expected_);
        }
        width_ = width;
        height_ = height;
        size_t n = strlen(name);
        if (n > sizeof name_ - 1) n = sizeof name_ - 1;
        memcpy(name_, name, n);
        name_[n] = 0;
        have_ = 0;
        encLeft_ = 0;
        desktopSize_ = false;
        skip_ = 0;
        minor_ = 0;
        outLen_ = 0;
        reason_ = nullptr;
        append("RFB 003.008\n", 12);
    }
    // 届いたバイトを読む。切るべきなら false (reason() に理由)
    template <typename Sink>
    bool feed(const uint8_t* p, unsigned n, Sink& sink) {
        for (unsigned i = 0; i < n;) {
            if (state_ == CLOSED) return false;
            // 長さの決まった部分を buf_ にためる
            if (skip_ > 0) { // ClientCutText の本文は読み捨てる
                const unsigned k = n - i < skip_ ? n - i : skip_;
                skip_ -= k;
                i += k;
                continue;
            }
            if (encLeft_ > 0) { // SetEncodings の並び (4 バイトずつ)
                buf_[have_++] = p[i++];
                if (have_ == 4) {
                    const int32_t e = (int32_t)get32(buf_);
                    if (e == ENC_DESKTOP_SIZE) desktopSize_ = true;
                    have_ = 0;
                    if (--encLeft_ == 0) sink.onEncodings(desktopSize_);
                }
                continue;
            }
            buf_[have_++] = p[i++];
            if (have_ < need()) continue;
            if (!step(sink)) {
                state_ = CLOSED;
                return false;
            }
            have_ = 0;
        }
        return true;
    }
    bool ready() const { return state_ == NORMAL; } // ServerInit を送った (画面を送ってよい)
    bool authenticated() const { return authenticated_; } // VNC の認証を通った (None なら false)
    bool authFailed() const { return authFailed_; }
    bool closed() const { return state_ == CLOSED; }
    const char* reason() const { return reason_; }
    int minor() const { return minor_; } // 相手の版 (3.x の x)
    // 出力 (手順の応答) を取り出す
    const uint8_t* out() const { return out_; }
    unsigned outLen() const { return outLen_; }
    void consumed(unsigned n) {
        if (n >= outLen_) {
            outLen_ = 0;
            return;
        }
        memmove(out_, out_ + n, outLen_ - n);
        outLen_ -= n;
    }

private:
    enum State { VERSION, SECURITY, AUTH, CLIENT_INIT, NORMAL, CLOSED };
    unsigned need() const {
        switch (state_) {
        case VERSION: return 12;
        case SECURITY: return 1;
        case AUTH: return 16;
        case CLIENT_INIT: return 1;
        case NORMAL:
            switch (buf_[0]) {
            case 0: return 20; // SetPixelFormat
            case 2: return 4;  // SetEncodings (頭)
            case 3: return 10; // FramebufferUpdateRequest
            case 4: return 8;  // KeyEvent
            case 5: return 6;  // PointerEvent
            case 6: return 8;  // ClientCutText (頭)
            default: return 1; // 知らないメッセージ (step() で切る)
            }
        default: return 1;
        }
    }
    void append(const void* d, unsigned n) {
        if (outLen_ + n > sizeof out_) return; // 起きない (手順の応答は短い)
        memcpy(out_ + outLen_, d, n);
        outLen_ += n;
    }
    void append32(uint32_t v) {
        uint8_t b[4];
        put32(b, v);
        append(b, 4);
    }
    void serverInit() {
        uint8_t b[24];
        put16(b, width_);
        put16(b + 2, height_);
        writePixelFormat(b + 4, PixelFormat());
        put32(b + 20, (uint32_t)strlen(name_));
        append(b, 24);
        append(name_, (unsigned)strlen(name_));
        state_ = NORMAL;
    }
    template <typename Sink>
    bool step(Sink& sink) {
        switch (state_) {
        case VERSION: {
            // "RFB 003.00x\n"
            if (memcmp(buf_, "RFB 003.", 8) != 0 || buf_[11] != '\n') return fail("not an RFB client");
            int m = 0;
            for (int k = 8; k < 11; k++) {
                if (buf_[k] < '0' || buf_[k] > '9') return fail("bad version");
                m = m * 10 + (buf_[k] - '0');
            }
            // 3.7 と 3.8 は種類の並びから選ばせる。ほかの版 (3.889 なども) は 3.3 として扱う (RFC 6143 の付録 A)
            minor_ = m == 8 ? 8 : m == 7 ? 7 : 3;
            const uint8_t type = auth_ ? 2 : 1; // 2: VNC の認証、1: None
            if (minor_ == 3) {
                append32(type); // 3.3 はサーバが決める
                if (auth_) {
                    append(challenge_, 16);
                    state_ = AUTH;
                } else {
                    state_ = CLIENT_INIT;
                }
            } else {
                const uint8_t types[2] = {1, type}; // 1 種類
                append(types, 2);
                state_ = SECURITY;
            }
            return true;
        }
        case SECURITY:
            if (buf_[0] != (auth_ ? 2 : 1)) {
                if (minor_ >= 8) failResult("the security type is not offered");
                return fail("the client chose a security type that was not offered");
            }
            if (auth_) {
                append(challenge_, 16);
                state_ = AUTH;
                return true;
            }
            if (minor_ >= 8) append32(0); // SecurityResult OK (3.7 は None では送らない)
            state_ = CLIENT_INIT;
            return true;
        case AUTH: {
            // 答えを比べる (時間で違いが分からないように、全部のバイトを見る)
            uint8_t diff = 0;
            for (int i = 0; i < 16; i++) diff |= (uint8_t)(buf_[i] ^ expected_[i]);
            memset(expected_, 0, sizeof expected_);
            if (diff != 0) {
                authFailed_ = true;
                failResult("authentication failed"); // 3.3 と 3.7 は理由を送らない
                return fail("authentication failed");
            }
            authenticated_ = true;
            append32(0);
            state_ = CLIENT_INIT;
            return true;
        }
        case CLIENT_INIT:
            serverInit(); // 共有の指定は見ない (つなぐのは 1 台だけ)
            return true;
        case NORMAL:
            switch (buf_[0]) {
            case 0: {
                const PixelFormat f = readPixelFormat(buf_ + 4);
                if (!formatSupported(f)) return fail("unsupported pixel format (colour map or odd bpp)");
                sink.onPixelFormat(f);
                return true;
            }
            case 2:
                encLeft_ = get16(buf_ + 2);
                desktopSize_ = false;
                if (encLeft_ == 0) sink.onEncodings(false);
                return true;
            case 3:
                sink.onUpdateRequest(buf_[1] != 0, get16(buf_ + 2), get16(buf_ + 4), get16(buf_ + 6), get16(buf_ + 8));
                return true;
            case 4: sink.onKey(buf_[1] != 0, get32(buf_ + 4)); return true;
            case 5: sink.onPointer(buf_[1], get16(buf_ + 2), get16(buf_ + 4)); return true;
            case 6: skip_ = get32(buf_ + 4); return true;
            default: return fail("unknown client message");
            }
        default: return fail("closed");
        }
    }
    bool fail(const char* why) {
        reason_ = why;
        return false;
    }
    // SecurityResult の失敗 (3.8 なら理由も)
    void failResult(const char* why) {
        append32(1);
        if (minor_ >= 8) {
            append32((uint32_t)strlen(why));
            append(why, (unsigned)strlen(why));
        }
    }

    State state_ = CLOSED;
    bool auth_ = false, authenticated_ = false, authFailed_ = false;
    uint8_t challenge_[16] = {}, expected_[16] = {};
    uint8_t buf_[20];
    unsigned have_ = 0;
    unsigned encLeft_ = 0;
    bool desktopSize_ = false;
    uint32_t skip_ = 0;
    int minor_ = 0;
    uint16_t width_ = 0, height_ = 0;
    char name_[64] = {};
    uint8_t out_[160];
    unsigned outLen_ = 0;
    const char* reason_ = nullptr;
};

// ---- キー ----

// 修飾キーのビット (USB の HID の並び)
constexpr uint8_t MOD_LCTRL = 0x01, MOD_LSHIFT = 0x02, MOD_LALT = 0x04, MOD_LGUI = 0x08;
constexpr uint8_t MOD_RCTRL = 0x10, MOD_RSHIFT = 0x20, MOD_RALT = 0x40, MOD_RGUI = 0x80;
constexpr uint8_t MOD_SHIFTS = MOD_LSHIFT | MOD_RSHIFT;

struct KeyMap {
    uint8_t usage = 0;  // 修飾キーでないキーの usage (修飾キーなら 0)
    uint8_t mod = 0;    // 修飾キーならそのビット
    int8_t shift = -1;  // 文字のキー: 1 なら SHIFT を押した状態、0 なら離した状態で送る。-1 なら相手の SHIFT のまま
};

// keysym を USB のキーに直す。知らない keysym なら false
inline bool keysymToKey(uint32_t ks, KeyMap& k) {
    k = KeyMap();
    // 文字 (ASCII): X68000 の JIS 配列での打ち方に合わせ、SHIFT の状態も決める (相手のキーボードが US 配列でも
    // 「@」や「"」が出るように)
    if (ks >= 0x20 && ks <= 0x7e) {
        bool shift = false;
        if (!asciiToUsage((char)ks, k.usage, shift)) return false;
        k.shift = shift ? 1 : 0;
        return true;
    }
    if (ks == 0xa5) { // ¥ (yen)
        k.usage = 0x89;
        k.shift = 0;
        return true;
    }
    struct Entry {
        uint16_t ks;
        uint8_t usage, mod;
    };
    static const Entry kTable[] = {
        {0xff08, 0x2a, 0}, // BackSpace
        {0xff09, 0x2b, 0}, // Tab
        {0xff0d, 0x28, 0}, // Return
        {0xff13, 0x48, 0}, // Pause
        {0xff14, 0x47, 0}, // Scroll_Lock
        {0xff1b, 0x29, 0}, // Escape
        {0xff22, 0x8b, 0}, // Muhenkan
        {0xff23, 0x8a, 0}, // Henkan
        {0xff27, 0x88, 0}, // Hiragana_Katakana
        {0xff2a, 0x35, 0}, // Zenkaku_Hankaku (JIS の半角/全角は US の ` の位置)
        {0xff50, 0x4a, 0}, // Home
        {0xff51, 0x50, 0}, // Left
        {0xff52, 0x52, 0}, // Up
        {0xff53, 0x4f, 0}, // Right
        {0xff54, 0x51, 0}, // Down
        {0xff55, 0x4b, 0}, // Page_Up
        {0xff56, 0x4e, 0}, // Page_Down
        {0xff57, 0x4d, 0}, // End
        {0xff61, 0x46, 0}, // Print
        {0xff63, 0x49, 0}, // Insert
        {0xff67, 0x65, 0}, // Menu
        {0xff7f, 0x53, 0}, // Num_Lock
        {0xff8d, 0x58, 0}, // KP_Enter
        {0xff95, 0x5f, 0}, // KP_Home (7)
        {0xff96, 0x5c, 0}, // KP_Left (4)
        {0xff97, 0x60, 0}, // KP_Up (8)
        {0xff98, 0x5e, 0}, // KP_Right (6)
        {0xff99, 0x5a, 0}, // KP_Down (2)
        {0xff9a, 0x61, 0}, // KP_Page_Up (9)
        {0xff9b, 0x5b, 0}, // KP_Page_Down (3)
        {0xff9c, 0x59, 0}, // KP_End (1)
        {0xff9d, 0x5d, 0}, // KP_Begin (5)
        {0xff9e, 0x62, 0}, // KP_Insert (0)
        {0xff9f, 0x63, 0}, // KP_Delete (.)
        {0xffaa, 0x55, 0}, // KP_Multiply
        {0xffab, 0x57, 0}, // KP_Add
        {0xffac, 0x85, 0}, // KP_Separator (,)
        {0xffad, 0x56, 0}, // KP_Subtract
        {0xffae, 0x63, 0}, // KP_Decimal
        {0xffaf, 0x54, 0}, // KP_Divide
        {0xffbd, 0x67, 0}, // KP_Equal
        {0xffe1, 0, MOD_LSHIFT}, // Shift_L
        {0xffe2, 0, MOD_RSHIFT}, // Shift_R
        {0xffe3, 0, MOD_LCTRL},  // Control_L
        {0xffe4, 0, MOD_RCTRL},  // Control_R
        {0xffe5, 0x39, 0},       // Caps_Lock
        {0xffe7, 0, MOD_LGUI},   // Meta_L
        {0xffe8, 0, MOD_RGUI},   // Meta_R
        {0xffe9, 0, MOD_LALT},   // Alt_L
        {0xffea, 0, MOD_RALT},   // Alt_R
        {0xffeb, 0, MOD_LGUI},   // Super_L
        {0xffec, 0, MOD_RGUI},   // Super_R
        {0xffff, 0x4c, 0},       // Delete
    };
    for (const Entry& e : kTable)
        if (e.ks == ks) {
            k.usage = e.usage;
            k.mod = e.mod;
            return true;
        }
    if (ks >= 0xffbe && ks <= 0xffc9) { // F1〜F12
        k.usage = (uint8_t)(0x3a + (ks - 0xffbe));
        return true;
    }
    if (ks >= 0xffca && ks <= 0xffd5) { // F13〜F24
        k.usage = (uint8_t)(0x68 + (ks - 0xffca));
        return true;
    }
    if (ks >= 0xffb0 && ks <= 0xffb9) { // KP_0〜KP_9
        k.usage = ks == 0xffb0 ? 0x62 : (uint8_t)(0x59 + (ks - 0xffb1));
        return true;
    }
    return false;
}

// 押しているキー (6 つまで) と修飾キーから、USB キーボードのレポートを作る
class KeyState {
public:
    // 押した / 離した。レポートが変わったら true
    bool event(bool down, uint32_t keysym) {
        KeyMap k;
        if (!keysymToKey(keysym, k)) return false;
        if (k.mod != 0) {
            const uint8_t before = mods_;
            if (down) mods_ |= k.mod;
            else mods_ &= (uint8_t)~k.mod;
            return before != mods_;
        }
        if (down) {
            for (Held& h : held_)
                if (h.usage != 0 && h.keysym == keysym) return false; // オートリピート
            for (Held& h : held_)
                if (h.usage == 0) {
                    h = Held{keysym, k.usage, k.shift, ++seq_};
                    return true;
                }
            return false; // 7 つ目は捨てる
        }
        // 離す: 押したときの keysym で探す。見つからなければ (SHIFT を先に離して keysym が変わったなど)、同じキーの
        // SHIFT ありとなしの組で探し、それでもなければ同じ usage のもの
        for (Held& h : held_)
            if (h.usage != 0 && h.keysym == keysym) {
                h = Held();
                return true;
            }
        // 文字のキーを押したまま SHIFT を先に離すと、クライアントによっては、同じキーの SHIFT なしの字で離したと
        // 送ってくる (US 配列で SHIFT + 2 の「@」を「2」で離すなど)。US 配列と JIS 配列で同じキーの、
        // SHIFT ありとなしの組を引き、押している相手の字を探す。どちらの配列のクライアントかは分からないので、
        // 当てはまるものはすべて離す (押したままになるより、早く離れるほうがよい)
        const char* const tables[2] = {kUsPairs, kJisPairs};
        bool released = false;
        for (const char* pairs : tables)
            for (const char* q = pairs; q[0] != 0; q += 2) {
                uint32_t other = 0;
                if ((uint32_t)(uint8_t)q[0] == keysym) other = (uint8_t)q[1];
                else if ((uint32_t)(uint8_t)q[1] == keysym) other = (uint8_t)q[0];
                if (other == 0) continue;
                for (Held& h : held_)
                    if (h.usage != 0 && h.keysym == other) {
                        h = Held();
                        released = true;
                    }
            }
        if (released) return true;
        for (Held& h : held_)
            if (h.usage != 0 && h.usage == k.usage) {
                h = Held();
                return true;
            }
        return false;
    }
    void releaseAll() {
        mods_ = 0;
        for (Held& h : held_) h = Held();
    }
    // いまのレポート。最後に押した文字のキーが SHIFT の状態を決めていれば、相手の SHIFT をそれに置き換える
    void report(uint8_t& mods, uint8_t keys[6]) const {
        mods = mods_;
        const Held* last = nullptr;
        for (int i = 0; i < 6; i++) {
            keys[i] = held_[i].usage;
            if (held_[i].usage != 0 && held_[i].shift >= 0 && (last == nullptr || held_[i].seq > last->seq)) last = &held_[i];
        }
        // CTRL / ALT / GUI を押しているときは置き換えない (Ctrl + Shift + 文字 などをそのまま送る)
        if (last != nullptr && (mods_ & (uint8_t)~MOD_SHIFTS) == 0)
            mods = (uint8_t)((mods_ & ~MOD_SHIFTS) | (last->shift ? MOD_LSHIFT : 0));
    }

private:
    // 同じキーの SHIFT なしと SHIFT ありの字の組 (2 字ずつ)
    static constexpr const char* kUsPairs = "1!2@3#4$5%6^7&8*9(0)-_=+[{]}\\|;:'\",<.>/?`~";
    static constexpr const char* kJisPairs = "1!2\"3#4$5%6&7'8(9)-=^~\\|@`[{;+:*]},<.>/?";
    struct Held {
        uint32_t keysym = 0;
        uint8_t usage = 0;
        int8_t shift = -1;
        uint32_t seq = 0;
    };
    Held held_[6];
    uint8_t mods_ = 0;
    uint32_t seq_ = 0;
};

// ---- ポインタ ----

// RFB のボタン (bit0 左、bit1 中、bit2 右) を Circle / X68000 のマウスのビット (bit0 左、bit1 右、bit2 中) に並べ替える
inline uint8_t pointerButtons(uint8_t mask) {
    return (uint8_t)((mask & 1) | (mask & 4 ? 2 : 0) | (mask & 2 ? 4 : 0));
}

// IOCS のマウスの加速。IPL ROM の IOCS は、マウスの 1 パケットの移動量 c をカーソルの移動量に直すときに、
// |c| が 4 以上なら 1.25 倍、16 以上なら 1.25 × (|c| / 8 の整数部) 倍にする (端数は 0 に向けて切り捨て。符号は保つ)。
// SX-Window もこの値でカーソルを動かす。X68000 (IPLROM.DAT) と X68030 (IPLROM30.DAT) の ROM で、パケットごとに
// 1〜52 を送って IOCS のカーソルの座標 ($0ACE) の変化を測って決めた (#501。tests/x68k/mouse_iocs.cpp が、1〜48 で同じになることを確かめる)
inline int iocsMouseAccel(int c) {
    const int a = c < 0 ? -c : c;
    const int v = a <= 3 ? a : a < 16 ? a * 5 / 4 : a * (a >> 3) * 5 / 4;
    return c < 0 ? -v : v;
}

// X68000 のマウスの様子 (コア 1 がフレームごとに出す。baremetal の Emulator::mouseFeedback())
struct MouseFeedback {
    uint16_t queued = 0;          // コア 0 がコア 1 に送ったマウスのイベントの数 (下位 16 ビット)
    uint16_t dispatched = 0;      // コア 1 が受け取ったマウスのイベントの数 (下位 16 ビット)
    bool sent = false;            // 最後にイベントを受け取ったあとのパケットを、X68000 のマウスが送り終えた
    bool pending = false;         // コア 0 に、コア 1 へ送れずに残っているマウスの移動量かボタンがある
    int16_t iocsX = 0, iocsY = 0; // IOCS のマウスカーソルの座標 (IOCS のワーク $0ACE、$0AD0)
};

// VNC の絶対座標のポインタを、X68000 のマウスの移動量にして少しずつ送る (#501)。
// X68000 のマウスは移動量しか送れず、1 パケットで ±127 を超えた分は捨てられ、IOCS は大きな移動に加速を掛ける。
// そのまま差を送ると、VNC のカーソルと X68000 のカーソルがずれていく。そこで:
//   - 1 パケットに 1 回分だけ送る。前に送った分をコア 1 が受け取り、そのあとのパケットを X68000 のマウスが送り
//     終えたのを MouseFeedback で見てから次を送る (2 回分が 1 パケットに混ざると加速が変わり、押したボタンと移動が混ざるとクリックの位置がずれる)。
//     X68000 がマウスを読まない間は、何も送らずに待つ。
//   - つないで最初のイベントで、+3、-3 と動かして (IOCS の加速は 3 までは掛からず、マウスを直接読むソフトでも
//     動きは差し引き 0)、IOCS のカーソルの座標が動くかを見る。動けば IOCS がカーソルを動かしている。
//   - IOCS がカーソルを動かしているときは、加速を掛けたあとの移動量が VNC の差になるよう、加速の逆を取って送る
//     (1 回に MAX_CHUNK まで)。カーソルを左上の隅に寄せてから (X68000 は画面の端で止める) 目的の位置に動かし、
//     VNC のカーソルが画面の端に着いたときは、端を越えて送って X68000 のカーソルも端に着ける。それまでにずれていても、
//     ここで合う。隅に寄せる前には押しているボタンを離し、着いてから押し直す (掴んだものを引きずらないように)。
//     端に寄せるとき以外に NO_MOVE_LIMIT 回続けて座標が動かなければ、IOCS ではないとみなす。
//   - IOCS でないとき (マウスを直接読むソフト) は、差をそのまま ±127 までずつ送り、端でも余分に送らない。
//     途中で IOCS の座標が動き始めたら (SX-Window を起動した)、IOCS に切り替えて隅に寄せ直す。
//   - ボタンは、それより前の移動を送り終えてから送る。
// IOCS のカーソルの動く範囲が VNC の画面の大きさと同じことを前提にする (違えば、端に寄せるたびにその差だけずれる)。
class PointerPacer {
public:
    static constexpr int MAX_CHUNK = 48;    // IOCS のとき 1 回に送る最大 (360 ドット動く)
    static constexpr int RAW_CHUNK = 127;   // IOCS でないとき 1 回に送る最大 (パケットに入る最大)
    static constexpr int PROBE = 3;         // IOCS かを見るために動かす量 (加速が掛からない最大)
    static constexpr int NO_MOVE_LIMIT = 4; // 続けてこの回数 IOCS のカーソルが動かなければ、IOCS でないとみなす
    static constexpr unsigned QUEUE = 32;   // ためておくイベント (ボタンの変化と端) の数
    static constexpr unsigned HIST = 4;     // 画面の大きさが変わったときに見る、最近送った移動の数
    static constexpr int HOME_PUSH = 1536;  // 左上の隅に寄せるときに送るドット数

    void reset() { *this = PointerPacer(); }
    // X68000 の画面の大きさが変わった (w × h。相手に画面を送るのを待たずに呼ぶ)。VNC の座標と X68000 の画面の座標は 1 対 1 なので、
    // ボタンには触らず (ドラッグを切らない)、向かう位置とためた位置を新しい画面に収める。IOCS のときは、大きさが
    // 変わった軸ごとに、X68000 がカーソルを画面に収めて (止めて) 位置が読めなくなったかを見て、そうなら近いほうの
    // 端に寄せてから向かう位置へ動かす。読めるなら、残りの移動量はそのまま使う
    void resize(int w, int h) {
        if (w < 1 || h < 1) return;
        const int oldW = w_, oldH = h_;
        w_ = w;
        h_ = h;
        if (!started_ || (w == oldW && h == oldH)) return;
        // 差をそのまま送るとき (IOCS かを見ている途中も) は、座標は収めない (収めると差が変わる)
        if (mode_ != IOCS) return;
        fitToScreen();
        if (homing_ || releaseFirst_) return; // 隅に寄せている途中なら、そのまま (向かう位置は収めた)
        // 大きさが変わらない軸には触らない (寄せ直している途中なら、それも続ける)
        bool resync = false;
        if (w != oldW) {
            if (resyncX_ || lost(histX_, oldW, w)) {
                const bool right = tx_ >= w / 2;
                owedX_ = right ? w : -w;
                afterX_ = right ? tx_ - (w - 1) : tx_;
                resyncX_ = resync = true;
                belX_ = clampTo(belX_, w); // X68000 も画面に収める (端に着けば合う)
                clearHist(histX_, belX_);
            } else {
                // 位置は分かるので、そこから向かう (前の画面の端を越えて送るはずだった分は送らない)
                owedX_ = tx_ - belX_;
            }
        }
        if (h != oldH) {
            if (resyncY_ || lost(histY_, oldH, h)) {
                const bool down = ty_ >= h / 2;
                owedY_ = down ? h : -h;
                afterY_ = down ? ty_ - (h - 1) : ty_;
                resyncY_ = resync = true;
                belY_ = clampTo(belY_, h);
                clearHist(histY_, belY_);
            } else {
                owedY_ = ty_ - belY_;
            }
        }
        if (resync) {
            edgePush_ = true;
            curBarrier_ = true;
        }
    }

    // X68000 が入力を受けない間 (設定メニュー、FUK の読み出し) のポインタのイベント。最後の 1 つだけを覚えておき、
    // 受けるようになったら resume() で送る (その間に押して離したクリックは届かない。最後のボタンの状態は届く)
    void hold(uint8_t mask, int x, int y, int w, int h) {
        held_ = true;
        heldMask_ = mask;
        heldX_ = x;
        heldY_ = y;
        heldW_ = w;
        heldH_ = h;
    }
    void resume() {
        if (!held_) return;
        held_ = false;
        event(heldMask_, heldX_, heldY_, heldW_, heldH_);
    }
    bool holding() const { return held_; }
    // X68000 の側でボタンを離した (設定メニューを開いたときと FUK を読み始めたときは、カーネルがすべて離す)
    // 向かっている途中とためているイベントのボタンも、離したものとする (受けなくなる前のクリックも、あとで送らない。
    // 押したままなら、次のイベントで押し直す)
    void releasedByHost() {
        sentButtons_ = tb_ = 0;
        for (unsigned i = 0; i < n_; i++) q_[(head_ + i) % QUEUE].buttons = 0;
        spillItem_.buttons = 0;
    }
    // VNC のポインタのイベント。w × h は相手の画面の大きさ (座標をこの中に収める)。X68000 の画面の大きさは resize() で
    // 知らせる (まだ知らせていなければ、相手の画面の大きさとみなす)
    void event(uint8_t mask, int x, int y, int w, int h) {
        if (w < 1 || h < 1) return;
        held_ = false;
        if (w_ < 1 || h_ < 1) w_ = w, h_ = h;
        x = x < 0 ? 0 : x >= w ? w - 1 : x;
        y = y < 0 ? 0 : y >= h ? h - 1 : y;
        if (mode_ == IOCS) { // IOCS のカーソルは X68000 の画面の中にしか行かない (差をそのまま送るときは収めない)
            x = x < w_ ? x : w_ - 1;
            y = y < h_ ? y : h_ - 1;
        }
        const uint8_t b = pointerButtons(mask);
        if (!started_) {
            started_ = true;
            tx_ = x;
            ty_ = y;
            tb_ = sentButtons_;
            if (mode_ == UNKNOWN) {
                probe_ = 1; // IOCS かを見る
                curBarrier_ = true;
            } else if (mode_ == IOCS) {
                startHome();
            }
        }
        flushSpill();
        if (spill_ && toSpill(x, y, b)) return;
        // 比べる相手: ためている最後のイベントか、いま向かっている位置
        const Item ref = n_ != 0 ? q_[(head_ + n_ - 1) % QUEUE] : Item{tx_, ty_, tb_, curBarrier_};
        const bool barrier = b != ref.buttons || (mode_ == IOCS && edgeArrival(ref.x, ref.y, x, y));
        if (!barrier) {
            if (n_ != 0 && !ref.barrier) { // ためている移動に重ねる
                q_[(head_ + n_ - 1) % QUEUE].x = x;
                q_[(head_ + n_ - 1) % QUEUE].y = y;
                return;
            }
            if (n_ == 0 && !curBarrier_) { // いま向かっている位置を替える
                owedX_ += x - tx_;
                owedY_ += y - ty_;
                tx_ = x;
                ty_ = y;
                return;
            }
        }
        if (n_ == QUEUE && barrier) compact(); // ボタンの変化と端は、移動と端を詰めてでもためる
        if (n_ == QUEUE) {
            // 一杯: ボタンの変化なら最後のものと置き換える (ボタンの変化が 1 つ消えることがある)。ボタンを変えない
            // 移動と端は、最後の 1 つを別に覚えて (端なら端のまま)、空いたらためる
            if (b != ref.buttons) {
                q_[(head_ + n_ - 1) % QUEUE] = Item{x, y, b, true};
            } else {
                spillItem_ = Item{x, y, b, barrier};
                spill_ = true;
            }
            return;
        }
        q_[(head_ + n_) % QUEUE] = Item{x, y, b, barrier};
        n_++;
    }

    // いま X68000 に送るものがあれば true を返し、dx、dy、buttons に入れる。送れたら sent() を呼ぶ
    // (送れなければ呼ばない。次にまた同じものを返す)
    bool next(const MouseFeedback& fb, int& dx, int& dy, uint8_t& buttons) {
        if (waiting_) {
            // 送った分がコア 0 に残っている (コア 1 へのキューが一杯) なら、送れてから数え直す
            if (fb.pending) {
                staleWait_ = true;
                return false;
            }
            if (staleWait_) {
                staleWait_ = false;
                waitFor_ = fb.queued;
            }
            // 前に送った分を、X68000 のマウスがパケットにして送り終えたか
            if ((int16_t)(uint16_t)(fb.dispatched - waitFor_) < 0 || !fb.sent) return false;
            waiting_ = false;
            if (sentDx_ != 0 || sentDy_ != 0) observe(fb.iocsX != atSendX_ || fb.iocsY != atSendY_);
        }
        for (;;) {
            if (releaseFirst_) { // 隅に寄せる前に、押しているボタンを離す (掴んだものを引きずらないように)
                outDx_ = outDy_ = 0;
                outButtons_ = 0;
                break;
            }
            if (probe_ == 1 || probe_ == 2) {
                outDx_ = outDy_ = probe_ == 1 ? PROBE : -PROBE;
                outButtons_ = sentButtons_;
                break;
            }
            if (probe_ == 3) { // +3 と -3 を送り終えた
                probe_ = 0;
                if (probeMoved_) {
                    mode_ = IOCS;
                    startHome();
                } else {
                    mode_ = RAW;
                    curBarrier_ = false;
                }
                continue;
            }
            if (owedX_ != 0 || owedY_ != 0) {
                outDx_ = chunk(owedX_);
                outDy_ = chunk(owedY_);
                outButtons_ = sentButtons_;
                break;
            }
            if (resyncX_ || resyncY_) { // 端に着いたので、向かう位置へ (resize())
                owedX_ = afterX_;
                owedY_ = afterY_;
                afterX_ = afterY_ = 0;
                resyncX_ = resyncY_ = false;
                edgePush_ = false;
                continue;
            }
            if (homing_) { // 左上の隅に着いたので、目的の位置へ
                homing_ = false;
                stalled_ = false;
                belX_ = belY_ = 0;
                clearHist(histX_, 0);
                clearHist(histY_, 0);
                edgePush_ = false;
                owedX_ = tx_;
                owedY_ = ty_;
                continue;
            }
            if (tb_ != sentButtons_) { // 移動を送り終えたので、ボタンを送る
                outDx_ = outDy_ = 0;
                outButtons_ = tb_;
                break;
            }
            if (n_ == 0) {
                curBarrier_ = false;
                edgePush_ = false;
                return false;
            }
            const Item it = q_[head_];
            head_ = (head_ + 1) % QUEUE;
            n_--;
            flushSpill();
            owedX_ += it.x - tx_;
            owedY_ += it.y - ty_;
            edgePush_ = false;
            if (it.barrier && mode_ == IOCS) {
                // 端に着いたら、端を越えて送る (X68000 のカーソルがずれていても端に着くよう、画面の大きさだけ)
                if (it.x == 0 && tx_ != 0) owedX_ -= w_, edgePush_ = true;
                if (it.x == w_ - 1 && tx_ != w_ - 1) owedX_ += w_, edgePush_ = true;
                if (it.y == 0 && ty_ != 0) owedY_ -= h_, edgePush_ = true;
                if (it.y == h_ - 1 && ty_ != h_ - 1) owedY_ += h_, edgePush_ = true;
            }
            tx_ = it.x;
            ty_ = it.y;
            tb_ = it.buttons;
            curBarrier_ = it.barrier;
        }
        atSendX_ = fb.iocsX;
        atSendY_ = fb.iocsY;
        dx = outDx_;
        dy = outDy_;
        buttons = outButtons_;
        return true;
    }

    // next() が返したものを送った。fb は送ったあとに読んだもの
    void sent(const MouseFeedback& fb) {
        sentProbe_ = !releaseFirst_ && (probe_ == 1 || probe_ == 2);
        if (releaseFirst_) releaseFirst_ = false;
        else if (sentProbe_) probe_++;
        else {
            owedX_ -= gain(outDx_);
            owedY_ -= gain(outDy_);
            // X68000 のカーソルがどこにあるはずか (IOCS は画面に収める)
            pushHist(histX_, belX_, belX_ + gain(outDx_));
            pushHist(histY_, belY_, belY_ + gain(outDy_));
            const int nx = clampTo(belX_ + gain(outDx_), w_), ny = clampTo(belY_ + gain(outDy_), h_);
            // 端に寄せるときも、端に着いていないはずなら動くはず (隅に寄せている間は、位置が分からないので見ない)
            sentExpect_ = !homing_ && (nx != belX_ || ny != belY_);
            sentHoming_ = homing_;
            belX_ = nx;
            belY_ = ny;
        }
        sentButtons_ = outButtons_;
        sentDx_ = outDx_;
        sentDy_ = outDy_;
        sentEdge_ = edgePush_;
        waitFor_ = fb.queued;
        staleWait_ = fb.pending; // コア 0 に残っていれば、送れてから数え直す
        waiting_ = true;
    }

    bool iocsMode() const { return mode_ == IOCS; }
    bool rawMode() const { return mode_ == RAW; }
    // 送るものが残っていない
    bool idle() const {
        return probe_ == 0 && !homing_ && !releaseFirst_ && owedX_ == 0 && owedY_ == 0 && !resyncX_ && !resyncY_ &&
               n_ == 0 && !spill_ && tb_ == sentButtons_;
    }
    uint8_t buttons() const { return sentButtons_; } // X68000 に送ったボタン

private:
    enum Mode { UNKNOWN, IOCS, RAW };
    struct Item {
        int x, y;
        uint8_t buttons;
        bool barrier; // ボタンが変わったか、端に着いた (前の移動を送り終えるまで重ねない)
    };
    bool edgeArrival(int fx, int fy, int x, int y) const {
        return (x == 0 && fx != 0) || (x == w_ - 1 && fx != w_ - 1) || (y == 0 && fy != 0) || (y == h_ - 1 && fy != h_ - 1);
    }
    // 左上の隅に寄せてから (tx_, ty_) に向かう。どこにあっても届くよう (画面の大きさが変わる前の位置でも)、
    // X68000 の画面の最大 (1024) より多く送る
    // 押しているボタンは先に離し、着いてから押し直す
    void startHome() {
        fitToScreen();
        owedX_ = -HOME_PUSH;
        owedY_ = -HOME_PUSH;
        homing_ = true;
        edgePush_ = true;
        curBarrier_ = true;
        releaseFirst_ = sentButtons_ != 0;
    }
    static int clampTo(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }
    // 最近送った移動の、送る前の位置と、画面に収める前の着く位置 (X68000 が画面の大きさの変わったことを VNC の
    // サーバが知るのは、数フレーム遅れることがあるので、何回か前まで見る)
    struct Hist {
        int from[HIST], to[HIST];
        unsigned n = 0, next = 0;
    };
    static void pushHist(Hist& h, int from, int to) {
        h.from[h.next] = from;
        h.to[h.next] = to;
        h.next = (h.next + 1) % HIST;
        h.n = h.n < HIST ? h.n + 1 : HIST;
    }
    static int lastFrom(const Hist& h) { return h.n == 0 ? 0 : h.from[(h.next + HIST - 1) % HIST]; }
    static void clearHist(Hist& h, int at) {
        h.n = 0;
        pushHist(h, at, at);
    }
    // 画面の大きさが old から now に変わって、X68000 のカーソルの位置が分からなくなったか。縮んだときは、最近の
    // 位置に新しい画面の外のものがあれば、X68000 が画面に収めて位置が変わったかもしれない。広がったときは、最近の
    // 移動に前の画面の端を越えたものがあれば、越えた分が新しい画面で動いたかもしれない
    bool lost(const Hist& hs, int old, int now) const {
        for (unsigned i = 0; i < hs.n; i++) {
            if (now < old ? hs.from[i] >= now || hs.to[i] >= now : hs.to[i] > old - 1) return true;
        }
        return false;
    }
    // ためたイベントから、ボタンの変化でないもの (移動と端) を捨てる。最後のものは残す (向かう位置)
    void compact() {
        Item kept[QUEUE];
        unsigned k = 0;
        uint8_t prevB = tb_;
        for (unsigned i = 0; i < n_; i++) {
            const Item& it = q_[(head_ + i) % QUEUE];
            if (it.buttons != prevB || i + 1 == n_) kept[k++] = it;
            prevB = it.buttons;
        }
        for (unsigned i = 0; i < k; i++) q_[i] = kept[i];
        head_ = 0;
        n_ = k;
    }
    // 一杯で別に覚えた移動 (spillItem_) があるときのイベント。spillItem_ はためた最後のものより新しいので、
    // それと比べて重ねる。ボタンが変わるなら、詰めて空きを作ってから普通にためる (false を返す)
    bool toSpill(int x, int y, uint8_t b) {
        if (b == spillItem_.buttons) {
            spillItem_.barrier = spillItem_.barrier || (mode_ == IOCS && edgeArrival(spillItem_.x, spillItem_.y, x, y));
            spillItem_.x = x;
            spillItem_.y = y;
            return true;
        }
        compact();
        flushSpill();
        if (!spill_) return false;
        spillItem_ = Item{x, y, b, true}; // 詰めても入らない: 覚えていたものと置き換える
        return true;
    }
    // 一杯で別に覚えた移動を、空いたらためる
    void flushSpill() {
        if (!spill_ || n_ == QUEUE) return;
        spill_ = false;
        q_[(head_ + n_) % QUEUE] = spillItem_;
        n_++;
    }
    // 向かう位置とためた位置を X68000 の画面に収める (IOCS のとき)
    void fitToScreen() {
        if (spill_) {
            spillItem_.x = spillItem_.x < w_ ? spillItem_.x : w_ - 1;
            spillItem_.y = spillItem_.y < h_ ? spillItem_.y : h_ - 1;
        }
        for (unsigned i = 0; i < n_; i++) {
            Item& it = q_[(head_ + i) % QUEUE];
            it.x = it.x < w_ ? it.x : w_ - 1;
            it.y = it.y < h_ ? it.y : h_ - 1;
        }
        tx_ = tx_ < w_ ? tx_ : w_ - 1;
        ty_ = ty_ < h_ ? ty_ : h_ - 1;
    }
    // 送った移動で、IOCS のカーソルが動いたか
    void observe(bool moved) {
        if (sentProbe_) {
            if (moved) probeMoved_ = true;
        } else if (mode_ == IOCS) {
            // 端に寄せるために送ったもの (端で止まって動かない) は数えない。ほかにも端で止まっていることは
            // あるので、何回か続けて見る
            if (moved) {
                noMove_ = 0;
                stalled_ = false;
            } else if (!sentHoming_) {
                // 動かなかった移動は (端で止まるはずのものも)、マウスを直接読むソフトにはそのまま届いているかもしれない。
                // 最後に動いてからの合計を覚える
                if (!stalled_) {
                    stalled_ = true;
                    stallFromX_ = lastFrom(histX_);
                    stallFromY_ = lastFrom(histY_);
                    stallRawX_ = stallRawY_ = 0;
                }
                stallRawX_ += sentDx_;
                stallRawY_ += sentDy_;
                // 端で止まるはずのものは、動かなかった回数に数えない
                if ((!sentEdge_ || sentExpect_) && ++noMove_ >= NO_MOVE_LIMIT) switchToRaw();
            }
        } else if (mode_ == RAW && moved) {
            // IOCS がカーソルを動かし始めた。送った分には加速が掛かって位置が分からないので、隅に寄せ直す
            mode_ = IOCS;
            noMove_ = 0;
            startHome();
        }
    }
    // 差をそのまま送るのに切り替える。動かなくなってからの相手の座標の差のうち、届いていない分を送る
    // (端に寄せるための分や、隅に寄せる途中の分は送らない)
    void switchToRaw() {
        mode_ = RAW;
        owedX_ = (tx_ - stallFromX_) - stallRawX_;
        owedY_ = (ty_ - stallFromY_) - stallRawY_;
        homing_ = edgePush_ = resyncX_ = resyncY_ = false;
        afterX_ = afterY_ = 0;
        stalled_ = false;
    }
    // 1 回に送る移動量。IOCS なら、加速を掛けても残りを超えない最大
    int chunk(int owed) const {
        if (owed == 0) return 0;
        const int a = owed < 0 ? -owed : owed;
        int c = 1;
        if (mode_ == IOCS) {
            while (c < MAX_CHUNK && iocsMouseAccel(c + 1) <= a) c++;
        } else {
            c = a < RAW_CHUNK ? a : RAW_CHUNK;
        }
        return owed < 0 ? -c : c;
    }
    int gain(int c) const { return mode_ == IOCS ? iocsMouseAccel(c) : c; }

    bool started_ = false;
    Mode mode_ = UNKNOWN;
    int probe_ = 0; // 1: +3 を送る、2: -3 を送る、3: 送り終えた
    bool probeMoved_ = false;
    int noMove_ = 0;
    int w_ = 0, h_ = 0; // X68000 の画面の大きさ (0 なら、まだ分からない)
    int tx_ = 0, ty_ = 0; // 向かっている位置 (VNC の座標)
    uint8_t tb_ = 0;      // その位置に着いたら送るボタン
    bool curBarrier_ = false;
    bool homing_ = false;   // 左上の隅に寄せている
    bool edgePush_ = false; // いま送っている移動は、端を越えて送るもの (隅に寄せるのも)
    int afterX_ = 0, afterY_ = 0; // 端に着いたあとに送る移動量 (resize())
    bool resyncX_ = false, resyncY_ = false; // 端に寄せ直している (resize())
    int belX_ = 0, belY_ = 0;     // 送ったものが全部届いたときの、X68000 のカーソルの位置 (IOCS のとき)
    Hist histX_, histY_;
    bool sentExpect_ = false; // 最後に送った移動で、IOCS のカーソルが動くはずだった
    bool sentHoming_ = false; // 最後に送った移動は、隅に寄せるもの
    bool stalled_ = false;    // 最後に動いてから、動かなかった移動を送った
    int stallFromX_ = 0, stallFromY_ = 0; // IOCS のカーソルが動かなくなったときの位置
    int stallRawX_ = 0, stallRawY_ = 0;   // それから送った移動の合計
    bool spill_ = false; // 一杯のときに来た移動を spillItem_ に覚えている
    Item spillItem_ = {};
    bool held_ = false; // hold() で覚えたイベントがある
    uint8_t heldMask_ = 0;
    int heldX_ = 0, heldY_ = 0, heldW_ = 0, heldH_ = 0;
    int owedX_ = 0, owedY_ = 0; // まだ送っていない移動量 (X68000 のカーソルのドット。IOCS でなければマウスの移動量)
    uint8_t sentButtons_ = 0;
    bool releaseFirst_ = false; // 隅に寄せる前にボタンを離す
    Item q_[QUEUE] = {};
    unsigned head_ = 0, n_ = 0;
    // 送ったもの
    bool waiting_ = false;
    bool staleWait_ = false; // 送った分がコア 0 に残っていた (waitFor_ を数え直す)
    uint16_t waitFor_ = 0;
    int sentDx_ = 0, sentDy_ = 0;
    bool sentEdge_ = false, sentProbe_ = false;
    int16_t atSendX_ = 0, atSendY_ = 0;
    int outDx_ = 0, outDy_ = 0;
    uint8_t outButtons_ = 0;
};

} // namespace vnc
} // namespace platform
