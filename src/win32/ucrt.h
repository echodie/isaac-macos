#pragma once

#include <stddef.h>

#include "win32.h"

// shared by the ucrt parts: streams, the printf formatter, per-thread rand
uint32_t ucrt_open(Cpu *c, const char *name, const char *mode);
int ucrt_seek(uint32_t file, int64_t offset, int origin);
void ucrt_close(uint32_t file);
int ucrt_stream_write(uint32_t file, const char *data, size_t length);
int ucrt_stream_fd(uint32_t file);
void ucrt_flush_all(void);

uint32_t ucrt_errno(int error);

void ucrt_rand_seed(Cpu *c, uint32_t seed);
uint32_t ucrt_rand_next(Cpu *c);
