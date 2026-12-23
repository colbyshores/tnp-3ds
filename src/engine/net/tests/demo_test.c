/* demo_test.c — .DEM container and a full decode of recordings named on the command line.
 * Provenance: original. */
#include "net/demo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (!ok) failures++;
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
}

static EntityPool        pool;
static NetEntityBaseline bases[ENTITY_MAX_SLOTS];
static NetDispatch       disp;

static void reset(void)
{
    int i;
    memset(&pool, 0, sizeof pool);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        NetEntityDelta_Defaults(&pool.slots[i]);
        NetBaseline_FromEntity(&bases[i], &pool.slots[i]);
    }
    NetDispatch_Init(&disp, &pool, bases);
}

static size_t put(uint8_t *b, size_t n, const void *p, size_t len) { memcpy(b + n, p, len); return n + len; }

static void synthetic(void)
{
    static const uint8_t head[24] = "VAMPDEMO\0\0\0\0\0\0\0\x3f\x43\0\0\0\0\0\x20\x42";
    static const uint8_t music[] = { 0, 0, 0x80, 0x3f, 6, 0, 0, 0, 0, 0x2a, 5, 0, 0, 0 };
    static const uint8_t framed[] = { 0, 0, 0, 0x40, 13, 0, 0, 0, 1, 9, 0, 0, 0, 6, 0, 0, 0x2a, 7, 0, 0, 0 };
    static const uint8_t ack[] = { 0, 0, 0, 0x40, 5, 0, 0, 0, 3, 9, 0, 0, 0 };
    uint8_t        b[256];
    size_t         n;
    NetDemo        d;
    NetDemoMessage m;

    memset(b, 0, sizeof b);
    memcpy(b, head, sizeof head);
    n = put(b, NET_DEMO_HEADER_BYTES, music, sizeof music);
    n = put(b, n, framed, sizeof framed);
    check(NetDemo_Open(&d, b, n) && d.startClock == 40.0f, "header accepted");
    reset();
    check(NetDemo_NextTime(&d) == 1.0f && NetDemo_Next(&d, &m) == NET_DEMO_OK && m.type == 0x2a &&
          m.msgClass == 0 && NetDemo_Dispatch(&disp, &m) == NET_DISPATCH_OK && disp.music == 5,
          "class 0 record dispatches");
    check(NetDemo_Next(&d, &m) == NET_DEMO_OK && m.msgClass == 1 && m.time == 2.0f &&
          NetDemo_Dispatch(&disp, &m) == NET_DISPATCH_OK && disp.music == 7,
          "class 1 record is unwrapped");
    check(NetDemo_Next(&d, &m) == NET_DEMO_END && NetDemo_NextTime(&d) < 0.0f, "clean end");

    check(NetDemo_Open(&d, b, n - 1) && NetDemo_Next(&d, &m) == NET_DEMO_OK &&
          NetDemo_Next(&d, &m) == NET_DEMO_TRUNCATED, "a cut record is reported");
    put(b, NET_DEMO_HEADER_BYTES, ack, sizeof ack);
    check(NetDemo_Open(&d, b, NET_DEMO_HEADER_BYTES + sizeof ack) &&
          NetDemo_Next(&d, &m) == NET_DEMO_BAD_CLASS, "an acknowledgement is not a message");
    b[NET_DEMO_HEADER_BYTES + 5] = 8;       /* length 0x805 */
    check(NetDemo_Open(&d, b, n) && NetDemo_Next(&d, &m) == NET_DEMO_TOO_LONG, "length limit");
    b[16] = 0x42;
    check(!NetDemo_Open(&d, b, n), "another protocol number is refused");
}

/* Records of an entity message that touched a slot which is still not in use. */
static int dead_records(const NetDemoMessage *m)
{
    static Entity     scratch;
    NetEntityBaseline b;
    uint8_t           copy[NET_DEMO_MESSAGE_MAX];
    SizeBuf           sb;
    int               n, idx, dead = 0;

    memcpy(copy, m->bytes, (size_t)m->len);
    Msg_Init(&sb, copy, (int)sizeof copy);
    sb.len = m->len;
    sb.readPos = 2;
    for (n = Msg_ReadShort(&sb), (void)Msg_ReadByte(&sb); n > 0; n--) {
        uint32_t mask = copy[sb.readPos] | (uint32_t)copy[sb.readPos + 3] << 24;
        NetBaseline_FromEntity(&b, &scratch);
        if (NetEntityDelta_Read(&sb, &idx, &scratch, &b) != 1) return 1000;
        dead += !(mask & 1u) && !Entity_IsPresent(&pool.slots[idx]);
    }
    return dead;
}

/* Every message must parse and use up its bytes: NetDispatch rejects leftovers. */
static void file(const char *path)
{
    static uint8_t buf[1 << 20];
    FILE          *f = fopen(path, "rb");
    size_t         n = f != NULL ? fread(buf, 1, sizeof buf, f) : 0;
    NetDemo        d;
    NetDemoMessage m;
    NetEvent       ev;
    NetDemoStatus  st;
    int            messages = 0, bad = 0, byType[256] = { 0 }, i, pulses = 0, stale = 0, dead = 0;
    float          last = 0.0f;
    char           map[64], what[200];

    if (f != NULL) fclose(f);
    reset();
    if (!NetDemo_Open(&d, buf, n)) { check(0, path); return; }
    NetDemo_MapName(&d, map, sizeof map);
    while ((st = NetDemo_Next(&d, &m)) == NET_DEMO_OK) {
        int rc = NetDemo_Dispatch(&disp, &m);
        messages++;
        byType[m.type]++;
        if (m.time < last) bad++;
        last = m.time;
        if (rc != NET_DISPATCH_OK) {
            if (bad++ < 5) printf("    message %d type %02x: rc %d\n", messages, m.type, rc);
        }
        /* Every record that is not a removal leaves its actor in use: an empty client
         * slot is always filled by a record that carries the flag word. */
        if (rc == NET_DISPATCH_OK && m.type == 0x2d)
            dead += dead_records(&m);
        while (NetDispatch_TakeEvent(&disp, &ev))
            if (ev.type == NET_EVENT_ACTIVEPULSE) {
                pulses++;
                stale += NetDispatch_ApplyActivePulse(&disp, ev.raw);
            }
    }
    printf("    %s: %s, %d messages, %.2f s\n   ", path, map, messages, (double)last);
    for (i = 0; i < 256; i++) if (byType[i]) printf(" %02x:%d", i, byType[i]);
    printf("\n");
    snprintf(what, sizeof what, "%s decodes to the end", path);
    check(st == NET_DEMO_END && d.pos == d.len && bad == 0 && messages > 1000, what);
    snprintf(what, sizeof what, "%s: no delta to an empty slot (%d), %d pulses cleared %d actors",
             path, dead, pulses, stale);
    check(dead == 0 && pulses > 10 && stale > 0, what);
}

int main(int argc, char **argv)
{
    int i;
    synthetic();
    for (i = 1; i < argc; i++) file(argv[i]);
    printf("\ndemo: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
