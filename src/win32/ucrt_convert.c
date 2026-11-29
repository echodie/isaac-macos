#include <errno.h>
#include <stdlib.h>

#include "ucrt.h"

enum { STRUNCATE = 80, TRUNCATE = 0xffffffffu };

static int digit(int ch)
{
    return (unsigned)(ch - '0') < 10 ? ch - '0' : (unsigned)((ch | 32) - 'a') < 26 ? (ch | 32) - 'a' + 10 : 99;
}

// the strtol family at 32-bit widths: read the magnitude, then clamp like the standard says
static uint64_t parse(Cpu *c, uint32_t s, uint32_t end, int base, bool is_signed, int bits)
{
    uint32_t p = s;
    bool negative = false, overflow = false, any = false;
    uint64_t magnitude = 0;

    while (ld8(p) == ' ' || (unsigned)(ld8(p) - '\t') < 5)
        p++;

    if (ld8(p) == '+' || ld8(p) == '-')
        negative = ld8(p++) == '-';

    if ((base == 0 || base == 16) && ld8(p) == '0' && (ld8(p + 1) | 32) == 'x' && digit(ld8(p + 2)) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = ld8(p) == '0' ? 8 : 10;
    }

    for (int d; (d = digit(ld8(p))) < base; p++, any = true) {
        overflow |= magnitude > (UINT64_MAX - (uint64_t)d) / (uint64_t)base;
        magnitude = magnitude * (uint64_t)base + (uint64_t)d;
    }

    if (end)
        st32(end, any ? p : s);

    if (!any)
        return 0;

    uint64_t limit = bits == 64 ? UINT64_MAX : (1ull << bits) - 1;

    if (is_signed) {
        uint64_t most = (limit >> 1) + negative;

        if (overflow || magnitude > most) {
            st32(c->fs + TEB_ERRNO, ERANGE);
            return negative ? ~(limit >> 1) & limit : limit >> 1;
        }
    } else if (overflow || magnitude > limit) {
        st32(c->fs + TEB_ERRNO, ERANGE);
        return limit;
    }

    return (negative ? 0 - magnitude : magnitude) & limit;
}

CDECL(ucrt, strtol, uint32_t s, uint32_t end, int32_t base) { return (uint32_t)parse(c, s, end, base, true, 32); }
CDECL(ucrt, strtoul, uint32_t s, uint32_t end, int32_t base) { return (uint32_t)parse(c, s, end, base, false, 32); }
CDECL(ucrt, atoi, uint32_t s) { return (uint32_t)parse(c, s, 0, 10, true, 32); }

void w32_ucrt_strtoull(Cpu *c)
{
    uint64_t value = parse(c, arg(c, 0), arg(c, 1), (int)arg(c, 2), false, 64);
    c->edx = (uint32_t)(value >> 32);
    cdecl_return(c, (uint32_t)value);
}

void w32_ucrt_atof(Cpu *c)
{
    fpush(c, strtod(text(arg(c, 0)), 0));
    c->ret = pop32(c);
}

// the "C" locale maps bytes one to one. no buffer means report the size; _TRUNCATE converts what
// fits
static uint32_t fit(uint32_t available, uint32_t size, uint32_t count, uint32_t *length)
{
    *length = available;

    if (available < size)
        return 0;

    if (count != TRUNCATE || !size)
        return ERANGE;

    *length = size - 1;
    return STRUNCATE;
}

CDECL(ucrt, mbstowcs_s, uint32_t converted, uint32_t to, uint32_t size, uint32_t from, uint32_t count)
{
    uint32_t available = 0, length;

    while ((count == TRUNCATE || available < count) && ld8(from + available))
        available++;

    uint32_t status = to ? fit(available, size, count, &length) : (length = available, 0);

    if (status == ERANGE) {
        if (size)
            st16(to, 0);
        return ERANGE;
    }

    for (uint32_t i = 0; to && i < length; i++)
        st16(to + 2 * i, ld8(from + i));

    if (to)
        st16(to + 2 * length, 0);

    if (converted)
        st32(converted, length + 1);

    return status;
}

CDECL(ucrt, wcstombs_s, uint32_t converted, uint32_t to, uint32_t size, uint32_t from, uint32_t count)
{
    uint32_t available = 0, length;

    for (uint16_t unit; (count == TRUNCATE || available < count) && (unit = ld16(from + 2 * available)); available++)
        if (unit > 0xff) {
            if (to && size)
                st8(to, 0);
            st32(c->fs + TEB_ERRNO, ucrt_errno(EILSEQ));
            return ucrt_errno(EILSEQ);
        }

    uint32_t status = to ? fit(available, size, count, &length) : (length = available, 0);

    if (status == ERANGE) {
        if (size)
            st8(to, 0);
        return ERANGE;
    }

    for (uint32_t i = 0; to && i < length; i++)
        st8(to + i, (uint8_t)ld16(from + 2 * i));

    if (to)
        st8(to + length, 0);

    if (converted)
        st32(converted, length + 1);

    return status;
}
