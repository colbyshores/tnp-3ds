/* mid2strm.c — see mid2strm.h. The stream layout is in
 * research/notes/formats/authoring-tools.md section 4.
 * Provenance: spec-derived, see mid2strm.h. */
#include "mid2strm.h"

#include <stdlib.h>
#include <string.h>

#define BLOCK_MAX   4096u     /* fmt[1]: what one block may hold              */
#define EVENT_BYTES 12u       /* delta, stream id, event                      */
#define TEMPO_EVENT 0x01000000u

typedef struct {
    const uint8_t *p, *end;
    uint32_t tick;            /* time of the event at p */
    uint8_t  status;          /* running status */
    int      done;
} track_t;

static uint32_t rd32be(const uint8_t *p)
{ return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t rd16be(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

static int get_vlq(track_t *t, uint32_t *v)
{
    int i;
    *v = 0;
    for (i = 0; i < 4; i++) {
        if (t->p >= t->end) return -1;
        *v = *v << 7 | (*t->p & 0x7f);
        if (!(*t->p++ & 0x80)) return 0;
    }
    return -1;
}

/* Read the next delta, or finish the track when its bytes run out cleanly. */
static int advance(track_t *t)
{
    uint32_t d;
    if (t->p == t->end) { t->done = 1; return 0; }
    if (get_vlq(t, &d) != 0 || d > 0x7fffffffu - t->tick) return -1;
    t->tick += d;
    return 0;
}

static int data_len(int status)
{ return (status & 0xe0) == 0xc0 ? 1 : 2; }

typedef struct {
    outbuf_t *o;
    size_t    size_at;        /* where the open block's byte count goes */
    uint32_t  used, last, blocks, events;
} stream_t;

static void put_event(stream_t *s, uint32_t tick, uint32_t id, uint32_t ev)
{
    if (s->blocks == 0 || s->used + EVENT_BYTES > BLOCK_MAX) {
        if (s->blocks) ob_patch32(s->o, s->size_at, s->used);
        ob_u32(s->o, s->last);                  /* time at which it starts */
        s->size_at = s->o->n;
        ob_u32(s->o, 0);
        s->used = 0;
        s->blocks++;
    }
    ob_u32(s->o, tick - s->last);
    ob_u32(s->o, id);
    ob_u32(s->o, ev);
    s->last = tick;
    s->used += EVENT_BYTES;
    s->events++;
}

static int convert(track_t *tr, int ntrk, stream_t *s, mds_stats_t *st, tool_err err)
{
    uint32_t stale = 0;       /* third byte left over from the last message */
    int      i, k;

    for (;;) {
        track_t *t = NULL;
        int      status;
        for (i = 0; i < ntrk; i++)
            if (!tr[i].done && (t == NULL || tr[i].tick < t->tick)) t = &tr[i];
        if (t == NULL) return 0;
        i = (int)(t - tr);
        if (t->p >= t->end) return tool_fail(err, "track %d ends inside an event", i);
        status = *t->p;
        if (status & 0x80) t->p++;
        else status = t->status;
        if (status < 0x80) return tool_fail(err, "track %d: data byte without a status byte", i);
        if (status < 0xf0) {
            int      len = data_len(status);
            uint32_t b[2] = { 0, 0 };
            t->status = (uint8_t)status;
            if (t->end - t->p < len) return tool_fail(err, "track %d ends inside an event", i);
            for (k = 0; k < len; k++) {
                b[k] = *t->p++;
                if (b[k] & 0x80) return tool_fail(err, "track %d: status byte inside a message", i);
            }
            /* The original reuses one message buffer, so a two-byte message
             * carries the third byte of the message before it. Harmless to
             * play, and needed to match its output. */
            if (len == 2) stale = b[1];
            put_event(s, t->tick, 0, (uint32_t)status | b[0] << 8 | stale << 16);
        } else if (status == 0xff || status == 0xf0 || status == 0xf7) {
            int      type = -1;
            uint32_t len;
            t->status = 0;                      /* these cancel running status */
            if (status == 0xff) {
                if (t->p >= t->end) return tool_fail(err, "track %d ends inside an event", i);
                type = *t->p++;
            }
            if (get_vlq(t, &len) != 0 || len > (size_t)(t->end - t->p))
                return tool_fail(err, "track %d ends inside an event", i);
            if (type == 0x51) {
                uint32_t us;
                if (len != 3) return tool_fail(err, "track %d: tempo event of %u bytes", i, len);
                us = (uint32_t)t->p[0] << 16 | rd16be(t->p + 1);
                if (us == 0) return tool_fail(err, "track %d: zero tempo", i);
                put_event(s, t->tick, 0xffffffffu, TEMPO_EVENT | us);
            } else if (type == 0x2f) {
                t->done = 1;
                continue;
            } else if (type < 0) {
                st->dropped_sysex++;
            } else {
                st->dropped_meta++;
            }
            t->p += len;
        } else {
            return tool_fail(err, "track %d: status byte %02x is not allowed in a file", i, status);
        }
        if (advance(t) != 0) return tool_fail(err, "track %d: bad delta time", i);
    }
}

int mds_from_midi(const uint8_t *d, size_t n, outbuf_t *out, mds_stats_t *st, tool_err err)
{
    uint32_t hdr, fmt, ntrk, div, i, found = 0;
    size_t   p, base = out->n, data_at, count_at;
    track_t *tr;
    stream_t s;

    memset(st, 0, sizeof *st);
    /* RIFF-wrapped MIDI is the same file inside one chunk. */
    if (n >= 20 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "RMIDdata", 8) == 0) {
        size_t len = rd32(d + 16);
        d += 20;
        n = len < n - 20 ? len : n - 20;
    }
    if (n < 14 || memcmp(d, "MThd", 4) != 0) return tool_fail(err, "not a Standard MIDI File");
    hdr = rd32be(d + 4);
    fmt = rd16be(d + 8);
    ntrk = rd16be(d + 10);
    div = rd16be(d + 12);
    if (hdr < 6 || hdr > n - 8) return tool_fail(err, "bad MThd length %u", hdr);
    if (fmt > 1) return tool_fail(err, "MIDI format %u is not supported (0 and 1 are)", fmt);
    if (div == 0 || (div & 0x8000u)) return tool_fail(err, "only ticks-per-quarter timing is supported");
    if (ntrk == 0) return tool_fail(err, "the file has no track");
    tr = (track_t *)calloc(ntrk, sizeof *tr);
    if (tr == NULL) return tool_fail(err, "out of memory");
    for (p = 8 + (size_t)hdr; found < ntrk && n - p >= 8; ) {
        uint32_t len = rd32be(d + p + 4);
        if (len > n - p - 8) break;
        if (memcmp(d + p, "MTrk", 4) == 0) {
            tr[found].p = d + p + 8;
            tr[found].end = d + p + 8 + len;
            if (advance(&tr[found]) != 0) { free(tr); return tool_fail(err, "track %u: bad delta time", found); }
            found++;
        }
        p += 8 + (size_t)len;
    }
    if (found < ntrk) {
        free(tr);
        return tool_fail(err, "%u tracks are declared, %u are complete", ntrk, found);
    }

    ob_put(out, "RIFF", 4);
    ob_u32(out, 0);
    ob_put(out, "MIDSfmt ", 8);
    ob_u32(out, 12);
    ob_u32(out, div);
    ob_u32(out, BLOCK_MAX);
    ob_u32(out, 0);
    ob_put(out, "data", 4);
    data_at = out->n;
    ob_u32(out, 0);
    count_at = out->n;
    ob_u32(out, 0);
    memset(&s, 0, sizeof s);
    s.o = out;
    i = (uint32_t)convert(tr, (int)ntrk, &s, st, err);
    free(tr);
    if (i != 0) return -1;
    if (s.events == 0) return tool_fail(err, "the file plays nothing");
    ob_patch32(out, s.size_at, s.used);
    ob_patch32(out, count_at, s.blocks);
    ob_patch32(out, data_at, (uint32_t)(out->n - data_at - 4));
    ob_patch32(out, base + 4, (uint32_t)(out->n - base - 8));
    st->events = s.events;
    st->blocks = s.blocks;
    st->ticks = s.last;
    return out->oom ? tool_fail(err, "out of memory") : 0;
}

static void put_vlq(outbuf_t *o, uint32_t v)
{
    int sh;
    for (sh = 21; sh > 0; sh -= 7) if (v >> sh) ob_u8(o, (v >> sh & 0x7f) | 0x80);
    ob_u8(o, v & 0x7f);
}

int mds_to_midi(const uint8_t *d, size_t n, outbuf_t *out, tool_err err)
{
    uint32_t div = 0, flags = 0, blocks, b, i;
    size_t   p = 12, q, end = 0, data = 0, len_at;

    if (n < 12 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "MIDS", 4) != 0)
        return tool_fail(err, "not a RIFF 'MIDS' file");
    while (n - p >= 8) {
        uint32_t len = rd32(d + p + 4);
        if (len > n - p - 8) return tool_fail(err, "a chunk runs past the end of the file");
        if (memcmp(d + p, "fmt ", 4) == 0 && len >= 12) {
            div = rd32(d + p + 8);
            flags = rd32(d + p + 16);
        } else if (memcmp(d + p, "data", 4) == 0 && data == 0) {
            data = p + 8;
            end = data + len;
        }
        p += 8 + (size_t)len;
        if ((len & 1u) && p < n) p++;
    }
    if (div == 0 || div > 0x7fff || data == 0 || end - data < 4)
        return tool_fail(err, "no usable 'fmt ' and 'data' chunks");
    if (flags & 1u) return tool_fail(err, "compressed streams are not supported, by the game either");
    ob_put(out, "MThd\0\0\0\6\0\0\0\1", 12);
    ob_u8(out, div >> 8);
    ob_u8(out, div);
    ob_put(out, "MTrk", 4);
    len_at = out->n;
    ob_u32(out, 0);
    blocks = rd32(d + data);
    q = data + 4;
    for (b = 0; b < blocks; b++) {
        size_t   stop;
        if (end - q < 8 || rd32(d + q + 4) > end - q - 8)
            return tool_fail(err, "block %u runs past the data", b);
        stop = q + 8 + rd32(d + q + 4);
        q += 8;
        while (q < stop) {
            uint32_t delta, ev;
            if (stop - q < EVENT_BYTES) return tool_fail(err, "block %u ends inside an event", b);
            delta = rd32(d + q);
            ev = rd32(d + q + 8);
            q += EVENT_BYTES;
            if (delta > 0x0fffffffu) return tool_fail(err, "block %u: delta %u is too long for MIDI", b, delta);
            put_vlq(out, delta);
            if ((ev & 0xff000000u) == TEMPO_EVENT) {
                ob_put(out, "\xff\x51\x03", 3);
                ob_u8(out, ev >> 16); ob_u8(out, ev >> 8); ob_u8(out, ev);
            } else if (ev >> 24 == 0 && (ev & 0xff) >= 0x80 && (ev & 0xff) < 0xf0) {
                ob_u8(out, ev);
                ob_u8(out, ev >> 8 & 0x7f);
                if (data_len((int)(ev & 0xff)) == 2) ob_u8(out, ev >> 16 & 0x7f);
            } else {
                return tool_fail(err, "block %u: event %08x has no MIDI file form", b, ev);
            }
        }
    }
    ob_put(out, "\0\xff\x2f\0", 4);
    if (out->oom) return tool_fail(err, "out of memory");
    i = (uint32_t)(out->n - len_at - 4);
    out->p[len_at] = (uint8_t)(i >> 24); out->p[len_at + 1] = (uint8_t)(i >> 16);
    out->p[len_at + 2] = (uint8_t)(i >> 8); out->p[len_at + 3] = (uint8_t)i;
    return 0;
}
