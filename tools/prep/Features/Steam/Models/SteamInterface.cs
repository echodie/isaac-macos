namespace Prep.Features.Steam.Models;

internal sealed record SteamInterface(
    string Name,
    string Version,
    SteamMethod[] Methods);
