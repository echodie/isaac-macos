#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "exception.h"
#include "handles.h"
#include "system.h"
#include "ucrt.h"

static int g_host_argc;
static char **g_host_argv;
static uint32_t g_argc, g_argv, g_environment;
static uint32_t *g_atexit;
static size_t g_atexit_count;
static uint32_t g_thread_local_callback;

void win32_arguments(int argc, char **argv)
{
    g_host_argc = argc;
    g_host_argv = argv;
}

// argv[0] is where a windows install keeps the exe; the rest are our args, steam's included
static void build_arguments(void)
{
    if (g_argv)
        return;

    int count = g_host_argc > 0 ? g_host_argc : 1;
    uint32_t list = rt_calloc((uint32_t)count + 1, 4);

    st32(list, rt_strdup(GAME_EXECUTABLE));
    for (int i = 1; i < count; i++)
        st32(list + 4 * (uint32_t)i, rt_strdup(g_host_argv[i]));

    st32(g_argc = rt_malloc(4), (uint32_t)count);
    st32(g_argv = rt_malloc(4), list);
}

static void build_environment(void)
{
    if (g_environment)
        return;

    char **entries = win32_environment();
    size_t count = 0;
    while (entries[count])
        count++;

    g_environment = rt_calloc((uint32_t)count + 1, 4);
    for (size_t i = 0; i < count; i++)
        st32(g_environment + 4 * (uint32_t)i, rt_strdup(entries[i]));
}

CDECL(ucrt, _set_app_type, uint32_t type) { return 0; }
CDECL(ucrt, __setusermatherr, uint32_t handler) { return 0; }

CDECL(ucrt, _configure_narrow_argv, uint32_t mode)
{
    build_arguments();
    return 0;
}

CDECL(ucrt, _initialize_narrow_environment)
{
    build_environment();
    return 0;
}

CDECL(ucrt, getenv, uint32_t name)
{
    size_t length = strlen(text(name));
    build_environment();

    for (uint32_t entry = g_environment, value; (value = ld32(entry)); entry += 4)
        if (strncasecmp(text(value), text(name), length) == 0 && text(value)[length] == '=')
            return value + (uint32_t)length + 1;

    return 0;
}

// always the "C" locale, shared unless a thread asks otherwise
CDECL(ucrt, _configthreadlocale, int32_t type)
{
    static uint32_t current = 2;
    uint32_t previous = current;

    if (type == 1 || type == 2)
        current = (uint32_t)type;

    return type == 0 || type == 1 || type == 2 || type == -1 ? previous : (uint32_t)-1;
}

CDECL(ucrt, __p___argc) { build_arguments(); return g_argc; }
CDECL(ucrt, __p___argv) { build_arguments(); return g_argv; }
CDECL(ucrt, _get_initial_narrow_environment) { build_environment(); return g_environment; }

// static initializers: skip empty entries; the checked variant stops at the first failure
CDECL(ucrt, _initterm, uint32_t first, uint32_t last)
{
    for (uint32_t entry = first; entry < last; entry += 4)
        if (ld32(entry))
            rt_invoke(c, ld32(entry));

    return 0;
}

CDECL(ucrt, _initterm_e, uint32_t first, uint32_t last)
{
    for (uint32_t entry = first; entry < last; entry += 4) {
        if (!ld32(entry))
            continue;

        rt_invoke(c, ld32(entry));

        if (c->eax)
            return c->eax;
    }
    return 0;
}

// _onexit_table_t: first, next free, end of a guest array
CDECL(ucrt, _initialize_onexit_table, uint32_t table)
{
    if (!table)
        return (uint32_t)-1;

    st32(table, 0);
    st32(table + 4, 0);
    st32(table + 8, 0);
    return 0;
}

CDECL(ucrt, _register_onexit_function, uint32_t table, uint32_t function)
{
    uint32_t first = ld32(table), next = ld32(table + 4), end = ld32(table + 8);

    if (next == end) {
        uint32_t count = (end - first) / 4, grown = count ? count * 2 : 32;
        uint32_t moved = rt_realloc(first, grown * 4);

        if (!moved)
            return (uint32_t)-1;

        next = moved + (next - first);
        first = moved;
        end = moved + grown * 4;
    }

    st32(next, function);
    st32(table, first);
    st32(table + 4, next + 4);
    st32(table + 8, end);
    return 0;
}

CDECL(ucrt, _crt_atexit, uint32_t function)
{
    g_atexit = realloc(g_atexit, (g_atexit_count + 1) * sizeof *g_atexit);
    g_atexit[g_atexit_count++] = function;
    return 0;
}

CDECL(ucrt, _register_thread_local_exe_atexit_callback, uint32_t callback)
{
    g_thread_local_callback = callback;
    return 0;
}

// ucrt exit: the exiting thread's thread_local dtors, atexit in reverse, then flush the streams
static void run_atexit(Cpu *c)
{
    if (g_thread_local_callback) {
        push32(c, 0);
        push32(c, RT_PROCESS_DETACH);
        push32(c, 0);
        rt_invoke(c, g_thread_local_callback);
        g_thread_local_callback = 0;
    }

    while (g_atexit_count)
        rt_invoke(c, g_atexit[--g_atexit_count]);

    ucrt_flush_all();
}

CDECL(ucrt, _cexit) { run_atexit(c); return 0; }
CDECL(ucrt, _c_exit) { return 0; }

void w32_ucrt_exit(Cpu *c)
{
    int status = (int)arg(c, 0);
    run_atexit(c);
    exit(status);
}

void w32_ucrt__exit(Cpu *c) { _exit((int)arg(c, 0)); }
// names the exception if one was left unhandled
static _Noreturn void ending(Cpu *c, const char *how)
{
    if (win32_ending())
        rt_fatal("%s on %s", how, win32_ending());

    rt_fatal("%s, called from 0x%08x", how, ld32(c->esp));
}

void w32_ucrt_abort(Cpu *c) { ending(c, "abort"); }
void w32_ucrt_terminate(Cpu *c) { ending(c, "terminate"); }
void w32_vcruntime___std_terminate(Cpu *c) { ending(c, "terminate"); }

// a pure virtual call (a bug in the caller) ends things like the msvc runtime does
void w32_vcruntime__purecall(Cpu *c) { ending(c, "pure virtual function call"); }

void w32_ucrt__invalid_parameter_noinfo_noreturn(Cpu *c)
{
    rt_fatal("invalid parameter, reported from 0x%08x", ld32(c->esp));
}

static void narrow(uint32_t wide, char *buffer, size_t size)
{
    size_t i = 0;
    for (uint16_t unit; i + 1 < size && (unit = ld16(wide + 2 * (uint32_t)i)); i++)
        buffer[i] = unit < 0x80 ? (char)unit : '?';
    buffer[i] = 0;
}

void w32_ucrt__wassert(Cpu *c)
{
    char message[512], file[512];
    narrow(arg(c, 0), message, sizeof message);
    narrow(arg(c, 1), file, sizeof file);
    rt_fatal("assertion failed: %s, %s:%u", message, file, arg(c, 2));
}

CDECL(ucrt, _beginthreadex, uint32_t security, uint32_t stack, uint32_t start, uint32_t argument, uint32_t flags,
      uint32_t id)
{
    uint32_t handle = win32_thread_create(c, stack, start, argument, id);

    if (!handle)
        st32(c->fs + TEB_ERRNO, ucrt_errno(EAGAIN));

    return handle;
}

// the startup code's __except filter: pass it on to the next handler
CDECL(ucrt, _seh_filter_exe, uint32_t code, uint32_t pointers) { return 0; }

// errno 1 to 34 match macos but for 11, EAGAIN in the ucrt, and 15 and 26, which it lacks; above that
// it numbers its own way
static const struct {
    uint32_t ucrt;
    int host;
} ERRNOS[] = {
    {11, EAGAIN}, {36, EDEADLK}, {38, ENAMETOOLONG}, {39, ENOLCK}, {40, ENOSYS}, {41, ENOTEMPTY}, {42, EILSEQ},
};

static bool shared_errno(int number) { return number > 0 && number <= 34 && number != 15 && number != 26; }

uint32_t ucrt_errno(int error)
{
    for (size_t i = 0; i < sizeof ERRNOS / sizeof *ERRNOS; i++)
        if (ERRNOS[i].host == error)
            return ERRNOS[i].ucrt;

    return shared_errno(error) ? (uint32_t)error : EINVAL;
}

static const char *message(uint32_t number)
{
    for (size_t i = 0; i < sizeof ERRNOS / sizeof *ERRNOS; i++)
        if (ERRNOS[i].ucrt == number)
            return strerror(ERRNOS[i].host);

    return shared_errno((int)number) ? strerror((int)number) : "Unknown error";
}

CDECL(ucrt, _errno) { return c->fs + TEB_ERRNO; }

CDECL(ucrt, _set_errno, uint32_t value)
{
    st32(c->fs + TEB_ERRNO, value);
    return 0;
}

CDECL(ucrt, strerror, uint32_t number)
{
    static uint32_t messages[256];
    uint32_t index = number < 256 ? number : 255;

    if (!messages[index])
        messages[index] = rt_strdup(message(number));

    return messages[index];
}

CDECL(ucrt, perror, uint32_t prefix)
{
    const char *head = prefix ? text(prefix) : "";
    fprintf(stderr, "%s%s%s\n", head, *head ? ": " : "", message(ld32(c->fs + TEB_ERRNO)));
    return 0;
}
