using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private const uint InterruptEnable = 0x200;
    private const uint CpuIdentification = 0x200000;

    private string Lahf() =>
        $"(uint8_t)({Flag("sf")} << 7 | {Flag("zf")} << 6 | {Flag("af")} << 4 | {Flag("pf")} << 2 | 2 | {Flag("cf")})";

    private bool Sahf(Instruction insn)
    {
        var live = Live(insn);
        var code = new List<string> { "uint8_t h = eax >> 8;" };

        foreach (var (flag, name, bit) in AhFlags)
            if (live.HasFlag(flag))
                code.Add($"{Flag(name)} = h >> {bit} & 1;");

        return Emit(insn, code, true);
    }

    private string Eflags() =>
        $"(uint32_t){Flag("of")} << 11 | c->df << 10 | {Flag("sf")} << 7 | {Flag("zf")} << 6 | " +
        $"{Flag("af")} << 4 | {Flag("pf")} << 2 | 2 | {Flag("cf")} | {Hex(InterruptEnable)} | (c->eflags & {Hex(CpuIdentification)})";

    private bool Popfd(Instruction insn)
    {
        var live = Live(insn);
        var code = new List<string> { "uint32_t v = POP();" };

        foreach (var (flag, name, bit) in AhFlags.Append((RflagsBits.OF, "of", 11)))
            if (live.HasFlag(flag))
                code.Add($"{Flag(name)} = v >> {bit} & 1;");

        code.Add("c->df = v >> 10 & 1;");
        code.Add($"c->eflags = v & {Hex(CpuIdentification)};");
        return Emit(insn, code, false);
    }

    private static readonly (RflagsBits Flag, string Name, int Bit)[] AhFlags =
    [
        (RflagsBits.SF, "sf", 7),
        (RflagsBits.ZF, "zf", 6),
        (RflagsBits.AF, "af", 4),
        (RflagsBits.PF, "pf", 2),
        (RflagsBits.CF, "cf", 0),
    ];
}
