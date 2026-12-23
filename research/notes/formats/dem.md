# DEM: recorded games (`.dem`)

A `.DEM` is the message stream one retail client received, with arrival times. It holds no
input and no world state; the map is loaded from the packs. Confidence: **confirmed** for the
container and for every message type listed below. Six files (`TC/DEMO1..3.DEM` and
`research/bin/tnp_z_extract/demo1..3.dem`, pairwise identical, so three recordings) decode to
the last byte with no unknown type, short read or leftover.

Decoders: `src/engine/net/demo.c` + `dispatch.c` + `entity_delta.c` (C) and
`tools/parity/parity/demo_stream.py` (Python, written separately).

## 1. Code

| Address | Role |
|---|---|
| `0x476d30` | writes the header when the first message arrives (nine callers, all message loops) |
| `0x477120` | writes one record; called from the client message loop `0x419f80` |
| `0x477320`, `0x477470`, `0x4777c0` | console `demo_record`, `demo_play`, `demo_stop` |
| `0x476e30` | the same opening code for the title-screen loop (`queuedemo demo1` .. `demo3`) |
| `0x4772a0` | reads the next record |
| `0x44cb00` | receive of the "VCR" network driver (protocol 999): hands a record out once its time has passed |
| `0x449870` | unwraps the class byte, as for a packet from the wire |

## 2. Container (little endian)

Header, 0x44 bytes:

| Offset | Type | Value |
|---|---|---|
| 0x00 | char[12] | `VAMPDEMO`, NUL padded |
| 0x0c | float | 0.5, checked by the player |
| 0x10 | int32 | 0x43, checked by the player |
| 0x14 | float | server clock at the start (`DAT_006bc64c`): 633.14, 2079.83, 1604.38 |
| 0x18 | 44 bytes | zero |

Then records until the end of the file:

| Offset | Type | Meaning |
|---|---|---|
| 0 | float | seconds since the start |
| 4 | uint32 | n, bytes that follow; 0x800 or more is a fatal error |
| 8 | n bytes | class byte, message type, payload |

A record is delivered when its time is **less than** the elapsed time. The end of the file ends
the demo.

**Nothing is Huffman coded.** The recorder runs behind the entropy decoder and the reliable
layer. **Message classes:** the sender's class bit 0 marks a reliable frame (sequence long,
length short, then the inner class and message), bit 1 an acknowledgement. Both are gone before
the recorder runs: all 11,957 records carry class 0, so a file cannot tell reliable from
unreliable. The C reader still accepts a class 1 frame, because `0x449870` would.

## 3. Messages present

Payloads as in `0x419f80` and its sub-readers (`analysis/netcode.md` §7).

| Type | Name | DEMO1 | DEMO2 | DEMO3 |
|---|---|---:|---:|---:|
| 0x22 | WELCOME | 1 | 1 | 1 |
| 0x26 | PARTICLE | 119 | 83 | 125 |
| 0x27 | STATINFO | 65 | 80 | 62 |
| 0x28 | STARTSOUND | 433 | 596 | 384 |
| 0x29 | STOPSOUND | 46 | 53 | 36 |
| 0x2a | MUSIC | 1 | 1 | 1 |
| 0x2b | STATDOWN | 24 | 24 | 2 |
| 0x2d | ENTITY | 3225 | 3387 | 3076 |
| 0x2e | TEXT | 6 | 12 | 11 |
| 0x30 | NEWLEVEL | 1 | 1 | 1 |
| 0x31 | PLAYERINFO | 1 | 1 | 1 |
| 0x36 | ACTIVEPULSE | 30 | 34 | 32 |
| | total | 3952 | 4273 | 3732 |

## 4. What the entity stream means

* **Baseline.** `0x416fa0` fills all 512 client records with the empty record (`0x416f60`): zero,
  except radius and height 2, `+0x40` 0.5, both scales 1, `+0x62` = -1. The map does not
  contribute, so a stream is self-contained and a field never mentioned has that default.
* **Header of 0x2d.** Byte: bits 0-1 camera flags of the player, bits 2-7 whole seconds modulo
  64; short: record count; byte: fraction of the second /255. That clock equals header clock +
  record time.
* **Mask 0x8000** is a long between `+0x18c` (0x40000000) and `+0x1b8` (0x20000000) that the
  reader drops. No writer exists. It does not occur in the files.
* **Field units.** `+0x14c` is an int in steps of 16; `+0x18c` is a float in the actor and a
  short on the wire, rounded to the nearest even (`0x47b304`). The one-byte angle rounds too
  (`0x42b709`); every other byte made of a float is the floor (`0x4ad270` before `0x43e510`), as
  all 6642 clock fractions in the recordings show; the 8-bit radius, height and fraction are read unsigned.
* **0x08000000** in the flag word is sent once when an actor is placed; the server clears it
  after sending, the client keeps it.
* **ACTIVEPULSE** (0x48 bytes, every 3 s): bit n, LSB first, is "slot n is in use on the server".
  The client empties every other slot (`0x41b6b0`). An actor that dies out of view gets no
  remove record, so this block is the only complete list of live actors in the stream.
* **Culling.** Only actors in or near the view are sent (`0x479c20`, `0x47b370`), so an actor's
  record dates from when it was last seen.
* **The player's actor** is the fourth long of his PLAYERINFO entry. The camera is the actor
  with 0x40000000; view yaw = its yaw + 90 degrees, view pitch = its pitch - 90 degrees.
* **No smoothing.** `cl_SmoothCorrection` and `cl_DeadReckon` default to 0, so an actor is drawn
  exactly where the last record put it (`0x416600`).

## 5. The three recordings

| | Map | Came from | Length | Frames | Player / camera slot | Ends |
|---|---|---|---:|---:|---|---|
| DEMO1 | MISSION | downtown (or ilabs) | 88.8 s | 2375 | 304 / 308 | at an exit |
| DEMO2 | BAMC | transit | 99.8 s | 2174 | 344 / 348 | at an exit |
| DEMO3 | PRISON | downtown or mdepot | 95.2 s | 2423 | 312 / 316 | at an exit |

"Came from" is not in the file: the player stands on a start spot, and spots are tied to an
origin level. Skill is Recruit (0): the mounted guns turn at 0.52 rad/s, which
`Skill_GetCannonTurnSpeed` returns for skill 0 only. DEMO1 and DEMO2 give all weapons with
ammunition -1 about two seconds in, so the player used a cheat.
