# combo-flac-fx — FLAC playback, Beat-FX low-band, bitcrush + headphone delay in one stick

One `autoexec.bin` that live-injects ALL hooks into the running `rbp`:

| Mod | what it does | patches (rbp v1.43) | install fn |
|-----|--------------|---------------------|-----------|
| FLAC playback + 32-bit WAV | makes `.flac` loadable/playable (WAV reader + dr_flac); also plays WAV bit depths the native reader rejects — e.g. 32-bit int/float — via dr_wav (16/24-bit WAV stays 100% native) | endswith `0x44098`, analyze `0x39c28`, fileRead `0x398f0`, dtorD2 `0x39fd8`, dtorD0 `0x3a054` | `flac_install` @ `0x32ec` |
| Beat-FX low-band | band-limited beat effect / TAP behaviour | operateBeatEffect `0x72cc4`, onEv_Tap `0x2e9cf4` | `fx_install` @ `0x0d28` |
| Bitcrush + headphone delay | long-press DUB ECHO enables per-channel bitcrush (DUB ECHO LED flashes 2× fast while ON; short press DUB ECHO disables it; Filter/Sweep/Noise switch away from it; amount knob left = sample-rate crush / right = bit-depth crush, center off; min-max = crush range); headphone-only delay from `hpdelay.ms` | getLongPressTime `0x32028c`, onKey `0x31cdb0`, onLongPress `0x31c8e4`, onEv_ColorFxSW `0x269388`, checkLedStat `0x26668c`, HeadPhone::update `0x5cbac`, InputChannel::operateSoundColorFx `0x7ed50` | `crush_install` @ `0x186c` |

All three hooks patch **disjoint** functions, so they coexist. RAM-only, no write to the device,
no `rbp` restart. **Reboot without the stick = stock player** (all mods gone). No brick risk —
worst case `rbp` crashes and a power-cycle restores stock.

## Use
1. Copy `dist/autoexec.bin` (or `prebuilt/autoexec-combo.bin` renamed to `autoexec.bin`) to the
   **root** of a USB stick.
2. Put `.flac` files in a normal music folder on the same stick (for the FLAC part).
3. **Headphone delay (optional):** put a file named `hpdelay.ms` in the **root** of the stick
   containing an integer number of milliseconds (`0`–`500`); e.g. `50`. Missing or `0` = bypass.
   Master and booth outputs are never delayed. The value is read when the hook is injected:
   to change it later, edit the file, reboot and re-insert the stick.
4. RX2 **already running** → insert the stick. Hooks inject sequentially (FLAC → FX → CRUSH).
5. **Bitcrush:** long-press DUB ECHO (≈500 ms) to enable bitcrush; while ON the DUB ECHO LED
   flashes at double the normal rate (125 ms period). Turn the per-channel amount knob left of center for
   sample-rate crush or right of center for bit-depth crush, and min-max for crush
   depth/range. A short press
   of DUB ECHO disables bitcrush; pressing Filter/Sweep/Noise also turns bitcrush off and selects
   that effect. When bitcrush is off, short-press DUB ECHO acts as stock Dub Echo.
6. Logs land in `RX2_RUNTIME/` on the stick: `flac-fx-combo.log` (loader),
   `flac-rt.log` + `fxlowband-rt.log` + `crushdelay-rt.log` (per-hook runtime). Re-insert the
   stick to refresh them.

## Build
Staging holds `autoexec.sh` + `inject.bin` + `flac_hook.so` + `fx_lowband_hook.so` +
`bitcrush_delay_hook.so`.
```sh
docker run --rm -v "$PWD/rx2-emulator":/work -w /work rx2-emulator-rx2:latest \
  python3 tools/mkautoexec.py build mods/combo-flac-fx/staging mods/combo-flac-fx/dist/autoexec.bin \
  --key build/sysroot/usr/local/pdj/aes256.key
```
If you rebuild any hook and its `*_install` offset moves, update `FLAC_OFF` / `FX_OFF` /
`CRUSH_OFF` at the top of `autoexec.sh` and rebuild. SHA-256 of the current prebuilt
`prebuilt/autoexec-combo.bin`:
`2f19fb2ea9e2b9ec60e6df504114431451979a0c698e3b17f021365b7453c36a`.
