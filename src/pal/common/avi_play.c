/*
 * avi_play.c — see avi_play.h.
 *
 * Provenance: original.
 *
 * The clock is the machine's own, held to the sound: what has been heard is the truth, but
 * is known only in steps of a device buffer. A gap of more than half a second between two
 * looks at the clock is not a slow machine but one that was asleep (HOME menu, a stopped
 * process), and does not count.
 */
#include "avi_play.h"

#include <string.h>

#include "../pal.h"
#include "avi.h"
#include "moflex.h"

#define SLEEP_GAP   0.5         /* seconds */
#define SYNC_JUMP   0.12        /* further off than this: take the sound's time at once */
#define SYNC_EASE   0.1
#define STUCK       0.7
#define TAIL        0.25        /* sound that may outlast the pictures; see PAL_AVI_Frame */
#define LATE_MAX    8           /* pictures passed over in one call; then sound and keys */
#define HOPS        8           /* chunk headers per call when refilling the sound */
#define HOPS_START  65536

static struct {
    int       open, started, sound, ended;
    AviMovie  m;                /* of a .moflex only its sizes and `soundEnd` */
    Moflex   *own;              /* it, in front of mem's rest; NULL = an .avi */
    void     *mem;
    uint8_t  *rgb;              /* PAL_AVI_DecodeFrame only */
    int       index;            /* picture held, -1 = none */
    double    t, last;
    uint32_t  sent, missed;     /* sound samples handed over; left out after a drought */
    uint32_t  heard;
    double    still;            /* seconds since `heard` last changed */
    int16_t   slice[AVI_SOUND_SLICE];
} P;

pal_result PAL_AVI_Init(void)     { return PAL_OK; }
void       PAL_AVI_Shutdown(void) { PAL_AVI_Close(); }

void PAL_AVI_Close(void)
{
    if (P.sound)
        g_aviBackend.soundStop();
    if (P.open)
        g_aviBackend.close();
    PAL_Mem_Free(P.mem);
    PAL_Mem_Free(P.rgb);
    memset(&P, 0, sizeof P);
}

/* The kind of movie the machine has of its own. */
const char *PAL_AVI_Native(void) { return g_aviBackend.native; }

static int is_native(const char *path)
{
    const char *end = strrchr(path, '.');

    return end != NULL && strcmp(end, ".moflex") == 0;
}

static int next_picture(int show)
{
    return P.own != NULL ? Moflex_NextFrame(P.own) : Avi_NextFrame(&P.m, show);
}

static size_t next_sound(void *dst, size_t n, int hops)
{
    size_t got;

    if (P.own == NULL)
        return Avi_ReadSound(&P.m, dst, n, hops);
    got = Moflex_ReadSound(P.own, dst, n, hops);
    P.m.soundEnd = P.own->soundEnd;
    return got;
}

void PAL_AVI_Show(void)
{
    if (P.own != NULL && P.own->plane[0] != NULL && g_aviBackend.show != NULL)
        g_aviBackend.show(P.own->plane, P.m.width, P.m.height);
}

pal_result PAL_AVI_Open(const char *path)
{
    uint32_t size = 0;

    PAL_AVI_Close();
    if (path == NULL || !g_aviBackend.open(path, &size))
        return PAL_NOTFOUND;
    P.open = 1;
    P.index = -1;
    if (is_native(path)) {
        static Moflex head;

        if (!Moflex_Open(&head, g_aviBackend.read, NULL, size) || (P.mem = PAL_Mem_Alloc(sizeof head + 16u + Moflex_BufferSize(&head))) == NULL) {
            PAL_AVI_Close();
            return PAL_ERROR;
        }
        P.own = (Moflex *)P.mem;
        *P.own = head;
        P.m.width = head.width;
        P.m.height = head.height;
        P.m.fps = head.fps;
        P.m.soundRate = head.soundRate;
        P.m.soundEnd = head.soundEnd;
        P.m.cram = 1;                   /* each picture builds on the one before */
        if (!Moflex_SetBuffer(P.own, (uint8_t *)P.mem + ((sizeof head + 15u) & ~(size_t)15u))) {
            PAL_AVI_Close();
            return PAL_ERROR;
        }
        return PAL_OK;
    }
    if (!Avi_Open(&P.m, g_aviBackend.read, NULL, size) ||
        (P.mem = PAL_Mem_Alloc(Avi_BufferSize(&P.m))) == NULL) {
        PAL_AVI_Close();
        return PAL_ERROR;
    }
    Avi_SetBuffer(&P.m, P.mem);
    return PAL_OK;
}

pal_result PAL_AVI_Info(pal_avi_info *out)
{
    if (!P.open || out == NULL)
        return PAL_NOTREADY;
    out->width = P.m.width;
    out->height = P.m.height;
    out->frames = P.m.frames;
    out->fps = P.m.fps;
    out->sound = P.m.soundRate != 0;
    return PAL_OK;
}

/* On without sound; the clock runs by itself. */
static void sound_off(const char *why)
{
    PAL_Log(why);
    P.sound = 0;
    g_aviBackend.soundStop();
}

static void refill(int hops)
{
    size_t room, n;

    while (P.sound && !P.m.soundEnd && (room = g_aviBackend.soundRoom()) > 0) {
        n = next_sound(P.slice, room < AVI_SOUND_SLICE ? room : AVI_SOUND_SLICE, hops);
        if (n == 0)
            return;
        if (!g_aviBackend.soundPut(P.slice, n)) {
            sound_off("AVI: the sound output takes nothing any more");
            return;
        }
        P.sent += (uint32_t)n;
    }
}

pal_result PAL_AVI_Start(int silent)
{
    if (!P.open)
        return PAL_NOTREADY;
    P.sound = !silent && P.m.soundRate != 0 && g_aviBackend.soundOpen(P.m.soundRate, P.own != NULL);
    refill(HOPS_START);
    P.t = 0.0;
    P.last = PAL_Time_Seconds();
    if (P.sound)
        g_aviBackend.soundPlay();       /* only now: reading ahead took time */
    P.started = 1;
    return PAL_OK;
}

double PAL_AVI_Time(void)
{
    double now, gap;

    if (!P.started)
        return 0.0;
    now = PAL_Time_Seconds();
    gap = now - P.last;
    P.last = now;
    if (gap > 0.0 && gap < SLEEP_GAP)
        P.t += gap;
    if (P.sound) {
        const double   rate = (double)P.m.soundRate;
        const uint32_t heard = g_aviBackend.soundHeard();

        P.still = heard != P.heard ? 0.0 : P.still + (gap < SLEEP_GAP ? gap : 0.0);
        P.heard = heard;
        if (P.still > STUCK) {          /* the output has died: on without it */
            sound_off("AVI: the sound output has stopped");
            return P.t;
        }
        if (heard < P.sent) {
            const double off = ((double)heard + (double)P.missed) / rate - P.t;
            P.t += off > SYNC_JUMP || off < -SYNC_JUMP ? off : off * SYNC_EASE;
        } else if (!P.m.soundEnd) {     /* run dry: go on where the picture is by now */
            const double lag = P.t * rate - (double)P.sent - (double)P.missed;
            if (lag > rate * SYNC_JUMP)
                P.missed += (uint32_t)next_sound(NULL, (size_t)lag, HOPS);
        }
        refill(HOPS);
    }
    return P.t;
}

/* When the pictures are over and the sound is not, as in CUTSCN2.AVI (80 ms), the last one
 * stays for up to TAIL. PORT DECISION: retail stops both with the pictures (0x414b60). */
int PAL_AVI_Frame(double seconds, pal_avi_frame *out)
{
    const int before = P.index;
    int       want, passed;

    if (!P.open)
        return PAL_NOTAVAILABLE;
    want = seconds > 0.0 ? (int)(seconds * P.m.fps + 1e-6) : 0;
    if (want <= P.index)
        return PAL_AVI_SAME;
    for (passed = 0; !P.ended && P.index < want; passed++) {
        const int late = P.index + 1 < want;

        if (passed == LATE_MAX) {
            if (!P.m.cram)
                return PAL_AVI_SAME;    /* nothing to show yet, but the sound needs a turn */
            break;
        }
        if (!next_picture(!late))
            P.ended = 1;
        else
            P.index++;
    }
    if (P.index == before)
        return P.sound && (!P.m.soundEnd || P.heard < P.sent) &&
               seconds < (P.index + 1) / P.m.fps + TAIL ? PAL_AVI_SAME : 0;
    if (P.ended && P.own == NULL)
        Avi_ShowPassed(&P.m);           /* the last picture came late, but it comes */
    if (out != NULL) {
        out->pixels = P.m.pixels;
        out->stride = P.m.stride;
        out->palette = P.m.palette;
        out->index = P.index;
        if (P.own != NULL) {
            out->pixels = NULL;
            out->palette = NULL;
        }
    }
    return PAL_AVI_NEW;
}

int PAL_AVI_DecodeFrame(const uint8_t **rgb, int *w, int *h)
{
    pal_avi_frame f;
    uint8_t      *d;
    int           x, y, r;

    if (!P.open || P.own != NULL)
        return PAL_NOTAVAILABLE;
    r = PAL_AVI_Frame((P.index + 1.5) / P.m.fps, &f);
    if (r != PAL_AVI_NEW)
        return 0;
    if (P.rgb == NULL &&
        (P.rgb = (uint8_t *)PAL_Mem_Alloc((size_t)P.m.width * (size_t)P.m.height * 3u)) == NULL)
        return 0;
    for (y = 0, d = P.rgb; y < P.m.height; y++)
        for (x = 0; x < P.m.width; x++, d += 3)
            memcpy(d, f.palette + 3u * f.pixels[y * f.stride + x], 3);
    if (rgb != NULL) *rgb = P.rgb;
    if (w != NULL)   *w = P.m.width;
    if (h != NULL)   *h = P.m.height;
    return 1;
}
