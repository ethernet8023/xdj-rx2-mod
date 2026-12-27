<!-- bitcrush-hp-delay -->
# bitcrush-hp-delay — DUB ECHO long-press bitcrush + headphone-only delay

Two live-RAM additions for XDJ-RX2 **firmware v1.43** (rbp), injected as a third
hook alongside FLAC/WAV and Low-Band TAP FX.

## What it does

### 1. Bitcrush FX — long-press DUB ECHO
- **Long-press the DUB ECHO Sound Color FX selector** (key `0x50a5`, 500 ms) to
  toggle bitcrush on/off.
- **Short-press DUB ECHO still selects/toggles the Dub Echo Sound Color FX** as
  stock (the normal toggle is deferred until key release, so a long press never
  changes the selected Sound Color FX).
- While bitcrush is **ON**, the **DUB ECHO LED flashes at double the stock blink
  rate** (125 ms period instead of 250 ms) as the on/off indicator.
- Audio: 16× sample-and-hold + 8-bit quantization applied to the final master,
  booth and headphone output buffers (all three independent stereo streams).
  Tunable at compile time with `RX2_CRUSH_HOLD` / `RX2_CRUSH_BITS`.
- No allocation, logging or syscalls in the audio callback; the bitcrush state is
  a few bytes per output bus.

### 2. Headphone-only configurable delay
- The RX2 has **three independent stereo output streams**: master (output slot 0),
  headphone (slot 1), booth (slot 2). This mod delays **only the final headphone
  stream** in `mixerengine::HeadPhone::update()` (output slot 1 → headphone DAC);
  **master and booth are untouched**.
- Config is an integer in **milliseconds**, `0..500`, read from **`hpdelay.ms` on
  the USB stick root** (next to `autoexec.bin`). Missing file or `0` = bypass.
  The loader writes `/dev/shm/rx2-hpdelay.cfg`; the hook reads it once when
  injected, so **change the file and reboot + re-insert** to pick a new delay.
- Delay state is a static 32768-frame `Float2` ring (256 KiB) pre-faulted in the
  constructor; the audio hook touches only the ring and an integer index.
- Delay is applied after the stock headphone mix/SRC, in-place; the very first
  block after enabling has zeros in the ring (brief start-up silence equal to the
  configured delay).

Both features are **RAM-only and reversible**: reboot without the stick = stock.
The hook patches functions disjoint from the FLAC/WAV and Low-Band TAP hooks, so
all three hooks coexist. One install per boot (loader uses a `/dev/shm` marker).

## Runtime log
`/dev/shm/crushdelay-rt.log` (harvested to `RX2_RUNTIME/crushdelay-rt.log` on the
stick on every insert) records constructor config, detour-engine self-test and
bitcrush toggles. The loader log is `RX2_RUNTIME/flac-fx-combo.log`.

## Hook map (rbp v1.43, ET_EXEC runtime == link, all ARM)

| Address | Symbol / role | First 8 bytes (PIC-safe) |
|---|---|---|
| `0x0032028c` | `ui::KeyInput::getLongPressTime()` — return 500 ms for key `0x50a5` | `b830d0e1 202104e3` |
| `0x0031cdb0` | `uif::IKeyManager::onKey()` — observe release; perform deferred short DUB ECHO toggle | `f04f2de9 0140a0e1` |
| `0x0031c8e4` | `uif::IKeyManager::onLongPress()` — toggle bitcrush on key `0x50a5`; consume | `f8452de9 0380a0e1` |
| `0x00269388` | `ui::MixerChInnards::onEv_ColorFxSW()` — defer DubEcho SCFX toggle (EvType 2) | `f8452de9 0050a0e1` |
| `0x0026668c` | `ui::Mixer::checkLedStat()` — force DUB ECHO LED (ID `0x2b`) blink 125 ms when ON | `f04f2de9 0050a0e1` |
| `0x0005cbac` | `mixerengine::HeadPhone::update(int,int)` — headphone-only delay on out[1] | `70402de9 0240a0e1` |
| `0x00046a3c` | `djengine::DjEngineIF::audioDeviceIOCallback()` — bitcrush out[0..2] | `f0472de9 0390a0e1` |

Exported install entry: **`crush_install` @ `0x11d0`**.

## Build

```sh
docker run --rm -v "$PWD/rx2-emulator":/work -w /work/rx2-emulator rx2-emulator-rx2:latest \
  arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall -Wextra \
    -o mods/bitcrush-hp-delay/bitcrush_delay_hook.so \
    mods/bitcrush-hp-delay/bitcrush_delay_hook.c \
    -nodefaultlibs -L/work/build/sysroot/lib -L/work/build/sysroot/usr/lib \
    -Wl,-rpath-link,/work/build/sysroot/lib:/work/build/sysroot/usr/lib \
    -l:libc.so.6 -lgcc
arm-linux-gnueabi-nm -D --defined-only mods/bitcrush-hp-delay/bitcrush_delay_hook.so | grep crush_install
```
If the `crush_install` offset changes, update `CRUSH_OFF` in
`mods/combo-flac-fx/autoexec.sh`.

## Status
Statically verified against the v1.43 firmware (addresses/prologues/disassembly),
compiled against the device glibc 2.13 sysroot, and the encrypted combo image
passes the ISO/round-trip verifier. **Audio/LED/long-press behaviour is not yet
confirmed on a real RX2** — test long-press vs short-press, LED double blink,
bitcrush sound, headphone-only delay (with `hpdelay.ms`), and rbp survival.
