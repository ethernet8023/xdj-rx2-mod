# beat-jump — beat jump pads for 4, 8, 16 and 32 beats

Part of the all-mods stick (`../all-mods-stick`). UTILITY `BEAT JUMP`: `1-8` (stock) or `4-32`,
**starts at 1-8**. RAM only.

| Pads | stock `1-8` | `4-32` |
|---|---|---|
| 1 / 2 | −1 / +1 | −4 / +4 |
| 3 / 4 | −2 / +2 | −8 / +8 |
| 5 / 6 | −4 / +4 | −16 / +16 |
| 7 / 8 | −8 / +8 | −32 / +32 |

The yellow number in the deck panel shows the real distance (4, 8, 16, 32). A playing loop moves by
the same distances.

The player only jumps inside the audio it holds in memory, about 17.6 s each way. So 32 beats fit
from about 109 BPM and 16 beats from 55 BPM. A pad whose jump does not fit (slow track, near the start
or end of the track, straight after a 32 beat jump while the memory refills) stays dark and does
nothing, as in stock.

## How
| Address (rbp 1.43) | Function | Hook |
|---|---|---|
| `0x4ba68` | `DjEngineIF::playBeatJump(ch, n)` | n × 4 |
| `0x4b988` | `DjEngineIF::getJumpableNumOfBeats(ch)` | both halves ÷ 4, the pad lights follow |
| `0xe7f30` | `UiGetPlayBeatJumpLatestNum(deck)` | ÷ 4, so the panel finds a digit image |
| `0x417300` | render table slot of `NS_PALRender_DrawImage` | the digit images `0x464`, `0x465`, `0x467`, `0x46b` (1, 2, 4, 8; this number only) are drawn as 4, 8, 16, 32 |

The limit itself is rbp's: `Player::playBeatJump` (`0x88f80`) compares with
`Player::getJumpableNumOfBeats` (`0x870a8`). The install checks the code words and refuses on any
other firmware. Log: `/dev/shm/beatjump-rt.log` (each jump and whether rbp took it).

## Tested (emulator, rbp 1.43)
All eight pads in both layouts on deck 1 and 16/32 beats on deck 2 land on the beat (±0.00 beats at
120 BPM); refused jumps near the start of the track and right after +32; playing deck; moving a loop;
the values behind the pad lights; the yellow number for all eight pads; switching in UTILITY. The pad
LEDs themselves are lit by the SUB panel, which the emulator does not show. Works on a
real RX2 (29.12.2026).
