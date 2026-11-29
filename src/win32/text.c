#include <stdlib.h>
#include <string.h>

#include "win32.h"

enum { CP_ACP = 0, CP_OEMCP = 1, CP_THREAD_ACP = 3, CP_UTF8 = 65001, MB_ERR_INVALID_CHARS = 8, REPLACEMENT = 0xfffd };

// the ansi code page is utf-8 (what macos names files in), so narrow strings pass as they are
static void check_code_page(uint32_t code_page)
{
    if (code_page != CP_ACP && code_page != CP_OEMCP && code_page != CP_THREAD_ACP && code_page != CP_UTF8)
        rt_fatal("code page %u is not supported", code_page);
}

// one code point, or -1 for a bad sequence (which then counts as one byte)
static int32_t decode(const uint8_t *s, size_t length, size_t *used)
{
    uint8_t lead = s[0];
    int count = lead < 0x80 ? 0 : lead >= 0xc2 && lead < 0xe0 ? 1 : lead >= 0xe0 && lead < 0xf0 ? 2 : lead >= 0xf0 && lead < 0xf5 ? 3 : -1;
    int32_t point = count == 0 ? lead : count == 1 ? lead & 0x1f : count == 2 ? lead & 0x0f : lead & 0x07;

    *used = 1;

    if (count < 0 || (size_t)count + 1 > length)
        return -1;

    for (int i = 1; i <= count; i++) {
        if ((s[i] & 0xc0) != 0x80)
            return -1;
        point = point << 6 | (s[i] & 0x3f);
    }

    if ((count == 2 && (point < 0x800 || (point >= 0xd800 && point < 0xe000))) || (count == 3 && (point < 0x10000 || point > 0x10ffff)))
        return -1;

    *used = (size_t)count + 1;
    return point;
}

// with no room it only counts
static int widen(const uint8_t *s, size_t length, uint32_t to, uint32_t room, bool strict)
{
    uint32_t units = 0;

    for (size_t at = 0, used; at < length; at += used) {
        int32_t point = decode(s + at, length - at, &used);

        if (point < 0 && strict)
            return -1;

        point = point < 0 ? REPLACEMENT : point;
        uint32_t needed = point >= 0x10000 ? 2 : 1;

        if (room && units + needed > room)
            return -2;

        if (room && needed == 2) {
            st16(to + 2 * units, (uint16_t)(0xd800 + ((point - 0x10000) >> 10)));
            st16(to + 2 * units + 2, (uint16_t)(0xdc00 + ((point - 0x10000) & 0x3ff)));
        } else if (room) {
            st16(to + 2 * units, (uint16_t)point);
        }

        units += needed;
    }

    return (int)units;
}

// unpaired surrogates become U+FFFD; with no buffer it only counts
static size_t narrow(uint32_t from, size_t units, char *to, size_t room, bool *overflow)
{
    size_t length = 0;
    *overflow = false;

    for (size_t i = 0; i < units; i++) {
        uint32_t point = ld16(from + 2 * (uint32_t)i);

        if (point >= 0xd800 && point < 0xdc00 && i + 1 < units && ld16(from + 2 * (uint32_t)i + 2) - 0xdc00u < 0x400) {
            point = 0x10000 + ((point - 0xd800) << 10) + (ld16(from + 2 * (uint32_t)i + 2) - 0xdc00u);
            i++;
        } else if (point >= 0xd800 && point < 0xe000) {
            point = REPLACEMENT;
        }

        char bytes[4];
        size_t count = point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;

        if (count == 1) {
            bytes[0] = (char)point;
        } else {
            for (size_t k = count - 1; k > 0; k--, point >>= 6)
                bytes[k] = (char)(0x80 | (point & 0x3f));
            bytes[0] = (char)((count == 2 ? 0xc0 : count == 3 ? 0xe0 : 0xf0) | point);
        }

        if (to && length + count > room) {
            *overflow = true;
            return length;
        }

        if (to)
            memcpy(to + length, bytes, count);

        length += count;
    }

    return length;
}

static size_t wide_length(uint32_t s)
{
    size_t length = 0;
    while (ld16(s + 2 * (uint32_t)length))
        length++;
    return length;
}

char *utf8_from_wide(uint32_t wide)
{
    bool overflow;
    size_t units = wide_length(wide), length = narrow(wide, units, 0, 0, &overflow);
    char *bytes = malloc(length + 1);

    narrow(wide, units, bytes, length, &overflow);
    bytes[length] = 0;
    return bytes;
}

// length without the terminator; stored with one if it fits
uint32_t wide_from_utf8(uint32_t to, uint32_t room, const char *s)
{
    uint32_t units = (uint32_t)widen((const uint8_t *)s, strlen(s), 0, 0, false);

    if (units < room) {
        widen((const uint8_t *)s, strlen(s), to, units, false);
        st16(to + 2 * units, 0);
    }

    return units;
}

STDCALL(kernel32, MultiByteToWideChar, uint32_t code_page, uint32_t flags, uint32_t from, int32_t length, uint32_t to,
        int32_t room)
{
    check_code_page(code_page);

    size_t bytes = length < 0 ? strlen(text(from)) + 1 : (size_t)length;
    int units = widen((const uint8_t *)text(from), bytes, to, room > 0 ? (uint32_t)room : 0, flags & MB_ERR_INVALID_CHARS);

    if (units == -1 || units == -2) {
        set_last_error(c, units == -1 ? 1113 : 122);
        return 0;
    }

    return (uint32_t)units;
}

STDCALL(kernel32, WideCharToMultiByte, uint32_t code_page, uint32_t flags, uint32_t from, int32_t length, uint32_t to,
        int32_t room, uint32_t default_char, uint32_t used_default)
{
    check_code_page(code_page);

    bool overflow;
    size_t units = length < 0 ? wide_length(from) + 1 : (size_t)length;
    size_t bytes = narrow(from, units, room > 0 ? text(to) : 0, room > 0 ? (size_t)room : 0, &overflow);

    if (used_default)
        st32(used_default, 0);

    if (overflow) {
        set_last_error(c, 122);
        return 0;
    }

    return (uint32_t)bytes;
}
