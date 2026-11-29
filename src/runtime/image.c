#include <stdio.h>
#include <string.h>

#include "image.h"
#include "runtime.h"

void rt_load_image(const void *bytes, size_t size)
{
    if (size != IMAGE_SIZE)
        rt_fatal("the image is 0x%zx bytes, the build expects 0x%x", size, IMAGE_SIZE);

    if (rt_reserve(IMAGE_BASE, IMAGE_SIZE, RT_READONLY, true, false) != IMAGE_BASE)
        rt_fatal("the image's address 0x%08x is taken", IMAGE_BASE);

    rt_commit(IMAGE_BASE, IMAGE_SIZE, RT_READONLY);
    memcpy((void *)GUEST(IMAGE_BASE), bytes, size);

    for (size_t i = 0; i < sizeof image_sections / sizeof *image_sections; i++)
        rt_commit(image_sections[i].va, image_sections[i].size, image_sections[i].protect);

    for (uint32_t i = 0; i < rt_import_count; i++) {
        const RtImport *import = &rt_imports[i];
        st32(import->slot, import->function ? rt_token(import->function) : rt_data_import(import->dll, import->name));
    }

    if (IMAGE_TLS_INDEX)
        st32(IMAGE_TLS_INDEX, 0);
}

// a native stand-in only fits the build it was written for: compare the function's first bytes
void rt_expect(uint32_t va, const char *bytes)
{
    for (size_t i = 0; bytes[2 * i]; i++) {
        unsigned value;
        sscanf(bytes + 2 * i, "%2x", &value);

        if (ld8(va + (uint32_t)i) != value)
            rt_fatal("the code at 0x%08x is not the function the host expects there", va);
    }
}
