using System.Buffers.Binary;
using System.Text;
using Prep.Common.Pe.Models;

namespace Prep.Common.Pe;

internal sealed partial class PeImage
{
    private const ushort DosMagic = 0x5a4d;
    private const uint NtMagic = 0x4550;
    private const ushort MachineI386 = 0x14c;
    private const ushort Pe32Magic = 0x10b;
    private const uint SteamStubHeaderSize = 0xf0;
    private const uint SteamStubSignature = 0xc0dec0df;

    private readonly byte[] _memory;
    private readonly PeDirectory _resources;

    internal uint ImageBase { get; }
    internal uint SizeOfImage { get; }
    internal uint EntryPoint { get; }
    internal uint StackReserve { get; }
    internal uint StackCommit { get; }
    internal PeSection[] Sections { get; }
    internal PeImport[] Imports { get; }
    internal uint[] Relocations { get; }
    internal PeTls? Tls { get; }
    internal uint[] SafeSehHandlers { get; }
    internal uint SecurityCookie { get; }
    internal ReadOnlyMemory<byte> Memory => _memory;

    private PeImage(byte[] file)
    {
        var nt = U32(file, 0x3c);

        if (U16(file, 0) != DosMagic ||
            U32(file, nt) != NtMagic ||
            U16(file, nt + 4) != MachineI386)
            throw new InvalidDataException("not a 32-bit x86 PE image");

        var optional = nt + 24;

        if (U16(file, optional) != Pe32Magic)
            throw new InvalidDataException("not a PE32 image");

        ImageBase = U32(file, optional + 28);
        SizeOfImage = U32(file, optional + 56);
        StackReserve = U32(file, optional + 72);
        StackCommit = U32(file, optional + 76);

        _memory = new byte[SizeOfImage];
        file.AsSpan(0, (int)U32(file, optional + 60)).CopyTo(_memory);

        Sections = MapSections(file, optional + U16(file, nt + 20), U16(file, nt + 6));
        EntryPoint = GameEntry(ImageBase + U32(file, optional + 16));

        var directories = optional + 96;
        PeDirectory Directory(uint index) => new(U32(file, directories + index * 8), U32(file, directories + index * 8 + 4));

        Imports = ReadImports(Directory(1));
        _resources = Directory(2);
        Relocations = ReadRelocations(Directory(5));
        Tls = ReadTls(Directory(9));
        (SafeSehHandlers, SecurityCookie) = ReadLoadConfig(Directory(10));
    }

    internal static PeImage Load(string path) => new(File.ReadAllBytes(path));

    internal bool Contains(uint va) => va >= ImageBase && va - ImageBase < SizeOfImage;

    internal PeSection? SectionOf(uint va) => Array.Find(Sections, section => section.Contains(va));

    internal ReadOnlySpan<byte> From(uint va) => _memory.AsSpan((int)(va - ImageBase));

    internal uint ReadU32(uint va) => U32(_memory, va - ImageBase);

    internal string ReadCString(uint va)
    {
        var bytes = From(va);
        return Encoding.ASCII.GetString(bytes[..bytes.IndexOf((byte)0)]);
    }

    // steam's drm enters through its .bind section; the header before that entry, each word xored
    // with the one before, names the game's own. the rest of the image is the game as built
    private uint GameEntry(uint entry)
    {
        if (SectionOf(entry)?.Name != ".bind")
            return entry;

        var header = entry - ImageBase - SteamStubHeaderSize;
        uint Word(uint index) => U32(_memory, header + index * 4) ^ U32(_memory, header + (index - 1) * 4);

        if (Word(1) != SteamStubSignature)
            throw new InvalidDataException("the steam drm header is not one prep knows");

        return ImageBase + Word(8);
    }

    private PeSection[] MapSections(
        byte[] file,
        uint table,
        ushort count)
    {
        var sections = new PeSection[count];

        for (var i = 0u; i < count; i++)
        {
            var header = table + i * 40;
            var size = U32(file, header + 8);
            var rva = U32(file, header + 12);
            var raw = file.AsSpan((int)U32(file, header + 20), (int)Math.Min(U32(file, header + 16), size));

            raw.CopyTo(_memory.AsSpan((int)rva));

            sections[i] = new PeSection(
                Encoding.ASCII.GetString(file, (int)header, 8).TrimEnd('\0'),
                ImageBase + rva,
                size,
                U32(file, header + 36));
        }
        return sections;
    }

    private static ushort U16(ReadOnlySpan<byte> data, uint offset) =>
        BinaryPrimitives.ReadUInt16LittleEndian(data[(int)offset..]);

    private static uint U32(ReadOnlySpan<byte> data, uint offset) =>
        BinaryPrimitives.ReadUInt32LittleEndian(data[(int)offset..]);
}
