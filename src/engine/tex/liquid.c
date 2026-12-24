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

#define LIQUID_FRAMES 16                      /* retail keeps 16 resource ids per entry */
#define LIQUID_NAME   40
#define LIQUID_LARGE  32767                   /* so that amplitude * 65536 fits */

typedef struct {
    char    name[LIQUID_NAME];                /* with its %d */
    char    first[LIQUID_NAME + 8];           /* the texture a map names */
    int     sequence;
    int     amplitude, speed, uScroll, vScroll, damage;   /* sequence: amplitude = pictures */
    Tex    *tex[LIQUID_FRAMES];
    uint8_t tried[LIQUID_FRAMES];
    uint8_t *warped;                          /* the newest, one of `buffer` */
    uint8_t *buffer[2];                       /* in turns: the last picture may still be drawn */
    int     at[3];                            /* the phase and scroll `warped` was made for */
    int   width, height;                  /* of its texture, once that was loaded; 0 = not yet */
} Liquid;

static Liquid *g_liquid;
static int     g_count, g_read;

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

    for (s += neg; *s >= '0' && *s <= '9' && v < LIQUID_LARGE; s++)
        v = v * 10 + (*s - '0');
    if (v > LIQUID_LARGE)
        v = LIQUID_LARGE;
    return neg ? -v : v;
}

/* Retail makes these pictures inside R_RenderFrame's _controlfp bracket (0x47e360: 24 bits,
 * chop), so there 0x43e510 chops as well, although it rounds to nearest everywhere else. */
static double chop24(double x)
{
    float    f = (float)x;
    uint32_t bits;

    if (f != 0.0f && (x > 0.0 ? (double)f > x : (double)f < x)) {
        memcpy(&bits, &f, sizeof bits);
        bits--;                               /* the next one towards zero */
        memcpy(&f, &bits, sizeof f);
    }
    return (double)f;
}

/* `x` chopped to a whole number and brought into 0..period - 1. */
static int liquid_steps(double x, int period)
{
    const int n = (int)((int64_t)x % period);

    return n < 0 ? n + period : n;
}

/* The whole number nearest to x, the even one of two, whatever the FPU is set to (PAL_FpuBeginRender chops). */
static int64_t nearest(double x)
{
    const int64_t n = (int64_t)x;
    const double  rest = x - (double)n;

    if (rest > 0.5 || (rest == 0.5 && (n & 1) != 0))
        return n + 1;
    return rest < -0.5 || (rest == -0.5 && (n & 1) != 0) ? n - 1 : n;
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

/* Room for one more entry, zeroed; NULL when there is no memory. */
static Liquid *liquid_more(void)
{
    if (g_count % 32 == 0) {
        Liquid *more = (Liquid *)PAL_Mem_Realloc(g_liquid, (size_t)(g_count + 32) * sizeof *more);

        if (more == NULL)
            return NULL;
        g_liquid = more;
    }
    memset(&g_liquid[g_count], 0, sizeof g_liquid[g_count]);
    return &g_liquid[g_count];
}

static void liquid_read(void)
{
    void           *text = NULL;
    size_t          size = 0;
    const char     *p;
    char            word[LIQUID_NAME];
    resource_result rr = Resource_LoadFile("text\\liquid.txt", &text, &size);

    if (rr == RESOURCE_ERR_NOTMOUNTED || rr == RESOURCE_ERR_MEMORY)
        return;                               /* asked again */
    g_read = 1;
    if (rr != RESOURCE_OK || text == NULL) {
        PAL_Log("Unable to open liquid.txt");
        return;
    }
    for (p = (const char *)text; (p = next_word(p, word, sizeof word)) != NULL;) {
        Liquid *q = liquid_more();
        int    *field[5];
        int     i;

        if (q == NULL) {
            PAL_Log("liquid.txt: out of memory");
            break;
        }
        field[0] = &q->amplitude;
        field[1] = &q->speed;
        field[2] = &q->uScroll;
        field[3] = &q->vScroll;
        field[4] = &q->damage;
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
        liquid_name(q, 1, q->first);
        g_count++;
    }
    Resource_Free(text);
}

int Tex_LiquidFind(const char *texture)
{
    int i, k;

    if (!g_read)
        liquid_read();
    for (i = 0; texture != NULL && i < g_count; i++) {
        const char *name = g_liquid[i].first;

        for (k = 0; name[k] != '\0' && lower(name[k]) == lower(texture[k]); k++)
            ;
        if (name[k] == '\0' && texture[k] == '\0')
            return i;
    }
    return -1;
}

/* The switch at decomp 125003: a class it does not know changes nothing, and 5 alone takes the
 * middle bit away first. (Some faces, subway rails, carry a class of their own.) */
uint32_t Tex_LiquidFaceFlags(const char *texture, uint32_t flags)
{
    const int entry = Tex_LiquidFind(texture);
    int       damage;

    if (entry < 0)
        return flags;
    flags |= MAP_FF_LIQUID | MAP_FF_NOLIGHTMAP;
    damage = g_liquid[entry].damage;
    if (damage < 1 || damage > 7)
        return flags;
    if (damage == 5)
        flags &= ~(2u << LIQUID_DAMAGE_SHIFT);
    return flags | (uint32_t)damage << LIQUID_DAMAGE_SHIFT;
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
        if (q->tex[n] == NULL && Tex_LastResult() == TEX_ERR_MEMORY)
            q->tried[n] = 0;                                  /* there may be room later */
        if (q->tex[n] != NULL && Tex_GetMips(q->tex[n], mip) != TEX_OK) {
            Tex_Free(q->tex[n]);
            q->tex[n] = NULL;
        }
    }
    if (q->tex[n] == NULL)
        return NULL;
    *w = q->width = Tex_Width(q->tex[n]);
    *h = q->height = Tex_Height(q->tex[n]);
    return mip[0].pixels;
}

void Tex_LiquidWarpTexel(int amplitude, int phase, int uScroll, int vScroll, int width, int height,
                      int x, int y, int *srcX, int *srcY)
{
    const int32_t *sine = liquid_sine();

    *srcX = (((amplitude * sine[(phase + y) & 127]) >> 16) + x + uScroll) & (width - 1);
    *srcY = (((amplitude * sine[(phase + x) & 127]) >> 16) + y + vScroll) & (height - 1);
}

/* 0x4860c0. A column's vertical and a row's horizontal shift are the same for all of it, so
 * they are taken out of the inner loop; Tex_LiquidWarpTexel is the definition. The picture
 * changes `speed` times a second, less often than a frame is drawn. */
static int liquid_warp(Liquid *q, const uint8_t *src, int w, int h, float seconds)
{
    static int32_t shift[1024];
    const int32_t *sine = liquid_sine();
    int            at[3], x, y;

    if (w > 1024 || (w & (w - 1)) != 0 || (h & (h - 1)) != 0)
        return 0;
    at[0] = liquid_steps((double)q->speed * (double)seconds, 128);
    at[1] = liquid_steps((double)q->uScroll * (double)seconds, w);
    at[2] = liquid_steps((double)q->vScroll * (double)seconds, h);
    if (q->warped != NULL && memcmp(at, q->at, sizeof at) == 0)
        return 1;
    x = q->warped != NULL && q->warped == q->buffer[0];
    if (q->buffer[x] == NULL && (q->buffer[x] = (uint8_t *)PAL_Mem_Alloc((size_t)w * (size_t)h)) == NULL)
        return 0;
    q->warped = q->buffer[x];
    memcpy(q->at, at, sizeof at);
    for (x = 0; x < w; x++)
        shift[x] = ((q->amplitude * sine[(at[0] + x) & 127]) >> 16) + at[2];
    for (y = 0; y < h; y++) {
        uint8_t  *out = q->warped + (size_t)y * (size_t)w;
        const int dx = ((q->amplitude * sine[(at[0] + y) & 127]) >> 16) + at[1];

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
        /* 0x4860ee: time / (1 / speed) */
        const int n = liquid_steps(chop24((double)seconds / chop24(1.0 / (double)q->speed)),
                                   q->amplitude);

        out->pixels = liquid_pixels(q, n, &out->width, &out->height);
        return out->pixels != NULL;
    }
    src = liquid_pixels(q, 0, &out->width, &out->height);
    if (src == NULL)
        return 0;
    out->pixels = liquid_warp(q, src, out->width, out->height, seconds) ? q->warped : src;
    return 1;
}

int Tex_LiquidChip(int entry, float seconds, int *frame, float scroll[2], int *sequence)
{
    const Liquid  *q;
    int            w, h;

    if (entry < 0 || entry >= g_count)
        return 0;
    q = &g_liquid[entry];
    if (!(seconds >= 0.0f && seconds < 1.0e6f))
        seconds = 0.0f;
    *sequence = q->sequence;
    scroll[0] = scroll[1] = 0.0f;
    if (q->sequence) {
        /* 0x4860f4, measured on the original: outside that bracket, so to the nearest */
        *frame = liquid_steps((double)nearest((double)q->speed * (double)seconds), q->amplitude);
        return 1;
    }
    /* 0x48628e: twice the software's phase, which is two turns in 128 steps: so eight pictures make one turn.
     * PORT DECISION: retail takes the scroll modulo half a picture, and it jumps back each time; here it is
     * modulo a whole one, at the same speed. */
    *frame = (int)(nearest(2.0 * (double)q->speed * (double)seconds) & 127) >> 4;
    /* Its size, but not its texels: the chip has them, and a full zone throws them out again and again. */
    w = q->width;
    h = q->height;
    if (w == 0 && liquid_pixels(&g_liquid[entry], 0, &w, &h) == NULL)
        return 0;
    scroll[0] = (float)fmod((double)q->uScroll * (double)seconds, (double)w) / (float)w;
    scroll[1] = (float)fmod((double)q->vScroll * (double)seconds, (double)h) / (float)h;
    return 1;
}

int Tex_LiquidChipImage(int entry, int frame, int *width, int *height, uint8_t *out)
{
    Liquid        *q;
    const uint8_t *src;
    int            x, y, sx, sy;

    if (entry < 0 || entry >= g_count)
        return 0;
    q = &g_liquid[entry];
    if (frame < 0 || frame >= (q->sequence ? q->amplitude : LIQUID_GPU_FRAMES))
        return 0;
    src = liquid_pixels(q, q->sequence ? frame : 0, width, height);
    if (src == NULL)
        return 0;
    for (y = 0; out != NULL && y < *height; y++)
        for (x = 0; x < *width; x++) {
            sx = x;
            sy = y;
            if (!q->sequence)
                Tex_LiquidWarpTexel(q->amplitude, frame * 8, 0, 0, *width, *height,
                                    x, y, &sx, &sy);
            out[y * *width + x] = src[sy * *width + sx];
        }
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
        for (n = 0; n < 2; n++) {
            PAL_Mem_Free(g_liquid[i].buffer[n]);
            g_liquid[i].buffer[n] = NULL;
        }
        g_liquid[i].warped = NULL;
        g_liquid[i].width = g_liquid[i].height = 0;
    }
}
