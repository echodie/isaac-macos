#pragma once

#include <stddef.h>
#include <stdint.h>

int win32_host_path(const char *windows, char *host, size_t size);
// and back: a host path the system hands the game, as its windows path
int win32_windows_path(const char *host, char *windows, size_t size);
const char *win32_current_directory(void);
int win32_full_path(const char *windows, char *full, size_t size);
uint32_t win32_error(int error, const char *host);
