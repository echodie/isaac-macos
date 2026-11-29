#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "exception.h"
#include "win32.h"

enum { MS_VC_THREAD_NAME = 0x406d1388, THREAD_NAME_TYPE = 0x1000, RECORD_SIZE = 80, CONTEXT_SIZE = 0x2cc };

static uint32_t g_unhandled_filter;
static _Thread_local const char *t_ending;

// an EXCEPTION_RECORD, then a CONTEXT with the raising call's registers; eip is its return address
uint32_t win32_exception(Cpu *c, uint32_t code, uint32_t flags, uint32_t count, const uint32_t *information)
{
    uint32_t caller = c->esp;
    uint32_t record = (caller - RECORD_SIZE - CONTEXT_SIZE) & ~15u, context = record + RECORD_SIZE;

    c->esp = record;
    memset(text(record), 0, RECORD_SIZE + CONTEXT_SIZE);

    st32(record, code);
    st32(record + 4, flags);
    st32(record + 12, ld32(caller));
    st32(record + 16, count);
    for (uint32_t i = 0; i < count && i < 15; i++)
        st32(record + 20 + 4 * i, information[i]);

    const uint32_t registers[] = {0x2b, 0x53, 0x2b, 0x2b, c->edi, c->esi, c->ebx, c->edx, c->ecx, c->eax, c->ebp,
                                  ld32(caller), 0x23, 0x202, caller + 4, 0x2b};
    st32(context, 0x1000f);
    for (uint32_t i = 0; i < sizeof registers / sizeof *registers; i++)
        st32(context + 0x8c + 4 * i, registers[i]);

    return record;
}

uint32_t win32_exception_context(uint32_t record) { return record + RECORD_SIZE; }

static uint32_t offer(Cpu *c, uint32_t frame, uint32_t record)
{
    const uint32_t args[] = {record, frame, win32_exception_context(record), 0};
    return win32_call(c, ld32(frame + 4), 0, true, 4, args);
}

const char *win32_ending(void) { return t_ending; }

// UnhandledExceptionFilter without a debugger: the process's filter decides, otherwise we die and
// macos writes the crash report
static uint32_t last_chance(Cpu *c, uint32_t pointers)
{
    uint32_t record = ld32(pointers);
    char what[512];

    if (ld32(record) == CXX_EXCEPTION && ld32(record + 16) == 3 && ld32(record + 28)) {
        memcpy(what, "unhandled ", 10);
        win32_cxx_describe(c, record, what + 10, sizeof what - 10);
    } else
        snprintf(what, sizeof what, "unhandled exception 0x%08x at 0x%08x", ld32(record), ld32(record + 12));

    t_ending = what;
    int32_t verdict = g_unhandled_filter ? (int32_t)win32_call(c, g_unhandled_filter, 0, false, 1, &pointers)
                                         : EXCEPTION_CONTINUE_SEARCH;

    if (verdict != EXCEPTION_CONTINUE_EXECUTION)
        rt_fatal("%s", what);

    t_ending = 0;
    return (uint32_t)verdict;
}

void win32_raise(Cpu *c, uint32_t record)
{
    for (uint32_t frame = ld32(c->fs); frame != 0xffffffffu; frame = ld32(frame)) {
        uint32_t disposition = offer(c, frame, record);

        if (disposition == ExceptionContinueSearch)
            continue;

        if (disposition != ExceptionContinueExecution || ld32(record + 4) & EXCEPTION_NONCONTINUABLE)
            rt_fatal("the handler of registration 0x%08x answered %u to exception 0x%08x", frame, disposition,
                     ld32(record));

        return;
    }

    uint32_t esp = c->esp;
    c->esp -= 8;
    st32(c->esp, record);
    st32(c->esp + 4, win32_exception_context(record));

    last_chance(c, c->esp);

    if (ld32(record + 4) & EXCEPTION_NONCONTINUABLE)
        rt_fatal("exception 0x%08x was continued, which it cannot be", ld32(record));

    c->esp = esp;
}

// RtlUnwind: unwinds and unlinks every registration above the target (all of them with none)
void win32_unwind(Cpu *c, uint32_t target, uint32_t record)
{
    uint32_t flags = ld32(record + 4);

    st32(record + 4, flags | EXCEPTION_UNWINDING | (target ? 0 : EXCEPTION_EXIT_UNWIND));

    for (uint32_t frame = ld32(c->fs); frame != target && frame != 0xffffffffu; frame = ld32(c->fs)) {
        offer(c, frame, record);
        st32(c->fs, ld32(frame));
    }

    st32(record + 4, flags);
}

uint32_t win32_funclet(Cpu *c, uint32_t funclet, uint32_t ebp)
{
    uint32_t saved[] = {c->ebp, c->ebx, c->esi, c->edi};

    c->ebp = ebp;
    uint32_t result = win32_call(c, funclet, 0, true, 0, 0);

    c->ebp = saved[0], c->ebx = saved[1], c->esi = saved[2], c->edi = saved[3];
    return result;
}

// THREADNAME_INFO: type, name, thread (-1 = caller), flags
static void name_thread(const Cpu *c, uint32_t count, uint32_t arguments)
{
    if (count < 3 || ld32(arguments) != THREAD_NAME_TYPE || !ld32(arguments + 4))
        return;

    uint32_t thread = ld32(arguments + 8);

    if (thread == 0xffffffffu || thread == ld32(c->fs + TEB_THREAD_ID))
        pthread_setname_np(text(ld32(arguments + 4)));
}

// a thread name goes to the system like it would to a debugger; anything else gets dispatched
STDCALL(kernel32, RaiseException, uint32_t code, uint32_t flags, uint32_t count, uint32_t arguments)
{
    if (code == MS_VC_THREAD_NAME) {
        name_thread(c, count, arguments);
        return 0;
    }

    uint32_t esp = c->esp, information[15] = {0};

    for (uint32_t i = 0; i < count && i < 15; i++)
        information[i] = ld32(arguments + 4 * i);

    win32_raise(c, win32_exception(c, code, flags & EXCEPTION_NONCONTINUABLE, count, information));
    c->esp = esp;
    return 0;
}

// __report_gsfailure and friends end the process here
STDCALL(kernel32, UnhandledExceptionFilter, uint32_t pointers) { return last_chance(c, pointers); }

STDCALL(kernel32, SetUnhandledExceptionFilter, uint32_t filter)
{
    uint32_t previous = g_unhandled_filter;
    g_unhandled_filter = filter;
    return previous;
}
