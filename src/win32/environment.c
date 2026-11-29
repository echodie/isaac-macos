#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "system.h"

extern char **environ;

static char **g_environment;
static size_t g_count;
static const char *g_user = "player";

void win32_user(const char *name) { g_user = strdup(name); }

static void append(char *entry)
{
    g_environment = realloc(g_environment, (g_count + 2) * sizeof *g_environment);
    g_environment[g_count++] = entry;
    g_environment[g_count] = 0;
}

static void set(const char *name, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void set(const char *name, const char *format, ...)
{
    char *value, *entry;
    va_list args;
    va_start(args, format);
    vasprintf(&value, format, args);
    va_end(args);

    asprintf(&entry, "%s=%s", name, value);
    free(value);
    append(entry);
}

// a windows session's variables plus steam's, so steam_api knows steam started us
static void build(void)
{
    const char *user = g_user;
    char profile[256];
    snprintf(profile, sizeof profile, "C:\\users\\%s", user);

    set("ALLUSERSPROFILE", "C:\\ProgramData");
    set("APPDATA", "%s\\AppData\\Roaming", profile);
    set("LOCALAPPDATA", "%s\\AppData\\Local", profile);
    set("NUMBER_OF_PROCESSORS", "%ld", sysconf(_SC_NPROCESSORS_ONLN));
    set("OS", "Windows_NT");
    set("PROCESSOR_ARCHITECTURE", "x86");
    set("PROCESSOR_ARCHITEW6432", "AMD64");
    set("ProgramData", "C:\\ProgramData");
    set("ProgramFiles", "C:\\Program Files (x86)");
    set("SystemDrive", "C:");
    set("SystemRoot", "C:\\Windows");
    set("TEMP", "%s\\AppData\\Local\\Temp", profile);
    set("TMP", "%s\\AppData\\Local\\Temp", profile);
    set("USERNAME", "%s", user);
    set("USERPROFILE", "%s", profile);
    set("windir", "C:\\Windows");

    for (char **host = environ; *host; host++)
        if (strncmp(*host, "Steam", 5) == 0)
            append(strdup(*host));
}

char **win32_environment(void)
{
    if (!g_environment)
        build();

    return g_environment;
}

const char *win32_variable(const char *name)
{
    size_t length = strlen(name);

    for (char **entry = win32_environment(); *entry; entry++)
        if (strncasecmp(*entry, name, length) == 0 && (*entry)[length] == '=')
            return *entry + length + 1;

    return 0;
}
