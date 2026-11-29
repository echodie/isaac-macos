#pragma once

#include "runtime.h"

static inline uint32_t arg(const Cpu *c, int i) { return ld32(c->esp + 4 + 4 * i); }

static inline void stdcall_return(Cpu *c, uint32_t value, int count)
{
    c->eax = value;
    c->ret = pop32(c);
    c->esp += 4 * count;
}

static inline void cdecl_return(Cpu *c, uint32_t value)
{
    c->eax = value;
    c->ret = pop32(c);
}

#define COUNT(...) COUNT_(__VA_ARGS__ __VA_OPT__(,) 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define COUNT_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, n, ...) n
#define ARGS(n) ARGS_(n)
#define ARGS_(n) ARGS_##n
#define ARGS_0
#define ARGS_1 , arg(c, 0)
#define ARGS_2 ARGS_1, arg(c, 1)
#define ARGS_3 ARGS_2, arg(c, 2)
#define ARGS_4 ARGS_3, arg(c, 3)
#define ARGS_5 ARGS_4, arg(c, 4)
#define ARGS_6 ARGS_5, arg(c, 5)
#define ARGS_7 ARGS_6, arg(c, 6)
#define ARGS_8 ARGS_7, arg(c, 7)
#define ARGS_9 ARGS_8, arg(c, 8)
#define ARGS_10 ARGS_9, arg(c, 9)
#define ARGS_11 ARGS_10, arg(c, 10)
#define ARGS_12 ARGS_11, arg(c, 11)

#define STDCALL(lib, name, ...) \
    static uint32_t lib##_##name(Cpu *c __VA_OPT__(,) __VA_ARGS__); \
    void w32_##lib##_##name(Cpu *c) { stdcall_return(c, lib##_##name(c ARGS(COUNT(__VA_ARGS__))), COUNT(__VA_ARGS__)); } \
    static uint32_t lib##_##name(__attribute__((unused)) Cpu *c __VA_OPT__(,) __VA_ARGS__)

#define CDECL(lib, name, ...) \
    static uint32_t lib##_##name(Cpu *c __VA_OPT__(,) __VA_ARGS__); \
    void w32_##lib##_##name(Cpu *c) { cdecl_return(c, lib##_##name(c ARGS(COUNT(__VA_ARGS__)))); } \
    static uint32_t lib##_##name(__attribute__((unused)) Cpu *c __VA_OPT__(,) __VA_ARGS__)

// for import names that aren't c identifiers
#define LINK(lib, decorated) __asm__("w32." #lib "." decorated)

#define THISCALL(lib, name, decorated, ...) \
    static uint32_t lib##_##name(Cpu *c, uint32_t self __VA_OPT__(,) __VA_ARGS__); \
    void w32_##lib##_##name(Cpu *c) LINK(lib, decorated); \
    void w32_##lib##_##name(Cpu *c) { uint32_t self = c->ecx; stdcall_return(c, lib##_##name(c, self ARGS(COUNT(__VA_ARGS__))), COUNT(__VA_ARGS__)); } \
    static uint32_t lib##_##name(__attribute__((unused)) Cpu *c, __attribute__((unused)) uint32_t self __VA_OPT__(,) __VA_ARGS__)

#define CXX_CDECL(lib, name, decorated, ...) \
    static uint32_t lib##_##name(Cpu *c __VA_OPT__(,) __VA_ARGS__); \
    void w32_##lib##_##name(Cpu *c) LINK(lib, decorated); \
    void w32_##lib##_##name(Cpu *c) { cdecl_return(c, lib##_##name(c ARGS(COUNT(__VA_ARGS__)))); } \
    static uint32_t lib##_##name(__attribute__((unused)) Cpu *c __VA_OPT__(,) __VA_ARGS__)

// the typeof rejects a name that isn't a function in symbols.h
#define STAND_IN(name) \
    typeof(f_##name) f_##name; \
    void f_##name(Cpu *c)

static inline char *text(uint32_t va) { return (char *)GUEST(va); }

uint32_t win32_call(Cpu *c, uint32_t function, uint32_t self, bool cdecl, int count, const uint32_t *args);

static inline uint32_t win32_virtual(uint32_t object, int slot) { return ld32(ld32(object) + 4 * (uint32_t)slot); }

// guest locks only change under the turn
void win32_wait_release(void);
void win32_released(void);

_Noreturn void win32_throw(Cpu *c, const char *type, const char *message);
_Noreturn void win32_rethrow(Cpu *c);
const char *win32_type_name(uint32_t descriptor);

static inline void set_last_error(const Cpu *c, uint32_t error) { st32(c->fs + TEB_LAST_ERROR, error); }

// the ansi code page is utf-8
char *utf8_from_wide(uint32_t wide);
uint32_t wide_from_utf8(uint32_t to, uint32_t room, const char *s);

void game_frame(Cpu *c);
