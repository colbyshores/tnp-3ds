/*
 * liquid.c — see liquid.h.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "liquid.h"

#include <math.h>
#include <string.h>

#include "pal.h"
#include "resource.h"
#include "tex.h"

#define LIQUID_MAX    64
#define LIQUID_FRAMES 16                      /* retail keeps 16 resource ids per entry */
#define LIQUID_NAME   40

typedef struct {
    char    name[LIQUID_NAME];                /* with its %d */
    int     sequence;
    int     amplitude, speed, uScroll, vScroll, damage;   /* sequence: amplitude = pictures */
    Tex    *tex[LIQUID_FRAMES];
    uint8_t tried[LIQUID_FRAMES];
    uint8_t *warped;
    float   at;                               /* the time `warped` was made for */
} Liquid;

static Liquid g_liquid[LIQUID_MAX];
static int    g_count, g_read;

/* 0x4841b7: 65536 sin(k * 2 * 0.0490873866), two turns in 128 entries. */
static const int32_t *liquid_sine(void)
{
    static int32_t sine[128];
    static int     made;
    int            k;

    for (k = 0; !made && k < 128; k++)
        sine[k] = (int32_t)floorf(sinf((float)(2 * k) * 0.0490873866f) * 65536.0f + 0.5f);
    made = 1;
    return sine;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int number(const char *s)
{
    int v = 0, neg = *s == '-';

    for (s += neg; *s >= '0' && *s <= '9' && v < 100000; s++)
        v = v * 10 + (*s - '0');
    return neg ? -v : v;
}

/* "elec0%d" with n = 3 is "elec03". */
static void liquid_name(const Liquid *q, int n, char out[LIQUID_NAME + 8])
{
    const char *s = q->name;
    int         k = 0;

    for (; *s != '\0'; s++) {
        if (s[0] == '%' && s[1] == 'd') {
            if (n >= 10)
                out[k++] = (char)('0' + n / 10);
            out[k++] = (char)('0' + n % 10);
            s++;
        } else {
            out[k++] = *s;
        }
    }
    out[k] = '\0';
}

/* The next word of the script; ';' starts a comment. NULL at the end. */
static const char *next_word(const char *p, char *out, int cap)
{
    int n = 0;

    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (*p != ';')
            break;
        while (*p != '\0' && *p != '\n')
            p++;
    }
    if (*p == '\0')
        return NULL;
    for (; *p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ';'; p++)
        if (n < cap - 1)
            out[n++] = *p;
    out[n] = '\0';
    return p;
}

static void liquid_read(void)
{
    void       *text = NULL;
    size_t      size = 0;
    const char *p;
    char        word[LIQUID_NAME];

    if (Resource_LoadFile("text\\liquid.txt", &text, &size) != RESOURCE_OK || text == NULL)
        return;                               /* asked again: a pack may come later */
    g_read = 1;
    for (p = (const char *)text; g_count < LIQUID_MAX && (p = next_word(p, word, sizeof word)) != NULL;) {
        Liquid *q = &g_liquid[g_count];
        int    *field[5] = { &q->amplitude, &q->speed, &q->uScroll, &q->vScroll, &q->damage };
        int     i;

        memset(q, 0, sizeof *q);
        memcpy(q->name, word, sizeof q->name);
        q->sequence = strchr(q->name, '%') != NULL;
        for (i = 0; i < 5 && (p = next_word(p, word, sizeof word)) != NULL; i++)
            *field[i] = number(word);
        if (p == NULL && i < 5)
            break;
        if (q->sequence) {
            if (q->amplitude > LIQUID_FRAMES) q->amplitude = LIQUID_FRAMES;
            if (q->amplitude < 1) q->amplitude = 1;
            if (q->speed == 0) q->speed = 10;
        }
        g_count++;
        if (p == NULL)
            break;
    }
    Resource_Free(text);
}

int Tex_LiquidFind(const char *texture)
{
    int i, k;

    if (!g_read)
        liquid_read();
    for (i = 0; texture != NULL && i < g_count; i++) {
        char name[LIQUID_NAME + 8];

        liquid_name(&g_liquid[i], 1, name);
        for (k = 0; name[k] != '\0' && lower(name[k]) == lower(texture[k]); k++)
            ;
        if (name[k] == '\0' && texture[k] == '\0')
            return i;
    }
    return -1;
}

uint32_t Tex_LiquidFaceFlags(int entry)
{
    if (entry < 0 || entry >= g_count)
        return 0u;
    return MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP |
           (uint32_t)(g_liquid[entry].damage & 7) << LIQUID_DAMAGE_SHIFT;
}

int Tex_LiquidMarkFaces(Map *map)
{
    uint32_t i;
    int      marked = 0, *entry;

    if (map == NULL || map->textureCount == 0u ||
        (entry = (int *)PAL_Mem_Alloc((size_t)map->textureCount * sizeof *entry)) == NULL)
        return 0;
    for (i = 0; i < map->textureCount; i++)
        entry[i] = Tex_LiquidFind(map->textureNames + (size_t)i * MAP_TEXTURENAME_LEN);
    for (i = 0; i < map->faceCount; i++) {
        MapFace *f = &map->faces[i];

        if (f->textureId >= map->textureCount || entry[f->textureId] < 0)
            continue;
        f->flags |= Tex_LiquidFaceFlags(entry[f->textureId]);
        marked++;
    }
    PAL_Mem_Free(entry);
    return marked;
}

/* One picture of the entry, loaded (again) when need be. */
static const uint8_t *liquid_pixels(Liquid *q, int n, int *w, int *h)
{
    TexMip mip[TEX_MIP_LEVELS];
    char   name[LIQUID_NAME + 8], path[LIQUID_NAME + 32];

    if (q->tex[n] != NULL && Tex_GetMips(q->tex[n], mip) != TEX_OK) {      /* purged */
        Tex_Free(q->tex[n]);
        q->tex[n] = NULL;
        q->tried[n] = 0;
    }
    if (q->tex[n] == NULL && !q->tried[n]) {
        q->tried[n] = 1;
        liquid_name(q, n + 1, name);
        strcpy(path, "textures\\");
        strcat(path, name);
        strcat(path, ".TEX");
        q->tex[n] = Tex_Load(path);
        if (q->tex[n] != NULL && Tex_GetMips(q->tex[n], mip) != TEX_OK) {
            Tex_Free(q->tex[n]);
            q->tex[n] = NULL;
        }
    }
    if (q->tex[n] == NULL)
        return NULL;
    *w = Tex_Width(q->tex[n]);
    *h = Tex_Height(q->tex[n]);
    return mip[0].pixels;
}

void Tex_LiquidWarpTexel(int amplitude, int phase, int uScroll, int vScroll, int width, int height,
                      int x, int y, int *srcX, int *srcY)
{
    const int32_t *sine = liquid_sine();

    *srcX = (((amplitude * sine[(phase + y) & 127] + x * 65536) >> 16) + uScroll) & (width - 1);
    *srcY = (((amplitude * sine[(phase + x) & 127] + y * 65536) >> 16) + vScroll) & (height - 1);
}

/* 0x4860c0. A column's vertical and a row's horizontal shift are the same for all of it, so
 * they are taken out of the inner loop; Tex_LiquidWarpTexel is the definition. */
static int liquid_warp(Liquid *q, const uint8_t *src, int w, int h, float seconds)
{
    static int16_t shift[1024];
    const int32_t *sine = liquid_sine();
    const int      phase = (int)((float)q->speed * seconds);
    const int      u = (int)((float)q->uScroll * seconds), v = (int)((float)q->vScroll * seconds);
    int            x, y;

    if (w > 1024 || (w & (w - 1)) != 0 || (h & (h - 1)) != 0)
        return 0;
    if (q->warped == NULL && (q->warped = (uint8_t *)PAL_Mem_Alloc((size_t)w * (size_t)h)) == NULL)
        return 0;
    for (x = 0; x < w; x++)
        shift[x] = (int16_t)(((q->amplitude * sine[(phase + x) & 127]) >> 16) + (v & (h - 1)));
    for (y = 0; y < h; y++) {
        uint8_t  *out = q->warped + (size_t)y * (size_t)w;
        const int dx = ((q->amplitude * sine[(phase + y) & 127]) >> 16) + (u & (w - 1));

        for (x = 0; x < w; x++)
            out[x] = src[(size_t)((y + shift[x]) & (h - 1)) * (size_t)w + (size_t)((x + dx) & (w - 1))];
    }
    return 1;
}

int Tex_LiquidImage(int entry, float seconds, LiquidImage *out)
{
    Liquid        *q;
    const uint8_t *src;

    if (entry < 0 || entry >= g_count || out == NULL)
        return 0;
    q = &g_liquid[entry];
    if (!(seconds >= 0.0f && seconds < 1.0e6f))
        seconds = 0.0f;
    out->sequence = q->sequence;
    if (q->sequence) {
        const int n = (int)(seconds * (float)q->speed) % q->amplitude;

        out->pixels = liquid_pixels(q, n, &out->width, &out->height);
        return out->pixels != NULL;
    }
    src = liquid_pixels(q, 0, &out->width, &out->height);
    if (src == NULL)
        return 0;
    if (q->warped == NULL || q->at != seconds) {
        if (!liquid_warp(q, src, out->width, out->height, seconds)) {
            out->pixels = src;
            return 1;
        }
        q->at = seconds;
    }
    out->pixels = q->warped;
    return 1;
}

void Tex_LiquidFlush(void)
{
    int i, n;

    for (i = 0; i < g_count; i++) {
        for (n = 0; n < LIQUID_FRAMES; n++) {
            Tex_Free(g_liquid[i].tex[n]);
            g_liquid[i].tex[n] = NULL;
            g_liquid[i].tried[n] = 0;
        }
        PAL_Mem_Free(g_liquid[i].warped);
        g_liquid[i].warped = NULL;
    }
}
