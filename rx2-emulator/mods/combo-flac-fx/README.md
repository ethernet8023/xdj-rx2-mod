# combo-flac-fx — FLAC playback **and** Beat-FX low-band in one stick

One `autoexec.bin` that live-injects BOTH hooks into the running `rbp`:

| Mod | what it does | patches (rbp v1.43) | install fn |
|-----|--------------|---------------------|-----------|
| FLAC playback + 32-bit WAV | makes `.flac` loadable/playable (WAV reader + dr_flac); also plays WAV bit depths the native reader rejects — e.g. 32-bit int/float — via dr_wav (16/24-bit WAV stays 100% native) | endswith `0x44098`, analyze `0x39c28`, fileRead `0x398f0`, dtorD2 `0x39fd8`, dtorD0 `0x3a054` | `flac_install` @ `0x30ac` |
| Beat-FX low-band | band-limited beat effect / tap behaviour | operateBeatEffect `0x72cc4`, onEv_Tap `0x2e9cf4` | `fx_install` @ `0x0d28` |

The two patch **disjoint** functions, so they coexist. RAM-only, no write to the device, no `rbp`
restart. **Reboot without the stick = stock player** (both mods gone). No brick risk — worst case
`rbp` crashes and a power-cycle restores stock.

## Use
1. Copy `dist/autoexec.bin` to the **root** of a USB stick.
2. Put `.flac` files in a normal music folder on the same stick (for the FLAC part).
3. RX2 **already running** → insert the stick. Both hooks inject (FLAC first, then FX).
4. Logs land in `RX2_RUNTIME/` on the stick: `flac-fx-combo.log` (loader),
   `flac-rt.log` + `fxlowband-rt.log` (per-hook runtime). Re-insert the stick to refresh them.

## Build
Staging holds `autoexec.sh` + `inject.bin` + `flac_hook.so` + `fx_lowband_hook.so`.
```sh
docker run --rm -v "$PWD/rx2-emulator":/work -w /work rx2-emulator-rx2:latest \
  python3 tools/mkautoexec.py build mods/combo-flac-fx/staging mods/combo-flac-fx/dist/autoexec.bin \
  --key build/sysroot/usr/local/pdj/aes256.key
```
If you rebuild either hook and its `*_install` offset moves, update `FLAC_OFF` / `FX_OFF` at the
top of `autoexec.sh` and rebuild. SHA-256 of the current `dist/autoexec.bin`:
`246479f790719deef42cccf815109f6158ce55da4d2273a94c60b2c97cb50cc5`.
