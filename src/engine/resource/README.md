# `src/engine/resource` — the engine RES subsystem

Subsystem #1 of `PROJECT-SPEC.md` §2.2 ("everything else depends on it"): the
mounted VPK and the only path the rest of the engine has to game data. It is the
reimplementation of the layer documented in
`research/notes/analysis/resource-layer.md`.

The format itself is **not** here — container parsing and the sentinel-RLE codec
live in [`src/asset`](../../asset/README.md) (`libasset.a`), shared with
`tools/assets`. This directory is only the seam that wires that format to the
PAL: `PAL_FS_*` for every byte of I/O, `PAL_Mem_*` for every buffer. No stdio,
no `malloc`, no libc calls at all.

## API (`resource.h`)

```c
resource_result Resource_Init(const char *vpk_path);   /* mount one pack */
void            Resource_Shutdown(void);               /* idempotent     */
resource_result Resource_LoadFile(const char *name, void **out, size_t *len);
int             Resource_Exists(const char *name);
void            Resource_Free(void *buf);
```

plus read-only introspection for the debug commands the original registered as
`res_fileinfo` / `res_locator` (`resource-layer.md` §1.1):
`Resource_MountPath`, `Resource_EntryCount`, `Resource_WarnVersion`,
`Resource_StatusText`.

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

**Mounting** costs the index only: the 48-byte header and the `packDirLen` index
are read and validated at init, the payload area stays on disk and is read per
entry (TNP.VPK 2169 records ≈ 139 KB; MAPS.VPK 23 records). The pack path is
always a caller-supplied parameter — never compiled in (`PROJECT-SPEC.md` §0.3).

**Stricter than the original on purpose.** A pack whose index arithmetic does not
match the file size, or whose entries fall outside the file, is rejected instead
of silently contributing no entries — the silent bad-magic/truncated-pack path
is listed as a latent defect to fix in Phase 3 (§7 items (a) and (c)).

## Deliberately out of scope for this slice

These change *which* bytes a name resolves to and when they are freed, so they
belong to the slices that need them rather than being approximated here:
multiple mounts with last-mount-wins precedence (§4.3), loose-directory mounts
(§4.1 step 3), the `DEFAULT.<ext>` fallback (§4.4), the resource-id table with
its lock/scope model (§3.4, §4.5), and the zone tags 1/5/12 (§3.5).

## Build and test

```sh
cd tests && make                                   # builds resource_selftest
make check VPK=/path/to/TNP.VPK                    # mount + dump + byte-compare
make check VPK=/path/to/MAPS.VPK NAMES='MAPS\COMPANY.VBM'
```

`tests/resource_selftest.c` mounts a user-supplied pack (path is an argument,
never compiled in), checks lookups, case-insensitivity, negative paths, the
no-mount and post-shutdown states, and writes each dumped entry to a temp dir;
`tests/check_vs_vpktool.sh` then compares those dumps with
`tools/assets/build/vpktool get`. No game data is stored in the tree.

Results on the shipped archives:

| archive | selftest | byte-identical to `vpktool get` |
| --- | --- | --- |
| `TC/TNP.VPK` (31,272,814 B, 2169 entries) | PASSED, 0 failures | 5/5 — `ANIMS.SEQ` 123444, `DEFAULT.RPC` 150929, `DEFAULT.TEX` 5460, `CONSOLE.SFD` 64016, `TEXTURES\ACID01.TEX` 21780 |
| `TC/MAPS.VPK` (48,112,350 B, 23 entries) | PASSED, 0 failures | 1/1 — `MAPS\COMPANY.VBM` 2711547 |

Both compressed (`.TEX`/`.SFD`) and uncompressed (`.SEQ`/`.RPC`/`.VBM`) paths are
covered, and both suites are clean under `-fsanitize=address,undefined`
(leak-free, no UB).

## Integration still owed by the engine lane

`src/engine/engine_subsystems.c:82-83` still holds the skeleton's stubs
(`RES_Init` / `RES_Shutdown` return `ENGINE_OK` / do nothing). Wiring this
subsystem means replacing those with `Resource_Init(path)` /
`Resource_Shutdown()` and threading the pack path from the engine CLI into
`RES_Init`, which takes no arguments today. That file is outside this lane, so it
is left untouched.

`src/engine/Makefile`'s `boundary` target also needs one token added —
`^(Engine_|PAL_|vpk_|__stack_chk|_GLOBAL_OFFSET)` — because an engine subsystem
that links the shared codec legitimately references `vpk_*`. `libasset` adds no
platform API (`nm -u` shows only `memcmp/memcpy/memset/strrchr`), so the property
`boundary` exists to protect is preserved; `src/asset/tests/check_engine_boundary.sh`
enforces the stronger version of that claim today and reports **BOUNDARY OK**.
