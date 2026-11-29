#pragma once

#include "runtime.h"

// kernel objects behind guest HANDLEs; the turn guards them
typedef enum HandleKind {
    HANDLE_FILE = 1,
    HANDLE_FIND,
    HANDLE_EVENT,
    HANDLE_THREAD,
    HANDLE_WINDOW,
    HANDLE_ICON,
    HANDLE_NOTIFICATION,
    HANDLE_AL_DEVICE,
    HANDLE_AL_CONTEXT,
} HandleKind;

enum { PSEUDO_PROCESS = 0xffffffffu, PSEUDO_THREAD = 0xfffffffeu, PROCESS_TOKEN = 0x80000004u };

uint32_t win32_handle_new(HandleKind kind, void *object, void (*close)(void *object));
void *win32_handle(uint32_t handle, HandleKind kind);
bool win32_handle_close(uint32_t handle);

// 1 signaled, 0 not, -1 not a waitable object
int win32_thread_signaled(uint32_t handle);

uint32_t win32_thread_create(Cpu *c, uint32_t stack_size, uint32_t start, uint32_t parameter, uint32_t id_out);
