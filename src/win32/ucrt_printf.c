#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ucrt.h"

enum {
    LEGACY_VSPRINTF_NULL_TERMINATION = 1,
    STANDARD_SNPRINTF_BEHAVIOR = 2,
    TRUNCATE = 0xffffffffu,
};

typedef enum { PLAIN, CHAR, SHORT, LONG, WIDE, LONG_LONG } Length;

typedef struct Output {
    char *data;
    size_t length, capacity;
} Output;

static void append(Output *out, const char *data, size_t length)
{
    if (out->length + length + 1 > out->capacity) {
        out->capacity = (out->length + length + 1) * 2;
        out->data = realloc(out->data, out->capacity);
    }

    memcpy(out->data + out->length, data, length);
    out->length += length;
    out->data[out->length] = 0;
}

static void appendf(Output *out, const char *spec, ...) __attribute__((format(printf, 2, 3)));

static void appendf(Output *out, const char *spec, ...)
{
    char small[128], *large = 0;
    va_list args, again;

    va_start(args, spec);
    va_copy(again, args);
    int length = vsnprintf(small, sizeof small, spec, args);

    if (length >= (int)sizeof small) {
        large = malloc((size_t)length + 1);
        vsnprintf(large, (size_t)length + 1, spec, again);
    }

    append(out, large ? large : small, (size_t)length);
    free(large);
    va_end(again);
    va_end(args);
}

static uint32_t next32(uint32_t *args)
{
    uint32_t value = ld32(*args);
    *args += 4;
    return value;
}

static uint64_t next64(uint32_t *args)
{
    uint64_t value = ld64(*args);
    *args += 8;
    return value;
}

// the "C" locale narrows utf-16 one to one; units above 0xff fail
static char *narrow(uint32_t wide, int limit)
{
    size_t length = 0;
    while ((limit < 0 || (int)length < limit) && ld16(wide + 2 * (uint32_t)length))
        length++;

    char *bytes = malloc(length + 1);

    for (size_t i = 0; i < length; i++) {
        uint16_t unit = ld16(wide + 2 * (uint32_t)i);

        if (unit > 0xff) {
            free(bytes);
            return 0;
        }

        bytes[i] = (char)unit;
    }

    bytes[length] = 0;
    return bytes;
}

// inf, nan, -nan(ind) for x86's default nan, nan(snan) for a signaling one, padded like numbers
static void special(Output *out, const char *flags, int width, char conversion, double value)
{
    uint64_t bits = f64_word(value);
    bool negative = bits >> 63, upper = conversion >= 'A' && conversion <= 'Z';
    const char *body = isinf(value) ? "inf" : bits == 0xfff8000000000000ull ? "nan(ind)"
                     : f64_signaling(value) ? "nan(snan)" : "nan";
    char word[16], spec[16];
    size_t i = 0;

    if (negative)
        word[i++] = '-';
    else if (strchr(flags, '+'))
        word[i++] = '+';
    else if (strchr(flags, ' '))
        word[i++] = ' ';

    for (const char *b = body; *b; b++)
        word[i++] = upper ? (char)(*b >= 'a' && *b <= 'z' ? *b - 32 : *b) : *b;
    word[i] = 0;

    snprintf(spec, sizeof spec, "%%%s*s", strchr(flags, '-') ? "-" : "");
    appendf(out, spec, width < 0 ? 0 : width, word);
}

static int ucrt_format(Cpu *c, uint64_t options, const char *format, uint32_t args, Output *out)
{
    append(out, "", 0);

    for (const char *f = format; *f;) {
        if (*f != '%') {
            const char *run = strchr(f, '%');
            size_t length = run ? (size_t)(run - f) : strlen(f);
            append(out, f, length);
            f += length;
            continue;
        }

        if (*++f == '%') {
            append(out, "%", 1);
            f++;
            continue;
        }

        char flags[8] = "";
        size_t flag_count = 0;

        for (; *f && strchr("-+ #0", *f); f++)
            if (flag_count < sizeof flags - 1 && !strchr(flags, *f))
                flags[flag_count++] = *f;

        int width = -1, precision = -1;

        if (*f == '*') {
            width = (int)next32(&args);
            f++;
            if (width < 0 && flag_count < sizeof flags - 1) {
                flags[flag_count++] = '-';
                width = -width;
            }
        } else {
            for (width = *f >= '0' && *f <= '9' ? 0 : -1; *f >= '0' && *f <= '9'; f++)
                width = width * 10 + (*f - '0');
        }

        if (*f == '.') {
            f++;
            if (*f == '*') {
                precision = (int)next32(&args);
                precision = precision < 0 ? -1 : precision;
                f++;
            } else {
                for (precision = 0; *f >= '0' && *f <= '9'; f++)
                    precision = precision * 10 + (*f - '0');
            }
        }

        Length length = PLAIN;

        if (f[0] == 'h')
            length = f[1] == 'h' ? (f += 2, CHAR) : (f++, SHORT);
        else if (f[0] == 'l')
            length = f[1] == 'l' ? (f += 2, LONG_LONG) : (f++, LONG);
        else if (f[0] == 'I' && f[1] == '6' && f[2] == '4')
            length = LONG_LONG, f += 3;
        else if (f[0] == 'I' && f[1] == '3' && f[2] == '2')
            f += 3;
        else if (f[0] == 'j')
            length = LONG_LONG, f++;
        else if (f[0] == 'w')
            length = WIDE, f++;
        else if (strchr("ILzt", f[0]) && f[0])
            f++;

        char conversion = *f++, spec[32];

        if (width >= 0)
            snprintf(spec, sizeof spec, "%%%s%d", flags, width);
        else
            snprintf(spec, sizeof spec, "%%%s", flags);

        if (precision >= 0 && conversion != 'c' && conversion != 'C')
            snprintf(spec + strlen(spec), sizeof spec - strlen(spec), ".%d", precision);

        switch (conversion) {
        case 'd':
        case 'i': {
            int64_t value = length == LONG_LONG ? (int64_t)next64(&args) : (int32_t)next32(&args);
            value = length == CHAR ? (int8_t)value : length == SHORT ? (int16_t)value : value;
            strcat(spec, "lld");
            appendf(out, spec, (long long)value);
            break;
        }
        case 'o':
        case 'u':
        case 'x':
        case 'X': {
            uint64_t value = length == LONG_LONG ? next64(&args) : next32(&args);
            value = length == CHAR ? (uint8_t)value : length == SHORT ? (uint16_t)value : value;
            size_t end = strlen(spec);
            snprintf(spec + end, sizeof spec - end, "ll%c", conversion);
            appendf(out, spec, (unsigned long long)value);
            break;
        }
        case 'p': {
            uint32_t value = next32(&args);
            snprintf(spec + strlen(spec), sizeof spec - strlen(spec), precision < 0 ? ".8X" : "X");
            appendf(out, spec, value);
            break;
        }
        case 'c':
        case 'C': {
            uint32_t value = next32(&args);
            bool wide = conversion == 'C' ? length != SHORT : length == LONG || length == WIDE;

            if (wide && (uint16_t)value > 0xff)
                return -1;

            strcat(spec, "c");
            appendf(out, spec, (int)(uint8_t)value);
            break;
        }
        case 's':
        case 'S': {
            uint32_t value = next32(&args);
            bool wide = conversion == 'S' ? length != SHORT : length == LONG || length == WIDE;
            char *converted = wide && value ? narrow(value, precision) : 0;

            if (wide && value && !converted)
                return -1;

            strcat(spec, "s");
            appendf(out, spec, !value ? "(null)" : wide ? converted : text(value));
            free(converted);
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
            double value = f64_bits(next64(&args));

            if (!isfinite(value)) {
                special(out, flags, width, conversion, value);
                break;
            }

            if ((conversion == 'a' || conversion == 'A') && precision < 0)
                strcat(spec, ".13");

            size_t end = strlen(spec);
            snprintf(spec + end, sizeof spec - end, "%c", conversion);
            appendf(out, spec, value);
            break;
        }
        default:
            rt_fatal("printf conversion %%%c is not supported, called from 0x%08x", conversion, ld32(c->esp));
        }
    }

    return 0;
}

CDECL(ucrt, __stdio_common_vsprintf, uint32_t options, uint32_t options_high, uint32_t buffer, uint32_t count,
      uint32_t format, uint32_t locale, uint32_t args)
{
    Output out = {0};

    if (ucrt_format(c, options, text(format), args, &out) < 0) {
        free(out.data);
        return (uint32_t)-1;
    }

    uint32_t length = (uint32_t)out.length, result = length;

    if (!buffer) {
        result = count ? (uint32_t)-1 : length;
    } else if (length < count) {
        memcpy(text(buffer), out.data, length + 1);
    } else if (options & STANDARD_SNPRINTF_BEHAVIOR) {
        if (count) {
            memcpy(text(buffer), out.data, count - 1);
            text(buffer)[count - 1] = 0;
        }
    } else {
        memcpy(text(buffer), out.data, count);
        result = length == count && options & LEGACY_VSPRINTF_NULL_TERMINATION ? length : (uint32_t)-1;
    }

    free(out.data);
    return result;
}

CDECL(ucrt, __stdio_common_vsprintf_s, uint32_t options, uint32_t options_high, uint32_t buffer, uint32_t size,
      uint32_t format, uint32_t locale, uint32_t args)
{
    Output out = {0};

    if (!buffer || !size || ucrt_format(c, options, text(format), args, &out) < 0 || out.length >= size)
        rt_fatal("vsprintf_s was given an invalid parameter, called from 0x%08x", ld32(c->esp));

    memcpy(text(buffer), out.data, out.length + 1);
    free(out.data);
    return (uint32_t)out.length;
}

// at most count chars, or what fits with _TRUNCATE
CDECL(ucrt, __stdio_common_vsnprintf_s, uint32_t options, uint32_t options_high, uint32_t buffer, uint32_t size,
      uint32_t count, uint32_t format, uint32_t locale, uint32_t args)
{
    Output out = {0};

    if (!buffer || !size || ucrt_format(c, options, text(format), args, &out) < 0)
        rt_fatal("vsnprintf_s was given an invalid parameter, called from 0x%08x", ld32(c->esp));

    uint32_t length = (uint32_t)out.length, result = length;

    if (count != TRUNCATE && length > count) {
        length = count;
        result = (uint32_t)-1;
    }

    if (length >= size) {
        if (count != TRUNCATE && count >= size)
            rt_fatal("vsnprintf_s ran out of buffer, called from 0x%08x", ld32(c->esp));
        length = size - 1;
        result = (uint32_t)-1;
    }

    memcpy(text(buffer), out.data, length);
    text(buffer)[length] = 0;
    free(out.data);
    return result;
}

CDECL(ucrt, __stdio_common_vfprintf, uint32_t options, uint32_t options_high, uint32_t stream, uint32_t format,
      uint32_t locale, uint32_t args)
{
    Output out = {0};
    int failed = ucrt_format(c, options, text(format), args, &out) < 0 ||
                 ucrt_stream_write(stream, out.data, out.length) < 0;

    free(out.data);
    return failed ? (uint32_t)-1 : (uint32_t)out.length;
}
