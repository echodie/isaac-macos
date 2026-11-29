#include <stdio.h>
#include <string.h>

#include "msvcp.h"
#include "ucrt.h"

// iostreams over the layouts the headers gave the game. basic_streambuf keeps its buffers through
// pointers to its own fields so a derived buffer can move them
enum {
    SB_GFIRST = 4,
    SB_PFIRST = 8,
    SB_IGFIRST = 12,
    SB_IPFIRST = 16,
    SB_GNEXT = 20,
    SB_PNEXT = 24,
    SB_IGNEXT = 28,
    SB_IPNEXT = 32,
    SB_GCOUNT = 36,
    SB_PCOUNT = 40,
    SB_IGCOUNT = 44,
    SB_IPCOUNT = 48,
    SB_PLOCALE = 52,
};

enum {
    SB_DESTROY,
    SB_LOCK,
    SB_UNLOCK,
    SB_OVERFLOW,
    SB_PBACKFAIL,
    SB_SHOWMANYC,
    SB_UNDERFLOW,
    SB_UFLOW,
    SB_XSGETN,
    SB_XSPUTN,
    SB_SEEKOFF,
    SB_SEEKPOS,
    SB_SETBUF,
    SB_SYNC,
    SB_IMBUE,
    SB_SLOTS,
};

// basic_ios<char>, ios_base first. 64-bit streamsize makes it 8-aligned, so msvc pads the vfptr to
// 8
enum {
    IOS_STDSTR = 0x08,
    IOS_STATE = 0x0c,
    IOS_EXCEPT = 0x10,
    IOS_FLAGS = 0x14,
    IOS_PRECISION = 0x18,
    IOS_WIDTH = 0x20,
    IOS_ARRAY = 0x28,
    IOS_CALLS = 0x2c,
    IOS_LOCALE = 0x30,
    IOS_STREAMBUF = 0x38,
    IOS_TIE = 0x3c,
    IOS_FILL = 0x40,
    IOS_SIZE = 0x48,
    ISTREAM_COUNT = 0x08,
};

enum {
    EOF_ = -1,
    GOODBIT = 0,
    EOFBIT = 1,
    FAILBIT = 2,
    BADBIT = 4,
    STATMASK = 0x17,
    SKIPWS = 0x1,
    UNITBUF = 0x2,
    UPPERCASE = 0x4,
    SHOWBASE = 0x8,
    SHOWPOS = 0x20,
    LEFT = 0x40,
    INTERNAL = 0x100,
    ADJUSTFIELD = 0x1c0,
    DEC = 0x200,
    OCT = 0x400,
    HEX = 0x800,
    BASEFIELD = 0xe00,
};

static uint32_t g_streambuf_vtable, g_ios_vtable, g_ostream_vtable, g_iostream_vtable;
static uint32_t g_ostream_vbtable, g_istream_vbtable, g_iostream_ostream_vbtable;

static uint32_t call(Cpu *c, uint32_t object, int slot, int count, const uint32_t *args)
{
    return win32_call(c, win32_virtual(object, slot), object, false, count, args);
}

// the virtual base, through the vbtable offset
static uint32_t ios_of(uint32_t stream) { return stream + ld32(ld32(stream) + 4); }

//

static uint32_t field(uint32_t sb, int indirect) { return ld32(sb + (uint32_t)indirect); }
static uint32_t gnext(uint32_t sb) { return ld32(field(sb, SB_IGNEXT)); }
static uint32_t pnext(uint32_t sb) { return ld32(field(sb, SB_IPNEXT)); }
static int32_t gavail(uint32_t sb) { return gnext(sb) ? (int32_t)ld32(field(sb, SB_IGCOUNT)) : 0; }
static int32_t pavail(uint32_t sb) { return pnext(sb) ? (int32_t)ld32(field(sb, SB_IPCOUNT)) : 0; }

static void gbump(uint32_t sb, int32_t by)
{
    st32(field(sb, SB_IGCOUNT), ld32(field(sb, SB_IGCOUNT)) - (uint32_t)by);
    st32(field(sb, SB_IGNEXT), gnext(sb) + (uint32_t)by);
}

static void pbump(uint32_t sb, int32_t by)
{
    st32(field(sb, SB_IPCOUNT), ld32(field(sb, SB_IPCOUNT)) - (uint32_t)by);
    st32(field(sb, SB_IPNEXT), pnext(sb) + (uint32_t)by);
}

static int32_t sputc(Cpu *c, uint32_t sb, uint8_t ch)
{
    if (pavail(sb) > 0) {
        st8(pnext(sb), ch);
        pbump(sb, 1);
        return ch;
    }

    uint32_t args[] = {ch};
    return (int32_t)call(c, sb, SB_OVERFLOW, 1, args);
}

static int32_t sgetc(Cpu *c, uint32_t sb) { return gavail(sb) > 0 ? ld8(gnext(sb)) : (int32_t)call(c, sb, SB_UNDERFLOW, 0, 0); }

static int32_t sbumpc(Cpu *c, uint32_t sb)
{
    if (gavail(sb) <= 0)
        return (int32_t)call(c, sb, SB_UFLOW, 0, 0);

    uint8_t ch = ld8(gnext(sb));
    gbump(sb, 1);
    return ch;
}

static int32_t snextc(Cpu *c, uint32_t sb)
{
    if (gavail(sb) > 1) {
        gbump(sb, 1);
        return ld8(gnext(sb));
    }

    return sbumpc(c, sb) == EOF_ ? EOF_ : sgetc(c, sb);
}

static int64_t sputn(Cpu *c, uint32_t sb, uint32_t data, int64_t count)
{
    uint32_t args[] = {data, (uint32_t)count, (uint32_t)((uint64_t)count >> 32)};
    uint32_t low = call(c, sb, SB_XSPUTN, 3, args);
    return (int64_t)((uint64_t)c->edx << 32 | low);
}

static int32_t pubsync(Cpu *c, uint32_t sb) { return (int32_t)call(c, sb, SB_SYNC, 0, 0); }

//

static void init_buffers(uint32_t sb)
{
    st32(sb + SB_IGFIRST, sb + SB_GFIRST);
    st32(sb + SB_IPFIRST, sb + SB_PFIRST);
    st32(sb + SB_IGNEXT, sb + SB_GNEXT);
    st32(sb + SB_IPNEXT, sb + SB_PNEXT);
    st32(sb + SB_IGCOUNT, sb + SB_GCOUNT);
    st32(sb + SB_IPCOUNT, sb + SB_PCOUNT);

    for (uint32_t offset = SB_GFIRST; offset <= SB_PNEXT; offset += 4)
        if (offset != SB_IGFIRST && offset != SB_IPFIRST)
            st32(sb + offset, 0);

    st32(sb + SB_GCOUNT, 0);
    st32(sb + SB_PCOUNT, 0);
}

THISCALL(msvcp, streambuf_init, "?_Init@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAEXXZ")
{
    init_buffers(self);
    return 0;
}

static uint32_t streambuf_vtable(void);

THISCALL(msvcp, streambuf, "??0?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAE@XZ")
{
    st32(self, streambuf_vtable());
    st32(self + SB_PLOCALE, msvcp_new_locale());
    init_buffers(self);
    return self;
}

THISCALL(msvcp, streambuf_destroy, "??1?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAE@XZ")
{
    st32(self, streambuf_vtable());
    msvcp_delete_locale(ld32(self + SB_PLOCALE));
    return 0;
}

THISCALL(msvcp, streambuf_lock, "?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ") { return 0; }
THISCALL(msvcp, streambuf_unlock, "?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ") { return 0; }
THISCALL(msvcp, streambuf_sync, "?sync@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ") { return 0; }

THISCALL(msvcp, streambuf_imbue, "?imbue@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEXABVlocale@2@@Z", uint32_t locale)
{
    return 0;
}

THISCALL(msvcp, streambuf_setbuf, "?setbuf@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEPAV12@PAD_J@Z",
         uint32_t buffer, uint32_t low, uint32_t high)
{
    return self;
}

THISCALL(msvcp, streambuf_uflow, "?uflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ")
{
    if ((int32_t)call(c, self, SB_UNDERFLOW, 0, 0) == EOF_)
        return (uint32_t)EOF_;

    uint8_t ch = ld8(gnext(self));
    gbump(self, 1);
    return ch;
}

THISCALL(msvcp, streambuf_sputc, "?sputc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHD@Z", uint32_t ch)
{
    return (uint32_t)sputc(c, self, (uint8_t)ch);
}

THISCALL(msvcp, streambuf_sgetc, "?sgetc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHXZ") { return (uint32_t)sgetc(c, self); }
THISCALL(msvcp, streambuf_sbumpc, "?sbumpc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHXZ") { return (uint32_t)sbumpc(c, self); }
THISCALL(msvcp, streambuf_snextc, "?snextc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHXZ") { return (uint32_t)snextc(c, self); }

THISCALL(msvcp, streambuf_pninc, "?_Pninc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAEPADXZ")
{
    uint32_t at = pnext(self);
    pbump(self, 1);
    return at;
}

// a 64-bit streamsize takes two arg slots and comes back in edx:eax
static void return64(Cpu *c, int64_t value, int count)
{
    c->edx = (uint32_t)((uint64_t)value >> 32);
    stdcall_return(c, (uint32_t)value, count);
}

static int64_t arg64(const Cpu *c, int i) { return (int64_t)((uint64_t)arg(c, i + 1) << 32 | arg(c, i)); }

void w32_msvcp_streambuf_showmanyc(Cpu *c) LINK(msvcp, "?showmanyc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JXZ");
void w32_msvcp_streambuf_showmanyc(Cpu *c) { return64(c, 0, 0); }

void w32_msvcp_streambuf_xsgetn(Cpu *c) LINK(msvcp, "?xsgetn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPAD_J@Z");
void w32_msvcp_streambuf_xsgetn(Cpu *c)
{
    uint32_t self = c->ecx, to = arg(c, 0);
    int64_t wanted = arg64(c, 1), left = wanted;

    while (left > 0) {
        int64_t size = gavail(self);

        if (size > 0) {
            size = size < left ? size : left;
            memmove(text(to), text(gnext(self)), (size_t)size);
            to += (uint32_t)size;
            left -= size;
            gbump(self, (int32_t)size);
            continue;
        }

        int32_t meta = (int32_t)call(c, self, SB_UFLOW, 0, 0);

        if (meta == EOF_)
            break;

        st8(to++, (uint8_t)meta);
        left--;
    }

    return64(c, wanted - left, 3);
}

void w32_msvcp_streambuf_xsputn(Cpu *c) LINK(msvcp, "?xsputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPBD_J@Z");
void w32_msvcp_streambuf_xsputn(Cpu *c)
{
    uint32_t self = c->ecx, from = arg(c, 0);
    int64_t wanted = arg64(c, 1), left = wanted;

    while (left > 0) {
        int64_t size = pavail(self);

        if (size > 0) {
            size = size < left ? size : left;
            memmove(text(pnext(self)), text(from), (size_t)size);
            from += (uint32_t)size;
            left -= size;
            pbump(self, (int32_t)size);
            continue;
        }

        uint32_t args[] = {ld8(from)};

        if ((int32_t)call(c, self, SB_OVERFLOW, 1, args) == EOF_)
            break;

        from++;
        left--;
    }

    return64(c, wanted - left, 3);
}

void w32_msvcp_streambuf_sputn(Cpu *c) LINK(msvcp, "?sputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAE_JPBD_J@Z");
void w32_msvcp_streambuf_sputn(Cpu *c)
{
    uint32_t self = c->ecx, data = arg(c, 0);
    return64(c, sputn(c, self, data, arg64(c, 1)), 3);
}

// returned through a hidden first pointer
THISCALL(msvcp, streambuf_getloc, "?getloc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QBE?AVlocale@2@XZ", uint32_t result)
{
    uint32_t implementation = ld32(ld32(self + SB_PLOCALE));

    st32(result, implementation);
    st32(implementation + 4, ld32(implementation + 4) + 1);
    return result;
}

// virtuals basic_streambuf keeps for itself: the dtor and the ops that always fail
static void streambuf_delete(Cpu *c)
{
    uint32_t self = c->ecx, flags = arg(c, 0);

    msvcp_delete_locale(ld32(self + SB_PLOCALE));
    if (flags & 1)
        rt_free(self);

    stdcall_return(c, self, 1);
}

static void streambuf_fail(Cpu *c) { stdcall_return(c, (uint32_t)EOF_, 1); }
static void streambuf_underflow(Cpu *c) { stdcall_return(c, (uint32_t)EOF_, 0); }

// fpos(-1) through the caller's pointer
static void store_bad_position(uint32_t result)
{
    st64(result, (uint64_t)-1);
    st64(result + 8, 0);
    st64(result + 16, 0);
}

static void streambuf_seekoff(Cpu *c)
{
    store_bad_position(arg(c, 0));
    stdcall_return(c, arg(c, 0), 5);
}

static void streambuf_seekpos(Cpu *c)
{
    store_bad_position(arg(c, 0));
    stdcall_return(c, arg(c, 0), 8);
}

static uint32_t streambuf_vtable(void)
{
    if (!g_streambuf_vtable) {
        static Lifted *const functions[SB_SLOTS] = {
            streambuf_delete,
            w32_msvcp_streambuf_lock,
            w32_msvcp_streambuf_unlock,
            streambuf_fail,
            streambuf_fail,
            w32_msvcp_streambuf_showmanyc,
            streambuf_underflow,
            w32_msvcp_streambuf_uflow,
            w32_msvcp_streambuf_xsgetn,
            w32_msvcp_streambuf_xsputn,
            streambuf_seekoff,
            streambuf_seekpos,
            w32_msvcp_streambuf_setbuf,
            w32_msvcp_streambuf_sync,
            w32_msvcp_streambuf_imbue,
        };
        g_streambuf_vtable = msvcp_vtable(functions, SB_SLOTS);
    }
    return g_streambuf_vtable;
}

//

static bool good(uint32_t ios) { return ld32(ios + IOS_STATE) == GOODBIT; }

// clear throws what the exception mask asks for, or rethrows the one being handled
static void base_clear(Cpu *c, uint32_t ios, uint32_t state, bool reraise)
{
    state &= STATMASK;
    st32(ios + IOS_STATE, state);

    uint32_t filtered = state & ld32(ios + IOS_EXCEPT);

    if (!filtered)
        return;

    if (reraise)
        win32_rethrow(c);

    win32_throw(c, "std::ios_base::failure", filtered & BADBIT    ? "ios_base::badbit set"
                                            : filtered & FAILBIT ? "ios_base::failbit set"
                                                                 : "ios_base::eofbit set");
}

static void ios_clear(Cpu *c, uint32_t ios, uint32_t state, bool reraise)
{
    base_clear(c, ios, state | (ld32(ios + IOS_STREAMBUF) ? GOODBIT : BADBIT), reraise);
}

static void setstate(Cpu *c, uint32_t ios, uint32_t state)
{
    ios_clear(c, ios, ld32(ios + IOS_STATE) | state, false);
}

// ios_base::_Init, then the buffer, no tie, a space as fill
static void ios_init(Cpu *c, uint32_t ios, uint32_t sb)
{
    st32(ios + IOS_LOCALE, 0);
    st32(ios + IOS_STDSTR, 0);
    st32(ios + IOS_EXCEPT, GOODBIT);
    st32(ios + IOS_FLAGS, SKIPWS | DEC);
    st64(ios + IOS_PRECISION, 6);
    st64(ios + IOS_WIDTH, 0);
    st32(ios + IOS_ARRAY, 0);
    st32(ios + IOS_CALLS, 0);
    base_clear(c, ios, GOODBIT, false);
    st32(ios + IOS_LOCALE, msvcp_new_locale());

    st32(ios + IOS_STREAMBUF, sb);
    st32(ios + IOS_TIE, 0);
    st8(ios + IOS_FILL, ' ');

    if (!sb)
        setstate(c, ios, BADBIT);
}

// erase_event to each callback, then its lists and locale go
static void ios_destroy(Cpu *c, uint32_t ios)
{
    for (uint32_t node = ld32(ios + IOS_CALLS); node; node = ld32(node)) {
        const uint32_t args[] = {0, ios, ld32(node + 4)};
        win32_call(c, ld32(node + 8), 0, true, 3, args);
    }

    for (uint32_t list = IOS_ARRAY; list <= IOS_CALLS; list += 4)
        for (uint32_t node = ld32(ios + list), next; node; node = next) {
            next = ld32(node);
            rt_free(node);
        }

    st32(ios + IOS_ARRAY, 0);
    st32(ios + IOS_CALLS, 0);
    msvcp_delete_locale(ld32(ios + IOS_LOCALE));
    st32(ios + IOS_LOCALE, 0);
}

static uint32_t ios_vtable(void);

THISCALL(msvcp, ios, "??0?$basic_ios@DU?$char_traits@D@std@@@std@@IAE@XZ")
{
    memset(text(self), 0, IOS_SIZE);
    st32(self, ios_vtable());
    return self;
}

THISCALL(msvcp, ios_destroy, "??1?$basic_ios@DU?$char_traits@D@std@@@std@@UAE@XZ")
{
    st32(self, ios_vtable());

    if (!ld32(self + IOS_STDSTR))
        ios_destroy(c, self);

    return 0;
}

static void ios_delete(Cpu *c)
{
    uint32_t self = c->ecx, flags = arg(c, 0);

    if (!ld32(self + IOS_STDSTR))
        ios_destroy(c, self);

    if (flags & 1)
        rt_free(self);

    stdcall_return(c, self, 1);
}

static uint32_t ios_vtable(void)
{
    if (!g_ios_vtable) {
        static Lifted *const functions[] = {ios_delete};
        g_ios_vtable = msvcp_vtable(functions, 1);
    }
    return g_ios_vtable;
}

THISCALL(msvcp, ios_setstate, "?setstate@?$basic_ios@DU?$char_traits@D@std@@@std@@QAEXH_N@Z", uint32_t state,
         uint32_t reraise)
{
    ios_clear(c, self, ld32(self + IOS_STATE) | state, reraise & 0xff);
    return 0;
}

THISCALL(msvcp, ios_widen, "?widen@?$basic_ios@DU?$char_traits@D@std@@@std@@QBEDD@Z", uint32_t ch) { return ch & 0xff; }

THISCALL(msvcp, ios_exceptions, "?exceptions@ios_base@std@@QAEXH@Z", uint32_t mask)
{
    st32(self + IOS_EXCEPT, mask & STATMASK);
    base_clear(c, self, ld32(self + IOS_STATE), false);
    return 0;
}

//

// deleting dtor entered through the virtual base: the object starts where its layout puts that base
static void stream_delete(Cpu *c, uint32_t base_offset)
{
    uint32_t ios = c->ecx, flags = arg(c, 0);

    if (!ld32(ios + IOS_STDSTR))
        ios_destroy(c, ios);

    if (flags & 1)
        rt_free(ios - base_offset);

    stdcall_return(c, ios - base_offset, 1);
}

// ostream: vbptr, vtordisp, basic_ios. iostream: istream (vbptr and count), ostream's vbptr,
// vtordisp, basic_ios
enum { OSTREAM_BASE = 8, IOSTREAM_BASE = 0x20, IOSTREAM_OSTREAM = 0x10 };

static void ostream_delete(Cpu *c) { stream_delete(c, OSTREAM_BASE); }
static void iostream_delete(Cpu *c) { stream_delete(c, IOSTREAM_BASE); }

static uint32_t vbtable(uint32_t *table, uint32_t offset)
{
    if (!*table) {
        *table = rt_calloc(2, 4);
        st32(*table + 4, offset);
    }
    return *table;
}

static uint32_t stream_vtable(uint32_t *table, Lifted *destroy)
{
    if (!*table) {
        Lifted *const functions[] = {destroy};
        *table = msvcp_vtable(functions, 1);
    }
    return *table;
}

// a class with a virtual base takes a last arg saying whether to build it (the most derived one
// does)
THISCALL(msvcp, ostream, "??0?$basic_ostream@DU?$char_traits@D@std@@@std@@QAE@PAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z",
         uint32_t sb, uint32_t standard, uint32_t most_derived)
{
    if (most_derived) {
        st32(self, vbtable(&g_ostream_vbtable, OSTREAM_BASE));
        msvcp_ios(c, self + OSTREAM_BASE);
    }

    uint32_t ios = ios_of(self);
    st32(ios, stream_vtable(&g_ostream_vtable, ostream_delete));
    st32(ios - 4, 0);
    ios_init(c, ios, sb);
    return self;
}

THISCALL(msvcp, iostream, "??0?$basic_iostream@DU?$char_traits@D@std@@@std@@QAE@PAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z",
         uint32_t sb, uint32_t most_derived)
{
    if (most_derived) {
        st32(self, vbtable(&g_istream_vbtable, IOSTREAM_BASE));
        st32(self + IOSTREAM_OSTREAM, vbtable(&g_iostream_ostream_vbtable, IOSTREAM_BASE - IOSTREAM_OSTREAM));
        msvcp_ios(c, self + IOSTREAM_BASE);
    }

    uint32_t ios = ios_of(self);
    st64(self + ISTREAM_COUNT, 0);
    ios_init(c, ios, sb);
    st32(ios, stream_vtable(&g_iostream_vtable, iostream_delete));
    st32(ios - 4, 0);
    return self;
}

// stream dtors only restore vtables; the most derived class destroys basic_ios
THISCALL(msvcp, ostream_destroy, "??1?$basic_ostream@DU?$char_traits@D@std@@@std@@UAE@XZ") { return 0; }
THISCALL(msvcp, iostream_destroy, "??1?$basic_iostream@DU?$char_traits@D@std@@@std@@UAE@XZ") { return 0; }

//

static void ostream_flush(Cpu *c, uint32_t stream);

// sentry locks the buffer and flushes the tie; at the end _Osfx unless an exception is in flight
static bool sentry(Cpu *c, uint32_t stream, uint32_t ios)
{
    uint32_t sb = ld32(ios + IOS_STREAMBUF), tie = ld32(ios + IOS_TIE);

    if (sb)
        call(c, sb, SB_LOCK, 0, 0);

    if (!good(ios))
        return false;

    if (!tie || tie == stream)
        return true;

    ostream_flush(c, tie);
    return good(ios);
}

static void osfx(Cpu *c, uint32_t ios)
{
    if (good(ios) && ld32(ios + IOS_FLAGS) & UNITBUF && pubsync(c, ld32(ios + IOS_STREAMBUF)) == -1)
        setstate(c, ios, BADBIT);
}

static void sentry_end(Cpu *c, uint32_t ios)
{
    osfx(c, ios);

    uint32_t sb = ld32(ios + IOS_STREAMBUF);
    if (sb)
        call(c, sb, SB_UNLOCK, 0, 0);
}

static void ostream_flush(Cpu *c, uint32_t stream)
{
    uint32_t ios = ios_of(stream), sb = ld32(ios + IOS_STREAMBUF);

    if (!sb)
        return;

    if (sentry(c, stream, ios))
        setstate(c, ios, pubsync(c, sb) == -1 ? BADBIT : GOODBIT);

    sentry_end(c, ios);
}

THISCALL(msvcp, ostream_flush, "?flush@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV12@XZ")
{
    ostream_flush(c, self);
    return self;
}

THISCALL(msvcp, ostream_osfx, "?_Osfx@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEXXZ")
{
    osfx(c, ios_of(self));
    return 0;
}

THISCALL(msvcp, ostream_put, "?put@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV12@D@Z", uint32_t ch)
{
    uint32_t ios = ios_of(self);
    bool ok = sentry(c, self, ios);

    setstate(c, ios, !ok || sputc(c, ld32(ios + IOS_STREAMBUF), (uint8_t)ch) == EOF_ ? BADBIT : GOODBIT);
    sentry_end(c, ios);
    return self;
}

void w32_msvcp_ostream_write(Cpu *c) LINK(msvcp, "?write@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV12@PBD_J@Z");
void w32_msvcp_ostream_write(Cpu *c)
{
    uint32_t self = c->ecx, ios = ios_of(self), data = arg(c, 0);
    int64_t count = arg64(c, 1);
    bool ok = sentry(c, self, ios);

    setstate(c, ios, !ok || (count > 0 && sputn(c, ld32(ios + IOS_STREAMBUF), data, count) != count) ? BADBIT : GOODBIT);
    sentry_end(c, ios);
    stdcall_return(c, self, 3);
}

THISCALL(msvcp, ostream_manipulator, "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@P6AAAV01@AAV01@@Z@Z",
         uint32_t manipulator)
{
    return win32_call(c, manipulator, 0, true, 1, &self);
}

THISCALL(msvcp, ostream_ios_manipulator,
         "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@P6AAAVios_base@1@AAV21@@Z@Z", uint32_t manipulator)
{
    uint32_t ios = ios_of(self);
    win32_call(c, manipulator, 0, true, 1, &ios);
    return self;
}

// "C" num_put: printf digits for the base, fill where adjustfield says, width used up
void w32_msvcp_ostream_unsigned(Cpu *c) LINK(msvcp, "??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@_K@Z");
void w32_msvcp_ostream_unsigned(Cpu *c)
{
    uint32_t self = c->ecx, ios = ios_of(self);
    uint64_t value = (uint64_t)arg64(c, 0);
    uint32_t state = GOODBIT;

    if (sentry(c, self, ios)) {
        uint32_t flags = ld32(ios + IOS_FLAGS), base = flags & BASEFIELD, adjust = flags & ADJUSTFIELD;
        char format[16], digits[32];

        snprintf(format, sizeof format, "%%%s%sll%c", flags & SHOWPOS ? "+" : "", flags & SHOWBASE ? "#" : "",
                 base == OCT ? 'o' : base == HEX ? (flags & UPPERCASE ? 'X' : 'x') : 'u');
        int length = snprintf(digits, sizeof digits, format, value);

        int64_t width = (int64_t)ld64(ios + IOS_WIDTH);
        int64_t pad = width <= length ? 0 : width - length;
        int prefix = digits[0] == '+' ? 1 : digits[0] == '0' && (digits[1] | 32) == 'x' ? 2 : 0;
        uint32_t sb = ld32(ios + IOS_STREAMBUF);
        uint8_t fill = ld8(ios + IOS_FILL);
        bool failed = false;
        int at = 0;

        if (adjust == INTERNAL)
            for (; at < prefix; at++)
                failed |= sputc(c, sb, (uint8_t)digits[at]) == EOF_;

        if (adjust != LEFT)
            for (; pad > 0; pad--)
                failed |= sputc(c, sb, fill) == EOF_;

        for (; at < length; at++)
            failed |= sputc(c, sb, (uint8_t)digits[at]) == EOF_;

        st64(ios + IOS_WIDTH, 0);

        for (; pad > 0; pad--)
            failed |= sputc(c, sb, fill) == EOF_;

        state = failed ? BADBIT : GOODBIT;
    }

    setstate(c, ios, state);
    sentry_end(c, ios);
    stdcall_return(c, self, 2);
}

//

static bool space(int32_t ch) { return ch == ' ' || (uint32_t)(ch - '\t') < 5; }

// _Ipfx: the stream has to be good; flush the tie and skip whitespace unless noskip
static bool ipfx(Cpu *c, uint32_t ios, bool noskip)
{
    if (!good(ios)) {
        setstate(c, ios, FAILBIT);
        return false;
    }

    uint32_t tie = ld32(ios + IOS_TIE), sb = ld32(ios + IOS_STREAMBUF);

    if (tie)
        ostream_flush(c, tie);

    if (!noskip && ld32(ios + IOS_FLAGS) & SKIPWS) {
        int32_t meta = sgetc(c, sb);

        while (meta != EOF_ && space(meta))
            meta = snextc(c, sb);

        if (meta == EOF_)
            setstate(c, ios, EOFBIT | FAILBIT);
    }

    return good(ios);
}

THISCALL(msvcp, istream_ipfx, "?_Ipfx@?$basic_istream@DU?$char_traits@D@std@@@std@@QAE_N_N@Z", uint32_t noskip)
{
    return ipfx(c, ios_of(self), noskip & 0xff);
}

static int digit(int32_t ch) { return (uint32_t)(ch - '0') < 10 ? ch - '0' : (uint32_t)((ch | 32) - 'a') < 6 ? (ch | 32) - 'a' + 10 : 99; }

// "C" num_get: sign, base from flags or a 0/0x prefix, digits; nothing read or overflow fails
THISCALL(msvcp, istream_unsigned, "??5?$basic_istream@DU?$char_traits@D@std@@@std@@QAEAAV01@AA_K@Z", uint32_t value)
{
    uint32_t ios = ios_of(self), sb = ld32(ios + IOS_STREAMBUF), state = GOODBIT;

    if (sb)
        call(c, sb, SB_LOCK, 0, 0);

    if (ipfx(c, ios, false)) {
        uint32_t basefield = ld32(ios + IOS_FLAGS) & BASEFIELD;
        int base = basefield == OCT ? 8 : basefield == HEX ? 16 : basefield == DEC ? 10 : 0;
        int32_t meta = sgetc(c, sb);
        bool negative = false, any = false, overflow = false;
        uint64_t magnitude = 0;

        if (meta == '+' || meta == '-') {
            negative = meta == '-';
            meta = snextc(c, sb);
        }

        if (meta == '0') {
            any = true;
            meta = snextc(c, sb);

            if ((meta == 'x' || meta == 'X') && (base == 0 || base == 16)) {
                base = 16;
                any = false;
                meta = snextc(c, sb);
            } else if (base == 0) {
                base = 8;
            }
        }

        base = base ? base : 10;

        for (int d; meta != EOF_ && (d = digit(meta)) < base; meta = snextc(c, sb), any = true) {
            overflow |= magnitude > (UINT64_MAX - (uint64_t)d) / (uint64_t)base;
            magnitude = magnitude * (uint64_t)base + (uint64_t)d;
        }

        if (!any || overflow) {
            st64(value, overflow ? UINT64_MAX : 0);
            state = FAILBIT;
        } else {
            st64(value, negative ? 0 - magnitude : magnitude);
        }

        if (meta == EOF_)
            state |= EOFBIT;
    }

    setstate(c, ios, state);

    if (sb)
        call(c, sb, SB_UNLOCK, 0, 0);

    return self;
}

//

CXX_CDECL(msvcp, fiopen, "?_Fiopen@std@@YAPAU_iobuf@@PBDHH@Z", uint32_t name, uint32_t mode, uint32_t protection)
{
    enum { IN = 1, OUT = 2, ATE = 4, APP = 8, TRUNC = 0x10, BINARY = 0x20, NOCREATE = 0x40, NOREPLACE = 0x80 };
    static const struct { uint32_t mode; const char *text; } modes[] = {
        {IN, "r"},
        {OUT, "w"},
        {OUT | TRUNC, "w"},
        {OUT | APP, "a"},
        {IN | BINARY, "rb"},
        {OUT | BINARY, "wb"},
        {OUT | TRUNC | BINARY, "wb"},
        {OUT | APP | BINARY, "ab"},
        {IN | OUT, "r+"},
        {IN | OUT | TRUNC, "w+"},
        {IN | OUT | APP, "a+"},
        {IN | OUT | BINARY, "r+b"},
        {IN | OUT | TRUNC | BINARY, "w+b"},
        {IN | OUT | APP | BINARY, "a+b"},
        {OUT | NOREPLACE, "wx"},
        {OUT | TRUNC | NOREPLACE, "wx"},
        {OUT | IN | TRUNC | NOREPLACE, "w+x"},
        {OUT | BINARY | NOREPLACE, "wbx"},
        {OUT | BINARY | TRUNC | NOREPLACE, "wbx"},
        {OUT | IN | TRUNC | BINARY | NOREPLACE, "w+bx"},
    };

    bool at_end = mode & ATE;
    mode |= mode & NOCREATE ? IN : 0;
    mode |= mode & APP ? OUT : 0;
    mode &= ~(uint32_t)(ATE | NOCREATE);

    for (size_t i = 0; i < sizeof modes / sizeof *modes; i++) {
        if (modes[i].mode != mode)
            continue;

        uint32_t file = ucrt_open(c, text(name), modes[i].text);

        if (file && at_end && ucrt_seek(file, 0, SEEK_END)) {
            ucrt_close(file);
            return 0;
        }
        return file;
    }

    return 0;
}

// is a thrown exception still on its way to a catch
CXX_CDECL(msvcp, uncaught_exception, "?uncaught_exception@std@@YA_NXZ") { return ld32(c->fs + TEB_UNCAUGHT) != 0; }

CXX_CDECL(msvcp, xbad_alloc, "?_Xbad_alloc@std@@YAXXZ") { win32_throw(c, "std::bad_alloc", "bad allocation"); }

CXX_CDECL(msvcp, xinvalid_argument, "?_Xinvalid_argument@std@@YAXPBD@Z", uint32_t message)
{
    win32_throw(c, "std::invalid_argument", text(message));
}

CXX_CDECL(msvcp, xlength_error, "?_Xlength_error@std@@YAXPBD@Z", uint32_t message)
{
    win32_throw(c, "std::length_error", text(message));
}

CXX_CDECL(msvcp, xout_of_range, "?_Xout_of_range@std@@YAXPBD@Z", uint32_t message)
{
    win32_throw(c, "std::out_of_range", text(message));
}
