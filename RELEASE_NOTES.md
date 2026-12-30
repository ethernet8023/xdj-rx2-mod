# v2.2: WHITE MODE, and a better bitcrusher

Now 14 mods in one `autoexec.bin` for the Pioneer DJ **XDJ-RX2**. **RAM only**, nothing is written to the player's flash. **Pull the stick and the player is stock again within about 3 seconds.**

> **Firmware v1.43 only.** Tested in the emulator and on a real XDJ-RX2. So far that is one player only, so try this version at home before you take it to a gig.
>
> **Use at your own risk:** no warranty and no liability, including for overheating or hardware damage.

### New
- **WHITE MODE:** the whole screen in light colours, white background and black text. Red is still red, pale parts of a waveform turn dark, and covers are not changed. Switch it on in UTILITY, it works at once.

### Changed
- **BITCRUSH, COLOR to the right (HI)** now sounds like a bitcrusher too: the same crush as on the left, a little finer, while the bass fades out. Before, it did almost nothing for most of the way and then cut off quiet music. COLOR to the left (LOW) is unchanged.

### Good to know
- **WHITE MODE works at the stock 20 fps only.** While it is ON, UI FPS BOOST goes to OFF and cannot be switched on. Both together kept the processor so busy that sorting a list and loading a track took very long.
- On a new stick everything starts OFF. Only FLAC / 32-bit WAV playback has no switch and is there right away.
- **Switch on only the mods you really use.** Constant extra load and heat are unlikely to do the player's processor any good.

### Install
1. Copy **`autoexec.bin`** to the root of your **FAT32** stick, not into a folder. We recommend the stick your music is on.
2. Insert it while the player is **running** and wait 30 to 60 seconds.
3. Hold **MENU** and switch on the mods you really use, at the end of the list.

**Coming from an older version:** replace the file on the stick, then restart the player once. Your switches from v2.1 are kept.

### Found a problem?
Set **MOD LOGS** to ON, pull the stick and insert it again, and let the problem happen. If the player freezes, wait 10 seconds before you switch it off. Then open an issue with `RX2_LOGS/RX2_LOG.txt` and write what you did last. The file contains the titles of the tracks you loaded.

### Contributors
@floracerflipit, @ethernet8023 (idea and original code of the bitcrush), @dgarlans (idea for the remembered switches) and [Claude](https://claude.com/claude-code) by Anthropic (code, reverse engineering, emulator tests, documentation).

### Checksum (SHA-256)
```
68e0e0de6919f10bbd7b5e86161cf7ef63d05733252044508362fc4f81bf9f6e  autoexec.bin
```

**Use at your own risk. No warranty and no liability of any kind**, including for overheating, hardware damage or data loss. The mods put extra load on the player's processor and can freeze the player (power-cycle to recover). Unofficial, not affiliated with Pioneer DJ / AlphaTheta. See DISCLAIMER.md.
