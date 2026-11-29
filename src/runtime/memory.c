#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "runtime.h"

// guest memory works like windows: 64k granules from 64k up, 4k pages reserved or committed. a host
// 16k page stays mapped while any guest page in it is committed
#define PAGE_SHIFT 12
#define GRANULE_SHIFT 16
#define PAGES (1u << (32 - PAGE_SHIFT))
#define GRANULES (1u << (32 - GRANULE_SHIFT))
#define USABLE (GRANULES - 1)
#define PAGES_PER_GRANULE (1u << (GRANULE_SHIFT - PAGE_SHIFT))

typedef struct Allocation {
    uint16_t granules, protect;
    bool image;
} Allocation;

static uint16_t g_owner[GRANULES];
static Allocation g_allocations[GRANULES];
static uint16_t g_protect[PAGES];
static uint8_t *g_host;
static unsigned g_host_shift;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

void rt_memory_init(void)
{
    void *window = mmap((void *)GUEST_BASE, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);

    if (window != (void *)GUEST_BASE)
        rt_fatal("the guest window at 0x%llx is taken", GUEST_BASE);

    g_host_shift = (unsigned)__builtin_ctz((unsigned)getpagesize());
    g_host = calloc(1u << (32 - g_host_shift), 1);
}

static uint32_t page_of(uint32_t va) { return va >> PAGE_SHIFT; }

static bool host_mapped(uint32_t page) { return g_host[page >> (g_host_shift - PAGE_SHIFT)]; }

static void remap(uint32_t first, uint32_t last)
{
    unsigned per_host = g_host_shift - PAGE_SHIFT;

    for (uint32_t host = first >> per_host; host <= last >> per_host; host++) {
        uint32_t start = host << per_host;
        bool used = false;

        for (uint32_t page = start; page < start + (1u << per_host); page++)
            used |= g_protect[page] != 0;

        if (used == g_host[host])
            continue;

        void *at = (void *)GUEST((uint64_t)host << g_host_shift);
        size_t size = 1ul << g_host_shift;

        if (used ? mprotect(at, size, PROT_READ | PROT_WRITE) != 0
                 : mmap(at, size, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_FIXED | MAP_NORESERVE, -1, 0) == MAP_FAILED)
            rt_fatal("the host could not map guest 0x%08llx", (unsigned long long)host << g_host_shift);

        g_host[host] = used;
    }
}

static bool range_free(uint32_t granule, uint32_t count)
{
    for (uint32_t i = granule; i < granule + count; i++)
        if (i < 1 || i >= USABLE || g_owner[i])
            return false;

    return true;
}

uint32_t rt_reserve(uint32_t va, uint32_t size, uint16_t protect, bool image, bool top_down)
{
    uint32_t count = (uint32_t)(((uint64_t)size + (1u << GRANULE_SHIFT) - 1) >> GRANULE_SHIFT);
    uint32_t found = 0;

    if (!count || count >= USABLE)
        return 0;

    pthread_mutex_lock(&g_lock);

    if (va) {
        uint32_t granule = va >> GRANULE_SHIFT;
        found = range_free(granule, count) ? granule : 0;
    } else if (top_down) {
        for (uint32_t granule = USABLE - count; granule >= 1 && !found; granule--)
            found = range_free(granule, count) ? granule : 0;
    } else {
        for (uint32_t granule = 1; granule + count <= USABLE && !found; granule++)
            found = range_free(granule, count) ? granule : 0;
    }

    if (found) {
        for (uint32_t i = found; i < found + count; i++)
            g_owner[i] = (uint16_t)found;
        g_allocations[found] = (Allocation){(uint16_t)count, protect, image};
    }

    pthread_mutex_unlock(&g_lock);
    return found << GRANULE_SHIFT;
}

// fresh commits read as zero even when their host page already held other committed bytes
bool rt_commit(uint32_t va, uint32_t size, uint16_t protect)
{
    uint32_t first = page_of(va), last = page_of(va + size - 1);

    if (!size || last < first)
        return false;

    pthread_mutex_lock(&g_lock);
    uint16_t owner = g_owner[va >> GRANULE_SHIFT];
    bool inside = owner != 0;

    for (uint32_t page = first; page <= last && inside; page++)
        inside = g_owner[page / PAGES_PER_GRANULE] == owner;

    if (inside) {
        for (uint32_t page = first; page <= last; page++) {
            if (!g_protect[page] && host_mapped(page))
                memset((void *)GUEST(page << PAGE_SHIFT), 0, 1u << PAGE_SHIFT);
            g_protect[page] = protect;
        }
        remap(first, last);
    }

    pthread_mutex_unlock(&g_lock);
    return inside;
}

void rt_decommit(uint32_t va, uint32_t size)
{
    uint32_t first = page_of(va), last = page_of(va + size - 1);

    if (!size || last < first)
        return;

    pthread_mutex_lock(&g_lock);
    for (uint32_t page = first; page <= last; page++)
        g_protect[page] = 0;
    remap(first, last);
    pthread_mutex_unlock(&g_lock);
}

bool rt_release(uint32_t base)
{
    uint32_t granule = base >> GRANULE_SHIFT;

    pthread_mutex_lock(&g_lock);

    if (base & ((1u << GRANULE_SHIFT) - 1) || !g_owner[granule] || g_owner[granule] != granule) {
        pthread_mutex_unlock(&g_lock);
        return false;
    }

    uint32_t count = g_allocations[granule].granules;
    uint32_t first = granule * PAGES_PER_GRANULE, last = (granule + count) * PAGES_PER_GRANULE - 1;

    for (uint32_t page = first; page <= last; page++)
        g_protect[page] = 0;
    for (uint32_t i = granule; i < granule + count; i++)
        g_owner[i] = 0;

    g_allocations[granule] = (Allocation){0};
    remap(first, last);
    pthread_mutex_unlock(&g_lock);
    return true;
}

uint32_t rt_allocate(uint32_t size)
{
    uint32_t va = rt_reserve(0, size, RT_READWRITE, false, false);

    if (va)
        rt_commit(va, size, RT_READWRITE);

    return va;
}

// the run of pages from va with the same state, like VirtualQuery
RtRegion rt_query(uint32_t va)
{
    uint32_t granule = va >> GRANULE_SHIFT, page = page_of(va);
    RtRegion region = {.base = page << PAGE_SHIFT};

    pthread_mutex_lock(&g_lock);

    if (!g_owner[granule]) {
        uint32_t end = granule;
        while (end < GRANULES && !g_owner[end])
            end++;
        region.size = (uint32_t)(((uint64_t)end << GRANULE_SHIFT) - region.base);
        pthread_mutex_unlock(&g_lock);
        return region;
    }

    uint32_t base = g_owner[granule];
    const Allocation *allocation = &g_allocations[base];
    uint32_t end = (base + allocation->granules) * PAGES_PER_GRANULE, next = page;

    while (next < end && g_protect[next] == g_protect[page])
        next++;

    region.allocation = base << GRANULE_SHIFT;
    region.allocation_protect = allocation->protect;
    region.size = (next - page) << PAGE_SHIFT;
    region.reserved = true;
    region.protect = g_protect[page];
    region.image = allocation->image;
    pthread_mutex_unlock(&g_lock);
    return region;
}

bool rt_committed(uint32_t va, uint32_t size)
{
    for (uint32_t page = page_of(va); page <= page_of(va + size - 1); page++)
        if (!g_protect[page])
            return false;

    return true;
}
