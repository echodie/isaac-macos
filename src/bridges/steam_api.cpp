#include <map>
#include <string>
#include <unordered_map>

#include "steam_api_flat.h"
#include "steam_bridge.h"

// steam_api.dll on the mac sdk
static uint32_t g_generation;
static std::unordered_map<std::string, uint32_t> g_objects;
static std::unordered_map<std::string, uint32_t> g_strings;
static uint32_t g_warning_hook;

// steam's strings get copied to guest memory once, since the game may keep them
uint32_t steam_guest_string(const char *string)
{
    auto [entry, added] = g_strings.try_emplace(string, 0);

    if (added)
        entry->second = rt_strdup(string);

    return entry->second;
}

SteamParamStringArray_t *steam_strings(uint32_t guest, SteamParamStringArray_t &host, std::vector<const char *> &strings)
{
    if (!guest)
        return nullptr;

    uint32_t array = ld32(guest);
    int32_t count = (int32_t)ld32(guest + 4);

    for (int32_t i = 0; i < count; i++)
        strings.push_back(steam_guest<const char>(ld32(array + 4 * (uint32_t)i)));

    host.m_ppStrings = strings.data();
    host.m_nNumStrings = count;
    return &host;
}

static void S_CALLTYPE warning(int severity, const char *message)
{
    const uint32_t args[] = {(uint32_t)severity, steam_guest_string(message)};
    win32_call(rt_current(), g_warning_hook, 0, true, 2, args);
}

SteamAPIWarningMessageHook_t steam_warning_hook(uint32_t guest)
{
    g_warning_hook = guest;
    return guest ? warning : nullptr;
}

static const SteamCallbackBridge *callback_bridge(int id)
{
    for (size_t i = 0; i < steam_callback_count; i++)
        if (steam_callbacks[i].id == id && steam_callbacks[i].to_guest)
            return &steam_callbacks[i];

    return nullptr;
}

// guest CCallbackBase: vtable, flags, id. msvc puts the Run overloads in reverse order
enum { CALLBACK_FLAGS = 4, CALLBACK_ID = 8, REGISTERED = 0x01, GAME_SERVER = 0x02 };
enum { RUN_RESULT = 0, RUN = 1 };

// stands in for a game callback inside steam_api, so the game and eos share steam's own dispatch
// like on windows
class GuestCallback final : public CCallbackBase {
public:
    GuestCallback(uint32_t object, const SteamCallbackBridge *bridge, bool server) : m_object(object), m_bridge(bridge)
    {
        m_iCallback = bridge->id;
        m_nCallbackFlags = server ? k_ECallbackFlagsGameServer : 0;
    }

    void Run(void *data) override
    {
        uint32_t copy = guest_struct(data);
        win32_call(rt_current(), win32_virtual(m_object, RUN), m_object, false, 1, &copy);
        rt_free(copy);
    }

    void Run(void *data, bool failed, SteamAPICall_t call) override;

    int GetCallbackSizeBytes() override { return (int)m_bridge->host_size; }

private:
    uint32_t guest_struct(const void *data) const
    {
        uint32_t copy = rt_calloc(1, m_bridge->guest_size);
        m_bridge->to_guest(copy, data);
        return copy;
    }

    uint32_t m_object;
    const SteamCallbackBridge *m_bridge;
};

static std::unordered_map<uint32_t, GuestCallback *> g_callbacks;
static std::map<std::pair<uint32_t, SteamAPICall_t>, GuestCallback *> g_results;
static std::vector<GuestCallback *> g_retired;

// steam may still hold an unregistered stand-in while it dispatches, so it goes after the next
// SteamAPI_RunCallbacks
static void retire(GuestCallback *callback) { g_retired.push_back(callback); }

static void bury_retired(void)
{
    for (GuestCallback *callback : g_retired)
        delete callback;

    g_retired.clear();
}

static GuestCallback *stand_in(uint32_t object, int id)
{
    const SteamCallbackBridge *bridge = callback_bridge(id);

    if (!bridge) {
        fprintf(stderr, "isaac: steam callback %d is not bridged\n", id);
        return nullptr;
    }

    return new GuestCallback(object, bridge, ld8(object + CALLBACK_FLAGS) & GAME_SERVER);
}

static void forget_callback(uint32_t object)
{
    if (auto found = g_callbacks.find(object); found != g_callbacks.end()) {
        SteamAPI_UnregisterCallback(found->second);
        retire(found->second);
        g_callbacks.erase(found);
    }
}

// call results run once and steam forgets them
void GuestCallback::Run(void *data, bool failed, SteamAPICall_t call)
{
    if (auto found = g_results.find({m_object, call}); found != g_results.end()) {
        g_results.erase(found);
        retire(this);
    }

    uint32_t copy = guest_struct(data);
    const uint32_t args[] = {copy, failed, (uint32_t)call, (uint32_t)(call >> 32)};
    win32_call(rt_current(), win32_virtual(m_object, RUN_RESULT), m_object, false, 4, args);
    rt_free(copy);
}

extern "C" {

CDECL(steam, SteamInternal_SteamAPI_Init, uint32_t versions, uint32_t message)
{
    SteamErrMsg error = {};
    ESteamAPIInitResult result = SteamInternal_SteamAPI_Init(steam_guest<const char>(versions), &error);

    if (message)
        memcpy(text(message), error, sizeof error);

    if (result == k_ESteamAPIInitResult_OK)
        g_generation++;

    return (uint32_t)result;
}

CDECL(steam, SteamAPI_Shutdown)
{
    SteamAPI_Shutdown();
    g_objects.clear();
    g_generation++;
    return 0;
}

CDECL(steam, SteamAPI_GetHSteamUser) { return (uint32_t)SteamAPI_GetHSteamUser(); }

// accessors keep {init, counter, context}; the context gets refilled whenever steam started or
// stopped since
CDECL(steam, SteamInternal_ContextInit, uint32_t data)
{
    if (ld32(data + 4) != g_generation) {
        uint32_t context = data + 8;
        win32_call(c, ld32(data), 0, true, 1, &context);
        st32(data + 4, g_generation);
    }

    return data + 8;
}

// the guest object for an interface: the msvc vtable, then the mac interface
CDECL(steam, SteamInternal_FindOrCreateUserInterface, uint32_t user, uint32_t version)
{
    const char *name = text(version);

    if (auto found = g_objects.find(name); found != g_objects.end())
        return found->second;

    const SteamInterfaceBridge *bridge = nullptr;

    for (size_t i = 0; i < steam_interface_count && !bridge; i++)
        if (!strcmp(steam_interfaces[i].version, name))
            bridge = &steam_interfaces[i];

    void *host = bridge ? SteamInternal_FindOrCreateUserInterface((HSteamUser)user, name) : nullptr;

    if (!host)
        return 0;

    uint32_t vtable = rt_malloc(4 * (uint32_t)bridge->slots), object = rt_calloc(1, 12);

    for (size_t i = 0; i < bridge->slots; i++)
        st32(vtable + 4 * (uint32_t)i, rt_token(bridge->vtable[i]));

    st32(object, vtable);
    st64(object + 4, (uint64_t)(uintptr_t)host);
    g_objects[name] = object;
    return object;
}

CDECL(steam, SteamAPI_RegisterCallback, uint32_t object, int32_t id)
{
    GuestCallback *callback = stand_in(object, id);

    st8(object + CALLBACK_FLAGS, ld8(object + CALLBACK_FLAGS) | REGISTERED);
    st32(object + CALLBACK_ID, (uint32_t)id);

    forget_callback(object);

    if (callback) {
        g_callbacks[object] = callback;
        SteamAPI_RegisterCallback(callback, id);
    }

    return 0;
}

CDECL(steam, SteamAPI_UnregisterCallback, uint32_t object)
{
    if (!(ld8(object + CALLBACK_FLAGS) & REGISTERED))
        return 0;

    st8(object + CALLBACK_FLAGS, ld8(object + CALLBACK_FLAGS) & ~REGISTERED);
    forget_callback(object);

    return 0;
}

CDECL(steam, SteamAPI_RegisterCallResult, uint32_t object, uint32_t call_low, uint32_t call_high)
{
    SteamAPICall_t call = (SteamAPICall_t)call_high << 32 | call_low;

    if (GuestCallback *callback = stand_in(object, (int)ld32(object + CALLBACK_ID))) {
        g_results[{object, call}] = callback;
        SteamAPI_RegisterCallResult(callback, call);
    }

    return 0;
}

CDECL(steam, SteamAPI_UnregisterCallResult, uint32_t object, uint32_t call_low, uint32_t call_high)
{
    SteamAPICall_t call = (SteamAPICall_t)call_high << 32 | call_low;

    if (auto found = g_results.find({object, call}); found != g_results.end()) {
        SteamAPI_UnregisterCallResult(found->second, call);
        retire(found->second);
        g_results.erase(found);
    }

    return 0;
}

CDECL(steam, SteamAPI_RunCallbacks)
{
    SteamAPI_RunCallbacks();
    bury_retired();
    return 0;
}

}
