using System.Text;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

internal sealed partial class BridgeWriter
{
    private readonly Dictionary<string, bool> _differs = [];
    private readonly List<string> _converters = [];

    // a record differs if its offsets do or a nested one does; ones holding pointers can't be
    // copied at all
    private bool Differs(string name)
    {
        if (_differs.TryGetValue(name, out var known))
            return known;

        var guest = _guest.Records[name];
        var host = _host.Records[name];
        var differs = guest.Size != host.Size || guest.Fields.Length != host.Fields.Length ||
                      guest.Fields.Zip(host.Fields).Any(pair => pair.First.Offset != pair.Second.Offset ||
                                                               FieldRecord(pair.First) is { } nested && Differs(nested));

        _differs[name] = differs;
        return differs;
    }

    private bool Convertible(string name) =>
        Differs(name) ? _guest.Records[name].Fields.All(FieldConvertible) : !_guest.Records[name].Fields.Any(IsPointer);

    private bool FieldConvertible(RecordField field)
    {
        if (IsPointer(field))
            return false;

        var element = SteamTypes.Bare(ElementType(field.Type));
        return !_guest.Records.ContainsKey(element) || Convertible(element) && !(SteamTypes.IsArray(field.Type) && Differs(element));
    }

    private bool IsPointer(RecordField field) =>
        _types.TryClassify(SteamTypes.Bare(ElementType(field.Type))) is { Kind: ValueKind.Pointer or ValueKind.Function };

    private string? FieldRecord(RecordField field)
    {
        var bare = SteamTypes.Bare(ElementType(field.Type));
        return _guest.Records.ContainsKey(bare) && _host.Records.ContainsKey(bare) ? bare : null;
    }

    private static string ElementType(string type) =>
        type.IndexOf('[') is var bracket and > 0 ? type[..bracket] : type;

    private void RequireConverter(string name)
    {
        if (_converters.Contains(name))
            return;

        foreach (var field in _guest.Records[name].Fields)
            if (FieldRecord(field) is { } nested && Differs(nested))
                RequireConverter(nested);

        _converters.Add(name);
    }

    private string Converters()
    {
        var code = new StringBuilder();

        foreach (var name in _converters)
        {
            var guest = _guest.Records[name];

            if (!Differs(name))
            {
                code.AppendLine($"static_assert(sizeof({name}) == {guest.Size}, \"{name} differs in size\");")
                    .AppendLine($"[[maybe_unused]] static void {Identifier(name)}_to_guest(uint32_t to, const {name} &from) {{ memcpy(text(to), (const void *)&from, sizeof from); }}")
                    .AppendLine($"[[maybe_unused]] static void {Identifier(name)}_to_host({name} &to, uint32_t from) {{ memcpy((void *)&to, text(from), sizeof to); }}")
                    .AppendLine();
                continue;
            }

            var to = new StringBuilder();
            var from = new StringBuilder();

            foreach (var field in guest.Fields)
            {
                if (FieldRecord(field) is { } nested && Differs(nested) && !SteamTypes.IsArray(field.Type))
                {
                    to.AppendLine($"    {Identifier(nested)}_to_guest(to + {field.Offset}, from.{field.Name});");
                    from.AppendLine($"    {Identifier(nested)}_to_host(to.{field.Name}, from + {field.Offset});");
                    continue;
                }

                // fields have the same type on both sides; only pointers would change size, and
                // those aren't copied
                if (_types.FieldSize(field.Type) is { } size)
                    code.AppendLine($"static_assert(sizeof({name}::{field.Name}) == {size}, \"{name}::{field.Name} differs in size\");");

                to.AppendLine($"    memcpy(text(to + {field.Offset}), (const void *)&from.{field.Name}, sizeof from.{field.Name});");
                from.AppendLine($"    memcpy((void *)&to.{field.Name}, text(from + {field.Offset}), sizeof to.{field.Name});");
            }

            code.AppendLine($"[[maybe_unused]] static void {Identifier(name)}_to_guest(uint32_t to, const {name} &from)")
                .AppendLine("{")
                .Append(to)
                .AppendLine("}")
                .AppendLine()
                .AppendLine($"[[maybe_unused]] static void {Identifier(name)}_to_host({name} &to, uint32_t from)")
                .AppendLine("{")
                .Append(from)
                .AppendLine("}")
                .AppendLine();
        }

        return code.ToString();
    }

    private static string Identifier(string name) => name.Replace("::", "_");
}
