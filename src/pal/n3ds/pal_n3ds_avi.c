/*
 * pal_n3ds_avi.c — movies on the 3DS: SD card access and sound output for
 * common/avi_play.c, which implements PAL_AVI_*.
 *
 * Provenance: original; no retail counterpart.
 *
 * The card is read with plain read calls, one per picture plus one per 4 KiB of sound, into
 * memory that is given up when the movie closes. The sound has a DSP channel of its own
 * beside the mixer's channel 0; the service belongs to pal_n3ds_audio.c.
 */
#include <3ds.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../common/avi_play.h"
#include "../pal.h"
#include "pal_n3ds_audio.h"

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
static void movie_close(void)
{
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
}

static struct {
    int8_t     *pcm;                    /* BUFFERS slices in linear memory */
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
static int sound_open(int rate)
{
    float mix[12] = { 1.0f, 1.0f };
    int   i;

    if (!N3dsAudio_MovieHold())
        return 0;
    memset(&S, 0, sizeof S);
    S.pcm = (int8_t *)linearAlloc(BUFFERS * AVI_SOUND_SLICE);
    if (S.pcm == NULL) {
        N3dsAudio_MovieRelease();
        return 0;
    }
    for (i = 0; i < BUFFERS; i++) {
        S.wb[i].data_vaddr = S.pcm + i * AVI_SOUND_SLICE;
        S.wb[i].status = NDSP_WBUF_FREE;
    }
    ndspChnReset(CHANNEL);
    ndspChnSetInterp(CHANNEL, NDSP_INTERP_LINEAR);
    ndspChnSetRate(CHANNEL, (float)rate);
    ndspChnSetFormat(CHANNEL, NDSP_FORMAT_MONO_PCM8);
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
static int sound_put(const uint8_t *pcm, size_t n)
{
    ndspWaveBuf *b = &S.wb[S.next];
    int8_t      *d = S.pcm + S.next * AVI_SOUND_SLICE;
    size_t       i;

    for (i = 0; i < n; i++)
        d[i] = (int8_t)(pcm[i] ^ 0x80u);
    b->nsamples = (u32)n;
    DSP_FlushDataCache(d, (u32)n);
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

const AviBackend g_aviBackend = { movie_open, movie_read, movie_close,
                                  sound_open, sound_play, sound_room, sound_put, sound_heard, sound_stop };

/* The desktop's CD tracks are files; this console plays the MIDI score only. */
void PAL_CD_SetSource(const char *dir) { (void)dir; }
int  PAL_CD_Track(void) { return 0; }
