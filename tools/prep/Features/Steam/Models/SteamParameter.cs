namespace Prep.Features.Steam.Models;

internal sealed record SteamParameter(
    string Name,
    string Type,
    string FlatType,
    string? Count);
