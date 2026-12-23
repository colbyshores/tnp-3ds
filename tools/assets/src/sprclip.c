/* sprclip.c — see sprclip.h.
 * Provenance: spec-derived, see sprclip.h. */
#include "sprclip.h"

#include "formats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARK 255

void sfd_free(sfd_t *s)
{
    int i;
    for (i = 0; i < s->n; i++) free(s->f[i].px);
    free(s->f);
    memset(s, 0, sizeof *s);
}

static sfd_frame_t *sfd_new_frame(sfd_t *s, int w, int h, tool_err err)
{
    sfd_frame_t *f;
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 16;
        f = (sfd_frame_t *)realloc(s->f, (size_t)cap * sizeof *f);
        if (f == NULL) { tool_fail(err, "out of memory"); return NULL; }
        s->f = f;
        s->cap = cap;
    }
    f = &s->f[s->n];
    memset(f, 0, sizeof *f);
    f->w = w;
    f->h = h;
    f->px = (uint8_t *)malloc((size_t)w * (size_t)h + 1);
    if (f->px == NULL) { tool_fail(err, "out of memory"); return NULL; }
    s->n++;
    return f;
}

static int row_clear(const image_t *im, int x0, int x1, int y)
{
    const uint8_t *r = im->idx + (size_t)y * (size_t)im->w;
    for (; x0 < x1; x0++) if (r[x0] != 0) return 0;
    return 1;
}

static int col_clear(const image_t *im, int x, int y0, int y1)
{
    for (; y0 < y1; y0++)
        if (im->idx[(size_t)y0 * (size_t)im->w + (size_t)x] != 0) return 0;
    return 1;
}

int sfd_add(sfd_t *s, const image_t *im, int x, int y, int w, int h,
            int ox, int oy, int trim, tool_err err)
{
    int x0 = x, y0 = y, x1, y1, i;
    sfd_frame_t *f;

    if (x < 0 || y < 0 || w < 0 || h < 0 || (trim && (w == 0 || h == 0)) || w > im->w - x || h > im->h - y)
        return tool_fail(err, "frame %d,%d %dx%d is outside the %dx%d image", x, y, w, h, im->w, im->h);
    x1 = x + w;
    y1 = y + h;
    if (trim) {
        while (x0 < x1 && col_clear(im, x0, y0, y1)) x0++;
        if (x0 == x1) {
            x0 = x1 - 1;
            y0 = y1 - 1;
        } else {
            while (col_clear(im, x1 - 1, y0, y1)) x1--;
            while (row_clear(im, x0, x1, y0)) y0++;
            while (row_clear(im, x0, x1, y1 - 1)) y1--;
        }
    }
    ox -= x0 - x;
    oy -= y0 - y;
    if (ox < -32768 || ox > 32767 || oy < -32768 || oy > 32767)
        return tool_fail(err, "frame origin %d,%d does not fit 16 bits", ox, oy);
    f = sfd_new_frame(s, x1 - x0, y1 - y0, err);
    if (f == NULL) return -1;
    f->ox = ox;
    f->oy = oy;
    for (i = 0; i < f->h; i++)
        memcpy(f->px + (size_t)i * (size_t)f->w,
               im->idx + (size_t)(y0 + i) * (size_t)im->w + (size_t)x0, (size_t)f->w);
    return 0;
}

static int dot(const image_t *im, int x, int y)
{
    return x >= 0 && y >= 0 && x < im->w && y < im->h &&
           im->idx[(size_t)y * (size_t)im->w + (size_t)x] == MARK;
}

int sfd_add_marked(sfd_t *s, const image_t *im, tool_err err)
{
    int x, y;
    for (y = 0; y < im->h; y++) {
        for (x = 0; x < im->w; x++) {
            int b, r, i, ax = -1, ay = -1, many = 0;
            if (!dot(im, x, y) || !dot(im, x, y + 1) || !dot(im, x + 1, y)) continue;
            for (b = y + 1; dot(im, x, b + 1); b++) {}
            for (r = x + 1; dot(im, r + 1, y); r++) {}
            if (b - y < 2 || r - x < 2) continue;
            for (i = x; i <= r && dot(im, i, b); i++) {}
            if (i <= r) continue;
            for (i = y; i <= b && dot(im, r, i); i++) {}
            if (i <= b) continue;
            for (i = x; i <= r; i++) if (dot(im, i, b + 1)) { many += ax >= 0; ax = i; }
            for (i = y; i <= b; i++) if (dot(im, r + 1, i)) { many += ay >= 0; ay = i; }
            if (many) return tool_fail(err, "the box at %d,%d has more than one origin mark on a side", x, y);
            if (ax < 0) return tool_fail(err, "the box at %d,%d has no x-origin mark below it", x, y);
            if (ay < 0) return tool_fail(err, "the box at %d,%d has no y-origin mark at its right", x, y);
            return sfd_add(s, im, x + 1, y + 1, r - x - 1, b - y - 1, ax - x - 1, ay - y - 1, 1, err);
        }
    }
    return tool_fail(err, "no frame box in colour %d", MARK);
}

int sfd_encode(const sfd_t *s, outbuf_t *o, tool_err err)
{
    size_t at;
    int    i;
    if (s->n <= 0) return tool_fail(err, "a sprite file needs at least one frame");
    at = 4 + 4 * (size_t)s->n;
    ob_u32(o, (uint32_t)s->n);
    for (i = 0; i < s->n; i++) {
        const sfd_frame_t *f = &s->f[i];
        if (f->w < 0 || f->h < 0 || f->w > 32767 || f->h > 32767)
            return tool_fail(err, "frame %d is %dx%d, over the 16-bit limit", i, f->w, f->h);
        if (at > 0x7fffffff) return tool_fail(err, "the sprite file passes 2 GB");
        ob_u32(o, (uint32_t)at);
        at += 8 + (size_t)f->w * (size_t)f->h;
    }
    for (i = 0; i < s->n; i++) {
        const sfd_frame_t *f = &s->f[i];
        ob_u16(o, (uint32_t)f->w);
        ob_u16(o, (uint32_t)f->h);
        ob_u16(o, (uint32_t)f->ox);
        ob_u16(o, (uint32_t)f->oy);
        ob_put(o, f->px, (size_t)f->w * (size_t)f->h);
    }
    return o->oom ? tool_fail(err, "out of memory") : 0;
}

int sfd_decode(const uint8_t *d, size_t n, sfd_t *s, tool_err err)
{
    fmt_result_t r;
    int i, count;
    memset(s, 0, sizeof *s);
    if (sfd_validate(d, n, &r) != 0) return tool_fail(err, "%.250s", r.msg);
    count = rds32(d);
    for (i = 0; i < count; i++) {
        const uint8_t *q = d + rd32(d + 4 + 4 * (size_t)i);
        sfd_frame_t *f = sfd_new_frame(s, rds16(q), rds16(q + 2), err);
        if (f == NULL) { sfd_free(s); return -1; }
        f->ox = rds16(q + 4);
        f->oy = rds16(q + 6);
        memcpy(f->px, q + 8, (size_t)f->w * (size_t)f->h);
    }
    return 0;
}

/* --- clip description ----------------------------------------------------- */

int sfd_image_file(void *user, const char *name, image_t *im, tool_err err)
{
    const char *dir = (const char *)user;
    char path[1200];
    int  whole = name[0] == '/' || name[0] == '\\' || (name[0] && name[1] == ':') || dir == NULL || dir[0] == '\0';
    if (snprintf(path, sizeof path, "%s%s%s", whole ? "" : dir, whole ? "" : "/", name) >= (int)sizeof path)
        return tool_fail(err, "the image path is too long");
    return image_load(path, im, err);
}

int sfd_from_script(const char *text, size_t len, sfd_image_fn load, void *user,
                    const uint8_t pal[PAL_BYTES], int keep, long key,
                    sfd_t *out, tool_err err)
{
    lexer_t  lx;
    image_t  im;
    tool_err why;
    int      r, have = 0;

    memset(out, 0, sizeof *out);
    memset(&im, 0, sizeof im);
    lex_init(&lx, text, len);
    while ((r = lex_line(&lx, err)) == 1) {
        if (strcmp(lx.tok[0], "image") == 0 && lx.n == 2) {
            image_free(&im);
            have = 0;
            if (load(user, lx.tok[1], &im, why) != 0 || image_to_palette(&im, pal, keep, key, why) != 0) {
                r = tool_fail(err, "line %d: %.220s", lx.line, why);
                break;
            }
            have = 1;
        } else if (strcmp(lx.tok[0], "frame") == 0 && (lx.n == 7 || lx.n == 8)) {
            int32_t v[6];
            int     i, trim = 1;
            for (i = 0; i < 6; i++)
                if (parse_i32(lx.tok[i + 1], -32768, 32767, &v[i]) != 0) break;
            if (i < 6) { r = tool_fail(err, "line %d: bad number '%.60s'", lx.line, lx.tok[i + 1]); break; }
            if (lx.n == 8) {
                if (strcmp(lx.tok[7], "notrim") != 0) {
                    r = tool_fail(err, "line %d: unknown option '%.60s'", lx.line, lx.tok[7]);
                    break;
                }
                trim = 0;
            }
            if (!have) { r = tool_fail(err, "line %d: frame before any image", lx.line); break; }
            if (sfd_add(out, &im, v[0], v[1], v[2], v[3], v[4], v[5], trim, why) != 0) {
                r = tool_fail(err, "line %d: %.220s", lx.line, why);
                break;
            }
        } else if (strcmp(lx.tok[0], "marked") == 0 && lx.n == 1) {
            if (!have) { r = tool_fail(err, "line %d: marked before any image", lx.line); break; }
            if (sfd_add_marked(out, &im, why) != 0) {
                r = tool_fail(err, "line %d: %.220s", lx.line, why);
                break;
            }
        } else {
            r = tool_fail(err, "line %d: expected 'image FILE', 'frame X Y W H OX OY [notrim]' "
                          "or 'marked'", lx.line);
            break;
        }
    }
    if (r == 0 && out->n == 0) r = tool_fail(err, "the description names no frame");
    image_free(&im);
    if (r != 0) { sfd_free(out); return -1; }
    return 0;
}

int sfd_to_script(const sfd_t *s, const char *image_name, image_t *sheet,
                  outbuf_t *o, tool_err err)
{
    long   maxw = 1, area = 0;
    int    i, x = 0, y = 0, rowh = 0, pass, width;

    memset(sheet, 0, sizeof *sheet);
    for (i = 0; i < s->n; i++) {
        if (s->f[i].w > maxw) maxw = s->f[i].w;
        area += (long)s->f[i].w * s->f[i].h;
    }
    for (width = 64; width < maxw || (long)width * width < area; width *= 2) {}
    if (width > 4096 && maxw <= 4096) width = 4096;
    ob_printf(o, "# %d frame(s): x y width height origin-x origin-y\nimage \"%s\"\n", s->n, image_name);
    for (pass = 0; pass < 2; pass++) {                 /* measure, then place */
        x = y = rowh = 0;
        for (i = 0; i < s->n; i++) {
            const sfd_frame_t *f = &s->f[i];
            int r;
            if (f->w == 0 || f->h == 0) {            /* needs no place */
                if (pass) ob_printf(o, "frame 0 0 %d %d %d %d notrim\n", f->w, f->h, f->ox, f->oy);
                if (f->h > rowh) rowh = f->h;
                continue;
            }
            if (x + f->w > width) { x = 0; y += rowh; rowh = 0; }
            if (pass) {
                for (r = 0; r < f->h; r++)
                    memcpy(sheet->idx + (size_t)(y + r) * (size_t)width + (size_t)x,
                           f->px + (size_t)r * (size_t)f->w, (size_t)f->w);
                ob_printf(o, "frame %d %d %d %d %d %d notrim\n", x, y, f->w, f->h, f->ox, f->oy);
            }
            x += f->w;
            if (f->h > rowh) rowh = f->h;
        }
        if (!pass) {
            sheet->w = width;
            sheet->h = y + rowh > 0 ? y + rowh : 1;
            if (width > 8192 || sheet->h > 8192) return tool_fail(err, "the frames do not fit one sheet");
            sheet->idx = (uint8_t *)calloc((size_t)width * (size_t)sheet->h, 1);
            if (sheet->idx == NULL) return tool_fail(err, "out of memory");
        }
    }
    return o->oom ? tool_fail(err, "out of memory") : 0;
}
