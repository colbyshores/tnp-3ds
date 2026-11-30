# Subsystem inventory — tnp.exe (Phase 2 §2.2 assignment)

**Target:** canonical retail `tnp.exe` (`1b67aba5…af92b`, ImageBase `0x400000`, EP `0x4B0920`).
**Input:** read-only snapshot `~/tools/ws/tnp_snapshot_v1/decomp/` (`functions.csv` 4012 fns,
`calls.txt` 9177 edges, `strings.txt`, `imports.txt`, `tnp_decompiled.c`). No workspace mutation.
**Date:** 2026-11-30. **Evidence standard:** PROJECT-SPEC §0.4.
**Purpose:** defensible assignment of every function to one of the twelve §2.2 subsystems plus
**CRT/library** and **unclassified** buckets; feeds the Phase 2 exit criterion "≥ 50 % named".

Confidence: the *method* is confirmed (deterministic, reproducible from the snapshot). Each
individual subsystem *label* is **probable** — it is a call-graph/string coupling inference, not a
per-function read. Anchors themselves are **confirmed** (they carry their own log strings / format
evidence per `module-map.md`, `audio-subsystem.md`, `loader-validation.md`).

---

## 1. Method

Three evidence sources seed a set of subsystem "owners"; a multi-source BFS then grows each
subsystem's territory over the call graph; collisions are resolved deterministically.

### 1.1 Seed sources (priority high → low)

1. **Explicit anchors** (`PROJECT-SPEC` §2.2 / this brief). Resolved by raw address, by
   already-applied name, **or** by the address embedded in a `FUN_<addr>` token (several anchors —
   `FUN_00438f10`=DR_DrawFont, `FUN_0046f6f0`=RES_FindResource, `FUN_00491000`=VP_RenderSpriteQuad,
   `FUN_00475850`=SEQ_ModelFromHandle, `FUN_00455a40`=PC_Interpret … — are already renamed, so the
   `FUN_` form must be resolved by its hex suffix or the anchor is silently lost).
2. **Engine-prefixed names** already in `functions.csv` (`MM_`, `MSG_`, `SEQ_`, `VP_`, `DR_`, `DISK_`,
   `RES_`, `VPK_`, `CON_`, `KV_`, `SC_`, `PC_`, `DS_`, `MID_`, `CD_`, `SND_`, `CAM_`, `P_`, `VID_`,
   `CCompressor_`). `VP_` is ambiguous (renderer vs textures vs geometry) and is resolved by a
   curated name table, falling back to nearest-`VP_`-anchor **address** (`0x4907a0` rend /
   `0x4a0570` tex / `0x493f00` map). `PC_Interpret`/`PC_LoadObject` → Scripting (8); other `PC_` →
   Console/parsers (11) per the brief's grouping.
3. **String evidence** — the ~129 embedded `Name:` log strings. `tnp_decompiled.c` is parsed into
   per-function bodies (Ghidra emits string literals inline, e.g. `FUN_0047f210("MSG_WA: Buffer
   Overflow\n")`); the leading identifier of each `"Foo_bar: …"` literal is resolved to a subsystem
   with the same prefix/curated table and seeds the *containing* function.
4. **Import xref** — `imports.txt` call-site addresses are mapped to their containing function
   (interval `[addr, addr+size)`). WINMM `midi*`/`mci*`/`aux*` + `DSOUND!DirectSoundCreate` → Audio;
   `DDRAW`/`GDI32` → Renderer; every `WSOCK32`/`DPLAYX` ordinal stub → Netcode. (`timeGetTime`,
   `joy*`, `DINPUT`, generic `KERNEL32`/`USER32` deliberately excluded — not subsystem-specific.)

### 1.2 CRT / library bucket (identified first, excluded from BFS)

Identified by **signature + linker layout**, not address guessing:
- **Named CRT/STL/OS** — Ghidra's FLIRT names (`std__*`, `__basi*`/`__num*`/`__mone*`/`__ctyp*`/…,
  mangled `??*`, C-runtime `strlen`/`_stricmp`/`acos`/`__ftol`/`setjmp`/`_memset`/…, `AVI*`/`IC*`/
  `Direct*Create`, `Ordinal_*`, 5-byte `thunk_*`), plus their **forward call-closure** (unnamed CRT
  helpers they call).
- **CRT prologue** `addr < 0x414000` and **CRT/STL epilogue** `addr ≥ 0x4aa000`. Evidence: the engine
  module is contiguous — the first and last engine-prefixed names are `CAM_Init` `0x414e90` and
  `MID_PlayFile` `0x4a98f0`, and every `module-map.md` source range falls inside; the CRT entry
  `main`/`mainCRTStartup` sits at `0x4b0920`; CRT names are dense at `0x4c0000–0x4d0000`; and
  `rtti-classes.md` establishes all 57 C++ classes are CRT/STL (the engine is C), so C++/template
  code in the tail is library. The `0x4e0000` block (604 fns, median size 8, 589 with no callers) is
  the STL template tail.

### 1.3 Shared logging helpers (pre-bucketed, excluded from BFS)

`FUN_0047f190` (assert-with-file/line, 123 callers), `FUN_0047f210` (printf-style logger, 119),
`FUN_00439c00` (assert helper, 17). Called across every subsystem; left in BFS they are grabbed by
whichever subsystem reaches them first (netcode, via `MSG_*`).

### 1.4 BFS + collision rule

- **Graph:** `calls.txt` edges treated as **undirected coupling** (a function belongs to the
  subsystem whose anchor is topologically nearest, counting call hops in either direction).
- **Multi-source BFS**, seeded with all subsystem seeds at distance 0, queue ordered by
  (§2.2 subsystem number, then seed address). **First visit wins ⇒ nearest anchor wins.**
- **Tie-break (recorded):** equal distance ⇒ **lower §2.2 subsystem number** wins (1 < 2 < … < 12);
  equal subsystem ⇒ lower seed address. Explicit anchors are immutable (distance 0, never overwritten).
- **Hub guard (the one refinement):** a function with **in-degree ≥ 20 or out-degree ≥ 30** is a
  shared dispatcher/utility. It neither *transmits* nor *receives* subsystem identity (unless it is
  itself an anchor). Without this, a top-level consumer (`VP_RenderActor` forward-reaches 473 fns;
  the 16 KB frame loop `FUN_004878f0` calls `SEQ_ModelFromHandle`) floods the graph and mislabels
  orchestration code. Hubs fall to *unclassified* and are surfaced in §5.
- **Direction note (sensitivity):** forward-only (callee) BFS is the stricter "owns what it calls"
  reading of §2.1.2 but starves producer-anchored subsystems (Textures 9, Animation 8, Actor 12) and
  leaves 375 hot-path functions unattributed; undirected gives the balanced result reported here.
  Both were run; undirected is reported as primary, forward-only as the conservative bound.

---

## 2. Coverage

Total **4012** functions, **864 150** code bytes. Engine universe (non-library) = **1819**.

| # | Subsystem | fns | % of 4012 | % of engine | bytes | % bytes |
|--:|---|--:|--:|--:|--:|--:|
| 1 | Resource / VPK | 98 | 2.4 % | 5.4 % | 29 697 | 3.4 % |
| 2 | Zone allocator | 24 | 0.6 % | 1.3 % | 4 396 | 0.5 % |
| 3 | Map / geometry | 161 | 4.0 % | 8.9 % | 65 453 | 7.6 % |
| 4 | Software renderer | 313 | 7.8 % | 17.2 % | 128 288 | 14.8 % |
| 5 | Textures / colour | 28 | 0.7 % | 1.5 % | 11 278 | 1.3 % |
| 6 | Animation | 88 | 2.2 % | 4.8 % | 39 296 | 4.5 % |
| 7 | Actor / entity | 73 | 1.8 % | 4.0 % | 22 788 | 2.6 % |
| 8 | Scripting VM | 35 | 0.9 % | 1.9 % | 31 170 | 3.6 % |
| 9 | Netcode | 129 | 3.2 % | 7.1 % | 35 177 | 4.1 % |
| 10 | Audio | 87 | 2.2 % | 4.8 % | 25 902 | 3.0 % |
| 11 | Console / config | 57 | 1.4 % | 3.1 % | 13 577 | 1.6 % |
| 12 | Menu / UI | 23 | 0.6 % | 1.3 % | 9 099 | 1.1 % |
| — | **subsystem total** | **1116** | **27.8 %** | **61.4 %** | **416 121** | **48.2 %** |
| — | CRT / library | 2193 | 54.7 % | — | 291 094 | 33.7 % |
| — | shared logging | 3 | 0.1 % | — | 363 | 0.04 % |
| — | **unclassified** | **701** | **17.5 %** | **38.5 %** | **156 742** | **18.1 %** |
| — | **attributed (subsys+lib+log)** | **3312** | **82.6 %** | — | — | — |

**Reading for the exit criterion.** Of the 1819 non-library functions, **61.4 %** are attributed to a
subsystem by call-graph/string/import evidence alone — already above the ≥ 50 % bar before any
per-function decompilation. The CRT/library block is **2193 fns / 33.7 % of code** and is excluded
from the naming target as intended. The remaining **701 unclassified** (18.1 % of bytes) are the real
naming backlog; §6 breaks them down.

**Snapshot drift note.** This report is anchored on the **4012-function** snapshot state that the
brief and `PHASE2-TRACKER.md` baseline specify. During the session the single-writer refreshed the
snapshot to **4104 functions / 878 759 B** (a `reexport` added ~92 functions). Re-running the
identical pipeline on the refreshed snapshot reproduces the same conclusion — attributed **81.2 %**,
engine-attributed **59.2 %**, hot path **1107** reachable with **81** unexplained (92.7 % explained);
per-subsystem counts shift by < 5 % (e.g. renderer 278, animation 111, textures 36). The method and
every conclusion are stable across the drift; only the absolute function universe moved.

---

## 3. Per-subsystem work queues

Top functions by **size** (decompile cost) and by **caller count** (blast radius / Tier-1). Addresses
module-relative.

### 1. Resource / VPK (98 fns, 29 697 B)
- size: `FUN_00483c10`(2156), `FUN_004730a0`(1479), `FUN_00440ba0`(1341), `FUN_00472c30`(1133), `FUN_00473670`(1028)
- callers: `RES_GetData@0x46fd50`(37), `RES_FindResource@0x46f6f0`(21), `FUN_0042ef50`(15), `FUN_00476d30`(9), `RES_LoadResource@0x46fa80`(8), `VPK_LookupFile@0x470370`(8)

### 2. Zone allocator (24 fns, 4 396 B)
- size: `FUN_004727c0`(704), `FUN_00440760`(460), `MM_TagMallocCore@0x440360`(321), `FUN_00440930`(295), `MM_DumpHeap@0x440620`(293)
- callers: `MM_Free@0x440080`(65), `MM_Malloc@0x440220`(50), `FUN_004702c0`(9), `FUN_0043fec0`(7), `MM_TagMalloc@0x4402d0`(6), `MM_ChangeTag@0x440b50`(6)

### 3. Map / geometry (161 fns, 65 453 B)
- size: `ParseVBMFile@0x493f00`(11 172), `FUN_00429340`(5402), `FUN_00465f40`(3250), `InitializePolyobjData@0x498200`(3067), `FUN_004856b0`(1251)
- callers: `FUN_004490f0`(18), `FUN_0044de00`(16), `FUN_00474e90`(13), `FUN_0046dab0`(10), `FUN_0046db10`(10)

### 4. Software renderer (313 fns, 128 288 B)
- size: `FUN_0041dad0`(3831), `FUN_00441220`(3460), `FUN_0048e520`(3361), `VP_RenderSpriteQuad@0x491000`(2522), `FUN_0048db90`(2439)
- callers: `DR_DrawFont@0x438f10`(37), `FUN_00434a10`(19), `FUN_00434140`(19), `FUN_00438d10`(18), `FUN_0044d280`(18), `FUN_00430370`(16)

### 5. Textures / colour (28 fns, 11 278 B)
- size: `FUN_00478390`(1700), `FUN_00486b90`(1213), `MungeTexture@0x4a05e0`(1076), `FUN_004a0d50`(914), `FUN_00490160`(896), `VP_BuildTextureCache@0x493b80`(885)
- callers: `FUN_00459e20`(8), `FUN_004a10f0`(4), `FUN_004a4310`(4), `FUN_0047f320`(3), `VP_BuildTextureCache@0x493b80`(2)

### 6. Animation (88 fns, 39 296 B)
- size: `FUN_00467c20`(5578), `FUN_00461700`(4255), `FUN_0048bd30`(3226), `FUN_0043edb0`(1541), `FUN_00460eb0`(1026)
- callers: `FUN_004627a0`(18), `FUN_00459ba0`(17), `SEQ_ModelFromHandle@0x475850`(12), `FUN_00475820`(10), `FUN_00475ab0`(8)

### 7. Actor / entity (73 fns, 22 788 B)
- size: `FUN_00464420`(2892), `FUN_00462920`(2003), `FUN_0043f3c0`(1430), `FUN_00447760`(1429), `FUN_0046ec20`(1160)
- callers: `FUN_004798e0`(15), `FUN_004487e0`(11), `FUN_0046d150`(10), `FUN_00484b60`(9), `FUN_004778a0`(8)

### 8. Scripting VM (35 fns, 31 170 B)
- size: `PC_Interpret@0x455a40`(13 293), `FUN_00450e20`(3784), `FUN_00447120`(1596), `FUN_0045b340`(1533), `FUN_00480300`(1409), `PC_LoadObject@0x4546c0`(1179)
- callers: `FUN_0042fbb0`(12), `FUN_0042fc70`(10), `PushScript@0x474bf0`(8), `PC_Interpret@0x455a40`(6)

### 9. Netcode (129 fns, 35 177 B)
- size: `FUN_0043c8d0`(3147), `FUN_0047abb0`(1977), `FUN_0041b8d0`(1699), `FUN_0047b850`(1396), `FUN_00455380`(1220)
- callers: `MSG_WL@0x42b870`(32), `MSG_WSTR@0x42b8f0`(27), `FUN_0044dc30`(19), `FUN_00449140`(15), `MSG_RL@0x42bdc0`(14)

### 10. Audio (87 fns, 25 902 B)
- size: `FUN_0041c1e0`(1621), `DS_LoadSound@0x4a67a0`(1462), `FUN_004a25d0`(1312), `FUN_0047de60`(1208), `MID_PlayFile@0x4a98f0`(1200), `CD_Play@0x4a1ef0`(1163)
- callers: `FUN_004766e0`(14), `FUN_0044d4f0`(12), `FUN_0042f9d0`(10), `FUN_0042c260`(9), `FUN_0044cba0`(9)

### 11. Console / config (57 fns, 13 577 B)
- size: `FUN_0043b880`(1963), `CON_Init@0x42c360`(1604), `FUN_00447d70`(897), `FUN_0047d4e0`(623), `FUN_0041bfb0`(549)
- callers: `CON_StuffCmd@0x42ed10`(43), `CON_ClampVariable@0x42fdb0`(16), `FUN_00497130`(12), `FUN_0044d4a0`(8), `FUN_0044d4b0`(8)

### 12. Menu / UI (23 fns, 9 099 B)
- size: `FUN_004423a0`(1783, mnu_man region), `FUN_0047ed90`(889), `FUN_00445510`(701), `FUN_00442cb0`(697), `FUN_00444ad0`(614)
- callers: `FUN_00437f70`(9), `FUN_0044df10`(7), `FUN_0042fb60`(6), `FUN_0043e4c0`(4), `FUN_00433f80`(3)

---

## 4. Hot-path reachability (WinMain `FUN_0047f7a0`)

Forward BFS over callees from `WinMain` reaches **1107** functions (27.6 % of the binary). Bucketed:

| bucket | fns | | bucket | fns |
|---|--:|---|---|--:|
| CRT / library | 410 | | Actor / entity | 30 |
| Software renderer | 170 | | Console / config | 29 |
| Map / geometry | 96 | | Scripting VM | 23 |
| Netcode | 94 | | Textures / colour | 18 |
| **unclassified** | **78** | | Zone allocator | 13 |
| Audio | 55 | | Menu / UI | 7 |
| Resource / VPK | 50 | | shared logging | 2 |
| Animation | 32 | | | |

**1029 / 1107 = 93.0 % of the hot path is attributed**; **78 hot-path functions remain unexplained**
and are the concrete target for the "no unexplained function on a hot path" exit criterion. The
largest are top-level dispatchers the hub guard deliberately leaves unattributed:

`FUN_004878f0`(15 973, in 23 — the frame/render loop), `FUN_00419f80`(3295, out 51),
`FUN_0047a0c0`(2794, out 30), `FUN_0047c510`(2366, out 46), `FUN_0042e570`(1867),
`FUN_00480a10`(1260, out 43), `FUN_00479c20`(1171), `FUN_00416fa0`(1068), `FUN_004142b0`(830),
`FUN_004812e0`(767). These need manual attribution (they are the main loop / tick / init dispatchers),
not more call-graph propagation.

---

## 5. Shared infrastructure (called by ≥ 3 subsystems)

**124 functions** are called by three or more distinct subsystems — genuine cross-cutting code that
should get its own bucket rather than a subsystem label. By category:

| category | n | representatives (addr, callers, #subsystems) |
|---|--:|---|
| logging | 3 | `FUN_0047f190`(123,12) assert · `FUN_0047f210`(119,10) printf · `FUN_00439c00`(17,5) assert |
| string | 8 | `FUN_0042f020`(186,11) · `FUN_004ae2d0`(104,12) · `__strcmpi@0x4af7e0`(69,10) · `FUN_004aed40`(72,6) |
| math | 4 | `FUN_0043e510`(379,11) `__ftol`-class · `FUN_00401310`(146,9) · `FUN_00401330`(55,7) · `acos@0x4ae780`(18,6) |
| memory | 3 | `MM_Free@0x440080`(65,10) · `MM_Malloc@0x440220`(50,8) · `MM_TagMalloc@0x4402d0`(6,4) |
| resource | 2 | `RES_GetData@0x46fd50`(37,7) · `RES_FindResource@0x46f6f0`(21,6) |
| netcode-serial | 2 | `MSG_WSTR@0x42b8f0`(27,7) · `MSG_WL@0x42b870`(32,6) |
| other (cross-cutting engine helpers) | 102 | `FUN_0042b6c0`(70,8) · `FUN_0042b7f0`(54,7) · `FUN_00455940`(48,7) · `CON_StuffCmd@0x42ed10`(43,6) · `FUN_00449190`(25,6) |

**Recommendation:** promote **logging**, **string**, **math**, and **memory** (the 18 clean cases) to
first-class buckets in the naming plan — they are library-like and should not consume subsystem
naming budget. The `other` 102 are mid-degree engine helpers reached by several subsystems (e.g. the
`0x42b6c0`/`0x42b7f0` low-level IO pair under the `MSG_*` cluster, the `0x455940`/`0x455900` pcode
helpers); each is a Tier-1 candidate because a single misread there corrupts multiple subsystems.

---

## 6. Unclassified bucket (701 fns, 156 742 B) — attack plan

By size:

| size band | fns | bytes |
|---|--:|--:|
| < 16 | 170 | 687 |
| 16–63 | 158 | 5 776 |
| 64–159 | 153 | 15 937 |
| 160–511 | 154 | 44 876 |
| 512–1023 | 45 | 32 674 |
| ≥ 1024 | 21 | 56 792 |

Structural breakdown (drives the strategy):
- **570 of 701 have zero callers in `calls.txt`** — they are reached only through **function-pointer
  tables / vtables / command tables**, not direct calls, so no BFS reaches them. This matches the
  pointer-table residuals in `coverage.md`. They need table-walk seeding (`retrokit entries`), not
  call-graph work.
- **25 are hubs** (top-level dispatchers excluded by the hub guard) — the §4 hot-path list; manual
  attribution.
- **A contiguous `0x499000–0x49f000` cluster: 20 fns / 20 858 B**, all ~1.4–1.6 KB, `in=0`, `out=1`
  (`FUN_00499ba0`, `0x49a1c0`, `0x49b870`, `0x49beb0`, `0x49ce90`, `0x49d410`, `0x49de00`, `0x49e420`,
  `0x49eb10`, …). Uniform size + single callee + pointer-table entry is the signature of a
  **handler jump-table** — most likely the pcode opcode handlers (`RCCInstruction_t` cases, a Phase 2
  exit criterion) or VBM/polyobj chunk handlers. Highest-value single lead in the bucket.

Top unclassified by size (non-hub): `FUN_00431870`(5478), `FUN_00430a10`(3675), `FUN_00474090`(2675),
then the `0x499–0x49e` cluster above, `FUN_00419150`(1361), `FUN_00479c20`(1171).

---

## 7. Caveats / limitations

- **Undirected coupling mislabels large orchestration functions** that merely *call* a leaf anchor;
  the hub guard removes the worst (frame loop, allocators) but small cases remain (e.g. some
  `0x461–0x467` model routines attach to Animation vs Actor). Labels are **probable**, not read.
- **`VP_`/`PC_` prefix ambiguity** is resolved by curated table + address proximity; a handful of
  renderer/texture and scripting/console boundary functions could flip.
- **CRT region boundary** (`0x414000` / `0x4aa000`) is linker-layout evidence, not per-function proof;
  a few unnamed CRT routines inside the engine band (e.g. statically-linked `_stricmp` near `0x4a1`)
  are caught by name, but unnamed ones could sit in either bucket.
- **Textures (28) / Zone (24) / Menu (23) are small** because their anchors are leaf-like and their
  siblings are reached only via the renderer or pointer tables — their true size is a decompilation
  task, not a call-graph gap. Forward-only BFS gives even smaller counts (Textures 9, Zone 14).
- The 40 residual `retrokit entries` addresses and 105 uncovered recomp starts (`coverage.md`) are
  disjoint from this inventory and still need function creation before they can be attributed.

---

## 8. Script logic (as implemented; scripts in `/tmp/kilo/`, not committed)

`subsys.py` (single pass, deterministic):
1. Parse `functions.csv` → `{addr: name,size,callers,callees}`; sort by address; build interval
   index for call-site→function mapping.
2. Parse `calls.txt` → `callees_of` / `callers_of` (edges kept only when both endpoints are functions).
3. Resolve anchors (addr | applied-name | `FUN_<hex>` suffix) → immutable seed set.
4. Build CRT set = regex-named CRT/STL/OS ∪ forward closure ∪ region(`<0x414000` or `≥0x4aa000`).
5. Parse `tnp_decompiled.c` into per-function bodies on the `// NAME @ addr size=` header; extract
   `"Prefix_Name:"` log tokens → string-evidence seeds (curated + prefix table, `VP_` by address).
6. Parse `imports.txt`; map subsystem-specific call-sites to containing function → import seeds;
   WSOCK32/DPLAYX stubs → Netcode.
7. Seed priority anchor(0) > engine-name(1) > string(2) > import(3).
8. Multi-source **undirected BFS**, queue ordered by (subsystem#, addr), first-visit-wins, hub guard
   (in-deg ≥ 20 or out-deg ≥ 30 neither sends nor receives), CRT/logging/hubs excluded.
9. `thunk_FUN_X` inherit X's bucket.
10. Shared = callers spanning ≥ 3 subsystems. Hot path = forward BFS from `WinMain`. Coverage and
    size histograms over the residual.
