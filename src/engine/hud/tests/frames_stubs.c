/*
 * frames_stubs.c — PAL + Resource stubs for hud_frames_test.
 *
 * hud_frames.c links the pcode loader/interpreter and the SEQ reader, whose only
 * platform surface is PAL_Mem_Alloc/PAL_Mem_Free/PAL_Log and Resource_LoadFile/
 * Resource_Free. Stubbing those five keeps the harness free of libpal/SDL. The
 * Resource stub serves ANIMS.SEQ from a data directory the test sets (so Seq_Init
 * can load the real registry); with no directory set every load fails, which is
 * how the guard tests exercise the "SEQ unavailable" path.
 *
 * Provenance: original.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "resource/resource.h"

/* Set by the test to a directory containing ANIMS.SEQ, or NULL to fail all loads. */
const char *g_frames_data_dir = NULL;
/* When set, every load returns a copy of this blob instead; g_stub_loads counts all. */
const void *g_stub_blob = NULL;
size_t      g_stub_size = 0;
int         g_stub_loads = 0;

void *PAL_Mem_Alloc(size_t bytes)
{
    void *p = malloc(bytes ? bytes : 1);
    if (p) memset(p, 0, bytes ? bytes : 1);
    return p;
}
void PAL_Mem_Free(void *p) { free(p); }
void PAL_Log(const char *msg) { (void)msg; }

static resource_result stub_load(const char *name, void **out, size_t *len)
{
    char path[1024];
    FILE *f;
    long n;
    void *b;
    g_stub_loads++;
    if (g_stub_blob != NULL) {
        *out = memcpy(malloc(g_stub_size), g_stub_blob, g_stub_size);
        *len = g_stub_size;
        return RESOURCE_OK;
    }
    if (name == NULL || out == NULL || g_frames_data_dir == NULL)
        return RESOURCE_ERR_NOTMOUNTED;
    snprintf(path, sizeof path, "%s/%s", g_frames_data_dir, name);
    f = fopen(path, "rb");
    if (!f) return RESOURCE_ERR_NOTFOUND;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc(n > 0 ? (size_t)n : 1);
    if (!b) { fclose(f); return RESOURCE_ERR_MEMORY; }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return RESOURCE_ERR_IO; }
    fclose(f);
    *out = b;
    if (len) *len = (size_t)n;
    return RESOURCE_OK;
}

resource_result Resource_Init(const char *p) { (void)p; return RESOURCE_OK; }
resource_result Resource_Mount(const char *p) { (void)p; return RESOURCE_OK; }
resource_result Resource_LoadFile(const char *name, void **out, size_t *len)
{
    return stub_load(name, out, len);
}
void Resource_Free(void *p) { free(p); }
