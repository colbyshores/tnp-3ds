/*
 * gpu_scene.c - see gpu_scene.h.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "gpu_scene.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../render/view/view.h"
#include "../render/world/world.h"
#include "../resource/resource.h"
#include "../tex/liquid.h"
#include "../tex/tex.h"
#include "gpu_atlas.h"
#include "gpu_walk.h"
#include "pal.h"

#define DRAWS       3072
#define GROUPS      1024                  /* a power of two */
#define LIQUIDS     64
#define SPRITES     1024
#define SPRITE_NONE 0xffffffffu
#define BATCHES     2048
#define NO_BATCH    0xffffu
#define NOT_MADE    0xffffu               /* in `made`: no face wears this texture */
#ifndef GPU_SPRITE_BYTES                  /* sprite pictures kept, as RGBA5551 */
#define GPU_SPRITE_BYTES (16u * 1024u * 1024u)
#endif

typedef struct { int id, w, h; unsigned flags; uint32_t when; } Texture; /* id 0 = none, -1 = not there yet; tried in picture `when` */
typedef struct {                          /* faces of one state */
    int      texture, light, lasting, count, last;       /* `last`: the newest face in P.chain */
    uint16_t lights;
    float    shift[2];
} Group;
/* Where three corners of a brush were when the lasting ones were made; is it still there in picture `when`? */
typedef struct { float at[3][3]; const MapFace *face; uint32_t when; int is; } Still;
/* The same for faces that never change, worked out when the map is loaded; what a picture has of them. */
typedef struct { int texture, light, count; uint16_t *to; } Batch;
typedef struct { uint32_t key, used; int id, w, h; } Sheet;

static struct {
    int       on, look, green;
    uint8_t   gamma[256], rgba[256][4], palette[768];
    float     line[2];
    /* the map */
    const Map *map;
    uint32_t  level;
    int       mapLook;                    /* the look and the factor the corners were made for */
    float     mapBrighter, brighter;
    int       texelGamma, stale;          /* `stale`: made with another setting */
    uint8_t   texels[256];
    uint8_t   stretch[256];
    uint32_t  textures;
    Texture  *texture;                    /* by the map's texture numbers */
    int16_t  *liquid;                     /* the same: entry + 1 of LIQUID.TXT */
    Texture   chip[LIQUIDS][16];          /* its pictures */
    uint32_t *first;                      /* per face: its first corner in the lasting ones... */
    uint32_t *firstIndex;                 /* ...and in `index` */
    uint16_t *index;                      /* n - 2 triples a face, among all corners of the map */
    uint16_t *batch;                      /* per face: its place in `fixed`, or NO_BATCH */
    Batch    *fixed;                      /* states that faces of the BSP can have by themselves */
    int       fixedCount;
    GpuSeen  *seen;                       /* room for all faces */
    WorldFace *rest;                      /* those of them that need more than their batch */
    uint16_t *polyOf;                     /* per face: its brush + 1 */
    Still    *still;                      /* per brush */
    uint32_t  picturesMade;
    int       told;
    int       order[BATCHES];             /* batches of this picture, as they were first met */
    uint16_t *made;                       /* per face: the texture its (u, v) are for */
    GpuPlace *place;
    int       page[GPU_PAGES];
    int       lasting;                    /* the lasting corners are there */
    /* sprites */
    Sheet     sheet[SPRITES];
    uint32_t  clock, begun;               /* counts sprites; its value at Gpu_Begin */
    size_t    sheetBytes;
    /* the picture */
    const Ren_View *view;
    GpuLight  light[16];
    int       lights, mostLights;         /* there are; one draw may have */
    float     seconds;
    Group     group[GROUPS];
    int       groupOrder[GROUPS], groups;
    int32_t  *chain;                      /* face << 0, linked: [i * 2] = face, [i * 2 + 1] = the one before */
    int       chainCap, chained;
    pal_gpu_draw draw[DRAWS];
    int       draws;
    pal_gpu_picture picture;
    pal_gpu_light   lamp[16];
    GpuStats  stats;
} *P;

int Gpu_On(void) { return P != NULL && P->on; }
const GpuStats *Gpu_Stats(void) { static const GpuStats none; return P != NULL ? &P->stats : &none; }
void Gpu_SetGreenOnly(int on) { if (P != NULL) P->green = on != 0; }
void Gpu_SetLook(int look) { if (P != NULL && look >= 0 && look < GPU_LOOKS) P->look = look; }

void Gpu_SetBrightness(float factor) { if (P != NULL && factor > 0.0f) P->brighter = factor < 8.0f ? factor : 8.0f; }

void Gpu_SetTexelGamma(int on)
{
    if (P != NULL && P->texelGamma != (on != 0)) {
        P->texelGamma = on != 0;
        P->stale = 1;
    }
}

void Gpu_SetGamma(float gamma, float brightness, float contrast)
{
    if (P == NULL)
        return;
    P->stale |= P->texelGamma;            /* the textures have it in them */
    GpuLight_Gamma(gamma, brightness, contrast, P->gamma);
    GpuLight_Line(P->gamma, &P->line[0], &P->line[1]);
    P->line[1] /= 255.0f;
}

int Gpu_Start(void)
{
    pal_gpu_info info;

    if (Gpu_On())
        return 1;
    if (P == NULL && (P = PAL_Mem_Alloc(sizeof *P)) == NULL)
        return 0;
    P->on = PAL_Gpu_Open();
    P->mostLights = PAL_Gpu_Info(&info) && info.lights > 0 ? info.lights : 16;
    P->brighter = 1.0f;
    Gpu_SetGamma(0.8f, 0.5f, 0.5f);
    PAL_Log(P->on ? "GPU: in use" : "GPU: there is none, the software renderer goes on");
    return P->on;
}

/* Something of the picture had no room. The census of all maps says that it cannot happen (gpu_scene_selftest);
 * if it does, the log has it once. */
static void no_room(const char *what)
{
    char line[120];

    if (P->told)
        return;
    P->told = 1;
    snprintf(line, sizeof line, "GPU: no room for more %.30s in one picture, some of it is missing", what);
    PAL_Log(line);
}

/* ---- textures ---------------------------------------------------------------- */

static int power_of_two(int n) { return n >= 8 && n <= 1024 && (n & (n - 1)) == 0; }

/* The 256 colours as they are, without gamma (note, 3); index 0 is a hole where there are any. The
 * original's cards had 5 bits a channel, cut and not rounded (note, 8.1), and its look keeps that. */
static void colors(void)
{
    const uint8_t *pal = Tex_Palette();
    int            i, k;

    if (pal == NULL)
        return;
    memcpy(P->palette, pal, sizeof P->palette);
    for (i = 0; i < 256; i++)
        P->texels[i] = P->texelGamma ? P->gamma[i] : (uint8_t) i;
    for (i = 0; i < 256; i++) {
        for (k = 0; k < 3; k++)
            P->rgba[i][k] = i == 0 ? 0u : P->look != GPU_LOOK_ORIGINAL ? P->texels[pal[i * 3 + k]]
                                               : (uint8_t) ((P->texels[pal[i * 3 + k]] >> 3) * 255 / 31);
        P->rgba[i][3] = i == 0 ? 0u : 255u;
    }
}

static int same_name(const char *a, const char *b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++)
        if ((*a >= 'A' && *a <= 'Z' ? *a + 32 : *a) != (*b >= 'A' && *b <= 'Z' ? *b + 32 : *b))
            return 0;
    return *a == *b;
}

/* CLAMP.TXT (0x4862e0): "name U|V|UV", ';' to the end of the line is a comment. */
static unsigned clamp_flags(const char *text, size_t size, const char *name)
{
    size_t i = 0;

    while (text != NULL && i < size) {
        char word[2][32] = { "", "" };
        int  w, n;

        for (w = 0; w < 2; w++) {
            while (i < size && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r'))
                i++;
            for (n = 0; i < size && text[i] != ' ' && text[i] != '\t' && text[i] != '\r' &&
                        text[i] != '\n' && text[i] != ';'; i++)
                if (n < 31)
                    word[w][n++] = text[i];
            word[w][n] = '\0';
        }
        while (i < size && text[i++] != '\n') { }
        if (word[0][0] != '\0' && same_name(word[0], name))
            return (same_name(word[1], "U") || same_name(word[1], "UV") ? PAL_GPU_CLAMP_U : 0u) |
                   (same_name(word[1], "V") || same_name(word[1], "UV") ? PAL_GPU_CLAMP_V : 0u);
    }
    return 0u;
}

/* As many of the TEX file's four as have 8 texels on each side; a chip may not take smaller ones. */
static int mips_of(int w, int h)
{
    int n = 1;

    while (n < (int) TEX_MIP_LEVELS && w >> n >= 8 && h >> n >= 8)
        n++;
    return n;
}

static void load_textures(const Map *map)
{
    void    *text = NULL;
    size_t   size = 0;
    uint32_t i;

    (void) Resource_LoadFile("clamp.txt", &text, &size);
    for (i = 0; i < map->textureCount; i++) {
        const char *name = map->textureNames + (size_t) i * MAP_TEXTURENAME_LEN;
        Texture    *t = &P->texture[i];
        TexMip      mip[TEX_MIP_LEVELS];
        char        path[128];
        Tex        *tex;
        int         k;

        t->id = 0;
        P->liquid[i] = (int16_t) (Tex_LiquidFind(name) + 1);
        if (Map_TexturePath(map, (uint16_t) i, path, sizeof path) != MAP_OK ||
            (tex = Tex_Load(path)) == NULL)
            continue;
        t->w = Tex_Width(tex);
        t->h = Tex_Height(tex);
        t->flags = clamp_flags((const char *) text, size, name);
        if (Tex_GetMips(tex, mip) == TEX_OK && power_of_two(t->w) && power_of_two(t->h) &&
            (t->id = PAL_Gpu_Texture(t->w, t->h, mips_of(t->w, t->h), t->flags)) != 0)
            for (k = 0; k < mips_of(t->w, t->h); k++) {
                PAL_Gpu_TextureLoad(t->id, k, mip[k].pixels, (const uint8_t (*)[4]) P->rgba);
                P->stats.textureBytes += (t->w >> k) * (t->h >> k) * 2;
            }
        P->stats.textures += t->id != 0;
        Tex_Free(tex);
    }
    Resource_Free(text);
}

/* The picture a face wears now; shift for (u, v). NULL = none. */
static const Texture *face_texture(const MapFace *f, float shift[2])
{
    int entry, frame, sequence;

    shift[0] = shift[1] = 0.0f;
    if (f->textureId >= P->textures)
        return NULL;
    entry = P->liquid[f->textureId] - 1;
    if (entry >= 0 && entry < LIQUIDS && Tex_LiquidChip(entry, P->seconds, &frame, shift, &sequence)) {
        Texture *t = &P->chip[entry][frame & 15];

        if (t->id == -1 && t->when != P->picturesMade) {     /* what has no room now is asked for again, once a picture */
            uint8_t *px;

            t->when = P->picturesMade;
            if (Tex_LiquidChipImage(entry, frame, &t->w, &t->h, NULL)) {
                if (!power_of_two(t->w) || !power_of_two(t->h))
                    t->id = 0;
                else if ((px = (uint8_t *) PAL_Mem_Alloc((size_t) (t->w * t->h))) != NULL) {
                    if (Tex_LiquidChipImage(entry, frame, &t->w, &t->h, px) &&
                        (t->id = PAL_Gpu_Texture(t->w, t->h, 1, 0u)) > 0)
                        PAL_Gpu_TextureLoad(t->id, 0, px, (const uint8_t (*)[4]) P->rgba);
                    else
                        t->id = -1;
                    PAL_Mem_Free(px);
                }
            }
        }
        if (t->id > 0)
            return t;
        shift[0] = shift[1] = 0.0f;
    }
    return P->texture[f->textureId].id > 0 ? &P->texture[f->textureId] : NULL;
}

/* ---- corners ------------------------------------------------------------------ */

static int to_byte(float c) { return c <= 0.0f ? 0 : c >= 255.0f ? 255 : (int) lrintf(c); }

/* The corners of a face as it is now, wearing texture `t` (NULL: none). */
static void face_corners(const MapFace *f, const Texture *t, int alpha, pal_gpu_vertex *out)
{
    const uint32_t n = (uint32_t) (f - P->map->faces);
    const GpuPlace *place = &P->place[n];
    const float   *m = f->texSys->uv;
    const int      entry = f->textureId < P->textures ? P->liquid[f->textureId] - 1 : -1;
    int            frame, sequence = 1, i, k;
    float          scroll[2], origin[2], size[2], least[2] = { 0.0f, 0.0f };

    if (entry >= 0)
        (void) Tex_LiquidChip(entry, 0.0f, &frame, scroll, &sequence);
    for (k = 0; k < 2; k++) {
        size[k] = t != NULL ? (float) (k ? t->h : t->w) : 64.0f;
        origin[k] = f->uv[k] > -1.0e6f && f->uv[k] < 1.0e6f ? f->uv[k] : 0.0f;     /* two faces hold garbage */
    }
    for (i = 0; i < (int) f->vertexCount; i++, out++) {
        const float at[3] = { f->vertices[i]->x, f->vertices[i]->y, f->vertices[i]->z };
        const float d[3] = { at[0] - f->uv[2], at[1] - f->uv[3], at[2] - f->f50 };
        float       c[3], uv[2];

        for (k = 0; k < 2; k++, m = f->texSys->uv + k % 2 * 3) {
            if (sequence)
                uv[k] = (d[0] * m[0] + d[1] * m[1] + d[2] * m[2]) / size[k] + origin[k];
            else                          /* a warped liquid: twice as large, and no origin of its own (note, 3) */
                uv[k] = (at[0] * m[0] + at[1] * m[1] + at[2] * m[2]) / (2.0f * size[k]);
        }
        out->x = at[0];
        out->y = at[1];
        out->z = at[2];
        out->u = uv[0];
        out->v = uv[1];
        GpuLight_Corner(c, f, i, P->stretch);
        out->lu = out->lv = 0;
        if (P->look != GPU_LOOK_ORIGINAL && place->page != GPU_NOPAGE) {
            float s[2], hue[3] = { 1.0f, 1.0f, 1.0f };

            GpuAtlas_Sample(f, at, s);
            out->lu = (int16_t) lrintf(((float) place->x + s[0] + 0.5f) * (32767.0f / GPU_PAGE));
            out->lv = (int16_t) lrintf(((float) place->y + s[1] + 0.5f) * (32767.0f / GPU_PAGE));
            if (f->vertexColors != NULL)
                (void) GpuAtlas_Hue(f->vertexColors + i * 3, P->stretch, hue);
            for (k = 0; k < 3; k++)
                c[k] = hue[k] * 255.0f;
        } else {
            for (k = 0; k < 3; k++)
                c[k] *= P->brighter;
        }
        for (k = 0; k < 3; k++)
            out->rgba[k] = (uint8_t) to_byte(c[k]);
        out->rgba[3] = (uint8_t) alpha;
        least[0] = i == 0 || uv[0] < least[0] ? uv[0] : least[0];
        least[1] = i == 0 || uv[1] < least[1] ? uv[1] : least[1];
    }
    /* Small numbers, for a chip that counts in 24 bits: a repeating texture is the same a whole one on. */
    least[0] = t == NULL || (t->flags & PAL_GPU_CLAMP_U) != 0u ? 0.0f : floorf(least[0]);
    least[1] = t == NULL || (t->flags & PAL_GPU_CLAMP_V) != 0u ? 0.0f : floorf(least[1]);
    for (i = 0; i < (int) f->vertexCount; i++) {
        out[i - (int) f->vertexCount].u -= least[0];
        out[i - (int) f->vertexCount].v -= least[1];
    }
}

/* ---- the map -------------------------------------------------------------------- */

/* The light textures, and the map's own curve from a stored sample to brightness. */
static void build_light(const Map *map)
{
    uint8_t  *page = (uint8_t *) PAL_Mem_Alloc((size_t) GPU_PAGE * GPU_PAGE);
    uint8_t  *samples = (uint8_t *) PAL_Mem_Alloc((size_t) map->maxLightmapArea + 1u);
    GpuBright learn;
    uint8_t   bright[128];
    int       n, pages = P->look != GPU_LOOK_ORIGINAL ? GpuAtlas_Pack(map, P->place) : 0;
    uint32_t  i;

    memset(&learn, 0, sizeof learn);
    for (i = 0; pages > 0 && samples != NULL && i < map->faceCount; i++)
        if (P->place[i].page != GPU_NOPAGE &&
            Map_LightmapDecode(&map->faces[i], samples, (size_t) map->maxLightmapArea) > 0)
            GpuAtlas_Learn(&learn, &map->faces[i], samples, P->stretch);
    GpuAtlas_Brightness(&learn, bright);
    for (n = 0; n < pages && page != NULL && samples != NULL; n++) {
        memset(page, 0, (size_t) GPU_PAGE * GPU_PAGE);
        for (i = 0; i < map->faceCount; i++) {
            const MapFace *f = &map->faces[i];
            const int      w = f->lightWidth, h = f->lightHeight;
            uint8_t        tri[253][3];
            int            y;

            if (P->place[i].page != n)
                continue;
            if (Map_LightmapDecode(f, samples, (size_t) map->maxLightmapArea) != w * h)
                memset(samples, 0, (size_t) (w * h));
            if (f->vertexCount < 3u || f->vertexCount > 255u)
                continue;
            GpuLight_Triangles(f, tri);
            GpuAtlas_Shape(f, samples, bright, P->stretch, (const uint8_t (*)[3]) tri, P->brighter, samples);
            for (y = 0; y < h; y++)
                memcpy(page + (P->place[i].y + y) * GPU_PAGE + P->place[i].x, samples + y * w, (size_t) w);
        }
        P->page[n] = PAL_Gpu_LightTexture(GPU_PAGE, GPU_PAGE, page);
    }
    for (i = 0; i < map->faceCount; i++)  /* no room for a page, here or on the chip: the light of their corners, then */
        if (P->place[i].page != GPU_NOPAGE && P->page[P->place[i].page] == 0)
            P->place[i].page = GPU_NOPAGE;
    PAL_Mem_Free(page);
    PAL_Mem_Free(samples);
}

/* All corners of the map, as they are now; those of faces that move or glow are not used. */
static void build_corners(const Map *map, uint32_t corners)
{
    pal_gpu_vertex *v = (pal_gpu_vertex *) PAL_Mem_Alloc((size_t) corners * sizeof *v);
    uint32_t        i;

    P->lasting = 0;
    for (i = 0; v != NULL && i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        float          shift[2];
        const Texture *t = face_texture(f, shift);

        /* A liquid that has no picture of its own yet may get one of another size: its corners are made each time. */
        P->made[i] = f->textureId < P->textures && P->liquid[f->textureId] != 0 &&
                     (t == NULL || t == &P->texture[f->textureId]) ? NOT_MADE : f->textureId;
        face_corners(f, t, 255, v + P->first[i]);
    }
    if (v != NULL && corners <= 65536u)
        P->lasting = PAL_Gpu_Lasting(v, (int) corners);
    PAL_Mem_Free(v);
}

void Gpu_Forget(void)
{
    uint32_t i;
    int      k, n;

    if (P == NULL)
        return;
    P->draws = 0;                         /* the last picture wears these textures */
    if (P->map == NULL)
        return;
    for (i = 0; i < P->textures; i++)
        if (P->texture[i].id > 0)
            PAL_Gpu_TextureFree(P->texture[i].id);
    for (n = 0; n < LIQUIDS; n++)
        for (k = 0; k < 16; k++)
            if (P->chip[n][k].id > 0)
                PAL_Gpu_TextureFree(P->chip[n][k].id);
    for (n = 0; n < SPRITES; n++) {
        if (P->sheet[n].id > 0)
            PAL_Gpu_TextureFree(P->sheet[n].id);
        P->sheet[n].id = 0;
        P->sheet[n].key = SPRITE_NONE;
    }
    for (n = 0; n < GPU_PAGES; n++) {
        if (P->page[n] > 0)
            PAL_Gpu_TextureFree(P->page[n]);
        P->page[n] = 0;
    }
    PAL_Mem_Free(P->texture);
    PAL_Mem_Free(P->liquid);
    PAL_Mem_Free(P->first);
    PAL_Mem_Free(P->firstIndex);
    PAL_Mem_Free(P->index);
    PAL_Mem_Free(P->made);
    PAL_Mem_Free(P->place);
    PAL_Mem_Free(P->batch);
    PAL_Mem_Free(P->fixed);
    PAL_Mem_Free(P->seen);
    PAL_Mem_Free(P->rest);
    PAL_Mem_Free(P->polyOf);
    PAL_Mem_Free(P->still);
    P->polyOf = NULL;
    P->still = NULL;
    P->batch = NULL;
    P->fixed = NULL;
    P->seen = NULL;
    P->rest = NULL;
    P->texture = NULL;
    P->liquid = NULL;
    P->first = P->firstIndex = NULL;
    P->index = P->made = NULL;
    P->place = NULL;
    P->map = NULL;
    P->textures = 0u;
    P->sheetBytes = 0u;
    memset(&P->stats, 0, sizeof P->stats);
}

static int face_page(const MapFace *f)
{
    const GpuPlace *p = &P->place[f - P->map->faces];

    return P->look == GPU_LOOK_ORIGINAL || p->page == GPU_NOPAGE ? 0 : P->page[p->page];
}

/* A state for each face that has a texture which stays as it is and light that only moving lights change. */
static void build_batches(const Map *map)
{
    uint32_t i;

    P->fixedCount = 0;
    for (i = 0; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        const int      texture = f->textureId < P->textures && P->texture[f->textureId].id > 0 ? P->texture[f->textureId].id : 0;
        int            light, b;

        P->batch[i] = NO_BATCH;
        if (!P->lasting || f->vertexCount < 3u || f->vertexCount > WORLD_MAX_FACE_VERTICES || f->texSys == NULL ||
            f->dimCount > 0u || f->textureId >= P->textures || P->liquid[f->textureId] != 0)
            continue;
        light = face_page(f);
        for (b = P->fixedCount - 1; b >= 0; b--)          /* neighbours are often alike */
            if (P->fixed[b].texture == texture && P->fixed[b].light == light)
                break;
        if (b < 0) {
            if (P->fixedCount == BATCHES)
                continue;
            b = P->fixedCount++;
            P->fixed[b].texture = texture;
            P->fixed[b].light = light;
        }
        P->batch[i] = (uint16_t) b;
    }
}

static void three_corners(const MapFace *f, float at[3][3])
{
    int i;

    for (i = 0; i < 3; i++) {
        at[i][0] = f->vertices[i]->x;
        at[i][1] = f->vertices[i]->y;
        at[i][2] = f->vertices[i]->z;
    }
}

static void build_still(const Map *map)
{
    uint32_t p;
    int      i;

    for (p = 0; p < map->polyobjCount && p < 0xffffu; p++) {
        const MapPolyobj *o = &map->polyobjs[p];

        for (i = 0; i < o->faceCount; i++) {
            const MapFace *f = &map->faces[o->startFace + i];

            P->polyOf[o->startFace + i] = (uint16_t) (p + 1u);
            if (P->still[p].face == NULL && f->vertexCount >= 3u) {
                P->still[p].face = f;
                three_corners(f, P->still[p].at);
            }
        }
    }
}

/* A brush moves as a whole, so three corners tell. */
static int stands_still(uint32_t face)
{
    Still *s;
    float  at[3][3];

    if (P->polyOf[face] == 0u)
        return 0;
    s = &P->still[P->polyOf[face] - 1u];
    if (s->face == NULL)
        return 0;
    if (s->when != P->picturesMade) {
        three_corners(s->face, at);
        s->is = memcmp(at, s->at, sizeof at) == 0;
        s->when = P->picturesMade;
    }
    return s->is;
}

static void build(const Map *map, uint32_t level)
{
    uint32_t i, k, corners = 0u, triangles = 0u;
    int      n;

    Gpu_Forget();
    for (n = 0; n < LIQUIDS; n++)
        for (k = 0; k < 16u; k++)
            P->chip[n][k] = (Texture) { .id = -1, .when = P->picturesMade - 1u };
    for (n = 0; n < SPRITES; n++)
        P->sheet[n].key = SPRITE_NONE;
    for (i = 0; i < map->faceCount; i++) {
        corners += map->faces[i].vertexCount;
        triangles += map->faces[i].vertexCount > 2u ? map->faces[i].vertexCount - 2u : 0u;
    }
    P->texture = (Texture *) PAL_Mem_Alloc((size_t) (map->textureCount + 1u) * sizeof *P->texture);
    P->liquid = (int16_t *) PAL_Mem_Alloc((size_t) (map->textureCount + 1u) * sizeof *P->liquid);
    P->first = (uint32_t *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->first);
    P->firstIndex = (uint32_t *) PAL_Mem_Alloc((size_t) (map->faceCount + 1u) * sizeof *P->firstIndex);
    P->batch = (uint16_t *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->batch);
    P->fixed = (Batch *) PAL_Mem_Alloc(BATCHES * sizeof *P->fixed);
    P->seen = (GpuSeen *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->seen);
    P->rest = (WorldFace *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->rest);
    P->made = (uint16_t *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->made);
    P->place = (GpuPlace *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->place);
    P->index = (uint16_t *) PAL_Mem_Alloc((size_t) triangles * 3u * sizeof *P->index);
    P->polyOf = (uint16_t *) PAL_Mem_Alloc((size_t) map->faceCount * sizeof *P->polyOf);
    P->still = (Still *) PAL_Mem_Alloc((size_t) (map->polyobjCount + 1u) * sizeof *P->still);
    P->map = map;
    P->level = level;
    P->mapLook = P->look;
    P->mapBrighter = P->brighter;
    P->stale = 0;
    if (P->texture == NULL || P->liquid == NULL || P->first == NULL || P->firstIndex == NULL ||
        P->made == NULL || P->place == NULL || P->index == NULL || P->batch == NULL || P->fixed == NULL ||
        P->seen == NULL || P->rest == NULL || P->polyOf == NULL || P->still == NULL) {
        PAL_Log("GPU: no memory for the map");
        Gpu_Forget();
        return;
    }
    P->textures = map->textureCount;
    colors();
    load_textures(map);
    GpuLight_MapTable(map, P->stretch);
    for (i = 0, corners = 0u, triangles = 0u; i < map->faceCount; i++) {
        const MapFace *f = &map->faces[i];
        uint8_t        tri[253][3];

        P->first[i] = corners;
        P->firstIndex[i] = triangles * 3u;
        P->place[i].page = GPU_NOPAGE;
        corners += f->vertexCount;
        if (f->vertexCount < 3u || f->vertexCount > 255u)
            continue;
        GpuLight_Triangles(f, tri);
        for (k = 0; k < (uint32_t) (f->vertexCount - 2u) * 3u; k++)
            P->index[triangles * 3u + k] = (uint16_t) (P->first[i] + tri[k / 3u][k % 3u]);
        triangles += f->vertexCount - 2u;
    }
    P->firstIndex[map->faceCount] = triangles * 3u;
    build_light(map);
    build_corners(map, corners);
    build_batches(map);
    build_still(map);
}

/* ---- draws ------------------------------------------------------------------------ */

/* The last draw if it is like `want` and ends where index `first` is, else a new one. NULL = no more. */
static pal_gpu_draw *same_draw(const pal_gpu_draw *want, int first)
{
    pal_gpu_draw *d = P->draws > 0 ? &P->draw[P->draws - 1] : NULL;

    if (d != NULL && d->first + d->count == first && !d->lasting && d->texture == want->texture &&
        d->light == want->light && d->blend == want->blend && d->model == want->model &&
        d->lights == want->lights && d->shift[0] == want->shift[0] && d->shift[1] == want->shift[1])
        return d;
    if (P->draws == DRAWS) {
        no_room("draws");
        return NULL;
    }
    d = &P->draw[P->draws++];
    *d = *want;
    d->first = first;
    d->count = 0;
    return d;
}

/* A flat shape of `n` corners in one colour, or with a texture. uv NULL = 0. */
static void fan(int texture, int blend, const Ren_Vec3 *at, int n, const float (*uv)[2], const uint8_t rgba[4])
{
    const pal_gpu_draw want = { .texture = texture, .blend = (uint8_t) blend, .model = PAL_GPU_PLAIN };
    int                first, index, i, k;
    pal_gpu_vertex    *v = PAL_Gpu_Vertices(n, &first);
    uint16_t          *to = v != NULL ? PAL_Gpu_Indices((n - 2) * 3, &index) : NULL;
    pal_gpu_draw      *d = to != NULL ? same_draw(&want, index) : NULL;

    if (d == NULL)
        return;
    for (i = 0; i < n; i++) {
        v[i].x = at[i].x;
        v[i].y = at[i].y;
        v[i].z = at[i].z;
        v[i].u = uv != NULL ? uv[i][0] : 0.0f;
        v[i].v = uv != NULL ? uv[i][1] : 0.0f;
        v[i].lu = v[i].lv = 0;
        for (k = 0; k < 4; k++)
            v[i].rgba[k] = rgba[k];
    }
    for (i = 0; i < n - 2; i++) {
        *to++ = (uint16_t) first;
        *to++ = (uint16_t) (first + i + 1);
        *to++ = (uint16_t) (first + i + 2);
    }
    d->count += (n - 2) * 3;
}

/* Which moving lights reach a face of the world. Brushes get none (0x493f00). */
static uint16_t face_lights(const MapFace *f)
{
    uint16_t mask = 0u;
    int      i;

    for (i = 0; i < P->lights; i++)
        if (GpuLight_Reaches(&P->light[i], f->mins, f->maxs))
            mask |= (uint16_t) (1u << i);
    return (uint16_t) GpuLight_Strongest(P->light, mask, f->mins, f->maxs, P->mostLights);
}

/* Its indices, counted from `first`. */
static int face_indices(const MapFace *f, uint32_t first, uint16_t *to)
{
    const uint32_t  number = (uint32_t) (f - P->map->faces);
    const uint16_t *from = P->index + P->firstIndex[number];
    const int       n = ((int) f->vertexCount - 2) * 3;
    int             i;

    for (i = 0; i < n; i++)
        to[i] = (uint16_t) (first + from[i] - P->first[number]);
    return n;
}

/* The group of this state; NULL = there are too many. */
static Group *group_of(int texture, int light, int lasting, uint16_t lights, const float shift[2])
{
    unsigned at = ((unsigned) texture * 31u + (unsigned) light * 7u + lights * 113u + (unsigned) lasting) *
                      0x9E3779B1u >> 22;
    int      tries;

    for (tries = 0; tries < GROUPS; tries++, at = (at + 1u) % GROUPS) {
        Group *g = &P->group[at];

        if (g->count == 0) {
            g->texture = texture;
            g->light = light;
            g->lasting = lasting;
            g->lights = lights;
            g->shift[0] = shift[0];
            g->shift[1] = shift[1];
            g->last = -1;
            P->groupOrder[P->groups++] = (int) at;
            return g;
        }
        if (g->texture == texture && g->light == light && g->lasting == lasting && g->lights == lights &&
            g->shift[0] == shift[0] && g->shift[1] == shift[1])
            return g;
    }
    return NULL;
}

static int face_usable(const MapFace *f)
{
    return f != NULL && f >= P->map->faces && f < P->map->faces + P->map->faceCount && f->vertexCount >= 3u &&
           f->vertexCount <= WORLD_MAX_FACE_VERTICES && f->texSys != NULL && f->textureId < P->textures;
}

void Gpu_World(const WorldFace *face, int n)
{
    int32_t *chain;
    int      i, k;

    if (P->map == NULL)
        return;
    if (n > P->chainCap) {
        PAL_Mem_Free(P->chain);
        P->chain = (int32_t *) PAL_Mem_Alloc((size_t) (n + 256) * 3u * sizeof *P->chain);
        P->chainCap = P->chain != NULL ? n + 256 : 0;
        if (P->chain == NULL) {
            no_room("faces");
            return;
        }
    }
    chain = P->chain;                     /* face, the one before it in its group, its first corner */
    memset(P->group, 0, sizeof P->group);
    P->groups = 0;
    for (i = 0; i < n; i++) {
        const MapFace *f = face[i].face;
        const Texture *t;
        float          shift[2];
        uint32_t       number;
        int            lasting, first, light;
        Group         *g;

        if (!face_usable(f))
            continue;
        number = (uint32_t) (f - P->map->faces);
        t = face_texture(f, shift);
        lasting = P->lasting && !face[i].brush && f->dimCount == 0u && f->textureId == P->made[number];
        light = face_page(f);
        first = (int) P->first[number];
        if (!lasting) {
            pal_gpu_vertex *v = PAL_Gpu_Vertices((int) f->vertexCount, &first);

            if (v == NULL) {
                no_room("corners");
                continue;
            }
            face_corners(f, t, 255, v);
        }
        /* last, for from here on it has this face in it: an empty one would be taken for new again */
        g = group_of(t != NULL ? t->id : 0, light, lasting, face[i].brush ? 0u : face_lights(f), shift);
        if (g == NULL) {
            no_room("states");
            continue;
        }
        chain[i * 3] = (int32_t) number;
        chain[i * 3 + 1] = g->last;
        chain[i * 3 + 2] = first;
        g->last = i;
        g->count += ((int) f->vertexCount - 2) * 3;
        P->stats.faces++;
        P->stats.triangles += (int) f->vertexCount - 2;
    }
    P->stats.groups = P->groups;
    if (P->draws + P->groups > DRAWS)
        no_room("draws");
    for (k = 0; k < P->groups && P->draws < DRAWS; k++) {
        const Group  *g = &P->group[P->groupOrder[k]];
        pal_gpu_draw *d;
        uint16_t     *to;
        int           first;

        if (g->count == 0)
            continue;
        if ((to = PAL_Gpu_Indices(g->count, &first)) == NULL) {
            no_room("triangles");
            continue;
        }
        d = &P->draw[P->draws++];
        memset(d, 0, sizeof *d);
        d->texture = g->texture;
        d->light = g->light;
        d->lasting = g->lasting;
        d->first = first;
        d->count = g->count;
        d->blend = PAL_GPU_SOLID;
        d->model = PAL_GPU_LIT;
        d->lights = g->lights;
        d->shift[0] = g->shift[0];
        d->shift[1] = g->shift[1];
        for (i = g->last; i >= 0; i = chain[i * 3 + 1])
            to += face_indices(&P->map->faces[chain[i * 3]], (uint32_t) chain[i * 3 + 2], to);
    }
}

/* Faces that have a batch only add their indices to it; nothing of them is looked at but their flags and
 * the texture they wear, which a script may have changed. */
static void into_batch(uint32_t number, int *orders)
{
    Batch *b = &P->fixed[P->batch[number]];

    if (b->count == 0)
        P->order[(*orders)++] = P->batch[number];
    b->count += (int) (P->firstIndex[number + 1u] - P->firstIndex[number]);
}

void Gpu_Static(int (*late)(const MapFace *face, void *ctx), void *ctx, const WorldFace *brush, int brushes)
{
    int n, i, k, kept = 0, rest = 0, orders = 0;

    if (P->map == NULL)
        return;
    n = GpuWalk_Faces(P->map, P->view, P->light, P->lights, P->seen, (int) P->map->faceCount);
    for (i = 0; i < P->fixedCount; i++)
        P->fixed[i].count = 0;
    for (i = 0; i < n; i++) {
        const uint32_t number = P->seen[i].face;
        const MapFace *f = &P->map->faces[number];
        const uint32_t flags = f->flags;

        if ((flags & WORLD_EMIT_SKIP_MASK) != 0u || f->textureId == WORLD_NO_TEXTURE)
            continue;
        if ((flags & WORLD_EMIT_TRANS_MASK) != 0u && (flags & WORLD_FF_FLATSHADE) == 0u) {
            if (GpuWalk_Visible(f->mins, f->maxs) && late(f, ctx))
                continue;
        }
        if (P->batch[number] == NO_BATCH || P->seen[i].lights != 0u || f->textureId != P->made[number]) {
            if (rest < (int) P->map->faceCount) {
                memset(&P->rest[rest], 0, sizeof P->rest[rest]);
                P->rest[rest++].face = f;
            } else {
                no_room("faces");
            }
            continue;
        }
        into_batch(number, &orders);
        P->seen[kept++].face = (uint16_t) number;
    }
    for (i = 0; i < brushes; i++) {       /* no moving light, but they may have moved */
        uint32_t number;

        if (!face_usable(brush[i].face))
            continue;
        number = (uint32_t) (brush[i].face - P->map->faces);
        if (P->batch[number] == NO_BATCH || brush[i].face->textureId != P->made[number] || !stands_still(number)) {
            if (rest < (int) P->map->faceCount)
                P->rest[rest++] = brush[i];
            else
                no_room("faces");
        } else if (kept < (int) P->map->faceCount) {
            into_batch(number, &orders);
            P->seen[kept++].face = (uint16_t) number;
        }
    }
    for (i = 0; i < orders; i++) {
        Batch        *b = &P->fixed[P->order[i]];
        pal_gpu_draw *d;
        int           first;

        b->to = P->draws < DRAWS ? PAL_Gpu_Indices(b->count, &first) : NULL;
        if (b->to == NULL) {
            no_room(P->draws < DRAWS ? "triangles" : "draws");
            continue;
        }
        d = &P->draw[P->draws++];
        memset(d, 0, sizeof *d);
        d->texture = b->texture;
        d->light = b->light;
        d->lasting = 1;
        d->first = first;
        d->count = b->count;
        d->blend = PAL_GPU_SOLID;
        d->model = PAL_GPU_LIT;
    }
    for (i = 0; i < kept; i++) {
        const uint32_t  number = P->seen[i].face;
        const uint16_t *from = P->index + P->firstIndex[number], *end = P->index + P->firstIndex[number + 1u];
        Batch          *b = &P->fixed[P->batch[number]];
        uint16_t       *to = b->to;

        if (to == NULL)
            continue;
        for (k = 0; from < end; k++)
            *to++ = *from++;
        b->to = to;
        P->stats.faces++;
        P->stats.triangles += k / 3;
    }
    Gpu_World(P->rest, rest);
}

void Gpu_Face(const MapFace *f, int brush, int alpha)
{
    const Texture  *t;
    float           shift[2];
    int             first, index;
    pal_gpu_vertex *v;
    uint16_t       *to;
    pal_gpu_draw   *d, want;

    if (P->map == NULL || !face_usable(f))
        return;
    t = face_texture(f, shift);
    v = PAL_Gpu_Vertices((int) f->vertexCount, &first);
    to = v != NULL ? PAL_Gpu_Indices(((int) f->vertexCount - 2) * 3, &index) : NULL;
    if (to == NULL) {
        no_room("corners");
        return;
    }
    face_corners(f, t, alpha, v);
    memset(&want, 0, sizeof want);
    want.texture = t != NULL ? t->id : 0;
    want.light = face_page(f);
    want.blend = alpha >= 255 ? PAL_GPU_CUT : PAL_GPU_BLEND;
    want.model = PAL_GPU_LIT;
    want.lights = brush ? 0u : face_lights(f);
    want.shift[0] = shift[0];
    want.shift[1] = shift[1];
    d = same_draw(&want, index);
    if (d == NULL)
        return;
    d->count += face_indices(f, (uint32_t) first, to);
    P->stats.faces++;
    P->stats.triangles += (int) f->vertexCount - 2;
}

/* The picture of a sprite, made when it is not there. NULL = it cannot be had. One that this picture shows
 * already is never thrown out. */
static const Sheet *sprite_sheet(uint32_t key, const SpriteFrame *pic, const uint8_t *tint)
{
    Sheet   *s = NULL, *old = NULL;
    uint8_t *px;
    uint32_t at = key * 0x9E3779B1u >> 22;
    int      i, x, y;

    P->clock++;
    for (i = 0; i < 16 && s == NULL; i++) {       /* sixteen places for a key */
        Sheet *p = &P->sheet[(at + (uint32_t) i) % SPRITES];

        if (p->key == key) {
            p->used = P->clock;
            return p->id > 0 ? p : NULL;
        }
        if (p->key == SPRITE_NONE)
            s = p;
        else if (P->clock - p->used > P->clock - P->begun &&
                 (old == NULL || P->clock - p->used > P->clock - old->used))
            old = p;
    }
    s = s != NULL ? s : old;
    if (s == NULL)
        return NULL;
    /* Room: whatever has been out of use for longest goes, here or anywhere. */
    while (s->id > 0 || P->sheetBytes > GPU_SPRITE_BYTES) {
        old = s->id > 0 ? s : NULL;
        for (i = 0; old == NULL && i < SPRITES; i++)
            if (P->sheet[i].id > 0 && P->clock - P->sheet[i].used > P->clock - P->begun &&
                (old == NULL || P->clock - P->sheet[i].used > P->clock - old->used))
                old = &P->sheet[i];
        if (old == NULL)
            break;
        PAL_Gpu_TextureFree(old->id);
        P->sheetBytes -= (size_t) (old->w * old->h * 2);
        old->id = 0;
        old->key = SPRITE_NONE;
    }
    s->key = key;
    s->used = P->clock;
    for (s->w = 8; s->w < pic->width; s->w *= 2) { }
    for (s->h = 8; s->h < pic->height; s->h *= 2) { }
    s->id = 0;
    if (s->w > 1024 || s->h > 1024 || (px = (uint8_t *) PAL_Mem_Alloc((size_t) (s->w * s->h))) == NULL) {
        s->key = SPRITE_NONE;
        return NULL;
    }
    /* The last column and row go on to the texture's edge, so that the filter finds itself beside them. */
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            const uint8_t c = pic->pixels[(y < pic->height ? y : pic->height - 1) * pic->width +
                                          (x < pic->width ? x : pic->width - 1)];

            px[y * s->w + x] = c != 0u && tint != NULL ? tint[c] : c;
        }
    s->id = PAL_Gpu_Texture(s->w, s->h, 1, PAL_GPU_CLAMP_U | PAL_GPU_CLAMP_V);
    if (s->id > 0) {
        PAL_Gpu_TextureLoad(s->id, 0, px, (const uint8_t (*)[4]) P->rgba);
        P->sheetBytes += (size_t) (s->w * s->h * 2);
    }
    PAL_Mem_Free(px);
    if (s->id <= 0)
        s->key = SPRITE_NONE;             /* no room now, perhaps later */
    return s->id > 0 ? s : NULL;
}

void Gpu_Sprite(int sheet, int frame, const SpriteFrame *picture, const uint8_t *tint, int tintNo,
                const Ren_Vec3 corner[4], int mirror, const float rgb[3], int final, int alpha)
{
    const Sheet *s;
    float        u0, u1, v1, uv[4][2];
    uint8_t      c[4];
    int          k;

    if (P->map == NULL || picture->pixels == NULL || picture->width <= 0 || picture->height <= 0)
        return;
    s = sprite_sheet((uint32_t) (sheet & 0x3ff) << 18 | (uint32_t) (frame & 0x3fff) << 4 | (uint32_t) (tintNo & 15),
                     picture, tint);
    if (s == NULL)
        return;
    u0 = mirror ? (float) picture->width / (float) s->w : 0.0f;
    u1 = (float) picture->width / (float) s->w - u0;
    v1 = (float) picture->height / (float) s->h;
    uv[0][0] = u0; uv[0][1] = 0.0f;
    uv[1][0] = u1; uv[1][1] = 0.0f;
    uv[2][0] = u1; uv[2][1] = v1;
    uv[3][0] = u0; uv[3][1] = v1;
    for (k = 0; k < 3; k++)
        c[k] = final ? (uint8_t) to_byte(rgb[k]) : GpuLight_Final(rgb[k] * P->brighter, P->gamma);
    c[3] = (uint8_t) alpha;
    fan(s->id, alpha >= 255 ? PAL_GPU_CUT : PAL_GPU_BLEND, corner, 4, (const float (*)[2]) uv, c);
    P->stats.sprites++;
}

void Gpu_SpriteLight(float rgb[3], const MapFace *floor, const float q[3], const float origin[3], int glowing)
{
    GpuLight_Sprite(rgb, floor, P->stretch, q, origin, glowing, P->light, P->lights);
}

/* A palette colour through the gamma (note, 4.5). */
static void ink_color(uint8_t ink, int alpha, uint8_t out[4])
{
    int k;

    for (k = 0; k < 3; k++)
        out[k] = P->gamma[P->palette[ink * 3 + k]];
    out[3] = (uint8_t) alpha;
}

/* A particle (0x48ca50): a triangle that points up, from a half size of 2 on six corners. */
void Gpu_Particle(float x, float y, float depth, float half, uint8_t ink, int alpha)
{
    static const float three[3][2] = { { -1.0f, 1.0f }, { 0.0f, -1.0f }, { 1.0f, 1.0f } };
    static const float six[6][2] = { { 0.0f, -1.0f }, { 1.0f, -0.5f }, { 1.0f, 0.5f }, { 0.0f, 1.0f }, { -1.0f, 0.5f },
                                     { -1.0f, -0.5f } };
    const Ren_View *v = P->view;
    const float     vp = v->vpFov > 0.0f ? v->vpFov : 1.5f;
    const float     fx = (float) v->width / vp, fy = fx * v->aspect;
    const int       n = half < 2.0f ? 3 : 6;
    /* pixels are those of 640 x 480; the view's may be wider than high */
    const float     high = half * (float) v->height / 480.0f, wide = high * fx / fy;
    Ren_Vec3        at[6];
    uint8_t         c[4];
    int             i;

    if (P->map == NULL)
        return;
    for (i = 0; i < n; i++) {
        const float *k = n == 3 ? three[i] : six[i];
        const float  rx = (x + k[0] * wide - v->centreX) / fx * depth, ry = (v->centreY - y - k[1] * high) / fy * depth;

        at[i] = Ren_V3Add(Ren_V3Add(v->origin, Ren_V3Scale(v->forward, depth)),
                          Ren_V3Add(Ren_V3Scale(v->right, rx), Ren_V3Scale(v->up, ry)));
    }
    ink_color(ink, alpha, c);
    fan(0, alpha >= 255 ? PAL_GPU_SOLID : PAL_GPU_BLEND, at, n, NULL, c);
}

/* A strip that shows its flat side to the eye, two of 480 rows wide (0x491fb0: 2 pixels). */
void Gpu_Line(const float a[3], const float b[3], uint8_t ink)
{
    const Ren_View *v = P->view;
    const float     fy = (float) v->width / (v->vpFov > 0.0f ? v->vpFov : 1.5f) * v->aspect;
    Ren_Vec3        p = Ren_V3(a[0], a[1], a[2]), q = Ren_V3(b[0], b[1], b[2]), side, at[4];
    float           size, half[2], w[2];
    int             i;
    uint8_t         c[4];

    if (P->map == NULL)
        return;
    for (i = 0; i < 2; i++)
        w[i] = Ren_V3Dot(Ren_V3Sub(i == 0 ? p : q, v->origin), v->forward);
    if (w[0] < REN_NEAR_W && w[1] < REN_NEAR_W)
        return;                           /* behind the eye; one end: to where the picture begins */
    if (w[0] < REN_NEAR_W)
        p = Ren_V3Add(p, Ren_V3Scale(Ren_V3Sub(q, p), (REN_NEAR_W - w[0]) / (w[1] - w[0])));
    else if (w[1] < REN_NEAR_W)
        q = Ren_V3Add(q, Ren_V3Scale(Ren_V3Sub(p, q), (REN_NEAR_W - w[1]) / (w[0] - w[1])));
    side = Ren_V3Cross(Ren_V3Sub(q, p), Ren_V3Sub(p, v->origin));
    size = Ren_V3Dot(side, side);
    if (!(size > 1.0e-6f))
        return;
    side = Ren_V3Scale(side, 1.0f / sqrtf(size));
    half[0] = fabsf(Ren_V3Dot(Ren_V3Sub(p, v->origin), v->forward)) / fy * (float) v->height / 480.0f;
    half[1] = fabsf(Ren_V3Dot(Ren_V3Sub(q, v->origin), v->forward)) / fy * (float) v->height / 480.0f;
    at[0] = Ren_V3Add(p, Ren_V3Scale(side, half[0]));
    at[1] = Ren_V3Add(q, Ren_V3Scale(side, half[1]));
    at[2] = Ren_V3Sub(q, Ren_V3Scale(side, half[1]));
    at[3] = Ren_V3Sub(p, Ren_V3Scale(side, half[0]));
    ink_color(ink, 255, c);
    fan(0, PAL_GPU_SOLID, at, 4, NULL, c);
}

/* ---- the picture ------------------------------------------------------------------- */

void Gpu_FitView(Ren_View *view)
{
    pal_gpu_info info;
    float        vp = view->vpFov > 0.0f ? view->vpFov : 1.5f, wider;
    int          i;

    if (!PAL_Gpu_Info(&info) || info.width <= 0 || info.height <= 0)
        return;
    wider = (float) info.width * 3.0f / ((float) info.height * 4.0f);
    view->vpFov = vp * wider;
    view->aspect *= wider;
    for (i = 0; i < 2; i++) {             /* what is collected has to be as wide */
        const Ren_Vec3 out = Ren_V3Scale(view->right, i == 0 ? 1.0f : -1.0f);
        const Ren_Vec3 n = Ren_V3Add(Ren_V3Scale(view->forward, 0.5f * view->vpFov), out);
        const float    size = 1.0f / sqrtf(Ren_V3Dot(n, n));
        float         *plane = view->frustum[i == 0 ? VIEW_PLANE_LEFT : VIEW_PLANE_RIGHT];

        plane[0] = n.x * size;
        plane[1] = n.y * size;
        plane[2] = n.z * size;
        plane[3] = -Ren_V3Dot(n, view->origin) * size;
    }
}

void Gpu_Begin(const Map *map, uint32_t level, const Ren_View *view, const GpuLight *light, int lights,
               float seconds)
{
    const float       vp = view->vpFov > 0.0f ? view->vpFov : 1.5f;
    pal_gpu_picture  *p = &P->picture;
    int               i, k;

    PAL_Gpu_Wait();
    P->seconds = seconds;
    if (P->map != map || P->level != level || P->mapLook != P->look || P->mapBrighter != P->brighter || P->stale)
        build(map, level);
    P->view = view;
    P->lights = lights < 16 ? lights : 16;
    if (P->lights > 0)
        memcpy(P->light, light, (size_t) P->lights * sizeof *light);
    P->draws = 0;
    P->begun = ++P->clock;
    P->picturesMade++;
    P->stats.faces = P->stats.triangles = P->stats.sprites = P->stats.groups = 0;
    memset(p, 0, sizeof *p);
#define V3(to, from) ((to)[0] = (from).x, (to)[1] = (from).y, (to)[2] = (from).z)
    V3(p->eye, view->origin);
    V3(p->right, view->right);
    V3(p->up, view->up);
    V3(p->forward, view->forward);
#undef V3
    p->scale[0] = 2.0f / vp;
    p->scale[1] = 2.0f / vp * view->aspect * (float) view->width / (float) view->height;
    p->near = 20.0f;                      /* PINNED, note 5 */
    p->far = 32020.0f;
    for (i = 0; i < P->lights; i++) {
        memcpy(P->lamp[i].at, light[i].at, sizeof P->lamp[i].at);
        P->lamp[i].reach = light[i].reach;
        for (k = 0; k < 3; k++)
            P->lamp[i].rgb[k] = light[i].rgb[k] * P->brighter / 255.0f;
    }
}

void Gpu_End(void)
{
    P->view = NULL;
    P->stats.draws = P->draws;
}

void Gpu_Show(const uint8_t *over, int w, int h)
{
    pal_gpu_picture *p = &P->picture;

    p->light = P->lamp;
    p->lights = P->lights;
    p->gamma = P->gamma;
    p->line[0] = P->line[0];
    p->line[1] = P->line[1];
    p->ambient = GPU_AMBIENT / 255.0f;
    p->draw = P->draw;
    p->draws = P->draws;
    p->greenOnly = P->green;
    p->over = over;
    p->overWidth = w;
    p->overHeight = h;
    p->overPalette = P->palette;
    PAL_Gpu_Show(p);
    P->draws = 0;                         /* whoever shows again without a new picture shows none, not this one */
}

void Gpu_Stop(void)
{
    if (P == NULL)
        return;
    if (P->on) {
        Gpu_Forget();
        PAL_Gpu_Close();
    }
    PAL_Mem_Free(P->chain);
    PAL_Mem_Free(P);
    P = NULL;
}
