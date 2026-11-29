using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool BitTest(Instruction insn)
    {
        var size = Size(insn, 0);
        var type = Unsigned(size);
        var bits = size * 8;
        var locked = insn.HasLockPrefix && insn.Op0Kind == OpKind.Memory;
        var code = new List<string>();

        if (insn.Op0Kind == OpKind.Memory && insn.Op1Kind == OpKind.Register)
        {
            code.Add($"uint32_t i = {ReadRegister(insn.Op1Register)};");
            code.Add($"a += (uint32_t)(((int{bits}_t)i >> {Log2(bits)}) * {size});");
            code.Add($"unsigned b = i & {bits - 1};");
        }
        else
        {
            code.Add($"unsigned b = {Get(insn, 1)} & {bits - 1};");
        }

        var update = insn.Mnemonic switch
        {
            Mnemonic.Bts => ("|", $"({type})1 << b"),
            Mnemonic.Btr => ("&", $"({type})~(({type})1 << b)"),
            Mnemonic.Btc => ("^", $"({type})1 << b"),
            _ => ((string, string)?)null,
        };

        if (locked && update is (string atomic, string mask))
        {
            var builtin = atomic switch { "|" => "or", "&" => "and", _ => "xor" };
            code.Add($"{type} x = __atomic_fetch_{builtin}(({type} *)GUEST(a), {mask}, __ATOMIC_SEQ_CST);");
        }
        else
        {
            code.Add($"{type} x = {Get(insn, 0)};");

            if (update is (string operation, string operand))
                code.Add(Set(insn, 0, $"x {operation} {operand}"));
        }

        if (Live(insn).HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = x >> b & 1;");

        return Emit(insn, code, true);
    }

    private bool BitScan(Instruction insn)
    {
        var forward = insn.Mnemonic == Mnemonic.Bsf;
        var index = forward ? "__builtin_ctz(y)" : "31 - __builtin_clz(y)";

        return Emit(insn,
            $"uint32_t y = {Get(insn, 1)};",
            $"{Flag("zf")} = y == 0;",
            $"if (y) {Set(insn, 0, index)}");
    }

    private static int Log2(int value) => System.Numerics.BitOperations.Log2((uint)value);
}
