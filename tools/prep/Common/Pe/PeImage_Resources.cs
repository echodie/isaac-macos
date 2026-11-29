namespace Prep.Common.Pe;

internal sealed partial class PeImage
{
    private const uint ResourceIcon = 3;
    private const uint ResourceIconGroup = 14;
    private const uint ResourceVersion = 16;
    private const uint ResourceDirectory = 0x80000000;

    // the fixed part of the version resource sits after its 40-byte VS_VERSION_INFO header
    internal Version FileVersion()
    {
        var info = Resource(ResourceVersion, null);

        if (U32(info, 40) != 0xfeef04bd)
            throw new InvalidDataException("the version resource has no fixed file info");

        var (high, low) = (U32(info, 48), U32(info, 52));
        return new Version((int)(high >> 16), (int)(high & 0xffff), (int)(low >> 16), (int)(low & 0xffff));
    }

    // the largest image of the first icon group, as stored; windows keeps 256 pixels as a png
    internal ReadOnlySpan<byte> LargestIcon()
    {
        var group = Resource(ResourceIconGroup, null);
        var (largest, id) = (0, 0u);

        for (var i = 0u; i < U16(group, 4); i++)
        {
            var entry = 6 + i * 14;
            var width = group[(int)entry] is var size and not 0 ? size : 256;

            if (width > largest)
                (largest, id) = (width, U16(group, entry + 12));
        }
        return Resource(ResourceIcon, id);
    }

    // type, then name, then the first language
    private ReadOnlySpan<byte> Resource(uint type, uint? id)
    {
        var root = _resources.Rva;
        var names = root + (ResourceEntry(root, type) & ~ResourceDirectory);
        var languages = root + (ResourceEntry(names, id) & ~ResourceDirectory);
        var data = root + ResourceEntry(languages, null);

        return _memory.AsSpan((int)U32(_memory, data), (int)U32(_memory, data + 4));
    }

    private uint ResourceEntry(uint directory, uint? id)
    {
        var count = (uint)(U16(_memory, directory + 12) + U16(_memory, directory + 14));

        for (var i = 0u; i < count; i++)
        {
            var entry = directory + 16 + i * 8;

            if (id is null || U32(_memory, entry) == id)
                return U32(_memory, entry + 4);
        }
        throw new InvalidDataException($"the executable has no resource {id}");
    }
}
