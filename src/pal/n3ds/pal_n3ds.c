/*
 * pal_n3ds.c — Nintendo 3DS (libctru) backend of pal.h: core, memory, time, video,
 * input, files, and the absent subsystems (CD, DirectPlay, AVI). Sound and music
 * live in pal_n3ds_audio.c.
 *
 * Provenance: original code for this port; no retail counterpart.
 *
 * DECISIONS (PROJECT-SPEC §4.1)
 *   Resolution  The engine draws its native 320x200 INDEX8 frame; the present scales
 *               it to the full 400x240 top screen (x1.25, x1.2, nearest). That is
 *               within 4% of uniform, fills the screen, and keeps every pinned HUD
 *               coordinate valid.
 *   Colour      Palette lookup to RGB565 at present time, so palette effects cost
 *               nothing in the renderer.
 *   CD audio    Dropped: the console has no drive. Music is the MIDI path only.
 *   Cutscenes   No AVI decoder: PAL_AVI_* report PAL_NOTAVAILABLE.
 *   Networking  No transport: single-player only (UDP calls fail cleanly).
 *   Assets      Read from sdmc:/3ds/tnp/ (user-supplied; nothing is bundled).
 */
#include <3ds.h>
#include <dirent.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../pal.h"

#define N3DS_ROOT "sdmc:/3ds/tnp/"
#define TOP_W 400
#define TOP_H 240

/* ---- core --------------------------------------------------------------- */

static FILE        *g_log;
static u64          g_tick0;
static PrintConsole g_bottom;

pal_result PAL_Init(void)
{
    static int up;
    bool       isNew = false;

    if (up)
        return PAL_OK;
    up = 1;
    g_tick0 = svcGetSystemTick();
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/tnp", 0777);
    g_log = fopen(N3DS_ROOT "tnp.log", "w");
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    consoleInit(GFX_BOTTOM, &g_bottom);
    APT_CheckNew3DS(&isNew);
    if (isNew)
        osSetSpeedupEnable(true);        /* 804 MHz + L2 where the hardware has it */
    printf("Take No Prisoners\n%s 3DS\n", isNew ? "New" : "Old");
    return PAL_OK;
}

void PAL_Shutdown(void)
{
    if (g_log != NULL)
        fclose(g_log);
    g_log = NULL;
    gfxExit();
}

void PAL_Log(const char *msg)
{
    if (msg == NULL)
        return;
    if (g_log != NULL) {
        fputs(msg, g_log);
        fputc('\n', g_log);
        fflush(g_log);                   /* a crash must not lose the last line */
    }
    svcOutputDebugString(msg, (s32)strlen(msg));
}

void PAL_FatalError(const char *msg)
{
    PAL_Log(msg);
    printf("\nFATAL: %s\nPress START to exit.\n", msg != NULL ? msg : "?");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gspWaitForVBlank();
    }
    PAL_Shutdown();
    exit(1);
}

void *PAL_Mem_Alloc(size_t n)           { return calloc(1, n); }   /* contract: zeroed */
void *PAL_Mem_Realloc(void *p, size_t n) { return realloc(p, n); }
void  PAL_Mem_Free(void *p)             { free(p); }

double PAL_Time_Seconds(void)
{
    return (double)(svcGetSystemTick() - g_tick0) / (double)SYSCLOCK_ARM11;
}
int  PAL_Time_Milliseconds(void)        { return (int)(PAL_Time_Seconds() * 1000.0); }
void PAL_Time_Sleep(unsigned int ms)    { svcSleepThread((s64)ms * 1000000LL); }
void PAL_Srand(unsigned int seed)       { srand(seed); }
int  PAL_Rand(void)                     { return rand() & 0x7fff; }

/* VFP11 has no x87 precision/rounding split: single-precision arithmetic already
 * matches the 24-bit half of the original's render bracket. */
void PAL_FpuBeginRender(void) { }
void PAL_FpuEndRender(void)   { }

/* ---- video -------------------------------------------------------------- */

static struct {
    uint8_t *fb;
    int      w, h, gate;
    u16      pal[256];
    uint16_t srcx[TOP_W];               /* column map, rebuilt per source size */
    int      mapw;
} vid = { NULL, 0, 0, 1, {0}, {0}, 0 };

pal_result PAL_Video_Init(int width, int height, int fullscreen)
{
    (void)fullscreen;
    if (width <= 0 || height <= 0 || PAL_Init() != PAL_OK)
        return PAL_ERROR;
    free(vid.fb);
    vid.fb = (uint8_t *)calloc((size_t)width, (size_t)height);
    if (vid.fb == NULL)
        return PAL_ERROR;
    vid.w = width;
    vid.h = height;
    return PAL_OK;
}

void PAL_Video_Shutdown(void) { free(vid.fb); vid.fb = NULL; }
void PAL_Video_Show(int visible) { (void)visible; }

int PAL_Video_ListModes(pal_mode *out, int max)
{
    if (out == NULL || max < 1)
        return 0;
    out[0].width = 320; out[0].height = 200; out[0].bpp = 8;
    return 1;
}
pal_result PAL_Video_SetMode(int i) { return i == 0 ? PAL_OK : PAL_ERROR; }

pal_result PAL_Video_GetFramebuffer(uint8_t **pixels, int *stride, int *height)
{
    if (vid.fb == NULL)
        return PAL_NOTREADY;
    if (pixels != NULL) *pixels = vid.fb;
    if (stride != NULL) *stride = vid.w;
    if (height != NULL) *height = vid.h;
    return PAL_OK;
}

pal_result PAL_Video_SetPalette(const uint8_t *rgb)
{
    int i;
    if (rgb == NULL)
        return PAL_ERROR;
    for (i = 0; i < 256; i++, rgb += 3)
        vid.pal[i] = (u16)(((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3));
    return PAL_OK;
}

/* The LCD is mounted sideways: framebuffer columns are screen rows, bottom first. */
static void present(const uint8_t *src, int sw, int sh)
{
    u16 *dst = (u16 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    int  x, y;

    if (dst == NULL || src == NULL)
        return;
    if (vid.mapw != sw) {
        for (x = 0; x < TOP_W; x++)
            vid.srcx[x] = (uint16_t)(x * sw / TOP_W);
        vid.mapw = sw;
    }
    for (x = 0; x < TOP_W; x++) {
        const uint8_t *col = src + vid.srcx[x];
        u16           *out = dst + x * TOP_H;
        unsigned       fy = 0, step = ((unsigned)sh << 16) / TOP_H;
        for (y = TOP_H - 1; y >= 0; y--, fy += step)
            out[y] = vid.pal[col[(fy >> 16) * (unsigned)sw]];
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
}

void PAL_Video_Update(void)
{
    present(vid.fb, vid.w, vid.h);
    if (!aptMainLoop()) {                /* HOME > close: leave through the shell */
        PAL_Log("APT: exit requested");
        exit(0);
    }
}

pal_result PAL_Video_ReadPixels(uint8_t *dst, int dstStride)
{
    int y;
    if (vid.fb == NULL || dst == NULL || dstStride < vid.w)
        return PAL_ERROR;
    for (y = 0; y < vid.h; y++)
        memcpy(dst + (size_t)y * (size_t)dstStride, vid.fb + (size_t)y * (size_t)vid.w,
               (size_t)vid.w);
    return PAL_OK;
}

void PAL_Present_SetBlitGate(int gate)   { vid.gate = gate ? 1 : 0; }
int  PAL_Present_GetBlitGate(void)       { return vid.gate; }
int  PAL_Video_SupportsOverlayBlits(void) { return 0; }

pal_result PAL_Video_PresentSubRect(const uint8_t *src, int srcW, int srcH,
                                    int x, int y, uint8_t bg)
{
    int r;
    if (vid.fb == NULL || src == NULL || srcW <= 0 || srcH <= 0 || x < 0 || y < 0 ||
        x + srcW > vid.w || y + srcH > vid.h)
        return PAL_ERROR;
    memset(vid.fb, bg, (size_t)vid.w * (size_t)vid.h);
    for (r = 0; r < srcH; r++)
        memcpy(vid.fb + (size_t)(y + r) * (size_t)vid.w + x, src + (size_t)r * (size_t)srcW,
               (size_t)srcW);
    PAL_Video_Update();
    return PAL_OK;
}

/* ---- input -------------------------------------------------------------- *
 *   Circle Pad / D-Pad  move + strafe     L / R      turn
 *   A attack   B jump   Y use   X run     START menu (Esc)   SELECT accept (Enter)
 *   Touch       drag on the bottom screen = mouse look
 * In menus the D-Pad doubles as the arrow keys and A as Enter.
 */
static pal_key_fn   g_keyfn;
static pal_char_fn  g_charfn;
static pal_mouse_fn g_mousefn;
static uint8_t      g_down[PAL_KEY_MAX];

pal_result PAL_Input_Init(void)     { return PAL_Init(); }
void PAL_Input_Shutdown(void)       { g_keyfn = NULL; g_charfn = NULL; g_mousefn = NULL; }
void PAL_Input_SetKeyHandler(pal_key_fn fn)     { g_keyfn = fn; }
void PAL_Input_SetCharHandler(pal_char_fn fn)   { g_charfn = fn; }
void PAL_Input_SetMouseHandler(pal_mouse_fn fn) { g_mousefn = fn; }
void PAL_Input_SetGrab(int on)      { (void)on; }

void PAL_Input_Pump(void)
{
    static const struct { u32 pad; pal_key key; } map[] = {
        { KEY_DUP | KEY_CPAD_UP, PAL_KEY_UP }, { KEY_DDOWN | KEY_CPAD_DOWN, PAL_KEY_DOWN },
        { KEY_L, PAL_KEY_LEFT }, { KEY_R, PAL_KEY_RIGHT },
        { KEY_DLEFT | KEY_CPAD_LEFT, PAL_KEY_A }, { KEY_DRIGHT | KEY_CPAD_RIGHT, PAL_KEY_D },
        { KEY_A | KEY_ZR, PAL_KEY_LCTRL }, { KEY_B, PAL_KEY_SPACE }, { KEY_Y, PAL_KEY_E },
        { KEY_X | KEY_ZL, PAL_KEY_LSHIFT }, { KEY_START, PAL_KEY_ESCAPE },
        { KEY_SELECT, PAL_KEY_ENTER },
    };
    static touchPosition last;
    static int           touching;
    touchPosition        t;
    u32                  held;
    size_t               i;

    hidScanInput();
    held = hidKeysHeld();
    for (i = 0; i < sizeof map / sizeof map[0]; i++) {
        uint8_t now = (held & map[i].pad) != 0;
        if (now != g_down[map[i].key]) {
            g_down[map[i].key] = now;
            if (g_keyfn != NULL)
                g_keyfn(map[i].key, now);
        }
    }
    if (held & KEY_TOUCH) {
        hidTouchRead(&t);
        if (touching && g_mousefn != NULL && (t.px != last.px || t.py != last.py))
            g_mousefn((int)t.px - (int)last.px, (int)t.py - (int)last.py, 0);
        last = t;
        touching = 1;
    } else {
        touching = 0;
    }
}

/* Menus read the "gamepad": feed them the pad directly, whatever the key map is. */
int PAL_Input_Gamepad(int index, float axes[6], unsigned int *buttons)
{
    circlePosition c;
    u32            held;

    if (index != 0 || axes == NULL)
        return 0;
    memset(axes, 0, 6 * sizeof axes[0]);
    hidCircleRead(&c);
    held = hidKeysHeld();
    axes[0] = (float)c.dx / 156.0f;
    axes[1] = (float)-c.dy / 156.0f;
    if (held & KEY_DLEFT)  axes[0] = -1.0f;
    if (held & KEY_DRIGHT) axes[0] = 1.0f;
    if (held & KEY_DUP)    axes[1] = -1.0f;
    if (held & KEY_DDOWN)  axes[1] = 1.0f;
    if (buttons != NULL)
        *buttons = ((held & KEY_A) ? 1u : 0u) | ((held & KEY_B) ? 2u : 0u);
    return 1;
}

/* ---- files -------------------------------------------------------------- */

#define MAX_FILES 16
static FILE *g_files[MAX_FILES];

/* Relative paths live under N3DS_ROOT; DOS separators are accepted. */
static void fix_path(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    const char *p = in;

    if (strchr(in, ':') == NULL && in[0] != '/')
        for (p = N3DS_ROOT; *p != '\0' && n + 1 < cap; p++) out[n++] = *p;
    for (p = in; *p != '\0' && n + 1 < cap; p++)
        out[n++] = (*p == '\\') ? '/' : *p;
    out[n] = '\0';
}

pal_result PAL_FS_OpenMode(const char *path, pal_file *out, size_t *outSize, int mode)
{
    char full[256];
    int  i;

    if (path == NULL || out == NULL)
        return PAL_ERROR;
    *out = PAL_FILE_NONE;
    fix_path(path, full, sizeof full);
    for (i = 0; i < MAX_FILES && g_files[i] != NULL; i++) ;
    if (i == MAX_FILES)
        return PAL_ERROR;
    g_files[i] = fopen(full, mode == PAL_FS_WRITE ? "wb" : "rb");
    if (g_files[i] == NULL)
        return PAL_NOTFOUND;
    /* SD latency dominates small reads (the VPK index is 64-byte records). */
    setvbuf(g_files[i], NULL, _IOFBF, 32 * 1024);
    if (outSize != NULL) {
        fseek(g_files[i], 0, SEEK_END);
        *outSize = (size_t)ftell(g_files[i]);
        rewind(g_files[i]);
    }
    *out = i;
    return PAL_OK;
}
pal_result PAL_FS_Open(const char *path, pal_file *out, size_t *outSize)
{ return PAL_FS_OpenMode(path, out, outSize, PAL_FS_READ); }

static FILE *file_of(pal_file f) { return (f >= 0 && f < MAX_FILES) ? g_files[f] : NULL; }
void PAL_FS_Close(pal_file f)
{ if (file_of(f) != NULL) { fclose(g_files[f]); g_files[f] = NULL; } }
pal_result PAL_FS_Seek(pal_file f, long off)
{ return file_of(f) != NULL && fseek(g_files[f], off, SEEK_SET) == 0 ? PAL_OK : PAL_ERROR; }
size_t PAL_FS_Read(pal_file f, void *dst, size_t n)
{ return file_of(f) != NULL ? fread(dst, 1, n, g_files[f]) : 0; }
size_t PAL_FS_Write(pal_file f, const void *src, size_t n)
{ return file_of(f) != NULL ? fwrite(src, 1, n, g_files[f]) : 0; }

pal_result PAL_FS_LoadFile(const char *path, void **out, size_t *outSize)
{
    pal_file   f;
    size_t     n = 0;
    char      *buf;
    pal_result r = PAL_FS_Open(path, &f, &n);

    if (out != NULL) *out = NULL;
    if (r != PAL_OK)
        return r;
    buf = (char *)malloc(n + 1);
    if (buf == NULL || PAL_FS_Read(f, buf, n) != n) {
        free(buf);
        PAL_FS_Close(f);
        return PAL_ERROR;
    }
    buf[n] = '\0';
    PAL_FS_Close(f);
    if (out != NULL) *out = buf; else free(buf);
    if (outSize != NULL) *outSize = n;
    return PAL_OK;
}
void PAL_FS_FreeFile(void *p) { free(p); }
int  PAL_FS_Exists(const char *path)
{
    char full[256]; struct stat st;
    if (path == NULL) return 0;
    fix_path(path, full, sizeof full);
    return stat(full, &st) == 0;
}

static struct { DIR *d; char prefix[64]; } g_find[4];
int PAL_FS_FindNext(pal_find h, char *outName, size_t cap)
{
    struct dirent *e;
    if (h < 0 || h >= 4 || g_find[h].d == NULL || outName == NULL || cap == 0)
        return 0;
    while ((e = readdir(g_find[h].d)) != NULL)
        if (strncasecmp(e->d_name, g_find[h].prefix, strlen(g_find[h].prefix)) == 0) {
            strncpy(outName, e->d_name, cap - 1);
            outName[cap - 1] = '\0';
            return 1;
        }
    return 0;
}
void PAL_FS_FindClose(pal_find h)
{ if (h >= 0 && h < 4 && g_find[h].d != NULL) { closedir(g_find[h].d); g_find[h].d = NULL; } }
pal_find PAL_FS_FindFirst(const char *pattern, char *outName, size_t cap)
{
    char  full[256], *slash, *star;
    int   h;

    if (pattern == NULL)
        return PAL_FIND_NONE;
    fix_path(pattern, full, sizeof full);
    for (h = 0; h < 4 && g_find[h].d != NULL; h++) ;
    if (h == 4 || (slash = strrchr(full, '/')) == NULL)
        return PAL_FIND_NONE;
    strncpy(g_find[h].prefix, slash + 1, sizeof g_find[h].prefix - 1);
    g_find[h].prefix[sizeof g_find[h].prefix - 1] = '\0';
    if ((star = strchr(g_find[h].prefix, '*')) != NULL) *star = '\0';
    *slash = '\0';
    g_find[h].d = opendir(full);
    if (g_find[h].d == NULL)
        return PAL_FIND_NONE;
    if (!PAL_FS_FindNext(h, outName, cap)) {
        PAL_FS_FindClose(h);
        return PAL_FIND_NONE;
    }
    return h;
}

/* ---- absent hardware ---------------------------------------------------- */

pal_result PAL_CD_Init(void)  { return PAL_NOTAVAILABLE; }
void PAL_CD_Shutdown(void)    { }
int  PAL_CD_TrackCount(void)  { return 0; }
pal_result PAL_CD_Play(int t) { (void)t; return PAL_NOTAVAILABLE; }
void PAL_CD_Stop(void)        { }
void PAL_CD_Pause(int on)     { (void)on; }
void PAL_CD_Next(void)        { }
void PAL_CD_SetVolume(float s) { (void)s; }
int  PAL_CD_IsPlaying(void)   { return 0; }

pal_result PAL_Net_Init(int port) { (void)port; return PAL_NOTAVAILABLE; }
void PAL_Net_Shutdown(void)       { }
const pal_transport_t *PAL_Net_Transport(void) { return NULL; }
pal_result PAL_UDP_Open(pal_udp_socket *s) { if (s) { s->fd = -1; s->bound = 0; } return PAL_NOTAVAILABLE; }
pal_result PAL_UDP_Bind(pal_udp_socket *s, int p, int *o) { (void)s; (void)p; (void)o; return PAL_NOTAVAILABLE; }
void PAL_UDP_Close(pal_udp_socket *s) { (void)s; }
int PAL_UDP_Send(pal_udp_socket *s, const void *d, int n, const pal_udp_addr *a) { (void)s; (void)d; (void)n; (void)a; return -1; }
int PAL_UDP_Recv(pal_udp_socket *s, void *d, int n, pal_udp_addr *a) { (void)s; (void)d; (void)n; (void)a; return -1; }
pal_result PAL_UDP_SetAddr(pal_udp_addr *a, const char *h, int p) { (void)a; (void)h; (void)p; return PAL_NOTAVAILABLE; }
int PAL_UDP_AddrPort(const pal_udp_addr *a) { (void)a; return 0; }
int PAL_UDP_AddrEqual(const pal_udp_addr *a, const pal_udp_addr *b) { return memcmp(a, b, sizeof *a) == 0; }

pal_result PAL_AVI_Init(void)  { return PAL_NOTAVAILABLE; }
void PAL_AVI_Shutdown(void)    { }
pal_result PAL_AVI_Open(const char *p) { (void)p; return PAL_NOTAVAILABLE; }
int  PAL_AVI_DecodeFrame(const uint8_t **rgb, int *w, int *h) { (void)rgb; (void)w; (void)h; return 0; }
void PAL_AVI_Close(void)       { }
