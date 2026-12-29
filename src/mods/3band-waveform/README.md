# 3band-waveform — 3-band waveform beside BLUE and RGB

Part of the all-mods stick (`../all-mods-stick`). RAM only. No UTILITY row: the choice in SHORTCUT is the
switch.

## Use
SHORTCUT → **WAVEFORM COLOR** → `BLUE`, `RGB` or **`3BAND`**. As in stock, the choice counts for the stick
shown and is saved on it.

| Colour | Range |
|---|---|
| blue | low |
| orange | mid |
| brown | low and mid on top of each other |
| cream, inside | high |

This applies to the large waveform and to the track overview at the bottom.

**Needs** a track exported by rekordbox 6 or 7 with a file `ANLZ0000.2EX` (the data made for the CDJ-3000).
Tracks without it appear in RGB; tracks without analysis (FOLDER) have no waveform, as in stock.

**On other players:** the value saved is the official 4 in `PIONEER/DEVSETTING.DAT` (1 = blue, 3 = RGB,
4 = 3-band). An RX2 without the mod shows blue for that stick.

If you pull the mod stick and insert it again without a restart, choose 3BAND once more.

## How
- **Loading:** rbp reads the RGB waveform in the database task with `dbcl_GetSpecifiedAtomInfo` (`0x221864`). If
  the stick is set to 3BAND, the mod reads `PWV7` (detail, 150 columns per second) and `PWV6` (overview, 1200
  columns) from the `.2EX` the same way right after it.
- **Memory:** `TotalCueWave_GetDBEx_WaveData` (`0xc6164`) puts the waveform in rbp's cache. The mod appends three
  bar heights per column to the same block, and rbp frees it like any other. 3 bytes per column (5 minutes
  = 135 KB), plus about 70 KB once.
- **Display:** the interface holds 8 bytes per column and uses 5. The three heights go into the free ones
  (`Ui_ExWaveRenewFlgCheck`, `0x106a5c`).
- **Drawing:** `ui_PlayMode_Wave_SetUpData` (`0x20c49c`) draws a column of the large waveform,
  `ui_Counter_FillWaveBuff_New` (`0x23edd4`) the overview. Zoomed out, the highest value per band counts.
- **Choice:** the two key images are replaced in memory by three narrower ones, made from the pixels of the
  player's own images (`ui_CTRL_SHORTCUT_Set`, `0x24cdb0`). The touch position decides which one is meant
  (`solveCoordToKey`, `0x270810`; `CmnFunc_CmnInfo_SetDevSetWaveFormColor`, `0x14eaa8`).
- **Colour value 4:** five changed instructions (`0x14e9b4`–`0x14e9bc`, `0x14eb00`, `0x14e91c`) allow it. The rest of
  the stock code reads it as RGB.
- **Pulling the stick:** images, instructions and display go back to stock with the other mods.

## Credits
[JaNeinHub/XDJ-RX-Mod](https://github.com/JaNeinHub/XDJ-RX-Mod) was the first mod with RGB and 3-band waveforms
on the XDJ-RX and inspired this one. We got to know the approach through
[thomas-alrek/xdj-rx-tools](https://github.com/thomas-alrek/xdj-rx-tools). The colours and the height of the
bands follow xdj-rx-tools and Deep Symmetry's [beat-link](https://github.com/Deep-Symmetry/beat-link). The mod for
the RX2 is an implementation of its own.

## CPU on a real RX2 (dashboard log)

| `UI FPS BOOST` | frames/s reached | core 1 (peak) | core 2 | temperature |
|---|---|---|---|---|
| OFF | 22 | 58 % (67 %) | 46 % | 33 °C |
| 40 | 33 | 67 % (70 %) | 49 % | 35–36 °C |
| 50 | 33 | 68 % (70 %) | 43 % | 31 °C |
