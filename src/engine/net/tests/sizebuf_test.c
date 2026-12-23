/* sizebuf_test.c — primitive serialization round-trips and error sinks.
 * Provenance: original. */
#include "net/sizebuf.h"

#include <math.h>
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

static int nearf(float a, float b, float tol) { return fabsf(a - b) <= tol; }

int main(void)
{
    uint8_t  buf[256];
    SizeBuf  sb;
    char     str[32];
    uint8_t  block[5] = { 1, 2, 3, 4, 5 };
    uint8_t  got[5];

    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0xAB);
    Msg_WriteShort(&sb, 0x1234);
    Msg_WriteLong(&sb, 0x12345678);
    Msg_WriteFloat(&sb, 1.5f);
    Msg_WriteString(&sb, "hi");
    Msg_WriteBuf(&sb, block, 5);
    check(sb.len == 1 + 2 + 4 + 4 + 3 + 5, "writer advances the cursor");
    check(buf[1] == 0x34 && buf[2] == 0x12, "short is little-endian");
    check(buf[3] == 0x78 && buf[6] == 0x12, "long is little-endian");

    Msg_StartRead(&sb);
    check(Msg_ReadByte(&sb) == 0xAB, "read byte");
    check(Msg_ReadShort(&sb) == 0x1234, "read short");
    check(Msg_ReadLong(&sb) == 0x12345678, "read long");
    check(Msg_ReadFloat(&sb) == 1.5f, "read float");
    check(Msg_ReadString(&sb, str, sizeof str) == 1 && strcmp(str, "hi") == 0,
          "read string");
    check(Msg_ReadBuf(&sb, got, 5) == 1 && memcmp(got, block, 5) == 0,
          "read block");
    check(sb.underread == 0, "no underread on a valid stream");

    /* under-read is non-fatal and returns 0 */
    check(Msg_ReadByte(&sb) == 0 && sb.underread == 1, "under-read returns 0");

    /* Golden bytes. Everything but the one-byte angle takes the floor before it is made an
     * integer (0x4ad270 in 0x42ba00, 0x42baa0, 0x42baf0, 0x42bb40, 0x42b730). */
    {
        static const struct { char kind; float v, scale; uint8_t b[2]; int n; const char *what; } g[] = {
            { 'i', 25.5f, 0, { 25 }, 1, "I8 25.5 -> 25, not 26" },
            { 'i', 25.999f, 0, { 25 }, 1, "I8 just below 26 -> 25" },
            { 'i', -3.5f, 0, { 0xfc }, 1, "I8 -3.5 -> -4, the floor" },
            { 'f', 0.5f, 0, { 127 }, 1, "Frac8 127.5 -> 127" },
            { 'f', 1.0f, 0, { 255 }, 1, "Frac8 1 -> 255" },
            { 'r', 40.0f, 16.0f, { 2 }, 1, "Ratio8 2.5 -> 2" },
            { 'r', 56.0f, 16.0f, { 3 }, 1, "Ratio8 3.5 -> 3, where nearest even would be 4" },
            { 'x', 1.505859375f, 0, { 1, 129 }, 2, "F16 129.5/256 -> 129" },
            { 'x', 1.998046875f, 0, { 1, 255 }, 2, "F16 511.5/256 keeps its whole part" },
            { 'x', -1.25f, 0, { 0xfe, 192 }, 2, "F16 -1.25 is -2 and 192/256" },
        };
        size_t k;
        for (k = 0; k < sizeof g / sizeof g[0]; k++) {
            Msg_Init(&sb, buf, sizeof buf);
            if (g[k].kind == 'i') Msg_WriteI8(&sb, g[k].v);
            if (g[k].kind == 'f') Msg_WriteFrac8(&sb, g[k].v);
            if (g[k].kind == 'r') Msg_WriteRatio8(&sb, g[k].v, g[k].scale);
            if (g[k].kind == 'x') Msg_WriteF16(&sb, g[k].v);
            check(sb.len == g[k].n && memcmp(buf, g[k].b, (size_t)g[k].n) == 0, g[k].what);
        }
        /* The one-byte angle rounds (0x42b709), the two-byte one does not: 200.75 steps. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteAngle(&sb, 200.75f / 40.58451f - 3.1415927f);
        Msg_WriteAngle(&sb, 200.25f / 40.58451f - 3.1415927f);
        Msg_WriteAngle16(&sb, 200.75f / 40.58451f - 3.1415927f);
        check(buf[0] == 201 && buf[1] == 200, "angle rounds to the nearest step");
        check(buf[2] == 200 && buf[3] >= 191 && buf[3] <= 192, "angle16 splits floor and fraction");
    }

    /* angle/fixed-point helpers */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteAngle(&sb, 0.0f);
    Msg_WriteAngle16(&sb, 0.0f);
    Msg_WriteI8(&sb, -3.0f);
    Msg_WriteFrac8(&sb, 0.5f);
    Msg_WriteRatio8(&sb, 2.0f, 0.5f);
    Msg_WriteF16(&sb, -1.5f);
    Msg_StartRead(&sb);
    check(nearf(Msg_ReadAngle(&sb), 0.0f, 0.025f), "angle round-trip");
    check(nearf(Msg_ReadAngle16(&sb), 0.0f, 0.0005f), "angle16 round-trip");
    /* retail readers zero-extend the stored signed byte */
    check(Msg_ReadI8(&sb) == 253.0f, "I8 reads zero-extended (retail)");
    check(nearf(Msg_ReadFrac8(&sb), 0.5f, 0.01f), "frac8 round-trip");
    check(nearf(Msg_ReadRatio8(&sb, 0.5f), 2.0f, 0.01f), "ratio8 round-trip");
    check(nearf(Msg_ReadF16(&sb), 254.5f, 0.005f), "f16 reads zero-extended (retail)");

    /* angle normalization and under-read */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteAngle(&sb, 3.14159265358979f);
    Msg_StartRead(&sb);
    check(nearf(Msg_ReadAngle(&sb), -3.14159265358979f, 0.025f),
          "angle +pi normalizes to -pi");
    Msg_Init(&sb, buf, sizeof buf);
    check(Msg_ReadAngle(&sb) == 0.0f, "angle under-read returns 0");

    /* overflow drops the write, non-fatally */
    Msg_Init(&sb, buf, 2);
    Msg_WriteLong(&sb, 1);
    check(sb.overflow == 1 && sb.len == 0, "overflow drops the write");

    /* string truncation on read */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteString(&sb, "abcdef");
    Msg_StartRead(&sb);
    check(Msg_ReadString(&sb, str, 4) == 1 && strcmp(str, "abc") == 0,
          "read string respects the destination cap");

    /* under-read poisons the rest of the message */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 7);
    Msg_StartRead(&sb);
    (void)Msg_ReadLong(&sb);           /* fails, poisons */
    check(sb.underread == 1 && sb.poisoned == 1, "a failed read poisons the stream");
    check(Msg_ReadByte(&sb) == 0 && sb.underread == 1,
          "later reads keep failing after poisoning");

    /* poisoned streams also reject zero-length block reads */
    {
        uint8_t tmp[1];
        Msg_Init(&sb, buf, sizeof buf);
        sb.base[sb.len++] = 1;
        Msg_StartRead(&sb);
        (void)Msg_ReadLong(&sb);
        check(Msg_ReadBuf(&sb, tmp, 0) == 0, "poisoned stream rejects a zero-length read");
    }

    /* NaN/inf angles encode as a finite normalized value */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteAngle(&sb, NAN);
    Msg_WriteAngle(&sb, INFINITY);
    Msg_StartRead(&sb);
    check(isfinite(Msg_ReadAngle(&sb)) && isfinite(Msg_ReadAngle(&sb)),
          "NaN/inf angles stay finite");

    /* unterminated strings fail (retail MSG_RSTR) */
    Msg_Init(&sb, buf, sizeof buf);
    sb.base[sb.len++] = 'a'; sb.base[sb.len++] = 'b';
    Msg_StartRead(&sb);
    check(Msg_ReadString(&sb, str, sizeof str) == 0 && str[0] == '\0',
          "unterminated string fails");

    /* discard is log-only in retail; it does not drop bytes */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 1); Msg_WriteByte(&sb, 2);
    Msg_ReadByte(&sb);
    Msg_Discard(&sb);
    check(sb.len == 2, "discard leaves the buffer intact");

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
