# v2.1: your switches are remembered, and a log for finding problems

Same 13 mods as v2.0, in one `autoexec.bin` for the Pioneer DJ **XDJ-RX2**. **RAM only**, nothing is written to the player's flash. **Pull the stick and the player is stock again within about 3 seconds.**

> **Firmware v1.43 only.** Tested in the emulator and on a real XDJ-RX2. So far that is one player only, so try this version at home before you take it to a gig.
>
> **Use at your own risk:** no warranty and no liability, including for overheating or hardware damage.

### New
- **The stick remembers your switches.** What you turn on in UTILITY is saved in `RX2_MODS.txt` in the top folder of the stick and comes back at the next insert, also after a reboot. You can edit the file on a computer. Every stick has its own file. Delete it to start with everything OFF again. Idea by **@dgarlans**, thank you!
- **MOD LOGS**, a new switch at the end of UTILITY, OFF by default. Set to ON, the player writes one log file, `RX2_LOGS/RX2_LOG.txt`: loading errors, crashes, freezes, audio dropouts, stick errors, CPU load and temperature. It also contains the titles of the tracks you loaded.

### Changed
- **No more logs unless you ask for them.** v2.0 always wrote several files to `RX2_RUNTIME/`. That folder is not used any more, you can delete it.
- **A damaged `autoexec.bin` is handled more safely:** if a mod file in it is broken, loading stops, and nothing more is loaded until the player has been restarted.
- **New license: no commercial use, no patent rights.** The project's own code is now under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/). **Playing gigs is explicitly allowed, also paid ones.** Selling the mods, or players and sticks with them, is not. The loaders, the image packer and the bitcrush mod contain work of others and stay under the MPL-2.0. Details in `LICENSE`. Versions up to v2.0 stay available under the MPL-2.0.

### Good to know
- On a new stick everything starts OFF. Only FLAC / 32-bit WAV playback has no switch and is there right away.
- **Switch on only the mods you really use.** Constant extra load and heat are unlikely to do the player's processor any good.
- If you pull the stick in the first seconds, while the player is still reading it, the next insert can take about a minute longer until the mods are there.

### Install
1. Copy **`autoexec.bin`** to the root of your **FAT32** stick, not into a folder. We recommend the stick your music is on.
2. Insert it while the player is **running** and wait 30 to 60 seconds.
3. Hold **MENU** and switch on the mods you really use, at the end of the list.

**Coming from an older version:** replace the file on the stick, then restart the player once.

### Found a problem?
Set **MOD LOGS** to ON, pull the stick and insert it again, and let the problem happen. If the player freezes, wait 10 seconds before you switch it off. Then open an issue with `RX2_LOGS/RX2_LOG.txt` and write what you did last.

### Contributors
@floracerflipit, @ethernet8023 (bitcrush), @dgarlans (idea for the remembered switches) and [Claude](https://claude.com/claude-code) by Anthropic (code, reverse engineering, emulator tests, documentation).

### Checksum (SHA-256)
```
347cf7e625a4864332db30a363345807603c3d75bed62ae8d114e41bc6c2151b  autoexec.bin
```

**Use at your own risk. No warranty and no liability of any kind**, including for overheating, hardware damage or data loss. The mods put extra load on the player's processor and can freeze the player (power-cycle to recover). Unofficial, not affiliated with Pioneer DJ / AlphaTheta. See DISCLAIMER.md.
