#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include "frames.h"
#include "gl.h"
#include "threads.h"
#include "user32.h"
#include "win32.h"

// the game's glfw 3.4 keeps its own windows and monitors and hands os work to a platform table. we
// fill that table with the host glfw for macos (main thread) and report back through the guest's
// own input functions

// _GLFWwindow and configs as clang lays them out for the game's msvc build; the wgl context state
// puts the callbacks at 624
enum {
    WINDOW_SHOULD_CLOSE = 28,
    WINDOW_VIDEO_MODE = 40,
    WINDOW_MONITOR = 64,
    WINDOW_HWND = 692,
    CONTEXT_CLIENT = 500,
    CONTEXT_GET_STRINGI = 544,
    CONTEXT_GET_INTEGERV = 548,
    CONTEXT_GET_STRING = 552,
    CONTEXT_MAKE_CURRENT = 556,
    CONTEXT_SWAP_BUFFERS = 560,
    CONTEXT_SWAP_INTERVAL = 564,
    CONTEXT_EXTENSION_SUPPORTED = 568,
    CONTEXT_GET_PROC_ADDRESS = 572,
    CONTEXT_DESTROY = 576,
    CALLBACK_POS = 624,
    CALLBACK_CLOSE = 632,
    CALLBACK_REFRESH = 636,
    CALLBACK_CURSOR_ENTER = 668,
    CALLBACK_DROP = 688,
};

enum {
    WND_XPOS = 0,
    WND_YPOS = 4,
    WND_WIDTH = 8,
    WND_HEIGHT = 12,
    WND_TITLE = 16,
    WND_RESIZABLE = 20,
    WND_VISIBLE = 24,
    WND_DECORATED = 28,
    WND_FOCUSED = 32,
    WND_AUTO_ICONIFY = 36,
    WND_FLOATING = 40,
    WND_MAXIMIZED = 44,
    WND_CENTER_CURSOR = 48,
    WND_FOCUS_ON_SHOW = 52,
    WND_MOUSE_PASSTHROUGH = 56,
    WND_SCALE_TO_MONITOR = 60,
    WND_SCALE_FRAMEBUFFER = 64,
    CTX_CLIENT = 0,
    CTX_MAJOR = 8,
    CTX_MINOR = 12,
    CTX_FORWARD = 16,
    CTX_DEBUG = 20,
    CTX_NOERROR = 24,
    CTX_PROFILE = 28,
    CTX_ROBUSTNESS = 32,
    CTX_RELEASE = 36,
    CTX_SHARE = 40,
    FB_RED = 0,
    FB_DEPTH = 16,
    FB_STENCIL = 20,
    FB_SAMPLES = 48,
    FB_SRGB = 52,
    FB_DOUBLEBUFFER = 56,
    FB_TRANSPARENT = 60,
};

// guest glfw functions the platform reports through. ltcg gave them their own convention: two ints
// in ecx/edx, doubles in xmm1/xmm2, the rest on the stack (caller pops)
typedef struct Internal {
    uint32_t va;
    const char *bytes;
} Internal;

static const Internal CONNECT_WIN32 = {0xaa2620, "558bec81ec2001000056578b7d0c8db5"};
static const Internal INPUT_KEY = {0xa3f490, "558beca100a9b3005356578bf98bf285"};
static const Internal INPUT_CHAR = {0xa3f5a0, "558bec538b1d00a9b300568bf1578bfa"};
static const Internal INPUT_SCROLL = {0xa3f660, "558bec83ec10568b3500a9b3000f28c1578bf9f20f1155f8f20f1145f085ff7519684f0100006840f1bb006860f2bb00"};
static const Internal INPUT_MOUSE_CLICK = {0xa3f760, "558bec5153568b3500a9b3008bda578bf9895dfc85ff7514685d0100006840f1"};
static const Internal INPUT_CURSOR_POS = {0xa3f840, "558bec83ec10568b3500a9b3000f28c1578bf9f20f1155f8f20f1145f085ff751968770100006840f1bb006860f2bb00"};
static const Internal INPUT_WINDOW_FOCUS = {0xa8a490, "56578bf98bf285ff75156a2d68e84dbc"};
static const Internal INPUT_WINDOW_SIZE = {0xa8a570, "558bec5153568b3500a9b3008bda578bf9895dfc85ff75116a5868e84dbc0068"};
static const Internal INPUT_WINDOW_ICONIFY = {0xa8a5f0, "56578bf98bf285ff75156a6468e84dbc"};
static const Internal INPUT_WINDOW_MAXIMIZE = {0xa8a650, "56578bf98bf285ff75156a6f68e84dbc"};
static const Internal INPUT_FRAMEBUFFER_SIZE = {0xa8a6b0, "558bec5153568b3500a9b3008bda578bf9895dfc85ff75116a7b68e84dbc0068"};
static const Internal INPUT_MONITOR = {0xa8bc30, "558bec83ec10a100a9b30056578bf98b"};
static const Internal ALLOC_MONITOR = {0xa8bf10, "558bec535657ff3550b5c9008bfa8bd9"};
static const Internal CALLOC = {0xa89c70, "568bf1578bfa85f6745b85ff745783c8"};
static const Internal INPUT_ERROR = {0xa89ce0, "558bec83e4f881ec0c040000a1b403c2"};

// the game's own fullscreen option setter: void(bool), cdecl
static const Internal SET_FULLSCREEN = {0x8a0410, "558bec8b0dd4a0c900ff75088d8914a60200"};

// the game's inlined glfwSwapInterval reads the current window from the tls slot whose index lives
// at 0xc9ca44
static const Internal SWAP_INTERVAL = {0xa33ab0, "ff3544cac900ff15"};
enum { CONTEXT_SLOT_INDEX = 0xc9ca44 };

static const Internal *const g_internals[] = {
    &CONNECT_WIN32, &INPUT_KEY, &INPUT_CHAR, &INPUT_SCROLL, &INPUT_MOUSE_CLICK, &INPUT_CURSOR_POS, &INPUT_WINDOW_FOCUS,
    &INPUT_WINDOW_SIZE, &INPUT_WINDOW_ICONIFY, &INPUT_WINDOW_MAXIMIZE, &INPUT_FRAMEBUFFER_SIZE, &INPUT_MONITOR,
    &ALLOC_MONITOR, &CALLOC, &INPUT_ERROR, &SET_FULLSCREEN, &SWAP_INTERVAL,
};

static uint32_t internal(const Internal *function, uint32_t ecx, uint32_t edx, int count, const uint32_t *stack)
{
    Cpu *c = rt_current();

    for (int i = count - 1; i >= 0; i--)
        push32(c, stack[i]);

    c->ecx = ecx;
    c->edx = edx;
    rt_invoke(c, function->va);
    c->esp += 4 * (uint32_t)count;
    return c->eax;
}

static void internal_doubles(const Internal *function, uint32_t ecx, double x, double y)
{
    Cpu *c = rt_current();

    c->xmm[1].q[0] = f64_word(x);
    c->xmm[2].q[0] = f64_word(y);
    internal(function, ecx, 0, 0, 0);
}

// the callbacks inlined input functions call: cdecl guest functions
static void callback(uint32_t window, int offset, int count, const uint32_t *args)
{
    uint32_t function = ld32(window + (uint32_t)offset);

    if (function)
        win32_call(rt_current(), function, 0, true, count, args);
}

static uint32_t guest_calloc(uint32_t count, uint32_t size) { return internal(&CALLOC, count, size, 0, 0); }

//

typedef struct Pair {
    uint32_t guest;
    void *host;
} Pair;

typedef struct Pairs {
    Pair *items;
    size_t count;
} Pairs;

static Pairs g_windows, g_monitors, g_cursors;

static void *host_of(const Pairs *pairs, uint32_t guest)
{
    for (size_t i = 0; i < pairs->count; i++)
        if (pairs->items[i].guest == guest)
            return pairs->items[i].host;

    return 0;
}

static uint32_t guest_of(const Pairs *pairs, const void *host)
{
    for (size_t i = 0; i < pairs->count; i++)
        if (pairs->items[i].host == host)
            return pairs->items[i].guest;

    return 0;
}

static void pair(Pairs *pairs, uint32_t guest, void *host)
{
    pairs->items = realloc(pairs->items, (pairs->count + 1) * sizeof *pairs->items);
    pairs->items[pairs->count++] = (Pair){guest, host};
}

static void unpair(Pairs *pairs, uint32_t guest)
{
    for (size_t i = 0; i < pairs->count; i++)
        if (pairs->items[i].guest == guest) {
            pairs->items[i] = pairs->items[--pairs->count];
            return;
        }
}

static GLFWwindow *host_window(uint32_t guest) { return host_of(&g_windows, guest); }
static uint32_t guest_window(GLFWwindow *host) { return (uint32_t)(uintptr_t)glfwGetWindowUserPointer(host); }

static double double_arg(const Cpu *c, int i) { return f64_bits((uint64_t)arg(c, i + 1) << 32 | arg(c, i)); }

static void store_int(uint32_t to, int value)
{
    if (to)
        st32(to, (uint32_t)value);
}

static void store_float(uint32_t to, float value)
{
    if (to)
        stf32(to, value);
}

//

static void after_events(Cpu *c);

static bool moving(GLFWwindow *host) { return user32_window_moving(ld32(guest_window(host) + WINDOW_HWND)); }

// the last place and size the game was told; while moving between spaces that's what it hears. game
// thread only
typedef struct Geometry {
    GLFWwindow *host;
    int x, y, width, height;
} Geometry;

static Geometry g_geometry;

static Geometry *told(GLFWwindow *host)
{
    if (g_geometry.host != host) {
        __block Geometry now = {.host = host};
        win32_main(^{
            glfwGetWindowPos(host, &now.x, &now.y);
            glfwGetWindowSize(host, &now.width, &now.height);
        });
        g_geometry = now;
    }

    return &g_geometry;
}

// host glfw reports on main; the game hears it on its own thread, if the window still exists
static void later(GLFWwindow *host, void (^work)(uint32_t window))
{
    uint32_t window = guest_window(host);

    win32_game(^{
        if (host_window(window) == host)
            work(window);
    });
}

static void window_pos(GLFWwindow *host, int x, int y)
{
    if (moving(host))
        return;

    later(host, ^(uint32_t window) {
        told(host)->x = x, told(host)->y = y;
        const uint32_t args[] = {window, (uint32_t)x, (uint32_t)y};
        callback(window, CALLBACK_POS, 3, args);
    });
}

static void window_size(GLFWwindow *host, int width, int height)
{
    if (moving(host))
        return;

    later(host, ^(uint32_t window) {
        told(host)->width = width, told(host)->height = height;
        const uint32_t stack[] = {(uint32_t)height};
        internal(&INPUT_WINDOW_SIZE, window, (uint32_t)width, 1, stack);
    });
}

static void window_close(GLFWwindow *host)
{
    later(host, ^(uint32_t window) {
        st32(window + WINDOW_SHOULD_CLOSE, 1);
        callback(window, CALLBACK_CLOSE, 1, &window);
    });
}

static void window_refresh(GLFWwindow *host)
{
    later(host, ^(uint32_t window) { callback(window, CALLBACK_REFRESH, 1, &window); });
}

static void window_focus(GLFWwindow *host, int focused)
{
    later(host, ^(uint32_t window) { internal(&INPUT_WINDOW_FOCUS, window, (uint32_t)focused, 0, 0); });
}

static void window_iconify(GLFWwindow *host, int iconified)
{
    later(host, ^(uint32_t window) { internal(&INPUT_WINDOW_ICONIFY, window, (uint32_t)iconified, 0, 0); });
}

static void window_maximize(GLFWwindow *host, int maximized)
{
    later(host, ^(uint32_t window) { internal(&INPUT_WINDOW_MAXIMIZE, window, (uint32_t)maximized, 0, 0); });
}

// framebuffer is the window size in points (see unscaled)
static void framebuffer_size(GLFWwindow *host, int pixels_wide, int pixels_high)
{
    int width, height;

    if (moving(host))
        return;

    glfwGetWindowSize(host, &width, &height);
    later(host, ^(uint32_t window) {
        const uint32_t stack[] = {(uint32_t)height};
        internal(&INPUT_FRAMEBUFFER_SIZE, window, (uint32_t)width, 1, stack);
    });
}

// the game draws a pixel per point like windows at that size; macos scales it up without smoothing,
// so pixel art stays crisp. angle's layer takes the window's scale
static void unscaled(GLFWwindow *host)
{
    NSView *view = glfwGetCocoaView(host);
    CALayer *layer = view.layer;

    layer.contentsScale = 1;
    layer.magnificationFilter = kCAFilterNearest;

    for (CALayer *drawn in layer.sublayers) {
        drawn.contentsScale = 1;
        drawn.magnificationFilter = kCAFilterNearest;
    }
}

static void content_scale(GLFWwindow *host, float x, float y) { unscaled(host); }

static void mouse_button(GLFWwindow *host, int button, int action, int mods)
{
    later(host, ^(uint32_t window) {
        const uint32_t stack[] = {(uint32_t)action, (uint32_t)mods};
        internal(&INPUT_MOUSE_CLICK, window, (uint32_t)button, 2, stack);
    });
}

static void cursor_pos(GLFWwindow *host, double x, double y)
{
    later(host, ^(uint32_t window) { internal_doubles(&INPUT_CURSOR_POS, window, x, y); });
}

static void cursor_enter(GLFWwindow *host, int entered)
{
    later(host, ^(uint32_t window) {
        const uint32_t args[] = {window, (uint32_t)entered};
        callback(window, CALLBACK_CURSOR_ENTER, 2, args);
    });
}

static void scroll(GLFWwindow *host, double x, double y)
{
    later(host, ^(uint32_t window) { internal_doubles(&INPUT_SCROLL, window, x, y); });
}

// a held key repeats as presses; shared glfw code makes the repeats
static void key(GLFWwindow *host, int key, int scancode, int action, int mods)
{
    later(host, ^(uint32_t window) {
        const uint32_t stack[] = {(uint32_t)scancode, action == GLFW_REPEAT ? GLFW_PRESS : (uint32_t)action,
                                  (uint32_t)mods};
        internal(&INPUT_KEY, window, (uint32_t)key, 3, stack);
    });
}

// text from the input method; with command held it's a shortcut
static void character(GLFWwindow *host, unsigned int codepoint, int mods)
{
    later(host, ^(uint32_t window) {
        const uint32_t stack[] = {(uint32_t)mods, (mods & GLFW_MOD_SUPER) == 0};
        internal(&INPUT_CHAR, window, codepoint, 2, stack);
    });
}

static void drop(GLFWwindow *host, int count, const char **paths)
{
    NSMutableArray<NSString *> *dropped = [NSMutableArray array];

    for (int i = 0; i < count; i++)
        [dropped addObject:@(paths[i])];

    later(host, ^(uint32_t window) {
        uint32_t list = rt_calloc((uint32_t)dropped.count, 4);

        for (NSUInteger i = 0; i < dropped.count; i++)
            st32(list + 4 * (uint32_t)i, rt_strdup(dropped[i].fileSystemRepresentation));

        const uint32_t args[] = {window, (uint32_t)dropped.count, list};
        callback(window, CALLBACK_DROP, 3, args);

        for (NSUInteger i = 0; i < dropped.count; i++)
            rt_free(ld32(list + 4 * (uint32_t)i));
        rt_free(list);
    });
}

//

// _glfwInputMonitor(event, placement), the primary goes first. name and size are read on main while
// it exists
static void monitor_heard(GLFWmonitor *host, int event, NSString *name, int width, int height, bool primary)
{
    uint32_t monitor = guest_of(&g_monitors, host);

    if (event == GLFW_CONNECTED) {
        uint32_t text = rt_strdup(name.UTF8String);
        const uint32_t stack[] = {(uint32_t)height};
        monitor = internal(&ALLOC_MONITOR, text, (uint32_t)width, 1, stack);
        rt_free(text);
        pair(&g_monitors, monitor, host);
    }

    const uint32_t stack[] = {primary ? 0u : 1u};

    if (monitor)
        internal(&INPUT_MONITOR, monitor, (uint32_t)event, 1, stack);
}

static void monitor_changed(GLFWmonitor *host, int event)
{
    int width = 0, height = 0;
    NSString *name = @"";
    bool primary = host == glfwGetPrimaryMonitor();

    if (event == GLFW_CONNECTED) {
        glfwGetMonitorPhysicalSize(host, &width, &height);
        name = @(glfwGetMonitorName(host) ?: "");
    }

    win32_game(^{ monitor_heard(host, event, name, width, height, primary); });
}

//

// platform errors go to the game's glfw the way the win32 platform reports them
static void platform_error(int code, const char *description)
{
    NSString *what = @(description ?: "");

    win32_game(^{
        uint32_t format = rt_strdup("%s"), message = rt_strdup(what.UTF8String);
        const uint32_t args[] = {(uint32_t)code, format, message};

        win32_call(rt_current(), INPUT_ERROR.va, 0, true, 3, args);
        rt_free(message);
        rt_free(format);
    });
}

bool glfw_start(void)
{
    glfwSetErrorCallback(platform_error);
    glfwInitHint(GLFW_ANGLE_PLATFORM_TYPE, GLFW_ANGLE_PLATFORM_TYPE_METAL);
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
    return glfwInit();
}

// the host glfw is already running; the game's learns its monitors here
static void platform_init(Cpu *c)
{
    win32_main(^{
        int count;
        GLFWmonitor **monitors = glfwGetMonitors(&count);

        for (int i = 0; i < count; i++)
            monitor_changed(monitors[i], GLFW_CONNECTED);

        glfwSetMonitorCallback(monitor_changed);
    });

    win32_game_events();
    cdecl_return(c, 1);
}

static void platform_terminate(Cpu *c)
{
    win32_main(^{
        glfwSetMonitorCallback(0);
        glfwTerminate();
    });
    cdecl_return(c, 0);
}

static void get_cursor_pos(Cpu *c)
{
    GLFWwindow *host = host_window(arg(c, 0));
    __block double x, y;

    win32_main(^{ glfwGetCursorPos(host, &x, &y); });

    if (arg(c, 1))
        stf64(arg(c, 1), x);
    if (arg(c, 2))
        stf64(arg(c, 2), y);

    cdecl_return(c, 0);
}

static void set_cursor_pos(Cpu *c)
{
    GLFWwindow *host = host_window(arg(c, 0));
    double x = double_arg(c, 1), y = double_arg(c, 3);

    win32_main(^{ glfwSetCursorPos(host, x, y); });
    cdecl_return(c, 0);
}

static void input_mode(Cpu *c, int mode)
{
    GLFWwindow *host = host_window(arg(c, 0));
    int value = (int)arg(c, 1);

    win32_main(^{ glfwSetInputMode(host, mode, value); });
    cdecl_return(c, 0);
}

static void set_cursor_mode(Cpu *c) { input_mode(c, GLFW_CURSOR); }
static void set_raw_mouse_motion(Cpu *c) { input_mode(c, GLFW_RAW_MOUSE_MOTION); }

static void raw_mouse_motion_supported(Cpu *c)
{
    __block int supported;
    win32_main(^{ supported = glfwRawMouseMotionSupported(); });
    cdecl_return(c, (uint32_t)supported);
}

static void create_cursor(Cpu *c)
{
    uint32_t image = arg(c, 1);
    GLFWimage host = {(int)ld32(image), (int)ld32(image + 4), (unsigned char *)GUEST(ld32(image + 8))};
    int x = (int)arg(c, 2), y = (int)arg(c, 3);
    __block GLFWcursor *cursor;

    win32_main(^{ cursor = glfwCreateCursor(&host, x, y); });

    if (cursor)
        pair(&g_cursors, arg(c, 0), cursor);

    cdecl_return(c, cursor != 0);
}

static void create_standard_cursor(Cpu *c)
{
    int shape = (int)arg(c, 1);
    __block GLFWcursor *cursor;

    win32_main(^{ cursor = glfwCreateStandardCursor(shape); });

    if (cursor)
        pair(&g_cursors, arg(c, 0), cursor);

    cdecl_return(c, cursor != 0);
}

static void destroy_cursor(Cpu *c)
{
    GLFWcursor *cursor = host_of(&g_cursors, arg(c, 0));

    if (cursor)
        win32_main(^{ glfwDestroyCursor(cursor); });

    unpair(&g_cursors, arg(c, 0));
    cdecl_return(c, 0);
}

static void set_cursor(Cpu *c)
{
    GLFWwindow *host = host_window(arg(c, 0));
    GLFWcursor *cursor = arg(c, 1) ? host_of(&g_cursors, arg(c, 1)) : 0;

    win32_main(^{ glfwSetCursor(host, cursor); });
    cdecl_return(c, 0);
}

// returned strings stay valid until the next call
static uint32_t transient_string(NSString *text)
{
    static uint32_t copy;

    rt_free(copy);
    copy = text ? rt_strdup(text.UTF8String) : 0;
    return copy;
}

static NSString *string(const char *text) { return text ? @(text) : nil; }

static void get_scancode_name(Cpu *c)
{
    int scancode = (int)arg(c, 0);
    __block NSString *name;

    win32_main(^{ name = string(glfwGetKeyName(GLFW_KEY_UNKNOWN, scancode)); });
    cdecl_return(c, transient_string(name));
}

static void get_key_scancode(Cpu *c) { cdecl_return(c, (uint32_t)glfwGetKeyScancode((int)arg(c, 0))); }

static void set_clipboard_string(Cpu *c)
{
    NSString *copied = string(text(arg(c, 0)));

    win32_main(^{ glfwSetClipboardString(0, copied.UTF8String); });
    cdecl_return(c, 0);
}

static void get_clipboard_string(Cpu *c)
{
    __block NSString *pasted;

    win32_main(^{ pasted = string(glfwGetClipboardString(0)); });
    cdecl_return(c, transient_string(pasted));
}

// the game reads pads through xinput and dinput, not glfw
static void init_joysticks(Cpu *c) { cdecl_return(c, 0); }
static void nothing(Cpu *c) { cdecl_return(c, 0); }
static void get_mapping_name(Cpu *c) { cdecl_return(c, transient_string(@"Mac OS X")); }

static void free_monitor(Cpu *c)
{
    unpair(&g_monitors, arg(c, 0));
    cdecl_return(c, 0);
}

static GLFWmonitor *host_monitor(uint32_t guest) { return host_of(&g_monitors, guest); }

static void get_monitor_pos(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    __block int x, y;

    win32_main(^{ glfwGetMonitorPos(host, &x, &y); });
    store_int(arg(c, 1), x);
    store_int(arg(c, 2), y);
    cdecl_return(c, 0);
}

static void get_monitor_content_scale(Cpu *c)
{
    store_float(arg(c, 1), 1);
    store_float(arg(c, 2), 1);
    cdecl_return(c, 0);
}

static void get_monitor_workarea(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    __block int x, y, width, height;

    win32_main(^{ glfwGetMonitorWorkarea(host, &x, &y, &width, &height); });
    store_int(arg(c, 1), x);
    store_int(arg(c, 2), y);
    store_int(arg(c, 3), width);
    store_int(arg(c, 4), height);
    cdecl_return(c, 0);
}

// GLFWvidmode is six ints on both sides; the list comes from the guest allocator since the game's
// glfw frees it
static void get_video_modes(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    __block NSData *modes;

    win32_main(^{
        int count = 0;
        const GLFWvidmode *found = glfwGetVideoModes(host, &count);
        modes = [NSData dataWithBytes:found length:(NSUInteger)count * sizeof *found];
    });

    uint32_t count = (uint32_t)(modes.length / sizeof(GLFWvidmode));
    uint32_t list = count ? guest_calloc(count, sizeof(GLFWvidmode)) : 0;

    if (list)
        memcpy(text(list), modes.bytes, modes.length);

    store_int(arg(c, 1), list ? (int)count : 0);
    cdecl_return(c, list);
}

static void get_video_mode(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    __block GLFWvidmode mode;
    __block bool found;

    win32_main(^{
        const GLFWvidmode *current = glfwGetVideoMode(host);
        if ((found = current))
            mode = *current;
    });

    if (found)
        memcpy(text(arg(c, 1)), &mode, sizeof mode);

    cdecl_return(c, found);
}

// GLFWgammaramp allocated like the game's glfw would
static void get_gamma_ramp(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    __block NSArray<NSData *> *channels;
    uint32_t to = arg(c, 1);

    win32_main(^{
        const GLFWgammaramp *ramp = glfwGetGammaRamp(host);
        if (ramp)
            channels = @[
                [NSData dataWithBytes:ramp->red length:ramp->size * 2],
                [NSData dataWithBytes:ramp->green length:ramp->size * 2],
                [NSData dataWithBytes:ramp->blue length:ramp->size * 2],
            ];
    });

    if (!channels) {
        cdecl_return(c, 0);
        return;
    }

    for (uint32_t i = 0; i < 3; i++) {
        uint32_t copy = guest_calloc((uint32_t)channels[i].length / 2, 2);
        memcpy(text(copy), channels[i].bytes, channels[i].length);
        st32(to + 4 * i, copy);
    }

    st32(to + 12, (uint32_t)channels[0].length / 2);
    cdecl_return(c, 1);
}

static void set_gamma_ramp(Cpu *c)
{
    GLFWmonitor *host = host_monitor(arg(c, 0));
    uint32_t from = arg(c, 1);
    GLFWgammaramp ramp = {
        (unsigned short *)GUEST(ld32(from)),
        (unsigned short *)GUEST(ld32(from + 4)),
        (unsigned short *)GUEST(ld32(from + 8)),
        ld32(from + 12),
    };

    win32_main(^{ glfwSetGammaRamp(host, &ramp); });
    cdecl_return(c, 0);
}

//

// contexts get used on the game thread (egl allows any). also sets the guest glfw's current-window
// slot, which its wgl backend would
static void make_current(Cpu *c)
{
    uint32_t window = arg(c, 0);

    glfwMakeContextCurrent(window ? host_window(window) : 0);
    st32(c->fs + TEB_TLS_SLOTS + 4 * ld32(CONTEXT_SLOT_INDEX), window);
    cdecl_return(c, 0);
}

// a window shows once it has a frame
static uint32_t g_framed[8];
static size_t g_framed_count;

static bool framed(uint32_t window)
{
    for (size_t i = 0; i < g_framed_count; i++)
        if (g_framed[i] == window)
            return true;

    if (g_framed_count < sizeof g_framed / sizeof *g_framed)
        g_framed[g_framed_count++] = window;

    return false;
}

static void unframed(uint32_t window)
{
    for (size_t i = 0; i < g_framed_count; i++)
        if (g_framed[i] == window)
            g_framed[i] = g_framed[--g_framed_count];
}

static void swap_buffers(Cpu *c)
{
    uint32_t window = arg(c, 0), hwnd = ld32(window + WINDOW_HWND);
    uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);

    glfwSwapBuffers(host_window(window));
    frames_presented(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start);
    if (!framed(window))
        win32_main_later(^{ user32_window_framed(hwnd); });

    cdecl_return(c, 0);
}

static void swap_interval(Cpu *c)
{
    glfwSwapInterval((int)arg(c, 0));
    cdecl_return(c, 0);
}

// the context's own extensions would be wgl's
static void extension_supported(Cpu *c) { cdecl_return(c, 0); }
static void get_proc_address(Cpu *c) { cdecl_return(c, gl_proc_address(text(arg(c, 0)))); }

static void destroy_context(Cpu *c) { cdecl_return(c, 0); }

static void hint(int name, uint32_t config, int offset) { glfwWindowHint(name, (int)ld32(config + (uint32_t)offset)); }

// the host glfw makes the window and an angle gles context on metal, on main; gl calls go to the
// bridge. a visible window shows with its first frame
static void create_window(Cpu *c)
{
    uint32_t window = arg(c, 0), wnd = arg(c, 1), ctx = arg(c, 2), fb = arg(c, 3);
    uint32_t monitor = ld32(window + WINDOW_MONITOR), share = ld32(ctx + CTX_SHARE);
    uint32_t thread = ld32(c->fs + TEB_THREAD_ID);
    bool context = ld32(ctx + CTX_CLIENT) != GLFW_NO_API, floating = ld32(wnd + WND_FLOATING) != 0;
    bool visible = ld32(wnd + WND_VISIBLE) != 0;
    int width = (int)ld32(wnd + WND_WIDTH), height = (int)ld32(wnd + WND_HEIGHT);
    GLFWmonitor *fullscreen = monitor ? host_monitor(monitor) : 0;
    GLFWwindow *shared = share ? host_window(share) : 0;
    const char *title = text(ld32(wnd + WND_TITLE));
    __block GLFWwindow *host;
    __block uint32_t hwnd;

    if (fullscreen) {
        width = (int)ld32(window + WINDOW_VIDEO_MODE);
        height = (int)ld32(window + WINDOW_VIDEO_MODE + 4);
    }

    win32_main(^{
        glfwDefaultWindowHints();
        glfwWindowHint(GLFW_POSITION_X, (int)ld32(wnd + WND_XPOS));
        glfwWindowHint(GLFW_POSITION_Y, (int)ld32(wnd + WND_YPOS));
        hint(GLFW_RESIZABLE, wnd, WND_RESIZABLE);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        hint(GLFW_DECORATED, wnd, WND_DECORATED);
        hint(GLFW_FOCUSED, wnd, WND_FOCUSED);
        hint(GLFW_AUTO_ICONIFY, wnd, WND_AUTO_ICONIFY);
        hint(GLFW_MAXIMIZED, wnd, WND_MAXIMIZED);
        hint(GLFW_CENTER_CURSOR, wnd, WND_CENTER_CURSOR);
        hint(GLFW_FOCUS_ON_SHOW, wnd, WND_FOCUS_ON_SHOW);
        hint(GLFW_MOUSE_PASSTHROUGH, wnd, WND_MOUSE_PASSTHROUGH);
        hint(GLFW_SCALE_TO_MONITOR, wnd, WND_SCALE_TO_MONITOR);

        glfwWindowHint(GLFW_RED_BITS, (int)ld32(fb + FB_RED));
        glfwWindowHint(GLFW_GREEN_BITS, (int)ld32(fb + FB_RED + 4));
        glfwWindowHint(GLFW_BLUE_BITS, (int)ld32(fb + FB_RED + 8));
        glfwWindowHint(GLFW_ALPHA_BITS, (int)ld32(fb + FB_RED + 12));
        hint(GLFW_DEPTH_BITS, fb, FB_DEPTH);
        hint(GLFW_STENCIL_BITS, fb, FB_STENCIL);
        hint(GLFW_SAMPLES, fb, FB_SAMPLES);
        hint(GLFW_SRGB_CAPABLE, fb, FB_SRGB);
        hint(GLFW_DOUBLEBUFFER, fb, FB_DOUBLEBUFFER);
        hint(GLFW_TRANSPARENT_FRAMEBUFFER, fb, FB_TRANSPARENT);

        glfwWindowHint(GLFW_CLIENT_API, context ? GLFW_OPENGL_ES_API : GLFW_NO_API);
        glfwWindowHint(GLFW_CONTEXT_CREATION_API, GLFW_EGL_CONTEXT_API);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

        host = glfwCreateWindow(width, height, title, 0, shared);
        if (!host)
            return;

        glfwSetWindowUserPointer(host, (void *)(uintptr_t)window);
        hwnd = user32_window(host, thread);
        user32_window_floating(hwnd, floating);
        if (fullscreen)
            user32_window_monitor(hwnd, true, 0, 0, width, height);
        if (visible)
            user32_window_show(hwnd, true);

        glfwSetWindowPosCallback(host, window_pos);
        glfwSetWindowSizeCallback(host, window_size);
        glfwSetWindowCloseCallback(host, window_close);
        glfwSetWindowRefreshCallback(host, window_refresh);
        glfwSetWindowFocusCallback(host, window_focus);
        glfwSetWindowIconifyCallback(host, window_iconify);
        glfwSetWindowMaximizeCallback(host, window_maximize);
        glfwSetFramebufferSizeCallback(host, framebuffer_size);
        glfwSetWindowContentScaleCallback(host, content_scale);
        glfwSetMouseButtonCallback(host, mouse_button);
        glfwSetCursorPosCallback(host, cursor_pos);
        glfwSetCursorEnterCallback(host, cursor_enter);
        glfwSetScrollCallback(host, scroll);
        glfwSetKeyCallback(host, key);
        glfwSetCharModsCallback(host, character);
        glfwSetDropCallback(host, drop);

        if (context) {
            gl_bind(host);
            unscaled(host);
        }
    });

    if (!host) {
        cdecl_return(c, 0);
        return;
    }

    pair(&g_windows, window, host);
    st32(window + WINDOW_HWND, hwnd);

    // report the context the game asked for; _GLFWcontext has a revision after minor,
    // _GLFWctxconfig doesn't
    if (context) {
        st32(window + CONTEXT_CLIENT, ld32(ctx + CTX_CLIENT));
        st32(window + CONTEXT_CLIENT + 4, ld32(ctx + CTX_CLIENT + 4));
        st32(window + CONTEXT_CLIENT + 8, ld32(ctx + CTX_MAJOR));
        st32(window + CONTEXT_CLIENT + 12, ld32(ctx + CTX_MINOR));
        st32(window + CONTEXT_CLIENT + 16, 0);

        for (uint32_t offset = CTX_FORWARD; offset <= CTX_RELEASE; offset += 4)
            st32(window + CONTEXT_CLIENT + 4 + offset, ld32(ctx + offset));

        st32(window + CONTEXT_GET_STRINGI, gl_proc_address("glGetStringi"));
        st32(window + CONTEXT_GET_INTEGERV, gl_proc_address("glGetIntegerv"));
        st32(window + CONTEXT_GET_STRING, gl_proc_address("glGetString"));
        st32(window + CONTEXT_MAKE_CURRENT, rt_token(make_current));
        st32(window + CONTEXT_SWAP_BUFFERS, rt_token(swap_buffers));
        st32(window + CONTEXT_SWAP_INTERVAL, rt_token(swap_interval));
        st32(window + CONTEXT_EXTENSION_SUPPORTED, rt_token(extension_supported));
        st32(window + CONTEXT_GET_PROC_ADDRESS, rt_token(get_proc_address));
        st32(window + CONTEXT_DESTROY, rt_token(destroy_context));
    }

    cdecl_return(c, 1);
}

static void destroy_window(Cpu *c)
{
    uint32_t window = arg(c, 0), hwnd = ld32(window + WINDOW_HWND);
    GLFWwindow *host = host_window(window);

    if (host && glfwGetCurrentContext() == host)
        glfwMakeContextCurrent(0);

    unpair(&g_windows, window);
    unframed(window);
    if (g_geometry.host == host)
        g_geometry.host = 0;

    win32_main(^{
        if (host)
            glfwDestroyWindow(host);
        user32_window_destroyed(hwnd);
    });

    cdecl_return(c, 0);
}

#define ON_MAIN(name, ...) \
    static void name(Cpu *c) \
    { \
        GLFWwindow *host = host_window(arg(c, 0)); \
        uint32_t hwnd = ld32(arg(c, 0) + WINDOW_HWND), a1 = arg(c, 1), a2 = arg(c, 2), a3 = arg(c, 3), a4 = arg(c, 4); \
        (void)host, (void)hwnd, (void)a1, (void)a2, (void)a3, (void)a4; \
        win32_main(^{ __VA_ARGS__; }); \
        cdecl_return(c, 0); \
    }

ON_MAIN(set_window_title, glfwSetWindowTitle(host, text(a1)))
ON_MAIN(set_window_pos, user32_window_place(hwnd, (int)a1, (int)a2, -1, -1))
ON_MAIN(set_window_size, user32_window_place(hwnd, INT32_MIN, INT32_MIN, (int)a1, (int)a2))
ON_MAIN(set_window_size_limits, glfwSetWindowSizeLimits(host, (int)a1, (int)a2, (int)a3, (int)a4))
ON_MAIN(set_window_aspect_ratio, glfwSetWindowAspectRatio(host, (int)a1, (int)a2))
ON_MAIN(iconify_window, glfwIconifyWindow(host))
ON_MAIN(restore_window, glfwRestoreWindow(host))
ON_MAIN(maximize_window, glfwMaximizeWindow(host))
ON_MAIN(request_window_attention, glfwRequestWindowAttention(host))
ON_MAIN(focus_window, user32_window_focus(hwnd))
ON_MAIN(set_window_mouse_passthrough, glfwSetWindowAttrib(host, GLFW_MOUSE_PASSTHROUGH, (int)a1))
ON_MAIN(set_window_resizable, user32_window_resizable(hwnd, a1 != 0))
ON_MAIN(set_window_decorated, user32_window_decorated(hwnd, a1 != 0))
ON_MAIN(set_window_floating, user32_window_floating(hwnd, a1 != 0))
ON_MAIN(show_window, user32_window_show(hwnd, true))
ON_MAIN(hide_window, user32_window_show(hwnd, false))
ON_MAIN(set_window_opacity, glfwSetWindowOpacity(host, f32_bits(a1)))

// while moving between spaces the game hears where it's going
static void get_place(Cpu *c, bool size)
{
    GLFWwindow *host = host_window(arg(c, 0));
    __block int x, y;
    __block bool going;

    win32_main(^{
        if (size)
            glfwGetWindowSize(host, &x, &y);
        else
            glfwGetWindowPos(host, &x, &y);
        going = moving(host);
    });

    if (going)
        x = size ? told(host)->width : told(host)->x, y = size ? told(host)->height : told(host)->y;

    store_int(arg(c, 1), x);
    store_int(arg(c, 2), y);
    cdecl_return(c, 0);
}

static void get_window_pos(Cpu *c) { get_place(c, false); }
static void get_window_size(Cpu *c) { get_place(c, true); }
static void get_framebuffer_size(Cpu *c) { get_place(c, true); }

static void get_window_frame_size(Cpu *c)
{
    GLFWwindow *host = host_window(arg(c, 0));
    __block int left, top, right, bottom;

    win32_main(^{ glfwGetWindowFrameSize(host, &left, &top, &right, &bottom); });
    store_int(arg(c, 1), left);
    store_int(arg(c, 2), top);
    store_int(arg(c, 3), right);
    store_int(arg(c, 4), bottom);
    cdecl_return(c, 0);
}

static void get_window_content_scale(Cpu *c)
{
    store_float(arg(c, 1), 1);
    store_float(arg(c, 2), 1);
    cdecl_return(c, 0);
}

// record the monitor like _glfwInputWindowMonitor; user32 does fullscreen the system's way
static void set_window_monitor(Cpu *c)
{
    uint32_t window = arg(c, 0), monitor = arg(c, 1), hwnd = ld32(window + WINDOW_HWND);
    int x = (int)arg(c, 2), y = (int)arg(c, 3), width = (int)arg(c, 4), height = (int)arg(c, 5);

    st32(window + WINDOW_MONITOR, monitor);
    win32_main(^{ user32_window_monitor(hwnd, monitor, x, y, width, height); });
    cdecl_return(c, 0);
}

static void attribute(Cpu *c, int attribute)
{
    GLFWwindow *host = host_window(arg(c, 0));
    __block int value;

    win32_main(^{ value = glfwGetWindowAttrib(host, attribute); });
    cdecl_return(c, (uint32_t)value);
}

static void window_focused(Cpu *c) { attribute(c, GLFW_FOCUSED); }
static void window_iconified(Cpu *c) { attribute(c, GLFW_ICONIFIED); }
static void window_visible(Cpu *c) { attribute(c, GLFW_VISIBLE); }
static void window_maximized(Cpu *c) { attribute(c, GLFW_MAXIMIZED); }
static void window_hovered(Cpu *c) { attribute(c, GLFW_HOVERED); }
static void framebuffer_transparent(Cpu *c) { attribute(c, GLFW_TRANSPARENT_FRAMEBUFFER); }

static void get_window_opacity(Cpu *c)
{
    GLFWwindow *host = host_window(arg(c, 0));
    __block float opacity;

    win32_main(^{ opacity = glfwGetWindowOpacity(host); });
    fpush(c, opacity);
    cdecl_return(c, 0);
}

static void set_window_icon(Cpu *c) { cdecl_return(c, 0); }

// the window server eats key releases while moving between spaces, so on arrival we send releases
// for keys no longer held (modifiers aside)
void glfw_window_arrived(GLFWwindow *host)
{
    static const struct {
        int key;
        NSEventModifierFlags flag;
    } modifiers[] = {
        {GLFW_KEY_LEFT_SHIFT, NSEventModifierFlagShift},     {GLFW_KEY_RIGHT_SHIFT, NSEventModifierFlagShift},
        {GLFW_KEY_LEFT_CONTROL, NSEventModifierFlagControl}, {GLFW_KEY_RIGHT_CONTROL, NSEventModifierFlagControl},
        {GLFW_KEY_LEFT_ALT, NSEventModifierFlagOption},      {GLFW_KEY_RIGHT_ALT, NSEventModifierFlagOption},
        {GLFW_KEY_LEFT_SUPER, NSEventModifierFlagCommand},   {GLFW_KEY_RIGHT_SUPER, NSEventModifierFlagCommand},
    };
    NSWindow *window = glfwGetCocoaWindow(host);
    NSEventModifierFlags held = NSEvent.modifierFlags;

    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; key++) {
        if (glfwGetKey(host, key) != GLFW_PRESS)
            continue;

        NSEventType type = NSEventTypeKeyUp;
        for (size_t i = 0; i < sizeof modifiers / sizeof *modifiers; i++)
            if (modifiers[i].key == key)
                type = held & modifiers[i].flag ? 0 : NSEventTypeFlagsChanged;

        if (type)
            [window sendEvent:[NSEvent keyEventWithType:type
                                               location:NSZeroPoint
                                          modifierFlags:held
                                              timestamp:NSProcessInfo.processInfo.systemUptime
                                           windowNumber:window.windowNumber
                                                context:nil
                                             characters:@""
                                charactersIgnoringModifiers:@""
                                              isARepeat:NO
                                                keyCode:(unsigned short)glfwGetKeyScancode(key)]];
    }
}

// while moving the game hears the destination so it lays out once; on arrival only what turned out
// different
static void tell(GLFWwindow *host, uint32_t window, int x, int y, int width, int height)
{
    Geometry was = *told(host);

    *told(host) = (Geometry){host, x, y, width, height};

    if (x != was.x || y != was.y) {
        const uint32_t args[] = {window, (uint32_t)x, (uint32_t)y};
        callback(window, CALLBACK_POS, 3, args);
    }

    if (width != was.width || height != was.height) {
        const uint32_t stack[] = {(uint32_t)height};
        internal(&INPUT_WINDOW_SIZE, window, (uint32_t)width, 1, stack);
        internal(&INPUT_FRAMEBUFFER_SIZE, window, (uint32_t)width, 1, stack);
    }
}

void glfw_window_going(GLFWwindow *host, int x, int y, int width, int height)
{
    later(host, ^(uint32_t window) { tell(host, window, x, y, width, height); });
}

void glfw_window_settled(GLFWwindow *host)
{
    int x, y, width, height;

    unscaled(host);
    glfwGetWindowPos(host, &x, &y);
    glfwGetWindowSize(host, &width, &height);
    later(host, ^(uint32_t window) { tell(host, window, x, y, width, height); });
}

// after events: apply fullscreen changes the user made through the system
static void after_events(Cpu *c)
{
    for (size_t i = 0; i < g_windows.count; i++) {
        int toggle = user32_window_toggle(ld32(g_windows.items[i].guest + WINDOW_HWND));

        if (toggle >= 0) {
            const uint32_t args[] = {(uint32_t)toggle};
            win32_call(c, SET_FULLSCREEN.va, 0, true, 1, args);
        }
    }
}

static void poll_events(Cpu *c)
{
    win32_game_events();
    after_events(c);
    cdecl_return(c, 0);
}

static void wait_events(Cpu *c)
{
    win32_game_wait(-1);
    after_events(c);
    cdecl_return(c, 0);
}

static void wait_events_timeout(Cpu *c)
{
    win32_game_wait(double_arg(c, 0));
    after_events(c);
    cdecl_return(c, 0);
}

static void post_empty_event(Cpu *c)
{
    win32_game_wake();
    cdecl_return(c, 0);
}

// no vulkan
static void create_window_surface(Cpu *c) { cdecl_return(c, (uint32_t)-7); }

static Lifted *const g_platform[71] = {
    platform_init, platform_terminate,
    get_cursor_pos, set_cursor_pos, set_cursor_mode, set_raw_mouse_motion, raw_mouse_motion_supported,
    create_cursor, create_standard_cursor, destroy_cursor, set_cursor, get_scancode_name, get_key_scancode,
    set_clipboard_string, get_clipboard_string, init_joysticks, nothing, nothing, get_mapping_name, nothing,
    free_monitor, get_monitor_pos, get_monitor_content_scale, get_monitor_workarea, get_video_modes, get_video_mode,
    get_gamma_ramp, set_gamma_ramp,
    create_window, destroy_window, set_window_title, set_window_icon, get_window_pos, set_window_pos, get_window_size,
    set_window_size, set_window_size_limits, set_window_aspect_ratio, get_framebuffer_size, get_window_frame_size,
    get_window_content_scale, iconify_window, restore_window, maximize_window, show_window, hide_window,
    request_window_attention, focus_window, set_window_monitor, window_focused, window_iconified, window_visible,
    window_maximized, window_hovered, framebuffer_transparent, get_window_opacity, set_window_resizable,
    set_window_decorated, set_window_floating, set_window_opacity, set_window_mouse_passthrough,
    poll_events, wait_events, wait_events_timeout, post_empty_event,
    nothing, nothing, nothing,
    nothing, nothing, create_window_surface,
};

// _glfwConnectWin32: the game asks for the win32 platform and gets ours under that name
void f_00aa2620(Cpu *c)
{
    uint32_t table = arg(c, 1);

    for (size_t i = 0; i < sizeof g_internals / sizeof *g_internals; i++)
        rt_expect(g_internals[i]->va, g_internals[i]->bytes);

    st32(table, arg(c, 0));

    for (uint32_t i = 0; i < 71; i++)
        st32(table + 4 + 4 * i, rt_token(g_platform[i]));

    cdecl_return(c, 1);
}
