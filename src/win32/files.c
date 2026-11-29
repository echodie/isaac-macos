#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "files.h"
#include "system.h"

typedef struct Mount {
    char *windows, *host;
    size_t length;
} Mount;

static Mount *g_mounts;
static size_t g_mount_count;

void win32_mount(const char *windows, const char *host)
{
    char *directory = strdup(host);
    size_t length = strlen(directory);

    while (length > 1 && directory[length - 1] == '/')
        directory[--length] = 0;

    g_mounts = realloc(g_mounts, (g_mount_count + 1) * sizeof *g_mounts);
    g_mounts[g_mount_count++] = (Mount){strdup(windows), directory, strlen(windows)};
}

const char *win32_current_directory(void) { return GAME_DIRECTORY; }

// resolve like windows: fill in drive and dir, either slash, fold . and ..
int win32_full_path(const char *path, char *out, size_t size)
{
    char joined[1024];
    const char *rest = path;

    if (!strncmp(path, "\\\\?\\", 4))
        rest = path + 4;

    if (isalpha((unsigned char)rest[0]) && rest[1] == ':')
        snprintf(joined, sizeof joined, "%s", rest);
    else if (rest[0] == '\\' || rest[0] == '/')
        snprintf(joined, sizeof joined, "C:%s", rest);
    else
        snprintf(joined, sizeof joined, "%s\\%s", win32_current_directory(), rest);

    size_t length = 2;
    out[0] = (char)toupper((unsigned char)joined[0]);
    out[1] = ':';

    for (char *part = joined + 2, *end; *part; part = end) {
        while (*part == '\\' || *part == '/')
            part++;
        end = part + strcspn(part, "\\/");
        size_t part_length = (size_t)(end - part);

        if (!part_length || (part_length == 1 && part[0] == '.'))
            continue;

        if (part_length == 2 && part[0] == '.' && part[1] == '.') {
            while (length > 2 && out[length - 1] != '\\')
                length--;
            if (length > 2)
                length--;
            continue;
        }

        if (length + 1 + part_length + 1 > size)
            return 0;

        out[length++] = '\\';
        memcpy(out + length, part, part_length);
        length += part_length;
    }

    out[length] = 0;
    return 1;
}

// folders above a mount exist but are empty; anything else doesn't exist
static bool above_mount(const char *path)
{
    size_t length = strlen(path);

    while (length && path[length - 1] == '\\')
        length--;

    for (size_t i = 0; i < g_mount_count; i++)
        if (g_mounts[i].length > length && g_mounts[i].windows[length] == '\\' &&
            !strncasecmp(g_mounts[i].windows, path, length))
            return true;

    return false;
}

int win32_host_path(const char *windows, char *host, size_t size)
{
    char path[1024];
    const Mount *best = 0;

    if (!win32_full_path(windows, path, sizeof path))
        return 0;

    for (size_t i = 0; i < g_mount_count; i++) {
        const Mount *mount = &g_mounts[i];
        char next = path[mount->length];

        if (strncasecmp(path, mount->windows, mount->length) == 0 && (next == 0 || next == '\\') &&
            (!best || mount->length > best->length))
            best = mount;
    }

    if (!best)
        return above_mount(path) && (size_t)snprintf(host, size, "/var/empty") < size;

    size_t written = (size_t)snprintf(host, size, "%s%s", best->host, path + best->length);

    for (char *p = host + strlen(best->host); *p; p++)
        if (*p == '\\')
            *p = '/';

    return written < size;
}

int win32_windows_path(const char *host, char *windows, size_t size)
{
    const Mount *best = 0;
    size_t best_length = 0;

    for (size_t i = 0; i < g_mount_count; i++) {
        size_t length = strlen(g_mounts[i].host);
        char next = host[length];

        if (!strncmp(host, g_mounts[i].host, length) && (next == 0 || next == '/') && length > best_length) {
            best = &g_mounts[i];
            best_length = length;
        }
    }

    if (!best)
        return 0;

    size_t written = (size_t)snprintf(windows, size, "%s%s", best->windows, host + best_length);

    for (char *p = windows + strlen(best->windows); *p; p++)
        if (*p == '/')
            *p = '\\';

    return written < size;
}

// a missing parent dir is ERROR_PATH_NOT_FOUND, not file not found
uint32_t win32_error(int error, const char *host)
{
    switch (error) {
    case ENOENT: {
        char parent[1024];
        snprintf(parent, sizeof parent, "%s", host ? host : "");
        char *slash = strrchr(parent, '/');
        if (slash)
            *slash = 0;
        return host && slash && access(parent, F_OK) ? 3 : 2;
    }
    case ENOTDIR: return 3;
    case EACCES:
    case EPERM:
    case EISDIR: return 5;
    case EEXIST: return 80;
    case ENOTEMPTY: return 145;
    case ENOSPC: return 112;
    case EMFILE: return 4;
    case ENAMETOOLONG: return 206;
    case EXDEV: return 17;
    case EBUSY: return 32;
    default: return 31;
    }
}
