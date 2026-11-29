using System.Globalization;
using Prep.Common.Pe;

namespace Prep.Features.Symbols;

internal sealed class Signature
{
    private const short Any = -1;

    private readonly short[] _bytes;
    private readonly int _value = -1;
    private readonly bool _relative;
    private readonly int _anchor;
    private readonly byte[] _anchorBytes;

    internal string Name { get; }

    internal Signature(string name, string pattern)
    {
        Name = name;

        var text = string.Concat(pattern.Where(static c => !char.IsWhiteSpace(c)));
        var bytes = new List<short>();
        char? open = null;

        for (var i = 0; i < text.Length;)
        {
            if (open is null && _value < 0 && text[i] is '[' or '<')
            {
                open = text[i++];
                _value = bytes.Count;
                _relative = open == '<';
            }
            else if (open is not null && text[i] == (open == '[' ? ']' : '>'))
            {
                if (bytes.Count - _value != 4)
                    throw new FormatException("a value is four bytes");

                open = null;
                i++;
            }
            else if (i + 1 < text.Length && Byte(text.AsSpan(i, 2)) is { } value)
            {
                bytes.Add(value);
                i += 2;
            }
            else
                throw new FormatException($"unexpected '{text[i]}' at {i}");
        }

        if (open is not null)
            throw new FormatException($"'{open}' is not closed");

        _bytes = [.. bytes];
        (_anchor, var length) = LongestKnownRun();

        if (length == 0)
            throw new FormatException("no known bytes");

        _anchorBytes = _bytes[_anchor..(_anchor + length)].Select(static b => (byte)b).ToArray();
    }

    internal List<uint> Find(PeImage image)
    {
        var memory = image.Memory.Span;
        var matches = new List<uint>();

        for (var from = _anchor; from < memory.Length;)
        {
            var hit = memory[from..].IndexOf(_anchorBytes);

            if (hit < 0)
                break;

            var start = from + hit - _anchor;

            if (Matches(memory, start))
                matches.Add(image.ImageBase + (uint)start);

            from += hit + 1;
        }

        return matches;
    }

    internal uint Value(PeImage image, uint match)
    {
        if (_value < 0)
            return match;

        var at = match + (uint)_value;
        var value = image.ReadU32(at);
        return _relative ? at + 4 + value : value;
    }

    private static short? Byte(ReadOnlySpan<char> pair) =>
        pair is "??" ? Any : byte.TryParse(pair, NumberStyles.AllowHexSpecifier, null, out var value) ? value : null;

    private bool Matches(ReadOnlySpan<byte> memory, int start)
    {
        if (start + _bytes.Length > memory.Length)
            return false;

        for (var i = 0; i < _bytes.Length; i++)
            if (_bytes[i] != Any && memory[start + i] != _bytes[i])
                return false;

        return true;
    }

    private (int Start, int Length) LongestKnownRun()
    {
        var best = (Start: 0, Length: 0);

        for (int start = 0, i = 0; i <= _bytes.Length; i++)
        {
            if (i < _bytes.Length && _bytes[i] != Any)
                continue;

            if (i - start > best.Length)
                best = (start, i - start);

            start = i + 1;
        }

        return best;
    }
}
