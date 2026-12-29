# v2.0: 11 new mods, UTILITY switches, unload on stick removal

One `autoexec.bin` with 13 mods for the Pioneer DJ **XDJ-RX2**. **RAM only**, nothing is written to the player's flash. **Pull the stick and the player is stock again within about 3 seconds.**

> **Firmware v1.43 only.** Tested in the emulator and on a real XDJ-RX2. So far that is one player only, so try this version at home before you take it to a gig.
>
> **Use at your own risk:** no warranty and no liability, including for overheating or hardware damage.

### New mods
- **TEMPO BPM SNAP**: the tempo fader lands on whole BPM (128 → 129 → 130).
- **ARTIST IN TITLE**: `Title - Artist` in the browser and on the decks.
- **MASTER REC**: record to USB2, USB1 or both sticks at once.
- **BEAT JUMP 4-32**: the beat jump pads jump 4, 8, 16 and 32 beats.
- **3BAND waveform**: SHORTCUT → WAVEFORM COLOR → `3BAND`, for tracks exported by rekordbox 6 or 7. Inspired by [JaNeinHub/XDJ-RX-Mod](https://github.com/JaNeinHub/XDJ-RX-Mod), thank you!
- **KEY SHIFT**: change the key with the SEARCH keys, up to ±2 Camelot steps, tempo unchanged.
- **GATE CUE**: a hot cue plays only while its pad is held.
- **BITCRUSH**: hold DUB ECHO for a bitcrusher on the COLOR knobs. Based on the pull request by **@ethernet8023**, thank you!
- **AUX EQ**: the MIC section's HI and LOW knobs work on the AUX input.
- **UI FPS BOOST**: raises the screen's 20 fps limit to 30, 40, 50 or 60. This is an upper limit, not a guaranteed frame rate: on a real XDJ-RX2 with tracks playing we have seen about 30 fps at most.
- **DEV DASHBOARD**: live overlay with CPU, RAM, temperature and the state of every mod.

### Changed since v1.1
- **Switches in UTILITY** (hold MENU, end of the list). Every mod except FLAC and 3BAND has its own.
- **BEAT FX BASS DRY** is now switched in UTILITY and **TAP is a normal tempo tap again**. The split is steeper (24 dB/oct at 284 Hz), and TRANS, ROLL and PITCH stay stock.
- **FLAC** files now appear in the plain USB folder browser, and decks show title and artist from the tags. Decoding is faster. A FLAC on a stick that was pulled no longer freezes the player.
- **Pulling the stick unloads all mods**, no reboot needed. This was designed on purpose for live gigs: when the DJs change, take your stick out, and the next artist who does not want any mods gets the stock player. No guarantee here either: the player can still freeze or crash, also while the mods are being unloaded.
- Works in either USB slot.
- **Only one download:** `autoexec.bin` in the top folder holds all mods. The folder `prebuilt/` with `autoexec-combo.bin` is gone.
- **Repository:** the source of all mods is now in `src/` (was `rx2-emulator/`), and every folder is named after what is in it. The unfinished emulator scaffold is gone.

### Everything starts OFF
Insert the stick, and the player behaves as before until you switch a mod on in UTILITY. Only FLAC / 32-bit WAV playback has no switch and is there right away. The switches are OFF again after every reboot or re-insert. **BEAT FX BASS DRY was on from the start in v1.1. Now it has to be switched on too.**

**Recommendation: switch on only the mods you really use.** The player's processor was not designed to run this many extras at once. On our XDJ-RX2 everything worked with all mods on at the same time, but constant extra load and heat are unlikely to do the processor's lifespan any good.

### Contributors
@floracerflipit, @ethernet8023 (bitcrush) and [Claude](https://claude.com/claude-code) by Anthropic (code, reverse engineering, emulator tests, documentation).

### Install
1. Copy **`autoexec.bin`** to the root of your **FAT32** stick, not into a folder. We recommend the stick your music is on: this one file is all you need, no second stick. That is how we use it, and everything worked great.
2. Insert it while the player is **running** and wait 30 to 60 seconds.
3. Hold **MENU** and switch on the mods you really use, at the end of the list.

Coming from an older version: restart the player once after changing the file.

### Checksum (SHA-256)
```
8e9e795f5a3a189bff8390a7465a9281234d3811711a1e5ec0bb715d0ec15dfa  autoexec.bin
```

**Use at your own risk. No warranty and no liability of any kind**, including for overheating, hardware damage or data loss. The mods put extra load on the player's processor and can freeze the player (power-cycle to recover). Unofficial, not affiliated with Pioneer DJ / AlphaTheta. See DISCLAIMER.md.
