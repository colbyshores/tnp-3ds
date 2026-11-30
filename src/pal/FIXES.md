# PAL Phase 3 slice 1 — confirmed-defect fixes

Lane: `src/pal/` only. Source: adversarial audit
`research/notes/verification/phase3-slice1-audit.md` §5/§6 (items 14, 15, 16, 17),
independently re-verified by the coordinator. Built and run on this host
(`gcc (Ubuntu 13.3.0)`, x86-64, SDL2 2.30.0, SDL2_mixer 2.8.0).

---

## Defect 1 — `PAL_FpuBeginRender` was a no-op (audit item 14/15)

**File:** `desktop/pal_video.c`

**Problem.** The bracket computed
`(unsigned short)((pal_saved_cw & ~0x30300) | 0x20300)`. `fnstcw`/`fldcw` move a
**16-bit** control word, so the `_control87`-style constants (`_MCW_PC=0x3000`,
`_PC_24=0x2000`, mask `0x30300`) are wrong: bit 17 (`0x20000`) is dropped by the
`unsigned short` cast and the precision/rounding bit positions are shifted. From
the renderer's entry word `0x037F` the expression evaluates back to `0x037F` —
64-bit/nearest, the mode it started in. It never entered 24-bit/chop.

**Fix.** Operate on the real 16-bit x87 fields, preserving every other bit
(including the exception masks in bits 0-5):

- Precision Control = bits 8-9 (mask `0x0300`): `00`=24-bit, `10`=53-bit, `11`=64-bit.
- Rounding Control = bits 10-11 (mask `0x0C00`): `00`=nearest, `11`=chop.
- Combined mask `0x0F00`.

```c
void PAL_FpuBeginRender(void) {
    __asm__ __volatile__("fnstcw %0" : "=m"(pal_saved_cw));
    unsigned short cw = (unsigned short)((pal_saved_cw & ~0x0F00) | 0x0C00); /* PC=00 24-bit, RC=11 chop */
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}
void PAL_FpuEndRender(void) {
    /* original restores 64-bit/nearest (renderer.md §3), not the prior word */
    unsigned short cw = (unsigned short)((pal_saved_cw & ~0x0F00) | 0x0300); /* PC=11 64-bit, RC=00 nearest */
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
}
```

Arithmetic from `0x037F`:
- begin: `0x037F & ~0x0F00 = 0x007F`, `| 0x0C00 = 0x0C7F` → 24-bit/chop.
- end:   `0x037F & ~0x0F00 = 0x007F`, `| 0x0300 = 0x037F` → 64-bit/nearest.

Non-x86 keeps the documented no-op (`#else` branch unchanged).

**Verification** (`make check`, x86-64; the test sets the entry word to `0x037F`,
calls begin/end, then `fnstcw` after each):

```
fpu begin=0x0C7F end=0x037F OK
```

Observed begin word = **0x0C7F** (24-bit/chop), end word = **0x037F**
(64-bit/nearest). The test returns non-zero if either differs.

---

## Defect 2 — `PAL_FS_Write` was unreachable (audit item 16)

**Files:** `desktop/pal_fs.c`, `pal.h`

**Problem.** `PAL_FS_Open` opened `O_RDONLY` and there was no writable/create
entry point, so no PAL call could ever produce a handle usable with
`PAL_FS_Write`.

**Fix.** Added a writable open path and kept `PAL_FS_Open` read-only:

```c
#define PAL_FS_READ  0
#define PAL_FS_WRITE 1
pal_result PAL_FS_OpenMode(const char *path, pal_file *out, size_t *outSize, int mode);
```

`PAL_FS_OpenMode(..., PAL_FS_WRITE)` opens `O_WRONLY|O_CREAT|O_TRUNC, 0644`
(`*outSize` = 0); `PAL_FS_OpenMode(..., PAL_FS_READ)` is byte-identical to the old
`PAL_FS_Open`, which is now a thin wrapper over it. `PAL_FS_Write` is unchanged and
now reachable.

**Verification** (`make check`, writes 8 bytes incl. high/NUL bytes, reads back via
`PAL_FS_LoadFile`, `memcmp`):

```
fs write wrote=8 readback=8 OK
```

Extra confirmation (read-only path intact + write rejected on an `O_RDONLY`
handle): `read-only size=13 read=13 match=yes write-on-RO=0 rejected`.

---

## Defect 3 — control-word doc claim (audit item 17)

**Files:** `pal.h`, `desktop/pal_video.c`

Raw x87 `0x27F` is **53-bit** (PC=10), not 64-bit; `0x37F` is 64-bit (PC=11). The
`src/pal/` comments asserted "64-bit/nearest" without a raw word, so they were not
wrong, but they did not pin the target words. Both the `pal.h` FPU doc and the
`pal_video.c` bracket comment now state the explicit target words
(begin `0x0C7F`, end `0x037F`) and the `0x27F`-is-53-bit clarification.

Note: the literal `0x27F = 64-bit` claim the audit flags lives in
`tools/parity/DESIGN.md` (out of this lane — not touched here).

---

## Build / test output

```
$ cd src/pal && make && make check
... (compiles all desktop/*.c) ...
ar rcs libpal.a desktop/*.o
# -Wall -Wextra clean (library and selftest)
rand=41 time=0.000
modes=0 first=0x0
transport=UDP maxmsg=1024
fpu begin=0x0C7F end=0x037F OK
fs write wrote=8 readback=8 OK
PAL link OK
```

The "deliberately not abstracted" list and the 64×256 colormap note in
`README.md` are unchanged.
