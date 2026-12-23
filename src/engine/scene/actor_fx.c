/*
 * actor_fx.c - the effects of actors; see actor_fx.h.
 *
 * PORT DECISIONS: random numbers of its own, so that a picture cannot change a fight. An actor
 * that is further from its last place than its speed can explain is taken for another one in the
 * same slot, or for one that was teleported: it starts anew and trails nothing. Retail draws a few
 * sprites on the way there.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "actor_fx.h"

#include <math.h>
#include <string.h>

#include "render/particle.h"
#include "render/sprite/sprite.h"
#include "seq/seq.h"

#define PI            3.1415927f
#define HALF_PI       1.5707964f
#define BRIGHT        SPRITE_AF_FULLBRIGHT
#define OVER          SPRITE_AF_BLEND
#define UNDER         SPRITE_AF_BLEND_REV
#define FALLS         0x00000008u         /* a_gravity 2400 */
#define FALLS_SLOWLY  0x00800000u         /* a_lowgravity 1200 */
#define INSTANT       0.02f               /* drawn once, at any frame rate */
#define FX_JUMP       64.0f               /* further than twice its speed allows */

/* How a sprite changes from frame to frame. */
enum { STILL, SHRINK, SHRINK_FAST, SHRINK_BY, TUMBLE, SPIN, SMOKE, FADE, RISE, DRIFT };

static Scene_FxPuff g_puff[SCENE_FX_PUFFS];
static int          g_count;              /* used ones */
static struct { float at[3], phase; int effect, seen, over; } g_slot[SCENE_FX_ACTORS];
static int          g_frame, g_thrift;

void Scene_FxThrift(int on) { g_thrift = on; }

static struct {
    float             dt, now;
    Ren_ParticlePool *particles;
    Scene_FxLineFn    line;
    void             *user;
} F;

/* ---- random numbers ---- */

static uint32_t g_seed = 1u;
static int raw(void) { g_seed = g_seed * 214013u + 2531011u; return (int) (g_seed >> 16 & 0x7fffu); }
static float unit(void) { return (float) raw() * (1.0f / 32767.0f); }
static float half(void) { return unit() - 0.5f; }
static int byte(void) { return raw() * 255 / 32767; }
static int number(float f) { return f >= 1.0f ? (f < 1000.0f ? (int) f : 1000) : 0; }
/* How often a loop runs that counts while it is below `f`. */
static int turns(float f) { return f > 0.0f ? (f < 1000.0f ? (int) ceilf(f) : 1000) : 0; }
/* About `rate` / 256 times a second, never twice in a frame. */
static int due(float rate) { return (int) (F.dt * rate) > byte(); }

/* ---- the sprites ---- */

/* A new sprite, showing the animation `state`. When all are taken the caller gets one that is
 * never drawn. */
static Scene_FxPuff *puff(float state, const float at[3], uint32_t flags, float life)
{
    static Scene_FxPuff none;
    Scene_FxPuff       *p = &none;
    SeqFrame            fr;
    int                 i, start = -1;

    for (i = 0; i < SCENE_FX_PUFFS && g_count < SCENE_FX_PUFFS; i++)
        if (!g_puff[i].used) {
            p = &g_puff[i];
            break;
        }
    memset(p, 0, sizeof *p);
    if (!(state >= 0.0f && state < 32768.0f) || !Seq_StartFrameForState((int) state, &start) ||
        !Seq_FrameAt(start, &fr))
        return p;
    if (p != &none) {
        p->used = 1;
        g_count++;
    }
    memcpy(p->at, at, sizeof p->at);
    p->hscale = p->vscale = 1.0f;
    p->type = SPRITE_TYPE_FLOOR;
    p->frame = start;
    p->next = F.now + fr.duration + unit() * 0.127f;
    p->flags = flags;
    p->life = life;
    return p;
}

static void size(Scene_FxPuff *p, float h, float v) { p->hscale = h; p->vscale = v; }
static void drop(Scene_FxPuff *p)
{
    p->used = 0;
    g_count--;
}

/* On to the frame that is due. 0 = its animation has ended, and with it the sprite. */
static int animate(Scene_FxPuff *p)
{
    SeqFrame fr;
    int      guard;

    for (guard = 0; p->next > 0.0f && p->next <= F.now && guard < 64; guard++) {
        const int now = Seq_FrameAt(p->frame, &fr);
        const float shown = fr.duration;

        if (!now)
            return 0;
        if (fr.next < 1)
            return p->life > 0.0f;
        p->frame = fr.next;
        if (shown != 0.0f && Seq_FrameAt(p->frame, &fr))
            p->next += fr.duration;
    }
    return 1;
}

/* 0x428210, 0x4283b0, 0x428510, 0x428540, 0x428750, 0x428770, 0x4287a0, 0x4287f0, 0x428820 */
static void think(Scene_FxPuff *p)
{
    int i;

    switch (p->think) {
    case SHRINK:      p->hscale -= F.dt; p->vscale -= F.dt; break;
    case SHRINK_FAST: p->hscale -= F.dt * 0.7f; p->vscale -= F.dt * 2.0f; break;
    case SHRINK_BY:   p->hscale *= 1.0f - F.dt * 2.5f; p->vscale = p->hscale; break;
    case TUMBLE:      p->pitch -= F.dt * 0.5f; break;
    case SPIN:        p->yaw -= F.dt * 10.0f; break;
    case SMOKE:
        for (; p->clock <= F.now; p->clock += 0.1f)
            size(p, p->hscale - 0.08f, p->vscale - 0.08f);
        if (p->life < 0.25f)
            p->flags = (p->flags & ~OVER) | UNDER;
        break;
    case FADE:
        if (p->life < 0.15f)
            p->flags = (p->flags & ~OVER) | UNDER;
        break;
    case RISE:        p->hscale *= 0.9f - F.dt; p->yaw += F.dt * 30.0f; break;
    case DRIFT:
        p->at[2] -= 3.0f;
        for (i = 0; i < 3; i++)
            p->vel[i] *= 1.0f - F.dt * 6.0f;
        break;
    default: break;
    }
}

void Scene_FxStep(void)
{
    int i, k;

    if (g_count == 0 || !(F.dt > 0.0f))
        return;
    for (i = 0; i < SCENE_FX_PUFFS; i++) {
        Scene_FxPuff *p = &g_puff[i];

        if (!p->used)
            continue;
        if (!animate(p)) {
            drop(p);
            continue;
        }
        think(p);
        if (p->flags & (FALLS | FALLS_SLOWLY))
            p->vel[2] -= (p->flags & FALLS ? 2400.0f : 1200.0f) * F.dt;
        for (k = 0; k < 3; k++)
            p->at[k] += p->vel[k] * F.dt;
        if (p->life > 0.0f) {
            if (F.dt + 0.01f < p->life)
                p->life -= F.dt;
            else
                p->done = 1;              /* this picture is its last */
        }
    }
}

const Scene_FxPuff *Scene_FxPuffAt(int i) { return &g_puff[i]; }
int Scene_FxCount(void) { return g_count; }

void Scene_FxReset(void)
{
    memset(g_puff, 0, sizeof g_puff);
    memset(g_slot, 0, sizeof g_slot);
    g_count = 0;
}

void Scene_FxBegin(float dt, Ren_ParticlePool *particles, Scene_FxLineFn line, void *user)
{
    int i;

    F.dt = dt;
    F.now += dt;
    F.particles = particles;
    F.line = line;
    F.user = user;
    if (!(dt > 0.0f))
        return;
    g_frame++;
    if (F.now > 4096.0f) {                /* a float counts in fine steps only so far */
        for (i = 0; i < SCENE_FX_PUFFS; i++) {
            g_puff[i].next -= 4096.0f;
            g_puff[i].clock -= 4096.0f;
        }
        F.now -= 4096.0f;
    }
    for (i = 0; g_count > 0 && i < SCENE_FX_PUFFS; i++)
        if (g_puff[i].used && g_puff[i].done)
            drop(&g_puff[i]);
}

/* ---- the effects ---- */

static void go(float out[3], const float at[3], const float way[3], float f)
{
    int i;

    for (i = 0; i < 3; i++)
        out[i] = at[i] + way[i] * f;
}

static void particles(int type, int sub, const float at[3], const float vec[3], float f)
{
    if (F.particles != NULL)
        (void) Ren_ParticleSpawn(F.particles, type, sub, at, f, 2, vec);
}

/* 0x424430, 0x4285b0: smoke that rises from a fire, `n` clouds of it. */
static void smoke(float state, const float at[3], int n)
{
    for (; n > 0; n--) {
        Scene_FxPuff *p = puff(state, at, OVER, 0.5f);

        p->vel[0] = half() * 300.0f;
        p->vel[1] = half() * 300.0f;
        p->vel[2] = 150.0f + unit() * 350.0f;
        p->yaw = unit() * 2.0f * PI;
        p->think = SHRINK;
        size(p, 1.7f, 1.7f);
    }
}

/* 0x428070, 0x428230: a piece that flies off. */
static void piece(const Scene_FxActor *a, int gore)
{
    Scene_FxPuff *p = puff(byte() % 2 != 0 ? a->p[0] : a->p[1], a->at, gore ? FALLS_SLOWLY : FALLS,
                           gore ? 2.0f : 0.85f);

    p->type = SPRITE_TYPE_FULL;
    p->tint = a->tint;
    p->vel[0] = half() * a->p[3] * 0.25f;
    p->vel[1] = half() * a->p[3] * 0.25f;
    p->vel[2] = !gore ? 1250.0f : a->p[3] >= 175.0f ? 800.0f : 500.0f;
    p->yaw = atan2f(p->vel[1], p->vel[0]);
    p->pitch = gore ? 1.0f : 0.0f;
    p->think = gore ? TUMBLE : SPIN;
}

/* 0x423c50: the smoke of a rocket, across its path from `from`. */
static void trail(const Scene_FxActor *a, const float from[3])
{
    const float steps = F.dt * 30.0f < 1.0f ? 1.0f : F.dt * 30.0f;
    const float speed = sqrtf(a->vel[0] * a->vel[0] + a->vel[1] * a->vel[1] + a->vel[2] * a->vel[2]);
    float       d[3] = { 1.0f, 0.0f, 0.0f }, side[3], over[3], at[3], n;
    int         i, k;

    for (i = 0; speed >= 0.01f && i < 3; i++)
        d[i] = a->vel[i] / speed;
    side[0] = d[1]; side[1] = -d[0]; side[2] = d[2];
    over[0] = d[2] * d[1] + d[0] * d[2];
    over[1] = d[2] * d[1] - d[2] * d[0];
    over[2] = -d[0] * d[0] - d[1] * d[1];
    for (n = steps, i = 0; n > 0.0f; n -= 1.0f, i++) {
        if (n < 1.0f && n < unit())
            continue;
        for (k = 0; k < 3; k++)
            at[k] = from[k] + (a->at[k] - from[k]) / steps * (float) i;
        for (k = 0; k < 4; k++) {
            Scene_FxPuff *p = puff(a->p[0], at, OVER, 0.4f);

            p->vel[2] = 50.0f;
            go(p->vel, p->vel, side, half() * a->p[1]);
            go(p->vel, p->vel, over, half() * a->p[1]);
            p->yaw = a->yaw;
            p->think = SMOKE;
            p->clock = F.now + 0.3f;
        }
    }
}

/* 0x424030: a flame, sprites that grow along the way, and now and then smoke at its end. */
static void flame(const Scene_FxActor *a)
{
    const float level = cosf(a->p[3]);
    float       step[3] = { cosf(a->yaw) * level, sinf(a->yaw) * level, sinf(a->p[3]) };
    float       at[3], spin = 0.0f, grow = 12.0f;
    int         i, n = number(a->p[4]);

    memcpy(at, a->at, sizeof at);
    for (i = 0; i < n; i++, spin -= a->p[2] * 0.035f, grow *= 1.2f) {
        Scene_FxPuff *p = puff(a->p[0], at, BRIGHT, INSTANT);

        size(p, 0.5f + (float) i * 0.2f, 0.5f + (float) i * 0.2f);
        p->frame = a->frame;
        p->yaw = a->yaw + spin;
        if (!g_thrift || (i & 1) == 0) {
            p = puff(a->p[0], at, BRIGHT | OVER, INSTANT);
            p->at[2] -= 5.0f;
            size(p, 0.6f + (float) i * 0.3f, 0.6f + (float) i * 0.3f);
            p->frame = a->frame;
            p->yaw = a->yaw + spin;
        }
        go(at, at, step, grow);
    }
    if (due(g_thrift ? 640.0f : 1280.0f) && a->p[4] < 8.0f) {
        go(at, at, step, grow * 0.5f);
        at[2] += 16.0f;
        smoke(a->p[1], at, byte() % 3);
    }
}

/* 0x424820: the actor's own sprite again and again, 32 units apart: a beam. */
static void beam(const Scene_FxActor *a)
{
    const float step[3] = { cosf(a->yaw) * cosf(a->pitch), sinf(a->yaw) * cosf(a->pitch),
                            sinf(a->pitch) };
    float       at[3];
    int         i, n = number(a->p[1]);

    for (i = 0; i < n; i++) {
        Scene_FxPuff *p;

        go(at, a->at, step, 32.0f * (float) i);
        p = puff(a->p[0], at, BRIGHT, INSTANT);
        p->hscale = a->hscale;
        p->frame = a->frame;
        p->yaw = a->yaw;
    }
}

/* 0x424b10: two flames crossing each other. */
static void fire(const Scene_FxActor *a)
{
    Scene_FxPuff *p, *q;
    float         at[3] = { a->at[0], a->at[1], a->at[2] };
    const int     fixed = (int) a->p[2] == 2;

    if (!due(1280.0f))
        return;
    at[0] += half() * 10.0f;
    at[1] += half() * 10.0f;
    p = puff(a->p[0], at, BRIGHT | OVER, 0.3f);
    p->type = a->type;
    p->yaw = fixed ? a->yaw : unit() * PI;
    p->pitch = a->pitch + HALF_PI;
    p->think = SHRINK_FAST;
    size(p, a->hscale * 0.7f, a->vscale * 1.4f);
    q = puff(a->p[0], at, BRIGHT | OVER, 0.3f);
    q->type = a->type;
    q->yaw = fixed ? a->yaw : p->yaw + HALF_PI;
    q->pitch = a->pitch + HALF_PI;
    q->think = SHRINK_FAST;
    size(q, a->hscale * 0.7f * 0.7f, a->vscale * 1.4f);
}

/* 0x424e20: streaks along the way since the last frame, one every p[1] units or so. PINNED: they
 * are as many units apart as there are of them. */
static void streaks(const Scene_FxActor *a, const float from[3])
{
    const float d[3] = { a->at[0] - from[0], a->at[1] - from[1], a->at[2] - from[2] };
    const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const int   every = number(a->p[1]), n = every > 0 ? (int) ((float) (int) l / (float) every + 2.5f) : 0;
    float       at[3];
    int         i;

    for (i = 0; i < n && i < SCENE_FX_PUFFS; i++) {
        Scene_FxPuff *p;

        go(at, from, d, (float) (i * n) / l);
        at[2] += a->centre * a->height;
        p = puff(a->p[0], at, BRIGHT, 0.15f);
        p->type = SPRITE_TYPE_FULL;
        p->yaw = atan2f(d[1], d[0]);
        p->pitch = a->pitch;
        size(p, a->hscale, a->vscale);
    }
}

/* 0x425ac0: a ring of blast, once. */
static void ring(const Scene_FxActor *a)
{
    const float    c = a->p[2];
    const uint32_t flags = BRIGHT | (c > 2.9f ? UNDER : c > 1.9f ? OVER : 0u);
    Scene_FxPuff  *p = puff(a->p[0], a->at, flags, 0.51f);
    int            i;

    p->yaw = a->yaw;
    size(p, c, c);
    for (i = 0; i < 6; i++) {
        p = puff(a->p[1], a->at, flags, 0.51f);
        p->type = SPRITE_TYPE_FULL;
        p->yaw = (float) i * PI / 6.0f;
        p->pitch = HALF_PI;
        size(p, c, c * 0.5f);
    }
}

/* One sprite going round the middle of the actor on a tilting circle. */
static Scene_FxPuff *orbit(const Scene_FxActor *a, float state, float reach, float yaw, float tilt,
                           uint32_t flags, float life)
{
    Scene_FxPuff *p = puff(state, a->at, flags, life);

    p->at[0] += reach * cosf(yaw) * cosf(tilt);
    p->at[1] += reach * sinf(yaw) * cosf(tilt);
    p->at[2] += a->height * 0.5f + reach * sinf(tilt);
    p->yaw = yaw;
    return p;
}

/* 0x426060: a net of twenty threads from the actor to the point in p[0..2]. */
static void net(const Scene_FxActor *a)
{
    static const uint8_t thread[20][2] = {
        { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 4 }, { 4, 0 }, { 5, 6 }, { 6, 7 }, { 7, 8 }, { 8, 9 },
        { 9, 5 }, { 0, 5 }, { 1, 6 }, { 2, 7 }, { 3, 8 }, { 4, 9 }, { 5, 10 }, { 6, 10 },
        { 7, 10 }, { 8, 10 }, { 9, 10 }
    };
    const float x = a->p[0] - a->at[0], y = a->p[1] - a->at[1], z = a->p[2] - a->at[2];
    const float l = sqrtf(x * x + y * y + z * z), t = atan2f(y, x), c = cosf(t), s = sinf(t);
    const float f = l >= 80.0f ? 120.0f / l : 1.5f, w = a->p[3] * f, h = a->height * f;
    const float knot[11][3] = {
        { w, -2.0f * w, 5.0f }, { l, 0.0f, z }, { w, 2.0f * w, 5.0f }, { -2.0f * w, w, 5.0f },
        { -2.0f * w, -w, 5.0f }, { 0.6f * w, -1.2f * w, 0.5f * h }, { 0.6f * l, 0.0f, 0.5f * (h + z) },
        { 0.6f * w, 1.2f * w, 0.5f * h }, { -1.2f * w, 0.6f * w, 0.5f * h },
        { -1.2f * w, -0.6f * w, 0.5f * h }, { 0.0f, 0.0f, h }
    };
    int         glow = (int) fmodf(F.now * 32.0f, 16.0f), i, k;

    glow = glow > 7 ? 15 - glow : glow;
    for (i = 0; F.line != NULL && i < 20; i++) {
        float e[2][3], at[2][3], off[3], n;

        for (k = 0; k < 2; k++) {
            const float *q = knot[thread[i][k]];

            e[k][0] = a->at[0] + q[0] * c - q[1] * s;
            e[k][1] = a->at[1] + q[0] * s + q[1] * c;
            e[k][2] = a->at[2] + q[2];
        }
        off[0] = e[1][1] - e[0][1];
        off[1] = e[0][0] - e[1][0];
        off[2] = -3.0f;
        n = sqrtf(off[0] * off[0] + off[1] * off[1] + 9.0f);
        go(at[0], e[0], off, 1.0f / n);
        go(at[1], e[1], off, 1.0f / n);
        F.line(F.user, at[0], at[1], glow + 0xa8, a->flags);
        F.line(F.user, e[0], e[1], glow + 0xa4, a->flags);
    }
}

/* 0x426ed0 (54) and 0x427220 (56): pictures of a thrown or shot thing along its way; those of the
 * plasma wind around it. */
static void wake(const Scene_FxActor *a, const float from[3], float *phase)
{
    const int   plasma = a->effect == 56;
    const float rate = F.dt * (plasma ? 20.0f : 30.0f), steps = rate < 1.0f ? 1.0f : rate;
    const float nine[3] = { 9.0f, 0.0f, 0.0f };
    float       n, at[3];
    int         i, k;

    for (n = steps, i = 0; n > 0.0f; n -= 1.0f, i++) {
        Scene_FxPuff *p;
        int           strand = plasma ? number(a->p[2] * 0.15f) : 1;
        float         turn = *phase;

        if (n < 1.0f && n < unit())
            continue;
        for (k = 0; k < 3; k++)
            at[k] = from[k] + (a->at[k] - from[k]) / steps * (float) i;
        for (; strand > 0; strand--, turn += 8.482301f) {
            if (plasma) {
                const float yaw = a->yaw + turn * 0.2f;
                const float tilt = 0.5f * (turn > PI ? turn - 2.0f * PI * ceilf((turn - PI) / (2.0f * PI))
                                                     : turn);

                p = puff(a->p[0], at, BRIGHT, 0.3f);
                p->at[0] += a->p[2] * cosf(yaw) * cosf(tilt);
                p->at[1] += a->p[2] * sinf(yaw) * cosf(tilt);
                p->at[2] += a->height * 0.5f + a->p[2] * sinf(tilt);
                p->think = DRIFT;
                size(p, a->hscale, a->vscale);
            } else {
                p = puff(a->p[0], at, UNDER, 0.15f);
                p->at[2] += a->height * a->centre;
                p->frame = a->frame;
                p->next = -1.0f;
                p->type = a->type;
                p->pitch = a->pitch;
            }
            for (k = 0; k < 3; k++)
                p->vel[k] = a->vel[k] * 0.7f;
            p->yaw = a->yaw;
        }
        if (!plasma && a->p[1] != 0.0f)
            particles(0x31, byte() < 128 ? 1 : 2, a->at, nine, a->yaw);
    }
    if (plasma)
        *phase += F.dt * 29.0f;
}

void Scene_FxRun(const Scene_FxActor *a)
{
    const float   c = cosf(a->yaw), s = sinf(a->yaw), mid = a->centre * a->height;
    Scene_FxPuff *p;
    float         at[3], v[3], t, r;
    const float  *from;
    int           i, k, n, moved = 0;

    if (a->slot < 0 || a->slot >= SCENE_FX_ACTORS || !(F.dt > 0.0f))
        return;
    from = g_slot[a->slot].at;
    for (i = 0, r = FX_JUMP; i < 3; i++) {
        moved |= fabsf(a->at[i] - from[i]) >= 1e-6f;
        r += (2.0f * fabsf(a->vel[i]) * F.dt) - fabsf(a->at[i] - from[i]);
    }
    if (g_slot[a->slot].effect != a->effect || g_slot[a->slot].seen != g_frame - 1 || r < 0.0f) {
        g_slot[a->slot].effect = a->effect;
        g_slot[a->slot].phase = a->p[3];
        g_slot[a->slot].over = 0;
        moved = 0;
    }
    memcpy(at, a->at, sizeof at);
    switch (a->effect) {
    case 6:                               /* 0x423180: sparks at a place on the actor */
        at[0] += c * a->p[1] + s * a->p[2];
        at[1] += s * a->p[1] + c * a->p[2];
        at[2] += a->p[3] + a->height * 0.5f;
        v[0] = c * -40.0f; v[1] = s * -40.0f; v[2] = 0.0f;
        particles(3, (int) a->p[0], at, v, -a->yaw);
        break;
    case 8: case 51:                      /* 0x4238d0, 0x423920 */
        for (n = turns(a->p[2]); n > 0; n--)
            piece(a, a->effect == 8);
        break;
    case 10:                              /* 0x4235d0: explosions on the actor */
        for (n = turns(a->p[2]), i = 0; i < n; i++) {
            memcpy(at, a->at, sizeof at);
            if (a->p[2] == 1.0f && !(a->p[3] > 0.0f)) {
                at[2] += a->height * 0.5f;
            } else {
                at[0] += half() * a->p[3];
                at[1] += half() * a->p[3];
                at[2] += unit() * a->height;
            }
            p = puff(a->p[0], at, BRIGHT, -1.0f);
            if (a->p[1] > 0.0f)
                size(p, a->p[1], a->p[1]);
        }
        break;
    case 16:                              /* 0x423b40: after-images */
        at[2] += mid;
        p = puff(a->p[0], at, OVER, 0.3f);
        p->frame = a->frame;
        p->type = a->type;
        p->yaw = a->yaw;
        p->think = FADE;
        break;
    case 17:
        if (moved)
            trail(a, from);
        break;
    case 18: flame(a); break;
    case 19: smoke(a->p[0], at, number(a->p[1])); break;
    case 20: beam(a); break;
    case 21:                              /* 0x4249c0: a double that shivers */
        at[0] += half() * 6.0f;
        at[1] += half() * 6.0f;
        p = puff(a->p[0], at, SPRITE_AF_SHADOW, INSTANT);
        p->type = a->type;
        p->yaw = a->yaw;
        p->tint = a->tint;
        break;
    case 22: fire(a); break;
    case 23:
        if (moved)
            streaks(a, from);
        break;
    case 24: case 25:                     /* 0x425060 a spark, 0x425260 a wisp of gas */
        if ((int) (F.dt * (a->effect == 24 ? 512.0f : 2048.0f)) < byte())
            break;
        at[2] += mid + 6.0f;
        if (a->effect == 24) {
            at[0] += half() * a->radius * 0.5f;
            at[1] += half() * a->radius * 0.5f;
            p = puff(byte() % 2 != 0 ? a->p[0] : a->p[1], at, BRIGHT, 0.2f);
            p->type = SPRITE_TYPE_FULL;
            p->yaw = unit() * 2.0f * PI;
            p->pitch = unit() * HALF_PI;
        } else {
            p = puff(a->p[0], at, UNDER, 0.5f);
            p->yaw = a->yaw;
            p->pitch = a->pitch;
            p->think = SHRINK_BY;
        }
        size(p, a->hscale, a->vscale);
        break;
    case 28:                              /* 0x423970: drips, the more the faster it goes */
        if (fabsf(a->vel[2]) >= 50.0f ||
            (a->vel[0] * a->vel[0] + a->vel[1] * a->vel[1]) * F.dt / 300.0f <= unit())
            break;
        at[0] += half() * a->radius;
        at[1] += half() * a->radius;
        at[2] += 3.0f;
        p = puff(byte() % 2 != 0 ? a->p[0] : a->p[1], at, 0u, -1.0f);
        p->tint = (int) a->p[2] & 0xff;
        break;
    case 30:                              /* retail's client takes the flag off after one time */
        if (!g_slot[a->slot].over)
            ring(a);
        g_slot[a->slot].over = 1;
        break;
    case 31:                              /* 0x425d30: a shield, two sparks round the actor */
        t = F.now * 8.0f;
        p = orbit(a, a->p[0], a->p[2], a->yaw + t * 0.2f, t, BRIGHT | UNDER, 0.25f);
        p->type = SPRITE_TYPE_FULL;
        p->pitch = t + HALF_PI;
        size(p, 0.6f, 0.6f);
        t += PI;
        p = orbit(a, a->p[0], a->p[2] * 0.6f, a->yaw + t * 0.2f, t, BRIGHT | OVER, 0.35f);
        p->type = SPRITE_TYPE_FULL;
        p->pitch = t + HALF_PI;
        size(p, 0.3f, 0.3f);
        break;
    case 32: net(a); break;
    case 33:                              /* 0x4264b0: two jets, at the actor's sides */
        for (i = 0; i < 3; i++)
            v[i] = i < 2 ? a->vel[i] * -0.35f : 0.0f;
        for (k = -1; k <= 1; k += 2) {
            at[0] = a->at[0] - s * a->radius * 0.8f * (float) k;
            at[1] = a->at[1] + c * a->radius * 0.8f * (float) k;
            at[2] = a->at[2] - 12.0f;
            particles(0x0f, 3, at, v, (float) (int) (F.dt * 300.0f));
        }
        break;
    case 34:                              /* 0x426620: two sparks on ellipses */
        t = F.now * 4.0f;
        for (k = 0; k < 2; k++) {
            at[0] = a->at[0] + a->p[3] * cosf(t) * (k == 0 ? 2.0f : -1.0f);
            at[1] = a->at[1] + a->p[3] * sinf(t) * (k == 0 ? 1.0f : -2.0f);
            p = puff(a->p[0], at, BRIGHT | OVER, 0.2f);
            p->yaw = a->yaw;
            p->tint = a->tint;
            if (a->p[1] != 0.0f)
                particles(0x2e, 6, at, NULL, (float) (int) (F.dt * a->p[1] * 100.0f));
        }
        break;
    case 36:                              /* 0x426970: rising lights, p[2] a second */
        for (r = a->p[2] * F.dt, n = 0; r > 0.0f && n < SCENE_FX_PUFFS; r -= 1.0f, n++) {
            if (r < 1.0f && unit() > r)
                continue;
            v[0] = unit() * a->p[1];
            t = unit() * 2.0f * PI;
            at[0] = a->at[0] + cosf(t) * v[0];
            at[1] = a->at[1] + sinf(t) * v[0];
            p = puff(a->p[0], at, BRIGHT, 0.25f);
            p->type = SPRITE_TYPE_FULL;
            p->vel[2] = (float) (byte() + (int) a->p[3]);
            p->yaw = t;
            p->pitch = HALF_PI;
            p->vscale = 4.0f;
            p->think = RISE;
        }
        break;
    case 37:                              /* 0x426b80: eight turning columns */
        for (i = 0; i < 24; i++) {
            t = F.now * 4.0f + (float) (i / 3) * PI * 0.25f;
            at[0] = a->at[0] + a->p[3] * cosf(t);
            at[1] = a->at[1] + a->p[3] * sinf(t);
            at[2] = a->at[2] + (float) (i % 3) * 32.0f;
            p = puff(a->p[0], at, BRIGHT | OVER, INSTANT);
            p->yaw = a->yaw;
            p->pitch = HALF_PI;
            p->tint = (int) a->p[1] & 0xff;
            particles(0x2e, 10, at, NULL, (float) (int) (F.dt * 100.0f));
        }
        break;
    case 53:                              /* 0x426d50: a light that circles */
        t = F.now * 6.0f;
        at[0] += a->p[3] * cosf(t);
        at[1] += a->p[3] * sinf(t);
        p = puff(a->p[0], at, BRIGHT, INSTANT);
        p->yaw = t * 1.6f;
        p->tint = a->tint;
        particles(0x2e, (int) a->p[1], at, NULL, (float) (int) (F.dt * 300.0f));
        break;
    case 54: case 56:
        if (moved && (a->effect == 56 || a->vel[0] != 0.0f || a->vel[1] != 0.0f || a->vel[2] != 0.0f))
            wake(a, from, &g_slot[a->slot].phase);
        break;
    case 58:                              /* 0x4245d0: smoke all along the way to (p[2], p[3]) */
        for (n = number(a->p[1]); n > 0; n--) {
            at[0] = a->at[0] + (a->p[2] - a->at[0]) * unit() + half() * 50.0f;
            at[1] = a->at[1] + (a->p[3] - a->at[1]) * unit() + half() * 50.0f;
            smoke(a->p[0], at, 1);
        }
        break;
    default: break;                       /* none that a script asks for */
    }
}

void Scene_FxSeen(int slot, const float at[3])
{
    if (slot < 0 || slot >= SCENE_FX_ACTORS || !(F.dt > 0.0f))
        return;
    memcpy(g_slot[slot].at, at, sizeof g_slot[slot].at);
    g_slot[slot].seen = g_frame;
}
