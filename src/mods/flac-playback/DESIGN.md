# FLAC playback on the XDJ-RX2 — design and reverse engineering

**Status:** implemented and running on real hardware (all-mods stick). The shipped hook set is
in §5; §2–§4 are the reverse-engineering notes it is built on. FLAC plays not by reimplementing a decoder plugin (as first feared), but by
routing FLAC through the player's **linear PCM path** (the one WAV/AIFF use). The decode
interface turned out to be clean and format-agnostic, which is what makes this tractable.

Target: `rbp` v1.43, ARM EABI5, ET_EXEC (runtime addr == link addr), full `.symtab`.
Same delivery + live-inject mechanism as the lowband mod (`../beat-fx-bass-dry`): USB →
autoexec → ptrace-attach rbp → dlopen our `.so` → two-phase prologue-detour patches →
detach. No `rbp` restart (restart freezes the deck).

---

## 1. Why it's feasible — the decode contract

Every reader class implements ONE uniform method (reverse-engineered from the binary):

```cpp
// common::Float2 = { float l, r; }  (interleaved stereo float, [-1.0, +1.0])
unsigned long fileRead(unsigned long startSample, common::Float2* out, unsigned long count);
```

i.e. *"give me `count` stereo-float samples starting at absolute sample index `startSample`."*
**Linear, sample-addressed random access.** That is exactly what a FLAC decoder can serve
(seek to PCM frame → read N frames → convert to float), and it is *far* simpler than the
MP3/AAC path.

Class hierarchy (from symbols):
- `common::AbstractFileReader` (base)
  - `common::AbstractFileReadDec` → `FileReadMp3`/`FileReadAac`/`FileReadMp4`
    — compressed: frame-map + `decode(frameIdx,…)` + cache. **Complex. Avoid.**
  - `common::FileReadWav`, `common::FileReadAiff`
    — **direct linear PCM. This is our model + hook target.**

`FileReadMp3::decoderOpen` confirms the engine's PCM encoding is **signed-16 interleaved**
internally fed from mpg123 (`mpg123_format(…, MPG123_ENC_SIGNED_16=0xD0)`), but the public
`fileRead` hands the engine **Float2** (stereo f32) — see `FileReadWav::fileRead`, which
reads PCM bytes, `sxth` + `vcvt.f32.s32` + scales by `1/32768`, writes 8 bytes (Float2) per
sample. We just produce the same Float2 output from FLAC.

---

## 2. The three walls (and the hook for each)

### Wall A — the browse/scan gate (`DBSA_file_type_check` @ `0x0023890c`)
Classifies a path by its extension (path is **UTF-16**; it reads the low byte of the last
3–4 code units, upper-cased). Returns a type code, or **−1 for anything unknown** → an
unknown extension is never indexed, so a `.flac` **never even appears in the browser.**

Observed codes: `MP3=1, AAC=2, MP4=3, M4A=4, WAV=11(0xB), AIFF=12(0xC)`, dir=`100`, `-1`=unsupported.

**Hook:** detour `DBSA_file_type_check`. Call the real one via trampoline; if it returns −1,
independently test whether the (wide) path ends in `.FLAC`/`.FLA`; if so **return `11` (WAV)**.
That makes the player index the file *and* route it to the WAV factory branch.

### Wall B — the reader factory (`common::ReaderImpl::loadFile` @ `0x00041160`)
Switches on the track's type code and `new`s the matching reader. Type `11` (WAV) →
`new common::FileReadWav` (confirmed: `bl 0x3a0d8 FileReadWav()` on the WAV branch). So by
re-using the WAV code in Wall A, **no factory hook is needed** — a FLAC gets a real
`FileReadWav` object with the correct vtable/lifecycle.

### Wall C — WAV reader can't parse FLAC → hook its two methods
A real `FileReadWav` would try to parse RIFF and fail. So we detour:

- **`common::FileReadWav::analyze(StVbrInfo const&)` @ `0x00039c28`**
  On entry (`this`=r0): open the backing file, read first 4 bytes. If **`"fLaC"`** →
  populate the object from FLAC `STREAMINFO` and return success (nonzero). Else → real analyze.
- **`common::FileReadWav::fileRead(ulong start, Float2* out, ulong count)` @ `0x000398f0`**
  If `this` is one of ours → decode FLAC → Float2. Else → real fileRead.
- **destructor / unload** — free the FLAC handle and drop the side-table entry.

---

## 3. `FileReadWav` object layout (reverse-engineered, v1.43)

| Offset | Type   | Meaning                                   | Set by analyze |
|-------:|--------|-------------------------------------------|----------------|
| `+0x04`| ptr    | backing `FileReader*` (vtable: `+0x10`=read, `+0x5c`=seek) | ctor |
| `+0x18`| u32    | sample rate (Hz)                          | ✔ |
| `+0x1c`| u16    | channels (must be ≤2)                     | ✔ |
| `+0x1e`| u16    | bits per sample (16 or 24)                | ✔ |
| `+0x20`| u32    | **length in sample-frames**              | ✔ |
| `+0x28`| double | time-per-sample constant                  | ✔ |
| `+0x30`| u16    | bytes per sample (`bits>>3`)              | ✔ |
| `+0x3c`| u8     | cancel/abort flag (read in fileRead loop) | — |
| `+0x6e4`| u32   | data-chunk byte cursor (linear WAV only)  | — (unused for FLAC) |
| `+0x6e8`| ptr   | read scratch buffer (linear WAV only)     | — (unused for FLAC) |

`analyze` also calls a virtual at **`vtable+0x1c`** with the sample rate (validate/register
sample rate) — our hook must call it too, or sample-rate gating may reject the track.

Our FLAC `analyze` sets: `+0x18`=STREAMINFO rate, `+0x1c`=channels (1→present as 2),
`+0x1e`=16, `+0x20`=total frames, `+0x30`=2, calls `vtable+0x1c`, returns 1. `fileRead` is
fully overridden, so `+0x6e4/+0x6e8` stay unused.

---

## 4. Decoder: `dr_flac` (single-header, public-domain)
Light CPU — lossless decode is cheap on the i.MX6 Cortex-A9. No external `.so` (none ships
on-device; only `libmpg123`). Statically compiled into our hook `.so`.

Driving file I/O: simplest is to **open the file path ourselves** (`open`/`pread`) for
`dr_flac` rather than reverse-engineer the `FileReader` vtable ABI. Capture the path per
object by hooking **`common::AbstractFileReader::fileOpen(StTrackInfo const&)` @ `0x00032b84`**
(convert the UTF-16 path from `StTrackInfo`), keyed `this → path` in a side map.

`fileRead` core:
```c
drflac_seek_to_pcm_frame(h, startSample);
drflac_uint64 got = drflac_read_pcm_frames_f32(h, count, tmpf);  // ch-interleaved f32
for (i=0; i<got; i++) { out[i].l = tmpf[i*ch+0]; out[i].r = tmpf[i*ch + (ch>1?1:0)]; }
return got;
```

---

## 5. Hook set (addresses, all ARM, v1.43)
| Function | Addr | Action |
|---|---|---|
| `DBSA_file_type_check` | `0x0023890c` | `.FLAC/.FLA` → `11`, so the folder scan indexes the file |
| `endsWithIgnoreCase` | `0x00044098` | FLAC path tested against `.wav` → true |
| `wav_analyze` | `0x001dd0ec` | title and artist from the tags for the folder browser |
| `common::FileReadWav::analyze` | `0x00039c28` | FLAC magic (or a WAV the stock reader rejects) → fill the fields |
| `common::FileReadWav::fileRead` | `0x000398f0` | FLAC / 32-bit WAV → Float2 |
| `FileReadWav` dtors | `0x00039fd8` / `0x0003a054` | free the decoder slot |

Differences from the first plan in §2–§4, found on the device:
- **Deck load does not use the type code.** `ReaderImpl::loadFile` picks the reader by
  extension (`endsWithIgnoreCase(path, ".WAV")`, then `.MP3`, `.AAC`, …). Wall A only feeds the
  folder scan; the `endsWithIgnoreCase` detour is what routes a FLAC to `FileReadWav`.
- **No `fileOpen` hook.** `FileReadWav::fileOpen` copies the real path to `this+0x40`; the
  `analyze` detour reads it from there.
- **Hi-res:** the engine accepts at most 48 kHz, so 88.2/96 kHz are downsampled 2:1 and
  176.4/192 kHz 4:1 inside `fileRead` (light anti-alias filter).
- **32-bit WAV:** the same `analyze`/`fileRead` pair decodes WAV depths the stock reader
  rejects (`E-8395`) with `dr_wav`; 16/24-bit WAV stays on the stock path.

Prologues are PIC-safe for the 8-byte `LDR PC,[PC,#-4]` trampoline. Two-phase install
(allocate trampolines in the constructor; commit patches with all threads stopped in the
exported `flac_install()`).

## 6. Verified behaviour
- `.flac` files appear in the USB folder browser and in rekordbox exports.
- Seek is sample-exact: needle drop, loops, hot cues and scratching work.
- Waveform and beat grid build through the same `fileRead` (folder mode); rekordbox tracks
  show rekordbox's own colour waveform.
- Decoder slots are freed when a deck unloads (no memory growth over long sessions).
