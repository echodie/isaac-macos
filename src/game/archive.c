#include <string.h>

#include "archive.h"
#include "win32.h"

// archive codecs (isaac xor, miniz 1.15 tinfl) run natively on the game's own state with its 32-bit
// arithmetic, leaving registers like the originals do

_Static_assert(sizeof(Isaac) == 0x810, "ISAAC state");
_Static_assert(sizeof(Inflator) == 0x2af0, "tinfl_decompressor");

#define STEP(mix, i) \
    do { \
        uint32_t x = m[i], y; \
        a = (a ^ (mix)) + m[((i) + 128) & 255]; \
        m[i] = y = m[(x >> 2) & 255] + a + b; \
        s->results[i] = b = m[(y >> 10) & 255] + x; \
    } while (0)

static void archive_isaac(Isaac *s)
{
    uint32_t *m = s->memory, a = s->a, b = s->b + ++s->c;

    for (uint32_t i = 0; i < 256; i += 4) {
        STEP(a << 13, i);
        STEP(a >> 6, i + 1);
        STEP(a << 2, i + 2);
        STEP(a >> 16, i + 3);
    }

    s->a = a;
    s->b = b;
}

// thiscall; leaves b in eax and the last shifted a in edx
STAND_IN(00ac9f00, "ff810c0800008b810c08000001810808000053565733f68d")
{
    Isaac *s = (Isaac *)GUEST(c->ecx);
    archive_isaac(s);

    c->edx = s->a - s->memory[127];
    cdecl_return(c, s->b);
}

// thiscall, the object's first word is the isaac state. one result per 4 bytes, refill after the
// last one's used
static uint32_t archive_cipher(Isaac *s, uint8_t *bytes, uint32_t length)
{
    uint32_t used = s->count, word = 0;

    for (uint32_t i = 0; i < length; i += 4) {
        word = s->results[used++];

        if (used >= 256) {
            archive_isaac(s);
            used = 0;
        }

        if (length - i >= 4) {
            uint32_t value;
            memcpy(&value, bytes + i, 4);
            value ^= word;
            memcpy(bytes + i, &value, 4);
        } else
            for (uint32_t k = 0; i + k < length; k++)
                bytes[i + k] ^= (uint8_t)(word >> 8 * k);
    }

    s->count = used;
    return length ? word >> 8 * ((length - 1) & 3) : 0;
}

STAND_IN(00aaa810, "558bec5153568b750c8bc133d28945fc33db85f67446578b")
{
    uint32_t self = c->ecx, data = arg(c, 0), length = arg(c, 1);

    if (length) {
        c->ecx = ld32(self);
        c->edx = archive_cipher((Isaac *)GUEST(c->ecx), (uint8_t *)GUEST(data), length);
    } else
        c->edx = 0;

    stdcall_return(c, self, 2);
}

// seeding: a pcg32 from the value feeds isaac's own init
#define MIX(a, b, c, d, e, f, g, h) \
    do { \
        a ^= b << 11, d += a, b += c; \
        b ^= c >> 2, e += b, c += d; \
        c ^= d << 8, f += c, d += e; \
        d ^= e >> 16, g += d, e += f; \
        e ^= f << 10, h += e, f += g; \
        f ^= g >> 4, a += f, g += h; \
        g ^= h << 8, b += g, h += a; \
        h ^= a >> 9, c += h, a += b; \
    } while (0)

void archive_seed(Isaac *s, uint32_t seed)
{
    uint64_t state = (uint64_t)seed << 32 | (seed ^ seed >> 9 ^ (seed ^ seed << 15) << 8);

    for (uint32_t i = 0; i < 256; i++) {
        uint64_t old = state;
        state = old * 0x5851f42d4c957f2dull + 127;

        uint32_t shifted = (uint32_t)(((old >> 18) ^ old) >> 27), rotation = (uint32_t)(old >> 59);
        s->results[i] = shifted >> rotation | shifted << (-rotation & 31);
    }

    uint32_t a = 0x1367df5a, b = 0x95d90059, c = 0xc3163e4b, d = 0x0f421ad8;
    uint32_t e = 0xd92a4a78, f = 0xa51a3c49, g = 0xc4efea1b, h = 0x30609119;
    uint32_t *m = s->memory;

    s->a = s->b = s->c = 0;

    for (int pass = 0; pass < 2; pass++) {
        const uint32_t *from = pass ? m : s->results;

        for (uint32_t i = 0; i < 256; i += 8) {
            a += from[i], b += from[i + 1], c += from[i + 2], d += from[i + 3];
            e += from[i + 4], f += from[i + 5], g += from[i + 6], h += from[i + 7];
            MIX(a, b, c, d, e, f, g, h);
            m[i] = a, m[i + 1] = b, m[i + 2] = c, m[i + 3] = d;
            m[i + 4] = e, m[i + 5] = f, m[i + 6] = g, m[i + 7] = h;
        }
    }

    archive_isaac(s);
    s->count = 0;
}

STAND_IN(00ac9e40, "558bec83ec1853568b75088bc6c1e00f8bd633c6c1ea09c1")
{
    uint32_t self = c->ecx;
    archive_seed((Isaac *)GUEST(self), arg(c, 0));
    stdcall_return(c, self, 1);
}

enum {
    PARSE_ZLIB_HEADER = 1,
    HAS_MORE_INPUT = 2,
    NON_WRAPPING_OUTPUT = 4,
    COMPUTE_ADLER32 = 8,
    FAST_LOOKUP_BITS = 10,
    FAST_LOOKUP_SIZE = 1 << FAST_LOOKUP_BITS,
};

enum {
    STATUS_BAD_PARAM = -3,
    STATUS_ADLER32_MISMATCH = -2,
    STATUS_FAILED = -1,
    STATUS_DONE = 0,
    STATUS_NEEDS_MORE_INPUT = 1,
    STATUS_HAS_MORE_OUTPUT = 2,
};

// tinfl's coroutine with its own state numbers, so it leaves the exact state the original would
#define RETURN(index, result) \
    do { \
        status = (result); \
        r->state = (index); \
        goto exit; \
    case index:; \
    } while (0)

#define RETURN_FOREVER(index, result) \
    for (;;) \
    RETURN(index, result)

#define GET_BYTE(index, byte) \
    do { \
        if (in_cur >= in_end) { \
            for (;;) { \
                if (flags & HAS_MORE_INPUT) { \
                    RETURN(index, STATUS_NEEDS_MORE_INPUT); \
                    if (in_cur < in_end) { \
                        (byte) = m[in_cur++]; \
                        break; \
                    } \
                } else { \
                    (byte) = 0; \
                    break; \
                } \
            } \
        } else \
            (byte) = m[in_cur++]; \
    } while (0)

#define NEED_BITS(index, n) \
    do { \
        uint32_t byte_; \
        GET_BYTE(index, byte_); \
        bit_buf |= byte_ << num_bits; \
        num_bits += 8; \
    } while (num_bits < (uint32_t)(n))

#define SKIP_BITS(index, n) \
    do { \
        if (num_bits < (uint32_t)(n)) \
            NEED_BITS(index, n); \
        bit_buf >>= (n); \
        num_bits -= (n); \
    } while (0)

#define GET_BITS(index, b, n) \
    do { \
        if (num_bits < (uint32_t)(n)) \
            NEED_BITS(index, n); \
        (b) = bit_buf & ((1u << (n)) - 1); \
        bit_buf >>= (n); \
        num_bits -= (n); \
    } while (0)

// near the end of input, only read what the next code needs
#define HUFF_BITBUF_FILL(index, huffman) \
    do { \
        temp = (huffman)->look_up[bit_buf & (FAST_LOOKUP_SIZE - 1)]; \
        if (temp >= 0) { \
            code_len = (uint32_t)temp >> 9; \
            if (code_len && num_bits >= code_len) \
                break; \
        } else if (num_bits > FAST_LOOKUP_BITS) { \
            code_len = FAST_LOOKUP_BITS; \
            do \
                temp = (huffman)->tree[~temp + ((bit_buf >> code_len++) & 1)]; \
            while (temp < 0 && num_bits >= code_len + 1); \
            if (temp >= 0) \
                break; \
        } \
        GET_BYTE(index, byte); \
        bit_buf |= byte << num_bits; \
        num_bits += 8; \
    } while (num_bits < 15)

#define HUFF_DECODE(index, sym, huffman) \
    do { \
        int temp; \
        uint32_t code_len, byte; \
        if (num_bits < 15) { \
            if ((int32_t)(in_end - in_cur) < 2) \
                HUFF_BITBUF_FILL(index, huffman); \
            else { \
                bit_buf |= (uint32_t)m[in_cur] << num_bits | (uint32_t)m[in_cur + 1] << (num_bits + 8); \
                in_cur += 2; \
                num_bits += 16; \
            } \
        } \
        if ((temp = (huffman)->look_up[bit_buf & (FAST_LOOKUP_SIZE - 1)]) >= 0) \
            code_len = (uint32_t)temp >> 9, temp &= 511; \
        else { \
            code_len = FAST_LOOKUP_BITS; \
            do \
                temp = (huffman)->tree[~temp + ((bit_buf >> code_len++) & 1)]; \
            while (temp < 0); \
        } \
        (sym) = (uint32_t)temp; \
        bit_buf >>= code_len; \
        num_bits -= code_len; \
    } while (0)

static uint32_t read16(const uint8_t *m, uint32_t at) { return (uint32_t)m[at] | (uint32_t)m[at + 1] << 8; }

static int32_t archive_inflate(Inflator *r, uint8_t *m, uint32_t in_next, uint32_t *in_size, uint32_t out_start,
                        uint32_t out_next, uint32_t *out_size, uint32_t flags)
{
    static const uint32_t length_base[31] = {3,  4,  5,  6,  7,  8,  9,  10,  11,  13,  15,  17,  19,  23, 27, 31,
                                             35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 0,  0};
    static const uint32_t length_extra[31] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                              3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0, 0, 0};
    static const uint32_t dist_base[32] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,   33,
                                           49,   65,   97,   129,  193,  257,   385,   513,   769, 1025, 1537,
                                           2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 0,   0};
    static const uint32_t dist_extra[32] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6, 6,
                                            7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 0, 0};
    static const uint8_t length_dezigzag[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    static const uint32_t min_table_sizes[3] = {257, 1, 4};

    int32_t status = STATUS_FAILED;
    uint32_t in_cur = in_next, in_end = in_next + *in_size;
    uint32_t out_cur = out_next, out_end = out_next + *out_size;
    uint32_t mask = flags & NON_WRAPPING_OUTPUT ? 0xffffffffu : out_next - out_start + *out_size - 1;

    if (((mask + 1) & mask) || out_next < out_start) {
        *out_size = 0;
        *in_size = 0;
        return STATUS_BAD_PARAM;
    }

    uint32_t num_bits = r->num_bits, bit_buf = r->bit_buf, dist = r->dist, counter = r->counter;
    uint32_t num_extra = r->num_extra, dist_from_out_buf_start = r->dist_from_out_buf_start;

    switch (r->state) {
    case 0:
        bit_buf = num_bits = dist = counter = num_extra = r->zhdr0 = r->zhdr1 = 0;
        r->z_adler32 = r->check_adler32 = 1;

        if (flags & PARSE_ZLIB_HEADER) {
            GET_BYTE(1, r->zhdr0);
            GET_BYTE(2, r->zhdr1);
            counter = (r->zhdr0 * 256 + r->zhdr1) % 31 != 0 || r->zhdr1 & 32 || (r->zhdr0 & 15) != 8;
            if (!(flags & NON_WRAPPING_OUTPUT))
                counter |= 1u << (8 + (r->zhdr0 >> 4)) > 32768 || mask + 1 < 1u << (8 + (r->zhdr0 >> 4));
            if (counter)
                RETURN_FOREVER(36, STATUS_FAILED);
        }

        do {
            GET_BITS(3, r->final, 3);
            r->type = r->final >> 1;

            if (r->type == 0) {
                SKIP_BITS(5, num_bits & 7);
                for (counter = 0; counter < 4; ++counter) {
                    if (num_bits)
                        GET_BITS(6, r->raw_header[counter], 8);
                    else
                        GET_BYTE(7, r->raw_header[counter]);
                }
                if ((counter = r->raw_header[0] | r->raw_header[1] << 8) !=
                    (0xffffu ^ (r->raw_header[2] | r->raw_header[3] << 8)))
                    RETURN_FOREVER(39, STATUS_FAILED);
                while (counter && num_bits) {
                    GET_BITS(51, dist, 8);
                    while (out_cur >= out_end)
                        RETURN(52, STATUS_HAS_MORE_OUTPUT);
                    m[out_cur++] = (uint8_t)dist;
                    counter--;
                }
                while (counter) {
                    while (out_cur >= out_end)
                        RETURN(9, STATUS_HAS_MORE_OUTPUT);
                    while (in_cur >= in_end) {
                        if (flags & HAS_MORE_INPUT)
                            RETURN(38, STATUS_NEEDS_MORE_INPUT);
                        else
                            RETURN_FOREVER(40, STATUS_FAILED);
                    }
                    uint32_t n = out_end - out_cur;
                    if (in_end - in_cur < n)
                        n = in_end - in_cur;
                    if (counter < n)
                        n = counter;
                    memmove(m + out_cur, m + in_cur, n);
                    in_cur += n;
                    out_cur += n;
                    counter -= n;
                }
            } else if (r->type == 3)
                RETURN_FOREVER(10, STATUS_FAILED);
            else {
                if (r->type == 1) {
                    uint8_t *p = r->tables[0].code_size;
                    uint32_t i;
                    r->table_sizes[0] = 288;
                    r->table_sizes[1] = 32;
                    memset(r->tables[1].code_size, 5, 32);
                    for (i = 0; i <= 143; ++i)
                        *p++ = 8;
                    for (; i <= 255; ++i)
                        *p++ = 9;
                    for (; i <= 279; ++i)
                        *p++ = 7;
                    for (; i <= 287; ++i)
                        *p++ = 8;
                } else {
                    for (counter = 0; counter < 3; counter++) {
                        GET_BITS(11, r->table_sizes[counter], "\05\05\04"[counter]);
                        r->table_sizes[counter] += min_table_sizes[counter];
                    }
                    memset(r->tables[2].code_size, 0, sizeof r->tables[2].code_size);
                    for (counter = 0; counter < r->table_sizes[2]; counter++) {
                        uint32_t s;
                        GET_BITS(14, s, 3);
                        r->tables[2].code_size[length_dezigzag[counter]] = (uint8_t)s;
                    }
                    r->table_sizes[2] = 19;
                }

                for (; (int32_t)r->type >= 0; r->type--) {
                    int tree_next, tree_cur;
                    Huffman *table = &r->tables[r->type];
                    uint32_t used_syms = 0, total = 0, next_code[17] = {0}, total_syms[16] = {0};

                    memset(table->look_up, 0, sizeof table->look_up);
                    memset(table->tree, 0, sizeof table->tree);
                    for (uint32_t i = 0; i < r->table_sizes[r->type]; ++i)
                        total_syms[table->code_size[i]]++;
                    for (uint32_t i = 1; i <= 15; ++i) {
                        used_syms += total_syms[i];
                        next_code[i + 1] = total = (total + total_syms[i]) << 1;
                    }
                    if (total != 65536 && used_syms > 1)
                        RETURN_FOREVER(35, STATUS_FAILED);

                    tree_next = -1;
                    for (uint32_t sym = 0; sym < r->table_sizes[r->type]; ++sym) {
                        uint32_t rev_code = 0, code_size = table->code_size[sym];
                        if (!code_size)
                            continue;

                        uint32_t cur_code = next_code[code_size]++;
                        for (uint32_t l = code_size; l > 0; l--, cur_code >>= 1)
                            rev_code = rev_code << 1 | (cur_code & 1);

                        if (code_size <= FAST_LOOKUP_BITS) {
                            int16_t k = (int16_t)(code_size << 9 | sym);
                            while (rev_code < FAST_LOOKUP_SIZE) {
                                table->look_up[rev_code] = k;
                                rev_code += 1u << code_size;
                            }
                            continue;
                        }

                        if (!(tree_cur = table->look_up[rev_code & (FAST_LOOKUP_SIZE - 1)])) {
                            table->look_up[rev_code & (FAST_LOOKUP_SIZE - 1)] = (int16_t)tree_next;
                            tree_cur = tree_next;
                            tree_next -= 2;
                        }
                        rev_code >>= FAST_LOOKUP_BITS - 1;
                        for (uint32_t j = code_size; j > FAST_LOOKUP_BITS + 1; j--) {
                            tree_cur -= (rev_code >>= 1) & 1;
                            if (!table->tree[-tree_cur - 1]) {
                                table->tree[-tree_cur - 1] = (int16_t)tree_next;
                                tree_cur = tree_next;
                                tree_next -= 2;
                            } else
                                tree_cur = table->tree[-tree_cur - 1];
                        }
                        tree_cur -= (rev_code >>= 1) & 1;
                        table->tree[-tree_cur - 1] = (int16_t)sym;
                    }

                    if (r->type == 2) {
                        for (counter = 0; counter < r->table_sizes[0] + r->table_sizes[1];) {
                            uint32_t s;
                            HUFF_DECODE(16, dist, &r->tables[2]);
                            if (dist < 16) {
                                r->len_codes[counter++] = (uint8_t)dist;
                                continue;
                            }
                            if (dist == 16 && !counter)
                                RETURN_FOREVER(17, STATUS_FAILED);
                            num_extra = (uint32_t) "\02\03\07"[dist - 16];
                            GET_BITS(18, s, num_extra);
                            s += (uint32_t) "\03\03\013"[dist - 16];
                            memset(r->len_codes + counter, dist == 16 ? r->len_codes[counter - 1] : 0, s);
                            counter += s;
                        }
                        if (r->table_sizes[0] + r->table_sizes[1] != counter)
                            RETURN_FOREVER(21, STATUS_FAILED);
                        memcpy(r->tables[0].code_size, r->len_codes, r->table_sizes[0]);
                        memcpy(r->tables[1].code_size, r->len_codes + r->table_sizes[0], r->table_sizes[1]);
                    }
                }

                for (;;) {
                    uint32_t source;

                    for (;;) {
                        if ((int32_t)(in_end - in_cur) < 4 || (int32_t)(out_end - out_cur) < 2) {
                            HUFF_DECODE(23, counter, &r->tables[0]);
                            if (counter >= 256)
                                break;
                            while (out_cur >= out_end)
                                RETURN(24, STATUS_HAS_MORE_OUTPUT);
                            m[out_cur++] = (uint8_t)counter;
                        } else {
                            int sym2;
                            uint32_t code_len;

                            if (num_bits < 15) {
                                bit_buf |= read16(m, in_cur) << num_bits;
                                in_cur += 2;
                                num_bits += 16;
                            }
                            if ((sym2 = r->tables[0].look_up[bit_buf & (FAST_LOOKUP_SIZE - 1)]) >= 0)
                                code_len = (uint32_t)sym2 >> 9;
                            else {
                                code_len = FAST_LOOKUP_BITS;
                                do
                                    sym2 = r->tables[0].tree[~sym2 + ((bit_buf >> code_len++) & 1)];
                                while (sym2 < 0);
                            }
                            counter = (uint32_t)sym2;
                            bit_buf >>= code_len;
                            num_bits -= code_len;
                            if (counter & 256)
                                break;

                            if (num_bits < 15) {
                                bit_buf |= read16(m, in_cur) << num_bits;
                                in_cur += 2;
                                num_bits += 16;
                            }
                            if ((sym2 = r->tables[0].look_up[bit_buf & (FAST_LOOKUP_SIZE - 1)]) >= 0)
                                code_len = (uint32_t)sym2 >> 9;
                            else {
                                code_len = FAST_LOOKUP_BITS;
                                do
                                    sym2 = r->tables[0].tree[~sym2 + ((bit_buf >> code_len++) & 1)];
                                while (sym2 < 0);
                            }
                            bit_buf >>= code_len;
                            num_bits -= code_len;

                            m[out_cur] = (uint8_t)counter;
                            if (sym2 & 256) {
                                out_cur++;
                                counter = (uint32_t)sym2;
                                break;
                            }
                            m[out_cur + 1] = (uint8_t)sym2;
                            out_cur += 2;
                        }
                    }

                    if ((counter &= 511) == 256)
                        break;

                    num_extra = length_extra[counter - 257];
                    counter = length_base[counter - 257];
                    if (num_extra) {
                        uint32_t extra_bits;
                        GET_BITS(25, extra_bits, num_extra);
                        counter += extra_bits;
                    }

                    HUFF_DECODE(26, dist, &r->tables[1]);
                    num_extra = dist_extra[dist];
                    dist = dist_base[dist];
                    if (num_extra) {
                        uint32_t extra_bits;
                        GET_BITS(27, extra_bits, num_extra);
                        dist += extra_bits;
                    }

                    dist_from_out_buf_start = out_cur - out_start;
                    if (dist > dist_from_out_buf_start && flags & NON_WRAPPING_OUTPUT)
                        RETURN_FOREVER(37, STATUS_FAILED);

                    source = out_start + ((dist_from_out_buf_start - dist) & mask);

                    if ((out_cur > source ? out_cur : source) + counter > out_end) {
                        while (counter--) {
                            while (out_cur >= out_end)
                                RETURN(53, STATUS_HAS_MORE_OUTPUT);
                            m[out_cur++] = m[out_start + ((dist_from_out_buf_start++ - dist) & mask)];
                        }
                        continue;
                    } else if (counter >= 9 && counter <= dist) {
                        uint32_t source_end = source + (counter & ~7u);
                        do {
                            memmove(m + out_cur, m + source, 8);
                            out_cur += 8;
                        } while ((source += 8) < source_end);
                        if ((counter &= 7) < 3) {
                            if (counter) {
                                m[out_cur] = m[source];
                                if (counter > 1)
                                    m[out_cur + 1] = m[source + 1];
                                out_cur += counter;
                            }
                            continue;
                        }
                    }

                    do {
                        m[out_cur] = m[source];
                        m[out_cur + 1] = m[source + 1];
                        m[out_cur + 2] = m[source + 2];
                        out_cur += 3;
                        source += 3;
                    } while ((int32_t)(counter -= 3) > 2);
                    if ((int32_t)counter > 0) {
                        m[out_cur] = m[source];
                        if ((int32_t)counter > 1)
                            m[out_cur + 1] = m[source + 1];
                        out_cur += counter;
                    }
                }
            }
        } while (!(r->final & 1));

        if (flags & PARSE_ZLIB_HEADER) {
            SKIP_BITS(32, num_bits & 7);
            for (counter = 0; counter < 4; ++counter) {
                uint32_t s;
                if (num_bits)
                    GET_BITS(41, s, 8);
                else
                    GET_BYTE(42, s);
                r->z_adler32 = r->z_adler32 << 8 | s;
            }
        }

        RETURN_FOREVER(34, STATUS_DONE);
    }

exit:
    r->num_bits = num_bits;
    r->bit_buf = bit_buf;
    r->dist = dist;
    r->counter = counter;
    r->num_extra = num_extra;
    r->dist_from_out_buf_start = dist_from_out_buf_start;
    *in_size = in_cur - in_next;
    *out_size = out_cur - out_next;

    if (flags & (PARSE_ZLIB_HEADER | COMPUTE_ADLER32) && status >= 0) {
        const uint8_t *at = m + out_next;
        uint32_t length = out_cur - out_next, block = length % 5552;
        uint32_t s1 = r->check_adler32 & 0xffff, s2 = r->check_adler32 >> 16;

        while (length) {
            for (uint32_t i = 0; i < block; ++i)
                s1 += *at++, s2 += s1;
            s1 %= 65521, s2 %= 65521;
            length -= block;
            block = 5552;
        }

        r->check_adler32 = (s2 << 16) + s1;
        if (status == STATUS_DONE && flags & PARSE_ZLIB_HEADER && r->check_adler32 != r->z_adler32)
            status = STATUS_ADLER32_MISMATCH;
    }

    return status;
}

// tinfl_decompress: r in ecx, in_next in edx, the rest on the stack (caller pops)
STAND_IN(00aa6270, "558bec81ece8000000a1b403c20033c58945fc8b45085356")
{
    int32_t status = archive_inflate((Inflator *)GUEST(c->ecx), (uint8_t *)GUEST(0), c->edx, (uint32_t *)GUEST(arg(c, 0)),
                                     arg(c, 1), arg(c, 2), (uint32_t *)GUEST(arg(c, 3)), arg(c, 4));
    cdecl_return(c, (uint32_t)status);
}

uint32_t archive_chunk(Isaac *isaac, Inflator *inflator, uint8_t *stored, uint8_t *m, uint32_t out,
                       uint32_t out_size, uint32_t in, uint32_t in_size, bool last)
{
    if (*stored || (*stored = !last && in_size == out_size)) {
        memcpy(m + out, m + in, in_size);
        archive_cipher(isaac, m + out, in_size);
        return in_size;
    }

    archive_inflate(inflator, m, in, &in_size, out, out, &out_size, last ? 0 : HAS_MORE_INPUT);
    return out_size;
}

// Chunks::read, thiscall on the isaac state; decompressor at +12, stored flag at +16
STAND_IN(00aaaa20, "558bec518a5518538bd98b4d0c578b7d14897dfc8a431089")
{
    uint32_t self = c->ecx, isaac = ld32(self), inflator = ld32(self + 12);
    uint32_t produced = archive_chunk((Isaac *)GUEST(isaac), (Inflator *)GUEST(inflator), (uint8_t *)GUEST(self + 16),
                                      (uint8_t *)GUEST(0), arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4) & 0xff);
    stdcall_return(c, produced, 5);
}
