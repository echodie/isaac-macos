#include <stdlib.h>
#include <string.h>

#define AL_ALEXT_PROTOTYPES
#include <AL/al.h>
#include <AL/alc.h>
#include <AL/alext.h>

#include "handles.h"
#include "win32.h"

// openal soft 1.24.3, same as the game's dll, on coreaudio. calls that wait on openal's threads
// drop the turn, since those threads may need it to deliver an event
#define A(i) arg(c, i)

static void *P(const Cpu *c, int i) { return arg(c, i) ? (void *)GUEST(arg(c, i)) : 0; }
static ALfloat F(const Cpu *c, int i) { return f32_bits(arg(c, i)); }

static ALCdevice *device_of(uint32_t handle) { return win32_handle(handle, HANDLE_AL_DEVICE); }
static ALCcontext *context_of(uint32_t handle) { return win32_handle(handle, HANDLE_AL_CONTEXT); }

typedef struct Known {
    void *host;
    uint32_t guest;
} Known;

static Known g_devices[8];

static uint32_t guest_device(ALCdevice *device)
{
    for (size_t i = 0; i < 8; i++)
        if (g_devices[i].host == device)
            return g_devices[i].guest;

    return 0;
}

// strings come back in guest memory and stay, like the library's own; name lists keep their double
// terminator. device lists change with every device the system gains or loses
typedef struct Kept {
    char *text;
    size_t size;
    uint32_t copy;
} Kept;

static Kept *g_kept;
static size_t g_kept_count;

static uint32_t guest_list(const char *list, bool double_terminated)
{
    if (!list)
        return 0;

    size_t size = strlen(list) + 1;
    if (double_terminated)
        while (list[size])
            size += strlen(list + size) + 1;
    size += double_terminated;

    for (size_t i = 0; i < g_kept_count; i++)
        if (g_kept[i].size == size && !memcmp(g_kept[i].text, list, size))
            return g_kept[i].copy;

    Kept kept = {malloc(size), size, rt_malloc((uint32_t)size)};
    memcpy(kept.text, list, size);
    memcpy(text(kept.copy), list, size);

    g_kept = realloc(g_kept, (g_kept_count + 1) * sizeof *g_kept);
    g_kept[g_kept_count++] = kept;
    return kept.copy;
}

static void cdecl0(Cpu *c) { cdecl_return(c, 0); }

// extensions openal soft only hands out through alcGetProcAddress
static LPALCREOPENDEVICESOFT host_reopen_device;
static LPALCEVENTCONTROLSOFT host_event_control;
static LPALCEVENTCALLBACKSOFT host_event_callback;

static void *extension(const char *name)
{
    void *function = alcGetProcAddress(0, name);

    if (!function)
        rt_fatal("OpenAL Soft has no %s", name);

    return function;
}

void w32_openal_alcOpenDevice(Cpu *c)
{
    ALCdevice *device = alcOpenDevice(P(c, 0));
    uint32_t handle = device ? win32_handle_new(HANDLE_AL_DEVICE, device, 0) : 0;

    for (size_t i = 0; device && i < 8; i++)
        if (!g_devices[i].host) {
            g_devices[i] = (Known){device, handle};
            break;
        }

    cdecl_return(c, handle);
}

void w32_openal_alcCloseDevice(Cpu *c)
{
    ALCdevice *device = device_of(A(0));

    if (!device) {
        cdecl_return(c, ALC_FALSE);
        return;
    }

    for (size_t i = 0; i < 8; i++)
        if (g_devices[i].host == device)
            g_devices[i] = (Known){0};

    rt_leave();
    ALCboolean closed = alcCloseDevice(device);
    rt_enter();

    win32_handle_close(A(0));
    cdecl_return(c, closed);
}

void w32_openal_alcCreateContext(Cpu *c)
{
    ALCcontext *context = alcCreateContext(device_of(A(0)), P(c, 1));
    cdecl_return(c, context ? win32_handle_new(HANDLE_AL_CONTEXT, context, 0) : 0);
}

void w32_openal_alcDestroyContext(Cpu *c)
{
    ALCcontext *context = context_of(A(0));

    rt_leave();
    alcDestroyContext(context);
    rt_enter();

    win32_handle_close(A(0));
    cdecl_return(c, 0);
}

void w32_openal_alcMakeContextCurrent(Cpu *c) { cdecl_return(c, alcMakeContextCurrent(A(0) ? context_of(A(0)) : 0)); }

void w32_openal_alcProcessContext(Cpu *c)
{
    alcProcessContext(context_of(A(0)));
    cdecl0(c);
}

void w32_openal_alcGetString(Cpu *c)
{
    ALCdevice *device = A(0) ? device_of(A(0)) : 0;
    ALCenum param = (ALCenum)A(1);
    bool list = !device && (param == ALC_DEVICE_SPECIFIER || param == ALC_ALL_DEVICES_SPECIFIER ||
                            param == ALC_CAPTURE_DEVICE_SPECIFIER);
    cdecl_return(c, guest_list(alcGetString(device, param), list));
}

void w32_openal_alcIsExtensionPresent(Cpu *c) { cdecl_return(c, alcIsExtensionPresent(A(0) ? device_of(A(0)) : 0, P(c, 1))); }

static void pause_device(Cpu *c)
{
    ALCdevice *device = device_of(A(0));
    rt_leave();
    alcDevicePauseSOFT(device);
    rt_enter();
    cdecl0(c);
}

static void resume_device(Cpu *c)
{
    ALCdevice *device = device_of(A(0));
    rt_leave();
    alcDeviceResumeSOFT(device);
    rt_enter();
    cdecl0(c);
}

static void reopen_device(Cpu *c)
{
    ALCdevice *device = device_of(A(0));
    const ALCchar *name = P(c, 1);
    const ALCint *attributes = P(c, 2);

    rt_leave();
    if (!host_reopen_device)
        host_reopen_device = extension("alcReopenDeviceSOFT");

    ALCboolean reopened = host_reopen_device(device, name, attributes);
    rt_enter();
    cdecl_return(c, reopened);
}

static void event_control(Cpu *c)
{
    if (!host_event_control)
        host_event_control = extension("alcEventControlSOFT");

    cdecl_return(c, host_event_control((ALCsizei)A(0), P(c, 1), (ALCboolean)A(2)));
}

// the event callback runs on openal's thread, which enters the game as its own
static uint32_t g_event_callback, g_event_parameter;

static void ALC_APIENTRY event(ALCenum type, ALCenum device_type, ALCdevice *device, ALCsizei length,
                               const ALCchar *message, void *parameter)
{
    Cpu *c = rt_enter_foreign();
    uint32_t copy = rt_malloc((uint32_t)length + 1);

    memcpy(text(copy), message, (size_t)length);
    st8(copy + (uint32_t)length, 0);

    const uint32_t args[] = {(uint32_t)type, (uint32_t)device_type, guest_device(device), (uint32_t)length, copy,
                             g_event_parameter};
    if (g_event_callback)
        win32_call(c, g_event_callback, 0, true, 6, args);

    rt_free(copy);
    rt_leave();
}

static void event_callback(Cpu *c)
{
    g_event_callback = A(0);
    g_event_parameter = A(1);
    if (!host_event_callback)
        host_event_callback = extension("alcEventCallbackSOFT");

    host_event_callback(A(0) ? event : 0, 0);
    cdecl0(c);
}

void w32_openal_alcGetProcAddress(Cpu *c)
{
    static const struct {
        const char *name;
        Lifted *function;
    } extensions[] = {
        {"alcDevicePauseSOFT", pause_device},   {"alcDeviceResumeSOFT", resume_device},
        {"alcReopenDeviceSOFT", reopen_device}, {"alcEventControlSOFT", event_control},
        {"alcEventCallbackSOFT", event_callback},
    };

    for (size_t i = 0; i < sizeof extensions / sizeof *extensions; i++)
        if (!strcmp(text(A(1)), extensions[i].name)) {
            cdecl_return(c, rt_token(extensions[i].function));
            return;
        }

    cdecl_return(c, 0);
}

void w32_openal_alGetError(Cpu *c) { cdecl_return(c, (uint32_t)alGetError()); }
void w32_openal_alGetString(Cpu *c) { cdecl_return(c, guest_list(alGetString((ALenum)A(0)), false)); }

#define OBJECTS(name) \
    void w32_openal_##name(Cpu *c) \
    { \
        name((ALsizei)A(0), P(c, 1)); \
        cdecl0(c); \
    }

OBJECTS(alGenBuffers)
OBJECTS(alDeleteBuffers)
OBJECTS(alGenSources)
OBJECTS(alDeleteSources)

#define SOURCE_ACTION(name) \
    void w32_openal_##name(Cpu *c) \
    { \
        name(A(0)); \
        cdecl0(c); \
    }

SOURCE_ACTION(alSourcePlay)
SOURCE_ACTION(alSourcePause)
SOURCE_ACTION(alSourceStop)

void w32_openal_alBufferData(Cpu *c)
{
    alBufferData(A(0), (ALenum)A(1), P(c, 2), (ALsizei)A(3), (ALsizei)A(4));
    cdecl0(c);
}

void w32_openal_alSourcef(Cpu *c)
{
    alSourcef(A(0), (ALenum)A(1), F(c, 2));
    cdecl0(c);
}

void w32_openal_alSource3f(Cpu *c)
{
    alSource3f(A(0), (ALenum)A(1), F(c, 2), F(c, 3), F(c, 4));
    cdecl0(c);
}

void w32_openal_alSourcei(Cpu *c)
{
    alSourcei(A(0), (ALenum)A(1), (ALint)A(2));
    cdecl0(c);
}

void w32_openal_alGetSourcef(Cpu *c)
{
    alGetSourcef(A(0), (ALenum)A(1), P(c, 2));
    cdecl0(c);
}

void w32_openal_alGetSourcei(Cpu *c)
{
    alGetSourcei(A(0), (ALenum)A(1), P(c, 2));
    cdecl0(c);
}

void w32_openal_alSourceQueueBuffers(Cpu *c)
{
    alSourceQueueBuffers(A(0), (ALsizei)A(1), P(c, 2));
    cdecl0(c);
}

void w32_openal_alSourceUnqueueBuffers(Cpu *c)
{
    alSourceUnqueueBuffers(A(0), (ALsizei)A(1), P(c, 2));
    cdecl0(c);
}

void w32_openal_alListener3f(Cpu *c)
{
    alListener3f((ALenum)A(0), F(c, 1), F(c, 2), F(c, 3));
    cdecl0(c);
}

void w32_openal_alListenerfv(Cpu *c)
{
    alListenerfv((ALenum)A(0), P(c, 1));
    cdecl0(c);
}
