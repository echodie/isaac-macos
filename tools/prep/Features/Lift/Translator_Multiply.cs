using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool Widen(Instruction insn)
    {
        var size = Size(insn, 0);
        var signed = insn.Mnemonic == Mnemonic.Imul;
        var source = Get(insn, 0);
        var overflow = Live(insn) & (RflagsBits.CF | RflagsBits.OF);

        var (product, store, check) = (size, signed) switch
        {
            (1, false) => ($"uint16_t r = (uint16_t)(uint8_t)eax * {source};",
                WriteRegister(Register.AX, "r"), "r >> 8 != 0"),
            (1, true) => ($"int16_t r = (int16_t)(int8_t)eax * (int8_t){source};",
                WriteRegister(Register.AX, "(uint16_t)r"), "r != (int8_t)r"),
            (2, false) => ($"uint32_t r = (uint32_t)(uint16_t)eax * {source};",
                $"{WriteRegister(Register.AX, "r")} {WriteRegister(Register.DX, "r >> 16")}", "r >> 16 != 0"),
            (2, true) => ($"int32_t r = (int32_t)(int16_t)eax * (int16_t){source};",
                $"{WriteRegister(Register.AX, "(uint32_t)r")} {WriteRegister(Register.DX, "(uint32_t)r >> 16")}", "r != (int16_t)r"),
            (4, false) => ($"uint64_t r = (uint64_t)eax * {source};",
                "eax = (uint32_t)r; edx = (uint32_t)(r >> 32);", "r >> 32 != 0"),
            _ => ($"int64_t r = (int64_t)(int32_t)eax * (int32_t){source};",
                "eax = (uint32_t)r; edx = (uint32_t)((uint64_t)r >> 32);", "r != (int32_t)r"),
        };

        var code = new List<string> { product, store };
        Overflow(code, overflow, check);
        return Emit(insn, code, true);
    }

    private bool Multiply(Instruction insn)
    {
        var size = Size(insn, 0);
        var (left, right) = insn.OpCount == 2 ? (Get(insn, 0), Get(insn, 1)) : (Get(insn, 1), Get(insn, 2));
        var (wide, narrow) = size == 4 ? ("int64_t", "int32_t") : ("int32_t", "int16_t");
        var code = new List<string> { $"{wide} r = ({wide})({narrow}){left} * ({narrow}){right};", Set(insn, 0, $"({Unsigned(size)})r") };

        Overflow(code, Live(insn), $"r != ({narrow})r");
        return Emit(insn, code, true);
    }

    private void Overflow(
        List<string> code,
        RflagsBits live,
        string check)
    {
        var flags = new[] { (RflagsBits.CF, "cf"), (RflagsBits.OF, "of") }
            .Where(flag => live.HasFlag(flag.Item1))
            .Select(flag => Flag(flag.Item2))
            .ToArray();

        if (flags.Length > 0)
            code.Add($"{string.Join(" = ", flags)} = {check};");
    }

    private bool Divide(Instruction insn)
    {
        var size = Size(insn, 0);
        var divisor = Get(insn, 0);
        var fault = $"{{ SPILL(); rt_divide_error(c, {Hex(insn.IP32)}); }}";
        var signed = insn.Mnemonic == Mnemonic.Idiv;

        string[] code = (size, signed) switch
        {
            (1, false) =>
            [
                $"uint16_t n = (uint16_t)eax; uint8_t d = {divisor};",
                $"if (d == 0 || n / d > 0xff) {fault}",
                WriteRegister(Register.AX, "(uint16_t)((n % d) << 8 | n / d)"),
            ],
            (1, true) =>
            [
                $"int16_t n = (int16_t)eax; int8_t d = (int8_t){divisor};",
                $"if (d == 0 || n / d > 127 || n / d < -128) {fault}",
                WriteRegister(Register.AX, "(uint16_t)((uint8_t)(n % d) << 8 | (uint8_t)(n / d))"),
            ],
            (2, false) =>
            [
                $"uint32_t n = (edx << 16) | (uint16_t)eax; uint16_t d = {divisor};",
                $"if (d == 0 || n / d > 0xffff) {fault}",
                $"{WriteRegister(Register.AX, "n / d")} {WriteRegister(Register.DX, "n % d")}",
            ],
            (2, true) =>
            [
                $"int32_t n = (int32_t)((edx << 16) | (uint16_t)eax); int16_t d = (int16_t){divisor};",
                $"if (d == 0 || (int64_t)n / d > 32767 || (int64_t)n / d < -32768) {fault}",
                $"{WriteRegister(Register.AX, "(uint16_t)(n / d)")} {WriteRegister(Register.DX, "(uint16_t)(n % d)")}",
            ],
            (4, false) =>
            [
                $"uint64_t n = (uint64_t)edx << 32 | eax; uint32_t d = {divisor};",
                $"if (d == 0 || n / d > 0xffffffffu) {fault}",
                "eax = (uint32_t)(n / d); edx = (uint32_t)(n % d);",
            ],
            _ =>
            [
                $"int64_t n = (int64_t)((uint64_t)edx << 32 | eax); int32_t d = (int32_t){divisor};",
                $"__int128 q = d ? (__int128)n / d : 0;",
                $"if (d == 0 || q > INT32_MAX || q < INT32_MIN) {fault}",
                "eax = (uint32_t)(int32_t)q; edx = (uint32_t)(int32_t)(n - (int64_t)q * d);",
            ],
        };

        return Emit(insn, code, true);
    }
}
