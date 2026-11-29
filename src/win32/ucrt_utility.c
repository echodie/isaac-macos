#include <string.h>

#include "ucrt.h"
#include "win32.h"

// rand and qsort exactly like the ucrt: same sequence per seed, same order for equal elements
void ucrt_rand_seed(Cpu *c, uint32_t seed)
{
    st32(c->fs + TEB_RAND_SEED, seed);
    st32(c->fs + TEB_RAND_SEEDED, 1);
}

uint32_t ucrt_rand_next(Cpu *c)
{
    uint32_t seed = ld32(c->fs + TEB_RAND_SEEDED) ? ld32(c->fs + TEB_RAND_SEED) : 1;
    seed = seed * 214013 + 2531011;
    st32(c->fs + TEB_RAND_SEED, seed);
    st32(c->fs + TEB_RAND_SEEDED, 1);
    return seed >> 16 & 0x7fff;
}

CDECL(ucrt, srand, uint32_t seed)
{
    ucrt_rand_seed(c, seed);
    return 0;
}

CDECL(ucrt, rand) { return ucrt_rand_next(c); }

typedef struct Sort {
    Cpu *c;
    uint32_t width, compare;
} Sort;

static int32_t compare(const Sort *s, uint32_t a, uint32_t b)
{
    push32(s->c, b);
    push32(s->c, a);
    rt_invoke(s->c, s->compare);
    s->c->esp += 8;
    return (int32_t)s->c->eax;
}

static void swap(const Sort *s, uint32_t a, uint32_t b)
{
    if (a == b)
        return;

    for (uint32_t i = 0; i < s->width; i++) {
        uint8_t t = ld8(a + i);
        st8(a + i, ld8(b + i));
        st8(b + i, t);
    }
}

static void short_sort(const Sort *s, uint32_t lo, uint32_t hi)
{
    for (; hi > lo; hi -= s->width) {
        uint32_t max = lo;

        for (uint32_t p = lo + s->width; p <= hi; p += s->width)
            if (compare(s, p, max) > 0)
                max = p;

        swap(s, max, hi);
    }
}

CDECL(ucrt, qsort, uint32_t base, uint32_t count, uint32_t width, uint32_t comparator)
{
    enum { CUTOFF = 8, STACK = 30 };
    Sort s = {c, width, comparator};
    uint32_t lo_stack[STACK], hi_stack[STACK];
    int depth = 0;

    if (count < 2 || !width)
        return 0;

    uint32_t lo = base, hi = base + width * (count - 1);

    for (;;) {
        uint32_t size = (hi - lo) / width + 1;

        if (size <= CUTOFF) {
            short_sort(&s, lo, hi);
        } else {
            uint32_t mid = lo + size / 2 * width;

            if (compare(&s, lo, mid) > 0)
                swap(&s, lo, mid);
            if (compare(&s, lo, hi) > 0)
                swap(&s, lo, hi);
            if (compare(&s, mid, hi) > 0)
                swap(&s, mid, hi);

            uint32_t low = lo, high = hi;

            for (;;) {
                if (mid > low)
                    do
                        low += width;
                    while (low < mid && compare(&s, low, mid) <= 0);

                if (mid <= low)
                    do
                        low += width;
                    while (low <= hi && compare(&s, low, mid) <= 0);

                do
                    high -= width;
                while (high > mid && compare(&s, high, mid) > 0);

                if (high < low)
                    break;

                swap(&s, low, high);

                if (mid == high)
                    mid = low;
            }

            high += width;

            if (mid < high)
                do
                    high -= width;
                while (high > mid && compare(&s, high, mid) == 0);

            if (mid >= high)
                do
                    high -= width;
                while (high > lo && compare(&s, high, mid) == 0);

            if (high - lo >= hi - low) {
                if (lo < high) {
                    lo_stack[depth] = lo;
                    hi_stack[depth++] = high;
                }
                if (low < hi) {
                    lo = low;
                    continue;
                }
            } else {
                if (low < hi) {
                    lo_stack[depth] = low;
                    hi_stack[depth++] = hi;
                }
                if (lo < high) {
                    hi = high;
                    continue;
                }
            }
        }

        if (--depth < 0)
            return 0;

        lo = lo_stack[depth];
        hi = hi_stack[depth];
    }
}
