using Prep.Common.Pe;
using Prep.Common.Pe.Models;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Discovery
{
    private readonly PeImage _image;
    private readonly ImageDecoder _decoder;
    private readonly PeSection _text;
    private readonly HashSet<uint> _fixups;
    private readonly Dictionary<uint, PeImport> _imports;
    private readonly uint? _setjmp;
    private readonly uint[] _roots;

    private HashSet<uint> _entries = [];
    private HashSet<uint> _nonReturning = [];
    private Dictionary<uint, Function> _functions = [];

    internal Discovery(PeImage image)
    {
        _image = image;
        _decoder = new ImageDecoder(image);
        _text = image.Sections.Single(static section => section.Name == ".text");
        _fixups = [.. image.Relocations];
        _imports = image.Imports.ToDictionary(static import => import.Slot);
        _setjmp = image.Imports.SingleOrDefault(static import => import.Dll == "vcruntime140.dll" && import.Name == "_setjmp3")?.Slot;

        var stored = image.Relocations
            .Where(site => !_text.Contains(site))
            .Select(image.ReadU32)
            .Where(_text.Contains);

        _roots = [image.EntryPoint, .. image.Tls?.Callbacks ?? [], .. image.SafeSehHandlers, .. stored];
    }

    internal Dictionary<uint, Function> Run()
    {
        _entries = [.. _roots];

        while (true)
        {
            _functions = _entries.ToDictionary(static entry => entry, Explore);

            HashSet<uint> entries =
            [
                .. _roots,
                .. _functions.Values.SelectMany(static function => function.Callees),
                .. _functions.Values.SelectMany(static function => function.References),
                .. _functions.Values.SelectMany(static function => function.Resumes),
            ];
            var nonReturning = NonReturning();

            if (entries.SetEquals(_entries) && nonReturning.SetEquals(_nonReturning))
                break;

            _entries = entries;
            _nonReturning = nonReturning;
        }

        foreach (var function in _functions.Values)
        {
            function.Returns = !_nonReturning.Contains(function.Entry);

            if (Overlap(function) is { } va)
                throw new InvalidDataException($"0x{function.Entry:x8}: blocks overlap at 0x{va:x8}");
        }

        return _functions;
    }

    private static uint? Overlap(Function function)
    {
        var end = 0u;

        foreach (var block in function.Blocks.Values)
        {
            if (block.Start < end)
                return block.Start;

            end = block.End;
        }
        return null;
    }
}
