/*
 * demo.c — see demo.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see demo.h.
 */
#include "net/demo.h"

#include <string.h>

static uint32_t u32_at(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static float f32_at(const uint8_t *p)
{
    uint32_t u = u32_at(p);
    float    f;
    memcpy(&f, &u, sizeof f);
    return f;
}

int NetDemo_Open(NetDemo *d, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if (d == NULL)
        return 0;
    memset(d, 0, sizeof *d);
    if (p == NULL || len < NET_DEMO_HEADER_BYTES || memcmp(p, "VAMPDEMO", 9) != 0 ||
        f32_at(p + 12) != NET_DEMO_VERSION || u32_at(p + 16) != NET_DEMO_PROTOCOL)
        return 0;
    d->data = p;
    d->len = len;
    d->pos = NET_DEMO_HEADER_BYTES;
    d->startClock = f32_at(p + 20);
    return 1;
}

void NetDemo_Rewind(NetDemo *d)
{
    if (d != NULL && d->data != NULL)
        d->pos = NET_DEMO_HEADER_BYTES;
}

float NetDemo_NextTime(const NetDemo *d)
{
    if (d == NULL || d->data == NULL || d->len - d->pos < 8)
        return -1.0f;
    return f32_at(d->data + d->pos);
}

NetDemoStatus NetDemo_Next(NetDemo *d, NetDemoMessage *out)
{
    const uint8_t *p;
    uint32_t       len;
    size_t         left;

    if (d == NULL || d->data == NULL || out == NULL || d->pos == d->len)
        return NET_DEMO_END;
    left = d->len - d->pos;
    if (left < 8)
        return NET_DEMO_TRUNCATED;
    p = d->data + d->pos;
    len = u32_at(p + 4);
    if (len > NET_DEMO_MESSAGE_MAX)
        return NET_DEMO_TOO_LONG;
    if (left - 8 < len)
        return NET_DEMO_TRUNCATED;
    out->time = f32_at(p);
    p += 8;
    d->pos += 8 + (size_t)len;
    if (len < 2)
        return NET_DEMO_BAD_CLASS;
    out->msgClass = p[0];
    if (p[0] & 1u) {                         /* {seq, length} frame of a reliable send */
        if ((p[0] & 2u) || len < 1 + 6 + 2 || (p[7] & 1u))
            return NET_DEMO_BAD_CLASS;       /* bit 1: acknowledgement, no message */
        p += 7;
        len -= 7;
    }
    out->bytes = p + 1;
    out->len = (int)len - 1;
    out->type = out->bytes[0];
    return NET_DEMO_OK;
}

void NetDemo_MapName(const NetDemo *d, char *out, size_t cap)
{
    NetDemo        it;
    NetDemoMessage m;

    if (out == NULL || cap == 0)
        return;
    out[0] = '\0';
    if (d == NULL)
        return;
    it = *d;
    NetDemo_Rewind(&it);
    while (NetDemo_Next(&it, &m) == NET_DEMO_OK) {
        size_t i;
        if (m.type != 0x30)
            continue;
        for (i = 0; i + 1 < cap && 13 + (int)i < m.len && m.bytes[13 + i] != '\0'; i++)
            out[i] = (char)m.bytes[13 + i];  /* after the type and three longs */
        out[i] = '\0';
        return;
    }
}

int NetDemo_Dispatch(NetDispatch *disp, const NetDemoMessage *m)
{
    uint8_t copy[NET_DEMO_MESSAGE_MAX];
    SizeBuf sb;

    if (disp == NULL || m == NULL || m->bytes == NULL || m->len <= 0 ||
        m->len > (int)sizeof copy)
        return NET_DISPATCH_MALFORMED;
    memcpy(copy, m->bytes, (size_t)m->len);  /* the buffer type is not const */
    Msg_Init(&sb, copy, (int)sizeof copy);
    sb.len = m->len;
    return NetDispatch_ServerToClient(disp, &sb);
}
