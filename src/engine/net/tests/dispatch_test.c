/* dispatch_test.c — type dispatch, the §7.1 simple messages, STATINFO, ENTITY
 * and the failure arms (short read / leftover / truncation / reset). */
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

    /* Still-unimplemented set: recognized, buffer untouched, UNIMPLEMENTED. */
    {
        static const int unimpl[] = { 0x01, 0x22, 0x26, 0x28, 0x29, 0x2b,
                                      0x2c, 0x2e, 0x31, 0x32, 0x36 };
        size_t i;
        int all_ok = 1;
        for (i = 0; i < sizeof unimpl / sizeof unimpl[0]; i++) {
            NetDispatch_Init(&d, &pool, bases);
            if (dispatch_type_only(&sb, buf, sizeof buf, unimpl[i])
                    != NET_DISPATCH_UNIMPLEMENTED)
                all_ok = 0;
        }
        check(all_ok, "still-unimplemented set returns UNIMPLEMENTED");
    }

    printf("\ndispatch: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
