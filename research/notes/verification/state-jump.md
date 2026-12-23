# State-jump verification

Model: **deepseek-v4.1-flash** (`litellm/deepseek-v4.1-flash`)

Subject: `evidence/change.diff`, commits
`0f693b0` (A: actor-grid flag 0x4000 is state) and `b422cc3`
(B: `I_JZ`/`I_JNZ` test the bare dword whatever its type).

Method: read-only review of the tree, the diff, `evidence/tnp_decompiled.c`
and `evidence/SCRIPTS.RPC`. I compiled and ran the two self-tests that do not
need game data into `/tmp` (not in the tree): `vm_selftest` 1319 checks / 0
failures, `prims_motion_selftest` 319 checks / 0 failures. I did not run
`engine_level_selftest` (no map packs in this copy).

Tool caveat found while checking scripts: `evidence/rpc_dis` starts a *routine*
at `codeAddr+1` instead of `codeAddr+2`, so any routine whose `argc` byte is
nonzero (e.g. `Skill_AdjustMedStation`) is decoded from the wrong byte and can
look shifted. Services (`locals` only) decode correctly. I re-decoded the
object with a corrected local decoder (outside the tree) and all script
line/operand statements below come from that corrected decoding. In the
corrected output string index 0 of `SCRIPTS.RPC` is `"NULL"`.

## Findings

### A1 (HIGH) Carried actors keep 0x4000 without the position/block revalidation of 0x474b10

- Code: `src/engine/engine_level.c:479-481` (`actor_recreate` does `*e = a->e;`
  and then overwrites origin/yaw). The copy carries saved flags 0x4000 and
  0x10000 verbatim. There is no `grid_set`/`grid_flag` call anywhere in
  `actor_recreate` (lines 468-491).
- Spec: `FUN_00474b10` (`evidence/tnp_decompiled.c:102636`): after the copy,
  `puVar3[0x47] = puVar3[0x47] & 0xffffbfff; FUN_00402980(puVar3);`
  (`0x474b10` lines 102646-102664). So retail clears 0x4000 and re-links at the
  destination origin; `FUN_00402980` (`evidence/tnp_decompiled.c:1245`, lines
  1256-1262) refuses when x/y is outside the actor grid or `0x10000` is set.
- Why the port never repairs it: `Entity_Spawn` at `engine_level.c:472` fires
  `WorldEffects_OnSpawn`, which calls `grid_note` at the spawn origin
  (`world_effects.c:227-228`). For a carried item `carry_recreate`
  (`engine_level.c:545-547`) spawns at the same stored origin `at` that is
  then written by `actor_recreate`; so `lastPos == origin`. `grid_upkeep`
  (`world_effects.c:252-259`) requires `ENTITY_FLAG_GRID_LINKED` and an origin
  change, or `!wasLive`; after `OnSpawn` `wasLive==1` and the origin has not
  changed, so it does nothing. The stale 0x4000 survives indefinitely while
  the actor stands still.
- Concrete failing input: a carried actor (player, item or weapon) saved with
  0x4000 set, whose copied origin lies outside the destination map's actor grid
  (or whose copied flags are 0x4000|0x10000), followed by `WARPTO <map>`.
  `carry_recreate` line 547 uses the old map's coordinates for items, so a
  map with a different grid extent reproduces this. Port keeps 0x4000; retail
  clears it in 0x474b10. The same applies to the player when the arrival
  `WorldStartSpot` is outside the destination grid or 0x10000 is set.
- Evidence examined: `FUN_00474b10` decomp, `actor_recreate`, `carry_recreate`,
  `WorldStartSpot` path in `do_warp`, `WorldEffects_OnSpawn`,
  `grid_upkeep`. Whether the shipped map pairs actually move a linked carried
  item's stored origin outside the destination face grid was not run (no packs
  in this copy) - that reachability detail is unverified, the code/spec
  mismatch is not.

### A2 (MEDIUM, reachability partial) `player_restore` re-applies saved 0x4000 after the load fix-up

- Code: `save_apply` calls `unlinked_restore` (`engine_level.c:348`), which
  runs `WorldEffects_Tick(0.0f)` (`engine_level.c:289`). On a fresh load
  `S.wasLive` is all zero (`WorldEffects_Uninstall` does `memset(&S,0,...)` at
  `world_effects.c:1525`), so `grid_upkeep` line 252 links every live actor
  and `grid_flag` clears 0x4000 for any actor with `0x10000` or an outside
  origin. Then `game_install` calls `player_restore` (`engine_level.c:981`),
  which executes `seti(Entity_At(pool, g->player), O_FLAGS,
  geti(&was[g->player], O_FLAGS))` (`engine_level.c:518`) and raw-assigns the
  saved camera entity (`engine_level.c:521`). Both put the saved 0x4000 back
  without relinking or revalidating.
- Spec: `FUN_00473b00` (`evidence/tnp_decompiled.c:101895`): for flags with
  0x4000 it clears the bit and calls `FUN_00402980` (lines 101924-101927);
  with 0x10000 set `FUN_00402980` refuses (decomp 1254-1257). The result is
  "out", not "in".
- Concrete failing input: save at a moment where a linked actor has
  `0x4000|0x10000` and is standing still. The new state model explicitly
  allows that state and `test_grid` in `prims_motion_selftest.c` constructs it
  (line 656: "blocked later, it stays in while it stands still"). On load:
  generic actors are fixed by `unlinked_restore`, but if that actor is the
  player, `player_restore:518` writes the saved 0x4000 back. The next
  `grid_upkeep` sees 0x4000 set but origin == lastPos (lastPos was written by
  `grid_note` during the load Tick), so it does not call `grid_flag`; the
  player stays apparently linked although retail has it out. Same for a saved
  camera entity restored at line 521 if its saved origin is outside the grid or
  it carries 0x10000.
- Evidence examined: `save_apply`, `unlinked_restore`, `player_restore`,
  `FUN_00473b00`. I did not find a shipped SCRIPTS.RPC path that ORs 0x10000
  into the *player's* actor flags (`player_spawn` clears 0x10000 at
  `SCRIPTS.RPC` 0xb201-0xb207), so "player actually gets 0x10000 while
  linked" through shipped scripts is **unverified**; the path is reachable
  through the same actor-flag write used by shipped scripts and directly by
  engine code/tests.

### A3 (MEDIUM) Moving brushes never re-set 0x4000 after `unlinkActor`; `poly_move` only bumps `linkedAt`

- Code: `poly_move` ends with
  `if (!Entity_HasFlag(e, ENTITY_FLAG_BLOCK_GRID)) Entity_Linked(S.pool, slot);`
  (`world_effects.c:816-817`). It never sets `ENTITY_FLAG_GRID_LINKED`.
  `grid_upkeep` (`world_effects.c:252-259`) only calls `grid_flag(g,e,1)` when
  the flag is *already* set (`Entity_HasFlag(e, ENTITY_FLAG_GRID_LINKED) && moved`)
  or `!wasLive`.
- Spec: the brush motion loop of `FUN_00402b80` calls `FUN_00462920` for
  branches with 0x8000; inside it (`evidence/tnp_decompiled.c:89313`) the
  mover is unlinked when 0x4000 is set and at the exit
  `if ((flags & 0x10000)==0) FUN_00402980(actor)` links it regardless of its
  previous link state. So a brush with flags 0x4000 clear that moves inside
  the grid becomes linked in retail.
- Concrete failing input: an ordinary brush (polyobj slot) after
  `unlinkActor(brush)` (or a brush created outside the grid), then give it
  non-zero velocity / move-dest/turn speed and run a frame so `poly_move`
  moves it. `Entity_Linked` runs, `lastPos` is updated by `grid_note`, but
  0x4000 remains clear forever. Retail sets 0x4000 at the end of the move.
  Shipped scripts do call `unlinkActor` on polyobjs in `PolyDestroy`
  (corrected decode 0x4417, flags 0x10060 include 0x10000 and it is being
  destroyed), and the port primitive is directly callable; whether a shipped
  brush is unlinked *without* the 0x10000 bit and then moved was not found -
  that script-level reachability is unverified.

### A4 (LOW) `grid_set(slot,0)` clears 0x4000 unconditionally, unlike 0x402a60's in-grid/head test

- Code: `world_effects.c:209-210` clears the flag whenever `entity` and grid
  exist, regardless of origin or list membership.
- Spec: `FUN_00402a60` (`evidence/tnp_decompiled.c:1293`) clears 0x4000 only
  if the bit is set, the computed x and y cells are in range, and the cell
  head is non-NULL (lines 1303-1323). If the actor's flag is set while its
  origin is outside the grid, retail's unlink is a no-op and the flag stays
  set.
- Concrete input: a linked actor whose origin was written directly outside
  the grid (a script member write to 0x68/0x6c, or `Entity_SetOrigin`, with
  no `moveActor`), then `unlinkActor`, then move it directly back inside and
  leave it standing. Retail's flag never clears (0x402a60 no-ops while
  outside), so it remains linked; port clears it in `grid_set` and
  `grid_upkeep` will not restore it while it is still (flag clear below).
- Evidence examined: `FUN_00402a60`, `grid_set`, `grid_upkeep`. Shipped
  scripts mostly use `moveActor`/`dyn` primitives and I found no shipped
  script sequence of direct origin write + unlink on a non-subactor; this is
  a code-level state divergence with unverified script reachability.

### A5 (MEDIUM, shipped script path) `grid_upkeep` reacts to direct origin writes that retail never links/unlinks

- Code: `grid_upkeep` lines 252-258 relinks/clears any actor whose 0x4000 is
  set and whose x/y changed since the last Tick. `Entity_Linked` is called on
  a changed linked actor, and `grid_flag` clears the flag when the new origin
  is outside or `0x10000` is set.
- Shipped script evidence: `CameraThink` writes the camera actor's own origin
  directly with `I_DPSF 1a/1b/1c` at 0x11334/0x1133a/0x11340;
  `CameraLookThink` at 0x114d0/0x114d6/0x114df; `CameraStopLook` at
  0x11451/0x1145b/0x11468 (member writes); `CameraUpdatePosition` writes
  self origin at 0x11bf5/0x11c06/0x11c49/0x11c4f (corrected decode). The
  `Camera` service at 0x1112d sets `I_EXSI 47; I_PSHID 0x40010060; I_BOR;
  I_DPSI 47` (0x11142-0x1114a), i.e. camera actor gets 0x10000 NO_GRID while
  `EngineCamera_Spawn` spawned it in-grid and `OnSpawn` had set 0x4000. Retail's Actor_Create calls 0x402980 at spawn and then the script's
  direct writes never call 0x462920/0x401560, so 0x4000 stays set on the
  camera actor even after its origin changes; the port's upkeep sees the
  origin change and `grid_flag` clears 0x4000 because of 0x10000. Result: on
  the first moved camera frame port has the camera actor out of the grid while
  retail has it in (and port's camera 0x4000 stays out thereafter).
- Concrete input: normal game start: `EngineCamera_Spawn` spawns camera at
  `player origin + (0,0,512)` (inside grid; 0x4000 set), `Camera` service ORs
  0x40010060 (0x10000 set), then `EngineCamera_Frame` -> `CameraUpdatePosition`
  writes the origin directly, then `WorldEffects_Tick` runs. `grid_upkeep`
  sees 0x4000 set and origin changed -> `grid_flag` clears 0x4000. Retail keeps
  it set. This is not a crash today because the camera is not solid
  (`world_collide.c:539` requires WC_F_SOLID 0x4 and camera flags 0x40010060
  lack it), but it is a real flag-state divergence, is saved in snapshots, and
  is transmitted by `NetEntityDelta_Write` (which serializes `+0x11c` flags,
  `entity_delta.c:90,179,238`) and `--demo-state` (FIELDS includes
  `ENTITY_O_FLAGS`, `engine_demo.c:390`).
- Evidence examined: corrected decode of `Camera` service /
  `CameraUpdatePosition` / `CameraThink`, `engine_camera.c:72-97`,
  `world_effects.c:236-263`, `entity_delta.c`, `engine_demo.c`.

### A6 (LOW, intra-frame) `shove` leaves the pushed actor's 0x4000 untouched until Tick

- Code: `src/engine/world/world_collide.c:1812-1874` (`brush_meets`/`shove`):
  `shove` calls `Entity_Linked(S.pool, slot)` at line ~1870 but never calls
  `grid_set`/`grid_flag`. In the port the pushed actor's 0x4000 is left as-is
  after origin is overwritten (line ~1865).
- Spec: the push path in `FUN_00402b80`/`FUN_00462920` calls `FUN_00402a60`
  before moving and `FUN_00402980` after when not blocked
  (`evidence/tnp_decompiled.c:92568,92577`), so an actor pushed out of the
  grid or with 0x10000 set loses 0x4000 at push time.
- End-of-frame masking: `grid_upkeep` usually repairs this at the next
  `WorldEffects_Tick` if the origin changed and 0x4000 is still set (lines
  252-258 call `grid_flag`), so the permanent divergence needs the pushed
  actor's net origin to return to its previous `lastPos` in the same frame
  (e.g. two brush pushes out and back) while 0x10000 is set, or an observer
  between the brush pass and `WorldEffects_Tick`. Shipped-script reachability
  of that exact interleaving is unverified; normal out-of-grid push is
  corrected same frame by upkeep, so severity is LOW.
- Evidence examined: `world_collide.c` shove body, decomp 92568/92577,
  `grid_upkeep`. Also note the temporary (one-frame) window can affect later
  actor motion in the same `World_Tick` because `actor_in_way` /
  `brush_meets` require `ENTITY_FLAG_GRID_LINKED` (`world_collide.c:539`,
  1818).

### B1 (HIGH) `JZ`/`JNZ` on a resolved string tests a pointer, not the string-table id

- Code: `src/engine/pcode/vm.c:2024-2025`:
  `if (a.tag == PCV_STRING) isZero = (a.v.s == NULL);`
  The comment admits "retail has the id here". A resolved literal is
  `PCV_STRING` with a non-NULL pointer (PUSHS resolution in `vm.c`; string
  index 0 is `"NULL"` in `SCRIPTS.RPC`).
- Spec: PC_Interpret cases 0x76/0x77 (`evidence/tnp_decompiled.c:78375-78392`)
  pop the dword and compare it directly to 0; PUSHS (case 5,
  `evidence/tnp_decompiled.c:76932-76938`) pushes the string-table ID into
  the dword and tags it 3, so index 0 has raw dword 0. For `PUSHS 0` (text `"NULL"`) retail takes `JZ` and does not
  take `JNZ`; port says the pointer is non-NULL and takes the opposite
  branch. Example bytecode: `I_PUSHS 0x0000; I_JZ target` (and same with
  `I_JNZ`). Non-zero string ids agree only because both are "non-zero".
- Nuance: unresolved strings arrive as `PCV_STRING_INDEX` and the new code's
  `a.v.i == 0` handles those correctly; the bug is specifically resolved
  `PCV_STRING` (literals that match the object's table, and primitive return
  strings such as `keyString` defaulting to `PUSHS "NULL"`). In the shipped
  `SCRIPTS.RPC` I found string id 0 `"NULL"` used as a literal 21 times but
  did **not** find a direct `I_PUSHS "NULL"` followed by `JZ`/`JNZ`; no
  shipped script reaches this path by direct disassembly. So the input is
  valid bytecode but its presence in shipped scripts is unverified.
- Also `PCV_STRING_INDEX` with index 0 is tested correctly; entity 0 and -1,
  int, float +0/-0/NaN, code 0 were checked (see "checked right").

### B2 (HIGH for spec, latent in scripts) Compare/logic/arithmetic still fault on resolved strings where PC_Interpret uses the id dword

- Code: `src/engine/pcode/vm.c:1870-1872` (binary arithmetic/logic via
  `Pcode_ValueArith`), `1886-1888` (BNOT/LNOT/NEG), `1911-1913`
  (TEQ..TGE), `2048-2050` (JEQ..JGE). `values.c:315-316` converts
  ENTITY/CODE/STRING_INDEX to INT (`pcv_raw`), but **PCV_STRING is not
  converted**:
  - `values.c:322-324,346-348,366-368`: ADD/SUB/MUL/DIV/MOD return
    `PCODE_VALUE_ERR_TYPE` for `PCV_STRING` (and VOID).
  - `values.c:406-423,458-460`: BAND/BOR/BXOR/BNOT/SHL/SHR return
    `PCODE_VALUE_ERR_TYPE` for `PCV_STRING` and also for **float** operands
    (they require `PCV_INT` after `pcv_raw`, which does not convert FLOAT);
    original bitwise cases of PC_Interpret use the raw dword regardless of
    tag.
  - `values.c:498-505`: TEQ..TGE / JEQ..JGE return `PCODE_VALUE_ERR_TYPE`
    when either side is `PCV_STRING` and the other is not `PCV_STRING`
    (e.g. string id vs `PUSHZ`).
  - `vm.c:748-762` / `2060-2071`: JGTZ/JGEZ/JLTZ/JLEZ use `pc_zero_like`,
    which rejects PCV_STRING, PCV_STRING_INDEX and PCV_CODE. Original cases
    0x82-0x85 (`evidence/tnp_decompiled.c:78639-78663`) compare the raw
    signed dword with zero.
  - `vm.c:1540-1542` (I_ALT) and `1581-1583` (I_INC/I_DEC) fault on
    resolved `PCV_STRING`; original ALT/INC raw-dword cases do not.
  - `vm.c:1435-1438` (extract local/global string slot as non-string) and
    `vm.c:1935-1937` (CVIF/CVFI on an unresolved `PCV_STRING` not in the
    object string table) are further `PCVM_TYPE` sites where retail reads the
    raw dword.
- Spec: every arithmetic/compare/logic case of `PC_Interpret` (decomp
  76900-78900) selects only on "tag == 2 (float)" and otherwise uses the raw
  dword: e.g. ADD (case 0x08), SUB, MUL, DIV, MOD, TEQ..TGE, JEQ..JGE,
  BAND..SHR, BNOT/LNOT/NEG, JGTZ..JLEZ as quoted above. A string id is an
  ordinary integer dword in those operations.
- Concrete failing inputs:
  - `I_PUSHS "NULL"` (id 0) `I_PUSHZ I_TEQ`: port faults `PCVM_TYPE`
    (`values.c:500`); retail compares 0 == 0 -> true.
  - `I_PUSHS "NULL" I_PUSHN1 I_BOR`: port faults (`values.c:406`); retail
    `0 | -1 = -1`.
  - `I_PUSHF 2.0f I_PUSHN1 I_BAND`: port faults (`values.c:406`); retail does
    raw `0x40000000 & 0xffffffff`.
  - `I_PUSHF 2.0f I_BNOT`: port faults (`values.c:421`); retail `~0x40000000`.
  - `I_PUSHS 0 I_JGTZ`: port faults in `pc_zero_like`; retail sees
    `(int)0 > 0` false. (Same with `PCV_STRING_INDEX`, `PCV_CODE`, `PCV_VOID`.)
- Shipped-script reachability: I searched the corrected decode of
  `SCRIPTS.RPC` for string producers (`PUSHS`, `EXLS/EXSS/EXMS/EXNS/EXGS`)
  followed by an operator without a call. The string/string compares found
  (`EXMS; PUSHS; JNE`, `keyStringFor; PUSHS; JEQ`, etc.) are string-string
  and do not fault. `StockBackpack` stores the result of `invDropCode`
  (`PUSHS "w_shotgun"` -> resolved string) in local `04` via `I_DPLS 04`,
  then executes `I_EXLS 04; I_CVFI`; this works in port because `CVFI`
  resolves the string and converts its index to int (`vm.c:1930-1934`,
  `values.c:574-584`). I found no shipped occurrence of string-vs-number
  compare, bitwise/arithmetic on a string, or J*Z on a string; those
  concrete failures are reachable through the instruction set and the
  comments' general intent but not demonstrated in the shipped script.
  `EXSE` (entity) direct to compare: `player_ai` 0x8e1c `EXSE 50; JNE` and
  `vehicleAI` 0x131f? `EXSC 17; PUSHN1; JEQ` exercise entity/code, which
  `pcv_raw` handles without fault (checked right below). `crouch_ai` is the
  only direct `EXSE -> JZ` in the scripts (weapon-in-hand slot 0).
- Note the separate semantic (not just fault) divergence in
  `Pcode_ValueCompare`: float vs int/entity is compared numerically, while
  retail compares the raw dword when the tags differ unless one is tag 2 and
  converts the other to float; for float/float or float/int the port matches
  retail's float promotion, but for `PCV_STRING` it faults instead of
  `(float)(int)id` or raw compare. `player_ai` 0x8e1c compares a float
  `EXNF 01` with an entity `EXSE 50` via `JNE`; no fault in either, values
  differ from raw-dword comparison if the float is non-integral (e.g. 0.0f
  vs entity 0 both compare equal; 0.5f raw bits vs entity 0 differ in both;
  entity index 2 vs 2.0f: port equal after float promotion, original raw
  0x40000000 vs 2 unequal).

### B3 (LOW, unreachable via scripts) `JZ`/`JNZ` still fault on `PCV_VOID`

- Code: `vm.c:2026-2031` refuses `PCV_VOID` with `PCVM_TYPE`.
- Spec: PC_Interpret cases 0x76/0x77 do not test the tag at all; they pop
  and test the dword. Void-returning primitives push nothing in the port
  (`vm_call_prim` skips `PCV_VOID`; checked in `vm.c`), and no opcode pushes
  a `PCV_VOID` value; so a void tag can only reach JZ/JNZ through the public
  C API (`PcodeVm_Push` with `pc_void`) or a bug. Marking as a spec
  incompleteness, not a shipped-script bug.
- If a void stack slot were present, original value would be whatever raw
  dword the stack slot holds (zero in a fresh stack); port faults instead.

### B4 (LOW) Other bare-dword opcodes that still reject types in port

- `PC_OP_POP` variable count (`vm.c:1956-1958`) requires `PCV_INT`; original
  POP pops raw dword regardless of tag.
- `PC_OP_CALL` (`vm.c` case around 2108) requires `PCV_CODE`; original case
  0x7a only converts tag 2 to int and otherwise jumps through raw dword.
- `PC_OP_DLY` / `I_JTAB`/`I_SWITCH` details were not exhaustively re-checked;
  JTAB at `vm.c` converts only tag FLOAT via CVFI and otherwise uses raw
  dword, which matches case 0x79. Listing POP/CALL as lower-priority parity
  gaps outside compare/logic/arithmetic.

## Checked and found right

- **A flag state on ordinary motion:** `motion_step` clears 0x4000 only after
  `wants_to_move` returns true (`world_motion.c:278`), then every exit
  through `fly_through` or collision `relink` (`world_motion.c:300`) calls
  `relink`, which sets 0x4000 only if cell is in range and `0x10000` is clear
  (`world_motion.c` relink / `world_effects.c:186-193`). All early returns
  before line 278 (null world/map/grid, dt <= 0, polyobj, subactor, preMotion
  destroyed/changed, speed > MAX_SPEED, wants_to_move false) match the
  placement of retail's unlink/link (after the sleep/speed tests and before
  collision), so a still/refused link is preserved. I checked each return in
  `world_motion.c:252-277`.
- **`grid_set(link=1)` guard matches 0x402980:** `world_effects.c:211`
  checks `0x4000|0x10000` before computing a cell and leaves an already
  linked or blocked actor alone (`FUN_00402980` decomp lines 1254-1261). A
  blocked actor linked before the block stays linked while standing still,
  and refuses a later link after being unlinked; the new `test_grid`
  assertions check this and pass.
- **Shoves, normal path:** end-of-frame `grid_upkeep` repairs an out-of-grid
  or blocked push when the origin actually changed during the frame; only
  the intra-frame window/net-zero displacement remain (A6).
- **Subactors:** `grid_upkeep` clears 0x4000 for `F_SUBACTOR` each Tick
  (`world_effects.c:250-251`); release (`unlinkSubactor`) leaves the child
  clear while still and motion relinks it when it moves via `relink`, matching
  the final subactor loop of 0x402b80 and the motion loop. The compiled
  `prims_motion_selftest` subactor test passes.
- **`moveActor`:** `prims.c:2234-2250` calls grid link 0, writes origin, then
  grid link 1: unlinks clears 0x4000, then 0x402980's guard/block/outside
  check relinks or refuses. Matches 0x401560/0x402a60/0x402980 for normal
  states.
- **dupspawn:** copy order in `prims_motion.c:290-298` performs unlink before
  copying flags 0x47/0x48 and link after, matching 0x44e530's
  unlink/copy/link order and the 0x402980 guard. `cb_create_like` dropping
  `S.wasLive[source]=0u` is safe because `Entity_Spawn` fires `OnSpawn`,
  which calls `grid_note` (line 228). (Test gap: `test_dupspawn` skips
  member 0x47, so the flag copy/link state itself is not asserted.)
- **Loaded game generic actors:** with `S.wasLive==0` after a swap,
  `unlinked_restore` links every live actor during `WorldEffects_Tick(0)`
  (validating origin/block), then explicitly unlinks those whose saved flags
  had 0x4000 clear (`engine_level.c:285-299`). That reproduces 0x473b00 for
  non-player actors, apart from the clock side effect noted (temporary
  `Entity_Linked` on out actors does not change their final flag).
  `save_take` runs `WorldEffects_Tick(0)` before snapshot, so subactors are
  out as at frame end.
- **Warp non-carried level actors:** target level actors are spawned normally
  with `OnSpawn`/grid; no stale state from old map because `WorldEffects_Uninstall`
  clears flags on all old slots and reinitializes S.
- **JZ/JNZ tag matrix (except B1/B3):**
  - `PCV_INT`: `v.i == 0`; matches raw dword.
  - `PCV_FLOAT`: union read as `v.i` compares raw IEEE bits; `+0.0f` bits 0
    -> zero, `-0.0f` 0x80000000 -> non-zero, NaN -> non-zero; matches
    PC_Interpret's bare-dword test (unlike JGTZ family, see B2).
  - `PCV_ENTITY`: 0 -> zero, -1 (0xffffffff) -> non-zero; matches raw
    entity slot/sentinel dword. This is the `crouch_ai` path and the new
    `test_jump_on_actor` (exs e/0x51 slot 0 vs 3, JZ/JNZ) passes 4 cases.
  - `PCV_CODE`: `v.code` read via `v.i` (same union storage) -> offset 0
    zero; matches raw code offset dword.
  - `PCV_STRING_INDEX`: `v.i` is the table index; index 0 -> zero; matches
    raw tag-3 dword. Only resolved `PCV_STRING` is wrong (B1).
  - `PCV_VOID`: faults (B3), not reachable from script/prim push.
- **JGTZ/JGEZ/JLTZ/JLEZ on int/entity:** `pc_zero_like` + `Pcode_ValueCompare`
  performs signed int comparison; matches cases 0x82-0x85
  (`evidence/tnp_decompiled.c:78639-78663`) for int and entity (entity
  converted by `pcv_raw`). On float, port uses floating comparison rather
  than raw `(int)bits`, differing only for -0.0 and NaN sign cases
  (latent; no shipped JGTZ/JGEZ/JLTZ/JLEZ on float found; only `I_JLEZ` on
  int local `DPLI 04` in scripts).
- **Script comparison/logic reachability:** corrected decode of
  `SCRIPTS.RPC`: direct JZ/JNZ predecessors are `EXSE` (only `crouch_ai`,
  entity), `EXLI/EXMI/EXNI/EXGI/EXSI` (ints/entities), `EXLF/EXMF/EXNF`
  (floats), `DPLI` (int), `LAND/LOR/TEQ` results (int); no `PUSHS`, code or
  void direct JZ/JNZ. `EXSE 50; JNE`, `EXSC 17; PUSHN1; JEQ`, `EXLE/EXME`
  compares, and `JLEZ` on int are served correctly by `pcv_raw` / numeric
  compare. `EXLS 04; CVFI` in `StockBackpack` works through the string-index
  path. Thus the new code fixes the actual `crouch_ai` type fault while the
  remaining string/float/void/bitwise cases are latent in the shipped script
  and require new/other bytecode.

## Can the new tests fail?

- Compiled and run: `vm_selftest` (including `test_jump_on_actor` and the
  changed `test_bounds_and_decode` JGTZ-on-code assertion) passed 1319/0;
  `prims_motion_selftest` (including the extended `test_grid`) passed 319/0.
  Both are capable of failing: `test_jump_on_actor` would fail if JZ/JNZ
  faulted on entity (as before) or always took/never took; it checks all four
  slot 0/3 x JZ/JNZ combinations. `test_grid` would fail on the old
  recompute-every-frame behavior (e.g. "unlinkActor holds while still" and
  "a link that was refused is not made up for").
- Weaknesses in the new tests:
  - `test_jump_on_actor` calls `expect_clean(&vm, run_self(...))` then
    `expect_int_top`, but only covers `PCV_ENTITY`; it does not cover
    string/id 0, `PCV_STRING_INDEX`, float -0/NaN, code, or VOID, so B1/B3
    pass unnoticed.
  - `test_bounds_and_decode` changed the JZ-on-code pointer check to JGTZ and
    asserts `PCVM_TYPE`. That passes, but it codifies a *deviation* from
    PC_Interpret (retail JGTZ on a code pointer compares its raw dword); the
    test therefore protects the wrong behavior for the same family the
    commit says it fixed.
  - `test_dupspawn` skips member `0x47`, so it does not assert that grid
    flags are copied/linked as 0x44e530 does.
  - `test_return_grid` only runs with the shipped maps and has unchecked
    preconditions: `si(in,...)` / `gi(out,...)` dereference `Entity_At` for
    `in`/`out` without checking `in >= 0` / `out < ENTITY_MAX_SLOTS`
    (`engine_level_selftest.c:307,312-318`), so on a level with fewer than two
    linked plain actors the test can segfault rather than report a clean
    failure. Its new assertion `CHECK(n > was && carried(&now) == n && now == was)`
    depends on the tested level actually carrying at least one unlinked item
    (`n > was`); that is data-dependent, not a fixture invariant, and if all
    carried items are linked the test fails on correct behavior. It also
    asserts that all linked carried items stay linked across the warp
    (`now == was`), which is only guaranteed by the A1 bug (retail 0x474b10
    refuses links outside the destination grid or with 0x10000); a fixed
    implementation can legitimately fail this assertion on a warp where a
    linked carried actor's stored origin is outside the destination grid. I
    could not execute it (no map data in this copy), so whether it passes or
    crashes here is unverified; the data dependence is visible from source.

## Resolution (coordinator, after the audit)

| Finding | Result |
|---|---|
| A1, A2 | **Fixed**: `WorldEffects_Relink` does what 0x474b10 and 0x473b00 do after copying an actor; used for carried actors, the restored player and the restored camera. Checked in `prims_motion_selftest`. |
| A3 | **Fixed**: a brush that moves is linked again, whatever its flag was. |
| A4 | No change: no shipped script writes an origin outside the grid and then unlinks. |
| A5 | **Fixed**: an actor with 0x10000 keeps its flag when a script writes its origin, as the camera's do. |
| A6 | **Fixed**: a shove unlinks and links at once (lines 92568, 92577). |
| B1 | **Fixed**, without a test of its own: string 0 counts as zero in JZ and JNZ. No shipped script does it. |
| B2, B3, B4 | Known gap: operators on strings, bit operators on floats, and POP and CALL with other types stop the script here, while retail works on the bare value. The audit's search of the shipped scripts found no place that does this. A fault would show in the log. |
| Note on compares of float and entity | Does not hold: with one float the other side is converted, as implemented (see `values.c`). |

The recorded game from the menu to the ending gives the same log, line by line, before and after.
