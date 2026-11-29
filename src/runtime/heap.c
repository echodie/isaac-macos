#include <mimalloc.h>

#include "runtime.h"

// guest malloc: mimalloc on its own arena inside the guest window, so every block is a 32-bit
// address
#define HEAP_BASE 0x10000000u
#define HEAP_SIZE 0x40000000u

static mi_heap_t *g_heap;

static bool commit(bool commit, void *start, size_t size, bool *is_zero, void *argument)
{
    uint32_t va = (uint32_t)((uintptr_t)start - GUEST_BASE);

    if (commit)
        return rt_commit(va, (uint32_t)size, RT_READWRITE);

    rt_decommit(va, (uint32_t)size);
    return true;
}

void rt_heap_init(void)
{
    mi_arena_id_t arena;

    if (HEAP_BASE % mi_arena_min_alignment() || rt_reserve(HEAP_BASE, HEAP_SIZE, RT_READWRITE, false, false) != HEAP_BASE)
        rt_fatal("the guest heap cannot be placed at 0x%08x", HEAP_BASE);

    if (!mi_manage_memory((void *)GUEST(HEAP_BASE), HEAP_SIZE, false, false, true, -1, true, commit, 0, &arena) ||
        !(g_heap = mi_heap_new_in_arena(arena)))
        rt_fatal("the guest heap could not be set up");
}

static uint32_t guest(void *pointer) { return pointer ? (uint32_t)((uintptr_t)pointer - GUEST_BASE) : 0; }

uint32_t rt_malloc(uint32_t size) { return guest(mi_heap_malloc(g_heap, size ? size : 1)); }
uint32_t rt_calloc(uint32_t count, uint32_t size) { return guest(mi_heap_calloc(g_heap, count, size ? size : 1)); }
uint32_t rt_realloc(uint32_t va, uint32_t size) { return guest(mi_heap_realloc(g_heap, va ? (void *)GUEST(va) : 0, size ? size : 1)); }
void rt_free(uint32_t va) { if (va) mi_free((void *)GUEST(va)); }

uint32_t rt_strdup(const char *text)
{
    size_t length = __builtin_strlen(text) + 1;
    uint32_t copy = rt_malloc((uint32_t)length);
    __builtin_memcpy((void *)GUEST(copy), text, length);
    return copy;
}
