// USB の記述子の読み取り (src/platform/input_map.h) の試験。根拠:
// - USB 2.0 の 9.6.5 (インタフェース記述子の bInterfaceNumber と bAlternateSetting)
// - Device Class Definition for HID 1.11 の 6.2.1 (HID 記述子)、6.2.2.2 (短い項目)、6.2.2.4〜6.2.2.8 (主項目、
//   グローバル項目、ローカル項目)、付録 D / E の例の形
// - HID Usage Tables 1.5 の 4 章 (Generic Desktop: Joystick $04、Game Pad $05、X $30、Y $31、Hat Switch $39)、12 章 (Button)
#include <initializer_list>
#include <vector>

#include "platform/input_map.h"
#include "test_check.h"

namespace {

typedef std::vector<uint8_t> Bytes;

Bytes join(std::initializer_list<Bytes> parts) {
    Bytes all;
    for (const Bytes& p : parts) all.insert(all.end(), p.begin(), p.end());
    return all;
}

// コンフィグレーション記述子 (wTotalLength は中身に合わせる)
Bytes configuration(std::initializer_list<Bytes> parts) {
    Bytes all = join({{9, 0x02, 0, 0, 1, 1, 0, 0x80, 50}, join(parts)});
    all[2] = (uint8_t)all.size();
    all[3] = (uint8_t)(all.size() >> 8);
    return all;
}
Bytes interfaceDesc(int number, int alternate) { return {9, 0x04, (uint8_t)number, (uint8_t)alternate, 1, 3, 0, 0, 0}; }
Bytes hidDesc(int country, int length) {
    return {9, 0x21, 0x11, 0x01, (uint8_t)country, 1, 0x22, (uint8_t)length, (uint8_t)(length >> 8)};
}
const Bytes kEndpoint = {7, 0x05, 0x81, 0x03, 8, 0, 10};
const Bytes kAssociation = {8, 0x0b, 0, 2, 3, 0, 0, 0}; // 知らない種類の記述子の代わり

struct Info {
    bool found;
    unsigned type, length;
};
Info info(const Bytes& c, int iface) {
    uint8_t type = 0;
    unsigned length = 0;
    const bool found = platform::hidReportDescriptorInfo(c.data(), (unsigned)c.size(), iface, type, length);
    return {found, type, length};
}
int country(const Bytes& c, int iface) {
    uint8_t v = 0xee;
    return platform::hidCountryCode(c.data(), (unsigned)c.size(), iface, v) ? v : -1;
}

void testConfiguration() {
    printf("configuration descriptor\n");
    const Bytes c = configuration({kAssociation, interfaceDesc(0, 0), hidDesc(15, 0x1234), kEndpoint, interfaceDesc(3, 0),
                                   hidDesc(33, 65), kEndpoint});
    CHECK_EQ(info(c, 0).found, true);
    CHECK_EQ(info(c, 0).type, 0x22);
    CHECK_EQ(info(c, 0).length, 0x1234); // 2 バイトの値は下位が先
    CHECK_EQ(info(c, 3).length, 65);
    CHECK_EQ(info(c, 1).found, false);
    CHECK_EQ(country(c, 0), 15);
    CHECK_EQ(country(c, 3), 33);
    CHECK_EQ(country(c, 1), (uint64_t)(int64_t)-1);
    // 代替設定 0 の記述子を見る (選んでいない代替設定の HID 記述子は使わない)
    const Bytes alt = configuration({interfaceDesc(0, 1), hidDesc(1, 11), kEndpoint, interfaceDesc(0, 0), hidDesc(2, 22), kEndpoint});
    CHECK_EQ(info(alt, 0).length, 22);
    CHECK_EQ(country(alt, 0), 2);
    // HID でないインタフェース
    const Bytes none = configuration({interfaceDesc(0, 0), kEndpoint});
    CHECK_EQ(info(none, 0).found, false);
    CHECK_EQ(country(none, 0), (uint64_t)(int64_t)-1);
    // どこで切れても、渡した長さの外を読まない (メモリの検査を付けたビルドで見る)
    for (size_t n = 0; n < c.size(); n++) {
        const Bytes cut(c.begin(), c.begin() + (long)n);
        info(cut, 3);
        country(cut, 3);
    }
    CHECK_EQ(info(Bytes(c.begin(), c.begin() + 9 + 8 + 9 + 5), 0).found, false); // HID 記述子の途中まで
    // 記述子の長さが、読む所に足りない (形は壊れていない)
    const Bytes noCountry = configuration({interfaceDesc(0, 0), {4, 0x21, 0x11, 0x01}});
    CHECK_EQ(info(noCountry, 0).found, false);
    CHECK_EQ(country(noCountry, 0), (uint64_t)(int64_t)-1);
    const Bytes countryOnly = configuration({interfaceDesc(0, 0), {5, 0x21, 0x11, 0x01, 15}});
    CHECK_EQ(info(countryOnly, 0).found, false);
    CHECK_EQ(country(countryOnly, 0), 15);
    // 数 (bNumDescriptors) は 255 でも、bLength の外にある $22 は読まない
    const Bytes many = configuration({interfaceDesc(0, 0), {9, 0x21, 0x11, 0x01, 0, 255, 0x23, 4, 0}, {0x22, 0x21, 0x10, 0x00}});
    CHECK_EQ(info(many, 0).found, false);
    // レポート記述子の長さが 0
    CHECK_EQ(info(configuration({interfaceDesc(0, 0), hidDesc(0, 0)}), 0).found, false);
    // 壊れた記述子 (長さ 1) がうしろにあっても、その前にあるものは読める。前にあれば読まない
    CHECK_EQ(info(configuration({interfaceDesc(0, 0), hidDesc(0, 7), {1, 0x05}}), 0).length, 7);
    CHECK_EQ(info(configuration({{1, 0x0b}, interfaceDesc(0, 0), hidDesc(0, 7)}), 0).found, false);
}

struct Range {
    bool found;
    int min, max;
};
Range hat(const Bytes& d) {
    int lo = 0, hi = 0;
    const bool found = platform::hidHatLogicalRange(d.data(), (unsigned)d.size(), lo, hi);
    return {found, lo, hi};
}

const Bytes kPad = {0x05, 0x01, 0x09, 0x05, 0xa1, 0x01};   // Generic Desktop、Game Pad、Collection (Application)
const Bytes kStick = {0x05, 0x01, 0x09, 0x04, 0xa1, 0x01}; // 同じく Joystick
const Bytes kAxes = {0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02};
const Bytes kButtons = {0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02};
const Bytes kHat18 = {0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42};
const Bytes kHat07 = {0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42};
const Bytes kPadding = {0x75, 0x04, 0x95, 0x01, 0x81, 0x03}; // 定数の 4 ビット
const Bytes kEnd = {0xc0};

void testHat() {
    printf("report descriptor: hat switch\n");
    // ボタン、軸、詰め物、レポート ID があっても、ハットの論理範囲を返す
    const Bytes id = {0x85, 0x01};
    for (const Bytes& device : {kPad, kStick}) {
        const Bytes d = join({device, id, kButtons, kAxes, kHat18, kPadding, kEnd});
        CHECK_EQ(hat(d).found, true);
        CHECK_EQ(hat(d).min, 1);
        CHECK_EQ(hat(d).max, 8);
        const Bytes e = join({device, kHat07, kPadding, kAxes, kButtons, kEnd});
        CHECK_EQ(hat(e).found, true);
        CHECK_EQ(hat(e).min, 0);
        CHECK_EQ(hat(e).max, 7);
    }
    // ハットが 2 つあれば、初めのもの (GamePadInput::hat は最初のハット)
    CHECK_EQ(hat(join({kPad, kHat18, kHat07, kEnd})).min, 1);
    CHECK_EQ(hat(join({kPad, kHat07, kHat18, kEnd})).max, 7);
    // データの大きさは、同じ値なら 1、2、4 バイトのどれで書いてもよい (6.2.2.2)
    const Bytes wide = {0x06, 0x01, 0x00, 0x0a, 0x39, 0x00, 0x17, 1, 0, 0, 0, 0x26, 8, 0, 0x75, 4, 0x95, 1, 0x82, 0x42, 0x00};
    CHECK_EQ(hat(join({kPad, wide, kEnd})).found, true);
    CHECK_EQ(hat(join({kPad, wide, kEnd})).min, 1);
    CHECK_EQ(hat(join({kPad, wide, kEnd})).max, 8);
    // 論理範囲は次の主項目にも続く (グローバル項目)。軸の 0〜7 を引き継いだハット
    const Bytes axis07 = {0x05, 0x01, 0x09, 0x30, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x02};
    const Bytes hatOnly = {0x09, 0x39, 0x81, 0x42};
    CHECK_EQ(hat(join({kPad, axis07, hatOnly, kEnd})).found, true);
    CHECK_EQ(hat(join({kPad, axis07, hatOnly, kEnd})).max, 7);
    // ハットがない、8 方向でない
    CHECK_EQ(hat(join({kPad, kAxes, kButtons, kEnd})).found, false);
    const Bytes hat03 = {0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x03, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42};
    CHECK_EQ(hat(join({kPad, hat03, kEnd})).found, false);
    // ゲームパッドでもジョイスティックでもない装置 (マウス)
    const Bytes mouse = {0x05, 0x01, 0x09, 0x02, 0xa1, 0x01};
    CHECK_EQ(hat(join({mouse, kHat07, kEnd})).found, false);
    // どこで切れても、渡した長さの外を読まない
    const Bytes all = join({kPad, kButtons, kAxes, kHat18, kEnd});
    for (size_t n = 0; n < all.size(); n++) {
        const Bytes cut(all.begin(), all.begin() + (long)n);
        const bool whole = n + 1 >= all.size(); // 最後の End Collection だけがない
        CHECK_EQ(hat(cut).found, whole);
    }
}

// 最初のハットの選び方を、値を読む Circle の CUSBGamePadStandardDevice::DecodeReport() に合わせたところ
void testHatSelection() {
    printf("report descriptor: the same hat as circle\n");
    const Bytes range18 = {0x15, 0x01, 0x25, 0x08}, range07 = {0x15, 0x00, 0x25, 0x07}, hatUsage = {0x05, 0x01, 0x09, 0x39};
    const Bytes one = {0x75, 0x04, 0x95, 0x01}, input = {0x81, 0x42};
    // Report Count が 0 なら値は入らない。次のハットが最初になる
    const Bytes empty = join({hatUsage, range07, {0x75, 0x04, 0x95, 0x00}, input});
    CHECK_EQ(hat(join({kPad, empty, kEnd})).found, false);
    CHECK_EQ(hat(join({kPad, empty, kHat18, kEnd})).min, 1);
    // 定数の Input ではハットの用途が残り、次の Data、Variable の Input がハットになる
    const Bytes constant = join({kPad, hatUsage, range07, one, {0x81, 0x03}, range18, input, kEnd});
    CHECK_EQ(hat(constant).found, true);
    CHECK_EQ(hat(constant).min, 1);
    // 軸の用途のあとに並べた $39 は、その Input の軸の 1 つとして読まれる
    CHECK_EQ(hat(join({kPad, {0x05, 0x01, 0x09, 0x30, 0x09, 0x39}, range07, one, input, kEnd})).found, false);
    // 4 バイトの Usage (上位が Usage Page) は、Circle ではハットにならない
    CHECK_EQ(hat(join({kPad, {0x0b, 0x39, 0x00, 0x01, 0x00}, range07, one, input, kEnd})).found, false);
    // ほかの Usage Page の $39 が先に hats[0] に入るときは、あとに本物のハットがあっても使わない
    const Bytes vendor = join({{0x06, 0x00, 0xff, 0x09, 0x39}, range07, one, input});
    CHECK_EQ(hat(join({kPad, vendor, kHat18, kEnd})).found, false);
    // Circle は 2 つ目の Report ID で読むのをやめる
    CHECK_EQ(hat(join({kPad, {0x85, 0x01}, kAxes, {0x85, 0x02}, kHat18, kEnd})).found, false);
    // 論理範囲がなければ物理範囲。どちらもなければ使わない
    const Bytes physical = join({hatUsage, {0x35, 0x01, 0x45, 0x08}, one, input});
    CHECK_EQ(hat(join({kPad, physical, kEnd})).found, true);
    CHECK_EQ(hat(join({kPad, physical, kEnd})).min, 1);
    CHECK_EQ(hat(join({kPad, hatUsage, one, input, kEnd})).found, false);
    // 負の論理範囲 (5.8: 2 の補数)
    const Bytes negative = join({hatUsage, {0x15, 0xfd, 0x25, 0x04}, one, input});
    CHECK_EQ(hat(join({kPad, negative, kEnd})).found, true);
    CHECK_EQ(hat(join({kPad, negative, kEnd})).min, (uint64_t)(int64_t)-3);
    // Push / Pop (6.2.2.7) で論理範囲が元に戻る。Push していない Pop は使わない
    const Bytes pushed = join({kPad, range18, {0xa4}, kButtons, {0xb4}, hatUsage, one, input, kEnd});
    CHECK_EQ(hat(pushed).found, true);
    CHECK_EQ(hat(pushed).min, 1);
    CHECK_EQ(hat(join({kPad, {0xb4}, kHat18, kEnd})).found, false);
    // Usage Page と物理範囲も元に戻る
    const Bytes page = join({kPad, {0xa4}, {0x06, 0x00, 0xff}, {0xb4}, {0x09, 0x39}, range18, one, input, kEnd});
    CHECK_EQ(hat(page).found, true);
    const Bytes physicalBack = join({kPad, {0x35, 0x01, 0x45, 0x08, 0xa4, 0x35, 0x00, 0x46, 0x3b, 0x01, 0xb4}, hatUsage, one, input, kEnd});
    CHECK_EQ(hat(physicalBack).found, true);
    CHECK_EQ(hat(physicalBack).min, 1);
    // Push の中で書いた論理範囲は、Pop のあとには残らない
    CHECK_EQ(hat(join({kPad, {0xa4}, range18, {0xb4}, hatUsage, one, input, kEnd})).found, false);
    // 4 段までは積める。5 段目はあふれる
    const Bytes push4 = {0xa4, 0xa4, 0xa4, 0xa4}, pop4 = {0xb4, 0xb4, 0xb4, 0xb4};
    CHECK_EQ(hat(join({kPad, range18, push4, range07, pop4, hatUsage, one, input, kEnd})).min, 1);
    CHECK_EQ(hat(join({kPad, push4, {0xa4}, kHat18, kEnd})).found, false);
    // 長い項目 (6.2.2.3)
    const Bytes longItem = {0xfe, 0x02, 0x10, 0x00, 0x00};
    CHECK_EQ(hat(join({kPad, longItem, kHat18, kEnd})).found, false);
    CHECK_EQ(hat(join({kPad, kHat18, longItem, kEnd})).found, true);
    CHECK_EQ(hat(Bytes()).found, false);
}

} // namespace

int main() {
    testConfiguration();
    testHat();
    testHatSelection();
    return finish();
}
