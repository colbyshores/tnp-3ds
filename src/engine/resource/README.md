# `src/engine/resource` — the engine RES subsystem

Subsystem #1 of `PROJECT-SPEC.md` §2.2 ("everything else depends on it"): the
mounted VPK set and the only path the rest of the engine has to game data. It is
the reimplementation of the layer documented in
`research/notes/analysis/resource-layer.md`.

The format itself is **not** here — container parsing and the sentinel-RLE codec
live in [`src/asset`](../../asset/README.md) (`libasset.a`), shared with
`tools/assets`. This directory is only the seam that wires that format to the
PAL: `PAL_FS_*` for every byte of I/O, `PAL_Mem_*` for every buffer. No stdio,
no `malloc`, no libc calls at all.

## Why more than one pack

The shipped assets are split: `TNP.VPK` holds the data plus
`VAMPIRE.PAL`/`COLORMAP.LMP`/`TRANSTBL.LMP`, `MAPS.VPK` holds the 23 `.VBM`
maps. A run that loads a map *and* its colour tables has to mount both
(`docs/PHASE3-TRACKER.md`, slice 5 open item), so the state is a table of at
most `RES_MAX_PACKS` (8) mounts rather than one pack.

## API (`resource.h`)

```c
resource_result Resource_Init(const char *vpk_path); /* reset + mount pack 0  */
resource_result Resource_Mount(const char *vpk_path);/* append pack N, or FULL */
void            Resource_Shutdown(void);             /* release all, idempotent */
resource_result Resource_LoadFile(const char *name, void **out, size_t *len);
int             Resource_Exists(const char *name);
void            Resource_Free(void *buf);
```

plus read-only introspection for the debug commands the original registered as
`res_fileinfo` / `res_locator` (`resource-layer.md` §1.1):
`Resource_MountPath`, `Resource_MountPathAt`, `Resource_MountCount`,
`Resource_EntryCount` (sum over the mounts), `Resource_PackEntryCount`,
`Resource_WarnVersion`, `Resource_StatusText`.

**Search order.** Mount order is search order and the **first** pack holding a
name answers; no later pack is consulted. `Resource_Init` resets the table and
mounts into slot 0, `Resource_Mount` appends, so the command-line order of
`--vpk` decides which pack wins a name that two of them share. This is a
deliberate deviation from the retail layer, which overwrites the existing record
on insert and so is **last-mount-wins** (§4.2/§4.3). The two rules cannot be
told apart on the shipped archives — `TNP.VPK` (2169 records) and `MAPS.VPK`
(23 records) share no entry name, which `tests/resource_multipack_test.c`
asserts rather than assumes — and reverting is a one-line change in
`Resource_LoadFile`/`Resource_Exists` (scan the table back to front).

**A full table is an error, not a drop.** `Resource_Mount` past
`RES_MAX_PACKS` returns `RESOURCE_ERR_FULL` and leaves the existing mounts
untouched. A silently dropped pack makes every name only it holds resolve to
nothing, which is the most expensive kind of bug to trace. The retail table held
10 descriptors (§3.1) and §7.4 lists "raise it, but keep the mount order"; 8
covers the shipped set with room for overlays.

**Ownership.** `Resource_LoadFile` hands back a caller-free buffer allocated
with `PAL_Mem_Alloc`; release it with `Resource_Free`. `*len` is the
uncompressed byte count and one NUL is written past the end (not counted) so
`.RPC`/`.TXT`/`.CFG` payloads work as C strings directly — the same convenience
`PAL_FS_LoadFile` gives. Compressed entries are sized before they are filled
(the two-pass contract, §4.5/§8.6), so the caller always gets one contiguous
buffer of the exact uncompressed size.

**Names** are normalised the way the engine normalises every resource name
(uppercase, `/` folded to `\`, §8.4), so `textures/acid01.tex` and
`TEXTURES\ACID01.TEX` resolve to the same bytes.

**Mounting** costs the index only, per pack: the 48-byte header and the
`packDirLen` index are read and validated at mount, the payload area stays on
disk and is read per entry (TNP.VPK 2169 records ≈ 139 KB; MAPS.VPK 23
records). Each mount keeps its own file handle open for its own lifetime, as the
original's pack descriptors did. The pack paths are always caller-supplied
parameters — never compiled in (`PROJECT-SPEC.md` §0.3).

**Stricter than the original on purpose.** A pack whose index arithmetic does not
match the file size, or whose entries fall outside the file, is rejected instead
of silently contributing no entries — the silent bad-magic/truncated-pack path
is listed as a latent defect to fix in Phase 3 (§7 items (a) and (c)). That
per-pack validation is unchanged by the multi-pack work; only the state was
generalised from one archive to N.

## Deliberately out of scope for this slice

These change *which* bytes a name resolves to and when they are freed, so they
belong to the slices that need them rather than being approximated here:
loose-directory mounts (§4.1 step 3), the `DEFAULT.<ext>` fallback (§4.4), the
resource-id table with its lock/scope model (§3.4, §4.5), and the zone tags
1/5/12 (§3.5).

## Build and test

```sh
cd tests && make                                        # build both harnesses
make check VPK=/path/to/TNP.VPK                         # mount + dump + byte-compare
make check VPK=/path/to/MAPS.VPK NAMES='MAPS\COMPANY.VBM'
make check-multi VPK=/path/to/TNP.VPK VPK2=/path/to/MAPS.VPK
```

`tests/resource_selftest.c` mounts a user-supplied pack (path is an argument,
never compiled in), checks lookups, case-insensitivity, negative paths, the
no-mount and post-shutdown states, and writes each dumped entry to a temp dir;
`tests/check_vs_vpktool.sh` then compares those dumps with
`tools/assets/build/vpktool get`. No game data is stored in the tree.

`tests/resource_multipack_test.c` covers the multi-pack contract. It writes two
synthetic packs with libasset's own writer entry points — the only way to get a
name that appears in two archives — and checks: first-match-wins in **both**
mount orders, `Resource_EntryCount` summing while `Resource_PackEntryCount`
stays per-pack, mount paths in mount order, a failed mount leaving the working
mounts intact, `RESOURCE_ERR_FULL` at the ceiling, and full reset on shutdown.
With the two shipped archives passed as arguments it also proves the real
cross-pack case: `TEXTURES\ACID01.TEX` (RLE, only in `TNP.VPK`) and
`MAPS\COMPANY.VBM` (stored, only in `MAPS.VPK`) each resolve with both mounted,
each is *absent* when only the other is mounted, and both still resolve when
the mount order is reversed.

Results:

| check | result |
| --- | --- |
| `resource_selftest` on `TC/TNP.VPK` (31,272,814 B, 2169 entries) | PASSED, 0 failures; 5/5 byte-identical to `vpktool get` — `ANIMS.SEQ` 123444, `DEFAULT.RPC` 150929, `DEFAULT.TEX` 5460, `CONSOLE.SFD` 64016, `TEXTURES\ACID01.TEX` 21780 |
| `resource_selftest` on `TC/MAPS.VPK` (48,112,350 B, 23 entries) | PASSED, 0 failures; 1/1 — `MAPS\COMPANY.VBM` 2711547 |
| `resource_multipack_test` (synthetic + both archives) | PASSED, 44 checks, 0 failures |
| `-fsanitize=address,undefined` on the multipack test | clean, leak-free, no UB |

Both compressed (`.TEX`/`.SFD`) and uncompressed (`.SEQ`/`.RPC`/`.VBM`) paths are
covered.

## Engine wiring

`src/engine/engine_subsystems.c` `RES_Init` mounts every pack the config names,
in order: `Resource_Init(paths[0])` then `Resource_Mount(paths[1..])`, logging
each mount. A pack that will not mount unwinds the subsystem (`Resource_Shutdown`
releases the packs already up, because `Engine_InitSubsystems` only calls the
shutdowns of the subsystems *before* the one that failed) and returns
`ENGINE_ERROR`; no `--vpk` at all leaves the subsystem disabled and boots.
`RES_Shutdown` releases every mount.
