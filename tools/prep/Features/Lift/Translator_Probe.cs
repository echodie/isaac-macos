using System.Text;
using Iced.Intel;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private static readonly (string Name, int Bit)[] FlagBits = [("cf", 0), ("pf", 2), ("af", 4), ("zf", 6), ("sf", 7), ("of", 11)];

    // a single instruction as its own function for the verifier, every flag live in c->eflags
    internal string? Probe(Instruction insn, string name)
    {
        _body.Clear();
        _flags.Clear();
        _live = new Dictionary<uint, RflagsBits> { [insn.IP32] = FlagLiveness.Arithmetic };
        _function = new Function(insn.IP32);

        if (!ProbeControl(insn))
        {
            if (!Translated(insn))
                return null;

            Line($"c->eip = {Hex(insn.NextIP32)};");
        }

        var load = string.Join(", ", FlagBits.Select(static flag => $"{flag.Name} = c->eflags >> {flag.Bit} & 1"));
        var store = string.Join(" | ", FlagBits.Select(static flag => $"(uint32_t){flag.Name} << {flag.Bit}"));

        return new StringBuilder()
            .AppendLine($"static void {name}(Cpu *restrict c)")
            .AppendLine("{")
            .AppendLine($"    uint8_t {load};")
            .AppendLine("    c->df = c->eflags >> 10 & 1;")
            .AppendLine("    REGISTERS;")
            .Append(_body)
            .AppendLine("    SPILL();")
            .AppendLine($"    c->eflags = (c->eflags & ~0xcd5u) | {store} | c->df << 10;")
            .AppendLine("}")
            .ToString();
    }

    private bool ProbeControl(Instruction insn)
    {
        var next = Hex(insn.NextIP32);

        switch (insn.FlowControl)
        {
            case FlowControl.ConditionalBranch:
                Line($"c->eip = {Condition(insn.ConditionCode)} ? {Hex(insn.NearBranch32)} : {next};");
                return true;

            case FlowControl.UnconditionalBranch when insn.Op0Kind == OpKind.NearBranch32:
                Line($"c->eip = {Hex(insn.NearBranch32)};");
                return true;

            case FlowControl.IndirectBranch:
                Line(Target(insn));
                return true;

            case FlowControl.Return:
                Line($"c->eip = POP(); esp += {(insn.OpCount > 0 ? insn.Immediate16 : 0)};");
                return true;

            case FlowControl.Call:
                Line($"PUSH({next}); c->eip = {Hex(insn.NearBranch32)};");
                return true;

            case FlowControl.IndirectCall:
                Line($"{{ uint32_t t = {TargetValue(insn)}; PUSH({next}); c->eip = t; }}");
                return true;

            default:
                return false;
        }
    }
}
