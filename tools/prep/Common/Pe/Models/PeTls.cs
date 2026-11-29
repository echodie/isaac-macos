namespace Prep.Common.Pe.Models;

internal sealed record PeTls(
    uint DataStart,
    uint DataEnd,
    uint IndexVa,
    uint ZeroFill,
    uint[] Callbacks);
