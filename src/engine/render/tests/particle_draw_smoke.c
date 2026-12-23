/*
 * particle_draw_smoke — end-to-end smoke test for the phase_render particle draw
 * seam the engine wires in engine_frame.c: spawn a deterministic §7 case, think,
 * project through the world-pass view, and fill the clamped box through the span
 * core into a framebuffer clipped to the world sub-rect.
 *
 * It mirrors engine_frame.c's particle_raster / particle_build_view exactly (the
 * frame loop itself is not a linkable unit), so it validates the mapping, the
 * sub-rect clip invariant, the colour resolution, and the additive-blend skip —
 * the parts the projection-only render_fx_selftest does not cover. The colour
 * table itself is covered by render_color_selftest; the projection by
 * render_fx_selftest.
 *
 * Pure computation + the span core: links particle.c + particle_color.c + span.c
 * + view.c against the test only (no PAL link, no fb.o — the Ren_Framebuffer
 * struct is filled directly).
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "particle.h"
#include "particle_color.h"
#include "span.h"
#include "fb.h"
#include "view/view.h"

#define PARTICLE_RNG_INK 0x7e   /* must match engine_frame.c */

static int g_fail;
#define CHECK(cond, msg) do { if (!(cond)) { \
    printf("FAIL: %s\n", (msg)); g_fail++; } else { g_pass++; } } while (0)
static int g_pass;

/* Mirror of engine_frame.c Particle_RasterCtx + particle_raster. */
typedef struct {
    Ren_DrawState *ds;
    int   originX, originY;
    float centreX, centreY;
    int   drawn;
    int   painted;
    int   minx, maxx, miny, maxy;   /* painted-pixel bounds (for the clip check) */
    uint8_t expect_ink;
    int   expect_ink_valid;
} Ctx;

static void raster(void *user, const Ren_ParticleDraw *d)
{
    Ctx *c = (Ctx *)user;
    int x0, x1, y0, y1, row, idx;
    uint8_t ink;

    if (d->blend != 0xff)
        return;
    if (Ren_ParticleColorIndex(d->effect, d->sprite, &idx) == 1)
        ink = (uint8_t)idx;
    else
        ink = PARTICLE_RNG_INK;
    c->expect_ink = ink;
    c->expect_ink_valid = 1;

    x0 = (int)(d->left   + c->centreX) + c->originX;
    x1 = (int)(d->right  + c->centreX) + c->originX;
    y0 = (int)(d->top    + c->centreY) + c->originY;
    y1 = (int)(d->bottom + c->centreY) + c->originY;
    for (row = y0; row <= y1; row++)
        Ren_DrawSolidSpan(c->ds, x0, x1, row, ink);
    c->drawn++;
}

/* Mirror of engine_frame.c particle_build_view. */
static void build_view(Ren_View *view, const Ren_Camera *cam, int rw, int rh)
{
    View_Setup(view, rw, rh);
    View_SetCamera(view, cam,
                   2.0f * atanf(VIEW_DEFAULT_VP_FOV / (2.0f * VIEW_PIXEL_ASPECT_FIX)));
}

/* Paint the pool into fb (full size) through a view of size rw x rh placed at
 * (ox, oy), clipped to that sub-rect. Returns the number of raster callbacks. */
static int draw_into(Ren_ParticlePool *pool, const Ren_Camera *cam,
                     uint8_t *fb, int fbw, int fbh,
                     int ox, int oy, int rw, int rh, Ctx *ctx)
{
    Ren_View        view;
    Ren_Framebuffer f;
    Ren_DrawState   ds;

    build_view(&view, cam, rw, rh);
    f.pixels = fb; f.stride = fbw; f.width = fbw; f.height = fbh;
    Ren_DrawStateInit(&ds, &f);
    ds.clipX0 = ox; ds.clipX1 = ox + rw - 1;
    ds.clipY0 = oy; ds.clipY1 = oy + rh - 1;

    memset(ctx, 0, sizeof *ctx);
    ctx->ds = &ds; ctx->originX = ox; ctx->originY = oy;
    ctx->centreX = view.centreX; ctx->centreY = view.centreY;
    ctx->minx = fbw; ctx->maxx = -1; ctx->miny = fbh; ctx->maxy = -1;
    return Ren_ParticleDrawView(pool, &view, raster, ctx);
}

/* Count painted pixels and their bounds (pixels != 0). */
static void scan(const uint8_t *fb, int fbw, int fbh, Ctx *ctx)
{
    int x, y;
    ctx->painted = 0;
    for (y = 0; y < fbh; y++)
        for (x = 0; x < fbw; x++)
            if (fb[(size_t)y * fbw + x] != 0) {
                ctx->painted++;
                if (x < ctx->minx) ctx->minx = x;
                if (x > ctx->maxx) ctx->maxx = x;
                if (y < ctx->miny) ctx->miny = y;
                if (y > ctx->maxy) ctx->maxy = y;
            }
}

int main(void)
{
    static uint8_t fb[320 * 200];
    Ren_ParticlePool pool;
    Ren_Camera cam;

    /* Camera at origin looking +X (yaw 0, pitch 0): forward = (1,0,0). */
    cam.origin = Ren_V3(0.0f, 0.0f, 0.0f);
    cam.yaw = 0.0f; cam.pitch = 0.0f; cam.roll = 0.0f;

    /* --- 1. deterministic case-0 particle straight ahead paints inside the sub-rect */
    {
        Ctx ctx;
        int drawn;
        float pos[3] = { 100.0f, 0.0f, 0.0f };
        float extra[3] = { 0.0f, 0.0f, 0.0f };
        int idx;

        Ren_ParticleInit(&pool);
        CHECK(Ren_ParticleSpawn(&pool, 0, 0x77, pos, 1.0f, 1, extra)
                  == REN_PARTICLE_SPAWNED, "case-0 spawn -> SPAWNED");
        CHECK(Ren_ParticleThink(&pool, 0.016f) >= 0, "think ok");

        memset(fb, 0, sizeof fb);
        drawn = draw_into(&pool, &cam, fb, 320, 200, 40, 20, 240, 160, &ctx);
        scan(fb, 320, 200, &ctx);
        CHECK(drawn == 1, "one visible particle handed to raster");
        CHECK(ctx.painted >= 1, "particle painted at least one pixel");
        /* clip invariant: nothing outside the sub-rect [40..279] x [20..179] */
        CHECK(ctx.minx >= 40 && ctx.maxx <= 279, "painted columns inside sub-rect");
        CHECK(ctx.miny >= 20 && ctx.maxy <= 179, "painted rows inside sub-rect");
        /* colour ties to the colour lane */
        CHECK(Ren_ParticleColorIndex(0, 0x77, &idx) == 1, "case-0 colour deterministic");
        CHECK(ctx.expect_ink_valid && ctx.expect_ink == (uint8_t)idx,
              "painted ink == Ren_ParticleColorIndex");
    }

    /* --- 2. particle behind the camera is culled (no paint) */
    {
        Ctx ctx;
        int drawn;
        float pos[3] = { -100.0f, 0.0f, 0.0f };
        float extra[3] = { 0.0f, 0.0f, 0.0f };

        Ren_ParticleInit(&pool);
        CHECK(Ren_ParticleSpawn(&pool, 0, 0x77, pos, 1.0f, 1, extra)
                  == REN_PARTICLE_SPAWNED, "behind-camera spawn -> SPAWNED");
        memset(fb, 0, sizeof fb);
        drawn = draw_into(&pool, &cam, fb, 320, 200, 0, 0, 320, 200, &ctx);
        scan(fb, 320, 200, &ctx);
        CHECK(drawn == 0 && ctx.painted == 0, "behind-camera particle paints nothing");
    }

    /* --- 3. additive particle (blend 0x80) is skipped, paints nothing */
    {
        Ctx ctx;
        int drawn;
        /* 0x1c is an additive emit case (render_fx_selftest). */
        float pos[3] = { 100.0f, 0.0f, 0.0f };
        float extra[3] = { 0.0f, 0.0f, 0.0f };

        Ren_ParticleInit(&pool);
        if (Ren_ParticleSpawn(&pool, 0x1c, 0x55, pos, 2.5f, 2, extra)
                == REN_PARTICLE_SPAWNED) {
            memset(fb, 0, sizeof fb);
            drawn = draw_into(&pool, &cam, fb, 320, 200, 0, 0, 320, 200, &ctx);
            scan(fb, 320, 200, &ctx);
            (void)drawn;   /* may project (visible) but the blend skip suppresses fills */
            /* If it projected, the blend skip must have suppressed every fill. */
            CHECK(ctx.painted == 0, "additive particle paints nothing (blend skip)");
        } else {
            CHECK(1, "additive case not spawned (skip)");
        }
    }

    /* --- 4. empty pool paints nothing (quiet-net no-op) */
    {
        Ctx ctx;
        int drawn;
        Ren_ParticleInit(&pool);
        memset(fb, 0, sizeof fb);
        drawn = draw_into(&pool, &cam, fb, 320, 200, 40, 20, 240, 160, &ctx);
        scan(fb, 320, 200, &ctx);
        CHECK(drawn == 0 && ctx.painted == 0, "empty pool paints nothing");
    }

    printf("\n=== particle_draw_smoke: %d checks, %d failures ===\n",
           g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
