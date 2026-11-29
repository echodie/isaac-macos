using Iced.Intel;
using Prep.Features.Verify.Models;

namespace Prep.Features.Verify;

internal sealed class Reference : IDisposable
{
    private static readonly int[] Registers =
    [
        Unicorn.Eax, Unicorn.Ecx, Unicorn.Edx, Unicorn.Ebx, Unicorn.Esp, Unicorn.Ebp, Unicorn.Esi, Unicorn.Edi,
    ];

    private const uint Gdt = 0x30000000;
    private const uint FsSelector = 1 << 3;
    private const uint FlatSelector = 2 << 3;

    private readonly Unicorn _unicorn = new();

    // fs goes through a gdt descriptor like on windows; the other data segments stay flat
    internal Reference()
    {
        _unicorn.Map(Gdt, Unicorn.PageSize);
        _unicorn.Write(Gdt + FsSelector, BitConverter.GetBytes(Descriptor(CaseBuilder.FsBase)));
        _unicorn.Write(Gdt + FlatSelector, BitConverter.GetBytes(Descriptor(0)));
        _unicorn.SetTable(Unicorn.Gdtr, Gdt, 0xff);
        _unicorn.Set(Unicorn.Fs, FsSelector);

        foreach (var segment in new[] { Unicorn.Ds, Unicorn.Es, Unicorn.Ss })
            _unicorn.Set(segment, FlatSelector);
    }

    private static ulong Descriptor(uint baseAddress) =>
        0xfffful |
        (ulong)(baseAddress & 0xffffff) << 16 |
        0x92ul << 40 |
        0xcful << 48 |
        (ulong)(baseAddress >> 24) << 56;

    internal Outcome Run(Case test)
    {
        var insn = test.Instruction;
        var pages = new List<uint>();

        void Map(uint start, uint end)
        {
            for (var page = start & ~(uint)(Unicorn.PageSize - 1); page < end; page += Unicorn.PageSize)
            {
                if (pages.Contains(page))
                    continue;

                _unicorn.Map(page, Unicorn.PageSize);
                pages.Add(page);
            }
        }

        try
        {
            Map(insn.IP32, insn.NextIP32 + Unicorn.PageSize);
            _unicorn.Write(insn.IP32, test.Code);

            if (insn.FlowControl is FlowControl.ConditionalBranch or FlowControl.UnconditionalBranch or FlowControl.Call &&
                insn.Op0Kind == OpKind.NearBranch32)
                Map(insn.NearBranch32, insn.NearBranch32 + Unicorn.PageSize);

            foreach (var window in test.Memory)
            {
                Map(window.Address, window.Address + (uint)window.Bytes.Length);
                _unicorn.Write(window.Address, window.Bytes);
            }

            for (var i = 0; i < Registers.Length; i++)
                _unicorn.Set(Registers[i], test.Input.Registers[i]);

            _unicorn.Set(Unicorn.Eflags, test.Input.Eflags);
            LoadVectors(test.Input, Mmx(insn));

            var (error, eip) = Step(insn);
            var faulted = insn.FlowControl == FlowControl.Next
                ? error != 0 || eip != insn.NextIP32
                : error != 0 && !(error == Unicorn.FetchUnmapped && eip != insn.IP32);
            var registers = Registers.Select(register => _unicorn.Get(register)).ToArray();
            var (xmm, mm, stack, depth, top, fsw) = SaveVectors(test.Input, Mmx(insn));
            var memory = test.Memory.Select(window =>
            {
                var bytes = new byte[window.Bytes.Length];
                _unicorn.Read(window.Address, bytes);
                return new Window(window.Address, bytes);
            });

            var state = new CpuState(registers, eip, _unicorn.Get(Unicorn.Eflags), test.Input.Fs, xmm, mm, stack, depth, top, fsw);
            return new Outcome(faulted, state, [.. memory], faulted ? $"unicorn error {error} at {eip:x8}" : "");
        }
        finally
        {
            foreach (var page in pages)
                _unicorn.Unmap(page, Unicorn.PageSize);
        }
    }

    // under load qemu sometimes returns before the first instruction; that step gets retried
    private (int Error, uint Eip) Step(Instruction insn)
    {
        for (var attempt = 0; ; attempt++)
        {
            var error = insn.FlowControl == FlowControl.Next
                ? _unicorn.Run(insn.IP32, insn.NextIP32, 0)
                : _unicorn.Run(insn.IP32, 0, 1);
            var eip = _unicorn.Get(Unicorn.Eip);

            if (error != 0 || eip != insn.IP32 || attempt == 2)
                return (error, eip);
        }
    }

    private void LoadVectors(CpuState input, bool mmx)
    {
        for (var i = 0; i < 8; i++)
            _unicorn.Set(Unicorn.Xmm0 + i, input.Xmm.AsSpan(i * 16, 16));

        _unicorn.Set(Unicorn.Mxcsr, 0x1f80);
        _unicorn.Set(Unicorn.Fpcw, 0x027f);

        if (mmx)
        {
            for (var i = 0; i < 8; i++)
                _unicorn.Set(Unicorn.Fp0 + i, Extended.FromInteger(input.Mm[i]));
            return;
        }

        var tags = 0u;
        for (var physical = 0; physical < 8; physical++)
            if (((physical - (int)input.Top) & 7) >= input.Depth)
                tags |= 3u << (physical * 2);

        _unicorn.Set(Unicorn.Fpsw, input.Fsw);
        _unicorn.Set(Unicorn.Fptag, tags);

        for (var i = 0; i < input.Depth; i++)
            _unicorn.Set(Unicorn.St0 + i, Extended.FromDouble(input.St[i]));
    }

    private (byte[] Xmm, ulong[] Mm, double[] St, int Depth, uint Top, ushort Fsw) SaveVectors(CpuState input, bool mmx)
    {
        var xmm = new byte[128];
        for (var i = 0; i < 8; i++)
            _unicorn.Get(Unicorn.Xmm0 + i, 16).CopyTo(xmm, i * 16);

        if (mmx)
        {
            var mm = new ulong[8];
            for (var i = 0; i < 8; i++)
                mm[i] = Extended.Mantissa(_unicorn.Get(Unicorn.Fp0 + i, 10));

            return (xmm, mm, input.St, input.Depth, input.Top, input.Fsw);
        }

        var fsw = (ushort)_unicorn.Get(Unicorn.Fpsw);
        var top = (uint)(fsw >> 11 & 7);
        var pushed = (int)((input.Top - top) & 7);
        var depth = pushed <= 4 ? input.Depth + pushed : input.Depth - (8 - pushed);
        var stack = new double[8];
        for (var i = 0; i < depth; i++)
            stack[i] = Extended.ToDouble(_unicorn.Get(Unicorn.St0 + i, 10));

        return (xmm, input.Mm, stack, depth, top, fsw);
    }

    private static bool Mmx(Instruction insn) =>
        Enumerable.Range(0, insn.OpCount).Any(i => insn.GetOpKind(i) == OpKind.Register && insn.GetOpRegister(i).IsMM());

    public void Dispose() => _unicorn.Dispose();
}
