# XDJ-RX2 Mod

A **reversible, RAM-only firmware mod** for the **Pioneer DJ XDJ-RX2** that adds three
things on a single USB stick:

- **FLAC playback** — load and play `.flac` files on the deck.
- **32-bit WAV playback** — play WAV files the stock firmware rejects (e.g. 32-bit
  int/float).
- **Low-Band TAP FX** — keep the **bass dry** on the BEAT FX, toggled by the otherwise
  unused **TAP** button.

Everything happens **in RAM only** — nothing is ever written to the device's flash.
**Reboot the player without the stick and you are back to 100 % stock.**

> ⚠️ **Please read [DISCLAIMER.md](DISCLAIMER.md) before using this.** Unofficial mod,
> no warranty, can freeze the player (power-cycle to recover). Not affiliated with
> Pioneer DJ / AlphaTheta.

---

## Compatibility

| | |
|---|---|
| Device | Pioneer DJ **XDJ-RX2** |
| Firmware | **v1.43** only — the prebuilt image is built against this version |
| Other firmware | ❌ **Not supported.** The mod patches functions at hard-coded addresses specific to v1.43. On any other firmware the offsets are wrong — do **not** use the prebuilt image; you would need to re-resolve the addresses first. |

---

## Quick start

1. Download **`autoexec.bin`** from the [Releases](../../releases) page (or from
   [`prebuilt/autoexec-combo.bin`](prebuilt/autoexec-combo.bin)).
2. Copy it to the **root of a FAT32-formatted USB stick**, with the filename exactly
   `autoexec.bin`.
3. With the **player already powered on and running**, insert the stick.
4. Use it:
   - **FLAC / WAV:** load a `.flac` or 32-bit `.wav` like any track. *(Raw `.flac`
     dropped in a USB folder may not show in the browser — the deck hides unknown
     extensions in a raw folder scan; import via rekordbox and they appear. `.wav`
     shows directly.)*
   - **TAP FX:** start any BEAT FX — the bass stays dry; press **TAP** to toggle the
     bass in/out of the effect.

**To undo:** remove the stick and **reboot** the player. Done — fully stock again.

Notes:
- Re-inserting the stick **without rebooting** is harmless: each hook detects it has
  already installed this boot (a per-hook marker in `/dev/shm`) and does **not**
  re-patch.
- To deliberately re-install (e.g. after an update), **reboot first**, then insert.
- A per-insert runtime log is written to `RX2_RUNTIME/` on the stick.

---

## What it does, in detail

### FLAC playback
`.flac` is routed through the deck's WAV reader and decoded with **dr_flac**. At
**44.1 / 48 kHz** (16/24-bit) playback is **lossless/bit-exact**. **Hi-res 88.2 /
96 kHz** (and 176.4 / 192) play too — the mod **downsamples them on the fly** (2:1 /
4:1 with a light anti-alias), because the RX2 engine itself only runs up to 48 kHz.
Waveform, cues, needle-drop and scratching all work.

### 32-bit WAV playback
The stock WAV reader only accepts **16/24-bit** PCM, so 32-bit WAV fails with `E-8395`.
The mod lets the stock reader keep handling 16/24-bit WAV unchanged and only takes over
the depths it **rejects** (e.g. 32-bit int/float), decoding them with **dr_wav**.

### Low-Band TAP FX
- **Default (TAP unlit):** the low band (~below 284 Hz) is **excluded** from all BEAT
  FX — the bass stays clean while the effect acts only on mids/highs. The split
  reconstructs the input sample-exactly, so a channel routed to the FX with no effect
  engaged is completely transparent.
- **TAP pressed (toggle):** stock behaviour — the effect processes the full band.
- The TAP button's original tempo-tap (manual BPM) is disabled while the mod is active.

The two audio paths patch **disjoint** functions, and a **per-hook install guard** makes
each one safe to re-insert (an already-installed hook is skipped; a failed one may
retry) — it never re-patches an already-patched prologue.

---

## How it works (short version)

The XDJ-RX2 runs a Linux player process called `rbp`. Restarting it freezes the deck on
this hardware, so instead the mod **injects into the already-running `rbp`** and
hot-patches it in RAM:

1. A tiny ARM **ptrace injector** attaches to the live `rbp`, makes it `dlopen()` two
   small shared libraries (the FLAC/WAV hook and the FX hook), and detaches — the player
   never stops.
2. Each library installs **prologue-detour hooks** (8-byte `LDR PC,[PC,#-4]` patches) on
   its target functions, with every `rbp` thread briefly stopped so the live audio/UI
   threads never see a torn instruction stream.

Because it is pure RAM patching, a reboot without the stick restores stock firmware.

📖 **Full technical deep-dive:** [`HANDOFF.md`](HANDOFF.md) (in German).

---

## Building from source

> **You must supply the Pioneer firmware and its decryption key yourself.** They are
> third-party proprietary property and are **deliberately not included** in this
> repository (see [NOTICE](NOTICE) and [`.gitignore`](.gitignore)). Extract both from
> the official XDJ-RX2 v1.43 firmware update that you obtain for your own device.

> ℹ️ **About `rx2-emulator/`:** despite the name, this is **not a runnable emulator**.
> It is the **build toolchain + reverse-engineering harness**: it compiles the hooks,
> packages the `autoexec.bin`, and resolves the firmware symbol addresses. End users
> don't need it.

The combo image is built from **two hooks** (both included as source):

- `rx2-emulator/mods/flac-playback/` — the FLAC + 32-bit WAV hook (`flac_hook.c` +
  vendored `dr_flac` / `dr_wav`).
- `rx2-emulator/mods/fx-lowband-tap/` — the Low-Band TAP FX hook (`fx_lowband_hook.c`)
  and the shared ARM ptrace injector (`inject.c`).
- `rx2-emulator/mods/combo-flac-fx/` — the loader (`autoexec.sh`) that injects both.

```sh
cd rx2-emulator
docker build -t rx2-emulator-rx2:latest .
# place your own aes256.key + extracted sysroot where the scripts expect them
# (see rx2-emulator/README.md and scripts/10-build-sysroot.sh)

# compile the FLAC/WAV hook (links against the device glibc 2.13 sysroot; GLIBC_2.4 only)
arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall \
    -o mods/flac-playback/flac_hook.so \
    mods/flac-playback/flac_hook.c mods/flac-playback/drflac_impl.c \
    mods/flac-playback/drwav_impl.c -Imods/flac-playback \
    -nodefaultlibs -Lbuild/sysroot/lib -Lbuild/sysroot/usr/lib \
    -Wl,-rpath-link,build/sysroot/lib -Wl,-rpath-link,build/sysroot/usr/lib \
    -l:libc.so.6 -lgcc

# (build the FX hook + injector likewise; see mods/fx-lowband-tap/README.md),
# then package the combo staging dir into the encrypted image
python3 -I tools/mkautoexec.py build mods/combo-flac-fx/staging <out>/autoexec.bin --key <your-aes256.key>
```

If you change a hook's `.c`, its exported `*_install()` offset can shift — read it back
with `arm-linux-gnueabi-nm -D <hook>.so | grep _install` and update the corresponding
`*_OFF` in `mods/combo-flac-fx/autoexec.sh`.

---

## Repository layout

```
.
├── prebuilt/
│   ├── autoexec-combo.bin        ← ready-to-use image (FLAC + 32-bit WAV + Low-Band TAP FX)
│   └── SHA256SUMS.txt
├── HANDOFF.md                    ← full technical documentation (German)
├── LICENSE  NOTICE  DISCLAIMER.md
└── rx2-emulator/                 ← build toolchain + RE harness (NOT a runnable emulator)
    ├── tools/                    ← mkautoexec.py (packaging), abipatch.py, cramfs_extract.py
    ├── scripts/                  ← build / run / mod-test scripts
    ├── shims/  bridge/  config/  ← RE harness bits
    └── mods/
        ├── flac-playback/        ← FLAC + 32-bit WAV hook (flac_hook.c + dr_flac/dr_wav)
        ├── fx-lowband-tap/       ← Low-Band TAP FX hook + the shared ptrace injector
        └── combo-flac-fx/        ← loader that injects both hooks
```

The compiled `.so` hooks, the `inject.bin` injector and the `dist/` image are build
outputs — they are **not** committed; rebuild from source, or grab the prebuilt image.

---

## License & credits

Licensed under the **Mozilla Public License, v. 2.0** — see [LICENSE](LICENSE).

- Crypto/delivery logic is derived from the
  [rx3-toolkit](https://github.com/Tratosca/rx3-toolkit) (also MPL-2.0).
- FLAC/WAV decoding uses **dr_flac** and **dr_wav** from
  [mackron/dr_libs](https://github.com/mackron/dr_libs) (public domain / MIT-0).

Full attribution in [NOTICE](NOTICE).

"Pioneer DJ" and "XDJ-RX2" are trademarks of their respective owners. This is an
independent, unofficial project, not affiliated with Pioneer DJ / AlphaTheta.
