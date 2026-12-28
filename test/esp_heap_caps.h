#pragma once

#include <stdlib.h>
#ifdef _MSC_VER
#include <malloc.h>
#endif

/* Host equivalent of the two process-lifetime stream allocations. */
enum { MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_INTERNAL = 4, MALLOC_CAP_DMA = 8 };
static inline void *heap_caps_aligned_alloc(size_t alignment, size_t bytes, unsigned caps)
{
    (void)caps;
#ifdef _MSC_VER
    return _aligned_malloc(bytes, alignment);
#else
    return aligned_alloc(alignment, bytes);
#endif
}
