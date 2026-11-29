using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool Integer(Instruction insn)
    {
        if (insn.Mnemonic is >= Mnemonic.Cmova and <= Mnemonic.Cmovs)
            return Cmov(insn);

        if (insn.Mnemonic is >= Mnemonic.Seta and <= Mnemonic.Sets)
            return Emit(insn, Set(insn, 0, Condition(insn.ConditionCode)));

        if (insn.Code is Code.Stosb_m8_AL or Code.Stosw_m16_AX or Code.Stosd_m32_EAX or
                         Code.Movsb_m8_m8 or Code.Movsw_m16_m16 or Code.Movsd_m32_m32)
            return String(insn);

        return insn.Mnemonic switch
        {
            Mnemonic.Mov => Emit(insn, Set(insn, 0, Get(insn, 1))),
            Mnemonic.Movzx => Emit(insn, Set(insn, 0, Get(insn, 1))),
            Mnemonic.Movsx => Emit(insn, Set(insn, 0, $"({Unsigned(Size(insn, 0))})({Signed(Size(insn, 1))}){Get(insn, 1)}")),
            Mnemonic.Lea => Emit(insn, Set(insn, 0, EffectiveAddress(insn)), memory: false),
            Mnemonic.Push => Emit(insn, $"PUSH({Get(insn, 0)});"),
            Mnemonic.Pop => Pop(insn),
            Mnemonic.Xchg => Xchg(insn),
            Mnemonic.Add or Mnemonic.Adc or Mnemonic.Sub or Mnemonic.Sbb or Mnemonic.Cmp => Arithmetic(insn),
            Mnemonic.And or Mnemonic.Or or Mnemonic.Xor or Mnemonic.Test => Logic(insn),
            Mnemonic.Inc or Mnemonic.Dec => Step(insn),
            Mnemonic.Neg => Neg(insn),
            Mnemonic.Not => Emit(insn, Set(insn, 0, $"~{Get(insn, 0)}")),
            Mnemonic.Shl or Mnemonic.Shr or Mnemonic.Sar => Shift(insn),
            Mnemonic.Rol or Mnemonic.Ror => Rotate(insn),
            Mnemonic.Rcl or Mnemonic.Rcr => RotateCarry(insn),
            Mnemonic.Shld or Mnemonic.Shrd => DoubleShift(insn),
            Mnemonic.Mul or Mnemonic.Imul when insn.OpCount == 1 => Widen(insn),
            Mnemonic.Imul => Multiply(insn),
            Mnemonic.Div or Mnemonic.Idiv => Divide(insn),
            Mnemonic.Cdq => Emit(insn, "edx = (uint32_t)((int32_t)eax >> 31);"),
            Mnemonic.Cwde => Emit(insn, "eax = (uint32_t)(int16_t)eax;"),
            Mnemonic.Cbw => Emit(insn, WriteRegister(Register.AX, "(uint16_t)(int8_t)eax")),
            Mnemonic.Cwd => Emit(insn, WriteRegister(Register.DX, "(uint16_t)((int16_t)eax >> 15)")),
            Mnemonic.Bt or Mnemonic.Bts or Mnemonic.Btr or Mnemonic.Btc => BitTest(insn),
            Mnemonic.Bsf or Mnemonic.Bsr => BitScan(insn),
            Mnemonic.Bswap => Emit(insn, Set(insn, 0, $"__builtin_bswap32({Get(insn, 0)})")),
            Mnemonic.Lahf => Emit(insn, WriteRegister(Register.AH, Lahf())),
            Mnemonic.Sahf => Sahf(insn),
            Mnemonic.Pushfd => Emit(insn, $"PUSH({Eflags()});"),
            Mnemonic.Popfd => Popfd(insn),
            Mnemonic.Leave => Emit(insn, "esp = ebp;", "ebp = POP();"),
            Mnemonic.Cmc => Emit(insn, $"{Flag("cf")} ^= 1;"),
            Mnemonic.Clc => Emit(insn, $"{Flag("cf")} = 0;"),
            Mnemonic.Stc => Emit(insn, $"{Flag("cf")} = 1;"),
            Mnemonic.Cld => Emit(insn, "c->df = 0;"),
            Mnemonic.Std => Emit(insn, "c->df = 1;"),
            Mnemonic.Xadd => Xadd(insn),
            Mnemonic.Cmpxchg => Cmpxchg(insn),
            Mnemonic.Cmpxchg8b => Cmpxchg8b(insn),
            Mnemonic.Call => Call(insn),
            Mnemonic.Cpuid => Emit(insn, "SPILL();", "rt_cpuid(c);", "FILL();"),
            Mnemonic.Int3 => Emit(insn, $"{{ SPILL(); rt_breakpoint(c, {Hex(insn.IP32)}); }}"),
            Mnemonic.Int => Emit(insn, $"{{ SPILL(); rt_interrupt(c, {Hex(insn.IP32)}, {insn.Immediate8}); }}"),
            Mnemonic.Ud2 => Emit(insn, $"{{ SPILL(); rt_illegal(c, {Hex(insn.IP32)}); }}"),
            // pause means a spin-wait on another thread
            Mnemonic.Pause => Emit(insn, "SPIN();"),
            Mnemonic.Nop or Mnemonic.Lfence or Mnemonic.Sfence or Mnemonic.Mfence or Mnemonic.Wait => true,
            _ => false,
        };
    }

    private bool Emit(
        Instruction insn,
        string statement,
        bool memory = true) => Emit(insn, [statement], memory);

    private bool Emit(Instruction insn, params string[] statements) => Emit(insn, statements, true);

    private bool Emit(
        Instruction insn,
        IEnumerable<string> statements,
        bool memory)
    {
        Line(memory && HasMemory(insn) ? [$"uint32_t a = {Address(insn)};", .. statements] : statements);
        return true;
    }

    private void Result(
        List<string> code,
        Instruction insn,
        string result,
        RflagsBits flags)
    {
        var size = Size(insn, 0);
        var live = Live(insn) & flags;

        if (live.HasFlag(RflagsBits.ZF))
            code.Add($"{Flag("zf")} = {result} == 0;");

        if (live.HasFlag(RflagsBits.SF))
            code.Add($"{Flag("sf")} = {result} >> {size * 8 - 1};");

        if (live.HasFlag(RflagsBits.PF))
            code.Add($"{Flag("pf")} = parity({result});");
    }

    private bool Arithmetic(Instruction insn)
    {
        if (insn.Mnemonic == Mnemonic.Cmp && (Live(insn) & FlagLiveness.Arithmetic) == RflagsBits.None)
            return true;

        var type = Unsigned(Size(insn, 0));
        var top = Size(insn, 0) * 8 - 1;
        var live = Live(insn);
        var (operation, carry) = insn.Mnemonic switch
        {
            Mnemonic.Add => ("x + y", "r < x"),
            Mnemonic.Adc => ($"x + y + {Flag("cf")}", "cf ? r <= x : r < x"),
            Mnemonic.Sbb => ($"x - y - {Flag("cf")}", "cf ? x <= y : x < y"),
            _ => ("x - y", "x < y"),
        };
        var adds = insn.Mnemonic is Mnemonic.Add or Mnemonic.Adc;
        var stores = insn.Mnemonic != Mnemonic.Cmp;
        var result = stores || UsesResult(live) || insn.Mnemonic == Mnemonic.Adc && live.HasFlag(RflagsBits.CF);
        var code = new List<string>
        {
            result
                ? $"{type} x = {Get(insn, 0)}, y = {Get(insn, 1)}, r = {operation};"
                : $"{type} x = {Get(insn, 0)}, y = {Get(insn, 1)};",
        };

        if (live.HasFlag(RflagsBits.OF))
            code.Add(adds
                ? $"{Flag("of")} = ((x ^ r) & (y ^ r)) >> {top} & 1;"
                : $"{Flag("of")} = ((x ^ y) & (x ^ r)) >> {top} & 1;");

        if (live.HasFlag(RflagsBits.AF))
            code.Add($"{Flag("af")} = (x ^ y ^ r) >> 4 & 1;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = {carry};");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);

        if (stores)
            code.Add(Set(insn, 0, "r"));

        return Emit(insn, code, true);
    }

    private static bool UsesResult(RflagsBits live) =>
        (live & (RflagsBits.OF | RflagsBits.AF | RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF)) != RflagsBits.None;

    private bool Logic(Instruction insn)
    {
        if (insn.Mnemonic == Mnemonic.Test && (Live(insn) & FlagLiveness.Arithmetic) == RflagsBits.None)
            return true;

        var type = Unsigned(Size(insn, 0));
        var live = Live(insn);
        var operation = insn.Mnemonic switch
        {
            Mnemonic.Or => "|",
            Mnemonic.Xor => "^",
            _ => "&",
        };
        var stores = insn.Mnemonic != Mnemonic.Test;
        var code = new List<string>();

        if (stores || UsesResult(live))
            code.Add($"{type} r = {Get(insn, 0)} {operation} {Get(insn, 1)};");

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = 0;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = 0;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);

        if (stores)
            code.Add(Set(insn, 0, "r"));

        return Emit(insn, code, true);
    }

    private bool Step(Instruction insn)
    {
        var size = Size(insn, 0);
        var type = Unsigned(size);
        var live = Live(insn);
        var increment = insn.Mnemonic == Mnemonic.Inc;
        var code = new List<string> { $"{type} x = {Get(insn, 0)}, r = x {(increment ? '+' : '-')} 1;" };

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = {(increment ? "r" : "x")} == {Hex(1ul << (size * 8 - 1))};");

        if (live.HasFlag(RflagsBits.AF))
            code.Add($"{Flag("af")} = (x ^ r) >> 4 & 1;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
        code.Add(Set(insn, 0, "r"));
        return Emit(insn, code, true);
    }

    private bool Neg(Instruction insn)
    {
        var size = Size(insn, 0);
        var live = Live(insn);
        var code = new List<string> { $"{Unsigned(size)} x = {Get(insn, 0)}, r = -x;" };

        if (live.HasFlag(RflagsBits.OF))
            code.Add($"{Flag("of")} = x == {Hex(1ul << (size * 8 - 1))};");

        if (live.HasFlag(RflagsBits.AF))
            code.Add($"{Flag("af")} = (x ^ r) >> 4 & 1;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = x != 0;");

        Result(code, insn, "r", RflagsBits.ZF | RflagsBits.SF | RflagsBits.PF);
        code.Add(Set(insn, 0, "r"));
        return Emit(insn, code, true);
    }

    private bool Pop(Instruction insn)
    {
        if (insn.Op0Kind == OpKind.Register)
            return Emit(insn, WriteRegister(insn.Op0Register, "POP()"), memory: false);

        return Emit(insn, ["uint32_t v = POP();", $"uint32_t a = {Address(insn)};", Store(4, "a", "v")], memory: false);
    }

    private bool Xchg(Instruction insn)
    {
        var type = Unsigned(Size(insn, 0));

        if (insn.Op0Kind == OpKind.Memory)
            return Emit(insn, [$"{type} v = __atomic_exchange_n(({type} *)GUEST(a), {Get(insn, 1)}, __ATOMIC_SEQ_CST);", Set(insn, 1, "v")], true);

        return Emit(insn, $"{type} v = {Get(insn, 0)};", Set(insn, 0, Get(insn, 1)), Set(insn, 1, "v"));
    }

    private bool String(Instruction insn)
    {
        var store = insn.Mnemonic == Mnemonic.Stosb || insn.Code is Code.Stosw_m16_AX or Code.Stosd_m32_EAX;
        var size = insn.MemorySize.GetSize();
        var operation = store ? "stos" : "movs";

        var registers = store ? "&edi, eax" : "&esi, &edi";
        Line(insn.HasRepPrefix ? $"rep_{operation}({registers}, &ecx, c->df, {size});" : $"{operation}({registers}, c->df, {size});");
        return true;
    }

    private bool Cmov(Instruction insn) =>
        Emit(insn, $"uint32_t v = {Get(insn, 1)};", $"if ({Condition(insn.ConditionCode)}) {Set(insn, 0, "v")}");
}
