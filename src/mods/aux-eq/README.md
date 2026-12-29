# aux-eq — the MIC EQ knobs work on the AUX input

Part of the all-mods stick (`../all-mods-stick`). UTILITY `AUX EQ`, **starts OFF**. RAM only.

With the switch ON, the HI and LOW knobs of the microphone section set treble and bass of the AUX
input (an instrument, a phone). The knobs' position counts from the first moment; the change glides
in within about 40 ms.

- The microphone keeps the EQ it had when the switch went ON. So set the microphone first, then
  switch ON and set AUX.
- Switching OFF makes AUX flat again and gives the knobs back to the microphone, which then takes
  their current position.
- The range is the microphone's: LOW ±12 dB at 100 Hz, HI ±12.5 dB at 10 kHz, middle = flat.
- AUX level, the AUX switch and BEAT FX on AUX come after the EQ. HI and LOW fully up add up to
  15 dB at the edges of the range: take the AUX level down if the master meter goes red.

## How
The stock mixer has a two-band equalizer object for the microphone only. The mod builds a second one
with rbp's own constructor and runs the AUX input through it. Two data words change, no code:

| Address (rbp 1.43) | Word | Hook |
|---|---|---|
| `0x3f54d8` | `AuxChannel` vtable `+8`, `update(int)` | equalizes the input block into a buffer of ours and lets the stock update read that one |
| `0x4020a4` | `TwoBandEqualizer` vtable `+44`, `volumeConvert(band, value)` | while ON, knob moves are not passed on to the microphone |

Stock parts used: constructor `0xa4a50`, `initResources` `0xa4cd4`, `execute` `0xa4328`, `assignReset`
`0xa4d84`, `MixerRouteMngr::getPlayEngineDataPointer` `0x6e2fc`. The knobs' positions are read from the
microphone's equalizer (`+0x10` HI, `+0x18` LOW), where rbp stores them in either state. The
install checks both words, the code and the channel objects, and refuses on any other firmware.
Log: `/dev/shm/auxeq-rt.log`.

After OFF the equalizer runs flat until its filters are empty and is then skipped.

## Tested
Bench (`../test-programs/auxbench.sh`: the unmodified rbp under `qemu-arm-static`, its own mixer objects, test tones
in, levels out), 23.12.2026, no failures:

- AUX follows both knobs exactly as the stock coefficient tables say (30 Hz to 16 kHz, four knob
  positions, error below 0.001 dB); the microphone's EQ does not move meanwhile.
- OFF is bit-exact stock, before the first use and after switching back.
- No clicks while switching and turning; 4000 random switches, knob moves and block sizes without
  a bad sample.

Emulator (the stock player with the all-mods stick): install, the row in UTILITY, the switch turned
there, the same curves on the running player, the dashboard row, the stick pulled with the switch ON
(words back to stock, the microphone takes the knobs' position), inserted again. The audio thread
needs about 1 to 6 percentage points of core 2 more with the EQ ON (short measurements).

Real RX2, 29.12.2026: works (no measurements).
