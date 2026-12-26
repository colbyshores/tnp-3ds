/*
 * moflex.h - reader for .moflex, the 3DS's own kind of movie: MobiClip pictures and one channel of IMA-ADPCM sound.
 *
 * Provenance: original; the container after what FFmpeg's libavformat/moflex.c reads, the pictures by third_party/mobiclip.
 *
 * The file is not trusted, as in avi.h, and it is read the same way: through two cursors, each going forward by itself, and nothing is
 * allocated here. The file consists of blocks, each with a header, full of pieces of packets.
 */
#ifndef TNP_MOFLEX_H
#define TNP_MOFLEX_H

#include "../../third_party/mobiclip/mobiclip.h"
#include "avi.h"

#define MOFLEX_WINDOW 4096u
#define MOFLEX_SOUND  4100u             /* the longest sound packet: 8192 samples */

typedef struct MoflexCursor {
    uint32_t pos, block, size;          /* next byte; the block it is in, and how long that is */
    int      in;                        /* among a block's pieces */
    uint32_t at, held;                  /* the window: where in the file, how much of it */
    uint8_t *window;
} MoflexCursor;

typedef struct Moflex {
    AviReadFn     read;
    void         *user;
    uint32_t      size;
    int           width, height, soundRate;     /* 0 = silent */
    double        fps;
    const uint8_t *plane[3];            /* the picture after Moflex_NextFrame: Y, U, V, rows of `width` and half of it */
    int           soundEnd;

    /* private */
    int           videoStream, audioStream, streams;
    MoflexCursor  video, audio;
    Mobiclip      decoder;
    uint8_t      *packet, *sound;
    uint32_t      packetSize, soundGot;
    uint32_t      soundAt, soundLeft;   /* samples of the packet */
    int           guess, step;
} Moflex;

int    Moflex_Open(Moflex *m, AviReadFn read, void *user, uint32_t size);      /* 1 = one that can be shown */
size_t Moflex_BufferSize(const Moflex *m);
int    Moflex_SetBuffer(Moflex *m, void *mem);          /* 0 = not one that can be shown after all */
/* The next picture; each builds on the one before, so none can be passed over. 0 = there is none. */
int    Moflex_NextFrame(Moflex *m);
/* Up to n samples, looking at no more than `hops` pieces; m->soundEnd = there are no more. dst = NULL passes them over. */
size_t Moflex_ReadSound(Moflex *m, int16_t *dst, size_t n, int hops);

#endif /* TNP_MOFLEX_H */
