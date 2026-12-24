/*
 * liquid_hostile_test.c - liquid.c with a made-up LIQUID.TXT and textures that will not load.
 *
 * Provenance: original.
 *
 * Includes liquid.c and stands in for the pack and the texture loader. For the sanitizers too:
 * a wrong picture number indexes outside of the entry.
 */
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../liquid.c"

static const char *g_text;
static int         g_reads, g_loads, g_starved;
static resource_result g_result = RESOURCE_OK;
static char        g_loaded[64];
struct { int w, h; } g_size = { 128, 64 };
static uint8_t     g_pixels[256 * 256];
static char        g_handle;

resource_result Resource_LoadFile(const char *name, void **out, size_t *len)
{
    (void)name;
    g_reads++;
    if (g_result != RESOURCE_OK)
        return g_result;
    *len = strlen(g_text);
    *out = PAL_Mem_Alloc(*len + 1);
    memcpy(*out, g_text, *len + 1);
    return RESOURCE_OK;
}
void Resource_Free(void *p) { PAL_Mem_Free(p); }
Tex *Tex_Load(const char *name)
{
    g_loads++;
    snprintf(g_loaded, sizeof g_loaded, "%s", name);
    return g_starved ? NULL : (Tex *)(void *)&g_handle;
}
void Tex_Free(Tex *t) { (void)t; }
tex_result Tex_LastResult(void) { return g_starved == 1 ? TEX_ERR_MEMORY : TEX_ERR_RESOURCE; }
tex_result Tex_GetMips(const Tex *t, TexMip out[TEX_MIP_LEVELS])
{ (void)t; out[0].pixels = g_pixels; out[0].size = sizeof g_pixels; return TEX_OK; }
int Tex_Width(const Tex *t)  { (void)t; return g_size.w; }
int Tex_Height(const Tex *t) { (void)t; return g_size.h; }

static int failures, checks;
#define CHECK(cond, name) \
    do { checks++; if (!(cond)) { failures++; printf("FAIL: %s\n", name); } } while (0)

static void list(const char *text)
{
    Tex_LiquidFlush();
    PAL_Mem_Free(g_liquid);
    g_liquid = NULL;
    g_count = g_read = g_reads = g_loads = 0;
    g_text = text;
}

/* Which picture an entry shows. */
static int picture(const char *name, float seconds)
{
    LiquidImage im;

    Tex_LiquidFlush();
    g_loaded[0] = '\0';
    if (!Tex_LiquidImage(Tex_LiquidFind(name), seconds, &im))
        return -1;
    return atoi(strpbrk(g_loaded, "0123456789"));
}

/* What the chip would show: the picture's number from 1, or -1; its texels are asked for as well. */
static int chip_picture(int entry, float seconds)
{
    static uint8_t out[256 * 256];
    float          scroll[2];
    int            frame = -99, sequence, w, h;

    if (!Tex_LiquidChip(entry, seconds, &frame, scroll, &sequence) ||
        !Tex_LiquidChipImage(entry, frame, &w, &h, out))
        return -1;
    return frame + 1;
}

/* The same through the functions of the chip: a number that is too small or too large is refused, not looked up. */
static void test_chip(const float *times, int count)
{
    static const int most[5] = { 8, 7, 1, LIQUID_FRAMES, LIQUID_GPU_FRAMES };
    float scroll[2];
    int   i, k, ok = 1, w, h, n, sequence;

    for (i = 0; i < count; i++)
        for (k = 0; k < 5; k++) {
            n = chip_picture(k, times[i]);
            ok = ok && n >= 1 && n <= most[k];
        }
    CHECK(ok, "the chip's picture exists, too, at any speed");
    CHECK(chip_picture(0, 0.1f) == 8 && chip_picture(0, 0.34f) == 6, "a negative speed runs backwards from the last");
    CHECK(!Tex_LiquidChipImage(0, -1, &w, &h, NULL) && !Tex_LiquidChipImage(0, 8, &w, &h, NULL) &&
          !Tex_LiquidChipImage(4, 8, &w, &h, NULL) && Tex_LiquidChipImage(0, 7, &w, &h, NULL), "no picture outside");
    fesetround(FE_TOWARDZERO);              /* the FPU as it may be inside a picture */
    ok = chip_picture(0, 0.07f) == 8 && chip_picture(1, 0.0f) == 1;
    fesetround(FE_TONEAREST);
    CHECK(ok, "the nearest one, however the FPU rounds");
    /* what a flush takes includes the size */
    CHECK(Tex_LiquidChip(4, 0.5f, &n, scroll, &sequence) && Tex_LiquidChipImage(4, 0, &w, &h, NULL) && w == 128, "128 wide");
    Tex_LiquidFlush();
    g_starved = 1;
    CHECK(!Tex_LiquidChip(4, 0.5f, &n, scroll, &sequence), "after a flush there is no size to be had without the texture");
    g_starved = 0;
}

int main(void)
{
    static const float times[] = { 0.0f, 0.1f, 0.35f, 1.0f, 77.7f, 5000.0f, 999999.0f, 1e30f, -4.0f, NAN };
    static char  many[8192];
    LiquidImage  im;
    unsigned     i;
    int          k, ok, n;

    for (k = 0; k < (int)sizeof g_pixels; k++) g_pixels[k] = (uint8_t)(k * 7);

    list("back%d 8 -10 0 0 0\nfast%d 7 999999999 0 0 0\nnone%d -5 0 0 0 0\nhuge%d 99999 10 0 0 0\n"
         "flat 999999 -999999 99999999 -99999999 0\n");
    CHECK(Tex_LiquidFind("back1") == 0 && Tex_LiquidFind("flat") == 4, "the list is read");
    for (i = 0, ok = 1; i < sizeof times / sizeof times[0]; i++) {
        n = picture("back1", times[i]);  ok = ok && n >= 1 && n <= 8;
        n = picture("fast1", times[i]);  ok = ok && n >= 1 && n <= 7;
        n = picture("none1", times[i]);  ok = ok && n == 1;
        n = picture("huge1", times[i]);  ok = ok && n >= 1 && n <= LIQUID_FRAMES;
        ok = ok && Tex_LiquidImage(4, times[i], &im) && im.pixels != NULL;
    }
    CHECK(ok, "any speed, amplitude and time give a picture that exists");
    test_chip(times, (int)(sizeof times / sizeof times[0]));
    CHECK(picture("back1", 0.35f) == 6, "a negative speed runs backwards (3 steps back from 1)");

    list("elec0%d 8 10 0 0 0\n");
    CHECK(picture("Elec01", 0.35f) == 4 && picture("Elec01", 0.39f) == 4 &&
          picture("Elec01", 0.41f) == 5, "a picture changes when its time is up, not half way");

    list("a 1 1 0 0 1\nb 1 1 0 0 7\nc 1 1 0 0 9\nd 1 1 0 0 -1\ne 1 1 0 0 5\nf 1 1 0 0 0\n");
    CHECK(Tex_LiquidFaceFlags("A", 2u) == (2u | 0x40008u | 0x02000000u), "damage class 1");
    CHECK(Tex_LiquidFaceFlags("b", 0u) == (0x40008u | 0x0e000000u), "7");
    CHECK(Tex_LiquidFaceFlags("c", 0x04000000u) == (0x40008u | 0x04000000u) &&
          Tex_LiquidFaceFlags("d", 0u) == 0x40008u, "an unknown class leaves the face's own");
    CHECK(Tex_LiquidFaceFlags("e", 0x04000000u) == (0x40008u | 0x0a000000u), "5 replaces the middle bit");
    CHECK(Tex_LiquidFaceFlags("f", 0x04000000u) == (0x40008u | 0x04000000u), "0 keeps it");
    CHECK(Tex_LiquidFaceFlags("g", 5u) == 5u, "other textures are left alone");

    for (k = n = 0; k < 200; k++) n += snprintf(many + n, sizeof many - (size_t)n, "tex%d_ 1 1 0 0 1\n", k);
    list(many);
    CHECK(Tex_LiquidFind("tex199_") == 199, "200 entries");

    list("mud 4 15 0 0 0\n");
    g_starved = 1;                          /* no memory, then some */
    CHECK(!Tex_LiquidImage(Tex_LiquidFind("mud"), 0.0f, &im), "no memory, no picture");
    g_starved = 0;
    CHECK(Tex_LiquidImage(0, 0.0f, &im), "but it is tried again");
    Tex_LiquidFlush();
    g_starved = 2;                          /* no such texture */
    n = g_loads;
    for (k = 0; k < 5; k++) (void)Tex_LiquidImage(0, 0.0f, &im);
    CHECK(g_loads == n + 1, "a texture that does not exist is not");
    g_starved = 0;

    list("");
    g_result = RESOURCE_ERR_NOTFOUND;
    for (k = 0; k < 100; k++) (void)Tex_LiquidFind("mud");
    CHECK(g_reads == 1, "a missing list is looked for once");
    list("mud 4 15 0 0 0\n");
    g_result = RESOURCE_ERR_NOTMOUNTED;
    (void)Tex_LiquidFind("mud");
    g_result = RESOURCE_OK;
    CHECK(Tex_LiquidFind("mud") == 0, "but again once a pack is mounted");
    list("");
    printf("liquid_hostile_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
