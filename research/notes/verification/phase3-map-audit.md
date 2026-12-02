# Phase 3 MAP Audit — Independent Verification

**Auditor:** adversarial verifier pass (read-only).
**Model provenance:** `litellm/deepseek-v4.1-flash`.
**Date:** 2026-12-02.
**Target:** `src/engine/map/map.c`, `src/engine/map/map.h`,
`src/engine/map/README.md`, `src/engine/map/tests/map_selftest.c`,
`src/engine/engine_subsystems.c`, `src/engine/config/config.{c,h}`,
`src/engine/engine_main.c`, `src/engine/zone/zone.c`, against
`research/notes/analysis/map-geometry.md` and the Phase 2
`research/notes/verification/map-geometry-audit.md`.
**Method:** static read of the listed files plus the four permitted commands
(`make -C src/engine`; engine boot with `--vpk TC/MAPS.VPK --map
MAPS\COMPANY.VBM --frames 2`; `make` in `src/engine/map/tests`;
`./map_selftest ../../../../TC/MAPS.VPK`). No Ghidra, no `git`, no 6 MB
decompile, no writes outside this file. `make layout` (-m32) was **not** run
because it is outside the permitted command set; that matters in §4.

**Deliverable verdict:** **PARTIALLY VERIFIED — pass as a loader smoke test, not
as a parse-fidelity proof.** No blocking structural error was found in the
header, section strides, face record, grid construction, or RES→MM→MAP
lifecycle. Two substantive risks remain open (static-lightmap direction and
PD-17 grid datum), one recurrence is asserted only by direction/gate (PD-7),
and the harness overstates what it proves.

---

## 1. Verdict table

| # | Item | Verdict | Basis |
|---|---|---|---|
| A1 | 108-byte disk header; engine consumes 104; `collDataOffset` at +104 dead | **Upheld** | §2.1 |
| A2 | Section record sizes and disk→runtime expansions | **Upheld** (strides) / **Partial** (grid recurrence, lightmap direction) | §2.2, §4, §5 |
| A3 | PD-17: grid datum from face bounds vs BSP root | **Partial — open** | §3 |
| A4 | `map_selftest` proves parse fidelity | **Refuted as proof**; adequate as smoke test | §4 |
| A5 | RES → MM → MAP init order; reverse unwind; map freed before zone | **Upheld** | §2.4 |
| A6 | `Zone_Create` installs current; `Zone_Destroy` clears it | **Upheld** | §2.4 |
| A7 | Config docs vs parsed flags | **Refuted (documentation)** | §6.6 |
| A8 | Polyentity bounds-error diagnostic | **Refuted (minor)** | §6.7 |
| A9 | `MapTexture.resourceId` meaning | **Partial — documented deferral, API hazard** | §6.8 |

---

## 2. What was confirmed

### 2.1 Header (A1) — upheld

`MapHeader` is 25 packed 4-byte/int16 fields with no padding on either ILP32 or
LP64: `nameId[4]` +0x00, `majorVersion` +0x04, `minorVersion` +0x06,
`fileSize` +0x08 … `dimMapOffset` +0x64, `collDataOffset` +104. That is
exactly 108 bytes (`src/engine/map/map.h:513-543`). The parser reads the whole
108-byte disk record and then parses `collDataOffset` from `h+104`
(`map.c:1118-1170`), warning only when it is not the writer's `-1`
(`map.c:1222-1225`). This matches the file-header note that the engine's
`SafeRead(&local_710, 0x68, 1, f)` consumes only the first 104 bytes
(`map.h:95-102`) and that `lightMapOffset`/`collDataOffset` are dead
(`map.h:46-49`). **No offset error.**

### 2.2 Section strides (A2) — upheld

Every `section_range` stride matches the pinned on-disk size:

| Section | Disk stride | Site |
|---|---|---|
| texture names | 32 (`char[32]`) | `map.c:1274-1276` |
| kv pairs | 0x40 | `map.c:1316` |
| vertices | 12 | `map.c:1348` |
| planes | 16 | `map.c:1378` |
| texsystems | 24 | `map.c:1411` |
| BSP nodes | 44 | `map.c:1446` |
| polyobjs | 4 (`short,short`) | `map.c:1907` |
| dimmers | 36 (`short,short,char[32]`) | `map.c:1986` |
| dim maps | 8 (`short,short,int`) | `map.c:2037` |

Runtime expansions are correct in shape: plane 16→24 with the tail zeroed and
the `& 0xfe` no-op kept for fidelity (`map.c:1386-1398`); texsys 24→28
(`map.c:1402-1433`); BSP 44→92 with the discarded `+0x10` shorts and
`+0x24..+0x2b` tail (`map.c:1455-1479`); polyobj 4→0xec with only `+0xc4`/
`+0xc8` written (`map.c:1920-1941`); dimmer 36→0x30 with the 32-byte name at
`+0x08` (`map.c:1995-2016`).

The variable-length face is the documented
`short plane | int flags | short texsys | short nV | nV*short verts | nV*rgb |
short -nD | nV*nD*rgb | short lmTex | short su | short sv | 5 floats | int
lightmapFileOffset` = `42 + 5*nV + 3*nV*nD` (`map.c:1483-1491`,
`map.c:1518-1684`, `map.c:1720-1796`). The lightmap read/encode is the one
unsettled sub-item (§5).

### 2.3 Compile-time layout assertions

The ILP32 assertions that pin `0x88` face, `0x5c` BSP node, `0xec` polyobj,
`0x14` cell record, etc. are guarded by
`#if UINTPTR_MAX == 0xffffffffu` (`map.c:26-87`) and are therefore inactive in
the 64-bit binary that was built and run here. The real proof is the
`make layout` (-m32) target (`src/engine/map/tests/Makefile`, `layout:`), which
was **not** run under the permitted command set. On this LP64 host the
selftest prints `face 0xd0 plane 0x18 texsys 0x1c tex 0x30 bsp 0x5c actor 0x28
polyobj 0xec dimmer 0x30 cell 0x18` — deliberately not the pinned values
(§4.5).

### 2.4 Lifecycle (A5/A6) — upheld

`g_subsystems[]` is ordered `resource, zone, map, …` and shutdown walks it in
reverse (`engine_subsystems.c:337-350, 355-375`). `MAP_Init` loads the map
after MM's zone exists and `MAP_Shutdown` frees it before `MM_Shutdown` destroys
the zone (`engine_subsystems.c:266-288`), so map allocations are returned while
their zone is alive. `Map_Load` calls `Map_Free` on every failure path
(`map.c:2395-2406`), and `Map_Free` drops the scratch ledger and live block
list before freeing the map (`map.c:2409-2420`). `Zone_Create` installs the
first zone as `zone_current` (`zone.c:505-506`); `Zone_Destroy` clears it only
when the destroyed zone is current (`zone.c:563-569`). The engine boot run
produced a clean mount → zone → map → two frames → zone release sequence.

---

## 3. PD-17 — grid datum remains open (A3: partial)

Production grid setup uses the **union of face bounding boxes** as
`worldMins/worldMaxs` (`map.c:2122-2160`), then
`cols = floor(spanX/256)+1`, `rows = floor(spanY/256)+1` (`map.c:2182-2203`),
with origin at that union's min corner and all three grids keyed to it
(`map.c:879-882, 2349-2352, 2371-2374`). The BSP root box is parsed but never
used as the datum; the code documents why (`map.c:2130-2146`).

The harness confirms the divergence but only as information
(`map_selftest.c:407-452`): across the 23 maps, **8** agree only after int16
truncation, **13** agree within one unit, and **2 differ** — on those two the
BSP Z extent (and on one, X) is materially larger than anything the faces
reach. Because items are discarded when their span misses the derived grid
(`map.c:797-801` for faces, `map.c:1004-1023` for actor/polyobj items),
entities outside the face-union box can be omitted from the actor/polyobj
grids on those two maps. No shipped actor appears to trigger it, but the
behavior is not pinned by the notes.

**Verdict:** no production dependence on the BSP box was found, so A3's narrow
claim ("production does not use BSP bounds") holds. The compatibility claim
("grid matches the engine") does **not** hold as verified: it rests on an
inference, and 2/23 maps are counterexamples to the obvious alternative datum.
Keep PD-17 open.

---

## 4. Selftest coverage (A4: refuted as proof)

The header advertises checks for face bboxes and for "the pinned record
strides" (`map_selftest.c:14-30`). What the checks actually establish:

1. **`world AABB contains every face` is tautological** — `worldMins/Maxs`
   are computed from the same face boxes (`map.c:2147-2160`), then compared to
   them (`map_selftest.c:407-422`). It can only fail if the parser mutates a
   box between the two loops.
2. **`section counts match the header` is near-circular** — the parser copies
   each count from the header (`map.c:1503`, etc.) and the test compares the
   copies back (`map_selftest.c:606-616`). Useful as a truncation/alarm check,
   not as an independent count oracle.
3. **The lightmap check is self-referential** — `Map_LightmapDecode` is run on
   the blob `Map_Load` just produced from `Map_LightmapEncode`'s format
   (`map_selftest.c:223-241`). Any "raw bytes → RLE" transform round-trips to
   `su*sv`, including a transform applied to the wrong disk encoding (§5).
4. **Strides are printed, not asserted.** On LP64 the printed values are the
   host's widened sizes (`0xd0/0x30/0x28/0x18`), opposite the pinned ILP32
   strides. This line is informational (`map_selftest.c:173-179`); the real
   assertion is the inactive `#if` block plus the unrun `make layout`.
5. **No BSP validation.** `childFront/childBack/planeNum` are read but never
   range-checked or checked for leaf/index consistency
   (`map.c:1464-1478`), and no test exercises them.
6. **No membership oracle.** The face grid is checked for internal agreement
   (counts sum, indices in range, monotonic keys, bisect stays in-cell —
   `map_selftest.c:253-330`), but nothing asserts that a known face lands in a
   known cell, nor that face/actor/polyobj cells overlap where they should.
7. **Dimmer coverage exists but is shallow.** Two shipped maps do exercise
   non-zero dim maps (65 and 103 entries; 21 have none), and all claims
   succeeded with no "no free slot" warning, but the test only checks that
   dimmer ranges are inside the dim-map array (`map_selftest.c:391-405`), not
   that each dim map claimed a slot or that `staticMap` decodes.

**Verdict:** the 23/23 "loaded and validated" line (`map_selftest.c:641-648`)
is a legitimate allocator/parse smoke test — no crashes, no heap damage, every
byte returned to the zone — but it is **not** evidence that the semantic
parse matches the engine. It cannot detect a wrong lightmap direction, a wrong
grid datum, or a wrong Z-accumulator recurrence.

---

## 5. Static-lightmap direction — unresolved, highest risk

This is the one place where the port and the prose notes point in opposite
directions, and the harness cannot arbitrate.

**Port behavior:** at each face it seeks to `lightmapFileOffset`, takes exactly
`su*sv` **raw** bytes and **encodes** them into
`int16 rowOffset[sv+1]` + RLE payload (`map.c:1713-1796`; decoder
`Map_LightmapDecode` and `map.h:402-410`). The dim-map reader does the same
thing independently — reads `su*sv` raw texels and stores them halved, with no
RLE step (`map.c:2085-2098`) — which is consistent with "disk is raw".

**Prose behavior:** `map-geometry.md` §8.1 (lines 338-342) says the parser
**RLE-decodes** the per-face data into face-local buffers; the Phase 2 audit
quotes the loader as reading `SafeRead(local_714, 1, uVar13, f)` with
`uVar13 = samplesU*samplesV` (`verification/map-geometry-audit.md:99-113`),
i.e. a **raw** read, then describes "loader RLE per-face via `ftell/seek`
(`FUN_004af200`/`FUN_004af3b0`)" (`map-geometry-audit.md:40`). The two
descriptions of the disk side disagree: one says decode, the other says a raw
read (possibly followed by an encode).

**Why the selftest cannot tell:** if the disk holds RLE and the port reads
`su*sv` bytes as if raw, re-encoding those bytes still yields a valid stream
that decodes to exactly `su*sv` texels. The check at
`map_selftest.c:223-241` passes either way; lighting would simply be garbage,
and there is no renderer in this slice to notice.

**Correction 1 (blocking-open):** settle the direction with a byte-level probe
on one face, not by re-running the parser: dump `su*sv` bytes at a face's
`lightmapFileOffset` and (a) check whether they look like plausible row
offsets when read as `int16[sv+1]` at the blob base (map.h model), or (b)
whether RLE-row lengths to `su` texels consume the section correctly (note
model). Until then, record the port's model as **assumed, not verified**, and
do not cite §8.1 as agreement.

---

## 6. Numbered corrections

1. **[HIGH — unresolved]** Static-lightmap direction (§5). Port reads raw and
   encodes; `map-geometry.md` §8.1 says decode. The port is consistent with the
   Phase 2 `SafeRead(su*sv)` snippet and the raw dim-map read, but this is a
   contradiction between notes, not a proven match. Probe the bytes before
   claiming agreement; if §8.1 is right, `map.c:1748-1795` is inverted.
2. **[HIGH — open]** PD-17 grid datum (§3). Add a runtime/telemetry warning when
   an actor or polyobj span misses the derived grid (`map.c:1008-1021`), or
   resolve the engine's true origin/counts. The current 2/23 "DIFFERS" maps are
   the concrete cases to check.
3. **[MED]** PD-7 accumulator recurrence is only pinned by direction and gate.
   The port uses `mins.z` for `floorAscZ` (forward) and `maxs.z` for `bisectZ`
   (backward) (`map.c:935-961`). Monotonicity/`hasCeiling` checks cannot
   distinguish the four plausible choices. Confirm which face bound the engine
   accumulates before collision consumers rely on it.
4. **[MED]** High-edge cell mapping uses `ceil(hi*scale)-1`
   (`map.c:677-689`, PD-6), while the engine's insert is described as clamping
   the transformed `mins/maxs` directly (`map-geometry.md` §5.2). At an exact
   cell boundary a face can occupy one fewer cell than the floor-of-endpoint
   rule. Confirm against `Grid_InsertFace`, or document the boundary convention
   as a deliberate divergence.
5. **[MED]** Selftest claims in §4 overstate coverage: make "world AABB contains
   every face" a real oracle (e.g. compare against a precomputed per-map union
   from an independent tool), replace the count echo with a fixture, and assert
   face→cell membership rather than only internal grid consistency. Run
   `make layout` in CI; a printed stride line on LP64 is not a layout check.
6. **[LOW — documentation]** `config.h:91-101` says `Config_Load` "recognises
   exactly two flags" and lists `--vpk`/`--zone-mb`, but `--map` is also parsed
   (`config.c:175-198`) and `--frames`/`--help` are intentionally passed
   through (`config.c:203-210`). Update the comment to three consumed flags plus
   pass-through.
7. **[LOW — diagnostic]** The polyentity bounds error prints the polyobj index
   and `count` but omits `start` (`map.c:1934-1936`), so `start + count >
   faceCount` is misreported. Print `start`, `count`, and the sum.
8. **[LOW — API]** `MapTexture.resourceId` is set to the record index, not a
   resolved resource id (`map.c:1299-1302`), while the field comment in
   `map.h:241` still reads `RES_FindResource("textures\...TEX")`. Keep the
   deferral but rename/document the field as an index until the TEX lane
   resolves it, or a future consumer will treat an index as a handle.
9. **[LOW — robustness]** `rowOffset[row]`/`rowOffset[sv]` cast `size_t out` to
   `int16_t` without a bound (`map.c:1768, 1789`). If `2*su*sv > 32767` the
   blob truncates and `Map_LightmapDecode` silently under-reads. Guard the
   encode or document the format's int16 limit.
10. **[LOW — future]** BSP `planeNum`, `childFront`, and `childBack` are copied
    without validation (`map.c:1464-1478`). No current consumer, but the
    renderer will need node→plane and leaf/index bounds checks; add them before
    the BSP is first traversed.
11. **[LOW — semantics]** `Map_CellRangeForSphere` exposes named
    `col0/col1/row0/row1` (`map.h:494-499`), while the engine writes the four
    outputs as `{xmin,ymin,xmax,ymax}` (Phase 2 audit correction #12). The port
    is internally consistent, but any engine-shaped `int[4]` consumer must
    translate field order, not cast the struct.
12. **[INFO]** Dim-map slot exhaustion warns and skips the blob while still
    recording the face pointer (`map.c:2105-2110`). All shipped dim maps claimed
    a slot in the 23-map run, but the engine's behavior on exhaustion is
    unverified; keep the warning and treat it as a divergence to test.

---

## 7. Residual risks / not covered

- No visual or renderer validation of lightmaps; `MungeTexture` is outside this
  slice, so a wrong RLE direction is invisible here.
- `make layout` (-m32) not run; ILP32 offsets are asserted but not exercised by
  the executed 64-bit build.
- Collision behavior (Z walk, bisect brackets) is checked for internal
  consistency only; the exact engine bracket/accumulator semantics are not
  independently confirmed.
- The 23/23 load run proves the parser is total on shipped inputs and leaves
  the zone balanced; it does not prove field semantics.

---

## Coordinator resolution (2026-12-02)

**Static-lightmap direction (§5, HIGH) — RESOLVED in the port's favour.** The port reads
`samplesU*samplesV` raw bytes then RLE-compresses into `LightmapBlob` (`map.c:1713-1796`). The primary,
binary-derived evidence agrees: `loader-validation.md` §1.4 says the loader "reads `samplesU*samplesV` raw
bytes ... run-length-compresses them into a runtime 'static map'", and `types/vbm.md` calls `LightmapBlob`
"RLE-compressed in place". It is `map-geometry.md` §8.1's prose — "RLE-decodes" — that was inverted; the note
is corrected. The selftest cannot distinguish the two directions because a decode(encode(x))==x round-trip is
symmetric; the disambiguation is the primary evidence, not a test.

**Still open (recorded, not fixed):** PD-17 grid datum (grid from face union vs BSP root; 2/23 maps differ);
cell high-edge `ceil-1` convention; PD-7 accumulator recurrence; and test-rigor gaps — the AABB/count/section
checks are tautological and there is no vertex/plane/texture index-range or cell-membership oracle. Those
belong to a test-hardening pass before the renderer consumes map geometry; they do not block parse-time load.
