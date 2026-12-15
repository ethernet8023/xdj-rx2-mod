# Combo — FLAC + 32-bit WAV + Low-Band TAP FX

One image that bundles all three mods. **RAM-only** and **fully reversible** — reboot
without the stick and you are back to 100 % stock.

### What's included
- **FLAC playback** — load and play `.flac`. At **44.1 / 48 kHz** (16/24-bit) it's
  **lossless/bit-exact**; **88.2 / 96 kHz** (and 176.4 / 192) play via **on-the-fly
  downsampling** (the RX2 engine only runs up to 48 kHz). Waveform, cues, needle-drop and
  scratching work.
- **32-bit WAV playback** — plays WAV bit depths the stock reader rejects with `E-8395`
  (e.g. 32-bit int/float) via **dr_wav**; 16/24-bit WAV stays 100 % native.
- **Low-Band TAP FX** — keeps the bass dry on the BEAT FX; the **TAP** button toggles the
  low band in/out of the effect.

Hardened with a **per-hook install guard** — safe to re-insert, never re-patches.

### Install
Copy **`autoexec.bin`** (the attached image, renamed) to the root of a **FAT32** stick
and insert it while the player is **running**.

> Tip: raw `.flac` files dropped in a USB folder may not appear in the browser (the deck
> hides unknown extensions in a raw folder scan) — import them via rekordbox and they
> show. `.wav` files show directly.

### Compatibility
**XDJ-RX2, firmware v1.43 only.** The image patches hard-coded addresses specific to
v1.43 — do not use it on any other firmware.

### Checksum (SHA-256)
```
e54e66514e75dfbc050a235657b486d88e0d22594416f68f3afea1a2a4e8b2a0  autoexec.bin
```

Unofficial mod — no warranty, can freeze the player (power-cycle to recover). Not
affiliated with Pioneer DJ / AlphaTheta. See DISCLAIMER.md.
