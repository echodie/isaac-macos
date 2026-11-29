using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool Sse(Instruction insn) => insn.Mnemonic switch
    {
        Mnemonic.Movss => Move(insn, 4),
        Mnemonic.Movsd => Move(insn, 8),
        Mnemonic.Movaps or Mnemonic.Movups or Mnemonic.Movapd or Mnemonic.Movupd or
            Mnemonic.Movdqa or Mnemonic.Movdqu => Move(insn, 16),
        Mnemonic.Movd when IsSimd(insn, 0) || IsSimd(insn, 1) => MoveScalar(insn, 4),
        Mnemonic.Movq when IsSimd(insn, 0) || IsSimd(insn, 1) => MoveScalar(insn, 8),
        Mnemonic.Movlps or Mnemonic.Movlpd => MoveHalf(insn, 0),
        Mnemonic.Movhps or Mnemonic.Movhpd => MoveHalf(insn, 1),
        Mnemonic.Movhlps => Emit(insn, $"{Simd(insn, 0)}.q[0] = {Simd(insn, 1)}.q[1];"),
        Mnemonic.Movlhps => Emit(insn, $"{Simd(insn, 0)}.q[1] = {Simd(insn, 1)}.q[0];"),
        Mnemonic.Unpcklps or Mnemonic.Punpckldq => Interleave(insn, "vd", 4, high: false),
        Mnemonic.Unpckhps or Mnemonic.Punpckhdq => Interleave(insn, "vd", 4, high: true),
        Mnemonic.Unpcklpd or Mnemonic.Punpcklqdq => Interleave(insn, "vq", 8, high: false),
        Mnemonic.Unpckhpd or Mnemonic.Punpckhqdq => Interleave(insn, "vq", 8, high: true),
        Mnemonic.Punpcklbw => Interleave(insn, "vb", 1, high: false),
        Mnemonic.Punpckhbw => Interleave(insn, "vb", 1, high: true),
        Mnemonic.Punpcklwd => Interleave(insn, "vw", 2, high: false),
        Mnemonic.Punpckhwd => Interleave(insn, "vw", 2, high: true),
        Mnemonic.Shufps => Shuffle(insn),
        Mnemonic.Pshufd => Permute(insn, "vd", 4, 0),
        Mnemonic.Pshuflw => Permute(insn, "vw", 4, 0),
        Mnemonic.Pshufhw => Permute(insn, "vw", 4, 4),
        Mnemonic.Stmxcsr => Emit(insn, "st32(a, c->mxcsr);"),
        Mnemonic.Emms => true,
        _ => SseFloat(insn) || SseInteger(insn),
    };

    private static bool IsSimd(Instruction insn, int op) =>
        insn.GetOpKind(op) == OpKind.Register && insn.GetOpRegister(op) is var register && (register.IsXMM() || register.IsMM());

    private static bool IsMmx(Instruction insn) =>
        Enumerable.Range(0, insn.OpCount).Any(op => insn.GetOpKind(op) == OpKind.Register && insn.GetOpRegister(op).IsMM());

    private static int Width(Instruction insn) => IsMmx(insn) ? 8 : 16;

    private static string Simd(Register register) =>
        register.IsMM() ? $"c->mm[{register - Register.MM0}]" : $"c->xmm[{register - Register.XMM0}]";

    private static string Simd(Instruction insn, int op) => Simd(insn.GetOpRegister(op));

    private static string SimdType(Instruction insn) => IsMmx(insn) ? "Mmx" : "Xmm";

    private static string Vector(Instruction insn, int op) =>
        insn.GetOpKind(op) != OpKind.Memory ? Simd(insn, op) : IsMmx(insn) ? "ldmm(a)" : "ld128(a)";

    private static string Temporary(Instruction insn, int op) => $"{SimdType(insn)} y = {Vector(insn, op)};";

    private bool Move(Instruction insn, int size)
    {
        if (insn.Op0Kind == OpKind.Memory)
            return Emit(insn, size switch
            {
                4 => $"st32(a, {Simd(insn, 1)}.d[0]);",
                8 => $"st64(a, {Simd(insn, 1)}.q[0]);",
                _ => $"st128(a, {Simd(insn, 1)});",
            });

        var target = Simd(insn, 0);

        if (insn.Op1Kind == OpKind.Memory)
            return Emit(insn, size switch
            {
                4 => $"{target}.vd = (v4u32){{ ld32(a) }};",
                8 => $"{target}.vq = (v2u64){{ ld64(a) }};",
                _ => $"{target} = ld128(a);",
            });

        return Emit(insn, size switch
        {
            4 => $"{target}.d[0] = {Simd(insn, 1)}.d[0];",
            8 => $"{target}.q[0] = {Simd(insn, 1)}.q[0];",
            _ => $"{target} = {Simd(insn, 1)};",
        });
    }

    private bool MoveScalar(Instruction insn, int size)
    {
        var lane = size == 4 ? "d" : "q";

        if (IsSimd(insn, 0))
        {
            var vector = (Width(insn), size) switch
            {
                (8, 4) => "v2u32",
                (8, _) => "v1u64",
                (_, 4) => "v4u32",
                _ => "v2u64",
            };
            var source = IsSimd(insn, 1) ? $"{Simd(insn, 1)}.{lane}[0]" : Get(insn, 1);
            return Emit(insn, $"{Simd(insn, 0)}.v{lane} = ({vector}){{ {source} }};");
        }

        var value = $"{Simd(insn, 1)}.{lane}[0]";
        return Emit(insn, insn.Op0Kind == OpKind.Memory ? Store(size, "a", value) : Set(insn, 0, value));
    }

    private bool MoveHalf(Instruction insn, int half) =>
        insn.Op0Kind == OpKind.Memory
            ? Emit(insn, $"st64(a, {Simd(insn, 1)}.q[{half}]);")
            : Emit(insn, $"{Simd(insn, 0)}.q[{half}] = ld64(a);");

    private bool Interleave(
        Instruction insn,
        string type,
        int element,
        bool high)
    {
        var lanes = Width(insn) / element;
        var first = high ? lanes / 2 : 0;
        var indices = Enumerable.Range(0, lanes / 2).SelectMany(i => new[] { first + i, lanes + first + i });

        return Emit(insn, Temporary(insn, 1),
            $"{Simd(insn, 0)}.{type} = __builtin_shufflevector({Simd(insn, 0)}.{type}, y.{type}, {string.Join(", ", indices)});");
    }

    private bool Shuffle(Instruction insn)
    {
        var order = insn.Immediate8;
        var x = Simd(insn, 0);
        return Emit(insn, Temporary(insn, 1),
            $"{x}.vd = __builtin_shufflevector({x}.vd, y.vd, {order & 3}, {order >> 2 & 3}, {(order >> 4 & 3) + 4}, {(order >> 6 & 3) + 4});");
    }

    private bool Permute(
        Instruction insn,
        string type,
        int count,
        int first)
    {
        var order = insn.Immediate8;
        var lanes = type == "vd" ? 4 : 8;
        var indices = Enumerable.Range(0, lanes)
            .Select(i => i >= first && i < first + count ? first + (order >> 2 * (i - first) & 3) : i);

        return Emit(insn, Temporary(insn, 1),
            $"{Simd(insn, 0)}.{type} = __builtin_shufflevector(y.{type}, y.{type}, {string.Join(", ", indices)});");
    }
}
