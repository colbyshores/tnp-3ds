/*
 * net_message.c — see net_message.h.
 *
 * Provenance: original.
 */
#include "net/net_message.h"

#include <math.h>
#include <string.h>

#include "net/sizebuf.h"

static SizeBuf begin(uint8_t *out, int type)
{
    SizeBuf b;

    Msg_Init(&b, out, NET_STATE_BYTES);
    Msg_WriteByte(&b, type);
    return b;
}

static int done(const SizeBuf *b) { return b->overflow ? 0 : b->len; }

/* 1 = a message of this type; the reader stands behind the type. The buffer is only read, but its type is not const. */
static int open(SizeBuf *b, const uint8_t *data, int size, int type)
{
    if (size < 1 || size > NET_STATE_BYTES || data[0] != type)
        return 0;
    memset(b, 0, sizeof *b);
    b->base = (uint8_t *)(uintptr_t)data;
    b->cap = b->len = size;
    b->readPos = 1;
    return 1;
}

static int all_read(const SizeBuf *b) { return !b->underread && !b->poisoned && b->readPos == b->len; }

static int sane(float f) { return isfinite(f) && fabsf(f) <= 1e6f; }

/* A name of plain letters that ends within `cap`: it goes to the screen, and a map's into a path. */
static int text(SizeBuf *b, char *out, int cap, int path)
{
    const int left = b->len - b->readPos;
    int       i;

    memset(out, 0, (size_t)cap);
    for (i = 0; i < left && b->base[b->readPos + i] != 0u; i++) ;
    if (i >= left || i >= cap || !Msg_ReadString(b, out, cap))
        return 0;
    for (i = 0; out[i] != '\0'; i++) {
        const char c = out[i];

        if (path ? !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') : c < ' ' || c > '~')
            return 0;
    }
    return !path || i > 0;
}

int NetMsg_WriteInput(uint8_t *out, const NetMsgInput *m)
{
    SizeBuf b = begin(out, NETMSG_INPUT);
    int     i, k;

    if (m->commands < 0 || m->commands > NETMSG_COMMANDS || m->number < (uint32_t)m->commands)
        return 0;
    Msg_WriteByte(&b, m->epoch);
    Msg_WriteByte(&b, m->commands | (m->heard ? 0x80 : 0));
    Msg_WriteShort(&b, m->have);
    Msg_WriteLong(&b, (int32_t)m->bits);
    Msg_WriteLong(&b, (int32_t)m->number);
    for (i = 0; i < m->commands; i++) {
        const NetCommand *c = &m->command[i];
        unsigned          which = 0u;

        for (k = 0; k < NETCMD_AXES; k++) {
            if (!sane(c->axis[k]))
                return 0;
            which |= c->axis[k] != 0.0f ? 1u << k : 0u;
        }
        which |= c->flags != 0u ? 1u << 14 : 0u;
        which |= c->impulse != 0u ? 1u << 15 : 0u;
        Msg_WriteShort(&b, (int)which);
        Msg_WriteByte(&b, c->ms);
        for (k = 0; k < NETCMD_AXES; k++)
            if (which >> k & 1u)
                Msg_WriteFloat(&b, c->axis[k]);
        if (c->flags != 0u)   Msg_WriteLong(&b, (int32_t)c->flags);
        if (c->impulse != 0u) Msg_WriteByte(&b, c->impulse);
    }
    return done(&b);
}

int NetMsg_ReadInput(const uint8_t *data, int size, NetMsgInput *m)
{
    SizeBuf b;
    int     i, k, n;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_INPUT))
        return 0;
    m->epoch = (uint8_t)Msg_ReadByte(&b);
    n = Msg_ReadByte(&b);
    m->heard = (uint8_t)(n >> 7);
    m->commands = n & 0x7f;
    m->have = (uint16_t)Msg_ReadShort(&b);
    m->bits = (uint32_t)Msg_ReadLong(&b);
    m->number = (uint32_t)Msg_ReadLong(&b);
    if (b.underread || m->commands > NETMSG_COMMANDS || m->number < (uint32_t)m->commands)
        return 0;
    for (i = 0; i < m->commands; i++) {
        NetCommand    *c = &m->command[i];
        const unsigned which = (unsigned)Msg_ReadShort(&b) & 0xffffu;

        c->ms = (uint8_t)Msg_ReadByte(&b);
        if ((which & 0x3fffu) >> NETCMD_AXES != 0u || c->ms == 0u)
            return 0;
        for (k = 0; k < NETCMD_AXES; k++)
            if (which >> k & 1u) {
                c->axis[k] = Msg_ReadFloat(&b);
                if (!sane(c->axis[k]))
                    return 0;
            }
        if (which >> 14 & 1u) c->flags = (uint32_t)Msg_ReadLong(&b);
        if (which >> 15 & 1u) c->impulse = (uint8_t)Msg_ReadByte(&b);
    }
    return all_read(&b);
}

int NetMsg_WriteEvents(uint8_t *out, const NetMsgEvents *m)
{
    SizeBuf b = begin(out, NETMSG_EVENTS);

    if (m->bytes == NULL || m->size <= 0 || m->size > NETMSG_EVENT_BYTES || m->time == 0u)
        return 0;
    Msg_WriteByte(&b, m->epoch);
    Msg_WriteLong(&b, (int32_t)m->time);
    Msg_WriteBuf(&b, m->bytes, m->size);
    return done(&b);
}

int NetMsg_ReadEvents(const uint8_t *data, int size, NetMsgEvents *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_EVENTS))
        return 0;
    m->epoch = (uint8_t)Msg_ReadByte(&b);
    m->time = (uint32_t)Msg_ReadLong(&b);
    m->size = b.len - b.readPos;
    m->bytes = data + b.readPos;
    return !b.underread && m->time != 0u && m->size > 0;
}

int NetMsg_WriteHello(uint8_t *out, const NetMsgHello *m)
{
    SizeBuf b = begin(out, NETMSG_HELLO);

    if (memchr(m->name, 0, sizeof m->name) == NULL)
        return 0;
    Msg_WriteShort(&b, m->protocol);
    Msg_WriteLong(&b, (int32_t)m->scripts);
    Msg_WriteByte(&b, m->team);
    Msg_WriteString(&b, m->name);
    return done(&b);
}

int NetMsg_ReadHello(const uint8_t *data, int size, NetMsgHello *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_HELLO))
        return 0;
    m->protocol = (uint16_t)Msg_ReadShort(&b);
    m->scripts = (uint32_t)Msg_ReadLong(&b);
    m->team = (uint8_t)Msg_ReadByte(&b);
    return !b.underread && m->team < 4u && text(&b, m->name, NETMSG_NAME, 0) && all_read(&b);
}

int NetMsg_WriteWelcome(uint8_t *out, const NetMsgWelcome *m)
{
    SizeBuf b = begin(out, NETMSG_WELCOME);

    Msg_WriteShort(&b, m->protocol);
    Msg_WriteLong(&b, (int32_t)m->scripts);
    Msg_WriteByte(&b, m->client);
    return done(&b);
}

int NetMsg_ReadWelcome(const uint8_t *data, int size, NetMsgWelcome *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_WELCOME))
        return 0;
    m->protocol = (uint16_t)Msg_ReadShort(&b);
    m->scripts = (uint32_t)Msg_ReadLong(&b);
    m->client = (uint8_t)Msg_ReadByte(&b);
    return all_read(&b) && m->client < NET_STATE_CLIENTS;
}

int NetMsg_WriteLevel(uint8_t *out, const NetMsgLevel *m)
{
    SizeBuf b = begin(out, NETMSG_LEVEL);
    int     i;

    if (m->rules < 0 || m->rules > NETMSG_RULES || memchr(m->name, 0, sizeof m->name) == NULL)
        return 0;
    Msg_WriteByte(&b, m->epoch);
    Msg_WriteLong(&b, (int32_t)m->map);
    Msg_WriteByte(&b, m->rules);
    for (i = 0; i < m->rules; i++) {
        if (!sane(m->rule[i]))
            return 0;
        Msg_WriteFloat(&b, m->rule[i]);
    }
    Msg_WriteString(&b, m->name);
    return done(&b);
}

int NetMsg_ReadLevel(const uint8_t *data, int size, NetMsgLevel *m)
{
    SizeBuf b;
    int     i;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_LEVEL))
        return 0;
    m->epoch = (uint8_t)Msg_ReadByte(&b);
    m->map = (uint32_t)Msg_ReadLong(&b);
    m->rules = Msg_ReadByte(&b);
    if (b.underread || m->rules > NETMSG_RULES)
        return 0;
    for (i = 0; i < m->rules; i++) {
        m->rule[i] = Msg_ReadFloat(&b);
        if (!sane(m->rule[i]))
            return 0;
    }
    return text(&b, m->name, NETMSG_MAP, 1) && all_read(&b);
}

int NetMsg_WriteReady(uint8_t *out, const NetMsgReady *m)
{
    SizeBuf b = begin(out, NETMSG_READY);

    Msg_WriteByte(&b, m->epoch);
    Msg_WriteLong(&b, (int32_t)m->map);
    return done(&b);
}

int NetMsg_ReadReady(const uint8_t *data, int size, NetMsgReady *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_READY))
        return 0;
    m->epoch = (uint8_t)Msg_ReadByte(&b);
    m->map = (uint32_t)Msg_ReadLong(&b);
    return all_read(&b);
}

int NetMsg_WriteOwn(uint8_t *out, const NetMsgOwn *m)
{
    SizeBuf b = begin(out, NETMSG_OWN);
    int     i;

    Msg_WriteByte(&b, m->epoch);
    Msg_WriteLong(&b, (int32_t)m->time);
    Msg_WriteLong(&b, (int32_t)m->input);
    Msg_WriteFloat(&b, m->clock);
    for (i = 0; i < 3; i++) Msg_WriteFloat(&b, m->at[i]);
    for (i = 0; i < 3; i++) Msg_WriteFloat(&b, m->speed[i]);
    Msg_WriteFloat(&b, m->yaw);
    return done(&b);
}

int NetMsg_ReadOwn(const uint8_t *data, int size, NetMsgOwn *m)
{
    SizeBuf b;
    int     i, ok;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_OWN))
        return 0;
    m->epoch = (uint8_t)Msg_ReadByte(&b);
    m->time = (uint32_t)Msg_ReadLong(&b);
    m->input = (uint32_t)Msg_ReadLong(&b);
    m->clock = Msg_ReadFloat(&b);
    for (i = 0; i < 3; i++) m->at[i] = Msg_ReadFloat(&b);
    for (i = 0; i < 3; i++) m->speed[i] = Msg_ReadFloat(&b);
    m->yaw = Msg_ReadFloat(&b);
    ok = all_read(&b) && m->time != 0u && sane(m->clock) && m->clock >= 0.0f && sane(m->yaw) && fabsf(m->yaw) < 1000.0f;
    for (i = 0; i < 3; i++)
        ok = ok && sane(m->at[i]) && sane(m->speed[i]) && fabsf(m->speed[i]) <= 10000.0f;
    return ok;
}

int NetMsg_WriteAsk(uint8_t *out, const NetMsgAsk *m)
{
    SizeBuf b = begin(out, NETMSG_ASK);

    Msg_WriteByte(&b, m->what);
    Msg_WriteShort(&b, m->value);
    return done(&b);
}

int NetMsg_ReadAsk(const uint8_t *data, int size, NetMsgAsk *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_ASK))
        return 0;
    m->what = (uint8_t)Msg_ReadByte(&b);
    m->value = (int16_t)Msg_ReadShort(&b);
    return all_read(&b) && m->what < NETASK_COUNT;
}

int NetMsg_WriteSay(uint8_t *out, const NetMsgSay *m)
{
    SizeBuf b = begin(out, NETMSG_SAY);

    if (memchr(m->text, 0, sizeof m->text) == NULL)
        return 0;
    Msg_WriteByte(&b, m->team);
    Msg_WriteString(&b, m->text);
    return done(&b);
}

/* Plain letters only, and not nothing but spaces. Nobody makes a command, a path or a format of them. */
int NetMsg_ReadSay(const uint8_t *data, int size, NetMsgSay *m)
{
    SizeBuf b;

    memset(m, 0, sizeof *m);
    if (!open(&b, data, size, NETMSG_SAY))
        return 0;
    m->team = (uint8_t)Msg_ReadByte(&b);
    return m->team < 2u && text(&b, m->text, NETMSG_SAID, 0) && all_read(&b) && m->text[strspn(m->text, " ")] != '\0';
}
