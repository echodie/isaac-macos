#include <stdlib.h>

#include "handles.h"
#include "win32.h"

// handles are multiples of four, like windows gives them
#define FIRST 0x100u

typedef struct Entry {
    HandleKind kind;
    void *object;
    void (*close)(void *object);
} Entry;

static Entry *g_entries;
static uint32_t g_count;

static Entry *entry(uint32_t handle)
{
    uint32_t index = (handle - FIRST) / 4;
    return handle >= FIRST && handle % 4 == 0 && index < g_count && g_entries[index].kind ? &g_entries[index] : 0;
}

uint32_t win32_handle_new(HandleKind kind, void *object, void (*close)(void *object))
{
    uint32_t index = 0;
    while (index < g_count && g_entries[index].kind)
        index++;

    if (index == g_count)
        g_entries = realloc(g_entries, ++g_count * sizeof *g_entries);

    g_entries[index] = (Entry){kind, object, close};
    return FIRST + index * 4;
}

void *win32_handle(uint32_t handle, HandleKind kind)
{
    Entry *found = entry(handle);
    return found && found->kind == kind ? found->object : 0;
}

bool win32_handle_close(uint32_t handle)
{
    Entry *found = entry(handle);

    if (!found)
        return false;

    Entry closed = *found;
    *found = (Entry){0};

    if (closed.close)
        closed.close(closed.object);

    return true;
}

STDCALL(kernel32, CloseHandle, uint32_t handle)
{
    if (handle == PSEUDO_PROCESS || handle == PSEUDO_THREAD || handle == PROCESS_TOKEN)
        return 1;

    if (!win32_handle_close(handle)) {
        set_last_error(c, 6);
        return 0;
    }

    return 1;
}
