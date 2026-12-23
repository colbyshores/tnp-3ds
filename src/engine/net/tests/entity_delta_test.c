/* entity_delta_test.c — mask selection, wire encodings, remove and asymmetry.
 * Provenance: original. */
#include "net/entity_delta.h"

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

#define F(e, off) Entity_GetFloat((e), (unsigned)((off) / 4))
#define I(e, off) Entity_GetInt((e), (unsigned)((off) / 4))
static void set_f(Entity *e, int off, float v) { Entity_SetFloat(e, (unsigned)(off / 4), v); }
static void set_i(Entity *e, int off, int v) { Entity_SetInt(e, (unsigned)(off / 4), v); }
static void set16(Entity *e, int off, int v)
{
    int32_t old = I(e, off);
    set_i(e, off, (int)(((uint32_t)old & 0xFFFF0000u) | ((uint32_t)v & 0xFFFFu)));
}
static int nearf(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static uint32_t one_write(Entity *cur, NetEntityBaseline *base, uint8_t *buf,
                          int cap, int *len, int is_own, float eps)
{
    SizeBuf sb;
    NetEntityBaseline pre = *base;
    Msg_Init(&sb, buf, cap);
    uint32_t mask = NetEntityDelta_Write(&sb, 9, cur, base, is_own, eps, 0, 0.0f);
    *len = sb.len;
    (void)pre;
    return mask;
}

int main(void)
{
    Entity cur, dst;
    NetEntityBaseline base, pre;
    uint8_t buf[256];
    SizeBuf sb;
    uint32_t mask;
    int len, idx, i;

    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);

    /* Unchanged. */
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check(mask == 0 && len == 6, "unchanged writes mask 0 and index only");

    /* Yaw byte, round-trip. */
    Entity_Init(&dst);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_f(&cur, 0xa4, 0.5f);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0x80 && sb.len == 7, "yaw change writes one angle byte");
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &dst, &pre) == 1 && idx == 9,
          "read returns index");
    check(nearf(F(&dst, 0xa4), 0.5f, 0.03f), "yaw round-trips within angle precision");

    /* Polyobj: 16-bit angles and the precision bit. */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, Entity_Flags(&cur) | 0x8000);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_f(&cur, 0xa4, 1.0f);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check((mask & (0x80u | 0x80000000u)) == (0x80u | 0x80000000u) && sb.len == 8,
          "polyobj yaw uses angle16 and sets the precision flag");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &dst, &pre) == 1 &&
          nearf(F(&dst, 0xa4), 1.0f, 0.0002f), "angle16 round-trips");

    /* Origin threshold. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    set_f(&cur, 0x68, F(&cur, 0x68) + 0.5f);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check((mask & 0x2u) == 0, "origin below epsilon is not sent");
    set_f(&cur, 0x68, F(&cur, 0x68) + 2.0f);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check((mask & 0x2u) != 0 && len == 10, "origin above epsilon sends a float");

    /* Radius I8 vs float pair. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_f(&cur, 0xdc, 300.0f);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check((mask & (0x400u | 0x400000u)) == (0x400u | 0x400000u), "radius > 255 uses floats");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(nearf(F(&dst, 0xdc), 300.0f, 0.001f), "float radius round-trips");

    /* scale-z outside [0,1] uses float. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_f(&cur, 0xe4, 2.0f);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check((mask & (0x800u | 0x800000u)) == (0x800u | 0x800000u), "scale-z > 1 uses float");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(nearf(F(&dst, 0xe4), 2.0f, 0.001f), "float scale-z round-trips");

    /* Frame byte: (sub << 3) | (frame & 7). */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_i(&cur, 0x130, 5);
    set_i(&cur, 0x170, (I(&cur, 0x170) & ~0xFF) | 3);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0x2000u && buf[6] == (uint8_t)((3 << 3) | 5), "frame byte packs sub and frame");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(I(&dst, 0x130) == 5 && (I(&dst, 0x170) & 0xFF) == 3, "frame/sub round-trip");

    /* Flag byte round-trip. */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, 0x88000000u);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    Entity_SetFlags(&cur, (Entity_Flags(&cur) & ~0xFFu) | 0x12u);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0x01000000u && sb.len == 7, "only flag byte 0 is sent");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(Entity_Flags(&dst) == 0x88000012u, "flag byte round-trips");

    /* Byte-3 read-back (bit 24, with bit 27 clear). */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, 0x80000000u);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    Entity_SetFlags(&cur, 0x81000000u);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0x08000000u && sb.len == 7, "byte 3 emits one byte");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &dst, &pre) == 1 &&
          Entity_Flags(&dst) == 0x81000000u, "byte 3 round-trips");

    /* Flag bytes 1 and 2 in one record. */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, 0x88000000u);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    Entity_SetFlags(&cur, (Entity_Flags(&cur) & ~0x00FFFF00u) | 0x00112200u);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == (0x02000000u | 0x04000000u) && sb.len == 8,
          "flag bytes 1 and 2 are both sent");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(Entity_Flags(&dst) == 0x88112200u, "flag bytes 1/2 round-trip");

    /* Flag byte and the one-shot bit 27 clear. */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, 0x88000000u);          /* in-use + bit27 */
    NetBaseline_FromEntity(&base, &cur);
    base.flags = 0x80000000u;                     /* baseline lacks bit27 */
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check((mask & 0x08000000u) != 0, "spawned bit is sent");
    check((Entity_Flags(&cur) & 0x08000000u) == 0 && (base.flags & 0x08000000u) == 0,
          "bit 27 cleared in actor and baseline after send");

    /* Bit 27 also goes when only another flag byte was sent (0x47acd4). */
    Entity_Init(&cur);
    Entity_SetFlags(&cur, 0x88000001u);
    NetBaseline_FromEntity(&base, &cur);
    base.flags = 0x88000000u;
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0x01000000u && Entity_Flags(&cur) == 0x80000001u && base.flags == 0x80000001u,
          "bit 27 cleared after a change of flag byte 0");
    Entity_SetFlags(&cur, 0x88000001u);
    base.flags = 0x88000001u;
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 0 && Entity_Flags(&cur) == 0x88000001u, "but not while the flag word is unchanged");

    /* Half steps of +0x18c go to the even neighbour, and the next delta is quiet. */
    for (i = 0; i < 3; i++) {
        static const float in[3] = { 2.5f, 3.5f, -2.5f }, want[3] = { 2.0f, 4.0f, -2.0f };
        Entity_Init(&cur);
        NetBaseline_FromEntity(&base, &cur);
        pre = base;
        set_f(&cur, 0x18c, in[i]);
        Msg_Init(&sb, buf, sizeof buf);
        NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
        Entity_Init(&dst);
        Msg_StartRead(&sb);
        NetEntityDelta_Read(&sb, &idx, &dst, &pre);
        check(F(&dst, 0x18c) == want[i], "+0x18c rounds half to even");
    }

    /* Shorts at +0x18c and +0x1b8. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_f(&cur, 0x18c, 1234.75f);
    set16(&cur, 0x1b8, -7);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    check((mask & 0x40000000u) && (mask & 0x20000000u), "both shorts selected");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    NetEntityDelta_Read(&sb, &idx, &dst, &pre);
    check(F(&dst, 0x18c) == 1235.0f, "+0x18c is a float sent as the nearest short");
    check((int16_t)((uint32_t)I(&dst, 0x1b8) & 0xFFFF) == -7, "+0x1b8 round-trip");

    /* Ownership marker. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    set_f(&cur, 0xa4, 0.25f);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 1, 1.0f);
    check((mask & 0x200u) != 0, "ownership marker set for own entity");

    /* Remove: mask 1, no payload; reader resets defaults. */
    Entity_Init(&cur);
    Entity_AndFlags(&cur, ~0x80000000u);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 4, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(mask == 1u && sb.len == 6, "remove record has no payload");
    Entity_Init(&dst);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &dst, &base) == 1 && idx == 4, "remove reads");
    check(base.origin[0] == 0.0f && base.flags == 0 && base.scale[2] == 0.5f,
          "remove resets the writer baseline");
    check(base.origin[0] == 0.0f, "remove resets the reader baseline");
    check(F(&dst, 0xe4) == 0.5f && F(&dst, 0x124) == 1.0f && F(&dst, 0x128) == 1.0f &&
          (int16_t)((uint32_t)I(&dst, 0x1b8) & 0xFFFF) == -1, "remove defaults applied");
    check(F(&dst, 0x68) == 0.0f && Entity_Flags(&dst) == 0, "remove zeroes the record");

    /* Sub-epsilon drift is retained for the last-sent comparison. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    for (i = 0; i < 2; i++) {
        set_f(&cur, 0x68, F(&cur, 0x68) + 0.5f);
        mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
        check((mask & 0x2u) == 0 && base.origin[0] == 0.0f,
              "sub-epsilon drift sends nothing and leaves the baseline");
    }
    set_f(&cur, 0x68, F(&cur, 0x68) + 0.5f);   /* total 1.5 > eps */
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check((mask & 0x2u) != 0 && base.origin[0] == 1.5f, "accumulated drift is sent");

    /* Frame baseline stores the wire-truncated values. */
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    set_i(&cur, 0x130, 13);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check(mask == 0x2000u && base.frame == 5, "frame baseline truncates to 3 bits");
    set_i(&cur, 0x130, 21);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check(mask == 0, "same truncated frame does not resend");

    /* Sub-index is truncated to 5 bits on the wire and in the baseline. */
    Entity_Init(&cur);
    set_i(&cur, 0x170, 0x3F);
    NetBaseline_FromEntity(&base, &cur);
    check(base.sub == 0x1F, "baseline from entity truncates sub to 5 bits");
    set_i(&cur, 0x130, 4);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check(mask == 0x2000u && base.sub == 0x1F, "sub sends truncated");
    set_i(&cur, 0x170, 0x1F);
    mask = one_write(&cur, &base, buf, sizeof buf, &len, 0, 1.0f);
    check(mask == 0, "same truncated sub does not resend");

    /* Reader-only velocity (0x10) is consumed, and alignment survives. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x10u | 0x80u);
    Msg_WriteShort(&sb, 3);
    Msg_WriteShort(&sb, 11);
    Msg_WriteShort(&sb, -22);
    Msg_WriteShort(&sb, 33);
    Msg_WriteAngle(&sb, 0.75f);
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &cur, &base) == 1 && idx == 3, "velocity packet reads");
    check(base.velocity[0] == 11.0f && base.velocity[1] == -22.0f && base.velocity[2] == 33.0f,
          "velocity shorts land in the baseline");
    check(nearf(F(&cur, 0xa4), 0.75f, 0.03f), "yaw after velocity stays aligned");

    /* A truncated record rolls back. */
    Entity_Init(&cur);
    set_f(&cur, 0xa4, 0.1f);
    NetBaseline_FromEntity(&base, &cur);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x80);
    Msg_WriteShort(&sb, 1);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &cur, &base) == 0 && F(&cur, 0xa4) == 0.1f,
          "underread leaves the entity untouched");

    /* Index extremes. */
    for (int ix = 0; ix <= 511; ix += 511) {
        Entity_Init(&cur);
        NetBaseline_FromEntity(&base, &cur);
        set_f(&cur, 0xa4, 0.3f);
        Msg_Init(&sb, buf, sizeof buf);
        NetEntityDelta_Write(&sb, ix, &cur, &base, 0, 1.0f, 0, 0.0f);
        Msg_StartRead(&sb);
        check(NetEntityDelta_Read(&sb, &idx, &cur, &base) == 1 && idx == ix,
              ix == 0 ? "index 0 round-trips" : "index 511 round-trips");
    }

    /* 0x8000 is a long between +0x18c and +0x1b8 that the reader drops (0x41b8d0). */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteLong(&sb, 0x40000000 | 0x8000 | 0x20000000);
    Msg_WriteShort(&sb, 1);
    Msg_WriteShort(&sb, 77);
    Msg_WriteLong(&sb, 0x12345678);
    Msg_WriteShort(&sb, 5);
    Msg_StartRead(&sb);
    check(NetEntityDelta_Read(&sb, &idx, &dst, &base) == 1 && sb.readPos == sb.len &&
          F(&dst, 0x18c) == 77.0f && (int16_t)I(&dst, 0x1b8) == 5,
          "mask 0x8000 skips a long at its retail position");

    /* An empty slot, and the counter as an int in steps of 16. */
    NetEntityDelta_Defaults(&dst);
    check(F(&dst, 0xdc) == 2.0f && F(&dst, 0xe0) == 2.0f && F(&dst, 0xe4) == 0.5f &&
          F(&dst, 0x124) == 1.0f && (int16_t)I(&dst, 0x1b8) == -1,
          "empty slot has the 0x416f60 defaults");
    Entity_Init(&cur);
    NetBaseline_FromEntity(&base, &cur);
    pre = base;
    set_i(&cur, 0x14c, 100);
    Msg_Init(&sb, buf, sizeof buf);
    mask = NetEntityDelta_Write(&sb, 9, &cur, &base, 0, 1.0f, 0, 0.0f);
    Msg_StartRead(&sb);
    check(mask == 0x4000u && NetEntityDelta_Read(&sb, &idx, &dst, &pre) == 1 &&
          I(&dst, 0x14c) == 96, "+0x14c is an int sent in steps of 16");

    /* The server's actor survives its own remove record. */
    Entity_Init(&cur);
    Entity_AndFlags(&cur, ~0x80000000u);
    set_f(&cur, 0x68, 640.0f);
    Msg_Init(&sb, buf, sizeof buf);
    NetEntityDelta_Write(&sb, 4, &cur, &base, 0, 1.0f, 0, 0.0f);
    check(F(&cur, 0x68) == 640.0f && base.origin[0] == 0.0f && base.radius == 2.0f,
          "remove resets the client's mirror, not the actor");

    printf("\nentity_delta: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
