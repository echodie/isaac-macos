#include <string.h>

#include "handles.h"
#include "system.h"
#include "win32.h"

// the token only says who the user is; no privileges, so the game's large page allocator sticks to
// normal pages
enum { ERROR_NO_SUCH_PRIVILEGE = 1313, ERROR_NOT_ALL_ASSIGNED = 1300 };

STDCALL(advapi32, OpenProcessToken, uint32_t process, uint32_t access, uint32_t token)
{
    st32(token, PROCESS_TOKEN);
    return 1;
}

STDCALL(advapi32, LookupPrivilegeValueA, uint32_t system, uint32_t name, uint32_t luid)
{
    set_last_error(c, ERROR_NO_SUCH_PRIVILEGE);
    return 0;
}

STDCALL(advapi32, AdjustTokenPrivileges, uint32_t token, uint32_t disable_all, uint32_t state, uint32_t length,
        uint32_t previous, uint32_t returned)
{
    set_last_error(c, ERROR_NOT_ALL_ASSIGNED);
    return 1;
}

STDCALL(userenv, GetUserProfileDirectoryA, uint32_t token, uint32_t directory, uint32_t size)
{
    const char *profile = win32_variable("USERPROFILE");
    uint32_t needed = (uint32_t)strlen(profile) + 1, room = ld32(size);

    st32(size, needed);

    if (!directory || room < needed) {
        set_last_error(c, 122);
        return 0;
    }

    memcpy(text(directory), profile, needed);
    return 1;
}
