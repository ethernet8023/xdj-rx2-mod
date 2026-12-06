<!-- fx-lowband-tap -->
# TAP = Bass in/out of all BEAT FX

Repurposes the **TAP** button (the tempo-tap you never use) into a one-touch switch
for how the low end is treated by **every** BEAT FX effect (Echo, Delay, Reverb,
Roll, …):

| TAP LED | Low end (bass) | Mid + High |
| --- | --- | --- |
| **dark** (default) | **dry — bypasses the effect** | go through the effect |
| **lit** (press once) | included in the effect (stock) | go through the effect |

So by default your echo/delay/etc. no longer smears the bass — only the mids and
highs get the effect. Press TAP to get the stock full-band effect back; press again
to drop the bass out. TAP no longer taps tempo (the deck's auto-BPM is used).

- The split is the deck's own isolator crossover at ~284 Hz (`mixerengine::Isolator`),
  reused — no new heavy DSP, so it stays light on the RX2's CPU.
- One hook on `BeatEffectManager::operateBeatEffect` covers **all** effect types.
- Volatile: lives in RAM only; a reboot restores the deck completely.

Status: **in development.** The DSP logic and the TAP toggle are written; the
RX2-specific in-memory attach and the physical TAP LED still need finishing, and the
audio result must be confirmed on a real RX2 (the emulator has no audio/GUI). See
`fx_lowband_hook.c` and the project memory hook-map.
