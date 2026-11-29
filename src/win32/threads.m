#import <AppKit/AppKit.h>

#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "gamepads.h"
#include "threads.h"
#include "win32.h"

enum { GAME_STACK = 64u << 20 };

static pthread_t g_game;
static bool g_started;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_waiting = PTHREAD_COND_INITIALIZER;
static NSMutableArray *g_work;
static bool g_woken;
static pthread_mutex_t g_starting = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_started_window_system = PTHREAD_COND_INITIALIZER;
static bool g_window_system;

static bool win32_on_game_thread(void) { return g_started && pthread_equal(pthread_self(), g_game); }

// main brings up the window system while the game starts; calls into it wait until it's up
static void wait_for_window_system(void)
{
    pthread_mutex_lock(&g_starting);
    while (!g_window_system)
        pthread_cond_wait(&g_started_window_system, &g_starting);
    pthread_mutex_unlock(&g_starting);
}

void win32_main(void (^work)(void))
{
    if (pthread_main_np())
        work();
    else {
        wait_for_window_system();
        dispatch_sync(dispatch_get_main_queue(), work);
    }
}

void win32_main_later(void (^work)(void))
{
    if (pthread_main_np())
        work();
    else {
        wait_for_window_system();
        dispatch_async(dispatch_get_main_queue(), work);
    }
}

void win32_game(void (^work)(void))
{
    if (win32_on_game_thread()) {
        work();
        return;
    }

    pthread_mutex_lock(&g_lock);
    [g_work addObject:[work copy]];
    pthread_cond_signal(&g_waiting);
    pthread_mutex_unlock(&g_lock);
}

void win32_game_events(void)
{
    for (;;) {
        pthread_mutex_lock(&g_lock);
        NSArray *work = g_work.count ? [g_work copy] : nil;
        [g_work removeAllObjects];
        g_woken = false;
        pthread_mutex_unlock(&g_lock);

        if (!work)
            return;

        @autoreleasepool {
            for (void (^each)(void) in work)
                each();
        }
    }
}

void win32_game_wait(double timeout)
{
    rt_leave();
    pthread_mutex_lock(&g_lock);

    if (!g_work.count && !g_woken) {
        if (timeout < 0)
            pthread_cond_wait(&g_waiting, &g_lock);
        else {
            struct timespec wait = {(time_t)timeout, (long)((timeout - (double)(time_t)timeout) * 1e9)};
            pthread_cond_timedwait_relative_np(&g_waiting, &g_lock, &wait);
        }
    }

    pthread_mutex_unlock(&g_lock);
    rt_enter();
    win32_game_events();
}

void win32_game_wake(void)
{
    pthread_mutex_lock(&g_lock);
    g_woken = true;
    pthread_cond_signal(&g_waiting);
    pthread_mutex_unlock(&g_lock);
}

static void *game_main(void *entry)
{
    g_game = pthread_self();
    pthread_setname_np("game");
    exit(((int (*)(void))entry)());
}

int win32_run(int (*game)(void))
{
    g_work = [NSMutableArray array];
    gamepads_start();

    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, GAME_STACK);
    pthread_attr_set_qos_class_np(&attributes, QOS_CLASS_USER_INTERACTIVE, 0);

    g_started = true;
    if (pthread_create(&g_game, &attributes, game_main, (void *)game))
        rt_fatal("the game's thread failed to start");

    if (!glfw_start())
        rt_fatal("the window system failed to start");

    for (NSNotificationName name in @[ NSApplicationDidBecomeActiveNotification, NSApplicationDidResignActiveNotification ])
        [NSNotificationCenter.defaultCenter addObserverForName:name
                                                        object:NSApp
                                                         queue:nil
                                                    usingBlock:^(NSNotification *notification) {
                                                        gamepads_set_active(NSApp.isActive);
                                                    }];
    gamepads_set_active(NSApp.isActive);

    pthread_mutex_lock(&g_starting);
    g_window_system = true;
    pthread_cond_broadcast(&g_started_window_system);
    pthread_mutex_unlock(&g_starting);

    [NSApp run];
    return 0;
}
