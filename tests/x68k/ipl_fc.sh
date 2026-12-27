#!/bin/sh
# 内蔵 SCSI の ROM がないときに、IPL ROM が起動すること (Machine::fcRom())。
#   ipl_fc.sh <x68k_boot> <IPL ROM> <SHA-256> <disk|nodisk>
# ディスクあり、ディスクなし、SRAM の ROM 起動の番地が $FC0000 (別の機種で使った SRAM の持ち越し) の 3 通りを見る。
# IPL ROM か CGROM.DAT がないか、公開された IPL ROM と違うファイルなら 77 (SKIP)。起動ディスクは、IOCS の B_PRINT で文字を出すだけの自作
BOOT=$1 IPL=$2 SHA=$3 MODE=$4
[ -f "$IPL" ] || { echo "SKIP: no $IPL"; exit 77; }
[ "$(cmake -E sha256sum "$IPL" | cut -d' ' -f1)" = "$SHA" ] || { echo "SKIP: $IPL is not the published IPL ROM"; exit 77; }
TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TMP"' EXIT
# bra.s / moveq #$21,d0 / lea msg(pc),a1 / trap #15 / bra.s *
printf '\140\004\000\000\000\000\160\041\103\372\000\006\116\117\140\376\r\nPIXBOOT OK\r\n\000' > "$TMP/boot.xdf"
dd if=/dev/null of="$TMP/boot.xdf" bs=1 seek=1261568 2>/dev/null
STALE="--sram-set c=00 --sram-set d=fc --sram-set e=00 --sram-set f=00"
for sram in "" "$STALE"; do
  echo "== $MODE, sram: ${sram:-default}"
  if [ "$MODE" = disk ]; then
    "$BOOT" --ipl "$IPL" $sram -0 "$TMP/boot.xdf" -f 900 -o "" --expect "PIXBOOT OK" || exit $?
  else
    "$BOOT" --ipl "$IPL" $sram -f 1500 -o "" --check-no-disk || exit $?
  fi
done
# 見分けられない IPL ROM の代わりに、最後の 1 バイトだけを変えた写しで、SRAM の ROM 起動の番地を 4 通りに変えて起動する。
# 番地が $FC0000 でなければ、XVI と Compact の写しでもここは IPL ROM と同じものになる (それでも起動すること)
cp "$IPL" "$TMP/mod.DAT" && chmod u+w "$TMP/mod.DAT" || exit 1
printf '\252' | dd of="$TMP/mod.DAT" bs=1 seek=131071 conv=notrunc 2>/dev/null
cmp -s "$IPL" "$TMP/mod.DAT" && printf '\125' | dd of="$TMP/mod.DAT" bs=1 seek=131071 conv=notrunc 2>/dev/null
for sram in "" "$STALE" "--sram-set c=00 --sram-set d=bf --sram-set e=ff --sram-set f=fc" "--sram-set c=00 --sram-set d=ea --sram-set e=00 --sram-set f=20"; do
  echo "== modified copy, $MODE, sram: ${sram:-default}"
  if [ "$MODE" = disk ]; then
    "$BOOT" --ipl "$TMP/mod.DAT" $sram -0 "$TMP/boot.xdf" -f 900 -o "" --expect "PIXBOOT OK" || exit $?
  else
    "$BOOT" --ipl "$TMP/mod.DAT" $sram -f 1500 -o "" --check-no-disk || exit $?
  fi
done
# 設定を反対にすると、XVI と Compact はディスクなしで止まる (Machine::fcRom() の注釈)。設定が IPL ROM の見分けより優先されること
case "$MODE $IPL" in
nodisk*IPLROMXV.DAT | nodisk*IPLROMCO.DAT)
  echo "== no disk, internal_scsi=off"
  "$BOOT" --ipl "$IPL" --internal-scsi off -f 1500 -o "" --check-no-disk > "$TMP/off.log" 2>&1
  code=$?
  cat "$TMP/off.log"
  [ $code -eq 1 ] && grep -q "^no-disk message: NOT found" "$TMP/off.log" ||
    { echo "FAIL: internal_scsi=off should stop before the no-disk screen (exit $code)"; exit 1; }
  ;;
esac
exit 0
