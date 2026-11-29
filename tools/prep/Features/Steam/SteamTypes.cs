using System.Text.RegularExpressions;

namespace Prep.Features.Steam;

internal enum ValueKind
{
    Void,
    Bool,
    Integer,
    Float,
    Double,
    Record,
    Pointer,
    Function,
}

internal sealed record SteamValue(
    ValueKind Kind,
    int Size,
    string Spelling,
    string? Pointee = null);

internal sealed partial class SteamTypes
{
    private static readonly Dictionary<string, int> Integers = new()
    {
        ["char"] = 1, ["signed char"] = 1, ["unsigned char"] = 1,
        ["short"] = 2, ["unsigned short"] = 2,
        ["int"] = 4, ["unsigned int"] = 4,
        ["long long"] = 8, ["unsigned long long"] = 8,
    };

    // steam_api.json leaves these function pointer types out
    private static readonly HashSet<string> FunctionTypes = ["SteamAPIWarningMessageHook_t", "SteamAPI_CheckCallbackRegistered_t"];

    private readonly SteamApi _api;
    private readonly Layouts _guest;

    internal SteamTypes(SteamApi api, Layouts guest)
    {
        _api = api;
        _guest = guest;
    }

    internal static string Normalize(string type) => Spaces().Replace(type.Replace(" *", "*").Replace("*", " *"), " ").Trim();

    internal SteamValue Classify(string spelling)
    {
        var type = Normalize(spelling);

        if (type.EndsWith('*'))
            return new SteamValue(ValueKind.Pointer, 4, type, Normalize(type[..^1].Replace("const ", "")));

        var bare = type.Replace("const ", "").Trim();

        if (bare == "void")
            return new SteamValue(ValueKind.Void, 0, type);

        if (bare is "bool" or "_Bool")
            return new SteamValue(ValueKind.Bool, 1, type);

        if (bare == "float")
            return new SteamValue(ValueKind.Float, 4, type);

        if (bare == "double")
            return new SteamValue(ValueKind.Double, 8, type);

        if (Integers.TryGetValue(bare, out var size))
            return new SteamValue(ValueKind.Integer, size, type);

        if (_api.Enums.Contains(bare) || _api.Enums.Contains(bare.Split("::")[^1]))
            return new SteamValue(ValueKind.Integer, 4, type);

        if (_guest.Records.TryGetValue(bare, out var record))
            return new SteamValue(ValueKind.Record, record.Size, type);

        if (FunctionTypes.Contains(bare))
            return new SteamValue(ValueKind.Function, 4, type);

        if (_api.Typedefs.TryGetValue(bare, out var target))
            return target.Contains("(*)") ? new SteamValue(ValueKind.Function, 4, type) : Classify(target) with { Spelling = type };

        throw new InvalidDataException($"the type {spelling} is unknown");
    }

    internal SteamValue? TryClassify(string spelling)
    {
        try
        {
            return Classify(spelling);
        }
        catch (InvalidDataException)
        {
            return null;
        }
    }

    internal int? FieldSize(string type)
    {
        var array = ArrayType().Match(type);

        if (array.Success)
            return FieldSize(array.Groups["element"].Value) * int.Parse(array.Groups["count"].Value);

        return TryClassify(Bare(type)) is { } value ? value.Kind == ValueKind.Pointer ? 4 : value.Size : null;
    }

    internal static string Bare(string type) =>
        type.Split(' ', 2) is [("struct" or "class" or "union" or "enum"), var name] ? name : type;

    internal static bool IsArray(string type) => ArrayType().IsMatch(type);

    [GeneratedRegex(@"\s+")]
    private static partial Regex Spaces();

    [GeneratedRegex(@"^(?<element>.+?)\[(?<count>\d+)\]$")]
    private static partial Regex ArrayType();
}
