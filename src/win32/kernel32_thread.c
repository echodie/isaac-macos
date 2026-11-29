#include <pthread.h>
#include <stdlib.h>

#include "handles.h"
#include "win32.h"

enum { TLS_SLOTS = 64, FLS_SLOTS = 128, OUT_OF_INDEXES = 0xffffffffu, HOST_STACK_SCALE = 16 };

// lifted code keeps its own frames on the host stack too
#define MIN_HOST_STACK (16u << 20)

typedef struct Thread {
    Cpu *cpu;
    pthread_t host;
    uint32_t start, parameter, code;
    bool ended;
    int references;
} Thread;

static bool g_tls_used[TLS_SLOTS];
static bool g_fls_used[FLS_SLOTS];
static uint32_t g_fls_callbacks[FLS_SLOTS];

static void release(Thread *thread)
{
    if (--thread->references == 0)
        free(thread);
}

static void close_thread(void *object) { release(object); }

int win32_thread_signaled(uint32_t handle)
{
    Thread *thread = win32_handle(handle, HANDLE_THREAD);
    return thread ? thread->ended : -1;
}

// thread exit like the loader does it: fls callbacks, DLL_THREAD_DETACH, then the handle signals
static void finish(Thread *thread, uint32_t code)
{
    Cpu *c = thread->cpu;

    for (uint32_t i = 0; i < FLS_SLOTS; i++) {
        uint32_t value = ld32(c->fs + TEB_FLS_SLOTS + 4 * i);

        if (!value || !g_fls_callbacks[i])
            continue;

        st32(c->fs + TEB_FLS_SLOTS + 4 * i, 0);
        push32(c, value);
        rt_invoke(c, g_fls_callbacks[i]);
    }

    rt_thread_notify(c, RT_THREAD_DETACH);
    rt_thread_destroy(c);

    thread->cpu = 0;
    thread->ended = true;
    thread->code = code;
    rt_wake();
    release(thread);
}

static void *run(void *context)
{
    Thread *thread = context;
    Cpu *c = thread->cpu;

    rt_thread_bind(c);
    rt_enter();
    rt_thread_notify(c, RT_THREAD_ATTACH);

    push32(c, thread->parameter);
    rt_invoke(c, thread->start);

    finish(thread, c->eax);
    rt_leave();
    return 0;
}

uint32_t win32_thread_create(Cpu *c, uint32_t stack_size, uint32_t start, uint32_t parameter, uint32_t id_out)
{
    Thread *thread = calloc(1, sizeof *thread);
    *thread = (Thread){.cpu = rt_thread_create(stack_size), .start = start, .parameter = parameter, .references = 2};

    uint32_t guest_stack = ld32(thread->cpu->fs + TEB_STACK_BASE) - ld32(thread->cpu->fs + TEB_STACK_LIMIT);
    size_t host_stack = (size_t)guest_stack * HOST_STACK_SCALE;
    pthread_attr_t attributes;

    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, host_stack > MIN_HOST_STACK ? host_stack : MIN_HOST_STACK);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);

    if (pthread_create(&thread->host, &attributes, run, thread)) {
        pthread_attr_destroy(&attributes);
        rt_thread_destroy(thread->cpu);
        free(thread);
        set_last_error(c, 8);
        return 0;
    }

    pthread_attr_destroy(&attributes);

    if (id_out)
        st32(id_out, ld32(thread->cpu->fs + TEB_THREAD_ID));

    return win32_handle_new(HANDLE_THREAD, thread, close_thread);
}

STDCALL(kernel32, CreateThread, uint32_t attributes, uint32_t stack, uint32_t start, uint32_t parameter,
        uint32_t flags, uint32_t id)
{
    return win32_thread_create(c, stack, start, parameter, id);
}

STDCALL(kernel32, TerminateThread, uint32_t handle, uint32_t code)
{
    Thread *thread = win32_handle(handle, HANDLE_THREAD);

    if (!thread) {
        set_last_error(c, 6);
        return 0;
    }

    if (thread->ended)
        return 1;

    if (thread->cpu == c)
        rt_fatal("a thread terminated itself, called from 0x%08x", ld32(c->esp));

    rt_thread_kill(thread->cpu);
    thread->cpu = 0;
    thread->ended = true;
    thread->code = code;
    release(thread);
    return 1;
}

// THREAD_PRIORITY_* -15..15 spread over the host's timesharing priorities
STDCALL(kernel32, SetThreadPriority, uint32_t handle, int32_t priority)
{
    Thread *thread = handle == PSEUDO_THREAD ? 0 : win32_handle(handle, HANDLE_THREAD);
    pthread_t host = thread ? thread->host : pthread_self();

    if (handle != PSEUDO_THREAD && (!thread || thread->ended)) {
        set_last_error(c, 6);
        return 0;
    }

    int low = sched_get_priority_min(SCHED_OTHER), high = sched_get_priority_max(SCHED_OTHER);
    int middle = (low + high) / 2, step = (high - low) / 8;
    int value = priority <= -15 ? low : priority >= 15 ? high : middle + priority * step;

    pthread_setschedparam(host, SCHED_OTHER, &(struct sched_param){.sched_priority = value});
    return 1;
}

// tls and fls indices are shared; a fresh one reads zero in every thread
static void clear(Cpu *c, void *offset) { st32(c->fs + (uint32_t)(uintptr_t)offset, 0); }

static uint32_t allocate(bool *used, uint32_t count, uint32_t base)
{
    for (uint32_t i = 0; i < count; i++) {
        if (used[i])
            continue;

        used[i] = true;
        rt_each_thread(clear, (void *)(uintptr_t)(base + 4 * i));
        return i;
    }
    return OUT_OF_INDEXES;
}

STDCALL(kernel32, TlsAlloc) { return allocate(g_tls_used, TLS_SLOTS, TEB_TLS_SLOTS); }

STDCALL(kernel32, TlsFree, uint32_t index)
{
    if (index >= TLS_SLOTS || !g_tls_used[index]) {
        set_last_error(c, 87);
        return 0;
    }

    g_tls_used[index] = false;
    return 1;
}

STDCALL(kernel32, TlsGetValue, uint32_t index)
{
    if (index >= TLS_SLOTS) {
        set_last_error(c, 87);
        return 0;
    }

    set_last_error(c, 0);
    return ld32(c->fs + TEB_TLS_SLOTS + 4 * index);
}

STDCALL(kernel32, TlsSetValue, uint32_t index, uint32_t value)
{
    if (index >= TLS_SLOTS) {
        set_last_error(c, 87);
        return 0;
    }

    st32(c->fs + TEB_TLS_SLOTS + 4 * index, value);
    return 1;
}

STDCALL(kernel32, FlsAlloc, uint32_t callback)
{
    uint32_t index = allocate(g_fls_used, FLS_SLOTS, TEB_FLS_SLOTS);

    if (index != OUT_OF_INDEXES)
        g_fls_callbacks[index] = callback;

    return index;
}

typedef struct Freed {
    uint32_t offset, callback;
    Cpu *caller;
} Freed;

// FlsFree runs the callback on every thread's value, on the calling thread
static void free_value(Cpu *c, void *context)
{
    Freed *freed = context;
    uint32_t value = ld32(c->fs + freed->offset);

    st32(c->fs + freed->offset, 0);

    if (value && freed->callback) {
        push32(freed->caller, value);
        rt_invoke(freed->caller, freed->callback);
    }
}

STDCALL(kernel32, FlsFree, uint32_t index)
{
    if (index >= FLS_SLOTS || !g_fls_used[index]) {
        set_last_error(c, 87);
        return 0;
    }

    rt_each_thread(free_value, &(Freed){TEB_FLS_SLOTS + 4 * index, g_fls_callbacks[index], c});
    g_fls_used[index] = false;
    g_fls_callbacks[index] = 0;
    return 1;
}

STDCALL(kernel32, FlsSetValue, uint32_t index, uint32_t value)
{
    if (index >= FLS_SLOTS || !g_fls_used[index]) {
        set_last_error(c, 87);
        return 0;
    }

    st32(c->fs + TEB_FLS_SLOTS + 4 * index, value);
    return 1;
}
