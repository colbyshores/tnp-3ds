/*
 * pal_gpu_n3ds.c - pal.h, 10, on the console's PICA200, by way of citro3d.
 *
 * Provenance: original.
 *
 * The chip draws the picture that is being shown next while the game goes on. It draws into video memory and then
 * copies the result, turned to the panel's colours, into one of the top screen's three buffers; when that is done
 * the picture is `ready` for pace.h, exactly as one that the software renderer has written.
 *
 * What differs from the desktop: 5 bits a channel in textures; at most 8 moving lights on a draw (the first
 * ones of the game's list); and a straight line for the gamma curve, for the chip has no table behind the sum of
 * all light.
 *
 * Moving light: rgb * (1 - d*d / R*R) for each pixel. The lighting unit's second colour is, without any of its
 * tables, light colour x material x distance table, whatever way the surface looks; the table is that falloff
 * over d / R.
 *
 * 800 dots across (the player's choice, off at first): while the slider is down the one picture is drawn as wide as the two
 * eyes' together. Everything has room for two eyes already, so nothing is made anew when the slider moves.
 */
#include <3ds.h>
#include <citro3d.h>
#include <malloc.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/etc1.h"
#include "../common/gpu.h"
#include "../common/jobs.h"
#include "pal_n3ds_gpu.h"
#include "texels.h"

extern const u8  gpu_shbin[];
extern const u32 gpu_shbin_size;
extern u32 __ctru_linear_heap, __ctru_linear_heap_size;

#define W 400
#define H 240
#define LIGHTS 8
#define OVER_W 512                        /* the picture over everything: its texture */
#define OVER_H 256
#define VRAM_SPARE (64u * 1024u)
#define STAGING    (32u * 1024u)          /* textures go to video memory in pieces of this size */
#define STEADY     3                      /* pictures for which the slider has to stay before the kind of picture changes */
#define DOWN       0.02f                  /* so little of the slider is down: the engine makes nothing of it either (eye_slope) */
#define COMMANDS   (2u * C3D_DEFAULT_CMDBUF_SIZE)        /* for a picture for each eye */

typedef struct { C3D_Tex tex; u8 used, light; } Texture;

static struct {
    int                up;
    C3D_RenderTarget  *target;
    DVLB_s            *dvlb;
    shaderProgram_s    program;
    int                uEye, uClip[4], uShift;
    C3D_LightEnv       env;
    C3D_Light          lamp[LIGHTS];
    C3D_LightLutDA     falloff;
    Texture            texture[PAL_GPU_TEXTURES];
    C3D_Tex            old[256];          /* freed, but the chip may still be reading them */
    int                olds;
    pal_gpu_vertex    *lasting;
    pal_gpu_vertex    *vertex[2];         /* one the game writes, one the chip reads; four more for the overlay */
    u16               *index[2];
    int                side;
    atomic_int         nvertex[2], nindex[2];      /* taken from the front, and from the back */
    pal_gpu_picture    picture;
    int                showing;           /* `draw` may be under way: PAL_Gpu_Wait before touching anything */
    u8                *shown;             /* the picture that the overlay's texture holds */
    u16                overColor[256];
    int                overW, overH;
    LightEvent         done;
    volatile int       buffer;            /* the picture under way goes to this one, or -1 */
    volatile int       kind;              /* N3DS_FLAT and so on */
    int                slider;            /* the console has one */
    int                canWide;           /* its screen can show 800 dots */
    int                wide, steady;      /* it does, unless flat pictures come from elsewhere; how long it should be otherwise */
    u8                *staging;           /* two halves, see to_vram */
    int                half;
    /* for the log */
    u32                pictures;
    float              draws, most, longest;       /* the chip's time, and how full its commands' buffer was */
    volatile float     ms, hand[3];       /* see pal_gpu_info */
    double             given;             /* when PAL_Gpu_Show passed it on */
    u32                least;             /* linear memory that was free at the worst */
    u32                early, earliest;   /* waits that ended before their time, and after how many ms at most */
} *G;

/* ---- the chip and the screen ------------------------------------------------------ */

/* In libctru's event thread, when the chip has copied something (its event PPF): a picture to its buffer, or a
 * texture to video memory. Only a picture is waited for, and the event is its own as long as one is under way:
 * the chip does everything in the order it was told, and before a picture begins (C3D_FrameBegin) its queue is
 * empty. That goes for a picture that was given up, too: its late event finds none under way. */
static void on_copied(void *unused)
{
    int i;

    (void)unused;
    if (G == NULL)
        return;
    if ((i = G->buffer) < 0)
        return;
    n3ds_top_ready(i, G->kind);
    G->buffer = -1;                       /* last: from here on the next picture may begin */
    LightEvent_Signal(&G->done);
}

void n3ds_gpu_idle(void)
{
    u64 from;

    if (G == NULL || !G->up)
        return;
    from = svcGetSystemTick();
    while (G->buffer >= 0)                /* a chip that hangs does not hang the game */
        if (LightEvent_WaitTimeout(&G->done, 1000000000LL) != 0) {
            const u32 ms = (u32)((svcGetSystemTick() - from) / (SYSCLOCK_ARM11 / 1000));

            if (G->buffer < 0)
                break;
            if (ms < 900u) {              /* Measured: it says "timeout" at once, twice in a thousand pictures in 3D */
                G->early++;
                G->earliest = ms > G->earliest ? ms : G->earliest;
                svcSleepThread(100000LL); /* should it say so again and again */
                continue;
            }
            PAL_Log("GPU: no answer for a second, picture given up");
            if (G->kind == N3DS_DEEP)
                G->kind = N3DS_FLAT;      /* who knows what the right eye has */
            on_copied(NULL);
        }
}

/* The chip reads nothing now: give back what was freed. */
static void old_out(void)
{
    while (G->olds > 0)
        C3D_TexDelete(&G->old[--G->olds]);
}

/* The half of the staging buffer that may be written now. */
static u8 *staging(void) { return G->staging + (G->half ? STAGING : 0u); }

/* Copy it. Nobody waits for the end of a copy: citro3d's own wait is for the event PPF, which every picture and copy
 * leaves signalled. But C3D_SyncTextureCopy begins with gxCmdQueueWait, and that returns when nothing in the queue is
 * left to do, copies like draws. So the half that is written next was read by the copy before last, and that
 * is over; and what draws the texture comes later still. */
static void to_vram(void *to, u32 size)
{
    u8 *from = staging();

    n3ds_flush(from, size);
    if (PAL_QuitRequested())
        return;                           /* as in PAL_Gpu_Show */
    C3D_SyncTextureCopy((u32 *)(void *)from, 0, (u32 *)to, 0, size, 8);
    G->half ^= 1;
}

static void count_memory(void)
{
    const u32 now = (u32)linearSpaceFree();

    G->least = now < G->least ? now : G->least;
}

static void *linear(size_t n)
{
    void *p = linearAlloc(n);

    if (p == NULL && G->olds > 0) {
        n3ds_gpu_idle();
        old_out();
        p = linearAlloc(n);
    }
    return p;
}

/* ---- opening and closing ------------------------------------------------------------ */

/* The table ends at d = 255/256, and that value counts for all beyond: it has to be 0. */
static float falloff(float d, float unused, float unused2)
{
    (void)unused;
    (void)unused2;
    d *= 256.0f / 255.0f;
    return d < 1.0f ? 1.0f - d * d : 0.0f;
}

static int start(void)
{
    static const C3D_Material one = { { 0 }, { 0 }, { 1.0f, 1.0f, 1.0f }, { 0 }, { 0 } };
    static const char *const  row[4] = { "clipx", "clipy", "clipz", "clipw" };
    C3D_AttrInfo             *attr;
    u8                        white[64];
    int                       i;

    /* Room for two eyes, one behind the other: so there is one clearing, one list of commands and one copy for both.
     * Each of these is a call to the graphics service, for which the chip stands still for more than a millisecond
     * (measured on an Old 3DS). */
    G->target = C3D_RenderTargetCreate(H, 2 * W, GPU_RB_RGBA8, GPU_RB_DEPTH24);
    G->dvlb = DVLB_ParseFile((u32 *)(uintptr_t)gpu_shbin, gpu_shbin_size);
    if (G->target == NULL || G->dvlb == NULL)
        return 0;
    shaderProgramInit(&G->program);
    shaderProgramSetVsh(&G->program, &G->dvlb->DVLE[0]);
    C3D_BindProgram(&G->program);
    G->uEye = shaderInstanceGetUniformLocation(G->program.vertexShader, "eye");
    G->uShift = shaderInstanceGetUniformLocation(G->program.vertexShader, "shift");
    for (i = 0; i < 4; i++)
        G->uClip[i] = shaderInstanceGetUniformLocation(G->program.vertexShader, row[i]);
    attr = C3D_GetAttrInfo();
    AttrInfo_Init(attr);
    AttrInfo_AddLoader(attr, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(attr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attr, 2, GPU_SHORT, 2);
    AttrInfo_AddLoader(attr, 3, GPU_UNSIGNED_BYTE, 4);

    C3D_LightEnvInit(&G->env);
    C3D_LightEnvMaterial(&G->env, &one);
    C3D_LightEnvClampHighlights(&G->env, false);          /* also on the side away from the light */
    LightLutDA_Create(&G->falloff, falloff, 0.0f, 1.0f, 0.0f, 0.0f);
    for (i = 0; i < LIGHTS; i++) {
        C3D_LightInit(&G->lamp[i], &G->env);
        C3D_LightAmbient(&G->lamp[i], 0.0f, 0.0f, 0.0f);
        C3D_LightDiffuse(&G->lamp[i], 0.0f, 0.0f, 0.0f);
        C3D_LightSpecular1(&G->lamp[i], 0.0f, 0.0f, 0.0f);
        C3D_LightDistAttnEnable(&G->lamp[i], true);
        C3D_LightDistAttn(&G->lamp[i], &G->falloff);
        C3D_LightEnable(&G->lamp[i], false);
    }
    for (i = 0; i < 2; i++) {
        G->vertex[i] = (pal_gpu_vertex *)linearAlloc((PAL_GPU_VERTICES + 4) * sizeof (pal_gpu_vertex));
        G->index[i] = (u16 *)linearAlloc((PAL_GPU_INDICES + 6) * sizeof (u16));
        if (G->vertex[i] == NULL || G->index[i] == NULL)
            return 0;
    }
    if (!C3D_TexInit(&G->texture[0].tex, OVER_W, OVER_H, GPU_RGBA5551))       /* 0 is the overlay's here */
        return 0;
    G->texture[0].used = 1;
    C3D_TexSetFilter(&G->texture[0].tex, GPU_NEAREST, GPU_NEAREST);
    memset(G->texture[0].tex.data, 0, G->texture[0].tex.size);
    /* and the last one is white, for draws without a texture */
    if (!C3D_TexInit(&G->texture[PAL_GPU_TEXTURES - 1].tex, 8, 8, GPU_L8))
        return 0;
    G->texture[PAL_GPU_TEXTURES - 1].used = 1;
    memset(white, 255, sizeof white);
    memcpy(G->texture[PAL_GPU_TEXTURES - 1].tex.data, white, sizeof white);
    n3ds_flush(G->texture[0].tex.data, G->texture[0].tex.size);
    n3ds_flush(G->texture[PAL_GPU_TEXTURES - 1].tex.data, sizeof white);
    G->shown = (u8 *)calloc(OVER_W, OVER_H);
    G->staging = (u8 *)linearAlloc(2u * STAGING);
    return G->shown != NULL && G->staging != NULL;
}

/* Old 2DS guard (issue #4): the wedge model has one rigid LCD panel with one
 * shared backlight, so powering the bottom backlight off blanks the whole
 * display while audio/game continue. TNP has no bottom-backlight-off path
 * today (the bottom screen is always in use); this cached gate is for any
 * future one: Old 2DS and an unreadable CFGU model must stay lit. */
enum { N3DS_PANEL_SHARED = 0, N3DS_PANEL_SEPARATE = 1, N3DS_PANEL_UNKNOWN = 2 };
static int n3ds_panel_kind(void)
{
    static int cached = -1;

    if (cached >= 0)
        return cached;
    u8 model = 0xFF;
    bool known = false;

    if (R_SUCCEEDED(cfguInit())) {
        known = R_SUCCEEDED(CFGU_GetSystemModel(&model));
        cfguExit();
    }
    cached = !known ? N3DS_PANEL_UNKNOWN
                    : (model == CFG_MODEL_2DS ? N3DS_PANEL_SHARED : N3DS_PANEL_SEPARATE);
    return cached;
}

static bool n3ds_single_panel_backlight(void)
{
    return n3ds_panel_kind() != N3DS_PANEL_SEPARATE;
}

int PAL_Gpu_Open(void)
{
    char line[120];

    if (G != NULL)
        return 1;
    G = calloc(1, sizeof *G);
    if (G == NULL)
        return 0;
    G->buffer = -1;
    G->least = 0xffffffffu;
    LightEvent_Init(&G->done, RESET_ONESHOT);
    if (!C3D_Init(COMMANDS)) {
        free(G);
        G = NULL;
        return 0;
    }
    G->up = 1;
    n3ds_top_refresh();                  /* citro3d has taken the refresh for itself */
    gspSetEventCallback(GSPGPU_EVENT_PPF, on_copied, NULL, false);
    if (!start()) {
        PAL_Log("GPU: cannot be used, not enough memory");
        PAL_Gpu_Close();
        return 0;
    }
    {   /* a 2DS has no slider, whatever it says */
        u8 model = CFG_MODEL_3DS;

        if (R_SUCCEEDED(cfguInit())) {
            CFGU_GetSystemModel(&model);
            cfguExit();
        }
        G->slider = model != CFG_MODEL_2DS && model != CFG_MODEL_N2DSXL;
    }
    G->canWide = n3ds_panel_kind() == N3DS_PANEL_SEPARATE;        /* libctru's gfx.h: not on an Old 2DS, but on a New 2DS XL */
    if (n3ds_single_panel_backlight()) {
        PAL_Log(n3ds_panel_kind() == N3DS_PANEL_SHARED
                    ? "screen: Old 2DS shares one LCD panel; bottom backlight must stay lit"
                    : "screen: console model unknown; bottom backlight kept lit");
    }
    snprintf(line, sizeof line, "GPU: PICA200, %lu KB of video memory and %lu KB of linear memory free",
             (u32)vramSpaceFree() / 1024u, (u32)linearSpaceFree() / 1024u);
    PAL_Log(line);
    return 1;
}

void PAL_Gpu_Close(void)
{
    char line[120];
    int  i;

    if (G == NULL)
        return;
    n3ds_board_wait();                    /* it has the chip */
    PAL_Gpu_Wait();
    n3ds_gpu_idle();
    if (G->pictures > 0u) {
        snprintf(line, sizeof line, "GPU: %lu pictures, the chip took %.1f ms on average, %.1f at most", G->pictures,
                 (double)(G->draws / (float)G->pictures), (double)G->most);
        PAL_Log(line);
        snprintf(line, sizeof line, "GPU: at least %lu KB of linear memory were free, commands took %.0f %% of their room",
                 G->least / 1024u, (double)(G->longest * 100.0f));
        PAL_Log(line);
        if (G->early != 0u) {
            snprintf(line, sizeof line, "GPU: %lu waits ended early, after %lu ms at most", G->early, G->earliest);
            PAL_Log(line);
        }
    }
    gspSetEventCallback(GSPGPU_EVENT_PPF, NULL, NULL, false);
    svcSleepThread(1000000LL);            /* it may be in its last lines, which touch G */
    G->up = 0;
    old_out();
    for (i = 0; i < PAL_GPU_TEXTURES; i++)
        if (G->texture[i].used)
            C3D_TexDelete(&G->texture[i].tex);
    for (i = 0; i < 2; i++) {
        linearFree(G->vertex[i]);
        linearFree(G->index[i]);
    }
    linearFree(G->lasting);
    if (G->dvlb != NULL) {
        shaderProgramFree(&G->program);
        DVLB_Free(G->dvlb);
    }
    if (G->target != NULL)
        C3D_RenderTargetDelete(G->target);
    C3D_Fini();                           /* the chip has done everything */
    linearFree(G->staging);
    n3ds_top_refresh();
    free(G->shown);
    free(G);
    G = NULL;
}

/* How far up the slider is; a 2DS has none. */
static float slider(void) { return G->slider && n3ds_top_right(2) != NULL ? osGet3DSliderState() : 0.0f; }

int PAL_Gpu_Info(pal_gpu_info *out)
{
    if (G == NULL)
        return 0;
    out->width = W;
    out->height = H;
    out->lights = LIGHTS;
    out->bytes = (int)(vramSpaceFree() + linearSpaceFree());
    out->ms = G->ms;
    out->hand[0] = G->hand[0];
    out->hand[1] = G->hand[1];
    out->hand[2] = G->hand[2];
    out->depth = slider();
    out->wide = G->canWide;
    /* PORT DECISION, the owner's: 256 on an Old 3DS, 512 on a New one, which has more memory */
    out->side = n3ds_large() ? 512 : 256;
    out->spare = n3ds_large() ? out->bytes - (12 << 20) : 1 << 20;
    return 1;
}

/* ---- textures ------------------------------------------------------------------------- */

static int texture_new(int w, int h, int mips, GPU_TEXCOLOR format, int large)
{
    const C3D_TexInitParams p = { (u16)w, (u16)h, (u8)(mips - 1), format, GPU_TEX_2D, false };
    C3D_TexInitParams       v = p;
    int                     i, tries;

    if (G == NULL || !gpu_size_ok(w, h, mips))
        return 0;
    PAL_Gpu_Wait();
    count_memory();
    for (i = 1; i < PAL_GPU_TEXTURES - 1 && G->texture[i].used; i++) { }
    if (i == PAL_GPU_TEXTURES - 1)
        return 0;
    v.onVram = true;                      /* faster for the chip; for what stays as long as the map */
    for (tries = 0; tries < 2; tries++) {
        const int more = tries == 0 && G->olds > 0;      /* there is room to be had: the last map's, freed but not given back */

        if ((large && vramSpaceFree() > VRAM_SPARE && C3D_TexInitWithParams(&G->texture[i].tex, NULL, v)) ||
            (!(large && more) && C3D_TexInitWithParams(&G->texture[i].tex, NULL, p))) {
            G->texture[i].used = 1;
            return i;
        }
        if (!more)
            break;
        n3ds_gpu_idle();
        old_out();
    }
    return 0;
}

static int wall_texture(int w, int h, int mips, unsigned flags, GPU_TEXCOLOR format)
{
    const int t = texture_new(w, h, mips, format, mips > 1);

    if (t != 0) {
        C3D_Tex *tex = &G->texture[t].tex;

        C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetFilterMipmap(tex, GPU_NEAREST);
        C3D_TexSetWrap(tex, flags & PAL_GPU_CLAMP_U ? GPU_CLAMP_TO_EDGE : GPU_REPEAT,
                       flags & PAL_GPU_CLAMP_V ? GPU_CLAMP_TO_EDGE : GPU_REPEAT);
    }
    return t;
}

int PAL_Gpu_Texture(int w, int h, int mips, unsigned flags) { return wall_texture(w, h, mips, flags, GPU_RGBA5551); }

#define STAGING_OF(w, rows, bytes) ((u32)(w) * (u32)(rows) * (bytes))

static int in_vram(const void *p)
{
    return (uintptr_t)p >= OS_VRAM_VADDR && (uintptr_t)p < OS_VRAM_VADDR + OS_VRAM_SIZE;
}

void PAL_Gpu_TextureLoad(int texture, int mip, const uint8_t *pixels, const uint8_t rgba[256][4])
{
    C3D_Tex *tex;
    u16      color[256];
    u32      size;
    u8      *to;
    int      i, w, h, rows, y;

    if (G == NULL || texture <= 0 || texture >= PAL_GPU_TEXTURES - 1 || !G->texture[texture].used)
        return;
    tex = &G->texture[texture].tex;
    if (mip < 0 || mip > tex->maxLevel)
        return;
    PAL_Gpu_Wait();
    w = tex->width >> mip;
    h = tex->height >> mip;
    for (i = 0; i < 256; i++)
        color[i] = texel_5551(rgba[i]);
    to = (u8 *)C3D_Tex2DGetImagePtr(tex, mip, &size);
    if (!in_vram(to)) {
        texels_5551((u16 *)(void *)to, pixels, w, h, color);
        n3ds_flush(to, size);
        return;
    }
    /* So many rows of tiles at a time as go into the staging buffer. The first ones in memory are the last rows. */
    rows = (int)(STAGING / ((u32)w * 2u)) & ~7;
    for (y = h; y > 0; y -= rows, to += STAGING_OF(w, rows, 2)) {
        rows = rows < y ? rows : y;
        texels_5551((u16 *)(void *)staging(), pixels + (y - rows) * w, w, rows, color);
        to_vram(to, STAGING_OF(w, rows, 2));
    }
}

/* PORT DECISION: the tone goes through the blocks' colours, not through each texel, which the chip cannot do. The tools put
 * the tone the game starts with into the pictures, so that nothing is to be done here as long as nobody moves a slider. */
int PAL_Gpu_TextureEtc1(int w, int h, int mips, unsigned flags, int alpha, uint8_t *data, const uint8_t *tone)
{
    const int t = wall_texture(w, h, mips, flags, alpha ? GPU_ETC1A4 : GPU_ETC1);
    u32       bytes = 0, n;
    u8       *to;
    int       k;

    if (t == 0)
        return 0;
    for (k = 0; k < mips; k++)
        bytes += etc1_bytes(w >> k, h >> k, alpha);
    if (tone != NULL)
        etc1_tone(data, bytes, alpha, tone);
    to = (u8 *)G->texture[t].tex.data;
    if (!in_vram(to)) {
        memcpy(to, data, bytes);
        n3ds_flush(to, bytes);
        return t;
    }
    for (; bytes > 0; bytes -= n, data += n, to += n) {
        n = bytes < STAGING ? bytes : STAGING;
        memcpy(staging(), data, n);
        to_vram(to, n);
    }
    return t;
}

void PAL_Gpu_TextureFree(int texture)
{
    if (G == NULL || texture <= 0 || texture >= PAL_GPU_TEXTURES - 1 || !G->texture[texture].used)
        return;
    PAL_Gpu_Wait();
    if (G->olds == (int)(sizeof G->old / sizeof G->old[0])) {
        n3ds_gpu_idle();
        old_out();
    }
    G->old[G->olds++] = G->texture[texture].tex;
    G->texture[texture].used = 0;
}

int PAL_Gpu_LightTexture(int w, int h, const uint8_t *grey)
{
    const int t = texture_new(w, h, 1, GPU_L8, 1);
    C3D_Tex  *tex;
    u8       *to;
    int       rows, y;

    if (t == 0)
        return 0;
    tex = &G->texture[t].tex;
    C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    to = (u8 *)tex->data;
    if (!in_vram(to)) {
        texels_8(to, grey, w, h);
        n3ds_flush(to, tex->size);
        return t;
    }
    rows = (int)(STAGING / (u32)w) & ~7;
    for (y = h; y > 0; y -= rows, to += STAGING_OF(w, rows, 1)) {
        rows = rows < y ? rows : y;
        texels_8(staging(), grey + (y - rows) * w, w, rows);
        to_vram(to, STAGING_OF(w, rows, 1));
    }
    return t;
}

/* ---- corners ---------------------------------------------------------------------------- */

int PAL_Gpu_Lasting(const pal_gpu_vertex *v, int n)
{
    char line[180];

    if (G == NULL || n > 65536)
        return 0;
    PAL_Gpu_Wait();
    n3ds_gpu_idle();
    linearFree(G->lasting);
    G->lasting = (pal_gpu_vertex *)linear((size_t)n * sizeof *v);
    count_memory();
    snprintf(line, sizeof line, "GPU: a new map; free: %lu KB of video memory, %lu KB of linear memory (%lu at the worst), "
             "%lu KB of the heap's %lu", (u32)vramSpaceFree() / 1024u, (u32)linearSpaceFree() / 1024u, G->least / 1024u,
             (envGetHeapSize() - (u32)mallinfo().uordblks) / 1024u, envGetHeapSize() / 1024u);
    PAL_Log(line);
    if (G->lasting == NULL)
        return 0;
    memcpy(G->lasting, v, (size_t)n * sizeof *v);
    n3ds_flush(G->lasting, (u32)((size_t)n * sizeof *v));
    return 1;
}

/* `n` of `most` from one end; where they begin, or -1. Each side says first what it takes and looks at the
 * other's then: when both reach for the last ones, at least one of them sees that it is too much. */
static int take(atomic_int count[2], int back, int n, int most)
{
    const int at = atomic_fetch_add(&count[back], n);

    if (at + n + atomic_load(&count[!back]) > most) {
        atomic_fetch_sub(&count[back], n);
        return -1;
    }
    return back ? most - at - n : at;
}

pal_gpu_vertex *PAL_Gpu_Vertices(int n, int *first)
{
    if (G == NULL)
        return NULL;
    PAL_Gpu_Wait();
    return (*first = take(G->nvertex, 0, n, PAL_GPU_VERTICES)) < 0 ? NULL : G->vertex[G->side] + *first;
}

/* On the second core, while the game takes from the front. PAL_Gpu_Wait has been called for this picture. */
pal_gpu_vertex *PAL_Gpu_VerticesBack(int n, int *first)
{
    if (G == NULL)
        return NULL;
    return (*first = take(G->nvertex, 1, n, PAL_GPU_VERTICES)) < 0 ? NULL : G->vertex[G->side] + *first;
}

uint16_t *PAL_Gpu_Indices(int n, int *first)
{
    if (G == NULL)
        return NULL;
    PAL_Gpu_Wait();
    return (*first = take(G->nindex, 0, n, PAL_GPU_INDICES)) < 0 ? NULL : G->index[G->side] + *first;
}

uint16_t *PAL_Gpu_IndicesBack(int n, int *first)
{
    if (G == NULL)
        return NULL;
    return (*first = take(G->nindex, 1, n, PAL_GPU_INDICES)) < 0 ? NULL : G->index[G->side] + *first;
}

/* ---- the picture -------------------------------------------------------------------------- */

static u32 grey_alpha(float grey, float alpha)
{
    const u32 g = grey <= 0.0f ? 0u : grey >= 1.0f ? 255u : (u32)(grey * 255.0f + 0.5f);
    const u32 a = alpha <= 0.0f ? 0u : alpha >= 1.0f ? 255u : (u32)(alpha * 255.0f + 0.5f);

    return g | g << 8 | g << 16 | a << 24;
}

/*
 * The combiner's stages; numbers are bytes, cut at 0 and 255 after each.
 *   PLAIN   0: texel x corner
 *   LIT     0: corner x light texture                  (or the corner's alone)
 *           1: + the moving lights
 *           2: - ambient
 *           3: x slope + what gamma makes of ambient    = the line through gamma, not under ambient
 *           4: x texel
 * Alpha is texel x corner in the last one.
 */
static void stages(const pal_gpu_picture *p, const pal_gpu_draw *d, int lights)
{
    const float half = p->line[0] > 1.0f ? 0.5f : 1.0f;
    C3D_TexEnv *e;
    int         i, last = d->model == PAL_GPU_LIT ? 4 : 0;

    for (i = 0; i < 6; i++)
        C3D_TexEnvInit(C3D_GetTexEnv(i));                 /* passes on what it gets */
    if (d->model == PAL_GPU_LIT) {
        e = C3D_GetTexEnv(0);
        C3D_TexEnvSrc(e, C3D_Both, GPU_PRIMARY_COLOR, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(e, C3D_RGB, d->light != 0 ? GPU_MODULATE : GPU_REPLACE);
        if (lights) {
            e = C3D_GetTexEnv(1);
            C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_FRAGMENT_SECONDARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(e, C3D_RGB, GPU_ADD);
        }
        e = C3D_GetTexEnv(2);
        C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(e, C3D_RGB, GPU_SUBTRACT);
        C3D_TexEnvColor(e, grey_alpha(p->ambient, 1.0f));
        e = C3D_GetTexEnv(3);
        C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_CONSTANT);
        C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
        C3D_TexEnvFunc(e, C3D_RGB, GPU_MULTIPLY_ADD);
        C3D_TexEnvColor(e, grey_alpha(p->line[0] * half, (p->line[1] + p->line[0] * p->ambient) * half));
        C3D_TexEnvScale(e, C3D_RGB, half < 1.0f ? GPU_TEVSCALE_2 : GPU_TEVSCALE_1);
    }
    e = C3D_GetTexEnv(last);
    C3D_TexEnvSrc(e, C3D_RGB, last != 0 ? GPU_PREVIOUS : GPU_PRIMARY_COLOR, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
    C3D_TexEnvSrc(e, C3D_Alpha, GPU_PRIMARY_COLOR, GPU_TEXTURE0, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(e, C3D_Alpha, GPU_MODULATE);
}

/* The lights of one draw. The unit counts from the eye. */
static void lamps(const pal_gpu_picture *p, unsigned mask)
{
    int i, n = 0;

    if (mask == 0u) {
        C3D_LightEnvBind(NULL);
        return;
    }
    for (i = 0; i < p->lights && n < LIGHTS; i++)
        if (mask >> i & 1u) {
            const pal_gpu_light *l = &p->light[i];
            C3D_Light           *lamp = &G->lamp[n++];
            C3D_FVec             at = FVec4_New(l->at[0] - p->eye[0], l->at[1] - p->eye[1], l->at[2] - p->eye[2], 1.0f);

            C3D_LightPosition(lamp, &at);
            C3D_LightSpecular0(lamp, l->rgb[0], l->rgb[1], l->rgb[2]);
            lamp->conf.distAttnScale = f32tof20(1.0f / l->reach);
            lamp->conf.distAttnBias = f32tof20(0.0f);
            lamp->flags |= C3DF_Light_Dirty;
            C3D_LightEnable(lamp, true);
        }
    for (; n < LIGHTS; n++)
        C3D_LightEnable(&G->lamp[n], false);
    C3D_LightEnvBind(&G->env);
}

static void row(int uniform, const float v[3], float times, float w)
{
    C3D_FVUnifSet(GPU_VERTEX_SHADER, uniform, v[0] * times, v[1] * times, v[2] * times, w);
}

static void corners(const void *from)
{
    C3D_BufInfo *b = C3D_GetBufInfo();

    BufInfo_Init(b);
    BufInfo_Add(b, from, sizeof (pal_gpu_vertex), 4, 0x3210);
}

/* Not the chip's early depth test, though it would save a tenth: on the console it left out far faces that are in sight,
 * and with evenly spread depths a good part of the picture. */
static void state(int blend)
{
    C3D_AlphaTest(blend != PAL_GPU_SOLID, GPU_GREATER, blend == PAL_GPU_CUT ? 127 : 0);
    if (blend == PAL_GPU_BLEND)
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_SRC_ALPHA,
                       GPU_ONE_MINUS_SRC_ALPHA);
    else
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

/* The picture over everything: its texels and the corners of its square, for both eyes. */
static void make_over(const pal_gpu_picture *p)
{
    static const u16 quad[6] = { 0, 1, 2, 0, 2, 3 };
    pal_gpu_vertex  *v = G->vertex[G->side] + PAL_GPU_VERTICES;
    const float      u = (float)p->overWidth / OVER_W, t = (float)p->overHeight / OVER_H;
    const float      off = 0.02f / OVER_W;       /* 5 dots for 4 texels: some lie right between two, and both eyes must take the same */
    u16              color[256];
    int              i, k, all;

    for (i = 0; i < 256; i++) {
        const u8 c[4] = { p->overPalette[i * 3], p->overPalette[i * 3 + 1], p->overPalette[i * 3 + 2], i == 0 ? 0 : 255 };

        color[i] = texel_5551(c);
    }
    all = memcmp(color, G->overColor, sizeof color) != 0 || G->overW != p->overWidth || G->overH != p->overHeight;
    memcpy(G->overColor, color, sizeof color);
    G->overW = p->overWidth;
    G->overH = p->overHeight;
    if (texels_renew((u16 *)G->texture[0].tex.data, OVER_W, OVER_H, p->over, G->shown, p->overWidth, p->overHeight,
                     color, all) != 0)
        n3ds_flush(G->texture[0].tex.data, G->texture[0].tex.size);
    for (i = 0; i < 4; i++) {
        const int right = i == 1 || i == 2, low = i >= 2;

        memset(&v[i], 0, sizeof v[i]);
        v[i].x = right ? 1.0f : -1.0f;
        v[i].y = low ? 1.0f : -1.0f;
        v[i].u = (right ? u : 0.0f) + off;
        v[i].v = (low ? t : 0.0f) + off;
        for (k = 0; k < 4; k++)
            v[i].rgba[k] = 255;
    }
    memcpy(G->index[G->side] + PAL_GPU_INDICES, quad, sizeof quad);
}

/* All that its square wants, sideways like everything on this screen. */
static void set_over(const pal_gpu_picture *p)
{
    static const float   none[3] = { 0.0f, 0.0f, 0.0f };
    static const float   axis[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } };
    static const pal_gpu_draw plain = { .blend = PAL_GPU_CUT, .model = PAL_GPU_PLAIN };

    row(G->uEye, none, 0.0f, 0.0f);
    row(G->uClip[0], axis[1], 1.0f, 0.0f);                /* the panel's rows are our columns */
    row(G->uClip[1], axis[0], -1.0f, 0.0f);
    row(G->uClip[2], axis[2], 1.0f, -0.5f);
    row(G->uClip[3], axis[2], 1.0f, 1.0f);
    row(G->uShift, none, 0.0f, 0.0f);
    C3D_LightEnvBind(NULL);
    stages(p, &plain, 0);
    state(PAL_GPU_CUT);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_TexBind(0, &G->texture[0].tex);
    corners(G->vertex[G->side] + PAL_GPU_VERTICES);
}

static void one_draw(const pal_gpu_picture *p, const pal_gpu_draw *d, const pal_gpu_draw *was)
{
    if (was == NULL || was->lasting != d->lasting)
        corners(d->lasting ? G->lasting : G->vertex[G->side]);
    if (was == NULL || was->lights != d->lights)
        lamps(p, d->lights);
    if (was == NULL || was->model != d->model || !was->light != !d->light || !was->lights != !d->lights)
        stages(p, d, d->lights != 0u);
    if (was == NULL || was->blend != d->blend)
        state(d->blend);
    if (was == NULL || was->texture != d->texture)
        C3D_TexBind(0, &G->texture[d->texture != 0 ? d->texture : PAL_GPU_TEXTURES - 1].tex);
    if (d->light != 0 && (was == NULL || was->light != d->light))
        C3D_TexBind(1, &G->texture[d->light].tex);
    if (was == NULL || was->shift[0] != d->shift[0] || was->shift[1] != d->shift[1])
        C3D_FVUnifSet(GPU_VERTEX_SHADER, G->uShift, d->shift[0], d->shift[1], 0.0f, 0.0f);
    C3D_DrawElements(GPU_TRIANGLES, d->count, C3D_UNSIGNED_SHORT, G->index[G->side] + d->first);
}

static const pal_gpu_draw *next_draw(const pal_gpu_picture *p, const pal_gpu_draw *d)
{
    for (; d < p->draw + p->draws; d++)
        if (!d->lasting || G->lasting != NULL)
            return d;
    return NULL;
}

/* The picture's eye, moved `aside` to the right. The planes of both eyes meet the screen's in the same place, so what
 * lies there is seen alike by both, and nothing is turned. Only clipx knows of it: the rest is as for the middle.
 * A wide picture takes the room of both; that the panel's lines are half as high then is all there is to it.
 * Returns the first draw, which it has made. */
static const pal_gpu_draw *begin_eye(const pal_gpu_picture *p, int eye, float aside, int wide)
{
    const float a = p->near / (p->far - p->near), b = -p->near * p->far / (p->far - p->near);
    const float turn = aside != 0.0f ? aside / p->focus : 0.0f;
    const pal_gpu_draw *first = next_draw(p, p->draw);
    float       across[3];
    int         i;

    for (i = 0; i < 3; i++)
        across[i] = p->right[i] + turn * p->forward[i];
    if (wide)
        C3D_SetViewport(0, 0, H, 2 * W);
    else
        C3D_SetViewport(0, (1 - eye) * W, H, W);           /* it counts from the end of the memory */
    C3D_BindProgram(&G->program);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthMap(true, -1.0f, 0.0f);
    C3D_DepthTest(true, GPU_GEQUAL, p->greenOnly ? GPU_WRITE_GREEN | GPU_WRITE_DEPTH : GPU_WRITE_ALL);
    C3D_LightEnvBind(NULL);
    /* The near plane is -w, the far one 0. The panel lies on its side. */
    row(G->uEye, p->eye, 1.0f, 0.0f);
    row(G->uClip[0], p->up, p->scale[1], 0.0f);
    row(G->uClip[1], across, -p->scale[0], p->scale[0] * aside);
    row(G->uClip[2], p->forward, a, b);
    row(G->uClip[3], p->forward, 1.0f, 0.0f);
    if (first != NULL)
        one_draw(p, first, NULL);         /* with everything that was set here */
    return first;
}

/* Everything after that. It relies on nothing but what the first draw has set, so its commands are right for the other
 * eye as well and are copied for it (as in N2O's port): that costs next to nothing. */
static void rest_of_eye(const pal_gpu_picture *p, const pal_gpu_draw *was, int over)
{
    const pal_gpu_draw *d;

    for (; was != NULL && (d = next_draw(p, was + 1)) != NULL; was = d)
        one_draw(p, d, was);
    if (over) {
        set_over(p);
        C3D_DrawElements(GPU_TRIANGLES, 6, C3D_UNSIGNED_SHORT, G->index[G->side] + PAL_GPU_INDICES);
    }
}

static u32 *written(void)
{
    u32 *at, used;

    GPUCMD_GetBuffer(&at, NULL, &used);
    return at + used;
}

/* Is there room for so many more commands? Too many stop the program without a word. */
static int room(ptrdiff_t words)
{
    u32 size, used;

    GPUCMD_GetBuffer(NULL, &size, &used);
    return used + (u32)words + 4096u < size;                 /* and for what begins an eye */
}

/* On the second core if there is one: everything from the end of the wait to the start of the chip. */
static void draw(void *unused)
{
    const pal_gpu_picture *p = &G->picture;
    const int wide = G->wide;             /* PAL_Gpu_Show has set it, and waits for this before it does again */
    const int eyes = !wide && p->apart > 0.0f && p->focus > 0.0f && n3ds_top_right(2) != NULL ? 2 : 1;
    const int lines = wide ? 2 * W : eyes * W;
    const int over = p->over != NULL && p->overWidth <= OVER_W && p->overHeight <= OVER_H && p->overWidth % 8 == 0 &&
                     p->overHeight % 8 == 0;
    const u32 *from = NULL, *to = NULL;
    C3D_FrameBuf one;
    int        i, n;
    float     ms;
    const double began = PAL_Time_Seconds();
    double       free;

    (void)unused;
    if (!C3D_FrameBegin(0))
        return;
    free = PAL_Time_Seconds();
    G->hand[0] = (float)((began - G->given) * 1000.0);
    G->hand[1] = (float)((free - began) * 1000.0);
    G->ms = ms = C3D_GetDrawingTime();
    if (G->pictures++ > 0u) {
        G->draws += ms;
        G->most = ms > G->most ? ms : G->most;
    }
    if (over)
        make_over(p);
    i = n3ds_top_take();
    G->kind = wide ? N3DS_WIDE : eyes > 1 ? N3DS_DEEP : N3DS_FLAT;
    G->buffer = i;
    one = G->target->frameBuf;
    one.height = (u16)lines;
    C3D_FrameBufClear(&one, C3D_CLEAR_ALL, 0x000000ff, 0);
    C3D_FrameDrawOn(G->target);
    for (n = 0; n < eyes; n++) {
        const float         side = eyes < 2 ? 0.0f : n == 0 ? -1.0f : 1.0f;      /* the left one first */
        const pal_gpu_draw *first;

        if (n == 1 && !room(to - from)) {
            G->kind = N3DS_FLAT;          /* no room for the other eye: this picture is flat */
            break;
        }
        first = begin_eye(p, n, side * p->apart, wide);
        if (n == 0) {
            from = written();
            rest_of_eye(p, first, over);
            to = written();
        } else if (first == NULL) {
            rest_of_eye(p, first, over);
        } else {
            GPUCMD_AddRawCommands(from, (u32)(to - from));
            /* citro3d knows nothing of these. What it takes for the state now is set anew by the next picture's first
             * draw, but for the lights: it writes which of them are on only when that differs from what it knows. */
            set_over(p);
            G->env.flags |= C3DF_LightEnv_LCDirty;
        }
    }
    G->longest = C3D_GetCmdBufUsage() > G->longest ? C3D_GetCmdBufUsage() : G->longest;
    C3D_SyncDisplayTransfer((u32 *)G->target->frameBuf.colorBuf, GX_BUFFER_DIM(H, lines), (u32 *)n3ds_top_buffer(i),
                            GX_BUFFER_DIM(H, lines),
                            GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
                                GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                                GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |
                                GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    n3ds_flush((const void *)__ctru_linear_heap, __ctru_linear_heap_size);
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    n3ds_second();
    G->hand[2] = (float)((PAL_Time_Seconds() - free) * 1000.0);
}

void PAL_Gpu_Wait(void)
{
    int i;

    if (G != NULL && G->showing) {
        jobs_wait();
        G->showing = 0;
        G->side ^= 1;
        for (i = 0; i < 2; i++) {
            atomic_store(&G->nvertex[i], 0);
            atomic_store(&G->nindex[i], 0);
        }
    }
}

/* Is the next picture a wide one? Not at the slider's first twitch: it has to stay for some pictures. */
static void choose_width(const pal_gpu_picture *p)
{
    const int want = p->wide && G->canWide && slider() <= DOWN;

    G->steady = want != G->wide ? G->steady + 1 : 0;
    if (G->steady < STEADY)
        return;
    G->wide = want;
    G->steady = 0;
    PAL_Log(want ? "GPU: 800 dots across" : "GPU: 400 dots across");
}

void PAL_Gpu_Show(const pal_gpu_picture *p)
{
    if (G == NULL || PAL_Video_Away())
        return;
    PAL_Gpu_Wait();
    n3ds_top_turn();                      /* the last picture is finished; HOME; the wait for the right moment */
    if (PAL_QuitRequested())
        return;                           /* the chip may be gone for good (closing() in pal_n3ds.c) */
    old_out();
    count_memory();
    choose_width(p);
    G->picture = *p;
    G->showing = 1;
    G->given = PAL_Time_Seconds();
    jobs_later(draw, NULL);
}

int PAL_Gpu_ReadPixels(uint8_t *rgb, int w, int h)
{
    const u16 *from;
    int        x, y, wide;

    if (G == NULL || w != W || h != H)
        return 0;
    PAL_Gpu_Wait();
    n3ds_gpu_idle();
    from = n3ds_top_newest(&wide);       /* also one that the software has made: a movie's */
    if (from == NULL)
        return 0;
    wide = wide ? 2 : 1;                  /* of a wide one every other column */
    GSPGPU_InvalidateDataCache(from, (u32)wide * W * H * sizeof *from);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++, rgb += 3) {
            const u16 c = from[x * wide * H + H - 1 - y];

            rgb[0] = (u8)((c >> 11) * 255 / 31);
            rgb[1] = (u8)((c >> 5 & 63) * 255 / 63);
            rgb[2] = (u8)((c & 31) * 255 / 31);
        }
    return 1;
}

int PAL_Gpu_Only(void) { return 1; }
