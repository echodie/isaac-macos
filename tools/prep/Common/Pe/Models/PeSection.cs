namespace Prep.Common.Pe.Models;

internal sealed record PeSection(
    string Name,
    uint Va,
    uint Size,
    uint Characteristics)
{
    private const uint Execute = 0x20000000;
    private const uint Write = 0x80000000;

    internal uint End => Va + Size;
    internal bool IsExecutable => (Characteristics & Execute) != 0;
    internal bool IsWritable => (Characteristics & Write) != 0;

    internal bool Contains(uint va) => va >= Va && va < End;
}
