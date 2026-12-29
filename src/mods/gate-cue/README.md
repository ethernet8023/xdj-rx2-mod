# gate-cue — a hot cue plays only while its pad is held

Part of the all-mods stick (`../all-mods-stick`). UTILITY `GATE CUE`, **starts OFF**. RAM only.

With the switch ON and the deck standing still:
- holding a hot cue pad plays from that hot cue; letting go stops the deck and puts it back on it;
- with several pads held, letting one go jumps to one that is still held (stock behaviour); the
  deck stops when the last pad is released, on the hot cue that played last;
- PLAY while a pad is held: the deck keeps playing after the release;
- CUE while a pad is held: stock, back to the cue point, and the gate ends.

Stock behaviour stays when the switch is OFF, when the deck is already playing (the pad jumps, the
deck plays on), and when SLIP is on. The normal cue point is not changed. It works with VINYL on and
off; the stop has neither the vinyl brake nor the CDJ-mode stutter.

## How
| Address (rbp 1.43) | Function | Hook |
|---|---|---|
| `0x29d830` | `ui::PlayerInnards::onKey_Pad` | press: did this pad start the deck? release of the last pad: stop |
| `0x29c3d0` | `ui::PlayerInnards::onKey_PlayPause` | during a gate: ends the gate, the deck plays on |
| `0x29c544` | `ui::PlayerInnards::onKey_Cue` | ends the gate, then stock |

The stop is `DjEngineIF::pause(ch, 0, 0, 0)` (`0x478d4`) and `Player::setPlayingPosition` (`0x83edc`)
to the sample position in the PCM reader's cue table. Between the two the hook waits until the deck's
position (`Player+0xe68`) has stood for 9 ms (40 ms at most): the audio thread still finishes its block
and would move the new position on by up to 11 ms. The install checks the first two words of each
function and refuses on any other firmware. Log: `/dev/shm/gatecue-rt.log`.

## Tested (emulator, rbp 1.43)
Stops exactly on the hot cue's sample as rekordbox stored it (`ANLZ0000`), with MASTER TEMPO on and off,
at three tempos, forward and on REV; repeated and quick presses, two pads in both release orders, PLAY
and CUE while holding, VINYL on and off, SLIP, a playing deck, deck 2, a FLAC track with a fresh hot
cue, together with KEY SHIFT. No measurable CPU cost. Works on a real RX2 (29.12.2026).
