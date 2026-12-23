/* huffman_test.c — round-trip and wire-format checks for the retail coder.
 * Provenance: original. */
#include "net/huffman.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void roundtrip(const char *label, const unsigned char *in, int n)
{
    unsigned char enc[4096];
    unsigned char dec[4096];
    int e1, e2, d;
    char msg[128];

    e1 = Huffman_Encode(in, (size_t)n, enc, sizeof enc);
    e2 = Huffman_Encode(in, (size_t)n, enc, sizeof enc);
    snprintf(msg, sizeof msg, "%s: encode succeeds", label);
    check(e1 >= 0 && e1 == e2, msg);
    if (e1 < 0)
        return;
    d = Huffman_Decode(enc, (size_t)e1, dec, sizeof dec);
    snprintf(msg, sizeof msg, "%s: decode length %d == %d", label, d, n);
    check(d == n, msg);
    snprintf(msg, sizeof msg, "%s: round-trip bytes", label);
    check(d == n && memcmp(in, dec, (size_t)n) == 0, msg);
    if (e1 == n + 1)
        check(enc[0] == 0xff, "stored packet is marked 0xFF");
    else
        check(enc[0] < 8, "compressed packet padding is < 8 bits");
}

int main(void)
{
    unsigned char a[1024], b[1024], enc[4096], dec[4096];
    int i, e, d;

    /* highly-compressible distribution-like data */
    for (i = 0; i < (int)sizeof a; i++)
        a[i] = (unsigned char)("etaoin shrdlu"[i % 13]);
    roundtrip("text-like 1024", a, 1024);
    roundtrip("text-like 1", a, 1);
    roundtrip("text-like 16", a, 16);
    roundtrip("text-like 256", a, 256);

    /* uniform 0..255 (likely stored) */
    for (i = 0; i < 256; i++)
        b[i] = (unsigned char)i;
    roundtrip("all bytes 256", b, 256);

    /* deterministic pseudo-random bytes */
    {
        unsigned x = 0x12345678u;
        for (i = 0; i < (int)sizeof b; i++) {
            x = x * 1664525u + 1013904223u;
            b[i] = (unsigned char)(x >> 24);
        }
    }
    roundtrip("random 1024", b, 1024);

    /* retail known-answer: 100 x 0x01 -> 04 d6 5a 6b ad b5 d6 5a ... */
    {
        unsigned char one[100];
        memset(one, 0x01, sizeof one);
        e = Huffman_Encode(one, sizeof one, enc, sizeof enc);
        check(e == 64 && enc[0] == 0x04 &&
              enc[1] == 0xd6 && enc[2] == 0x5a && enc[3] == 0x6b &&
              enc[4] == 0xad && enc[5] == 0xb5 && enc[6] == 0xd6,
              "retail KAT: 0x01 x100 -> 04 d6 5a 6b ad b5 d6");
        d = Huffman_Decode(enc, (size_t)e, dec, sizeof dec);
        check(d == 100 && memcmp(one, dec, 100) == 0, "KAT round-trip");
    }
    /* cap edge that previously wrote before the length decision */
    {
        unsigned char pad[200];
        memset(pad, 0x60, sizeof pad);
        e = Huffman_Encode(pad, sizeof pad, enc, 201);
        check(e == 201 && enc[0] == 0xff, "0x60 x200 cap 201 stores without OOB");
        check(Huffman_Encode(pad, sizeof pad, enc, 150) < 0,
              "packed output larger than cap is rejected");
    }
    /* short / empty streams */
    enc[0] = 0x01;
    d = Huffman_Decode(enc, 1, dec, sizeof dec);
    check(d == 0, "one-byte stream cannot underflow");
    e = Huffman_Encode(a, 0, enc, sizeof enc);
    check(e == 1 && enc[0] == 0xff, "empty input encodes to one 0xFF");
    check(Huffman_Decode(enc, 1, dec, sizeof dec) == 0, "stored empty decodes to 0");

    /* buffer-cap failure */
    e = Huffman_Encode(a, 256, enc, 16);
    check(e < 0, "too-small output buffer is rejected");
    /* malformed padding */
    enc[0] = 0xfe; enc[1] = 0;
    d = Huffman_Decode(enc, 2, dec, sizeof dec);
    check(d < 0 || d == 0, "malformed stream does not overrun");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
