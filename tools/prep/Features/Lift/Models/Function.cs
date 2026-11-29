namespace Prep.Features.Lift.Models;

internal sealed class Function(uint entry)
{
    internal uint Entry { get; } = entry;
    internal SortedList<uint, Block> Blocks { get; } = [];
    internal HashSet<uint> Callees { get; } = [];
    internal HashSet<uint> References { get; } = [];
    internal HashSet<uint> Resumes { get; } = [];
    internal bool Returns { get; set; }
}
