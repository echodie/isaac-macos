#include "win32.h"

// _Mtx_internal_imp_t: type, critical section (its srw word is the lock), owner, recursion depth
enum { MTX_TYPE = 0, MTX_LOCK = 8, MTX_THREAD = 40, MTX_COUNT = 44, MTX_PLAIN = 1, MTX_RECURSIVE = 0x100 };

enum { THRD_SUCCESS, THRD_NOMEM, THRD_TIMEDOUT, THRD_BUSY, THRD_ERROR };

static uint32_t me(const Cpu *c) { return ld32(c->fs + TEB_THREAD_ID); }

void w32_msvcp__Mtx_init_in_situ(Cpu *c)
{
    uint32_t mutex = arg(c, 0);

    st32(mutex + MTX_TYPE, arg(c, 1));
    st32(mutex + 4, 0);
    st32(mutex + MTX_LOCK, 0);
    st32(mutex + MTX_THREAD, 0xffffffffu);
    st32(mutex + MTX_COUNT, 0);
    cdecl_return(c, 0);
}

CDECL(msvcp, _Mtx_destroy_in_situ, uint32_t mutex) { return 0; }

// a plain mutex its owner locks again just counts, like the stl's
CDECL(msvcp, _Mtx_lock, uint32_t mutex)
{
    if (ld32(mutex + MTX_THREAD) != me(c)) {
        while (ld32(mutex + MTX_LOCK))
            win32_wait_release();
        st32(mutex + MTX_LOCK, 1);
    }

    uint32_t count = ld32(mutex + MTX_COUNT) + 1;
    bool plain = (ld32(mutex + MTX_TYPE) & ~MTX_RECURSIVE) == MTX_PLAIN;

    if (count > 1 && !plain && !(ld32(mutex + MTX_TYPE) & MTX_RECURSIVE))
        return THRD_BUSY;

    st32(mutex + MTX_COUNT, count);
    st32(mutex + MTX_THREAD, me(c));
    return THRD_SUCCESS;
}

CDECL(msvcp, _Mtx_unlock, uint32_t mutex)
{
    uint32_t count = ld32(mutex + MTX_COUNT) - 1;
    st32(mutex + MTX_COUNT, count);

    if (!count) {
        st32(mutex + MTX_THREAD, 0xffffffffu);
        st32(mutex + MTX_LOCK, 0);
        win32_released();
    }
    return 0;
}

CDECL(msvcp, _Thrd_yield)
{
    if (rt_waiting)
        rt_yield();
    return 0;
}

enum { LOCKS = 8 };

static uint32_t g_owner[LOCKS], g_depth[LOCKS];

THISCALL(msvcp, lockit, "??0_Lockit@std@@QAE@H@Z", uint32_t kind)
{
    uint32_t index = kind < LOCKS ? kind : 0;

    st32(self, kind);

    while (g_depth[index] && g_owner[index] != me(c))
        win32_wait_release();

    g_owner[index] = me(c);
    g_depth[index]++;
    return self;
}

THISCALL(msvcp, unlockit, "??1_Lockit@std@@QAE@XZ")
{
    uint32_t kind = ld32(self), index = kind < LOCKS ? kind : 0;

    if (--g_depth[index] == 0) {
        g_owner[index] = 0;
        win32_released();
    }
    return 0;
}

CXX_CDECL(msvcp, throw_c_error, "?_Throw_C_error@std@@YAXH@Z", uint32_t code)
{
    if (code == THRD_BUSY)
        win32_throw(c, "std::system_error", "device or resource busy");

    if (code == THRD_ERROR)
        win32_throw(c, "std::system_error", "invalid argument");

    if (code == THRD_NOMEM || code == THRD_TIMEDOUT)
        win32_throw(c, "std::system_error", "resource unavailable try again");

    rt_fatal("_Throw_C_error got %u, called from 0x%08x", code, ld32(c->esp));
}
