/*
 * avi_play.h — plays a movie in time with its sound. PAL_AVI_* (pal.h) is implemented here
 * once for every backend; a backend supplies the file and the sound output.
 *
 * Provenance: original.
 */
#ifndef TNP_AVI_PLAY_H
#define TNP_AVI_PLAY_H

#include <stddef.h>
#include <stdint.h>

typedef struct AviBackend {
    /* the file; open returns 0 when there is none. read as AviReadFn. */
    int      (*open)(const char *path, uint32_t *size);
    size_t   (*read)(void *user, uint32_t offset, void *dst, size_t n);
    void     (*close)(void);

    /* unsigned 8-bit mono sound. open returns 0 when nothing can be heard. The output takes
     * samples from then on and plays them from soundPlay on, silent while it has none. */
    int      (*soundOpen)(int rate);
    void     (*soundPlay)(void);
    size_t   (*soundRoom)(void);        /* samples soundPut takes now without waiting */
    int      (*soundPut)(const uint8_t *pcm, size_t n);     /* 0 = refused */
    uint32_t (*soundHeard)(void);       /* samples played */
    void     (*soundStop)(void);
} AviBackend;

extern const AviBackend g_aviBackend;   /* pal_avi.c, pal_n3ds_avi.c */

#define AVI_SOUND_SLICE 4096            /* most samples handed over at once */

#endif /* TNP_AVI_PLAY_H */
