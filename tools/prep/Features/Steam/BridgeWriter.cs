using System.Text;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

// generates guest vtables in msvc slot order plus converters for every callback; thunks are weak so
// the host can override one
internal sealed partial class BridgeWriter
{
    private readonly SteamApi _api;
    private readonly Layouts _guest;
    private readonly Layouts _host;
    private readonly SteamTypes _types;
    private readonly SteamInterface[] _interfaces;
    private readonly List<string> _unsupported = [];

    internal BridgeWriter(
        SteamApi api,
        Layouts guest,
        Layouts host,
        SteamInterface[] interfaces)
    {
        _api = api;
        _guest = guest;
        _host = host;
        _types = new SteamTypes(api, guest);
        _interfaces = interfaces;
    }

    internal IReadOnlyList<string> Unsupported => _unsupported;

    internal string Write()
    {
        var thunks = new StringBuilder();
        var tables = new StringBuilder();

        foreach (var steam in _interfaces)
        {
            var slots = Slots(steam);

            foreach (var method in steam.Methods)
                thunks.Append(Method(steam, method));

            // the flat api misses a few methods
            for (var i = 0; i < slots.Length; i++)
                if (slots[i] is null)
                {
                    var slot = _guest.VTables[steam.Name][i];
                    _unsupported.Add($"{slot}: not in the flat API");
                    thunks.Append($"// {slot}\nstatic void {steam.Name}_slot_{i}(Cpu *c)\n{{\n    rt_fatal(\"{slot} is not bridged\");\n}}\n\n");
                }

            tables.AppendLine($"static Lifted *const {steam.Name}_vtable[] = {{")
                .AppendJoin("", slots.Select((method, i) => $"    {(method is null ? $"{steam.Name}_slot_{i}" : ThunkName(method))},\n"))
                .AppendLine("};")
                .AppendLine();
        }

        var callbacks = Callbacks();

        return new StringBuilder()
            .AppendLine("#include <cstring>")
            .AppendLine("#include <vector>")
            .AppendLine()
            .AppendLine("#include \"steam_api_flat.h\"")
            .AppendLine("#include \"steam_bridge.h\"")
            .AppendLine()
            .Append(Converters())
            .Append(thunks)
            .Append(tables)
            .AppendLine("const SteamInterfaceBridge steam_interfaces[] = {")
            .AppendJoin("", _interfaces.Select(static steam =>
                $"    {{\"{steam.Version}\", {steam.Name}_vtable, sizeof {steam.Name}_vtable / sizeof *{steam.Name}_vtable}},\n"))
            .AppendLine("};")
            .AppendLine($"const size_t steam_interface_count = {_interfaces.Length};")
            .AppendLine()
            .Append(callbacks)
            .ToString();
    }

    // clang's msvc vtable dump lists each slot by signature
    private SteamMethod?[] Slots(SteamInterface steam) => _guest.VTables[steam.Name].Select(SteamMethod? (slot) =>
    {
        var start = slot.IndexOf($"{steam.Name}::", StringComparison.Ordinal) + steam.Name.Length + 2;
        var open = slot.IndexOf('(', start);
        var name = slot[start..open];
        var parameters = slot[(open + 1)..slot.LastIndexOf(')')];
        var types = parameters.Length == 0 ? [] : parameters.Split(", ").Select(SteamTypes.Normalize).ToArray();
        var candidates = steam.Methods.Where(method => method.Name == name).ToArray();

        return candidates.Length == 1
            ? candidates[0]
            : candidates.SingleOrDefault(method => method.Parameters.Select(static p => SteamTypes.Normalize(p.Type)).SequenceEqual(types));
    }).ToArray();

    private string Callbacks()
    {
        var code = new StringBuilder();
        var entries = new StringBuilder();

        foreach (var steam in _api.Structs.Where(steam => steam.CallbackId is not null && _guest.Records.ContainsKey(steam.Name)))
        {
            var name = steam.Name;
            var guestSize = _guest.Records[name].Size;

            if (!Convertible(name))
            {
                entries.AppendLine($"    {{{steam.CallbackId}, sizeof({name}), {guestSize}, nullptr}},");
                continue;
            }

            RequireConverter(name);
            code.AppendLine($"static void {Identifier(name)}_callback(uint32_t to, const void *from) {{ {Identifier(name)}_to_guest(to, *(const {name} *)from); }}");
            entries.AppendLine($"    {{{steam.CallbackId}, sizeof({name}), {guestSize}, {Identifier(name)}_callback}},");
        }

        return code
            .AppendLine()
            .AppendLine("const SteamCallbackBridge steam_callbacks[] = {")
            .Append(entries)
            .AppendLine("};")
            .AppendLine("const size_t steam_callback_count = sizeof steam_callbacks / sizeof *steam_callbacks;")
            .ToString();
    }
}
