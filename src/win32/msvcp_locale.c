#include "msvcp.h"

// the "C" locale and codecvt<char, char, _Mbstatet>, the only facet the game asks for. facets keep
// _Facet_base's vtable: deleting dtor, _Incref, _Decref, then their own
enum {
    FACET_REFS = 4,
    LOCIMP_FACETS = 8,
    LOCIMP_COUNT = 12,
    LOCIMP_CATEGORIES = 16,
    LOCIMP_TRANSPARENT = 20,
    LOCIMP_NAME = 24,
    LOCIMP_SIZE = 32,
    CODECVT_SIZE = 16,
    ALL_CATEGORIES = 0x3f,
    LC_CTYPE = 2,
    NOCONV = 3,
};

static uint32_t g_global, g_codecvt_vtable, g_codecvt_id, g_id_count;

static void returns(Cpu *c, uint32_t value, uint32_t count)
{
    stdcall_return(c, value, (int)count);
}

static void incref(Cpu *c) { st32(c->ecx + FACET_REFS, ld32(c->ecx + FACET_REFS) + 1); returns(c, 0, 0); }

static void decref(Cpu *c)
{
    uint32_t refs = ld32(c->ecx + FACET_REFS) - 1;
    st32(c->ecx + FACET_REFS, refs);
    returns(c, refs ? 0 : c->ecx, 0);
}

// bit 0 of the argument frees the object
static void destroy_facet(Cpu *c)
{
    uint32_t self = c->ecx;

    if (arg(c, 0) & 1)
        rt_free(self);

    returns(c, self, 1);
}

static void keep(Cpu *c) { returns(c, c->ecx, 1); }

static void do_always_noconv(Cpu *c) { returns(c, 1, 0); }
static void do_max_length(Cpu *c) { returns(c, 1, 0); }
static void do_encoding(Cpu *c) { returns(c, 1, 0); }

// converts nothing: next positions stay at the starts
static void do_convert(Cpu *c)
{
    st32(arg(c, 3), arg(c, 1));
    st32(arg(c, 6), arg(c, 4));
    returns(c, NOCONV, 7);
}

static void do_unshift(Cpu *c)
{
    st32(arg(c, 3), arg(c, 1));
    returns(c, NOCONV, 4);
}

static void do_length(Cpu *c)
{
    uint32_t available = arg(c, 2) - arg(c, 1), wanted = arg(c, 3);
    returns(c, available < wanted ? available : wanted, 4);
}

uint32_t msvcp_vtable(Lifted *const *functions, int count)
{
    uint32_t table = rt_malloc(4 * (uint32_t)count);

    for (int i = 0; i < count; i++)
        st32(table + 4 * (uint32_t)i, rt_token(functions[i]));

    return table;
}

static uint32_t msvcp_global_locale(void)
{
    if (g_global)
        return g_global;

    static Lifted *const functions[] = {keep, incref, decref};
    g_global = rt_calloc(1, LOCIMP_SIZE);

    st32(g_global, msvcp_vtable(functions, 3));
    st32(g_global + FACET_REFS, 1);
    st32(g_global + LOCIMP_CATEGORIES, ALL_CATEGORIES);
    st32(g_global + LOCIMP_NAME, rt_strdup("C"));
    return g_global;
}

uint32_t msvcp_new_locale(void)
{
    uint32_t locale = rt_calloc(1, 8), implementation = msvcp_global_locale();

    st32(locale, implementation);
    st32(implementation + FACET_REFS, ld32(implementation + FACET_REFS) + 1);
    return locale;
}

void msvcp_delete_locale(uint32_t locale)
{
    if (!locale)
        return;

    uint32_t implementation = ld32(locale);
    st32(implementation + FACET_REFS, ld32(implementation + FACET_REFS) - 1);
    rt_free(locale);
}

uint32_t msvcp_codecvt_id(void)
{
    if (!g_codecvt_id)
        g_codecvt_id = rt_calloc(1, 4);

    return g_codecvt_id;
}

// hands out its number on first use
THISCALL(msvcp, locale_id, "??Bid@locale@std@@QAEIXZ")
{
    if (!ld32(self))
        st32(self, ++g_id_count);

    return ld32(self);
}

CXX_CDECL(msvcp, getgloballocale, "?_Getgloballocale@locale@std@@CAPAV_Locimp@12@XZ") { return msvcp_global_locale(); }

CXX_CDECL(msvcp, codecvt_category, "?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SAIPAPBVfacet@locale@2@PBV42@@Z",
          uint32_t saved, uint32_t locale)
{
    if (saved && !ld32(saved)) {
        if (!g_codecvt_vtable) {
            static Lifted *const functions[] = {destroy_facet, incref,           decref,     do_always_noconv,
                                                do_max_length, do_encoding,      do_convert, do_convert,
                                                do_unshift,    do_length};
            g_codecvt_vtable = msvcp_vtable(functions, 10);
        }

        uint32_t facet = rt_calloc(1, CODECVT_SIZE);
        st32(facet, g_codecvt_vtable);
        st32(saved, facet);
    }

    return LC_CTYPE;
}

// public members go through the virtuals so a derived facet can override them
enum { DO_ALWAYS_NOCONV = 3, DO_IN = 6, DO_OUT = 7, DO_UNSHIFT = 8 };

THISCALL(msvcp, always_noconv, "?always_noconv@codecvt_base@std@@QBE_NXZ")
{
    return win32_call(c, win32_virtual(self, DO_ALWAYS_NOCONV), self, false, 0, 0) & 0xff;
}

THISCALL(msvcp, codecvt_in, "?in@?$codecvt@DDU_Mbstatet@@@std@@QBEHAAU_Mbstatet@@PBD1AAPBDPAD3AAPAD@Z", uint32_t state,
         uint32_t from, uint32_t from_end, uint32_t from_next, uint32_t to, uint32_t to_end, uint32_t to_next)
{
    const uint32_t args[] = {state, from, from_end, from_next, to, to_end, to_next};
    return win32_call(c, win32_virtual(self, DO_IN), self, false, 7, args);
}

THISCALL(msvcp, codecvt_out, "?out@?$codecvt@DDU_Mbstatet@@@std@@QBEHAAU_Mbstatet@@PBD1AAPBDPAD3AAPAD@Z", uint32_t state,
         uint32_t from, uint32_t from_end, uint32_t from_next, uint32_t to, uint32_t to_end, uint32_t to_next)
{
    const uint32_t args[] = {state, from, from_end, from_next, to, to_end, to_next};
    return win32_call(c, win32_virtual(self, DO_OUT), self, false, 7, args);
}

THISCALL(msvcp, codecvt_unshift, "?unshift@?$codecvt@DDU_Mbstatet@@@std@@QBEHAAU_Mbstatet@@PAD1AAPAD@Z", uint32_t state,
         uint32_t to, uint32_t to_end, uint32_t to_next)
{
    const uint32_t args[] = {state, to, to_end, to_next};
    return win32_call(c, win32_virtual(self, DO_UNSHIFT), self, false, 4, args);
}
