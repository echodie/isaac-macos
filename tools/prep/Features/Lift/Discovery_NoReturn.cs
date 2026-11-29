using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Discovery
{
    private HashSet<uint> NonReturning()
    {
        var returning = new HashSet<uint>();
        bool changed;

        do
        {
            changed = false;

            foreach (var function in _functions.Values)
                if (!returning.Contains(function.Entry) &&
                    function.Blocks.Values.Any(block => Exits(function, block, returning)))
                    changed |= returning.Add(function.Entry);
        }
        while (changed);

        return [.. _functions.Keys.Where(entry => !returning.Contains(entry))];
    }

    private bool Exits(
        Function function,
        Block block,
        HashSet<uint> returning) => block.Exit switch
    {
        BlockExit.Return or BlockExit.IndirectJump => true,
        BlockExit.Setjmp or BlockExit.Frame => Returns(block.Target, returning),
        BlockExit.Jump or BlockExit.Fallthrough or BlockExit.Branch when !function.Blocks.ContainsKey(block.Target) =>
            Returns(block.Target, returning),
        _ => false,
    };

    private bool Returns(uint target, HashSet<uint> returning) =>
        _imports.TryGetValue(target, out var import)
            ? !NoReturnImports.Contains(import)
            : !_functions.ContainsKey(target) || returning.Contains(target);
}
