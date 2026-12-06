#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public License,
# v. 2.0 (https://mozilla.org/MPL/2.0/). The live-restart / session-watcher
# approach is adapted from the RX3 toolkit (Tratosca/rx3-toolkit, MPL-2.0),
# mod/autoexec.sh + mod/lib/module-api.sh. See the NOTICE file.
# fx-lowband-tap/autoexec.sh — volatile loader for "TAP = bass in/out of BEAT FX".
# Runs as root from the mounted stick (udev -> decrypt_autoexec.sh -> ./autoexec.sh).
# RAM-only + reversible: reboot WITHOUT the stick = stock player.
#
# v4 — SESSION WATCHER, derived from the RX3 toolkit (Tratosca/rx3-toolkit, MPL-2.0).
#   KEY FINDING: on RX2 hardware, killing rbp and relaunching it FREEZES the deck even with
#   NO hook (proven with a stock-restart diagnostic). The RX3 source explains why: its own
#   comments say "restarting rbp costs a frozen screen" and "the player dies twice on a
#   relaunch". i.e. the relaunched rbp DIES once or twice by itself; RX3 survives this only
#   because a background session_watcher relaunches rbp each time it dies, and the later
#   launch sticks. v1-v3 had no watcher, so the first dead rbp left the deck frozen forever.
#
#   v4 adds that watcher: stop rbp, launch it (with our hook), then keep relaunching it
#   whenever it dies, until it stays up. Safety: after a few hooked deaths it falls back to
#   STOCK rbp (so a bad hook can never trap the deck in a black loop), and it gives up after
#   a hard cap so it never loops forever. The watcher ends when the stick is pulled.
#   Like RX3 it relaunches with a plain `&` (the RX2 busybox has no setsid), redirects the
#   new rbp's stdio to a RAM file, reuses the old rbp's args/cwd, and re-announces the USB
#   media via /proc. We do NOT patch rbp on disk (RX2 root is read-only); effect = in-RAM
#   detours from the preloaded hook. Undo: reboot without the stick (FXLOWBAND_OFF=1 = stock).

USB="$1"
TAG="fx-lowband-tap"
HOOK=/tmp/rx2-fxlowband
SO="$HOOK/fx_lowband_hook.so"
APP=/root/pdj/rbp
RBP_LOG="$HOOK/rbp_stdout.txt"
LOG="$USB/RX2_RUNTIME/$TAG.log"

[ -d "$USB" ] && mkdir -p "$USB/RX2_RUNTIME" 2>/dev/null
log(){ echo "$TAG: $*"; [ -n "$USB" ] && echo "$*" >> "$LOG" 2>/dev/null; }

# ---- stage the hook into RAM NOW (ISO is unmounted the moment we return) ---------------
mkdir -p "$HOOK" 2>/dev/null
if [ -f "$(dirname "$0")/fx_lowband_hook.so" ]; then
    cp -f "$(dirname "$0")/fx_lowband_hook.so" "$SO" 2>/dev/null; chmod 0755 "$SO" 2>/dev/null
    log "v4 staged hook -> $SO"
else
    log "ABORT: fx_lowband_hook.so missing from image"; exit 1
fi

# ---- learn how the live rbp was started (args/cwd/preload) -----------------------------
PID="$(pgrep -x rbp 2>/dev/null | head -n1)"; [ -n "$PID" ] || PID="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"
ARGS=""; CWD="/root/pdj"; OLDPRE=""
if [ -n "$PID" ] && [ -d "/proc/$PID" ]; then
    ARGS="$(tr '\0' '\n' < /proc/$PID/cmdline 2>/dev/null | tail -n +2 | tr '\n' ' ')"
    c="$(readlink /proc/$PID/cwd 2>/dev/null)"; [ -d "$c" ] && CWD="$c"
    OLDPRE="$(tr '\0' '\n' < /proc/$PID/environ 2>/dev/null | sed -n 's/^LD_PRELOAD=//p')"
fi
PRE="$SO"; [ -n "$OLDPRE" ] && PRE="$SO:$OLDPRE"
[ "${FXLOWBAND_OFF:-0}" = 1 ] && { PRE="$OLDPRE"; log "FXLOWBAND_OFF=1 -> STOCK rbp only"; }
rest="${USB#/media/}"; SLOT="${rest%%/*}"
log "live rbp pid=${PID:-none} args=[$ARGS] cwd=$CWD; preload=[$PRE]; slot=$SLOT"

# ---- hand everything to a detached background WATCHER (RX3-style, plain &) --------------
export SO APP RBP_LOG LOG PRE ARGS CWD USB SLOT TAG
sh -c '
  wlog(){ [ -n "$USB" ] && echo "$TAG(watch): $*" >> "$LOG" 2>/dev/null; }
  alive(){ pgrep -x rbp >/dev/null 2>&1 || pidof rbp >/dev/null 2>&1; }
  stop_rbp(){
    p="$(pgrep -x rbp 2>/dev/null; pidof rbp 2>/dev/null)"
    [ -n "$p" ] || return 0
    wlog "stopping rbp ($p)"; kill -TERM $p 2>/dev/null
    i=0; while [ $i -lt 10 ] && alive; do sleep 1; i=$((i+1)); done
    alive && { wlog "SIGKILL"; p="$(pgrep -x rbp 2>/dev/null; pidof rbp 2>/dev/null)"; kill -KILL $p 2>/dev/null; sleep 2; }
  }
  announce(){ [ -n "$SLOT" ] || return 0
    [ -w "/proc/udev_usbctn$SLOT" ] && printf connect > "/proc/udev_usbctn$SLOT" 2>/dev/null
    [ -w "/proc/udev_$SLOT" ] && printf "mount %s" "$USB" > "/proc/udev_$SLOT" 2>/dev/null; }
  launch(){ cd "$CWD" 2>/dev/null || cd /root/pdj
    export EDB_BIN=/usr/bin
    if [ -n "$1" ]; then export LD_PRELOAD="$1"; else unset LD_PRELOAD; fi
    "$APP" $ARGS >> "$RBP_LOG" 2>&1 &
    wlog "launched rbp pid=$! preload=[${1:-<none>}] args=[$ARGS]"; }

  # 1) stop the running player, 2) start ours, 3) keep it alive across the die-on-relaunch
  stop_rbp
  tries=0; usehook=1
  launch "$PRE"; sleep 3; announce
  while [ -d "$USB/RX2_RUNTIME" ]; do
    sleep 2
    if alive; then continue; fi
    tries=$((tries+1)); wlog "rbp down (relaunch #$tries, usehook=$usehook)"
    [ $tries -ge 6 ] && { wlog "giving up after $tries relaunches"; break; }
    [ $tries -ge 3 ] && [ "$usehook" = 1 ] && { usehook=0; wlog "fallback -> STOCK rbp (hook keeps dying)"; }
    if [ "$usehook" = 1 ] && [ -n "$PRE" ]; then launch "$PRE"; else launch ""; fi
    sleep 3; announce
  done
  wlog "watcher exit"
' </dev/null >/dev/null 2>&1 &

log "v4 watcher started; default = bass DRY on all BEAT FX, TAP toggles (reboot w/o stick = stock)"
exit 0
