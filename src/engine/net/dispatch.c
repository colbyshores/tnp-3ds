/*
 * dispatch.c — the server->client dispatch subset (netcode.md §7.1).
 *
 * Provenance: spec-derived (GPL v2 posture), see dispatch.h.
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
 * The §7.1 reader set is now fully pinned by CL_HandleMsgs @ 0x419f80 and its
 * per-type sub-readers, so every recognized type except the client-only 0x42
 * JOINREQ is parsed and stored below. Unknown types are malformed.
 *
 * Handlers that have a retail downstream effect also push a NetEvent (see the
 * NET_EVENT_* block in dispatch.h). They push into the caller's working copy,
 * so a message that fails the short-read or leftover check commits no event.
 */

static void event_init(NetEvent *ev, int type)
{
    memset(ev, 0, sizeof *ev);
    ev->type = type;
}

/* Append to the effects ring; a full ring drops the OLDEST event (disclosed). */
static void push_event(NetDispatch *d, const NetEvent *ev)
{
    int slot;
    if (d->evCount < NET_DISPATCH_EVENT_RING) {
        slot = (d->evHead + d->evCount) % NET_DISPATCH_EVENT_RING;
        d->evCount++;
    } else {
        slot = d->evHead;
        d->evHead = (d->evHead + 1) % NET_DISPATCH_EVENT_RING;
    }
    d->events[slot] = *ev;
}

int NetDispatch_TakeEvent(NetDispatch *d, NetEvent *out)
{
    if (d == NULL || out == NULL || d->evCount <= 0)
        return 0;
    *out = d->events[d->evHead];
    d->evHead = (d->evHead + 1) % NET_DISPATCH_EVENT_RING;
    d->evCount--;
    return 1;
}

int NetDispatch_EventCount(const NetDispatch *d)
{
    return (d == NULL) ? 0 : d->evCount;
}

/* Sign-extend a byte to the signed-char count semantics the retail readers use
 * ((int)(char)MSG_RC): a negative count means "no iterations". */
static int signed_char_count(int b)
{
    return (int)(int8_t)(uint8_t)b;
}

/*
 * 0x01 PNAME (CL_PlayerName @ 0x41ad90): RL playerId, RL value, RSTR name.
 * Retail stores the value to the player record +0xa4 only when it is not -1;
 * the player-record write is a downstream effect on an unported table and is
 * not reproduced — we store the parsed triple.
 */
static int handle_pname(NetDispatch *d, SizeBuf *sb)
{
    d->namePlayerId = Msg_ReadLong(sb);
    d->nameValue    = Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (!Msg_ReadString(sb, d->playerName, (int)sizeof d->playerName))
        return NET_DISPATCH_SHORTREAD;
    d->nameSeen = 1;
    return NET_DISPATCH_OK;
}

/*
 * 0x22 WELCOME (inline): RL header (retail reads and discards it), RL count,
 * then count x {RL id, RL a, RL b, RL c, RSTR name}. The four longs map to the
 * player record +0xa4/+0x3c/+0x34/+0xa4 slots in retail; the record write is not
 * reproduced. A count outside [0, MAX_PLAYERS] is rejected (retail would overrun
 * the 33-entry table).
 */
static int handle_welcome(NetDispatch *d, SizeBuf *sb)
{
    int i, count;

    d->welcomeHeader = Msg_ReadLong(sb);          /* discarded by retail */
    count = (int)Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (count < 0 || count > NET_DISPATCH_MAX_PLAYERS)
        return NET_DISPATCH_MALFORMED;
    for (i = 0; i < count; i++) {
        d->welcomeId[i] = Msg_ReadLong(sb);
        d->welcomeA[i]  = Msg_ReadLong(sb);
        d->welcomeB[i]  = Msg_ReadLong(sb);
        d->welcomeC[i]  = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
        if (!Msg_ReadString(sb, d->welcomeName[i], (int)sizeof d->welcomeName[i]))
            return NET_DISPATCH_SHORTREAD;
    }
    d->welcomeCount = count;
    d->welcomeSeen  = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_WELCOME);
        ev.i[0] = d->welcomeHeader;
        ev.count = count;
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/*
 * FUN_00487860 @ 0x487860 — the pinned PARTICLE trailing-block classifier.
 * Returns 1 (read 3 shorts), 0 (read nothing) or 2 (read 3 floats) for the
 * particle type byte. The switch is reproduced verbatim so the wire order is
 * determined, not guessed.
 */
static int particle_classify(int b)
{
    switch (b & 0xff) {
    case 0x00: case 0x0f: case 0x11: case 0x31:
        return 1;
    case 0x01: case 0x02: case 0x04: case 0x06:
    case 0x08: case 0x09: case 0x2e:
        return 0;
    default:
        return 2;
    }
}

/*
 * 0x26 PARTICLE (inline): RC type0, RC type1, RS x, RS y, RS z, RF f, then a
 * trailing block chosen by particle_classify(type0): 1 -> 3 x RS, 2 -> 3 x RF,
 * 0 -> nothing. The retail handler then calls the particle spawner
 * (FUN_004878f0), which is not ported; we only store the parsed fields.
 */
static int handle_particle(NetDispatch *d, SizeBuf *sb)
{
    int t0, t1, cls, i;

    t0 = Msg_ReadByte(sb);
    t1 = Msg_ReadByte(sb);
    d->particlePos[0] = (float)Msg_ReadShort(sb);
    d->particlePos[1] = (float)Msg_ReadShort(sb);
    d->particlePos[2] = (float)Msg_ReadShort(sb);
    d->particleF      = Msg_ReadFloat(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    cls = particle_classify(t0);
    d->particleExtraKind = cls;
    if (cls == 1) {
        for (i = 0; i < 3; i++)
            d->particleExtra[i] = (float)Msg_ReadShort(sb);
    } else if (cls == 2) {
        for (i = 0; i < 3; i++)
            d->particleExtra[i] = Msg_ReadFloat(sb);
    }
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    d->particleType0 = t0;
    d->particleType1 = t1;
    d->particleSeen  = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_PARTICLE);
        ev.i[0] = t0;
        ev.i[1] = t1;
        ev.f[0] = d->particlePos[0];
        ev.f[1] = d->particlePos[1];
        ev.f[2] = d->particlePos[2];
        ev.f[3] = d->particleF;
        ev.count = cls;
        if (cls == 1) {
            for (i = 0; i < 3; i++)
                ev.i[2 + i] = (int32_t)d->particleExtra[i];
        } else if (cls == 2) {
            for (i = 0; i < 3; i++)
                ev.f[4 + i] = d->particleExtra[i];
        }
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/* 0x28 STARTSOUND (CL_StartSound @ 0x41aef0): 5 x RS (two ids + a vec3). The
 * retail sound start (FUN_004766e0) is not ported. */
static int handle_startsound(NetDispatch *d, SizeBuf *sb)
{
    int i;
    for (i = 0; i < 5; i++) {
        d->startSound[i] = Msg_ReadShort(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    d->startSoundSeen = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_SOUND_START);
        for (i = 0; i < 5; i++)
            ev.i[i] = d->startSound[i];
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/* 0x29 STOPSOUND (CL_StopSound @ 0x41afb0): 2 x RS. The retail stop is not ported. */
static int handle_stopsound(NetDispatch *d, SizeBuf *sb)
{
    int i;
    for (i = 0; i < 2; i++) {
        d->stopSound[i] = Msg_ReadShort(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    d->stopSoundSeen = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_SOUND_STOP);
        for (i = 0; i < 2; i++)
            ev.i[i] = d->stopSound[i];
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/* 0x2b STATDOWN (CL_StatDown @ 0x41b1e0): RL, RL. The retail HUD fade is not ported. */
static int handle_statdown(NetDispatch *d, SizeBuf *sb)
{
    int i;
    for (i = 0; i < 2; i++) {
        d->statDown[i] = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    d->statDownSeen = 1;
    return NET_DISPATCH_OK;
}

/* 0x2c SCORE (CL_Score @ 0x41b0f0): RL playerId, RL score. The retail score
 * bookkeeping (node lookup + record update) is not ported. */
static int handle_score(NetDispatch *d, SizeBuf *sb)
{
    d->scorePlayerId = Msg_ReadLong(sb);
    d->scoreValue    = Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    d->scoreSeen = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_SCORE);
        ev.i[0] = d->scorePlayerId;
        ev.i[1] = d->scoreValue;
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/* 0x2e TEXT (inline): RF time, RC flags, RL channel, RSTR text. The retail HUD
 * print (FUN_00421150 / centerprint / chat) is not ported. */
static int handle_text(NetDispatch *d, SizeBuf *sb)
{
    d->textTime    = Msg_ReadFloat(sb);
    d->textFlags   = Msg_ReadByte(sb);
    d->textChannel = Msg_ReadLong(sb);
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (!Msg_ReadString(sb, d->text, (int)sizeof d->text))
        return NET_DISPATCH_SHORTREAD;
    d->textSeen = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_TEXT);
        ev.f[0] = d->textTime;
        ev.i[0] = d->textFlags;
        ev.i[1] = d->textChannel;
        memcpy(ev.text, d->text, sizeof ev.text);
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/*
 * 0x31 PLAYERINFO (inline): RC count (signed char; <=0 means none), count x
 * {RL,RL,RL,RL,RSTR}, then RC n2 (signed char), n2 x {RC,RL,RSTR}. The retail
 * player-record writes are not ported. Counts beyond MAX_PLAYERS are rejected.
 */
static int handle_playerinfo(NetDispatch *d, SizeBuf *sb)
{
    int i, count, n2;

    count = signed_char_count(Msg_ReadByte(sb));
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (count < 0)
        count = 0;
    if (count > NET_DISPATCH_MAX_PLAYERS)
        return NET_DISPATCH_MALFORMED;
    for (i = 0; i < count; i++) {
        d->playerInfoId[i] = Msg_ReadLong(sb);
        d->playerInfoA[i]  = Msg_ReadLong(sb);
        d->playerInfoB[i]  = Msg_ReadLong(sb);
        d->playerInfoC[i]  = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
        if (!Msg_ReadString(sb, d->playerInfoName[i],
                            (int)sizeof d->playerInfoName[i]))
            return NET_DISPATCH_SHORTREAD;
    }
    n2 = signed_char_count(Msg_ReadByte(sb));
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (n2 < 0)
        n2 = 0;
    if (n2 > NET_DISPATCH_MAX_PLAYERS)
        return NET_DISPATCH_MALFORMED;
    for (i = 0; i < n2; i++) {
        d->playerInfoTeam[i] = Msg_ReadByte(sb);
        d->playerInfoVal[i]  = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
        if (!Msg_ReadString(sb, d->playerInfoStr[i],
                            (int)sizeof d->playerInfoStr[i]))
            return NET_DISPATCH_SHORTREAD;
    }
    d->playerInfoCount = count;
    d->playerInfoN2    = n2;
    d->playerInfoSeen  = 1;
    {
        NetEvent ev;
        event_init(&ev, NET_EVENT_PLAYERINFO);
        ev.i[0] = count;
        ev.i[1] = n2;
        push_event(d, &ev);
    }
    return NET_DISPATCH_OK;
}

/*
 * 0x32 MULTITRANSITION (inline): RL arg0, RC count (signed char), count x RC.
 * The retail transition-table fill and CL_EndTransition variants are not ported.
 */
static int handle_multitransition(NetDispatch *d, SizeBuf *sb)
{
    int i, count;

    d->multiTransitionArg0 = Msg_ReadLong(sb);
    count = signed_char_count(Msg_ReadByte(sb));
    if (sb->underread)
        return NET_DISPATCH_SHORTREAD;
    if (count < 0)
        count = 0;
    if (count > NET_DISPATCH_MAX_PLAYERS)
        return NET_DISPATCH_MALFORMED;
    for (i = 0; i < count; i++) {
        d->multiTransitionList[i] = Msg_ReadByte(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    d->multiTransitionCount = count;
    d->multiTransitionSeen  = 1;
    return NET_DISPATCH_OK;
}

/* 0x36 ACTIVEPULSE (CL_ActivePulse @ 0x41b6b0): MSG_RB(0x48) raw block. The reset it
 * asks for is NetDispatch_ApplyActivePulse, left to the receiver because in the
 * single-player loopback `pool` is the server's own. */
static int handle_activepulse(NetDispatch *d, SizeBuf *sb)
{
    NetEvent ev;
    if (!Msg_ReadBuf(sb, d->activePulse, NET_DISPATCH_ACTIVEPULSE_BYTES))
        return NET_DISPATCH_SHORTREAD;
    d->activePulseSeen = 1;
    event_init(&ev, NET_EVENT_ACTIVEPULSE);
    memcpy(ev.raw, d->activePulse, sizeof ev.raw);
    push_event(d, &ev);
    return NET_DISPATCH_OK;
}

int NetDispatch_ApplyActivePulse(NetDispatch *d, const uint8_t *raw)
{
    int i, cleared = 0;

    if (d == NULL || d->pool == NULL || d->baselines == NULL || raw == NULL)
        return 0;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        if (raw[i >> 3] >> (i & 7) & 1u)
            continue;
        cleared += Entity_IsPresent(&d->pool->slots[i]) != 0;
        NetEntityDelta_Defaults(&d->pool->slots[i]);
        NetBaseline_FromEntity(&d->baselines[i], &d->pool->slots[i]);
    }
    return cleared;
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
    /* Actor records take effect one by one, as in retail (0x41b750): when a later one is cut
     * off or the message has bytes left over, those before it stay. NetDispatch_ServerToClient
     * takes back only the fields and events of NetDispatch itself. */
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

/* 0x23 PAUSE: MSG_RL pause value -> stored (retail CL_Pause is not ported). */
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
 * reproduced. The single RSTR is copied into a bounded buffer; a second string
 * is leftover and rejected by the dispatcher.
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

/* 0x2a MUSIC: MSG_RL song number -> stored (retail audio start is not ported). */
static int handle_music(NetDispatch *d, SizeBuf *sb)
{
    d->music = (int)Msg_ReadLong(sb);       /* writer MSG_WL(song) */
    return NET_DISPATCH_OK;
}

/* 0x2f TRANSITION: RSTR map -> store (retail CL_EndTransition(1)/map load not ported). */
static int handle_transition(NetDispatch *d, SizeBuf *sb)
{
    NetEvent ev;
    if (!Msg_ReadString(sb, d->transitionMap, (int)sizeof d->transitionMap))
        return NET_DISPATCH_SHORTREAD;
    event_init(&ev, NET_EVENT_TRANSITION);
    memcpy(ev.text, d->transitionMap, sizeof ev.text);
    push_event(d, &ev);
    return NET_DISPATCH_OK;
}

/* 0x30 NEWLEVEL: RL,RL,RL,RSTR map -> store (retail map load + 0x44/0x4d reply not ported). */
static int handle_newlevel(NetDispatch *d, SizeBuf *sb)
{
    int i;
    NetEvent ev;

    for (i = 0; i < 3; i++) {
        d->newLevelArgs[i] = Msg_ReadLong(sb);
        if (sb->underread)
            return NET_DISPATCH_SHORTREAD;
    }
    if (!Msg_ReadString(sb, d->newLevelMap, (int)sizeof d->newLevelMap))
        return NET_DISPATCH_SHORTREAD;
    event_init(&ev, NET_EVENT_NEWLEVEL);
    for (i = 0; i < 3; i++)
        ev.i[i] = d->newLevelArgs[i];
    memcpy(ev.text, d->newLevelMap, sizeof ev.text);
    push_event(d, &ev);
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

    /* Fields and events are committed after the leftover check; actors are not in tmp, see
     * handle_entity. */
    tmp = *d;
    switch (type) {
    case 0x01: rc = handle_pname(&tmp, sb); break;
    case 0x02: rc = handle_hname(&tmp, sb); break;
    case 0x21: rc = handle_kick(&tmp, sb); break;
    case 0x22: rc = handle_welcome(&tmp, sb); break;
    case 0x23: rc = handle_pause(&tmp, sb); break;
    case 0x24: rc = handle_info(&tmp, sb); break;
    case 0x25: rc = handle_literal(&tmp, sb); break;
    case 0x26: rc = handle_particle(&tmp, sb); break;
    case 0x27: rc = handle_stat(&tmp, sb); break;
    case 0x28: rc = handle_startsound(&tmp, sb); break;
    case 0x29: rc = handle_stopsound(&tmp, sb); break;
    case 0x2a: rc = handle_music(&tmp, sb); break;
    case 0x2b: rc = handle_statdown(&tmp, sb); break;
    case 0x2c: rc = handle_score(&tmp, sb); break;
    case 0x2d: rc = handle_entity(&tmp, sb); break;
    case 0x2e: rc = handle_text(&tmp, sb); break;
    case 0x2f: rc = handle_transition(&tmp, sb); break;
    case 0x30: rc = handle_newlevel(&tmp, sb); break;
    case 0x31: rc = handle_playerinfo(&tmp, sb); break;
    case 0x32: rc = handle_multitransition(&tmp, sb); break;
    case 0x33: rc = handle_showscores(&tmp, sb); break;
    case 0x34: rc = handle_pddopen(&tmp, sb); break;
    case 0x35: rc = handle_canceltrans(&tmp, sb); break;
    case 0x36: rc = handle_activepulse(&tmp, sb); break;
    case 0x43:                          /* empty arm (client never receives) */
        return sb->readPos == sb->len ? NET_DISPATCH_OK
                                      : NET_DISPATCH_MALFORMED;
    case 0x42:                          /* client-only JOINREQ */
        return NET_DISPATCH_UNIMPLEMENTED;
    default:
        return NET_DISPATCH_MALFORMED;   /* unknown type */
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
