#include <execinfo.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "runtime.h"

void rt_fatal(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fputs("isaac: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);

    void *frames[64];
    backtrace_symbols_fd(frames, backtrace(frames, 64), STDERR_FILENO);
    abort();
}

void rt_missing(Cpu *c, const char *dll, const char *name)
{
    rt_fatal("%s!%s is not implemented, called from 0x%08x", dll, name, ld32(c->esp));
}

void rt_return_mismatch(Cpu *c, uint32_t expected)
{
    rt_fatal("a call returned to 0x%08x instead of 0x%08x", c->ret, expected);
}

void rt_unreachable(Cpu *c, uint32_t va)
{
    (void)c;
    rt_fatal("execution reached 0x%08x, which the translation considers unreachable", va);
}

void rt_unsupported(Cpu *c, uint32_t va)
{
    (void)c;
    rt_fatal("0x%08x holds an instruction of a processor feature this cpu does not report", va);
}

void rt_breakpoint(Cpu *c, uint32_t va)
{
    (void)c;
    rt_fatal("breakpoint at 0x%08x", va);
}

void rt_interrupt(Cpu *c, uint32_t va, uint8_t vector)
{
    if (vector == 0x29)
        rt_fatal("fast fail %u at 0x%08x", c->ecx, va);
    rt_fatal("interrupt 0x%x at 0x%08x", vector, va);
}

void rt_illegal(Cpu *c, uint32_t va)
{
    (void)c;
    rt_fatal("illegal instruction at 0x%08x", va);
}

void rt_divide_error(Cpu *c, uint32_t va)
{
    (void)c;
    rt_fatal("divide error at 0x%08x", va);
}
