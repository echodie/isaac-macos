#include <errno.h>

#include "win32.h"

static void out_of_memory(const Cpu *c) { st32(c->fs + TEB_ERRNO, ENOMEM); }

CDECL(ucrt, malloc, uint32_t size)
{
    uint32_t block = rt_malloc(size);

    if (!block)
        out_of_memory(c);

    return block;
}

CDECL(ucrt, calloc, uint32_t count, uint32_t size)
{
    uint32_t block = (uint64_t)count * size > 0xffffffffu ? 0 : rt_calloc(count, size);

    if (!block)
        out_of_memory(c);

    return block;
}

// realloc(p, 0) frees and returns null, like msvc
CDECL(ucrt, realloc, uint32_t block, uint32_t size)
{
    if (block && !size) {
        rt_free(block);
        return 0;
    }

    uint32_t moved = rt_realloc(block, size);

    if (!moved)
        out_of_memory(c);

    return moved;
}

CDECL(ucrt, free, uint32_t block)
{
    rt_free(block);
    return 0;
}

CDECL(ucrt, _set_new_mode, uint32_t mode)
{
    static uint32_t current;
    uint32_t previous = current;
    current = mode;
    return previous;
}
