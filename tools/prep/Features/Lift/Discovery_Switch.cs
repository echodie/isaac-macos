using Iced.Intel;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Discovery
{
    private JumpTable? Table(Block block, Instruction jump)
    {
        if (TableAddress(block, jump) is not { } table)
            return null;

        var targets = new List<uint>();

        for (var entry = table; _fixups.Contains(entry) && _image.ReadU32(entry) is var target && _text.Contains(target); entry += 4)
            targets.Add(target);

        return targets.Count > 0 ? new JumpTable(table, [.. targets]) : null;
    }

    private static uint? TableAddress(Block block, Instruction jump)
    {
        if (jump.Op0Kind == OpKind.Memory)
            return IsTableRead(jump) ? jump.MemoryDisplacement32 : null;

        if (jump.Op0Kind != OpKind.Register)
            return null;

        for (var i = block.Instructions.Count - 2; i >= 0; i--)
        {
            var insn = block.Instructions[i];

            if (insn.Op0Kind != OpKind.Register || insn.Op0Register != jump.Op0Register)
                continue;

            return insn.Mnemonic == Mnemonic.Mov && insn.Op1Kind == OpKind.Memory && IsTableRead(insn)
                ? insn.MemoryDisplacement32
                : null;
        }
        return null;
    }

    private static bool IsTableRead(Instruction insn) =>
        insn.MemoryBase == Register.None &&
        insn.MemoryIndex != Register.None &&
        insn.MemoryIndexScale == 4 &&
        insn.MemorySize is MemorySize.UInt32 or MemorySize.DwordOffset;
}
