using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private bool SseInteger(Instruction insn) => insn.Mnemonic switch
    {
        Mnemonic.Paddb => Elementwise(insn, "vb", "{0} + {1}"),
        Mnemonic.Paddw => Elementwise(insn, "vw", "{0} + {1}"),
        Mnemonic.Paddd => Elementwise(insn, "vd", "{0} + {1}"),
        Mnemonic.Paddq => Elementwise(insn, "vq", "{0} + {1}"),
        Mnemonic.Psubb => Elementwise(insn, "vb", "{0} - {1}"),
        Mnemonic.Psubw => Elementwise(insn, "vw", "{0} - {1}"),
        Mnemonic.Psubd => Elementwise(insn, "vd", "{0} - {1}"),
        Mnemonic.Psubq => Elementwise(insn, "vq", "{0} - {1}"),
        Mnemonic.Paddsb => Elementwise(insn, "vsb", "__builtin_elementwise_add_sat({0}, {1})"),
        Mnemonic.Paddsw => Elementwise(insn, "vsw", "__builtin_elementwise_add_sat({0}, {1})"),
        Mnemonic.Paddusb => Elementwise(insn, "vb", "__builtin_elementwise_add_sat({0}, {1})"),
        Mnemonic.Paddusw => Elementwise(insn, "vw", "__builtin_elementwise_add_sat({0}, {1})"),
        Mnemonic.Psubsb => Elementwise(insn, "vsb", "__builtin_elementwise_sub_sat({0}, {1})"),
        Mnemonic.Psubsw => Elementwise(insn, "vsw", "__builtin_elementwise_sub_sat({0}, {1})"),
        Mnemonic.Psubusb => Elementwise(insn, "vb", "__builtin_elementwise_sub_sat({0}, {1})"),
        Mnemonic.Psubusw => Elementwise(insn, "vw", "__builtin_elementwise_sub_sat({0}, {1})"),
        Mnemonic.Pminub => Elementwise(insn, "vb", "__builtin_elementwise_min({0}, {1})"),
        Mnemonic.Pmaxub => Elementwise(insn, "vb", "__builtin_elementwise_max({0}, {1})"),
        Mnemonic.Pminsw => Elementwise(insn, "vsw", "__builtin_elementwise_min({0}, {1})"),
        Mnemonic.Pmaxsw => Elementwise(insn, "vsw", "__builtin_elementwise_max({0}, {1})"),
        Mnemonic.Pmullw => Elementwise(insn, "vw", "{0} * {1}"),
        Mnemonic.Pcmpeqb => Elementwise(insn, "vsb", "{0} == {1}"),
        Mnemonic.Pcmpeqw => Elementwise(insn, "vsw", "{0} == {1}"),
        Mnemonic.Pcmpeqd => Elementwise(insn, "vsd", "{0} == {1}"),
        Mnemonic.Pcmpgtb => Elementwise(insn, "vsb", "{0} > {1}"),
        Mnemonic.Pcmpgtw => Elementwise(insn, "vsw", "{0} > {1}"),
        Mnemonic.Pcmpgtd => Elementwise(insn, "vsd", "{0} > {1}"),
        Mnemonic.Pmulhw => EachLane(insn, 8, "x.w[i] = (uint16_t)((int32_t)x.sw[i] * y.sw[i] >> 16);"),
        Mnemonic.Pmulhuw => EachLane(insn, 8, "x.w[i] = (uint16_t)((uint32_t)x.w[i] * y.w[i] >> 16);"),
        Mnemonic.Pmaddwd => EachLane(insn, 4, "x.d[i] = (uint32_t)(x.sw[2 * i] * y.sw[2 * i]) + (uint32_t)(x.sw[2 * i + 1] * y.sw[2 * i + 1]);"),
        Mnemonic.Pmuludq when !IsMmx(insn) => Emit(insn, Temporary(insn, 1), $"{Simd(insn, 0)}.vq = (v2u64){{ (uint64_t){Simd(insn, 0)}.d[0] * y.d[0], (uint64_t){Simd(insn, 0)}.d[2] * y.d[2] }};"),
        Mnemonic.Pavgb => EachLane(insn, 16, "x.b[i] = (uint8_t)((x.b[i] + y.b[i] + 1) >> 1);"),
        Mnemonic.Pavgw => EachLane(insn, 8, "x.w[i] = (uint16_t)((x.w[i] + y.w[i] + 1) >> 1);"),
        Mnemonic.Psllw => VectorShift(insn, "vw", 16, "<<", logical: true),
        Mnemonic.Pslld => VectorShift(insn, "vd", 32, "<<", logical: true),
        Mnemonic.Psllq => VectorShift(insn, "vq", 64, "<<", logical: true),
        Mnemonic.Psrlw => VectorShift(insn, "vw", 16, ">>", logical: true),
        Mnemonic.Psrld => VectorShift(insn, "vd", 32, ">>", logical: true),
        Mnemonic.Psrlq => VectorShift(insn, "vq", 64, ">>", logical: true),
        Mnemonic.Psraw => VectorShift(insn, "vsw", 16, ">>", logical: false),
        Mnemonic.Psrad => VectorShift(insn, "vsd", 32, ">>", logical: false),
        Mnemonic.Pslldq => ByteShift(insn, left: true),
        Mnemonic.Psrldq => ByteShift(insn, left: false),
        Mnemonic.Packsswb => Pack(insn, 8, "sw", "b", -128, 127),
        Mnemonic.Packuswb => Pack(insn, 8, "sw", "b", 0, 255),
        Mnemonic.Packssdw => Pack(insn, 4, "sd", "w", -32768, 32767),
        Mnemonic.Pmovmskb when !IsMmx(insn) => Emit(insn, $"uint32_t m = 0; for (int i = 0; i < 16; i++) m |= (uint32_t)({Simd(insn, 1)}.b[i] >> 7) << i;", Set(insn, 0, "m")),
        Mnemonic.Movmskps => Emit(insn, $"uint32_t m = 0; for (int i = 0; i < 4; i++) m |= ({Simd(insn, 1)}.d[i] >> 31) << i;", Set(insn, 0, "m")),
        Mnemonic.Movmskpd => Emit(insn, $"uint32_t m = 0; for (int i = 0; i < 2; i++) m |= (uint32_t)({Simd(insn, 1)}.q[i] >> 63) << i;", Set(insn, 0, "m")),
        Mnemonic.Pextrw => Emit(insn, Set(insn, 0, $"{Simd(insn, 1)}.w[{insn.Immediate8 & 7}]")),
        Mnemonic.Pinsrw => Emit(insn, $"{Simd(insn, 0)}.w[{insn.Immediate8 & 7}] = (uint16_t){(insn.Op1Kind == OpKind.Memory ? "ld16(a)" : ReadRegister(insn.Op1Register))};"),
        _ => false,
    };

    private bool Elementwise(
        Instruction insn,
        string type,
        string expression)
    {
        var x = $"{Simd(insn, 0)}.{type}";
        return Emit(insn, Temporary(insn, 1), $"{x} = {string.Format(expression, x, $"y.{type}")};");
    }

    private bool EachLane(
        Instruction insn,
        int lanes,
        string statement) =>
        Emit(insn,
            $"{SimdType(insn)} x = {Simd(insn, 0)}, y = {Vector(insn, 1)};",
            $"for (int i = 0; i < {lanes * Width(insn) / 16}; i++) {statement}",
            $"{Simd(insn, 0)} = x;");

    private bool VectorShift(
        Instruction insn,
        string type,
        int bits,
        string operation,
        bool logical)
    {
        var x = $"{Simd(insn, 0)}.{type}";
        var (vector, element) = Lane(type, Width(insn));
        var count = insn.Op1Kind == OpKind.Immediate8 ? $"{insn.Immediate8}ull" : $"{Vector(insn, 1)}.q[0]";

        return logical
            ? Emit(insn, $"uint64_t n = {count};", $"{x} = n > {bits - 1} ? ({vector}){{ 0 }} : {x} {operation} ({element})n;")
            : Emit(insn, $"uint64_t n = {count};", $"{x} = {x} {operation} ({element})(n > {bits - 1} ? {bits - 1} : n);");
    }

    private static (string Vector, string Element) Lane(string type, int width)
    {
        var (signed, bits) = type switch
        {
            "vb" => (false, 8),
            "vsb" => (true, 8),
            "vw" => (false, 16),
            "vsw" => (true, 16),
            "vd" => (false, 32),
            "vsd" => (true, 32),
            "vq" => (false, 64),
            _ => (true, 64),
        };
        var element = $"{(signed ? "" : "u")}int{bits}_t";
        return ($"v{width * 8 / bits}{(signed ? "i" : "u")}{bits}", element);
    }

    private bool ByteShift(Instruction insn, bool left)
    {
        var count = insn.Immediate8;
        var indices = Enumerable.Range(0, 16).Select(i => left
            ? i >= count ? i - count : 16
            : i + count < 16 ? i + count : 16);
        var x = $"{Simd(insn, 0)}.vb";

        return !IsMmx(insn) &&
               Emit(insn, $"{x} = __builtin_shufflevector({x}, (v16u8){{ 0 }}, {string.Join(", ", indices)});");
    }

    private bool Pack(
        Instruction insn,
        int lanes,
        string from,
        string to,
        int low,
        int high)
    {
        var count = lanes * Width(insn) / 16;
        return Emit(insn,
            $"{SimdType(insn)} x = {Simd(insn, 0)}, y = {Vector(insn, 1)}, r;",
            $"for (int i = 0; i < {count}; i++) {{ int32_t p = x.{from}[i], q = y.{from}[i]; " +
            $"r.{to}[i] = p < {low} ? {low} : p > {high} ? {high} : p; r.{to}[i + {count}] = q < {low} ? {low} : q > {high} ? {high} : q; }}",
            $"{Simd(insn, 0)} = r;");
    }
}
