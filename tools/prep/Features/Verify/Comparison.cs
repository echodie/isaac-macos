using Iced.Intel;
using Prep.Features.Verify.Models;

namespace Prep.Features.Verify;

internal static class Comparison
{
    private static readonly string[] RegisterNames = ["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"];

    private const uint ComparedFlags = 0xcd5 | 0x200000;

    internal static string? Difference(
        Case test,
        Outcome expected,
        Outcome actual)
    {
        if (expected.Faulted || actual.Faulted)
            return expected.Faulted == actual.Faulted ? null : $"fault: expected {expected.Faulted}, got {actual.Faulted} {expected.Fault}";

        var differences = new List<string>();

        for (var i = 0; i < RegisterNames.Length; i++)
            if (expected.State.Registers[i] != actual.State.Registers[i])
                differences.Add($"{RegisterNames[i]} {expected.State.Registers[i]:x8} != {actual.State.Registers[i]:x8}");

        if (expected.State.Eip != actual.State.Eip)
            differences.Add($"eip {expected.State.Eip:x8} != {actual.State.Eip:x8}");

        var flags = ComparedFlags & ~Undefined(test.Instruction);

        if ((expected.State.Eflags & flags) != (actual.State.Eflags & flags))
            differences.Add($"eflags {expected.State.Eflags & flags:x} != {actual.State.Eflags & flags:x}");

        var at = expected.State.Xmm.AsSpan().CommonPrefixLength(actual.State.Xmm);
        if (at < expected.State.Xmm.Length)
            differences.Add($"xmm{at / 16} {Convert.ToHexString(expected.State.Xmm, at / 16 * 16, 16)} != {Convert.ToHexString(actual.State.Xmm, at / 16 * 16, 16)}");

        if (IsMmx(test.Instruction))
            for (var i = 0; i < 8; i++)
                if (expected.State.Mm[i] != actual.State.Mm[i])
                    differences.Add($"mm{i} {expected.State.Mm[i]:x16} != {actual.State.Mm[i]:x16}");

        if (IsX87(test.Instruction))
        {
            if (expected.State.Top != actual.State.Top)
                differences.Add($"top {expected.State.Top} != {actual.State.Top}");

            // our x87 regs are doubles, so a value below double's normal range gets rounded right
            // away
            for (var i = 0; i < expected.State.Depth; i++)
                if (BitConverter.DoubleToUInt64Bits(expected.State.St[i]) != BitConverter.DoubleToUInt64Bits(actual.State.St[i]) &&
                    !double.IsSubnormal(expected.State.St[i]))
                    differences.Add($"st{i} {BitConverter.DoubleToUInt64Bits(expected.State.St[i]):x16} != {BitConverter.DoubleToUInt64Bits(actual.State.St[i]):x16}");

            if (IsComparison(test.Instruction) && (expected.State.Fsw & 0x4500) != (actual.State.Fsw & 0x4500))
                differences.Add($"fsw {expected.State.Fsw & 0x4500:x} != {actual.State.Fsw & 0x4500:x}");
        }

        for (var w = 0; w < expected.Memory.Length; w++)
        {
            var offset = expected.Memory[w].Bytes.AsSpan().CommonPrefixLength(actual.Memory[w].Bytes);

            if (offset < expected.Memory[w].Bytes.Length)
            {
                var length = Math.Min(8, expected.Memory[w].Bytes.Length - offset);
                differences.Add($"memory at {expected.Memory[w].Address + (uint)offset:x8} " +
                                $"{Convert.ToHexString(expected.Memory[w].Bytes, offset, length)} != {Convert.ToHexString(actual.Memory[w].Bytes, offset, length)}");
            }
        }

        if (differences.Count == 0)
            return null;

        var input = string.Join(" ", test.Input.Registers.Select(static (value, i) => $"{RegisterNames[i]}={value:x}"));
        var stack = IsX87(test.Instruction) && test.Input.Depth > 0 ? $" st0={BitConverter.DoubleToUInt64Bits(test.Input.St[0]):x16}" : "";
        return $"{string.Join(", ", differences)} (from {input} eflags={test.Input.Eflags:x}{stack})";
    }

    private static bool IsMmx(Instruction insn) =>
        Enumerable.Range(0, insn.OpCount).Any(i => insn.GetOpKind(i) == OpKind.Register && insn.GetOpRegister(i).IsMM());

    private static bool IsX87(Instruction insn) => insn.Code.ToString().StartsWith('F') && !IsMmx(insn);

    private static bool IsComparison(Instruction insn) =>
        insn.Mnemonic is Mnemonic.Fcom or Mnemonic.Fcomp or Mnemonic.Fcompp or Mnemonic.Fucom or Mnemonic.Fucomp or Mnemonic.Fucompp;

    private static uint Undefined(Instruction insn)
    {
        var undefined = insn.RflagsUndefined;
        var bits = 0u;

        foreach (var (flag, bit) in new[]
                 {
                     (RflagsBits.CF, 0x1u), (RflagsBits.PF, 0x4u), (RflagsBits.AF, 0x10u),
                     (RflagsBits.ZF, 0x40u), (RflagsBits.SF, 0x80u), (RflagsBits.OF, 0x800u),
                 })
            if (undefined.HasFlag(flag))
                bits |= bit;

        return bits;
    }
}
