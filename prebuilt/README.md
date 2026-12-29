# Prebuilt image

`autoexec-combo.bin` — the ready-to-use XDJ-RX2 mod image:
**FLAC + 32-bit WAV playback + Low-Band TAP FX + DUB ECHO long-press Bitcrush +
headphone-only delay**, all on one stick.

## Use it

1. Copy `autoexec-combo.bin` to the **root of a FAT32 USB stick**.
2. **Rename it to exactly `autoexec.bin`** — the device only runs a file with that exact
   name.
   - Optional: put **`hpdelay.ms`** in the root of the stick containing an integer
     milliseconds value `0`–`500` (e.g. `50`) for the headphone-only delay. Missing
     or `0` = bypass; master and booth are untouched.
3. With the **player already on and running**, insert the stick.
4. Long-press **DUB ECHO** (~0.5 s) to enable bitcrush; while ON its LED flashes at
   double the normal blink rate. Per-channel amount knob (center = off): left = sample-rate crush,
   right = bit-depth crush; min-max knob = crush depth/range. Short-press DUB ECHO disables bitcrush;
   pressing Filter/Sweep/Noise also disables bitcrush and selects that effect. When
   bitcrush is off, short-press DUB ECHO acts as stock Dub Echo.

Remove the stick and **reboot** to go back to 100 % stock.

> ⚠️ **XDJ-RX2 firmware v1.43 only.** This image patches hard-coded addresses specific
> to v1.43 — do not use it on any other firmware. See the top-level
> [DISCLAIMER.md](../DISCLAIMER.md).

## Verify the download

```sh
shasum -a 256 -c SHA256SUMS.txt
```
