#include <stdio.h>
#include <string.h>
#include <time.h>

#include "win32.h"

// struct tm is nine ints; gmtime and localtime keep one per thread
static void store_tm(uint32_t va, const struct tm *tm)
{
    const int fields[] = {tm->tm_sec, tm->tm_min, tm->tm_hour, tm->tm_mday, tm->tm_mon,
                          tm->tm_year, tm->tm_wday, tm->tm_yday, tm->tm_isdst};
    for (int i = 0; i < 9; i++)
        st32(va + 4 * (uint32_t)i, (uint32_t)fields[i]);
}

static struct tm load_tm(uint32_t va)
{
    int f[9];
    for (int i = 0; i < 9; i++)
        f[i] = (int)ld32(va + 4 * (uint32_t)i);
    return (struct tm){.tm_sec = f[0], .tm_min = f[1], .tm_hour = f[2], .tm_mday = f[3], .tm_mon = f[4],
                       .tm_year = f[5], .tm_wday = f[6], .tm_yday = f[7], .tm_isdst = f[8]};
}

void w32_ucrt__time64(Cpu *c)
{
    uint64_t now = (uint64_t)time(0);

    if (arg(c, 0))
        st64(arg(c, 0), now);

    c->edx = (uint32_t)(now >> 32);
    cdecl_return(c, (uint32_t)now);
}

static uint32_t broken_down(Cpu *c, uint32_t time_va, struct tm *(*convert)(const time_t *, struct tm *))
{
    time_t value = (time_t)(int64_t)ld64(time_va);
    struct tm tm;

    if (value < 0 || !convert(&value, &tm)) {
        st32(c->fs + TEB_ERRNO, 22);
        return 0;
    }

    store_tm(c->fs + TEB_TM, &tm);
    return c->fs + TEB_TM;
}

CDECL(ucrt, _gmtime64, uint32_t time_va) { return broken_down(c, time_va, gmtime_r); }
CDECL(ucrt, _localtime64, uint32_t time_va) { return broken_down(c, time_va, localtime_r); }

void w32_ucrt__mkgmtime64(Cpu *c)
{
    struct tm tm = load_tm(arg(c, 0));
    int64_t value = timegm(&tm);

    store_tm(arg(c, 0), &tm);
    c->edx = (uint32_t)((uint64_t)value >> 32);
    cdecl_return(c, (uint32_t)value);
}

// the ucrt's "C" locale writes %c %x %X its own way (not their long # forms); # elsewhere drops
// leading zeros, which macos spells -
CDECL(ucrt, strftime, uint32_t to, uint32_t size, uint32_t format, uint32_t tm_va)
{
    char host[512];
    size_t length = 0;

    for (const char *f = text(format); *f && length + 24 < sizeof host; f++) {
        if (*f != '%') {
            host[length++] = *f;
            continue;
        }

        bool trimmed = f[1] == '#';
        f += trimmed;
        const char *with = f[1] == 'c' ? "%m/%d/%y %H:%M:%S" : f[1] == 'x' ? "%m/%d/%y" : f[1] == 'X' ? "%H:%M:%S" : 0;

        if (with) {
            length += (size_t)snprintf(host + length, sizeof host - length, "%s", with);
            f++;
        } else if (f[1]) {
            host[length++] = '%';
            if (trimmed)
                host[length++] = '-';
            host[length++] = *++f;
        }
    }

    host[length] = 0;
    struct tm tm = load_tm(tm_va);
    return (uint32_t)strftime(text(to), size, host, &tm);
}
