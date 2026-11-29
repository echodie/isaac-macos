#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "handles.h"
#include "system.h"
#include "win32.h"

enum {
    INVALID_HANDLE = 0xffffffffu,
    INVALID_ATTRIBUTES = 0xffffffffu,
    GENERIC_READ = 0x80000000u,
    GENERIC_WRITE = 0x40000000u,
    CREATE_NEW = 1,
    CREATE_ALWAYS = 2,
    OPEN_EXISTING = 3,
    OPEN_ALWAYS = 4,
    TRUNCATE_EXISTING = 5,
    FLAG_DELETE_ON_CLOSE = 0x04000000,
    ATTRIBUTE_READONLY = 0x01,
    ATTRIBUTE_DIRECTORY = 0x10,
    ATTRIBUTE_ARCHIVE = 0x20,
    LOCKFILE_FAIL_IMMEDIATELY = 1,
    LOCKFILE_EXCLUSIVE_LOCK = 2,
    MOVEFILE_REPLACE_EXISTING = 1,
    MOVEFILE_WRITE_THROUGH = 8,
    ERROR_NO_MORE_FILES = 18,
    ERROR_LOCK_VIOLATION = 33,
    ERROR_NOT_LOCKED = 158,
    ERROR_ALREADY_EXISTS = 183,
};

typedef struct File {
    int fd;
    char *delete_on_close;
} File;

static uint32_t failed(const Cpu *c, uint32_t error, uint32_t result)
{
    set_last_error(c, error);
    return result;
}

static bool host_path(const Cpu *c, uint32_t name, char *host, size_t size)
{
    if (win32_host_path(text(name), host, size))
        return true;

    set_last_error(c, 3);
    return false;
}

static void close_file(void *object)
{
    File *file = object;

    if (file->fd > 2)
        close(file->fd);

    if (file->delete_on_close)
        unlink(file->delete_on_close);

    free(file->delete_on_close);
    free(file);
}

static uint32_t file_handle(int fd, const char *delete_on_close)
{
    File *file = malloc(sizeof *file);
    *file = (File){fd, delete_on_close ? strdup(delete_on_close) : 0};
    return win32_handle_new(HANDLE_FILE, file, close_file);
}

STDCALL(kernel32, GetStdHandle, int32_t which)
{
    static uint32_t handles[3];
    uint32_t index = (uint32_t)(-10 - which);

    if (index > 2)
        return failed(c, 6, INVALID_HANDLE);

    if (!handles[index])
        handles[index] = file_handle((int)index, 0);

    return handles[index];
}

STDCALL(kernel32, CreateFileA, uint32_t name, uint32_t access, uint32_t share, uint32_t security, uint32_t creation,
        uint32_t flags, uint32_t template)
{
    char host[1024];
    struct stat info;

    if (!host_path(c, name, host, sizeof host))
        return INVALID_HANDLE;

    bool existed = stat(host, &info) == 0, directory = existed && S_ISDIR(info.st_mode);
    bool reading = access & GENERIC_READ, writing = access & GENERIC_WRITE;
    int mode = directory || !writing ? O_RDONLY : reading ? O_RDWR : O_WRONLY;

    switch (creation) {
    case CREATE_NEW: mode |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: mode |= O_CREAT | O_TRUNC; break;
    case OPEN_ALWAYS: mode |= O_CREAT; break;
    case TRUNCATE_EXISTING: mode |= O_TRUNC; break;
    case OPEN_EXISTING: break;
    default: return failed(c, 87, INVALID_HANDLE);
    }

    int fd = open(host, mode | O_CLOEXEC, 0644);

    if (fd < 0)
        return failed(c, win32_error(errno, host), INVALID_HANDLE);

    set_last_error(c, existed && (creation == CREATE_ALWAYS || creation == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : 0);
    return file_handle(fd, flags & FLAG_DELETE_ON_CLOSE ? host : 0);
}

// FILETIME: 100ns ticks since 1601
static void store_filetime(uint32_t to, struct timespec time)
{
    if (to)
        st64(to, ((uint64_t)time.tv_sec + 11644473600ull) * 10000000 + (uint64_t)time.tv_nsec / 100);
}

STDCALL(kernel32, GetFileTime, uint32_t handle, uint32_t creation, uint32_t access, uint32_t write)
{
    File *file = win32_handle(handle, HANDLE_FILE);
    struct stat info;

    if (!file)
        return failed(c, 6, 0);

    if (fstat(file->fd, &info))
        return failed(c, win32_error(errno, 0), 0);

    store_filetime(creation, info.st_birthtimespec);
    store_filetime(access, info.st_atimespec);
    store_filetime(write, info.st_mtimespec);
    return 1;
}

// byte-range locks are the host's advisory locks
static uint32_t lock(Cpu *c, uint32_t handle, uint32_t flags, uint32_t low, uint32_t high, uint32_t overlapped,
                     short type)
{
    File *file = win32_handle(handle, HANDLE_FILE);

    if (!file)
        return failed(c, 6, 0);

    uint64_t length = (uint64_t)high << 32 | low;
    struct flock range = {
        .l_start = (off_t)((uint64_t)ld32(overlapped + 12) << 32 | ld32(overlapped + 8)),
        .l_len = (off_t)length,
        .l_type = type,
        .l_whence = SEEK_SET,
    };

    if (type != F_UNLCK && !(flags & LOCKFILE_FAIL_IMMEDIATELY)) {
        rt_leave();
        int result = fcntl(file->fd, F_SETLKW, &range);
        rt_enter();
        return result ? failed(c, ERROR_LOCK_VIOLATION, 0) : 1;
    }

    if (fcntl(file->fd, F_SETLK, &range))
        return failed(c, type == F_UNLCK ? ERROR_NOT_LOCKED : ERROR_LOCK_VIOLATION, 0);

    return 1;
}

STDCALL(kernel32, LockFileEx, uint32_t handle, uint32_t flags, uint32_t reserved, uint32_t low, uint32_t high,
        uint32_t overlapped)
{
    return lock(c, handle, flags, low, high, overlapped, flags & LOCKFILE_EXCLUSIVE_LOCK ? F_WRLCK : F_RDLCK);
}

STDCALL(kernel32, UnlockFileEx, uint32_t handle, uint32_t reserved, uint32_t low, uint32_t high, uint32_t overlapped)
{
    return lock(c, handle, LOCKFILE_FAIL_IMMEDIATELY, low, high, overlapped, F_UNLCK);
}

static uint32_t attributes(const struct stat *info)
{
    uint32_t value = S_ISDIR(info->st_mode) ? ATTRIBUTE_DIRECTORY : ATTRIBUTE_ARCHIVE;
    return value | (info->st_mode & S_IWUSR ? 0 : ATTRIBUTE_READONLY);
}

STDCALL(kernel32, GetFileAttributesA, uint32_t name)
{
    char host[1024];
    struct stat info;

    if (!host_path(c, name, host, sizeof host))
        return INVALID_ATTRIBUTES;

    if (stat(host, &info))
        return failed(c, win32_error(errno, host), INVALID_ATTRIBUTES);

    return attributes(&info);
}

STDCALL(kernel32, CreateDirectoryA, uint32_t name, uint32_t security)
{
    char host[1024];

    if (!host_path(c, name, host, sizeof host))
        return 0;

    if (mkdir(host, 0755))
        return failed(c, errno == EEXIST ? ERROR_ALREADY_EXISTS : win32_error(errno, host), 0);

    return 1;
}

STDCALL(kernel32, DeleteFileA, uint32_t name)
{
    char host[1024];

    if (!host_path(c, name, host, sizeof host))
        return 0;

    return unlink(host) ? failed(c, win32_error(errno, host), 0) : 1;
}

STDCALL(kernel32, RemoveDirectoryA, uint32_t name)
{
    char host[1024];

    if (!host_path(c, name, host, sizeof host))
        return 0;

    return rmdir(host) ? failed(c, win32_error(errno, host), 0) : 1;
}

STDCALL(kernel32, MoveFileExA, uint32_t from, uint32_t to, uint32_t flags)
{
    char source[1024], target[1024];

    if (!host_path(c, from, source, sizeof source) || !host_path(c, to, target, sizeof target))
        return 0;

    if (!(flags & MOVEFILE_REPLACE_EXISTING) && access(target, F_OK) == 0)
        return failed(c, ERROR_ALREADY_EXISTS, 0);

    if (rename(source, target))
        return failed(c, win32_error(errno, source), 0);

    if (flags & MOVEFILE_WRITE_THROUGH) {
        int fd = open(target, O_RDONLY);
        if (fd >= 0) {
            fsync(fd);
            close(fd);
        }
    }
    return 1;
}

STDCALL(kernel32, WriteConsoleA, uint32_t handle, uint32_t buffer, uint32_t count, uint32_t written, uint32_t reserved)
{
    File *file = win32_handle(handle, HANDLE_FILE);
    ssize_t done = file ? write(file->fd, text(buffer), count) : -1;

    if (written)
        st32(written, done > 0 ? (uint32_t)done : 0);

    return done < 0 ? failed(c, 6, 0) : 1;
}

// directory listings sort like ntfs: by uppercase name, . and .. first
typedef struct Entry {
    char *name;
    struct stat info;
} Entry;

typedef struct Find {
    Entry *entries;
    size_t count, next;
} Find;

static int upper(int ch) { return ch >= 'a' && ch <= 'z' ? ch - 32 : ch; }

static bool matches(const char *pattern, const char *name)
{
    if (!*pattern)
        return !*name;

    if (*pattern == '*')
        return matches(pattern + 1, name) || (*name && matches(pattern, name + 1));

    if (!*name) {
        while (*pattern == '*')
            pattern++;
        if (*pattern == '.')
            for (pattern++; *pattern == '*'; pattern++)
                ;
        return !*pattern;
    }

    return (*pattern == '?' || upper((uint8_t)*pattern) == upper((uint8_t)*name)) && matches(pattern + 1, name + 1);
}

static int order(const void *a, const void *b)
{
    const char *x = ((const Entry *)a)->name, *y = ((const Entry *)b)->name;
    bool x_dots = !strcmp(x, ".") || !strcmp(x, ".."), y_dots = !strcmp(y, ".") || !strcmp(y, "..");

    if (x_dots != y_dots)
        return x_dots ? -1 : 1;

    for (; *x && upper((uint8_t)*x) == upper((uint8_t)*y); x++, y++)
        ;
    return upper((uint8_t)*x) - upper((uint8_t)*y);
}

static void close_find(void *object)
{
    Find *find = object;

    for (size_t i = 0; i < find->count; i++)
        free(find->entries[i].name);

    free(find->entries);
    free(find);
}

static Find *search(const char *windows, uint32_t *error)
{
    char full[1024], host[1024];

    if (!win32_full_path(windows, full, sizeof full)) {
        *error = 3;
        return 0;
    }

    char *slash = strrchr(full, '\\');
    const char *pattern = slash ? slash + 1 : full;
    char directory[1024];
    snprintf(directory, sizeof directory, "%.*s", slash ? (int)(slash - full) : 0, full);

    if (!win32_host_path(directory, host, sizeof host)) {
        *error = 3;
        return 0;
    }

    DIR *listing = opendir(host);

    if (!listing) {
        *error = errno == ENOENT || errno == ENOTDIR ? 3 : win32_error(errno, host);
        return 0;
    }

    Find *find = calloc(1, sizeof *find);
    bool root = strlen(directory) <= 2;

    for (struct dirent *entry; (entry = readdir(listing));) {
        bool dots = !strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..");

        if ((dots && root) || !matches(pattern, entry->d_name))
            continue;

        char path[2048];
        snprintf(path, sizeof path, "%s/%s", host, entry->d_name);

        Entry found = {.name = strdup(entry->d_name)};
        stat(path, &found.info);

        find->entries = realloc(find->entries, (find->count + 1) * sizeof *find->entries);
        find->entries[find->count++] = found;
    }

    closedir(listing);
    qsort(find->entries, find->count, sizeof *find->entries, order);

    if (!find->count) {
        close_find(find);
        *error = 2;
        return 0;
    }

    return find;
}

// WIN32_FIND_DATA: attributes, three filetimes, size halves, two reserved, name, 8.3 name
static void store_entry(uint32_t data, const Entry *entry, bool wide)
{
    st32(data, attributes(&entry->info));
    store_filetime(data + 4, entry->info.st_birthtimespec);
    store_filetime(data + 12, entry->info.st_atimespec);
    store_filetime(data + 20, entry->info.st_mtimespec);

    uint64_t size = S_ISDIR(entry->info.st_mode) ? 0 : (uint64_t)entry->info.st_size;
    st32(data + 28, (uint32_t)(size >> 32));
    st32(data + 32, (uint32_t)size);
    st32(data + 36, 0);
    st32(data + 40, 0);

    if (wide) {
        wide_from_utf8(data + 44, 260, entry->name);
        st16(data + 44 + 520, 0);
    } else {
        snprintf(text(data + 44), 260, "%s", entry->name);
        st8(data + 44 + 260, 0);
    }
}

static uint32_t find_first(Cpu *c, const char *pattern, uint32_t data, bool wide)
{
    uint32_t error = 0;
    Find *find = search(pattern, &error);

    if (!find)
        return failed(c, error, INVALID_HANDLE);

    store_entry(data, &find->entries[find->next++], wide);
    return win32_handle_new(HANDLE_FIND, find, close_find);
}

static uint32_t find_next(Cpu *c, uint32_t handle, uint32_t data, bool wide)
{
    Find *find = win32_handle(handle, HANDLE_FIND);

    if (!find)
        return failed(c, 6, 0);

    if (find->next == find->count)
        return failed(c, ERROR_NO_MORE_FILES, 0);

    store_entry(data, &find->entries[find->next++], wide);
    return 1;
}

STDCALL(kernel32, FindFirstFileA, uint32_t pattern, uint32_t data) { return find_first(c, text(pattern), data, false); }

STDCALL(kernel32, FindFirstFileW, uint32_t pattern, uint32_t data)
{
    char *narrow = utf8_from_wide(pattern);
    uint32_t handle = find_first(c, narrow, data, true);
    free(narrow);
    return handle;
}

STDCALL(kernel32, FindNextFileA, uint32_t handle, uint32_t data) { return find_next(c, handle, data, false); }
STDCALL(kernel32, FindNextFileW, uint32_t handle, uint32_t data) { return find_next(c, handle, data, true); }

STDCALL(kernel32, FindClose, uint32_t handle)
{
    if (!win32_handle(handle, HANDLE_FIND))
        return failed(c, 6, 0);

    return win32_handle_close(handle);
}

STDCALL(kernel32, GetFullPathNameW, uint32_t name, uint32_t size, uint32_t buffer, uint32_t file_part)
{
    char *narrow = utf8_from_wide(name), full[1024];
    int ok = win32_full_path(narrow, full, sizeof full);
    free(narrow);

    if (!ok)
        return failed(c, 3, 0);

    uint32_t units = wide_from_utf8(buffer, size, full);

    if (units >= size)
        return units + 1;

    if (file_part) {
        char *slash = strrchr(full, '\\');
        uint32_t before = slash && slash[1] ? wide_from_utf8(0, 0, slash + 1) : 0;
        st32(file_part, before ? buffer + 2 * (units - before) : 0);
    }

    return units;
}

static uint32_t store_path(uint32_t buffer, uint32_t size, const char *path)
{
    uint32_t length = (uint32_t)strlen(path);

    if (length >= size)
        return length + 1;

    memcpy(text(buffer), path, length + 1);
    return length;
}

STDCALL(kernel32, GetCurrentDirectoryA, uint32_t size, uint32_t buffer)
{
    return store_path(buffer, size, win32_current_directory());
}

STDCALL(kernel32, GetTempPathA, uint32_t size, uint32_t buffer)
{
    char path[1024];
    snprintf(path, sizeof path, "%s\\", win32_variable("TEMP"));
    return store_path(buffer, size, path);
}
