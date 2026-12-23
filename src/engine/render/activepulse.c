/*
 * activepulse.c — the §7 ACTIVEPULSE render-record reset (CL_ActivePulse @
 * 0x41b6b0). See activepulse.h for the pinned operation and decomp citations.
 *
 * Pure computation over a caller-owned ClactorsArray: byte-wise little-endian
 * access only, no PAL, no libc beyond <string.h> (memset/memcpy).
 *
 * Provenance: spec-derived (GPL v2 posture), see activepulse.h.
 */
#include "activepulse.h"

#include <string.h>

static void ap_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t ap_float_bits(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    return bits;
}

/* Pinned baseline byte offsets (dword index * 4) and the word offset. */
#define AP_BASE_O_2A   0x30u   /* dword 0xc  = 2.0f */
#define AP_BASE_O_2B   0x34u   /* dword 0xd  = 2.0f */
#define AP_BASE_O_1A   0x38u   /* dword 0xe  = 1.0f */
#define AP_BASE_O_1B   0x3cu   /* dword 0xf  = 1.0f */
#define AP_BASE_O_HALF 0x40u   /* dword 0x10 = 0.5f */
#define AP_BASE_O_WORD 0x62u   /* word       = 0xffff */

int Ren_ActivePulseBit(const uint8_t *block, int len, int index)
{
    if (block == NULL || index < 0 || index >= REN_ACTIVEPULSE_RECORDS)
        return -1;
    /* Need the byte that holds this bit (bits 0..511 live in bytes 0..63). */
    if (len <= (index >> 3))
        return -1;
    /* NET_BitTest @ 0x42c2f0, LSB-first: byte index>>3, mask 1<<(index&7). */
    return (block[index >> 3] >> (index & 7)) & 1;
}

int Ren_ActivePulseReset(ClactorsArray *a, const uint8_t *block, int len)
{
    int i;
    int reset = 0;

    if (a == NULL || block == NULL || len < REN_ACTIVEPULSE_BLOCK_BYTES)
        return REN_ACTIVEPULSE_ERR_ARG;

    for (i = 0; i < REN_ACTIVEPULSE_RECORDS; i++) {
        uint8_t *rec;
        if (Ren_ActivePulseBit(block, len, i) != 0)
            continue;                       /* bit set -> record preserved */

        rec = a->slots[i].bytes;
        memset(rec, 0, CLACTORS_STRIDE_BYTES);

        /* Retail baseline (decomp 24539-24544), in the decomp's write order. */
        ap_wr32(rec + AP_BASE_O_HALF, ap_float_bits(0.5f));   /* dword 0x10 */
        ap_wr32(rec + AP_BASE_O_2B,   ap_float_bits(2.0f));   /* dword 0xd  */
        ap_wr32(rec + AP_BASE_O_2A,   ap_float_bits(2.0f));   /* dword 0xc  */
        ap_wr32(rec + AP_BASE_O_1A,   ap_float_bits(1.0f));   /* dword 0xe  */
        ap_wr32(rec + AP_BASE_O_1B,   ap_float_bits(1.0f));   /* dword 0xf  */
        rec[AP_BASE_O_WORD]     = 0xffu;                      /* word 0x62  */
        rec[AP_BASE_O_WORD + 1] = 0xffu;

        reset++;
    }
    return reset;
}
