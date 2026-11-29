#pragma once

#include <stdbool.h>
#include <string.h>

#include "eos_auth.h"
#include "eos_connect.h"
#include "eos_friends.h"
#include "eos_integratedplatform.h"
#include "eos_lobby.h"
#include "eos_logging.h"
#include "eos_p2p.h"
#include "eos_presence.h"
#include "eos_sdk.h"
#include "eos_ui.h"
#include "eos_userinfo.h"

#include "objects.h"
#include "win32.h"

// guest handles are numbers from objects.c. converted options live until the thunk returns, guest
// copies until the guest is done with them
void eos_enter(Cpu *c);

static inline void *eos_pointer(uint32_t va) { return va ? (void *)GUEST(va) : NULL; }
static inline uint64_t eos_arg64(const Cpu *c, int word) { return (uint64_t)arg(c, word + 1) << 32 | arg(c, word); }

static inline void eos_return64(Cpu *c, uint64_t value, int words)
{
    c->edx = (uint32_t)(value >> 32);
    stdcall_return(c, (uint32_t)value, words);
}

static inline double eos_ld_double(uint32_t va)
{
    uint64_t bits = ld64(va);
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static inline void eos_st_double(uint32_t va, double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    st64(va, bits);
}

static inline float eos_ld_float(uint32_t va)
{
    uint32_t bits = ld32(va);
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static inline void eos_st_float(uint32_t va, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    st32(va, bits);
}

typedef struct EosScratch {
    void **blocks;
    size_t count;
} EosScratch;

void *eos_scratch(EosScratch *scratch, size_t size);
void eos_scratch_free(EosScratch *scratch);
void **eos_handles(EosScratch *scratch, uint32_t array, uint32_t count);
const char **eos_strings(EosScratch *scratch, uint32_t array, uint32_t count);

typedef struct EosGuest {
    uint32_t *blocks;
    size_t count;
} EosGuest;

uint32_t eos_guest_alloc(EosGuest *memory, uint32_t size);
uint32_t eos_guest_string(EosGuest *memory, const char *text);
uint32_t eos_out_bytes(EosGuest *memory, const void *data, uint32_t size);
uint32_t eos_out_handles(EosGuest *memory, void *const *handles, uint32_t count);
uint32_t eos_out_strings(EosGuest *memory, const char *const *strings, uint32_t count);
void eos_guest_free(EosGuest *memory);

// copies stay paired with the host original until the guest releases them
void eos_keep(uint32_t guest, void *host, EosGuest *memory);
void *eos_take(uint32_t guest);

// completions are freed once their result is final, notifications when removed
typedef struct EosCallback EosCallback;

EosCallback *eos_callback(uint32_t function, uint32_t client, bool notify);
uint32_t eos_client(const EosCallback *callback);
void eos_call(EosCallback *callback, uint32_t info);
void eos_finish(EosCallback *callback, EOS_EResult result);
void eos_notify(EOS_NotificationId id, EosCallback *callback);
void eos_unnotify(EOS_NotificationId id);
