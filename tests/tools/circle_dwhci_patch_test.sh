#!/bin/sh
# Circle の DWHCI のドライバの書き換え (tools/circle_dwhci_patch.sh、#830) を確かめる。
#   使い方: tests/tools/circle_dwhci_patch_test.sh <リポジトリの場所> <C++ コンパイラ>
#   1. Circle の今の版に当たり、書き換えるのが狙った所だけであること (submodule の external/circle がなければ飛ばす)
#   2. 書き換えた CDWHCIFrameSchedulerPeriodic を偽物のレジスタで動かし、答えを Y+2、Y+3、Y+4 に取りに行くこと (Y は頼んだフレーム)
#      フレーム番号の折り返し (0x3FFF の次は 0) もまたぐ
#   3. 書き換える行がなくなったときと、書き換えたあとのファイルにもう一度当てたとき、スクリプトが失敗すること
set -u
ROOT=$1
CXX=${2:-c++}
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
PER=$ROOT/external/circle/lib/usb/dwhciframeschedper.cpp
DEV=$ROOT/external/circle/lib/usb/dwhcidevice.cpp
[ -f "$PER" ] || { echo "skip: external/circle がない"; exit 77; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
PATCH=$ROOT/tools/circle_dwhci_patch.sh

if sh "$PATCH" "$PER" "$T/per.cpp" "$DEV" "$T/dev.cpp" 2>"$T/err"; then ok '今の版に書き換えが当たる'; else ng "当たらない: $(cat "$T/err")"; exit 1; fi
[ "$(diff "$PER" "$T/per.cpp" | grep -c '^<')" = 2 ] && ok '予定の計算で変わるのは 2 行' || ng '予定の計算で変わる行の数が違う'
[ "$(diff "$DEV" "$T/dev.cpp" | grep -c '^<')" = 0 ] && ok 'dwhcidevice.cpp は足すだけ' || ng 'dwhcidevice.cpp の行が変わった'
# 足した所は StageStateCompleteSplit の中、CompleteSplit() が TRUE のとき、待ち行列に入れる前
if awk '/^\tcase StageStateCompleteSplit:/ { s = 1 } s == 1 && /CompleteSplit \(\)\)$/ { s = 2 } s == 2 && /pix68k \(#830\)/ { s = 3 }
        s == 3 && /StartTransaction \(pStageData\);/ { s = 4 } s == 4 && /QueueTransaction \(pStageData\);/ { s = 5 } /LeaveCompleteSplit:/ { exit }
        END { exit s != 5 }' "$T/dev.cpp"; then ok 'やり直しは待ち行列を通さない'; else ng 'やり直しの場所が違う'; fi

# 偽物の Circle
mkdir -p "$T/inc/circle/usb"
cat > "$T/inc/circle/usb/dwhciframeschedper.h" <<'E'
#pragma once
#include <cassert>
#include <cstdint>
typedef bool boolean;
typedef uint16_t u16;
typedef uint32_t u32;
#define TRUE true
#define FALSE false
#define USE_USB_SOF_INTR
struct CTimer { static CTimer* Get() { static CTimer t; return &t; } void usDelay(unsigned) {} };
enum { LogError };
struct CLogger { static CLogger* Get() { static CLogger l; return &l; } template <class... A> void Write(A...) {} };
#define DWHCI_MAX_FRAME_NUMBER 0x3FFF
#define DWHCI_HOST_FRM_NUM 0
#define DWHCI_HOST_FRM_NUM_NUMBER(r) ((r) & 0xFFFF)
#define DWHCI_HOST_CHAN_INT_XFER_COMPLETE 1
#define DWHCI_HOST_CHAN_INT_NAK 16
#define DWHCI_HOST_CHAN_INT_ACK 32
#define DWHCI_HOST_CHAN_INT_NYET 64
extern u32 g_Frame;
struct CDWHCIRegister { CDWHCIRegister(u32) {} u32 Read() { return g_Frame; } };
#define IMPLEMENT_CLASS_ALLOCATOR(c)
class CDWHCIFrameSchedulerPeriodic {
public:
    CDWHCIFrameSchedulerPeriodic();
    ~CDWHCIFrameSchedulerPeriodic();
    void StartSplit();
    boolean CompleteSplit();
    void TransactionComplete(u32 nStatus);
    u16 GetFrameNumber();
    void PeriodicDelay(u16 usFrameOffset);
    boolean IsOddFrame() const;
private:
    CTimer* m_pTimer;
    unsigned m_nState, m_nTries;
    u16 m_usFrameOffset, m_usNextFrame;
};
E
for h in usb/dwhciregister usb/dwhci logger; do echo '#include <circle/usb/dwhciframeschedper.h>' > "$T/inc/circle/$h.h"; done
cat > "$T/main.cpp" <<'E'
#include <circle/usb/dwhciframeschedper.h>
#include <cstdio>
u32 g_Frame;
static int g_Bad;
static void check(bool c, const char* what, unsigned start, unsigned late) {
    if (!c) { printf("NG: %s (start %u, late %u)\n", what, start, late); g_Bad = 1; }
}
// フレーム番号は 14 ビットで折り返す
static u32 wrap(u32 n) { return n & DWHCI_MAX_FRAME_NUMBER; }
// 予約した偶奇に合う、いちばん早いマイクロフレーム (今のフレームには間に合わないとする)
static u32 sentAt(CDWHCIFrameSchedulerPeriodic& s) { return wrap(g_Frame + ((((g_Frame + 1) & 1) == (u32)s.IsOddFrame()) ? 1 : 2)); }
int main() {
    for (unsigned n = 0x3FF0; n < 0x4008; n++) {
        const unsigned start = wrap(n);
        if ((start & 7) == 6) continue; // ここには頼まない
        for (unsigned late = 0; late < 2; late++) { // 1 回目の割り込みが、マイクロフレーム 1 つ分遅れても
            CDWHCIFrameSchedulerPeriodic s;
            g_Frame = wrap(start - 1);
            s.StartSplit();
            check(s.GetFrameNumber() == start, "start split", start, late);
            g_Frame = start;
            check(s.IsOddFrame() == (start & 1), "parity of the start split", start, late);
            s.TransactionComplete(DWHCI_HOST_CHAN_INT_ACK);
            check(s.CompleteSplit(), "complete split", start, late);
            g_Frame = wrap(s.GetFrameNumber() + late);
            check(g_Frame == wrap(start + 1 + late), "prepared one microframe before", start, late);
            u32 at = sentAt(s);
            check(at == wrap(start + 2 + late), "first complete split", start, late);
            // ハブがまだ答えを持っていない (NYET): 続けて次のマイクロフレームに取りに行く
            unsigned tries = 1;
            for (;;) {
                g_Frame = at;
                s.TransactionComplete(DWHCI_HOST_CHAN_INT_NYET);
                if (!s.CompleteSplit()) break;
                u32 next = sentAt(s);
                check(next == wrap(at + 1), "next complete split", start, late);
                at = next;
                tries++;
            }
            check(tries == ((start & 7) == 5 ? 2u : 3u), "number of complete splits", start, late);
        }
        // 答えが来たら終わり
        CDWHCIFrameSchedulerPeriodic s;
        g_Frame = wrap(start - 1);
        s.StartSplit();
        s.GetFrameNumber();
        s.TransactionComplete(DWHCI_HOST_CHAN_INT_ACK);
        s.CompleteSplit();
        s.TransactionComplete(DWHCI_HOST_CHAN_INT_XFER_COMPLETE);
        check(!s.CompleteSplit(), "finished", start, 0);
    }
    return g_Bad;
}
E
run() { "$CXX" -std=c++17 -I"$T/inc" -o "$T/$1" "$T/main.cpp" "$2" 2>"$T/err" || { ng "コンパイルできない: $(head -5 "$T/err")"; return 2; }; "$T/$1" > "$T/log"; }
if run new "$T/per.cpp"; then ok '答えを Y+2、Y+3、Y+4 に取りに行く (割り込みが 1 つ遅れれば Y+3 から)'; else ng "$(head -5 "$T/log")"; fi
run old "$PER"
case $? in 1) ok '元の Circle では、この試験が失敗する' ;; *) ng '元の Circle でも試験が通った' ;; esac

for line in '		m_usFrameOffset = 2;' '	return !!(FrameNumber.Read () & 1);'; do
  L=$line awk '$0 != ENVIRON["L"]' "$PER" > "$T/bad.cpp"
  if sh "$PATCH" "$T/bad.cpp" "$T/o1" "$DEV" "$T/o2" 2>/dev/null; then ng "行がなくても成功した: $line"; else ok "行がないと失敗する: $line"; fi
done
L='	case StageStateCompleteSplit:' awk '$0 != ENVIRON["L"]' "$DEV" > "$T/bad.cpp"
if sh "$PATCH" "$PER" "$T/o1" "$T/bad.cpp" "$T/o2" 2>/dev/null; then ng 'case がなくても成功した'; else ok 'case がないと失敗する'; fi
# 二重に当てたとき: 片方だけが書き換え済みでも失敗する
if sh "$PATCH" "$T/per.cpp" "$T/o1" "$DEV" "$T/o2" 2>/dev/null; then ng 'dwhciframeschedper.cpp に 2 回当たった'; else ok 'dwhciframeschedper.cpp に 2 回は当たらない'; fi
if sh "$PATCH" "$PER" "$T/o1" "$T/dev.cpp" "$T/o2" 2>/dev/null; then ng 'dwhcidevice.cpp に 2 回当たった'; else ok 'dwhcidevice.cpp に 2 回は当たらない'; fi
exit $fail
