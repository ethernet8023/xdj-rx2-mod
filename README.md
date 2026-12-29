# XDJ-RX2 Mod

A **reversible, RAM-only firmware mod** for the **Pioneer DJ XDJ-RX2** that adds these
features on a single USB stick:

- **FLAC playback** — load and play `.flac` files on the deck.
- **32-bit WAV playback** — play WAV files the stock firmware rejects (e.g. 32-bit
  int/float).
- **Low-Band TAP FX** — keep the **bass dry** on the BEAT FX, toggled by the otherwise
  unused **TAP** button.
- **Bitcrush FX** — **long-press DUB ECHO** (~0.5 s) to enable a per-channel bitcrush
  Sound Color FX (knobs: per-channel amount knob is bipolar from center = off: left = sample-rate crush (sample-and-hold), right = bit-depth crush (quantization); min-max = crush range/depth). While ON, the DUB ECHO LED flashes at **double** the
  stock blink rate. Short-press DUB ECHO disables bitcrush; pressing Filter/Sweep/
  Noise switches from bitcrush to that effect.
- **Headphone-only delay** — configurable **0–500 ms** delay on the **headphone**
  output only (master and booth are untouched), set via an optional `hpdelay.ms`
  file (integer milliseconds, `0` = bypass) on the stick root.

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
   - **Bitcrush:** long-press **DUB ECHO** (~0.5 s) to turn bitcrush on (while ON the
     DUB ECHO LED flashes at double the normal rate). Turn the per-channel amount
     knob left of center for sample-rate crush (sample-and-hold) or right of center for
     bit-depth crush (quantization), and the min-max knob for crush depth/range. A short press of DUB ECHO turns bitcrush off; pressing
     Filter/Sweep/Noise also turns bitcrush off and selects that effect. When
     bitcrush is off, short-press DUB ECHO acts as stock Dub Echo.
   - **Headphone delay (optional):** put `hpdelay.ms` in the root of the stick next to
     `autoexec.bin`, containing an integer number of milliseconds (`0`–`500`; e.g.
     `50`). Missing or `0` = bypass. Change it by editing the file, rebooting, and
     re-inserting the stick.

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

### Bitcrush FX (DUB ECHO long-press)
- **Long-press the DUB ECHO Sound Color FX selector** (~500 ms) to enable bitcrush;
  it replaces the active Sound Color FX (SCFX is switched off). While bitcrush is ON,
  the DUB ECHO LED (ID `0x29`) is forced to blink at **125 ms period** (half the
  stock 250 ms period = double rate).
- **Press DUB ECHO once** while bitcrush is ON to disable it (SCFX stays off). While
  bitcrush is OFF, short-press DUB ECHO selects/toggles Dub Echo as stock.
- **Pressing Filter/Sweep/Noise** while bitcrush is ON turns bitcrush off and switches
  to that Sound Color FX.
- Controls (like other SCFX, per channel): **per-channel amount knob** (`ColorKnob`)
  is bipolar with center = off/dry: turn **left** for sample-rate crush / sample-and-hold
  ("crush down"), turn **right** for bit-depth crush / quantization ("crush up").
  **Min-max knob** (`CfxParameterKnob`) scales the crush range: 0 = max hold 4× /
  12-bit floor, 0.5 = max hold ~34× / 9-bit floor, 1 = max hold 64× / 2-bit floor.
- Bitcrush is applied per channel in `InputChannel::operateSoundColorFx` (after the
  stock SCFX, which is Off), so both master and headphone mixes get each channel's
  crushed signal and the per-channel amount knob works independently on left/right
  decks.
- The normal short-press DUB ECHO Sound Color FX toggle is deferred to key release,
  so a long press never changes the selected Sound Color FX.

### Headphone-only delay
- The RX2 drives **three independent stereo DAC streams** (master, headphone, booth).
  This mod delays **only the final headphone stream** (`mixerengine::HeadPhone::update`
  → output slot 1 / headphone DAC); master and booth are unaffected.
- **Configuration:** optional `hpdelay.ms` in the USB root next to `autoexec.bin`,
  containing integer milliseconds `0`–`500` (`0` or missing = bypass). The loader
  writes `/dev/shm/rx2-hpdelay.cfg`; the hook reads it when injected, so to change it
  reboot and re-insert the stick.
- Delay uses a static 256 KiB ring (32768 `Float2` frames), pre-faulted at init; the
  audio hook does no allocation or syscalls. The first block after enabling has zeros
  in the ring (brief start-up silence of one delay length).

All three hooks patch **disjoint** functions, and a **per-hook install guard** makes
each one safe to re-insert (an already-installed hook is skipped; a failed one may
retry) — it never re-patches an already-patched prologue.

---

## How it works (short version)

The XDJ-RX2 runs a Linux player process called `rbp`. Restarting it freezes the deck on
this hardware, so instead the mod **injects into the already-running `rbp`** and
hot-patches it in RAM:

1. A tiny ARM **ptrace injector** attaches to the live `rbp`, makes it `dlopen()` three
   small shared libraries (FLAC/WAV, Low-Band FX, and Bitcrush + headphone delay), and
   detaches — the player never stops.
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

The combo image is built from **three hooks** (all included as source):

- `rx2-emulator/mods/flac-playback/` — the FLAC + 32-bit WAV hook (`flac_hook.c` +
  vendored `dr_flac` / `dr_wav`).
- `rx2-emulator/mods/fx-lowband-tap/` — the Low-Band TAP FX hook (`fx_lowband_hook.c`)
  and the shared ARM ptrace injector (`inject.c`).
- `rx2-emulator/mods/bitcrush-hp-delay/` — the DUB ECHO long-press bitcrush + LED +
  headphone-only delay hook (`bitcrush_delay_hook.c`).
- `rx2-emulator/mods/combo-flac-fx/` — the loader (`autoexec.sh`) that injects all
  three and writes the hpdelay config.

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

# (build the FX hook + injector likewise; see mods/fx-lowband-tap/README.md;
#  build the bitcrush/delay hook per mods/bitcrush-hp-delay/README.md),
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
│   ├── autoexec-combo.bin        ← ready-to-use image (FLAC/WAV + Low-Band TAP FX + Bitcrush/Headphone delay)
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
        ├── bitcrush-hp-delay/    ← DUB ECHO long-press bitcrush + headphone-only delay hook
        └── combo-flac-fx/        ← loader that injects all three hooks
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
