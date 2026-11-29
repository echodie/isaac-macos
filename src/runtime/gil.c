#include <errno.h>
#include <pthread.h>
#include <time.h>

#include "runtime.h"

// x86 orders memory stricter than arm and the game relies on it, so only one thread runs guest code
// at a time. blocking host calls hand the turn over; a thread that waited a whole slice asks for it
// at the next safepoint, a spinning one gives it right away
#define TIME_SLICE 2000000

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_turn = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_change = PTHREAD_COND_INITIALIZER;
static uint64_t g_next, g_serving;

uint32_t rt_waiting, rt_asking;

static _Thread_local uint64_t t_turn_wait;

static void take(void)
{
    uint64_t ticket = g_next++, start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    __atomic_fetch_add(&rt_waiting, 1, __ATOMIC_RELAXED);

    while (ticket != g_serving)
        if (pthread_cond_timedwait_relative_np(&g_turn, &g_lock, &(struct timespec){0, TIME_SLICE}) == ETIMEDOUT)
            __atomic_store_n(&rt_asking, 1, __ATOMIC_RELAXED);

    __atomic_fetch_sub(&rt_waiting, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&rt_asking, 0, __ATOMIC_RELAXED);
    t_turn_wait += clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
}

uint64_t rt_turn_wait(void) { return t_turn_wait; }

static void hand_over(void)
{
    g_serving++;
    pthread_cond_broadcast(&g_turn);
}

void rt_enter(void)
{
    pthread_mutex_lock(&g_lock);
    take();
    pthread_mutex_unlock(&g_lock);
    rt_thread_arrive();
}

void rt_leave(void)
{
    pthread_mutex_lock(&g_lock);
    hand_over();
    pthread_mutex_unlock(&g_lock);
}

void rt_yield(void)
{
    rt_leave();
    rt_enter();
}

// hands the turn over until rt_wake or the timeout; callers re-check what they wait for
void rt_wait(uint64_t nanoseconds)
{
    pthread_mutex_lock(&g_lock);
    hand_over();

    if (nanoseconds == RT_FOREVER)
        pthread_cond_wait(&g_change, &g_lock);
    else
        pthread_cond_timedwait_relative_np(&g_change, &g_lock,
            &(struct timespec){(time_t)(nanoseconds / 1000000000), (long)(nanoseconds % 1000000000)});

    take();
    pthread_mutex_unlock(&g_lock);
    rt_thread_arrive();
}

void rt_wake(void)
{
    pthread_mutex_lock(&g_lock);
    pthread_cond_broadcast(&g_change);
    pthread_mutex_unlock(&g_lock);
}
