# White mode

The player's screen in light colours: a soft white background with black text. For daylight, or because it
looks good. Switch: **UTILITY → WHITE MODE** (OFF by default). It works at once, also while tracks are playing.

- Dark and light change places, the hue stays: red is still red, blue decks are light blue, pale parts of
  a waveform turn dark.
- Covers keep their colours. So do the preview in the browser and the list in the track information, which
  are light in the stock colours too.
- The switch is remembered on the stick (`RX2_MODS.txt`). Pull the stick and the stock colours are back.

## How it works

rbp (firmware 1.43) draws into a back buffer (800×480, RGB565). `DS_HW_UpdateScreen` then calls
`IDirectFBSurface::Flip`, which copies that buffer to the screen. One detour of 8 bytes at that call
(`0x16ceac`) converts the changed rectangle on its way to `/dev/fb0` instead. rbp's own pictures and buffers
stay as they are, so switching OFF needs nothing but the next flip.

Per pixel: `c' = c + 255 - max(r,g,b) - min(r,g,b)`, then slightly softened (0..255 → 6..246). That mirrors
the lightness and keeps hue and saturation. In between, the middle tones get darker
(3/8 of the distance to the nearer end of 0..255 is taken off, 128 → 82): grey text that is easy to read on black, such as in the BEAT FX
panel, was pale on white without it (seen on a real RX2). NEON does eight pixels at a time, without a table, so the
cache the audio shares stays free.

`Lock` has to ask for reading *and* writing: for reading alone DirectFB hands out the front buffer.

## Load

While tracks play, rbp redraws the whole screen for every picture. The conversion replaces the copy that
`Flip` makes, so it costs little: in the emulator no difference to stock at 20 pictures per second, about 10
points more on CPU 1 with UI FPS BOOST at 60. With MOD LOGS on, the log says how long a picture takes
on your player (`white mode: … ms each`).

Real RX2, 30.12.2026, before the curve was added: 4.2 to 4.9 ms per picture. CPU 1 on average 45 to 54 % with UI FPS BOOST
OFF; with UI FPS BOOST 30 it was 71 to 84 % (peaks 99 %) against 60 to 61 % without white mode.
With the curve, in a short run on the same day: 4.8 ms per picture, so the curve costs next to nothing.

**Only at the stock 20 fps.** While WHITE MODE is ON, UI FPS BOOST goes to OFF and its row in UTILITY is grey. With both on, CPU 1
was full at times on a real RX2 (31.12.2026). The screen has priority over the database there, so a sorted list stayed at "Wait" and
a loaded track at "Now Loading" for a long time. The lock is in `../shared-code/rx2reg.c` (`rx2mm_rule`) and `rx2modmenu.c`; it also holds
for a `RX2_MODS.txt` with both switched on.

## Test

`sh mods/test-programs/whitetest.sh` checks all 65536 colours against plain C, and the parts left unconverted.
