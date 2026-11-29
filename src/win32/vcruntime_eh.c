#include <stdio.h>
#include <string.h>

#include "exception.h"
#include "win32.h"

// msvc x86 c++ eh: a throw raises with the object and its ThrowInfo; each frame's handler looks
// through its FuncInfo for a try block whose catch takes the type, unwinds the frames above and its
// own down to the try, runs the catch funclet with the frame's ebp, then resumes in the frame's
// landing
enum {
    EH_MAGIC = 0x19930520,
    EHS_FLAG = 1,
    HT_CONST = 1,
    HT_VOLATILE = 2,
    HT_UNALIGNED = 4,
    HT_REFERENCE = 8,
    HT_STD_DOT_DOT = 0x40,
    CT_SIMPLE = 1,
    CT_BY_REFERENCE_ONLY = 2,
    CT_VIRTUAL_BASE = 4,
    TI_CONST = 1,
    TI_VOLATILE = 2,
    TI_UNALIGNED = 4,
};

// FuncInfo: magic, maxState, unwind map, try blocks, ip map, es types, eh flags (0x19930522 on).
// the registration sits at ebp-12 (next, handler, state), esp is saved at ebp-16
static uint32_t magic(uint32_t info) { return ld32(info) & 0x1fffffff; }
static int32_t state_of(uint32_t frame) { return (int32_t)ld32(frame + 8); }
static uint32_t ebp_of(uint32_t frame) { return frame + 12; }

// a throw's record: magic, object, ThrowInfo
static bool thrown_record(uint32_t record)
{
    return ld32(record) == CXX_EXCEPTION && ld32(record + 16) == 3 && ld32(record + 20) >= EH_MAGIC &&
           ld32(record + 20) <= EH_MAGIC + 2;
}

static uint32_t object_of(uint32_t record) { return record && thrown_record(record) ? ld32(record + 24) : 0; }

// catches running on this thread, innermost first, for rethrow and current_exception. a catch ends
// when its funclet returns or an exception leaves it; the object lives while a catch holds it or
// it's rethrown
typedef struct Catch {
    struct Catch *outer;
    uint32_t frame, record;
} Catch;

static _Thread_local Catch *t_catches;

static void track(Cpu *c)
{
    uint32_t record = t_catches ? t_catches->record : 0;

    st32(c->fs + TEB_EXCEPTION, record);
    st32(c->fs + TEB_EXCEPTION_CONTEXT, record ? win32_exception_context(record) : 0);
}

static void destroy(Cpu *c, uint32_t record, uint32_t raised)
{
    uint32_t object = object_of(record), destructor = object ? ld32(ld32(record + 28) + 4) : 0;

    if (!destructor || object == object_of(raised))
        return;

    for (const Catch *held = t_catches; held; held = held->outer)
        if (object_of(held->record) == object)
            return;

    win32_call(c, destructor, object, false, 0, 0);
}

static void leave_catches(Cpu *c, uint32_t frame, uint32_t raised)
{
    while (t_catches && t_catches->frame <= frame) {
        Catch *left = t_catches;
        t_catches = left->outer;
        destroy(c, left->record, raised);
    }

    track(c);
}

// unwind map entries (toState, action) from the frame's state down
static void unwind_to(Cpu *c, uint32_t frame, uint32_t info, int32_t target)
{
    int32_t state = state_of(frame), states = (int32_t)ld32(info + 4);
    uint32_t map = ld32(info + 8);

    while (state != target) {
        if (state < 0 || state >= states)
            rt_fatal("unwinding the frame of registration 0x%08x from state %d", frame, state);

        int32_t next = (int32_t)ld32(map + 8 * (uint32_t)state);
        uint32_t action = ld32(map + 8 * (uint32_t)state + 4);

        st32(frame + 8, (uint32_t)next);
        if (action)
            win32_funclet(c, action, ebp_of(frame));

        state = next;
    }

    st32(frame + 8, (uint32_t)target);
}

// pointer to member: mdisp, then pdisp and vdisp for a virtual base
static uint32_t adjust(uint32_t object, uint32_t displacement)
{
    int32_t mdisp = (int32_t)ld32(displacement), pdisp = (int32_t)ld32(displacement + 4);
    uint32_t adjusted = object + (uint32_t)mdisp;

    if (pdisp >= 0)
        adjusted += ld32(ld32(object + (uint32_t)pdisp) + ld32(displacement + 8)) + (uint32_t)pdisp;

    return adjusted;
}

// HandlerType: adjectives, type, catch object offset, funclet. CatchableType: properties, type,
// this displacement, size, copy ctor. ThrowInfo: attributes, dtor, forward compat, catchable types
static bool ellipsis(uint32_t handler)
{
    uint32_t type = ld32(handler + 4);
    return !type || !*text(type + 8);
}

static bool matches(uint32_t handler, uint32_t catchable, uint32_t thrown)
{
    if (ellipsis(handler))
        return true;

    uint32_t adjectives = ld32(handler), type = ld32(handler + 4), caught = ld32(catchable + 4);
    uint32_t attributes = ld32(thrown);

    if (type != caught && strcmp(text(type + 8), text(caught + 8)))
        return false;

    return !(ld32(catchable) & CT_BY_REFERENCE_ONLY && !(adjectives & HT_REFERENCE)) &&
           !(attributes & TI_CONST && !(adjectives & HT_CONST)) &&
           !(attributes & TI_VOLATILE && !(adjectives & HT_VOLATILE)) &&
           !(attributes & TI_UNALIGNED && !(adjectives & HT_UNALIGNED));
}

static void build_catch_object(Cpu *c, uint32_t frame, uint32_t handler, uint32_t catchable, uint32_t object)
{
    uint32_t adjectives = ld32(handler), place = ld32(handler + 8);

    if (ellipsis(handler) || !place)
        return;

    uint32_t buffer = ebp_of(frame) + place, properties = ld32(catchable), size = ld32(catchable + 20);
    uint32_t copy = ld32(catchable + 24), source = adjust(object, catchable + 8);

    if (adjectives & HT_REFERENCE)
        st32(buffer, source);
    else if (properties & CT_SIMPLE) {
        memmove(text(buffer), text(object), size);
        if (size == 4 && ld32(buffer))
            st32(buffer, adjust(ld32(buffer), catchable + 8));
    } else if (!copy)
        memmove(text(buffer), text(source), size);
    else {
        const uint32_t args[] = {source, 1};
        win32_call(c, copy, buffer, false, properties & CT_VIRTUAL_BASE ? 2 : 1, args);
    }
}

// the game has no try inside a catch, so a catch found here ends the ones running in this frame and
// the funclet returns to the frame's landing
static _Noreturn void catch_it(Cpu *c, uint32_t record, uint32_t frame, uint32_t info, uint32_t entry, uint32_t handler,
                               uint32_t catchable)
{
    if (catchable)
        build_catch_object(c, frame, handler, catchable, ld32(record + 24));

    win32_unwind(c, frame, record);
    leave_catches(c, frame, record);
    unwind_to(c, frame, info, (int32_t)ld32(entry));
    st32(frame + 8, ld32(entry + 4) + 1);

    Catch running = {.outer = t_catches, .frame = frame, .record = record};
    t_catches = &running;
    track(c);

    if (thrown_record(record) && ld32(c->fs + TEB_UNCAUGHT))
        st32(c->fs + TEB_UNCAUGHT, ld32(c->fs + TEB_UNCAUGHT) - 1);

    uint32_t continuation = win32_funclet(c, ld32(handler + 12), ebp_of(frame));

    t_catches = running.outer;
    track(c);
    destroy(c, record, 0);

    c->esp = ld32(frame - 4);
    c->ebp = ebp_of(frame);
    rt_continue(c, frame, continuation);
}

static uint32_t frame_handler(Cpu *c, uint32_t record, uint32_t frame, uint32_t info)
{
    if (ld32(record + 4) & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        leave_catches(c, frame, record);
        if (ld32(info + 4) && state_of(frame) != -1)
            unwind_to(c, frame, info, -1);
        return ExceptionContinueSearch;
    }

    bool cxx = thrown_record(record);

    if (!cxx && magic(info) >= 0x19930522 && ld32(info + 32) & EHS_FLAG)
        return ExceptionContinueSearch;

    uint32_t thrown = cxx ? ld32(record + 28) : 0, types = thrown ? ld32(thrown + 12) : 0;
    uint32_t tries = ld32(info + 12), map = ld32(info + 16);
    int32_t state = state_of(frame);

    for (uint32_t t = 0; t < tries; t++) {
        uint32_t entry = map + 20 * t;

        if (state < (int32_t)ld32(entry) || state > (int32_t)ld32(entry + 4))
            continue;

        for (uint32_t h = 0; h < ld32(entry + 12); h++) {
            uint32_t handler = ld32(entry + 16) + 16 * h;

            if (!cxx && ellipsis(handler) && !(ld32(handler) & HT_STD_DOT_DOT))
                catch_it(c, record, frame, info, entry, handler, 0);

            for (uint32_t k = 0; cxx && k < ld32(types); k++) {
                uint32_t catchable = ld32(types + 4 + 4 * k);
                if (matches(handler, catchable, thrown))
                    catch_it(c, record, frame, info, entry, handler, catchable);
            }
        }
    }

    return ExceptionContinueSearch;
}

// FuncInfo comes in eax from the frame's handler stub
void w32_vcruntime___CxxFrameHandler3(Cpu *c)
{
    uint32_t disposition = frame_handler(c, arg(c, 0), arg(c, 1), c->eax);
    cdecl_return(c, disposition);
}

static _Noreturn void throw_object(Cpu *c, uint32_t object, uint32_t thrown)
{
    st32(c->fs + TEB_UNCAUGHT, ld32(c->fs + TEB_UNCAUGHT) + 1);

    const uint32_t information[] = {EH_MAGIC, object, thrown};
    win32_raise(c, win32_exception(c, CXX_EXCEPTION, EXCEPTION_NONCONTINUABLE, 3, information));
    rt_fatal("a C++ exception was continued");
}

_Noreturn void win32_rethrow(Cpu *c)
{
    if (!t_catches || !thrown_record(t_catches->record))
        rt_fatal("throw; with no exception being handled, from 0x%08x", ld32(c->esp));

    throw_object(c, ld32(t_catches->record + 24), ld32(t_catches->record + 28));
}

// with neither argument it rethrows what's being handled
void w32_vcruntime__CxxThrowException(Cpu *c)
{
    uint32_t object = arg(c, 0), thrown = arg(c, 1);

    if (!object && !thrown)
        win32_rethrow(c);

    throw_object(c, object, thrown);
}

void w32_vcruntime___current_exception(Cpu *c) { cdecl_return(c, c->fs + TEB_EXCEPTION); }
void w32_vcruntime___current_exception_context(Cpu *c) { cdecl_return(c, c->fs + TEB_EXCEPTION_CONTEXT); }

// __std_exception_data: message, whether we own it
static void copy_data(uint32_t from, uint32_t to)
{
    uint32_t what = ld32(from);

    st32(to, what && ld8(from + 4) ? rt_strdup(text(what)) : what);
    st8(to + 4, what && ld8(from + 4));
}

static void destroy_data(uint32_t data)
{
    if (ld8(data + 4))
        rt_free(ld32(data));

    st32(data, 0);
    st8(data + 4, 0);
}

CDECL(vcruntime, __std_exception_copy, uint32_t from, uint32_t to)
{
    copy_data(from, to);
    return 0;
}

CDECL(vcruntime, __std_exception_destroy, uint32_t data)
{
    destroy_data(data);
    return 0;
}

// __SEH_prolog4 frames: saved esp and exception pointers, then next, handler, cookie-encoded scope
// table, try level; ebp is 16 past it. a scope: enclosing level, filter (none for __finally),
// handler
enum { TOPMOST_TRY_LEVEL = 0xfffffffe };

static uint32_t scope_of(uint32_t frame, uint32_t level, uint32_t cookie)
{
    return (ld32(frame + 8) ^ cookie) + 16 + 12 * level;
}

static void finally_to(Cpu *c, uint32_t frame, uint32_t cookie, uint32_t target)
{
    for (uint32_t level = ld32(frame + 12); level != target && level != TOPMOST_TRY_LEVEL;) {
        uint32_t scope = scope_of(frame, level, cookie);

        level = ld32(scope);
        st32(frame + 12, level);
        if (!ld32(scope + 4))
            win32_funclet(c, ld32(scope + 8), frame + 16);
    }
}

CDECL(vcruntime, _except_handler4_common, uint32_t cookies, uint32_t check, uint32_t record, uint32_t frame,
      uint32_t context, uint32_t dispatcher)
{
    uint32_t cookie = ld32(cookies), esp = c->esp;

    if (ld32(record + 4) & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        finally_to(c, frame, cookie, TOPMOST_TRY_LEVEL);
        return ExceptionContinueSearch;
    }

    c->esp -= 16;
    uint32_t pointers = c->esp;
    st32(pointers, record);
    st32(pointers + 4, context);
    st32(frame - 4, pointers);

    for (uint32_t level = ld32(frame + 12); level != TOPMOST_TRY_LEVEL;) {
        uint32_t scope = scope_of(frame, level, cookie), filter = ld32(scope + 4);

        if (filter) {
            int32_t verdict = (int32_t)win32_funclet(c, filter, frame + 16);

            if (verdict == EXCEPTION_CONTINUE_EXECUTION) {
                c->esp = esp;
                return ExceptionContinueExecution;
            }

            if (verdict == EXCEPTION_EXECUTE_HANDLER) {
                win32_unwind(c, frame, record);
                finally_to(c, frame, cookie, level);
                st32(frame + 12, ld32(scope));
                c->esp = ld32(frame - 8);
                c->ebp = frame + 16;
                rt_continue(c, frame, ld32(scope + 8));
            }
        }

        level = ld32(scope);
    }

    c->esp = esp;
    return ExceptionContinueSearch;
}

// longjmp unlinks registrations made since the setjmp, then unwinds the setjmp's frame to its try
// level through the buffer's unwind function (__CxxLongjmpUnwind for c++ frames, FuncInfo in the
// first word)
STDCALL(vcruntime, __CxxLongjmpUnwind, uint32_t buffer)
{
    unwind_to(c, ld32(buffer + 24), ld32(buffer + 40), (int32_t)ld32(buffer + 28));
    return 0;
}

void w32_vcruntime_longjmp(Cpu *c)
{
    uint32_t buffer = arg(c, 0), value = arg(c, 1), registration = ld32(buffer + 24);

    if (ld32(c->fs) != registration) {
        const uint32_t information[] = {buffer};
        uint32_t esp = c->esp;

        win32_unwind(c, registration, win32_exception(c, STATUS_LONGJUMP, 0, 1, information));
        if (registration != 0xffffffffu && ld32(buffer + 32) == 0x56433230 && ld32(buffer + 36))
            win32_call(c, ld32(buffer + 36), 0, false, 1, &buffer);
        c->esp = esp;
    }

    rt_longjmp(c, buffer, value);
}

// the thrown type, plus what() for a std::exception
void win32_cxx_describe(Cpu *c, uint32_t record, char *out, size_t size)
{
    uint32_t object = ld32(record + 24), types = ld32(ld32(record + 28) + 12), message = 0;

    for (uint32_t k = 0; k < ld32(types) && !message; k++) {
        uint32_t catchable = ld32(types + 4 + 4 * k);

        if (!strcmp(text(ld32(catchable + 4) + 8), ".?AVexception@std@@")) {
            uint32_t base = adjust(object, catchable + 8);
            message = win32_call(c, ld32(ld32(base) + 4), base, false, 0, 0);
        }
    }

    const char *type = win32_type_name(ld32(ld32(types + 4) + 4));

    if (message)
        snprintf(out, size, "C++ exception %s (%s), thrown from 0x%08x", type, text(message), ld32(record + 12));
    else
        snprintf(out, size, "C++ exception %s, thrown from 0x%08x", type, ld32(record + 12));
}

// the std exceptions the runtime throws, as msvc lays them out: vfptr, then __std_exception_data.
// their ThrowInfo lists the type and its bases, so the game's catches find them by name
static const struct {
    const char *type, *decorated, *base;
} STD_TYPES[] = {
    {"std::exception", ".?AVexception@std@@", 0},
    {"std::logic_error", ".?AVlogic_error@std@@", "std::exception"},
    {"std::invalid_argument", ".?AVinvalid_argument@std@@", "std::logic_error"},
    {"std::length_error", ".?AVlength_error@std@@", "std::logic_error"},
    {"std::out_of_range", ".?AVout_of_range@std@@", "std::logic_error"},
    {"std::runtime_error", ".?AVruntime_error@std@@", "std::exception"},
    {"std::_System_error", ".?AV_System_error@std@@", "std::runtime_error"},
    {"std::system_error", ".?AVsystem_error@std@@", "std::_System_error"},
    {"std::ios_base::failure", ".?AVfailure@ios_base@std@@", "std::system_error"},
    {"std::bad_alloc", ".?AVbad_alloc@std@@", "std::exception"},
    {"std::bad_cast", ".?AVbad_cast@std@@", "std::exception"},
};

enum { STD_TYPE_COUNT = sizeof STD_TYPES / sizeof *STD_TYPES, STD_OBJECT_SIZE = 12 };

static size_t std_type(const char *type)
{
    for (size_t i = 0; i < STD_TYPE_COUNT; i++)
        if (!strcmp(STD_TYPES[i].type, type))
            return i;

    rt_fatal("%s is not a std exception the runtime knows", type);
}

static void exception_copy(Cpu *c)
{
    uint32_t self = c->ecx, from = arg(c, 0);

    st32(self, ld32(from));
    copy_data(from + 4, self + 4);
    stdcall_return(c, self, 1);
}

static void exception_unwind(Cpu *c)
{
    destroy_data(c->ecx + 4);
    rt_free(c->ecx);
    stdcall_return(c, 0, 0);
}

static void exception_delete(Cpu *c)
{
    destroy_data(c->ecx + 4);
    if (arg(c, 0) & 1)
        rt_free(c->ecx);
    stdcall_return(c, c->ecx, 1);
}

static void exception_what(Cpu *c) { stdcall_return(c, ld32(c->ecx + 4), 0); }

// vtable after a null locator: deleting dtor, what
static uint32_t std_vtable(void)
{
    static uint32_t vtable;

    if (!vtable) {
        vtable = rt_calloc(3, 4) + 4;
        st32(vtable, rt_token(exception_delete));
        st32(vtable + 4, rt_token(exception_what));
    }

    return vtable;
}

// TypeDescriptor: type_info vtable, spare, name. CatchableType: properties, type, this
// displacement, size, copy ctor
static uint32_t catchable(size_t type)
{
    static uint32_t types[STD_TYPE_COUNT];

    if (!types[type]) {
        const char *name = STD_TYPES[type].decorated;
        uint32_t descriptor = rt_calloc(1, 8 + (uint32_t)strlen(name) + 1);

        memcpy(text(descriptor + 8), name, strlen(name) + 1);
        types[type] = rt_calloc(1, 28);
        st32(types[type] + 4, descriptor);
        st32(types[type] + 12, 0xffffffff);
        st32(types[type] + 20, STD_OBJECT_SIZE);
        st32(types[type] + 24, rt_token(exception_copy));
    }

    return types[type];
}

static uint32_t throw_info(size_t type)
{
    static uint32_t infos[STD_TYPE_COUNT];

    if (!infos[type]) {
        uint32_t chain[STD_TYPE_COUNT], count = 0;

        for (size_t at = type;; at = std_type(STD_TYPES[at].base)) {
            chain[count++] = catchable(at);
            if (!STD_TYPES[at].base)
                break;
        }

        uint32_t array = rt_calloc(count + 1, 4);
        st32(array, count);
        for (uint32_t i = 0; i < count; i++)
            st32(array + 4 + 4 * i, chain[i]);

        infos[type] = rt_calloc(1, 16);
        st32(infos[type] + 4, rt_token(exception_unwind));
        st32(infos[type] + 12, array);
    }

    return infos[type];
}

_Noreturn void win32_throw(Cpu *c, const char *type, const char *message)
{
    uint32_t object = rt_calloc(1, STD_OBJECT_SIZE);

    st32(object, std_vtable());
    st32(object + 4, rt_strdup(message));
    st8(object + 8, 1);
    throw_object(c, object, throw_info(std_type(type)));
}
