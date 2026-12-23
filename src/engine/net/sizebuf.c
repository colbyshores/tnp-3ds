/*
 * sizebuf.c — see sizebuf.h. netcode.md §2 formulas, little-endian, no padding.
 *
 * Provenance: spec-derived (GPL v2 posture), see sizebuf.h.
 */
#include "sizebuf.h"

#include <math.h>
#include <string.h>

void Msg_Init(SizeBuf *sb, uint8_t *base, int cap)
{
    if (sb == NULL)
        return;
    sb->base = base;
    sb->cap = (cap > 0) ? cap : 0;
    sb->len = 0;
    sb->readPos = 0;
    sb->overflow = 0;
    sb->underread = 0;
    sb->poisoned = 0;
}

void Msg_Clear(SizeBuf *sb)
{
    if (sb != NULL) {
        sb->len = 0; sb->readPos = 0;
        sb->overflow = 0; sb->underread = 0; sb->poisoned = 0;
    }
}

void Msg_StartRead(SizeBuf *sb) { if (sb != NULL) sb->readPos = 0; }
void Msg_Shuffle(SizeBuf *sb)   { (void)sb; }
/* Retail MSG_Discard only logs the remaining bytes; it does not drop them. */
void Msg_Discard(SizeBuf *sb)   { (void)sb; }

static int msg_reserve(SizeBuf *sb, int n)
{
    if (sb == NULL || sb->base == NULL || n < 0 || n > sb->cap - sb->len) {
        if (sb != NULL)
            sb->overflow = 1;
        return 0;
    }
    return 1;
}

static int msg_need(SizeBuf *sb, int n)
{
    if (sb == NULL)
        return 0;
    if (sb->poisoned || n < 0 || n > sb->len - sb->readPos) {
        sb->underread = 1;
        sb->poisoned = 1;       /* all further reads fail (retail cursize=0) */
        return 0;
    }
    return 1;
}

/* AngleNormalizeRadians: reduce to [-pi, pi). */
static float msg_angle_norm(float a)
{
    if (a != a || a > 1.0e30f || a < -1.0e30f)
        return 0.0f;                   /* NaN/inf: no meaningful angle */
    a = fmodf(a + 3.14159265358979f, 6.28318530717959f);
    if (a < 0.0f)
        a += 6.28318530717959f;
    return a - 3.14159265358979f;
}

void Msg_WriteByte(SizeBuf *sb, int v)
{
    if (!msg_reserve(sb, 1)) return;
    sb->base[sb->len++] = (uint8_t)v;
}

void Msg_WriteShort(SizeBuf *sb, int v)
{
    uint16_t u = (uint16_t)v;
    if (!msg_reserve(sb, 2)) return;
    sb->base[sb->len++] = (uint8_t)u;
    sb->base[sb->len++] = (uint8_t)(u >> 8);
}

void Msg_WriteLong(SizeBuf *sb, int32_t v)
{
    uint32_t u = (uint32_t)v;
    if (!msg_reserve(sb, 4)) return;
    sb->base[sb->len++] = (uint8_t)u;
    sb->base[sb->len++] = (uint8_t)(u >> 8);
    sb->base[sb->len++] = (uint8_t)(u >> 16);
    sb->base[sb->len++] = (uint8_t)(u >> 24);
}

void Msg_WriteFloat(SizeBuf *sb, float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    Msg_WriteLong(sb, (int32_t)u);
}

void Msg_WriteString(SizeBuf *sb, const char *s)
{
    int n = (s != NULL) ? (int)strlen(s) + 1 : 1;
    if (!msg_reserve(sb, n)) return;
    if (s != NULL)
        memcpy(sb->base + sb->len, s, (size_t)n);
    else
        sb->base[sb->len] = 0;
    sb->len += n;
}

void Msg_WriteBuf(SizeBuf *sb, const void *data, int len)
{
    if (len <= 0) return;
    if (data == NULL || !msg_reserve(sb, len)) return;
    memcpy(sb->base + sb->len, data, (size_t)len);
    sb->len += len;
}

/*
 * How retail makes a byte of a float. 0x43e510 is `fistp`, which rounds to the nearest even
 * integer. In front of it 0x42ba00, 0x42baa0, 0x42baf0, 0x42bb40 and 0x42b730 call 0x4ad270,
 * the C library's floor(), so there the conversion is exact and the byte is the floor. Only
 * the one-byte angle 0x42b6e0 has no floor and really rounds. The recordings agree: the
 * fraction byte of 6642 entity messages is the floor each time, the nearest half the time.
 */
static int msg_floor(double v)
{
    int i;
    if (!(v > -2147483647.0 && v < 2147483647.0))
        return 0;                           /* what fistp leaves in the low dword of an overflow */
    i = (int)v;
    return i - (v < (double)i);
}

static int msg_nearest_even(double v)
{
    int    i = msg_floor(v);
    double d = v - (double)i;
    return i + (d > 0.5 || (d == 0.5 && (i & 1) != 0));
}

void Msg_WriteAngle(SizeBuf *sb, float radians)
{
    double v = ((double)msg_angle_norm(radians) + 3.1415927f) * 40.58451f;
    Msg_WriteByte(sb, msg_nearest_even(v));   /* 0x42b709: the only one without the floor */
}

void Msg_WriteAngle16(SizeBuf *sb, float radians)
{
    double v = ((double)msg_angle_norm(radians) + 3.1415927f) * 40.58451f;
    int    whole = msg_floor(v);
    int    frac  = msg_floor(((double)(float)v - whole) * 256.0);
    Msg_WriteByte(sb, whole);
    Msg_WriteByte(sb, frac);
}

void Msg_WriteI8(SizeBuf *sb, float f) { Msg_WriteByte(sb, msg_floor(f)); }
void Msg_WriteFrac8(SizeBuf *sb, float f) { Msg_WriteByte(sb, msg_floor((double)f * 255.0)); }
void Msg_WriteRatio8(SizeBuf *sb, float f, float scale)
{
    Msg_WriteByte(sb, msg_floor((double)f / scale));
}
void Msg_WriteF16(SizeBuf *sb, float f)
{
    int whole = msg_floor(f);
    Msg_WriteByte(sb, whole);
    Msg_WriteByte(sb, msg_floor(((double)f - whole) * 256.0));
}

int Msg_ReadByte(SizeBuf *sb)
{
    if (!msg_need(sb, 1)) return 0;
    return sb->base[sb->readPos++];
}

int Msg_ReadShort(SizeBuf *sb)
{
    uint16_t u;
    if (!msg_need(sb, 2)) return 0;
    u = (uint16_t)(sb->base[sb->readPos] |
                   ((uint16_t)sb->base[sb->readPos + 1] << 8));
    sb->readPos += 2;
    return (int)(int16_t)u;
}

int32_t Msg_ReadLong(SizeBuf *sb)
{
    uint32_t u;
    if (!msg_need(sb, 4)) return 0;
    u = (uint32_t)sb->base[sb->readPos] |
        ((uint32_t)sb->base[sb->readPos + 1] << 8) |
        ((uint32_t)sb->base[sb->readPos + 2] << 16) |
        ((uint32_t)sb->base[sb->readPos + 3] << 24);
    sb->readPos += 4;
    return (int32_t)u;
}

float Msg_ReadFloat(SizeBuf *sb)
{
    int32_t i = Msg_ReadLong(sb);
    float   f;
    memcpy(&f, &i, sizeof f);
    return f;
}

int Msg_ReadString(SizeBuf *sb, char *out, int cap)
{
    int n = 0;
    if (sb == NULL || out == NULL || cap < 1 || !msg_need(sb, 1)) {
        if (sb != NULL) { sb->underread = 1; sb->poisoned = 1; }
        if (out != NULL && cap > 0) out[0] = '\0';
        return 0;
    }
    while (sb->readPos < sb->len) {
        char c = (char)sb->base[sb->readPos++];
        if (n + 1 < cap) out[n++] = c;
        if (c == '\0') {
            out[n] = '\0';
            return 1;
        }
    }
    out[0] = '\0';                    /* no NUL: fail with an empty result */
    sb->underread = 1;
    sb->poisoned = 1;                  /* retail MSG_RSTR fails on no NUL */
    return 0;
}

int Msg_ReadBuf(SizeBuf *sb, void *out, int len)
{
    if (sb != NULL && sb->poisoned)
        return 0;
    if (len <= 0) return 1;
    if (out == NULL || !msg_need(sb, len)) return 0;
    memcpy(out, sb->base + sb->readPos, (size_t)len);
    sb->readPos += len;
    return 1;
}

float Msg_ReadAngle(SizeBuf *sb)
{
    int b;
    if (!msg_need(sb, 1))
        return 0.0f;                   /* retail MSG_RA returns 0 on failure */
    b = Msg_ReadByte(sb);
    return (float)b * (6.28318530717959f / 255.0f) - 3.14159265358979f;
}

float Msg_ReadAngle16(SizeBuf *sb)
{
    int whole = Msg_ReadByte(sb);
    int frac  = Msg_ReadByte(sb);
    return ((float)whole + (float)frac / 256.0f) / 40.58451f - 3.14159265358979f;
}

/* The retail readers zero-extend the stored byte (& 0xFF + fildl), even though
 * the writers truncate to a signed char. Reproduce the asymmetry. */
float Msg_ReadI8(SizeBuf *sb)     { return (float)Msg_ReadByte(sb); }
float Msg_ReadFrac8(SizeBuf *sb)  { return (float)Msg_ReadByte(sb) / 255.0f; }
float Msg_ReadRatio8(SizeBuf *sb, float scale)
{
    return (float)Msg_ReadByte(sb) * scale;
}
float Msg_ReadF16(SizeBuf *sb)
{
    int whole = Msg_ReadByte(sb);      /* zero-extended (retail) */
    int frac  = Msg_ReadByte(sb);
    return (float)whole + (float)frac / 256.0f;
}
