# cvar-ranges audit

Verifier: `litellm/deepseek-v4.1-flash` (variant: `high`)
Date: 2026-12-05
Tree: HEAD `bfb9f3f`, uncommitted `src/engine/engine_subsystems.c`
Subject hash: `15b6f0a69ba33fa618ca2de66f4eb7d42bf967f8fb4c3f5bbd907cddaafdb7c8`
Decomp: `/home/coleshores/tools/ws/tnp_snapshot_v2/decomp/tnp_decompiled.c`

**Verdict: PASS.** The seven slider ranges/defaults and the `CD_ACTIVE` default match retail.
No blocking issue found.

## Scope

`git diff --stat -- src/engine/engine_subsystems.c` = 19 insertions / 16 deletions, one block
(`CON_Init`, ports `engine_subsystems.c:1232-1256`). Only the comment, `CD_ACTIVE`, and the seven
sensitivity/volume registrations change. No other cvar in the file is touched.

The tree also contains concurrent, unrelated uncommitted `net/dispatch.c`, `net/dispatch.h`,
`net/stat_write.c`, and `net/stat_write.h` work. Those are not cvar changes and were not reviewed
here; they do not affect `CON_Init` or the runtime checks below.

## Decomp evidence (raw bytes)

| cvar | retail default | clamp |
|---|---|---|
| `MouseSensitivityX/Y`, `JoySensitivityX/Y` | `0x3f000000` = 0.5 (`:49857-49860`) | `CON_ClampVariable(...,0,0x3f800000)` (`:49862-49865`) |
| `midi_volume` | `0x3f800000` = 1.0 (`:140692`) | `[0,0x3f800000]` (`:140693`) |
| `cd_volume` | `0x3e4ccccd` = 0.2 (`:132935`) | `[0,0x3f800000]` (`:132936`) |
| `snd_volume` | `0x3f000000` = 0.5 (`:135671`) | `[0,0x3f800000]` (`:135672`) |
| `cd_active` | `0x3f800000` = 1.0 (`:132941`) | none in retail |
| `midi_active` | `0` (`:140695`) | none in retail |
| `snd_active` | `0x3f800000` = 1.0 (`:103962`) | none in retail |

All port values match: `0.5f` -> `0x3f000000`, `1.0f` -> `0x3f800000`, `0.2f` -> `0x3e4ccccd`.

## Registration flag semantics

`FUN_0042f910(name, default, fourth)` stores the default as the raw float and, when the fourth
argument is nonzero, sets the flag word to `2`. That is the archive bit, **not** the clamp.
Retail clamps separately via `CON_ClampVariable`, which writes min/max and ORs flag `1`
(`CON_FLAG_CLAMP`). The port's `CON_FLAG_CLAMP` + min/max therefore reproduces retail clamping;
the clamp is not implied by the `,1` argument. This distinction does not change the diff's
behaviour and needs no code edit, but the comment should not be read as "the fourth argument is
the clamp".

## Runtime validation

Built out-of-tree in `/tmp/kilo/tnp-cvar/src` so the repository stayed untouched. The clone's
`engine_subsystems.c` hash equals the subject hash, and `engine_subsystems.o` was force-rebuilt
before relinking (`make` alone had reused the copied object).

Defaults / bounds (`./tnp_engine --frames 1 +...`):

```
MouseSensitivityX = 0.5 [0.00, 1.00]
MouseSensitivityY = 0.5 [0.00, 1.00]
JoySensitivityX = 0.5 [0.00, 1.00]
JoySensitivityY = 0.5 [0.00, 1.00]
MIDI_VOLUME = 1 [0.00, 1.00]
CD_VOLUME = 0.2 [0.00, 1.00]
SND_VOLUME = 0.5 [0.00, 1.00]
CD_ACTIVE = 1 [0.00, 1.00]
MIDI_ACTIVE = 0 [0.00, 1.00]
snd_active = 1 [0.00, 1.00]
```

Paired write/query (`+CVAR N +CVAR`) confirms the port clamps on write:

| write | resulting value |
|---|---|
| `+MouseSensitivityX 5` | 1 |
| `+MIDI_VOLUME 5` | 1 |
| `+CD_VOLUME -1` | 0 |
| `+SND_VOLUME 9` | 1 |
| `+CD_ACTIVE 2` | 1 |
| `+snd_active -1` | 0 |
| `+MIDI_ACTIVE 3` | 1 |

`make run` completed frames 1-3 with rc=0. `make boundary` printed `PAL boundary OK`, rc=0.

## Tests

- `menu/tests/menu_selftest`: 98 checks, 0 failures (rc=0)
- `console/tests/console_selftest`: 62 checks, 0 failures (rc=0)
- `console/tests/console_ui_selftest`: 23 checks, 0 failures (rc=0)

No test encodes the old `0..100` ranges. The only cvar-name assertions are in
`src/engine/menu/tests/menu_selftest.c:275-302`, and they assert the new `[0,1]` defaults
(0.5 / 1.0 / 0.2 / 0.5). A repo-wide grep for the seven names under `*_selftest.c` returns only
those new-range assertions.

## Findings

- **INFO (no action)** — Retail's fourth `FUN_0042f910` argument is the archive bit, not the
  clamp; `[0,1]` comes from `CON_ClampVariable`. Port semantics are correct.
- **INFO (pre-existing)** — `midi_active`, `cd_active`, and `snd_active` have no retail
  `CON_ClampVariable`, but the port registers all three with `CON_FLAG_CLAMP [0,1]`. Since they
  are 0/1 toggles and the clamp lines were already present (the diff only changes `CD_ACTIVE`'s
  default), this is a safe port invariant, not a regression. `menu-values.md` already discloses
  the missing retail clamps.
- **INFO (scope)** — Unrelated concurrent `net/` changes are present in the tree; they are not
  part of this diff and are not covered by this audit.

## Disclosures reviewed

The joystick port-extension disclosure is unchanged: `src/engine/input/input.h:56` still marks
gamepad menu navigation as a `DISCLOSED PORT EXTENSION`, and `docs/PHASE3-TRACKER.md:49` still
records the joystick menu mapping as a disclosed port default. Neither file is in the diff.
