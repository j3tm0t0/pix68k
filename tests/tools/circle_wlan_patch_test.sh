#!/bin/sh
# Circle の WLAN の書き換え (tools/circle_wlan_patch.sh、#407) を確かめる。
#   使い方: tests/tools/circle_wlan_patch_test.sh <リポジトリの場所>
# external/circle か hostap (submodule の中の submodule) がなければ 77 (SKIP)
set -u
ROOT=$1
SRC=$ROOT/external/circle
[ -f "$SRC/addon/wlan/hostap/src/utils/os_circle.cpp" ] || { echo "skip: hostap がない"; exit 77; }
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
FILES="addon/wlan/hostap/src/utils/os_circle.cpp addon/wlan/p9util.cpp addon/wlan/p9error.cpp addon/wlan/p9chan.cpp addon/wlan/bcm4343.cpp addon/wlan/ether4330.c addon/wlan/emmc.c addon/wlan/p9arch.h include/circle/dmachannel.h addon/wlan/p9arch.cpp addon/wlan/hostap/src/drivers/driver_circle.cpp include/circle/net/netdevlayer.h include/circle/macb.h lib/macb.cpp lib/net/netdevlayer.cpp"
# 設定メニューの Wi-Fi (#449) で書き換えるもの (下の最後の繰り返しの試験には入れず、別に確かめる)
FILES449="addon/wlan/hostap/wpa_supplicant/Makefile.circle addon/wlan/hostap/wpa_supplicant/main_circle.cpp lib/net/dhcpclient.cpp lib/net/arphandler.cpp"
copy() { for c in $FILES $FILES449; do mkdir -p "$1/$(dirname "$c")"; cp "$SRC/$c" "$1/$c"; done; }
copy "$T/out"
if sh "$ROOT/tools/circle_wlan_patch.sh" "$SRC" "$T/out"; then ok '今の版に書き換えが当たる'; else ng '当たらない'; exit 1; fi
O=$T/out/addon/wlan/hostap/src/utils/os_circle.cpp
awk '$0 == "int vprintf (const char *format, va_list ap)" { on = 1 } on { print } on && $0 == "}" { exit }' "$O" > "$T/v"
grep -q FormatV "$T/v" && ng 'wpa_supplicant の値をログに出す' || ok 'wpa_supplicant の値をログに出さない'
# 書き換えた vprintf() をホストで動かす: 値より前だけを出し、値から始まる行は出さない (#425)
if command -v c++ >/dev/null 2>&1; then
  {
    cat <<'EOF2'
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
struct CString { char b[1000]; CString () { b[0] = 0; } CString &operator= (const char *s) { strncpy (b, s, 999); b[999] = 0; return *this; }
	operator const char * () const { return b; } int GetLength () const { return (int) strlen (b); } };
static char g_out[2000];
struct L { void Write (const char *, int, const char *, const char *s) { strcat (g_out, s); strcat (g_out, "|"); } };
static L g_l; struct CLogger { static L *Get () { return &g_l; } }; enum { LogDebug }; static const char From[] = "wpa";
EOF2
    sed 's/^int vprintf /int vprintf_ /' "$T/v"
    cat <<'EOF2'
static void t (const char *f, ...) { va_list a; va_start (a, f); vprintf_ (f, a); va_end (a); }
int main () {
	t ("Setting country code to '%c%c'\n", 'J', 'P');
	t ("Trying to associate with %02x (SSID='%s' freq=%d MHz)\n", 1, "secret", 2412);
	t ("%s: deinit\n", "secret");
	t ("plain line\n");
	const char *want = "Setting country code to (...)|Trying to associate with (...)|plain line|";
	if (strcmp (g_out, want) != 0) { printf ("%s\n", g_out); return 1; }
	return 0;
}
EOF2
  } > "$T/v.cpp"
  if c++ -w -o "$T/v.bin" "$T/v.cpp" 2> "$T/v.err"; then
    "$T/v.bin" && ok 'wpa_supplicant のログは値より前だけ' || ng 'wpa_supplicant のログの書き方'
  else cat "$T/v.err"; ng 'vprintf の試験のビルド'; fi
else ng 'c++ がない (vprintf の試験)'; fi
grep -q 'debug_hexdump (' "$O" && ng 'バイト列をログに出す' || ok 'バイト列をログに出さない'
awk '$0 == "int print (const char *fmt, ...)" { on = 1 } on { print } on && $0 == "}" { exit }' "$T/out/addon/wlan/p9util.cpp" > "$T/p"
awk '/strncmp \(fmt, "ether4330:"/ { s = NR } /return 0;/ && s && !r { r = NR } /FormatV/ { f = NR } END { exit !(s && r && f && r < f) }' "$T/p" &&
  ok 'ドライバのほかの表示は、値を入れる前にやめる' || ng 'ドライバの表示'
grep -q 'debug_hexdump (' "$T/out/addon/wlan/p9util.cpp" && ng 'ドライバのバイト列をログに出す' || ok 'ドライバのバイト列をログに出さない'
# ほかにバイト列を出す所が増えていないか (使っているのは上の 2 つの関数だけ。注釈は除く)
grep -rnE '^[^/]*debug_hexdump *\(' "$SRC"/addon/wlan/*.c* "$SRC"/addon/wlan/hostap/src/*/*circle* "$SRC"/addon/wlan/hostap/wpa_supplicant/*circle* |
  grep -vE '/(p9util|os_circle)\.cpp:' | grep . && ng 'debug_hexdump を使う所が増えた' || ok 'debug_hexdump を使うのは 2 か所だけ'
# error() の引数は、決まった文字列と、ファームウェアのファイル名 (genbuf) だけ
grep -rnE '[^a-z_](cmd)?error *\(' "$SRC"/addon/wlan/*.c "$SRC"/addon/wlan/p9*.cpp | grep -vE 'waserror|nexterror|//|\(const char|\(Cmdbuf|error *\((cb, *)?"|\(E(io|nomem|nonexist)\)|up->genbuf|: *error \(err\)|:.error \(err\);' | grep . && ng 'error() の引数が変わった' || ok 'error() に値を渡さない'
E=$T/out/addon/wlan/ether4330.c
grep -qE '^\tsleep\(&ctl->(joinr|cmdr)' "$E" && ng '時間切れのない待ち' || ok 'join と命令の待ちに時間切れがある'
grep -nE '^[[:space:]]+while *\(+(cfgr|r\[[A-Za-z0-9]+\] *&)' "$E" "$T/out/addon/wlan/emmc.c" | grep -v ' != 0){' | grep . && ng 'レジスタを期限なしで待つ' || ok 'レジスタの待ちに期限がある'
[ "$(grep -cE '^[[:space:]]+WAITWHILE\(' "$E")" = 7 ] && ok '待ちは 7 か所 (sbreset は別)' || ng '待ちの数'
awk '/^sbreset/ { on = 1 } on' "$E" | sed -n '/^}/q;p' | grep -q 'waitcheck(&wn);' && ok 'sbreset の待ちに期限がある' || ng 'sbreset'
grep -q 'q = (Cmd\*)(b->rp + sizeof(\*p));' "$E" && ng '応答の位置' || ok '応答は doffset の位置で見る'
awk '/^int dmawait/ { on = 1 } on' "$T/out/addon/wlan/p9arch.cpp" | sed -n '/^}/q;p' | awk '/CLOCKHZ/ { c = NR } /s_pDMA->Wait/ { w = NR } END { exit !(c && w && c < w) }' && ok 'DMA の待ちに期限がある' || ng 'DMA の待ち'
awk '/^fwload/ { on = 1 } on' "$E" | sed -n '/^}/q;p' > "$T/fw"
grep -q 'chiprev == 1 && iszero2w()' "$T/fw" && grep -q '"brcmfmac43436s-sdio.bin"' "$T/fw" && grep -q 'upload(ctl, fwfile, 0);' "$T/fw" &&
  grep -q 'upload(ctl, cfgfile, 1);' "$T/fw" && ! grep -q 'firmware\[i\]\.\(fw\|cfg\)file)' "$T/fw" &&
  grep -q '^int iszero2w (void)' "$T/out/addon/wlan/p9arch.cpp" && grep -q '^int iszero2w (void);' "$T/out/addon/wlan/p9arch.h" &&
  ok 'Zero 2 W の 43436S は brcmfmac43436s-sdio を読む (#425)' || ng 'Zero 2 W のファームウェア'
# ファームウェアは /pix68k/wifi/ になければ /pix68k/ から読む (#451)。書き換えた namec() をホストで動かす
if command -v c++ >/dev/null 2>&1; then
  {
    cat <<'EOF2'
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <set>
typedef int FRESULT; enum { FR_OK, FR_NO_FILE = 4, FR_NO_PATH = 5 }; enum { FA_READ = 1, FA_OPEN_EXISTING = 0 };
struct FIL { int x; };
static std::set<std::string> g_files; static std::string g_log, g_opened;
static FRESULT f_open (FIL *, const char *p, int) { g_opened += std::string (p) + "|"; if (g_files.count (p)) return FR_OK;
	if (strstr (p, "/wifi/err.bin")) return 1;	/* FR_DISK_ERR */
	std::string s (p); return g_files.count (s.substr (0, s.rfind ('/'))) || s.rfind ('/') == s.find ('/') ? FR_NO_FILE : FR_NO_PATH; }
static int f_close (FIL *) { return 0; }
static int f_lseek (FIL *, unsigned long) { return 0; }
static int f_read (FIL *, void *, size_t, unsigned *) { return 0; }
struct CString { std::string s; CString () {} CString (const char *p) : s (p) {} operator const char * () const { return s.c_str (); }
	void Format (const char *f, ...) { char b[400]; va_list a; va_start (a, f); vsnprintf (b, sizeof b, f, a); va_end (a); s = b; } };
static int print (const char *f, ...) { char b[400]; va_list a; va_start (a, f); vsnprintf (b, sizeof b, f, a); va_end (a); g_log += b; return 0; }
struct Chan { int type, open; unsigned long offset; FIL file; };
typedef unsigned long ulong;
static const char Enonexist[] = "file does not exist", Eio[] = "i/o error";
struct NotFound {}; static void error (const char *) { throw NotFound (); }
EOF2
    sed -e '/^#include/d' "$T/out/addon/wlan/p9chan.cpp" | sed -n '/^static CString \*s_pPath/,/^void cclose/p' | sed '$d'
    cat <<'EOF2'
static int bad;
static void t (const char *dir, const char *name, const char *files, const char *want) {
	g_files.clear (); g_log.clear (); g_opened.clear ();
	for (const char *p = files; *p; ) { const char *e = strchr (p, ' '); if (!e) e = p + strlen (p); g_files.insert (std::string (p, e)); p = *e ? e + 1 : e; }
	delete s_pPath; s_pPath = new CString (dir);
	std::string got;
	try { Chan *c = namec (name, 0, 0, 0); got = g_log; delete c; } catch (NotFound &) { got = "none"; }
	if (got != want) { printf ("%s%s: got [%s] want [%s] opened [%s]\n", dir, name, got.c_str (), want, g_opened.c_str ()); bad = 1; }
}
int main () {
	t ("SD:/pix68k/wifi/", "a.bin", "SD:/pix68k/wifi SD:/pix68k/wifi/a.bin SD:/pix68k/a.bin", "ether4330: read SD:/pix68k/wifi/a.bin\n");
	t ("SD:/pix68k/wifi/", "a.bin", "SD:/pix68k/wifi SD:/pix68k/a.bin", "ether4330: read SD:/pix68k/a.bin\n");
	t ("SD:/pix68k/wifi/", "a.bin", "SD:/pix68k/a.bin", "ether4330: read SD:/pix68k/a.bin\n");
	t ("SD:/pix68k/wifi/", "a.bin", "SD:/pix68k/wifi SD:/pix68k/b.bin", "none");
	t ("SD:/pix68k/wifi/", "a.bin", "SD:/a.bin", "none");
	t ("SD:/pix68k/wifi/", "err.bin", "SD:/pix68k/err.bin", "none");	/* a read error is not "missing" */
	t ("SD:/", "a.bin", "SD:/a.bin", "ether4330: read SD:/a.bin\n");
	t ("SD:/", "a.bin", "", "none");
	t ("USB:/pix68k/wifi/", "brcmfmac43436s-sdio.bin", "USB:/pix68k/brcmfmac43436s-sdio.bin", "ether4330: read USB:/pix68k/brcmfmac43436s-sdio.bin\n");
	return bad;
}
EOF2
  } > "$T/chan.cpp"
  if c++ -std=gnu++17 -w -o "$T/chan" "$T/chan.cpp" 2> "$T/chan.err"; then
    "$T/chan" && ok 'ファームウェアは /pix68k/wifi/ になければ /pix68k/ から読み、場所をログに出す (#451)' || ng 'ファームウェアの場所'
  else cat "$T/chan.err"; ng 'namec の試験のビルド'; fi
else ng 'c++ がない (namec の試験)'; fi
grep -q 'if(n < rlen && rlen <= Eaddrlen)' "$E" && ok '短い応答: 文字列は受けた分だけ、数とアドレスは断る' || ng '短い応答'
D=$T/out/addon/wlan/hostap/src/drivers/driver_circle.cpp
grep -qE 'assert \((alg|key_len|seq_len|key_idx|bss->|params->(extra|ssid_len|ssids))' "$D" && ng '届いたものの assert' || ok '届いたもので assert しない'
grep -q 'bss->ie_offset > bss->length - bss->ie_length' "$D" && ok '走査結果の長さを見る' || ng '走査結果の長さ'
# 走査結果の関数を取り出してホストで動かす (無効なチャネル、短い長さ、はみ出す IE)
if command -v c++ >/dev/null 2>&1; then
  {
    cat <<'EOF'
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef int8_t s8; typedef uint16_t u16; typedef uint32_t u32;
#define ETH_ALEN 6
#define FRAME_BUFFER_SIZE 1600
enum { WPA_SCAN_LEVEL_DBM = 1, WPA_SCAN_QUAL_INVALID = 2 };
struct wpa_scan_res { int flags; u8 bssid[6]; int freq; u16 beacon_int, caps; int noise, level; size_t ie_len; };
struct wpa_scan_results { wpa_scan_res **res; size_t num; };
#define os_zalloc(n) calloc (1, n)
#define os_free free
#define os_memset memset
#define os_memcpy memcpy
static u8 g_msg[4][FRAME_BUFFER_SIZE]; static unsigned g_len[4], g_n, g_i;
struct CBcm4343Device { bool ReceiveScanResult (void *p, unsigned *n) { if (g_i == g_n) return false; memcpy (p, g_msg[g_i], g_len[g_i]); *n = g_len[g_i++]; return true; } };
EOF
    awk '/^typedef u16 __le16;/ { on = 1 } /^static const char countries/ { exit } on' "$D"
    awk '/^static int chanspec2freq/ { on = 1 } /^static int wpa_driver_circle_disassociate/ { exit } on' "$D"
    cat <<'EOF'
static brcmf_bss_info_le *add (unsigned m, unsigned ch, unsigned ie) {
	brcmf_escan_result_le *e = (brcmf_escan_result_le *) g_msg[m];
	if (g_len[m] == 0) g_len[m] = offsetof (brcmf_escan_result_le, bss_info_le);
	brcmf_bss_info_le *b = (brcmf_bss_info_le *) (g_msg[m] + g_len[m]);
	b->version = 109; b->length = sizeof *b + ie; b->chanspec = ch; b->ie_offset = sizeof *b; b->ie_length = ie; b->BSSID[0] = ch;
	g_len[m] += b->length; e->bss_count++; return b;
}
static size_t run () { wpa_driver_circle_data d; CBcm4343Device n; d.netdev = &n; g_i = 0; wpa_scan_results *r = wpa_driver_circle_get_scan_results2 (&d); size_t k = r->num;
	for (size_t i = 0; i < k; i++) free (r->res[i]);
	free (r->res); free (r); return k; }
static void reset (unsigned n) { memset (g_msg, 0, sizeof g_msg); memset (g_len, 0, sizeof g_len); g_n = n; }
static int bad; static void check (const char *t, size_t got, size_t want) { if (got != want) { printf ("%s: %zu != %zu\n", t, got, want); bad = 1; } }
int main () {
	reset (1); add (0, 200, 8); add (0, 1, 8); add (0, 6, 12); check ("無効なチャネルのあと", run (), 2);
	reset (1); add (0, 1, 8)->version = 108; check ("版", run (), 0);
	reset (1); add (0, 1, 8)->length = 4; check ("短い length", run (), 0);
	reset (1); add (0, 1, 8)->length = 4000; check ("長い length", run (), 0);
	reset (1); add (0, 1, 8)->ie_length = 0xffffffff; check ("IE の長さ", run (), 0);
	reset (1); add (0, 1, 8)->ie_offset = 0xffff; check ("IE の位置", run (), 0);
	reset (2); add (0, 1, 8); g_len[0] = 8; add (1, 3, 8); check ("短いメッセージのあと", run (), 1);
	reset (1); add (0, 1, 8); ((brcmf_escan_result_le *) g_msg[0])->bss_count = 9; check ("件数が多い", run (), 1);
	return bad;
}
EOF
  } > "$T/scan.cpp"
  if c++ -std=gnu++17 -w -fsanitize=address -o "$T/scan" "$T/scan.cpp" 2> "$T/scan.err" ||
     c++ -std=gnu++17 -w -o "$T/scan" "$T/scan.cpp" 2> "$T/scan.err"; then
    "$T/scan" && ok '走査結果: 壊れた項目を捨て、あとの項目は読む' || ng '走査結果の試験'
  else cat "$T/scan.err"; ng '走査結果の試験のビルド'; fi
else ng 'c++ がない'; fi
grep -q 'm_pDevice = pDevice;' "$T/out/lib/net/netdevlayer.cpp" && ok '有線の装置にすぐ付け替える' || ng '付け替え'
grep -q 'm_DeviceType != NetDeviceTypeWLAN && !m_Bcm54213' "$T/out/lib/net/netdevlayer.cpp" && ok 'Wi-Fi なら Ethernet を初期化しない' || ng 'Ethernet の初期化'
# Pi 5 (#436): MACB も Wi-Fi のときは初期化せず、有線に切り替えるときに初期化する。iszero2w() は Pi 3 / Pi 4 にしかないので、呼ぶのは Pi 3 だけ
N=$T/out/lib/net/netdevlayer.cpp
awk '$0 == "\tif (m_DeviceType == NetDeviceTypeWLAN)" { a = NR } /m_MACB.Halt \(\);/ && a && NR == a + 2 { h = NR } $0 == "\telse if (!m_MACB.Initialize ())" && h && NR == h + 2 { ok = 1 } END { exit !ok }' "$N" &&
  grep -q '^	void Halt (void);' "$T/out/include/circle/macb.h" &&
  awk '/^boolean CNetDeviceLayer::UseEthernetIfUp/ { on = 1 } on' "$N" | grep -q 'if (!bInitialized && !m_MACB.Initialize ())' &&
  ok 'Pi 5: Wi-Fi なら MACB を止めるだけで、切り替えるときに初期化する' || ng 'Pi 5 の MACB'
[ "$(grep -c '^	if (!m_MACB.Initialize ())' "$N")" = 0 ] && ok 'Pi 5: 無条件の MACB の初期化は残っていない' || ng 'Pi 5 の MACB の初期化'
grep -q 'raspberrypi,5-model-b' "$E" && ng 'Pi 5 のファームウェアの名前' ||
  { [ "$(grep -c '"brcmfmac43455-sdio.bin"' "$E")" = 2 ] && ok 'Pi 5 は Pi 4 と同じ名前のファームウェアを読む' || ng 'Pi 5 のファームウェアの名前 (数)'; }
awk '/^#if RASPPI <= 3/ { in3 = 1 } /^#endif/ { in3 = 0 } /iszero2w\(\)/ && !in3 { bad = 1 } END { exit bad }' "$T/fw" && ok 'iszero2w() を呼ぶのは Pi 3 だけ' || ng 'iszero2w() の囲み'
# 止めるときの待ちに期限がある (macb_halt() は TGO が落ちるまで待ち続ける)
awk '/^void CMACBDevice::Halt/ { on = 1 } on' "$T/out/lib/macb.cpp" | sed -n '/^}/q;p' > "$T/halt"
grep -q 'i < 10000 && (macb_readl(TSR) & MACB_BIT(TGO))' "$T/halt" && grep -q 'macb_writel(NCR, MACB_BIT(CLRSTAT));' "$T/halt" &&
  ! grep -qE 'macb_halt|while' "$T/halt" && ok 'Pi 5: MACB を止める待ちに期限がある' || ng 'Pi 5 の MACB を止める待ち'
copy "$T/bad6"; grep -v 'raspberrypi,5-model-b.txt' "$SRC/addon/wlan/ether4330.c" > "$T/bad6/addon/wlan/ether4330.c"; copy "$T/o6"
sh "$ROOT/tools/circle_wlan_patch.sh" "$T/bad6" "$T/o6" 2>/dev/null && ng '行がなくても成功した: Pi 5 のファームウェアの名前' || ok '行がないと失敗する: Pi 5 のファームウェアの名前'
copy "$T/bad5"; grep -v 'm_MACB.Initialize' "$SRC/lib/net/netdevlayer.cpp" > "$T/bad5/lib/net/netdevlayer.cpp"; copy "$T/o5"
sh "$ROOT/tools/circle_wlan_patch.sh" "$T/bad5" "$T/o5" 2>/dev/null && ng '行がなくても成功した: MACB' || ok '行がないと失敗する: MACB'
# #449: wpa_supplicant への頼みごとの口と DHCP の取り直し
W=$T/out/addon/wlan/hostap/wpa_supplicant
cmp -s "$W/pix68k_wifi_wpa.h" "$ROOT/src/platform/wifi_wpa.h" && [ -f "$W/pix68k_wpa.cpp" ] && ok '#449: 口のファイルを写す' || ng '#449: 口のファイル'
grep -q 'pix68k_wpa.o' "$W/Makefile.circle" && ok '#449: 口をビルドする' || ng '#449: Makefile.circle'
grep -q 'pix68k_wpa_attach(global);' "$W/main_circle.cpp" && grep -q 'pix68k_wpa_attach(0);' "$W/main_circle.cpp" &&
  ok '#449: wpa_supplicant が口につなぐ' || ng '#449: main_circle.cpp'
D=$T/out/lib/net/dhcpclient.cpp
grep -q 'volatile int pix68k_dhcp_restart' "$D" && grep -q 'goto InitState;' "$D" && ! grep -q 'Sleep (10);' "$D" &&
  ! grep -q 'Sleep (nSleepTime);' "$D" && grep -q 'return DHCPStatusConfigChanged;' "$D" &&
  ok '#449: DHCP を取り直せる' || ng '#449: dhcpclient.cpp'
grep -q 'nTry-1\] && !pix68k_dhcp_restart' "$D" && ! grep -q 'Sleep (RESTART_DELAY);' "$D" &&
  ok '#449: DHCP の応答待ちと 60 秒の待ちもやめられる' || ng '#449: dhcpclient.cpp (待ち)'
A=$T/out/lib/net/arphandler.cpp
grep -q 'volatile int pix68k_arp_flush' "$A" && grep -q 'if (pix68k_arp_flush)' "$A" &&
  ok '#449: ARP の表を捨てられる' || ng '#449: arphandler.cpp'
# #796: 送信の待ち行列を数える
E=$T/out/addon/wlan/ether4330.c
[ "$(grep -c 'txstalled(edev, &txno\.' "$E")" = 2 ] && grep -A1 'ctl->txseq == ctl->txwindow){' "$E" | grep -q 'txno.no_credit' &&
  grep -A1 'if(ctl->fcmask & 1<<2){' "$E" | grep -q 'txno.flow_off' && grep -A1 '^		ctl->txseq++;' "$E" | grep -q txpassed &&
  ok '#796: 送信の待ち行列を数える' || ng '#796: ether4330.c'
for pat in 'main_circle.o' 'exitcode = wpa_supplicant_run' 'Sleep (10);' 'Sleep (nSleepTime);' 'Sleep (RESTART_DELAY);' 'No response from server' 'ARP_LIFETIME_HZ' 'm_nTicksLastCleanup >= 60'; do
  copy "$T/b449"; copy "$T/o449"
  for f in $FILES449; do grep -vF "$pat" "$SRC/$f" > "$T/b449/$f"; done
  sh "$ROOT/tools/circle_wlan_patch.sh" "$T/b449" "$T/o449" 2>/dev/null && ng "行がなくても成功した: $pat" || ok "行がないと失敗する: $pat"
  rm -rf "$T/b449" "$T/o449"
done
for f in $FILES; do
  copy "$T/bad"
  grep -vE 'FormatV|^int print |print \("%s|FrameReceived \(pBlock|joindone, ctl\)|dmawait \(unsigned|GetStatus \(void|dmawait\(Dma|assert \(alg|boolean Initialize|m_Bcm54213.Initialize|^void CMACBDevice::macb_halt|FRESULT Result = f_open \(&c->file' "$SRC/$f" > "$T/bad/$f"
  copy "$T/o2"
  sh "$ROOT/tools/circle_wlan_patch.sh" "$T/bad" "$T/o2" 2>/dev/null && ng "行がなくても成功した: $f" || ok "行がないと失敗する: $f"
done
exit $fail
