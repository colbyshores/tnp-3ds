# Adversarial verification: actor_fx / scene actor effects / hud_pdd glyphs

- Reviewer model: litellm/deepseek-v4.1-flash
- Variant: high
- Reviewed: 2026-12-23
- Verdict: **FAIL (parity defects present)**. Six concrete behavioural
  divergences from `evidence/tnp_decompiled.c` were found; all are in
  `actor_fx.c`/its scene call site. `hud_pdd.c` clipping was checked and no
  out-of-bounds write was found for the requested sizes/offsets.

## Findings

### F1 — Effect counts use truncation where retail loops count ceil(p) (effects 8, 51, 10)
`number()` is `(int)f` clamped to 1000 (`actor_fx.c:53`), and cases 8/51/10 use
it for the spawn count (`actor_fx.c:545-563`). Retail wrappers `0x4238d0`
(effect 8) and `0x423920` (effect 51) test `p[2] == 1.0` specially and then do
`do { spawn(); i++; } while ((float)i < p[2])`, which is `ceil(p[2])` for
fractional values, and `0x4235d0` (effect 10) likewise loops while
`p[2] > local_14` (ceil) with a separate `p[2] == 1.0` branch.

Failing scenarios:
- effect 8 or 51 with `p[2]=0.5`: retail spawns 1 piece; port spawns 0.
- `p[2]=2.5`: retail spawns 3 pieces/explosions; port spawns 2.
- effect 10 with `p[2]=1.5` and `p[3]<=0`: retail takes the multi branch
  (random x/y offset and random z in `[0,height)`); port sees `n==1`, takes the
  single branch and puts z at exactly `height/2`, one sprite instead of two.

### F2 — Trail/streak/wake teleport cut-off and sum check are not retail
Retail `0x423c50` (17), `0x424e20` (23), `0x426ed0` (54), `0x427220` (56)
all gate on "any coordinate differs by >= 1e-6"; there is no maximum step.
Port `Scene_FxRun` computes `r = sum |delta|` and sets `moved = moved && r < 512`
(`actor_fx.c:529-534`, `FX_JUMP` line 27). The header calls this a port
decision, but it changes the picture.

Failing scenarios:
- effect 17 actor teleported 600 units (or an effect-23 round moving 600):
  retail emits trail/streak sprites over the whole path; port emits none.
- actor moving `(300,300,0)` in one frame: each axis delta is below 512 but the
  sum is 600, so port suppresses the trail retail draws.
- at 10 fps any rocket/tachyon above 5120 units/s is silently trail-less.

### F3 — `due()` probabilities are wrong at high frame rates (effect 24, thrift flame smoke)
`due(rate)` returns `(int)(F.dt*rate) > byte()` and `byte()` is 0..255
(`actor_fx.c:51-55`), so the per-frame probability is
`(floor(dt*rate)+1)/256` (the +1 because byte may equal the threshold).
Effects 24/25 use the inverted threshold directly (`actor_fx.c:592-594`).
At `dt=0.001` (1000 fps):
- effect 24 (`rate=512`): `floor(0.512)=0`, so it still emits with
  probability 1/256/frame = 3.9/s instead of retail's 512/256 = 2/s.
- thrift flame smoke (`rate=640`): same, 3.9/s instead of 2.5/s.
At 10/30/60 fps the error is smaller (e.g. 512/60: 9/256 vs 8.33%), but the
extra outcome is systematic at every rate.

### F4 — Effect 30 "one ring" state is per slot and survives slot reuse
Retail `0x425ac0` clears bit `0x40000` on the actor itself at the end
(`param_1[10] &= ~0x40000`). Port keeps `g_slot[slot].over` and only resets it
when `effect` changes or `seen != g_frame-1` (`actor_fx.c:621-624`, 538-543).
If an effect-30 actor dies and a new effect-30 actor occupies the same slot on
the next rendered frame, `effect` is unchanged and `seen` is still
`g_frame-1`, so `over` stays 1 and the new actor's ring never spawns (retail
would spawn one because the new actor carries bit `0x40000`). The same
suppression happens to any actor whose effect-30 flag is removed and later
re-added without an intervening effect change/frame gap.

### F5 — Effects run for spritetypes retail refuses
`scene_draw_entities` calls `scene_run_effect` before checking
`Sprite_ActorVisible` (`scene.c:3241-3246`), and `scene_run_effect` does not
test spritetype. Retail `VP_RenderActor` (`0x4907a0`) only dispatches the
effect table in the normal branch when `*(char*)(actor+0xb) < 5`; spritetype
>=5 returns without running the effect (except the separate `flags&0x20`
NOSPRITE and `flags&0x8000` POLYOBJ branches). Scenario: actor with flags
`0x40000`, spritetype 5, not NOSPRITE/POLYOBJ: retail draws no effect, port
spawns puffs/particles and consumes RNG.

### F6 — Net effect 32 draws the two lines of every thread in the opposite order
Retail `0x426060` draws the offset line (`color glow+0xa8`) first and the
original thread (`glow+0xa4`) second. Port draws `glow+0xa4` first and the
offset line second (`actor_fx.c` net(), lines ~425-449). With translucent
flags (`SPRITE_AF_BLEND`/`BLEND_REV` passed through from the actor) the
translucency table is applied to the already-written background, so pixels
where the 1-px lines overlap (or land on the same pixel after projection) get
a different final colour; the two write orders are not commutative.

## Checks that did NOT falsify the code

- **Effect table coverage (1):** parsing `SCRIPTS.RPC` writes to field 63
  (`DPSF/DPMF 63`) found exactly the 26 values claimed in `actor_fx.h`:
  6, 8, 10, 16..25, 28, 30..34, 36, 37, 51, 53, 54, 56, 58, plus -1 writes
  from `AttachedOverrideAI`/`TurnOffMus` that `scene_run_effect` rejects.
  `ChunkThrower` computes `p[2] = RAND(3)+1` and `FlamethrowerFireAI`
  perturbs `p[4]` at run time, but both are counts/parameters, not effect ids.
  `w_plasma_burst2` leaves `p[2]=0`; see "not verified" for the resulting
  effect-56 question.
- **Flame/beam/gauss/smoke/trail transforms (2):** the per-sprite offsets,
  scales, lifetimes (`INSTANT=0.02`, trail 0.4, smoke 0.5, wake 0.15/0.3),
  flags (BRIGHT/OVER/UNDER/FALLS/FALLS_SLOWLY), colour/remap copies and the
  32-unit beam step match `0x423180`, `0x423c50`, `0x424030`, `0x424430`,
  `0x424820`, `0x4245d0`, `0x424e20`, `0x425060`, `0x425260`, `0x425ac0`,
  `0x425d30`, `0x426060`, `0x4264b0`, `0x426620`, `0x426970`, `0x426b80`,
  `0x426d50`, `0x426ed0`, `0x427220`. Beams (effects 20 and 23) are pure
  sprite/streak emitters in retail; there is no wall/actor raycast or
  endpoint clamp to match.
- **Per-slot previous position (3):** retail keeps previous origin in the
  per-actor render scratch (`0x486ac0` copies origin after `VP_RenderActor`);
  port's `g_slot[].at` matches that, including surviving a slot's actor death
  and being overwritten by `Scene_FxSeen`. `Scene_FxReset` clears puffs and
  slots on map-pointer/signature change or clock rewind. A same-map save load
  was not traced to a reset (see below).
- **dt edge cases (4):** `dt=0` freezes and keeps `used` sprites; `scene_clock`
  clamps dt to 0.1; `animate()` has a 64-step guard and `Scene_FxStep` guards
  `dt>0`. NaN effect/p counts fall through `number()` to 0 and
  `scene_run_effect` rejects NaN effect (`!(NaN>=0)`). No write to entity,
  actor or script state occurs in `actor_fx.c`; RNG is its own LCG.
- **`hud_pdd.c` frame-buffer writes (6):** `put()` checks x/y/w/h/rows;
  `fill()` delegates to `put()`; `blit()` clamps `u`/`v` starts and stops at
  `HUD_PDD_W`/`HUD_PDD_H`, and `column[]`/`row[]` are sized `HUD_PDD_W+1` and
  `HUD_PDD_H+1` so the `+1` reads at x=319/y=134 are in bounds. For 320x240
  and 320x200 with `rows=135`, columns map to 0..319 and rows to 0..134;
  writes stay in rows `< min(h,panelRows)` and columns `< w`. Glyphs with
  negative x/y and past right/bottom are clipped by the same tests; `originX/Y`
  subtraction cannot underflow for real glyph metrics.

## NOT verified

- The compiled table `0x4efc08` itself is not present in the decompiled C
  export (only its four call sites and the target functions are), so I could
  not confirm the exact index→function mapping for unused entries (0..5, 7, 9,
  11-15, 26, 27, 29, 35, 38-50, 52, 55, 57, 59, 60) or whether any script
  reaches entry 0 by leaving the effect field at its default while setting
  bit `0x40000` (e.g. `mounted_laser`/`FireMegalaser` OR `0x40000` into field
  57 rather than field 47).
- Effect 56: port computes strand count as `number(p[2]*0.15)`; the only
  shipped spawn `w_plasma_burst2` sets `p[2]=0`, which would make the port
  emit zero plasma puffs. I could not recover the hidden x87 operand of
  `lVar13` at `0x427220` from the C export, so I cannot state the correct
  formula or confirm whether retail also emits nothing there.
- Exact per-second counts were derived from the probability formulas, not
  executed in a harness; no build/run of the port or parity tools was done.
- Save-game load and demo-end reset paths in engine_frame/engine_save were not
  traced; only `scene_clock`'s map/signature/clock-rewind rule was read.
- Effect 32's knot table and exact glow modulus were not line-by-line
  re-derived; only the draw order was compared.
- `hud_pdd.c` was not run under ASan; the bounds conclusion is from source.

## Resolution

By the drafter of the code (Claude Opus 5.6), 2026-12-23. Not yet verified by a second model.

| Finding | Verdict | Evidence | Change | Test |
|---|---|---|---|---|
| F1, counts | Real for 8, 51 and 10, which count while they are below the number. Shipped numbers are whole, so nothing changes in play. The other effects convert first (0x43e510) and were right | 0x4238d0, 0x423920, 0x4235d0 | `turns()` rounds up; effect 10 takes the middle only for exactly 1 | `scene_fx_realtest`: 2.5 pieces are 3, 1.5 explosions 2 |
| F2, no trail after a long step | Real as a contract. The rule stays a port decision, but the fixed 512 units are gone | | An actor counts as another one, or as teleported, when it is more than 64 units further than twice its speed explains. A fast projectile keeps its trail at any frame rate | a step of 2000 units at that speed trails, 200 units without speed does not |
| F3, `due()` | **Refuted.** The compare is retail's own: 18 and 22 go on when the byte is *below* the rate, 24 and 25 when it is *not above* it, so the extra 1/256 is in the binary | 0x424b45 `jge`, 0x4242db `jge`; 0x425095 `jg`, 0x425295 `jg` | None | |
| F4, ring and reused slot | Real when the slot is taken again between two pictures | 0x425ac0 clears the flag in the actor | The same rule as F2 starts the slot's state anew | the next actor in the slot has its ring |
| F5, spritetype from 5 up | Real in the code, no shipped case: the scripts write 0, 2, 3 and 4 to +0x130, never more | 0x4907a0 | The condition is retail's now | |
| F6, order of the lines | Real | 0x426060 | The offset line first | |
| Open: effect 56 | Right as it is. The lost operand is p[2]: `fld [ebp+0x54]`, times 0.15, 0x42722b. `w_plasma_burst2` leaves it at 0, and the shot's own routine then sets it: on the recorded route it is 25 and 50, i.e. 3 and 7 strands | 0x427220; route log, 224 frames | None | |
