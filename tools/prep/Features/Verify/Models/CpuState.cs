namespace Prep.Features.Verify.Models;

internal sealed record CpuState(
    uint[] Registers,
    uint Eip,
    uint Eflags,
    uint Fs,
    byte[] Xmm,
    ulong[] Mm,
    double[] St,
    int Depth,
    uint Top,
    ushort Fsw);
