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
 * FLAT-SHADE METHOD. Proj_DrawFace paints a fixed PROJ_SOLID_COLOR when its
 * `tex` argument is NULL, which would make the whole image one colour. To get a
 * per-face colour without touching project.c, each face is drawn through a 1x1
 * Ren_Texture whose single texel is that face's colour: Ren_TextureInit gives a
 * 1x1 surface the raw last-texel clamp (0xFFFF), so Ren_DrawTexturedSpan clamps
 * every u/v into [0,0xFFFF] and (u>>16) is always 0 — every pixel samples texel
 * 0, i.e. the face colour. This reuses the projection lane's tested scan
 * conversion instead of duplicating an edge walker in this lane, which is the
 * simpler of the two options the brief offered.
 *
 * The face colour is `1 + textureId % 255`, so it is never index 0 (the cleared
 * background) and different textures land on different palette slots.
 *
 * Platform surface: PAL_Mem_Alloc / PAL_Mem_Free only. No libc, no libm.
 */
#include "scene.h"

#include "pal.h"

#include "render/r3d.h"
#include "render/fb.h"
#include "render/span.h"
#include "render/view/view.h"
#include "render/world/world.h"
#include "render/project/project.h"

/* Full vertical field of view, radians (90 degrees). A wide interior view. */
#define SCENE_FOVY_RAD 1.5707963f

/* pi, for the yaw/pitch axis poses (no <math.h> in this object). */
#define SCENE_PI 3.14159265358979f

/* Generous per-frame face cap handed to World_CollectFaces. The output array is
 * sized to map->faceCount (the true upper bound: the agree/disagree lists tile
 * each world face exactly once), so this only mirrors the original's stop flag
 * and never truncates shipped maps. */
#define SCENE_FACE_CAP 1000000

/* Flat-shade palette index for a face: never 0 (the cleared background). */
static uint8_t scene_face_color(uint16_t textureId)
{
    return (uint8_t)(1u + (textureId % 255u));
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

static void scene_log_summary(int collected, int opaque, int drawn)
{
    char        msg[128];
    int         p = 0;
    const char *s;

    s = "scene: collected=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(collected < 0 ? 0 : collected));
    s = " opaque=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(opaque < 0 ? 0 : opaque));
    s = " drawn=";
    while (*s) msg[p++] = *s++;
    p = scene_put_uint(msg, p, (unsigned)(drawn < 0 ? 0 : drawn));
    msg[p] = '\0';
    PAL_Log(msg);
}

int Scene_RenderMapToIndex8(const Map *map, int w, int h, uint8_t *fb, int *facesDrawn)
{
    Ren_View        view;
    Ren_Camera      cam;
    Ren_Framebuffer framebuf;
    Ren_DrawState   ds;
    Ren_Vec3        camPos;
    Ren_ScreenVert  sv[PROJ_MAX_SCREEN_VERTS];
    WorldFace      *collected;
    int             collectedCount;
    int             drawn = 0;
    int             stopOut = 0;
    int             i;

    if (facesDrawn)
        *facesDrawn = 0;
    if (!map || !fb || w <= 0 || h <= 0)
        return -1;
    if (map->faceCount == 0u || map->bspCount == 0u)
        return 0;                       /* nothing to traverse */

    /* --- camera: outside the AABB, looking along the smallest half-extent ---
     * Choosing the view axis as the axis of the map's smallest half-extent puts
     * the two larger extents across the frame, so the level fills the image
     * whatever its shape (a wide flat level is seen top-down, a tall one from
     * the side). The eye sits just outside that face and looks toward the
     * centre; yaw/pitch follow r3d.h's forward = (cos p cos y, cos p sin y,
     * sin p). */
    {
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
    }

    View_Setup(&view, w, h);
    cam.origin = camPos;
    cam.roll   = 0.0f;                    /* yaw/pitch set by the axis choice above */
    View_SetCamera(&view, &cam, SCENE_FOVY_RAD);
    /* Proj_Face reads the eye from view.origin (set above); set the projection
     * lane's per-frame origin too so the two cannot drift. */
    Proj_SetCameraOrigin(camPos);

    /* --- framebuffer + draw state over the caller's buffer --------------- */
    Ren_FramebufferBind(&framebuf, fb, w, w, h);
    Ren_Clear(&framebuf, 0);
    Ren_DrawStateInit(&ds, &framebuf);

    /* --- collect the world faces ----------------------------------------- */
    collected = (WorldFace *) PAL_Mem_Alloc((size_t)map->faceCount * sizeof(WorldFace));
    if (collected == NULL)
        return -1;

    collectedCount = World_CollectFaces(&view, &camPos, map, collected,
                                        (int)map->faceCount, SCENE_FACE_CAP, &stopOut);
    if (collectedCount < 0) {
        PAL_Mem_Free(collected);
        return -1;
    }

    /* --- draw opaque faces far-to-near (painter's algorithm) ------------- */
    for (i = collectedCount - 1; i >= 0; i--) {
        const MapFace *face;
        uint8_t        onePixel;
        Ren_Texture    tex;
        int            n;

        if (collected[i].translucent)
            continue;                   /* opaque only this slice */
        face = collected[i].face;
        if (face == NULL)
            continue;

        n = Proj_Face(&view, face, sv, PROJ_MAX_SCREEN_VERTS);
        if (n < 3)
            continue;                   /* behind near plane / degenerate */

        onePixel = scene_face_color(face->textureId);
        Ren_TextureInit(&tex, &onePixel, 1, 1, 1);
        Proj_DrawFace(&ds, &tex, sv, n);
        drawn++;
    }

    PAL_Mem_Free(collected);

    if (facesDrawn)
        *facesDrawn = drawn;
    scene_log_summary(collectedCount, World_LastStats()->opaqueEmitted, drawn);
    return drawn;
}
