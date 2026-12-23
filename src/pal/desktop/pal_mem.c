/* pal_mem.c — raw heap for the engine's zone allocator (see pal.h "Memory").
 * Provenance: original. */
#include "../pal.h"
#include <stdlib.h>

void *PAL_Mem_Alloc(size_t bytes)
{
    if (bytes == 0) bytes = 1;
    return calloc(1, bytes);   /* zero-filled, per the interface contract */
}

void *PAL_Mem_Realloc(void *p, size_t bytes)
{
    if (bytes == 0) bytes = 1;
    return realloc(p, bytes);
}

void PAL_Mem_Free(void *p)
{
    if (p) free(p);
}
