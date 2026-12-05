/* dispatch_test.c — type dispatch, STATINFO, ENTITY and failure arms. */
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

    /* Recognized but unimplemented. */
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x23);
    Msg_StartRead(&sb);
    check(NetDispatch_ServerToClient(&d, &sb) == NET_DISPATCH_UNIMPLEMENTED,
          "PAUSE is recognized but not applied");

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

    printf("\ndispatch: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
