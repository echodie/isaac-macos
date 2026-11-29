#import <Foundation/Foundation.h>
#include <unistd.h>

#include "runtime.h"
#include "system.h"
#include "threads.h"

static NSString *const Name = @"The Binding of Isaac Repentance+";

static NSString *library(NSSearchPathDirectory directory, NSString *name)
{
    NSURL *base = [NSFileManager.defaultManager URLsForDirectory:directory inDomains:NSUserDomainMask].firstObject;
    return [base URLByAppendingPathComponent:name isDirectory:YES].path;
}

static NSString *created(NSString *path)
{
    [NSFileManager.defaultManager createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:nil];
    return path;
}

static void mount(NSString *windows, NSString *host) { win32_mount(windows.UTF8String, host.fileSystemRepresentation); }

// no terminal when started from finder or steam, so log to ~/Library/Logs, keeping the session
// before as -prev
static void log_to_file(void)
{
    if (isatty(STDERR_FILENO))
        return;

    NSString *logs = created(library(NSLibraryDirectory, @"Logs"));
    NSString *log = [logs stringByAppendingPathComponent:[Name stringByAppendingString:@".log"]];
    NSString *previous = [logs stringByAppendingPathComponent:[Name stringByAppendingString:@"-prev.log"]];

    rename(log.fileSystemRepresentation, previous.fileSystemRepresentation);
    freopen(log.fileSystemRepresentation, "w", stderr);
    setvbuf(stderr, 0, _IOLBF, 0);
}

// steam's %command% puts the old mac rebirth app after us: drop it, keep the rest (lobby invites and such)
static int game_arguments(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        NSString *identifier = argv[i][0] == '/' ? [NSBundle bundleWithPath:@(argv[i])].bundleIdentifier : nil;

        if (identifier && ![identifier isEqualToString:NSBundle.mainBundle.bundleIdentifier]) {
            fprintf(stderr, "isaac: started for %s by steam\n", identifier.UTF8String);
            memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof *argv);
            return argc - 1;
        }
    }

    return argc;
}

// every steam library gets a windows path so workshop items resolve in any of them
static void mount_steam_libraries(void)
{
    NSString *steam = library(NSApplicationSupportDirectory, @"Steam");
    NSString *list = [NSString stringWithContentsOfFile:[steam stringByAppendingPathComponent:@"steamapps/libraryfolders.vdf"]
                                               encoding:NSUTF8StringEncoding
                                                  error:nil] ?: @"";
    NSRegularExpression *paths = [NSRegularExpression regularExpressionWithPattern:@"\"path\"\\s+\"([^\"]+)\"" options:0 error:nil];
    char drive = 'D';

    mount(@"C:\\Program Files (x86)\\Steam\\steamapps\\workshop", [steam stringByAppendingPathComponent:@"steamapps/workshop"]);

    for (NSTextCheckingResult *found in [paths matchesInString:list options:0 range:NSMakeRange(0, list.length)]) {
        NSString *path = [list substringWithRange:[found rangeAtIndex:1]];

        if (![path isEqualToString:steam] && drive <= 'Z')
            mount([NSString stringWithFormat:@"%c:\\SteamLibrary\\steamapps\\workshop", drive++],
                  [path stringByAppendingPathComponent:@"steamapps/workshop"]);
    }
}

// mods sit beside the saves, as the mac afterbirth+ keeps them: the game clears a mods folder it
// finds among its saves
static void mount_windows(NSString *game)
{
    NSString *saves = created(library(NSApplicationSupportDirectory, Name));
    NSString *mods = created(library(NSApplicationSupportDirectory, [Name stringByAppendingString:@" Mods"]));
    NSString *home = [@"C:\\users\\" stringByAppendingString:NSUserName()];

    win32_user(NSUserName().UTF8String);
    mount(@GAME_DIRECTORY, game);
    mount(@GAME_DIRECTORY "\\mods", mods);
    mount(@GAME_DIRECTORY "\\data", created([saves stringByAppendingPathComponent:@"data"]));
    mount(@GAME_DIRECTORY "\\savedatapath.txt", [saves stringByAppendingPathComponent:@"savedatapath.txt"]);
    mount([home stringByAppendingString:@"\\Documents\\My Games\\Binding of Isaac Repentance+"], saves);
    mount([home stringByAppendingString:@"\\AppData\\Local\\Temp"], NSTemporaryDirectory());
    mount_steam_libraries();
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        log_to_file();
        argc = game_arguments(argc, argv);

        NSBundle *app = NSBundle.mainBundle;
        NSString *game = [app.resourcePath stringByAppendingPathComponent:@"game"];
        NSData *image = [NSData dataWithContentsOfFile:[app pathForResource:@"image" ofType:@"bin"] ?: @""
                                               options:NSDataReadingMappedIfSafe
                                                 error:nil];

        if (!image || ![NSFileManager.defaultManager fileExistsAtPath:[game stringByAppendingPathComponent:@"resources"]])
            rt_fatal("the game's files are missing from the app");

        // we're 250900 to steam however we got started
        setenv("SteamAppId", "250900", 0);
        setenv("SteamGameId", "250900", 0);

        win32_arguments(argc, argv);
        mount_windows(game);

        rt_memory_init();
        rt_heap_init();
        rt_load_image(image.bytes, image.length);
        return win32_run(rt_start);
    }
}
