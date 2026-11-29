#include <errno.h>
#include <string.h>

#include "win32.h"

enum { STRUNCATE = 80, TRUNCATE = 0xffffffffu };

// "C" locale classes, the only locale the game uses
static int ascii_lower(int ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; }
static int ascii_upper(int ch) { return ch >= 'a' && ch <= 'z' ? ch - 32 : ch; }

CDECL(ucrt, isdigit, uint32_t ch) { return ch - '0' < 10 ? 4 : 0; }
CDECL(ucrt, isspace, uint32_t ch) { return ch == ' ' || ch - '\t' < 5 ? 8 : 0; }
CDECL(ucrt, iswspace, uint32_t ch) { return (uint16_t)ch == ' ' || (uint16_t)ch - '\t' < 5 ? 8 : 0; }

CDECL(ucrt, ispunct, uint32_t ch)
{
    return ch >= 0x21 && ch <= 0x7e && !(ch - '0' < 10 || (ch | 32) - 'a' < 26) ? 0x10 : 0;
}

CDECL(ucrt, tolower, uint32_t ch) { return (uint32_t)ascii_lower((int)ch); }
CDECL(ucrt, toupper, uint32_t ch) { return (uint32_t)ascii_upper((int)ch); }
CDECL(ucrt, towupper, uint32_t ch) { return (uint16_t)ascii_upper((uint16_t)ch); }

CDECL(ucrt, _stricmp, uint32_t a, uint32_t b)
{
    for (;; a++, b++) {
        int x = ascii_lower(ld8(a)), y = ascii_lower(ld8(b));
        if (x != y || !x)
            return (uint32_t)(x - y);
    }
}

CDECL(ucrt, _strnicmp, uint32_t a, uint32_t b, uint32_t count)
{
    for (; count; count--, a++, b++) {
        int x = ascii_lower(ld8(a)), y = ascii_lower(ld8(b));
        if (x != y || !x)
            return (uint32_t)(x - y);
    }
    return 0;
}

CDECL(ucrt, strncmp, uint32_t a, uint32_t b, uint32_t count) { return (uint32_t)strncmp(text(a), text(b), count); }
CDECL(ucrt, strcspn, uint32_t s, uint32_t reject) { return (uint32_t)strcspn(text(s), text(reject)); }
CDECL(ucrt, strspn, uint32_t s, uint32_t accept) { return (uint32_t)strspn(text(s), text(accept)); }

CDECL(ucrt, strpbrk, uint32_t s, uint32_t accept)
{
    const char *found = strpbrk(text(s), text(accept));
    return found ? s + (uint32_t)(found - text(s)) : 0;
}

CDECL(ucrt, strncpy, uint32_t to, uint32_t from, uint32_t count)
{
    strncpy(text(to), text(from), count);
    return to;
}

CDECL(ucrt, _strdup, uint32_t s) { return s ? rt_strdup(text(s)) : 0; }

// secure functions report broken contracts to the invalid parameter handler, which ends the process
static _Noreturn void invalid(const Cpu *c, const char *name)
{
    rt_fatal("%s was given an invalid parameter, called from 0x%08x", name, ld32(c->esp));
}

CDECL(ucrt, strcpy_s, uint32_t to, uint32_t size, uint32_t from)
{
    size_t length = from ? strlen(text(from)) : 0;

    if (!to || !size || !from || length >= size)
        invalid(c, "strcpy_s");

    memcpy(text(to), text(from), length + 1);
    return 0;
}

CDECL(ucrt, strcat_s, uint32_t to, uint32_t size, uint32_t from)
{
    size_t start = to ? strnlen(text(to), size) : 0, length = from ? strlen(text(from)) : 0;

    if (!to || !size || !from || start == size || start + length >= size)
        invalid(c, "strcat_s");

    memcpy(text(to) + start, text(from), length + 1);
    return 0;
}

// a count of _TRUNCATE copies what fits
CDECL(ucrt, strncpy_s, uint32_t to, uint32_t size, uint32_t from, uint32_t count)
{
    if (!count && !to && !size)
        return 0;

    if (!to || !size || (!from && count))
        invalid(c, "strncpy_s");

    size_t length = count ? strnlen(text(from), count == TRUNCATE ? size : count) : 0;

    if (count == TRUNCATE && length == size) {
        memcpy(text(to), text(from), size - 1);
        text(to)[size - 1] = 0;
        return STRUNCATE;
    }

    if (length >= size)
        invalid(c, "strncpy_s");

    memcpy(text(to), text(from), length);
    text(to)[length] = 0;
    return 0;
}

CDECL(vcruntime, memchr, uint32_t s, uint32_t ch, uint32_t count)
{
    const void *found = memchr(text(s), (int)ch, count);
    return found ? s + (uint32_t)((const char *)found - text(s)) : 0;
}

CDECL(vcruntime, memcpy, uint32_t to, uint32_t from, uint32_t count)
{
    memmove(text(to), text(from), count);
    return to;
}

CDECL(vcruntime, memmove, uint32_t to, uint32_t from, uint32_t count)
{
    memmove(text(to), text(from), count);
    return to;
}

CDECL(vcruntime, memset, uint32_t to, uint32_t value, uint32_t count)
{
    memset(text(to), (int)value, count);
    return to;
}

CDECL(vcruntime, strchr, uint32_t s, uint32_t ch)
{
    const char *found = strchr(text(s), (int)(char)ch);
    return found ? s + (uint32_t)(found - text(s)) : 0;
}

CDECL(vcruntime, strstr, uint32_t s, uint32_t needle)
{
    const char *found = strstr(text(s), text(needle));
    return found ? s + (uint32_t)(found - text(s)) : 0;
}
