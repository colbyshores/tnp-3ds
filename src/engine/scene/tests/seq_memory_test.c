/*
 * seq_memory_test.c - Seq_Init when memory runs out at each of its allocations.
 *
 * Provenance: original.
 *
 * Includes seq.c, with an ANIMS.SEQ of one sound, one sheet, one frame and one animation.
 */
#include <stdio.h>
#include <string.h>

#include "pal.h"

static int g_fail_at, g_calls, g_live;
static void *count_alloc(size_t n)
{
    void *p = ++g_calls == g_fail_at ? NULL : (PAL_Mem_Alloc)(n);

    g_live += p != NULL;
    return p;
}
static void count_free(void *p) { g_live -= p != NULL; (PAL_Mem_Free)(p); }
#define PAL_Mem_Alloc(n) count_alloc(n)
#define PAL_Mem_Free(p)  count_free(p)
#define Resource_LoadFile seq_LoadFile
#define Resource_Free(p)  count_free(p)
#include "../../seq/seq.c"

static uint8_t g_seq[256];
static size_t  g_len;

resource_result seq_LoadFile(const char *name, void **out, size_t *len)
{
    (void)name;
    *out = count_alloc(g_len);
    if (*out == NULL)
        return RESOURCE_ERR_MEMORY;
    memcpy(*out, g_seq, g_len);
    *len = g_len;
    return RESOURCE_OK;
}

static void put(size_t at, uint32_t v) { memcpy(g_seq + at, &v, 4); }

int main(void)
{
    static const uint8_t magic[4] = { '.', 's', 'e', 'q' };
    size_t at = SEQ_HEADER_SIZE;
    int    k, failures = 0, rc = SEQ_ERR_MEMORY;

    memcpy(g_seq, magic, 4);
    put(SEQ_OFF_VERSION, 4);
    put(SEQ_OFF_SNDOFF, (uint32_t)at); put(SEQ_OFF_SNDCNT, 1);
    memcpy(g_seq + at, "pop\0\1\2\3", 7); at += 7;
    put(SEQ_OFF_SFDOFF, (uint32_t)at); put(SEQ_OFF_SFDCNT, 1);
    memcpy(g_seq + at, "box", 4); at += 4;
    put(SEQ_OFF_FRMOFF, (uint32_t)at); put(SEQ_OFF_FRMCNT, 1);
    memset(g_seq + at, 0, SEQ_FRAME_STRIDE); at += SEQ_FRAME_STRIDE;
    put(SEQ_OFF_ANIMOFF, (uint32_t)at); put(SEQ_OFF_ANIMCNT, 1);
    memcpy(g_seq + at, "box_sit\0\0\0\0", 12); at += 12;
    g_len = at;
    for (k = 1; k < 20 && rc != SEQ_OK; k++) {
        g_fail_at = k;
        g_calls = 0;
        rc = Seq_Init();
        if (rc != SEQ_OK && g_live != 0) {
            failures++;
            printf("FAIL: allocation %d refused: %d blocks left behind\n", k, g_live);
            g_live = 0;
        }
    }
    if (rc != SEQ_OK || k < 5 || strcmp(Seq_AnimName(0), "box_sit") != 0) {
        failures++;
        printf("FAIL: does not load in the end (%s)\n", Seq_LastError());
    }
    Seq_Shutdown();
    if (g_live != 0) {
        failures++;
        printf("FAIL: %d blocks left after shutdown\n", g_live);
    }
    printf("seq_memory_test: %d allocations refused in turn, %d failures\n", k - 2, failures);
    return failures != 0;
}
