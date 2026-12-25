/*
 * net_state.c — see net_state.h.
 *
 * A DATAGRAM, little endian:
 *   u8 type, u8 epoch, u16 number, u32 time, u32 newest input used, then actors to its end:
 *   u16  slot (9 bits), FRESH, GONE, TIMED, jumps (2 bits), lives (2 bits)
 *   u8   groups, and with G_MORE a second byte of them (neither when GONE)
 *   u8 age, u8 step, u8 stay  with TIMED, ms: it came to this place `age` before `time`; it had moved for `step` (255 = for
 *        longer), and before that it had stood for `stay`. So a client that has the place where it stood draws the way
 *        from the moment it began, and not from when he last heard of it
 *   the groups' members, in the order of the G_ names. Each member is its whole value.
 * FRESH: whatever is not named has the value of an empty slot; else the value the client has.
 *
 * WHY A LATER RECORD REPLACES AN EARLIER ONE: both hold every group that changed since what
 * the client had confirmed when they were made, and what is confirmed only grows.
 *
 * Provenance: original (port decision ND-4), see net_state.h.
 */
#include "net/net_state.h"

#include <math.h>
#include <string.h>

#include "net/entity_delta.h"

#define HEAD       12
#define MOST_BEHIND 300                 /* ms */
#define OVERTAKEN  2                    /* so many later datagrams may come first */
#define RECORD_MAX 72                   /* bytes of the longest actor */

/* offsets in an actor; the names are net/entity_delta.c's */
enum {
    O_MODEL = 0x08, O_AT = 0x68, O_YAW = 0xa4, O_RADIUS = 0xdc, O_HEIGHT = 0xe0, O_SCALE_Z = 0xe4, O_FLAGS = 0x11c,
    O_SCALE_X = 0x124, O_SCALE_Y = 0x128, O_FRAME = 0x130, O_COUNTER = 0x14c, O_LEVEL = 0x150, O_SUB = 0x170,
    O_PARAM = 0x178, O_EFFECT = 0x18c, O_LINK = 0x1b8
};
#define F_JUMPED 0x08000000u            /* one shot: a new actor, or one that was put somewhere else */

#define R_SLOT  0x01ffu
#define R_FRESH 0x0200u
#define R_GONE  0x0400u
#define R_TIMED 0x0800u
#define R_SERIAL_SHIFT 12

#define LONGER 255u

enum { G_XY = 1, G_Z = 2, G_YAW = 4, G_TILT = 8, G_LOOK = 16, G_FLAGS = 32, G_LIGHT = 64, G_MORE = 128 };
enum { G_SIZE = 1 << 8, G_SCALE = 1 << 9, G_PARAM = 1 << 10, G_LINK = 1 << 11,
       G_JUMPED = 1 << 12 };            /* no member: it jumped since the state the client has */
#define G_PLACE (G_XY | G_Z | G_YAW | G_TILT)
#define G_ALL (G_PLACE | G_LOOK | G_FLAGS | G_LIGHT | G_SIZE | G_SCALE | G_PARAM | G_LINK)
#define G_KNOWN (G_ALL | G_JUMPED)
#define SILENT 500u                     /* ms without a word of an actor: his two-bit counters may have gone round */
static const uint16_t k_group[NET_STATE_GROUPS] =
    { G_XY, G_Z, G_YAW, G_TILT, G_LOOK, G_FLAGS, G_LIGHT, G_SIZE, G_SCALE, G_PARAM, G_LINK };

_Static_assert(ENTITY_MAX_SLOTS <= 512, "a slot has nine bits");
_Static_assert(sizeof(NetActor) == 64, "compact");

/* ---- an actor and its record -------------------------------------------------------- */

/* Every actor goes through these two dozen times for each picture: no calls for it. */
static inline float    getf(const Entity *e, unsigned off) { float v; memcpy(&v, e->bytes + off, 4); return v; }
static inline uint32_t getu(const Entity *e, unsigned off) { uint32_t v; memcpy(&v, e->bytes + off, 4); return v; }
static inline void setf(Entity *e, unsigned off, float v) { memcpy(e->bytes + off, &v, 4); }
static inline void setu(Entity *e, unsigned off, uint32_t v) { memcpy(e->bytes + off, &v, 4); }

/* Rounded and within bounds; what is no number is 0. */
static int32_t whole(float v, float steps, int32_t least, int32_t most)
{
    v *= steps;
    if (!(v >= (float)least))
        return v < 0.0f ? least : 0;
    return v >= (float)most ? most : (int32_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

#define TURN 6.28318530717958648f

static uint16_t angle_in(float a)
{
    if (!(a > -100.0f && a < 100.0f))
        a = isfinite(a) ? fmodf(a, TURN) : 0.0f;
    return (uint16_t)whole(a, 65536.0f / TURN, -2000000, 2000000);
}

static float angle_out(uint16_t a) { return (float)(int16_t)a * (TURN / 65536.0f); }

void NetActor_FromEntity(NetActor *a, const Entity *e)
{
    int i;

    for (i = 0; i < 3; i++) {
        a->at[i]    = whole(getf(e, O_AT + 4u * (unsigned)i), NET_STATE_UNIT, -(1 << 19), (1 << 19) - 1);
        a->angle[i] = angle_in(getf(e, O_YAW + 4u * (unsigned)i));
    }
    a->model    = (int16_t)getu(e, O_MODEL);
    a->frame    = (uint8_t)((getu(e, O_FRAME) & 7u) | (getu(e, O_SUB) & 0x1fu) << 3);
    a->light    = (uint8_t)(getu(e, O_COUNTER) >> 4);
    a->radius   = (uint16_t)whole(getf(e, O_RADIUS), 16.0f, 0, 65535);
    a->height   = (uint16_t)whole(getf(e, O_HEIGHT), 16.0f, 0, 65535);
    a->scale[0] = (int16_t)whole(getf(e, O_SCALE_Z), 256.0f, -32768, 32767);
    a->scale[1] = (int16_t)whole(getf(e, O_SCALE_X), 256.0f, -32768, 32767);
    a->scale[2] = (int16_t)whole(getf(e, O_SCALE_Y), 256.0f, -32768, 32767);
    a->effect   = (int16_t)whole(getf(e, O_EFFECT), 1.0f, -32768, 32767);
    a->link     = (int16_t)getu(e, O_LINK);
    a->flags    = getu(e, O_FLAGS) & ~F_JUMPED;
    a->level    = getu(e, O_LEVEL);
    for (i = 0; i < 5; i++) {
        a->param[i] = getf(e, O_PARAM + 4u * (unsigned)i);
        if (!isfinite(a->param[i]) || a->param[i] == 0.0f)
            a->param[i] = 0.0f;         /* also -0: records are compared as bytes */
    }
}

static void place_out(Entity *e, const int32_t at[3], const uint16_t angle[3])
{
    int i;

    for (i = 0; i < 3; i++) {
        setf(e, O_AT + 4u * (unsigned)i, (float)at[i] * (1.0f / NET_STATE_UNIT));
        setf(e, O_YAW + 4u * (unsigned)i, angle_out(angle[i]));
    }
}

void NetActor_ToEntity(const NetActor *a, Entity *e)
{
    int i;

    place_out(e, a->at, a->angle);
    setu(e, O_MODEL, (uint32_t)(int32_t)a->model);
    setu(e, O_FRAME, a->frame & 7u);
    setu(e, O_SUB, (getu(e, O_SUB) & ~0xffu) | (uint32_t)a->frame >> 3);
    setu(e, O_COUNTER, (uint32_t)a->light << 4);
    setf(e, O_RADIUS, (float)a->radius * (1.0f / 16.0f));
    setf(e, O_HEIGHT, (float)a->height * (1.0f / 16.0f));
    setf(e, O_SCALE_Z, (float)a->scale[0] * (1.0f / 256.0f));
    setf(e, O_SCALE_X, (float)a->scale[1] * (1.0f / 256.0f));
    setf(e, O_SCALE_Y, (float)a->scale[2] * (1.0f / 256.0f));
    setf(e, O_EFFECT, (float)a->effect);
    setu(e, O_LINK, (getu(e, O_LINK) & 0xffff0000u) | (uint16_t)a->link);
    setu(e, O_FLAGS, a->flags);
    setu(e, O_LEVEL, a->level);
    for (i = 0; i < 5; i++)
        setf(e, O_PARAM + 4u * (unsigned)i, a->param[i]);
}

static NetActor g_empty;                /* of an empty slot */

static void know_empty(void)
{
    static int known;
    Entity     e;

    if (known)
        return;
    NetEntityDelta_Defaults(&e);
    NetActor_FromEntity(&g_empty, &e);
    known = 1;
}

/* The groups in which two actors differ. */
static unsigned differ(const NetActor *a, const NetActor *b)
{
    unsigned g = 0u;

    if (a->at[0] != b->at[0] || a->at[1] != b->at[1])           g |= G_XY;
    if (a->at[2] != b->at[2])                                   g |= G_Z;
    if (a->angle[0] != b->angle[0])                             g |= G_YAW;
    if (a->angle[1] != b->angle[1] || a->angle[2] != b->angle[2]) g |= G_TILT;
    if (a->model != b->model || a->frame != b->frame)           g |= G_LOOK;
    if (a->flags != b->flags)                                   g |= G_FLAGS;
    if (a->light != b->light || a->level != b->level)           g |= G_LIGHT;
    if (a->radius != b->radius || a->height != b->height)       g |= G_SIZE;
    if (memcmp(a->scale, b->scale, sizeof a->scale) != 0)       g |= G_SCALE;
    if (memcmp(a->param, b->param, sizeof a->param) != 0)       g |= G_PARAM;
    if (a->effect != b->effect || a->link != b->link)           g |= G_LINK;
    return g;
}

static uint8_t *w8(uint8_t *p, unsigned v)  { p[0] = (uint8_t)v; return p + 1; }
static uint8_t *w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); return p + 2; }
static uint8_t *w32(uint8_t *p, uint32_t v) { return w16(w16(p, v & 0xffffu), v >> 16); }
static uint32_t bits_of(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static uint8_t *write_groups(uint8_t *p, const NetActor *a, unsigned g)
{
    int i;

    if (g & G_XY) {                     /* two times 20 bits */
        const uint32_t x = (uint32_t)a->at[0] & 0xfffffu, y = (uint32_t)a->at[1] & 0xfffffu;

        p = w8(w32(p, x | y << 20), y >> 12);
    }
    if (g & G_Z)     p = w8(w16(p, (uint32_t)a->at[2] & 0xffffu), (uint32_t)a->at[2] >> 16 & 0xffu);
    if (g & G_YAW)   p = w16(p, a->angle[0]);
    if (g & G_TILT)  p = w16(w16(p, a->angle[1]), a->angle[2]);
    if (g & G_LOOK)  p = w8(w16(p, (uint16_t)a->model), a->frame);
    if (g & G_FLAGS) p = w32(p, a->flags);
    if (g & G_LIGHT) p = w32(w8(p, a->light), a->level);
    if (g & G_SIZE)  p = w16(w16(p, a->radius), a->height);
    if (g & G_SCALE) p = w16(w16(w16(p, (uint16_t)a->scale[0]), (uint16_t)a->scale[1]), (uint16_t)a->scale[2]);
    if (g & G_PARAM) {                  /* those that are not 0 */
        uint8_t *which = p++;

        for (*which = 0, i = 0; i < 5; i++)
            if (a->param[i] != 0.0f) {
                *which |= (uint8_t)(1u << i);
                p = w32(p, bits_of(a->param[i]));
            }
    }
    if (g & G_LINK)  p = w16(w16(p, (uint16_t)a->effect), (uint16_t)a->link);
    return p;
}

/* Reading never goes past the end: what is not there makes `bad`. */
typedef struct { const uint8_t *p, *end; int bad; } In;

static inline unsigned r8(In *in)
{
    if (in->p >= in->end) {
        in->bad = 1;
        return 0u;
    }
    return *in->p++;
}
static inline unsigned r16(In *in)
{
    const uint8_t *p = in->p;

    if (in->end - p < 2) {
        in->p = in->end;
        in->bad = 1;
        return 0u;
    }
    in->p = p + 2;
    return p[0] | (unsigned)p[1] << 8;
}
static inline uint32_t r32(In *in)
{
    const uint8_t *p = in->p;

    if (in->end - p < 4) {
        in->p = in->end;
        in->bad = 1;
        return 0u;
    }
    in->p = p + 4;
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int32_t  s20(uint32_t v) { return (int32_t)((v & 0xfffffu) ^ 0x80000u) - 0x80000; }

static void read_groups(In *in, NetActor *a, unsigned g)
{
    int i;

    if (g & G_XY) {
        const uint32_t v = r32(in);

        a->at[0] = s20(v);
        a->at[1] = s20(v >> 20 | (uint32_t)r8(in) << 12);
    }
    if (g & G_Z) {
        const uint32_t v = r16(in);

        a->at[2] = s20(v | (uint32_t)r8(in) << 16);
    }
    if (g & G_YAW)   a->angle[0] = (uint16_t)r16(in);
    if (g & G_TILT)  { a->angle[1] = (uint16_t)r16(in); a->angle[2] = (uint16_t)r16(in); }
    if (g & G_LOOK)  { a->model = (int16_t)r16(in); a->frame = (uint8_t)r8(in); }
    if (g & G_FLAGS) a->flags = r32(in);
    if (g & G_LIGHT) { a->light = (uint8_t)r8(in); a->level = r32(in); }
    if (g & G_SIZE)  { a->radius = (uint16_t)r16(in); a->height = (uint16_t)r16(in); }
    if (g & G_SCALE) for (i = 0; i < 3; i++) a->scale[i] = (int16_t)r16(in);
    if (g & G_PARAM) {
        const unsigned which = r8(in);

        in->bad |= which >= 32u;
        for (i = 0; i < 5; i++) {
            const uint32_t v = which >> i & 1u ? r32(in) : 0u;

            in->bad |= (v & 0x7f800000u) == 0x7f800000u;        /* infinite, or no number */
            memcpy(&a->param[i], &v, 4);
        }
    }
    if (g & G_LINK)  { a->effect = (int16_t)r16(in); a->link = (int16_t)r16(in); }
}

/* ---- host ------------------------------------------------------------------------- */

static void peer_clear(NetStatePeer *p)
{
    int i;

    memset(p->confirmed, 0, sizeof p->confirmed);
    memset(p->given, 0, sizeof p->given);
    for (i = 0; i < NET_STATE_RING; i++)
        p->sent[i].open = 0;
    p->number = 0;
    p->input = 0u;
    p->trip = 150;
    p->left = p->candidates = p->next = 0;
}

void NetStateHost_Level(NetStateHost *h, uint8_t epoch)
{
    int i;

    know_empty();
    h->epoch = epoch;
    h->time = h->before = 0u;
    memset(h->newest, 0, sizeof h->newest);
    memset(h->born, 0, sizeof h->born);
    memset(h->moved, 0, sizeof h->moved);
    memset(h->start, 0, sizeof h->start);
    memset(h->from, 0, sizeof h->from);
    memset(h->jumped, 0, sizeof h->jumped);
    memset(h->change, 0, sizeof h->change);
    memset(h->there, 0, sizeof h->there);
    memset(h->serial, 0, sizeof h->serial);
    memset(h->reborn, 0, sizeof h->reborn);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        h->actor[i] = g_empty;
    for (i = 0; i < NET_STATE_CLIENTS; i++)
        peer_clear(&h->peer[i]);
}

static NetStatePeer *peer_of(NetStateHost *h, int client)
{ return client >= 0 && client < NET_STATE_CLIENTS && h->peer[client].active ? &h->peer[client] : NULL; }

void NetStateHost_Join(NetStateHost *h, int client)
{
    if (client < 0 || client >= NET_STATE_CLIENTS)
        return;
    peer_clear(&h->peer[client]);
    h->peer[client].active = 1;
}

void NetStateHost_Leave(NetStateHost *h, int client)
{
    if (client >= 0 && client < NET_STATE_CLIENTS)
        h->peer[client].active = 0;
}

void NetStateHost_Born(NetStateHost *h, int slot)
{
    if (slot >= 0 && slot < ENTITY_MAX_SLOTS)
        h->reborn[slot] = 1;
}

static void slot_changes(NetStateHost *h, int slot, unsigned groups)
{
    int i;

    h->newest[slot] = h->time;
    for (i = 0; i < NET_STATE_GROUPS; i++)
        if (groups & k_group[i])
            h->change[slot][i] = h->time;
}

void NetStateHost_Frame(NetStateHost *h, EntityPool *pool, uint32_t ms)
{
    int slot;

    h->before = h->time;
    h->time = ms > h->time ? ms : h->time + 1u;         /* every frame has a time of its own, and none is 0 */
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        Entity  *e = &pool->slots[slot];
        uint32_t flags = getu(e, O_FLAGS);
        NetActor now;
        unsigned groups;

        if ((flags & ENTITY_FLAG_IN_USE) == 0u) {
            if (h->there[slot]) {
                h->there[slot] = 0;
                h->actor[slot] = g_empty;
                h->newest[slot] = h->time;
            }
            h->reborn[slot] = 0;
            continue;
        }
        NetActor_FromEntity(&now, e);
        if (!h->there[slot] || h->reborn[slot]) {
            h->reborn[slot] = 0;
            h->there[slot] = 1;
            h->serial[slot] = (uint8_t)((h->serial[slot] + 4u) & 15u);
            h->born[slot] = h->moved[slot] = h->time;
            h->start[slot] = h->from[slot] = h->time;
            h->actor[slot] = now;
            slot_changes(h, slot, G_ALL);
            if (flags & F_JUMPED)
                setu(e, O_FLAGS, flags & ~F_JUMPED);
            continue;
        }
        groups = differ(&now, &h->actor[slot]);
        if (flags & F_JUMPED) {
            setu(e, O_FLAGS, flags & ~F_JUMPED);
            h->serial[slot] = (uint8_t)((h->serial[slot] & 12u) | ((h->serial[slot] + 1u) & 3u));
            h->jumped[slot] = h->time;
            groups |= G_XY;             /* a client must hear of it */
        }
        if (groups == 0u)
            continue;
        if (groups & G_PLACE) {
            if (h->moved[slot] != h->before) {
                h->start[slot] = h->before;
                h->from[slot] = h->moved[slot];
            }
            h->moved[slot] = h->time;
        }
        h->actor[slot] = now;
        slot_changes(h, slot, groups);
    }
}

/* Who is nearest goes first; four units for each millisecond somebody waits, and after a second 32, up to more than the
 * world is wide: so nobody waits for long, wherever he is. */
static uint32_t rank_of(const NetStateHost *h, const NetStatePeer *p, int slot, const int32_t near[3])
{
    const int32_t  dx = h->actor[slot].at[0] - near[0], dy = h->actor[slot].at[1] - near[1];
    const uint32_t far = ((uint32_t)(dx < 0 ? -dx : dx) + (uint32_t)(dy < 0 ? -dy : dy)) / NET_STATE_UNIT;
    const uint32_t since = p->given[slot] != 0u ? p->given[slot] : h->born[slot];
    const uint32_t waits = h->time - (since < h->newest[slot] ? since : h->newest[slot]);

    return (1u << 20) + far - (waits < 1000u ? waits * 4u : 4000u + ((waits < 30000u ? waits : 30000u) - 1000u) * 32u);
}

void NetStateHost_Begin(NetStateHost *h, int client, const float near[3], uint32_t input)
{
    static uint32_t rank[ENTITY_MAX_SLOTS];             /* the game's thread only */
    NetStatePeer   *p = peer_of(h, client);
    const uint32_t  again = p != NULL ? p->trip + p->trip / 2u + 20u : 0u;
    int32_t         at[3];
    int             i, k, n = 0, step;

    if (p == NULL)
        return;
    p->input = input;
    p->left = NET_STATE_DATAGRAMS;
    p->next = 0;
    for (i = 0; i < 3; i++)
        at[i] = whole(near[i], NET_STATE_UNIT, -(1 << 19), (1 << 19) - 1);
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        if (h->newest[i] > p->confirmed[i] && (h->newest[i] > p->given[i] || h->time - p->given[i] > again))
            p->order[n++] = (uint16_t)i;
    p->candidates = n;
    if (n * RECORD_MAX <= NET_STATE_BYTES - HEAD)       /* there is room for all, whatever they say */
        return;
    for (i = 0; i < n; i++)
        rank[p->order[i]] = rank_of(h, p, p->order[i], at);
    for (step = n > 121 ? 121 : 40; step > 0; step = step == 121 ? 40 : step == 40 ? 13 : step == 13 ? 4 : step == 4 ? 1 : 0)
        for (i = step; i < n; i++) {
            const uint16_t s = p->order[i];

            for (k = i; k >= step && rank[p->order[k - step]] > rank[s]; k -= step)
                p->order[k] = p->order[k - step];
            p->order[k] = s;
        }
}

static unsigned short_ms(uint32_t ms) { return ms < 254u ? ms : 254u; }

static uint8_t *write_actor(const NetStateHost *h, const NetStatePeer *p, int slot, uint8_t *out)
{
    const uint32_t has = p->confirmed[slot];
    const int      fresh = has < h->born[slot];
    const int      began = h->start[slot] >= has && h->moved[slot] - h->start[slot] < LONGER;     /* after what he has */
    unsigned       head = (unsigned)slot | (unsigned)h->serial[slot] << R_SERIAL_SHIFT, g = 0u;
    int            i;

    if (!h->there[slot])
        return w16(out, head | R_GONE);
    if (fresh) {
        head |= R_FRESH;
        g = differ(&h->actor[slot], &g_empty);
    } else {
        for (i = 0; i < NET_STATE_GROUPS; i++)
            if (h->change[slot][i] > has)
                g |= k_group[i];
        if (h->jumped[slot] > has)
            g |= G_JUMPED;
    }
    if ((g & G_PLACE) != 0u && (h->moved[slot] != h->time || began))
        head |= R_TIMED;
    if (g >> 8)
        g |= G_MORE;
    out = w8(w16(out, head), g & 0xffu);
    if (g & G_MORE)
        out = w8(out, g >> 8);
    if (head & R_TIMED)
        out = w8(w8(w8(out, short_ms(h->time - h->moved[slot])), began ? h->moved[slot] - h->start[slot] : LONGER),
                 short_ms(h->start[slot] - h->from[slot]));
    return write_groups(out, &h->actor[slot], g);
}

int NetStateHost_Write(NetStateHost *h, int client, uint8_t out[NET_STATE_BYTES])
{
    NetStatePeer *p = peer_of(h, client);
    NetStateSent *s;
    uint8_t      *at;

    if (p == NULL || p->left <= 0 || (p->left < NET_STATE_DATAGRAMS && p->next >= p->candidates))
        return 0;
    p->left--;
    s = &p->sent[p->number % NET_STATE_RING];
    s->number = p->number++;
    s->time = h->time;
    s->named = 0;
    s->open = 1;
    at = w32(w32(w16(w8(w8(out, NET_STATE_TYPE), h->epoch), s->number), h->time), p->input);
    while (p->next < p->candidates && s->named < NET_STATE_NAMED && out + NET_STATE_BYTES - at >= RECORD_MAX) {
        const int slot = p->order[p->next++];

        at = write_actor(h, p, slot, at);
        p->given[slot] = h->time;
        s->slot[s->named++] = (uint16_t)slot;
    }
    return (int)(at - out);
}

static void confirm(NetStatePeer *p, uint16_t number, uint32_t ms)
{
    NetStateSent *s = &p->sent[number % NET_STATE_RING];
    int           i;

    if (!s->open || s->number != number)
        return;
    s->open = 0;
    if (ms >= s->time) {
        const uint32_t took = ms - s->time < 1000u ? ms - s->time : 1000u;

        p->trip = (uint16_t)((p->trip * 7u + took + 4u) / 8u);
    }
    for (i = 0; i < s->named; i++)
        if (p->confirmed[s->slot[i]] < s->time)
            p->confirmed[s->slot[i]] = s->time;
}

/* Later ones are there and this one is not: what it said is due again at once, and not only after a round trip. */
static void lost(NetStatePeer *p, uint16_t number)
{
    NetStateSent *s = &p->sent[number % NET_STATE_RING];
    int           i;

    if (!s->open || s->number != number)
        return;
    s->open = 0;
    for (i = 0; i < s->named; i++)
        if (p->given[s->slot[i]] == s->time)
            p->given[s->slot[i]] = p->confirmed[s->slot[i]];
}

void NetStateHost_Confirm(NetStateHost *h, int client, uint8_t epoch, uint16_t newest, uint32_t bits, uint32_t ms)
{
    NetStatePeer *p = peer_of(h, client);
    int           i;

    if (p == NULL || epoch != h->epoch)
        return;
    confirm(p, newest, ms);
    for (i = 0; i < 32; i++)
        if (bits >> i & 1u)
            confirm(p, (uint16_t)(newest - 1 - i), ms);
        else if (i >= OVERTAKEN)
            lost(p, (uint16_t)(newest - 1 - i));
}

int NetStateHost_Behind(const NetStateHost *h, int client)
{
    int i, n = 0;

    if (client < 0 || client >= NET_STATE_CLIENTS || !h->peer[client].active)
        return 0;
    for (i = 0; i < ENTITY_MAX_SLOTS; i++)
        n += h->newest[i] > h->peer[client].confirmed[i];
    return n;
}

/* ---- client: reading ----------------------------------------------------------------- */

void NetStateClient_Level(NetStateClient *c, uint8_t epoch)
{
    know_empty();
    memset(c, 0, sizeof *c);
    c->epoch = epoch;
}

typedef struct { int slot, fresh, gone, timed; unsigned serial, groups; uint32_t age, step, stay; } Head;

static void read_head(In *in, Head *r)
{
    const unsigned v = r16(in);

    memset(r, 0, sizeof *r);
    r->slot   = (int)(v & R_SLOT);
    r->fresh  = (v & R_FRESH) != 0u;
    r->gone   = (v & R_GONE) != 0u;
    r->timed  = (v & R_TIMED) != 0u;
    r->serial = v >> R_SERIAL_SHIFT;
    in->bad |= r->slot >= ENTITY_MAX_SLOTS || (r->gone && (r->fresh || r->timed));
    if (r->gone)
        return;
    r->groups = r8(in);
    if (r->groups & G_MORE)
        r->groups = (r->groups & ~(unsigned)G_MORE) | r8(in) << 8;
    in->bad |= (r->groups & ~(unsigned)G_KNOWN) != 0u;
    if (r->timed) {
        r->age  = r8(in);
        r->step = r8(in);
        r->stay = r8(in);
    }
}

/* Is there somebody in the slot whom a record that is not FRESH can change? */
static int known(const NetStateClient *c, int slot) { return c->count[slot] != 0 && c->kept[slot][c->last[slot]].there; }

/* Everything makes sense, or nothing is used. */
static int sound(const NetStateClient *c, In in, uint32_t time)
{
    uint8_t seen[ENTITY_MAX_SLOTS / 8] = { 0 };

    while (!in.bad && in.p < in.end) {
        NetActor a = g_empty;
        Head     r;

        read_head(&in, &r);
        if (in.bad)
            break;
        if (seen[r.slot >> 3] >> (r.slot & 7) & 1u)
            return 0;                   /* twice in one datagram */
        seen[r.slot >> 3] |= (uint8_t)(1u << (r.slot & 7));
        if (r.gone)
            continue;
        /* A change of somebody the client does not have, or of another life: the host cannot think he was confirmed. */
        if (!r.fresh && c->told[r.slot] < time && (!known(c, r.slot) || (r.serial ^ c->serial[r.slot]) >> 2 != 0u))
            return 0;
        read_groups(&in, &a, r.groups);
    }
    return !in.bad;
}

static void use(NetStateClient *c, In *in, uint32_t time)
{
    Head          r;
    NetStateKept *was, *is, now;
    int           other, silent;

    read_head(in, &r);
    memset(&now, 0, sizeof now);
    if (time <= c->told[r.slot]) {      /* overtaken by a newer one, which holds all of this */
        if (!r.gone)
            read_groups(in, &now.a, r.groups);
        return;
    }
    was = c->count[r.slot] != 0 ? &c->kept[r.slot][c->last[r.slot]] : NULL;
    now.a = r.fresh || r.gone || was == NULL ? g_empty : was->a;
    if (!r.gone)
        read_groups(in, &now.a, r.groups);
    now.there = !r.gone;
    now.time = r.age < time ? time - r.age : 1u;
    now.until = time;
    silent = time - c->told[r.slot] > SILENT;
    other = was == NULL || !was->there || r.gone || r.serial >> 2 != c->serial[r.slot] >> 2 || (r.fresh && silent);
    now.steps = other || r.serial != c->serial[r.slot] || ((r.groups & G_JUMPED) != 0u && silent);
    c->serial[r.slot] = (uint8_t)r.serial;
    c->told[r.slot] = time;
    c->settled[r.slot] = 0;
    if (was != NULL && !now.steps && differ(&was->a, &now.a) == 0u) {
        was->until = time;              /* what he has already */
        return;
    }
    if (was != NULL && r.gone && !was->there)
        return;
    /* It stood there until it began to move; but not if that was another place, of which the word was lost. */
    if (was != NULL && r.timed && r.step != LONGER && now.time > r.step + r.stay && now.time - r.step > was->until &&
        (r.stay >= 254u || was->until >= now.time - r.step - r.stay))
        was->until = now.time - r.step;
    if (was != NULL && now.time <= was->time)
        now.time = was->time + 1u;
    if (was != NULL && was->until >= now.time)
        was->until = now.time - 1u;
    if (now.until < now.time)
        now.until = now.time;
    c->last[r.slot] = (uint8_t)((c->last[r.slot] + (was != NULL)) % NET_STATE_KEPT);
    is = &c->kept[r.slot][c->last[r.slot]];
    *is = now;
    if (c->count[r.slot] < NET_STATE_KEPT)
        c->count[r.slot]++;
}

/* The host's clock as seen from here: the datagrams that took the shortest way tell it, the others how much it varies. */
static void hear_clock(NetStateClient *c, uint32_t time, uint32_t own)
{
    int32_t late, off;

    if (c->heard == 0) {
        c->base = time - own;
        c->gap = 33 * 16;
        c->vary = 10 * 16;
    } else if (time > c->time && time - c->time < 200u) {
        c->gap += ((int32_t)(time - c->time) * 16 - c->gap) / 8;
    }
    off = (int32_t)(time - own - c->base);
    late = off > -5000 && off < 5000 ? c->offset - off * 16 : 1 << 20;
    if (late < -1000 * 16 || late > 3000 * 16) {        /* the host's clock was set, or he stopped for long */
        c->base = time - own;
        c->offset = 0;
        return;
    }
    if (late < 0) {
        c->offset -= late;
        late = 0;
    } else {
        c->offset -= late / 256;
    }
    c->vary += late > c->vary ? (late - c->vary) / 4 : (late - c->vary) / 64;
}

int NetStateClient_Read(NetStateClient *c, const uint8_t *data, int size, uint32_t own)
{
    In       in = { data, data + (size > 0 ? size : 0), 0 };
    unsigned type, epoch;
    uint16_t number;
    uint32_t time, input;
    int      ahead;

    type   = r8(&in);
    epoch  = r8(&in);
    number = (uint16_t)r16(&in);
    time   = r32(&in);
    input  = r32(&in);
    if (in.bad || size > NET_STATE_BYTES || type != NET_STATE_TYPE || time == 0u) {
        c->refused++;
        return 0;
    }
    if (epoch != c->epoch)
        return 0;
    ahead = c->heard != 0 ? (int16_t)(uint16_t)(number - c->newest) : 1;
    if (ahead == 0 || ahead < -32 || (ahead < 0 && c->bits >> (-ahead - 1) & 1u)) {
        c->late++;
        return 0;
    }
    /* Numbers and times go up together. */
    if ((ahead > 0 && time < c->time) || (ahead < 0 && time > c->time) || !sound(c, in, time)) {
        c->refused++;
        return 0;
    }
    if (ahead > 0)                      /* one that was overtaken says nothing about the clock */
        hear_clock(c, time, own);
    if (c->heard == 0) {
        c->newest = number;
    } else if (ahead > 0) {
        c->bits = ahead > 32 ? 0u : (ahead == 32 ? 0u : c->bits << ahead) | 1u << (ahead - 1);
        c->newest = number;
    } else {
        c->bits |= 1u << (-ahead - 1);
    }
    c->heard++;
    if (time > c->time)
        c->time = time;
    if (ahead > 0)
        c->input = input;
    while (in.p < in.end)
        use(c, &in, time);
    return 1;
}

/* ---- client: drawing ----------------------------------------------------------------- */

uint32_t NetStateClient_Clock(NetStateClient *c, uint32_t own)
{
    const int32_t ms = (int32_t)(own - c->ownBefore), went = (ms < 0 ? -1 : ms < 5000 ? ms : 5000) * 16;
    const int32_t behind = c->gap + c->gap / 2 + c->vary;       /* a frame may be lost, and is mostly not missed */
    int64_t       want, now;
    int32_t       step;

    c->ownBefore = own;
    if (c->heard == 0)
        return 0u;
    want = ((int64_t)(uint32_t)(own + c->base) * 16) + c->offset - (behind < MOST_BEHIND * 16 ? behind : MOST_BEHIND * 16);
    if (want < 16)
        want = 16;
    now = (int64_t)c->shown * 16 + c->shownPart;
    if (c->shown == 0u || want - now > 1000 * 16 || now - want > 1000 * 16 || went < 0) {
        now = c->shown != 0u && want < now ? now : want;        /* it waits until it is right */
    } else {                            /* a tenth faster or slower until it is right; it never goes back */
        const int32_t most = went / 10;
        int64_t       off = want - (now + went);

        step = off > most ? most : off < -most ? -most : (int32_t)off;
        now += went + step;
    }
    c->shown = (uint32_t)(now / 16);
    c->shownPart = (int32_t)(now % 16);
    return c->shown;
}

static int32_t between(int32_t a, int32_t b, float t) { const float d = (float)(b - a) * t; return a + (int32_t)(d < 0.0f ? d - 0.5f : d + 0.5f); }

/* Where it is `t` of the way from p to n; more than 1 = beyond. */
static void place_between(Entity *e, const NetActor *p, const NetActor *n, float t)
{
    int32_t  at[3];
    uint16_t angle[3];
    int      i;

    for (i = 0; i < 3; i++) {
        at[i] = between(p->at[i], n->at[i], t);
        angle[i] = (uint16_t)(p->angle[i] + between(0, (int16_t)(uint16_t)(n->angle[i] - p->angle[i]), t));
    }
    place_out(e, at, angle);
}

/* One actor at c->shown. */
static void show(NetStateClient *c, int slot, Entity *e)
{
    const uint32_t      t = c->shown;
    int                 k, i = c->last[slot];
    const NetStateKept *n = &c->kept[slot][i], *p = NULL;       /* the first state after t, or the newest; the one before it */

    for (k = 1; k < c->count[slot] && p == NULL; k++) {
        const NetStateKept *q;

        i = (i + NET_STATE_KEPT - 1) % NET_STATE_KEPT;
        q = &c->kept[slot][i];
        if (t >= q->time)
            p = q;
        else
            n = q;
    }
    if (t >= n->time) {                 /* the newest there is */
        const uint32_t went = p != NULL ? n->time - p->until : 0u;

        if (!n->there)
            NetEntityDelta_Defaults(e);
        else
            NetActor_ToEntity(&n->a, e);
        if (!n->there || n->time != n->until || n->until != c->time) {
            c->settled[slot] = 1;       /* newer states do not name it: it stands */
        } else if (p != NULL && !n->steps && t > n->time && went > 0u && went <= 250u && (differ(&p->a, &n->a) & G_PLACE)) {
            /* It moved in the last state that came: it goes on for a little. */
            const uint32_t on = t - n->time < NET_STATE_ONWARD ? t - n->time : NET_STATE_ONWARD;

            place_between(e, &p->a, &n->a, 1.0f + (float)on / (float)went);
        }
    } else if (p == NULL) {             /* before all that is kept: either it was not there yet, or that is forgotten */
        if (c->count[slot] < NET_STATE_KEPT)
            NetEntityDelta_Defaults(e);
        else
            NetActor_ToEntity(&n->a, e);
    } else if (!p->there) {
        NetEntityDelta_Defaults(e);
    } else {
        NetActor_ToEntity(&p->a, e);
        if (!n->steps && t > p->until)
            place_between(e, &p->a, &n->a, (float)(t - p->until) / (float)(n->time - p->until));
    }
}

int NetStateClient_Show(NetStateClient *c, EntityPool *pool)
{
    int slot, n = 0;

    if (c->shown == 0u)
        return 0;
    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++)
        if (c->count[slot] != 0 && !c->settled[slot]) {
            show(c, slot, &pool->slots[slot]);
            c->drawn[n++] = (uint16_t)slot;
        }
    return n;
}

int NetStateClient_Newest(const NetStateClient *c, int slot, Entity *out)
{
    if (slot < 0 || slot >= ENTITY_MAX_SLOTS || !known(c, slot))
        return 0;
    NetActor_ToEntity(&c->kept[slot][c->last[slot]].a, out);
    return 1;
}
