#pragma once

#include <stdbool.h>
#include <stdint.h>

// the codecs' state as the game's 32-bit build lays it out

// used count, results, memory, then a b c
typedef struct Isaac {
    uint32_t count, results[256], memory[256], a, b, c;
} Isaac;

// miniz 1.15's tinfl_decompressor with 32-bit size_t and bit buffer
typedef struct Huffman {
    uint8_t code_size[288];
    int16_t look_up[1024], tree[576];
} Huffman;

typedef struct Inflator {
    uint32_t state, num_bits, zhdr0, zhdr1, z_adler32, final, type, check_adler32, dist, counter, num_extra,
        table_sizes[3], bit_buf, dist_from_out_buf_start;
    Huffman tables[3];
    uint8_t raw_header[4], len_codes[288 + 32 + 137];
} Inflator;

void archive_seed(Isaac *s, uint32_t seed);

// a first chunk that fills the buffer is stored xored; the rest inflate into it as a ring
uint32_t archive_chunk(Isaac *isaac, Inflator *inflator, uint8_t *stored, uint8_t *m, uint32_t out,
                       uint32_t out_size, uint32_t in, uint32_t in_size, bool last);
