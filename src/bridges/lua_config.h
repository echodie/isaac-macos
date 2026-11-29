#pragma once

// lua 5.3.3 configured like the game's dll: windows, its crt's rand and %p. c functions below 4gb
// are the game's and go through the bridge, which also undoes their frames when an error leaves
// them
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

struct lua_State;

int lua_guest_call(struct lua_State *L, uint32_t function);
size_t lua_guest_depth(void);
void lua_guest_unwind(size_t depth);

#define luai_callC(L, f) ((uintptr_t)(f) >> 32 ? (*(f))(L) : lua_guest_call((L), (uint32_t)(uintptr_t)(f)))

#define luai_jmpbuf jmp_buf
#define LUAI_THROW(L, c) _longjmp((c)->b, 1)
#define LUAI_TRY(L, c, a) \
    { \
        size_t guest_depth_ = lua_guest_depth(); \
        if (_setjmp((c)->b) == 0) { a } else lua_guest_unwind(guest_depth_); \
    }

int lua_host_rand(void);
void lua_host_srand(unsigned int seed);
#define l_rand() lua_host_rand()
#define l_srand(x) lua_host_srand(x)
#define L_RANDMAX 0x7fff

int lua_host_sprintf(char *buffer, size_t size, const char *format, ...);
#undef l_sprintf
#define l_sprintf(s, sz, f, i) lua_host_sprintf((s), (sz), (f), (i))

// windows paths, through our mounts
FILE *lua_host_fopen(const char *path, const char *mode);
FILE *lua_host_freopen(const char *path, const char *mode, FILE *file);
#define fopen lua_host_fopen
#define freopen lua_host_freopen

int lua_host_remove(const char *path);
int lua_host_rename(const char *from, const char *to);
#define remove lua_host_remove
#define rename lua_host_rename

// windows' clock is wall time since the process started, and its c locale spells dates in numbers
clock_t lua_host_clock(void);
size_t lua_host_strftime(char *buffer, size_t size, const char *format, const struct tm *time);
#define clock lua_host_clock
#define strftime lua_host_strftime
