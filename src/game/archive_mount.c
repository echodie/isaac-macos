#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "archive.h"
#include "ucrt.h"
#include "win32.h"

// mounting checksums every entry, which means reading all the game data on every start. entries are
// independent, so host readers sum them in parallel over a mapped file. anything they don't read
// exactly like the game (lzw, the static key, nested archives, odd sizes) still goes through the
// game's reader
enum {
    SLOTS = 0xc5efa4,
    SLOT_COUNT = 0xc5f0a4,
    TABLE = 0xc5f0a8,
    FILESYS = 0xc5ef70,
    ARCHIVES = 0xc5efa0,
    FILE_VTABLE = 0xbc2260,
    RESOLVE = 0xa30820,
    OPEN_FILE = 0xa31580,
    OPEN_ARCHIVED = 0xa31620,
    ARCHIVED_FILE = 0xa88450,
    ARCHIVED_FILE_END = 0xa88580,
    LOG = 0xa2a6e0,
    FREE = 0xa841a0,
    NEW = 0xa28890,
    DELETE = 0xb0f9f9,
    FAILED_TO_OPEN = 0xba575c,
    TOO_MANY = 0xba5710,
    CHECKSUM_INVALID = 0xba57b8,
    TABLE_FULL = 0xba5780,
    LOG_ERROR = 8,
    ARCHIVED_FILE_SIZE = 0xc2c,
    ENTRY_SIZE = 0x1c,
    SUM_BUFFER = 512,
};

static void say(Cpu *c, uint32_t format, int count, const uint32_t *values)
{
    uint32_t args[5] = {LOG_ERROR, format};
    memcpy(args + 2, values, 4 * (size_t)count);
    win32_call(c, LOG, 0, true, 2 + count, args);
}

static void release(Cpu *c, uint32_t text)
{
    const uint32_t args[] = {0, 0, text};
    c->edx = 1;
    win32_call(c, FREE, 1, true, 3, args);
}

static uint32_t allocate(Cpu *c, uint32_t size) { return win32_call(c, NEW, 0, true, 1, &size); }

static void discard(Cpu *c, uint32_t object, uint32_t size)
{
    const uint32_t args[] = {object, size};
    win32_call(c, DELETE, 0, true, 2, args);
}

static uint32_t stream_read(Cpu *c, uint32_t stream, uint32_t to, uint32_t size, uint32_t count)
{
    const uint32_t args[] = {to, size, count};
    return win32_call(c, win32_virtual(stream, 5), stream, false, 3, args);
}

static uint32_t sum_words(uint32_t sum, const uint8_t *words, int32_t count)
{
    for (int32_t i = 0; i < count; i++) {
        uint32_t word;
        memcpy(&word, words + 4 * i, 4);
        sum = (sum >> 1) + word + (sum << 31);
    }

    return sum;
}

// host-side ArchivedFile: position in the entry, refilled a kilobyte at a time
typedef struct Reader {
    const uint8_t *file;
    uint64_t file_size, at;
    uint8_t type, stored;
    bool eof, failed;
    uint32_t size, position, available, taken, xorshift;
    Isaac isaac;
    Inflator inflator;
    uint8_t data[2048 + 1024];
} Reader;

enum { CHUNK = 0, OUT = 2048 };

static uint32_t file_read(Reader *r, uint8_t *to, uint32_t size)
{
    uint64_t left = r->at < r->file_size ? r->file_size - r->at : 0;
    uint32_t got = size < left ? size : (uint32_t)left;

    memcpy(to, r->file + r->at, got);
    r->at += got;
    return got;
}

// type 0: xorshift per word, some words reordered
static void unscramble(uint8_t *out, uint32_t *state)
{
    uint32_t s = *state;

    for (int i = 0; i < 1024; i += 4) {
        uint32_t w;
        memcpy(&w, out + i, 4);
        w ^= s;

        uint8_t b[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
        switch (s & 15) {
        case 2: out[i] = b[3], out[i + 1] = b[2], out[i + 2] = b[1], out[i + 3] = b[0]; break;
        case 9: out[i] = b[1], out[i + 1] = b[0], out[i + 2] = b[3], out[i + 3] = b[2]; break;
        case 13: out[i] = b[2], out[i + 1] = b[3], out[i + 2] = b[0], out[i + 3] = b[1]; break;
        default: memcpy(out + i, b, 4); break;
        }

        s ^= s << 8;
        s ^= s >> 9;
        s ^= s << 23;
    }

    *state = s;
}

static void refill(Reader *r)
{
    if (r->position >= r->size) {
        r->eof = true;
        return;
    }

    uint8_t *out = r->data + OUT;

    if (r->type == 2) {
        uint32_t word, size;

        if (file_read(r, (uint8_t *)&word, 4) != 4 || (size = word & 0x7fffffff) >= 0x800 ||
            (r->stored && size > 1024) || file_read(r, r->data + CHUNK, size) != size) {
            r->failed = r->eof = true;
            return;
        }

        r->available = archive_chunk(&r->isaac, &r->inflator, &r->stored, r->data, OUT, 1024, CHUNK, size, word >> 31);
    } else {
        uint32_t size = (r->size - r->position + 3) & ~3u;
        r->available = file_read(r, out, size < 1024 ? size : 1024);
        unscramble(out, &r->xorshift);
    }

    r->taken = 0;
}

static uint32_t reader_read(Reader *r, uint8_t *to, uint32_t want)
{
    uint32_t left = r->taken < r->available ? r->available - r->taken : 0;
    uint32_t done = want < left ? want : left;

    memcpy(to, r->data + OUT + r->taken, done);
    r->position += done;
    r->taken += done;

    while (done < want && !r->eof) {
        refill(r);
        if (r->eof)
            break;

        uint32_t take = want - done < r->available ? want - done : r->available;
        memcpy(to + done, r->data + OUT, take);
        r->position += take;
        r->taken += take;
        done += take;
    }

    return done;
}

typedef struct Mapping {
    const uint8_t *data;
    uint64_t size;
} Mapping;

static bool host_sum(Mapping file, uint8_t type, uint32_t seed, uint32_t offset, uint32_t size, uint32_t *sum)
{
    Reader *r = calloc(1, sizeof *r);
    uint8_t buffer[SUM_BUFFER] = {0};

    r->file = file.data;
    r->file_size = file.size;
    r->at = offset;
    r->type = type;
    r->size = size;

    if (type == 2)
        archive_seed(&r->isaac, seed);
    else
        r->xorshift = (seed ^ 0xf9524287) | 1;

    uint32_t total = 0xababeb98;
    int32_t remaining = (int32_t)size, want, got;

    do {
        want = remaining > SUM_BUFFER ? SUM_BUFFER : remaining;
        got = (int32_t)reader_read(r, buffer, (uint32_t)want);
        total = sum_words(total, buffer, (got + 3) / 4);
        remaining -= want;
    } while (remaining > 0 && got == want && !r->failed);

    bool read = !r->failed;
    free(r);

    *sum = total;
    return read;
}

// falls back to the game's own reader
static uint32_t guest_sum(Cpu *c, uint32_t entry, uint32_t file, uint32_t buffer)
{
    win32_call(c, ARCHIVED_FILE, file, false, 1, &entry);
    memset(text(buffer), 0, SUM_BUFFER);

    uint32_t total = 0xababeb98;
    int32_t remaining = (int32_t)ld32(ld32(file + 12) + 16), want, got;

    do {
        want = remaining > SUM_BUFFER ? SUM_BUFFER : remaining;
        const uint32_t args[] = {buffer, 1, (uint32_t)want};
        got = (int32_t)win32_call(c, win32_virtual(file, 5), file, false, 3, args);
        total = sum_words(total, (const uint8_t *)text(buffer), (got + 3) / 4);
        remaining -= want;
    } while (remaining > 0 && got == want);

    win32_call(c, ARCHIVED_FILE_END, file, false, 0, 0);
    return total;
}

// only types 0 and 2 that aren't nested in another archive get read on the host
static Mapping host_file(Cpu *c, uint32_t slot, uint32_t stream)
{
    uint8_t type = ld8(SLOTS + 8 * slot + 4);
    Mapping none = {0};

    if ((type != 0 && type != 2) || ld32(stream) != FILE_VTABLE || ld32(stream + 4))
        return none;

    uint32_t path = ld32(SLOTS + 8 * slot);
    uint32_t resolved = win32_call(c, RESOLVE, FILESYS, false, 1, &path);
    const uint32_t args[] = {resolved, 0};
    bool archived = win32_call(c, OPEN_ARCHIVED, ARCHIVES, false, 2, args) & 0xff;

    if (resolved)
        release(c, resolved);

    int fd = archived ? -1 : ucrt_stream_fd(ld32(stream + 12));
    struct stat info;

    if (fd < 0 || fstat(fd, &info) || !info.st_size)
        return none;

    void *data = mmap(0, (size_t)info.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    return data == MAP_FAILED ? none : (Mapping){data, (uint64_t)info.st_size};
}

typedef struct Entry {
    uint32_t entry, sum;
    bool summed;
} Entry;

static void insert(Cpu *c, uint32_t entry, uint32_t name)
{
    uint32_t key = ld32(entry + 4), at = key & 0x7fff, probes = 0, held;

    while ((held = ld32(TABLE + 4 * at))) {
        if (ld32(held + 4) == key && ld32(held + 8) == ld32(entry + 8))
            break;
        if (probes++ >= 0x8000)
            break;
        at = (at + 1) & 0x7fff;
    }

    if (probes >= 0x8000) {
        const uint32_t values[] = {key, ld32(entry + 8), name};
        say(c, TABLE_FULL, 3, values);
        discard(c, entry, ENTRY_SIZE);
        return;
    }

    st32(TABLE + 4 * at, entry);
}

static uint32_t mount(Cpu *c, uint32_t name, uint32_t expected, uint16_t expected_count, uint32_t scratch)
{
    uint32_t path = win32_call(c, RESOLVE, FILESYS, false, 1, &name);

    if (!path) {
        say(c, FAILED_TO_OPEN, 1, &name);
        return 0;
    }

    uint32_t slots = ld32(SLOT_COUNT), slot = 0;

    if (slots) {
        while (slot < slots && strcmp(text(ld32(SLOTS + 8 * slot)), text(path)))
            slot++;

        if (slot >= 32) {
            say(c, TOO_MANY, 1, &name);
            release(c, path);
            return 0;
        }
    }

    st32(SLOTS + 8 * slot, path);
    st32(scratch, 0);

    const uint32_t open_file[] = {path, scratch};
    win32_call(c, OPEN_FILE, 0, false, 2, open_file);

    if (!ld32(scratch)) {
        const uint32_t open_archived[] = {ld32(SLOTS + 8 * slot), scratch};
        win32_call(c, OPEN_ARCHIVED, ARCHIVES, false, 2, open_archived);
    }

    uint32_t stream = ld32(scratch);

    if (!stream) {
        say(c, FAILED_TO_OPEN, 1, &name);
        if (ld32(SLOTS + 8 * slot)) {
            release(c, ld32(SLOTS + 8 * slot));
            st32(SLOTS + 8 * slot, 0);
        }
        return 0;
    }

    stream_read(c, stream, scratch + 4, 1, 7);
    st8(scratch + 12, 0);
    stream_read(c, stream, scratch + 12, 1, 1);
    st8(SLOTS + 8 * slot + 4, ld8(scratch + 12));
    st32(scratch + 16, 0);
    stream_read(c, stream, scratch + 16, 4, 1);
    st32(scratch + 20, 0);
    stream_read(c, stream, scratch + 20, 2, 1);

    const uint32_t seek[] = {ld32(scratch + 16), 0};
    win32_call(c, win32_virtual(stream, 3), stream, false, 2, seek);

    uint16_t count = ld16(scratch + 20);
    Entry *entries = calloc(count ? count : 1, sizeof *entries);

    for (uint16_t i = 0; i < count; i++) {
        uint32_t entry = allocate(c, ENTRY_SIZE);
        st32(entry, slot);

        for (uint32_t k = 1; k <= 5; k++) {
            st32(scratch + 24, 0);
            stream_read(c, stream, scratch + 24, 4, 1);
            st32(entry + 4 * k, ld32(scratch + 24));
        }

        st8(entry + 24, i < expected_count && ld32(expected + 4 * i) == ld32(entry + 20));
        entries[i].entry = entry;
    }

    Mapping file = count ? host_file(c, slot, stream) : (Mapping){0};

    if (file.data) {
        uint8_t type = ld8(SLOTS + 8 * slot + 4);
        dispatch_queue_t queue = dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0);

        dispatch_apply(count, queue, ^(size_t i) {
            uint32_t entry = entries[i].entry;
            entries[i].summed =
                host_sum(file, type, ld32(entry + 8), ld32(entry + 12), ld32(entry + 16), &entries[i].sum);
        });

        munmap((void *)file.data, (size_t)file.size);
    }

    uint32_t reader = 0, buffer = 0;

    for (uint16_t i = 0; i < count; i++) {
        uint32_t entry = entries[i].entry, sum = entries[i].sum;

        if (!entries[i].summed) {
            if (!reader) {
                reader = allocate(c, ARCHIVED_FILE_SIZE);
                buffer = allocate(c, SUM_BUFFER);
            }
            sum = guest_sum(c, entry, reader, buffer);
        }

        if (sum != ld32(entry + 20)) {
            const uint32_t values[] = {ld32(entry + 4), ld32(entry + 8), name};
            say(c, CHECKSUM_INVALID, 3, values);
            discard(c, entry, ENTRY_SIZE);
        } else
            insert(c, entry, name);
    }

    if (reader) {
        discard(c, buffer, SUM_BUFFER);
        discard(c, reader, ARCHIVED_FILE_SIZE);
    }

    free(entries);

    const uint32_t deleting = 1;
    win32_call(c, win32_virtual(stream, 0), stream, false, 1, &deleting);

    if (ld32(SLOT_COUNT) < slot + 1)
        st32(SLOT_COUNT, slot + 1);

    return slot + 1;
}

// Archives::mount(name, expected, count), stdcall
STAND_IN(00a31090, "558bec6aff68e02db30064a1000000005081ec600e0000a1")
{
    uint32_t name = arg(c, 0), expected = arg(c, 1), expected_count = arg(c, 2) & 0xffff;
    uint32_t esp = c->esp;

    c->esp -= 32;
    uint32_t mounted = mount(c, name, expected, (uint16_t)expected_count, c->esp);
    c->esp = esp;

    stdcall_return(c, mounted, 3);
}
