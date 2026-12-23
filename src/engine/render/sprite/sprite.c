/*
 * sprite.c — `.SFD` loader + billboard quad drawer (see sprite.h for the
 * evidence map and sprite/README.md for the pinned/port-decision split).
 *
 * Two halves:
 *   1. The `.SFD` container parse (sfd.md §1, confirmed 650/650 shipped
 *      files): validate the pinned tiling rules and expose frames on demand.
 *      No caching, no second copy — the engine parses the locked blob in
 *      place (sfd.md §2) and so does this port.
 *   2. The billboard draw: world corners per spritetype -> near-plane clip ->
 *      project (project.h convention) -> screen-rect clip -> per-row span
 *      fill with the LOCAL sprite scanline filler (per-pixel
 *      `colormap[row*256 + texel]`, Z-tested). The filler lives here
 *      because the world span core is deliberately a pure copy (renderer.md
 *      §8) and must not gain a colormap path; the sprite path is the one the
 *      §8 correction says reads the colormap per pixel (0x499fa2/0x499fac).
 *
 * No libc beyond <stdint.h>/<stddef.h> plus sqrtf/floorf/ceilf (engine
 * boundary whitelist). PAL_Mem_* only, for the loader handle.
 *
 * Provenance: spec-derived (GPL v2 posture), see sprite.h.
 */
#include <stddef.h>
#include <stdint.h>

#include <math.h> /* sqrtf, floorf, ceilf — boundary-whitelisted */

#include "sprite.h"

#include "../../../pal/pal.h"
#include "../../resource/resource.h"

/* ================================================================== */
/* Little-endian field decode (byte-by-byte: host byte order agnostic) */
/* ================================================================== */

static int32_t spr_le32(const uint8_t *p)
{
    return (int32_t)((uint32_t)p[0]
                   | ((uint32_t)p[1] << 8)
                   | ((uint32_t)p[2] << 16)
                   | ((uint32_t)p[3] << 24));
}

static int16_t spr_le16(const uint8_t *p)
{
    return (int16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

/* ================================================================== */
/* Loader                                                              */
/* ================================================================== */

#define SPRITE_NAME_MAX 96

struct Sprite {
    char             name[SPRITE_NAME_MAX];
    const uint8_t   *blob;
    size_t           size;
    int              frameCount;
    void            *owned;   /* Resource blob to free, NULL for blob loads */
};

static char g_last_error[192] = "";

static void spr_set_error(const char *msg)
{
    size_t i;
    for (i = 0; msg[i] != '\0' && i + 1 < sizeof(g_last_error); i++)
        g_last_error[i] = msg[i];
    g_last_error[i] = '\0';
}

const char *Sprite_LastError(void) { return g_last_error; }

/*
 * Validate the pinned container (sfd.md §1/§5):
 *   frameCount >= 1 and every frame record (>= 8 B) fits the blob;
 *   frameOffset[0] == 4 + 4*count (first frame immediately follows the
 *   table — 650/650);
 *   records tile contiguously, off[i+1] == off[i] + 8 + w_i*h_i (650/650);
 *   the last frame's pixels end exactly at EOF (650/650).
 * Returns 1 on success. On failure sets `err` and returns 0.
 */
static int spr_validate(const uint8_t *blob, size_t size, int *countOut,
                        const char **err)
{
    int count;
    size_t need, off, next;
    int i;

    if (size < 8) { *err = "blob smaller than an SFD header"; return 0; }
    count = spr_le32(blob);
    if (count < 1) { *err = "frameCount < 1"; return 0; }
    /* table + at least the 8-byte spritedef_t of every frame must fit */
    need = 4 + (size_t)count * 12;
    if (need > size || count > (int)(size / 12)) {
        *err = "frameCount exceeds blob size";
        return 0;
    }

    off = (size_t)(uint32_t)spr_le32(blob + 4);
    if (off != (size_t)(4 + 4 * count)) {
        *err = "frameOffset[0] != 4 + 4*frameCount";
        return 0;
    }

    for (i = 0; i < count; i++) {
        int w, h;
        if (off + 8 > size) { *err = "frame header past EOF"; return 0; }
        w = spr_le16(blob + off);
        h = spr_le16(blob + off + 2);
        if (w < 0 || h < 0) { *err = "negative frame dimension"; return 0; }
        if ((size_t)w * (size_t)h > size - (off + 8)) {
            *err = "frame pixel data past EOF";
            return 0;
        }
        next = off + 8 + (size_t)w * (size_t)h;
        if (i + 1 < count) {
            size_t declared =
                (size_t)(uint32_t)spr_le32(blob + 4 + 4 * (i + 1));
            if (declared != next) {
                *err = "frame records do not tile contiguously";
                return 0;
            }
        }
        off = next;
    }
    if (off != size) { *err = "last frame does not end at EOF"; return 0; }

    *countOut = count;
    return 1;
}

static int g_oom;                         /* the last load failed for want of memory */

static Sprite *spr_open(const uint8_t *blob, size_t size, const char *name,
                        void *owned)
{
    Sprite *s;
    int count;
    const char *err = "";

    if (!blob || size < 8) {
        spr_set_error("null or undersized blob");
        return NULL;
    }
    if (!spr_validate(blob, size, &count, &err)) {
        spr_set_error(err);
        if (owned)
            Resource_Free(owned);
        return NULL;
    }

    s = (Sprite *)PAL_Mem_Alloc(sizeof(*s));
    if (!s) {
        spr_set_error("out of memory");
        g_oom = 1;
        if (owned)
            Resource_Free(owned);
        return NULL;
    }
    s->blob = blob;
    s->size = size;
    s->frameCount = count;
    s->owned = owned;
    s->name[0] = '\0';
    if (name) {
        size_t i;
        for (i = 0; name[i] != '\0' && i + 1 < SPRITE_NAME_MAX; i++)
            s->name[i] = name[i];
        s->name[i] = '\0';
    }
    g_last_error[0] = '\0';
    return s;
}

Sprite *Sprite_LoadSFD(const char *name)
{
    void *blob = NULL;
    size_t size = 0;
    resource_result rr;

    if (!name) {
        spr_set_error("null name");
        return NULL;
    }
    rr = Resource_LoadFile(name, &blob, &size);
    g_oom = rr == RESOURCE_ERR_MEMORY;
    if (rr != RESOURCE_OK || !blob) {
        spr_set_error(Resource_StatusText(rr));
        return NULL;
    }
    return spr_open((const uint8_t *)blob, size, name, blob);
}

Sprite *Sprite_LoadSFDBlob(const void *blob, size_t size)
{
    return spr_open((const uint8_t *)blob, size, "", NULL);
}

void Sprite_Free(Sprite *s)
{
    if (!s)
        return;
    if (s->owned)
        Resource_Free(s->owned);
    PAL_Mem_Free(s);
}

/* ================================================================== */
/* Sheet cache                                                         */
/* ================================================================== */

typedef struct {
    Sprite  *sheet;
    uint32_t used;                        /* stamp of the last hit */
    uint8_t  tried;                       /* 1 = settled, 2 = no memory at `used` */
} SprSlot;
#define SPR_RETRY 4096u                       /* look-ups until a sheet without memory is tried again */

static SprSlot  g_sheets[SPRITE_SHEET_KEYS + 1];   /* [0] is key -1 */
static size_t   g_sheetBytes;
static uint32_t g_sheetStamp;

static void   (*g_onDrop)(void);

void Sprite_OnDrop(void (*fn)(void)) { g_onDrop = fn; }

static void spr_drop(SprSlot *slot)
{
    if (g_onDrop != NULL)
        g_onDrop();
    g_sheetBytes -= slot->sheet->size;
    Sprite_Free(slot->sheet);
    slot->sheet = NULL;
    slot->tried = 0;
}

int Sprite_Cached(int key, const Sprite **out)
{
    SprSlot *slot;

    *out = NULL;
    if (key < -1 || key >= SPRITE_SHEET_KEYS)
        return 1;
    slot = &g_sheets[key + 1];
    if (slot->tried == 2 && ++g_sheetStamp - slot->used < SPR_RETRY)
        return 1;
    if (slot->tried != 1)
        return 0;
    slot->used = ++g_sheetStamp;
    *out = slot->sheet;
    return 1;
}

/* Drop the sheet that has gone unused the longest, other than `keep`. 0 = there is none. */
static int spr_drop_oldest(const SprSlot *keep)
{
    SprSlot *old = NULL;
    int      i;

    for (i = 0; i <= SPRITE_SHEET_KEYS; i++)
        if (g_sheets[i].sheet != NULL && &g_sheets[i] != keep &&
            (old == NULL || g_sheets[i].used < old->used))
            old = &g_sheets[i];
    if (old == NULL)
        return 0;
    spr_drop(old);
    return 1;
}

/* `needed` now, so others may have to go when memory is short; or only ahead of time. */
static const Sprite *spr_load(int key, const char *path, int needed)
{
    SprSlot *slot = &g_sheets[key + 1];

    do {
        g_oom = 0;
        slot->sheet = Sprite_LoadSFD(path);
    } while (slot->sheet == NULL && g_oom && needed && spr_drop_oldest(slot));
    slot->tried = slot->sheet == NULL && g_oom ? 2 : 1;
    slot->used = ++g_sheetStamp;
    if (slot->sheet == NULL)
        return NULL;
    g_sheetBytes += slot->sheet->size;
    while (g_sheetBytes > SPRITE_CACHE_BYTES && spr_drop_oldest(slot))
        ;                                 /* one sheet over budget is kept alone */
    return slot->sheet;
}

const Sprite *Sprite_Acquire(int key, const char *path)
{
    const Sprite *hit;

    return Sprite_Cached(key, &hit) ? hit : spr_load(key, path, 1);
}

int Sprite_Preload(int key, const char *path)
{
    const Sprite *hit;

    if (Sprite_Cached(key, &hit))
        return 1;
    /* The size is known only after the load; an eighth of the budget covers any shipped sheet. */
    if (g_sheetBytes > SPRITE_CACHE_BYTES / 8u * 7u)
        return 0;
    (void)spr_load(key, path, 0);
    return g_sheets[key + 1].tried == 1;  /* 0 also when memory ran out */
}

void Sprite_FlushCache(void)
{
    int i;
    for (i = 0; i <= SPRITE_SHEET_KEYS; i++) {
        if (g_sheets[i].sheet != NULL)
            spr_drop(&g_sheets[i]);
        g_sheets[i].tried = 0;
    }
}

size_t Sprite_CacheBytes(void) { return g_sheetBytes; }

int Sprite_FrameCount(const Sprite *s)
{
    return s ? s->frameCount : 0;
}

int Sprite_GetFrame(const Sprite *s, int index, SpriteFrame *out)
{
    size_t off;

    if (!s || !out || index < 0 || index >= s->frameCount)
        return 0;
    out->width = 0;
    out->height = 0;
    out->originX = 0;
    out->originY = 0;
    out->pixels = NULL;
    out->pixelBytes = 0;

    off = (size_t)(uint32_t)spr_le32(s->blob + 4 + 4 * index);
    /* spr_validate proved every record fits; re-read the fields. */
    {
        int w = spr_le16(s->blob + off);
        int h = spr_le16(s->blob + off + 2);
        out->width = w;
        out->height = h;
        out->originX = spr_le16(s->blob + off + 4);
        out->originY = spr_le16(s->blob + off + 6);
        out->pixels = s->blob + off + 8;
        out->pixelBytes = w * h;
    }
    return 1;
}

int Sprite_FrameToTexture(const Sprite *s, int index, Ren_Texture *out)
{
    SpriteFrame f;

    if (!out)
        return 0;
    if (!Sprite_GetFrame(s, index, &f))
        return 0;
    Ren_TextureInit(out, f.pixels, f.width, f.height, f.width);
    return 1;
}

const char *Sprite_Name(const Sprite *s)
{
    return s ? s->name : "";
}

/* ================================================================== */
/* Colour table                                                        */
/* ================================================================== */

static const uint8_t *g_colormap; /* 64*256, caller-injected (Tex_Colormap) */

void Sprite_SetColormap(const uint8_t *table) { g_colormap = table; }

const uint8_t *Sprite_Colormap(void) { return g_colormap; }

/* ================================================================== */
/* Billboard draw                                                      */
/* ================================================================== */

/* Near-plane depth for the world clip, retail's for everything it draws. */
#define SPRITE_NEAR_W REN_NEAR_W

#define SPR_Z_SCALE  REN_Z_SCALE
#define SPR_Z_OFFSET REN_Z_OFFSET

uint16_t Sprite_Z16(float invDepth) { return Ren_Z16(invDepth); }

static int spr_finite(float x)
{
    return x == x && x < 1e30f && x > -1e30f;
}

/* World-space clip vertex: position + texture coords in TEXEL UNITS (float).
 * Texel units (max dimension 625, sfd.md §5) stay exact in float32; 16.16
 * would exceed the 24-bit mantissa. */
typedef struct { Ren_Vec3 p; float u, v; } SprWVert;

/* Screen-space clip vertex. r = 1/w; au = u*r, av = v*r so the perspective
 * attributes interpolate linearly in screen space (port decision: the note
 * does not pin the sprite quad's interpolation; perspective-correct matches
 * the world path's intent, renderer.md §7). */
typedef SpriteCorner SprSVert;

#define SPR_MAX_CLIP SPRITE_QUAD_CORNERS /* 4 corners + 1 per clip plane, with slack */

static float spr_lerp(float a, float b, float t) { return a + t * (b - a); }

/*
 * Sutherland-Hodgman clip of a convex polygon against one half-space.
 * `keep_ge` selects keep >= c (1) or keep <= c (0); axis 0 = x, 1 = y.
 * Interpolates all five attributes. Returns the new vertex count.
 */
static int spr_clip_screen_half(SprSVert *v, int n, int axis, int keep_ge,
                                float c)
{
    SprSVert out[SPR_MAX_CLIP];
    int m = 0;
    int i;

    for (i = 0; i < n; i++) {
        SprSVert *cur = &v[i];
        SprSVert *prev = &v[(i + n - 1) % n];
        float dc = (axis ? cur->y : cur->x) - c;
        float dp = (axis ? prev->y : prev->x) - c;
        int inC = keep_ge ? (dc >= 0.0f) : (dc <= 0.0f);
        int inP = keep_ge ? (dp >= 0.0f) : (dp <= 0.0f);

        if (inC != inP && dp != dc) {
            float t = dp / (dp - dc);
            SprSVert *o;
            if (m >= SPR_MAX_CLIP)
                return m;
            o = &out[m++];
            o->x = spr_lerp(prev->x, cur->x, t);
            o->y = spr_lerp(prev->y, cur->y, t);
            o->au = spr_lerp(prev->au, cur->au, t);
            o->av = spr_lerp(prev->av, cur->av, t);
            o->r = spr_lerp(prev->r, cur->r, t);
        }
        if (inC) {
            if (m >= SPR_MAX_CLIP)
                return m;
            out[m++] = *cur;
        }
    }
    for (i = 0; i < m; i++)
        v[i] = out[i];
    return m;
}

/* Clip the world polygon against dot(p - eye, forward) >= SPRITE_NEAR_W. */
static int spr_clip_world_near(SprWVert *v, int n, Ren_Vec3 eye, Ren_Vec3 f)
{
    SprWVert out[SPR_MAX_CLIP];
    int m = 0;
    int i;

    for (i = 0; i < n; i++) {
        SprWVert *cur = &v[i];
        SprWVert *prev = &v[(i + n - 1) % n];
        float dc = Ren_V3Dot(Ren_V3Sub(cur->p, eye), f) - SPRITE_NEAR_W;
        float dp = Ren_V3Dot(Ren_V3Sub(prev->p, eye), f) - SPRITE_NEAR_W;
        int inC = dc >= 0.0f;
        int inP = dp >= 0.0f;

        if (inC != inP && dp != dc) {
            float t = dp / (dp - dc);
            SprWVert *o;
            if (m >= SPR_MAX_CLIP)
                return m;
            o = &out[m++];
            o->p.x = spr_lerp(prev->p.x, cur->p.x, t);
            o->p.y = spr_lerp(prev->p.y, cur->p.y, t);
            o->p.z = spr_lerp(prev->p.z, cur->p.z, t);
            o->u = spr_lerp(prev->u, cur->u, t);
            o->v = spr_lerp(prev->v, cur->v, t);
        }
        if (inC) {
            if (m >= SPR_MAX_CLIP)
                return m;
            out[m++] = *cur;
        }
    }
    for (i = 0; i < m; i++)
        v[i] = out[i];
    return m;
}

/* What happens to a texel on its way to the framebuffer. */
typedef struct {
    const uint8_t *tint;
    const uint8_t *trans;
    const uint8_t *colormap;
    int            row;
    int            blend;
} SprPaint;

/* The texel and depth of one pixel of a span: this is the definition. */
static int spr_sample(const SprSVert *L, const SprSVert *R, float span, int x,
                      const Ren_Texture *tex, int *tu, int *tv, uint16_t *z)
{
    float t = (span > 0.0f) ? ((float)x - L->x) / span : 0.0f;
    float r = spr_lerp(L->r, R->r, t);
    float u, v;

    if (!(r > 0.0f))
        return 0;
    u = spr_lerp(L->au, R->au, t) / r;
    v = spr_lerp(L->av, R->av, t) / r;

    /* Clamp in float before the int cast: casting NaN/inf/huge is UB. */
    if (!(u >= 0.0f)) u = 0.0f;
    else if (u > (float) (tex->width - 1)) u = (float) (tex->width - 1);
    if (!(v >= 0.0f)) v = 0.0f;
    else if (v > (float) (tex->height - 1)) v = (float) (tex->height - 1);
    *tu = (int)u;
    *tv = (int)v;
    *z = Sprite_Z16(r);
    return 1;
}

/*
 * Most sprites face the camera or lie across the view, so that a row of them is at one depth,
 * and a blood splash near the camera covers the whole frame. Then the texel moves by a fixed
 * step, and spr_draw_span's test for a value near a whole number is made on 22-bit fractions.
 */
#define SPR_FRAC 22
typedef struct {
    uint32_t u, v, du, dv;                 /* texel at the pixel, and the step to the next */
    uint32_t slackU, slackV, clearU, clearV;
    uint16_t z;
} SprFlat;

/* Set up a row at one depth; 0 = it is not one. */
static int spr_flat(SprFlat *f, const SprSVert *L, const SprSVert *R, float span,
                    int x0, int x1, const Ren_Texture *tex)
{
    const float one = (float)(1 << SPR_FRAC);
    const float low = L->r < R->r ? L->r : R->r, high = L->r < R->r ? R->r : L->r;
    const float bend = (high - low) / low;
    float       wl, wr, ul, vl, su, sv, u0, v0, eu, ev;

    if (x1 - x0 < 8 || tex->width > 256 || tex->height > 256 || !(bend <= 1.0e-3f))
        return 0;
    f->z = Sprite_Z16(low * (1.0f - 1.0e-6f));       /* one step of depth all along the row */
    if (f->z != Sprite_Z16(high * (1.0f + 1.0e-6f)))
        return 0;
    wl = 1.0f / L->r;
    wr = 1.0f / R->r;
    ul = L->au * wl;
    vl = L->av * wl;
    su = (R->au * wr - ul) / span;
    sv = (R->av * wr - vl) / span;
    u0 = ul + su * ((float)x0 - L->x);
    v0 = vl + sv * ((float)x0 - L->x);
    if (!(u0 > -1.0f && u0 < 257.0f && v0 > -1.0f && v0 < 257.0f && fabsf(su) < 256.0f &&
          fabsf(sv) < 256.0f))
        return 0;
    f->u = (uint32_t)(int32_t)(u0 * one);
    f->v = (uint32_t)(int32_t)(v0 * one);
    f->du = (uint32_t)(int32_t)(su * one);
    f->dv = (uint32_t)(int32_t)(sv * one);
    /* the slack of the other loop, the steps' rounding over 640 pixels (1.5e-4), and twice what
     * a straight line misses of the curve: a quarter of the way times the ratio of depths */
    eu = fabsf(su) * span * bend * 0.5f;
    ev = fabsf(sv) * span * bend * 0.5f;
    if (eu > 0.05f || ev > 0.05f)
        return 0;
    f->slackU = (uint32_t)((2.0e-4f + 5.0e-6f * (float)tex->width + eu) * one);
    f->slackV = (uint32_t)((2.0e-4f + 5.0e-6f * (float)tex->height + ev) * one);
    f->clearU = (1u << SPR_FRAC) - 2u * f->slackU;
    f->clearV = (1u << SPR_FRAC) - 2u * f->slackV;
    return 1;
}

/* spr_draw_span's loop for such a row. */
static int spr_draw_flat(const SprFlat *f, const SprSVert *L, const SprSVert *R, float span,
                         int x0, int x1, const Ren_Texture *tex, const SprPaint *paint,
                         const uint8_t *cm, uint8_t *row, const uint16_t *zrow, uint16_t *zout)
{
    const uint32_t frac = (1u << SPR_FRAC) - 1u, du = f->du, dv = f->dv;
    const uint32_t slackU = f->slackU, slackV = f->slackV, clearU = f->clearU, clearV = f->clearV;
    const uint32_t width = (uint32_t)tex->width, height = (uint32_t)tex->height;
    const uint32_t stride = (uint32_t)tex->stride;
    const uint8_t *pixels = tex->pixels, *tint = paint->tint, *trans = paint->trans;
    const int      z = f->z, blend = paint->blend;
    uint32_t       u = f->u, v = f->v;
    int            x, wrote = 0;

    for (x = x0; x <= x1; x++, u += du, v += dv) {
        uint32_t tu = u >> SPR_FRAC, tv = v >> SPR_FRAC;   /* a negative one: far too large */
        unsigned texel;

        if (zrow != NULL && z > zrow[x])
            continue;
        if ((u & frac) - slackU >= clearU || (v & frac) - slackV >= clearV || tu >= width ||
            tv >= height) {
            int      a = 0, b = 0;
            uint16_t same;
            if (!spr_sample(L, R, span, x, tex, &a, &b, &same))
                continue;
            tu = (uint32_t)a;
            tv = (uint32_t)b;
        }
        texel = pixels[tv * stride + tu];
        if (texel == SPRITE_TRANS_INDEX)
            continue;
        wrote++;
        if (blend == SPRITE_BLEND_SHADOW) {
            row[x] = trans[256u + row[x]];
            continue;
        }
        if (tint != NULL)
            texel = tint[texel];
        if (cm != NULL)
            texel = cm[texel];
        if (blend == SPRITE_BLEND_OVER)
            texel = trans[(texel << 8) | row[x]];
        else if (blend == SPRITE_BLEND_UNDER)
            texel = trans[((unsigned)row[x] << 8) | texel];
        row[x] = (uint8_t)texel;
        if (zout != NULL)
            zout[x] = (uint16_t)z;
    }
    return wrote;
}

/*
 * The local sprite scanline filler: one screen row of the quad. Interpolates
 * the perspective attributes across the span, samples the frame, applies
 * `colormap[row*256 + texel]` per pixel (renderer.md §8 correction — the
 * sprite path reads the colormap per pixel, unlike the baked world spans),
 * skips the transparent index, and honours the `z <= zbuf` stage.
 * Returns the number of pixels written.
 *
 * spr_sample costs three divisions. The loop gets by with one, by multiplying with
 * reciprocals, and calls it only where that could name another texel or depth: when the
 * value lies within a slack of a whole number. The slack covers a dozen float roundings
 * (6e-8 each) of numbers up to the texture size, doubled for the ratio of the depths at the
 * ends; spans with a larger ratio take the definition throughout.
 */
static int spr_draw_span(Ren_DrawState *ds, int y, int x0, int x1,
                         const SprSVert *L, const SprSVert *R,
                         const Ren_Texture *tex, const SprPaint *paint)
{
    const uint8_t *cm = paint->colormap != NULL
                            ? paint->colormap + (size_t)paint->row * SPRITE_COLORMAP_COLS : NULL;
    const float    span = R->x - L->x, inv = 1.0f / span;
    const float    dr = R->r - L->r, du = R->au - L->au, dv = R->av - L->av;
    const float    slackU = 3.0e-5f + 3.0e-6f * (float)tex->width;
    const float    slackV = 3.0e-5f + 3.0e-6f * (float)tex->height;
    const int      quick = span > 0.01f && L->r > 0.0f && R->r > 0.0f && L->r <= 2.0f * R->r &&
                           R->r <= 2.0f * L->r && tex->width <= 4096 && tex->height <= 4096;
    const uint16_t *zrow = ds->zbuf != NULL && ds->zTest
                               ? ds->zbuf + (size_t)y * (size_t)ds->zstride : NULL;
    uint16_t       *zout = ds->zbuf != NULL && ds->zWrite && paint->blend == SPRITE_BLEND_NONE
                               ? ds->zbuf + (size_t)y * (size_t)ds->zstride : NULL;
    uint8_t        *row = ds->fb->pixels + (size_t)y * (size_t)ds->fb->stride;
    SprFlat f;
    int wrote = 0;
    int x;

    if (quick && spr_flat(&f, L, R, span, x0, x1, tex))
        return spr_draw_flat(&f, L, R, span, x0, x1, tex, paint, cm, row, zrow, zout);

    for (x = x0; x <= x1; x++) {
        int      tu = 0, tv = 0, sure = 0;
        uint8_t  texel, color;
        uint16_t z = 0;

        if (quick) {
            const float t = ((float)x - L->x) * inv;
            const float r = L->r + dr * t, w = 1.0f / r;
            const float u = (L->au + du * t) * w, v = (L->av + dv * t) * w;
            const float depth = (r * SPR_Z_SCALE - SPR_Z_OFFSET) * (1.0f / 65536.0f);

            /* outside this range something would be clamped: leave it to spr_sample */
            if (u > slackU && v > slackV && u < 65536.0f && v < 65536.0f &&
                depth > 1.0f && depth < 65000.0f) {
                const float slackZ = 7.0e-4f + 1.3e-6f * depth;
                float       fu, fv, fz;

                tu = (int)u;
                tv = (int)v;
                fu = u - (float)tu;
                fv = v - (float)tv;
                fz = depth - (float)(int)depth;
                z = (uint16_t)(65535 - (int)depth);
                sure = fu > slackU && fu < 1.0f - slackU && fv > slackV && fv < 1.0f - slackV &&
                       fz > slackZ && fz < 1.0f - slackZ;
                if (tu > tex->width - 1) tu = tex->width - 1;
                if (tv > tex->height - 1) tv = tex->height - 1;
            }
        }
        if (!sure && !spr_sample(L, R, span, x, tex, &tu, &tv, &z))
            continue;

        texel = tex->pixels[(size_t)tv * (size_t)tex->stride + (size_t)tu];
        if (texel == SPRITE_TRANS_INDEX)
            continue;                       /* transparent: no colour, no Z */
        if (zrow != NULL && z > zrow[x])
            continue;
        if (paint->tint)
            texel = paint->tint[texel];
        color = cm ? cm[texel] : texel;
        switch (paint->blend) {
        case SPRITE_BLEND_OVER:   color = paint->trans[((size_t)color << 8) | row[x]]; break;
        case SPRITE_BLEND_UNDER:  color = paint->trans[((size_t)row[x] << 8) | color]; break;
        case SPRITE_BLEND_SHADOW: color = paint->trans[((size_t)1 << 8) | row[x]];     break;
        default:                  break;
        }
        row[x] = color;
        wrote++;
        if (zout != NULL)
            zout[x] = z;
    }
    return wrote;
}

/*
 * Scan-convert a convex, screen-clipped polygon: one span per covered row.
 * The project.h coverage convention: pixels sit at integer coordinates, and (x, y) is
 * covered when it lies in [left, right) x [top, bottom) of the polygon, so a sprite and a
 * world face with the same edge end at the same pixel.
 */
static int spr_fill_convex(Ren_DrawState *ds, const SprSVert *v, int n,
                           const Ren_Texture *tex, const SprPaint *paint)
{
    float minY = v[0].y, maxY = v[0].y;
    int yStart, yEnd, y;
    int wrote = 0;
    int i;

    for (i = 1; i < n; i++) {
        if (v[i].y < minY) minY = v[i].y;
        if (v[i].y > maxY) maxY = v[i].y;
    }
    yStart = (int)ceilf(minY);
    yEnd = (int)ceilf(maxY) - 1;
    if (yStart < ds->clipY0) yStart = ds->clipY0;
    if (yEnd > ds->clipY1) yEnd = ds->clipY1;
    if (ds->zbuf != NULL && ds->zNeed != NULL && yStart <= yEnd) {
        /* every pixel spr_draw_span can touch, a column to spare for the rounding */
        float minX = v[0].x, maxX = v[0].x, near = v[0].r, least = v[0].r;
        int   x0, x1;

        for (i = 1; i < n; i++) {
            if (v[i].x < minX) minX = v[i].x;
            if (v[i].x > maxX) maxX = v[i].x;
            if (v[i].r > near) near = v[i].r;
            if (v[i].r < least) least = v[i].r;
        }
        x0 = minX > (float)ds->clipX0 + 1.0f ? (int)minX - 1 : ds->clipX0;
        x1 = maxX < (float)ds->clipX1 - 1.0f ? (int)maxX + 1 : ds->clipX1;
        if (x0 > x1 || (!ds->zNeed(ds, x0, yStart, x1, yEnd, near, least) && ds->zTest))
            return 0;
    }

    for (y = yStart; y <= yEnd; y++) {
        float cy = (float)y;
        SprSVert L = v[0], R = v[0];
        int have = 0;
        float xL = 0.0f, xR = 0.0f;

        for (i = 0; i < n; i++) {
            const SprSVert *A = &v[i];
            const SprSVert *B = &v[(i + 1) % n];
            float dy = B->y - A->y;
            float t, x;
            SprSVert X;

            if (dy == 0.0f)
                continue;
            if (!((A->y <= cy && B->y > cy) || (B->y <= cy && A->y > cy)))
                continue;
            t = (cy - A->y) / dy;
            X.x = spr_lerp(A->x, B->x, t);
            X.au = spr_lerp(A->au, B->au, t);
            X.av = spr_lerp(A->av, B->av, t);
            X.r = spr_lerp(A->r, B->r, t);
            x = X.x;
            if (!have) {
                L = R = X;
                xL = xR = x;
                have = 1;
            } else if (x < xL) {
                L = X; xL = x;
            } else if (x > xR) {
                R = X; xR = x;
            }
        }
        if (!have)
            continue;

        {
            int x0 = (int)ceilf(xL);
            int x1 = (int)ceilf(xR) - 1;
            if (x0 < ds->clipX0) x0 = ds->clipX0;
            if (x1 > ds->clipX1) x1 = ds->clipX1;
            if (x0 <= x1)
                wrote += spr_draw_span(ds, y, x0, x1, &L, &R, tex, paint);
        }
    }
    return wrote;
}

/* Billboard axes + half-extents for a spritetype. Returns 0 for an invalid
 * spritetype. Port decisions (README): size is the full world height; the
 * width preserves the frame aspect; FULL/VECTOR need actor angles this API
 * does not carry and fall back to camera-facing. */
static int spr_billboard_axes(int spritetype, const Ren_View *v,
                              float frameAspect, Ren_Vec3 *axRight,
                              Ren_Vec3 *axUp, float *hw, float *hh)
{
    if (spritetype < SPRITE_TYPE_MIN || spritetype > SPRITE_TYPE_MAX)
        return 0;

    *hh = 0.5f;                 /* caller scales by size below */
    *hw = 0.5f * frameAspect;

    switch (spritetype) {
    case SPRITE_TYPE_VERTICAL: {
        /* upright: vertical axis is world +Z, horizontal axis is the
         * horizontal perpendicular of the view direction (cylinder
         * billboard). Degenerate straight-up/down view falls back to the
         * camera right. */
        Ren_Vec3 h = Ren_V3Cross(v->forward, Ren_V3(0.0f, 0.0f, 1.0f));
        float len2 = Ren_V3Dot(h, h);
        if (!(len2 > 1e-12f))
            h = v->right;
        else
            h = Ren_V3Scale(h, 1.0f / sqrtf(len2));
        *axRight = h;
        *axUp = Ren_V3(0.0f, 0.0f, 1.0f);
        break;
    }
    case SPRITE_TYPE_FLOOR:
        /* Flat in the world XY plane, normal +Z — SetupRenderSprite case 2 at
         * yaw 0 (the decomp spins these in-plane axes by angle[3], which this
         * no-angle API does not carry; Sprite_DrawQuadOriented applies it). */
        *axRight = Ren_V3(0.0f, -1.0f, 0.0f);
        *axUp = Ren_V3(1.0f, 0.0f, 0.0f);
        break;
    case SPRITE_TYPE_FULL:
    case SPRITE_TYPE_VECTOR:
    case SPRITE_TYPE_CAMERA:
    default:
        /* CAMERA (4) is the view-aligned quad. FULL (0) and VECTOR (3) are the
         * decomp's entity-angle / supplied-normal rotations (cases 0 and 3);
         * this no-angle API cannot reproduce them, so they fall back to
         * camera-facing here — use Sprite_DrawQuadOriented / Sprite_OrientationBasis
         * for the decomp orientation. VERTICAL (1) above is the port's
         * cylindrical upright, not the decomp case 1 (also an entity rotation). */
        *axRight = v->right;
        *axUp = v->up;
        break;
    }
    return 1;
}

static Ren_Vec3 spr_vnorm(Ren_Vec3 a)
{
    float l = sqrtf(Ren_V3Dot(a, a));
    return (l > 0.0f) ? Ren_V3Scale(a, 1.0f / l) : a;
}

/* A quad in its own plane: offsets along the width and height axes from the origin. */
typedef struct {
    float left, right, top, bottom;
    int   mirror;
} SprExtent;

/*
 * Shared draw tail: build the four world corners from the (unit) width/height
 * axes and the extents, near-plane clip in world space (the quad is planar, so
 * the clip is exact and keeps the texel attributes linear), project with the
 * corrected engine projection (projection.md §1/§4 — fx = width/vpFov,
 * fy = fx*aspect, centre offset by -0.5, true 1/w divide; same convention as
 * project.c / Proj_Face), clip to the draw-state rect in pixel-BOUND space
 * [clipX0, clipX1+1] x [clipY0, clipY1+1], and spr_fill_convex fills it. Sprite_DrawQuad and
 * Sprite_DrawQuadOriented differ ONLY in how they choose axR/axU.
 */
static int spr_corners(SprSVert *sv, const Ren_DrawState *ds, const Ren_Texture *frame,
                       Ren_Vec3 worldPos, Ren_Vec3 axR, Ren_Vec3 axU, const SprExtent *e,
                       const Ren_View *v)
{
    SprWVert wv[SPR_MAX_CLIP];             /* the near plane can add a corner */
    int n, i;

    /* Corners TL, TR, BR, BL with texture coords in texel units:
     * u in [0, width], v in [0, height] so u>>0 floor samples texels
     * 0..width-1 across the open span. */
    {
        const float u0 = e->mirror ? (float)frame->width : 0.0f;
        const float u1 = (float)frame->width - u0;
        const float us[4] = { u0, u1, u1, u0 };
        const float vs[4] = { 0.0f, 0.0f,
                              (float)frame->height, (float)frame->height };
        const float ss[4] = { e->left, e->right, e->right, e->left };
        const float tt[4] = { e->top, e->top, e->bottom, e->bottom };

        for (i = 0; i < 4; i++) {
            Ren_Vec3 p = worldPos;
            p = Ren_V3Add(p, Ren_V3Scale(axR, ss[i]));
            p = Ren_V3Add(p, Ren_V3Scale(axU, tt[i]));
            wv[i].p = p;
            wv[i].u = us[i];
            wv[i].v = vs[i];
        }
    }

    n = spr_clip_world_near(wv, 4, v->origin, v->forward);
    if (n < 3)
        return 0;

    {
        const float vp = (v->vpFov > 0.0f) ? v->vpFov : 1.5f;
        const float fx = (float)v->width / vp;
        const float fy = fx * v->aspect;
        const float cx = v->centreX - 0.5f;
        const float cy = v->centreY - 0.5f;

        for (i = 0; i < n; i++) {
            Ren_Vec3 d = Ren_V3Sub(wv[i].p, v->origin);
            float wgt = Ren_V3Dot(d, v->forward);
            float rx = Ren_V3Dot(d, v->right);
            float ry = Ren_V3Dot(d, v->up);
            float r;

            if (!(wgt > 0.0f))
                return 0; /* near clip failed numerically — reject the quad */
            r = 1.0f / wgt;
            sv[i].x = cx + fx * (rx * r);
            sv[i].y = cy - fy * (ry * r);
            sv[i].au = wv[i].u * r;
            sv[i].av = wv[i].v * r;
            sv[i].r = r;
            if (!spr_finite(sv[i].x) || !spr_finite(sv[i].y)
                || !spr_finite(sv[i].au) || !spr_finite(sv[i].av)
                || !spr_finite(sv[i].r))
                return 0;
        }
    }

    /* Clip to the draw-state rectangle, half a pixel beyond its outer pixels, as the world
     * is ([-0.5, dim - 0.5]). Coverage is then decided per pixel in spr_fill_convex, and
     * the integer clamps there guarantee containment. */
    n = spr_clip_screen_half(sv, n, 0, 1, (float)ds->clipX0 - 0.5f);
    if (n < 3) return 0;
    n = spr_clip_screen_half(sv, n, 0, 0, (float)ds->clipX1 + 0.5f);
    if (n < 3) return 0;
    n = spr_clip_screen_half(sv, n, 1, 1, (float)ds->clipY0 - 0.5f);
    if (n < 3) return 0;
    n = spr_clip_screen_half(sv, n, 1, 0, (float)ds->clipY1 + 0.5f);
    return n < 3 ? 0 : n;
}

static int spr_render_centred(Ren_DrawState *ds, const Ren_Texture *frame,
                              Ren_Vec3 worldPos, Ren_Vec3 axR, Ren_Vec3 axU,
                              float hw, float hh, int row, const Ren_View *v)
{
    SprExtent e = { -hw, hw, hh, -hh, 0 };
    SprPaint  p = { NULL, NULL, g_colormap, row, SPRITE_BLEND_NONE };
    SprSVert  sv[SPR_MAX_CLIP];
    int       n = spr_corners(sv, ds, frame, worldPos, axR, axU, &e, v);

    return n == 0 ? 0 : spr_fill_convex(ds, sv, n, frame, &p);
}

int Sprite_DrawQuad(Ren_DrawState *ds, const Ren_Texture *frame,
                    Ren_Vec3 worldPos, float size, int spritetype,
                    uint8_t colormapRow, const Ren_View *v)
{
    Ren_Vec3 axR, axU;
    float hw, hh;
    int row;

    if (!ds || !frame || !v || !ds->fb || !ds->fb->pixels)
        return -1;
    if (!frame->pixels || frame->width <= 0 || frame->height <= 0
        || frame->stride < frame->width)
        return 0;
    if (!(size > 0.0f) || !spr_finite(size))
        return 0;
    if (!spr_finite(worldPos.x) || !spr_finite(worldPos.y)
        || !spr_finite(worldPos.z))
        return 0;
    if (!spr_billboard_axes(spritetype, v,
                            (float)frame->width / (float)frame->height,
                            &axR, &axU, &hw, &hh))
        return 0;

    hw *= size;
    hh *= size;

    row = (int)colormapRow;
    if (g_colormap && row > (int)SPRITE_COLORMAP_ROWS - 1)
        row = (int)SPRITE_COLORMAP_ROWS - 1;

    return spr_render_centred(ds, frame, worldPos, axR, axU, hw, hh, row, v);
}

/*
 * SetupRenderSprite 0x4909f0 orientation, transcribed per case (float32; the
 * original ran x87 80-bit intermediates, so values agree to ~1e-6). ang = the
 * sprite's three Euler angles (record floats [3],[4],[5]); normal = the
 * supplied direction for VECTOR; eye/pos aim CAMERA. The out params up, right,
 * nrm are the three rows of the orientation matrix the decomp writes to
 * DAT_006b7390..0x006b73b0 (row0 = up, row1 = right, row2 = normal). Each case
 * is cited to its SetupRenderSprite case label. The rows are unit and mutually
 * orthogonal for every case (asserted in the lane tests).
 */
static void spr_decomp_basis(int spritetype, Ren_Vec3 ang, Ren_Vec3 normal,
                             Ren_Vec3 eye, Ren_Vec3 pos,
                             Ren_Vec3 *up, Ren_Vec3 *right, Ren_Vec3 *nrm)
{
    const float PI2 = 1.5707964f; /* the decomp's pi/2 offset on angle[3] */
    float a3 = ang.x, a4 = ang.y, a5 = ang.z;

    switch (spritetype) {
    case SPRITE_TYPE_FULL: { /* case 0: full 3-angle rotation of the entity */
        float f14 = cosf(a5), f15 = sinf(a4), f10 = sinf(a5), f11 = cosf(a4);
        float f12 = sinf(a3 - PI2), f13 = cosf(a3 - PI2);
        float f6 = f15, f5 = f10 * f6, f1 = f11, f4 = f14 * f1;
        float f2 = -f12, f3 = f13;
        *up    = Ren_V3(f2 * f4 - f5, f1 * f3, f2 * (f10 * f1) + (f14 * f6));
        *right = Ren_V3(f14 * f3, -f2, f10 * f3);
        *nrm   = Ren_V3(-(-f12 * (f14 * f6)) - (f10 * f1), -(f6 * f3),
                        f4 - f2 * f5);
        break;
    }
    case SPRITE_TYPE_VERTICAL: { /* case 1: 3-angle rotation, alt convention */
        float f14 = cosf(a5), f15 = sinf(a5), f10 = sinf(a4);
        float f11 = sinf(a3 - PI2), f12 = cosf(a3 - PI2), f13 = cosf(a4);
        float f6 = f14, f1 = f15, f2 = f10, f3 = f12, f4 = -f11, f5 = f13;
        *up    = Ren_V3(-(f6 * f4) - f12 * (f15 * f2), f5 * f3,
                        f3 * (f14 * f2) - f1 * f4);
        *right = Ren_V3(f6 * f3 - (-f11) * (f15 * f2), f5 * f4,
                        f1 * f3 + f4 * (f14 * f2));
        *nrm   = Ren_V3(-(f1 * f5), -f2, f6 * f5);
        break;
    }
    case SPRITE_TYPE_FLOOR: { /* case 2: flat in world XY, normal +Z, spun by a3 */
        float s = sinf(a3 - PI2), c = cosf(a3 - PI2);
        *up    = Ren_V3(-s, c, 0.0f);
        *right = Ren_V3(c, s, 0.0f);
        *nrm   = Ren_V3(0.0f, 0.0f, 1.0f);
        break;
    }
    case SPRITE_TYPE_VECTOR: { /* case 3: orthonormalise about a supplied normal */
        Ren_Vec3 C = spr_vnorm(Ren_V3(normal.x, normal.y, normal.z + 0.25f));
        Ren_Vec3 A = Ren_V3(-sinf(a3 - PI2), cosf(a3 - PI2), 0.0f);
        Ren_Vec3 B;
        /* Degenerate guard (audit): if the supplied normal collapses (e.g.
         * (0,0,-0.25)), fall back to +Z so the basis is not all-zero. */
        if (Ren_V3Dot(C, C) < 1e-12f) C = Ren_V3(0.0f, 0.0f, 1.0f);
        B = spr_vnorm(Ren_V3Cross(C, A));
        if (Ren_V3Dot(B, B) < 1e-12f) {           /* A parallel to C: pick a perpendicular */
            A = (fabsf(C.x) < 0.9f) ? Ren_V3(1.0f, 0.0f, 0.0f) : Ren_V3(0.0f, 1.0f, 0.0f);
            B = spr_vnorm(Ren_V3Cross(C, A));
            A = Ren_V3Cross(B, C);
        } else {
            A = spr_vnorm(Ren_V3Cross(B, C));
        }
        *up = A; *right = B; *nrm = C;
        break;
    }
    case SPRITE_TYPE_CAMERA:
    default: { /* case 4: cylindrical — up = world +Z, normal = horizontal to eye */
        Ren_Vec3 d = Ren_V3(eye.x - pos.x, eye.y - pos.y, 0.0f);
        float len = sqrtf(Ren_V3Dot(d, d));
        *up = Ren_V3(0.0f, 0.0f, 1.0f);
        /* The decomp skips the normalise when the horizontal distance is < 5
         * (a near-eye degenerate that leaves the width row stale). The port
         * normalises for any nonzero distance and only special-cases the exact
         * coincidence, so the basis is always finite. */
        if (len > 0.0f) {
            d = Ren_V3Scale(d, 1.0f / len);
            *nrm   = d;
            *right = Ren_V3(-d.y, d.x, 0.0f);
        } else {
            /* eye directly above the sprite (audit): horizontal is undefined;
             * use a valid orthonormal basis (right x up == normal) instead of a
             * rank-2 zero vector. */
            *nrm   = Ren_V3(1.0f, 0.0f, 0.0f);
            *right = Ren_V3(0.0f, 1.0f, 0.0f);
        }
        break;
    }
    }
}

int Sprite_OrientationBasis(int spritetype, Ren_Vec3 angles, Ren_Vec3 normal,
                            const Ren_View *v, Ren_Vec3 worldPos,
                            SpriteBasis *out)
{
    if (!v || !out)
        return 0;
    if (spritetype < SPRITE_TYPE_MIN || spritetype > SPRITE_TYPE_MAX)
        return 0;
    spr_decomp_basis(spritetype, angles, normal, v->origin, worldPos,
                     &out->up, &out->right, &out->normal);
    return 1;
}

int Sprite_DrawQuadOriented(Ren_DrawState *ds, const Ren_Texture *frame,
                            Ren_Vec3 worldPos, float size, int spritetype,
                            uint8_t colormapRow, const Ren_View *v,
                            Ren_Vec3 angles, Ren_Vec3 normal)
{
    SpriteBasis b;
    float hw, hh;
    int row;

    if (!ds || !frame || !v || !ds->fb || !ds->fb->pixels)
        return -1;
    if (!frame->pixels || frame->width <= 0 || frame->height <= 0
        || frame->stride < frame->width)
        return 0;
    if (!(size > 0.0f) || !spr_finite(size))
        return 0;
    if (!spr_finite(worldPos.x) || !spr_finite(worldPos.y)
        || !spr_finite(worldPos.z))
        return 0;
    if (spritetype < SPRITE_TYPE_MIN || spritetype > SPRITE_TYPE_MAX)
        return 0;

    spr_decomp_basis(spritetype, angles, normal, v->origin, worldPos,
                     &b.up, &b.right, &b.normal);

    hw = 0.5f * ((float)frame->width / (float)frame->height) * size;
    hh = 0.5f * size;

    row = (int)colormapRow;
    if (g_colormap && row > (int)SPRITE_COLORMAP_ROWS - 1)
        row = (int)SPRITE_COLORMAP_ROWS - 1;

    return spr_render_centred(ds, frame, worldPos, b.right, b.up, hw, hh, row, v);
}

/* ================================================================== */
/* World actors                                                        */
/* ================================================================== */

int Sprite_ActorVisible(uint32_t flags, int type)
{
    /* 0x479c20 leaves carried actors out of the view list; 0x4907a0 gives hidden ones,
     * brushes and beam types (>= 5) no quad; 0x486ac0 holds back the goggles-only. */
    return (flags & (SPRITE_AF_CARRIED | SPRITE_AF_NOSPRITE | SPRITE_AF_POLYOBJ |
                     SPRITE_AF_GOGGLES)) == 0u &&
           type >= SPRITE_TYPE_MIN && type <= SPRITE_TYPE_MAX;
}

int Sprite_ActorBlend(uint32_t flags)
{
    if (flags & SPRITE_AF_BLEND)
        return SPRITE_BLEND_OVER;
    return (flags & SPRITE_AF_BLEND_REV) ? SPRITE_BLEND_UNDER : SPRITE_BLEND_NONE;
}

int Sprite_LightRow(int stored)
{
    int light = stored + 20;

    if (light > 127)
        light = 127;
    else if (light < 32)                  /* vp_ambientlight */
        light = 32;
    return (255 - light) >> 2;
}

/* Where an actor's quad is: its axes, its extent along them, and its anchor. 0 = there is none. */
static int spr_place(const SpriteFrame *frame, const Sprite_Actor *a, const Ren_View *v,
                     SpriteBasis *b, SprExtent *e, Ren_Vec3 *pos)
{
    float lift;

    if (!frame->pixels || frame->width <= 0 || frame->height <= 0 ||
        !(a->hscale > 0.0f) || !(a->vscale > 0.0f) || !spr_finite(a->hscale) ||
        !spr_finite(a->vscale) || !spr_finite(a->pos.x) || !spr_finite(a->pos.y) ||
        !spr_finite(a->pos.z) || !spr_finite(a->lift) ||
        (a->blend == SPRITE_BLEND_SHADOW && a->trans == NULL))
        return 0;
    if (a->type == SPRITE_TYPE_CAMERA) {  /* 0x4909f0: none within 5 units of the eye */
        float dx = v->origin.x - a->pos.x, dy = v->origin.y - a->pos.y;
        if (dx * dx + dy * dy < 25.0f)
            return 0;
    }
    /* A vector sprite's supplied direction is the third row of the view matrix. */
    if (!Sprite_OrientationBasis(a->type, a->angles, v->forward, v, a->pos, b))
        return 0;

    if (a->mirror) {
        e->left  = (float)(frame->originX - frame->width);
        e->right = (float)frame->originX;
    } else {
        e->left  = (float)-frame->originX;
        e->right = (float)(frame->width - frame->originX);
    }
    e->left  *= a->hscale;
    e->right *= a->hscale;
    e->top    = a->vscale * (float)frame->originY;
    e->bottom = a->vscale * (float)(frame->originY - frame->height);
    e->mirror = a->mirror != 0;

    lift = a->lift;
    if (a->type == SPRITE_TYPE_VECTOR) {  /* raised until its lowest corner is clear */
        const float w[2] = { e->left, e->right }, h[2] = { e->top, e->bottom };
        float far2 = 0.0f, clear;
        int   i;
        for (i = 0; i < 4; i++) {
            float x = b->right.x * w[i & 1] + b->up.x * h[i >> 1];
            float y = b->right.y * w[i & 1] + b->up.y * h[i >> 1];
            if (x * x + y * y > far2)
                far2 = x * x + y * y;
        }
        clear = (1.0f - b->normal.z * b->normal.z) * far2;
        clear = clear > 0.0f ? sqrtf(clear) : 0.0f;
        if (clear > lift)
            lift = clear;
    }
    *pos = a->pos;
    pos->z += lift;
    return 1;
}

int Sprite_ActorCorners(const SpriteFrame *frame, const Sprite_Actor *a, const Ren_View *v,
                        Ren_Vec3 corner[4])
{
    SpriteBasis b;
    SprExtent   e;
    Ren_Vec3    pos;
    int         i;

    if (!spr_place(frame, a, v, &b, &e, &pos))
        return 0;
    for (i = 0; i < 4; i++)
        corner[i] = Ren_V3Add(Ren_V3Add(pos, Ren_V3Scale(b.right, i == 0 || i == 3 ? e.left : e.right)),
                              Ren_V3Scale(b.up, i < 2 ? e.top : e.bottom));
    return 1;
}

int Sprite_ActorQuad(const Ren_DrawState *ds, const SpriteFrame *frame, const Sprite_Actor *a,
                     const Ren_View *v, SpriteQuad *out)
{
    Ren_DrawState at;
    SpriteBasis b;
    SprExtent   e;
    Ren_Vec3    pos;

    if (!ds || !frame || !a || !v || !ds->fb || !ds->fb->pixels)
        return -1;
    if (!spr_place(frame, a, v, &b, &e, &pos))
        return 0;
    out->tint  = a->tint;
    out->trans = a->trans;
    out->colormap = g_colormap;
    out->blend = a->trans ? a->blend : SPRITE_BLEND_NONE;
    out->row   = a->row < 0 ? 0 : (a->row > (int)SPRITE_COLORMAP_ROWS - 1
                                   ? (int)SPRITE_COLORMAP_ROWS - 1 : a->row);
    Ren_TextureInit(&out->tex, frame->pixels, frame->width, frame->height, frame->width);
    /* 0x48f250 stops every polygon, world or sprite, half a pixel short of the far
     * edges, so the last column and row are never drawn. */
    at = *ds;
    if (at.clipX1 > v->width - 2)
        at.clipX1 = v->width - 2;
    if (at.clipY1 > v->height - 2)
        at.clipY1 = v->height - 2;
    out->clipX1 = at.clipX1;
    out->clipY1 = at.clipY1;
    out->n = spr_corners(out->corner, &at, &out->tex, pos, b.right, b.up, &e, v);
    return out->n;
}

int Sprite_FillQuad(const Ren_DrawState *ds, const SpriteQuad *q)
{
    Ren_DrawState at = *ds;
    SprPaint      p;

    if (at.clipX1 > q->clipX1)
        at.clipX1 = q->clipX1;
    if (at.clipY1 > q->clipY1)
        at.clipY1 = q->clipY1;
    p.tint  = q->tint;
    p.trans = q->trans;
    p.colormap = q->colormap;
    p.row   = q->row;
    p.blend = q->blend;
    return spr_fill_convex(&at, q->corner, q->n, &q->tex, &p);
}

int Sprite_DrawActor(Ren_DrawState *ds, const SpriteFrame *frame,
                     const Sprite_Actor *a, const Ren_View *v)
{
    SpriteQuad q;
    int        n = Sprite_ActorQuad(ds, frame, a, v, &q);

    return n > 0 ? Sprite_FillQuad(ds, &q) : n;
}
