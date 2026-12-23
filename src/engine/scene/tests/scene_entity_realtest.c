/*
 * scene_entity_realtest.c — validates the runtime-entity pass of the scene lane
 * (Scene_RenderMapToIndex8Entities) against REAL assets.
 *
 * The pass reads an EntityPool slot's animation state and turns it into one
 * camera-facing billboard. Which of four sources produced the frame is the whole
 * behaviour of the pass, and it is not visible from a synthetic framebuffer, so
 * this harness mounts the shipped packs, loads a real .VBM (for the `type` /
 * `actortype` key-value fallbacks, which need real Map_FindKey records), builds
 * a pool of hand-initialised entities — one per source path — renders them, and
 * asserts on the Scene_EntityStats census the pass reports per slot.
 *
 * Covered, one entity per case:
 *
 *   FRAME        +0x04 state set, +0x08 readable as a frame index. The cursor
 *                must win: the resolved .SFD is the CURSOR's sheet, not the
 *                state's, which is what distinguishes this path from STATE.
 *   STATE        +0x04 state set, +0x08 outside the frame table (a stale or
 *                non-frame value). Falls back to the state's start frame.
 *   polyobj      same state and a VALID frame index in +0x08, but +0x11c bit 15
 *                set, which makes +0x08 the polyobj index: a brush, not a sprite.
 *                0x4907a0 gives it no quad, so it is counted and never drawn.
 *   TYPEKV       no state, +0x134 -> world actor whose `type` is a .SEQ name.
 *   ACTORTYPEKV  no state, +0x134 -> world actor with no `type`, resolved by
 *                `actortype`.
 *   skipped      no state, +0x134 = -1: counted in noState, never drawn.
 *   skipped/bad  no state, +0x134 out of range: Map_FindKey must reject it and
 *                the entity must be skipped, not crash.
 *   vscale       two entities in the same state, +0x128 = 1.0 and 2.0: the
 *                billboard height must scale with the entity's vscale.
 *
 * Plus two structural checks: every drawn record's origin is the +0x68/6c/70
 * triple that was written (the pass reads the entity's own position, not the
 * map's), and a NULL pool renders exactly like the no-entity entry point.
 *
 * The world pass runs for real (it is the same call), so the map's faces are
 * drawn behind the entities; only the entity census is asserted.
 *
 *   make -f Makefile realtest
 *   make -f Makefile realtest MAPS=../../../../TC/MAPS.VPK TNP=../../../../TC/TNP.VPK \
 *                            MAPNAME='MAPS\COMPANY.VBM'
 *   make -f Makefile asan     # same harness under ASan/UBSan
 *
 * Links the real libpal.a / libasset.a: Resource/Zone/Map need PAL file IO and
 * the VPK codec, and Tex_/Seq_/Sprite_ read real .LMP/.SEQ/.SFD data out of the
 * packs. Exits nonzero on the first failed assertion.
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "../entity/entity.h"
#include "../map/map.h"
#include "../resource/resource.h"
#include "../render/sprite/sprite.h"
#include "../zone/zone.h"
#include "../tex/tex.h"
#include "../seq/seq.h"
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

/* The render target: small, and big enough that every test entity has pixels. */
#define FB_W 320
#define FB_H 200

/* The harness looks at its entities the way the game does: through the follow rig, from
 * above, in COMPANY's start room. Two things make that the right place. The entities keep
 * spritetype 0 ("full"), whose quad lies FLAT for zero angles, so a level eye sees every
 * one of them edge-on and no pixel is written; and the pass depth-tests against the world,
 * so they have to stand in open space. They sit side by side on the player's spot,
 * TEST_STEP apart, overlapping: at equal height the later one still writes. */
#define TEST_STEP  24.0f
#define TEST_COUNT 9

/* COMPANY world-actor indices used for the key-value fallbacks, each verified
 * against --dump-actors output: actor 97 is def_sprite with type=c_office_chair2
 * (no actortype of its own worth resolving), actor 166 is i_body_armor and has no
 * `type` key at all, so it can only resolve through `actortype`. */
#define KV_ACTOR_TYPE     97
#define KV_ACTOR_ACTORTYPE 166

/* A state that exists in ANIMS.SEQ with a start frame of its own. 258 is
 * player_stand_wait; the harness never hardcodes its start frame, it asks
 * Anim_/Seq_ for it and only asserts the pass landed on it. */
#define TEST_STATE 258

/* A frame index that belongs to a DIFFERENT animation than TEST_STATE's start
 * frame, so a pass that wrongly took the state path is caught. 1718 is a frame
 * of the w_shotgun chain (Weapon1), i.e. not player_stand_wait. */
#define TEST_CURSOR_FRAME 1718

static EntityPool g_pool;
static uint8_t    g_fb[FB_W * FB_H];
static Scene_EntityStats g_stats;

static const Scene_EntityDraw *find_record(const Scene_EntityStats *s, int slot)
{
    int i;

    for (i = 0; i < s->listed; i++)
        if (s->draws[i].slot == slot)
            return &s->draws[i];
    return NULL;
}

/* Spawn one entity `dx` beside the start position with the given animation fields. The
 * pass reads +0x04 (state), +0x08 (frame cursor / polyobj arm), +0x128 (vscale)
 * and +0x134 (world-actor index), so those are the only fields set beyond the
 * pinned Entity_Init reset. */
static int spawn_at(const Map *map, float dx, int state, int cursor, int kvIndex,
                    float vscale, int polyobj)
{
    Entity *e;
    int     slot = Entity_Spawn(&g_pool, SCENE_SPAWN_X + dx, SCENE_SPAWN_Y, SCENE_SPAWN_Z,
                                0.0f, 0.0f, 0.0f);

    if (slot < 0) {
        printf("FAIL Entity_Spawn: %s\n", Entity_StatusText((entity_result) slot));
        failures++;
        return -1;
    }
    e = Entity_At(&g_pool, slot);
    if (e == NULL) {
        printf("FAIL Entity_At(%d) returned NULL\n", slot);
        failures++;
        return -1;
    }
    (void) map;
    Entity_SetInt(e, ENTITY_O_STATE / 4u, state);
    Entity_SetInt(e, ENTITY_O_UNION_08 / 4u, cursor);
    Entity_SetFloat(e, ENTITY_O_VSCALE / 4u, vscale);
    Entity_SetKVIndex(e, kvIndex);
    if (polyobj)
        Entity_OrFlags(e, ENTITY_FLAG_POLYOBJ);
    return slot;
}

int main(int argc, char **argv)
{
    const char *mapsArg = (argc > 1) ? argv[1] : "../../../../TC/MAPS.VPK";
    const char *tnpArg  = (argc > 2) ? argv[2] : "../../../../TC/TNP.VPK";
    const char *mapArg  = (argc > 3) ? argv[3] : "MAPS\\COMPANY.VBM";
    Map          *map;
    Scene_Camera  cam;
    int           slotFrame, slotState, slotPoly, slotType, slotActortype;
    int           slotNone, slotBadKv, slotScale1, slotScale2;
    int           rc, i, n;
    const Scene_EntityDraw *d;
    SeqFrame      stateFrame, cursorFrame;
    const char   *stateSfd;
    const char   *cursorSfd;
    char          stateSfdBuf[32];
    char          cursorSfdBuf[32];
    int           index = 0;
    Scene_FollowRig rig;
    uint8_t      *fb;

    PAL_Init();
    if (Resource_Init(mapsArg) != RESOURCE_OK) {
        printf("FAIL Resource_Init(%s)\n", mapsArg);
        return 1;
    }
    if (Resource_Mount(tnpArg) < 0) {
        printf("FAIL Resource_Mount(%s)\n", tnpArg);
        return 1;
    }
    if (Zone_Create("main", 16u << 20) == NULL) {
        printf("FAIL Zone_Create\n");
        return 1;
    }
    if (Tex_Init() != TEX_OK) {
        printf("FAIL Tex_Init\n");
        return 1;
    }
    map = Map_Load(mapArg);
    if (map == NULL) {
        printf("FAIL Map_Load(%s)\n", mapArg);
        return 1;
    }
    EntityPool_Init(&g_pool);

    /* What the two state-bearing paths are expected to resolve to, asked of the
     * asset layer rather than hardcoded, so the harness tracks ANIMS.SEQ. The
     * two must differ, or the harness could not tell the cursor path from the
     * state path. Seq_Init is idempotent, so the render call is unaffected. */
    if (Seq_Init() != SEQ_OK) {
        printf("FAIL Seq_Init — ANIMS.SEQ is not readable from the mounted packs\n");
        return 1;
    }
    if (!Seq_FrameForState(TEST_STATE, &stateFrame)) {
        printf("FAIL Seq_FrameForState(%d) — test state is not in ANIMS.SEQ\n",
               TEST_STATE);
        return 1;
    }
    if (!Seq_FrameAt(TEST_CURSOR_FRAME, &cursorFrame)) {
        printf("FAIL Seq_FrameAt(%d) — test cursor frame is not in ANIMS.SEQ\n",
               TEST_CURSOR_FRAME);
        return 1;
    }
    stateSfd  = Seq_SfdName(&stateFrame);
    cursorSfd = Seq_SfdName(&cursorFrame);
    /* Both point into the process-owned SEQ registry blob. The render pass no
     * longer releases it, but copy anyway so the expectations cannot dangle if
     * ownership changes again. */
    strncpy(stateSfdBuf, stateSfd, sizeof stateSfdBuf - 1);
    strncpy(cursorSfdBuf, cursorSfd, sizeof cursorSfdBuf - 1);
    stateSfd  = stateSfdBuf;
    cursorSfd = cursorSfdBuf;
    printf("assets: state %d -> %s frame %d | cursor frame %d -> %s frame %d\n",
           TEST_STATE, stateSfd, stateFrame.sfdFrameIndex, TEST_CURSOR_FRAME,
           cursorSfd, cursorFrame.sfdFrameIndex);
    CHECK(strcmp(stateSfd, cursorSfd) != 0,
          "test state and test cursor both resolve to %s: the harness cannot "
          "distinguish the FRAME path from the STATE path", stateSfd);

    /* --- one entity per source path ------------------------------------- */
    slotFrame     = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), TEST_STATE,
                             TEST_CURSOR_FRAME, -1, 1.0f, 0);
    slotState     = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), TEST_STATE,
                             999999, -1, 1.0f, 0);
    slotPoly      = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), TEST_STATE,
                             TEST_CURSOR_FRAME, -1, 1.0f, 1);
    slotType      = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), 0, 0,
                             KV_ACTOR_TYPE, 1.0f, 0);
    slotActortype = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), 0, 0,
                             KV_ACTOR_ACTORTYPE, 1.0f, 0);
    slotNone      = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), 0, 0, -1, 1.0f, 0);
    slotBadKv     = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), 0, 0, 999999, 1.0f, 0);
    slotScale1    = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), TEST_STATE,
                             TEST_CURSOR_FRAME, -1, 1.0f, 0);
    slotScale2    = spawn_at(map, TEST_STEP * (float) (index++ - (TEST_COUNT / 2)), TEST_STATE,
                             TEST_CURSOR_FRAME, -1, 2.0f, 0);

    memset(&rig, 0, sizeof rig);
    rig.playerOrigin[0] = SCENE_SPAWN_X;
    rig.playerOrigin[1] = SCENE_SPAWN_Y;
    rig.playerOrigin[2] = SCENE_SPAWN_Z;
    rig.playerYawDeg    = SCENE_SPAWN_YAW_DEG;
    rig.boom            = SCENE_FOLLOW_BOOM_DEFAULT;
    rig.height          = SCENE_FOLLOW_HEIGHT_DEFAULT;
    Scene_FollowCamera(&cam, &rig);

    fb = (uint8_t *) PAL_Mem_Alloc(sizeof g_fb);
    if (fb == NULL) {
        printf("FAIL PAL_Mem_Alloc\n");
        return 1;
    }

    memset(&g_stats, 0xA5, sizeof g_stats);   /* must be zeroed by the call */
    rc = Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, fb, &n, &cam,
                                         NULL, 0, &g_pool, &g_stats);
    printf("render rc=%d faces=%d\n", rc, n);
    printf("census: live=%d attempted=%d drawn=%d noState=%d unresolved=%d "
           "loadFailed=%d polyobjUnion=%d overlapProp=%d listed=%d\n",
           g_stats.live, g_stats.attempted, g_stats.drawn, g_stats.noState,
           g_stats.unresolved, g_stats.loadFailed, g_stats.polyobjUnion,
           g_stats.overlapProp, g_stats.listed);
    for (i = 0; i < g_stats.listed; i++) {
        const Scene_EntityDraw *r = &g_stats.draws[i];
        printf("  slot %3d src=%d state=%d cursor=%d seqFrame=%d sfd=%s "
               "sfdFrame=%d wrote=%d poly=%d origin=%.2f,%.2f,%.2f "
               "screen=%.2f,%.2f size=%.2f\n",
               r->slot, r->source, r->state, r->cursor, r->frameIndex, r->sfd,
               r->sfdFrameIndex, r->wrote, r->polyobj,
               (double) r->origin[0], (double) r->origin[1],
               (double) r->origin[2], (double) r->screenX, (double) r->screenY,
               (double) r->size);
    }

    CHECK(rc >= 0, "render returned %d", rc);
    CHECK(g_stats.live == 9, "live=%d, expected 9 spawned slots", g_stats.live);

    /* --- FRAME: the +0x08 cursor wins over the state --------------------- */
    d = find_record(&g_stats, slotFrame);
    CHECK(d != NULL, "FRAME entity (slot %d) was not drawn", slotFrame);
    if (d != NULL) {
        CHECK(d->source == SCENE_ENTSRC_FRAME, "FRAME entity source=%d", d->source);
        CHECK(d->frameIndex == TEST_CURSOR_FRAME,
              "FRAME entity used seqFrame %d, expected the cursor %d",
              d->frameIndex, TEST_CURSOR_FRAME);
        CHECK(d->wrote > 0, "FRAME entity wrote no pixels");
        CHECK(strcmp(d->sfd, cursorSfd) == 0,
              "FRAME entity resolved %s, expected the cursor's sheet %s",
              d->sfd, cursorSfd);
        CHECK(d->sfdFrameIndex == cursorFrame.sfdFrameIndex,
              "FRAME entity used .SFD frame %d, expected %d",
              d->sfdFrameIndex, cursorFrame.sfdFrameIndex);
    }

    /* --- STATE: unreadable cursor falls back to the state's start frame --- */
    d = find_record(&g_stats, slotState);
    CHECK(d != NULL, "STATE entity (slot %d) was not drawn", slotState);
    if (d != NULL) {
        CHECK(d->source == SCENE_ENTSRC_STATE, "STATE entity source=%d", d->source);
        CHECK(d->frameIndex != 999999,
              "STATE entity used the raw cursor as a frame index");
        CHECK(d->wrote > 0, "STATE entity wrote no pixels");
        CHECK(strcmp(d->sfd, stateSfd) == 0,
              "STATE entity resolved %s, expected the state's sheet %s",
              d->sfd, stateSfd);
        CHECK(d->sfdFrameIndex == stateFrame.sfdFrameIndex,
              "STATE entity used .SFD frame %d, expected the state's start "
              "frame %d", d->sfdFrameIndex, stateFrame.sfdFrameIndex);
        /* The state path must land somewhere else than the cursor path, or the
         * two sources are not actually distinguished by the pass. */
        if (find_record(&g_stats, slotFrame) != NULL)
            CHECK(strcmp(d->sfd, find_record(&g_stats, slotFrame)->sfd) != 0,
                  "STATE and FRAME paths resolved the same .SFD (%s): the "
                  "cursor is not being honoured", d->sfd);
    }

    /* --- polyobj arm: a brush gets no sprite, whatever +0x08 looks like --- */
    CHECK(find_record(&g_stats, slotPoly) == NULL,
          "polyobj entity (slot %d) was drawn as a sprite", slotPoly);
    CHECK(g_stats.polyobjUnion == 1, "polyobjUnion=%d, expected 1",
          g_stats.polyobjUnion);

    /* --- TYPEKV: `type` key value of the world actor ---------------------- */
    d = find_record(&g_stats, slotType);
    CHECK(d != NULL, "type-KV entity (slot %d) was not drawn", slotType);
    if (d != NULL) {
        CHECK(d->source == SCENE_ENTSRC_TYPEKV, "type-KV entity source=%d",
              d->source);
        CHECK(strcmp(d->sfd, "Sprite2k") == 0,
              "type-KV entity resolved %s, expected Sprite2k (c_office_chair2)",
              d->sfd);
        CHECK(d->wrote > 0, "type-KV entity wrote no pixels");
    }

    /* --- ACTORTYPEKV: reached only through the `actortype` key value ------ */
    d = find_record(&g_stats, slotActortype);
    CHECK(d != NULL, "actortype-KV entity (slot %d) was not drawn", slotActortype);
    if (d != NULL) {
        CHECK(d->source == SCENE_ENTSRC_ACTORTYPEKV,
              "actortype-KV entity source=%d", d->source);
        CHECK(strcmp(d->sfd, "Items1") == 0,
              "actortype-KV entity resolved %s, expected Items1 (i_body_armor)",
              d->sfd);
        CHECK(d->wrote > 0, "actortype-KV entity wrote no pixels");
    }

    /* --- skipped: no state, no key values -------------------------------- */
    CHECK(find_record(&g_stats, slotNone) == NULL,
          "stateless entity (slot %d) was drawn", slotNone);
    CHECK(find_record(&g_stats, slotBadKv) == NULL,
          "entity with an out-of-range +0x134 (slot %d) was drawn", slotBadKv);
    CHECK(g_stats.noState == 2, "noState=%d, expected 2", g_stats.noState);

    /* --- vscale drives the billboard height ------------------------------ */
    {
        const Scene_EntityDraw *a = find_record(&g_stats, slotScale1);
        const Scene_EntityDraw *b = find_record(&g_stats, slotScale2);
        CHECK(a != NULL && b != NULL, "vscale pair not both drawn");
        if (a != NULL && b != NULL) {
            CHECK(a->size > 0.0f, "vscale 1.0 entity size=%.3f", (double) a->size);
            CHECK(b->size > a->size * 1.9f && b->size < a->size * 2.1f,
                  "vscale 2.0 entity size=%.3f, expected 2x %.3f",
                  (double) b->size, (double) a->size);
        }
    }

    /* --- every drawn record carries the entity's own +0x68 origin -------- */
    for (i = 0; i < g_stats.listed; i++) {
        const Scene_EntityDraw *r = &g_stats.draws[i];
        const Entity           *e = Entity_ConstAt(&g_pool, r->slot);
        float                   org[3];

        CHECK(e != NULL, "census slot %d is not a pool slot", r->slot);
        if (e == NULL)
            continue;
        Entity_GetOrigin(e, org);
        CHECK(r->origin[0] == org[0] && r->origin[1] == org[1] &&
              r->origin[2] == org[2],
              "slot %d origin %.2f,%.2f,%.2f != entity +0x68 %.2f,%.2f,%.2f",
              r->slot, (double) r->origin[0], (double) r->origin[1],
              (double) r->origin[2], (double) org[0], (double) org[1],
              (double) org[2]);
        CHECK(r->screenX > -1e9f && r->screenX < 1e9f,
              "slot %d projected to a non-finite x", r->slot);
    }

    /* --- NULL pool: identical to the no-entity entry point --------------- */
    {
        int           rc2 = -1, n2 = -1;
        uint8_t      *fb2 = (uint8_t *) PAL_Mem_Alloc(sizeof g_fb);

        if (fb2 != NULL) {
            memset(&g_stats, 0xA5, sizeof g_stats);
            rc2 = Scene_RenderMapToIndex8Camera(map, FB_W, FB_H, fb2, &n2, &cam);
            CHECK(rc2 == rc, "NULL-pool render rc=%d, entity render rc=%d", rc2, rc);
            CHECK(n2 == n, "NULL-pool render drew %d faces, entity render %d", n2, n);
            PAL_Mem_Free(fb2);
        }
        rc2 = Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, fb, &n2, &cam,
                                              NULL, 0, NULL, &g_stats);
        CHECK(rc2 >= 0, "NULL-pool render with stats returned %d", rc2);
        CHECK(g_stats.live == 0 && g_stats.drawn == 0 && g_stats.listed == 0,
              "NULL pool left census live=%d drawn=%d listed=%d",
              g_stats.live, g_stats.drawn, g_stats.listed);
    }

    /* --- a bake budget only delays the exact picture ---------------------- */
    {
        uint8_t *want = (uint8_t *) PAL_Mem_Alloc(sizeof g_fb);
        int      frames = 0, first = 0, k, faces = 0, now = 0;

        if (want != NULL) {
            Scene_FlushMungeCache();
            (void) Scene_RenderMapToIndex8Camera(map, FB_W, FB_H, want, &faces, &cam);
            Scene_FlushMungeCache();
            Scene_SetBakeBudget(20000u);
            for (frames = 0; frames < 60; frames++) {
                int off = 0;

                (void) Scene_RenderMapToIndex8Camera(map, FB_W, FB_H, fb, &now, &cam);
                CHECK(now == faces, "a budget changed which faces are drawn: %d, not %d",
                      now, faces);
                for (k = 0; k < FB_W * FB_H; k++)
                    off += fb[k] != want[k];
                if (frames == 0)
                    first = off;
                if (off == 0)
                    break;
            }
            Scene_SetBakeBudget(0u);
            CHECK(first > 1000, "a budget of 20000 texels changed only %d pixels", first);
            CHECK(frames > 1 && frames < 60, "the exact picture took %d frames", frames);
            printf("bake budget: %d pixels off at first, exact after %d frames\n", first,
                   frames);
            PAL_Mem_Free(want);
        }
    }

    /* --- an actor has a shadow if something of it can be seen ------------- */
    {
        static EntityPool pool;
        static uint8_t    pic[3][FB_W * FB_H];
        static const uint32_t kind[3] = { 0u, SPRITE_AF_SHADOW,
                                          SPRITE_AF_SHADOW | SPRITE_AF_SHADOW_ANY };
        int seen = 0, unseen = 0, wrong = 0, dx, up, k;

        EntityPool_Init(&pool);
        k = Entity_Spawn(&pool, SCENE_SPAWN_X, SCENE_SPAWN_Y, SCENE_SPAWN_Z, 0.0f, 0.0f, 0.0f);
        CHECK(k >= 0, "no entity for the shadow test");
        for (dx = -600; k >= 0 && dx <= 600; dx += 12)
            for (up = 0; up <= 120; up += 40) {
                Entity     *e = Entity_At(&pool, k);
                const float at[3] = { SCENE_SPAWN_X + (float) dx, SCENE_SPAWN_Y,
                                      SCENE_SPAWN_Z + (float) up };
                int         p, wrote = 0;

                Entity_SetInt(e, ENTITY_O_STATE / 4u, TEST_STATE);
                Entity_SetInt(e, ENTITY_O_UNION_08 / 4u, TEST_CURSOR_FRAME);
                Entity_SetFloat(e, ENTITY_O_VSCALE / 4u, 1.0f);
                Entity_SetOrigin(e, at[0], at[1], at[2]);
                for (p = 0; p < 3; p++) {
                    Entity_AndFlags(e, ~(SPRITE_AF_SHADOW | SPRITE_AF_SHADOW_ANY));
                    Entity_OrFlags(e, kind[p]);
                    (void) Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, pic[p], NULL, &cam,
                                                           NULL, 0, &pool, &g_stats);
                    wrote += g_stats.drawn;
                }
                CHECK(wrote == 0 || wrote == 3, "the shadow changed what is seen: %d", wrote);
                if (memcmp(pic[0], pic[2], sizeof pic[0]) == 0)
                    continue;                       /* no shadow to be seen here at all */
                seen += wrote != 0;
                unseen += wrote == 0;
                wrong += memcmp(pic[1], pic[wrote != 0 ? 2 : 0], sizeof pic[0]) != 0;
            }
        printf("shadow: %d places with the actor in sight, %d without\n", seen, unseen);
        CHECK(seen > 0 && unseen > 0, "one of the two cases did not come up");
        CHECK(wrong == 0, "%d wrong shadows", wrong);
    }

    /* --- bad arguments are refused, not crashed -------------------------- */
    CHECK(Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, NULL, &n, &cam,
                                          NULL, 0, &g_pool, &g_stats) == -1,
          "NULL framebuffer was not refused");
    CHECK(Scene_RenderMapToIndex8Entities(NULL, FB_W, FB_H, fb, &n, &cam,
                                          NULL, 0, &g_pool, &g_stats) == -1,
          "NULL map was not refused");
    CHECK(Scene_RenderMapToIndex8Entities(map, FB_W, FB_H, fb, NULL, &cam,
                                          NULL, 0, &g_pool, NULL) >= 0,
          "NULL facesDrawn/NULL stats were not accepted (the lane's other entry "
          "points treat both as optional)");

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "PASSED",
           checks, failures);
    PAL_Mem_Free(fb);
    Seq_Shutdown();
    return failures ? 1 : 0;
}
