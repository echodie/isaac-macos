#include "win32.h"

uint32_t win32_call(Cpu *c, uint32_t function, uint32_t self, bool cdecl, int count, const uint32_t *args)
{
    uint32_t ecx = c->ecx;

    for (int i = count - 1; i >= 0; i--)
        push32(c, args[i]);

    c->ecx = self;
    rt_invoke(c, function);

    if (cdecl)
        c->esp += 4 * (uint32_t)count;

    c->ecx = ecx;
    return c->eax;
}
