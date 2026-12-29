# tempo-bpm-snap — the tempo fader lands on whole BPM

Part of the all-mods stick (`../all-mods-stick`). UTILITY `TEMPO BPM SNAP`, **starts OFF**. RAM only.

With the switch ON, moving a deck's tempo fader sets the tempo whose BPM is the whole number
nearest to the fader position. A 128.00 BPM track goes 128 → 129 → 130 as the fader moves; each
value holds over about 1 BPM of fader travel, so the fader "clicks" from one whole BPM to the
next. The BPM display reads 129.0, 130.0, … The tempo is the smallest tempo step at or above the
whole BPM with 0.003 BPM to spare, because the player's own figure can come out ~0.002 BPM low (the display cuts to 0.1 BPM, and one step is under 0.1 BPM up to ~200 BPM at ±10/±16 %
and ~500 BPM at ±6 %).

Stock behaviour stays when:
- the switch is OFF;
- TEMPO RANGE is WIDE (±100 %, 0.5 % steps: too coarse for whole BPM);
- the track has no BPM yet (not analysed by rekordbox and not detected);
- SYNC is on (rbp ignores the fader then anyway).

At the ends of the range the tempo stays on the last whole BPM inside the range.

## How
The fader reaches the engine through `playengine::PlayEngine::setTempoSlider(ch, pos)`
(`0x5f638`) → `Player::setTempoSlider` (`0x84114`) → `Tempo::setSliderPosition` (`0x97750`),
which computes `trunc(pos × range × 100 / step) × step` in 0.01 % units (range table `0x3f9ae8`:
±6 % step 0.02 %, ±10 / ±16 % step 0.05 %, WIDE step 0.5 %). The hook replaces
`PlayEngine::setTempoSlider` (a tiny function; its prologue loads a PC-relative literal, so it gets
no trampoline), moves `pos` to the position of the snapped step and calls `Player::setTempoSlider`.
The track's BPM comes from `UiGetPlayOrgnalBpm(deck)` (`0xe74c8`, BPM × 100), the range from
`Player+0xe84 → Tempo+8`. The install checks the function's first two words and the range table,
and refuses on any other firmware.

Pulling the stick restores the stock words (`../shared-code/rx2reg.c`). Log: `/dev/shm/temposnap-rt.log`
(first 40 snaps), copied to `RX2_RUNTIME/temposnap-rt.log` on the next insert.

## Tested (emulator, rbp 1.43)
Track 134.05 BPM, range ±10 %: the display read 135.0, 136.0 (+1.50 %), 131.0 (−2.25 %), 126.0
(−6.00 %); neighbouring fader positions landed on the same value. UTILITY shows the switch.
