#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "steam_api_flat.h"
#include "steam_bridge.h"

extern "C" {
#include "files.h"
#include "steam.h"
#include "system.h"
}

// mac steam answers for the mac depots, and repentance has none
void ISteamApps_BIsDlcInstalled(Cpu *c)
{
    AppId_t dlc = arg(c, 0);
    steam_return(c, SteamAPI_ISteamApps_BIsSubscribedApp(steam_host<ISteamApps>(c), dlc), 1);
}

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

uint32_t steam_public_build(void)
{
    ISteamApps *apps = SteamAPI_SteamApps_v008();
    int available, hidden;
    int count = apps ? SteamAPI_ISteamApps_GetNumBetas(apps, &available, &hidden) : 0;

    for (int i = 0; i < count; i++) {
        uint32 flags, build;
        char name[128], description[256];

        if (SteamAPI_ISteamApps_GetBetaInfo(apps, i, &flags, &build, name, sizeof name, description, sizeof description) &&
            flags & k_EBetaBranch_Default)
            return build;
    }

    return 0;
}
