/*
 * pal_n3ds_heap.c — how the console's memory is split before main().
 *
 * Provenance: original.
 */
#include <3ds.h>

#include "pal_n3ds_gpu.h"

/* libctru splits memory between malloc and linear (GPU/DSP) space; the engine needs most of it in malloc.
 * The GPU renderer has its corners, sprites and what does not fit into video memory in the other. On an Old 3DS the
 * first gets all that is left, 47 MB. */
#define LINEAR_HEAP (14u * 1024u * 1024u)
#define MAIN_HEAP   (64u * 1024u * 1024u) /* at most; what is left over then goes to the other one */
u32 __ctru_linear_heap_size = LINEAR_HEAP;
int n3ds_large(void) { return __ctru_linear_heap_size > 2u * LINEAR_HEAP; }
u32 __stacksize__ = 256u * 1024u;
extern u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap;
extern char *fake_heap_start, *fake_heap_end;
void __system_allocateHeaps(void);

/* In place of libctru's, which wants all that is left in one piece: on a New 3DS that is 107 MB, the system refuses so
 * large a main heap, and libctru stops the program before main() (crash dump of 2026-12-24). */
void __system_allocateHeaps(void)
{
    ResourceLimitType type = RESLIMIT_COMMIT;
    Handle            limits = 0;
    s64               most = 0, used = 0;
    u32               left;

    if (R_FAILED(svcGetResourceLimit(&limits, CUR_PROCESS_HANDLE)))
        svcBreak(USERBREAK_PANIC);
    svcGetResourceLimitLimitValues(&most, limits, &type, 1);
    svcGetResourceLimitCurrentValues(&used, limits, &type, 1);
    svcCloseHandle(limits);
    left = (u32)(most - used) & ~0xfffu;
    /* A New 3DS has 40 MB for the second one. In the N2O port that console gave 111 MB of this kind in one piece. */
    if (left > MAIN_HEAP + 2u * LINEAR_HEAP)
        __ctru_linear_heap_size = left - MAIN_HEAP;
    while (left <= __ctru_linear_heap_size ||
           R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size, MEMOP_ALLOC_LINEAR, MEMPERM_READWRITE))) {
        if (__ctru_linear_heap_size <= LINEAR_HEAP)
            svcBreak(USERBREAK_PANIC);
        __ctru_linear_heap_size -= __ctru_linear_heap_size - LINEAR_HEAP < (1u << 20) ? __ctru_linear_heap_size - LINEAR_HEAP : 1u << 20;
    }
    left -= __ctru_linear_heap_size;
    __ctru_heap_size = left < MAIN_HEAP ? left : MAIN_HEAP;
    while (R_FAILED(svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, __ctru_heap_size, MEMOP_ALLOC, MEMPERM_READWRITE))) {
        if (__ctru_heap_size <= (32u << 20))                  /* too little for the game */
            svcBreak(USERBREAK_PANIC);
        __ctru_heap_size -= 1u << 20;
    }
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);         /* gspInit wants it */
    fake_heap_start = (char *)__ctru_heap;
    fake_heap_end = fake_heap_start + __ctru_heap_size;
}
