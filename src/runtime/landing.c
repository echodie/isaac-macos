#include <setjmp.h>

#include "runtime.h"

// a landing lets the guest resume inside a host frame that's still live: after a longjmp to a
// setjmp that hasn't returned, or at a catch in a frame that linked an seh registration
typedef struct Landing {
    struct Landing *previous;
    uint32_t key;
    bool frame;
    jmp_buf host;
} Landing;

static _Thread_local Landing *t_landings;

static Landing *landing_for(uint32_t key, bool frame)
{
    Landing *landing = t_landings;

    while (landing && (landing->key != key || landing->frame != frame))
        landing = landing->previous;

    return landing;
}

// x86 _JUMP_BUFFER: ebp ebx edi esi esp eip, registration, try level, 'VC20' cookie, unwind
// function and up to six words for it
void rt_setjmp(Cpu *c, Lifted *resume)
{
    uint32_t buffer = ld32(c->esp + 4), count = ld32(c->esp + 8), registration = ld32(c->fs);

    st32(buffer, c->ebp);
    st32(buffer + 4, c->ebx);
    st32(buffer + 8, c->edi);
    st32(buffer + 12, c->esi);
    st32(buffer + 16, c->esp);
    st32(buffer + 20, ld32(c->esp));
    st32(buffer + 24, registration);
    st32(buffer + 28, registration == 0xffffffff ? 0xffffffff : count >= 2 ? ld32(c->esp + 16) : ld32(registration + 12));
    st32(buffer + 32, 0x56433230);
    st32(buffer + 36, count >= 1 ? ld32(c->esp + 12) : 0);
    for (uint32_t i = 0; i < 6; i++)
        st32(buffer + 40 + 4 * i, i + 2 < count ? ld32(c->esp + 20 + 4 * i) : 0);

    c->ret = pop32(c);

    Landing landing = {.previous = t_landings, .key = buffer};
    t_landings = &landing;
    c->eax = 0;

    _setjmp(landing.host);
    resume(c);

    t_landings = landing.previous;
}

_Noreturn void rt_longjmp(Cpu *c, uint32_t buffer, uint32_t value)
{
    Landing *landing = landing_for(buffer, false);

    if (!landing)
        rt_fatal("longjmp to 0x%08x, whose setjmp has returned", buffer);

    c->ebp = ld32(buffer);
    c->ebx = ld32(buffer + 4);
    c->edi = ld32(buffer + 8);
    c->esi = ld32(buffer + 12);
    c->esp = ld32(buffer + 16) + 4;
    c->eax = value ? value : 1;

    t_landings = landing;
    _longjmp(landing->host, 1);
}

void rt_frame(Cpu *c, Lifted *resume)
{
    Landing landing = {.previous = t_landings, .key = ld32(c->fs), .frame = true};
    t_landings = &landing;

    if (_setjmp(landing.host)) {
        Lifted *continuation = rt_lookup(c->eip);

        if (!continuation)
            rt_fatal("an exception continues at 0x%08x, which is no entry", c->eip);

        continuation(c);
    } else
        resume(c);

    t_landings = landing.previous;
}

_Noreturn void rt_continue(Cpu *c, uint32_t registration, uint32_t eip)
{
    Landing *landing = landing_for(registration, true);

    if (!landing)
        rt_fatal("an exception caught in the frame of registration 0x%08x finds no landing", registration);

    c->eip = eip;
    t_landings = landing;
    _longjmp(landing->host, 1);
}
