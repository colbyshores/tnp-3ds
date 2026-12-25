/*
 * sound_selftest.c - how loud an effect comes out (common/sfxmix.h, the desktop's mixer), and .dsp files piece by piece
 * (common/dspfile.h).
 *
 * Provenance: original.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../common/dspfile.h"
#include "../desktop/pal_audio.c"

static int g_checks, g_fails;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fails++; printf("FAIL line %d  %s\n", __LINE__, #c); } } while (0)

#ifdef PAL_HAVE_SDL2
static void peak(int *left, int *right)
{
    static int16_t out[2 * 256];
    int            i;

    audio_mixer(NULL, (Uint8 *)out, sizeof out);
    for (*left = *right = 0, i = 0; i < 256; i++) {
        *left = abs(out[2 * i]) > *left ? abs(out[2 * i]) : *left;
        *right = abs(out[2 * i + 1]) > *right ? abs(out[2 * i + 1]) : *right;
    }
}

static void test_loudness(void)
{
    static uint8_t loud[4096];
    int            i, k[4], l, r, was = 0;

    for (i = 0; i < 4096; i++)
        loud[i] = i / 8 % 2 ? 255 : 1;
    memset(&aud, 0, sizeof aud);
    aud.inited = aud.has_device = 1;
    aud.master = 1.0f;
    CHECK(PAL_Audio_LoadSound(7, loud, sizeof loud, 4) == PAL_OK && PAL_Audio_Play(7, &k[0], 1) == PAL_OK);
    peak(&l, &r);
    CHECK(l == r && l > 30000);           /* one at its full height fills 16 bits; it had been 63 */
    PAL_Audio_SetVolume(7, k[0], -600);   /* 6 dB: the half */
    peak(&l, &r);
    CHECK(l == r && l > 15900 && l < 16600);
    PAL_Audio_SetPan(7, k[0], 500);
    peak(&l, &r);
    CHECK(r > 15900 && l > 7900 && l < 8300);
    PAL_Audio_SetPan(7, k[0], -1000);
    peak(&l, &r);
    CHECK(l > 15900 && r == 0);
    PAL_Audio_SetPan(7, k[0], 0);
    PAL_Audio_SetMasterVolume(0.5f);      /* what plays follows */
    peak(&l, &r);
    CHECK(l > 7900 && l < 8300);
    PAL_Audio_SetVolume(7, k[0], -10000);
    peak(&l, &r);
    CHECK(l == 0 && r == 0);
    PAL_Audio_SetMasterVolume(1.0f);
    PAL_Audio_SetVolume(7, k[0], 0);
    for (i = 1; i < 4; i++)
        CHECK(PAL_Audio_Play(7, &k[i], 1) == PAL_OK);
    peak(&l, &r);
    CHECK(l > 31000 && l <= 32767);       /* four at once: bent, not over the top */
    for (i = -400000; i <= 400000; i += 7) {
        const int v = sfx_limit(i);

        if (i > -400000 && v < was)
            break;
        was = v;
    }
    CHECK(i > 400000 && sfx_limit(30000) == 30000 && sfx_limit(-30000) == -30000 && sfx_limit(1 << 30) <= 32767);
    PAL_Audio_SetMasterVolume(1.0f);      /* 60 dB down is quiet, not nothing */
    for (i = 1; i < 4; i++)
        PAL_Audio_Stop(7, k[i]);
    PAL_Audio_SetVolume(7, k[0], -6000);
    peak(&l, &r);
    CHECK(l >= 30 && l <= 34);
    PAL_Audio_Shutdown();
}
#else
static void test_loudness(void) { }       /* there is no mixer without SDL */
#endif

static void test_dsp(void)
{
    enum { FRAMES = 40, N = FRAMES * 14 - 5 };
    static uint8_t file[DSP_HEADER + FRAMES * DSP_FRAME];
    int16_t        whole[N], part[N];
    DspFile        f;
    uint32_t       n, at, bytes, done = 0u;
    int            i;

    file[2] = (uint8_t)(N >> 8);
    file[3] = (uint8_t)N;
    file[10] = 32000 >> 8;
    file[11] = 32000 & 255;
    for (i = 28; i < 60; i += 2)
        file[i] = (uint8_t)(i % 4 == 0 ? 6 : 0xfe);
    srand(3);
    for (i = DSP_HEADER; i < (int)sizeof file; i++)
        file[i] = (uint8_t)((i - DSP_HEADER) % 8 == 0 ? (rand() % 8 << 4 | rand() % 9) : rand());
    CHECK(dsp_open(&f, file, sizeof file) && f.samples == N && f.rate == 32000);
    dsp_pass(&f, file + DSP_HEADER, N, whole);
    CHECK(f.next == N && dsp_next(&f, 8, &at, &bytes) == 0u);
    CHECK(dsp_open(&f, file, sizeof file));
    while ((n = dsp_next(&f, 3u, &at, &bytes)) != 0u) {
        CHECK(at == DSP_HEADER + done / 14u * 8u && at + bytes <= sizeof file);
        dsp_pass(&f, file + at, n, part + done);
        done += n;
        CHECK(f.last == part[done - 1u] && f.before == part[done - 2u]);
    }
    CHECK(done == N && memcmp(whole, part, sizeof whole) == 0);
    CHECK(dsp_open(&f, file, DSP_HEADER + 8 * 3) && f.samples == 42u);         /* cut short */
    CHECK(!dsp_open(&f, file, DSP_HEADER) && !dsp_open(&f, file, 7u));
    file[11] = file[10] = 0;
    CHECK(!dsp_open(&f, file, sizeof file));
}

int main(void)
{
    test_loudness();
    test_dsp();
    printf("sound_selftest: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails != 0;
}
