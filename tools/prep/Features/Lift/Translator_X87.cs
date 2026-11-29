using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool X87(Instruction insn) => insn.Mnemonic switch
    {
        Mnemonic.Fld => Emit(insn, $"fpush(c, {Loaded(insn)});"),
        Mnemonic.Fst => FloatStore(insn, pop: false),
        Mnemonic.Fstp => FloatStore(insn, pop: true),
        Mnemonic.Fild => Emit(insn, $"fpush(c, (f64)({Signed(insn.MemorySize.GetSize())}){Load(insn.MemorySize.GetSize(), "a")});"),
        Mnemonic.Fld1 => Emit(insn, "fpush(c, 1.0);"),
        Mnemonic.Fldz => Emit(insn, "fpush(c, 0.0);"),
        Mnemonic.Fadd or Mnemonic.Faddp => FloatArithmetic(insn, "add", reverse: false),
        Mnemonic.Fsub or Mnemonic.Fsubp => FloatArithmetic(insn, "sub", reverse: false),
        Mnemonic.Fsubr or Mnemonic.Fsubrp => FloatArithmetic(insn, "sub", reverse: true),
        Mnemonic.Fmul or Mnemonic.Fmulp => FloatArithmetic(insn, "mul", reverse: false),
        Mnemonic.Fdiv or Mnemonic.Fdivp => FloatArithmetic(insn, "div", reverse: false),
        Mnemonic.Fdivr or Mnemonic.Fdivrp => FloatArithmetic(insn, "div", reverse: true),
        Mnemonic.Fchs => Emit(insn, "*st(c, 0) = -*st(c, 0);"),
        Mnemonic.Fabs => Emit(insn, "*st(c, 0) = __builtin_fabs(*st(c, 0));"),
        Mnemonic.Frndint => Emit(insn, "*st(c, 0) = f87_round(c, *st(c, 0));"),
        Mnemonic.Fxch => Emit(insn, $"f64 t = *st(c, 0);", $"*st(c, 0) = {Stack(insn, 0)};", $"{Stack(insn, 0)} = t;"),
        Mnemonic.Fcom or Mnemonic.Fucom => Emit(insn, $"f87_compare(c, *st(c, 0), {FloatSource(insn, insn.OpCount - 1)});"),
        Mnemonic.Fcomp or Mnemonic.Fucomp => Emit(insn, $"f87_compare(c, *st(c, 0), {FloatSource(insn, insn.OpCount - 1)});", "fpop(c);"),
        Mnemonic.Fcompp or Mnemonic.Fucompp => Emit(insn, "f87_compare(c, *st(c, 0), *st(c, 1));", "fpop(c);", "fpop(c);"),
        Mnemonic.Fnstsw => Emit(insn, Set(insn, 0, "(uint16_t)((c->fsw & ~0x3800) | c->top << 11)")),
        Mnemonic.Fnstcw => Emit(insn, "st16(a, c->fcw);"),
        Mnemonic.Fldcw => Emit(insn, "c->fcw = ld16(a);"),
        Mnemonic.Fnclex => Emit(insn, "c->fsw &= 0x7f00;"),
        _ => false,
    };

    private static string Stack(Instruction insn, int op) => $"*st(c, {insn.GetOpRegister(op) - Register.ST0})";

    private static string FloatSource(Instruction insn, int op)
    {
        if (insn.GetOpKind(op) != OpKind.Memory)
            return Stack(insn, op);

        return insn.MemorySize switch
        {
            MemorySize.Float32 => "f87_single(ld32(a))",
            MemorySize.Float64 => "ldf64(a)",
            _ => throw new NotSupportedException($"x87 operand of {insn.MemorySize}"),
        };
    }

    // fld quiets an snan as it loads it
    private static string Loaded(Instruction insn) => insn.GetOpKind(0) != OpKind.Memory
        ? Stack(insn, 0)
        : insn.MemorySize switch
        {
            MemorySize.Float32 => "(f64)ldf32(a)",
            MemorySize.Float64 => "f64_quiet(ldf64(a))",
            _ => throw new NotSupportedException($"x87 load of {insn.MemorySize}"),
        };

    private bool FloatStore(Instruction insn, bool pop)
    {
        var value = pop ? "fpop(c)" : "*st(c, 0)";

        if (insn.Op0Kind != OpKind.Memory)
            return Emit(insn, $"f64 v = *st(c, 0);", $"{Stack(insn, 0)} = v;", pop ? "fpop(c);" : "");

        return insn.MemorySize switch
        {
            MemorySize.Float32 => Emit(insn, $"stf32(a, (f32){value});"),
            MemorySize.Float64 => Emit(insn, $"stf64(a, {value});"),
            MemorySize.Float80 => Emit(insn, $"st80(a, {value});"),
            _ => throw new NotSupportedException($"x87 store of {insn.MemorySize}"),
        };
    }

    private bool FloatArithmetic(
        Instruction insn,
        string operation,
        bool reverse)
    {
        var target = insn.GetOpKind(0) == OpKind.Register ? Stack(insn, 0) : "*st(c, 0)";
        var source = FloatSource(insn, insn.OpCount - 1);
        var (left, right) = reverse ? (source, target) : (target, source);
        var pop = insn.Mnemonic is Mnemonic.Faddp or Mnemonic.Fsubp or Mnemonic.Fsubrp or Mnemonic.Fmulp or
                                   Mnemonic.Fdivp or Mnemonic.Fdivrp;

        return Emit(insn, $"{target} = f87_{operation}({left}, {right});", pop ? "fpop(c);" : "");
    }
}
