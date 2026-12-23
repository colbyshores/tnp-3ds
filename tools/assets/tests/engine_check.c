/* engine_check.c — load every file of a pack through the engine's own readers
 * (src/engine/{tex,seq,map,render/sprite}, src/pal/common/mds_synth.c).
 *
 *   engine_check <pack.vpk> [<base.vpk>]
 *
 * The second pack is mounted after the first, for files that need the shared
 * ones. Only the PAL calls those readers make are provided here, over stdio,
 * so the check needs neither SDL nor a display.
 * Provenance: original. */
#include "map.h"
#include "pal.h"
#include "render/sprite/sprite.h"
#include "resource.h"
#include "seq/seq.h"
#include "tex.h"
#include "zone.h"
#include "pal/common/mds_synth.h"

#include "../src/vpk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the part of the PAL the readers use ---------------------------------- */

static FILE *files[16];

void *PAL_Mem_Alloc(size_t n) { return calloc(1, n ? n : 1); }
void *PAL_Mem_Realloc(void *p, size_t n) { return realloc(p, n ? n : 1); }
void  PAL_Mem_Free(void *p) { free(p); }
void  PAL_Log(const char *m) { (void)m; }
void  PAL_FatalError(const char *m) { fprintf(stderr, "engine fatal: %s\n", m); exit(3); }

pal_result PAL_FS_Open(const char *path, pal_file *out, size_t *size)
{
    int i;
    for (i = 1; i < 16; i++) {
        long n;
        if (files[i] != NULL) continue;
        files[i] = fopen(path, "rb");
        if (files[i] == NULL || fseek(files[i], 0, SEEK_END) != 0 || (n = ftell(files[i])) < 0)
            return (pal_result)-1;
        rewind(files[i]);
        *out = i;
        if (size) *size = (size_t)n;
        return PAL_OK;
    }
    return (pal_result)-1;
}
void PAL_FS_Close(pal_file f) { if (files[f]) fclose(files[f]); files[f] = NULL; }
pal_result PAL_FS_Seek(pal_file f, long at)
{ return fseek(files[f], at, SEEK_SET) == 0 ? PAL_OK : (pal_result)-1; }
size_t PAL_FS_Read(pal_file f, void *dst, size_t n) { return fread(dst, 1, n, files[f]); }

/* -------------------------------------------------------------------------- */

enum { K_TEX, K_SFD, K_SEQ, K_MDS, K_VBM, K_N };
static const char *const ext[K_N] = { ".TEX", ".SFD", ".SEQ", ".MDS", ".VBM" };

static int check(int kind, const char *name, char *why, size_t cap)
{
    if (kind == K_TEX) {
        Tex   *t = Tex_Load(name);
        TexMip m[TEX_MIP_LEVELS];
        int    ok = t != NULL && Tex_GetMips(t, m) == TEX_OK;
        if (!ok) snprintf(why, cap, "%s", Tex_LastError());
        Tex_Free(t);
        return ok;
    }
    if (kind == K_SFD) {
        Sprite     *s = Sprite_LoadSFD(name);
        SpriteFrame f;
        int         i, n = Sprite_FrameCount(s), ok = s != NULL && n > 0;
        for (i = 0; ok && i < n; i++) ok = Sprite_GetFrame(s, i, &f);
        if (!ok) snprintf(why, cap, "%s", Sprite_LastError());
        Sprite_Free(s);
        return ok;
    }
    if (kind == K_SEQ) {
        int      ok = Seq_Init() == SEQ_OK && Seq_AnimCount() > 0, i;
        SeqFrame f;
        for (i = 0; ok && i < Seq_FrameCount(); i++)
            ok = Seq_FrameAt(i, &f) && f.next < Seq_FrameCount();
        if (ok) snprintf(why, cap, "%d animations, %d frames, %d sounds", Seq_AnimCount(),
                         Seq_FrameCount(), Seq_SoundCount());
        else snprintf(why, cap, "%s", Seq_LastError());
        Seq_Shutdown();
        return ok;
    }
    if (kind == K_MDS) {
        void    *d;
        size_t   n;
        uint32_t notes = 0, bad = 0;
        double   sec;
        if (Resource_LoadFile(name, &d, &n) != RESOURCE_OK) return 0;
        sec = Mds_Scan((const uint8_t *)d, n, &notes, &bad);
        Resource_Free(d);
        snprintf(why, cap, "%.1f s, %u notes, %u bad events", sec, notes, bad);
        return sec >= 0.0 && bad == 0 && notes > 0;
    }
    {
        Map *m = Map_Load(name);
        char e[256] = "";
        int  ok = m != NULL && Map_Validate(m, e, sizeof e) == MAP_OK;
        if (m == NULL) snprintf(why, cap, "%s", Map_LastError());
        else if (!ok) snprintf(why, cap, "%s", e);
        else snprintf(why, cap, "%u faces, %u textures", Map_FaceCount(m), Map_TextureCount(m));
        Map_Free(m);
        return ok;
    }
}

int main(int argc, char **argv)
{
    vpk_t    v;
    vpk_err  err;
    Zone    *z;
    uint32_t i;
    int      ok[K_N] = { 0 }, all[K_N] = { 0 }, k, bad = 0;
    char     why[512];

    if (argc < 2) { fprintf(stderr, "usage: engine_check <pack.vpk> [<base.vpk>]\n"); return 2; }
    if (vpk_open(&v, argv[1], err) != 0) { fprintf(stderr, "%s\n", err); return 1; }
    if (Resource_Init(argv[1]) != RESOURCE_OK ||
        (argc > 2 && Resource_Mount(argv[2]) != RESOURCE_OK)) {
        fprintf(stderr, "the engine does not mount the pack\n");
        return 1;
    }
    z = Zone_Create("check", (size_t)128 << 20);
    Zone_SetCurrent(z);
    for (i = 0; i < v.count; i++) {
        const char *name = v.entries[i].name, *dot = strrchr(name, '.');
        for (k = 0; dot && k < K_N; k++) {
            int r;
            if (strcmp(dot, ext[k]) != 0) continue;
            why[0] = '\0';
            r = check(k, name, why, sizeof why);
            all[k]++;
            ok[k] += r;
            bad += !r;
            if (!r || ((k == K_SEQ || k == K_VBM || k == K_MDS) && argc < 4))
                printf("  %-6s %s  %s\n", r ? "ok" : "FAIL", name, why);
        }
    }
    if (Zone_CheckHeap(z, why, sizeof why) != 0) { printf("  FAIL   zone heap: %s\n", why); bad++; }
    for (k = 0; k < K_N; k++)
        if (all[k]) printf("engine loads %s %d/%d\n", ext[k], ok[k], all[k]);
    Zone_Destroy(z);
    Resource_Shutdown();
    vpk_close(&v);
    return bad ? 1 : 0;
}
