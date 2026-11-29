using Iced.Intel;
using Prep.Common.Pe;
using Prep.Common.Pe.Models;
using Prep.Features.Lift;
using Prep.Features.Lift.Models;

namespace Prep.Features.Scan;

internal sealed class CodeCoverage(PeImage image, IReadOnlyCollection<Function> functions)
{
    private readonly PeSection _text = image.Sections.Single(static section => section.Name == ".text");
    private readonly ImageDecoder _decoder = new(image);

    internal double Covered { get; private set; }
    internal List<(uint Va, uint Length)> Unexplained { get; } = [];

    internal CodeCoverage Measure()
    {
        var covered = new bool[_text.Size];
        var blocks = functions.SelectMany(static function => function.Blocks.Values).ToArray();

        foreach (var block in blocks)
            covered.AsSpan((int)(block.Start - _text.Va), (int)(block.End - block.Start)).Fill(true);

        foreach (var table in blocks.Select(static block => block.Table).OfType<JumpTable>())
            covered.AsSpan((int)(table.Va - _text.Va), table.Targets.Length * 4).Fill(true);

        var data = blocks
            .SelectMany(static block => block.Instructions)
            .Where(HasMemoryOperand)
            .Select(static insn => insn.MemoryDisplacement32)
            .Where(_text.Contains)
            .Order()
            .ToArray();

        for (var at = 0u; at < _text.Size;)
        {
            if (covered[at])
            {
                at++;
                continue;
            }

            var start = at;
            while (at < _text.Size && !covered[at])
                at++;

            var va = _text.Va + start;

            if (!IsPadding(va, at - start) &&
                !IsAfterBreak(va) &&
                !IsReferenced(data, va, at - start))
                Unexplained.Add((va, at - start));
        }

        Covered = covered.Count(static value => value) / (double)_text.Size;
        return this;
    }

    private bool IsPadding(uint va, uint length)
    {
        for (var end = va + length; va < end;)
        {
            var insn = _decoder.Decode(va);

            if (insn.Mnemonic is not (Mnemonic.Nop or Mnemonic.Int3) && !IsZero(va))
                return false;

            va = insn.Mnemonic is Mnemonic.Nop or Mnemonic.Int3 ? insn.NextIP32 : va + 1;
        }
        return true;
    }

    private bool IsZero(uint va) => image.From(va)[0] == 0;

    private bool IsAfterBreak(uint va) => image.From(va - 1)[0] == 0xcc;

    private static bool IsReferenced(
        uint[] data,
        uint va,
        uint length)
    {
        var at = Array.BinarySearch(data, va);
        return at >= 0 || ~at < data.Length && data[~at] < va + length;
    }

    private static bool HasMemoryOperand(Instruction insn)
    {
        for (var i = 0; i < insn.OpCount; i++)
            if (insn.GetOpKind(i) == OpKind.Memory)
                return true;

        return false;
    }
}
