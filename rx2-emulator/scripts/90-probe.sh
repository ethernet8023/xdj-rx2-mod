#!/usr/bin/env bash
# 90-probe.sh — one debug cycle: rebuild shims, run rbp under strace, report where
# it reaches / crashes. Throwaway diagnostic (not part of the normal run path).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SR="$HERE/build/sysroot"
[ -d "$SR" ] || { echo "no sysroot"; exit 1; }
# shellcheck disable=SC1091
. "$SR/.rx2-emu-env"; : "${RX2_FB_BPP:=32}"

QEMU="$(command -v qemu-arm-static)"
mkdir -p "$SR/usr/bin"; cp -f "$QEMU" "$SR/usr/bin/qemu-arm-static"
for n in rx2-control subucom_spi1.0 subucom_spi2.0 tsc2007_2-0048; do
  rm -f "$SR/dev/$n"; mkfifo -m 666 "$SR/dev/$n" 2>/dev/null || true
done
head -c $((RX2_FB_W*RX2_FB_H*(RX2_FB_BPP/8))) /dev/zero > "$SR/dev/fb0"
ls -l "$SR/dev/zero" 2>/dev/null || { echo "[probe] no /dev/zero in sysroot — creating"; mknod -m 666 "$SR/dev/zero" c 1 5; }

echo "### rebuild shims ###"
make -s -C "$HERE/shims" clean >/dev/null 2>&1 || true
make -s -C "$HERE/shims" || { echo "[probe] shim build FAILED"; exit 1; }
cp -f "$HERE/shims/"*.so "$SR/lib/"

echo "### patch rbp (neutralise no-hardware subsystems) ###"
python3 "$HERE/scripts/15-patch-rbp.sh" "$SR/root/pdj/rbp"

echo "### run rbp (chroot+qemu -strace + segtrace, 20s) ###"
timeout 20 chroot "$SR" /usr/bin/qemu-arm-static -strace \
    -E LD_PRELOAD=/lib/fbshim.so:/lib/control-shim.so:/lib/segtrace.so \
    -E RX2_FB_W="$RX2_FB_W" -E RX2_FB_H="$RX2_FB_H" -E RX2_FB_BPP="$RX2_FB_BPP" \
    /root/pdj/rbp >/tmp/out.log 2>/tmp/tr.log
rc=$?
echo "rbp rc=$rc"
echo "=== syscalls returning errno=5 (EIO = the -5 porting error?) ==="
grep -a 'errno=5 ' /tmp/tr.log 2>/dev/null | sed -E 's/^[0-9]+ //; s/\(.*/(.../' | sort | uniq -c | sort -rn | head -15
echo "=== top failing syscalls (any errno) ==="
grep -aE 'errno=[0-9]+' /tmp/tr.log 2>/dev/null | sed -E 's/^[0-9]+ //; s/\(.*errno=/ ... errno=/' | sort | uniq -c | sort -rn | head -20
echo "=== ioctls on gpiodrv/spi/fb (device chatter) ==="
grep -aE 'ioctl\(' /tmp/tr.log 2>/dev/null | sed -E 's/^[0-9]+ //' | sort | uniq -c | sort -rn | head -15
echo "=== rbp stdout/stderr (filtered) ==="
cat /tmp/out.log 2>/dev/null | tr -d '\000' | grep -a "fbshim\|MemoryMap\|rtc\|g2d\|G2D\|galcore\|GAL\|directfb\|DirectFB\|Fatal\|error\|Error\|assert\|abort\|fail\|init\|Init" | head -40
echo "=== SEGTRACE (crash PC + backtrace addresses) ==="
cat /tmp/tr.log /tmp/out.log 2>/dev/null | tr -d '\000' | grep -aA2 "SEGTRACE" | head -20
echo "=== SEGTRACE_ADDRS ==="   # machine-readable line for host-side resolver
{ grep -ah "^PC=\|^BT:\|fault_addr" /tmp/tr.log /tmp/out.log 2>/dev/null | tr -d '\000'; } | tr ' ' '\n' | grep -aoE '0x[0-9a-f]{8}' | tr '\n' ' '
echo ""
echo "=== framebuffer drawn? ==="
python3 - "$SR/dev/fb0" <<'PY'
import sys
d=open(sys.argv[1],'rb').read()
print(sum(1 for b in d if b), "/", len(d), "non-zero bytes")
PY
cp -f "$SR/dev/fb0" "$HERE/build/screen_snapshot.png.raw" 2>/dev/null || true
