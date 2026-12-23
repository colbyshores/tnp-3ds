/* dispatch_test.c — type dispatch, the §7.1 simple messages, STATINFO, ENTITY
 * and the failure arms (short read / leftover / truncation / reset).
 * Provenance: original. */
#include "net/dispatch.h"

#include <stdio.h>
#include <string.h>

static EntityPool    pool;
static NetEntityBaseline bases[ENTITY_MAX_SLOTS];
static NetDispatch   d;
static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* Build a one-byte-only message (type byte only) and dispatch it. */
static int dispatch_type_only(SizeBuf *sb, uint8_t *buf, int cap, int type)
{
    Msg_Init(sb, buf, cap);
    Msg_WriteByte(sb, type);
    Msg_StartRead(sb);
    return NetDispatch_ServerToClient(&d, sb);
}

int main(void)
{
    SizeBuf sb;
    uint8_t buf[512];
    Entity *e;
    int p;

    EntityPool_Init(&pool);
    NetDispatch_Init(&d, &pool, bases);
    p = Entity_Spawn(&pool, 0, 0, 0, 0, 0, 0);
    NetBaseline_FromEntity(&bases[p], Entity_At(&pool, p));

    /* Unknown type. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x99);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "unknown type is malformed");

    /* STATINFO. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x27);
    Msg_WriteLong(&sb, 0x1);
    Msg_WriteShort(&sb, 321);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.stat.health == 321, "STATINFO dispatches");

    /* STATINFO with a trailing byte violates the leftover rule. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x27);
    Msg_WriteLong(&sb, 0x1);
    Msg_WriteShort(&sb, 5);
    Msg_WriteByte(&sb, 0xAA);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "leftover byte is malformed");

    /* ENTITY with zero records. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2d);
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 0);
    Msg_WriteFrac8(&sb, 0.0f);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.lastEntityCount == 0, "empty ENTITY dispatches");

    /* ENTITY with one delta changing yaw on the spawned slot. */
    e = Entity_At(&pool, p);
    Entity_SetOrigin(e, 123, -456, 78);
    NetBaseline_FromEntity(&bases[p], e);   /* origin is now the baseline */
    Entity_SetFloat(e, 0xa4 / 4, 0.5f);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2d);
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 1);
    Msg_WriteFrac8(&sb, 0.0f);
    {
        NetEntityBaseline pre = bases[p];
        uint32_t mask = NetEntityDelta_Write(&sb, p, e, &bases[p], 0, 1.0f, 0, 0.0f);
        check((mask & 0x80u) != 0, "delta carries yaw");
        (void)pre;
    }
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.lastEntityCount == 1, "ENTITY dispatches");
    check(Entity_GetFloat(Entity_At(&pool, p), 0xa4 / 4) > 0.4f, "yaw applied");
    {
        float o[3];
        Entity_GetOrigin(Entity_At(&pool, p), o);
        check(o[0] == 123.0f && o[1] == -456.0f && o[2] == 78.0f,
              "unsent fields survive the delta");
    }

    /* Count beyond the pool is malformed. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2d);
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, ENTITY_MAX_SLOTS + 1);
    Msg_WriteFrac8(&sb, 0.0f);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "entity count bound enforced");

    /* 0x43 empty arm and 0x42 client-only. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x43);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK,
          "0x43 empty arm accepted");
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x42);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_UNIMPLEMENTED,
          "0x42 is client-only/unimplemented");

    /* Truncated type byte. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD,
          "empty stream is a short read");

    /* ---- §7.1 simple messages: one per implemented type, exact payload ---- */

    /* 0x02 HNAME: RSTR host name. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x02);
    Msg_WriteString(&sb, "myhost");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          strcmp(d.hostName, "myhost") == 0 && d.lastType == 0x02,
          "0x02 HNAME stores host name");

    /* 0x21 KICK: RSTR reason -> stored, no transition triggered. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x21);
    Msg_WriteString(&sb, "bad player");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          strcmp(d.kickReason, "bad player") == 0 && d.kicked == 1,
          "0x21 KICK stores reason (no transition)");

    /* 0x23 PAUSE: long value (writer MSG_WL(paused)), including 0. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_WriteLong(&sb, 0);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK && d.paused == 0,
          "0x23 PAUSE stores 0 (unpause)");
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_WriteLong(&sb, 1);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK && d.paused == 1,
          "0x23 PAUSE stores 1");

    /* 0x24 INFO: RSTR map, RL playerCount. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x24);
    Msg_WriteString(&sb, "arena1");
    Msg_WriteLong(&sb, 4);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          strcmp(d.mapName, "arena1") == 0 && d.playerCount == 4,
          "0x24 INFO stores map and playerCount");

    /* 0x25 LITERAL: one RSTR (writer sends a single string). */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x25);
    Msg_WriteString(&sb, "say hi");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.literalCount == 1 && strcmp(d.literal, "say hi") == 0,
          "0x25 LITERAL stores one string");
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x25);
    Msg_WriteString(&sb, "one");
    Msg_WriteString(&sb, "two");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "a second LITERAL string is leftover");

    /* 0x2a MUSIC: long song number. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2a);
    Msg_WriteLong(&sb, 5);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK && d.music == 5,
          "0x2a MUSIC stores the song number");

    /* 0x2f TRANSITION: RSTR map -> stored, no map load. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2f);
    Msg_WriteString(&sb, "base2");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          strcmp(d.transitionMap, "base2") == 0,
          "0x2f TRANSITION stores map (no load)");

    /* 0x30 NEWLEVEL: RL,RL,RL,RSTR map -> stored, no map load. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x30);
    Msg_WriteLong(&sb, 7);
    Msg_WriteLong(&sb, -1);
    Msg_WriteLong(&sb, 1024);
    Msg_WriteString(&sb, "warehouse");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.newLevelArgs[0] == 7 && d.newLevelArgs[1] == -1 &&
          d.newLevelArgs[2] == 1024 && strcmp(d.newLevelMap, "warehouse") == 0,
          "0x30 NEWLEVEL stores args and map (no load)");

    /* 0x33 SHOWSCORES: RC -> stored. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x33);
    Msg_WriteByte(&sb, 1);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.showScores == 1, "0x33 SHOWSCORES stores value");

    /* 0x34 PDDOPEN: RL -> stored. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x34);
    Msg_WriteLong(&sb, 0x1234);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.pddOpen == 0x1234, "0x34 PDDOPEN stores value");

    /* 0x35 CANCELTRANS: no payload -> cancelTransition. */
    NetDispatch_Init(&d, &pool, bases);
    check(dispatch_type_only(&sb, buf, sizeof buf, 0x35) == NET_DISPATCH_OK &&
          d.cancelTransition == 1, "0x35 CANCELTRANS sets flag");

    /* ---- failure arms for the new handlers ---- */

    /* Truncation (short read): HNAME string with no terminating NUL. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x02);
    Msg_WriteBuf(&sb, "noNul", 5);          /* no NUL terminator */
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD,
          "HNAME with unterminated string is a short read");

    /* Truncation: SHOWSCORES missing its RC byte. */
    NetDispatch_Init(&d, &pool, bases);
    check(dispatch_type_only(&sb, buf, sizeof buf, 0x33) == NET_DISPATCH_SHORTREAD,
          "SHOWSCORES with no byte is a short read");

    /* Truncation: NEWLEVEL missing the map string. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x30);
    Msg_WriteLong(&sb, 1);
    Msg_WriteLong(&sb, 2);
    Msg_WriteLong(&sb, 3);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD,
          "NEWLEVEL with no map string is a short read");

    /* Leftover (malformed): PAUSE carries an extra byte after its long. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_WriteLong(&sb, 1);
    Msg_WriteByte(&sb, 0x00);
    Msg_StartRead(&sb);
    d.paused = 42;
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED &&
          d.paused == 42, "leftover PAUSE is malformed without committing");

    /* Type-only PAUSE/MUSIC are short reads and commit nothing. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_StartRead(&sb);
    d.paused = 42;
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.paused == 42, "type-only PAUSE is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2a);
    Msg_StartRead(&sb);
    d.music = 9;
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.music == 9, "type-only MUSIC is a short read");

    /* Leftover (malformed): PDDOPEN carries an extra byte. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x34);
    Msg_WriteLong(&sb, 9);
    Msg_WriteByte(&sb, 0xFF);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "PDDOPEN with leftover byte is malformed");

    /* Buffer truncation: a host name longer than the field is truncated, not
     * overflowed, and the message still consumes cleanly. */
    {
        char big[128];
        memset(big, 'A', sizeof big - 1);
        big[sizeof big - 1] = '\0';
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x02);
        Msg_WriteString(&sb, big);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              strlen(d.hostName) == NET_DISPATCH_NAME_MAX - 1 &&
              d.hostName[NET_DISPATCH_NAME_MAX - 1] == '\0' &&
              d.hostName[NET_DISPATCH_NAME_MAX - 2] == 'A',
              "long HNAME is truncated to the field bound");
    }

    /* State reset across messages: Init zeroes every stored field. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_WriteLong(&sb, 7);
    Msg_StartRead(&sb);
    (void)NetDispatch_ServerToClient(&d, &sb);
    check(d.paused == 7, "PAUSE stores the value before reset");
    NetDispatch_Init(&d, &pool, bases);
    check(d.paused == 0 && d.music == 0 && d.cancelTransition == 0 &&
          d.kicked == 0 && d.showScores == 0 && d.pddOpen == 0 &&
          d.playerCount == 0 && d.literalCount == 0 && d.lastType == 0 &&
          d.hostName[0] == '\0' && d.mapName[0] == '\0' &&
          d.transitionMap[0] == '\0' && d.newLevelMap[0] == '\0' &&
          d.newLevelArgs[0] == 0 && d.newLevelArgs[2] == 0,
          "Init zeroes every stored field");

    /* ---- newly-pinned §7.1 handlers: payload, truncation, leftover ---- */

    /* 0x01 PNAME: RL id, RL value, RSTR name. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x01);
    Msg_WriteLong(&sb, 5);
    Msg_WriteLong(&sb, 7);
    Msg_WriteString(&sb, "bob");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.namePlayerId == 5 && d.nameValue == 7 &&
          strcmp(d.playerName, "bob") == 0 && d.nameSeen == 1,
          "0x01 PNAME stores id/value/name");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x01);
    Msg_WriteLong(&sb, 5);
    Msg_WriteLong(&sb, 7);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.nameSeen == 0, "0x01 PNAME missing name is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x01);
    Msg_WriteLong(&sb, 5);
    Msg_WriteLong(&sb, 7);
    Msg_WriteString(&sb, "bob");
    Msg_WriteByte(&sb, 0xAA);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED &&
          d.nameSeen == 0, "0x01 PNAME leftover is malformed");

    /* 0x22 WELCOME: RL header, RL count, count x {RL,RL,RL,RL,RSTR}. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x22);
    Msg_WriteLong(&sb, 99);
    Msg_WriteLong(&sb, 0);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.welcomeHeader == 99 && d.welcomeCount == 0 && d.welcomeSeen == 1,
          "0x22 WELCOME with zero players");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x22);
    Msg_WriteLong(&sb, 1);
    Msg_WriteLong(&sb, 2);
    Msg_WriteLong(&sb, 10); Msg_WriteLong(&sb, 11); Msg_WriteLong(&sb, 12); Msg_WriteLong(&sb, 13);
    Msg_WriteString(&sb, "p0");
    Msg_WriteLong(&sb, 20); Msg_WriteLong(&sb, 21); Msg_WriteLong(&sb, 22); Msg_WriteLong(&sb, 23);
    Msg_WriteString(&sb, "p1");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.welcomeCount == 2 && d.welcomeId[0] == 10 && d.welcomeC[0] == 13 &&
          strcmp(d.welcomeName[0], "p0") == 0 && d.welcomeId[1] == 20 &&
          strcmp(d.welcomeName[1], "p1") == 0 && d.welcomeSeen == 1,
          "0x22 WELCOME stores two players");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x22);
    Msg_WriteLong(&sb, 0);
    Msg_WriteLong(&sb, 1);
    Msg_WriteLong(&sb, 1); Msg_WriteLong(&sb, 2); Msg_WriteLong(&sb, 3);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.welcomeSeen == 0, "0x22 WELCOME truncated record is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x22);
    Msg_WriteLong(&sb, 0);
    Msg_WriteLong(&sb, NET_DISPATCH_MAX_PLAYERS + 1);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "0x22 WELCOME count beyond bound is malformed");

    /* 0x26 PARTICLE: classifier FUN_00487860 pins the trailing block. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x26);
    Msg_WriteByte(&sb, 0x00);            /* classify -> 1 (3 shorts) */
    Msg_WriteByte(&sb, 0x11);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteFloat(&sb, 4.0f);
    Msg_WriteShort(&sb, 10); Msg_WriteShort(&sb, 20); Msg_WriteShort(&sb, 30);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.particleType0 == 0x00 && d.particleType1 == 0x11 &&
          d.particlePos[2] == 3.0f && d.particleF == 4.0f &&
          d.particleExtraKind == 1 && d.particleExtra[1] == 20.0f &&
          d.particleSeen == 1,
          "0x26 PARTICLE classify 1 reads 3 shorts");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x26);
    Msg_WriteByte(&sb, 0x05);            /* classify -> 2 (3 floats) */
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteFloat(&sb, 4.0f);
    Msg_WriteFloat(&sb, 5.0f); Msg_WriteFloat(&sb, 6.0f); Msg_WriteFloat(&sb, 7.0f);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.particleExtraKind == 2 && d.particleExtra[2] == 7.0f,
          "0x26 PARTICLE classify 2 reads 3 floats");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x26);
    Msg_WriteByte(&sb, 0x01);            /* classify -> 0 (no trailing) */
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteFloat(&sb, 4.0f);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.particleExtraKind == 0, "0x26 PARTICLE classify 0 reads no trailing");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x26);
    Msg_WriteByte(&sb, 0x00);            /* classify 1 but trailing shorts missing */
    Msg_WriteByte(&sb, 0);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteFloat(&sb, 4.0f);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.particleSeen == 0, "0x26 PARTICLE missing trailing block is a short read");

    /* 0x28 STARTSOUND: 5 x RS. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x28);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteShort(&sb, 4); Msg_WriteShort(&sb, 5);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.startSound[4] == 5 && d.startSoundSeen == 1,
          "0x28 STARTSOUND stores 5 shorts");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x28);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteShort(&sb, 4);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.startSoundSeen == 0, "0x28 STARTSOUND short is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x28);
    Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
    Msg_WriteShort(&sb, 4); Msg_WriteShort(&sb, 5); Msg_WriteShort(&sb, 6);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "0x28 STARTSOUND leftover is malformed");

    /* 0x29 STOPSOUND: 2 x RS. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x29);
    Msg_WriteShort(&sb, 7); Msg_WriteShort(&sb, 8);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.stopSound[0] == 7 && d.stopSound[1] == 8 && d.stopSoundSeen == 1,
          "0x29 STOPSOUND stores 2 shorts");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x29);
    Msg_WriteShort(&sb, 7);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.stopSoundSeen == 0, "0x29 STOPSOUND short is a short read");

    /* 0x2b STATDOWN: RL, RL. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2b);
    Msg_WriteLong(&sb, 11); Msg_WriteLong(&sb, 22);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.statDown[0] == 11 && d.statDown[1] == 22 && d.statDownSeen == 1,
          "0x2b STATDOWN stores 2 longs");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2b);
    Msg_WriteLong(&sb, 11);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.statDownSeen == 0, "0x2b STATDOWN short is a short read");

    /* 0x2c SCORE: RL playerId, RL score. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2c);
    Msg_WriteLong(&sb, 3); Msg_WriteLong(&sb, 1500);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.scorePlayerId == 3 && d.scoreValue == 1500 && d.scoreSeen == 1,
          "0x2c SCORE stores id and score");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2c);
    Msg_WriteLong(&sb, 3);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.scoreSeen == 0, "0x2c SCORE short is a short read");

    /* 0x2e TEXT: RF time, RC flags, RL channel, RSTR text. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2e);
    Msg_WriteFloat(&sb, 1.5f);
    Msg_WriteByte(&sb, 2);
    Msg_WriteLong(&sb, 3);
    Msg_WriteString(&sb, "hello");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.textTime == 1.5f && d.textFlags == 2 && d.textChannel == 3 &&
          strcmp(d.text, "hello") == 0 && d.textSeen == 1,
          "0x2e TEXT stores time/flags/channel/text");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2e);
    Msg_WriteFloat(&sb, 1.5f);
    Msg_WriteByte(&sb, 2);
    Msg_WriteLong(&sb, 3);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.textSeen == 0, "0x2e TEXT missing string is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2e);
    Msg_WriteFloat(&sb, 1.5f);
    Msg_WriteByte(&sb, 2);
    Msg_WriteLong(&sb, 3);
    Msg_WriteString(&sb, "hi");
    Msg_WriteByte(&sb, 0x00);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "0x2e TEXT leftover is malformed");

    /* 0x31 PLAYERINFO: RC count, count x {RL,RL,RL,RL,RSTR}, RC n2, n2 x {RC,RL,RSTR}. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x31);
    Msg_WriteByte(&sb, 0);
    Msg_WriteByte(&sb, 0);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.playerInfoCount == 0 && d.playerInfoN2 == 0 && d.playerInfoSeen == 1,
          "0x31 PLAYERINFO with zero entries");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x31);
    Msg_WriteByte(&sb, 1);
    Msg_WriteLong(&sb, 1); Msg_WriteLong(&sb, 2); Msg_WriteLong(&sb, 3); Msg_WriteLong(&sb, 4);
    Msg_WriteString(&sb, "alice");
    Msg_WriteByte(&sb, 1);
    Msg_WriteByte(&sb, 2); Msg_WriteLong(&sb, 99); Msg_WriteString(&sb, "tag");
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.playerInfoCount == 1 && d.playerInfoId[0] == 1 &&
          strcmp(d.playerInfoName[0], "alice") == 0 && d.playerInfoN2 == 1 &&
          d.playerInfoTeam[0] == 2 && d.playerInfoVal[0] == 99 &&
          strcmp(d.playerInfoStr[0], "tag") == 0 && d.playerInfoSeen == 1,
          "0x31 PLAYERINFO stores one player and one team entry");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x31);
    Msg_WriteByte(&sb, 1);
    Msg_WriteLong(&sb, 1); Msg_WriteLong(&sb, 2); Msg_WriteLong(&sb, 3);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.playerInfoSeen == 0, "0x31 PLAYERINFO truncated is a short read");

    /* 0x32 MULTITRANSITION: RL arg0, RC count, count x RC. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x32);
    Msg_WriteLong(&sb, 7);
    Msg_WriteByte(&sb, 2);
    Msg_WriteByte(&sb, 10); Msg_WriteByte(&sb, 20);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.multiTransitionArg0 == 7 && d.multiTransitionCount == 2 &&
          d.multiTransitionList[0] == 10 && d.multiTransitionList[1] == 20 &&
          d.multiTransitionSeen == 1,
          "0x32 MULTITRANSITION stores arg and list");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x32);
    Msg_WriteLong(&sb, 7);
    Msg_WriteByte(&sb, 2);
    Msg_WriteByte(&sb, 10);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.multiTransitionSeen == 0, "0x32 MULTITRANSITION truncated is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x32);
    Msg_WriteLong(&sb, 7);
    Msg_WriteByte(&sb, 1);
    Msg_WriteByte(&sb, 10);
    Msg_WriteByte(&sb, 0xFF);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "0x32 MULTITRANSITION leftover is malformed");

    /* 0x36 ACTIVEPULSE: 0x48 raw bytes. */
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x36);
    for (p = 0; p < NET_DISPATCH_ACTIVEPULSE_BYTES; p++)
        Msg_WriteByte(&sb, (uint8_t)(p + 1));
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
          d.activePulse[0] == 1 &&
          d.activePulse[NET_DISPATCH_ACTIVEPULSE_BYTES - 1] ==
              (uint8_t)NET_DISPATCH_ACTIVEPULSE_BYTES &&
          d.activePulseSeen == 1,
          "0x36 ACTIVEPULSE stores the 0x48-byte block");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x36);
    for (p = 0; p < NET_DISPATCH_ACTIVEPULSE_BYTES - 1; p++)
        Msg_WriteByte(&sb, (uint8_t)p);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
          d.activePulseSeen == 0, "0x36 ACTIVEPULSE short is a short read");
    NetDispatch_Init(&d, &pool, bases);
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x36);
    for (p = 0; p < NET_DISPATCH_ACTIVEPULSE_BYTES + 1; p++)
        Msg_WriteByte(&sb, (uint8_t)p);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED,
          "0x36 ACTIVEPULSE leftover is malformed");

    /* Every §7.1 type is now handled: a bare unknown type is still malformed. */
    NetDispatch_Init(&d, &pool, bases);
    check(dispatch_type_only(&sb, buf, sizeof buf, 0x77) == NET_DISPATCH_MALFORMED,
          "unknown type 0x77 is malformed");

    /* ---- §7 effects as events (NetDispatch_TakeEvent) ---- */
    {
        NetEvent ev;

        /* Init starts with an empty ring; Take on empty returns 0. */
        NetDispatch_Init(&d, &pool, bases);
        check(NetDispatch_EventCount(&d) == 0 &&
              NetDispatch_TakeEvent(&d, &ev) == 0,
              "event ring starts empty");

        /* 0x28 STARTSOUND -> SOUND_START with the five wire shorts. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
        Msg_WriteShort(&sb, 4); Msg_WriteShort(&sb, 5);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_SOUND_START &&
              ev.i[0] == 1 && ev.i[1] == 2 && ev.i[2] == 3 &&
              ev.i[3] == 4 && ev.i[4] == 5,
              "0x28 pushes SOUND_START with type/index/position");

        /* 0x29 STOPSOUND -> SOUND_STOP with the two wire shorts. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, 7); Msg_WriteShort(&sb, 8);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_SOUND_STOP && ev.i[0] == 7 && ev.i[1] == 8,
              "0x29 pushes SOUND_STOP");

        /* 0x26 PARTICLE kind 1: shorts in i[2..4]. */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x26);
        Msg_WriteByte(&sb, 0x00); Msg_WriteByte(&sb, 0x11);
        Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
        Msg_WriteFloat(&sb, 4.0f);
        Msg_WriteShort(&sb, 10); Msg_WriteShort(&sb, 20); Msg_WriteShort(&sb, 30);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_PARTICLE && ev.i[0] == 0x00 && ev.i[1] == 0x11 &&
              ev.f[0] == 1.0f && ev.f[2] == 3.0f && ev.f[3] == 4.0f &&
              ev.count == 1 && ev.i[2] == 10 && ev.i[4] == 30,
              "0x26 pushes PARTICLE (kind 1 shorts)");

        /* 0x26 PARTICLE kind 2: floats in f[4..6]. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x26);
        Msg_WriteByte(&sb, 0x05); Msg_WriteByte(&sb, 0);
        Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
        Msg_WriteFloat(&sb, 4.0f);
        Msg_WriteFloat(&sb, 5.0f); Msg_WriteFloat(&sb, 6.0f); Msg_WriteFloat(&sb, 7.0f);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.count == 2 && ev.f[4] == 5.0f && ev.f[6] == 7.0f,
              "0x26 pushes PARTICLE (kind 2 floats)");

        /* 0x2f TRANSITION -> map name. */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x2f);
        Msg_WriteString(&sb, "base2");
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_TRANSITION && strcmp(ev.text, "base2") == 0,
              "0x2f pushes TRANSITION with the map");

        /* 0x30 NEWLEVEL -> three longs + map. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x30);
        Msg_WriteLong(&sb, 7); Msg_WriteLong(&sb, -1); Msg_WriteLong(&sb, 1024);
        Msg_WriteString(&sb, "warehouse");
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_NEWLEVEL &&
              ev.i[0] == 7 && ev.i[1] == -1 && ev.i[2] == 1024 &&
              strcmp(ev.text, "warehouse") == 0,
              "0x30 pushes NEWLEVEL with args and map");

        /* 0x2e TEXT -> time/flags/channel/text. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x2e);
        Msg_WriteFloat(&sb, 1.5f);
        Msg_WriteByte(&sb, 2);
        Msg_WriteLong(&sb, 3);
        Msg_WriteString(&sb, "hello");
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_TEXT && ev.f[0] == 1.5f &&
              ev.i[0] == 2 && ev.i[1] == 3 && strcmp(ev.text, "hello") == 0,
              "0x2e pushes TEXT");

        /* 0x2c SCORE -> id + score. */
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x2c);
        Msg_WriteLong(&sb, 3); Msg_WriteLong(&sb, 1500);
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_SCORE && ev.i[0] == 3 && ev.i[1] == 1500,
              "0x2c pushes SCORE");

        /* 0x22 WELCOME -> header + count (list stays in the stored fields). */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x22);
        Msg_WriteLong(&sb, 1);
        Msg_WriteLong(&sb, 2);
        Msg_WriteLong(&sb, 10); Msg_WriteLong(&sb, 11); Msg_WriteLong(&sb, 12); Msg_WriteLong(&sb, 13);
        Msg_WriteString(&sb, "p0");
        Msg_WriteLong(&sb, 20); Msg_WriteLong(&sb, 21); Msg_WriteLong(&sb, 22); Msg_WriteLong(&sb, 23);
        Msg_WriteString(&sb, "p1");
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_WELCOME && ev.i[0] == 1 && ev.count == 2 &&
              d.welcomeCount == 2,
              "0x22 pushes WELCOME (header + count)");

        /* 0x31 PLAYERINFO -> both counts. */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x31);
        Msg_WriteByte(&sb, 1);
        Msg_WriteLong(&sb, 1); Msg_WriteLong(&sb, 2); Msg_WriteLong(&sb, 3); Msg_WriteLong(&sb, 4);
        Msg_WriteString(&sb, "alice");
        Msg_WriteByte(&sb, 1);
        Msg_WriteByte(&sb, 2); Msg_WriteLong(&sb, 99); Msg_WriteString(&sb, "tag");
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_PLAYERINFO && ev.i[0] == 1 && ev.i[1] == 1,
              "0x31 pushes PLAYERINFO (both list counts)");

        /* 0x36 ACTIVEPULSE -> the raw 0x48 block. */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x36);
        for (p = 0; p < NET_DISPATCH_ACTIVEPULSE_BYTES; p++)
            Msg_WriteByte(&sb, (uint8_t)(p + 1));
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_OK &&
              NetDispatch_TakeEvent(&d, &ev) == 1 &&
              ev.type == NET_EVENT_ACTIVEPULSE &&
              ev.raw[0] == 1 &&
              ev.raw[NET_DISPATCH_ACTIVEPULSE_BYTES - 1] ==
                  (uint8_t)NET_DISPATCH_ACTIVEPULSE_BYTES,
              "0x36 pushes ACTIVEPULSE raw block");

        /* FIFO order across messages. */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
        Msg_WriteShort(&sb, 4); Msg_WriteShort(&sb, 5);
        Msg_StartRead(&sb);
        (void)NetDispatch_ServerToClient(&d, &sb);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, 7); Msg_WriteShort(&sb, 8);
        Msg_StartRead(&sb);
        (void)NetDispatch_ServerToClient(&d, &sb);
        check(NetDispatch_EventCount(&d) == 2 &&
              NetDispatch_TakeEvent(&d, &ev) == 1 && ev.type == NET_EVENT_SOUND_START &&
              NetDispatch_TakeEvent(&d, &ev) == 1 && ev.type == NET_EVENT_SOUND_STOP &&
              NetDispatch_TakeEvent(&d, &ev) == 0,
              "events pop oldest-first and the ring empties");

        /* A rejected message pushes nothing (commit-on-success). */
        NetDispatch_Init(&d, &pool, bases);
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x28);
        Msg_WriteShort(&sb, 1); Msg_WriteShort(&sb, 2); Msg_WriteShort(&sb, 3);
        Msg_WriteShort(&sb, 4); Msg_WriteShort(&sb, 5); Msg_WriteShort(&sb, 6); /* leftover */
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_MALFORMED &&
              NetDispatch_EventCount(&d) == 0,
              "malformed STARTSOUND pushes no event");
        Msg_Init(&sb, buf, sizeof buf);
        Msg_WriteByte(&sb, 0x29);
        Msg_WriteShort(&sb, 7);                       /* truncated */
        Msg_StartRead(&sb);
        check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_SHORTREAD &&
              NetDispatch_EventCount(&d) == 0,
              "short STOPSOUND pushes no event");

        /* Ring overflow drops the OLDEST event. */
        NetDispatch_Init(&d, &pool, bases);
        for (p = 0; p < NET_DISPATCH_EVENT_RING + 5; p++) {
            Msg_Init(&sb, buf, sizeof buf);
            Msg_WriteByte(&sb, 0x2c);
            Msg_WriteLong(&sb, p); Msg_WriteLong(&sb, 100 + p);
            Msg_StartRead(&sb);
            (void)NetDispatch_ServerToClient(&d, &sb);
        }
        check(NetDispatch_EventCount(&d) == NET_DISPATCH_EVENT_RING,
              "ring saturates at capacity");
        check(NetDispatch_TakeEvent(&d, &ev) == 1 && ev.i[0] == 5 && ev.i[1] == 105,
              "overflow dropped the oldest events (first kept is #5)");
    }

    printf("\ndispatch: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
