#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <pthread.h>

#include "handles.h"
#include "gamepads.h"
#include "threads.h"
#include "user32.h"
#include "win32.h"

// windows the game reaches by HWND: glfw's (style and placement map to the host window) and its
// hidden ones. the game never posts; the system sends device changes, delivered when the thread
// checks its queue
enum {
    WS_POPUP = (int32_t)0x80000000,
    WS_VISIBLE = 0x10000000,
    WS_CLIPSIBLINGS = 0x04000000,
    WS_CLIPCHILDREN = 0x02000000,
    WS_CAPTION = 0x00c00000,
    WS_SYSMENU = 0x00080000,
    WS_THICKFRAME = 0x00040000,
    WS_MINIMIZEBOX = 0x00020000,
    WS_MAXIMIZEBOX = 0x00010000,
    WS_EX_TOPMOST = 0x8,
    WS_EX_APPWINDOW = 0x40000,
    GWL_EXSTYLE = -20,
    GWL_STYLE = -16,
    WM_NCCREATE = 0x81,
    WM_CREATE = 0x1,
    WM_DESTROY = 0x2,
    WM_NCDESTROY = 0x82,
    WM_SETICON = 0x80,
    WM_DEVICECHANGE = 0x219,
    DBT_DEVICEARRIVAL = 0x8000,
    DBT_DEVICEREMOVECOMPLETE = 0x8004,
    DBT_DEVTYP_DEVICEINTERFACE = 5,
    DEVICE_NOTIFY_ALL_INTERFACE_CLASSES = 4,
    SWP_NOSIZE = 0x1,
    SWP_NOMOVE = 0x2,
    SWP_NOZORDER = 0x4,
    HWND_TOPMOST = -1,
    HWND_NOTOPMOST = -2,
    ERROR_INVALID_WINDOW_HANDLE = 1400,
};

// a glfw window as the game wants it: decorated, resizable, on top, placed, or fullscreen.
// fullscreen (on a monitor or borderless) is the system's own space; anything else waits until
// we're back
typedef struct Window {
    GLFWwindow *host;
    uint32_t procedure, style, thread;
    bool listed;
    bool fullscreen, decorated, resizable, floating, placed, moving, animating, showing, framed, unseen, wants_focus;
    int x, y, width, height, toggle;
    NSRect desktop;
    void *observers, *move;
} Window;

typedef struct WindowClass {
    char *name;
    uint32_t procedure;
} WindowClass;

static WindowClass *g_classes;
static size_t g_class_count;
static uint32_t *g_windows;
static size_t g_window_count;

static Window *window_of(uint32_t hwnd) { return win32_handle(hwnd, HANDLE_WINDOW); }

static uint32_t failed(const Cpu *c, uint32_t error)
{
    set_last_error(c, error);
    return 0;
}

static uint32_t add_window(Window *window)
{
    uint32_t hwnd = win32_handle_new(HANDLE_WINDOW, window, free);
    g_windows = realloc(g_windows, (g_window_count + 1) * sizeof *g_windows);
    g_windows[g_window_count++] = hwnd;
    return hwnd;
}

static void remove_window(uint32_t hwnd)
{
    for (size_t i = 0; i < g_window_count; i++)
        if (g_windows[i] == hwnd)
            g_windows[i] = g_windows[--g_window_count];

    win32_handle_close(hwnd);
}

static bool in_full_screen(const Window *window)
{
    NSWindow *host = glfwGetCocoaWindow(window->host);
    return host.styleMask & NSWindowStyleMaskFullScreen;
}

static bool covers_monitor(int x, int y, int width, int height)
{
    int count;
    GLFWmonitor **monitors = glfwGetMonitors(&count);

    for (int i = 0; i < count; i++) {
        const GLFWvidmode *mode = glfwGetVideoMode(monitors[i]);
        int left, top;

        glfwGetMonitorPos(monitors[i], &left, &top);
        if (mode && x <= left && y <= top && x + width >= left + mode->width && y + height >= top + mode->height)
            return true;
    }

    return false;
}

// keep the frame in the visible part of its screen: below the menu bar and notch, clear of the dock
static NSRect placed_frame(const Window *window)
{
    NSWindow *host = glfwGetCocoaWindow(window->host);
    CGFloat primary = NSScreen.screens.firstObject.frame.size.height;
    NSRect frame = [host frameRectForContentRect:NSMakeRect(window->x, primary - window->y - window->height,
                                                            window->width, window->height)];
    NSScreen *screen = host.screen ?: NSScreen.mainScreen;

    for (NSScreen *candidate in NSScreen.screens)
        if (NSPointInRect(NSMakePoint(NSMidX(frame), NSMidY(frame)), candidate.frame))
            screen = candidate;

    NSRect visible = screen.visibleFrame;
    frame.size.width = MIN(frame.size.width, visible.size.width);
    frame.size.height = MIN(frame.size.height, visible.size.height);
    frame.origin.x = MIN(MAX(frame.origin.x, NSMinX(visible)), NSMaxX(visible) - frame.size.width);
    frame.origin.y = MIN(MAX(frame.origin.y, NSMinY(visible)), NSMaxY(visible) - frame.size.height);
    return frame;
}

static void place(Window *window)
{
    [glfwGetCocoaWindow(window->host) setFrame:placed_frame(window) display:YES];
    window->placed = false;
}

// the system sets the new size as the move starts and blends into what we draw, so the game lays
// out once for the destination: below the notch, or its old desktop place
static void going(Window *window, bool entering)
{
    NSWindow *host = glfwGetCocoaWindow(window->host);
    NSScreen *screen = host.screen ?: NSScreen.mainScreen;
    CGFloat primary = NSScreen.screens.firstObject.frame.size.height;
    NSRect content;

    if (entering) {
        content = screen.frame;
        content.size.height -= screen.safeAreaInsets.top;
    } else
        content = [host contentRectForFrameRect:window->desktop];

    glfw_window_going(window->host, (int)content.origin.x, (int)(primary - NSMaxY(content)), (int)content.size.width,
                      (int)content.size.height);
}

static void settle(Window *window)
{
    glfwSetWindowAttrib(window->host, GLFW_DECORATED, window->decorated);
    glfwSetWindowAttrib(window->host, GLFW_RESIZABLE, window->resizable);
    glfwSetWindowAttrib(window->host, GLFW_FLOATING, window->floating);

    if (window->placed)
        place(window);
}

// fullscreen moves animate, and what the game asks meanwhile happens at the end. a window shows
// with its first frame, already right
static void present(Window *window)
{
    if (window->moving || !window->showing || !window->framed)
        return;

    NSWindow *host = glfwGetCocoaWindow(window->host);
    bool full = in_full_screen(window);

    if (window->fullscreen && !full) {
        glfwSetWindowAttrib(window->host, GLFW_FLOATING, false);
        glfwSetWindowAttrib(window->host, GLFW_DECORATED, true);
        glfwSetWindowAttrib(window->host, GLFW_RESIZABLE, true);
        [host toggleFullScreen:nil];
    } else if (!window->fullscreen && full)
        [host toggleFullScreen:nil];
    else if (!window->fullscreen)
        settle(window);
}

// a window that starts fullscreen stays unseen until it fills its space
static void seen(Window *window)
{
    if (window->unseen) {
        NSWindow *host = glfwGetCocoaWindow(window->host);
        host.alphaValue = 1;
        window->unseen = false;
    }
}

static void arrived(Window *window)
{
    seen(window);
    window->moving = false;
    glfw_window_arrived(window->host);

    if (!window->fullscreen)
        settle(window);

    glfw_window_settled(window->host);
    present(window);
}

// a cancelled move only goes to the delegate (glfw's), so its class learns to pass it on
static Window *window_with(NSWindow *host)
{
    for (size_t i = 0; i < g_window_count; i++) {
        Window *window = window_of(g_windows[i]);
        if (window->host && glfwGetCocoaWindow(window->host) == host)
            return window;
    }

    return 0;
}

// we animate fullscreen ourselves: a frame per display refresh on the system's ease curve and
// duration, drawing at every size. appkit's default crossfade snapshots the landing before the game
// has drawn at that size, which looked broken. a new move stops the current one, and the end of a
// move sets where it lands
@interface Move : NSObject
@property(nonatomic) uint32_t hwnd;
@property(nonatomic) NSRect from, to;
@property(nonatomic) CFTimeInterval start, duration;
@property(nonatomic, strong) CADisplayLink *link;
@end

static double ease(double t)
{
    double low = 0, high = 1, s = t;

    for (int i = 0; i < 30; i++) {
        double x = 3 * (1 - s) * (1 - s) * s * 0.42 + 3 * (1 - s) * s * s * 0.58 + s * s * s;
        if (x < t)
            low = s;
        else
            high = s;
        s = (low + high) / 2;
    }

    return 3 * (1 - s) * s * s + s * s * s;
}

static NSRect between(NSRect from, NSRect to, double t)
{
    return NSMakeRect(from.origin.x + (to.origin.x - from.origin.x) * t, from.origin.y + (to.origin.y - from.origin.y) * t,
                      from.size.width + (to.size.width - from.size.width) * t,
                      from.size.height + (to.size.height - from.size.height) * t);
}

static void stop_move(Window *window, bool land)
{
    if (!window->move)
        return;

    Move *move = (__bridge_transfer Move *)window->move;
    window->move = 0;
    [move.link invalidate];

    if (land)
        [glfwGetCocoaWindow(window->host) setFrame:move.to display:YES];
}

@implementation Move
- (void)step:(CADisplayLink *)link
{
    Window *window = window_of(self.hwnd);
    double t = (link.targetTimestamp - self.start) / self.duration;

    if (!window || t >= 1) {
        if (window)
            stop_move(window, true);
        else
            [link invalidate];
        return;
    }

    [glfwGetCocoaWindow(window->host) setFrame:between(self.from, self.to, ease(t < 0 ? 0 : t)) display:YES];
}
@end

static uint32_t hwnd_of(const Window *window)
{
    for (size_t i = 0; i < g_window_count; i++)
        if (window_of(g_windows[i]) == window)
            return g_windows[i];

    return 0;
}

static void gave_up(id delegate, SEL selector, NSWindow *host)
{
    Window *window = window_with(host);
    if (window) {
        stop_move(window, false);
        window->animating = false;
        arrived(window);
    }
}

// with reduced motion keep the system's own transition
static bool animates(const Window *window, bool entering)
{
    return !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion &&
           (entering || !NSIsEmptyRect(window->desktop));
}

// fullscreen is the screen below the notch, like appkit places it
static NSRect full_frame(NSWindow *host)
{
    NSScreen *screen = host.screen ?: NSScreen.mainScreen;
    NSRect frame = screen.frame;
    frame.size.height = floor(frame.size.height - screen.safeAreaInsets.top);
    return frame;
}

// coming out: back where it was, or where the game put it, on a screen that still exists
static NSRect landing_frame(const Window *window)
{
    if (window->placed)
        return placed_frame(window);

    NSRect frame = window->desktop;

    for (NSScreen *screen in NSScreen.screens)
        if (NSIntersectsRect(frame, screen.visibleFrame))
            return frame;

    NSWindow *host = glfwGetCocoaWindow(window->host);
    NSRect visible = (host.screen ?: NSScreen.mainScreen).visibleFrame;
    frame.size.width = MIN(frame.size.width, visible.size.width);
    frame.size.height = MIN(frame.size.height, visible.size.height);
    frame.origin.x = NSMidX(visible) - frame.size.width / 2;
    frame.origin.y = NSMidY(visible) - frame.size.height / 2;
    return frame;
}

static void begin_move(NSWindow *host, NSRect from, NSRect to, NSTimeInterval duration)
{
    Window *window = window_with(host);

    if (!window)
        return;

    stop_move(window, false);

    Move *move = [Move new];
    move.hwnd = hwnd_of(window);
    move.from = from;
    move.to = to;
    move.start = CACurrentMediaTime();
    move.duration = duration > 0 ? duration : 0.01;
    move.link = [host displayLinkWithTarget:move selector:@selector(step:)];
    [move.link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    window->move = (__bridge_retained void *)move;
}

static NSArray *enter_windows(id delegate, SEL selector, NSWindow *host)
{
    Window *window = window_with(host);
    return window && animates(window, true) ? @[ host ] : nil;
}

static NSArray *exit_windows(id delegate, SEL selector, NSWindow *host)
{
    Window *window = window_with(host);
    return window && animates(window, false) ? @[ host ] : nil;
}

// setting the fullscreen style alone would make the window jump. one that was never seen is already
// there as its space slides in
static void enter_animation(id delegate, SEL selector, NSWindow *host, NSTimeInterval duration)
{
    Window *window = window_with(host);
    NSRect from = host.frame;

    host.styleMask |= NSWindowStyleMaskFullScreen;

    if (window && window->unseen) {
        [host setFrame:full_frame(host) display:YES];
        seen(window);
        return;
    }

    [host setFrame:from display:YES];
    begin_move(host, from, full_frame(host), duration);
}

static void exit_animation(id delegate, SEL selector, NSWindow *host, NSTimeInterval duration)
{
    Window *window = window_with(host);

    host.styleMask &= ~NSWindowStyleMaskFullScreen;
    if (window)
        begin_move(host, host.frame, landing_frame(window), duration);
}

static void hear_transitions(NSWindow *host)
{
    Class delegate = [host.delegate class];
    class_addMethod(delegate, @selector(windowDidFailToEnterFullScreen:), (IMP)gave_up, "v@:@");
    class_addMethod(delegate, @selector(windowDidFailToExitFullScreen:), (IMP)gave_up, "v@:@");
    class_addMethod(delegate, @selector(customWindowsToEnterFullScreenForWindow:), (IMP)enter_windows, "@@:@");
    class_addMethod(delegate, @selector(customWindowsToExitFullScreenForWindow:), (IMP)exit_windows, "@@:@");
    class_addMethod(delegate, @selector(window:startCustomAnimationToEnterFullScreenWithDuration:),
                    (IMP)enter_animation, "v@:@d");
    class_addMethod(delegate, @selector(window:startCustomAnimationToExitFullScreenWithDuration:), (IMP)exit_animation,
                    "v@:@d");
}

// a window that starts fullscreen goes straight to its own space, like one the system reopens there
static void reveal(Window *window)
{
    NSWindow *host = glfwGetCocoaWindow(window->host);

    if (window->fullscreen && !in_full_screen(window)) {
        host.alphaValue = 0;
        window->unseen = true;
    }

    glfwShowWindow(window->host);
    if (window->wants_focus)
        glfwFocusWindow(window->host);
    window->wants_focus = false;
    present(window);
}

void user32_window_show(uint32_t hwnd, bool show)
{
    Window *window = window_of(hwnd);
    bool before = window->showing;

    window->showing = show;
    if (!show)
        glfwHideWindow(window->host);
    else if (!before && window->framed)
        reveal(window);
}

// focusing shows a window, so one that isn't out yet gets focus as it shows
void user32_window_focus(uint32_t hwnd)
{
    Window *window = window_of(hwnd);

    if (window->showing && window->framed)
        glfwFocusWindow(window->host);
    else
        window->wants_focus = true;
}

void user32_window_framed(uint32_t hwnd)
{
    Window *window = window_of(hwnd);

    if (window && !window->framed) {
        window->framed = true;
        if (window->showing)
            reveal(window);
    }
}

// the desktop place, or where an unfinished move out of fullscreen was taking it
static NSRect desktop_frame(const Window *window)
{
    if (window->move)
        return ((__bridge Move *)window->move).to;

    NSWindow *host = glfwGetCocoaWindow(window->host);
    return host.frame;
}

// the green button and its shortcut ask the game to change its own setting
static void observe(uint32_t hwnd, NSNotificationName name, bool moving, bool entering)
{
    NSWindow *host = glfwGetCocoaWindow(window_of(hwnd)->host);
    NSMutableArray *observers = (__bridge NSMutableArray *)window_of(hwnd)->observers;

    [observers addObject:[NSNotificationCenter.defaultCenter addObserverForName:name
                                                                         object:host
                                                                          queue:nil
                                                                     usingBlock:^(NSNotification *notification) {
                                                                         Window *window = window_of(hwnd);
                                                                         if (!window)
                                                                             return;

                                                                         if (moving && window->fullscreen != entering)
                                                                             __atomic_store_n(&window->toggle, entering,
                                                                                              __ATOMIC_RELEASE);

                                                                         if (moving && entering)
                                                                             window->desktop = desktop_frame(window);

                                                                         window->moving = moving;
                                                                         stop_move(window, !moving);
                                                                         window->animating = moving && animates(window, entering);
                                                                         if (!moving)
                                                                             arrived(window);
                                                                         else if (!window->animating) {
                                                                             seen(window);
                                                                             going(window, entering);
                                                                         }
                                                                     }]];
}

uint32_t user32_window(GLFWwindow *host, uint32_t thread)
{
    Window *window = calloc(1, sizeof *window);
    *window = (Window){.host = host, .thread = thread, .listed = true, .toggle = -1};
    window->decorated = glfwGetWindowAttrib(host, GLFW_DECORATED);
    window->resizable = glfwGetWindowAttrib(host, GLFW_RESIZABLE);
    window->floating = glfwGetWindowAttrib(host, GLFW_FLOATING);
    window->observers = (__bridge_retained void *)[NSMutableArray array];

    uint32_t hwnd = add_window(window);
    hear_transitions(glfwGetCocoaWindow(host));
    observe(hwnd, NSWindowWillEnterFullScreenNotification, true, true);
    observe(hwnd, NSWindowDidEnterFullScreenNotification, false, true);
    observe(hwnd, NSWindowWillExitFullScreenNotification, true, false);
    observe(hwnd, NSWindowDidExitFullScreenNotification, false, false);
    return hwnd;
}

void user32_window_destroyed(uint32_t hwnd)
{
    Window *window = window_of(hwnd);

    if (window)
        stop_move(window, false);

    if (window && window->observers)
        for (id observer in (__bridge_transfer NSMutableArray *)window->observers)
            [NSNotificationCenter.defaultCenter removeObserver:observer];

    remove_window(hwnd);
}

// while animating out, the game follows the size
bool user32_window_moving(uint32_t hwnd)
{
    Window *window = window_of(hwnd);
    return window && window->moving && !window->animating;
}

int user32_window_toggle(uint32_t hwnd)
{
    Window *window = window_of(hwnd);
    return window ? __atomic_exchange_n(&window->toggle, -1, __ATOMIC_ACQ_REL) : -1;
}

// glfw's own placement: a position or a content size, the rest as last asked or as it is. leaving
// fullscreen the system puts the window back like for any app
void user32_window_place(uint32_t hwnd, int x, int y, int width, int height)
{
    Window *window = window_of(hwnd);
    int left, top, current_width, current_height;

    if (window->moving || in_full_screen(window))
        return;

    if (window->placed) {
        left = window->x, top = window->y, current_width = window->width, current_height = window->height;
    } else {
        glfwGetWindowPos(window->host, &left, &top);
        glfwGetWindowSize(window->host, &current_width, &current_height);
    }

    window->placed = true;
    window->x = x == INT32_MIN ? left : x;
    window->y = y == INT32_MIN ? top : y;
    window->width = width < 0 ? current_width : width;
    window->height = height < 0 ? current_height : height;

    if (!window->fullscreen)
        place(window);
}

// the content rect glfw gives without a monitor, or fullscreen on one
void user32_window_monitor(uint32_t hwnd, bool monitor, int x, int y, int width, int height)
{
    Window *window = window_of(hwnd);

    window->fullscreen = monitor || covers_monitor(x, y, width, height);
    if (!window->fullscreen && !window->moving && !in_full_screen(window)) {
        window->placed = true;
        window->x = x, window->y = y, window->width = width, window->height = height;
    }

    present(window);
}

static void apply(Window *window, int attribute, bool value)
{
    if (!window->fullscreen && !window->moving && !in_full_screen(window))
        glfwSetWindowAttrib(window->host, attribute, value);
}

void user32_window_decorated(uint32_t hwnd, bool decorated)
{
    Window *window = window_of(hwnd);
    window->decorated = decorated;
    apply(window, GLFW_DECORATED, decorated);
}

void user32_window_resizable(uint32_t hwnd, bool resizable)
{
    Window *window = window_of(hwnd);
    window->resizable = resizable;
    apply(window, GLFW_RESIZABLE, resizable);
}

void user32_window_floating(uint32_t hwnd, bool floating)
{
    Window *window = window_of(hwnd);
    window->floating = floating;
    apply(window, GLFW_FLOATING, floating);
}

// the style as the win32 platform would make it, keeping bits the host can't show
static uint32_t style_of(const Window *window)
{
    if (!window->host)
        return window->style;

    uint32_t style = WS_CLIPSIBLINGS | WS_CLIPCHILDREN | (window->style & WS_MAXIMIZEBOX);

    if (window->fullscreen || !window->decorated)
        style |= WS_POPUP;
    else
        style |= WS_SYSMENU | WS_MINIMIZEBOX | WS_CAPTION | (window->resizable ? WS_THICKFRAME : 0);

    __block bool visible;
    win32_main(^{ visible = glfwGetWindowAttrib(window->host, GLFW_VISIBLE); });
    return style | (visible ? WS_VISIBLE : 0);
}

static uint32_t extended_style_of(const Window *window)
{
    return window->host && window->floating ? WS_EX_APPWINDOW | WS_EX_TOPMOST : WS_EX_APPWINDOW;
}

static uint32_t get_window_long(Cpu *c, uint32_t hwnd, int32_t index)
{
    Window *window = window_of(hwnd);

    if (!window)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    return index == GWL_STYLE ? style_of(window) : index == GWL_EXSTYLE ? extended_style_of(window) : 0;
}

// a new style toggles the frame and resizing
static uint32_t set_window_long(Cpu *c, uint32_t hwnd, int32_t index, uint32_t value)
{
    Window *window = window_of(hwnd);

    if (!window)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    uint32_t previous = get_window_long(c, hwnd, index);

    if (index == GWL_STYLE) {
        window->style = value;

        if (window->host)
            win32_main(^{
                user32_window_decorated(hwnd, (value & WS_CAPTION) == WS_CAPTION);
                user32_window_resizable(hwnd, (value & WS_THICKFRAME) != 0);
            });
    }

    if (index == GWL_EXSTYLE && window->host)
        win32_main(^{ user32_window_floating(hwnd, (value & WS_EX_TOPMOST) != 0); });

    return previous;
}

STDCALL(user32, GetWindowLongA, uint32_t hwnd, int32_t index) { return get_window_long(c, hwnd, index); }
STDCALL(user32, SetWindowLongA, uint32_t hwnd, int32_t index, uint32_t value) { return set_window_long(c, hwnd, index, value); }

// win32's window rect includes the frame, glfw's doesn't
static void place_as_asked(Window *window, uint32_t hwnd, int32_t after, int32_t x, int32_t y, int32_t width,
                           int32_t height, uint32_t flags);

STDCALL(user32, SetWindowPos, uint32_t hwnd, int32_t after, int32_t x, int32_t y, int32_t width, int32_t height,
        uint32_t flags)
{
    Window *window = window_of(hwnd);

    if (!window)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    if (!window->host)
        return 1;

    win32_main(^{ place_as_asked(window, hwnd, after, x, y, width, height, flags); });
    return 1;
}

static void place_as_asked(Window *window, uint32_t hwnd, int32_t after, int32_t x, int32_t y, int32_t width,
                           int32_t height, uint32_t flags)
{
    if (!(flags & SWP_NOZORDER) && (after == HWND_TOPMOST || after == HWND_NOTOPMOST))
        user32_window_floating(hwnd, after == HWND_TOPMOST);

    if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) == (SWP_NOMOVE | SWP_NOSIZE))
        return;

    // a captioned window's frame as macos draws it: title bar on top
    int top = 0, content_x, content_y, content_width, content_height;
    if (window->decorated) {
        NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        top = (int)[NSWindow frameRectForContentRect:NSMakeRect(0, 0, 100, 100) styleMask:mask].size.height - 100;
    }

    glfwGetWindowPos(window->host, &content_x, &content_y);
    glfwGetWindowSize(window->host, &content_width, &content_height);

    int frame_x = flags & SWP_NOMOVE ? content_x : x, frame_y = flags & SWP_NOMOVE ? content_y - top : y;
    int frame_width = flags & SWP_NOSIZE ? content_width : width;
    int frame_height = flags & SWP_NOSIZE ? content_height + top : height;

    window->fullscreen = covers_monitor(frame_x, frame_y, frame_width, frame_height);
    if (!window->fullscreen && !window->moving && !in_full_screen(window)) {
        window->placed = true;
        window->x = frame_x, window->y = frame_y + top;
        window->width = frame_width, window->height = frame_height - top;
    }

    present(window);
}

// the app icon is the bundle's; windows have none of their own
STDCALL(user32, LoadIconA, uint32_t instance, uint32_t name) { return win32_handle_new(HANDLE_ICON, 0, 0); }

STDCALL(user32, LoadImageA, uint32_t instance, uint32_t name, uint32_t type, int32_t width, int32_t height,
        uint32_t flags)
{
    return win32_handle_new(HANDLE_ICON, 0, 0);
}

STDCALL(user32, SetClassLongA, uint32_t hwnd, int32_t index, uint32_t value)
{
    return window_of(hwnd) ? 0 : failed(c, ERROR_INVALID_WINDOW_HANDLE);
}

static uint32_t deliver(Cpu *c, uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam)
{
    Window *window = window_of(hwnd);

    if (!window || !window->procedure)
        return 0;

    const uint32_t args[] = {hwnd, message, wparam, lparam};
    return win32_call(c, window->procedure, 0, false, 4, args);
}

STDCALL(user32, SendMessageA, uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam)
{
    return message == WM_SETICON ? 0 : deliver(c, hwnd, message, wparam, lparam);
}

// the game only asks if the window responds, and it always does
STDCALL(user32, SendMessageTimeoutA, uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam, uint32_t flags,
        uint32_t timeout, uint32_t result)
{
    if (!window_of(hwnd))
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    if (result)
        st32(result, deliver(c, hwnd, message, wparam, lparam));

    return 1;
}

STDCALL(user32, GetActiveWindow)
{
    __block uint32_t active = 0;

    win32_main(^{
        for (size_t i = 0; i < g_window_count && !active; i++) {
            Window *window = window_of(g_windows[i]);
            if (window->host && glfwGetWindowAttrib(window->host, GLFW_FOCUSED))
                active = g_windows[i];
        }
    });

    return active;
}

STDCALL(user32, IsWindow, uint32_t hwnd) { return window_of(hwnd) != 0; }

STDCALL(user32, IsWindowVisible, uint32_t hwnd)
{
    Window *window = window_of(hwnd);
    __block bool visible = false;

    if (window && window->host)
        win32_main(^{ visible = glfwGetWindowAttrib(window->host, GLFW_VISIBLE); });

    return visible;
}

// top-level windows until the callback says stop; no message-only or child windows
STDCALL(user32, EnumWindows, uint32_t callback, uint32_t value)
{
    size_t count = g_window_count;
    uint32_t *windows = malloc(count * sizeof *windows);
    memcpy(windows, g_windows, count * sizeof *windows);

    for (size_t i = 0; i < count; i++) {
        const uint32_t args[] = {windows[i], value};

        if (window_of(windows[i]) && window_of(windows[i])->listed && !win32_call(c, callback, 0, false, 2, args))
            break;
    }

    free(windows);
    return 1;
}

STDCALL(user32, GetWindowThreadProcessId, uint32_t hwnd, uint32_t process)
{
    Window *window = window_of(hwnd);

    if (!window)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    if (process)
        st32(process, ld32(c->fs + TEB_PROCESS_ID));

    return window->thread;
}

STDCALL(user32, GetAncestor, uint32_t hwnd, uint32_t flags) { return window_of(hwnd) ? hwnd : 0; }
STDCALL(user32, GetLastActivePopup, uint32_t hwnd) { return hwnd; }

// TITLEBARINFO: size, rect, six states (the first says whether there's a title bar)
STDCALL(user32, GetTitleBarInfo, uint32_t hwnd, uint32_t info)
{
    Window *window = window_of(hwnd);

    if (!window)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    memset(text(info + 4), 0, 40);
    st32(info + 20, style_of(window) & WS_CAPTION ? 0 : 0x8000);
    return 1;
}

// SM_CX/CYSCREEN: the primary monitor in glfw's units; icon sizes too
STDCALL(user32, GetSystemMetrics, int32_t index)
{
    __block int width = 0, height = 0;

    if (index == 0 || index == 1)
        win32_main(^{
            const GLFWvidmode *mode = glfwGetPrimaryMonitor() ? glfwGetVideoMode(glfwGetPrimaryMonitor()) : 0;
            if (mode)
                width = mode->width, height = mode->height;
        });

    switch (index) {
    case 0:
        return (uint32_t)width;
    case 1:
        return (uint32_t)height;
    case 11:
    case 12:
        return 32;
    case 49:
    case 50:
        return 16;
    default:
        return 0;
    }
}

// MB_OK, MB_OKCANCEL, MB_YESNOCANCEL and MB_YESNO as a native alert
STDCALL(user32, MessageBoxA, uint32_t owner, uint32_t message, uint32_t caption, uint32_t type)
{
    static const struct {
        const char *titles[3];
        uint32_t results[3];
    } sets[] = {
        {{"OK"}, {1}},
        {{"OK", "Cancel"}, {1, 2}},
        {{"Abort", "Retry", "Ignore"}, {3, 4, 5}},
        {{"Yes", "No", "Cancel"}, {6, 7, 2}},
        {{"Yes", "No"}, {6, 7}},
        {{"Retry", "Cancel"}, {4, 2}},
    };
    uint32_t buttons = type & 0xf;
    const typeof(sets[0]) *set = &sets[buttons < 6 ? buttons : 0];
    NSString *title = caption ? @(text(caption)) : @"Error", *body = message ? @(text(message)) : @"";
    __block NSModalResponse response;

    rt_leave();

    win32_main(^{
        NSAlert *alert = [NSAlert new];
        alert.messageText = title;
        alert.informativeText = body;
        alert.alertStyle = (type & 0xf0) == 0x10 ? NSAlertStyleCritical : NSAlertStyleWarning;

        for (int i = 0; i < 3 && set->titles[i]; i++)
            [alert addButtonWithTitle:@(set->titles[i])];

        response = [alert runModal];
    });

    rt_enter();
    return set->results[response - NSAlertFirstButtonReturn];
}

// CF_TEXT in a block that stays the clipboard's
static uint32_t g_clipboard;

STDCALL(user32, OpenClipboard, uint32_t owner) { return 1; }
STDCALL(user32, CloseClipboard) { return 1; }

STDCALL(user32, GetClipboardData, uint32_t format)
{
    __block NSString *string;
    win32_main(^{ string = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString]; });

    rt_free(g_clipboard);
    g_clipboard = format == 1 && string ? rt_strdup(string.UTF8String) : 0;
    return g_clipboard;
}

// command on a mac does what control does on windows, paste included
STDCALL(user32, GetKeyState, int32_t key)
{
    NSEventModifierFlags flags = NSEvent.modifierFlags;
    bool down = key == 0x10   ? flags & NSEventModifierFlagShift
              : key == 0x11 ? flags & (NSEventModifierFlagControl | NSEventModifierFlagCommand)
              : key == 0x12 ? flags & NSEventModifierFlagOption
              : key == 0x14 ? flags & NSEventModifierFlagCapsLock
                            : false;

    return key == 0x14 ? (down ? 1u : 0u) : down ? 0xffff8000u : 0;
}

// SendInput releases the control key windows adds to altgr; a mac never adds it
STDCALL(user32, SendInput, uint32_t count, uint32_t inputs, int32_t size) { return count; }

STDCALL(user32, ChangeWindowMessageFilterEx, uint32_t hwnd, uint32_t message, uint32_t action, uint32_t filter) { return 1; }

// WNDCLASSEXA: size, style, wndproc; name at 40
STDCALL(user32, RegisterClassExA, uint32_t info)
{
    g_classes = realloc(g_classes, (g_class_count + 1) * sizeof *g_classes);
    g_classes[g_class_count++] = (WindowClass){strdup(text(ld32(info + 40))), ld32(info + 8)};
    return 0xc000 + (uint32_t)g_class_count;
}

STDCALL(user32, UnregisterClassA, uint32_t name, uint32_t instance) { return 1; }

static const WindowClass *class_named(uint32_t name)
{
    for (size_t i = 0; i < g_class_count; i++)
        if (name < 0x10000 ? 0xc000 + i + 1 == name : !strcasecmp(g_classes[i].name, text(name)))
            return &g_classes[i];

    return 0;
}

// create, then send WM_NCCREATE and WM_CREATE with the CREATESTRUCT
STDCALL(user32, CreateWindowExA, uint32_t extended, uint32_t class_name, uint32_t name, uint32_t style, int32_t x,
        int32_t y, int32_t width, int32_t height, uint32_t parent, uint32_t menu, uint32_t instance, uint32_t param)
{
    const WindowClass *found = class_named(class_name);

    if (!found) {
        set_last_error(c, 1407);
        return 0;
    }

    Window *window = calloc(1, sizeof *window);
    *window = (Window){.procedure = found->procedure, .style = style, .thread = ld32(c->fs + TEB_THREAD_ID),
                       .listed = parent == 0};
    uint32_t hwnd = add_window(window);

    uint32_t create = rt_calloc(1, 48);
    const uint32_t fields[] = {param, instance, menu, parent, (uint32_t)height, (uint32_t)width, (uint32_t)y,
                               (uint32_t)x, style, name, class_name, extended};
    for (uint32_t i = 0; i < 12; i++)
        st32(create + 4 * i, fields[i]);

    bool made = deliver(c, hwnd, WM_NCCREATE, 0, create) && (int32_t)deliver(c, hwnd, WM_CREATE, 0, create) != -1;
    rt_free(create);

    if (!made) {
        remove_window(hwnd);
        return 0;
    }

    return hwnd;
}

STDCALL(user32, DestroyWindow, uint32_t hwnd)
{
    if (!window_of(hwnd))
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    deliver(c, hwnd, WM_DESTROY, 0, 0);
    deliver(c, hwnd, WM_NCDESTROY, 0, 0);
    remove_window(hwnd);
    return 1;
}

STDCALL(user32, DefWindowProcA, uint32_t hwnd, uint32_t message, uint32_t wparam, uint32_t lparam)
{
    return message == WM_NCCREATE;
}

// GUID_DEVINTERFACE_HID
static const uint8_t hid_class[16] = {0xb2, 0x55, 0x1e, 0x4d, 0x6f, 0xf1, 0xcf, 0x11,
                                      0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30};

typedef struct Registration {
    uint32_t handle, window, thread;
} Registration;

typedef struct Change {
    uint32_t window, thread;
    bool arrived;
    char *path;
} Change;

static pthread_mutex_t g_changes_lock = PTHREAD_MUTEX_INITIALIZER;
static Registration *g_registrations;
static size_t g_registration_count;
static Change *g_changes;
static size_t g_change_count;

void user32_device_changed(bool arrived, const char *path)
{
    pthread_mutex_lock(&g_changes_lock);

    for (size_t i = 0; i < g_registration_count; i++) {
        g_changes = realloc(g_changes, (g_change_count + 1) * sizeof *g_changes);
        g_changes[g_change_count++] =
            (Change){g_registrations[i].window, g_registrations[i].thread, arrived, strdup(path)};
    }

    pthread_mutex_unlock(&g_changes_lock);
    rt_wake();
}

// DEV_BROADCAST_DEVICEINTERFACE_A: size, type, reserved, class guid, path
static void deliver_changes(Cpu *c)
{
    uint32_t thread = ld32(c->fs + TEB_THREAD_ID);

    for (;;) {
        Change change = {0};

        pthread_mutex_lock(&g_changes_lock);
        for (size_t i = 0; i < g_change_count; i++)
            if (g_changes[i].thread == thread) {
                change = g_changes[i];
                memmove(&g_changes[i], &g_changes[i + 1], (--g_change_count - i) * sizeof *g_changes);
                break;
            }
        pthread_mutex_unlock(&g_changes_lock);

        if (!change.path)
            return;

        uint32_t size = 28 + (uint32_t)strlen(change.path) + 1;
        uint32_t broadcast = rt_calloc(1, size);

        st32(broadcast, size);
        st32(broadcast + 4, DBT_DEVTYP_DEVICEINTERFACE);
        memcpy(text(broadcast + 12), hid_class, 16);
        strcpy(text(broadcast + 28), change.path);
        deliver(c, change.window, WM_DEVICECHANGE, change.arrived ? DBT_DEVICEARRIVAL : DBT_DEVICEREMOVECOMPLETE,
                broadcast);

        rt_free(broadcast);
        free(change.path);
    }
}

STDCALL(user32, PeekMessageA, uint32_t message, uint32_t hwnd, uint32_t first, uint32_t last, uint32_t remove)
{
    deliver_changes(c);
    return 0;
}

STDCALL(user32, GetMessageA, uint32_t message, uint32_t hwnd, uint32_t first, uint32_t last)
{
    for (;;) {
        deliver_changes(c);
        rt_wait(RT_FOREVER);
    }
}

STDCALL(user32, TranslateMessage, uint32_t message) { return 0; }

STDCALL(user32, DispatchMessageA, uint32_t message)
{
    return deliver(c, ld32(message), ld32(message + 4), ld32(message + 8), ld32(message + 12));
}

static void unregister(void *object)
{
    uint32_t handle = (uint32_t)(uintptr_t)object;

    pthread_mutex_lock(&g_changes_lock);
    for (size_t i = 0; i < g_registration_count; i++)
        if (g_registrations[i].handle == handle)
            g_registrations[i--] = g_registrations[--g_registration_count];
    pthread_mutex_unlock(&g_changes_lock);
}

// only hid interfaces come and go here
STDCALL(user32, RegisterDeviceNotificationA, uint32_t recipient, uint32_t filter, uint32_t flags)
{
    Window *window = window_of(recipient);

    if (!window || flags & 1)
        return failed(c, ERROR_INVALID_WINDOW_HANDLE);

    static uint32_t next;
    uint32_t key = ++next;
    uint32_t handle = win32_handle_new(HANDLE_NOTIFICATION, (void *)(uintptr_t)key, unregister);
    bool interfaces = ld32(filter + 4) == DBT_DEVTYP_DEVICEINTERFACE;

    if (interfaces && (flags & DEVICE_NOTIFY_ALL_INTERFACE_CLASSES || !memcmp(text(filter + 12), hid_class, 16))) {
        pthread_mutex_lock(&g_changes_lock);
        g_registrations = realloc(g_registrations, (g_registration_count + 1) * sizeof *g_registrations);
        g_registrations[g_registration_count++] = (Registration){key, recipient, window->thread};
        pthread_mutex_unlock(&g_changes_lock);
    }

    return handle;
}

STDCALL(user32, UnregisterDeviceNotification, uint32_t notification) { return win32_handle_close(notification); }

// raw input lists the pads as hid devices, each with its own handle
enum { RAW_HANDLES = 0x10000, RIM_TYPEHID = 2, RIDI_DEVICENAME = 0x20000007, RIDI_DEVICEINFO = 0x2000000b };

static bool raw_device(uint32_t handle, GamepadInfo *found)
{
    GamepadInfo list[16];
    size_t count = gamepads_list(list, 16);

    for (size_t i = 0; i < count; i++)
        if (RAW_HANDLES + list[i].id == handle) {
            *found = list[i];
            return true;
        }

    return false;
}

STDCALL(user32, GetRawInputDeviceList, uint32_t list, uint32_t count, uint32_t size)
{
    GamepadInfo devices[16];
    uint32_t total = (uint32_t)gamepads_list(devices, 16);

    if (size != 8) {
        set_last_error(c, 87);
        return (uint32_t)-1;
    }

    if (!list) {
        st32(count, total);
        return 0;
    }

    if (ld32(count) < total) {
        st32(count, total);
        set_last_error(c, 122);
        return (uint32_t)-1;
    }

    for (uint32_t i = 0; i < total; i++) {
        st32(list + 8 * i, RAW_HANDLES + devices[i].id);
        st32(list + 8 * i + 4, RIM_TYPEHID);
    }

    return total;
}

// RID_DEVICE_INFO for a hid: size, type, vendor, product, version, usage page, usage
STDCALL(user32, GetRawInputDeviceInfoA, uint32_t handle, uint32_t command, uint32_t data, uint32_t size)
{
    GamepadInfo info;
    char path[256];

    if (!raw_device(handle, &info)) {
        set_last_error(c, 6);
        return (uint32_t)-1;
    }

    if (command != RIDI_DEVICENAME && command != RIDI_DEVICEINFO)
        rt_fatal("user32 GetRawInputDeviceInfoA command 0x%x is not implemented", command);

    gamepad_path(&info, path, sizeof path);
    uint32_t needed = command == RIDI_DEVICENAME ? (uint32_t)strlen(path) + 1 : 32;

    if (!data) {
        st32(size, needed);
        return 0;
    }

    if (ld32(size) < needed) {
        st32(size, needed);
        set_last_error(c, 122);
        return (uint32_t)-1;
    }

    if (command == RIDI_DEVICENAME) {
        memcpy(text(data), path, needed);
        return needed;
    }

    memset(text(data), 0, 32);
    st32(data, 32);
    st32(data + 4, RIM_TYPEHID);
    st32(data + 8, info.vendor);
    st32(data + 12, info.product);
    st32(data + 16, info.version);
    st16(data + 20, 1);
    st16(data + 22, 5);
    return 32;
}
