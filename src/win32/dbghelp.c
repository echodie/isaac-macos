#include "win32.h"

static uint32_t failed(const Cpu *c, uint32_t error)
{
    set_last_error(c, error);
    return 0;
}

// no pdb here, so no symbols
STDCALL(dbghelp, SymSetOptions, uint32_t options) { return options; }
STDCALL(dbghelp, SymInitialize, uint32_t process, uint32_t path, uint32_t invade) { return failed(c, 2); }
STDCALL(dbghelp, SymGetSymFromAddr64, uint32_t process, uint32_t low, uint32_t high, uint32_t displacement, uint32_t symbol) { return failed(c, 2); }
STDCALL(dbghelp, SymGetLineFromAddr64, uint32_t process, uint32_t low, uint32_t high, uint32_t displacement, uint32_t line) { return failed(c, 2); }
STDCALL(dbghelp, UnDecorateSymbolName, uint32_t name, uint32_t output, uint32_t size, uint32_t flags) { return failed(c, 2); }

// can't write a windows minidump; macos's crash report covers it
STDCALL(dbghelp, MiniDumpWriteDump, uint32_t process, uint32_t id, uint32_t file, uint32_t type, uint32_t exception,
        uint32_t user, uint32_t callback)
{
    return failed(c, 50);
}
