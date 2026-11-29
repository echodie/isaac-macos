#include <zlib.h>

#include "symbols.h"
#include "win32.h"

STAND_IN(CRC32)
{
    uint32_t buf = c->edx;
    cdecl_return(c, buf ? (uint32_t)crc32(c->ecx, (const Bytef *)GUEST(buf), arg(c, 0)) : 0);
}

STAND_IN(ADLER32)
{
    uint32_t buf = arg(c, 1);
    cdecl_return(c, buf ? (uint32_t)adler32(arg(c, 0), (const Bytef *)GUEST(buf), arg(c, 2)) : 1);
}

static uint32_t mask(uint32_t bits) { return (1u << bits) - 1; }

// zlib 1.1.4 blocks state: bit count +28, bits +32, window start/end/read/write +40..+52
static int32_t inflate_fast(uint32_t bl, uint32_t bd, uint32_t tl, uint32_t td, uint32_t s, uint32_t z)
{
    uint8_t *m = (uint8_t *)GUEST(0);
    uint32_t p = ld32(z), n = ld32(z + 4), b = ld32(s + 32), k = ld32(s + 28);
    uint32_t q = ld32(s + 52), read = ld32(s + 48), end = ld32(s + 44), window = ld32(s + 40);
    uint32_t left = q < read ? read - q - 1 : end - q;
    uint32_t ml = mask(bl), md = mask(bd), t, e, copy, distance, from;
    int32_t result = Z_OK;

#define GRABBITS(j) \
    while (k < (j)) { \
        b |= (uint32_t)m[p++] << k; \
        n--; \
        k += 8; \
    }
#define DUMPBITS(j) (b >>= (j), k -= (j))

    do {
        GRABBITS(20);
        t = tl + 8 * (b & ml);

        if (!(e = m[t])) {
            DUMPBITS(m[t + 1]);
            m[q++] = (uint8_t)ld32(t + 4);
            left--;
            continue;
        }

        for (;;) {
            DUMPBITS(m[t + 1]);

            if (e & 16) {
                e &= 15;
                copy = ld32(t + 4) + (b & mask(e));
                DUMPBITS(e);

                GRABBITS(15);
                t = td + 8 * (b & md);
                e = m[t];

                for (;;) {
                    DUMPBITS(m[t + 1]);

                    if (e & 16) {
                        e &= 15;
                        GRABBITS(e);
                        distance = ld32(t + 4) + (b & mask(e));
                        DUMPBITS(e);

                        left -= copy;
                        from = q - distance;

                        if (from < window) {
                            do
                                from += end - window;
                            while (from < window);

                            e = end - from;
                            if (copy > e) {
                                copy -= e;
                                do
                                    m[q++] = m[from++];
                                while (--e);
                                from = window;
                                do
                                    m[q++] = m[from++];
                                while (--copy);
                                break;
                            }
                        }

                        m[q++] = m[from++];
                        m[q++] = m[from++];
                        copy -= 2;
                        do
                            m[q++] = m[from++];
                        while (--copy);
                        break;
                    }

                    if (e & 64) {
                        st32(z + 24, INVALID_DISTANCE);
                        result = Z_DATA_ERROR;
                        goto out;
                    }

                    t += 8 * ld32(t + 4);
                    t += 8 * (b & mask(e));
                    e = m[t];
                }
                break;
            }

            if (!(e & 64)) {
                t += 8 * ld32(t + 4);
                t += 8 * (b & mask(e));

                if (!(e = m[t])) {
                    DUMPBITS(m[t + 1]);
                    m[q++] = (uint8_t)ld32(t + 4);
                    left--;
                    break;
                }
            } else {
                if (e & 32)
                    result = Z_STREAM_END;
                else {
                    st32(z + 24, INVALID_LENGTH);
                    result = Z_DATA_ERROR;
                }
                goto out;
            }
        }
    } while (left >= 258 && n >= 10);

out:;
#undef GRABBITS
#undef DUMPBITS

    uint32_t unused = ld32(z + 4) - n;
    if (k >> 3 < unused)
        unused = k >> 3;
    n += unused;
    p -= unused;
    k -= unused << 3;

    st32(s + 32, b);
    st32(s + 28, k);
    st32(z + 4, n);
    st32(z + 8, ld32(z + 8) + (p - ld32(z)));
    st32(z, p);
    st32(s + 52, q);
    return result;
}

STAND_IN(INFLATE_FAST)
{
    int32_t result = inflate_fast(c->ecx, c->edx, arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3));
    cdecl_return(c, (uint32_t)result);
}

static void unfilter(uint8_t *row, const uint8_t *prev, uint32_t bytes, uint32_t bpp, int filter)
{
    switch (filter) {
    case 1:
        for (uint32_t i = bpp; i < bytes; i++)
            row[i] = (uint8_t)(row[i] + row[i - bpp]);
        break;

    case 2:
        for (uint32_t i = 0; i < bytes; i++)
            row[i] = (uint8_t)(row[i] + prev[i]);
        break;

    case 3:
        for (uint32_t i = 0; i < bpp; i++)
            row[i] = (uint8_t)(row[i] + prev[i] / 2);
        for (uint32_t i = bpp; i < bytes; i++)
            row[i] = (uint8_t)(row[i] + (prev[i] + row[i - bpp]) / 2);
        break;

    case 4:
        for (uint32_t i = 0; i < bpp; i++)
            row[i] = (uint8_t)(row[i] + prev[i]);
        for (uint32_t i = bpp; i < bytes; i++) {
            int a = row[i - bpp], b = prev[i], cc = prev[i - bpp];
            int p = b - cc, pc = a - cc;
            int pa = p < 0 ? -p : p, pb = pc < 0 ? -pc : pc;
            pc = p + pc < 0 ? -(p + pc) : p + pc;
            row[i] = (uint8_t)(row[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : cc));
        }
        break;
    }
}

// row info: bytes at +4, pixel depth at +11
STAND_IN(PNG_READ_FILTER_ROW)
{
    uint32_t png = c->ecx, info = c->edx, row = arg(c, 0), prev = arg(c, 1);
    int32_t filter = (int32_t)arg(c, 2);

    if (filter < 0 || filter > 4) {
        c->edx = BAD_FILTER;
        win32_call(c, PNG_ERROR, png, true, 0, 0);
        rt_fatal("png_error returned to the row filter");
    }

    unfilter((uint8_t *)GUEST(row), (const uint8_t *)GUEST(prev), ld32(info + 4), (ld8(info + 11) + 7u) >> 3, filter);
    cdecl_return(c, (uint32_t)filter);
}

STAND_IN(PREMULTIPLY)
{
    uint32_t pixels = c->ecx, count = c->edx * arg(c, 0);
    const uint8_t *table = (const uint8_t *)GUEST(ld32(PREMULTIPLY_FLAGS) & 8 ? PREMULTIPLY_OTHER_TABLE : PREMULTIPLY_TABLE);
    uint8_t *at = (uint8_t *)GUEST(pixels);

    for (uint32_t i = 0; i < count; i++, at += 4) {
        uint8_t alpha = at[3];

        if (alpha == 0xff)
            continue;
        if (!alpha) {
            at[0] = at[1] = at[2] = at[3] = 0;
            continue;
        }

        const uint8_t *scale = table + ((uint32_t)alpha << 8);
        at[0] = scale[at[0]], at[1] = scale[at[1]], at[2] = scale[at[2]];
    }

    cdecl_return(c, count ? pixels + 1 + 4 * count : PREMULTIPLY_OTHER_TABLE);
}
