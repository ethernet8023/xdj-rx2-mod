#!/usr/bin/env bash
# 10-build-sysroot.sh — assemble a runnable RX2 sysroot from the decrypted firmware.
# Runs on the HOST (macOS or Linux). No qemu needed for this step: it only unpacks
# and arranges files. The result is ./build/sysroot, which 20-run.sh boots under qemu.
#
# Inputs (durable, produced earlier): ../firmware_analysis/decrypted_v143/images/
#   rootfs.cramfs   -> base root filesystem
#   pdj.tar.gz      -> the DJ application (rbp + scripts) -> /root/pdj
#   uImage          -> kernel (used by 20-run.sh)
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
FW="${RX2_FW:-$HERE/../firmware_analysis/decrypted_v143}"
IMG="$FW/images"
SR="$HERE/build/sysroot"
PY="${PYTHON:-python3}"

echo "### RX2 sysroot build ###"
[ -f "$IMG/rootfs.cramfs" ] || { echo "ERROR: $IMG/rootfs.cramfs not found. Point RX2_FW at the decrypted firmware."; exit 1; }
[ -f "$IMG/pdj.tar.gz" ]    || { echo "ERROR: $IMG/pdj.tar.gz not found."; exit 1; }

rm -rf "$SR"; mkdir -p "$SR"

echo "[1/5] extract rootfs.cramfs -> sysroot"
"$PY" -I "$HERE/tools/cramfs_extract.py" "$IMG/rootfs.cramfs" "$SR"

echo "[2/5] overlay DJ app (pdj.tar.gz) -> /root/pdj"
mkdir -p "$SR/root/pdj"
tar xzf "$IMG/pdj.tar.gz" -C "$SR/root" 2>/dev/null || tar xzf "$IMG/pdj.tar.gz" -C "$SR/root/pdj" --strip-components=1 2>/dev/null
# pdj.tar.gz contains a top-level "pdj/" dir -> normalise to /root/pdj/rbp
if [ -f "$SR/root/pdj/pdj/rbp" ]; then
  cp -a "$SR/root/pdj/pdj/." "$SR/root/pdj/"; rm -rf "$SR/root/pdj/pdj"
fi
[ -f "$SR/root/pdj/rbp" ] && echo "    rbp in place: $(ls -la "$SR/root/pdj/rbp" | awk '{print $5}') bytes"

echo "[3/5] ensure AES key present (for autoexec.bin decryption at runtime)"
mkdir -p "$SR/usr/local/pdj"
if [ ! -f "$SR/usr/local/pdj/aes256.key" ]; then
  cp "$HERE/../firmware_analysis/aes256.key" "$SR/usr/local/pdj/aes256.key"
fi

echo "[4/5] fake device nodes, FIFOs and /proc entries the app opens"
# (real hardware is replaced by shims + files; see shims/ and bridge/)
mkdir -p "$SR/dev" "$SR/proc" "$SR/sys" "$SR/tmp" "$SR/mnt/iso"
: "${RX2_FB_W:=800}" ; : "${RX2_FB_H:=480}"   # TODO: confirm RX2 panel geometry
# framebuffer backing file (RGBA)
head -c $((RX2_FB_W*RX2_FB_H*4)) /dev/zero > "$SR/dev/fb0" 2>/dev/null || true
# control / sub-MCU / touch FIFOs (created as plain files here; 20-run.sh re-makes them as real FIFOs inside the guest)
for n in rx2-control subucom_spi1.0 subucom_spi2.0 tsc2007_2-0048 gpiodrv; do : > "$SR/dev/$n"; done
# udev USB notification pipes used by rbp (/proc/udev_usb1..2)
for n in udev_usb1 udev_usb2 udev_usbctn1 udev_usbctn2; do : > "$SR/proc/$n"; done
# version stamps apl_start/rbp read
echo "1.43" > "$SR/tmp/smdj.rev"
echo "1.43 [1.43:1.43]" > "$SR/tmp/smdj2.rev"
# media mount points for USB sticks
mkdir -p "$SR/media/usb1" "$SR/media/usb2" "$SR/media/usb3" "$SR/media/usb4"

echo "[5/5] record geometry for the shims/bridge"
cat > "$SR/.rx2-emu-env" <<EOF
RX2_FB_W=$RX2_FB_W
RX2_FB_H=$RX2_FB_H
RX2_FB_BPP=32
EOF

echo "### done -> $SR ###"
echo "    framebuffer: ${RX2_FB_W}x${RX2_FB_H}x32  (edit RX2_FB_W/H if the panel differs)"
echo "    next: ./scripts/00-check-host.sh   then   ./scripts/20-run.sh"
