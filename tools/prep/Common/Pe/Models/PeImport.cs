namespace Prep.Common.Pe.Models;

internal sealed record PeImport(
    string Dll,
    string? Name,
    ushort Ordinal,
    uint Slot);
