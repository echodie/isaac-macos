#pragma once

#include <stdint.h>

// the guest's 4gb is one fixed window, so a guest pointer becomes a host one with a single add
#define GUEST_BASE 0x7000000000ull

typedef int8_t v16i8 __attribute__((vector_size(16)));
typedef uint8_t v16u8 __attribute__((vector_size(16)));
typedef int16_t v8i16 __attribute__((vector_size(16)));
typedef uint16_t v8u16 __attribute__((vector_size(16)));
typedef int32_t v4i32 __attribute__((vector_size(16)));
typedef uint32_t v4u32 __attribute__((vector_size(16)));
typedef int64_t v2i64 __attribute__((vector_size(16)));
typedef uint64_t v2u64 __attribute__((vector_size(16)));

typedef int8_t v8i8 __attribute__((vector_size(8)));
typedef uint8_t v8u8 __attribute__((vector_size(8)));
typedef int16_t v4i16 __attribute__((vector_size(8)));
typedef uint16_t v4u16 __attribute__((vector_size(8)));
typedef int32_t v2i32 __attribute__((vector_size(8)));
typedef uint32_t v2u32 __attribute__((vector_size(8)));
typedef int64_t v1i64 __attribute__((vector_size(8)));
typedef uint64_t v1u64 __attribute__((vector_size(8)));

typedef union Mmx {
    v8i8 vsb;
    v8u8 vb;
    v4i16 vsw;
    v4u16 vw;
    v2i32 vsd;
    v2u32 vd;
    v1i64 vsq;
    v1u64 vq;
    uint8_t b[8];
    int8_t sb[8];
    uint16_t w[4];
    int16_t sw[4];
    uint32_t d[2];
    int32_t sd[2];
    uint64_t q[1];
} Mmx;

typedef union Xmm {
    v16i8 vsb;
    v16u8 vb;
    v8i16 vsw;
    v8u16 vw;
    v4i32 vsd;
    v4u32 vd;
    v2i64 vsq;
    v2u64 vq;
    uint8_t b[16];
    int8_t sb[16];
    uint16_t w[8];
    int16_t sw[8];
    uint32_t d[4];
    int32_t sd[4];
    uint64_t q[2];
    int64_t sq[2];
    float f[4];
    double g[2];
} Xmm;

// flags live in locals inside lifted functions; eflags only carries them across boundaries
typedef struct Cpu {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t eip, eflags, df, fs, ret;
    uint32_t mxcsr;
    uint16_t fcw, fsw;
    uint32_t top;
    double st[8];
    Xmm xmm[8];
    Mmx mm[8];
} Cpu;

typedef void Lifted(Cpu *c);

typedef uint16_t u16u __attribute__((aligned(1), may_alias));
typedef uint32_t u32u __attribute__((aligned(1), may_alias));
typedef uint64_t u64u __attribute__((aligned(1), may_alias));
typedef float f32u __attribute__((aligned(1), may_alias));
typedef double f64u __attribute__((aligned(1), may_alias));

#define GUEST(a) ((uintptr_t)(GUEST_BASE + (uint32_t)(a)))

static inline uint8_t ld8(uint32_t a) { return *(const uint8_t *)GUEST(a); }
static inline uint16_t ld16(uint32_t a) { return *(const u16u *)GUEST(a); }
static inline uint32_t ld32(uint32_t a) { return *(const u32u *)GUEST(a); }
static inline uint64_t ld64(uint32_t a) { return *(const u64u *)GUEST(a); }
static inline float ldf32(uint32_t a) { return *(const f32u *)GUEST(a); }
static inline double ldf64(uint32_t a) { return *(const f64u *)GUEST(a); }
static inline Xmm ld128(uint32_t a) { Xmm v; __builtin_memcpy(&v, (const void *)GUEST(a), 16); return v; }
static inline Mmx ldmm(uint32_t a) { Mmx v; __builtin_memcpy(&v, (const void *)GUEST(a), 8); return v; }

static inline void st8(uint32_t a, uint8_t v) { *(uint8_t *)GUEST(a) = v; }
static inline void st16(uint32_t a, uint16_t v) { *(u16u *)GUEST(a) = v; }
static inline void st32(uint32_t a, uint32_t v) { *(u32u *)GUEST(a) = v; }
static inline void st64(uint32_t a, uint64_t v) { *(u64u *)GUEST(a) = v; }
static inline void stf32(uint32_t a, float v) { *(f32u *)GUEST(a) = v; }
static inline void stf64(uint32_t a, double v) { *(f64u *)GUEST(a) = v; }
static inline void st128(uint32_t a, Xmm v) { __builtin_memcpy((void *)GUEST(a), &v, 16); }

static inline void push32(Cpu *c, uint32_t v) { c->esp -= 4; st32(c->esp, v); }
static inline uint32_t pop32(Cpu *c) { uint32_t v = ld32(c->esp); c->esp += 4; return v; }

static inline uint8_t parity(uint32_t v) { return !__builtin_parity(v & 0xff); }

// sse matches ieee except for nan results: x86 returns the first nan operand quieted, or 0xffc00000
// for an invalid op
static inline float f32_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
static inline uint32_t f32_word(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
static inline double f64_bits(uint64_t u) { double d; __builtin_memcpy(&d, &u, 8); return d; }
static inline uint64_t f64_word(double d) { uint64_t u; __builtin_memcpy(&u, &d, 8); return u; }

static inline float f32_nan(float a, float b)
{
    if (a != a) return f32_bits(f32_word(a) | 0x400000u);
    if (b != b) return f32_bits(f32_word(b) | 0x400000u);
    return f32_bits(0xffc00000u);
}

static inline double f64_nan(double a, double b)
{
    if (a != a) return f64_bits(f64_word(a) | 0x8000000000000ull);
    if (b != b) return f64_bits(f64_word(b) | 0x8000000000000ull);
    return f64_bits(0xfff8000000000000ull);
}

#define FLOAT_OPS(t, name, op) \
    static inline t t##_##name(t a, t b) { t r = a op b; return __builtin_expect(r == r, 1) ? r : t##_nan(a, b); }
typedef float f32;
typedef double f64;
FLOAT_OPS(f32, add, +) FLOAT_OPS(f32, sub, -) FLOAT_OPS(f32, mul, *) FLOAT_OPS(f32, div, /)
FLOAT_OPS(f64, add, +) FLOAT_OPS(f64, sub, -) FLOAT_OPS(f64, mul, *) FLOAT_OPS(f64, div, /)
#undef FLOAT_OPS

static inline f32 f32_min(f32 a, f32 b) { return a < b ? a : b; }
static inline f32 f32_max(f32 a, f32 b) { return a > b ? a : b; }
static inline f64 f64_min(f64 a, f64 b) { return a < b ? a : b; }
static inline f64 f64_max(f64 a, f64 b) { return a > b ? a : b; }
static inline f32 f32_sqrt(f32 a) { f32 r = __builtin_sqrtf(a); return __builtin_expect(r == r, 1) ? r : f32_nan(a, a); }
static inline f64 f64_sqrt(f64 a) { f64 r = __builtin_sqrt(a); return __builtin_expect(r == r, 1) ? r : f64_nan(a, a); }

// out-of-range and nan convert to 0x80000000 (integer indefinite), where c would be ub
static inline uint32_t f32_to_i32_trunc(f32 a) { return a > -2147483649.0f && a < 2147483648.0f ? (uint32_t)(int32_t)a : 0x80000000u; }
static inline uint32_t f64_to_i32_trunc(f64 a) { return a > -2147483649.0 && a < 2147483648.0 ? (uint32_t)(int32_t)a : 0x80000000u; }
static inline uint32_t f32_to_i32(f32 a) { return f32_to_i32_trunc(__builtin_rintf(a)); }
static inline uint32_t f64_to_i32(f64 a) { return f64_to_i32_trunc(__builtin_rint(a)); }

// msvc runs x87 at 53-bit precision, so plain doubles match; of two nans x87 keeps the larger
// significand
static inline double *st(Cpu *c, unsigned i) { return &c->st[(c->top + i) & 7]; }
static inline void fpush(Cpu *c, double v) { c->top = (c->top - 1) & 7; c->st[c->top] = v; }
static inline double fpop(Cpu *c) { double v = c->st[c->top]; c->top = (c->top + 1) & 7; return v; }

// sdm table 4-7: snan with qnan gives the qnan, two of a kind give the larger significand, an snan
// gets quieted
static inline uint8_t f64_signaling(double v) { return v != v && !(f64_word(v) & 0x8000000000000ull); }
static inline double f64_quiet(double v) { return v != v ? f64_bits(f64_word(v) | 0x8000000000000ull) : v; }

static inline double f87_nan(double a, double b)
{
    if (a != a && b != b) {
        if (f64_signaling(a) != f64_signaling(b))
            return f64_quiet(f64_signaling(a) ? b : a);
        uint64_t x = f64_word(a) & 0xfffffffffffffull, y = f64_word(b) & 0xfffffffffffffull;
        return f64_quiet(x >= y ? a : b);
    }
    if (a != a) return f64_quiet(a);
    if (b != b) return f64_quiet(b);
    return f64_bits(0xfff8000000000000ull);
}

// widen without quieting an snan
static inline double f87_single(uint32_t u)
{
    if ((u & 0x7f800000u) == 0x7f800000u && (u & 0x7fffffu))
        return f64_bits((uint64_t)(u >> 31) << 63 | 0x7ffull << 52 | (uint64_t)(u & 0x7fffffu) << 29);
    return (double)f32_bits(u);
}

#define X87_OPS(name, op) \
    static inline double f87_##name(double a, double b) { double r = a op b; return __builtin_expect(r == r, 1) ? r : f87_nan(a, b); }
X87_OPS(add, +) X87_OPS(sub, -) X87_OPS(mul, *) X87_OPS(div, /)
#undef X87_OPS

static inline void st80(uint32_t a, double v)
{
    uint64_t u = f64_word(v), fraction = u & 0xfffffffffffffull, mantissa = 0;
    uint32_t exponent = u >> 52 & 0x7ff, extended = 0;

    if (exponent == 0x7ff) {
        extended = 0x7fff;
        mantissa = 1ull << 63 | fraction << 11;
    } else if (exponent) {
        extended = exponent - 1023 + 16383;
        mantissa = 1ull << 63 | fraction << 11;
    } else if (fraction) {
        int top = 63 - __builtin_clzll(fraction);
        extended = top - 1074 + 16383;
        mantissa = fraction << (63 - top);
    }

    st64(a, mantissa);
    st16(a + 8, (uint16_t)(u >> 63 << 15 | extended));
}

static inline double f87_round(const Cpu *c, double v)
{
    switch (c->fcw >> 10 & 3) {
    case 1: return __builtin_floor(v);
    case 2: return __builtin_ceil(v);
    case 3: return __builtin_trunc(v);
    default: return __builtin_rint(v);
    }
}

static inline void f87_compare(Cpu *c, double x, double y)
{
    uint16_t flags = x != x || y != y ? 0x4500 : x < y ? 0x0100 : x == y ? 0x4000 : 0;
    c->fsw = (c->fsw & ~0x4500) | flags;
}

// a forward rep movs copies element by element, so it's memmove unless dst starts inside src
static inline uint32_t step(uint32_t df, unsigned size) { return df ? -size : size; }

static inline void stos(uint32_t *edi, uint32_t eax, uint32_t df, unsigned size)
{
    __builtin_memcpy((void *)GUEST(*edi), &eax, size);
    *edi += step(df, size);
}

static inline void movs(uint32_t *esi, uint32_t *edi, uint32_t df, unsigned size)
{
    __builtin_memcpy((void *)GUEST(*edi), (const void *)GUEST(*esi), size);
    *esi += step(df, size);
    *edi += step(df, size);
}

static inline void rep_stos(uint32_t *edi, uint32_t eax, uint32_t *ecx, uint32_t df, unsigned size)
{
    if (!df && size == 1) {
        __builtin_memset((void *)GUEST(*edi), (uint8_t)eax, *ecx);
        *edi += *ecx;
        *ecx = 0;
    }
    for (; *ecx; --*ecx)
        stos(edi, eax, df, size);
}

static inline void rep_movs(uint32_t *esi, uint32_t *edi, uint32_t *ecx, uint32_t df, unsigned size)
{
    uint32_t bytes = *ecx * size;
    if (!df && *edi - *esi >= bytes) {
        __builtin_memmove((void *)GUEST(*edi), (const void *)GUEST(*esi), bytes);
        *esi += bytes;
        *edi += bytes;
        *ecx = 0;
    }
    for (; *ecx; --*ecx)
        movs(esi, edi, df, size);
}

void rt_call(Cpu *c);
void rt_jump(Cpu *c);
void rt_cpuid(Cpu *c);
void rt_return_mismatch(Cpu *c, uint32_t expected);
// setjmp: the function goes on in resume, entered again after every longjmp to the buffer
void rt_setjmp(Cpu *c, Lifted *resume);

// an seh link: the function goes on in resume, which is also where an exception caught in this
// frame lands
void rt_frame(Cpu *c, Lifted *resume);
_Noreturn void rt_unreachable(Cpu *c, uint32_t va);
_Noreturn void rt_unsupported(Cpu *c, uint32_t va);
_Noreturn void rt_breakpoint(Cpu *c, uint32_t va);
_Noreturn void rt_interrupt(Cpu *c, uint32_t va, uint8_t vector);
_Noreturn void rt_illegal(Cpu *c, uint32_t va);
_Noreturn void rt_divide_error(Cpu *c, uint32_t va);

// loops yield to a thread that waited a whole slice, spins yield to anyone waiting
extern uint32_t rt_waiting, rt_asking;
void rt_yield(void);
#define SAFEPOINT() do { if (__builtin_expect(__atomic_load_n(&rt_asking, __ATOMIC_RELAXED) != 0, 0)) rt_yield(); } while (0)
#define SPIN() do { if (__atomic_load_n(&rt_waiting, __ATOMIC_RELAXED) != 0) rt_yield(); } while (0)

// registers are locals in lifted code; the cpu struct holds them across calls, returns and faults
#define REGISTERS uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi
#define SPILL() (c->eax = eax, c->ecx = ecx, c->edx = edx, c->ebx = ebx, c->esp = esp, c->ebp = ebp, c->esi = esi, c->edi = edi)
#define FILL() (eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi)
#define PUSH(v) do { uint32_t pushed_ = (v); esp -= 4; st32(esp, pushed_); } while (0)
#define POP() (esp += 4, ld32(esp - 4))

// pushes the return address and checks the callee actually came back to it
#define CALL(f, r) do { PUSH(r); SPILL(); f(c); FILL(); if (__builtin_expect(c->ret != (r), 0)) rt_return_mismatch(c, (r)); } while (0)
#define RET(n) do { c->ret = ld32(esp); esp += 4 + (n); SPILL(); return; } while (0)
#define TAIL(f) do { SPILL(); __attribute__((musttail)) return f(c); } while (0)
