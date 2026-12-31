/*
 * pal_n3ds_avi.c — movies on the 3DS: SD card access and sound output for
 * common/avi_play.c, which implements PAL_AVI_*.
 *
 * Provenance: original; no retail counterpart.
 *
 * The card is read with plain read calls, one per picture plus one per 4 KiB of sound, into
 * memory that is given up when the movie closes. The sound has a DSP channel of its own
 * beside the mixer's channel 0; the service belongs to pal_n3ds_audio.c.
 *
 * The console has a kind of movie of its own, .moflex (tools/moflex/make.py makes them of the game's). Its pictures come apart
 * in brightness and colours, which the console's converter (Y2R) turns into pixels while the processor does something else;
 * then they are turned by a quarter, as the screen is built.
 */
#include <3ds.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../common/avi_play.h"
#include "../pal.h"
#include "pal_n3ds_audio.h"
#include "pal_n3ds_gpu.h"

#define CHANNEL 1
#define BUFFERS 5                       /* about 0.9 s at 22050 Hz */

static int g_fd = -1;

static int movie_open(const char *path, uint32_t *size)
{
    char  full[256];
    off_t n;

    /* which paths are relative: as fix_path in pal_n3ds.c */
    if (snprintf(full, sizeof full, "%s%s", strchr(path, ':') != NULL || path[0] == '/' ? ""
                 : "sdmc:/3ds/tnp/", path) >= (int)sizeof full)
        return 0;
    g_fd = open(full, O_RDONLY);
    if (g_fd < 0)
        return 0;
    n = lseek(g_fd, 0, SEEK_END);
    if (n < 0) {
        close(g_fd);
        g_fd = -1;
        return 0;
    }
    *size = (uint32_t)n;
    return 1;
}
static size_t movie_read(void *user, uint32_t offset, void *dst, size_t n)
{
    size_t done = 0;

    (void)user;
    if (lseek(g_fd, (off_t)offset, SEEK_SET) < 0)
        return 0;
    while (done < n) {
        const ssize_t got = read(g_fd, (uint8_t *)dst + done, n - done);
        if (got <= 0)
            break;
        done += (size_t)got;
    }
    return done;
}
static void show_end(void);
static void movie_close(void)
{
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
    show_end();
}

static struct {
    int8_t     *pcm;                    /* BUFFERS slices in linear memory, two bytes a sample */
    int         wide;                   /* those are 16 bit */
    ndspWaveBuf wb[BUFFERS];
    uint32_t    done;                   /* samples in buffers that are through */
    int         next;                   /* buffer to fill */
} S;

/* A buffer is counted once, when its turn to be filled again comes. */
static void reclaim(ndspWaveBuf *b)
{
    if (b->status == NDSP_WBUF_DONE) {
        S.done += b->nsamples;
        b->status = NDSP_WBUF_FREE;
    }
}
static int sound_open(int rate, int wide)
{
    float mix[12] = { 1.0f, 1.0f };
    int   i;

    if (!N3dsAudio_MovieHold())
        return 0;
    memset(&S, 0, sizeof S);
    S.pcm = (int8_t *)linearAlloc(BUFFERS * AVI_SOUND_SLICE * 2u);
    S.wide = wide;
    if (S.pcm == NULL) {
        N3dsAudio_MovieRelease();
        return 0;
    }
    for (i = 0; i < BUFFERS; i++) {
        S.wb[i].data_vaddr = S.pcm + i * AVI_SOUND_SLICE * 2;
        S.wb[i].status = NDSP_WBUF_FREE;
    }
    ndspChnReset(CHANNEL);
    ndspChnSetInterp(CHANNEL, NDSP_INTERP_LINEAR);
    ndspChnSetRate(CHANNEL, (float)rate);
    ndspChnSetFormat(CHANNEL, wide ? NDSP_FORMAT_MONO_PCM16 : NDSP_FORMAT_MONO_PCM8);
    ndspChnSetMix(CHANNEL, mix);
    ndspChnSetPaused(CHANNEL, true);
    return 1;
}
static void sound_play(void) { ndspChnSetPaused(CHANNEL, false); }
static size_t sound_room(void)
{
    reclaim(&S.wb[S.next]);
    return S.wb[S.next].status == NDSP_WBUF_FREE ? AVI_SOUND_SLICE : 0;
}
static int sound_put(const void *from, size_t n)
{
    ndspWaveBuf *b = &S.wb[S.next];
    int8_t      *d = S.pcm + S.next * AVI_SOUND_SLICE * 2;
    const uint8_t *pcm = (const uint8_t *)from;
    size_t       i;

    if (S.wide)
        memcpy(d, from, n * 2u);
    else
        for (i = 0; i < n; i++)
            d[i] = (int8_t)(pcm[i] ^ 0x80u);
    b->nsamples = (u32)n;
    DSP_FlushDataCache(d, (u32)n * (S.wide ? 2u : 1u));
    ndspChnWaveBufAdd(CHANNEL, b);
    S.next = (S.next + 1) % BUFFERS;
    return 1;
}
static uint32_t sound_heard(void)
{
    uint32_t n = S.done;
    int      i, playing = 0;

    for (i = 0; i < BUFFERS; i++) {
        if (S.wb[i].status == NDSP_WBUF_DONE)
            n += S.wb[i].nsamples;
        playing |= S.wb[i].status == NDSP_WBUF_PLAYING;
    }
    return playing ? n + ndspChnGetSamplePos(CHANNEL) : n;
}
static void sound_stop(void)
{
    ndspChnWaveBufClear(CHANNEL);
    ndspChnReset(CHANNEL);
    svcSleepThread(10 * 1000 * 1000);   /* the DSP is done with the memory a frame later */
    linearFree(S.pcm);
    S.pcm = NULL;
    N3dsAudio_MovieRelease();
}

/* ---- pictures of the console's own movies ---- */

#define W 400
#define H 240

static struct {
    u16   *line;                        /* the converter's picture, row by row */
    Handle done;
    int    on, w, h;
} V;

static void show_end(void)
{
    if (V.on) {
        Y2RU_StopConversion();
        svcCloseHandle(V.done);
        y2rExit();
    }
    free(V.line);
    memset(&V, 0, sizeof V);
}

static int show_begin(int w, int h)
{
    Y2RU_ConversionParams p;

    if (V.on && V.w == w && V.h == h)
        return 1;
    show_end();
    if (w > W || h > H || (V.line = (u16 *)memalign(0x80, (size_t)w * (size_t)h * 2u)) == NULL)
        return 0;
    if (R_FAILED(y2rInit())) {
        show_end();
        return 0;
    }
    memset(&p, 0, sizeof p);
    p.input_format = INPUT_YUV420_INDIV_8;
    p.output_format = OUTPUT_RGB_16_565;
    p.rotation = ROTATION_NONE;
    p.block_alignment = BLOCK_LINE;
    p.input_line_width = (s16)w;
    p.input_lines = (s16)h;
    p.standard_coefficient = COEFFICIENT_ITU_R_BT_601_SCALING;
    p.alpha = 0xff;
    if (R_FAILED(Y2RU_StopConversion()) || R_FAILED(Y2RU_SetConversionParams(&p)) || R_FAILED(Y2RU_SetTransferEndInterrupt(true)) ||
        R_FAILED(Y2RU_GetTransferEndEvent(&V.done))) {
        y2rExit();
        show_end();
        PAL_Log("MOVIE: the console's converter does not answer");
        return 0;
    }
    V.on = 1;
    V.w = w;
    V.h = h;
    return 1;
}

static void movie_show(const uint8_t *const plane[3], int w, int h)
{
    const u32 luma = (u32)(w * h);
    const int top = (H - h) / 2, left = (W - w) / 2;
    u16      *to;
    int       buffer, x, y, i;

    if (PAL_Video_Away() || PAL_QuitRequested() || !show_begin(w, h))
        return;
    n3ds_flush(plane[0], luma);
    n3ds_flush(plane[1], luma / 4u);
    n3ds_flush(plane[2], luma / 4u);
    Y2RU_SetSendingY(plane[0], luma, (s16)w, 0);
    Y2RU_SetSendingU(plane[1], luma / 4u, (s16)(w / 2), 0);
    Y2RU_SetSendingV(plane[2], luma / 4u, (s16)(w / 2), 0);
    Y2RU_SetReceiving(V.line, luma * 2u, (s16)(w * 2 * 8), 0);
    GSPGPU_InvalidateDataCache(V.line, luma * 2u);
    Y2RU_StartConversion();
    n3ds_top_turn();                    /* the system's turn meanwhile, and the last picture's */
    if (svcWaitSynchronization(V.done, 100000000LL) != 0 || PAL_QuitRequested()) {
        Y2RU_StopConversion();
        return;
    }
    GSPGPU_InvalidateDataCache(V.line, luma * 2u);
    buffer = n3ds_top_take();
    to = n3ds_top_buffer(buffer);
    memset(to, 0, W * H * sizeof *to);
    for (x = 0; x < w; x += 8)          /* a cache line's columns at a time; the first row is a column's last pixel */
        for (y = 0; y < h; y++) {
            const u16 *from = V.line + y * w + x;
            u16       *out = to + (left + x) * H + H - 1 - top - y;

            for (i = 0; i < 8; i++, out += H)
                *out = from[i];
        }
    n3ds_flush(to, W * H * sizeof *to);
    n3ds_top_ready(buffer, N3DS_FLAT);
    n3ds_second();
}

const AviBackend g_aviBackend = { movie_open, movie_read, movie_close,
                                  sound_open, sound_play, sound_room, sound_put, sound_heard, sound_stop,
                                  "moflex", movie_show };

