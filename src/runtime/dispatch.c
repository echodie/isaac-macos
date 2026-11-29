#include <pthread.h>

#include "runtime.h"

#define DISPATCH_BITS 16
#define DISPATCH_MULTIPLIER 0x9e3779b1u

// tokens are fake guest addresses in the top 64k that stand for host functions
#define TOKEN_BASE 0xffff0000u
#define TOKEN_LIMIT 0x4000u

extern const uint32_t rt_dispatch_keys[1 << DISPATCH_BITS];
extern Lifted *const rt_dispatch_functions[1 << DISPATCH_BITS];

static Lifted *g_tokens[TOKEN_LIMIT];
static uint32_t g_token_count;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

uint32_t rt_token(Lifted *function)
{
    pthread_mutex_lock(&g_lock);

    uint32_t index = 0;
    while (index < g_token_count && g_tokens[index] != function)
        index++;

    if (index == g_token_count) {
        if (g_token_count == TOKEN_LIMIT)
            rt_fatal("out of tokens");
        g_tokens[g_token_count++] = function;
    }

    pthread_mutex_unlock(&g_lock);
    return TOKEN_BASE + index * 4;
}

Lifted *rt_lookup(uint32_t va)
{
    if (va >= TOKEN_BASE) {
        uint32_t index = (va - TOKEN_BASE) / 4;
        return va % 4 == 0 && index < g_token_count ? g_tokens[index] : 0;
    }

    for (uint32_t slot = va * DISPATCH_MULTIPLIER >> (32 - DISPATCH_BITS);; slot = (slot + 1) & ((1 << DISPATCH_BITS) - 1)) {
        uint32_t key = rt_dispatch_keys[slot];
        if (key == va)
            return rt_dispatch_functions[slot];
        if (!key)
            return 0;
    }
}

static Lifted *resolve(Cpu *c)
{
    Lifted *function = rt_lookup(c->eip);

    if (!function)
        rt_fatal("call to 0x%08x, which is no function, returning to 0x%08x", c->eip, ld32(c->esp));

    return function;
}

void rt_call(Cpu *c)
{
    resolve(c)(c);
}

void rt_jump(Cpu *c)
{
    __attribute__((musttail)) return resolve(c)(c);
}
