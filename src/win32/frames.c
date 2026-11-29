#include <os/signpost.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "frames.h"
#include "runtime.h"

// where each presented frame's time goes: the presenting thread's cpu, presenting, and waiting for
// other guest threads' turns; what's left it spent blocked elsewhere. slow frames are logged as they
// happen and the cpu once a minute against the 60 fps the game runs at. frames are signpost
// intervals among instruments' points of interest
enum { KEPT = 1 << 14 };

static const uint64_t SLOW = 50000000, MINUTE = 60000000000;
static const double BUDGET = 1000.0 / 60;

static os_log_t g_log;
static os_signpost_id_t g_frame;
static uint64_t g_begin, g_cpu, g_waited, g_minute, g_cpu_total;
static uint32_t g_cpus[KEPT];
static size_t g_count, g_slow;

static double ms(uint64_t ns) { return (double)ns / 1e6; }

static int ascending(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static void summarize(uint64_t elapsed)
{
    size_t kept = g_count < KEPT ? g_count : KEPT;

    qsort(g_cpus, kept, sizeof *g_cpus, ascending);
    fprintf(stderr, "isaac: %zu frames in %.0f s, cpu %.1f ms avg, %.1f ms p99, %.1f ms max of %.1f ms, %zu slow\n",
            g_count, (double)elapsed / 1e9, ms(g_cpu_total) / (double)g_count, g_cpus[kept * 99 / 100] / 1e3,
            g_cpus[kept - 1] / 1e3, BUDGET, g_slow);

    g_count = g_slow = 0;
    g_cpu_total = 0;
}

void frames_presented(uint64_t presenting)
{
    uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), cpu = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
    uint64_t waited = rt_turn_wait();

    if (!g_log) {
        g_log = os_log_create("com.echodie.isaac", OS_LOG_CATEGORY_POINTS_OF_INTEREST);
        g_minute = now;
    } else {
        uint64_t wall = now - g_begin, spent = cpu - g_cpu;

        os_signpost_interval_end(g_log, g_frame, "frame");

        if (g_count < KEPT)
            g_cpus[g_count] = (uint32_t)(spent / 1000);
        g_count++;
        g_cpu_total += spent;

        if (wall > SLOW) {
            g_slow++;
            fprintf(stderr, "isaac: slow frame %.0f ms: %.1f ms cpu, %.1f ms presenting, %.1f ms waiting for a turn\n", ms(wall),
                    ms(spent), ms(presenting), ms(waited - g_waited));
        }

        if (now - g_minute >= MINUTE) {
            summarize(now - g_minute);
            g_minute = now;
        }
    }

    g_begin = now;
    g_cpu = cpu;
    g_waited = waited;
    g_frame = os_signpost_id_generate(g_log);
    os_signpost_interval_begin(g_log, g_frame, "frame");
}
