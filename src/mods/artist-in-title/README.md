# artist-in-title — the artist next to the title

Part of the all-mods stick (`../all-mods-stick`). UTILITY `ARTIST IN TITLE`, **starts OFF**. RAM only.

| Place | Text |
|---|---|
| browse lists (playlist, album, TAG LIST …) and their preview on the right | `Title - Artist` |
| title line of the decks | `Title - Artist` |
| FOLDER list | file name, as in stock |
| deck with a file from FOLDER | `Title - Artist` from the file's tags |

If the field is too short, the player cuts the text at its edge. The selected row scrolls as in stock, so a
long artist can be read there. Titles without an artist stay unchanged. A change in UTILITY counts for
lists opened and tracks loaded after it.

## How
The mod draws nothing itself. It appends the artist to the title text before the interface gets it:

- **Lists:** `DBSMain_ListBufRec2CommCmd` (`0x1c9b34`) turns each list entry into a command in the database
  task (+24 title ID, +28 length in bytes, +32 text). For title rows of a rekordbox database the mod
  reads the artist ID through the index (`djdbContent`/`idxContent`, column 5) and the name with
  `DsqlArtist_GetName` (`0x23cb58`).
- **Decks:** while loading, `DbReqSongData` (`0x229f84`) asks `GetOneData_SongInfo` (`0x2292c8`) for the title
  (type 4) and the key (type 15). After the title the mod asks the same way for type 7, the artist.
- rbp often takes the deck title from the list row it has already read, which has the artist in it. So
  nothing is appended if the title begins or ends with the artist (`Artist - …`, `… - Artist`, upper or
  lower case).
- At most 120 characters. Texts are allocated and freed with rbp's own memory functions.
- Cost: two database lookups per requested list row and one per loaded track. Scrolling 96 rows in
  the emulator took the database threads 835 instead of 785 ms, spread over 15 seconds.
