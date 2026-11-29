#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "eos_bridge.h"
#include "files.h"

static __thread Cpu *t_cpu;

static void deliver_logs(Cpu *c);

void eos_enter(Cpu *c)
{
    t_cpu = c;
    deliver_logs(c);
}

//

void *eos_scratch(EosScratch *scratch, size_t size)
{
    void *block = calloc(1, size ? size : 1);
    scratch->blocks = realloc(scratch->blocks, (scratch->count + 1) * sizeof *scratch->blocks);
    scratch->blocks[scratch->count++] = block;
    return block;
}

void eos_scratch_free(EosScratch *scratch)
{
    for (size_t i = 0; i < scratch->count; i++)
        free(scratch->blocks[i]);

    free(scratch->blocks);
    *scratch = (EosScratch){0};
}

void **eos_handles(EosScratch *scratch, uint32_t array, uint32_t count)
{
    if (!array)
        return NULL;

    void **handles = eos_scratch(scratch, count * sizeof *handles);
    for (uint32_t i = 0; i < count; i++)
        handles[i] = win32_object(ld32(array + 4 * i));
    return handles;
}

const char **eos_strings(EosScratch *scratch, uint32_t array, uint32_t count)
{
    if (!array)
        return NULL;

    const char **strings = eos_scratch(scratch, count * sizeof *strings);
    for (uint32_t i = 0; i < count; i++)
        strings[i] = eos_pointer(ld32(array + 4 * i));
    return strings;
}

//

uint32_t eos_guest_alloc(EosGuest *memory, uint32_t size)
{
    uint32_t block = rt_calloc(1, size ? size : 1);
    memory->blocks = realloc(memory->blocks, (memory->count + 1) * sizeof *memory->blocks);
    memory->blocks[memory->count++] = block;
    return block;
}

uint32_t eos_out_bytes(EosGuest *memory, const void *data, uint32_t size)
{
    if (!data)
        return 0;

    uint32_t block = eos_guest_alloc(memory, size);
    memcpy((void *)GUEST(block), data, size);
    return block;
}

uint32_t eos_guest_string(EosGuest *memory, const char *text)
{
    return text ? eos_out_bytes(memory, text, (uint32_t)strlen(text) + 1) : 0;
}

uint32_t eos_out_handles(EosGuest *memory, void *const *handles, uint32_t count)
{
    if (!handles)
        return 0;

    uint32_t array = eos_guest_alloc(memory, 4 * count);
    for (uint32_t i = 0; i < count; i++)
        st32(array + 4 * i, win32_object_number(handles[i]));
    return array;
}

uint32_t eos_out_strings(EosGuest *memory, const char *const *strings, uint32_t count)
{
    if (!strings)
        return 0;

    uint32_t array = eos_guest_alloc(memory, 4 * count);
    for (uint32_t i = 0; i < count; i++)
        st32(array + 4 * i, eos_guest_string(memory, strings[i]));
    return array;
}

void eos_guest_free(EosGuest *memory)
{
    for (size_t i = 0; i < memory->count; i++)
        rt_free(memory->blocks[i]);

    free(memory->blocks);
    *memory = (EosGuest){0};
}

//

typedef struct Copy {
    uint32_t guest;
    void *host;
    EosGuest memory;
} Copy;

static Copy *g_copies;
static size_t g_copy_count;

void eos_keep(uint32_t guest, void *host, EosGuest *memory)
{
    if (!guest) {
        eos_guest_free(memory);
        return;
    }

    g_copies = realloc(g_copies, (g_copy_count + 1) * sizeof *g_copies);
    g_copies[g_copy_count++] = (Copy){guest, host, *memory};
}

void *eos_take(uint32_t guest)
{
    for (size_t i = 0; guest && i < g_copy_count; i++)
        if (g_copies[i].guest == guest) {
            void *host = g_copies[i].host;
            eos_guest_free(&g_copies[i].memory);
            g_copies[i] = g_copies[--g_copy_count];
            return host;
        }

    return NULL;
}

//

struct EosCallback {
    uint32_t function, client;
    bool notify;
};

typedef struct Notification {
    EOS_NotificationId id;
    EosCallback *callback;
} Notification;

static Notification *g_notifications;
static size_t g_notification_count;

EosCallback *eos_callback(uint32_t function, uint32_t client, bool notify)
{
    EosCallback *callback = malloc(sizeof *callback);
    *callback = (EosCallback){function, client, notify};
    return callback;
}

uint32_t eos_client(const EosCallback *callback) { return callback->client; }

// eos calls back from Platform_Tick on the game thread, inside a thunk that set t_cpu
void eos_call(EosCallback *callback, uint32_t info)
{
    if (!t_cpu)
        rt_fatal("an EOS callback came on a thread the game did not call the SDK from");

    win32_call(t_cpu, callback->function, 0, false, 1, &info);
}

void eos_finish(EosCallback *callback, EOS_EResult result)
{
    if (!callback->notify && EOS_EResult_IsOperationComplete(result))
        free(callback);
}

void eos_notify(EOS_NotificationId id, EosCallback *callback)
{
    if (!callback)
        return;

    if (id == EOS_INVALID_NOTIFICATIONID) {
        free(callback);
        return;
    }

    g_notifications = realloc(g_notifications, (g_notification_count + 1) * sizeof *g_notifications);
    g_notifications[g_notification_count++] = (Notification){id, callback};
}

void eos_unnotify(EOS_NotificationId id)
{
    for (size_t i = 0; i < g_notification_count; i++)
        if (g_notifications[i].id == id) {
            free(g_notifications[i].callback);
            g_notifications[i] = g_notifications[--g_notification_count];
            return;
        }
}

//

// the value is a union picked by ValueType: key at 4, value at 8, type at 16
void eos_in_EOS_Lobby_AttributeData(EosScratch *scratch, EOS_Lobby_AttributeData *to, uint32_t from)
{
    to->ApiVersion = (int32_t)ld32(from);
    to->Key = eos_pointer(ld32(from + 4));
    to->ValueType = (EOS_ELobbyAttributeType)ld32(from + 16);

    switch (to->ValueType) {
    case EOS_AT_BOOLEAN: to->Value.AsBool = (EOS_Bool)ld32(from + 8); break;
    case EOS_AT_INT64: to->Value.AsInt64 = (int64_t)ld64(from + 8); break;
    case EOS_AT_DOUBLE: to->Value.AsDouble = eos_ld_double(from + 8); break;
    case EOS_AT_STRING: to->Value.AsUtf8 = eos_pointer(ld32(from + 8)); break;
    default: break;
    }
}

EOS_Lobby_AttributeData *eos_in_new_EOS_Lobby_AttributeData(EosScratch *scratch, uint32_t from, uint32_t count)
{
    if (!from)
        return NULL;

    EOS_Lobby_AttributeData *to = eos_scratch(scratch, count * sizeof *to);
    for (uint32_t i = 0; i < count; i++)
        eos_in_EOS_Lobby_AttributeData(scratch, &to[i], from + i * 24);
    return to;
}

void eos_out_EOS_Lobby_AttributeData(EosGuest *memory, uint32_t to, const EOS_Lobby_AttributeData *from)
{
    st32(to, (uint32_t)from->ApiVersion);
    st32(to + 4, eos_guest_string(memory, from->Key));
    st32(to + 16, (uint32_t)from->ValueType);

    switch (from->ValueType) {
    case EOS_AT_BOOLEAN: st32(to + 8, (uint32_t)from->Value.AsBool); break;
    case EOS_AT_INT64: st64(to + 8, (uint64_t)from->Value.AsInt64); break;
    case EOS_AT_DOUBLE: eos_st_double(to + 8, from->Value.AsDouble); break;
    case EOS_AT_STRING: st32(to + 8, eos_guest_string(memory, from->Value.AsUtf8)); break;
    default: break;
    }
}

uint32_t eos_out_new_EOS_Lobby_AttributeData(EosGuest *memory, const EOS_Lobby_AttributeData *from, uint32_t count)
{
    if (!from)
        return 0;

    uint32_t to = eos_guest_alloc(memory, count * 24);
    for (uint32_t i = 0; i < count; i++)
        eos_out_EOS_Lobby_AttributeData(memory, to + i * 24, &from[i]);
    return to;
}

//

// eos logs from its own threads; warnings and errors always go to our log, and the game hears what
// it asked for on its thread at the next eos call
typedef struct Log {
    char *category, *message;
    EOS_ELogLevel level;
} Log;

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static Log *g_logs;
static size_t g_log_count;
static uint32_t g_logger;
static EOS_ELogLevel g_game_level;
static bool g_logging;

static void EOS_CALL logged(const EOS_LogMessage *message)
{
    if (message->Level <= EOS_LOG_Warning)
        fprintf(stderr, "isaac: eos %s: %s\n", message->Category, message->Message);

    if (message->Level > g_game_level)
        return;

    pthread_mutex_lock(&g_log_lock);
    g_logs = realloc(g_logs, (g_log_count + 1) * sizeof *g_logs);
    g_logs[g_log_count++] = (Log){strdup(message->Category ? message->Category : ""),
                                  strdup(message->Message ? message->Message : ""), message->Level};
    pthread_mutex_unlock(&g_log_lock);
}

static void deliver_logs(Cpu *c)
{
    if (g_logging)
        return;

    pthread_mutex_lock(&g_log_lock);
    Log *logs = g_logs;
    size_t count = g_log_count;
    g_logs = NULL;
    g_log_count = 0;
    pthread_mutex_unlock(&g_log_lock);

    g_logging = true;

    for (size_t i = 0; i < count; i++) {
        if (g_logger) {
            EosGuest memory = {0};
            EOS_LogMessage message = {logs[i].category, logs[i].message, logs[i].level};
            uint32_t guest = eos_out_new_EOS_LogMessage(&memory, &message, 1);
            win32_call(c, g_logger, 0, false, 1, &guest);
            eos_guest_free(&memory);
        }

        free(logs[i].category);
        free(logs[i].message);
    }

    g_logging = false;
    free(logs);
}

void w32_eos_EOS_Logging_SetCallback(Cpu *c) LINK(eos, "_EOS_Logging_SetCallback@4");
void w32_eos_EOS_Logging_SetCallback(Cpu *c)
{
    eos_enter(c);
    g_logger = arg(c, 0);
    stdcall_return(c, EOS_Success, 1);
}

// the game's level only filters what it hears; ours never drops below warnings
void w32_eos_EOS_Logging_SetLogLevel(Cpu *c) LINK(eos, "_EOS_Logging_SetLogLevel@8");
void w32_eos_EOS_Logging_SetLogLevel(Cpu *c)
{
    eos_enter(c);
    EOS_ELogLevel level = (EOS_ELogLevel)arg(c, 1);

    if (level > g_game_level)
        g_game_level = level;

    EOS_EResult result = EOS_Logging_SetLogLevel((EOS_ELogCategory)arg(c, 0), level > EOS_LOG_Warning ? level : EOS_LOG_Warning);
    stdcall_return(c, (uint32_t)result, 2);
}

// eos's own text, copied to the guest once per result
void w32_eos_EOS_EResult_ToString(Cpu *c) LINK(eos, "_EOS_EResult_ToString@4");
void w32_eos_EOS_EResult_ToString(Cpu *c)
{
    static struct {
        EOS_EResult result;
        uint32_t text;
    } *known;
    static size_t count;

    EOS_EResult result = (EOS_EResult)arg(c, 0);

    for (size_t i = 0; i < count; i++)
        if (known[i].result == result) {
            stdcall_return(c, known[i].text, 1);
            return;
        }

    known = realloc(known, (count + 1) * sizeof *known);
    known[count].result = result;
    known[count].text = rt_strdup(EOS_EResult_ToString(result));
    stdcall_return(c, known[count++].text, 1);
}

// the guest's allocators and thread masks are windows-only, so eos keeps its own
void w32_eos_EOS_Initialize(Cpu *c) LINK(eos, "_EOS_Initialize@4");
void w32_eos_EOS_Initialize(Cpu *c)
{
    eos_enter(c);
    EosScratch scratch = {0};
    EOS_InitializeOptions *options = eos_in_new_EOS_InitializeOptions(&scratch, arg(c, 0), 1);

    if (options)
        options->OverrideThreadAffinity = NULL;

    EOS_EResult result = EOS_Initialize(options);
    eos_scratch_free(&scratch);

    if (result == EOS_Success) {
        EOS_Logging_SetCallback(logged);
        EOS_Logging_SetLogLevel(EOS_LC_ALL_CATEGORIES, EOS_LOG_Warning);
    }

    stdcall_return(c, (uint32_t)result, 1);
}

// cache dir mapped to the host, windows overlay flags dropped
void w32_eos_EOS_Platform_Create(Cpu *c) LINK(eos, "_EOS_Platform_Create@4");
void w32_eos_EOS_Platform_Create(Cpu *c)
{
    eos_enter(c);
    EosScratch scratch = {0};
    EOS_Platform_Options *options = eos_in_new_EOS_Platform_Options(&scratch, arg(c, 0), 1);
    char cache[PATH_MAX];

    if (options) {
        options->Flags &= ~(uint64_t)(EOS_PF_WINDOWS_ENABLE_OVERLAY_D3D9 | EOS_PF_WINDOWS_ENABLE_OVERLAY_D3D10 |
                                      EOS_PF_WINDOWS_ENABLE_OVERLAY_OPENGL);

        if (options->CacheDirectory && win32_host_path(options->CacheDirectory, cache, sizeof cache))
            options->CacheDirectory = cache;
    }

    EOS_HPlatform platform = EOS_Platform_Create(options);
    eos_scratch_free(&scratch);
    stdcall_return(c, win32_object_number(platform), 1);
}

// platform options are typed by name; steam's init options sit at +12 in the guest struct
void w32_eos_EOS_IntegratedPlatformOptionsContainer_Add(Cpu *c) LINK(eos, "_EOS_IntegratedPlatformOptionsContainer_Add@8");
void w32_eos_EOS_IntegratedPlatformOptionsContainer_Add(Cpu *c)
{
    eos_enter(c);
    EosScratch scratch = {0};
    EOS_IntegratedPlatformOptionsContainer_AddOptions *options =
        eos_in_new_EOS_IntegratedPlatformOptionsContainer_AddOptions(&scratch, arg(c, 1), 1);
    uint32_t guest = arg(c, 1) ? ld32(arg(c, 1) + 4) : 0;

    if (options && options->Options && options->Options->Type && !strcmp(options->Options->Type, EOS_IPT_Steam)) {
        EOS_IntegratedPlatform_Options *platform = (EOS_IntegratedPlatform_Options *)options->Options;
        platform->InitOptions = eos_in_new_EOS_IntegratedPlatform_Steam_Options(&scratch, ld32(guest + 12), 1);
    }

    EOS_EResult result = EOS_IntegratedPlatformOptionsContainer_Add(win32_object(arg(c, 0)), options);
    eos_scratch_free(&scratch);
    stdcall_return(c, (uint32_t)result, 2);
}
