# Independent audit — Subsystems 7–8 (`scripting.md`, `actor-entity.md`)

**Auditor:** verifier (read-only), 2026-11-30.
**Targets:** `analysis/scripting.md` (345 lines), `analysis/actor-entity.md` (168 lines), `names/scripting.csv`, `names/actor.csv`.
**Evidence:** `~/tools/ws/tnp_snapshot_v1/decomp/*` (v1 only), capstone disassembly of `research/bin/tnp_z_extract/tnp.exe`, and a from-scratch `.RPC` parser run on `unpacked/TNP/{SCRIPTS,DEFAULT}.RPC`. Nothing was written outside this directory and `/tmp/kilo/`.
**Method:** every claim re-derived adversarially; the decompiler was never trusted for argument counts or struct identity (it drops args and mislabels pointer bases).

**Claim-level tally (the 8 task items):** fully upheld — #1 (.RPC exactness), #4 (allocation), #8 (inline switch). Upheld with a refuted sub-claim — #2 (alignment yes, version inference no), #3 (234/8/4 yes, "222" and "356" no), #6 (tags 1/2/3 yes, depth "257" no). Mixed — #5 (25 fields upheld, 3 refuted, 8 partial). Upheld with caveats — #7 (V counts stand; 1 missing row, 18 cross-CSV collisions).
**Entity-field tally (37 rows in the note's field map):** **25 upheld, 3 refuted, 8 partial/probable, 1 adjudicated** (see §5).

---

## 1. `.RPC` container — byte-exact parse (**UPHELD**)

Parser written from `PC_LoadObject`'s own cursor arithmetic (not from the note's prose). Record advances derived from the machine code at `0x4546c0`:
- service/routine: `name\0` + u32 + u16 → `strlen+7` (`pbVar9 = name+strlen+1`; dword at `pbVar9`, u16 at `pbVar9+4`, next at `pbVar9+6`).
- prim: `name\0` + u16 + u8 → `strlen+4` (the dword at `+0x08` / byte at `+0x0a` come from `puVar8+2` / `puVar8[1]` with `puVar8 = name+strlen−1`).
- nat: `name\0` + u8 → `strlen+2`.

Run result (**slack = file size − parse end**):

| File | total B | parse end | slack |
|---|---:|---:|---:|
| `DEFAULT.RPC` | 150,929 | 150,929 (`0x24d91`) | **0** |
| `SCRIPTS.RPC` | 369,781 | 369,781 (`0x5a475`) | **0** |

Counts reproduced exactly: DEFAULT 215 svc / 446 routine / 139 prim / 30 nat / entsize 332 / 24 globals / 807 strings; SCRIPTS 345 / 1242 / 235 / 51 / 400 / 143 / 2325. `SCRIPTS.infoOffset = 0x4ef4b` ✓; both headers `RCC-OBJ\0`, major 2, minors 17 and 1. `primId` decodes `0x10000−k` → k = 1…235 (SCRIPTS) and 1…139 (DEFAULT) ✓. All string-table offsets resolve to in-blob NUL-terminated strings (0 bad). nat types ∈ {1,2,3} only ✓.

`entsize` is logged, not used: `FUN_00438d10(1,"entsize is %d, actual is %d\n",*puVar7,0x1bc)` at `0x4546c0`; stride is fixed `0x1bc` everywhere (`EntityFromIndex` `imul 0x1bc`). **UPHELD.**

### Cross-note correction (not about this note, but it shares the format)
`types/pcode.md` has three wrong strides and dies on this data:
- `PcService` advance `strlen+6` — **wrong**; use `strlen+7`. Parsing services with `+6` desynchronises immediately (SCRIPTS routineCount reads `0x61706fe5`, not 1242).
- `PcPrim`/`PcNat` "two consecutive NUL-terminated strings" — **wrong**. The scan at `0x4548xx` only ever locates the *first* string's NUL; prim is `name\0 u16 u8`, nat is `name\0 u8`. The two-string model overruns on both files.
`scripting.md` §2 is correct; `pcode.md` must be rewritten.

---

## 2. Opcode table vs `rccobj.h` (**UPHELD — decisively**) and the version question (**INSUFFICIENT**)

Independent extraction, not sampling:
- Dispatch: `0x455a8d cmp eax,0x89; ja 0x458d4e; jmp dword ptr [eax*4 + 0x458e30]`. Table = **138** dwords at `0x458e30`, all 138 targets inside `[0x455a40, 0x458e2d)`; min target `0x455a9f`, max `0x458c4a`. So 138 inline case bodies, no external handler functions.
- **Decisive independent check — a binary opcode-mnemonic table at `0x5152c8`** (used by the default path: `PC_Parse: Unknown Code [%d]%s!` at `0x5163ac`). Dumping it and stripping the `I_` prefix from `rccobj.h` gives **137/137 exact name matches, indices 0…136, zero mismatches**. Entries 137 (`CALLAS`) and 138 (`CALLDAS`) are NULL.
- Structural corroboration: the only *shared* handler bodies are the five DP{natural,global,local,member,self} groups, and they merge exactly on the I/F/C/E members with S separate (`0x4571a3` ← DPNI/DPNF/DPNC/DPNE; etc.) — an alignment that cannot arise by chance.

**Verdict:** 138 dispatch targets align index-for-index with `I_*` 0…137; `I_CALLDAS` (138) is unimplemented and would take the `>0x89` default path. **UPHELD**, stronger than the note showed.

**Version ruling — the note overreaches.** The note says this "closes the doc 0.7 vs header 2.17 question … the binary implements the 2.17-era header, minus I_CALLDAS."
- *Object format:* 0.7 is genuinely dead. `doc/rccobj.txt` (0.7) has **no** routines/prims/nats tables, no 2-byte record field, and no opcode enum; both files declare major 2; the loader errors on `major != 2` and only warns on `minor != 0x11` (`0x4546c0`). So the *format* is ≥ some 2.x. That part is settled.
- *Interpreter revision:* **not settled.** `I_CALLDAS` is the *last* enumerator (138). Removing the highest-valued case cannot distinguish "2.17 minus CALLDAS" from **any** earlier revision whose enum ended at `I_CALLAS` (`PCODE_INSTRUCTION_COUNT` = 138). The mnemonic table is even older than the dispatch — it lacks `CALLAS` (137) too. The only version facts are the objects' own version words and the loader gate; neither pins the interpreter-source revision. Treat "implements 2.17" as *probable*, not closed.

Also: `rcc-pcode.md` says `PC_Interpret` has "5 callers"; `functions.csv` and `calls.txt` both give **10**.

---

## 3. Primitive registry (**234 UPHELD; two numbers REFUTED**)

Independent enumeration (not from the note): scanning `.text` for `E8 rel32 → 0x459980` gives **218** call sites, each patterned `push fn; push nameptr; call` (decoded `nameptr = [site−4]`, `fn = [site−9]`). Plus **16** hand-inlined `{name,fn}` stores into the `PC_PrimCmds` arena (clearMessages, dprint×3, pcprint×3, sysprint×3, cos, sin, setAnim, forceAnim, thrust, thrustStrafe). **218 + 16 = 234 distinct names, no duplicates.** `PC_RegisterPrim` has **4 caller functions** (`0x450e20`, `0x45b340`, `0x45d7a0`, `0x46c4c0`), matching `calls.txt`.

Declared-vs-registered, recomputed from both objects:

| set | count |
|---|---:|
| distinct declared (SCRIPTS 235 ∪ DEFAULT 139) | 238 |
| registered | 234 |
| declared ∩ registered | **230** |
| declared, never registered | 8 |
| registered, never declared | 4 |

The 8 declared-but-unregistered match the note exactly, file for file: `setFaceFlags` (both), `unSetFaceFlags` (both), `messageTimer`, `resetMessageTimers`, `countActorsInRangeNoOwner` (SCRIPTS), `goalComplete`, `rand`, `thrustStraffe` (DEFAULT). The 4 registered-but-undeclared match: `countActorsInRangenoOwner`, `dimmerCount`, `dimmerGetLightStyle`, `dimmerSetLightStyle`. The case mismatch (`countActorsInRangeNoOwner` declared / `countActorsInRangenoOwner` registered) and the `thrustStraffe`/`thrustStrafe` typo are real — lazy binding compares raw bytes, 2 chars/iteration, case-sensitive (`0x4586xx`, no case folding), and the engine does register `thrustStrafe` (inline block, fn `0x4524f0`).

**REFUTED:** headline "222 of the 238 … resolve" — the correct number is **230** (238 − 8). §7's own numbers imply 230, so the note contradicts itself.
**REFUTED:** "356 call sites" (§1 and the `PC_RegisterPrim` CSV comment; the comment also says "216 distinct names"). Actual: 218 call instructions + 16 inline = **234** sites, 234 distinct names. `tnp_decompiled.c` shows 359 `FUN_00459980(` calls only because the seed pass created four overlapping duplicate renderings of `0x45d7a0`; the disassembly count is authoritative.

**UPHELD:** 12-byte record `{name@0, fn@4, next@8}`, 0x4b0-page `PC_PrimCmds` bump allocator, prepend to `DAT_0052e5d8`; lazy bind caches `fn` into loaded-record `+0x04`, `callCount++` at `+0x0c`; **3-arg cdecl call** — confirmed at `0x45876d–0x45878b`: `push [esi+eax*4+0x200]` (tags), `push [esi+eax*4]` (values), `push argc`, `call [ecx+ebx+4]`, `add esp,0xc`, `inc dword ptr [eax+ebx+0xc]`. (The decompiler shows only 2 args here; the disassembly proves 3.)
FUN_0042f810 has 222 string-literal registrations; only **2** intersect the RPC prim names (`spawn`, `expandActor`) — the "distinct registries" claim holds.

---

## 4. Entity allocation (**UPHELD**)

`FUN_00401000`: `DAT_005245d0 = MM_Malloc(0x37800,"a_actors")` then zeroes `0xde00` dwords = `0x37800` B = **512 × 0x1bc (227,328 B)** exactly. `EntityFromIndex` `0x401310` = `base + i*0x1bc`, no bounds check, 155 callers.
`Actor_Create` `0x401460`: cursor `DAT_005245e0`; candidate = `cursor+0x1bc`, wrap to base when `> base+0xdd91`; free when `[cand+0x11c] & 0x80000000 == 0`; if `& 0x02000000` → `Actor_Destroy(cand)` then reuse; advance `0x6f` dwords (=`0x1bc`); `"Ran out of actors"` when the scan returns to start; returns `(ptr−base)/0x1bc`. So the scan window is slots 0…127 = **128 slots**, not 512 — the note's `base+0xdd91` is the literal code and its "≈128 slots" is right (`0xdd91 = 0xde00−0x6f`).
Extra, unlisted: **bit 29 (`0x20000000`)** is a second pending flag (tested in `Actor_Destroy` at `0x40277e` and in the per-frame updater `0x402b80`) — "pending respawn", distinct from bit 25 "pending destroy".

---

## 5. The 30-field entity map — every offset checked

Verified against disassembly. Caveat found twice: several "evidence" sites the note cites are **argument-array or stack accesses, not entity accesses** (`keyValueActor [esi+0x10]` is `values[4]`; `cameraTarget [esi+0x20]` is a 0x130-stride camera record, the entity access is `[entity+0x20]`). Those are marked.

| Off | Note claim | Independent evidence (address) | Verdict |
|---|---|---|---|
| +0x00 | anim prev | `SEQ_SetNextState 0x4759d8 mov [esi],ecx` (old `+0x04`) | upheld |
| +0x04 | anim current | `0x4759cd…0x4759da` compare/store | upheld |
| +0x08 | contested | see adjudication below | **adjudicated** |
| +0x0c | anim end time | `0x475a23 fstp [esi+0xc]`, f32 from `+0x174`·clock | upheld |
| +0x10 | int keyed-value target | `leadTarget 0x45c2f0` uses `[edi+0x10]` as an **x87 divisor** (`0x45c3c3/c3db/c3f7 fdiv`); `keyValueActor`'s `[esi+0x10]` is `values[4]` | **REFUTED** — it is a float, plausibly projectile speed |
| +0x1c | char* name | `findActorNamed 0x44f103` / `countActorsNamed 0x44f278` `cmp <raw string-index arg>, [eax+0x1c]` with **no** string resolution; `getKeyValue` proves string args are indices (`FUN_00459e20`) | meaning upheld, **type REFUTED** (int PC_Strings index) |
| +0x20 | ? floor/camera | `cameraTarget 0x45a2ce mov ecx,[eax+0x20]; push ecx; call 0x401310` → an entity **index**; `0x45a2e9` writes it | partial — int camera-target index; "floor-align" unverified |
| +0x24 | spawner index | `spawn 0x44e3ca mov [esi+0x24],ebx`; `Actor_Destroy 0x402824`; `0x402bfa` reads it as spawner | upheld |
| +0x54 | mask A | `countActors 0x44ef5d test [ecx−4],ebx` (ecx=base+0x58 ⇒ +0x54) | upheld |
| +0x58 | mask B | `0x44ef62 test [ecx],eax` | upheld |
| +0x64 | next-think float | `I_DLY 0x458c88/0x458cc6/0x458d38` read-modify-write; `spawn 0x44e3cd` | upheld (I_DLY also *writes* it; note says only "reads") |
| +0x68/6c/70 | origin x/y/z | `distBetweenActors 0x46ca6f…`; `Actor_GridLink 0x402996/0x4029b8`; `spawn 0x44e34d…` | upheld |
| +0x74/78/7c | velocity | `FUN_0046e340 0x46e34x` (f32); `elasticCollision`; `actorAlreadyMoving` (bit-test) | upheld |
| +0xa4 | yaw | **`leadTarget 0x45c46c fstp [edi+0xa4]` (fpatan result)**; `thrustPitch 0x46ce37 fcos/fsin`; `spawn` passes it as yaw; `0x402e…` copies spawner yaw | upheld (decisive) |
| +0xa8 | pitch | **`leadTarget 0x45c47b fstp [edi+0xa8]` (atan result)**; `thrustPitch` sin/cos; `alignActorSpriteToFloor 0x4694f0` and `setVertical 0x46cdb2` write it from a normal→angles | upheld (decisive) |
| +0xac | roll (probable) | `alignActorSpriteToFloor 0x4694ea` / `setVertical 0x46cdac` write it as the 2nd angle out-param | probable; **also** read as a position component in `FUN_00402b80 0x402c80` (dual-use, see below) |
| +0xdc | radius | `distBetweenActors` (`fadd [esi+0xdc]` around x/y); `0x402872`/`0x402cce` writes | upheld |
| +0xe0 | height | `distBetweenActors` (`fadd [esi+0xe0]` on z); `0x402cd6` writes | upheld |
| +0xe8 | mass (probable) | `elasticCollision 0x46be44… fld/fmul [esi+0xe8]` velocity scaling | probable (as stated) |
| +0xec | owner / team | **`performDamage` prints `"Actor Start Health: %d"` from `[iVar2+0xec]` and does `[ebx+0xec] −= dmg`; `findPlayer 0x4526c1` accepts only `0 < [cand+0xec]`** | **REFUTED** — it is **health/HP** |
| +0x11c | flags | in-use `+0x20000000`… see flag table | partial (bit15 label wrong) |
| +0x120 | bit0 PCsav | `I_SUS 0x458b72 or [entity+0x120],ebx` (ebx=1) | upheld |
| +0x134 | ptr keyed-value | `getKeyValue 0x45dbe6`: `[entity+0x134]` used as `DAT_006b5da8 + 0x14 + idx*0x1c` | **REFUTED type** — int index, not a pointer |
| +0x138 | item chain | `Actor_Destroy 0x402720…0x402770` next-index walk, `−1` sentinel | upheld |
| +0x140 | weapon chain | `Actor_Destroy 0x4026ba…0x402712` | upheld |
| +0x148 | unresolved | `Actor_Destroy 0x40278e/0x4027c3/0x402854` and `0x402…` insert/remove a **third** next-index chain | partial — upgrade to "a third intrusive index chain" |
| +0x174 | anim speed | `SEQ_SetNextState 0x475a0d fmul [esi+0x174]` | upheld |
| +0x19c | ? engine-private | `FUN_00402b80 0x402e97/0x402e...` uses `+0x190/+0x194/+0x198/+0x19c` as a respawn offset vector | partial — part of a known 4-float block |
| +0x1a0 | ? engine-private | `FUN_00479c20` stores `DAT_006bc64c−3.0` / `DAT_006bc64c` (f32 clock timestamp) | partial — a float time stamp, not "unknown" |
| +0x1a4 | grid prev | `Actor_GridLink 0x402a33 mov [edx+0x1a4],esi`; unlink splices it | upheld |
| +0x1a8 | grid next | `0x402a25/0x402a4c`; unlink splices | upheld |
| +0x1b0 | PCsav ptr | `I_SUS 0x458b09/0x458b94`; `Actor_Destroy 0x402688` | upheld |
| +0x1bc | stride | `EntityFromIndex`; `Actor_Create`/`Destroy`/`countActors` | upheld |

### Flag word `+0x11c`
- bit31 in use — upheld (`Actor_Create`, `countActors 0x44ef66`).
- bit14 `0x4000` linked — upheld (`GridLink 0x4029f4/0x4029fd`).
- bit25 `0x02000000` pending destroy — upheld (`Actor_Create 0x4014xx`).
- **bit15 `0x8000` "player-like" — REFUTED.** The engine's own diagnostic is `"SEQ_SetNextState:  Invalid on polyobj\n"` (`0x5180cc`, tested at `0x4759b6 test ah,0x80`), and `linkPoly` requires `0x8000` before treating `entity+0x08` as a polyobj index (`0x45a0b0`). Correct label: **polyobj / brush-backed**.
- bit12 blocks insertion — partial: the guard is `test [esi+0x11c],0x14000` (`0x402986`), i.e. bits 14 OR 12; bit 12 alone is not isolated.

### `+0x08` adjudication (explicit)
**Resolved: `+0x08` is a class-keyed union, gated by flag bit 15.** Direct writer proof at `FUN_00497620 0x49769a–0x4976c4`:
```
call 0x401310            ; EntityFromIndex
mov  ebp,eax             ; ebp = entity
mov  [ebp+0x134],eax
mov  ecx,[edi]           ; *piVar11 = polyobj index
mov  [ebp+8],ecx         ; entity+0x08 = polyobj index
or   ch,0x80             ; entity+0x11c |= 0x8000
mov  [ebp+0x11c],ecx
```
So polyobj actors store the polyobj index at `+0x08` and set `0x8000`; `VP_GetPolyFromActor 0x484b60` reads `+0x08` bounded by `DAT_006b5d9c`; `SEQ_SetNextState` writes a **sequence index** there and explicitly rejects `0x8000` entities. Therefore:
- `map-geometry.md`'s "entity+0x08 = polyobj index" is **correct for polyobj actors**.
- `actor-entity.md`'s "sequence index" is **correct for sprite/sequence actors**.
- The note's "hypothesis with no supporting evidence yet" is outdated: the `0x8000` writer + the `"Invalid on polyobj"` gate *are* the evidence. Encode it as a union keyed on bit 15; do not treat the note's "do not port either interpretation" as final.

The same dual-use pattern appears at `+0xa4/+0xa8/+0xac`: `FUN_00402b80 0x402c80` computes collider radius/height as `(+0xa8,+0xac,+0xa4) − origin` for actors in the `+0x130 ≥ 5` state, while `thrustPitch`/`leadTarget`/`alignActorSpriteToFloor` use them as (yaw,pitch,roll). Treat the angle triple as authoritative for orientation but flag the `+0x130` state-machine reuse as unresolved.

---

## 6. Value types and VM stack (**claim 6 upheld; two sizes REFUTED**)

Tags pinned by the loop-head default registers: `ebx=1`→PSHIB/PSHIW push tag **1**; `PUSHF 0x455bab` writes **2**; `PUSHS 0x455be9` writes **3**; `PUSHC 0x455c25` writes `edx` (=4 at loop head, also the +4 width) → **4 = code**; `SELF 0x457197` writes `edi` (=5) → **5 = entity**. So 1=int, 2=float, 3=string is **upheld**, and the note's "code and entity not yet pinned" is **needlessly pessimistic** — they are 4 and 5.

**REFUTED: stack depth.** Value block is `MM_Malloc(0x404,"pc_estk")` = 257 dwords: values at dword 0…0x7f, tags at dword **0x80** (`mov [eax+ecx*4+0x200],tag` / `[sp+0x80]`), sp at 0x100. Usable depth is **128 slots (0…127)**, not 257. The note's "tag at +0x200 **dwords**" and "depth 257" are both wrong (tags are +0x200 **bytes** = +0x80 dwords).

**REFUTED: PCsav size.** `I_SUS 0x458b14–0x458b26` calls `MM_TagMalloc(…,5,0x810,"PCsav")` and copies `0x101` dwords twice (+8 exec, +0x40c values) = 8+0x404+0x404. It is **0x810 bytes**, not "0x101 bytes"; §8's "0x101 bytes" contradicts §4's own "0x101 dwords" and `types/pcode.md`'s 0x810.

---

## 7. Name CSVs — honest `V` count

Counts reproduced: `scripting.csv` **250 rows / 241 V / 9 G**; `actor.csv` **25 / 22 V / 3 G**. The 96 % rate is **not** inflation, because the anchor is the engine's own registration table, not module strings or call-graph plausibility:

- 233 scripting rows starting `PC_Prim_`: I re-derived all 234 registrations. **216 rows join exactly** to a `PC_RegisterPrim(name,fn)` site (address = fn, name = literal pushed), **16** join to an inline `{name,fn}` store, and **1** (`AssassinGraphCheck`) names the *target* `0x45d020` of the registered 5-byte thunk `0x45d5f0` (`jmp 0x45d020`) — defensible. Zero name/address mismatches among those.
- 8 `PC_Con_*` rows are anchored by explicit `FUN_0042f810("pc_stats",FUN_00454520,0)` etc.
- 4 rows (`PC_Interpret`, `PC_LoadObject`, `PC_RegisterPrim`, `PC_RegisterCorePrims`) are **role-verified constructed names** — none of the three identifiers occurs in `strings.txt` (only `PC_Parse` does). V is defensible for the role, but the CSV comment should say the symbol is our construction, as it already does for the prim prefix.
- 4 registered-but-undeclared prims are graded **G** — conservative, not inflated.

**Honest `V` = 241** for `scripting.csv` and **22** for `actor.csv`, with three caveats: (a) `playMusic`→`0x452010` is registered but **missing** from the CSV (rows are 233, registered is 234); (b) the `AssassinGraphCheck` address is the thunk target; (c) **18 addresses are named twice with different schemes across the two CSVs** (`0x44e320 PC_Prim_spawn` vs `Actor_PrimSpawn`, … `0x46ca20`; plus `0x459b30`), both marked V — serial application will collide and needs an adjudication rule.

`actor.csv`'s 22 V are likewise mostly prim bindings (legit) plus lifecycle names (`Actor_Create/Destroy/GridLink/GridUnlink`, `EntityFromIndex`) that are role-verified constructions.

---

## 8. Cross-check vs `renderer-audit.md` (**UPHELD; compatible**)

`PC_Interpret 0x455a40` is a single function, `functions.csv size = 13,293`, spanning `0x455a40–0x458e2d`. Its `switch` is compiled to a **138-entry jump table at `0x458e30`** (data, immediately past the function) whose 138 targets are all *inside* the function. So:
- renderer audit's "inline `switch`, no external opcode handlers" — **correct**;
- scripting note's "jump table at `0x458e30`" — **correct**.
They are the same fact: MSVC lowered a dense `switch` to a table of addresses into one function. "Enumerate the opcode table" = read the 138 dwords at `0x458e30` (and, better, the 137 mnemonics at `0x5152c8`).
The earlier `0x499–0x49e` hypothesis is dead; the scripting note concedes it in §10 and the renderer audit proves it five ways. `PC_Interpret` has **10** callers, not 5.

---

## 9. Prioritized corrections

1. **`+0xec` is health, not owner/team** (`performDamage` `"Actor Start Health: %d"`, `[ebx+0xec] -= dmg`; `findPlayer` alive test). Any port using it as an owner field is broken.
2. **`+0x10` is a float (speed divisor in `leadTarget`), not an int keyed-value target.** The note's `keyValueActor` evidence was the value array, not the entity.
3. **`+0x134` is an int index** into the key-value DB (`DAT_006b5da8 + 0x14 + idx*0x1c`), not a pointer.
4. **`+0x1c` is an int PC_Strings index, not `char*`** — both "Named" prims compare the raw index with no resolution.
5. **Flag bit 15 (`0x8000`) = polyobj/brush-backed, not "player-like"** (engine string `"Invalid on polyobj"`; linkPoly gate; written with `entity+0x08 = polyobj index` at `0x4976b8`).
6. **`+0x08` conflict is resolved**: class-keyed union gated by `0x8000`. Update both `actor-entity.md` §5 and its open question, and `map-geometry.md`.
7. **Prim resolve count 222 → 230**; **"356 call sites" → 218 calls + 16 inline = 234 sites** (and drop "216 distinct names").
8. **VM stack depth 257 → 128**; tags are +0x200 **bytes** (+0x80 dwords), not +0x200 dwords.
9. **PCsav block is 0x810 bytes**, not 0x101 bytes.
10. **Version question is not closed for the opcode space** — record "implements the 2.17 ordering for 0…137; CALLDAS absent; opcode-set revision not pinned (equally consistent with any header ending at I_CALLAS)". The *object format* is 2.x (0.7 dead).
11. **`types/pcode.md` record strides are wrong** (service `strlen+6`, prim/nat "two strings"). Rewrite from `scripting.md` §2.
12. Add `playMusic` (0x452010); note `AssassinGraphCheck` binds thunk `0x45d5f0`.
13. Resolve the **18 cross-CSV duplicate addresses** before applying names.
14. `+0xe8` mass and `+0xac` roll remain **probable** (hedged correctly); flag the `+0xa4/a8/ac` reuse in the `+0x130 ≥ 5` per-frame path.
15. Upgrade: `+0x148` = a third intrusive index chain; `+0x1a0` = float clock timestamp; `+0x190..0x19c` = a 4-float respawn-offset block; bit 29 (`0x20000000`) is a second pending flag.
16. `rcc-pcode.md`: `PC_Interpret` has 10 callers, not 5.


---

## Correction (2026-11-30) — superseded by `verification/animation-audit.md`

This audit stated that `SEQ_SetNextState` **rejects** entities with flag `0x8000` (polyobj). That is wrong.
`verification/animation-audit.md` traced the guard: `0x475929 je` branches to the log call and then falls
through to the compare at `0x475944` — **there is no return**, so the four `SEQ_Set*` polyobj guards are
log-only diagnostics and the call proceeds. The `+0x08` class-keyed union conclusion in this file stands;
only the "rejects" characterisation is withdrawn. `analysis/actor-entity.md` has been corrected to match.
