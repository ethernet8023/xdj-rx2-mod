#!/bin/sh
# all-mods-stick/autoexec.sh — every RX2 mod on one stick, injected into the LIVE rbp:
#   * FLAC playback      (flac_hook.so,        flac_install @ FLAC_OFF)
#   * Beat-FX low-band   (fx_lowband_hook.so,  fx_install   @ FX_OFF)
#   * Dev dashboard      (devdash_hook.so,     devdash_install @ DEV_OFF; rekordbox key)
#   * Tempo BPM snap     (tempo_snap.so,       temposnap_install @ TEMPO_OFF; tempo fader)
#   * Key shift          (key_shift.so,        keyshift_install @ KEY_OFF; SEARCH keys)
#   * Artist in title    (artist_name.so,      artistname_install @ ARTIST_OFF; browse list + decks)
#   * MASTER REC stick   (rec_both.so,         recboth_install @ REC_OFF; USB2, USB1 or both)
#   * 3BAND waveform     (wave_3band.so,      wave3band_install @ WAVE_OFF; SHORTCUT, waveform color)
#   * Gate cue           (gate_cue.so,        gatecue_install @ GATE_OFF; hot cue pads)
#   * Beat jump 4-32     (beat_jump.so,       beatjump_install @ JUMP_OFF; beat jump pads)
#   * AUX EQ             (aux_eq.so,          auxeq_install @ AUX_OFF; MIC EQ knobs)
#   * Bitcrush           (bitcrush.so,        bitcrush_install @ CRUSH_OFF; DUB ECHO held)
#   * UI FPS boost       (uifps.sh = ui-fps-boost/autoexec.sh, run last)
#
# SPDX-License-Identifier: MPL-2.0
# Derived from the beat-fx-bass-dry live-injection path (Tratosca/rx3-toolkit, MPL-2.0).
# The two hooks patch DISJOINT functions in rbp (FLAC: endswith/analyze/fileRead/dtors;
# FX: operateBeatEffect/onEv_Tap) so they coexist. We ptrace-attach rbp, dlopen each .so and
# run its exported install fn (threads stopped) — once per hook, sequentially. NO rbp restart.
# RAM-only + reversible: reboot WITHOUT the stick = stock player.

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
MARK_DEV="$RAM/flac-fx-combo.dev.installed"
MARK_TEMPO="$RAM/flac-fx-combo.tempo.installed"
MARK_KEY="$RAM/flac-fx-combo.key.installed"
MARK_ARTIST="$RAM/flac-fx-combo.artist.installed"
MARK_REC="$RAM/flac-fx-combo.rec.installed"
MARK_WAVE="$RAM/flac-fx-combo.wave.installed"
MARK_GATE="$RAM/flac-fx-combo.gate.installed"
MARK_JUMP="$RAM/flac-fx-combo.jump.installed"
MARK_AUX="$RAM/flac-fx-combo.aux.installed"
MARK_CRUSH="$RAM/flac-fx-combo.crush.installed"
LOG="$USB/RX2_RUNTIME/$TAG.log"

# hook file name  ->  offset of its exported install function
FLAC_SO="flac_hook.so";       FLAC_OFF=0x532c
FX_SO="fx_lowband_hook.so";   FX_OFF=0x277c
DEV_SO="devdash_hook.so";     DEV_OFF=0x50d4
TEMPO_SO="tempo_snap.so";     TEMPO_OFF=0x2414
KEY_SO="key_shift.so";        KEY_OFF=0x3574
ARTIST_SO="artist_name.so";   ARTIST_OFF=0x26a4
REC_SO="rec_both.so";         REC_OFF=0x3bd0
WAVE_SO="wave_3band.so";      WAVE_OFF=0x4378
GATE_SO="gate_cue.so";        GATE_OFF=0x2574
JUMP_SO="beat_jump.so";       JUMP_OFF=0x2424
AUX_SO="aux_eq.so";            AUX_OFF=0x25bc
CRUSH_SO="bitcrush.so";        CRUSH_OFF=0x2b94

[ -d "$USB" ] && mkdir -p "$USB/RX2_RUNTIME" 2>/dev/null
# MASTER REC can record to this stick in USB1 too: rbp lists the recordings only if the folder is
# there when it reads the stick in (it creates it itself on a USB2 stick)
[ -d "$USB" ] && mkdir -p "$USB/PIONEER REC" 2>/dev/null
log(){ echo "$TAG: $*"; [ -n "$USB" ] && echo "$*" >> "$LOG" 2>/dev/null; }

# Always harvest BOTH hooks' RAM runtime logs onto the stick (every insert, even a re-insert
# that skips install). Re-insert the stick to pull fresh logs.
for rt in flac-rt.log fxlowband-rt.log devdash-rt.log temposnap-rt.log keyshift-rt.log artistname-rt.log recboth-rt.log wave3band-rt.log gatecue-rt.log beatjump-rt.log auxeq-rt.log bitcrush-rt.log rx2mods-rt.log; do
    if [ -f "$RAM/$rt" ] && [ -d "$USB/RX2_RUNTIME" ]; then
        cp -f "$RAM/$rt" "$USB/RX2_RUNTIME/$rt" 2>/dev/null
        log "dumped $rt ($(wc -c < "$RAM/$rt" 2>/dev/null) bytes)"
    fi
done

D="$(cd "$(dirname "$0")" 2>/dev/null && pwd)"; [ -n "$D" ] || D="$(pwd)"

# UI FPS boost: its own script (patches two words, adds its UTILITY switch; safe to repeat).
# Runs last, after the hooks.
fps(){
    if [ -f "$D/uifps.sh" ]; then sh "$D/uifps.sh" "$USB"; log "ui-fps: rc=$? (log: RX2_RUNTIME/ui-fps.log)"
    else log "ui-fps: uifps.sh missing"; fi
}

# Unload on removal: rbp restores every patched word once the stick that installed the mods
# (its mount point is in $SRC) is gone (../shared-code/rx2reg.c). If that stick was just pulled
# and this is the next insert, let the unload finish first, then install afresh.
SRC=$RAM/rx2mods.src
if [ -f "$MARK_FLAC" ] && { [ -f $RAM/rx2mods.unloading ] || { [ -f "$SRC" ] && ! grep -q " $(cat "$SRC") " /proc/mounts; }; }; then
    log "the stick that installed the mods was pulled: waiting for the unload"
    n=0; while [ -f "$MARK_FLAC" ] && [ $n -lt 30 ]; do sleep 1; n=$((n + 1)); done
fi

# All hooks already installed this boot? Do NOT re-patch them; only the FPS part runs again.
if [ -f "$MARK_FLAC" ] && [ -f "$MARK_FX" ] && [ -f "$MARK_DEV" ] && [ -f "$MARK_TEMPO" ] && [ -f "$MARK_KEY" ] && [ -f "$MARK_ARTIST" ] && [ -f "$MARK_REC" ] && [ -f "$MARK_WAVE" ] && [ -f "$MARK_GATE" ] && [ -f "$MARK_JUMP" ] && [ -f "$MARK_AUX" ] && [ -f "$MARK_CRUSH" ]; then
    log "SKIP: all hooks already installed this boot. Reboot to reinstall."
    fps
    exit 0
fi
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
# The injector is only needed while this script runs: delete the RAM copy on every exit path.
trap 'rm -f "$INJDST"' EXIT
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
    if [ -f "$dst" ] && cmp -s "$src" "$dst"; then
        load="$dst"          # loaded before this boot (stick pulled, mods unloaded): reuse it
    else
        # never overwrite a .so rbp may have mapped: a different one gets its own name
        [ -f "$dst" ] && dst="$RAM/${nm%.so}.$$.so"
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
    fi
    log "injecting $nm into LIVE rbp pid=$PID; install=+$off load=$load"
    "$INJRUN" "$PID" "$load" "$off" 2>> "$LOG"
    r=$?
    log "  $nm injector rc=$r (0=installed, 2=dlopen null, 10=abi fail, 11=install fail, else ptrace err)"
    [ "$r" = 0 ] && : > "$mk" 2>/dev/null     # mark THIS hook done so a re-insert won't re-patch it
    return $r
}

alive(){ p="$(pidof rbp 2>/dev/null | tr ' ' '\n' | head -n1)"; [ -z "$p" ] && p="$(pgrep -x rbp 2>/dev/null | head -n1)"; echo "$p"; }

# FLAC first, then FX. rbp must survive between the two injections. Each hook self-guards via
# its marker, so a hook already installed this boot is skipped (never re-patched).
inject_one "$FLAC_SO" "$FLAC_OFF" "$MARK_FLAC"; rc1=$?
sleep 1
NOW="$(alive)"
if [ "$NOW" != "$PID" ]; then
    log "RESULT: rbp changed/gone after FLAC inject (was $PID now '$NOW') — NOT injecting FX. Power-cycle to recover."
    exit 0
fi

inject_one "$FX_SO" "$FX_OFF" "$MARK_FX"; rc2=$?
sleep 1
NOW="$(alive)"
if [ "$NOW" = "$PID" ]; then
    inject_one "$DEV_SO" "$DEV_OFF" "$MARK_DEV"; rc3=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$TEMPO_SO" "$TEMPO_OFF" "$MARK_TEMPO"; rc4=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$KEY_SO" "$KEY_OFF" "$MARK_KEY"; rc5=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$ARTIST_SO" "$ARTIST_OFF" "$MARK_ARTIST"; rc6=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$REC_SO" "$REC_OFF" "$MARK_REC"; rc7=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$WAVE_SO" "$WAVE_OFF" "$MARK_WAVE"; rc8=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$GATE_SO" "$GATE_OFF" "$MARK_GATE"; rc9=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$JUMP_SO" "$JUMP_OFF" "$MARK_JUMP"; rc10=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$AUX_SO" "$AUX_OFF" "$MARK_AUX"; rc11=$?
    sleep 1
    NOW="$(alive)"
fi
if [ "$NOW" = "$PID" ]; then
    inject_one "$CRUSH_SO" "$CRUSH_OFF" "$MARK_CRUSH"; rc12=$?
    sleep 1
    NOW="$(alive)"
fi

if [ -f "$MARK_FLAC" ] && [ -f "$MARK_FX" ] && [ -f "$MARK_DEV" ] && [ -f "$MARK_TEMPO" ] && [ -f "$MARK_KEY" ] && [ -f "$MARK_ARTIST" ] && [ -f "$MARK_REC" ] && [ -f "$MARK_WAVE" ] && [ -f "$MARK_GATE" ] && [ -f "$MARK_JUMP" ] && [ -f "$MARK_AUX" ] && [ -f "$MARK_CRUSH" ] && [ "$NOW" = "$PID" ]; then
    echo "$USB" > "$SRC"      # pulling this stick unloads every mod again
    log "RESULT: ALL hooks INSTALLED (FLAC rc=$rc1, FX rc=$rc2, DEV rc=$rc3, TEMPO rc=$rc4, KEY rc=$rc5, ARTIST rc=$rc6, REC rc=$rc7, WAVE rc=$rc8, GATE rc=$rc9, JUMP rc=$rc10, AUX rc=$rc11, CRUSH rc=$rc12), rbp alive (pid=$NOW)."
    fps
elif [ "$NOW" = "$PID" ]; then
    log "RESULT: rbp alive (pid=$NOW), partial (FLAC rc=$rc1, FX rc=$rc2, DEV rc=$rc3, TEMPO rc=$rc4, KEY rc=$rc5, ARTIST rc=$rc6, REC rc=$rc7, WAVE rc=$rc8, GATE rc=$rc9, JUMP rc=$rc10, AUX rc=$rc11, CRUSH rc=$rc12). Re-insert retries ONLY the missing hook."
    fps
else
    log "RESULT: rbp gone (was $PID now '$NOW') — likely crashed; power-cycle to recover."
fi
exit 0
