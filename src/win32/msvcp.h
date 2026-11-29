#pragma once

#include "win32.h"

// shared by the c++ library parts: vtables of host functions and the "C" locale
uint32_t msvcp_vtable(Lifted *const *functions, int count);
uint32_t msvcp_new_locale(void);
void msvcp_delete_locale(uint32_t locale);
uint32_t msvcp_codecvt_id(void);
