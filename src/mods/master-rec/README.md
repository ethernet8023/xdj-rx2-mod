# master-rec — MASTER REC to USB2, USB1 or both

Part of the all-mods stick (`../all-mods-stick`). UTILITY `MASTER REC`, **starts at USB2**. RAM only.

| Setting | both sticks in | only USB 1 in | only USB 2 in |
|---|---|---|---|
| `USB2` (stock) | USB 2 | no recording | USB 2 |
| `USB1` | USB 1 | USB 1 | no recording |
| `USB1+2` | both at once | USB 1 | USB 2 |

## Behaviour
- **Both:** the two sticks get the same audio, sample for sample. TRACK MARK splits both files at the same
  place. The numbers (`REC001.WAV` …) can differ: each stick counts on from its own highest number.
- **USB 1 pulled or USB STOP 1** during "both": USB 2 keeps recording.
- **USB 2 pulled** while recording to USB 1: the recording goes on.
- **USB STOP 1** while recording to USB 1: the recording is finished first, then the player releases the stick.
- **Stick pulled without STOP:** the running file stays as `RECTMP.WAV` and may be incomplete or empty. The
  copy on USB 1 is flushed to the stick every 5 seconds.
- A change counts from the next recording. Exception: a change during "both" ends the copy on USB 1.
- Recordings on USB 1 are listed there under **PIONEER DJ REC** too.
- If USB 1 is full, write-protected or too slow, USB 2 goes on. The player shows nothing about it; it is
  only in `RX2_RUNTIME/recboth-rt.log`. **Check the copy on USB 1 before you rely on it.**

## How
- **USB 1 alone:** rbp's own `WavWriter` records. The mod prepares it for USB 1 before the start
  (`RecPrepare` `0x5d720`) and shows the USB 1 stick to the REC key (`onEv_Rec` `0x2e9a90`).
- **Both:** rbp writes to USB 2 as in stock. In `executeSending` `0x5d8e0` the mod takes each finished block and
  puts it in a buffer of 2 MB (11.8 s); a thread of its own writes it to USB 1. Buffer and thread exist
  only during such a recording.
- **New file:** vtable word `0x3f291c` (create the file) and `eventRecExit` `0x5d824`.
- **Stopping and pulling:** `request_play_unload` `0x2bb4d0` and `notify_rec_complete` `0x2bb6a4`.
  `getRecordingStatus` `0x51564` tells the USB 2 part "not recording" while USB 1 is the target.
- **Folder:** the word `0x2b6880` lets rbp create the folder `PIONEER REC` on USB 1 too, unless the setting is
  `USB2`. On the mod stick itself the start script creates it.

## Tested (emulator, rbp 1.43)
All three settings; both sticks, only USB 1, and `USB1` without a stick there; both files bit-identical, also
across TRACK MARK; USB STOP and pulling of USB 1, pulling and inserting of USB 2 while recording; the mod stick
pulled while recording (the recording on the other stick goes on).

Not measured on the device: whether two real sticks are always fast enough together, and the CPU load.
After a stick is pulled in the middle of writing, the emulated player often waits about 80 seconds for that
stick, also without any mod. The recording counts as running until then, and the next press on
MASTER REC only ends it.
