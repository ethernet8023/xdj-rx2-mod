# XDJ-RX2 Low-Band TAP Mod

A reversible, RAM-only firmware mod for the **Pioneer DJ XDJ-RX2** that keeps the
**bass dry** on the BEAT FX and turns the otherwise-unused **TAP** button into a
toggle for it.

- **Default (TAP unlit):** the low band (~below 284 Hz) is **excluded** from all
  BEAT FX — the bass stays clean and punchy while echo / reverb / etc. only act on
  the mids and highs.
- **TAP pressed (toggle):** stock behaviour — the effect processes the **full band**
  again.
- The TAP button's original tempo-tap (manual BPM) function is **disabled** while
  the mod is active (it would otherwise fire on every press).

Everything happens **in RAM only**. Nothing is ever written to the device's flash.
**Reboot the player without the stick and you are back to 100 % stock.**

> ⚠️ **Please read [DISCLAIMER.md](DISCLAIMER.md) before using this.** Unofficial
> mod, no warranty, can freeze the player (power-cycle to recover). Not affiliated
> with Pioneer DJ / AlphaTheta.

---

## Compatibility

| | |
|---|---|
| Device | Pioneer DJ **XDJ-RX2** |
| Firmware | **v1.43** (the prebuilt image is built against this version only) |
| Other firmware | ❌ **Not supported.** The mod patches functions at hard-coded addresses that are specific to v1.43. On any other firmware the offsets are wrong — do **not** flash the prebuilt image; you would need to re-resolve all addresses first. |

---

## Quick start (use the prebuilt image)

1. Download **`autoexec.bin`** from the [Releases](../../releases) page (or from the
   root of this repo).
2. Copy it to the **root of a FAT32-formatted USB stick**, with the filename exactly
   `autoexec.bin`.
3. With the **player already powered on and running**, insert the stick.
4. Start any BEAT FX and listen: the bass now stays dry. Press **TAP** to toggle the
   bass in/out of the effect.

**To undo:** remove the stick and **reboot** the player. Done — fully stock again.

Notes:
- Re-inserting the stick **without rebooting** is harmless: the loader detects it has
  already installed this boot (a marker in `/dev/shm`) and does nothing.
- To deliberately re-install (e.g. after editing), **reboot first**, then insert.

---

## How it works (short version)

The XDJ-RX2 runs a Linux player process called `rbp`. Instead of restarting it
(which freezes the deck on this hardware), the mod **injects into the already-running
`rbp`** and hot-patches two functions in RAM:

1. A tiny ARM **ptrace injector** attaches to the live `rbp`, makes it `dlopen()` a
   small shared library, and detaches — the player never stops.
2. That library installs two **prologue-detour hooks**:
   - `operateBeatEffect(...)` — splits each audio block into a low band and a
     complementary high band (`high = input − low`, so the two sum back to the exact
     input), runs the deck's own effect on the high band, then adds the dry low band
     back. Because the split reconstructs the input sample-exactly, routing a channel
     to the FX with **no** effect engaged is completely transparent (no level change).
   - `onEv_Tap(...)` — toggles the low-band flag (debounced) and consumes the event,
     which is what disables the stock tempo-tap.

All patching is done with every `rbp` thread briefly stopped, so the live audio/UI
threads never see a torn instruction stream.

📖 **Full technical deep-dive:** [`HANDOFF.md`](HANDOFF.md) (in German) documents the
entire reverse-engineering journey, the hook map, the delivery/crypto chain, and
every dead end along the way.

---

## Building from source

> **You must supply the Pioneer firmware and its decryption key yourself.** They are
> third-party proprietary property and are **deliberately not included** in this
> repository (see [NOTICE](NOTICE) and [`.gitignore`](.gitignore)). You can extract
> both from the official XDJ-RX2 v1.43 firmware update that you obtain for your own
> device.

> ℹ️ **About `rx2-emulator/`:** despite the name, this is **not a runnable emulator**
> — it cannot boot the player (no audio/GUI, and QEMU cannot emulate the cross-process
> ptrace injection). It is the **build toolchain + reverse-engineering harness**: it
> compiles the hook, packages the `autoexec.bin`, and holds the scripts used to resolve
> the firmware symbol addresses (`scripts/resolve_syms.py`) and to prove the hook builds
> and attaches headless (`scripts/41-fx-attach-test.sh`). End users don't need it; it's
> here for anyone who wants to rebuild or extend the mod.

The build runs in a Docker container (see [`rx2-emulator/`](rx2-emulator/)):

```sh
cd rx2-emulator
docker build -t rx2-emulator-rx2:latest .
# place your own aes256.key + extracted sysroot where the scripts expect them
# (see rx2-emulator/README.md and scripts/10-build-sysroot.sh)
```

Compile the hook and build the encrypted image:

```sh
# compile the in-RAM hook (ARM, against the device glibc 2.13 sysroot)
arm-linux-gnueabi-gcc -shared -fPIC -O2 -fvisibility=hidden \
    --sysroot=build/sysroot \
    -o mods/fx-lowband-tap/fx_lowband_hook.so \
    mods/fx-lowband-tap/fx_lowband_hook.c

# build the ptrace injector (static), then fix its ELF ABI note for the 3.0 kernel
arm-linux-gnueabi-gcc -static -O2 -o mods/fx-lowband-tap/inject \
    mods/fx-lowband-tap/inject.c
python3 -I tools/abipatch.py mods/fx-lowband-tap/inject

# package the staging dir into the encrypted autoexec.bin
python3 -I tools/mkautoexec.py build <staging-dir> autoexec.bin
```

If you change `fx_lowband_hook.c`, the exported `fx_install()` offset can shift —
read it back with `arm-linux-gnueabi-readelf -sW fx_lowband_hook.so` and update
`FXINSTALL_OFF` in `mods/fx-lowband-tap/autoexec-hook-stage2.sh` accordingly.

---

## Repository layout

```
.
├── autoexec.bin                 ← ready-to-use image (also a Release asset)
├── HANDOFF.md                   ← full technical documentation (German)
├── LICENSE  NOTICE  DISCLAIMER.md
└── rx2-emulator/                ← build toolchain + RE harness (NOT a runnable emulator)
    ├── tools/                   ← mkautoexec.py (packaging), abipatch.py, cramfs_extract.py
    ├── scripts/                 ← build / run / mod-test scripts
    ├── shims/  bridge/  config/ ← emulator harness (framebuffer/control shims, etc.)
    └── mods/
        └── fx-lowband-tap/      ← THE MOD
            ├── fx_lowband_hook.c          ← the in-RAM audio hook (band split + TAP)
            ├── inject.c                   ← the ARM ptrace injector
            ├── probe.c                    ← do-nothing probe (injection self-test)
            ├── autoexec-hook-stage2.sh    ← the loader (current entry point)
            ├── autoexec-inject-stage1.sh  ← stage-1 injection-only test loader
            ├── autoexec-dump.sh           ← harvest the runtime log from the device
            └── autoexec.sh                ← retired LD_PRELOAD/restart approach (kept for reference)
```

---

## License & credits

Licensed under the **Mozilla Public License, v. 2.0** — see [LICENSE](LICENSE).

Parts of the crypto/delivery logic are derived from the
[rx3-toolkit](https://github.com/Tratosca/rx3-toolkit) (also MPL-2.0) — thank you to
its authors. Full attribution in [NOTICE](NOTICE).

"Pioneer DJ" and "XDJ-RX2" are trademarks of their respective owners. This is an
independent, unofficial project, not affiliated with Pioneer DJ / AlphaTheta.
