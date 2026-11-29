using System.Reflection;
using System.Runtime.InteropServices;

namespace Prep.Features.Verify;

internal sealed partial class Unicorn : IDisposable
{
    internal const int PageSize = 0x1000;

    internal const int Eax = 19;
    internal const int Ebp = 20;
    internal const int Ebx = 21;
    internal const int Ecx = 22;
    internal const int Edi = 23;
    internal const int Edx = 24;
    internal const int Eflags = 25;
    internal const int Eip = 26;
    internal const int Esi = 29;
    internal const int Esp = 30;
    internal const int Fs = 32;
    internal const int Ds = 17;
    internal const int Es = 28;
    internal const int Ss = 49;
    internal const int Gdtr = 243;
    internal const int Fpsw = 31;
    internal const int Fp0 = 82;
    internal const int St0 = 114;
    internal const int Xmm0 = 122;
    internal const int Fpcw = 246;
    internal const int Fptag = 247;
    internal const int Mxcsr = 249;

    private const string Library = "unicorn";
    private const int ArchX86 = 4;
    private const int Mode32 = 4;
    private const uint ProtectAll = 7;

    private readonly nint _engine;

    internal static void Use(string library) =>
        NativeLibrary.SetDllImportResolver(Assembly.GetExecutingAssembly(), (name, _, _) =>
            name == Library ? NativeLibrary.Load(library) : 0);

    internal Unicorn() => Check(uc_open(ArchX86, Mode32, out _engine));

    internal void Map(uint address, uint size) => Check(uc_mem_map(_engine, address, size, ProtectAll));

    internal void Unmap(uint address, uint size) => Check(uc_mem_unmap(_engine, address, size));

    internal unsafe void Write(uint address, ReadOnlySpan<byte> bytes)
    {
        fixed (byte* data = bytes)
            Check(uc_mem_write(_engine, address, data, (nuint)bytes.Length));
    }

    internal unsafe void Read(uint address, Span<byte> bytes)
    {
        fixed (byte* data = bytes)
            Check(uc_mem_read(_engine, address, data, (nuint)bytes.Length));
    }

    internal unsafe void Set(int register, uint value) => Check(uc_reg_write(_engine, register, &value));

    internal unsafe void Set(int register, ReadOnlySpan<byte> value)
    {
        Span<byte> buffer = stackalloc byte[16];
        value.CopyTo(buffer);

        fixed (byte* data = buffer)
            Check(uc_reg_write(_engine, register, data));
    }

    internal unsafe byte[] Get(int register, int size)
    {
        Span<byte> buffer = stackalloc byte[16];

        fixed (byte* data = buffer)
            Check(uc_reg_read(_engine, register, data));

        return buffer[..size].ToArray();
    }

    internal unsafe uint Get(int register)
    {
        var value = 0ul;
        Check(uc_reg_read(_engine, register, &value));
        return (uint)value;
    }

    internal unsafe void SetTable(int register, uint baseAddress, uint limit)
    {
        var table = new Mmr { Base = baseAddress, Limit = limit };
        Check(uc_reg_write(_engine, register, &table));
    }

    internal const int FetchUnmapped = 8;

    internal int Run(uint begin, uint until, int count) => uc_emu_start(_engine, begin, until, 10_000_000, (nuint)count);

    [StructLayout(LayoutKind.Sequential)]
    private struct Mmr
    {
        public ushort Selector;
        public ulong Base;
        public uint Limit;
        public uint Flags;
    }

    public void Dispose() => uc_close(_engine);

    private static void Check(int error)
    {
        if (error != 0)
            throw new InvalidOperationException($"unicorn: {Marshal.PtrToStringUTF8(uc_strerror(error))}");
    }

    [LibraryImport(Library)]
    private static partial int uc_open(int arch, int mode, out nint engine);

    [LibraryImport(Library)]
    private static partial int uc_close(nint engine);

    [LibraryImport(Library)]
    private static partial int uc_mem_map(nint engine, ulong address, nuint size, uint perms);

    [LibraryImport(Library)]
    private static partial int uc_mem_unmap(nint engine, ulong address, nuint size);

    [LibraryImport(Library)]
    private static unsafe partial int uc_mem_write(nint engine, ulong address, byte* bytes, nuint size);

    [LibraryImport(Library)]
    private static unsafe partial int uc_mem_read(nint engine, ulong address, byte* bytes, nuint size);

    [LibraryImport(Library)]
    private static unsafe partial int uc_reg_write(nint engine, int register, void* value);

    [LibraryImport(Library)]
    private static unsafe partial int uc_reg_read(nint engine, int register, void* value);

    [LibraryImport(Library)]
    private static partial int uc_emu_start(nint engine, ulong begin, ulong until, ulong timeout, nuint count);

    [LibraryImport(Library)]
    private static partial nint uc_strerror(int error);
}
