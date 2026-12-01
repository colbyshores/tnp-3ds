# Zone allocator — Phase 3 subsystem 2

`src/engine/zone/` is the port of the Vampire engine's `MM_*` memory manager
(`Res_man`/zone allocator). It reproduces the original's block model, first-fit
scan, inline purge, coalescing, tag semantics and fatal checks, with the PAL as
its only platform surface.

| File | Role |
| --- | --- |
| `zone.h` | Public API, block layout, size formula, tag classes, compile-time layout assertions |
| `zone.c` | Implementation; PAL-backed storage, no libc |
| `tests/test_zone.c` | Standalone functional test driver (172 checks) |
| `Makefile` | `make`, `make test`, `make layout32`, `make clean` |

## Build and test

```
make -C src/engine/zone test
```

```
cc -std=c11 -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE -I. -I../../pal \
   -DPAL_HAVE_SDL2 -I/usr/include/SDL2 -D_REENTRANT \
   tests/test_zone.c zone.c ../../pal/libpal.a -lSDL2 -o tests/test_zone
zone tests: 172 checks, 0 failures — PASS
```

```
make -C src/engine/zone layout32
```

```
cc -std=c11 -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE -I. -I../../pal \
   -DPAL_HAVE_SDL2 -I/usr/include/SDL2 -D_REENTRANT -m32 -c zone.c -o /tmp/kilo/zone32/zone.o
layout32: ILP32 layout assertions hold
```

`-m32` compiles only (there is no 32-bit `libpal.a`); it exists to prove the
byte-exact ILP32 `_Static_assert`s in `zone.h` against a real 32-bit ABI.

The engine build picks `zone/zone.c` up through its `*/*.c` glob, so the
allocator is part of `libengine`/`tnp_engine`. The PAL boundary still holds:

```
$ make -C src/engine boundary
engine-object undefined symbols:
PAL boundary OK
```

Undefined symbols of `zone.o` alone: `PAL_Mem_Alloc`, `PAL_Mem_Free`,
`PAL_Log`, `PAL_FatalError`, `__stack_chk_fail`. No libc, no SDL, no Win32.

The test driver lives in `tests/` because `src/engine/Makefile` globs one
directory level (`*/*.c`); a `test_zone.c` beside `zone.c` would be swept into
the engine binary.

## Evidence

From `research/notes/analysis/zone-allocator.md` and
`research/notes/types/zone.md` (retail `tnp.exe`, sha256 `1b67aba5…`).

| Original | VA | What it pins here |
| --- | --- | --- |
| `MM_CreateMainZone` | `0x43fdc0` | `Zone_Create`, `totalSize = zone[0]`, OOM text "Memory allocation failed / Try to free hard drive space." |
| `MM_Reserve` | `0x440010` | `Zone_Reserve`, `*zone -= rounded`, reserve census `DAT_00528190` / `DAT_00528198`, "called after ClearMainZone!" |
| `MM_InitZone` | `0x43fd60` | sub-zone init |
| `MM_Init` | `0x43fe30` | sentinel block `zone[1..6]` + `zone[0xb]`, first free block, arena footer |
| `MM_FreeMainZone` | `0x43fe20` | `Zone_Destroy` |
| `MM_Avail` | `0x43fec0` | `Zone_Avail` / `ZoneStats` (`DAT_006d9464/6c/68/70`) |
| `MM_Free` | `0x440080` | ZONEID check, double-free check, owner-slot nulling, bidirectional coalesce, `'@'` mark, rescan flag |
| `MM_Malloc` | `0x440220` | `Zone_Alloc`, rescan-before-scan, OOM report |
| `MM_TagMalloc` | `0x4402d0` | `Zone_TagAlloc` wrapper, no cursor reset |
| `MM_TagMallocCore` | `0x440360` | size formula, first-fit scan, inline purge, split (`slack > 0x40`), owner slot, tag-0 and purgable-without-owner fatals |
| `MM_Shrink` | `0x4404b0` | split (`slack > 0x3f`), `'$'` merge mark, non-fatal grow, search-head move |
| `MM_FreeTag` / `MM_FreeTagFromZone` | `0x440570` / `0x4405c0` | `Zone_TagFree` (level change: `MM_FreeTag(5,5)`) |
| `MM_DumpHeap` | `0x440620` | `Zone_Dump` line format, "block overwrote sentinal" (original misspelling kept) |
| `MM_CheckHeap` | `0x440a60` | the four integrity assertions |
| `MM_ChangeTag` | `0x440b50` | `Zone_ChangeTag`, purgable-retag owner requirement |
| `VP_InitSurfaceCache` | `0x4a0570` | the reserve-a-sub-zone use case |

Size formula, re-verified against the binary during this port:

```
00440382: 8d 78 33    lea    0x33(%eax),%edi     ; edi = size + 0x33
00440388: 83 e7 f8    and    $0xfffffff8,%edi    ; edi &= ~7
```

`0x33` = 0x28 header + 4 footer + 7 slack, so `need = (size + 0x33) & ~7`;
`need(0) = 0x30`, `need(100) = 0x90`.

> **Note correction for `research/notes/types/zone.md`.** Its prose says the
> minimum block is "`0x38` = 56 bytes". That contradicts the note's own quoted
> formula: `(0 + 0x33) & ~7 = 0x30` (48). The disassembly above is the
> authority, so the port and the tests use `0x30` on ILP32 (`0x40` on LP64,
> where the header widens to `0x38`). The note text should be corrected; this
> lane does not write to `research/`.

## Port decisions

Each is referenced from the source as `README PD-n`.

**PD-1 — LP64 header widening.** The pinned `MemBlock` layout is ILP32:
`size +0x00`, `tag +0x04`, `zoneId +0x08`, `next +0x0c`, `prev +0x10`,
`ownerSlot +0x14`, `name[16] +0x18`, total `0x28`. On a 64-bit host the field
order is kept and the three pointer fields widen the header to `0x38`. Every
size computation derives from `ZONE_HEADER_SIZE` (`sizeof (ZoneBlock)`) rather
than a hardcoded `0x28`, so behaviour is identical; `make layout32` proves the
byte-exact ILP32 case.

**PD-2 — zone descriptor.** The original header is `0x30` bytes and its first
block starts at `zone + 0x30`, with the search head aliased into the sentinel's
user slot (`zone + 0x2c`). The port's descriptor carries extra state (below),
so the block arena starts after the real `sizeof (Zone)` rounded to 8
(`zone_header_size()`), and the sentinel/search-head overlap is not reproduced.
The three original values (`totalSize`, sentinel, search head) keep their
semantics.

**PD-3 — explicit zone argument.** `MM_Free`/`MM_Malloc` used the current zone
global `DAT_00528194`, swapped by the `*FromZone` wrappers. Every port entry
point takes the `Zone *` explicitly; `Zone_Current`/`Zone_SetCurrent` exist for
callers that want the original's implicit-current idiom, and `zone_require()`
falls back to the current zone when passed `NULL`.

**PD-4 — reserve guard.** The original fatals with "MM_Reserve: called after
ClearMainZone!" because `MM_Reserve` ran before `MM_Init` sized the first free
block. The port's `Zone_Create` initialises immediately, so the equivalent
constraint is stated as "the parent must still be one whole free block". A
sub-zone never owns memory: `Zone_Destroy` on one does not call `PAL_Mem_Free`.

**PD-5 — shrink tail `ownerSlot`.** The original leaves the new tail's
`ownerSlot` as whatever bytes were there. `MM_Avail` counts a block as free only
when `ownerSlot == 0`, so inheriting user data would skew the statistics. The
port clears it.

**PD-6 — `Zone_Purge`.** The original has no standalone purge: purging happens
inline during the first-fit scan and only for purgable blocks the scan walks
past, so it is partial and cursor-relative. `Zone_Alloc` reproduces that exactly
(verified by `test_purge`, which shows a partial purge). `Zone_Purge` is an
additional full sweep the engine can call between levels; it is a superset of
what the inline purge would have destroyed and is not used by the allocation
path.

**PD-7 — non-fatal heap checker.** `MM_CheckHeap`/`MM_DumpHeap` route their
failures through `Sys_Error`. `Zone_CheckHeap` returns `1` and writes the first
failure into a caller-supplied buffer so a validation harness can report instead
of aborting. Message strings keep the original wording, including "block
overwrote sentinal".

**PD-8 — dump via callback, offsets not pointers.** `mm_dump` prints `%p`, which
differs every run. `Zone_Dump` calls a caller-supplied `emit(line, ctx)` and
prints each block as an offset from the zone base (`block:+0x%08x`), making
dumps comparable across runs and hosts.

**PD-9 — `Zone_TagFree` returns a count.** The original returns `void`; the
count of freed blocks is a port addition so tests and the level-change path can
assert what a tag sweep did.

**PD-10 — OOM report formatting.** The original prints the two MiB rows with
`%.1fM` at a 1/1048576 scale. The port carries no float formatter (no libc), so
it prints whole MiB via a shift. The statistics block layout and the final
`"%s: %u FREE - failed on %u bytes [%s]"` line are kept verbatim.

Also ported as-is, because they are original behaviour and not accidents:

- The one-byte split asymmetry (`> 0x40` on the alloc path, `> 0x3f` on shrink).
- `Zone_Alloc` restarts the scan at block 0 when the rescan flag is set
  (`DAT_0052819c`); `Zone_TagAlloc` deliberately does not — `test_owner_and_rescan`
  pins the resulting fragmentation asymmetry.
- Tag names are truncated to 15 characters (`strncpy(name, tag, 15)`), so
  `"ph actorpoolface"` and `"ph actorpoolface vlist"` collide on
  `"ph actorpoolfac"`; `test_tag_names` reproduces the collision.
- The purgable-without-owner fatal fires *after* the block has been carved
  (`zone-allocator.md` §4.4), so a rejected purgable request can leave the heap
  modified. `test_reserve` therefore passes a real owner slot for a purgable tag
  instead of relying on the check being a clean pre-flight validation.
- `name[0]` doubles as a state mark: `'@'` freed, `'*'` split remainder,
  `'$'` shrink-merged remainder.

## Test inventory

`tests/test_zone.c` replaces the fatal seam with a `setjmp`/`longjmp` hook, so
the original's fatal paths are asserted rather than fatal. 172 checks in 14
groups:

| Group | Pins |
| --- | --- |
| `layout` | header size/offsets, size formula, tag classes, `ZONE_ID` |
| `create` | `totalSize`, aligned zone header, one-free-block start, stats, dump, too-small refusal |
| `roundtrip` | alignment, ZONEID header/footer, tag 1, tag name, byte-exact free accounting, `'@'` mark |
| `many_small` | 512 allocations, no aliasing, no overwrite, full recoalescence |
| `coalesce` | isolated frees do not merge, middle free merges both ways, back links |
| `split` | split on `slack > 0x40`, `'*'` mark, remainder size/ZONEID/owner |
| `purge` | inline purge under pressure, owner slots nulled, purge is partial, `Zone_Purge` full sweep |
| `tagfree` | `MM_FreeTag(lo,hi)` semantics, permanent blocks survive, retag then free |
| `tag_names` | 15-char truncation and the documented collision, NULL/empty names |
| `shrink` | split, `'$'` mark, footer rewrite, non-fatal grow, `slack <= 0x3f` kept |
| `tripwires` | double free, foreign pointer (free/shrink/retag), purgable-without-owner, tag 0, OOM report text |
| `owner_and_rescan` | owner slot fill and null, `Zone_Alloc` rescan vs `Zone_TagAlloc` no-rescan |
| `checkheap` | footer corruption detected and detected as fixed |
| `reserve` | sub-zone carve, parent shrink, reserve census, region containment, late-reserve fatal, child destroy does not free parent storage |

## Not done here

- No engine wiring: `engine_subsystems.c` still holds the MM stub entry points.
  Hooking `Zone_Create` into the MM init slot and threading the level-change
  `Zone_TagFree(5,5)` call is an engine-lane edit.
- `research/` is untouched; the `types/zone.md` minimum-block correction above is
  left for the coordinator.
- The ILP32 build is compile-only. A 32-bit `libpal.a` would let `make test` run
  against the pinned layout directly.
