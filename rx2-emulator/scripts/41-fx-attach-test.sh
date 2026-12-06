#!/usr/bin/env bash
# 41-fx-attach-test.sh — cross-compile the fx-lowband-tap hook and inject it into rbp
# under qemu, headless. Proves: (a) the detour engine works (self-test), (b) both rbp
# detours install, (c) rbp survives the patch. Audio/LED still need a real RX2.
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SR="$HERE/build/sysroot"
MOD="$HERE/mods/fx-lowband-tap"
CC=arm-linux-gnueabi-gcc
QEMU="$(command -v qemu-arm-static)"
[ -d "$SR" ] || { echo "no sysroot"; exit 1; }
. "$SR/.rx2-emu-env"; : "${RX2_FB_BPP:=32}"

echo "### cross-compile fx_lowband_hook.so (against device glibc 2.13) ###"
$CC -shared -fPIC -O2 -Wall -o "$MOD/fx_lowband_hook.so" "$MOD/fx_lowband_hook.c" \
    -nodefaultlibs -L"$SR/lib" -L"$SR/usr/lib" \
    -Wl,-rpath-link,"$SR/lib:$SR/usr/lib" -l:libc.so.6 -lgcc \
  || { echo "COMPILE FAILED"; exit 1; }
echo "built: $(ls -l "$MOD/fx_lowband_hook.so" | awk '{print $5}') bytes"
cp -f "$MOD/fx_lowband_hook.so" "$SR/lib/"

echo "### patch rbp (WLAN stub so it runs past the init crash) ###"
python3 "$HERE/scripts/15-patch-rbp.sh" "$SR/root/pdj/rbp" >/dev/null

echo "### qemu + real FIFOs + fb ###"
mkdir -p "$SR/usr/bin"; cp -f "$QEMU" "$SR/usr/bin/qemu-arm-static"
for n in rx2-control subucom_spi1.0 subucom_spi2.0 tsc2007_2-0048; do
  rm -f "$SR/dev/$n"; mkfifo -m 666 "$SR/dev/$n" 2>/dev/null || true
done
head -c $((RX2_FB_W*RX2_FB_H*(RX2_FB_BPP/8))) /dev/zero > "$SR/dev/fb0"
make -s -C "$HERE/shims" >/dev/null 2>&1 && cp -f "$HERE/shims/"*.so "$SR/lib/" || true

# JUCE SystemStats::getCpuInfo() fopen()s /proc/cpuinfo; without a /proc mount it gets
# a NULL FILE* and libc null-derefs during startup. Provide a real /proc (privileged).
mkdir -p "$SR/proc"
mountpoint -q "$SR/proc" || mount -t proc proc "$SR/proc" 2>/dev/null || true
trap 'umount "$SR/proc" 2>/dev/null || true' EXIT

echo "### run rbp with the hook preloaded (20s) ###"
timeout 20 chroot "$SR" /usr/bin/qemu-arm-static \
    -E LD_PRELOAD=/lib/fbshim.so:/lib/control-shim.so:/lib/segtrace.so:/lib/fx_lowband_hook.so \
    -E RX2_FB_W="$RX2_FB_W" -E RX2_FB_H="$RX2_FB_H" -E RX2_FB_BPP="$RX2_FB_BPP" \
    /root/pdj/rbp >/tmp/out.log 2>/tmp/tr.log
rc=$?
echo "rbp rc=$rc"
echo "=== [fxlowband] markers (self-test + detour install) ==="
grep -a 'fxlowband' /tmp/out.log /tmp/tr.log 2>/dev/null | tr -d '\000'
echo "=== did our patch cause a NEW crash? (SEGTRACE) ==="
grep -aE 'SEGTRACE|fault_addr|^PC=|^BT:' /tmp/tr.log 2>/dev/null | tr -d '\000' | head -6 || echo "(none)"
echo "=== SEGTRACE_ADDRS (for host resolve) ==="
{ grep -ah '^PC=\|^BT:\|fault_addr' /tmp/tr.log 2>/dev/null | tr -d '\000'; } | tr ' ' '\n' | grep -aoE '0x[0-9a-f]{8}' | tr '\n' ' '; echo
echo "=== how far rbp got (last app lines) ==="
grep -a 'NetworkManager\|CmnFunc\|rtc' /tmp/out.log 2>/dev/null | tr -d '\000' | tail -3
