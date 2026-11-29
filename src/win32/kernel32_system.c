#include <IOKit/pwr_mgt/IOPMLib.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#include "win32.h"

enum {
    PF_COMPARE_EXCHANGE_DOUBLE = 2,
    PF_MMX_INSTRUCTIONS_AVAILABLE = 3,
    PF_XMMI_INSTRUCTIONS_AVAILABLE = 6,
    PF_RDTSC_INSTRUCTION_AVAILABLE = 8,
    PF_PAE_ENABLED = 9,
    PF_XMMI64_INSTRUCTIONS_AVAILABLE = 10,
    PF_NX_ENABLED = 12,
    PF_FASTFAIL_AVAILABLE = 23,
    ES_CONTINUOUS = 0x80000000,
    ES_DISPLAY_REQUIRED = 0x00000002,
    ES_SYSTEM_REQUIRED = 0x00000001,
    PROCESS_ID = 0x100,
    CURRENT_PROCESS = 0xffffffff,
};

// 100ns ticks from 1601 to 1970
#define FILETIME_EPOCH 116444736000000000ull

static uint32_t processors(void)
{
    int count = 0;
    size_t size = sizeof count;
    return sysctlbyname("hw.activecpu", &count, &size, 0, 0) == 0 && count > 0 ? (uint32_t)count : 1;
}

// cpuid says sse2 and nothing newer
STDCALL(kernel32, IsProcessorFeaturePresent, uint32_t feature)
{
    switch (feature) {
    case PF_COMPARE_EXCHANGE_DOUBLE:
    case PF_MMX_INSTRUCTIONS_AVAILABLE:
    case PF_XMMI_INSTRUCTIONS_AVAILABLE:
    case PF_RDTSC_INSTRUCTION_AVAILABLE:
    case PF_PAE_ENABLED:
    case PF_XMMI64_INSTRUCTIONS_AVAILABLE:
    case PF_NX_ENABLED:
    case PF_FASTFAIL_AVAILABLE:
        return 1;
    default:
        return 0;
    }
}

STDCALL(kernel32, GetSystemInfo, uint32_t info)
{
    uint32_t count = processors();

    st16(info, 0);
    st32(info + 4, 0x1000);
    st32(info + 8, 0x10000);
    st32(info + 12, 0xfffeffff);
    st32(info + 16, count >= 32 ? 0xffffffffu : (1u << count) - 1);
    st32(info + 20, count);
    st32(info + 24, 586);
    st32(info + 28, 0x10000);
    st16(info + 32, 6);
    st16(info + 34, 0x9e0a);
    return 0;
}

STDCALL(kernel32, GetCurrentProcess) { return CURRENT_PROCESS; }
STDCALL(kernel32, GetCurrentProcessId) { return PROCESS_ID; }
STDCALL(kernel32, GetCurrentThreadId) { return ld32(c->fs + TEB_THREAD_ID); }
STDCALL(kernel32, GetCurrentProcessorNumber) { return 0; }
STDCALL(kernel32, IsDebuggerPresent) { return 0; }
STDCALL(kernel32, GetLastError) { return ld32(c->fs + TEB_LAST_ERROR); }
STDCALL(kernel32, GetLargePageMinimum) { return 0; }

STDCALL(kernel32, GetNumaHighestNodeNumber, uint32_t node)
{
    st32(node, 0);
    return 1;
}

STDCALL(kernel32, GetNumaNodeProcessorMask, uint32_t node, uint32_t mask)
{
    uint32_t count = processors();
    st64(mask, node == 0 ? (count >= 64 ? ~0ull : (1ull << count) - 1) : 0);
    return node == 0;
}

STDCALL(kernel32, GetNumaProcessorNode, uint32_t processor, uint32_t node)
{
    st8(node, 0);
    return processor < processors();
}

// 10 mhz, like windows 10
STDCALL(kernel32, QueryPerformanceFrequency, uint32_t frequency)
{
    st64(frequency, 10000000);
    return 1;
}

STDCALL(kernel32, QueryPerformanceCounter, uint32_t counter)
{
    st64(counter, clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 100);
    return 1;
}

STDCALL(kernel32, GetSystemTimeAsFileTime, uint32_t time)
{
    st64(time, clock_gettime_nsec_np(CLOCK_REALTIME) / 100 + FILETIME_EPOCH);
    return 0;
}

STDCALL(kernel32, GetLocalTime, uint32_t time)
{
    struct timespec now;
    struct tm local;
    clock_gettime(CLOCK_REALTIME, &now);
    localtime_r(&now.tv_sec, &local);

    st16(time, (uint16_t)(local.tm_year + 1900));
    st16(time + 2, (uint16_t)(local.tm_mon + 1));
    st16(time + 4, (uint16_t)local.tm_wday);
    st16(time + 6, (uint16_t)local.tm_mday);
    st16(time + 8, (uint16_t)local.tm_hour);
    st16(time + 10, (uint16_t)local.tm_min);
    st16(time + 12, (uint16_t)local.tm_sec);
    st16(time + 14, (uint16_t)(now.tv_nsec / 1000000));
    return 0;
}

void w32_kernel32_VerSetConditionMask(Cpu *c)
{
    uint64_t mask = (uint64_t)arg(c, 1) << 32 | arg(c, 0);
    uint32_t type = arg(c, 2), condition = arg(c, 3) & 7;

    for (int bit = 0; bit < 8; bit++)
        if (type & 1u << bit)
            mask |= (uint64_t)condition << (bit * 3);

    c->edx = (uint32_t)(mask >> 32);
    stdcall_return(c, (uint32_t)mask, 4);
}

// keep the display awake while the game asks
STDCALL(kernel32, SetThreadExecutionState, uint32_t flags)
{
    static IOPMAssertionID assertion;
    static uint32_t state = ES_CONTINUOUS;
    uint32_t previous = state;

    if (!(flags & ES_CONTINUOUS))
        return previous;

    if (assertion) {
        IOPMAssertionRelease(assertion);
        assertion = 0;
    }

    if (flags & (ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED))
        IOPMAssertionCreateWithName(flags & ES_DISPLAY_REQUIRED ? kIOPMAssertPreventUserIdleDisplaySleep
                                                                : kIOPMAssertPreventUserIdleSystemSleep,
                                    kIOPMAssertionLevelOn, CFSTR("The Binding of Isaac is running"), &assertion);

    state = flags;
    return previous;
}

STDCALL(kernel32, OutputDebugStringA, uint32_t message)
{
    fputs(text(message), stderr);
    return 0;
}
