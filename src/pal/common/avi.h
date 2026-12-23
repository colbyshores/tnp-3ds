/*
 * avi.h — reader for the game's movies: RIFF/AVI, 8-bit video (uncompressed, or CRAM =
 * Microsoft Video 1), unsigned 8-bit mono PCM.
 *
 * Provenance: original code; the container and CRAM are documented formats, checked
 * against ffmpeg on every frame of the shipped movies (tests/avi_ffmpeg.py).
 *
 * The file is not trusted. Every size is cut to what the file holds, every loop is bounded
 * and nothing is allocated here: the caller hands over one block of Avi_BufferSize bytes.
 *
 * Reading goes through two cursors, one per stream, each going forward chunk by chunk, so
 * a file of any length needs no table. The shipped movies keep all their sound behind the
 * last picture; the index (idx1), if there is a usable one, only serves to find the first
 * sound chunk without visiting every picture.
 */
#ifndef TNP_AVI_H
#define TNP_AVI_H

#include <stddef.h>
#include <stdint.h>

/* Copy up to n bytes at an absolute offset; returns how many there were. */
typedef size_t (*AviReadFn)(void *user, uint32_t offset, void *dst, size_t n);

#define AVI_MAX_WIDTH  640
#define AVI_MAX_HEIGHT 480

typedef struct AviCursor {
    uint32_t pos;               /* header of the next chunk */
    uint32_t end;
    uint8_t  head[8];           /* it, when headAt == pos: read along with the last chunk */
    uint32_t headAt;
} AviCursor;

typedef struct AviMovie {
    AviReadFn read;
    void     *user;
    uint32_t  size;

    /* from the headers */
    int       width, height;
    int       frames;           /* as the header says; the file may hold fewer */
    double    fps;
    int       soundRate;        /* 0 = silent */

    /* the picture after Avi_NextFrame: `stride` may be negative (bottom row first) */
    const uint8_t *pixels;
    int            stride;
    uint8_t        palette[768];        /* R,G,B */

    /* private */
    int       cram, topDown;
    int       videoStream, audioStream;
    AviCursor video, audio;
    uint32_t  soundAt, soundLeft;       /* rest of the current sound chunk */
    int       soundEnd;
    uint8_t  *chunk, *canvas;
    uint32_t  chunkSize;
    uint32_t  passedAt, passedSize;     /* an uncompressed picture that was not read */
} AviMovie;

/* Parse the headers. 1 = a movie this reader can show. */
int    Avi_Open(AviMovie *m, AviReadFn read, void *user, uint32_t size);

/* Working memory, at most 2 * 640 * 480 + 16 bytes. Give it before the first frame. */
size_t Avi_BufferSize(const AviMovie *m);
void   Avi_SetBuffer(AviMovie *m, void *mem);

/* Go to the next picture. With show = 0 the picture is only passed over: an uncompressed
 * one is then not even read, a CRAM one is, since the next builds on it. Returns 1, or 0
 * at the end of the stream. */
int    Avi_NextFrame(AviMovie *m, int show);

/* Read the picture the last Avi_NextFrame passed over, if it did. */
void   Avi_ShowPassed(AviMovie *m);

/* The next n bytes of sound. Looks at no more than `hops` chunk headers, so a call can come
 * back short in the middle; m->soundEnd says that there is no more. dst = NULL passes the
 * bytes over. */
size_t Avi_ReadSound(AviMovie *m, uint8_t *dst, size_t n, int hops);

/* One CRAM picture into a top-down w*h canvas that holds the previous one. */
void   Avi_Cram8(uint8_t *canvas, int w, int h, const uint8_t *src, size_t n);

#endif /* TNP_AVI_H */
