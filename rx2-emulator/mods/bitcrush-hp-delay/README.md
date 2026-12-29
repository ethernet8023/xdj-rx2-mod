<!-- bitcrush-hp-delay -->
# bitcrush-hp-delay — DUB ECHO long-press bitcrush + headphone-only delay

Two live-RAM additions for XDJ-RX2 **firmware v1.43** (rbp), injected as a third
hook alongside FLAC/WAV and Low-Band TAP FX.

## What it does

### 1. Bitcrush FX — long-press DUB ECHO
- **Long-press the DUB ECHO Sound Color FX selector** (key `0x50a5`, 500 ms) to
  enable bitcrush. Enabling it replaces any active Sound Color FX (SCFX switched
  off) and turns on a per-channel virtual SCFX.
- While bitcrush is **ON**, the **DUB ECHO LED (ID `0x29`) flashes at double the
  stock blink rate** (125 ms period instead of 250 ms) as the on/off indicator.
- **Press DUB ECHO once** while bitcrush is ON to disable bitcrush (SCFX stays
  off). While bitcrush is OFF, short-press DUB ECHO selects/toggles the Dub Echo
  Sound Color FX as stock (the normal toggle is deferred until key release, so a
  long press never changes the selected SCFX).
- **Pressing Filter/Sweep/Noise** while bitcrush is ON turns bitcrush off and
  selects that Sound Color FX.
- **Controls** (per channel, matching SCFX): per-channel **amount** knob
  (`ColorKnob`) is bipolar, center = dry/off: left = sample-rate crush /
  sample-and-hold ("crush down"), right = bit-depth crush / quantization ("crush up").
  **Min-max** knob (`CfxParameterKnob`) scales the crush range: 0 = max hold 4× /
  12-bit floor, 0.5 = max hold ~34× / 9-bit floor, 1 = max hold 64× / 2-bit floor. Knob values are read from the current SoundColorFx object
  (`InputChannel+0x28`, +0x10 amount, +0x14 parameter).
- Audio is processed **per channel** after `InputChannel::operateSoundColorFx`
  (stock SCFX is Off), so each channel's amount knob independently affects that
  channel and both master and headphone mixes receive the crushed channels.
- No allocation, logging or syscalls in the audio path; bitcrush state is a few
  bytes per channel.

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
| `0x0031cdb0` | `uif::IKeyManager::onKey()` — observe release; short DUB ECHO disables bitcrush or performs deferred DubEcho SCFX toggle | `f04f2de9 0140a0e1` |
| `0x0031c8e4` | `uif::IKeyManager::onLongPress()` — enable/disable bitcrush on key `0x50a5`, turn SCFX off on enable; consume | `f8452de9 0380a0e1` |
| `0x00269388` | `ui::MixerChInnards::onEv_ColorFxSW()` — defer DubEcho SCFX toggle; other SCFX disables bitcrush | `f8452de9 0050a0e1` |
| `0x0026668c` | `ui::Mixer::checkLedStat()` — force DUB ECHO LED (ID `0x29`) blink 125 ms when ON | `f04f2de9 0050a0e1` |
| `0x0005cbac` | `mixerengine::HeadPhone::update(int,int)` — headphone-only delay on out[1] | `70402de9 0240a0e1` |
| `0x0007ed50` | `InputChannel::operateSoundColorFx(Float2*,int)` — per-channel bitcrush | `f8452de9 028b2ded` |

Exported install entry: **`crush_install` @ `0x186c`**.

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
