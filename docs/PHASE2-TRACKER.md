# Phase 2 Tracker — Decompilation and Structural Reconstruction

**Branch:** `retrokit` (notes land on `main` until Phase 2 work is committed to its branch).
**Spec:** `docs/PROJECT-SPEC.md` §Phase 2.
**Started:** 2026-11-30.

## Ground rules for this phase

- **Single writer on the Ghidra workspace.** Only one agent at a time may run `retrokit names` / `reexport` / anything that mutates `~/tools/ws/tnp_analysis`. All other agents read the **read-only snapshot** `~/tools/ws/tnp_snapshot_v1/decomp/` (copy of `functions.csv`, `tnp_decompiled.c`, `calls.txt`, `strings.txt`, `imports.txt`, `data_symbols.txt`, `fixups.txt`).
- **Name proposals are files, not direct edits.** Each worker writes `research/notes/names/<subsystem>.csv` with header `addr,name,confidence,comment` (`V`=verified, `G`=guess) and does **not** apply it. Names are applied serially by the coordinator, and only while no other agent holds the workspace.
- **Evidence standard** (`docs/PROJECT-SPEC.md` §0.4) applies to every name and every claim.
- **Verification:** every subsystem note is audited by the independent verifier agent (`litellm/deepseek-v4.1-flash-th`) before it counts as done.

## Subsystem status

| # | Subsystem | Anchor | Note | Names CSV | Drafted | Verified |
|---|---|---|---|---|---|---|
| 0 | Foundation (types, coverage, name application) | — | `analysis/foundation.md` | — | ☑ | ☐ |
| 1 | Resource / VPK layer | `DISK_Load` `0x433660`, `RES_*`, `VPK_LookupFile` `FUN_00470370` | `analysis/resource-layer.md` | `names/resource.csv` (52: 15 V / 37 G) | ☑ | ☑ audited, corrections applied |
| 2 | Zone allocator | `MM_MallocFromZone` `0x440140` | `analysis/zone-allocator.md` | `names/zone.csv` (27: 14 V / 13 G) | ☑ | ☑ audited, corrections applied |
| 3 | Map loading and geometry | `ParseVBMFile` `0x493f00`, `BuildFaceCellGrid` `0x496cd0`, `InitializePolyobjData` `0x498200` | `analysis/map-geometry.md` | `names/map.csv` (43: 7 V / 36 G) | ☑ | ☑ audited, corrections applied |
| 4 | Software renderer | `VP_RenderActor` `0x4907a0`, `SetupRenderSprite` `0x4909f0`, `DR_DrawFont` `FUN_00438f10` | `analysis/renderer.md` | `names/renderer.csv` | ☐ | ☐ |
| 5 | Textures and colour | `VP_BuildTextureCache` `FUN_00493b80`, `MungeTexture` `0x4a05e0` | `analysis/textures.md` | `names/textures.csv` | ☐ | ☐ |
| 6 | Animation | `SEQ_ModelFromHandle` `FUN_00475850` | `analysis/animation.md` | `names/animation.csv` | ☐ | ☐ |
| 7 | Actor / entity model | RCC entity size 444 | `analysis/actor-entity.md` | `names/actor.csv` | ☐ | ☐ |
| 8 | Scripting VM | `PC_Interpret` `FUN_00455a40`, `PC_LoadObject` `FUN_004546c0` | `analysis/scripting.md` | `names/scripting.csv` | ☐ | ☐ |
| 9 | Netcode | `MSG_RA`/`MSG_WA` `0x42b6e0–0x42c100` | `analysis/netcode.md` | `names/netcode.csv` | ☐ | ☐ |
| 10 | Audio | `DS_*`, `MID_*`, `CD_*` | `analysis/audio-subsystem.md` (drafted in Phase 1) | `names_audio.csv` (applied) | ☐ | ☐ |
| 11 | Console, config, parsers | `CON_`, `KV_`/`SC_`/`PC_` | `analysis/console-config.md` | `names/console.csv` | ☐ | ☐ |
| 12 | Menu / UI | `mnu_man.c` strings, `STATUS.ME` | `analysis/menu-ui.md` | `names/menu.csv` | ☐ | ☐ |

## Type library (`research/notes/types/`)

| File | Contents | Status |
|---|---|---|
| `engine-types.h` | The 16 runtime structs, machine-applied into the Ghidra program DTM via `ApplyEngineTypes.java` | ☑ drafted, ☐ **corrections pending re-apply** |
| `vbm.md` | 13 structs / 124 field rows (103 confirmed) | ☑ drafted, ☑ audited → 1 correction (`VbmPlane` type field is +0x14) |
| `vpk.md` | 4 structs / 19 rows | ☑ drafted, ☑ audited (upheld) |
| `zone.md` | 3 structs / 21 rows | ☑ drafted, ☑ audited → 1 correction (`ZoneDescriptor` gap +0x1c..+0x2b, `freeHead` +0x2c) |
| `texture.md` | 4 structs / 26 rows | ☑ drafted, ☑ audited (upheld; `rmiptex_t` relabelled format-tiling) |
| `sprite-seq.md` | 6 structs / 41 rows | ☑ drafted, ☑ audited → 1 correction (`SeqSoundEntry` off-by-one) |
| `pcode.md` | 5 structs / 17 rows | ☑ drafted, ☑ audited (upheld) |
| `audio.md` | 5 structs / 31 rows | ☑ drafted, ☑ audited → 1 correction (`DsSlot` stride 0x30) |
| `engine-types.h` | see above — **`rface_t` and `vbm_header_t` refuted, being rebuilt** | ☐ re-apply pending |
| **Total** | **40 structs / 279 rows — 234 confirmed, 7 probable, 0 hypothesis, 37 open** | ☑ audited: 163 upheld / 7 refuted / 2 partial of 172 sampled |

## Exit criteria (from the spec)

- ☐ All twelve subsystems documented and independently verified.
- ☐ No unexplained function on a hot path reachable from `WinMain` `FUN_0047f7a0`.
- ☐ Tier-1 functions 100 % named and typed; ≥ 50 % of the **1819 non-library** functions named with evidence (CRT/STL/OS thunks excluded).
- ☐ Every runtime struct backed by a loader or writer.
- ☐ pcode opcode table fully enumerated and matched to `RCCInstruction_t`.

## Baseline at Phase 2 start

- Functions: **4012** in `functions.csv`; **448** carry non-`FUN_` names (mostly library signatures).
- Names applied so far: 52 (seeds) + 14 (loaders) + 12 (audio).
- Known coverage gaps: 40 residual `retrokit entries` addresses; 105 uncovered addresses from recomp's code-start map.

## Log

- 2026-11-30 — Phase 2 opened. Snapshot `~/tools/ws/tnp_snapshot_v1` created for concurrent read-only work. `research/notes/names/` and `research/notes/types/` created.
- 2026-11-30 — **Foundation complete.** Functions **4012 → 4104** (+92) from a deduped 106-address seed (32 `entries` + 76 recomp-uncovered) over 3 entry passes. All 78 name proposals applied (0 invalid); **453** non-`FUN_` names now. recomp code-start map now **1289/1294** exact, 4 inside functions, **1 uncovered** (`0x4a8408`); 35 low-value `entries` stubs remain (vtable/pointer-table).
- 2026-11-30 — **Headless type application works** (major capability gain). `analyzeHeadless` + `ApplyEngineTypes.java` using `CParserUtils.parseHeaderFiles` with an **absolute** header path registers the types in the program DTM (dtypes 5318 → 5349). Gotchas: `CParserSource` does not exist in Ghidra 12.1.4; raw `CParser.parse` registers zero typedefs; `#define` lines must be stripped. All 16 runtime structs created and size-verified (vbm 104, plane 24, texsys 28, face 136, bsp 92, actor 28, poly 236, dimmer 48, vpk index 76, res 80, zone 40, miptex 20, seq 24, sfd 8). Header: `research/notes/types/engine-types.h`. **Not yet done:** applying the types to function locals/params.
- 2026-11-30 — Snapshot refreshed to 4104 functions / 453 named.
- 2026-11-30 — **Subsystem inventory complete** (`analysis/subsystem-inventory.md`). **82.6 %** of all functions attributed; **61.4 %** of the 1819 non-library functions. **CRT/library = 2193 functions (54.7 %), 291,094 B (33.7 % of code)** — excluded from the naming target. Hot path from `WinMain`: **1107 reachable, 93.0 % attributed, 78 unexplained** (top-level dispatchers, led by `FUN_004878f0` 16 KB frame loop). Unclassified: 701 functions / 156,742 B, of which 570 have zero direct callers (vtable/pointer-table targets) and a **20-function / 20,858 B uniform handler cluster at `0x499–0x49e`** that is probably the pcode opcode handlers. Shared infrastructure (≥3 subsystems): 124 functions.
- 2026-11-30 — **Exit criterion denominator corrected.** "≥50 % named" is measured against the **1819 non-library functions**, not all 4104 — 54.7 % of the binary is MSVC CRT/STL/OS thunks and naming them is busywork. Attribution ≠ naming; the inventory measures attribution.
- 2026-11-30 — **Type library drafted**: 40 structs / 279 field rows (234 confirmed, 7 probable, 0 hypothesis, 37 explicitly open). Headline claims raised: `MungeTexture` operates on a `VbmFace*` not a texture struct; `VpkDirEntry` stride `0x4c` vs `ResRecord` `0x50`; the resource "hash table" is a chained linear list; `MemBlock` header `0x28` with `name[0]` doubling as a state mark. Biggest gap: the 444-byte `Entity` is ~10 % characterised and cannot be finished statically, because pcode addresses entity fields by bytecode offset.
- 2026-11-30 — **Open conflict flagged**: `engine-types.h` vs `types/vbm.md` on whether VBM header `+0x08` and `+0x30` are read at all, and whether describing `collDataOffset` (+104) as part of the header is misleading. This blocks applying types to locals/params, so it must be settled first.
- 2026-11-30 — **Verifier engaged** (`litellm/deepseek-v4.1-flash-th`, read-only): auditing the type library with instructions to refute rather than confirm → `research/notes/verification/type-library-audit.md`.
- 2026-11-30 — **Type-library audit complete.** 172 field rows sampled across all seven notes: **163 upheld, 7 refuted, 2 partially refuted, 0 insufficient-evidence**. All five headline claims **confirmed** — including `MungeTexture` → `VbmFace*` (proven three ways, decisively `(DAT_006b5ca8−DAT_006b5d5c)/0x88`) and the `VpkDirEntry` `0x4c` vs `ResRecord` `0x50` stride split. Refutation pattern: the author read **dword-indexed** Ghidra expressions as **byte** strides.
- 2026-11-30 — **The VBM header conflict is resolved against `engine-types.h`, not `vbm.md`.** The loader `fread`s exactly `0x68` bytes (`FUN_004ad130(&local_710,0x68,1,f)` @ `0x493f00`); `+0x08` and `+0x30` are **never read**, and `collDataOffset` (+104) is **not a header field**. `vbm.md` was right.
- 2026-11-30 — **Consequence for the workspace:** `rface_t` as applied to the Ghidra DTM is **wrong** — `+0x30` is `triangleIndices` not padding, `lightmap` @ `+0x54` and `mipCache[4]` @ `+0x58` are missing, `pad6c` is `dims`, and `expandedCount`/`expandedIndices` are hidden in `reserved[5]`. The 16 structs are in the DTM but must be **rebuilt and re-applied** before any type is propagated to locals/params. Also refuted: `DsSlot` stride (0xc → **0x30**), `SeqSoundEntry` terminator, `VbmPlane` type field (+0x10 → **+0x14**), `ZoneDescriptor` gap extent. Corrections being applied in `research/notes/verification/corrections-applied.md`.
- 2026-11-30 — **Subsystem 3 (map/geometry) drafted** (`analysis/map-geometry.md`, 509 lines, 13 sections; 43 names: 6 V / 37 G). **World collision never touches the BSP**: `BSPnodes` has 13 refs total (5 parser, 8 renderer cluster); server collision uses a **256-unit 2-D face grid** of **20-byte, Z-sorted** per-cell records with **precomputed running floor/ceiling Z**, which is what lets `Grid_BisectByZ` binary-search a column. `collDataOffset` is dead because world collision geometry *is* the face array. A level is one VBM blob: every section is `MM_TagMalloc`'d under **tag 5** and released by a single `MM_FreeTags(5,5)` in `VP_FreeLevel` `0x4702c0` (plus surface-cache tag 13, resource demotion tag 12). `InitializePolyobjData` rebases and pre-rotates brush geometry to actor-local at load time. Correction to an earlier assumption: `VP_GetPolyFromActor` takes a runtime entity (`entity+0x08` = polyobj index), not a face — the actor grid `DAT_005245d8` and face grid `DAT_006b5dac` are distinct structures sharing one traversal idiom. Open: `buildsurface` element count (`DAT_006b5d80` is the BSP count, assigned just after that allocation).
- 2026-11-30 — Verifier dispatched against subsystem 3 → `research/notes/verification/map-geometry-audit.md`. Renderer (subsystem 4) drafting started; it is also tasked with explaining `FUN_004878f0`, the 16 KB top unexplained hot-path function, since the exit criterion requires no unexplained hot-path function.
- 2026-11-30 — **Subsystem 3 audited and corrected in place.** Audit: 17 upheld / 4 partial / 2 refuted. Two port-breaking refutations fixed in the note: the **20-byte cell record table** (`+0x04` running max(`maxs.z`), `+0x08` running min(`mins.z`), `+0x0c` descending floor accumulator = bisect key, `+0x10` ascending floor accumulator; **no per-record ceiling Z** — ceiling is the per-cell `vp_FaceGridHasCeiling` byte) and the **level lifetime** claim (the 2×20000 B parse buffers and the `DAT_006b5d78` heads array + 12 B nodes are **CRT-heap**, freed by `FUN_004ae680`/`FUN_004ae730`, so tag 5 alone does not release a level). Also corrected: 12 light styles not 13, random phase belongs to `DIM_FLASHRANDOM` with sign **+**; dimmer name field is 0x20 bytes and both dimmer lookups are **linear**, not binary; BSP refs are 10 machine sites not 13 text matches; `Grid_BisectByZ` early-out wording was inverted; §1.3 load order corrected to spawn-actors-then-build-grid. **Two open items closed**: `buildsurface` count = `max(samplesU·samplesV)` over lightmapped faces × 8, and there are **three** per-cell grids (`vp_FaceCellGrid`, `a_polygrid`, `a_actorgrid`), both actor grids built by `FUN_00401000`. `VP_DimmerGetIntensity` promoted `G`→`V`; two `G` rationales that cited cvar strings belonging to *other* functions were rewritten as call-graph evidence.
- 2026-11-30 — **Subsystems 1–2 audited and corrected** (`verification/resource-zone-audit.md`): 53 claims — **33 upheld / 15 refuted / 5 partial**. Strongest result of the phase so far: **all 1184 compressed `TNP.VPK` entries decode with exact `oSize`/`0x97` terminator and re-compress byte-identically to the stored blob**, so the VPK writer is fully understood, not merely readable. Corrections applied across `formats/vpk.md`, `loader-validation.md`, `resource-layer.md`, `zone-allocator.md` and the name CSVs: the directory is a **paged linear array with no hash function at all** (`hashId` → **`dirIndex`**, the record's own dense index; the old "chained hash table linked via `rec[1]`" was a misread of the page node's `next`); the pack descriptor is `path[56]` + `isPack@0x38` + **`int fd@0x3c` from `_open`**, not a `FILE *`; `VPK_LookupFile`'s name is **argument 4**; the second RLE codec is VBM lightmap-only (not `.TEX`) with run cap **0xff**; `PakDirs` is **HKLM**; zone sentinel `userptr` is the zone base with the header spanning `+0x04..+0x2b`; `MM_FreeTag` takes 2 args. Tag census held: exactly **108** distinct literal tags, 107/108 caller mappings correct, only the tag-12 count off by one. `MM_Init` demoted `V`→`G` (probable real name `MM_ClearMainZone`); `MM_CheckHeap`'s four assertions are **transitively dead** — the live heap walker is `MM_DumpCmd`.
- 2026-11-30 — **Subsystems 1–2 drafted.** `resource-layer.md`: 36 engine functions + 14 CRT wrappers, byte-exact pack-descriptor / directory-record / resource-id-record layouts, mount→lookup→load flow, both codecs, 18 error paths. `zone-allocator.md`: 27 functions, zone + 40-byte block header, first-fit/purge/split/coalesce, confirmed boot ordering, **full 108-tag census**, 17 error paths. 79 names proposed (30 V / 49 G).
- 2026-11-30 — **Three further `engine-types.h` corrections queued** from the resource/zone pass: `vpk_packdesc_t.file` is an **`int fd` from `_open`**, not a `FILE *` (`engine-types.h:145`); `res_idrec_t.pad3c[2]` is **`lockCount`/`scope`**; `vpk_indexrec_t.hashId` should be **`dirIndex`** (`engine-types.h:161`). The VPK directory is a **paged linear array (1024/page) scanned with `strcmp`** — `vpk.md:56` and `loader-validation.md` §2.2 still describe a chained hash table and must be fixed. Verifier dispatched to adjudicate the conflict → `verification/resource-zone-audit.md`.
- 2026-11-30 — **Subsystems 7+8 started together** (actor/entity + scripting VM). They are coupled: the 444-byte entity is only ~10 % characterised *because* pcode addresses entity fields by bytecode offset, so the opcode table is the key to the entity layout. The `0x499–0x49e` 20-function uniform cluster is the lead, and the recovered opcode enum in `rcc-pcode.md` has an unresolved **doc 0.7 vs header 2.17** version mismatch never yet validated against this binary.
