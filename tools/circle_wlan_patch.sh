#!/bin/sh
# Circle の WLAN (addon/wlan、hostap) と CNetDeviceLayer を pix68k 用に書き換える (#407)。
#   使い方: tools/circle_wlan_patch.sh <元の circle> <書き換える circle の写し>
# ベアメタル版のビルド (tools/build_baremetal.sh) が、PIX68K_WIFI=1 のときだけ使う。書き換える行が見つからなければ失敗する。
#   1. ログに SSID、パスワード、鍵を出さない: wpa_supplicant (os_circle.cpp の vprintf()) は、書式の最初の値 (%) より前だけを
#      「 (...)」を付けて出し (値から始まる行は出さない。#425)、
#      バイト列の表示 (os_hexdump()) は何もしない。元のままだと、設定ファイルの読めない行を内容ごとログに出し、SSID も出す。
#      Plan 9 のドライバ (p9util.cpp の print()) は、書式が "ether4330:" か "emmc" で始まるものだけを出す。元のままだと、失敗した
#      命令 (鍵や SSID を含む) と、受け取ったパケットの中身を出す。バイト列を出す hexdump() も何もしない。失敗の理由
#      (error()。引数は決まった文字列と、ファームウェアのファイル名だけ) は "ether4330:" を付けて出す。
#   2. Wi-Fi を使うときは Ethernet (Pi 4 の GENET、Pi 5 の MACB (#436)) を初期化しない (誰も受信しないので)。MACB は送受信を止める (LAN から起動すると、起動用 ROM が使ったままの状態で残る。待つのは 100 ms まで)。つながらず、有線のリンクがあれば、UseEthernetIfUp() で切り替える。
#   3. 電波やチップから届くもので止まらない、はみ出さないようにする: 待ちに時間切れを付け (join は 15 秒、命令は 5 秒、チップと SDIO の
#      レジスタは約 1 秒、DMA は 2 秒。Pi 5 は DMA を使わず、Circle の元からある tsleep() の 1 秒と 3 秒が期限)、SDIO の
#      失敗を assert にせず、大きすぎるフレームと長さの合わない走査結果を捨て、対応しない暗号の鍵 (PMF など) は断る。
#   4. Zero 2 W (#425) の 43436S は、3B の BCM43438 と同じ chipid 43430 rev 1 を返す。元のままだと 3B のファームウェア
#      (brcmfmac43430-sdio.*) を読むので、機種が Zero 2 W なら Raspberry Pi OS と同じ brcmfmac43436s-sdio.bin / .txt を読む
#      (.clm_blob はない)。43436P (rev 2) は元の表のまま brcmfmac43436-sdio.* を読む。読んだファイルの名前をログに出す。
#   5. Pi 5 (#436) も、Pi 4 と同じ名前 brcmfmac43455-sdio.* を読む。元は brcmfmac43455-sdio.raspberrypi,5-model-b.* で、
#      Circle の addon/wlan/firmware の make が取る中身は Pi 4 のものと同じ。
#   6. ファームウェアのファイル (p9chan.cpp の namec()) が渡したディレクトリ (/pix68k/wifi/) になければ、その 1 つ上 (/pix68k/) から
#      読む (#451。HTTP の PUT はもとは /pix68k の直下にしか置けなかったので)。ファイルごとに探し、読んだファイルの場所をログに出す。
set -eu
export LC_ALL=C # emmc.c は UTF-8 でない字を含む
[ $# -eq 2 ] || { echo "usage: $0 <circle> <copy>" >&2; exit 2; }
die() { echo "$1: the lines to patch were not found" >&2; exit 1; }
F=addon/wlan/hostap/src/utils/os_circle.cpp
awk '
  $0 == "int vprintf (const char *format, va_list ap)" { on = 1 }
  on && $0 == "\tMsg.FormatV (format, ap);" {
    print "\t// pix68k (#407, #425): never log the values (SSID, password). Keep the text before the first value"
    print "\tconst char *pValue = strchr (format, \x27%\x27);"
    print "\tif (pValue == 0)"
    print "\t{"
    print "\t\tMsg = format;"
    print "\t}"
    print "\telse"
    print "\t{"
    print "\t\tchar Text[200];"
    print "\t\tsize_t nLen = pValue - format;"
    print "\t\tif (nLen > sizeof Text - 8)"
    print "\t\t{"
    print "\t\t\tnLen = sizeof Text - 8;"
    print "\t\t}"
    print "\t\tmemcpy (Text, format, nLen);"
    print "\t\twhile (nLen > 0 && strchr (\" \x27\\\"=:([\", Text[nLen-1]) != 0)"
    print "\t\t{"
    print "\t\t\tnLen--;"
    print "\t\t}"
    print "\t\tstrcpy (Text + nLen, nLen > 0 ? \" (...)\" : \"\");\t// a line with only values is not logged"
    print "\t\tMsg = Text;"
    print "\t}"
    n++; next
  }
  on && $0 == "}" { on = 0 }
  $0 == "\tdebug_hexdump (p, len, title);" { print "\t// pix68k (#407): never log the bytes"; m++; next }
  { print }
  END { if (n != 1 || m != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/p9util.cpp
awk '
  $0 == "\tdebug_hexdump (p, len, from);" { print "\t// pix68k (#407): never log the bytes"; m++; next }
  { print }
  $0 == "int print (const char *fmt, ...)" { on = 1 }
  on && $0 == "{" {
    print "\t// pix68k (#407): the other messages may show keys, the SSID or received packets"
    print "\tif (strncmp (fmt, \"ether4330:\", 10) != 0 && strncmp (fmt, \"emmc\", 4) != 0)"
    print "\t{"
    print "\t\treturn 0;"
    print "\t}"
    print ""
    on = 0; n++
  }
  END { if (n != 1 || m != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/p9error.cpp
awk '
  $0 == "\tprint (\"%s\\n\", str);" { print "\tprint (\"ether4330: %s\\n\", str);\t// pix68k (#407): always a fixed string"; n++; next }
  { print }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/p9chan.cpp
awk '
  $0 == "#include <assert.h>" { print; print "#include <circle/util.h>\t// pix68k (#451)"; a++; next }
  $0 == "\tFRESULT Result = f_open (&c->file, Path, FA_READ | FA_OPEN_EXISTING);" {
    print
    print "\t// pix68k (#451): if the file is not in the directory (/pix68k/wifi/), look in the one above it (/pix68k/)"
    print "\tif (Result == FR_NO_FILE || Result == FR_NO_PATH)"
    print "\t{"
    print "\t\tchar Parent[200];"
    print "\t\tsize_t nLen = strlen (*s_pPath);"
    print "\t\tif (nLen >= 2 && nLen < sizeof Parent && ((const char *) *s_pPath)[nLen-1] == \x27/\x27)"
    print "\t\t{"
    print "\t\t\tmemcpy (Parent, (const char *) *s_pPath, nLen - 1);"
    print "\t\t\tParent[nLen-1] = \x27\\0\x27;"
    print "\t\t\tsize_t nSlash = nLen - 1;"
    print "\t\t\twhile (nSlash > 0 && Parent[nSlash-1] != \x27/\x27)"
    print "\t\t\t{"
    print "\t\t\t\tnSlash--;"
    print "\t\t\t}"
    print "\t\t\tif (nSlash > 0)"
    print "\t\t\t{"
    print "\t\t\t\tParent[nSlash] = \x27\\0\x27;"
    print "\t\t\t\tPath.Format (\"%s%s\", Parent, name);"
    print "\t\t\t\tResult = f_open (&c->file, Path, FA_READ | FA_OPEN_EXISTING);"
    print "\t\t\t}"
    print "\t\t}"
    print "\t}"
    n++; next
  }
  $0 == "\tc->open = 1;" { print "\tprint (\"ether4330: read %s\\n\", (const char *) Path);\t// pix68k (#451)"; m++ }
  { print }
  END { if (a != 1 || n != 1 || m != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/bcm4343.cpp
awk '
  $0 == "\tCBcm4343Device::FrameReceived (pBlock->rp, BLEN (pBlock));" {
    print "\t// pix68k (#407): the queue and CNetDeviceLayer assert on these"
    print "\tif (BLEN (pBlock) > 0 && BLEN (pBlock) < FRAME_BUFFER_SIZE)"
    print "\t{"
    print "\t" $0
    print "\t}"
    n++; next
  }
  $0 == "\tCBcm4343Device::ScanResultReceived (pBuffer, (unsigned) nLength);" {
    print "\tif (nLength > 0 && nLength <= FRAME_BUFFER_SIZE)\t// pix68k (#407)"
    print "\t{"
    print "\t" $0
    print "\t}"
    m++; next
  }
  { print }
  END { if (n != 1 || m != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/ether4330.c
awk '
  /^[a-z0-9]+\(/ { fn = $0; sub(/\(.*/, "", fn) }
  fn == "waitjoin" && $0 == "\tsleep(&ctl->joinr, joindone, ctl);" {
    print "\ttsleep(&ctl->joinr, joindone, ctl, 15000);\t/* pix68k (#407): was without a timeout */"
    print "\tif(ctl->joinstatus == 0)"
    print "\t\tprint(\"ether4330: join timed out\\n\");"
    a++; next
  }
  fn == "wljoin" && /^\twlsetvar\(ctl, "join", params/ { print "\tctl->joinstatus = 0;\t/* pix68k (#407): drop the status of an older join */"; b++ }
  fn == "wlreadpkt" && $0 == "\tint len, lenck;" { print "\tstatic int fails;" }
  (fn == "wlcmd" || fn == "wlreadpkt") && $0 == "\tBlock *b;" { print "\tBlock *volatile b;\t/* pix68k (#407): changed after waserror() */"; c++; next }
  fn == "wlcmd" && $0 == "\tint len, tlen;" { print; print "\tvolatile int pkt = 0;"; d++; next }
  fn == "wlcmd" && $0 == "\tif(waserror()){" { print; print "\t\tif(pkt)"; print "\t\t\tqunlock(&ctl->pktlock);"; e++; next }
  fn == "wlcmd" && $0 == "\tqlock(&ctl->pktlock);" { print; print "\tpkt = 1;"; g++; next }
  fn == "wlcmd" && $0 == "\tqunlock(&ctl->pktlock);" { print "\tpkt = 0;"; print; h++; next }
  fn == "wlcmd" && $0 == "\tsleep(&ctl->cmdr, cmddone, ctl);" { print "\ttsleep(&ctl->cmdr, cmddone, ctl, 5000);"; i++; next }
  fn == "wlcmd" && $0 == "\tassert(b != nil);" {
    print "\tif(b == nil){"
    print "\t\tctl->reqid++;\t/* ignore a late answer */"
    print "\t\tprint(\"ether4330: cmd %d timed out\\n\", op);"
    print "\t\terror(\"wlcmd timeout\");"
    print "\t}"
    j++; next
  }
  $0 == "\t\t\tif((q->id[0] | q->id[1]<<8) != ctl->reqid)" {	# reqid is a short: no match after 32767
    print "\t\t\tif((short)(q->id[0] | q->id[1]<<8) != ctl->reqid)"; m++; next
  }
  held == "" && $0 == "static void" { held = $0; next }
  held != "" {
    if ($0 == "sbdisable(ulong regs, int pre, int ioctl)") {
      print "/* pix68k (#407): waits for the chip must end, or the Ethernet is never used */"
      print "static void"
      print "waitcheck(int *n)"
      print "{"
      print "\tif(++*n > 20000){"
      print "\t\tprint(\"ether4330: register wait timed out\\n\");"
      print "\t\terror(Eio);"
      print "\t}"
      print "\tmicrodelay(10);"
      print "}"
      print "#define WAITWHILE(cond)\tdo{ int wn = 0; while(cond) waitcheck(&wn); }while(0)"
      print ""
      w++
    }
    if ($0 == "txstart(Ether *edev)") {	# pix68k (#796)
      print "/* pix68k (#796): count what waits to be sent, for the log (src/platform/wifi_wpa.h) */"
      print "#include \"hostap/wpa_supplicant/pix68k_wifi_wpa.h\""
      print "static Ether *txedev;"
      print "static struct pix68k_wlan_tx txno;"
      print "static int txstopped;"
      print "static uint txsince;"
      print ""
      print "static void"
      print "txqueued(Ether *edev)"
      print "{"
      print "\tuint n = qlen(edev->oq);"
      print "\tif(n > txno.max_queued)"
      print "\t\ttxno.max_queued = n;"
      print "}"
      print ""
      print "static uint"
      print "txstallms(void)"
      print "{"
      print "\treturn (m->ticks - txsince) * (1000/HZ);"
      print "}"
      print ""
      print "static void"
      print "txstalled(Ether *edev, unsigned *count)"
      print "{"
      print "\tif(qlen(edev->oq) == 0)"
      print "\t\treturn;"
      print "\t(*count)++;"
      print "\tif(!txstopped){"
      print "\t\ttxstopped = 1;"
      print "\t\ttxsince = m->ticks;"
      print "\t}"
      print "}"
      print ""
      print "static void"
      print "txpassed(void)"
      print "{"
      print "\ttxno.sent++;"
      print "\tif(txstopped && txstallms() > txno.max_stall)"
      print "\t\ttxno.max_stall = txstallms();"
      print "\ttxstopped = 0;"
      print "}"
      print ""
      print "void"
      print "pix68k_wlan_tx_take(struct pix68k_wlan_tx *t)"
      print "{"
      print "\tCtlr *ctl = txedev != nil ? txedev->ctlr : nil;"
      print "\t*t = txno;"
      print "\tmemset(&txno, 0, sizeof txno);"
      print "\tif(ctl == nil || txedev->oq == nil)"
      print "\t\treturn;"
      print "\tif(txstopped && txstallms() > t->max_stall)"
      print "\t\tt->max_stall = txstallms();"
      print "\tt->queued = qlen(txedev->oq);"
      print "\tt->credit = (uchar)(ctl->txwindow - ctl->txseq);"
      print "\tt->stopped = (ctl->fcmask & 1<<2) != 0;"
      print "}"
      print ""
      t1++
    }
    print held; held = ""
  }
  wait != "" {
    if ($0 !~ /^\t+(;|microdelay\(10\);)$/) { bad = 1; exit 1 }
    sub(/while/, "WAITWHILE", wait); print wait ";"; wait = ""; x++; next
  }
  /^\t+while\(+cfgr\(/ { wait = $0; next }
  fn == "sbdisable" && /^\twhile\(/ { wait = $0; next }
  fn == "sbreset" && /^\twhile\(/ { print "\tint wn = 0;"; print; print "\t\twaitcheck(&wn);"; x++; next }
  fn == "txstart" && $0 == "\t\t\tcfgw(Framectl, Wfhalt);" { print "\t\t\tif(!waserror()){\t/* or pktlock stays locked */"; print; y++; next }
  fn == "txstart" && $0 == "\t\t\tqunlock(&ctl->pktlock);" { print "\t\t\tpoperror();"; print "\t\t\t}"; y++ }
  fn == "rproc" && $0 == "\t\t\tif(BLEN(b) < sizeof(Sdpcm) + sizeof(Cmd))" {
    print "\t\t\tif(p->doffset < sizeof(Sdpcm) || BLEN(b) < (int)(p->doffset + sizeof(Cmd)))"; z++; next
  }
  fn == "rproc" && $0 == "\t\t\tq = (Cmd*)(b->rp + sizeof(*p));" { print "\t\t\tq = (Cmd*)(b->rp + p->doffset);"; z++; next }
  fn == "wlcmd" && $0 == "\tif(!write)" {	# a string ("ver") may be shorter than the buffer, a number or an address not
    print "\tif(!write){"
    print "\t\tint n = BLEN(b) - (int)(p->doffset + sizeof(Cmd));"
    print "\t\tn = MIN(n, rlen);"
    print "\t\tif(n < rlen && rlen <= Eaddrlen){"
    print "\t\t\tprint(\"ether4330: cmd %d short answer\\n\", op);"
    print "\t\t\terror(\"wlcmd short answer\");"
    print "\t\t}"
    print "\t\tmemset(res, 0, rlen);"
    print "\t\tmemmove(res, q + 1, n);"
    print "\t}"
    z++; next
  }
  fn == "wlcmd" && $0 == "\t\tmemmove(res, q + 1, rlen);" { z++; next }
  /"brcmfmac43455-sdio\.raspberrypi,5-model-b\.(bin|txt|clm_blob)"/ {	# Pi 5 (#436): the same files and names as the Pi 4
    sub(/\.raspberrypi,5-model-b/, ""); p5++
  }
  fn == "fwload" && $0 == "\tuint i, n;" { print; print "\tchar *fwfile, *cfgfile;"; q++; next }
  fn == "fwload" && $0 == "\tctl->regufile = firmware[i].regufile;" {
    print
    print "\tfwfile = firmware[i].fwfile;"
    print "\tcfgfile = firmware[i].cfgfile;"
    print "#if RASPPI <= 3\t/* the Zero 2 W only runs the Pi 3 kernel; the Pi 5 has no iszero2w() (#436) */"
    print "\t/* pix68k (#425): the 43436S of the Zero 2 W is 43430 rev 1, like the 3B */"
    print "\tif(ctl->chipid == 43430 && ctl->chiprev == 1 && iszero2w()){"
    print "\t\tfwfile = \"brcmfmac43436s-sdio.bin\";"
    print "\t\tcfgfile = \"brcmfmac43436s-sdio.txt\";"
    print "\t\tctl->regufile = nil;"
    print "\t}"
    print "#endif"
    print "\tprint(\"ether4330: firmware %s\\n\", fwfile);"
    q++; next
  }
  fn == "fwload" && $0 == "\tupload(ctl, firmware[i].fwfile, 0);" { print "\tupload(ctl, fwfile, 0);"; q++; next }
  fn == "fwload" && $0 == "\tn = upload(ctl, firmware[i].cfgfile, 1);" { print "\tn = upload(ctl, cfgfile, 1);"; q++; next }
  fn == "wlreadpkt" && $0 == "\tqlock(&ctl->pktlock);" {
    print
    print "\tif(waserror()){\t/* pix68k (#407): the reader has no other handler (assert) */"
    print "\t\tqunlock(&ctl->pktlock);"
    print "\t\tfreeb(b);"
    print "\t\ttsleep(&up->sleep, return0, 0, ++fails < 10 ? 1000 : 60000);"
    print "\t\treturn nil;"
    print "\t}"
    k++; next
  }
  fn == "txstart" && $0 == "\tctl = edev->ctlr;" { print; print "\ttxqueued(edev);\t/* pix68k (#796) */"; t1++; next }
  fn == "txstart" && /^\t\t\t\/\/print\("[fx]"\);$/ {
    print "\t\t\ttxstalled(edev, " (index($0, "\"f\"") ? "&txno.no_credit" : "&txno.flow_off") ");\t/* pix68k (#796) */"; t1++; next
  }
  fn == "txstart" && $0 == "\t\tctl->txseq++;" { print; print "\t\ttxpassed();\t/* pix68k (#796) */"; t1++; next }
  fn == "etherbcmpnp" && $0 == "\tedev->arg = edev;" { print; print "\ttxedev = edev;\t/* pix68k (#796) */"; t1++; next }
  fn == "wlreadpkt" && $0 == "\tqunlock(&ctl->pktlock);" { print "\tpoperror();"; print "\tfails = 0;"; l++ }
  { print }
  END { if (a != 1 || b != 1 || c != 2 || d != 1 || e != 1 || g != 1 || h != 1 || i != 1 || j != 1 || k != 1 || l != 1 || m != 1 || w != 1 || x != 8 || y != 2 || z != 4 || q != 4 || p5 != 3 || t1 != 6 || bad) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/emmc.c
awk '
  $0 == "static Ctlr emmc;" {
    print; print ""
    print "/* pix68k (#407): was a wait without an end */"
    print "static void"
    print "waitclear(int reg, u32int mask)"
    print "{"
    print "\tvolatile u32int *r = (u32int*)EMMCREGS;"
    print "\tint i;"
    print ""
    print "\tfor(i = 0; r[reg] & mask; i++){"
    print "\t\tif(i == 100000){"
    print "\t\t\tprint(\"emmc: bits %x of register %x stay set\\n\", mask, reg<<2);"
    print "\t\t\terror(Eio);"
    print "\t\t}"
    print "\t\tmicrodelay(10);"
    print "\t}"
    print "}"
    n++; next
  }
  wait != "" {
    if ($0 !~ /^\t+;$/) { bad = 1; exit 1 }
    sub(/while *\(r\[/, "waitclear(", wait); sub(/\] *& */, ", ", wait); print wait ";"; wait = ""; k++; next
  }
  /^\t+while *\(r\[[A-Za-z0-9]+\] *& *[A-Za-z]+\)$/ { wait = $0; next }
  $0 == "\tif(dmawait(DmaChanEmmc) < 0)" {
    print "\t/* pix68k (#407): the DMA never ends, if the card does not transfer */"
    print "\tulong start = m->ticks;"
    print "\twhile(((i = r[Interrupt]) & (Datadone|Err)) == 0)"
    print "\t\tif(m->ticks-start > 2*HZ)"
    print "\t\t\tbreak;"
    print "\tif((i & (Datadone|Err)) != Datadone){"
    print "\t\tprint(\"emmcio: %d no transfer intr %x stat %x\\n\", write, i, r[Status]);"
    print "\t\tdmareset();"
    print "\t\tWR(Interrupt, i & ~Cardintr);"
    print "\t\terror(Eio);"
    print "\t}"
    d++
  }
  { print }
  END { if (n != 1 || k != 6 || d != 1 || bad) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/p9arch.h
awk '
  { print }
  $0 == "int dmawait (unsigned chan);" { print "void dmareset (void);\t// pix68k (#407)"; print "int iszero2w (void);\t// pix68k (#425)"; n++ }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=include/circle/dmachannel.h
awk '
  { print }
  $0 == "\tboolean GetStatus (void);" { print "\n\tunsigned GetChannel (void) const { return m_nChannel; }\t// pix68k (#407)"; n++ }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/p9arch.cpp
awk '
  $0 == "\tif (!s_pDMA->Wait ())" {
    print "\t// pix68k (#407): CDMAChannel::Wait() has no time limit. CS of the channel, bit 0 is ACTIVE"
    print "\tunsigned nStart = CTimer::GetClockTicks ();"
    print "\twhile (read32 (ARM_DMA_BASE + s_pDMA->GetChannel () * 0x100) & 1)"
    print "\t{"
    print "\t\tif (CTimer::GetClockTicks () - nStart > CLOCKHZ)"
    print "\t\t{"
    print "\t\t\tdmareset ();"
    print ""
    print "\t\t\treturn -1;"
    print "\t\t}"
    print "\t}"
    print ""
    m++
  }
  $0 == "int dmawait (unsigned chan)" {
    print "// pix68k (#425): fwload() chooses the firmware of the 43436S by this"
    print "int iszero2w (void)"
    print "{"
    print "\treturn CMachineInfo::Get ()->GetMachineModel () == MachineModelZero2W;"
    print "}"
    print ""
    print "// pix68k (#407): stop a transfer that does not end (both the destructor and the constructor reset the channel)"
    print "void dmareset (void)"
    print "{"
    print "\tdelete s_pDMA;"
    print "\ts_pDMA = new CDMAChannel (DMA_CHANNEL_NORMAL);"
    print "\tassert (s_pDMA != 0);"
    print "}"
    print ""
    n++
  }
  { print }
  END { if (n != 1 || m != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=addon/wlan/hostap/src/drivers/driver_circle.cpp
awk '
  function refuse(c) { print "\tif (" c ")\t// pix68k (#407)"; print "\t{"; print "\t\treturn -1;"; print "\t}"; n++ }
  $0 == "#include <assert.h>" { print "#include <stddef.h>" }
  $0 == "\tu8 key_tkip[32];" {
    refuse("!(   (alg == WPA_ALG_TKIP && key_len == 32)\n\t      || (alg == WPA_ALG_CCMP && key_len == 16)) || addr == 0 || seq == 0")
  }
  $0 == "\tassert (alg == WPA_ALG_TKIP || alg == WPA_ALG_CCMP);" { n++; next }
  $0 == "\tassert (key_len > 0);" { n++; next }
  $0 == "\tassert (seq_len > 1);" { refuse("seq_len < 2 || seq_len > 8"); next }
  $0 == "\t\tassert (key_idx == 0);" { print "\t\tif (key_idx != 0) return -1;\t// pix68k (#407)"; n++; next }
  $0 == "\t\tassert (key_idx <= 3);" { print "\t\tif (key_idx < 0 || key_idx > 3) return -1;\t// pix68k (#407)"; n++; next }
  $0 == "\tassert (params->extra_ies == 0);" || $0 == "\tassert (params->extra_ies_len == 0);" { n++; next }	# not sent
  $0 == "\t\t\tassert (params->ssids[i].ssid_len <= 32);" { print "\t\t\tif (params->ssids[i].ssid_len > 32) return -1;\t// pix68k (#407)"; n++; next }
  $0 == "\tassert (params->ssid_len < sizeof ssid);" { refuse("params->ssid_len >= sizeof ssid"); next }
  $0 == "\t\t// TODO: validate escan result data" {
    print "\t\t// pix68k (#407): validate the lengths of escan result data"
    print "\t\tif (len < offsetof (brcmf_escan_result_le, bss_info_le))"
    print "\t\t{"
    print "\t\t\tcontinue;"
    print "\t\t}"
    print "\t\tunsigned left = len - offsetof (brcmf_escan_result_le, bss_info_le);"
    n++; next
  }
  $0 == "\t\tfor (unsigned i = 0; i < scan_res->bss_count; i++)" {
    print "\t\tbrcmf_bss_info_le *next = bss;"
    print "\t\tfor (unsigned i = 0; i < scan_res->bss_count && results->num < MAX_SCAN_RESULTS; i++, bss = next)"; n++; next
  }
  $0 == "\t\t\tassert (bss->version == BRCMF_BSS_INFO_VERSION);" {
    print "\t\t\tif (   left < sizeof *bss"
    print "\t\t\t    || bss->version != BRCMF_BSS_INFO_VERSION"
    print "\t\t\t    || bss->length < sizeof *bss || bss->length > left"
    print "\t\t\t    || bss->ie_length > bss->length"
    print "\t\t\t    || bss->ie_offset > bss->length - bss->ie_length)"
    print "\t\t\t{"
    print "\t\t\t\tbreak;"
    print "\t\t\t}"
    print "\t\t\tleft -= bss->length;"
    print "\t\t\tnext = (brcmf_bss_info_le *) ((u8 *) bss + bss->length);"
    n++; next
  }
  $0 == "\t\t\tbss = (brcmf_bss_info_le *) ((u8 *) bss + bss->length);" { n++; next }
  { print }
  END { if (n != 14) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=include/circle/net/netdevlayer.h
awk '
  { print }
  $0 == "\tboolean Initialize (boolean bWaitForActivate);" { print "\n\tboolean UseEthernetIfUp (void);\t// pix68k (#407)"; n++ }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=include/circle/macb.h
awk '
  { print }
  $0 == "\tboolean Initialize (void);" { print "\n\tvoid Halt (void);\t// pix68k (#436): stop it without using it"; n++ }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=lib/macb.cpp
awk '
  $0 == "void CMACBDevice::macb_halt (void)" {
    print "// pix68k (#436): macb_halt() with a time limit (100 ms). The Wi-Fi must start, even if the transmitter"
    print "// that the boot ROM left running does not stop"
    print "void CMACBDevice::Halt (void)"
    print "{"
    print "\tmacb_writel(NCR, macb_readl(NCR) | MACB_BIT(THALT));"
    print "\tfor (unsigned i = 0; i < 10000 && (macb_readl(TSR) & MACB_BIT(TGO)); i++)"
    print "\t{"
    print "\t\tCTimer::SimpleusDelay (10);"
    print "\t}"
    print ""
    print "\t/* Disable TX and RX, and clear statistics (also after the time limit) */"
    print "\tmacb_writel(NCR, MACB_BIT(CLRSTAT));"
    print "}"
    print ""
    n++
  }
  { print }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=lib/net/netdevlayer.cpp
awk '
  $0 == "\tif (!m_Bcm54213.Initialize ())" { print "\tif (m_DeviceType != NetDeviceTypeWLAN && !m_Bcm54213.Initialize ())"; n++; next }
  $0 == "\tif (!m_MACB.Initialize ())" {	# Pi 5 (#436)
    print "\tif (m_DeviceType == NetDeviceTypeWLAN)"
    print "\t{"
    print "\t\tm_MACB.Halt ();\t// pix68k (#436): the boot ROM may have left it running (network boot)"
    print "\t}"
    print "\telse if (!m_MACB.Initialize ())"
    n++; next
  }
  { print }
  END {
    if (n != 2) exit 1
    print ""
    print "// pix68k (#407): give up the WLAN, if the Ethernet link is up"
    print "boolean CNetDeviceLayer::UseEthernetIfUp (void)"
    print "{"
    print "#if RASPPI == 4"
    print "\tstatic boolean bInitialized = FALSE;"
    print "\tif (!bInitialized && !m_Bcm54213.Initialize ())"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print "\tbInitialized = TRUE;"
    print "#elif RASPPI >= 5\t// pix68k (#436)"
    print "\tstatic boolean bInitialized = FALSE;"
    print "\tif (!bInitialized && !m_MACB.Initialize ())"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print "\tbInitialized = TRUE;"
    print "#endif"
    print "\tCNetDevice *pDevice = CNetDevice::GetNetDevice (NetDeviceTypeEthernet);"
    print "\tif (pDevice == 0)"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print "\tpDevice->UpdatePHY ();"
    print "\tif (!pDevice->IsLinkUp ())"
    print "\t{"
    print "\t\treturn FALSE;"
    print "\t}"
    print "\tm_DeviceType = NetDeviceTypeEthernet;"
    print "\tm_pDevice = pDevice;"
    print "\tnew CPHYTask (m_pDevice);"
    print "\treturn TRUE;"
    print "}"
  }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
# 6. 設定メニューから Wi-Fi を設定する (#449): wpa_supplicant に頼みごとの口 (tools/circle_wlan/pix68k_wpa.cpp、
#    src/platform/wifi_wpa.h) を足す。設定の読み直し、走査、状態と走査の結果の写しを、wpa_supplicant のタスクの中で行う。
#    DHCP の口は、pix68k_dhcp_restart が 1 になったらアドレスを捨てて取り直す (別の網につなぎ直したとき)。
#    元は、アドレスを得たあとは更新の時刻まで 10 秒ごとにしか起きないので、0.1 秒ごとに旗を見る。更新 (RenewOrRebind) の
#    失敗のあとの眠り (60 秒以上)、応答待ち (SendAndReceive)、最初に取れなかったときの 60 秒の待ちも、旗が立てばやめる。
#    ARP の口 (lib/net/arphandler.cpp) は、pix68k_arp_flush が 1 になったら覚えている MAC アドレスを捨てる (前の網の
#    ゲートウェイの MAC に送り続けないように)。
HERE=$(cd "$(dirname "$0")" && pwd)
D=addon/wlan/hostap/wpa_supplicant
cp "$HERE/circle_wlan/pix68k_wpa.cpp" "$2/$D/pix68k_wpa.cpp"
cp "$HERE/../src/platform/wifi_wpa.h" "$2/$D/pix68k_wifi_wpa.h"
F=$D/Makefile.circle
awk '
  { print }
  $0 == "\t  main_circle.o \\" { print "\t  pix68k_wpa.o \\"; n++ }
  END { if (n != 1) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=$D/main_circle.cpp
awk '
  $0 == "static struct wpa_global *global = NULL;" { print "#include \"pix68k_wifi_wpa.h\"\t// pix68k (#449)"; print ""; n++ }
  $0 == "\t\texitcode = wpa_supplicant_run(global);" {
    print "\t{"
    print "\t\tpix68k_wpa_attach(global);\t// pix68k (#449)"
    print $0
    print "\t}"
    n++; next
  }
  $0 == "\twpa_supplicant_deinit(global);" { print "\tpix68k_wpa_attach(0);\t// pix68k (#449)"; n++ }
  { print }
  END { if (n != 3) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=lib/net/dhcpclient.cpp
awk '
  $0 == "\t\t\tCScheduler::Get ()->Sleep (10);" {
    print "\t\t\t// pix68k (#449): wake up every 0.1 s to see pix68k_dhcp_restart"
    print "\t\t\tfor (unsigned i = 0; i < 100 && !pix68k_dhcp_restart; i++)"
    print "\t\t\t{"
    print "\t\t\t\tCScheduler::Get ()->MsSleep (100);"
    print "\t\t\t}"
    print "\t\t\tif (pix68k_dhcp_restart)"
    print "\t\t\t{"
    print "\t\t\t\tCLogger::Get ()->Write (FromDHCPClient, LogNotice, \"Restarting (network changed)\");"
    print "\t\t\t\tHaltNetwork ();"
    print "\t\t\t\tgoto InitState;"
    print "\t\t\t}"
    m++; next
  }
  $0 == "\t\tCScheduler::Get ()->Sleep (nSleepTime);" {
    print "\t\t// pix68k (#449): RenewOrRebind() also gives up when the network changed (the callers restart from InitState)"
    print "\t\tfor (unsigned i = 0; i < nSleepTime * 10 && !pix68k_dhcp_restart; i++)"
    print "\t\t{"
    print "\t\t\tCScheduler::Get ()->MsSleep (100);"
    print "\t\t}"
    print "\t\tif (pix68k_dhcp_restart)"
    print "\t\t{"
    print "\t\t\tCLogger::Get ()->Write (FromDHCPClient, LogNotice, \"Restarting (network changed)\");"
    print "\t\t\treturn DHCPStatusConfigChanged;"
    print "\t\t}"
    m++; next
  }
  $0 == "\t\twhile (CTimer::Get ()->GetTicks () - nStartTicks < s_TimeoutHZ[nTry-1])" {
    print "\t\twhile (CTimer::Get ()->GetTicks () - nStartTicks < s_TimeoutHZ[nTry-1] && !pix68k_dhcp_restart)\t// pix68k (#449)"
    m++; next
  }
  $0 == "\t\tCLogger::Get ()->Write (FromDHCPClient, LogWarning, \"No response from server. Retrying.\");" {
    print "\t\tif (pix68k_dhcp_restart)\t// pix68k (#449): the callers see a timeout, then restart from InitState"
    print "\t\t{"
    print "\t\t\treturn FALSE;"
    print "\t\t}"
    print
    m++; next
  }
  $0 == "\t\t\tCScheduler::Get ()->Sleep (RESTART_DELAY);" {
    print "\t\t\t// pix68k (#449): stop waiting when the network changed"
    print "\t\t\tfor (unsigned i = 0; i < RESTART_DELAY * 10 && !pix68k_dhcp_restart; i++)"
    print "\t\t\t{"
    print "\t\t\t\tCScheduler::Get ()->MsSleep (100);"
    print "\t\t\t}"
    m++; next
  }
  { print }
  $0 == "static const char FromDHCPClient[] = \"dhcp\";" {
    print ""
    print "extern \"C\" { volatile int pix68k_dhcp_restart = 0; }\t// pix68k (#449)"
    n++
  }
  $0 == "\tInitState:" { print "\t\tpix68k_dhcp_restart = 0;\t// pix68k (#449)"; n++ }
  END { if (n != 2 || m != 5) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
F=lib/net/arphandler.cpp
awk '
  $0 == "#define ARP_LIFETIME_HZ\t\t(600 * HZ)" {
    print
    print ""
    print "extern \"C\" { volatile int pix68k_arp_flush = 0; }\t// pix68k (#449)"
    n++; next
  }
  $0 == "\tif (nTicks - m_nTicksLastCleanup >= 60*HZ)" {
    print "\tif (pix68k_arp_flush)\t// pix68k (#449): forget the MAC addresses of the previous network"
    print "\t{"
    print "\t\tpix68k_arp_flush = 0;"
    print ""
    print "\t\tm_SpinLock.Acquire ();"
    print ""
    print "\t\tfor (unsigned nEntry = 0; nEntry < m_nEntries; nEntry++)"
    print "\t\t{"
    print "\t\t\tif (m_Entry[nEntry].State == ARPStateValid)"
    print "\t\t\t{"
    print "\t\t\t\tm_Entry[nEntry].State = ARPStateFreeSlot;"
    print "\t\t\t}"
    print "\t\t}"
    print ""
    print "\t\tm_SpinLock.Release ();"
    print "\t}"
    print ""
    n++
  }
  { print }
  END { if (n != 2) exit 1 }' "$1/$F" > "$2/$F.tmp" || die "$F"
mv "$2/$F.tmp" "$2/$F"
