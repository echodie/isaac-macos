#include <stdlib.h>
#include <time.h>

#include "handles.h"
#include "win32.h"

enum { WAIT_OBJECT_0 = 0, WAIT_TIMEOUT = 0x102, WAIT_FAILED = 0xffffffffu, INFINITE = 0xffffffffu };

STDCALL(kernel32, InitializeSListHead, uint32_t head)
{
    st64(head, 0);
    return 0;
}

// CRITICAL_SECTION: guest code only touches it while holding the turn, so its fields are the lock;
// a waiter waits for a change
enum { CS_DEBUG_INFO = 0, CS_LOCK_COUNT = 4, CS_RECURSION = 8, CS_OWNER = 12, CS_SEMAPHORE = 16, CS_SPIN = 20 };

static uint32_t g_contended;

void win32_wait_release(void)
{
    g_contended++;
    rt_wait(RT_FOREVER);
    g_contended--;
}

void win32_released(void)
{
    if (g_contended)
        rt_wake();
}

static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

static uint32_t thread_id(const Cpu *c) { return ld32(c->fs + TEB_THREAD_ID); }

static int try_enter(const Cpu *c, uint32_t section)
{
    uint32_t owner = ld32(section + CS_OWNER), me = thread_id(c);

    if (owner && owner != me)
        return 0;

    st32(section + CS_OWNER, me);
    st32(section + CS_RECURSION, ld32(section + CS_RECURSION) + 1);
    return 1;
}

static void initialize(uint32_t section, uint32_t spin)
{
    st32(section + CS_DEBUG_INFO, 0xffffffffu);
    st32(section + CS_LOCK_COUNT, 0xffffffffu);
    st32(section + CS_RECURSION, 0);
    st32(section + CS_OWNER, 0);
    st32(section + CS_SEMAPHORE, 0);
    st32(section + CS_SPIN, spin);
}

STDCALL(kernel32, InitializeCriticalSection, uint32_t section)
{
    initialize(section, 0);
    return 0;
}

STDCALL(kernel32, InitializeCriticalSectionAndSpinCount, uint32_t section, uint32_t spin)
{
    initialize(section, spin);
    return 1;
}

STDCALL(kernel32, DeleteCriticalSection, uint32_t section) { return 0; }

STDCALL(kernel32, EnterCriticalSection, uint32_t section)
{
    while (!try_enter(c, section))
        win32_wait_release();
    return 0;
}

STDCALL(kernel32, TryEnterCriticalSection, uint32_t section) { return (uint32_t)try_enter(c, section); }

STDCALL(kernel32, LeaveCriticalSection, uint32_t section)
{
    uint32_t depth = ld32(section + CS_RECURSION) - 1;
    st32(section + CS_RECURSION, depth);

    if (depth)
        return 0;

    st32(section + CS_OWNER, 0);
    win32_released();
    return 0;
}

typedef struct Event {
    bool manual, signaled;
} Event;

static int win32_event_signaled(uint32_t handle)
{
    Event *event = win32_handle(handle, HANDLE_EVENT);

    if (!event)
        return -1;

    if (!event->signaled)
        return 0;

    event->signaled = event->manual;
    return 1;
}

STDCALL(kernel32, CreateEventW, uint32_t attributes, uint32_t manual, uint32_t initial, uint32_t name)
{
    Event *event = malloc(sizeof *event);
    *event = (Event){manual != 0, initial != 0};
    return win32_handle_new(HANDLE_EVENT, event, free);
}

STDCALL(kernel32, SetEvent, uint32_t handle)
{
    Event *event = win32_handle(handle, HANDLE_EVENT);

    if (!event) {
        set_last_error(c, 6);
        return 0;
    }

    event->signaled = true;
    rt_wake();
    return 1;
}

STDCALL(kernel32, ResetEvent, uint32_t handle)
{
    Event *event = win32_handle(handle, HANDLE_EVENT);

    if (!event) {
        set_last_error(c, 6);
        return 0;
    }

    event->signaled = false;
    return 1;
}

static uint32_t wait_for(Cpu *c, uint32_t handle, uint32_t milliseconds)
{
    uint64_t deadline = now() + (uint64_t)milliseconds * 1000000;

    for (;;) {
        int state = win32_event_signaled(handle);

        if (state < 0)
            state = win32_thread_signaled(handle);

        if (state < 0) {
            set_last_error(c, 6);
            return WAIT_FAILED;
        }

        if (state)
            return WAIT_OBJECT_0;

        uint64_t current = now();

        if (milliseconds != INFINITE && current >= deadline)
            return WAIT_TIMEOUT;

        rt_wait(milliseconds == INFINITE ? RT_FOREVER : deadline - current);
    }
}

STDCALL(kernel32, WaitForSingleObject, uint32_t handle, uint32_t milliseconds)
{
    return wait_for(c, handle, milliseconds);
}

STDCALL(kernel32, WaitForSingleObjectEx, uint32_t handle, uint32_t milliseconds, uint32_t alertable)
{
    return wait_for(c, handle, milliseconds);
}

// waking is just a guest state change; waits may return early (spurious wakeups are allowed)
STDCALL(kernel32, InitializeConditionVariable, uint32_t variable)
{
    st32(variable, 0);
    return 0;
}

STDCALL(kernel32, WakeConditionVariable, uint32_t variable)
{
    rt_wake();
    return 0;
}

STDCALL(kernel32, WakeAllConditionVariable, uint32_t variable)
{
    rt_wake();
    return 0;
}

STDCALL(kernel32, SleepConditionVariableCS, uint32_t variable, uint32_t section, uint32_t milliseconds)
{
    uint32_t depth = ld32(section + CS_RECURSION);
    uint64_t start = now(), timeout = (uint64_t)milliseconds * 1000000;

    st32(section + CS_OWNER, 0);
    st32(section + CS_RECURSION, 0);
    rt_wake();
    rt_wait(milliseconds == INFINITE ? RT_FOREVER : timeout);

    while (!try_enter(c, section))
        win32_wait_release();

    st32(section + CS_RECURSION, depth);

    if (milliseconds != INFINITE && now() - start >= timeout) {
        set_last_error(c, 1460);
        return 0;
    }
    return 1;
}

// Sleep(0) yields to a thread that's ready
STDCALL(kernel32, Sleep, uint32_t milliseconds)
{
    if (!milliseconds) {
        if (rt_waiting)
            rt_yield();
        return 0;
    }

    rt_leave();
    nanosleep(&(struct timespec){milliseconds / 1000, (long)(milliseconds % 1000) * 1000000}, 0);
    rt_enter();
    return 0;
}
