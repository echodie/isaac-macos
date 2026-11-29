#pragma once

#include <cstring>
#include <vector>

extern "C" {
#include "win32.h"
}

// a guest interface object is a vtable plus the mac interface it wraps
template <class T> static inline T *steam_host(const Cpu *c) { return (T *)(uintptr_t)ld64(c->ecx + 4); }

template <class T> static inline T *steam_guest(uint32_t va) { return va ? (T *)GUEST(va) : nullptr; }

static inline uint64_t steam_arg64(const Cpu *c, int word) { return (uint64_t)arg(c, word + 1) << 32 | arg(c, word); }

static inline void steam_return(Cpu *c, uint32_t value, int words) { stdcall_return(c, value, words); }

static inline void steam_return64(Cpu *c, uint64_t value, int words)
{
    c->edx = (uint32_t)(value >> 32);
    stdcall_return(c, (uint32_t)value, words);
}

static inline void steam_return_x87(Cpu *c, double value, int words)
{
    fpush(c, value);
    stdcall_return(c, 0, words);
}

uint32_t steam_guest_string(const char *text);
SteamParamStringArray_t *steam_strings(uint32_t guest, SteamParamStringArray_t &host, std::vector<const char *> &strings);
SteamAPIWarningMessageHook_t steam_warning_hook(uint32_t guest);

struct SteamInterfaceBridge {
    const char *version;
    Lifted *const *vtable;
    size_t slots;
};

struct SteamCallbackBridge {
    int id;
    uint32_t host_size, guest_size;
    void (*to_guest)(uint32_t to, const void *from);
};

extern const SteamInterfaceBridge steam_interfaces[];
extern const size_t steam_interface_count;
extern const SteamCallbackBridge steam_callbacks[];
extern const size_t steam_callback_count;
