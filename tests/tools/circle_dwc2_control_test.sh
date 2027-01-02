#!/bin/sh
# 失敗する USB の装置で止まらないこと (#797)。tools/circle_dwc2.patch を当てた CUSBHostController::ControlMessage() を、
# Circle の本物の CUSBRequest と、偽物の装置につないで動かす。CUSBRequest は、失敗した要求の長さと、成功した要求の
# エラーを聞かれると assert で止まるので、ログに出すだけのつもりの行でも止まる (Argon ONE UP の起動がここで止まった)。
#   使い方: tests/tools/circle_dwc2_control_test.sh <リポジトリの場所> [C++ のコンパイラ]
# submodule の external/circle か patch コマンドがなければ飛ばす (77)
set -u
ROOT=$1
CXX=${2:-c++}
F=lib/usb/usbhostcontroller.cpp
C=$ROOT/external/circle
[ -f "$C/$F" ] || { echo "skip: external/circle がない"; exit 77; }
command -v patch >/dev/null 2>&1 || { echo "skip: patch コマンドがない"; exit 77; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/lib/usb" "$T/inc/circle/usb"
cp "$C/$F" "$T/$F"
# このファイルの分だけを取り出して当てる
awk -v f="$F" '/^--- a\// { on = $0 == "--- a/" f } on' "$ROOT/tools/circle_dwc2.patch" > "$T/one.patch"
[ -s "$T/one.patch" ] || { echo "NG: $F の書き換えがない"; exit 1; }
(cd "$T" && patch -p1 -s -F0 < one.patch) || { echo "NG: 書き換えが当たらない"; exit 1; }
awk 'index($0, "int CUSBHostController::ControlMessage (") == 1 { on = 1 } on { print } on && $0 == "}" { exit }' "$T/$F" > "$T/control.inc"
grep -q 'Control request failed' "$T/control.inc" || { echo "NG: ControlMessage() を取り出せない"; exit 1; }

cat > "$T/inc/circle/types.h" <<'H'
#pragma once
#include <cstddef>
#include <cstdint>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef bool boolean;
#define TRUE true
#define FALSE false
H
cat > "$T/inc/circle/classallocator.h" <<'H'
#pragma once
#define DECLARE_CLASS_ALLOCATOR
#define IMPLEMENT_CLASS_ALLOCATOR(c)
H
cat > "$T/inc/circle/usb/usb.h" <<'H'
#pragma once
#include <circle/types.h>
enum TUSBError { USBErrorStall, USBErrorTimeout, USBErrorUnknown };
struct TSetupData { u8 bmRequestType, bRequest; u16 wValue, wIndex, wLength; };
#define GET_DESCRIPTOR 6
#define DESCRIPTOR_STRING 3
H
cat > "$T/inc/circle/usb/usbendpoint.h" <<'H'
#pragma once
#include <circle/types.h>
enum { EndpointTypeControl, EndpointTypeIsochronous };
struct CUSBDevice { u8 GetAddress() const { return 5; } };
struct CUSBEndpoint {
    int resets = 0;
    CUSBDevice dev;
    int GetType() const { return EndpointTypeControl; }
    u32 GetMaxPacketSize() const { return 64; }
    void ResetPID() { resets++; }
    CUSBDevice* GetDevice() { return &dev; }
};
H
sed 's/^#include <circle\/usb\/usbrequest.h>/#include "usbrequest.h"/' "$C/lib/usb/usbrequest.cpp" > "$T/usbrequest.cpp"
cp "$C/include/circle/usb/usbrequest.h" "$T/usbrequest.h"
cat > "$T/main.cpp" <<'H'
#undef NDEBUG
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <string>
#include "usbrequest.cpp"
enum { LogWarning };
static std::string g_log;
static int g_lines;
struct CLogger {
    static CLogger* Get() { static CLogger l; return &l; }
    void Write(const char*, int, const char* fmt, ...) {
        char b[256];
        va_list a;
        va_start(a, fmt);
        vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        g_log = b;
        g_lines++;
    }
};
struct CUSBHostController {
    bool dwhci = true;
    int answer = 0;                       // 読めた長さ。負なら失敗
    TUSBError error = USBErrorStall;
    bool IsDWHCI() const { return dwhci; }
    bool SubmitBlockingRequest(CUSBRequest* r) {
        r->SetStatus(answer >= 0);
        if (answer >= 0) r->SetResultLen(answer);
        else r->SetUSBError(error);
        return answer >= 0;
    }
    int ControlMessage(CUSBEndpoint*, u8, u8, u16, u16, void*, u16);
};
#include "control.inc"

static int fails;
static void check(bool b, const char* what) {
    printf("%s: %s\n", b ? "ok" : "NG", what);
    if (!b) fails++;
}
int main() {
    CUSBHostController h;
    CUSBEndpoint ep;
    u8 buf[64];
    // 要求を断る装置 (GET_REPORT と SET_REPORT)
    h.answer = -1;
    check(h.ControlMessage(&ep, 0xa1, 1, 0x30c, 1, buf, 2) == -1 && g_lines == 1 && ep.resets == 1, "断られた GET_REPORT で止まらない");
    check(g_log.find("got -1 (URB len 0 err 0)") != std::string::npos, "断られたことがログに出る");
    check(h.ControlMessage(&ep, 0x21, 9, 0x30c, 1, buf, 2) == -1 && g_lines == 2, "断られた SET_REPORT で止まらない");
    // 答えない装置。データのない要求
    h.error = USBErrorTimeout;
    check(h.ControlMessage(&ep, 0, 9, 1, 0, nullptr, 0) == -1 && g_lines == 3, "答えない装置で止まらない");
    check(g_log.find("err 1)") != std::string::npos, "エラーの種類がログに出る");
    // 短い記述子は、成功でもログに出す
    h.answer = 8;
    check(h.ControlMessage(&ep, 0x80, 6, 0x100, 0, buf, 18) == 8 && g_lines == 4, "短い記述子で止まらない");
    check(g_log.find("got 8 (URB len 8 err 0)") != std::string::npos, "短い記述子の長さがログに出る");
    // ログに出さない場合
    check(h.ControlMessage(&ep, 0x80, 6, 0x301, 0, buf, 64) == 8 && g_lines == 4, "短い文字列の記述子はログに出さない");
    h.answer = 18;
    check(h.ControlMessage(&ep, 0x80, 6, 0x100, 0, buf, 18) == 18 && g_lines == 4, "成功はログに出さない");
    h.answer = -1;
    h.dwhci = false;
    check(h.ControlMessage(&ep, 0xa1, 1, 0x30c, 1, buf, 2) == -1 && g_lines == 4, "xHCI ではログに出さない");
    h.dwhci = true;
    for (int i = 0; i < 100; i++) h.ControlMessage(&ep, 0xa1, 1, 0x30c, 1, buf, 2);
    check(g_lines == 40, "ログは 40 件まで");
    return fails != 0;
}
H
"$CXX" -std=c++17 -w -I "$T/inc" -I "$T" "$T/main.cpp" -o "$T/t" || { echo "NG: コンパイルできない"; exit 1; }
"$T/t" || { echo "NG: 止まったか、結果が違う"; exit 1; }
