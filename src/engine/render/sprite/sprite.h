/*
 * sprite.h — Take No Prisoners (Vampire engine) SPRITE billboard primitive,
 * Phase 3. The `.SFD` frame loader and the camera-facing quad drawer that will
 * render actors/props (and the player model).
 *
 * EVIDENCE (cited as §n for research/notes/analysis/renderer.md; sfd.md is
 * research/notes/formats/sfd.md; animation.md is
 * research/notes/analysis/animation.md):
 *   - `.SFD` container: `{int32 frameCount; int32 frameOffset[count]; frames}`
 *     with each frame `{int16 w,h,originX,originY; byte pixels[w*h]}`, index 0
 *     transparent, offsets absolute-from-blob-start, records tile contiguously
 *     and the last frame ends exactly at EOF — confirmed 650/650 shipped files
 *     (sfd.md §1, §5; the consumer walk is DR_PtrFromAnimIndex /
 *     FUN_00434510, animation.md §5).
 *   - Sprites read the colormap PER PIXEL, Z-tested: `colormap[row + texel]`
 *     at 0x499fa2/0x499fac, per-object row computed at 0x4916cf — NOT the
 *     baked world-munge path (renderer.md §8 correction, §0.1). The 64x256
 *     colormap stays live for sprites (renderer.md §13.4, tex.h).
 *   - `SetupRenderSprite` 0x4909f0 builds the billboard orientation from
 *     `spritetype` (`*(char*)(DAT_006b73b4+0xb)`, cases 0-4 = full / vertical
 *     / floor / vector / camera-facing) and the sprite size; the quad is drawn
 *     by `VP_RenderSpriteQuad` 0x491000 (renderer.md §11, sfd.md §2 note).
 *   - Z semantics: the sprite spans draw when retail `zbuf <= z` (0x499ba0), so an
 *     equal depth passes; the world spans' own rule is span.h's.
 *
 * WHAT IS PINNED vs PORT DECISION: see sprite/README.md. In short: the `.SFD`
 * layout and index-0 transparency are pinned; the per-spritetype orientation
 * math (cases 0-4) is TRANSCRIBED from SetupRenderSprite 0x4909f0 in
 * Sprite_OrientationBasis / Sprite_DrawQuadOriented (see the case citations in
 * sprite.c). Degenerate-input handling (a zero VECTOR normal, eye directly above
 * a CAMERA sprite) is a PORT DECISION. The size->world-units convention, Z
 * encoding, and perspective interpolation remain port decisions. The legacy
 * no-angle Sprite_DrawQuad keeps documented fallbacks (FULL/VECTOR camera-facing,
 * VERTICAL cylindrical) -- callers needing decomp-faithful orientation must use
 * the oriented entry point.
 *
 * LAYERING. `.SFD` bytes come from Resource_LoadFile (src/engine/resource) —
 * no paths, no bundled assets (PROJECT-SPEC §0.3). The colormap table is
 * injected by the caller (Sprite_SetColormap(Tex_Colormap())) so this lane
 * links without tex/zone and is testable headless with a synthetic table.
 * Drawing goes through the caller's Ren_DrawState (fb + clip + optional Z),
 * exactly the span core's target model; the per-pixel colormap lookup is a
 * local sprite scanline filler (span.c is untouched — the world span drawer is
 * a pure copy and must stay that way, renderer.md §8).
 *
 * Platform surface: PAL_Mem_Alloc/PAL_Mem_Free for the loader handle only.
 * Portable C11; little-endian fields decoded byte-by-byte; no libc beyond
 * <stdint.h>/<stddef.h> plus sqrtf/floorf/ceilf (engine boundary whitelist).
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_RENDER_SPRITE_H
#define TNP_RENDER_SPRITE_H

#include <stddef.h>
#include <stdint.h>

#include "../r3d.h"
#include "../span.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/* The colormap geometry the sprite path indexes: 64 rows x 256 entries
 * (renderer.md §13.4, tex.h TEX_COLORMAP_*). `colormapRow` above the last
 * row is clamped down (port decision — the original's row is computed, not
 * authored, so an out-of-range row is a port-side bug to contain, not a
 * format fact). */
#define SPRITE_COLORMAP_ROWS 64u
#define SPRITE_COLORMAP_COLS 256u

/* The transparent texel index (sfd.md §1.4: TRANSPARENT_COLOR 0,
 * SPRCLIP.POC:16, blitter `if (*px != 0)`). */
#define SPRITE_TRANS_INDEX 0

/* spritetype enum — the render-property cases 0-4 of SetupRenderSprite
 * (renderer.md §11 / sfd.md §2 note: full / vertical / floor / vector /
 * camera-facing). The NAMES are pinned. The orientation math is now transcribed
 * from the decomp in Sprite_OrientationBasis / Sprite_DrawQuadOriented (see
 * those and the sprite.c case citations); the legacy Sprite_DrawQuad keeps the
 * documented no-angle fallbacks below so its existing behaviour is unchanged. */
enum {
    SPRITE_TYPE_FULL     = 0, /* "full"     — 3-angle Euler rotation (case 0) */
    SPRITE_TYPE_VERTICAL = 1, /* "vertical" — 3-angle Euler, alt convention (1)*/
    SPRITE_TYPE_FLOOR    = 2, /* "floor"    — flat in world XY, normal +Z (2)  */
    SPRITE_TYPE_VECTOR   = 3, /* "vector"   — aligned to a supplied normal (3) */
    SPRITE_TYPE_CAMERA   = 4  /* "camera-facing" — cylindrical, faces eye (4)  */
};
#define SPRITE_TYPE_MIN 0
#define SPRITE_TYPE_MAX 4

/* ------------------------------------------------------------------ */
/* `.SFD` load                                                         */
/* ------------------------------------------------------------------ */

/* One decoded frame: the spritedef_t fields plus a pointer to its pixels
 * (row-major, stride == width, index 0 transparent). Pixels are owned by the
 * Sprite (or by the caller's blob for Sprite_LoadSFDBlob) — never free them. */
typedef struct SpriteFrame {
    int32_t       width;
    int32_t       height;
    int32_t       originX;   /* signed anchor, subtracted from the draw pos */
    int32_t       originY;
    const uint8_t *pixels;
    int32_t       pixelBytes; /* width*height */
} SpriteFrame;

/* Opaque loaded sheet (layout private to sprite.c). */
typedef struct Sprite Sprite;

/*
 * Sprite_LoadSFD — resolve `name` through Resource_LoadFile and parse the
 * blob in place (the engine parses the locked blob in place too, sfd.md §2).
 * The name is passed through unchanged; the resource layer normalises it, so
 * "sprites\\croc.sfd" and "SPRITES/CROC.SFD" resolve alike. Requires a
 * mounted pack. Returns NULL on any failure; Sprite_LastError() explains.
 */
Sprite *Sprite_LoadSFD(const char *name);

/*
 * Sprite_LoadSFDBlob — parse a blob the caller already holds (tests, the SEQ
 * lane's RES_GetData path). ZERO-COPY: the Sprite borrows `blob`; the caller
 * must keep it alive until Sprite_Free. Validation is the pinned container
 * rules (sfd.md §1/§5): frameCount >= 1, frameOffset[0] == 4 + 4*count,
 * records tile contiguously (off[i+1] == off[i] + 8 + w*h), the last frame
 * ends exactly at EOF, every frame fits the blob.
 */
Sprite *Sprite_LoadSFDBlob(const void *blob, size_t size);

/* Release a Sprite. For a name-loaded sheet this also releases the resource
 * blob (Resource_Free); for a blob-loaded sheet only the handle is released.
 * NULL is a no-op. */
void Sprite_Free(Sprite *s);

/* ------------------------------------------------------------------ */
/* Sheet cache                                                         */
/* ------------------------------------------------------------------ */

/*
 * Loaded sheets, kept across frames and evicted least-recently-used once their
 * decoded size passes the budget; a platform sets its own at build time. The key is
 * the .SEQ sheet-name index (-1 = the default sheet), so a hit is an array read.
 * Sheets that no .SEQ frame names (the status-bar art) use SPRITE_SHEET_EXTRA + n.
 */
#ifndef SPRITE_CACHE_BYTES
#define SPRITE_CACHE_BYTES (16u * 1024u * 1024u)
#endif
#define SPRITE_SHEET_KEYS  1024           /* retail ANIMS.SEQ names 464 sheets */
#define SPRITE_SHEET_EXTRA 960

/* 1 when `key` has been tried: *out is the sheet, or NULL if it failed to load
 * (failures are remembered until the next flush). 0 = unknown, call Sprite_Acquire. */
int Sprite_Cached(int key, const Sprite **out);

/* The sheet for `key`, loading `path` on first use. NULL on failure or a key outside
 * the table. The cache owns it: never Sprite_Free it, and do not keep it or its
 * pixels past the next Sprite_Acquire, which may evict it. */
const Sprite *Sprite_Acquire(int key, const char *path);

/* Sprite_Preload — load a sheet that will be wanted later, if there is room for it: unlike
 * Sprite_Acquire it never pushes another sheet out. Returns 0 when there is none left. */
int Sprite_Preload(int key, const char *path);

void   Sprite_FlushCache(void);
/* `fn` is called before a cached sheet is freed, for whoever still has to draw from one. */
void Sprite_OnDrop(void (*fn)(void));
size_t Sprite_CacheBytes(void);           /* decoded bytes held now */

/* Frame count, 0 for NULL. */
int Sprite_FrameCount(const Sprite *s);

/* Decode frame `index` into *out. 1 on success, 0 for a bad handle/index/arg.
 * Decoding is on demand (four int16s + a pointer) — nothing is cached. */
int Sprite_GetFrame(const Sprite *s, int index, SpriteFrame *out);

/* Fill a Ren_Texture (stride == width, raw last-texel-inclusive clamp) for
 * frame `index`. 1 on success, 0 on a bad argument/index. */
int Sprite_FrameToTexture(const Sprite *s, int index, Ren_Texture *out);

/* The name it was loaded under ("" for a blob load / NULL). */
const char *Sprite_Name(const Sprite *s);

/* Stable text for the last load failure ("" when none). Static storage,
 * overwritten by the next Sprite_LoadSFD / Sprite_LoadSFDBlob. */
const char *Sprite_LastError(void);

/* ------------------------------------------------------------------ */
/* Colour                                                              */
/* ------------------------------------------------------------------ */

/*
 * Install the shared 64x256 colormap (pass Tex_Colormap()). The sprite path
 * maps every texel through `colormap[row*256 + texel]` per pixel — the
 * pinned sprite lighting model (renderer.md §8 correction). Passing NULL
 * restores the raw fallback (texel written unmapped); documented, not silent:
 * a caller that wants lighting wired must call this.
 */
void Sprite_SetColormap(const uint8_t *table);

/* The installed table (NULL when raw). */
const uint8_t *Sprite_Colormap(void);

/* ------------------------------------------------------------------ */
/* Billboard draw                                                      */
/* ------------------------------------------------------------------ */

/*
 * Sprite_DrawQuad — build the billboard corners for `spritetype`, project
 * them with the view's projection convention (project.c / projection.md §1:
 * fx = width/vpFov, fy = fx*aspect, sx = (rx/w)*fx + (centreX-0.5),
 * sy = (centreY-0.5) - (ry/w)*fy, vpFov from the view), clip against the draw
 * state's clip rectangle, and fill the quad textured with the per-pixel
 * colormap row `colormapRow`.
 *
 *   ds          target: framebuffer + inclusive clip rect + optional 16-bit
 *               Z stage. With zbuf && zTest a pixel writes iff
 *               z16 <= zbuf (0x499ba0 draws on equal); zWrite stores z16 where a pixel
 *               is written. Transparent texels (index 0) write neither.
 *   frame       the frame pixels as a Ren_Texture (Sprite_FrameToTexture or
 *               any caller texture).
 *   worldPos    the billboard anchor in world space (the caller applies the
 *               frame's originX/originY anchor offset — see README).
 *   size        full world-space HEIGHT of the quad; the width preserves the
 *               frame aspect (port decision, README).
 *   spritetype  0..4 (SPRITE_TYPE_*). Out of range draws nothing.
 *   colormapRow row into the installed colormap (clamped to 63).
 *   v           the built view (origin = eye, basis, screen metrics).
 *
 * Returns the number of framebuffer pixels written, or -1 for a NULL
 * argument. A quad entirely behind the near plane or entirely outside the
 * clip rectangle returns 0 and writes nothing. Corners are clipped (world
 * near plane + screen rect), so no input can write outside the clip rect.
 */
int Sprite_DrawQuad(Ren_DrawState *ds, const Ren_Texture *frame,
                    Ren_Vec3 worldPos, float size, int spritetype,
                    uint8_t colormapRow, const Ren_View *v);

/* ------------------------------------------------------------------ */
/* Billboard orientation (decomp SetupRenderSprite 0x4909f0)           */
/* ------------------------------------------------------------------ */

/*
 * The world-space basis a spritetype builds: the quad's width axis (`right`),
 * height axis (`up`) and plane `normal`. These are the three rows of the
 * orientation matrix SetupRenderSprite writes to DAT_006b7390..0x006b73b0
 * (row0 = up, row1 = right, row2 = normal), transcribed per case in sprite.c.
 * All three are unit and mutually orthogonal for every case (verified).
 */
typedef struct {
    Ren_Vec3 right;  /* width axis  (decomp row1, _DAT_006b739c..a4) */
    Ren_Vec3 up;     /* height axis (decomp row0, _DAT_006b7390..98) */
    Ren_Vec3 normal; /* plane normal (decomp row2, _DAT_006b73a8..b0)*/
} SpriteBasis;

/*
 * Sprite_OrientationBasis — the decomp orientation for `spritetype`, exposed
 * for callers that need the basis (and for the lane's exact tests).
 *
 *   angles  the sprite's three Euler angles — the record floats [3],[4],[5]
 *           (yaw/pitch/roll as the entity stores them). Used by FULL (0),
 *           VERTICAL (1), FLOOR (2, only angles.x rotates the in-plane axes)
 *           and VECTOR (3, angles.x is the roll hint about the normal).
 *   normal  the supplied direction for VECTOR (3). The decomp normalises
 *           (normal + (0,0,0.25)) — the +0.25 Z bias is a decomp quirk
 *           (case 3, _DAT_006b73b0 = DAT_0051a388 - -0.25) and is preserved.
 *           Ignored by the other cases.
 *   v       the view; only its origin (eye) is read, and only by CAMERA (4).
 *   worldPos the sprite anchor; read by CAMERA (4) to aim the normal at the eye.
 *
 * Returns 1 and fills *out on a valid spritetype/args, 0 otherwise.
 */
int Sprite_OrientationBasis(int spritetype, Ren_Vec3 angles, Ren_Vec3 normal,
                            const Ren_View *v, Ren_Vec3 worldPos,
                            SpriteBasis *out);

/*
 * Sprite_DrawQuadOriented — Sprite_DrawQuad but with the decomp orientation
 * (entity angles + supplied normal) instead of the legacy no-angle fallbacks.
 * Same target/frame/size/colormap/view contract and return value as
 * Sprite_DrawQuad; the only difference is that the corner axes come from
 * Sprite_OrientationBasis (so FULL/VERTICAL/FLOOR/VECTOR render their real
 * decomp orientation rather than the camera-facing/axis-aligned fallback).
 */
int Sprite_DrawQuadOriented(Ren_DrawState *ds, const Ren_Texture *frame,
                            Ren_Vec3 worldPos, float size, int spritetype,
                            uint8_t colormapRow, const Ren_View *v,
                            Ren_Vec3 angles, Ren_Vec3 normal);

/* ------------------------------------------------------------------ */
/* World actors (VP_RenderActor 0x4907a0, VP_RenderSpriteQuad 0x491000) */
/* ------------------------------------------------------------------ */

/* Entity +0x11c / client +0x28 bits the sprite path reads. */
#define SPRITE_AF_SHADOW     0x00000001u  /* cast a floor shadow when drawn       */
#define SPRITE_AF_PULSE      0x00000010u  /* light row swings with the clock      */
#define SPRITE_AF_NOSPRITE   0x00000020u  /* hidden: at most a particle effect    */
#define SPRITE_AF_MIRROR     0x00000080u
#define SPRITE_AF_BLEND      0x00000200u  /* transtbl[lit][background]            */
#define SPRITE_AF_BLEND_REV  0x00001000u  /* transtbl[background][lit]            */
#define SPRITE_AF_POLYOBJ    0x00008000u  /* a brush, not a sprite                */
#define SPRITE_AF_WARM       0x00080000u  /* glows red through the IR goggles     */
#define SPRITE_AF_FULLBRIGHT 0x00400000u
#define SPRITE_AF_GOGGLES    0x01000000u  /* only through special vision          */
#define SPRITE_AF_SHADOW_ANY 0x04000000u  /* shadow even when the sprite is not   */
#define SPRITE_AF_CARRIED    0x40000000u  /* in an inventory: never sent to view  */

#define SPRITE_ROW_IDENTITY 32            /* colormap row that changes nothing    */

enum { SPRITE_BLEND_NONE, SPRITE_BLEND_OVER, SPRITE_BLEND_UNDER, SPRITE_BLEND_SHADOW };

typedef struct {
    Ren_Vec3       pos;
    Ren_Vec3       angles;      /* yaw, pitch, roll in radians */
    int            type;        /* SPRITE_TYPE_* */
    float          hscale, vscale;
    float          lift;        /* height * centre fraction: raises the anchor */
    int            mirror;
    int            row;         /* colormap row */
    int            blend;       /* SPRITE_BLEND_* */
    const uint8_t *tint;        /* 256-entry remap applied before the row, or NULL */
    const uint8_t *trans;       /* 64 KiB blend table; NULL draws opaque */
} Sprite_Actor;

/* 0 when retail draws no sprite for this flag word and spritetype. */
int Sprite_ActorVisible(uint32_t flags, int type);

/* SPRITE_BLEND_* the flag word selects. */
int Sprite_ActorBlend(uint32_t flags);

/* Colormap row for a stored 7-bit floor light: (255 - clamp(light + 20, 32, 127)) / 4. */
int Sprite_LightRow(int stored);

/* The Z16 of 1/depth (0x499c3b): 65535 minus retail's, so nearer is smaller. */
uint16_t Sprite_Z16(float invDepth);

/* Draw one actor frame, its anchor at pos. Z-tests against ds->zbuf when set (equal
 * depth passes); only opaque pixels write Z. Same return value as Sprite_DrawQuad. */
int Sprite_DrawActor(Ren_DrawState *ds, const SpriteFrame *frame,
                     const Sprite_Actor *a, const Ren_View *v);

/* The same in two steps, so that the filling can be done later, by another processor and in
 * parts. Sprite_ActorQuad works out the quad for all of ds: its corner count, 0 = nothing to
 * draw, -1 = bad arguments. Sprite_FillQuad draws the rows ds->clipY0..clipY1 of it; parts that
 * do not overlap may be drawn at the same time. The corners come last: only `n` count. */
#define SPRITE_QUAD_CORNERS 16
typedef struct { float x, y, au, av, r; } SpriteCorner;   /* r = 1/depth, au = u * r, av = v * r */
typedef struct {
    Ren_Texture    tex;
    const uint8_t *tint, *trans, *colormap;
    int            row, blend, clipX1, clipY1, n;
    SpriteCorner   corner[SPRITE_QUAD_CORNERS];
} SpriteQuad;
int Sprite_ActorQuad(const Ren_DrawState *ds, const SpriteFrame *frame, const Sprite_Actor *a,
                     const Ren_View *v, SpriteQuad *out);
int Sprite_FillQuad(const Ren_DrawState *ds, const SpriteQuad *q);

/* Its corners in the world, from the top left of the frame clockwise, for a renderer that does the
 * rest itself. 0 = nothing to draw. With a->mirror the frame's right edge is on the left. */
int Sprite_ActorCorners(const SpriteFrame *frame, const Sprite_Actor *a, const Ren_View *v,
                        Ren_Vec3 corner[4]);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_SPRITE_H */
