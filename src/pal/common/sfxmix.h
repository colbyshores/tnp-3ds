/*
 * sfxmix.h - how loud an effect is, the same for every backend's mixer.
 *
 * Volume is DirectSound's: hundredths of a decibel, 0 = as recorded, -10000 = silence. So is the pan's rule that only
 * the far side gets quieter; how much is PORT DECISION: in a straight line to silence.
 *
 * Provenance: original.
 */
#ifndef TNP_PAL_SFXMIX_H
#define TNP_PAL_SFXMIX_H

#include <math.h>
#include <stdint.h>

/* The share of its full height that is to be heard on the left and on the right; `loud` is what the machine's speakers want. */
static inline void sfx_gain(int volume, int pan, float master, float loud, float *left, float *right)
{
    const float g = volume <= -10000 ? 0.0f : powf(10.0f, (float)(volume < 0 ? volume : 0) / 2000.0f) * master * loud;

    *left = pan > 0 ? g * (1.0f - (float)pan / 1000.0f) : g;
    *right = pan < 0 ? g * (1.0f + (float)pan / 1000.0f) : g;
}

/* Many effects at once are higher than 16 bits: near the end they are bent, not cut, which would crackle. */
static inline int16_t sfx_limit(int32_t v)
{
    enum { KNEE = 30000, ROOM = 32767 - KNEE };
    const int32_t high = v < 0 ? -v : v, over = high - KNEE;
    int32_t       to;

    if (over <= 0)
        return (int16_t)v;
    to = KNEE + (int32_t)((int64_t)over * ROOM / (over + ROOM));
    return (int16_t)(v < 0 ? -to : to);
}

#endif /* TNP_PAL_SFXMIX_H */
