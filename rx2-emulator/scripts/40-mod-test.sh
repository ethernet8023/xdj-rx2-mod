#!/usr/bin/env bash
# 40-mod-test.sh — HEADLESS RX2 mod test harness (no GUI needed).
#
# Simulates exactly what the deck does with a modded USB stick:
#   1. build  autoexec.bin from a mod dir   (ISO 9660 "UsbAuto" + per-sector AES-256)
#   2. verify it decrypts to a valid ISO     (proves the RX2 would accept it)
#   3. extract the real script from the bin   (round-trip, not trusting the source)
#   4. lint it for PERSISTENT / bricking writes
#   5. run autoexec.sh AS ROOT in a throwaway copy of the device rootfs, under qemu
#   6. diff the rootfs before/after  -> report any persistent (non-volatile) change
#
# Run in the container:
#   docker-compose run --rm rx2 bash /rx2/scripts/40-mod-test.sh [mods/<name>]
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
SR="$HERE/build/sysroot"
MOD="${1:-$HERE/mods/sample-hello}"; case "$MOD" in /*) ;; *) MOD="$HERE/$MOD";; esac
KEY="$SR/usr/local/pdj/aes256.key"
BIN="$HERE/build/autoexec.bin"
ISO="$HERE/build/autoexec.iso"
EXTRACT="$HERE/build/mod-extracted"
SBX="/tmp/rx2-sbx"
QEMU="$(command -v qemu-arm-static)"
hr(){ printf '\n\033[1m== %s ==\033[0m\n' "$1"; }

[ -d "$SR" ] || { echo "no sysroot — run scripts/10-build-sysroot.sh first"; exit 1; }
[ -f "$MOD/autoexec.sh" ] || { echo "no $MOD/autoexec.sh"; exit 1; }

hr "1/6 build autoexec.bin from $(basename "$MOD")"
python3 "$HERE/tools/mkautoexec.py" build "$MOD" "$BIN" --key "$KEY" || exit 1

hr "2/6 verify (would the RX2 accept this image?)"
python3 "$HERE/tools/mkautoexec.py" verify "$BIN" --key "$KEY" || exit 1

hr "3/6 extract the script back out of the encrypted bin"
python3 "$HERE/tools/mkautoexec.py" decrypt "$BIN" "$ISO" --key "$KEY" || exit 1
rm -rf "$EXTRACT"; mkdir -p "$EXTRACT"
bsdtar -xf "$ISO" -C "$EXTRACT" 2>/dev/null || { echo "bsdtar failed to read ISO"; exit 1; }
echo "contents of autoexec.bin:"; ( cd "$EXTRACT" && find . -type f | sed 's|^\./|  |' )

hr "4/6 lint autoexec.sh (persistent / risky writes)"
SH="$EXTRACT/autoexec.sh"
# Dangerous: writing raw flash / block devices / bootloader env, or reformatting.
# (/dev/null, /dev/zero, /dev/console etc. are NOT matched — only real storage nodes.)
BRICK='nandwrite|flash_erase(all)?|fw_setenv|ubiformat|mkfs\.|/dev/(mtd|mmcblk|nand|sd[a-z]|ubi)|dd[[:space:]][^;|&]*of=/dev/(mtd|mmcblk|nand|sd|ubi)'
# Persistent: redirecting/copying/moving INTO the device rootfs (survives on the deck).
PERSIST='(>>?[[:space:]]*|cp[[:space:]].*|mv[[:space:]].*|install[[:space:]].*|tee[[:space:]]+)/(root|etc|usr|lib|sbin|bin|var|opt)/'
RISK=0
if grep -nE "$BRICK" "$SH" >/dev/null 2>&1; then
    echo "  !! BRICK RISK — raw flash / block / bootloader-env writes:"; grep -nE "$BRICK" "$SH" | sed 's/^/     /'; RISK=1
fi
if grep -nE "$PERSIST" "$SH" >/dev/null 2>&1; then
    echo "  ~ writes INTO the device rootfs (persistent — flagged again in the diff):"; grep -nE "$PERSIST" "$SH" | sed 's/^/     /'; RISK=1
fi
[ $RISK -eq 0 ] && echo "  clean: no flash-device or rootfs writes in the script text (only \$USB / /tmp)"

hr "5/6 run it as root in a throwaway rootfs copy (qemu)"
# binfmt so the sysroot's ARM busybox (/bin/sh and children) runs transparently
BINFMT=/proc/sys/fs/binfmt_misc
mountpoint -q "$BINFMT" 2>/dev/null || mount -t binfmt_misc none "$BINFMT" 2>/dev/null || true
if [ ! -e "$BINFMT/qemu-arm" ]; then
    printf '%s' ':qemu-arm:M::\x7fELF\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\x28\x00:\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff:/usr/bin/qemu-arm-static:F' \
        > "$BINFMT/register" 2>/dev/null && echo "[binfmt] registered qemu-arm" \
        || { echo "[binfmt] FAILED — need 'privileged: true' in docker-compose.yml"; exit 1; }
fi
mkdir -p "$SR/usr/bin"; cp -f "$QEMU" "$SR/usr/bin/qemu-arm-static"

echo "cloning rootfs -> $SBX ..."
rm -rf "$SBX"; cp -a "$SR" "$SBX"
cp -f "$QEMU" "$SBX/usr/bin/qemu-arm-static"
# simulate the mounted stick + the loop-mounted decrypted image
mkdir -p "$SBX/media/usb1/stick" "$SBX/mnt/iso" "$SBX/tmp"
cp -a "$BIN" "$SBX/media/usb1/stick/autoexec.bin"
cp -a "$EXTRACT/." "$SBX/mnt/iso/"

snapshot(){ # manifest of the DEVICE rootfs only (volatile dirs excluded)
  for d in root etc usr lib sbin bin var opt; do
    [ -d "$SBX/$d" ] && find "$SBX/$d" -printf '%y %s %p\n' 2>/dev/null
  done | sed "s|$SBX||" | sort
}
snapshot > /tmp/before.lst
echo "running: cd /mnt/iso && ./autoexec.sh /media/usb1/stick"
echo "-------- mod output --------"
timeout 30 chroot "$SBX" /bin/sh -c 'cd /mnt/iso && ./autoexec.sh /media/usb1/stick'; rc=$?
echo "---------------------------"
echo "autoexec.sh exit code: $rc"
snapshot > /tmp/after.lst

hr "6/6 blast radius — what changed on the DEVICE rootfs?"
if diff /tmp/before.lst /tmp/after.lst > /tmp/diff.lst; then
    echo "  ✅ NOTHING changed on the device rootfs — mod is volatile/clean."
    echo "     (a reboot leaves the deck exactly as it was)"
else
    echo "  ⚠ PERSISTENT changes to the device rootfs:"
    grep '^> ' /tmp/diff.lst | sed 's/^> /     ADDED/   ; s|  / | /|' | head -40
    grep '^< ' /tmp/diff.lst | sed 's/^< /     REMOVED/ ' | head -40
    echo "     ^ these would survive on the deck — review before flashing."
fi
echo
echo "volatile writes (expected, harmless) under /tmp and the stick:"
[ -f "$SBX/tmp/rx2-runtime/active" ] && echo "   /tmp/rx2-runtime/active: $(cat "$SBX/tmp/rx2-runtime/active")"
[ -f "$SBX/media/usb1/stick/RX2_RUNTIME/session.txt" ] && { echo "   stick RX2_RUNTIME/session.txt:"; sed 's/^/      /' "$SBX/media/usb1/stick/RX2_RUNTIME/session.txt"; }
echo
echo "artifacts: $BIN  (flashable image)   $EXTRACT/  (its contents)"
