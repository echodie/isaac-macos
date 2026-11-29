#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "gl.h"
#include "image.h"
#include "msvcp.h"
#include "system.h"
#include "win32.h"

// the process's dlls: imported ones, ones looked up by name, and what GetProcAddress gives beyond
// the imports
typedef struct Export {
    const char *dll, *name;
    Lifted *function;
    uint16_t ordinal;
} Export;

extern Lifted w32_kernel32_InitializeConditionVariable, w32_kernel32_SleepConditionVariableCS,
    w32_kernel32_WakeAllConditionVariable, w32_kernel32_WakeConditionVariable, w32_userenv_GetUserProfileDirectoryA,
    w32_dinput8_DirectInput8Create, w32_xinput_XInputGetState, w32_xinput_XInputSetState,
    w32_xinput_XInputGetCapabilities, w32_xinput_XInputGetStateEx, w32_xinput_XInputGetCapabilitiesEx,
    w32_dbghelp_MiniDumpWriteDump;

static const Export g_exports[] = {
    {"kernel32.dll", "InitializeConditionVariable", w32_kernel32_InitializeConditionVariable, 0},
    {"kernel32.dll", "SleepConditionVariableCS", w32_kernel32_SleepConditionVariableCS, 0},
    {"kernel32.dll", "WakeAllConditionVariable", w32_kernel32_WakeAllConditionVariable, 0},
    {"kernel32.dll", "WakeConditionVariable", w32_kernel32_WakeConditionVariable, 0},
    {"api-ms-win-core-synch-l1-2-0.dll", "InitializeConditionVariable", w32_kernel32_InitializeConditionVariable, 0},
    {"api-ms-win-core-synch-l1-2-0.dll", "SleepConditionVariableCS", w32_kernel32_SleepConditionVariableCS, 0},
    {"api-ms-win-core-synch-l1-2-0.dll", "WakeAllConditionVariable", w32_kernel32_WakeAllConditionVariable, 0},
    {"api-ms-win-core-synch-l1-2-0.dll", "WakeConditionVariable", w32_kernel32_WakeConditionVariable, 0},
    {"userenv.dll", "GetUserProfileDirectoryA", w32_userenv_GetUserProfileDirectoryA, 0},
    {"dbghelp.dll", "MiniDumpWriteDump", w32_dbghelp_MiniDumpWriteDump, 0},
    {"dinput8.dll", "DirectInput8Create", w32_dinput8_DirectInput8Create, 1},
    {"xinput1_4.dll", "XInputGetState", w32_xinput_XInputGetState, 2},
    {"xinput1_4.dll", "XInputSetState", w32_xinput_XInputSetState, 3},
    {"xinput1_4.dll", "XInputGetCapabilities", w32_xinput_XInputGetCapabilities, 4},
    {"xinput1_4.dll", 0, w32_xinput_XInputGetStateEx, 100},
    {"xinput1_4.dll", 0, w32_xinput_XInputGetCapabilitiesEx, 108},
};

static const char *const g_system[] = {
    "api-ms-win-core-synch-l1-2-0.dll", "dinput8.dll", "kernelbase.dll", "ntdll.dll", "userenv.dll", "xinput1_4.dll",
};

static const char *const g_game_directory[] = {
    "dbghelp.dll", "EOSSDK-Win32-Shipping.dll", "libcurl.dll", "Lua5.3.3r.dll", "OpenAL32.dll", "steam_api.dll",
};

typedef struct Module {
    char *name;
    uint32_t handle;
} Module;

static Module *g_modules;
static size_t g_module_count;

static void add(const char *name)
{
    for (size_t i = 0; i < g_module_count; i++)
        if (!strcasecmp(g_modules[i].name, name))
            return;

    g_modules = realloc(g_modules, (g_module_count + 1) * sizeof *g_modules);
    g_modules[g_module_count++] = (Module){strdup(name), rt_allocate(0x1000)};
}

static void load(void)
{
    if (g_modules)
        return;

    for (uint32_t i = 0; i < rt_import_count; i++)
        add(rt_imports[i].dll);

    for (size_t i = 0; i < sizeof g_system / sizeof *g_system; i++)
        add(g_system[i]);
}

static const Module *by_handle(uint32_t handle)
{
    load();

    for (size_t i = 0; i < g_module_count; i++)
        if (g_modules[i].handle == handle)
            return &g_modules[i];

    return 0;
}

// GetModuleFileName: the game's dlls next to it, the rest in syswow64
static void path_of(const Module *module, char *path, size_t size)
{
    if (!module) {
        snprintf(path, size, "%s", GAME_EXECUTABLE);
        return;
    }

    for (size_t i = 0; i < sizeof g_game_directory / sizeof *g_game_directory; i++)
        if (!strcasecmp(g_game_directory[i], module->name)) {
            snprintf(path, size, "%s\\%s", GAME_DIRECTORY, g_game_directory[i]);
            return;
        }

    snprintf(path, size, "C:\\Windows\\SYSTEM32\\%s", module->name);
}

// a bare name matches the file name (.dll implied); a path has to match the module's own
static const Module *by_name(const char *name)
{
    load();

    bool directory = strpbrk(name, "\\/");
    size_t length = strlen(name);
    bool extension = length > 4 && !strcasecmp(name + length - 4, ".dll");

    if (directory) {
        char path[1024];

        for (size_t i = 0; i < g_module_count; i++) {
            path_of(&g_modules[i], path, sizeof path);
            if (!strcasecmp(path, name))
                return &g_modules[i];
        }
        return 0;
    }

    for (size_t i = 0; i < g_module_count; i++) {
        const char *module = g_modules[i].name;

        if (extension ? !strcasecmp(module, name) : !strncasecmp(module, name, length) && !strcasecmp(module + length, ".dll"))
            return &g_modules[i];
    }

    return 0;
}

static bool is_executable(const char *name)
{
    char path[1024];
    path_of(0, path, sizeof path);
    return !strcasecmp(name, "isaac-ng.exe") || !strcasecmp(name, "isaac-ng") || !strcasecmp(name, path);
}

static uint32_t handle_of(Cpu *c, const char *name)
{
    if (!name || is_executable(name))
        return IMAGE_BASE;

    const Module *module = by_name(name);

    if (!module)
        set_last_error(c, 126);

    return module ? module->handle : 0;
}

STDCALL(kernel32, GetModuleHandleA, uint32_t name) { return handle_of(c, name ? text(name) : 0); }

STDCALL(kernel32, GetModuleHandleW, uint32_t name)
{
    char *narrow = name ? utf8_from_wide(name) : 0;
    uint32_t handle = handle_of(c, narrow);
    free(narrow);
    return handle;
}

// FROM_ADDRESS asks for the module holding an address
STDCALL(kernel32, GetModuleHandleExW, uint32_t flags, uint32_t name, uint32_t out)
{
    uint32_t handle;

    if (flags & 4) {
        handle = name - IMAGE_BASE < IMAGE_SIZE ? IMAGE_BASE : 0;
        if (!handle)
            set_last_error(c, 126);
    } else {
        char *narrow = name ? utf8_from_wide(name) : 0;
        handle = handle_of(c, narrow);
        free(narrow);
    }

    if (out)
        st32(out, handle);

    return handle != 0;
}

STDCALL(kernel32, LoadLibraryA, uint32_t name) { return name ? handle_of(c, text(name)) : 0; }
STDCALL(kernel32, FreeLibrary, uint32_t module) { return 1; }

// an ordinal is a pointer with a zero upper half
STDCALL(kernel32, GetProcAddress, uint32_t handle, uint32_t name)
{
    const Module *module = by_handle(handle);
    bool ordinal = name < 0x10000;

    if (!module) {
        set_last_error(c, 127);
        return 0;
    }

    for (size_t i = 0; i < sizeof g_exports / sizeof *g_exports; i++)
        if (!strcasecmp(g_exports[i].dll, module->name) &&
            (ordinal ? g_exports[i].ordinal == name : g_exports[i].name && !strcmp(g_exports[i].name, text(name))))
            return rt_token(g_exports[i].function);

    if (ordinal) {
        set_last_error(c, 127);
        return 0;
    }

    if (!strcasecmp(module->name, "opengl32.dll") && gl_proc_address(text(name)))
        return gl_proc_address(text(name));

    for (uint32_t i = 0; i < rt_import_count; i++)
        if (!strcasecmp(rt_imports[i].dll, module->name) && rt_imports[i].name && !strcmp(rt_imports[i].name, text(name)))
            return rt_token(rt_imports[i].function);

    set_last_error(c, 127);
    return 0;
}

// length without the terminator; a path that doesn't fit gets cut, still terminated, and returns
// the buffer size
static uint32_t module_path(Cpu *c, uint32_t handle, char *path, size_t size)
{
    if (handle && handle != IMAGE_BASE && !by_handle(handle)) {
        set_last_error(c, 126);
        return 0;
    }

    path_of(handle && handle != IMAGE_BASE ? by_handle(handle) : 0, path, size);
    return (uint32_t)strlen(path);
}

STDCALL(kernel32, GetModuleFileNameA, uint32_t handle, uint32_t buffer, uint32_t size)
{
    char path[1024];
    uint32_t length = module_path(c, handle, path, sizeof path);

    if (!length || !size)
        return 0;

    if (length >= size) {
        memcpy(text(buffer), path, size - 1);
        text(buffer)[size - 1] = 0;
        set_last_error(c, 122);
        return size;
    }

    memcpy(text(buffer), path, length + 1);
    return length;
}

STDCALL(kernel32, GetModuleFileNameW, uint32_t handle, uint32_t buffer, uint32_t size)
{
    char path[1024];

    if (!module_path(c, handle, path, sizeof path) || !size)
        return 0;

    uint32_t units = wide_from_utf8(buffer, size, path);

    if (units >= size) {
        set_last_error(c, 122);
        return size;
    }

    return units;
}

STDCALL(kernel32, K32GetModuleInformation, uint32_t process, uint32_t handle, uint32_t info, uint32_t size)
{
    if (handle != IMAGE_BASE || size < 12) {
        set_last_error(c, handle != IMAGE_BASE ? 126 : 24);
        return 0;
    }

    st32(info, IMAGE_BASE);
    st32(info + 4, IMAGE_SIZE);
    st32(info + 8, IMAGE_ENTRY);
    return 1;
}

// nt device path form
STDCALL(kernel32, K32GetProcessImageFileNameA, uint32_t process, uint32_t buffer, uint32_t size)
{
    char path[1024];
    int length = snprintf(path, sizeof path, "\\Device\\HarddiskVolume1%s", &GAME_EXECUTABLE[2]);

    if ((uint32_t)length >= size) {
        set_last_error(c, 122);
        return 0;
    }

    memcpy(text(buffer), path, (size_t)length + 1);
    return (uint32_t)length;
}

// the only imported variable: the id of the c++ library's codecvt facet
uint32_t rt_data_import(const char *dll, const char *name)
{
    if (!strcasecmp(dll, "msvcp140.dll") && !strcmp(name, "?id@?$codecvt@DDU_Mbstatet@@@std@@2V0locale@2@A"))
        return msvcp_codecvt_id();

    rt_fatal("%s!%s is a variable the host does not provide", dll, name);
}
