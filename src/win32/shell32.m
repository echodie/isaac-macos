#import <AppKit/AppKit.h>
#include <fnmatch.h>

#include "files.h"
#include "threads.h"
#include "win32.h"

// SHFILEOPSTRUCTA: hwnd, op, double-null sources and targets, flags. FOF_ALLOWUNDO deletes to the
// trash
enum { FO_MOVE = 1, FO_COPY = 2, FO_DELETE = 3, FO_RENAME = 4, FOF_ALLOWUNDO = 0x40 };

static NSString *host_path(const char *windows)
{
    char host[1024];
    return win32_host_path(windows, host, sizeof host) ? @(host) : nil;
}

// a source may end in a wildcard: "folder\*.*" is everything in the folder
static NSArray<NSString *> *sources(const char *windows)
{
    const char *name = strrchr(windows, '\\');

    if (!name || !strpbrk(name, "*?")) {
        NSString *path = host_path(windows);
        return path ? @[ path ] : nil;
    }

    char parent[1024];
    snprintf(parent, sizeof parent, "%.*s", (int)(name - windows), windows);

    NSString *folder = host_path(parent);
    const char *pattern = strcmp(name + 1, "*.*") ? name + 1 : "*";
    NSMutableArray<NSString *> *found = [NSMutableArray array];

    if (!folder)
        return nil;

    for (NSString *entry in [NSFileManager.defaultManager contentsOfDirectoryAtPath:folder error:nil])
        if (!fnmatch(pattern, entry.fileSystemRepresentation, FNM_CASEFOLD))
            [found addObject:[folder stringByAppendingPathComponent:entry]];

    return found;
}

static bool apply(uint32_t function, uint16_t flags, NSString *path, NSString *target)
{
    NSFileManager *files = NSFileManager.defaultManager;

    if (function == FO_DELETE)
        return flags & FOF_ALLOWUNDO ? [files trashItemAtURL:[NSURL fileURLWithPath:path] resultingItemURL:nil error:nil]
                                     : [files removeItemAtPath:path error:nil];
    if (!target)
        return false;

    BOOL directory = NO;
    NSString *destination = [files fileExistsAtPath:target isDirectory:&directory] && directory && function != FO_RENAME
                                ? [target stringByAppendingPathComponent:path.lastPathComponent]
                                : target;

    return function == FO_COPY ? [files copyItemAtPath:path toPath:destination error:nil]
                               : [files moveItemAtPath:path toPath:destination error:nil];
}

STDCALL(shell32, SHFileOperationA, uint32_t operation)
{
    uint32_t function = ld32(operation + 4), from = ld32(operation + 8), to = ld32(operation + 12);
    uint16_t flags = ld16(operation + 16);
    bool ok = true;

    st32(operation + 18, 0);

    @autoreleasepool {
        NSString *target = to ? host_path(text(to)) : nil;

        for (const char *source = text(from); *source && ok; source += strlen(source) + 1) {
            NSArray<NSString *> *paths = sources(source);

            ok = paths != nil;
            for (NSString *path in paths)
                ok = ok && apply(function, flags, path, target);
        }
    }

    return ok ? 0 : 0x7c;
}

static bool open_url(NSURL *url)
{
    __block bool opened;
    win32_main(^{ opened = [NSWorkspace.sharedWorkspace openURL:url]; });
    return opened;
}

// links open in the browser, paths in finder; above 32 means it worked. windows programs (like the
// crash uploader) have nothing to run on
STDCALL(shell32, ShellExecuteA, uint32_t hwnd, uint32_t operation, uint32_t file, uint32_t parameters,
        uint32_t directory, int32_t show)
{
    enum { SE_ERR_FNF = 2, SE_ERR_NOASSOC = 31 };

    @autoreleasepool {
        NSString *name = @(text(file));
        NSURL *url = [name containsString:@"://"] ? [NSURL URLWithString:name] : nil;

        if (url)
            return open_url(url) ? 42 : SE_ERR_FNF;

        if ([@[ @"exe", @"com", @"bat", @"cmd" ] containsObject:name.pathExtension.lowercaseString])
            return SE_ERR_NOASSOC;

        NSString *path = host_path(text(file));
        return path && open_url([NSURL fileURLWithPath:path]) ? 42 : SE_ERR_FNF;
    }
}
