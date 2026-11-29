// Wi-Fi のパスワード (WPA2-PSK のパスフレーズ) から、wpa_supplicant.conf の psk= に書く 64 桁の 16 進を作る (#449)。
// wpa_passphrase と同じ PBKDF2-HMAC-SHA1 (4096 回、32 バイト。塩は SSID)。設定メニューで保存するとき、パスワードを
// 平文で wifi.cfg に書かないために使う。
// ベアメタルでも使えるよう、例外、RTTI、STL は使わない (ヘッダだけ)。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace platform {

// 秘密 (パスワード、鍵、その途中の値) を 0 で消す。memset() と違い、使わなくなった変数でも最適化で消されない
inline void secureWipe(void* p, size_t n) {
    volatile uint8_t* v = (volatile uint8_t*)p;
    while (n--) *v++ = 0;
}

class Sha1 {
public:
    static constexpr size_t DIGEST = 20, BLOCK = 64;
    Sha1() { reset(); }
    Sha1(const Sha1&) = default;
    Sha1& operator=(const Sha1&) = default;
    ~Sha1() { secureWipe(this, sizeof *this); } // HMAC の鍵を混ぜた状態も入る
    void reset() {
        h_[0] = 0x67452301u;
        h_[1] = 0xefcdab89u;
        h_[2] = 0x98badcfeu;
        h_[3] = 0x10325476u;
        h_[4] = 0xc3d2e1f0u;
        len_ = 0;
        used_ = 0;
    }
    void update(const void* data, size_t n) {
        const uint8_t* p = (const uint8_t*)data;
        len_ += (uint64_t)n;
        while (n > 0) {
            size_t take = BLOCK - used_;
            if (take > n) take = n;
            memcpy(buf_ + used_, p, take);
            used_ += take;
            p += take;
            n -= take;
            if (used_ == BLOCK) {
                block(buf_);
                used_ = 0;
            }
        }
    }
    void finish(uint8_t out[DIGEST]) {
        const uint64_t bits = len_ * 8;
        const uint8_t pad = 0x80;
        update(&pad, 1);
        const uint8_t zero = 0;
        while (used_ != 56) update(&zero, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(l, 8);
        for (int i = 0; i < 5; i++)
            for (int j = 0; j < 4; j++) out[i * 4 + j] = (uint8_t)(h_[i] >> (24 - 8 * j));
    }

private:
    static uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
    void block(const uint8_t* b) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 | (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h_[0], bb = h_[1], c = h_[2], d = h_[3], e = h_[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) {
                f = (bb & c) | (~bb & d);
                k = 0x5a827999u;
            } else if (i < 40) {
                f = bb ^ c ^ d;
                k = 0x6ed9eba1u;
            } else if (i < 60) {
                f = (bb & c) | (bb & d) | (c & d);
                k = 0x8f1bbcdcu;
            } else {
                f = bb ^ c ^ d;
                k = 0xca62c1d6u;
            }
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol(bb, 30);
            bb = a;
            a = t;
        }
        h_[0] += a;
        h_[1] += bb;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
    }
    uint32_t h_[5];
    uint8_t buf_[BLOCK];
    uint64_t len_;
    size_t used_;
};

// HMAC-SHA1 の鍵を前もって混ぜた状態 (PBKDF2 は同じ鍵で何千回も使うので、内側と外側の 1 ブロック目を使い回す)
class HmacSha1 {
public:
    HmacSha1(const void* key, size_t keyLen) {
        uint8_t k[Sha1::BLOCK] = {};
        if (keyLen > Sha1::BLOCK) {
            Sha1 s;
            s.update(key, keyLen);
            s.finish(k);
        } else {
            memcpy(k, key, keyLen);
        }
        uint8_t pad[Sha1::BLOCK];
        for (size_t i = 0; i < Sha1::BLOCK; i++) pad[i] = (uint8_t)(k[i] ^ 0x36);
        inner_.update(pad, sizeof pad);
        for (size_t i = 0; i < Sha1::BLOCK; i++) pad[i] = (uint8_t)(k[i] ^ 0x5c);
        outer_.update(pad, sizeof pad);
        secureWipe(k, sizeof k);
        secureWipe(pad, sizeof pad);
    }
    // data (n バイト) の HMAC
    void mac(const void* data, size_t n, uint8_t out[Sha1::DIGEST]) const {
        Sha1 s = inner_;
        s.update(data, n);
        uint8_t d[Sha1::DIGEST];
        s.finish(d);
        Sha1 o = outer_;
        o.update(d, sizeof d);
        o.finish(out);
        secureWipe(d, sizeof d);
    }

private:
    Sha1 inner_, outer_;
};

// PBKDF2-HMAC-SHA1 (RFC 2898)。out に outLen バイト
inline void pbkdf2Sha1(const void* pass, size_t passLen, const void* salt, size_t saltLen, unsigned iterations,
                       uint8_t* out, size_t outLen) {
    HmacSha1 h(pass, passLen);
    uint8_t first[64 + 4];
    if (saltLen > 64) saltLen = 64; // SSID は 32 バイトまで
    memcpy(first, salt, saltLen);
    for (uint32_t blockNo = 1; outLen > 0; blockNo++) {
        first[saltLen] = (uint8_t)(blockNo >> 24);
        first[saltLen + 1] = (uint8_t)(blockNo >> 16);
        first[saltLen + 2] = (uint8_t)(blockNo >> 8);
        first[saltLen + 3] = (uint8_t)blockNo;
        uint8_t u[Sha1::DIGEST], t[Sha1::DIGEST];
        h.mac(first, saltLen + 4, u);
        memcpy(t, u, sizeof t);
        for (unsigned i = 1; i < iterations; i++) {
            h.mac(u, sizeof u, u);
            for (size_t j = 0; j < sizeof t; j++) t[j] ^= u[j];
        }
        const size_t take = outLen < sizeof t ? outLen : sizeof t;
        memcpy(out, t, take);
        out += take;
        outLen -= take;
        secureWipe(u, sizeof u);
        secureWipe(t, sizeof t);
    }
}

// WPA2-PSK のパスフレーズとして使えるか (wpa_supplicant と同じ: 印字できる ASCII で 8 から 63 文字)
inline bool wifiPassphraseValid(const char* pass, size_t len) {
    if (len < 8 || len > 63) return false;
    for (size_t i = 0; i < len; i++)
        if ((uint8_t)pass[i] < 0x20 || (uint8_t)pass[i] > 0x7e) return false;
    return true;
}

// パスフレーズと SSID (ssidLen バイト、1 から 32) から、psk= の 64 桁の 16 進 (小文字) を out (65 バイト以上) に作る
inline bool wifiPskHex(const char* pass, size_t passLen, const uint8_t* ssid, size_t ssidLen, char* out, size_t size) {
    if (size < 65 || ssidLen == 0 || ssidLen > 32 || !wifiPassphraseValid(pass, passLen)) return false;
    uint8_t psk[32];
    pbkdf2Sha1(pass, passLen, ssid, ssidLen, 4096, psk, sizeof psk);
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = kHex[psk[i] >> 4];
        out[i * 2 + 1] = kHex[psk[i] & 15];
    }
    out[64] = 0;
    secureWipe(psk, sizeof psk);
    return true;
}

} // namespace platform
