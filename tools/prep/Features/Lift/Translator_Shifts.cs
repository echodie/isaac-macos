using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool Shift(Instruction insn)
    {
        if (CountOf(insn, 1) is not { } count)
            return true;

        var bits = Size(insn, 0) * 8;
        var type = Unsigned(bits / 8);
        var live = Live(insn);
        var code = new List<string> { $"{type} x = {Get(insn, 0)};", $"unsigned n = {count};" };

        switch (insn.Mnemonic)
        {
            case Mnemonic.Shl:
                code.Add("uint64_t w = (uint64_t)x << n;");
                code.Add($"{type} r = ({type})w;");
                if ((live & (RflagsBits.CF | RflagsBits.OF)) != RflagsBits.None)
                    code.Add($"uint8_t k = w >> {bits} & 1;");
                if (live.HasFlag(RflagsBits.OF))
                    code.Add($"{Flag("of")} = (r >> {bits - 1} & 1) ^ k;");
                break;

            case Mnemonic.Shr:
                code.Add($"{type} r = ({type})((uint64_t)x >> n);");
                if (live.HasFlag(RflagsBits.CF))
                    code.Add("uint8_t k = (uint64_t)x >> (n - 1) & 1;");
                if (live.HasFlag(RflagsBits.OF))
                    code.Add($"{Flag("of")} = x >> {bits - 1} & 1;");
                break;

            default:
                code.Add($"int64_t w = ({Signed(bits / 8)})x;");
                code.Add($"{type} r = ({type})(w >> n);");
                if (live.HasFlag(RflagsBits.CF))
                    code.Add("uint8_t k = w >> (n - 1) & 1;");
                if (live.HasFlag(RflagsBits.OF))
                    code.Add($"{Flag("of")} = 0;");
                break;
        }

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = k;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
        code.Add(Set(insn, 0, "r"));
        return EmitCounted(insn, code);
    }

    private bool Rotate(Instruction insn)
    {
        if (CountOf(insn, 1) is not { } count)
            return true;

        var bits = Size(insn, 0) * 8;
        var type = Unsigned(bits / 8);
        var live = Live(insn);
        var left = insn.Mnemonic == Mnemonic.Rol;
        var code = new List<string>
        {
            $"{type} x = {Get(insn, 0)};",
            $"unsigned m = ({count}) % {bits};",
            left
                ? $"{type} r = m ? ({type})(x << m | x >> ({bits} - m)) : x;"
                : $"{type} r = m ? ({type})(x >> m | x << ({bits} - m)) : x;",
        };

        if (live.HasFlag(RflagsBits.CF))
            code.Add(left ? $"{Flag("cf")} = r & 1;" : $"{Flag("cf")} = r >> {bits - 1} & 1;");

        if (live.HasFlag(RflagsBits.OF))
            code.Add(left
                ? $"{Flag("of")} = (r >> {bits - 1} ^ r) & 1;"
                : $"{Flag("of")} = (r >> {bits - 1} ^ r >> {bits - 2}) & 1;");

        code.Add(Set(insn, 0, "r"));
        return EmitCounted(insn, code);
    }

    private bool RotateCarry(Instruction insn)
    {
        if (CountOf(insn, 1) is not { } count)
            return true;

        var bits = Size(insn, 0) * 8;
        var type = Unsigned(bits / 8);
        var live = Live(insn);
        var cf = Flag("cf");
        var code = new List<string> { $"{type} x = {Get(insn, 0)};", $"unsigned n = ({count}) % {bits + 1};" };

        if (insn.Mnemonic == Mnemonic.Rcl)
        {
            code.Add($"for (unsigned i = 0; i < n; i++) {{ uint8_t k = x >> {bits - 1} & 1; x = ({type})(x << 1 | {cf}); {cf} = k; }}");
            if (live.HasFlag(RflagsBits.OF))
                code.Add($"{Flag("of")} = (x >> {bits - 1} & 1) ^ {cf};");
        }
        else
        {
            if (live.HasFlag(RflagsBits.OF))
                code.Add($"{Flag("of")} = (x >> {bits - 1} & 1) ^ {cf};");
            code.Add($"for (unsigned i = 0; i < n; i++) {{ uint8_t k = x & 1; x = ({type})(x >> 1 | ({type}){cf} << {bits - 1}); {cf} = k; }}");
        }

        code.Add(Set(insn, 0, "x"));
        return EmitCounted(insn, code);
    }

    private bool DoubleShift(Instruction insn)
    {
        if (CountOf(insn, 2) is not { } count)
            return true;

        var bits = Size(insn, 0) * 8;
        var type = Unsigned(bits / 8);
        var live = Live(insn);
        var left = insn.Mnemonic == Mnemonic.Shld;
        var code = new List<string> { $"{type} x = {Get(insn, 0)}, y = {Get(insn, 1)};", $"unsigned n = {count};" };

        code.Add(left
            ? $"unsigned __int128 w = ((unsigned __int128)x << {bits} | y) << n; {type} r = ({type})(w >> {bits});"
            : $"uint64_t w = ((uint64_t)y << {bits} | x) >> (n - 1); {type} r = ({type})(w >> 1);");

        if (live.HasFlag(RflagsBits.CF))
            code.Add(left ? $"{Flag("cf")} = w >> {bits * 2} & 1;" : $"{Flag("cf")} = w & 1;");

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = (r ^ x) >> {bits - 1} & 1;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
        code.Add(Set(insn, 0, "r"));
        return EmitCounted(insn, code);
    }

    private static string? CountOf(Instruction insn, int op) =>
        insn.GetOpKind(op) == OpKind.Register
            ? "ecx & 31"
            : (insn.Immediate8 & 31) is var count and not 0 ? $"{count}" : null;

    private bool EmitCounted(Instruction insn, List<string> code)
    {
        var variable = insn.GetOpKind(insn.OpCount - 1) == OpKind.Register;
        var statements = HasMemory(insn) ? [$"uint32_t a = {Address(insn)};", .. code] : code;

        Line(variable ? [$"if (ecx & 31) {{", .. statements, "}"] : statements);
        return true;
    }
}
