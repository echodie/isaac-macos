using Iced.Intel;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private void Exit(Block block, uint next)
    {
        var last = block.Last;

        switch (block.Exit)
        {
            case BlockExit.Fallthrough:
                Goto(block, block.Target, next);
                break;

            case BlockExit.Jump:
                At(last);
                Goto(block, block.Target, next);
                break;

            case BlockExit.Branch:
                At(last);
                Line($"if ({Condition(last.ConditionCode)}) {Transfer(block, block.Target)}");
                Goto(block, block.End, next);
                break;

            case BlockExit.Switch:
                At(last);
                Switch(block);
                break;

            case BlockExit.Return:
                At(last);
                Line($"RET({(last.OpCount > 0 ? last.Immediate16 : 0)});");
                break;

            case BlockExit.IndirectJump:
                At(last);
                Line(Target(last), "TAIL(rt_jump);");
                break;

            case BlockExit.Frame:
                Line("SPILL();", $"rt_frame(c, {Name(block.Target)});", "return;");
                break;

            case BlockExit.Setjmp:
                At(last);
                Line($"PUSH({Hex(block.Target)});", "SPILL();", $"rt_setjmp(c, {Name(block.Target)});", "return;");
                break;

            case BlockExit.Stop when last.FlowControl is FlowControl.Call or FlowControl.IndirectCall:
                Line($"{{ SPILL(); rt_unreachable(c, {Hex(last.NextIP32)}); }}");
                break;
        }
    }

    private void Goto(
        Block block,
        uint target,
        uint next)
    {
        if (target != next || !_function.Blocks.ContainsKey(target))
            Line(Transfer(block, target));
    }

    // loops give other guest threads their turn
    private string Transfer(Block block, uint target) =>
        target <= block.Start && _function.Blocks.ContainsKey(target)
            ? $"{{ SAFEPOINT(); {GotoStatement(target)} }}"
            : GotoStatement(target);

    private string GotoStatement(uint target)
    {
        if (_function.Blocks.ContainsKey(target))
            return $"goto L_{target:x8};";

        if (imports.TryGetValue(target, out var import))
            return $"TAIL({ImportName(import)});";

        return functions.ContainsKey(target)
            ? $"TAIL({Name(target)});"
            : $"{{ SPILL(); rt_unreachable(c, {Hex(target)}); }}";
    }

    private void Switch(Block block)
    {
        var jump = block.Last;
        var load = jump.Op0Kind == OpKind.Memory ? Load(4, EffectiveAddress(jump)) : ReadRegister(jump.Op0Register);

        Line($"switch ({load}) {{");

        foreach (var target in block.Table!.Targets.Distinct().Order())
            Line($"case {Hex(target)}: {GotoStatement(target)}");

        Line($"default: c->eip = {load}; TAIL(rt_jump);");
        Line("}");
    }

    private bool Call(Instruction insn)
    {
        var next = Hex(insn.NextIP32);

        if (insn.FlowControl == FlowControl.Call)
        {
            Line(functions.ContainsKey(insn.NearBranch32)
                ? $"CALL({Name(insn.NearBranch32)}, {next});"
                : $"{{ SPILL(); rt_unreachable(c, {Hex(insn.NearBranch32)}); }}");
            return true;
        }

        if (insn.Op0Kind == OpKind.Memory &&
            insn.MemoryBase == Register.None &&
            insn.MemoryIndex == Register.None &&
            imports.TryGetValue(insn.MemoryDisplacement32, out var import))
        {
            Line($"CALL({ImportName(import)}, {next});");
            return true;
        }

        Line(Target(insn), $"CALL(rt_call, {next});");
        return true;
    }

    private static string Target(Instruction insn) => $"c->eip = {TargetValue(insn)};";

    private static string TargetValue(Instruction insn) =>
        insn.Op0Kind == OpKind.Memory ? Load(4, Address(insn)) : ReadRegister(insn.Op0Register);

    private string Condition(ConditionCode code) => code switch
    {
        ConditionCode.o => Flag("of"),
        ConditionCode.no => $"!{Flag("of")}",
        ConditionCode.b => Flag("cf"),
        ConditionCode.ae => $"!{Flag("cf")}",
        ConditionCode.e => Flag("zf"),
        ConditionCode.ne => $"!{Flag("zf")}",
        ConditionCode.be => $"{Flag("cf")} | {Flag("zf")}",
        ConditionCode.a => $"!({Flag("cf")} | {Flag("zf")})",
        ConditionCode.s => Flag("sf"),
        ConditionCode.ns => $"!{Flag("sf")}",
        ConditionCode.p => Flag("pf"),
        ConditionCode.np => $"!{Flag("pf")}",
        ConditionCode.l => $"{Flag("sf")} != {Flag("of")}",
        ConditionCode.ge => $"{Flag("sf")} == {Flag("of")}",
        ConditionCode.le => $"{Flag("zf")} | ({Flag("sf")} != {Flag("of")})",
        ConditionCode.g => $"!{Flag("zf")} & ({Flag("sf")} == {Flag("of")})",
        _ => throw new NotSupportedException($"condition {code}"),
    };
}
