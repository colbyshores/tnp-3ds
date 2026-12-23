/* seqman.c — see seqman.h.
 * Provenance: spec-derived for .SEQ (seq.md); the text form is original. */
#include "seqman.h"

#include "formats.h"

#include <stdlib.h>
#include <string.h>

#define NAME_MAX_LEN 63

/* A table of names; the text form refers to a record by name when the name
 * finds it, else by @index. */
typedef struct {
    char   **v;
    int      n, cap;
} names_t;

static void names_free(names_t *t)
{
    int i;
    for (i = 0; i < t->n; i++) free(t->v[i]);
    free(t->v);
    memset(t, 0, sizeof *t);
}

static int names_add(names_t *t, const char *s)
{
    size_t len = strlen(s) + 1;
    if (t->n == t->cap) {
        int    cap = t->cap ? t->cap * 2 : 64;
        char **v = (char **)realloc(t->v, (size_t)cap * sizeof *v);
        if (v == NULL) return -1;
        t->v = v;
        t->cap = cap;
    }
    if ((t->v[t->n] = (char *)malloc(len)) == NULL) return -1;
    memcpy(t->v[t->n++], s, len);
    return 0;
}

static int names_find(const names_t *t, const char *s)
{
    int i;
    for (i = 0; i < t->n; i++) if (str_ieq(t->v[i], s)) return i;
    return -1;
}

static int name_ok(const char *s)
{
    size_t i;
    for (i = 0; s[i]; i++)
        if ((unsigned char)s[i] < 32 || s[i] == '"' || i >= NAME_MAX_LEN) return 0;
    return i > 0;
}

/* --- binary to text ------------------------------------------------------- */

static void put_ref(outbuf_t *o, const names_t *t, int i)
{
    if (names_find(t, t->v[i]) == i) ob_printf(o, "\"%s\"", t->v[i]);
    else ob_printf(o, "@%d", i);
}

static int seq_text(const uint8_t *d, size_t n, names_t *snd, names_t *sfd,
                    outbuf_t *o, tool_err err)
{
    fmt_result_t r;
    size_t       p;
    const uint8_t *fr;
    int32_t      i, count, frames, expect = 0;

    /* The validator proves that every string ends and every index is in range,
     * and that the chains visit each frame exactly once. */
    if (seq_validate(d, n, &r) != 0) return tool_fail(err, "%.250s", r.msg);

    ob_printf(o, "seq %d\n\n# sound \"name\" priority instances flags(1 = loop)\n", rds32(d + 4));
    p = rd32(d + 0x08);
    for (i = 0, count = rds32(d + 0x0c); i < count; i++) {
        const char *s = (const char *)d + p;
        p += strlen(s) + 1;
        if (!name_ok(s)) return tool_fail(err, "sound %d has a name text cannot hold", i);
        if (names_add(snd, s) != 0) return tool_fail(err, "out of memory");
        ob_printf(o, "sound \"%s\" %d %d %d\n", s, d[p], d[p + 1], d[p + 2]);
        p += 3;
    }
    ob_printf(o, "\n");
    p = rd32(d + 0x14);
    for (i = 0, count = rds32(d + 0x18); i < count; i++) {
        const char *s = (const char *)d + p;
        p += strlen(s) + 1;
        if (!name_ok(s)) return tool_fail(err, "sheet %d has a name text cannot hold", i);
        if (names_add(sfd, s) != 0) return tool_fail(err, "out of memory");
        ob_printf(o, "sheet \"%s\"\n", s);
    }
    ob_printf(o, "\n# frame sheet frame-number seconds [sound S] [flags F] [type T]\n");
    p = rd32(d + 0x20);
    fr = d + rd32(d + 0x2c);
    frames = rds32(d + 0x30);
    for (i = 0, count = rds32(d + 0x24); i < count; i++) {
        const char *s = (const char *)d + p;
        int32_t     start, at, last;
        p += strlen(s) + 1;
        start = rds32(d + p);
        p += 4;
        if (!name_ok(s)) return tool_fail(err, "animation %d has a name text cannot hold", i);
        if (start != expect)
            return tool_fail(err, "animation \"%s\" starts at frame %d where the text form expects %d",
                             s, start, expect);
        for (last = start; last + 1 < frames && rds32(fr + 24 * (size_t)last + 12) == last + 1; last++) {}
        at = rds32(fr + 24 * (size_t)last + 12);
        /* The engine stops at any link below 1, so 0 ends a chain too, even
         * where it leads back to the chain's own start. */
        if (at > 0 && at != start)
            return tool_fail(err, "animation \"%s\" continues at frame %d; the text form holds only "
                             "'once' and 'loop'", s, at);
        ob_printf(o, "anim \"%s\" %s\n", s, at == -1 ? "once" : at == 0 ? "once 0" : "loop");
        for (at = start; at <= last; at++) {
            const uint8_t *q = fr + 24 * (size_t)at;
            int32_t sheet = rds32(q), sound = rds32(q + 8);
            uint32_t flags = rd16(q + 20), type = rd16(q + 22);
            ob_printf(o, "  frame ");
            if (sheet == -1) ob_printf(o, "default");
            else put_ref(o, sfd, sheet);
            ob_printf(o, " %d %.9g", rds32(q + 4), (double)rdf32(q + 16));
            if (sound != -1) { ob_printf(o, " sound "); put_ref(o, snd, sound); }
            if (flags) ob_printf(o, " flags 0x%x", flags);
            if (type) ob_printf(o, " type %u", type);
            ob_printf(o, "\n");
        }
        expect = last + 1;
    }
    if (expect != frames) return tool_fail(err, "%d frames belong to no animation", frames - expect);
    return o->oom ? tool_fail(err, "out of memory") : 0;
}

int seq_to_text(const uint8_t *d, size_t n, outbuf_t *out, tool_err err)
{
    names_t snd = { 0 }, sfd = { 0 };
    int r = seq_text(d, n, &snd, &sfd, out, err);
    names_free(&snd);
    names_free(&sfd);
    return r;
}

/* --- text to binary ------------------------------------------------------- */

typedef struct {
    names_t  snd, sfd, anim;
    outbuf_t bsnd, bsfd, bframe, banim;
    int32_t  frames, start;          /* start of the open animation */
    int      open;
    int32_t  end;                    /* link of the open animation's last frame */
} build_t;

static int get_ref(const names_t *t, const lexer_t *lx, int k, const char *what,
                   int32_t *out, tool_err err)
{
    const char *s = lx->tok[k];
    if (!lx->quoted[k] && s[0] == '@') {
        if (parse_i32(s + 1, 0, t->n - 1, out) != 0)
            return tool_fail(err, "line %d: no %s number '%.60s'", lx->line, what, s + 1);
        return 0;
    }
    if ((*out = names_find(t, s)) < 0)
        return tool_fail(err, "line %d: no %s named '%.60s'", lx->line, what, s);
    return 0;
}

static int close_anim(build_t *b, int line, tool_err err)
{
    if (!b->open) return 0;
    if (b->frames == b->start) return tool_fail(err, "line %d: the animation before this has no frame", line);
    ob_patch32(&b->bframe, 24 * (size_t)(b->frames - 1) + 12,
               (uint32_t)b->end);
    b->open = 0;
    return 0;
}

static int need_name(const lexer_t *lx, tool_err err)
{
    if (lx->n < 2 || !name_ok(lx->tok[1]))
        return tool_fail(err, "line %d: a name of 1 to %d plain characters is needed", lx->line, NAME_MAX_LEN);
    return 0;
}

static int seq_line(build_t *b, const lexer_t *lx, tool_err err)
{
    const char *kw = lx->tok[0];
    int32_t     v[3];
    int         i;

    if (strcmp(kw, "sound") == 0) {
        if (need_name(lx, err) != 0) return -1;
        if (lx->n != 5) return tool_fail(err, "line %d: sound \"name\" priority instances flags", lx->line);
        for (i = 0; i < 3; i++)
            if (parse_i32(lx->tok[2 + i], 0, 255, &v[i]) != 0)
                return tool_fail(err, "line %d: '%.60s' is not 0..255", lx->line, lx->tok[2 + i]);
        if (names_add(&b->snd, lx->tok[1]) != 0) return tool_fail(err, "out of memory");
        ob_put(&b->bsnd, lx->tok[1], strlen(lx->tok[1]) + 1);
        for (i = 0; i < 3; i++) ob_u8(&b->bsnd, (uint32_t)v[i]);
        return 0;
    }
    if (strcmp(kw, "sheet") == 0) {
        if (need_name(lx, err) != 0) return -1;
        if (lx->n != 2) return tool_fail(err, "line %d: sheet \"name\"", lx->line);
        if (names_add(&b->sfd, lx->tok[1]) != 0) return tool_fail(err, "out of memory");
        ob_put(&b->bsfd, lx->tok[1], strlen(lx->tok[1]) + 1);
        return 0;
    }
    if (strcmp(kw, "anim") == 0) {
        int loop = lx->n == 3 && strcmp(lx->tok[2], "loop") == 0;
        int zero = lx->n == 4 && strcmp(lx->tok[3], "0") == 0;
        if (close_anim(b, lx->line, err) != 0 || need_name(lx, err) != 0) return -1;
        if (!loop && ((lx->n != 3 && !zero) || strcmp(lx->tok[2], "once") != 0))
            return tool_fail(err, "line %d: anim \"name\" once|loop", lx->line);
        if (loop && b->frames == 0)
            return tool_fail(err, "line %d: the first animation cannot loop, a link to frame 0 ends it", lx->line);
        if (names_find(&b->anim, lx->tok[1]) >= 0)
            return tool_fail(err, "line %d: animation \"%.63s\" is defined twice", lx->line, lx->tok[1]);
        if (names_add(&b->anim, lx->tok[1]) != 0) return tool_fail(err, "out of memory");
        ob_put(&b->banim, lx->tok[1], strlen(lx->tok[1]) + 1);
        ob_u32(&b->banim, (uint32_t)b->frames);
        b->start = b->frames;
        b->end = loop ? b->frames : zero ? 0 : -1;
        b->open = 1;
        return 0;
    }
    if (strcmp(kw, "frame") == 0) {
        int32_t sheet = -1, num, sound = -1, flags = 0, type = 0;
        float   dur;
        if (!b->open) return tool_fail(err, "line %d: frame outside an animation", lx->line);
        if (lx->n < 4 || (lx->n & 1) != 0)
            return tool_fail(err, "line %d: frame sheet number seconds [sound S] [flags F] [type T]", lx->line);
        if ((lx->quoted[1] || strcmp(lx->tok[1], "default") != 0) &&
            get_ref(&b->sfd, lx, 1, "sheet", &sheet, err) != 0)
            return -1;
        if (parse_i32(lx->tok[2], 0, 32767, &num) != 0)
            return tool_fail(err, "line %d: bad frame number '%.60s'", lx->line, lx->tok[2]);
        if (parse_f32(lx->tok[3], &dur) != 0 || dur < 0.0f)
            return tool_fail(err, "line %d: bad duration '%.60s'", lx->line, lx->tok[3]);
        for (i = 4; i < lx->n; i += 2) {
            const char *k = lx->tok[i];
            if (strcmp(k, "sound") == 0) {
                if (get_ref(&b->snd, lx, i + 1, "sound", &sound, err) != 0) return -1;
            } else if (strcmp(k, "flags") == 0 || strcmp(k, "type") == 0) {
                if (parse_i32(lx->tok[i + 1], 0, 0xffff, k[0] == 'f' ? &flags : &type) != 0)
                    return tool_fail(err, "line %d: '%.60s' is not 0..0xffff", lx->line, lx->tok[i + 1]);
            } else {
                return tool_fail(err, "line %d: unknown option '%.60s'", lx->line, k);
            }
        }
        ob_u32(&b->bframe, (uint32_t)sheet);
        ob_u32(&b->bframe, (uint32_t)num);
        ob_u32(&b->bframe, (uint32_t)sound);
        b->frames++;
        ob_u32(&b->bframe, (uint32_t)b->frames);        /* next; the last is patched */
        ob_f32(&b->bframe, dur);
        ob_u16(&b->bframe, (uint32_t)flags);
        ob_u16(&b->bframe, (uint32_t)type);
        return 0;
    }
    return tool_fail(err, "line %d: unknown word '%.60s'", lx->line, kw);
}

int seq_from_text(const char *text, size_t len, outbuf_t *out, tool_err err)
{
    build_t b;
    lexer_t lx;
    int     r, first = 1;

    memset(&b, 0, sizeof b);
    lex_init(&lx, text, len);
    while ((r = lex_line(&lx, err)) == 1) {
        if (first) {
            if (lx.n != 2 || strcmp(lx.tok[0], "seq") != 0 || strcmp(lx.tok[1], "4") != 0) {
                r = tool_fail(err, "line %d: the file must start with 'seq 4'", lx.line);
                break;
            }
            first = 0;
        } else if (seq_line(&b, &lx, err) != 0) {
            r = -1;
            break;
        }
    }
    if (r == 0) r = close_anim(&b, lx.line, err);
    if (r == 0 && b.anim.n == 0) r = tool_fail(err, "no animation is defined");
    if (r == 0) {
        size_t at = 52;
        ob_put(out, ".seq", 4);
        ob_u32(out, 4);
        ob_u32(out, (uint32_t)at); ob_u32(out, (uint32_t)b.snd.n); ob_u32(out, (uint32_t)b.bsnd.n);
        at += b.bsnd.n;
        ob_u32(out, (uint32_t)at); ob_u32(out, (uint32_t)b.sfd.n); ob_u32(out, (uint32_t)b.bsfd.n);
        at += b.bsfd.n;
        ob_u32(out, (uint32_t)(at + b.bframe.n)); ob_u32(out, (uint32_t)b.anim.n);
        ob_u32(out, (uint32_t)b.banim.n);
        ob_u32(out, (uint32_t)at); ob_u32(out, (uint32_t)b.frames);
        ob_put(out, b.bsnd.p, b.bsnd.n);
        ob_put(out, b.bsfd.p, b.bsfd.n);
        ob_put(out, b.bframe.p, b.bframe.n);
        ob_put(out, b.banim.p, b.banim.n);
        if (out->oom || b.bsnd.oom || b.bsfd.oom || b.bframe.oom || b.banim.oom)
            r = tool_fail(err, "out of memory");
    }
    names_free(&b.snd); names_free(&b.sfd); names_free(&b.anim);
    ob_free(&b.bsnd); ob_free(&b.bsfd); ob_free(&b.bframe); ob_free(&b.banim);
    return r;
}
