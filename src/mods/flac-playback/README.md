# flac-playback — FLAC and 32-bit WAV on the XDJ-RX2

Plays `.flac` files and the WAV bit depths the stock reader rejects (32-bit int/float, `E-8395`)
on the XDJ-RX2, firmware 1.43. Works in the **USB folder browser** and for tracks in a
**rekordbox export** (then with the colour waveform, cues and key from rekordbox).
Part of the all-mods stick (`../all-mods-stick`); this folder also builds a FLAC-only stick.
Always on: it has no UTILITY switch.

RAM-only: injected into the running `rbp`, nothing is written to the player.
**Reboot without the stick = stock player.**

Licence: CC BY-NC-SA 4.0, the loader `autoexec.sh` MPL-2.0. Decoders: `dr_flac` and `dr_wav` (public domain / MIT-0, `thirdparty/`).

## What it plays
| Source | Result |
|---|---|
| FLAC 44.1 / 48 kHz, 16/24-bit, mono or stereo | bit-exact |
| FLAC 88.2 / 96 kHz (and 176.4 / 192) | downsampled 2:1 / 4:1 on the fly (the engine runs at most 48 kHz) |
| WAV 32-bit int / float | decoded by `dr_wav` |
| WAV 16/24-bit, MP3, AAC, AIFF | untouched, the stock reader handles them |

Waveform, cues, needle drop, loops and scratching work. Tested in the emulator with test files
and real library tracks, and on a real RX2 (all-mods stick).

## How it works
Seven in-RAM prologue detours on `rbp` 1.43 (addresses in `flac_hook.c`, reverse engineering in
`DESIGN.md`):

| Address | Function | Detour |
|---|---|---|
| `0x0023890c` | `DBSA_file_type_check` | `.flac` → type 11 (WAV), so the folder browser lists it |
| `0x00044098` | `endsWithIgnoreCase` | a FLAC path tested against `.wav` says yes → the WAV reader is created |
| `0x001dd0ec` | `wav_analyze` (tags for the FOLDER browser) | FLAC or rejected WAV: title, artist, album, genre, comment from Vorbis comments, RIFF INFO or ID3; without a title the file name is shown |
| `0x00039c28` | `FileReadWav::analyze` | FLAC or rejected WAV: fill sample rate, channels, length |
| `0x000398f0` | `FileReadWav::fileRead` | decode into the engine's stereo float buffer |
| `0x00039fd8` / `0x0003a054` | `~FileReadWav` | free the decoder slot |

Install is two-phase: the constructor only allocates trampolines (threads running); the exported
`flac_install()` commits the patches while the injector holds every `rbp` thread stopped.

## Build
`sh mods/build-mods.sh` (from `src/`) builds the hook, writes the `flac_install`
offset into `autoexec.sh` and packs `dist/autoexec.bin`. It needs the device sysroot and your
own `aes256.key` (see the top-level README).

## Logs
With MOD LOGS ON (all-mods stick, `../all-mods-stick/README.md`) one line per file that the mod plays itself, e.g.
`flac: FLAC 96000->48000 Hz (1/2) ok ch=2 frames=…`, and the reason when it refuses one. On the FLAC-only stick
create `RX2_MODS.txt` with the line `MOD LOGS = ON`.

## When the file cannot be read any more
A pulled stick, a cut-off or a damaged file: the hook plays silence from that point on and does not
seek there again. Without this, every jump of the player's analysis after loading made dr_flac decode
from the start of the file again (the part still in the cache) on a real-time thread, and the whole
player froze. Seen in the emulator with a 12 minute FLAC on the stick that was pulled.
