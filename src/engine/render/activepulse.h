/*
 * activepulse.h — the §7 ACTIVEPULSE (0x36) render-record reset. Render lane
 * (Ren_*). Operates on the CLACTORS render-record mirror (clactors.h).
 *
 * PINNED — CL_ActivePulse @ 0x41b6b0 (decomp tnp_decompiled.c:24507):
 *   Reads a fixed 0x48-byte block (MSG_RB(0x48)) and walks the 512 client render
 *   records at DAT_005253cc (stride 0xb0 = the CLACTORS array, clactors.h). For
 *   each record i in 0..511 whose LSB-first bit NET_BitTest(block, i) is NOT set,
 *   it zeroes the whole 0xb0 record and writes a fixed baseline:
 *       dword 0xc (byte 0x30) = 2.0f   (0x40000000)
 *       dword 0xd (byte 0x34) = 2.0f   (0x40000000)
 *       dword 0xe (byte 0x38) = 1.0f   (0x3f800000)
 *       dword 0xf (byte 0x3c) = 1.0f   (0x3f800000)
 *       dword 0x10 (byte 0x40) = 0.5f  (0x3f000000)
 *       word at byte 0x62      = 0xffff
 *   Records whose bit IS set are left untouched (the block is an "active" mask:
 *   set = keep the record, clear = reset it to baseline).
 *
 *   NET_BitTest @ 0x42c2f0 is LSB-first: block[i>>3] & (1 << (i&7)). The mask
 *   table DAT_004efd78 = {01,02,04,08,10,20,40,80}; explicitly refuted as
 *   MSB-first in verification/netcode-audit.md and analysis/netcode.md.
 *
 *   The retail loop tests bits 0..511 only (iVar3 < 0x200). The block is 0x48 =
 *   72 bytes = 576 bits, so bits 512..575 are read but never tested; reproduced
 *   here (only bits 0..511 drive a reset).
 *
 * NOT PINNED / DISCLOSED:
 *   - The retail guard `if (DAT_005253c8 == 0) { drain; return; }` (skip when not
 *     connected) is the caller's concern: the §7 seam only delivers ACTIVEPULSE
 *     when connected, so this function always applies the reset to the array it is
 *     given.
 *   - The baseline bytes at 0x30..0x40 and 0x62 are reproduced verbatim from the
 *     decomp; their field *meaning* is not pinned (clactors.h documents +0x0c..+0x28
 *     only). The reset is a pinned operation, not a claim about those fields.
 *   - After a reset the record's render flags (+0x28) read 0 (the whole record was
 *     zeroed and the baseline does not touch +0x28), so a reset record is not
 *     "present" (clactors.h present bit is +0x28 bit 31). That is the retail effect
 *     of the reset, reproduced faithfully.
 *
 * LIFETIME / OWNERSHIP: operates on a caller-owned ClactorsArray (clactors.h); the
 * module allocates nothing and links nothing. Byte-wise little-endian access only,
 * matching clactors.c.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. Decompiled
 * bodies are cited by address as specification only; nothing here is copied from
 * the binary.
 */
#ifndef TNP_RENDER_ACTIVEPULSE_H
#define TNP_RENDER_ACTIVEPULSE_H

#include <stdint.h>

#include "clactors/clactors.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The fixed block size the retail reads (MSG_RB(0x48)); == NET_DISPATCH_ACTIVEPULSE_BYTES. */
#define REN_ACTIVEPULSE_BLOCK_BYTES 0x48
/* Records walked (== CLACTORS_MAX_SLOTS). */
#define REN_ACTIVEPULSE_RECORDS CLACTORS_MAX_SLOTS

/* Result codes. */
typedef enum ren_activepulse_result {
    REN_ACTIVEPULSE_OK       =  0,
    REN_ACTIVEPULSE_ERR_ARG  = -1   /* NULL array / NULL block / short block */
} ren_activepulse_result;

/*
 * The pinned LSB-first bit test (NET_BitTest @ 0x42c2f0): bit `index` of `block`
 * (byte index>>3, mask 1<<(index&7)). Returns 0/1, or -1 when index is outside
 * [0, REN_ACTIVEPULSE_RECORDS) (retail tests only 0..511).
 */
int Ren_ActivePulseBit(const uint8_t *block, int len, int index);

/*
 * Apply the pinned ACTIVEPULSE reset to `a` from the `len`-byte `block`. For each
 * record i in 0..511 whose bit is clear, reset it to the retail baseline (zero the
 * 0xb0 record, then write the baseline floats + the 0xffff word); records whose
 * bit is set are left untouched. `len` must be >= REN_ACTIVEPULSE_BLOCK_BYTES
 * (retail always reads 0x48). Returns the number of records reset (0..512), or
 * REN_ACTIVEPULSE_ERR_ARG on a NULL array / NULL block / short block.
 */
int Ren_ActivePulseReset(ClactorsArray *a, const uint8_t *block, int len);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_ACTIVEPULSE_H */
