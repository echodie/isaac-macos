#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "runtime.h"

enum { PEB_IMAGE_BASE = 0x08, PROCESS_ID = 0x100, MAX_THREADS = 256 };

#define HOST_RETURN 0u

typedef struct Thread {
    Cpu cpu;
    uint32_t stack;
    bool killed;
} Thread;

static uint32_t g_peb;
static uint32_t g_next_id = 0x104;
static Thread *g_threads[MAX_THREADS];
static _Thread_local Thread *t_self;

static uint32_t static_tls_size(void) { return IMAGE_TLS_END - IMAGE_TLS_START + IMAGE_TLS_ZERO_FILL + 16; }

static uint32_t static_tls(void)
{
    uint32_t block = rt_allocate(static_tls_size());

    memcpy((void *)GUEST(block + 16), (const void *)GUEST(IMAGE_TLS_START), IMAGE_TLS_END - IMAGE_TLS_START);
    st32(block, block + 16);
    return block;
}

Cpu *rt_thread_create(uint32_t stack_size)
{
    uint32_t size = stack_size ? (stack_size + 0xffff) & ~0xffffu : IMAGE_STACK_RESERVE;
    uint32_t stack = rt_allocate(size), teb = rt_allocate(TEB_SIZE);
    size_t slot = 0;

    while (slot < MAX_THREADS && g_threads[slot])
        slot++;

    if (!stack || !teb || slot == MAX_THREADS)
        rt_fatal("no room is left for another guest thread");

    if (!g_peb) {
        g_peb = rt_allocate(0x1000);
        st32(g_peb + PEB_IMAGE_BASE, IMAGE_BASE);
    }

    st32(teb + TEB_EXCEPTION_LIST, 0xffffffffu);
    st32(teb + TEB_STACK_BASE, stack + size);
    st32(teb + TEB_STACK_LIMIT, stack);
    st32(teb + TEB_SELF, teb);
    st32(teb + TEB_PROCESS_ID, PROCESS_ID);
    st32(teb + TEB_THREAD_ID, g_next_id);
    st32(teb + TEB_TLS_POINTER, IMAGE_TLS_INDEX ? static_tls() : 0);
    st32(teb + TEB_PEB, g_peb);
    g_next_id += 4;

    Thread *thread = calloc(1, sizeof *thread);
    *thread = (Thread){.stack = stack};
    thread->cpu.esp = stack + size - 16;
    thread->cpu.fs = teb;
    thread->cpu.mxcsr = 0x1f80;
    thread->cpu.fcw = 0x027f;

    g_threads[slot] = thread;
    return &thread->cpu;
}

void rt_thread_bind(Cpu *c) { t_self = (Thread *)c; }

Cpu *rt_current(void) { return t_self ? &t_self->cpu : 0; }

// a host thread calling into the guest gets the turn, a teb and a stack, like a thread a dll
// started on windows
Cpu *rt_enter_foreign(void)
{
    rt_enter();

    if (!t_self) {
        rt_thread_bind(rt_thread_create(0));
        rt_thread_notify(&t_self->cpu, RT_THREAD_ATTACH);
    }

    return &t_self->cpu;
}

void rt_thread_destroy(Cpu *c)
{
    Thread *thread = (Thread *)c;
    uint32_t tls = ld32(c->fs + TEB_TLS_POINTER);

    for (size_t i = 0; i < MAX_THREADS; i++)
        if (g_threads[i] == thread)
            g_threads[i] = 0;

    if (tls)
        rt_release(tls);

    rt_release(c->fs);
    rt_release(thread->stack);

    if (t_self == thread)
        t_self = 0;

    free(thread);
}

void rt_each_thread(void (*visit)(Cpu *c, void *context), void *context)
{
    for (size_t i = 0; i < MAX_THREADS; i++)
        if (g_threads[i])
            visit(&g_threads[i]->cpu, context);
}

// TerminateThread: the thread dies the next time it takes the turn
void rt_thread_kill(Cpu *c)
{
    ((Thread *)c)->killed = true;
    rt_wake();
}

void rt_thread_arrive(void)
{
    if (__builtin_expect(!t_self || !t_self->killed, 1))
        return;

    rt_thread_destroy(&t_self->cpu);
    rt_leave();
    pthread_exit(0);
}

// args are already on the stack; the return address is 0, where no guest call returns
void rt_invoke(Cpu *c, uint32_t va)
{
    Lifted *function = rt_lookup(va);

    if (!function)
        rt_fatal("0x%08x is no function", va);

    push32(c, HOST_RETURN);
    function(c);

    if (c->ret != HOST_RETURN)
        rt_fatal("0x%08x returned to 0x%08x", va, c->ret);
}

void rt_thread_notify(Cpu *c, uint32_t reason)
{
    for (size_t i = 0; i < sizeof image_tls_callbacks / sizeof *image_tls_callbacks; i++) {
        if (!image_tls_callbacks[i])
            continue;
        push32(c, 0);
        push32(c, reason);
        push32(c, IMAGE_BASE);
        rt_invoke(c, image_tls_callbacks[i]);
    }
}

// like the windows loader: DLL_PROCESS_ATTACH, then the entry point
int rt_start(void)
{
    rt_enter();
    Cpu *c = rt_thread_create(0);
    rt_thread_bind(c);
    rt_thread_notify(c, RT_PROCESS_ATTACH);
    rt_invoke(c, IMAGE_ENTRY);
    return (int)c->eax;
}
