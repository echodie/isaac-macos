#include <stdlib.h>
#include <string.h>

#include "ucrt.h"

enum { SECURE = 1 };

typedef struct Scan {
    const char *at, *end;
} Scan;

static bool space(int ch) { return ch == ' ' || (unsigned)(ch - '\t') < 5; }
static int peek(const Scan *s) { return s->at < s->end ? (uint8_t)*s->at : -1; }

static void skip_space(Scan *s)
{
    while (space(peek(s)))
        s->at++;
}

static int digit(int ch)
{
    return (unsigned)(ch - '0') < 10 ? ch - '0' : (unsigned)((ch | 32) - 'a') < 26 ? (ch | 32) - 'a' + 10 : 99;
}

// up to width chars of an integer in base, or in the base its prefix names
static bool integer(Scan *s, int width, int base, uint64_t *value)
{
    const char *start = s->at, *limit = width > 0 && s->at + width < s->end ? s->at + width : s->end;
    bool negative = false, any = false;
    uint64_t magnitude = 0;

    if (s->at < limit && (*s->at == '+' || *s->at == '-'))
        negative = *s->at++ == '-';

    if ((base == 0 || base == 16) && s->at + 1 < limit && s->at[0] == '0' && (s->at[1] | 32) == 'x') {
        s->at += 2;
        base = 16;
        any = true;
    } else if (base == 0) {
        base = s->at < limit && *s->at == '0' ? 8 : 10;
    }

    for (int d; s->at < limit && (d = digit((uint8_t)*s->at)) < base; s->at++, any = true)
        magnitude = magnitude * (uint64_t)base + (uint64_t)d;

    if (!any) {
        s->at = start;
        return false;
    }

    *value = negative ? 0 - magnitude : magnitude;
    return true;
}

static bool real(Scan *s, int width, double *value)
{
    size_t available = (size_t)(s->end - s->at), length = width > 0 && (size_t)width < available ? (size_t)width : available;
    char *copy = strndup(s->at, length), *stop;

    *value = strtod(copy, &stop);
    bool any = stop != copy;
    s->at += stop - copy;
    free(copy);
    return any;
}

static void store(uint32_t to, int size, uint64_t value)
{
    switch (size) {
    case 1: st8(to, (uint8_t)value); break;
    case 2: st16(to, (uint16_t)value); break;
    case 8: st64(to, value); break;
    default: st32(to, (uint32_t)value); break;
    }
}

// a scanset after '[': a leading ']' is part of the set
static const char *scanset(const char *f, bool set[256])
{
    bool negate = *f == '^';
    f += negate;

    memset(set, 0, 256);

    for (bool first = true; *f && (first || *f != ']'); f++, first = false) {
        if (f[1] == '-' && f[2] && f[2] != ']') {
            for (int ch = (uint8_t)f[0]; ch <= (uint8_t)f[2]; ch++)
                set[ch] = true;
            f += 2;
        } else {
            set[(uint8_t)*f] = true;
        }
    }

    for (int ch = 0; negate && ch < 256; ch++)
        set[ch] = !set[ch];

    return *f ? f + 1 : f;
}

static int scan(Cpu *c, uint64_t options, Scan *s, const char *f, uint32_t args)
{
    const char *input = s->at;
    int assigned = 0, conversions = 0;

    while (*f) {
        if (space((uint8_t)*f)) {
            skip_space(s);
            f++;
            continue;
        }

        if (*f != '%' || f[1] == '%') {
            f += *f == '%';

            if (*f == '%')
                skip_space(s);

            if (peek(s) < 0)
                return conversions ? assigned : -1;

            if (peek(s) != (uint8_t)*f)
                return assigned;

            s->at++;
            f++;
            continue;
        }

        f++;
        bool suppress = *f == '*';
        f += suppress;

        int width = 0;
        for (; *f >= '0' && *f <= '9'; f++)
            width = width * 10 + (*f - '0');

        int size = 4;
        bool wide = false;

        if (f[0] == 'h')
            size = f[1] == 'h' ? (f += 2, 1) : (f++, 2);
        else if (f[0] == 'l' && f[1] == 'l')
            size = 8, f += 2;
        else if (f[0] == 'l' || f[0] == 'w')
            wide = true, size = 8, f++;
        else if (f[0] == 'I' && f[1] == '6' && f[2] == '4')
            size = 8, f += 3;
        else if (f[0] == 'I' && f[1] == '3' && f[2] == '2')
            f += 3;
        else if (f[0] == 'j')
            size = 8, f++;
        else if (f[0] && strchr("ILzt", f[0]))
            f++;

        char conversion = *f++;

        if (conversion != '[' && conversion != 'c' && conversion != 'n')
            skip_space(s);

        if (conversion != 'n' && peek(s) < 0)
            return conversions ? assigned : -1;

        uint32_t destination = suppress ? 0 : ld32(args);
        if (!suppress)
            args += 4;

        switch (conversion) {
        case 'n':
            if (destination)
                store(destination, wide ? 4 : size, (uint64_t)(s->at - input));
            continue;
        case 'd':
        case 'i':
        case 'o':
        case 'u':
        case 'x':
        case 'X':
        case 'p': {
            int base = conversion == 'd' || conversion == 'u' ? 10 : conversion == 'i' ? 0 : conversion == 'o' ? 8 : 16;
            uint64_t value;

            if (!integer(s, width, base, &value))
                return assigned;

            if (destination)
                store(destination, conversion == 'p' || wide ? 4 : size, value);
            break;
        }
        case 'e':
        case 'E':
        case 'f':
        case 'F':
        case 'g':
        case 'G':
        case 'a':
        case 'A': {
            double value;

            if (!real(s, width, &value))
                return assigned;

            if (destination && (wide || size == 8))
                stf64(destination, value);
            else if (destination)
                stf32(destination, (float)value);
            break;
        }
        case 's':
        case 'c':
        case '[': {
            bool set[256];

            if (conversion == '[')
                f = scanset(f, set);

            uint32_t room = destination && options & SECURE ? ld32(args) : UINT32_MAX;

            if (destination && options & SECURE)
                args += 4;

            int limit = width ? width : conversion == 'c' ? 1 : -1;
            uint32_t length = 0;

            while (peek(s) >= 0 && (limit < 0 || (int)length < limit) &&
                   (conversion == 'c' || (conversion == 's' ? !space(peek(s)) : set[peek(s)]))) {
                if (destination && length + (conversion != 'c') >= room) {
                    store(destination, wide ? 2 : 1, 0);
                    return assigned;
                }

                if (destination)
                    store(destination + length * (wide ? 2 : 1), wide ? 2 : 1, (uint8_t)*s->at);

                s->at++;
                length++;
            }

            if (!length || (conversion == 'c' && (int)length < limit))
                return assigned;

            if (destination && conversion != 'c')
                store(destination + length * (wide ? 2 : 1), wide ? 2 : 1, 0);
            break;
        }
        default:
            rt_fatal("scanf conversion %%%c is not supported, called from 0x%08x", conversion, ld32(c->esp));
        }

        conversions++;
        assigned += destination != 0;
    }

    return assigned;
}

CDECL(ucrt, __stdio_common_vsscanf, uint32_t options, uint32_t options_high, uint32_t buffer, uint32_t count,
      uint32_t format, uint32_t locale, uint32_t args)
{
    size_t length = count == 0xffffffffu ? strlen(text(buffer)) : strnlen(text(buffer), count);
    Scan s = {text(buffer), text(buffer) + length};
    return (uint32_t)scan(c, options, &s, text(format), args);
}
