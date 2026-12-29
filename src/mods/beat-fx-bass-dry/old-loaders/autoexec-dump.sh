#!/bin/sh
# autoexec-dump.sh — harvest the hook's runtime log from /dev/shm onto the USB stick.
# Use AFTER the stage-2 hook is installed and you've played an effect / pressed TAP, WITHOUT
# rebooting (a reboot clears /dev/shm). It does NOT touch rbp — pure file copy.
USB="$1"
TAG="beat-fx-bass-dry"
SRC=/dev/shm/fxlowband-rt.log
OUT="$USB/RX2_RUNTIME"
[ -d "$USB" ] && mkdir -p "$OUT" 2>/dev/null
log(){ echo "$TAG-dump: $*"; [ -n "$USB" ] && echo "$*" >> "$OUT/dump.log" 2>/dev/null; }
if [ -f "$SRC" ]; then
    cp -f "$SRC" "$OUT/fxlowband-rt.log" 2>/dev/null
    log "dumped $(wc -c < "$SRC" 2>/dev/null) bytes from $SRC -> RX2_RUNTIME/fxlowband-rt.log"
else
    log "no $SRC (hook not installed this boot, or nothing logged yet)"
fi
exit 0
