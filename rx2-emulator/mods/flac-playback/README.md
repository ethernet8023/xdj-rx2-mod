# flac-playback — play FLAC files on the XDJ-RX2

**Status: v0, device-UNVERIFIED.** It compiles clean, links against the device glibc (2.13),
and reuses the live-injection mechanism that the [fx-lowband-tap](../fx-lowband-tap) mod
proved on real hardware. What is *not* yet proven is the FLAC-specific behaviour — that has to
be tested on a real RX2 (I can't run `rbp` here). See **DESIGN.md §6** for the exact list.

Licence: MPL-2.0 (derived from the RX3 toolkit injection path). Decoder: `dr_flac` v0.13.5
(public-domain / MIT-0, `thirdparty/dr_flac.h`).

## What it does
Makes plain-USB folder browsing show `.flac` files (normally hidden as "unsupported") and
decodes them on the fly through the player's own linear-PCM path. No rekordbox needed; this is
for the **USB folder browser**.

RAM-only and reversible: it never writes to the deck. **Reboot without the stick = stock player.**

## How it works (one paragraph)
Three in-RAM detours on the live `rbp` (v1.43): `DBSA_file_type_check` returns the WAV
type-code for `.flac`/`.fla` (so the file is indexed + routed to the WAV reader);
`FileReadWav::analyze` recognises the `fLaC` file and fills samplerate/channels/length from the
FLAC header; `FileReadWav::fileRead` decodes FLAC → the stereo-float the engine wants. Full
reverse-engineering + addresses/offsets are in **DESIGN.md**.

## Files
- `flac_hook.c` / `drflac_impl.c` — the hook + decoder TU
- `flac_hook.so` — built hook (ARM, exports `flac_install` @ `0x17b8`)
- `autoexec.sh` — live-inject loader (entry script)
- `inject` — ptrace injector (ARM, reused from fx-lowband-tap)
- `dist/autoexec.bin` — **the flashable stick image**
- `thirdparty/dr_flac.h` — decoder

SHA-256:
```
autoexec.bin  dcd1457c025a5bb0a7c930ad535479e8d35304ab55df6346b11df59c284ff417
flac_hook.so  3e9d86c19dad5a9f31ee0a2b1f4173975ba3df242f61472b4dc8ddd83072e9f7
```

## Build
```sh
# hook (ARM, against device glibc in the sysroot)
docker run --rm -v "$PWD/rx2-emulator":/work -w /work/mods/flac-playback rx2-emulator-rx2:latest \
  arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall -o flac_hook.so flac_hook.c drflac_impl.c -I. \
  -nodefaultlibs -L/work/build/sysroot/lib -L/work/build/sysroot/usr/lib \
  -Wl,-rpath-link,/work/build/sysroot/lib:/work/build/sysroot/usr/lib -l:libc.so.6 -lgcc

# stick image (cp autoexec.sh + inject + flac_hook.so into staging/, then:)
docker run --rm -v "$PWD/rx2-emulator":/work -w /work rx2-emulator-rx2:latest \
  python3 tools/mkautoexec.py build mods/flac-playback/staging mods/flac-playback/dist/autoexec.bin \
  --key build/sysroot/usr/local/pdj/aes256.key
```
If you change `flac_hook.c`, the `flac_install` offset can move — re-read it and update
`FXINSTALL_OFF` in `autoexec.sh`:
```sh
arm-linux-gnueabi-nm -D --defined-only flac_hook.so | grep flac_install
```

## Test on the device (please do this carefully)
1. Copy `dist/autoexec.bin` to a FAT/exFAT USB stick (root of the stick), and put a few
   **`.flac` files in a normal folder** on the same (or another) stick.
2. With the RX2 **already on and booted**, insert the stick. The loader injects into the
   running `rbp` (no restart, no screen freeze if all goes well).
3. Browse that USB folder. **Do the `.flac` files now appear?**
   - If yes → load one. Does it play? Correct pitch/speed/duration? Waveform + BPM build?
   - Then test **jog/scratch, a loop, and a hot cue** — seek accuracy is the thing most likely
     to need tuning.
4. Logs to read back afterwards (copy off the stick / RAM):
   - `<stick>/RX2_RUNTIME/flac-playback.log` — did injection report `rc=0 … INSTALLED`?
   - `/dev/shm/flac-rt.log` — per-file hook trace (`analyze: FLAC ok rate=… ch=… frames=…`).
5. **Recovery:** anything odd (freeze, crash) → power-cycle. Booting without the stick is 100%
   stock; nothing is written to the deck.

## What to tell me from the test (maps to DESIGN.md §6)
- Do `.flac` files show up in browse at all? (if **no**, `DBSA_file_type_check` isn't the only
  gate — there's a second extension list to hook)
- Does `flac-rt.log` show `analyze: FLAC ok …`? (confirms the path offset + magic detection)
- Plays correctly? pitch/duration right? (confirms samplerate/length fields + Float2 contract)
- Scratch/loop/hot-cue accurate? (confirms seek)
- Hi-res 88.2 / 96 kHz: played via on-the-fly 2:1 downsample (the engine's
  `isSupportedSampleRate` caps at 48 kHz); 176.4 / 192 via 4:1. Log shows
  `analyze: FLAC 96000->48000 Hz (1/2) ok …`.
