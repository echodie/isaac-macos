namespace Prep.Features.Steam.Models;

internal sealed record SteamMethod(
    string Name,
    string FlatName,
    string ReturnType,
    string FlatReturnType,
    SteamParameter[] Parameters);
