/*
 * avi.c — see avi.h.
 *
 * Provenance: original code.
 */
#include "avi.h"

#include <string.h>

#define HOPS_MAX  65536         /* chunk headers visited in one go, however long the file */
#define HEAD_MAX  256           /* chunks looked at in the file header */
#define SPARE     16u           /* behind a picture: padding and the next header */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static unsigned le16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static int      is(const uint8_t *p, const char *fourcc) { return memcmp(p, fourcc, 4) == 0; }

/* ---- chunks --------------------------------------------------------------- */

/* Take the chunk at the cursor: its header, where its data is and how much of it exists.
 * The cursor always moves by eight bytes or more. 0 = no further chunk. */
static int next_chunk(AviMovie *m, AviCursor *c, uint8_t head[8], uint32_t *data, uint32_t *size)
{
    uint64_t after;

    if (c->pos > c->end || c->end - c->pos < 8u)
        return 0;
    if (c->headAt == c->pos)
        memcpy(head, c->head, 8);
    else if (m->read(m->user, c->pos, head, 8) != 8)
        return 0;
    *data = c->pos + 8u;
    *size = le32(head + 4);
    if (*size > c->end - *data)
        *size = c->end - *data;
    after = (uint64_t)*data + *size + (*size & 1u);
    c->pos = after > c->end ? c->end : (uint32_t)after;
    return 1;
}

/* 1 when the chunk belongs to `stream` and is of the kind `a` or `b` ("db", "wb", ...). */
static int belongs(const uint8_t head[8], int stream, const char *a, const char *b)
{
    return head[0] == '0' + stream / 10 && head[1] == '0' + stream % 10 &&
           (memcmp(head + 2, a, 2) == 0 || memcmp(head + 2, b, 2) == 0);
}

/* Records group the chunks of one moment; step inside them. */
static int step_into(AviMovie *m, AviCursor *c, const uint8_t head[8], uint32_t data, uint32_t size)
{
    uint8_t type[4];

    if (!is(head, "LIST") || size < 4u || m->read(m->user, data, type, 4) != 4 ||
        !is(type, "rec "))
        return 0;
    c->pos = data + 4u;
    return 1;
}

/* ---- headers -------------------------------------------------------------- */

static void video_format(AviMovie *m, const uint8_t *strh, const uint8_t *f, uint32_t n, int stream)
{
    uint32_t rate = le32(strh + 24), scale = le32(strh + 20), len = le32(strh + 32);
    uint32_t skip, colours, i;
    int32_t  w, h;
    int      cram;

    if (m->videoStream >= 0 || n < 40u)
        return;
    w = (int32_t)le32(f + 4);
    h = (int32_t)le32(f + 8);
    cram = is(f + 16, "CRAM") || is(f + 16, "MSVC") || is(f + 16, "cram") || is(f + 16, "msvc");
    if (le16(f + 14) != 8u || (!cram && le32(f + 16) != 0u) ||
        (cram && ((w | h) & 3) != 0) ||         /* the codec has no other sizes */
        w < 4 || w > AVI_MAX_WIDTH || h < -AVI_MAX_HEIGHT || h > AVI_MAX_HEIGHT ||
        (h > -4 && h < 4))
        return;
    m->videoStream = stream;
    m->cram = cram;
    m->topDown = h < 0;
    m->width = (int)w;
    m->height = (int)(h < 0 ? -h : h);
    m->frames = len > 0x7fffffffu ? 0x7fffffff : (int)len;
    m->fps = scale != 0u ? (double)rate / (double)scale : 0.0;
    if (!(m->fps >= 1.0 && m->fps <= 60.0))
        m->fps = 15.0;                  /* what all the game's movies have */
    skip = le32(f);
    colours = le32(f + 32);
    if (skip < 40u || skip > n)
        skip = 40u;
    if (colours == 0u || colours > 256u)
        colours = 256u;
    for (i = 0; i < colours && n - skip >= 4u * (i + 1u); i++) {
        m->palette[3u * i]      = f[skip + 4u * i + 2u];
        m->palette[3u * i + 1u] = f[skip + 4u * i + 1u];
        m->palette[3u * i + 2u] = f[skip + 4u * i];
    }
}

static void sound_format(AviMovie *m, const uint8_t *f, uint32_t n, int stream)
{
    uint32_t rate;

    if (m->audioStream >= 0 || n < 16u)
        return;
    rate = le32(f + 4);
    if (le16(f) != 1u || le16(f + 2) != 1u || le16(f + 14) != 8u || rate < 4000u || rate > 48000u)
        return;                         /* shown without sound */
    m->audioStream = stream;
    m->soundRate = (int)rate;
}

/* Start the sound cursor at the first sound chunk the index names, if the index is right. */
static void find_sound(AviMovie *m, uint32_t index, uint32_t size, uint32_t movi)
{
    uint8_t  block[16 * 16], head[8];
    uint32_t at = 0, base, off;
    size_t   got, i;
    int      n;

    for (n = 0; n < HOPS_MAX / 16 && at < size; n++, at += (uint32_t)sizeof block) {
        got = m->read(m->user, index + at, block,
                      size - at < sizeof block ? size - at : sizeof block);
        for (i = 0; i + 16 <= got; i += 16) {
            if (!belongs(block + i, m->audioStream, "wb", "wb"))
                continue;
            off = le32(block + i + 8);
            for (base = movi; ; base = 0) {     /* from "movi", or from the file's start */
                const uint64_t pos = (uint64_t)off + base;
                if (pos >= m->audio.pos && pos < m->audio.end &&
                    m->read(m->user, (uint32_t)pos, head, 8) == 8 && memcmp(head, block + i, 4) == 0) {
                    m->audio.pos = (uint32_t)pos;
                    return;
                }
                if (base == 0)
                    return;
            }
        }
        if (got < sizeof block)
            return;
    }
}

int Avi_Open(AviMovie *m, AviReadFn read, void *user, uint32_t size)
{
    uint8_t   head[12], strh[48] = { 0 }, strf[40 + 1024];
    AviCursor c;
    uint32_t  data, len, movi = 0, moviEnd = 0, index = 0, indexSize = 0;
    int       n, stream = -1, kind = 0;

    memset(m, 0, sizeof *m);
    m->read = read;
    m->user = user;
    m->size = size;
    m->videoStream = m->audioStream = -1;
    m->video.headAt = m->audio.headAt = 0xffffffffu;
    if (size < 12u || read(user, 0, head, 12) != 12 || !is(head, "RIFF") || !is(head + 8, "AVI "))
        return 0;
    c.pos = 12u;
    c.end = size;
    c.headAt = 0xffffffffu;
    for (n = 0; n < HEAD_MAX && next_chunk(m, &c, head, &data, &len); n++) {
        if (is(head, "LIST")) {
            if (len < 4u || read(user, data, head + 8, 4) != 4)
                break;
            if (is(head + 8, "hdrl") || is(head + 8, "strl")) {
                c.pos = data + 4u;
                stream += head[8] == 's';
                kind = 0;
            } else if (is(head + 8, "movi") && movi == 0u) {
                movi = data;
                /* a recording that was cut off never had its size filled in */
                moviEnd = le32(head + 4) == 4u ? size : data + len;
            }
        } else if (is(head, "strh") && len >= 36u) {
            uint32_t want = len < sizeof strh ? len : (uint32_t)sizeof strh;
            if (read(user, data, strh, want) != want)
                break;
            kind = is(strh, "vids") ? 1 : is(strh, "auds") ? 2 : 0;
        } else if (is(head, "strf") && kind != 0 && stream >= 0 && stream < 100) {
            uint32_t want = len < sizeof strf ? len : (uint32_t)sizeof strf;
            if (read(user, data, strf, want) != want)
                break;
            if (kind == 1)
                video_format(m, strh, strf, want, stream);
            else
                sound_format(m, strf, want, stream);
        } else if (is(head, "idx1") && movi != 0u && index == 0u) {
            index = data;
            indexSize = len;
        }
    }
    if (m->videoStream < 0 || movi == 0u)
        return 0;
    m->video.pos = m->audio.pos = movi + 4u;
    m->video.end = m->audio.end = moviEnd;
    if (m->audioStream < 0)
        m->soundEnd = 1;
    else if (index != 0u)
        find_sound(m, index, indexSize, movi);
    return 1;
}

/* ---- pictures ------------------------------------------------------------- */

static int row_bytes(const AviMovie *m) { return (m->width + 3) & ~3; }

size_t Avi_BufferSize(const AviMovie *m)
{
    const size_t frame = (size_t)row_bytes(m) * (size_t)m->height;

    return (m->cram ? 2u * frame : frame) + SPARE;
}

void Avi_SetBuffer(AviMovie *m, void *mem)
{
    const int stride = row_bytes(m);

    memset(mem, 0, Avi_BufferSize(m));
    m->chunk = (uint8_t *)mem;
    m->chunkSize = (uint32_t)stride * (uint32_t)m->height;
    if (m->cram) {                      /* never larger than 10 bytes for 16 pixels */
        m->canvas = m->chunk + m->chunkSize + SPARE;
        m->pixels = m->canvas;
        m->stride = m->width;
    } else if (m->topDown) {
        m->pixels = m->chunk;
        m->stride = stride;
    } else {
        m->pixels = m->chunk + (size_t)(m->height - 1) * (size_t)stride;
        m->stride = -stride;
    }
}

void Avi_Cram8(uint8_t *canvas, int w, int h, const uint8_t *src, size_t n)
{
    const uint8_t *end = src + n;
    int            bx = 0, by = h / 4 - 1, skip = 0, x, y;

    if (w < 4)
        return;
    for (; by >= 0; bx = 0, by--) {                     /* from the bottom left corner */
        for (; bx < w / 4; bx++) {
            uint8_t *row = canvas + ((size_t)by * 4u + 3u) * (size_t)w + (size_t)bx * 4u;
            unsigned bits;

            if (skip > 0) {
                skip--;
                continue;
            }
            if (end - src < 2)
                return;
            bits = le16(src);
            src += 2;
            if ((bits & 0xfc00u) == 0x8400u) {          /* as before, this many blocks */
                skip = (int)(bits & 0x3ffu) - 1;
            } else if (bits >= 0x8000u && bits < 0x9000u) {             /* one colour */
                for (y = 0; y < 4; y++, row -= w)
                    memset(row, (int)(bits & 0xffu), 4);
            } else {                    /* two colours for the block, or for each quarter */
                const int quarters = bits >= 0x9000u;

                if (end - src < (quarters ? 8 : 2))
                    return;
                for (y = 0; y < 4; y++, row -= w)
                    for (x = 0; x < 4; x++, bits >>= 1)
                        row[x] = src[(quarters ? (y & 2) * 2 + (x & 2) : 0) + (int)(~bits & 1u)];
                src += quarters ? 8 : 2;
            }
        }
    }
}

/* AVIPALCHANGE: first entry, count (0 = 256), flags, then R,G,B,0 each. */
static void change_palette(AviMovie *m, uint32_t data, uint32_t size)
{
    uint8_t  p[4 + 1024];
    size_t   got = m->read(m->user, data, p, size < sizeof p ? size : sizeof p);
    unsigned i, first, count;

    if (got < 4)
        return;
    first = p[0];
    count = p[1] != 0 ? p[1] : 256u;
    for (i = 0; i < count && first + i < 256u && got >= 8u + 4u * i; i++)
        memcpy(m->palette + 3u * (first + i), p + 4u + 4u * i, 3);
}

void Avi_ShowPassed(AviMovie *m)
{
    if (m->passedSize != 0u)
        (void)m->read(m->user, m->passedAt, m->chunk,
                      m->passedSize < m->chunkSize ? m->passedSize : m->chunkSize);
    m->passedSize = 0u;
}

int Avi_NextFrame(AviMovie *m, int show)
{
    uint8_t  head[8];
    uint32_t data, size, want, extra;
    size_t   got;
    int      hops;

    for (hops = 0; hops < HOPS_MAX && next_chunk(m, &m->video, head, &data, &size); hops++) {
        if (belongs(head, m->videoStream, "db", "dc")) {
            if (size == 0u)
                return 1;               /* an empty one repeats the picture before it */
            if (!show && !m->cram) {
                m->passedAt = data;
                m->passedSize = size;
                return 1;
            }
            m->passedSize = 0u;
            want = size < m->chunkSize ? size : m->chunkSize;
            /* The following header comes along: one access per picture. */
            extra = m->video.pos - (data + want);
            if (extra <= 1u && m->video.end - m->video.pos >= 8u)
                extra += 8u;
            else
                extra = 0u;
            got = m->read(m->user, data, m->chunk, want + extra);
            if (extra != 0u && got == want + extra) {
                memcpy(m->video.head, m->chunk + want + extra - 8u, 8);
                m->video.headAt = m->video.pos;
            }
            if (m->cram)
                Avi_Cram8(m->canvas, m->width, m->height, m->chunk, got < want ? got : want);
            return 1;
        }
        if (belongs(head, m->videoStream, "pc", "pc"))
            change_palette(m, data, size);
        else
            (void)step_into(m, &m->video, head, data, size);
    }
    return 0;
}

/* ---- sound ---------------------------------------------------------------- */

size_t Avi_ReadSound(AviMovie *m, uint8_t *dst, size_t n, int hops)
{
    uint8_t  head[8];
    uint32_t data, size;
    size_t   done = 0, want, got;

    while (done < n && !m->soundEnd) {
        if (m->soundLeft == 0u) {
            if (hops-- <= 0)
                break;
            if (!next_chunk(m, &m->audio, head, &data, &size)) {
                m->soundEnd = 1;
            } else if (belongs(head, m->audioStream, "wb", "wb")) {
                m->soundAt = data;
                m->soundLeft = size;
            } else {
                (void)step_into(m, &m->audio, head, data, size);
            }
            continue;
        }
        want = n - done < m->soundLeft ? n - done : m->soundLeft;
        got = dst == NULL ? want : m->read(m->user, m->soundAt, dst + done, want);
        done += got;
        m->soundAt += (uint32_t)got;
        m->soundLeft -= (uint32_t)got;
        if (got < want)
            m->soundEnd = 1;            /* the card gave up */
    }
    return done;
}
