/*
 * moflex.c - see moflex.h.
 *
 * Provenance: original.
 */
#include "moflex.h"

#include <string.h>

/* ---- bytes ---------------------------------------------------------------- */

/* -1 = the file is over */
static int next_byte(Moflex *m, MoflexCursor *c)
{
    if (c->pos >= m->size)
        return -1;
    if (c->pos < c->at || c->pos - c->at >= c->held) {
        c->at = c->pos;
        c->held = (uint32_t)m->read(m->user, c->pos, c->window, MOFLEX_WINDOW);
        if (c->held == 0u || c->held > MOFLEX_WINDOW) {
            c->held = 0u;
            c->pos = m->size;
            return -1;
        }
    }
    return c->window[c->pos++ - c->at];
}

static uint32_t number(Moflex *m, MoflexCursor *c, int n)
{
    uint32_t v = 0u;
    int      b;

    while (n-- > 0) {
        b = next_byte(m, c);
        v = v << 8 | (uint32_t)(b < 0 ? 0 : b);
    }
    return v;
}

/* Seven bits at a time, the highest first, four of them at most. */
static uint32_t length(Moflex *m, MoflexCursor *c)
{
    uint32_t v = 0u;
    int      b, i;

    for (i = 0; i < 4; i++) {
        b = next_byte(m, c);
        if (b < 0)
            break;
        if (i == 3)
            return v << 8 | (uint32_t)b;
        v = v << 7 | (uint32_t)(b & 0x7f);
        if (b < 0x80)
            break;
    }
    return v;
}

static void go(Moflex *m, MoflexCursor *c, uint32_t n) { c->pos = n > m->size - c->pos ? m->size : c->pos + n; }

/* ---- blocks --------------------------------------------------------------- */

/* The header at a block's beginning; one without it goes on like the last. 0 = the file is over. */
static int block_begin(Moflex *m, MoflexCursor *c)
{
    c->block = c->pos;
    if (m->size - c->pos < 16u)
        return 0;
    if (number(m, c, 2) != 0x4c32u) {
        c->pos = c->block;
        if (c->size == 0u)
            return 0;
    } else {
        go(m, c, 10u);
        c->size = number(m, c, 2) + 1u;
        while (c->pos < m->size) {
            const uint32_t type = length(m, c), size = length(m, c), from = c->pos;

            if (type == 0u) {
                go(m, c, size);
                break;
            }
            if ((type == 1u || type == 3u) && size >= 12u) {
                const int id = next_byte(m, c), codec = next_byte(m, c);
                uint32_t  den, num, w, h;

                den = number(m, c, 2);
                num = number(m, c, 2);
                w = number(m, c, 2);
                h = number(m, c, 2);
                if (m->videoStream < 0 && codec == 0 && num != 0u && den != 0u) {
                    m->videoStream = id;
                    m->fps = (double)den / num;
                    m->width = (int)w;
                    m->height = (int)h;
                }
            } else if (type == 2u && size >= 6u) {
                const int      id = next_byte(m, c), codec = next_byte(m, c);
                const uint32_t rate = number(m, c, 3) + 1u;
                const int      more = next_byte(m, c);

                if (m->audioStream < 0 && codec == 1 && more == 0 && rate >= 4000u && rate <= 48000u) {
                    m->audioStream = id;
                    m->soundRate = (int)rate;
                }
            }
            c->pos = from;
            go(m, c, size);
        }
    }
    if ((number(m, c, 1) & 2u) != 0u)
        go(m, c, 2u);
    c->in = 1;
    return 1;
}

/* The header of a piece, bit by bit. */
typedef struct PieceBits { Moflex *m; MoflexCursor *c; int left, b, bad; } PieceBits;

static unsigned bits(PieceBits *p, int n)
{
    unsigned v = 0u;

    while (n-- > 0) {
        if (p->left == 0) {
            p->b = next_byte(p->m, p->c);
            if (p->b < 0) {
                p->bad = 1;
                p->b = 0;
            }
            p->left = 8;
        }
        v = v << 1 | (unsigned)(p->b >> --p->left & 1);
    }
    return v;
}
static int count(PieceBits *p)
{
    int n = 1;

    while (!p->bad && n < 16 && bits(p, 1) == 0u)
        n++;
    p->bad |= n >= 16;
    return n;
}

/* The next piece: whose, how long, whether a packet ends with it. The cursor is at its first byte. 0 = no more. */
static int piece(Moflex *m, MoflexCursor *c, int *stream, uint32_t *size, int *end)
{
    PieceBits p = { m, c, 0, 0, 0 };

    while (c->pos < m->size) {
        if (!c->in) {
            if (!block_begin(m, c))
                return 0;
        }
        if (c->pos - c->block < c->size && next_byte(m, c) > 0) {
            c->pos--;
            *stream = (int)bits(&p, count(&p));
            *end = (int)bits(&p, 1);
            if (*end) {
                (void)bits(&p, count(&p));
                (void)bits(&p, 1);
                (void)bits(&p, 2 * count(&p) + 26);
            }
            *size = bits(&p, 13) + 1u;
            return !p.bad && *size <= m->size - c->pos;
        }
        c->in = 0;
        if (c->size > m->size - c->block)
            break;
        c->pos = c->block + c->size > c->pos ? c->block + c->size : c->pos;
    }
    return 0;
}

/* A whole packet of `want`. 1 = *got bytes, 0 = no more, -1 = not yet, after so many pieces. */
static int packet(Moflex *m, MoflexCursor *c, int want, uint8_t *dst, uint32_t cap, uint32_t *got, int hops)
{
    uint32_t size;
    int      stream, end;

    while (hops-- > 0) {
        if (!piece(m, c, &stream, &size, &end)) {
            c->pos = m->size;
            return 0;
        }
        if (stream == want) {
            uint32_t n = size;

            if (n > cap - *got)
                return 0;               /* no packet is as long */
            while (n > 0u) {
                uint32_t k;

                if (next_byte(m, c) < 0)
                    return 0;
                c->pos--;
                k = c->at + c->held - c->pos;
                k = k < n ? k : n;
                memcpy(dst + *got, c->window + (c->pos - c->at), k);
                c->pos += k;
                *got += k;
                n -= k;
            }
            if (end)
                return 1;
        } else {
            go(m, c, size);
        }
    }
    return -1;
}

/* ---- the movie ------------------------------------------------------------ */

int Moflex_Open(Moflex *m, AviReadFn read, void *user, uint32_t size)
{
    static uint8_t window[MOFLEX_WINDOW];

    memset(m, 0, sizeof *m);
    m->read = read;
    m->user = user;
    m->size = size;
    m->videoStream = m->audioStream = -1;
    m->video.window = window;           /* until it has its own */
    if (!block_begin(m, &m->video) || m->videoStream < 0 || m->width < 16 || m->height < 16 || (m->width & 15) || (m->height & 15) ||
        m->width > AVI_MAX_WIDTH || m->height > AVI_MAX_HEIGHT || m->fps < 1.0 || m->fps > 60.0)
        return 0;
    memset(&m->video, 0, sizeof m->video);
    m->packetSize = (uint32_t)(m->width * m->height);
    m->soundEnd = m->soundRate == 0;
    return 1;
}

size_t Moflex_BufferSize(const Moflex *m)
{
    return Mobiclip_Size(m->width, m->height) + m->packetSize + 2u * MOFLEX_WINDOW + MOFLEX_SOUND;
}

int Moflex_SetBuffer(Moflex *m, void *mem)
{
    uint8_t *p = (uint8_t *)mem + Mobiclip_Size(m->width, m->height);

    m->packet = p;
    m->video.window = p + m->packetSize;
    m->audio.window = m->video.window + MOFLEX_WINDOW;
    m->sound = m->audio.window + MOFLEX_WINDOW;
    return Mobiclip_Open(&m->decoder, m->width, m->height, mem);
}

int Moflex_NextFrame(Moflex *m)
{
    const uint8_t *plane[3];
    uint32_t       got = 0u;

    if (packet(m, &m->video, m->videoStream, m->packet, m->packetSize, &got, 1 << 20) != 1)
        return 0;
    if (Mobiclip_Picture(&m->decoder, m->packet, got, plane))   /* a broken one: the last stays */
        memcpy(m->plane, plane, sizeof m->plane);
    return m->plane[0] != NULL;
}

/* ---- sound ---------------------------------------------------------------- */

static const int16_t k_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
    190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
    18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static int16_t sample(Moflex *m, int n)
{
    static const int8_t next[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    const int           d = ((2 * (n & 7) + 1) * k_step[m->step]) >> 3;

    m->guess += n & 8 ? -d : d;
    m->guess = m->guess > 32767 ? 32767 : m->guess < -32768 ? -32768 : m->guess;
    m->step += next[n & 7];
    m->step = m->step < 0 ? 0 : m->step > 88 ? 88 : m->step;
    return (int16_t)m->guess;
}

size_t Moflex_ReadSound(Moflex *m, int16_t *dst, size_t n, int hops)
{
    size_t done = 0;

    while (done < n && !m->soundEnd) {
        if (m->soundLeft == 0u) {
            const int r = hops > 0 ? packet(m, &m->audio, m->audioStream, m->sound, MOFLEX_SOUND, &m->soundGot, 1) : -1;

            hops--;
            if (r < 0) {
                if (hops < 0)
                    break;
                continue;
            }
            if (r == 0 || m->soundGot < 4u || (m->step = m->sound[0] | m->sound[1] << 8) > 88) {
                m->soundEnd = 1;
                break;
            }
            m->guess = (int16_t)(m->sound[2] | m->sound[3] << 8);
            m->soundLeft = (m->soundGot - 4u) * 2u;
            m->soundAt = 0u;
            m->soundGot = 0u;
            continue;
        }
        for (; done < n && m->soundLeft > 0u; done++, m->soundAt++, m->soundLeft--) {
            const int     b = m->sound[4u + m->soundAt / 2u];
            const int16_t s = sample(m, m->soundAt & 1u ? b >> 4 : b & 15);

            if (dst != NULL)
                dst[done] = s;
        }
    }
    return done;
}
