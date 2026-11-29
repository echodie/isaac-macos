#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#undef fopen
#undef freopen
#undef remove
#undef rename
#undef clock
#undef strftime

#include "exception.h"
#include "files.h"
#include "ucrt.h"
#include "win32.h"

// the game's lua 5.3.3 is ours too. its memory comes from the game's allocator, so every lua object
// has a guest address and pointers cross as they are. calls into the game's c functions note their
// frame; an error leaving them unwinds their seh frames like longjmp and restores the guest
// registers

static void *host(uint32_t va) { return va ? (void *)GUEST(va) : 0; }

static uint32_t guest(const void *pointer)
{
    uintptr_t at = (uintptr_t)pointer;

    if (!pointer)
        return 0;
    if (at - GUEST_BASE >= 0x100000000ull)
        rt_fatal("Lua handed out %p, outside guest memory", pointer);

    return (uint32_t)(at - GUEST_BASE);
}

// names lua builds from host constants get copied to guest memory once
static uint32_t guest_text(const char *text)
{
    static struct {
        const char *host;
        uint32_t copy;
    } *names;
    static size_t count;

    if (!text || (uintptr_t)text - GUEST_BASE < 0x100000000ull)
        return guest(text);

    for (size_t i = 0; i < count; i++)
        if (names[i].host == text)
            return names[i].copy;

    names = realloc(names, (count + 1) * sizeof *names);
    names[count] = (typeof(*names)){text, rt_strdup(text)};
    return names[count++].copy;
}

static lua_State *S(const Cpu *c, int i) { return host(arg(c, i)); }
static const char *T(const Cpu *c, int i) { return host(arg(c, i)); }
static int I(const Cpu *c, int i) { return (int)arg(c, i); }
static int64_t I64(const Cpu *c, int i) { return (int64_t)((uint64_t)arg(c, i + 1) << 32 | arg(c, i)); }
static double D(const Cpu *c, int i) { return f64_bits((uint64_t)arg(c, i + 1) << 32 | arg(c, i)); }

static void done(Cpu *c, uint32_t value) { cdecl_return(c, value); }

static void done64(Cpu *c, int64_t value)
{
    c->edx = (uint32_t)((uint64_t)value >> 32);
    cdecl_return(c, (uint32_t)value);
}

static void done_double(Cpu *c, double value)
{
    fpush(c, value);
    c->ret = pop32(c);
}

static void store_size(uint32_t out, size_t size)
{
    if (out)
        st32(out, (uint32_t)size);
}

//

typedef struct World {
    uint32_t alloc, data, panic;
} World;

static void *guest_alloc(void *data, void *block, size_t old, size_t size)
{
    const World *world = data;
    const uint32_t args[] = {world->data, guest(block), (uint32_t)old, (uint32_t)size};
    uint32_t moved = win32_call(rt_current(), world->alloc, 0, true, 4, args);
    return size ? host(moved) : 0;
}

static void *heap_alloc(void *data, void *block, size_t old, size_t size)
{
    if (!size) {
        rt_free(guest(block));
        return 0;
    }

    return host(rt_realloc(guest(block), (uint32_t)size));
}

static World *world_of(lua_State *L)
{
    void *world;
    lua_getallocf(L, &world);
    return world;
}

static int panic(lua_State *L)
{
    const World *world = world_of(L);

    if (world->panic)
        return lua_guest_call(L, world->panic);

    fprintf(stderr, "PANIC: unprotected error in call to Lua API (%s)\n", lua_tostring(L, -1));
    return 0;
}

//

typedef struct Frame {
    uint32_t esp, ebp, ebx, esi, edi, registration;
} Frame;

static _Thread_local Frame *t_frames;
static _Thread_local size_t t_frame_count, t_frame_room;

int lua_guest_call(lua_State *L, uint32_t function)
{
    Cpu *c = rt_current();

    if (t_frame_count == t_frame_room) {
        t_frame_room = t_frame_room ? 2 * t_frame_room : 64;
        t_frames = realloc(t_frames, t_frame_room * sizeof *t_frames);
    }

    t_frames[t_frame_count++] = (Frame){c->esp, c->ebp, c->ebx, c->esi, c->edi, ld32(c->fs)};

    const uint32_t args[] = {guest(L)};
    int results = (int)win32_call(c, function, 0, true, 1, args);

    t_frame_count--;
    return results;
}

size_t lua_guest_depth(void) { return t_frame_count; }

void lua_guest_unwind(size_t depth)
{
    if (t_frame_count <= depth)
        return;

    Cpu *c = rt_current();
    const Frame *frame = &t_frames[depth];

    if (ld32(c->fs) != frame->registration)
        win32_unwind(c, frame->registration, win32_exception(c, STATUS_LONGJUMP, 0, 0, 0));

    c->esp = frame->esp;
    c->ebp = frame->ebp;
    c->ebx = frame->ebx;
    c->esi = frame->esi;
    c->edi = frame->edi;
    t_frame_count = depth;
}

int lua_host_rand(void) { return (int)ucrt_rand_next(rt_current()); }
void lua_host_srand(unsigned int seed) { ucrt_rand_seed(rt_current(), seed); }

// %p prints like the 32-bit crt: eight uppercase hex digits
int lua_host_sprintf(char *buffer, size_t size, const char *format, ...)
{
    va_list list;
    va_start(list, format);

    int length;
    if (!strcmp(format, "%p")) {
        uintptr_t at = (uintptr_t)va_arg(list, void *);
        length = snprintf(buffer, size, "%08X", (uint32_t)(at - GUEST_BASE < 0x100000000ull ? at - GUEST_BASE : at));
    } else
        length = vsnprintf(buffer, size, format, list);

    va_end(list);
    return length;
}

FILE *lua_host_fopen(const char *path, const char *mode)
{
    char mapped[1024];

    if (!win32_host_path(path, mapped, sizeof mapped)) {
        errno = ENOENT;
        return 0;
    }

    return fopen(mapped, mode);
}

FILE *lua_host_freopen(const char *path, const char *mode, FILE *file)
{
    char mapped[1024];

    if (!path)
        return freopen(0, mode, file);

    if (!win32_host_path(path, mapped, sizeof mapped)) {
        fclose(file);
        errno = ENOENT;
        return 0;
    }

    return freopen(mapped, mode, file);
}

//

extern Lifted w32_lua_luaopen_base, w32_lua_luaopen_coroutine, w32_lua_luaopen_debug, w32_lua_luaopen_math,
    w32_lua_luaopen_string, w32_lua_luaopen_table, w32_lua_luaopen_utf8;

// the game's c functions are guest addresses; libraries it imports come back as host functions
static lua_CFunction function_of(uint32_t function)
{
    static const struct {
        Lifted *bridge;
        lua_CFunction open;
    } libraries[] = {
        {w32_lua_luaopen_base, luaopen_base},     {w32_lua_luaopen_coroutine, luaopen_coroutine},
        {w32_lua_luaopen_debug, luaopen_debug},   {w32_lua_luaopen_math, luaopen_math},
        {w32_lua_luaopen_string, luaopen_string}, {w32_lua_luaopen_table, luaopen_table},
        {w32_lua_luaopen_utf8, luaopen_utf8},
    };

    Lifted *bridge = function ? rt_lookup(function) : 0;

    for (size_t i = 0; bridge && i < sizeof libraries / sizeof *libraries; i++)
        if (libraries[i].bridge == bridge)
            return libraries[i].open;

    if (function >= 0xffff0000u)
        rt_fatal("the host function at 0x%08x is no Lua function", function);

    return (lua_CFunction)(uintptr_t)function;
}

// lua_pushfstring's own formats, each pushed through the host's so it reads like lua writes it
static const char *push_format(Cpu *c, lua_State *L, const char *format, int next)
{
    int pieces = 0;
    const char *at;

    while ((at = strchr(format, '%'))) {
        lua_checkstack(L, 2);
        lua_pushlstring(L, format, (size_t)(at - format));

        switch (at[1]) {
        case 's': {
            const char *text = T(c, next++);
            lua_pushstring(L, text ? text : "(null)");
            break;
        }
        case 'c':
            lua_pushfstring(L, "%c", I(c, next++));
            break;
        case 'd':
            lua_pushfstring(L, "%d", I(c, next++));
            break;
        case 'U':
            lua_pushfstring(L, "%U", (long)I(c, next++));
            break;
        case 'I':
            lua_pushfstring(L, "%I", (lua_Integer)I64(c, next));
            next += 2;
            break;
        case 'f':
            lua_pushfstring(L, "%f", D(c, next));
            next += 2;
            break;
        case 'p':
            lua_pushfstring(L, "%p", (void *)GUEST(arg(c, next++)));
            break;
        case '%':
            lua_pushstring(L, "%");
            break;
        default:
            lua_pushfstring(L, (char[]){'%', at[1], 0});
            break;
        }

        pieces += 2;
        format = at + 2;
    }

    lua_pushstring(L, format);
    lua_concat(L, pieces + 1);
    return lua_tostring(L, -1);
}

// lua_Debug as the guest has it: short_src (60) at 36, then i_ci, which '>' leaves alone
static void debug_from(uint32_t ar, lua_Debug *debug)
{
    memset(debug, 0, sizeof *debug);
    debug->i_ci = host(ld32(ar + 96));
}

static void debug_to(const lua_Debug *debug, uint32_t ar)
{
    st32(ar, (uint32_t)debug->event);
    st32(ar + 4, guest_text(debug->name));
    st32(ar + 8, guest_text(debug->namewhat));
    st32(ar + 12, guest_text(debug->what));
    st32(ar + 16, guest_text(debug->source));
    st32(ar + 20, (uint32_t)debug->currentline);
    st32(ar + 24, (uint32_t)debug->linedefined);
    st32(ar + 28, (uint32_t)debug->lastlinedefined);
    st8(ar + 32, debug->nups);
    st8(ar + 33, debug->nparams);
    st8(ar + 34, (uint8_t)debug->isvararg);
    st8(ar + 35, (uint8_t)debug->istailcall);
    memcpy(text(ar + 36), debug->short_src, LUA_IDSIZE);
}

//

#define BRIDGE(name) void w32_lua_##name(Cpu *c)

BRIDGE(lua_newstate)
{
    World *world = calloc(1, sizeof *world);
    *world = (World){arg(c, 0), arg(c, 1), 0};

    lua_State *L = lua_newstate(guest_alloc, world);
    if (!L)
        free(world);

    done(c, guest(L));
}

BRIDGE(luaL_newstate)
{
    World *world = calloc(1, sizeof *world);
    lua_State *L = lua_newstate(heap_alloc, world);

    if (L)
        lua_atpanic(L, panic);
    else
        free(world);

    done(c, guest(L));
}

BRIDGE(lua_close)
{
    lua_State *L = S(c, 0);
    World *world = world_of(L);

    lua_close(L);
    free(world);
    done(c, 0);
}

BRIDGE(lua_atpanic)
{
    World *world = world_of(S(c, 0));
    uint32_t previous = world->panic;

    world->panic = arg(c, 1);
    lua_atpanic(S(c, 0), panic);
    done(c, previous);
}

BRIDGE(luaL_openlibs)
{
    luaL_openlibs(S(c, 0));
    done(c, 0);
}

BRIDGE(luaL_requiref)
{
    luaL_requiref(S(c, 0), T(c, 1), function_of(arg(c, 2)), I(c, 3));
    done(c, 0);
}

#define OPEN(library) \
    BRIDGE(luaopen_##library) { done(c, (uint32_t)luaopen_##library(S(c, 0))); }

OPEN(base)
OPEN(coroutine)
OPEN(debug)
OPEN(math)
OPEN(string)
OPEN(table)
OPEN(utf8)

BRIDGE(luaL_loadbufferx) { done(c, (uint32_t)luaL_loadbufferx(S(c, 0), T(c, 1), arg(c, 2), T(c, 3), T(c, 4))); }
BRIDGE(luaL_loadfilex) { done(c, (uint32_t)luaL_loadfilex(S(c, 0), T(c, 1), T(c, 2))); }

BRIDGE(lua_callk)
{
    if (arg(c, 4))
        rt_fatal("lua_callk with a continuation is not implemented");

    lua_callk(S(c, 0), I(c, 1), I(c, 2), 0, 0);
    done(c, 0);
}

BRIDGE(lua_pcallk)
{
    if (arg(c, 5))
        rt_fatal("lua_pcallk with a continuation is not implemented");

    done(c, (uint32_t)lua_pcallk(S(c, 0), I(c, 1), I(c, 2), I(c, 3), 0, 0));
}

BRIDGE(lua_pushcclosure)
{
    lua_pushcclosure(S(c, 0), function_of(arg(c, 1)), I(c, 2));
    done(c, 0);
}

BRIDGE(lua_pushfstring) { done(c, guest(push_format(c, S(c, 0), T(c, 1), 2))); }

BRIDGE(luaL_error)
{
    lua_State *L = S(c, 0);

    luaL_where(L, 1);
    push_format(c, L, T(c, 1), 2);
    lua_concat(L, 2);
    lua_error(L);
}

BRIDGE(luaL_argerror) { done(c, (uint32_t)luaL_argerror(S(c, 0), I(c, 1), T(c, 2))); }
BRIDGE(luaL_checkinteger) { done64(c, luaL_checkinteger(S(c, 0), I(c, 1))); }
BRIDGE(luaL_checknumber) { done_double(c, luaL_checknumber(S(c, 0), I(c, 1))); }

BRIDGE(luaL_checklstring)
{
    size_t length;
    const char *text = luaL_checklstring(S(c, 0), I(c, 1), &length);
    store_size(arg(c, 2), length);
    done(c, guest(text));
}

BRIDGE(luaL_tolstring)
{
    size_t length;
    const char *text = luaL_tolstring(S(c, 0), I(c, 1), &length);
    store_size(arg(c, 2), length);
    done(c, guest(text));
}

BRIDGE(lua_tolstring)
{
    size_t length = 0;
    const char *text = lua_tolstring(S(c, 0), I(c, 1), &length);
    if (text)
        store_size(arg(c, 2), length);
    done(c, guest(text));
}

BRIDGE(luaL_ref) { done(c, (uint32_t)luaL_ref(S(c, 0), I(c, 1))); }

BRIDGE(luaL_unref)
{
    luaL_unref(S(c, 0), I(c, 1), I(c, 2));
    done(c, 0);
}

BRIDGE(lua_getstack)
{
    lua_Debug debug;
    int found = lua_getstack(S(c, 0), I(c, 1), &debug);

    if (found)
        st32(arg(c, 2) + 96, guest(debug.i_ci));

    done(c, (uint32_t)found);
}

BRIDGE(lua_getinfo)
{
    lua_Debug debug;
    debug_from(arg(c, 2), &debug);

    int result = lua_getinfo(S(c, 0), T(c, 1), &debug);
    debug_to(&debug, arg(c, 2));
    if (*T(c, 1) != '>')
        st32(arg(c, 2) + 96, guest(debug.i_ci));
    done(c, (uint32_t)result);
}

BRIDGE(lua_newuserdata) { done(c, guest(lua_newuserdata(S(c, 0), arg(c, 1)))); }
BRIDGE(lua_touserdata) { done(c, guest(lua_touserdata(S(c, 0), I(c, 1)))); }
BRIDGE(lua_typename) { done(c, guest_text(lua_typename(S(c, 0), I(c, 1)))); }

BRIDGE(lua_pushinteger)
{
    lua_pushinteger(S(c, 0), (lua_Integer)I64(c, 1));
    done(c, 0);
}

BRIDGE(lua_pushnumber)
{
    lua_pushnumber(S(c, 0), D(c, 1));
    done(c, 0);
}

BRIDGE(lua_pushlstring) { done(c, guest(lua_pushlstring(S(c, 0), T(c, 1), arg(c, 2)))); }
BRIDGE(lua_pushstring) { done(c, guest(lua_pushstring(S(c, 0), T(c, 1)))); }
BRIDGE(lua_rawgeti) { done(c, (uint32_t)lua_rawgeti(S(c, 0), I(c, 1), (lua_Integer)I64(c, 2))); }
BRIDGE(lua_rawgetp) { done(c, (uint32_t)lua_rawgetp(S(c, 0), I(c, 1), host(arg(c, 2)))); }

BRIDGE(lua_rawsetp)
{
    lua_rawsetp(S(c, 0), I(c, 1), host(arg(c, 2)));
    done(c, 0);
}

#define VOID_1(name) \
    BRIDGE(name) \
    { \
        name(S(c, 0)); \
        done(c, 0); \
    }

#define VOID_2(name) \
    BRIDGE(name) \
    { \
        name(S(c, 0), I(c, 1)); \
        done(c, 0); \
    }

#define VOID_3(name) \
    BRIDGE(name) \
    { \
        name(S(c, 0), I(c, 1), I(c, 2)); \
        done(c, 0); \
    }

#define INT_1(name) \
    BRIDGE(name) { done(c, (uint32_t)name(S(c, 0))); }

#define INT_2(name) \
    BRIDGE(name) { done(c, (uint32_t)name(S(c, 0), I(c, 1))); }

#define INT_3(name) \
    BRIDGE(name) { done(c, (uint32_t)name(S(c, 0), I(c, 1), I(c, 2))); }

#define INT_4(name) \
    BRIDGE(name) { done(c, (uint32_t)name(S(c, 0), I(c, 1), I(c, 2), I(c, 3))); }

#define FIELD(name) \
    BRIDGE(name) { done(c, (uint32_t)name(S(c, 0), I(c, 1), T(c, 2))); }

#define SET_FIELD(name) \
    BRIDGE(name) \
    { \
        name(S(c, 0), I(c, 1), T(c, 2)); \
        done(c, 0); \
    }

VOID_1(lua_pushnil)
VOID_2(lua_pushboolean)
VOID_2(lua_pushvalue)
VOID_2(lua_settop)
VOID_2(lua_len)
VOID_2(lua_rawset)
VOID_3(lua_copy)
VOID_3(lua_createtable)
VOID_3(lua_rotate)
INT_1(lua_gettop)
INT_2(lua_absindex)
INT_2(lua_getmetatable)
INT_2(lua_gettable)
INT_2(lua_iscfunction)
INT_2(lua_isstring)
INT_2(lua_isuserdata)
INT_2(lua_rawget)
INT_2(lua_setmetatable)
INT_2(lua_toboolean)
INT_2(lua_type)
INT_3(lua_gc)
INT_3(lua_rawequal)
INT_4(lua_compare)
FIELD(lua_getfield)
SET_FIELD(lua_setfield)

BRIDGE(lua_getglobal) { done(c, (uint32_t)lua_getglobal(S(c, 0), T(c, 1))); }

BRIDGE(lua_setglobal)
{
    lua_setglobal(S(c, 0), T(c, 1));
    done(c, 0);
}

int lua_host_remove(const char *path)
{
    char mapped[1024];

    if (!win32_host_path(path, mapped, sizeof mapped)) {
        errno = ENOENT;
        return -1;
    }

    return remove(mapped);
}

int lua_host_rename(const char *from, const char *to)
{
    char source[1024], target[1024];

    if (!win32_host_path(from, source, sizeof source) || !win32_host_path(to, target, sizeof target)) {
        errno = ENOENT;
        return -1;
    }

    return rename(source, target);
}

static uint64_t g_started;

__attribute__((constructor)) static void started(void) { g_started = clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

// whole milliseconds, like the ucrt
clock_t lua_host_clock(void)
{
    return (clock_t)((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - g_started) / 1000000 * (CLOCKS_PER_SEC / 1000));
}

size_t lua_host_strftime(char *buffer, size_t size, const char *format, const struct tm *time)
{
    if (!strcmp(format, "%c"))
        format = "%m/%d/%y %H:%M:%S";
    else if (!strcmp(format, "%x"))
        format = "%m/%d/%y";
    else if (!strcmp(format, "%X"))
        format = "%H:%M:%S";

    return strftime(buffer, size, format, time);
}
