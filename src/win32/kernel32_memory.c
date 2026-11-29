#include "win32.h"

enum {
    MEM_COMMIT = 0x1000,
    MEM_RESERVE = 0x2000,
    MEM_DECOMMIT = 0x4000,
    MEM_RELEASE = 0x8000,
    MEM_FREE = 0x10000,
    MEM_PRIVATE = 0x20000,
    MEM_RESET = 0x80000,
    MEM_TOP_DOWN = 0x100000,
    MEM_RESET_UNDO = 0x1000000,
    MEM_IMAGE = 0x1000000,
    MEM_LARGE_PAGES = 0x20000000,
    MAX_ADDRESS = 0xfffeffff,
    ERROR_NOT_ENOUGH_MEMORY = 8,
    ERROR_INVALID_PARAMETER = 87,
    ERROR_NOT_LOCKED = 158,
    ERROR_INVALID_ADDRESS = 487,
};

static uint32_t page_down(uint32_t va) { return va & ~0xfffu; }
static uint32_t page_end(uint32_t va, uint32_t size) { return (uint32_t)(((uint64_t)va + size + 0xfff) & ~0xfffull); }

static uint32_t failed(const Cpu *c, uint32_t error)
{
    set_last_error(c, error);
    return 0;
}

// reserving rounds down to the 64k granule, committing to the page; no address means reserve and
// commit
STDCALL(kernel32, VirtualAlloc, uint32_t address, uint32_t size, uint32_t type, uint32_t protect)
{
    if (type & (MEM_RESET | MEM_RESET_UNDO))
        return rt_committed(page_down(address), page_end(address, size) - page_down(address))
                   ? address : failed(c, ERROR_INVALID_ADDRESS);

    if (!size || type & MEM_LARGE_PAGES || !(type & (MEM_COMMIT | MEM_RESERVE)))
        return failed(c, ERROR_INVALID_PARAMETER);

    bool reserve = type & MEM_RESERVE || !address;
    uint32_t base = 0;

    if (reserve) {
        uint32_t start = address & ~0xffffu;
        base = rt_reserve(start, address ? page_end(address, size) - start : size, (uint16_t)protect, false,
                          type & MEM_TOP_DOWN);
        if (!base)
            return failed(c, address ? ERROR_INVALID_ADDRESS : ERROR_NOT_ENOUGH_MEMORY);
    }

    if (type & MEM_COMMIT) {
        uint32_t from = address ? address : base, start = page_down(from);

        if (!rt_commit(start, page_end(from, size) - start, (uint16_t)protect)) {
            if (reserve)
                rt_release(base);
            return failed(c, ERROR_INVALID_ADDRESS);
        }

        if (!reserve)
            return start;
    }

    return base;
}

// MEM_RELEASE frees by base with size 0; MEM_DECOMMIT with size 0 goes to the end of the allocation
STDCALL(kernel32, VirtualFree, uint32_t address, uint32_t size, uint32_t type)
{
    RtRegion region = rt_query(address);

    if (!region.reserved) {
        set_last_error(c, ERROR_INVALID_ADDRESS);
        return 0;
    }

    if (type == MEM_RELEASE) {
        if (size || !rt_release(address)) {
            set_last_error(c, ERROR_INVALID_PARAMETER);
            return 0;
        }
        return 1;
    }

    if (type != MEM_DECOMMIT) {
        set_last_error(c, ERROR_INVALID_PARAMETER);
        return 0;
    }

    uint32_t start = page_down(address), end = size ? page_end(address, size) : 0;

    if (!size) {
        for (uint32_t at = start; (region = rt_query(at)).reserved && region.allocation == rt_query(address).allocation;
             at = region.base + region.size)
            end = region.base + region.size;
    }

    rt_decommit(start, end - start);
    return 1;
}

STDCALL(kernel32, VirtualQuery, uint32_t address, uint32_t info, uint32_t length)
{
    if (address > MAX_ADDRESS || length < 28) {
        set_last_error(c, ERROR_INVALID_PARAMETER);
        return 0;
    }

    RtRegion region = rt_query(address);

    st32(info, region.base);
    st32(info + 4, region.allocation);
    st32(info + 8, region.allocation_protect);
    st32(info + 12, region.size);
    st32(info + 16, !region.reserved ? MEM_FREE : region.protect ? MEM_COMMIT : MEM_RESERVE);
    st32(info + 20, !region.reserved ? RT_NOACCESS : region.protect);
    st32(info + 24, !region.reserved ? 0 : region.image ? MEM_IMAGE : MEM_PRIVATE);
    return 28;
}

// nothing is ever locked
STDCALL(kernel32, VirtualUnlock, uint32_t address, uint32_t size)
{
    set_last_error(c, ERROR_NOT_LOCKED);
    return 0;
}

// the 16-bit global heap: nothing moves, so movable blocks are plain pointers too
enum { GMEM_ZEROINIT = 0x40 };

STDCALL(kernel32, GlobalAlloc, uint32_t flags, uint32_t size)
{
    uint32_t block = flags & GMEM_ZEROINIT ? rt_calloc(1, size) : rt_malloc(size);

    if (!block)
        set_last_error(c, ERROR_NOT_ENOUGH_MEMORY);

    return block;
}

STDCALL(kernel32, GlobalFree, uint32_t block)
{
    rt_free(block);
    return 0;
}

STDCALL(kernel32, GlobalLock, uint32_t block) { return block; }
STDCALL(kernel32, GlobalUnlock, uint32_t block) { return 0; }
