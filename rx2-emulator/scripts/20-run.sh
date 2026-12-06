#!/usr/bin/env bash
# 20-run.sh — launch the RX2 DJ app under qemu-arm-static via chroot, with the
# hardware shims, and start the browser bridge. Run INSIDE the Linux/qemu env
# (the Docker container, or a Linux host as root with qemu-user-static installed).
#
# Why chroot (not proot): proot segfaults rbp here; plain qemu-arm-static runs it
# fine. chroot gives rbp the sysroot as / (so /root/pdj, /dev/fb0, /media/usb* all
# resolve inside the sysroot) and we invoke qemu explicitly as the ARM interpreter,
# so no binfmt registration is needed. Needs root (the container is root).
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SR="$HERE/build/sysroot"
[ -d "$SR" ] || { echo "No sysroot. Run scripts/10-build-sysroot.sh first."; exit 1; }
# shellcheck disable=SC1091
. "$SR/.rx2-emu-env"
: "${RX2_FB_BPP:=32}"

QEMU="$(command -v qemu-arm-static || true)"
[ -n "$QEMU" ] || { echo "qemu-arm-static not found (install qemu-user-static)."; exit 1; }
mkdir -p "$SR/usr/bin"; cp -f "$QEMU" "$SR/usr/bin/qemu-arm-static"

echo "### real FIFOs for control / sub-MCU / touch ###"
for n in rx2-control subucom_spi1.0 subucom_spi2.0 tsc2007_2-0048; do
  rm -f "$SR/dev/$n"; mkfifo -m 666 "$SR/dev/$n"
done
# fresh, zeroed framebuffer backing file
head -c $((RX2_FB_W*RX2_FB_H*(RX2_FB_BPP/8))) /dev/zero > "$SR/dev/fb0"

echo "### build + install shims ###"
make -s -C "$HERE/shims"
cp -f "$HERE/shims/"*.so "$SR/lib/"

echo "### bridge -> http://localhost:8080 ###"
python3 "$HERE/bridge/rx2_bridge.py" --sysroot "$SR" --port 8080 \
        --w "$RX2_FB_W" --h "$RX2_FB_H" &
BRIDGE=$!
trap 'kill $BRIDGE 2>/dev/null || true' EXIT

echo "### launching rbp (chroot + qemu-arm-static) ###"
chroot "$SR" /usr/bin/qemu-arm-static \
    -E LD_PRELOAD=/lib/fbshim.so:/lib/control-shim.so \
    -E RX2_FB_W="$RX2_FB_W" -E RX2_FB_H="$RX2_FB_H" -E RX2_FB_BPP="$RX2_FB_BPP" \
    /root/pdj/rbp "$@" \
  || echo "rbp exited rc=$? (see docs/STATUS.md)."

echo "### stopped. Last frame still at http://localhost:8080 ###"
