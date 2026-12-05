/*
 * dispatch.c — the server->client dispatch subset (netcode.md §7.1).
 */
#include "net/dispatch.h"

#include <string.h>

void NetDispatch_Init(NetDispatch *d, EntityPool *pool,
                      NetEntityBaseline *baselines)
{
    if (d == NULL)
        return;
    memset(d, 0, sizeof *d);
    d->pool = pool;
    d->baselines = baselines;
    d->lastEntityCount = 0;
    d->lastType = 0;
    NetStat_Init(&d->stat);
}

/*
 * Types recognized by retail CL_HandleMsgs whose handlers need an unported
 * subsystem (player-name table, welcome/player records, particles, sound,
 * stat-down, score, HUD text, player-info records, multi-transition, pulse) or
 * payload detail §7 does not pin. They are reported unimplemented and the buffer
 * is left untouched.
 */
static int known_unimplemented(int type)
{
    switch (type) {
    case 0x01: case 0x22: case 0x26: case 0x28: case 0x29: case 0x2b:
    case 0x2c: case 0x2e: case 0x31: case 0x32: case 0x36:
        return 1;
    default:
        return 0;
    }
}

static int handle_stat(NetDispatch *d, SizeBuf *sb)
{
    int rc = NetStat_Read(sb, &d->stat);
    return rc == 1 ? NET_DISPATCH_OK : (rc < 0 ? NET_DISPATCH_MALFORMED
                                               : NET_DISPATCH_SHORTREAD);
}

static int handle_entity(NetDispatch *d, SizeBuf *sb)
{
    int i, count;

    if (d->pool == NULL || d->baselines == NULL)
        return NET_DISPATCH_MALFORMED;
    (void)Msg_ReadByte(sb);              /* (seq << 2) | flags */
    count = Msg_ReadShort(sb);
    (void)Msg_ReadFrac8(sb);             /* interpolation fraction */
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (count < 0 || count > ENTITY_MAX_SLOTS)
        return NET_DISPATCH_MALFORMED;
    d->lastEntityCount = count;
    for (i = 0; i < count; i++) {
        const uint8_t *p = sb->base + sb->readPos;
        int idx, rc;

        if (sb->readPos + 6 > sb->len)
            return NET_DISPATCH_SHORTREAD;
        /* Peek the record index (mask u32, index s16) before applying so the
         * delta lands on the real entity, not a scratch copy. */
        idx = (int)(int16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8));
        if (idx < 0 || idx >= ENTITY_MAX_SLOTS)
            return NET_DISPATCH_MALFORMED;
        rc = NetEntityDelta_Read(sb, &idx, &d->pool->slots[idx],
                                 &d->baselines[idx]);
        if (rc != 1)
            return rc < 0 ? NET_DISPATCH_MALFORMED : NET_DISPATCH_SHORTREAD;
    }
    return NET_DISPATCH_OK;
}

/* 0x02 HNAME: MSG_RSTR host name -> bounded buffer (truncated). */
static int handle_hname(NetDispatch *d, SizeBuf *sb)
{
    if (!Msg_ReadString(sb, d->hostName, (int)sizeof d->hostName))
        return NET_DISPATCH_SHORTREAD;
    return NET_DISPATCH_OK;
}

/*
 * 0x21 KICK: MSG_RSTR reason -> bounded buffer. Retail also calls
 * CL_EndTransition(0), prints the reason and queues queuedemoloop/queuestart;
 * those are downstream effects on unported subsystems (transition state, the
 * console command buffer) and are deliberately NOT reproduced. We only store
 * the reason and record that a kick arrived.
 */
static int handle_kick(NetDispatch *d, SizeBuf *sb)
{
    if (!Msg_ReadString(sb, d->kickReason, (int)sizeof d->kickReason))
        return NET_DISPATCH_SHORTREAD;
    d->kicked = 1;
    return NET_DISPATCH_OK;
}

/* 0x23 PAUSE: no payload -> paused flag (retail CL_Pause is not ported). */
static int handle_pause(NetDispatch *d, SizeBuf *sb)
{
    d->paused = (int)Msg_ReadLong(sb);      /* writer MSG_WL(paused) */
    return NET_DISPATCH_OK;
}

/* 0x24 INFO: RSTR map, RL playerCount -> store. */
static int handle_info(NetDispatch *d, SizeBuf *sb)
{
    if (!Msg_ReadString(sb, d->mapName, (int)sizeof d->mapName))
        return NET_DISPATCH_SHORTREAD;
    d->playerCount = Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    return NET_DISPATCH_OK;
}

/*
 * 0x25 LITERAL: a single RSTR (writer 106040-106042). Retail feeds it to
 * Cbuf_InsertText (the console command buffer); executing console commands is a
 * downstream effect on an unported subsystem and is deliberately NOT
 * reproduced. We consume every RSTR and accumulate them into a bounded buffer,
 * counting how many were read.
 */
static int handle_literal(NetDispatch *d, SizeBuf *sb)
{
    d->literal[0] = '\0';
    d->literalCount = 0;
    if (!Msg_ReadString(sb, d->literal, (int)sizeof d->literal))
        return NET_DISPATCH_SHORTREAD;
    d->literalCount = 1;                    /* retail writer sends one RSTR */
    return NET_DISPATCH_OK;
}

/* 0x2a MUSIC: no payload -> music flag (retail audio start is not ported). */
static int handle_music(NetDispatch *d, SizeBuf *sb)
{
    d->music = (int)Msg_ReadLong(sb);       /* writer MSG_WL(song) */
    return NET_DISPATCH_OK;
}

/* 0x2f TRANSITION: RSTR map -> store (retail CL_EndTransition(1)/map load not ported). */
static int handle_transition(NetDispatch *d, SizeBuf *sb)
{
    if (!Msg_ReadString(sb, d->transitionMap, (int)sizeof d->transitionMap))
        return NET_DISPATCH_SHORTREAD;
    return NET_DISPATCH_OK;
}

/* 0x30 NEWLEVEL: RL,RL,RL,RSTR map -> store (retail map load + 0x44/0x4d reply not ported). */
static int handle_newlevel(NetDispatch *d, SizeBuf *sb)
{
    int i;

    for (i = 0; i < 3; i++) {
        d->newLevelArgs[i] = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    if (!Msg_ReadString(sb, d->newLevelMap, (int)sizeof d->newLevelMap))
        return NET_DISPATCH_SHORTREAD;
    return NET_DISPATCH_OK;
}

/* 0x33 SHOWSCORES: RC -> store (retail ShowScore/banner not ported). */
static int handle_showscores(NetDispatch *d, SizeBuf *sb)
{
    int v = Msg_ReadByte(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    d->showScores = v;
    return NET_DISPATCH_OK;
}

/* 0x34 PDDOPEN: RL -> store value. */
static int handle_pddopen(NetDispatch *d, SizeBuf *sb)
{
    int32_t v = Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    d->pddOpen = v;
    return NET_DISPATCH_OK;
}

/* 0x35 CANCELTRANS: no payload -> cancelTransition flag (retail CL_EndTransition(0) not ported). */
static int handle_canceltrans(NetDispatch *d, SizeBuf *sb)
{
    (void)sb;
    d->cancelTransition = 1;
    return NET_DISPATCH_OK;
}

int NetDispatch_ServerToClient(NetDispatch *d, SizeBuf *sb)
{
    NetDispatch tmp;
    int type, rc;

    if (d == NULL || sb == NULL)
        return NET_DISPATCH_MALFORMED;
    if (sb->len <= 0 || sb->readPos >= sb->len)
        return NET_DISPATCH_SHORTREAD;
    type = Msg_ReadByte(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;

    tmp = *d;                           /* commit only after the leftover check */
    switch (type) {
    case 0x02: rc = handle_hname(&tmp, sb); break;
    case 0x21: rc = handle_kick(&tmp, sb); break;
    case 0x23: rc = handle_pause(&tmp, sb); break;
    case 0x24: rc = handle_info(&tmp, sb); break;
    case 0x25: rc = handle_literal(&tmp, sb); break;
    case 0x27: rc = handle_stat(&tmp, sb); break;
    case 0x2a: rc = handle_music(&tmp, sb); break;
    case 0x2d: rc = handle_entity(&tmp, sb); break;
    case 0x2f: rc = handle_transition(&tmp, sb); break;
    case 0x30: rc = handle_newlevel(&tmp, sb); break;
    case 0x33: rc = handle_showscores(&tmp, sb); break;
    case 0x34: rc = handle_pddopen(&tmp, sb); break;
    case 0x35: rc = handle_canceltrans(&tmp, sb); break;
    case 0x43:                          /* empty arm (client never receives) */
        return sb->readPos == sb->len ? NET_DISPATCH_OK
                                      : NET_DISPATCH_MALFORMED;
    case 0x42:                          /* client-only JOINREQ */
        return NET_DISPATCH_UNIMPLEMENTED;
    default:
        return known_unimplemented(type) ? NET_DISPATCH_UNIMPLEMENTED
                                         : NET_DISPATCH_MALFORMED;
    }
    if (rc != NET_DISPATCH_OK)
        return rc;
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (sb->readPos != sb->len)
        return NET_DISPATCH_MALFORMED;
    tmp.lastType = type;
    *d = tmp;
    return NET_DISPATCH_OK;
}
