# Prebuilt image

`autoexec-combo.bin` — the ready-to-use XDJ-RX2 mod image:
**FLAC + 32-bit WAV playback + Low-Band TAP FX**, all on one stick.

## Use it

1. Copy `autoexec-combo.bin` to the **root of a FAT32 USB stick**.
2. **Rename it to exactly `autoexec.bin`** — the device only runs a file with that exact
   name.
3. With the **player already on and running**, insert the stick.

Remove the stick and **reboot** to go back to 100 % stock.

> ⚠️ **XDJ-RX2 firmware v1.43 only.** This image patches hard-coded addresses specific
> to v1.43 — do not use it on any other firmware. See the top-level
> [DISCLAIMER.md](../DISCLAIMER.md).

## Verify the download

```sh
shasum -a 256 -c SHA256SUMS.txt
```
