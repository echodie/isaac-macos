using Prep.Common.Pe.Models;

namespace Prep.Common.Pe;

internal sealed partial class PeImage
{
    private const uint OrdinalFlag = 0x80000000;
    private const int RelocationHighLow = 3;

    private PeImport[] ReadImports(PeDirectory directory)
    {
        if (!directory.IsPresent)
            return [];

        var imports = new List<PeImport>();

        for (var descriptor = directory.Rva; U32(_memory, descriptor + 12) != 0; descriptor += 20)
        {
            var dll = ReadCString(ImageBase + U32(_memory, descriptor + 12)).ToLowerInvariant();
            var iat = U32(_memory, descriptor + 16);
            var lookup = U32(_memory, descriptor) is var names and not 0 ? names : iat;

            for (var i = 0u; U32(_memory, lookup + i * 4) is var thunk and not 0; i++)
            {
                var slot = ImageBase + iat + i * 4;

                imports.Add((thunk & OrdinalFlag) != 0
                    ? new PeImport(dll, null, (ushort)thunk, slot)
                    : new PeImport(dll, ReadCString(ImageBase + thunk + 2), 0, slot));
            }
        }
        return [.. imports];
    }

    private uint[] ReadRelocations(PeDirectory directory)
    {
        var fixups = new List<uint>();

        for (var block = directory.Rva; block < directory.Rva + directory.Size; block += U32(_memory, block + 4))
        {
            var page = ImageBase + U32(_memory, block);
            var end = block + U32(_memory, block + 4);

            for (var entry = block + 8; entry < end; entry += 2)
            {
                var value = U16(_memory, entry);

                if (value >> 12 == RelocationHighLow)
                    fixups.Add(page + (value & 0xfffu));
            }
        }

        fixups.Sort();
        return [.. fixups];
    }

    private PeTls? ReadTls(PeDirectory directory)
    {
        if (!directory.IsPresent)
            return null;

        var tls = directory.Rva;
        var callbacks = new List<uint>();

        for (var list = U32(_memory, tls + 12); list != 0 && ReadU32(list) is var callback and not 0; list += 4)
            callbacks.Add(callback);

        return new PeTls(
            U32(_memory, tls),
            U32(_memory, tls + 4),
            U32(_memory, tls + 8),
            U32(_memory, tls + 16),
            [.. callbacks]);
    }

    private (uint[] Handlers, uint Cookie) ReadLoadConfig(PeDirectory directory)
    {
        if (!directory.IsPresent)
            return ([], 0);

        var config = directory.Rva;
        var size = U32(_memory, config);
        var cookie = size > 0x3c ? U32(_memory, config + 0x3c) : 0;

        if (size <= 0x44)
            return ([], cookie);

        var table = U32(_memory, config + 0x40);
        var handlers = new uint[U32(_memory, config + 0x44)];

        for (var i = 0u; i < handlers.Length; i++)
            handlers[i] = ImageBase + ReadU32(table + i * 4);

        return (handlers, cookie);
    }
}
