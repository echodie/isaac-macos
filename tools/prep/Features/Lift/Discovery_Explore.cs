using Iced.Intel;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Discovery
{
    private Function Explore(uint entry)
    {
        var function = new Function(entry);
        var pending = new Stack<uint>([entry]);

        while (pending.TryPop(out var va))
        {
            if (function.Blocks.ContainsKey(va) || Split(function, va))
                continue;

            var block = Decode(function, va);
            function.Blocks.Add(va, block);

            foreach (var successor in Successors(block))
                if (IsLocal(function, successor))
                    pending.Push(successor);
        }
        return function;
    }

    private Block Decode(Function function, uint va)
    {
        var block = new Block(va);

        while (true)
        {
            var insn = _decoder.Decode(va);
            block.Instructions.Add(insn);

            if (Reference(insn) is { } reference)
                function.References.Add(reference);

            if (Ends(function, block, insn))
                return block;

            va = insn.NextIP32;

            if (function.Blocks.ContainsKey(va) || !IsLocal(function, va))
            {
                Leave(block, BlockExit.Fallthrough, va);
                return block;
            }
        }
    }

    private bool Ends(
        Function function,
        Block block,
        Instruction insn)
    {
        if (insn.Code == Code.INVALID)
            return Stop(block);

        switch (insn.FlowControl)
        {
            case FlowControl.Next when Links(block, insn):
                function.Resumes.Add(insn.NextIP32);
                Leave(block, BlockExit.Frame, insn.NextIP32);
                return true;

            case FlowControl.Next:
                return false;

            case FlowControl.Call when !_text.Contains(insn.NearBranch32):
                return Stop(block);

            case FlowControl.Call when IsSetjmp(insn.NearBranch32):
            case FlowControl.IndirectCall when _setjmp is { } slot && ImportSlot(insn) == slot:
                function.Resumes.Add(insn.NextIP32);
                Leave(block, BlockExit.Setjmp, insn.NextIP32);
                return true;

            case FlowControl.Call:
                function.Callees.Add(insn.NearBranch32);
                return _nonReturning.Contains(insn.NearBranch32) && Stop(block);

            case FlowControl.IndirectCall:
                return ImportSlot(insn) is { } called && NoReturnImports.Contains(_imports[called]) && Stop(block);

            case FlowControl.UnconditionalBranch when insn.Op0Kind == OpKind.NearBranch32:
                Leave(block, BlockExit.Jump, insn.NearBranch32);
                return true;

            case FlowControl.ConditionalBranch:
                Leave(block, BlockExit.Branch, insn.NearBranch32);
                return true;

            case FlowControl.IndirectBranch when ImportSlot(insn) is { } jumped:
                Leave(block, BlockExit.Jump, jumped);
                return true;

            case FlowControl.IndirectBranch:
                block.Table = Table(block, insn);
                Leave(block, block.Table is null ? BlockExit.IndirectJump : BlockExit.Switch);
                return true;

            case FlowControl.Return:
                Leave(block, BlockExit.Return);
                return true;

            default:
                return Stop(block);
        }
    }

    private static void Leave(
        Block block,
        BlockExit exit,
        uint target = 0)
    {
        block.Exit = exit;
        block.Target = target;
    }

    private static bool Stop(Block block)
    {
        Leave(block, BlockExit.Stop);
        return true;
    }

    private static bool Split(Function function, uint va)
    {
        var keys = function.Blocks.Keys;
        int low = 0, high = keys.Count - 1;

        while (low <= high)
        {
            var middle = (low + high) / 2;

            if (keys[middle] <= va)
                low = middle + 1;
            else
                high = middle - 1;
        }

        if (high < 0 || function.Blocks.Values[high] is var block && va >= block.End)
            return false;

        var at = block.Instructions.FindIndex(insn => insn.IP32 == va);

        if (at < 0)
            return false;

        var tail = new Block(va) { Exit = block.Exit, Target = block.Target, Table = block.Table };
        tail.Instructions.AddRange(block.Instructions[at..]);
        block.Instructions.RemoveRange(at, block.Instructions.Count - at);
        block.Table = null;
        Leave(block, BlockExit.Fallthrough, va);

        function.Blocks.Add(va, tail);
        return true;
    }

    private bool IsLocal(Function function, uint va) =>
        _text.Contains(va) && (va == function.Entry || !_entries.Contains(va));

    private static IEnumerable<uint> Successors(Block block) => block.Exit switch
    {
        BlockExit.Fallthrough or BlockExit.Jump => [block.Target],
        BlockExit.Branch => [block.Target, block.End],
        BlockExit.Switch => block.Table!.Targets,
        _ => [],
    };

    private uint? Reference(Instruction insn)
    {
        for (var i = 0; i < insn.OpCount; i++)
            if (insn.GetOpKind(i) == OpKind.Immediate32 &&
                _fixups.Contains(insn.NextIP32 - 4) &&
                _text.Contains(insn.Immediate32))
                return insn.Immediate32;

        return null;
    }

    // storing a stack address to fs:[0] links an seh registration; what follows gets entered again
    // when an exception is caught in this frame
    private static bool Links(Block block, Instruction insn)
    {
        if (insn.Mnemonic != Mnemonic.Mov || insn.Op0Kind != OpKind.Memory || insn.Op1Kind != OpKind.Register ||
            insn.MemorySegment != Register.FS || insn.MemoryBase != Register.None ||
            insn.MemoryIndex != Register.None || insn.MemoryDisplacement32 != 0)
            return false;

        var source = insn.Op1Register;

        if (source == Register.ESP)
            return true;

        for (var i = block.Instructions.Count - 2; i >= 0; i--)
        {
            var earlier = block.Instructions[i];

            if (earlier.Op0Kind == OpKind.Register && earlier.Op0Register == source)
                return earlier.Mnemonic == Mnemonic.Lea && earlier.MemoryBase is Register.ESP or Register.EBP;
        }

        return false;
    }

    // setjmp returns twice, so the code after the call is an entry point too
    private bool IsSetjmp(uint target) =>
        _setjmp is { } slot && _text.Contains(target) && _decoder.Decode(target) is var insn &&
        insn.FlowControl == FlowControl.IndirectBranch && ImportSlot(insn) == slot;

    private uint? ImportSlot(Instruction insn) =>
        insn.Op0Kind == OpKind.Memory &&
        insn.MemoryBase == Register.None &&
        insn.MemoryIndex == Register.None &&
        _imports.ContainsKey(insn.MemoryDisplacement32)
            ? insn.MemoryDisplacement32
            : null;
}
