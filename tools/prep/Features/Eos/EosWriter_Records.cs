using System.Text;
using Prep.Features.Steam.Models;

namespace Prep.Features.Eos;

internal sealed partial class EosWriter
{
    private readonly Queue<(string Name, bool Output)> _wanted = [];
    private readonly HashSet<(string Name, bool Output)> _seen = [];
    private readonly Dictionary<string, bool> _plain = [];

    private void Want(string record, bool output)
    {
        if (_seen.Add((record, output)))
            _wanted.Enqueue((record, output));
    }

    // same layout and nothing to convert: use it in place
    private bool Plain(string name)
    {
        if (_plain.TryGetValue(name, out var known))
            return known;

        var guest = _headers.Guest[name];
        var host = _headers.Host[name];
        var plain = guest.Size == host.Size && guest.Fields.Length == host.Fields.Length &&
                    guest.Fields.Zip(host.Fields).All(pair => pair.First.Offset == pair.Second.Offset && PlainField(pair.First));

        _plain[name] = plain;
        return plain;
    }

    private bool PlainField(RecordField field) => _types.Classify(field.Type) switch
    {
        { Kind: EosKind.Scalar or EosKind.Float or EosKind.Double } => true,
        { Kind: EosKind.Array, Target.Kind: EosKind.Scalar } => true,
        { Kind: EosKind.Record } nested => Plain(nested.Spelling),
        _ => false,
    };

    // unions get a hand-written converter, since another field says which member is live
    private bool Handwritten(string name) =>
        _headers.Guest[name].Fields.Any(field => _types.Classify(field.Type).Kind == EosKind.Union);

    // an array's count (or a buffer's byte length) is the sibling field named after it
    private static RecordField? Count(Record record, string field)
    {
        string[] names = [$"{field}Count", $"{field.TrimEnd('s')}Count", $"{field}LengthBytes", $"{field}Bytes", $"{field}SizeBytes"];
        return record.Fields.FirstOrDefault(candidate => names.Contains(candidate.Name));
    }

    private (string Definitions, string Declarations) Records()
    {
        var definitions = new StringBuilder();
        var declarations = new StringBuilder();

        while (_wanted.TryDequeue(out var wanted))
        {
            var (name, output) = wanted;
            var size = _headers.Guest[name].Size;

            declarations.AppendLine(output
                ? $"void eos_out_{name}(EosGuest *memory, uint32_t to, const {name} *from);\n" +
                  $"uint32_t eos_out_new_{name}(EosGuest *memory, const {name} *from, uint32_t count);"
                : $"void eos_in_{name}(EosScratch *scratch, {name} *to, uint32_t from);\n" +
                  $"{name} *eos_in_new_{name}(EosScratch *scratch, uint32_t from, uint32_t count);");

            if (Handwritten(name))
                continue;

            definitions.Append(output ? Output(name, size) : Input(name, size));
        }

        return (definitions.ToString(), declarations.ToString());
    }

    private string Input(string name, int size)
    {
        var code = new StringBuilder()
            .AppendLine($"void eos_in_{name}(EosScratch *scratch, {name} *to, uint32_t from)")
            .AppendLine("{");

        if (Plain(name))
            code.AppendLine("    memcpy(to, (void *)GUEST(from), sizeof *to);");
        else
            foreach (var field in _headers.Guest[name].Fields)
                code.AppendLine($"    {InField(name, field)}");

        code.AppendLine("}")
            .AppendLine()
            .AppendLine($"{name} *eos_in_new_{name}(EosScratch *scratch, uint32_t from, uint32_t count)")
            .AppendLine("{")
            .AppendLine("    if (!from)")
            .AppendLine("        return NULL;")
            .AppendLine();

        if (Plain(name))
            return code.AppendLine("    return (void *)GUEST(from);").AppendLine("}").AppendLine().ToString();

        return code
            .AppendLine($"    {name} *to = eos_scratch(scratch, count * sizeof *to);")
            .AppendLine("    for (uint32_t i = 0; i < count; i++)")
            .AppendLine($"        eos_in_{name}(scratch, &to[i], from + i * {size});")
            .AppendLine("    return to;")
            .AppendLine("}")
            .AppendLine()
            .ToString();
    }

    private string Output(string name, int size)
    {
        var code = new StringBuilder()
            .AppendLine($"void eos_out_{name}(EosGuest *memory, uint32_t to, const {name} *from)")
            .AppendLine("{");

        if (Plain(name))
            code.AppendLine("    memcpy((void *)GUEST(to), from, sizeof *from);");
        else
            foreach (var field in _headers.Guest[name].Fields)
                code.AppendLine($"    {OutField(name, field)}");

        return code
            .AppendLine("}")
            .AppendLine()
            .AppendLine($"uint32_t eos_out_new_{name}(EosGuest *memory, const {name} *from, uint32_t count)")
            .AppendLine("{")
            .AppendLine("    if (!from)")
            .AppendLine("        return 0;")
            .AppendLine()
            .AppendLine($"    uint32_t to = eos_guest_alloc(memory, count * {size});")
            .AppendLine("    for (uint32_t i = 0; i < count; i++)")
            .AppendLine($"        eos_out_{name}(memory, to + i * {size}, &from[i]);")
            .AppendLine("    return to;")
            .AppendLine("}")
            .AppendLine()
            .ToString();
    }

    private static string Load(int size) => size switch { 1 => "ld8", 2 => "ld16", 8 => "ld64", _ => "ld32" };
    private static string Store(int size) => size switch { 1 => "st8", 2 => "st16", 8 => "st64", _ => "st32" };
    private static string Unsigned(int size) => size switch { 1 => "uint8_t", 2 => "uint16_t", 8 => "uint64_t", _ => "uint32_t" };

    private string InField(string record, RecordField field)
    {
        var at = $"from + {field.Offset}";
        var to = $"to->{field.Name}";
        var type = _types.Classify(field.Type);
        var count = Count(_headers.Guest[record], field.Name) is { } counted ? $"ld32(from + {counted.Offset})" : "1";

        switch (type.Kind)
        {
            case EosKind.Scalar:
                return $"{to} = ({type.Spelling}){Load(type.Size)}({at});";
            case EosKind.Float:
                return $"{to} = eos_ld_float({at});";
            case EosKind.Double:
                return $"{to} = eos_ld_double({at});";
            case EosKind.String:
                return $"{to} = eos_pointer(ld32({at}));";
            case EosKind.Handle:
                return $"{to} = win32_object(ld32({at}));";
            case EosKind.Record:
                Want(type.Spelling, false);
                return $"eos_in_{type.Spelling}(scratch, &{to}, {at});";
            case EosKind.Array when type.Target!.Kind == EosKind.Scalar:
                return $"memcpy({to}, (void *)GUEST({at}), sizeof {to});";
            case EosKind.Callback or EosKind.Function:
                return $"{to} = NULL;";
            case EosKind.Pointer:
                switch (type.Target!.Kind)
                {
                    case EosKind.Record:
                        Want(type.Target.Spelling, false);
                        return $"{to} = eos_in_new_{type.Target.Spelling}(scratch, ld32({at}), {count});";
                    case EosKind.Handle:
                        return $"{to} = (void *)eos_handles(scratch, ld32({at}), {count});";
                    case EosKind.String:
                        return $"{to} = (void *)eos_strings(scratch, ld32({at}), {count});";
                    case EosKind.Scalar or EosKind.Float or EosKind.Double:
                        return $"{to} = eos_pointer(ld32({at}));";
                    case EosKind.Void:
                        return count == "1" ? $"{to} = NULL;" : $"{to} = eos_pointer(ld32({at}));";
                }

                break;
        }

        _unsupported.Add($"{record}.{field.Name}: {field.Type} from the guest");
        return $"rt_fatal(\"{record}.{field.Name} is not bridged\");";
    }

    private string OutField(string record, RecordField field)
    {
        var at = $"to + {field.Offset}";
        var from = $"from->{field.Name}";
        var type = _types.Classify(field.Type);
        var count = Count(_headers.Guest[record], field.Name) is { } counted ? $"(uint32_t)from->{counted.Name}" : "1";

        switch (type.Kind)
        {
            case EosKind.Scalar:
                return $"{Store(type.Size)}({at}, ({Unsigned(type.Size)}){from});";
            case EosKind.Float:
                return $"eos_st_float({at}, {from});";
            case EosKind.Double:
                return $"eos_st_double({at}, {from});";
            case EosKind.String:
                return $"st32({at}, eos_guest_string(memory, {from}));";
            case EosKind.Handle:
                return $"st32({at}, win32_object_number({from}));";
            case EosKind.Record:
                Want(type.Spelling, true);
                return $"eos_out_{type.Spelling}(memory, {at}, &{from});";
            case EosKind.Array when type.Target!.Kind == EosKind.Scalar:
                return $"memcpy((void *)GUEST({at}), {from}, sizeof {from});";
            case EosKind.Callback or EosKind.Function:
                return $"st32({at}, 0);";
            case EosKind.Pointer:
                switch (type.Target!.Kind)
                {
                    case EosKind.Record:
                        Want(type.Target.Spelling, true);
                        return $"st32({at}, eos_out_new_{type.Target.Spelling}(memory, {from}, {count}));";
                    case EosKind.Handle:
                        return $"st32({at}, eos_out_handles(memory, (void *const *){from}, {count}));";
                    case EosKind.String:
                        return $"st32({at}, eos_out_strings(memory, (const char *const *){from}, {count}));";
                    case EosKind.Scalar or EosKind.Float or EosKind.Double:
                        return $"st32({at}, eos_out_bytes(memory, {from}, {count} * sizeof *{from}));";
                    case EosKind.Void:
                        return field.Name == "ClientData" || count == "1"
                            ? $"st32({at}, 0);"
                            : $"st32({at}, eos_out_bytes(memory, {from}, {count}));";
                }

                break;
        }

        _unsupported.Add($"{record}.{field.Name}: {field.Type} to the guest");
        return $"rt_fatal(\"{record}.{field.Name} is not bridged\");";
    }
}
