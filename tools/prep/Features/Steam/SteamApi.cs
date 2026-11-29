using System.Text.Json;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

internal sealed class SteamApi
{
    internal SteamInterface[] Interfaces { get; }
    internal SteamStruct[] Structs { get; }
    internal Dictionary<string, string> Typedefs { get; }
    internal HashSet<string> Enums { get; }

    private SteamApi(JsonElement root)
    {
        Interfaces = root.GetProperty("interfaces").EnumerateArray()
            .Where(static element => element.TryGetProperty("version_string", out _))
            .Select(static element => new SteamInterface(
                element.GetProperty("classname").GetString()!,
                element.GetProperty("version_string").GetString()!,
                element.GetProperty("methods").EnumerateArray().Select(Method).ToArray()))
            .ToArray();

        Structs = root.GetProperty("callback_structs").EnumerateArray()
            .Select(static element => new SteamStruct(element.GetProperty("struct").GetString()!, element.GetProperty("callback_id").GetInt32()))
            .Concat(root.GetProperty("structs").EnumerateArray()
                .Select(static element => new SteamStruct(element.GetProperty("struct").GetString()!, null)))
            .ToArray();

        Typedefs = root.GetProperty("typedefs").EnumerateArray()
            .ToDictionary(static element => element.GetProperty("typedef").GetString()!, static element => element.GetProperty("type").GetString()!);

        Enums = root.GetProperty("enums").EnumerateArray()
            .Select(static element => element.GetProperty("enumname").GetString()!)
            .Concat(root.GetProperty("interfaces").EnumerateArray()
                .SelectMany(static element => element.TryGetProperty("enums", out var enums) ? enums.EnumerateArray() : default)
                .Select(static element => element.GetProperty("enumname").GetString()!))
            .ToHashSet();
    }

    internal static SteamApi Load(string path)
    {
        using var document = JsonDocument.Parse(File.ReadAllBytes(path));
        return new SteamApi(document.RootElement);
    }

    // the flat api passes CSteamID and CGameID as plain 64-bit values
    private static SteamMethod Method(JsonElement element) => new(
        element.GetProperty("methodname").GetString()!,
        element.GetProperty("methodname_flat").GetString()!,
        element.GetProperty("returntype").GetString()!,
        (element.TryGetProperty("returntype_flat", out var flat) ? flat : element.GetProperty("returntype")).GetString()!,
        element.GetProperty("params").EnumerateArray().Select(static parameter => new SteamParameter(
            parameter.GetProperty("paramname").GetString()!,
            parameter.GetProperty("paramtype").GetString()!,
            (parameter.TryGetProperty("paramtype_flat", out var flat) ? flat : parameter.GetProperty("paramtype")).GetString()!,
            parameter.TryGetProperty("array_count", out var count) ? count.GetString() : null)).ToArray());
}
