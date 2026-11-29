#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "files.h"
#include "ucrt.h"

// FILE as the ucrt lays it out: c++ stream code inlined into the game reads and fills the buffer
// through these
enum {
    FILE_PTR = 0,
    FILE_BASE = 4,
    FILE_COUNT = 8,
    FILE_FLAGS = 12,
    FILE_FD = 16,
    FILE_CHARBUF = 20,
    FILE_BUFSIZ = 24,
    FILE_SIZE = 56,
    BUFFER_SIZE = 4096,
    STREAMS = 512,
    MODE_TEXT = 0x4000,
    MODE_BINARY = 0x8000,
};

typedef enum { IDLE, READING, WRITING } Direction;

typedef struct Stream {
    uint32_t file;
    int fd;
    int readable, writable, append, text, eof, error;
    Direction direction;
} Stream;

static Stream *g_streams[STREAMS];
static uint32_t g_default_mode = MODE_TEXT;
static uint32_t g_commode;

static uint32_t base(const Stream *s) { return ld32(s->file + FILE_BASE); }
static uint32_t pointer(const Stream *s) { return ld32(s->file + FILE_PTR); }
static int32_t count(const Stream *s) { return (int32_t)ld32(s->file + FILE_COUNT); }
static uint32_t buffer_size(const Stream *s) { return ld32(s->file + FILE_BUFSIZ); }

static void set_buffer(const Stream *s, uint32_t at, int32_t remaining)
{
    st32(s->file + FILE_PTR, at);
    st32(s->file + FILE_COUNT, (uint32_t)remaining);
}

static Stream *stream(uint32_t file)
{
    uint32_t fd = file ? ld32(file + FILE_FD) : STREAMS;
    return fd < STREAMS && g_streams[fd] && g_streams[fd]->file == file ? g_streams[fd] : 0;
}

static Stream *open_stream(int fd, int readable, int writable, int append, int text)
{
    int index = 0;
    while (index < STREAMS && g_streams[index])
        index++;

    if (index == STREAMS)
        return 0;

    Stream *s = calloc(1, sizeof *s);
    *s = (Stream){.file = rt_calloc(1, FILE_SIZE), .fd = fd, .readable = readable, .writable = writable,
                  .append = append, .text = text};

    uint32_t buffer = rt_malloc(BUFFER_SIZE);
    st32(s->file + FILE_BASE, buffer);
    st32(s->file + FILE_BUFSIZ, BUFFER_SIZE);
    st32(s->file + FILE_FD, (uint32_t)index);
    set_buffer(s, buffer, 0);

    g_streams[index] = s;
    return s;
}

// flush what the guest wrote (through us or inline), widening newlines in text mode
static int flush(Stream *s)
{
    if (s->direction != WRITING)
        return 0;

    uint32_t length = pointer(s) - base(s);
    const char *data = (const char *)GUEST(base(s));
    int failed = 0;

    if (s->append)
        lseek(s->fd, 0, SEEK_END);

    for (uint32_t done = 0; done < length && !failed;) {
        const char *newline = s->text ? memchr(data + done, '\n', length - done) : 0;
        uint32_t run = newline ? (uint32_t)(newline - (data + done)) : length - done;

        failed = write(s->fd, data + done, run) != (ssize_t)run || (newline && write(s->fd, "\r\n", 2) != 2);
        done += run + (newline ? 1 : 0);
    }

    s->direction = IDLE;
    set_buffer(s, base(s), 0);
    s->error |= failed;
    return failed ? -1 : 0;
}

// text mode: crlf becomes lf, a trailing cr waits for the next byte, ctrl+z ends the file
static int fill(Stream *s)
{
    if (flush(s) || s->eof)
        return 0;

    char *buffer = (char *)GUEST(base(s));
    ssize_t length = read(s->fd, buffer, buffer_size(s));

    if (length <= 0) {
        s->eof = length == 0;
        s->error |= length < 0;
        return 0;
    }

    if (s->text) {
        ssize_t out = 0;

        for (ssize_t in = 0; in < length; in++) {
            char byte = buffer[in];

            if (byte == 0x1a) {
                lseek(s->fd, in - length, SEEK_CUR);
                s->eof = out == 0;
                break;
            }

            if (byte == '\r') {
                char next;

                if (in + 1 < length)
                    next = buffer[in + 1];
                else if (read(s->fd, &next, 1) != 1)
                    next = 0;
                else if (next != '\n')
                    lseek(s->fd, -1, SEEK_CUR);

                if (next == '\n') {
                    in += in + 1 < length;
                    byte = '\n';
                }
            }

            buffer[out++] = byte;
        }

        length = out;
    }

    s->direction = READING;
    set_buffer(s, base(s), (int32_t)length);
    return (int)length;
}

static int64_t tell(Stream *s)
{
    int64_t position = lseek(s->fd, 0, SEEK_CUR);

    if (position < 0)
        return -1;

    const char *buffer = (const char *)GUEST(base(s));
    uint32_t start = pointer(s) - base(s);

    if (s->direction == READING) {
        int64_t remaining = count(s);
        for (int32_t i = 0; s->text && i < count(s); i++)
            remaining += buffer[start + i] == '\n';
        return position - remaining;
    }

    if (s->direction == WRITING) {
        int64_t pending = start;
        for (uint32_t i = 0; s->text && i < start; i++)
            pending += buffer[i] == '\n';
        return (s->append ? lseek(s->fd, 0, SEEK_END) : position) + pending;
    }

    return position;
}

static int seek(Stream *s, int64_t offset, int origin)
{
    if (origin == SEEK_CUR) {
        offset += tell(s);
        origin = SEEK_SET;
    }

    flush(s);
    s->direction = IDLE;
    s->eof = 0;
    set_buffer(s, base(s), 0);
    return lseek(s->fd, offset, origin) < 0 ? -1 : 0;
}

static int get(Stream *s)
{
    if (count(s) <= 0 && (s->direction == WRITING || !fill(s)))
        return -1;

    uint32_t at = pointer(s);
    set_buffer(s, at + 1, count(s) - 1);
    return ld8(at);
}

static int put(Stream *s, uint8_t byte)
{
    if (s->direction != WRITING) {
        if (s->direction == READING)
            seek(s, 0, SEEK_CUR);
        s->direction = WRITING;
        set_buffer(s, base(s), (int32_t)buffer_size(s));
    }

    if (count(s) <= 0 && flush(s))
        return -1;

    if (s->direction != WRITING) {
        s->direction = WRITING;
        set_buffer(s, base(s), (int32_t)buffer_size(s));
    }

    uint32_t at = pointer(s);
    st8(at, byte);
    set_buffer(s, at + 1, count(s) - 1);
    return byte;
}

static void close_stream(Stream *s)
{
    flush(s);
    if (s->fd > 2)
        close(s->fd);

    g_streams[ld32(s->file + FILE_FD)] = 0;
    rt_free(base(s));
    rt_free(s->file);
    free(s);
}

static void standard_streams(void)
{
    if (!g_streams[0]) {
        open_stream(0, 1, 0, 0, 1);
        open_stream(1, 0, 1, 0, 1);
        open_stream(2, 0, 1, 0, 1);
    }
}

// for readers that want the stream's file directly
int ucrt_stream_fd(uint32_t file)
{
    const Stream *s = stream(file);
    return s ? s->fd : -1;
}

int ucrt_stream_write(uint32_t file, const char *data, size_t length)
{
    Stream *s = stream(file);

    if (!s || !s->writable)
        return -1;

    for (size_t i = 0; i < length; i++)
        if (put(s, (uint8_t)data[i]) < 0)
            return -1;

    return 0;
}

void ucrt_flush_all(void)
{
    for (int i = 0; i < STREAMS; i++)
        if (g_streams[i])
            flush(g_streams[i]);
}

// r, w or a, then + b t x, and flags the ucrt takes and we ignore
uint32_t ucrt_open(Cpu *c, const char *name, const char *mode)
{
    bool readable = mode[0] == 'r', writable = mode[0] != 'r', append = mode[0] == 'a';
    bool text_mode = g_default_mode != MODE_BINARY, update = false, exclusive = false;
    char path[1024];

    if (!strchr("rwa", mode[0]) || !mode[0]) {
        st32(c->fs + TEB_ERRNO, EINVAL);
        return 0;
    }

    for (const char *f = mode + 1; *f && *f != ','; f++) {
        update |= *f == '+';
        exclusive |= *f == 'x';
        text_mode = *f == 'b' ? false : *f == 't' ? true : text_mode;
    }

    if (!win32_host_path(name, path, sizeof path)) {
        st32(c->fs + TEB_ERRNO, ENOENT);
        return 0;
    }

    int flags = (update ? O_RDWR : readable ? O_RDONLY : O_WRONLY) | (mode[0] == 'w' ? O_CREAT | O_TRUNC : 0) |
                (append ? O_CREAT : 0) | (exclusive ? O_EXCL : 0);
    int fd = open(path, flags | O_CLOEXEC, 0644);

    if (fd < 0) {
        st32(c->fs + TEB_ERRNO, ucrt_errno(errno));
        return 0;
    }

    standard_streams();
    Stream *s = open_stream(fd, readable || update, writable || update, append, text_mode);

    if (!s) {
        close(fd);
        st32(c->fs + TEB_ERRNO, EMFILE);
        return 0;
    }

    return s->file;
}

CDECL(ucrt, fopen, uint32_t name, uint32_t mode) { return ucrt_open(c, text(name), text(mode)); }

int ucrt_seek(uint32_t file, int64_t offset, int origin)
{
    Stream *s = stream(file);
    return s ? seek(s, offset, origin) : -1;
}

void ucrt_close(uint32_t file)
{
    Stream *s = stream(file);

    if (s)
        close_stream(s);
}

CDECL(ucrt, fclose, uint32_t file)
{
    Stream *s = stream(file);

    if (!s)
        return (uint32_t)-1;

    int failed = s->error;
    close_stream(s);
    return failed ? (uint32_t)-1 : 0;
}

CDECL(ucrt, fread, uint32_t data, uint32_t size, uint32_t items, uint32_t file)
{
    Stream *s = stream(file);
    uint64_t total = (uint64_t)size * items, done = 0;

    if (!s || !total || !s->readable)
        return 0;

    while (done < total) {
        if (count(s) <= 0 && !fill(s))
            break;

        uint32_t chunk = (uint32_t)(total - done < (uint64_t)count(s) ? total - done : (uint64_t)count(s));
        memcpy((void *)GUEST(data + done), (const void *)GUEST(pointer(s)), chunk);
        set_buffer(s, pointer(s) + chunk, count(s) - (int32_t)chunk);
        done += chunk;
    }

    return (uint32_t)(done / size);
}

CDECL(ucrt, fwrite, uint32_t data, uint32_t size, uint32_t items, uint32_t file)
{
    Stream *s = stream(file);
    uint64_t total = (uint64_t)size * items, done = 0;

    if (!s || !total || !s->writable)
        return 0;

    while (done < total && put(s, ld8(data + (uint32_t)done)) >= 0)
        done++;

    return (uint32_t)(done / size);
}

CDECL(ucrt, fgetc, uint32_t file)
{
    Stream *s = stream(file);
    return s && s->readable ? (uint32_t)get(s) : (uint32_t)-1;
}

CDECL(ucrt, fputc, uint32_t character, uint32_t file)
{
    Stream *s = stream(file);
    return s && s->writable ? (uint32_t)put(s, (uint8_t)character) : (uint32_t)-1;
}

// ungetc steps back in the buffer; an empty one gets a slot first
CDECL(ucrt, ungetc, uint32_t character, uint32_t file)
{
    Stream *s = stream(file);

    if (!s || (int32_t)character == -1 || s->direction == WRITING)
        return (uint32_t)-1;

    if (pointer(s) == base(s)) {
        if (count(s) > 0)
            return (uint32_t)-1;
        set_buffer(s, base(s) + 1, 0);
    }

    s->direction = READING;
    s->eof = 0;
    set_buffer(s, pointer(s) - 1, count(s) + 1);
    st8(pointer(s), (uint8_t)character);
    return (uint8_t)character;
}

CDECL(ucrt, fflush, uint32_t file)
{
    if (file) {
        Stream *s = stream(file);
        return s ? (uint32_t)flush(s) : (uint32_t)-1;
    }

    ucrt_flush_all();
    return 0;
}

CDECL(ucrt, fseek, uint32_t file, int32_t offset, int32_t origin)
{
    Stream *s = stream(file);
    return s ? (uint32_t)seek(s, offset, origin) : (uint32_t)-1;
}

CDECL(ucrt, ftell, uint32_t file)
{
    Stream *s = stream(file);
    int64_t position = s ? tell(s) : -1;
    return position < 0 || position > 0x7fffffff ? (uint32_t)-1 : (uint32_t)position;
}

void w32_ucrt__fseeki64(Cpu *c)
{
    Stream *s = stream(arg(c, 0));
    int64_t offset = (int64_t)((uint64_t)arg(c, 2) << 32 | arg(c, 1));
    cdecl_return(c, s ? (uint32_t)seek(s, offset, (int)arg(c, 3)) : (uint32_t)-1);
}

CDECL(ucrt, fgetpos, uint32_t file, uint32_t position)
{
    Stream *s = stream(file);
    int64_t at = s ? tell(s) : -1;

    if (at < 0)
        return (uint32_t)-1;

    st64(position, (uint64_t)at);
    return 0;
}

CDECL(ucrt, fsetpos, uint32_t file, uint32_t position)
{
    Stream *s = stream(file);
    return s ? (uint32_t)seek(s, (int64_t)ld64(position), SEEK_SET) : (uint32_t)-1;
}

// _IOFBF 0, _IOLBF 0x40, _IONBF 4; unbuffered goes through _charbuf
CDECL(ucrt, setvbuf, uint32_t file, uint32_t buffer, uint32_t mode, uint32_t size)
{
    Stream *s = stream(file);

    if (!s || (mode != 0 && mode != 0x40 && mode != 4))
        return (uint32_t)-1;

    flush(s);
    rt_free(base(s));

    uint32_t area = mode == 4 ? s->file + FILE_CHARBUF : buffer ? buffer : rt_malloc(size ? size : BUFFER_SIZE);
    st32(s->file + FILE_BASE, area);
    st32(s->file + FILE_BUFSIZ, mode == 4 ? 1 : size ? size : BUFFER_SIZE);
    set_buffer(s, area, 0);
    return 0;
}

CDECL(ucrt, _get_stream_buffer_pointers, uint32_t file, uint32_t base_out, uint32_t pointer_out, uint32_t count_out)
{
    if (base_out)
        st32(base_out, file + FILE_BASE);
    if (pointer_out)
        st32(pointer_out, file + FILE_PTR);
    if (count_out)
        st32(count_out, file + FILE_COUNT);
    return 0;
}

CDECL(ucrt, __acrt_iob_func, uint32_t index)
{
    standard_streams();
    return index < 3 ? g_streams[index]->file : 0;
}

CDECL(ucrt, _fileno, uint32_t file) { return file ? ld32(file + FILE_FD) : (uint32_t)-1; }
CDECL(ucrt, _get_osfhandle, uint32_t fd) { return fd < 3 ? (uint32_t)-10 - fd : 0x10000 + fd * 4; }
CDECL(ucrt, _lock_file, uint32_t file) { return 0; }
CDECL(ucrt, _unlock_file, uint32_t file) { return 0; }

CDECL(ucrt, _set_fmode, uint32_t mode)
{
    if (mode != MODE_TEXT && mode != MODE_BINARY)
        return EINVAL;

    g_default_mode = mode;
    return 0;
}

CDECL(ucrt, __p__commode)
{
    if (!g_commode)
        g_commode = rt_calloc(1, 4);

    return g_commode;
}
