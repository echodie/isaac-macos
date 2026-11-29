using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool SseFloat(Instruction insn) => insn.Mnemonic switch
    {
        Mnemonic.Addss => Scalar(insn, "f32", "add"),
        Mnemonic.Subss => Scalar(insn, "f32", "sub"),
        Mnemonic.Mulss => Scalar(insn, "f32", "mul"),
        Mnemonic.Divss => Scalar(insn, "f32", "div"),
        Mnemonic.Minss => Scalar(insn, "f32", "min"),
        Mnemonic.Maxss => Scalar(insn, "f32", "max"),
        Mnemonic.Sqrtss => Root(insn, "f32"),
        Mnemonic.Addsd => Scalar(insn, "f64", "add"),
        Mnemonic.Subsd => Scalar(insn, "f64", "sub"),
        Mnemonic.Mulsd => Scalar(insn, "f64", "mul"),
        Mnemonic.Divsd => Scalar(insn, "f64", "div"),
        Mnemonic.Minsd => Scalar(insn, "f64", "min"),
        Mnemonic.Maxsd => Scalar(insn, "f64", "max"),
        Mnemonic.Sqrtsd => Root(insn, "f64"),
        Mnemonic.Addps => Packed(insn, "f32", "add"),
        Mnemonic.Subps => Packed(insn, "f32", "sub"),
        Mnemonic.Mulps => Packed(insn, "f32", "mul"),
        Mnemonic.Divps => Packed(insn, "f32", "div"),
        Mnemonic.Minps => Packed(insn, "f32", "min"),
        Mnemonic.Maxps => Packed(insn, "f32", "max"),
        Mnemonic.Addpd => Packed(insn, "f64", "add"),
        Mnemonic.Subpd => Packed(insn, "f64", "sub"),
        Mnemonic.Mulpd => Packed(insn, "f64", "mul"),
        Mnemonic.Divpd => Packed(insn, "f64", "div"),
        Mnemonic.Andps or Mnemonic.Andpd or Mnemonic.Pand => Bitwise(insn, "{0} & {1}"),
        Mnemonic.Andnps or Mnemonic.Andnpd or Mnemonic.Pandn => Bitwise(insn, "~{0} & {1}"),
        Mnemonic.Orps or Mnemonic.Orpd or Mnemonic.Por => Bitwise(insn, "{0} | {1}"),
        Mnemonic.Xorps or Mnemonic.Xorpd or Mnemonic.Pxor => Bitwise(insn, "{0} ^ {1}"),
        Mnemonic.Comiss or Mnemonic.Ucomiss => Compare(insn, "f", "ldf32"),
        Mnemonic.Comisd or Mnemonic.Ucomisd => Compare(insn, "g", "ldf64"),
        Mnemonic.Cvtsi2ss => Emit(insn, $"{Simd(insn, 0)}.f[0] = (f32)(int32_t){Get(insn, 1)};"),
        Mnemonic.Cvtsi2sd => Emit(insn, $"{Simd(insn, 0)}.g[0] = (f64)(int32_t){Get(insn, 1)};"),
        Mnemonic.Cvttss2si => Emit(insn, Set(insn, 0, $"f32_to_i32_trunc({Single(insn, 1)})")),
        Mnemonic.Cvttsd2si => Emit(insn, Set(insn, 0, $"f64_to_i32_trunc({Double(insn, 1)})")),
        Mnemonic.Cvtss2si => Emit(insn, Set(insn, 0, $"f32_to_i32({Single(insn, 1)})")),
        Mnemonic.Cvtsd2si => Emit(insn, Set(insn, 0, $"f64_to_i32({Double(insn, 1)})")),
        Mnemonic.Cvtss2sd => Emit(insn, $"{Simd(insn, 0)}.g[0] = (f64){Single(insn, 1)};"),
        Mnemonic.Cvtsd2ss => Emit(insn, $"{Simd(insn, 0)}.f[0] = (f32){Double(insn, 1)};"),
        Mnemonic.Cvtdq2ps => Convert(insn, "f", 4, static i => $"(f32)y.sd[{i}]"),
        Mnemonic.Cvtdq2pd => Convert(insn, "g", 2, static i => $"(f64)y.sd[{i}]"),
        Mnemonic.Cvtps2pd => Convert(insn, "g", 2, static i => $"(f64)y.f[{i}]"),
        Mnemonic.Cvtpd2ps => Convert(insn, "f", 4, static i => i < 2 ? $"(f32)y.g[{i}]" : "0.0f"),
        Mnemonic.Cvttps2dq => Convert(insn, "d", 4, static i => $"f32_to_i32_trunc(y.f[{i}])"),
        Mnemonic.Cvtps2dq => Convert(insn, "d", 4, static i => $"f32_to_i32(y.f[{i}])"),
        Mnemonic.Cvttpd2dq => Convert(insn, "d", 4, static i => i < 2 ? $"f64_to_i32_trunc(y.g[{i}])" : "0"),
        Mnemonic.Cvtpd2dq => Convert(insn, "d", 4, static i => i < 2 ? $"f64_to_i32(y.g[{i}])" : "0"),
        _ => false,
    };

    private static string Single(Instruction insn, int op) =>
        insn.GetOpKind(op) == OpKind.Memory ? "ldf32(a)" : $"{Simd(insn, op)}.f[0]";

    private static string Double(Instruction insn, int op) =>
        insn.GetOpKind(op) == OpKind.Memory ? "ldf64(a)" : $"{Simd(insn, op)}.g[0]";

    private bool Scalar(
        Instruction insn,
        string type,
        string operation)
    {
        var lane = $"{Simd(insn, 0)}.{(type == "f32" ? "f" : "g")}[0]";
        var source = type == "f32" ? Single(insn, 1) : Double(insn, 1);
        return Emit(insn, $"{lane} = {type}_{operation}({lane}, {source});");
    }

    private bool Root(Instruction insn, string type)
    {
        var lane = $"{Simd(insn, 0)}.{(type == "f32" ? "f" : "g")}[0]";
        var source = type == "f32" ? Single(insn, 1) : Double(insn, 1);
        return Emit(insn, $"{lane} = {type}_sqrt({source});");
    }

    private bool Packed(
        Instruction insn,
        string type,
        string operation)
    {
        var (lane, count) = type == "f32" ? ("f", 4) : ("g", 2);
        var x = Simd(insn, 0);
        return Emit(insn,
            Temporary(insn, 1),
            $"for (int i = 0; i < {count}; i++) {x}.{lane}[i] = {type}_{operation}({x}.{lane}[i], y.{lane}[i]);");
    }

    private bool Bitwise(Instruction insn, string expression) =>
        Emit(insn, Temporary(insn, 1), $"{Simd(insn, 0)}.vd = {string.Format(expression, $"{Simd(insn, 0)}.vd", "y.vd")};");

    private bool Compare(
        Instruction insn,
        string lane,
        string load)
    {
        var type = lane == "f" ? "f32" : "f64";
        var source = insn.Op1Kind == OpKind.Memory ? $"{load}(a)" : $"{Simd(insn, 1)}.{lane}[0]";
        var live = Live(insn);
        var code = new List<string> { $"{type} x = {Simd(insn, 0)}.{lane}[0], y = {source};", "uint8_t u = x != x || y != y;" };

        if (live.HasFlag(RflagsBits.ZF))
            code.Add($"{Flag("zf")} = u || x == y;");

        if (live.HasFlag(RflagsBits.PF))
            code.Add($"{Flag("pf")} = u;");

        if (live.HasFlag(RflagsBits.CF))
            code.Add($"{Flag("cf")} = u || x < y;");

        foreach (var (flag, name) in new[] { (RflagsBits.OF, "of"), (RflagsBits.SF, "sf"), (RflagsBits.AF, "af") })
            if (live.HasFlag(flag))
                code.Add($"{Flag(name)} = 0;");

        return Emit(insn, code, true);
    }

    private bool Convert(
        Instruction insn,
        string lane,
        int count,
        Func<int, string> element) =>
        Emit(insn,
            Temporary(insn, 1),
            $"{Simd(insn, 0)} = (Xmm){{ .{lane} = {{ {string.Join(", ", Enumerable.Range(0, count).Select(element))} }} }};");
}
