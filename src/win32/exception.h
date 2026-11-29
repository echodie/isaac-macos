#pragma once

#include "win32.h"

enum {
    EXCEPTION_NONCONTINUABLE = 1,
    EXCEPTION_UNWINDING = 2,
    EXCEPTION_EXIT_UNWIND = 4,
    CXX_EXCEPTION = 0xe06d7363,
    STATUS_LONGJUMP = 0x80000026,
};

enum { ExceptionContinueExecution, ExceptionContinueSearch };
enum { EXCEPTION_EXECUTE_HANDLER = 1, EXCEPTION_CONTINUE_SEARCH = 0, EXCEPTION_CONTINUE_EXECUTION = -1 };

uint32_t win32_exception(Cpu *c, uint32_t code, uint32_t flags, uint32_t count, const uint32_t *information);
uint32_t win32_exception_context(uint32_t record);

void win32_raise(Cpu *c, uint32_t record);
void win32_unwind(Cpu *c, uint32_t target, uint32_t record);

// set while the last filter runs
const char *win32_ending(void);
void win32_cxx_describe(Cpu *c, uint32_t record, char *out, size_t size);

uint32_t win32_funclet(Cpu *c, uint32_t funclet, uint32_t ebp);
