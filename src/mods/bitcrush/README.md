# bitcrush — a bitcrusher on a long press of DUB ECHO

Part of the all-mods stick (`../all-mods-stick`). UTILITY `BITCRUSH`, **starts OFF**. RAM only.

Idea, hook points and effect by **ethernet8023**
([pull request 3](https://github.com/floracerflipit/xdj-rx2-mod/pull/3)). The headphone delay of that
pull request is not part of this mod.

With the switch ON:

| Key / knob | What it does |
|---|---|
| DUB ECHO held 0.5 s | bitcrush on, the Sound Color FX in use goes off; held again: bitcrush off |
| DUB ECHO short | bitcrush off; if it is off already: DUB ECHO as usual, but on release |
| FILTER, SWEEP, NOISE | bitcrush off, that effect on |
| COLOR (per channel) | middle = dry; left = sample and hold, up to 64 samples; right = fewer bits, down to 2 |
| PARAMETER | how far COLOR goes at its end: left 4 / 34 / 64 samples, right 12 / 7 / 2 bits (at 0 / middle / full) |

The DUB ECHO key blinks at twice the stock rate while bitcrush is on. Master, booth, headphones and
the recording all get the crushed channels.

With the switch OFF, DUB ECHO reacts at once on the press, as in stock.

## How
Six functions get a jump at their start, each passes on to the stock code:

| Address (rbp 1.43) | Function | Hook |
|---|---|---|
| `0x32028c` | `KeyInput::getLongPressTime` | 500 ms for DUB ECHO (`0x50a5`) |
| `0x31cdb0` | `IKeyManager::onKey` | follows press and release; a short press acts on release |
| `0x31c8e4` | `IKeyManager::onLongPress` | switches bitcrush |
| `0x269388` | `MixerChInnards::onEv_ColorFxSW` | holds DUB ECHO back until the release; another effect ends bitcrush |
| `0x26668c` | `Mixer::checkLedStat` | the fast blinking |
| `0x07ed50` | `InputChannel::operateSoundColorFx` | crushes the block after the stock effect (CH1, CH2) |

rbp sends every press once per channel; the press is handled once. The effect itself is in
`crush_dsp.h`. Compared with the pull request it does not limit the signal at full scale (channels run
above it when the level is high) and it fades in and out over 6 ms.
Log: `/dev/shm/bitcrush-rt.log`.

## Tested
- `crush_dsp.h` on a computer: same output as the pull request's formula for 21 x 5 knob positions,
  bit-exact dry before and after, 200000 random blocks without a bad sample.
- Emulator, together with the twelve other mods (29.12.2026): long and short press, the change to and
  from every other effect, both sides of COLOR measured in a MASTER REC recording, the UTILITY switch while
  bitcrush runs, stock behaviour with the switch OFF, the stick pulled while bitcrush runs (all words
  back to stock, music goes on) and inserted again, inserted with both decks playing. Audio thread
  with two playing decks: 86-87 % of core 2 with and without the effect, no dropouts.

Real RX2, 29.12.2026: works (no measurements).
