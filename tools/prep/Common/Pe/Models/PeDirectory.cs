namespace Prep.Common.Pe.Models;

internal readonly record struct PeDirectory(
    uint Rva,
    uint Size)
{
    internal bool IsPresent => Rva != 0;
}
