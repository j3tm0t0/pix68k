// platform/bt_keys.h (Bluetooth のゲームパッドの登録のファイルの 1 行) のテスト (#525)
#include "platform/bt_keys.h"
#include "test_check.h"

#include <stdio.h>
#include <string.h>

#include <initializer_list>

using namespace platform;

int main() {
    BtAddr addr;
    uint8_t key[16];
    uint8_t type = 99;
    CHECK_EQ(btKeyParseLine("00:1F:E2:CF:EF:30 07b7702866ea0c83f9ffec2f0a96ec4a 0\n", addr, key, type), true);
    char text[18];
    addr.format(text);
    CHECK_EQ(strcmp(text, "00:1F:E2:CF:EF:30"), 0);
    CHECK_EQ(key[0], 0x07);
    CHECK_EQ(key[15], 0x4A);
    CHECK_EQ(type, 0);
    // 書いたものを読むと元に戻る
    char line[BT_KEY_LINE_MAX];
    for (unsigned t : {0u, 4u, 10u, 99u, 100u, 255u}) {
        const size_t n = btKeyFormatLine(line, addr, key, (uint8_t)t);
        CHECK_EQ(n, strlen(line));
        CHECK_EQ(n < BT_KEY_LINE_MAX, true);
        CHECK_EQ(line[n - 1], '\n');
        BtAddr a2;
        uint8_t k2[16], t2 = 0;
        CHECK_EQ(btKeyParseLine(line, a2, k2, t2), true);
        CHECK_EQ(a2 == addr, true);
        CHECK_EQ(memcmp(k2, key, 16), 0);
        CHECK_EQ(t2, t);
    }
    CHECK_EQ(strcmp(line, "00:1F:E2:CF:EF:30 07b7702866ea0c83f9ffec2f0a96ec4a 255\n"), 0);
    // 大文字の 16 進、CRLF、鍵の種類なし、行末の空白
    CHECK_EQ(btKeyParseLine("aa:bb:cc:dd:ee:ff 07B7702866EA0C83F9FFEC2F0A96EC4A 4\r\n", addr, key, type), true);
    CHECK_EQ(type, 4);
    CHECK_EQ(key[1], 0xB7);
    CHECK_EQ(btKeyParseLine("aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a", addr, key, type), true);
    CHECK_EQ(type, 0);
    CHECK_EQ(btKeyParseLine("aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a 6  \n", addr, key, type), true);
    CHECK_EQ(type, 6);
    // 形の合わない行は読まず、渡したものを変えない
    type = 77;
    static const char* const bad[] = {
        "",
        "\n",
        "# comment",
        "aa:bb:cc:dd:ee:ff",
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4",       // 鍵が 1 桁短い
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4g 4",     // 16 進でない
        "aa:bb:cc:dd:ee:fg 07b7702866ea0c83f9ffec2f0a96ec4a 4",     // アドレスが違う
        "aa:bb:cc:dd:ee:ff  07b7702866ea0c83f9ffec2f0a96ec4a 4",    // 空白が 2 つ
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a4",      // 鍵のあとに空白が無い
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a x",     // 種類が数でない
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a 256",   // 種類が大きすぎる
        "aa:bb:cc:dd:ee:ff 07b7702866ea0c83f9ffec2f0a96ec4a 4 5",
    };
    for (const char* s : bad) {
        if (btKeyParseLine(s, addr, key, type)) printf("  accepted: [%s]\n", s);
        CHECK_EQ(btKeyParseLine(s, addr, key, type), false);
    }
    CHECK_EQ(type, 77);

    char name[8];
    btPrintableName("Pad\x1b[2J\xe3\x81\x82!", name, sizeof name);
    CHECK_EQ(strcmp(name, "Pad?[2J"), 0);
    btPrintableName(nullptr, name, sizeof name);
    CHECK_EQ(name[0], 0);
    return finish();
}
