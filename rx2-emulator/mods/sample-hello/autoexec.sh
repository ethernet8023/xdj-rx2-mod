#!/bin/sh
# sample-hello/autoexec.sh — a minimal, well-behaved RX2 mod for the test harness.
#
# The RX2 runs this AS ROOT from the (decrypted, loop-mounted) autoexec.bin while
# the player is live. $1 is the USB stick's mount path. Everything a safe mod does
# is VOLATILE: write only under the stick ($USB) or /tmp, never the device rootfs
# (/root /etc /usr /lib ...). A reboot then undoes everything. The harness proves
# this by diffing the rootfs before/after.

USB="$1"
TAG="sample-hello"
STAMP=$(date 2>/dev/null || echo "no-rtc")

# 1) Leave a session note ON THE STICK (persists on the USB, not on the deck).
if [ -d "$USB" ]; then
    mkdir -p "$USB/RX2_RUNTIME" 2>/dev/null
    {
        echo "mod=$TAG"
        echo "ran_at=$STAMP"
        echo "running_as=$(id -u 2>/dev/null)"
        echo "usb_path=$USB"
    } > "$USB/RX2_RUNTIME/session.txt" 2>/dev/null
    echo "$TAG: wrote $USB/RX2_RUNTIME/session.txt"
fi

# 2) Read a system identity file (proves we can see the live rootfs read-only).
if [ -f /root/pdj/smdj.rev ]; then
    echo "$TAG: firmware marker = $(cat /root/pdj/smdj.rev 2>/dev/null)"
else
    echo "$TAG: /root/pdj/smdj.rev not present"
fi

# 3) A VOLATILE runtime action: drop a marker in /tmp (gone on reboot). A real mod
#    would LD_PRELOAD a library into a restarted rbp, or patch rbp in RAM, here.
mkdir -p /tmp/rx2-runtime 2>/dev/null
echo "$TAG active $STAMP" > /tmp/rx2-runtime/active
echo "$TAG: set volatile marker /tmp/rx2-runtime/active"

# 4) Deliberately touch NOTHING on the device rootfs. (If you add a line that
#    writes under /root, /etc, /usr or /lib, the harness will flag it as a
#    PERSISTENT change — exactly the thing you want to catch before flashing.)

echo "$TAG: done (exit 0)"
exit 0
