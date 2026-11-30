# Animation subsystem — independent audit of `analysis/animation.md`

**Auditor role:** adversarial verifier (attempt to refute, not to agree).
**Draft under audit:** `research/notes/analysis/animation.md` (547 lines).
**Name proposals audited:** `research/notes/names/animation.csv` (18 rows).
**Ground truth used:** `~/tools/ws/tnp_snapshot_v2/decomp/` (`tnp_decompiled.c`, `functions.csv`, `calls.txt`,
`strings.txt`, `data_symbols.txt`, `imports.txt`) plus raw `research/bin/tnp_z_extract/tnp.exe`
(SHA-256 `1b67aba5…4af92b` — matches the draft) and `research/bin/tnp_z_extract/TNP.VPK`-derived
`unpacked/TNP/`. Data files were opened read-only; nothing under `/mnt/nas/Vaults` or the live
`~/tools/ws/tnp_analysis` workspace was modified. Throwaway parsers live in `/tmp/kilo/`.

**Snapshot provenance note.** The draft cites `tnp_snapshot_v1`; the task mandates `tnp_snapshot_v2`.
I diffed the two: the `.c` files differ only by applied type names (`zone_block_t`, `rface_t`) and the
`MungeTexture` signature. Every function relevant to this audit (`004754d0`, `00475c70`, `00475e60`,
`00475ed0`, `00475b60`, `00439c00`, `00475850`, `00402b80`, `00459510`, `00459ba0`, `00423580`) is
**byte-identical** between v1 and v2. I cite v2 line numbers. This is a stale-citation issue, not an
evidentiary one.

---

## 0. Verdict tally

### Headline claims (8)

| Verdict | Count |
|---|---|
| **U (upheld)** | 7 |
| **P (partial)** | 1 |
| **R (refuted)** | 0 |

### Sub-claims (80)

| Verdict | Count |
|---|---|
| **U (upheld)** | 59 |
| **P (partial)** | 14 |
| **R (refuted)** | 7 |

The 7 refutations are: the "no table-size fields in the header" claim, the per-bit frame-flag census,
the "0x40 on 839 frames / 21%" census, the jitter **sign**, the "a long frame forces multi-frame catch-up"
claim, the "839" repeat in the census table, and the "demo `.SEQ` is untested / does not exist" claim.
The 14 partials cluster around: retail-vs-demo `sndSize` semantics, `next == -1` exclusivity,
`+0x08` union regression, the pump-return skip, `72…78` reachability, `sFDPrecache` mischaracterization,
the `*DAT_005253cc` deref, the `RES_FindTraced` "open conflict" framing, and over-graded V grades.

---

## 1. Per-claim audit

Evidence format: `tnp_decompiled.c:<line>` (v2), `0xADDR` (instruction/data address), `file+0xNN`
(byte offset into a data file). "Disasm" = `objdump -d` on `research/bin/tnp_z_extract/tnp.exe`.

### Headline claims

| # | Claim | Verdict | Decisive evidence |
|---|---|---|---|
| H1 | `.SEQ` is a self-contained, fully validated container; header version + four tables; arithmetic closes at EOF; no padding/slack | **U** | `tnp_decompiled.c:103284-103297`; full independent walk closes at 4212/7548/101676/123444 (see §2). One sub-claim in §2.1 is wrong (1.2). |
| H2 | Frame record is 24 B and every field is pinned by code | **U** | `+0x00..+0x16` each read at a fixed stride-0x18 offset: 103773, 103782, 103789, 103790, 103821, 103774. Sub-claim 4.3 partial. |
| H3 | Animations are singly-linked chains that partition all 3922 frames (0 orphans, 0 shared); 793 terminate, 206 loop, 3 self-loop | **U** | Independent traversal: 3922/3922 visited, 0 multi-reached, 0 orphans, 793 `next<1`, 206 cycles, 3 `next==self` (`[0,1582,3316]`). |
| H4 | Timing is absolute-deadline, per-frame, jittered; `deadline = duration*speed + now - rand()/32767*0.127`; catch-up; no interpolation | **P** | Deadline/catch-up/no-interp correct (103821-103824, 103830+, 121705-121721). **Jitter sign is wrong** (6.7). |
| H5 | Frame events are entity messages, not direct audio; type 1 and `sprtype`; script run by `PC_Interpret`; `.SEQ` index = audio id | **U** | `0x475d1f`/`0x475d67` enqueue only; `tnp_decompiled.c:79912-79917` copies fields + `PC_Interpret`; `SND_Register` at 0x476aa0 keys the sound table by the `.SEQ` index. Sub-claim 8.4 partial. |
| H6 | Four `SEQ_Set*`/`SEQ_PlaySounds` polyobj checks are log-only, they do not return | **U** | 103510-103516, 103540-103546, 103570-103576, 103697-103703: each logs then falls through. |
| H7 | Two independent frame cursors: entity `+0x08/+0x0c` via `FUN_00475c70`; render-object `+0x24` via `FUN_00475e60` | **U** | `0x475c70` (1 caller `0x402b80`), `0x475e60` (1 caller `0x416a70`), `0x475e60` reads `+0x24/+0x28/+0xac`; `VP_RenderActor` uses `param_1[9]` = `+0x24` (121705). |
| H8 | `FUN_00439c00` is `DR_PtrFromAnimIndex`, contradicting `RES_FindTraced` | **U** | Self-naming literal at 47807-47809; callers include `VP_Frame` `0x480a10`; 7 macro-inlined copies. Conflict already marked SUPERSEDED (15.1). |

### Sub-claims — §0/1/2 (container, globals)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 1.1 | Header: magic `.seq`, version 4, sound/sfd/frame/anim offsets+counts at `+0x08/0x0c/0x14/0x18/0x20/0x24/0x2c/0x30` | **U** | `xxd -l 52 ANIMS.SEQ`; loader 103284-103290. |
| 1.2 | Header stores **no** table sizes; `formats/seq.md` size fields are derived offset differences | **R** | `+0x10=4160`, `+0x1c=3336`, `+0x28=21768` are present and equal the table spans; the demo file's `+0x10=1523` is **not** any offset difference (`sndOff=52`, `sfdOff=2169`; 2169-52=2117). Decisive: demo `sndSize` proves a stored, non-derived field. This also regresses `formats/seq.md:41,44,47,183,192`, which correctly lists the three header fields (its retail-`sndSize` interpretation is the part that is wrong, not the existence of the fields). |
| 1.3 | Table walks close exactly: sound→4212, sfd→7548, frames→101676, anims→123444=EOF | **U** | Parser: 52+397 entries = 4212; 4212+464 = 7548; 7548+3922·24 = 101676; 101676+999 entries = 123444. |
| 1.4 | Sound entry = `name\0` + 3 param bytes, no extension | **U** | Loader advances `strlen+4` and reads `pcVar11[len+1..+3]` (103303-103319). |
| 1.5 | `.SFD` entry = `name\0` only | **U** | Loader advances `strlen+1` (103330-103343). |
| 1.6 | Frame record 24 B | **U** | Loader stride `0x18` (103378, 103396); driver `*0x18` (103765). |
| 1.7 | Animation entry = `name\0` + int32 startFrame, no alignment | **U** | Loader `puVar9+1` then `*puVar9` (103356-103362); 999 entries close at EOF. |
| 1.8 | Version mismatch logs and the load continues | **U** | 103287-103288: `if (*(int*)(blob+4) != 4) log(...)`, no return. |
| 1.9 | Sound table byte span is the full entry (name+NUL+params), not names-only | **P** | Retail true (`+0x10=4160=span`); **demo false** (`+0x10=1523=name-only`, span 2117). The field's meaning differs between shipped builds. |
| 1.10 | 3921 non-default `sfdNameIndex`; the single `-1` is frame 0 | **U** | Parser: one `sfd<0` at frame 0 (`-NIL-`). |
| 1.11 | All referenced `.SFD` in range and tile exactly after VPK decompression; zero out-of-range | **U** | 461 referenced indices parsed (26 raw + 435 VPK-compressed), 0 header failures, 0 tile mismatches (`8+w*h`), 0 out-of-range. "After decompression" is only needed for 435 of 461. |
| 1.12 | 650 `.SFD` files on disk; 461 of 464 names referenced | **U** | 650 files under `unpacked/TNP`; 463 unique names (`fx` duplicated at indices 13/358); 461 unique names referenced; unreferenced = `Growlers`, `Yup5`, `fx`(idx 358). |
| 1.13 | Globals `DAT_006c9cc0/e58c/e590/e594/e588/517fd0/bc64c/b5d8` as described | **U** | 103284-103297; 103299-103345; `0x4aed40` clock; 80274-80328 pool. |
| 1.14 | `DAT_006bc64c += DAT_006bc684` once per frame | **U** | 112184 and 112378 (the latter is `VP_Frame` `0x480a10`). |

### Sub-claims — §3 (loader)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 3.1 | `FUN_004754d0` = 709 B, 1 caller | **U** | `functions.csv`/`calls.txt`: 709 B, caller `0x4812e0`. |
| 3.2 | Sound pass builds `sounds\<name>.wav`, `RES_FindResource`, `SND_Register(idx,resid,p0,p1,p2,name)`; index = audio id | **U** | 103303-103322; `SND_Register` `0x476aa0` stores name/params/resid at `DAT_006c1aa0 + idx*0x48` and calls `DS_LoadSound(idx,…)`. |
| 3.3 | `.SFD` pass builds `sprites\<name>.sfd`, stores resid in `sfdHdr` | **U** | 103330-103343. |
| 3.4 | Animation pass stores `{name,startFrame}` in `animHdr` | **U** | 103346-103362. |
| 3.5 | Frame fixup: `+0x00` name-index→resid (`<0`→`default.sfd`), `+0x16` sprtype→`DAT_00517fd0[]` (`>=0xf`→0) | **U** | 103364-103390. |
| 3.6 | `MM_Free(sfdHdr)`; zero `sfdPrecache` | **U** | 103387; 103391-103400. |

### Sub-claims — §4 (frame record, flags)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 4.1 | Field offsets `+0x00/+0x04/+0x08/+0x0c/+0x10/+0x14/+0x16` | **U** | 103773-103790; 103821; `FUN_00475820` 103457-103460. |
| 4.2 | `sfdNameIndex == -1`→`default.sfd`; `soundIndex == -1`→silent | **U** | 103364-103369; `-1 < iVar4` test at 103781. (Loader uses `<0`, not just `-1`.) |
| 4.3 | `nextFrame == -1` ends the chain | **P** | True for `-1`, but **0 also terminates** (`if (iVar1 < 1) break`, 103789). Frame 0's `next==0`. |
| 4.4 | Flag bits 0…5 consumed, bit 6 (`0x40`) dead | **U** | 103790-103819 tests 1,8,2,0x10,4,0x20 only; no `0x40` test. |
| 4.5 | Bit→flag map (`0x01/0x04`→set `0x200`; `0x02`→set `0x400000`; `0x08/0x20`→clear `0x200`; `0x10`→clear `0x400000`) | **U** | 103790-103819. |
| 4.6 | Per-bit "Retail frames" counts (366/53/331/6/839) | **R** | These are **exact-value** counts, not bit-set counts. Correct bit-set: `0x02=470`, `0x04=116`, `0x10=416`, `0x20=0`, `0x40=1015`. `0x20` is never set at all; the "6" is the count of `flags==0x0046`. Exact-value histogram: `0x0000:2122 0x0002:366 0x0004:53 0x0006:32 0x0010:331 0x0014:3 0x0040:839 0x0042:66 0x0044:22 0x0046:6 0x0050:82`. |
| 4.7 | "Bit `0x40` is set on 839 frames (21 %)" | **R** | Bit-set `0x40` = 1015/3922 = **25.9 %**. 839 is the count of frames whose flags value is exactly `0x0040`. |

### Sub-claims — §5 (SFD binding, renderer hand-off)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 5.1 | `SEQ_ModelFromHandle` is the bridge, 12 callers | **U** | 103465; `functions.csv` callers=12. |
| 5.2 | `DR_PtrFromAnimIndex(blob,index)` = `blob + offsets[index]`, `blob[0]=count`; 17 callers | **U** | 47809-47822: `return param_3[param_4+1] + (int)param_3` (byte add, not pointer-scaled). Draft's `blob + blob[index+1]` is imprecise under C `int*` arithmetic. 17 callers confirmed. |
| 5.3 | `VP_RenderActor` consumes 4 shorts + pixel base; render flags from object `+0x28` | **U** | 121705-121721; flags at `param_1[10]` = `+0x28`. |
| 5.4 | Literal also at 7 inlined macro sites in `dr_draw.c` code | **U** | 8 total occurrences = 1 out-of-line + 7 `dr_draw.c` sites (47138…47763). |
| 5.5 | `sfdPrecache` gated by "cvar `DAT_006e8b44`" | **P** | `DAT_006e8b44` is the **`.vpc` precache-file open flag**: set when `%s\maps\%s.vpc` is opened for writing (21115-21120), and `FUN_0041bf80` appends the resolved resource name to that file (24937-24941). It is a real level/precache manifest pass, not a debug cvar. |

### Sub-claims — §6 (state machine, timing)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 6.1 | Entity fields `+0x00/+0x04/+0x0c/+0x130/+0x174/+0x60/+0x1ac/+0x1ae` | **U** | 103510-103535, 103821, 1369-1373, 80274-80328. |
| 6.2 | `entity+0x08` = "current frame index" (unqualified) | **P** | True only for the sprite/sequence arm. Settled model: `+0x08` is a **class-keyed union** (polyobj index vs sequence index) gated by `0x8000`. The draft re-introduces the single-meaning reading (§4 regression). |
| 6.3 | `SEQ_SetState` unconditional restart (frame+deadline set even if `s==state`) | **U** | 103530-103535: state save is inside `if (s!=state)`, but `frame=startFrame` and `deadline=…` are outside. |
| 6.4 | `SEQ_SetNextState` runs only if `s != state` (guard wraps whole body) | **U** | 103556-103565. |
| 6.5 | `SEQ_SetStateAtEquivFrame` offset walk + wrap-to-start; no deadline write | **U** | 103580-103608. |
| 6.6 | `SEQ_PlaySounds` enqueues only the first sound-bearing frame of the passed state | **U** | 103697-103725. |
| 6.7 | Jitter is a **negative** offset `[0,0.127)`; formula `… - rand()/32767*0.127` | **R** | Disasm `0x475983 fadds 0x6bc64c` → `0x47598b fmull 0x4e4e20` → `0x475991 fsubp` → `0x475993 fstps`. Constants: `0x4e4e18 = 3.051851e-5` (≈1/32767), `0x4e4e20 = -0.127`. `fsubp` computes `D - (rand·(1/32767)·(-0.127)) = D + [0,0.127)`. I executed the opcode (`0xDE 0xE9` on st1=2,st0=1 → 1.0) to confirm. **Jitter is positive; the two negatives cancel.** |
| 6.8 | Driver pseudocode order (sprtype→sound→next→flags→deadline→catch-up) | **U** | 103772-103828. |
| 6.9 | Driver called for **every** in-use, non-polyobj, `+0x130<5` entity after the queue | **P** | `0x402b80`: after `PC_RunEntityMessages`, `if ((char)uVar5 == 0) goto next` — a zero pump return skips the animation driver for that tick (1367-1368). It is not "every". |
| 6.10 | A **long** frame (e.g. the 4.0 s outlier) makes the loop run several iterations | **R** | Backwards. `deadline += duration`; a 4.0 s frame pushes the deadline 4 s ahead, so `now < deadline` returns after **one** iteration. Only short durations / a stalled tick cause catch-up. |
| 6.11 | `duration==0` does not advance the deadline; 19 such frames | **U** | 103821-103822; parser 19 zeros. |
| 6.12 | Terminal type 7 queued and deadline set to `-1.0` | **U** | 103826-103835. |
| 6.13 | No frame interpolation; one frame record per draw | **U** | 121705-121713 (one `SEQ_ModelFromHandle`); position blend `-1/6` is in `FUN_00493560` (123351, 123353). |
| 6.14 | `FUN_00475ed0` = `max(0,deadline-now) + Σ speed·duration` after current, stop on end/wrap | **U** | 103862-103878. Minor: loop stops on `next < 0` (`-1 < iVar1`), so a `next==0` link would be included, not treated as end; practical only for frame 0. |

### Sub-claims — §7 (events → pcode)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 7.1 | Queue 24 B `{type,f1,f2,f3,f4,next}`, slots 1…0x1FF; gated on bit31 and `+0x60≠0` | **U** | 80274-80328. Cap is 511 pending, not 512 (`iVar4<0x200` starting at 1). |
| 7.2 | Pump copies 5 fields to pcode globals + `_DAT_005154f9=entity+0x60`; `PC_Interpret` (or coroutine `+0x1b0`) | **U** | 79912-79917, 79922-79943. |
| 7.3 | Type 1 = sound (f1=sound index), 7 = finished (f1=state), `sprtype` = event; f2=frame offset | **U** | 0x475d67, 0x475e47, 0x475d1f; 103775-103788, 103827-103833. |
| 7.4 | Remap table `[0,72,73,74,75,76,77,78,8,9,10,11,12,13,14]` at file offset `0x116dd0` | **U** | Dumped exactly; loader index 103377. |
| 7.5 | Retail `sprtype` census 3716/130/36/13/12/11/2/1/1 (206 live) | **U** | Parser: identical. |
| 7.6 | Runtime set `{72,73,78,8,9,11,12,13}` | **U** | Remap applied to present authored values. |
| 7.7 | Types `72…78` are generated | **P** | Only `72,73,78` are reachable (authored 1,2,7). `74,75,76,77` (authored 3-6) never occur in retail data. Types `10,14` also never occur. |

### Sub-claims — §8 (sound boundary)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 8.1 | Load registers every sound; `.SEQ` index is the audio id | **U** | `SND_Register` 0x476aa0; table stride 0x48 keyed by index; `DS_LoadSound(param_1,…)`. |
| 8.2 | `SEQ_SoundIndexFromName` 4 callers, `__strcmpi`, `"Too Late!\n"` guard | **U** | 103885-103912. **Also returns 0 when not found** — indistinguishable from sound 0 (the draft does not warn). |
| 8.3 | `FUN_004766e0` 14 callers, 32-slot table, per-(entity,sound) dedup, reads render flags | **U** | 104268-104340; loop bound `0x6c9cd0`, stride 7 ints = 32 slots; `param_1*0xb0+0x28+DAT_005253cc`. |
| 8.4 | Net chain: sound prim → `FUN_004766e0` | **P** | The pcode `playSound`/`forceSound` prims (`0x451ea0`/`0x451ef0`) call `FUN_00478fd0`, which **broadcasts a net message** (`MSG_WS`, `FUN_00449190`), not `FUN_004766e0`. `FUN_004766e0` is reached from `CL_StartSound` `0x41aef0` (STARTSOUND handler) and actor helpers. The exact chain has an extra net-message hop (see §6). |

### Sub-claims — §9 (second cursor, render objects)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 9.1 | Render array stride `0xb0`; fields `+0x00..+0x08/+0x24/+0x28/+0x2c/+0x60/+0xac` | **U** | `0x486ac0` iterates `DAT_005253cc + 0xb0`; `0x475e60` uses `+0x24/+0x28/+0xac`; `VP_RenderActor` uses `+0x24/+0x28/+0x2c/+0x60`. |
| 9.2 | `FUN_00475e60` advances cursor, no events, no wrap; 1 caller `FUN_00416a70`; gate `0x2000000`, skip polyobj | **U** | 103830-103858; caller/gate at 20761-20762. Minor: `next==0` would jump to frame 0 before freezing (only frame 0 has a 0 link). |
| 9.3 | Array is `*DAT_005253cc` (pointer deref) | **P** | `DAT_005253cc` is the **array base** used as `DAT_005253cc + i*0xb0` (116454+); no dereference. |
| 9.4 | `FUN_00423580` same deadline/jitter formula; 3 callers | **U** | 30209-30218; callers 3. (No speed multiplier — struct lacks `+0x174`.) |

### Sub-claims — §10/11 (API, polyobj)

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 10.1 | Five prim→SEQ edges (`setAnim`→`SEQ_SetNextState`, `forceAnim`→`SEQ_SetState`, `setAnimMatch`, `playSoundsOnSeq`, `getAnimDuration`→`FUN_00475ed0`) | **U** | `calls.txt`: 0x452410→0x4759a0, 0x4523c0→0x475910, 0x45b940→0x475a30, 0x45dca0→0x475b60, 0x451d30→0x475ed0. |
| 10.2 | `FUN_004757d0` state-from-name, zero callers | **U** | `functions.csv` callers=0. |
| 11.1 | All four polyobj checks log but do not return | **U** | 103510-103516, 103540-103546, 103570-103576, 103697-103703. |
| 11.2 | Drivers enforce polyobj exclusion (tick skips `FUN_00475c70` on bit 15; `FUN_00475e60` returns) | **U** | 1369-1373; 103836-103838. |

### Sub-claims — §12 census, §14 confidence, §15 names

| # | Claim | Verdict | Evidence |
|---|---|---|---|
| 12.1 | Size/version/counts 123444/4/397/464/999/3922 | **U** | Parser. |
| 12.2 | 109 frames with sound, 92 distinct | **U** | Parser. |
| 12.3 | 792 `next==-1`, 1 `next==0`, 1 `sfd==-1` | **U** | Parser. |
| 12.4 | 33 distinct durations, 0.0…4.0, 19 zeros | **U** | Parser. |
| 12.5 | 999 distinct starts, 0 shared, 0 orphans, 793/206, 3 self-loop | **U** | Parser. |
| 12.6 | 206 frames with live `sprtype` | **U** | Parser. |
| 12.7 | 1800 frames with flags≠0 | **U** | Parser. |
| 12.8 | "(bit `0x40` on 839)" in census | **R** | 1015 bit-set; 839 exact-value. See 4.6/4.7. |
| 14.1 | `.SEQ` header/table layout grade **V** | **P** | Not V while `+0x10/+0x1c/+0x28` are omitted and their meaning is misstated (1.2/1.9). Frame/table bodies are V. |
| 14.2 | "Driver semantics, jitter, catch-up, no interpolation" grade **V** | **P** | Jitter sign refuted (6.7); long-frame claim refuted (6.10). |
| 14.3 | "Demo-vs-retail equivalence" marked untested (no `.SEQ` assets in the demo extract) | **R** | The demo ISO `research/artifacts/TNP_DEMO_I.ISO` contains `data32/tnp/Anims.seq` (81,095 B) and 341 loose raws. I parsed both (see §2). The claim is scoped to the wrong directory; the demo was testable and is structurally identical v4. |
| 15.1 | `RES_FindTraced` conflict is "flagged for the coordinator" / open | **P** | `renderer.csv:71` already has `SUPERSEDED_RES_FindTraced`; `DEDUP.md` reports 0 live duplicates. The conflict is already resolved; the draft re-opens it. |
| 15.2 | `FUN_0048bd30` "already named" `HUD_ComposeFrame` | **P** | Not applied in `functions.csv`; it is a **proposal** in `renderer.csv` only. Exclusion from animation is correct. |
| 15.3 | The five `SEQ_*` names are applied "from `names_loaders.csv`" | **P** | Only `00475850` is in `names_loaders.csv`; `SEQ_SetState`/`SetNextState`/`SetStateAtEquivFrame`/`PlaySounds` are string-anchored seeds. They are applied, so substance holds. |
| 15.4 | Exclusions: `00461700`/`00460eb0` are collision, `0043edb0` is a transform, `00467c20` is movement/collision | **P** | The `PH_CollisionFace - null face` literal is in `00461700`/`00460eb0` (88853/89020, 88467); `0043edb0` builds identity matrices and takes 8 `float*` args (53039+); `00467c20` calls `0043edb0` and `PC_QueueEntityMessage` (calls.txt) — movement/collision classification is plausible but not exhaustively re-derived. |

---

## 2. Independent `.SEQ`/`.SFD` re-derivation (Task 2)

I did **not** trust the draft's parser. I wrote `/tmp/kilo/seq_parse.py`, `/tmp/kilo/seq_generic.py`,
`/tmp/kilo/sfd_validate.py`, `/tmp/kilo/sfd_full.py`, `/tmp/kilo/rawlist.py`, `/tmp/kilo/demo_validate.py`
and reimplemented the loader semantics from `FUN_004754d0`.

### 2.1 Data sets used

| Set | Path | Result |
|---|---|---|
| Retail (primary) | `unpacked/TNP/ANIMS.SEQ`, 123,444 B; `unpacked/TNP/SPRITES/**/*.SFD` | all tables and all 461 referenced SFDs validated |
| Loose demo (secondary) | `research/artifacts/TNP_DEMO_I.ISO` → `data32/tnp/Anims.seq`, 81,095 B; 341 loose `data32/tnp/sprites/*.sfd` | parsed; same v4 schema |
| Demo "extract" dir | `research/bin/tnp_demo_extract/` | **contains only `tnp.exe` + `DEMO-README.txt`** — the draft is right about *this* directory, wrong that demo assets are unavailable |

**Trap hit (exactly the one warned about).** The retail `unpacked/TNP/` tree is **not** a fully decompressed
tree. 435 of the 461 referenced `.SFD` files are still **VPK sentinel-RLE payloads** (`[0]<8`, `[1]==1`,
`oSize` dword at `+2`, terminator `0x97`); only 26 parse as raw (e.g. `Flakjak`, `Color0`, `Items2`,
`Dbdball`, `Net1`, `Pulse`, `Shell`, `Smokeg`, `Tires`). A naive `{int32 count; …}` reader reports 435
"bad headers". Running `CCompressor_Decompress` (`0x46fcb0`, spec in `resource-layer.md` §6.1) on those
435 yields a 100 % clean parse. The demo `.SFD` files are **raw** and need no decompression.

### 2.2 Counts and failure modes

| Metric | Retail | Demo |
|---|---|---|
| `.SEQ` size / version | 123,444 / 4 | 81,095 / 4 |
| sounds / sfd names / anims / frames | 397 / 464 / 999 / 3922 | 198 / 291 / 715 / 2541 |
| header size fields `+0x10/+0x1c/+0x28` | 4160 / 3336 / 21768 (= spans) | **1523** / 2180 / 15762 (1523 = names-only, span 2117) |
| table walk closes | sound→4212, sfd→7548, frames→101676, anims→123444 | 2169 / 4349 / 65333 / 81095 |
| referenced `.SFD` indices | 461 | 289 |
| `.SFD` parsed OK | 461 (26 raw + 435 decompressed) | 269 (all raw) |
| `.SFD` failed | **0** | 0 (20 names absent from demo content) |
| exact failure mode | none after decompression; 435 fail raw | none |
| tile mismatches (`8+w·h` per frame, last→EOF) | **0** | **0** |
| out-of-range `(sfd,frame)` refs | **0** | **0** |
| chain partition | 3922/3922, 0 shared, 0 orphan | 2541/2541, 0 shared, 0 orphan |

Demo header values confirm the format is version-stable, and they **disprove** draft claim 1.2:
demo `sndSize=1523` cannot be produced by any offset subtraction. Demo `sfdSize`/`animSize` *do* equal
their spans, as in retail; only `sndSize` changes meaning between builds (name-pool in demo, full span in
retail). A writer must reproduce the value expected by the authoring tool for the version it targets;
a reader should use `offsets+counts` and treat the size fields as advisory.

### 2.3 Frame census (independent)

```
frames 3922
sfd==-1 1 (frame 0)
sound>=0 109 (92 distinct)
next==-1 792; next==0 1 (frame 0); next out of range 0
sprtype!=0 206; dist {0:3716, 9:130, 11:36, 13:13, 8:12, 12:11, 7:2, 1:1, 2:1}
flags!=0 1800
bitset 0x01:0 0x02:470 0x04:116 0x08:0 0x10:416 0x20:0 0x40:1015
duration values 33; zeros 19; max 4.0
anims 999; distinct starts 999; multi-reached 0; orphans 0
terminating 793; looping 206 (all cycle back to their start); next==self 3 at [0,1582,3316]
```
Frame 0: `{sfd=-1, frame=0, sound=-1, next=0, dur=0, flags=0, sprtype=0}`, animation name `-NIL-`.

---

## 3. Regression check against settled findings (Task 3)

| Settled finding | Draft status | Verdict |
|---|---|---|
| Real frame loop is `VP_Frame` at `0x480a10` | Draft never names `VP_Frame`. It calls `FUN_00402b80` "the entity tick" (true) and `FUN_00486ac0` the render pass (true). `calls.txt` confirms `0x480a10 → 0x402b80` and `0x480a10 → 0x439c00`. | **No contradiction; omission only.** |
| x87 24-bit/chop bracket BSP→overlay, restored after | Not mentioned; animation timing is 32-bit float math. | **No contradiction.** |
| Lightmap size ≠ texture/16; `face+0x3a/+0x3c` | Not mentioned. | **No contradiction.** |
| Texture scroll deterministic `((int)(W*face[0x40])+64000)%W` | Not mentioned. | **No contradiction.** |
| Sprite tint index `actor+0x2d`, not `rface_t+0x2d`; pinned slots 3/4/8/9 | Not mentioned. Draft's render-object field table omits `+0x2d`; it does **not** claim `rface_t+0x2d`. | **No contradiction; omission.** |
| `DAT_006b7e50 = transtbl.lmp`; colormap ramp `DAT_006b8460` | Not mentioned. | **No contradiction.** |
| Colormap row law `(0xff-light)>>2<<8` at exactly two sites; row 0 is a remap | Not mentioned. | **No contradiction.** |
| `0x43e510 = __ftol`, `0x4aed40 = rand` (0x343fd/0x269ec3) | Draft correctly calls `0x4aed40` MSVC `rand` (150964-150971 confirms). Never claims `0x43e510` is engine. | **Consistent.** |
| **Entity/actor: `+0x08` is a class-keyed union gated by `0x8000`** | Draft §6.1 lists `entity+0x08` as "current frame index" with no union/qualifier. | **CONTRADICTION (regression).** See correction C1. |
| `.TEX` mips raw after VPK; `value|0x80` codec is VBM `face+0x54`, not texture mips | Not mentioned. | **No contradiction.** |

**Cross-note inconsistency (not a draft regression, but must be reconciled).** Two prior notes claim
`SEQ_SetNextState` *rejects* `0x8000` entities — `analysis/actor-entity.md` lines 121/135-138 and
`verification/scripting-entity-audit.md` lines 146/197 ("explicitly rejects `0x8000` entities"). The code
does not: `0x475929 je` skips the log and `0x47593d` continues straight into the state compare at
`0x475944`; there is no return on bit 15. The draft's §11 is therefore the correct reading, and the prior
verification's "rejects" wording is wrong (it conflated "logs Invalid on polyobj" with "refuses"). Note
that the prior note's *union* finding is still right and independent: polyobj writers put the polyobj index
at `+0x08`, sequence writers put a frame index there. The draft's error is that §6.1 drops the union
qualifier; the prior notes' error is the "rejects" claim. Both need one edit.

---

## 4. Name-CSV audit (Task 4)

Legend: size/callers from `functions.csv`/`calls.txt`; "body" = does the described behaviour exist at the
cited offsets. `V` is earned only with a uniquely identifying anchor (self-naming string / exact source).

| # | Addr | Name | Conf | Size | Callers | Body matches | Grade earned? | Collision |
|---|---|---|---|---|---|---|---|---|
| 1 | `004754d0` | `SEQ_Load` | V | 709 ✓ | 1 ✓ | ✓ | **Yes (with caveat)** — `anims.seq` + `"MisMatched Sequence file versions!"` + 4 alloc tags occur **only** here (103285-103288); no string literally says `SEQ_Load`, so the name is role-derived, but it is unique and not dispatcher-owned. | none |
| 2 | `00439c00` | `DR_PtrFromAnimIndex` | V | 74 ✓ | 17 ✓ | ✓ | **Yes** — self-naming literal 47807-47809; 7 other occurrences are the same macro's inlined body, which identifies (not dilutes) the name. | `renderer.csv:71` `SUPERSEDED_RES_FindTraced` (already settled; no live dup) |
| 3 | `00475c70` | `SEQ_AdvanceAnimation` | G | 492 ✓ | 1 ✓ | ✓ | **Yes (G)** — no string; body fully pins it. Comment misses the pump-return skip (6.9). | none |
| 4 | `00475e60` | `SEQ_AdvanceModelHandle` | G | 102 ✓ | 1 ✓ | ✓ | **Yes (G)**. | none |
| 5 | `00475820` | `SEQ_FrameResources` | G | 42 ✓ | 10 ✓ | ✓ | **Yes (G)**. | none |
| 6 | `00475ab0` | `SEQ_StartFrameFromState` | G | 15 ✓ | 8 ✓ | ✓ | **Yes (G)**. | none |
| 7 | `00475ac0` | `SEQ_FrameDuration` | G | 18 ✓ | 4 ✓ | ✓ | **Yes (G)**. | none |
| 8 | `00475ae0` | `SEQ_NextFrame` | G | 24 ✓ | 4 ✓ | ✓ | **Yes (G)** — returns `next` when `>=0` (so `0` returns `0`), else the input. | none |
| 9 | `00475b00` | `SEQ_FrameInChain` | G | 84 ✓ | 4 ✓ | **Partial** | **G still ok**, but the comment is wrong: a self-loop at A returns **0**, and reaching the end `-1` mid-walk returns **1** (103663-103681). | none |
| 10 | `00475ed0` | `SEQ_RemainingAnimTime` | G | 86 ✓ | 1 ✓ | ✓ | **Yes (G)** — stops at `next < 0`, not `< 1`. | none |
| 11 | `00475f30` | `SEQ_SoundIndexFromName` | G | 96 ✓ | 4 ✓ | ✓ | **Yes (G)** — also **returns 0 both for "not found" and sound 0**, which the row does not state. | none |
| 12 | `004757d0` | `SEQ_StateFromName` | G | 71 ✓ | 0 ✓ | ✓ | **Yes (G)** — dead code claim correct. | none |
| 13 | `004757a0` | `SEQ_ClearPrecacheMarks` | G | 39 ✓ | 1 ✓ | ✓ | **Yes (G)**. | none |
| 14 | `00475c00` | `SEQ_SetFrameFlagBits` | G | 101 ✓ | 0 ✓ | ✓ | **Yes (G)**. | none |
| 15 | `00423580` | `SEQ_InitModelHandleDeadline` | G | 78 ✓ | 3 ✓ | ✓ | **Yes (G)** — formula text double-negates (correct result) but writes `2^-15` for `1/32767`. | none |
| 16 | `00459ba0` | `PC_QueueEntityMessage` | G | 193 ✓ | 18 ✓ | ✓ | **Yes (G)** — cap is 511 pending, not 512. | none |
| 17 | `00459510` | `PC_RunEntityMessages` | G | 1014 ✓ | 1 ✓ | ✓ | **Yes (G)**. | none |
| 18 | `00402b80` | `Actor_TickEntities` | G | 902 ✓ | 1 ✓ | **Partial** | **G ok**, but "Shared with the actor subsystem (`names/actor.csv`)" is **false**: `00402b80` has no `actor.csv` row. Polyobjs also skip the collider recompute. | none |

**Collisions:** the only cross-file address is `00439c00`; `renderer.csv` already carries
`SUPERSEDED_RES_FindTraced`, and `DEDUP.md` states "0 addresses carry more than one live name". No row
needs a new ruling. `SUPERSEDED_Actor_PrimSetAnim`/`PrimForceAnim` exist in `actor.csv` and are correctly
superseded by `scripting.csv` `PC_Prim_setAnim`/`PC_Prim_forceAnim` (not animation rows).

**V-grade flags:** neither V row is family-shared or dispatcher-owned. `SEQ_Load`'s anchors are unique;
`DR_PtrFromAnimIndex`'s literal is macro-family-shared but that is the canonical macro name.

---

## 5. Frame → sound boundary (Task 5)

Animation code **never calls the mixer**. The exact sites:

| Site | Instruction | What it does |
|---|---|---|
| `0x475d67` | `call 0x459ba0` after `push 0x1` | `SEQ_AdvanceAnimation`: enqueue `type=1`, `f1=frame[+0x08]` (sound index), `f2=entityFrame-startFrame` |
| `0x475d1f` | `call 0x459ba0` | `SEQ_AdvanceAnimation`: enqueue `type=frame[+0x16]` (`sprtype`), `f1=state`, `f2=frame offset` |
| `0x475e47` | `call 0x459ba0` after `push 0x7` | `SEQ_AdvanceAnimation`: enqueue `type=7` (finished) |
| `0x475bec` | `call 0x459ba0` after `push 0x1` | `SEQ_PlaySounds`: enqueue `type=1` for the first sound-bearing frame |

Then:
1. `FUN_00459510` (`0x459510`, called from `FUN_00402b80` at 1367) pops the record; `79912-79916` copies
   `type,f1,f2,f3,f4` into `_DAT_006d494c/9cc/98c/a4c`, `DAT_006d4a0c`; `_DAT_005154f9=entity+0x60`;
   `79922-79943` runs `PC_Interpret` (or the `entity+0x1b0` coroutine).
2. The entity's object script handles `type 1` and calls a sound prim. The **pcode** prims are
   `playSound` `0x451ea0`, `forceSound` `0x451ef0`, `playSoundPlayer` `0x451f50`; they call
   `FUN_00478fd0`/`FUN_004790d0`, which build a **network sound message** (`MSG_WS` into `0x6da450`,
   `FUN_00449190` fan-out) — they do **not** call `FUN_004766e0` directly.
3. `FUN_004766e0` (`0x4766e0`) is the DirectSound entry: called from `CL_StartSound` `0x41aef0`
   (STARTSOUND handler, `netcode.csv`) and 13 actor helpers; it dedups `(renderObjIndex,soundId)`,
   caps duplicate instances at 3 (or 5 when render flag `0x4000000`), and calls `DS_Play`.

**Consistency with the draft:** the draft's headline ("frame events are entity messages, not direct audio
calls") and its `frame+0x08 → type 1 → script → sound prim → FUN_004766e0` net chain are **consistent at
the level of "no direct mixer call"**. The one refinement the audio note needs: there is an intermediate
**net-message broadcast/receive hop** between `playSound` and `FUN_004766e0` even in single-player, so the
audio note should not model `playSound → FUN_004766e0` as adjacent calls.

---

## 6. Requested corrections (ranked by port breakage)

1. **`+0x08` is a class-keyed union, not a plain "frame index".** `analysis/animation.md` §6.1 and
   headline 7 must say "sequence arm of the `+0x08` union (polyobj arm holds the polyobj index; gated by
   `0x8000`)". A port that stores a frame index unconditionally will clobber polyobj indices and vice
   versa. This is the only direct contradiction of a settled finding (regression).
2. **Jitter is positive, not negative.** Replace `… - rand()/32767*0.127` with
   `… + rand()/32767*0.127` in §0.4, §6.2 and the §14 grade. Evidence: `0x475991 fsubp` subtracts a
   negative product (`0x4e4e20 = -0.127`). A negative implementation shifts every state start up to
   0.127 s early and breaks frame-accurate replay/desync comparison. The CSV row for `00423580` already
   double-negates; the prose contradicts it.
3. **The header DOES store table sizes at `+0x10`, `+0x1c`, `+0x28`.** Delete the "no size fields /
   derived" sentence and add the three fields to the §2.1 table; this also un-regresses `formats/seq.md`
   (lines 41/44/47/183/192), which already had them. Retail: 4160/3336/21768 (= spans). Demo:
   1523 (**name-only**)/2180/15762. A writer that leaves them zero or writes a derived value will desync
   a SeqMan-compatible tool; a reader must not assume `sndSize` == span. This invalidates the §14
   "header layout = V" grade.
4. **Per-bit frame-flag census is wrong (exact-value vs bit-set).** Correct to `0x02=470`, `0x04=116`,
   `0x10=416`, `0x20=0`, `0x40=1015`; `0x40` is 25.9 %, not 21 %. The §4.1 table currently makes
   `0x20` "set on 6 frames" although it is never set. Bit→effect mapping in the same table is correct.
5. **"A long frame makes the loop run several iterations" is backwards.** A 4.0 s duration pushes the
   deadline ahead and returns after one iteration; only short durations or a stalled tick catch up.
   Fix §6.3 before someone uses it to justify multi-step playback.
6. **The demo `.SEQ` exists and must be used.** `research/artifacts/TNP_DEMO_I.ISO` contains
   `data32/tnp/Anims.seq` (81,095 B) and 341 loose `.sfd`. Update §14 "Demo-vs-retail untested" to the
   measured result: same v4 schema, 198/291/715/2541, same 24-byte frame record, **`sndSize` semantics
   differ** (name-only in demo, full span in retail), 20 demo SFDs referenced but not shipped (content cut).
7. **`SEQ_SoundIndexFromName` returns 0 both for "not found" and sound 0.** A port that treats 0 as
   "not found" will play the wrong sound; that feature must be called out (row 11 / §8).
8. **`SEQ_FrameInChain` semantics.** A self-loop at A returns **0**, and reaching `-1` mid-walk returns
   **1**. The CSV description ("self-loop as membership") is inverted. Fix the row before it is applied as
   a behavioural reference.
9. **`sfdPrecache`/`DAT_006e8b44` is a real precache-manifest pass, not a debug cvar.** It opens
   `%s\maps\%s.vpc` for writing and appends resolved resource names (21115-21120, 24937-24941). Update §5
   and answer open question 4.
10. **The `RES_FindTraced` conflict is already settled.** `renderer.csv:71` has
    `SUPERSEDED_RES_FindTraced` and `DEDUP.md` says 0 live duplicates; §0.8/§15.1 should not present it as
    an open coordinator action.
11. **"Every in-use, non-polyobj, `+0x130<5` entity" is not quite true.** `FUN_00402b80` skips the
    animation driver when `PC_RunEntityMessages` returns low-byte 0 (1367-1368). Add that gate.
12. **`72…78` overstatement.** Only `72,73,78` are reachable from retail authored `sprtype` values
    (1,2,7); `74-77` and `10,14` never occur. Change "8…14, 72…78" to the actually-generated set.
13. **`*DAT_005253cc` is wrong.** `DAT_005253cc` is the array base (`DAT_005253cc + i*0xb0`), not a
    pointer to dereference. Fix §9 and the CSV row 4 comment.
14. **`Actor_TickEntities` is not "shared with `actor.csv`".** There is no `00402b80` row in
    `actor.csv`. Also note polyobjs skip the collider recompute entirely.
15. **Minor:** the draft cites `tnp_snapshot_v1` (bodies identical to v2, but cite v2);
    the `SEQ_Load` V grade is role-derived rather than name-derived (still unique);
    `names_loaders.csv` only supplies `SEQ_ModelFromHandle`, not the four `SEQ_Set*`/`PlaySounds` names.
