#!/bin/sh
# autoexec-inject-stage1.sh — STAGE 1 of the no-restart approach: prove we can inject code
# into the ALREADY-RUNNING rbp without killing/restarting it (which freezes the RX2).
#
# It runs a tiny ARM injector that ptrace-attaches to the live rbp and dlopen's a do-nothing
# probe library INTO it. NO kill, NO restart, NO detour, NO audio/GPU touch. Success =
# the injector reports a non-NULL dlopen handle (rc 0); rbp keeps the same pid.
#
# IMPORTANT (root cause of the earlier "file too short" NULL): the device's RAM /tmp is a
# tiny tmpfs and a copy of the .so into it gets TRUNCATED, so dlopen rejected it. We now
# dlopen the probe DIRECTLY from the mounted ISO (where it is intact and rbp can read it),
# and only fall back to a /tmp copy if that copy verifies byte-for-byte.
#
# Risk: if ptrace injection goes wrong it could crash rbp (deck freezes) — recover with a
# power cycle; nothing is written to flash.

USB="$1"
TAG="beat-fx-bass-dry"
DIR=/tmp/rx2-fxlowband
PROBE="$DIR/probe.so"
MARK="$DIR/probe-ran.txt"
LOG="$USB/RX2_RUNTIME/$TAG.log"

[ -d "$USB" ] && mkdir -p "$USB/RX2_RUNTIME" 2>/dev/null
log(){ echo "$TAG: $*"; [ -n "$USB" ] && echo "$*" >> "$LOG" 2>/dev/null; }

mkdir -p "$DIR" 2>/dev/null; rm -f "$MARK" 2>/dev/null

# Absolute path to the mounted-ISO dir this script runs from (deck invokes `./autoexec.sh`
# with cwd=/mnt/iso, so $0 is relative — resolve it so the injector gets an absolute path).
D="$(cd "$(dirname "$0")" 2>/dev/null && pwd)"; [ -n "$D" ] || D="$(pwd)"
# The deck's ISO mount may append a dot to extension-less names, so try several spellings.
pick(){ for f in "$@"; do [ -f "$f" ] && { echo "$f"; return 0; }; done; return 1; }
INJSRC="$(pick "$D/inject.bin" "$D/inject.bin." "$D/inject" "$D/inject.")"
PROBESRC="$(pick "$D/probe.so" "$D/probe.so.")"

if [ -z "$INJSRC" ] || [ ! -x "$INJSRC" ] || [ -z "$PROBESRC" ]; then
    log "STAGE1 ABORT: inj='$INJSRC' (x=$([ -x "$INJSRC" ] && echo y || echo n)) probe='$PROBESRC'"
    log "image dir ($D):"; ls -la "$D" >> "$LOG" 2>/dev/null
    exit 1
fi

# diagnostics: sizes + tmpfs space (so we know what /tmp can hold for stage 2)
SRCSZ="$(wc -c < "$PROBESRC" 2>/dev/null)"
log "probe source: $PROBESRC ($SRCSZ bytes); injector: $INJSRC (run in place from ISO)"
log "tmp space:"; df "$DIR" >> "$LOG" 2>/dev/null

# Default: load the probe straight from the (intact) ISO — no copy, no truncation.
LOADPATH="$PROBESRC"
# Optional: if a /tmp copy verifies byte-for-byte, prefer it (survives ISO unmount). The
# earlier truncation is detected here and we silently keep the ISO path instead.
if cp -f "$PROBESRC" "$PROBE" 2>/dev/null; then
    DSTSZ="$(wc -c < "$PROBE" 2>/dev/null)"
    if [ -n "$SRCSZ" ] && [ "$DSTSZ" = "$SRCSZ" ]; then
        LOADPATH="$PROBE"; log "/tmp copy OK ($DSTSZ bytes) -> loading from $PROBE"
    else
        log "/tmp copy TRUNCATED (src=$SRCSZ dst=$DSTSZ) -> loading from ISO $PROBESRC"
    fi
else
    log "/tmp copy failed -> loading from ISO $PROBESRC"
fi

PID="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"
[ -n "$PID" ] || PID="$(pgrep -x rbp 2>/dev/null | head -n1)"
if [ -z "$PID" ]; then log "STAGE1 ABORT: no running rbp"; exit 1; fi
log "STAGE1 injecting probe into LIVE rbp pid=$PID (no restart); loadpath=$LOADPATH"

# run the injector straight from the ISO; its diagnostics go to the stick log
"$INJSRC" "$PID" "$LOADPATH" 2>> "$LOG"
rc=$?
log "STAGE1 injector exit rc=$rc (0=handle ok, 2=dlopen null, 10=abi-selftest fail, else ptrace/setup error)"

sleep 1
if [ "$rc" = "0" ]; then
    log "STAGE1 RESULT: dlopen handle OK -> LIVE INJECTION WORKS"
elif [ -f "$MARK" ]; then
    log "STAGE1 RESULT: probe marker present -> injection worked (constructor ran)"
    cat "$MARK" >> "$LOG" 2>/dev/null
else
    log "STAGE1 RESULT: injection did not take (see injector log above)"
fi

NOW="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"
log "STAGE1 rbp after: pid=$NOW (same as $PID = good, not restarted)"
exit 0
