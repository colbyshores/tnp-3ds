/*
 * scene_anim_realtest.c — validates the ANIMATION TICK of the runtime-entity pass
 * (Scene_RenderMapToIndex8Entities + Scene_SetAnimTime) against REAL assets.
 *
 * The pass now advances a drawn entity's frame over elapsed time: given the
 * entity's current state (+0x04), the renderer walks that state's `.SEQ` frame
 * chain with Anim_FrameAtFrame(state, elapsed) and draws the frame showing now,
 * instead of freezing on the static +0x08 cursor (the port runs no entity tick to
 * advance it; retail advances it in FUN_00475c70, animation.md §6.3). This harness
 * proves a looping animation actually moves: it renders COMPANY at the pinned
 * spawn camera twice — once at t=0 and once at t=mid-period — and asserts the same
 * entity lands on a DIFFERENT `.SFD` frame at the two times, plus the supporting
 * invariants that make that claim mean something:
 *
 *   - the animated frame is reported from the clock (source SCENE_ENTSRC_ANIM),
 *     not the cursor or the state's start frame;
 *   - the two frames match what Anim_FrameAtFrame(state, 0) and
 *     Anim_FrameAtFrame(state, period/2) answer directly (the pass is not
 *     inventing a frame the clock did not give);
 *   - the entity actually wrote pixels at both times (it is drawn, not skipped);
 *   - with NO clock (Scene_SetAnimTime(-1)) the same entity falls back to its
 *     static start frame at both times — i.e. the clock is what animates it;
 *   - a looping animation wraps: t=0 and t=one full period show the SAME frame;
 *   - an entity with state 0 keeps its static frame at both times (never animated).
 *
 * The looping animation is discovered at runtime (the first `.SEQ` ring with a
 * positive period whose frames load as a real `.SFD` and change over the period),
 * so the harness tracks ANIMS.SEQ rather than hardcoding a state number. On retail
 * that is `pdd_bodyarmor` (a 16-frame ring, period 1.6 s, frame 0 -> frame 8 at
 * half period), but nothing here depends on that name.
 *
 *   make -f Makefile animtest
 *   make -f Makefile animtest MAPS=../../../../TC/MAPS.VPK TNP=../../../../TC/TNP.VPK \
 *                             MAPNAME='MAPS\COMPANY.VBM'
 *   make -f Makefile animtest-asan   # same harness under ASan/UBSan
 *
 * Links the real libpal.a / libasset.a (Resource/Zone/Map/Tex/Seq/Sprite read the
 * shipped packs). Exits nonzero on the first failed assertion.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "anim/anim.h"
#include "../entity/entity.h"
#include "../map/map.h"
#include "../resource/resource.h"
#include "../zone/zone.h"
#include "../tex/tex.h"
#include "../seq/seq.h"
#include "../render/sprite/sprite.h"
#include "pal.h"

static int failures;
static int checks;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                        \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
        }                                                                      \
    } while (0)

#define FB_W 320
#define FB_H 200

static EntityPool g_pool;
static uint8_t    g_fb[FB_W * FB_H];
static Scene_EntityStats g_stats;

/* Anim_FrameProvider over the loaded Seq registry (the same seam anim.c uses). */
static int seq_provider(int frameIndex, SeqFrame *out, void *user)
{
    (void) user;
    return Seq_FrameAt(frameIndex, out);
}

static const Scene_EntityDraw *find_record(const Scene_EntityStats *s, int slot)
{
    int i;
    for (i = 0; i < s->listed; i++)
        if (s->draws[i].slot == slot)
            return &s->draws[i];
    return NULL;
}

/*
 * Find the first `.SEQ` animation that is a genuine, drawable loop: a RING chain
 * with a positive period whose frame at t=0 and at t=half-period differ AND both
 * frames load from a real `.SFD`. Fills the out-params (the .SFD name is copied
 * out of the registry blob; the registry is process-owned and outlives the
 * render). Returns the state index, or -1 if none qualifies.
 */
static int discover_loop(float *periodOut, int *startFrameOut, int *sfd0Out,
                         int *sfdMidOut, char *sfdNameOut, size_t nameCap)
{
    int anims = Seq_AnimCount();
    int frames = Seq_FrameCount();
    int st;

    for (st = 1; st < anims; st++) {          /* state 0 is the -NIL- placeholder */
        int start = -1, last = -1;
        float period = 0.0f;
        int f0 = -1, fmid = -1, sfd0 = -1, sfdmid = -1;
        SeqFrame fr0;
        char path[128];
        Sprite *sp;

        if (!Anim_StartFrameForState(st, &start))
            continue;
        if (Anim_ClassifyChain(start, seq_provider, NULL, frames, &period, &last)
                != ANIM_CHAIN_RING)
            continue;
        if (!(period > 0.0f))
            continue;
        if (!Anim_FrameAtFrame(st, 0.0f, &f0, &sfd0) ||
            !Anim_FrameAtFrame(st, period * 0.5f, &fmid, &sfdmid))
            continue;
        if (sfd0 < 0 || sfdmid < 0 || sfd0 == sfdmid)
            continue;
        /* The frame at t=0 must resolve to a loadable .SFD with a usable frame,
         * so the entity actually draws (and is listed in the census). */
        if (!Seq_FrameAt(f0, &fr0))
            continue;
        if (Seq_SfdPath(&fr0, path, sizeof path) != SEQ_OK)
            continue;
        sp = Sprite_LoadSFD(path);
        if (sp == NULL)
            continue;
        {
            SpriteFrame probe;
            if (!Sprite_GetFrame(sp, sfd0, &probe)) {  /* frame index in range */
                Sprite_Free(sp);
                continue;
            }
        }
        Sprite_Free(sp);

        *periodOut     = period;                       /* exact float: the clock
                                                        * wraps with fmodf against
                                                        * this same sum, so reuse
                                                        * it verbatim for the wrap
                                                        * and half-period times. */
        *startFrameOut = start;
        *sfd0Out      = sfd0;
        *sfdMidOut    = sfdmid;
        {
            const char *nm = Seq_SfdName(&fr0);
            size_t n = 0;
            while (nm && nm[n] && n + 1 < nameCap) { sfdNameOut[n] = nm[n]; n++; }
            sfdNameOut[n] = '\0';
        }
        return st;
    }
    return -1;
}

/* Spawn one entity at the spawn origin carrying `state` (cursor left unusable so
 * the static path cannot accidentally satisfy an assertion). */
static int spawn_state(int state)
{
    Entity *e;
    int slot = Entity_Spawn(&g_pool, SCENE_SPAWN_X, SCENE_SPAWN_Y, SCENE_SPAWN_Z,
                            0.0f, 0.0f, 0.0f);
    if (slot < 0) {
        printf("FAIL Entity_Spawn: %s\n", Entity_StatusText((entity_result) slot));
        failures++;
        return -1;
    }
    e = Entity_At(&g_pool, slot);
    Entity_SetInt(e, ENTITY_O_STATE / 4u, state);
    Entity_SetInt(e, ENTITY_O_UNION_08 / 4u, 999999);   /* not a frame index */
    return slot;
}

/* Render COMPANY at the pinned spawn camera with the clock at `t`, filling g_stats. */
static int render_at(const Map *map, const Scene_Camera *cam, float t)
{
    int n = -1, rc;
    Scene_SetAnimTime(t);
    memset(&g_stats, 0xA5, sizeof g_stats);
    rc = Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, g_fb, &n, cam,
                                         NULL, 0, &g_pool, &g_stats);
    return rc;
}

int main(int argc, char **argv)
{
    const char *mapsArg = (argc > 1) ? argv[1] : "../../../../TC/MAPS.VPK";
    const char *tnpArg  = (argc > 2) ? argv[2] : "../../../../TC/TNP.VPK";
    const char *mapArg  = (argc > 3) ? argv[3] : "MAPS\\COMPANY.VBM";
    Map          *map;
    Scene_Camera  cam;
    Scene_FollowRig rig;
    int  loopState, loopStart, loopSfd0, loopSfdMid;
    float loopPeriod;
    char loopSfd[32];
    int  slotLoop, slotZero;
    int  rc;

    /* recorded across the two animated renders */
    int  t0_sfd = -1, t0_frame = -1, t0_wrote = -1, t0_src = -1;
    int  tm_sfd = -1, tm_frame = -1, tm_wrote = -1, tm_src = -1;
    const Scene_EntityDraw *d;

    PAL_Init();
    if (Resource_Init(mapsArg) != RESOURCE_OK) { printf("FAIL Resource_Init\n"); return 1; }
    if (Resource_Mount(tnpArg) < 0)            { printf("FAIL Resource_Mount\n"); return 1; }
    if (Zone_Create("main", 16u << 20) == NULL){ printf("FAIL Zone_Create\n"); return 1; }
    if (Tex_Init() != TEX_OK)                  { printf("FAIL Tex_Init\n"); return 1; }
    map = Map_Load(mapArg);
    if (map == NULL)                           { printf("FAIL Map_Load(%s)\n", mapArg); return 1; }
    if (Seq_Init() != SEQ_OK)                  { printf("FAIL Seq_Init\n"); return 1; }

    loopState = discover_loop(&loopPeriod, &loopStart, &loopSfd0, &loopSfdMid,
                              loopSfd, sizeof loopSfd);
    Seq_Shutdown();   /* standalone test: discover, then let the render reload */
    CHECK(loopState >= 0, "no drawable looping animation found in ANIMS.SEQ");
    if (loopState < 0) { printf("FAILED (no loop): %d checks\n", checks); return 1; }
    printf("loop: state=%d period=%.4fs startFrame=%d sfd=%s frame(0)=%d frame(half)=%d\n",
           loopState, (double) loopPeriod, loopStart, loopSfd, loopSfd0, loopSfdMid);

    EntityPool_Init(&g_pool);
    slotLoop = spawn_state(loopState);   /* the animated entity */
    slotZero = spawn_state(0);           /* state 0: must never animate */

    /* Pinned spawn camera (the shipping follow rig), aimed at the COMPANY spawn. */
    memset(&rig, 0, sizeof rig);
    rig.playerOrigin[0] = SCENE_SPAWN_X;
    rig.playerOrigin[1] = SCENE_SPAWN_Y;
    rig.playerOrigin[2] = SCENE_SPAWN_Z;
    rig.playerYawDeg    = SCENE_SPAWN_YAW_DEG;
    rig.boom            = SCENE_FOLLOW_BOOM_DEFAULT;
    rig.height          = SCENE_FOLLOW_HEIGHT_DEFAULT;
    Scene_FollowCamera(&cam, &rig);

    /* --- t = 0 ---------------------------------------------------------- */
    rc = render_at(map, &cam, 0.0f);
    CHECK(rc >= 0, "render at t=0 returned %d", rc);
    d = find_record(&g_stats, slotLoop);
    CHECK(d != NULL, "loop entity not drawn at t=0 (wrote 0 or unresolved)");
    if (d) { t0_sfd = d->sfdFrameIndex; t0_frame = d->frameIndex;
             t0_wrote = d->wrote; t0_src = d->source; }

    /* --- t = mid-period ------------------------------------------------- */
    rc = render_at(map, &cam, loopPeriod * 0.5f);
    CHECK(rc >= 0, "render at t=mid returned %d", rc);
    d = find_record(&g_stats, slotLoop);
    CHECK(d != NULL, "loop entity not drawn at t=mid");
    if (d) { tm_sfd = d->sfdFrameIndex; tm_frame = d->frameIndex;
             tm_wrote = d->wrote; tm_src = d->source; }

    printf("animated entity: t=0 -> src=%d seqFrame=%d sfdFrame=%d wrote=%d | "
           "t=mid -> src=%d seqFrame=%d sfdFrame=%d wrote=%d\n",
           t0_src, t0_frame, t0_sfd, t0_wrote, tm_src, tm_frame, tm_sfd, tm_wrote);

    /* --- the headline: the drawn frame ADVANCES over the loop ----------- */
    CHECK(t0_wrote > 0 && tm_wrote > 0,
          "loop entity did not write pixels at both times (t0=%d tmid=%d)",
          t0_wrote, tm_wrote);
    CHECK(t0_src == SCENE_ENTSRC_ANIM,
          "t=0 source=%d, expected SCENE_ENTSRC_ANIM (%d)", t0_src, SCENE_ENTSRC_ANIM);
    CHECK(tm_src == SCENE_ENTSRC_ANIM,
          "t=mid source=%d, expected SCENE_ENTSRC_ANIM (%d)", tm_src, SCENE_ENTSRC_ANIM);
    CHECK(t0_sfd != tm_sfd,
          "loop entity showed the SAME .SFD frame (%d) at t=0 and t=mid: frozen, "
          "not animated", t0_sfd);
    CHECK(t0_frame != tm_frame,
          "loop entity showed the SAME .SEQ frame (%d) at t=0 and t=mid", t0_frame);
    /* The frames the pass drew are exactly the ones the clock answers directly. */
    CHECK(t0_sfd == loopSfd0, "t=0 sfdFrame=%d, clock said %d", t0_sfd, loopSfd0);
    CHECK(tm_sfd == loopSfdMid, "t=mid sfdFrame=%d, clock said %d", tm_sfd, loopSfdMid);

    /* --- wrap: a full period later the frame returns to the start ------- */
    {
        int wrap_sfd = -1, wrap_frame = -1, wrap_wrote = -1;
        rc = render_at(map, &cam, loopPeriod);
        d = find_record(&g_stats, slotLoop);
        if (d) { wrap_sfd = d->sfdFrameIndex; wrap_frame = d->frameIndex;
                 wrap_wrote = d->wrote; }
        CHECK(rc >= 0 && d != NULL && wrap_wrote > 0,
              "loop entity not drawn at t=one period");
        CHECK(wrap_sfd == t0_sfd && wrap_frame == t0_frame,
              "loop did not wrap: frame(one period)=%d/%d != frame(0)=%d/%d",
              wrap_frame, wrap_sfd, t0_frame, t0_sfd);
    }

    /* --- no clock: the same entity is static at both times -------------- */
    {
        int s0 = -1, s1 = -1, src0 = -1, src1 = -1, n = -1;
        Scene_SetAnimTime(-1.0f);
        memset(&g_stats, 0xA5, sizeof g_stats);
        rc = Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, g_fb, &n, &cam,
                                             NULL, 0, &g_pool, &g_stats);
        d = find_record(&g_stats, slotLoop);
        if (d) { s0 = d->sfdFrameIndex; src0 = d->source; }
        memset(&g_stats, 0xA5, sizeof g_stats);
        rc = Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, g_fb, &n, &cam,
                                             NULL, 0, &g_pool, &g_stats);
        d = find_record(&g_stats, slotLoop);
        if (d) { s1 = d->sfdFrameIndex; src1 = d->source; }
        CHECK(rc >= 0 && s0 >= 0 && s1 >= 0, "static render did not draw the loop entity");
        CHECK(s0 == s1, "static render changed frame between two calls: %d -> %d", s0, s1);
        CHECK(src0 != SCENE_ENTSRC_ANIM && src1 != SCENE_ENTSRC_ANIM,
              "static render used the animated source (src0=%d src1=%d)", src0, src1);
    }

    /* --- state 0 never animates ----------------------------------------- */
    {
        int z0 = -1, z1 = -1, zw0 = 0, zw1 = 0;
        rc = render_at(map, &cam, 0.0f);
        d = find_record(&g_stats, slotZero);
        if (d) { z0 = d->sfdFrameIndex; zw0 = d->wrote; }
        rc = render_at(map, &cam, loopPeriod * 0.5f);
        d = find_record(&g_stats, slotZero);
        if (d) { z1 = d->sfdFrameIndex; zw1 = d->wrote; }
        /* A state-0 entity has no animation; if it drew at all it drew the same
         * frame at both times (it is normally skipped: no state, no KV). */
        CHECK(!(zw0 > 0 && zw1 > 0) || z0 == z1,
              "state-0 entity animated: %d -> %d", z0, z1);
    }

    Scene_SetAnimTime(-1.0f);   /* leave the clock static for any later caller */

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "PASSED",
           checks, failures);
    Seq_Shutdown();
    return failures ? 1 : 0;
}
