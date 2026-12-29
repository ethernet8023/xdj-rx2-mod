# dev-dashboard — DEV MODE panel on the XDJ-RX2's own screen (RAM-only)

A panel over the browser area of the player's screen:

- load of CPU core 0 and core 1 (from `/proc/stat`), the player's own load (rbp, of 200 %)
  and the screen updates per second
- memory in use and rbp's own memory
- CPU chip temperature (i.MX6 anatop sensor, `/sys/devices/virtual/thermal/thermal_zone0/temp`)
- all thirteen mods in two columns, in the order of the UTILITY list: a green dot when the mod's code
  is really in rbp (each detour address is checked in memory; UI FPS by its registry entry), and what
  its UTILITY row says (`ON` / `OFF`; `MASTER REC`: `USB2` / `USB1` / `USB1+2`). FLAC has no switch
  and shows `ON`. A mod that did not load has a red dot and `FAIL`

## Use

While the panel is open, one line per 10 s goes to the log (`devdash-rt.log`): the `UI FPS BOOST` step, real screen
updates per second, load of both cores, temperature. It lands in `RX2_RUNTIME/` on the stick at the next insert.

It is part of the all-mods stick (`../all-mods-stick`). In **UTILITY** set `DEV DASHBOARD` to ON
(it starts OFF). Then the **rekordbox** key opens the panel; press it again to close. With the
switch OFF the rekordbox key works as stock and the mod does nothing: no statistics are read,
nothing is drawn. Reboot = stock.

## How

`devdash_hook.so` is injected into rbp like the other hooks (ptrace injector, `devdash_install`).
Three detours (rbp v1.43):

| address | function | what the hook does |
|---|---|---|
| `0x0fd9b4` | `UiKey_rekordbox(entry)` — handler in the browse key table `0x1e6ad28` (16-byte entries, word 2 = event, 2 = pressed) | switch ON: a press toggles the panel, the event is consumed; OFF: stock handler |
| `0x16cb28` | `DS_HW_UpdateScreen(layer)` — the draw task copies a layer's changed areas (its own, two more, and every window's) into the frame buffer | it ends with `IDirectFBSurface::Flip(NULL, WAIT\|ONSYNC)` of the back buffer (table `0x17191f8`), which puts the whole screen on the display. Before it, the panel is written into that back buffer (`Lock`/`Unlock`), so the flip shows it; on close the layers and their windows are marked dirty (record `0x171bb28 + 164·layer`, rect at +0x34; windows at +0x70) so rbp repaints what the panel covered |
| `0x16b14c` | `DS_HW_Core_Surface_Blit(dst, src, rect, x, y, flags)` — the copy itself | rbp's copies into the back buffer are split into up to four parts around the panel, so they never paint over it; other callers (`DS_HW_CreateWindow`) pass through |

rbp draws into a DirectFB back buffer (800×480, RGB565) and flips it to `/dev/fb0` after every
update. Drawing straight into the frame buffer flickers (the next flip covers it); drawing into
the back buffer does not. The panel (580×284, over the browser list, the deck area stays free) is
rendered into its own buffer once a second with new numbers and copied into the back buffer before
each update (~310 KB memcpy, ~20×/s, only while open). The buffer is mapped while the panel is
open and freed when it closes. The IDirectFBSurface method offsets (GetSize `0x18`, Lock `0x34`,
Unlock `0x3c`) follow from rbp's own calls (Flip `0x40`, SetSrcColorKey `0x68`,
SetBlittingFlags `0x78`, Blit `0x7c`). If no 800×480 RGB16 back buffer is found, the panel is
copied to the frame buffer after every update instead (may flicker). The text uses a built-in 5×7
font in the player's colours (black, dark-blue title bar, white/grey text; orange/red only for
high load).

## Tested

In the emulator (real 1.43 firmware under QEMU): the panel opens and closes with the rekordbox
key, also over a playing track, shows both cores, RAM, 66 °C from the emulated sensor and all
thirteen mods with their state. Also runs on a real RX2.
