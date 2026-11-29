#include <pthread.h>
#include <stdlib.h>

#include "objects.h"

// numbers to objects in an array, objects to numbers in a linear-probe hash kept under half full
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static const void **g_objects;
static uint32_t g_count, g_room;
static uint32_t *g_free;
static uint32_t g_free_count;
static uint32_t *g_numbers;
static uint32_t g_slots, g_used;

static uint32_t hash(const void *object)
{
    uint64_t key = (uint64_t)(uintptr_t)object * 0x9e3779b97f4a7c15ull;
    return (uint32_t)(key >> 32);
}

static uint32_t *slot(const void *object)
{
    uint32_t mask = g_slots - 1;

    for (uint32_t at = hash(object) & mask;; at = (at + 1) & mask)
        if (!g_numbers[at] || g_objects[g_numbers[at] - 1] == object)
            return &g_numbers[at];
}

static void grow(void)
{
    uint32_t *old = g_numbers, slots = g_slots;

    g_slots = g_slots ? 2 * g_slots : 64;
    g_numbers = calloc(g_slots, sizeof *g_numbers);

    for (uint32_t i = 0; i < slots; i++)
        if (old[i])
            *slot(g_objects[old[i] - 1]) = old[i];

    free(old);
}

uint32_t win32_object_number(const void *object)
{
    if (!object)
        return 0;

    pthread_mutex_lock(&g_lock);

    if (2 * (g_used + 1) > g_slots)
        grow();

    uint32_t *found = slot(object);

    if (!*found) {
        uint32_t number;

        if (g_free_count)
            number = g_free[--g_free_count];
        else {
            if (g_count == g_room) {
                g_room = g_room ? 2 * g_room : 64;
                g_objects = realloc(g_objects, g_room * sizeof *g_objects);
                g_free = realloc(g_free, g_room * sizeof *g_free);
            }
            number = ++g_count;
        }

        g_objects[number - 1] = object;
        *found = number;
        g_used++;
    }

    uint32_t number = *found;
    pthread_mutex_unlock(&g_lock);
    return number;
}

void *win32_object(uint32_t number)
{
    pthread_mutex_lock(&g_lock);
    void *object = number && number <= g_count ? (void *)g_objects[number - 1] : NULL;
    pthread_mutex_unlock(&g_lock);
    return object;
}

// removing from a linear-probe table: shift back entries that would no longer be found past the gap
void win32_object_forget(uint32_t number)
{
    pthread_mutex_lock(&g_lock);

    if (number && number <= g_count && g_objects[number - 1]) {
        uint32_t mask = g_slots - 1, gap = (uint32_t)(slot(g_objects[number - 1]) - g_numbers);

        g_numbers[gap] = 0;
        for (uint32_t at = (gap + 1) & mask; g_numbers[at]; at = (at + 1) & mask) {
            uint32_t home = hash(g_objects[g_numbers[at] - 1]) & mask;

            if (((at - home) & mask) >= ((at - gap) & mask)) {
                g_numbers[gap] = g_numbers[at];
                g_numbers[at] = 0;
                gap = at;
            }
        }

        g_objects[number - 1] = NULL;
        g_free[g_free_count++] = number;
        g_used--;
    }

    pthread_mutex_unlock(&g_lock);
}
