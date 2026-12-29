<!-- beat-fx-bass-dry -->
# BEAT FX BASS DRY — bass stays out of the echo and reverb effects

Keeps the low end out of the BEAT FX that leave a tail: **ECHO, DELAY, SPIRAL, REVERB, FLANGER**.
TRANS, ROLL and PITCH stay stock (full band): they chop, loop or re-pitch the whole signal, and a dry
bass under them would keep playing unchopped or in the old key.
Switched in **UTILITY** (hold MENU) with the entry `BEAT FX BASS DRY`:

| UTILITY | Low end (bass) | Mid + High |
| --- | --- | --- |
| **ON** | **dry — bypasses the effect** | go through the effect |
| **OFF** (default after inserting the stick) | included in the effect (stock) | go through the effect |

So with ON your echo/delay/reverb no longer smears the bass: only the mids and highs get the
effect. With OFF the hook only calls the original function (stock full-band effect, no filter
work). The **TAP** button is not touched and taps tempo as on a stock player.

- The split is a 4th-order Linkwitz-Riley crossover at 284 Hz (the isolator's split, 24 dB/oct). Low
  and high add back to a flat level. Of the bass only −36 dB at 100 Hz and −60 dB at 50 Hz reach the
  effect.
- No effect running, or TRANS/ROLL/PITCH: the original function runs on the untouched block (bit-exact
  stock). The effect type is read from `BeatEffectManager +52` (13 REVERB, 14 TRANS, 15 ROLL,
  16 FLANGER, 17 ECHO, 18 DELAY, 19 SPIRAL, 20 PITCH).
- One hook on `BeatEffectManager::operateBeatEffect` (`0x72cc4`, rbp 1.43).
- Volatile: lives in RAM only; a reboot restores the player completely.

Part of the all-mods stick (`../all-mods-stick`). Tested in the emulator (switch ON/OFF, TAP stock)
and on a real RX2.
