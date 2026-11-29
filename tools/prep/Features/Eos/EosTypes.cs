using System.Text.RegularExpressions;

namespace Prep.Features.Eos;

internal enum EosKind
{
    Void,
    Scalar,
    Float,
    Double,
    String,
    Handle,
    Opaque,
    Record,
    Union,
    Array,
    Pointer,
    Callback,
    Function,
}

internal sealed record EosType(
    EosKind Kind,
    string Spelling,
    int Size = 0,
    EosType? Target = null,
    int Length = 0);

internal sealed partial class EosTypes
{
    private static readonly Dictionary<string, (int Size, string Spelling)> Builtins = new()
    {
        ["char"] = (1, "char"), ["signed char"] = (1, "int8_t"), ["unsigned char"] = (1, "uint8_t"),
        ["int8_t"] = (1, "int8_t"), ["uint8_t"] = (1, "uint8_t"),
        ["short"] = (2, "int16_t"), ["unsigned short"] = (2, "uint16_t"), ["int16_t"] = (2, "int16_t"), ["uint16_t"] = (2, "uint16_t"),
        ["int"] = (4, "int32_t"), ["unsigned int"] = (4, "uint32_t"), ["int32_t"] = (4, "int32_t"), ["uint32_t"] = (4, "uint32_t"),
        ["long long"] = (8, "int64_t"), ["unsigned long long"] = (8, "uint64_t"), ["int64_t"] = (8, "int64_t"), ["uint64_t"] = (8, "uint64_t"),
        ["size_t"] = (4, "size_t"), ["_Bool"] = (1, "bool"),
    };

    private readonly EosHeaders _headers;

    internal EosTypes(EosHeaders headers) => _headers = headers;

    internal EosType Classify(string spelling)
    {
        if (spelling.Contains("(*)"))
            return new EosType(EosKind.Function, spelling);

        var type = Spaces().Replace(spelling.Replace("*", " * "), " ").Trim();

        if (ArrayType().Match(type) is { Success: true } array)
            return new EosType(EosKind.Array, type, Target: Classify(array.Groups["element"].Value), Length: int.Parse(array.Groups["length"].Value));

        if (type.EndsWith('*'))
        {
            var target = Classify(type[..^1]);

            return target switch
            {
                { Kind: EosKind.Scalar, Spelling: "char" } => new EosType(EosKind.String, type),
                { Kind: EosKind.Opaque } => new EosType(EosKind.Handle, type),
                _ => new EosType(EosKind.Pointer, type, Target: target),
            };
        }

        var bare = Qualifiers().Replace(type, "").Trim();

        if (bare == "void")
            return new EosType(EosKind.Void, bare);
        if (bare == "float")
            return new EosType(EosKind.Float, bare, 4);
        if (bare == "double")
            return new EosType(EosKind.Double, bare, 8);
        if (Builtins.TryGetValue(bare, out var builtin))
            return new EosType(EosKind.Scalar, builtin.Spelling, builtin.Size);
        if (bare.StartsWith("enum "))
            return new EosType(EosKind.Scalar, "int32_t", 4);
        if (bare.StartsWith("union "))
            return new EosType(EosKind.Union, bare);

        if (bare.StartsWith("struct "))
        {
            var name = bare["struct ".Length..];
            var key = name.StartsWith("_tag") ? name[4..] : name;
            return _headers.Guest.ContainsKey(key) ? new EosType(EosKind.Record, key) : new EosType(EosKind.Opaque, bare);
        }

        if (_headers.Typedefs.TryGetValue(bare, out var underlying))
        {
            var resolved = Classify(underlying);

            return resolved.Kind switch
            {
                EosKind.Scalar or EosKind.Handle or EosKind.String => resolved with { Spelling = bare },
                EosKind.Function when CallbackType().Match(Spaces().Replace(underlying, " ")) is { Success: true } callback &&
                                      Classify(callback.Groups["info"].Value) is { Kind: EosKind.Record } info =>
                    new EosType(EosKind.Callback, bare, Target: info),
                EosKind.Function => resolved with { Spelling = bare },
                _ => resolved,
            };
        }

        throw new InvalidOperationException($"the SDK type {spelling} is unknown");
    }

    [GeneratedRegex(@"\s+")]
    private static partial Regex Spaces();

    [GeneratedRegex(@"\b(const|volatile)\b")]
    private static partial Regex Qualifiers();

    [GeneratedRegex(@"^(?<element>.+?)\s*\[(?<length>\d+)\]$")]
    private static partial Regex ArrayType();

    [GeneratedRegex(@"^void \(\*\)\((const )?(?<info>\w+) \*\)$")]
    private static partial Regex CallbackType();
}
