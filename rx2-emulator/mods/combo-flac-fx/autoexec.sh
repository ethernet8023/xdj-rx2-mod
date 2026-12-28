#!/bin/sh
# combo-flac-fx/autoexec.sh — inject ALL mods into the LIVE rbp in one stick:
#   * FLAC playback + 32-bit WAV (flac_hook.so,            flac_install   @ FLAC_OFF)
#   * Beat-FX low-band          (fx_lowband_hook.so,       fx_install     @ FX_OFF)
#   * Bitcrush + headphone delay (bitcrush_delay_hook.so,  crush_install  @ CRUSH_OFF)
#
# SPDX-License-Identifier: MPL-2.0
# Derived from the fx-lowband-tap live-injection path (Tratosca/rx3-toolkit, MPL-2.0).
# The hooks patch DISJOINT functions in rbp, so they coexist. We ptrace-attach rbp,
# dlopen each .so and run its exported install fn (threads stopped) — once per hook,
# sequentially. NO rbp restart. RAM-only + reversible: reboot WITHOUT the stick = stock.
#
# Headphone delay config: optional hpdelay.ms on the USB root (integer milliseconds,
# 0..500; 0 or missing = bypass). Written to /dev/shm/rx2-hpdelay.cfg for the hook.
# It is read when the hook is injected; reboot + re-insert to change it.

USB="$1"
TAG="flac-fx-combo"
RAM=/dev/shm
INJDST="$RAM/combo_inject"
# PER-HOOK markers (RAM, cleared only on reboot). Re-patching an already-patched prologue
# corrupts rbp, so each hook is injected AT MOST ONCE per boot. A per-hook marker (vs a single
# global one) stays safe even on PARTIAL success: an installed hook is skipped on re-insert,
# while a hook that failed may still be retried.
MARK_FLAC="$RAM/flac-fx-combo.flac.installed"
MARK_FX="$RAM/flac-fx-combo.fx.installed"
MARK_CRUSH="$RAM/flac-fx-combo.crush.installed"
LOG="$USB/RX2_RUNTIME/$TAG.log"

# hook file name  ->  offset of its exported install function
FLAC_SO="flac_hook.so";              FLAC_OFF=0x32ec
FX_SO="fx_lowband_hook.so";          FX_OFF=0x0d28
CRUSH_SO="bitcrush_delay_hook.so";   CRUSH_OFF=0x1440

[ -d "$USB" ] && mkdir -p "$USB/RX2_RUNTIME" 2>/dev/null
log(){ echo "$TAG: $*"; [ -n "$USB" ] && echo "$*" >> "$LOG" 2>/dev/null; }

# Optional headphone-only delay config (integer ms in hpdelay.ms at the USB root).
DELAY=""
if [ -n "$USB" ] && [ -f "$USB/hpdelay.ms" ]; then
    DELAY="$(tr -cd '0-9' < "$USB/hpdelay.ms" 2>/dev/null | head -c 6)"
fi
[ -n "$DELAY" ] || DELAY=0
if [ -d "$RAM" ] && printf '%s\n' "$DELAY" > "$RAM/rx2-hpdelay.cfg" 2>/dev/null; then
    log "headphone delay: $DELAY ms (from hpdelay.ms if present; 0=bypass)"
fi

# Always harvest ALL hooks' RAM runtime logs onto the stick (every insert, even a re-insert
# that skips install). Re-insert the stick to pull fresh logs.
for rt in flac-rt.log fxlowband-rt.log crushdelay-rt.log; do
    if [ -f "$RAM/$rt" ] && [ -d "$USB/RX2_RUNTIME" ]; then
        cp -f "$RAM/$rt" "$USB/RX2_RUNTIME/$rt" 2>/dev/null
        log "dumped $rt ($(wc -c < "$RAM/$rt" 2>/dev/null) bytes)"
    fi
done

# All hooks already installed this boot? Nothing to do (do NOT re-patch).
if [ -f "$MARK_FLAC" ] && [ -f "$MARK_FX" ] && [ -f "$MARK_CRUSH" ]; then
    log "SKIP: all hooks already installed this boot. Reboot to reinstall."
    exit 0
fi

D="$(cd "$(dirname "$0")" 2>/dev/null && pwd)"; [ -n "$D" ] || D="$(pwd)"
pick(){ for f in "$@"; do [ -f "$f" ] && { echo "$f"; return 0; }; done; return 1; }

INJSRC="$(pick "$D/inject.bin" "$D/inject")"
if [ -z "$INJSRC" ] || [ ! -f "$INJSRC" ]; then
    log "ABORT: injector missing (inject.bin)"
    ls -la "$D" >> "$LOG" 2>/dev/null
    exit 1
fi

# Stage injector into RAM and force +x there (ISO Rock Ridge mode may be non-exec).
INJRUN="$INJSRC"
if cp -f "$INJSRC" "$INJDST" 2>/dev/null; then
    chmod 0755 "$INJDST" 2>/dev/null
    [ -x "$INJDST" ] && { INJRUN="$INJDST"; log "injector staged in RAM OK -> $INJDST"; }
fi
if [ ! -x "$INJRUN" ]; then
    chmod 0755 "$INJRUN" 2>/dev/null
    [ -x "$INJRUN" ] || { log "ABORT: injector not executable, chmod failed: $INJRUN"; exit 1; }
fi

PID="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"
[ -n "$PID" ] || PID="$(pgrep -x rbp 2>/dev/null | head -n1)"
if [ -z "$PID" ]; then log "ABORT: no running rbp"; exit 1; fi

# Inject one hook: stage its .so into persistent RAM (the ISO is unmounted + the stick may be
# pulled right after; an ISO-backed mapping would SIGBUS), then run the injector.
inject_one(){
    nm="$1"; off="$2"; mk="$3"
    if [ -f "$mk" ]; then log "$nm: SKIP (already installed this boot; NOT re-patching)"; return 0; fi
    src="$(pick "$D/$nm")"
    if [ -z "$src" ]; then log "skip $nm: not found in $D"; return 20; fi
    dst="$RAM/$nm"; load="$src"
    if cp -f "$src" "$dst" 2>/dev/null; then
        chmod 0755 "$dst" 2>/dev/null
        if [ "$(wc -c < "$dst" 2>/dev/null)" = "$(wc -c < "$src" 2>/dev/null)" ]; then
            load="$dst"
        else
            log "$nm: RAM copy truncated -> loading from ISO (KEEP STICK IN)"
        fi
    else
        log "$nm: RAM copy failed -> loading from ISO (KEEP STICK IN)"
    fi
    log "injecting $nm into LIVE rbp pid=$PID; install=+$off load=$load"
    "$INJRUN" "$PID" "$load" "$off" 2>> "$LOG"
    r=$?
    log "  $nm injector rc=$r (0=installed, 2=dlopen null, 10=abi fail, 11=install fail, else ptrace err)"
    [ "$r" = 0 ] && : > "$mk" 2>/dev/null     # mark THIS hook done so a re-insert won't re-patch it
    return $r
}

alive(){ p="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"; [ -z "$p" ] && p="$(pgrep -x rbp 2>/dev/null | head -n1)"; echo "$p"; }

# FLAC -> FX -> CRUSH. rbp must survive between injections. Each hook self-guards via
# its marker, so a hook already installed this boot is skipped (never re-patched).
inject_one "$FLAC_SO" "$FLAC_OFF" "$MARK_FLAC"; rc1=$?
sleep 1
NOW="$(alive)"
if [ "$NOW" != "$PID" ]; then
    log "RESULT: rbp changed/gone after FLAC inject (was $PID now '$NOW') — NOT injecting FX/CRUSH. Power-cycle to recover."
    exit 0
fi

inject_one "$FX_SO" "$FX_OFF" "$MARK_FX"; rc2=$?
sleep 1
NOW="$(alive)"
if [ "$NOW" != "$PID" ]; then
    log "RESULT: rbp changed/gone after FX inject (was $PID now '$NOW') — NOT injecting CRUSH. Power-cycle to recover."
    exit 0
fi

inject_one "$CRUSH_SO" "$CRUSH_OFF" "$MARK_CRUSH"; rc3=$?
sleep 1
NOW="$(alive)"

if [ -f "$MARK_FLAC" ] && [ -f "$MARK_FX" ] && [ -f "$MARK_CRUSH" ] && [ "$NOW" = "$PID" ]; then
    log "RESULT: ALL THREE hooks INSTALLED (FLAC rc=$rc1, FX rc=$rc2, CRUSH rc=$rc3), rbp alive (pid=$NOW)."
elif [ "$NOW" = "$PID" ]; then
    log "RESULT: rbp alive (pid=$NOW), partial (FLAC rc=$rc1, FX rc=$rc2, CRUSH rc=$rc3). Re-insert retries ONLY missing hooks."
else
    log "RESULT: rbp gone (was $PID now '$NOW') — likely crashed; power-cycle to recover."
fi
exit 0
