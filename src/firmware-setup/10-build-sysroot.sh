#!/usr/bin/env bash
# 10-build-sysroot.sh — unpack the libraries and the DJ app from your own decrypted firmware.
# build-mods.sh links the hooks against these libraries. Runs on macOS or Linux.
# The result is ./build/sysroot (never commit it: it is Pioneer's property).
#
# Inputs in ../firmware_analysis/ (or set RX2_FW to the folder that holds images/):
#   decrypted_v143/images/rootfs.cramfs   root filesystem
#   decrypted_v143/images/pdj.tar.gz      the DJ application -> /root/pdj
#   aes256.key                            key for packing autoexec.bin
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

echo "[1/3] extract rootfs.cramfs -> sysroot"
"$PY" -I "$HERE/packaging-tools/cramfs_extract.py" "$IMG/rootfs.cramfs" "$SR"

echo "[2/3] overlay DJ app (pdj.tar.gz) -> /root/pdj"
mkdir -p "$SR/root/pdj"
tar xzf "$IMG/pdj.tar.gz" -C "$SR/root" 2>/dev/null || tar xzf "$IMG/pdj.tar.gz" -C "$SR/root/pdj" --strip-components=1 2>/dev/null
# pdj.tar.gz contains a top-level "pdj/" dir -> normalise to /root/pdj/rbp
if [ -f "$SR/root/pdj/pdj/rbp" ]; then
  cp -a "$SR/root/pdj/pdj/." "$SR/root/pdj/"; rm -rf "$SR/root/pdj/pdj"
fi
[ -f "$SR/root/pdj/rbp" ] && echo "    rbp in place: $(ls -la "$SR/root/pdj/rbp" | awk '{print $5}') bytes"

echo "[3/3] AES key for packing autoexec.bin"
mkdir -p "$SR/usr/local/pdj"
if [ ! -f "$SR/usr/local/pdj/aes256.key" ]; then
  cp "$HERE/../firmware_analysis/aes256.key" "$SR/usr/local/pdj/aes256.key"
fi

echo "### done -> $SR ###"
echo "    next: sh mods/build-mods.sh"
