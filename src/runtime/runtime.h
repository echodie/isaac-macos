#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "lifted.h"

typedef struct RtImport {
    uint32_t slot;
    const char *dll, *name;
    Lifted *function;
} RtImport;

extern const RtImport rt_imports[];
extern const uint32_t rt_import_count;

enum { RT_NOACCESS = 0x01, RT_READONLY = 0x02, RT_READWRITE = 0x04 };

typedef struct RtRegion {
    uint32_t base, size, allocation;
    uint16_t allocation_protect, protect;
    bool reserved, image;
} RtRegion;

void rt_memory_init(void);
uint32_t rt_reserve(uint32_t va, uint32_t size, uint16_t protect, bool image, bool top_down);
bool rt_commit(uint32_t va, uint32_t size, uint16_t protect);
void rt_decommit(uint32_t va, uint32_t size);
bool rt_release(uint32_t base);
uint32_t rt_allocate(uint32_t size);
RtRegion rt_query(uint32_t va);
bool rt_committed(uint32_t va, uint32_t size);

void rt_heap_init(void);
uint32_t rt_malloc(uint32_t size);
uint32_t rt_calloc(uint32_t count, uint32_t size);
uint32_t rt_realloc(uint32_t va, uint32_t size);
void rt_free(uint32_t va);
uint32_t rt_strdup(const char *text);

// host functions the guest can hold as pointers, like GetProcAddress results
uint32_t rt_token(Lifted *function);
Lifted *rt_lookup(uint32_t va);

void rt_load_image(const void *bytes, size_t size);

void rt_expect(uint32_t va, const char *bytes);

// guest address of a data import the host provides
uint32_t rt_data_import(const char *dll, const char *name);

// guest code runs holding the turn; blocking host code and waits on guest state drop it
#define RT_FOREVER UINT64_MAX

void rt_enter(void);
void rt_leave(void);
void rt_wait(uint64_t nanoseconds);
void rt_wake(void);

// nanoseconds the calling thread has spent waiting for its turn
uint64_t rt_turn_wait(void);

// the teb as msvc code reads it through fs, then the host's own per-thread state
enum {
    TEB_EXCEPTION_LIST = 0x00,
    TEB_STACK_BASE = 0x04,
    TEB_STACK_LIMIT = 0x08,
    TEB_SELF = 0x18,
    TEB_PROCESS_ID = 0x20,
    TEB_THREAD_ID = 0x24,
    TEB_TLS_POINTER = 0x2c,
    TEB_PEB = 0x30,
    TEB_LAST_ERROR = 0x34,
    TEB_TLS_SLOTS = 0xe10,
    TEB_ERRNO = 0x1000,
    TEB_DOSERRNO = 0x1004,
    TEB_RAND_SEED = 0x1008,
    TEB_RAND_SEEDED = 0x100c,
    TEB_TM = 0x1010,
    TEB_COM_DEPTH = 0x1040,
    TEB_EXCEPTION = 0x1044,
    TEB_EXCEPTION_CONTEXT = 0x1048,
    TEB_UNCAUGHT = 0x104c,
    TEB_FLS_SLOTS = 0x1100,
    TEB_SIZE = 0x2000,
};

enum { RT_PROCESS_DETACH, RT_PROCESS_ATTACH, RT_THREAD_ATTACH, RT_THREAD_DETACH };

Cpu *rt_thread_create(uint32_t stack_size);
void rt_thread_bind(Cpu *c);
Cpu *rt_current(void);
Cpu *rt_enter_foreign(void);
_Noreturn void rt_longjmp(Cpu *c, uint32_t buffer, uint32_t value);
// resumes at eip in the frame that linked the registration, dropping the host frames in between
_Noreturn void rt_continue(Cpu *c, uint32_t registration, uint32_t eip);
void rt_thread_destroy(Cpu *c);
void rt_thread_notify(Cpu *c, uint32_t reason);
void rt_thread_kill(Cpu *c);
void rt_thread_arrive(void);
void rt_each_thread(void (*visit)(Cpu *c, void *context), void *context);
void rt_invoke(Cpu *c, uint32_t va);
int rt_start(void);

_Noreturn void rt_fatal(const char *format, ...) __attribute__((format(printf, 1, 2)));
_Noreturn void rt_missing(Cpu *c, const char *dll, const char *name);
