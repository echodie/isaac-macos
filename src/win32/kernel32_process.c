#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "handles.h"
#include "system.h"
#include "win32.h"

enum { PROCESS_ID = 0x100, ERROR_ENVVAR_NOT_FOUND = 203 };

STDCALL(kernel32, GetEnvironmentVariableA, uint32_t name, uint32_t buffer, uint32_t size)
{
    const char *value = win32_variable(text(name));

    if (!value) {
        set_last_error(c, ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }

    uint32_t length = (uint32_t)strlen(value);

    if (length >= size)
        return length + 1;

    memcpy(text(buffer), value, length + 1);
    return length;
}

// as for a process started without console or window settings
STDCALL(kernel32, GetStartupInfoW, uint32_t info)
{
    memset(text(info), 0, 68);
    st32(info, 68);
    return 0;
}

STDCALL(kernel32, OpenProcess, uint32_t access, uint32_t inherit, uint32_t id)
{
    if (id != PROCESS_ID) {
        set_last_error(c, 87);
        return 0;
    }

    return PSEUDO_PROCESS;
}

// exits right away, skipping the crt's exit
STDCALL(kernel32, TerminateProcess, uint32_t process, uint32_t code)
{
    if (process != PSEUDO_PROCESS) {
        set_last_error(c, 5);
        return 0;
    }

    _exit((int)code);
}

static uint64_t filetime(struct timeval time) { return (uint64_t)time.tv_sec * 10000000 + (uint64_t)time.tv_usec * 10; }

STDCALL(kernel32, GetProcessTimes, uint32_t process, uint32_t creation, uint32_t exit, uint32_t kernel, uint32_t user)
{
    struct kinfo_proc info;
    size_t size = sizeof info;
    int name[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    struct rusage usage;

    if (sysctl(name, 4, &info, &size, 0, 0) || getrusage(RUSAGE_SELF, &usage)) {
        set_last_error(c, 5);
        return 0;
    }

    struct timeval started = info.kp_proc.p_starttime;
    st64(creation, filetime(started) + 116444736000000000ull);
    st64(exit, 0);
    st64(kernel, filetime(usage.ru_stime));
    st64(user, filetime(usage.ru_utime));
    return 1;
}

// from the host's accounting
STDCALL(kernel32, K32GetProcessMemoryInfo, uint32_t process, uint32_t counters, uint32_t size)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;

    if (size < 40 || task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) != KERN_SUCCESS) {
        set_last_error(c, 24);
        return 0;
    }

    uint32_t footprint = info.phys_footprint > 0xffffffffu ? 0xffffffffu : (uint32_t)info.phys_footprint;
    uint32_t peak = info.ledger_phys_footprint_peak > 0xffffffff ? 0xffffffffu : (uint32_t)info.ledger_phys_footprint_peak;

    memset(text(counters), 0, 40);
    st32(counters, 40);
    st32(counters + 8, peak);
    st32(counters + 12, footprint);
    st32(counters + 32, footprint);
    st32(counters + 36, peak);
    return 1;
}

// walks the frame-pointer chain while it stays inside the thread's stack
STDCALL(kernel32, RtlCaptureStackBackTrace, uint32_t skip, uint32_t count, uint32_t frames, uint32_t hash)
{
    uint32_t low = ld32(c->fs + TEB_STACK_LIMIT), high = ld32(c->fs + TEB_STACK_BASE);
    uint32_t sum = 0, stored = 0, seen = 0;

    for (uint32_t frame = c->ebp; frame >= low && frame + 8 <= high && stored < count; frame = ld32(frame)) {
        uint32_t address = ld32(frame + 4);

        if (!address || ld32(frame) <= frame)
            break;

        if (seen++ < skip)
            continue;

        st32(frames + 4 * stored++, address);
        sum += address;
    }

    if (hash)
        st32(hash, sum);

    return stored;
}

typedef struct Message {
    uint32_t code;
    const char *text;
} Message;

static const Message g_messages[] = {
    {0, "The operation completed successfully."},
    {2, "The system cannot find the file specified."},
    {3, "The system cannot find the path specified."},
    {5, "Access is denied."},
    {6, "The handle is invalid."},
    {8, "Not enough memory resources are available to process this command."},
    {18, "There are no more files."},
    {32, "The process cannot access the file because it is being used by another process."},
    {80, "The file exists."},
    {87, "The parameter is incorrect."},
    {122, "The data area passed to a system call is too small."},
    {126, "The specified module could not be found."},
    {127, "The specified procedure could not be found."},
    {183, "Cannot create a file when that file already exists."},
    {487, "Attempt to access invalid address."},
    {1460, "This operation returned because the timeout period expired."},
};

enum {
    FORMAT_ALLOCATE_BUFFER = 0x100,
    FORMAT_FROM_STRING = 0x400,
    FORMAT_FROM_SYSTEM = 0x1000,
    ERROR_MR_MID_NOT_FOUND = 317,
};

// system messages only, ending in crlf like windows
static const char *message(Cpu *c, uint32_t flags, uint32_t code)
{
    if (flags & FORMAT_FROM_STRING || !(flags & FORMAT_FROM_SYSTEM))
        rt_fatal("FormatMessage with flags 0x%x is not supported, called from 0x%08x", flags, ld32(c->esp));

    for (size_t i = 0; i < sizeof g_messages / sizeof *g_messages; i++)
        if (g_messages[i].code == code)
            return g_messages[i].text;

    set_last_error(c, ERROR_MR_MID_NOT_FOUND);
    return 0;
}

STDCALL(kernel32, FormatMessageA, uint32_t flags, uint32_t source, uint32_t code, uint32_t language, uint32_t buffer,
        uint32_t size, uint32_t arguments)
{
    const char *found = message(c, flags, code);

    if (!found)
        return 0;

    char line[256];
    uint32_t length = (uint32_t)snprintf(line, sizeof line, "%s\r\n", found);
    uint32_t to = flags & FORMAT_ALLOCATE_BUFFER ? rt_malloc(length + 1) : buffer;

    if (!(flags & FORMAT_ALLOCATE_BUFFER) && length >= size) {
        set_last_error(c, 122);
        return 0;
    }

    memcpy(text(to), line, length + 1);

    if (flags & FORMAT_ALLOCATE_BUFFER)
        st32(buffer, to);

    return length;
}

STDCALL(kernel32, FormatMessageW, uint32_t flags, uint32_t source, uint32_t code, uint32_t language, uint32_t buffer,
        uint32_t size, uint32_t arguments)
{
    const char *found = message(c, flags, code);

    if (!found)
        return 0;

    char line[256];
    snprintf(line, sizeof line, "%s\r\n", found);
    uint32_t units = wide_from_utf8(0, 0, line);
    uint32_t to = flags & FORMAT_ALLOCATE_BUFFER ? rt_malloc(2 * (units + 1)) : buffer;

    if (!(flags & FORMAT_ALLOCATE_BUFFER) && units >= size) {
        set_last_error(c, 122);
        return 0;
    }

    wide_from_utf8(to, units + 1, line);

    if (flags & FORMAT_ALLOCATE_BUFFER)
        st32(buffer, to);

    return units;
}
