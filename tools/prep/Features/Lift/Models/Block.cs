using Iced.Intel;

namespace Prep.Features.Lift.Models;

internal sealed class Block(uint start)
{
    internal uint Start { get; } = start;
    internal List<Instruction> Instructions { get; } = [];
    internal BlockExit Exit { get; set; }
    internal uint Target { get; set; }
    internal JumpTable? Table { get; set; }

    internal uint End => Instructions[^1].NextIP32;
    internal Instruction Last => Instructions[^1];
}
