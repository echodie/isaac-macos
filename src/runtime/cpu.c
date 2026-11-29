#include "runtime.h"

// we report an sse2-only cpu (the win10 baseline), so the game's sse4/avx paths never run
enum {
    EDX_FPU = 1u << 0,
    EDX_TSC = 1u << 4,
    EDX_CX8 = 1u << 8,
    EDX_CMOV = 1u << 15,
    EDX_MMX = 1u << 23,
    EDX_FXSR = 1u << 24,
    EDX_SSE = 1u << 25,
    EDX_SSE2 = 1u << 26,
};

void rt_cpuid(Cpu *c)
{
    switch (c->eax) {
    case 0:
        c->eax = 1;
        c->ebx = 0x756e6547;
        c->edx = 0x49656e69;
        c->ecx = 0x6c65746e;
        break;
    case 1:
        c->eax = 0x000006fb;
        c->ebx = 0x00010800;
        c->ecx = 0;
        c->edx = EDX_FPU | EDX_TSC | EDX_CX8 | EDX_CMOV | EDX_MMX | EDX_FXSR | EDX_SSE | EDX_SSE2;
        break;
    default:
        c->eax = c->ebx = c->ecx = c->edx = 0;
        break;
    }
}
