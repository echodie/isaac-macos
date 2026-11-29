#pragma once

// the windows machine the game sees: drives, user, steam install paths
#define GAME_DIRECTORY "C:\\Program Files (x86)\\Steam\\steamapps\\common\\The Binding of Isaac Rebirth"
#define GAME_EXECUTABLE GAME_DIRECTORY "\\isaac-ng.exe"

void win32_arguments(int argc, char **argv);
void win32_user(const char *name);
void win32_mount(const char *windows, const char *host);

const char *win32_variable(const char *name);
char **win32_environment(void);
