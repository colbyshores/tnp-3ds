/*
 * scene.c — the world-pass wiring (see scene.h).
 *
 * End to end: View_Setup + View_SetCamera build a Ren_View and place the eye;
 * World_CollectFaces traverses the BSP and returns the faces the world pass
 * would draw; for each OPAQUE face Proj_Face transforms it to screen space and
 * Proj_DrawFace emits one span per scanline into the bound framebuffer.
 *
 * CAMERA CHOICE. The eye sits OUTSIDE the map's world AABB and looks toward its
 * centre (the brief's "toward the map centre" option, chosen over standing at the
 * centre: an exterior camera that frames the whole AABB puts the level's near
 * shell — many faces, many textures — across the frame, whereas an eye at the
 * AABB centre sees only the few textures of the room it stands in). The view
 * axis is the axis of the AABB's smallest half-extent, so the two larger extents
 * fill the frame for any map shape (a wide flat level reads as a plan view, a
 * tall one from the side); the eye sits just outside that face at 1.3x the
 * cross-section radius. yaw/pitch follow r3d.h's forward convention.
 *
 * The opaque faces are emitted far-to-near (the BSP traversal order reversed),
 * i.e. painter's algorithm, so nearer faces overwrite the farther ones behind
 * them. The opaque world path uses no Z buffer (renderer.md §10), so this draw
 * order is what produces correct occlusion.
 *
 * TEXTURED METHOD (Phase 3 C11). Each opaque face is drawn through its own
 * texture instead of a flat colour. MapFace.textureId indexes Map.textures[];
 * the Map lane kept the on-disk texture names beside that array (map.h PD-15)
 * and Map_TexturePath rebuilds the loader's "textures\<name>.TEX" resource name
 * for a textureId, so the resourceId -> bytes resolution this slice needs is
 * textureId -> Map_TexturePath -> Tex_Load -> Tex_GetMips -> mip0. No new
 * resource/tex API was required: the resource layer has no id->name table here
 * (Map_Load stores the record index in MapTexture.resourceId, not a resource-
 * manager id), and the name path the map lane already exposes is the loader's own
 * construction, so it is the faithful resolution rather than a workaround.
 *
 * mip0 is sampled raw (renderer.md §8: the main drawer is a pure byte copy of
 * already-final palette indices — no per-pixel colormap or lightmap at draw time;
 * lighting is baked by MungeTexture, which is not this lane). mip SELECTION is
 * unpinned, so mip0 is used for every face and that is recorded here rather than
 * inventing a LOD rule. The Ren_Texture is built with Ren_TextureInit's raw
 * last-texel-inclusive clamp (the memory-safe clamp for a raw, non-munged mip);
 * the munge-path mip clamp (Ren_MipClampMax) does not apply because these are raw
 * `.TEX` mips, not baked surface-cache records. MapTexture.invWidth/invHeight
 * are zeroed by Map_Load (map.h: only resourceId is filled), so the clamp comes
 * from the mip's own Tex_Width/Tex_Height, not those fields.
 *
 * Textures are resolved lazily and cached per textureId for the frame, then
 * released before returning. Tex_Load hands back a purgable zone block, so a
 * later load can purge an earlier one under zone pressure; the mip0 pointer is
 * therefore re-fetched through Tex_GetMips at draw time (which reports a purge as
 * TEX_ERR_MEMORY) rather than cached, so a purged texture degrades to the flat
 * fallback instead of sampling freed memory.
 *
 * FALLBACK. A face whose texture cannot be resolved (bad path, missing resource,
 * malformed .TEX, or a purge) is drawn through a 1x1 Ren_Texture of its flat
 * colour — `1 + textureId % 255`, never index 0 (the cleared background) — so the
 * image still shows geometry. Fallbacks are counted and logged.
 *
 * RUNTIME ENTITIES (Phase 3 C11). Scene_RenderMapToIndex8Entities adds a third
 * pass after the props: every slot in the engine's EntityPool that carries
 * ENTITY_FLAG_IN_USE is drawn at the frame its own animation state resolves to
 * (+0x04 state / +0x08 frame cursor, with the +0x11c bit 15 polyobj qualifier —
 * the setAnim-anchored fields of entity.h and animation.md §6.1), through the
 * same `.SEQ` -> `.SFD` chain the prop pass uses. The map-prop pass is KEPT, not
 * replaced: it is the pinned `def_sprite` census other lanes' verification quotes
 * (`sprites=` in the summary line), and the entity pass is a superset of it only
 * for the actors that actually spawned — so the two overlap on exactly the
 * `def_sprite` props (counted as `overlapWithProps`, drawn twice at the same
 * origin and frame, which is a no-op under the painter's-algorithm overwrite with
 * no Z stage) and the entity pass alone covers the item/weapon actors whose
 * actortype is itself a `.SEQ` animation name. See scene.h for the frame-source
 * priority and the size port decision.
 *
 * ANIMATION TICK (Phase 3 C11). When Scene_SetAnimTime has been given a clock
 * (>= 0), a non-polyobj entity with a real state (+0x04 > 0) is drawn at the frame
 * its state's chain shows at that elapsed time — `Anim_FrameAtFrame(+0x04,
 * elapsed)` walked from the state's start frame — so looping animations advance
 * and terminal ones hold their last frame, instead of freezing on the static
 * cursor. The renderer queries the clock directly rather than writing a frame
 * index back into the entity (the pool is const here and +0x08 is the class-keyed
 * union). With no clock set (the default, elapsed < 0) every entity keeps its
 * static frame and the pass is byte-identical to the pre-animation behaviour.
 *
 * Platform surface: PAL_Mem_Alloc / PAL_Mem_Free only (plus the map/tex
 * subsystems' own entry points, the seq/anim/sprite lanes' entry points, and the
 * entity lane's read-only accessors — Entity_IsLive/ConstAt/GetInt/GetFloat/
 * KVIndex/HasFlag, which are pure computation over caller-owned memory and add
 * nothing to `make boundary` beyond the Entity_ prefix already allowlisted for
 * world.o), plus the float math intrinsics (cosf/atan2f) that `make boundary`
 * whitelists and render/view/view.c already uses. No other libc.
 *
 * Provenance: spec-derived (GPL v2 posture), see scene.h.
 */
#include "scene.h"
#include "actor_fx.h"
#include "gpu/gpu_scene.h"
#include "anim/anim.h"
#include "engine_prof.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>   /* getenv — diagnostic enablement only (TNP_SPRITES_VERBOSE),
                       * the same ISO-C getenv/atexit precedent trace_writer.c uses. */

#include "pal.h"

#include "render/r3d.h"
#include "render/fb.h"
#include "render/span.h"
#include "render/view/view.h"
#include "render/world/world.h"
#include "render/project/project.h"
#include "render/munge/munge.h"
#include "render/sprite/sprite.h"
#include "render/particle.h"
#include "tex/liquid.h"
#include "tex/tex.h"
#include "seq/seq.h"
#include "resource/resource.h"
#include "entity/entity.h"

/*
 * Full vertical field of view, radians — the engine's compiled default.
 *
 * PINNED (projection.md §1.2/§1.3): the engine derives its focal from the
 * `vp_fov` cvar (compiled default 1.5), giving vFOV = 2*atan(vp_fov /
 * (2*aspect_fix)) = 2*atan(0.5625) = 58.72 deg, NOT the 90 deg this lane
 * previously used as an untuned placeholder. View_SetCamera converts back with
 * vpFov = 2*aspect_fix*tan(fovY/2), so this literal reproduces vpFov = 1.5
 * exactly on the no---fov path. --fov still overrides it (see scene_render).
 */
#define SCENE_FOVY_RAD 1.0247789f

/* pi, for the yaw/pitch axis poses (no <math.h> in this object). */
#define SCENE_PI 3.14159265358979f

/* degrees -> radians, the engine's own factor (map-geometry.md §6.3). */
#define SCENE_DEG2RAD 0.017453292f

/* Generous per-frame face cap handed to World_CollectFaces. The output array is
 * sized to map->faceCount (the true upper bound: the agree/disagree lists tile
 * each world face exactly once), so this only mirrors the original's stop flag
 * and never truncates shipped maps. */
#define SCENE_FACE_CAP 1000000

/* Resource-name scratch: "textures\" + name (<= 32) + ".TEX" + NUL. Sized well
 * past the loader's own construction so Map_TexturePath never reports a short
 * buffer on shipped names. */
#define SCENE_TEXPATH_MAX 128

/*
 * Scene_FollowCamera — see scene.h. Places the eye above and behind the tracked
 * player and aims it at the player, so pitch follows height (the coupled
 * raise/lower axis CAMERA_SWEEP.md measures). forward = (cos yaw, sin yaw, 0)
 * per r3d.h's Z-up yaw-about-+Z convention.
 */
void Scene_FollowCamera(Scene_Camera *out, const Scene_FollowRig *rig)
{
    float yawRad = rig->playerYawDeg * SCENE_DEG2RAD;
    float fx = cosf(yawRad);
    float fy = sinf(yawRad);

    out->origin[0] = rig->playerOrigin[0] - fx * rig->boom;
    out->origin[1] = rig->playerOrigin[1] - fy * rig->boom;
    out->origin[2] = rig->playerOrigin[2] + rig->height;
    out->yawDeg    = rig->playerYawDeg;
    /* Look down at the player: the camera->player vector is forward*boom up*height,
     * so its elevation is -atan2(height, boom). Convert rad -> deg for Scene_Camera. */
    /* Pinned spawn camera: fixed 25 deg tilt off straight-down (SPAWN_CAMERA_LIVE). */
    out->pitchDeg  = -(90.0f - SCENE_TILT_DEG);
    out->rollDeg   = 0.0f;
    /* FOV is not a property of the follow rig; leave it at the scene default (0)
     * so the caller may override it (e.g. --fov) without touching the rig. */
    out->fovDeg    = 0.0f;
}

/* Flat-shade palette index for a face: never 0 (the cleared background). */
static uint8_t scene_face_color(uint16_t textureId)
{
    return (uint8_t)(1u + (textureId % 255u));
}

/*
 * Per-textureId cache for one frame. `tex` is the loaded handle (a permanent
 * zone block that outlives its purgable pixels); w/h are mip0 dimensions captured
 * at load so the Ren_Texture can be rebuilt at draw time without re-reading the
 * header. `attempted` records that a load was tried, so an unresolvable texture
 * is not retried for every face that references it.
 */
typedef struct {
    Tex     *tex;
    int      w;
    int      h;
    uint8_t  attempted;         /* 1 = settled, 2 = no memory: again at `again`   */
    uint8_t  holes;             /* its mips contain texel 0                       */
    uint32_t again;             /* a g_frameNo                                    */
    int16_t  liquid;            /* the LIQUID.TXT entry + 1, 0 = none, -1 = unasked */
} SceneTex;

/* Frames rendered, and how many of them to wait before asking for memory again. */
static uint32_t g_frameNo;
#define SCENE_RETRY_FRAMES 15u

/* ------------------------------------------------------------------ */
/* World pixels on the second processor                                */
/* ------------------------------------------------------------------ */

/*
 * The world pass decides front to back which pixels a face gets. Filling them does not depend on
 * that order any more, so with a second processor (PAL_Jobs_Helper) the pass only notes them, and
 * both processors draw what is noted: this one when the pass is over, or has to wait. Whatever is
 * freed or written over while the pass is going on may be a texture of such a face, so late_wait
 * goes before that.
 */
#define LATE_FACES  512
#define LATE_VERTS  3072
#define LATE_ITEMS  1024
#define LATE_PIECES 12288
#define LATE_PIXELS 1200                  /* in one item, about */
#define LATE_BAKES  128
#define LATE_SAMPLES 16384                /* lightmap samples of those */
typedef struct {
    Ren_Texture tex;
    int         vert, n;
} LateFace;
typedef struct { int face, piece, count, after; } LateItem;    /* after: a LateBake, or -1 */
/* A surface that is not baked yet: an item, too, before those of its face. face = -1 there. */
typedef struct {
    Ren_Texture tex;
    int         su, sv, mip, offU, offV, samples;
    uint8_t    *out;
} LateBake;
static struct {
    LateFace       face[LATE_FACES];
    Ren_ScreenVert vert[LATE_VERTS];
    LateItem       item[LATE_ITEMS];
    LateBake       bake[LATE_BAKES];
    atomic_int     baked[LATE_BAKES];
    uint8_t        samples[LATE_SAMPLES];
    int            bakes, sampled, after;     /* after: the last one, for the next late_draw */
    ProjPiece      piece[LATE_PIECES];
    ProjPieces     list;
    Ren_DrawState  ds;
    Ren_Framebuffer fb;
    int            on, faces, verts, items;
    int            world;                 /* the world pass is going on */
    int            before;                /* items in rows that were waited for */
} *g_late;

static void late_item(void *ctx, int item)
{
    const LateItem *it = &g_late->item[item - g_late->before];
    const LateFace *f;

    (void) ctx;
    if (it->face < 0) {
        const LateBake *b = &g_late->bake[it->after];

        (void) Munge_Bake(g_late->samples + b->samples, b->su, b->sv, b->tex.pixels, b->tex.width,
                          b->tex.height, b->offU, b->offV, Tex_Colormap(), b->mip, b->out);
        atomic_store_explicit(&g_late->baked[it->after], 1, memory_order_release);
        return;
    }
    /* Items begin in order, so somebody is at it. */
    while (it->after >= 0 &&
           !atomic_load_explicit(&g_late->baked[it->after], memory_order_acquire)) { }
    f = &g_late->face[it->face];
    Proj_DrawPieces(&g_late->ds, &f->tex, &g_late->vert[f->vert], f->n, &g_late->piece[it->piece],
                    it->count);
}

static void late_empty(void)
{
    g_late->faces = g_late->verts = g_late->items = g_late->list.n = 0;
    g_late->bakes = g_late->sampled = 0;
    g_late->after = -1;
}

static void late_wait(void)
{
    int was;

    if (g_late == NULL || !g_late->on)
        return;
    was = Prof_Enter(PROF_WAIT);
    PAL_Jobs_Wait();
    Prof_Leave(was);
    g_late->before += g_late->items;
    late_empty();
}

static void late_begin(const Ren_DrawState *ds, ProjCover *cover)
{
    if (!PAL_Jobs_Helper())
        return;
    if (g_late == NULL && (g_late = PAL_Mem_Alloc(sizeof *g_late)) == NULL)
        return;
    g_late->ds = *ds;
    g_late->fb = *ds->fb;
    g_late->ds.fb = &g_late->fb;          /* the caller's does not live as long */
    g_late->list.at = g_late->piece;
    g_late->list.cap = LATE_PIECES;
    g_late->on = g_late->world = 1;
    g_late->before = 0;
    late_empty();
    cover->later = &g_late->list;
    PAL_Jobs_Open(late_item, NULL);
}

/* Until every pixel of the world is there. */
static void late_end(void)
{
    late_wait();
    if (g_late != NULL)
        g_late->on = 0;
}

/* Whatever is still to be drawn, now: before a texture, a surface or a sheet goes away. */
static void row_draw(void);
static void row_settle(void);
static int  row_waits(void);
static void row_bury(uint8_t *surface);
static void scene_draw_now(void)
{
    row_settle();
    row_draw();
    late_wait();
}

/* Draw a face of the world, now or later. */
static void late_draw(Ren_DrawState *ds, const Ren_Texture *tex, const Ren_ScreenVert *sv, int n,
                      ProjCover *cover)
{
    int from, at, pixels, items;

    if (cover->later == NULL) {
        Proj_DrawFaceCovered(ds, tex, sv, n, cover);
        return;
    }
    if (g_late->faces == LATE_FACES || g_late->verts + n > LATE_VERTS ||
        g_late->list.n > LATE_PIECES * 3 / 4 || g_late->items > LATE_ITEMS / 2)
        late_wait();
    from = g_late->list.n;
    Proj_DrawFaceCovered(ds, tex, sv, n, cover);
    if (g_late->list.n == from) {
        g_late->after = -1;
        return;
    }
    g_late->face[g_late->faces].tex = *tex;
    g_late->face[g_late->faces].vert = g_late->verts;
    g_late->face[g_late->faces].n = n;
    memcpy(&g_late->vert[g_late->verts], sv, (size_t) n * sizeof *sv);
    for (at = from, pixels = items = 0; at < g_late->list.n; at++) {
        pixels += g_late->piece[at].b - g_late->piece[at].a + 1;
        if (at + 1 == g_late->list.n || pixels >= LATE_PIXELS) {
            LateItem *it = &g_late->item[g_late->items + items++];

            it->face = g_late->faces;
            it->after = g_late->after;
            it->piece = from;
            it->count = at + 1 - from;
            from = at + 1;
            pixels = 0;
        }
    }
    g_late->after = -1;
    g_late->verts += n;
    g_late->faces++;
    g_late->items += items;
    PAL_Jobs_Add(items);
}

/* Have a surface baked before the next face that late_draw gets. 0 = do it yourself: there is
 * nobody to do it, or no room. */
static int late_bake(const uint8_t *samples, int su, int sv, const Ren_Texture *tex, int offU,
                     int offV, int mip, uint8_t *out)
{
    const int need = su * sv;
    LateBake *b;
    LateItem *it;

    if (g_late == NULL || !g_late->on || !g_late->world || g_late->bakes == LATE_BAKES ||
        g_late->sampled + need > LATE_SAMPLES || g_late->items >= LATE_ITEMS / 2)
        return 0;
    b = &g_late->bake[g_late->bakes];
    b->tex = *tex;
    b->su = su;
    b->sv = sv;
    b->offU = offU;
    b->offV = offV;
    b->mip = mip;
    b->out = out;
    b->samples = g_late->sampled;
    memcpy(g_late->samples + g_late->sampled, samples, (size_t) need);
    atomic_store_explicit(&g_late->baked[g_late->bakes], 0, memory_order_relaxed);
    it = &g_late->item[g_late->items++];
    it->face = -1;
    it->after = g_late->after = g_late->bakes++;
    g_late->sampled += need;
    PAL_Jobs_Add(1);
    return 1;
}

/*
 * Resolve textureId -> bytes once: build the resource name, Tex_Load it, and
 * capture mip0 dimensions. A failure leaves the slot empty (tex == NULL) so the
 * caller falls back; it is not retried, unless it was memory that was short: then half a
 * second later (a load costs a console milliseconds, and may fail again). The mip0 pointer itself is NOT stored
 * here because Tex_Load's block is purgable — see scene_mip.
 */
static void scene_try_load(const Map *map, SceneTex *slot, uint16_t textureId)
{
    char   path[SCENE_TEXPATH_MAX];
    Tex   *t;
    TexMip mips[TEX_MIP_LEVELS];

    if (slot->attempted == 1 || (slot->attempted == 2 && (int32_t) (g_frameNo - slot->again) < 0))
        return;
    slot->attempted = 1;

    if (Map_TexturePath(map, textureId, path, sizeof path) != MAP_OK)
        return;
    t = Tex_Load(path);
    if (t == NULL || Tex_GetMips(t, mips) != TEX_OK || mips[0].pixels == NULL) {
        if (t != NULL || Tex_LastResult() == TEX_ERR_MEMORY) {
            slot->attempted = 2;
            slot->again = g_frameNo + SCENE_RETRY_FRAMES;
        }
        Tex_Free(t);
        return;
    }
    slot->w = Tex_Width(t);
    slot->h = Tex_Height(t);
    if (slot->w <= 0 || slot->h <= 0) {
        Tex_Free(t);
        slot->w = slot->h = 0;
        return;
    }
    slot->tex = t;
    slot->holes = memchr(mips[0].pixels, 0,
                         (size_t) (mips[TEX_MIP_LEVELS - 1].pixels - mips[0].pixels) +
                             mips[TEX_MIP_LEVELS - 1].size) != NULL;
}

/*
 * Build a Ren_Texture over mip `mip` from a resolved slot, re-fetching the pointers through
 * Tex_GetMips so that a texture purged under zone pressure reports TEX_ERR_MEMORY instead of
 * being sampled after it is gone. Returns 1 and fills `out`, or 0 when unusable.
 */
static int scene_build_mip(const SceneTex *slot, int mip, Ren_Texture *out)
{
    TexMip mips[TEX_MIP_LEVELS];

    if (slot->tex == NULL || (slot->w >> mip) <= 0 || (slot->h >> mip) <= 0)
        return 0;
    if (Tex_GetMips(slot->tex, mips) != TEX_OK || mips[mip].pixels == NULL)
        return 0;
    Ren_TextureInit(out, mips[mip].pixels, slot->w >> mip, slot->h >> mip, slot->w >> mip);
    return 1;
}

/*
 * One mip of a texture, whatever that takes. The zone purges texture pixels when it needs
 * the room, at any time, and leaves the handle behind; such a texture is loaded again. One
 * that would not load in the first place is not tried again.
 */
static int scene_mip(const Map *map, SceneTex *slot, uint16_t textureId, int mip,
                     Ren_Texture *out)
{
    TexMip mips[TEX_MIP_LEVELS];

    scene_try_load(map, slot, textureId);
    if (slot->tex != NULL && Tex_GetMips(slot->tex, mips) != TEX_OK) {
        Tex_Free(slot->tex);
        slot->tex = NULL;
        slot->attempted = 0;
        g_prof.reloads++;
        scene_try_load(map, slot, textureId);
    }
    return scene_build_mip(slot, mip, out);
}

/* --- baked-surface cache (live-loop performance) --------------------------
 * Baking a surface costs one colormap lookup per texel, and dominated a live frame when it
 * ran for every face every frame. The baked surface for a map face at a mip is
 * deterministic: it depends on the face's lightmap, its texture pixels, and the colormap.
 * Cache it by face index and mip (retail's face->mipCache[4]) and reuse it across frames.
 *
 * LRU eviction keeps the total under a budget and never evicts the surface being returned
 * in the same call. A face whose surface would not fit is baked transiently and freed by
 * the caller; it lacks the changing light (scene_relight), which matters only when memory for the
 * cache itself has run out.
 *
 * Invalidation: the map and colormap are compared by a content signature (not
 * just the pointer), so a reload that reuses the same address with different
 * content flushes the cache. The signatures are recomputed once per render call
 * from the map's addresses, counts, bounds and texture names; the entry array is
 * rebuilt only when a signature actually changes. A
 * texture whose pixels change while its textureId stays the same would still be
 * stale (no such path exists in the mounted-pack engine, but animated-texture
 * scroll (§9) must add its phase to the key when implemented). Callers that replace a
 * map/texture out of band must call Scene_FlushMungeCache().
 *
 * Freed at exit and by Scene_FlushMungeCache(); the engine also flushes it at
 * map/texture teardown. */
/* Evicts least-recently-used surfaces; a platform sets its own budget at build time. */
#ifndef SCENE_MUNGE_CACHE_BYTES
#define SCENE_MUNGE_CACHE_BYTES (96u * 1024u * 1024u)
#endif

typedef struct {
    uint8_t  *surface;
    uint32_t  stamp;
    uint32_t  bytes;
    uint16_t  textureId;       /* key: face's texture mapping */
    uint16_t  lit;             /* baked with changing light: 1 + its place in g_lit */
} scene_munge_entry;           /* [face * MUNGE_MIPS + mip] */

static const Map     *s_munge_map;
static const uint8_t *s_munge_colormap;
static uint32_t       s_munge_map_sig;
static uint32_t       s_munge_cmap_sig;
static scene_munge_entry *s_munge_entries;
static uint32_t       s_munge_count;
static size_t         s_munge_bytes;
static uint32_t       s_munge_stamp;
/* The stamps given out while the last picture's row was made (see SceneRow): `from` exclusive, `to`
 * inclusive. `hit`: the surface scene_cached_surface found last was among them. */
static struct { uint32_t from, to, next; int hit; } g_over;
static int            s_munge_atexit;

/* The surfaces that have more than their stored light baked in just now, few at any time. */
#define SCENE_LIT_MAX 512
static struct { uint32_t sum; uint8_t *samples; } g_lit[SCENE_LIT_MAX];
static int g_lit_full;                    /* said so in the log */

static void scene_lit_drop(uint16_t *lit)
{
    if (*lit != 0u) {
        PAL_Mem_Free(g_lit[*lit - 1].samples);
        g_lit[*lit - 1].samples = NULL;
        g_lit[*lit - 1].sum = 0;
    }
    *lit = 0;
}

static void scene_munge_entry_clear(scene_munge_entry *e)
{
    scene_lit_drop(&e->lit);
    e->surface = NULL;
    e->bytes = 0;
    e->textureId = 0;
    e->stamp = 0;
}

static float scene_anim_elapsed = -1.0f;   /* <0 => static (start frame) */
static float scene_liquid_elapsed = -1.0f; /* the pictures' clock, <0 => not run */

/* What scene_floor_face and scene_floor_row last answered for a place. Both depend on the
 * loaded map alone, and nearly every sprite stands where it stood a frame ago. The first has two
 * answers for each number: sprites that take turns in one place would be searched for every time. */
#define SCENE_FLOOR_MEMO 256
#define SCENE_FLOOR_SETS 512
typedef struct { float at[3], z; const MapFace *face; int known; } SceneFloor;
static SceneFloor g_floor_memo[SCENE_FLOOR_SETS][2];

/* The faces of a cell of the face grid that can be a floor, with all that the search asks of most of them in one
 * line of the 3DS's cache; made when the cell is first searched. A cell can have hundreds of faces, and an actor
 * that moves has its floor searched for in every picture. */
typedef struct { float mins[2], maxs[2], normal[3], dist; } SceneFloorFace;
typedef struct { int count; const SceneFloorFace *at; const MapFace **face; void *memory; } SceneFloorCell;
static SceneFloorCell *g_floor_cells;
static uint32_t        g_floor_cell_count;

static void scene_floors_free(void)
{
    uint32_t i;

    memset(g_floor_memo, 0, sizeof g_floor_memo);
    for (i = 0; i < g_floor_cell_count; i++)
        PAL_Mem_Free(g_floor_cells[i].memory);
    PAL_Mem_Free(g_floor_cells);
    g_floor_cells = NULL;
    g_floor_cell_count = 0;
}

void Scene_FacesChanged(void) { scene_floors_free(); }
static struct { const MapFace *face; int sample, light; } g_light_memo[SCENE_FLOOR_MEMO];

static void scene_munge_cache_free(void)
{
    uint32_t i;

    scene_draw_now();
    scene_floors_free();
    memset(g_light_memo, 0, sizeof g_light_memo);
    if (s_munge_entries != NULL) {
        for (i = 0; i < s_munge_count; i++)
            if (s_munge_entries[i].surface != NULL) {
                PAL_Mem_Free(s_munge_entries[i].surface);
                scene_munge_entry_clear(&s_munge_entries[i]);
            }
        PAL_Mem_Free(s_munge_entries);
    }
    s_munge_entries = NULL;
    s_munge_count = 0;
    s_munge_bytes = 0;
    s_munge_map = NULL;
    s_munge_colormap = NULL;
    s_munge_map_sig = 0;
    s_munge_cmap_sig = 0;
}

/* Textures of the current map, loaded on first visible use and kept until the map
 * changes. (They used to be loaded, RLE-decoded and freed again on every frame.) */
static SceneTex  *g_tex_cache;
static uint32_t   g_tex_cache_count;
static const Map *g_tex_cache_map;
static uint32_t   g_tex_cache_sig;     /* scene_map_signature: same address, other level */

static void scene_tex_cache_free(void)
{
    uint32_t i;

    for (i = 0; g_tex_cache != NULL && i < g_tex_cache_count; i++)
        if (g_tex_cache[i].tex != NULL)
            Tex_Free(g_tex_cache[i].tex);
    PAL_Mem_Free(g_tex_cache);
    g_tex_cache = NULL;
    g_tex_cache_count = 0;
    g_tex_cache_map = NULL;
}

static uint32_t scene_map_signature(const Map *map);

static SceneTex *scene_tex_cache_ensure(const Map *map)
{
    uint32_t i, sig = scene_map_signature(map);

    if (g_tex_cache != NULL && g_tex_cache_map == map &&
        g_tex_cache_count == map->textureCount && g_tex_cache_sig == sig)
        return g_tex_cache;
    scene_tex_cache_free();
    if (map->textureCount == 0u)
        return NULL;
    g_tex_cache = (SceneTex *) PAL_Mem_Alloc((size_t)map->textureCount * sizeof(SceneTex));
    if (g_tex_cache == NULL)
        return NULL;
    for (i = 0; i < map->textureCount; i++) {
        g_tex_cache[i].tex = NULL;
        g_tex_cache[i].w = g_tex_cache[i].h = 0;
        g_tex_cache[i].attempted = 0;
        g_tex_cache[i].holes = 0;
        g_tex_cache[i].liquid = -1;
    }
    g_tex_cache_count = map->textureCount;
    g_tex_cache_map = map;
    g_tex_cache_sig = sig;
    return g_tex_cache;
}

/* Proj_Face clamps every vertex to the frame border, so a polygon wholly beyond one
 * edge collapses to zero extent on that axis and can light no pixel centre. */
static int scene_offscreen(const Ren_ScreenVert *sv, int n)
{
    float x0 = sv[0].x, x1 = sv[0].x, y0 = sv[0].y, y1 = sv[0].y;
    int   i;

    for (i = 1; i < n; i++) {
        if (sv[i].x < x0) x0 = sv[i].x;
        if (sv[i].x > x1) x1 = sv[i].x;
        if (sv[i].y < y0) y0 = sv[i].y;
        if (sv[i].y > y1) y1 = sv[i].y;
    }
    return x0 == x1 || y0 == y1;
}

/* The frame's collected faces: one list, kept, instead of ~120 KB zeroed per frame. */
static WorldFace *g_faces;
static uint32_t   g_faces_cap;

static WorldFace *scene_face_list(uint32_t need)
{
    if (need > g_faces_cap) {
        PAL_Mem_Free(g_faces);
        g_faces = (WorldFace *) PAL_Mem_Alloc((size_t) need * sizeof *g_faces);
        g_faces_cap = g_faces != NULL ? need : 0u;
    }
    return g_faces;
}

static void scene_depth_free(void);
static void row_free(void);

static const Map *g_aheadMap;              /* the level scene_preload has seen to */
static uint32_t   g_aheadSig;
static void       scene_clear_free(void);

void Scene_FlushMungeCache(void)
{
    g_aheadMap = NULL;
    scene_clear_free();
    scene_tex_cache_free();
    scene_munge_cache_free();
    Tex_LiquidFlush();
    Sprite_FlushCache();
    scene_depth_free();
    row_free();
    Gpu_Forget();
    PAL_Mem_Free(g_faces);
    g_faces = NULL;
    g_faces_cap = 0u;
}

static void scene_munge_cache_atexit(void)
{
    scene_munge_cache_free();
}

static uint32_t scene_hash_u32(uint32_t h, uint32_t v)
{
    return (h ^ v) * 16777619u;      /* FNV-1a, 32-bit */
}

/* Which level the caches belong to. A level change flushes them (MAP_Shutdown), so this only
 * has to notice a caller that swapped the map behind their back, at a reused address too:
 * array addresses, counts, bounds and the texture names, a few hundred words per frame.
 * A face's textureId is not in it (doors change theirs; every entry carries its own). */
static struct { const Map *map; uint32_t is; int keep; } g_sig;     /* keep = during a frame */
static uint32_t scene_map_signature(const Map *map)
{
    uint32_t h = 2166136261u, v;
    size_t   i, n;
    int      k;

    if (map == NULL)
        return 0;
    if (g_sig.keep && g_sig.map == map)
        return g_sig.is;
    h = scene_hash_u32(h, (uint32_t)(uintptr_t)map->faces);
    h = scene_hash_u32(h, (uint32_t)(uintptr_t)map->vertices);
    h = scene_hash_u32(h, map->faceCount);
    h = scene_hash_u32(h, map->vertexCount);
    h = scene_hash_u32(h, map->bspCount);
    h = scene_hash_u32(h, map->worldActorCount);
    h = scene_hash_u32(h, map->textureCount);
    for (k = 0; k < 3; k++) {
        memcpy(&v, &map->worldMins[k], sizeof v);
        h = scene_hash_u32(h, v);
        memcpy(&v, &map->worldMaxs[k], sizeof v);
        h = scene_hash_u32(h, v);
    }
    n = map->textureNames != NULL ? (size_t)map->textureCount * MAP_TEXTURENAME_LEN : 0u;
    for (i = 0; i + sizeof v <= n; i += sizeof v) {
        memcpy(&v, map->textureNames + i, sizeof v);
        h = scene_hash_u32(h, v);
    }
    g_sig.map = map;
    g_sig.is = h;
    return h;
}

/* The tables are loaded once (TEX_Shutdown flushes): a sample is enough to tell two apart. */
static uint32_t scene_cmap_signature(const uint8_t *colormap)
{
    uint32_t h = 2166136261u;
    size_t   i, n = Tex_ColormapSize();

    if (colormap == NULL || n == 0)
        return 0;
    for (i = 0; i < n; i += 61u)
        h = scene_hash_u32(h, colormap[i]);
    return h;
}

static void scene_munge_cache_ensure(const Map *map, const uint8_t *colormap)
{
    uint32_t msig = scene_map_signature(map);
    uint32_t csig = scene_cmap_signature(colormap);

    if (s_munge_map == map && s_munge_colormap == colormap &&
        s_munge_map_sig == msig && s_munge_cmap_sig == csig &&
        (s_munge_entries != NULL || map == NULL || map->faceCount == 0u))
        return;

    scene_munge_cache_free();
    if (map == NULL || map->faceCount == 0u)
        return;
    s_munge_entries = (scene_munge_entry *)PAL_Mem_Alloc(
        (size_t)map->faceCount * MUNGE_MIPS * sizeof(scene_munge_entry));
    if (s_munge_entries == NULL)
        return;                        /* keys stay NULL: a later call retries */
    s_munge_count = map->faceCount * MUNGE_MIPS;
    memset(s_munge_entries, 0, s_munge_count * sizeof *s_munge_entries);
    s_munge_map = map;
    s_munge_colormap = colormap;
    s_munge_map_sig = msig;
    s_munge_cmap_sig = csig;
    if (!s_munge_atexit) {
        atexit(scene_munge_cache_atexit);
        s_munge_atexit = 1;
    }
}

/* Free the surfaces that were not drawn for longest until `bytes` more fit the budget with an
 * eighth of it to spare: the search looks at every entry, so it must not run per bake. */
static void scene_munge_cache_trim(size_t bytes)
{
    const size_t keep = SCENE_MUNGE_CACHE_BYTES - SCENE_MUNGE_CACHE_BYTES / 8u;

    if (s_munge_bytes + bytes <= SCENE_MUNGE_CACHE_BYTES)
        return;
    scene_draw_now();
    while (s_munge_bytes != 0u && s_munge_bytes + bytes > keep) {
        uint32_t i, age, oldest = 0u;

        for (i = 0; i < s_munge_count; i++)
            if (s_munge_entries[i].surface != NULL &&
                (age = s_munge_stamp - s_munge_entries[i].stamp) > oldest)
                oldest = age;
        for (i = 0; i < s_munge_count; i++)
            if (s_munge_entries[i].surface != NULL &&
                s_munge_stamp - s_munge_entries[i].stamp >= oldest - oldest / 4u) {
                s_munge_bytes -= s_munge_entries[i].bytes;
                PAL_Mem_Free(s_munge_entries[i].surface);
                scene_munge_entry_clear(&s_munge_entries[i]);
            }
    }
}

/* Store a baked surface; 1 = cached, 0 = caller keeps/frees it transiently. */
static int scene_munge_cache_put(uint32_t idx, uint8_t *surface, size_t bytes,
                                 uint16_t textureId)
{
    scene_munge_entry *e;

    if (s_munge_entries == NULL || idx >= s_munge_count)
        return 0;
    e = &s_munge_entries[idx];
    if (e->surface != NULL) {
        scene_draw_now();
        s_munge_bytes -= e->bytes;
        PAL_Mem_Free(e->surface);
        scene_munge_entry_clear(e);
    }
    scene_munge_cache_trim(bytes);
    if (s_munge_bytes + bytes > SCENE_MUNGE_CACHE_BYTES)
        return 0;                      /* too large on its own */
    e->surface = surface;
    e->bytes = (uint32_t) bytes;
    e->textureId = textureId;
    e->stamp = ++s_munge_stamp;
    s_munge_bytes += bytes;
    return 1;
}

/* originU/originV are fractions of the texture: PINNED ((int)(W*origin)+64000) % W. */
static int scene_tex_offset(float origin, int size)
{
    float f = origin * (float) size;
    int   v;

    if (size <= 0 || !(f > -1.0e9f && f < 1.0e9f))
        return 0;                       /* two shipped faces hold garbage floats */
    v = ((int) f + 64000) % size;
    return v < 0 ? v + size : v;
}

/* Texels to bake in one frame, 0 = no limit; a slow machine sets it so that a new room does
 * not stall the game. Not a hard limit: see scene_mip_now. */
#ifndef SCENE_BAKE_BUDGET
#define SCENE_BAKE_BUDGET 0u
#endif
static uint32_t g_bake_budget = SCENE_BAKE_BUDGET, g_baked;

void Scene_SetBakeBudget(uint32_t texelsPerFrame) { g_bake_budget = texelsPerFrame; }

/* Is there a finished surface of a face at a mip? */
static scene_munge_entry *scene_cached_entry(const Map *map, const MapFace *face, int mip)
{
    scene_munge_entry *e;

    if (s_munge_entries == NULL || Tex_Colormap() == NULL || face->lightmap == NULL ||
        face < map->faces || face >= map->faces + map->faceCount)
        return NULL;
    e = &s_munge_entries[(size_t) (face - map->faces) * MUNGE_MIPS + (size_t) mip];
    return e->surface != NULL && e->textureId == face->textureId ? e : NULL;
}

/* That surface, to draw with: it counts as used now, and g_over.hit says whether the last picture
 * used it. Only the first call in a picture can tell. */
static int scene_cached_surface(const Map *map, const MapFace *face, int mip,
                                uint8_t **outSurface)
{
    scene_munge_entry *e = scene_cached_entry(map, face, mip);

    g_over.hit = 0;                         /* a surface baked now is nobody else's */
    if (e == NULL)
        return 0;
    g_over.hit = e->stamp - g_over.from - 1u < g_over.to - g_over.from;
    e->stamp = ++s_munge_stamp;
    *outSurface = e->surface;
    return 1;
}

/*
 * scene_try_munge — bake one face's shaded surface (SURFACE-CACHE LIGHTING) at a mip.
 *
 * Decodes the face's stored lightmap and remaps the texture's mip through the colormap row
 * the light selects (munge.h). On any failure — no lightmap, no colormap, a texture over
 * MUNGE_STAGING_LIMIT, or an allocation refusal — returns 0 and the caller draws the raw
 * mip0 instead, so a face that cannot be lit still renders.
 *
 * On success returns 2 when the surface is owned by the cache (the caller must
 * NOT free it) or 1 when it is a transient PAL_Mem_Alloc buffer the caller frees
 * after the draw.
 */
static int scene_try_munge(const Map *map, const MapFace *face, const Ren_Texture *tex,
                           int mip, uint8_t **outSurface)
{
    const uint8_t *colormap = Tex_Colormap();
    int su = (int) face->lightWidth;
    int sv = (int) face->lightHeight;
    int w = 0, h = 0, ok;
    const int offU = scene_tex_offset(face->uv[0], tex->width);
    const int offV = scene_tex_offset(face->uv[1], tex->height);
    size_t need = (size_t) su * (size_t) sv, bytes;
    uint8_t *decoded, *surface;

    if (colormap == NULL || face->lightmap == NULL || su <= 0 || sv <= 0 ||
        !Munge_SurfaceDims(su, sv, mip, &w, &h))
        return 0;
    bytes = (size_t) w * (size_t) h;
    decoded = (uint8_t *) PAL_Mem_Alloc(need);
    surface = (uint8_t *) PAL_Mem_Alloc(bytes);
    ok = decoded != NULL && surface != NULL &&
         Map_LightmapDecode(face, decoded, need) == (int) need &&
         Munge_Fits(su, sv, tex->width, tex->height, mip) &&
         (late_bake(decoded, su, sv, tex, offU, offV, mip, surface) ||
          Munge_Bake(decoded, su, sv, tex->pixels, tex->width, tex->height, offU, offV, colormap,
                     mip, surface));
    PAL_Mem_Free(decoded);
    if (!ok) {
        PAL_Mem_Free(surface);
        return 0;
    }
    g_prof.bakes++;
    g_baked += (uint32_t) bytes;
    *outSurface = surface;
    if (face >= map->faces && face < map->faces + map->faceCount &&
        scene_munge_cache_put((uint32_t) (face - map->faces) * MUNGE_MIPS + (uint32_t) mip,
                              surface, bytes, face->textureId))
        return 2;
    return 1;
}

/*
 * PORT DECISION, only with a bake budget: the mip to draw in this frame when `mip` is the
 * right one. A face whose surface would take the frame over the budget makes do with the next
 * coarser one it has, or with the finest that still fits. Faces come nearest first, so those
 * get theirs first; the others follow in the next frames. Two things go over the budget all
 * the same: the first bake of a frame, or a surface larger than all of it would never come;
 * and the coarsest mip (1/64 of the texels), because a face needs something to show.
 */
static int scene_mip_now(const Map *map, const MapFace *face, int mip)
{
    int m, w, h;

    if (g_bake_budget == 0u || scene_cached_entry(map, face, mip) != NULL)
        return mip;
    for (m = mip + 1; m < MUNGE_MIPS; m++)
        if (scene_cached_entry(map, face, m) != NULL)
            break;
    for (; mip < m; mip++)
        if (g_baked == 0u || !Munge_SurfaceDims((int) face->lightWidth, (int) face->lightHeight,
                                                mip, &w, &h) ||
            g_baked + (uint32_t) w * (uint32_t) h <= g_bake_budget)
            return mip;
    return mip < MUNGE_MIPS ? mip : MUNGE_MIPS - 1;
}

/* ------------------------------------------------------------------ */
/* Changing light                                                      */
/* ------------------------------------------------------------------ */

/*
 * A surface is baked with the light the map stores. Two things come on top (0x4a05e0):
 *
 * DIMMERS: a face may have further lightmaps, each added at the strength of a named dimmer.
 * Those called DIM_GLOW... swing between 0 and 1 (0x486430, rates from 0x484480). Shipped are
 * two, both DIM_GLOW: 65 faces of COMPANY and 103 of GENERATE. Of the other names, DIM_FLASH...
 * and DIM_FLICKER, there are none, so they are not ported.
 *
 * MOVING LIGHTS (0x486b90): up to 16 actors with flag 0x20000, such as a muzzle flash, light the
 * world's faces and the sprites in reach. Brush faces are in no BSP leaf and so not in the grid
 * this searches (0x496ad0, count from 0x49588e): retail leaves them dark. Flag 0x100000 marks a
 * coloured light, for the D3D renderer alone.
 *
 * Retail bakes such a face again in every frame. Here a surface remembers what it was baked
 * with, and only the cells whose colormap rows have changed are baked again, in place.
 */
#define SCENE_LIGHTS       16
#define SCENE_EF_LIGHT     0x00020000u
#define SCENE_EF_LIGHT_D3D 0x00100000u
typedef struct {
    float    at[3], radius;
    uint32_t level;                       /* +0x150; faces take the low byte, sprites all of it */
} SceneLight;
static SceneLight g_light[SCENE_LIGHTS];
static int        g_lights;

/* The GPU renderer's list: with colour, those marked for it alone too, and a flicker of its own. */
static int scene_lights_chip(const Map *map, const EntityPool *pool, GpuLight out[SCENE_LIGHTS])
{
    const MapFaceGrid *grid = &map->faceGrid;
    static uint32_t random = 1u;
    int             slot, n = 0;

    for (slot = 0; pool != NULL && slot < ENTITY_MAX_SLOTS && n < SCENE_LIGHTS; slot++) {
        const Entity *e;
        float         at[3], radius;
        uint32_t      level;

        if (!Entity_IsLive(pool, slot))
            continue;
        e = Entity_ConstAt(pool, slot);
        radius = (float) (Entity_GetRaw(e, 0x14cu / 4u) & 0xff0u);
        level = Entity_GetRaw(e, 0x150u / 4u);
        if ((Entity_Flags(e) & SCENE_EF_LIGHT) == 0u || !(radius > 0.0f) || level == 0u)
            continue;
        Entity_GetOrigin(e, at);
        random = random * 1664525u + 1013904223u;
        GpuLight_Set(&out[n], at, radius, level, random >> 16);
        /* one of the sixteen only when it can be seen on the map: its box on the grid of 256 units */
        if (out[n].reach > 0.0f && at[0] + out[n].reach >= grid->originX && at[1] + out[n].reach >= grid->originY &&
            at[0] - out[n].reach < grid->originX + 256.0f * (float) grid->cols &&
            at[1] - out[n].reach < grid->originY + 256.0f * (float) grid->rows)
            n++;
    }
    return n;
}

static void scene_lights_collect(const EntityPool *pool)
{
    int slot;

    g_lights = 0;
    for (slot = 0; pool != NULL && slot < ENTITY_MAX_SLOTS && g_lights < SCENE_LIGHTS; slot++) {
        const Entity *e;
        SceneLight   *l = &g_light[g_lights];

        if (!Entity_IsLive(pool, slot))
            continue;
        e = Entity_ConstAt(pool, slot);
        if ((Entity_Flags(e) & (SCENE_EF_LIGHT | SCENE_EF_LIGHT_D3D)) != SCENE_EF_LIGHT)
            continue;
        /* the renderer has the radius from the network message: a byte, in steps of 16 */
        l->radius = (float) (Entity_GetRaw(e, 0x14cu / 4u) & 0xff0u);
        l->level  = Entity_GetRaw(e, 0x150u / 4u);
        if (!(l->radius > 0.0f) || l->level == 0u)
            continue;
        Entity_GetOrigin(e, l->at);
        g_lights++;
    }
}

/* The time since the last picture, 0.1 s at most. Another level, or a clock that went back, ends
 * what the effects have in the air. */
static float g_dt;
static float g_picture_dt;                /* the same on the clock of Scene_RunPictures */

static void scene_clock(const Map *map)
{
    static const Map *was;
    static float      last = -1.0f, seen;
    static uint32_t   sig;

    g_dt = scene_anim_elapsed - last;
    if (map != was || s_munge_map_sig != sig || g_dt < 0.0f || last < 0.0f) {
        Scene_FxReset();
        g_dt = 0.0f;
    }
    g_dt = g_dt > 0.1f ? 0.1f : g_dt;
    was = map;
    sig = s_munge_map_sig;
    last = scene_anim_elapsed;
    g_picture_dt = scene_liquid_elapsed < 0.0f ? g_dt : scene_liquid_elapsed - seen;
    g_picture_dt = g_picture_dt > 0.1f ? 0.1f : g_picture_dt;
    seen = scene_liquid_elapsed;
}

/* Let the glowing dimmers swing on. Without a clock, as in a still picture, they stay at 0. */
static void scene_dimmers_run(const Map *map)
{
    static const struct { const char *name; float rate; } glow[] = {
        { "DIM_GLOWVERYFAST", 2.0f }, { "DIM_GLOWFAST", 1.25f }, { "DIM_GLOW", 0.75f },
        { "DIM_GLOWSLOW", 0.4f },     { "DIM_GLOWVERYSLOW", 0.2f }
    };
    static struct { float at, sign; } now[sizeof glow / sizeof glow[0]];
    const float  dt = g_picture_dt;
    uint32_t     i, k;

    if (map->dimmerCount == 0u || !(dt > 0.0f))
        return;
    for (k = 0; k < sizeof glow / sizeof glow[0]; k++) {
        if (now[k].sign == 0.0f)
            now[k].sign = 1.0f;
        now[k].at += now[k].sign * glow[k].rate * dt;
        if (now[k].at > 1.0f || now[k].at < 0.0f) {
            now[k].at = now[k].at > 1.0f ? 1.0f : 0.0f;
            now[k].sign = -now[k].sign;
        }
        for (i = 0; i < map->dimmerCount; i++)
            if (strcmp(map->dimmers[i].name, glow[k].name) == 0)
                map->dimmers[i].intensity = now[k].at;
    }
}

/* What a dimmer adds to a sample: a byte of the product (0x4a05e0). */
static int scene_dim_light(const MapDimRef *d, int sample)
{
    return d->dimmer != NULL && d->staticMap != NULL
         ? (int) ((float) d->staticMap[sample] * d->dimmer->intensity) & 0xff : 0;
}

/* The changing light on a face: 0 for none, or else a number that differs from that of any
 * other light. It is added to `samples`, if there are any. */
static uint32_t scene_face_light(const MapFace *f, uint8_t *samples)
{
    const int su = (int) f->lightWidth, sv = (int) f->lightHeight;
    uint32_t  sum = 0;
    int       i, k;

    for (k = 0; k < (int) f->dimCount && f->dims != NULL; k++) {
        const MapDimRef *d = &f->dims[k];

        if (d->dimmer == NULL || !(d->dimmer->intensity > 0.0f))
            continue;
        sum = scene_hash_u32(scene_hash_u32(sum, (uint32_t) k + 1u),
                             (uint32_t) (d->dimmer->intensity * 65536.0f)) | 1u;
        for (i = 0; samples != NULL && i < su * sv; i++) {
            const int v = samples[i] + scene_dim_light(d, i);

            samples[i] = (uint8_t) (v < 255 ? v : 255);
        }
    }
    if (f->plane == NULL || f->texSys == NULL || (f->flags & MAP_FF_POLYOBJ) != 0u)
        return sum;
    for (k = 0; k < g_lights; k++) {
        const SceneLight *l = &g_light[k];
        const float      *p = f->plane->normal, *t = f->texSys->uv, r = l->radius;
        float             at[2], d[3], len;
        uint32_t          bits[3];

        if (!(f->mins[2] < l->at[2] + r && l->at[2] - r < f->maxs[2] &&
              f->mins[0] <= l->at[0] + r && l->at[0] - r <= f->maxs[0] &&
              f->mins[1] <= l->at[1] + r && l->at[1] - r <= f->maxs[1]))
            continue;
        d[0] = l->at[0] - f->uv[2];
        d[1] = l->at[1] - f->uv[3];
        d[2] = l->at[2] - f->f50;
        for (i = 0; i < 2; i++, t += 3) {
            len = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            at[i] = len > 0.0f ? (d[0] * t[0] + d[1] * t[1] + d[2] * t[2]) / len : 0.0f;
        }
        if (!Munge_AddLight(samples, su, sv, at[0], at[1],
                            fabsf(p[0] * l->at[0] + p[1] * l->at[1] + p[2] * l->at[2] -
                                  f->plane->dist), r, (int) (l->level & 0xffu)))
            continue;
        memcpy(bits, l->at, sizeof bits);
        for (i = 0; i < 3; i++)
            sum = scene_hash_u32(sum, bits[i]);
        sum = scene_hash_u32(scene_hash_u32(sum, (uint32_t) (int) r), l->level) | 1u;
    }
    return sum;
}

/* Has one of the four samples on the corners of a cell moved to another row? */
static int scene_cell_moved(const uint8_t *upper, const uint8_t *lower, int i, int su)
{
    return upper[i] | lower[i] | (i + 1 < su ? upper[i + 1] | lower[i + 1] : 0);
}

/* Bring a finished surface up to date with the changing light. */
static void scene_relight(const Map *map, SceneTex *slot, const MapFace *face, int mip)
{
    static uint32_t    next;
    scene_munge_entry *e;
    Ren_Texture        raw;
    uint8_t           *now = map->buildSurface;   /* the map's own scratch: 8 bytes a sample */
    uint8_t           *moved = now + map->maxLightmapArea, *was;
    const int          su = (int) face->lightWidth, sv = (int) face->lightHeight;
    const size_t       need = (size_t) su * (size_t) sv;
    uint32_t           sum, i;
    int                cells[4], w, h, k;

    if (s_munge_entries == NULL || now == NULL || need > (size_t) map->maxLightmapArea ||
        !Munge_SurfaceDims(su, sv, mip, &w, &h))
        return;
    e = &s_munge_entries[(size_t) (face - map->faces) * MUNGE_MIPS + (size_t) mip];
    if (e->surface == NULL || (e->lit == 0u && face->dimCount == 0u && g_lights == 0))
        return;
    /* PORT DECISION, only with a bake budget: a glowing face follows its dimmer in every
     * fourth frame, not all of them in the same one */
    if (g_bake_budget != 0u && e->lit != 0u && face->dimCount != 0u && g_lights == 0 &&
        ((uint32_t) (face - map->faces) + g_frameNo) % 4u != 0u)
        return;
    sum = scene_face_light(face, NULL);
    if (sum == (e->lit != 0u ? g_lit[e->lit - 1].sum : 0u))
        return;
    if (!scene_mip(map, slot, face->textureId, mip, &raw) ||
        Map_LightmapDecode(face, now, need) != (int) need)
        return;
    if (e->lit == 0u) {
        for (i = 0; i < SCENE_LIT_MAX && g_lit[next].samples != NULL; i++)
            next = (next + 1u) % SCENE_LIT_MAX;
        if (i == SCENE_LIT_MAX && !g_lit_full) {      /* the recorded route needs 126 at most */
            g_lit_full = 1;
            PAL_Log("scene: no room for more surfaces with changing light");
        }
        if (i == SCENE_LIT_MAX || (was = (uint8_t *) PAL_Mem_Alloc(need)) == NULL)
            return;
        memcpy(was, now, need);
        g_lit[next].samples = was;
        e->lit = (uint16_t) (next + 1u);
    }
    if (g_over.hit && row_waits()) {
        /* the last picture is not drawn yet and needs it as it was */
        uint8_t *copy = (uint8_t *) PAL_Mem_Alloc(e->bytes);

        if (copy != NULL) {
            memcpy(copy, e->surface, e->bytes);
            row_bury(e->surface);
            e->surface = copy;
        } else {
            row_settle();
        }
    }
    if (g_late != NULL && g_late->on && g_late->after >= 0)
        late_wait();                                  /* it has just been given away to bake */
    was = g_lit[e->lit - 1].samples;
    g_lit[e->lit - 1].sum = sum;
    (void) scene_face_light(face, now);
    for (k = 0; k < (int) need; k++) {
        moved[k] = (uint8_t) (Munge_LightToRow(now[k]) != Munge_LightToRow(was[k]));
        was[k] = now[k];
    }
    w /= MUNGE_SURFACE_SCALE >> mip;
    h /= MUNGE_SURFACE_SCALE >> mip;
    for (cells[1] = 0; cells[1] < h; cells[1]++) {
        const uint8_t *upper = moved + cells[1] * su;
        const uint8_t *lower = cells[1] + 1 < sv ? upper + su : upper;

        cells[3] = cells[1] + 1;
        for (cells[0] = 0; cells[0] < w; cells[0] = cells[2]) {
            cells[2] = cells[0] + 1;
            if (!scene_cell_moved(upper, lower, cells[0], su))
                continue;
            while (cells[2] < w && scene_cell_moved(upper, lower, cells[2], su))
                cells[2]++;
            (void) Munge_BakeCells(now, su, sv, raw.pixels, raw.width, raw.height,
                                   scene_tex_offset(face->uv[0], raw.width),
                                   scene_tex_offset(face->uv[1], raw.height),
                                   Tex_Colormap(), mip, cells, e->surface);
            g_baked += (uint32_t) (cells[2] - cells[0]) << (2 * (4 - mip));
        }
    }
    g_prof.bakes++;
    if (sum == 0u)
        scene_lit_drop(&e->lit);
}

/* What the moving lights add to the light of a sprite at `at` (0x491851). PINNED: the sum is an
 * int and takes a light's whole number, colour and all, so a coloured one either runs into the
 * brightest row or, near its centre, over into the negative and the darkest. */
static int scene_sprite_light(int light, const float at[3])
{
    int i;

    for (i = 0; i < g_lights; i++) {
        const SceneLight *l = &g_light[i];
        const float       d[3] = { at[0] - l->at[0], at[1] - l->at[1], at[2] - l->at[2] };
        const float       dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);

        if (dist <= l->radius)
            light = (int32_t) (uint32_t) (int64_t)
                    ((l->radius - dist) * (float) l->level / l->radius + (float) light);
    }
    return light < 255 ? light : 255;
}

/* Retail's mip for the face just projected (0x48d890): by its nearest corner on the screen. */
static int scene_face_mip(const MapFace *face)
{
    if ((face->flags & MAP_FF_LIQUID) != 0u)
        return 0;
    return Munge_MipForDepth(Proj_NearestDepth(), (face->flags & MAP_FF_ISWALL) != 0u);
}

/* Append decimal digits of `v` to buf at pos; return new length. (No libc.) */
static int scene_put_uint(char *buf, int pos, unsigned v)
{
    char tmp[16];
    int  n = 0;

    if (v == 0)
        tmp[n++] = '0';
    while (v > 0) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0)
        buf[pos++] = tmp[--n];
    return pos;
}

/* The lines per rendered frame, on unless the build or the caller says otherwise. */
#ifndef SCENE_FRAME_LOG
#define SCENE_FRAME_LOG 1
#endif
static int g_frame_log = SCENE_FRAME_LOG;

void Scene_SetFrameLog(int on) { g_frame_log = on; }

static void scene_log_summary(int collected, int opaque, int drawn,
                              int textured, int lit, int fallback, int sprites)
{
    char        msg[192];
    int         p = 0;
    const char *s;

    if (!g_frame_log)
        return;
    s = "scene: collected=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(collected < 0 ? 0 : collected));
    s = " opaque=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(opaque < 0 ? 0 : opaque));
    s = " drawn=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(drawn < 0 ? 0 : drawn));
    s = " textured=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(textured < 0 ? 0 : textured));
    s = " lit=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(lit < 0 ? 0 : lit));
    s = " fallback=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(fallback < 0 ? 0 : fallback));
    s = " sprites=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(sprites < 0 ? 0 : sprites));
    msg[p] = '\0';
    PAL_Log(msg);
}

/* Append a NUL-terminated literal to buf at pos; return new length. (No libc.) */
static int scene_put_str(char *buf, int pos, const char *s)
{
    while (*s != '\0')
        buf[pos++] = *s++;
    return pos;
}

/* Append a signed decimal to buf at pos; return new length. (No libc.) */
static int scene_put_int(char *buf, int pos, int v)
{
    if (v < 0) {
        buf[pos++] = '-';
        v = -v;
    }
    return scene_put_uint(buf, pos, (unsigned)v);
}

/* ASCII case-insensitive equality (the engine's KV/anim lookups are case-insensitive). */
static int scene_stricmp(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

/*
 * Resolve a world-actor `type` through the SEQ registry to a loaded `.SFD` frame:
 * type -> state -> start frame -> "sprites\<name>.sfd" -> sheet cache ->
 * frame at sfdFrameIndex. On success returns 1 with *outSprite borrowed from the
 * cache; *outFrame and *outSeq are filled. Returns 0
 * on any miss. This is the pinned actor-defs.md §2 chain.
 */
/*
 * scene_anim_elapsed — the animation clock, in seconds of elapsed level time.
 * <0 means "static": every pass draws its state's start frame, which is the
 * pre-animation behaviour and keeps a static render byte-identical.
 *
 * PD (elapsed source UNPINNED). Retail drives animation from a global float clock
 * DAT_006bc64c that the frame loop advances by DAT_006bc684 once per frame
 * (animation.md §1); the per-entity deadline then adds speed*duration per frame
 * (animation.md §6.3). The scene lane owns no clock and runs no tick, so the
 * elapsed value is caller-provided through Scene_SetAnimTime and the caller is
 * responsible for accumulating the frame dt into it. The entity's own animation
 * speed (+0x174, init 1.0) and the state-start jitter (rand()/32767*0.127 s) are
 * NOT applied here — the anim clock models speed 1.0 with no jitter (anim.h PORT
 * DECISIONS 1 and 2), so at the default speed 1.0 the frame-vs-time mapping is
 * unchanged and only crowd desynchronisation is omitted.
 */

/* The world tick advances every actor's own +0x08 cursor (retail's driver), so the
 * live engine draws that; the elapsed-clock guess remains for dumps and tools. */
static int g_entity_cursors;
void Scene_UseEntityCursors(int on) { g_entity_cursors = on ? 1 : 0; }

/* Polyobj (door/lift) faces are in no BSP leaf list: the world lane merges the live,
 * moved ones into the collected set, keeping its order. */
static Scene_FaceMergeFn g_face_merge;
void Scene_SetFaceMerge(Scene_FaceMergeFn fn) { g_face_merge = fn; }
static Scene_BrushFacesFn g_brush_faces;
void Scene_SetBrushFaces(Scene_BrushFacesFn fn) { g_brush_faces = fn; }

void Scene_SetAnimTime(float seconds)
{
    scene_anim_elapsed = seconds;
}

void Scene_RunPictures(float seconds)
{
    if (!(seconds > 0.0f))
        seconds = 0.0f;
    scene_liquid_elapsed = (scene_liquid_elapsed > 0.0f ? scene_liquid_elapsed : 0.0f) + seconds;
}

/* The state's start frame index. Anim_StartFrameForState finds it by comparing the
 * start record with the whole frame table (~3900 reads), so remember the answer. */
#define SCENE_STATE_MEMO 1024
static int scene_start_frame(int state)
{
    static int16_t memo[SCENE_STATE_MEMO];      /* 0 unknown, -1 none, else frame + 1 */
    static int     memoFrames;
    int            start;

    if (memoFrames != Seq_FrameCount()) {       /* another registry was loaded */
        memoFrames = Seq_FrameCount();
        for (start = 0; start < SCENE_STATE_MEMO; start++)
            memo[start] = 0;
    }
    if (state >= 0 && state < SCENE_STATE_MEMO && memo[state] != 0)
        return memo[state] > 0 ? memo[state] - 1 : -1;
    if (!Anim_StartFrameForState(state, &start))
        start = -1;
    if (state >= 0 && state < SCENE_STATE_MEMO && start < 32767)
        memo[state] = (int16_t)(start >= 0 ? start + 1 : -1);
    return start;
}

static int scene_seq_frame(int frameIndex, SeqFrame *out, void *user)
{
    (void)user;
    return Seq_FrameAt(frameIndex, out);
}

/* The cached sheet a .SEQ frame draws from, or NULL. */
static const Sprite *scene_sheet(const SeqFrame *fr)
{
    const Sprite *s;
    char          path[128];

    if (Sprite_Cached(fr->sfdNameIndex, &s))
        return s;
    if (Seq_SfdPath(fr, path, sizeof path) != SEQ_OK)
        return NULL;
    return Sprite_Acquire(fr->sfdNameIndex, path);
}

/* The sheet cache key of an .SFD base name, or -1. Tool path only: it scans names. */
static int scene_sheet_key(const char *name)
{
    SeqFrame f;
    int      i;

    for (i = 0; i < Seq_SfdCount(); i++) {
        f.sfdNameIndex = i;
        if (scene_stricmp(Seq_SfdName(&f), name))
            return i;
    }
    return -1;
}

static int scene_resolve_sfd(const char *type, const Sprite **outSprite,
                             SpriteFrame *outFrame, SeqFrame *outSeq)
{
    SeqFrame      fr;
    int           state;
    const Sprite *sp;

    if (type == NULL || outSprite == NULL || outFrame == NULL || outSeq == NULL)
        return 0;
    state = Seq_StateFromName(type);
    if (state < 0)
        return 0;
    if (!Seq_FrameForState(state, &fr))
        return 0;
    /* Animate over time when a clock is set: the state's SFD sheet is fixed by
     * the start frame; only the frame index advances (Anim_FrameAt). */
    if (scene_anim_elapsed >= 0.0f) {
        int af, start = scene_start_frame(state);
        if (start >= 0 && Anim_FrameAtFrom(start, scene_anim_elapsed, scene_seq_frame,
                                           NULL, Seq_FrameCount(), NULL, &af) && af >= 0)
            fr.sfdFrameIndex = af;
    }
    sp = scene_sheet(&fr);
    if (sp == NULL || !Sprite_GetFrame(sp, fr.sfdFrameIndex, outFrame))
        return 0;
    *outSprite = sp;
    *outSeq = fr;
    return 1;
}

/* Log one resolved sprite: "sprite: <type> -> <sfd> frame <n> (<w>x<h> @<ox>,<oy>)". */
static void scene_log_sprite(const char *type, const SeqFrame *fr, const SpriteFrame *sf)
{
    char msg[256];
    int  p = 0;

    p = scene_put_str(msg, p, "sprite: ");
    p = scene_put_str(msg, p, type);
    p = scene_put_str(msg, p, " -> ");
    p = scene_put_str(msg, p, Seq_SfdName(fr));
    p = scene_put_str(msg, p, " frame ");
    p = scene_put_int(msg, p, fr->sfdFrameIndex);
    p = scene_put_str(msg, p, " (");
    p = scene_put_int(msg, p, sf->width);
    p = scene_put_str(msg, p, "x");
    p = scene_put_int(msg, p, sf->height);
    p = scene_put_str(msg, p, " @");
    p = scene_put_int(msg, p, sf->originX);
    p = scene_put_str(msg, p, ",");
    p = scene_put_int(msg, p, sf->originY);
    p = scene_put_str(msg, p, ")");
    msg[p] = '\0';
    PAL_Log(msg);
}

/*
 * Sprite world scale — UNPINNED PORT CONVENTION (the RE record does not pin it).
 *
 * The original's SetupRenderSprite 0x4909f0 derives the billboard world size from
 * the render object, but the size->world-units convention is not pinned in
 * renderer.md §11 / actor-defs.md (sprite/README.md lists it as a port decision).
 * We keep the 1-world-unit-per-`.SFD`-pixel baseline (quad height == frame pixel
 * height), i.e. NO multiplier. Measured against the paired reference frame at the
 * pinned spawn camera (research/reference/frames/paired_company_t120s.png), the
 * central office-chair prop projects to the reference's apparent width within ~5%
 * at this scale, so no global multiplier is warranted. The two potted-plant props
 * render ~1.3x wider than the reference, but that is NOT a uniform-scale error:
 * the within-frame plant/chair width ratio is 1.21 in the reference vs 1.63 here,
 * so no single multiplier matches both, and the per-sprite world size is not pinned
 * by the RE record. It is left as a disclosed per-sprite gap, not tuned to the
 * frame. renderdiff cannot adjudicate sprite scale here: its S_grad/S_density are
 * dominated by the 4:3-vs-16:10 aspect squash and world-content gaps, not by the
 * 3 in-frustum props (see research/reference/PAIRED_CAPTURE.md §5).
 */
#define SCENE_SPRITE_UNITS_PER_PIXEL 1.0f

/*
 * scene_sprites_verbose — diagnostic gate for the per-actor sprite census.
 * Reads TNP_SPRITES_VERBOSE once (the trace lane's getenv enablement pattern).
 * When set, scene_draw_sprites logs one line per def_sprite actor with its
 * resolve/frustum/draw classification. Off by default: a normal render is silent.
 */
static int scene_sprites_verbose(void)
{
    static int checked = 0;
    static int val = 0;
    if (!checked) {
        const char *e;
        checked = 1;
        e = getenv("TNP_SPRITES_VERBOSE");
        val = (e != NULL && *e != '\0') ? 1 : 0;
    }
    return val;
}

/* Classification of one def_sprite billboard at the current view (diagnostic). */
enum {
    SPR_DIAG_UNRESOLVED = 0,  /* type did not resolve to a .SFD frame          */
    SPR_DIAG_BEHIND,          /* every corner behind the near plane            */
    SPR_DIAG_OFFSCREEN,       /* projected bbox entirely outside the viewport  */
    SPR_DIAG_DEGENERATE,      /* on-screen but < 1px in width or height        */
    SPR_DIAG_INFRUSTUM        /* projects on-screen at >= 1px                  */
};

/*
 * Classify one billboard exactly the way Sprite_DrawQuad will treat it: the same
 * camera-facing corner build (axRight=view->right, axUp=view->up, half-extents
 * 0.5*size*aspect / 0.5*size) and the same corrected projection (project.c /
 * projection.md §1: fx=width/vpFov, fy=fx*aspect, centre-0.5, true 1/w). Returns
 * the classification and fills outW/outH with the projected pixel extent and
 * outDepth with the mean front-corner view depth. Diagnostic only.
 */
static int scene_diag_classify(const Ren_View *v, const SpriteFrame *sf,
                               Ren_Vec3 pos, float size,
                               int *outW, int *outH, float *outDepth)
{
    const float aspect = (float) sf->width / (float) sf->height;
    const float hw = 0.5f * aspect * size;
    const float hh = 0.5f * size;
    const float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
    const float fx = (float) v->width / vp;
    const float fy = fx * v->aspect;
    const float cx = v->centreX - 0.5f;
    const float cy = v->centreY - 0.5f;
    const float ss[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
    const float tt[4] = {  1.0f, 1.0f, -1.0f, -1.0f };
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    float depthsum = 0.0f;
    int   front = 0;
    int   i;

    for (i = 0; i < 4; i++) {
        Ren_Vec3 p = Ren_V3Add(pos, Ren_V3Scale(v->right, ss[i] * hw));
        Ren_Vec3 d;
        float wgt, r;
        p = Ren_V3Add(p, Ren_V3Scale(v->up, tt[i] * hh));
        d = Ren_V3Sub(p, v->origin);
        wgt = Ren_V3Dot(d, v->forward);
        if (wgt > 0.001f) {
            r = 1.0f / wgt;
            {
                float sx = cx + fx * (Ren_V3Dot(d, v->right) * r);
                float sy = cy - fy * (Ren_V3Dot(d, v->up) * r);
                if (sx < minx) minx = sx;
                if (sx > maxx) maxx = sx;
                if (sy < miny) miny = sy;
                if (sy > maxy) maxy = sy;
            }
            depthsum += wgt;
            front++;
        }
    }
    if (outDepth) *outDepth = (front > 0) ? (depthsum / (float) front) : 0.0f;
    if (front == 0) {
        if (outW) *outW = 0;
        if (outH) *outH = 0;
        return SPR_DIAG_BEHIND;
    }
    if (outW) *outW = (int) (maxx - minx);
    if (outH) *outH = (int) (maxy - miny);
    if (maxx < 0.0f || minx > (float) v->width ||
        maxy < 0.0f || miny > (float) v->height)
        return SPR_DIAG_OFFSCREEN;
    if ((maxx - minx) < 1.0f || (maxy - miny) < 1.0f)
        return SPR_DIAG_DEGENERATE;
    return SPR_DIAG_INFRUSTUM;
}

/* Log one diagnostic line for a def_sprite actor. */
static void scene_log_diag(uint32_t idx, const char *type, int status,
                           int pw, int ph, float depth, int wrote)
{
    static const char *names[5] = {
        "UNRESOLVED", "BEHIND", "OFFSCREEN", "DEGENERATE", "INFRUSTUM"
    };
    char msg[224];
    int  p = 0;

    p = scene_put_str(msg, p, "sprdiag: idx=");
    p = scene_put_uint(msg, p, idx);
    p = scene_put_str(msg, p, " type=");
    p = scene_put_str(msg, p, (type && *type) ? type : "(none)");
    p = scene_put_str(msg, p, " ");
    p = scene_put_str(msg, p, names[status]);
    p = scene_put_str(msg, p, " proj=");
    p = scene_put_int(msg, p, pw);
    p = scene_put_str(msg, p, "x");
    p = scene_put_int(msg, p, ph);
    p = scene_put_str(msg, p, "px depth=");
    p = scene_put_int(msg, p, (int) depth);
    p = scene_put_str(msg, p, " wrote=");
    p = scene_put_int(msg, p, wrote);
    msg[p] = '\0';
    PAL_Log(msg);
}

/* ------------------------------------------------------------------ */
/* What sprites need from the world: depth and floor light             */
/* ------------------------------------------------------------------ */

/*
 * Depth for the sprite passes. Retail's world spans write a Z buffer as they draw (0x490160 /
 * 0x499780). What the sprites test against is the NEAREST depth of all opaque faces at a
 * pixel, whatever order the faces come in, evaluated by the expression in scene_depth_span.
 * Only the pixels under sprites are ever wanted, so scene_render just keeps the outlines, and
 * scene_depth_need fills blocks of 32 x 16 pixels when a sprite asks for them.
 *
 * Outlines that cannot matter are not kept: the world pass records how far away its finished
 * pixels are at most (ProjFar), and what lies behind that everywhere under its own rectangle
 * is neither visible nor the nearest thing at any pixel. The bound per 32-pixel run is
 * gathered per block for that test; a block's value may lag (0 = says nothing) and is brought
 * up to date when it fails to reject.
 */
#define SCENE_ZTILE PROJ_FAR_TILE
#define SCENE_ZROWS 16
typedef struct { float x, y, w; } SceneOutVert;
typedef struct {
    int   first, n;                      /* vertices in g_depth->vert              */
    float near;                          /* largest 1/w                           */
    int   x0, x1, y0, y1;                /* pixels it can cover, x one to spare   */
} SceneOutline;
typedef struct SceneDepth {
    uint16_t     *z;                     /* w * h; valid where `filled` says so   */
    uint8_t      *filled;                /* per block: SCENE_Z_*                  */
    float        *block;                 /* per block: ProjFar bound, 0 = unknown */
    float        *nearest;               /* per block: its largest 1/w, 0 = unknown */
    ProjFar       far;                   /* its arrays follow in the same memory  */
    void         *mem;
    size_t        cap;                   /* bytes of mem */
    int           w, h, tiles, blocks;   /* blocks = rows of blocks */
    int           ready;                 /* outlines complete for this frame      */
    SceneOutline *line;
    SceneOutVert *vert;
    int           lines, verts, lineCap, vertCap;
} SceneDepth;
/* Two, because one picture's sprites may still be drawn during the next one's world. */
static SceneDepth  g_depths[2];
static SceneDepth *g_depth = &g_depths[0];

/* What a block of z holds: nothing; only what was drawn into it since the world pass, on
 * 0xffff; that and the world. The second kind serves whatever lies in front of all the world
 * there, which most sprites in the open do, and saves scanning all the outlines. */
enum { SCENE_Z_NONE, SCENE_Z_FRONT, SCENE_Z_WORLD };

static void scene_depth_free(void)
{
    int i;

    for (i = 0; i < 2; i++) {
        PAL_Mem_Free(g_depths[i].mem);
        PAL_Mem_Free(g_depths[i].line);
        PAL_Mem_Free(g_depths[i].vert);
    }
    memset(g_depths, 0, sizeof g_depths);
}

/* Start a w x h frame. Without memory sprites draw untested. */
static int scene_depth_clear(int w, int h)
{
    const size_t tiles = (size_t) (w + SCENE_ZTILE - 1) / SCENE_ZTILE;
    const size_t blocks = (size_t) (h + SCENE_ZROWS - 1) / SCENE_ZROWS;
    const size_t px = (size_t) w * (size_t) h, nt = tiles * (size_t) h, nb = tiles * blocks;
    const size_t need = (3u * nt + 2u * nb) * sizeof (float) + px * sizeof (uint16_t) + nt + nb;
    size_t       i;
    float       *f;

    g_depth->ready = 0;
    g_depth->lines = g_depth->verts = 0;
    if (need > g_depth->cap) {
        PAL_Mem_Free(g_depth->mem);
        g_depth->cap = 0;
        g_depth->mem = PAL_Mem_Alloc(need);
        if (g_depth->mem == NULL)
            return 0;
        g_depth->cap = need;
    }
    f = (float *) g_depth->mem;
    g_depth->far.least = f;
    g_depth->far.tile  = f + nt;
    g_depth->far.most  = f + 2u * nt;
    g_depth->block     = f + 3u * nt;
    g_depth->nearest   = f + 3u * nt + nb;
    g_depth->z         = (uint16_t *) (f + 3u * nt + 2u * nb);
    g_depth->far.open  = (uint8_t *) (g_depth->z + px);
    g_depth->filled    = g_depth->far.open + nt;
    g_depth->far.tiles = g_depth->tiles = (int) tiles;
    g_depth->blocks = (int) blocks;
    g_depth->w = w;
    g_depth->h = h;
    g_depth->far.all = 1.0e30f;
    for (i = 0; i < nt; i++)
        g_depth->far.least[i] = 1.0e30f;
    memset(g_depth->far.tile, 0, (2u * nt + 2u * nb) * sizeof (float));
    memset(g_depth->far.open, SCENE_ZTILE, nt);
    for (i = 1; i <= (size_t) h && w % SCENE_ZTILE != 0; i++)
        g_depth->far.open[i * tiles - 1u] = (uint8_t) (w % SCENE_ZTILE);
    memset(g_depth->filled, 0, nb);
#ifdef SCENE_CHECK_DEPTH
    memset(g_depth->z, 0, px * sizeof (uint16_t));       /* unasked for = hides every sprite */
#endif
    g_depth->ready = 1;
    return 1;
}

/* ceil() of a coordinate Proj_FaceShape made: it lies in the frame, or on a crossing between
 * two that do. */
static inline int scene_ceil(float x)
{
    int i = (int) x;

    return (float) i < x ? i + 1 : i;
}

/* Is everything the world pass finished in pixels x0..x1, y0..y1 nearer than 1/w = near, and
 * are all those pixels finished? The margin covers both rasterisers' rounding of 1/w. */
static int scene_rect_nearer(SceneDepth *gd, int x0, int x1, int y0, int y1, float near)
{
    const float r = near * 1.00003f;
    const int   tiles = gd->tiles;
    int         b, t, y;

    for (b = y0 / SCENE_ZROWS; b <= y1 / SCENE_ZROWS; b++) {
        const int top = b * SCENE_ZROWS;
        const int from = top > y0 ? top : y0;
        const int end = top + SCENE_ZROWS - 1 < y1 ? top + SCENE_ZROWS - 1 : y1;
        const int bottom = top + SCENE_ZROWS < gd->h ? top + SCENE_ZROWS : gd->h;

        for (t = x0 / SCENE_ZTILE; t <= x1 / SCENE_ZTILE; t++) {
            const float *tile = gd->far.tile + t;
            float       *block = &gd->block[b * tiles + t], least;

            if (r < *block)
                continue;
            for (y = from; y <= end; y++)
                if (!(r < tile[y * tiles]))
                    return 0;
            for (least = 1.0e30f, y = top; y < bottom; y++)
                if (tile[y * tiles] < least)
                    least = tile[y * tiles];
            *block = least;
        }
    }
    return 1;
}

/* Keep a projected outline, unless nothing of it can be seen or be the nearest: 0 then. */
static int scene_depth_face(const Ren_ScreenVert *v, int n)
{
    float         xmin = v[0].x, xmax = v[0].x, ymin = v[0].y, ymax = v[0].y, near = v[0].w;
    SceneOutline *o;
    int           i, x0, x1, y0, y1;

    for (i = 1; i < n; i++) {
        if (v[i].x < xmin) xmin = v[i].x;
        if (v[i].x > xmax) xmax = v[i].x;
        if (v[i].y < ymin) ymin = v[i].y;
        if (v[i].y > ymax) ymax = v[i].y;
        if (v[i].w > near) near = v[i].w;
    }
    x0 = xmin > 1.0f ? (int) (xmin - 1.0f) : 0;
    x1 = xmax < (float) (g_depth->w - 2) ? (int) xmax + 1 : g_depth->w - 1;
    y0 = ymin > 0.0f ? scene_ceil(ymin) : 0;
    y1 = ymax < (float) g_depth->h ? scene_ceil(ymax) - 1 : g_depth->h - 1;
    if (y0 > y1 || scene_rect_nearer(g_depth, x0, x1, y0, y1, near))
        return 0;
    if (g_depth->lines == g_depth->lineCap) {
        const int     cap = g_depth->lineCap * 2 + 256;
        SceneOutline *more = (SceneOutline *) PAL_Mem_Realloc(g_depth->line,
                                                              (size_t) cap * sizeof *more);
        if (more == NULL) {
            g_depth->ready = 0;
            return 1;
        }
        g_depth->line = more;
        g_depth->lineCap = cap;
    }
    if (g_depth->verts + n > g_depth->vertCap) {
        const int     cap = g_depth->vertCap * 2 + 1024;
        SceneOutVert *more = (SceneOutVert *) PAL_Mem_Realloc(g_depth->vert,
                                                              (size_t) cap * sizeof *more);
        if (more == NULL) {
            g_depth->ready = 0;
            return 1;
        }
        g_depth->vert = more;
        g_depth->vertCap = cap;
    }
    o = &g_depth->line[g_depth->lines++];
    o->first = g_depth->verts;
    o->n = n;
    o->near = near;
    o->x0 = x0; o->x1 = x1; o->y0 = y0; o->y1 = y1;
    for (i = 0; i < n; i++) {
        SceneOutVert *d = &g_depth->vert[g_depth->verts++];

        d->x = v[i].x; d->y = v[i].y; d->w = v[i].w;
    }
    return 1;
}

/* Sprite_Z16, spelled out for the pixel loop: retail's scale and offset, then the clamp. */
#define SCENE_ZSCALE REN_Z_SCALE
static inline float scene_zf(float invDepth)
{
    return (invDepth * SCENE_ZSCALE - REN_Z_OFFSET) * (1.0f / 65536.0f);
}
static inline uint16_t scene_z16(float invDepth)
{
    const float z = scene_zf(invDepth);

    if (!(z > 0.0f))
        return 0xFFFFu;
    return z < 65535.0f ? (uint16_t) (65535 - (int) z) : 0;
}

/* Pixels start..stop (at most 32) of row z, 1/w = zl at xl and `step` per pixel.
 * The depth of a pixel is defined by the float expression DEPTH_AT. Along a row it only
 * rises or only falls, so equal depths at both ends of a stretch hold for all of it; and
 * elsewhere it is stepped in 16.16, falling back to the expression whenever the stepped
 * value comes within `slack` of a whole number, i.e. whenever rounding could decide.
 * Slack: a handful of float roundings (6e-8 each, relative to a depth of `top`), the
 * subpixel rounding of x - xl, and half a unit of 2^-16 per step over at most 32 steps. */
#define DEPTH_AT(x)   scene_z16(zl + ((float) (x) - xl) * step)
#define STEP_SURE(q)  (((q) & 0xffffu) - eps < 0x10000u - 2u * eps)
#define STEP_DEPTH(q) (65535u - ((q) >> 16))
static void scene_depth_span(uint16_t *z, int start, int stop, float xl, float zl, float step,
                             float far)
{
    const float    w0 = zl + ((float) start - xl) * step, w1 = zl + ((float) stop - xl) * step;
    const float    z0 = scene_zf(w0), z1 = scene_zf(w1);
    uint16_t      *p = z + start;
    int            x;

    /* The world pass drew nearer things all over it: see scene_rect_nearer. */
    if ((w0 > w1 ? w0 : w1) * 1.00003f < far)
        return;
    if (z0 > 1.0f && z1 > 1.0f && z0 < 65000.0f && z1 < 65000.0f) {
        const float slope = step * (SCENE_ZSCALE / 65536.0f);          /* depths per pixel */
        const float slack = 0.001f + 2.0e-6f * ((z0 > z1 ? z0 : z1) + 1.0f) + 1.0e-4f * fabsf(slope);

        if ((int) z0 == (int) z1) {
            const unsigned d = 65535u - (unsigned) (int) z0;

            for (x = start; x <= stop; x++, p++)
                if (d < *p)
                    *p = (uint16_t) d;
            return;
        }
        if (slack < 0.2f && fabsf(slope) < 1000.0f) {
            const uint32_t dq = (uint32_t) (int32_t) (slope * 65536.0f);
            const uint32_t eps = (uint32_t) (slack * 65536.0f);
            uint32_t       q = (uint32_t) (z0 * 65536.0f);              /* below 65000: fits */

            for (x = start; x <= stop; x++, p++, q += dq) {
                const unsigned d = STEP_SURE(q) ? STEP_DEPTH(q) : DEPTH_AT(x);

                if (d < *p)
                    *p = (uint16_t) d;
            }
            return;
        }
    }
    for (x = start; x <= stop; x++, p++) {
        const uint16_t d = DEPTH_AT(x);

        if (d < *p)
            *p = d;
    }
}

/* An edge of an outline as the rows it crosses need it. */
typedef struct { float x, y, w, dx, dy, dw; } SceneEdge;

static inline float scene_edge_x(const SceneEdge *e, int y)
{
    return e->x + ((float) y - e->y) / e->dy * e->dx;
}

/* Nearest-depth fill of one outline inside x0..x1, y0..y1; 1/w is linear across the screen.
 * Pixels sit at integer coordinates, as in project.c. */
static void scene_depth_fill(SceneDepth *gd, const SceneOutline *o, int x0, int x1, int y0, int y1)
{
    const SceneOutVert *v = &gd->vert[o->first];
    const int           n = o->n;
    int                 row[PROJ_MAX_SCREEN_VERTS + 1], i, y;

    if (y0 < o->y0) y0 = o->y0;
    if (y1 > o->y1) y1 = o->y1;
    /* An edge crosses the rows whose y lies in [upper end, lower end). */
    for (i = 0; i < n; i++)
        row[i] = scene_ceil(v[i].y);
    row[n] = row[0];
    for (y = y0; y <= y1; y++) {
        SceneEdge edge[PROJ_MAX_SCREEN_VERTS];
        int       live = 0, until = y1, left = 1, right = 1;

        /* The edges of this row, and how far down they are the same ones. */
        for (i = 0; i < n; i++) {
            const int first = row[i] < row[i + 1] ? row[i] : row[i + 1];
            const int past = row[i] < row[i + 1] ? row[i + 1] : row[i];

            if (y < first) {
                if (first <= until && first < past)
                    until = first - 1;
            } else if (y < past) {
                const SceneOutVert *a = &v[i], *b = &v[i + 1 < n ? i + 1 : 0];
                SceneEdge          *e = &edge[live++];

                e->x = a->x; e->dx = b->x - a->x;
                e->y = a->y; e->dy = b->y - a->y;
                e->w = a->w; e->dw = b->w - a->w;
                if (past <= until)
                    until = past - 1;
            }
        }
        /* All of them to one side of the columns at both ends: then in between as well, since
         * every step of the arithmetic only rises or only falls with y. */
        for (i = 0; i < live && (left || right); i++) {
            const float a = scene_edge_x(&edge[i], y), b = scene_edge_x(&edge[i], until);

            left = left && a <= (float) x0 && b <= (float) x0;
            right = right && a > (float) x1 && b > (float) x1;
        }
        if (live < 2 || left || right) {
            y = until;
            continue;
        }
        for (; y <= until; y++) {
            const float *far = gd->far.tile + (size_t) y * (size_t) gd->tiles;
            uint16_t    *z = gd->z + (size_t) y * (size_t) gd->w;
            float        xl = 0.0f, xr = 0.0f, zl = 0.0f, zr = 0.0f, step;
            int          x, end;

            for (i = 0; i < live; i++) {
                const SceneEdge *e = &edge[i];
                const float      t = ((float) y - e->y) / e->dy;
                const float      cx = e->x + t * e->dx, cz = e->w + t * e->dw;

                if (i == 0 || cx < xl) { xl = cx; zl = cz; }
                if (i == 0 || cx > xr) { xr = cx; zr = cz; }
            }
            if (!(xr > xl))
                continue;
            x   = scene_ceil(xl);
            end = scene_ceil(xr) - 1;
            if (x < x0) x = x0;
            if (end > x1) end = x1;
            if (x > end)
                continue;
            step = (zr - zl) / (xr - xl);
            for (i = x / SCENE_ZTILE; x <= end; i++) {
                const int stop = (i + 1) * SCENE_ZTILE - 1;

                scene_depth_span(z, x, stop < end ? stop : end, xl, zl, step, far[i]);
                x = stop + 1;
            }
        }
        y = until;
    }
}

/* Merge the depth of the world into a stretch of blocks. */
static void scene_depth_world(SceneDepth *gd, int left, int right, int top, int bottom)
{
    int i;

    for (i = 0; i < gd->lines; i++) {
        const SceneOutline *o = &gd->line[i];

        /* By now more is known to be in front of some of them than when they were kept. */
        if (o->y0 <= bottom && o->y1 >= top && o->x0 <= right && o->x1 >= left &&
            !scene_rect_nearer(gd, o->x0 > left ? o->x0 : left, o->x1 < right ? o->x1 : right,
                               o->y0 > top ? o->y0 : top, o->y1 < bottom ? o->y1 : bottom,
                               o->near))
            scene_depth_fill(gd, o, left, right, top, bottom);
    }
}

/* A face as scene_depth_ready sees it: its outline, and 1/w over the frame, which at pixel
 * (x, y) is x * r[0] + y * r[1] + r[2]. */
typedef struct {
    const Ren_ScreenVert *v;
    int                   n;
    float                 r[3];
} SceneSlope;

/* The columns the outline reaches in rows top..bottom, two to spare each way. 0 = none. */
static int scene_slope_columns(const SceneSlope *s, int top, int bottom, int *x0, int *x1)
{
    const float lo = (float) top - 1.0f, hi = (float) bottom + 1.0f;
    float       a = 1.0e9f, b = -1.0e9f;
    int         i, k;

    for (i = 0; i < s->n; i++) {
        const Ren_ScreenVert *p = &s->v[i], *q = &s->v[i + 1 < s->n ? i + 1 : 0];
        float                 x[2] = { p->x, q->x };

        if ((p->y < lo && q->y < lo) || (p->y > hi && q->y > hi))
            continue;
        for (k = 0; k < 2; k++) {
            const float y = k ? q->y : p->y, to = y < lo ? lo : hi;

            if (y < lo || y > hi)                   /* that end is outside: cut there */
                x[k] = p->x + (q->x - p->x) * ((to - p->y) / (q->y - p->y));
            if (x[k] < a) a = x[k];
            if (x[k] > b) b = x[k];
        }
    }
    if (a > b)
        return 0;
    if ((int) a - 2 > *x0) *x0 = (int) a - 2;
    if ((int) b + 2 < *x1) *x1 = (int) b + 2;
    return *x0 <= *x1;
}

/* The smallest 1/w in a block. */
static float scene_slope_least(const SceneSlope *s, int left, int right, int top, int bottom)
{
    return s->r[2] + s->r[0] * (float) (s->r[0] < 0.0f ? right : left) +
           s->r[1] * (float) (s->r[1] < 0.0f ? bottom : top);
}

/* The largest 1/w the world pass drew in a block. */
static float scene_block_nearest(SceneDepth *gd, int b, int t)
{
    float *most = &gd->nearest[b * gd->tiles + t];
    int    y;

    if (*most == 0.0f)
        for (y = b * SCENE_ZROWS; y < (b + 1) * SCENE_ZROWS && y < gd->h; y++)
            if (gd->far.most[y * gd->tiles + t] > *most)
                *most = gd->far.most[y * gd->tiles + t];
    return *most;
}

/* Make the depth of a rectangle valid for something whose 1/w lies between `least` and `near`
 * there, or on a plane; 0 when the world alone hides everything as far away as `near`: most
 * sprites in view stand behind a floor or a wall. What has been drawn into a block since the
 * world pass stays. */
static int scene_depth_ready(SceneDepth *gd, int x0, int y0, int x1, int y1, float near,
                             float least, const SceneSlope *slope)
{
    int b, t, y;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= gd->w) x1 = gd->w - 1;
    if (y1 >= gd->h) y1 = gd->h - 1;
    if (x0 > x1 || y0 > y1 || scene_rect_nearer(gd, x0, x1, y0, y1, near))
        return 0;
    for (b = y0 / SCENE_ZROWS; b <= y1 / SCENE_ZROWS; b++) {
        uint8_t  *filled = &gd->filled[b * gd->tiles];
        const int top = b * SCENE_ZROWS;
        const int bottom = top + SCENE_ZROWS <= gd->h ? top + SCENE_ZROWS - 1 : gd->h - 1;
        int       left = -1, right = -1, from0 = x0, to1 = x1;

        if (slope != NULL && !scene_slope_columns(slope, top, bottom, &from0, &to1))
            continue;
        for (t = from0 / SCENE_ZTILE; t <= to1 / SCENE_ZTILE; t++) {
            const int from = t * SCENE_ZTILE;
            const int to = from + SCENE_ZTILE <= gd->w ? from + SCENE_ZTILE - 1 : gd->w - 1;
            float     lowest = least;

            if (filled[t] == SCENE_Z_WORLD)
                continue;
            if (slope != NULL) {
                const float here = scene_slope_least(slope, from, to, top, bottom);
                if (here > lowest)
                    lowest = here;
            }
            if (filled[t] == SCENE_Z_NONE)
                for (y = top; y <= bottom; y++)
                    memset(gd->z + (size_t) y * (size_t) gd->w + from, 0xff,
                           (size_t) (to - from + 1) * sizeof *gd->z);
            /* the margin covers both rasterisers' rounding of 1/w */
            if (lowest > scene_block_nearest(gd, b, t) * 1.00003f) {
                filled[t] = SCENE_Z_FRONT;
                continue;
            }
            filled[t] = SCENE_Z_WORLD;
            if (left < 0 || right != from - 1) {
                if (left >= 0)
                    scene_depth_world(gd, left, right, top, bottom);
                left = from;
            }
            right = to;
        }
        if (left >= 0)
            scene_depth_world(gd, left, right, top, bottom);
    }
    return 1;
}

/* Ren_DrawState.zNeed */
static int scene_depth_need(Ren_DrawState *ds, int x0, int y0, int x1, int y1, float near,
                            float least)
{
    return scene_depth_ready((SceneDepth *) ds->zUser, x0, y0, x1, y1, near, least, NULL);
}

/* Ren_DrawState.zNeed for those who only want its answer. */
static int scene_depth_ask(Ren_DrawState *ds, int x0, int y0, int x1, int y1, float near,
                           float least)
{
    (void) ds;
    (void) least;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= g_depth->w) x1 = g_depth->w - 1;
    if (y1 >= g_depth->h) y1 = g_depth->h - 1;
    return x0 <= x1 && y0 <= y1 && !scene_rect_nearer(g_depth, x0, x1, y0, y1, near);
}

/* What a face wants from the depth under its projected outline. */
typedef struct {
    int   x0, y0, x1, y1, sloped;
    float near, least, r[3];              /* r as in SceneSlope, when `sloped` */
} SceneUnder;

/* 0 = it is hidden everywhere. */
static int scene_depth_under(const Ren_View *v, const MapFace *face, const Ren_ScreenVert *sv,
                             int n, SceneUnder *u)
{
    float xmin = sv[0].x, xmax = sv[0].x, ymin = sv[0].y, ymax = sv[0].y, near = sv[0].w;
    float least = sv[0].w, off;
    int   i;

    for (i = 1; i < n; i++) {
        if (sv[i].x < xmin) xmin = sv[i].x;
        if (sv[i].x > xmax) xmax = sv[i].x;
        if (sv[i].y < ymin) ymin = sv[i].y;
        if (sv[i].y > ymax) ymax = sv[i].y;
        if (sv[i].w > near) near = sv[i].w;
        if (sv[i].w < least) least = sv[i].w;
    }
    u->x0 = (int) xmin - 1;
    u->y0 = (int) ymin - 1;
    u->x1 = (int) xmax + 1;
    u->y1 = (int) ymax + 1;
    u->near = near * 1.001f;    /* in the plane of what is behind it = in front, see blend_depth */
    u->least = least * 0.999f;
    u->sloped = 0;
    /* The plane seen from the eye: 1/w = n . (forward + right * (x - cx) / fx + up *
     * (cy - y) / fy) / off, off being its distance. Close to edge-on that says little. */
    if (face->plane != NULL) {
        const Ren_Vec3 p = Ren_V3(face->plane->normal[0], face->plane->normal[1],
                                  face->plane->normal[2]);
        const float    fx = (float) v->width / (v->vpFov > 0.0f ? v->vpFov : 1.5f);

        off = face->plane->dist - Ren_V3Dot(p, v->origin);
        if (fabsf(off) > 1.0f) {
            u->r[0] = Ren_V3Dot(p, v->right) / (fx * off);
            u->r[1] = -Ren_V3Dot(p, v->up) / (fx * v->aspect * off);
            u->r[2] = Ren_V3Dot(p, v->forward) / off - u->r[0] * (v->centreX - 0.5f) -
                      u->r[1] * (v->centreY - 0.5f);
            u->r[2] -= 2.0e-5f * near;              /* rounding */
            u->sloped = 1;
        }
    }
    return !g_depth->ready || scene_depth_ask(NULL, u->x0, u->y0, u->x1, u->y1, u->near, 0.0f);
}

/*
 * Can nothing inside the box (a World_Subtree's) change the frame any more? See
 * scene_rect_nearer. The box's outline is that of its extent along the view axes, a pixel
 * wider all round.
 */
static int scene_box_hidden(const Ren_View *v, const float *box)
{
    const float fx = (float) v->width / (v->vpFov > 0.0f ? v->vpFov : 1.5f), fy = fx * v->aspect;
    const float cx = v->centreX - 0.5f, cy = v->centreY - 0.5f;
    float       h[3], w, ew, x, ex, y, ey, near, far, l, r, t, b;
    Ren_Vec3    c;
    int         k;

    c = Ren_V3Sub(Ren_V3(0.5f * (box[0] + box[3]), 0.5f * (box[1] + box[4]),
                         0.5f * (box[2] + box[5])), v->origin);
    for (k = 0; k < 3; k++)
        h[k] = 0.5f * (box[k + 3] - box[k]) + WORLD_BOX_SLACK;
    w  = Ren_V3Dot(c, v->forward);
    ew = fabsf(v->forward.x) * h[0] + fabsf(v->forward.y) * h[1] + fabsf(v->forward.z) * h[2];
    if (!(w - ew > 1.0f))
        return 0;                           /* the eye is in it, or next to it */
    near = 1.0f / (w - ew);
    far  = 1.0f / (w + ew);
    x  = Ren_V3Dot(c, v->right);
    ex = fabsf(v->right.x) * h[0] + fabsf(v->right.y) * h[1] + fabsf(v->right.z) * h[2];
    y  = Ren_V3Dot(c, v->up);
    ey = fabsf(v->up.x) * h[0] + fabsf(v->up.y) * h[1] + fabsf(v->up.z) * h[2];
    l = cx + fx * (x - ex) * (x - ex < 0.0f ? near : far) - 1.0f;
    r = cx + fx * (x + ex) * (x + ex > 0.0f ? near : far) + 1.0f;
    t = cy - fy * (y + ey) * (y + ey > 0.0f ? near : far) - 1.0f;
    b = cy - fy * (y - ey) * (y - ey < 0.0f ? near : far) + 1.0f;
    if (l >= (float) g_depth->w || t >= (float) g_depth->h || r < 0.0f || b < 0.0f)
        return 1;                           /* beside the frame altogether */
    return scene_rect_nearer(g_depth, l > 0.0f ? (int) l : 0,
                             r < (float) (g_depth->w - 1) ? (int) r + 1 : g_depth->w - 1,
                             t > 0.0f ? (int) t : 0,
                             b < (float) (g_depth->h - 1) ? (int) b + 1 : g_depth->h - 1, near);
}

/* The same for a sprite that stays within `reach` of a point. */
static int scene_sphere_hidden(const Ren_View *v, Ren_Vec3 p, float reach)
{
    float box[6];

    if (!g_depth->ready)
        return 0;
    box[0] = p.x - reach; box[1] = p.y - reach; box[2] = p.z - reach;
    box[3] = p.x + reach; box[4] = p.y + reach; box[5] = p.z + reach;
    return scene_box_hidden(v, box);
}

/* Give the sprite passes their Z buffer. */
static void scene_depth_begin(const Map *map, Ren_DrawState *ds, const Ren_View *view)
{
    (void) map;
    if (!g_depth->ready)
        return;
    ds->zbuf    = g_depth->z;
    ds->zstride = view->width;
    ds->zTest   = 1;
    ds->zWrite  = 1;
    ds->zNeed   = scene_depth_need;
    ds->zUser   = g_depth;
}

/* ------------------------------------------------------------------ */
/* What is drawn over the world, in a row                              */
/* ------------------------------------------------------------------ */

/*
 * Sprites, particles, lines and see-through faces depend on what was drawn before them, and on
 * nothing beside them: so they are only written down, in order, and then drawn band of rows by band
 * of rows, each band from the first of them to the last. With a second processor both take bands
 * until there are none left. A band is as high as two blocks of the depth buffer, because its blocks
 * are filled along the way. As with late_wait, what they are made of must not go away before they
 * are drawn: see scene_draw_now.
 */
#define SCENE_MAX_DEFERRED 256            /* blended actors and shadows; 0x4907a0 drops the rest too */
#define ROW_BYTES 65536u
#define ROW_BAND  (2 * SCENE_ZROWS)
#define ROW_GRAVES 32
#define ROW_COUNTS (ENTITY_MAX_SLOTS + SCENE_MAX_DEFERRED)
enum { ROW_SPRITE, ROW_FACE, ROW_BOX, ROW_LINE };
typedef struct {
    uint32_t bytes;                       /* this one and its shape */
    int      what, y0, y1;                /* ROW_*; the rows it can touch */
    int      count;                       /* where its pixels are counted, -1 = nowhere */
    int      only;                        /* -1, or drawn only if there are pixels counted here */
} RowItem;
typedef struct {
    RowItem        item;
    Ren_Texture    tex;
    SceneUnder     under;
    int            mode, holes, n;
    Ren_ScreenVert v[PROJ_MAX_SCREEN_VERTS];          /* n of them */
} RowFace;
typedef struct { RowItem item; SpriteQuad quad; } RowSprite;
typedef struct { RowItem item; Ren_ParticleBox box; } RowBox;
typedef struct {
    RowItem  item;
    float    x[2], y[2], r[2];            /* r = 1/depth */
    int      n, color;
    uint32_t flags;
} RowLine;
typedef struct {
    uint8_t      *mem;                    /* ROW_BYTES; NULL = everything is drawn at once */
    size_t        used;
    Ren_DrawState ds;
    Ren_Framebuffer fb;
    int           left;                   /* 1 = Scene_RowBands has given it away */
    /* An actor has a shadow only if something of it can be seen, which is known when it has been
     * drawn in every band. So what comes after `gate` (0 = there is none) is drawn in a second
     * turn, which waits until `came` says that every band had its first. */
    size_t        gate;
    atomic_int    came;
    uint8_t      *grave[ROW_GRAVES];      /* surfaces of it that are to be freed afterwards */
    int           graves;
    atomic_int    count[ROW_COUNTS];      /* pixels drawn */
} SceneRow;
static SceneRow  g_rows[2];               /* as g_depths */
static SceneRow *g_row = &g_rows[0];
static int       g_leave;                 /* Scene_LeaveRow */

static void row_draw_face(Ren_DrawState *ds, const RowFace *f)
{
    if (ds->zNeed != NULL) {
        const SceneUnder *u = &f->under;
        SceneSlope        slope;

        slope.v = f->v;
        slope.n = f->n;
        memcpy(slope.r, u->r, sizeof slope.r);
        if (!scene_depth_ready((SceneDepth *) ds->zUser, u->x0, u->y0 > ds->clipY0 ? u->y0 : ds->clipY0, u->x1,
                               u->y1 < ds->clipY1 ? u->y1 : ds->clipY1, u->near, u->least,
                               u->sloped ? &slope : NULL))
            return;
    }
    Proj_DrawFaceBlended(ds, &f->tex, f->v, f->n, f->mode, f->holes, Tex_TransTBL());
}

static void row_draw_line(Ren_DrawState *ds, const RowLine *l)
{
    const uint8_t *trans = Tex_TransTBL();
    int            i;

    for (i = 0; i <= l->n; i++) {
        const float t = (float) i / (float) l->n;
        const float px = l->x[0] + (l->x[1] - l->x[0]) * t, py = l->y[0] + (l->y[1] - l->y[0]) * t;
        const float w = l->r[0] + (l->r[1] - l->r[0]) * t;
        uint8_t    *to;

        if (!(px >= 0.0f && px < (float) ds->fb->width && py >= (float) ds->clipY0 &&
              py < (float) (ds->clipY1 + 1)))
            continue;
        if (ds->zbuf != NULL) {
            uint16_t *z = ds->zbuf + (size_t) (int) py * (size_t) ds->zstride + (int) px;

            if (ds->zNeed != NULL && !ds->zNeed(ds, (int) px, (int) py, (int) px, (int) py, w, w))
                continue;
            if (Ren_Z16(w) >= *z)
                continue;
            if ((l->flags & (SPRITE_AF_BLEND | SPRITE_AF_BLEND_REV)) == 0u)
                *z = Ren_Z16(w);
        }
        to = ds->fb->pixels + (size_t) (int) py * (size_t) ds->fb->stride + (int) px;
        if (trans != NULL && (l->flags & SPRITE_AF_BLEND) != 0u)
            *to = trans[(l->color & 0xff) << 8 | *to];
        else if (trans != NULL && (l->flags & SPRITE_AF_BLEND_REV) != 0u)
            *to = trans[*to << 8 | (l->color & 0xff)];
        else
            *to = (uint8_t) l->color;
    }
}

static void row_draw_item(Ren_DrawState *ds, const RowItem *it, atomic_int *count)
{
    int wrote;

    switch (it->what) {
    case ROW_SPRITE:
        wrote = Sprite_FillQuad(ds, &((const RowSprite *) it)->quad);
        if (it->count >= 0 && wrote > 0)
            atomic_fetch_add_explicit(&count[it->count], wrote, memory_order_relaxed);
        break;
    case ROW_FACE:
        row_draw_face(ds, (const RowFace *) it);
        break;
    case ROW_BOX:
        Ren_ParticleDrawBox(ds, &((const RowBox *) it)->box, Tex_TransTBL());
        break;
    default:
        row_draw_line(ds, (const RowLine *) it);
        break;
    }
}

static int row_height(const SceneRow *r)
{
    return PAL_Jobs_Helper() ? ROW_BAND : r->ds.clipY1 + 1;
}

static int row_bands(const SceneRow *r)
{
    return (r->ds.clipY1 + row_height(r)) / row_height(r);
}

/* How many turns row_draw_band takes. */
static int row_turns(const SceneRow *r)
{
    return row_bands(r) << (r->gate != 0u);
}

static void row_draw_band(void *ctx, int turn)
{
    SceneRow       *r = (SceneRow *) ctx;
    const int       rows = row_height(r), bands = row_bands(r), second = turn >= bands;
    const size_t    end = r->gate != 0u && !second ? r->gate : r->used;
    Ren_DrawState   ds = r->ds;
    size_t          at;

    /* The turns begin in order, so whoever is still busy before the gate does not wait here. */
    while (second && atomic_load_explicit(&r->came, memory_order_acquire) < bands) { }
    ds.clipY0 = (second ? turn - bands : turn) * rows;
    if (ds.clipY1 > ds.clipY0 + rows - 1)
        ds.clipY1 = ds.clipY0 + rows - 1;
    for (at = second ? r->gate : 0u; at < end;
         at += ((const RowItem *) (const void *) (r->mem + at))->bytes) {
        const RowItem *it = (const RowItem *) (const void *) (r->mem + at);

        if (it->y0 <= ds.clipY1 && it->y1 >= ds.clipY0 &&
            (it->only < 0 || atomic_load_explicit(&r->count[it->only], memory_order_relaxed) > 0))
            row_draw_item(&ds, it, r->count);
    }
    if (!second)
        atomic_fetch_add_explicit(&r->came, 1, memory_order_release);
}

static void row_empty(SceneRow *r)
{
    r->used = r->gate = 0u;
    atomic_store(&r->came, 0);
    while (r->graves > 0)
        PAL_Mem_Free(r->grave[--r->graves]);
}

/* The last picture's, while this one is being made. */
static SceneRow *row_before(void)
{
    return &g_rows[g_row == &g_rows[0]];
}

/* Is it still being drawn, with room to keep something for it? Waits when there is none. */
static int row_waits(void)
{
    if (row_before()->left && row_before()->graves == ROW_GRAVES)
        row_settle();
    return row_before()->left;
}

static void row_bury(uint8_t *surface)
{
    row_before()->grave[row_before()->graves++] = surface;
}

/* Draw all there is. The world has to be there first. */
static void row_draw(void)
{
    if (g_row->used == 0u || g_row->left)
        return;
    late_end();
    PAL_Jobs_Open(row_draw_band, g_row);
    PAL_Jobs_Add(row_turns(g_row));
    PAL_Jobs_Close();
    row_empty(g_row);
}

/* Wait for what was left to others. */
static void row_settle(void)
{
    int i, was;

    if (!g_rows[0].left && !g_rows[1].left)
        return;
    was = Prof_Enter(PROF_WAIT);
    PAL_Jobs_Settle();
    Prof_Leave(was);
    for (i = 0; i < 2; i++)
        if (g_rows[i].left) {
            g_rows[i].left = 0;
            row_empty(&g_rows[i]);
        }
}

void Scene_LeaveRow(int leave) { g_leave = leave && PAL_Jobs_Helper(); }

int Scene_RowBands(int *row)
{
    if (!g_leave || g_row->mem == NULL) {
        late_end();
        g_leave = 0;
        return 0;
    }
    g_leave = 0;
    g_row->left = 1;
    *row = (int) (g_row - g_rows);
    return row_turns(g_row);
}

void Scene_RowBand(int row, int band) { row_draw_band(&g_rows[row], band); }

/* The next picture: with the buffers of the last but one, if the last is still being drawn. */
static void row_turn(void)
{
    if (g_row->left) {
        const int next = g_row == &g_rows[0];

        if (g_rows[next].left)            /* since then its successor was shown */
            g_rows[next].left = 0;
        row_empty(&g_rows[next]);
        g_row = &g_rows[next];
        g_depth = &g_depths[next];
    }
}

static void row_begin(const Ren_DrawState *ds)
{
    g_over.next = s_munge_stamp;
    if (g_row->mem == NULL)
        g_row->mem = (uint8_t *) PAL_Mem_Alloc(ROW_BYTES);
    row_empty(g_row);
    g_row->ds = *ds;
    g_row->fb = *ds->fb;
    g_row->ds.fb = &g_row->fb;
    memset(g_row->count, 0, sizeof g_row->count);
}

static int g_rowOnly = -1;                /* `only` of the items to come */

/* Add one. Its shape may be shorter than its type: the end of the array in it does not count. */
static void row_add(RowItem *it, int what, size_t bytes, float y0, float y1)
{
    const float h = (float) g_row->ds.fb->height;

    it->what  = what;
    it->only  = g_rowOnly;
    it->bytes = (uint32_t) (bytes + 15u) & ~15u;
    it->y0    = y0 > 1.0f ? (y0 < h ? (int) y0 - 1 : (int) h) : 0;
    it->y1    = y1 < h ? (y1 > 0.0f ? (int) y1 + 1 : 0) : (int) h;
    if (g_row->mem == NULL) {
        late_end();
        row_draw_item(&g_row->ds, it, g_row->count);
        return;
    }
    if (g_row->used + it->bytes > ROW_BYTES)
        row_draw();
    memcpy(g_row->mem + g_row->used, it, bytes);
    g_row->used += it->bytes;
}

/* The columns an item can touch. */
static void row_columns(const RowItem *it, int *x0, int *x1)
{
    float a = 1.0e9f, b = -1.0e9f;
    int   i, n = 0;

    if (it->what == ROW_BOX) {
        *x0 = ((const RowBox *) it)->box.x[0];
        *x1 = ((const RowBox *) it)->box.x[1];
        return;
    }
    n = it->what == ROW_SPRITE ? ((const RowSprite *) it)->quad.n
        : it->what == ROW_FACE ? ((const RowFace *) it)->n : 2;
    for (i = 0; i < n; i++) {
        const float x = it->what == ROW_SPRITE ? ((const RowSprite *) it)->quad.corner[i].x
                        : it->what == ROW_FACE ? ((const RowFace *) it)->v[i].x
                                               : ((const RowLine *) it)->x[i];

        if (x < a) a = x;
        if (x > b) b = x;
    }
    *x0 = (int) a - 1;
    *x1 = (int) b + 1;
}

/*
 * What is certain, without drawing anything, about the sprite which counts in `count`? 0 = nothing of
 * it will be seen: all the world in its rectangle is nearer. 1 = something will: one of its rows has
 * a texel that is not clear, lies in front of all the world there, and is not touched by anything
 * that is drawn before; a few rows are tried. -1 = neither.
 */
static int row_foresee(int count)
{
    static uint8_t     line[4096];
    const SceneRow    *r = g_row;
    const RowSprite   *s = NULL;
    Ren_Framebuffer    fb = r->fb;
    Ren_DrawState      ds;
    float              least = 1.0e9f, near = 0.0f;
    size_t             at, own;
    int                x0, x1, i, k;

    for (own = 0; own < r->used && s == NULL;) {
        const RowItem *it = (const RowItem *) (const void *) (r->mem + own);

        if (it->what == ROW_SPRITE && it->count == count)
            s = (const RowSprite *) it;
        else
            own += it->bytes;
    }
    if (s == NULL || !g_depth->ready || fb.width > (int) sizeof line)
        return -1;
    row_columns(&s->item, &x0, &x1);
    if (x0 < 0) x0 = 0;
    if (x1 >= g_depth->w) x1 = g_depth->w - 1;
    for (i = 0; i < s->quad.n; i++) {
        const float w = s->quad.corner[i].r;

        if (w < least) least = w;
        if (w > near) near = w;
    }
    if (!scene_depth_ask(NULL, x0, s->item.y0, x1, s->item.y1, near, least))
        return 0;
    Ren_DrawStateInit(&ds, &fb);
    fb.stride = 0;                        /* every row into `line`, which nobody looks at */
    fb.pixels = line;
    for (k = 1; k <= 7 && x0 <= x1; k++) {
        const int y = s->item.y0 + (s->item.y1 - s->item.y0) * ((k * 3) % 8) / 8;
        int       sure = y >= 0 && y < g_depth->h, t;

        for (t = x0 / SCENE_ZTILE; sure && t <= x1 / SCENE_ZTILE; t++)
            sure = least > g_depth->far.most[y * g_depth->tiles + t] * 1.00003f;
        for (at = 0; sure && at < own;) {
            const RowItem *it = (const RowItem *) (const void *) (r->mem + at);

            if (it->y0 <= y && it->y1 >= y) {
                int a, b;

                row_columns(it, &a, &b);
                sure = a > x1 || b < x0;
            }
            at += it->bytes;
        }
        ds.clipY0 = ds.clipY1 = y;
        if (sure && Sprite_FillQuad(&ds, &s->quad) > 0)
            return 1;
    }
    return -1;
}

static void row_free(void)
{
    int i;

    Tex_OnChange(NULL);
    Sprite_OnDrop(NULL);
    for (i = 0; i < 2; i++)
        PAL_Mem_Free(g_rows[i].mem);
    memset(g_rows, 0, sizeof g_rows);
}

/* ------------------------------------------------------------------ */
/* See-through faces                                                   */
/* ------------------------------------------------------------------ */

/*
 * Retail puts faces with FF_TRANSLUCENT, FF_TRANSLUCENT2 or FF_COLORZERO aside while it draws
 * the world (0x48d740), and draws them in 0x493970 when all opaque faces and actors are there,
 * last first, i.e. back to front, taking turns with the blended actors. A brush does the same
 * for the first two only (0x491cf0); all its other faces go through the FF_COLORZERO drawer at
 * once, flag or not: texel 0 is a hole in any brush. Such a brush face is put aside here too
 * when its texture has holes; one that has none is drawn as an opaque face, which is the same.
 * None of them take part in the coverage buffer, so everything behind them is drawn.
 */
#define SCENE_BLEND_MASK (WORLD_FF_TRANSLUCENT | WORLD_FF_TRANSLUCENT2)
typedef struct {
    const MapFace **face;
    int             count, cap;
} SceneFaces;
static struct {
    SceneFaces world, brush;              /* to blend; retail's order: world, then brushes */
    SceneFaces cut;                       /* brush faces with holes */
} g_clear;

/* 0 = no memory. The lists are kept from frame to frame. */
static int scene_faces_add(SceneFaces *l, const MapFace *f)
{
    if (l->count == l->cap) {
        const int       cap = l->cap * 2 + 64;
        const MapFace **more = (const MapFace **) PAL_Mem_Realloc(l->face,
                                                                  (size_t) cap * sizeof *more);

        if (more == NULL)
            return 0;
        l->face = more;
        l->cap = cap;
    }
    l->face[l->count++] = f;
    return 1;
}

static void scene_clear_free(void)
{
    PAL_Mem_Free(g_clear.world.face);
    PAL_Mem_Free(g_clear.brush.face);
    PAL_Mem_Free(g_clear.cut.face);
    memset(&g_clear, 0, sizeof g_clear);
}

static int scene_liquid(const Map *map, SceneTex *slot, uint16_t textureId)
{
    if (slot->liquid < 0)
        slot->liquid = (int16_t) (Tex_LiquidFind(map->textureNames +
                                             (size_t) textureId * MAP_TEXTURENAME_LEN) + 1);
    return slot->liquid - 1;
}

/* Put a face aside if it is one to be drawn later. Without memory for that it is drawn at once,
 * as an opaque one: better than not at all. */
static int scene_clear_note(const Map *map, SceneTex *cache, const WorldFace *w)
{
    const MapFace *f = w->face;

    if (!w->brush) {
        if (!w->translucent)
            return 0;
        return scene_faces_add(&g_clear.world, f);
    }
    if (w->translucent && (f->flags & SCENE_BLEND_MASK) != 0u)
        return scene_faces_add(&g_clear.brush, f);
    if (f->textureId >= map->textureCount)
        return 0;
    scene_try_load(map, &cache[f->textureId], f->textureId);
    if (!cache[f->textureId].holes)
        return 0;
    return scene_faces_add(&g_clear.cut, f);
}

/* `texels` in 16.16, less whole turns; the picture is stretched to twice `size`, so that is one.
 * 0 for a value that cannot be a place (two shipped faces hold garbage floats). */
static float scene_warp_origin(float texels, int size)
{
    if (!(texels > -1.0e9f && texels < 1.0e9f))
        return 0.0f;
    return fmodf(texels, 2.0f * (float) size) * 65536.0f;
}

/*
 * The texels of a projected face. 2: its lit surface; `owned` is what the caller has to free,
 * if anything. 1: the raw texture, repeating. 0: neither is to be had. The vertices' texture
 * coordinates come in relative to the face's surface origin, as Proj_Face leaves them, and are
 * brought to the mip.
 *
 * PINNED: raw faces use the mip for their depth like any other, and the software renderer does
 * not add the texture's own offset, uv[0] and uv[1], to them (0x490160 leaves DAT_006b5d24 at
 * the surface origin; only the D3D path adds it), except to a sequence of LIQUID.TXT
 * (0x49982f). A warped liquid is stretched to twice its size about the world's origin
 * (decomp 124992-124999; about its own surface origin on a brush, which moves).
 */
static int scene_face_texels(const Map *map, SceneTex *cache, const MapFace *face,
                             Ren_ScreenVert *sv, int n, Ren_Texture *tex, uint8_t **owned)
{
    SceneTex   *slot = &cache[face->textureId];
    const int   liquid = scene_liquid(map, slot, face->textureId);
    LiquidImage image;
    int         mip, k;

    *owned = NULL;
    if (liquid >= 0) {
        const float seconds = scene_liquid_elapsed >= 0.0f ? scene_liquid_elapsed
                                                           : scene_anim_elapsed;

        if (!Tex_LiquidImage(liquid, seconds, &image))
            return 0;
        Ren_TextureInit(tex, image.pixels, image.width, image.height, image.width);
        tex->wrap = 1;
        if (image.sequence) {
            const uint32_t du = (uint32_t) scene_tex_offset(face->uv[0], tex->width) << 16;
            const uint32_t dv = (uint32_t) scene_tex_offset(face->uv[1], tex->height) << 16;

            for (k = 0; k < n; k++) {
                sv[k].u = (int32_t) ((uint32_t) sv[k].u + du);
                sv[k].v = (int32_t) ((uint32_t) sv[k].v + dv);
            }
        } else {
            float         at[2] = { 0.0f, 0.0f };
            const float  *t = face->texSys != NULL ? face->texSys->uv : NULL;

            if (t != NULL && (face->flags & MAP_FF_POLYOBJ) == 0u)
                for (k = 0; k < 2; k++)
                    at[k] = scene_warp_origin(face->uv[2] * t[k * 3] + face->uv[3] * t[k * 3 + 1] +
                                              face->f50 * t[k * 3 + 2],
                                              k ? image.height : image.width);
            for (k = 0; k < n; k++) {
                sv[k].u = (int32_t) (((int64_t) sv[k].u + (int64_t) at[0]) >> 1);
                sv[k].v = (int32_t) (((int64_t) sv[k].v + (int64_t) at[1]) >> 1);
            }
        }
        return 1;
    }

    /* Lit surface-cache bake when the face has a usable lightmap, otherwise the raw texture.
     * That is only wanted when there is something to bake or to draw unlit, so a finished
     * surface does not bring a purged one back. */
    if (face->lightmap != NULL) {
        uint8_t *lit = NULL;
        int      munged = 0, w = 0, h = 0;

        mip = scene_mip_now(map, face, scene_face_mip(face));
        if (scene_cached_surface(map, face, mip, &lit))
            munged = 2;
        else if (scene_mip(map, slot, face->textureId, mip, tex))
            munged = scene_try_munge(map, face, tex, mip, &lit);
        if (munged) {
            if (munged == 2) {
                scene_relight(map, slot, face, mip);
                (void) scene_cached_surface(map, face, mip, &lit);      /* it may have moved */
            }
            (void) Munge_SurfaceDims((int) face->lightWidth, (int) face->lightHeight, mip, &w, &h);
            Ren_TextureInit(tex, lit, w, h, w);
            *owned = munged == 1 ? lit : NULL;         /* 2 = the cache's */
            for (k = 0; k < n; k++) {
                sv[k].u >>= mip;
                sv[k].v >>= mip;
            }
            return 2;
        }
    }
    mip = scene_face_mip(face);
    if (!scene_mip(map, slot, face->textureId, mip, tex))
        return 0;
    tex->wrap = 1;
    for (k = 0; k < n; k++) {
        sv[k].u >>= mip;
        sv[k].v >>= mip;
    }
    return 1;
}

/* Draw one of them. FF_TRANSLUCENT together with FF_TRANSLUCENT2 flickers between the two
 * tables at random in retail; no shipped face has both, and here the first one wins. */
static int g_chip;                        /* this picture is the GPU renderer's */
static void scene_clear_draw(const Map *map, const Ren_View *view, const MapFace *face, int brush)
{
    SceneTex      *cache = g_tex_cache;           /* the world pass has seen to it */
    const uint32_t blend = face->flags & SCENE_BLEND_MASK;
    const int      mode = blend == 0u ? PROJ_CUT
                          : (blend & WORLD_FF_TRANSLUCENT) != 0u ? PROJ_OVER : PROJ_UNDER;
    RowFace        row;
    uint8_t       *owned;
    float          y0, y1;
    int            i, n, kind, was;

    if (cache == NULL || face->textureId >= map->textureCount)
        return;
    if (g_chip) {                         /* 0x48db90: real alpha */
        Gpu_Face(face, brush, blend == 0u ? 255 : (blend & WORLD_FF_TRANSLUCENT) != 0u ? 150 : 100);
        return;
    }
    n = Proj_Face(view, face, row.v, PROJ_MAX_SCREEN_VERTS);
    if (n < 3 || scene_offscreen(row.v, n) ||
        !scene_depth_under(view, face, row.v, n, &row.under))
        return;
    was = Prof_Enter(PROF_BAKE);
    kind = scene_face_texels(map, cache, face, row.v, n, &row.tex, &owned);
    (void) Prof_Enter(PROF_SPANS);
    if (kind != 0) {
        for (y0 = y1 = row.v[0].y, i = 1; i < n; i++) {
            if (row.v[i].y < y0) y0 = row.v[i].y;
            if (row.v[i].y > y1) y1 = row.v[i].y;
        }
        row.item.count = -1;
        row.mode  = mode;
        row.holes = kind == 2;
        row.n     = n;
        row_add(&row.item, ROW_FACE, offsetof(RowFace, v) + (size_t) n * sizeof row.v[0], y0, y1);
        if (owned != NULL)
            scene_draw_now();
    }
    PAL_Mem_Free(owned);
    Prof_Leave(was);
}

/* The brush faces with holes: tested and written like sprites, so in any order. */
static void scene_clear_cuts(const Map *map, const Ren_View *view)
{
    int i;

    for (i = 0; i < g_clear.cut.count; i++)
        scene_clear_draw(map, view, g_clear.cut.face[i], 1);
}

/* The others, from the back. Draws those that come before an actor whose list key is `key`
 * and stands at (x, y), or all that are left.
 *
 * PINNED, 0x493a3d-0x493a98: a face goes first when (x, y, key + 15) . normal PLUS dist is
 * positive (negative for FF_DISAGREE). Everything else in the game takes the distance off, so
 * this is a slip, but it decides what tints a blended actor and is kept. */
static int g_clearNext;
static const MapFace *scene_clear_next(const float *org, float key)
{
    const int      worlds = g_clear.world.count, i = worlds + g_clear.brush.count - 1 - g_clearNext;
    const MapFace *f;

    if (i < 0)
        return NULL;
    f = i >= worlds ? g_clear.brush.face[i - worlds] : g_clear.world.face[i];
    if (org != NULL && f->plane != NULL) {
        const float *p = f->plane->normal;
        const float  side = org[0] * p[0] + org[1] * p[1] + (key + 15.0f) * p[2] + f->plane->dist;

        if (!(((f->flags & MAP_FF_DISAGREE) != 0u ? -side : side) > 0.0f))
            return NULL;
    }
    return f;
}

static void scene_clear_until(const Map *map, const Ren_View *view, const float *org, float key)
{
    const MapFace *f;

    for (; (f = scene_clear_next(org, key)) != NULL; g_clearNext++)
        scene_clear_draw(map, view, f, g_clearNext < g_clear.brush.count);
}

/* Is (x, y) inside the face seen from above? Convex, either winding, 0.1 slack. */
static int scene_face_covers(const MapFace *f, float x, float y)
{
    int i, pos = 0, neg = 0;

    if (x < f->mins[0] - 0.1f || x > f->maxs[0] + 0.1f ||
        y < f->mins[1] - 0.1f || y > f->maxs[1] + 0.1f)
        return 0;
    for (i = 0; i < (int) f->vertexCount; i++) {
        const MapVertex *a = f->vertices[i];
        const MapVertex *b = f->vertices[(i + 1) % (int) f->vertexCount];
        float ex = b->x - a->x, ey = b->y - a->y;
        float side = ex * (y - a->y) - ey * (x - a->x);
        float slack = 0.1f * sqrtf(ex * ex + ey * ey);
        if (side > slack) pos = 1;
        if (side < -slack) neg = 1;
    }
    return !(pos && neg);
}

/*
 * The lit floor under a point and its height: 0x483ac0's drop from one unit above the
 * actor to the bottom of the map. Retail walks the BSP, whose face lists hold no
 * brushes; the face grid gives the same first upward face. 0xc101e are the face kinds
 * 0x483260 looks through.
 */
static const MapFace *scene_floor_find(const Map *map, const float at[3], float *floorZ)
{
    const MapFaceGrid       *grid = Map_FaceGrid(map);
    const MapFaceCellRecord *rec;
    const MapFace           *best = NULL;
    uint32_t                 n = 0, i, p;
    int                      cell;

    if (grid == NULL)
        return NULL;
    cell = Map_CellIndex(at[0], at[1], grid->cols, grid->rows, grid->originX, grid->originY);
    if (cell < 0)
        return NULL;
    rec = Map_CellFaces(grid, (uint32_t) cell, &n);
    for (i = 0; rec != NULL && i < n; i++) {
        const MapFace *f = rec[i].face;
        float          nz, z;

        if (f == NULL || f->plane == NULL || (f->flags & 0xc101eu) != 0u)
            continue;
        nz = f->plane->normal[2];
        if (((f->flags & MAP_FF_DISAGREE) ? -nz : nz) < 0.001f)
            continue;
        z = (f->plane->dist - f->plane->normal[0] * at[0] - f->plane->normal[1] * at[1]) / nz;
        if (z > at[2] + 1.0f || (best != NULL && z <= *floorZ) ||
            !scene_face_covers(f, at[0], at[1]))
            continue;
        for (p = 0; p < map->polyobjCount; p++)
            if (f - map->faces >= map->polyobjs[p].startFace &&
                f - map->faces < map->polyobjs[p].startFace + map->polyobjs[p].faceCount)
                break;
        if (p < map->polyobjCount)
            continue;
        best = f;
        *floorZ = z;
    }
    return best;
}

static int scene_can_be_floor(const Map *map, const MapFace *f)
{
    uint32_t p;

    if (f == NULL || f->plane == NULL || (f->flags & 0xc101eu) != 0u ||
        ((f->flags & MAP_FF_DISAGREE) ? -f->plane->normal[2] : f->plane->normal[2]) < 0.001f)
        return 0;
    for (p = 0; p < map->polyobjCount; p++)
        if (f - map->faces >= map->polyobjs[p].startFace &&
            f - map->faces < map->polyobjs[p].startFace + map->polyobjs[p].faceCount)
            return 0;
    return 1;
}

static int scene_floor_list(const Map *map, const MapFaceGrid *grid, uint32_t cell)
{
    SceneFloorCell          *c;
    const MapFaceCellRecord *rec;
    SceneFloorFace          *to;
    uint32_t                 n = 0, i;
    int                      count = 0;

    if (g_floor_cells == NULL) {
        g_floor_cells = (SceneFloorCell *) PAL_Mem_Alloc((size_t) grid->rows * grid->cols * sizeof *g_floor_cells);
        if (g_floor_cells == NULL)
            return 0;
        g_floor_cell_count = grid->rows * grid->cols;
    }
    c = &g_floor_cells[cell];
    if (c->memory != NULL)
        return 1;
    rec = Map_CellFaces(grid, cell, &n);
    for (i = 0; rec != NULL && i < n; i++)
        count += scene_can_be_floor(map, rec[i].face);
    c->memory = PAL_Mem_Alloc((size_t) count * (sizeof *to + sizeof *c->face) + 32u);
    if (c->memory == NULL)
        return 0;
    to = (SceneFloorFace *) (((uintptr_t) c->memory + 31u) & ~(uintptr_t) 31u);
    c->at = to;
    c->face = (const MapFace **) (void *) (to + count);
    for (i = 0; rec != NULL && i < n; i++) {
        const MapFace *f = rec[i].face;

        if (!scene_can_be_floor(map, f))
            continue;
        memcpy(to->mins, f->mins, sizeof to->mins);
        memcpy(to->maxs, f->maxs, sizeof to->maxs);
        memcpy(to->normal, f->plane->normal, sizeof to->normal);
        to++->dist = f->plane->dist;
        c->face[c->count++] = f;
    }
    return 1;
}

/* scene_floor_find by those lists. */
static const MapFace *scene_floor_quick(const Map *map, const float at[3], float *floorZ)
{
    const MapFaceGrid    *grid = Map_FaceGrid(map);
    const MapFace        *best = NULL;
    const SceneFloorCell *c;
    int                   cell, i;

    if (grid == NULL)
        return NULL;
    cell = Map_CellIndex(at[0], at[1], grid->cols, grid->rows, grid->originX, grid->originY);
    if (cell < 0)
        return NULL;
    if (!scene_floor_list(map, grid, (uint32_t) cell))
        return scene_floor_find(map, at, floorZ);
    c = &g_floor_cells[cell];
    for (i = 0; i < c->count; i++) {
        const SceneFloorFace *f = &c->at[i];
        float                 z;

        if (at[0] < f->mins[0] - 0.1f || at[0] > f->maxs[0] + 0.1f || at[1] < f->mins[1] - 0.1f ||
            at[1] > f->maxs[1] + 0.1f)
            continue;
        z = (f->dist - f->normal[0] * at[0] - f->normal[1] * at[1]) / f->normal[2];
        if (z > at[2] + 1.0f || (best != NULL && z <= *floorZ) || !scene_face_covers(c->face[i], at[0], at[1]))
            continue;
        best = c->face[i];
        *floorZ = z;
    }
    return best;
}

static const MapFace *scene_floor_face(const Map *map, const float at[3], float *floorZ)
{
    uint32_t    bits[3];
    SceneFloor *m;

    if (map != s_munge_map)             /* the memo is this map's */
        return scene_floor_find(map, at, floorZ);
    memcpy(bits, at, sizeof bits);
    m = g_floor_memo[(((bits[0] * 31u + bits[1]) * 31u + bits[2]) * 0x9E3779B1u) >> 23];
    if (m->known && memcmp(m->at, at, sizeof bits) != 0 && m[1].known && memcmp(m[1].at, at, sizeof bits) == 0) {
        m++;
    } else if (!m->known || memcmp(m->at, at, sizeof bits) != 0) {
        m[1] = m[0];                    /* the newer one in front */
        m->z = *floorZ;
        m->face = scene_floor_quick(map, at, &m->z);
        memcpy(m->at, at, sizeof bits);
        m->known = 1;
    }
    if (m->face != NULL)
        *floorZ = m->z;
    return m->face;
}

/* The stored light of one sample, -1 when the face's lightmap does not decode. */
static int scene_floor_light(const Map *map, const MapFace *f, int sample)
{
    uint8_t *texels = map->buildSurface;             /* the map's own decode scratch */
    uint32_t i = ((uint32_t) (f - map->faces) * 97u + (uint32_t) sample) % SCENE_FLOOR_MEMO;

    if (map == s_munge_map && g_light_memo[i].face == f && g_light_memo[i].sample == sample)
        return g_light_memo[i].light;
    if (Map_LightmapDecode(f, texels, (size_t) map->maxLightmapArea) !=
        (int) f->lightWidth * (int) f->lightHeight)
        return -1;
    if (map == s_munge_map) {
        g_light_memo[i].face = f;
        g_light_memo[i].sample = sample;
        g_light_memo[i].light = texels[sample];
    }
    return texels[sample];
}

/* Colormap row for a sprite standing on `f` (0x49173d): the floor's lightmap sample
 * under it plus its dimmers and the moving lights. */
static int scene_floor_row(const Map *map, const MapFace *f, const float at[3])
{
    const int      w = f != NULL ? (int) f->lightWidth : 0;
    const int      h = f != NULL ? (int) f->lightHeight : 0;
    float          d[3];
    int            uv[2], k, light;

    if (f == NULL || f->texSys == NULL || w <= 0 || h <= 0 || map->buildSurface == NULL)
        return SPRITE_ROW_IDENTITY;
    d[0] = at[0] - f->uv[2];
    d[1] = at[1] - f->uv[3];
    d[2] = at[2] - f->f50;
    for (k = 0; k < 2; k++) {
        const float *axis = &f->texSys->uv[k * 3];
        float len = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
        float t   = len > 0.0f
                  ? (d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]) / len : 0.0f;
        int   max = (k == 0 ? w : h) - 1;
        uv[k] = t > 0.0f ? (t < 65536.0f ? (int) t >> 4 : max) : 0;
        if (uv[k] > max)
            uv[k] = max;
    }
    light = scene_floor_light(map, f, uv[1] * w + uv[0]);
    if (light < 0)
        return SPRITE_ROW_IDENTITY;
    for (k = 0; k < (int) f->dimCount && f->dims != NULL; k++)
        light += scene_dim_light(&f->dims[k], uv[1] * w + uv[0]);
    return Sprite_LightRow(scene_sprite_light(light, at));
}

/* The remap an actor's tint number (entity +0x170) names, loaded once: 0x6b83e4.. */
static const uint8_t *scene_tint_table(int tint)
{
    static const char *const names[10] = {
        "red1", "slime", "char", "black1", "red2brn",
        "bluetst", "water", "goldtst", "redtint", "grblood"
    };
    static uint8_t tables[10][256];
    static uint8_t state[10];             /* 0 not tried, 1 loaded, 2 missing */
    int            i;

    if (tint < 1 || tint > 10)
        return NULL;
    if (state[tint - 1] == 0) {
        char   path[32];
        void  *blob = NULL;
        size_t size = 0;

        i = scene_put_str(path, 0, "tables\\");
        i = scene_put_str(path, i, names[tint - 1]);
        i = scene_put_str(path, i, ".tbl");
        path[i] = '\0';
        state[tint - 1] = 2;
        if (Resource_LoadFile(path, &blob, &size) == RESOURCE_OK && blob != NULL) {
            if (size >= 256u) {
                for (i = 0; i < 256; i++)
                    tables[tint - 1][i] = ((const uint8_t *) blob)[i];
                state[tint - 1] = 1;
            }
            Resource_Free(blob);
        }
    }
    return state[tint - 1] == 1 ? tables[tint - 1] : NULL;
}

/*
 * scene_draw_sprites — the world-actor `def_sprite` pass (Phase 3 C11).
 *
 * Loads ANIMS.SEQ, logs its census (validate against the asset tool: retail is
 * 999 animations / 464 .SFD names / 3922 frames), logs the two pinned acceptance
 * resolutions (actor-defs.md §3), then walks every world actor whose
 * `actortype` key is `def_sprite`, resolves its `type` to a `.SFD` frame, and
 * draws it with Sprite_DrawQuad after the opaque world pass. Returns the number
 * of sprites that wrote pixels. The SEQ registry is process-owned (engine slot
 * 6); this pass only borrows it and never releases it.
 *
 * Retail has no such pass: a `def_sprite` is an entity like any other. So this runs
 * only for still dumps with no live world, and the running game skips it.
 *
 * PORT DECISIONS (this pass only; entities follow the binary):
 *   - Billboard orientation: every prop uses SPRITE_TYPE_CAMERA (view-aligned).
 *   - World scale: 1 world unit per SFD pixel, i.e. the quad height equals the
 *     frame's pixel height.
 *   - Anchor: the frame's originX/originY is placed at the actor origin (the
 *     sprite.h README contract), offset along the view right/up axes.
 */
static int scene_draw_sprites(const Map *map, Ren_DrawState *ds, const Ren_View *view)
{
    seq_result sr;
    uint32_t   a;
    int        spritesDrawn = 0;
    int        unresolved = 0;
    int        verbose = scene_sprites_verbose();
    int        nWalked = 0, nBehind = 0, nOffscreen = 0, nDegenerate = 0, nInFrustum = 0;
    const Sprite *sp;
    SpriteFrame sf;
    SeqFrame   fr;

    {
        int was_loaded = (Seq_AnimCount() > 0);
        sr = Seq_Init();
        if (sr == SEQ_OK && !was_loaded) {
            char msg[128];
            int  p = 0;
            p = scene_put_str(msg, p, "seq: anims=");
            p = scene_put_int(msg, p, Seq_AnimCount());
            p = scene_put_str(msg, p, " sfd=");
            p = scene_put_int(msg, p, Seq_SfdCount());
            p = scene_put_str(msg, p, " frames=");
            p = scene_put_int(msg, p, Seq_FrameCount());
            msg[p] = '\0';
            PAL_Log(msg);
        }
    }
    if (sr != SEQ_OK) {
        char msg[160];
        int  p = 0;
        p = scene_put_str(msg, p, "seq: not loaded (");
        p = scene_put_str(msg, p, Seq_StatusText(sr));
        p = scene_put_str(msg, p, ") - sprites skipped");
        msg[p] = '\0';
        PAL_Log(msg);
        return 0;
    }

    Sprite_SetColormap(Tex_Colormap());
    scene_depth_begin(map, ds, view);
    if (g_entity_cursors)
        return 0;
    late_end();

    if (scene_resolve_sfd("b_gurney_pillow", &sp, &sf, &fr)) {
        scene_log_sprite("b_gurney_pillow", &fr, &sf);
    } else {
        PAL_Log("sprite: b_gurney_pillow UNRESOLVED");
    }
    if (scene_resolve_sfd("p_toilet", &sp, &sf, &fr)) {
        scene_log_sprite("p_toilet", &fr, &sf);
    } else {
        PAL_Log("sprite: p_toilet UNRESOLVED");
    }

    for (a = 0; a < map->worldActorCount; a++) {
        const MapWorldActor *wa = &map->worldActors[a];
        const MapKeyValuePair *kvActor;
        const MapKeyValuePair *kvType;
        Ren_Texture tex;
        Ren_Vec3    pos;
        float       dx, dy, size, floorZ = 0.0f;
        int         wrote, row;

        kvActor = Map_FindKey(map, a, "actortype");
        if (kvActor == NULL || !scene_stricmp(kvActor->value, "def_sprite"))
            continue;
        kvType = Map_FindKey(map, a, "type");
        if (kvType == NULL || kvType->value[0] == '\0')
            continue;
        nWalked++;
        if (!scene_resolve_sfd(kvType->value, &sp, &sf, &fr)) {
            unresolved++;
            if (verbose)
                scene_log_diag(a, kvType->value, SPR_DIAG_UNRESOLVED, 0, 0, 0.0f, 0);
            continue;
        }

        Ren_TextureInit(&tex, sf.pixels, sf.width, sf.height, sf.width);
        dx = ((float)sf.width  * 0.5f - (float)sf.originX);
        dy = ((float)sf.originY - (float)sf.height * 0.5f);
        pos = Ren_V3(wa->origin[0], wa->origin[1], wa->origin[2]);
        pos = Ren_V3Add(pos, Ren_V3Scale(view->right, dx));
        pos = Ren_V3Add(pos, Ren_V3Scale(view->up, dy));
        size = (float) sf.height * SCENE_SPRITE_UNITS_PER_PIXEL;
        row  = scene_floor_row(map, scene_floor_face(map, wa->origin, &floorZ), wa->origin);

        if (verbose) {
            int   pw = 0, ph = 0;
            float depth = 0.0f;
            int   status = scene_diag_classify(view, &sf, pos, size, &pw, &ph, &depth);
            wrote = Sprite_DrawQuad(ds, &tex, pos, size, SPRITE_TYPE_CAMERA, (uint8_t) row, view);
            switch (status) {
            case SPR_DIAG_BEHIND:     nBehind++;     break;
            case SPR_DIAG_OFFSCREEN:  nOffscreen++;  break;
            case SPR_DIAG_DEGENERATE: nDegenerate++; break;
            case SPR_DIAG_INFRUSTUM:  nInFrustum++;  break;
            default: break;
            }
            scene_log_diag(a, kvType->value, status, pw, ph, depth, wrote);
        } else {
            wrote = Sprite_DrawQuad(ds, &tex, pos, size, SPRITE_TYPE_CAMERA, (uint8_t) row, view);
        }
        if (wrote > 0)
            spritesDrawn++;
    }

    if (unresolved > 0) {
        char msg[96];
        int  p = 0;
        p = scene_put_str(msg, p, "sprite: ");
        p = scene_put_int(msg, p, unresolved);
        p = scene_put_str(msg, p, " def_sprite type(s) unresolved");
        msg[p] = '\0';
        PAL_Log(msg);
    }

    if (verbose) {
        char msg[256];
        int  p = 0;
        p = scene_put_str(msg, p, "sprdiag: walked=");
        p = scene_put_int(msg, p, nWalked);
        p = scene_put_str(msg, p, " unresolved=");
        p = scene_put_int(msg, p, unresolved);
        p = scene_put_str(msg, p, " behind=");
        p = scene_put_int(msg, p, nBehind);
        p = scene_put_str(msg, p, " offscreen=");
        p = scene_put_int(msg, p, nOffscreen);
        p = scene_put_str(msg, p, " degenerate=");
        p = scene_put_int(msg, p, nDegenerate);
        p = scene_put_str(msg, p, " infrustum=");
        p = scene_put_int(msg, p, nInFrustum);
        p = scene_put_str(msg, p, " drawn=");
        p = scene_put_int(msg, p, spritesDrawn);
        p = scene_put_str(msg, p, " scale=");
        p = scene_put_int(msg, p, (int) (SCENE_SPRITE_UNITS_PER_PIXEL * 100.0f));
        p = scene_put_str(msg, p, "/100");
        msg[p] = '\0';
        PAL_Log(msg);
    }

    /* The registry is process-wide: the engine SEQ subsystem owns it (and the
     * standalone tests shut it down). Ending the render must not unload it, or a
     * live frame would re-read ANIMS.SEQ every pass. */
    return spritesDrawn;
}

/*
 * scene_draw_actors — composite runtime sprite actors (the player/enemy
 * billboard path, Phase 3 C11) over the finished world pass. One `.SFD` frame
 * per actor, camera-facing, anchored and sized with the same conventions as
 * scene_draw_sprites: the frame's originX/originY offset is applied along the
 * view right/up axes (dx = w/2 - originX, dy = originY - h/2) and the default
 * size is the frame's pixel height at SCENE_SPRITE_UNITS_PER_PIXEL. The
 * colormap is the shared Tex_Colormap() table at its identity row.
 *
 * This is the --actor-sprite verification path. Returns the number of actors that
 * wrote at least one pixel.
 */
static int scene_draw_actors(Ren_DrawState *ds, const Ren_View *v,
                             const Scene_ActorSprite *actors, int actorCount)
{
    int i;
    int drawn = 0;

    if (!actors || actorCount <= 0)
        return 0;
    late_end();
    Sprite_SetColormap(Tex_Colormap());

    for (i = 0; i < actorCount; i++) {
        const Scene_ActorSprite *a = &actors[i];
        char         path[128];
        const char  *src;
        char        *dst;
        const Sprite *s;
        Sprite      *owned = NULL;    /* a sheet ANIMS.SEQ does not name */
        int          key;
        SpriteFrame  fr;
        Ren_Texture  tex;
        Ren_Vec3     pos;
        float        dx, dy, size;
        int          wrote;

        if (a->sfdName == NULL || a->sfdName[0] == '\0')
            continue;

        /* "sprites\<name>.sfd" — the SEQ lane's own construction (Seq_SfdPath),
         * built without libc: no snprintf in this object's platform surface. */
        dst = path;
        for (src = "sprites\\"; *src; src++)
            *dst++ = *src;
        for (src = a->sfdName; *src && dst < path + (int)sizeof(path) - 5; src++)
            *dst++ = *src;
        for (src = ".sfd"; *src; src++)
            *dst++ = *src;
        *dst = '\0';

        key = scene_sheet_key(a->sfdName);
        s = key >= 0 ? Sprite_Acquire(key, path) : (owned = Sprite_LoadSFD(path));
        if (s == NULL) {
            char msg[192];
            int  p = 0;
            p = scene_put_str(msg, p, "actor: sprite load failed: ");
            p = scene_put_str(msg, p, path);
            p = scene_put_str(msg, p, " (");
            p = scene_put_str(msg, p, Sprite_LastError());
            p = scene_put_str(msg, p, ")");
            msg[p] = '\0';
            PAL_Log(msg);
            continue;
        }
        if (!Sprite_GetFrame(s, a->frameIndex, &fr) ||
            !Sprite_FrameToTexture(s, a->frameIndex, &tex)) {
            Sprite_Free(owned);
            continue;
        }

        dx = (float)fr.width * 0.5f - (float)fr.originX;
        dy = (float)fr.originY - (float)fr.height * 0.5f;
        pos.x = a->origin[0] + v->right.x * dx + v->up.x * dy;
        pos.y = a->origin[1] + v->right.y * dx + v->up.y * dy;
        pos.z = a->origin[2] + v->right.z * dx + v->up.z * dy;
        size = (a->size > 0.0f) ? a->size
                                : (float)fr.height * SCENE_SPRITE_UNITS_PER_PIXEL;

        wrote = Sprite_DrawQuad(ds, &tex, pos, size, SPRITE_TYPE_CAMERA, SPRITE_ROW_IDENTITY, v);
        if (wrote > 0)
            drawn++;
        Sprite_Free(owned);
    }
    return drawn;
}

/* ------------------------------------------------------------------ */
/* Runtime entities (Phase 3 C11)                                      */
/* ------------------------------------------------------------------ */

/*
 * The entity animation state as the VM's DWORD member indices, every one taken
 * from the offset entity.h pins (setAnim-anchored) — none of these is re-derived
 * here:
 *
 *   +0x04  current state (SEQ_SetNextState / the `setAnim` prim, animation.md
 *          §6.2). 0 is the `-NIL-` placeholder state, i.e. "not set".
 *   +0x08  frame cursor: an index into the `.SEQ` frame table that the retail
 *          driver FUN_00475c70 advances (animation.md §6.1/§6.3) — but the
 *          class-keyed union: with +0x11c bit 15 (ENTITY_FLAG_POLYOBJ) it is the
 *          polyobj index instead (entity.h +0x08, actor-entity.md §5). The port
 *          runs no such tick, so when an animation clock is set the renderer
 *          derives the displayed frame from +0x04 + the clock via Anim_FrameAtFrame
 *          (SCENE_ENTSRC_ANIM) instead of trusting this static cursor; with no
 *          clock it is read as before.
 *   +0x0c  float absolute deadline, -1 = stopped (animation.md §6.1/§6.3). It
 *          gates the retail driver's ADVANCE; it does not select a frame, so it
 *          is read here for the diagnostic line only and never used to pick one.
 *   +0x128 float `vscale` (init 1.0) — the entity's own vertical scale.
 */
#define SCENE_ENT_M_STATE    (ENTITY_O_STATE     / 4u)
#define SCENE_ENT_M_UNION08  (ENTITY_O_UNION_08  / 4u)
#define SCENE_ENT_M_DEADLINE (ENTITY_O_ANIM_END  / 4u)
#define SCENE_ENT_M_VSCALE   (ENTITY_O_VSCALE    / 4u)

/* The rest of what VP_RenderActor reads, by the client mirror (0x47b1xx writer):
 * +0xe0 * +0xe4 raises the anchor (collider height times its centre fraction),
 * +0x124/+0x128 scale the frame at one world unit per texel, +0x130 is the
 * spritetype and +0x170 the tint number. */
#define SCENE_ENT_M_HEIGHT   (ENTITY_O_HEIGHT    / 4u)
#define SCENE_ENT_M_CENTRE   (ENTITY_O_E4        / 4u)
#define SCENE_ENT_M_HSCALE   (ENTITY_O_HSCALE    / 4u)
#define SCENE_ENT_M_SPRTYPE  (ENTITY_O_ANGLE_DIRTY / 4u)
#define SCENE_ENT_M_TINT     (0x170u / 4u)

/* Append a float with two decimals (fixed point). scene.c's platform surface is
 * PAL plus the whitelisted float intrinsics, so there is no printf here. */
static int scene_put_float(char *buf, int pos, float v)
{
    unsigned long scaled;

    if (v < 0.0f) {
        buf[pos++] = '-';
        scaled = (unsigned long)(-v * 100.0f + 0.5f);
    } else {
        scaled = (unsigned long)(v * 100.0f + 0.5f);
    }
    pos = scene_put_uint(buf, pos, (unsigned)(scaled / 100u));
    buf[pos++] = '.';
    buf[pos++] = (char)('0' + (int)((scaled / 10u) % 10u));
    buf[pos++] = (char)('0' + (int)(scaled % 10u));
    return pos;
}

/* Copy at most `max` bytes of `s` (the .SFD names are short, bounded here). */
static int scene_put_bounded(char *buf, int pos, const char *s, int max)
{
    int n = 0;
    if (s == NULL)
        return pos;
    while (n < max && s[n] != '\0') {
        buf[pos++] = s[n];
        n++;
    }
    return pos;
}

/*
 * scene_project_point — screen position of a world point under the projection
 * Sprite_DrawQuad uses (project.c / projection.md §1: fx = width/vpFov,
 * fy = fx*aspect, centre-0.5, true 1/w). Diagnostic only: it lets a spot-check
 * compare an entity's +0x68 origin against where its billboard actually landed.
 */
static void scene_project_point(const Ren_View *v, Ren_Vec3 p, float *outX, float *outY)
{
    const float vp  = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
    const float fx  = (float) v->width / vp;
    const float fy  = fx * v->aspect;
    Ren_Vec3    d   = Ren_V3Sub(p, v->origin);
    float       wgt = Ren_V3Dot(d, v->forward);

    if (!(wgt > 0.001f)) {           /* behind the near plane: no screen point */
        *outX = -1.0f;
        *outY = -1.0f;
        return;
    }
    {
        float r = 1.0f / wgt;
        *outX = (v->centreX - 0.5f) + fx * (Ren_V3Dot(d, v->right) * r);
        *outY = (v->centreY - 0.5f) - fy * (Ren_V3Dot(d, v->up) * r);
    }
}

/*
 * scene_entity_pick — the frame one entity draws plus the provenance the census
 * reports. `frameIndex` is the absolute `.SEQ` frame-table index the pick landed
 * on: the entity's own cursor for SCENE_ENTSRC_FRAME, otherwise the state's start
 * frame resolved through Anim_StartFrameForState (anim.h PORT DECISION 4 — the
 * seq lane exposes the start record, not its index).
 */
typedef struct {
    SeqFrame frame;
    int      source;
    int      frameIndex;
} SceneEntPick;

/*
 * scene_entity_resolve — pick the `.SEQ` frame record one entity draws, in the
 * priority order documented on Scene_RenderMapToIndex8Entities (scene.h).
 * Returns 1 and fills *out, or 0 when the entity has no resolvable sprite at all
 * (the caller counts and skips it — never fatal).
 */
static int scene_entity_resolve(const Map *map, const Entity *e, SceneEntPick *out)
{
    int state   = Entity_GetInt(e, SCENE_ENT_M_STATE);
    int cursor  = Entity_GetInt(e, SCENE_ENT_M_UNION08);
    int polyobj = Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ);
    int start   = -1;

    /* 0. the animated frame. When a clock is set (Scene_SetAnimTime >= 0) and the
     *    entity carries a real, non-polyobj state, advance that state's frame chain
     *    by the elapsed clock and draw the frame showing now — the renderer
     *    queries Anim_FrameAt directly rather than writing a frame index back into
     *    the entity. That is the cleaner of the two options: the pool is const for
     *    this read-only pass, and +0x08 is the class-keyed union (polyobj index vs
     *    frame index, entity.h +0x08), so writing there would both mutate entity
     *    state during a render and collide with the polyobj arm. Retail advances
     *    the entity's own +0x08 cursor from the tick driver FUN_00475c70
     *    (animation.md §6.3); the port runs no such tick, so its cursor is static
     *    and the clock is the animated frame. Polyobj actors are excluded from that
     *    driver (animation.md §11) and keep their static frame; a state of 0 (not
     *    set) and an unset clock (elapsed < 0) also fall through to the static
     *    FRAME/STATE/KV paths below. Anim_FrameAtFrame resolves the state's start
     *    frame and walks its chain (bounded), so a looping state wraps and a
     *    terminal state holds its last frame — the frame's own record supplies the
     *    .SFD name, so a chain that spans sheets is honoured. */
    if (!g_entity_cursors && scene_anim_elapsed >= 0.0f && state > 0 && !polyobj) {
        int fi = -1;
        if (Anim_FrameAtFrame(state, scene_anim_elapsed, &fi, NULL) &&
            fi >= 0 && Seq_FrameAt(fi, &out->frame)) {
            out->source     = SCENE_ENTSRC_ANIM;
            out->frameIndex = fi;
            return 1;
        }
    }
    /* The running game draws exactly the cursor: that index is all retail sends to the
     * view (0x47b0xx, client +0x24), so an actor that never set a state shows nothing. */
    if (g_entity_cursors) {
        if (state <= 0 || !Seq_FrameAt(cursor, &out->frame))
            return 0;
        out->source     = SCENE_ENTSRC_FRAME;
        out->frameIndex = cursor;
        return 1;
    }
    /* 1. the entity's own frame cursor. Skipped when +0x11c bit 15 makes +0x08
     *    the polyobj arm, or when the index is outside the frame table. */
    if (state > 0 && !polyobj && Seq_FrameAt(cursor, &out->frame)) {
        out->source     = SCENE_ENTSRC_FRAME;
        out->frameIndex = cursor;
        return 1;
    }
    /* 2. the state's start frame — what SEQ_SetState writes into +0x08 with the
     *    state, so it is the frame the entity is showing when its cursor is not
     *    readable as a frame index. */
    if (state > 0 && Seq_FrameForState(state, &out->frame)) {
        start = scene_start_frame(state);
        out->source     = SCENE_ENTSRC_STATE;
        out->frameIndex = start;
        return 1;
    }
    /* 3/4. no state yet: the entity's map key values, through its +0x134
     *      keyed-value index (Entity_World_Spawn writes the world-actor index
     *      there). `type` first (the pinned actor-defs.md §2 sprite chain), then
     *      `actortype`. */
    {
        int wa = Entity_KVIndex(e);
        int k;

        if (wa >= 0 && map != NULL) {
            for (k = 0; k < 2; k++) {
                const char            *key = (k == 0) ? "type" : "actortype";
                const MapKeyValuePair *kv  = Map_FindKey(map, (uint32_t) wa, key);
                int                    st;

                if (kv == NULL || kv->value[0] == '\0')
                    continue;
                st = Seq_StateFromName(kv->value);
                if (st < 0 || !Seq_FrameForState(st, &out->frame))
                    continue;
                start = scene_start_frame(st);
                out->source     = (k == 0) ? SCENE_ENTSRC_TYPEKV
                                           : SCENE_ENTSRC_ACTORTYPEKV;
                out->frameIndex = start;
                return 1;
            }
        }
    }
    return 0;
}

static void scene_entity_stats_reset(Scene_EntityStats *s)
{
    if (s == NULL)
        return;
    s->live = 0;
    s->attempted = 0;
    s->drawn = 0;
    s->noState = 0;
    s->unresolved = 0;
    s->loadFailed = 0;
    s->polyobjUnion = 0;
    s->overlapProp = 0;
    s->listed = 0;
}

/* One census line per entity that resolved to a frame (verbose gate). */
static void scene_log_entity(const Scene_EntityDraw *d, float deadline)
{
    static const char *srcs[5] = { "frame", "state", "typeKV", "actortypeKV", "anim" };
    char msg[384];
    int  p = 0;

    p = scene_put_str(msg, p, "entdiag: slot=");
    p = scene_put_int(msg, p, d->slot);
    p = scene_put_str(msg, p, " state=");
    p = scene_put_int(msg, p, d->state);
    p = scene_put_str(msg, p, " cursor=");
    p = scene_put_int(msg, p, d->cursor);
    p = scene_put_str(msg, p, " deadline=");
    p = scene_put_float(msg, p, deadline);
    p = scene_put_str(msg, p, " polyobj=");
    p = scene_put_int(msg, p, d->polyobj);
    p = scene_put_str(msg, p, " src=");
    p = scene_put_str(msg, p, (d->source >= 0 && d->source <= 4) ? srcs[d->source]
                                                                 : "?");
    p = scene_put_str(msg, p, " frame=");
    p = scene_put_int(msg, p, d->frameIndex);
    p = scene_put_str(msg, p, " sfd=");
    p = scene_put_bounded(msg, p, d->sfd, (int) sizeof d->sfd - 1);
    p = scene_put_str(msg, p, " sfdFrame=");
    p = scene_put_int(msg, p, d->sfdFrameIndex);
    p = scene_put_str(msg, p, " origin=");
    p = scene_put_float(msg, p, d->origin[0]);
    msg[p++] = ',';
    p = scene_put_float(msg, p, d->origin[1]);
    msg[p++] = ',';
    p = scene_put_float(msg, p, d->origin[2]);
    p = scene_put_str(msg, p, " screen=");
    p = scene_put_float(msg, p, d->screenX);
    msg[p++] = ',';
    p = scene_put_float(msg, p, d->screenY);
    p = scene_put_str(msg, p, " size=");
    p = scene_put_float(msg, p, d->size);
    p = scene_put_str(msg, p, " wrote=");
    p = scene_put_int(msg, p, d->wrote);
    msg[p] = '\0';
    PAL_Log(msg);
}

typedef struct {
    const Map         *map;
    Ren_DrawState     *ds;
    const Ren_View    *view;
    const EntityPool  *pool;
    Scene_EntityStats *stats;
    int                verbose;
} SceneEntPass;

/* A blended actor or a floor shadow, drawn after every opaque actor. */
typedef struct {
    int   slot;                           /* from ENTITY_MAX_SLOTS on a sprite of an effect */
    int   shadow;
    float key;                            /* height of its anchor */
} SceneDeferred;

/* Outside the view cone by more than `radius`? Saves the light lookup and the draw. */
static int scene_out_of_view(const Ren_View *v, Ren_Vec3 p, float radius)
{
    const float vp = v->vpFov > 0.0f ? v->vpFov : 1.5f;
    const float tx = 0.5f * vp, ty = 0.5f * vp * (float) v->height / ((float) v->width * v->aspect);
    Ren_Vec3    d = Ren_V3Sub(p, v->origin);
    float       w = Ren_V3Dot(d, v->forward);

    return w < -radius ||
           fabsf(Ren_V3Dot(d, v->right)) > w * tx + radius * (1.0f + tx) ||
           fabsf(Ren_V3Dot(d, v->up))    > w * ty + radius * (1.0f + ty);
}

static void scene_record_entity(const SceneEntPass *ps, const Entity *e, int slot,
                                const SceneEntPick *pick, const float org[3],
                                float size, int wrote)
{
    Scene_EntityDraw d;
    const char      *nm = Seq_SfdName(&pick->frame);
    int              i, wa = Entity_KVIndex(e);

    d.slot          = slot;
    d.state         = Entity_GetInt(e, SCENE_ENT_M_STATE);
    d.cursor        = Entity_GetInt(e, SCENE_ENT_M_UNION08);
    d.source        = pick->source;
    d.frameIndex    = pick->frameIndex;
    d.sfdFrameIndex = pick->frame.sfdFrameIndex;
    d.wrote         = wrote;
    d.polyobj       = Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ);
    d.size          = size;
    for (i = 0; i < 3; i++)
        d.origin[i] = org[i];
    scene_project_point(ps->view, Ren_V3(org[0], org[1], org[2]), &d.screenX, &d.screenY);
    for (i = 0; nm[i] != '\0' && i < (int) sizeof d.sfd - 1; i++)
        d.sfd[i] = nm[i];
    d.sfd[i] = '\0';

    if (ps->stats != NULL) {
        const MapKeyValuePair *kv = (wa >= 0 && ps->map != NULL)
                                  ? Map_FindKey(ps->map, (uint32_t) wa, "actortype") : NULL;
        if (kv != NULL && scene_stricmp(kv->value, "def_sprite"))
            ps->stats->overlapProp++;
        if (wrote > 0)
            ps->stats->drawn++;
        if (wrote > 0 && ps->stats->listed < SCENE_ENTITY_DRAW_LOG_MAX)
            ps->stats->draws[ps->stats->listed++] = d;
    }
    if (ps->verbose)
        scene_log_entity(&d, Entity_GetFloat(e, SCENE_ENT_M_DEADLINE));
}

/* A sprite in the world: an entity's, or one of an effect (actor_fx.h). */
typedef struct {
    SeqFrame     frame;
    float        org[3];
    Sprite_Actor a;                       /* without the light, the blending and the tables */
    uint32_t     flags;
    int          slot, tint;
} SceneActor;

/* The same for the GPU renderer (0x48e520): its light is the floor's colour and the moving lights'. */
static int scene_chip_actor(const SceneActor *w, const SpriteFrame *sf, const Sprite_Actor *a,
                            const Ren_View *view, const MapFace *floor, int shadow)
{
    Ren_Vec3    corner[4];
    float       rgb[3] = { 0.0f, 0.0f, 0.0f };
    int         k, final = 1, alpha = shadow ? 150 : 255;

    if (!Sprite_ActorCorners(sf, a, view, corner))
        return 0;
    if (!shadow && a->blend != SPRITE_BLEND_NONE) {
        alpha = a->blend == SPRITE_BLEND_OVER ? 150 : 100;
        rgb[0] = rgb[1] = rgb[2] = 205.0f;
    } else if (!shadow && (w->flags & SPRITE_AF_PULSE) != 0u) {
        const float t = scene_anim_elapsed > 0.0f ? fmodf(scene_anim_elapsed, 2.0f) : 0.0f;

        for (k = 0; k < 3; k++)
            rgb[k] = 100.0f + 64.0f * sinf(t * SCENE_PI + (float) w->slot * 0.34906584f);
    } else if (!shadow) {
        const float at[3] = { a->pos.x, a->pos.y, a->pos.z + a->lift }, origin[3] = { a->pos.x, a->pos.y, a->pos.z };

        Gpu_SpriteLight(rgb, floor, at, origin, (w->flags & SPRITE_AF_FULLBRIGHT) != 0u);
        final = 0;
    }
    Gpu_Sprite(w->frame.sfdNameIndex, w->frame.sfdFrameIndex, sf, shadow ? NULL : a->tint,
               shadow ? 0 : w->tint & 0xff, corner, a->mirror, rgb, final, alpha);
    return 1;
}

/* Draw one, or its floor shadow. 1 = it is in the row (its pixels will be in g_row->count[count]),
 * 0 = nothing to draw, -1 = it has no picture. */
static int scene_draw_actor(const SceneEntPass *ps, const SceneActor *w, int shadow, int *height,
                            int count)
{
    const uint32_t  flags = w->flags;
    const Sprite   *sheet = scene_sheet(&w->frame);
    const MapFace  *floor = NULL;
    SpriteFrame     sf;
    Sprite_Actor    a = w->a;
    float           floorZ = 0.0f, reach, y0, y1;
    RowSprite       row;
    int             i;

    if (sheet == NULL || !Sprite_GetFrame(sheet, w->frame.sfdFrameIndex, &sf)) {
        if (ps->stats != NULL && !shadow) {
            if (sheet == NULL)
                ps->stats->loadFailed++;
            else
                ps->stats->unresolved++;
        }
        return -1;
    }
    if (height != NULL)
        *height = sf.height;
    a.pos    = Ren_V3(w->org[0], w->org[1], w->org[2]);
    a.mirror = (flags & SPRITE_AF_MIRROR) != 0u;
    a.row    = SPRITE_ROW_IDENTITY;
    a.blend  = shadow ? SPRITE_BLEND_SHADOW : Sprite_ActorBlend(flags);
    a.tint   = scene_tint_table(w->tint & 0xff);
    a.trans  = Tex_TransTBL();

    reach = (float) (sf.width + sf.height) * (a.hscale > a.vscale ? a.hscale : a.vscale) +
            fabsf(a.lift);
    if (scene_out_of_view(ps->view, a.pos, reach) ||
        (!shadow && ps->ds->zbuf != NULL && scene_sphere_hidden(ps->view, a.pos, reach)))
        return 0;
    if (shadow || g_chip || (flags & (SPRITE_AF_PULSE | SPRITE_AF_FULLBRIGHT)) == 0u)
        floor = scene_floor_face(ps->map, w->org, &floorZ);
    if (shadow) {                         /* 0x493560 case 1: laid on the floor, offset */
        const float up = w->org[2] - floorZ;

        if (floor == NULL || (floor->flags & MAP_FF_LIQUID) != 0u || up < 0.0f)
            return 0;
        a.pos.x += up * 0.125f + 4.0f;
        a.pos.y -= up / 6.0f + 3.0f;
        a.pos.z  = floorZ + 3.0f;
        a.lift   = 0.0f;
        a.type   = SPRITE_TYPE_FLOOR;
    }
    if (g_chip)
        return scene_chip_actor(w, &sf, &a, ps->view, floor, shadow);
    if (shadow) {
        a.row = SPRITE_ROW_IDENTITY;
    } else if (flags & SPRITE_AF_PULSE) {                /* 0x491674: two-second swing */
        const float t = scene_anim_elapsed > 0.0f ? fmodf(scene_anim_elapsed, 2.0f) : 0.0f;

        a.row = (int) (sinf(t * SCENE_PI + (float) w->slot * 0.34906584f) * 16.0f + 32.0f);
    } else if ((flags & SPRITE_AF_FULLBRIGHT) == 0u) {
        a.row = scene_floor_row(ps->map, floor, w->org);
    }
    if (Sprite_ActorQuad(ps->ds, &sf, &a, ps->view, &row.quad) <= 0)
        return 0;
    for (y0 = y1 = row.quad.corner[0].y, i = 1; i < row.quad.n; i++) {
        if (row.quad.corner[i].y < y0) y0 = row.quad.corner[i].y;
        if (row.quad.corner[i].y > y1) y1 = row.quad.corner[i].y;
    }
    row.item.count = count;
    row_add(&row.item, ROW_SPRITE,
            offsetof(RowSprite, quad.corner) + (size_t) row.quad.n * sizeof row.quad.corner[0], y0, y1);
    return 1;
}

/* Entities whose record has to wait for the count of their pixels. */
typedef struct {
    SceneEntPick pick;
    float        org[3], size;
    int          slot, count;             /* -1 = nothing drawn */
} SceneEntDrawn;
static struct { SceneEntDrawn *at; int n, cap; } g_drawn;

static void scene_entity_drawn(const SceneEntDrawn *d)
{
    if (g_drawn.n == g_drawn.cap) {
        const int      cap = g_drawn.cap * 2 + 64;
        SceneEntDrawn *more = (SceneEntDrawn *) PAL_Mem_Realloc(g_drawn.at, (size_t) cap * sizeof *more);

        if (more == NULL)
            return;
        g_drawn.at = more;
        g_drawn.cap = cap;
    }
    g_drawn.at[g_drawn.n++] = *d;
}

static void scene_record_drawn(const SceneEntPass *ps)
{
    int i;

    for (i = 0; i < g_drawn.n; i++) {
        const SceneEntDrawn *d = &g_drawn.at[i];

        scene_record_entity(ps, Entity_ConstAt(ps->pool, d->slot), d->slot, &d->pick, d->org, d->size,
                            d->count >= 0 ? atomic_load(&g_row->count[d->count]) : 0);
    }
    g_drawn.n = 0;
}

/* With the IR goggles (0x486ac0) whatever is warm glows red, table 9, and is seen even if it is only for them. */
static int g_heat;
void Scene_SetHeatVision(int on) { g_heat = on != 0; }
static int scene_warm(uint32_t flags) { return g_heat && (flags & SPRITE_AF_WARM) != 0u; }

/* Draw one entity's frame, or its floor shadow; 1 = it is in the row. */
static int scene_draw_entity(const SceneEntPass *ps, int slot, const SceneEntPick *pick,
                             int shadow, int count)
{
    const Entity *e = Entity_ConstAt(ps->pool, slot);
    SceneActor    w;
    int           there, height = 0;

    memset(&w, 0, sizeof w);
    w.frame    = pick->frame;
    w.slot     = slot;
    w.flags    = Entity_Flags(e);
    w.tint     = Entity_GetInt(e, SCENE_ENT_M_TINT);
    if (scene_warm(w.flags)) {
        w.flags |= SPRITE_AF_FULLBRIGHT;
        w.tint   = 9;
    }
    Entity_GetOrigin(e, w.org);
    w.a.angles = Ren_V3(Entity_GetFloat(e, ENTITY_O_YAW / 4u),
                        Entity_GetFloat(e, ENTITY_O_PITCH / 4u),
                        Entity_GetFloat(e, ENTITY_O_ROLL / 4u));
    w.a.type   = Entity_GetInt(e, SCENE_ENT_M_SPRTYPE);
    w.a.hscale = Entity_GetFloat(e, SCENE_ENT_M_HSCALE);
    w.a.vscale = Entity_GetFloat(e, SCENE_ENT_M_VSCALE);
    w.a.lift   = Entity_GetFloat(e, SCENE_ENT_M_HEIGHT) * Entity_GetFloat(e, SCENE_ENT_M_CENTRE);
    there = scene_draw_actor(ps, &w, shadow, &height, count);
    if (there >= 0 && !shadow && (ps->stats != NULL || ps->verbose)) {
        SceneEntDrawn d;

        d.pick  = *pick;
        d.size  = (float) height * w.a.vscale;
        d.slot  = slot;
        d.count = there ? count : -1;
        memcpy(d.org, w.org, sizeof d.org);
        scene_entity_drawn(&d);
    }
    return there > 0;
}

/* Run an actor's effect while it is on the screen (0x4907a0 tests the actor's own size, with 100
 * to spare). */
static void scene_run_effect(const SceneEntPass *ps, int slot, const SceneEntPick *pick)
{
    const Entity *e = Entity_ConstAt(ps->pool, slot);
    Scene_FxActor a;
    float         ang[3], effect = Entity_GetFloat(e, 0x18cu / 4u);
    int           i;

    if (!(effect >= 0.0f && effect < 61.0f))
        return;
    a.slot   = slot;
    a.effect = (int) effect;
    Entity_GetOrigin(e, a.at);
    Entity_GetVelocity(e, a.vel);
    Entity_GetAngles(e, ang);
    a.yaw    = ang[0];
    a.pitch  = ang[1];
    a.radius = Entity_GetFloat(e, ENTITY_O_RADIUS / 4u);
    a.height = Entity_GetFloat(e, SCENE_ENT_M_HEIGHT);
    a.centre = Entity_GetFloat(e, SCENE_ENT_M_CENTRE);
    a.hscale = Entity_GetFloat(e, SCENE_ENT_M_HSCALE);
    a.vscale = Entity_GetFloat(e, SCENE_ENT_M_VSCALE);
    a.frame  = pick != NULL ? pick->frameIndex : 0;
    a.type   = Entity_GetInt(e, SCENE_ENT_M_SPRTYPE);
    a.tint   = Entity_GetInt(e, SCENE_ENT_M_TINT) & 0xff;
    a.flags  = Entity_Flags(e);
    for (i = 0; i < 5; i++)
        a.p[i] = Entity_GetFloat(e, 0x178u / 4u + (unsigned) i);
    if (!scene_out_of_view(ps->view, Ren_V3(a.at[0], a.at[1], a.at[2]),
                           a.radius * (a.hscale > a.vscale ? a.hscale : a.vscale) + 100.0f))
        Scene_FxRun(&a);
}

/* Draw a sprite of an effect. */
static int scene_draw_puff(const SceneEntPass *ps, int i)
{
    const Scene_FxPuff *p = Scene_FxPuffAt(i);
    SceneActor          w;

    memset(&w, 0, sizeof w);
    if (!Seq_FrameAt(p->frame, &w.frame))
        return 0;
    memcpy(w.org, p->at, sizeof w.org);
    w.a.angles = Ren_V3(p->yaw, p->pitch, 0.0f);
    w.a.type   = p->type;
    w.a.hscale = p->hscale;
    w.a.vscale = p->vscale;
    w.flags    = p->flags;
    w.tint     = p->tint;
    w.slot     = i;
    return scene_draw_actor(ps, &w, 0, NULL, -1) > 0;
}

/* Scene_FxLineFn: the software renderer's line (0x492270), a pixel wide, behind what is nearer. */
static void scene_effect_line(void *user, const float a[3], const float b[3], int color,
                              uint32_t flags)
{
    const SceneEntPass *ps = (const SceneEntPass *) user;
    const Ren_View     *v = ps->view;
    const float         fx = (float) v->width / (v->vpFov > 0.0f ? v->vpFov : 1.5f);
    float               p[2][3], cut;
    RowLine             row;
    int                 i, k;

    if (g_chip) {
        Gpu_Line(a, b, (uint8_t) color);  /* 0x491fb0 does not look at the flags */
        return;
    }
    for (i = 0; i < 2; i++) {
        const Ren_Vec3 d = Ren_V3Sub(i == 0 ? Ren_V3(a[0], a[1], a[2]) : Ren_V3(b[0], b[1], b[2]),
                                     v->origin);

        p[i][0] = Ren_V3Dot(d, v->right);
        p[i][1] = Ren_V3Dot(d, v->up);
        p[i][2] = Ren_V3Dot(d, v->forward);
    }
    if (p[0][2] < REN_NEAR_W && p[1][2] < REN_NEAR_W)
        return;
    for (i = 0; i < 2; i++)
        if (p[i][2] < REN_NEAR_W) {
            cut = (REN_NEAR_W - p[i][2]) / (p[1 - i][2] - p[i][2]);
            for (k = 0; k < 3; k++)
                p[i][k] += (p[1 - i][k] - p[i][k]) * cut;
        }
    for (i = 0; i < 2; i++) {
        row.r[i] = 1.0f / p[i][2];
        row.x[i] = v->centreX - 0.5f + p[i][0] * row.r[i] * fx;
        row.y[i] = v->centreY - 0.5f - p[i][1] * row.r[i] * fx * v->aspect;
    }
    cut = fabsf(row.x[1] - row.x[0]) > fabsf(row.y[1] - row.y[0]) ? fabsf(row.x[1] - row.x[0])
                                                                  : fabsf(row.y[1] - row.y[0]);
    row.n = cut < 2048.0f ? (int) cut : 2048;
    row.color = color;
    row.flags = flags;
    row.item.count = -1;
    i = row.y[1] < row.y[0];
    if (row.n > 0)
        row_add(&row.item, ROW_LINE, sizeof row, row.y[i], row.y[!i]);
}

/* The chip's opaque faces are done, and g_clear.world has all there are. */
static void scene_chip_join(void)
{
    const int was = Prof_Enter(PROF_FACES);

    Gpu_Join();
    Prof_Leave(was);
}

/* A particle, into the row. */
static void scene_particle_box(void *user, const Ren_ParticleBox *box)
{
    RowBox row;

    (void) user;
    if (g_chip) {
        Gpu_Particle(box->middle[0], box->middle[1], 1.0f / box->near, box->size,
                     box->ink[(box->y[1] - box->y[0]) / 2], box->blend ? 128 : 255);
        return;
    }
    row.item.count = -1;
    row.box = *box;
    row_add(&row.item, ROW_BOX,
            offsetof(RowBox, box.ink) + (size_t) (box->y[1] - box->y[0]), (float) box->y[0],
            (float) box->y[1]);
}

static Ren_ParticlePool *g_particles;

/* Ren_ParticleImageFn: a frame of ANIMS.SEQ (0x475850). */
static int scene_particle_image(int frame, Ren_ParticleImage *out)
{
    SeqFrame      fr;
    SpriteFrame   sf;
    const Sprite *sheet;

    if (Seq_FrameAt(frame, &fr) != 1 || (sheet = scene_sheet(&fr)) == NULL ||
        !Sprite_GetFrame(sheet, fr.sfdFrameIndex, &sf))
        return 0;
    out->width   = sf.width;
    out->height  = sf.height;
    out->originX = sf.originX;
    out->originY = sf.originY;
    out->pixels  = sf.pixels;
    return 1;
}

void Scene_SetParticles(Ren_ParticlePool *pool)
{
    g_particles = pool;
    Ren_ParticleSetImages(pool != NULL ? scene_particle_image : NULL);
}

/* Into the list, highest first. */
static void scene_defer(SceneDeferred *later, int *n, int slot, int shadow, float key)
{
    int i;

    if (*n == SCENE_MAX_DEFERRED)
        return;
    for (i = (*n)++; i > 0 && later[i - 1].key < key; i--)
        later[i] = later[i - 1];
    later[i].slot   = slot;
    later[i].shadow = shadow;
    later[i].key    = key;
}

/*
 * scene_draw_entities — the runtime entity pass: 0x486ac0's walk over the actors, then
 * 0x493970's blended actors and shadows from the highest down, with the see-through faces
 * behind each drawn before it (scene_render draws what is left). Fills ps->stats, if any; what
 * needs the count of an entity's pixels is left to scene_record_drawn. The sprites of the actors'
 * effects (actor_fx.h) are drawn like actors after them (0x421a10), and the particles come before
 * the blended ones (0x48ca50). Not drawn: spritetypes from 5 up.
 *
 * The `.SEQ` registry is process-owned by the engine SEQ subsystem (slot 6).
 * Seq_Init here is idempotent and the render passes never shut it down; a
 * standalone test that wants a clean exit calls Seq_Shutdown itself.
 */
static void scene_draw_entities(SceneEntPass *ps)
{
    static SceneDeferred early[ENTITY_MAX_SLOTS];     /* blended, or with a shadow, by slot */
    const Map        *map = ps->map;
    const Ren_View   *view = ps->view;
    const EntityPool *pool = ps->pool;
    Scene_EntityStats *stats = ps->stats;
    Ren_DrawState ask = *ps->ds;
    SceneDeferred later[SCENE_MAX_DEFERRED];
    SceneEntPick  pick;
    int           slot, i, what, n = 0, earlies = 0, unsure = 0;

    if (Seq_Init() != SEQ_OK) {
        PAL_Log("entities: ANIMS.SEQ not loaded - runtime entities skipped");
        return;
    }
    Sprite_SetColormap(Tex_Colormap());
    Scene_FxBegin(g_dt, g_particles, scene_effect_line, ps);

    for (slot = 0; slot < ENTITY_MAX_SLOTS; slot++) {
        const Entity *e;
        uint32_t      flags;
        float         org[3], key;
        int           there = 0, blended;

        if (!Entity_IsLive(pool, slot))
            continue;
        e     = Entity_ConstAt(pool, slot);
        flags = Entity_Flags(e);
        if (stats != NULL) {
            stats->live++;
            if (flags & ENTITY_FLAG_POLYOBJ)
                stats->polyobjUnion++;
        }
        if ((flags & SCENE_FX_FLAG) != 0u &&
            (flags & (SPRITE_AF_CARRIED | SPRITE_AF_GOGGLES)) == 0u &&
            ((flags & (SPRITE_AF_NOSPRITE | SPRITE_AF_POLYOBJ)) != 0u ||
             Entity_GetInt(e, SCENE_ENT_M_SPRTYPE) <= SPRITE_TYPE_MAX)) {
            scene_run_effect(ps, slot, scene_entity_resolve(map, e, &pick) ? &pick : NULL);
            Entity_GetOrigin(e, org);
            Scene_FxSeen(slot, org);
        }
        if (!Sprite_ActorVisible(scene_warm(flags) ? flags & ~SPRITE_AF_GOGGLES : flags,
                                 Entity_GetInt(e, SCENE_ENT_M_SPRTYPE)))
            continue;
        if (!scene_entity_resolve(map, e, &pick)) {
            if (stats != NULL)
                stats->noState++;
            continue;
        }
        if (stats != NULL)
            stats->attempted++;

        blended = Sprite_ActorBlend(flags) != SPRITE_BLEND_NONE;
        if (!blended)
            there = scene_draw_entity(ps, slot, &pick, 0, slot);
        Entity_GetOrigin(e, org);
        key = org[2] + Entity_GetFloat(e, SCENE_ENT_M_HEIGHT) *
                       Entity_GetFloat(e, SCENE_ENT_M_CENTRE);
        if (blended || ((flags & SPRITE_AF_SHADOW) != 0u &&
                        (there || (flags & SPRITE_AF_SHADOW_ANY) != 0u))) {
            const int maybe = !blended && (flags & SPRITE_AF_SHADOW_ANY) == 0u && !g_chip;

            early[earlies].slot = slot;
            early[earlies].shadow = blended ? 0 : 1 + maybe;
            early[earlies++].key = key;
            unsure += maybe;
        }
    }
    /* Only an actor that can be seen has a shadow (`shadow` 2: that is not known yet). */
    if (unsure != 0 && (g_row->mem == NULL || earlies + SCENE_FX_PUFFS > SCENE_MAX_DEFERRED))
        row_draw();
    for (i = 0; i < earlies; i++)
        if (early[i].shadow != 2 || g_row->used != 0u ||
            atomic_load(&g_row->count[early[i].slot]) > 0)
            scene_defer(later, &n, early[i].slot, early[i].shadow, early[i].key);
    Scene_FxStep();
    for (i = 0; Scene_FxCount() != 0 && i < SCENE_FX_PUFFS; i++) {
        const Scene_FxPuff *p = Scene_FxPuffAt(i);

        if (!p->used)
            continue;
        if (Sprite_ActorBlend(p->flags) != SPRITE_BLEND_NONE)
            scene_defer(later, &n, ENTITY_MAX_SLOTS + i, 0, p->at[2]);
        else
            (void) scene_draw_puff(ps, i);
    }
    if (ask.zNeed != NULL)
        ask.zNeed = scene_depth_ask;
    (void) Ren_ParticleBoxes(g_particles, view, &ask, scene_particle_box, NULL);
    if (g_chip)
        scene_chip_join();                /* from here on the see-through faces are wanted */
    for (i = 0; i < n; i++) {
        float org[3];

        if (later[i].slot >= ENTITY_MAX_SLOTS) {
            const int k = later[i].slot - ENTITY_MAX_SLOTS;

            scene_clear_until(map, view, Scene_FxPuffAt(k)->at, later[i].key);
            (void) scene_draw_puff(ps, k);
            continue;
        }
        Entity_GetOrigin(Entity_ConstAt(pool, later[i].slot), org);
        what = -1;
        if (later[i].shadow == 2) {
            what = later[i].slot;

            /* A shadow that is not there does not bring on the faces behind it, either. */
            if (scene_clear_next(org, later[i].key) != NULL) {
                const int seen = row_foresee(what);

                if (seen == 0)
                    continue;
                if (seen > 0)
                    what = -1;
                else
                    row_draw();
            }
            if (what >= 0 && g_row->used == 0u && atomic_load(&g_row->count[what]) == 0)
                continue;
            if (what >= 0 && g_row->used != 0u && g_row->gate == 0u)
                g_row->gate = g_row->used;
        }
        scene_clear_until(map, view, org, later[i].key);
        if (!scene_entity_resolve(map, Entity_ConstAt(pool, later[i].slot), &pick))
            continue;
        g_rowOnly = what;
        (void) scene_draw_entity(ps, later[i].slot, &pick, later[i].shadow, ENTITY_MAX_SLOTS + i);
        g_rowOnly = -1;
    }
}

static void scene_log_entity_stats(const Scene_EntityStats *s)
{
    char msg[256];
    int  p = 0;

    if (s == NULL || !g_frame_log)
        return;
    p = scene_put_str(msg, p, "entities: live=");
    p = scene_put_int(msg, p, s->live);
    p = scene_put_str(msg, p, " resolved=");
    p = scene_put_int(msg, p, s->attempted);
    p = scene_put_str(msg, p, " drawn=");
    p = scene_put_int(msg, p, s->drawn);
    p = scene_put_str(msg, p, " noState=");
    p = scene_put_int(msg, p, s->noState);
    p = scene_put_str(msg, p, " unresolved=");
    p = scene_put_int(msg, p, s->unresolved);
    p = scene_put_str(msg, p, " loadFailed=");
    p = scene_put_int(msg, p, s->loadFailed);
    p = scene_put_str(msg, p, " polyobjUnion=");
    p = scene_put_int(msg, p, s->polyobjUnion);
    p = scene_put_str(msg, p, " overlapWithProps=");
    p = scene_put_int(msg, p, s->overlapProp);
    msg[p] = '\0';
    PAL_Log(msg);
}

/* ------------------------------------------------------------------ */
/* The world pass                                                      */
/* ------------------------------------------------------------------ */

typedef struct { int collected, drawn, textured, lit, fallback; } SceneWorldStats;

/*
 * How far away the farthest visible thing was, with room to move: the levels are stacked in
 * storeys, and the BSP hands over every one of them below the floor that hides them all. The
 * guess is only ever used on condition: scene_world_pass finds out whether every pixel ended
 * up nearer. 0 = no guess: after a frame with open pixels (sky, void), or on a new map.
 */
static struct { const Map *map; uint32_t sig; float depth; } g_far;

static float scene_far_guess(const Map *map)
{
    return (g_far.map == map && g_far.sig == s_munge_map_sig) ? g_far.depth : 0.0f;
}

/*
 * Collect and draw the opaque faces. Returns 0 when `far` (0 = no limit) turned out too near:
 * a pixel is still open, or was drawn at that depth or beyond, so something that was left out
 * may belong there. Otherwise what was left out lies behind every pixel. st->collected is -1
 * on an error.
 */
static int scene_world_pass(const Map *map, const Ren_View *view, Ren_DrawState *ds, float far,
                            SceneWorldStats *st)
{
    static ProjCover     cover;         /* ~94 KB: not on a console stack */
    const Ren_Vec3       eye = view->origin;
    Ren_ScreenVert       sv[PROJ_MAX_SCREEN_VERTS];
    WorldFace           *collected;
    SceneTex            *cache;
    const World_Subtree *sub;
    int                  collectedCount, stopOut = 0;
    int                  i, was, depth, subs, world = 0, skip = 0;

    memset(st, 0, sizeof *st);
    st->collected = -1;
    g_clear.world.count = g_clear.brush.count = g_clear.cut.count = 0;
    g_clearNext = 0;
    /* --- collect the world faces ----------------------------------------- */
    collected = scene_face_list(map->faceCount);
    if (collected == NULL)
        return 1;

    World_SetFarLimit(far);
    collectedCount = World_CollectFaces(view, &eye, map, collected,
                                        (int)map->faceCount, SCENE_FACE_CAP, &stopOut);
    World_SetFarLimit(0.0f);
    if (collectedCount < 0)
        return 1;

    subs = World_Subtrees(&sub);
    if (g_face_merge != NULL) {
        const float at[3] = { eye.x, eye.y, eye.z };
        collectedCount = g_face_merge(map, at, collected, collectedCount,
                                      (int)map->faceCount);
    }

    /* --- per-textureId cache, kept across frames ------------------------- */
    cache = scene_tex_cache_ensure(map);
    if (map->textureCount > 0u && cache == NULL)
        return 1;
    st->collected = collectedCount;

    /* --- draw opaque faces near-to-far through the coverage buffer: the same picture as
     * the painter's order, but hidden faces cost neither pixels nor a texture bake; the
     * other outlines are kept for the sprites' depth ----------------------------------- */
    was = Prof_Enter(PROF_FACES);
    if (!Proj_CoverInit(&cover, view->width, view->height)) {
        st->collected = -1;
        Prof_Leave(was);
        return 1;
    }
    depth = scene_depth_clear(view->width, view->height);
    if (depth)
        cover.far = &g_depth->far;
    late_begin(ds, &cover);
    for (i = 0; i < collectedCount && (depth || cover.openRows > 0); i++) {
        const MapFace *face;
        Ren_Texture    tex;
        uint8_t        onePixel;
        int            n;

        face = collected[i].face;
        if (face == NULL)
            continue;
        /* Whole subtrees go at once when their box is hidden. A brush merged into the
         * stretch is not part of the subtree and is looked at as usual. */
        if (!collected[i].brush) {
            for (; subs > 0 && sub->first <= world; sub++, subs--)
                if (skip == 0 && sub->first == world && depth &&
                    scene_box_hidden(view, sub->box))
                    skip = sub->count;
            world++;
            if (skip > 0) {
                skip--;
                continue;
            }
        }
        if (scene_clear_note(map, cache, &collected[i]))
            continue;                   /* drawn later, see g_clear */

        n = Proj_FaceShape(view, face, sv, PROJ_MAX_SCREEN_VERTS);
        if (n < 3 || scene_offscreen(sv, n))
            continue;                   /* behind near plane / degenerate / off the frame */
        if (depth && !scene_depth_face(sv, n))
            continue;                   /* behind everything drawn so far */
        if (cover.openRows == 0 || !Proj_FaceVisible(sv, n, &cover))
            continue;                   /* covers no open pixel: skip texture + bake */
        n = Proj_FaceAgain(view, face, sv, PROJ_MAX_SCREEN_VERTS);
        if (n < 3)
            continue;

        if (face->textureId < map->textureCount) {
            uint8_t  *owned;
            const int inner = Prof_Enter(PROF_BAKE);
            const int kind = scene_face_texels(map, cache, face, sv, n, &tex, &owned);

            if (kind != 0) {
                (void)Prof_Enter(PROF_SPANS);
                late_draw(ds, &tex, sv, n, &cover);
                if (owned != NULL)
                    late_wait();
                PAL_Mem_Free(owned);
                st->lit += kind == 2;
                st->textured++;
                st->drawn++;
                Prof_Leave(inner);
                continue;
            }
            Prof_Leave(inner);
        }

        /* Unresolvable texture (or a purge): flat colour so geometry still shows. */
        onePixel = scene_face_color(face->textureId);
        Ren_TextureInit(&tex, &onePixel, 1, 1, 1);
        late_draw(ds, &tex, sv, n, &cover);
        late_wait();                      /* for `onePixel` */
        st->fallback++;
        st->drawn++;
    }

    (void) Prof_Enter(PROF_SPANS);
    if (g_late != NULL)
        g_late->world = 0;
    if (!g_leave)
        late_end();
    Prof_Leave(was);
    g_far.map = map;
    g_far.sig = s_munge_map_sig;
    g_far.depth = 0.0f;
    if (!depth || cover.openRows != 0 || !(g_depth->far.all > 0.0f))
        return far == 0.0f;
    {
        const float farthest = 1.0001f / g_depth->far.all;

        g_far.depth = farthest * 1.25f + 64.0f;
        return far == 0.0f || farthest < far;
    }
}

/* --- loading ahead --------------------------------------------------------
 * A sheet or texture is loaded when it is first drawn, which on a console with a slow card
 * is a visible stop in the middle of a fight. So the first frame of a level loads what the
 * level is going to need: every texture of the map, the sheets of the actors that are there
 * with all their animations, and those of blood, shots and debris. Nothing depends on it:
 * whatever is missing here is loaded on demand as before.
 *
 * PORT DECISION: ANIMS.SEQ does not say which animations belong together, but its names do:
 * "security_walk", "security_death_1". An animation's family is its name up to the first
 * '_'; a family with a "death" in it is a character, and only those are loaded whole.
 * (Props, "d_", "x_", share a prefix and nothing else.) */
#ifndef SCENE_PRELOAD
#define SCENE_PRELOAD 1
#endif

#define SCENE_FAMILIES 128
/* Leave this much of the zone for the rest of the level. */
#define SCENE_PRELOAD_ZONE_FREE (1024u * 1024u)

typedef struct {
    const char *name;            /* not terminated: up to its first '_' */
    uint8_t     character, live;
} SceneFamily;

static int scene_family_length(const char *name)
{
    int n = 0;
    while (name[n] != '\0' && name[n] != '_')
        n++;
    return n;
}

static int scene_same_family(const char *a, const char *b)
{
    int i, n = scene_family_length(a);

    if (n == 0 || n != scene_family_length(b))
        return 0;
    for (i = 0; i < n; i++)
        if ((a[i] | 32) != (b[i] | 32))
            return 0;
    return 1;
}

static int scene_begins_with(const char *name, const char *lower)
{
    for (; *lower != '\0'; name++, lower++)
        if (*name != *lower && (*name | 32) != *lower)
            return 0;
    return 1;
}

/* Every sheet one animation draws from. 0 = the sheet budget is used up. */
static int scene_preload_state(int state)
{
    SeqFrame fr;
    char     path[128];
    int      at, steps, last = -2;

    if (!Seq_StartFrameForState(state, &at))
        return 1;
    for (steps = 0; steps < 64 && at >= 0 && Seq_FrameAt(at, &fr); steps++, at = fr.next) {
        if (fr.sfdNameIndex == last)
            continue;
        last = fr.sfdNameIndex;
        if (Seq_SfdPath(&fr, path, sizeof path) == SEQ_OK && !Sprite_Preload(last, path))
            return 0;
    }
    return 1;
}

static void scene_preload_sheets(const EntityPool *pool)
{
    static const char *const effects[] = {      /* names begin with one of these */
        "pulp_", "spurt_", "muzzle_", "chunks_", "proj_", "fx_", "x_bloodpool", "x_creature_blood",
        "x_enemy_backpack", "smoke_", "explosion_", "fire_" };
    SceneFamily fam[SCENE_FAMILIES];
    int         i, k, nfam = 0;
    const int   states = Seq_AnimCount();

    for (i = 0; i < states; i++) {
        const char *name = Seq_AnimName(i), *p;
        for (k = 0; k < nfam && !scene_same_family(fam[k].name, name); k++)
            ;
        if (k == SCENE_FAMILIES)
            continue;
        if (k == nfam) {
            fam[k].name = name;
            fam[k].character = fam[k].live = 0;
            nfam++;
        }
        for (p = name; *p != '\0' && !fam[k].character; p++)
            fam[k].character = (uint8_t)(strncmp(p, "death", 5) == 0);
    }
    /* What is on show now, then the characters among it, then the effects. */
    for (i = 0; i < ENTITY_MAX_SLOTS; i++) {
        const Entity *e = Entity_ConstAt(pool, i);
        const int     state = Entity_IsPresent(e) ? Entity_GetInt(e, SCENE_ENT_M_STATE) : 0;
        if (state <= 0 || state >= states || Entity_HasFlag(e, ENTITY_FLAG_POLYOBJ))
            continue;
        if (!scene_preload_state(state))
            return;
        for (k = 0; k < nfam; k++)
            if (scene_same_family(fam[k].name, Seq_AnimName(state)))
                fam[k].live = 1;
    }
    for (k = 0; k < nfam; k++)
        for (i = 0; fam[k].live && fam[k].character && i < states; i++)
            if (scene_same_family(fam[k].name, Seq_AnimName(i)) && !scene_preload_state(i))
                return;
    for (k = 0; k < (int)(sizeof effects / sizeof effects[0]); k++)
        for (i = 0; i < states; i++)
            if (scene_begins_with(Seq_AnimName(i), effects[k]) && !scene_preload_state(i))
                return;
}

static void scene_preload(const Map *map, const EntityPool *pool)
{
    SceneTex *cache;
    ZoneStats zone;
    uint32_t  i;
    int       n = 0, loaded = 0;
    char      msg[128];
    const int t0 = PAL_Time_Milliseconds();

    if (g_aheadMap == map && g_aheadSig == s_munge_map_sig)
        return;
    g_aheadMap = map;
    g_aheadSig = s_munge_map_sig;
    cache = scene_tex_cache_ensure(map);
    /* The chip has its own copies: here they would only fill the zone, and crowd out what else lives there. */
    for (i = 0; cache != NULL && !Gpu_On() && i < map->textureCount; i++) {
        Zone_Avail(Zone_Current(), &zone);
        if (zone.freeBytes < SCENE_PRELOAD_ZONE_FREE)
            break;
        scene_try_load(map, &cache[i], (uint16_t)i);
        loaded += cache[i].tex != NULL;
    }
    scene_preload_sheets(pool);
    Zone_Avail(Zone_Current(), &zone);
    n = scene_put_str(msg, n, "SCENE: loaded ahead: ");
    n = scene_put_int(msg, n, loaded);
    n = scene_put_str(msg, n, " of ");
    n = scene_put_int(msg, n, (int)map->textureCount);
    n = scene_put_str(msg, n, " textures (zone ");
    n = scene_put_int(msg, n, (int)(zone.freeBytes >> 10));
    n = scene_put_str(msg, n, " KB free), sheets ");
    n = scene_put_int(msg, n, (int)(Sprite_CacheBytes() >> 10));
    n = scene_put_str(msg, n, " KB, ");
    n = scene_put_int(msg, n, PAL_Time_Milliseconds() - t0);
    n = scene_put_str(msg, n, " ms");
    msg[n] = '\0';
    PAL_Log(msg);
}

static int scene_chip_late(const MapFace *face, void *unused)
{
    (void) unused;
    return scene_faces_add(&g_clear.world, face);
}

/* The picture by way of the GPU renderer: the same things in the same order, without a pixel. Returns
 * the number of faces, -1 on an error. */
static int scene_render_chip(const Map *map, const Ren_View *view, const EntityPool *pool, uint8_t *fb,
                             int *facesDrawn)
{
    GpuLight        light[SCENE_LIGHTS];
    Ren_Framebuffer framebuf;
    Ren_DrawState   ds;
    SceneEntPass    ents;
    SceneTex       *cache;
    WorldFace      *collected = scene_face_list(map->faceCount);
    int             n = 0, i, kept = 0, was;

    if (collected == NULL)
        return -1;
    cache = scene_tex_cache_ensure(map);
    if (cache == NULL)
        return -1;
    was = Prof_Enter(PROF_BEGIN);
    Gpu_Begin(map, s_munge_map_sig, view, light, scene_lights_chip(map, pool, light),
              scene_liquid_elapsed >= 0.0f ? scene_liquid_elapsed : scene_anim_elapsed);
    Prof_Leave(was);
    g_clear.world.count = g_clear.brush.count = g_clear.cut.count = 0;
    g_clearNext = 0;
    was = Prof_Enter(PROF_WALK);
    World_CullView(view);
    if (g_brush_faces != NULL) {
        const float at[3] = { view->origin.x, view->origin.y, view->origin.z };

        n = g_brush_faces(map, at, collected, (int) map->faceCount);
    }
    for (i = 0; i < n; i++)
        if (collected[i].face != NULL && !scene_clear_note(map, cache, &collected[i]))
            collected[kept++] = collected[i];
    (void) Prof_Enter(PROF_FACES);
    g_chip = 1;
    scene_clear_cuts(map, view);          /* the depth sorts them; before, for they may want textures (Gpu_Static) */
    Gpu_Static(scene_chip_late, NULL, collected, kept);
    (void) Prof_Enter(PROF_SPRITES);
    Ren_FramebufferBind(&framebuf, fb, view->width, view->width, view->height);
    Ren_DrawStateInit(&ds, &framebuf);
    memset(&ents, 0, sizeof ents);
    ents.map = map;
    ents.ds = &ds;
    ents.view = view;
    ents.pool = pool;
    if (pool != NULL)
        scene_draw_entities(&ents);
    scene_chip_join();                    /* without actors nobody has */
    scene_clear_until(map, view, NULL, 0.0f);
    g_chip = 0;
    Gpu_End();
    Prof_Leave(was);
    if (facesDrawn != NULL)
        *facesDrawn = Gpu_Stats()->faces;
    return Gpu_Stats()->faces;
}

static int scene_render_frame(const Map *map, int w, int h, uint8_t *fb,
                        int *facesDrawn, const Scene_Camera *override,
                        const Scene_ActorSprite *actors, int actorCount,
                        const EntityPool *pool, Scene_EntityStats *stats)
{
    Ren_View        view;
    Ren_Camera      cam;
    Ren_Framebuffer framebuf;
    Ren_DrawState   ds;
    Ren_Vec3        camPos;
    SceneWorldStats world;
    SceneEntPass    ents;
    int             spritesDrawn = 0;
    int             actorDrawn = 0;
    int             was;

    if (facesDrawn)
        *facesDrawn = 0;
    if (!map || !fb || w <= 0 || h <= 0)
        return -1;
    if (map->faceCount == 0u || map->bspCount == 0u)
        return 0;                       /* nothing to traverse */

    was = Prof_Enter(PROF_WALK);
    g_frameNo++;
    /* Reuse baked surfaces across live frames; flushed on map/colormap change. */
    scene_munge_cache_ensure(map, Tex_Colormap());
    scene_lights_collect(pool);
    scene_clock(map);
    scene_dimmers_run(map);
    if (SCENE_PRELOAD && pool != NULL)
        scene_preload(map, pool);

    /* --- camera ----------------------------------------------------------
     * With an explicit pose (the --camera override), the eye and the angles are
     * the caller's, converted from degrees exactly as the engine converts a
     * spawn actor's `angle`/`pitch`/`roll` key values. Nothing else in this
     * function changes between the default and the overridden path.
     *
     * Otherwise: outside the AABB, looking along the smallest half-extent.
     * Choosing the view axis as the axis of the map's smallest half-extent puts
     * the two larger extents across the frame, so the level fills the image
     * whatever its shape (a wide flat level is seen top-down, a tall one from
     * the side). The eye sits just outside that face and looks toward the
     * centre; yaw/pitch follow r3d.h's forward = (cos p cos y, cos p sin y,
     * sin p). */
    if (override != NULL) {
        camPos    = Ren_V3(override->origin[0], override->origin[1],
                           override->origin[2]);
        cam.yaw   = override->yawDeg   * SCENE_DEG2RAD;
        cam.pitch = override->pitchDeg * SCENE_DEG2RAD;
        cam.roll  = override->rollDeg  * SCENE_DEG2RAD;
    } else {
        float hx = 0.5f * (map->worldMaxs[0] - map->worldMins[0]);
        float hy = 0.5f * (map->worldMaxs[1] - map->worldMins[1]);
        float hz = 0.5f * (map->worldMaxs[2] - map->worldMins[2]);
        float cx = 0.5f * (map->worldMins[0] + map->worldMaxs[0]);
        float cy = 0.5f * (map->worldMins[1] + map->worldMaxs[1]);
        float cz = 0.5f * (map->worldMins[2] + map->worldMaxs[2]);
        float cross, d;
        int   axis;

        if (hx <= hy && hx <= hz) { axis = 0; cross = (hy > hz) ? hy : hz; }
        else if (hy <= hz)        { axis = 1; cross = (hx > hz) ? hx : hz; }
        else                      { axis = 2; cross = (hx > hy) ? hx : hy; }

        d = 1.3f * cross;                 /* margin so the cross-section fits */
        if (!(d > 1.0f))
            d = 64.0f;                    /* degenerate-AABB guard */

        if (axis == 0) {                  /* look +X from the -X face */
            cam.yaw = 0.0f;               cam.pitch = 0.0f;
            camPos = Ren_V3(map->worldMins[0] - d, cy, cz);
        } else if (axis == 1) {           /* look +Y from the -Y face */
            cam.yaw = SCENE_PI * 0.5f;    cam.pitch = 0.0f;
            camPos = Ren_V3(cx, map->worldMins[1] - d, cz);
        } else {                          /* look -Z (plan view) from above */
            cam.yaw = 0.0f;               cam.pitch = -SCENE_PI * 0.5f;
            camPos = Ren_V3(cx, cy, map->worldMaxs[2] + d);
        }
        cam.roll = 0.0f;                  /* the axis poses are upright */
    }

    View_Setup(&view, w, h);
    cam.origin = camPos;
    /* Vertical FOV: the scene default (the engine's pinned vpFov 1.5 / 58.72
     * deg) unless the explicit camera carries an override (fovDeg > 0). This is
     * the only projection quantity the override can change; --fov exists so the
     * FOV can still be swept against the reference frame. */
    View_SetCamera(&view, &cam,
                   (override != NULL && override->fovDeg > 0.0f)
                       ? override->fovDeg * SCENE_DEG2RAD
                       : SCENE_FOVY_RAD);
    /* Proj_Face reads the eye from view.origin (set above); set the projection
     * lane's per-frame origin too so the two cannot drift. */
    Proj_SetCameraOrigin(camPos);

    if (Gpu_On() && stats == NULL && actorCount == 0) {
        int drawn;

        Gpu_FitView(&view);
        drawn = scene_render_chip(map, &view, pool, fb, facesDrawn);
        Prof_Leave(was);
        return drawn;
    }

    /* --- framebuffer + draw state over the caller's buffer --------------- */
    Ren_FramebufferBind(&framebuf, fb, w, w, h);
    memset(fb, 0, (size_t) w * (size_t) h);
    Ren_DrawStateInit(&ds, &framebuf);

    /* --- the world ------------------------------------------------------- */
    g_baked = 0u;
    /* `far` is a guess from the last frame: what lies beyond is not even collected. The pass
     * checks it, and a frame for which it does not hold is drawn again without. */
    if (scene_world_pass(map, &view, &ds, scene_far_guess(map), &world) == 0) {
        late_end();
        memset(fb, 0, (size_t) w * (size_t) h);
        (void) scene_world_pass(map, &view, &ds, 0.0f, &world);
    }
    if (world.collected < 0) {
        Prof_Leave(was);
        return -1;
    }

    Prof_Leave(was);
    was = Prof_Enter(PROF_SPRITES);
    /* --- world-actor def_sprite pass (after the opaque world) ------------ */
    spritesDrawn = scene_draw_sprites(map, &ds, &view);

    /* --- runtime sprite actors (player/enemy billboards), after the props -- */
    actorDrawn = scene_draw_actors(&ds, &view, actors, actorCount);
    if (actorCount > 0) {
        char msg[96];
        int  p = 0;
        p = scene_put_str(msg, p, "actor: ");
        p = scene_put_int(msg, p, actorDrawn);
        p = scene_put_str(msg, p, "/");
        p = scene_put_int(msg, p, actorCount);
        p = scene_put_str(msg, p, " sprite actors drawn");
        msg[p] = '\0';
        PAL_Log(msg);
    }

    /* --- runtime entities from the engine's pool, last (painter order) ----- */
    ents.map = map;
    ents.ds = &ds;
    ents.view = &view;
    ents.pool = pool;
    ents.stats = stats;
    ents.verbose = scene_sprites_verbose();
    row_begin(&ds);
    scene_clear_cuts(map, &view);
    scene_entity_stats_reset(stats);
    if (pool != NULL)
        scene_draw_entities(&ents);
    scene_clear_until(map, &view, NULL, 0.0f);
    if (!g_leave)
        scene_draw_now();
    scene_record_drawn(&ents);
    if (pool != NULL)
        scene_log_entity_stats(stats);

    Prof_Leave(was);

    if (facesDrawn)
        *facesDrawn = world.drawn;
    scene_log_summary(world.collected, World_LastStats()->opaqueEmitted, world.drawn,
                      world.textured, world.lit, world.fallback, spritesDrawn);
    return world.drawn;
}

static int scene_render(const Map *map, int w, int h, uint8_t *fb, int *facesDrawn,
                        const Scene_Camera *override, const Scene_ActorSprite *actors, int actorCount,
                        const EntityPool *pool, Scene_EntityStats *stats)
{
    int drawn;

    if (stats != NULL || scene_sprites_verbose())
        g_leave = 0;                  /* they count pixels */
    row_draw();                           /* only if nobody asked for Scene_RowBands */
    row_turn();
    g_over.from = g_over.next;
    g_over.to = s_munge_stamp;
    Tex_OnChange(scene_draw_now);
    Sprite_OnDrop(scene_draw_now);
    (void) scene_map_signature(map);
    g_sig.keep = 1;
    drawn = scene_render_frame(map, w, h, fb, facesDrawn, override, actors, actorCount, pool, stats);
    g_sig.keep = 0;
    return drawn;
}

int Scene_RenderMapToIndex8(const Map *map, int w, int h, uint8_t *fb, int *facesDrawn)
{
    return scene_render(map, w, h, fb, facesDrawn, NULL, NULL, 0, NULL, NULL);
}

int Scene_RenderMapToIndex8Camera(const Map *map, int w, int h, uint8_t *fb,
                                  int *facesDrawn, const Scene_Camera *cam)
{
    return scene_render(map, w, h, fb, facesDrawn, cam, NULL, 0, NULL, NULL);
}

int Scene_RenderMapToIndex8Actors(const Map *map, int w, int h, uint8_t *fb,
                                  int *facesDrawn, const Scene_Camera *cam,
                                  const Scene_ActorSprite *actors,
                                  int actorCount)
{
    return scene_render(map, w, h, fb, facesDrawn, cam, actors, actorCount,
                        NULL, NULL);
}

int Scene_RenderMapToIndex8Entities(const Map *map, int w, int h, uint8_t *fb,
                                    int *facesDrawn, const Scene_Camera *cam,
                                    const Scene_ActorSprite *actors,
                                    int actorCount,
                                    const struct EntityPool *pool,
                                    Scene_EntityStats *outStats)
{
    return scene_render(map, w, h, fb, facesDrawn, cam, actors, actorCount,
                        pool, outStats);
}

/* ------------------------------------------------------------------ */
/* Renderer option sinks (see scene.h). Minimal store of the pinned    */
/* renderer globals the Video-menu type-4 callbacks write; the consumers */
/* are not ported, so nothing here acts on them.                        */
/* ------------------------------------------------------------------ */

static float g_blit_force_on  = 0.0f;   /* DAT_0069920c */
static float g_blit_force_off = 1.0f;   /* DAT_006991cc (retail AUTO default) */
static float g_screen_scale   = 1.0f;   /* DAT_006bc5d4 (init 1.0 at :114908) */
static float g_screen_nudge   = 0.0f;   /* DAT_006b8068 */
static int   g_screen_flags   = -1;     /* last 0x41d8c0 request */
static int   g_screen_index   = 6;      /* last Screen Size index (1.0 at init) */

void Scene_SetBlitOverlays(int index)
{
    switch (index) {
    case 0: g_blit_force_on = 0.0f; g_blit_force_off = 1.0f; break; /* AUTO */
    case 1: g_blit_force_on = 1.0f; g_blit_force_off = 0.0f; break; /* ON   */
    case 2: g_blit_force_on = 0.0f; g_blit_force_off = 0.0f; break; /* OFF  */
    default: break;
    }
}

void Scene_GetBlitOverlays(float *force_on, float *force_off)
{
    if (force_on != NULL)  *force_on  = g_blit_force_on;
    if (force_off != NULL) *force_off = g_blit_force_off;
}

int Scene_BlitOverlayIndex(void)
{
    if (g_blit_force_off != 0.0f)
        return 0;
    return (g_blit_force_on != 0.0f) ? 1 : 2;
}

int Scene_BlitOverlayDecision(void)
{
    if (g_blit_force_off <= 0.5f)
        return (g_blit_force_on > 0.5f) ? 1 : 0;
    return -1;   /* AUTO: defer to auto-detect (:134383/:134560) */
}

void Scene_SetScreenSize(int index)
{
    static const float k_scale[7] = { 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.0f };
    float s;

    if (index < 0 || index > 6)
        return;
    g_screen_index = index;
    s = k_scale[index];
    if (index == 5)
        g_screen_flags = 1;             /* 0x41d8c0(1) */
    else if (index == 6)
        g_screen_flags = 0;             /* 0x41d8c0(0) */
    if (s < g_screen_scale)
        g_screen_nudge = -0.8f;         /* 0xbf4ccccd */
    else if (s > g_screen_scale)
        g_screen_nudge = 0.8f;          /* 0x3f4ccccd */
    g_screen_scale = s;
}

int Scene_ScreenSizeIndex(void)    { return g_screen_index; }
float Scene_ScreenScale(void)      { return g_screen_scale; }
float Scene_ScreenScaleNudge(void) { return g_screen_nudge; }
int   Scene_ScreenSizeFlags(void)  { return g_screen_flags; }
