#include <stdio.h>
#include <string.h>

#include "win32.h"

// dynamic_cast like msvc, on the image's rtti. the locator before a vtable gives its offset in the
// complete object, the construction displacement and the hierarchy; each base descriptor gives a
// type, how many bases it holds, where it is (mdisp/pdisp/vdisp) and whether it's visible
enum { CHD_MULTINH = 1, CHD_VIRTINH = 2, BCD_NOTVISIBLE = 1, BCD_AMBIGUOUS = 2 };

static bool same_type(uint32_t a, uint32_t b) { return a == b || !strcmp(text(a + 8), text(b + 8)); }

static int32_t offset_of(uint32_t object, uint32_t base)
{
    int32_t mdisp = (int32_t)ld32(base + 8), pdisp = (int32_t)ld32(base + 12), vdisp = (int32_t)ld32(base + 16);
    int32_t offset = 0;

    if (pdisp >= 0)
        offset = pdisp + (int32_t)ld32(ld32(object + (uint32_t)pdisp) + (uint32_t)vdisp);

    return offset + mdisp;
}

static uint32_t base_at(uint32_t hierarchy, uint32_t i) { return ld32(ld32(hierarchy + 12) + 4 * i); }

static uint32_t visible(uint32_t hierarchy, uint32_t target, uint32_t hidden)
{
    for (uint32_t i = 0; i < ld32(hierarchy + 8); i++) {
        uint32_t base = base_at(hierarchy, i);
        if (same_type(ld32(base), target) && !(ld32(base + 20) & hidden))
            return base;
    }

    return 0;
}

// downcast: the target holding the source at its offset (two at different offsets through virtual
// bases is ambiguous). otherwise crosscast to the one visible, unambiguous target
static uint32_t multiple(uint32_t object, uint32_t hierarchy, uint32_t source, int32_t at, uint32_t target, bool virtual)
{
    uint32_t count = ld32(hierarchy + 8), found = 0;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t base = base_at(hierarchy, i);

        if (!same_type(ld32(base), target))
            continue;

        for (uint32_t j = 0; j < ld32(base + 4); j++) {
            uint32_t contained = base_at(hierarchy, i + 1 + j);

            if (!same_type(ld32(contained), source) || offset_of(object, contained) != at)
                continue;

            if (!virtual)
                return base;
            if (found && offset_of(object, found) != offset_of(object, base))
                return 0;

            found = base;
        }
    }

    return found ? found : visible(hierarchy, target, BCD_NOTVISIBLE | BCD_AMBIGUOUS);
}

CDECL(vcruntime, __RTDynamicCast, uint32_t object, int32_t delta, uint32_t source, uint32_t target, uint32_t reference)
{
    if (!object)
        return 0;

    uint32_t locator = ld32(ld32(object) - 4), hierarchy = ld32(locator + 16);
    uint32_t complete = object - ld32(locator + 4);

    if (ld32(locator + 8))
        complete += ld32(object - ld32(locator + 8));

    uint32_t attributes = ld32(hierarchy + 4);
    int32_t at = (int32_t)(object - (uint32_t)delta - complete);
    uint32_t base = !(attributes & CHD_MULTINH) ? visible(hierarchy, target, BCD_NOTVISIBLE)
                                                : multiple(complete, hierarchy, source, at, target, attributes & CHD_VIRTINH);

    if (base)
        return complete + (uint32_t)offset_of(complete, base);

    if (reference)
        win32_throw(c, "std::bad_cast", "Bad dynamic_cast!");

    return 0;
}

// undecorated names like __unDName gives typeid().name(): ".?AVEntity@KAGE@@" is "class
// KAGE::Entity", templates in msvc's spelling
typedef struct Text {
    char data[1024];
    size_t length;
} Text;

typedef struct Names {
    char list[10][256];
    int count;
} Names;

static void put(Text *text, const char *part)
{
    size_t length = strlen(part);

    if (text->length + length < sizeof text->data) {
        memcpy(text->data + text->length, part, length + 1);
        text->length += length;
    }
}

static bool type_name(const char **at, Names *names, Text *out);

static void remember(Names *names, const char *name)
{
    if (names->count < 10)
        snprintf(names->list[names->count++], sizeof names->list[0], "%s", name);
}

// template number: 0-9 mean 1-10, else hex digits from A up to @; ? makes it negative
static bool number(const char **at, Text *out)
{
    bool negative = **at == '?';
    long long value = 0;

    if (negative)
        (*at)++;

    if (**at >= '0' && **at <= '9')
        value = *(*at)++ - '0' + 1;
    else {
        while (**at >= 'A' && **at <= 'P')
            value = value * 16 + (*(*at)++ - 'A');
        if (*(*at)++ != '@')
            return false;
    }

    char digits[32];
    snprintf(digits, sizeof digits, "%lld", negative ? -value : value);
    put(out, digits);
    return true;
}

static bool template_arguments(const char **at, Text *out)
{
    Names names = {0};
    bool first = true;

    put(out, "<");

    while (**at && **at != '@') {
        if (!first)
            put(out, ",");
        first = false;

        if ((*at)[0] == '$' && (*at)[1] == '0') {
            *at += 2;
            if (!number(at, out))
                return false;
        } else if (!type_name(at, &names, out))
            return false;
    }

    if (*(*at)++ != '@')
        return false;

    put(out, out->data[out->length - 1] == '>' ? " >" : ">");
    return true;
}

// fragments innermost first, each ending in @, the whole in another @
static bool qualified(const char **at, Names *names, Text *out)
{
    Text parts[16];
    int count = 0;

    while (**at && **at != '@' && count < 16) {
        Text *part = &parts[count++];
        part->length = 0;
        part->data[0] = 0;

        if (**at >= '0' && **at <= '9') {
            int index = *(*at)++ - '0';
            if (index >= names->count)
                return false;
            put(part, names->list[index]);
        } else if ((*at)[0] == '?' && (*at)[1] == '$') {
            *at += 2;
            const char *end = strchr(*at, '@');
            if (!end)
                return false;

            char name[256];
            snprintf(name, sizeof name, "%.*s", (int)(end - *at), *at);
            *at = end + 1;
            put(part, name);
            if (!template_arguments(at, part))
                return false;
            remember(names, part->data);
        } else {
            const char *end = strchr(*at, '@');
            if (!end)
                return false;

            snprintf(part->data, sizeof part->data, "%.*s", (int)(end - *at), *at);
            part->length = strlen(part->data);
            *at = end + 1;
            remember(names, part->data);
        }
    }

    if (*(*at)++ != '@')
        return false;

    for (int i = count - 1; i >= 0; i--) {
        put(out, parts[i].data);
        if (i)
            put(out, "::");
    }

    return true;
}

static bool type_name(const char **at, Names *names, Text *out)
{
    static const struct {
        const char *code, *name;
    } simple[] = {
        {"_N", "bool"}, {"_J", "__int64"}, {"_K", "unsigned __int64"}, {"_W", "wchar_t"},
        {"C", "signed char"}, {"D", "char"}, {"E", "unsigned char"}, {"F", "short"},
        {"G", "unsigned short"}, {"H", "int"}, {"I", "unsigned int"}, {"J", "long"},
        {"K", "unsigned long"}, {"M", "float"}, {"N", "double"}, {"O", "long double"}, {"X", "void"},
    };

    for (size_t i = 0; i < sizeof simple / sizeof *simple; i++)
        if (!strncmp(*at, simple[i].code, strlen(simple[i].code))) {
            *at += strlen(simple[i].code);
            put(out, simple[i].name);
            return true;
        }

    char kind = *(*at)++;

    switch (kind) {
    case 'V':
    case 'U':
    case 'T':
        put(out, kind == 'V' ? "class " : kind == 'U' ? "struct " : "union ");
        return qualified(at, names, out);

    case 'W':
        if (*(*at)++ != '4')
            return false;
        put(out, "enum ");
        return qualified(at, names, out);

    case 'P':
    case 'Q': {
        char cv = *(*at)++;
        if (cv < 'A' || cv > 'D' || !type_name(at, names, out))
            return false;
        put(out, cv == 'B' || cv == 'D' ? " const *" : " *");
        return true;
    }

    default:
        return false;
    }
}

// cached in the type descriptor's spare word
static uint32_t undecorated(uint32_t data)
{
    if (ld32(data))
        return ld32(data);

    const char *decorated = text(data + 4) + 1, *at = decorated;
    Text out = {.length = 0};
    Names names = {0};

    if (!(at[0] == '?' && at[1] == 'A' && type_name(&(const char *){at + 2}, &names, &out)))
        snprintf(out.data, sizeof out.data, "%s", decorated);

    while (out.length && out.data[out.length - 1] == ' ')
        out.data[--out.length] = 0;

    st32(data, rt_strdup(out.data));
    return ld32(data);
}

const char *win32_type_name(uint32_t descriptor) { return text(undecorated(descriptor + 4)); }

CDECL(vcruntime, __std_type_info_name, uint32_t data, uint32_t root) { return undecorated(data); }
