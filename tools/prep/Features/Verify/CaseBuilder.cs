using Iced.Intel;
using Prep.Features.Verify.Models;

namespace Prep.Features.Verify;

internal sealed class CaseBuilder(Random random)
{
    internal const uint Data = 0x10000000;
    internal const uint Stack = 0x00200000;
    internal const uint FsBase = 0x20000000;

    private const int Esp = 4;
    private const int Ebp = 5;
    private const int Esi = 6;
    private const int Edi = 7;
    private const int Ecx = 1;

    private static readonly uint[] Interesting = [0, 1, 2, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffffe];

    private static readonly float[] Floats =
    [
        0, -0f, 1, -1, 0.5f, -2.5f, 3.75f, 1e-40f, -1e-40f, float.Epsilon, float.MaxValue, float.MinValue,
        float.PositiveInfinity, float.NegativeInfinity, float.NaN, BitConverter.UInt32BitsToSingle(0x7fa00000),
        2147483648f, -2147483648f, 2147483520f, 16777217f, 1.5e9f, -0.75f, 123.456f,
    ];

    private static readonly double[] Doubles =
    [
        0, -0d, 1, -1, 0.5, -2.5, 3.75, 1e-310, -1e-310, double.Epsilon, double.MaxValue, double.MinValue,
        double.PositiveInfinity, double.NegativeInfinity, double.NaN, BitConverter.UInt64BitsToDouble(0x7ff4000000000000),
        2147483648.0, -2147483648.5, 2147483647.75, 4503599627370497.0, 1e300, -1e-300, 0.1, 123.456,
    ];

    internal Case? Build(
        int probe,
        Instruction insn,
        byte[] code)
    {
        var registers = Enumerable.Range(0, 8).Select(_ => Value()).ToArray();
        registers[Esp] = Stack + (uint)random.Next(0x200, 0xe00) & ~3u;
        var eflags = (uint)random.Next() & 0xcd5 | 0x202 | (random.Next(2) == 0 ? 0x200000u : 0);
        var ranges = new List<(uint Start, uint End)> { (registers[Esp] - 64, registers[Esp] + 64) };

        if (insn.Mnemonic == Mnemonic.Leave)
            registers[Ebp] = registers[Esp] + 16;

        if (IsString(insn))
        {
            registers[Esi] = Data + 0x400 + (uint)random.Next(0x40);
            registers[Edi] = random.Next(4) == 0 ? registers[Esi] + (uint)random.Next(1, 16) : Data + 0xa00 + (uint)random.Next(0x40);
            registers[Ecx] = insn.HasRepPrefix ? (uint)random.Next(9) : registers[Ecx];

            var span = (uint)(insn.MemorySize.GetSize() * (insn.HasRepPrefix ? registers[Ecx] + 1 : 1)) + 64;
            ranges.Add((registers[Esi] - 64, registers[Esi] + span));
            ranges.Add((registers[Edi] - 64, registers[Edi] + span));
        }
        else if (HasMemory(insn) && insn.Mnemonic != Mnemonic.Lea)
        {
            var address = Place(insn, registers);

            if (address < 0x10000 || address > 0xfff00000 || address - insn.IP32 + 0x2000 < 0x4000)
                return null;

            ranges.Add((address - 32, address + (uint)insn.MemorySize.GetSize() + 32));
        }

        var depth = Math.Clamp(Math.Max(StackNeeded(insn), random.Next(1, 5)), 0, Pushes(insn) ? 7 : 8);
        var top = (uint)random.Next(8);
        var input = new CpuState(
            registers, insn.IP32, eflags, FsBase,
            Vectors(), [.. Enumerable.Range(0, 8).Select(_ => (ulong)Value() << 32 | Value())],
            [.. Enumerable.Range(0, 8).Select(_ => Quiet(Number()))], depth, top, (ushort)(top << 11));

        var memory = Merge(ranges).Select(Fill).ToArray();
        var operand = ranges.Count > 1 ? ranges[^1].Start + 32 : 0;
        SeedOperand(insn, memory, operand);
        AvoidNaNPairs(insn, input.Xmm, memory, operand);
        return new Case(probe, insn, code, input, memory);
    }

    // qemu (so unicorn) picks the x87 nan in sse ops, but intel takes the first operand like we do
    private static void AvoidNaNPairs(
        Instruction insn,
        byte[] xmm,
        Window[] memory,
        uint operand)
    {
        if (insn.Mnemonic is not (Mnemonic.Addss or Mnemonic.Subss or Mnemonic.Mulss or Mnemonic.Divss or
                                  Mnemonic.Addsd or Mnemonic.Subsd or Mnemonic.Mulsd or Mnemonic.Divsd or
                                  Mnemonic.Addps or Mnemonic.Subps or Mnemonic.Mulps or Mnemonic.Divps or
                                  Mnemonic.Addpd or Mnemonic.Subpd or Mnemonic.Mulpd or Mnemonic.Divpd))
            return;

        var size = insn.Mnemonic.ToString().EndsWith('d') ? 8 : 4;
        var lanes = insn.Mnemonic.ToString()[^2] == 'p' ? 16 / size : 1;
        var target = xmm.AsSpan((insn.Op0Register - Register.XMM0) * 16, 16);
        ReadOnlySpan<byte> source;

        if (insn.Op1Kind == OpKind.Register)
            source = xmm.AsSpan((insn.Op1Register - Register.XMM0) * 16, 16);
        else if (memory.FirstOrDefault(w => operand >= w.Address && operand + 16 <= w.Address + w.Bytes.Length) is { } window)
            source = window.Bytes.AsSpan((int)(operand - window.Address), 16);
        else
            return;

        for (var lane = 0; lane < lanes; lane++)
            if (IsNaN(target.Slice(lane * size, size)) && IsNaN(source.Slice(lane * size, size)))
                (size == 4 ? BitConverter.GetBytes(1f) : BitConverter.GetBytes(1d)).CopyTo(target.Slice(lane * size, size));
    }

    private static bool IsNaN(ReadOnlySpan<byte> bytes) =>
        bytes.Length == 4 ? float.IsNaN(BitConverter.ToSingle(bytes)) : double.IsNaN(BitConverter.ToDouble(bytes));

    private byte[] Vectors()
    {
        var bytes = new byte[128];

        for (var lane = 0; lane < 32; lane++)
        {
            var bits = random.Next(3) switch
            {
                0 => BitConverter.SingleToUInt32Bits(Floats[random.Next(Floats.Length)]),
                1 => (uint)random.NextInt64(),
                _ => Value(),
            };
            BitConverter.TryWriteBytes(bytes.AsSpan(lane * 4), bits);
        }

        for (var lane = 0; lane < 16; lane++)
            if (random.Next(3) == 0)
                BitConverter.TryWriteBytes(bytes.AsSpan(lane * 8), BitConverter.DoubleToUInt64Bits(Doubles[random.Next(Doubles.Length)]));

        return bytes;
    }

    private double Number() => random.Next(4) == 0 ? random.NextDouble() * 1e6 - 5e5 : Doubles[random.Next(Doubles.Length)];

    // x87 regs never hold an snan since loads quiet them, and qemu 5 keeps a loaded snan, so those
    // cases are skipped
    private static double Quiet(double value) =>
        double.IsNaN(value) ? BitConverter.UInt64BitsToDouble(BitConverter.DoubleToUInt64Bits(value) | 0x8000000000000) : value;

    private static float Quiet(float value) =>
        float.IsNaN(value) ? BitConverter.UInt32BitsToSingle(BitConverter.SingleToUInt32Bits(value) | 0x400000) : value;

    private void SeedOperand(Instruction insn, Window[] memory, uint address)
    {
        var window = memory.FirstOrDefault(w => address != 0 && address >= w.Address && address + 16 <= w.Address + w.Bytes.Length);

        if (window is null)
            return;

        var at = (int)(address - window.Address);
        var x87 = insn.Code.ToString().StartsWith('F');

        if (x87 && insn.MemorySize == MemorySize.Float32)
            BitConverter.TryWriteBytes(window.Bytes.AsSpan(at), Quiet(BitConverter.ToSingle(window.Bytes, at)));

        if (x87 && insn.MemorySize == MemorySize.Float64)
            BitConverter.TryWriteBytes(window.Bytes.AsSpan(at), Quiet(BitConverter.ToDouble(window.Bytes, at)));

        if (random.Next(2) == 0)
            return;

        switch (insn.MemorySize)
        {
            case MemorySize.Float32 or MemorySize.Packed128_Float32 or MemorySize.Packed64_Float32:
                for (var i = 0; i + 4 <= insn.MemorySize.GetSize(); i += 4)
                    BitConverter.TryWriteBytes(window.Bytes.AsSpan(at + i), x87 ? Quiet(Floats[random.Next(Floats.Length)]) : Floats[random.Next(Floats.Length)]);
                break;

            case MemorySize.Float64 or MemorySize.Packed128_Float64:
                for (var i = 0; i + 8 <= insn.MemorySize.GetSize(); i += 8)
                    BitConverter.TryWriteBytes(window.Bytes.AsSpan(at + i), x87 ? Quiet(Doubles[random.Next(Doubles.Length)]) : Doubles[random.Next(Doubles.Length)]);
                break;
        }
    }

    private static int StackNeeded(Instruction insn) =>
        Enumerable.Range(0, insn.OpCount)
            .Where(i => insn.GetOpKind(i) == OpKind.Register && insn.GetOpRegister(i).IsST())
            .Select(i => insn.GetOpRegister(i) - Register.ST0 + 1)
            .DefaultIfEmpty(0)
            .Max() + (insn.Mnemonic is Mnemonic.Fcompp or Mnemonic.Fucompp ? 2 : 0);

    private static bool Pushes(Instruction insn) =>
        insn.Mnemonic is Mnemonic.Fld or Mnemonic.Fild or Mnemonic.Fld1 or Mnemonic.Fldz;

    private uint Value() => random.Next(3) switch
    {
        0 => Interesting[random.Next(Interesting.Length)],
        1 => (uint)random.Next(-0x100, 0x100),
        _ => (uint)random.NextInt64(),
    };

    private uint Place(Instruction insn, uint[] registers)
    {
        var target = Data + (uint)random.Next(0x40, 0xf00);

        if (IsAtomic(insn))
            target &= ~(uint)(insn.MemorySize.GetSize() - 1);
        var displacement = insn.MemoryDisplacement32;
        var scale = (uint)insn.MemoryIndexScale;
        var baseIndex = Index(insn.MemoryBase);
        var indexIndex = Index(insn.MemoryIndex);

        if (baseIndex is { } b && b != Esp)
        {
            if (indexIndex == b)
                registers[b] = (target - displacement) / (1 + scale);
            else
                registers[b] = target - displacement - (indexIndex is { } i ? registers[i] * scale : 0);
        }
        else if (baseIndex is null && indexIndex is { } i && i != Esp)
        {
            registers[i] = (target - displacement) / scale;
        }
        else if (indexIndex is { } small)
        {
            registers[small] = (uint)random.Next(-8, 8);
        }

        var address = displacement +
                      (baseIndex is { } baseRegister ? registers[baseRegister] : 0) +
                      (indexIndex is { } indexRegister ? registers[indexRegister] * scale : 0);

        return insn.MemorySegment == Register.FS ? FsBase + address : address;
    }

    private Window Fill((uint Start, uint End) range)
    {
        var bytes = new byte[range.End - range.Start];
        random.NextBytes(bytes);
        return new Window(range.Start, bytes);
    }

    private static IEnumerable<(uint Start, uint End)> Merge(List<(uint Start, uint End)> ranges)
    {
        var sorted = ranges.OrderBy(static range => range.Start).ToList();
        var current = sorted[0];

        foreach (var range in sorted.Skip(1))
        {
            if (range.Start <= current.End)
            {
                current = (current.Start, Math.Max(current.End, range.End));
                continue;
            }

            yield return current;
            current = range;
        }
        yield return current;
    }

    private static int? Index(Register register) =>
        register == Register.None ? null : register.GetFullRegister32() - Register.EAX;

    private static bool IsAtomic(Instruction insn) =>
        insn.HasLockPrefix || insn.Mnemonic is Mnemonic.Xchg or Mnemonic.Cmpxchg8b;

    private static bool IsString(Instruction insn) =>
        insn.Code is Code.Stosb_m8_AL or Code.Stosw_m16_AX or Code.Stosd_m32_EAX or
                     Code.Movsb_m8_m8 or Code.Movsw_m16_m16 or Code.Movsd_m32_m32;

    private static bool HasMemory(Instruction insn)
    {
        for (var i = 0; i < insn.OpCount; i++)
            if (insn.GetOpKind(i) == OpKind.Memory)
                return true;

        return false;
    }
}
