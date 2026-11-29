#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "steam_api_flat.h"
#include "steam_bridge.h"

extern "C" {
#include "files.h"
#include "system.h"
}

// mac steam answers for the mac depots, and repentance has none. the app carries every dlc's files
// and steam installs what an account owns, so a dlc is installed when it's owned
void ISteamApps_BIsDlcInstalled(Cpu *c)
{
    AppId_t dlc = arg(c, 0);
    steam_return(c, SteamAPI_ISteamApps_BIsSubscribedApp(steam_host<ISteamApps>(c), dlc), 1);
}

// the game itself is wherever its windows view says; other apps through steam's path, if it's
// mounted
void ISteamApps_GetAppInstallDir(Cpu *c)
{
    AppId_t app = arg(c, 0);
    char *folder = steam_guest<char>(arg(c, 1));
    uint32 room = arg(c, 2);
    char host[1024], windows[1024];

    if (app == 250900)
        snprintf(windows, sizeof windows, "%s", GAME_DIRECTORY);
    else if (!SteamAPI_ISteamApps_GetAppInstallDir(steam_host<ISteamApps>(c), app, host, sizeof host) ||
             !win32_windows_path(host, windows, sizeof windows))
        windows[0] = 0;

    if (folder && room)
        snprintf(folder, room, "%s", windows);

    steam_return(c, (uint32_t)strlen(windows), 3);
}

// steam's download folder for the item, as a windows path in the mounted library
void ISteamUGC_GetItemInstallInfo(Cpu *c)
{
    PublishedFileId_t item = steam_arg64(c, 0);
    char *folder = steam_guest<char>(arg(c, 3));
    uint32 room = arg(c, 4);
    char host[1024], windows[1024];

    bool installed = SteamAPI_ISteamUGC_GetItemInstallInfo(steam_host<ISteamUGC>(c), item, steam_guest<uint64>(arg(c, 2)), host,
                                                           sizeof host, steam_guest<uint32>(arg(c, 5)));

    if (installed && !win32_windows_path(host, windows, sizeof windows)) {
        fprintf(stderr, "isaac: workshop item %llu is outside the mounted steam library\n", (unsigned long long)item);
        installed = false;
    }

    if (folder && room)
        snprintf(folder, room, "%s", installed ? windows : "");

    steam_return(c, installed, 6);
}
