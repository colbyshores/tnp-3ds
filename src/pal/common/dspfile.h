/*
 * dspfile.h - a .dsp music file (Nintendo's DSP-ADPCM: a header of 96 bytes, then 8 bytes for 14 samples), piece by
 * piece, each with the two samples before it, so that a decoder can begin with any of them.
 *
 * Provenance: original; the format is public.
 */
#ifndef TNP_PAL_DSPFILE_H
#define TNP_PAL_DSPFILE_H

#include <stdint.h>
#include <string.h>

enum { DSP_HEADER = 96, DSP_FRAME = 8, DSP_FRAME_SAMPLES = 14 };

typedef struct {
    uint32_t samples, rate;
    int16_t  coef[16];
    int16_t  last, before;                /* the two samples before the next piece */
    uint32_t next;                        /* its first sample */
} DspFile;

static inline uint32_t dsp_be(const uint8_t *p, int n)
{
    uint32_t v = 0u;

    while (n-- > 0)
        v = v << 8 | *p++;
    return v;
}

/* `size` is the whole file's. 0 = not one that can be played. */
static inline int dsp_open(DspFile *f, const uint8_t head[DSP_HEADER], uint32_t size)
{
    uint32_t held;
    int      i;

    memset(f, 0, sizeof *f);
    if (size <= DSP_HEADER)
        return 0;
    held = (size - DSP_HEADER) / DSP_FRAME * DSP_FRAME_SAMPLES;
    f->samples = dsp_be(head, 4);
    f->rate = dsp_be(head + 8, 4);
    if (f->samples > held)
        f->samples = held;                /* cut short */
    if (f->samples == 0u || f->rate < 4000u || f->rate > 48000u || dsp_be(head + 14, 2) != 0u)
        return 0;
    for (i = 0; i < 16; i++)
        f->coef[i] = (int16_t)dsp_be(head + 28 + 2 * i, 2);
    f->last = (int16_t)dsp_be(head + 64, 2);
    f->before = (int16_t)dsp_be(head + 66, 2);
    return 1;
}

/* The next piece: where it is in the file, how many bytes, how many samples. 0 = it was the last one. */
static inline uint32_t dsp_next(const DspFile *f, uint32_t frames, uint32_t *at, uint32_t *bytes)
{
    uint32_t n = f->samples - f->next;

    if (n > frames * DSP_FRAME_SAMPLES)
        n = frames * DSP_FRAME_SAMPLES;
    *at = DSP_HEADER + f->next / DSP_FRAME_SAMPLES * DSP_FRAME;
    *bytes = (n + DSP_FRAME_SAMPLES - 1u) / DSP_FRAME_SAMPLES * DSP_FRAME;
    return n;
}

/* It has been read: go past it. `out` may be NULL, then only the two last samples are found out. */
static inline void dsp_pass(DspFile *f, const uint8_t *data, uint32_t samples, int16_t *out)
{
    int32_t  last = f->last, before = f->before;
    uint32_t i;

    for (i = 0u; i < samples; i++) {
        const uint8_t *frame = data + i / DSP_FRAME_SAMPLES * DSP_FRAME;
        const uint32_t k = i % DSP_FRAME_SAMPLES;
        const int32_t  two = frame[1u + k / 2u], nibble = ((k & 1u ? two & 15 : two >> 4) ^ 8) - 8;
        const int16_t *c = &f->coef[(frame[0] >> 4 & 7) * 2];
        const int64_t  sum = (int64_t)c[0] * last + (int64_t)c[1] * before +
                            (int64_t)nibble * (1 << (frame[0] & 15)) * 2048 + 1024;
        int64_t        v = sum >> 11;

        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        before = last;
        last = (int32_t)v;
        if (out != NULL)
            out[i] = (int16_t)v;
    }
    f->last = (int16_t)last;
    f->before = (int16_t)before;
    f->next += samples;
}

#endif /* TNP_PAL_DSPFILE_H */
