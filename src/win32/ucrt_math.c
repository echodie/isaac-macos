#include <errno.h>
#include <math.h>

#include "win32.h"

// _controlfp's abstract control word and where each part lives in the x87 cw and mxcsr
enum {
    EM_INEXACT = 0x1,
    EM_UNDERFLOW = 0x2,
    EM_OVERFLOW = 0x4,
    EM_ZERODIVIDE = 0x8,
    EM_INVALID = 0x10,
    EM_DENORMAL = 0x80000,
    MCW_EM = 0x8001f,
    MCW_IC = 0x40000,
    MCW_RC = 0x300,
    MCW_PC = 0x30000,
    MCW_DN = 0x3000000,
    DN_FLUSH = 0x1000000,
};

static const struct { uint32_t abstract, x87, sse; } g_masks[] = {
    {EM_INVALID, 0x01, 0x0080},
    {EM_DENORMAL, 0x02, 0x0100},
    {EM_ZERODIVIDE, 0x04, 0x0200},
    {EM_OVERFLOW, 0x08, 0x0400},
    {EM_UNDERFLOW, 0x10, 0x0800},
    {EM_INEXACT, 0x20, 0x1000},
};

static uint32_t abstract_word(const Cpu *c)
{
    uint32_t word = 0;

    for (size_t i = 0; i < sizeof g_masks / sizeof *g_masks; i++)
        if (c->fcw & g_masks[i].x87)
            word |= g_masks[i].abstract;

    static const uint32_t precision[] = {0x20000, 0, 0x10000, 0};
    word |= (uint32_t)(c->fcw >> 10 & 3) << 8;
    word |= precision[c->fcw >> 8 & 3];
    word |= c->mxcsr & 0x8040 ? DN_FLUSH : 0;
    return word;
}

static void apply(Cpu *c, uint32_t word)
{
    uint16_t fcw = c->fcw & ~0x0f3fu;
    uint32_t mxcsr = c->mxcsr & ~0xff40u;

    for (size_t i = 0; i < sizeof g_masks / sizeof *g_masks; i++)
        if (word & g_masks[i].abstract) {
            fcw |= g_masks[i].x87;
            mxcsr |= g_masks[i].sse;
        }

    uint32_t rounding = word >> 8 & 3;
    fcw |= (uint16_t)(rounding << 10);
    mxcsr |= rounding << 13;

    uint32_t precision = word & MCW_PC;
    fcw |= precision == 0x20000 ? 0x000 : precision == 0x10000 ? 0x200 : 0x300;
    mxcsr |= word & DN_FLUSH ? 0x8040 : 0;

    c->fcw = fcw | 0x40;
    c->mxcsr = mxcsr;
}

// on x86 it sets x87 and sse together
CDECL(ucrt, _controlfp_s, uint32_t current, uint32_t value, uint32_t mask)
{
    uint32_t valid = MCW_EM | MCW_IC | MCW_RC | MCW_PC | MCW_DN;

    if (mask & ~valid & ~0x80000000u) {
        if (current)
            st32(current, abstract_word(c));
        return EINVAL;
    }

    if (mask)
        apply(c, (abstract_word(c) & ~mask) | (value & mask));

    if (current)
        st32(current, abstract_word(c));

    return 0;
}

// FP_NAN 2, FP_INFINITE 1, FP_ZERO 0, FP_NORMAL -1, FP_SUBNORMAL -2
CDECL(ucrt, _fdclass, uint32_t bits)
{
    float x = f32_bits(bits);
    return isnan(x) ? 2 : isinf(x) ? 1 : x == 0 ? 0 : isnormal(x) ? 0xffff : 0xfffe;
}

// x87 intrinsics take their operands on the fpu stack, st1 first
void w32_ucrt__CIatan2(Cpu *c)
{
    double x = fpop(c), y = fpop(c);
    double r = atan2(y, x);
    fpush(c, r == r ? r : f87_nan(y, x));
    c->ret = pop32(c);
}

void w32_ucrt__CIfmod(Cpu *c)
{
    double y = fpop(c), x = fpop(c);
    double r = fmod(x, y);
    fpush(c, r == r ? r : f87_nan(x, y));
    c->ret = pop32(c);
}

// the crt libm's sse2 entry points: arg in xmm0 (pow's second in xmm1), result in xmm0
#define SSE2_UNARY(name, function) \
    void w32_ucrt__libm_sse2_##name##_precise(Cpu *c) \
    { \
        double x = f64_bits(c->xmm[0].q[0]), r = function(x); \
        c->xmm[0].q[0] = f64_word(r == r ? r : f64_nan(x, x)); \
        c->ret = pop32(c); \
    }

SSE2_UNARY(acos, acos)
SSE2_UNARY(asin, asin)
SSE2_UNARY(atan, atan)
SSE2_UNARY(cos, cos)
SSE2_UNARY(exp, exp)
SSE2_UNARY(log, log)
SSE2_UNARY(log10, log10)
SSE2_UNARY(sin, sin)
SSE2_UNARY(sqrt, sqrt)

void w32_ucrt__libm_sse2_pow_precise(Cpu *c)
{
    double x = f64_bits(c->xmm[0].q[0]), y = f64_bits(c->xmm[1].q[0]), r = pow(x, y);
    c->xmm[0].q[0] = f64_word(r == r ? r : f64_nan(x, y));
    c->ret = pop32(c);
}

// cdecl returns floats in st0
static void x87_return(Cpu *c, double value)
{
    fpush(c, value);
    c->ret = pop32(c);
}

static double double_arg(const Cpu *c, int i) { return f64_bits((uint64_t)arg(c, i + 1) << 32 | arg(c, i)); }
static float float_arg(const Cpu *c, int i) { return f32_bits(arg(c, i)); }

void w32_ucrt_ceil(Cpu *c) { x87_return(c, ceil(double_arg(c, 0))); }
void w32_ucrt_floor(Cpu *c) { x87_return(c, floor(double_arg(c, 0))); }
void w32_ucrt_ldexp(Cpu *c) { x87_return(c, ldexp(double_arg(c, 0), (int)arg(c, 2))); }

void w32_ucrt_modf(Cpu *c)
{
    double whole, fraction = modf(double_arg(c, 0), &whole);
    stf64(arg(c, 2), whole);
    x87_return(c, fraction);
}

void w32_ucrt_copysignf(Cpu *c) { x87_return(c, copysignf(float_arg(c, 0), float_arg(c, 1))); }
void w32_ucrt_fminf(Cpu *c) { x87_return(c, fminf(float_arg(c, 0), float_arg(c, 1))); }
void w32_ucrt_nextafterf(Cpu *c) { x87_return(c, nextafterf(float_arg(c, 0), float_arg(c, 1))); }
void w32_ucrt_roundf(Cpu *c) { x87_return(c, roundf(float_arg(c, 0))); }
