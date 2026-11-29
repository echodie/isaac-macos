using Iced.Intel;

namespace Prep.Features.Lift;

internal sealed partial class Translator
{
    private static string Gpr(Register register) => register.GetFullRegister32() switch
    {
        Register.EAX => "eax",
        Register.ECX => "ecx",
        Register.EDX => "edx",
        Register.EBX => "ebx",
        Register.ESP => "esp",
        Register.EBP => "ebp",
        Register.ESI => "esi",
        Register.EDI => "edi",
        _ => throw new NotSupportedException($"register {register}"),
    };

    private static bool IsHighByte(Register register) => register is >= Register.AH and <= Register.BH;

    private static string Unsigned(int size) => size switch
    {
        1 => "uint8_t",
        2 => "uint16_t",
        4 => "uint32_t",
        8 => "uint64_t",
        _ => throw new NotSupportedException($"{size}-byte integer"),
    };

    private static string Signed(int size) => Unsigned(size)[1..];

    private static string Hex(ulong value) => $"0x{value:x}u";

    private static int Size(Instruction insn, int op) => insn.GetOpKind(op) switch
    {
        OpKind.Register => insn.GetOpRegister(op).GetSize(),
        OpKind.Memory => insn.MemorySize.GetSize(),
        OpKind.Immediate8 => 1,
        OpKind.Immediate16 or OpKind.Immediate8to16 => 2,
        _ => 4,
    };

    private static bool HasMemory(Instruction insn)
    {
        for (var i = 0; i < insn.OpCount; i++)
            if (insn.GetOpKind(i) == OpKind.Memory)
                return true;

        return false;
    }

    private static string EffectiveAddress(Instruction insn)
    {
        var terms = new List<string>();

        if (insn.MemoryBase != Register.None)
            terms.Add(Gpr(insn.MemoryBase));

        if (insn.MemoryIndex != Register.None)
            terms.Add(insn.MemoryIndexScale == 1 ? Gpr(insn.MemoryIndex) : $"{Gpr(insn.MemoryIndex)} * {insn.MemoryIndexScale}");

        var displacement = insn.MemoryDisplacement32;

        if (terms.Count == 0)
            return Hex(displacement);

        if (displacement == 0)
            return string.Join(" + ", terms);

        return (int)displacement < 0 && (int)displacement > -0x10000
            ? $"{string.Join(" + ", terms)} - {Hex((uint)-(int)displacement)}"
            : $"{string.Join(" + ", terms)} + {Hex(displacement)}";
    }

    private static string Address(Instruction insn) =>
        insn.MemorySegment == Register.FS ? $"c->fs + {EffectiveAddress(insn)}" : EffectiveAddress(insn);

    private static string Load(int size, string address) => size switch
    {
        1 => $"ld8({address})",
        2 => $"ld16({address})",
        4 => $"ld32({address})",
        8 => $"ld64({address})",
        _ => throw new NotSupportedException($"{size}-byte load"),
    };

    private static string Store(int size, string address, string value) => size switch
    {
        1 => $"st8({address}, {value});",
        2 => $"st16({address}, {value});",
        4 => $"st32({address}, {value});",
        8 => $"st64({address}, {value});",
        _ => throw new NotSupportedException($"{size}-byte store"),
    };

    private static string Get(Instruction insn, int op) => insn.GetOpKind(op) switch
    {
        OpKind.Register => ReadRegister(insn.GetOpRegister(op)),
        OpKind.Memory => Load(insn.MemorySize.GetSize(), "a"),
        _ => Hex(insn.GetImmediate(op) & Mask(Size(insn, 0))),
    };

    private static string Set(Instruction insn, int op, string value) => insn.GetOpKind(op) switch
    {
        OpKind.Register => WriteRegister(insn.GetOpRegister(op), value),
        OpKind.Memory => Store(insn.MemorySize.GetSize(), "a", value),
        _ => throw new NotSupportedException($"write to {insn.GetOpKind(op)}"),
    };

    private static string ReadRegister(Register register) => register switch
    {
        Register.CS => "(uint16_t)0x23",
        Register.FS => "(uint16_t)0x53",
        Register.DS or Register.ES or Register.SS or Register.GS => "(uint16_t)0x2b",
        _ => ReadGeneralRegister(register),
    };

    private static string ReadGeneralRegister(Register register) => register.GetSize() switch
    {
        1 when IsHighByte(register) => $"(uint8_t)({Gpr(register)} >> 8)",
        1 => $"(uint8_t){Gpr(register)}",
        2 => $"(uint16_t){Gpr(register)}",
        4 => Gpr(register),
        _ => throw new NotSupportedException($"register {register}"),
    };

    private static string WriteRegister(Register register, string value)
    {
        var full = Gpr(register);

        return register.GetSize() switch
        {
            1 when IsHighByte(register) => $"{full} = ({full} & 0xffff00ffu) | (uint32_t)(uint8_t)({value}) << 8;",
            1 => $"{full} = ({full} & 0xffffff00u) | (uint8_t)({value});",
            2 => $"{full} = ({full} & 0xffff0000u) | (uint16_t)({value});",
            4 => $"{full} = {value};",
            _ => throw new NotSupportedException($"register {register}"),
        };
    }

    private static ulong Mask(int size) => size >= 8 ? ulong.MaxValue : (1ul << (size * 8)) - 1;
}
