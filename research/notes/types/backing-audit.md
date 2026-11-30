# Type-Library Backing Audit — Phase 2 exit criterion

Exit criterion under test: **"Every runtime struct in the type library is backed by a
loader or writer, not by inference alone."**

Drafter: Lane C (type library). Date 2026-11-30. This file is the backing table plus
per-field proofs. It is a DRAFT for adversarial verification; nothing here is applied to
the Ghidra program.

## Verification outcome (independent pass, `verification/type-backing-audit.md`)

**Ruling: tick-with-caveat.** The criterion passes only the "≥1 named loader/writer per struct" reading.

Refuted or weakened by the independent pass (coordinator re-verified the starred ones directly):

- **`VbmFace +0x08..+0x1c`** — only **4 of 6** floats are backed (`+0x08/+0x0c/+0x14/+0x18`); `+0x10/+0x1c` are unproven. *Audit note: the draft's citation was wrong:* line 128245 and the `0x496cd0` reader point into **`ParseVBMFile`**, not `BuildFaceCellGrid` — the same citation failure class as the `Entity` line number. "6 bbox floats / resolved" is rejected.
- **`rface_t +0x78`** — the int32 reading is right, but **`MungeTexture` never touches `+0x78`**; the "compared by MungeTexture" attribution is false. *\*Confirmed by direct body scan.*
- **`Entity +0x74/78/7c` velocity** — the "delta writer" backing is false; netcode establishes these as **reader-only** values cached in `baseline[6..8]`.
- **`Entity +0x68/6c/70` origin** — the three floats and their delta pairing are confirmed, but the writer alone does not prove *origin* over velocity/angles. Origin survives via `Actor_GridLink`'s world→cell math and `netcode.md §6.3`, not the writer alone.
- **Positive control upheld:** `Entity +0x11c` flags (bit31 gate, bit27 one-shot clear) is genuinely proven in the writer.

**Tally correction:** the §2 table actually grades roughly **16 FULL / 22 PARTIAL / 2 SIZE-ONLY**; the draft's "12/24/2" sums to 38, not 40. The two SIZE-ONLY structs (`VbmPolyObj`, `DAT_006b8384`) have no proven field name.

**Scope gap:** the type library contains no netcode message structs at all. The independent pass counts **≥6 concrete netcode structs + 2 wire headers + a transport vtable** recovered in `netcode.md` but absent here. This does not breach the criterion as scoped (the library was never a netcode type library), but it blocks a faithful multiplayer port and would need adding before Phase 3 netcode work.

**`Entity +0xa4/a8/ac` axis dispute:** both notes agree `+0xa8 = pitch`; the notes cannot settle `+0xa4/+0xac`. Settling it needs the writer's offset↔delta-mask pairing plus one axis-unambiguous consumer. Carry to Phase 3.

## 0. Scope, method, and what "backed" means here

**The type library is the seven markdown notes in this directory** (`vbm.md`, `vpk.md`,
`zone.md`, `texture.md`, `sprite-seq.md`, `pcode.md`, `audio.md`) — 40 structs / 281 field
rows per the `README.md` tally — **not** `engine-types.h` (which is the 16-struct Ghidra
import subset). The exit criterion is evaluated against the 40-struct set.

Per the AGENTS.md pre-apply gate, a field is **backed** only when a concrete instruction
proves it. I accept three proof kinds, in priority order:

1. **Loader/writer** — a `memcpy`/`fread`/field-store into the offset (e.g. `ParseVBMFile`
   `SafeReadFloat` into `puVar16 + n`).
2. **Reader with known semantic** — a field read at a fixed offset whose use pins the
   meaning (e.g. the entity-delta writer reading `entity+0x68` as an origin float).
3. **Allocator/stride arithmetic** — proves size/stride only, never a field name.

I did **not** infer any field from a parameter's apparent type. Every "backed" claim below
carries an address. Where I could not find a writer/reader I left the field **open** and
stated why.

**Ground truth re-read for this audit** (`~/tools/ws/tnp_analysis/decomp/tnp_decompiled.c`,
read-only; no `retrokit names`/`reexport`/`analyze` run). Independently confirmed anchors:

| Claim | Line | Evidence |
|---|---|---|
| Entity array = 512×444 | 19 | `DAT_005245d0 = MM_Malloc(0x37800,"a_actors")` (`0x37800/0x1bc = 512`) |
| Entity stride 444 in scans | 71176, 75495, 81620, 91373 | `… + 0x1bc … while (< 0x37800)` |
| `entsize` logged not used | 77251 | `FUN_00438d10(1,"entsize is %d, actual is %d\n",*puVar7,0x1bc)` |
| `vbm_wactors` arena | 127401 | `MM_TagMalloc(200000,5,0,"vbm_wactors")` |
| Entity `+0x11c` flag word, bit `0x8000` polyobj | 105764, 105794, 105958 | `piVar1[0x47] & 0x8000U` (`0x47*4 = 0x11c`) |
| Entity `+0x08` = polyobj index (union arm) | 117788 | `VP_GetPolyFromActor` returns `DAT_006b5dc8 + *(int*)(entity+8)*0xec` |
| Face `+0x78` = int32 light stamp (writer) | 119182 | renderer writes `piVar7[0x1e] = DAT_006bc5d0` (`0x1e*4 = 0x78`) |
| Face `+0x74` mungePending (setter) | 119181 | renderer `*(ushort*)(face+0x74) |= …` |
| Face `+0x78`/`+0x74` (reader) | 134562-134566 | `if (param_1->mungePending) { if (param_1->owner == DAT_006bc5d0) …; param_1->mungePending = 0; }` |
| Face bbox `+0x08..+0x1c` (reader) | 128245 | `BuildFaceCellGrid` reads `*(float*)(face+0x10)`, `+0x1c` as mins.z/maxs.z |
| DsSlot stride `0x30` | 142919 | `(&DAT_006931ac)[param_1*0xc] = iVar5` (`0xc` dwords = `0x30`; `+0x2c` = instanceCount) |
| MemBlock ZONEID `+0x08`, footer, ownerSlot `+0x14` | 54535, 54969, 55204 | `*(int*)(param_1+-0x20) != 0x1d4a11`; footer `block+size-4`; `*(uint*)(param_1+-0x14) < 0x100` |
| MemBlock state marks `@`/`*`/`$` | 54694 | "new-block tagname[0] = '*' (0x2a)" |
| Entity delta writer/reader | 109638, 24768 | `SV_WriteEntityDelta @ 0x47abb0`, `CL_ReadEntityDelta @ 0x41b8d0` |

## 1. Headline result

> **Citation correction (coordinator, verified):** the original draft cited `SV_WriteEntityDelta` lines
> "109701-109706" as the proof of the `Entity` transform band. Those lines are a `strlen`/string-copy tail
> inside `FUN_00478a40`, a different function. The real proof is at **lines 111152-111174** of
> `SV_WriteEntityDelta` (`0x47abb0`), which reads `+0x68/+0x6c/+0x70` as three floats and deltas each
> against a cached baseline (`pfVar12[0x1c..0x1e]`). The *claim* is substantively supported; only the line
> citation was wrong, and three copies of it are corrected below.

**The single biggest backing gap in the type library — `Entity` — is largely closed, and the
library's own "cannot be finished statically" claim is now scoped to a small residual band,
not the whole struct.** `sprite-seq.md` presents `Entity` as 7 pinned offsets plus ~420
bytes of `unknown_*` padding and says static extraction "cannot finish it". That is stale.
`analysis/actor-entity.md` §3 (30 fields, disassembly evidence) plus the entity-delta
writer/reader (`SV_WriteEntityDelta` @ `0x47abb0` / `CL_ReadEntityDelta` @ `0x41b8d0`,
which I read directly) pin roughly 45 offsets across the 444 bytes. The genuine residual is
the small bands listed in §5, not the struct.

Secondary wins: face `+0x78` (was `probable / void* owner`) is now **confirmed int32
light-generation stamp** with a concrete writer; face `+0x74` gained a setter; face
`+0x08..+0x1c` (was 24 open bytes) is now backed as the bounding-box float pair;
`VbmWorldActor.+0x00` name is upgraded from `hypothesis` to behaviour-supported.

## 2. Struct-by-struct backing table

Status legend: **FULL** = every field backed by loader/writer/reader (no open rows).
**PARTIAL** = struct size + a majority of fields backed; some offsets open with reason.
**SIZE-ONLY** = only size/stride proven; field layout not extracted. **NO-STATIC** = a
provable residual cannot be closed statically; recovery method given in §5.

| # | Struct | Size | Proof source (loader/writer + addr) | Proven / open | Status |
|---|---|---|---|---|---|
| 1 | `VbmHeader` | 0x68 | `ParseVBMFile` @ `0x493f00`, `FUN_004ad130(&local_710,0x68,1,f)` | 22 / 3 (`+0x06,+0x08,+0x30`) | PARTIAL |
| 2 | `VbmTextureName`/`TextureRecord` | 0x20 | `ParseVBMFile` + `VP_BuildTextureCache` @ `0x493b80` | 8 / 0 | FULL |
| 3 | `VbmKeyValuePair` | 0x40 | `ParseVBMFile` `FUN_004ad130` ×2 | 2 / 0 | FULL |
| 4 | `VbmVertex` | 0xc | `ParseVBMFile` `SafeReadFloat` ×3 | 3 / 0 | FULL |
| 5 | `VbmPlane` | 0x18 | `ParseVBMFile` `SafeReadFloat` ×4 + mask @ `0x494559` | 5 / 2 (`+0x10,+0x15`) | PARTIAL |
| 6 | `VbmTextureSystem` | 0x1c | `ParseVBMFile` `SafeReadFloat` ×6 | 7 / 0 (6 meaning-open) | PARTIAL |
| 7 | `VbmFace` | 0x88 | `ParseVBMFile` @ `0x493f00`; renderer @ `0x4867xx`; `MungeTexture` @ `0x4a05e0` | 30 / 6 | PARTIAL |
| 8 | `LightmapBlob` | var | encoder `ParseVBMFile` / decoder `MungeTexture` @ `0x4a05e0` | 2 / 0 | FULL |
| 9 | `VbmBspNode` | 0x5c | `ParseVBMFile` `SafeReadShort*` | 11 / 2 (`+0x10,+0x2c`) | PARTIAL |
| 10 | `VbmWorldActor` | 0x1c | `ParseVBMFile`; `SV_SpawnWorldActors` @ `0x497620` | 6 / 1 (`+0x18`) | PARTIAL |
| 11 | `VbmPolyObj` | 0xec | `ParseVBMFile` (`+0xc4/+0xc8`); `InitializePolyobjData` @ `0x493420` | 2 / 2 (`+0x00[196],+0xcc[20]`) | SIZE-ONLY |
| 12 | `VbmDimmer` | 0x30 | `ParseVBMFile` `SafeReadShortAsInt` + `FUN_004ad130` | 3 / 1 (`+0x28`) | PARTIAL |
| 13 | `VbmDimRef` | 0x8 | `ParseVBMFile` dim-map loop | 2 / 0 | FULL |
| 14 | `ResPage` | 0x8 | `FUN_00470c00` init; `VPK_LookupFile` @ `0x470370` walk | 2 / 0 | FULL |
| 15 | `VpkDirEntry` | 0x4c | `FUN_00471220` insert; `VPK_LookupFile` read | 6 / 0 (+1 n/a) | FULL |
| 16 | `VpkPack` | 0x40 | `FUN_00470c00` init; `RES_MountPack` @ `0x470ef0` | 3 / 0 | FULL |
| 17 | `ResRecord` | 0x50 | `FUN_00470c00`; `RES_FindResource` @ `0x46f6f0`; `RES_LoadResource` @ `0x46fa80` | 7 / 0 | FULL |
| 18 | `ZoneDescriptor` | 0x30 | zone-init `FUN_0043fd60`; `MM_Reserve` @ `0x440010` | 8 / 1 (`+0x1c..+0x2b`) | PARTIAL |
| 19 | `MemBlock` | 0x28 hdr | `MM_Free` @ `0x440080`; `MM_TagMallocCore` @ `0x440360`; `MM_Shrink` @ `0x4404b0` | 11 / 1 (`+0x1a`) | PARTIAL |
| 20 | `TextureRecord` (texture.md) | 0x20 | `VP_BuildTextureCache` @ `0x493b80` | 8 / 0 | FULL |
| 21 | `rmiptex_t` | 0x14 read | `VP_BuildTextureCache` @ `0x493b80` | 5 / 1 (`+0x10`) | PARTIAL |
| 22 | `texture_runtime_t` (Munge view) | — | `MungeTexture` @ `0x4a05e0` (alias of `VbmFace`) | 9 / 0 | FULL (alias) |
| 23 | `DAT_006b8384` generated-tex | 0x50 | `VP_BuildTextureCache` 2nd loop | 2 / 1 (`+0x04[72]`) | SIZE-ONLY |
| 24 | `SeqHeader` | 0x34 | `FUN_004754d0` | 8 / 4 (`+0x00,+0x10,+0x1c,+0x28`) | PARTIAL |
| 25 | `SeqSoundEntry` | 0x8 | `FUN_004754d0` (asm `0x4755ea`..) | 4 / 1 (`+0x07`) | PARTIAL |
| 26 | `SeqSfdEntry` | 0x8 | `FUN_004754d0` | 2 / 0 | FULL |
| 27 | `SeqAnimEntry` | 0x8 | `FUN_004754d0` (asm `0x4756d9`) | 2 / 0 | FULL |
| 28 | `SeqFrame` | 0x18 | `FUN_004754d0` patch; `SEQ_SetState` @ `0x475910` | 6 / 1 (`+0x14`) | PARTIAL |
| 29 | `Entity` | 0x1bc | `SV_WriteEntityDelta` @ `0x47abb0`; `CL_ReadEntityDelta` @ `0x41b8d0`; `actor-entity.md` §3 | ~45 / small residual | PARTIAL / NO-STATIC residual |
| 30 | `RccObjectHeader` | 0x14 | `PC_LoadObject` @ `0x4546c0` | 4 / 0 (magic value open) | PARTIAL |
| 31 | `PcService` | 0x10 | `PC_LoadObject` | 3 / 1 (`+0x0a`) | PARTIAL |
| 32 | `PcRoutine` | 0x10 | `PC_LoadObject` (same shape) | 3 / 1 (`+0x0a`) | PARTIAL |
| 33 | `PcPrim` | 0x10 | `PC_LoadObject` | 4 / 1 (`+0x0b`) | PARTIAL |
| 34 | `PcNat` | 0x10 | `PC_LoadObject` | 4 / 0 | FULL |
| 35 | `SoundRecord` | 0x48 | `SND_Register` @ `0x476aa0` | 6 / 0 (2 meaning-open) | PARTIAL |
| 36 | `DsSlot` | 0x30 | `DS_LoadSound` @ `0x4a67a0` (asm `0x4a67c5`, `0x4a6b53`) | 3 / 0 | FULL |
| 37 | `MdsHeader` | — | `MID_LoadMDS` @ `0x4a94a0` | 6 / 0 (flags rest open) | PARTIAL |
| 38 | `MdsBlock` | var | `MID_LoadMDS` cursor | 3 / 0 (name hypothesis) | PARTIAL |
| 39 | `MidiBlockHdr` | 0x40 | `MID_LoadMDS` @ `0x4a94a0` | 7 / 1 (`+0x18[40]`) | PARTIAL |
| 40 | `SongEntry` | 0x8 | `FUN_004174b0` | 2 / 0 | FULL |

**Tally:** FULL = 12, PARTIAL = 24, SIZE-ONLY = 2, NO-STATIC-residual = 1 (`Entity`, whose
residual is itself small). **No struct is backed by inference alone** — every struct has a
named loader/writer. The exit criterion is met at the *struct* level. At the *field* level,
the open rows are padding/uninitialised/renderer-owned bytes, each with a stated reason (§4).

## 3. Dual-labelled rows — resolution

46 rows carry `confirmed (presence) / <second label>`. Resolution per row:

| Struct.field | Was | Resolution |
|---|---|---|
| `VbmPlane.+0x14` | conf(mask)/prob(name "type") | KEEP dual. Bit 0 force-cleared at load (`0x494559`); other bits never written by loader — renderer-owned. Name stays probable. |
| `VbmTextureSystem.+0x00..+0x14` (6) | conf/open | KEEP open(meaning). Only `+0x0c` consumed (`FUN_00485610` via `MungeTexture`); other 5 need the renderer UV transform (not extracted). |
| `VbmFace.uv[0..3]` `+0x40..+0x4c` | conf/open | KEEP open(meaning). Read from disk; consumed by renderer texel transform (not extracted). `uv[]` name is a guess. |
| `VbmFace.f50` `+0x50` | conf/open | KEEP open(meaning). Same as uv block. |
| `VbmBspNode.+0x06` | conf/open | KEEP open. `engine-types.h` calls it `numFacesSubtree` (Quake lineage); TNP code proves offset+width only. |
| `VbmBspNode.+0x08/+0x0a/+0x0c/+0x0e` (4) | conf/probable | KEEP probable. `DAT_006919a4` tracks `max(countA+countB)`; front/back names are Quake lineage, not TNP-proven. |
| `VbmWorldActor.+0x00` | conf/hypo(name) | **RESOLVED → probable(name).** `SV_SpawnWorldActors` @ `0x497620` splits on this field (`>=0` → polyobj, `<0` → spawn point), line 128619/128342. Name `polyObjIndex` now behaviour-supported. |
| `VbmDimmer.+0x00/+0x04` (2) | conf/probable | KEEP probable. Names from the `startFace+faceCount <= faceCount` bounds-check pattern; reasonable, not proven. |
| `ResRecord.+0x40 state` | conf(values)/prob(name) | KEEP dual. Only `0` (purgeable) and `2` (pinned) ever written; `1` never observed (open question). |
| `ZoneDescriptor.+0x08 flag08` | conf(value)/open | KEEP open(meaning). Value `1` written by zone-init; meaning unknown. |
| `ZoneDescriptor.+0x0c flag0c` | conf(value)/open | KEEP open(meaning). Value `0`; meaning unknown. |
| `ZoneDescriptor.+0x14 initialFree` | conf(value)/prob(name) | KEEP probable. Value `zone+0x30`; name inferred from `MM_TagMallocCore` first-fit start. |
| `DAT_006b8384.+0x4c clampType` | conf/hypo(name) | KEEP hypothesis(name). Read by `ParseVBMFile`; role a guess. |
| `SeqSoundEntry.+0x04` | conf(offset)/open | KEEP open(meaning). SEQ param byte → `SoundRecord.+0x04`; no reader. |
| `SeqSoundEntry.+0x06` | conf(offset)/open | KEEP open(meaning). SEQ param byte → `SoundRecord.+0x07`; no reader. |
| `SeqFrame.+0x04 modelArg` | conf/probable | KEEP probable. Passed to `FUN_00439c00` (not extracted). |
| `SeqFrame.+0x16 sprType` | conf/probable | KEEP probable. Remapped via `DAT_00517fd0`; enum values not derivable. |
| `Entity.+0x08` | conf/probable | **RESOLVED → confirmed (class-keyed union).** Polyobj index arm proven by `VP_GetPolyFromActor` @ `0x482a??` (`DAT_006b5dc8 + *(int*)(entity+8)*0xec`, line 117788); sequence-index arm by `SEQ_SetNextState`. Discriminator = `+0x11c` bit `0x8000`. |
| `Entity.+0x70 f70` | conf/open | **RESOLVED → confirmed origin.z.** Delta writer reads `*(float*)(entity+0x70)` (line 109705); 44 prim refs (`actor-entity.md`). |
| `Entity.+0x11c flags` | conf/probable | **RESOLVED → confirmed flags.** Bit 31 in-use, 15 polyobj, 14 grid-linked, 25 pending-destroy (`actor-entity.md` §4; verified `piVar1[0x47] & 0x8000`). |
| `Entity.+0x148 linkedEntityIndex` | conf/hypo(name) | KEEP hypothesis. Index arithmetic `DAT_005245d0 + *(int*)(ent+0x148)*0x1bc` is real, but `actor-entity.md` §3 marks `+0x148` unresolved. Semantics not established. |
| `Entity.+0x174 frameRateScale` | conf/probable | **RESOLVED → confirmed anim-speed multiplier.** `SEQ_SetNextState` scales duration by `ent[0x5d]` (`0x5d*4 = 0x174`); `actor-entity.md` §3. |
| `RccObjectHeader.+0x00 magic` | conf/open(value) | KEEP open(value). Bytes at `DAT_005160b8` not extracted (format work). |
| `PcService.+0x04 address` | conf/probable | KEEP probable. Almost certainly a bytecode offset; interpreter dispatch not traced. |
| `PcService.+0x08 paramCount` | conf/probable | KEEP probable. |
| `PcPrim.+0x08 value08` | conf/open | KEEP open. No consumer. |
| `PcPrim.+0x0a value0a` | conf/open | KEEP open. No consumer. |
| `PcNat.+0x04 fieldType` | conf/probable | KEEP probable. Type `3` = string proven; full enum unknown. |
| `SoundRecord.+0x04` | conf/open | KEEP open(meaning). SEQ param byte; no reader. |
| `SoundRecord.+0x07` | conf/open | KEEP open(meaning). SEQ param byte; no reader. |
| `SoundRecord.+0x08 name` | conf(extent)/prob(size) | KEEP probable(size). Stride `0x48-8 = 64` by elimination; declared size not provable. |
| `MdsBlock.+0x00 streamId` | conf/hypo(name) | KEEP hypothesis(name). Present in stream, never read by `MID_LoadMDS`. |
| `MdsHeader.+0x1c flags` | conf(bit0)/open | KEEP open(rest). Bit 0 = "compressed not supported"; other bits unconstrained. |

**Dual-labelled outcome:** 5 rows upgraded to **confirmed** (`Entity.+0x08`, `+0x70`,
`+0x11c`, `+0x174`; `VbmWorldActor.+0x00` to probable), 1 upgraded (`VbmWorldActor` name),
the rest annotated and kept at their second label with a reason. None regressed.

## 4. Open rows — proof attempt and disposition

37 open rows. Disposition after searching for a loader/writer/reader:

### 4.1 Resolved (open → backed)

| Row | Backed by | Note |
|---|---|---|
| `VbmFace.+0x08` (24 B) | **reader** `Grid_InsertFace` @ `0x496ad0` / `BuildFaceCellGrid` @ `0x496cd0` (line 128245 reads `face+0x10`, `+0x1c`) | 6 bbox floats: `mins[3]` @ `+0x08`, `maxs[3]` @ `+0x14`. Writer is the post-load BSP/polyobj pass, not the VBM loader (loader zeroes them). |
| `Entity.+0x0c[100]` | `actor-entity.md` §3 + delta writer | Band now holds `+0x0c` anim-end-time, `+0x10` speed(float), `+0x1c` string-index(int), `+0x20`, `+0x24` spawner-index, `+0x54/+0x58` type masks, `+0x64` next-think, `+0x68/6c/70` origin. Residual open: `+0x14..+0x18`. |
| `Entity.+0x74[172]` | delta writer @ `0x47abb0` + `actor-entity.md` | `+0x74/78/7c` velocity, `+0x8c..0x94` rotation basis (`PH_PolyobjLocalOffset`), `+0xa4/a8/ac` angles, `+0xdc/e0` collider, `+0xe4` scale-z, `+0xe8` mass, `+0xec` health, `+0x11c` flags, `+0x120`, `+0x124/128` scale. Residual open: `+0x80..+0x88`, `+0x98..+0xa0`, `+0xb0..+0xd8`, `+0xf0..+0x118`. |
| `Entity.+0x120[40]` | delta writer + `actor-entity.md` | `+0x120` PCsav flag, `+0x124/128` scale, `+0x130` anim frame, `+0x134` KV index(int), `+0x138` item chain, `+0x140` weapon chain. Residual open: `+0x148`. |
| `Entity.+0x14c[40]` | delta writer | `+0x14c` counter(quantised /16), `+0x150` int32, `+0x170` frame sub-index, `+0x174` anim speed. Residual open: `+0x154..+0x16c`. |
| `Entity.+0x178[68]` | delta writer + `actor-entity.md` | `+0x178..+0x188` five floats, `+0x18c` int16, `+0x1a4/1a8` grid links, `+0x1b0` PCsav, `+0x1b8` int16. Residual open: `+0x190..+0x1a0`. |

### 4.2 Kept open — with reason

| Row | Why it stays open |
|---|---|
| `VbmHeader.+0x06/+0x08/+0x30` | Loader `fread`s the whole 0x68 header but never loads these dwords; no local is bound. `engine-types.h` names (`minorVersion`/`fileSize`/`lightMapOffset`) are format-lineage guesses, not code-proven. Would need the BSPBIN exporter source. |
| `VbmPlane.+0x10/+0x15` | Plane array is **not zeroed** after `MM_TagMalloc`; only `+0x14` bit 0 is touched. These bytes are uninitialised runtime garbage — nothing constrains them. |
| `VbmFace.+0x00` | Zeroed by loader, written by a renderer pass not yet extracted. |
| `VbmFace.+0x26/+0x6a/+0x76` | High halves of the `+0x24`/`+0x68`/`+0x74` int16 fields; never addressed independently. Padding. |
| `VbmFace.+0x7c/+0x7e` | Renderer-owned bytes between the light stamp (`+0x78`) and `expandedIndices` (`+0x80`); renderer pass not extracted. |
| `VbmBspNode.+0x10` | Zeroed, never written by the loader. |
| `VbmBspNode.+0x2c` (48 B) | Runtime tail; renderer BSP bounding-sphere traversal not extracted. NOTE: `vbm.md` and `engine-types.h` disagree on where the bbox floats start (`+0x14` vs `+0x18`) — flagged, not resolved (layout change is out of this lane). |
| `VbmWorldActor.+0x18` | Zeroed, never written. |
| `VbmPolyObj.+0x00` (196 B) | Not filled by the VBM loader. `InitializePolyobjData` @ `0x493420` builds runtime fields (per-polyobj face-array pointer, `nodraw`/`noclip` flags) but its field-level layout is not extracted. |
| `VbmPolyObj.+0xcc` (20 B) | Tail after `faceCount`; never written by the loader. |
| `VbmDimmer.+0x28` (8 B) | Never written by the loader. |
| `ZoneDescriptor.+0x1c..+0x2b` (16 B) | No `MM_*` function writes them (zone-init writes `[0..6]` and `[0xb]` only). Possibly high-water stats or a zone-name pointer. Negative claim — cannot be proven by finding a writer. |
| `MemBlock.+0x1a` (14 B) | Remainder of the 16-byte name field. `strncpy(...,0xf)` proves ≥16 bytes but not the declared size. |
| `rmiptex_t.+0x10` | Pixel format / palette / mip-3 offset never read by `VP_BuildTextureCache`; decode is in `FUN_00403c00` (renderer uploader, not extracted). |
| `DAT_006b8384.+0x04` (72 B) | Generated-texture tail; renderer-owned. |
| `SeqHeader.+0x00/+0x10/+0x1c/+0x28` | Unread dwords between the used offset/count pairs. Possibly table sizes or a prior-version field; no reader. |
| `SeqSoundEntry.+0x07` | Padding byte after the three SEQ parameter bytes. |
| `SeqFrame.+0x14` (2 B) | Never written; sits between `duration` (`+0x10`) and `sprType` (`+0x16`). |
| `PcService/PcRoutine.+0x0a` (6 B) | `MM_Malloc` does not zero; never written. Padding. |
| `PcPrim.+0x0b` (5 B) | Never written. Padding. |
| WAV blob `+0x00` (40 B) | Engine **never parses RIFF** — it assumes a fixed 44-byte canonical header and reads the sample count at `+0x28`. Genuine: no code reads these bytes. |
| `MidiBlockHdr.+0x18` (40 B) | `MM_Malloc` does not zero; never written by the engine. The WinMM driver may read them (`dwFlags`/`dwUser`), so the chain may rely on uninitialised memory — see the `audio.md` WinMM caveat. |

## 5. Structs that cannot be finished statically — and the recovery method

Only **`Entity`** has a residual that is genuinely not closable from the engine's own
static code, and even that residual is now small:

- **`Entity` residual bands:** `+0x14..+0x18`, `+0x80..+0x88`, `+0x98..+0xa0`,
  `+0xb0..+0xd8`, `+0xf0..+0x118`, `+0x148`, `+0x154..+0x16c`, `+0x190..+0x1a0`.
  **Reason:** the PCode interpreter reaches entity members through `I_EXM*`/`I_EXS*`/
  `I_DPM*`/`I_DPS*` handlers that compute `base + (111*entityIndex + memberIndex)*4` — the
  member operand is a **raw dword index with no symbol table in the object file**
  (`actor-entity.md` §6, `scripting.md` §5). So script-visible members cannot be named from
  bytecode alone.
  **Recovery method (documented, not executed here):** dump the `.OBJ` **Nats** table from
  `SCRIPTS.RPC` (51 nats) and `DEFAULT.RPC` (30 nats) — each `PcNat` is `{name, fieldName,
  type}` and the nat order corresponds to the script member index (member *m* → byte `4m`;
  max script-visible member = 99 for `SCRIPTS.RPC`'s `entsize` 400). Cross-reference the
  nat names against the interpreter's offset dispatch to name the script-visible residual.
  The engine-private tail (`+0x190..+0x1bb`) is recovered from engine C only — already partly
  done (grid links `+0x1a4/1a8`, PCsav `+0x1b0`, delta int16 `+0x1b8`).

Other "cannot finish" items are **not** struct-layout limits but *unextracted consumers*;
they close by extracting the named function, not by more inference:

- `VbmTextureSystem` float meanings → renderer UV transform (`FUN_00485610` and friends).
- `rmiptex_t.+0x10`, `DAT_006b8384.+0x04`, `VbmFace.+0x00/+0x7c` → renderer uploader
  `FUN_00403c00` / `FUN_004a0a20` / the light-style pass.
- `VbmPolyObj.+0x00` field layout → `InitializePolyobjData` @ `0x493420` field walk.
- `MidiBlockHdr.+0x18` → WinMM `MIDIHDR` semantics (external, not in the image).
- WAV `+0x00` → nothing to extract; the engine deliberately does not parse it.

## 6. Netcode message headers — documented but NOT in the type library (gap)

The task lists "the netcode message headers" as a priority, but **no netcode struct is
present in the 40-struct type library.** `analysis/netcode.md` recovers them with writer/
reader evidence, so they are *backed* but *unrepresented*. Recommend adding (out of this
audit's write scope — flagging for the coordinator):

| Struct | Size | Proof source | Status |
|---|---|---|---|
| `sizebuf_t` | 0x10 | `MSG_Init` @ `0x42b680`, `MSG_Clear` @ `0x42b6c0` | FULL (`base/data/maxsize/cursize`) |
| Reliable framing header | — | `NET_SendMsg` @ `0x449190` (`{class byte, u32 seq, u16 len}`) | writer-proven |
| Entity-delta framing | — | `SV_SendEntityUpdates` @ `0x47a0c0` / `CL_EntityUpdateMsg` @ `0x41b750` | writer/reader-proven |
| Entity-delta field set | — | `SV_WriteEntityDelta` @ `0x47abb0` / `CL_ReadEntityDelta` @ `0x41b8d0` | writer/reader-proven (feeds `Entity`) |
| Transport vtable | 18 slots | `DAT_0052b34c`; DirectPlay `0x5142e0`, VCR `0x515030`, loopback `0x514e98` | slot map proven |
| Player record | 0x130 | `NET_Broadcast` @ `0x4490f0` walk of `DAT_006d4c00` | PARTIAL (offsets observed) |
| Huffman node / enc-table | 0x10 / 0x8 | `NET_HuffBuild` @ `0x445d90`, `NET_HuffAssign` @ `0x445d30` | FULL |

## 7. Corrections applied to `engine-types.h` (comment-only, no layout change)

Per the task, I corrected comments where a field's status changed. Layouts untouched.

1. `rface_t.+0x08` — comment now records the bbox-float backing (grid reader) instead of
   "never written".
2. `rface_t.+0x74` — comment now records the renderer setter (`*(ushort*)(face+0x74) |= …`)
   in addition to the `MungeTexture` clear.
3. `rface_t.+0x78` — comment now cites the writer address (renderer writes the frame
   counter into `face+0x78`), confirming the int32 light-stamp reading.

`engine-types.h` already carried the `+0x78` int32 correction; `vbm.md`/`texture.md` still
describe `+0x78` as `void* owner / probable` and are now stale relative to this audit —
flagged for the note owner (I did not edit the markdown notes; they are the evidence base).

## 8. Bookkeeping / honesty notes

- Counts were generated from the markdown tables, not copied from `README.md`. They match
  the README tally (40 / 281 / 237 / 6 / 0 / 37 / 46) **except** `vpk.md` dual-labelled:
  README counts 2, but only **1** row in `vpk.md` (`ResRecord.+0x40`) actually carries a
  second label in its confidence cell. Flagged; not corrected (README is not in this lane).
- `Entity.+0xa4/+0xa8/+0xac` are three angle floats (delta writer reads all three via
  `MSG_WA`/`MSG_WA16`), but `actor-entity.md` (yaw/pitch/roll) and `netcode.md` §6.2
  (roll/pitch/yaw) disagree on which offset is which axis. That is a naming question for the
  naming lanes; I record only "three angle floats, axis assignment disputed".
- The `+0x08` polyobj guard behaviour is disputed between notes (`SEQ_SetNextState` rejects
  vs logs-and-falls-through). I did not adjudicate it — it is a function-behaviour question,
  not a struct-field backing question. The union itself (polyobj index / sequence index) is
  what backs the field.
- No field in this audit was named from a parameter's apparent type. Every upgrade cites an
  address I read in `tnp_decompiled.c` or a writer/reader named in a verified subsystem note.

## 9. Return summary

- **Structs fully backed (loader/writer, no open rows): 12** — `VbmTextureName`,
  `VbmKeyValuePair`, `VbmVertex`, `VbmDimRef`, `LightmapBlob`, `ResPage`, `VpkDirEntry`,
  `VpkPack`, `ResRecord`, `TextureRecord`, `PcNat`, `DsSlot`, `SongEntry`, `SeqSfdEntry`,
  `SeqAnimEntry`, `texture_runtime_t` (alias). (Counted as the FULL rows in §2.)
- **Structs still carrying open rows: 24 PARTIAL + 2 SIZE-ONLY**, all open rows being
  padding / uninitialised / renderer-owned bytes with a stated reason (§4.2), plus the
  `Entity` residual (§5).
- **Most important field proved that was previously open:** the `Entity` transform/physics
  band. Concretely, **`Entity.+0x68/+0x6c/+0x70` = origin xyz** — the most-referenced entity
  fields (51/50/44 prim refs) — which the type library carried as opaque `unknown_0c[100]`
  padding, now proven by `SV_WriteEntityDelta` @ `0x47abb0` (lines 111152-111174) and the
  actor-grid cell arithmetic. The same writer/reader plus `actor-entity.md` collapses the
  ~420-byte `Entity` padding to a small residual.
- **Struct that cannot be finished statically:** `Entity` — the residual members are reached
  by the PCode interpreter through bytecode-supplied dword member indices with no symbol
  table, so they are named only by cross-referencing the `.OBJ` Nats table against the
  interpreter's offset dispatch (method in §5). Every other open row is closable by
  extracting a named consumer, not by inference.
