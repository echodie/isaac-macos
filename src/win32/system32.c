#include <stdlib.h>

#include "win32.h"

// com init is just a per-thread count; no com object ever gets made
enum { S_OK = 0, S_FALSE = 1 };

static uint32_t initialize(const Cpu *c)
{
    uint32_t depth = ld32(c->fs + TEB_COM_DEPTH);
    st32(c->fs + TEB_COM_DEPTH, depth + 1);
    return depth ? S_FALSE : S_OK;
}

STDCALL(ole32, CoInitialize, uint32_t reserved) { return initialize(c); }
STDCALL(ole32, CoInitializeEx, uint32_t reserved, uint32_t model) { return initialize(c); }

STDCALL(ole32, CoUninitialize)
{
    uint32_t depth = ld32(c->fs + TEB_COM_DEPTH);

    if (depth)
        st32(c->fs + TEB_COM_DEPTH, depth - 1);

    return 0;
}

// host sleeps are already as fine as asked
enum { TIMERR_NOERROR = 0, TIMERR_NOCANDO = 97 };

STDCALL(winmm, timeBeginPeriod, uint32_t period) { return period ? TIMERR_NOERROR : TIMERR_NOCANDO; }
STDCALL(winmm, timeEndPeriod, uint32_t period) { return period ? TIMERR_NOERROR : TIMERR_NOCANDO; }

STDCALL(winmm, timeGetDevCaps, uint32_t caps, uint32_t size)
{
    if (size < 8)
        return TIMERR_NOCANDO;

    st32(caps, 1);
    st32(caps + 4, 1000000);
    return TIMERR_NOERROR;
}

STDCALL(bcrypt, BCryptGenRandom, uint32_t algorithm, uint32_t buffer, uint32_t size, uint32_t flags)
{
    arc4random_buf(text(buffer), size);
    return 0;
}
