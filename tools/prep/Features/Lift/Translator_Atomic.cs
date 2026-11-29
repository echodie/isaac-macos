using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool Xadd(Instruction insn)
    {
        var size = Size(insn, 0);
        var type = Unsigned(size);
        var result = insn.Op0Kind != OpKind.Memory || UsesResult(Live(insn)) || Live(insn).HasFlag(RflagsBits.CF);
        var code = new List<string> { $"{type} y = {Get(insn, 1)};" };

        code.Add(insn.Op0Kind == OpKind.Memory
            ? $"{type} x = __atomic_fetch_add(({type} *)GUEST(a), y, __ATOMIC_SEQ_CST);"
            : $"{type} x = {Get(insn, 0)};");

        if (result)
            code.Add($"{type} r = x + y;");

        if (insn.Op0Kind != OpKind.Memory)
            code.Add(Set(insn, 0, "r"));

        code.Add(Set(insn, 1, "x"));
        AddFlags(code, insn);
        return Emit(insn, code, true);
    }

    private bool Cmpxchg(Instruction insn)
    {
        var size = Size(insn, 0);
        var type = Unsigned(size);
        var accumulator = size switch { 1 => Register.AL, 2 => Register.AX, _ => Register.EAX };
        var code = new List<string> { $"{type} x = {ReadRegister(accumulator)}, y = {Get(insn, 1)}, e = x;" };

        if (insn.Op0Kind == OpKind.Memory)
        {
            code.Add($"uint8_t ok = __atomic_compare_exchange_n(({type} *)GUEST(a), &e, y, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);");
        }
        else
        {
            code.Add($"e = {Get(insn, 0)};");
            code.Add("uint8_t ok = e == x;");
            code.Add($"if (ok) {Set(insn, 0, "y")}");
        }

        code.Add($"if (!ok) {WriteRegister(accumulator, "e")}");

        if (UsesResult(Live(insn)))
            code.Add($"{type} r = x - e;");

        SubtractFlags(code, insn, "x", "e");
        return Emit(insn, code, true);
    }

    private bool Cmpxchg8b(Instruction insn)
    {
        var code = new List<string>
        {
            "uint64_t e = (uint64_t)edx << 32 | eax;",
            "uint8_t ok = __atomic_compare_exchange_n((uint64_t *)GUEST(a), &e, (uint64_t)ecx << 32 | ebx, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);",
            "if (!ok) { eax = (uint32_t)e; edx = (uint32_t)(e >> 32); }",
        };

        if (Live(insn).HasFlag(RflagsBits.ZF))
            code.Add($"{Flag("zf")} = ok;");

        return Emit(insn, code, true);
    }

    private void AddFlags(List<string> code, Instruction insn)
    {
        var live = Live(insn);
        var top = Size(insn, 0) * 8 - 1;

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = ((x ^ r) & (y ^ r)) >> {top} & 1;");

        if (live.HasFlag(RflagsBits.AF))
            code.Add($"{Flag("af")} = (x ^ y ^ r) >> 4 & 1;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = r < x;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
    }

    private void SubtractFlags(
        List<string> code,
        Instruction insn,
        string x,
        string y)
    {
        var live = Live(insn);
        var top = Size(insn, 0) * 8 - 1;

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = (({x} ^ {y}) & ({x} ^ r)) >> {top} & 1;");

        if (live.HasFlag(RflagsBits.AF))
            code.Add($"{Flag("af")} = ({x} ^ {y} ^ r) >> 4 & 1;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = {x} < {y};");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
    }
}
