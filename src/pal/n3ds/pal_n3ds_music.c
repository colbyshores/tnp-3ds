/*
 * pal_n3ds_music.c - the CD's tracks on the 3DS: Music/TrackNN.dsp, 32 kHz, one channel (tools/assets/cdmusic.sh makes
 * them from the disc or from rips of it). The sound chip unpacks and mixes them; what is left to do is to read 18 KB a
 * second from the card, for which there is a thread on the system's core. It stays seven seconds ahead: a card can
 * take a second and more for one request.
 *
 * Provenance: original; what the calls stand for is in pal.h. Ring and restart as in the owner's port of N2O.
 */
#include <3ds.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../common/dspfile.h"
#include "../pal.h"
#include "pal_n3ds_audio.h"

#define CHANNEL   2                       /* 0 is the mixer's, 1 the movie's */
#define TRACK_MAX 99
#define PIECES    16
#define FRAMES    1024u                   /* 0.45 s */
#define PIECE     (FRAMES * DSP_FRAME)
#define SECTOR    512u                    /* requests that begin on one are 4 ms faster */
#define TICK      20000000LL
#define STUCK     (SYSCLOCK_ARM11 / 2)    /* half a second without a sound although there is something to play */

static struct {
    /* the game's */
    char          dir[256];
    int           up, first, last, track;
    u8            there[TRACK_MAX + 1];
    /* shared, under the lock */
    LightLock     lock;
    char          path[300];
    int           wanted;                 /* a new track is to begin */
    int           bad;                    /* the last one that could not be played */
    int           playing, paused;
    float         volume;
    int           quit;
    /* the thread's */
    Thread        thread;
    Handle        file;
    int           open, fd;               /* fd: of a file in the program itself (romfs:/), -1 = it is on the card */
    DspFile       dsp;
    u8           *ring, *sectors;
    ndspWaveBuf   wave[PIECES];
    ndspAdpcmData state[PIECES];
    int           oldest, count, restarts;
    u64           heard;                  /* when it was last */
} M = { .volume = 0.2f };

/* With M.lock held, all of these. */

/* PORT DECISION: 0.2, what the game starts with, is a quarter here, on small speakers; the effects stay ten decibels above
 * it (measured in the emulator, firing in COMPANY). Nothing and all stay what they are. */
static void volume_now(void)
{
    const float v = powf(M.volume, 0.86f);
    float       mix[12] = { v, v };

    ndspChnSetMix(CHANNEL, mix);
}

static void channel_up(void)
{
    ndspChnWaveBufClear(CHANNEL);
    ndspChnReset(CHANNEL);
    ndspChnSetInterp(CHANNEL, NDSP_INTERP_POLYPHASE);
    ndspChnSetFormat(CHANNEL, NDSP_FORMAT_MONO_ADPCM);
    ndspChnSetAdpcmCoefs(CHANNEL, (u16 *)M.dsp.coef);
    ndspChnSetRate(CHANNEL, (float)M.dsp.rate);
    ndspChnSetPaused(CHANNEL, M.paused);
    volume_now();
}

static void silence(void)
{
    ndspChnWaveBufClear(CHANNEL);
    M.count = M.playing = 0;
}

static void collect(void)
{
    while (M.count > 0 && *(volatile u8 *)&M.wave[M.oldest].status == NDSP_WBUF_DONE) {
        M.oldest = (M.oldest + 1) % PIECES;
        M.count--;
    }
}

/* The chip does not go on by itself once it has run dry, or was stopped by the HOME menu: begin again with what is
 * left. Each piece has its own state, so nothing is heard of it. */
static void again(void)
{
    int i;

    M.restarts++;
    M.heard = svcGetSystemTick();
    channel_up();
    for (i = 0; i < M.count; i++)
        ndspChnWaveBufAdd(CHANNEL, &M.wave[(M.oldest + i) % PIECES]);
}

/* Without it: a request may take long, and the game must not wait for it. */

static void shut(void)
{
    if (M.open && M.fd >= 0)
        close(M.fd);
    else if (M.open)
        FSFILE_Close(M.file);
    M.open = 0;
}

static int read_at(u32 at, void *to, u32 bytes)
{
    const u32 from = at & ~(SECTOR - 1u), all = at - from + bytes;
    u32       got = 0;

    if (M.fd >= 0) {
        while (got < bytes) {
            const ssize_t r = lseek(M.fd, (off_t)(at + got), SEEK_SET) < 0 ? -1 : read(M.fd, (u8 *)to + got, bytes - got);

            if (r <= 0)
                return 0;
            got += (u32)r;
        }
        return 1;
    }
    if (R_FAILED(FSFILE_Read(M.file, &got, from, M.sectors, all)) || got < all)
        return 0;
    memcpy(to, M.sectors + (at - from), bytes);
    return 1;
}

static int begin(const char *path)
{
    const char *on = strncmp(path, "sdmc:", 5) == 0 ? path + 5 : path;
    u8          head[DSP_HEADER];
    u64         size = 0;

    shut();
    M.fd = -1;
    if (strncmp(path, "romfs:", 6) == 0) {
        const off_t n = (M.fd = open(path, O_RDONLY)) < 0 ? -1 : lseek(M.fd, 0, SEEK_END);

        M.open = M.fd >= 0;
        return n > 0 && read_at(0u, head, DSP_HEADER) && dsp_open(&M.dsp, head, (u32)n);
    }
    if (R_FAILED(FSUSER_OpenFileDirectly(&M.file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, on),
                                         FS_OPEN_READ, 0)))
        return 0;
    M.open = 1;
    return R_SUCCEEDED(FSFILE_GetSize(M.file, &size)) && read_at(0u, head, DSP_HEADER) &&
           dsp_open(&M.dsp, head, (u32)size);
}

/* One piece more. 0 = there is nothing to do for now. */
static int more(void)
{
    u32 at, bytes, samples;
    int i, ok;

    LightLock_Lock(&M.lock);
    i = M.count < PIECES ? (M.oldest + M.count) % PIECES : -1;
    LightLock_Unlock(&M.lock);
    if (!M.open || i < 0 || (samples = dsp_next(&M.dsp, FRAMES, &at, &bytes)) == 0u)
        return 0;
    ok = read_at(at, M.ring + (u32)i * PIECE, bytes);
    LightLock_Lock(&M.lock);
    if (M.wanted || !M.playing) {         /* meanwhile somebody wants something else */
        LightLock_Unlock(&M.lock);
        return 1;
    }
    if (!ok) {
        PAL_Log("MUSIC: the card did not give the track");
        M.bad = M.track;
        shut();
        silence();
    } else {
        u8 *data = M.ring + (u32)i * PIECE;

        M.state[i] = (ndspAdpcmData){ .index = data[0], .history0 = M.dsp.last, .history1 = M.dsp.before };
        M.wave[i] = (ndspWaveBuf){ .data_adpcm = data, .nsamples = samples, .adpcm_data = &M.state[i] };
        dsp_pass(&M.dsp, data, samples, NULL);
        DSP_FlushDataCache(data, PIECE);
        collect();
        if (M.count == 0 && at > DSP_HEADER) {
            M.oldest = i;
            M.count = 1;
            again();
        } else {
            M.count++;
            ndspChnWaveBufAdd(CHANNEL, &M.wave[i]);
        }
    }
    LightLock_Unlock(&M.lock);
    return 1;
}

static void reader(void *unused)
{
    char path[sizeof M.path];
    int  wanted, ok;

    (void)unused;
    for (;;) {
        LightLock_Lock(&M.lock);
        if (M.quit) {
            silence();
            LightLock_Unlock(&M.lock);
            break;
        }
        wanted = M.wanted;
        M.wanted = 0;
        memcpy(path, M.path, sizeof path);
        LightLock_Unlock(&M.lock);
        if (wanted) {
            ok = begin(path);
            LightLock_Lock(&M.lock);
            if (!M.wanted && M.playing) {
                if (ok) {
                    M.oldest = M.count = 0;
                    M.heard = svcGetSystemTick();
                    channel_up();
                } else {
                    PAL_Log("MUSIC: this is no track the console can play");
                    M.bad = M.track;      /* the game asks again when nothing is heard, and is told then */
                    shut();
                    silence();
                }
            }
            LightLock_Unlock(&M.lock);
        }
        LightLock_Lock(&M.lock);
        if (M.playing && M.open && !M.wanted) {
            collect();
            if (M.count == 0 && M.dsp.next >= M.dsp.samples)
                M.playing = 0;            /* over; what comes next is the game's to say */
            if (M.count == 0 || M.paused || ndspChnIsPlaying(CHANNEL))
                M.heard = svcGetSystemTick();
            else if (svcGetSystemTick() - M.heard > STUCK)
                again();
        }
        ok = M.playing;
        LightLock_Unlock(&M.lock);
        if (!ok)
            shut();
        if (!ok || !more())
            svcSleepThread(TICK);
    }
    shut();
}

/* ---- the game's side ---- */

/* One request instead of one for each track. */
static void look(void)
{
    DIR           *d = opendir(M.dir);
    struct dirent *e;
    int            i, n;

    M.first = M.last = 0;
    memset(M.there, 0, sizeof M.there);
    while (d != NULL && (e = readdir(d)) != NULL) {
        const char *s = e->d_name;
        static const char like[] = "track##.dsp";

        for (i = 0; like[i] != '\0' && s[i] != '\0'; i++)
            if (like[i] == '#' ? !isdigit((unsigned char)s[i]) : tolower((unsigned char)s[i]) != like[i])
                break;
        if (like[i] != '\0' || s[i] != '\0')
            continue;
        n = (s[5] - '0') * 10 + s[6] - '0';
        if (n < 1)
            continue;
        M.there[n] = 1u;
        M.first = M.first == 0 || n < M.first ? n : M.first;
        M.last = n > M.last ? n : M.last;
    }
    if (d != NULL)
        closedir(d);
}

void PAL_CD_SetSource(const char *dir)
{
    if (!M.up)
        snprintf(M.dir, sizeof M.dir, "%s", dir != NULL ? dir : "");
}

int PAL_CD_TrackCount(void) { return M.up ? M.last : 0; }
int PAL_CD_Track(void)      { return M.up ? M.track : 0; }

pal_result PAL_CD_Init(void)
{
    char line[80];
    int  core = 1;

    if (M.up)
        return PAL_OK;
    look();
    if (M.last == 0 || !N3dsAudio_MusicHold())
        return PAL_NOTAVAILABLE;
    M.ring = (u8 *)linearAlloc(PIECES * PIECE);
    M.sectors = (u8 *)PAL_Mem_Alloc(PIECE + 2u * SECTOR);
    LightLock_Init(&M.lock);
    M.quit = M.wanted = M.playing = M.paused = M.count = M.oldest = M.open = M.restarts = M.track = M.bad = 0;
    if (M.ring != NULL && M.sectors != NULL) {
        /* after the effects' mixer, before the drawing */
        M.thread = N3ds_SecondCore ? threadCreate(reader, NULL, 8 * 1024, 0x19, 1, false) : NULL;
        if (M.thread == NULL) {
            core = 0;
            M.thread = threadCreate(reader, NULL, 8 * 1024, 0x19, -2, false);
        }
    }
    if (M.thread == NULL) {
        linearFree(M.ring);
        PAL_Mem_Free(M.sectors);
        N3dsAudio_MusicRelease();
        return PAL_NOTAVAILABLE;
    }
    M.up = 1;
    snprintf(line, sizeof line, "MUSIC: tracks %d to %d, read on core %d", M.first, M.last, core);
    PAL_Log(line);
    return PAL_OK;
}

void PAL_CD_Shutdown(void)
{
    char line[64];

    if (!M.up)
        return;
    M.up = 0;
    LightLock_Lock(&M.lock);
    M.quit = 1;
    LightLock_Unlock(&M.lock);
    threadJoin(M.thread, U64_MAX);
    threadFree(M.thread);
    M.thread = NULL;
    svcSleepThread(10 * 1000 * 1000);     /* the chip is done with the memory a frame later */
    linearFree(M.ring);
    PAL_Mem_Free(M.sectors);
    M.ring = M.sectors = NULL;
    N3dsAudio_MusicRelease();
    snprintf(line, sizeof line, "MUSIC: begun again %d times", M.restarts);
    PAL_Log(line);
}

void PAL_CD_Stop(void)
{
    if (!M.up)
        return;
    LightLock_Lock(&M.lock);
    M.wanted = M.paused = 0;
    silence();
    LightLock_Unlock(&M.lock);
}

pal_result PAL_CD_Play(int track)
{
    int bad;

    if (!M.up || track <= 0)
        return PAL_NOTAVAILABLE;
    if (track > M.last || track < M.first)
        track = M.first;
    PAL_CD_Stop();
    LightLock_Lock(&M.lock);
    M.track = track;
    bad = !M.there[track] || track == M.bad;
    if (!bad) {
        snprintf(M.path, sizeof M.path, "%s/Track%02d.dsp", M.dir, track);
        M.wanted = M.playing = 1;
    }
    LightLock_Unlock(&M.lock);
    return bad ? PAL_NOTFOUND : PAL_OK;
}

void PAL_CD_Next(void) { (void)PAL_CD_Play(M.track + 1); }

void PAL_CD_Pause(int on)
{
    if (!M.up)
        return;
    LightLock_Lock(&M.lock);
    M.paused = on != 0;
    ndspChnSetPaused(CHANNEL, M.paused);
    LightLock_Unlock(&M.lock);
}

void PAL_CD_SetVolume(float scalar)
{
    M.volume = scalar > 0.0f ? (scalar < 1.0f ? scalar : 1.0f) : 0.0f;
    if (!M.up)
        return;
    LightLock_Lock(&M.lock);
    volume_now();
    LightLock_Unlock(&M.lock);
}

int PAL_CD_IsPlaying(void)
{
    int on;

    if (!M.up)
        return 0;
    LightLock_Lock(&M.lock);
    on = M.playing && !M.paused;
    LightLock_Unlock(&M.lock);
    return on;
}
