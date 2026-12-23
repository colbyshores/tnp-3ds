/*
 * huffman.h — the retail NET_Encode/NET_Decode entropy coder (netcode.md §3).
 *
 * The static float[256] frequency table is at VA 0x513ee0; the tree is built
 * once from those exact bits and never rebuilt, so the code assignment is a
 * compile-time constant of the executable (dumped here bit-exactly from
 * /tmp/kilo/tnp_ref/full/tnp.exe). The wire format is:
 *   byte 0: padding-bit count, or 0xFF for a stored/raw packet
 *   bytes 1..: codewords (MSB-first in stream order, each byte packed LSB-first)
 * Decode: totalBits = inLen*8 - pad - 8; walk the tree for each bit.
 *
 * This is the codec only; it is not wired to a transport or the sizebuf layer
 * yet.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_HUFFMAN_H
#define TNP_HUFFMAN_H

#include <stddef.h>
#include <stdint.h>

/* Returns the encoded length (including the header byte), or -1 when the output
 * buffer is too small. */
int Huffman_Encode(const uint8_t *in, size_t inLen, uint8_t *out, size_t cap);

/* Returns the decoded length, or -1 on a malformed/oversized stream. */
int Huffman_Decode(const uint8_t *in, size_t inLen, uint8_t *out, size_t cap);

#endif /* TNP_HUFFMAN_H */
