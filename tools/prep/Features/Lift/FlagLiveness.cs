using Iced.Intel;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal static class FlagLiveness
{
    internal const RflagsBits Arithmetic =
        RflagsBits.OF | RflagsBits.SF | RflagsBits.ZF | RflagsBits.AF | RflagsBits.CF | RflagsBits.PF;

    internal static Dictionary<uint, RflagsBits> LiveAfter(Function function)
    {
        var liveIn = function.Blocks.Keys.ToDictionary(static start => start, static _ => RflagsBits.None);
        bool changed;

        do
        {
            changed = false;

            foreach (var block in function.Blocks.Values.Reverse())
            {
                var live = Backward(block, LiveOut(block, liveIn), null);

                if (live != liveIn[block.Start])
                {
                    liveIn[block.Start] = live;
                    changed = true;
                }
            }
        }
        while (changed);

        if (liveIn[function.Entry] != RflagsBits.None)
            throw new InvalidDataException($"0x{function.Entry:x8}: flags {liveIn[function.Entry]} are read before they are set");

        var after = new Dictionary<uint, RflagsBits>();

        foreach (var block in function.Blocks.Values)
            Backward(block, LiveOut(block, liveIn), after);

        return after;
    }

    private static RflagsBits LiveOut(
        Block block,
        Dictionary<uint, RflagsBits> liveIn)
    {
        RflagsBits Local(uint va) => liveIn.GetValueOrDefault(va);

        return block.Exit switch
        {
            BlockExit.Fallthrough or BlockExit.Jump => Local(block.Target),
            BlockExit.Branch => Local(block.Target) | Local(block.End),
            BlockExit.Switch => block.Table!.Targets.Aggregate(RflagsBits.None, (live, target) => live | Local(target)),
            _ => RflagsBits.None,
        };
    }

    private static RflagsBits Backward(
        Block block,
        RflagsBits live,
        Dictionary<uint, RflagsBits>? after)
    {
        for (var i = block.Instructions.Count - 1; i >= 0; i--)
        {
            var insn = block.Instructions[i];

            if (after is not null)
            {
                if (IsCall(insn) && live != RflagsBits.None)
                    throw new InvalidDataException($"0x{insn.IP32:x8}: flags {live} are read after a call");

                after[insn.IP32] = live;
            }

            live = (live & ~Killed(insn)) | Read(insn);
        }
        return live;
    }

    // pushfd stores every flag, but only the non-arithmetic bits ever come back
    private static RflagsBits Read(Instruction insn) =>
        insn.Mnemonic == Mnemonic.Pushfd ? RflagsBits.None : insn.RflagsRead & Arithmetic;

    private static RflagsBits Killed(Instruction insn)
    {
        if (IsCall(insn))
            return Arithmetic;

        return KeepsFlagsOnZeroCount(insn) ? RflagsBits.None : insn.RflagsModified & Arithmetic;
    }

    private static bool IsCall(Instruction insn) =>
        insn.FlowControl is FlowControl.Call or FlowControl.IndirectCall;

    private static bool KeepsFlagsOnZeroCount(Instruction insn) =>
        insn.Mnemonic is Mnemonic.Shl or Mnemonic.Shr or Mnemonic.Sar or Mnemonic.Rol or Mnemonic.Ror or
                         Mnemonic.Rcl or Mnemonic.Rcr or Mnemonic.Shld or Mnemonic.Shrd &&
        insn.GetOpKind(insn.OpCount - 1) == OpKind.Register;
}
