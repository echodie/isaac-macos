#pragma once

#include <stdint.h>

// host objects the guest holds as numbers: never zero, stable while kept, reused once forgotten
uint32_t win32_object_number(const void *object);
void *win32_object(uint32_t number);
void win32_object_forget(uint32_t number);
