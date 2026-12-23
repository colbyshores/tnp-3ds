/* assettool.c — command line for the authoring tools. Every path is an
 * argument; `assettool` with no argument prints the list.
 * Provenance: original. */
#include "bsp.h"
#include "common.h"
#include "facify.h"
#include "image.h"
#include "level.h"
#include "mid2strm.h"
#include "mipgen.h"
#include "seqman.h"
#include "sprclip.h"
#include "vpk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *pal;            /* -p FILE                 */
    long        key;            /* -k RRGGBB, -1 for none  */
    int         keep;           /* --keep                  */
    int         level;          /* --level N               */
    int         verbose;        /* -v                      */
    const char *mip[4];         /* --mip1 .. --mip3 FILE   */
    bsp_opts_t    bsp;          /* --keep-down, -b         */
    facify_opts_t light;        /* -l N, -L N, -f X, -i    */
    int         n;
    const char *arg[8];
} opts_t;

static int usage(void)
{
    fputs(
"assettool — content authoring for the Take No Prisoners data formats\n\n"
"  mipgen    [-p PAL] [-k RRGGBB] [--keep] [--mipN IMG] IMAGE OUT.TEX\n"
"  tex2img   -p PAL [--level N] IN.TEX OUT.BMP|OUT.PCX\n"
"  sprclip   -p PAL [-k RRGGBB] [--keep] CLIP.TXT OUT.SFD\n"
"  sfd2img   -p PAL IN.SFD OUT.BMP|OUT.PCX OUT.TXT\n"
"  txt2seq   IN.TXT OUT.SEQ\n"
"  seq2txt   IN.SEQ OUT.TXT\n"
"  mid2strm  IN.MID OUT.MDS\n"
"  strm2mid  IN.MDS OUT.MID\n"
"  level     [options of bsp and facify] IN.RA1 OUT.VBM    all three steps\n"
"  bsp       [--keep-down] [-b] IN.RA1 OUT.RA2\n"
"  facify    [-i] [-l N] [-L N] [-f X] IN.RA2 OUT.RA3    (writes OUT.RB3 too)\n"
"  bspbin    IN.RA3 OUT.VBM    (reads IN.RB3 beside it)\n"
"  vbm2ra3   IN.VBM OUT.RA3    (writes OUT.RB3 beside it)\n"
"  verify    [-p PAL] [-v] PACK.VPK     decode and re-encode everything in a pack\n\n"
"IMAGE is BMP, PCX or TGA. PAL is the 768-byte game palette (VAMPIRE.PAL).\n"
"-k makes one colour transparent; --keep takes palette indices as they are.\n", stderr);
    return 2;
}

static int parse_opts(int argc, char **argv, opts_t *o)
{
    int i;
    memset(o, 0, sizeof *o);
    o->key = -1;
    o->light.max_samples = 1000;
    o->light.scale = 512.0f;
    for (i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--keep") == 0) { o->keep = 1; continue; }
        if (strcmp(a, "-v") == 0) { o->verbose = 1; continue; }
        if (strcmp(a, "-b") == 0) { o->bsp.balance = 1; continue; }
        if (strcmp(a, "-i") == 0) { o->light.smooth = 1; continue; }
        if (strcmp(a, "--keep-down") == 0) { o->bsp.keep_down = 1; continue; }
        if (a[0] == '-' && a[1] != '\0') {
            int32_t v;
            if (i + 1 >= argc) { fprintf(stderr, "assettool: %s needs a value\n", a); return -1; }
            if (strcmp(a, "-p") == 0) {
                o->pal = argv[++i];
            } else if (strcmp(a, "-k") == 0) {
                char *end;
                o->key = strtol(argv[++i], &end, 16);
                if (*end != '\0' || strlen(argv[i]) != 6 || o->key < 0) {
                    fprintf(stderr, "assettool: -k takes RRGGBB\n");
                    return -1;
                }
            } else if (strcmp(a, "-l") == 0 || strcmp(a, "-L") == 0) {
                if (parse_i32(argv[++i], 64, 65536, &v) != 0) {
                    fprintf(stderr, "assettool: %s takes 64..65536\n", a);
                    return -1;
                }
                *(a[1] == 'l' ? &o->light.max_samples : &o->light.max_floor) = v;
            } else if (strcmp(a, "-f") == 0) {
                if (parse_f32(argv[++i], &o->light.scale) != 0 || o->light.scale <= 0.0f) {
                    fprintf(stderr, "assettool: -f takes a positive number\n");
                    return -1;
                }
            } else if (strcmp(a, "--level") == 0) {
                if (parse_i32(argv[++i], 0, 3, &v) != 0) {
                    fprintf(stderr, "assettool: --level takes 0..3\n");
                    return -1;
                }
                o->level = v;
            } else if (strncmp(a, "--mip", 5) == 0 && a[5] >= '1' && a[5] <= '3' && a[6] == '\0') {
                o->mip[a[5] - '0'] = argv[++i];
            } else {
                fprintf(stderr, "assettool: unknown option %s\n", a);
                return -1;
            }
            continue;
        }
        if (o->n == 8) { fprintf(stderr, "assettool: too many arguments\n"); return -1; }
        o->arg[o->n++] = a;
    }
    return 0;
}

static int need_pal(const opts_t *o, uint8_t pal[PAL_BYTES], tool_err err)
{
    if (o->pal == NULL) return tool_fail(err, "this command needs the game palette: -p VAMPIRE.PAL");
    return pal_load(o->pal, pal, err);
}

static int write_image(const char *path, const uint8_t *idx, int w, int h,
                       const uint8_t pal[PAL_BYTES], tool_err err)
{
    outbuf_t    o = { 0 };
    const char *dot = strrchr(path, '.');
    int r = dot && str_ieq(dot, ".PCX") ? image_encode_pcx(idx, w, h, pal, &o, err)
                                        : image_encode_bmp(idx, w, h, pal, &o, err);
    if (r == 0) r = file_write(path, o.p, o.n, err);
    ob_free(&o);
    return r;
}

/* --- textures ------------------------------------------------------------- */

static int cmd_mipgen(const opts_t *o, tool_err err)
{
    image_t  im[4];
    uint8_t  pal[PAL_BYTES];
    const uint8_t *mips[4] = { NULL, NULL, NULL, NULL };
    outbuf_t out = { 0 };
    int      i, r = -1;

    memset(im, 0, sizeof im);
    if (image_load(o->arg[0], &im[0], err) != 0) goto done;
    if (o->pal) {
        if (pal_load(o->pal, pal, err) != 0) goto done;
    } else if (im[0].idx) {
        memcpy(pal, im[0].pal, PAL_BYTES);    /* as the original: the picture's own */
    } else {
        tool_fail(err, "a true-colour image needs the game palette: -p VAMPIRE.PAL");
        goto done;
    }
    if (image_to_palette(&im[0], pal, o->keep, o->key, err) != 0) goto done;
    for (i = 1; i < 4; i++) {
        if (o->mip[i] == NULL) continue;
        if (image_load(o->mip[i], &im[i], err) != 0 ||
            image_to_palette(&im[i], pal, o->keep, o->key, err) != 0) goto done;
        if (im[i].w != im[0].w >> i || im[i].h != im[0].h >> i) {
            tool_fail(err, "mip %d must be %dx%d, the file is %dx%d", i, im[0].w >> i,
                      im[0].h >> i, im[i].w, im[i].h);
            goto done;
        }
        mips[i] = im[i].idx;
    }
    if (tex_build(im[0].idx, im[0].w, im[0].h, pal, mips, &out, err) != 0) goto done;
    r = file_write(o->arg[1], out.p, out.n, err);
    if (r == 0) printf("%s: %dx%d, %zu bytes\n", o->arg[1], im[0].w, im[0].h, out.n);
done:
    for (i = 0; i < 4; i++) image_free(&im[i]);
    ob_free(&out);
    return r;
}

static int cmd_tex2img(const opts_t *o, tool_err err)
{
    uint8_t *d = NULL, pal[PAL_BYTES];
    size_t   n;
    const uint8_t *mips[4];
    int      w, h, r = -1;
    if (need_pal(o, pal, err) == 0 && file_read(o->arg[0], &d, &n, err) == 0 &&
        tex_open(d, n, &w, &h, mips, err) == 0)
        r = write_image(o->arg[1], mips[o->level], w >> o->level, h >> o->level, pal, err);
    free(d);
    return r;
}

/* --- sprites -------------------------------------------------------------- */

static int cmd_sprclip(const opts_t *o, tool_err err)
{
    uint8_t *txt = NULL, pal[PAL_BYTES];
    size_t   n;
    char     dir[1024];
    char    *cut;
    sfd_t    s = { 0 };
    outbuf_t out = { 0 };
    int      r = -1;

    snprintf(dir, sizeof dir, "%s", o->arg[0]);
    cut = strrchr(dir, '/');
    if (cut == NULL) cut = strrchr(dir, '\\');
    if (cut) *cut = '\0';
    else dir[0] = '\0';
    if (cut == dir) snprintf(dir, sizeof dir, "/.");
    if (need_pal(o, pal, err) == 0 && file_read(o->arg[0], &txt, &n, err) == 0 &&
        sfd_from_script((const char *)txt, n, sfd_image_file, dir, pal, o->keep, o->key, &s, err) == 0 &&
        sfd_encode(&s, &out, err) == 0)
        r = file_write(o->arg[1], out.p, out.n, err);
    if (r == 0) printf("%s: %d frame(s), %zu bytes\n", o->arg[1], s.n, out.n);
    sfd_free(&s);
    ob_free(&out);
    free(txt);
    return r;
}

static int cmd_sfd2img(const opts_t *o, tool_err err)
{
    uint8_t    *d = NULL, pal[PAL_BYTES];
    size_t      n;
    sfd_t       s = { 0 };
    image_t     sheet = { 0 };
    outbuf_t    txt = { 0 };
    const char *base = strrchr(o->arg[1], '/');
    int         r = -1;
    if (need_pal(o, pal, err) == 0 && file_read(o->arg[0], &d, &n, err) == 0 &&
        sfd_decode(d, n, &s, err) == 0 &&
        sfd_to_script(&s, base ? base + 1 : o->arg[1], &sheet, &txt, err) == 0 &&
        write_image(o->arg[1], sheet.idx, sheet.w, sheet.h, pal, err) == 0)
        r = file_write(o->arg[2], txt.p, txt.n, err);
    sfd_free(&s);
    image_free(&sheet);
    ob_free(&txt);
    free(d);
    return r;
}

/* --- plain file to file converters ---------------------------------------- */

typedef int (*convert_fn)(const uint8_t *d, size_t n, outbuf_t *out, tool_err err);

static int conv_txt2seq(const uint8_t *d, size_t n, outbuf_t *out, tool_err err)
{ return seq_from_text((const char *)d, n, out, err); }

static int conv_mid(const uint8_t *d, size_t n, outbuf_t *out, tool_err err)
{
    mds_stats_t st;
    if (mds_from_midi(d, n, out, &st, err) != 0) return -1;
    printf("%u events in %u block(s), %u ticks", st.events, st.blocks, st.ticks);
    if (st.dropped_sysex) printf(", %u SysEx message(s) left out", st.dropped_sysex);
    if (st.dropped_meta) printf(", %u text or signature event(s) left out", st.dropped_meta);
    printf("\n");
    return 0;
}

static int cmd_convert(const opts_t *o, convert_fn fn, tool_err err)
{
    uint8_t *d = NULL;
    size_t   n;
    outbuf_t out = { 0 };
    int      r = -1;
    if (file_read(o->arg[0], &d, &n, err) == 0 && fn(d, n, &out, err) == 0)
        r = file_write(o->arg[1], out.p, out.n, err);
    ob_free(&out);
    free(d);
    return r;
}

/* --- levels --------------------------------------------------------------- */

/* The companion of x.ra3 is x.rb3: the original changes the letter after the
 * last ".r". */
static int bin_path(const char *ra, char *out, size_t cap, tool_err err)
{
    size_t n = strlen(ra);
    if (n + 1 > cap || n < 4 || ra[n - 4] != '.' || (ra[n - 3] | 32) != 'r' || (ra[n - 2] | 32) != 'a')
        return tool_fail(err, "%.180s: the name must end in .ra1, .ra2 or .ra3", ra);
    memcpy(out, ra, n + 1);
    out[n - 2] = ra[n - 2] == 'A' ? 'B' : 'b';
    return 0;
}

static void say_bsp(const bsp_stats_t *s)
{
    printf("bsp: %d triangles read, %d too small, thin or large, %d facing down, %d mappings repaired\n",
           s->read, s->bad, s->down, s->repaired);
    if (s->misnamed) printf("bsp: %d triangles wind against their stated normal; the winding counts\n", s->misnamed);
    printf("bsp: %d cuts, %d triangles out, %d nodes, depth %d, %d planes, %d polyentities\n", s->splits, s->out,
           s->nodes, s->depth, s->planes, s->polyentities);
}

static void say_facify(const facify_stats_t *s)
{
    printf("facify: %d triangles, %d merged faces, %d after cutting, %d dropped, %d vertices added on edges\n",
           s->triangles, s->merged, s->faces, s->dropped, s->added_verts);
    printf("facify: %d lights, %d faces with a light map, %ld samples\n", s->lights, s->lit_faces, s->samples);
}

static int cmd_bsp(const opts_t *o, tool_err err)
{
    uint8_t    *d;
    size_t      n;
    outbuf_t    out = { 0 };
    bsp_stats_t st;
    int         r;
    if (file_read(o->arg[0], &d, &n, err) != 0) return -1;
    r = bsp_build((const char *)d, n, &o->bsp, &out, &st, err);
    if (r == 0) { say_bsp(&st); r = file_write(o->arg[1], out.p, out.n, err); }
    ob_free(&out);
    free(d);
    return r;
}

static int cmd_facify(const opts_t *o, tool_err err)
{
    char           path[1100];
    const char    *base;
    uint8_t       *d;
    size_t         n;
    level_t        lv;
    outbuf_t       txt = { 0 }, bin = { 0 };
    facify_stats_t st;
    int            r;
    if (bin_path(o->arg[1], path, sizeof path, err) != 0 || file_read(o->arg[0], &d, &n, err) != 0) return -1;
    base = strrchr(path, '/');
    r = facify((const char *)d, n, &o->light, &lv, &st, err);
    if (r == 0) {
        say_facify(&st);
        r = ra3_encode(&lv, base ? base + 1 : path, &txt, &bin, err);
        if (r == 0) r = file_write(path, bin.p, bin.n, err);
        if (r == 0) r = file_write(o->arg[1], txt.p, txt.n, err);
        level_free(&lv);
    }
    ob_free(&txt);
    ob_free(&bin);
    free(d);
    return r;
}

/* The three steps in memory; the same bytes as running them one by one. */
static int cmd_level(const opts_t *o, tool_err err)
{
    uint8_t       *d;
    size_t         n;
    level_t        a, b;
    outbuf_t       ra2 = { 0 }, txt = { 0 }, bin = { 0 }, out = { 0 };
    bsp_stats_t    bs;
    facify_stats_t fs;
    int            r;
    if (file_read(o->arg[0], &d, &n, err) != 0) return -1;
    r = bsp_build((const char *)d, n, &o->bsp, &ra2, &bs, err);
    if (r == 0) { say_bsp(&bs); r = facify((const char *)ra2.p, ra2.n, &o->light, &a, &fs, err); }
    if (r == 0) {
        say_facify(&fs);
        r = ra3_encode(&a, "level.rb3", &txt, &bin, err);
        if (r == 0) r = ra3_decode((const char *)txt.p, txt.n, bin.p, bin.n, &b, err);
        if (r == 0) {
            r = vbm_encode(&b, &out, err);
            if (r == 0) printf("%s: %d faces, %d vertices, %d nodes, %d actors, %zu bytes\n", o->arg[1], b.nface,
                               b.nvert, b.nnode, b.nactor, out.n);
            level_free(&b);
        }
        level_free(&a);
    }
    if (r == 0) r = file_write(o->arg[1], out.p, out.n, err);
    ob_free(&ra2); ob_free(&txt); ob_free(&bin); ob_free(&out);
    free(d);
    return r;
}

static int cmd_bspbin(const opts_t *o, tool_err err)
{
    char     path[1100];
    uint8_t *txt = NULL, *bin = NULL;
    size_t   n, bn;
    level_t  lv;
    outbuf_t out = { 0 };
    int      r = -1;

    if (bin_path(o->arg[0], path, sizeof path, err) != 0 || file_read(o->arg[0], &txt, &n, err) != 0) return -1;
    if (file_read(path, &bin, &bn, err) == 0 && ra3_decode((const char *)txt, n, bin, bn, &lv, err) == 0) {
        if (vbm_encode(&lv, &out, err) == 0) r = file_write(o->arg[1], out.p, out.n, err);
        if (r == 0) printf("%s: %d faces, %d vertices, %d nodes, %d actors, %zu bytes\n", o->arg[1], lv.nface,
                           lv.nvert, lv.nnode, lv.nactor, out.n);
        level_free(&lv);
    }
    ob_free(&out);
    free(txt);
    free(bin);
    return r;
}

static int cmd_vbm2ra3(const opts_t *o, tool_err err)
{
    char        path[1100];
    const char *base;
    uint8_t    *d = NULL;
    size_t      n;
    level_t     lv;
    outbuf_t    txt = { 0 }, bin = { 0 };
    int         r = -1;

    if (bin_path(o->arg[1], path, sizeof path, err) != 0 || file_read(o->arg[0], &d, &n, err) != 0) return -1;
    base = strrchr(path, '/');
    if (vbm_decode(d, n, &lv, err) == 0) {
        if (ra3_encode(&lv, base ? base + 1 : path, &txt, &bin, err) == 0 &&
            file_write(path, bin.p, bin.n, err) == 0)
            r = file_write(o->arg[1], txt.p, txt.n, err);
        level_free(&lv);
    }
    ob_free(&txt);
    ob_free(&bin);
    free(d);
    return r;
}

static int verify_vbm(const uint8_t *d, size_t n, tool_err err)
{
    level_t  a, b;
    outbuf_t txt = { 0 }, bin = { 0 }, out = { 0 };
    int      r = 0;
    if (vbm_decode(d, n, &a, err) != 0) return 0;
    if (ra3_encode(&a, "level.rb3", &txt, &bin, err) == 0 &&
        ra3_decode((const char *)txt.p, txt.n, bin.p, bin.n, &b, err) == 0) {
        r = vbm_encode(&b, &out, err) == 0 && out.n == n && memcmp(out.p, d, n) == 0;
        level_free(&b);
    }
    level_free(&a);
    ob_free(&txt); ob_free(&bin); ob_free(&out);
    return r;
}

/* --- verify: decode and re-encode what a pack holds ----------------------- */

typedef struct { int same, files; } tally_t;

static int same_bytes(const outbuf_t *o, const uint8_t *d, size_t n)
{ return !o->oom && o->n == n && memcmp(o->p, d, n) == 0; }

typedef struct { const outbuf_t *bmp; int opened; } sheet_t;

static int sheet_image(void *user, const char *name, image_t *im, tool_err err)
{
    sheet_t *s = (sheet_t *)user;
    if (strcmp(name, "sheet.bmp") != 0) return tool_fail(err, "asked for '%.60s'", name);
    s->opened++;
    return image_decode(s->bmp->p, s->bmp->n, im, err);
}

/* Is `t` the frame `f` with nothing visible lost or moved, and no clear border
 * left? Worked out from the pixels alone. */
static int trimmed_well(const sfd_frame_t *f, const sfd_frame_t *t)
{
    int dx = f->ox - t->ox, dy = f->oy - t->oy, x, y, seen = 0, edge[4] = { 0, 0, 0, 0 };
    for (y = 0; y < f->h; y++)
        for (x = 0; x < f->w; x++) {
            int p = f->px[(size_t)y * (size_t)f->w + (size_t)x], tx = x - dx, ty = y - dy;
            int in = tx >= 0 && ty >= 0 && tx < t->w && ty < t->h;
            if (in ? t->px[(size_t)ty * (size_t)t->w + (size_t)tx] != p : p != 0) return 0;
            if (p == 0) continue;
            seen = 1;
            edge[0] |= tx == 0; edge[1] |= ty == 0; edge[2] |= tx == t->w - 1; edge[3] |= ty == t->h - 1;
        }
    return seen ? edge[0] && edge[1] && edge[2] && edge[3] : t->w == 1 && t->h == 1 && t->px[0] == 0;
}

/* What `sfd2img` and `sprclip` do, with the sheet kept in memory; then the same
 * description without its "notrim" words. trim: frames, trimmed correctly, and
 * left as they were. */
static int verify_sfd(const uint8_t *d, size_t n, const uint8_t pal[PAL_BYTES],
                      long trim[3], tool_err err)
{
    sfd_t    s = { 0 }, t = { 0 }, u = { 0 };
    image_t  sheet = { 0 };
    outbuf_t txt = { 0 }, bmp = { 0 }, out = { 0 };
    sheet_t  open;
    char    *p;
    int      r = -1, i;

    open.bmp = &bmp;
    open.opened = 0;
    if (sfd_decode(d, n, &s, err) != 0 || sfd_to_script(&s, "sheet.bmp", &sheet, &txt, err) != 0 ||
        image_encode_bmp(sheet.idx, sheet.w, sheet.h, pal, &bmp, err) != 0 ||
        sfd_from_script((const char *)txt.p, txt.n, sheet_image, &open, pal, 0, -1, &t, err) != 0 ||
        sfd_encode(&t, &out, err) != 0) goto done;
    r = open.opened == 1 && same_bytes(&out, d, n);
    ob_u8(&txt, 0);
    for (p = txt.oom ? NULL : strstr((char *)txt.p, " notrim"); p; p = strstr(p, " notrim")) memset(p, ' ', 7);
    if (txt.oom || sfd_from_script((const char *)txt.p, txt.n - 1, sheet_image, &open, pal, 0, -1, &u, err) != 0) {
        r = -1;
        goto done;
    }
    for (i = 0; i < s.n && i < u.n; i++) {
        trim[0]++;
        trim[1] += trimmed_well(&s.f[i], &u.f[i]);
        trim[2] += s.f[i].w == u.f[i].w && s.f[i].h == u.f[i].h;
    }
done:
    sfd_free(&s); sfd_free(&t); sfd_free(&u);
    image_free(&sheet);
    ob_free(&txt); ob_free(&bmp); ob_free(&out);
    return r;
}

static int cmd_verify(const opts_t *o, tool_err err)
{
    enum { V_TEXC, V_TEXM, V_SFD, V_SEQ, V_MDS, V_VBM, V_N };
    static const char *const what[V_N] = {
        "TEX  container rebuilt from its four mips",
        "TEX  rebuilt from mip 0 alone",
        "SFD  through sheet + clip description",
        "SEQ  through text",
        "MDS  through a MIDI file",
        "VBM  through .ra3 + .rb3",
    };
    vpk_t    v;
    tally_t  t[V_N];
    uint32_t i;
    uint8_t  pal[PAL_BYTES], *p = NULL;
    size_t   n;
    long     mip_px = 0, mip_ok = 0, trim[3] = { 0, 0, 0 };
    int      have_pal = 0, k, bad = 0;

    memset(t, 0, sizeof t);
    if (vpk_open(&v, o->arg[0], err) != 0) return -1;
    if (o->pal) {
        if (pal_load(o->pal, pal, err) != 0) { vpk_close(&v); return -1; }
        have_pal = 1;
    } else if (vpk_find(&v, "VAMPIRE.PAL", &i) == 0 && vpk_read_blob(&v, i, 1, &p, &n, err) == 0) {
        have_pal = n == PAL_BYTES;
        if (have_pal) memcpy(pal, p, PAL_BYTES);
        free(p);
    }
    for (i = 0; i < v.count; i++) {
        const char *name = v.entries[i].name, *dot = strrchr(name, '.');
        outbuf_t    a = { 0 }, b = { 0 };
        int         r = 0, kind = -1;
        if (dot == NULL) continue;
        if (str_ieq(dot, ".TEX") && have_pal) kind = V_TEXC;
        else if (str_ieq(dot, ".SFD") && have_pal) kind = V_SFD;
        else if (str_ieq(dot, ".SEQ")) kind = V_SEQ;
        else if (str_ieq(dot, ".MDS")) kind = V_MDS;
        else if (str_ieq(dot, ".VBM")) kind = V_VBM;
        if (kind < 0) continue;
        if (vpk_read_blob(&v, i, 1, &p, &n, err) != 0) { vpk_close(&v); return -1; }
        err[0] = '\0';
        if (kind == V_TEXC) {
            const uint8_t *mips[4];
            int w, h;
            if (tex_open(p, n, &w, &h, mips, err) == 0) {
                r = tex_build(mips[0], w, h, pal, mips, &a, err) == 0 && same_bytes(&a, p, n);
                t[V_TEXM].files++;
                if (tex_build(mips[0], w, h, pal, NULL, &b, err) == 0 && b.n == n) {
                    size_t q, from = (size_t)(mips[1] - p);
                    for (q = from; q < n; q++) mip_ok += b.p[q] == p[q];
                    mip_px += (long)(n - from);
                    if (same_bytes(&b, p, n)) t[V_TEXM].same++;
                    else if (o->verbose) printf("mips differ  %s\n", name);
                }
            }
        } else if (kind == V_SFD) {
            r = verify_sfd(p, n, pal, trim, err) == 1;
        } else if (kind == V_SEQ) {
            r = seq_to_text(p, n, &a, err) == 0 &&
                seq_from_text((const char *)a.p, a.n, &b, err) == 0 && same_bytes(&b, p, n);
        } else if (kind == V_VBM) {
            r = verify_vbm(p, n, err);
        } else {
            mds_stats_t st;
            r = mds_to_midi(p, n, &a, err) == 0 &&
                mds_from_midi(a.p, a.n, &b, &st, err) == 0 && same_bytes(&b, p, n);
        }
        t[kind].files++;
        t[kind].same += r;
        if (!r) { bad++; printf("DIFFERS  %s  %s\n", name, err); }
        ob_free(&a);
        ob_free(&b);
        free(p);
    }
    vpk_close(&v);
    for (k = 0; k < V_N; k++)
        if (t[k].files) printf("%-44s %d/%d identical\n", what[k], t[k].same, t[k].files);
    if (mip_px) printf("     recomputed mip texels equal: %ld/%ld\n", mip_ok, mip_px);
    if (trim[0]) printf("     frames trimmed without loss: %ld/%ld, of which trimmed already: %ld\n", trim[1], trim[0], trim[2]);
    return bad ? tool_fail(err, "%d file(s) did not survive the round trip", bad) : 0;
}

int main(int argc, char **argv)
{
    opts_t      o;
    tool_err    err = "";
    const char *c;
    int         r;

    if (argc < 2) return usage();
    c = argv[1];
    if (parse_opts(argc, argv, &o) != 0) return 2;
#define CMD(name, count) (strcmp(c, name) == 0 && o.n == (count))
    if (CMD("mipgen", 2)) r = cmd_mipgen(&o, err);
    else if (CMD("tex2img", 2)) r = cmd_tex2img(&o, err);
    else if (CMD("sprclip", 2)) r = cmd_sprclip(&o, err);
    else if (CMD("sfd2img", 3)) r = cmd_sfd2img(&o, err);
    else if (CMD("txt2seq", 2)) r = cmd_convert(&o, conv_txt2seq, err);
    else if (CMD("seq2txt", 2)) r = cmd_convert(&o, seq_to_text, err);
    else if (CMD("mid2strm", 2)) r = cmd_convert(&o, conv_mid, err);
    else if (CMD("strm2mid", 2)) r = cmd_convert(&o, mds_to_midi, err);
    else if (CMD("level", 2)) r = cmd_level(&o, err);
    else if (CMD("bsp", 2)) r = cmd_bsp(&o, err);
    else if (CMD("facify", 2)) r = cmd_facify(&o, err);
    else if (CMD("bspbin", 2)) r = cmd_bspbin(&o, err);
    else if (CMD("vbm2ra3", 2)) r = cmd_vbm2ra3(&o, err);
    else if (CMD("verify", 1)) r = cmd_verify(&o, err);
    else return usage();
    if (r != 0) fprintf(stderr, "assettool %s: %s\n", c, err);
    return r ? 1 : 0;
}
